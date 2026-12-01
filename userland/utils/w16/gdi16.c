// gdi16.c -- GDI's exports: the object table (DCs, bitmaps, pens,
// brushes), and the calls that draw through them. The pixel work is
// blit16.c's.
//
// HANDLES: a created object is GDI_BASE + 4 * its slot; a stock object is
// STOCK_BASE + its GetStockObject index. EACH WINDOW HAS ONE DC (made
// when first asked for), which BeginPaint and GetDC hand out with its
// state reset; a memory DC (CreateCompatibleDC) draws into the bitmap
// selected into it.
//
// A display bitmap is 32-bit host pixels (docs/design/w16-design.md's choice):
// a program treats a device-dependent bitmap as opaque, so its depth is
// GDI's business. A 1-bit bitmap keeps that it is one (`mono`), because
// the colour conversions of a mask blit depend on it.
//
// A window DC draws straight into its top-level window's client buffer
// under `lock`, at the window's place and clipped to what of it shows;
// fb_dirty then asks the main thread to repaint once the program is
// done -- when it next waits for a message.
#include "w16_internal.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include "ui/ugfx.h"

#define STOCK_BASE 0x5000      // GetStockObject(i) -> STOCK_BASE + i
#define GDI_BASE   W16_GDI_BASE
#define TRANSPARENT 1
#define OPAQUE      2
#define R2_COPYPEN  13
#define PS_NULL     5
#define BS_NULL     1

#define WHITE_BRUSH  0
#define NULL_BRUSH   5
#define WHITE_PEN    6
#define BLACK_PEN    7
#define NULL_PEN     8
#define SYSTEM_FONT  13

// The fonts -- stock, a dialog's, CreateFont's -- are font16.c's.

// --- the object table --------------------------------------------------------

// Slot `i`, or NULL past the handle space or in a block never allocated.
static struct w16_gdiobj *slot(struct w16 *w, unsigned i) {
    if (i >= W16_GDI_SLOTS || !w->gdi[i / W16_GDI_BLOCK]) return 0;
    return &w->gdi[i / W16_GDI_BLOCK][i % W16_GDI_BLOCK];
}

// The slot handle `h` names, whatever is in it.
static struct w16_gdiobj *slot_of(struct w16 *w, uint16_t h) {
    if (h < GDI_BASE || (h - GDI_BASE) % 4) return 0;
    return slot(w, (h - GDI_BASE) / 4u);
}

static struct w16_gdiobj *obj(struct w16 *w, uint16_t h, int type) {
    struct w16_gdiobj *o = slot_of(w, h);
    if (!o || o->type != type) return 0;
    if (o->screen == 2 && w->win.used) {         // CreateDC("DISPLAY") made before the main window
        o->screen = 0;
        o->hwnd = w->win.hwnd;
        o->onscreen = 1;
    }
    return o;
}

// The first free slot, a new block when every allocated one is full.
// Past the handle space, or out of memory, no object: 0, logged once.
static uint16_t new_obj(struct w16 *w, int type, struct w16_gdiobj **out) {
    for (unsigned b = 0; b < W16_GDI_SLOTS / W16_GDI_BLOCK; b++) {
        if (!w->gdi[b] && !(w->gdi[b] = calloc(W16_GDI_BLOCK, sizeof *w->gdi[b]))) break;
        for (unsigned k = 0; k < W16_GDI_BLOCK; k++) {
            struct w16_gdiobj *o = &w->gdi[b][k];
            if (o->type != GDI_FREE) continue;
            memset(o, 0, sizeof *o);
            o->type = (uint8_t)type;
            *out = o;
            return (uint16_t)(GDI_BASE + 4 * (b * W16_GDI_BLOCK + k));
        }
    }
    static int said;
    if (!said) fprintf(stderr, "w16: no GDI object free (the 16-bit handle space, or memory)\n");
    said = 1;
    *out = 0;
    return 0;
}

static int type_of(struct w16 *w, uint16_t h) {
    if (h >= STOCK_BASE && h < STOCK_BASE + 17) {
        unsigned i = h - STOCK_BASE;
        return i <= NULL_BRUSH ? GDI_BRUSH : i <= NULL_PEN ? GDI_PEN : GDI_FONT;
    }
    struct w16_gdiobj *o = slot_of(w, h);
    return o ? o->type : GDI_FREE;
}

#define MM_TEXT        1
#define MM_TWIPS       6
#define MM_ISOTROPIC   7
#define MM_ANISOTROPIC 8

// A DC's clip rectangles, and those of each state SaveDC kept, freed -- and BeginPaint's region,
// which the saved states only point at.
static void dc_clip_free(struct w16_gdiobj *dc) {
    for (int i = 0; i < dc->nsaved; i++)
        if (dc->saved[i].cliprgn) { urgn_free(dc->saved[i].cliprgn); free(dc->saved[i].cliprgn); }
    if (dc->cliprgn) { urgn_free(dc->cliprgn); free(dc->cliprgn); }
    dc->cliprgn = 0;
    if (dc->sysrgn) { urgn_free(dc->sysrgn); free(dc->sysrgn); }
    dc->sysrgn = 0;
}

void w16_gdi_paint_rgn(struct w16 *w, uint16_t hdc, struct urgn *g) {
    struct w16_gdiobj *dc = obj(w, hdc, GDI_DC);
    struct urgn *c = dc ? malloc(sizeof *c) : 0;
    if (!c) { urgn_free(g); return; }            // no region: the whole client area, as before
    if (dc->sysrgn) { urgn_free(dc->sysrgn); free(dc->sysrgn); }
    *c = *g;
    urgn_init(g);
    dc->sysrgn = c;
}

static void dc_defaults(struct w16_gdiobj *dc) {
    dc_clip_free(dc);
    free(dc->saved);
    dc->saved = 0;
    dc->nsaved = 0;
    dc->map_mode = MM_TEXT;
    dc->stretch_mode = 1;                        // BLACKONWHITE
    dc->fill_mode = 1;                           // ALTERNATE
    dc->worg[0] = dc->worg[1] = dc->vorg[0] = dc->vorg[1] = 0;
    dc->wext[0] = dc->wext[1] = dc->vext[0] = dc->vext[1] = 1;
    dc->has_clip = 0;
    dc->break_extra = dc->break_count = 0;
    dc->brush_ox = dc->brush_oy = 0;
    dc->pen = STOCK_BASE + BLACK_PEN;
    dc->brush = STOCK_BASE + WHITE_BRUSH;
    dc->font = STOCK_BASE + SYSTEM_FONT;
    dc->text = 0x000000;
    dc->bk = 0xFFFFFF;
    dc->bk_mode = OPAQUE;
    dc->rop2 = R2_COPYPEN;
    dc->text_align = 0;
    dc->cx = dc->cy = 0;
    dc->palette = 0;
}

// --- mapping: logical units to the DC's pixels ------------------------------------

// v * num / den, rounded to the nearest as GDI's MulDiv did.
static int scale(long v, long num, long den) {
    if (!den) return (int)v;
    long p = v * num, ap = p < 0 ? -p : p, ad = den < 0 ? -den : den;
    long q = (ap + ad / 2) / ad;
    return (int)((p < 0) != (den < 0) ? -q : q);
}

static int dev_x(const struct w16_gdiobj *dc, int x) {
    return scale(x - dc->worg[0], dc->vext[0], dc->wext[0]) + dc->vorg[0];
}
static int dev_y(const struct w16_gdiobj *dc, int y) {
    return scale(y - dc->worg[1], dc->vext[1], dc->wext[1]) + dc->vorg[1];
}
static int log_x(const struct w16_gdiobj *dc, int x) {
    return scale(x - dc->vorg[0], dc->wext[0], dc->vext[0]) + dc->worg[0];
}
static int log_y(const struct w16_gdiobj *dc, int y) {
    return scale(y - dc->vorg[1], dc->wext[1], dc->vext[1]) + dc->worg[1];
}

// A logical rectangle as device pixels, left above right and top above
// bottom whichever way the mapping turns the axes.
static void dev_rect(const struct w16_gdiobj *dc, int *l, int *t, int *r, int *b) {
    int x0 = dev_x(dc, *l), y0 = dev_y(dc, *t), x1 = dev_x(dc, *r), y1 = dev_y(dc, *b);
    *l = x0 < x1 ? x0 : x1;
    *r = x0 < x1 ? x1 : x0;
    *t = y0 < y1 ? y0 : y1;
    *b = y0 < y1 ? y1 : y0;
}

// A logical length along x, in pixels: a pen's width, a space's extra.
static int dev_w(const struct w16_gdiobj *dc, int v) { return scale(v, dc->vext[0], dc->wext[0]); }
static int dev_h(const struct w16_gdiobj *dc, int v) { return scale(v, dc->vext[1], dc->wext[1]); }

#define CS_OWNDC   0x0020
#define CS_CLASSDC 0x0040

// GetDC, GetWindowDC and BeginPaint: a window's DC for the program to hold until ReleaseDC or
// EndPaint. Windows handed DCs out of a cache, so one asked for while the window's own is still held --
// Paintbrush's mouse-move handler gets one inside a drag that holds another -- is ANOTHER DC: handing
// back the held one reset would take its brush and pen away mid-stroke.
uint16_t w16_gdi_take_dc(struct w16 *w, uint16_t hwnd) {
    struct w16_wnd *x = w16_wnd_get(w, hwnd);
    if (!x) return 0;
    struct w16_gdiobj *dc = obj(w, x->dc, GDI_DC);
    int own = x->cls >= 0 && x->cls < w->ncls && (w->cls[x->cls].style & (CS_OWNDC | CS_CLASSDC));
    if (own || !dc || dc->hwnd != hwnd || !dc->taken) {
        uint16_t h = w16_gdi_window_dc(w, hwnd);
        struct w16_gdiobj *d = obj(w, h, GDI_DC);
        if (d && !own) d->taken = 1;
        return h;
    }
    struct w16_gdiobj *n;
    uint16_t h = new_obj(w, GDI_DC, &n);
    if (!n) return 0;
    dc_defaults(n);
    n->hwnd = hwnd;
    n->taken = n->extra = 1;
    return h;
}

// ReleaseDC and EndPaint: the window's own DC free to be handed out again, a second one deleted.
void w16_gdi_give_dc(struct w16 *w, uint16_t hdc) {
    struct w16_gdiobj *dc = obj(w, hdc, GDI_DC);
    if (!dc || !dc->hwnd) return;
    if (dc->sysrgn) { urgn_free(dc->sysrgn); free(dc->sysrgn); dc->sysrgn = 0; }
    if (!dc->extra) { dc->taken = 0; return; }
    dc_clip_free(dc);
    free(dc->saved);
    memset(dc, 0, sizeof *dc);
}

// A taken DC back to its defaults (BeginPaint's, after WM_ERASEBKGND), unless its class keeps its state.
void w16_gdi_reset_dc(struct w16 *w, uint16_t hdc) {
    struct w16_gdiobj *dc = obj(w, hdc, GDI_DC);
    struct w16_wnd *x = dc ? w16_wnd_get(w, dc->hwnd) : 0;
    if (!x || (x->cls >= 0 && x->cls < w->ncls && (w->cls[x->cls].style & (CS_OWNDC | CS_CLASSDC)))) return;
    uint8_t taken = dc->taken, extra = dc->extra;
    uint16_t hwnd = dc->hwnd;
    struct urgn *sys = dc->sysrgn;
    dc->sysrgn = 0;                              // BeginPaint's region outlives the reset
    dc_defaults(dc);
    dc->hwnd = hwnd;
    dc->taken = taken;
    dc->extra = extra;
    dc->sysrgn = sys;
}

uint16_t w16_gdi_window_dc(struct w16 *w, uint16_t hwnd) {
    struct w16_wnd *x = w16_wnd_get(w, hwnd);
    if (!x) return 0;
    struct w16_gdiobj *dc = obj(w, x->dc, GDI_DC);
    // A CS_OWNDC (or CS_CLASSDC) window's DC keeps its objects, colours and
    // mapping from one BeginPaint or GetDC to the next -- the reason a program
    // asks for one: it selects its font once.
    int own = x->cls >= 0 && x->cls < w->ncls && (w->cls[x->cls].style & (CS_OWNDC | CS_CLASSDC));
    if (!dc || dc->hwnd != hwnd) {
        x->dc = new_obj(w, GDI_DC, &dc);
        if (!dc) return 0;
        dc->hwnd = hwnd;
        own = 0;
    }
    if (!own) dc_defaults(dc);
    return x->dc;
}

// GetDC(0): before the main window, a DC that answers and draws nothing; after, one of its own on the
// main window's buffer in screen coordinates, drawing over the popups too (screen16.c) -- not the main
// window's DC, which a popup covers.
uint16_t w16_gdi_screen_dc(struct w16 *w) {
    static uint16_t screen;
    struct w16_gdiobj *dc = obj(w, screen, GDI_DC);
    if (w->win.used) {
        if (!dc || !dc->onscreen || dc->hwnd != w->win.hwnd) {
            screen = new_obj(w, GDI_DC, &dc);
            if (!dc) return 0;
            dc->onscreen = 1;
        }
        dc_defaults(dc);
        dc->hwnd = w->win.hwnd;
        return screen;
    }
    if (!dc || !dc->screen) {
        screen = new_obj(w, GDI_DC, &dc);
        if (!dc) return 0;
        dc->screen = 1;
    }
    dc_defaults(dc);
    return screen;
}

void w16_gdi_forget_window(struct w16 *w, uint16_t hwnd) {
    struct w16_wnd *x = w16_wnd_get(w, hwnd);
    struct w16_gdiobj *dc = x ? obj(w, x->dc, GDI_DC) : 0;
    if (dc && dc->hwnd == hwnd) { dc_clip_free(dc); free(dc->saved); memset(dc, 0, sizeof *dc); }
    if (x) x->dc = 0;
}

static void commit(struct w16_wnd *x) {
    if (!x || !x->used || !x->fb) return;
    if (x->shw != x->fbw || x->shh != x->fbh) {
        uint32_t *g = realloc(x->shown, (size_t)x->fbw * x->fbh * 4);
        if (!g) return;                          // the old frame stays shown
        x->shown = g;
        x->shw = x->fbw;
        x->shh = x->fbh;
    }
    memcpy(x->shown, x->fb, (size_t)x->fbw * x->fbh * 4);
    if (x != &g_w16.win) w16_over_commit(x);
}

void w16_gdi_flush(struct w16 *w) {
    if (!w->fb_dirty) return;
    w->fb_dirty = 0;
    pthread_mutex_lock(&w->lock);
    commit(&w->win);
    for (int i = 0; i < w->nwnds; i++)
        if (w->wnds[i] && w->wnds[i]->kind == W16_K_DIALOG) commit(w->wnds[i]);
    pthread_mutex_unlock(&w->lock);
    w->committed_ms = w16_now_ms();
    w16_task_post(w, W16_POST_PAINT);
}

// A PROGRAM BUSY WITHOUT ASKING FOR A MESSAGE STILL SHOWS WHAT IT DRAWS, a frame at most every 30 ms
// once it has not asked for 100 -- 3.1 drew straight onto the screen, and WinBench's disk test labels
// each phase with GetDC and then reads and writes for minutes. Called from the CPU's tick; a program
// that asks for messages is shown between them (user16.c's next_message()), as before.
void w16_gdi_busy_flush(struct w16 *w) {
    if (!w->fb_dirty || w->painting) return;
    uint64_t now = w16_now_ms();
    if (now - w->asked_ms < 100 || now - w->committed_ms < 30) return;
    pthread_mutex_lock(&w->lock);
    int owed = w16_wnd_next_paint(w) != 0;       // a window half painted would show its children missing
    pthread_mutex_unlock(&w->lock);
    if (!owed) w16_gdi_flush(w);
}

const uint32_t *w16_shown(const struct w16_wnd *x, int *w, int *h) {
    if (x->shown) { *w = x->shw; *h = x->shh; return x->shown; }
    *w = x->fbw;
    *h = x->fbh;
    return x->fb;
}

// --- colours -----------------------------------------------------------------

static const uint32_t g_stock_brush[] = { 0xFFFFFF, 0xC0C0C0, 0x808080, 0x404040, 0x000000 };

// -1 for "draw nothing" (a NULL brush or pen).
// A stock or system-colour brush is a palette colour too: shown as 3.11 at
// VGA showed it (w16_vga), as a created brush's is.
static int64_t brush_of(struct w16 *w, uint16_t h) {
    if (h >= STOCK_BASE && h < STOCK_BASE + NULL_BRUSH) return w16_vga(g_stock_brush[h - STOCK_BASE]);
    if (h == STOCK_BASE + NULL_BRUSH || h == 0) return -1;
    if (h >= 1 && h <= 21) return w16_vga(w16_syscolor(h - 1u));   // COLOR_* + 1
    struct w16_gdiobj *b = obj(w, h, GDI_BRUSH);
    if (!b || b->style == BS_NULL) return b ? -1 : 0xFFFFFF;
    return w16_colorref_px(b->color);
}

#define BS_HATCHED 2
#define BS_PATTERN 3

// The 8x8 bits of HS_HORIZONTAL .. HS_DIAGCROSS, a set bit the hatch's
// colour -- Windows' own patterns, as Wine's gdi32 lists them.
static const uint8_t HATCHES[6][8] = {
    { 0x00, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00 },
    { 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08 },
    { 0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01 },
    { 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80 },
    { 0x08, 0x08, 0x08, 0xFF, 0x08, 0x08, 0x08, 0x08 },
    { 0x81, 0x42, 0x24, 0x18, 0x18, 0x24, 0x42, 0x81 },
};

// A solid brush's colour as asked, 0xRRGGBB: a created one's, a stock one's, a system colour's.
static int solid_rgb(struct w16 *w, uint16_t h, uint32_t *rgb) {
    if (h >= STOCK_BASE && h < STOCK_BASE + NULL_BRUSH) { *rgb = g_stock_brush[h - STOCK_BASE]; return 1; }
    if (h >= 1 && h <= 21) { *rgb = w16_syscolor(h - 1u); return 1; }
    struct w16_gdiobj *b = obj(w, h, GDI_BRUSH);
    if (!b || b->style != 0) return 0;           // BS_SOLID only
    *rgb = (b->color & 0xFF) << 16 | (b->color & 0xFF00) | (b->color >> 16 & 0xFF);
    return 1;
}

// A hatched or bitmap brush as the blit's 8x8 pattern, in the colours of
// the DC drawing with it (a hatch's gaps and a 1-bit pattern's 1s are its
// background colour, a 1-bit pattern's 0s its text colour); a solid
// brush leaves `b` its one pixel. The pattern's origin is the DC's plus
// SetBrushOrg's.
static void pattern_of(struct w16 *w, const struct w16_gdiobj *dc, uint16_t brush, const struct gdi_target *t,
                       struct gdi_blit *b, uint32_t buf[64]) {
    struct w16_gdiobj *o = obj(w, brush, GDI_BRUSH);
    uint32_t rgb;
    if (w16_colors16() && solid_rgb(w, brush, &rgb) && w16_dither(rgb, buf)) {
        // 16 colours: the VGA driver's dither, laid on the program's screen
        int sx = 0, sy = 0;
        struct w16_wnd *x = dc->hwnd ? w16_wnd_get(w, dc->hwnd) : 0;
        if (x) w16_screen_offset(w, w16_wnd_top(w, x), &sx, &sy);
        b->pat = buf;
        b->pat_x = -sx;
        b->pat_y = -sy;
        return;
    }
    if (!o || (o->style != BS_HATCHED && o->style != BS_PATTERN)) return;
    uint32_t bk = w16_colorref_px(dc->bk), text = w16_colorref_px(dc->text);
    for (int i = 0; i < 64; i++) {
        if (o->style == BS_HATCHED)
            buf[i] = HATCHES[o->width % 6][i / 8] >> (7 - i % 8) & 1 ? w16_colorref_px(o->color) : bk;
        else if (o->mono)
            buf[i] = o->px && o->px[i] ? bk : text;
        else
            buf[i] = o->px ? o->px[i] : bk;
    }
    b->pat = buf;
    b->pat_x = t->ox + dc->brush_ox;
    b->pat_y = t->oy + dc->brush_oy;
}

uint32_t w16_brush_px(struct w16 *w, uint16_t brush) {
    int64_t v = brush_of(w, brush);
    return v < 0 ? 0xFFFFFF : (uint32_t)v;
}

uint32_t w16_brush_color(uint16_t brush) {               // kept for callers with no w at hand
    return w16_brush_px(&g_w16, brush);
}

static void rgn_set(struct w16_gdiobj *r, int l, int t, int rr, int b);

static int64_t pen_of(struct w16 *w, uint16_t h, int *width) {
    *width = 1;
    if (h == STOCK_BASE + WHITE_PEN) return 0xFFFFFF;
    if (h == STOCK_BASE + BLACK_PEN) return 0x000000;
    if (h == STOCK_BASE + NULL_PEN) return -1;
    struct w16_gdiobj *p = obj(w, h, GDI_PEN);
    if (!p) return 0;
    if (p->style == PS_NULL) return -1;
    *width = p->width > 1 ? p->width : 1;
    return w16_colorref_px(p->color);
}

// --- targets -------------------------------------------------------------------

static uint32_t g_scratch_px;    // a memory DC with no bitmap: Windows' 1x1 default
#define DEFAULT_BITMAP 0x5FFF    // what SelectObject hands back for that default

// The DC's pixels. A window DC's are its top-level window's client
// buffer, which the main thread replaces on a resize: the caller holds
// `lock`. A window that shows nothing leaves an empty clip.
static void fill_target(struct w16 *w, const struct w16_gdiobj *dc, struct gdi_target *t) {
    memset(t, 0, sizeof *t);
    if (dc->hwnd) {
        struct w16_wnd *x = w16_wnd_get(w, dc->hwnd), *top = x ? w16_wnd_top(w, x) : 0;
        if (!top || !top->fb) return;
        t->px = top->fb;
        t->w = top->fbw;
        t->h = top->fbh;
        w16_wnd_origin(w, x, &t->ox, &t->oy);
        if (!w16_wnd_visible_rect(w, x, &t->x0, &t->y0, &t->x1, &t->y1)) t->x1 = t->x0;
        if (dc->onscreen && top == &w->win) {    // screen (0, 0) is the main window's corner, not its client's
            int mx, my, mw, mh;
            w16_client_rect(top, &mx, &my, &mw, &mh);
            t->ox -= mx;
            t->oy -= my;
        }
    } else {
        if (dc->screen) return;
        struct w16_gdiobj *bm = obj(w, dc->bitmap, GDI_BITMAP);
        if (bm && bm->wing) w16_wing_pull(w, bm);  // the program's own pixels, as GDI draws them
        if (bm) { t->px = bm->px; t->w = bm->bw; t->h = bm->bh; t->mono = bm->mono; }
        else { t->px = &g_scratch_px; t->w = t->h = 1; t->mono = 1; }
        gdi_target_whole(t);
    }
    if (dc->sysrgn) {                            // BeginPaint's update region: its box here, the rest
        struct urect b;                          // of what it leaves out kept by keep_sysholes()
        urgn_bbox(dc->sysrgn, &b);
        if (b.x + t->ox > t->x0) t->x0 = b.x + t->ox;
        if (b.y + t->oy > t->y0) t->y0 = b.y + t->oy;
        if (b.x + b.w + t->ox < t->x1) t->x1 = b.x + b.w + t->ox;
        if (b.y + b.h + t->oy < t->y1) t->y1 = b.y + b.h + t->oy;
        if (t->x1 < t->x0) t->x1 = t->x0;
        if (t->y1 < t->y0) t->y1 = t->y0;
    }
    if (dc->has_clip) {                          // the DC's own clip, inside what it may draw on
        if (dc->clip[0] + t->ox > t->x0) t->x0 = dc->clip[0] + t->ox;
        if (dc->clip[1] + t->oy > t->y0) t->y0 = dc->clip[1] + t->oy;
        if (dc->clip[2] + t->ox < t->x1) t->x1 = dc->clip[2] + t->ox;
        if (dc->clip[3] + t->oy < t->y1) t->y1 = dc->clip[3] + t->oy;
        if (t->x1 < t->x0) t->x1 = t->x0;
        if (t->y1 < t->y0) t->y1 = t->y0;
    }
}

// WS_CLIPCHILDREN: a window DC draws round its shown children, not over
// them. The clip is one rectangle, so the children's pixels are kept
// before a call draws and put back after -- the same pixels as a clip that
// left them out. Task thread, under `lock`.
static struct kept { int x, y, w, h; uint32_t *px; } *g_kept;
static int g_nkept, g_kept_cap;
static const struct gdi_target *g_kept_t;

static void keep_children(struct w16 *w, const struct w16_gdiobj *dc, const struct gdi_target *t);

static void restore_children(void) {
    for (int i = 0; i < g_nkept; i++) {
        struct kept *k = &g_kept[i];
        for (int r = 0; r < k->h; r++)
            memcpy(g_kept_t->px + (size_t)(k->y + r) * g_kept_t->w + k->x, k->px + (size_t)r * k->w, (size_t)k->w * 4);
        free(k->px);
    }
    g_nkept = 0;
    w16_screen_end(&g_w16);                      // after the kept pixels: they were the screen's as it showed
}

static struct kept *kept_next(void) {
    if (g_nkept == g_kept_cap) {
        int cap = g_kept_cap ? 2 * g_kept_cap : 8;
        struct kept *g = realloc(g_kept, (size_t)cap * sizeof *g);
        if (!g) return 0;
        g_kept = g;
        g_kept_cap = cap;
    }
    return &g_kept[g_nkept];
}

// (x0, y0)-(x1, y1) of t's pixels kept, cut to what the call may draw on; 0, or -1 out of memory.
static int keep_rect(const struct gdi_target *t, int x0, int y0, int x1, int y1) {
    if (x0 < t->x0) x0 = t->x0;
    if (y0 < t->y0) y0 = t->y0;
    if (x1 > t->x1) x1 = t->x1;
    if (y1 > t->y1) y1 = t->y1;
    if (x1 <= x0 || y1 <= y0) return 0;
    struct kept *k = kept_next();
    if (!k) return -1;
    *k = (struct kept){ x0, y0, x1 - x0, y1 - y0, malloc((size_t)(x1 - x0) * (y1 - y0) * 4) };
    if (!k->px) return -1;
    for (int row = 0; row < k->h; row++)
        memcpy(k->px + (size_t)row * k->w, t->px + (size_t)(y0 + row) * t->w + x0, (size_t)k->w * 4);
    g_nkept++;
    return 0;
}

// A CLIP OF MORE THAN ONE RECTANGLE IS DRAWN THROUGH LIKE WS_CLIPCHILDREN: fill_target() bounds the
// call by the clip's bounding box, and what lies in that box but outside the clip -- the holes
// ExcludeClipRect cut, the gaps of a complex SelectClipRgn -- is kept here and put back after.
// Every drawing call then honours the region with no change of its own.
static void keep_holes(const struct w16_gdiobj *dc, const struct gdi_target *t) {
    if (!dc->has_clip || !dc->cliprgn || !t->px) return;
    struct urgn holes;
    urgn_init(&holes);
    if (urgn_set_rect(&holes, dc->clip[0], dc->clip[1], dc->clip[2] - dc->clip[0], dc->clip[3] - dc->clip[1]) == 0 &&
        urgn_subtract(&holes, &holes, dc->cliprgn) == 0) {
        g_kept_t = t;
        for (int i = 0; i < holes.n; i++) {
            const struct urect *r = &holes.r[i];
            if (keep_rect(t, r->x + t->ox, r->y + t->oy, r->x + r->w + t->ox, r->y + r->h + t->oy) < 0) break;
        }
    }
    urgn_free(&holes);
}

// The same for BeginPaint's update region: what its box holds that the region does not.
static void keep_sysholes(const struct w16_gdiobj *dc, const struct gdi_target *t) {
    if (!dc->sysrgn || dc->sysrgn->n < 2 || !t->px) return;
    struct urgn holes;
    struct urect b;
    urgn_init(&holes);
    urgn_bbox(dc->sysrgn, &b);
    if (urgn_set_rect(&holes, b.x, b.y, b.w, b.h) == 0 && urgn_subtract(&holes, &holes, dc->sysrgn) == 0) {
        g_kept_t = t;
        for (int i = 0; i < holes.n; i++) {
            const struct urect *r = &holes.r[i];
            if (keep_rect(t, r->x + t->ox, r->y + t->oy, r->x + r->w + t->ox, r->y + r->h + t->oy) < 0) break;
        }
    }
    urgn_free(&holes);
}

// WS_CLIPSIBLINGS: the windows lying over the DC's (wnd16.c's w16_wnd_above()) kept as they are.
static void keep_siblings(struct w16 *w, const struct w16_gdiobj *dc, const struct gdi_target *t) {
    struct w16_wnd *x = dc->hwnd ? w16_wnd_get(w, dc->hwnd) : 0;
    if (!x || x->kind != W16_K_CHILD || !t->px) return;
    static struct urect *r;
    static int cap;
    int n = w16_wnd_above(w, x, &r, &cap);
    g_kept_t = t;
    for (int i = 0; i < n; i++)
        if (keep_rect(t, r[i].x, r[i].y, r[i].x + r[i].w, r[i].y + r[i].h) < 0) break;
}

static void keep_clip(struct w16 *w, const struct w16_gdiobj *dc, const struct gdi_target *t) {
    restore_children();
    if (dc->onscreen) w16_screen_begin(w, t);    // first: what is kept is then what the screen shows
    keep_children(w, dc, t);
    keep_siblings(w, dc, t);
    keep_holes(dc, t);
    keep_sysholes(dc, t);
}

static void keep_children(struct w16 *w, const struct w16_gdiobj *dc, const struct gdi_target *t) {
    struct w16_wnd *x = dc->hwnd ? w16_wnd_get(w, dc->hwnd) : 0;
    if (!x || !(x->style & WS_CLIPCHILDREN) || !t->px) return;
    int n;
    struct w16_wnd **v = w16_wnd_children(w, x->hwnd, &n);
    g_kept_t = t;
    for (int i = 0; v && i < n; i++) {
        if (!w16_wnd_shown(w, v[i])) continue;
        int ox, oy, l, tp, r, b;
        w16_wnd_origin(w, v[i], &ox, &oy);
        w16_wnd_insets(v[i], &l, &tp, &r, &b);
        int x0 = ox - l, y0 = oy - tp;
        if (keep_rect(t, x0, y0, x0 + v[i]->w, y0 + v[i]->h) < 0) break;
    }
    free(v);
}

// The DC and its pixels; a window DC holds `lock` until gdi_done().
static struct w16_gdiobj *target(struct w16 *w, uint16_t hdc, struct gdi_target *t) {
    struct w16_gdiobj *dc = obj(w, hdc, GDI_DC);
    memset(t, 0, sizeof *t);
    if (!dc) return 0;
    if (dc->hwnd) pthread_mutex_lock(&w->lock);
    fill_target(w, dc, t);
    keep_clip(w, dc, t);
    return dc;
}

// An inverting mix drawn on a window DC outside WM_PAINT is feedback meant
// to be SEEN (Calculator's pressed button is two R2_NOTXORPEN RoundRects
// with nothing between): 3.11 drew to the screen at once, and VGA's slow
// draw kept the first frame up. Here a frame commits when the program next
// waits, so both would land in one. The FIRST of a burst is therefore
// shown and held for a few frames; the rest of a burst (a rubber band
// being dragged) is not, so a drag takes one stall, not one per move.
#define FLASH_HOLD_MS  40
#define FLASH_BURST_MS 150

