// cpu16_check.c -- the driver of tools/hostchecks/cpu16_hostcheck.py: w16's 16-bit
// interpreter (userland/utils/w16/cpu16.c) against THE REAL CPU. Each case is
// one random instruction with random registers, flags and memory; it is
// run by the interpreter, and natively in a 16-bit code segment the
// host kernel's LDT describes (modify_ldt), entered from 64-bit mode by
// a far call -- Wine's route for 16-bit code, used here as an oracle.
// Registers, flags (the instruction's undefined ones masked) and both
// segments' bytes must match.
//
// Built -no-pie: the far call's return address and the stack the 16-bit
// code saves are 32-bit, so the code and that stack live below 4 GiB.
//
// `32` as the third argument runs the same cases in a 32-BIT code segment
// with a 32-bit stack (the D and B bits, what a Win386 program's flat code
// runs in): the generator's 66 and 67 then mean the opposite, so it emits
// each where the case wants the 16-bit size.
//
// `jit` after either runs each case through the JIT as well, against the
// interpreter (jit_differs(), jit16_differs()); `seq` after that makes each
// case a sequence of instructions whose flags are all defined.
#define _GNU_SOURCE
#include <asm/ldt.h>
#include <cpuid.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "cpu16.h"
#include "jit16.h"

#define E_CODE 1
#define E_DATA 2
#define E_STACK 3
#define E_CODE32 4                    // cs32_back_test()'s 32-bit segment
#define SEL(e) ((uint16_t)((e) << 3 | 7))

#define IN_BLOCK  0xFF00     // in the stack segment: EAX..EDI and the flags in
#define OUT_BLOCK 0xFF40     // ... and out
#define SAVE_AREA 0xFFF0     // the host's ESP and SS
#define TEST_SP   0xF000
#define CMP_STACK 0xFF00     // stack bytes compared: below the blocks

static uint8_t *g_code, *g_data, *g_stack, *g_lowstack;
static uint8_t g_idata[0x10000], g_istack[0x10000], g_icode[0x10000];
static uint8_t g_jdata[0x10000], g_jstack[0x10000], g_jcode[0x10000];
static struct cpu16 g_jc;            // the JIT's run of each case: its own copy of every segment
static int g_jit;
static struct cpu16_desc g_desc[CPU16_MAX_DESC];
static uint64_t g_saved_rsp;
static int g_use32;                  // the cases run in a 32-bit code segment and stack
static uint32_t g_rng = 1;

