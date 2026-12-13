// xms16.c -- HIMEM.SYS's XMS 3.0 driver (docs/design/dos-design.md, stage 4): extended memory as
// numbered blocks a real-mode program copies to and from, locks for their linear address, grows and
// frees -- what a DOS game's cache or overlay manager, and an extender without a DPMI host, asked of
// it. A20 is always on and the HMA is the program's to take; there are no upper memory blocks. What
// it has free is the machine's extended-memory budget, shared with DPMI and EMS (dosmach16.c).
//
// The blocks are the linear arena's (lin16.c), as DPMI's 0501h's are: a locked block's address is
// where its bytes are, and a DPMI program reaches it through a selector of that base. Entered by a far
// call to the address INT 2Fh 4310h gives, AH the function; AX 1 is success, 0 failure with BL's code.
#include "dos16.h"
#include "dosfs16.h"
#include "dossnap16.h"
#include "lin16.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define XMS_STUB 0x0880u      // F000:0880: the entry (bios16.c leaves 0800-9FFF free; dosdpmi16.c's below)

struct xblock { uint8_t *p; uint32_t kb; uint8_t locks, used; };
struct dos16_xms {
    struct xblock *b;
    unsigned n, cap;
    uint8_t hma_taken;
};

enum { E_NOT_IMPL = 0x80, E_HMA_USED = 0x91, E_HMA_NOT_TAKEN = 0x93, E_A20_ON = 0x94, E_NO_MEM = 0xA0,
       E_NO_HANDLES = 0xA1, E_BAD_HANDLE = 0xA2, E_SRC_HANDLE = 0xA3, E_SRC_OFF = 0xA4, E_DST_HANDLE = 0xA5,
       E_DST_OFF = 0xA6, E_BAD_LEN = 0xA7, E_LOCKED = 0xAB, E_LOCK_COUNT = 0xAC, E_NO_UMB = 0xB1,
       E_BAD_UMB = 0xB2 };

void xms16_stub(uint8_t *bios) {
    // A short jump first, as HIMEM's own entry had for a driver hooking it, then BOP and RETF.
    static const uint8_t entry[] = { 0xEB, 0x03, 0x90, 0x90, 0x90, 0xC4, 0xC4, DOS16_BOP_XMS, 0x00, 0xCB };
    memcpy(bios + XMS_STUB, entry, sizeof entry);
}

void xms16_free(struct dos16 *d) {
    struct dos16_xms *x = d->xms;
    if (!x) return;
    for (unsigned i = 0; i < x->n; i++) if (x->b[i].used && x->b[i].p) lin16_free(x->b[i].p);
    free(x->b);
    free(x);
    d->xms = 0;
    d->ext_held[DOS16_EXT_XMS] = 0;
}

int xms16_int2f(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    if (c->r[R_AX].w == 0x4300) {
        c->r[R_AX].w = 0x4380;                          // installed
    } else if (c->r[R_AX].w == 0x4310) {
        c->sreg[S_ES] = DOS16_BIOS_SEG;
        c->r[R_BX].w = XMS_STUB;
    }
    return 0;                                           // anything else: nobody answers, as before
}

static int done(struct cpu16 *c) { c->r[R_AX].w = 1; c->r[R_BX].w &= 0xFF00; return 0; }
static int err(struct cpu16 *c, uint8_t code) {
    c->r[R_AX].w = 0;
    c->r[R_BX].w = (uint16_t)((c->r[R_BX].w & 0xFF00) | code);
    return 0;
}

static struct xblock *handle(struct dos16 *d, uint16_t h) {
    struct dos16_xms *x = d->xms;
    if (!x || h == 0 || h > x->n || !x->b[h - 1].used) return 0;
    return &x->b[h - 1];
}

// What is free is the machine's extended-memory budget's, shared with DPMI and EMS (dosmach16.c).
static uint32_t free_kb(const struct dos16 *d) { return dos16_ext_room(d) >> 10; }
static uint32_t largest_kb(const struct dos16 *d) { return dos16_ext_largest(d) >> 10; }