static int inverting_rop2(int rop2) { return rop2 == 6 || rop2 == 7 || rop2 == 10; }

static void hold_flash(struct w16 *w) {
    uint64_t now = w16_now_ms();
    int first = now - w->flash_ms >= FLASH_BURST_MS;
    w->flash_ms = now;
    pthread_mutex_lock(&w->lock);
    int owed = w16_wnd_next_paint(w) != 0;       // a window half painted would show its children missing
    pthread_mutex_unlock(&w->lock);
    if (!first || owed || w->painting) return;
    w16_gdi_flush(w);
    struct timespec ts = { 0, FLASH_HOLD_MS * 1000000L };
    nanosleep(&ts, 0);
}

static void gdi_done(struct w16 *w, struct w16_gdiobj *dc) {
    if (dc && !dc->hwnd) restore_children();     // a bitmap DC's clip holes
    if (dc && dc->hwnd) {
        int flash = inverting_rop2(dc->rop2);
        restore_children();
        w->fb_dirty = 1;
        w->screen_draws++;
        pthread_mutex_unlock(&w->lock);
        if (flash) hold_flash(w);
    }
}

// A window DC's lock dropped after a call that only READ (GetPixel, PtVisible).
static void gdi_read_done(struct w16 *w, struct w16_gdiobj *dc) {
    if (dc && !dc->hwnd) restore_children();
    if (dc && dc->hwnd) {
        restore_children();
        pthread_mutex_unlock(&w->lock);
    }
}

static struct w16_gdiobj *new_bitmap(struct w16 *w, int bw, int bh, int mono, uint16_t *h) {
    struct w16_gdiobj *bm;
    if (bw <= 0 || bh <= 0 || bw > 4096 || bh > 4096) { *h = 0; return 0; }
    *h = new_obj(w, GDI_BITMAP, &bm);
    if (!bm) return 0;
    bm->px = calloc((size_t)bw * bh, 4);
    if (!bm->px) { bm->type = GDI_FREE; *h = 0; return 0; }
    bm->bw = bw;
    bm->bh = bh;
    bm->mono = mono;
    return bm;
}

uint16_t w16_gdi_bitmap_new(struct w16 *w, int bw, int bh, uint32_t **px) {
    uint16_t h;
    struct w16_gdiobj *bm = new_bitmap(w, bw, bh, 0, &h);
    *px = bm ? bm->px : 0;
    return h;
}

// --- text ------------------------------------------------------------------------

// `len` bytes at a far pointer as a string, allocated; NULL after a fault.
static char *far_text(struct w16 *w, uint32_t far, unsigned len) {
    char *text = malloc(len + 1);
    if (!text) { cpu16_set_fault(&w->cpu, FAULT_API, "out of memory for a string"); return 0; }
    if (len) {
        const uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, len, 0);
        if (!p) { free(text); return 0; }
        memcpy(text, p, len);
    }
    text[len] = '\0';
    return text;
}

// `text` measured -- and drawn at (x, y) of `s` unless x is INT_MIN -- in
// the current ugfx font: a tab steps to the next of `tab` pixels (tab > 0),
// and SetTextJustification's extra pixels go to the spaces, the remainder
// to the first ones as GDI spread them. Its width.
static int text_runs(const struct w16_gdiobj *dc, struct ugfx_surface *s, int x, int y, const char *text, int tab,
                     uint32_t ink) {
    int width = 0, breaks = dc ? dc->break_count : 0, extra = dc ? dc->break_extra : 0, nth = 0;
    char cut[2] = { '\t', breaks > 0 ? ' ' : '\t' };
    for (const char *p = text; *p; ) {
        size_t run = 0;
        while (p[run] && !((tab > 0 && p[run] == cut[0]) || (breaks > 0 && p[run] == cut[1]))) run++;
        if (run) {
            char *piece = strndup(p, run);
            if (piece && x != INT_MIN) ugfx_draw_string(s, x + width, y, piece, ink, UGFX_TRANSPARENT);
            width += piece ? ugfx_text_width(piece) : 0;
            free(piece);
            p += run;
        }
        if (*p == '\t' && tab > 0) { width = (width / tab + 1) * tab; p++; }
        else if (*p == ' ' && breaks > 0) {
            width += ugfx_char_advance(' ') + extra / breaks + (nth < extra % breaks ? 1 : 0);
            nth++;
            p++;
        }
    }
    return width;
}

// `text` at (x, y) of a DC in the system font, its colours and
// background mode; a tab steps to the next of `tab` pixels when tab > 0
// (TabbedTextOut). Its width.
static int draw_text_clip(struct w16 *w, uint16_t hdc, int x, int y, const char *text, int tab,
                          const int *clip) {
    struct gdi_target t;
    struct w16_gdiobj *dc = target(w, hdc, &t);
    int width = 0, ta_dx = 0, ta_dy = 0;
    if (dc && dc->text_align) {                  // SetTextAlign: the point is the right, middle, bottom or baseline
        int cx, cy;
        w16_text_size_in(dc->font, text, &cx, &cy);
        unsigned ta = dc->text_align;
        ta_dx = (ta & 6) == 6 ? -cx / 2 : (ta & 2) ? -cx : 0;
        if ((ta & 24) == 24) {
            pthread_mutex_lock(&g_w16_text_lock);
            ta_dy = -w16_font_info(dc->font)->ascent;
            pthread_mutex_unlock(&g_w16_text_lock);
        } else if (ta & 8) {
            ta_dy = -cy;
        }
    }
    pthread_mutex_lock(&g_w16_text_lock);
    const struct ugfx_font *was = ugfx_set_font(w16_font_of(dc ? dc->font : 0));
    if (dc) { x = dev_x(dc, x) + ta_dx; y = dev_y(dc, y) + ta_dy; }
    if (dc && t.px && clip) {                    // a DC-coordinate rectangle, within the window's
        int l = clip[0], tp = clip[1], r = clip[2], b = clip[3];
        dev_rect(dc, &l, &tp, &r, &b);
        if (l + t.ox > t.x0) t.x0 = l + t.ox;
        if (tp + t.oy > t.y0) t.y0 = tp + t.oy;
        if (r + t.ox < t.x1) t.x1 = r + t.ox;
        if (b + t.oy < t.y1) t.y1 = b + t.oy;
        if (t.x1 < t.x0) t.x1 = t.x0;
        if (t.y1 < t.y0) t.y1 = t.y0;
    }
    if (dc && t.px && t.x1 > t.x0 && t.y1 > t.y0) {
        struct ugfx_surface s = ugfx_surface_for_pixels(t.px, t.w, t.h);
        ugfx_set_clip_rect(&s, t.x0, t.y0, t.x1 - t.x0, t.y1 - t.y0);
        // OPAQUE fills the whole cell box first, as Windows did: the glyphs
        // are blended over what is there, so text redrawn in place (a
        // clock's digits) would otherwise pile up.
        int asc = 0, under = 0, strike = 0;
        const struct w16_logfont *lf = w16_gdi_logfont(w, dc->font);
        if (lf && (lf->underline || lf->strikeout)) {
            asc = w16_font_info(dc->font)->ascent;
            under = lf->underline;
            strike = lf->strikeout;
        }
        for (int pass = dc->bk_mode == TRANSPARENT; pass < 2; pass++) {
            width = text_runs(dc, &s, pass ? x + t.ox : INT_MIN, y + t.oy + w16_font_info(dc->font)->dy, text, tab,
                              w16_colorref_px(dc->text));
            if (pass) continue;
            ugfx_fill_rect(&s, x + t.ox, y + t.oy, width, ugfx_char_h(), w16_colorref_px(dc->bk));
            // ...and the ink kept inside that box: an anti-aliased stand-in
            // glyph spills a pixel past its advance, which the next fill
            // would leave behind (3.11's raster fonts never spill).
            int l = x + t.ox > t.x0 ? x + t.ox : t.x0, r = x + t.ox + width < t.x1 ? x + t.ox + width : t.x1;
            ugfx_set_clip_rect(&s, l, t.y0, r - l, t.y1 - t.y0);
        }
        // An underlined or struck-out font's line, drawn by GDI as Windows drew it for a raster font.
        if (under) ugfx_fill_rect(&s, x + t.ox, y + t.oy + asc + 1, width, 1, w16_colorref_px(dc->text));
        if (strike) ugfx_fill_rect(&s, x + t.ox, y + t.oy + asc * 2 / 3, width, 1, w16_colorref_px(dc->text));
    }
    ugfx_set_font(was);
    pthread_mutex_unlock(&g_w16_text_lock);
    gdi_done(w, dc);
    return dc ? width : -1;
}

static int draw_text(struct w16 *w, uint16_t hdc, int x, int y, const char *text, int tab) {
    return draw_text_clip(w, hdc, x, y, text, tab, 0);
}

int w16_gdi_text(struct w16 *w, uint16_t hdc, int x, int y, const char *text, int tab) {
    return draw_text(w, hdc, x, y, text, tab);
}

// --- DrawText ----------------------------------------------------------------------

static uint16_t dc_font(struct w16 *w, uint16_t hdc);

#define DT_CENTER     0x0001
#define DT_RIGHT      0x0002
#define DT_VCENTER    0x0004
#define DT_BOTTOM     0x0008
#define DT_WORDBREAK  0x0010
#define DT_SINGLELINE 0x0020
#define DT_EXPANDTABS 0x0040
#define DT_NOCLIP     0x0100
#define DT_CALCRECT   0x0400
#define DT_NOPREFIX   0x0800

// One line of DrawText's: its text with the '&'s taken out, and where the
// underlined character is (-1 none).
struct dt_line { char *text; int mark; };

static int dt_width(uint16_t hfont, const char *s, size_t n, int tab) {
    char *t = strndup(s, n);
    if (!t) return 0;
    int width = 0;
    for (char *p = t; *p; ) {
        size_t run = tab > 0 ? strcspn(p, "\t") : strlen(p);
        char c = p[run];
        p[run] = 0;
        int cx, cy;
        w16_text_size_in(hfont, p, &cx, &cy);
        width += cx;
        p[run] = c;
        p += run;
        if (*p == '\t') { width = (width / tab + 1) * tab; p++; }
    }
    free(t);
    return width;
}

static char *dt_strip(const char *s, size_t n, int prefix, int *mark) {
    char *out = malloc(n + 1);
    size_t k = 0;
    *mark = -1;
    if (!out) return 0;
    for (size_t i = 0; i < n; i++) {
        if (prefix && s[i] == '&' && i + 1 < n) {
            i++;
            if (s[i] != '&') *mark = (int)k;   // 3.1 underlined one per line: the LAST
                                                // ("&File &Help" underlines the H)
        }
        out[k++] = s[i];
    }
    out[k] = 0;
    return out;
}

int w16_gdi_draw_text(struct w16 *w, uint16_t hdc, const char *text, int16_t rc[4], unsigned fmt) {
    uint16_t hfont = dc_font(w, hdc);
    int lh = w16_font_line_h(hfont), width = rc[2] - rc[0], tab = 0;
    if (fmt & DT_EXPANDTABS) { int cx, cy; w16_text_size_in(hfont, " ", &cx, &cy); tab = cx * 8; }
    int prefix = !(fmt & DT_NOPREFIX);
    struct dt_line *line = 0;
    int n = 0, cap = 0, widest = 0;
    // Lines: the whole text when DT_SINGLELINE; else each '\n' (a '\r' before
    // it dropped) and, with DT_WORDBREAK, a break at the last space that fits.
    for (const char *p = text; ; ) {
        size_t len = fmt & DT_SINGLELINE ? strlen(p) : strcspn(p, "\n");
        size_t take = len;
        if ((fmt & DT_WORDBREAK) && !(fmt & DT_SINGLELINE) && dt_width(hfont, p, len, tab) > width) {
            size_t fit = 0;
            for (size_t i = 1; i <= len; i++)
                if (dt_width(hfont, p, i, tab) > width) break;
                else fit = i;
            take = fit;
            for (size_t i = fit; i > 0; i--)
                if (p[i] == ' ') { take = i; break; }
            if (take == 0) take = fit ? fit : 1;
        }
        size_t vis = take;
        if (vis && p[vis - 1] == '\r') vis--;
        if (n == cap) {
            cap = cap ? cap * 2 : 8;
            struct dt_line *g = realloc(line, (size_t)cap * sizeof *g);
            if (!g) break;
            line = g;
        }
        line[n].text = dt_strip(p, vis, prefix, &line[n].mark);
        if (!line[n].text) break;
        int lw = dt_width(hfont, line[n].text, strlen(line[n].text), tab);
        if (take < len && p[take] == ' ') lw += dt_width(hfont, " ", 1, 0);   // 3.1 measured a
        if (lw > widest) widest = lw;           // wrapped line with the space it broke at
        n++;
        p += take;
        if (take < len) { while (*p == ' ') p++; continue; }
        if (!*p) break;
        p++;                                     // the '\n'
    }
    int height = n * lh;
    if (fmt & DT_CALCRECT) {
        if (fmt & DT_SINGLELINE) height = lh;
        rc[2] = (int16_t)(rc[0] + widest);
        rc[3] = (int16_t)(rc[1] + height);
    } else {
        int y = rc[1];
        if (fmt & DT_SINGLELINE) {
            if (fmt & DT_VCENTER) y = rc[1] + (rc[3] - rc[1] - lh) / 2;
            else if (fmt & DT_BOTTOM) y = rc[3] - lh;
        }
        int clip[4] = { rc[0], rc[1], rc[2], rc[3] };
        for (int i = 0; i < n; i++, y += lh) {
            int lw = dt_width(hfont, line[i].text, strlen(line[i].text), tab);
            int x = fmt & DT_CENTER ? rc[0] + (width - lw) / 2 : fmt & DT_RIGHT ? rc[2] - lw : rc[0];
            draw_text_clip(w, hdc, x, y, line[i].text, tab, fmt & DT_NOCLIP ? 0 : clip);
            if (line[i].mark >= 0) {             // the mnemonic's underline, in the text colour
                int ux = x + dt_width(hfont, line[i].text, (size_t)line[i].mark, tab);
                int uw = dt_width(hfont, line[i].text + line[i].mark, 1, 0);
                struct gdi_target t;
                struct w16_gdiobj *dc = target(w, hdc, &t);
                if (dc) {
                    pthread_mutex_lock(&g_w16_text_lock);
                    int asc = w16_font_info(hfont)->ascent;
                    pthread_mutex_unlock(&g_w16_text_lock);
                    if (!(fmt & DT_NOCLIP)) {
                        if (rc[0] + t.ox > t.x0) t.x0 = rc[0] + t.ox;
                        if (rc[2] + t.ox < t.x1) t.x1 = rc[2] + t.ox;
                        if (rc[3] + t.oy < t.y1) t.y1 = rc[3] + t.oy;
                    }
                    gdi_line(&t, ux, y + asc + 1, ux + uw, y + asc + 1, w16_colorref_px(dc->text), 1, R2_COPYPEN);
                }
                gdi_done(w, dc);
            }
        }
    }
    for (int i = 0; i < n; i++) free(line[i].text);
    free(line);
    return height;
}

// `text`'s size in font `hfont` (0: the system font): width, and the
// line's height.
void w16_text_size_in(uint16_t hfont, const char *text, int *cx, int *cy) {
    pthread_mutex_lock(&g_w16_text_lock);
    const struct ugfx_font *was = ugfx_set_font(w16_font_of(hfont));
    *cx = ugfx_text_width(text);
    *cy = ugfx_char_h();
    ugfx_set_font(was);
    pthread_mutex_unlock(&g_w16_text_lock);
}

void w16_text_size(const char *text, int *cx, int *cy) { w16_text_size_in(0, text, cx, cy); }

static uint16_t dc_font(struct w16 *w, uint16_t hdc) {
    struct w16_gdiobj *dc = obj(w, hdc, GDI_DC);
    return dc ? dc->font : 0;
}

#define TA_UPDATECP 1
#define TA_RIGHT    2
#define TA_CENTER   6

// TA_UPDATECP: TextOut and ExtTextOut draw at the current position, not the point given, and move it
// past what they drew -- left for TA_RIGHT, not at all for TA_CENTER.
static void at_cp(struct w16 *w, uint16_t hdc, int *x, int *y) {
    struct w16_gdiobj *dc = obj(w, hdc, GDI_DC);
    if (dc && (dc->text_align & TA_UPDATECP)) { *x = dc->cx; *y = dc->cy; }
}
static void past_cp(struct w16 *w, uint16_t hdc, int width) {
    struct w16_gdiobj *dc = obj(w, hdc, GDI_DC);
    if (!dc || !(dc->text_align & TA_UPDATECP) || width <= 0 || (dc->text_align & TA_CENTER) == TA_CENTER) return;
    int d = dev_x(dc, dc->cx) + (dc->text_align & TA_RIGHT ? -width : width);
    dc->cx = (int16_t)log_x(dc, d);
}

static int text_out(struct w16 *w, struct w16_args *a) {
    uint16_t hdc = w16_arg16(a);
    int x = (int16_t)w16_arg16(a), y = (int16_t)w16_arg16(a);
    uint32_t far = w16_arg32(a);
    unsigned len = w16_arg16(a);
    char *text = far_text(w, far, len);
    if (!text) return -1;
    at_cp(w, hdc, &x, &y);
    int width = draw_text(w, hdc, x, y, text, 0);
    past_cp(w, hdc, width);
    w->cpu.r[R_AX].w = width >= 0;
    free(text);
    return 12;
}

// --- blits ---------------------------------------------------------------------

// THE SCREEN AS IT LOOKS, where a blit reads it: a window DC read gives what the screen shows there, and
// the program's other top-level windows -- its popups and dialogs, each a toywm window of its own -- lie
// over its main window (the Windows Tutorial photographs its Program Manager so, before hiding it). A
// copy of the main window's pixels with each open one laid on, in their order, frame and all, AS DRAWN
// SO FAR (dlgwin16.c) -- the Tutorial paints a group and blits it with no wait between, so the last
// shown frame is a step behind; NULL when none covers the rectangle read, or `st` is not the main window's.
// Under `lock`.
// pix (pw x ph) onto copy (rows `stride` wide) at x0, y0, inside l, t, r, b.
static void lay_on(uint32_t *copy, int stride, const uint32_t *pix, int pw, int ph, int x0, int y0, int l, int t,
                   int r, int b) {
    for (int y = 0; y < ph; y++) {
        int ty = y0 + y;
        if (ty < t || ty >= b) continue;
        for (int x = 0; x < pw; x++) {
            int tx = x0 + x;
            if (tx >= l && tx < r) copy[(size_t)ty * stride + tx] = pix[(size_t)y * pw + x];
        }
    }
}

static uint32_t *screen_copy(struct w16 *w, const struct w16_gdiobj *sdc, const struct gdi_target *st,
                             int sx, int sy, int cw, int ch) {
    struct w16_wnd *src = sdc && sdc->hwnd ? w16_wnd_get(w, sdc->hwnd) : 0;
    if (!src || w16_wnd_top(w, src) != &w->win || st->px != w->win.fb) return 0;
    int mx, my, mw, mh;
    w16_client_rect(&w->win, &mx, &my, &mw, &mh);   // the main window's client within it: the popups' 0, 0
    int l = sx + st->ox, t = sy + st->oy, r = l + cw, b = t + ch;
    if (l < 0) l = 0;                            // only what the blit reads is made
    if (t < 0) t = 0;
    if (r > st->w) r = st->w;
    if (b > st->h) b = st->h;
    if (l >= r || t >= b) return 0;
    uint32_t *copy = 0, *pix = 0;
    unsigned after = 0;                          // each pass lays on the next in the order they were shown
    for (;;) {
        struct w16_wnd *d = 0;
        for (int i = 0; i < w->nwnds; i++) {
            struct w16_wnd *c = w->wnds[i];
            if (!c || !c->used || c->kind != W16_K_DIALOG || !c->visible || c->fullscreen) continue;   // shown, its toywm window maybe not yet
            if (c->order > after && (!d || c->order < d->order)) d = c;
        }
        if (!d) break;
        after = d->order;
        int px0 = d->x - mx, py0 = d->y - my;     // the popup's corner in the main window's buffer
        if (px0 >= r || py0 >= b || px0 + d->w <= l || py0 + d->h <= t) continue;
        if (!copy) {                             // the buffer's size, so the blit's coordinates hold; its rows read copied
            if (!(copy = malloc((size_t)st->w * st->h * 4))) return 0;
            memcpy(copy + (size_t)t * st->w, st->px + (size_t)t * st->w, (size_t)(b - t) * st->w * 4);
        }
        uint32_t *g = realloc(pix, (size_t)d->w * d->h * 4);
        if (!g) continue;
        pix = g;
        w16_dlgwin_paint(d, pix, 1);           // what it has drawn, not its last shown frame
        w16_over_apply(w, d, pix, 1);
        lay_on(copy, st->w, pix, d->w, d->h, px0, py0, l, t, r, b);
    }
    // AN OPEN MENU IS ON THE SCREEN, over every window, as 3.1's was: the Windows Tutorial photographs
    // Write with its File menu dropped. A menu-bar menu's place is its window's (barmode16.c).
    uint16_t mh_ = 0;
    struct w16_menu *m = w16_bar_shown(&mh_);
    struct w16_wnd *mw_ = m ? w16_wnd_get(w, mh_) : 0;
    if (mw_ && (mw_ == &w->win || mw_->kind == W16_K_DIALOG) && m->w > 0 && m->h > 0) {
        int ox = (mw_ == &w->win ? 0 : mw_->x) - mx + m->x, oy = (mw_ == &w->win ? 0 : mw_->y) - my + m->y;
        if (!(ox >= r || oy >= b || ox + m->w <= l || oy + m->h <= t)) {
            if (!copy && (copy = malloc((size_t)st->w * st->h * 4)))
                memcpy(copy + (size_t)t * st->w, st->px + (size_t)t * st->w, (size_t)(b - t) * st->w * 4);
            uint32_t *g = copy ? realloc(pix, (size_t)m->w * m->h * 4) : 0;
            if (g) {
                pix = g;
                w16_menu_paint(m, pix);
                lay_on(copy, st->w, pix, m->w, m->h, ox, oy, l, t, r, b);
            }
        }
    }
    free(pix);
    return copy;
}

int w16_gdi_bitblt(struct w16 *w, uint16_t hd, int16_t x, int16_t y, int16_t cw, int16_t ch, uint16_t hs,
                   int16_t sx, int16_t sy, uint32_t rop) {
    struct gdi_target dt, st, *sp = 0;
    struct w16_gdiobj *ddc = obj(w, hd, GDI_DC), *sdc = hs ? obj(w, hs, GDI_DC) : 0;
    // One lock for the whole call when either side is a window.
    int locked = (ddc && ddc->hwnd) || (sdc && sdc->hwnd);
    if (locked) pthread_mutex_lock(&w->lock);
    if (ddc) fill_target(w, ddc, &dt);
    if (sdc) { fill_target(w, sdc, &st); sp = &st; }
    uint32_t *seen = sdc ? screen_copy(w, sdc, &st, dev_x(sdc, sx), dev_y(sdc, sy), cw, ch) : 0;
    if (seen) st.px = seen;                      // read as the screen shows it, popups over the main window
    if (ddc) keep_clip(w, ddc, &dt);             // after the source is read, not before
    if (ddc) {
        int l = x, t = y, r = x + cw, b = y + ch;
        dev_rect(ddc, &l, &t, &r, &b);
        x = (int16_t)l; y = (int16_t)t; cw = (int16_t)(r - l); ch = (int16_t)(b - t);
    }
    if (sdc) { sx = (int16_t)dev_x(sdc, sx); sy = (int16_t)dev_y(sdc, sy); }
    if (ddc) {
        int64_t br = brush_of(w, ddc->brush);
        struct gdi_blit b = {
            .dst = &dt, .src = sp, .x = x, .y = y, .w = cw, .h = ch, .sx = sx, .sy = sy,
            .rop = rop, .brush = br < 0 ? 0xFFFFFF : (uint32_t)br,
            .dst_text = w16_colorref_px(ddc->text), .dst_bk = w16_colorref_px(ddc->bk),
            .src_bk = sdc ? w16_colorref_px(sdc->bk) : 0xFFFFFF,
        };
        uint32_t pbuf[64];
        pattern_of(w, ddc, ddc->brush, &dt, &b, pbuf);
        gdi_bitblt(&b);
    }
    restore_children();
    free(seen);
    if (ddc && ddc->hwnd) {
        w->fb_dirty = 1;
        w->screen_draws++;
    }
    if (locked) pthread_mutex_unlock(&w->lock);
    return ddc != 0;
}

static int bit_blt(struct w16 *w, struct w16_args *a) {
    uint16_t hd = w16_arg16(a);
    int16_t x = (int16_t)w16_arg16(a), y = (int16_t)w16_arg16(a);
    int16_t cw = (int16_t)w16_arg16(a), ch = (int16_t)w16_arg16(a);
    uint16_t hs = w16_arg16(a);
    int16_t sx = (int16_t)w16_arg16(a), sy = (int16_t)w16_arg16(a);
    uint32_t rop = w16_arg32(a);
    w->cpu.r[R_AX].w = (uint16_t)w16_gdi_bitblt(w, hd, x, y, cw, ch, hs, sx, sy, rop);
    return 20;
}

// StretchBlt: the source rectangle sampled to the destination's size
// (nearest pixel, a negative extent mirroring), then blitted as BitBlt --
// COLORONCOLOR's result, which is what 3.1 drew a colour stretch with.
int w16_gdi_stretchblt(struct w16 *w, uint16_t hd, int16_t x, int16_t y, int16_t cw, int16_t ch, uint16_t hs,
                       int16_t sx, int16_t sy, int16_t sw, int16_t sh, uint32_t rop) {
    struct w16_gdiobj *ddc = obj(w, hd, GDI_DC), *sdc = hs ? obj(w, hs, GDI_DC) : 0;
    if (!ddc || !cw || !ch) return ddc != 0;
    {   // both rectangles in pixels, a mirroring kept as a negative extent
        int x1 = dev_x(ddc, x + cw), y1 = dev_y(ddc, y + ch);
        x = (int16_t)dev_x(ddc, x); y = (int16_t)dev_y(ddc, y);
        cw = (int16_t)(x1 - x); ch = (int16_t)(y1 - y);
        if (sdc) {
            int sx1 = dev_x(sdc, sx + sw), sy1 = dev_y(sdc, sy + sh);
            sx = (int16_t)dev_x(sdc, sx); sy = (int16_t)dev_y(sdc, sy);
            sw = (int16_t)(sx1 - sx); sh = (int16_t)(sy1 - sy);
        }
        if (!cw || !ch) return 1;
    }
    int dw = cw < 0 ? -cw : cw, dh = ch < 0 ? -ch : ch;
    int dx = cw < 0 ? x + cw : x, dy = ch < 0 ? y + ch : y;
    int flip_x = (cw < 0) != (sw < 0), flip_y = (ch < 0) != (sh < 0);
    int aw = sw < 0 ? -sw : sw, ah = sh < 0 ? -sh : sh;
    int ax = sw < 0 ? sx + sw : sx, ay = sh < 0 ? sy + sh : sy;
    uint32_t *tmp = 0;
    int locked = ddc->hwnd || (sdc && sdc->hwnd);
    if (locked) pthread_mutex_lock(&w->lock);
    struct gdi_target dt, st, tt;
    fill_target(w, ddc, &dt);
    if (sdc && aw && ah) {
        fill_target(w, sdc, &st);
        tmp = malloc((size_t)dw * dh * 4);
        if (tmp) {
            for (int j = 0; j < dh; j++) {
                int v = ay + (flip_y ? dh - 1 - j : j) * ah / dh + st.oy;
                for (int i = 0; i < dw; i++) {
                    int u = ax + (flip_x ? dw - 1 - i : i) * aw / dw + st.ox;
                    int in = st.px && u >= st.x0 && u < st.x1 && v >= st.y0 && v < st.y1;
                    tmp[(size_t)j * dw + i] = in ? st.px[(size_t)v * st.w + u] : 0xFFFFFF;
                }
            }
            tt = (struct gdi_target){ .px = tmp, .w = dw, .h = dh, .mono = st.mono };
            gdi_target_whole(&tt);
        }
    }
    keep_clip(w, ddc, &dt);
    int64_t br = brush_of(w, ddc->brush);
    struct gdi_blit b = {
        .dst = &dt, .src = tmp ? &tt : 0, .x = dx, .y = dy, .w = dw, .h = dh,
        .rop = rop, .brush = br < 0 ? 0xFFFFFF : (uint32_t)br,
        .dst_text = w16_colorref_px(ddc->text), .dst_bk = w16_colorref_px(ddc->bk),
        .src_bk = sdc ? w16_colorref_px(sdc->bk) : 0xFFFFFF,
    };
    uint32_t pbuf[64];
    pattern_of(w, ddc, ddc->brush, &dt, &b, pbuf);
    gdi_bitblt(&b);
    restore_children();
    if (ddc->hwnd) {
        w->fb_dirty = 1;
        w->screen_draws++;
    }
    if (locked) pthread_mutex_unlock(&w->lock);
    free(tmp);
    return 1;
}

static int stretch_blt(struct w16 *w, struct w16_args *a) {
    uint16_t hd = w16_arg16(a);
    int16_t x = (int16_t)w16_arg16(a), y = (int16_t)w16_arg16(a);
    int16_t cw = (int16_t)w16_arg16(a), ch = (int16_t)w16_arg16(a);
    uint16_t hs = w16_arg16(a);
    int16_t sx = (int16_t)w16_arg16(a), sy = (int16_t)w16_arg16(a);
    int16_t sw = (int16_t)w16_arg16(a), sh = (int16_t)w16_arg16(a);
    uint32_t rop = w16_arg32(a);
    w->cpu.r[R_AX].w = (uint16_t)w16_gdi_stretchblt(w, hd, x, y, cw, ch, hs, sx, sy, sw, sh, rop);
    return 24;
}

static int pat_blt(struct w16 *w, struct w16_args *a) {
    uint16_t hd = w16_arg16(a);
    int16_t x = (int16_t)w16_arg16(a), y = (int16_t)w16_arg16(a);
    int16_t cw = (int16_t)w16_arg16(a), ch = (int16_t)w16_arg16(a);
    uint32_t rop = w16_arg32(a);
    struct gdi_target dt;
    struct w16_gdiobj *dc = target(w, hd, &dt);
    if (dc) {
        int l = x, t = y, r = x + cw, bt = y + ch;
        dev_rect(dc, &l, &t, &r, &bt);
        int64_t br = brush_of(w, dc->brush);
        struct gdi_blit b = { .dst = &dt, .x = l, .y = t, .w = r - l, .h = bt - t, .rop = rop,
                              .brush = br < 0 ? 0xFFFFFF : (uint32_t)br };
        uint32_t pbuf[64];
        pattern_of(w, dc, dc->brush, &dt, &b, pbuf);
        gdi_bitblt(&b);
    }
    gdi_done(w, dc);
    w->cpu.r[R_AX].w = dc != 0;
    return 14;
}

void w16_gdi_fill(struct w16 *w, uint16_t hdc, int l, int t, int r, int b, uint16_t brush) {
    int64_t br = brush_of(w, brush);
    if (br < 0) return;
    struct gdi_target dt;
    struct w16_gdiobj *dc = target(w, hdc, &dt);
    if (dc) {
        dev_rect(dc, &l, &t, &r, &b);
        struct gdi_blit bl = { .dst = &dt, .x = l, .y = t, .w = r - l, .h = b - t,
                               .rop = 0x00F00021, .brush = (uint32_t)br };
        uint32_t pbuf[64];
        pattern_of(w, dc, brush, &dt, &bl, pbuf);
        gdi_bitblt(&bl);
    }
    gdi_done(w, dc);
}

