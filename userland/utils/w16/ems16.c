// ems16.c -- LIM EMS 4.0 as EMM386 gave it (docs/design/dos-design.md, stage 5): expanded memory in
// 16 KiB pages a program maps, four at a time, into a 64 KiB page frame at E000h -- what a game's
// overlay manager and many a real-mode game's caches used before XMS and DPMI. INT 67h, AH the
// function, AH 00h on success or the LIM error code.
//
// Found the two ways programs look: INT 67h's vector segment holds a device header whose name, at
// offset 0Ah, is EMMXXXX0 (the header is the BIOS segment's first bytes, since the vector's stub lives
// there), and INT 21h 3Dh opens EMMXXXX0 as a character device (dos16.c) that IOCTL 4400h and 4407h
// answer as NUL's. With the setting off there is no driver: the vector stays 0000:0000 and the name
// opens nothing.
//
// MAPPING IS COPY-ON-MAP. The frame is the ordinary memory at E000:0000 -- what real mode, a DPMI
// program's selector over the first megabyte and the JIT's translated stores all reach without a
// trap -- and mapping a page copies the frame's old page back to its own logical page, then the new
// one in. A window over cpu16's memory (as the planar VGA's) would make every access to E000h a call
// and leave the JIT's flat stores to trap it too; 16 KiB copied per map is far cheaper than that for a
// game that maps a few pages a frame. THE TRAP: a page mapped at two frame pages at once is two copies
// that no longer agree after a write (LIM allows the alias; no game is known to lean on it); and any
// call that reads or writes the pages' own storage (57h, a reallocation) first writes the frame back
// (sync()), and after writing storage reloads what is mapped (reload()).
//
// The pages come from the arena (lin16.c) under the machine's one extended-memory budget
// (dosmach16.c), so XMS, DPMI and EMS together never pass the setting's megabytes. 55h/56h (map and
// jump/call), the alternate map register sets (5Bh) and the OS functions (5Dh) answer "not
// supported" (84h), as does VCPI's DEh: a DOS extender then takes DPMI.
#include "dos16.h"
#include "dossnap16.h"
#include "lin16.h"

#include <stdlib.h>
#include <string.h>

#define PAGE 0x4000u
#define NPHYS 4u
#define MAX_HANDLES 255u
#define FRAME_LIN ((uint32_t)DOS16_EMS_FRAME * 16u)
#define HDR_OFF 0x0000u               // F000:0000: the device header, its name at 0Ah
#define MAP_BYTES (NPHYS * 4u)        // 4Eh's array: a handle and a page a physical page

enum { E_INTERNAL = 0x80, E_HANDLE = 0x83, E_FUNC = 0x84, E_NO_HANDLES = 0x85, E_SAVE = 0x86, E_TOTAL = 0x87,
       E_FREE = 0x88, E_ZERO = 0x89, E_LOGICAL = 0x8A, E_PHYS = 0x8B, E_SAVED = 0x8D, E_NOT_SAVED = 0x8E,
       E_SUBFN = 0x8F, E_OVERLAP = 0x92, E_REGION = 0x93, E_OFFSET = 0x95, E_LENGTH = 0x96, E_XOVERLAP = 0x97,
       E_TYPE = 0x98, E_ATTR = 0x91, E_NAME_NONE = 0xA0, E_NAME_DUP = 0xA1, E_WRAP = 0xA2, E_ARRAY = 0xA3 };

struct ems_handle {
    uint8_t used, saved;
    char name[8];
    uint32_t pages;
    uint8_t *mem;                     // pages * 16 KiB of the arena, NULL with none
    uint16_t save[NPHYS][2];          // 47h's map: handle and page, FFFFh unmapped
};
struct dos16_ems {
    struct ems_handle h[MAX_HANDLES];
    struct { uint16_t handle, page; uint8_t on; } map[NPHYS];
};

static uint8_t *frame(struct dos16 *d, unsigned p) { return d->mem + FRAME_LIN + p * PAGE; }

static void copy_in(struct dos16 *d, uint8_t *to, const uint8_t *from, uint32_t n) {
    if (d->cpu.jit_lines) cpu16_jit_store(&d->cpu, to, n);   // code translated from these bytes is stale
    memmove(to, from, n);
}

// Physical page p's contents back to its logical page.
static void flush(struct dos16 *d, unsigned p) {
    struct dos16_ems *e = d->ems;
    if (!e->map[p].on) return;
    struct ems_handle *h = &e->h[e->map[p].handle];
    if (h->mem && e->map[p].page < h->pages) memcpy(h->mem + (uint32_t)e->map[p].page * PAGE, frame(d, p), PAGE);
}

