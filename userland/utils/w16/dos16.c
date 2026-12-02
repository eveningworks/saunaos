// dos16.c -- DOS itself, in the host (dos16.h): the memory arena of MCBs, a
// program's environment and PSP, the loader for .COM and MZ files, and INT
// 21h. DOS 5's answers where a program can tell (the version, the PSP's
// layout, the registers a program starts with), so what runs on MS-DOS
// finds what it expects. A function not here stops the program and says
// which, as w16 does for a missing Windows call.
//
// THE PROGRAM IS UNTRUSTED and DOS's own structures live in its memory, as
// they did: an MCB chain it overwrote is walked with every link bounded below
// the top of conventional memory, and fails the call (error 7) as DOS did.
#include "dos16.h"
#include "lin16.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { E_FUNC = 1, E_HANDLE = 6, E_MCB = 7, E_MEMORY = 8, E_BLOCK = 9 };

#define MCB_OWNER_FREE 0x0000u
#define MCB_OWNER_DOS  0x0008u

static uint32_t at(uint16_t seg, uint16_t off) { return (uint32_t)seg * 16 + off; }
static uint16_t rd16(struct dos16 *d, uint32_t a) { return (uint16_t)(d->mem[a] | d->mem[a + 1] << 8); }
static void wr16(struct dos16 *d, uint32_t a, uint16_t v) {
    d->mem[a] = (uint8_t)v;
    d->mem[a + 1] = (uint8_t)(v >> 8);
}

// --- memory: the MCB chain ------------------------------------------------------
// An MCB is the paragraph before its block: 'M' (another follows) or 'Z' (the last), the owner's
// PSP (0 free), the block's size in paragraphs, and from DOS 4 the owner's name in bytes 8-15.

struct mcb { uint16_t seg; uint8_t sig; uint16_t owner, size; };

static int mcb_read(struct dos16 *d, uint16_t seg, struct mcb *m) {
    if (seg < DOS16_FIRST_MCB || seg >= DOS16_MEM_TOP) return -1;
    m->seg = seg;
    m->sig = d->mem[at(seg, 0)];
    m->owner = rd16(d, at(seg, 1));
    m->size = rd16(d, at(seg, 3));
    if (m->sig != 'M' && m->sig != 'Z') return -1;
    if ((uint32_t)seg + 1 + m->size > DOS16_MEM_TOP) return -1;
    if (m->sig == 'M' && (uint32_t)seg + 1 + m->size >= DOS16_MEM_TOP) return -1;
    return 0;
}

static void mcb_write(struct dos16 *d, uint16_t seg, uint8_t sig, uint16_t owner, uint16_t size) {
    d->mem[at(seg, 0)] = sig;
    wr16(d, at(seg, 1), owner);
    wr16(d, at(seg, 3), size);
    memset(d->mem + at(seg, 5), 0, 11);
}

// Free blocks that follow `m` folded into it, as DOS folds them when it next walks past.
static void mcb_merge(struct dos16 *d, struct mcb *m) {
    struct mcb n;
    while (m->sig == 'M' && mcb_read(d, (uint16_t)(m->seg + 1 + m->size), &n) == 0 && n.owner == MCB_OWNER_FREE) {
        m->sig = n.sig;
        m->size = (uint16_t)(m->size + 1 + n.size);
        mcb_write(d, m->seg, m->sig, m->owner, m->size);
    }
}

// Split `m` after `paras`: the rest becomes a free block of its own.
static void mcb_split(struct dos16 *d, struct mcb *m, uint16_t paras) {
    if (m->size <= paras) return;
    uint16_t rest = (uint16_t)(m->size - paras - 1);
    mcb_write(d, (uint16_t)(m->seg + 1 + paras), m->sig, MCB_OWNER_FREE, rest);
    m->sig = 'M';
    m->size = paras;
}