void w16_gdi_draw_argb(struct w16 *w, uint16_t hdc, int x, int y, const uint32_t *px, int pw, int ph) {
    struct gdi_target t;
    struct w16_gdiobj *dc = target(w, hdc, &t);
    if (dc) { x = dev_x(dc, x); y = dev_y(dc, y); }
    for (int j = 0; dc && t.px && j < ph; j++)
        for (int i = 0; i < pw; i++) {
            uint32_t p = px[j * pw + i];
            int bx = x + i + t.ox, by = y + j + t.oy;
            if (!(p >> 24) || bx < t.x0 || by < t.y0 || bx >= t.x1 || by >= t.y1) continue;
            t.px[(size_t)by * t.w + bx] = t.mono ? ((p & 0xFFFFFF) ? 0xFFFFFF : 0) : (p & 0xFFFFFF);
        }
    gdi_done(w, dc);
}

void w16_gdi_invert(struct w16 *w, uint16_t hdc, int l, int t, int r, int b) {
    struct gdi_target dt;
    struct w16_gdiobj *dc = target(w, hdc, &dt);
    if (dc) {
        dev_rect(dc, &l, &t, &r, &b);
        struct gdi_blit bl = { .dst = &dt, .x = l, .y = t, .w = r - l, .h = b - t, .rop = 0x00550009 };
        gdi_bitblt(&bl);                         // DSTINVERT
    }
    gdi_done(w, dc);
}

// The raster operation a shape's inside is filled with: its DC's ROP2 mix
// over the brush, as GDI filled them -- R2_NOTXORPEN twice puts a button back
// (Calculator's press). FillRect alone is PATCOPY whatever the mix.
static uint32_t fill_rop(const struct w16_gdiobj *dc) {
    static const uint8_t R2[16] = { 0x00, 0x05, 0x0A, 0x0F, 0x50, 0x55, 0x5A, 0x5F,
                                    0xA0, 0xA5, 0xAA, 0xAF, 0xF0, 0xF5, 0xFA, 0xFF };
    unsigned m = dc->rop2 >= 1 && dc->rop2 <= 16 ? dc->rop2 : 13;
    return (uint32_t)R2[m - 1] << 16;
}

static int rectangle(struct w16 *w, struct w16_args *a) {
    uint16_t hd = w16_arg16(a);
    int l = (int16_t)w16_arg16(a), t = (int16_t)w16_arg16(a);
    int r = (int16_t)w16_arg16(a), b = (int16_t)w16_arg16(a);
    struct gdi_target dt;
    struct w16_gdiobj *dc = target(w, hd, &dt);
    if (dc) {
        dev_rect(dc, &l, &t, &r, &b);
        int64_t br = brush_of(w, dc->brush);
        int width;
        int nopen = pen_of(w, dc->pen, &width) < 0;
        if (br >= 0) {
            // inside the edge; with a NULL pen the whole box but its right and bottom rows, as GDI filled it
            struct gdi_blit bl = { .dst = &dt, .x = l + !nopen, .y = t + !nopen, .w = r - l - 1 - !nopen,
                                   .h = b - t - 1 - !nopen, .rop = fill_rop(dc), .brush = (uint32_t)br };
            uint32_t pbuf[64];
            pattern_of(w, dc, dc->brush, &dt, &bl, pbuf);
            gdi_bitblt(&bl);
        }
        int64_t pen = pen_of(w, dc->pen, &width);
        if (pen >= 0) {
            gdi_line(&dt, l, t, r - 1, t, (uint32_t)pen, width, dc->rop2);
            gdi_line(&dt, r - 1, t, r - 1, b - 1, (uint32_t)pen, width, dc->rop2);
            gdi_line(&dt, r - 1, b - 1, l, b - 1, (uint32_t)pen, width, dc->rop2);
            gdi_line(&dt, l, b - 1, l, t, (uint32_t)pen, width, dc->rop2);
        }
    }
    gdi_done(w, dc);
    w->cpu.r[R_AX].w = dc != 0;
    return 10;
}

// --- shapes: a coverage mask, filled with the brush and edged with the pen -----------


// mask[y * mw + x] set where the shape covers (x0 + x, y0 + y), device pixels.
struct mask { int x0, y0, w, h; uint8_t *m; };

static int mask_new(struct mask *k, int l, int t, int r, int b) {
    k->x0 = l; k->y0 = t; k->w = r - l; k->h = b - t;
    k->m = 0;
    if (k->w <= 0 || k->h <= 0 || (long)k->w * k->h > 16L * 1024 * 1024) return 0;
    k->m = calloc((size_t)k->w * k->h, 1);
    return k->m != 0;
}

static int mask_at(const struct mask *k, int x, int y) {
    return x >= 0 && y >= 0 && x < k->w && y < k->h && k->m[(size_t)y * k->w + x];
}

// The midpoint ellipse of radii a and b (Bresenham's, in integers): the
// widest x of each row dy = 0..b from the centre, into xm[0..b].
static void ellipse_widths(long a, long b, int *xm) {
    for (long i = 0; i <= b; i++) xm[i] = 0;
    if (a <= 0 || b <= 0) { if (b >= 0) xm[0] = (int)(a > 0 ? a : 0); return; }
    long long a2 = a * a, b2 = b * b, x = 0, y = b, dx = 0, dy = 2 * a2 * b;
    long long d = 4 * b2 - 4 * a2 * b + a2;          // the decision variable, times 4
    while (dx < dy) {                               // where the slope is under 1
        if (x > xm[y]) xm[y] = (int)x;
        x++;
        dx += 2 * b2;
        if (d < 0) d += 4 * (dx + b2);
        else { y--; dy -= 2 * a2; d += 4 * (dx - dy + b2); }
    }
    d = b2 * (2 * x + 1) * (2 * x + 1) + 4 * a2 * (y - 1) * (y - 1) - 4 * a2 * b2;
    while (y >= 0) {
        if (x > xm[y]) xm[y] = (int)x;
        y--;
        dy -= 2 * a2;
        if (d > 0) d += 4 * (a2 - dy);
        else { x++; dx += 2 * b2; d += 4 * (dx - dy + a2); }
    }
}

// How far each row of a W x H ellipse starts in from its box's left (and
// ends from its right): the midpoint ellipse of radii (W - 1) / 2 and
// (H - 1) / 2, an even size doubling its middle column or row -- 3.11's
// Ellipse, row for row (Calculator's corners, docs/design/w16-design.md). insets
// holds H rows; 0 when out of memory.
static int *ellipse_insets(int W, int H) {
    long a = (W - 1) / 2, b = (H - 1) / 2;
    int *xm = malloc(sizeof *xm * (size_t)(b + 1)), *in = malloc(sizeof *in * (size_t)(H > 0 ? H : 1));
    if (!xm || !in) { free(xm); free(in); return 0; }
    ellipse_widths(a, b, xm);
    for (int y = 0; y < H; y++) {
        int yy = y <= b ? y : H - 1 - y;
        int v = (int)(a - xm[b - yy]);
        in[y] = v > 0 ? v : 0;
    }
    free(xm);
    return in;
}

// The ellipse inside the mask's box.
static void mask_ellipse(struct mask *k) {
    int *in = ellipse_insets(k->w, k->h);
    for (int y = 0; in && y < k->h; y++)
        for (int x = in[y]; x < k->w - in[y]; x++) k->m[(size_t)y * k->w + x] = 1;
    free(in);
}

// The box with its corners rounded: each the quarter of an ellipse whose box
// is one more than the corner's size, the box's own size at most -- so a
// corner as big as the box is that box's Ellipse, as 3.11's was.
static void mask_roundrect(struct mask *k, int ew, int eh) {
    int cw = (ew < k->w - 1 ? ew : k->w - 1) + 1, ch = (eh < k->h - 1 ? eh : k->h - 1) + 1;
    int b = (ch - 1) / 2, *in = ew > 0 && eh > 0 ? ellipse_insets(cw, ch) : 0;
    for (int y = 0; y < k->h; y++) {
        int inset = 0;
        if (in && y < b) inset = in[y];
        else if (in && y >= k->h - b) inset = in[k->h - 1 - y];
        for (int x = inset; x < k->w - inset; x++) k->m[(size_t)y * k->w + x] = 1;
    }
    free(in);
}

static long ceil_half(long v) { return v >= 0 ? (v + 1) / 2 : -(-v / 2); }

// Polygons, each `n[i]` points of `pt` (device pixels), filled ALTERNATE (1)
// or WINDING (2) by the rows' middles, as GDI's scan conversion.
static void mask_polygons(struct mask *k, const int *pt, const int *n, int npoly, int mode) {
    int total = 0;
    for (int i = 0; i < npoly; i++) total += n[i];
    long *xs = malloc(sizeof *xs * (size_t)(total + 1));
    int *dir = malloc(sizeof *dir * (size_t)(total + 1));
    if (!xs || !dir) { free(xs); free(dir); return; }
    for (int y = 0; y < k->h; y++) {
        long Y2 = 2L * (k->y0 + y) + 1;          // the row's middle, in half pixels
        int c = 0, base = 0;
        for (int p = 0; p < npoly; base += n[p], p++)
            for (int i = 0; i < n[p]; i++) {
                const int *a = pt + 2 * (base + i), *b = pt + 2 * (base + (i + 1) % n[p]);
                long ya = 2L * a[1], yb = 2L * b[1];
                if (ya == yb || !((ya <= Y2 && Y2 < yb) || (yb <= Y2 && Y2 < ya))) continue;
                // x at Y2, doubled: the crossing's place in half pixels
                xs[c] = 2L * a[0] + (Y2 - ya) * (2L * (b[0] - a[0])) / (yb - ya);
                dir[c++] = yb > ya ? 1 : -1;
            }
        for (int i = 1; i < c; i++)              // sort the crossings left to right
            for (int j = i; j > 0 && xs[j - 1] > xs[j]; j--) {
                long tx = xs[j]; xs[j] = xs[j - 1]; xs[j - 1] = tx;
                int td = dir[j]; dir[j] = dir[j - 1]; dir[j - 1] = td;
            }
        int wind = 0;
        for (int i = 0; i + 1 < c; i++) {
            wind += dir[i];
            int in = mode == 2 ? wind != 0 : !(i & 1);
            if (!in) continue;
            // pixels whose middles (2x + 1) lie in [xs[i], xs[i + 1])
            long from = ceil_half(xs[i] - 1) - k->x0, to = ceil_half(xs[i + 1] - 1) - k->x0;
            if (from < 0) from = 0;
            if (to > k->w) to = k->w;
            for (long x = from; x < to; x++) k->m[(size_t)y * k->w + x] = 1;
        }
    }
    free(xs);
    free(dir);
}

// The mask's pixels in the DC's brush, row runs as PATCOPY blits (the
// pattern and the clip are gdi_bitblt's).
static void fill_mask(struct w16 *w, const struct w16_gdiobj *dc, struct gdi_target *t, const struct mask *k) {
    int64_t br = brush_of(w, dc->brush);
    if (br < 0 || !k->m) return;
    uint32_t pbuf[64];
    struct gdi_blit tpl = { .dst = t, .h = 1, .rop = fill_rop(dc), .brush = (uint32_t)br };
    pattern_of(w, dc, dc->brush, t, &tpl, pbuf);
    for (int y = 0; y < k->h; y++)
        for (int x = 0; x < k->w; ) {
            if (!k->m[(size_t)y * k->w + x]) { x++; continue; }
            int e = x;
            while (e < k->w && k->m[(size_t)y * k->w + e]) e++;
            struct gdi_blit b = tpl;
            b.x = k->x0 + x;
            b.y = k->y0 + y;
            b.w = e - x;
            gdi_bitblt(&b);
            x = e;
        }
}

// The mask's edge -- a covered pixel with a neighbour outside -- in the DC's pen.
static void edge_mask(struct w16 *w, const struct w16_gdiobj *dc, struct gdi_target *t, const struct mask *k) {
    int width;
    int64_t pen = pen_of(w, dc->pen, &width);
    if (pen < 0 || !k->m) return;
    for (int y = 0; y < k->h; y++)
        for (int x = 0; x < k->w; x++)
            if (mask_at(k, x, y) && (!mask_at(k, x - 1, y) || !mask_at(k, x + 1, y) || !mask_at(k, x, y - 1) ||
                                     !mask_at(k, x, y + 1)))
                gdi_pixel(t, k->x0 + x, k->y0 + y, (uint32_t)pen, dc->rop2);
}

static int is_edge(const struct mask *k, int x, int y) {
    return mask_at(k, x, y) && (!mask_at(k, x - 1, y) || !mask_at(k, x + 1, y) || !mask_at(k, x, y - 1) ||
                                !mask_at(k, x, y + 1));
}

// A closed shape: its edge in the pen, the rest of it in the brush -- each
// pixel once, so a mix (R2_NOTXORPEN) drawn twice undoes itself. With a
// NULL pen the brush fills the edge too.
static void fill_and_edge(struct w16 *w, const struct w16_gdiobj *dc, struct gdi_target *t, struct mask *k) {
    int width;
    int64_t pen = pen_of(w, dc->pen, &width);
    uint8_t *edge = pen >= 0 && k->m ? calloc((size_t)k->w * k->h, 1) : 0;
    if (!edge) {
        if (pen < 0) fill_mask(w, dc, t, k);
        else edge_mask(w, dc, t, k);
        return;
    }
    for (int y = 0; y < k->h; y++)
        for (int x = 0; x < k->w; x++) edge[(size_t)y * k->w + x] = (uint8_t)is_edge(k, x, y);
    for (size_t i = 0; i < (size_t)k->w * k->h; i++) if (edge[i]) k->m[i] = 0;
    fill_mask(w, dc, t, k);
    for (int y = 0; y < k->h; y++)
        for (int x = 0; x < k->w; x++)
            if (edge[(size_t)y * k->w + x]) gdi_pixel(t, k->x0 + x, k->y0 + y, (uint32_t)pen, dc->rop2);
    free(edge);
}

// --- arcs: Arc, Pie, Chord -------------------------------------------------------
//
// AS 3.11 MADE THEM, measured pixel for pixel (samples/shapes.asm): the
// ellipse's own outline pixels, counterclockwise as the screen shows it from
// the radial line through the first point to the one through the second --
// then, for a pie, a line from the arc's end to the centre pixel and one from
// the centre back to its start; for a chord, one from the end to the start.
// That closed outline is a polygon, filled as Polygon fills.

enum { ARC_ARC, ARC_CHORD, ARC_PIE };

struct arc_px { int x, y; double d; };

static int arc_px_cmp(const void *a, const void *b) {
    double d = ((const struct arc_px *)a)->d - ((const struct arc_px *)b)->d;
    return d < 0 ? -1 : d > 0;
}