static void sync(struct dos16 *d) { for (unsigned p = 0; p < NPHYS; p++) flush(d, p); }

// Physical page p shows its logical page's storage again.
static void reload(struct dos16 *d, unsigned p) {
    struct dos16_ems *e = d->ems;
    if (!e->map[p].on) return;
    struct ems_handle *h = &e->h[e->map[p].handle];
    if (h->mem && e->map[p].page < h->pages) copy_in(d, frame(d, p), h->mem + (uint32_t)e->map[p].page * PAGE, PAGE);
}

// Physical page p shows `page` of `handle` (page FFFFh: nothing). The handle is known good.
static int map(struct dos16 *d, unsigned p, uint16_t handle, uint16_t page) {
    struct dos16_ems *e = d->ems;
    if (p >= NPHYS) return E_PHYS;
    if (page != 0xFFFF && page >= e->h[handle].pages) return E_LOGICAL;
    flush(d, p);
    if (page == 0xFFFF) { e->map[p].on = 0; return 0; }
    // Mapped elsewhere already: that copy is the newer, so it goes back first.
    for (unsigned q = 0; q < NPHYS; q++)
        if (q != p && e->map[q].on && e->map[q].handle == handle && e->map[q].page == page) flush(d, q);
    e->map[p].handle = handle;
    e->map[p].page = page;
    e->map[p].on = 1;
    copy_in(d, frame(d, p), e->h[handle].mem + (uint32_t)page * PAGE, PAGE);
    return 0;
}

void ems16_free(struct dos16 *d) {
    struct dos16_ems *e = d->ems;
    if (!e) return;
    for (unsigned i = 0; i < MAX_HANDLES; i++) if (e->h[i].mem) lin16_free(e->h[i].mem);
    free(e);
    d->ems = 0;
    d->ext_held[DOS16_EXT_EMS] = 0;
}

void ems16_install(struct dos16 *d, int on) {
    uint8_t *bios = d->mem + DOS16_BIOS_SEG * 16u;
    ems16_free(d);
    memset(bios + HDR_OFF, 0, 0x14);
    d->mem[0x67 * 4] = d->mem[0x67 * 4 + 1] = d->mem[0x67 * 4 + 2] = d->mem[0x67 * 4 + 3] = 0;
    if (!on || !(d->ems = calloc(1, sizeof *d->ems))) return;
    d->ems->h[0].used = 1;                            // handle 0, the system's, with no pages
    // A character device's header: no next (FFFF:FFFF), IOCTL supported, strategy and interrupt a RETF.
    static const uint8_t hdr[0x14] = { 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0xC0, 0x12, 0x00, 0x12, 0x00,
                                       'E', 'M', 'M', 'X', 'X', 'X', 'X', '0', 0xCB, 0x00 };
    memcpy(bios + HDR_OFF, hdr, sizeof hdr);
    uint16_t stub = (uint16_t)(0x0100u + 0x67u * 5u);   // bios16.c's stub for vector 67h
    d->mem[0x67 * 4] = (uint8_t)stub;
    d->mem[0x67 * 4 + 1] = (uint8_t)(stub >> 8);
    d->mem[0x67 * 4 + 2] = (uint8_t)DOS16_BIOS_SEG;
    d->mem[0x67 * 4 + 3] = (uint8_t)(DOS16_BIOS_SEG >> 8);
}

int ems16_is_device(const struct dos16 *d, const char *name) {
    if (!d->ems) return 0;
    const char *b = name;
    for (const char *p = name; *p; p++) if (*p == '\\' || *p == '/' || *p == ':') b = p + 1;
    static const char dev[] = "EMMXXXX0";
    unsigned i = 0;
    for (; i < 8 && b[i]; i++) if ((b[i] >= 'a' && b[i] <= 'z' ? b[i] - 32 : b[i]) != dev[i]) return 0;
    return i == 8 && (!b[8] || b[8] == '.');
}

// --- the calls -------------------------------------------------------------------------------

#define AH(c) ((uint8_t)((c)->r[R_AX].w >> 8))
#define AL(c) ((uint8_t)(c)->r[R_AX].w)
static void set_ah(struct cpu16 *c, uint8_t v) { c->r[R_AX].w = (uint16_t)((c->r[R_AX].w & 0x00FF) | v << 8); }
static void set_al(struct cpu16 *c, uint8_t v) { c->r[R_AX].w = (uint16_t)((c->r[R_AX].w & 0xFF00) | v); }
static int done(struct cpu16 *c, int err) { set_ah(c, (uint8_t)err); return 0; }

