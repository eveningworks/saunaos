// uapp's toplevels: what the main window and a dialog window share --
// input routing and painting -- and dialog windows. See ui/uapp_internal.h.
#include "ui/uapp_internal.h"
#include "base/ugrow.h"
#include <stdlib.h>
#include "ui/uui_caret.h"
#include "ui/uui_scrollbar.h"

// The caret this frame drew, told to the compositor when it moved
// (WIN_REQ_CARET_RECT) -- text-input-v3's set_cursor_rectangle.
static void caret_report(struct uapp_top *t, const struct ugfx_surface *s) {
    int r[4] = { 0, 0, 0, 0 };
    if (!uui_caret_frame_end(s, &r[0], &r[1], &r[2], &r[3])) r[0] = r[1] = r[2] = r[3] = 0;
    if (t->caret_sent && !memcmp(r, t->caret, sizeof r)) return;
    if (!wmchan_send(WIN_REQ_CARET_RECT, t->slot, r[0], r[1], WIN_WIDGET_WH(r[2], r[3]), 0)) return;
    memcpy(t->caret, r, sizeof r);
    t->caret_sent = 1;
}

// ONE FRAME'S PAINTING, for either kind of toplevel. ORDER, and it is
// load-bearing: clear, then the APP's own painting, then the widgets, then
// overlays. `ground` is what it clears to. The app paints UNDER its widgets, which makes the failure that
// produced this structurally impossible: an app whose on_draw began by
// clearing the surface -- the natural first line -- wiped everything the
// toolkit had drawn, and UI Demo came up blank with a 35-check suite
// passing it. An app that must paint OVER a widget says so with
// on_draw_over. `a` is the main window's app, for its draw hooks; a
// dialog window has none.
void top_paint(struct uapp_top *t, struct ugfx_surface *s, struct uui_layout *layout,
                      struct uapp *a, struct uapp_window *dlg, uint32_t ground) {
    uui_caret_frame_begin();
    // WHO PAINTS IT ALL ITSELF: an app that says so, and a second window
    // with an on_draw -- unless it has widgets, or a ground to unmix.
    int whole = a ? a->desc->on_draw && (a->desc->flags & (UAPP_OPAQUE | UAPP_SCANOUT))
                  : dlg && dlg->desc.on_draw && !(dlg->desc.flags & UAPP_WIN_ALPHA);
    if (layout || t->router.count || !whole) ugfx_fill(s, ground);
    // The window's own pixels go AFTER that ground and before its widgets,
    // a dialog's as the main window's.
    if (a && a->desc->on_draw) {
        struct uapp_draw d = { s, UTHEME_TEXT, ground };
        a->desc->on_draw(a, &d);
    }
    if (dlg && dlg->desc.on_draw) {
        struct uapp_draw d = { s, UTHEME_TEXT, ground };
        dlg->desc.on_draw(dlg, &d);
    }
    // THE LAYOUT IS PAINTED ONLY WHEN THE ROUTER DOES NOT ALREADY PAINT IT
    // (uui_router_covers_layout()): routing what it lays out drew every widget twice.
    if (layout && !(top_routes(t) && uui_router_covers_layout(&t->router, layout))) uui_layout_draw(s, layout);
    if (top_routes(t)) uui_router_draw(&t->router, s);
    if (a && a->desc->on_draw_over) {
        struct uapp_draw d = { s, UTHEME_TEXT, ground };
        a->desc->on_draw_over(a, &d);
    }
    if (dlg && dlg->desc.on_draw_over) {
        struct uapp_draw d = { s, UTHEME_TEXT, ground };
        dlg->desc.on_draw_over(dlg, &d);
    }
    caret_report(t, s);
}

int no_window(const char *title, const char *why) {
    ulogf("uapp: no window for \"%s\": %s\n", title ? title : "", why);
    return 0;
}

// --- dialog windows: a second toplevel (ui/uapp.h) -------------------
//
// The same per-slot surface machinery a popup uses, with the compositor
// told to give this one chrome instead (WIN_REQ_DIALOG). What is NOT
// shared with the toplevel is the content: its own item array, its own
// router and its own focus ring, because it is a different window --
// a second view of the first one's widgets would be a split view, not
// a dialog.
static struct uapp_window g_dlg0[UAPP_SLOTS_FIXED];
static struct uapp_window **g_dlg_more;   // as uapp_surface.c's: each its own block
static int g_dlg_n = UAPP_SLOTS_FIXED, g_dlg_cap;

struct uapp_window *uapp_dlg_at(int i) {
    return i < UAPP_SLOTS_FIXED ? &g_dlg0[i] : g_dlg_more[i - UAPP_SLOTS_FIXED];
}

int uapp_dlg_grow(int n) {
    while (g_dlg_n < n) {
        int k = g_dlg_n - UAPP_SLOTS_FIXED;
        struct uapp_window *w = calloc(1, sizeof *w);
        if (!w || !UGROW(g_dlg_more, g_dlg_cap, k + 1)) { free(w); return 0; }
        g_dlg_more[k] = w;
        g_dlg_n++;
    }
    return 1;
}

struct uapp_window *dlg_for(uint32_t slot) {
    if (slot == 0 || slot >= (uint32_t)g_nslots) return 0;
    return DLG(slot).top.slot ? &DLG(slot) : 0;
}

int top_part_begin(struct uapp_top *t, struct uapp_surf *s, int may, struct ugfx_clip *r) {
    *r = (struct ugfx_clip){ .active = 1, .x0 = t->part_x0, .y0 = t->part_y0, .x1 = t->part_x1, .y1 = t->part_y1 };
    int part = may && !t->dirty && t->part && r->x1 <= s->w && r->y1 <= s->h &&
               surf_seed_back(s, r->x0, r->y0, r->x1 - r->x0, r->y1 - r->y0);
    if (!part) {
        s->part_w = 0;   // a whole frame's damage is measured
        *r = (struct ugfx_clip){ .x1 = s->w, .y1 = s->h };
    }
    t->dirty = t->part = t->menu = 0;
    return part;
}

// A SEE-THROUGH WINDOW'S FRAME (UAPP_WIN_ALPHA): painted onto black in its own
// buffer and onto white beside it, and the alpha worked out from the two
// (ugfx_unmix()), inside `r` alone. The white one is kept for the next frame, until
// the last such window closes, and shared by them all: one is painted at a time.
static uint32_t *g_white;
static size_t g_white_cap;

static void paint_alpha(struct uapp_window *w, struct uapp_surf *s, int part, const struct ugfx_clip *r) {
    size_t n = (size_t)s->w * (size_t)s->h;
    if (n > g_white_cap) {
        free(g_white);
        g_white = malloc(n * 4);
        g_white_cap = g_white ? n : 0;
    }
    if (!g_white) {
        // NOTHING RATHER THAN BLACK: opaque it would cover what is under it.
        ulogf("uapp: out of memory for a see-through window's frame\n");
        for (int y = r->y0; y < r->y1; y++)
            memset((uint32_t *)s->px[s->back] + (size_t)y * (size_t)s->w + r->x0, 0, (size_t)(r->x1 - r->x0) * 4);
        return;
    }
    // ONE INSTANT for both: what moves, drawn further along in the second,
    // would come out as neither.
    uui_anim_frame_begin(sys_monotonic_ns());
    for (int k = 0; k < 2; k++) {
        struct ugfx_surface on = ugfx_surface_for_pixels(k ? (void *)g_white : s->px[s->back], s->w, s->h);
        if (part) ugfx_set_clip_rect(&on, r->x0, r->y0, r->x1 - r->x0, r->y1 - r->y0);
        top_paint(&w->top, &on, w->desc.layout, 0, w, k ? 0xFFFFFFu : 0);
    }
    uui_anim_frame_end();
    for (int y = r->y0; y < r->y1; y++) {
        size_t at = (size_t)y * (size_t)s->w + (size_t)r->x0;
        uint32_t *px = (uint32_t *)s->px[s->back] + at;
        ugfx_unmix(px, px, g_white + at, (size_t)(r->x1 - r->x0));
    }
}