// gdi_line's pixels, its end left out, into the mask.
static void mask_line(struct mask *k, int x0, int y0, int x1, int y1) {
    int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
    while (x0 != x1 || y0 != y1) {
        int x = x0 - k->x0, y = y0 - k->y0;
        if (x >= 0 && y >= 0 && x < k->w && y < k->h) k->m[(size_t)y * k->w + x] = 1;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

// What the closed outline `line` encloses inside the ellipse `e`, grown
// from the pixels `k` already holds (the polygon of its points, which misses
// some beside the curve): a 4-connected fill, which no 8-connected outline
// lets through.
static void enclosed(struct mask *k, const struct mask *e, const struct mask *line) {
    size_t n = (size_t)k->w * k->h, top = 0;
    size_t *stack = malloc(sizeof *stack * (n + 1));
    if (!stack) return;
    for (size_t i = 0; i < n; i++) {
        k->m[i] = (uint8_t)(k->m[i] && e->m[i] && !line->m[i]);
        if (k->m[i]) stack[top++] = i;
    }
    while (top) {
        size_t i = stack[--top];
        int x = (int)(i % (size_t)k->w), y = (int)(i / (size_t)k->w);
        const int nx[4] = { x - 1, x + 1, x, x }, ny[4] = { y, y, y - 1, y + 1 };
        for (int d = 0; d < 4; d++) {
            if (nx[d] < 0 || ny[d] < 0 || nx[d] >= k->w || ny[d] >= k->h) continue;
            size_t j = (size_t)ny[d] * k->w + nx[d];
            if (k->m[j] || !e->m[j] || line->m[j]) continue;
            k->m[j] = 1;
            stack[top++] = j;
        }
    }
    free(stack);
}

// Arc's, Chord's and Pie's work, in logical units.
static int arc_shape(struct w16 *w, uint16_t hdc, int kind, int l, int t, int r, int b, int x1, int y1, int x2,
                     int y2) {
    struct gdi_target dt;
    struct w16_gdiobj *dc = target(w, hdc, &dt);
    struct mask e = { 0 }, line = { 0 }, k = { 0 };
    struct arc_px *px = 0;
    int *pt = 0;
    if (!dc) goto done;
    dev_rect(dc, &l, &t, &r, &b);
    x1 = dev_x(dc, x1); y1 = dev_y(dc, y1);
    x2 = dev_x(dc, x2); y2 = dev_y(dc, y2);
    if (!mask_new(&e, l, t, r, b) || !mask_new(&line, l, t, r, b)) goto done;
    mask_ellipse(&e);
    // the sweep, from the box's middle in whole pixels, y up
    double cx = floor((l + r) / 2.0), cy = floor((t + b) / 2.0), two_pi = 2 * M_PI;
    double as = atan2(cy - y1, x1 - cx), ae = atan2(cy - y2, x2 - cx);
    double sweep = fmod(ae - as + 2 * two_pi, two_pi);
    int whole = (x1 == x2 && y1 == y2) || sweep == 0;
    int n = 0, edges = 0;
    for (int y = 0; y < e.h; y++)
        for (int x = 0; x < e.w; x++) edges += is_edge(&e, x, y);
    px = malloc(sizeof *px * (size_t)(edges + 1));
    if (!px) goto done;
    for (int y = 0; y < e.h; y++)
        for (int x = 0; x < e.w; x++) {
            if (!is_edge(&e, x, y)) continue;
            double d = fmod(atan2(cy - (t + y), (l + x) - cx) - as + 2 * two_pi, two_pi);
            if (whole || d <= sweep + 1e-9) px[n++] = (struct arc_px){ l + x, t + y, d };
        }
    qsort(px, (size_t)n, sizeof *px, arc_px_cmp);
    for (int i = 0; i < n; i++) line.m[(size_t)(px[i].y - t) * line.w + (px[i].x - l)] = 1;
    int ccx = (int)floor((l + r - 1) / 2.0), ccy = (int)floor((t + b - 1) / 2.0);   // the radii's centre pixel
    if (n && !whole && kind == ARC_PIE) {
        mask_line(&line, px[n - 1].x, px[n - 1].y, ccx, ccy);
        mask_line(&line, ccx, ccy, px[0].x, px[0].y);
    } else if (n && !whole && kind == ARC_CHORD)
        mask_line(&line, px[n - 1].x, px[n - 1].y, px[0].x, px[0].y);
    int width;
    int64_t pen = pen_of(w, dc->pen, &width);
    if (kind != ARC_ARC && n && mask_new(&k, l, t, r, b)) {
        if (whole) memcpy(k.m, e.m, (size_t)e.w * e.h);
        else {
            int np = n + (kind == ARC_PIE);
            pt = malloc(sizeof *pt * 2 * (size_t)np);
            if (!pt) goto done;
            for (int i = 0; i < n; i++) { pt[2 * i] = px[i].x; pt[2 * i + 1] = px[i].y; }
            if (kind == ARC_PIE) { pt[2 * n] = ccx; pt[2 * n + 1] = ccy; }
            mask_polygons(&k, pt, &np, 1, 1);
            enclosed(&k, &e, &line);
        }
        for (size_t i = 0; i < (size_t)k.w * k.h; i++)
            if (line.m[i]) k.m[i] = (uint8_t)(pen < 0);   // the outline is the pen's, or the brush's with none
        fill_mask(w, dc, &dt, &k);
    }
    if (pen >= 0)
        for (int y = 0; y < line.h; y++)
            for (int x = 0; x < line.w; x++)
                if (line.m[(size_t)y * line.w + x]) gdi_pixel(&dt, l + x, t + y, (uint32_t)pen, dc->rop2);
done:
    free(e.m);
    free(line.m);
    free(k.m);
    free(px);
    free(pt);
    gdi_done(w, dc);
    return dc != 0;
}

// Ellipse's work, in logical units: the box's right and bottom left out.
static int ellipse(struct w16 *w, uint16_t hdc, int l, int t, int r, int b) {
    struct gdi_target dt;
    struct w16_gdiobj *dc = target(w, hdc, &dt);
    if (dc) {
        dev_rect(dc, &l, &t, &r, &b);
        struct mask k;
        if (mask_new(&k, l, t, r, b)) {
            mask_ellipse(&k);
            fill_and_edge(w, dc, &dt, &k);
        }
        free(k.m);
    }
    gdi_done(w, dc);
    return dc != 0;
}

// RoundRect's work, in logical units: the box's right and bottom left out.
static int roundrect(struct w16 *w, uint16_t hdc, int l, int t, int r, int b, int ew, int eh) {
    struct gdi_target dt;
    struct w16_gdiobj *dc = target(w, hdc, &dt);
    if (dc) {
        dev_rect(dc, &l, &t, &r, &b);
        ew = abs(dev_w(dc, ew));
        eh = abs(dev_h(dc, eh));
        struct mask k;
        if (mask_new(&k, l, t, r, b)) {
            mask_roundrect(&k, ew, eh);
            fill_and_edge(w, dc, &dt, &k);
        }
        free(k.m);
    }
    gdi_done(w, dc);
    return dc != 0;
}

// Polygon's and PolyPolygon's work: `pt` logical, mapped here; each outline
// closed in the pen, the inside in the brush by the DC's fill mode.
static int polygons(struct w16 *w, uint16_t hdc, int *pt, const int *n, int npoly, int fill) {
    struct gdi_target dt;
    struct w16_gdiobj *dc = target(w, hdc, &dt);
    if (dc) {
        int total = 0, l = INT_MAX, tp = INT_MAX, r = INT_MIN, b = INT_MIN;
        for (int i = 0; i < npoly; i++) total += n[i];
        for (int i = 0; i < total; i++) {
            pt[2 * i] = dev_x(dc, pt[2 * i]);
            pt[2 * i + 1] = dev_y(dc, pt[2 * i + 1]);
            if (pt[2 * i] < l) l = pt[2 * i];
            if (pt[2 * i] > r) r = pt[2 * i];
            if (pt[2 * i + 1] < tp) tp = pt[2 * i + 1];
            if (pt[2 * i + 1] > b) b = pt[2 * i + 1];
        }
        struct mask k = { 0 };
        if (fill && total && mask_new(&k, l, tp, r + 1, b + 1)) {
            mask_polygons(&k, pt, n, npoly, dc->fill_mode);
            fill_mask(w, dc, &dt, &k);
        }
        free(k.m);
        int width;
        int64_t pen = pen_of(w, dc->pen, &width);
        if (width > 1) width = abs(dev_w(dc, width));
        for (int p = 0, base = 0; pen >= 0 && p < npoly; base += n[p], p++)
            for (int i = 0; i + (fill ? 0 : 1) < n[p]; i++) {
                const int *a = pt + 2 * (base + i), *c = pt + 2 * (base + (i + 1) % n[p]);
                gdi_line(&dt, a[0], a[1], c[0], c[1], (uint32_t)pen, width ? width : 1, dc->rop2);
            }
    }
    gdi_done(w, dc);
    return dc != 0;
}

// --- DIBs ----------------------------------------------------------------------

// A BITMAPINFO at a far pointer: its header and palette, checked against
// the segment. NULL after setting a fault.
static const uint8_t *bmi_at(struct w16 *w, uint32_t far, int usage, struct gdi_dib *d, uint16_t hdc) {
    uint16_t sel = (uint16_t)(far >> 16), off = (uint16_t)far;
    const uint8_t *p = cpu16_ptr(&w->cpu, sel, off, 12, 0);
    if (!p) return 0;
    // The header plus the largest palette, or whatever of it the segment holds.
    uint32_t avail = 0;
    for (uint32_t n = 40 + 256 * 4; n >= 12; n /= 2)
        if (cpu16_ptr(&w->cpu, sel, off, n, 0)) { avail = n; break; }
        else w->cpu.fault = 0;
    if (gdi_dib_header(p, avail, usage == 1, d) < 0) {
        cpu16_set_fault(&w->cpu, FAULT_API, "a bitmap in a format w16 cannot read (compressed?)");
        return 0;
    }
    // DIB_PAL_COLORS: the table is 16-bit indices into the logical palette the DC has selected -- the
    // grey ramp gdi_dib_header left stands when it has none.
    const struct w16_gdiobj *dc = obj(w, hdc, GDI_DC), *lp = dc ? obj(w, dc->palette, GDI_PALETTE) : 0;
    if (usage == 1 && lp && lp->px) {
        const uint8_t *e = p + (d->header_len - d->ncolors * 2);
        for (unsigned i = 0; i < d->ncolors; i++) {
            unsigned idx = (unsigned)(e[2 * i] | e[2 * i + 1] << 8);
            d->pal[i] = idx < (unsigned)lp->bw ? w16_vga(lp->px[idx]) : 0;
        }
    }
    return p;
}

// Rows [first, first + n) of a DIB's bits, numbered from the BOTTOM as
// Windows numbers a bottom-up DIB's scan lines. NULL after a fault.
static const uint8_t *dib_bits(struct w16 *w, uint32_t far, const struct gdi_dib *d, unsigned n) {
    return cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, d->stride * (n ? n : 1), 0);
}

static int create_dibitmap(struct w16 *w, struct w16_args *a) {
    uint16_t hdc = w16_arg16(a);                 // every bitmap is the display's; its palette is what a PAL_COLORS table names
    uint32_t lpbmih = w16_arg32(a), init = w16_arg32(a), lpbits = w16_arg32(a), lpbmi = w16_arg32(a);
    uint16_t usage = w16_arg16(a);
    struct gdi_dib d;
    if (!bmi_at(w, lpbmih, 0, &d, hdc)) return -1;
    int bh = d.h < 0 ? -d.h : d.h;
    uint16_t h;
    struct w16_gdiobj *bm = new_bitmap(w, d.w, bh, 0, &h);
    if (bm && (init & 4)) {                      // CBM_INIT
        static struct gdi_dib pd;                // the task thread's alone; a palette is 1 KiB
        if (!bmi_at(w, lpbmi, usage, &pd, hdc)) return -1;
        const uint8_t *bits = dib_bits(w, lpbits, &pd, (unsigned)bh);
        if (!bits) return -1;
        for (int y = 0; y < bh; y++) {
            const uint8_t *row = bits + (size_t)(pd.h < 0 ? y : bh - 1 - y) * pd.stride;
            for (int x = 0; x < d.w && x < pd.w; x++) bm->px[(size_t)y * d.w + x] = gdi_dib_px(&pd, row, x);
        }
    }
    w->cpu.r[R_AX].w = h;
    return 20;
}

uint16_t w16_gdi_bitmap_of_dib(struct w16 *w, const uint8_t *dib, uint32_t len) {
    struct gdi_dib d;
    if (gdi_dib_header(dib, len, 0, &d) < 0) return 0;
    int bh = d.h < 0 ? -d.h : d.h;
    if ((uint64_t)d.header_len + (uint64_t)d.stride * (unsigned)bh > len) return 0;
    // Monochrome only when its two colours are black then white -- Windows'
    // rule, so a mask stays a mask and a two-colour picture keeps its colours.
    int mono = d.bpp == 1 && d.ncolors == 2 && (d.pal[0] & 0xFFFFFF) == 0 && (d.pal[1] & 0xFFFFFF) == 0xFFFFFF;
    uint16_t h;
    struct w16_gdiobj *bm = new_bitmap(w, d.w, bh, mono, &h);
    if (!bm) return 0;
    const uint8_t *bits = dib + d.header_len;
    for (int y = 0; y < bh; y++) {
        const uint8_t *row = bits + (size_t)(d.h < 0 ? y : bh - 1 - y) * d.stride;
        for (int x = 0; x < d.w; x++) bm->px[(size_t)y * d.w + x] = gdi_dib_px(&d, row, x);
    }
    return h;
}

// The 256-colour display's 20 static colours, at their places: 0-9 and 246-255 (GetSystemPaletteEntries).
static const uint32_t SYS20[20] = { 0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xC0C0C0,
                                    0xC0DCC0, 0xA6CAF0, 0xFFFBF0, 0xA0A0A4, 0x808080, 0xFF0000, 0x00FF00,
                                    0xFFFF00, 0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF };

// A pixel as the display's device-dependent bitmaps hold it, one byte: the static colour nearest it.
static unsigned dev_index(uint32_t px) {
    static uint32_t shade[20];                   // SYS20 as the display shows it, worked out once
    if (!shade[19]) for (unsigned i = 0; i < 20; i++) shade[i] = w16_vga(SYS20[i]);
    unsigned best = 0;
    long bd = -1;
    for (unsigned i = 0; i < 20; i++) {
        uint32_t c = shade[i];
        long dr = (long)(px >> 16 & 0xFF) - (long)(c >> 16 & 0xFF), dg = (long)(px >> 8 & 0xFF) - (long)(c >> 8 & 0xFF);
        long db = (long)(px & 0xFF) - (long)(c & 0xFF), d = dr * dr + dg * dg + db * db;
        if (bd < 0 || d < bd) { bd = d; best = i; }
    }
    return best < 10 ? best : best + 236;
}

// A colour's index in a DIB's table: a cache in front of the search, as a picture repeats its colours.
#define PAL_CACHE 4096
struct pal_cache { uint32_t px[PAL_CACHE]; uint16_t idx[PAL_CACHE]; };   // idx 0: empty, else index + 1

static unsigned pal_slot(uint32_t px) { return (px * 2654435761u) >> 20; }

// The exact entry for px in pal[0..n), or the nearest; -1 for an exact search that finds none.
static int pal_find(const uint32_t *pal, unsigned n, uint32_t px, int exact) {
    int best = -1;
    long bd = -1;
    for (unsigned i = 0; i < n; i++) {
        long dr = (long)(px >> 16 & 0xFF) - (long)(pal[i] >> 16 & 0xFF), dg = (long)(px >> 8 & 0xFF) - (long)(pal[i] >> 8 & 0xFF);
        long db = (long)(px & 0xFF) - (long)(pal[i] & 0xFF), d = dr * dr + dg * dg + db * db;
        if (!d) return (int)i;
        if (!exact && (bd < 0 || d < bd)) { bd = d; best = (int)i; }
    }
    return best;
}

static uint32_t dev_px(unsigned idx) {
    return idx < 10 ? w16_vga(SYS20[idx]) : idx >= 246 ? w16_vga(SYS20[idx - 236]) : 0;
}

// The 3.1 VGA driver's 16 colours, as a 4-plane bitmap's planes spell them:
// red, green and blue bits, then intensity -- 7 is the dark grey, 8 the light.
static const uint32_t VGA16[16] = {
    0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0x808080,
    0xC0C0C0, 0xFF0000, 0x00FF00, 0xFFFF00, 0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF,
};

uint16_t w16_gdi_bitmap_of_ddb(struct w16 *w, const uint8_t *p, uint32_t len) {
    if (len < 10) return 0;
    int bw = p[2] | p[3] << 8, bh = p[4] | p[5] << 8, wb = p[6] | p[7] << 8, planes = p[8], bpp = p[9];
    uint64_t bits = (uint64_t)wb * (unsigned)bh * (unsigned)planes;
    if (bw <= 0 || bh <= 0 || bits + 10 > len || wb < (bw * bpp + 7) / 8) return 0;
    const uint8_t *b = p + (len - bits >= 14 ? 14 : 10);   // BITMAP's bmBits pointer kept, or not
    int mono = planes == 1 && bpp == 1;
    if (!mono && !(planes == 4 && bpp == 1) && !(planes == 1 && bpp == 24)) return 0;
    uint16_t h;
    struct w16_gdiobj *bm = new_bitmap(w, bw, bh, mono, &h);
    if (!bm) return 0;
    for (int y = 0; y < bh; y++)
        for (int x = 0; x < bw; x++) {
            uint32_t px;
            if (mono) {
                px = b[(size_t)y * wb + x / 8] >> (7 - x % 8) & 1 ? 0xFFFFFF : 0;
            } else if (planes == 4) {            // each plane whole, one after another
                unsigned v = 0;
                for (int pl = 0; pl < 4; pl++)
                    v |= (unsigned)(b[(size_t)pl * wb * bh + (size_t)y * wb + x / 8] >> (7 - x % 8) & 1) << pl;
                px = w16_colorref_px((VGA16[v] & 0xFF) << 16 | (VGA16[v] & 0xFF00) | VGA16[v] >> 16);
            } else {
                const uint8_t *q = b + (size_t)y * wb + (size_t)x * 3;
                px = w16_colorref_px((uint32_t)q[2] | (uint32_t)q[1] << 8 | (uint32_t)q[0] << 16);
            }
            bm->px[(size_t)y * bw + x] = px;
        }
    return h;
}

static int set_dibits_to_device(struct w16 *w, struct w16_args *a) {
    uint16_t hdc = w16_arg16(a);
    int16_t xd = (int16_t)w16_arg16(a), yd = (int16_t)w16_arg16(a);
    int16_t cx = (int16_t)w16_arg16(a), cy = (int16_t)w16_arg16(a);
    int16_t xs = (int16_t)w16_arg16(a), ys = (int16_t)w16_arg16(a);
    uint16_t start = w16_arg16(a), lines = w16_arg16(a);
    uint32_t lpbits = w16_arg32(a), lpbmi = w16_arg32(a);
    uint16_t usage = w16_arg16(a);
    struct gdi_dib d;
    if (!bmi_at(w, lpbmi, usage, &d, hdc)) return -1;
    const uint8_t *bits = dib_bits(w, lpbits, &d, lines);
    if (!bits) return -1;
    int dib_h = d.h < 0 ? -d.h : d.h;
    struct gdi_target t;
    struct w16_gdiobj *dc = target(w, hdc, &t);
    if (dc) { xd = (int16_t)dev_x(dc, xd); yd = (int16_t)dev_y(dc, yd); }
    if (dc && t.px) {
        for (int i = 0; i < cy; i++) {
            // Destination row yd+i shows DIB row (from the bottom) ys+cy-1-i.
            int dib_row = d.h < 0 ? dib_h - 1 - (ys + i) : ys + cy - 1 - i;
            if (dib_row < (int)start || dib_row >= (int)start + (int)lines) continue;
            int ty = yd + i + t.oy;
            if (ty < t.y0 || ty >= t.y1) continue;
            const uint8_t *row = bits + (size_t)(dib_row - start) * d.stride;
            for (int j = 0; j < cx; j++) {
                int sxp = xs + j, tx = xd + j + t.ox;
                if (sxp < 0 || sxp >= d.w || tx < t.x0 || tx >= t.x1) continue;
                t.px[(size_t)ty * t.w + tx] = gdi_dib_px(&d, row, sxp);
            }
        }
    }
    gdi_done(w, dc);
    w->cpu.r[R_AX].w = lines;
    return 28;
}

// --- objects -------------------------------------------------------------------

static uint16_t select_object(struct w16 *w, uint16_t hdc, uint16_t h) {
    struct w16_gdiobj *dc = obj(w, hdc, GDI_DC);
    if (!dc) return 0;
    uint16_t old = 0;
    switch (type_of(w, h)) {
    case GDI_PEN:   old = dc->pen; dc->pen = h; break;
    case GDI_BRUSH: old = dc->brush; dc->brush = h; break;
    case GDI_FONT:  old = dc->font; dc->font = h; break;
    case GDI_BITMAP: {
        if (dc->hwnd || dc->screen) return 0;
        struct w16_gdiobj *bm = obj(w, h, GDI_BITMAP), *was = obj(w, dc->bitmap, GDI_BITMAP);
        if (!bm || (bm->in_dc && bm->in_dc != hdc)) return 0;
        if (was) was->in_dc = 0;
        old = dc->bitmap ? dc->bitmap : DEFAULT_BITMAP;
        dc->bitmap = h;
        bm->in_dc = hdc;
        break;
    }
    default:
        if (h == DEFAULT_BITMAP && !dc->hwnd) {   // the default bitmap back
            struct w16_gdiobj *was = obj(w, dc->bitmap, GDI_BITMAP);
            if (was) was->in_dc = 0;
            old = dc->bitmap;
            dc->bitmap = 0;
        }
        break;
    }
    return old;
}

static void delete_object(struct w16 *w, uint16_t h) {
    int t = type_of(w, h);
    if (t == GDI_FREE || h < GDI_BASE) return;   // stock objects are never deleted
    struct w16_gdiobj *o = slot_of(w, h);
    if (t == GDI_BITMAP) {
        if (o->in_dc) return;                    // still selected: Windows refuses
        if (o->wing) w16_wing_free(w, o);
        free(o->px);
    }
    if (t == GDI_FONT) free(o->lf);
    if (t == GDI_BRUSH || t == GDI_PALETTE) free(o->px);
    if (t == GDI_DC) {
        if ((o->hwnd || o->screen) && !o->owned) return;
        struct w16_gdiobj *bm = obj(w, o->bitmap, GDI_BITMAP);
        if (bm) bm->in_dc = 0;
        dc_clip_free(o);
        free(o->saved);
    }
    if (t == GDI_REGION) urgn_free(&o->rg);
    memset(o, 0, sizeof *o);
}

const uint32_t *w16_gdi_bitmap_pixels(struct w16 *w, uint16_t h, int *bw, int *bh) {
    struct w16_gdiobj *bm = obj(w, h, GDI_BITMAP);
    if (!bm) return 0;
    *bw = bm->bw;
    *bh = bm->bh;
    return bm->px;
}

uint16_t w16_gdi_bitmap_from(struct w16 *w, const uint32_t *px, int bw, int bh) {
    uint16_t h;
    struct w16_gdiobj *bm = new_bitmap(w, bw, bh, 0, &h);
    if (bm) memcpy(bm->px, px, (size_t)bw * bh * 4);
    return h;
}

void w16_gdi_delete(struct w16 *w, uint16_t h) { delete_object(w, h); }

int w16_gdi_scroll(struct w16 *w, uint16_t hdc, int dx, int dy, const int16_t *scroll, const int16_t *clip,
                   int16_t upd[4]) {
    struct gdi_target t;
    struct w16_gdiobj *dc = target(w, hdc, &t);
    memset(upd, 0, 8);
    if (!dc || !t.px) { gdi_done(w, dc); return dc != 0; }
    // In device pixels: what moves (the scroll rectangle, else everything)
    // and where it may land (the clip, else the scroll rectangle).
    int l = t.x0 - t.ox, tp = t.y0 - t.oy, r = t.x1 - t.ox, b = t.y1 - t.oy;
    if (scroll) { l = scroll[0]; tp = scroll[1]; r = scroll[2]; b = scroll[3]; dev_rect(dc, &l, &tp, &r, &b); }
    int cl = l, ct = tp, cr = r, cb = b;
    if (clip) { cl = clip[0]; ct = clip[1]; cr = clip[2]; cb = clip[3]; dev_rect(dc, &cl, &ct, &cr, &cb); }
    dx = dev_w(dc, dx);
    dy = scale(dy, dc->vext[1], dc->wext[1]);
    // the destination: the source moved, inside the clip and what the DC may draw on
    int x0 = l + dx, y0 = tp + dy, x1 = r + dx, y1 = b + dy;
    if (x0 < cl) x0 = cl;
    if (y0 < ct) y0 = ct;
    if (x1 > cr) x1 = cr;
    if (y1 > cb) y1 = cb;
    if (x0 < t.x0 - t.ox) x0 = t.x0 - t.ox;
    if (y0 < t.y0 - t.oy) y0 = t.y0 - t.oy;
    if (x1 > t.x1 - t.ox) x1 = t.x1 - t.ox;
    if (y1 > t.y1 - t.oy) y1 = t.y1 - t.oy;
    if (x1 > x0 && y1 > y0) {
        int wdt = x1 - x0, hgt = y1 - y0;
        for (int k = 0; k < hgt; k++) {
            int row = dy > 0 ? hgt - 1 - k : k;    // overlapping: copy away from the move
            uint32_t *d = t.px + (size_t)(y0 + row + t.oy) * t.w + x0 + t.ox;
            const uint32_t *sp = t.px + (size_t)(y0 + row - dy + t.oy) * t.w + x0 - dx + t.ox;
            memmove(d, sp, (size_t)wdt * 4);
        }
    }
    // What was uncovered: the strip the move left behind, inside the clip.
    int ul = cl > l ? cl : l, ut = ct > tp ? ct : tp, ur = cr < r ? cr : r, ub = cb < b ? cb : b;
    if (dy > 0) ub = ut + dy; else if (dy < 0) ut = ub + dy;
    if (dx > 0) ur = ul + dx; else if (dx < 0) ul = ur + dx;
    if (!dx && !dy) ur = ul;
    if (ur > ul && ub > ut) {
        int16_t u[4] = { (int16_t)log_x(dc, ul), (int16_t)log_y(dc, ut), (int16_t)log_x(dc, ur), (int16_t)log_y(dc, ub) };
        memcpy(upd, u, 8);
    }
    gdi_done(w, dc);
    return 1;
}

// A DC's text colour (a COLORREF), as GetTextColor answers; 0 for a bad DC.
uint32_t w16_gdi_text_color(struct w16 *w, uint16_t hdc) {
    struct w16_gdiobj *o = obj(w, hdc, GDI_DC);
    return o ? o->text : 0;
}

// SetTextColor's work for w16's own drawing on a program's DC: the COLORREF it had.
uint32_t w16_gdi_swap_text_color(struct w16 *w, uint16_t hdc, uint32_t cr) {
    struct w16_gdiobj *o = obj(w, hdc, GDI_DC);
    if (!o) return 0;
    uint32_t old = o->text;
    o->text = cr & 0xFFFFFF;
    return old;
}

// A region object's rectangles copied into `out`: 0, or -1 when hrgn is none.
int w16_gdi_region_copy(struct w16 *w, uint16_t hrgn, struct urgn *out) {
    struct w16_gdiobj *r = obj(w, hrgn, GDI_REGION);
    return r ? urgn_copy(out, &r->rg) : -1;
}

void w16_gdi_region_set(struct w16 *w, uint16_t hrgn, const int16_t rc[4]) {
    struct w16_gdiobj *r = obj(w, hrgn, GDI_REGION);
    if (r) rgn_set(r, rc[0], rc[1], rc[2], rc[3]);
}

static uint16_t device_caps(uint16_t index) {
    switch (index) {
    case 2:  return 1;                           // TECHNOLOGY: DT_RASDISPLAY
    case 4:  return 208;                         // HORZSIZE, mm
    case 6:  return 156;                         // VERTSIZE
    case 8:  return 640;                         // HORZRES
    case 10: return 480;                         // VERTRES
    case 12: return w16_colors16() ? 1 : 8;      // BITSPIXEL
    case 14: return w16_colors16() ? 4 : 1;      // PLANES: the 16-colour VGA's four
    case 16: return 0xFFFF;                      // NUMBRUSHES
    case 18: return 0xFFFF;                      // NUMPENS
    case 22: return 0;                           // NUMFONTS
    case 24: return w16_colors16() ? 16 : 20;    // NUMCOLORS: the 16, or a 256-colour VGA's static ones
    case 38: return 0x0699;                      // RASTERCAPS: bitblt, bitmap64, DIBs, stretch
    case 40: return 36;                          // ASPECTX
    case 42: return 36;                          // ASPECTY
    case 44: return 51;                          // ASPECTXY
    case 88: return 96;                          // LOGPIXELSX
    case 90: return 96;                          // LOGPIXELSY
    case 104: return w16_colors16() ? 0 : 256;   // SIZEPALETTE
    default: return 0;
    }
}

// --- the dispatcher ----------------------------------------------------------------

static void set32(struct cpu16 *c, uint32_t v) {
    c->r[R_AX].w = (uint16_t)v;
    c->r[R_DX].w = (uint16_t)(v >> 16);
}

// SetBkColor(hdc, crColor) -> COLORREF
// SetTextColor(hdc, crColor) -> COLORREF
// Windows: The colour behind text, hatches and dashed lines, and the colour of text; each returns
// the old one. On a 16-colour VGA a colour that is no solid one draws as the nearest.
// w16: The same; a colour is shown as Windows 3.11's 256-colour VGA driver showed it -- its 20
// static colours -- so a program looks as it did.
static int api_SetBkColor(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    struct w16_gdiobj *o;
    o = obj(w, w16_arg16(a), GDI_DC);
    uint32_t v = w16_arg32(a), old = 0;
    if (o) {
        uint32_t *f = ordinal == 1 ? &o->bk : &o->text;
        old = *f;
        *f = v & 0xFFFFFF;
    }
    set32(c, old);
    return 6;
}

// SetBkMode(hdc, iBkMode) -> int
// SetROP2(hdc, fnDrawMode) -> int
// Windows: Whether text fills its background (OPAQUE) or not (TRANSPARENT); and how a pen's colour
// combines with what is already there -- copy, invert, XOR... the 16 binary raster operations. Each
// returns the old mode.
// w16: The same; all 16 raster operations.
static int api_SetBkMode(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    struct w16_gdiobj *o;
    o = obj(w, w16_arg16(a), GDI_DC);
    uint16_t v = w16_arg16(a);
    int *f = o ? (ordinal == 2 ? &o->bk_mode : &o->rop2) : 0;
    c->r[R_AX].w = f ? (uint16_t)*f : 0;
    if (f && v) *f = v;
    return 4;
}

// LineTo(hdc, nXEnd, nYEnd) -> BOOL
// Windows: Draws a line in the current pen from the current position to a point, which becomes the
// position; the last pixel is left out.
// w16: The same, the last pixel left out too. A dashed or dotted pen draws solid.
static int api_LineTo(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    struct w16_gdiobj *o;
    (void)ordinal;
    uint16_t hdc = w16_arg16(a);
    int16_t x = (int16_t)w16_arg16(a), y = (int16_t)w16_arg16(a);
    struct gdi_target t;
    o = target(w, hdc, &t);
    if (o) {
        int width;
        int64_t pen = pen_of(w, o->pen, &width);
        if (width > 1) width = abs(dev_w(o, width));
        if (pen >= 0) gdi_line(&t, dev_x(o, o->cx), dev_y(o, o->cy), dev_x(o, x), dev_y(o, y), (uint32_t)pen,
                               width ? width : 1, o->rop2);
        o->cx = x;
        o->cy = y;
    }
    gdi_done(w, o);
    c->r[R_AX].w = o != 0;
    return 6;
}

// MoveTo(hdc, X, Y) -> DWORD
// Windows: Moves the current position; returns the old one.
// w16: The same.
static int api_MoveTo(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    struct w16_gdiobj *o;
    (void)ordinal;
    o = obj(w, w16_arg16(a), GDI_DC);
    int16_t x = (int16_t)w16_arg16(a), y = (int16_t)w16_arg16(a);
    set32(c, o ? (uint32_t)(uint16_t)o->cy << 16 | (uint16_t)o->cx : 0);
    if (o) { o->cx = x; o->cy = y; }
    return 6;
}

// MoveToEx(hdc, X, Y, lpPoint) -> BOOL
// Windows: MoveTo, the old position in a POINT when lpPoint is not NULL.
// w16: The same.
static int api_MoveToEx(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *o = obj(w, w16_arg16(a), GDI_DC);
    int16_t x = (int16_t)w16_arg16(a), y = (int16_t)w16_arg16(a);
    uint32_t far = w16_arg32(a);
    w->cpu.r[R_AX].w = 0;
    if (!o) return 10;
    if (far) {
        uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, 4, 1);
        if (!p) return -1;
        int16_t pt[2] = { o->cx, o->cy };
        memcpy(p, pt, 4);
    }
    o->cx = x;
    o->cy = y;
    w->cpu.r[R_AX].w = 1;
    return 10;
}

// Rectangle(hdc, nLeftRect, nTopRect, nRightRect, nBottomRect) -> BOOL
// Windows: Draws a rectangle: edged in the pen, filled with the brush -- with a NULL pen, filled up
// to its right and bottom edges less one.
// w16: The same.
static int api_Rectangle(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    return rectangle(w, a);
}

// PatBlt(hdc, nXLeft, nYLeft, nWidth, nHeight, dwRop) -> BOOL
// Windows: Fills a rectangle with the brush, combined with what is there by a raster operation
// (PATCOPY, PATINVERT, DSTINVERT, BLACKNESS...).
// w16: The same; any of the 256 raster operations, hatched and pattern brushes included, their
// pattern aligned to the screen as Windows' was.
static int api_PatBlt(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    return pat_blt(w, a);
}

// SetPixel(hdc, X, Y, crColor) -> COLORREF
// GetPixel(hdc, X, Y) -> COLORREF
// Windows: Set or read one pixel; SetPixel returns the colour actually set.
// w16: The same, as the palette colour: a pixel holds the shade 3.11's VGA driver showed (its light
// grey is 0xC0C7C8), and the colour a program asked for is what it reads back -- 0x808080 for dark grey.
static int api_SetPixel(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    struct w16_gdiobj *o;
    uint16_t hdc = w16_arg16(a);
    int16_t x = (int16_t)w16_arg16(a), y = (int16_t)w16_arg16(a);
    uint32_t cr = ordinal == 31 ? w16_arg32(a) : 0;
    struct gdi_target t;
    o = target(w, hdc, &t);
    uint32_t out = 0xFFFFFFFFu;
    int px = (o ? dev_x(o, x) : x) + t.ox, py = (o ? dev_y(o, y) : y) + t.oy;
    if (o && t.px && px >= t.x0 && py >= t.y0 && px < t.x1 && py < t.y1) {
        uint32_t *p = t.px + (size_t)py * t.w + px;
        if (ordinal == 31) *p = t.mono ? (w16_colorref_px(cr) ? 0xFFFFFF : 0) : w16_colorref_px(cr);
        uint32_t v = w16_vga_back(*p);           // the colour a program asked for, not its shade on screen
        out = (v & 0xFF) << 16 | (v & 0xFF00) | (v >> 16 & 0xFF);      // back to a COLORREF
    }
    if (ordinal == 83) gdi_read_done(w, o);
    else gdi_done(w, o);
    set32(c, out);
    return ordinal == 31 ? 10 : 6;
}

// TextOut(hdc, nXStart, nYStart, lpString, cbString) -> BOOL
// Windows: Draws a string in the DC's font and text colour, its background filled when the mode is
// OPAQUE.
// w16: The same, in Windows 3.11's own bitmap fonts from drive C:'s WINDOWS\SYSTEM when they are
// there (and the Fonts setting allows), else in SaunaOS's stand-ins; an OPAQUE background fills the
// whole cell box first, as Windows did.
static int api_TextOut(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    return text_out(w, a);
}

// BitBlt(hdcDest, nXDest, nYDest, nWidth, nHeight, hdcSrc, nXSrc, nYSrc, dwRop) -> BOOL
// Windows: Copies a rectangle of pixels from one DC to another -- a bitmap to the window, the
// window to a bitmap -- combined with what is there and the brush by a raster operation; a
// monochrome source takes the text and background colours.
// w16: The same: any of the 256 raster operations, monochrome to colour and back as Windows
// converted them.
static int api_BitBlt(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    return bit_blt(w, a);
}

// SelectObject(hdc, hgdiobj) -> HGDIOBJ
// Windows: Puts a pen, brush, font, bitmap or region into a DC, returning the one it replaces; a
// bitmap selected into a memory DC is what that DC draws on.
// w16: The same.
static int api_SelectObject(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    (void)ordinal;
    uint16_t hdc = w16_arg16(a);
    c->r[R_AX].w = select_object(w, hdc, w16_arg16(a));
    return 4;
}

// CreateBitmap(nWidth, nHeight, cPlanes, cBitsPerPel, lpvBits) -> HBITMAP
// Windows: Makes a bitmap -- monochrome, or in the display's colours -- optionally from its bits in
// the device's own layout.
// w16: The same; a monochrome bitmap's bits are read, a colour one's are not (it starts black) --
// programs fill those by drawing or with SetDIBits.
static int api_CreateBitmap(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    uint16_t h;
    (void)ordinal;
    int16_t bw = (int16_t)w16_arg16(a), bh = (int16_t)w16_arg16(a);
    uint16_t planes = w16_arg16(a), bpp = w16_arg16(a);
    uint32_t bits = w16_arg32(a);
    int mono = planes * bpp == 1;
    struct w16_gdiobj *bm = new_bitmap(w, bw, bh, mono, &h);
    if (bm && mono && (bits >> 16)) {        // device-dependent 1-bit rows: 2-byte aligned, top-down
        unsigned stride = ((unsigned)bw + 15) / 16 * 2;
        const uint8_t *p = cpu16_ptr(c, (uint16_t)(bits >> 16), (uint16_t)bits, stride * (unsigned)bh, 0);
        if (!p) return -1;
        for (int y = 0; y < bh; y++)
            for (int x = 0; x < bw; x++)
                bm->px[(size_t)y * bw + x] = p[y * stride + x / 8] >> (7 - x % 8) & 1 ? 0xFFFFFF : 0;
    }
    c->r[R_AX].w = h;
    return 12;
}

// CreateCompatibleBitmap(hdc, nWidth, nHeight) -> HBITMAP
// Windows: Makes a bitmap in the colours of a DC's device -- what a program draws off-screen in,
// then copies to its window.
// w16: The same.
static int api_CreateCompatibleBitmap(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    struct w16_gdiobj *o;
    uint16_t h;
    (void)ordinal;
    uint16_t hdc = w16_arg16(a);
    int16_t bw = (int16_t)w16_arg16(a), bh = (int16_t)w16_arg16(a);
    o = obj(w, hdc, GDI_DC);
    struct w16_gdiobj *src = o ? obj(w, o->bitmap, GDI_BITMAP) : 0;
    int mono = o && !o->hwnd && !o->screen && (!src || src->mono);   // a memory DC's own bitmap decides
    new_bitmap(w, bw, bh, mono, &h);
    c->r[R_AX].w = h;
    return 6;
}

// For WinG (wing16.c): a GDI object by handle and type, and a new colour bitmap.
struct w16_gdiobj *w16_gdi_obj(struct w16 *w, uint16_t h, int type) { return obj(w, h, type); }

struct w16_gdiobj *w16_gdi_new_bitmap(struct w16 *w, int bw, int bh, uint16_t *h) {
    return new_bitmap(w, bw, bh, 0, h);
}

uint16_t w16_gdi_new_palette(struct w16 *w, const uint32_t *rgb, int n) {
    struct w16_gdiobj *o;
    uint16_t h = new_obj(w, GDI_PALETTE, &o);
    if (!o) return 0;
    if (!(o->px = malloc((size_t)n * 4))) { memset(o, 0, sizeof *o); return 0; }
    memcpy(o->px, rgb, (size_t)n * 4);
    o->bw = n;
    return h;
}

uint16_t w16_gdi_new_brush(struct w16 *w, uint32_t colorref) {
    struct w16_gdiobj *o;
    uint16_t h = new_obj(w, GDI_BRUSH, &o);
    if (o) o->color = colorref & 0xFFFFFF;
    return h;
}

// A memory DC with no bitmap, made for CreateMetaFile (meta16.c): it draws on Windows' 1x1 default.
uint16_t w16_gdi_new_memory_dc(struct w16 *w) {
    struct w16_gdiobj *o;
    uint16_t h = new_obj(w, GDI_DC, &o);
    if (o) dc_defaults(o);
    return h;
}

// CreateCompatibleDC(hdc) -> HDC
// Windows: A memory DC like a device's: it draws on whatever bitmap is selected into it -- a 1 x 1
// monochrome one at first.
// w16: The same.
static int api_CreateCompatibleDC(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    struct w16_gdiobj *o;
    uint16_t h;
    (void)ordinal;
    w16_arg16(a);
    h = new_obj(w, GDI_DC, &o);
    if (o) dc_defaults(o);
    c->r[R_AX].w = h;
    return 2;
}

// CreatePen(fnPenStyle, nWidth, crColor) -> HPEN
// Windows: A pen: solid, dashed, dotted or none, its width and colour.
// w16: The same, but dashed and dotted pens draw solid; no program run so far draws with one.
static int api_CreatePen(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    struct w16_gdiobj *o;
    uint16_t h;
    (void)ordinal;
    uint16_t style = w16_arg16(a), width = w16_arg16(a);
    uint32_t cr = w16_arg32(a);
    h = new_obj(w, GDI_PEN, &o);
    if (o) { o->style = style; o->width = width; o->color = cr & 0xFFFFFF; }
    c->r[R_AX].w = h;
    return 8;
}

// CreateSolidBrush(crColor) -> HBRUSH
// Windows: A brush of one colour -- dithered on a 16-colour screen when it is no solid colour.
// w16: The same, shown as the 256-colour VGA driver showed it.
static int api_CreateSolidBrush(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    struct w16_gdiobj *o;
    uint16_t h;
    (void)ordinal;
    uint32_t cr = w16_arg32(a);
    h = new_obj(w, GDI_BRUSH, &o);
    if (o) o->color = cr & 0xFFFFFF;
    c->r[R_AX].w = h;
    return 4;
}

// How wide and high `len` bytes at `far` are in the DC's font, in logical units; -1 for a pointer
// outside the program's memory.
static int text_extent(struct w16 *w, struct w16_gdiobj *dc, uint32_t far, unsigned len, int *wx, int *hy) {
    char *text = far_text(w, far, len);
    if (!text) return -1;
    pthread_mutex_lock(&g_w16_text_lock);
    const struct ugfx_font *was = ugfx_set_font(w16_font_of(dc ? dc->font : 0));
    int cx = text_runs(dc, 0, INT_MIN, 0, text, 0, 0), cy = ugfx_char_h();
    if (*text) cx += w16_font_overhang(ugfx_font_current());   // a synthesized bold's, once a string
    ugfx_set_font(was);
    pthread_mutex_unlock(&g_w16_text_lock);
    cx = w16_font_scaled(dc ? dc->font : 0, cx);
    cy = w16_font_scaled(dc ? dc->font : 0, cy);
    if (dc) { cx = scale(cx, dc->wext[0], dc->vext[0]); cy = scale(cy, dc->wext[1], dc->vext[1]); }
    free(text);
    *wx = cx < 0 ? -cx : cx;
    *hy = cy < 0 ? -cy : cy;
    return 0;
}

// GetTextExtent(hdc, lpString, cbString) -> DWORD
// Windows: How wide and high a string is in the DC's font, as TextOut would draw it -- its spaces
// widened by SetTextJustification -- in logical units.
// w16: The same, from the same font TextOut draws with, so text measures as it draws; a synthesized
// bold's overhang (tmOverhang) is counted once, as 3.1 counted it.
static int api_GetTextExtent(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    uint32_t far = w16_arg32(a);
    unsigned len = w16_arg16(a);
    int cx, cy;
    if (text_extent(w, dc, far, len, &cx, &cy) < 0) return -1;
    set32(&w->cpu, (uint32_t)(uint16_t)cy << 16 | (uint16_t)cx);
    return 8;
}

// GetTextExtentPoint(hdc, lpString, cbString, lpSize) -> BOOL
// Windows: GetTextExtent's answer in a SIZE -- Windows 3.1's form of it.
// w16: The same measurement, into the SIZE.
static int api_GetTextExtentPoint(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    uint32_t far = w16_arg32(a);
    unsigned len = w16_arg16(a);
    uint32_t size = w16_arg32(a);
    int cx, cy;
    if (text_extent(w, dc, far, len, &cx, &cy) < 0) return -1;
    uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(size >> 16), (uint16_t)size, 4, 1);
    if (!p) return -1;
    int16_t sz[2] = { (int16_t)cx, (int16_t)cy };
    memcpy(p, sz, 4);
    w->cpu.r[R_AX].w = 1;
    return 12;
}

// A TEXTMETRIC's 31 bytes for a font.
static void text_metric(const struct w16_fontinfo *fi, uint8_t tm[31]) {
    struct w16_fontinfo f = *fi;
    int16_t words[8] = {
        (int16_t)f.height, (int16_t)f.ascent, (int16_t)(f.height - f.ascent),
        (int16_t)f.internal_leading, (int16_t)f.external_leading,
        (int16_t)f.ave, (int16_t)f.maxw, (int16_t)f.weight,
    };
    memset(tm, 0, 31);
    memcpy(tm, words, sizeof words);
    tm[16] = (uint8_t)f.italic;
    tm[19] = (uint8_t)f.first;                   // tmFirstChar
    tm[20] = (uint8_t)f.last;                    // tmLastChar
    tm[21] = (uint8_t)f.def;                     // tmDefaultChar
    tm[22] = 0x20;                               // tmBreakChar
    tm[23] = (uint8_t)f.pitch_family;            // bit 0 set: VARIABLE pitch, as in the FNT
    tm[24] = (uint8_t)f.charset;
    tm[27] = tm[29] = 96;                        // tmDigitizedAspectX, Y
}

// GetTextMetrics(hdc, lptm) -> BOOL
// Windows: The DC's font's measures: height, ascent, descent, leading, average and widest
// character, weight, overhang, pitch and family, character set.
// w16: The same, from the font itself -- Windows 3.11's .FON header when it is that font, a
// TrueType face's own device metrics when it has them -- so a program lays out as it did; an
// underline or strike-out asked for is reported as made.
static int api_GetTextMetrics(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t hfont = dc_font(w, w16_arg16(a));
    uint32_t far = w16_arg32(a);
    uint8_t tm[31];
    pthread_mutex_lock(&g_w16_text_lock);
    text_metric(w16_font_info(hfont), tm);
    tm[25] = (uint8_t)w16_font_overhang(w16_font_of(hfont));   // tmOverhang
    pthread_mutex_unlock(&g_w16_text_lock);
    const struct w16_logfont *lf = w16_gdi_logfont(w, hfont);
    if (lf) {                                    // GDI makes these for any font asked them
        tm[16] |= lf->italic ? 1 : 0;
        tm[17] = lf->underline ? 1 : 0;
        tm[18] = lf->strikeout ? 1 : 0;
    }
    uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, sizeof tm, 1);
    if (!p) return -1;
    memcpy(p, tm, sizeof tm);
    if (g_w16_trace) {
        fprintf(g_w16_trace, "  metrics of %04x: height %d ascent %d leading %d+%d average %d\n", hfont,
                tm[0] | tm[1] << 8, tm[2] | tm[3] << 8, tm[6] | tm[7] << 8, tm[8] | tm[9] << 8, tm[10] | tm[11] << 8);
        fflush(g_w16_trace);
    }
    w->cpu.r[R_AX].w = 1;
    return 6;
}

