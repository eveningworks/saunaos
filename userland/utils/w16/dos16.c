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
#include "dosfs16.h"
#include "lin16.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { E_FUNC = 1, E_TOO_MANY = 4, E_MCB = 7, E_MEMORY = 8, E_BLOCK = 9 };

#define MCB_OWNER_FREE 0x0000u
#define MCB_OWNER_DOS  0x0008u

static void dos_data_init(struct dos16 *d);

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
    pc16_init(d);
    bios16_init(d);
    dos_data_init(d);
    // INT 30h's slot holds a far jump to the CP/M entry, which a PSP's CALL F01D:FEF0 reaches through
    // the 1 MiB wrap -- here at its HMA twin, A20 being on.
    static const uint8_t cpm_jmp[5] = { 0xEA, 0x80, 0x00, 0x00, 0xF0 };
    memcpy(d->mem + 0xC0, cpm_jmp, 5);
    memcpy(d->mem + 0x1000C0, cpm_jmp, 5);
    mcb_write(d, DOS16_FIRST_MCB, 'Z', MCB_OWNER_FREE, (uint16_t)(DOS16_MEM_TOP - DOS16_FIRST_MCB - 1));
    d->con_scan = -1;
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
    p[0x40] = 6; p[0x41] = 22;                         // the version SETVER would report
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
    w16_dos_set_dta((uint32_t)psp << 16 | 0x80);       // the DTA starts as the PSP's tail, as DOS left it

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

void dos16_stopped(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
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

// --- DOS's data, below the first MCB ----------------------------------------------

// The tables INT 21h hands out pointers to: an empty DBCS table, the US code page 437's uppercase
// table for 80h-FFh, the filename terminators and the collating sequence.
static void dos_data_init(struct dos16 *d) {
    uint8_t *base = d->mem + at(DOS16_DATA_SEG, 0);
    wr16(d, at(DOS16_DATA_SEG, DOS16_DBCS_OFF), 0);
    base[DOS16_INDOS_OFF] = 0;
    base[DOS16_CASEMAP_OFF] = 0xCB;                    // the case map: a RETF, every character as it is
    // The list of lists, DOS 5's layout, as far as a program reads it (MEM walks the MCBs from -2 and
    // the device chain from NUL): no DPBs, CDSs or buffers to hand out (FFFF:FFFF), LASTDRIVE Z:,
    // booted from C:, a 386.
    uint8_t *lol = base + DOS16_LOL_OFF;
    memset(lol - 2, 0, 0x70);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF - 2), DOS16_FIRST_MCB);
    static const uint16_t none[2] = { 0xFFFF, 0xFFFF };
    for (unsigned o = 0x00; o <= 0x1A; o += 4) memcpy(lol + o, none, 4);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x04), DOS16_SFT_OFF);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x06), DOS16_DATA_SEG);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x08), DOS16_CLOCK_OFF);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x0A), DOS16_DATA_SEG);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x0C), DOS16_CON_OFF);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x0E), DOS16_DATA_SEG);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x10), 512);
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x1E), 0);
    lol[0x20] = 0;                                     // block devices: drives are SaunaOS folders
    lol[0x21] = 26;
    // The device chain: NUL (in the list itself), CON, CLOCK$. Their entry points are a RETF.
    static const struct { uint16_t off, next, attr; const char *name; } dev[] = {
        { DOS16_LOL_OFF + 0x22, DOS16_CON_OFF, 0x8004, "NUL     " },
        { DOS16_CON_OFF, DOS16_CLOCK_OFF, 0x8013, "CON     " },
        { DOS16_CLOCK_OFF, 0xFFFF, 0x8008, "CLOCK$  " },
    };
    for (unsigned i = 0; i < 3; i++) {
        uint32_t a = at(DOS16_DATA_SEG, dev[i].off);
        wr16(d, a, dev[i].next);
        wr16(d, a + 2, dev[i].next == 0xFFFF ? 0xFFFF : DOS16_DATA_SEG);
        wr16(d, a + 4, dev[i].attr);
        wr16(d, a + 6, DOS16_CASEMAP_OFF);
        wr16(d, a + 8, DOS16_CASEMAP_OFF);
        memcpy(d->mem + a + 10, dev[i].name, 8);
    }
    lol[0x3F] = 15;                                    // BUFFERS=15
    lol[0x43] = 3;                                     // the boot drive, C:
    lol[0x44] = 1;                                     // a 386
    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x66), 0xFFFF);   // no upper memory
    wr16(d, at(DOS16_DATA_SEG, DOS16_SFT_OFF), 0xFFFF);          // the SFT's header: the last, 20 files
    wr16(d, at(DOS16_DATA_SEG, DOS16_SFT_OFF + 2), 0xFFFF);
    wr16(d, at(DOS16_DATA_SEG, DOS16_SFT_OFF + 4), 20);
    static const uint8_t upper_hi[128] = {
        0x80, 0x9A, 0x45, 0x41, 0x8E, 0x41, 0x8F, 0x80, 0x45, 0x45, 0x45, 0x49, 0x49, 0x49, 0x8E, 0x8F,
        0x90, 0x92, 0x92, 0x4F, 0x99, 0x4F, 0x55, 0x55, 0x59, 0x99, 0x9A, 0x9B, 0x9C, 0x9D, 0x9E, 0x9F,
        0x41, 0x49, 0x4F, 0x55, 0xA5, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF,
    };
    wr16(d, at(DOS16_DATA_SEG, DOS16_UPPER_OFF), 128);
    for (unsigned i = 0; i < 128; i++) base[DOS16_UPPER_OFF + 2 + i] = i < 48 ? upper_hi[i] : (uint8_t)(0x80 + i);
    static const uint8_t term[] = { 0x16, 0x00, 0x01, 0x00, 0xFF, 0x00, 0x00, 0x20, 0x02, 0x0E,
                                    '.', '"', '/', '\\', '[', ']', ':', '|', '<', '>', '+', '=', ';', ',' };
    memcpy(base + DOS16_TERM_OFF, term, sizeof term);
    wr16(d, at(DOS16_DATA_SEG, DOS16_COLLATE_OFF), 256);
    for (unsigned i = 0; i < 256; i++) {
        uint8_t ch = (uint8_t)i;
        if (ch >= 'a' && ch <= 'z') ch = (uint8_t)(ch - 32);
        else if (ch >= 0x80) ch = base[DOS16_UPPER_OFF + 2 + (ch - 0x80)];
        base[DOS16_COLLATE_OFF + 2 + i] = ch;
    }
}