static void white_release(void) {
    for (int i = 1; i < g_nslots; i++)
        if (DLG(i).top.slot && (DLG(i).desc.flags & UAPP_WIN_ALPHA)) return;
    free(g_white);
    g_white = 0;
    g_white_cap = 0;
}

// The open menu's surfaces drawn and sent, the window under them left as it is.
static void menu_flush(struct uapp_window *w) {
    const struct uui_menubar *m = uui_ctxmenu_menu();
    struct ugfx_surface none = ugfx_surface_for_pixels(0, 0, 0);
    w->top.menu = 0;
    uui_router_draw_extra(&w->top.router, &none);
    // STILL OWED where a level found no buffer free, or the ring was full. Its
    // levels alone: a tooltip of the window's is not drawn here.
    for (int l = 0; l < m->depth; l++) w->top.menu |= !SURF(m->level[l].surf).dirty;
    present_popups((uint32_t)w->top.slot);
    for (int l = 0; l < m->depth; l++) w->top.menu |= SURF(m->level[l].surf).dirty;
}

// Places the content and paints it: flush()'s order for the main window,
// minus the app hooks a dialog has no equivalent of.
void dlg_flush(struct uapp_window *w) {
    if (!w->top.slot) return;
    if (!w->top.dirty && !w->top.part) {
        if (w->top.menu) menu_flush(w);
        return;
    }
    struct uapp_surf *s = &SURF(w->top.slot);
    if (!surf_back(s)) return;   // still owed: drawn once a buffer is back
    struct ugfx_clip r;
    unsigned long long t0 = sys_monotonic_ns();
    int part = top_part_begin(&w->top, s, s->busy_seq[s->front] != 0, &r);
    if (w->desc.layout) uui_layout_run(w->desc.layout, 0, 0, s->w, s->h);
    if (w->desc.log_prefix && layout_log_enabled()) {
        g_log_seen_n = 0;
        if (w->desc.layout) log_items(w->desc.log_prefix, w->desc.layout->items,
                                      w->desc.layout->count);
        if (w->top.router.count) log_items(w->desc.log_prefix, w->top.router.items, w->top.router.count);
        if (w->top.router.extra && (uui_editmenu_is_open() || uui_ctxmenu_is_open())) log_items(w->desc.log_prefix, w->top.router.extra, 1);
        if (w->desc.on_log_layout) w->desc.on_log_layout(w);
    }
    if (part) uui_router_paint_rect(r.x0, r.y0, r.x1, r.y1);
    if (w->desc.flags & UAPP_WIN_ALPHA) {
        paint_alpha(w, s, part, &r);
    } else {
        if (part) ugfx_set_clip_rect(&s->surface, r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0);
        top_paint(&w->top, &s->surface, w->desc.layout, 0, w, UTHEME_PANEL_BG);
        if (part) ugfx_clear_clip_rect(&s->surface);
    }
    if (part) uui_router_paint_rect(0, 0, 0, 0);
    layout_log_flush(1);
    // A DESKLET ONLY: any other window's present may be the answer a resize
    // waits for, equal or not.
    if ((!w->desklet || !surf_unchanged(s)) && !surf_present(s)) w->top.dirty = 1;   // not sent: present()'s rule
    present_popups((uint32_t)w->top.slot);
    paint_stat_add(sys_monotonic_ns() - t0, (unsigned long long)(r.x1 - r.x0) * (unsigned)(r.y1 - r.y0), part);
}

int ids_unique(const struct uui_router *r, const char *who);   // below
int buttons_heard(const struct uui_router *r, int has_on_action, const char *who);

int dlg_create(struct uapp_window *d, int slot, int timeout_ms) {
    struct wmchan_msg m, r;
    memset(&m, 0, sizeof m);
    m.type = WIN_REQ_DIALOG;
    m.window = (uint32_t)slot;
    m.a = SURF(slot).w;
    m.b = SURF(slot).h;
    m.c = WIN_DIALOG_C(d->owner_slot, ((d->desc.flags & UAPP_WIN_MODAL) ? WIN_DIALOG_MODAL : 0) |
                                          (d->desc.shell == 1 ? WIN_DIALOG_SHELL : 0) |
                                          (d->desc.shell == 2 ? WIN_DIALOG_SHELL_CARD : 0) |
                                          (d->desc.shell == 3 ? WIN_DIALOG_SHELL_TOAST : 0) |
                                          (d->desc.shell == 4 ? WIN_DIALOG_SHELL_BAR : 0) |
                                          (d->desc.shell == 5 ? WIN_DIALOG_SHELL_DESK : 0));
    strlcpy(m.text, d->title ? d->title : "Dialog", sizeof m.text);
    return wmchan() && uchan_call(&g_wmchan, &m, sizeof m, &r, sizeof r, timeout_ms) == 0 && r.a >= 0;
}

void dlg_declare(struct uapp_window *d, int slot) {
    const struct uapp_window_desc *desc = &d->desc;
    // The create carried what one message holds; the rest follows.
    if (d->title && strlen(d->title) > WIN_TITLE_LEN - 1)
        wmchan_send_text(WIN_REQ_TITLE, (uint32_t)slot, 0, 0, d->title);
    // ONE hints message: it states every flag, so two would undo each other.
    if ((desc->flags & (UAPP_WIN_NO_DECOR | UAPP_WIN_RESIZABLE | UAPP_WIN_NO_SHADOW)) || desc->on_phys_key) {
        int resizable = (desc->flags & UAPP_WIN_RESIZABLE) != 0;
        wmchan_send(WIN_REQ_HINTS, (uint32_t)slot,
                    ((desc->flags & UAPP_WIN_NO_DECOR) ? WIN_HINT_NO_DECOR : 0) |
                    ((desc->flags & UAPP_WIN_NO_SHADOW) ? WIN_HINT_NO_SHADOW : 0) |
                    (resizable ? WIN_HINT_RESIZABLE : 0) | (desc->on_phys_key ? WIN_HINT_PHYS_KEYS : 0),
                    resizable ? desc->min_w : 0, resizable ? desc->min_h : 0, 0);
    }
    // Before the first frame, so it is never seen where the compositor would have centred it.
    if (desc->flags & UAPP_WIN_PLACED)
        wmchan_send(WIN_REQ_DIALOG_PLACE, (uint32_t)slot, desc->place_x, desc->place_y, 0, 0);
}