// The first free block of at least `paras` (DOS's default first fit), taken for `owner`. The
// block's segment, or 0 with *err and *largest set.
static uint16_t mem_alloc(struct dos16 *d, uint16_t paras, uint16_t owner, int *err, uint16_t *largest) {
    struct mcb m;
    *largest = 0;
    for (uint16_t seg = DOS16_FIRST_MCB;;) {
        if (mcb_read(d, seg, &m) < 0) { *err = E_MCB; return 0; }
        if (m.owner == MCB_OWNER_FREE) {
            mcb_merge(d, &m);
            if (m.size >= paras) {
                mcb_split(d, &m, paras);
                mcb_write(d, m.seg, m.sig, owner, m.size);
                return (uint16_t)(m.seg + 1);
            }
            if (m.size > *largest) *largest = m.size;
        }
        if (m.sig == 'Z') { *err = E_MEMORY; return 0; }
        seg = (uint16_t)(seg + 1 + m.size);
    }
}

// The MCB of the block at `block`, found by walking the chain -- never by trusting block - 1.
static int mem_find(struct dos16 *d, uint16_t block, struct mcb *m) {
    for (uint16_t seg = DOS16_FIRST_MCB;;) {
        if (mcb_read(d, seg, m) < 0) return E_MCB;
        if (seg + 1 == block) return 0;
        if (m->sig == 'Z' || seg + 1 > block) return E_BLOCK;
        seg = (uint16_t)(seg + 1 + m->size);
    }
}

static int mem_free(struct dos16 *d, uint16_t block) {
    struct mcb m;
    int e = mem_find(d, block, &m);
    if (e) return e;
    mcb_write(d, m.seg, m.sig, MCB_OWNER_FREE, m.size);
    return 0;
}

// Resize in place: shrink by splitting, grow into the free blocks after it. *largest is the most it could be.
static int mem_resize(struct dos16 *d, uint16_t block, uint16_t paras, uint16_t *largest) {
    struct mcb m;
    int e = mem_find(d, block, &m);
    if (e) return e;
    uint16_t owner = m.owner;
    mcb_merge(d, &m);
    *largest = m.size;
    if (paras > m.size) {
        mcb_write(d, m.seg, m.sig, owner, m.size);   // what it merged is now its own, as DOS leaves it
        return E_MEMORY;
    }
    mcb_split(d, &m, paras);
    mcb_write(d, m.seg, m.sig, owner, m.size);
    return 0;
}

static void mcb_name(struct dos16 *d, uint16_t block, const char *dos_path) {
    const char *base = strrchr(dos_path, '\\');
    base = base ? base + 1 : dos_path;
    uint8_t *n = d->mem + at((uint16_t)(block - 1), 8);
    memset(n, 0, 8);
    for (int i = 0; i < 8 && base[i] && base[i] != '.'; i++) n[i] = (uint8_t)base[i];
}

// --- the machine ------------------------------------------------------------------

static int bop(struct cpu16 *c, uint8_t n) {
    struct dos16 *d = c->user;
    if (n == DOS16_BOP_INT) {
        const uint8_t *v = cpu16_ptr(c, c->sreg[S_CS], (uint16_t)c->ip, 1, 0);
        if (!v) return -1;
        c->ip = (uint16_t)(c->ip + 1);
        return bios16_int(d, *v);
    }
    cpu16_set_fault(c, FAULT_INT, n == DOS16_BOP_CPM ? "the CP/M call (CALL 5) is not implemented"
                                                       : "an unknown host call");
    return -1;
}

int dos16_init(struct dos16 *d) {
    struct cpu16_desc *desc = d->cpu.desc;
    memset(d, 0, sizeof *d);
    struct cpu16 *c = &d->cpu;
    if (lin16_init_at(c, 0, DOS16_MEM_SIZE) < 0) return -1;
    // The table stays for what comes after real mode (DPMI); a DOS run makes no selector yet.
    c->desc = desc ? desc : calloc(CPU16_MAX_DESC, sizeof *c->desc);
    if (!c->desc) return -1;
    memset(c->desc, 0, CPU16_MAX_DESC * sizeof *c->desc);
    d->mem = c->lin;
    memset(d->mem, 0, DOS16_MEM_SIZE);
    c->user = d;
    c->bop = bop;
    cpu16_set_real(c, 1);
    bios16_init(d);
    // INT 30h's slot holds a far jump to the CP/M entry, which a PSP's CALL F01D:FEF0 reaches through
    // the 1 MiB wrap -- here at its HMA twin, A20 being on.
    static const uint8_t cpm_jmp[5] = { 0xEA, 0x80, 0x00, 0x00, 0xF0 };
    memcpy(d->mem + 0xC0, cpm_jmp, 5);
    memcpy(d->mem + 0x1000C0, cpm_jmp, 5);
    mcb_write(d, DOS16_FIRST_MCB, 'Z', MCB_OWNER_FREE, (uint16_t)(DOS16_MEM_TOP - DOS16_FIRST_MCB - 1));
    d->state = DOS16_RUNNING;
    return 0;
}

