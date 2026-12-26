// dossnap16.c -- a DOS machine saved and put back (dossnap16.h): the stream,
// struct dos16 and the CPU's tables, the order the sections go in, and the
// snapshot files of a program's folder.
//
// STRUCT DOS16 IS WRITTEN WHOLE, ITS POINTERS CLEARED FIRST, and read back over
// a fresh machine whose own pointers -- the arena, the descriptor table, the
// CPU's hooks, the VGA's window -- are put back over it. What the pointers
// held goes in sections of its own. The JIT is not saved: a restored machine
// translates again from its first block, as a new one does.
//
// THE ORDER MATTERS ON THE WAY BACK: the arena's extent list before video
// memory (which takes its top) and before the bytes; EMS saved before the
// bytes, because saving it first copies its frame back to its pages.
#include "dossnap16.h"
#include "dosfs16.h"
#include "jit16.h"
#include "lin16.h"
#include "base/uinflate.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define FORMAT 4u                           // the file's own layout; struct sizes are checked besides,
                                            // so bump it when a field moves inside an unchanged size
static const char MAGIC[8] = { 'W', '1', '6', 'D', 'S', 'N', 'A', 'P' };

// The machine's arena, for snap16_arena() and snap16_rarena().
static uint32_t arena(struct snap16_w *w, const struct dos16 *d, const void *p, const char *what) {
    return snap16_arena(w, d->cpu.lin, d->cpu.lin_size, p, what);
}
static uint8_t *rarena(struct snap16_r *r, struct dos16 *d, uint32_t v, uint32_t len) {
    return snap16_rarena(r, d->cpu.lin, d->cpu.lin_size, v, len);
}

// --- the CPU's own pointers ----------------------------------------------------------------------

// Where a segment register's cached descriptor (segc[]) points: which of the CPU's own descriptors.
enum { SEG_NONE, SEG_RM, SEG_RM_TMP, SEG_GDT40, SEG_LDT, SEG_DESC };

static uint32_t seg_code(struct snap16_w *w, const struct cpu16 *c, int s) {
    const struct cpu16_desc *p = c->segc[s];
    if (!p) return SEG_NONE;
    if (p == &c->rm[s]) return SEG_RM;
    if (p == &c->rm_tmp) return SEG_RM_TMP;
    if (p == c->gdt40) return SEG_GDT40;
    if (p == &c->ldt) return SEG_LDT;
    if (c->desc && p >= c->desc && p < c->desc + CPU16_MAX_DESC) return SEG_DESC + (uint32_t)(p - c->desc);
    snap16_fail(w, "a segment register's descriptor is not one of the CPU's");
    return SEG_NONE;
}

static const struct cpu16_desc *seg_from(struct snap16_r *r, struct cpu16 *c, int s, uint32_t v) {
    switch (v) {
    case SEG_NONE: return 0;
    case SEG_RM: return &c->rm[s];
    case SEG_RM_TMP: return &c->rm_tmp;
    case SEG_GDT40: return c->gdt40;
    case SEG_LDT: return &c->ldt;
    }
    if (v - SEG_DESC >= CPU16_MAX_DESC) { snap16_bad(r, "a segment register names no descriptor"); return 0; }
    return &c->desc[v - SEG_DESC];
}

// The fields of struct dos16 that hold a host pointer, cleared in `t` (a copy) so none reaches the file.
static void clear_pointers(struct dos16 *t) {
    struct cpu16 *c = &t->cpu;
    c->desc = 0;
    c->gdt40 = 0;
    c->thunk = 0;
    c->intr = 0;
    c->io = 0;
    c->bop = 0;
    c->user = 0;
    c->tick = 0;
    c->lin = 0;
    for (int i = 0; i < CPU16_MMIO_SLOTS; i++) c->mmio[i].rd = 0, c->mmio[i].wr = 0;
    for (int s = 0; s < CPU16_SREGS; s++) { c->segc[s] = 0; c->rm[s].base = 0; }
    c->rm_tmp.base = 0;
    c->ldt.base = 0;
    c->fetch_host = 0;
    c->jit = 0;
    c->jit_lines = 0;
    c->jit_smc = 0;
    c->jit_from = 0;
    t->mem = 0;
    t->shells = 0;
    t->boot_path = t->boot_tail = t->boot_line = 0;
    t->sb.opl = 0;
    t->sb.midi = 0;
    t->sb.midi_sf2 = 0;
    t->keyb.comp = 0;
    t->ln.prompt = 0;
    t->hist = 0;
    t->dpmi = 0;
    t->voodoo = 0;
    t->xms = 0;
    t->ems = 0;
    t->pic_to = 0;
}