static int alloc(struct dos16 *d, uint32_t kb) {
    struct cpu16 *c = &d->cpu;
    if (!d->xms && !(d->xms = calloc(1, sizeof *d->xms))) return err(c, E_NO_MEM);
    struct dos16_xms *x = d->xms;
    unsigned i = 0;
    while (i < x->n && x->b[i].used) i++;
    if (i == x->n) {
        if (x->n >= 0xFFFF) return err(c, E_NO_HANDLES);
        if (x->n == x->cap) {
            unsigned cap = x->cap ? x->cap * 2 : 16;
            struct xblock *b = realloc(x->b, cap * sizeof *b);
            if (!b) return err(c, E_NO_HANDLES);
            x->b = b;
            x->cap = cap;
        }
        x->n++;
    }
    // A zero-length block is a handle with no bytes yet, as HIMEM allowed.
    uint8_t *p = kb && kb <= largest_kb(d) ? lin16_alloc(kb * 1024u, 4096) : 0;
    if (kb && !p) {
        if (i == x->n - 1) x->n--;
        return err(c, E_NO_MEM);
    }
    x->b[i] = (struct xblock){ p, kb, 0, 1 };
    dos16_ext_held(d, DOS16_EXT_XMS, (int64_t)kb * 1024);
    c->r[R_AX].w = 1;
    c->r[R_DX].w = (uint16_t)(i + 1);
    return 0;
}

static int resize(struct dos16 *d, uint16_t h, uint32_t kb) {
    struct cpu16 *c = &d->cpu;
    struct xblock *b = handle(d, h);
    if (!b) return err(c, E_BAD_HANDLE);
    if (b->locks) return err(c, E_LOCKED);
    if (kb > c->lin_size >> 10) return err(c, E_NO_MEM);   // and kb * 1024 cannot wrap
    if (kb > b->kb && kb - b->kb > free_kb(d)) return err(c, E_NO_MEM);
    if (!kb) {
        if (b->p) lin16_free(b->p);
        b->p = 0;
    } else {
        uint8_t *p = b->p ? lin16_realloc(b->p, kb * 1024u) : lin16_alloc(kb * 1024u, 4096);
        if (!p) return err(c, E_NO_MEM);
        b->p = p;
    }
    dos16_ext_held(d, DOS16_EXT_XMS, ((int64_t)kb - (int64_t)b->kb) * 1024);
    b->kb = kb;
    return done(c);
}

// The bytes a move's side names: [off, off+len) of a block, or of real-mode memory at seg:off (handle 0).
static uint8_t *side(struct dos16 *d, uint16_t h, uint32_t off, uint32_t len, int *bad_handle) {
    *bad_handle = 0;
    if (!h) {
        uint32_t lin = ((off >> 16) << 4) + (off & 0xFFFF);
        if (!len) return lin <= DOS16_MEM_SIZE ? d->mem : 0;   // nothing moved: the address checked alone
        return dos16_lin(d, lin, len);                 // the caller's, through its page tables (WIN386's)
    }
    struct xblock *b = handle(d, h);
    if (!b) { *bad_handle = 1; return 0; }
    uint32_t size = b->kb * 1024u;
    return off <= size && len <= size - off ? b->p + off : 0;
}