static struct ems_handle *handle(struct dos16 *d, uint16_t h) {
    return h < MAX_HANDLES && d->ems->h[h].used ? &d->ems->h[h] : 0;
}

static uint32_t free_pages(const struct dos16 *d) { return dos16_ext_largest(d) / PAGE; }
static uint32_t total_pages(const struct dos16 *d) {
    return (d->ext_held[DOS16_EXT_EMS] + dos16_ext_room(d)) / PAGE;
}

// The pages of handle h become n: grown or shrunk, the frame's copies of what goes unmapped first.
static int resize(struct dos16 *d, struct ems_handle *h, uint32_t n) {
    struct dos16_ems *e = d->ems;
    if (n == h->pages) return 0;
    if (n > h->pages) {
        uint32_t more = (n - h->pages) * PAGE;
        if (n > total_pages(d)) return E_TOTAL;
        if (more > dos16_ext_room(d)) return E_FREE;
    }
    sync(d);
    if (!n) {
        if (h->mem) lin16_free(h->mem);
        h->mem = 0;
    } else {
        uint8_t *m = h->mem ? lin16_realloc(h->mem, n * PAGE) : lin16_alloc(n * PAGE, 4096);
        if (!m) return E_FREE;
        h->mem = m;
    }
    dos16_ext_held(d, DOS16_EXT_EMS, ((int64_t)n - (int64_t)h->pages) * PAGE);
    h->pages = n;
    for (unsigned p = 0; p < NPHYS; p++)
        if (e->map[p].on && &e->h[e->map[p].handle] == h && e->map[p].page >= n) e->map[p].on = 0;
    return 0;
}

static int allocate(struct dos16 *d, uint32_t n, int zero_ok) {
    struct cpu16 *c = &d->cpu;
    struct dos16_ems *e = d->ems;
    if (!n && !zero_ok) return done(c, E_ZERO);
    if (n > total_pages(d)) return done(c, E_TOTAL);
    if (n > free_pages(d)) return done(c, E_FREE);
    unsigned i = 1;
    while (i < MAX_HANDLES && e->h[i].used) i++;
    if (i == MAX_HANDLES) return done(c, E_NO_HANDLES);
    e->h[i] = (struct ems_handle){ .used = 1 };
    int err = resize(d, &e->h[i], n);
    if (err) { e->h[i].used = 0; return done(c, err); }
    c->r[R_DX].w = (uint16_t)i;
    return done(c, 0);
}

static uint8_t *ptr(struct dos16 *d, uint16_t seg, uint16_t off, uint32_t n, int write) {
    return cpu16_ptr(&d->cpu, seg, off, n, write);
}
static uint16_t g16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static void p16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

// 4Eh's map array: each physical page's handle and page, FFFFh for one unmapped.
static void map_get(struct dos16 *d, uint8_t *out) {
    for (unsigned p = 0; p < NPHYS; p++) {
        p16(out + p * 4, d->ems->map[p].on ? d->ems->map[p].handle : 0xFFFF);
        p16(out + p * 4 + 2, d->ems->map[p].on ? d->ems->map[p].page : 0xFFFF);
    }
}
static int map_set(struct dos16 *d, const uint8_t *in) {
    uint8_t copy[MAP_BYTES];
    memcpy(copy, in, sizeof copy);                    // the array may lie in the frame itself
    for (unsigned p = 0; p < NPHYS; p++) {
        uint16_t h = g16(copy + p * 4), pg = g16(copy + p * 4 + 2);
        if (h == 0xFFFF) { map(d, p, 0, 0xFFFF); continue; }
        if (!handle(d, h)) return E_ARRAY;
        int err = map(d, p, h, pg);
        if (err) return E_ARRAY;
    }
    return 0;
}

// A physical page by its number (50h 00h) or segment (4Fh, 50h 01h); -1 when it is none.
static int phys_of(uint16_t v, int by_seg) {
    if (!by_seg) return v < NPHYS ? (int)v : -1;
    if (v < DOS16_EMS_FRAME || (v - DOS16_EMS_FRAME) % (PAGE / 16) || (v - DOS16_EMS_FRAME) / (PAGE / 16) >= NPHYS) return -1;
    return (int)((v - DOS16_EMS_FRAME) / (PAGE / 16));
}