struct uapp_window *uapp_window_open(struct uapp *a, const struct uapp_window_desc *desc) {
    if (!a || !desc) return 0;
    if (desc->w <= 0 || desc->h <= 0) { no_window(desc->title, "it names no size"); return 0; }
    if (comp_pid() <= 0) { no_window(desc->title, "no desktop is running"); return 0; }
    // A QUESTION ASKED AS THE DESKTOP WENT is opened on the next one, not
    // lost: the loop has not noticed yet.
    if (!uchan_client_server_alive(&g_wmchan) && !uapp_reattach(a)) return 0;
    int w = desc->w, h = desc->h;
    clamp_to_screen(&w, &h);
    int slot = uapp_slot_free();
    struct uapp_surf *s = slot > 0 ? &SURF(slot) : 0;
    if (!s || !bufs_create(s, w, h)) { no_window(desc->title, "out of memory for its pixels"); return 0; }

    struct uapp_window *d = &DLG(slot);
    free(d->title);
    memset(d, 0, sizeof *d);
    d->desc = *desc;
    text_keep(&d->title, desc->title ? desc->title : "Dialog");
    if (d->desc.min_w <= 0) d->desc.min_w = w;   // no smaller than it opens
    if (d->desc.min_h <= 0) d->desc.min_h = h;
    d->owner_slot = desc->owner ? (uint32_t)desc->owner->top.slot
                  : a->has_top ? a->window : WIN_DIALOG_NO_OWNER;
    if (desc->owner && !desc->owner->top.slot) d->owner_slot = WIN_DIALOG_NO_OWNER;   // closed meanwhile
    if (!dlg_create(d, slot, UAPP_CALL_TIMEOUT_MS)) {
        bufs_release(s);
        d->top.slot = 0;
        no_window(desc->title, "the desktop refused it");
        return 0;
    }

    d->top.slot = slot;
    d->top.ops = &WIN_OPS;
    d->top.focus = desc->focus;
    d->top.hears = desc->on_widget != 0;
    d->top.part_ok = (desc->flags & UAPP_WIN_PARTIAL) != 0;
    d->app = a;
    d->top.cursor = WIN_CURSOR_DEFAULT;
    if (desc->widgets && desc->widget_count > 0) {
        uui_router_init(&d->top.router, desc->widgets, desc->widget_count);
        // Too late to refuse the app, so the window routes nothing.
        if (!ids_unique(&d->top.router, desc->title) ||
            !buttons_heard(&d->top.router, desc->on_action != 0, desc->title))
            d->top.router.count = 0;
    }
    dlg_declare(d, slot);
    if (desc->desklet) uapp_window_desklet(d, desc->desklet);
    d->desc.desklet = 0;   // the caller's, gone once this returns
    d->top.dirty = 1;
    dlg_flush(d);
    return d;
}

void uapp_window_place(struct uapp_window *w, int x, int y) {
    if (!w || !w->top.slot) return;
    w->desc.flags |= UAPP_WIN_PLACED;
    w->desc.place_x = x;
    w->desc.place_y = y;
    wmchan_send(WIN_REQ_DIALOG_PLACE, (uint32_t)w->top.slot, x, y, 0, 0);
}

void uapp_window_desklet(struct uapp_window *w, const struct uapp_desklet *p) {
    if (!w || !w->top.slot || !wmchan()) return;
    w->desklet = 1;
    struct wmchan_msg m;
    memset(&m, 0, sizeof m);
    m.type = WIN_REQ_DESKLET;
    m.window = (uint32_t)w->top.slot;
    m.a = p->x;
    m.b = p->y;
    m.c = (int)p->flags;
    m.card = p->card;
    uchan_send_wait(&g_wmchan, &m, sizeof m, WMCHAN_SEND_WAIT_MS);
}

void uapp_desklet_edit(int on) {
    wmchan_send(WIN_REQ_DESKLET_EDIT, 0, on ? 1 : 0, 0, 0, 0);
}

void uapp_desklet_idle(int adds) {
    wmchan_send(WIN_REQ_DESKLET_IDLE, 0, adds, 0, 0, 0);
}

static void shell_send(struct wmchan_msg *m) {
    if (wmchan()) uchan_send_wait(&g_wmchan, m, sizeof *m, WMCHAN_SEND_WAIT_MS);
}

void uapp_shell_start_ready(struct uapp_window *w, uint32_t serial, const struct win_shell_ground *g) {
    if (!w || !w->top.slot) return;
    struct wmchan_msg m;
    memset(&m, 0, sizeof m);
    m.type = WIN_REQ_SHELL_START;
    m.window = (uint32_t)w->top.slot;
    m.a = WIN_SHELL_READY;
    m.b = (int32_t)serial;
    m.ground = *g;
    shell_send(&m);
    w->top.dirty = 1;   // the frame after it
}

void uapp_shell_start_done(uint32_t serial) {
    wmchan_send(WIN_REQ_SHELL_START, 0, WIN_SHELL_DONE, (int)serial, 0, 0);
}

void uapp_shell_card_ready(struct uapp_window *w, uint32_t serial, int card) {
    if (!w || !w->top.slot) return;
    wmchan_send(WIN_REQ_SHELL_CARD, (uint32_t)w->top.slot, WIN_SHELL_READY, (int)serial, card, 0);
    w->top.dirty = 1;   // the frame after it
}

void uapp_shell_card(int what, uint32_t serial, int card) {
    wmchan_send(WIN_REQ_SHELL_CARD, 0, what, (int)serial, card, 0);
}

void uapp_shell_row(int what, uint32_t app, int name, int x, int y, int w, int h) {
    struct wmchan_msg m;
    memset(&m, 0, sizeof m);
    m.type = WIN_REQ_SHELL_ROW;
    m.a = what;
    m.b = name;
    m.row = (struct win_shell_row){ x, y, w, h, app };
    shell_send(&m);
}

void uapp_shell_toast(struct uapp_window *w, uint32_t id, const int r[5][4]) {
    if (!w || !w->top.slot) return;
    struct wmchan_msg m;
    memset(&m, 0, sizeof m);
    m.type = WIN_REQ_SHELL_TOAST;
    m.window = (uint32_t)w->top.slot;
    m.a = (int32_t)id;
    m.b = (int32_t)(((uint32_t)r[0][0] & 0xFFFFu) | ((uint32_t)r[0][1] << 16));
    m.c = (int32_t)(((uint32_t)r[0][2] & 0xFFFFu) | ((uint32_t)r[0][3] << 16));
    for (int k = 0; k < 4; k++)
        for (int j = 0; j < 4; j++) m.toast.r[k][j] = (uint16_t)r[k + 1][j];
    shell_send(&m);
    if (id) w->top.dirty = 1;   // the frame after it
}

void uapp_shell_act(int what) { wmchan_send(WIN_REQ_SHELL_ACT, 0, what, 0, 0, 0); }
void uapp_shell_notify(int what, uint32_t arg) { wmchan_send(WIN_REQ_SHELL_NOTIFY, 0, what, (int)arg, 0, 0); }
void uapp_shell_win(int what, uint32_t seq) { wmchan_send(WIN_REQ_SHELL_WIN, 0, what, (int)seq, 0, 0); }

void uapp_shell_win_ask(int what, uint32_t b, int c, int x, int y, int w, int h) {
    struct wmchan_msg m;
    memset(&m, 0, sizeof m);
    m.type = WIN_REQ_SHELL_WIN;
    m.a = what;
    m.b = (int32_t)b;
    m.c = c;
    m.rect = (struct win_shell_rect){ x, y, w, h };
    shell_send(&m);
}

void uapp_shell_win_rect(uint32_t seq, int first, int x, int y, int w, int h) {
    uapp_shell_win_ask(WIN_SHELL_WIN_RECTS, seq, first ? WIN_RECT_FIRST : 0, x, y, w, h);
}

