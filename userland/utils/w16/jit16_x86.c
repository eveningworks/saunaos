// jit16_x86.c -- the JIT's translator: one basic block of a Win386 program's 32-bit flat code,
// decoded and re-emitted as an x86-64 function `uint32_t block(struct cpu16 *c)` that runs it
// against the CPU's state and returns how many guest instructions it completed (jit16.h).
//
// THE GUEST IS x86 TOO, so most instructions are re-emitted AS THEMSELVES with their operands
// moved: a guest register is its slot in struct cpu16 ([rbx+n]), a guest memory operand is
// [base+rax] once its offset is computed and checked. The host instruction then sets exactly the
// flags the guest one would.
//
// FLAGS ARE LAZY -- the largest single saving DOSBox's and QEMU's translators get. A flag an
// instruction sets lives only in the HOST's flags (`pend`) until something needs c->flags: a
// check that clobbers the host's (every memory access, which may leave the block), a reader the
// host's no longer hold (`valid`), or the block's end. Most are overwritten first and never
// written back at all.
//
// THE CHECKS ARE THE INTERPRETER'S, made before the instruction has any effect: the segment
// limit, the arena's bounds and, for a store, whether the bytes hold translated code. A failed
// one leaves the block at that instruction with nothing changed, and the interpreter runs it --
// so a guest fault is always the interpreter's, reported as it always was.
//
// 16-BIT CODE (x->b16) is the same instructions at other default sizes -- a word operand, a 16-bit
// address that wraps at 64 KiB, IP wrapping too, SP not ESP -- with one difference of shape: its
// segments are not compiled in. Every access reads the segment's arena offset and reach from
// c->jseg (cpu16.h), so ES, DS and SS may change under a running block (jit16.c).
//
// REAL MODE is 16-bit code too, CS a paragraph's hidden descriptor; what protected mode hands C for a
// descriptor -- a segment load (pm_sreg()), a far transfer, INT n, IRET (pm_far()) -- needs none there
// and is translated inline (supported16(), real_only()).
#include "jit16_internal.h"
#include <stdlib.h>
#include <string.h>

// --- the guest's state, as the host code addresses it (rbx = struct cpu16 *) ----------------

#define OFF_R(i)  ((int)offsetof(struct cpu16, r) + 4 * (i))
#define OFF_FLAGS ((int)offsetof(struct cpu16, flags))
#define OFF_JIT_FL ((int)offsetof(struct cpu16, jit_fl))
#define OFF_AC    ((int)offsetof(struct cpu16, ac))
#define OFF_IP    ((int)offsetof(struct cpu16, ip))
#define OFF_SREG(s) ((int)offsetof(struct cpu16, sreg) + 2 * (s))
#define OFF_JSEG(s) ((int)offsetof(struct cpu16, jseg) + (int)sizeof(struct cpu16_jseg) * (s))
#define OFF_JSEG_REND(s) (OFF_JSEG(s) + (int)offsetof(struct cpu16_jseg, rend))
#define OFF_JSEG_WEND(s) (OFF_JSEG(s) + (int)offsetof(struct cpu16_jseg, wend))
#define OFF_JSEG_SEL(s) ((int)offsetof(struct cpu16, jseg_sel) + 2 * (s))
#define OFF_SS_BIG ((int)offsetof(struct cpu16, jseg_ss_big))
#define OFF_SEGC(s) ((int)offsetof(struct cpu16, segc) + (int)sizeof(void *) * (s))
#define OFF_SEGC_SEL(s) ((int)offsetof(struct cpu16, segc_sel) + 2 * (s))
#define OFF_RM(s, f) ((int)offsetof(struct cpu16, rm) + (int)sizeof(struct cpu16_desc) * (s) + (int)offsetof(struct cpu16_desc, f))
#define OFF_V86 ((int)offsetof(struct cpu16, v86))
#define OFF_STEPS ((int)offsetof(struct cpu16, steps))
#define OFF_JIT_STOP ((int)offsetof(struct cpu16, jit_stop))
#define OFF_JIT_EARLY ((int)offsetof(struct cpu16, jit_early))
#define OFF_JIT_FROM ((int)offsetof(struct cpu16, jit_from))
#define OFF_JIT_EXIT ((int)offsetof(struct cpu16, jit_exit))
#define OFF_X87(f) ((int)offsetof(struct cpu16, x87) + (int)offsetof(struct cpu16_x87, f))
_Static_assert(offsetof(struct cpu16, r) + 32 <= 127 && offsetof(struct cpu16, flags) <= 127 &&
               offsetof(struct cpu16, ip) <= 127 && offsetof(struct cpu16, sreg) + 12 <= 127,
               "the guest state is reached with 8-bit displacements");
_Static_assert(offsetof(struct cpu16_x87, fop) == offsetof(struct cpu16_x87, fcs) + 2,
               "x87(): FCS and FOP are one dword store");

#define ALL6 (F_CF | F_PF | F_AF | F_ZF | F_SF | F_OF)

// Host registers. rbx: the CPU; r12: DS's base; r13: the code-line map; r14: SS's base; r15: the
// instructions this run completed and has not yet counted -- earlier passes of a looping block, the
// blocks chained before this one -- as a signed 64-bit count, negative once a call-out has added
// them to c->steps (callout()). The epilogue adds it to what the block returns.
// rax, rcx, rdx, r8, r9 are scratch within one instruction.
enum { RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15 };

// --- emitting bytes -----------------------------------------------------------------------

struct em { uint8_t *p, *start, *end; int bad; };

static void b1(struct em *e, unsigned v) {
    if (e->p < e->end) *e->p++ = (uint8_t)v;
    else e->bad = 1;
}
static void b4(struct em *e, uint32_t v) { for (int i = 0; i < 4; i++) b1(e, v >> (8 * i)); }
static void b8(struct em *e, uint64_t v) { for (int i = 0; i < 8; i++) b1(e, (unsigned)(v >> (8 * i))); }
static uint32_t pos(const struct em *e) { return (uint32_t)(e->p - e->start); }
static void patch32(struct em *e, uint32_t at, uint32_t target) {
    if (e->bad || at + 4 > (uint32_t)(e->end - e->start)) return;
    uint32_t rel = target - (at + 4);
    memcpy(e->start + at, &rel, 4);
}

// An operand in memory: a guest register's slot ([rbx+disp8]) or a guest byte ([base+rax]).
struct loc { int mem; int disp; int base; };

static struct loc greg(int i) { return (struct loc){ 0, OFF_R(i), 0 }; }
// An 8-bit register: AL CL DL BL, then AH CH DH BH -- the second byte of the first four.
static struct loc greg8(int r) { return (struct loc){ 0, r < 4 ? OFF_R(r) : OFF_R(r - 4) + 1, 0 }; }
static struct loc gwreg(int r, int w) { return w ? greg(r) : greg8(r); }
static struct loc gflags(void) { return (struct loc){ 0, OFF_FLAGS, 0 }; }   // but for the six in gfl()
static struct loc gfl(void) { return (struct loc){ 0, OFF_JIT_FL, 0 }; }     // CF PF AF ZF SF OF (cpu16.h's jit_fl)

// A REX prefix when one is needed: a 64-bit operand, a reg field of r8-r15, or an r8-r15 base.
// The byte registers used here are AL, CL and DL, which a REX does not re-map.
static void rex(struct em *e, int w64, int reg, const struct loc *l) {
    unsigned r = 0x40 | (w64 ? 8 : 0) | (reg & 8 ? 4 : 0) | (l->mem && (l->base & 8) ? 1 : 0);
    if (r != 0x40) b1(e, r);
}

static void modrm(struct em *e, int reg, const struct loc *l) {
    if (!l->mem && l->disp > 127) {
        b1(e, 0x80 | (reg & 7) << 3 | RBX);              // [rbx + disp32]: c->jseg, past the registers
        b4(e, (uint32_t)l->disp);
    } else if (!l->mem) {
        b1(e, 0x40 | (reg & 7) << 3 | RBX);              // [rbx + disp8]
        b1(e, (uint8_t)l->disp);
    } else if ((l->base & 7) == 5 || l->disp) {
        b1(e, 0x44 | (reg & 7) << 3);                     // [base + rax + disp8]: r13's mod 00 would mean disp32
        b1(e, l->base & 7);
        b1(e, (uint8_t)l->disp);
    } else {
        b1(e, 0x04 | (reg & 7) << 3);                     // [base + rax]
        b1(e, l->base & 7);
    }
}

// One instruction with an r/m operand: `w` its size (0 byte, 1 word, 2 dword), `n` opcode bytes.
static void op_rm(struct em *e, int w, int w64, const uint8_t *opc, int n, int reg, const struct loc *l) {
    if (w == 1) b1(e, 0x66);
    rex(e, w64, reg, l);
    for (int i = 0; i < n; i++) b1(e, opc[i]);
    modrm(e, reg, l);
}
static void op1(struct em *e, int w, uint8_t opc, int reg, const struct loc *l) { op_rm(e, w, 0, &opc, 1, reg, l); }
static void op2(struct em *e, int w, uint8_t a, uint8_t b, int reg, const struct loc *l) {
    uint8_t o[2] = { a, b };
    op_rm(e, w, 0, o, 2, reg, l);
}
// An immediate of the operand's size.
static void immw(struct em *e, int w, uint32_t v) {
    if (w == 0) b1(e, v);
    else if (w == 1) { b1(e, v); b1(e, v >> 8); }
    else b4(e, v);
}

// A REWRITTEN OPERAND loaded as the block runs, from the guest's bytes at host address p: n bytes
// into reg32 (RAX, RCX, RDX or R9 -- not one whose low bits name RSP or RBP, which mean a SIB or
// RIP here), zero-extended or, `sx`, sign-extended. No flags change.
static void field_load(struct em *e, int reg, const uint8_t *p, int n, int sx) {
    unsigned hi = reg & 8 ? 1 : 0;
    b1(e, 0x48 | hi); b1(e, 0xB8 | (reg & 7)); b8(e, (uint64_t)(uintptr_t)p);   // mov reg64, p
    if (hi) b1(e, 0x45);                                    // REX.RB: r9d, [r9]
    if (n == 4) b1(e, 0x8B);                                // mov reg32, [reg64]
    else { b1(e, 0x0F); b1(e, (sx ? 0xBE : 0xB6) | (n == 2 ? 1 : 0)); }   // movzx/movsx reg32, byte/word [reg64]
    b1(e, (uint8_t)((reg & 7) << 3 | (reg & 7)));
}

// --- the decoded guest instruction --------------------------------------------------------

struct jop {
    uint32_t len;
    int op;                          // the opcode; 0x100 + the second byte after 0F
    int o16;                         // a word where the instruction says a dword: 66 in 32-bit code, none in 16
    int a16;                         // a 16-bit address (wrapping at 64 KiB): 16-bit code without 67
    int seg;                         // the memory operand's segment: S_DS or S_SS
    int has_modrm, mod, reg, rm;
    int base, index, scale;          // -1 for none
    int32_t disp;
    uint32_t imm;                    // the immediate, or a branch's displacement, sign-extended
    int imm2;                        // C2's second operand is the immediate; others none
    uint16_t sel;                    // a far JMP's or CALL's segment (EA, 9A)
    uint8_t nest;                    // ENTER's nesting level
    uint8_t disp_at, disp_n;         // where the displacement's bytes are in the instruction, and how many
    uint8_t imm_at, imm_n;           // ...and the immediate's (the last one read: ENTER's second, C2's)
    const uint8_t *disp_p, *imm_p;   // set by jit16_translate(): a REWRITTEN one, loaded from here as it runs
};

struct rd { const uint8_t *p; uint32_t n, at; int bad; };
static uint32_t rd8(struct rd *r) { if (r->at >= r->n) { r->bad = 1; return 0; } return r->p[r->at++]; }
static uint32_t rd16(struct rd *r) { uint32_t a = rd8(r); return a | rd8(r) << 8; }
static uint32_t rd32(struct rd *r) { uint32_t a = rd16(r); return a | rd16(r) << 16; }
static uint32_t rdn(struct rd *r, int n) { return n == 1 ? rd8(r) : n == 2 ? rd16(r) : rd32(r); }
// A displacement or immediate of n bytes, its place in the instruction kept (jop's disp_at, imm_at).
static uint32_t disp_rd(struct rd *r, struct jop *o, int n) { o->disp_at = (uint8_t)r->at; o->disp_n = (uint8_t)n; return rdn(r, n); }
static uint32_t imm_rd(struct rd *r, struct jop *o, int n) { o->imm_at = (uint8_t)r->at; o->imm_n = (uint8_t)n; return rdn(r, n); }

// A 32-bit ModRM (and SIB and displacement). The default segment is SS through EBP or ESP.
static void modrm32(struct rd *r, struct jop *o, int seg_override) {
    uint32_t m = rd8(r);
    o->has_modrm = 1;
    o->mod = m >> 6;
    o->reg = (m >> 3) & 7;
    o->rm = m & 7;
    o->base = o->index = -1;
    o->scale = 0;
    o->disp = 0;
    if (o->mod == 3) return;
    if (o->rm == 4) {
        uint32_t s = rd8(r);
        o->scale = s >> 6;
        o->index = (s >> 3) & 7;
        if (o->index == 4) o->index = -1;
        o->base = s & 7;
        if (o->base == 5 && o->mod == 0) { o->base = -1; o->disp = (int32_t)disp_rd(r, o, 4); }
    } else if (o->rm == 5 && o->mod == 0) {
        o->disp = (int32_t)disp_rd(r, o, 4);
    } else {
        o->base = o->rm;
    }
    if (o->mod == 1) o->disp = (int8_t)disp_rd(r, o, 1);
    else if (o->mod == 2) o->disp = (int32_t)disp_rd(r, o, 4);
    o->seg = seg_override >= 0 ? seg_override : (o->base == R_BP || o->base == R_SP) ? S_SS : S_DS;
}

// A 16-bit ModRM and its displacement: BX, BP, SI, DI in the 8086's pairs, the sum wrapping at
// 64 KiB (ea()). The default segment is SS through BP.
static void modrm16(struct rd *r, struct jop *o, int seg_override) {
    static const int8_t B[8] = { R_BX, R_BX, R_BP, R_BP, R_SI, R_DI, R_BP, R_BX };
    static const int8_t I[8] = { R_SI, R_DI, R_SI, R_DI, -1, -1, -1, -1 };
    uint32_t m = rd8(r);
    o->has_modrm = 1;
    o->mod = m >> 6;
    o->reg = (m >> 3) & 7;
    o->rm = m & 7;
    o->base = o->index = -1;
    o->scale = 0;
    o->disp = 0;
    if (o->mod == 3) return;
    if (o->mod == 0 && o->rm == 6) {
        o->disp = (int32_t)disp_rd(r, o, 2);
    } else {
        o->base = B[o->rm];
        o->index = I[o->rm];
        if (o->mod == 1) o->disp = (int8_t)disp_rd(r, o, 1);
        else if (o->mod == 2) o->disp = (int32_t)disp_rd(r, o, 2);
    }
    o->seg = seg_override >= 0 ? seg_override : o->base == R_BP ? S_SS : S_DS;
}

static void modrm_any(struct rd *r, struct jop *o, int seg_override) {
    if (o->a16) modrm16(r, o, seg_override);
    else modrm32(r, o, seg_override);
}

// Decodes one instruction the translator handles; 0 for anything else (or too few bytes). `b16`:
// in a 16-bit code segment, where 66 and 67 ask for the 32-bit sizes.
static int decode(const uint8_t *p, uint32_t n, struct jop *o, int b16) {
    struct rd r = { p, n, 0, 0 };
    int seg = -1, p66 = 0, p67 = 0;
    memset(o, 0, sizeof *o);
    o->base = o->index = -1;
    o->seg = S_DS;
    uint32_t op;
    for (int k = 0;; k++) {
        op = rd8(&r);
        if (r.bad || k > 4) return 0;
        if (op == 0x66) p66 = 1;
        else if (op == 0x67 && b16) p67 = 1;
        else if (op == 0x3E) seg = S_DS;
        else if (op == 0x36) seg = S_SS;
        else if (op == 0x2E) seg = S_CS;             // 32-bit: LEA only (supported()): GCC's padding is `cs lea`
        else if (op == 0x26) seg = S_ES;
        else if (op == 0x64 && b16) seg = S_FS;
        else if (op == 0x65 && b16) seg = S_GS;
        else if (op == 0xF0) continue;               // LOCK: one CPU, nothing to lock against
        else break;                                  // 32-bit: FS/GS and 67; REP: the interpreter's
    }
    o->o16 = b16 ? !p66 : p66;
    o->a16 = b16 && !p67;
    o->seg = seg >= 0 ? seg : S_DS;
    if (op == 0x0F) {
        op = 0x100 | rd8(&r);
        if (op >= 0x180 && op <= 0x18F) o->imm = o->o16 ? (uint32_t)(int32_t)(int16_t)rd16(&r) : rd32(&r);
        else if (op == 0x1A0 || op == 0x1A8 || op == 0x1A1 || op == 0x1A9) { /* PUSH, POP FS and GS */ }
        else if ((op >= 0x190 && op <= 0x19F) || op == 0x1AF || op == 0x1B6 || op == 0x1B7 ||
                 op == 0x1BE || op == 0x1BF || op == 0x1A3 || op == 0x1AB || op == 0x1B3 || op == 0x1BB ||
                 op == 0x1A5 || op == 0x1AD || op == 0x1B2 || op == 0x1B4 || op == 0x1B5)
            modrm_any(&r, o, seg);
        else if (op == 0x1A4 || op == 0x1AC || op == 0x1BA) { modrm_any(&r, o, seg); o->imm = imm_rd(&r, o, 1); }
        else return 0;
    } else if (op < 0x40 && (op & 7) < 6) {
        if ((op & 7) < 4) modrm_any(&r, o, seg);
        else if ((op & 7) == 4) o->imm = imm_rd(&r, o, 1);
        else o->imm = imm_rd(&r, o, o->o16 ? 2 : 4);
    } else {
        // dispatch-ok: one case per x86 opcode the translator takes, a set the 386 fixed in 1985.
        switch (op) {
        case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
        case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
        case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
        case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
        case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
        case 0x98: case 0x99: case 0x9C: case 0x9E: case 0xC3: case 0xC9: case 0xF5: case 0xF8: case 0xF9: case 0xFC: case 0xFD:
        case 0x60: case 0x61:
            break;
        case 0x68: o->imm = imm_rd(&r, o, o->o16 ? 2 : 4); break;
        case 0x6A: o->imm = (uint32_t)(int32_t)(int8_t)imm_rd(&r, o, 1); break;
        case 0x69: modrm_any(&r, o, seg); o->imm = o->o16 ? (uint32_t)(int32_t)(int16_t)imm_rd(&r, o, 2) : imm_rd(&r, o, 4); break;
        case 0x6B: modrm_any(&r, o, seg); o->imm = (uint32_t)(int32_t)(int8_t)imm_rd(&r, o, 1); break;
        case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
        case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F:
        case 0xE2: case 0xE3: case 0xEB:
            o->imm = (uint32_t)(int32_t)(int8_t)rd8(&r);
            break;
        case 0x80: case 0x83: case 0xC0: case 0xC1: case 0xC6:
            modrm_any(&r, o, seg);
            o->imm = op == 0x83 ? (uint32_t)(int32_t)(int8_t)imm_rd(&r, o, 1) : imm_rd(&r, o, 1);
            break;
        case 0x81: case 0xC7:
            modrm_any(&r, o, seg);
            o->imm = imm_rd(&r, o, o->o16 ? 2 : 4);
            break;
        case 0x84: case 0x85: case 0x86: case 0x87: case 0x88: case 0x89: case 0x8A: case 0x8B: case 0x8C:
        case 0x8D: case 0x8E: case 0x8F: case 0xC4: case 0xC5: case 0xD0: case 0xD1: case 0xD2: case 0xD3: case 0xFE:
        case 0xFF:
            modrm_any(&r, o, seg);
            break;
        case 0xC8: o->imm = rd16(&r); o->nest = (uint8_t)(rd8(&r) & 31); break;   // ENTER: its size, its level
        case 0x07: case 0x17: case 0x1F: case 0x9D: case 0xCB: case 0xCC: case 0xCF: case 0xFA: case 0xFB:
            break;                                          // POP sreg, POPF, RETF, INT3, IRET, CLI, STI
        case 0xCA: o->imm = rd16(&r); break;                // RETF n
        case 0xCD: o->imm = rd8(&r); break;                 // INT n
        case 0x9A: case 0xEA:                               // CALL, JMP ptr16:16 (ptr16:32)
            o->imm = rdn(&r, o->o16 ? 2 : 4);
            o->sel = (uint16_t)rd16(&r);
            break;
        case 0xF6: case 0xF7:
            modrm_any(&r, o, seg);
            if (o->reg == 0) o->imm = imm_rd(&r, o, op == 0xF6 ? 1 : o->o16 ? 2 : 4);
            break;
        case 0xA0: case 0xA1: case 0xA2: case 0xA3:         // MOV to and from moffs16/32
            o->disp = (int32_t)disp_rd(&r, o, o->a16 ? 2 : 4);
            o->seg = seg >= 0 ? seg : S_DS;
            break;
        case 0x06: case 0x0E: case 0x16: case 0x1E:          // PUSH ES, CS, SS, DS
            break;
        case 0xA8: o->imm = imm_rd(&r, o, 1); break;
        case 0xA9: o->imm = imm_rd(&r, o, o->o16 ? 2 : 4); break;
        case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7:
            o->imm = imm_rd(&r, o, 1);
            break;
        case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF:
            o->imm = imm_rd(&r, o, o->o16 ? 2 : 4);
            break;
        case 0xC2: o->imm = rd16(&r); o->imm2 = 1; break;
        case 0xD8: case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF:
            modrm_any(&r, o, seg);
            break;
        case 0x9B: break;                                   // FWAIT
        case 0xE8: case 0xE9: o->imm = o->o16 ? (uint32_t)(int32_t)(int16_t)rd16(&r) : rd32(&r); break;
        default: return 0;
        }
    }
    if (r.bad) return 0;
    o->op = (int)op;
    o->len = r.at;
    return 1;
}

// --- instructions the block hands the interpreter ------------------------------------------

// Immediates by opcode: 0 none, 1 ib, 2 iw, 3 iz (the operand size's), 4 iw+ib (ENTER), 5 moffs
// (the address size's), 6 ptr16:z. `M` marks a ModRM. 0xFF: not an instruction this decodes.
#define M 0x80
static const uint8_t ONE[256] = {
    M,M,M,M,1,3,0,0, M,M,M,M,1,3,0,0xFF, M,M,M,M,1,3,0,0, M,M,M,M,1,3,0,0,
    M,M,M,M,1,3,0xFF,0, M,M,M,M,1,3,0xFF,0, M,M,M,M,1,3,0xFF,0, M,M,M,M,1,3,0xFF,0,
    0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,
    0,0,M,M,0xFF,0xFF,0xFF,0xFF, 3,M|3,1,M|1,0,0,0,0, 1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1,
    M|1,M|3,M|1,M|1,M,M,M,M, M,M,M,M,M,M,M,M, 0,0,0,0,0,0,0,0, 0,0,6,0,0,0,0,0,
    5,5,5,5,0,0,0,0, 1,3,0,0,0,0,0,0, 1,1,1,1,1,1,1,1, 3,3,3,3,3,3,3,3,
    M|1,M|1,2,0,M,M,M|1,M|3, 4,0,2,0,0,1,0,0, M,M,M,M,1,1,0,0, M,M,M,M,M,M,M,M,
    1,1,1,1,1,1,1,1, 3,3,6,1,0,0,0,0, 0xFF,0,0xFF,0xFF,0,0,M,M, 0,0,0,0,0,0,M,M,
};