// --- INT 21h --------------------------------------------------------------------

// The console's output: a TAB to the next multiple of 8, everything else to the BIOS teletype.
static void con_out(struct dos16 *d, uint8_t ch) {
    if (ch != 9) { bios16_tty(d, ch); return; }
    do bios16_tty(d, ' ');
    while (d->mem[DOS16_BDA_SEG * 16u + 0x50] & 7);
}

static void con_str(struct dos16 *d, const char *s) {
    while (*s) con_out(d, (uint8_t)*s++);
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

static void set_al(struct dos16 *d, uint8_t v) { d->cpu.r[R_AX].w = (uint16_t)((d->cpu.r[R_AX].w & 0xFF00) | v); }

// --- the console's input --------------------------------------------------------
// Keys come from the BIOS's buffer (kbd16.c). A call with no key waits in the BIOS's way: the BOP
// runs again once an interrupt has come (bios16_wait()), so a function that reads several keys
// keeps its progress in d (the line being typed) rather than on the program's stack.

enum { KEY_NONE = -1, KEY_BREAK = -2 };

// Ctrl-C typed where DOS checks for it: "^C", then INT 23h. Unhooked, it ends the program, as DOS's
// own handler did; a program's handler runs, and when it returns (IRET) the call starts again.
static int ctrl_c(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    con_str(d, "^C\r\n");
    d->line_active = d->line_len = 0;
    d->conin_pos = d->conin_len = 0;
    uint16_t off = rd16(d, 0x23 * 4), seg = rd16(d, 0x23 * 4 + 2);
    if (seg == DOS16_BIOS_SEG && off == 0x0100u + 0x23 * 5) {
        dos16_exit(d, 0);
        return 0;
    }
    c->ip = (uint16_t)(c->ip - 4);                     // the INT 21h call again, after the handler
    cpu16_irq_real(c, 0x23);
    return 0;
}

// The next key's character, the extended key's scan code on the call after its 00h; KEY_NONE when
// none waits, KEY_BREAK after Ctrl-C has been handled (`brk`: this function checks for it).
static int con_key(struct dos16 *d, int brk) {
    if (d->con_scan >= 0) {
        int s = d->con_scan;
        d->con_scan = -1;
        return s;
    }
    int w = kbd16_take_plain(d);                       // what INT 16h 00h gives, as DOS's CON read it
    if (w < 0) return KEY_NONE;
    if (brk && (w & 0xFF) == 3) { ctrl_c(d); return KEY_BREAK; }
    if ((w & 0xFF) == 0) {
        d->con_scan = w >> 8;
        return 0;
    }
    return w & 0xFF;
}

// One key's work on the line being typed: echo it, BS takes one back, Esc starts again, Enter
// ends it. 1 when the line is done.
static int line_key(struct dos16 *d, int ch, unsigned max) {
    if (ch == 0) {                                     // an extended key: DOS's template keys, not kept
        d->con_scan = -1;
        return 0;
    }
    if (ch == '\r') {
        con_out(d, '\r');
        return 1;
    }
    if (ch == 8) {
        if (d->line_len) {
            d->line_len--;
            con_str(d, "\b \b");
        }
        return 0;
    }
    if (ch == 27) {
        con_str(d, "\\\r\n");
        d->line_len = 0;
        return 0;
    }
    if (d->line_len + 1 >= max || d->line_len + 1 >= sizeof d->line) {   // full: DOS beeped
        bios16_tty(d, 7);
        return 0;
    }
    d->line[d->line_len++] = (uint8_t)ch;
    if (ch < 32 && ch != 9) {                          // a control character shows as ^X
        con_out(d, '^');
        con_out(d, (uint8_t)(ch + 64));
    } else {
        con_out(d, (uint8_t)ch);
    }
    return 0;
}

// Type a line of at most max-1 characters into d->line: 1 when Enter ended it, 0 when the call is
// waiting for a key (or Ctrl-C was handled).
static int read_line(struct dos16 *d, unsigned max) {
    if (!d->line_active) {
        d->line_active = 1;
        d->line_len = 0;
    }
    for (;;) {
        int ch = con_key(d, 1);
        if (ch == KEY_BREAK) return 0;
        if (ch == KEY_NONE) { bios16_wait(d); return 0; }
        if (line_key(d, ch, max)) {
            d->line_active = 0;
            return 1;
        }
    }
}

static int f01(struct dos16 *d) {                      // a key, echoed
    int ch = con_key(d, 1);
    if (ch == KEY_BREAK) return 0;
    if (ch == KEY_NONE) return bios16_wait(d);
    if (ch) con_out(d, (uint8_t)ch);
    set_al(d, (uint8_t)ch);
    return 0;
}

static int f07(struct dos16 *d) {                      // 07h raw, 08h with Ctrl-C: no echo
    int ch = con_key(d, (d->cpu.r[R_AX].w >> 8) == 0x08);
    if (ch == KEY_BREAK) return 0;
    if (ch == KEY_NONE) return bios16_wait(d);
    set_al(d, (uint8_t)ch);
    return 0;
}

static int f02(struct dos16 *d) {
    con_out(d, (uint8_t)d->cpu.r[R_DX].w);
    set_al(d, (uint8_t)d->cpu.r[R_DX].w);
    return 0;
}

static int f06(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    if ((c->r[R_DX].w & 0xFF) != 0xFF) return f02(d);
    int ch = con_key(d, 0);                            // input that never waits
    bios16_ret_flag(d, F_ZF, ch == KEY_NONE);
    set_al(d, ch == KEY_NONE ? 0 : (uint8_t)ch);
    return 0;
}

static int f09(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    for (uint32_t i = 0; i < 0x10000; i++) {
        const uint8_t *p = cpu16_ptr(c, c->sreg[S_DS], (uint16_t)(c->r[R_DX].w + i), 1, 0);
        if (!p || *p == '$') break;
        con_out(d, *p);
    }
    set_al(d, '$');
    return 0;
}

// A line into DS:DX: byte 0 its room, byte 1 the count typed, then the characters and a CR.
static int f0a(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t *b = cpu16_ptr(c, c->sreg[S_DS], c->r[R_DX].w, 2, 1);
    if (!b) return -1;
    unsigned max = b[0];
    if (!max) return 0;
    if (!read_line(d, max)) return 0;
    uint8_t *p = cpu16_ptr(c, c->sreg[S_DS], c->r[R_DX].w, 2 + d->line_len + 1, 1);
    if (!p) return -1;
    p[1] = (uint8_t)d->line_len;
    memcpy(p + 2, d->line, d->line_len);
    p[2 + d->line_len] = '\r';
    return 0;
}

static int f0b(struct dos16 *d) {                      // a key waiting: AL FFh
    int w = kbd16_peek(d, 0);
    if (w >= 0 && (w & 0xFF) == 3) { kbd16_peek(d, 1); return ctrl_c(d); }
    set_al(d, w >= 0 || d->con_scan >= 0 ? 0xFF : 0x00);
    return 0;
}

static int f0c(struct dos16 *d) {                      // the buffer emptied, then AL's input function
    struct cpu16 *c = &d->cpu;
    uint8_t al = (uint8_t)c->r[R_AX].w;
    if (!d->line_active)                               // not again while 0Ah waits on its own call
        while (kbd16_peek(d, 1) >= 0) {}
    c->r[R_AX].w = (uint16_t)(al << 8 | al);
    int r;
    switch (al) {
    case 0x01: r = f01(d); break;
    case 0x06: r = f06(d); break;
    case 0x07: case 0x08: r = f07(d); break;
    case 0x0A: r = f0a(d); break;
    default: r = 0; break;
    }
    return r;                                          // AH stays AL's: a call that waits comes back to it, not to the flush
}

// --- handles: the PSP's job file table ------------------------------------------
// A handle is an index into the running program's JFT (PSP:34h, PSP:32h entries), and its byte
// an entry of DOS's system file table: 0 AUX, 1 CON, 2 PRN -- the devices the PSP starts with --
// and from 3 a file of dosfs16.c's (its handle less 2). Dup'd handles share the entry, and so its
// position, as DOS's did; `sft_refs` counts them, and the file closes with the last.

enum { SFT_AUX = 0, SFT_CON = 1, SFT_PRN = 2, SFT_FILE = 3, SFT_NONE = 0xFF };

static uint8_t *jft(struct dos16 *d, unsigned h) {
    uint16_t n = rd16(d, at(d->psp, 0x32));
    uint16_t off = rd16(d, at(d->psp, 0x34)), seg = rd16(d, at(d->psp, 0x36));
    if (h >= n) return 0;
    uint32_t a = at(seg, off) + h;
    return a < DOS16_MEM_SIZE ? d->mem + a : 0;
}

static int sft_of(struct dos16 *d, unsigned h) {
    uint8_t *j = jft(d, h);
    return j && *j != SFT_NONE ? *j : -1;
}

static int new_handle(struct dos16 *d, uint8_t sft) {
    for (unsigned h = 0;; h++) {
        uint8_t *j = jft(d, h);
        if (!j) return -1;
        if (*j == SFT_NONE) {
            *j = sft;
            if (sft >= SFT_FILE) d->sft_refs[sft]++;
            return (int)h;
        }
    }
}

static void drop_sft(struct dos16 *d, int sft) {
    if (sft < SFT_FILE || !d->sft_refs[sft] || --d->sft_refs[sft]) return;
    w16_file_close((unsigned)sft + 2);
}

// A file dosfs16.c opened, given a handle in the JFT; -1 (and the file closed) when it is full.
static int adopt(struct dos16 *d, unsigned fh) {
    if (fh < 5 || fh - 2 >= SFT_NONE) { w16_file_close(fh); return -1; }
    int h = new_handle(d, (uint8_t)(fh - 2));
    if (h < 0) w16_file_close(fh);
    return h;
}

// A file call that takes a handle in BX, with BX made dosfs16.c's for the call; its result's CF goes
// to the frame the IRET restores.
static int file_call(struct dos16 *d, int sft) {
    struct cpu16 *c = &d->cpu;
    uint16_t bx = c->r[R_BX].w;
    c->r[R_BX].w = (uint16_t)(sft + 2);
    int r = w16_dos_file(c);
    c->r[R_BX].w = bx;
    if (r < 0) return r;
    bios16_ret_flag(d, F_CF, (c->flags & F_CF) != 0);
    return 0;
}

// Read from CON the way DOS's cooked console did: a line typed (with echo and editing), CR LF added,
// handed out over as many reads as the program makes.
static int con_read(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    if (d->conin_pos >= d->conin_len) {
        if (!read_line(d, 128)) return 0;
        con_out(d, '\n');
        memcpy(d->conin, d->line, d->line_len);
        d->conin_len = d->line_len;
        d->conin_pos = 0;
        if (!(d->conin_len && d->conin[0] == 0x1A)) {     // a line that starts with Ctrl-Z is the end of the file
            d->conin[d->conin_len++] = '\r';
            d->conin[d->conin_len++] = '\n';
        } else {
            d->conin_len = 0;
            c->r[R_AX].w = 0;
            return ok(d);
        }
    }
    unsigned n = c->r[R_CX].w, left = d->conin_len - d->conin_pos;
    if (n > left) n = left;
    uint8_t *p = n ? cpu16_ptr(c, c->sreg[S_DS], c->r[R_DX].w, n, 1) : 0;
    if (n && !p) return -1;
    if (n) memcpy(p, d->conin + d->conin_pos, n);
    d->conin_pos += n;
    c->r[R_AX].w = (uint16_t)n;
    return ok(d);
}

void dos16_release(struct dos16 *d) {
    if (!d->psp) return;
    for (unsigned h = 0;; h++) {
        uint8_t *j = jft(d, h);
        if (!j) break;
        if (*j != SFT_NONE) {
            int sft = *j;
            *j = SFT_NONE;
            drop_sft(d, sft);
        }
    }
}

static int f3c(struct dos16 *d) {                      // create, open, create-new, extended open: a file into the JFT
    struct cpu16 *c = &d->cpu;
    uint8_t ah = (uint8_t)(c->r[R_AX].w >> 8);
    if (ah == 0x5B || ah == 0x6C) return bios16_not_implemented(d, 0x21);
    int r = w16_dos_file(c);
    if (r < 0) return r;
    if (c->flags & F_CF) return fail(d, c->r[R_AX].w);
    int h = adopt(d, c->r[R_AX].w);
    if (h < 0) return fail(d, E_TOO_MANY);
    c->r[R_AX].w = (uint16_t)h;
    return ok(d);
}

static int f3e(struct dos16 *d) {
    uint8_t *j = jft(d, d->cpu.r[R_BX].w);
    if (!j || *j == SFT_NONE) return fail(d, E_HANDLE);
    int sft = *j;
    *j = SFT_NONE;
    drop_sft(d, sft);
    return ok(d);
}

static int f3f(struct dos16 *d) {                      // read, write
    struct cpu16 *c = &d->cpu;
    int sft = sft_of(d, c->r[R_BX].w), writing = (c->r[R_AX].w >> 8) == 0x40;
    if (sft < 0) return fail(d, E_HANDLE);
    if (sft >= SFT_FILE) return file_call(d, sft);
    if (sft != SFT_CON) {                              // AUX and PRN: nothing attached -- writes go, reads end at once
        c->r[R_AX].w = writing ? c->r[R_CX].w : 0;
        return ok(d);
    }
    if (!writing) return con_read(d);
    for (uint32_t i = 0; i < c->r[R_CX].w; i++) {
        const uint8_t *p = cpu16_ptr(c, c->sreg[S_DS], (uint16_t)(c->r[R_DX].w + i), 1, 0);
        if (!p) return -1;
        con_out(d, *p);
    }
    c->r[R_AX].w = c->r[R_CX].w;
    return ok(d);
}

static int f57(struct dos16 *d) {                      // a file's date and time: a device has none
    struct cpu16 *c = &d->cpu;
    int sft = sft_of(d, c->r[R_BX].w);
    if (sft < 0) return fail(d, E_HANDLE);
    if (sft >= SFT_FILE) return file_call(d, sft);
    if ((c->r[R_AX].w & 0xFF) == 0) c->r[R_CX].w = c->r[R_DX].w = 0;
    return ok(d);
}

static int f42(struct dos16 *d) {                      // seek: a device has no position to move
    struct cpu16 *c = &d->cpu;
    int sft = sft_of(d, c->r[R_BX].w);
    if (sft < 0) return fail(d, E_HANDLE);
    if (sft >= SFT_FILE) return file_call(d, sft);
    c->r[R_AX].w = c->r[R_DX].w = 0;
    return ok(d);
}

// IOCTL. 00h a handle's device word: CON is stdin, stdout, the fast console, cooked; a file is on
// its drive. 01h sets it (raw or cooked: kept as cooked). 06h/07h: always ready. 08h fixed disk,
// 09h/0Ah local.
static int f44(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t al = (uint8_t)c->r[R_AX].w;
    int sft = al <= 0x07 || al == 0x0A ? sft_of(d, c->r[R_BX].w) : 0;
    if (sft < 0) return fail(d, E_HANDLE);
    switch (al) {
    case 0x00:
        if (sft == SFT_CON) c->r[R_DX].w = 0x80D3;
        else if (sft < SFT_FILE) c->r[R_DX].w = 0x80C0;
        else c->r[R_DX].w = (uint16_t)((w16_dos_cwd()[0] - 'A') & 0x1F);
        c->r[R_AX].w = c->r[R_DX].w;
        return ok(d);
    case 0x01:
        return ok(d);
    case 0x06: case 0x07: {
        int ready = 1;
        if (al == 0x06 && sft == SFT_CON) ready = kbd16_peek(d, 0) >= 0;
        if (al == 0x06 && sft >= SFT_FILE) {           // a file is ready until its end
            unsigned fh = (unsigned)sft + 2;
            long pos = w16_file_seek(fh, 0, 1), end = w16_file_seek(fh, 0, 2);
            w16_file_seek(fh, pos, 0);
            ready = pos < end;
        }
        set_al(d, ready ? 0xFF : 0x00);
        return ok(d);
    }
    case 0x08:
        c->r[R_AX].w = 1;
        return ok(d);
    case 0x09: case 0x0A:
        c->r[R_DX].w = 0;
        return ok(d);
    default:
        return fail(d, E_FUNC);
    }
}

static int f45(struct dos16 *d) {                      // dup
    struct cpu16 *c = &d->cpu;
    int sft = sft_of(d, c->r[R_BX].w);
    if (sft < 0) return fail(d, E_HANDLE);
    int h = new_handle(d, (uint8_t)sft);
    if (h < 0) return fail(d, E_TOO_MANY);
    c->r[R_AX].w = (uint16_t)h;
    return ok(d);
}

static int f46(struct dos16 *d) {                      // force dup: CX becomes BX's, closed first if open
    struct cpu16 *c = &d->cpu;
    int sft = sft_of(d, c->r[R_BX].w);
    uint8_t *j = jft(d, c->r[R_CX].w);
    if (sft < 0 || !j) return fail(d, E_HANDLE);
    if (*j == sft) return ok(d);                       // already the same file: dropping it first would close it
    if (*j != SFT_NONE) drop_sft(d, *j);
    *j = (uint8_t)sft;
    if (sft >= SFT_FILE) d->sft_refs[sft]++;
    return ok(d);
}

static int f67(struct dos16 *d) {                      // more handles: a bigger JFT in a block of the program's own
    struct cpu16 *c = &d->cpu;
    uint16_t want = c->r[R_BX].w, n = rd16(d, at(d->psp, 0x32));
    if (want <= n) return ok(d);
    if (want > 255) return fail(d, E_TOO_MANY);
    int err;
    uint16_t largest, seg = mem_alloc(d, (uint16_t)((want + 15) / 16), d->psp, &err, &largest);
    if (!seg) return fail(d, err);
    uint8_t *old = jft(d, 0);
    uint16_t old_seg = rd16(d, at(d->psp, 0x36));
    memset(d->mem + at(seg, 0), SFT_NONE, want);
    memcpy(d->mem + at(seg, 0), old, n);
    if (old_seg != d->psp) mem_free(d, old_seg);       // a table an earlier 67h made
    wr16(d, at(d->psp, 0x32), want);
    wr16(d, at(d->psp, 0x34), 0);
    wr16(d, at(d->psp, 0x36), seg);
    return ok(d);
}

// --- the rest ---------------------------------------------------------------------

static int f00(struct dos16 *d) { dos16_exit(d, 0); return 0; }
static int f0d(struct dos16 *d) { (void)d; return 0; }    // disk reset: nothing is cached
static int f25(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint32_t v = (c->r[R_AX].w & 0xFF) * 4u;
    wr16(d, v, c->r[R_DX].w);
    wr16(d, v + 2, c->sreg[S_DS]);
    return 0;
}
static int f30(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    c->r[R_AX].w = 0x1606;                             // DOS 6.22, MS-DOS's last: its own tools want it exactly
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
    case 6: c->r[R_BX].w = 0x1606; c->r[R_DX].w = 0; return 0;                 // the true version
    default: set_al(d, 0xFF); return 0;
    }
}
static int f34(struct dos16 *d) {                      // the InDOS flag: never set while a program runs
    d->cpu.sreg[S_ES] = DOS16_DATA_SEG;
    d->cpu.r[R_BX].w = DOS16_INDOS_OFF;
    return 0;
}
static int f35(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint32_t v = (c->r[R_AX].w & 0xFF) * 4u;
    c->r[R_BX].w = rd16(d, v);
    c->sreg[S_ES] = rd16(d, v + 2);
    return 0;
}
static int f37(struct dos16 *d) {                      // the switch character: '/', and it stays
    struct cpu16 *c = &d->cpu;
    if ((c->r[R_AX].w & 0xFF) == 0) {
        c->r[R_DX].w = (uint16_t)((c->r[R_DX].w & 0xFF00) | '/');
        set_al(d, 0);
    } else {
        set_al(d, (c->r[R_AX].w & 0xFF) == 1 ? 0 : 0xFF);
    }
    return 0;
}