static int load_fail(struct dos16 *d, const char *why) {
    snprintf(d->stop, sizeof d->stop, "%s", why);
    d->state = DOS16_STOPPED;
    return -1;
}

// The environment block: PATH and COMSPEC, then the program's own full name after a count of 1.
static uint16_t make_env(struct dos16 *d, const char *dos_path) {
    static const char vars[] = "PATH=Z:\\\0COMSPEC=Z:\\COMMAND.COM\0";   // ends in the block's empty string
    size_t n = sizeof vars + 2 + strlen(dos_path) + 1;
    int err;
    uint16_t largest;
    uint16_t seg = mem_alloc(d, (uint16_t)((n + 15) / 16), MCB_OWNER_DOS, &err, &largest);
    if (!seg) return 0;
    uint8_t *p = d->mem + at(seg, 0);
    memcpy(p, vars, sizeof vars);
    p += sizeof vars;
    *p++ = 1;
    *p++ = 0;
    memcpy(p, dos_path, strlen(dos_path) + 1);
    return seg;
}

// An empty FCB: drive 0 (the default), a blank name. COMMAND.COM parses the first two arguments into them; stage 1.
static void blank_fcb(uint8_t *f) {
    f[0] = 0;
    memset(f + 1, ' ', 11);
}

static void make_psp(struct dos16 *d, uint16_t psp, uint16_t end, uint16_t env, const char *tail) {
    uint8_t *p = d->mem + at(psp, 0);
    memset(p, 0, 0x100);
    p[0] = 0xCD; p[1] = 0x20;                          // INT 20h
    wr16(d, at(psp, 2), end);                          // the first paragraph past the program's block
    static const uint8_t call5[5] = { 0x9A, 0xF0, 0xFE, 0x1D, 0xF0 };   // CALL F01D:FEF0, the CP/M entry
    memcpy(p + 5, call5, 5);
    memcpy(p + 0x0A, d->mem + 0x22 * 4, 12);           // INT 22h, 23h and 24h as they were
    wr16(d, at(psp, 0x16), psp);                       // the parent: none, so itself (COMMAND.COM's own)
    static const uint8_t jft[20] = { 1, 1, 1, 0, 2, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                     0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    memcpy(p + 0x18, jft, sizeof jft);
    wr16(d, at(psp, 0x2C), env);
    wr16(d, at(psp, 0x32), 20);
    wr16(d, at(psp, 0x34), 0x18);
    wr16(d, at(psp, 0x36), psp);
    wr16(d, at(psp, 0x38), 0xFFFF);
    wr16(d, at(psp, 0x3A), 0xFFFF);
    p[0x40] = 5;                                       // the version SETVER would report
    p[0x50] = 0xCD; p[0x51] = 0x21; p[0x52] = 0xCB;    // INT 21h; RETF
    blank_fcb(p + 0x5C);
    blank_fcb(p + 0x6C);
    // The tail as COMMAND.COM leaves it: the blank that separated it from the name, the words, a CR
    // not counted. 126 bytes at most; w16 refuses a longer command line before it gets here.
    size_t n = strlen(tail);
    uint8_t *t = p + 0x81;
    if (n) {
        if (n > 125) n = 125;
        *t++ = ' ';
        memcpy(t, tail, n);
        t += n;
        n++;
    }
    p[0x80] = (uint8_t)n;
    *t = 0x0D;
}

int dos16_load(struct dos16 *d, const uint8_t *img, uint32_t size, const struct mz_image *m,
               const char *dos_path, const char *tail) {
    struct cpu16 *c = &d->cpu;
    if (m->load_off > size || m->load_size > size - m->load_off) return load_fail(d, "the program is shorter than its header says");
    uint16_t env = make_env(d, dos_path);
    if (!env) return load_fail(d, "no memory for the environment");
    int err;
    uint16_t largest;
    // How many paragraphs: a .COM takes all there is (DOS gives it the largest block); an MZ file
    // its PSP and load module, then minalloc to maxalloc more as memory allows.
    uint32_t image = (m->load_size + 15) / 16;
    uint32_t need = 0x10 + image + (m->com ? 0x10 : m->minalloc);   // a .COM's stack wants room too
    mem_alloc(d, 0xFFFF, MCB_OWNER_DOS, &err, &largest);              // asks only for the largest
    if (need > largest) return load_fail(d, "not enough memory for the program");
    uint32_t want = m->com ? largest : 0x10 + image + m->maxalloc;
    if (want > largest) want = largest;
    if (want < need) want = need;
    uint16_t psp = mem_alloc(d, (uint16_t)want, MCB_OWNER_DOS, &err, &largest);
    if (!psp) return load_fail(d, "not enough memory for the program");
    d->psp = psp;
    wr16(d, at((uint16_t)(env - 1), 1), psp);          // both blocks are the program's
    wr16(d, at((uint16_t)(psp - 1), 1), psp);
    mcb_name(d, psp, dos_path);
    uint16_t end = (uint16_t)(psp + want);
    make_psp(d, psp, end, env, tail);

    uint16_t load = (uint16_t)(psp + 0x10);
    memcpy(d->mem + at(load, 0), img + m->load_off, m->load_size);
    for (unsigned i = 0; i < m->nrelocs; i++) {
        uint16_t off, seg;
        mz_reloc(m, img, i, &off, &seg);
        uint32_t a = at((uint16_t)(load + seg), 0) + off;   // the segment sum wraps as a 16-bit add did
        if (a < at(load, 0) || a + 2 > at(end, 0)) return load_fail(d, "a relocation points outside the program");
        wr16(d, a, (uint16_t)(rd16(d, a) + load));
    }

    // The registers DOS 5 starts a program with.
    memset(c->r, 0, sizeof c->r);
    c->r[R_CX].w = 0x00FF;
    c->r[R_DX].w = psp;
    c->r[R_BP].w = 0x091C;
    c->flags = 0x0202;
    c->sreg[S_DS] = c->sreg[S_ES] = psp;
    if (m->com) {
        uint32_t top = (uint32_t)want * 16 < 0x10000 ? (uint32_t)want * 16 - 2 : 0xFFFE;
        c->sreg[S_CS] = c->sreg[S_SS] = psp;
        c->ip = 0x100;
        c->r[R_SP].w = (uint16_t)top;
        wr16(d, at(psp, (uint16_t)top), 0);            // a RET goes to PSP:0000, INT 20h
    } else {
        c->sreg[S_CS] = (uint16_t)(load + m->cs);
        c->ip = m->ip;
        c->sreg[S_SS] = (uint16_t)(load + m->ss);
        c->r[R_SP].w = m->sp;
    }
    c->r[R_SI].w = (uint16_t)c->ip;
    c->r[R_DI].w = c->r[R_SP].w;
    c->sreg[S_FS] = c->sreg[S_GS] = 0;
    d->state = DOS16_RUNNING;
    return 0;
}

enum dos16_state dos16_run(struct dos16 *d, uint64_t n) {
    struct cpu16 *c = &d->cpu;
    if (d->state != DOS16_RUNNING) return d->state;
    if (cpu16_run_for(c, n) < 0) {
        // A service that stopped it faulted inside its stub: name the program's INT instead, from the
        // frame the INT pushed -- its return address, less the CD nn when that is what called.
        uint16_t cs = c->fault_cs;
        uint32_t ip = c->fault_ip;
        const uint8_t *f = cs == DOS16_BIOS_SEG ? cpu16_ptr(c, c->sreg[S_SS], c->r[R_SP].w, 4, 0) : 0;
        if (f) {
            ip = (uint16_t)(f[0] | f[1] << 8);
            cs = (uint16_t)(f[2] | f[3] << 8);
            const uint8_t *i = cpu16_ptr(c, cs, (uint16_t)(ip - 2), 1, 0);
            if (i && *i == 0xCD) ip = (uint16_t)(ip - 2);
        }
        snprintf(d->stop, sizeof d->stop, "%s at %04X:%04X: %s",
                 c->fault == FAULT_API ? "DOS call failed" : cpu16_fault_name(c->fault), cs, (unsigned)ip, c->fault_why);
        d->state = DOS16_STOPPED;
    } else if (c->exited) {
        d->state = DOS16_ENDED;
    }
    return d->state;
}

void dos16_exit(struct dos16 *d, int code) {
    d->exit_code = code;
    d->cpu.exit_code = code;
    d->cpu.exited = 1;
}

void dos16_snapshot(const struct dos16 *d, struct dos16_screen *s) {
    memcpy(s->cells, d->mem + DOS16_TEXT_SEG * 16u, sizeof s->cells);
    const uint8_t *bda = d->mem + DOS16_BDA_SEG * 16u;
    s->col = bda[0x50] < DOS16_COLS ? bda[0x50] : DOS16_COLS - 1;
    s->row = bda[0x51] < DOS16_ROWS ? bda[0x51] : DOS16_ROWS - 1;
    s->cur_end = bda[0x60] & 0x1F;
    s->cur_start = bda[0x61];        // bit 5 set: the cursor is off
}

void dos16_row_text(const struct dos16_screen *s, int r, char *out, unsigned cap) {
    unsigned n = 0;
    for (int col = 0; col < DOS16_COLS && n + 1 < cap; col++) out[n++] = (char)s->cells[(r * DOS16_COLS + col) * 2];
    while (n && out[n - 1] == ' ') n--;
    out[n] = 0;
}

// --- INT 21h --------------------------------------------------------------------

// The console's output: a TAB to the next multiple of 8, everything else to the BIOS teletype.
static void con_out(struct dos16 *d, uint8_t ch) {
    if (ch != 9) { bios16_tty(d, ch); return; }
    do bios16_tty(d, ' ');
    while (d->mem[DOS16_BDA_SEG * 16u + 0x50] & 7);
}

static int fail(struct dos16 *d, int err) {
    d->cpu.r[R_AX].w = (uint16_t)err;
    bios16_ret_flag(d, F_CF, 1);
    return 0;
}

static int ok(struct dos16 *d) {
    bios16_ret_flag(d, F_CF, 0);
    return 0;
}

static int f00(struct dos16 *d) { dos16_exit(d, 0); return 0; }
static int f02(struct dos16 *d) {
    con_out(d, (uint8_t)d->cpu.r[R_DX].w);
    d->cpu.r[R_AX].w = (uint16_t)((d->cpu.r[R_AX].w & 0xFF00) | (d->cpu.r[R_DX].w & 0xFF));
    return 0;
}
static int f06(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    if ((c->r[R_DX].w & 0xFF) != 0xFF) return f02(d);
    c->r[R_AX].w &= 0xFF00;                            // input: no key is waiting (the keyboard is stage 1's)
    bios16_ret_flag(d, F_ZF, 1);
    return 0;
}
static int f09(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    for (uint32_t i = 0; i < 0x10000; i++) {
        const uint8_t *p = cpu16_ptr(c, c->sreg[S_DS], (uint16_t)(c->r[R_DX].w + i), 1, 0);
        if (!p || *p == '$') break;
        con_out(d, *p);
    }
    c->r[R_AX].w = (uint16_t)((c->r[R_AX].w & 0xFF00) | '$');
    return 0;
}
static int f19(struct dos16 *d) {
    d->cpu.r[R_AX].w = (uint16_t)((d->cpu.r[R_AX].w & 0xFF00) | 2);   // C:
    return 0;
}
static int f25(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint32_t v = (c->r[R_AX].w & 0xFF) * 4u;
    wr16(d, v, c->r[R_DX].w);
    wr16(d, v + 2, c->sreg[S_DS]);
    return 0;
}
static int f30(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    c->r[R_AX].w = 0x0005;                             // DOS 5.00
    c->r[R_BX].w = 0xFF00;                             // OEM FFh (Microsoft), no serial number
    c->r[R_CX].w = 0;
    return 0;
}
static int f33(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    switch (c->r[R_AX].w & 0xFF) {
    case 0: c->r[R_DX].w = (uint16_t)((c->r[R_DX].w & 0xFF00) | d->break_check); return 0;
    case 1: d->break_check = (uint8_t)(c->r[R_DX].w & 1); return 0;
    case 5: c->r[R_DX].w = (uint16_t)((c->r[R_DX].w & 0xFF00) | 3); return 0;   // booted from C:
    case 6: c->r[R_BX].w = 0x0005; c->r[R_DX].w = 0; return 0;                 // the true version
    default: c->r[R_AX].w |= 0xFF; return 0;
    }
}
static int f35(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint32_t v = (c->r[R_AX].w & 0xFF) * 4u;
    c->r[R_BX].w = rd16(d, v);
    c->sreg[S_ES] = rd16(d, v + 2);
    return 0;
}
static int f40(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint16_t h = c->r[R_BX].w;
    if (h > 4) return fail(d, E_HANDLE);               // no file can be open yet: files are stage 1's
    if (h == 3 || h == 4) {                            // AUX and PRN: nothing is attached, and DOS does not mind
        c->r[R_AX].w = c->r[R_CX].w;
        return ok(d);
    }
    for (uint32_t i = 0; i < c->r[R_CX].w; i++) {
        const uint8_t *p = cpu16_ptr(c, c->sreg[S_DS], (uint16_t)(c->r[R_DX].w + i), 1, 0);
        if (!p) return -1;
        con_out(d, *p);
    }
    c->r[R_AX].w = c->r[R_CX].w;
    return ok(d);
}
static int f48(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    int err;
    uint16_t largest;
    uint16_t seg = mem_alloc(d, c->r[R_BX].w, d->psp, &err, &largest);
    if (!seg) {
        c->r[R_BX].w = largest;
        return fail(d, err);
    }
    c->r[R_AX].w = seg;
    return ok(d);
}
static int f49(struct dos16 *d) {
    int err = mem_free(d, d->cpu.sreg[S_ES]);
    return err ? fail(d, err) : ok(d);
}
static int f4a(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint16_t largest;
    int err = mem_resize(d, c->sreg[S_ES], c->r[R_BX].w, &largest);
    if (err) {
        c->r[R_BX].w = largest;
        return fail(d, err);
    }
    if (c->sreg[S_ES] == d->psp) wr16(d, at(d->psp, 2), (uint16_t)(d->psp + c->r[R_BX].w));
    return ok(d);
}
static int f4c(struct dos16 *d) { dos16_exit(d, d->cpu.r[R_AX].w & 0xFF); return 0; }
static int f4d(struct dos16 *d) { d->cpu.r[R_AX].w = 0; return 0; }   // no child has run
static int f50(struct dos16 *d) { d->psp = d->cpu.r[R_BX].w; return 0; }
static int f62(struct dos16 *d) { d->cpu.r[R_BX].w = d->psp; return 0; }

// The functions by AH (handles 0-2 are CON, as the PSP's JFT has them); a gap stops the program naming the function (bios16.c's not_implemented()).
static int (*const g_fn[256])(struct dos16 *) = {
    [0x00] = f00, [0x02] = f02, [0x06] = f06, [0x09] = f09, [0x19] = f19, [0x25] = f25,
    [0x30] = f30, [0x33] = f33, [0x35] = f35, [0x40] = f40, [0x48] = f48, [0x49] = f49,
    [0x4A] = f4a, [0x4C] = f4c, [0x4D] = f4d, [0x50] = f50, [0x51] = f62, [0x62] = f62,
};

int dos16_int21(struct dos16 *d) {
    uint8_t ah = (uint8_t)(d->cpu.r[R_AX].w >> 8);
    if (!g_fn[ah]) {
        char why[64];
        snprintf(why, sizeof why, "INT 21h function %02Xh is not implemented", ah);
        cpu16_set_fault(&d->cpu, FAULT_INT, why);
        return -1;
    }
    return g_fn[ah](d);
}