// An instruction's length -- prefixes, opcode, ModRM, SIB, displacement, immediates -- in a
// 32-bit code segment, or a 16-bit one (`b16`); 0 when it is not one this knows. *op: the opcode
// (0F xx: 256 + xx), *reg: its ModRM reg field (the group), -1 without one.
static uint32_t insn_len(const uint8_t *p, uint32_t n, int *op, int *reg, int b16) {
    struct rd r = { p, n, 0, 0 };
    int o16 = b16, a16 = b16;
    uint32_t b;
    for (int k = 0;; k++) {
        b = rd8(&r);
        if (r.bad || k > 6) return 0;
        if (b == 0x66) o16 = !b16;
        else if (b == 0x67) a16 = !b16;
        else if (b == 0x26 || b == 0x2E || b == 0x36 || b == 0x3E || b == 0x64 || b == 0x65 ||
                 b == 0xF0 || b == 0xF2 || b == 0xF3) continue;
        else break;
    }
    unsigned t;
    if (b == 0x0F) {
        uint32_t b2 = rd8(&r);
        *op = (int)(256 + b2);
        if (b2 >= 0x80 && b2 <= 0x8F) t = 3;
        else if (b2 == 0x02 || b2 == 0x03) t = M;                   // LAR, LSL: called out
        else if ((b2 >= 0x90 && b2 <= 0x9F) || b2 == 0xA3 || b2 == 0xA5 || b2 == 0xAB || b2 == 0xAD || b2 == 0xAF ||
                 (b2 >= 0xB0 && b2 <= 0xB7) || (b2 >= 0xBB && b2 <= 0xBF) || b2 == 0xC0 || b2 == 0xC1)
            t = M;
        else if (b2 == 0xA4 || b2 == 0xAC || b2 == 0xBA) t = M | 1;
        else if (b2 == 0xA0 || b2 == 0xA1 || b2 == 0xA8 || b2 == 0xA9 || (b2 >= 0xC8 && b2 <= 0xCF)) t = 0;
        else return 0;
    } else {
        *op = (int)b;
        t = ONE[b];
        if (t == 0xFF) return 0;
    }
    *reg = -1;
    if (t & M) {
        uint32_t m = rd8(&r);
        int mod = (int)(m >> 6), rm = (int)(m & 7);
        *reg = (int)((m >> 3) & 7);
        if (mod != 3) {
            if (a16) {
                if (mod == 1) r.at += 1;
                else if (mod == 2 || (mod == 0 && rm == 6)) r.at += 2;
            } else {
                if (rm == 4) { uint32_t s = rd8(&r); if (mod == 0 && (s & 7) == 5) r.at += 4; }
                if (mod == 1) r.at += 1;
                else if (mod == 2 || (mod == 0 && rm == 5)) r.at += 4;
            }
        }
        // F6/F7's TEST takes the immediate the others lack.
        if ((b == 0xF6 || b == 0xF7) && *reg <= 1) t |= b == 0xF6 ? 1 : 3;
    }
    switch (t & 0x7F) {
    case 1: r.at += 1; break;
    case 2: r.at += 2; break;
    case 3: r.at += o16 ? 2 : 4; break;
    case 4: r.at += 3; break;
    case 5: r.at += a16 ? 2 : 4; break;
    case 6: r.at += (o16 ? 2 : 4) + 2; break;
    }
    return !r.bad && r.at <= n ? r.at : 0;
}
#undef M

// May the interpreter do it from inside a block? Not a transfer of control (the block's end), and
// nothing that can run the program's code again before it returns -- a far call into Windows, an
// interrupt -- since that nested run may translate, and flush the arena under the block that
// called out. Port I/O may: a device's handler runs no program code, and one that raises an
// interrupt (c->cut) or flushes the JIT (a VGA mode switch closing the device window) makes the
// block leave (jit16_callout()). The x87 may: jit16_callout() leaves the block BEFORE an x87
// instruction while an exception is pending, so the interpreter, not the call-out, raises INT 75h.
static int callable(int op, int reg) {
    if (op >= 0x70 && op <= 0x7F) return 0;
    if (op >= 0x180 && op <= 0x18F) return 0;
    if (op >= 0xE0 && op <= 0xE3) return 0;                 // LOOP, JCXZ
    if (op >= 0xE8 && op <= 0xEB) return 0;                 // CALL, JMP
    switch (op) {
    case 0x62: case 0x9A: case 0xC2: case 0xC3: case 0xCA: case 0xCB: case 0xCC: case 0xCD:
    case 0xCE: case 0xCF: case 0xF4: case 0x100: case 0x101:
        return 0;
    case 0xFF: return reg != 2 && reg != 3 && reg != 4 && reg != 5;
    }
    return 1;
}

// --- translating -------------------------------------------------------------------------

// A data segment as the block's accesses are compiled for it. ARENA: [base + ((off + k) mod 2^32)]
// with the arena's bounds checked (and its code lines for a store); otherwise [base + off].
struct seg { int ok, arena, down; uint32_t limit, top, k; uint64_t base; int reg; };

struct fix { uint32_t at, insn; };

#define JIT_LSTUBS 8                 // a block's ends' stubs: each indirect exit takes one (exit_r9())

// A path emitted after the block's code (cold_emit()), which goes back into it: what an access that
// reaches a device's window, or a store near translated code, takes. An instruction's window jumps are
// one path, its call-out (window_callout()); a store's is the exact look at its code lines (line_test()).
// The x87's pointers a run of x87 code owes c->x87 (x87()): the last instruction's EIP and its CS and
// opcode, and the last memory operand's offset, held in r10 or r11, and segment.
struct owe {
    uint8_t ip, dp, reg;             // owed: FIP and FCS:FOP; FDP and FDS; FDP's register
    uint8_t seg;                     // ...FDS's segment register, its selector read as FDS is stored
    uint32_t fip, csop;
};

struct cold {
    uint32_t at[4], back;            // the jumps here, and where the path rejoins the block
    uint32_t insn, ip, next;
    uint8_t n, size, fpu;            // the jumps; a store's bytes, 0 for a call-out; the x87 live before it
    struct owe owe;                  // owed after the instruction
    struct jop o;
};

struct jx {
    struct cpu16 *c;
    int b16;                         // 16-bit code: c->jseg's segments, SP, IP wrapping at 64 KiB
    int real;                        // real-mode code (b16 too): CS a paragraph
    int rseg;                        // ...in an arena past 1 MiB + 64 KiB, so every paragraph reaches 64 KiB
    int rmixed;                      // ...and a register keeps a limit some paragraph's arena would cut (real_sreg())
                                     // (real_sreg()): without it, real mode's own forms are called out
    int ssbig;                       // 16-bit protected-mode code on a stack whose B bit is set: ESP, not SP
    int vm;                          // V86 mode (real set too): its IOPL-sensitive forms are the interpreter's
    int outer;                       // an outer ring of the program's own protected mode: CLI and STI are too
    int pg;                          // paging: every access's linear address through the soft TLB (pg_probe())
    int user;                        // ...as a user access (CPL 3, V86 mode's too)
    struct em e;
    uint32_t epi;                    // the shared epilogue's offset
    uint16_t pend, valid;            // flags held only in the host's / flags the host's hold
    struct seg ds, ss, cs;           // cs: 32-bit code's reads through CS, a compiler's jump tables
    int lines;
    uint32_t cs_limit;
    uint32_t insn, ip, next;         // the instruction being made: its index, EIP, the next EIP
    uint32_t start_ip, body;         // the block's EIP, and where its code after the prologue begins
    uint32_t reseg;                  // ...and where the prologue loads the segments' bases (jit16_lookup())
    uint32_t fit_at, full_at;        // the length the entry check adds, and its JA to the stub that runs none
    struct jblock *b;                // the block being made: its exits' stubs name it in c->jit_from
    // The ends' stubs, and past them a scratch one stub() hands out when they run out: the instruction is
    // undone (e->bad), and a jump site written into a live stub would outlive it.
    struct lstub { uint32_t at[2]; int n; uint32_t ip; int set_ip, idx; } ls[JIT_LSTUBS + 1];
    int nls;
    struct jexit ex[JIT_EXITS];      // its direct exits that may be chained
    int nexit;
    int nfields;
    // A WAIT LOOP in the making (jit16_internal.h's struct jspin): still possible, the register bytes
    // (a bit per byte, four per register) read before the block wrote them and those it writes, the
    // flags written yet, and its memory operands.
    int spin_ok, spin_flags;
    uint32_t spin_rd, spin_wr, spin_addr;            // ...and the bytes its addresses are made from
    struct jspin spin;
    struct fix fix[JIT_MAX_INSNS * 8];
    int nfix;
    struct jfield fields[JIT_MAX_INSNS * 4];   // its rewritten bytes: operands it loads, bytes it guards (jfield)
    struct fix out[JIT_MAX_INSNS];   // call-outs whose status says leave
    int nout;
    struct fix win[16];              // this instruction's jumps for an access that touches a device's window
    int nwin;
    struct cold cold[JIT_MAX_INSNS * 2];
    int ncold;
    int traps;                       // c->x87_traps: an exception may be pending
    struct owe owe;                  // owed now...
    struct owe owed[JIT_MAX_INSNS];  // ...and before each instruction, for its exit
    int fpu_live;                    // the x87's state is on the host's FPU here: entered, no call-out since
    uint32_t ips[JIT_MAX_INSNS];     // each instruction's EIP, for its exit
};

static void fixup(struct jx *x) {     // a rel32 just emitted that must reach this instruction's exit
    if (x->nfix < (int)(sizeof x->fix / sizeof x->fix[0])) {
        x->fix[x->nfix].at = pos(&x->e) - 4;
        x->fix[x->nfix].insn = x->insn;
        x->nfix++;
    } else {
        x->e.bad = 1;
    }
}
static void jcc32(struct jx *x, uint8_t cc) { b1(&x->e, 0x0F); b1(&x->e, 0x80 | cc); b4(&x->e, 0); fixup(x); }

// A jump for an access that touches a device's window: to this instruction's call-out once it is
// emitted (window_callout()), or its exit when there are too many.
static void jcc_win(struct jx *x, uint8_t cc) {
    if (x->nwin == (int)(sizeof x->win / sizeof x->win[0])) { jcc32(x, cc); return; }
    b1(&x->e, 0x0F); b1(&x->e, 0x80 | cc); b4(&x->e, 0);
    x->win[x->nwin++] = (struct fix){ pos(&x->e) - 4, (uint32_t)x->insn };
}