const struct w16_logfont *w16_gdi_logfont(struct w16 *w, uint16_t hfont) {
    struct w16_gdiobj *o = obj(w, hfont, GDI_FONT);
    return o ? o->lf : 0;
}

static uint16_t new_font(struct w16 *w, const struct w16_logfont *lf) {
    struct w16_gdiobj *o;
    struct w16_logfont *copy = malloc(sizeof *copy);
    if (!copy) return 0;
    *copy = *lf;
    copy->face[sizeof copy->face - 1] = 0;
    uint16_t h = new_obj(w, GDI_FONT, &o);
    if (!o) { free(copy); return 0; }
    o->lf = copy;
    if (g_w16_trace) {
        fprintf(g_w16_trace, "  font %04x: \"%s\" height %d width %d weight %d%s%s pitch&family %02x\n", h, copy->face,
                copy->height, copy->width, copy->weight, copy->italic ? " italic" : "", copy->underline ? " underline" : "",
                copy->pitch_family);
        fflush(g_w16_trace);
    }
    return h;
}

uint16_t w16_gdi_font_new(struct w16 *w, const struct w16_logfont *lf) { return new_font(w, lf); }

// CreateFont(nHeight, nWidth, nEscapement, nOrientation, fnWeight, fdwItalic, fdwUnderline, fdwStrikeOut, fdwCharSet, fdwOutputPrecision, fdwClipPrecision, fdwQuality, fdwPitchAndFamily, lpszFace) -> HFONT
// Windows: A font as near as Windows can find to what is asked: a face, a height, a weight, italic,
// underline...; Windows picks among the fonts installed.
// w16: The same choice among Windows 3.11's bitmap fonts on drive C: (MS Sans Serif, Courier, MS
// Serif, Small Fonts...) by face and the nearest size; without them, SaunaOS's stand-ins. Bold is
// synthesized as Windows did, with its overhang. Escapement (rotated text) is not drawn.
static int api_CreateFont(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_logfont lf = { 0 };
    lf.height = (int16_t)w16_arg16(a);
    lf.width = (int16_t)w16_arg16(a);
    w16_arg16(a); w16_arg16(a);                  // escapement, orientation: raster fonts do not turn
    lf.weight = (int16_t)w16_arg16(a);
    lf.italic = (uint8_t)w16_arg16(a);
    lf.underline = (uint8_t)w16_arg16(a);
    lf.strikeout = (uint8_t)w16_arg16(a);
    lf.charset = (uint8_t)w16_arg16(a);
    w16_arg16(a); w16_arg16(a); w16_arg16(a);    // precisions and quality
    lf.pitch_family = (uint8_t)w16_arg16(a);
    uint32_t face = w16_arg32(a);
    if ((face >> 16) && cpu16_str(&w->cpu, (uint16_t)(face >> 16), (uint16_t)face, lf.face, sizeof lf.face) < 0)
        lf.face[0] = 0;
    w->cpu.r[R_AX].w = new_font(w, &lf);
    return 30;
}

// CreateFontIndirect(lplf) -> HFONT
// Windows: CreateFont from a LOGFONT structure.
// w16: The same.
static int api_CreateFontIndirect(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint32_t far = w16_arg32(a);
    const uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, 18, 0);
    if (!p) return -1;
    struct w16_logfont lf = { 0 };
    lf.height = (int16_t)(p[0] | p[1] << 8);
    lf.width = (int16_t)(p[2] | p[3] << 8);
    lf.weight = (int16_t)(p[8] | p[9] << 8);
    lf.italic = p[10];
    lf.underline = p[11];
    lf.strikeout = p[12];
    lf.charset = p[13];
    lf.pitch_family = p[17];
    if (cpu16_str(&w->cpu, (uint16_t)(far >> 16), (uint16_t)(far + 18), lf.face, sizeof lf.face) < 0) lf.face[0] = 0;
    w->cpu.r[R_AX].w = new_font(w, &lf);
    return 4;
}

// A LOGFONT's 50 bytes.
static void log_font_bytes(const struct w16_logfont *lf, uint8_t out[50]) {
    memset(out, 0, 50);
    memcpy(out, &lf->height, 2);
    memcpy(out + 2, &lf->width, 2);
    memcpy(out + 8, &lf->weight, 2);
    out[10] = lf->italic;
    out[11] = lf->underline;
    out[12] = lf->strikeout;
    out[13] = lf->charset;
    out[17] = lf->pitch_family;
    for (int i = 0; i < 31 && lf->face[i]; i++) out[18 + i] = (uint8_t)lf->face[i];
}

struct enum_font { uint8_t lf[50], tm[31]; int type; };
struct enum_fonts { struct enum_font *v; int n, cap; };

static int collect_font(const struct w16_logfont *lf, const struct w16_fontinfo *fi, int type, void *ctx) {
    struct enum_fonts *e = ctx;
    if (e->n == e->cap) {
        int cap = e->cap ? 2 * e->cap : 16;
        struct enum_font *g = realloc(e->v, (size_t)cap * sizeof *g);
        if (!g) return 0;
        e->v = g;
        e->cap = cap;
    }
    log_font_bytes(lf, e->v[e->n].lf);
    text_metric(fi, e->v[e->n].tm);
    e->v[e->n++].type = type;
    return 1;
}

// One LOGFONT and TEXTMETRIC per font, or for EnumFontFamilies an ENUMLOGFONT (the LOGFONT, the full
// name, the style) and a NEWTEXTMETRIC (the TEXTMETRIC, then the TrueType flags and sizes).
static int enum_fonts(struct w16 *w, struct w16_args *a, int families) {
    w16_arg16(a);                                // the DC: every one is the display's
    uint32_t face = w16_arg32(a), fn = w16_arg32(a), data = w16_arg32(a);
    char name[32] = "";
    if ((face >> 16) && cpu16_str(&w->cpu, (uint16_t)(face >> 16), (uint16_t)face, name, sizeof name) < 0)
        return -1;
    struct enum_fonts e = { 0 };
    // Collected first: the program's function draws and measures, which takes the text lock.
    pthread_mutex_lock(&g_w16_text_lock);
    w16_font_enum(face >> 16 ? name : 0, collect_font, &e);
    pthread_mutex_unlock(&g_w16_text_lock);
    unsigned lf_n = families ? 50 + 64 + 32 : 50, tm_n = families ? 31 + 10 : 31;
    uint16_t last = 0;
    for (int i = 0; i < e.n && !w->cpu.fault; i++) {
        const char *f = (const char *)e.v[i].lf + 18;
        int dup = 0;
        for (int k = 0; families && !(face >> 16) && k < i; k++)    // a family once, at its first size
            dup |= !strcmp((const char *)e.v[k].lf + 18, f);
        if (dup) continue;
        uint16_t at = w16_sys_push(w, lf_n + tm_n);
        if (!at) break;
        uint8_t *p = w->sysmem + at;
        memset(p, 0, lf_n + tm_n);
        memcpy(p, e.v[i].lf, 50);
        memcpy(p + lf_n, e.v[i].tm, 31);
        if (families) {
            int16_t weight;
            memcpy(&weight, e.v[i].lf + 8, 2);
            int bold = weight >= 700, italic = e.v[i].lf[10] != 0;
            const char *style = bold && italic ? "Bold Italic" : bold ? "Bold" : italic ? "Italic" : "Regular";
            int tt = e.v[i].type == W16_TRUETYPE_FONTTYPE;
            if (tt && (bold || italic)) snprintf((char *)p + 50, 64, "%s %s", f, style);
            else snprintf((char *)p + 50, 64, "%s", f);
            if (tt) snprintf((char *)p + 114, 32, "%s", style);
            uint8_t *n = p + lf_n + 31;
            uint32_t flags = (italic ? 0x01 : 0) | (bold ? 0x20 : 0) | (!bold && !italic ? 0x40 : 0);
            memcpy(n, &flags, 4);
            uint16_t em = tt ? 2048 : 0;
            memcpy(n + 4, &em, 2);
            memcpy(n + 6, e.v[i].tm, 2);         // the cell's height: tmHeight
            memcpy(n + 8, e.v[i].tm + 10, 2);    // tmAveCharWidth
        }
        const uint16_t words[] = { w->sysdata, at, w->sysdata, (uint16_t)(at + lf_n), (uint16_t)e.v[i].type,
                                   (uint16_t)(data >> 16), (uint16_t)data };
        last = (uint16_t)w16_call_far(w, (uint16_t)(fn >> 16), (uint16_t)fn, words, 7);
        w16_sys_pop(w, at);
        if (!last) break;
    }
    free(e.v);
    w->cpu.r[R_AX].w = last;
    return w->cpu.fault ? -1 : 14;
}

// EnumFonts(hdc, lpFaceName, lpFontFunc, lpData) -> int
// Windows: Calls a function of the program's for each font the device has -- one per face when no
// face is named, else each size of that face -- with its LOGFONT, its TEXTMETRIC and whether it is a
// raster, device or TrueType font; stops when the function returns 0, and returns what it last did.
// w16: The same, for the fonts w16 draws in: Windows 3.11's bitmap fonts from drive C:'s
// WINDOWS\SYSTEM, each face at the sizes its .FON files hold; without them, SaunaOS's stand-ins
// under 3.11's names (MS Sans Serif, MS Serif, Courier) at 3.11's sizes.
static int api_EnumFonts(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    return enum_fonts(w, a, 0);
}

// EnumFontFamilies(hdc, lpszFamily, lpEnumFontFamProc, lParam) -> int
// Windows: EnumFonts for 3.1's TrueType: one call per family when none is named, else each of the
// family's fonts, with an ENUMLOGFONT (adding the full name and the style, "Bold Italic") and a
// NEWTEXTMETRIC (adding whether it is bold or italic, its em square and its cell); stops at a 0.
// w16: The same over the fonts EnumFonts reports; a TrueType family is reported in its regular
// style only.
static int api_EnumFontFamilies(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    return enum_fonts(w, a, 1);
}

// The host path of a font file the program names, looked for as OpenFile looked for a bare name:
// the current folder, C:\WINDOWS, then SYSTEM. 0, or -1 when there is no such file.
static int font_file(struct w16 *w, uint32_t far, char *host, size_t cap) {
    char dos[260], path[300];
    if (!(far >> 16) || cpu16_str(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, dos, sizeof dos) < 0) return -1;
    int bare = !strpbrk(dos, "\\/:");
    for (int i = 0; i < (bare ? 3 : 1); i++) {
        snprintf(path, sizeof path, "%s%s", i == 1 ? "C:\\WINDOWS\\" : i == 2 ? "C:\\WINDOWS\\SYSTEM\\" : "", dos);
        if (w16_dos_path(path, host, cap, 0, 0, 0) == 0 && access(host, R_OK) == 0) return 0;
    }
    return -1;
}

// AddFontResource(lpszFilename) -> int
// Windows: Adds the fonts of a file -- a .FON's raster fonts, or the TrueType font a .FOT names --
// to those every program may use; how many it added, 0 for none. A segment of 0 names a loaded
// module's fonts instead. Control Panel's Fonts adds the one it shows a sample of.
// w16: The same for this program -- w16 has read C:\WINDOWS\SYSTEM's fonts already, so a file
// there is counted and nothing changes; a module's fonts are not looked in (0).
static int api_AddFontResource(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    char host[1024];
    int n = 0;
    if (font_file(w, w16_arg32(a), host, sizeof host) == 0) {
        pthread_mutex_lock(&g_w16_text_lock);
        n = w16_font_add(host);
        pthread_mutex_unlock(&g_w16_text_lock);
    }
    w->cpu.r[R_AX].w = (uint16_t)n;
    return 4;
}

// RemoveFontResource(lpszFilename) -> BOOL
// Windows: Takes away one AddFontResource of the file; its fonts go when the last one does.
// w16: Answers TRUE for a file that is there and keeps its fonts -- a font stays known until the
// program ends, and each program is its own w16.
static int api_RemoveFontResource(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    char host[1024];
    w->cpu.r[R_AX].w = font_file(w, w16_arg32(a), host, sizeof host) == 0;
    return 4;
}

// GetRasterizerCaps(lpraststat, cb) -> BOOL
// Windows: Whether TrueType is installed (TT_AVAILABLE) and turned on (TT_ENABLED), into a
// RASTERIZER_STATUS of cb bytes: its size, those flags, and a language id.
// w16: Both: w16 always draws TrueType, C:'s own fonts or their SaunaOS twins.
static int api_GetRasterizerCaps(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint32_t far = w16_arg32(a);
    unsigned cb = w16_arg16(a);
    uint16_t rs[3] = { 6, 0x0003, 0 };
    if (cb > sizeof rs) cb = sizeof rs;
    uint8_t *p = cb ? cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, cb, 1) : 0;
    if (p) memcpy(p, rs, cb);
    w->cpu.r[R_AX].w = p != 0;
    return 6;
}

// GetTextFace(hdc, nCount, lpFaceName) -> int
// Windows: The face name of the font a DC draws in -- the one GDI chose, which may differ from the
// one asked for -- cut to the buffer; the bytes copied.
// w16: The same: the face drawn, 3.11's own or the one a stand-in takes the place of.
static int api_GetTextFace(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t hfont = dc_font(w, w16_arg16(a));
    int16_t cap = (int16_t)w16_arg16(a);
    uint32_t far = w16_arg32(a);
    char face[32];
    pthread_mutex_lock(&g_w16_text_lock);
    const char *f = w16_font_info(hfont)->face;
    snprintf(face, sizeof face, "%s", f ? f : "System");
    pthread_mutex_unlock(&g_w16_text_lock);
    w->cpu.r[R_AX].w = 0;
    if (cap <= 0) return 8;
    size_t n = strlen(face);
    if (n > (size_t)cap - 1) n = (size_t)cap - 1;
    uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, (uint32_t)n + 1, 1);
    if (!p) return -1;
    memcpy(p, face, n);
    p[n] = 0;
    w->cpu.r[R_AX].w = (uint16_t)n;
    return 8;
}

// GetCharWidth(hdc, uFirstChar, uLastChar, lpBuffer) -> BOOL
// Windows: Each character's advance in a range, in the DC's font, into an array of ints.
// w16: The same, from the glyphs TextOut draws, so a program that lays out a line from the widths
// lands where TextOut draws.
static int api_GetCharWidth(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t hfont = dc_font(w, w16_arg16(a));
    uint16_t first = w16_arg16(a), last = w16_arg16(a);
    uint32_t far = w16_arg32(a);
    w->cpu.r[R_AX].w = 0;
    if (last < first || last > 255) return 10;
    unsigned n = last - first + 1u;
    uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, n * 2, 1);
    if (!p) return -1;
    pthread_mutex_lock(&g_w16_text_lock);
    const struct ugfx_font *was = ugfx_set_font(w16_font_of(hfont));
    for (unsigned i = 0; i < n; i++) {
        // text-loop-ok: a Windows code page -- one byte IS one character here
        int adv = w16_font_scaled(hfont, ugfx_char_advance((char)(first + i)));
        p[2 * i] = (uint8_t)adv;
        p[2 * i + 1] = (uint8_t)(adv >> 8);
    }
    ugfx_set_font(was);
    pthread_mutex_unlock(&g_w16_text_lock);
    w->cpu.r[R_AX].w = 1;
    return 10;
}

// MulDiv(nNumber, nNumerator, nDenominator) -> int
// Windows: nNumber * nNumerator / nDenominator with a 32-bit product, rounded to the nearest; -32768
// when the denominator is 0 or the answer does not fit 16 bits.
// w16: The same.
static int api_MulDiv(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    int32_t n = (int16_t)w16_arg16(a), num = (int16_t)w16_arg16(a), den = (int16_t)w16_arg16(a);
    int32_t r = -32768;
    if (den) {
        int64_t p = (int64_t)n * num, ap = p < 0 ? -p : p, ad = den < 0 ? -den : den;
        int64_t q = (ap + ad / 2) / ad;
        q = (p < 0) != (den < 0) ? -q : q;
        r = q < -32768 || q > 32767 ? -32768 : (int32_t)q;
    }
    w->cpu.r[R_AX].w = (uint16_t)r;
    return 6;
}

// CreateDC(lpszDriver, lpszDevice, lpszOutput, lpInitData) -> HDC
// Windows: Makes a device context for a named driver and device: "DISPLAY" the whole screen's,
// anything else a printer's.
// w16: "DISPLAY" gives a DC on the program's screen -- its main window, as GetDC(NULL) does, made
// before that window exists too (the Windows Tutorial's first call) and drawing on it from when it
// does; DeleteDC frees it. A printer's is refused (0).
// Why: There is no printer (PrintDlg says why).
// Notice: Nothing beyond printing not working.
// Whole: Printing. On the roadmap: "w16: printing".
static int api_CreateDC(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint32_t drv = w16_arg32(a);
    w16_arg32(a); w16_arg32(a); w16_arg32(a);
    char name[16] = "";
    if ((drv >> 16) && cpu16_str(&w->cpu, (uint16_t)(drv >> 16), (uint16_t)drv, name, sizeof name) < 0) name[0] = 0;
    for (char *p = name; *p; p++) if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 32);
    struct w16_gdiobj *o = 0;
    uint16_t h = !strcmp(name, "DISPLAY") ? new_obj(w, GDI_DC, &o) : 0;
    if (o) { dc_defaults(o); o->screen = 2; o->owned = 1; }
    w->cpu.r[R_AX].w = h;
    return 16;
}

// Escape(hdc, nEscape, cbInput, lpvInData, lpvOutData) -> int
// Windows: Passes a device-specific request to a device's driver -- in 3.x mostly a printer's:
// start a document, start or end a page, ask the paper size.
// w16: Answers 0: the request is not supported.
// Why: There is no printer (PrintDlg says why), and a screen device context takes none of these
// requests.
// Notice: Nothing beyond printing not working.
// Whole: Printing. On the roadmap: "w16: printing".
static int api_Escape(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    w16_arg16(a); w16_arg16(a); w16_arg16(a); w16_arg32(a); w16_arg32(a);
    w->cpu.r[R_AX].w = 0;
    return 14;
}

// DeleteDC(hdc) -> BOOL
// DeleteObject(hObject) -> BOOL
// Windows: Free a DC, or a pen, brush, font, bitmap or region.
// w16: The same; a stock object is never freed.
static int api_DeleteDC(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    (void)ordinal;
    delete_object(w, w16_arg16(a));
    c->r[R_AX].w = 1;
    return 2;
}

// GetDeviceCaps(hdc, nIndex) -> int
// Windows: What the device can do: its resolution, colours, bits per pixel, raster abilities,
// pixels per inch...
// w16: A 640 x 480 VGA with 256 colours, 20 of them static, at 96 pixels per inch -- what Windows
// 3.11's VGA driver said; 0 for an index it does not know.
static int api_GetDeviceCaps(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    (void)ordinal;
    w16_arg16(a);
    c->r[R_AX].w = device_caps(w16_arg16(a));
    return 4;
}

// GetStockObject(fnObject) -> HGDIOBJ
// Windows: One of Windows' ready-made pens, brushes and fonts: white, grey and black brushes, the
// null pen and brush, the System font, ANSI_FIXED_FONT...
// w16: The same seventeen.
static int api_GetStockObject(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct cpu16 *c = &w->cpu;
    (void)ordinal;
    c->r[R_AX].w = (uint16_t)(STOCK_BASE + w16_arg16(a));
    return 2;
}

// StretchBlt(hdcDest, nXOriginDest, nYOriginDest, nWidthDest, nHeightDest, hdcSrc, nXOriginSrc, nYOriginSrc, nWidthSrc, nHeightSrc, dwRop) -> BOOL
// Windows: BitBlt to a rectangle of another size, stretching or shrinking the pixels -- a mirror
// image when a width or height is negative.
// w16: The same, mirrors included, the nearest pixel taken as 3.1's COLORONCOLOR mode did for
// colour.
static int api_StretchBlt(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    return stretch_blt(w, a);
}

// GetDCOrg(hdc) -> DWORD
// Windows: Where a DC's origin is on the screen.
// w16: Where it is in the program's screen, whose 0,0 is its main window's corner.
static int api_GetDCOrg(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    int dx = 0, dy = 0;
    if (dc && dc->hwnd) w16_screen_offset(w, w16_wnd_get(w, dc->hwnd), &dx, &dy);
    set32(&w->cpu, (uint32_t)(uint16_t)dy << 16 | (uint16_t)dx);
    return 2;
}

uint32_t *w16_gdi_bitmap_copy(struct w16 *w, uint16_t h, int *bw, int *bh) {
    struct w16_gdiobj *bm = obj(w, h, GDI_BITMAP);
    uint32_t *px = bm && bm->px && bm->bw > 0 && bm->bh > 0 ? malloc((size_t)bm->bw * bm->bh * 4) : 0;
    if (!px) return 0;
    for (int i = 0; i < bm->bw * bm->bh; i++)
        px[i] = bm->mono ? (bm->px[i] ? 0xFFFFFFu : 0) : bm->px[i] & 0xFFFFFFu;
    *bw = bm->bw;
    *bh = bm->bh;
    return px;
}

// What GetObject describes: a BITMAP, LOGPEN, LOGBRUSH or LOGFONT into `buf` (50 bytes); its bytes, 0 for
// another kind. A metafile records its objects from the same description (meta16.c).
unsigned w16_gdi_describe(struct w16 *w, uint16_t h, uint8_t buf[50]) {
    unsigned n = 0;
    int width;
    memset(buf, 0, 50);
    switch (type_of(w, h)) {
    case GDI_BITMAP: {
        struct w16_gdiobj *bm = obj(w, h, GDI_BITMAP);
        if (!bm) break;
        int bpp = bm->mono ? 1 : 8;              // GetDeviceCaps' BITSPIXEL
        int16_t v[4] = { 0, (int16_t)bm->bw, (int16_t)bm->bh, (int16_t)((bm->bw * bpp + 15) / 16 * 2) };
        memcpy(buf, v, 8);
        buf[8] = 1;                              // bmPlanes
        buf[9] = (uint8_t)bpp;
        n = 14;                                  // bmBits: NULL, a DDB's bits are GDI's
        break;
    }
    case GDI_PEN: {
        int64_t px = pen_of(w, h, &width);
        struct w16_gdiobj *p = obj(w, h, GDI_PEN);
        uint16_t style = p ? p->style : px < 0 ? PS_NULL : 0;
        uint32_t cr = p ? p->color : h == STOCK_BASE + WHITE_PEN ? 0xFFFFFF : 0;
        memcpy(buf, &style, 2);
        buf[2] = (uint8_t)width;
        memcpy(buf + 6, &cr, 4);
        n = 10;
        break;
    }
    case GDI_BRUSH: {
        struct w16_gdiobj *b = obj(w, h, GDI_BRUSH);
        uint16_t style = b ? b->style : h == STOCK_BASE + NULL_BRUSH ? BS_NULL : 0;
        uint32_t px = w16_brush_px(w, h), cr = (px & 0xFF) << 16 | (px & 0xFF00) | (px >> 16 & 0xFF);
        memcpy(buf, &style, 2);
        memcpy(buf + 2, &cr, 4);
        n = 8;
        break;
    }
    case GDI_FONT: {
        const struct w16_logfont *lf = w16_gdi_logfont(w, h);
        if (lf) {
            memcpy(buf, &lf->height, 2);
            memcpy(buf + 2, &lf->width, 2);
            memcpy(buf + 8, &lf->weight, 2);
            buf[10] = lf->italic;
            buf[11] = lf->underline;
            buf[12] = lf->strikeout;
            buf[13] = lf->charset;
            buf[17] = lf->pitch_family;
            memcpy(buf + 18, lf->face, sizeof lf->face - 1);   // NUL-padded by new_font
        } else {
            pthread_mutex_lock(&g_w16_text_lock);
            const struct w16_fontinfo *f = w16_font_info(h);
            int16_t ht = (int16_t)f->height, wd = (int16_t)f->ave, wt = (int16_t)f->weight;
            buf[17] = (uint8_t)f->pitch_family;
            buf[13] = (uint8_t)f->charset;
            pthread_mutex_unlock(&g_w16_text_lock);
            memcpy(buf, &ht, 2);
            memcpy(buf + 2, &wd, 2);
            memcpy(buf + 8, &wt, 2);
            memcpy(buf + 18, "System", 6);
        }
        n = 50;
        break;
    }
    default:
        break;
    }
    return n;
}

int w16_gdi_kind(struct w16 *w, uint16_t h) { return type_of(w, h); }

// A packed 24-bit DIB (a BITMAPINFOHEADER, then the rows bottom-up), cw by ch, filled by px(x, y) in the
// colours a program asked for.
static uint8_t *dib24(int cw, int ch, uint32_t *len, uint32_t (*px)(void *, int, int), void *ctx) {
    if (cw <= 0 || ch <= 0 || cw > 32767 || ch > 32767) return 0;
    unsigned stride = ((unsigned)cw * 24 + 31) / 32 * 4;
    uint32_t n = 40 + stride * (unsigned)ch;
    uint8_t *p = calloc(1, n);
    if (!p) return 0;
    int32_t hd[3] = { 40, cw, ch };
    memcpy(p, hd, 12);
    p[12] = 1;
    p[14] = 24;
    uint32_t image = stride * (unsigned)ch;
    memcpy(p + 20, &image, 4);
    for (int y = 0; y < ch; y++) {
        uint8_t *row = p + 40 + (size_t)(ch - 1 - y) * stride;
        for (int x = 0; x < cw; x++) {
            uint32_t v = px(ctx, x, y);
            row[3 * x] = (uint8_t)v;
            row[3 * x + 1] = (uint8_t)(v >> 8);
            row[3 * x + 2] = (uint8_t)(v >> 16);
        }
    }
    *len = n;
    return p;
}

struct dc_read { const struct gdi_target *t; int x, y; };

static uint32_t dc_px(void *ctx, int x, int y) {
    const struct dc_read *r = ctx;
    const struct gdi_target *t = r->t;
    int px = r->x + x + t->ox, py = r->y + y + t->oy;
    if (px < t->x0 || py < t->y0 || px >= t->x1 || py >= t->y1) return 0xFFFFFF;
    uint32_t v = t->px[(size_t)py * t->w + px];
    return t->mono ? (v & 0xFFFFFF ? 0xFFFFFF : 0) : w16_vga_back(v & 0xFFFFFF);
}

uint8_t *w16_gdi_dc_dib(struct w16 *w, uint16_t hdc, int x, int y, int cw, int ch, uint32_t *len) {
    struct gdi_target t;
    struct w16_gdiobj *dc = target(w, hdc, &t);
    if (!dc) return 0;
    struct dc_read r = { &t, dev_x(dc, x), dev_y(dc, y) };
    uint8_t *p = t.px ? dib24(cw, ch, len, dc_px, &r) : 0;
    if (dc->hwnd) {                              // target() held the lock for a window DC: read, not drawn
        restore_children();
        pthread_mutex_unlock(&w->lock);
    }
    return p;
}

static uint32_t brush_px(void *ctx, int x, int y) {
    const struct w16_gdiobj *b = ctx;
    uint32_t v = b->px[y * 8 + x];
    return b->mono ? (v ? 0xFFFFFF : 0) : w16_vga_back(v & 0xFFFFFF);
}

uint8_t *w16_gdi_brush_dib(struct w16 *w, uint16_t h, uint32_t *len) {
    struct w16_gdiobj *b = obj(w, h, GDI_BRUSH);
    return b && b->style == BS_PATTERN && b->px ? dib24(8, 8, len, brush_px, b) : 0;
}

const uint32_t *w16_gdi_palette_entries(struct w16 *w, uint16_t h, int *n) {
    struct w16_gdiobj *p = obj(w, h, GDI_PALETTE);
    if (p) { *n = p->bw; return p->px; }
    *n = 20;                                     // DEFAULT_PALETTE: the static colours
    return SYS20;
}

// GetObject(hgdiobj, cbBuffer, lpvObject) -> int
// Windows: The description of a GDI object: a bitmap's size and colours (BITMAP), a pen's (LOGPEN),
// a brush's (LOGBRUSH), a font's (LOGFONT); the bytes copied.
// w16: The same four, cut to the buffer's size.
static int api_GetObject(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t h = w16_arg16(a);
    int16_t cb = (int16_t)w16_arg16(a);
    uint32_t far = w16_arg32(a);
    uint8_t buf[50];
    unsigned n = w16_gdi_describe(w, h, buf);
    if (cb >= 0 && (unsigned)cb < n) n = (unsigned)cb;
    if (n) {
        uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, n, 1);
        if (!p) return -1;
        memcpy(p, buf, n);
    }
    w->cpu.r[R_AX].w = (uint16_t)n;
    return 8;
}

// LineDDA(nXStart, nYStart, nXEnd, nYEnd, lpLineFunc, lpData) -> void
// Windows: Calls a function of the program's for each point of a line, as LineTo would draw it --
// for drawing a line in some way of its own.
// w16: The same points LineTo draws, the last left out as LineTo leaves it.
static int api_LineDDA(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    int x0 = (int16_t)w16_arg16(a), y0 = (int16_t)w16_arg16(a);
    int x1 = (int16_t)w16_arg16(a), y1 = (int16_t)w16_arg16(a);
    uint32_t fn = w16_arg32(a), data = w16_arg32(a);
    int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    while ((x0 != x1 || y0 != y1) && !w->cpu.fault) {
        const uint16_t words[] = { (uint16_t)x0, (uint16_t)y0, (uint16_t)(data >> 16), (uint16_t)data };
        w16_call_far(w, (uint16_t)(fn >> 16), (uint16_t)fn, words, 4);
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
    return w->cpu.fault ? -1 : 16;
}

// PtVisible(hdc, X, Y) -> BOOL
// Windows: Whether a point is inside what the DC may draw on -- its clipping region.
// w16: The same: inside what the DC draws on and its clip rectangle.
static int api_PtVisible(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t hdc = w16_arg16(a);
    int16_t x = (int16_t)w16_arg16(a), y = (int16_t)w16_arg16(a);
    struct gdi_target t;
    struct w16_gdiobj *dc = target(w, hdc, &t);
    int px = (dc ? dev_x(dc, x) : x) + t.ox, py = (dc ? dev_y(dc, y) : y) + t.oy;
    w->cpu.r[R_AX].w = dc && t.px && px >= t.x0 && py >= t.y0 && px < t.x1 && py < t.y1 &&
                     (!dc->cliprgn || urgn_contains(dc->cliprgn, px - t.ox, py - t.oy));
    gdi_read_done(w, dc);                        // drew nothing: no repaint
    return 6;
}

// RectVisible(hdc, lprc) -> BOOL
// RectVisibleOld(hdc, lprc) -> BOOL
// Windows: Whether any of a rectangle, in logical units, lies inside what the DC may draw on --
// its clipping region; RectVisibleOld is the same call's entry for programs built for Windows 3.0.
// w16: The same, as PtVisible: against what the DC draws on and its clip rectangle.
static int api_RectVisible(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t hdc = w16_arg16(a);
    uint32_t far = w16_arg32(a);
    const uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, 8, 0);
    if (!p) return -1;
    int16_t r[4];
    for (int i = 0; i < 4; i++) r[i] = (int16_t)(p[2 * i] | p[2 * i + 1] << 8);
    struct gdi_target t;
    struct w16_gdiobj *dc = target(w, hdc, &t);
    int x0 = (dc ? dev_x(dc, r[0]) : r[0]) + t.ox, y0 = (dc ? dev_y(dc, r[1]) : r[1]) + t.oy;
    int x1 = (dc ? dev_x(dc, r[2]) : r[2]) + t.ox, y1 = (dc ? dev_y(dc, r[3]) : r[3]) + t.oy;
    if (x1 < x0) { int k = x0; x0 = x1; x1 = k; }      // a mapping mode can flip an axis
    if (y1 < y0) { int k = y0; y0 = y1; y1 = k; }
    w->cpu.r[R_AX].w = dc && t.px && x0 < t.x1 && y0 < t.y1 && x1 > t.x0 && y1 > t.y0 &&
                     (!dc->cliprgn || urgn_overlaps(dc->cliprgn, (x0 < x1 ? x0 : x1) - t.ox, (y0 < y1 ? y0 : y1) - t.oy,
                                                    x1 > x0 ? x1 - x0 : x0 - x1, y1 > y0 ? y1 - y0 : y0 - y1));
    gdi_read_done(w, dc);                        // drew nothing: no repaint
    return 6;
}