void uapp_shell_settings(int what, const char *text) {
    size_t n = strlen(text), at = 0;
    do {
        struct wmchan_msg m;
        memset(&m, 0, sizeof m);
        m.type = WIN_REQ_SHELL_SETTINGS;
        m.a = what;
        strlcpy(m.text, text + at, sizeof m.text);
        at += strlen(m.text);
        m.b = at >= n;
        shell_send(&m);
    } while (at < n);
}

unsigned uapp_window_popup_begin(struct uapp_window *w) {
    unsigned prev = g_popup_parent;
    if (w && w->top.slot) g_popup_parent = (uint32_t)w->top.slot;
    return prev;
}

void uapp_window_popup_end(unsigned prev) { g_popup_parent = prev; }

void uapp_window_move_start(struct uapp_window *w, unsigned edges) {
    if (w && w->top.slot) wmchan_send(WIN_REQ_MOVE_START, (uint32_t)w->top.slot, (int)edges, 0, 0, 0);
}

void uapp_window_close(struct uapp_window *w) {
    if (!w || !w->top.slot) return;
    int slot = w->top.slot;
    wmchan_send(WIN_REQ_DESTROY, (uint32_t)slot, 0, 0, 0, 0);
    bufs_release(&SURF(slot));
    w->top.slot = 0;
    if (w->desc.flags & UAPP_WIN_ALPHA) white_release();
    if (w->app) w->app->top.dirty = 1;   // the owner repaints, now unblocked
}

int   uapp_window_is_open(const struct uapp_window *w) { return w && w->top.slot != 0; }
void  uapp_window_redraw(struct uapp_window *w)  { if (w && w->top.slot) w->top.dirty = 1; }
void  uapp_window_redraw_rect(struct uapp_window *w, int x, int y, int rw, int rh) {
    if (w && w->top.slot) top_redraw_rect(&w->top, x, y, rw, rh);
}
int   uapp_window_suspended(const struct uapp_window *w) { return w && w->suspended; }
void *uapp_window_state(struct uapp_window *w)   { return w ? w->desc.state : 0; }
struct uapp *uapp_window_app(struct uapp_window *w) { return w ? w->app : 0; }
int uapp_window_width(const struct uapp_window *w)  { return w && w->top.slot ? SURF(w->top.slot).w : 0; }
int uapp_window_height(const struct uapp_window *w) { return w && w->top.slot ? SURF(w->top.slot).h : 0; }

void uapp_window_set_title(struct uapp_window *w, const char *title) {
    if (!w || !w->top.slot || !title) return;
    text_keep(&w->title, title);
    wmchan_send_text(WIN_REQ_TITLE, (uint32_t)w->top.slot, 0, 0, title);
}

void uapp_window_set_cursor(struct uapp_window *w, int cursor) {
    if (!w || !w->top.slot || !cursor_valid(cursor)) return;
    if (w->top.cursor == cursor) return;
    w->top.cursor = cursor;
    wmchan_send(WIN_REQ_CURSOR, (uint32_t)w->top.slot, cursor, 0, 0, 0);
}

void uapp_window_set_pointer(struct uapp_window *w, int x, int y) {
    if (w && w->top.slot) wmchan_send(WIN_REQ_SET_POINTER, (uint32_t)w->top.slot, x, y, 0, 0);
}

void uapp_window_lock_pointer(struct uapp_window *w, int on) {
    if (w && w->top.slot) wmchan_send(WIN_REQ_POINTER_LOCK, (uint32_t)w->top.slot, on ? 1 : 0, 0, 0, 0);
}

void uapp_window_activate(struct uapp_window *w) {
    if (w && w->top.slot) wmchan_send(WIN_REQ_ACTIVATE_OWN, (uint32_t)w->top.slot, 0, 0, 0, 0);
}

void uapp_activate(struct uapp *a) {
    if (a && a->window) wmchan_send(WIN_REQ_ACTIVATE_OWN, a->window, 0, 0, 0, 0);
}

void uapp_window_set_fullscreen(struct uapp_window *w, int on) {
    if (!w || !w->top.slot) return;
    on = on ? 1 : 0;
    if (w->fullscreen == on) return;
    w->fullscreen = on;
    wmchan_send(WIN_REQ_FULLSCREEN, (uint32_t)w->top.slot, on, 0, 0, 0);
    // A FIXED window takes the screen's size while fullscreen and must
    // give it back after: it declines every other resize, the compositor's
    // restore included, so it keeps its own size here and goes back to it.
    if (w->desc.flags & UAPP_WIN_RESIZABLE) return;
    struct uapp_surf *s = &SURF(w->top.slot);
    if (on) {
        w->windowed_w = s->w;
        w->windowed_h = s->h;
    } else if (w->windowed_w > 0 && uapp_window_resize(w, w->windowed_w, w->windowed_h)) {
        if (w->desc.on_resize) w->desc.on_resize(w, w->windowed_w, w->windowed_h);
        w->windowed_w = w->windowed_h = 0;
    }
}

int uapp_window_resize(struct uapp_window *w, int rw, int rh) {
    if (!w || !w->top.slot || rw <= 0 || rh <= 0) return 0;
    clamp_to_screen(&rw, &rh);
    struct uapp_surf *s = &SURF(w->top.slot);
    if (s->back >= 0 && !buf_make(s, s->back, rw, rh)) return 0;
    s->w = rw;
    s->h = rh;
    if (s->back >= 0) s->surface = ugfx_surface_for_pixels(s->px[s->back], rw, rh);
    w->top.dirty = 1;
    return 1;
}

// One event, in the dialog's OWN coordinate space -- it is a toplevel,
// so nothing is translated. Its widgets are routed exactly as the
// toplevel's are, a file drag between windows only with UAPP_WIN_FILE_DRAGS;
// what a dialog has no equivalent of (scanout) is simply not offered.
// --- telling the app what a widget did ------------------------------------
//
// A LONE BUTTON'S COMMIT IS A COMMAND: on_action, with the button's code.
// Its press, hover and a press dragged off reach the app not at all -- the
// button drew them. Every other widget's change is on_widget's. One number
// space for both is how Crash Reports' table (id 1) arrived as its Open
// command (1) on every hover. `committed` is the router's word for it: a
// release while armed, or a key the button took.
static const struct uui_button *lone_button(const struct uui_router *r, int id) {
    const struct uui_item *it = uui_router_item(r, id);
    return it && it->ops == &uui_button_ops ? it->widget : 0;
}

// MOTION reaches the app while a button is held (a drag, a thumb), or
// for an item that asked to hear hovers (UUI_TRACK_HOVER).
static int motion_wanted(const struct uui_router *r, int id, unsigned held) {
    if (held) return 1;
    const struct uui_item *it = uui_router_item(r, id);
    return it && (it->flags & UUI_TRACK_HOVER);
}

void tell_app(struct uapp *a, int id, int reason, int committed) {
    const struct uapp_desc *d = a->desc;
    if (!id) return;
    if (uapp_cmd_tell(a, id)) return;   // a menu bar's or toolbar's, to on_command
    const struct uui_button *b = lone_button(&a->top.router, id);
    if (b) { if (committed) uapp_cmd_commit(a, b->code); return; }
    if (d->on_widget) {
        if (reason == UUI_REASON_MOTION) g_drag_rec.told++;   // a drag's cost (uapp_log.c)
        d->on_widget(a, id, reason);
    }
}