// Whether the host's 64-bit mode has LAHF and SAHF: the first x86-64s did not.
static int host_sahf(void) {
    static int8_t has = -1;
    if (has < 0) {
        uint32_t a = 0x80000000u, b, c = 0, d;
        __asm__("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
        if (a >= 0x80000001u) {
            a = 0x80000001u, c = 0;
            __asm__("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
            has = c & 1;
        } else {
            has = 0;
        }
    }
    return has;
}

// THE PROGRAM'S SIX ARITHMETIC FLAGS LIVE IN c->jit_fl WHILE TRANSLATED CODE RUNS, as LAHF and SETO
// leave them in AX: a store of three instructions that changes no flag, where PUSHFQ and a merge into
// c->flags took five and a round through the stack. jit16.c moves them to c->flags and back around
// everything in C that may look (flags_out(), flags_in()).

// The host's flags in ax, that shape.
static void flags_ax(struct em *e) {
    if (host_sahf()) {
        b1(e, 0x9F);                                        // lahf
        b1(e, 0x0F); b1(e, 0x90); b1(e, 0xC0);              // seto al
        return;
    }
    b1(e, 0x9C); b1(e, 0x58);                               // pushfq; pop rax
    b1(e, 0x86); b1(e, 0xE0);                               // xchg al, ah
    b1(e, 0xC0); b1(e, 0xE8); b1(e, 3);                     // shr al, 3: OF, FLAGS' bit 11
    b1(e, 0x24); b1(e, 1);                                  // and al, 1
}

// c->jit_fl from a FLAGS word in `r` (a dword register, kept). Clobbers rax and the host's flags.
static void flags_split(struct em *e, int r) {
    if (r & 8) b1(e, 0x44);
    b1(e, 0x89); b1(e, 0xC0 | (r & 7) << 3);                // mov eax, r
    b1(e, 0x86); b1(e, 0xE0);                               // xchg al, ah
    b1(e, 0xC0); b1(e, 0xE8); b1(e, 3);                     // shr al, 3
    b1(e, 0x24); b1(e, 1);                                  // and al, 1
    struct loc f = gfl();
    op1(e, 1, 0x89, RAX, &f);                               // mov [jit_fl], ax
}

// The whole FLAGS word in `r` (R8 to R11): c->flags with the six. Clobbers rax and the host's flags.
static void flags_word(struct em *e, int r) {
    struct loc f = gflags(), l = gfl(), h = l;
    unsigned m = r & 7;
    h.disp++;
    op2(e, 2, 0x0F, 0xB7, r, &f);                           // movzx r, word [flags]
    b1(e, 0x41); b1(e, 0x81); b1(e, 0xE0 | m); b4(e, 0xFFFFu & ~(uint32_t)ALL6);   // and r, ~ALL6
    op2(e, 2, 0x0F, 0xB6, RAX, &h);                         // movzx eax, byte [jit_fl + 1]
    b1(e, 0x25); b4(e, ALL6 & 0xFF);                        // and eax, the low byte's five
    b1(e, 0x41); b1(e, 0x09); b1(e, 0xC0 | m);              // or r, eax
    op2(e, 2, 0x0F, 0xB6, RAX, &l);                         // movzx eax, byte [jit_fl]: OF
    b1(e, 0xC1); b1(e, 0xE0); b1(e, 11);                    // shl eax, 11
    b1(e, 0x41); b1(e, 0x09); b1(e, 0xC0 | m);              // or r, eax
}

// The flags in `m` stored from the host's, which hold them. All six: no flag changes on a host with LAHF.
static void flags_store(struct em *e, uint16_t m) {
    struct loc f = gfl();
    flags_ax(e);
    if (m != ALL6) {
        uint32_t k = (uint32_t)(m & 0xFF) << 8 | (m & F_OF ? 1 : 0);
        b1(e, 0x25); b4(e, k);                              // and eax, k
        op1(e, 1, 0x81, 4, &f); immw(e, 1, (uint16_t)~k);   // and word [jit_fl], ~k
        op1(e, 1, 0x09, RAX, &f);                           // or word [jit_fl], ax
        return;
    }
    op1(e, 1, 0x89, RAX, &f);                               // mov [jit_fl], ax
}

// The pending flags written back; the host's are no longer anybody's.
static void spill(struct jx *x) {
    if (x->pend) flags_store(&x->e, (x->pend | x->valid) == ALL6 ? ALL6 : x->pend);
    x->pend = 0;
    x->valid = 0;
}

// The host's flags from the program's, for a reader they do not hold.
static void load_flags(struct jx *x) {
    struct em *e = &x->e;
    spill(x);
    struct loc f = gfl();
    op2(e, 2, 0x0F, 0xB7, RAX, &f);                         // movzx eax, word [jit_fl]
    if (host_sahf()) {
        b1(e, 0x04); b1(e, 0x7F);                           // add al, 7Fh: OF when al was 1
        b1(e, 0x9E);                                        // sahf: the rest
    } else {
        b1(e, 0xC0); b1(e, 0xE0); b1(e, 3);                 // shl al, 3
        b1(e, 0x86); b1(e, 0xE0);                           // xchg al, ah
        b1(e, 0x25); b4(e, ALL6);                           // and eax, ALL6 (TF, DF, IF clear)
        b1(e, 0x50); b1(e, 0x9D);                           // push rax; popfq
    }
    x->valid = ALL6;
}

// The host's CF from the program's.
static void load_cf(struct em *e) {
    struct loc f = gfl();
    op2(e, 1, 0x0F, 0xBA, 4, &f); b1(e, 8);                 // bt word [jit_fl], 8
}

// ...unless they hold it: for ADC, SBB, RCL, RCR and CMC, and for INC and DEC, which leave it alone and
// so leave the host with all six.
static void need_cf(struct jx *x) {
    if (x->valid & F_CF) return;
    spill(x);
    load_cf(&x->e);
    x->valid = F_CF;
}

static void produce(struct jx *x, uint16_t w) {
    x->pend |= w;
    x->valid |= w;
}

static void exit_imm(struct jx *x, uint32_t ip, uint32_t n) {
    struct loc l = { 0, OFF_IP, 0 };
    op1(&x->e, 2, 0xC7, 0, &l); b4(&x->e, ip);               // mov dword [ip], ip
    b1(&x->e, 0xB8); b4(&x->e, n);                           // mov eax, n
    b1(&x->e, 0xE9); b4(&x->e, x->epi - (pos(&x->e) + 4));   // jmp epilogue
}

// c->jit_early: the block leaves before an instruction it cannot do, or after a call-out that ends it.
static void mark_early(struct em *e) {
    struct loc l = { 0, OFF_JIT_EARLY, 0 };
    op1(e, 0, 0xC6, 0, &l); b1(e, 1);                        // mov byte [jit_early], 1
}

// A stub the block's end leaves through, emitted after the body (jit16_translate()): c->ip set to
// `ip` when set_ip, c->jit_from to this block with exit `idx` (0xFF: none to chain), and back to
// the dispatcher with r15 holding the count.
static struct lstub *stub(struct jx *x, uint32_t ip, int set_ip, int idx) {
    if (x->nls == JIT_LSTUBS) {
        x->e.bad = 1;
        x->ls[JIT_LSTUBS] = (struct lstub){ { 0, 0 }, 0, 0, 0, 0 };
        return &x->ls[JIT_LSTUBS];
    }
    struct lstub *s = &x->ls[x->nls++];
    *s = (struct lstub){ { 0, 0 }, 0, ip, set_ip, idx };
    return s;
}
static void to_stub(struct jx *x, struct lstub *s) {  // the rel32 just emitted goes to stub `s`
    if (s->n < 2) s->at[s->n++] = pos(&x->e) - 4;
    else x->e.bad = 1;
}

// r15 += n: the instructions done. Whether the next block fits in the run is its own first check
// (jit16_translate()).
static void count(struct jx *x, uint32_t n) {
    b1(&x->e, 0x49); b1(&x->e, 0x83); b1(&x->e, 0xC7); b1(&x->e, n);   // add r15, n (JIT_MAX_INSNS fits)
}

// c->steps + r15 against c->jit_stop: a JAE after it leaves once the budget is spent.
static void budget(struct jx *x) {
    struct em *e = &x->e;
    struct loc st = { 0, OFF_STEPS, 0 }, stop = { 0, OFF_JIT_STOP, 0 };
    op_rm(e, 2, 1, (const uint8_t *)"\x8B", 1, RAX, &st);   // mov rax, [steps]
    b1(e, 0x4C); b1(e, 0x01); b1(e, 0xF8);                  // add rax, r15
    op_rm(e, 2, 1, (const uint8_t *)"\x3B", 1, RAX, &stop); // cmp rax, [jit_stop]
    b1(e, 0x0F); b1(e, 0x83); b4(e, 0);                     // jae: to the stub the caller names
}

// A direct end to `target`, `n` instructions done, the flags written back. It runs on IN TRANSLATED
// CODE for as long as c->steps with what this run has done stays under c->jit_stop -- the tick and
// the slice's end come as they would (jit16.c) -- by a JMP: to the block's own start (a wait loop
// polling a variable, an inner loop), or, once jit16.c has CHAINED it, into the block for `target`.
// Until then the JMP goes to the stub, which leaves to the dispatcher.
static void branch(struct jx *x, uint32_t target, uint32_t n) {
    struct em *e = &x->e;
    int self = target == x->start_ip;
    int idx = !self && x->nexit < JIT_EXITS ? x->nexit++ : 0xFF;
    struct lstub *s = stub(x, target, 1, idx);
    count(x, n);
    // A wait loop asks at its head whether the pass changed anything; one that did not leaves. Its
    // operands' addresses are taken from the registers at the head: none the block writes. Not past the
    // run's end, where its idle time would be the next run's.
    if (self && x->spin_ok && x->spin.nop && !(x->spin_rd & x->spin_wr) && !(x->spin_addr & x->spin_wr) && !x->b->spin &&
        (x->b->spin = malloc(sizeof *x->b->spin))) {
        *x->b->spin = x->spin;
        x->b->spin->n = n;
        budget(x);
        to_stub(x, s);
        b1(e, 0x48); b1(e, 0x89); b1(e, 0xDF);                    // mov rdi, rbx
        b1(e, 0x48); b1(e, 0xBE); b8(e, (uint64_t)(uintptr_t)x->b->spin);   // mov rsi, the loop
        b1(e, 0x4C); b1(e, 0x89); b1(e, 0xFA);                    // mov rdx, r15: done, not counted
        b1(e, 0x48); b1(e, 0xB8); b8(e, (uint64_t)(uintptr_t)jit16_spin);   // mov rax, jit16_spin
        b1(e, 0xFF); b1(e, 0xD0);                                 // call rax
        b1(e, 0x85); b1(e, 0xC0);                                 // test eax, eax
        b1(e, 0x0F); b1(e, 0x85); b4(e, 0);                       // jnz: out, c->ip the loop's start
        to_stub(x, s);
    }
    b1(e, 0xE9); b4(e, 0);                                  // jmp: round again, the next block, or out
    uint32_t at = pos(e) - 4;
    if (self) patch32(e, at, x->body);
    else to_stub(x, s);
    if (idx != 0xFF) x->ex[idx] = (struct jexit){ .at = at, .ip = target };
}

// The offset in eax, for a memory operand's ModRM. No flags change: LEA uses it unspilled. A
// rewritten displacement (o->disp_p) is loaded into ecx as the block runs and added after.
static void ea(struct jx *x, const struct jop *o) {
    struct em *e = &x->e;
    int32_t disp = o->disp_p ? 0 : o->disp;
    if (o->base >= 0) { struct loc l = greg(o->base); op1(e, 2, 0x8B, RAX, &l); }
    if (o->index >= 0) { struct loc l = greg(o->index); op1(e, 2, 0x8B, RDX, &l); }
    if (o->base >= 0 && o->index >= 0) {
        b1(e, 0x8D); b1(e, 0x84); b1(e, (uint8_t)(o->scale << 6 | RDX << 3 | RAX)); b4(e, (uint32_t)disp);
    } else if (o->base >= 0) {
        if (disp) { b1(e, 0x8D); b1(e, 0x80); b4(e, (uint32_t)disp); }   // lea eax, [rax+disp32]
    } else if (o->index >= 0) {
        b1(e, 0x8D); b1(e, 0x04); b1(e, (uint8_t)(o->scale << 6 | RDX << 3 | 5)); b4(e, (uint32_t)disp);
    } else if (!o->disp_p) {
        b1(e, 0xB8); b4(e, (uint32_t)disp);
    }
    if (o->disp_p) {
        // A disp8 is signed; a 16-bit address's disp16 wraps with the sum below, so either extension does.
        field_load(e, RCX, o->disp_p, o->disp_n, o->disp_n == 1);
        if (o->base < 0 && o->index < 0) { b1(e, 0x89); b1(e, 0xC8); }        // mov eax, ecx
        else { b1(e, 0x8D); b1(e, 0x04); b1(e, 0x08); }                       // lea eax, [rax+rcx]
    }
    if (o->a16) { b1(e, 0x0F); b1(e, 0xB7); b1(e, 0xC0); }  // movzx eax, ax: 64 KiB wraps (no flags)
}

static int check_tail(struct jx *x, unsigned size, int write, const struct cpu16_mmio *done);
static const struct cpu16_mmio *top_window(const struct jx *x);

#define OFF_TLB ((int)offsetof(struct cpu16, tlb))
#define OFF_MMIO_JLEN(i, k) ((int)offsetof(struct cpu16, mmio) + (int)sizeof(struct cpu16_mmio) * (i) + \
                             (int)offsetof(struct cpu16_mmio, jlen) + 4 * (k))

// [rbx + rdx*4 + OFF_TLB + d]: a TLB entry's field, rdx its index times 3 (entries are 12 bytes).
static void tlb_field(struct em *e, int reg, int d) {
    b1(e, (uint8_t)(0x84 | (reg & 7) << 3)); b1(e, 0x93); b4(e, (uint32_t)(OFF_TLB + d));
}

// PAGING (x->pg): the linear address in eax made an arena offset through the soft TLB, QEMU's softmmu
// shape -- the entry for its page compared, its permission bits tested, its frame put in. An access
// crossing into the next page leaves for the interpreter (it may be two frames). A MISS CALLS
// cpu16_tlb_fill() and probes again; a fill that says the access faults leaves before the instruction,
// for the interpreter to raise #PF. The call saves what a check may be carried across (r8-r11, rsi,
// rdi: push_slot()'s new SP, a POP's value); rcx and rdx every check clobbers, and the host's flags
// were written back before it (spill()). It touches no x87, so a live one stays live.
static void pg_probe(struct jx *x, unsigned size, int write) {
    struct em *e = &x->e;
    uint8_t need = (uint8_t)(x->user ? (write ? CPU16_TLB_UW | CPU16_TLB_D : CPU16_TLB_UR)
                                     : (write ? CPU16_TLB_SW | CPU16_TLB_D : 0));
    if (size > 1) {
        b1(e, 0x89); b1(e, 0xC1);                           // mov ecx, eax
        b1(e, 0x81); b1(e, 0xE1); b4(e, 0xFFF);             // and ecx, 0xFFF
        b1(e, 0x81); b1(e, 0xF9); b4(e, 0x1000 - size);     // cmp ecx, 0x1000 - size
        jcc32(x, 0x7);                                      // ja: into the next page
    }
    uint32_t retry = pos(e);
    b1(e, 0x89); b1(e, 0xC1);                               // mov ecx, eax
    b1(e, 0xC1); b1(e, 0xE9); b1(e, 12);                    // shr ecx, 12
    b1(e, 0x0F); b1(e, 0xB6); b1(e, 0xD1);                  // movzx edx, cl: the entry (CPU16_TLB is 256)
    b1(e, 0x8D); b1(e, 0x14); b1(e, 0x52);                  // lea edx, [rdx + rdx*2]
    b1(e, 0xFF); b1(e, 0xC1);                               // inc ecx: the page as entries keep it
    b1(e, 0x3B); tlb_field(e, RCX, 0);                      // cmp ecx, [entry.page]
    b1(e, 0x0F); b1(e, 0x85); b4(e, 0);                     // jne: a miss
    uint32_t miss1 = pos(e) - 4, miss2 = 0;
    if (need) {
        b1(e, 0x8A); tlb_field(e, RCX, 8);                  // mov cl, [entry.perm]
        b1(e, 0xF6); b1(e, 0xD1);                           // not cl
        b1(e, 0xF6); b1(e, 0xC1); b1(e, need);              // test cl, need
        b1(e, 0x0F); b1(e, 0x85); b4(e, 0);                 // jnz: not allowed yet (a walk sets D, or faults)
        miss2 = pos(e) - 4;
    }
    b1(e, 0x25); b4(e, 0xFFF);                              // and eax, 0xFFF
    b1(e, 0x0B); tlb_field(e, RAX, 4);                      // or eax, [entry.frame]
    if (x->c->lin_origin) { b1(e, 0x2D); b4(e, x->c->lin_origin); }   // sub eax, lin_origin
    b1(e, 0xE9); b4(e, 0);                                  // jmp: done
    uint32_t done = pos(e) - 4;
    patch32(e, miss1, pos(e));
    if (need) patch32(e, miss2, pos(e));
    static const uint8_t save[] = { 0x50, 0x56, 0x57 };     // push rax, rsi, rdi
    for (unsigned i = 0; i < sizeof save; i++) b1(e, save[i]);
    for (int r = 0; r < 4; r++) { b1(e, 0x41); b1(e, 0x50 + r); }   // push r8-r11
    b1(e, 0x48); b1(e, 0x83); b1(e, 0xEC); b1(e, 8);        // sub rsp, 8: seven pushes, 16-aligned again
    b1(e, 0x48); b1(e, 0x89); b1(e, 0xDF);                  // mov rdi, rbx
    b1(e, 0x89); b1(e, 0xC6);                               // mov esi, eax
    b1(e, 0xBA); b4(e, (uint32_t)(write ? 1 : 0) | (x->user ? 2u : 0));   // mov edx, how
    b1(e, 0x48); b1(e, 0xB8); b8(e, (uint64_t)(uintptr_t)cpu16_tlb_fill);   // mov rax, cpu16_tlb_fill
    b1(e, 0xFF); b1(e, 0xD0);                               // call rax
    b1(e, 0x89); b1(e, 0xC1);                               // mov ecx, eax
    b1(e, 0x48); b1(e, 0x83); b1(e, 0xC4); b1(e, 8);        // add rsp, 8
    for (int r = 3; r >= 0; r--) { b1(e, 0x41); b1(e, 0x58 + r); }  // pop r11-r8
    b1(e, 0x5F); b1(e, 0x5E); b1(e, 0x58);                  // pop rdi, rsi, rax
    b1(e, 0x85); b1(e, 0xC9);                               // test ecx, ecx
    jcc32(x, 0x5);                                          // jnz: it faults -- the interpreter's
    b1(e, 0xE9); b4(e, retry - (pos(e) + 4));               // jmp: probe again
    patch32(e, done, pos(e));
}

// The checks for `size` bytes at offset eax in segment s; eax becomes the index from s's base.
// Every path that fails leaves the block before this instruction. 0: the access can never pass
// (a limit below the size), and the instruction is not translated.
static int check(struct jx *x, const struct seg *s, unsigned size, int write) {
    struct em *e = &x->e;
    uint32_t last = x->c->lin_size - size;                  // the last arena offset it may start at
    if (s->down) {                                          // expand-down: above the limit, to the top
        if (s->top < size - 1 || s->top - (size - 1) <= s->limit) return 0;
        b1(e, 0x3D); b4(e, s->limit);                       // cmp eax, limit
        jcc32(x, 0x6);                                      // jbe: at or below the limit
        if (s->top != 0xFFFFFFFFu || size > 1) {
            b1(e, 0x3D); b4(e, s->top - (size - 1));        // cmp eax, top - (size - 1)
            jcc32(x, 0x7);                                  // ja: past the top
        }
    } else {
        if (s->limit < size - 1) return 0;
        // Nothing to test where the arena's own bound, below, is the tighter: a flat segment's.
        if (!(s->arena && !s->k && !x->pg && s->limit - (size - 1) >= last) && (s->limit != 0xFFFFFFFFu || size > 1)) {
            b1(e, 0x3D); b4(e, s->limit - (size - 1));     // cmp eax, limit - (size - 1)
            jcc32(x, 0x7);                                  // ja: past the limit
        }
    }
    if (!s->arena) return 1;
    if (s->k) { b1(e, 0x05); b4(e, s->k); }                 // add eax, k (mod 2^32, as the linear address)
    if (x->pg) pg_probe(x, size, write);                    // ...and under paging through the TLB
    const struct cpu16_mmio *top = top_window(x);
    if (top) {                                              // a window up to the arena's end: one compare for both
        b1(e, 0x3D); b4(e, top->lo - (size - 1));           // cmp eax, lo - (size - 1)
        jcc_win(x, 0x3);                                    // jae: touches the window, or outside w16's memory
        return check_tail(x, size, write, top);
    }
    b1(e, 0x3D); b4(e, last);                               // cmp eax, lin_size - size
    jcc32(x, 0x7);                                          // ja: outside w16's memory
    return check_tail(x, size, write, 0);
}

// The device window that lies at the arena's end (the 3D card's), or NULL.
static const struct cpu16_mmio *top_window(const struct jx *x) {
    for (int i = 0; i < CPU16_MMIO_SLOTS; i++) {
        const struct cpu16_mmio *m = &x->c->mmio[i];
        if (m->len && !m->live && m->lo >= 16 && m->lo + m->len == x->c->lin_size) return m;
    }
    return 0;
}

// What every access inside the arena checks, eax its arena offset: the device window, and for a
// store the code lines.
static int check_tail(struct jx *x, unsigned size, int write, const struct cpu16_mmio *done) {
    struct em *e = &x->e;
    for (int i = 0; i < CPU16_MMIO_SLOTS; i++) {
        // A device's window (DOS's planar VGA, a 3D card): an access touching it is the
        // interpreter's, whose rd/wr reach the device -- called out from inside the block
        // (window_callout()). Compiled in only while a window is open; opening or closing one
        // flushes every block (cpu16_set_mmio()), so a block never outlives its answer -- but a
        // live slot's check is always there, its size read as the block runs (the ET4000's).
        const struct cpu16_mmio *m = &x->c->mmio[i];
        if ((!m->len && !m->live) || m == done) continue;
        uint32_t lo = m->lo - (size - 1);
        b1(e, 0x8D); b1(e, 0x88); b4(e, (uint32_t)0 - lo);  // lea ecx, [rax - (lo - (size-1))]
        if (m->live) {                                      // its size as it is now (cpu16.h's jlen)
            int k = size == 1 ? 0 : size == 2 ? 1 : size == 4 ? 2 : 3;   // 3: up to 16 bytes, a few past the edge too
            struct loc jl = { 0, OFF_MMIO_JLEN(i, k), 0 };
            op1(e, 2, 0x3B, RCX, &jl);                      // cmp ecx, [jlen]
        } else {
            b1(e, 0x81); b1(e, 0xF9); b4(e, m->len + size - 1);   // cmp ecx, len + size - 1
        }
        jcc_win(x, 0x2);                                    // jb: overlaps the window
    }
    if (write && x->lines) {
        // Its line's and the next one's marks at once: a store that may touch a line translated code was
        // made from takes the exact look, past the block (line_test()).
        b1(e, 0x89); b1(e, 0xC1);                           // mov ecx, eax
        b1(e, 0xC1); b1(e, 0xE9); b1(e, CPU16_JIT_LINE);    // shr ecx, 6
        if (size > 1) b1(e, 0x66);
        b1(e, 0x41); b1(e, size > 1 ? 0x83 : 0x80); b1(e, 0x7C); b1(e, 0x0D); b1(e, 0); b1(e, 0);   // cmp word|byte [r13+rcx], 0
        b1(e, 0x0F); b1(e, 0x85); b4(e, 0);                 // jne
        if (x->ncold == (int)(sizeof x->cold / sizeof x->cold[0])) { e->bad = 1; return 1; }
        x->cold[x->ncold++] = (struct cold){ .at = { pos(e) - 4 }, .n = 1, .back = pos(e), .insn = x->insn, .size = (uint8_t)size };
    }
    return 1;
}

// A store of `size` bytes at arena offset eax, whose code lines may be marked: the interpreter's when it
// lands in one translated code was made from, which it then drops.
static void line_test(struct jx *x, unsigned size) {
    struct em *e = &x->e;
    b1(e, 0x89); b1(e, 0xC1);                               // mov ecx, eax
    b1(e, 0xC1); b1(e, 0xE9); b1(e, CPU16_JIT_LINE);        // shr ecx, 6
    b1(e, 0x41); b1(e, 0x0F); b1(e, 0xB6); b1(e, 0x4C); b1(e, 0x0D); b1(e, 0);   // movzx ecx, byte [r13+rcx]
    if (size > 1) {
        b1(e, 0x8D); b1(e, 0x50); b1(e, size - 1);          // lea edx, [rax + size-1]
        b1(e, 0xC1); b1(e, 0xEA); b1(e, CPU16_JIT_LINE);    // shr edx, 6
        b1(e, 0x41); b1(e, 0x0A); b1(e, 0x4C); b1(e, 0x15); b1(e, 0);           // or cl, byte [r13+rdx]
    } else {
        b1(e, 0x85); b1(e, 0xC9);                           // test ecx, ecx
    }
    const uint8_t *wmap = jit16_wmap(x->c);
    if (!wmap || (size != 1 && size != 2 && size != 4 && size != 8)) {
        jcc32(x, 0x5);                                      // jnz
        return;
    }
    // ...unless no live block compiled these bytes in (j->wmap 0: data beside code, an operand
    // read as it runs, a guarded byte) and no line is marked rewritten: the block stores it
    // itself and runs on -- QEMU's notdirty write, which invalidates only what is there.
    b1(e, 0x74); b1(e, 0);                                  // jz: no code here
    uint32_t skip = pos(e);
    b1(e, 0x80); b1(e, 0xF9); b1(e, LINE_CODE);             // cmp cl, LINE_CODE
    jcc32(x, 0x5);                                          // jne: a line a store dropped a block in
    b1(e, 0x48); b1(e, 0xB9); b8(e, (uint64_t)(uintptr_t)wmap);   // mov rcx, wmap
    if (size == 2) b1(e, 0x66);
    if (size == 8) b1(e, 0x48);
    b1(e, size == 1 ? 0x80 : 0x83); b1(e, 0x3C); b1(e, 0x01); b1(e, 0);   // cmp [rcx+rax], 0
    jcc32(x, 0x5);                                          // jne: a block's bytes
    if (!e->bad) e->start[skip - 1] = (uint8_t)(pos(e) - skip);
}

// 16-bit code's checks for `size` bytes at offset eax (zero-extended, up to 4 GiB under 67) in
// segment register `sr`, read from c->jseg as the block runs: within its reach -- which a segment
// translated code may not use has 0 of -- then eax becomes the arena offset, already inside it.
static int check16(struct jx *x, int sr, unsigned size, int write) {
    struct em *e = &x->e;
    struct loc end = { 0, write ? OFF_JSEG_WEND(sr) : OFF_JSEG_REND(sr), 0 }, k = { 0, OFF_JSEG(sr), 0 };
    b1(e, 0x48); b1(e, 0x8D); b1(e, 0x48); b1(e, size);    // lea rcx, [rax + size]
    op1(e, 2, 0x8B, RDX, &end);                             // mov edx, [jseg.end]
    b1(e, 0x48); b1(e, 0x39); b1(e, 0xD1);                  // cmp rcx, rdx
    jcc32(x, 0x7);                                          // ja: past its reach
    op1(e, 2, 0x03, RAX, &k);                               // add eax, [jseg.k]
    if (x->pg) {                                            // linear under paging (jit16.c's jseg_of())
        pg_probe(x, size, write);
        b1(e, 0x3D); b4(e, x->c->lin_size - size);          // cmp eax, lin_size - size
        jcc32(x, 0x7);                                      // ja: a frame outside w16's memory
    }
    return check_tail(x, size, write, 0);
}

// The checks for an access through segment register `sr`, in either kind of block.
static int check_at(struct jx *x, int sr, unsigned size, int write) {
    if (x->b16) return check16(x, sr, size, write);
    return check(x, sr == S_SS ? &x->ss : sr == S_CS ? &x->cs : &x->ds, size, write);
}

// The location a checked access goes to: [base + rax].
static struct loc at_rax(const struct jx *x, int sr) {
    return (struct loc){ 1, 0, x->b16 ? R12 : sr == S_SS ? x->ss.reg : sr == S_CS ? x->cs.reg : x->ds.reg };
}

// A memory operand: spilled, computed, checked. Its location for the access after.
static int mem_operand(struct jx *x, const struct jop *o, unsigned size, int write, struct loc *l) {
    spill(x);
    ea(x, o);
    if (!check_at(x, o->seg, size, write)) return 0;
    *l = at_rax(x, o->seg);
    return 1;
}

// The r/m operand: a register's slot, or the checked memory operand.
static int rm_operand(struct jx *x, const struct jop *o, int w, int write, struct loc *l) {
    if (o->mod == 3) { *l = gwreg(o->rm, w); return 1; }
    return mem_operand(x, o, w == 2 ? 4 : w ? 2 : 1, write, l);
}

static int size_of(const struct jop *o, int wbit) { return wbit ? (o->o16 ? 1 : 2) : 0; }

// REAL MODE'S OWN FORMS (supported16()), which decode() reads in any code: protected mode calls them
// out or ends its block at them, as it did before they were decoded.
static int real_only(const struct jop *o) {
    // dispatch-ok: the opcodes real mode translates and protected mode calls out, a set the 386 fixed.
    switch (o->op) {
    case 0x07: case 0x17: case 0x1F: case 0x1A1: case 0x1A9: case 0x9D: case 0xCA: case 0xCB: case 0xCF:
    case 0x9A: case 0xEA: case 0x8E: case 0xC4: case 0xC5: case 0x1B2: case 0x1B4: case 0x1B5:
    case 0xCC: case 0xCD: case 0xFA: case 0xFB:
        return 1;
    case 0xFF: return (o->reg == 3 || o->reg == 5) && o->mod != 3;
    }
    return 0;
}

// POP r/m (8F /0) whose address does not use ESP, which a 386 works out after the pop, and which is
// not SP itself, which the pop then overwrites.
static int pop_rm_ok(const struct jop *o) {
    return o->reg == 0 && o->base != R_SP && !(o->mod == 3 && o->rm == R_SP);
}

// w16's OWN PROTECTED MODE'S SEGMENT LOADS -- MOV, POP and LES and its kin, never into CS -- which pm_sreg()
// does with jit16_sreg(); a POP of the stack's own width only.
static int pm_sreg_op(const struct jx *x, const struct jop *o) {
    if (x->real) return 0;
    // dispatch-ok: the segment loads, a set the 386 fixed in 1985.
    switch (o->op) {
    case 0x07: case 0x17: case 0x1F: case 0x1A1: case 0x1A9: return x->b16 ? o->o16 : !o->o16;
    case 0x8E: return o->reg < CPU16_SREGS && o->reg != S_CS;
    case 0xC4: case 0xC5: case 0x1B2: case 0x1B4: case 0x1B5: return o->mod != 3;
    }
    return 0;
}

// ...and its CLI, STI and a word's POPF, which only set FLAGS there: an interrupt comes between runs
// (cpu16.c's run()), and w16's protected mode makes no IOPL check. The program's own protected mode
// (gpm) takes CLI and STI too, which the interpreter does no differently there, and POPF of either
// size, masked by cpu16_popf() as the interpreter masks it (IOPL and IF kept above CPL 0).
static int pm_flags_op(const struct jx *x, const struct jop *o) {
    if (x->real) return 0;
    if (o->op == 0xFA || o->op == 0xFB) return !x->outer;   // an outer ring's: #GP above IOPL, the interpreter's
    if (x->c->gpm) return o->op == 0x9D && (x->b16 || !o->o16);   // a 32-bit block pops dwords (pop_slot())
    return o->op == 0x9D && x->b16 && o->o16;
}

// supported() for 16-bit code, whose memory operands may name any segment register (c->jseg says
// at run time whether it may be used) and whose stack and branches are 16-bit; a 66 on a branch or
// a near call (a 32-bit EIP in a 16-bit segment) is the interpreter's. REAL MODE (`real`) also takes
// its own forms of what protected mode does through C (pm_sreg(), pm_far()) or calls out: a segment
// load is a paragraph shifted, a far transfer, INT n and IRET need no descriptor, and POPF, CLI and STI
// no privilege check.
static int supported16(const struct jop *o, int real) {
    int op = o->op;
    // dispatch-ok: one case per x86 opcode the translator takes, a set the 386 fixed in 1985.
    switch (op) {
    case 0x07: case 0x17: case 0x1F: case 0x1A1: case 0x1A9: case 0x9D: case 0xCA: case 0xCB: case 0xCF:
    case 0x9A: case 0xEA:
        return real && o->o16;
    case 0x8E: return real && o->reg < CPU16_SREGS && o->reg != S_CS;
    case 0xC4: case 0xC5: case 0x1B2: case 0x1B4: case 0x1B5: return real && o->mod != 3;
    case 0xCC: case 0xCD: case 0xFA: case 0xFB: return real;
    case 0xC2: case 0xC3: case 0xE8: case 0xE9: case 0xEB: return o->o16;
    case 0xE2: case 0xE3: return o->o16 && o->a16;
    case 0x8F: return pop_rm_ok(o);
    case 0xC8: return !o->nest;
    case 0x8C: return o->reg < CPU16_SREGS;
    case 0x8D: return o->mod != 3;
    case 0xC6: case 0xC7: return o->reg == 0;
    case 0xFE: return o->reg <= 1;
    case 0xFF:
        if ((o->reg == 3 || o->reg == 5) && o->mod != 3) return real && o->o16;   // CALL, JMP m16:16
        return o->reg <= 1 || o->reg == 6 || ((o->reg == 2 || o->reg == 4) && o->o16);
    case 0xF6: case 0xF7:
        if (o->reg == 1) return 0;
        if (o->reg >= 6) return op == 0xF7 && !o->o16;     // DIV and IDIV of a dword only
        return 1;
    case 0x1B7: case 0x1BF: return !o->o16;
    case 0x1BA: return o->reg >= 4;
    }
    if (op >= 0x70 && op <= 0x7F) return o->o16;
    if (op >= 0x180 && op <= 0x18F) return o->o16;
    if (op >= 0x190 && op <= 0x19F) return o->mod == 3;  // SETcc into memory: the interpreter's
    return 1;
}

// w16's OWN PROTECTED MODE'S FAR TRANSFERS in 16-bit code, which pm_far() hands the interpreter and
// then goes on from: far CALL and JMP, direct and through memory, RETF, IRET, and INT n and INT3 where
// `intr` only delivers -- in 32-bit code INT n and INT3 alone. A direct one into a thunk is left out at
// once, as jit16_far() would decline it. THE PROGRAM'S OWN PROTECTED MODE's (gpm) go the same way in
// code of either size, the interpreter doing each whole -- WIN386's IRETs and INTs -- but for 16-bit
// code's far CALL and JMP to an immediate and RETF (n), Windows' own, which pm_far() does as its own.
static int pm_far_op(const struct jx *x, const struct jop *o) {
    const struct cpu16 *c = x->c;
    if (x->real) return 0;
    if (c->gpm) {                                            // pm_far() says which it does itself
        // dispatch-ok: the far transfers, a set the 386 fixed in 1985.
        switch (o->op) {
        case 0x9A: case 0xEA: case 0xCA: case 0xCB: case 0xCF: case 0xCC: case 0xCD: return 1;
        case 0xFF: return (o->reg == 3 || o->reg == 5) && o->mod != 3;
        }
        return 0;
    }
    if (!x->b16) return (o->op == 0xCC || o->op == 0xCD) && c->intr_delivers;
    // dispatch-ok: the far transfers, a set the 386 fixed in 1985.
    switch (o->op) {
    case 0x9A: case 0xEA: {
        unsigned i = cpu16_index(o->sel);
        return !((o->sel & 7) == 7 && i < CPU16_MAX_DESC && c->desc && c->desc[i].kind == D_THUNK);
    }
    case 0xCA: case 0xCB: case 0xCF: return 1;
    case 0xCC: case 0xCD: return c->intr_delivers;
    case 0xFF: return (o->reg == 3 || o->reg == 5) && o->mod != 3;
    }
    return 0;
}

// An ESC instruction translated code runs as itself (x87()): FNSTSW AX and FWAIT besides the
// forms cpu16_x87_native() allows.
static int x87_ok(const struct jop *o) {
    if (o->op == 0x9B) return 1;
    uint8_t m = (uint8_t)(o->mod << 6 | o->reg << 3 | o->rm);
    int write, control;
    return (o->op == 0xDF && m == 0xE0) || cpu16_x87_native((uint8_t)o->op, m, &write, &control) >= 0;
}

// --- wait loops ----------------------------------------------------------------------------

// Register r's bytes as spin_rd and spin_wr hold them, for an operand of size w (0 byte: AL-BL, then
// AH-BH; 1 word; 2 dword).
static uint32_t rbytes(int r, int w) {
    if (w == 0) return r < 4 ? 1u << (r * 4) : 2u << ((r - 4) * 4);
    return (w == 1 ? 3u : 15u) << (r * 4);
}

// What instruction `o` does to a wait loop in the making (struct jx's spin_*): a load, store, move or
// arithmetic other than ADC and SBB -- what reaches CF from before the block -- keeps it one, noting
// the register bytes it reads and writes and its memory operand; a Jcc must test flags the block set.
// Anything else -- I/O, a call, the stack, a string, the x87, a segment -- and it is not one.
static void spin_note(struct jx *x, const struct jop *o) {
    if (!x->spin_ok) return;
    int op = o->op, w = o->o16 ? 1 : 2, mw = -1;   // mw: the memory operand's size, -1 none
    int rm_rd = 0, rm_wr = 0, flags = 0;
    uint32_t rd = 0, wr = 0;
    int ok = 1;
    if (op < 0x40 && (op & 7) < 6 && (op >> 3) != 2 && (op >> 3) != 3) {   // ADD OR AND SUB XOR CMP
        int kind = op >> 3, low = op & 7, cmp = kind == 7;
        if (low < 4) {
            int ow = low & 1 ? w : 0, to_reg = low & 2;
            int zero = (kind == 5 || kind == 6) && o->mod == 3 && o->reg == o->rm;   // XOR r, r: no read
            if (!zero) rd |= rbytes(o->reg, ow), rm_rd = ow + 1;
            if (!cmp && to_reg) wr |= rbytes(o->reg, ow);
            if (!cmp && !to_reg) rm_wr = ow + 1;
            if (zero) rm_rd = 0, rm_wr = 0, wr |= rbytes(o->reg, ow);
        } else {
            int ow = low & 1 ? w : 0;
            rd |= rbytes(R_AX, ow);
            if (!cmp) wr |= rbytes(R_AX, ow);
        }
        flags = 1;
    } else if (op == 0x84 || op == 0x85) {                   // TEST r/m, r
        rd |= rbytes(o->reg, op & 1 ? w : 0);
        rm_rd = (op & 1 ? w : 0) + 1;
        flags = 1;
    } else if (op == 0xA8 || op == 0xA9) {                   // TEST AL/eAX, imm
        rd |= rbytes(R_AX, op & 1 ? w : 0);
        flags = 1;
    } else if (op >= 0x80 && op <= 0x83) {                   // the group's ADD OR AND SUB XOR CMP, imm
        int ow = op == 0x80 || op == 0x82 ? 0 : w;
        if (o->reg == 2 || o->reg == 3) ok = 0;
        rm_rd = ow + 1;
        if (o->reg != 7) rm_wr = ow + 1;
        flags = 1;
    } else if (op >= 0x88 && op <= 0x8B) {                   // MOV
        int ow = op & 1 ? w : 0;
        if (op & 2) rm_rd = ow + 1, wr |= rbytes(o->reg, ow);
        else rd |= rbytes(o->reg, ow), rm_wr = ow + 1;
    } else if (op >= 0xA0 && op <= 0xA3) {                   // MOV AL/eAX and moffs
        int ow = op & 1 ? w : 0;
        mw = ow;
        if (op & 2) rd |= rbytes(R_AX, ow);
        else wr |= rbytes(R_AX, ow);
    } else if (op >= 0xB0 && op <= 0xBF) {                   // MOV r, imm
        wr |= op <= 0xB7 ? rbytes(op & 7, 0) : rbytes(op & 7, w);
    } else if ((op == 0xC6 || op == 0xC7) && o->reg == 0) {  // MOV r/m, imm
        rm_wr = (op & 1 ? w : 0) + 1;
    } else if (op == 0x8D) {                                 // LEA: its address read, no memory
        wr |= rbytes(o->reg, w);
    } else if (op == 0x1B6 || op == 0x1BE || op == 0x1B7 || op == 0x1BF) {   // MOVZX, MOVSX
        rm_rd = (op & 1 ? 1 : 0) + 1;
        wr |= rbytes(o->reg, w);
    } else if ((op == 0xF6 || op == 0xF7) && o->reg == 0) {  // TEST r/m, imm
        rm_rd = (op & 1 ? w : 0) + 1;
        flags = 1;
    } else if ((op >= 0x70 && op <= 0x7F) || (op >= 0x180 && op <= 0x18F)) {
        ok = x->spin_flags;                                  // a Jcc on flags from before the block: no
    } else if (op != 0x90 && op != 0xEB && op != 0xE9) {
        ok = 0;
    }
    int mem = o->has_modrm && o->mod != 3;
    if (mem) {                                               // its address's registers are read
        int aw = o->a16 ? 1 : 2;
        if (o->base >= 0) rd |= rbytes(o->base, aw), x->spin_addr |= rbytes(o->base, 2);
        if (o->index >= 0) rd |= rbytes(o->index, aw), x->spin_addr |= rbytes(o->index, 2);
        if (op != 0x8D && (rm_rd || rm_wr)) mw = (rm_rd ? rm_rd : rm_wr) - 1;
    } else if (o->has_modrm) {                               // a register r/m
        if (rm_rd) rd |= rbytes(o->rm, rm_rd - 1);
        if (rm_wr) wr |= rbytes(o->rm, rm_wr - 1);
    }
    if (mw >= 0) {
        if (o->disp_p || x->spin.nop == JIT_SPIN_OPS) ok = 0;
        else x->spin.op[x->spin.nop++] = (struct jspin_op){ (int8_t)o->seg, (int8_t)(mem ? o->base : -1),
                                                            (int8_t)(mem ? o->index : -1), (uint8_t)o->scale,
                                                            (uint8_t)(mw == 0 ? 1 : mw == 1 ? 2 : 4),
                                                            (uint8_t)o->a16, o->disp };
    }
    x->spin_rd |= rd & ~x->spin_wr;
    x->spin_wr |= wr;
    if (flags) x->spin_flags = 1;
    if (!ok) x->spin_ok = 0;
}

// The reads 32-bit code makes through CS: a load, and a JMP or CALL through a table -- Watcom keeps a
// switch's in the code (JMP CS:[EAX*4+table]).
static int cs_reads(const struct jop *o) {
    int op = o->op;
    return op == 0x8A || op == 0x8B || op == 0x1B6 || op == 0x1B7 || op == 0x1BE || op == 0x1BF ||
           (op == 0xFF && (o->reg == 2 || o->reg == 4));
}

// What can be decided before emitting anything: 0 means the block ends before this instruction.
static int supported(struct jx *x, const struct jop *o) {
    int op = o->op;
    if ((op >= 0xD8 && op <= 0xDF) || op == 0x9B) {
        if (!x87_ok(o)) return 0;                    // the interpreter's, called out
        if (x->b16 || !o->has_modrm || o->mod == 3) return 1;
    }
    // V86 MODE is real mode but for what IOPL guards -- CLI, STI, PUSHF, POPF, IRET, INT n -- and INT3,
    // which go through the program's IDT to ring 0: all the interpreter's, called out or ending the block.
    if (x->vm && (op == 0xFA || op == 0xFB || op == 0x9C || op == 0x9D || op == 0xCF || op == 0xCC || op == 0xCD))
        return 0;
    if (op == 0x9E) return host_sahf();
    if (x->b16)
        return pm_far_op(x, o) || pm_sreg_op(x, o) || pm_flags_op(x, o) ||
               supported16(o, x->real && x->rseg && !x->rmixed);
    if (real_only(o) && !pm_far_op(x, o) && !pm_sreg_op(x, o) && !pm_flags_op(x, o)) return 0;
    if (o->has_modrm && o->mod != 3 && o->op != 0x8D &&
        ((o->seg != S_DS && o->seg != S_SS) || !(o->seg == S_SS ? &x->ss : &x->ds)->ok) &&
        !(o->seg == S_CS && x->cs.ok && cs_reads(o)))
        return 0;                                    // an ES operand, or a store through CS, is the interpreter's
    if (!o->has_modrm && o->seg != S_DS && o->seg != S_SS) return 0;
    // dispatch-ok: one case per x86 opcode the translator takes, a set the 386 fixed in 1985.
    switch (op) {
    case 0x68: case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
    case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
    case 0x6A: case 0x9C: case 0xC2: case 0xC3: case 0xC9: case 0xE8: case 0x60: case 0x61:
        return !o->o16 && x->ss.ok;
    case 0x8D: return o->mod != 3;
    case 0xA0: case 0xA1: case 0xA2: case 0xA3: return (o->seg == S_SS ? &x->ss : &x->ds)->ok;
    case 0x07: case 0x17: case 0x1F: case 0x1A1: case 0x1A9: return x->ss.ok;   // pm_sreg_op()'s POP
    case 0x8F: return !o->o16 && x->ss.ok && pop_rm_ok(o);
    case 0xC8: return !o->o16 && x->ss.ok && !o->nest;
    case 0x8C: return o->reg < CPU16_SREGS;
    case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x1A0: case 0x1A8: return !o->o16 && x->ss.ok;
    case 0xC6: case 0xC7: return o->reg == 0;
    case 0xFE: return o->reg <= 1;
    case 0xFF:
        if (o->reg <= 1) return 1;
        if (o->reg == 2 || o->reg == 4 || o->reg == 6) return !o->o16 && (o->reg == 4 || x->ss.ok);
        return 0;
    case 0xF6: case 0xF7:
        if (o->reg == 1) return 0;
        if (o->reg >= 6) return op == 0xF7 && !o->o16;     // DIV and IDIV of a dword only
        return 1;
    case 0x1B7: case 0x1BF: return !o->o16;
    case 0x1BA: return o->reg >= 4;
    case 0xE2: case 0xE3: return !o->o16;
    case 0xE9: return !o->o16;
    }
    if (op >= 0x180 && op <= 0x18F) return !o->o16;
    if (op >= 0x190 && op <= 0x19F) return o->mod == 3;  // SETcc into memory: the interpreter's
    return 1;
}

// The condition a Jcc/SETcc reads.
static uint16_t cc_reads(int cc) {
    static const uint16_t r[8] = { F_OF, F_CF, F_ZF, F_CF | F_ZF, F_SF, F_PF, F_SF | F_OF, F_ZF | F_SF | F_OF };
    return r[(cc >> 1) & 7];
}

// A two-way end: Jcc `cc` to `target`, else on to `fall`. Pending flags are written back before it when
// that changes none, else on both arms.
static void two_way(struct jx *x, int cc, uint32_t target, uint32_t fall) {
    struct em *e = &x->e;
    if (cc_reads(cc) & ~x->valid) load_flags(x);
    if (x->pend && (x->pend | x->valid) == ALL6 && host_sahf()) {
        flags_store(e, ALL6);
        x->pend = 0;
    }
    uint16_t pend = x->pend, valid = x->valid;
    b1(e, 0x0F); b1(e, 0x80 | cc); b4(e, 0);                // jcc taken
    uint32_t j = pos(e) - 4;
    spill(x);
    branch(x, fall, x->insn + 1);
    patch32(e, j, pos(e));
    x->pend = pend;
    x->valid = valid;
    spill(x);
    branch(x, target, x->insn + 1);
}

// 16-bit code's stack is SP, wrapping at 64 KiB, while SS is a 16-bit segment -- what every 16-bit
// program has -- and ESP while SS's B bit is set: DOS/4GW's 16-bit interrupt code on the program's flat
// stack. A block is made for one (x->ssbig, its key's) and left to the interpreter when c->jseg_ss_big
// says SS became the other under it. Real mode's is always SP here.
static void ss_kind(struct jx *x) {
    struct loc big = { 0, OFF_SS_BIG, 0 };
    op1(&x->e, 0, 0x80, 7, &big); b1(&x->e, 0);             // cmp byte [ss_big], 0
    jcc32(x, x->ssbig ? 0x4 : 0x5);                         // je / jne: the other kind
}

// The stack's next slot for a push of n bytes (r8d = the new ESP, or SP; eax = its index), checked.
static int push_slot(struct jx *x, unsigned n) {
    struct em *e = &x->e;
    struct loc sp = greg(R_SP);
    spill(x);
    if (x->b16) {
        ss_kind(x);
        if (x->ssbig) {
            op1(e, 2, 0x8B, RAX, &sp);                      // mov eax, [esp]
            b1(e, 0x8D); b1(e, 0x40); b1(e, (uint8_t)-(int)n);   // lea eax, [rax-n]
        } else {
            op2(e, 2, 0x0F, 0xB7, RAX, &sp);                // movzx eax, word [sp]
            b1(e, 0x8D); b1(e, 0x40); b1(e, (uint8_t)-(int)n);   // lea eax, [rax-n]
            b1(e, 0x0F); b1(e, 0xB7); b1(e, 0xC0);          // movzx eax, ax
        }
        b1(e, 0x41); b1(e, 0x89); b1(e, 0xC0);              // mov r8d, eax
        return check16(x, S_SS, n, 1);
    }
    op1(e, 2, 0x8B, RAX, &sp);                              // mov eax, [esp]
    b1(e, 0x8D); b1(e, 0x40); b1(e, (uint8_t)-(int)n);      // lea eax, [rax-n]
    b1(e, 0x41); b1(e, 0x89); b1(e, 0xC0);                  // mov r8d, eax
    return check(x, &x->ss, n, 1);
}

// The stack's top for a pop of n + `extra` bytes (r8d = the new ESP, or SP), checked; r9d = the
// dword, or the word zero-extended.
static int pop_slot(struct jx *x, int from_ebp, uint32_t extra, unsigned n) {
    struct em *e = &x->e;
    struct loc sp = greg(from_ebp ? R_BP : R_SP);
    spill(x);
    if (x->b16) {
        ss_kind(x);
        if (x->ssbig) {
            op1(e, 2, 0x8B, RAX, &sp);                      // mov eax, [esp] (or [ebp], LEAVE)
            b1(e, 0x44); b1(e, 0x8D); b1(e, 0x80); b4(e, n + extra);   // lea r8d, [rax + n + extra]
        } else {
            op2(e, 2, 0x0F, 0xB7, RAX, &sp);                // movzx eax, word [sp] (or [bp], LEAVE)
            b1(e, 0x44); b1(e, 0x8D); b1(e, 0x80); b4(e, n + extra);   // lea r8d, [rax + n + extra]
            b1(e, 0x45); b1(e, 0x0F); b1(e, 0xB7); b1(e, 0xC0);       // movzx r8d, r8w
        }
        if (!check16(x, S_SS, n, 0)) return 0;
        struct loc s = at_rax(x, S_SS);
        if (n == 2) op2(e, 2, 0x0F, 0xB7, R9, &s);          // movzx r9d, word [ss:sp]
        else op1(e, 2, 0x8B, R9, &s);
        return 1;
    }
    op1(e, 2, 0x8B, RAX, &sp);                              // mov eax, [esp] (or [ebp], LEAVE)
    b1(e, 0x44); b1(e, 0x8D); b1(e, 0x80); b4(e, 4 + extra); // lea r8d, [rax + 4 + extra]
    if (!check(x, &x->ss, 4, 0)) return 0;
    struct loc s = { 1, 0, x->ss.reg };
    op1(e, 2, 0x8B, R9, &s);                                // mov r9d, [ss:esp]
    return 1;
}

// The new stack pointer from r8d: ESP, or SP alone with ESP's high word kept.
static void set_esp_r8(struct jx *x) {
    struct loc sp = greg(R_SP);
    op1(&x->e, x->b16 && !x->ssbig ? 1 : 2, 0x89, R8, &sp);
}

// A branch target in the code segment's offsets: 16 bits for a 16-bit operand size.
static uint32_t target(const struct jx *x, const struct jop *o) {
    uint32_t t = x->next + o->imm;
    return o->o16 ? t & 0xFFFF : t;
}

// A computed target in r9d inside CS's limit, or the instruction is the interpreter's.
static void check_target(struct jx *x) {
    if (x->cs_limit == 0xFFFFFFFFu) return;
    b1(&x->e, 0x41); b1(&x->e, 0x81); b1(&x->e, 0xF9); b4(&x->e, x->cs_limit);   // cmp r9d, limit
    jcc32(x, 0x7);
}

// One instruction the translator lacks, done by the interpreter from here (jit16_callout()). A
// status other than 0 leaves: 1 with this instruction done, 2 without (a fault, or INT 75h to raise).
// THE RUN'S COUNT SO FAR GOES TO c->steps FIRST (r15 + this instruction's index), so a PIT read or
// an interrupt's timing sees the instruction where it is; r15 then counts from -index, which the
// count this block returns (index-based, like every exit's) brings back to what is left.
typedef uint32_t callout_fn(struct cpu16 *, uint32_t, uint32_t, uint64_t);
// A helper's status in eax: anything but 0 leaves through this instruction's exit (jit16_translate()):
// 1 with it done, c->ip the next; 2 without it, c->ip its own.
static void leave_on_status(struct jx *x) {
    struct em *e = &x->e;
    b1(e, 0x85); b1(e, 0xC0);                                 // test eax, eax
    b1(e, 0x0F); b1(e, 0x85); b4(e, 0);                       // jnz: leave
    if (x->nout < (int)(sizeof x->out / sizeof x->out[0])) {
        x->out[x->nout].at = pos(e) - 4;
        x->out[x->nout].insn = x->insn;
        x->nout++;
    } else {
        e->bad = 1;
    }
}

// The owed pointers stored: MOVs alone, no flag changed.
static void owe_store(struct em *e, const struct owe *w) {
    struct loc ip = { 0, OFF_X87(fip), 0 }, csop = { 0, OFF_X87(fcs), 0 }, dp = { 0, OFF_X87(fdp), 0 }, ds = { 0, OFF_X87(fds), 0 };
    struct loc sr = { 0, OFF_SREG(w->seg), 0 };
    if (w->ip) {
        op1(e, 2, 0xC7, 0, &ip); b4(e, w->fip);              // mov dword [x87.fip], EIP
        op1(e, 2, 0xC7, 0, &csop); b4(e, w->csop);           // mov dword [x87.fcs], CS | FOP << 16
    }
    if (w->dp) {
        op1(e, 2, 0x89, w->reg, &dp);                        // mov [x87.fdp], r10d|r11d
        op2(e, 2, 0x0F, 0xB7, w->reg, &sr);                  // movzx r10d|r11d, word [sreg]: a block runs on under
        op1(e, 1, 0x89, w->reg, &ds);                        // another selector for the same segment (jit16_sreg())
    }
}
static void owe_flush(struct jx *x) {
    owe_store(&x->e, &x->owe);
    x->owe.ip = x->owe.dp = 0;
}

// Whether pointers may stay owed through `o`: not past the block's end, nor a call into C.
static int owe_keeps(const struct jx *x, const struct jop *o) {
    int op = o->op;
    if (pm_far_op(x, o) || pm_sreg_op(x, o) || pm_flags_op(x, o)) return 0;
    if ((op >= 0x70 && op <= 0x7F) || (op >= 0x180 && op <= 0x18F) || (op >= 0xE0 && op <= 0xEB)) return 0;
    return op != 0xC2 && op != 0xC3 && !(op == 0xFF && o->reg >= 2 && o->reg <= 5);
}

// The call-out; `five`: with a fifth argument in r8d, `extra` (1, jit16_gpm_far()'s target) or eax as it
// is (2, an access's arena offset); what the caller put in r9d is a sixth.
static void callout_emit(struct jx *x, uint32_t next, uint32_t arg, int five, uint32_t extra, const void *fn) {
    struct em *e = &x->e;
    spill(x);
    owe_flush(x);
    x->fpu_live = 0;                                          // the interpreter may have parked it
    struct loc l = { 0, OFF_IP, 0 };
    op1(e, 2, 0xC7, 0, &l); b4(e, x->ip);                     // mov dword [ip], this instruction
    b1(e, 0x48); b1(e, 0x89); b1(e, 0xDF);                    // mov rdi, rbx
    b1(e, 0xBE); b4(e, next);                                 // mov esi, next
    b1(e, 0xBA); b4(e, arg);                                  // mov edx, op (or a MOVS's shape)
    b1(e, 0x49); b1(e, 0x8D); b1(e, 0x8F); b4(e, x->insn);    // lea rcx, [r15 + index]: done, not counted
    if (five == 2) { b1(e, 0x41); b1(e, 0x89); b1(e, 0xC0); } // mov r8d, eax
    else if (five) { b1(e, 0x41); b1(e, 0xB8); b4(e, extra); }   // mov r8d, extra
    b1(e, 0x48); b1(e, 0xB8); b8(e, (uint64_t)(uintptr_t)fn);  // mov rax, jit16_callout (or jit16_movs)
    b1(e, 0xFF); b1(e, 0xD0);                                 // call rax
    b1(e, 0x49); b1(e, 0xC7); b1(e, 0xC7); b4(e, (uint32_t)-(int32_t)x->insn);   // mov r15, -index
    leave_on_status(x);
}

static void callout_to(struct jx *x, uint32_t next, uint32_t arg, callout_fn *fn) {
    callout_emit(x, next, arg, 0, 0, (const void *)fn);
}

// AN ACCESS THAT TOUCHES A DEVICE'S WINDOW (check_tail()): the whole instruction handed to the
// interpreter from inside the block, whose rd/wr reach the device, and the block runs on after it --
// QEMU's io_writex() from a TB, 86Box's and DOSBox's page handlers from their dynarecs. Every check
// comes before the instruction changes anything, which is what let the jump leave the block before it,
// so the interpreter doing it from its start is as exact. The emitted access is jumped over; the
// window's path joins it after, flags written back on both (pend 0, or the exit as before: a block's
// end, or flags still in the host's, leave as they did). `ended`: the instruction ends the block.
static void window_callout(struct jx *x, const struct jop *o, int ended) {
    struct em *e = &x->e;
    int n = x->nwin;
    x->nwin = 0;
    if (!n) return;
    if (ended || x->pend || n > 4 || x->ncold == (int)(sizeof x->cold / sizeof x->cold[0])) {
        for (int k = 0; k < n; k++) {
            if (x->nfix == (int)(sizeof x->fix / sizeof x->fix[0])) { e->bad = 1; return; }
            x->fix[x->nfix++] = x->win[k];
        }
        return;
    }
    x->valid = 0;                                             // the call-out leaves none in the host's
    struct cold *cp = &x->cold[x->ncold++];
    *cp = (struct cold){ .n = (uint8_t)n, .back = pos(e), .insn = x->insn, .ip = x->ip, .next = x->next,
                         .fpu = (uint8_t)x->fpu_live, .owe = x->owe, .o = *o };
    for (int k = 0; k < n; k++) cp->at[k] = x->win[k].at;
}

static void window_path(struct jx *x, const struct jop *o, int dp) {
    struct em *e = &x->e;
    // Every window jump leaves the arena offset in eax (check_tail()); the stores a 3D card takes by the
    // thousand a frame go to it with their value in r9d, an FST's its offset (x87()'s r10d).
    uint32_t how = (uint32_t)(size_of(o, 1) << 8 | (o->op & 0xFF));
    if (o->op == 0x89) {
        struct loc r = greg(o->reg);
        op1(e, 2, 0x8B, R9, &r);                              // mov r9d, [reg]
        callout_emit(x, x->next, how, 2, 0, (const void *)jit16_card_store);
    } else if (o->op == 0xC7 && !o->imm_p) {
        b1(e, 0x41); b1(e, 0xB9); b4(e, o->imm);              // mov r9d, imm
        callout_emit(x, x->next, how, 2, 0, (const void *)jit16_card_store);
    } else if (o->op == 0xD9 && (o->reg == 2 || o->reg == 3)) {
        b1(e, 0x45); b1(e, 0x89); b1(e, 0xC1 | (dp & 7) << 3);   // mov r9d, r10d|r11d
        callout_emit(x, x->next, (uint32_t)(o->seg << 8 | o->mod << 6 | o->reg << 3 | o->rm), 2, 0,
                     (const void *)jit16_card_fst);
    } else {
        callout_to(x, x->next, (uint32_t)o->op, jit16_callout);
    }
}

static void fpu_enter(struct jx *x);
// The register the next x87 memory operand's offset goes to: not the one still owed.
static int dp_reg(const struct owe *w) { return w->dp && w->reg == R10 ? R11 : R10; }

// The block's cold paths, after its code: each done as its instruction would have there, then back.
static void cold_emit(struct jx *x) {
    struct em *e = &x->e;
    for (int i = 0; i < x->ncold; i++) {
        struct cold *cp = &x->cold[i];
        for (int k = 0; k < cp->n; k++) patch32(e, cp->at[k], pos(e));
        x->insn = cp->insn;
        x->pend = x->valid = 0;
        if (cp->size) {
            line_test(x, cp->size);
        } else {
            x->ip = cp->ip;
            x->next = cp->next;
            x->owe = x->owed[cp->insn];
            window_path(x, &cp->o, dp_reg(&x->owe));
            if (cp->fpu) fpu_enter(x);                        // the block goes on with the x87 on the host's FPU
            if (cp->owe.dp) {                                 // ...and with FDP in its register
                struct loc dp = { 0, OFF_X87(fdp), 0 };
                op1(e, 2, 0x8B, cp->owe.reg, &dp);
            }
        }
        b1(e, 0xE9); b4(e, cp->back - (pos(e) + 4));          // jmp back
    }
}

// MOVSD in 32-bit code (`how` jit16_movs()'s word for it), forwards, ES the segment DS is -- the flat
// one, in a DOS extender's program: a load and a store under DS's compiled checks. Anything else goes to
// jit16_movs() beside it, a device's window too. NOT UNDER PAGING: two TLB probes each would let a long
// run of them outgrow the block's code. 0: not here, nothing emitted but the flags' write-back.
static int movsd(struct jx *x, uint32_t next, uint32_t how) {
    struct em *e = &x->e;
    const struct cpu16_desc *d = cpu16_seg(x->c, S_DS);
    if (x->b16 || x->pg || !x->ds.ok || !(d->flags & CPU16_DF_LIN)) return 0;
    spill(x);                                                // before the mark: undone, the flags stay written
    uint8_t *mark = e->p;
    int nfix = x->nfix, ncold = x->ncold;
    struct loc es = { 0, OFF_SREG(S_ES), 0 }, fl = { 0, OFF_FLAGS + 1, 0 }, si = greg(R_SI), di = greg(R_DI);
    x->nwin = 0;
    op1(e, 1, 0x81, 7, &es); immw(e, 1, x->c->sreg[S_DS]);   // cmp word [es], DS's selector
    jcc_win(x, 0x5);
    if (x->c->gpm) {
        // The program's own tables: one selector may have been loaded twice, its entry rewritten between,
        // so the hidden descriptors are compared, ES's having been made (cpu16.c's seg_desc()).
        struct loc sc = { 0, OFF_SEGC(S_ES), 0 }, sel = { 0, OFF_SEGC_SEL(S_ES), 0 }, lim = { 0, OFF_RM(S_ES, limit), 0 },
                   lin = { 0, OFF_RM(S_ES, lin), 0 }, kind = { 0, OFF_RM(S_ES, kind), 0 };
        op_rm(e, 2, 1, (const uint8_t *)"\x83", 1, 7, &sc); b1(e, 0);   // cmp qword [segc], 0
        jcc_win(x, 0x4);
        op1(e, 1, 0x81, 7, &sel); immw(e, 1, x->c->sreg[S_DS]);
        jcc_win(x, 0x5);
        op1(e, 2, 0x81, 7, &lim); b4(e, d->limit);
        jcc_win(x, 0x5);
        op1(e, 2, 0x81, 7, &lin); b4(e, d->lin);
        jcc_win(x, 0x5);
        op1(e, 1, 0x81, 7, &kind); immw(e, 1, (uint32_t)(d->kind | d->flags << 8));
        jcc_win(x, 0x5);
    }
    op1(e, 0, 0xF6, 0, &fl); b1(e, F_DF >> 8);               // test byte [flags + 1], DF
    jcc_win(x, 0x5);
    struct loc m = { 1, 0, x->ds.reg };
    op1(e, 2, 0x8B, RAX, &si);                               // mov eax, [esi]
    int ok = check(x, &x->ds, 4, 0);
    op1(e, 2, 0x8B, R8, &m);                                 // mov r8d, [DS + rax]
    op1(e, 2, 0x8B, RAX, &di);                               // mov eax, [edi]
    ok = ok && check(x, &x->ds, 4, 1);
    if (!ok) {
        e->p = mark;
        x->nfix = nfix;
        x->ncold = ncold;
        x->nwin = 0;
        return 0;
    }
    op1(e, 2, 0x89, R8, &m);                                 // mov [DS + rax], r8d
    op1(e, 2, 0x83, 0, &si); b1(e, 4);                       // add dword [esi], 4
    op1(e, 2, 0x83, 0, &di); b1(e, 4);                       // add dword [edi], 4
    b1(e, 0xE9); b4(e, 0);                                   // jmp past the call-out
    uint32_t over = pos(e) - 4;
    for (int k = 0; k < x->nwin; k++) patch32(e, x->win[k].at, pos(e));
    x->nwin = 0;
    callout_to(x, next, how, jit16_movs);
    patch32(e, over, pos(e));
    return 1;
}

// The instruction at `p` (prefixes, then opcode `op`) handed to the interpreter -- a MOVS to
// jit16_movs(), which copies it in one piece when it can, and IN and OUT to jit16_port(), which does
// the port's access, each with its shape decoded here.
static void callout(struct jx *x, uint32_t next, int op, const uint8_t *p, uint32_t n) {
    owe_flush(x);                                            // movsd()'s two paths alike
    x->owed[x->insn] = x->owe;
    if ((op >= 0xE4 && op <= 0xE7) || (op >= 0xEC && op <= 0xEF)) {
        uint32_t k = 0;
        int o32 = !x->b16;
        for (; k < n && p[k] != op; k++)
            if (p[k] == 0x66) o32 = x->b16;                  // one 66 or several: the other size
        uint32_t how = (uint32_t)op << 24 | (uint32_t)(op & 1 ? 1 + o32 : 0) << 16 |
                       (op & 2 ? JIT_PORT_OUT : 0) | (op & 8 ? JIT_PORT_DX : (k + 1 < n ? p[k + 1] : 0));
        callout_to(x, next, how, jit16_port);
        return;
    }
    if (op != 0xA4 && op != 0xA5) { callout_to(x, next, (uint32_t)op, jit16_callout); return; }
    int o32 = !x->b16, a32 = !x->b16, rep = 0, seg = S_DS;
    for (uint32_t k = 0; k < n && p[k] != op; k++) {
        // dispatch-ok: the prefixes, a set the 386 fixed in 1985.
        switch (p[k]) {
        case 0x66: o32 = x->b16; break;
        case 0x67: a32 = x->b16; break;
        case 0xF2: case 0xF3: rep = 1; break;
        case 0x26: seg = S_ES; break;
        case 0x2E: seg = S_CS; break;
        case 0x36: seg = S_SS; break;
        case 0x3E: seg = S_DS; break;
        case 0x64: seg = S_FS; break;
        case 0x65: seg = S_GS; break;
        }
    }
    int w = op == 0xA5 ? 1 + o32 : 0;
    uint32_t how = (uint32_t)(w | a32 << 2 | rep << 3 | seg << 4);
    if (how != (2u | 1u << 2 | (uint32_t)S_DS << 4) || !movsd(x, next, how)) callout_to(x, next, how, jit16_movs);
}

// An indirect end (RET, JMP or CALL r/m) to r9d, `n` instructions done: straight into the block
// translated there when jit16_lookup() has one and the budget is not spent, else to the dispatcher.
// The lookup may park the x87 (a DPMI host stub's BOP): a block's start never assumes it live.
static void exit_r9(struct jx *x, uint32_t n) {
    struct em *e = &x->e;
    struct loc l = { 0, OFF_IP, 0 };
    op1(e, 2, 0x89, R9, &l);                                // mov [ip], r9d
    struct lstub *s = stub(x, 0, 0, 0xFF);
    count(x, n);
    b1(e, 0x48); b1(e, 0x89); b1(e, 0xDF);                  // mov rdi, rbx
    b1(e, 0x44); b1(e, 0x89); b1(e, 0xCE);                  // mov esi, r9d
    b1(e, 0x4C); b1(e, 0x89); b1(e, 0xFA);                  // mov rdx, r15: the run's count
    b1(e, 0x48); b1(e, 0xB8); b8(e, (uint64_t)(uintptr_t)jit16_lookup);   // mov rax, jit16_lookup
    b1(e, 0xFF); b1(e, 0xD0);                               // call rax
    b1(e, 0x48); b1(e, 0x85); b1(e, 0xC0);                  // test rax, rax
    b1(e, 0x0F); b1(e, 0x84); b4(e, 0);                     // jz: nothing translated there
    to_stub(x, s);
    b1(e, 0xFF); b1(e, 0xE0);                               // jmp rax
}

// --- real mode (stage 6) --------------------------------------------------------------------

// lea r, [r * 16]: two LEAs, so the flags a load comes between stay pending. `r` is not RSP, RBP,
// R12 or R13, whose low bits mean a SIB or no base here.
static void times16(struct em *e, int r) {
    unsigned hi = r & 8 ? 1 : 0;
    if (hi) b1(e, 0x46);                                     // REX.R REX.X
    b1(e, 0x8D); b1(e, (uint8_t)(0x04 | (r & 7) << 3)); b1(e, (uint8_t)(0xC5 | (r & 7) << 3)); b4(e, 0);   // lea r, [r*8]
    if (hi) b1(e, 0x47);                                     // REX.R REX.X REX.B
    b1(e, 0x8D); b1(e, (uint8_t)(0x04 | (r & 7) << 3)); b1(e, (uint8_t)((r & 7) << 3 | (r & 7)));        // lea r, [r+r]
}

// REAL MODE'S SEGMENT LOAD of the paragraph in `r` (zero-extended; RCX, RDX, R9 or R10): the register
// and c->jseg as jseg_fill() makes them -- base the paragraph << 4 -- with no flags changed, and the
// interpreter's hidden descriptor dropped, to be made again from the new value (cpu16.c's seg_desc()). Its
// REACH is the limit the register keeps across real-mode loads (unreal mode), COMPILED IN: FFFFh's 64 KiB,
// which every paragraph has in an arena past 1 MiB + 64 KiB (x->rseg); a limit at or past the arena's
// end, the arena's rest; one between, which some paragraph's arena would cut, is never translated
// (x->rmixed). A change of limit flushes the blocks (jit16_real_limits()). `r` is clobbered.
static void real_sreg(struct jx *x, int s, int r) {
    struct em *e = &x->e;
    struct loc sr = { 0, OFF_SREG(s), 0 }, sel = { 0, OFF_JSEG_SEL(s), 0 }, k = { 0, OFF_JSEG(s), 0 },
               re = { 0, OFF_JSEG_REND(s), 0 }, we = { 0, OFF_JSEG_WEND(s), 0 }, sc = { 0, OFF_SEGC(s), 0 };
    static const uint8_t MOV_IMM = 0xC7;
    op1(e, 1, 0x89, r, &sr);                                 // mov [sreg], r16
    op1(e, 1, 0x89, r, &sel);                                // mov [jseg_sel], r16: c->jseg is current
    op_rm(e, 2, 1, &MOV_IMM, 1, 0, &sc); b4(e, 0);           // mov qword [segc], 0
    times16(e, r);
    op1(e, 2, 0x89, r, &k);                                  // mov [jseg.k], r32
    uint64_t reach = (uint64_t)x->c->rm[s].limit + 1;
    if (reach >= x->c->lin_size) {                           // the arena's rest: lin_size - k
        unsigned hi = r & 8 ? 1 : 0;
        if (hi) b1(e, 0x41);
        b1(e, 0xF7); b1(e, (uint8_t)(0xD0 | (r & 7)));       // not r32: -k-1
        if (hi) b1(e, 0x45);
        b1(e, 0x8D); b1(e, (uint8_t)(0x80 | (r & 7) << 3 | (r & 7)));   // lea r32, [r + lin_size + 1]
        if ((r & 7) == 4) b1(e, 0x24);                       // (r12's SIB; never passed, kept honest)
        b4(e, x->c->lin_size + 1);
        op1(e, 2, 0x89, r, &re);
        op1(e, 2, 0x89, r, &we);
        return;
    }
    op1(e, 2, 0xC7, 0, &re); b4(e, (uint32_t)reach);        // mov dword [jseg.rend], limit + 1
    op1(e, 2, 0xC7, 0, &we); b4(e, (uint32_t)reach);        // mov dword [jseg.wend], limit + 1
}

// FLAGS in `r` (a popped word, zero-extended) as real mode keeps one: cpu16_real_flags(), its V86
// IOPL read as the block runs. Clobbers the host's flags: the caller spilled.
static void real_flags(struct em *e, int r) {
    unsigned hi = r & 8 ? 1 : 0;
    if (hi) b1(e, 0x41);
    b1(e, 0x81); b1(e, (uint8_t)(0xE0 | (r & 7))); b4(e, 0x7FD5);   // and r, 7FD5h
    if (hi) b1(e, 0x41);
    b1(e, 0x83); b1(e, (uint8_t)(0xC8 | (r & 7))); b1(e, 2);        // or r, 2
    struct loc v86 = { 0, OFF_V86, 0 };
    op1(e, 0, 0x80, 7, &v86); b1(e, 0);                              // cmp byte [v86], 0
    b1(e, 0x74); b1(e, hi ? 7 : 6);                                  // je: IOPL as popped
    if (hi) b1(e, 0x41);
    b1(e, 0x81); b1(e, (uint8_t)(0xC8 | (r & 7))); b4(e, 0x3000);   // or r, 3000h: V86's IOPL 3
    struct loc f = gflags();
    op1(e, 1, 0x89, r, &f);                                          // mov [flags], r16
    flags_split(e, r);
}

// Leaves after this instruction for the interpreter, when the FLAGS in `r` set TF: it runs the next
// one and traps after it (cpu16.c run()). The new IP in r9d when `ip_r9`, else the next.
static void leave_if_tf(struct jx *x, int r, int ip_r9) {
    struct em *e = &x->e;
    unsigned hi = r & 8 ? 1 : 0;
    if (hi) b1(e, 0x41);
    b1(e, 0xF7); b1(e, (uint8_t)(0xC0 | (r & 7))); b4(e, F_TF);      // test r, TF
    b1(e, 0x74); b1(e, 0);                                           // jz past
    uint32_t jz = pos(e) - 1;
    mark_early(e);
    if (ip_r9) {
        struct loc l = { 0, OFF_IP, 0 };
        op1(e, 2, 0x89, R9, &l);                                     // mov [ip], r9d
        b1(e, 0xB8); b4(e, x->insn + 1);                             // mov eax, n
        b1(e, 0xE9); b4(e, x->epi - (pos(e) + 4));                   // jmp epilogue
    } else {
        exit_imm(x, x->next, x->insn + 1);
    }
    if (!e->bad) e->start[jz] = (uint8_t)(pos(e) - (jz + 1));
}

// The stack's top for a pop of `n` bytes at once (r8d = SP past them and `extra`, or ESP on a big SS),
// checked; eax its arena offset. A pop that would wrap SP inside it fails the reach test and is the
// interpreter's.
static int pop_n(struct jx *x, unsigned n, uint32_t extra) {
    struct em *e = &x->e;
    struct loc sp = greg(R_SP);
    spill(x);
    if (!x->b16) {
        op1(e, 2, 0x8B, RAX, &sp);                          // mov eax, [esp]
        b1(e, 0x44); b1(e, 0x8D); b1(e, 0x80); b4(e, n + extra);   // lea r8d, [rax + n + extra]
        return check(x, &x->ss, n, 0);
    }
    ss_kind(x);
    if (x->ssbig) op1(e, 2, 0x8B, RAX, &sp);                // mov eax, [esp]
    else op2(e, 2, 0x0F, 0xB7, RAX, &sp);                   // movzx eax, word [sp]
    b1(e, 0x44); b1(e, 0x8D); b1(e, 0x80); b4(e, n + extra); // lea r8d, [rax + n + extra]
    if (!x->ssbig) { b1(e, 0x45); b1(e, 0x0F); b1(e, 0xB7); b1(e, 0xC0); }   // movzx r8d, r8w
    return check16(x, S_SS, n, 0);
}

// [ss:sp + d] after a checked pop_n() or push_slot().
static struct loc stack_at(const struct jx *x, int d) { struct loc l = at_rax(x, S_SS); l.disp = d; return l; }

// A far transfer's end: CS from `cs_r` (a paragraph, zero-extended), IP in r9d -- into the block the
// jump cache holds for the new CS:IP, else to the dispatcher (exit_r9()). DS and SS stay current.
static void far_exit(struct jx *x, int cs_r) {
    real_sreg(x, S_CS, cs_r);
    exit_r9(x, x->insn + 1);
}

// w16's own protected mode's far transfer (pm_far_op()), into the block the jump cache holds for the
// new CS:IP, else to the dispatcher. RETF, and far CALL and JMP, of a 16-bit operand do their stack
// work here and leave CS's load to jit16_far_to() (sel in esi, off in edx, the new (E)SP in ecx),
// before the instruction if it refuses; the rest -- IRET and INT n, which change FLAGS, and the 66
// forms -- are the interpreter's from inside the block (jit16_far()). THE PROGRAM'S OWN PROTECTED MODE
// does the same for 16-bit code's direct CALL and JMP and RETF (n), CS's load through its tables and the
// block after it in one call (jit16_gpm_far_to(), THE FAR SITE); one that refuses -- a gate, another ring,
// a fault -- goes on in the block through jit16_gpm_far(), the interpreter's transfer without its
// decoding. Its other far transfers, and any from 32-bit code, are jit16_far()'s.
static int pm_far(struct jx *x, const struct jop *o) {
    struct em *e = &x->e;
    struct loc l = { 0, OFF_IP, 0 };
    int op = o->op, call = op == 0x9A || (op == 0xFF && o->reg == 3);
    int gpm = x->c->gpm;                                     // the program's own: its common four, 16-bit
    if (!o->o16 || op == 0xCF || op == 0xCC || op == 0xCD || (gpm && (op == 0xFF || !x->b16))) {
        callout_to(x, x->next, 0, jit16_far);
    } else {
        if (op == 0xCA || op == 0xCB) {
            uint32_t args = op == 0xCA ? o->imm & 0xFFFF : 0;     // RETF n's
            if (!pop_n(x, 4, args)) return 0;
            struct loc ip = stack_at(x, 0), cs = stack_at(x, 2);
            op2(e, 2, 0x0F, 0xB7, RDX, &ip);                 // movzx edx, word [ss:sp]: IP
            op2(e, 2, 0x0F, 0xB7, RSI, &cs);                 // movzx esi, word [ss:sp+2]: CS
        } else if (op == 0xFF) {
            struct loc m;
            if (!mem_operand(x, o, 4, 0, &m)) return 0;
            op2(e, 2, 0x0F, 0xB7, R9, &m);                   // movzx r9d, word [m]: IP
            m.disp += 2;
            op2(e, 2, 0x0F, 0xB7, R10, &m);                  // movzx r10d, word [m+2]: CS
        } else {
            spill(x);
        }
        if (call) {
            if (!push_slot(x, 4)) return 0;
            struct loc ip = stack_at(x, 0), cs = stack_at(x, 2);
            op1(e, 1, 0xC7, 0, &ip); immw(e, 1, x->next);
            op1(e, 1, 0xC7, 0, &cs); immw(e, 1, x->c->sreg[S_CS]);
        }
        if (op == 0xFF) {
            b1(e, 0x44); b1(e, 0x89); b1(e, 0xCA);           // mov edx, r9d
            b1(e, 0x44); b1(e, 0x89); b1(e, 0xD6);           // mov esi, r10d
        } else if (op == 0x9A || op == 0xEA) {
            b1(e, 0xBE); b4(e, o->sel);                      // mov esi, CS
            b1(e, 0xBA); b4(e, o->imm & 0xFFFF);             // mov edx, IP
        }
        struct loc sp = greg(R_SP);
        if (call || op == 0xCA || op == 0xCB) { b1(e, 0x44); b1(e, 0x89); b1(e, 0xC1); }   // mov ecx, r8d: SP
        else op1(e, 2, 0x8B, RCX, &sp);                      // mov ecx, [esp]: a JMP's, as it is
        b1(e, 0x48); b1(e, 0x89); b1(e, 0xDF);               // mov rdi, rbx
        if (gpm) {
            // The transfer and the block after it in one call (jit16_gpm_far_to(), THE FAR SITE): the
            // run's count with this instruction, as exit_r9()'s budget counts it, and the block's site.
            uint32_t n = x->insn + 1;
            x->b->far.ret = op == 0xCA || op == 0xCB;
            b1(e, 0x4D); b1(e, 0x8D); b1(e, 0x87); b4(e, n);   // lea r8, [r15 + n]
            b1(e, 0x49); b1(e, 0xB9); b8(e, (uint64_t)(uintptr_t)&x->b->far);   // mov r9, site
            b1(e, 0x48); b1(e, 0xB8); b8(e, (uint64_t)(uintptr_t)jit16_gpm_far_to);   // mov rax, jit16_gpm_far_to
            b1(e, 0xFF); b1(e, 0xD0);                        // call rax
            b1(e, 0x48); b1(e, 0x85); b1(e, 0xC0);           // test rax, rax
            b1(e, 0x0F); b1(e, 0x84); b4(e, 0);              // jz: refused
            uint32_t refused = pos(e) - 4;
            struct lstub *s = stub(x, 0, 0, 0xFF);
            b1(e, 0x49); b1(e, 0x81); b1(e, 0xC7); b4(e, n); // add r15, n
            b1(e, 0x48); b1(e, 0x83); b1(e, 0xF8); b1(e, 1); // cmp rax, JIT_FAR_LEAVE
            b1(e, 0x0F); b1(e, 0x84); b4(e, 0);              // je: to the dispatcher, CS:IP the target's
            to_stub(x, s);
            b1(e, 0xFF); b1(e, 0xE0);                        // jmp rax
            // Refused -- a gate, another ring, a fault to raise -- the whole transfer without decoding,
            // in the block: SP stands, a CALL's pushes went only below it.
            patch32(e, refused, pos(e));
            uint32_t how = (uint32_t)op | (op == 0xCA ? (o->imm & 0xFFFF) << 8 : 0);
            callout_emit(x, x->next, how, 1, (uint32_t)o->sel << 16 | (o->imm & 0xFFFF),
                         (const void *)jit16_gpm_far);
        } else {
            b1(e, 0x48); b1(e, 0xB8); b8(e, (uint64_t)(uintptr_t)jit16_far_to);   // mov rax, jit16_far_to
            b1(e, 0xFF); b1(e, 0xD0);                        // call rax
            b1(e, 0x85); b1(e, 0xC0);                        // test eax, eax
            jcc32(x, 0x4);                                   // jz: the interpreter's, nothing changed
        }
    }
    op1(e, 2, 0x8B, R9, &l);                                 // mov r9d, [ip]
    exit_r9(x, x->insn + 1);
    return 2;
}

// w16's own protected mode's segment load (pm_sreg_op()), the selector in edx and what else it writes in
// ecx -- the new SP of a POP (r8d too), the offset of an LES. A 16-bit block whose register already holds
// that selector, still usable (c->jseg's reach, made again whenever a descriptor changed), changes
// nothing but the rest, inline: LES reloads one selector over and over. Otherwise jit16_sreg() loads it,
// as QEMU's helper_load_seg() and DOSBox's CPU_SetSegGeneral() do, or refuses one that faults and the
// block leaves before the instruction, nothing changed.
static int pm_sreg(struct jx *x, const struct jop *o) {
    struct em *e = &x->e;
    struct loc l;
    int op = o->op, s, after = JIT_SREG_MOV, r = 0;
    spill(x);                                                // the helper's call clobbers the host's flags
    if (op == 0x8E) {                                        // MOV sreg, r/m16
        s = o->reg;
        if (!rm_operand(x, o, 1, 0, &l)) return 0;
        op2(e, 2, 0x0F, 0xB7, RDX, &l);                      // movzx edx, word [r/m]
    } else if (op == 0xC4 || op == 0xC5 || op >= 0x1B2) {   // LES LDS LSS LFS LGS: offset, then selector
        s = op == 0xC4 ? S_ES : op == 0xC5 ? S_DS : op == 0x1B2 ? S_SS : op == 0x1B4 ? S_FS : S_GS;
        int w = o->o16 ? 1 : 2;
        if (!mem_operand(x, o, w == 1 ? 4 : 6, 0, &l)) return 0;
        if (w == 1) op2(e, 2, 0x0F, 0xB7, RCX, &l);          // movzx ecx, word [m]
        else op1(e, 2, 0x8B, RCX, &l);                       // mov ecx, [m]
        struct loc hi = l;
        hi.disp += w == 1 ? 2 : 4;
        op2(e, 2, 0x0F, 0xB7, RDX, &hi);                     // movzx edx, word [m + 2|4]
        after = w == 1 ? JIT_SREG_R16 : JIT_SREG_R32;
        r = o->reg;
    } else {                                                 // POP sreg
        s = op == 0x1A1 ? S_FS : op == 0x1A9 ? S_GS : op >> 3;
        if (!pop_slot(x, 0, 0, x->b16 ? 2 : 4)) return 0;    // r9d: the selector, r8d: the new SP
        b1(e, 0x44); b1(e, 0x89); b1(e, 0xCA);               // mov edx, r9d
        b1(e, 0x44); b1(e, 0x89); b1(e, 0xC1);               // mov ecx, r8d
        after = x->b16 && !x->ssbig ? JIT_SREG_SP16 : JIT_SREG_SP32;
    }
    uint32_t slow = 0, done = 0;
    if (x->b16 && !x->c->gpm) {                              // the program's own tables are read at every load
        struct loc sel = { 0, OFF_JSEG_SEL(s), 0 }, reach = { 0, s == S_SS ? OFF_JSEG_WEND(s) : OFF_JSEG_REND(s), 0 };
        op1(e, 1, 0x39, RDX, &sel);                          // cmp [jseg_sel], dx
        b1(e, 0x0F); b1(e, 0x85); b4(e, 0);                  // jne: another selector
        slow = pos(e) - 4;
        op1(e, 2, 0x83, 7, &reach); b1(e, 0);                // cmp dword [jseg.rend|wend], 0: SS must be writable
        b1(e, 0x0F); b1(e, 0x84); b4(e, 0);                  // je: no longer usable, the helper decides
        uint32_t slow2 = pos(e) - 4;
        if (after == JIT_SREG_R16 || after == JIT_SREG_R32) {
            struct loc rl = greg(r);
            op1(e, after == JIT_SREG_R16 ? 1 : 2, 0x89, RCX, &rl);   // the offset
        } else if (after != JIT_SREG_MOV) {
            set_esp_r8(x);
        }
        b1(e, 0xE9); b4(e, 0);                               // jmp done
        done = pos(e) - 4;
        patch32(e, slow, pos(e));
        patch32(e, slow2, pos(e));
    }
    struct loc at = { 0, OFF_IP, 0 };
    op1(e, 2, 0xC7, 0, &at); b4(e, x->ip);                   // mov dword [ip], this instruction: a refusal's
    b1(e, 0x48); b1(e, 0x89); b1(e, 0xDF);                   // mov rdi, rbx
    b1(e, 0xBE); b4(e, (uint32_t)(s | after << 4 | r << 8) | (x->b16 ? 0 : JIT_SREG_BLOCK32));   // mov esi, how
    b1(e, 0x41); b1(e, 0xB8); b4(e, x->next);                // mov r8d, next
    b1(e, 0x48); b1(e, 0xB8); b8(e, (uint64_t)(uintptr_t)jit16_sreg);   // mov rax, jit16_sreg
    b1(e, 0xFF); b1(e, 0xD0);                                // call rax
    if (!x->b16 && x->c->gpm && (s == S_DS || s == S_SS)) {
        b1(e, 0x83); b1(e, 0xF8); b1(e, 3);                  // cmp eax, 3: on through the jump cache
        b1(e, 0x0F); b1(e, 0x85); b4(e, 0);                  // jne
        uint32_t other = pos(e) - 4;
        op1(e, 2, 0x8B, R9, &at);                            // mov r9d, [ip]: next
        exit_r9(x, x->insn + 1);
        patch32(e, other, pos(e));
    }
    leave_on_status(x);
    if (done) patch32(e, done, pos(e));
    return 1;
}

// w16's own protected mode's CLI, STI and POPF (pm_flags_op()): FLAGS as cpu16.c's fmask() keeps them
// there, no IOPL or NT.
static int pm_flags(struct jx *x, const struct jop *o) {
    struct em *e = &x->e;
    if (o->op != 0x9D) {
        spill(x);
        struct loc f = gflags();
        op1(e, 1, 0x81, o->op == 0xFA ? 4 : 1, &f);         // and / or word [flags]
        immw(e, 1, o->op == 0xFA ? (uint16_t)~F_IF : F_IF);
        return 1;
    }
    if (x->c->gpm) {
        if (!pop_slot(x, 0, 0, o->o16 ? 2 : 4)) return 0;
        set_esp_r8(x);
        b1(e, 0x48); b1(e, 0x89); b1(e, 0xDF);               // mov rdi, rbx
        b1(e, 0x44); b1(e, 0x89); b1(e, 0xCE);               // mov esi, r9d
        b1(e, 0xBA); b4(e, !o->o16);                         // mov edx, o32
        b1(e, 0x48); b1(e, 0xB8); b8(e, (uint64_t)(uintptr_t)jit16_popf);   // mov rax, jit16_popf
        b1(e, 0xFF); b1(e, 0xD0);                            // call rax
        struct loc f = gflags();
        op2(e, 2, 0x0F, 0xB7, R9, &f);                       // movzx r9d, word [flags]
        flags_split(e, R9);
        leave_if_tf(x, R9, 0);
        return 1;
    }
    if (!pop_slot(x, 0, 0, 2)) return 0;
    set_esp_r8(x);
    b1(e, 0x41); b1(e, 0x81); b1(e, 0xE1); b4(e, 0x0FD5);    // and r9d, 0FD5h
    b1(e, 0x41); b1(e, 0x83); b1(e, 0xC9); b1(e, 2);         // or r9d, 2
    struct loc f = gflags();
    op1(e, 1, 0x89, R9, &f);                                 // mov [flags], r9w
    flags_split(e, R9);
    leave_if_tf(x, R9, 0);
    return 1;
}

// THE x87 AS ITSELF on the host's FPU, which holds the program's state from the first one on
// (cpu16_x87_enter(), called when a call-out or the dispatcher may have parked it). A waiting
// instruction leaves the block first while an exception is pending -- the interpreter raises
// INT 75h, and the host never traps (cpu16_x87.c). The instruction and operand pointers a 387
// keeps are stored after the checks, so an instruction left to the interpreter leaves them alone.
static void fpu_enter(struct jx *x) {
    struct em *e = &x->e;
    struct loc live = { 0, OFF_X87(live), 0 };
    op1(e, 0, 0x80, 7, &live); b1(e, 0);                     // cmp byte [x87.live], 0
    b1(e, 0x75); b1(e, 15);                                  // jne: on the host's FPU already
    b1(e, 0x48); b1(e, 0x89); b1(e, 0xDF);                   // mov rdi, rbx
    b1(e, 0x48); b1(e, 0xB8); b8(e, (uint64_t)(uintptr_t)cpu16_x87_enter);   // mov rax, cpu16_x87_enter
    b1(e, 0xFF); b1(e, 0xD0);                                // call rax
    x->fpu_live = 1;
}

static int x87(struct jx *x, const struct jop *o) {
    struct em *e = &x->e;
    uint8_t m = (uint8_t)(o->mod << 6 | o->reg << 3 | o->rm);
    int fnstsw_ax = o->op == 0xDF && m == 0xE0, write = 0, control = 1, len = 0;
    if (o->op != 0x9B && !fnstsw_ax) len = cpu16_x87_native((uint8_t)o->op, m, &write, &control);
    if (len < 0) return 0;
    spill(x);
    if (o->op == 0x9B && !x->traps) return 1;
    if (!x->fpu_live) fpu_enter(x);
    if (x->traps && (o->op == 0x9B || (!fnstsw_ax && cpu16_x87_waits((uint8_t)o->op, m)))) {
        b1(e, 0xDF); b1(e, 0xE0);                            // fnstsw ax
        b1(e, 0xA8); b1(e, 0x80);                            // test al, ES
        jcc32(x, 0x5);                                       // jnz: INT 75h is the interpreter's
    }
    if (o->op == 0x9B) return 1;
    if (fnstsw_ax) {
        struct loc ax = greg(R_AX);
        b1(e, 0xDF); b1(e, 0xE0);                            // fnstsw ax
        op1(e, 1, 0x89, RAX, &ax);                           // mov [AX], ax
        return 1;
    }
    // A 32-bit block stores the pointers once a run of x87
    // code; any other after each instruction.
    int owes = !x->b16;
    if (o->mod != 3) {
        if (!owes) owe_flush(x);                             // r10 and r11 are this one's
        int dr = owes ? dp_reg(&x->owe) : R10;
        ea(x, o);
        b1(e, 0x41); b1(e, 0x89); b1(e, 0xC0 | (dr & 7));    // mov r10d|r11d, eax: the offset, for FDP
        if (!check_at(x, o->seg, (unsigned)len, write)) return 0;
        struct loc l = at_rax(x, o->seg);
        if (o->op == 0xD9 && o->reg == 5 && !x->traps) {     // FLDCW: one that unmasks an exception is the
            op2(e, 2, 0x0F, 0xB6, RCX, &l);                  // interpreter's (cpu16_x87.c's note_cw())
            b1(e, 0xF6); b1(e, 0xD1);                        // movzx ecx, byte [m]; not cl
            b1(e, 0xF6); b1(e, 0xC1); b1(e, 0x3F);           // test cl, 3Fh
            jcc32(x, 0x5);                                   // jnz
        }
        op1(e, 2, (uint8_t)o->op, o->reg, &l);               // ESC /reg [base + rax]
        if (!control && owes) {
            x->owe.dp = 1;
            x->owe.reg = (uint8_t)dr;
            x->owe.seg = (uint8_t)o->seg;
        } else if (!control) {
            struct loc dp = { 0, OFF_X87(fdp), 0 }, ds = { 0, OFF_X87(fds), 0 }, sr = { 0, OFF_SREG(o->seg), 0 };
            op1(e, 2, 0x89, dr, &dp);                        // mov [x87.fdp], r10d
            op2(e, 2, 0x0F, 0xB7, R11, &sr);                 // movzx r11d, word [sreg]
            op1(e, 1, 0x89, R11, &ds);                       // mov [x87.fds], r11w
        }
    } else {
        b1(e, (uint8_t)o->op); b1(e, m);                     // ESC st(i)
    }
    if (!control) {
        x->owe.ip = 1;
        x->owe.fip = x->ip;
        x->owe.csop = (uint32_t)x->c->sreg[S_CS] | (uint32_t)((o->op & 7) << 8 | m) << 16;
        if (!owes) owe_flush(x);
    }
    return 1;
}

// The count in ecx: CL's, or a rewritten immediate's as the block runs (o->imm_p).
static void count_ecx(struct jx *x, const struct jop *o) {
    if (o->imm_p) { field_load(&x->e, RCX, o->imm_p, 1, 0); return; }
    struct loc cl = greg8(R_CX);
    op2(&x->e, 2, 0x0F, 0xB6, RCX, &cl);                     // movzx ecx, byte [cl]
}

// A shift or rotate (`sub`, ModRM's reg) of `l` by a count known only as it runs: one of 0 changes
// nothing, flags included.
static int shift_by(struct jx *x, const struct jop *o, int w, int sub, const struct loc *l) {
    struct em *e = &x->e;
    spill(x);
    count_ecx(x, o);
    b1(e, 0xF6); b1(e, 0xC1); b1(e, 0x1F);                   // test cl, 31
    b1(e, 0x74); b1(e, 0);                                   // jz past
    uint32_t jz = pos(e) - 1;
    if (sub == 2 || sub == 3) load_cf(e);
    op1(e, w, w ? 0xD3 : 0xD2, sub, l);
    flags_store(e, sub <= 3 ? (F_CF | F_OF) : ALL6);          // the result's flags, written back now
    if (!e->bad) e->start[jz] = (uint8_t)(pos(e) - (jz + 1));
    x->pend = 0;
    x->valid = 0;
    return 1;
}

// SHLD or SHRD (`op`, the by-CL form: 0x1A5 or 0x1AD) of `l` by a count known only as it runs: one
// of 0 changes nothing; a word's past 16 is undefined on a 386, the interpreter's.
static int shld_by(struct jx *x, const struct jop *o, int w, int op, const struct loc *l) {
    struct em *e = &x->e;
    spill(x);
    struct loc rl = greg(o->reg);
    count_ecx(x, o);
    b1(e, 0x83); b1(e, 0xE1); b1(e, 0x1F);                   // and ecx, 31
    b1(e, 0x74); b1(e, 0);                                   // jz past
    uint32_t jz = pos(e) - 1;
    if (w == 1) { b1(e, 0x83); b1(e, 0xF9); b1(e, 16); jcc32(x, 0x7); }   // cmp ecx, 16; ja: the interpreter's
    op1(e, w, 0x8B, RDX, &rl);
    op2(e, w, 0x0F, (uint8_t)op, RDX, l);
    flags_store(e, ALL6);                                     // the result's flags, written back now
    uint32_t d = pos(e) - (jz + 1);
    if (d > 127) return 0;
    if (!e->bad) e->start[jz] = (uint8_t)d;
    x->pend = 0;
    x->valid = 0;
    return 1;
}

// Translates one instruction. 1: done, go on; 2: done, and the block ended with it; 0: cannot.
static int insn(struct jx *x, const struct jop *o) {
    struct em *e = &x->e;
    int op = o->op;
    struct loc l, rl;

    if ((op >= 0xD8 && op <= 0xDF) || op == 0x9B) return x87(x, o);
    if (pm_far_op(x, o)) return pm_far(x, o);
    if (pm_sreg_op(x, o)) return pm_sreg(x, o);
    if (pm_flags_op(x, o)) return pm_flags(x, o);

    if (op < 0x40 && (op & 7) < 6) {                        // ADD OR ADC SBB AND SUB XOR CMP
        int alu = op >> 3, w = size_of(o, op & 1), wr = alu != 7;
        uint16_t reads = (alu == 2 || alu == 3) ? F_CF : 0;
        switch (op & 7) {
        case 0: case 1:                                      // r/m op= reg
            if (!rm_operand(x, o, w, wr, &l)) return 0;
            rl = gwreg(o->reg, w);
            op1(e, w, w ? 0x8B : 0x8A, RCX, &rl);
            if (reads) need_cf(x);
            op1(e, w, (uint8_t)(alu << 3 | (w ? 1 : 0)), RCX, &l);
            break;
        case 2: case 3:                                      // reg op= r/m
            if (!rm_operand(x, o, w, 0, &l)) return 0;
            op1(e, w, w ? 0x8B : 0x8A, RCX, &l);
            rl = gwreg(o->reg, w);
            if (reads) need_cf(x);
            op1(e, w, (uint8_t)(alu << 3 | (w ? 1 : 0)), RCX, &rl);
            break;
        default:                                             // AL/AX/EAX op= imm
            rl = gwreg(R_AX, w);
            if (o->imm_p) field_load(e, RDX, o->imm_p, o->imm_n, 0);
            if (reads) need_cf(x);
            if (o->imm_p) { op1(e, w, (uint8_t)(alu << 3 | (w ? 1 : 0)), RDX, &rl); break; }   // op r/m, edx
            op1(e, w, w ? 0x81 : 0x80, alu, &rl);
            immw(e, w, o->imm);
            break;
        }
        produce(x, ALL6);
        return 1;
    }
    if (op >= 0x40 && op <= 0x4F) {                         // INC, DEC r
        int w = size_of(o, 1);
        l = greg(op & 7);
        need_cf(x);
        op1(e, w, 0xFF, op >= 0x48, &l);
        produce(x, ALL6);
        return 1;
    }
    if (op >= 0x50 && op <= 0x57) {                         // PUSH r
        int w = size_of(o, 1);
        struct loc r = greg(op & 7);
        op1(e, 2, 0x8B, R9, &r);                            // the old ESP, for PUSH ESP
        if (!push_slot(x, w == 1 ? 2 : 4)) return 0;
        struct loc s = at_rax(x, S_SS);
        op1(e, w, 0x89, R9, &s);
        set_esp_r8(x);
        return 1;
    }
    if (op >= 0x58 && op <= 0x5F) {                         // POP r
        int w = size_of(o, 1);
        if (!pop_slot(x, 0, 0, w == 1 ? 2 : 4)) return 0;
        set_esp_r8(x);
        struct loc r = greg(op & 7);                         // after ESP: POP ESP loads the value
        op1(e, w, 0x89, R9, &r);
        return 1;
    }
    if (op >= 0x70 && op <= 0x7F) {                         // Jcc rel8
        uint32_t t = x->b16 ? target(x, o) : x->next + o->imm;
        if (t > x->cs_limit) return 0;
        two_way(x, op & 15, t, x->next);
        return 2;
    }
    if (op >= 0x180 && op <= 0x18F) {                       // Jcc rel32 (rel16)
        uint32_t t = target(x, o);
        if (t > x->cs_limit) return 0;
        two_way(x, op & 15, t, x->next);
        return 2;
    }
    if (op >= 0x190 && op <= 0x19F) {                       // SETcc r8
        if (cc_reads(op & 15) & ~x->valid) load_flags(x);
        l = greg8(o->rm);
        op2(e, 0, 0x0F, (uint8_t)(0x90 | (op & 15)), 0, &l);
        return 1;
    }
    if (op >= 0xB0 && op <= 0xBF) {                         // MOV r, imm
        int w = op <= 0xB7 ? 0 : size_of(o, 1);
        l = w ? greg(op & 7) : greg8(op & 7);
        if (o->imm_p) { field_load(e, RDX, o->imm_p, o->imm_n, 0); op1(e, w, w ? 0x89 : 0x88, RDX, &l); return 1; }
        op1(e, w, w ? 0xC7 : 0xC6, 0, &l);
        immw(e, w, o->imm);
        return 1;
    }
    if (op >= 0x91 && op <= 0x97) {                         // XCHG eAX, r
        int w = size_of(o, 1);
        struct loc a = greg(R_AX), r = greg(op & 7);
        op1(e, w, 0x8B, RCX, &a);
        op1(e, w, 0x8B, RDX, &r);
        op1(e, w, 0x89, RDX, &a);
        op1(e, w, 0x89, RCX, &r);
        return 1;
    }

    // dispatch-ok: one case per x86 opcode the translator takes, a set the 386 fixed in 1985.
    switch (op) {
    case 0x90: return 1;
    case 0x60: case 0x61: {                                  // PUSHA, POPA (PUSHAD, POPAD)
        // All eight in one checked slot, DI lowest and AX highest: a stack that cannot hold them all
        // leaves the block before any is written, for the interpreter's #SS. PUSHA stores SP as it was
        // (set_esp_r8() comes after); POPA skips SP's slot.
        int w = o->o16 ? 1 : 2;
        unsigned n = w == 1 ? 2 : 4;
        if (!(op == 0x60 ? push_slot(x, 8 * n) : pop_n(x, 8 * n, 0))) return 0;
        for (int r = 0; r < 8; r++) {
            struct loc g = greg(r), s = stack_at(x, (int)(n * (7 - (unsigned)r)));
            if (op == 0x60) { op1(e, w, 0x8B, RCX, &g); op1(e, w, 0x89, RCX, &s); }
            else if (r != R_SP) { op1(e, w, 0x8B, RCX, &s); op1(e, w, 0x89, RCX, &g); }
        }
        set_esp_r8(x);
        return 1;
    }
    case 0xA0: case 0xA1: case 0xA2: case 0xA3: {            // MOV AL/eAX to and from moffs32
        int w = size_of(o, op & 1), store = op >= 0xA2;
        if (!mem_operand(x, o, w == 2 ? 4 : w ? 2 : 1, store, &l)) return 0;
        rl = gwreg(R_AX, w);
        if (store) { op1(e, w, w ? 0x8B : 0x8A, RCX, &rl); op1(e, w, w ? 0x89 : 0x88, RCX, &l); }
        else { op1(e, w, w ? 0x8B : 0x8A, RCX, &l); op1(e, w, w ? 0x89 : 0x88, RCX, &rl); }
        return 1;
    }
    case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x1A0: case 0x1A8: {   // PUSH sreg: zeros above it (cpu16.c's push_sreg())
        int s = op == 0x1A0 ? S_FS : op == 0x1A8 ? S_GS : op >> 3;
        struct loc sr = { 0, OFF_SREG(s), 0 };
        op2(e, 2, 0x0F, 0xB7, R9, &sr);                      // movzx r9d, word [sreg]
        if (!push_slot(x, o->o16 ? 2 : 4)) return 0;
        struct loc st = at_rax(x, S_SS);
        op1(e, o->o16 ? 1 : 2, 0x89, R9, &st);               // mov [ss:esp], r9w|r9d
        set_esp_r8(x);
        return 1;
    }
    case 0x68: case 0x6A: {                                  // PUSH imm
        int w = size_of(o, 1);
        if (o->imm_p) field_load(e, R9, o->imm_p, o->imm_n, op == 0x6A);
        else { b1(e, 0x41); b1(e, 0xB9); b4(e, o->imm); }    // mov r9d, imm
        if (!push_slot(x, w == 1 ? 2 : 4)) return 0;
        struct loc s = at_rax(x, S_SS);
        op1(e, w, 0x89, R9, &s);
        set_esp_r8(x);
        return 1;
    }
    case 0x69: case 0x6B: {                                  // IMUL reg, r/m, imm
        int w = size_of(o, 1);
        if (!rm_operand(x, o, w, 0, &l)) return 0;
        op1(e, w, 0x8B, RCX, &l);
        rl = greg(o->reg);
        if (o->imm_p) {
            field_load(e, RDX, o->imm_p, o->imm_n, op == 0x6B);
            if (w == 1) b1(e, 0x66);
            b1(e, 0x0F); b1(e, 0xAF); b1(e, 0xCA);           // imul ecx, edx: CF and OF as the 3-operand form's
            op1(e, w, 0x89, RCX, &rl);
            produce(x, ALL6);
            return 1;
        }
        if (w == 1) b1(e, 0x66);
        if (op == 0x6B) { b1(e, 0x6B); b1(e, 0xC1); b1(e, o->imm); }
        else { b1(e, 0x69); b1(e, 0xC1); immw(e, w, o->imm); }
        op1(e, w, 0x89, RAX, &rl);
        produce(x, ALL6);
        return 1;
    }
    case 0x80: case 0x81: case 0x83: {                      // group 1: r/m op= imm
        int w = op == 0x80 ? 0 : size_of(o, 1), alu = o->reg;
        if (!rm_operand(x, o, w, alu != 7, &l)) return 0;
        if (o->imm_p) field_load(e, RDX, o->imm_p, o->imm_n, op == 0x83);
        if (alu == 2 || alu == 3) need_cf(x);
        if (o->imm_p) op1(e, w, (uint8_t)(alu << 3 | (w ? 1 : 0)), RDX, &l);   // op r/m, edx
        else if (op == 0x83 && w) { op1(e, w, 0x83, alu, &l); b1(e, o->imm); }
        else { op1(e, w, w ? 0x81 : 0x80, alu, &l); immw(e, w, o->imm); }
        produce(x, ALL6);
        return 1;
    }
    case 0x84: case 0x85: {                                  // TEST r/m, reg
        int w = size_of(o, op & 1);
        if (!rm_operand(x, o, w, 0, &l)) return 0;
        rl = gwreg(o->reg, w);
        op1(e, w, w ? 0x8B : 0x8A, RCX, &rl);
        op1(e, w, w ? 0x85 : 0x84, RCX, &l);
        produce(x, ALL6);
        return 1;
    }
    case 0xA8: case 0xA9: {                                  // TEST AL/eAX, imm
        int w = size_of(o, op & 1);
        l = gwreg(R_AX, w);
        if (o->imm_p) { field_load(e, RDX, o->imm_p, o->imm_n, 0); op1(e, w, w ? 0x85 : 0x84, RDX, &l); }
        else { op1(e, w, w ? 0xF7 : 0xF6, 0, &l); immw(e, w, o->imm); }
        produce(x, ALL6);
        return 1;
    }
    case 0x86: case 0x87: {                                  // XCHG r/m, reg
        int w = size_of(o, op & 1);
        if (!rm_operand(x, o, w, 1, &l)) return 0;
        rl = gwreg(o->reg, w);
        op1(e, w, w ? 0x8B : 0x8A, RDX, &l);
        op1(e, w, w ? 0x8B : 0x8A, RCX, &rl);
        op1(e, w, w ? 0x89 : 0x88, RCX, &l);
        op1(e, w, w ? 0x89 : 0x88, RDX, &rl);
        return 1;
    }
    case 0x88: case 0x89: {                                  // MOV r/m, reg
        int w = size_of(o, op & 1);
        if (!rm_operand(x, o, w, 1, &l)) return 0;
        rl = gwreg(o->reg, w);
        op1(e, w, w ? 0x8B : 0x8A, RCX, &rl);
        op1(e, w, w ? 0x89 : 0x88, RCX, &l);
        return 1;
    }
    case 0x8A: case 0x8B: {                                  // MOV reg, r/m
        int w = size_of(o, op & 1);
        if (!rm_operand(x, o, w, 0, &l)) return 0;
        op1(e, w, w ? 0x8B : 0x8A, RCX, &l);
        rl = gwreg(o->reg, w);
        op1(e, w, w ? 0x89 : 0x88, RCX, &rl);
        return 1;
    }
    case 0x8C: {                                             // MOV r/m, sreg: a register takes it zero-extended
        int w = o->mod == 3 ? size_of(o, 1) : 1;
        struct loc sr = { 0, OFF_SREG(o->reg), 0 };
        if (!rm_operand(x, o, w, 1, &l)) return 0;
        op2(e, 2, 0x0F, 0xB7, RCX, &sr);                     // movzx ecx, word [sreg]
        op1(e, w, 0x89, RCX, &l);
        return 1;
    }
    case 0x8D:                                               // LEA
        ea(x, o);
        rl = greg(o->reg);
        op1(e, size_of(o, 1), 0x89, RAX, &rl);
        return 1;
    case 0x9E: {                                             // SAHF: a 387 compare's flags, written back
        if (x->pend) {                                       // as they come; OF stays as it is
            uint16_t of = x->valid & F_OF;
            int all = (x->pend | x->valid) == ALL6;
            spill(x);
            if (all) x->valid = of;                          // (a store of all six changes no flag)
        }
        struct loc hi = gfl();
        hi.disp++;
        l = greg8(4);
        op2(e, 2, 0x0F, 0xB6, RAX, &l);                      // movzx eax, byte [AH]
        op1(e, 0, 0x88, RAX, &hi);                           // mov [jit_fl + 1], al
        b1(e, 0x88); b1(e, 0xC4);                            // mov ah, al
        b1(e, 0x9E);                                         // sahf
        x->valid |= ALL6 & ~F_OF;
        return 1;
    }
    case 0x98: {                                             // CWDE, CBW
        struct loc a = greg(R_AX), a8 = greg8(R_AX);
        if (o->o16) { op2(e, 1, 0x0F, 0xBE, RCX, &a8); op1(e, 1, 0x89, RCX, &a); }
        else { op2(e, 2, 0x0F, 0xBF, RCX, &a); op1(e, 2, 0x89, RCX, &a); }
        return 1;
    }
    case 0x99: {                                             // CDQ, CWD
        int w = size_of(o, 1);
        struct loc a = greg(R_AX), d = greg(R_DX);
        op1(e, w, 0x8B, RAX, &a);
        if (w == 1) b1(e, 0x66);
        b1(e, 0x99);
        op1(e, w, 0x89, RDX, &d);
        return 1;
    }
    case 0xC0: case 0xC1: case 0xD0: case 0xD1: {            // shifts and rotates by a constant
        int w = size_of(o, op & 1), sub = o->reg == 6 ? 4 : o->reg;
        if (o->imm_p) {                                      // ...rewritten: a count known as it runs
            if (!rm_operand(x, o, w, 1, &l)) return 0;
            return shift_by(x, o, w, sub, &l);
        }
        unsigned n = (op <= 0xC1 ? o->imm : 1) & 0x1F;
        if (!rm_operand(x, o, w, n != 0, &l)) return 0;
        if (!n) return 1;                                    // no change at all, flags included
        if (sub == 2 || sub == 3) need_cf(x);
        op1(e, w, w ? 0xC1 : 0xC0, sub, &l);
        b1(e, n);
        produce(x, sub <= 3 ? (F_CF | F_OF) : ALL6);
        return 1;
    }
    case 0xD2: case 0xD3: {                                  // ... by CL
        int w = size_of(o, op & 1), sub = o->reg == 6 ? 4 : o->reg;
        if (!rm_operand(x, o, w, 1, &l)) return 0;
        return shift_by(x, o, w, sub, &l);
    }
    case 0xC2: case 0xC3:                                    // RET, RET n
        if (!pop_slot(x, 0, op == 0xC2 ? (o->imm & 0xFFFF) : 0, x->b16 ? 2 : 4)) return 0;
        check_target(x);
        set_esp_r8(x);
        exit_r9(x, x->insn + 1);
        return 2;
    case 0xC6: case 0xC7: {                                  // MOV r/m, imm
        int w = size_of(o, op & 1);
        if (!rm_operand(x, o, w, 1, &l)) return 0;
        if (o->imm_p) { field_load(e, RDX, o->imm_p, o->imm_n, 0); op1(e, w, w ? 0x89 : 0x88, RDX, &l); return 1; }
        op1(e, w, w ? 0xC7 : 0xC6, 0, &l);
        immw(e, w, o->imm);
        return 1;
    }
    case 0xC9: {                                             // LEAVE: SP from BP, then BP popped
        int w = x->b16 ? size_of(o, 1) : 2;
        if (!pop_slot(x, 1, 0, w == 1 ? 2 : 4)) return 0;
        set_esp_r8(x);
        struct loc bp = greg(R_BP);
        op1(e, w, 0x89, R9, &bp);
        return 1;
    }
    case 0xE2: case 0xE3: {                                  // LOOP, JECXZ (16-bit: LOOP, JCXZ on CX)
        uint32_t t = target(x, o);
        if (t > x->cs_limit) return 0;
        struct loc cx = greg(R_CX);
        spill(x);
        if (x->b16) op2(e, 2, 0x0F, 0xB7, RCX, &cx);         // movzx ecx, word [cx]
        else op1(e, 2, 0x8B, RCX, &cx);                      // mov ecx, [ecx]
        if (op == 0xE2) {
            b1(e, 0x8D); b1(e, 0x49); b1(e, 0xFF);           // lea ecx, [rcx-1]: no flags
            op1(e, x->b16 ? 1 : 2, 0x89, RCX, &cx);
            if (x->b16) { b1(e, 0x0F); b1(e, 0xB7); b1(e, 0xC9); }   // movzx ecx, cx: CX alone is tested
        }
        b1(e, 0x67); b1(e, 0xE3); b1(e, 0);                  // jecxz
        uint32_t j = pos(e) - 1;
        // LOOP: ECX 0 falls through; JECXZ: ECX 0 branches.
        uint32_t first = op == 0xE2 ? t : x->next, second = op == 0xE2 ? x->next : t;
        branch(x, first, x->insn + 1);
        uint32_t d = pos(e) - (j + 1);
        if (d > 127) return 0;
        if (!e->bad) e->start[j] = (uint8_t)d;
        branch(x, second, x->insn + 1);
        return 2;
    }
    case 0xE8: {                                             // CALL rel32 (rel16)
        uint32_t t = target(x, o);
        if (t > x->cs_limit) return 0;
        if (!push_slot(x, x->b16 ? 2 : 4)) return 0;
        struct loc s = at_rax(x, S_SS);
        int w = x->b16 ? 1 : 2;
        op1(e, w, 0xC7, 0, &s); immw(e, w, x->next);
        set_esp_r8(x);
        branch(x, t, x->insn + 1);
        return 2;
    }
    case 0xE9: case 0xEB: {                                  // JMP rel
        uint32_t t = x->b16 ? target(x, o) : x->next + o->imm;
        if (t > x->cs_limit) return 0;
        spill(x);
        branch(x, t, x->insn + 1);
        return 2;
    }
    case 0xF5:                                               // CMC
        need_cf(x);
        b1(e, 0xF5);
        produce(x, F_CF);
        return 1;
    case 0xF8: b1(e, 0xF8); produce(x, F_CF); return 1;      // CLC
    case 0xF9: b1(e, 0xF9); produce(x, F_CF); return 1;      // STC
    case 0xFC: case 0xFD: {                                  // CLD, STD
        spill(x);
        struct loc f = gflags();
        op1(e, 1, 0x81, op == 0xFC ? 4 : 1, &f);
        immw(e, 1, op == 0xFC ? (uint16_t)~F_DF : F_DF);
        return 1;
    }
    case 0xF6: case 0xF7: {                                  // group 3
        int w = size_of(o, op & 1);
        int writes = o->reg == 2 || o->reg == 3;
        if (!rm_operand(x, o, w, writes, &l)) return 0;
        struct loc a = greg(R_AX), d = greg(R_DX);
        switch (o->reg) {
        case 0:                                              // TEST r/m, imm
            if (o->imm_p) { field_load(e, RDX, o->imm_p, o->imm_n, 0); op1(e, w, w ? 0x85 : 0x84, RDX, &l); }
            else { op1(e, w, w ? 0xF7 : 0xF6, 0, &l); immw(e, w, o->imm); }
            produce(x, ALL6);
            return 1;
        case 2: op1(e, w, w ? 0xF7 : 0xF6, 2, &l); return 1;
        case 3: op1(e, w, w ? 0xF7 : 0xF6, 3, &l); produce(x, ALL6); return 1;
        case 4: case 5:                                      // MUL, IMUL: eDX:eAX (AX) = eAX * r/m
            op1(e, w, w ? 0x8B : 0x8A, RCX, &l);
            if (w) op1(e, w, 0x8B, RAX, &a);
            else { struct loc al = greg8(R_AX); op1(e, 0, 0x8A, RAX, &al); }
            if (w == 1) b1(e, 0x66);
            b1(e, w ? 0xF7 : 0xF6); b1(e, o->reg == 4 ? 0xE1 : 0xE9);
            if (w) { op1(e, w, 0x89, RAX, &a); op1(e, w, 0x89, RDX, &d); }
            else op1(e, 1, 0x89, RAX, &a);
            produce(x, ALL6);
            return 1;
        case 6:                                              // DIV r/m32: a zero or a quotient past
            op1(e, 2, 0x8B, RCX, &l);                        // 32 bits is the interpreter's #DE
            spill(x);
            op1(e, 2, 0x8B, RAX, &a);
            op1(e, 2, 0x8B, RDX, &d);
            b1(e, 0x85); b1(e, 0xC9); jcc32(x, 0x4);         // test ecx, ecx; jz
            b1(e, 0x39); b1(e, 0xCA); jcc32(x, 0x3);         // cmp edx, ecx; jae
            b1(e, 0xF7); b1(e, 0xF1);                        // div ecx
            op1(e, 2, 0x89, RAX, &a);
            op1(e, 2, 0x89, RDX, &d);
            x->valid = 0;                                    // undefined, and the host's are not the guest's
            return 1;
        default: {                                           // IDIV r/m32, in 64 bits: the overflow is
            op1(e, 2, 0x8B, RCX, &l);                        // found, never raised
            spill(x);
            op1(e, 2, 0x8B, RAX, &a);
            op1(e, 2, 0x8B, RDX, &d);
            b1(e, 0x48); b1(e, 0xC1); b1(e, 0xE2); b1(e, 32); // shl rdx, 32
            b1(e, 0x48); b1(e, 0x09); b1(e, 0xD0);            // or rax, rdx: the signed dividend
            b1(e, 0x48); b1(e, 0x63); b1(e, 0xC9);            // movsxd rcx, ecx
            b1(e, 0x48); b1(e, 0x85); b1(e, 0xC9); jcc32(x, 0x4);   // test rcx, rcx; jz
            b1(e, 0x48); b1(e, 0x83); b1(e, 0xF9); b1(e, 0xFF);     // cmp rcx, -1
            b1(e, 0x75); b1(e, 0);                                  // jne: past the INT64_MIN test
            uint32_t jne = pos(e) - 1;
            b1(e, 0x48); b1(e, 0xBA); b8(e, 0x8000000000000000ULL); // mov rdx, INT64_MIN
            b1(e, 0x48); b1(e, 0x39); b1(e, 0xD0); jcc32(x, 0x4);   // cmp rax, rdx; je
            if (!e->bad) e->start[jne] = (uint8_t)(pos(e) - (jne + 1));
            b1(e, 0x48); b1(e, 0x99);                               // cqo
            b1(e, 0x48); b1(e, 0xF7); b1(e, 0xF9);                  // idiv rcx
            b1(e, 0x4C); b1(e, 0x63); b1(e, 0xC0);                  // movsxd r8, eax
            b1(e, 0x4C); b1(e, 0x39); b1(e, 0xC0); jcc32(x, 0x5);   // cmp rax, r8; jne: past 32 bits
            op1(e, 2, 0x89, RAX, &a);
            op1(e, 2, 0x89, RDX, &d);
            x->valid = 0;
            return 1;
        }
        }
    }
    case 0xFE: case 0xFF: {                                  // group 4/5
        int w = size_of(o, op & 1);
        if (o->reg <= 1) {
            if (!rm_operand(x, o, w, 1, &l)) return 0;
            need_cf(x);
            op1(e, w, w ? 0xFF : 0xFE, o->reg, &l);
            produce(x, ALL6);
            return 1;
        }
        if (o->reg == 3 || o->reg == 5) {                    // CALL, JMP m16:16: real mode's (supported16())
            if (!mem_operand(x, o, 4, 0, &l)) return 0;
            op2(e, 2, 0x0F, 0xB7, R9, &l);                   // movzx r9d, word [m]: IP
            struct loc hi = l;
            hi.disp = 2;
            op2(e, 2, 0x0F, 0xB7, R10, &hi);                 // movzx r10d, word [m+2]: CS
            if (o->reg == 3) {
                if (!push_slot(x, 4)) return 0;
                struct loc ip = stack_at(x, 0), cs = stack_at(x, 2);
                op1(e, 1, 0xC7, 0, &ip); immw(e, 1, x->next);
                op1(e, 1, 0xC7, 0, &cs); immw(e, 1, x->c->sreg[S_CS]);
                set_esp_r8(x);
            }
            far_exit(x, R10);
            return 2;
        }
        int ww = x->b16 ? w : 2;                             // a word in 16-bit code without 66
        if (!rm_operand(x, o, ww, 0, &l)) return 0;
        if (ww == 1) op2(e, 2, 0x0F, 0xB7, R9, &l);          // the target, or the word to push
        else op1(e, 2, 0x8B, R9, &l);                        // ...or the dword
        spill(x);                                            // a register operand spilled nothing yet
        if (o->reg == 4) {                                   // JMP r/m32 (r/m16)
            check_target(x);
            exit_r9(x, x->insn + 1);
            return 2;
        }
        if (o->reg == 2) check_target(x);
        if (!push_slot(x, ww == 1 ? 2 : 4)) return 0;
        struct loc s = at_rax(x, S_SS);
        if (o->reg == 6) { op1(e, ww, 0x89, R9, &s); set_esp_r8(x); return 1; }
        op1(e, ww, 0xC7, 0, &s); immw(e, ww, x->next);       // CALL r/m32 (r/m16)
        set_esp_r8(x);
        exit_r9(x, x->insn + 1);
        return 2;
    }
    case 0x8F: {                                             // POP r/m: the pop first, then the address (pop_rm_ok())
        int w = o->o16 ? 1 : 2;
        if (!pop_slot(x, 0, 0, w == 1 ? 2 : 4)) return 0;    // r9d: the value, r8d: the new SP
        if (!rm_operand(x, o, w, 1, &l)) return 0;           // (eax, ecx, edx: r8 and r9 kept)
        op1(e, w, 0x89, R9, &l);
        set_esp_r8(x);
        return 1;
    }
    case 0xC8: {                                             // ENTER n, 0: BP pushed, BP the frame, n more
        int w = o->o16 ? 1 : 2;
        struct loc bp = greg(R_BP);
        unsigned n = w == 1 ? 2 : 4;
        if (!push_slot(x, n)) return 0;                      // r8d: the new SP -- the frame -- eax its slot
        b1(e, 0x41); b1(e, 0x89); b1(e, 0xC1);               // mov r9d, eax: the slot, past the next check
        // The new SP checked before anything is stored: past SS's limit leaves for the interpreter's #SS.
        b1(e, 0x41); b1(e, 0x8D); b1(e, 0x80); b4(e, (uint32_t)-(int32_t)(o->imm & 0xFFFF));   // lea eax, [r8 - n]
        if (x->b16 && !x->ssbig) { b1(e, 0x0F); b1(e, 0xB7); b1(e, 0xC0); }                     // movzx eax, ax
        if (!check_at(x, S_SS, n, 1)) return 0;
        b1(e, 0x44); b1(e, 0x89); b1(e, 0xC8);               // mov eax, r9d
        op1(e, 2, 0x8B, RCX, &bp);                           // mov ecx, [ebp]
        struct loc s = at_rax(x, S_SS);
        op1(e, w, 0x89, RCX, &s);
        op1(e, w, 0x89, R8, &bp);                            // BP (EBP) = the frame
        b1(e, 0x45); b1(e, 0x8D); b1(e, 0x80); b4(e, (uint32_t)-(int32_t)(o->imm & 0xFFFF));   // lea r8d, [r8 - n]
        if (x->b16 && !x->ssbig) { b1(e, 0x45); b1(e, 0x0F); b1(e, 0xB7); b1(e, 0xC0); }        // movzx r8d, r8w
        set_esp_r8(x);
        return 1;
    }
    case 0x9C: {                                             // PUSHF(D): cpu16.c fmask()'s bits -- real mode's
                                                             // IOPL and NT too
        int n = x->b16 && o->o16 ? 2 : 4;
        spill(x);
        flags_word(e, R9);
        b1(e, 0x41); b1(e, 0x81); b1(e, 0xE1); b4(e, x->real || x->c->gpm ? 0x7FD5 : 0x0FD5);   // and r9d, fmask
        b1(e, 0x41); b1(e, 0x83); b1(e, 0xC9); b1(e, 2);     // or r9d, 2: the bit that always reads 1
        if (n == 4) {                                        // PUSHFD: a 486's AC (cpu16.h's ac), bit 18
            struct loc ac = { 0, OFF_AC, 0 };
            op2(e, 2, 0x0F, 0xB6, RCX, &ac);                 // movzx ecx, byte [ac]
            b1(e, 0xC1); b1(e, 0xE1); b1(e, 18);             // shl ecx, 18
            b1(e, 0x41); b1(e, 0x09); b1(e, 0xC9);           // or r9d, ecx
        }
        if (!push_slot(x, (unsigned)n)) return 0;
        struct loc s = at_rax(x, S_SS);
        op1(e, n == 2 ? 1 : 2, 0x89, R9, &s);
        set_esp_r8(x);
        return 1;
    }
    // --- real mode's own (supported16()): CS, DS, ES, SS, FS and GS are paragraphs ---
    case 0x07: case 0x17: case 0x1F: case 0x1A1: case 0x1A9: { // POP sreg
        int s = op == 0x1A1 ? S_FS : op == 0x1A9 ? S_GS : op >> 3;
        if (!pop_slot(x, 0, 0, 2)) return 0;
        set_esp_r8(x);
        real_sreg(x, s, R9);
        return 1;
    }
    case 0x8E:                                               // MOV sreg, r/m16
        if (!rm_operand(x, o, 1, 0, &l)) return 0;
        op2(e, 2, 0x0F, 0xB7, RCX, &l);                      // movzx ecx, word [r/m]
        real_sreg(x, o->reg, RCX);
        return 1;
    case 0xC4: case 0xC5: case 0x1B2: case 0x1B4: case 0x1B5: {   // LES LDS LSS LFS LGS: offset, then paragraph
        int s = op == 0xC4 ? S_ES : op == 0xC5 ? S_DS : op == 0x1B2 ? S_SS : op == 0x1B4 ? S_FS : S_GS;
        int w = o->o16 ? 1 : 2;
        if (!mem_operand(x, o, w == 1 ? 4 : 6, 0, &l)) return 0;
        if (w == 1) op2(e, 2, 0x0F, 0xB7, R9, &l);          // movzx r9d, word [m]
        else op1(e, 2, 0x8B, R9, &l);                        // mov r9d, [m]
        struct loc hi = l;
        hi.disp = w == 1 ? 2 : 4;
        op2(e, 2, 0x0F, 0xB7, RCX, &hi);                     // movzx ecx, word [m + 2|4]
        rl = greg(o->reg);
        op1(e, w, 0x89, R9, &rl);
        real_sreg(x, s, RCX);
        return 1;
    }
    case 0x9D: {                                             // POPF
        if (!pop_slot(x, 0, 0, 2)) return 0;
        set_esp_r8(x);
        real_flags(e, R9);
        leave_if_tf(x, R9, 0);
        return 1;
    }
    case 0xFA: case 0xFB: {                                  // CLI, STI
        spill(x);
        struct loc f = gflags();
        op1(e, 1, 0x81, op == 0xFA ? 4 : 1, &f);
        immw(e, 1, op == 0xFA ? (uint16_t)~F_IF : F_IF);
        return 1;
    }
    case 0x9A: case 0xEA:                                    // CALL, JMP ptr16:16
        if (op == 0x9A) {
            if (!push_slot(x, 4)) return 0;
            struct loc ip = stack_at(x, 0), cs = stack_at(x, 2);
            op1(e, 1, 0xC7, 0, &ip); immw(e, 1, x->next);
            op1(e, 1, 0xC7, 0, &cs); immw(e, 1, x->c->sreg[S_CS]);
            set_esp_r8(x);
        } else {
            spill(x);
        }
        b1(e, 0x41); b1(e, 0xB9); b4(e, o->imm & 0xFFFF);    // mov r9d, IP
        b1(e, 0xB9); b4(e, o->sel);                          // mov ecx, CS
        far_exit(x, RCX);
        return 2;
    case 0xCA: case 0xCB: {                                  // RETF, RETF n
        if (!pop_n(x, 4, op == 0xCA ? (o->imm & 0xFFFF) : 0)) return 0;
        struct loc ip = stack_at(x, 0), cs = stack_at(x, 2);
        op2(e, 2, 0x0F, 0xB7, R9, &ip);
        op2(e, 2, 0x0F, 0xB7, RCX, &cs);
        set_esp_r8(x);
        far_exit(x, RCX);
        return 2;
    }
    case 0xCF: {                                             // IRET: IP, CS, then FLAGS
        if (!pop_n(x, 6, 0)) return 0;
        struct loc ip = stack_at(x, 0), cs = stack_at(x, 2), f = stack_at(x, 4);
        op2(e, 2, 0x0F, 0xB7, R9, &ip);
        op2(e, 2, 0x0F, 0xB7, RCX, &cs);
        op2(e, 2, 0x0F, 0xB7, RDX, &f);
        set_esp_r8(x);
        real_flags(e, RDX);
        real_sreg(x, S_CS, RCX);
        leave_if_tf(x, RDX, 1);
        exit_r9(x, x->insn + 1);
        return 2;
    }
    case 0xCC: case 0xCD: {                                  // INT3, INT n: through the vector table at linear 0
        uint8_t n = op == 0xCC ? 3 : (uint8_t)o->imm;
        if (x->c->lin_origin) return 0;                      // the table at arena offset 0: DOS's arena
        if (!push_slot(x, 6)) return 0;
        b1(e, 0x49); b1(e, 0xBA); b8(e, (uint64_t)(uintptr_t)(x->c->lin + n * 4u));   // mov r10, &vector
        b1(e, 0x45); b1(e, 0x8B); b1(e, 0x12);               // mov r10d, [r10]
        b1(e, 0x45); b1(e, 0x85); b1(e, 0xD2);               // test r10d, r10d
        jcc32(x, 0x4);                                       // jz: 0000:0000, a fault the interpreter names
        struct loc f = gflags(), ip = stack_at(x, 0), cs = stack_at(x, 2), fl = stack_at(x, 4);
        b1(e, 0x89); b1(e, 0xC1);                            // mov ecx, eax: the slot
        flags_word(e, R11);
        b1(e, 0x89); b1(e, 0xC8);                            // mov eax, ecx
        b1(e, 0x41); b1(e, 0x81); b1(e, 0xE3); b4(e, 0x7FD5);   // and r11d, 7FD5h
        b1(e, 0x41); b1(e, 0x83); b1(e, 0xCB); b1(e, 2);     // or r11d, 2
        op1(e, 1, 0xC7, 0, &ip); immw(e, 1, x->next);
        op1(e, 1, 0xC7, 0, &cs); immw(e, 1, x->c->sreg[S_CS]);
        op1(e, 1, 0x89, R11, &fl);
        set_esp_r8(x);
        op1(e, 1, 0x81, 4, &f); immw(e, 1, (uint16_t)~(F_IF | F_TF));   // and word [flags], ~(IF | TF)
        b1(e, 0x45); b1(e, 0x0F); b1(e, 0xB7); b1(e, 0xCA);  // movzx r9d, r10w: IP
        b1(e, 0x44); b1(e, 0x89); b1(e, 0xD1);               // mov ecx, r10d
        b1(e, 0xC1); b1(e, 0xE9); b1(e, 16);                 // shr ecx, 16: CS
        far_exit(x, RCX);
        return 2;
    }
    case 0x1A4: case 0x1AC: {                                // SHLD, SHRD by a constant
        int w = size_of(o, 1);
        if (o->imm_p) {                                      // ...rewritten: the by-CL form's code
            if (!rm_operand(x, o, w, 1, &l)) return 0;
            return shld_by(x, o, w, op | 1, &l);
        }
        unsigned n = o->imm & 0x1F;
        if (w == 1 && n > 16) return 0;                      // a word past 16: undefined on a 386, the interpreter's
        if (!rm_operand(x, o, w, 1, &l)) return 0;           // stored even when 0, as the interpreter does
        if (!n) return 1;                                    // no change at all, flags included
        rl = greg(o->reg);
        op1(e, w, 0x8B, RCX, &rl);                           // the bits shifted in
        op2(e, w, 0x0F, (uint8_t)op, RCX, &l); b1(e, n);
        produce(x, ALL6);
        return 1;
    }
    case 0x1A5: case 0x1AD: {                                // ... by CL
        int w = size_of(o, 1);
        if (!rm_operand(x, o, w, 1, &l)) return 0;
        return shld_by(x, o, w, op, &l);
    }
    case 0x1BA: {                                            // BT, BTS, BTR, BTC r/m, imm8: the offset modulo the size
        int w = size_of(o, 1);
        if (!rm_operand(x, o, w, o->reg != 4, &l)) return 0;
        spill(x);                                            // the host's other flags come out undefined
        op2(e, w, 0x0F, 0xBA, o->reg, &l); b1(e, o->imm);
        produce(x, F_CF);
        return 1;
    }
    case 0x1A3: case 0x1AB: case 0x1B3: case 0x1BB: {        // BT, BTS, BTR, BTC r/m, reg
        // A REGISTER'S BIT OFFSET REACHES PAST THE OPERAND: signed, in operand-sized units from the
        // address (cpu16.c bit_op()), and the host's own instruction would do the same against [rbx+slot]
        // -- so the address moves first and the host is given the offset within the unit.
        int w = size_of(o, 1), bits = w == 1 ? 16 : 32;
        rl = greg(o->reg);
        spill(x);
        if (w == 1) op2(e, 2, 0x0F, 0xBF, R9, &rl);          // movsx r9d, word [reg]
        else op1(e, 2, 0x8B, R9, &rl);                       // mov r9d, [reg]
        if (o->mod == 3) {
            l = gwreg(o->rm, w);
        } else {
            ea(x, o);
            b1(e, 0x44); b1(e, 0x89); b1(e, 0xCA);           // mov edx, r9d
            b1(e, 0xC1); b1(e, 0xFA); b1(e, w == 1 ? 4 : 5); // sar edx, 4|5: units
            b1(e, 0xC1); b1(e, 0xE2); b1(e, w == 1 ? 1 : 2); // shl edx, 1|2: bytes
            b1(e, 0x01); b1(e, 0xD0);                        // add eax, edx
            if (o->a16) { b1(e, 0x0F); b1(e, 0xB7); b1(e, 0xC0); }   // movzx eax, ax: 64 KiB wraps
            if (!check_at(x, o->seg, w == 1 ? 2 : 4, op != 0x1A3)) return 0;
            l = at_rax(x, o->seg);
        }
        b1(e, 0x41); b1(e, 0x83); b1(e, 0xE1); b1(e, (uint8_t)(bits - 1));   // and r9d, bits - 1
        op2(e, w, 0x0F, (uint8_t)op, R9, &l);
        produce(x, F_CF);
        return 1;
    }
    case 0x1AF: {                                            // IMUL reg, r/m
        int w = size_of(o, 1);
        if (!rm_operand(x, o, w, 0, &l)) return 0;
        op1(e, w, 0x8B, RCX, &l);
        rl = greg(o->reg);
        op1(e, w, 0x8B, RAX, &rl);
        if (w == 1) b1(e, 0x66);
        b1(e, 0x0F); b1(e, 0xAF); b1(e, 0xC1);               // imul eax, ecx
        op1(e, w, 0x89, RAX, &rl);
        produce(x, ALL6);
        return 1;
    }
    case 0x1B6: case 0x1B7: case 0x1BE: case 0x1BF: {        // MOVZX, MOVSX
        int byte = op == 0x1B6 || op == 0x1BE;
        if (!rm_operand(x, o, byte ? 0 : 1, 0, &l)) return 0;
        op2(e, 2, 0x0F, (uint8_t)(op & 0xFF), RCX, &l);
        rl = greg(o->reg);
        op1(e, o->o16 ? 1 : 2, 0x89, RCX, &rl);
        return 1;
    }
    }
    return 0;
}

// An immediate a rewritten copy of which the instruction's code can load as it runs (insn()); the
// rest -- a branch's displacement, ENTER's, BT's -- stay compiled in, and a store there drops the block.
static int imm_field_ok(const struct jop *o) {
    int op = o->op;
    if (op < 0x40) return (op & 7) == 4 || (op & 7) == 5;
    if (op == 0xF6 || op == 0xF7) return o->reg == 0;
    return op == 0x80 || op == 0x81 || op == 0x83 || op == 0xA8 || op == 0xA9 || (op >= 0xB0 && op <= 0xBF) ||
           op == 0xC6 || op == 0xC7 || op == 0x68 || op == 0x6A || op == 0x69 || op == 0x6B ||
           op == 0xC0 || op == 0xC1 || op == 0x1A4 || op == 0x1AC;
}

static int smc_any(const uint8_t *bits, uint32_t rel, unsigned n) {
    for (unsigned k = 0; k < n; k++)
        if (bits[(rel + k) >> 3] & (1u << ((rel + k) & 7))) return 1;
    return 0;
}

// n (1, 2 or 4) of the guest's bytes at host address p compared with what they held when the block
// was made, the block left before this instruction when they differ. Clobbers rcx and the flags.
static void guard_cmp(struct jx *x, const uint8_t *p, unsigned n) {
    struct em *e = &x->e;
    b1(e, 0x48); b1(e, 0xB9); b8(e, (uint64_t)(uintptr_t)p);   // mov rcx, p
    if (n == 1) { b1(e, 0x80); b1(e, 0x39); b1(e, p[0]); }     // cmp byte [rcx], imm8
    else if (n == 2) { b1(e, 0x66); b1(e, 0x81); b1(e, 0x39); b1(e, p[0]); b1(e, p[1]); }   // cmp word [rcx], imm16
    else { b1(e, 0x81); b1(e, 0x39); for (int k = 0; k < 4; k++) b1(e, p[k]); }             // cmp dword [rcx], imm32
    jcc32(x, 0x5);                                            // jne: rewritten, the interpreter's
}

// THE BYTES THE PROGRAM HAS REWRITTEN (c->jit_smc) are named in x->fields, so a store there leaves
// the block alone, in ascending order (jit16.c's wmap_add()). An OPERAND is loaded from its bytes as
// the block runs instead of compiled in -- DOSBox's dynamic core's shape; Build's texture loops patch
// their immediates before every call. ANY OTHER BYTE -- an opcode, a ModRM, a branch's displacement --
// is GUARDED: compared as the block reaches the instruction, which is left to the interpreter when it
// changed. Heretic's column drawer writes a RET over one opcode of its unrolled loop per column, and
// puts it back after.
static void fields_of(struct jx *x, struct jop *o, uint32_t rel, const uint8_t *p) {
    const uint8_t *bits = x->c->jit_smc;
    const int cap = (int)(sizeof x->fields / sizeof x->fields[0]);
    int mem = (o->has_modrm && o->mod != 3) || (o->op >= 0xA0 && o->op <= 0xA3);
    unsigned d0 = 0, d1 = 0, i0 = 0, i1 = 0;                  // the operand fields taken: [d0, d1), [i0, i1)
    if (mem && o->disp_n && smc_any(bits, rel + o->disp_at, o->disp_n) && x->nfields < cap - 1) {
        o->disp_p = p + o->disp_at;
        d0 = o->disp_at, d1 = d0 + o->disp_n;
    }
    if (o->imm_n && imm_field_ok(o) && smc_any(bits, rel + o->imm_at, o->imm_n) && x->nfields < cap - 1) {
        o->imm_p = p + o->imm_at;
        i0 = o->imm_at, i1 = i0 + o->imm_n;
    }
    int spilt = 0;
    for (unsigned k = 0; k < o->len;) {
        if (k == d0 && d1) { x->fields[x->nfields++] = (struct jfield){ rel + d0, (uint8_t)(d1 - d0) }; k = d1; continue; }
        if (k == i0 && i1) { x->fields[x->nfields++] = (struct jfield){ rel + i0, (uint8_t)(i1 - i0) }; k = i1; continue; }
        unsigned n = 0;                                       // a run of rewritten bytes outside the operands
        while (k + n < o->len && !(d1 && k + n == d0) && !(i1 && k + n == i0) && smc_any(bits, rel + k + n, 1)) n++;
        if (!n) { k++; continue; }
        if (x->nfields >= cap - 2) { k += n; continue; }      // no room: compiled in, and a store drops it
        if (!spilt) { spill(x); spilt = 1; }                  // the compare takes the host's flags
        for (unsigned a = 0; a < n;) {
            unsigned w = n - a >= 4 ? 4 : n - a >= 2 ? 2 : 1;
            guard_cmp(x, p + k + a, w);
            a += w;
        }
        x->fields[x->nfields++] = (struct jfield){ rel + k, (uint8_t)n };
        k += n;
    }
}

// REAL MODE'S BOP (cpu16.h): C4 C4 after any prefixes -- an LES the 386 has no form of, which the
// interpreter runs as a call into the host. It ends a block, never called out.
static int is_bop(const uint8_t *p, uint32_t n) {
    uint32_t k = 0;
    while (k < n && k < 8 && (p[k] == 0x66 || p[k] == 0x67 || p[k] == 0xF2 || p[k] == 0xF3 || p[k] == 0xF0 ||
                              p[k] == 0x26 || p[k] == 0x2E || p[k] == 0x36 || p[k] == 0x3E || p[k] == 0x64 ||
                              p[k] == 0x65))
        k++;
    return k + 1 < n ? p[k] == 0xC4 && p[k + 1] == 0xC4 : k < n && p[k] == 0xC4;
}

static int seg_setup(struct cpu16 *c, int s, struct seg *g, int reg, int kind) {
    const struct cpu16_desc *d = cpu16_seg(c, s);
    memset(g, 0, sizeof *g);
    g->reg = reg;
    if (!d || d->kind != kind) return 0;
    if ((d->flags & CPU16_DF_DOWN) && !(d->flags & CPU16_DF_LIN)) return 0;   // nothing fits (cpu16_fits())
    g->limit = d->limit;
    g->down = (d->flags & CPU16_DF_DOWN) != 0;
    g->top = cpu16_top(d);
    if (d->flags & CPU16_DF_LIN) {
        if (!c->lin) return 0;
        g->arena = 1;
        g->base = (uint64_t)(uintptr_t)c->lin;
        g->k = c->pg ? d->lin : d->lin - c->lin_origin;     // paging: linear, pg_probe() makes it an arena offset
    } else if (!d->base) {
        return 0;
    } else if (c->lin && d->base >= c->lin && (uint64_t)(d->base - c->lin) + d->limit < c->lin_size) {
        g->arena = 1;                                        // an ordinary segment inside the arena: its
        g->base = (uint64_t)(uintptr_t)c->lin;               // stores need the code-line test too
        g->k = (uint32_t)(d->base - c->lin);
    } else {
        g->base = (uint64_t)(uintptr_t)d->base;
    }
    g->ok = 1;
    return 1;
}

uint32_t jit16_translate(struct cpu16 *c, struct jblock *b, const uint8_t *host, uint32_t avail, uint32_t starts,
                         uint8_t *buf, uint32_t cap, int *stop_op, int *stop_0f) {
    static struct jx xs;                                     // big; one CPU thread translates
    struct jx *x = &xs;
    memset(x, 0, offsetof(struct jx, fix));
    x->nfix = 0;
    b->fields = 0;
    b->nfields = 0;
    x->nout = x->ncold = 0;
    x->c = c;
    x->b = b;
    x->e = (struct em){ buf, buf, buf + cap, 0 };
    struct em *e = &x->e;

    // Real mode's CS is a paragraph's hidden descriptor (cpu16.c rm_fill()): data, 64 KiB, 16-bit.
    const struct cpu16_desc *cs = cpu16_seg(c, S_CS);
    if (!cs || cs->kind != (c->real ? D_DATA : D_CODE)) return 0;
    x->real = c->real;
    x->vm = c->vm;
    x->outer = c->gpm && c->cpl;
    x->pg = c->pg;
    x->user = c->cpl == 3;
    const struct cpu16_desc *ssd = cpu16_seg(c, S_SS);   // jit16.c's ss_big(), the block's key
    x->ssbig = !c->real && !(cs->flags & CPU16_DF_BIG) && ssd && (ssd->flags & CPU16_DF_BIG);
    // V86 mode's paragraphs are linear under paging, each reaching its 64 KiB wherever the arena ends.
    x->rseg = c->real && c->lin && (c->lin_size >= 0x110000 || (c->vm && c->pg));
    x->rmixed = 0;
    for (int s = 0; s < CPU16_SREGS && x->rseg; s++) {
        uint64_t reach = (uint64_t)c->rm[s].limit + 1;
        if (reach < c->lin_size && reach > c->lin_size - 0xFFFF0) x->rmixed = 1;
    }
    x->b16 = !(cs->flags & CPU16_DF_BIG);
    x->cs_limit = cs->limit;
    if (x->b16) {                                            // every segment through c->jseg, at [lin + rax]
        x->ds = x->ss = (struct seg){ .arena = 1, .base = (uint64_t)(uintptr_t)c->lin, .reg = R12 };
    } else {
        seg_setup(c, S_DS, &x->ds, R12, D_DATA);
        if (seg_setup(c, S_SS, &x->ss, R14, D_DATA) && !(cpu16_seg(c, S_SS)->flags & CPU16_DF_BIG)) x->ss.ok = 0;
    }
    // CS has no register of its own: DS's or SS's, where they reach the same memory.
    if (!x->b16 && seg_setup(c, S_CS, &x->cs, R12, D_CODE)) {
        if (x->ds.ok && x->ds.base == x->cs.base) x->cs.reg = R12;
        else if (x->ss.ok && x->ss.base == x->cs.base) x->cs.reg = R14;
        else x->cs.ok = 0;
    }
    x->lines = c->jit_lines != 0;
    x->traps = c->x87_traps;

    // The epilogue first, so every exit's jump to it is backwards and known.
    x->epi = 0;
    b1(e, 0x44); b1(e, 0x01); b1(e, 0xF8);                   // add eax, r15d: earlier passes' count
    b1(e, 0x41); b1(e, 0x5F);                                // pop r15
    b1(e, 0x41); b1(e, 0x5E);                                // pop r14
    b1(e, 0x41); b1(e, 0x5D);                                // pop r13
    b1(e, 0x41); b1(e, 0x5C);                                // pop r12
    b1(e, 0x5B);                                             // pop rbx
    b1(e, 0xC3);                                             // ret
    while (pos(e) & 15) b1(e, 0xCC);
    uint32_t entry = pos(e);
    b1(e, 0x53);                                             // push rbx
    b1(e, 0x41); b1(e, 0x54);                                // push r12
    b1(e, 0x41); b1(e, 0x55);                                // push r13
    b1(e, 0x41); b1(e, 0x56);                                // push r14
    b1(e, 0x41); b1(e, 0x57);                                // push r15: five, so a call-out's stack is 16-aligned
    b1(e, 0x45); b1(e, 0x31); b1(e, 0xFF);                   // xor r15d, r15d
    b1(e, 0x48); b1(e, 0x89); b1(e, 0xFB);                   // mov rbx, rdi
    x->reseg = pos(e);
    b1(e, 0x49); b1(e, 0xBC); b8(e, x->ds.base);             // mov r12, DS's base
    b1(e, 0x49); b1(e, 0xBD); b8(e, (uint64_t)(uintptr_t)c->jit_lines);   // mov r13, the lines
    b1(e, 0x49); b1(e, 0xBE); b8(e, x->ss.base);             // mov r14, SS's base
    x->body = pos(e);
    x->fpu_live = 0;
    x->start_ip = c->ip;
    x->spin_ok = c->wait_skip;
    // THE WHOLE BLOCK FITS IN WHAT IS LEFT OF THE RUN, or none of it runs: c->steps with this run's
    // count and the block's length (patched in below) against c->jit_stop, before every pass and every
    // chained or cached jump in. A run then ends exactly where the interpreter's would -- QEMU's icount
    // shape -- and the interpreter takes the last few instructions, so a slice's end, and the interrupt
    // after it, land on the same instruction translated or not.
    {
        struct loc st = { 0, OFF_STEPS, 0 }, stop = { 0, OFF_JIT_STOP, 0 };
        b1(e, 0x49); b1(e, 0x8D); b1(e, 0x47); b1(e, 0);        // lea rax, [r15 + ninsn]
        x->fit_at = pos(e) - 1;
        op_rm(e, 2, 1, (const uint8_t *)"\x03", 1, RAX, &st);   // add rax, [steps]
        op_rm(e, 2, 1, (const uint8_t *)"\x3B", 1, RAX, &stop); // cmp rax, [jit_stop]
        b1(e, 0x0F); b1(e, 0x87); b4(e, 0);                     // ja: to the stub that runs none of it
        x->full_at = pos(e) - 4;
    }

    uint32_t at = 0, ip = c->ip;
    int ended = 0;
    while (x->insn < JIT_MAX_INSNS && !ended && at < starts) {
        struct jop o;
        if (cap - pos(e) < 1024 + (uint32_t)x->ncold * 160) break;   // room for one more, the cold paths and the exits
        // What the translator lacks but the interpreter may do from inside the block: called out.
        int cop = -1, creg = -1;
        if (x->real && is_bop(host + at, avail - at)) break;   // real mode's host call: the interpreter's
        uint32_t clen = at < avail ? insn_len(host + at, avail - at, &cop, &creg, x->b16) : 0;
        int native = clen && decode(host + at, avail - at, &o, x->b16) && o.len == clen && supported(x, &o);
        if (clen && !native && callable(cop, creg)) {
            x->spin_ok = 0;
            x->ip = x->ips[x->insn] = ip;
            callout(x, x->b16 ? (ip + clen) & 0xFFFF : ip + clen, cop, host + at, clen);
            if (e->bad) break;
            at += clen;
            ip += clen;
            x->insn++;
            continue;
        }
        if (at >= avail || !decode(host + at, avail - at, &o, x->b16)) {
            if (at < avail) {
                // Name the opcode that stopped it, prefixes skipped, for the timing build's list.
                uint32_t k = at;
                while (k < avail && (host[k] == 0x66 || host[k] == 0x67 || host[k] == 0xF2 || host[k] == 0xF3 ||
                                     host[k] == 0x26 || host[k] == 0x2E || host[k] == 0x36 || host[k] == 0x3E ||
                                     host[k] == 0x64 || host[k] == 0x65 || host[k] == 0xF0))
                    k++;
                if (k < avail) { *stop_op = host[k]; if (host[k] == 0x0F && k + 1 < avail) *stop_0f = host[k + 1]; }
            }
            break;
        }
        if (o.len > avail - at || !supported(x, &o)) { *stop_op = o.op & 0xFF; if (o.op > 0xFF) *stop_op = 0x0F, *stop_0f = o.op & 0xFF; break; }
        x->ip = x->ips[x->insn] = ip;
        x->next = x->b16 ? (ip + o.len) & 0xFFFF : ip + o.len;   // 16-bit code's next IP wraps
        if (!owe_keeps(x, &o)) owe_flush(x);
        x->owed[x->insn] = x->owe;
        uint8_t *mark = e->p;
        uint16_t pend = x->pend, valid = x->valid;
        int nfix = x->nfix, nls = x->nls, nexit = x->nexit, nout = x->nout;   // an end undone takes its stubs with it (LOOP)
        int nfields = x->nfields, ncold = x->ncold;
        if (c->jit_smc && b->rel != JIT_NO_REL) fields_of(x, &o, b->rel + at, host + at);
        spin_note(x, &o);
        x->nwin = 0;
        int r = insn(x, &o);
        if (r && !e->bad) window_callout(x, &o, r == 2);
        if (!r || e->bad) {                                  // undone: called out, or the block ends here
            e->p = mark;
            e->bad = 0;
            x->pend = pend;
            x->valid = valid;
            x->nfields = nfields;
            x->nfix = nfix;
            x->nls = nls;
            x->nexit = nexit;
            x->nout = nout;
            x->ncold = ncold;
            x->owe = x->owed[x->insn];
            if (clen && callable(cop, creg)) {
                x->spin_ok = 0;
                callout(x, x->b16 ? (ip + clen) & 0xFFFF : ip + clen, cop, host + at, clen);
                if (!e->bad) {
                    at += clen;
                    ip += clen;
                    x->insn++;
                    continue;
                }
                e->p = mark;
                e->bad = 0;
            }
            *stop_op = o.op & 0xFF;
            break;
        }
        at += o.len;
        ip += o.len;
        x->insn++;
        if (r == 2) ended = 1;
    }
    if (!x->insn) return 0;
    if (!ended) {                                            // fell off the end: on at the next EIP
        spill(x);
        owe_flush(x);
        branch(x, x->b16 ? ip & 0xFFFF : ip, x->insn);
    }

    uint32_t ninsn = x->insn;
    cold_emit(x);
    x->insn = ninsn;

    // The block does not fit (the check after the prologue): c->ip its start, none of it counted.
    if (!e->bad) e->start[x->fit_at] = (uint8_t)x->insn;
    patch32(e, x->full_at, pos(e));
    {
        struct loc l = { 0, OFF_IP, 0 }, early = { 0, OFF_JIT_EARLY, 0 };
        op1(e, 2, 0xC7, 0, &l); b4(e, x->start_ip);             // mov dword [ip], start
        op1(e, 0, 0xC6, 0, &early); b1(e, JIT_EARLY_FULL);      // mov byte [jit_early], FULL
        b1(e, 0x31); b1(e, 0xC0);                               // xor eax, eax
        b1(e, 0xE9); b4(e, x->epi - (pos(e) + 4));              // jmp epilogue
    }

    // The ends' stubs (branch(), exit_r9()): r15 holds the count, c->jit_from names the block.
    for (int i = 0; i < x->nls; i++) {
        struct lstub *s = &x->ls[i];
        for (int k = 0; k < s->n; k++) patch32(e, s->at[k], pos(e));
        if (s->idx != 0xFF) x->ex[s->idx].out = pos(e);
        struct loc l = { 0, OFF_IP, 0 }, from = { 0, OFF_JIT_FROM, 0 }, xi = { 0, OFF_JIT_EXIT, 0 };
        if (s->set_ip) { op1(e, 2, 0xC7, 0, &l); b4(e, s->ip); }   // mov dword [ip], ip
        b1(e, 0x48); b1(e, 0xB8); b8(e, (uint64_t)(uintptr_t)b);  // mov rax, this block
        op_rm(e, 2, 1, (const uint8_t *)"\x89", 1, RAX, &from);   // mov [jit_from], rax
        op1(e, 0, 0xC6, 0, &xi); b1(e, (unsigned)s->idx);        // mov byte [jit_exit], idx
        b1(e, 0x31); b1(e, 0xC0);                                // xor eax, eax
        b1(e, 0xE9); b4(e, x->epi - (pos(e) + 4));               // jmp epilogue
    }

    // The exits: one per instruction that has one, each leaving with the EIP and count before it.
    uint32_t stub[JIT_MAX_INSNS];
    for (int i = 0; i < JIT_MAX_INSNS; i++) stub[i] = 0;
    for (int i = 0; i < x->nout; i++) {
        uint32_t n = x->out[i].insn;
        patch32(e, x->out[i].at, pos(e));
        mark_early(e);                                       // the interpreter's c->ip and next instruction
        b1(e, 0x83); b1(e, 0xF8); b1(e, 2);                  // cmp eax, 2: a fault?
        b1(e, 0xB8); b4(e, n + 1);                            // mov eax, n + 1 (flags kept)
        b1(e, 0x75); b1(e, 5);                                // jne: done, this one counted
        b1(e, 0xB8); b4(e, n);                                // mov eax, n: it faulted
        b1(e, 0xE9); b4(e, x->epi - (pos(e) + 4));            // jmp epilogue -- c->ip is the interpreter's
    }
    for (int i = 0; i < x->nfix; i++) {
        uint32_t n = x->fix[i].insn;
        if (!stub[n]) {
            stub[n] = pos(e);
            mark_early(e);
            owe_store(e, &x->owed[n]);
            exit_imm(x, x->ips[n], n);
        }
        patch32(e, x->fix[i].at, stub[n]);
    }
    if (e->bad) return 0;

    b->ninsn = x->insn;
    b->len = at;
    b->b16 = (uint8_t)x->b16;
    b->ssbig = (uint8_t)x->ssbig;
    b->mode = jit_mode(c);
    b->cs = c->sreg[S_CS];
    b->ds = c->sreg[S_DS];
    b->ss = c->sreg[S_SS];
    b->cs_d = *cs;
    if (cpu16_seg(c, S_DS)) b->ds_d = *cpu16_seg(c, S_DS);
    if (cpu16_seg(c, S_SS)) b->ss_d = *cpu16_seg(c, S_SS);

    b->entry = entry;                                        // the epilogue is in front of it
    b->body = x->body;
    b->reseg = x->reseg;
    b->nexit = (uint8_t)x->nexit;
    for (int i = 0; i < x->nexit; i++) b->exit[i] = x->ex[i];
    // Without the list the code still reads its fields as it runs: a store there then drops it.
    if (x->nfields && (b->fields = malloc((size_t)x->nfields * sizeof *b->fields))) {
        memcpy(b->fields, x->fields, (size_t)x->nfields * sizeof *b->fields);
        b->nfields = (uint32_t)x->nfields;
    }
    return pos(e);
}