// 57h: a region of up to a megabyte between conventional memory and pages of a handle, moved or exchanged.
struct region { uint8_t type; uint16_t handle, off, seg_page; };
static int region_bytes(struct dos16 *d, const struct region *r, uint32_t len, uint8_t **out) {
    if (r->type == 0) {
        uint32_t lin = (uint32_t)r->seg_page * 16u + r->off;
        if (lin + len > 0x100000u) return E_WRAP;
        *out = d->mem + lin;
        return 0;
    }
    if (r->type != 1) return E_TYPE;
    struct ems_handle *h = handle(d, r->handle);
    if (!h) return E_HANDLE;
    if (r->off >= PAGE) return E_OFFSET;
    if (r->seg_page >= h->pages) return E_LOGICAL;
    if ((uint64_t)r->seg_page * PAGE + r->off + len > (uint64_t)h->pages * PAGE) return E_REGION;
    *out = h->mem + (uint32_t)r->seg_page * PAGE + r->off;
    return 0;
}

static int move(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    const uint8_t *s = ptr(d, c->sreg[S_DS], c->r[R_SI].w, 18, 0);
    if (!s) { c->fault = 0; return done(c, E_ARRAY); }
    uint32_t len = (uint32_t)(s[0] | s[1] << 8 | s[2] << 16 | (uint32_t)s[3] << 24);
    struct region src = { s[4], g16(s + 5), g16(s + 7), g16(s + 9) }, dst = { s[11], g16(s + 12), g16(s + 14), g16(s + 16) };
    if (len > 0x100000u) return done(c, E_LENGTH);
    sync(d);                                          // the frame's pages are their storage's newest copy
    uint8_t *from, *to;
    int err = region_bytes(d, &src, len, &from);
    if (!err) err = region_bytes(d, &dst, len, &to);
    if (err) return done(c, err);
    int overlap = from < to + len && to < from + len && len;
    if (AL(c) == 1 && overlap) return done(c, E_XOVERLAP);
    if (AL(c) == 0) copy_in(d, to, from, len);
    else {
        for (uint32_t i = 0; i < len; i++) { uint8_t t = from[i]; from[i] = to[i]; to[i] = t; }
        if (d->cpu.jit_lines) { cpu16_jit_store(&d->cpu, from, len); cpu16_jit_store(&d->cpu, to, len); }
    }
    // Each mapped frame page is now stale on one side: one a written conventional range covered holds
    // the newer bytes, and goes to its page; any other shows its page again, which an expanded side
    // may have changed. (A whole sync() here would undo an exchange with a mapped page.)
    for (unsigned p = 0; p < NPHYS; p++) {
        const uint8_t *f = frame(d, p);
        int covered = 0;
        if (dst.type == 0) covered |= to < f + PAGE && f < to + len;
        if (src.type == 0 && AL(c) == 1) covered |= from < f + PAGE && f < from + len;
        if (covered) flush(d, p);
        else reload(d, p);
    }
    return done(c, overlap ? E_OVERLAP : 0);
}