static void tell_window(struct uapp_window *w, int id, int reason, int committed) {
    const struct uapp_window_desc *d = &w->desc;
    if (!id) return;
    const struct uui_button *b = lone_button(&w->top.router, id);
    if (b) { if (committed && d->on_action) d->on_action(w, b->code); return; }
    if (d->on_widget) d->on_widget(w, id, reason);
}

// --- one toplevel's input, routed the same way in either kind -------------

static struct uapp *uapp_of(struct uapp_top *t) { return (struct uapp *)t; }
static struct uapp_window *window_of(struct uapp_top *t) { return (struct uapp_window *)t; }

static void app_tell(struct uapp_top *t, int id, int reason, int committed) {
    tell_app(uapp_of(t), id, reason, committed);
}
static void app_key(struct uapp_top *t, int key, unsigned mods) {
    struct uapp *a = uapp_of(t);
    // The accelerators, for a key no focused widget used and the app's own
    // content did not claim (ui/uapp.h).
    if (!t->key_taken && !(a->desc->wants_key && a->desc->wants_key(a, key, mods)) &&
        uapp_cmd_key(a, key, mods))
        return;
    if (a->desc->on_key) a->desc->on_key(a, key, mods);
}
static void win_tell(struct uapp_top *t, int id, int reason, int committed) {
    tell_window(window_of(t), id, reason, committed);
}
static void win_key(struct uapp_top *t, int key, unsigned mods) {
    struct uapp_window *w = window_of(t);
    const struct uui_button *def = w->desc.default_button;
    // NOT AN ENTER A FOCUSED CONTROL USED: a drop-down's Enter opens its
    // list, and must not also answer the dialog.
    if (def && !t->key_taken && (key == '\n' || key == '\r') && !(mods & (KEY_MOD_CTRL | KEY_MOD_ALT))) {
        if (!def->disabled && w->desc.on_action) w->desc.on_action(w, def->code);
        return;
    }
    if (!t->key_taken && key == 0x1B && w->desc.cancel_button) {
        // Looked up, not followed: see the field (ui/uapp.h).
        int id = uui_router_id_of(&t->router, w->desc.cancel_button);
        const struct uui_button *cancel = id ? lone_button(&t->router, id) : 0;
        if (cancel) {
            if (!cancel->disabled && w->desc.on_action) w->desc.on_action(w, cancel->code);
            return;
        }
    }
    if (w->desc.on_key) w->desc.on_key(w, key, mods);
}
const struct uapp_top_ops APP_OPS = { app_tell, app_key };
const struct uapp_top_ops WIN_OPS = { win_tell, win_key };

// --- the shared edit menu (ui/uui_editmenu.h) ----------------------------
//
// THE ROUTER WHOSE `extra` IT HANGS ON, so a second window's router stops
// offering it presses once it has opened somewhere else.
static struct uui_router *g_menu_router;

// Is there anything to route? The app's widgets, or the menu, which an
// app that hand-routes everything (no widgets at all) still gets.
int top_routes(const struct uapp_top *t) {
    return t->router.count || (t->router.extra && (uui_editmenu_is_open() || uui_ctxmenu_is_open()));
}

// Either toolkit menu's router id: both are caught here, never the app's.
static int menu_id(int id) { return id == UUI_EDITMENU_ID || id == UUI_CTXMENU_ID; }

static void top_size(const struct uapp_top *t, int *w, int *h) {
    if (t == &g_app.top) { *w = g_app.w; *h = g_app.h; return; }
    *w = SURF(t->slot).w;
    *h = SURF(t->slot).h;
}

void top_redraw_rect(struct uapp_top *t, int x, int y, int w, int h) {
    int tw, th;
    top_size(t, &tw, &th);
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (w > tw - x) w = tw - x;
    if (h > th - y) h = th - y;
    if (w <= 0 || h <= 0) return;
    if (!t->part) {
        t->part = 1;
        t->part_x0 = x; t->part_y0 = y; t->part_x1 = x + w; t->part_y1 = y + h;
        return;
    }
    if (x < t->part_x0) t->part_x0 = x;
    if (y < t->part_y0) t->part_y0 = y;
    if (x + w > t->part_x1) t->part_x1 = x + w;
    if (y + h > t->part_y1) t->part_y1 = y + h;
}

// THE OPEN MENU CHANGED AND NOTHING ELSE. A window that repaints only what
// changed is not painted for it: the desktop's is the whole screen, twice over.
// Not when a level of it found no surface and is drawn in the window.
static int g_ctx_inline;
static void top_menu_changed(struct uapp_top *t) {
    const struct uui_menubar *m = uui_ctxmenu_menu();
    for (int l = 0; l < m->depth; l++) g_ctx_inline |= !m->level[l].surf;
    if (t != &g_app.top && t->part_ok && !g_ctx_inline && t->router.extra == uui_ctxmenu_item()) t->menu = 1;
    else t->dirty = 1;
    // Closed: the row it was about loses its mark (uui_tree.h's menu_id).
    if (!uui_ctxmenu_is_open() && uui_ctxmenu_owned()) t->dirty = 1;
}

void top_changed(struct uapp_top *t) {
    int x, y, w, h;
    if (t->part_ok && uui_router_changed_rect(&t->router, &x, &y, &w, &h)) top_redraw_rect(t, x, y, w, h);
    else t->dirty = 1;
    if (t->router.dmg_extra) top_menu_changed(t);
}

static void menu_open(struct uapp_top *t, const struct uui_edit_target *tg, int id, int x, int y) {
    if (g_menu_router && g_menu_router != &t->router) g_menu_router->extra = 0;
    g_menu_router = &t->router;
    t->router.extra = uui_editmenu_item();
    int w, h;
    top_size(t, &w, &h);
    uui_editmenu_open(tg, id, x, y, w, h);
    t->dirty = 1;
}

// A widget's own menu (ui/uui_ctxmenu.h), on the same `extra` slot.
// `owner`: the widget it was asked for on, NULL when it is the app's.
static void ctx_open(struct uapp_top *t, const struct uui_ctxmenu_src *src, const void *owner, int id, int x, int y) {
    if (g_menu_router && g_menu_router != &t->router) g_menu_router->extra = 0;
    g_menu_router = &t->router;
    t->router.extra = uui_ctxmenu_item();
    int w, h;
    top_size(t, &w, &h);
    g_ctx_inline = 0;
    uui_ctxmenu_open(src, id, x, y, w, h);
    if (owner) {   // it may mark the row the menu is about
        uui_ctxmenu_set_owner(owner);
        t->dirty = 1;
    }
    top_menu_changed(t);
}

// The menu changed a widget's text: the app hears it as a typed change,
// so a search field filters and a setting field applies as if typed.
static void menu_changed(struct uapp_top *t, int id) {
    t->dirty = 1;
    if (id) t->ops->tell(t, id, UUI_REASON_KEY, 1);
}

// The editable text at (x, y): a routed widget, else one the app draws
// itself but registered with its focus ring. The router's id, or 0.
static int edit_at(struct uapp_top *t, int x, int y, struct uui_edit_target *tg) {
    int id = 0;
    if (uui_router_edit_at(&t->router, x, y, tg, &id)) return id ? id : -1;
    if (!t->focus) return 0;
    for (int i = 0; i < t->focus->count; i++) {
        const struct uui_focusable *f = &t->focus->items[i];
        if (f->ops && f->ops->edit_target && f->ops->edit_target(f->widget, x, y, tg)) {
            id = uui_router_id_of(&t->router, f->widget);
            return id ? id : -1;
        }
    }
    return 0;
}