// SetBrushOrg(hdc, X, Y) -> DWORD
// Windows: Where a hatch or pattern brush's 8 x 8 pattern starts; the old origin.
// w16: The same.
static int api_SetBrushOrg(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    int16_t x = (int16_t)w16_arg16(a), y = (int16_t)w16_arg16(a);
    set32(&w->cpu, dc ? (uint32_t)(uint16_t)dc->brush_oy << 16 | (uint16_t)dc->brush_ox : 0);
    if (dc) { dc->brush_ox = x; dc->brush_oy = y; }
    return 6;
}

// UnrealizeObject(hgdiobj) -> BOOL
// Windows: Makes a brush take its origin afresh the next time it is selected.
// w16: Answers TRUE: w16 takes a brush's origin afresh at every select anyway.
static int api_UnrealizeObject(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    w->cpu.r[R_AX].w = type_of(w, w16_arg16(a)) != GDI_FREE;
    return 2;
}

// CreateHatchBrush(fnStyle, clrref) -> HBRUSH
// Windows: A brush of lines -- horizontal, vertical, diagonal, crossed -- in a colour over the
// background.
// w16: The same six hatches.
static int api_CreateHatchBrush(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t hs = w16_arg16(a);
    uint32_t cr = w16_arg32(a);
    struct w16_gdiobj *o;
    uint16_t h = new_obj(w, GDI_BRUSH, &o);
    if (o) { o->style = BS_HATCHED; o->width = hs < 6 ? hs : 0; o->color = cr & 0xFFFFFF; }
    w->cpu.r[R_AX].w = h;
    return 6;
}

// A pattern brush from a bitmap's 8 x 8 top-left corner, copied now; 0 for no bitmap.
static uint16_t pattern_brush(struct w16 *w, uint16_t hbm) {
    struct w16_gdiobj *bm = obj(w, hbm, GDI_BITMAP), *o;
    if (!bm) return 0;
    uint32_t *px = calloc(64, 4);
    if (!px) return 0;
    for (int i = 0; i < 64; i++)
        px[i] = bm->px[(size_t)(i / 8 % bm->bh) * bm->bw + (size_t)(i % 8 % bm->bw)];
    uint16_t h = new_obj(w, GDI_BRUSH, &o);
    if (!o) { free(px); return 0; }
    o->style = BS_PATTERN;
    o->px = px;
    o->mono = bm->mono;
    return h;
}

// CreatePatternBrush(hbmp) -> HBRUSH
// Windows: A brush whose 8 x 8 pattern is a bitmap's top-left corner.
// w16: The same, the 8 x 8 corner copied when the brush is made.
static int api_CreatePatternBrush(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    w->cpu.r[R_AX].w = pattern_brush(w, w16_arg16(a));
    return 2;
}

// CreateBrushIndirect(lpLogBrush) -> HBRUSH
// Windows: A brush from a LOGBRUSH (style, colour, hatch): solid, hollow, hatched, or a bitmap's
// pattern.
// w16: The same brushes CreateSolidBrush, CreateHatchBrush and CreatePatternBrush make, and the
// hollow stock brush; a DIB pattern (BS_DIBPATTERN) is refused (0), as w16 has no
// CreateDIBPatternBrush.
static int api_CreateBrushIndirect(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint32_t far = w16_arg32(a);
    const uint8_t *lb = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, 8, 0);
    w->cpu.r[R_AX].w = 0;
    if (!lb) return 4;
    uint16_t style = (uint16_t)(lb[0] | lb[1] << 8), hatch = (uint16_t)(lb[6] | lb[7] << 8);
    uint32_t cr = (uint32_t)(lb[2] | lb[3] << 8 | lb[4] << 16);
    struct w16_gdiobj *o;
    uint16_t h;
    switch (style) {
    case 0:                                      // BS_SOLID
    case BS_HATCHED:
        h = new_obj(w, GDI_BRUSH, &o);
        if (o) { o->style = style; o->width = style == BS_HATCHED && hatch < 6 ? hatch : 0; o->color = cr; }
        w->cpu.r[R_AX].w = h;
        break;
    case BS_NULL:
        w->cpu.r[R_AX].w = STOCK_BASE + NULL_BRUSH;
        break;
    case BS_PATTERN:
        w->cpu.r[R_AX].w = pattern_brush(w, hatch);
        break;
    default:
        break;
    }
    return 4;
}

// CreateIC(lpszDriver, lpszDevice, lpszOutput, lpdvmInit) -> HDC
// Windows: An information context: asks a device about itself -- GetDeviceCaps, text metrics --
// without drawing on it.
// w16: The display's: a DC that answers as the screen's does and draws nothing. A printer's is
// refused (0).
static int api_CreateIC(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint32_t drv = w16_arg32(a);
    w16_arg32(a); w16_arg32(a); w16_arg32(a);
    char name[16] = "";
    if ((drv >> 16) && cpu16_str(&w->cpu, (uint16_t)(drv >> 16), (uint16_t)drv, name, sizeof name) < 0) name[0] = 0;
    for (char *p = name; *p; p++) if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 32);
    struct w16_gdiobj *o = 0;
    uint16_t h = !strcmp(name, "DISPLAY") ? new_obj(w, GDI_DC, &o) : 0;
    if (o) { dc_defaults(o); o->screen = 1; o->owned = 1; }
    w->cpu.r[R_AX].w = h;
    return 16;
}

// --- regions: lists of rectangles (lib/urgn), as GDI kept them ---------------------

#define NULLREGION    1
#define SIMPLEREGION  2
#define COMPLEXREGION 3

static int kind_of(const struct urgn *g) {
    return g->n == 0 ? NULLREGION : g->n == 1 ? SIMPLEREGION : COMPLEXREGION;
}

static int rgn_kind(const struct w16_gdiobj *r) { return kind_of(&r->rg); }

static void rgn_set(struct w16_gdiobj *r, int l, int t, int rr, int b) {
    urgn_set_rect(&r->rg, l, t, rr - l, b - t);
}

// A region's bounding box as Windows' RECT: left, top, right, bottom.
static void rgn_box(const struct urgn *g, int16_t out[4]) {
    struct urect b;
    urgn_bbox(g, &b);
    out[0] = (int16_t)b.x; out[1] = (int16_t)b.y;
    out[2] = (int16_t)(b.x + b.w); out[3] = (int16_t)(b.y + b.h);
}

// CreateRectRgn(nLeftRect, nTopRect, nRightRect, nBottomRect) -> HRGN
// Windows: A rectangular region.
// w16: The same.
static int api_CreateRectRgn(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    int16_t l = (int16_t)w16_arg16(a), t = (int16_t)w16_arg16(a), r = (int16_t)w16_arg16(a), b = (int16_t)w16_arg16(a);
    struct w16_gdiobj *o;
    uint16_t h = new_obj(w, GDI_REGION, &o);
    if (o) rgn_set(o, l, t, r, b);
    w->cpu.r[R_AX].w = h;
    return 8;
}

// SetRectRgn(hrgn, nLeftRect, nTopRect, nRightRect, nBottomRect) -> void
// Windows: Makes a region the rectangle given.
// w16: The same.
static int api_SetRectRgn(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *o = obj(w, w16_arg16(a), GDI_REGION);
    int16_t l = (int16_t)w16_arg16(a), t = (int16_t)w16_arg16(a), r = (int16_t)w16_arg16(a), b = (int16_t)w16_arg16(a);
    if (o) rgn_set(o, l, t, r, b);
    return 10;
}

// A RECT the program passes, or writes back: -1 when it is outside its memory.
static int rgn_rect_in(struct w16 *w, uint32_t far, int16_t r[4]) {
    const uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, 8, 0);
    if (!p) return -1;
    memcpy(r, p, 8);
    return 0;
}

// CreateRectRgnIndirect(lpRect) -> HRGN
// Windows: CreateRectRgn, from a RECT.
// w16: The same.
static int api_CreateRectRgnIndirect(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    int16_t r[4];
    if (rgn_rect_in(w, w16_arg32(a), r) < 0) return -1;
    struct w16_gdiobj *o;
    uint16_t h = new_obj(w, GDI_REGION, &o);
    if (o) rgn_set(o, r[0], r[1], r[2], r[3]);
    w->cpu.r[R_AX].w = h;
    return 4;
}

// FillRgn(hDC, hRgn, hBrush) -> BOOL
// PaintRgn(hDC, hRgn) -> BOOL
// FrameRgn(hDC, hRgn, hBrush, nWidth, nHeight) -> BOOL
// InvertRgn(hDC, hRgn) -> BOOL
// Windows: Fill a region with a brush (PaintRgn: the DC's own), draw a border round it nWidth wide
// and nHeight tall, or invert its colours -- in logical units.
// w16: The same, rectangle by rectangle of the region; FrameRgn's border runs round each rectangle's
// edges that face outside the region.
static int api_FillRgn(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    uint16_t hdc = w16_arg16(a);
    struct w16_gdiobj *r = obj(w, w16_arg16(a), GDI_REGION), *dc = obj(w, hdc, GDI_DC);
    uint16_t brush = ordinal == 40 || ordinal == 41 ? w16_arg16(a) : dc ? dc->brush : 0;
    int fw = ordinal == 41 ? (int16_t)w16_arg16(a) : 0, fh = ordinal == 41 ? (int16_t)w16_arg16(a) : 0;
    int ok = r && dc;
    if (ok && ordinal == 41) {                   // the region less itself moved in by the border
        struct urgn in, edge;
        urgn_init(&in);
        urgn_init(&edge);
        if (urgn_copy(&in, &r->rg) == 0) {
            struct urgn m;
            urgn_init(&m);
            // A pixel stays inside when the region holds it moved by EVERY offset up to nWidth across
            // and nHeight down, diagonals too: measured on 3.11, a 1x1 frame round the Windows
            // Tutorial's arrows is 3 pixels wide on an edge running 2 across a row (Wine's four
            // shifts give 2); up to nWidth - 1 drew no 1x1 frame at all.
            for (int dx = -fw; dx <= fw && in.n; dx++)
                for (int dy = -fh; dy <= fh && in.n; dy++) {
                    if (urgn_copy(&m, &r->rg) < 0) break;
                    urgn_offset(&m, dx, dy);
                    urgn_intersect(&in, &in, &m);
                }
            urgn_free(&m);
            if (urgn_subtract(&edge, &r->rg, &in) == 0)
                for (int i = 0; i < edge.n; i++)
                    w16_gdi_fill(w, hdc, edge.r[i].x, edge.r[i].y, edge.r[i].x + edge.r[i].w,
                                 edge.r[i].y + edge.r[i].h, brush);
        }
        urgn_free(&in);
        urgn_free(&edge);
    } else if (ok) {
        for (int i = 0; i < r->rg.n; i++) {
            const struct urect *q = &r->rg.r[i];
            if (ordinal == 42) w16_gdi_invert(w, hdc, q->x, q->y, q->x + q->w, q->y + q->h);
            else w16_gdi_fill(w, hdc, q->x, q->y, q->x + q->w, q->y + q->h, brush);
        }
    }
    w->cpu.r[R_AX].w = (uint16_t)ok;
    return ordinal == 40 ? 6 : ordinal == 41 ? 10 : 4;
}

// OffsetRgn(hRgn, nXOffset, nYOffset) -> int
// Windows: Moves a region; its kind, or ERROR.
// w16: The same.
static int api_OffsetRgn(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *r = obj(w, w16_arg16(a), GDI_REGION);
    int dx = (int16_t)w16_arg16(a), dy = (int16_t)w16_arg16(a);
    w->cpu.r[R_AX].w = 0;
    if (!r) return 6;
    urgn_offset(&r->rg, dx, dy);
    w->cpu.r[R_AX].w = (uint16_t)rgn_kind(r);
    return 6;
}

// GetRgnBox(hRgn, lpRect) -> int
// Windows: The rectangle round a region; its kind, or ERROR.
// w16: The same.
static int api_GetRgnBox(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *r = obj(w, w16_arg16(a), GDI_REGION);
    uint32_t far = w16_arg32(a);
    w->cpu.r[R_AX].w = 0;
    if (!r) return 6;
    uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, 8, 1);
    if (!p) return -1;
    int16_t box[4];
    rgn_box(&r->rg, box);
    memcpy(p, box, 8);
    w->cpu.r[R_AX].w = (uint16_t)rgn_kind(r);
    return 6;
}

// PtInRegion(hRgn, X, Y) -> BOOL
// RectInRegion(hRgn, lpRect) -> BOOL
// RectInRegionOld(hRgn, lpRect) -> BOOL
// Windows: Whether a point is inside a region, or any of a rectangle is; RectInRegionOld is the same
// call's entry for programs built for Windows 3.0.
// w16: The same.
static int api_PtInRegion(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct w16_gdiobj *r = obj(w, w16_arg16(a), GDI_REGION);
    int16_t q[4];
    if (ordinal == 161) {
        q[0] = (int16_t)w16_arg16(a);
        q[1] = (int16_t)w16_arg16(a);
        q[2] = (int16_t)(q[0] + 1);
        q[3] = (int16_t)(q[1] + 1);
    } else if (rgn_rect_in(w, w16_arg32(a), q) < 0) {
        return -1;
    }
    int in = r && urgn_overlaps(&r->rg, q[0], q[1], q[2] - q[0], q[3] - q[1]);
    w->cpu.r[R_AX].w = (uint16_t)in;
    return 6;
}

// EqualRgn(hSrcRgn1, hSrcRgn2) -> BOOL
// Windows: Whether two regions are the same shape and place.
// w16: The same: whether they hold the same pixels.
static int api_EqualRgn(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *r1 = obj(w, w16_arg16(a), GDI_REGION), *r2 = obj(w, w16_arg16(a), GDI_REGION);
    w->cpu.r[R_AX].w = (uint16_t)(r1 && r2 && urgn_equal(&r1->rg, &r2->rg));
    return 4;
}

// CombineRgn(hrgnDest, hrgnSrc1, hrgnSrc2, fnCombineMode) -> int
// Windows: Makes a region from two others -- their intersection, union, either but not both, or one
// less the other -- of any shape the rectangles make; the result's kind, or ERROR.
// w16: The same.
static int api_CombineRgn(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *d = obj(w, w16_arg16(a), GDI_REGION), *s1 = obj(w, w16_arg16(a), GDI_REGION);
    struct w16_gdiobj *s2 = obj(w, w16_arg16(a), GDI_REGION);
    uint16_t mode = w16_arg16(a);
    w->cpu.r[R_AX].w = 0;                          // ERROR
    if (!d || !s1 || (mode != 5 && !s2)) return 8;
    int ok;
    switch (mode) {
    case 1:  ok = urgn_intersect(&d->rg, &s1->rg, &s2->rg); break;   // RGN_AND
    case 2:  ok = urgn_union(&d->rg, &s1->rg, &s2->rg); break;       // RGN_OR
    case 3:  ok = urgn_xor(&d->rg, &s1->rg, &s2->rg); break;         // RGN_XOR
    case 4:  ok = urgn_subtract(&d->rg, &s1->rg, &s2->rg); break;    // RGN_DIFF
    default: ok = urgn_copy(&d->rg, &s1->rg); break;                 // RGN_COPY
    }
    if (ok == 0) w->cpu.r[R_AX].w = (uint16_t)rgn_kind(d);
    return 8;
}

// CreateDIBitmap(hdc, lpbmih, fdwInit, lpbInit, lpbmi, fuUsage) -> HBITMAP
// Windows: A bitmap in the device's colours made from a device-independent bitmap: a header, a
// colour table, rows bottom-up.
// w16: The same, at 1, 4, 8 and 24 bits per pixel, the header, colour table and rows checked to lie
// inside the program's memory; compressed (RLE) bitmaps are refused.
static int api_CreateDIBitmap(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    return create_dibitmap(w, a);
}

// SetDIBitsToDevice(hdc, XDest, YDest, dwWidth, dwHeight, XSrc, YSrc, uStartScan, cScanLines, lpvBits, lpbmi, fuColorUse) -> int
// Windows: Draws a device-independent bitmap's rows straight onto a DC.
// w16: The same, for the same bitmap formats as CreateDIBitmap.
static int api_SetDIBitsToDevice(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    return set_dibits_to_device(w, a);
}

// --- the mapping, the clip and SaveDC -----------------------------------------------

// HORZSIZE and VERTSIZE over HORZRES and VERTRES: what a fixed mapping mode's
// unit is in pixels, from the device's physical size as 3.1 took it.
static void fixed_mode(struct w16_gdiobj *dc, int mode) {
    static const struct { int mode; long per_mm_num, per_mm_den; } U[] = {
        { 2, 10, 1 }, { 3, 100, 1 }, { 4, 100, 254 }, { 5, 1000, 254 }, { 6, 14400, 254 },
    };
    for (unsigned i = 0; i < sizeof U / sizeof U[0]; i++)
        if (U[i].mode == mode) {
            dc->wext[0] = (int16_t)(device_caps(4) * U[i].per_mm_num / U[i].per_mm_den);
            dc->wext[1] = (int16_t)(device_caps(6) * U[i].per_mm_num / U[i].per_mm_den);
            dc->vext[0] = (int16_t)device_caps(8);
            dc->vext[1] = (int16_t)-device_caps(10);   // y grows upward
            return;
        }
    dc->wext[0] = dc->wext[1] = dc->vext[0] = dc->vext[1] = 1;
}

// MM_ISOTROPIC: the viewport's extents cut so one logical unit is as long on both axes.
static void isotropic(struct w16_gdiobj *dc) {
    if (dc->map_mode != MM_ISOTROPIC || !dc->wext[0] || !dc->wext[1]) return;
    long xs = labs((long)dc->vext[0] * 1000 / dc->wext[0]), ys = labs((long)dc->vext[1] * 1000 / dc->wext[1]);
    if (xs < ys) dc->vext[1] = (int16_t)scale(dc->vext[1], xs, ys);
    else if (ys < xs) dc->vext[0] = (int16_t)scale(dc->vext[0], ys, xs);
}

// SetMapMode(hdc, fnMapMode) -> int
// Windows: How logical units become pixels: MM_TEXT (a unit a pixel, y down), the fixed modes
// (0.1 or 0.01 mm, 0.01 or 0.001 inch, a twip; y up), or MM_ISOTROPIC and MM_ANISOTROPIC, whose
// scale the program sets with the extents. Returns the old mode.
// w16: The same: every drawing call, DPtoLP and LPtoDP go through the mapping; a fixed mode's unit
// is taken from the display's physical size, as 3.1 did.
static int api_SetMapMode(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    uint16_t mode = w16_arg16(a);
    w->cpu.r[R_AX].w = dc ? (uint16_t)dc->map_mode : 0;
    if (dc && mode >= MM_TEXT && mode <= MM_ANISOTROPIC) {
        // MM_ISOTROPIC starts from MM_LOMETRIC's extents; MM_ANISOTROPIC keeps the ones in force
        dc->map_mode = mode;
        if (mode < MM_ISOTROPIC) fixed_mode(dc, mode);
        else if (mode == MM_ISOTROPIC) fixed_mode(dc, 2);
    }
    return 4;
}

// GetMapMode(hdc) -> int
// Windows: The DC's mapping mode.
// w16: The same.
static int api_GetMapMode(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    w->cpu.r[R_AX].w = dc ? (uint16_t)dc->map_mode : 0;
    return 2;
}

// SetWindowOrg(hdc, X, Y) -> DWORD
// SetWindowExt(hdc, X, Y) -> DWORD
// SetViewportOrg(hdc, X, Y) -> DWORD
// SetViewportExt(hdc, X, Y) -> DWORD
// Windows: The mapping's two rectangles: the window in logical units, the viewport in pixels -- a
// point at the window's origin lands at the viewport's, and the extents' ratio is the scale. The
// extents count only in MM_ISOTROPIC (which keeps the axes alike) and MM_ANISOTROPIC. Each returns
// the old pair, x low.
// w16: The same.
static int api_SetWindowOrg(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    int16_t x = (int16_t)w16_arg16(a), y = (int16_t)w16_arg16(a);
    set32(&w->cpu, 0);
    if (!dc) return 6;
    int16_t *f = ordinal == 11 ? dc->worg : ordinal == 12 ? dc->wext : ordinal == 13 ? dc->vorg : dc->vext;
    set32(&w->cpu, (uint32_t)(uint16_t)f[1] << 16 | (uint16_t)f[0]);
    int ext = ordinal == 12 || ordinal == 14;
    if (ext && (dc->map_mode < MM_ISOTROPIC || !x || !y)) return 6;
    f[0] = x;
    f[1] = y;
    if (ext) isotropic(dc);
    return 6;
}

// The mapping's pair an ordinal of the Ex and Offset families names: window or viewport, origin or
// extent.
static int16_t *map_pair(struct w16_gdiobj *dc, unsigned ordinal) {
    switch (ordinal) {
    case 472: case 479: return dc->vext;
    case 473: case 480: case 476: case 17: return dc->vorg;
    case 474: case 481: return dc->wext;
    default: return dc->worg;                    // 475, 482, 477, 15
    }
}

// A POINT or SIZE at a far pointer, unless it is NULL; 0 after a fault.
static int put_pair(struct w16 *w, uint32_t far, int16_t x, int16_t y) {
    if (!far) return 1;
    uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, 4, 1);
    if (!p) return 0;
    p[0] = (uint8_t)x; p[1] = (uint8_t)((uint16_t)x >> 8); p[2] = (uint8_t)y; p[3] = (uint8_t)((uint16_t)y >> 8);
    return 1;
}

// GetViewportExtEx(hdc, lpSize) -> BOOL
// GetViewportOrgEx(hdc, lpPoint) -> BOOL
// GetWindowExtEx(hdc, lpSize) -> BOOL
// GetWindowOrgEx(hdc, lpPoint) -> BOOL
// Windows: GetViewportExt and its kin, the pair in a SIZE or POINT -- 3.1's forms of them that Win32
// kept.
// w16: The same.
static int api_GetMapPairEx(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    uint32_t far = w16_arg32(a);
    w->cpu.r[R_AX].w = 0;
    if (!dc) return 6;
    int16_t *f = map_pair(dc, ordinal);
    if (!put_pair(w, far, f[0], f[1])) return -1;
    w->cpu.r[R_AX].w = 1;
    return 6;
}

// SetViewportExtEx(hdc, nX, nY, lpSize) -> BOOL
// SetViewportOrgEx(hdc, X, Y, lpPoint) -> BOOL
// SetWindowExtEx(hdc, nX, nY, lpSize) -> BOOL
// SetWindowOrgEx(hdc, X, Y, lpPoint) -> BOOL
// OffsetViewportOrgEx(hdc, nX, nY, lpPoint) -> BOOL
// OffsetWindowOrgEx(hdc, nX, nY, lpPoint) -> BOOL
// Windows: SetViewportExt and its kin, and the origins moved by an offset, the old pair in a SIZE or
// POINT when the pointer is not NULL. An extent counts only in MM_ISOTROPIC and MM_ANISOTROPIC.
// w16: The same.
static int api_SetMapPairEx(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    int16_t x = (int16_t)w16_arg16(a), y = (int16_t)w16_arg16(a);
    uint32_t far = w16_arg32(a);
    w->cpu.r[R_AX].w = 0;
    if (!dc) return 10;
    int16_t *f = map_pair(dc, ordinal);
    if (!put_pair(w, far, f[0], f[1])) return -1;
    w->cpu.r[R_AX].w = 1;
    int ext = ordinal == 479 || ordinal == 481;
    if (ordinal == 476 || ordinal == 477) { x = (int16_t)(f[0] + x); y = (int16_t)(f[1] + y); }
    if (ext && (dc->map_mode < MM_ISOTROPIC || !x || !y)) return 10;
    f[0] = x;
    f[1] = y;
    if (ext) isotropic(dc);
    return 10;
}

// OffsetViewportOrg(hdc, nX, nY) -> DWORD
// OffsetWindowOrg(hdc, nX, nY) -> DWORD
// Windows: Move the viewport's or the window's origin by an offset; the old origin, x low.
// w16: The same.
static int api_OffsetMapOrg(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    int16_t x = (int16_t)w16_arg16(a), y = (int16_t)w16_arg16(a);
    set32(&w->cpu, 0);
    if (!dc) return 6;
    int16_t *f = map_pair(dc, ordinal);
    set32(&w->cpu, (uint32_t)(uint16_t)f[1] << 16 | (uint16_t)f[0]);
    f[0] = (int16_t)(f[0] + x);
    f[1] = (int16_t)(f[1] + y);
    return 6;
}

// GetCurrentPosition(hdc) -> DWORD
// GetCurrentPositionEx(hdc, lpPoint) -> BOOL
// Windows: Where MoveTo and LineTo left the pen, in logical units: x low, or in a POINT.
// w16: The same.
static int api_GetCurrentPosition(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    if (ordinal == 78) {
        set32(&w->cpu, dc ? (uint32_t)(uint16_t)dc->cy << 16 | (uint16_t)dc->cx : 0);
        return 2;
    }
    uint32_t far = w16_arg32(a);
    w->cpu.r[R_AX].w = 0;
    if (!dc) return 6;
    if (!put_pair(w, far, dc->cx, dc->cy)) return -1;
    w->cpu.r[R_AX].w = 1;
    return 6;
}

// GetWindowOrg(hdc) -> DWORD
// GetWindowExt(hdc) -> DWORD
// GetViewportOrg(hdc) -> DWORD
// GetViewportExt(hdc) -> DWORD
// Windows: The mapping's origins and extents, x low.
// w16: The same.
static int api_GetViewportExt(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    set32(&w->cpu, 0);
    if (!dc) return 2;
    int16_t *f = ordinal == 97 ? dc->worg : ordinal == 96 ? dc->wext : ordinal == 95 ? dc->vorg : dc->vext;
    set32(&w->cpu, (uint32_t)(uint16_t)f[1] << 16 | (uint16_t)f[0]);
    return 2;
}

// DPtoLP(hdc, lpPoints, nCount) -> BOOL
// LPtoDP(hdc, lpPoints, nCount) -> BOOL
// Windows: An array of points from pixels to logical units (DPtoLP), or back (LPtoDP), through the
// DC's mapping.
// w16: The same.
static int api_DPtoLP(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    uint32_t far = w16_arg32(a);
    int16_t n = (int16_t)w16_arg16(a);
    w->cpu.r[R_AX].w = 0;
    if (!dc || n <= 0) return 8;
    uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, (uint32_t)n * 4, 1);
    if (!p) return -1;
    for (int i = 0; i < n; i++) {
        int16_t v[2];
        memcpy(v, p + 4 * i, 4);
        int x = ordinal == 67 ? log_x(dc, v[0]) : dev_x(dc, v[0]);
        int y = ordinal == 67 ? log_y(dc, v[1]) : dev_y(dc, v[1]);
        v[0] = (int16_t)x;
        v[1] = (int16_t)y;
        memcpy(p + 4 * i, v, 4);
    }
    w->cpu.r[R_AX].w = 1;
    return 8;
}

// The DC's clip as a region, in device pixels: its rectangles, or its one rectangle, or -- with no
// clip -- all it may draw on. 0, or -1 out of memory.
static int clip_get(struct w16 *w, struct w16_gdiobj *dc, struct urgn *out) {
    int bad;
    if (dc->has_clip && dc->cliprgn) {
        bad = urgn_copy(out, dc->cliprgn);
    } else if (dc->has_clip) {
        bad = urgn_set_rect(out, dc->clip[0], dc->clip[1], dc->clip[2] - dc->clip[0], dc->clip[3] - dc->clip[1]);
    } else {
        struct gdi_target t;
        fill_target(w, dc, &t);
        bad = urgn_set_rect(out, t.x0 - t.ox, t.y0 - t.oy, t.x1 - t.x0, t.y1 - t.y0);
    }
    return bad;                                  // BeginPaint's region stays the system's, apart
}

// `g` made the DC's clip (taken over, `g` left empty): its bounding box in clip[], and its
// rectangles kept only when it is more than that box. The clip's kind.
static int clip_set(struct w16_gdiobj *dc, struct urgn *g) {
    if (dc->cliprgn) { urgn_free(dc->cliprgn); free(dc->cliprgn); dc->cliprgn = 0; }
    int16_t box[4];
    rgn_box(g, box);
    dc->has_clip = 1;
    for (int i = 0; i < 4; i++) dc->clip[i] = box[i];
    int kind = kind_of(g);
    if (kind == COMPLEXREGION && (dc->cliprgn = malloc(sizeof *dc->cliprgn))) {
        *dc->cliprgn = *g;
        urgn_init(g);
    } else {
        urgn_free(g);
    }
    return kind;
}

// OffsetClipRgn(hdc, nXOffset, nYOffset) -> int
// Windows: Moves the DC's clipping region by an offset in logical units; what it is now:
// NULLREGION, SIMPLEREGION or COMPLEXREGION.
// w16: The same; with no clip, SIMPLEREGION -- the whole DC, which moving leaves where it is.
static int api_OffsetClipRgn(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    int16_t x = (int16_t)w16_arg16(a), y = (int16_t)w16_arg16(a);
    w->cpu.r[R_AX].w = 0;
    if (!dc) return 6;
    w->cpu.r[R_AX].w = SIMPLEREGION;
    if (!dc->has_clip) return 6;
    int dx = dev_x(dc, x) - dev_x(dc, 0), dy = dev_y(dc, y) - dev_y(dc, 0);
    dc->clip[0] = (int16_t)(dc->clip[0] + dx); dc->clip[2] = (int16_t)(dc->clip[2] + dx);
    dc->clip[1] = (int16_t)(dc->clip[1] + dy); dc->clip[3] = (int16_t)(dc->clip[3] + dy);
    if (dc->cliprgn) urgn_offset(dc->cliprgn, dx, dy);
    w->cpu.r[R_AX].w = (uint16_t)(dc->cliprgn ? kind_of(dc->cliprgn)
                                : dc->clip[2] > dc->clip[0] && dc->clip[3] > dc->clip[1] ? SIMPLEREGION : NULLREGION);
    return 6;
}

// IntersectClipRect(hdc, nLeftRect, nTopRect, nRightRect, nBottomRect) -> int
// Windows: Cuts the DC's clipping region down to its overlap with a rectangle, in logical units;
// returns what is left: NULLREGION, SIMPLEREGION or COMPLEXREGION.
// w16: The same.
static int api_IntersectClipRect(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    int l = (int16_t)w16_arg16(a), t = (int16_t)w16_arg16(a), r = (int16_t)w16_arg16(a), b = (int16_t)w16_arg16(a);
    w->cpu.r[R_AX].w = 0;                          // ERROR
    if (!dc) return 10;
    dev_rect(dc, &l, &t, &r, &b);
    struct urgn g, rect;
    urgn_init(&g);
    urgn_init(&rect);
    if (clip_get(w, dc, &g) == 0 && urgn_set_rect(&rect, l, t, r - l, b - t) == 0 &&
        urgn_intersect(&g, &g, &rect) == 0)
        w->cpu.r[R_AX].w = (uint16_t)clip_set(dc, &g);
    urgn_free(&g);
    urgn_free(&rect);
    return 10;
}