// dispatch-ok: one case per LIM EMS 4.0 function, a set the specification fixed in 1987.
int ems16_int67(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    struct dos16_ems *e = d->ems;
    if (!e) return done(c, E_FUNC);
    if (!c->v86) return done(c, E_INTERNAL);          // Windows has the machine (ems16_park()): nothing here
    if (d->psp == d->emm_probe_psp) d->emm_probe_psp = 0;   // it found EMS and uses it: no refusal
    uint16_t dx = c->r[R_DX].w, bx = c->r[R_BX].w;
    struct ems_handle *h;
    uint8_t *p;
    switch (AH(c)) {
    case 0x40: return done(c, 0);                     // status: working
    case 0x41: c->r[R_BX].w = DOS16_EMS_FRAME; return done(c, 0);
    case 0x42: {
        uint32_t f = free_pages(d), t = total_pages(d);
        c->r[R_BX].w = (uint16_t)(f > 0xFFFF ? 0xFFFF : f);
        c->r[R_DX].w = (uint16_t)(t > 0xFFFF ? 0xFFFF : t);
        return done(c, 0);
    }
    case 0x43: return allocate(d, bx, 0);
    case 0x5A: return AL(c) <= 1 ? allocate(d, bx, 1) : done(c, E_SUBFN);   // standard or raw: both 16 KiB
    case 0x44:
        if (!handle(d, dx)) return done(c, E_HANDLE);
        return done(c, map(d, AL(c), dx, bx));
    case 0x45:
        if (!(h = handle(d, dx))) return done(c, E_HANDLE);
        if (h->saved) return done(c, E_SAVE);
        resize(d, h, 0);
        if (dx) *h = (struct ems_handle){ 0 };        // handle 0 stays, with no pages
        else memset(h->name, 0, sizeof h->name);
        return done(c, 0);
    case 0x46: set_al(c, 0x40); return done(c, 0);    // version 4.0
    case 0x47:
        if (!(h = handle(d, dx))) return done(c, E_HANDLE);
        if (h->saved) return done(c, E_SAVED);
        for (unsigned q = 0; q < NPHYS; q++) {
            h->save[q][0] = e->map[q].on ? e->map[q].handle : 0xFFFF;
            h->save[q][1] = e->map[q].on ? e->map[q].page : 0xFFFF;
        }
        h->saved = 1;
        return done(c, 0);
    case 0x48: {
        if (!(h = handle(d, dx))) return done(c, E_HANDLE);
        if (!h->saved) return done(c, E_NOT_SAVED);
        uint8_t m[MAP_BYTES];
        for (unsigned q = 0; q < NPHYS; q++) { p16(m + q * 4, h->save[q][0]); p16(m + q * 4 + 2, h->save[q][1]); }
        h->saved = 0;
        return done(c, map_set(d, m) ? E_SAVE : 0);
    }
    case 0x4B: {
        unsigned n = 0;
        for (unsigned i = 0; i < MAX_HANDLES; i++) n += e->h[i].used;
        c->r[R_BX].w = (uint16_t)n;
        return done(c, 0);
    }
    case 0x4C:
        if (!(h = handle(d, dx))) return done(c, E_HANDLE);
        c->r[R_BX].w = (uint16_t)h->pages;
        return done(c, 0);
    case 0x4D: {
        unsigned n = 0;
        for (unsigned i = 0; i < MAX_HANDLES; i++) {
            if (!e->h[i].used) continue;
            if (!(p = ptr(d, c->sreg[S_ES], (uint16_t)(c->r[R_DI].w + n * 4), 4, 1))) { c->fault = 0; return done(c, E_ARRAY); }
            p16(p, (uint16_t)i);
            p16(p + 2, (uint16_t)e->h[i].pages);
            n++;
        }
        c->r[R_BX].w = (uint16_t)n;
        return done(c, 0);
    }
    case 0x4E: {
        uint8_t al = AL(c);
        if (al == 3) { set_al(c, MAP_BYTES); return done(c, 0); }
        if (al > 3) return done(c, E_SUBFN);
        if (al == 0 || al == 2) {
            if (!(p = ptr(d, c->sreg[S_ES], c->r[R_DI].w, MAP_BYTES, 1))) { c->fault = 0; return done(c, E_ARRAY); }
            map_get(d, p);
        }
        if (al == 1 || al == 2) {
            if (!(p = ptr(d, c->sreg[S_DS], c->r[R_SI].w, MAP_BYTES, 0))) { c->fault = 0; return done(c, E_ARRAY); }
            return done(c, map_set(d, p));
        }
        return done(c, 0);
    }
    case 0x4F: {                                      // a partial map: the frame pages a list names
        uint8_t al = AL(c);
        if (al == 2) {                                // its size: a count word, then 6 bytes a page
            if (bx > NPHYS) return done(c, E_PHYS);
            set_al(c, (uint8_t)(2 + bx * 6));
            return done(c, 0);
        }
        if (al == 0) {
            const uint8_t *in = ptr(d, c->sreg[S_DS], c->r[R_SI].w, 2, 0);
            if (!in) { c->fault = 0; return done(c, E_ARRAY); }
            uint16_t n = g16(in);
            if (n > NPHYS) return done(c, E_PHYS);
            uint8_t list[2 + NPHYS * 2];
            memcpy(list, in, 2);
            if (n && !(in = ptr(d, c->sreg[S_DS], (uint16_t)(c->r[R_SI].w + 2), n * 2u, 0))) { c->fault = 0; return done(c, E_ARRAY); }
            if (n) memcpy(list + 2, in, n * 2u);
            if (!(p = ptr(d, c->sreg[S_ES], c->r[R_DI].w, 2u + n * 6u, 1))) { c->fault = 0; return done(c, E_ARRAY); }
            p16(p, n);
            for (unsigned k = 0; k < n; k++) {
                int q = phys_of(g16(list + 2 + k * 2), 1);
                if (q < 0) return done(c, E_PHYS);
                p16(p + 2 + k * 6, g16(list + 2 + k * 2));
                p16(p + 4 + k * 6, e->map[q].on ? e->map[q].handle : 0xFFFF);
                p16(p + 6 + k * 6, e->map[q].on ? e->map[q].page : 0xFFFF);
            }
            return done(c, 0);
        }
        if (al == 1) {
            const uint8_t *in = ptr(d, c->sreg[S_DS], c->r[R_SI].w, 2, 0);
            if (!in) { c->fault = 0; return done(c, E_ARRAY); }
            uint16_t n = g16(in);
            if (n > NPHYS) return done(c, E_ARRAY);
            uint8_t arr[NPHYS * 6];
            if (n && !(in = ptr(d, c->sreg[S_DS], (uint16_t)(c->r[R_SI].w + 2), n * 6u, 0))) { c->fault = 0; return done(c, E_ARRAY); }
            if (n) memcpy(arr, in, n * 6u);
            for (unsigned k = 0; k < n; k++) {
                int q = phys_of(g16(arr + k * 6), 1);
                uint16_t hh = g16(arr + k * 6 + 2), pg = g16(arr + k * 6 + 4);
                if (q < 0 || (hh != 0xFFFF && !handle(d, hh))) return done(c, E_ARRAY);
                if (map(d, (unsigned)q, hh == 0xFFFF ? 0 : hh, hh == 0xFFFF ? 0xFFFF : pg)) return done(c, E_ARRAY);
            }
            return done(c, 0);
        }
        return done(c, E_SUBFN);
    }
    case 0x50: {                                      // map several: CX pairs of (logical, physical)
        uint8_t al = AL(c);
        uint16_t n = c->r[R_CX].w;
        if (al > 1) return done(c, E_SUBFN);
        if (!handle(d, dx)) return done(c, E_HANDLE);
        if (n > NPHYS) return done(c, E_PHYS);
        uint8_t arr[NPHYS * 4];
        const uint8_t *in = n ? ptr(d, c->sreg[S_DS], c->r[R_SI].w, n * 4u, 0) : 0;
        if (n && !in) { c->fault = 0; return done(c, E_ARRAY); }
        if (n) memcpy(arr, in, n * 4u);
        for (unsigned k = 0; k < n; k++) {
            int q = phys_of(g16(arr + k * 4 + 2), al == 1);
            if (q < 0) return done(c, E_PHYS);
            int err = map(d, (unsigned)q, dx, g16(arr + k * 4));
            if (err) return done(c, err);
        }
        return done(c, 0);
    }
    case 0x51: {
        if (!(h = handle(d, dx))) return done(c, E_HANDLE);
        int err = resize(d, h, bx);
        c->r[R_BX].w = (uint16_t)h->pages;
        return done(c, err);
    }
    case 0x52:                                        // attributes: every handle is volatile
        if (!handle(d, dx)) return done(c, E_HANDLE);
        if (AL(c) == 0) { set_al(c, 0); return done(c, 0); }
        if (AL(c) == 1) return done(c, (c->r[R_BX].w & 0xFF) ? E_ATTR : 0);
        if (AL(c) == 2) { set_al(c, 0); return done(c, 0); }
        return done(c, E_SUBFN);
    case 0x53:
        if (!(h = handle(d, dx))) return done(c, E_HANDLE);
        if (AL(c) == 0) {
            if (!(p = ptr(d, c->sreg[S_ES], c->r[R_DI].w, 8, 1))) { c->fault = 0; return done(c, E_ARRAY); }
            memcpy(p, h->name, 8);
            return done(c, 0);
        }
        if (AL(c) == 1) {
            if (!(p = ptr(d, c->sreg[S_DS], c->r[R_SI].w, 8, 0))) { c->fault = 0; return done(c, E_ARRAY); }
            static const char none[8];
            if (memcmp(p, none, 8))
                for (unsigned i = 0; i < MAX_HANDLES; i++)
                    if (e->h[i].used && &e->h[i] != h && !memcmp(e->h[i].name, p, 8)) return done(c, E_NAME_DUP);
            memcpy(h->name, p, 8);
            return done(c, 0);
        }
        return done(c, E_SUBFN);
    case 0x54:
        if (AL(c) == 0) {                             // the directory: a handle and its name, 10 bytes each
            unsigned n = 0;
            for (unsigned i = 0; i < MAX_HANDLES; i++) {
                if (!e->h[i].used) continue;
                if (!(p = ptr(d, c->sreg[S_ES], (uint16_t)(c->r[R_DI].w + n * 10), 10, 1))) { c->fault = 0; return done(c, E_ARRAY); }
                p16(p, (uint16_t)i);
                memcpy(p + 2, e->h[i].name, 8);
                n++;
            }
            set_al(c, (uint8_t)n);
            return done(c, 0);
        }
        if (AL(c) == 1) {                             // a handle by its name
            if (!(p = ptr(d, c->sreg[S_DS], c->r[R_SI].w, 8, 0))) { c->fault = 0; return done(c, E_ARRAY); }
            static const char none[8];
            if (!memcmp(p, none, 8)) return done(c, E_NAME_DUP);
            for (unsigned i = 0; i < MAX_HANDLES; i++)
                if (e->h[i].used && !memcmp(e->h[i].name, p, 8)) { c->r[R_DX].w = (uint16_t)i; return done(c, 0); }
            return done(c, E_NAME_NONE);
        }
        if (AL(c) == 2) { c->r[R_BX].w = MAX_HANDLES; return done(c, 0); }
        return done(c, E_SUBFN);
    case 0x57:
        if (AL(c) > 1) return done(c, E_SUBFN);
        return move(d);
    case 0x58:                                        // the mappable pages: segment and number each
        if (AL(c) == 1) { c->r[R_CX].w = NPHYS; return done(c, 0); }
        if (AL(c) != 0) return done(c, E_SUBFN);
        if (!(p = ptr(d, c->sreg[S_ES], c->r[R_DI].w, NPHYS * 4, 1))) { c->fault = 0; return done(c, E_ARRAY); }
        for (unsigned q = 0; q < NPHYS; q++) {
            p16(p + q * 4, (uint16_t)(DOS16_EMS_FRAME + q * (PAGE / 16)));
            p16(p + q * 4 + 2, (uint16_t)q);
        }
        c->r[R_CX].w = NPHYS;
        return done(c, 0);
    case 0x59:                                        // the hardware, as EMM386 describes its own
        if (AL(c) == 1) {                             // raw pages: 16 KiB, as the standard ones
            uint32_t f = free_pages(d), t = total_pages(d);
            c->r[R_BX].w = (uint16_t)(f > 0xFFFF ? 0xFFFF : f);
            c->r[R_DX].w = (uint16_t)(t > 0xFFFF ? 0xFFFF : t);
            return done(c, 0);
        }
        if (AL(c) != 0) return done(c, E_SUBFN);
        if (!(p = ptr(d, c->sreg[S_ES], c->r[R_DI].w, 10, 1))) { c->fault = 0; return done(c, E_ARRAY); }
        p16(p, PAGE / 16);                            // a raw page in paragraphs
        p16(p + 2, 0);                                // no alternate register sets
        p16(p + 4, MAP_BYTES);                        // a context's save area
        p16(p + 6, 0);                                // no DMA register sets
        p16(p + 8, 0);                                // DMA: one channel's operation
        return done(c, 0);
    default:
        return done(c, E_FUNC);                       // 55h/56h, 5Bh-5Dh, VCPI's DEh: not here
    }
}