static uint32_t rnd(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

static void *low_map(size_t n) {
    void *p = mmap(NULL, n, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    if (p == MAP_FAILED) { perror("mmap"); exit(2); }
    return p;
}

static void set_ldt(int entry, void *base, int code, int big) {
    struct user_desc d = {
        .entry_number = (unsigned)entry, .base_addr = (unsigned)(uintptr_t)base, .limit = 0xFFFF,
        .seg_32bit = (unsigned)big, .contents = code ? MODIFY_LDT_CONTENTS_CODE : MODIFY_LDT_CONTENTS_DATA,
        .read_exec_only = 0, .limit_in_pages = 0, .seg_not_present = 0, .useable = 1,
    };
    if (syscall(SYS_modify_ldt, 1, &d, sizeof d) != 0) { perror("modify_ldt"); exit(3); }
}

// --- the native run --------------------------------------------------------

static unsigned emit(uint8_t *p, unsigned at, const uint8_t *b, unsigned n) {
    memcpy(p + at, b, n);
    return at + n;
}

// The 16-bit code: save the host's SS:ESP, switch to our stack (ESP's
// high word 0), set DS=ES=GS=data, load the 32-bit registers and the
// flags, run the test, store them, restore the host's stack and `o32
// retf` back to 64-bit mode.
// The same in a 32-bit segment: 67 keeps each memory operand's 16-bit
// address, and the operand sizes are the other way round.
static const uint8_t g_pro32[] = {
    0x66, 0xB8, SEL(E_STACK) & 0xFF, SEL(E_STACK) >> 8,     // mov ax, stack
    0x8E, 0xD8,                                             // mov ds, ax
    0x67, 0x89, 0x26, SAVE_AREA & 0xFF, SAVE_AREA >> 8,     // mov [save], esp
    0x67, 0x8C, 0x16, (SAVE_AREA + 4) & 0xFF, (SAVE_AREA + 4) >> 8,   // mov [save+4], ss
    0x8E, 0xD0,                                             // mov ss, ax
    0xBC, TEST_SP & 0xFF, TEST_SP >> 8, 0, 0,               // mov esp, TEST_SP
    0x68, SEL(E_DATA) & 0xFF, SEL(E_DATA) >> 8, 0, 0, 0x1F, // push data; pop ds
    0x68, SEL(E_DATA) & 0xFF, SEL(E_DATA) >> 8, 0, 0, 0x07, // push data; pop es
    0x68, SEL(E_DATA) & 0xFF, SEL(E_DATA) >> 8, 0, 0, 0x0F, 0xA9,   // push data; pop gs
    0x66, 0x36, 0x67, 0xFF, 0x36, 0x20, 0xFF,               // push word [ss:IN+0x20]
    0x66, 0x9D,                                             // popf (a word)
    0x36, 0x67, 0xA1, 0x00, 0xFF,                           // mov eax, [ss:IN]
    0x36, 0x67, 0x8B, 0x0E, 0x04, 0xFF,                     // mov ecx, [ss:IN+4]
    0x36, 0x67, 0x8B, 0x16, 0x08, 0xFF,                     // mov edx
    0x36, 0x67, 0x8B, 0x1E, 0x0C, 0xFF,                     // mov ebx
    0x36, 0x67, 0x8B, 0x2E, 0x14, 0xFF,                     // mov ebp
    0x36, 0x67, 0x8B, 0x36, 0x18, 0xFF,                     // mov esi
    0x36, 0x67, 0x8B, 0x3E, 0x1C, 0xFF,                     // mov edi
};
static const uint8_t g_epi32[] = {
    0x36, 0x67, 0xA3, 0x40, 0xFF,                           // mov [ss:OUT], eax
    0x36, 0x67, 0x89, 0x0E, 0x44, 0xFF,                     // ecx
    0x36, 0x67, 0x89, 0x16, 0x48, 0xFF,                     // edx
    0x36, 0x67, 0x89, 0x1E, 0x4C, 0xFF,                     // ebx
    0x36, 0x67, 0x89, 0x26, 0x50, 0xFF,                     // esp
    0x36, 0x67, 0x89, 0x2E, 0x54, 0xFF,                     // ebp
    0x36, 0x67, 0x89, 0x36, 0x58, 0xFF,                     // esi
    0x36, 0x67, 0x89, 0x3E, 0x5C, 0xFF,                     // edi
    0x66, 0x9C,                                             // pushf (a word)
    0x66, 0x36, 0x67, 0x8F, 0x06, 0x60, 0xFF,               // pop word [ss:OUT+0x20]
    0x36, 0x67, 0x0F, 0xB2, 0x26, SAVE_AREA & 0xFF, SAVE_AREA >> 8,   // lss esp, [ss:save]
    0xCB,                                                   // retf (32-bit)
};

static unsigned build_native(const uint8_t *test, unsigned len) {
    uint8_t *p = g_code;
    unsigned a = 0;
    if (g_use32) {
        a = emit(p, a, g_pro32, sizeof g_pro32);
        unsigned at = a;
        a = emit(p, a, test, len);
        emit(p, a, g_epi32, sizeof g_epi32);
        return at;
    }
    const uint8_t pro[] = {
        0xB8, SEL(E_STACK) & 0xFF, SEL(E_STACK) >> 8,     // mov ax, stack
        0x8E, 0xD8,                                       // mov ds, ax
        0x66, 0x89, 0x26, SAVE_AREA & 0xFF, SAVE_AREA >> 8,   // mov [save], esp
        0x8C, 0x16, (SAVE_AREA + 4) & 0xFF, (SAVE_AREA + 4) >> 8,   // mov [save+4], ss
        0x8E, 0xD0,                                       // mov ss, ax
        0x66, 0xBC, TEST_SP & 0xFF, TEST_SP >> 8, 0, 0,   // mov esp, TEST_SP
        0x68, SEL(E_DATA) & 0xFF, SEL(E_DATA) >> 8, 0x1F, // push data; pop ds
        0x68, SEL(E_DATA) & 0xFF, SEL(E_DATA) >> 8, 0x07, // push data; pop es
        0x68, SEL(E_DATA) & 0xFF, SEL(E_DATA) >> 8, 0x0F, 0xA9,   // push data; pop gs
        0x36, 0xFF, 0x36, 0x20, 0xFF,                     // push word [ss:IN+0x20]
        0x9D,                                             // popf
        0x66, 0x36, 0xA1, 0x00, 0xFF,                     // mov eax, [ss:IN]
        0x66, 0x36, 0x8B, 0x0E, 0x04, 0xFF,               // mov ecx, [ss:IN+4]
        0x66, 0x36, 0x8B, 0x16, 0x08, 0xFF,               // mov edx
        0x66, 0x36, 0x8B, 0x1E, 0x0C, 0xFF,               // mov ebx
        0x66, 0x36, 0x8B, 0x2E, 0x14, 0xFF,               // mov ebp
        0x66, 0x36, 0x8B, 0x36, 0x18, 0xFF,               // mov esi
        0x66, 0x36, 0x8B, 0x3E, 0x1C, 0xFF,               // mov edi
    };
    a = emit(p, a, pro, sizeof pro);
    unsigned at = a;
    a = emit(p, a, test, len);
    const uint8_t epi[] = {
        0x66, 0x36, 0xA3, 0x40, 0xFF,                     // mov [ss:OUT], eax
        0x66, 0x36, 0x89, 0x0E, 0x44, 0xFF,               // ecx
        0x66, 0x36, 0x89, 0x16, 0x48, 0xFF,               // edx
        0x66, 0x36, 0x89, 0x1E, 0x4C, 0xFF,               // ebx
        0x66, 0x36, 0x89, 0x26, 0x50, 0xFF,               // esp
        0x66, 0x36, 0x89, 0x2E, 0x54, 0xFF,               // ebp
        0x66, 0x36, 0x89, 0x36, 0x58, 0xFF,               // esi
        0x66, 0x36, 0x89, 0x3E, 0x5C, 0xFF,               // edi
        0x9C,                                             // pushf
        0x36, 0x8F, 0x06, 0x60, 0xFF,                     // pop word [ss:OUT+0x20]
        0x36, 0x66, 0x0F, 0xB2, 0x26, SAVE_AREA & 0xFF, SAVE_AREA >> 8,   // lss esp, [ss:save]
        0x66, 0xCB,                                       // o32 retf
    };
    emit(p, a, epi, sizeof epi);
    return at;
}

// The FPU state goes in by FRSTOR before the far call and comes out by
// FNSAVE after it, neither of which waits on what the test left pending.
// NO REGISTER SURVIVES COMPATIBILITY MODE: R8-R15 and the high halves of
// the rest are undefined after it (an Intel host loses them), so what the
// code after the far call needs comes from memory -- and a test may leave
// DF set, which glibc's `rep stosb` memset then runs backwards through.
static void run_native(const uint8_t *fin, uint8_t *fout) {
    static struct { uint32_t off; uint16_t sel; } __attribute__((packed)) fp;
    static uint8_t *out;
    fp.off = 0;
    fp.sel = SEL(E_CODE);
    out = fout;
    uint64_t top = (uint64_t)(uintptr_t)(g_lowstack + 65536 - 64);
    __asm__ volatile(
        "push %%rbx\n push %%rbp\n push %%r12\n push %%r13\n push %%r14\n push %%r15\n"
        "mov %%rsp, %[saved]\n"
        "mov %[top], %%rsp\n"
        "frstor (%[fin])\n"
        "lcall *%[fp]\n"
        "cld\n"
        "mov %[out], %%rax\n"
        "fnsave (%%rax)\n"
        "mov %[saved], %%rsp\n"
        "pop %%r15\n pop %%r14\n pop %%r13\n pop %%r12\n pop %%rbp\n pop %%rbx\n"
        : [saved] "+m"(g_saved_rsp)
        : [top] "r"(top), [fp] "m"(fp), [fin] "r"(fin), [out] "m"(out)
        : "memory", "cc", "rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11",
          "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)");
}

// --- the cases ---------------------------------------------------------------

struct regs { uint16_t r[8], rh[8], flags; };

// The case's expected registers against the CPU's, all 32 bits of each.
static int regs_differ(const struct regs *want, const struct cpu16 *got) {
    for (int i = 0; i < 8; i++)
        if (got->r[i].e != ((uint32_t)want->rh[i] << 16 | want->r[i])) return 1;
    return 0;
}

#define U_AF F_AF
#define U_ALL (F_CF | F_PF | F_AF | F_ZF | F_SF | F_OF)

// The case's prefixes: 66 (a dword where the instruction says a word) and
// 67 (a 32-bit address in a memory operand), set by gen() for the body.
static int g_o32, g_a32;

static unsigned rand_reg_not_sp(void) {
    unsigned r;
    do r = rnd() % 8; while (r == R_SP);
    return r;
}

// A word immediate -- a dword under 66.
static unsigned imm_word(uint8_t *b, unsigned n) {
    for (unsigned i = 0; i < (g_o32 ? 4u : 2u); i++) b[n++] = (uint8_t)rnd();
    return n;
}

// A memory operand that stays inside the segments, ModRM and what follows
// it: [SI], [DI], [BX], [BX+SI+d8], [BP+DI] -- the registers are kept small
// by the caller -- or under 67 [ESI], [EDI], [EBX+d8], [disp32], and SIB
// forms with a scale ([EBX+ESI], [ESI+EDI*2+d8], [EBP+ESI] on the stack,
// [ESI*4+disp32]); their registers' high words are zero.
static unsigned mem_modrm(uint8_t *b, unsigned n, unsigned reg) {
    if (!g_a32) {
        static const uint8_t forms[][2] = { {0, 4}, {0, 5}, {0, 7}, {1, 0}, {0, 3}, {1, 6} };
        unsigned f = rnd() % 6;
        b[n++] = (uint8_t)(forms[f][0] << 6 | reg << 3 | forms[f][1]);
        if (forms[f][0]) b[n++] = (uint8_t)(rnd() % 0x80);
        return n;
    }
    switch (rnd() % 7) {
    case 0: b[n++] = (uint8_t)(reg << 3 | 6); break;                          // [esi]
    case 1: b[n++] = (uint8_t)(reg << 3 | 7); break;                          // [edi]
    case 2: b[n++] = (uint8_t)(0x40 | reg << 3 | 3); b[n++] = (uint8_t)(rnd() % 0x80); break;   // [ebx+d8]
    case 3: {                                                                 // [disp32]
        uint32_t d = rnd() % 0xFF00;
        b[n++] = (uint8_t)(reg << 3 | 5);
        for (int i = 0; i < 4; i++) b[n++] = (uint8_t)(d >> 8 * i);
        break;
    }
    case 4: b[n++] = (uint8_t)(reg << 3 | 4); b[n++] = 0x33; break;           // [ebx+esi]
    case 5:                                                                   // [esi+edi*2+d8]
        b[n++] = (uint8_t)(0x40 | reg << 3 | 4); b[n++] = (uint8_t)(1 << 6 | 7 << 3 | 6);
        b[n++] = (uint8_t)(rnd() % 0x80);
        break;
    default:                                                                  // [ebp+esi], SS
        b[n++] = (uint8_t)(0x40 | reg << 3 | 4); b[n++] = (uint8_t)(0 << 6 | 6 << 3 | 5); b[n++] = 0;
        break;
    }
    return n;
}

// The 386's 0F instructions; returns the body's length.
static int g_sreg32;                 // the case pushes a segment register as a dword: zeros above it, as a
                                     // Pentium's, where this host's CPU may leave the slot's high word

static unsigned gen_0f(uint8_t *b, uint16_t *undef, struct regs *in) {
    unsigned n = 0;
    unsigned r = rand_reg_not_sp();
    int w32 = g_o32;
    // dispatch-ok: one case per 0F family the oracle covers, bounded by the ISA.
    switch (rnd() % 9) {
    case 0:                                               // movzx, movsx
        b[n++] = 0x0F;
        b[n++] = (uint8_t)((rnd() & 1 ? 0xB6 : 0xBE) | (rnd() & 1));
        if (rnd() & 1) b[n++] = (uint8_t)(0xC0 | r << 3 | (rnd() % 8));
        else n = mem_modrm(b, n, r);
        break;
    case 1:                                               // setcc
        b[n++] = 0x0F;
        b[n++] = (uint8_t)(0x90 | (rnd() % 16));
        if (rnd() & 1) b[n++] = (uint8_t)(0xC0 | (rnd() % 8));
        else n = mem_modrm(b, n, 0);
        break;
    case 2: {                                             // bt bts btr btc r/m, r
        static const uint8_t ops[] = { 0xA3, 0xAB, 0xB3, 0xBB };
        b[n++] = 0x0F;
        b[n++] = ops[rnd() % 4];
        if (rnd() % 4) b[n++] = (uint8_t)(0xC0 | (rnd() % 8) << 3 | r);
        else {                                            // the bit offset in BX, SI or DI: small, positive
            static const uint8_t offs[] = { R_BX, R_SI, R_DI };
            unsigned o = offs[rnd() % 3];
            in->rh[o] = 0;
            n = mem_modrm(b, n, o);
        }
        *undef = F_OF | F_SF | F_AF | F_PF | F_ZF;
        break;
    }
    case 3:                                               // bt bts btr btc r/m, imm8
        b[n++] = 0x0F;
        b[n++] = 0xBA;
        if (rnd() & 1) b[n++] = (uint8_t)(0xC0 | (4 + rnd() % 4) << 3 | r);
        else n = mem_modrm(b, n, 4 + rnd() % 4);
        b[n++] = (uint8_t)rnd();
        *undef = F_OF | F_SF | F_AF | F_PF | F_ZF;
        break;
    case 4: {                                             // shld, shrd: by imm8 or CL, a word no further than 16
        int cl = rnd() & 1;
        unsigned count = rnd() % (w32 ? 32 : 17);
        b[n++] = 0x0F;
        b[n++] = (uint8_t)((rnd() & 1 ? 0xA4 : 0xAC) | cl);
        unsigned rm = rand_reg_not_sp();
        if (cl && rm == R_CX) rm = R_DX;
        if (rnd() % 3) b[n++] = (uint8_t)(0xC0 | (rnd() % 8) << 3 | rm);
        else n = mem_modrm(b, n, rnd() % 8);              // the word or dword in memory
        if (cl) in->r[R_CX] = (uint16_t)((in->r[R_CX] & 0xFF00) | count);
        else b[n++] = (uint8_t)count;
        *undef = U_AF;
        if (count != 1) *undef |= F_OF;
        break;
    }
    case 5:                                               // bsf, bsr; a zero source sometimes
        b[n++] = 0x0F;
        b[n++] = (uint8_t)(0xBC | (rnd() & 1));
        {
            unsigned src = rand_reg_not_sp();
            if (rnd() % 4 == 0) { in->r[src] = 0; in->rh[src] = 0; }
            b[n++] = (uint8_t)(0xC0 | r << 3 | src);
        }
        *undef = F_CF | F_OF | F_SF | F_AF | F_PF;
        break;
    case 6:                                               // imul r, r/m
        b[n++] = 0x0F;
        b[n++] = 0xAF;
        if (rnd() & 1) b[n++] = (uint8_t)(0xC0 | r << 3 | (rnd() % 8));
        else n = mem_modrm(b, n, r);
        *undef = F_SF | F_ZF | F_AF | F_PF;
        break;
    case 7:                                               // jcc near over `inc ax`
        b[n++] = 0x0F;
        b[n++] = (uint8_t)(0x80 | (rnd() % 16));
        b[n++] = 1;
        b[n++] = 0;
        if (w32) { b[n++] = 0; b[n++] = 0; }
        b[n++] = 0x40;
        break;
    default:                                              // push gs, pop its word into a register
        b[n++] = 0x0F;
        b[n++] = 0xA8;
        g_sreg32 = w32;
        if (g_use32 && w32) b[n++] = 0x66;
        b[n++] = (uint8_t)(0x58 | r);
        if (g_use32 && w32) {                             // lea esp, [esp + 2]: past the slot's high word
            static const uint8_t lea[] = { 0x8D, 0x64, 0x24, 0x02 };
            memcpy(b + n, lea, sizeof lea);
            n += sizeof lea;
        }
        break;
    }
    return n;
}

// One test instruction's body (after its prefixes) into b; returns its
// length and the flags it leaves undefined in *undef.
static unsigned gen_body(uint8_t *b, uint16_t *undef, struct regs *in, unsigned kind) {
    unsigned n = 0;
    int w = rnd() & 1;
    // dispatch-ok: one case per instruction family the oracle covers, bounded by the ISA.
    switch (kind) {
    case 0: case 1: {                                     // ALU reg,reg / reg,mem
        unsigned op = (rnd() % 8) << 3 | (rnd() % 4);
        w = op & 1;
        unsigned reg = rnd() % 8, rm = rnd() % 8;
        int dest_is_rm = !(op & 2);
        if (w && ((dest_is_rm && rm == R_SP) || (!dest_is_rm && reg == R_SP))) { rm = R_AX; reg = R_BX; }
        b[n++] = (uint8_t)op;
        if (rnd() & 1) b[n++] = (uint8_t)(0xC0 | reg << 3 | rm);
        else {
            if (w && reg == R_SP) reg = R_AX;
            n = mem_modrm(b, n, reg);
        }
        if ((op >> 3) == 1 || (op >> 3) == 4 || (op >> 3) == 6) *undef = U_AF;
        break;
    }
    case 2: {                                             // ALU acc,imm / group 1
        unsigned op = (rnd() % 8);
        if (rnd() & 1) {
            b[n++] = (uint8_t)(op << 3 | 4 | w);
            if (w) n = imm_word(b, n);
            else b[n++] = (uint8_t)rnd();
        } else {
            uint8_t opc = (uint8_t)(0x80 | (rnd() % 4));
            if (opc == 0x82) opc = 0x80;
            unsigned rm = rnd() % 8;
            if ((opc & 1) && rm == R_SP) rm = R_DX;
            b[n++] = opc;
            b[n++] = (uint8_t)(0xC0 | op << 3 | rm);
            if (opc == 0x81) n = imm_word(b, n);
            else b[n++] = (uint8_t)rnd();
        }
        if (op == 1 || op == 4 || op == 6) *undef = U_AF;
        break;
    }
    case 3: {                                             // inc/dec
        unsigned r = rand_reg_not_sp();
        b[n++] = (uint8_t)((rnd() & 1 ? 0x40 : 0x48) | r);
        break;
    }
    case 4: {                                             // shifts and rotates
        unsigned op = rnd() % 8, rm = rand_reg_not_sp(), form = rnd() % 3;
        uint8_t opc = form == 0 ? (uint8_t)(0xC0 | w) : form == 1 ? (uint8_t)(0xD0 | w) : (uint8_t)(0xD2 | w);
        b[n++] = opc;
        b[n++] = (uint8_t)(0xC0 | op << 3 | rm);
        unsigned count = form == 1 ? 1 : form == 0 ? rnd() % 40 : (uint8_t)in->r[R_CX];
        if (form == 0) b[n++] = (uint8_t)count;
        if (form == 2 && rm == R_CX) { b[1] = (uint8_t)(0xC0 | op << 3 | R_DX); }
        count &= 0x1F;
        *undef = U_AF;
        if (count != 1) *undef |= F_OF;
        unsigned bits = w ? (g_o32 ? 32 : 16) : 8;
        if ((op == 4 || op == 5 || op == 6) && count >= bits) *undef |= F_CF;
        if (op < 4 && count == 0) *undef = 0;
        break;
    }
    case 5: {                                             // group 3
        unsigned op = rnd() % 8;
        unsigned rm = rand_reg_not_sp();
        b[n++] = (uint8_t)(0xF6 | w);
        b[n++] = (uint8_t)(0xC0 | op << 3 | rm);
        if (op <= 1) {
            if (w) n = imm_word(b, n);
            else b[n++] = (uint8_t)rnd();
            *undef = U_AF;
        }
        if (op == 4 || op == 5) *undef = F_SF | F_ZF | F_AF | F_PF;
        if (op >= 6) *undef = U_ALL;
        break;
    }
    case 6: {                                             // mov forms
        unsigned r = rand_reg_not_sp();
        switch (rnd() % 4) {
        case 0: b[n++] = (uint8_t)(0xB8 | r); n = imm_word(b, n); break;
        case 1: b[n++] = (uint8_t)(0xB0 | (rnd() % 8)); b[n++] = (uint8_t)rnd(); break;
        case 2: {
            uint8_t op = (uint8_t)(0x88 | (rnd() % 4));
            b[n++] = op;
            if ((op & 3) == 3 && r == R_SP) r = R_AX;
            n = mem_modrm(b, n, op & 2 ? r : rnd() % 8);
            break;
        }
        default:                                          // lea
            b[n++] = 0x8D;
            n = mem_modrm(b, n, r);
            break;
        }
        break;
    }
    case 7: {                                             // xchg, cbw/cwde, cwd/cdq, flags ops
        static const uint8_t ones[] = { 0x98, 0x99, 0x9E, 0x9F, 0xF5, 0xF8, 0xF9, 0xFC, 0xFD, 0xD6,
                                        0x91, 0x92, 0x93, 0x95, 0x96, 0x97 };
        b[n++] = ones[rnd() % sizeof ones];
        break;
    }
    case 8: {                                             // BCD
        static const uint8_t bcd[] = { 0x27, 0x2F, 0x37, 0x3F, 0xD4, 0xD5 };
        uint8_t op = bcd[rnd() % 6];
        b[n++] = op;
        if (op == 0xD4 || op == 0xD5) b[n++] = (uint8_t)(rnd() % 2 ? 10 : 1 + rnd() % 255);
        *undef = op == 0x27 || op == 0x2F ? F_OF
               : op == 0x37 || op == 0x3F ? (F_OF | F_SF | F_ZF | F_PF)
               : (F_OF | F_AF | F_CF);
        break;
    }
    case 9: {                                             // string ops: SI and DI clear of either end
        static const uint8_t s[] = { 0xA4, 0xA5, 0xA6, 0xA7, 0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF };
        unsigned pre = rnd() % 3;
        if (pre) b[n++] = pre == 1 ? 0xF3 : 0xF2;
        b[n++] = s[rnd() % sizeof s];
        in->r[R_CX] = (uint16_t)(rnd() % 40);
        in->r[R_SI] = (uint16_t)(0x200 + rnd() % 0x7000);
        in->r[R_DI] = (uint16_t)(0x200 + rnd() % 0x7000);
        // One in four a few bytes apart: two ranges this small overlap by chance once in 50,000 cases.
        if (rnd() % 4 == 0) in->r[R_DI] = (uint16_t)(in->r[R_SI] + rnd() % 64 - 32);
        in->rh[R_CX] = in->rh[R_SI] = in->rh[R_DI] = 0;
        break;
    }
    case 10: {                                            // push/pop pairs
        unsigned a = rand_reg_not_sp(), z = rand_reg_not_sp();
        switch (rnd() % (g_use32 ? 7 : 6)) {
        case 0: b[n++] = (uint8_t)(0x50 | a); b[n++] = (uint8_t)(0x58 | z); break;
        case 1: b[n++] = 0x6A; b[n++] = (uint8_t)rnd(); b[n++] = (uint8_t)(0x58 | z); break;
        case 2: b[n++] = 0x68; n = imm_word(b, n); b[n++] = (uint8_t)(0x58 | z); break;
        case 3: b[n++] = 0x9C; b[n++] = (uint8_t)(0x58 | z); break;   // pushf: the flags, IF and bit 1 set
        case 4: b[n++] = 0x60; b[n++] = 0x61; break;
        case 5:                                           // popa from eight pushed immediates: each its own
            for (int k = 0; k < 9; k++) {                 // register, SP's skipped; gen()'s 66 is the first's
                if (k && g_o32 != g_use32) b[n++] = 0x66;
                if (k == 8) b[n++] = 0x61;
                else { b[n++] = 0x68; n = imm_word(b, n); }
            }
            break;
        default: {                                        // push, push, pop [esp] / [esp+d]: ESP moves first
            unsigned d = rnd() % 3 * 4;
            b[n++] = 0x6A; b[n++] = (uint8_t)rnd();
            b[n++] = 0x6A; b[n++] = (uint8_t)rnd();
            b[n++] = 0x8F;
            if (d) { b[n++] = 0x44; b[n++] = 0x24; b[n++] = (uint8_t)d; }
            else { b[n++] = 0x04; b[n++] = 0x24; }
            break;
        }
        }
        break;
    }
    case 11: {                                            // conditional jumps over `inc ax`
        uint8_t op = rnd() % 4 ? (uint8_t)(0x70 | (rnd() % 16)) : (uint8_t)(0xE0 + rnd() % 4);
        b[n++] = op;
        b[n++] = 1;
        b[n++] = 0x40;
        break;
    }
    case 12: {                                            // imul r, rm, imm
        unsigned r = rand_reg_not_sp();
        int big = rnd() & 1;
        b[n++] = big ? 0x69 : 0x6B;
        b[n++] = (uint8_t)(0xC0 | r << 3 | (rnd() % 8));
        if (big) n = imm_word(b, n);
        else b[n++] = (uint8_t)rnd();
        *undef = F_SF | F_ZF | F_AF | F_PF;
        break;
    }
    case 13: {                                            // xlat, test r/m, xchg r/m
        switch (rnd() % 3) {
        case 0: b[n++] = 0xD7; break;
        case 1:
            b[n++] = (uint8_t)(0x84 | w);
            b[n++] = (uint8_t)(0xC0 | (rnd() % 64));
            *undef = U_AF;
            break;
        default: {
            unsigned a = rand_reg_not_sp(), z = rand_reg_not_sp();
            b[n++] = (uint8_t)(0x86 | w);
            b[n++] = (uint8_t)(0xC0 | a << 3 | z);
            break;
        }
        }
        break;
    }
    case 20:                                              // call a ret, then jump over it
        b[n++] = 0xE8; b[n++] = 2; b[n++] = 0;
        b[n++] = 0xEB; b[n++] = 1;
        b[n++] = 0xC3;
        break;
    case 21: {                                            // segment loads, and an access after one
        unsigned r = rand_reg_not_sp();
        switch (rnd() % 5) {
        case 0: b[n++] = 0x1E; b[n++] = 0x07; break;                              // push ds; pop es
        case 1: b[n++] = 0x16; b[n++] = 0x07; b[n++] = 0x26; b[n++] = 0x8B; n = mem_modrm(b, n, r); break;   // push ss; pop es; mov r, es:[m]
        case 2: b[n++] = 0x8C; b[n++] = 0xD8; b[n++] = 0x8E; b[n++] = 0xC0; break;   // mov ax, ds; mov es, ax
        case 3: b[n++] = 0x8C; n = mem_modrm(b, n, rnd() % 4); break;              // mov [m], es/cs/ss/ds
        default: b[n++] = 0x8C; b[n++] = (uint8_t)(0xC0 | (rnd() % 4) << 3 | r); break;   // mov r, sreg
        }
        break;
    }
    case 24: {                                            // DS and FLAGS loaded through the stack (any JIT mode)
        unsigned r = rand_reg_not_sp(), at = 0x100 + rnd() % 0x1000;
        switch (rnd() % 3) {
        case 0:                                           // push ss; pop ds; mov r, [at]: a new DS's base
            b[n++] = 0x16; b[n++] = 0x1F; b[n++] = 0x8B;
            if (g_use32) { b[n++] = (uint8_t)(r << 3 | 5); for (int i = 0; i < 4; i++) b[n++] = (uint8_t)(at >> 8 * i); }
            else { b[n++] = (uint8_t)(r << 3 | 6); b[n++] = (uint8_t)at; b[n++] = (uint8_t)(at >> 8); }
            break;
        case 1: {                                         // push IOPL 3 | flags; popf; pushf; pop r
            uint32_t f = 0x3200 | (rnd() & 0x0CD5);
            b[n++] = 0x68;
            for (int i = 0; i < (g_use32 ? 4 : 2); i++) b[n++] = (uint8_t)(f >> 8 * i);
            b[n++] = 0x9D; b[n++] = 0x9C; b[n++] = (uint8_t)(0x58 | r);
            break;
        }
        default:                                          // cli; pushf; pop r; sti
            b[n++] = 0xFA; b[n++] = 0x9C; b[n++] = (uint8_t)(0x58 | r); b[n++] = 0xFB;
            break;
        }
        break;
    }
    case 23: {                                            // a loop: mov cx, 1-20, then the loop
        static const uint8_t loops[][7] = {
            { 4, 0x01, 0xD8, 0xE2, 0xFC },                   // l: add ax, bx; loop l
            { 3, 0x49, 0x75, 0xFD },                         // l: dec cx; jnz l
            { 6, 0x03, 0x07, 0x43, 0x43, 0xE2, 0xFA },       // l: add ax, [bx]; inc bx; inc bx; loop l
        };
        const uint8_t *l = loops[rnd() % 3];
        b[n++] = 0xB9; b[n++] = (uint8_t)(1 + rnd() % 20); b[n++] = 0;
        for (unsigned i = 1; i <= l[0]; i++) b[n++] = l[i];
        break;
    }
    case 22: {                                            // an ES operand
        static const uint8_t ops[] = { 0x8B, 0x89, 0x03, 0x29, 0x88, 0x3A };
        uint8_t op = ops[rnd() % sizeof ops];
        b[n++] = 0x26;
        b[n++] = op;
        n = mem_modrm(b, n, op & 1 ? rand_reg_not_sp() : rnd() % 8);
        break;
    }
    case 14: {                                            // enter/leave
        b[n++] = 0xC8;
        b[n++] = (uint8_t)(rnd() % 64);
        b[n++] = 0;
        b[n++] = (uint8_t)(rnd() % 3);
        b[n++] = 0xC9;
        break;
    }
    case 15: {                                            // group 1 on memory, inc/dec memory
        if (rnd() & 1) {
            uint8_t op = (uint8_t)(0x80 | (rnd() & 1));
            unsigned reg = rnd() % 8;
            b[n++] = op;
            n = mem_modrm(b, n, reg);
            if (op & 1) n = imm_word(b, n);
            else b[n++] = (uint8_t)rnd();
            if (reg == 1 || reg == 4 || reg == 6) *undef = U_AF;
        } else {
            b[n++] = (uint8_t)(0xFE | w);
            n = mem_modrm(b, n, rnd() % 2);
        }
        break;
    }
    default:
        n = gen_0f(b, undef, in);
        break;
    }
    return n;
}

// One test instruction: its prefixes -- sometimes 66, 67 or a GS
// override -- then the body.
static int g_seq;                    // `32 jit seq`: Win386's shapes -- 32-bit addresses, no GS
static int g_privileged;             // this case CLIs or POPFs IOPL: the interpreter is its oracle, not ring 3

static unsigned gen(uint8_t *b, uint16_t *undef, struct regs *in) {
    // 16-bit code through the JIT adds what 16-bit programs are made of: near calls and returns,
    // segment loads, ES operands, loops back to their own start -- without prefixes, which would
    // make the call a 32-bit one.
    // ...and both sizes the loads of DS and FLAGS real mode translates itself (kind 24).
    unsigned kind = rnd() % (g_jit && !g_use32 ? 25 : g_jit ? 21 : 20), n = 0;
    if (g_jit && g_use32 && kind == 20) kind = 24;
    g_privileged = kind == 24;
    *undef = 0;
    if (kind >= 20) {
        g_o32 = g_a32 = 0;
        return gen_body(b, undef, in, kind);
    }
    g_o32 = kind != 8 && rnd() % 3 == 0;                  // BCD has no operand size
    g_a32 = g_seq ? g_use32 : rnd() % 4 == 0;             // sequences: the addresses their programs use
    if (g_a32) {                                          // what a 32-bit address may be made of
        in->rh[R_BX] = in->rh[R_SI] = in->rh[R_DI] = in->rh[R_BP] = 0;
        if (kind == 9 || kind == 11) in->rh[R_CX] = (uint16_t)(rnd() % 2);   // ECX counts under 67
    }
    if (g_o32 != g_use32) b[n++] = 0x66;              // in a 32-bit segment, 66 asks for the WORD
    if (g_a32 != g_use32) b[n++] = 0x67;
    if (!g_seq && rnd() % 8 == 0) b[n++] = 0x65;
    return n + gen_body(b + n, undef, in, kind);
}

// --- the x87 cases ---------------------------------------------------------

// One ESC instruction, sometimes behind a segment override, sometimes
// followed by FNSTSW AX (which does not wait, so a pending exception is
// read, not raised). A 32-bit segment's are 16-bit addresses (67) or, in
// half the cases, its own 32-bit ones, which translated 32-bit code takes;
// the environment's layout is 32-bit either way. A sequence's (`seq`) are
// FWAIT now and then, and never a lone FNSTSW AX.
static unsigned gen_x87(uint8_t *b, struct regs *in) {
    unsigned n = 0;
    if (g_seq && rnd() % 16 == 0) { b[n++] = 0x9B; return n; }
    g_a32 = g_use32 && (g_seq || rnd() & 1);
    if (g_a32) in->rh[R_BX] = in->rh[R_SI] = in->rh[R_DI] = in->rh[R_BP] = 0;
    else if (g_use32) b[n++] = 0x67;
    if (rnd() % 8 == 0) b[n++] = rnd() & 1 ? 0x26 : 0x36;
    b[n++] = (uint8_t)(0xD8 + rnd() % 8);
    if (rnd() & 1) b[n++] = (uint8_t)(0xC0 + rnd() % 64);
    else n = mem_modrm(b, n, rnd() % 8);
    if (rnd() % 4 == 0) { b[n++] = 0xDF; b[n++] = 0xE0; }
    return n;
}

// An 80-bit value of a random class: ordinary numbers near 1, the edges
// of double's and float's range (so stores overflow and underflow),
// zeros, denormals, infinities, NaNs and a few unsupported encodings.
static void rand_ext(uint8_t *p) {
    uint64_t m = (uint64_t)rnd() << 32 | rnd();
    unsigned e, cls = rnd() % 10;
    switch (cls) {
    case 0: e = 0; m = 0; break;
    case 1: e = 0; m &= ~(1ull << 63); break;                      // denormal
    case 2: e = 0x7FFF; m = 1ull << 63; break;                     // infinity
    case 3: e = 0x7FFF; m |= 1ull << 63; break;                    // NaN
    case 4: e = 0x43FE + rnd() % 4; m |= 1ull << 63; break;        // past double
    case 5: e = 0x3BFF - rnd() % 64; m |= 1ull << 63; break;       // under double
    case 6: e = 0x407E + rnd() % 4; m |= 1ull << 63; break;        // past float
    case 7: e = rnd() & 0x7FFF; break;                             // anything
    default: e = 0x3FFF - 32 + rnd() % 64; m |= 1ull << 63; break;
    }
    if (rnd() & 1) e |= 0x8000;
    memcpy(p, &m, 8);
    p[8] = (uint8_t)e;
    p[9] = (uint8_t)(e >> 8);
}

// FNSAVE's image: random registers, tags, TOP, condition codes and control
// word; the sticky flags only ever masked ones, as a state that has not
// trapped yet is.
static void rand_x87(uint8_t *img) {
    memset(img, 0, 108);
    uint16_t cw = (uint16_t)((rnd() & 0x1F3F) | 0x0040);
    if ((cw & 0x0300) == 0x0100) cw ^= 0x0100;                     // PC 01 is reserved
    if (rnd() % 3) cw |= 0x3F;                                     // mostly masked
    uint16_t sw = (uint16_t)(rnd() & 0x4700 & 0xFFFF) | (uint16_t)((rnd() % 8) << 11);
    sw |= (uint16_t)(rnd() & cw & 0x3F);
    if (sw & 0x01) sw |= rnd() & 0x40;
    uint16_t tw = 0;
    for (int i = 0; i < 8; i++) tw |= (uint16_t)((rnd() % 4 == 0 ? 3 : 0) << (2 * i));
    memcpy(img + 0, &cw, 2);
    memcpy(img + 4, &sw, 2);
    memcpy(img + 8, &tw, 2);
    for (int i = 0; i < 8; i++) rand_ext(img + 28 + 10 * i);
}

// An x87 operand in the stack segment's top, where the native run keeps its registers (IN_BLOCK,
// OUT_BLOCK) and the host's ESP and SS (SAVE_AREA), reads what the interpreter's copy never had --
// a different value each run. Such a case judges nothing. The operand is where w16's FDS:FDP says.
static int x87_reads_harness(const struct cpu16 *c) {
    return c->x87.fds == SEL(E_STACK) && c->x87.fdp + 10 > CMP_STACK;
}

static uint16_t w16at(const uint8_t *p, unsigned at) { return (uint16_t)(p[at] | p[at + 1] << 8); }

// What a later Intel host's FNSAVE no longer stores, though a 387 did and
// w16 does: CPUID 7's EBX bit 13, FCS and FDS always 0; bit 6, FDP (and
// with it FOP) kept only for an unmasked exception.
static int g_no_fcs_fds, g_fdp_on_exception;

static void host_x87_quirks(void) {
    unsigned a, b, c, d;
    if (!__get_cpuid_count(7, 0, &a, &b, &c, &d)) return;
    g_no_fcs_fds = (b >> 13) & 1;
    g_fdp_on_exception = (b >> 6) & 1;
}

// The two FNSAVE images: control, status and tag words, the registers,
// and the last instruction's and operand's pointers (the native test ran
// `at` bytes into its code segment) -- those the host stores.
static int x87_differs(const uint8_t *cpu, const uint8_t *w16, unsigned at, unsigned len) {
    if (w16at(cpu, 0) != w16at(w16, 0) || w16at(cpu, 4) != w16at(w16, 4) || w16at(cpu, 8) != w16at(w16, 8))
        return 1;
    if (memcmp(cpu + 28, w16 + 28, 80)) return 1;
    uint16_t ip = w16at(cpu, 12);
    int in_test = w16at(w16, 16) == SEL(E_CODE) && w16at(w16, 12) < len;   // else a loaded value
    if (ip != (in_test ? (uint16_t)(w16at(w16, 12) + at) : w16at(w16, 12))) return 1;
    if (!g_no_fcs_fds && (w16at(cpu, 16) != w16at(w16, 16) || w16at(cpu, 24) != w16at(w16, 24))) return 1;
    if (g_fdp_on_exception && !(w16at(cpu, 4) & 0x80)) return 0;
    return (w16at(cpu, 18) & 0x7FF) != w16at(w16, 18) || w16at(cpu, 20) != w16at(w16, 20);
}

static void x87_print(const uint8_t *p) {
    printf("cw %04x sw %04x tw %04x ip %04x cs %04x op %03x dp %04x ds %04x\n          ", w16at(p, 0),
           w16at(p, 4), w16at(p, 8), w16at(p, 12), w16at(p, 16), w16at(p, 18) & 0x7FF, w16at(p, 20), w16at(p, 24));
    for (int i = 0; i < 8; i++) {
        for (int j = 9; j >= 0; j--) printf("%02x", p[28 + 10 * i + j]);
        printf(i == 3 ? "\n          " : " ");
    }
    printf("\n");
}

// Where two images first differ, and eight bytes from there in each.
static void first_difference(const char *what, const uint8_t *cpu, const uint8_t *w16, unsigned n) {
    unsigned i = 0;
    while (i < n && cpu[i] == w16[i]) i++;
    if (i == n) return;
    printf("  %s differs at %04x: cpu", what, i);
    for (unsigned k = i; k < i + 8 && k < n; k++) printf(" %02x", cpu[k]);
    printf(", w16");
    for (unsigned k = i; k < i + 8 && k < n; k++) printf(" %02x", w16[k]);
    printf("\n");
}

static void dis(const uint8_t *b, unsigned n, char *out) {
    out[0] = 0;
    for (unsigned i = 0; i < n; i++) sprintf(out + 3 * i, "%02X ", b[i]);
}

// `fuzz N`: random BYTES as code, random registers and selectors, a
// thunk that pops random amounts -- run under ASan/UBSan by the wrapper.
// The interpreter must fault or finish; never touch memory outside the
// segments' buffers.
static int fuzz_thunk(struct cpu16 *c, uint16_t sel, uint16_t off) {
    (void)c; (void)sel;
    return off & 1 ? -1 : (int)(off % 40);
}

static int fuzz_int(struct cpu16 *c, uint8_t n) {
    if (n == 0x21 && (c->r[R_AX].w >> 8) == 0x4C) { c->exited = 1; return 0; }
    return n & 1 ? 0 : -1;
}

// Port I/O from random code: reads answer at random, and every 16th access flushes the JIT from
// inside the call-out, as a VGA mode switch does -- which ASan watches the dispatcher survive.
static unsigned g_fuzz_io;
static int fuzz_io(struct cpu16 *c, uint16_t port, unsigned size, int out, uint32_t *val) {
    (void)port; (void)size;
    if (!out) *val = rnd();
    if (++g_fuzz_io % 16 == 0 && c->jit) jit16_flush(c);
    return 0;
}

// `n` bytes that END at a PROT_NONE page: translated code is not instrumented, so an access the
// JIT let past a segment's end must fault where ASan cannot see it.
static uint8_t *guarded(size_t n) {
    size_t span = (n + 4095) & ~(size_t)4095;
    uint8_t *p = mmap(0, span + 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED || mprotect(p + span, 4096, PROT_NONE) != 0) { perror("guarded"); exit(2); }
    return p + span - n;
}

static int fuzz(unsigned cases, int jit) {
    static uint8_t s_code[0x400], s_data[0x300], s_stack[0x200], s_arena[0x1000];
    uint8_t *code = s_code, *data = s_data, *stack = s_stack, *arena = s_arena;
    struct jit16 *jj = 0;
    uint8_t *jlines = 0, *jsmc = 0;
    if (jit) {
        // The JIT translates random bytes at their first arrival, and every case starts it again.
        code = guarded(sizeof s_code);
        data = guarded(sizeof s_data);
        stack = guarded(sizeof s_stack);
        arena = guarded(sizeof s_arena);
        struct cpu16 t;
        memset(&t, 0, sizeof t);
        t.lin = arena;
        t.lin_size = sizeof s_arena;
        if (jit16_init(&t, 1) < 0) { fprintf(stderr, "no JIT\n"); return 2; }
        jj = t.jit;
        jlines = t.jit_lines;
        jsmc = t.jit_smc;
    }
    unsigned faults = 0, exits = 0, budget = 0;
    for (unsigned k = 0; k < cases; k++) {
        struct cpu16 c;
        memset(&c, 0, sizeof c);
        c.jit = jj;
        c.jit_lines = jlines;
        c.jit_smc = jsmc;
        memset(g_desc, 0, sizeof g_desc);
        c.desc = g_desc;
        c.thunk = fuzz_thunk;
        c.intr = fuzz_int;
        c.io = fuzz_io;
        for (unsigned i = 0; i < sizeof s_code; i++) code[i] = (uint8_t)rnd();
        for (unsigned i = 0; i < sizeof s_data; i++) data[i] = (uint8_t)rnd();
        // Small segments with odd limits, so the limit checks are what holds.
        g_desc[1] = (struct cpu16_desc){ .base = code, .limit = sizeof s_code - 1, .kind = D_CODE, .owner = 1 };
        uint32_t dlim = sizeof s_data - 1 - (rnd() % 64);
        uint8_t *dseg = jj ? data + sizeof s_data - (dlim + 1) : data;   // its limit AT the guard page
        // Translated 16-bit code reaches only segments inside the arena: half the time the data
        // segment and the stack are there too, ending at its guard page.
        int in_arena = jj && (rnd() & 1);
        if (in_arena) dseg = arena + sizeof s_arena - (dlim + 1);
        g_desc[2] = (struct cpu16_desc){ .base = dseg, .limit = dlim, .kind = D_DATA, .owner = 2 };
        g_desc[3] = (struct cpu16_desc){ .base = in_arena ? arena + sizeof s_arena - sizeof s_stack : stack,
                                         .limit = sizeof s_stack - 1, .kind = D_DATA, .owner = 3 };
        g_desc[4] = (struct cpu16_desc){ .base = 0, .limit = 0xFFFF, .kind = D_THUNK, .owner = 0 };
        g_desc[5] = (struct cpu16_desc){ .base = code, .limit = sizeof s_code - 1, .kind = D_CODE, .owner = 1 };
        // Half the cases in 32-bit segments, and a FLAT selector: a linear base anywhere, a 4 GiB limit,
        // over a small arena -- only the arena bound keeps it in.
        c.lin = arena;
        c.lin_size = sizeof s_arena;
        c.lin_origin = 0x80000000u;
        g_desc[6] = (struct cpu16_desc){ .lin = 0x80000000u + rnd() % 0x2000 - 0x800, .limit = 0xFFFFFFFFu,
                                         .kind = D_DATA, .flags = CPU16_DF_LIN, .owner = 6 };
        if (rnd() & 1) {
            g_desc[1].flags = g_desc[5].flags = CPU16_DF_BIG;
            if (rnd() & 1) g_desc[3].flags = CPU16_DF_BIG;
        }
        for (int i = 0; i < 8; i++) { uint16_t lo = (uint16_t)rnd(), hi = (uint16_t)rnd(); c.r[i].e = (uint32_t)hi << 16 | lo; }
        c.r[R_SP].w = (uint16_t)(rnd() % 0x220);
        c.sreg[S_CS] = SEL(1);
        c.sreg[S_DS] = SEL(rnd() % 7);
        c.sreg[S_ES] = SEL(rnd() % 7);
        c.sreg[S_SS] = SEL(3);
        c.sreg[S_FS] = SEL(rnd() % 7);
        c.sreg[S_GS] = SEL(rnd() % 7);
        c.ip = (uint16_t)(rnd() % sizeof s_code);
        c.flags = (uint16_t)(rnd() & 0x0FD5);
        if (jj) jit16_flush(&c);
        cpu16_run(&c, 2000);
        if (c.exited) exits++;
        else if (c.fault == FAULT_LIMIT) budget++;
        else faults++;
    }
    printf("fuzz %u: %u faulted, %u exited, %u ran out of steps", cases, faults, exits, budget);
    if (jj) {
        struct cpu16 t;
        memset(&t, 0, sizeof t);
        t.jit = jj;
        t.jit_lines = jlines;
        t.jit_smc = jsmc;
        t.lin = arena;
        t.lin_size = sizeof s_arena;
        const struct jit16_stats *s = jit16_stats(&t);
        printf(", %llu blocks translated, %llu instructions run in them", (unsigned long long)s->blocks,
               (unsigned long long)s->run_insns);
        jit16_free(&t);
    }
    printf("\n");
    return 0;
}

// The case again, TWICE (`32 jit`): interpreted, and translated -- the block from EIP 0, what it
// left untranslated interpreted -- over the same memory, and everything compared: registers,
// flags but the undefined ones, data, stack; or, where the interpreter faults, the same fault at
// the same instruction. Its own runs rather than the native one's, because the segments here are
// the JIT's cases, not the CPU's: one of three shapes a case at a time --
//   0  base-pointer segments, the data segment's limit low enough that operands reach it;
//   1  DS a FLAT selector (a linear base, a 4 GiB limit) over an arena that ends where the
//      operands do, so the arena's bound is what holds -- a Win386 program's shape;
//   2  DS an ordinary segment INSIDE the arena (its base in it), whose stores the code-line test
//      watches -- and half the time the code itself in the arena, INSIDE the data's reach, so a
//      store may rewrite the block that is running (the interpreter's bytes are the truth).
// 1 when they differ (printed).
static unsigned g_jit_ran, g_jit_insns, g_jit_shape[3];
static uint32_t g_jrng = 7;
static uint32_t jrnd(void) { g_jrng ^= g_jrng << 13; g_jrng ^= g_jrng >> 17; g_jrng ^= g_jrng << 5; return g_jrng; }
#define JARENA 0x20000u
static uint8_t g_arena_i[JARENA], g_arena_j[JARENA];
static uint8_t g_jidata[0x10000], g_jistack[0x10000], g_jicode[0x10000];
static struct cpu16 g_jca;           // the arena shapes' JIT: its code-line map over g_arena_j

// Code in the data's reach may have its HLT overwritten by a store, so there the code segment ENDS
// with the case: past it neither run goes on, which is where the interpreter's loop stops.
static void jit_case_setup(struct cpu16 *c, struct cpu16_desc *desc, int shape, uint32_t dlim, uint32_t at,
                           uint32_t code_at, unsigned len, uint8_t *arena, uint8_t *data, uint8_t *stack,
                           uint8_t *code, const struct regs *in, const uint8_t *fin) {
    desc[E_CODE] = (struct cpu16_desc){ .base = code_at ? arena + code_at : code, .limit = code_at ? len - 1 : 0xFFFF,
                                        .kind = D_CODE, .owner = 1, .flags = CPU16_DF_BIG };
    if (shape == 0) desc[E_DATA] = (struct cpu16_desc){ .base = data, .limit = dlim, .kind = D_DATA, .owner = 2 };
    else if (shape == 1)
        desc[E_DATA] = (struct cpu16_desc){ .lin = 0x80000000u + at, .limit = 0xFFFFFFFFu, .kind = D_DATA,
                                            .flags = CPU16_DF_LIN, .owner = 2 };
    else desc[E_DATA] = (struct cpu16_desc){ .base = arena + at, .limit = dlim, .kind = D_DATA, .owner = 2 };
    desc[E_STACK] = (struct cpu16_desc){ .base = stack, .limit = 0xFFFF, .kind = D_DATA, .owner = 3, .flags = CPU16_DF_BIG };
    c->desc = desc;
    if (shape) { c->lin = arena; c->lin_size = JARENA; c->lin_origin = 0x80000000u; }
    for (int i = 0; i < 8; i++) c->r[i].e = (uint32_t)in->rh[i] << 16 | in->r[i];
    c->flags = in->flags;
    c->sreg[S_CS] = SEL(E_CODE);
    c->sreg[S_DS] = c->sreg[S_ES] = c->sreg[S_GS] = SEL(E_DATA);
    c->sreg[S_SS] = SEL(E_STACK);
    c->cs32 = 1;
    c->ip = 0;
    cpu16_x87_load(c, fin);
}

// The x87 after the interpreted and the translated run: the whole image, the instruction and
// operand pointers included -- translated code keeps them itself. Saving parks both states.
static int x87_jit_differs(struct cpu16 *ci, struct cpu16 *cj, uint8_t *fi, uint8_t *fj) {
    cpu16_x87_save(ci, fi);
    cpu16_x87_save(cj, fj);
    return memcmp(fi, fj, 108) != 0;
}

static void x87_jit_print(const uint8_t *fi, const uint8_t *fj) {
    if (!memcmp(fi, fj, 108)) return;
    printf("  fpu w16  ");
    x87_print(fi);
    printf("  fpu jit  ");
    x87_print(fj);
}

// A device's window at the arena's end (the 3D card's place, whose check translated code merges with the
// arena's bound): the arena's own bytes, each inverted, so an access that missed the device shows.
static uint32_t top_rd(struct cpu16 *c, uint32_t off, unsigned size) {
    uint32_t v = 0;
    memcpy(&v, c->lin + off, size);
    return ~v & (uint32_t)((1ull << 8 * size) - 1);
}
static void top_wr(struct cpu16 *c, uint32_t off, uint32_t v, unsigned size) {
    v = ~v;
    memcpy(c->lin + off, &v, size);
}
static void top_window(struct cpu16 *c, uint32_t len) {
    c->mmio[CPU16_MMIO_3D].rd = top_rd;
    c->mmio[CPU16_MMIO_3D].wr = top_wr;
    cpu16_set_mmio(c, CPU16_MMIO_3D, JARENA - len, len);
}

static int jit_differs(const struct regs *in, const uint8_t *test, unsigned len, uint16_t undef,
                       const uint8_t *fin) {
    int shape = (int)(jrnd() % 3);
    g_jit_shape[shape]++;
    // Data at `at` in the arena with its end near the operands (they are below 0x7000 plus a
    // displacement): an arena of JARENA bytes ends 0x6000-0x8000 past `at`.
    uint32_t at = shape == 1 ? JARENA - 0x6000 - (jrnd() % 0x2000) : shape == 2 ? jrnd() % 0x4000 : 0;
    uint32_t dlim = shape == 1 ? 0 : 0x6000 + jrnd() % 0x2000;
    int code_in_arena = shape == 2 && (jrnd() & 1);
    // Where the operands are: a register (below 0x7000) of the case, plus a little.
    uint32_t code_at = code_in_arena ? at + (in->r[jrnd() % 8] & 0x3FF0) + (jrnd() % 0x40) : 0;
    uint8_t *data_i = shape ? g_arena_i + at : g_jidata;
    uint32_t dbytes = shape ? (at + 0x10000 <= JARENA ? 0x10000 : JARENA - at) : 0x10000;

    static struct cpu16 ci;
    static struct cpu16_desc di[CPU16_MAX_DESC], dj[CPU16_MAX_DESC];
    struct cpu16 *cj = shape ? &g_jca : &g_jc;
    struct jit16 *j = cj->jit;
    uint8_t *lines = cj->jit_lines, *smc = cj->jit_smc;
    memset(&ci, 0, sizeof ci);
    memset(cj, 0, sizeof *cj);
    cj->jit = j;
    cj->jit_lines = lines;
    cj->jit_smc = smc;
    if (shape) { cj->lin = g_arena_j; cj->lin_size = JARENA; }
    jit16_flush(cj);                 // the code buffer holds a new case
    // ...and no earlier case's stores decide which of its operands are read as it runs.
    if (cj->jit_smc) { memset(cj->jit_smc, 0, JARENA >> 3); memset(cj->jit_lines, 0, JARENA >> CPU16_JIT_LINE); }

    // Both runs from the same bytes: the data the native run will start from, HLT after the code.
    memset(g_arena_i, 0, JARENA);
    memcpy(data_i, g_data, dbytes);                      // the code goes over it, below
    memcpy(g_jistack, g_stack, 0x10000);
    uint8_t *code_i = code_at ? g_arena_i + code_at : g_jicode;
    if (!code_at) memset(code_i, 0xF4, 0x10000);
    else code_i[len] = 0xF4;
    memcpy(code_i, test, len);
    memcpy(g_arena_j, g_arena_i, JARENA);
    memcpy(g_jdata, g_jidata, sizeof g_jdata);
    memcpy(g_jstack, g_jistack, sizeof g_jstack);
    memcpy(g_jcode, g_jicode, sizeof g_jcode);

    jit_case_setup(&ci, di, shape, dlim, at, code_at, len, g_arena_i, g_jidata, g_jistack, g_jicode, in, fin);
    jit_case_setup(cj, dj, shape, dlim, at, code_at, len, g_arena_j, g_jdata, g_jstack, g_jcode, in, fin);
    if (shape == 1 && (jrnd() & 1)) {
        // Half the time its edge lies at an operand: a register of the case, plus a little.
        uint32_t near = JARENA - at - in->r[jrnd() % 8] - jrnd() % 16;
        uint32_t w = (jrnd() & 1) && near - 0x40 < 0x7000 ? near : 0x40 + jrnd() % 0x4000;
        top_window(&ci, w);
        top_window(cj, w);
    }
    for (int s = 0; s < 64 && ci.ip < len && !ci.fault; s++) cpu16_step(&ci);
    uint64_t before = cj->steps;
    if (jit16_run(cj, 0)) { g_jit_ran++; g_jit_insns += (unsigned)(cj->steps - before); }
    for (int s = 0; s < 64 && cj->ip < len && !cj->fault; s++) cpu16_step(cj);

    uint16_t fmask = (uint16_t)((F_CF | F_PF | F_AF | F_ZF | F_SF | F_DF | F_OF) & ~undef);
    uint8_t fi[108], fj[108];
    int diff = x87_jit_differs(&ci, cj, fi, fj);
    if (ci.fault) {
        // The same fault at the same instruction, the registers as it found them, and memory as
        // it left it -- a block must not run on past it. Registers after a fault hold the
        // interpreter's scratch reads, which differ run to run.
        diff |= cj->fault != ci.fault || cj->fault_cs != ci.fault_cs || cj->fault_ip != ci.fault_ip ||
               memcmp(cj->fault_r, ci.fault_r, sizeof ci.fault_r) || memcmp(g_arena_j, g_arena_i, JARENA) ||
               memcmp(g_jdata, g_jidata, sizeof g_jdata) || memcmp(g_jstack, g_jistack, CMP_STACK);
    } else {
        diff |= cj->fault || cj->ip != ci.ip || ((cj->flags ^ ci.flags) & fmask) || cj->steps != ci.steps ||
               memcmp(g_arena_j, g_arena_i, JARENA) || memcmp(g_jdata, g_jidata, sizeof g_jdata) ||
               memcmp(g_jstack, g_jistack, CMP_STACK);
        for (int i = 0; i < 8; i++) diff |= cj->r[i].e != ci.r[i].e;
    }
    if (!diff) return 0;
    char d[24 * 6 * 3 + 1];
    dis(test, len, d);
    printf("FAIL jit (shape %d%s) %s\n  in   ", shape, code_in_arena ? ", code in the arena" : "", d);
    for (int i = 0; i < 8; i++) printf("%04x%04x ", in->rh[i], in->r[i]);
    printf("fl %04x\n  w16  ", in->flags);
    for (int i = 0; i < 8; i++) printf("%08x ", ci.r[i].e);
    printf("fl %04x ip %x fault %d at %x\n  jit  ", ci.flags & fmask, (unsigned)ci.ip, ci.fault, (unsigned)ci.fault_ip);
    for (int i = 0; i < 8; i++) printf("%08x ", cj->r[i].e);
    printf("fl %04x ip %x fault %d at %x\n", cj->flags & fmask, (unsigned)cj->ip, cj->fault, (unsigned)cj->fault_ip);
    if (ci.fault) {
        printf("  at the fault: w16 ");
        for (int i = 0; i < 8; i++) printf("%08x ", ci.fault_r[i].e);
        printf("(%s)\n                jit ", ci.fault_why);
        for (int i = 0; i < 8; i++) printf("%08x ", cj->fault_r[i].e);
        printf("(%s)\n", cj->fault_why);
    }
    first_difference("arena", g_arena_i, g_arena_j, JARENA);
    first_difference("data", g_jidata, g_jdata, sizeof g_jdata);
    first_difference("stack", g_jistack, g_jstack, CMP_STACK);
    x87_jit_print(fi, fj);
    return 1;
}

// The case again through the JIT in a 16-BIT code segment (`16 jit`): a Win16 or RTM program's
// shape, so every segment is inside an arena (translated 16-bit code reaches memory only through
// c->jseg, which takes only those): the stack a 16-bit one at J16_STACK, the data one of three --
//   0  a base-pointer segment whose limit the operands reach;
//   1  a 64 KiB segment by a LINEAR base (DPMI's, RTM's) with BX, SI, DI or BP moved near 64 KiB,
//      so an address WRAPS inside it;
//   2  as 0, with the code inside the data's reach, so a store may rewrite the running block.
// Sometimes SP starts at the bottom of the stack (a push wraps to FFFEh) and ESP's high word is
// set (SP alone moves); sometimes the case ENDS the code segment's 64 KiB, so IP wraps to 0 after
// it. Interpreted and translated over the same bytes; compared as jit_differs().
#define J16_ARENA 0x40000u
#define J16_STACK 0x30000u
static uint8_t g16_arena_i[J16_ARENA], g16_arena_j[J16_ARENA];
static struct cpu16 g_j16;           // the 16-bit cases' JIT: its code-line map over g16_arena_j
static unsigned g_j16_shape[3], g_j16_long;
#define JR_ARENA 0x110000u           // past 1 MiB + 64 KiB, so a block loads real-mode segments itself
#define JR_SPAN 0x50000u             // ...of which a random case touches no more than this
static uint8_t gr_arena_i[JR_ARENA], gr_arena_j[JR_ARENA];
static struct cpu16 g_jr;            // real mode's JIT: its code-line map over gr_arena_j
static int g_real;                   // `16 jit real`: the 16-bit cases run in real mode
static struct cpu16_desc g_rdesc[CPU16_MAX_DESC];

static int real_bop(struct cpu16 *c, uint8_t n) { c->r[R_DX].w = (uint16_t)(c->r[R_DX].w + n); return 0; }
static void put16(uint8_t *p, uint32_t at, uint16_t v) { p[at] = (uint8_t)v; p[at + 1] = (uint8_t)(v >> 8); }

// `c` emptied for a real-mode run over `arena`, its JIT (when it has one) and code-line maps kept.
static void real_reset(struct cpu16 *c, uint8_t *arena, uint32_t span) {
    struct jit16 *j = c->jit;
    uint8_t *lines = c->jit_lines, *smc = c->jit_smc;
    memset(c, 0, sizeof *c);
    c->jit = j;
    c->jit_lines = lines;
    c->jit_smc = smc;
    c->desc = g_rdesc;
    c->lin = arena;
    c->lin_size = JR_ARENA;
    c->lin_origin = 0;
    if (j) {
        jit16_flush(c);
        memset(c->jit_lines, 0, JR_ARENA >> CPU16_JIT_LINE);
        memset(c->jit_smc, 0, JR_ARENA >> 3);
    }
    memset(arena, 0, span);
    cpu16_set_real(c, 1);
}

// A random case's registers in real mode: CS `code`, DS ES FS GS the data's paragraph, SS 3000h.
static void real_case(struct cpu16 *c, const struct regs *in, const uint8_t *fin, uint32_t at, uint32_t code,
                      uint32_t org) {
    for (int i = 0; i < 8; i++) c->r[i].e = (uint32_t)in->rh[i] << 16 | in->r[i];
    c->flags = cpu16_real_flags(c, in->flags);
    c->sreg[S_CS] = (uint16_t)code;
    c->sreg[S_DS] = c->sreg[S_ES] = c->sreg[S_FS] = c->sreg[S_GS] = (uint16_t)(at >> 4);
    c->sreg[S_SS] = J16_STACK >> 4;
    c->ip = org;
    cpu16_x87_load(c, fin);
}


static void jit16_case_setup(struct cpu16 *c, struct cpu16_desc *desc, int shape, uint32_t dlim, uint32_t at,
                             uint32_t code_at, unsigned len, uint8_t *arena, uint8_t *code, const struct regs *in,
                             const uint8_t *fin, uint32_t org) {
    desc[E_CODE] = (struct cpu16_desc){ .base = code_at ? arena + code_at : code, .limit = code_at ? len - 1 : 0xFFFF,
                                        .kind = D_CODE, .owner = 1 };
    if (shape == 1)
        desc[E_DATA] = (struct cpu16_desc){ .lin = 0x80000000u + at, .limit = 0xFFFF, .kind = D_DATA,
                                            .flags = CPU16_DF_LIN, .owner = 2 };
    else desc[E_DATA] = (struct cpu16_desc){ .base = arena + at, .limit = dlim, .kind = D_DATA, .owner = 2 };
    desc[E_STACK] = (struct cpu16_desc){ .base = arena + J16_STACK, .limit = 0xFFFF, .kind = D_DATA, .owner = 3 };
    c->desc = desc;
    c->lin = arena;
    c->lin_size = J16_ARENA;
    c->lin_origin = 0x80000000u;
    for (int i = 0; i < 8; i++) c->r[i].e = (uint32_t)in->rh[i] << 16 | in->r[i];
    c->flags = in->flags;
    c->sreg[S_CS] = SEL(E_CODE);
    c->sreg[S_DS] = c->sreg[S_ES] = c->sreg[S_FS] = c->sreg[S_GS] = SEL(E_DATA);
    c->sreg[S_SS] = SEL(E_STACK);
    c->cs32 = 0;
    c->ip = org;
    cpu16_x87_load(c, fin);
}

// Still inside the case at `org`, IP wrapping at 64 KiB?
static int in_case(uint32_t ip, uint32_t org, unsigned len) { return ((ip - org) & 0xFFFF) < len; }

static int jit16_differs(const struct regs *in0, const uint8_t *test, unsigned len, uint16_t undef,
                         const uint8_t *fin) {
    int shape = (int)(jrnd() % 3);
    g_j16_shape[shape]++;
    struct regs in = *in0;
    if (shape == 1) {                                    // an address past 64 KiB, wrapped
        static const int near_top[] = { R_BX, R_SI, R_DI, R_BP };
        in.r[near_top[jrnd() % 4]] = (uint16_t)(0xFF00 + jrnd() % 0x100);
    }
    if (jrnd() % 8 == 0) in.r[R_SP] = (uint16_t)(jrnd() % 6);
    if (jrnd() % 4 == 0) in.rh[R_SP] = (uint16_t)jrnd();
    uint32_t at = jrnd() % 0x10000;
    uint32_t dlim = shape == 1 ? 0xFFFF : 0x6000 + jrnd() % 0x2000;
    // Not in real mode, whose CS reaches 64 KiB whatever the case's length: a store over the HLT after
    // code inside the data would run translated code on past the case, where the interpreter stops.
    int code_in_arena = shape == 2 && (jrnd() & 1) && !g_real;
    uint32_t code_at = code_in_arena ? at + (in.r[jrnd() % 8] & 0x3FF0) + (jrnd() % 0x40) : 0;
    uint32_t org = !code_at && jrnd() % 4 == 0 ? 0x10000 - len : 0;    // the case ends at 64 KiB

    static struct cpu16 ci;
    static struct cpu16_desc di[CPU16_MAX_DESC], dj[CPU16_MAX_DESC];
    struct cpu16 *cj = g_real ? &g_jr : &g_j16;
    // REAL MODE: the same cases with paragraphs for segments, in an arena past 1 MiB + 64 KiB -- data
    // at a paragraph below 20000h, the stack at 3000h, code at 4000h:org -- so only its first JR_SPAN
    // bytes are ever reached, copied or compared.
    uint8_t *ai = g_real ? gr_arena_i : g16_arena_i, *aj = g_real ? gr_arena_j : g16_arena_j;
    uint32_t span = g_real ? JR_SPAN : J16_ARENA;
    if (g_real) {
        at &= ~15u;
        real_reset(&ci, ai, span);
        real_reset(cj, aj, span);
    } else {
        struct jit16 *j = cj->jit;
        uint8_t *lines = cj->jit_lines, *smc = cj->jit_smc;
        memset(&ci, 0, sizeof ci);
        memset(cj, 0, sizeof *cj);
        cj->jit = j;
        cj->jit_lines = lines;
        cj->jit_smc = smc;
        cj->lin = g16_arena_j;
        cj->lin_size = J16_ARENA;
        jit16_flush(cj);
        memset(cj->jit_smc, 0, J16_ARENA >> 3);  // no earlier case's stores decide its operands
        memset(cj->jit_lines, 0, J16_ARENA >> CPU16_JIT_LINE);
        memset(g16_arena_i, 0, J16_ARENA);
    }

    memcpy(ai + at, g_data, 0x10000);
    memcpy(ai + J16_STACK, g_stack, 0x10000);
    uint8_t *code_i = code_at ? ai + code_at : g_real ? ai + 0x40000 : g_jicode;
    if (!code_at) memset(code_i, 0xF4, 0x10000);
    else code_i[len] = 0xF4;
    memcpy(code_i + org, test, len);
    memcpy(aj, ai, span);
    memcpy(g_jcode, g_jicode, sizeof g_jcode);

    if (g_real) {
        real_case(&ci, &in, fin, at, 0x4000, org);
        real_case(cj, &in, fin, at, 0x4000, org);
    } else {
        jit16_case_setup(&ci, di, shape, dlim, at, code_at, len, g16_arena_i, g_jicode, &in, fin, org);
        jit16_case_setup(cj, dj, shape, dlim, at, code_at, len, g16_arena_j, g_jcode, &in, fin, org);
    }
    // Room for the loop cases' few hundred instructions; a translated loop runs whole.
    for (int k = 0; k < 4096 && in_case(ci.ip, org, len) && !ci.fault; k++) cpu16_step(&ci);
    // A store that rewrote a loop's count can make it run for ever: the interpreter stops at its
    // cap where a translated loop would not, so such a case is not compared (and is counted).
    if (in_case(ci.ip, org, len) && !ci.fault) { g_j16_long++; return 0; }
    uint64_t before = cj->steps;
    if (jit16_run(cj, 0)) { g_jit_ran++; g_jit_insns += (unsigned)(cj->steps - before); }
    for (int k = 0; k < 4096 && in_case(cj->ip, org, len) && !cj->fault; k++) cpu16_step(cj);

    uint16_t fmask = (uint16_t)((F_CF | F_PF | F_AF | F_ZF | F_SF | F_DF | F_OF) & ~undef);
    uint8_t fi[108], fj[108];
    int diff = x87_jit_differs(&ci, cj, fi, fj);
    if (ci.fault) {
        diff |= cj->fault != ci.fault || cj->fault_cs != ci.fault_cs || cj->fault_ip != ci.fault_ip ||
               memcmp(cj->fault_r, ci.fault_r, sizeof ci.fault_r) || memcmp(aj, ai, span);
    } else {
        // ...and the same count of instructions, which a DOS program's clock is made of.
        diff |= cj->fault || cj->ip != ci.ip || ((cj->flags ^ ci.flags) & fmask) || cj->steps != ci.steps ||
               memcmp(aj, ai, span) || memcmp(cj->sreg, ci.sreg, sizeof ci.sreg);
        for (int i = 0; i < 8; i++) diff |= cj->r[i].e != ci.r[i].e;
    }
    if (!diff) return 0;
    char d[24 * 6 * 3 + 1];
    dis(test, len, d);
    printf("FAIL jit16%s (shape %d%s%s) %s\n  in   ", g_real ? " real mode" : "", shape,
           code_in_arena ? ", code in the arena" : "", org ? ", ending the segment" : "", d);
    for (int i = 0; i < 8; i++) printf("%04x%04x ", in.rh[i], in.r[i]);
    printf("fl %04x\n  w16  ", in.flags);
    for (int i = 0; i < 8; i++) printf("%08x ", ci.r[i].e);
    printf("fl %04x ip %x fault %d at %x\n  jit  ", ci.flags & fmask, (unsigned)ci.ip, ci.fault, (unsigned)ci.fault_ip);
    for (int i = 0; i < 8; i++) printf("%08x ", cj->r[i].e);
    printf("fl %04x ip %x fault %d at %x\n", cj->flags & fmask, (unsigned)cj->ip, cj->fault, (unsigned)cj->fault_ip);
    printf("  instructions: w16 %llu jit %llu\n", (unsigned long long)ci.steps, (unsigned long long)cj->steps);
    if (ci.fault) printf("  at the fault: w16 (%s) jit (%s)\n", ci.fault_why, cj->fault_why);
    first_difference("arena", ai, aj, span);
    x87_jit_print(fi, fj);
    return 1;
}

// A translated loop that calls nothing must still let the tick run: `l: cmp byte [100h], 0;
// je l; hlt`, with the byte set only by the tick -- a wave buffer marked done, as a Sierra game
// polls for one. 0 when it reached the HLT within ten ticks.
static int g_ticked;
static void tick_sets(struct cpu16 *c) { (void)c; g_jdata[0x100] = 1; g_ticked++; }
static int jit_tick_test(void) {
    struct cpu16 *c = &g_jc;
    struct jit16 *j = c->jit;
    memset(c, 0, sizeof *c);
    c->jit = j;
    jit16_flush(c);
    static struct cpu16_desc desc[CPU16_MAX_DESC];
    c->desc = desc;
    static const uint8_t loop[] = { 0x80, 0x3D, 0x00, 0x01, 0x00, 0x00, 0x00, 0x74, 0xF7, 0xF4 };
    memset(g_jcode, 0xF4, sizeof g_jcode);
    memcpy(g_jcode, loop, sizeof loop);
    memset(g_jdata, 0, sizeof g_jdata);
    desc[E_CODE] = (struct cpu16_desc){ .base = g_jcode, .limit = 0xFFFF, .kind = D_CODE, .owner = 1, .flags = CPU16_DF_BIG };
    desc[E_DATA] = (struct cpu16_desc){ .base = g_jdata, .limit = 0xFFFF, .kind = D_DATA, .owner = 2 };
    desc[E_STACK] = (struct cpu16_desc){ .base = g_jstack, .limit = 0xFFFF, .kind = D_DATA, .owner = 3, .flags = CPU16_DF_BIG };
    c->sreg[S_CS] = SEL(E_CODE);
    c->sreg[S_DS] = c->sreg[S_ES] = c->sreg[S_GS] = c->sreg[S_FS] = SEL(E_DATA);
    c->sreg[S_SS] = SEL(E_STACK);
    c->r[R_SP].e = 0xF000;
    c->flags = 0x0202;
    c->tick = tick_sets;
    g_ticked = 0;
    cpu16_run(c, 10ull * CPU16_TICK_STEPS);
    int ok = c->fault == FAULT_HLT && c->ip == sizeof loop && g_ticked >= 1;
    printf("%s jit: a translated loop that calls nothing still gets the tick (%s, %d tick%s)\n",
           ok ? "ok  " : "FAIL", cpu16_fault_name(c->fault), g_ticked, g_ticked == 1 ? "" : "s");
    return ok ? 0 : 1;
}

// CS32 FOLLOWS CS WRITTEN STRAIGHT BACK: a far jump from 16-bit segment A into 32-bit segment B, then
// CS:IP set to A again as a host delivering an interrupt sets it -- with no instruction fetched from B
// in between, as translated code runs it. A's CALL rel16 must decode as 16-bit; with the D bit B left
// behind it read a rel32 and faulted as a transfer past A (Duke Nukem 3D's IRQ 7 handler under
// DOS/4GW, launched from its SETUP). 0 when so.
static int cs32_back_test(void) {
    static struct cpu16 cc;
    struct cpu16 *c = &cc;
    memset(c, 0, sizeof *c);
    static struct cpu16_desc desc[CPU16_MAX_DESC];
    c->desc = desc;
    static uint8_t a[0x100], b[0x100];
    memset(a, 0xF4, sizeof a);
    memset(b, 0xF4, sizeof b);
    a[0] = 0xEA;                                   // jmp far B:0000 (16-bit: offset16, selector)
    a[1] = a[2] = 0;
    a[3] = (uint8_t)SEL(E_CODE32);
    a[4] = (uint8_t)(SEL(E_CODE32) >> 8);
    a[0x10] = 0xE8;                                // call +1 (to 14h), then HLTs: as rel32, far past A
    a[0x11] = 0x01;
    a[0x12] = 0x00;
    desc[E_CODE] = (struct cpu16_desc){ .base = a, .limit = sizeof a - 1, .kind = D_CODE, .owner = 1 };
    desc[E_CODE32] = (struct cpu16_desc){ .base = b, .limit = sizeof b - 1, .kind = D_CODE, .owner = 1,
                                            .flags = CPU16_DF_BIG };
    desc[E_STACK] = (struct cpu16_desc){ .base = g_jstack, .limit = 0xFFFF, .kind = D_DATA, .owner = 3 };
    c->sreg[S_CS] = SEL(E_CODE);
    c->sreg[S_SS] = SEL(E_STACK);
    c->r[R_SP].e = 0xF000;
    c->flags = 0x0002;
    cpu16_step(c);                                 // into B: nothing fetched there yet
    int there = !c->fault && c->sreg[S_CS] == SEL(E_CODE32) && c->ip == 0;
    c->sreg[S_CS] = SEL(E_CODE);                   // an interrupt's handler in A, as a host delivers it
    c->ip = 0x10;
    cpu16_step(c);
    int ok = there && !c->fault && c->ip == 0x14;
    printf("%s cs32: a 16-bit handler entered straight after a jump into 32-bit code decodes as 16-bit "
           "(%s, IP %04x)\n", ok ? "ok  " : "FAIL", cpu16_fault_name(c->fault), (unsigned)c->ip);
    return ok ? 0 : 1;
}

// Device windows (DOS's planar VGA, a 3D card) reached from translated code: a loop storing into
// both and reading one back must reach their rd/wr every time -- the arena's bytes never -- while the
// JIT runs the loop, a dword store as ONE call of width 4; then, the windows closed, the same loop
// must write the arena. 0 when so.
static unsigned g_mmio_w, g_mmio_r, g_mmio_w4, g_mmio_r4;
static void mmio_w(struct cpu16 *c, uint32_t off, uint32_t v, unsigned size) {
    (void)c; (void)v;
    if (off == 0x1010 && size == 1) g_mmio_w++;
    if (off == 0x3010 && size == 4 && v == (v & 0xFF)) g_mmio_w4++;
}
static uint32_t mmio_r(struct cpu16 *c, uint32_t off, unsigned size) {
    (void)c;
    if (off == 0x1020 && size == 1) g_mmio_r++;
    if (off == 0x3020 && size == 4) g_mmio_r4++;
    return 0x5A;
}
static int jit_mmio_test(void) {
    struct cpu16 *c = &g_jca;
    static struct cpu16_desc desc[CPU16_MAX_DESC];
    static const uint8_t loop[] = {
        0xB9, 0x40, 0x00, 0x00, 0x00,               // mov ecx, 64
        0x88, 0x0D, 0x10, 0x10, 0x00, 0x00,         // l: mov [1010h], cl     (the VGA's window)
        0x89, 0x0D, 0x10, 0x30, 0x00, 0x00,         // mov [3010h], ecx       (the card's window)
        0x8A, 0x05, 0x20, 0x10, 0x00, 0x00,         // mov al, [1020h]        (the VGA's window)
        0x00, 0x05, 0x00, 0x20, 0x00, 0x00,         // add [2000h], al        (plain memory)
        0x8B, 0x15, 0x20, 0x30, 0x00, 0x00,         // mov edx, [3020h]       (the card's: a call-out, not card_store())
        0x49,                                       // dec ecx
        0x75, 0xDF,                                 // jnz l
        0xF4 };                                     // hlt
    int ok = 1;
    for (int open = 2; open >= 0; open--) {        // 2: the card's window reaches the arena's end
        jit16_flush(c);
        memset(g_arena_j, 0, JARENA);
        memcpy(g_arena_j + 0x100, loop, sizeof loop);
        desc[E_CODE] = (struct cpu16_desc){ .lin = 0x80000100u, .limit = sizeof loop - 1, .kind = D_CODE,
                                            .flags = CPU16_DF_BIG | CPU16_DF_LIN, .owner = 1 };
        desc[E_DATA] = (struct cpu16_desc){ .lin = 0x80000000u, .limit = 0xFFFFFFFFu, .kind = D_DATA,
                                            .flags = CPU16_DF_LIN, .owner = 2 };
        desc[E_STACK] = (struct cpu16_desc){ .base = g_jstack, .limit = 0xFFFF, .kind = D_DATA, .owner = 3,
                                             .flags = CPU16_DF_BIG };
        c->desc = desc;
        c->lin = g_arena_j;
        c->lin_size = JARENA;
        c->lin_origin = 0x80000000u;
        for (int k = 0; k < CPU16_MMIO_SLOTS; k++) {
            c->mmio[k].rd = mmio_r;
            c->mmio[k].wr = mmio_w;
            cpu16_set_mmio(c, k, 0, 0);
        }
        if (open) {
            cpu16_set_mmio(c, CPU16_MMIO_VGA, 0x1000, 0x100);
            cpu16_set_mmio(c, CPU16_MMIO_3D, 0x3000, open == 2 ? JARENA - 0x3000 : 0x100);
        }
        c->sreg[S_CS] = SEL(E_CODE);
        c->sreg[S_DS] = c->sreg[S_ES] = c->sreg[S_FS] = c->sreg[S_GS] = SEL(E_DATA);
        c->sreg[S_SS] = SEL(E_STACK);
        c->r[R_SP].e = 0xF000;
        c->flags = 0x0202;
        c->ip = 0;
        c->cs32 = 1;
        c->fault = 0;
        c->tick = 0;
        for (int i = 0; i < CPU16_SREGS; i++) c->segc[i] = 0;
        cpu16_desc_changed(c);
        g_mmio_w = g_mmio_r = g_mmio_w4 = g_mmio_r4 = 0;
        uint64_t ran = jit16_stats(c)->run_insns;
        cpu16_run(c, 100000);
        ran = jit16_stats(c)->run_insns - ran;
        int done = c->fault == FAULT_HLT && c->ip == sizeof loop;
        int good = open ? done && g_mmio_w == 64 && g_mmio_w4 == 64 && g_mmio_r == 64 && g_mmio_r4 == 64 && g_arena_j[0x1010] == 0 &&
                              g_arena_j[0x3010] == 0 && g_arena_j[0x2000] == 0x80
                        : done && g_mmio_w == 0 && g_mmio_w4 == 0 && g_mmio_r == 0 && g_mmio_r4 == 0 && g_arena_j[0x1010] == 1 &&
                              g_arena_j[0x3010] == 1;
        good = good && ran > 64;                    // the loop ran translated, not only interpreted
        printf("%s jit: %s (%u byte and %u dword stores, %u byte and %u dword loads reached the devices, %llu instructions "
               "translated)\n", good ? "ok  " : "FAIL", open == 2 ? "device windows, one up to the arena's end, take every access"
                                                            : open ? "open device windows take every access"
                                                            : "closed device windows take none",
               g_mmio_w, g_mmio_w4, g_mmio_r, g_mmio_r4, (unsigned long long)ran);
        ok = ok && good;
    }
    for (int k = 0; k < CPU16_MMIO_SLOTS; k++) {
        cpu16_set_mmio(c, k, 0, 0);
        c->mmio[k].rd = 0;
        c->mmio[k].wr = 0;
    }
    return ok ? 0 : 1;
}

// A flat 32-bit program of `n` bytes at 100h of a cleared arena, on the machine the two tests below share:
// selectors E_CODE, E_DATA (flat) and E_STACK, windows closed.
static struct cpu16 *flat_machine(const uint8_t *code, uint32_t n) {
    static struct cpu16_desc desc[CPU16_MAX_DESC];
    struct cpu16 *c = &g_jca;
    jit16_flush(c);
    memset(g_arena_j, 0, JARENA);
    memcpy(g_arena_j + 0x100, code, n);
    desc[E_CODE] = (struct cpu16_desc){ .lin = 0x80000100u, .limit = n - 1, .kind = D_CODE,
                                        .flags = CPU16_DF_BIG | CPU16_DF_LIN, .owner = 1 };
    desc[E_DATA] = (struct cpu16_desc){ .lin = 0x80000000u, .limit = 0xFFFFFFFFu, .kind = D_DATA,
                                        .flags = CPU16_DF_LIN, .owner = 2 };
    desc[E_STACK] = (struct cpu16_desc){ .base = g_jstack, .limit = 0xFFFF, .kind = D_DATA, .owner = 3,
                                         .flags = CPU16_DF_BIG };
    c->desc = desc;
    c->lin = g_arena_j;
    c->lin_size = JARENA;
    c->lin_origin = 0x80000000u;
    for (int k = 0; k < CPU16_MMIO_SLOTS; k++) {
        c->mmio[k].rd = mmio_r;
        c->mmio[k].wr = mmio_w;
        cpu16_set_mmio(c, k, 0, 0);
    }
    c->sreg[S_CS] = SEL(E_CODE);
    c->sreg[S_DS] = c->sreg[S_ES] = c->sreg[S_FS] = c->sreg[S_GS] = SEL(E_DATA);
    c->sreg[S_SS] = SEL(E_STACK);
    c->r[R_SP].e = 0xF000;
    c->flags = 0x0202;
    c->ip = 0;
    c->cs32 = 1;
    c->fault = 0;
    c->tick = 0;
    for (int i = 0; i < CPU16_SREGS; i++) c->segc[i] = 0;
    cpu16_desc_changed(c);
    return c;
}

static void windows_away(struct cpu16 *c) {
    for (int k = 0; k < CPU16_MMIO_SLOTS; k++) {
        cpu16_set_mmio(c, k, 0, 0);
        c->mmio[k].rd = 0;
        c->mmio[k].wr = 0;
    }
}

// GLIDE'S STORES INTO THE CARD without the interpreter (jit16_card_store(), jit16_card_fst()): a
// constant, a float kept and a float popped, each one wr of its four bytes; the x87's stack and pointers
// after them the interpreter's. And with the precision exception unmasked, a float store that raises it
// is the interpreter's again. 0 when so.
static uint32_t g_card_sum[3];
static unsigned g_card_n;
static void card_w(struct cpu16 *c, uint32_t off, uint32_t v, unsigned size) {
    (void)c;
    if (size == 4 && off >= 0x3010 && off <= 0x3018) g_card_sum[(off - 0x3010) / 4] += v, g_card_n++;
}
static int jit_card_test(void) {
    static const uint8_t loop[] = {
        0xD9, 0x2D, 0x00, 0x20, 0x00, 0x00,         // fldcw [2000h]
        0xB9, 0x40, 0x00, 0x00, 0x00,               // mov ecx, 64
        0xD9, 0xE8,                                 // l: fld1
        0xC7, 0x05, 0x10, 0x30, 0x00, 0x00, 0x03, 0x02, 0x01, 0x00,   // mov dword [3010h], 10203h
        0xD9, 0x15, 0x14, 0x30, 0x00, 0x00,         // fst dword [3014h]
        0xD9, 0x1D, 0x18, 0x30, 0x00, 0x00,         // fstp dword [3018h]
        0x49,                                       // dec ecx
        0x75, 0xE5,                                 // jnz l
        0xF4 };                                     // hlt
    int ok = 1;
    for (int kind = 3; kind >= 0; kind--) {
        int masked = kind & 1, top = kind >> 1;             // top: the window reaches the arena's end
        struct cpu16 *c = flat_machine(loop, sizeof loop);
        for (int k = 0; k < CPU16_MMIO_SLOTS; k++) c->mmio[k].wr = card_w;
        cpu16_set_mmio(c, CPU16_MMIO_3D, 0x3000, top ? JARENA - 0x3000 : 0x100);
        memcpy(g_arena_j + 0x2000, masked ? "\x7F\x03" : "\x5F\x03", 2);   // PM, bit 5
        cpu16_x87_init(c);
        memset(g_card_sum, 0, sizeof g_card_sum);
        g_card_n = 0;
        uint64_t direct = jit16_stats(c)->card_stores;
        cpu16_run(c, 100000);
        direct = jit16_stats(c)->card_stores - direct;
        uint16_t sw = cpu16_x87_status(c);
        // The integer store is direct either way; the floats' only with every exception masked.
        int good = c->fault == FAULT_HLT && g_card_n == 192 && g_card_sum[0] == 64 * 0x10203u &&
                   g_card_sum[1] == 64 * 0x3F800000u && g_card_sum[2] == 64 * 0x3F800000u && !(sw & 0x3800) &&
                   c->x87.fip == 0x1D && c->x87.fcs == SEL(E_CODE) && c->x87.fop == 0x11D && c->x87.fdp == 0x3018 &&
                   c->x87.fds == SEL(E_DATA) && (masked ? direct > 150 : direct > 50 && direct <= 64);
        printf("%s jit: a constant and floats stored into the 3D card%s, exceptions %s (%u stores, %llu direct, "
               "FIP %x FOP %x FDP %x, SW %04x)\n", good ? "ok  " : "FAIL", top ? " at the arena's end" : "",
               masked ? "masked" : "unmasked", g_card_n,
               (unsigned long long)direct, c->x87.fip, c->x87.fop, c->x87.fdp, sw);
        ok = ok && good;
        cpu16_x87_init(c);
        windows_away(c);
    }
    return ok ? 0 : 1;
}

// MOVSD IN A BLOCK (jit16_x86.c's movsd()): 64 of them in a loop, forwards with ES the segment DS is, and
// each case it must hand on -- backwards, ES another segment, ES the same selector loaded before its entry
// changed (the program's own tables: another hidden descriptor), a destination in a device's window. The
// copy lands where the interpreter's would, and only the first is done without jit16_movs(). 0 when so.
static int jit_movsd_test(void) {
    static const uint8_t loop[] = {
        0xB9, 0x40, 0x00, 0x00, 0x00,               // mov ecx, 64
        0xA5,                                       // l: movsd
        0x49,                                       // dec ecx
        0x75, 0xFC,                                 // jnz l
        0xF4 };                                     // hlt
    static const char *const NAME[] = { "forwards", "backwards", "ES another segment", "the program's own tables",
                                        "ES's hidden descriptor older than DS's", "into the 3D card" };
    int ok = 1;
    for (int k = 0; k < 6; k++) {
        struct cpu16 *c = flat_machine(loop, sizeof loop);
        uint32_t es = k == 2 || k == 4 ? 0x800 : 0;             // ES's base in the arena
        for (uint32_t i = 0; i < 64; i++) memcpy(g_arena_j + 0x4000 + 4 * i, &(uint32_t){ 0x01000193u * (i + 1) }, 4);
        if (k == 2) {
            c->desc[E_STACK + 1] = c->desc[E_DATA];
            c->desc[E_STACK + 1].lin += es;
            c->sreg[S_ES] = SEL(E_STACK + 1);
        }
        if (k == 3 || k == 4) {
            c->gpm = 1;
            c->cpl = 0;
            for (int s = 0; s < CPU16_SREGS; s++) {
                c->rm[s] = c->desc[cpu16_index(c->sreg[s])];
                c->segc[s] = &c->rm[s];
                c->segc_sel[s] = c->sreg[s];
            }
            c->rm[S_ES].lin += es;
        }
        if (k == 1) c->flags |= F_DF;
        if (k == 5) {
            for (int i = 0; i < CPU16_MMIO_SLOTS; i++) c->mmio[i].wr = card_w;
            cpu16_set_mmio(c, CPU16_MMIO_3D, 0x3000, 0x100);
        }
        g_card_n = 0;
        int32_t step = k == 1 ? -4 : 4;
        uint32_t si = k == 1 ? 0x40FC : 0x4000, di = k == 5 ? 0x3000 : k == 1 ? 0x50FC : 0x5000;
        c->r[R_SI].e = si;
        c->r[R_DI].e = di;
        uint64_t called = jit16_stats(c)->movs, ran = jit16_stats(c)->run_insns;
        cpu16_run(c, 100000);
        called = jit16_stats(c)->movs - called;
        ran = jit16_stats(c)->run_insns - ran;
        int there = !memcmp(g_arena_j + 0x5000 + es, g_arena_j + 0x4000, 256), inl = k == 0 || k == 3;
        if (k == 5) there = g_card_n == 3 && !g_arena_j[0x3000] && !g_arena_j[0x30FC];   // card_w() counts three registers
        int good = c->fault == (c->gpm ? FAULT_HALT : FAULT_HLT) && there && c->r[R_SI].e == si + (uint32_t)(64 * step) &&
                   c->r[R_DI].e == di + (uint32_t)(64 * step) && ran > 100 && (inl || k == 5 ? !called : called > 30);
        printf("%s jit: MOVSD %s (%llu translated, %llu called out, ESI %x EDI %x, %s)\n", good ? "ok  " : "FAIL", NAME[k],
               (unsigned long long)ran, (unsigned long long)called, c->r[R_SI].e, c->r[R_DI].e, cpu16_fault_name(c->fault));
        ok = ok && good;
        c->gpm = 0;
        for (int s = 0; s < CPU16_SREGS; s++) c->segc[s] = 0;
        cpu16_desc_changed(c);
        windows_away(c);
    }
    // One that can never pass DS's limit is not made inline: called out, it faults with the flags of the CMP
    // before it written back.
    static const uint8_t flags[] = { 0x39, 0xC0, 0xA5, 0xF4 };   // cmp eax, eax; movsd; hlt
    struct cpu16 *c = flat_machine(flags, sizeof flags);
    c->desc[E_DATA].limit = 2;
    cpu16_desc_changed(c);
    uint64_t ran = jit16_stats(c)->run_insns;
    cpu16_run(c, 1000);
    ran = jit16_stats(c)->run_insns - ran;
    int good = c->fault && c->fault != FAULT_HLT && c->fault_ip == 2 && (c->flags & F_ZF) && ran;
    printf("%s jit: MOVSD past DS's limit faults with the flags before it (%s, IP %x, flags %04x)\n", good ? "ok  " : "FAIL",
           cpu16_fault_name(c->fault), c->fault_ip, c->flags);
    ok = ok && good;
    windows_away(c);
    return ok ? 0 : 1;
}

// AN EXPAND-DOWN SEGMENT TRANSLATED (Comanche's stack): SS and DS one 32-bit segment whose limit is
// 7Fh, so its valid offsets are 80h-FFFFFFFFh -- a loop pushing, popping and storing above the limit
// runs translated, and a load at 7Ch, below it, faults at that instruction. 0 when so.
static int jit_down_test(void) {
    struct cpu16 *c = &g_jca;
    static struct cpu16_desc desc[CPU16_MAX_DESC];
    static const uint8_t loop[] = {
        0xBC, 0x00, 0x10, 0x00, 0x00,               // mov esp, 1000h
        0xB9, 0x40, 0x00, 0x00, 0x00,               // mov ecx, 64
        0x51,                                       // l: push ecx
        0x58,                                       // pop eax
        0xA3, 0x00, 0x02, 0x00, 0x00,               // mov [200h], eax
        0x00, 0x05, 0x00, 0x03, 0x00, 0x00,         // add [300h], al
        0x49,                                       // dec ecx
        0x75, 0xF0,                                 // jnz l
        0xA1, 0x7C, 0x00, 0x00, 0x00,               // mov eax, [7Ch]: below the limit
        0xF4 };                                     // hlt
    const uint32_t below = sizeof loop - 6;
    jit16_flush(c);
    memset(g_arena_j, 0, JARENA);
    memcpy(g_arena_j + 0x100, loop, sizeof loop);
    desc[E_CODE] = (struct cpu16_desc){ .lin = 0x80000100u, .limit = sizeof loop - 1, .kind = D_CODE,
                                        .flags = CPU16_DF_BIG | CPU16_DF_LIN, .owner = 1 };
    desc[E_DATA] = (struct cpu16_desc){ .lin = 0x80004000u, .limit = 0x7F, .kind = D_DATA, .owner = 2,
                                        .flags = CPU16_DF_BIG | CPU16_DF_LIN | CPU16_DF_DOWN };
    c->desc = desc;
    c->lin = g_arena_j;
    c->lin_size = JARENA;
    c->lin_origin = 0x80000000u;
    for (int k = 0; k < CPU16_MMIO_SLOTS; k++) cpu16_set_mmio(c, k, 0, 0);
    c->sreg[S_CS] = SEL(E_CODE);
    c->sreg[S_DS] = c->sreg[S_ES] = c->sreg[S_FS] = c->sreg[S_GS] = c->sreg[S_SS] = SEL(E_DATA);
    c->flags = 0x0202;
    c->ip = 0;
    c->cs32 = 1;
    c->fault = 0;
    c->tick = 0;
    for (int i = 0; i < CPU16_SREGS; i++) c->segc[i] = 0;
    cpu16_desc_changed(c);
    uint64_t ran = jit16_stats(c)->run_insns;
    cpu16_run(c, 100000);
    ran = jit16_stats(c)->run_insns - ran;
    int good = c->fault == FAULT_GP && c->fault_ip == below && g_arena_j[0x4200] == 1 && g_arena_j[0x4300] == 0x20 &&
               ran > 64;
    printf("%s jit: an expand-down segment's offsets above its limit run translated, one below faults "
           "(fault %d at %x, %llu instructions translated)\n", good ? "ok  " : "FAIL", c->fault, (unsigned)c->fault_ip,
           (unsigned long long)ran);
    return good ? 0 : 1;
}

// CHAINED BLOCKS AGAINST THE INTERPRETER, in 777-instruction slices: a loop whose blocks reach each
// other by a direct CALL and JMP (chained), a RET (the jump cache), a Jcc back, with IN and OUT inside
// blocks -- the IN's value made from c->steps, so every register after it depends on the count the
// port saw -- and every 8th pass a store rewriting the immediate of a block another one is chained
// to; every 64th OUT flushes the JIT from inside the call-out (a VGA mode switch's cpu16_set_mmio()).
// The port trace (each access's c->steps), the registers and the arena must be the interpreter's,
// and the JIT must have chained, jumped through the cache and dropped the rewritten block. 0 when so.
struct chain_io { uint64_t steps; uint16_t port; uint8_t val; };
static struct chain_io g_cio[2][512];
static unsigned g_ncio[2], g_cio_run;
static int chain_io(struct cpu16 *c, uint16_t port, unsigned size, int out, uint32_t *val) {
    (void)size;
    if (!out) *val = (uint32_t)(c->steps * 2654435761u >> 24) & 0xFF;
    unsigned n = g_ncio[g_cio_run]++;
    if (n < 512) g_cio[g_cio_run][n] = (struct chain_io){ c->steps, port, (uint8_t)*val };
    if (out && n % 64 == 63 && c->jit) jit16_flush(c);
    return 0;
}
// One of a pair of runs -- the interpreter's (r 0) and the JIT's (r 1) -- of `prog` at arena offset
// 100h: 16-bit code in ordinary segments there (DS's offsets are CS's), or 32-bit flat code (DS's
// offsets are the arena's). Registers zero, a stack of its own.
static void jit_pair_setup(struct cpu16 *c, struct cpu16_desc *d, uint8_t *arena, uint32_t size, int b16, int r,
                           const uint8_t *prog, unsigned len) {
    if (r) {
        jit16_flush(c);              // and what the last program's stores said about its code
        memset(c->jit_lines, 0, size >> CPU16_JIT_LINE);
        memset(c->jit_smc, 0, size >> 3);
    } else {
        memset(c, 0, sizeof *c);
    }
    memset(arena, 0, size);
    memcpy(arena + 0x100, prog, len);
    memset(d, 0, sizeof(struct cpu16_desc) * CPU16_MAX_DESC);
    if (b16) {                                   // ordinary segments inside the arena, as 16-bit code needs
        d[E_CODE] = (struct cpu16_desc){ .base = arena + 0x100, .limit = len - 1, .kind = D_CODE, .owner = 1 };
        d[E_DATA] = (struct cpu16_desc){ .base = arena + 0x100, .limit = 0xFFFF, .kind = D_DATA, .owner = 2 };
        d[E_STACK] = (struct cpu16_desc){ .base = arena + 0x20000, .limit = 0xFFFF, .kind = D_DATA, .owner = 3 };
    } else {                                     // flat code and data, a Win386 program's shape
        d[E_CODE] = (struct cpu16_desc){ .lin = 0x80000100u, .limit = len - 1, .kind = D_CODE,
                                         .flags = CPU16_DF_BIG | CPU16_DF_LIN, .owner = 1 };
        d[E_DATA] = (struct cpu16_desc){ .lin = 0x80000000u, .limit = 0xFFFFFFFFu, .kind = D_DATA,
                                         .flags = CPU16_DF_LIN, .owner = 2 };
        d[E_STACK] = (struct cpu16_desc){ .base = r ? g_jstack : g_istack, .limit = 0xFFFF, .kind = D_DATA,
                                          .owner = 3, .flags = CPU16_DF_BIG };
    }
    c->desc = d;
    c->lin = arena;
    c->lin_size = size;
    c->lin_origin = 0x80000000u;
    c->sreg[S_CS] = SEL(E_CODE);
    c->sreg[S_DS] = c->sreg[S_ES] = c->sreg[S_FS] = c->sreg[S_GS] = SEL(E_DATA);
    c->sreg[S_SS] = SEL(E_STACK);
    for (int i = 0; i < 8; i++) c->r[i].e = 0;
    c->r[R_SP].e = 0xF000;
    c->flags = 0x0202;
    c->ip = 0;
    c->cs32 = (uint8_t)!b16;
    c->fault = 0;
    c->tick = 0;
    c->io = 0;
    c->steps = 0;
    for (int i = 0; i < CPU16_SREGS; i++) c->segc[i] = 0;
    cpu16_desc_changed(c);
}

static int jit_chain_test(int b16) {
    // 32-bit:  mov ecx,200 / A: in al,40h / add ebx,eax / call F / jmp B / F: add edx,ecx / out 41h,al /
    // ret / B: test cl,7 / jnz Q / mov [P+3],cl / Q: jmp P / P: bts edi,ib / add edi,ecx / dec ecx /
    // jnz A / hlt -- the 16-bit one the same at word sizes. Code and data at arena offset 100h. BTS's
    // immediate is one a block compiles in, so the first store after P is translated drops it (a MOV's would
    // be read as it runs); P made again guards the byte, and later stores keep it.
    static const uint8_t p32[] = {
        0xB9, 0xC8, 0x00, 0x00, 0x00, 0xE4, 0x40, 0x01, 0xC3, 0xE8, 0x02, 0x00, 0x00, 0x00, 0xEB, 0x05,
        0x01, 0xCA, 0xE6, 0x41, 0xC3, 0xF6, 0xC1, 0x07, 0x75, 0x06, 0x88, 0x0D, 0x25, 0x01, 0x00, 0x00,
        0xEB, 0x00, 0x0F, 0xBA, 0xEF, 0x01, 0x01, 0xCF, 0x49, 0x75, 0xDA, 0xF4 };
    static const uint8_t p16[] = {
        0xB9, 0xC8, 0x00, 0xE4, 0x40, 0x01, 0xC3, 0xE8, 0x02, 0x00, 0xEB, 0x05, 0x01, 0xCA, 0xE6, 0x41,
        0xC3, 0xF6, 0xC1, 0x07, 0x75, 0x04, 0x88, 0x0E, 0x1F, 0x00, 0xEB, 0x00, 0x0F, 0xBA, 0xEF, 0x01,
        0x01, 0xCF, 0x49, 0x75, 0xDE, 0xF4 };
    const uint8_t *prog = b16 ? p16 : p32;
    unsigned len = b16 ? sizeof p16 : sizeof p32;
    struct cpu16 *cj = b16 ? &g_j16 : &g_jca;
    uint8_t *arena[2] = { b16 ? g16_arena_i : g_arena_i, b16 ? g16_arena_j : g_arena_j };
    uint32_t size = b16 ? J16_ARENA : JARENA;
    static struct cpu16 ci;
    static struct cpu16_desc desc[2][CPU16_MAX_DESC];
    struct cpu16 *cs[2] = { &ci, cj };
    for (int r = 0; r < 2; r++) {
        struct cpu16 *c = cs[r];
        jit_pair_setup(c, desc[r], arena[r], size, b16, r, prog, len);
        c->io = chain_io;
        g_cio_run = (unsigned)r;
        g_ncio[r] = 0;
        const struct jit16_stats *st = r ? jit16_stats(c) : 0;
        uint64_t links = st ? st->links : 0, hits = st ? st->lookup_hit : 0, drops = st ? st->invalidated : 0;
        for (int k = 0; k < 1000 && !c->fault; k++) {
            cpu16_run(c, 777);
            if (c->fault == FAULT_LIMIT) { c->fault = 0; c->fault_why[0] = 0; }
        }
        if (st) { links = st->links - links; hits = st->lookup_hit - hits; drops = st->invalidated - drops; }
        if (!r) continue;
        int same = ci.fault == cj->fault && ci.ip == cj->ip && ci.steps == cj->steps && g_ncio[0] == g_ncio[1] &&
                   !memcmp(g_cio[0], g_cio[1], sizeof g_cio[0]) && !memcmp(arena[0], arena[1], size);
        for (int i = 0; i < 8; i++) same = same && (i == R_SP || ci.r[i].e == cj->r[i].e);
        int ok = same && ci.fault == FAULT_HLT && links > 0 && hits > 0 && drops > 0;
        printf("%s jit%s: chained blocks, the jump cache and port I/O inside blocks as the interpreter runs "
               "them (%s at %x, %llu instructions, %u port accesses; %llu chained, %llu cache jumps, %llu dropped)\n",
               ok ? "ok  " : "FAIL", b16 ? "16" : "", cpu16_fault_name(cj->fault), (unsigned)cj->ip,
               (unsigned long long)cj->steps, g_ncio[1], (unsigned long long)links, (unsigned long long)hits,
               (unsigned long long)drops);
        if (!same) {
            printf("  interpreter: %s at %x, %llu instructions, %u port accesses, edi %08x edx %08x ebx %08x\n",
                   cpu16_fault_name(ci.fault), (unsigned)ci.ip, (unsigned long long)ci.steps, g_ncio[0],
                   ci.r[R_DI].e, ci.r[R_DX].e, ci.r[R_BX].e);
            printf("  jit:         edi %08x edx %08x ebx %08x\n", cj->r[R_DI].e, cj->r[R_DX].e, cj->r[R_BX].e);
            for (unsigned k = 0; k < 512; k++)
                if (memcmp(&g_cio[0][k], &g_cio[1][k], sizeof g_cio[0][k])) {
                    printf("  port access %u: interpreter at %llu, jit at %llu\n", k,
                           (unsigned long long)g_cio[0][k].steps, (unsigned long long)g_cio[1][k].steps);
                    break;
                }
        }
        c->io = 0;
        return ok ? 0 : 1;
    }
    return 1;
}

// SELF-MODIFYING OPERANDS, Build's texture loops' shape: a loop patches every kind of field a block
// may read as it runs -- MOV r and ADD r/m immediates, an 83's sign-extended imm8, a displacement
// with no base, with one (16-bit: wrapping at 64 KiB) and a moffs, a shift's and SHLD's count --
// into a routine it then calls, 300 times. Registers and memory must be the interpreter's, the JIT
// must have read rewritten fields, and the routine's block must have been dropped only while its
// fields were being learnt: one dropped at every call is right but runs interpreted.
static int jit_smc_test(int b16) {
    // 32-bit:  mov ecx,300 / O: mov eax,ecx / imul eax,eax,9E3779B1h / mov [F_MOV],eax / mov [F_ADD],ecx /
    // mov edx,ecx / and edx,15 / lea edx,[edx*4+2000h] / mov [F_DISP],edx / mov [F_DISPB],edx /
    // mov [F_MOFFS],edx / mov [F_SHIFT],cl / mov [F_SHLD],cl / mov [F_IMM8],al / call I / dec ecx / jnz O /
    // hlt / I: mov edi,imm32 / add ebx,imm32 / mov edx,[disp32] / xor esi,esi / add edx,[esi+disp32] /
    // mov eax,[moffs] / shl edx,ib / shld ebx,edx,ib / add ebx,byte ib / add ebx,edx / add ebx,edi /
    // xor ebx,eax / ret -- the 16-bit one the same at word sizes, its counts within 15, its based
    // displacement F000h + 2n with SI 1000h, wrapping. F_x: each field's DS offset. I starts a line
    // (`align 64`) of its own, so its first translation compiles the fields in and the first patch
    // after drops it: the routine's other patches are then seen through the line left marked.
    static const uint8_t p32[] = {
        0xB9, 0x2C, 0x01, 0x00, 0x00, 0x89, 0xC8, 0x69, 0xC0, 0xB1, 0x79, 0x37, 0x9E, 0xA3, 0x81, 0x01,
        0x00, 0x00, 0x89, 0x0D, 0x87, 0x01, 0x00, 0x00, 0x89, 0xCA, 0x83, 0xE2, 0x0F, 0x8D, 0x14, 0x95,
        0x00, 0x20, 0x00, 0x00, 0x89, 0x15, 0x8D, 0x01, 0x00, 0x00, 0x89, 0x15, 0x95, 0x01, 0x00, 0x00,
        0x89, 0x15, 0x9A, 0x01, 0x00, 0x00, 0x88, 0x0D, 0xA0, 0x01, 0x00, 0x00, 0x88, 0x0D, 0xA4, 0x01,
        0x00, 0x00, 0xA2, 0xA7, 0x01, 0x00, 0x00, 0xE8, 0x34, 0x00, 0x00, 0x00, 0x49, 0x75, 0xB6, 0xF4,
        0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
        0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
        0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
        0xBF, 0x11, 0x11, 0x11, 0x11, 0x81, 0xC3, 0x22, 0x22, 0x22, 0x22, 0x8B, 0x15, 0x33, 0x33, 0x33,
        0x33, 0x31, 0xF6, 0x03, 0x96, 0x44, 0x44, 0x44, 0x44, 0xA1, 0x55, 0x55, 0x55, 0x55, 0xC1, 0xE2,
        0x03, 0x0F, 0xA4, 0xD3, 0x05, 0x83, 0xC3, 0x07, 0x01, 0xD3, 0x01, 0xFB, 0x31, 0xC3, 0xC3 };
    static const uint8_t p16[] = {
        0xB9, 0x2C, 0x01, 0x89, 0xC8, 0x69, 0xC0, 0x37, 0x9E, 0xA3, 0x81, 0x00, 0x89, 0x0E, 0x85, 0x00,
        0x89, 0xCA, 0x83, 0xE2, 0x0F, 0xD1, 0xE2, 0x81, 0xC2, 0x00, 0x20, 0x89, 0x16, 0x89, 0x00, 0x81,
        0xEA, 0x00, 0x30, 0x89, 0x16, 0x90, 0x00, 0x81, 0xC2, 0x00, 0x30, 0x89, 0x16, 0x93, 0x00, 0x88,
        0xCA, 0x80, 0xE2, 0x0F, 0x88, 0x16, 0x97, 0x00, 0x88, 0x16, 0x9B, 0x00, 0xA2, 0x9E, 0x00, 0xE8,
        0x3E, 0x00, 0x49, 0x75, 0xBE, 0xF4, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
        0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
        0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
        0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
        0xBF, 0x11, 0x11, 0x81, 0xC3, 0x22, 0x22, 0x8B, 0x16, 0x33, 0x33, 0xBE, 0x00, 0x10, 0x03, 0x94,
        0x44, 0x44, 0xA1, 0x55, 0x55, 0xC1, 0xE2, 0x03, 0x0F, 0xA4, 0xD3, 0x05, 0x83, 0xC3, 0x07, 0x01,
        0xD3, 0x01, 0xFB, 0x31, 0xC3, 0xC3 };
    const uint8_t *prog = b16 ? p16 : p32;
    unsigned len = b16 ? sizeof p16 : sizeof p32;
    struct cpu16 *cj = b16 ? &g_j16 : &g_jca;
    uint8_t *arena[2] = { b16 ? g16_arena_i : g_arena_i, b16 ? g16_arena_j : g_arena_j };
    uint32_t size = b16 ? J16_ARENA : JARENA;
    static struct cpu16 ci;
    static struct cpu16_desc desc[2][CPU16_MAX_DESC];
    struct cpu16 *cs[2] = { &ci, cj };
    for (int r = 0; r < 2; r++) {
        struct cpu16 *c = cs[r];
        jit_pair_setup(c, desc[r], arena[r], size, b16, r, prog, len);
        for (unsigned k = 0; k < 0x100; k++)         // the table the displacements point into
            arena[r][(b16 ? 0x2100 : 0x2000) + k] = (uint8_t)(k * 37 + 11);
        const struct jit16_stats *st = r ? jit16_stats(c) : 0;
        uint64_t fields = st ? st->fields : 0, kept = st ? st->fields_kept : 0, drops = st ? st->invalidated : 0;
        uint64_t ran = st ? st->run_insns : 0;
        for (int k = 0; k < 1000 && !c->fault; k++) {
            cpu16_run(c, 777);
            if (c->fault == FAULT_LIMIT) { c->fault = 0; c->fault_why[0] = 0; }
        }
        if (!r) continue;
        fields = st->fields - fields; kept = st->fields_kept - kept; drops = st->invalidated - drops;
        ran = st->run_insns - ran;
        int same = ci.fault == cj->fault && ci.ip == cj->ip && ci.steps == cj->steps && !memcmp(arena[0], arena[1], size);
        for (int i = 0; i < 8; i++) same = same && ci.r[i].e == cj->r[i].e;
        // Learnt in a call or two: a few drops, then the routine runs translated on its own.
        int ok = same && ci.fault == FAULT_HLT && fields >= 8 && kept > 0 && drops >= 1 && drops <= 4 &&
                 ran * 2 > cj->steps;
        printf("%s jit%s: operands the program rewrites read as the block runs (%s at %x, %llu instructions, "
               "%llu translated; %llu fields, %llu stores kept, %llu dropped)\n", ok ? "ok  " : "FAIL",
               b16 ? "16" : "", cpu16_fault_name(cj->fault), (unsigned)cj->ip, (unsigned long long)cj->steps,
               (unsigned long long)ran, (unsigned long long)fields, (unsigned long long)kept,
               (unsigned long long)drops);
        if (!same)
            printf("  interpreter: %s at %x, %llu instructions, ebx %08x  jit: ebx %08x\n",
                   cpu16_fault_name(ci.fault), (unsigned)ci.ip, (unsigned long long)ci.steps, ci.r[R_BX].e,
                   cj->r[R_BX].e);
        return ok ? 0 : 1;
    }
    return 1;
}

// A REWRITTEN OPCODE, Heretic's column drawer's shape: an unrolled loop of pieces, a RET written over the
// opcode of the piece the column ends at before the call and the piece's own opcode put back after it.
//   mov ecx,300 / L: mov eax,ecx / and eax,7 / imul edx,eax,4 / mov byte [edx+P],C3h / call P /
//   mov byte [edx+P],01h / dec ecx / jnz L / hlt / align 64 / P: (add ebx,ecx / add esi,ebx) x8 / ret
// The patched bytes must be GUARDED -- compared as the block runs -- not dropped: a few drops while the
// positions are learnt, then the loop runs translated, and the caller's stores beside it run on in
// its block instead of leaving it.
static int jit_patch_test(void) {
    static uint8_t prog[97];
    static const uint8_t head[] = {
        0xB9, 0x2C, 0x01, 0x00, 0x00, 0x89, 0xC8, 0x83, 0xE0, 0x07, 0x6B, 0xD0, 0x04,
        0xC6, 0x82, 0x40, 0x01, 0x00, 0x00, 0xC3, 0xE8, 0x27, 0x00, 0x00, 0x00,
        0xC6, 0x82, 0x40, 0x01, 0x00, 0x00, 0x01, 0x49, 0x75, 0xE2, 0xF4 };
    memset(prog, 0x90, sizeof prog);
    memcpy(prog, head, sizeof head);
    for (int k = 0; k < 8; k++) memcpy(prog + 64 + 4 * k, "\x01\xCB\x01\xDE", 4);
    prog[96] = 0xC3;
    static struct cpu16 ci;
    static struct cpu16_desc desc[2][CPU16_MAX_DESC];
    struct cpu16 *cs[2] = { &ci, &g_jca };
    uint8_t *arena[2] = { g_arena_i, g_arena_j };
    for (int r = 0; r < 2; r++) {
        struct cpu16 *c = cs[r];
        jit_pair_setup(c, desc[r], arena[r], JARENA, 0, r, prog, sizeof prog);
        const struct jit16_stats *st = r ? jit16_stats(c) : 0;
        uint64_t drops = st ? st->invalidated : 0, slow = st ? st->exit_slow : 0, ran = st ? st->run_insns : 0;
        for (int k = 0; k < 1000 && !c->fault; k++) {
            cpu16_run(c, 777);
            if (c->fault == FAULT_LIMIT) { c->fault = 0; c->fault_why[0] = 0; }
        }
        if (!r) continue;
        drops = st->invalidated - drops; slow = st->exit_slow - slow; ran = st->run_insns - ran;
        int same = ci.fault == g_jca.fault && ci.ip == g_jca.ip && ci.steps == g_jca.steps &&
                   !memcmp(arena[0], arena[1], JARENA);
        for (int i = 0; i < 8; i++) same = same && (i == R_SP || ci.r[i].e == g_jca.r[i].e);
        // An early exit or two a call: the RET, run by the interpreter, and a block made while a RET sat
        // in a piece meeting it put back. The two stores beside the loop are not exits (three a call).
        int ok = same && ci.fault == FAULT_HLT && drops <= 8 && ran * 2 > g_jca.steps && slow < 600;
        printf("%s jit: an opcode the program rewrites guarded as the block runs (%s at %x, %llu instructions, "
               "%llu translated; %llu dropped, %llu early exits)\n", ok ? "ok  " : "FAIL",
               cpu16_fault_name(g_jca.fault), (unsigned)g_jca.ip, (unsigned long long)g_jca.steps,
               (unsigned long long)ran, (unsigned long long)drops, (unsigned long long)slow);
        if (!same)
            printf("  interpreter: %s at %x, %llu instructions, ebx %08x esi %08x  jit: ebx %08x esi %08x\n",
                   cpu16_fault_name(ci.fault), (unsigned)ci.ip, (unsigned long long)ci.steps, ci.r[R_BX].e,
                   ci.r[R_SI].e, g_jca.r[R_BX].e, g_jca.r[R_SI].e);
        return ok ? 0 : 1;
    }
    return 1;
}

// 16-BIT CODE ON A 32-BIT STACK (SS's B bit set), DOS/4GW's interrupt code on the program's flat stack:
// PUSH, PUSHF, CALL, POP, POPF and RET use ESP, here past 64 KiB, where SP would wrap.
//   mov cx,300 / L: push cx / pushf / call F / popf / pop cx / dec cx / jnz L / hlt /
//   F: push bp / add bx,cx / pop bp / ret
static int jit_bigss_test(void) {
    static const uint8_t prog[] = {
        0xB9, 0x2C, 0x01, 0x51, 0x9C, 0xE8, 0x06, 0x00, 0x9D, 0x59, 0x49, 0x75, 0xF6, 0xF4,
        0x55, 0x01, 0xCB, 0x5D, 0xC3 };
    static struct cpu16 ci;
    static struct cpu16_desc desc[2][CPU16_MAX_DESC];
    struct cpu16 *cs[2] = { &ci, &g_j16 };
    uint8_t *arena[2] = { g16_arena_i, g16_arena_j };
    for (int r = 0; r < 2; r++) {
        struct cpu16 *c = cs[r];
        jit_pair_setup(c, desc[r], arena[r], J16_ARENA, 1, r, prog, sizeof prog);
        desc[r][E_STACK] = (struct cpu16_desc){ .base = arena[r] + 0x20000, .limit = 0x1FFFF, .kind = D_DATA,
                                                .owner = 3, .flags = CPU16_DF_BIG };
        c->r[R_SP].e = 0x1F000;
        cpu16_desc_changed(c);
        const struct jit16_stats *st = r ? jit16_stats(c) : 0;
        uint64_t slow = st ? st->exit_slow : 0, ran = st ? st->run_insns : 0;
        for (int k = 0; k < 1000 && !c->fault; k++) {
            cpu16_run(c, 777);
            if (c->fault == FAULT_LIMIT) { c->fault = 0; c->fault_why[0] = 0; }
        }
        if (!r) continue;
        slow = st->exit_slow - slow; ran = st->run_insns - ran;
        int same = ci.fault == g_j16.fault && ci.ip == g_j16.ip && ci.steps == g_j16.steps &&
                   !memcmp(arena[0], arena[1], J16_ARENA);
        for (int i = 0; i < 8; i++) same = same && ci.r[i].e == g_j16.r[i].e;
        int ok = same && ci.fault == FAULT_HLT && ran * 2 > g_j16.steps && slow < 30;
        printf("%s jit16: 16-bit code's stack on ESP while SS's B bit is set (%s at %x, %llu instructions, "
               "%llu translated, %llu early exits)\n", ok ? "ok  " : "FAIL", cpu16_fault_name(g_j16.fault),
               (unsigned)g_j16.ip, (unsigned long long)g_j16.steps, (unsigned long long)ran,
               (unsigned long long)slow);
        if (!same)
            printf("  interpreter: %s at %x, esp %08x ebx %08x  jit: esp %08x ebx %08x\n",
                   cpu16_fault_name(ci.fault), (unsigned)ci.ip, ci.r[R_SP].e, ci.r[R_BX].e, g_j16.r[R_SP].e,
                   g_j16.r[R_BX].e);
        return ok ? 0 : 1;
    }
    return 1;
}

// w16's OWN PROTECTED MODE'S FAR TRANSFERS in 16-bit code (jit16_x86.c's pm_far()), interpreted and
// translated over the same memory. Segment A (E_CODE):
//   mov cx,300 / L: call B:far1 / push cx / call far [20h] (B:far2) / call far [24h] (a thunk) /
//   call T:4 (a thunk) / int 60h / int 61h / int 62h / lar ax,[6] / lsl si,[6] / add [8],ax / add [10],si /
//   jmp far [28h] (B:back1) / C: pushf / push cs / push R / jmp B:iret1 / R: push B / push far3 / retf /
//   N: push cs / push N2 / pushf / push T / push 4 / iret (a thunk, returning to N2) / N2: dec cx /
//   jnz L / hlt
// Segment B (E_PMB): far1: inc word [0] / retf -- far2: add [2],cx / retf 2 -- INT 60h: push ax /
//   mov ax,[4] / add ax,cx / mov [4],ax / pop ax / iret -- back1: jmp A:C -- iret1: inc word [12] /
//   iret -- far3: add word [14],3 / jmp A:N.
// INT 60h is delivered into B the way the DPMI host's is (c->intr_delivers), INT 62h into a 32-bit
// segment (E_CODE32: inc word [10h] / o16 iret) with c->cs32 left to the next fetch as pm_deliver()
// leaves it, so a block must not go on into the 32-bit one; INT 61h and the thunks are the host's alone. A thunk reached through memory or by IRET is declined from inside the block --
// what the CALL pushed, or the IRET popped and set in FLAGS, put back -- and the interpreter calls it,
// once. The CALL is translated, its CS load in C (jit16_far_to()); the IRET is the interpreter's from
// inside the block (jit16_far()). `big`: all of it on a stack whose B bit is set.
#define E_PMB 5
#define E_PMT 6
#define E_SR2 7
static int pmfar_thunk(struct cpu16 *c, uint16_t sel, uint16_t off) {
    (void)sel;
    c->r[R_DX].w = (uint16_t)(c->r[R_DX].w + 7 + off);
    return 0;
}
static int pmfar_int(struct cpu16 *c, uint8_t n) {
    if (n == 0x61) { c->r[R_BX].w = (uint16_t)(c->r[R_BX].w + 5); return 0; }
    if (n != 0x60 && n != 0x62) return -1;
    cpu16_push(c, c->flags);
    cpu16_push(c, c->sreg[S_CS]);
    cpu16_push(c, (uint16_t)c->ip);
    c->flags &= (uint16_t)~(F_IF | F_TF);
    c->sreg[S_CS] = n == 0x60 ? SEL(E_PMB) : SEL(E_CODE32);
    c->ip = n == 0x60 ? 0x10 : 0;
    return 0;
}
static int jit_pmfar_test(int big) {
    static const uint8_t a[] = {
        0xB9, 0x2C, 0x01, 0x9A, 0x00, 0x00, 0x2F, 0x00, 0x51, 0xFF, 0x1E, 0x20, 0x00, 0xFF, 0x1E, 0x24,
        0x00, 0x9A, 0x04, 0x00, 0x37, 0x00, 0xCD, 0x60, 0xCD, 0x61, 0xCD, 0x62, 0x0F, 0x02, 0x06, 0x06,
        0x00, 0x0F, 0x03, 0x36, 0x06, 0x00, 0x01, 0x06, 0x08, 0x00, 0x01, 0x36, 0x0A, 0x00, 0xFF, 0x2E,
        0x28, 0x00, 0x9C, 0x0E, 0x68, 0x3C, 0x00, 0xEA, 0x30, 0x00, 0x2F, 0x00, 0x6A, 0x2F, 0x6A, 0x40,
        0xCB, 0x0E, 0x68, 0x4B, 0x00, 0x9C, 0x6A, 0x37, 0x6A, 0x04, 0xCF, 0x49, 0x75, 0xB5, 0xF4 };
    static const uint8_t b[] = {
        0xFF, 0x06, 0x00, 0x00, 0xCB, 0x90, 0x90, 0x90, 0x01, 0x0E, 0x02, 0x00, 0xCA, 0x02, 0x00, 0x90,
        0x50, 0xA1, 0x04, 0x00, 0x01, 0xC8, 0xA3, 0x04, 0x00, 0x58, 0xCF, 0x90, 0x90, 0x90, 0x90, 0x90,
        0xEA, 0x32, 0x00, 0x0F, 0x00, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
        0xFF, 0x06, 0x0C, 0x00, 0xCF, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
        0x83, 0x06, 0x0E, 0x00, 0x03, 0xEA, 0x41, 0x00, 0x0F, 0x00 };
    static const uint8_t h32[] = { 0x66, 0xFF, 0x05, 0x10, 0x00, 0x00, 0x00, 0x66, 0xCF };
    static struct cpu16 ci;
    static struct cpu16_desc desc[2][CPU16_MAX_DESC];
    struct cpu16 *cs[2] = { &ci, &g_j16 };
    uint8_t *arena[2] = { g16_arena_i, g16_arena_j };
    for (int r = 0; r < 2; r++) {
        struct cpu16 *c = cs[r];
        uint8_t *m = arena[r];
        jit_pair_setup(c, desc[r], m, J16_ARENA, 1, r, a, sizeof a);
        memcpy(m + 0x3000, b, sizeof b);
        desc[r][E_DATA].base = m + 0x8000;
        desc[r][E_PMB] = (struct cpu16_desc){ .base = m + 0x3000, .limit = sizeof b - 1, .kind = D_CODE, .owner = 4 };
        desc[r][E_PMT] = (struct cpu16_desc){ .kind = D_THUNK, .owner = 5 };
        memcpy(m + 0x3800, h32, sizeof h32);
        desc[r][E_CODE32] = (struct cpu16_desc){ .base = m + 0x3800, .limit = sizeof h32 - 1, .kind = D_CODE,
                                                 .owner = 6, .flags = CPU16_DF_BIG };
        if (big) desc[r][E_STACK].flags = CPU16_DF_BIG;
        static const uint16_t ptrs[][2] = { { 0x06, SEL(E_PMB) }, { 0x20, 0x0008 }, { 0x22, SEL(E_PMB) },
                                            { 0x24, 0x0000 }, { 0x26, SEL(E_PMT) }, { 0x28, 0x0020 },
                                            { 0x2A, SEL(E_PMB) } };
        for (unsigned i = 0; i < sizeof ptrs / sizeof ptrs[0]; i++) put16(m, 0x8000 + ptrs[i][0], ptrs[i][1]);
        c->thunk = pmfar_thunk;
        c->intr = pmfar_int;
        c->intr_delivers = 1;
        cpu16_desc_changed(c);
        const struct jit16_stats *st = r ? jit16_stats(c) : 0;
        uint64_t far = st ? st->far : 0, declined = st ? st->far_declined : 0, hits = st ? st->lookup_hit : 0,
                 ran = st ? st->run_insns : 0;
        for (int k = 0; k < 2000 && !c->fault; k++) {
            cpu16_run(c, 777);
            if (c->fault == FAULT_LIMIT) { c->fault = 0; c->fault_why[0] = 0; }
        }
        c->thunk = 0;
        c->intr = 0;
        c->intr_delivers = 0;
        if (!r) continue;
        far = st->far - far; declined = st->far_declined - declined; hits = st->lookup_hit - hits;
        ran = st->run_insns - ran;
        struct cpu16 *cj = c;
        int same = ci.fault == cj->fault && ci.ip == cj->ip && ci.steps == cj->steps && ci.flags == cj->flags &&
                   !memcmp(ci.sreg, cj->sreg, sizeof ci.sreg) && !memcmp(g16_arena_i, g16_arena_j, J16_ARENA);
        for (int i = 0; i < 8; i++) same = same && ci.r[i].e == cj->r[i].e;
        int sums = w16at(m, 0x8000) == 300 && w16at(m, 0x800C) == 300 && w16at(m, 0x8010) == 300 && w16at(m, 0x800E) == 900 &&
                   cj->r[R_DX].w == 300 * 29 && cj->r[R_BX].w == 300 * 5;
        int ok = same && sums && ci.fault == FAULT_HLT && ran * 2 > cj->steps && far > 0 && declined == 600 && hits > 0;
        printf("%s jit16: 16-bit protected mode's far CALL, JMP, RETF, IRET and INT n, thunks declined%s (%s at %x, "
               "%llu instructions, %llu translated, %llu taken, %llu declined, %llu cache jumps)\n",
               ok ? "ok  " : "FAIL", big ? ", on a big SS" : "", cpu16_fault_name(cj->fault), (unsigned)cj->ip, (unsigned long long)cj->steps,
               (unsigned long long)ran, (unsigned long long)far, (unsigned long long)declined,
               (unsigned long long)hits);
        if (!same) {
            printf("  interpreter: %s at %04x:%x, %llu instructions, flags %04x, cx %04x dx %04x sp %04x\n",
                   cpu16_fault_name(ci.fault), ci.sreg[S_CS], (unsigned)ci.ip, (unsigned long long)ci.steps,
                   ci.flags, ci.r[R_CX].w, ci.r[R_DX].w, ci.r[R_SP].w);
            printf("  jit:         %s at %04x:%x, %llu instructions, flags %04x, cx %04x dx %04x sp %04x\n",
                   cpu16_fault_name(cj->fault), cj->sreg[S_CS], (unsigned)cj->ip, (unsigned long long)cj->steps,
                   cj->flags, cj->r[R_CX].w, cj->r[R_DX].w, cj->r[R_SP].w);
            first_difference("arena", g16_arena_i, g16_arena_j, J16_ARENA);
        }
        return ok ? 0 : 1;
    }
    return 1;
}

// INT n FROM A 16-BIT BLOCK INTO A 32-BIT SEGMENT, delivered as pm_deliver() delivers (CS set, c->cs32
// left to the next fetch): mov cx,200 / L: int 62h / dec cx / jnz L / hlt; the handler (E_CODE32):
// push ds / push dword D2 / o16 pop ds / inc word [14h] / add esp,2 / pop ds / inc word [10h] / o16 iret.
// The o16 POP is its first call-out: a 16-bit block that went on into the handler's 32-bit block has
// jit16_callout() take that for 16-bit code still, whose DS may change under it, and [14h] lands in the
// old DS. Both are outside the arena, which a 32-bit block compiles in.
static int jit_int32_test(void) {
    static const uint8_t a[] = { 0xB9, 0xC8, 0x00, 0xCD, 0x62, 0x49, 0x75, 0xFB, 0xF4 };
    static const uint8_t h32[] = { 0x1E, 0x68, 0x3F, 0x00, 0x00, 0x00, 0x66, 0x1F, 0x66, 0xFF, 0x05, 0x14, 0x00, 0x00,
                                   0x00, 0x83, 0xC4, 0x02, 0x1F, 0x66, 0xFF, 0x05, 0x10, 0x00, 0x00, 0x00, 0x66, 0xCF };
    static uint8_t data[2][0x200];                     // E_DATA's, then E_SR2's
    static struct cpu16 ci;
    static struct cpu16_desc desc[2][CPU16_MAX_DESC];
    struct cpu16 *cs[2] = { &ci, &g_j16 };
    uint8_t *arena[2] = { g16_arena_i, g16_arena_j };
    for (int r = 0; r < 2; r++) {
        struct cpu16 *c = cs[r];
        uint8_t *m = arena[r];
        jit_pair_setup(c, desc[r], m, J16_ARENA, 1, r, a, sizeof a);
        memcpy(m + 0x3800, h32, sizeof h32);
        memset(data[r], 0, sizeof data[r]);
        desc[r][E_DATA] = (struct cpu16_desc){ .base = data[r], .limit = 0xFF, .kind = D_DATA, .owner = 2 };
        desc[r][E_SR2] = (struct cpu16_desc){ .base = data[r] + 0x100, .limit = 0xFF, .kind = D_DATA, .owner = 4 };
        desc[r][E_CODE32] = (struct cpu16_desc){ .base = m + 0x3800, .limit = sizeof h32 - 1, .kind = D_CODE,
                                                 .owner = 6, .flags = CPU16_DF_BIG };
        desc[r][E_STACK].flags = CPU16_DF_BIG;
        c->intr = pmfar_int;
        c->intr_delivers = 1;
        cpu16_desc_changed(c);
        for (int k = 0; k < 200 && !c->fault; k++) {
            cpu16_run(c, 777);
            if (c->fault == FAULT_LIMIT) { c->fault = 0; c->fault_why[0] = 0; }
        }
        c->intr = 0;
        c->intr_delivers = 0;
        if (!r) continue;
        int same = ci.fault == g_j16.fault && ci.ip == g_j16.ip && ci.steps == g_j16.steps &&
                   !memcmp(data[0], data[1], sizeof data[0]) && !memcmp(arena[0], arena[1], J16_ARENA);
        int ok = same && ci.fault == FAULT_HLT && w16at(data[1], 0x10) == 200 && w16at(data[1], 0x114) == 200;
        printf("%s jit16: INT n from 16-bit code into a 32-bit segment, DS outside the arena (%s at %x, "
               "%llu instructions, [10h] %u)\n", ok ? "ok  " : "FAIL", cpu16_fault_name(g_j16.fault),
               (unsigned)g_j16.ip, (unsigned long long)g_j16.steps, w16at(data[1], 0x10));
        if (!same) first_difference("arena", arena[0], arena[1], J16_ARENA);
        return ok ? 0 : 1;
    }
    return 1;
}

// w16's OWN PROTECTED MODE'S SEGMENT LOADS, FLAGS, ENTER AND POP r/m in 16-bit code (jit16_x86.c's
// pm_sreg(), pm_flags()), interpreted and translated over the same memory, 300 passes of:
//   L: mov es,D3 / mov dx,es / add [14],dx / push ds / mov ds,D2 / add [0],cx / pop ds / add [2],cx /
//   les di,[4] / add es:[di],cx / push ds / lds si,[8] / inc word [si] / pop ds / cli / pushf / pop ax /
//   add [18],ax / sti / pushf / popf / push cx / pop word [12] / push cx / pop bx / add [20],bx /
//   enter 6,0 / mov [bp-2],cx / add [bp-2],cx / push 0 / pop ax / mov ax,[bp-2] / add [16],ax / leave /
//   o32 push ds / o32 pop es / add es:[22],cx / push ss / pop ss / mov es,D3 / int 61h / dec cx / jnz L
// then mov es,SR4 (not present: #NP) / hlt. DS toggles between two selectors as Turbo Pascal's code
// does; LES reloads one. INT 61h frees D3 and makes it again in turn, so every other pass begins by
// reloading a selector ES still holds after its descriptor went -- the interpreter's freed_null makes
// ES 0 there, which the same-selector shortcut must not skip. A dword POP ES is still a call-out, which
// must leave c->jseg true for the access after it. The last load is refused from inside the block and
// faults where the interpreter's does. `big`: a stack whose B bit is set.
#define E_SR3 8
#define E_SR4 9
static int pmsreg_int(struct cpu16 *c, uint8_t n) {
    if (n != 0x61) return pmfar_int(c, n);
    struct cpu16_desc *d = &c->desc[E_SR3];
    d->kind = d->kind == D_DATA ? D_FREE : D_DATA;
    cpu16_desc_changed(c);
    return 0;
}
static int jit_pmsreg_test(int big) {
    static const uint8_t a[] = {
        0xB9, 0x2C, 0x01, 0xB8, 0x47, 0x00, 0x8E, 0xC0, 0x8C, 0xC2, 0x01, 0x16, 0x0E, 0x00, 0x1E, 0xB8,
        0x3F, 0x00, 0x8E, 0xD8, 0x01, 0x0E, 0x00, 0x00, 0x1F, 0x01, 0x0E, 0x02, 0x00, 0xC4, 0x3E, 0x04,
        0x00, 0x26, 0x01, 0x0D, 0x1E, 0xC5, 0x36, 0x08, 0x00, 0xFF, 0x04, 0x1F, 0xFA, 0x9C, 0x58, 0x01,
        0x06, 0x12, 0x00, 0xFB, 0x9C, 0x9D, 0x51, 0x8F, 0x06, 0x0C, 0x00, 0x51, 0x5B, 0x01, 0x1E, 0x14,
        0x00, 0xC8, 0x06, 0x00, 0x00, 0x89, 0x4E, 0xFE, 0x01, 0x4E, 0xFE, 0x6A, 0x00, 0x58, 0x8B, 0x46,
        0xFE, 0x01, 0x06, 0x10, 0x00, 0xC9, 0x66, 0x1E, 0x66, 0x07, 0x26, 0x01, 0x0E, 0x16, 0x00, 0x16,
        0x17, 0xB8, 0x47, 0x00, 0x8E, 0xC0, 0xCD, 0x61, 0x49, 0x75, 0x98, 0xB8, 0x4F, 0x00, 0x8E, 0xC0,
        0xF4 };
    static struct cpu16 ci;
    static struct cpu16_desc desc[2][CPU16_MAX_DESC];
    struct cpu16 *cs[2] = { &ci, &g_j16 };
    uint8_t *arena[2] = { g16_arena_i, g16_arena_j };
    for (int r = 0; r < 2; r++) {
        struct cpu16 *c = cs[r];
        uint8_t *m = arena[r];
        jit_pair_setup(c, desc[r], m, J16_ARENA, 1, r, a, sizeof a);
        desc[r][E_DATA].base = m + 0x8000;
        desc[r][E_SR2] = (struct cpu16_desc){ .base = m + 0xA000, .limit = 0xFFF, .kind = D_DATA, .owner = 4 };
        desc[r][E_SR3] = (struct cpu16_desc){ .base = m + 0xB000, .limit = 0xFFF, .kind = D_DATA, .owner = 5 };
        desc[r][E_SR4] = (struct cpu16_desc){ .base = m + 0xC000, .limit = 0xFFF, .kind = D_ABSENT, .owner = 5 };
        if (big) desc[r][E_STACK].flags = CPU16_DF_BIG;
        put16(m, 0x8004, 0x10); put16(m, 0x8006, SEL(E_SR2));
        put16(m, 0x8008, 0x20); put16(m, 0x800A, SEL(E_SR2));
        c->intr = pmsreg_int;
        c->intr_delivers = 1;
        c->freed_null = 1;
        cpu16_desc_changed(c);
        const struct jit16_stats *st = r ? jit16_stats(c) : 0;
        uint64_t loads = st ? st->sreg : 0, declined = st ? st->sreg_declined : 0, ran = st ? st->run_insns : 0;
        for (int k = 0; k < 2000 && !c->fault; k++) {
            cpu16_run(c, 777);
            if (c->fault == FAULT_LIMIT) { c->fault = 0; c->fault_why[0] = 0; }
        }
        c->intr = 0;
        c->intr_delivers = 0;
        c->freed_null = 0;
        if (!r) continue;
        loads = st->sreg - loads; declined = st->sreg_declined - declined; ran = st->run_insns - ran;
        struct cpu16 *cj = c;
        int same = ci.fault == cj->fault && ci.ip == cj->ip && ci.steps == cj->steps && ci.flags == cj->flags &&
                   !memcmp(ci.sreg, cj->sreg, sizeof ci.sreg) && !memcmp(g16_arena_i, g16_arena_j, J16_ARENA);
        for (int i = 0; i < 8; i++) same = same && ci.r[i].e == cj->r[i].e;
        int sums = w16at(m, 0xA000) == (uint16_t)45150 && w16at(m, 0xA010) == (uint16_t)45150 &&
                   w16at(m, 0xA020) == 300 && w16at(m, 0x800C) == 1 && w16at(m, 0x8016) == (uint16_t)45150 && w16at(m, 0x800E) == 150 * SEL(E_SR3);
        int ok = same && sums && ci.fault == FAULT_NP && ran * 2 > cj->steps && loads > 0 && declined == 1;
        printf("%s jit16: protected mode's segment loads, CLI, STI, POPF, ENTER and POP r/m%s (%s at %x, "
               "%llu instructions, %llu translated, %llu loads taken, %llu refused)\n",
               ok ? "ok  " : "FAIL", big ? ", on a big SS" : "", cpu16_fault_name(cj->fault), (unsigned)cj->ip,
               (unsigned long long)cj->steps, (unsigned long long)ran, (unsigned long long)loads,
               (unsigned long long)declined);
        if (!same) {
            printf("  interpreter: %s at %x, %llu instructions, es %04x dx %04x sp %04x bp %04x\n",
                   cpu16_fault_name(ci.fault), (unsigned)ci.ip, (unsigned long long)ci.steps, ci.sreg[S_ES],
                   ci.r[R_DX].w, ci.r[R_SP].w, ci.r[R_BP].w);
            printf("  jit:         %s at %x, %llu instructions, es %04x dx %04x sp %04x bp %04x\n",
                   cpu16_fault_name(cj->fault), (unsigned)cj->ip, (unsigned long long)cj->steps, cj->sreg[S_ES],
                   cj->r[R_DX].w, cj->r[R_SP].w, cj->r[R_BP].w);
            first_difference("arena", g16_arena_i, g16_arena_j, J16_ARENA);
        }
        return ok ? 0 : 1;
    }
    return 1;
}

// ENTER'S FRAME AGAINST SS'S LIMIT: on a 4 KiB stack from SP 0F00h, `L: push ax / enter 100h,0 / leave /
// jmp L` loses two bytes a pass until the frame goes below 0 -- SP wraps (or ESP, on a big SS) past the
// limit, and the ENTER takes #SS with BP and SP as it found them, translated as interpreted.
static int jit_enter_limit_test(int big) {
    static const uint8_t a[] = { 0x50, 0xC8, 0x00, 0x01, 0x00, 0xC9, 0xEB, 0xF8 };
    static struct cpu16 ci;
    static struct cpu16_desc desc[2][CPU16_MAX_DESC];
    struct cpu16 *cs[2] = { &ci, &g_j16 };
    uint8_t *arena[2] = { g16_arena_i, g16_arena_j };
    for (int r = 0; r < 2; r++) {
        struct cpu16 *c = cs[r];
        jit_pair_setup(c, desc[r], arena[r], J16_ARENA, 1, r, a, sizeof a);
        desc[r][E_STACK].limit = 0xFFF;
        if (big) desc[r][E_STACK].flags = CPU16_DF_BIG;
        c->r[R_SP].e = 0x0F00;
        cpu16_desc_changed(c);
        const struct jit16_stats *st = r ? jit16_stats(c) : 0;
        uint64_t ran = st ? st->run_insns : 0;
        for (int k = 0; k < 2000 && !c->fault; k++) {
            cpu16_run(c, 777);
            if (c->fault == FAULT_LIMIT) { c->fault = 0; c->fault_why[0] = 0; }
        }
        if (!r) continue;
        ran = st->run_insns - ran;
        struct cpu16 *cj = c;
        int same = ci.fault == cj->fault && ci.ip == cj->ip && ci.steps == cj->steps && ci.flags == cj->flags &&
                   !memcmp(g16_arena_i, g16_arena_j, J16_ARENA);
        for (int i = 0; i < 8; i++) same = same && ci.r[i].e == cj->r[i].e;
        int ok = same && ci.fault == FAULT_SS && ci.fault_ip == 1 && ci.r[R_SP].e == 0x100 && ci.r[R_BP].e == 0 &&
                 ran * 2 > cj->steps;
        printf("%s jit16: ENTER's frame past SS's limit%s (%s at %x, sp %x bp %x, %llu instructions, "
               "%llu translated)\n", ok ? "ok  " : "FAIL", big ? ", on a big SS" : "", cpu16_fault_name(ci.fault),
               (unsigned)ci.fault_ip, (unsigned)ci.r[R_SP].e, (unsigned)ci.r[R_BP].e, (unsigned long long)ci.steps,
               (unsigned long long)ran);
        if (!same)
            printf("  jit: %s at %x, sp %x bp %x, %llu instructions\n", cpu16_fault_name(cj->fault),
                   (unsigned)cj->fault_ip, (unsigned)cj->r[R_SP].e, (unsigned)cj->r[R_BP].e,
                   (unsigned long long)cj->steps);
        return ok ? 0 : 1;
    }
    return 1;
}

// ...AND IN 32-BIT CODE: INT n into a 32-bit handler going on in translated code, ES loads, a DS load
// that changes DS (the block leaves after it: DS's base is compiled in), ENTER and POP r/m, 200 passes of
//   int 62h (inc word [10h] / o16 iret) / push es / mov es,DATA / pop es / push ds / pop ds / mov es,D2 /
//   push ds / mov ds,D2 / add [40h],ecx / pop ds / enter 8,0 / mov [ebp-4],ecx / add [ebp-4],ecx / mov eax,[ebp-4] /
//   add [30h],eax / leave / push ecx / pop dword [34h] / push ecx / pop ebx / add [38h],ebx / cli / sti /
//   push 3000h / popfd (protected mode's mask drops IOPL, which real mode's keeps)
static int jit_pm32_test(void) {
    static const uint8_t a[] = {
        0xB9, 0xC8, 0x00, 0x00, 0x00, 0xCD, 0x62, 0x06, 0x66, 0xB8, 0x17, 0x00, 0x8E, 0xC0, 0x07, 0x1E,
        0x1F, 0x66, 0xB8, 0x3F, 0x00, 0x8E, 0xC0, 0x1E, 0x8E, 0xD8, 0x01, 0x0D, 0x40, 0x00, 0x00, 0x00,
        0x1F, 0xC8, 0x08, 0x00, 0x00, 0x89, 0x4D, 0xFC, 0x01, 0x4D, 0xFC, 0x8B, 0x45, 0xFC, 0x01, 0x05,
        0x30, 0x00, 0x00, 0x00, 0xC9, 0x51, 0x8F, 0x05, 0x34, 0x00, 0x00, 0x00, 0x51, 0x5B, 0x01, 0x1D,
        0x38, 0x00, 0x00, 0x00, 0xFA, 0xFB, 0x68, 0x00, 0x30, 0x00, 0x00, 0x9D, 0x49, 0x75, 0xB6, 0xF4 };
    static const uint8_t h32[] = { 0x66, 0xFF, 0x05, 0x10, 0x00, 0x00, 0x00, 0x66, 0xCF };
    static struct cpu16 ci;
    static struct cpu16_desc desc[2][CPU16_MAX_DESC];
    struct cpu16 *cs[2] = { &ci, &g_jca };
    uint8_t *arena[2] = { g_arena_i, g_arena_j };
    memset(g_istack, 0, sizeof g_istack);
    memset(g_jstack, 0, sizeof g_jstack);
    for (int r = 0; r < 2; r++) {
        struct cpu16 *c = cs[r];
        uint8_t *m = arena[r];
        jit_pair_setup(c, desc[r], m, JARENA, 0, r, a, sizeof a);
        memcpy(m + 0x3800, h32, sizeof h32);
        desc[r][E_CODE32] = (struct cpu16_desc){ .base = m + 0x3800, .limit = sizeof h32 - 1, .kind = D_CODE,
                                                 .owner = 6, .flags = CPU16_DF_BIG };
        desc[r][E_SR2] = (struct cpu16_desc){ .base = m + 0xA000, .limit = 0xFFF, .kind = D_DATA, .owner = 4 };
        c->intr = pmfar_int;
        c->intr_delivers = 1;
        cpu16_desc_changed(c);
        const struct jit16_stats *st = r ? jit16_stats(c) : 0;
        uint64_t loads = st ? st->sreg : 0, far = st ? st->far : 0, ran = st ? st->run_insns : 0;
        for (int k = 0; k < 2000 && !c->fault; k++) {
            cpu16_run(c, 777);
            if (c->fault == FAULT_LIMIT) { c->fault = 0; c->fault_why[0] = 0; }
        }
        c->intr = 0;
        c->intr_delivers = 0;
        if (!r) continue;
        loads = st->sreg - loads; far = st->far - far; ran = st->run_insns - ran;
        struct cpu16 *cj = c;
        int same = ci.fault == cj->fault && ci.ip == cj->ip && ci.steps == cj->steps && ci.flags == cj->flags &&
                   !memcmp(ci.sreg, cj->sreg, sizeof ci.sreg) && !memcmp(g_arena_i, g_arena_j, JARENA) &&
                   !memcmp(g_istack, g_jstack, sizeof g_istack);
        for (int i = 0; i < 8; i++) same = same && ci.r[i].e == cj->r[i].e;
        int sums = w16at(m, 0x10) == 200 && cj->r[R_BX].e == 1 && w16at(m, 0xA040) == (uint16_t)20100 && w16at(m, 0x34) == 1 &&
                   (m[0x30] | m[0x31] << 8 | m[0x32] << 16 | (uint32_t)m[0x33] << 24) == 2 * 20100;
        int ok = same && sums && ci.fault == FAULT_HLT && ran * 2 > cj->steps && loads > 0 && far > 0;
        printf("%s jit: 32-bit code's INT n into a 32-bit handler, segment loads, ENTER and POP r/m (%s at %x, "
               "%llu instructions, %llu translated, %llu loads taken, %llu INT n taken)\n", ok ? "ok  " : "FAIL",
               cpu16_fault_name(cj->fault), (unsigned)cj->ip, (unsigned long long)cj->steps,
               (unsigned long long)ran, (unsigned long long)loads, (unsigned long long)far);
        if (!same) {
            printf("  interpreter: %s at %04x:%x, %llu instructions, es %04x ds %04x esp %08x ebx %08x\n",
                   cpu16_fault_name(ci.fault), ci.sreg[S_CS], (unsigned)ci.ip, (unsigned long long)ci.steps,
                   ci.sreg[S_ES], ci.sreg[S_DS], ci.r[R_SP].e, ci.r[R_BX].e);
            printf("  jit:         %s at %04x:%x, %llu instructions, es %04x ds %04x esp %08x ebx %08x\n",
                   cpu16_fault_name(cj->fault), cj->sreg[S_CS], (unsigned)cj->ip, (unsigned long long)cj->steps,
                   cj->sreg[S_ES], cj->sreg[S_DS], cj->r[R_SP].e, cj->r[R_BX].e);
            first_difference("arena", g_arena_i, g_arena_j, JARENA);
        }
        return ok ? 0 : 1;
    }
    return 1;
}

// 32-BIT CODE'S READS THROUGH CS, translated: a load, a MOVZX and a switch's jump through a table kept in the
// code (Watcom's shape), 200 passes. CS's base is not DS's, so a read through the wrong one finds other bytes.
//   mov ecx,200 / L: mov eax,ecx / and eax,3 / mov esi,cs:[eax*4+D] / add edx,esi / movzx edi,byte cs:[D+4] /
//   add edx,edi / jmp cs:[eax*4+T] / four cases: add ebx,1|2|4|8, jmp N / N: dec ecx / jnz L / hlt / D: / T:
static int jit_cs32_test(void) {
    static const uint8_t a[] = {
        0xB9, 0xC8, 0x00, 0x00, 0x00, 0x89, 0xC8, 0x83, 0xE0, 0x03, 0x2E, 0x8B, 0x34, 0x85, 0x40, 0x00,
        0x00, 0x00, 0x01, 0xF2, 0x2E, 0x0F, 0xB6, 0x3D, 0x44, 0x00, 0x00, 0x00, 0x01, 0xFA, 0x2E, 0xFF,
        0x24, 0x85, 0x50, 0x00, 0x00, 0x00, 0x83, 0xC3, 0x01, 0xEB, 0x0F, 0x83, 0xC3, 0x02, 0xEB, 0x0A,
        0x83, 0xC3, 0x04, 0xEB, 0x05, 0x83, 0xC3, 0x08, 0xEB, 0x00, 0x49, 0x75, 0xC8, 0xF4, 0x90, 0x90,
        0x11, 0x00, 0x00, 0x00, 0x00, 0x22, 0x00, 0x00, 0x00, 0x00, 0x33, 0x00, 0x44, 0x00, 0x00, 0x00,
        0x26, 0x00, 0x00, 0x00, 0x2B, 0x00, 0x00, 0x00, 0x30, 0x00, 0x00, 0x00, 0x35, 0x00, 0x00, 0x00 };
    static struct cpu16 ci;
    static struct cpu16_desc desc[2][CPU16_MAX_DESC];
    struct cpu16 *cs[2] = { &ci, &g_jca };
    memset(g_istack, 0, sizeof g_istack);
    memset(g_jstack, 0, sizeof g_jstack);
    uint64_t ran = 0;
    uint32_t ended = 0;
    for (int r = 0; r < 2; r++) {
        struct cpu16 *c = cs[r];
        jit_pair_setup(c, desc[r], r ? g_arena_j : g_arena_i, JARENA, 0, r, a, sizeof a);
        const struct jit16_stats *st = r ? jit16_stats(c) : 0;
        if (st) {
            ran = st->run_insns;
            ended = st->stop_op[0x8B] + st->stop_0f[0xB6] + st->stop_op[0xFF];
        }
        for (int k = 0; k < 1000 && !c->fault; k++) {
            cpu16_run(c, 777);
            if (c->fault == FAULT_LIMIT) { c->fault = 0; c->fault_why[0] = 0; }
        }
        if (st) {
            ran = st->run_insns - ran;
            ended = st->stop_op[0x8B] + st->stop_0f[0xB6] + st->stop_op[0xFF] - ended;
        }
    }
    struct cpu16 *cj = &g_jca;
    int same = ci.fault == cj->fault && ci.ip == cj->ip && ci.steps == cj->steps && ci.flags == cj->flags;
    for (int i = 0; i < 8; i++) same = same && ci.r[i].e == cj->r[i].e;
    int ok = same && ci.fault == FAULT_HLT && ci.r[R_BX].e == 750 && ci.r[R_DX].e == 0x9FCB49A && ran * 2 > cj->steps && !ended;
    printf("%s jit: 32-bit code reads and jumps through tables in CS (%s, ebx %u edx %x, interpreted %u %x, "
           "%llu instructions, %llu translated, %u blocks ended before one)\n", ok ? "ok  " : "FAIL",
           cpu16_fault_name(cj->fault), (unsigned)cj->r[R_BX].e, (unsigned)cj->r[R_DX].e, (unsigned)ci.r[R_BX].e,
           (unsigned)ci.r[R_DX].e, (unsigned long long)cj->steps, (unsigned long long)ran, (unsigned)ended);
    return ok ? 0 : 1;
}

// A BLOCK'S LAST INSTRUCTION ACROSS A PAGE: MOV AX,1234h with its B8 the last byte of an arena page and
// its immediate on the next, in a loop that rewrites the immediate's high byte every 32nd pass (through
// ES, a data alias of the code). The block is listed on the first page only: the store, on the second,
// must still drop it. Code at E_CODE's offset FFCh (arena 1FFCh):
//   T: add bx,3 / mov ax,1234h / add [0],ax / test cl,31 / jnz M / inc byte es:[1001h] / M: dec cx /
//   jnz T / hlt
static int jit_cross_test(void) {
    static const uint8_t head[] = { 0xB9, 0xC8, 0x00, 0xE9, 0xF6, 0x0F };   // mov cx,200 / jmp T
    static const uint8_t tail[] = {
        0x83, 0xC3, 0x03, 0xB8, 0x34, 0x12, 0x01, 0x06, 0x00, 0x00, 0xF6, 0xC1, 0x1F, 0x75, 0x05, 0x26,
        0xFE, 0x06, 0x01, 0x10, 0x49, 0x75, 0xE9, 0xF4 };
    static struct cpu16 ci;
    static struct cpu16_desc desc[2][CPU16_MAX_DESC];
    struct cpu16 *cs[2] = { &ci, &g_j16 };
    uint8_t *arena[2] = { g16_arena_i, g16_arena_j };
    for (int r = 0; r < 2; r++) {
        struct cpu16 *c = cs[r];
        uint8_t *m = arena[r];
        jit_pair_setup(c, desc[r], m, J16_ARENA, 1, r, head, sizeof head);
        memmove(m + 0x1000, m + 0x100, sizeof head);
        memset(m + 0x100, 0, sizeof head);
        memcpy(m + 0x1FFC, tail, sizeof tail);
        desc[r][E_CODE] = (struct cpu16_desc){ .base = m + 0x1000, .limit = 0x1FFF, .kind = D_CODE, .owner = 1 };
        desc[r][E_DATA].base = m + 0x8000;
        desc[r][E_PMB] = (struct cpu16_desc){ .base = m + 0x1000, .limit = 0xFFFF, .kind = D_DATA, .owner = 4 };
        c->sreg[S_ES] = SEL(E_PMB);
        cpu16_desc_changed(c);
        const struct jit16_stats *st = r ? jit16_stats(c) : 0;
        uint64_t ran = st ? st->run_insns : 0, drops = st ? st->invalidated : 0;
        uint32_t movs = st ? st->stop_op[0xB8] : 0;
        for (int k = 0; k < 1000 && !c->fault; k++) {
            cpu16_run(c, 777);
            if (c->fault == FAULT_LIMIT) { c->fault = 0; c->fault_why[0] = 0; }
        }
        if (!r) continue;
        ran = st->run_insns - ran; drops = st->invalidated - drops; movs = st->stop_op[0xB8] - movs;
        int same = ci.fault == g_j16.fault && ci.ip == g_j16.ip && ci.steps == g_j16.steps &&
                   !memcmp(arena[0], arena[1], J16_ARENA);
        for (int i = 0; i < 8; i++) same = same && ci.r[i].e == g_j16.r[i].e;
        int ok = same && ci.fault == FAULT_HLT && ran * 2 > g_j16.steps && drops > 0 && !movs;
        printf("%s jit16: a block's last instruction across a page, its immediate rewritten there (%s at %x, "
               "%llu instructions, %llu translated, %llu dropped, %u blocks ended before the MOV)\n",
               ok ? "ok  " : "FAIL", cpu16_fault_name(g_j16.fault), (unsigned)g_j16.ip,
               (unsigned long long)g_j16.steps, (unsigned long long)ran, (unsigned long long)drops, movs);
        if (!same) {
            printf("  interpreter: [0] %04x bx %04x  jit: [0] %04x bx %04x\n", w16at(arena[0], 0x8000),
                   ci.r[R_BX].w, w16at(arena[1], 0x8000), g_j16.r[R_BX].w);
            first_difference("arena", arena[0], arena[1], J16_ARENA);
        }
        return ok ? 0 : 1;
    }
    return 1;
}

// REAL MODE (stage 6): a program of what real-mode code is made of and protected-mode blocks call
// out or end at, run in slices interpreted and translated over the same memory. Segment A (1000h):
//   mov cx,300 / L: mov ax,2000h / mov ds,ax / mov es,ax / les di,[0] / mov es:[di],cx / lds si,[4] /
//   add [si],cx / push ds / pop es / pushf / pop ax / or al,1 / push ax / popf / adc word [30h],0 /
//   pushf / pop word [32h] / push 0203h / popf / pushf / pop word [34h] / cli / pushf / pop word [36h] /
//   sti / call 1800h:far1 / push cx / call far [8] / int 60h / int 61h /
//   test cl,15 / jnz N / mov word [78h],3 / pushf / pop ax / or ax,100h / push ax / popf /
//   inc word [40h] x4 / N: mov cs:[P+1],cl / P: mov al,0 / add [50h],al / lss sp,[60h] /
//   jmp far [0Ch] / C: dec cx / jnz L / hlt
// Segment B (1800h): far1: inc word [70h] / retf -- far2: add [72h],cx / retf 2 -- INT 60h: push ax /
//   mov ax,[74h] / add ax,cx / mov [74h],ax / pop ax / iret -- INT 1: push bp / mov bp,sp / push bx /
//   mov bx,[bp+2] / add [7Ah],bx / pop bx / inc word [76h] / dec word [78h] / jnz k /
//   and word [bp+6],FEFFh / k: pop bp / iret --
//   back1: jmp 1000h:C.
// INT 61h is a BOP stub (C4 C4 07 / iret) whose host call adds 7 to DX. Real mode looks like V86
// (c->v86), so every FLAGS write must keep IOPL 3 -- POPF's of a word without it too ([34h]). Every
// 16th pass sets TF: the interpreter traps after each instruction until the INT 1 handler clears it,
// summing the IPs it trapped at, so a trap taken late is seen.
static int jit_real_test(void) {
    static const uint8_t a[] = {
        0xB9, 0x2C, 0x01, 0xB8, 0x00, 0x20, 0x8E, 0xD8, 0x8E, 0xC0, 0xC4, 0x3E, 0x00, 0x00, 0x26, 0x89,
        0x0D, 0xC5, 0x36, 0x04, 0x00, 0x01, 0x0C, 0x1E, 0x07, 0x9C, 0x58, 0x0C, 0x01, 0x50, 0x9D, 0x83,
        0x16, 0x30, 0x00, 0x00, 0x9C, 0x8F, 0x06, 0x32, 0x00, 0x68, 0x03, 0x02, 0x9D, 0x9C, 0x8F, 0x06,
        0x34, 0x00, 0xFA, 0x9C, 0x8F, 0x06, 0x36, 0x00, 0xFB, 0x9A, 0x00, 0x00, 0x00, 0x18, 0x51, 0xFF,
        0x1E, 0x08, 0x00, 0xCD, 0x60, 0xCD, 0x61, 0xF6, 0xC1, 0x0F, 0x75, 0x1D, 0xC7, 0x06, 0x78, 0x00,
        0x03, 0x00, 0x9C, 0x58, 0x0D, 0x00, 0x01, 0x50, 0x9D, 0xFF, 0x06, 0x40, 0x00, 0xFF, 0x06, 0x40,
        0x00, 0xFF, 0x06, 0x40, 0x00, 0xFF, 0x06, 0x40, 0x00, 0x2E, 0x88, 0x0E, 0x6F, 0x00, 0xB0, 0x00,
        0x00, 0x06, 0x50, 0x00, 0x0F, 0xB2, 0x26, 0x60, 0x00, 0xFF, 0x2E, 0x0C, 0x00, 0x49, 0x75, 0x83,
        0xF4 };
    static const uint8_t b[] = {
        0xFF, 0x06, 0x70, 0x00, 0xCB, 0x01, 0x0E, 0x72, 0x00, 0xCA, 0x02, 0x00, 0x50, 0xA1, 0x74, 0x00,
        0x01, 0xC8, 0xA3, 0x74, 0x00, 0x58, 0xCF, 0x55, 0x89, 0xE5, 0x53, 0x8B, 0x5E, 0x02, 0x01, 0x1E,
        0x7A, 0x00, 0x5B, 0xFF, 0x06, 0x76, 0x00, 0xFF, 0x0E, 0x78, 0x00, 0x75, 0x05, 0x81, 0x66, 0x06,
        0xFF, 0xFE, 0x5D, 0xCF, 0xEA, 0x7D, 0x00, 0x00, 0x10 };
    static const uint8_t bop[] = { 0xC4, 0xC4, 0x07, 0xCF };
    static struct cpu16 ci;
    struct cpu16 *cs[2] = { &ci, &g_jr };
    uint8_t *arena[2] = { gr_arena_i, gr_arena_j };
    for (int r = 0; r < 2; r++) {
        struct cpu16 *c = cs[r];
        uint8_t *m = arena[r];
        real_reset(c, m, JR_ARENA);
        memcpy(m + 0x10000, a, sizeof a);
        memcpy(m + 0x18000, b, sizeof b);
        memcpy(m + 0x1C000, bop, sizeof bop);
        static const uint16_t ptrs[][2] = { { 0x00, 0x0010 }, { 0x02, 0x2000 }, { 0x04, 0x0020 }, { 0x06, 0x2000 },
                                            { 0x08, 0x0005 }, { 0x0A, 0x1800 }, { 0x0C, 0x0034 }, { 0x0E, 0x1800 },
                                            { 0x60, 0xFFF0 }, { 0x62, 0x3000 } };
        for (unsigned i = 0; i < sizeof ptrs / sizeof ptrs[0]; i++) put16(m, 0x20000 + ptrs[i][0], ptrs[i][1]);
        put16(m, 0x60 * 4, 0x000C); put16(m, 0x60 * 4 + 2, 0x1800);
        put16(m, 0x61 * 4, 0x0000); put16(m, 0x61 * 4 + 2, 0x1C00);
        put16(m, 0x01 * 4, 0x0017); put16(m, 0x01 * 4 + 2, 0x1800);
        c->v86 = 1;
        c->bop = real_bop;
        c->sreg[S_CS] = 0x1000;
        c->sreg[S_DS] = c->sreg[S_ES] = 0x2000;
        c->sreg[S_SS] = 0x3000;
        c->r[R_SP].e = 0xFFF0;
        c->flags = cpu16_real_flags(c, 0x0202);
        const struct jit16_stats *st = r ? jit16_stats(c) : 0;
        for (int k = 0; k < 2000 && !c->fault; k++) {
            cpu16_run(c, 777);
            if (c->fault == FAULT_LIMIT) { c->fault = 0; c->fault_why[0] = 0; }
        }
        if (!r) continue;
        struct cpu16 *cj = c;
        int same = ci.fault == cj->fault && ci.ip == cj->ip && ci.steps == cj->steps && ci.flags == cj->flags &&
                   !memcmp(ci.sreg, cj->sreg, sizeof ci.sreg) && !memcmp(gr_arena_i, gr_arena_j, JR_ARENA);
        for (int i = 0; i < 8; i++) same = same && ci.r[i].e == cj->r[i].e;
        unsigned traps = w16at(gr_arena_j, 0x20076), iopl = w16at(gr_arena_j, 0x20034) & 0x3000,
                 cli = w16at(gr_arena_j, 0x20036) & F_IF;
        int ok = same && ci.fault == FAULT_HALT && st->run_insns * 2 > cj->steps && st->lookup_hit > 0 &&
                 traps == 18 * 3 && iopl == 0x3000 && !cli && cj->r[R_DX].w == 300 * 7;
        printf("%s jit16: real mode -- segment loads, far calls and returns, INT n and IRET, POPF, a BOP, "
               "a stored-into CS, the trap flag (%s at %x, %llu instructions, %llu translated, %llu cache jumps, "
               "%u traps)\n", ok ? "ok  " : "FAIL", cpu16_fault_name(cj->fault), (unsigned)cj->ip,
               (unsigned long long)cj->steps, (unsigned long long)st->run_insns,
               (unsigned long long)st->lookup_hit, traps);
        if (!same) {
            printf("  interpreter: %s at %04x:%x, %llu instructions, flags %04x, cx %04x dx %04x sp %04x\n",
                   cpu16_fault_name(ci.fault), ci.sreg[S_CS], (unsigned)ci.ip, (unsigned long long)ci.steps,
                   ci.flags, ci.r[R_CX].w, ci.r[R_DX].w, ci.r[R_SP].w);
            printf("  jit:         %s at %04x:%x, %llu instructions, flags %04x, cx %04x dx %04x sp %04x\n",
                   cpu16_fault_name(cj->fault), cj->sreg[S_CS], (unsigned)cj->ip, (unsigned long long)cj->steps,
                   cj->flags, cj->r[R_CX].w, cj->r[R_DX].w, cj->r[R_SP].w);
            first_difference("arena", gr_arena_i, gr_arena_j, JR_ARENA);
        }
        return ok ? 0 : 1;
    }
    return 1;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "fuzz")) {
        g_rng = argc > 3 ? (uint32_t)atoi(argv[3]) * 2654435761u : 99;
        int jit = argc > 4 && !strcmp(argv[4], "jit");
        int r = fuzz(argc > 2 ? (unsigned)atoi(argv[2]) : 20000, jit);
        if (r || !jit) return r;
        // The chained cases again, where ASan sees the flush from inside a call-out.
        g_jca.lin = g_arena_j;
        g_jca.lin_size = JARENA;
        g_j16.lin = g16_arena_j;
        g_j16.lin_size = J16_ARENA;
        g_jr.lin = gr_arena_j;
        g_jr.lin_size = JR_ARENA;
        if (jit16_init(&g_jca, 1) < 0 || jit16_init(&g_j16, 1) < 0 || jit16_init(&g_jr, 1) < 0) {
            fprintf(stderr, "no JIT\n");
            return 2;
        }
        return jit_chain_test(0) | jit_chain_test(1) | jit_smc_test(0) | jit_smc_test(1) | jit_patch_test() |
               jit_bigss_test() | jit_pmfar_test(0) | jit_pmfar_test(1) | jit_int32_test() | jit_cross_test() |
               jit_pmsreg_test(0) | jit_pmsreg_test(1) | jit_enter_limit_test(0) |
               jit_enter_limit_test(1) | jit_pm32_test() | jit_cs32_test() |
               jit_real_test();
    }
    unsigned cases = argc > 1 ? (unsigned)atoi(argv[1]) : 100000;
    g_rng = (argc > 2 ? (uint32_t)atoi(argv[2]) : 1) * 2654435761u ^ 0x9E3779B9u;
    if (!g_rng) g_rng = 1;
    host_x87_quirks();
    if (g_no_fcs_fds || g_fdp_on_exception)
        printf("host x87: FCS/FDS %s, FDP/FOP %s\n", g_no_fcs_fds ? "not stored, not compared" : "compared",
               g_fdp_on_exception ? "compared only after an unmasked exception" : "compared");
    g_code = low_map(0x10000);
    g_data = low_map(0x10000);
    g_stack = low_map(0x10000);
    g_lowstack = low_map(0x10000);
    g_use32 = argc > 3 && !strcmp(argv[3], "32");
    g_jit = argc > 4 && !strcmp(argv[4], "jit");
    // `seq`: each case is 2-6 instructions whose flags are all defined, so the lazy flags carried
    // from one to the next must come out exactly; the interpreter is the oracle (the single cases
    // prove it against the CPU), and nothing runs natively.
    g_seq = g_jit && argc > 5 && !strcmp(argv[5], "seq");
    // `real`, last: the 16-bit cases in real mode (stage 6), paragraphs for segments.
    g_real = g_jit && !g_use32 && !strcmp(argv[argc - 1], "real");
    if (g_jit && !g_use32) {
        g_j16.lin = g16_arena_j;
        g_j16.lin_size = J16_ARENA;
        g_j16.lin_origin = 0x80000000u;
        g_jr.lin = gr_arena_j;
        g_jr.lin_size = JR_ARENA;
        if (jit16_init(&g_j16, 1) < 0 || jit16_init(&g_jr, 1) < 0) { fprintf(stderr, "no JIT\n"); return 2; }
        g_jrng = (argc > 2 ? (uint32_t)atoi(argv[2]) : 1) * 0x9E3779B9u | 1;
    } else if (g_jit) {
        g_jca.lin = g_arena_j;
        g_jca.lin_size = JARENA;
        g_jca.lin_origin = 0x80000000u;
        if (jit16_init(&g_jc, 1) < 0 || jit16_init(&g_jca, 1) < 0) { fprintf(stderr, "no JIT\n"); return 2; }
        g_jrng = (argc > 2 ? (uint32_t)atoi(argv[2]) : 1) * 0x9E3779B9u | 1;
    }
    unsigned tick_bad = g_jit && g_use32 ? (unsigned)jit_tick_test() + (unsigned)jit_mmio_test() + (unsigned)jit_card_test() + (unsigned)jit_movsd_test() + (unsigned)jit_down_test()
                                          : 0;
    if (g_jit && !g_real) tick_bad += (unsigned)jit_chain_test(!g_use32) + (unsigned)jit_smc_test(!g_use32) +
                                      (unsigned)(g_use32 ? jit_patch_test() + jit_pm32_test() + jit_cs32_test()
                                                         : jit_bigss_test() + jit_pmfar_test(0) + jit_pmfar_test(1) +
                                                           jit_int32_test() + jit_cross_test() + jit_pmsreg_test(0) +
                                                           jit_pmsreg_test(1) +
                                                           jit_enter_limit_test(0) + jit_enter_limit_test(1));
    if (g_real) tick_bad += (unsigned)jit_real_test();
    if (!g_jit && !g_use32) tick_bad += (unsigned)cs32_back_test();
    set_ldt(E_CODE, g_code, 1, g_use32);
    set_ldt(E_DATA, g_data, 0, 0);
    set_ldt(E_STACK, g_stack, 0, g_use32);

    unsigned bad = 0, skipped = 0, ran = 0;
    for (unsigned k = 0; k < cases && bad < 20; k++) {
        struct regs in;
        for (int i = 0; i < 8; i++) {
            in.r[i] = (uint16_t)(rnd() % 0x7000);
            in.rh[i] = (uint16_t)rnd();
        }
        in.r[R_AX] = (uint16_t)rnd();
        in.r[R_DX] = (uint16_t)rnd();
        in.r[R_CX] = (uint16_t)rnd();
        in.r[R_SP] = TEST_SP;
        in.rh[R_SP] = 0;
        in.flags = (uint16_t)((rnd() & (F_CF | F_PF | F_AF | F_ZF | F_SF | F_DF | F_OF)) | F_IF | 2);
        uint8_t test[24 * 6];
        uint16_t undef = 0;
        // x87 cases: one ESC instruction against the CPU, or a sequence mixing them with the rest
        // (`seq`), whose state stays on the host's FPU from one to the next in translated code.
        int fp = rnd() % 4 == 0;
        uint8_t fin[108], fout[108], fw16[108];
        unsigned len = 0;
        g_sreg32 = 0;
        g_privileged = 0;
        if (g_seq) {
            for (unsigned n = 2 + rnd() % 5, tries = 0; n && tries < 200; tries++) {
                uint8_t one[24];
                unsigned l;
                if (fp && rnd() & 1) { undef = 0; l = gen_x87(one, &in); }   // defines every flag it leaves
                else l = gen(one, &undef, &in);
                // A shift by CL's defined flags depend on CL when it RUNS, which an earlier
                // instruction of the sequence may have changed: gen() judged them by CL now.
                unsigned k = 0;
                while (k < l && (one[k] == 0x66 || one[k] == 0x67 || one[k] == 0x65)) k++;
                int by_cl = k < l && (one[k] == 0xD2 || one[k] == 0xD3 ||
                                      (one[k] == 0x0F && k + 1 < l && (one[k + 1] == 0xA5 || one[k + 1] == 0xAD)));
                if (undef || by_cl) continue;
                memcpy(test + len, one, l);
                len += l;
                n--;
            }
            undef = 0;
        } else {
            len = fp ? gen_x87(test, &in) : gen(test, &undef, &in);
        }
        if (fp) rand_x87(fin);
        else {
            __asm__ volatile("fninit\n\tfnsave %0" : "=m"(fin) : : "memory");
        }
        for (unsigned i = 0; i < 0x10000; i += 4) {
            uint32_t v = rnd();
            memcpy(g_idata + i, &v, 4);
        }
        memcpy(g_data, g_idata, 0x10000);
        memset(g_istack, 0, sizeof g_istack);
        for (unsigned i = 0; i < CMP_STACK; i++) g_istack[i] = (uint8_t)(i * 7);
        memcpy(g_istack + TEST_SP - 2, &in.flags, 2);    // where the native prologue's popf took them from
        if (g_use32) {                                    // ...under the dword its `push data` left
            uint16_t sel = SEL(E_DATA);
            memcpy(g_istack + TEST_SP - 4, &sel, 2);
        }
        memcpy(g_stack, g_istack, 0x10000);

        // The interpreter.
        struct cpu16 c;
        memset(&c, 0, sizeof c);
        memset(g_desc, 0, sizeof g_desc);
        c.desc = g_desc;
        memset(g_icode, 0x90, sizeof g_icode);
        memcpy(g_icode, test, len);
        g_desc[E_CODE] = (struct cpu16_desc){ .base = g_icode, .limit = 0xFFFF, .kind = D_CODE, .owner = 1 };
        g_desc[E_DATA] = (struct cpu16_desc){ .base = g_idata, .limit = 0xFFFF, .kind = D_DATA, .owner = 2 };
        g_desc[E_STACK] = (struct cpu16_desc){ .base = g_istack, .limit = 0xFFFF, .kind = D_DATA, .owner = 3 };
        if (g_use32) g_desc[E_CODE].flags = g_desc[E_STACK].flags = CPU16_DF_BIG;
        for (int i = 0; i < 8; i++) c.r[i].e = (uint32_t)in.rh[i] << 16 | in.r[i];
        c.flags = in.flags;
        c.sreg[S_CS] = SEL(E_CODE);
        c.sreg[S_DS] = c.sreg[S_ES] = c.sreg[S_GS] = SEL(E_DATA);
        c.sreg[S_SS] = SEL(E_STACK);
        c.ip = 0;
        cpu16_x87_load(&c, fin);
        for (int s = 0; s < 4096 && c.ip < len && !c.fault; s++) cpu16_step(&c);   // the loop cases' room
        // The JIT's run before the skip: a case the interpreter faults on is exactly where a wrong
        // limit check would show, and the fault must come out the same.
        if (g_jit && (g_use32 ? jit_differs(&in, test, len, undef, fin) : jit16_differs(&in, test, len, undef, fin)))
            bad++;
        if (c.fault || (fp && x87_reads_harness(&c))) {   // divide errors and the like: not run natively
            skipped++;
            continue;
        }
        if (g_seq || g_privileged) { ran++; continue; }

        // The CPU.
        for (int i = 0; i < 8; i++) {
            uint32_t e = (uint32_t)in.rh[i] << 16 | in.r[i];
            memcpy(g_stack + IN_BLOCK + 4 * i, &e, 4);
        }
        memcpy(g_stack + IN_BLOCK + 0x20, &in.flags, 2);
        unsigned at = build_native(test, len);
        run_native(fin, fout);
        cpu16_x87_save(&c, fw16);
        struct regs out;
        for (int i = 0; i < 8; i++) {
            uint32_t e;
            memcpy(&e, g_stack + OUT_BLOCK + 4 * i, 4);
            out.r[i] = (uint16_t)e;
            out.rh[i] = (uint16_t)(e >> 16);
        }
        memcpy(&out.flags, g_stack + OUT_BLOCK + 0x20, 2);
        ran++;

        // The epilogue's pushf wrote the flags just below the final SP, where
        // the interpreter (which runs no epilogue) left the bytes alone.
        int high = g_sreg32 && w16at(g_istack, TEST_SP - 2) != 0;
        if (g_sreg32) memcpy(g_stack + TEST_SP - 2, g_istack + TEST_SP - 2, 2);
        uint16_t below = (uint16_t)(out.r[R_SP] - 2);
        if (below < CMP_STACK - 1) memcpy(g_stack + below, g_istack + below, 2);
        uint16_t fmask = (uint16_t)((F_CF | F_PF | F_AF | F_ZF | F_SF | F_DF | F_OF) & ~undef);
        int fdiff = fp && x87_differs(fout, fw16, at, len);
        int diff = high || regs_differ(&out, &c) || ((out.flags ^ c.flags) & fmask)
                || memcmp(g_data, g_idata, 0x10000) || memcmp(g_stack, g_istack, CMP_STACK) || fdiff;
        if (diff) {
            char d[64];
            dis(test, len, d);
            printf("FAIL %s\n  in   ", d);
            for (int i = 0; i < 8; i++) printf("%04x%04x ", in.rh[i], in.r[i]);
            printf("fl %04x\n  cpu  ", in.flags);
            for (int i = 0; i < 8; i++) printf("%04x%04x ", out.rh[i], out.r[i]);
            printf("fl %04x\n  w16  ", out.flags & fmask);
            for (int i = 0; i < 8; i++) printf("%08x ", c.r[i].e);
            printf("fl %04x\n", c.flags & fmask);
            first_difference("data", g_data, g_idata, 0x10000);
            first_difference("stack", g_stack, g_istack, CMP_STACK);
            if (fp) {
                printf("  fpu in   ");
                x87_print(fin);
                printf("  fpu cpu  ");
                x87_print(fout);
                printf("  fpu w16  ");
                x87_print(fw16);
            }
            bad++;
        }
    }
    if (g_jit && !g_use32)
        printf("jit: %u cases entered translated code, %u instructions ran there (shapes %u %u %u), "
               "%llu left before an access, %llu blocks dropped by a store into them, %u not compared (still "
               "looping after 4096 instructions)\n", g_jit_ran, g_jit_insns,
               g_j16_shape[0], g_j16_shape[1], g_j16_shape[2],
               (unsigned long long)jit16_stats(g_real ? &g_jr : &g_j16)->exit_slow,
               (unsigned long long)jit16_stats(g_real ? &g_jr : &g_j16)->invalidated, g_j16_long);
    else if (g_jit)
        printf("jit: %u cases entered translated code, %u instructions ran there (shapes %u %u %u), "
               "%llu left before an access, %llu blocks dropped by a store into them\n", g_jit_ran, g_jit_insns,
               g_jit_shape[0], g_jit_shape[1], g_jit_shape[2],
               (unsigned long long)(jit16_stats(&g_jc)->exit_slow + jit16_stats(&g_jca)->exit_slow),
               (unsigned long long)jit16_stats(&g_jca)->invalidated);
    bad += tick_bad;
    printf("cases %u ran %u skipped %u failed %u\n", ran + skipped, ran, skipped, bad);
    return bad ? 1 : 0;
}