static void save_desc(struct snap16_w *w, const struct dos16 *d, const struct cpu16_desc *x, const char *what) {
    struct cpu16_desc t = *x;
    t.base = 0;
    snap16_put(w, &t, sizeof t);
    snap16_u32(w, arena(w, d, x->base, what));
}

static void load_desc(struct snap16_r *r, struct dos16 *d, struct cpu16_desc *x) {
    snap16_get(r, x, sizeof *x);
    x->base = rarena(r, d, snap16_ru32(r), (x->flags & CPU16_DF_LIN) ? 0 : 1);
}

void dossnap16_table_save(struct dos16 *d, struct snap16_w *w, const struct cpu16_desc *table) {
    static const struct cpu16_desc none;
    uint32_t used = 0;
    for (unsigned i = 0; i < CPU16_MAX_DESC; i++) used += memcmp(&table[i], &none, sizeof none) != 0;
    snap16_u32(w, used);
    for (unsigned i = 0; i < CPU16_MAX_DESC; i++)
        if (memcmp(&table[i], &none, sizeof none)) {
            snap16_u32(w, i);
            save_desc(w, d, &table[i], "a selector");
        }
}

int dossnap16_table_load(struct dos16 *d, struct snap16_r *r, struct cpu16_desc *table) {
    memset(table, 0, CPU16_MAX_DESC * sizeof *table);
    uint32_t used = snap16_ru32(r);
    for (uint32_t k = 0; k < used && !r->err; k++) {
        uint32_t i = snap16_ru32(r);
        if (i >= CPU16_MAX_DESC) { snap16_bad(r, "the snapshot names a selector past the table"); break; }
        load_desc(r, d, &table[i]);
    }
    return r->err ? -1 : 0;
}

// --- the machine --------------------------------------------------------------------------------

int dos16_save(struct dos16 *d, struct snap16_w *w) {
    struct cpu16 *c = &d->cpu;
    if (d->in_slice || c->depth) {
        snap16_fail(w, "the machine is in the middle of an instruction");
        return -1;
    }
    cpu16_pg_commit(c);                               // paging's bounce buffers into memory first
    cpu16_x87_park(c);                                // the x87's state into its image
    snap16_tag(w, "DOS1");
    snap16_u32(w, sizeof *d);
    snap16_u32(w, sizeof *c);
    struct dos16 *t = malloc(sizeof *t);
    if (!t) { snap16_fail(w, "no memory for the snapshot"); return -1; }
    memcpy(t, d, sizeof *t);
    clear_pointers(t);
    snap16_put(w, t, sizeof *t);
    free(t);
    // The CPU's own descriptors' host bases, and where each segment register's cache points.
    for (int s = 0; s < CPU16_SREGS; s++) snap16_u32(w, arena(w, d, c->rm[s].base, "a segment's base"));
    snap16_u32(w, arena(w, d, c->rm_tmp.base, "a segment's base"));
    snap16_u32(w, arena(w, d, c->ldt.base, "the LDT's base"));
    for (int s = 0; s < CPU16_SREGS; s++) snap16_u32(w, seg_code(w, c, s));
    // The one hook that changes as the machine runs: a DPMI client's INT n goes to its host.
    if (c->intr && c->intr != dosdpmi16_int) snap16_fail(w, "the CPU's interrupt hook is not the DPMI host's");
    snap16_u32(w, c->intr != 0);
    if (c->gdt40 && !d->dpmi) snap16_fail(w, "selector 0040h belongs to nothing");
    snap16_u32(w, c->gdt40 != 0);                     // the DPMI client's BDA selector (dosdpmi16.c)
    // The strings and lists struct dos16 points at.
    snap16_str(w, d->boot_path);
    snap16_str(w, d->boot_tail);
    snap16_str(w, d->boot_line);
    snap16_str(w, d->ln.prompt);
    snap16_u32(w, (uint32_t)d->nhist);
    for (int i = 0; i < d->nhist; i++) snap16_str(w, d->hist[i]);
    snap16_u32(w, d->keyb.ncomp);
    snap16_put(w, d->keyb.comp, d->keyb.ncomp * sizeof *d->keyb.comp);
    // The descriptor table: the entries in use.
    snap16_tag(w, "DESC");
    dossnap16_table_save(d, w, c->desc);
    ems16_snap_save(d, w);                            // first: it puts its frame back into its pages
    xms16_snap_save(d, w);
    dosdpmi16_snap_save(d, w);
    command16_snap_save(d, w);
    dosfs16_snap_save(w);
    sb16_snap_save(d, w);
    gus16_snap_save(d, w);
    cdrom16_snap_save(w);
    lin16_snap_save_list(w);
    voodoo16_snap_save(d, w);                         // its window an extent of the list's
    vbe16_snap_save(d, w);
    uint32_t skip_len, skip = vbe16_snap_skip(&skip_len);
    lin16_snap_save_bytes(w, skip, skip ? skip_len : 0);
    snap16_tag(w, "END!");
    return w->err ? -1 : 0;
}