// Windows' 386 enhanced mode takes the machine (dosmach16.c's switch, 1605h's callback): the frame's pages
// go back to their handles, and at Windows' end come back. In between WIN386 maps E0000h as it likes and
// gives its own virtual machines EMS, so our INT 67h answers 80h -- a VM's map would copy into a page
// WIN386 has lent to another linear address. There is no Global EMM Import: what a program held before
// WIN waits, untouched, in the arena beside Windows' memory.
void ems16_park(struct dos16 *d, int parked) {
    if (!d->ems) return;
    if (parked) sync(d);
    else for (unsigned p = 0; p < NPHYS; p++) reload(d, p);
}

// EMMXXXX0's IOCTL read (INT 21h 4402h), as DOSBox's EMM386 answers it: the buffer's first byte asks.
// 01h is WIN386's: the Global EMM Import, version 1.0 -- what it must know before it takes the machine
// from an EMS driver, or it says "Unsupported expanded-memory driver". Ours names the page frame and
// only the empty system handle (ems16_park()'s frozen EMS): each of the 64 16-KiB frames of the first
// megabyte is 6 bytes from 0Ah, then UMBs (none) and the handles. Byte 18Ah's 74h is DOSBox's, its
// meaning not known. -1: not a question asked here.
#define GEMMIS_OFF 0x1000u            // F000:1000, past dosdpmi16.c's stubs
#define GEMMIS_LEN 0x19Du
int ems16_ioctl_read(struct dos16 *d, uint8_t *buf, uint16_t len) {
    if (!d->ems || !len) return -1;
    switch (buf[0]) {
    case 0x00:                                        // an ID, and no private entry point
        if (len != 6) return -1;
        memset(buf, 0, 6);
        buf[0] = 0x23;
        return 6;
    case 0x01: {
        if (len != 6) return -1;
        uint8_t *g = d->mem + DOS16_BIOS_SEG * 16u + GEMMIS_OFF;
        memset(g, 0, GEMMIS_LEN);
        g[0x00] = 0x04;                               // flags
        g[0x02] = GEMMIS_LEN & 0xFF;
        g[0x03] = GEMMIS_LEN >> 8;
        g[0x04] = 0x01;                               // version 1.0: EMS's facts only
        for (unsigned f = 0; f < 64; f++) {
            uint8_t *e = g + 0x0A + f * 6;
            unsigned in_frame = f * 0x400u >= DOS16_EMS_FRAME && f * 0x400u < DOS16_EMS_FRAME + 0x1000u;
            e[0] = in_frame ? 0x03 : 0x00;            // type: a 16-KiB page of the EMS frame, or none
            e[1] = 0xFF;                              // no owner
            e[2] = 0xFF; e[3] = in_frame ? 0x7F : 0xFF;   // no logical page
            e[4] = in_frame ? (uint8_t)(f - DOS16_EMS_FRAME / 0x400u) : 0xFF;   // its physical page
            e[5] = in_frame ? 0x00 : 0xAA;            // EMS frame, or mapped straight through
        }
        g[0x18A] = 0x74;
        g[0x18B] = 0;                                 // no UMB descriptors
        g[0x18C] = 1;                                 // one handle: the system's, no pages, no name
        uint32_t lin = DOS16_BIOS_SEG * 16u + GEMMIS_OFF;
        buf[0] = (uint8_t)lin;                        // its address, then version 1
        buf[1] = (uint8_t)(lin >> 8);
        buf[2] = (uint8_t)(lin >> 16);
        buf[3] = 0;
        buf[4] = 0x01;
        buf[5] = 0x00;
        return 6;
    }
    case 0x02:                                        // the EMS version: 4.0
        if (len != 2) return -1;
        buf[0] = 4;
        buf[1] = 0;
        return 2;
    default:
        return -1;
    }
}