// A SECONDARY PRESS OVER EDITABLE TEXT IS THE TOOLKIT'S: it focuses the
// field and arms; the RELEASE opens the menu (uui_menubar_open_at()'s
// rule -- a menu opened on the press would be handed that release).
// Returns 1 when taken, and then the app's on_press/on_release do not
// hear it -- QLineEdit accepts its contextMenuEvent the same way, so a
// window's own right-click menu does not open on top of this one.
// The window whose press or release -- either button's -- is being handled:
// where uapp_popup_menu() opens a button's drop-down or an app's
// right-click menu.
static struct uapp_top *g_clicked;
static struct uapp_top *g_armed;
static struct uui_edit_target g_armed_tg;
static int g_armed_id;
// NOT editable text but a widget with a menu of its own: armed the same
// way, opened on the release.
static int g_armed_ctx;
static struct uui_ctxmenu_src g_armed_src;
static const void *g_armed_owner;

int top_secondary(struct uapp_top *t, int x, int y, int up) {
    g_clicked = t;   // a right-click's release opens the app's menu here too
    if (!up) {
        g_armed = 0;
        g_armed_ctx = 0;
        if (uui_editmenu_is_open()) uui_editmenu_close();
        if (uui_ctxmenu_is_open()) { uui_ctxmenu_close(); top_menu_changed(t); }
        int id = edit_at(t, x, y, &g_armed_tg);
        if (!id) {
            int cid = 0;
            g_armed_owner = t->router.count ? uui_router_ctx_at(&t->router, x, y, &g_armed_src, &cid) : 0;
            if (!g_armed_owner) return 0;
            g_armed = t;
            g_armed_ctx = 1;
            g_armed_id = cid;
            return 1;
        }
        if (t->focus && uui_focus_click(t->focus, x, y)) t->dirty = 1;
        g_armed = t;
        g_armed_id = id > 0 ? id : 0;
        return 1;
    }
    if (g_armed != t) return 0;
    g_armed = 0;
    if (g_armed_ctx) {
        g_armed_ctx = 0;
        struct uui_ctxmenu_src src;
        int cid = 0;
        const void *owner = uui_router_ctx_at(&t->router, x, y, &src, &cid);
        if (owner) ctx_open(t, &src, owner, cid, x, y);
        else ctx_open(t, &g_armed_src, g_armed_owner, g_armed_id, x, y);
        return 1;
    }
    // Re-asked at the release: the press may have moved focus, and a
    // widget answers again with the state it is in now.
    struct uui_edit_target tg;
    int id = edit_at(t, x, y, &tg);
    if (id) menu_open(t, &tg, id > 0 ? id : 0, x, y);
    else menu_open(t, &g_armed_tg, g_armed_id, x, y);   // released off it: still the menu it asked for
    return 1;
}

// The Menu key, or Shift+F10: the menu at the FOCUSED field's caret.
static int menu_key(struct uapp_top *t) {
    if (!t->focus || t->focus->current < 0) return 0;
    const struct uui_focusable *f = &t->focus->items[t->focus->current];
    struct uui_edit_target tg;
    if (!f->ops || !f->ops->edit_target ||
        !f->ops->edit_target(f->widget, UUI_NOWHERE, UUI_NOWHERE, &tg))
        return 0;
    menu_open(t, &tg, uui_router_id_of(&t->router, f->widget), tg.x, tg.y);
    return 1;
}

// A CONTROL THAT RECORDS A SHORTCUT (uui_keylist, uui_keycapture) must hear
// the very keys the rules below keep from a widget: Ctrl+1, Ctrl+M, Ctrl+Tab.
// Tab alone still moves the focus.
static int record_key(struct uapp_top *t, int key, unsigned mods) {
    struct uui_focus *f = t->focus;
    if (!(mods & (KEY_MOD_CTRL | KEY_MOD_ALT)) || !f || f->current < 0 || f->current >= f->count) return 0;
    const struct uui_focusable *it = &f->items[f->current];
    if (!it->ops->key || !it->ops->key(it->widget, key, mods)) return 0;
    t->dirty = 1;
    t->ops->tell(t, uui_router_id_of(&t->router, it->widget), UUI_REASON_KEY, 1);
    return 1;
}

// A SHORTCUT SKIPS THE WIDGETS (uui_widget.h): Ctrl+1 goes to the app, and
// a focused field does not type a 1. Then AN OPEN POPUP OUTRANKS the focus
// ring -- it is drawn over everything and is what the user is looking at,
// the keyboard's half of the overlay rule (ui/uui_route.h) -- then the
// ring, then the app, which still hears a key the ring took so it can
// re-read the widget whose value just changed.
void top_key(struct uapp_top *t, const struct win_event *ev) {
    t->key_taken = 0;
    // No widget takes it, and a password field draws differently after it
    // (uui_textbox_caps_lock()).
    if (ev->a == KEY_CAPS_LOCK) t->dirty = 1;
    // The edit menu outranks everything while it is up: it is the
    // grabbing popup the compositor sends keys for.
    if (g_menu_router == &t->router && uui_editmenu_is_open()) {
        int tid = 0;
        int r = uui_editmenu_key(ev->a, &tid);
        if (r) {
            t->dirty = 1;
            if (r == 2) menu_changed(t, tid);
            return;
        }
    }
    if (g_menu_router == &t->router && uui_ctxmenu_is_open()) {
        int tid = 0;
        int r = uui_ctxmenu_key(ev->a, &tid);
        if (r) {
            // A row run may have changed anything; Esc and the arrows, the menu.
            if (r == 1 && (ev->a == 0x1B || uui_ctxmenu_is_open())) top_menu_changed(t);
            else t->dirty = 1;
            if (r == 2 && tid) t->ops->tell(t, tid, UUI_REASON_RELEASE, 1);
            return;
        }
    }
    if ((ev->a == KEY_MENU || (ev->a == KEY_F10 && (ev->mods & KEY_MOD_SHIFT))) && menu_key(t))
        return;
    if (t->ops == &APP_OPS && uapp_of(t)->recording && record_key(t, ev->a, ev->mods)) return;
    if (t->ops == &APP_OPS && uapp_cmd_onebar_key(uapp_of(t), ev->a, ev->mods)) { t->dirty = 1; return; }
    if (uui_key_is_shortcut(ev->a, ev->mods)) { t->ops->key(t, ev->a, ev->mods); return; }
    if (t->router.count) {
        int changed = 0;
        int id = uui_router_overlay_key(&t->router, ev->a, ev->mods, &changed);
        if (changed) t->dirty = 1;
        if (id) { t->ops->tell(t, id, UUI_REASON_KEY, 0); return; }
    }
    // An open menu and F10: after an open popup, before the focused
    // widget (desc.on_command's).
    if (t->ops == &APP_OPS && uapp_cmd_menu_key(uapp_of(t), ev->a, ev->mods)) { t->dirty = 1; return; }
    if (t->focus && uui_focus_key(t->focus, ev->a, ev->mods)) {
        t->dirty = 1;
        t->key_taken = 1;
        // AND THE APP IS TOLD, by the same id a click on that widget
        // reports: a value the keyboard changed is as much a change as a
        // clicked one. Not Tab, which moved focus and changed no value.
        // A LONE BUTTON's commit is its click -- on_action, which needs no
        // on_widget -- and the key that made it is then SPENT: passed on to
        // on_key as well, a dialog answering Enter with its default button
        // answered twice (the button, then the default).
        if (ev->a != '\t' && t->focus->current >= 0) {
            int id = uui_router_id_of(&t->router, t->focus->items[t->focus->current].widget);
            int lone = id && lone_button(&t->router, id) != 0;
            if (t->hears || lone) t->ops->tell(t, id, UUI_REASON_KEY, 1);
            if (lone && (ev->a == '\n' || ev->a == '\r' || ev->a == ' ')) return;
        }
    }
    t->ops->key(t, ev->a, ev->mods);
}