static int restore(struct dos16 *d, struct snap16_r *r) {
    const char *sf2 = d->sb.midi_sf2;                 // the caller's bank, not a thing the program set
    if (dos16_init(d) < 0) { snap16_bad(r, "no memory for the DOS machine"); return -1; }
    d->sb.midi_sf2 = sf2;
    // The fresh machine's own objects go: the snapshot's take their place.
    dosdpmi16_free(d);
    xms16_free(d);
    ems16_free(d);
    command16_free(d);
    conline16_free(d);
    free(d->keyb.comp);
    d->keyb.comp = 0;
    sb16_free(d);
    if (snap16_rtag(r, "DOS1") < 0 || snap16_rsize(r, sizeof *d, "the machine") < 0 ||
        snap16_rsize(r, sizeof d->cpu, "the CPU") < 0)
        return -1;
    struct dos16 *fresh = malloc(sizeof *fresh);
    if (!fresh) { snap16_bad(r, "no memory to restore the snapshot"); return -1; }
    memcpy(fresh, d, sizeof *fresh);
    snap16_get(r, d, sizeof *d);
    struct cpu16 *c = &d->cpu, *f = &fresh->cpu;
    // The fresh machine's pointers over the saved ones (all cleared in the file); the interrupt hook,
    // which a DPMI client changes, is read below.
    c->desc = f->desc;
    c->thunk = f->thunk;
    c->io = f->io;
    c->bop = f->bop;
    c->user = d;
    c->tick = f->tick;
    c->wait_skip = f->wait_skip;                      // the host's say-so, not the program's
    c->waiting = 0;
    c->lin = f->lin;
    for (int i = 0; i < CPU16_MMIO_SLOTS; i++) c->mmio[i].rd = f->mmio[i].rd, c->mmio[i].wr = f->mmio[i].wr;
    d->mem = fresh->mem;
    d->pic_to = 0;                                    // the window asks again; an older file holds its saver's pointer
    d->pic_ready = 0;
    d->sb.midi_sf2 = fresh->sb.midi_sf2;
    int bad_arena = c->lin_size != f->lin_size || c->lin_origin != f->lin_origin;
    free(fresh);
    if (r->err) return -1;
    if (bad_arena) { snap16_bad(r, "its memory is laid out differently"); return -1; }
    // Caches made again on first use: the fetch window, the JIT's segment view, the JIT itself.
    c->x87.live = 0;
    cpu16_x87_restored(c);
    c->fetch_host = 0;
    c->fetch_sel = 0;
    c->fetch_gen = c->desc_gen - 1;
    c->jseg_valid = 0;
    for (int s = 0; s < CPU16_SREGS; s++) c->rm[s].base = rarena(r, d, snap16_ru32(r), 1);
    c->rm_tmp.base = rarena(r, d, snap16_ru32(r), 1);
    c->ldt.base = rarena(r, d, snap16_ru32(r), 1);
    uint32_t seg[CPU16_SREGS];
    for (int s = 0; s < CPU16_SREGS; s++) seg[s] = snap16_ru32(r);
    c->intr = snap16_ru32(r) ? dosdpmi16_int : 0;
    c->intr_delivers = c->intr != 0;   // these three were padding in an older snapshot
    c->jit_far = c->jit_declined = 0;
    uint32_t has_gdt40 = snap16_ru32(r);
    d->boot_path = snap16_rstr(r);
    d->boot_tail = snap16_rstr(r);
    d->boot_line = snap16_rstr(r);
    d->ln.prompt = snap16_rstr(r);
    uint32_t nhist = snap16_ru32(r);
    d->nhist = 0;
    if (!r->err && nhist > r->n - r->at) snap16_bad(r, "the snapshot's history is damaged");
    if (!r->err && nhist && !(d->hist = calloc(nhist, sizeof *d->hist))) snap16_bad(r, "no memory");
    for (uint32_t i = 0; i < nhist && !r->err; i++, d->nhist++) d->hist[i] = snap16_rstr(r);
    uint32_t ncomp = snap16_ru32(r);
    d->keyb.ncomp = 0;
    if (!r->err && ncomp > (r->n - r->at) / sizeof *d->keyb.comp) snap16_bad(r, "the snapshot's keyboard is damaged");
    if (!r->err && ncomp) {
        if (!(d->keyb.comp = malloc(ncomp * sizeof *d->keyb.comp))) snap16_bad(r, "no memory");
        else {
            snap16_get(r, d->keyb.comp, ncomp * sizeof *d->keyb.comp);
            d->keyb.ncomp = ncomp;
        }
    }
    if (snap16_rtag(r, "DESC") < 0 || dossnap16_table_load(d, r, c->desc) < 0) return -1;
    if (ems16_snap_load(d, r) < 0 || xms16_snap_load(d, r) < 0 || dosdpmi16_snap_load(d, r) < 0 ||
        command16_snap_load(d, r) < 0 || dosfs16_snap_load(r) < 0 || sb16_snap_load(d, r) < 0 ||
        gus16_snap_load(d, r) < 0 || cdrom16_snap_load(r) < 0 || lin16_snap_load_list(r) < 0 || voodoo16_snap_load(d, r) < 0 ||
        vbe16_snap_load(d, r) < 0 || lin16_snap_load_bytes(r) < 0 || snap16_rtag(r, "END!") < 0)
        return -1;
    vga16_font_fill(d);
    // Pointers into what the sections made.
    c->gdt40 = 0;
    if (has_gdt40) {
        if (!d->dpmi) { snap16_bad(r, "selector 0040h belongs to nothing"); return -1; }
        dosdpmi16_snap_bda(d);
    }
    for (int s = 0; s < CPU16_SREGS; s++) {
        if (seg[s] == SEG_GDT40 && !c->gdt40) { snap16_bad(r, "a segment register names selector 0040h"); return -1; }
        c->segc[s] = seg_from(r, c, s, seg[s]);
    }
    if (r->err) return -1;
    cpu16_desc_changed(c);
    sb16_snap_rebuild(d);
    return 0;
}