// 0Bh: the move structure at DS:SI -- the length, then the source's handle and offset, then the
// destination's.
static int move(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    const uint8_t *s = cpu16_ptr(c, c->sreg[S_DS], c->r[R_SI].w, 16, 0);
    if (!s) { c->fault = 0; return err(c, E_BAD_LEN); }
    uint32_t len, soff, doff;
    memcpy(&len, s, 4);
    uint16_t sh = (uint16_t)(s[4] | s[5] << 8), dh = (uint16_t)(s[10] | s[11] << 8);
    memcpy(&soff, s + 6, 4);
    memcpy(&doff, s + 12, 4);
    if (len & 1) return err(c, E_BAD_LEN);
    int bad;
    uint8_t *from = side(d, sh, soff, len, &bad);
    if (!from) return err(c, bad ? E_SRC_HANDLE : E_SRC_OFF);
    uint8_t *to = side(d, dh, doff, len, &bad);
    if (!to) return err(c, bad ? E_DST_HANDLE : E_DST_OFF);
    if (len) {
        if (c->jit_lines) cpu16_jit_store(c, to, len);
        memmove(to, from, len);
    }
    return done(c);
}

static int xms_call(struct dos16 *d);

// --trace: each call and its answer, as INT n's are (bios16.c).
int xms16_bop(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    if (!g_w16_trace) return xms_call(d);
    fprintf(g_w16_trace, "XMS AH=%02x BX=%04x DX=%04x\n", c->r[R_AX].w >> 8, c->r[R_BX].w, c->r[R_DX].w);
    int r = xms_call(d);
    fprintf(g_w16_trace, "  -> AX=%04x BX=%04x DX=%04x\n", c->r[R_AX].w, c->r[R_BX].w, c->r[R_DX].w);
    return r;
}

static int xms_call(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t ah = (uint8_t)(c->r[R_AX].w >> 8);
    uint16_t dx = c->r[R_DX].w;
    struct xblock *b;
    // dispatch-ok: one case per XMS 3.0 function, a set Microsoft fixed in 1991.
    switch (ah) {
    case 0x00:                                          // the version: 3.0, the HMA there
        c->r[R_AX].w = 0x0300;
        c->r[R_BX].w = 0x0350;
        c->r[R_DX].w = 1;
        return 0;
    case 0x01:                                          // the HMA: DOS is not in it, so the first asker's
        if (d->xms && d->xms->hma_taken) return err(c, E_HMA_USED);
        if (!d->xms && !(d->xms = calloc(1, sizeof *d->xms))) return err(c, E_HMA_USED);
        d->xms->hma_taken = 1;
        return done(c);
    case 0x02:
        if (!d->xms || !d->xms->hma_taken) return err(c, E_HMA_NOT_TAKEN);
        d->xms->hma_taken = 0;
        return done(c);
    case 0x03: case 0x05: return done(c);               // A20 on: it always is
    case 0x04: case 0x06: return done(c);               // ...and stays on, the disable answered done as
                                                        // DOSBox's is: Ultima VII's exit stops on an error
    case 0x07: return done(c);                          // A20's state: on
    case 0x08: {
        uint32_t big = largest_kb(d), all = free_kb(d);
        c->r[R_AX].w = (uint16_t)(big > 0xFFFF ? 0xFFFF : big);
        c->r[R_DX].w = (uint16_t)(all > 0xFFFF ? 0xFFFF : all);
        c->r[R_BX].w &= 0xFF00;
        return 0;
    }
    case 0x88:
        c->r[R_AX].e = largest_kb(d);
        c->r[R_DX].e = free_kb(d);
        c->r[R_CX].e = c->lin_origin + c->lin_size - 1;   // the highest address there is
        c->r[R_BX].w &= 0xFF00;
        return 0;
    case 0x09: return alloc(d, dx);
    case 0x89: return alloc(d, c->r[R_DX].e);
    case 0x0A:
        if (!(b = handle(d, dx))) return err(c, E_BAD_HANDLE);
        if (b->locks) return err(c, E_LOCKED);
        if (b->p) lin16_free(b->p);
        dos16_ext_held(d, DOS16_EXT_XMS, -(int64_t)b->kb * 1024);
        *b = (struct xblock){ 0 };
        return done(c);
    case 0x0B: return move(d);
    case 0x0C: {                                        // lock: its linear address in DX:BX
        if (!(b = handle(d, dx))) return err(c, E_BAD_HANDLE);
        if (b->locks == 0xFF) return err(c, E_LOCK_COUNT);
        b->locks++;
        uint32_t lin = b->p ? c->lin_origin + (uint32_t)(b->p - c->lin) : 0;
        c->r[R_AX].w = 1;
        c->r[R_DX].w = (uint16_t)(lin >> 16);
        c->r[R_BX].w = (uint16_t)lin;
        return 0;
    }
    case 0x0D:
        if (!(b = handle(d, dx))) return err(c, E_BAD_HANDLE);
        if (!b->locks) return err(c, 0xAA);             // not locked
        b->locks--;
        return done(c);
    case 0x0E: case 0x8E: {
        if (!(b = handle(d, dx))) return err(c, E_BAD_HANDLE);
        unsigned spare = 0xFFFFu - d->xms->n;           // the table grows: every handle not yet made
        for (unsigned i = 0; i < d->xms->n; i++) spare += !d->xms->b[i].used;
        c->r[R_AX].w = 1;
        if (ah == 0x0E) {
            c->r[R_BX].w = (uint16_t)(b->locks << 8 | (spare > 0xFF ? 0xFF : spare));
            c->r[R_DX].w = (uint16_t)(b->kb > 0xFFFF ? 0xFFFF : b->kb);
        } else {
            c->r[R_BX].w = (uint16_t)(b->locks << 8 | (c->r[R_BX].w & 0xFF));
            c->r[R_CX].w = (uint16_t)(spare > 0xFFFF ? 0xFFFF : spare);
            c->r[R_DX].e = b->kb;
        }
        return 0;
    }
    case 0x0F: return resize(d, dx, c->r[R_BX].w);
    case 0x8F: return resize(d, dx, c->r[R_BX].e);
    case 0x10: c->r[R_DX].w = 0; return err(c, E_NO_UMB);
    case 0x11: case 0x12: return err(c, E_BAD_UMB);
    default: return err(c, E_NOT_IMPL);
    }
}