// --- snapshots (dossnap16.h) ------------------------------------------------------------------
// The mapped pages are copied back to their handles' storage first: the frame is the arena's (saved
// with it) and the storage is too, so both then agree, and the restored map points at the same pages.

void ems16_snap_save(struct dos16 *d, struct snap16_w *w) {
    struct dos16_ems *e = d->ems;
    snap16_tag(w, "EMS ");
    snap16_u32(w, sizeof *e);
    snap16_u32(w, e != 0);
    if (!e) return;
    sync(d);
    struct dos16_ems *t = malloc(sizeof *t);
    if (!t) { snap16_fail(w, "no memory for the snapshot"); return; }
    memcpy(t, e, sizeof *t);
    for (unsigned i = 0; i < MAX_HANDLES; i++) t->h[i].mem = 0;
    snap16_put(w, t, sizeof *t);
    free(t);
    for (unsigned i = 0; i < MAX_HANDLES; i++)
        snap16_u32(w, snap16_arena(w, d->cpu.lin, d->cpu.lin_size, e->h[i].mem, "an EMS handle's pages"));
}

int ems16_snap_load(struct dos16 *d, struct snap16_r *r) {
    if (snap16_rtag(r, "EMS ") < 0 || snap16_rsize(r, sizeof *d->ems, "EMS") < 0) return -1;
    uint32_t on = snap16_ru32(r);
    if (r->err || !on) return r->err ? -1 : 0;
    struct dos16_ems *e = malloc(sizeof *e);
    if (!e) { snap16_bad(r, "no memory to restore the snapshot"); return -1; }
    snap16_get(r, e, sizeof *e);
    d->ems = e;
    for (unsigned i = 0; i < MAX_HANDLES; i++)
        e->h[i].mem = snap16_rarena(r, d->cpu.lin, d->cpu.lin_size, snap16_ru32(r), e->h[i].pages * PAGE);
    for (unsigned p = 0; p < NPHYS; p++)
        if (e->map[p].on && (e->map[p].handle >= MAX_HANDLES || !e->h[e->map[p].handle].used))
            snap16_bad(r, "the snapshot's EMS map is damaged");
    return r->err ? -1 : 0;
}