int dos16_restore(struct dos16 *d, const uint8_t *state, size_t n, char *why, size_t cap) {
    struct snap16_r r = { state, n, 0, 0, "" };
    if (restore(d, &r) == 0) return 0;
    snprintf(why, cap, "%s", r.why[0] ? r.why : "the snapshot is damaged");
    // Never half a machine: a fresh one, stopped, saying why.
    dos16_init(d);
    snprintf(d->stop, sizeof d->stop, "the snapshot could not be restored: %s", why);
    d->state = DOS16_STOPPED;
    return -1;
}

// --- the files ----------------------------------------------------------------------------------

struct head {
    char magic[8];
    uint32_t format;
    uint32_t sig;                                     // the machine's layout (sig())
    int64_t when;
    char prog[9];
    uint8_t pad[3];
    uint16_t tw, th;
    uint64_t raw, packed;
};

// The public structs' sizes, folded: a snapshot from a w16 whose machine is laid out otherwise is listed
// as one this w16 cannot restore. The private structs check their own sizes as they are read.
static uint32_t sig(void) {
    const uint32_t sizes[] = { sizeof(struct dos16), sizeof(struct cpu16), sizeof(struct cpu16_desc),
                               sizeof(struct sb16), sizeof(struct vga16), sizeof(struct dos16_mouse),
                               sizeof(struct dos16_keyb), sizeof(struct dos16_line), FORMAT };
    uint32_t h = 2166136261u;
    for (unsigned i = 0; i < sizeof sizes / sizeof sizes[0]; i++) h = (h ^ sizes[i]) * 16777619u;
    return h;
}