// --- snapshots (dossnap16.h) ------------------------------------------------------------------

void xms16_snap_save(struct dos16 *d, struct snap16_w *w) {
    struct dos16_xms *x = d->xms;
    snap16_tag(w, "XMS ");
    snap16_u32(w, sizeof(struct xblock));
    snap16_u32(w, x ? x->n + 1 : 0);
    if (!x) return;
    snap16_put(w, &x->hma_taken, 1);
    for (unsigned i = 0; i < x->n; i++) {
        struct xblock b = x->b[i];
        snap16_u32(w, snap16_arena(w, d->cpu.lin, d->cpu.lin_size, b.p, "an XMS block"));
        b.p = 0;
        snap16_put(w, &b, sizeof b);
    }
}

int xms16_snap_load(struct dos16 *d, struct snap16_r *r) {
    if (snap16_rtag(r, "XMS ") < 0 || snap16_rsize(r, sizeof(struct xblock), "XMS") < 0) return -1;
    uint32_t n = snap16_ru32(r);
    if (r->err || !n) return r->err ? -1 : 0;
    n--;
    if (n > (r->n - r->at) / sizeof(struct xblock)) { snap16_bad(r, "the snapshot's XMS is damaged"); return -1; }
    struct dos16_xms *x = calloc(1, sizeof *x);
    if (!x || (n && !(x->b = calloc(n, sizeof *x->b)))) {
        free(x);
        snap16_bad(r, "no memory to restore the snapshot");
        return -1;
    }
    x->cap = x->n = n;
    d->xms = x;
    snap16_get(r, &x->hma_taken, 1);
    for (unsigned i = 0; i < n && !r->err; i++) {
        uint32_t p = snap16_ru32(r);
        snap16_get(r, &x->b[i], sizeof x->b[i]);
        x->b[i].p = snap16_rarena(r, d->cpu.lin, d->cpu.lin_size, p, x->b[i].kb * 1024u);
    }
    return r->err ? -1 : 0;
}