// A PRIMARY press: the widgets first (one takes the pointer grab), then
// keyboard focus follows the click -- but not for a press on a popup,
// which is its owner's: moving focus there closed a dropdown under the
// press choosing its row.

void uapp_popup_menu(const struct uui_ctxmenu_src *src, int target_id, int x, int y) {
    if (g_clicked) ctx_open(g_clicked, src, 0, target_id, x, y);
}

// uapp_context_menu(): the app is the "widget", and its pick is a command.
static unsigned command_flags(void *w, int code) {
    const struct uapp *a = w;
    return a->desc->item_flags ? a->desc->item_flags(code) : 0;
}
static int command_run(void *w, int code) {
    uapp_cmd_commit(w, code);
    return 0;   // no widget changed: nobody is told
}

void uapp_context_menu(struct uapp *a, const struct uui_menu_item *items, int n, int x, int y) {
    if (!a || !items || n <= 0) return;
    struct uui_ctxmenu_src src = { a, items, n, command_flags, command_run };
    ctx_open(&a->top, &src, 0, 0, x, y);
}

int uapp_context_menu_is_open(void) { return uui_ctxmenu_is_open(); }

void top_press(struct uapp_top *t, int x, int y, unsigned kmods) {
    g_clicked = t;
    int changed = 0;
    int id = top_routes(t) ? uui_router_press(&t->router, x, y, kmods, &changed) : 0;
    if (changed) top_changed(t);
    if (menu_id(id)) return;   // a row armed; the release commits
    t->ops->tell(t, id, UUI_REASON_PRESS, 0);
    if (t->focus && !g_press_slot && uui_focus_click(t->focus, x, y)) t->dirty = 1;
}

// With the primary button held this re-hit-tests the press (the GRAB: a
// drag goes to whoever took the press, wherever the cursor is); with none
// it is hover. A hover is not the app's unless it asked (motion_wanted).
void top_motion(struct uapp_top *t, int x, int y, unsigned held, unsigned kmods) {
    if (!top_routes(t)) return;
    int changed = 0;
    int id = uui_router_motion(&t->router, x, y, held, kmods, &changed);
    if (changed) top_changed(t);
    if (menu_id(id)) return;
    if (motion_wanted(&t->router, id, held)) t->ops->tell(t, id, UUI_REASON_MOTION, 0);
}

void top_release(struct uapp_top *t, int x, int y) {
    if (!top_routes(t)) return;
    g_clicked = t;
    int changed = 0;
    int id = uui_router_release(&t->router, x, y, &changed);
    if (changed) top_changed(t);
    if (id == UUI_EDITMENU_ID) {
        int tid = 0;
        if (uui_editmenu_take(&tid)) menu_changed(t, tid);
        t->dirty = 1;
        return;
    }
    if (id == UUI_CTXMENU_ID) {
        // The widget changed itself (a column shown or hidden): the app
        // hears it as that widget's own change, so it can save.
        int tid = 0;
        if (uui_ctxmenu_take(&tid) && tid) t->ops->tell(t, tid, UUI_REASON_RELEASE, 1);
        if (uui_ctxmenu_is_open()) top_menu_changed(t);   // a submenu, an arrow: no row ran
        else t->dirty = 1;
        return;
    }
    t->ops->tell(t, id, UUI_REASON_RELEASE, changed);
}

// The MIDDLE button's press and release, to a widget with a `middle` op
// (ui/uui_route.h). 1 when one took it.
int top_middle(struct uapp_top *t, int x, int y, int up) {
    if (!top_routes(t)) return 0;
    int changed = 0;
    int id = uui_router_middle(&t->router, x, y, up, &changed);
    if (changed) t->dirty = 1;
    if (id && up) t->ops->tell(t, id, UUI_REASON_RELEASE, changed);
    return id != 0;
}

// To the widget UNDER THE CURSOR, not down a fixed chain (ui/uui_route.h).
// The id, or 0 when no widget took it.
int top_wheel(struct uapp_top *t, int notches) {
    if (!top_routes(t)) return 0;
    int changed = 0;
    int id = uui_router_wheel(&t->router, t->mouse_x, t->mouse_y, notches, &changed);
    if (changed) t->dirty = 1;
    if (menu_id(id)) return id;   // the menu ate it: nobody else scrolls
    t->ops->tell(t, id, UUI_REASON_WHEEL, 0);
    return id;
}

// IDS ARE UNIQUE, or the lookup above names the wrong widget. Refused
// loudly at startup rather than misrouted later -- a resource compiler's
// duplicate-id warning, made fatal.
int ids_unique(const struct uui_router *r, const char *who) {
    int dup = uui_router_duplicate_id(r);
    if (!dup) return 1;
    ulogf("uapp: BUG: %s declares widget id %d twice -- refusing to start\n",
          who ? who : "an app", dup);
    return 0;
}

// A LONE BUTTON WITH NOBODY TO HEAR IT is a button that silently does
// nothing -- the shape check_key_routing.py catches for keys, checked
// here because only the running app knows which files linked together.
int buttons_heard(const struct uui_router *r, int has_on_action, const char *who) {
    if (has_on_action || !uui_router_has_ops(r, &uui_button_ops)) return 1;
    ulogf("uapp: BUG: %s declares a button and no on_action -- refusing to start\n",
          who ? who : "an app");
    return 0;
}

// Entering containers (`children`), as uapp_log_layout() does: a dialog
// may sit inside a layout.
static int dialog_open_in(struct uui_item *items, int count) {
    for (int i = 0; i < count; i++) {
        struct uui_item *it = &items[i];
        if (!it->ops) continue;
        if (it->ops == &uui_dialog_ops &&
            uui_dialog_is_open((const struct uui_dialog *)it->widget))
            return 1;
        if (it->ops->children) {
            int n = 0;
            struct uui_item *sub = it->ops->children(it->widget, &n);
            if (sub && dialog_open_in(sub, n)) return 1;
        }
    }
    return 0;
}

int uapp_inwindow_question_open(struct uapp *a) {
    const struct uapp_desc *d = a ? a->desc : 0;
    if (!d) return 0;
    if (d->layout) {
        struct uui_item root = { .ops = &uui_layout_ops, .widget = (void *)d->layout };
        if (dialog_open_in(&root, 1)) return 1;
    }
    return d->widgets && dialog_open_in(d->widgets, d->widget_count);
}

int uapp_question_open(struct uapp *a) {
    for (int i = 1; i < g_nslots; i++)
        if (DLG(i).top.slot && (DLG(i).desc.flags & UAPP_WIN_MODAL)) return 1;
    return uapp_inwindow_question_open(a);
}