// `px` (w x h) shrunk to tw x th by averaging the pixels each one covers, as 8-bit RGB.
static void shrink(const uint32_t *px, int w, int h, int tw, int th, uint8_t *out) {
    for (int y = 0; y < th; y++) {
        int y0 = y * h / th, y1 = (y + 1) * h / th;
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < tw; x++) {
            int x0 = x * w / tw, x1 = (x + 1) * w / tw;
            if (x1 <= x0) x1 = x0 + 1;
            uint32_t r = 0, g = 0, b = 0, n = 0;
            for (int yy = y0; yy < y1 && yy < h; yy++)
                for (int xx = x0; xx < x1 && xx < w; xx++, n++) {
                    uint32_t p = px[yy * w + xx];
                    r += p >> 16 & 0xFF;
                    g += p >> 8 & 0xFF;
                    b += p & 0xFF;
                }
            uint8_t *o = out + ((size_t)y * tw + x) * 3;
            o[0] = (uint8_t)(n ? r / n : 0);
            o[1] = (uint8_t)(n ? g / n : 0);
            o[2] = (uint8_t)(n ? b / n : 0);
        }
    }
}

static int write_all(int fd, const void *p, size_t n) {
    const uint8_t *b = p;
    while (n) {
        ssize_t k = write(fd, b, n);
        if (k <= 0) return -1;
        b += k;
        n -= (size_t)k;
    }
    return 0;
}

int dos16_snap_write(const char *file, const uint8_t *state, size_t n, const uint32_t *px, int w, int h,
                     int tw, int th, const char *prog, int64_t when, char *why, size_t cap) {
    if (tw <= 0 || th <= 0 || tw > 640 || th > 480 || !px || w <= 0 || h <= 0) {
        snprintf(why, cap, "no picture to keep with it");
        return -1;
    }
    size_t zcap = udeflate_bound(n);
    uint8_t *z = malloc(zcap), *thumb = malloc((size_t)tw * th * 3);
    size_t zn = 0;
    int rc = -1;
    char tmp[sizeof((struct dos16_snap_info *)0)->file + 8];
    snprintf(tmp, sizeof tmp, "%s.part", file);
    if (!z || !thumb) { snprintf(why, cap, "no memory to write it"); goto out; }
    if (udeflate_level_into(state, n, UINFLATE_ZLIB, UDEFLATE_FAST, z, zcap, &zn) != 0) {
        snprintf(why, cap, "it would not compress");
        goto out;
    }
    shrink(px, w, h, tw, th, thumb);
    struct head hd = { .format = FORMAT, .sig = sig(), .when = when, .tw = (uint16_t)tw, .th = (uint16_t)th,
                       .raw = n, .packed = zn };
    memcpy(hd.magic, MAGIC, sizeof MAGIC);
    snprintf(hd.prog, sizeof hd.prog, "%s", prog ? prog : "");
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { snprintf(why, cap, "%s", strerror(errno)); goto out; }
    int bad = write_all(fd, &hd, sizeof hd) < 0 || write_all(fd, thumb, (size_t)tw * th * 3) < 0 ||
              write_all(fd, z, zn) < 0;
    if (close(fd) < 0) bad = 1;
    if (bad || rename(tmp, file) < 0) {
        snprintf(why, cap, "%s", strerror(errno ? errno : EIO));
        unlink(tmp);
        goto out;
    }
    rc = 0;
out:
    free(z);
    free(thumb);
    return rc;
}

static int read_all(int fd, void *p, size_t n) {
    uint8_t *b = p;
    while (n) {
        ssize_t k = read(fd, b, n);
        if (k <= 0) return -1;
        b += k;
        n -= (size_t)k;
    }
    return 0;
}

// The header, checked: 0, or -1. `stale` set for one made by a w16 laid out otherwise.
static int read_head(int fd, struct head *hd, int *stale) {
    if (read_all(fd, hd, sizeof *hd) < 0 || memcmp(hd->magic, MAGIC, sizeof MAGIC)) return -1;
    if (!hd->tw || !hd->th || hd->tw > 640 || hd->th > 480 || hd->raw > (1ull << 31) || hd->packed > (1ull << 31))
        return -1;
    hd->prog[sizeof hd->prog - 1] = 0;
    *stale = hd->format != FORMAT || hd->sig != sig();
    return 0;
}

int dos16_snap_info(const char *file, struct dos16_snap_info *out) {
    memset(out, 0, sizeof *out);
    int fd = open(file, O_RDONLY);
    if (fd < 0) return -1;
    struct head hd;
    int stale = 0, rc = -1;
    uint8_t *rgb = 0;
    if (read_head(fd, &hd, &stale) < 0) goto out;
    size_t np = (size_t)hd.tw * hd.th;
    rgb = malloc(np * 3);
    out->thumb = malloc(np * sizeof *out->thumb);
    if (!rgb || !out->thumb || read_all(fd, rgb, np * 3) < 0) goto out;
    for (size_t i = 0; i < np; i++) out->thumb[i] = (uint32_t)rgb[i * 3] << 16 | rgb[i * 3 + 1] << 8 | rgb[i * 3 + 2];
    snprintf(out->file, sizeof out->file, "%s", file);
    snprintf(out->prog, sizeof out->prog, "%s", hd.prog);
    out->when = hd.when;
    out->tw = hd.tw;
    out->th = hd.th;
    out->stale = stale;
    rc = 0;
out:
    free(rgb);
    if (rc < 0) { free(out->thumb); out->thumb = 0; }
    close(fd);
    return rc;
}