// SelectClipRgn(hdc, hrgn) -> int
// Windows: Makes a copy of a region, in pixels, the DC's clipping region; NULL takes the clip away.
// Returns the region's kind.
// w16: The same.
static int api_SelectClipRgn(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    uint16_t h = w16_arg16(a);
    struct w16_gdiobj *r = obj(w, h, GDI_REGION);
    w->cpu.r[R_AX].w = 0;
    if (!dc || (h && !r)) return 4;
    if (!r) {                                    // the clip taken away
        if (dc->cliprgn) { urgn_free(dc->cliprgn); free(dc->cliprgn); dc->cliprgn = 0; }
        dc->has_clip = 0;
        w->cpu.r[R_AX].w = SIMPLEREGION;
        return 4;
    }
    struct urgn g;
    urgn_init(&g);
    if (urgn_copy(&g, &r->rg) == 0) w->cpu.r[R_AX].w = (uint16_t)clip_set(dc, &g);
    urgn_free(&g);
    return 4;
}

// SaveDC(hdc) -> int
// RestoreDC(hdc, nSavedDC) -> BOOL
// Windows: Keep a DC's state -- its objects, colours, modes, mapping and clip -- on a stack, and
// return to one of them: RestoreDC(-1) the last saved, a positive number that level, the ones
// saved after it dropped.
// w16: The same. The bitmap a memory DC draws on stays as it is.
static int api_SaveDC(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    int16_t n = ordinal == 39 ? (int16_t)w16_arg16(a) : 0;
    w->cpu.r[R_AX].w = 0;
    if (!dc) return ordinal == 39 ? 4 : 2;
    if (ordinal == 30) {
        struct w16_gdiobj *g = realloc(dc->saved, sizeof *g * (size_t)(dc->nsaved + 1));
        if (!g) return 2;
        dc->saved = g;
        g[dc->nsaved] = *dc;
        g[dc->nsaved].saved = 0;
        g[dc->nsaved].nsaved = 0;
        if (dc->cliprgn) {                       // its own copy of the clip's rectangles
            struct urgn *c = malloc(sizeof *c);
            if (c) urgn_init(c);
            if (!c || urgn_copy(c, dc->cliprgn) < 0) { free(c); return 2; }
            g[dc->nsaved].cliprgn = c;
        }
        w->cpu.r[R_AX].w = (uint16_t)++dc->nsaved;
        return 2;
    }
    int level = n < 0 ? dc->nsaved + n + 1 : n;
    if (level < 1 || level > dc->nsaved) return 4;
    struct w16_gdiobj keep = dc->saved[level - 1], *stack = dc->saved;
    uint16_t bitmap = dc->bitmap, hwnd = dc->hwnd;
    uint8_t screen = dc->screen;
    struct urgn *sys = dc->sysrgn;
    for (int i = level; i < dc->nsaved; i++)     // the states saved after it, dropped
        if (stack[i].cliprgn) { urgn_free(stack[i].cliprgn); free(stack[i].cliprgn); }
    if (dc->cliprgn) { urgn_free(dc->cliprgn); free(dc->cliprgn); }
    int nsaved = level - 1;
    *dc = keep;                                  // its clip's rectangles now the DC's own
    dc->saved = stack;
    dc->nsaved = nsaved;
    dc->bitmap = bitmap;
    dc->hwnd = hwnd;
    dc->screen = screen;
    dc->sysrgn = sys;
    w->cpu.r[R_AX].w = 1;
    return 4;
}

// SetPolyFillMode(hdc, iPolyFillMode) -> int
// SetStretchBltMode(hdc, iStretchMode) -> int
// Windows: How Polygon fills a shape that crosses itself (ALTERNATE or WINDING); and how StretchBlt
// drops rows and columns when it shrinks: keeping black, keeping white, or simply deleting
// (COLORONCOLOR). Each returns the old mode.
// w16: The same fill modes. The stretch mode is kept and answered; StretchBlt always takes the
// nearest pixel, COLORONCOLOR's way.
static int api_SetStretchBltMode(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    uint16_t v = w16_arg16(a);
    int *f = dc ? (ordinal == 7 ? &dc->stretch_mode : &dc->fill_mode) : 0;
    w->cpu.r[R_AX].w = f ? (uint16_t)*f : 0;
    if (f && v) *f = v;
    return 4;
}

// SetTextJustification(hdc, nBreakExtra, nBreakCount) -> int
// Windows: Spreads nBreakExtra more pixels (logical units) over the next nBreakCount spaces that
// TextOut draws and GetTextExtent measures -- how a word processor justifies a line. 0 and 0 ends it.
// w16: The same, the remainder going to the first spaces.
static int api_SetTextJustification(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    int16_t extra = (int16_t)w16_arg16(a), count = (int16_t)w16_arg16(a);
    if (dc) {
        dc->break_extra = count > 0 ? (int16_t)abs(dev_w(dc, extra)) : 0;
        dc->break_count = count > 0 ? count : 0;
    }
    w->cpu.r[R_AX].w = dc != 0;
    return 6;
}

// Ellipse(hdc, nLeftRect, nTopRect, nRightRect, nBottomRect) -> BOOL
// Windows: An ellipse inside a rectangle -- its right and bottom left out -- edged in the pen and
// filled with the brush.
// w16: The same, edged a pixel wide: a wider pen draws as a 1-pixel one.
static int api_Ellipse(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t hdc = w16_arg16(a);
    int l = (int16_t)w16_arg16(a), t = (int16_t)w16_arg16(a), r = (int16_t)w16_arg16(a), b = (int16_t)w16_arg16(a);
    w->cpu.r[R_AX].w = (uint16_t)ellipse(w, hdc, l, t, r, b);
    return 10;
}

// RoundRect(hdc, nLeftRect, nTopRect, nRightRect, nBottomRect, nWidth, nHeight) -> BOOL
// Windows: A rectangle with rounded corners -- each a quarter of an ellipse nWidth by nHeight --
// edged in the pen and filled with the brush, its right and bottom left out.
// w16: The same, edged a pixel wide: a wider pen draws as a 1-pixel one.
static int api_RoundRect(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t hdc = w16_arg16(a);
    int l = (int16_t)w16_arg16(a), t = (int16_t)w16_arg16(a), r = (int16_t)w16_arg16(a), b = (int16_t)w16_arg16(a);
    int ew = (int16_t)w16_arg16(a), eh = (int16_t)w16_arg16(a);
    w->cpu.r[R_AX].w = (uint16_t)roundrect(w, hdc, l, t, r, b, ew, eh);
    return 14;
}

// Arc(hdc, nLeftRect, nTopRect, nRightRect, nBottomRect, nXStartArc, nYStartArc, nXEndArc, nYEndArc) -> BOOL
// Chord(hdc, nLeftRect, nTopRect, nRightRect, nBottomRect, nXRadial1, nYRadial1, nXRadial2, nYRadial2) -> BOOL
// Pie(hdc, nLeftRect, nTopRect, nRightRect, nBottomRect, nXRadial1, nYRadial1, nXRadial2, nYRadial2) -> BOOL
// Windows: Part of the ellipse inside a rectangle, counterclockwise from where the line from its
// centre through the first point meets it to where the line through the second does: the curve
// alone in the pen (Arc); closed by the line between its ends (Chord) or by two lines to the centre
// (Pie) and filled with the brush. The two points the same: the whole ellipse.
// w16: The same, edged a pixel wide: a wider pen draws as a 1-pixel one.
static int api_Arc(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    uint16_t hdc = w16_arg16(a);
    int v[8];
    for (int i = 0; i < 8; i++) v[i] = (int16_t)w16_arg16(a);
    int kind = ordinal == 23 ? ARC_ARC : ordinal == 26 ? ARC_PIE : ARC_CHORD;
    w->cpu.r[R_AX].w = (uint16_t)arc_shape(w, hdc, kind, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
    return 18;
}

// Polygon(hdc, lpPoints, nCount) -> BOOL
// Polyline(hdc, lpPoints, nCount) -> BOOL
// Windows: A closed shape through the points, edged in the pen and filled with the brush by the
// polygon fill mode (Polygon); or lines joining them, nothing filled (Polyline).
// w16: The same, ALTERNATE and WINDING both.
static int api_Polygon(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    uint16_t hdc = w16_arg16(a);
    uint32_t far = w16_arg32(a);
    int16_t n = (int16_t)w16_arg16(a);
    w->cpu.r[R_AX].w = 0;
    if (n <= 0) return 8;
    const uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, (uint32_t)n * 4, 0);
    if (!p) return -1;
    int *pt = malloc(sizeof *pt * 2 * (size_t)n), cnt = n;
    if (!pt) return 8;
    for (int i = 0; i < 2 * n; i++) pt[i] = (int16_t)(p[2 * i] | p[2 * i + 1] << 8);
    if (g_w16_trace) {                           // the points, as Wine's +gdi shows a polygon's
        fprintf(g_w16_trace, "  points");
        for (int i = 0; i < n; i++) fprintf(g_w16_trace, " %d,%d", pt[2 * i], pt[2 * i + 1]);
        fprintf(g_w16_trace, "\n");
    }
    w->cpu.r[R_AX].w = (uint16_t)polygons(w, hdc, pt, &cnt, 1, ordinal == 36);
    free(pt);
    return 8;
}

// PolyPolygon(hdc, lpPoints, lpPolyCounts, nCount) -> BOOL
// Windows: Several closed shapes at once, the points one after another and a count for each,
// filled together by the polygon fill mode -- so one inside another can be a hole.
// w16: The same.
static int api_PolyPolygon(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t hdc = w16_arg16(a);
    uint32_t fpt = w16_arg32(a), fcnt = w16_arg32(a);
    int16_t npoly = (int16_t)w16_arg16(a);
    w->cpu.r[R_AX].w = 0;
    if (npoly <= 0) return 12;
    const uint8_t *c = cpu16_ptr(&w->cpu, (uint16_t)(fcnt >> 16), (uint16_t)fcnt, (uint32_t)npoly * 2, 0);
    if (!c) return -1;
    int *n = malloc(sizeof *n * (size_t)npoly), total = 0;
    if (!n) return 12;
    for (int i = 0; i < npoly; i++) total += n[i] = c[2 * i] | c[2 * i + 1] << 8;
    const uint8_t *p = total ? cpu16_ptr(&w->cpu, (uint16_t)(fpt >> 16), (uint16_t)fpt, (uint32_t)total * 4, 0) : 0;
    int *pt = p ? malloc(sizeof *pt * 2 * (size_t)total) : 0;
    if (pt) {
        for (int i = 0; i < 2 * total; i++) pt[i] = (int16_t)(p[2 * i] | p[2 * i + 1] << 8);
        w->cpu.r[R_AX].w = (uint16_t)polygons(w, hdc, pt, n, npoly, 1);
    }
    free(pt);
    free(n);
    return total && !p ? -1 : 12;
}

// CreateBitmapIndirect(lpbm) -> HBITMAP
// Windows: CreateBitmap from a BITMAP structure: its size, planes, bits per pixel and bits.
// w16: The same as CreateBitmap.
static int api_CreateBitmapIndirect(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint32_t far = w16_arg32(a);
    const uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, 14, 0);
    if (!p) return -1;
    int bw = (int16_t)(p[2] | p[3] << 8), bh = (int16_t)(p[4] | p[5] << 8), stride = p[6] | p[7] << 8;
    int mono = p[8] * p[9] == 1;
    uint32_t bits = (uint32_t)(p[10] | p[11] << 8 | p[12] << 16 | (uint32_t)p[13] << 24);
    uint16_t h;
    struct w16_gdiobj *bm = new_bitmap(w, bw, bh, mono, &h);
    if (bm && mono && (bits >> 16)) {
        if (stride < (bw + 7) / 8) stride = (bw + 15) / 16 * 2;
        const uint8_t *q = cpu16_ptr(&w->cpu, (uint16_t)(bits >> 16), (uint16_t)bits, (uint32_t)stride * (unsigned)bh, 0);
        if (!q) return -1;
        for (int y = 0; y < bh; y++)
            for (int x = 0; x < bw; x++)
                bm->px[(size_t)y * bw + x] = q[y * stride + x / 8] >> (7 - x % 8) & 1 ? 0xFFFFFF : 0;
    }
    w->cpu.r[R_AX].w = h;
    return 4;
}

// CreateDiscardableBitmap(hdc, nWidth, nHeight) -> HBITMAP
// Windows: CreateCompatibleBitmap's bitmap, which Windows may throw away when memory runs short
// while it is not selected into a DC.
// w16: CreateCompatibleBitmap's: w16 throws nothing away.
static int api_CreateDiscardableBitmap(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    return api_CreateCompatibleBitmap(w, ordinal, a);
}

// SetBitmapDimension(hBitmap, nWidth, nHeight) -> DWORD
// GetBitmapDimension(hBitmap) -> DWORD
// Windows: A bitmap's size in 0.1 mm, which GDI keeps for the program and uses for nothing; Set
// returns the old one.
// w16: The same.
static int api_SetBitmapDimension(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct w16_gdiobj *bm = obj(w, w16_arg16(a), GDI_BITMAP);
    int16_t x = ordinal == 163 ? (int16_t)w16_arg16(a) : 0, y = ordinal == 163 ? (int16_t)w16_arg16(a) : 0;
    set32(&w->cpu, bm ? (uint32_t)(uint16_t)bm->dim[1] << 16 | (uint16_t)bm->dim[0] : 0);
    if (bm && ordinal == 163) { bm->dim[0] = x; bm->dim[1] = y; }
    return ordinal == 163 ? 6 : 2;
}

// GetNearestColor(hdc, crColor) -> COLORREF
// Windows: The solid colour the device would draw for a colour.
// w16: The colour as Windows 3.11's 256-colour VGA driver showed it -- what w16 draws.
static int api_GetNearestColor(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    w16_arg16(a);
    uint32_t px = w16_colorref_px(w16_arg32(a) & 0xFFFFFF);
    set32(&w->cpu, (px & 0xFF) << 16 | (px & 0xFF00) | (px >> 16 & 0xFF));
    return 6;
}

// A solid colour over a rectangle of a DC, as FillRect does a brush: ExtTextOut's opaque box.
static void fill_color(struct w16 *w, uint16_t hdc, int l, int t, int r, int b, uint32_t colorref) {
    struct gdi_target dt;
    struct w16_gdiobj *dc = target(w, hdc, &dt);
    if (dc) {
        dev_rect(dc, &l, &t, &r, &b);
        struct gdi_blit bl = { .dst = &dt, .x = l, .y = t, .w = r - l, .h = b - t,
                               .rop = 0x00F00021, .brush = w16_colorref_px(colorref) };
        gdi_bitblt(&bl);
    }
    gdi_done(w, dc);
}

// GetBkColor(hdc) -> COLORREF
// GetTextColor(hdc) -> COLORREF
// Windows: The DC's background colour, and its text colour.
// w16: The same, as set -- not the nearest colour the driver would draw.
static int api_GetBkColor(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    set32(&w->cpu, dc ? (ordinal == 75 ? dc->bk : dc->text) : 0);
    return 2;
}

// GetTextAlign(hdc) -> WORD
// SetTextAlign(hdc, wFlags) -> WORD
// Windows: Which point of the text the position given to TextOut names -- left, centre or right,
// top, baseline or bottom (TA_*) -- or that the current position is used and moved (TA_UPDATECP);
// SetTextAlign returns the old word.
// w16: The same, by TextOut and ExtTextOut.
static int api_SetTextAlign(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    uint16_t old = dc ? dc->text_align : 0;
    if (ordinal == 346) {
        uint16_t v = w16_arg16(a);
        if (dc) dc->text_align = v;
        w->cpu.r[R_AX].w = old;
        return 4;
    }
    w->cpu.r[R_AX].w = old;
    return 2;
}

// ExtTextOut(hdc, X, Y, fuOptions, lprc, lpString, cbString, lpDx) -> BOOL
// Windows: TextOut with a rectangle: the rectangle may be filled with the background colour first
// (ETO_OPAQUE) and the text cut to it (ETO_CLIPPED); lpDx gives the distance from each character
// to the next.
// w16: The same, including the character spacing; the fill is the whole rectangle in the
// background colour whatever the background mode.
static int api_ExtTextOut(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t hdc = w16_arg16(a);
    int x = (int16_t)w16_arg16(a), y = (int16_t)w16_arg16(a);
    unsigned opts = w16_arg16(a);
    uint32_t rcfar = w16_arg32(a), sfar = w16_arg32(a);
    unsigned n = w16_arg16(a);
    uint32_t dxfar = w16_arg32(a);
    struct w16_gdiobj *dc = obj(w, hdc, GDI_DC);
    w->cpu.r[R_AX].w = 0;
    if (!dc) return 22;
    int16_t rc[4] = { 0, 0, 0, 0 };
    int have_rc = 0;
    if (rcfar >> 16) {
        const uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(rcfar >> 16), (uint16_t)rcfar, 8, 0);
        if (!p) return -1;
        for (int i = 0; i < 4; i++) rc[i] = (int16_t)(p[2 * i] | p[2 * i + 1] << 8);
        have_rc = 1;
    }
    char *text = far_text(w, sfar, n);
    if (!text) return -1;
    at_cp(w, hdc, &x, &y);
    if (have_rc && (opts & 2)) fill_color(w, hdc, rc[0], rc[1], rc[2], rc[3], dc->bk);
    int clip[4] = { rc[0], rc[1], rc[2], rc[3] };
    const int *cp = have_rc && (opts & 4) ? clip : 0;
    if (dxfar >> 16 && n) {                      // each character at its own distance
        const uint8_t *dx = cpu16_ptr(&w->cpu, (uint16_t)(dxfar >> 16), (uint16_t)dxfar, n * 2, 0);
        if (!dx) { free(text); return -1; }
        int pen = x;
        for (unsigned i = 0; i < n; i++) {
            char one[2] = { text[i], 0 };
            draw_text_clip(w, hdc, pen, y, one, 0, cp);
            pen += (int16_t)(dx[2 * i] | dx[2 * i + 1] << 8);
        }
        past_cp(w, hdc, dev_x(dc, pen) - dev_x(dc, x));
        w->cpu.r[R_AX].w = 1;
    } else {
        int width = draw_text_clip(w, hdc, x, y, text, 0, cp);
        past_cp(w, hdc, width);
        w->cpu.r[R_AX].w = width >= 0;
    }
    free(text);
    return 22;
}

// ExcludeClipRect(hdc, nLeftRect, nTopRect, nRightRect, nBottomRect) -> int
// Windows: Cuts a rectangle out of the DC's clipping region, in logical units; returns the region's
// kind.
// w16: The same: a hole anywhere in the clip, drawn round by every call (keep_holes()).
static int api_ExcludeClipRect(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    int l = (int16_t)w16_arg16(a), t = (int16_t)w16_arg16(a), r = (int16_t)w16_arg16(a), b = (int16_t)w16_arg16(a);
    w->cpu.r[R_AX].w = 0;
    if (!dc) return 10;
    dev_rect(dc, &l, &t, &r, &b);
    struct urgn g;
    urgn_init(&g);
    if (clip_get(w, dc, &g) == 0 && urgn_cut_rect(&g, l, t, r - l, b - t) == 0)
        w->cpu.r[R_AX].w = (uint16_t)clip_set(dc, &g);
    urgn_free(&g);
    return 10;
}

// GetClipBox(hdc, lprc) -> int
// Windows: The smallest rectangle round what the DC can draw on, in logical units; returns the
// region's kind.
// w16: The same: the visible part of the window's client area, or the bitmap, cut by the DC's clip.
static int api_GetClipBox(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    uint32_t far = w16_arg32(a);
    w->cpu.r[R_AX].w = 0;
    if (!dc) return 6;
    struct gdi_target t;
    fill_target(w, dc, &t);
    int l = t.x0 - t.ox, tp = t.y0 - t.oy, r = t.x1 - t.ox, b = t.y1 - t.oy;
    if (r < l) r = l;
    if (b < tp) b = tp;
    int ll = log_x(dc, l), tl = log_y(dc, tp), rl = log_x(dc, r), bl = log_y(dc, b);
    uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, 8, 1);
    if (!p) return -1;
    int16_t out[4] = { (int16_t)(ll < rl ? ll : rl), (int16_t)(tl < bl ? tl : bl), (int16_t)(ll < rl ? rl : ll),
                       (int16_t)(tl < bl ? bl : tl) };
    for (int i = 0; i < 4; i++) { p[2 * i] = (uint8_t)out[i]; p[2 * i + 1] = (uint8_t)((uint16_t)out[i] >> 8); }
    w->cpu.r[R_AX].w = r > l && b > tp ? 2 : 1;
    return 6;
}

// SelectPalette's work: the DC's logical palette, the old one back.
uint16_t w16_gdi_select_palette(struct w16 *w, uint16_t hdc, uint16_t hpal) {
    struct w16_gdiobj *dc = obj(w, hdc, GDI_DC);
    if (!dc) return 0;
    uint16_t old = dc->palette;
    if (obj(w, hpal, GDI_PALETTE)) dc->palette = hpal;
    return old;
}

// CreatePalette(lplgpl) -> HPALETTE
// Windows: A logical palette -- the colours a program wants -- from a LOGPALETTE.
// w16: The palette is kept and deleted, and a DIB whose table holds palette indices (DIB_PAL_COLORS)
// takes its colours from the one SelectPalette chose; other colours are drawn as asked, so a palette
// changes no pixel drawn by colour.
static int api_CreatePalette(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint32_t far = w16_arg32(a);
    const uint8_t *hd = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, 4, 0);
    w->cpu.r[R_AX].w = 0;
    if (!hd) return -1;
    unsigned n = (unsigned)(hd[2] | hd[3] << 8);
    const uint8_t *e = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)(far + 4), (n ? n * 4 : 1), 0);
    if (!e) return -1;
    struct w16_gdiobj *o;
    uint16_t h = new_obj(w, GDI_PALETTE, &o);
    if (!h) return 4;
    o->px = calloc(n ? n : 1, 4);
    if (!o->px) { memset(o, 0, sizeof *o); return 4; }
    o->bw = (int)n;
    for (unsigned i = 0; i < n; i++) o->px[i] = (uint32_t)e[4 * i] << 16 | (uint32_t)e[4 * i + 1] << 8 | e[4 * i + 2];
    w->cpu.r[R_AX].w = h;
    return 4;
}

// GetSystemPaletteEntries(hdc, wStartIndex, wNumEntries, lpPaletteEntries) -> UINT
// Windows: Reads entries of the device's hardware palette.
// w16: The 20 static colours at their places (0-9 and 246-255) and black between.
static int api_GetSystemPaletteEntries(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    const uint32_t *SYS = SYS20;
    w16_arg16(a);
    unsigned start = w16_arg16(a), n = w16_arg16(a);
    uint32_t far = w16_arg32(a);
    w->cpu.r[R_AX].w = 0;
    if (!(far >> 16)) { w->cpu.r[R_AX].w = 256; return 10; }
    if (start >= 256) return 10;
    if (n > 256 - start) n = 256 - start;
    uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, (n ? n * 4 : 1), 1);
    if (!p) return -1;
    for (unsigned i = 0; i < n; i++) {
        unsigned idx = start + i;
        uint32_t c = idx < 10 ? SYS[idx] : idx >= 246 ? SYS[idx - 236] : 0;
        p[4 * i] = (uint8_t)(c >> 16); p[4 * i + 1] = (uint8_t)(c >> 8); p[4 * i + 2] = (uint8_t)c; p[4 * i + 3] = 0;
    }
    w->cpu.r[R_AX].w = (uint16_t)n;
    return 10;
}

// SetMetaFileBits(hMem) -> HMETAFILE
// Windows: Makes a memory metafile of the bits in a global block, which the metafile then owns.
// w16: The block is the metafile: a metafile handle here is the global block's.
static int api_SetMetaFileBits(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    w->cpu.r[R_AX].w = w16_arg16(a);
    return 2;
}

// SetDIBits(hdc, hbmp, uStartScan, cScanLines, lpvBits, lpbmi, fuColorUse) -> int
// Windows: Sets a bitmap's pixels from rows of a device-independent bitmap, counted from the bottom
// of a bottom-up one; returns the rows copied.
// w16: The same, for the DIB formats CreateDIBitmap reads. A bottom-up DIB's row 0 is its own bottom
// row, so a DIB shorter than the bitmap lands at the bitmap's top (Paintbrush loads in strips).
static int api_SetDIBits(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t hdc = w16_arg16(a);
    struct w16_gdiobj *bm = obj(w, w16_arg16(a), GDI_BITMAP);
    unsigned start = w16_arg16(a), lines = w16_arg16(a);
    uint32_t lpbits = w16_arg32(a), lpbmi = w16_arg32(a);
    unsigned usage = w16_arg16(a);
    w->cpu.r[R_AX].w = 0;
    if (!bm) return 18;
    static struct gdi_dib d;                     // the task thread's alone
    if (!bmi_at(w, lpbmi, usage, &d, hdc)) return -1;
    const uint8_t *bits = dib_bits(w, lpbits, &d, lines);
    if (!bits) return -1;
    unsigned done = 0;
    for (unsigned k = 0; k < lines; k++) {
        int y = d.h < 0 ? (int)(start + k) : (d.h > 0 ? d.h : 1) - 1 - (int)(start + k);   // by the DIB's own height
        if (y < 0 || y >= bm->bh) continue;
        const uint8_t *row = bits + (size_t)k * d.stride;
        for (int x = 0; x < bm->bw && x < d.w; x++) bm->px[(size_t)y * bm->bw + x] = gdi_dib_px(&d, row, x);
        done++;
    }
    w->cpu.r[R_AX].w = (uint16_t)done;
    return 18;
}

// DrawFocusRect's work: the pixels of a rectangle's border on the SCREEN's checkerboard inverted --
// where the screen's x + y is odd, measured on 3.11 -- twice undoing it. Laid off the rectangle's own
// corner instead, an edge whose parity disagreed came out a pixel off (the Tutorial's flashing outline).
void w16_gdi_focus_rect(struct w16 *w, uint16_t hdc, int l, int t, int r, int b) {
    struct gdi_target dt;
    struct w16_gdiobj *dc = target(w, hdc, &dt);
    if (dc) {
        dev_rect(dc, &l, &t, &r, &b);
        int sx = 0, sy = 0;                      // device to screen: a window DC's client origin there
        struct w16_wnd *x0 = dc->hwnd && !dc->onscreen ? w16_wnd_get(w, dc->hwnd) : 0;
        if (x0) w16_screen_offset(w, x0, &sx, &sy);
        int odd = (sx + sy) & 1;
        for (int x = l; x < r; x++) {
            if (((x + t) & 1) != odd) gdi_pixel(&dt, x, t, 0, 6);
            if (b - 1 > t && ((x + b - 1) & 1) != odd) gdi_pixel(&dt, x, b - 1, 0, 6);
        }
        for (int y = t + 1; y < b - 1; y++) {
            if (((l + y) & 1) != odd) gdi_pixel(&dt, l, y, 0, 6);
            if (r - 1 > l && ((r - 1 + y) & 1) != odd) gdi_pixel(&dt, r - 1, y, 0, 6);
        }
    }
    gdi_done(w, dc);
}

// The outline a window's move drags, as 3.1 drew it: a band `th` wide inside the rectangle, every
// second pixel inverted in the screen's checkerboard (the grey brush, PATINVERT), twice undoing it.
// OVER THE PARENT'S CHILDREN, whatever its WS_CLIPCHILDREN: 3.1's DefWindowProc took the parent's DC
// without clipping them (an MDI client clips its documents, and Program Manager's group outline went
// behind the other groups).
void w16_gdi_drag_frame(struct w16 *w, uint16_t hdc, int l, int t, int r, int b, int th) {
    struct gdi_target dt;
    struct w16_gdiobj *dc = target(w, hdc, &dt);
    restore_children();                          // nothing kept: the children are drawn over
    if (dc) {
        dev_rect(dc, &l, &t, &r, &b);
        for (int y = t; y < b; y++) {
            int whole = y < t + th || y >= b - th;
            for (int x = l; x < r; x++) {
                if (!whole && x == l + th && x < r - th) x = r - th;   // the inside is left alone
                if (!((x + y) & 1)) gdi_pixel(&dt, x, y, 0, 6);
            }
        }
    }
    gdi_done(w, dc);
}