void dlg_dispatch(struct uapp_window *w, const struct win_event *ev) {
    const struct uapp_window_desc *d = &w->desc;
    int drags = (d->flags & UAPP_WIN_FILE_DRAGS) != 0;
    int was_dragging = drags && uui_router_drag_active(&w->top.router);
    switch (ev->type) {
    case WIN_EV_PING:
        wmchan_send(WIN_REQ_PONG, (uint32_t)w->top.slot, (int)ev->a, 0, 0, 0);
        return;
    case WIN_EV_CLOSE:
        if (d->on_close) d->on_close(w);
        else uapp_window_close(w);
        return;
    case WIN_EV_KEY:
        if (drags && drag_escaped(w->app, &w->top, ev->a)) return;
        top_key(&w->top, ev);
        return;
    case WIN_EV_KEY_UP:                          // uapp.c's rule: the window's alone
        if (d->on_key_up) d->on_key_up(w, ev->a, ev->mods);
        return;
    case WIN_EV_KEY_PHYS:
        if (d->on_phys_key) d->on_phys_key(w, ev->a, ev->b, ev->mods);
        return;
    case WIN_EV_FOCUS:
        w->focused = ev->a != 0;
        w->top.dirty = 1;   // as the main window's: what it shows of the keyboard may be old
        if (d->on_focus) d->on_focus(w, ev->a != 0);
        return;
    case WIN_EV_SUSPENDED:
        if (w->suspended == (ev->a != 0)) return;
        w->suspended = ev->a != 0;
        if (d->on_suspend) d->on_suspend(w, w->suspended);
        return;
    case WIN_EV_DIALOG_PLACED:
        w->desc.place_x = ev->a;
        w->desc.place_y = ev->b;
        if (d->on_placed) d->on_placed(w, ev->a, ev->b);
        return;
    case WIN_EV_MOUSE_DOWN:
        w->top.mouse_x = ev->a;
        w->top.mouse_y = ev->b;
        if (WIN_MOUSE_BUTTONS(ev->mods) & 0x1) {
            uui_scrollbar_press_begin();   // uapp.c's dispatch() says what these are
            top_press(&w->top, ev->a, ev->b, WIN_MOUSE_MODS(ev->mods));
            if (d->on_press) d->on_press(w, ev->a, ev->b, WIN_MOUSE_BUTTONS(ev->mods));
            if (uui_scrollbar_press_end()) w->top.dirty = 1;
        } else if (WIN_MOUSE_BUTTONS(ev->mods) &&
                 !((WIN_MOUSE_BUTTONS(ev->mods) & 0x2) && top_secondary(&w->top, ev->a, ev->b, 0)) &&
                 !((WIN_MOUSE_BUTTONS(ev->mods) & 0x4) && top_middle(&w->top, ev->a, ev->b, 0)) &&
                 d->on_button) {
            d->on_button(w, ev->a, ev->b, WIN_MOUSE_BUTTONS(ev->mods), 0);
        }
        return;
    case WIN_EV_MOUSE_REL:
        if (d->on_rel_motion) d->on_rel_motion(w, ev->a, ev->b);
        return;
    case WIN_EV_MOUSE_MOVE: {
        // A LEAVE is (-1,-1) with nothing held (toywm's hover): a drag
        // past the left or top edge is a real, negative position.
        if (ev->a == -1 && ev->b == -1 && !WIN_MOUSE_BUTTONS(ev->mods)) {
            top_motion(&w->top, -1, -1, 0, 0);   // what was lit under it goes out
            if (d->on_leave) d->on_leave(w);
            return;
        }
        w->top.mouse_x = ev->a;
        w->top.mouse_y = ev->b;
        if (uui_scrollbar_press_motion(ev->a, ev->b, ev->mods & 0x1)) w->top.dirty = 1;
        if (d->on_motion) d->on_motion(w, ev->a, ev->b, WIN_MOUSE_BUTTONS(ev->mods));
        if (!top_routes(&w->top)) return;
        top_motion(&w->top, ev->a, ev->b, ev->mods & 0x1, WIN_MOUSE_MODS(ev->mods));
        if (drags) drag_moved(w->app, &w->top, was_dragging);
        int want = uui_router_cursor(&w->top.router, ev->a, ev->b);
        if (want != w->top.cursor && want >= 0 && want < WIN_CURSOR_COUNT) {
            w->top.cursor = want;
            wmchan_send(WIN_REQ_CURSOR, (uint32_t)w->top.slot, want, 0, 0, 0);
        }
        return;
    }
    case WIN_EV_MOUSE_UP: {
        w->top.mouse_x = ev->a;
        w->top.mouse_y = ev->b;
        // By WHICH button came up (uapp.c's note_buttons()): the primary's
        // is the widgets' and on_release's, any other the edit menu's or
        // on_button's -- in a chord as much as alone.
        unsigned rel = g_btn_released, now = WIN_MOUSE_BUTTONS(ev->mods);
        unsigned other = rel & ~0x1u;
        if ((other & 0x2) && top_secondary(&w->top, ev->a, ev->b, 1)) other &= ~0x2u;
        if ((other & 0x4) && top_middle(&w->top, ev->a, ev->b, 1)) other &= ~0x4u;
        if (other && d->on_button) d->on_button(w, ev->a, ev->b, now, 1);
        if (rel & 0x1) {
            if (uui_scrollbar_press_over()) w->top.dirty = 1;
            top_release(&w->top, ev->a, ev->b);
            int drop = drags ? drag_released(w->app, &w->top, was_dragging) : 0;
            if (drop && d->on_widget) d->on_widget(w, drop, UUI_REASON_DROP);
            if (d->on_release) d->on_release(w, ev->a, ev->b, now);
        }
        return;
    }
    case WIN_EV_DRAG_OVER:
    case WIN_EV_DRAG_LEAVE:
    case WIN_EV_DROP: {
        int id = drags ? drag_from_outside(w->app, &w->top, ev) : 0;
        if (id && d->on_widget) d->on_widget(w, id, UUI_REASON_DROP);
        return;
    }
    case WIN_EV_WHEEL:
        if (!top_wheel(&w->top, (int)ev->a) && d->on_wheel) d->on_wheel(w, (int)ev->a);
        return;
    case WIN_EV_RESIZE: {
        // uapp_resize()'s answer for a dialog. A fixed one declines by
        // presenting at its own size, which the compositor adopts.
        w->top.dirty = 1;
        if (!(d->flags & UAPP_WIN_RESIZABLE) && !w->fullscreen) return;
        struct uapp_surf *s = &SURF(w->top.slot);
        int mw = d->min_w > 0 ? d->min_w : d->w, mh = d->min_h > 0 ? d->min_h : d->h;
        if (w->fullscreen) mw = mh = 1;          // the screen's size, whatever it opened at
        int rw = ev->a < mw ? mw : ev->a, rh = ev->b < mh ? mh : ev->b;
        clamp_to_screen(&rw, &rh);
        if (s->back >= 0 && !buf_make(s, s->back, rw, rh)) return;
        s->w = rw;
        s->h = rh;
        if (s->back >= 0) s->surface = ugfx_surface_for_pixels(s->px[s->back], rw, rh);
        if (d->on_resize && ((d->flags & UAPP_WIN_RESIZABLE) || w->fullscreen)) d->on_resize(w, rw, rh);
        return;
    }
    default:
        return;
    }
}