uint8_t *dos16_snap_state(const char *file, size_t *n, char *why, size_t cap) {
    int fd = open(file, O_RDONLY);
    if (fd < 0) { snprintf(why, cap, "%s", strerror(errno)); return 0; }
    struct head hd;
    int stale = 0;
    uint8_t *z = 0, *state = 0;
    struct uinflate_scratch *sc = 0;
    if (read_head(fd, &hd, &stale) < 0) { snprintf(why, cap, "it is not a snapshot"); goto out; }
    if (stale) { snprintf(why, cap, "it was made by a different version of w16"); goto out; }
    if (lseek(fd, (off_t)((size_t)hd.tw * hd.th * 3), SEEK_CUR) < 0) { snprintf(why, cap, "it ends early"); goto out; }
    z = malloc(hd.packed ? hd.packed : 1);
    state = malloc(hd.raw ? hd.raw : 1);
    sc = malloc(sizeof *sc);
    if (!z || !state || !sc) { snprintf(why, cap, "no memory to read it"); goto fail; }
    if (read_all(fd, z, hd.packed) < 0) { snprintf(why, cap, "it ends early"); goto fail; }
    size_t got = 0;
    if (uinflate_into(z, hd.packed, UINFLATE_ZLIB, sc, state, hd.raw, &got) != 0 || got != hd.raw) {
        snprintf(why, cap, "it is damaged");
        goto fail;
    }
    *n = got;
    goto out;
fail:
    free(state);
    state = 0;
out:
    free(z);
    free(sc);
    close(fd);
    return state;
}

static int newest_first(const void *a, const void *b) {
    const struct dos16_snap_info *x = a, *y = b;
    if (x->when != y->when) return x->when < y->when ? 1 : -1;
    return strcmp(y->file, x->file);                  // the later name (ms) first within a second
}

int dos16_snap_list(const char *dir, struct dos16_snap_info **out) {
    *out = 0;
    DIR *dp = opendir(dir);
    if (!dp) return 0;
    struct dos16_snap_info *v = 0;
    int n = 0, cap = 0;
    for (struct dirent *e; (e = readdir(dp)) != 0;) {
        size_t len = strlen(e->d_name), el = strlen(DOS16_SNAP_EXT);
        if (len <= el || strcmp(e->d_name + len - el, DOS16_SNAP_EXT)) continue;
        if (n == cap) {
            int nc = cap ? cap * 2 : 8;
            struct dos16_snap_info *g = realloc(v, (size_t)nc * sizeof *g);
            if (!g) break;
            v = g;
            cap = nc;
        }
        char path[sizeof v->file];
        if (snprintf(path, sizeof path, "%s/%s", dir, e->d_name) >= (int)sizeof path) {
            fprintf(stderr, "w16: %s/%s: the path is past %zu bytes, so it is not listed\n", dir, e->d_name,
                    sizeof path - 1);
            continue;
        }
        if (dos16_snap_info(path, &v[n]) == 0) n++;
    }
    closedir(dp);
    if (n > 1) qsort(v, (size_t)n, sizeof *v, newest_first);
    *out = v;
    return n;
}

void dos16_snap_list_free(struct dos16_snap_info *v, int n) {
    for (int i = 0; i < n; i++) free(v[i].thumb);
    free(v);
}

void dos16_snap_prune(const char *dir, int keep) {
    struct dos16_snap_info *v;
    int n = dos16_snap_list(dir, &v);
    for (int i = keep; i < n; i++) unlink(v[i].file);
    dos16_snap_list_free(v, n);
}

void dos16_snap_name(const char *dir, int64_t when_ms, char *out, size_t cap) {
    for (int k = 0;; k++) {
        snprintf(out, cap, "%s/%lld%s", dir, (long long)(when_ms + k), DOS16_SNAP_EXT);
        struct stat st;
        if (stat(out, &st) != 0 || k > 1000) return;
    }
}