// GetDIBits(hdc, hbmp, uStartScan, cScanLines, lpvBits, lpbmi, uUsage) -> int
// Windows: Reads a bitmap's rows into a device-independent bitmap of the bit count the header asks
// for (1, 4, 8 or 24), with its colour table; rows counted from the bottom of a bottom-up one. With
// no lpvBits it only fills the header in (the size, planes, and the bit count if it was 0).
// w16: The same, uncompressed. A 4-bit table is 3.1's sixteen colours in its order (15 white -- the
// Windows Tutorial writes 15 to lighten a picture), each pixel the nearest; an 8-bit one is the
// colours the bitmap holds, first met first (the nearest of them when it holds more than fit); a
// 1-bit one is black and white. The colours are
// the ones asked for, not the display's shades of them (a 0x80 channel shows as 0xA8 at VGA).
static int api_GetDIBits(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    w16_arg16(a);
    struct w16_gdiobj *bm = obj(w, w16_arg16(a), GDI_BITMAP);
    unsigned start = w16_arg16(a), lines = w16_arg16(a);
    uint32_t lpbits = w16_arg32(a), lpbmi = w16_arg32(a);
    w16_arg16(a);                                // the colour use: a table of colours either way
    w->cpu.r[R_AX].w = 0;
    if (!bm) return 18;
    uint8_t *h = cpu16_ptr(&w->cpu, (uint16_t)(lpbmi >> 16), (uint16_t)lpbmi, 40, 1);
    if (!h) return -1;
    unsigned bpp = h[14] | h[15] << 8;
    int32_t hh = (int32_t)(h[8] | h[9] << 8 | h[10] << 16 | (uint32_t)h[11] << 24);
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24) bpp = bm->mono ? 1 : 8;
    unsigned stride = ((unsigned)bm->bw * bpp + 31) / 32 * 4, ncol = bpp > 8 ? 0 : 1u << bpp;
    int top_down = hh < 0;
    int32_t put[11] = { 40, bm->bw, top_down ? -bm->bh : bm->bh, 0, 0, 0, (int32_t)(stride * (unsigned)bm->bh), 0, 0, 0, 0 };
    h[0] = 40; h[1] = h[2] = h[3] = 0;
    for (int i = 1; i < 3; i++) for (int k = 0; k < 4; k++) h[4 * i + k] = (uint8_t)((uint32_t)put[i] >> 8 * k);
    h[12] = 1; h[13] = 0; h[14] = (uint8_t)bpp; h[15] = 0;
    for (int k = 16; k < 40; k++) h[k] = 0;
    for (int k = 0; k < 4; k++) h[20 + k] = (uint8_t)((uint32_t)put[6] >> 8 * k);
    if (!(lpbits >> 16)) { w->cpu.r[R_AX].w = 1; return 18; }
    if (start >= (unsigned)bm->bh) return 18;
    if (lines > (unsigned)bm->bh - start) lines = (unsigned)bm->bh - start;
    uint8_t *tab = ncol ? cpu16_ptr(&w->cpu, (uint16_t)(lpbmi >> 16), (uint16_t)(lpbmi + 40), ncol * 4, 1) : 0;
    if (ncol && !tab) return -1;
    uint8_t *bits = cpu16_ptr(&w->cpu, (uint16_t)(lpbits >> 16), (uint16_t)lpbits, stride * (lines ? lines : 1), 1);
    if (!bits) return -1;
    uint32_t pal[256];
    unsigned np = 0;
    if (bpp == 1) {
        pal[0] = 0; pal[1] = 0xFFFFFF; np = 2;
    } else if (bpp == 4) {                       // 3.1's fixed 16, which programs index by number
        memcpy(pal, VGA16, sizeof VGA16);
        np = 16;
        for (unsigned i = 0; i < np; i++)
            for (int k = 0; k < 4; k++) tab[4 * i + (unsigned)k] = k < 3 ? (uint8_t)(pal[i] >> 8 * k) : 0;
    } else if (ncol) {
        static struct pal_cache pc;              // the task thread's alone
        memset(pc.idx, 0, sizeof pc.idx);
        for (int y = 0; y < bm->bh && np < ncol; y++)
            for (int x = 0; x < bm->bw && np < ncol; x++) {
                uint32_t px = w16_vga_back(bm->px[(size_t)y * bm->bw + x]);
                unsigned k = pal_slot(px);
                if (pc.idx[k] && pc.px[k] == px) continue;
                int i = pal_find(pal, np, px, 1);
                if (i < 0) pal[i = (int)np++] = px;
                pc.px[k] = px;
                pc.idx[k] = (uint16_t)(i + 1);
            }
        for (unsigned i = 0; i < np; i++)
            for (int k = 0; k < 3; k++) tab[4 * i + (unsigned)k] = (uint8_t)(pal[i] >> 8 * k);
        for (unsigned i = np; i < ncol; i++) tab[4 * i] = tab[4 * i + 1] = tab[4 * i + 2] = tab[4 * i + 3] = 0;
    }
    if (bpp == 1) { tab[0] = tab[1] = tab[2] = 0; tab[4] = tab[5] = tab[6] = 0xFF; tab[3] = tab[7] = 0; }
    for (unsigned k = 0; k < lines; k++) {
        int y = top_down ? (int)(start + k) : bm->bh - 1 - (int)(start + k);
        uint8_t *row = bits + (size_t)k * stride;
        memset(row, 0, stride);
        for (int x = 0; x < bm->bw; x++) {
            uint32_t px = w16_vga_back(bm->px[(size_t)y * bm->bw + x]);
            if (bpp == 24) {
                row[3 * x] = (uint8_t)px; row[3 * x + 1] = (uint8_t)(px >> 8); row[3 * x + 2] = (uint8_t)(px >> 16);
                continue;
            }
            unsigned best = 0;
            if (bpp == 1) {
                best = bm->mono ? px != 0 : ((px >> 16 & 0xFF) * 30 + (px >> 8 & 0xFF) * 59 + (px & 0xFF) * 11) >= 12800;
            } else {
                static struct pal_cache near;        // px -> its entry, exact or nearest
                if (k == 0 && x == 0) memset(near.idx, 0, sizeof near.idx);
                unsigned slot = pal_slot(px);
                if (near.idx[slot] && near.px[slot] == px) {
                    best = near.idx[slot] - 1u;
                } else {
                    int i = pal_find(pal, np, px, 0);
                    best = i < 0 ? 0 : (unsigned)i;
                    near.px[slot] = px;
                    near.idx[slot] = (uint16_t)(best + 1);
                }
            }
            if (bpp == 8) row[x] = (uint8_t)best;
            else if (bpp == 4) row[x / 2] |= (uint8_t)(best << (x & 1 ? 0 : 4));
            else row[x / 8] |= (uint8_t)(best << (7 - x % 8));
        }
    }
    w->cpu.r[R_AX].w = (uint16_t)lines;
    return 18;
}

// StretchDIBits(hdc, XDest, YDest, cxDest, cyDest, XSrc, YSrc, cxSrc, cySrc, lpBits, lpbmi, iUsage, dwRop) -> int
// Windows: Draws a rectangle of a device-independent bitmap onto a DC at another size, with a raster
// operation; the scan lines copied.
// w16: The same, for the bitmap formats CreateDIBitmap reads, the nearest pixel taken.
static int api_StretchDIBits(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t hdc = w16_arg16(a);
    int dx = (int16_t)w16_arg16(a), dy = (int16_t)w16_arg16(a), dw = (int16_t)w16_arg16(a), dh = (int16_t)w16_arg16(a);
    int sx = (int16_t)w16_arg16(a), sy = (int16_t)w16_arg16(a), sw = (int16_t)w16_arg16(a), sh = (int16_t)w16_arg16(a);
    uint32_t lpbits = w16_arg32(a), lpbmi = w16_arg32(a);
    uint16_t usage = w16_arg16(a);
    uint32_t rop = w16_arg32(a);
    struct gdi_dib d;
    w->cpu.r[R_AX].w = 0;
    if (!bmi_at(w, lpbmi, usage, &d, hdc)) return -1;
    int bh = d.h < 0 ? -d.h : d.h;
    const uint8_t *bits = dib_bits(w, lpbits, &d, (unsigned)bh);
    if (!bits) return -1;
    struct gdi_target dt;
    struct w16_gdiobj *dc = target(w, hdc, &dt);
    if (dc && dw && dh && sw && sh) {
        int x1 = dev_x(dc, dx + dw), y1 = dev_y(dc, dy + dh);
        dx = dev_x(dc, dx); dy = dev_y(dc, dy);
        int pw = x1 - dx, ph = y1 - dy, aw = pw < 0 ? -pw : pw, ah = ph < 0 ? -ph : ph;
        int ox = pw < 0 ? dx + pw : dx, oy = ph < 0 ? dy + ph : dy;
        int saw = sw < 0 ? -sw : sw, sah = sh < 0 ? -sh : sh;
        uint32_t *tmp = aw && ah && (size_t)aw * (size_t)ah <= (64u << 20) / 4 ? malloc((size_t)aw * (size_t)ah * 4) : 0;
        if (tmp) {
            for (int j = 0; j < ah; j++) {
                int v = sy + (ph < 0 ? ah - 1 - j : j) * sah / ah;          // from the bottom: DIB rows are bottom-up
                int row_i = d.h < 0 ? bh - 1 - v : v;
                for (int i = 0; i < aw; i++) {
                    int u = sx + (pw < 0 ? aw - 1 - i : i) * saw / aw;
                    int in = row_i >= 0 && row_i < bh && u >= 0 && u < d.w;
                    tmp[(size_t)(ah - 1 - j) * aw + i] = in ? gdi_dib_px(&d, bits + (size_t)row_i * d.stride, u) : 0xFFFFFF;
                }
            }
            struct gdi_target tt = { .px = tmp, .w = aw, .h = ah };
            gdi_target_whole(&tt);
            int64_t br = brush_of(w, dc->brush);
            struct gdi_blit b = { .dst = &dt, .src = &tt, .x = ox, .y = oy, .w = aw, .h = ah, .rop = rop,
                                  .brush = br < 0 ? 0xFFFFFF : (uint32_t)br,
                                  .dst_text = w16_colorref_px(dc->text), .dst_bk = w16_colorref_px(dc->bk), .src_bk = 0xFFFFFF };
            uint32_t pbuf[64];
            pattern_of(w, dc, dc->brush, &dt, &b, pbuf);
            gdi_bitblt(&b);
            free(tmp);
            w->cpu.r[R_AX].w = (uint16_t)sah;
        }
    }
    gdi_done(w, dc);
    return 32;
}

// GetBitmapBits(hbmp, cbBuffer, lpvBits) -> LONG
// SetBitmapBits(hbmp, cb, lpvBits) -> LONG
// Windows: Copy a bitmap's pixels out, or in, in the device's own layout; the bytes copied.
// w16: The display's layout: a 1-bit bitmap's rows are 2-byte aligned, top-down, a set bit white; a
// colour bitmap's are a byte a pixel, the index of the nearest of the display's 20 static colours.
// A colour that is not one of them comes back as its nearest.
static int api_BitmapBits(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    int set = ordinal == 106;
    struct w16_gdiobj *bm = obj(w, w16_arg16(a), GDI_BITMAP);
    uint32_t cb = w16_arg32(a), far = w16_arg32(a);
    w->cpu.r[R_AX].w = w->cpu.r[R_DX].w = 0;
    if (!bm) return 10;
    unsigned stride = bm->mono ? ((unsigned)bm->bw + 15) / 16 * 2 : ((unsigned)bm->bw + 1) & ~1u;
    uint32_t total = stride * (uint32_t)bm->bh, n = cb < total ? cb : total;
    if (!n) return 10;
    uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, n, set ? 0 : 1);
    if (!p) return -1;
    for (uint32_t i = 0; i < n; i++) {
        unsigned y = i / stride, xb = i % stride;
        uint32_t *row = bm->px + (size_t)y * (unsigned)bm->bw;
        if (bm->mono) {
            if (set) {
                for (unsigned k = 0; k < 8; k++) if (xb * 8 + k < (unsigned)bm->bw) row[xb * 8 + k] = p[i] >> (7 - k) & 1 ? 0xFFFFFF : 0;
            } else {
                uint8_t v = 0;
                for (unsigned k = 0; k < 8; k++) if (xb * 8 + k < (unsigned)bm->bw && row[xb * 8 + k]) v |= (uint8_t)(0x80 >> k);
                p[i] = v;
            }
        } else if (xb < (unsigned)bm->bw) {
            if (set) row[xb] = dev_px(p[i]);
            else p[i] = (uint8_t)dev_index(row[xb]);
        } else if (!set) {
            p[i] = 0;
        }
    }
    set32(&w->cpu, n);
    return 10;
}

// GetROP2(hdc) -> int
// Windows: The DC's foreground mix mode (R2_*).
// w16: The same.
static int api_GetROP2(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    w->cpu.r[R_AX].w = dc ? (uint16_t)dc->rop2 : 0;
    return 2;
}

// GetBrushOrg(hdc) -> DWORD
// Windows: Where a pattern brush's pattern starts on the DC.
// w16: The same, as SetBrushOrg last said.
static int api_GetBrushOrg(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *dc = obj(w, w16_arg16(a), GDI_DC);
    set32(&w->cpu, dc ? (uint32_t)(uint16_t)dc->brush_oy << 16 | (uint16_t)dc->brush_ox : 0);
    return 2;
}

// ExtFloodFill's state: the target, what may be filled, the paint, and what is done (a bit a pixel).
struct flood {
    struct gdi_target *t;
    uint32_t ref;                 // the border or surface colour, as the target holds colours
    int surface;                  // FLOODFILLSURFACE: fill through `ref`; else up to it
    int64_t br;                   // the brush's pixel, -1 a NULL brush
    const struct gdi_blit *pb;    // its pattern, if it has one
    uint8_t *seen;
    int bw;
};

static size_t flood_bit(const struct flood *f, int x, int y) {
    return (size_t)(y - f->t->y0) * (size_t)f->bw + (size_t)(x - f->t->x0);
}

static int flood_open(const struct flood *f, int x, int y) {
    size_t b = flood_bit(f, x, y);
    if (f->seen[b >> 3] >> (b & 7) & 1) return 0;
    uint32_t v = f->t->px[(size_t)y * f->t->w + x] & 0xFFFFFF;
    return f->surface ? v == f->ref : v != f->ref;
}

static void flood_paint(const struct flood *f, int x, int y) {
    size_t b = flood_bit(f, x, y);
    f->seen[b >> 3] |= (uint8_t)(1u << (b & 7));
    if (f->br < 0) return;
    uint32_t v = f->pb->pat ? f->pb->pat[((y - f->pb->pat_y) & 7) * 8 + ((x - f->pb->pat_x) & 7)] : (uint32_t)f->br;
    f->t->px[(size_t)y * f->t->w + x] = f->t->mono ? gdi_to_mono(v) : v;
}

// ExtFloodFill(hdc, X, Y, crColor, fuFillType) -> BOOL
// Windows: Fills an area with the DC's brush, from a point outward: up to a border colour
// (FLOODFILLBORDER), or through the pixels of a colour (FLOODFILLSURFACE). FALSE when the point is
// the border colour already, or off the DC.
// w16: The same, four-connected, solid and patterned brushes alike, the colour as the display shows it
// -- on a monochrome bitmap, black or white as that bitmap would hold it.
static int api_ExtFloodFill(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint16_t hdc = w16_arg16(a);
    int16_t x = (int16_t)w16_arg16(a), y = (int16_t)w16_arg16(a);
    uint32_t cr = w16_arg32(a);
    uint16_t type = w16_arg16(a);
    struct gdi_target t;
    struct w16_gdiobj *dc = target(w, hdc, &t);
    w->cpu.r[R_AX].w = 0;
    int px = dc ? dev_x(dc, x) + t.ox : 0, py = dc ? dev_y(dc, y) + t.oy : 0;
    if (dc && t.px && px >= t.x0 && py >= t.y0 && px < t.x1 && py < t.y1) {
        struct gdi_blit pb = { 0 };
        uint32_t pbuf[64];
        pattern_of(w, dc, dc->brush, &t, &pb, pbuf);
        uint32_t ref = w16_colorref_px(cr);
        struct flood f = { &t, t.mono ? gdi_to_mono(ref) : ref, type != 0, brush_of(w, dc->brush), &pb, 0,
                           t.x1 - t.x0 };
        f.seen = calloc(((size_t)f.bw * (size_t)(t.y1 - t.y0) + 7) / 8, 1);
        // A SCANLINE fill: a seed is a run's first pixel, so the stack holds runs, not pixels; it grows.
        size_t cap = 64, sp = 0;
        int *stack = malloc(sizeof *stack * 2 * cap);
        if (!f.seen || !stack) {
            fprintf(stderr, "w16: %s: ExtFloodFill: out of memory for a %dx%d fill\n", w->path, f.bw, t.y1 - t.y0);
        } else if (flood_open(&f, px, py)) {
            stack[sp++] = px; stack[sp++] = py;
            while (sp) {
                int sy = stack[--sp], sx = stack[--sp];
                if (!flood_open(&f, sx, sy)) continue;
                int l = sx, r = sx;
                while (l > t.x0 && flood_open(&f, l - 1, sy)) l--;
                while (r + 1 < t.x1 && flood_open(&f, r + 1, sy)) r++;
                for (int i = l; i <= r; i++) flood_paint(&f, i, sy);
                for (int ny = sy - 1; ny <= sy + 1; ny += 2) {
                    if (ny < t.y0 || ny >= t.y1) continue;
                    for (int i = l; i <= r; i++) {
                        if (!flood_open(&f, i, ny) || (i > l && flood_open(&f, i - 1, ny))) continue;   // a run's start
                        if (sp + 2 > 2 * cap) {
                            int *g = realloc(stack, sizeof *stack * 4 * cap);
                            if (!g) { fprintf(stderr, "w16: %s: ExtFloodFill: out of memory\n", w->path); sp = 0; ny = sy + 2; break; }
                            stack = g;
                            cap *= 2;
                        }
                        stack[sp++] = i; stack[sp++] = ny;
                    }
                }
            }
            w->cpu.r[R_AX].w = 1;
        }
        free(f.seen);
        free(stack);
    }
    gdi_done(w, dc);
    return 12;
}

// The rows of a polygon as rectangles: each pixel whose centre is inside, by the fill mode
// (ALTERNATE: an odd number of edges crossed; WINDING: a non-zero winding), as GDI's scan-converted
// regions are; one rectangle per span, coalesced into bands. 0, or -1 out of memory.
static int ceil_int(double v) {
    int i = (int)v;
    return i < v ? i + 1 : i;
}

static int polygon_rgn(struct urgn *g, const int16_t *pt, int n, int winding) {
    g->n = 0;
    if (n < 3) return 0;
    int y0 = pt[1], y1 = pt[1];
    for (int i = 1; i < n; i++) {
        if (pt[2 * i + 1] < y0) y0 = pt[2 * i + 1];
        if (pt[2 * i + 1] > y1) y1 = pt[2 * i + 1];
    }
    struct cross { double x; int dir; } *xs = malloc(sizeof *xs * (size_t)n);
    if (!xs) return -1;
    int ok = 0;
    for (int y = y0; ok == 0 && y < y1; y++) {
        int m = 0;
        double cy = y + 0.5;                     // the row's centre line
        for (int i = 0; i < n; i++) {
            int ax = pt[2 * i], ay = pt[2 * i + 1], bx = pt[2 * ((i + 1) % n)], by = pt[2 * ((i + 1) % n) + 1];
            int lo = ay < by ? ay : by, hi = ay < by ? by : ay;
            if (ay == by || cy < lo || cy >= hi) continue;
            xs[m++] = (struct cross){ ax + (cy - ay) * (bx - ax) / (by - ay), by > ay ? 1 : -1 };
        }
        for (int i = 1; i < m; i++)              // by x
            for (int j = i; j > 0 && xs[j].x < xs[j - 1].x; j--) { struct cross t = xs[j]; xs[j] = xs[j - 1]; xs[j - 1] = t; }
        int wind = 0;
        for (int i = 0; ok == 0 && i + 1 < m; i++) {
            wind += winding ? xs[i].dir : 1;
            if (winding ? wind == 0 : !(wind & 1)) continue;
            // the pixels whose centre x + 0.5 lies in [xa, xb)
            int xa = ceil_int(xs[i].x - 0.5), xb = ceil_int(xs[i + 1].x - 0.5);
            if (xb > xa) ok = urgn_append(g, xa, y, xb - xa, 1);
        }
    }
    free(xs);
    if (ok < 0) { g->n = 0; return -1; }
    urgn_tidy(g);
    return 0;
}

// CreatePolygonRgn(lpPoints, nCount, nPolyFillMode) -> HRGN
// Windows: A region the shape of a polygon, filled by ALTERNATE or WINDING.
// w16: The same.
static int api_CreatePolygonRgn(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    uint32_t far = w16_arg32(a);
    int16_t n = (int16_t)w16_arg16(a);
    int winding = w16_arg16(a) == 2;             // WINDING; else ALTERNATE
    w->cpu.r[R_AX].w = 0;
    if (n <= 0) return 8;
    const uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, (uint32_t)n * 4, 0);
    if (!p) return -1;
    int16_t *pt = malloc(sizeof *pt * 2 * (size_t)n);
    if (!pt) return 8;
    for (int i = 0; i < 2 * n; i++) pt[i] = (int16_t)(p[2 * i] | p[2 * i + 1] << 8);
    if (g_w16_trace) {                           // the points: a region compared with 3.11's needs them
        fprintf(g_w16_trace, "  polygon %s", winding ? "winding" : "alternate");
        for (int i = 0; i < n && i < 16; i++) fprintf(g_w16_trace, " %d,%d", pt[2 * i], pt[2 * i + 1]);
        fprintf(g_w16_trace, n > 16 ? " ...\n" : "\n");
        fflush(g_w16_trace);
    }
    struct w16_gdiobj *o;
    uint16_t h = new_obj(w, GDI_REGION, &o);
    if (o && polygon_rgn(&o->rg, pt, n, winding) < 0) { o->type = GDI_FREE; h = 0; }
    free(pt);
    w->cpu.r[R_AX].w = h;
    return 8;
}

// EnumObjects(hdc, nObjectType, lpObjectFunc, lpData) -> int
// Windows: Calls a function for each pen or brush the DC could use (stock ones and the device's).
// w16: Calls it for none and answers 0.
// Why: Calling back into the program from a call is not built for this one; the program's pens and
// brushes it made itself are unaffected.
// Notice: A program that lists "the device's pens" finds an empty list.
// Whole: The callback, over the stock pens and brushes.
static int api_EnumObjects(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    w16_arg16(a); w16_arg16(a); w16_arg32(a); w16_arg32(a);
    w->cpu.r[R_AX].w = 0;
    return 12;
}

// GetCharABCWidths(hdc, uFirstChar, uLastChar, lpabc) -> BOOL
// Windows: A TrueType font's A (left side bearing), B (black part) and C (right bearing) widths for a
// range of characters; FALSE for any other font.
// w16: FALSE: a character's width is its advance only.
// Why: The font engine reports advances; a glyph's bearings are not measured.
// Notice: A program laying out italic or overhanging text from the three widths falls back to the advance.
// Whole: The three widths of a TrueType face (ttf.h has them).
static int api_GetCharABCWidths(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    w16_arg16(a); w16_arg16(a); w16_arg16(a); w16_arg32(a);
    w->cpu.r[R_AX].w = 0;
    return 10;
}

// GetPaletteEntries(hpal, wStartIndex, wNumEntries, lpPaletteEntries) -> UINT
// Windows: Reads entries of a logical palette; the number copied.
// w16: The same.
static int api_GetPaletteEntries(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *pal = obj(w, w16_arg16(a), GDI_PALETTE);
    unsigned start = w16_arg16(a), n = w16_arg16(a);
    uint32_t far = w16_arg32(a);
    w->cpu.r[R_AX].w = 0;
    if (!pal || !pal->px) return 10;
    if (!(far >> 16)) { w->cpu.r[R_AX].w = (uint16_t)pal->bw; return 10; }
    if (start >= (unsigned)pal->bw) return 10;
    if (n > (unsigned)pal->bw - start) n = (unsigned)pal->bw - start;
    uint8_t *p = cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, n ? n * 4 : 1, 1);
    if (!p) return -1;
    for (unsigned i = 0; i < n; i++) {
        uint32_t c = pal->px[start + i];
        p[4 * i] = (uint8_t)(c >> 16); p[4 * i + 1] = (uint8_t)(c >> 8); p[4 * i + 2] = (uint8_t)c; p[4 * i + 3] = 0;
    }
    w->cpu.r[R_AX].w = (uint16_t)n;
    return 10;
}

// SetPaletteEntries(hpal, wStartIndex, wNumEntries, lpPaletteEntries) -> UINT
// Windows: Changes entries of a logical palette, from PALETTEENTRY records; the number set. The
// screen changes only when the palette is next realized.
// w16: The same: what a DIB_PAL_COLORS table or PALETTEINDEX takes from the palette after this is
// the new colour; nothing already drawn changes, as nothing is realized.
static int api_SetPaletteEntries(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *pal = obj(w, w16_arg16(a), GDI_PALETTE);
    unsigned start = w16_arg16(a), n = w16_arg16(a);
    uint32_t far = w16_arg32(a);
    w->cpu.r[R_AX].w = 0;
    if (!pal || !pal->px || start >= (unsigned)pal->bw) return 10;
    if (n > (unsigned)pal->bw - start) n = (unsigned)pal->bw - start;
    const uint8_t *p = n ? cpu16_ptr(&w->cpu, (uint16_t)(far >> 16), (uint16_t)far, n * 4, 0) : 0;
    if (n && !p) return -1;
    for (unsigned i = 0; i < n; i++)
        pal->px[start + i] = (uint32_t)p[4 * i] << 16 | (uint32_t)p[4 * i + 1] << 8 | p[4 * i + 2];
    w->cpu.r[R_AX].w = (uint16_t)n;
    return 10;
}

// AnimatePalette(hpal, wStartIndex, wNumEntries, lppe) -> void
// Windows: Changes entries of a realized palette at once, on screen too -- palette animation, for
// the entries made PC_RESERVED.
// w16: The entries change as SetPaletteEntries changes them; nothing already drawn does, as w16
// draws in true colour rather than through a hardware palette.
static int api_AnimatePalette(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    int r = api_SetPaletteEntries(w, ordinal, a);
    w->cpu.r[R_AX].w = 0;
    return r;
}

// GetNearestPaletteIndex(hpal, crColor) -> UINT
// Windows: The index of the palette entry nearest a colour.
// w16: The same; 0xFFFF for no palette.
static int api_GetNearestPaletteIndex(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    struct w16_gdiobj *pal = obj(w, w16_arg16(a), GDI_PALETTE);
    uint32_t cr = w16_arg32(a) & 0xFFFFFF;
    unsigned best = 0xFFFF;
    long bd = -1;
    for (int i = 0; pal && pal->px && i < pal->bw; i++) {
        uint32_t c = pal->px[i];
        long dr = (long)(cr & 0xFF) - (long)(c >> 16 & 0xFF), dg = (long)(cr >> 8 & 0xFF) - (long)(c >> 8 & 0xFF);
        long db = (long)(cr >> 16 & 0xFF) - (long)(c & 0xFF), d = dr * dr + dg * dg + db * db;
        if (bd < 0 || d < bd) { bd = d; best = (unsigned)i; }
    }
    w->cpu.r[R_AX].w = (uint16_t)best;
    return 6;
}

// UpdateColors(hdc) -> int
// Windows: Repaints a window's pixels to the colours of a palette just realised, without redrawing.
// w16: Does nothing and answers 0: no palette is ever realised, the pixels keep their colours.
// Why: w16 draws in true colour (RealizePalette says why), so there is nothing to remap.
// Notice: A palette animation or a fade done with UpdateColors shows no change.
// Whole: A hardware palette the pixels are indices into.
static int api_UpdateColors(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    (void)ordinal;
    w16_arg16(a);
    w->cpu.r[R_AX].w = 0;
    return 2;
}

const struct w16_api g_gdi_api[] = {
    { 1, api_SetBkColor },
    { 2, api_SetBkMode },
    { 3, api_SetMapMode },
    { 4, api_SetBkMode },
    { 6, api_SetStretchBltMode },
    { 7, api_SetStretchBltMode },
    { 9, api_SetBkColor },
    { 10, api_SetTextJustification },
    { 11, api_SetWindowOrg },
    { 12, api_SetWindowOrg },
    { 13, api_SetWindowOrg },
    { 14, api_SetWindowOrg },
    { 15, api_OffsetMapOrg },
    { 17, api_OffsetMapOrg },
    { 19, api_LineTo },
    { 20, api_MoveTo },
    { 21, api_ExcludeClipRect },
    { 22, api_IntersectClipRect },
    { 23, api_Arc },
    { 24, api_Ellipse },
    { 26, api_Arc },
    { 27, api_Rectangle },
    { 28, api_RoundRect },
    { 29, api_PatBlt },
    { 30, api_SaveDC },
    { 31, api_SetPixel },
    { 32, api_OffsetClipRgn },
    { 33, api_TextOut },
    { 34, api_BitBlt },
    { 35, api_StretchBlt },
    { 36, api_Polygon },
    { 37, api_Polygon },
    { 38, api_Escape },
    { 39, api_SaveDC },
    { 40, api_FillRgn },
    { 41, api_FillRgn },
    { 42, api_FillRgn },
    { 43, api_FillRgn },
    { 44, api_SelectClipRgn },
    { 45, api_SelectObject },
    { 47, api_CombineRgn },
    { 48, api_CreateBitmap },
    { 49, api_CreateBitmapIndirect },
    { 50, api_CreateBrushIndirect },
    { 51, api_CreateCompatibleBitmap },
    { 52, api_CreateCompatibleDC },
    { 53, api_CreateDC },
    { 56, api_CreateFont },
    { 57, api_CreateFontIndirect },
    { 58, api_CreateHatchBrush },
    { 60, api_CreatePatternBrush },
    { 61, api_CreatePen },
    { 63, api_CreatePolygonRgn },
    { 64, api_CreateRectRgn },
    { 65, api_CreateRectRgnIndirect },
    { 66, api_CreateSolidBrush },
    { 67, api_DPtoLP },
    { 68, api_DeleteDC },
    { 69, api_DeleteDC },
    { 70, api_EnumFonts },
    { 71, api_EnumObjects },
    { 72, api_EqualRgn },
    { 74, api_BitmapBits },
    { 75, api_GetBkColor },
    { 77, api_GetClipBox },
    { 78, api_GetCurrentPosition },
    { 79, api_GetDCOrg },
    { 80, api_GetDeviceCaps },
    { 81, api_GetMapMode },
    { 82, api_GetObject },
    { 83, api_SetPixel },
    { 85, api_GetROP2 },
    { 87, api_GetStockObject },
    { 90, api_GetBkColor },
    { 91, api_GetTextExtent },
    { 92, api_GetTextFace },
    { 93, api_GetTextMetrics },
    { 94, api_GetViewportExt },
    { 95, api_GetViewportExt },
    { 96, api_GetViewportExt },
    { 97, api_GetViewportExt },
    { 99, api_DPtoLP },
    { 100, api_LineDDA },
    { 101, api_OffsetRgn },
    { 103, api_PtVisible },
    { 104, api_RectVisible },
    { 106, api_BitmapBits },
    { 119, api_AddFontResource },
    { 128, api_MulDiv },
    { 134, api_GetRgnBox },
    { 136, api_RemoveFontResource },
    { 148, api_SetBrushOrg },
    { 149, api_GetBrushOrg },
    { 150, api_UnrealizeObject },
    { 153, api_CreateIC },
    { 154, api_GetNearestColor },
    { 156, api_CreateDiscardableBitmap },
    { 160, api_SetMetaFileBits },
    { 161, api_PtInRegion },
    { 162, api_SetBitmapDimension },
    { 163, api_SetBitmapDimension },
    { 172, api_SetRectRgn },
    { 181, api_PtInRegion },
    { 307, api_GetCharABCWidths },
    { 313, api_GetRasterizerCaps },
    { 330, api_EnumFontFamilies },
    { 345, api_SetTextAlign },
    { 346, api_SetTextAlign },
    { 348, api_Arc },
    { 350, api_GetCharWidth },
    { 351, api_ExtTextOut },
    { 360, api_CreatePalette },
    { 363, api_GetPaletteEntries },
    { 364, api_SetPaletteEntries },
    { 366, api_UpdateColors },
    { 367, api_AnimatePalette },
    { 370, api_GetNearestPaletteIndex },
    { 372, api_ExtFloodFill },
    { 375, api_GetSystemPaletteEntries },
    { 439, api_StretchDIBits },
    { 440, api_SetDIBits },
    { 441, api_GetDIBits },
    { 442, api_CreateDIBitmap },
    { 443, api_SetDIBitsToDevice },
    { 450, api_PolyPolygon },
    { 465, api_RectVisible },
    { 466, api_PtInRegion },
    { 470, api_GetCurrentPosition },
    { 471, api_GetTextExtentPoint },
    { 472, api_GetMapPairEx },
    { 473, api_GetMapPairEx },
    { 474, api_GetMapPairEx },
    { 475, api_GetMapPairEx },
    { 476, api_SetMapPairEx },
    { 477, api_SetMapPairEx },
    { 479, api_SetMapPairEx },
    { 480, api_SetMapPairEx },
    { 481, api_SetMapPairEx },
    { 482, api_SetMapPairEx },
    { 483, api_MoveToEx },
};
const unsigned g_gdi_api_n = sizeof g_gdi_api / sizeof g_gdi_api[0];

int w16_gdi(struct w16 *w, unsigned ordinal, struct w16_args *a) {
    int r = w16_meta_record(w, ordinal, a);      // a call on a metafile's DC is recorded instead
    if (r != -2) return r;
    if (ordinal == 69 && a->pos >= 2) w16_meta_forget(w, cpu16_arg(a->c, a->pos - 2));   // DeleteObject
    r = w16_api_call(g_meta_api, g_meta_api_n, w, ordinal, a);
    if (r != -2) return r;
    return w16_api_call(g_gdi_api, sizeof g_gdi_api / sizeof g_gdi_api[0], w, ordinal, a);
}