// The United States' country information, DOS's 34-byte block: the date's order, the currency, the
// separators, and the case map's far address.
static void country_info(struct dos16 *d, uint8_t *p) {
    memset(p, 0, 34);
    p[0] = 0;                                          // month, day, year
    p[2] = '$';
    p[7] = ',';
    p[9] = '.';
    p[11] = '-';
    p[13] = ':';
    p[15] = 0;                                         // the currency symbol before the amount
    p[16] = 2;                                         // decimal places
    p[17] = 0;                                         // 12-hour clock
    p[18] = 0xCB;                                      // the case map: a RETF
    p[19] = 0;
    p[20] = (uint8_t)(DOS16_DATA_SEG & 0xFF);
    p[21] = (uint8_t)(DOS16_DATA_SEG >> 8);
    p[22] = ',';
    (void)d;
}

static int f38(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    if ((c->r[R_AX].w & 0xFF) != 0 || c->r[R_DX].w == 0xFFFF) return ok(d);   // setting it: kept as it is
    uint8_t *p = cpu16_ptr(c, c->sreg[S_DS], c->r[R_DX].w, 34, 1);
    if (!p) return -1;
    country_info(d, p);
    p[18] = (uint8_t)DOS16_CASEMAP_OFF;
    p[19] = (uint8_t)(DOS16_CASEMAP_OFF >> 8);
    c->r[R_BX].w = 1;
    c->r[R_AX].w = 1;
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
    uint16_t largest = 0;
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
static int f58(struct dos16 *d) {                      // the allocation strategy: first fit, and it stays
    struct cpu16 *c = &d->cpu;
    uint8_t al = (uint8_t)c->r[R_AX].w;
    if (al == 0) c->r[R_AX].w = 0;
    else if (al == 2) set_al(d, 0);                    // no upper memory linked
    else if (al != 1 && al != 3) return fail(d, E_FUNC);
    return ok(d);
}
static int f52(struct dos16 *d) {                      // the list of lists
    d->cpu.sreg[S_ES] = DOS16_DATA_SEG;
    d->cpu.r[R_BX].w = DOS16_LOL_OFF;
    return 0;
}
static int f62(struct dos16 *d) { d->cpu.r[R_BX].w = d->psp; return 0; }
static int f63(struct dos16 *d) {                      // the DBCS lead-byte table: none
    struct cpu16 *c = &d->cpu;
    if ((c->r[R_AX].w & 0xFF) != 0) return fail(d, E_FUNC);
    c->sreg[S_DS] = DOS16_DATA_SEG;
    c->r[R_SI].w = DOS16_DBCS_OFF;
    set_al(d, 0);
    return ok(d);
}

// Extended country information (code page 437, the United States): 01h the block, 02h/04h/05h/06h/
// 07h a table's far address after its id, 20h-22h a character, a counted string or an ASCIIZ one
// in capitals.
static int f65(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t al = (uint8_t)c->r[R_AX].w;
    if (al >= 0x20 && al <= 0x22) {
        const uint8_t *up = d->mem + at(DOS16_DATA_SEG, DOS16_UPPER_OFF + 2);
        uint8_t *p;
        unsigned n = al == 0x21 ? c->r[R_CX].w : al == 0x20 ? 0 : 0xFFFF;
        if (al == 0x20) {
            uint8_t ch = (uint8_t)c->r[R_DX].w;
            ch = ch >= 'a' && ch <= 'z' ? (uint8_t)(ch - 32) : ch >= 0x80 ? up[ch - 0x80] : ch;
            c->r[R_DX].w = (uint16_t)((c->r[R_DX].w & 0xFF00) | ch);
            return ok(d);
        }
        for (unsigned i = 0; i < n; i++) {
            if (!(p = cpu16_ptr(c, c->sreg[S_DS], (uint16_t)(c->r[R_DX].w + i), 1, 1))) return -1;
            if (al == 0x22 && !*p) break;
            if (*p >= 'a' && *p <= 'z') *p = (uint8_t)(*p - 32);
            else if (*p >= 0x80) *p = up[*p - 0x80];
        }
        return ok(d);
    }
    unsigned cx = c->r[R_CX].w;
    uint8_t *p = cpu16_ptr(c, c->sreg[S_ES], c->r[R_DI].w, cx < 5 ? 5 : cx > 41 ? 41 : cx, 1);
    if (!p) return -1;
    uint16_t table;
    switch (al) {
    case 0x01: {
        if (cx < 5) return fail(d, E_FUNC);
        uint8_t info[41];
        info[0] = 1;
        info[1] = 38;
        info[2] = 0;
        info[3] = 1; info[4] = 0;                          // the country, 1
        info[5] = 0xB5; info[6] = 0x01;                    // the code page, 437
        country_info(d, info + 7);
        info[7 + 18] = (uint8_t)DOS16_CASEMAP_OFF;
        info[7 + 19] = (uint8_t)(DOS16_CASEMAP_OFF >> 8);
        unsigned n = cx < sizeof info ? cx : sizeof info;
        memcpy(p, info, n);
        c->r[R_CX].w = (uint16_t)n;
        return ok(d);
    }
    case 0x02: case 0x04: table = DOS16_UPPER_OFF; break;
    case 0x05: table = DOS16_TERM_OFF; break;
    case 0x06: table = DOS16_COLLATE_OFF; break;
    case 0x07: table = DOS16_DBCS_OFF; break;
    default: return fail(d, E_FUNC);
    }
    if (cx < 5) return fail(d, E_FUNC);
    p[0] = al;
    p[1] = (uint8_t)table;
    p[2] = (uint8_t)(table >> 8);
    p[3] = (uint8_t)DOS16_DATA_SEG;
    p[4] = (uint8_t)(DOS16_DATA_SEG >> 8);
    c->r[R_CX].w = 5;
    return ok(d);
}

static int f66(struct dos16 *d) {                      // the code page: 437, and it stays
    struct cpu16 *c = &d->cpu;
    if ((c->r[R_AX].w & 0xFF) == 1) {
        c->r[R_BX].w = c->r[R_DX].w = 437;
        return ok(d);
    }
    return (c->r[R_AX].w & 0xFF) == 2 ? ok(d) : fail(d, E_FUNC);
}

// The functions by AH; a gap is dosfs16.c's (files, folders, finds, the clock) or, failing that,
// stops the program naming the function.
static int (*const g_fn[256])(struct dos16 *) = {
    [0x00] = f00, [0x01] = f01, [0x02] = f02, [0x06] = f06, [0x07] = f07, [0x08] = f07, [0x09] = f09,
    [0x0A] = f0a, [0x0B] = f0b, [0x0C] = f0c, [0x0D] = f0d, [0x25] = f25, [0x30] = f30, [0x33] = f33,
    [0x34] = f34, [0x35] = f35, [0x37] = f37, [0x38] = f38, [0x3C] = f3c, [0x3D] = f3c, [0x3E] = f3e,
    [0x3F] = f3f, [0x40] = f3f, [0x42] = f42, [0x44] = f44, [0x45] = f45, [0x46] = f46, [0x48] = f48,
    [0x49] = f49, [0x4A] = f4a, [0x4C] = f4c, [0x4D] = f4d, [0x50] = f50, [0x51] = f62, [0x52] = f52, [0x57] = f57,
    [0x58] = f58, [0x5B] = f3c, [0x62] = f62, [0x63] = f63, [0x65] = f65, [0x66] = f66, [0x67] = f67,
    [0x6C] = f3c,
};

int dos16_int21(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t ah = (uint8_t)(c->r[R_AX].w >> 8);
    if (g_fn[ah]) return g_fn[ah](d);
    int r = w16_dos_file(c);
    if (r == 0) {
        bios16_ret_flag(d, F_CF, (c->flags & F_CF) != 0);
        return 0;
    }
    if (c->fault) return -1;
    char why[64];
    snprintf(why, sizeof why, "INT 21h function %02Xh is not implemented", ah);
    cpu16_set_fault(c, FAULT_INT, why);
    return -1;
}
