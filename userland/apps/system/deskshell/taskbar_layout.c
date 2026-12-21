// The strip's settings, geometry and layout -- see taskbar.h. Moved from
// toywm's wm_taskbar.c and wm_render.c, a window's windows[] index become its
// row in the published view (winlist.h).
#include "taskbar.h"
#include "tray.h"
#include "winlist.h"
#include "base/uappreg.h"
#include "base/ustartstore.h"
#include "base/usetting.h"
#include "base/ugrow.h"
#include "media/icon_cache.h"
#include "ui/uui_primitives.h"
#include "ui/utheme.h"
#include "win_proto.h"
#include <stdio.h>
#include <string.h>

struct tb_told tb_told;
struct tb_conf tb_conf = { .dark = 1, .start_mode = TB_START_ICON_ONLY, .anim = 1, .shadows = 1 };

// --- the settings ------------------------------------------------------------------

static int is(const char *name, const char *value) {
    char v[24];
    return usetting_get(name, v, sizeof v) && !strcmp(v, value);
}

// EVERY VALUE NAMED, the default included: a value falling through to an
// initialiser that happened to be the default made `text` unreachable once.
int tb_conf_read(void) {
    struct tb_conf c = tb_conf;
    c.icons = is("desktop.taskbar.buttons", "icons");
    c.combine = is("desktop.taskbar.combine", "always") ? TB_COMBINE_ALWAYS
              : is("desktop.taskbar.combine", "never") ? TB_COMBINE_NEVER : TB_COMBINE_FULL;
    c.align_center = is("desktop.taskbar.align", "center");
    c.start_center = is("desktop.start.position", "center");
    c.dark = !is("desktop.taskbar.theme", "light");
    c.start_mode = is("desktop.start.button", "text") ? TB_START_TEXT
                 : is("desktop.start.button", "both") ? TB_START_BOTH : TB_START_ICON_ONLY;
    c.attn_look = is("desktop.taskbar.attention", "stay") ? TB_ATTN_STAY
                : is("desktop.taskbar.attention", "keep") ? TB_ATTN_KEEP
                : is("desktop.taskbar.attention", "off") ? TB_ATTN_OFF : TB_ATTN_FLASH;
    c.attn_colour = is("desktop.taskbar.attention.colour", "accent") ? TB_ATTN_ACCENT
                  : is("desktop.taskbar.attention.colour", "red") ? TB_ATTN_RED : TB_ATTN_AMBER;
    c.anim = !is("desktop.animations", "off");
    c.shadows = !is("desktop.shadows", "off");
    int changed = memcmp(&c, &tb_conf, sizeof c) != 0;
    tb_conf = c;
    return changed;
}

static struct tb_palette g_pal;
static int g_pal_for = -1;      // which theme g_pal holds
static uint32_t g_pal_accent;   // ... and which accent

static uint32_t hex(uint32_t rgb) { return ugfx_rgb((uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb); }

// FILLED AT RUNTIME, as utheme's is: ugfx_rgb() knows the surface's pixel
// format and a static initialiser cannot. toywm's ground is the same values.
const struct tb_palette *tb_palette(void) {
    uint32_t accent = UTHEME_ACCENT;
    if (g_pal_for == tb_conf.dark && g_pal_accent == accent) return &g_pal;
    struct tb_palette *p = &g_pal;
    if (tb_conf.dark) {
        p->bar_rgb = 0x1E1E22; p->edge_rgb = 0x2E2E35;
        p->focus = hex(0x383842);
        p->focus_edge = 0;
        p->text_rgb = 0xE6E6E6; p->dim = hex(0x9C9CA6);
        p->running = hex(0x8A8A94);
        p->accent = ugfx_blend(accent, hex(0xFFFFFF), 77);
    } else {
        p->bar_rgb = 0xECECEC; p->edge_rgb = 0xCDCDD2;
        p->focus = hex(0xFFFFFF);
        p->focus_edge = hex(0xC8C8D0);
        p->text_rgb = 0x141414; p->dim = hex(0x62626A);
        p->running = hex(0x8C8C96);
        p->accent = accent;
    }
    p->bar = hex(p->bar_rgb);
    p->edge = hex(p->edge_rgb);
    p->text = hex(p->text_rgb);
    // Derived, never picked: uui_state_bg() lightens a dark ground and
    // darkens a light one, as every control's hover does.
    p->hover = uui_state_bg(p->bar, UUI_STATE_HOVER);
    g_pal_for = tb_conf.dark;
    g_pal_accent = accent;
    return p;
}

// --- the geometry --------------------------------------------------------------------

int tb_edge(void) { return WIN_BAR_EDGE(tb_told.mods); }
int tb_vertical(void) { return tb_edge() == 2 || tb_edge() == 3; }
int tb_bar_h(void) { return tb_told.bar_h > 0 ? tb_told.bar_h : ugfx_px(48); }
static int insets(void) {
    return WIN_BAR_INSET(tb_told.mods, 0) | WIN_BAR_INSET(tb_told.mods, 1) | WIN_BAR_INSET(tb_told.mods, 2) |
           WIN_BAR_INSET(tb_told.mods, 3);
}
int tb_floating(void) { return insets() != 0; }
// toywm's answer (WIN_STRIP_WIDE): the tray packs by the same width (tray.c).
static int wide_column(void) { return tb_vertical() && (tb_told.strip & WIN_STRIP_WIDE); }
int tb_rows(void) { return !tb_conf.icons && wide_column(); }
// A narrow column has no room for a label: its buttons are icons, whatever the setting.
int tb_icons_only(void) { return tb_conf.icons || (tb_vertical() && !tb_rows()); }

int tb_along(int x, int y) { return tb_vertical() ? y : x; }

void tb_slice(int pos, int len, int *x, int *y, int *w, int *h) {
    if (tb_vertical()) { *x = 0; *y = pos; *w = tb_told.w; *h = len; }
    else               { *x = pos; *y = 0; *w = len; *h = tb_told.h; }
}

void tb_geom(struct tb_geom *g) {
    int vert = tb_vertical();
    g->px = WIN_BAR_INSET(tb_told.mods, 0);
    g->py = WIN_BAR_INSET(tb_told.mods, 1);
    g->pw = tb_told.w - g->px - WIN_BAR_INSET(tb_told.mods, 2);
    g->ph = tb_told.h - g->py - WIN_BAR_INSET(tb_told.mods, 3);
    // Plasma's proportion -- half the line height -- the radius this
    // desktop's windows already use.
    g->radius = tb_floating() ? ugfx_char_h() / 2 : 0;
    int across = vert ? g->pw : g->ph;
    if (g->radius > across / 2) g->radius = across / 2;
    int bar_h = tb_bar_h();
    int inset = bar_h / 12;             // 4 at the 48px default
    if (inset < 2) inset = 2;
    // A row's buttons are as long along a column as they are thick across a
    // row; the column's width is its own.
    g->btn_h = g->btn_w = bar_h - 2 * inset;
    if (vert) g->btn_w = g->pw - 2 * inset;
    g->btn_y = g->py + (g->ph - g->btn_h) / 2;
    g->btn_x = g->px + (g->pw - g->btn_w) / 2;
    // Nested corners stay concentric: the panel's radius less the inset.
    g->btn_r = g->radius > inset ? g->radius - inset : 4;
}

// The icon square inside a button: from the BAR, not the band -- a floating
// panel's gap is not room for a bigger icon. Half of it beside a label (24 at
// 48, Windows 11's size); two thirds when the icon IS the button.
int tb_icon_size(void) {
    int s = tb_icons_only() ? tb_bar_h() * 2 / 3 : tb_bar_h() / 2;
    if (s > TB_ICON_MAX) s = TB_ICON_MAX;
    if (tb_vertical()) {   // ... and by a column narrower than the row is tall
        struct tb_geom g;
        tb_geom(&g);
        if (s > g.btn_w - 4) s = g.btn_w - 4;
    }
    return s < 8 ? 0 : s;
}

int tb_pill_h(void) {
    int t = tb_bar_h() / 16;
    return t < 2 ? 2 : t;
}

void tb_button_box(const struct tb_button *b, int pos, int *x, int *y, int *w, int *h) {
    struct tb_geom g;
    tb_geom(&g);
    if (tb_vertical()) { *x = g.btn_x; *y = pos; *w = g.btn_w; *h = b->w; }
    else               { *x = pos; *y = g.btn_y; *w = b->w; *h = g.btn_h; }
}

// --- the Start button -----------------------------------------------------------------
//
// ONE ANSWER FOR THE MARK: the width, the drawing and the report all ask
// start_mark(), so a width that says "icon" cannot meet a drawing that says
// "text" (the artwork missing from the disk). NULL: draw the word.
static int start_icon_size(void) {
    // A narrow column has no room for the word, so it keeps the mark.
    if (tb_conf.start_mode == TB_START_TEXT && (!tb_vertical() || tb_rows())) return 0;
    return tb_icon_size();
}

static const struct uimg *start_mark(int *out_size) {
    int size = start_icon_size();
    if (size <= 0) return 0;
    const struct uimg *ico = icon_get(TB_START_ICON, size);
    if (!ico) return 0;
    *out_size = size;
    return ico;
}

// Measured, not multiplied: a proportional face's word is not its cells.
static int start_btn_w(void) {
    struct tb_geom g;
    tb_geom(&g);
    // On a column, a row's length, as every button there has.
    if (tb_vertical()) return g.btn_h;
    int size = 0;
    const struct uimg *ico = start_mark(&size);
    int label_w = ugfx_text_width(TB_START_LABEL);
    if (!ico) return label_w + 2 * TB_PAD;
    // A SQUARE, near enough -- as tall as the strip's buttons, so an
    // icon-only Start reads as a button rather than as a picture.
    if (tb_conf.start_mode == TB_START_ICON_ONLY) return size + 16 > g.btn_h ? size + 16 : g.btn_h;
    return TB_PAD + size + TB_ICON_GAP + label_w + TB_PAD;
}

static int g_start_x;   // its place along, which a centred Start derives from the buttons

void tb_start_box(int *x, int *y, int *w, int *h) {
    struct tb_geom g;
    tb_geom(&g);
    if (tb_vertical()) { *x = g.btn_x; *y = g_start_x; *w = g.btn_w; *h = start_btn_w(); }
    else               { *x = g_start_x; *y = g.btn_y; *w = start_btn_w(); *h = g.btn_h; }
}

// The screen's corner is the Start button whenever nothing sits between
// them -- Windows' rule since 95.
void tb_start_hit(int *x, int *y, int *w, int *h) {
    int sx, sy, sw, sh;
    tb_start_box(&sx, &sy, &sw, &sh);
    struct tb_geom g;
    tb_geom(&g);
    int vert = tb_vertical();
    int pos = vert ? sy : sx, len = vert ? sh : sw;
    if (pos <= (vert ? g.py : g.px) + 4) { len += pos; pos = 0; }
    tb_slice(pos, len, x, y, w, h);
}

// CENTRED when it is alone in the button, left-aligned when a word follows
// it; in the rows layout in line with the buttons' icons below it.
const struct uimg *tb_start_icon(int *out_x, int *out_y, int *out_size) {
    int size = 0;
    const struct uimg *ico = start_mark(&size);
    if (!ico) return 0;
    int x, y, w, h;
    tb_start_box(&x, &y, &w, &h);
    *out_x = tb_rows() ? x + TB_PAD
           : (tb_conf.start_mode == TB_START_ICON_ONLY || tb_vertical()) ? x + (w - size) / 2 : x + TB_PAD;
    *out_y = y + (h - size) / 2;
    *out_size = size;
    return ico;
}

// --- the rows -------------------------------------------------------------------------

static const struct win_view_row *row(int i) { return &winlist()->r[i]; }
static int nrows(void) { return winlist()->count; }
static int same_app(int a, int b) { return row(a)->group == row(b)->group; }

int tb_row_of(uint32_t seq) {
    for (int i = 0; seq && i < nrows(); i++)
        if (row(i)->open_seq == seq) return i;
    return -1;
}

// The entry a window belongs to, by key (wm_app_key()): the same program and
// sub-app first, else the program's own entry -- toywm's wm_window_entry().
static const struct gui_app *entry_by_key(const char *key) {
    if (!key[0]) return 0;
    for (int i = 0; i < gui_app_registry_count; i++)
        if (gui_app_registry[i].key && !strcmp(gui_app_registry[i].key, key)) return &gui_app_registry[i];
    const char *colon = strchr(key, ':');
    if (!colon || key[0] != '/') return 0;
    size_t n = (size_t)(colon - key);
    for (int i = 0; i < gui_app_registry_count; i++) {
        const char *k = gui_app_registry[i].key;
        if (k && strlen(k) == n && !strncmp(k, key, n)) return &gui_app_registry[i];
    }
    return 0;
}

const struct gui_app *tb_entry_of(int r) {
    if (r < 0 || r >= nrows()) return 0;
    return entry_by_key(row(r)->app_key[0] ? row(r)->app_key : row(r)->app_id);
}

// The group's member in front: the highest in the stack.
static int group_front(int i) {
    int front = i;
    for (int j = 0; j < nrows(); j++)
        if (same_app(i, j) && row(j)->z > row(front)->z) front = j;
    return front;
}

static int group_size(int i) {
    int n = 0;
    for (int j = 0; j < nrows(); j++) n += same_app(i, j);
    return n;
}

// Row i starts a group iff no row of its app comes before it -- the rows are
// in the strip's order, so a group sits where its first window does.
static int starts_group(int i) {
    for (int j = 0; j < i; j++)
        if (same_app(i, j)) return 0;
    return 1;
}

static int group_count(void) {
    int n = 0;
    for (int i = 0; i < nrows(); i++) n += starts_group(i);
    return n;
}

// The narrowest a window button gets before grouping takes over: three
// characters and the padding. An icon-only button never shrinks.
static int btn_floor(void) { return 3 * ugfx_char_w() + 2 * TB_PAD; }

// A button's natural width: the label's characters, the padding AND the icon
// column -- make_label() takes that column off the width it is handed.
static int win_btn_w(void) {
    int icon = tb_icon_size();
    // A REPRESENTATIVE glyph, not the widest: a budget for a title not yet seen.
    int per = ugfx_char_advance('n');
    if (per <= 0) per = ugfx_char_w();
    return TB_LABEL_MAX_CHARS * per + 2 * TB_PAD + (icon ? icon + TB_ICON_GAP : 0);
}

// n buttons and the gaps between them in `avail`; never wider than natural.
static int fit_width(int avail, int n, int natural) {
    if (n <= 0) return natural;
    int w = (avail + TB_GAP) / n - TB_GAP;
    return w > natural ? natural : w;
}

// As much of `src` as fits a button `w` wide, then " (N)" for a group. 1 when
// the name was cut short -- it then ends in "..". MEASURED, NOT COUNTED IN
// CELLS: a proportional face cut "Terminal" to "Termina" by cells.
static int make_label(char *dst, int cap, const char *src, int w, int count) {
    int avail = w - 2 * TB_PAD;
    if (avail < 0) avail = 0;
    char suffix[8];
    int sn = 0;
    if (count > 99) sn = snprintf(suffix, sizeof suffix, " (99+)");
    else if (count > 1) sn = snprintf(suffix, sizeof suffix, " (%d)", count);
    suffix[sn] = 0;
    int sufw = sn ? ugfx_text_width(suffix) : 0;
    int nameavail = avail - sufw;
    if (nameavail < 0) nameavail = 0;
    int elided = ugfx_text_elide(dst, cap - sn, src, nameavail);
    int n = (int)strlen(dst);
    for (int k = 0; k < sn && n < cap - 1; k++) dst[n++] = suffix[k];
    dst[n] = 0;
    return elided;
}

// Which of two windows' progress states a shared button shows: an error
// outranks a pause, a pause a plain fraction. BUSY shows only alone.
static int progress_rank(int st) {
    switch (st) {
    case WIN_PROGRESS_ERROR:  return 3;
    case WIN_PROGRESS_PAUSED: return 2;
    case WIN_PROGRESS_NORMAL: return 1;
    default:                  return 0;
    }
}

static void badge_text(int n, char *num, int cap) {
    if (cap < 3) { if (cap > 0) num[0] = 0; return; }
    if (n > 9) { num[0] = '9'; num[1] = '+'; num[2] = 0; }
    else { num[0] = (char)('0' + n); num[1] = 0; }
}

// A badge's capsule around `num`, in the caption face it is drawn in.
static void badge_size(const char *num, int *bw, int *bh) {
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_caption());
    int th = ugfx_char_h(), tw = ugfx_text_width(num);
    ugfx_set_font(was);
    *bh = th + 2;
    *bw = tw + 6 < *bh ? *bh : tw + 6;
}

static int pin_size(void) { return ugfx_char_h(); }

// The label and icon for a button standing for `members` windows from row
// `first`, `w` long along the strip. `label_w` is the box the label is fitted
// to -- `w` on a row, the column's width in the rows layout -- and 0 for an
// icon-only button, whose label is kept whole for the tooltip and the report.
static void fill_button(struct tb_button *b, int starter, int first, int members, int x, int w, int label_w) {
    memset(b, 0, sizeof *b);
    b->key = row(starter)->open_seq;
    b->x = x;
    b->w = w;
    b->first = first;
    b->count = members;
    // A GROUPED button is named after the APPLICATION, an ungrouped one after
    // its window: the registry's name, else the bare app id.
    const struct gui_app *e = tb_entry_of(first);
    const char *name = row(first)->title;
    if (members > 1 && row(first)->app_id[0]) name = e && e->name ? e->name : row(first)->app_id;
    b->icon = e ? e->icon_name : 0;
    b->progress = WIN_PROGRESS_NONE;
    int fractions = 0, busy = 0;
    long sum = 0;
    for (int j = 0; j < nrows(); j++) {
        if (!(j == first || (members > 1 && same_app(first, j)))) continue;
        const struct win_view_row *r = row(j);
        if (r->flags & WIN_VIEW_ABOVE) b->above = 1;
        if (r->flags & WIN_VIEW_ATTENTION) {
            b->attention = 1;
            if (r->attention_ns > b->attention_ns) b->attention_ns = r->attention_ns;
        }
        b->app_badge += r->badge;
        if (r->progress == WIN_PROGRESS_BUSY) busy = 1;
        else if (r->progress != WIN_PROGRESS_NONE) {
            fractions++;
            sum += r->permille;
            if (progress_rank(r->progress) > progress_rank(b->progress)) b->progress = r->progress;
        }
    }
    if (fractions) b->permille = (int)(sum / fractions);
    else if (busy) b->progress = WIN_PROGRESS_BUSY;
    if (!label_w) {
        snprintf(b->label, sizeof b->label, "%s", name);
        return;
    }
    // The label gets what the ICON, the pin and an app's count do not take.
    label_w -= (b->icon ? tb_icon_size() + TB_ICON_GAP : 0) + (b->above ? pin_size() + TB_ICON_GAP : 0);
    if (b->app_badge > 0) {
        char num[4];
        int bw, bh;
        badge_text(b->app_badge, num, sizeof num);
        badge_size(num, &bw, &bh);
        label_w -= bw + TB_ICON_GAP;
    }
    b->elided = make_label(b->label, (int)sizeof b->label, name, label_w, members);
}

// --- the pins ---------------------------------------------------------------------------
//
// THE PINNED APPS LEAD THE STRIP, in their own order (ustartstore.h's `taskbar`
// list), and a running one's windows stand IN its place -- Windows 11's.
static const struct gui_app **g_pin_app;
static int g_pin_cap, g_npins;
static int *g_pin_of, g_pin_of_cap;
static int *g_pin_running, g_pin_running_cap;

static const struct gui_app *app_by_id(const char *id) {
    for (int i = 0; i < gui_app_registry_count; i++)
        if (gui_app_registry[i].app_id && !strcmp(gui_app_registry[i].app_id, id)) return &gui_app_registry[i];
    return 0;
}

static void resolve_pins(void) {
    g_npins = 0;
    int n = start_store_tb_count();
    if (!UGROW(g_pin_app, g_pin_cap, n + 1) || !UGROW(g_pin_running, g_pin_running_cap, n + 1) ||
        !UGROW(g_pin_of, g_pin_of_cap, nrows() + 1))
        return;
    for (int k = 0; k < n; k++) {
        const struct gui_app *a = app_by_id(start_store_tb_at(k));
        if (a) { g_pin_app[g_npins] = a; g_pin_running[g_npins] = 0; g_npins++; }
    }
    for (int i = 0; i < nrows(); i++) {
        g_pin_of[i] = -1;
        const struct gui_app *e = tb_entry_of(i);
        for (int k = 0; e && k < g_npins; k++)
            if (g_pin_app[k] == e) { g_pin_of[i] = k; g_pin_running[k] = 1; break; }
    }
}

// A pin's own key: stable while the app is pinned, never an open_seq.
static uint32_t pin_key(const struct gui_app *a) { return 0xF0000000u | (uint32_t)(a - gui_app_registry); }

static void fill_pin(struct tb_button *b, const struct gui_app *a, int x, int w, int label_w) {
    memset(b, 0, sizeof *b);
    b->key = pin_key(a);
    b->x = x;
    b->w = w;
    b->first = -1;
    b->icon = a->icon_name;
    b->pin_app = a;
    b->pinned = 1;
    const char *name = a->name ? a->name : "";
    if (!label_w) { snprintf(b->label, sizeof b->label, "%s", name); return; }
    label_w -= b->icon ? tb_icon_size() + TB_ICON_GAP : 0;
    b->elided = make_label(b->label, (int)sizeof b->label, name, label_w, 1);
}

// --- the overflow --------------------------------------------------------------------------

static uint32_t *g_hidden_seq;
static int g_hidden_cap, g_hidden_n, g_hidden;
static int g_ovf_x, g_ovf_w;

int tb_hidden(const uint32_t **seqs) {
    if (seqs) *seqs = g_hidden_seq;
    return g_hidden_n;
}

int tb_overflow(int *x, int *w) {
    if (!g_ovf_w || !g_hidden) return 0;
    if (x) *x = g_ovf_x;
    if (w) *w = g_ovf_w;
    return g_hidden;
}

void tb_overflow_label(char *buf, int cap, int hidden) { snprintf(buf, (size_t)cap, hidden > 99 ? "99+" : "%d", hidden); }

// One width in both button styles: font-derived, holding the widest label ("99+").
void tb_overflow_metrics(struct tb_ovf_metrics *m) {
    int ch = ugfx_char_h();
    m->k = ch * 7 / 20;
    m->v = ch / 5;
    m->gap = ch / 4;
    m->pad = ugfx_char_w();
    char widest[8];
    tb_overflow_label(widest, (int)sizeof widest, 100);
    m->w = 2 * m->pad + 2 * m->k + m->gap + ugfx_text_width(widest);
}

// The windows behind the overflow button in STRIP order: a hidden button's
// window, or a hidden group's every member (the rows are in rank order).
static void note_hidden(int starter, int grouped) {
    for (int j = starter; j < nrows(); j++) {
        if (j != starter && !(grouped && same_app(j, starter))) continue;
        if (g_hidden_n < g_hidden_cap) g_hidden_seq[g_hidden_n++] = row(j)->open_seq;
    }
}

// --- the layout -----------------------------------------------------------------------------

int tb_layout(struct tb_button **bp, int *capp) {
    g_hidden = 0;
    g_hidden_n = 0;
    g_ovf_w = 0;
    int nr = nrows();
    if (!UGROW(g_hidden_seq, g_hidden_cap, nr + 1)) g_hidden_cap = 0;
    int need = (nr > 0 ? nr : 1) + start_store_tb_count();
    UGROW(*bp, *capp, need);   // short of memory, lays out into what it has: the rest overflow
    struct tb_button *out = *bp;
    int max = *capp;
    struct tb_geom g;
    tb_geom(&g);
    int icons = tb_icons_only();
    // ALONG THE STRIP from here on: x on a row, y on a column.
    int vert = tb_vertical();
    int mid = (vert ? tb_told.h : tb_told.w) / 2;
    int sw = start_btn_w();
    int lo = (vert ? g.py : g.px) + 4, hi = tray_left() - 8;
    int with_group = tb_conf.start_center;
    // Start is placed first and takes its room out of the strip; the buttons
    // are sized for what is left, then placed by alignment. A centred Start
    // leads the centred group (Windows 11).
    if (!with_group) {
        g_start_x = lo;
        lo += sw + TB_GAP;
    } else {
        g_start_x = mid - sw / 2;   // alone until there are buttons
    }
    int avail = hi - lo - (with_group ? sw + TB_GAP : 0);

    int listed = nr;
    resolve_pins();
    int npo = 0;   // pins with no window: each an icon-wide button of its own
    for (int k = 0; k < g_npins; k++) npo += !g_pin_running[k];
    if (!out || max <= 0 || (listed <= 0 && npo <= 0) || avail <= 0) { g_hidden = listed; return 0; }
    // An icon button: the icon and a margin on a row, a row's height on a
    // column -- which is every button's length in the rows layout.
    int rows = tb_rows();
    int icon_len = vert ? g.btn_h : g.btn_h + 8;
    int pw = icon_len;   // a pin is its icon, as an icon button is
    int label_box = rows ? g.btn_w : 0;
    if (npo > max) npo = max;
    int pins_w = npo * (pw + TB_GAP);
    avail -= pins_w;
    if (avail < 0) avail = 0;

    // THE WIDTH, and whether to group. `full`: labelled buttons shrink first
    // and group only if shrinking is not enough; `always` groups from the
    // first window, `never` not at all. An icon button never shrinks.
    int grouped = tb_conf.combine == TB_COMBINE_ALWAYS;
    int may_group = tb_conf.combine == TB_COMBINE_FULL;
    int n = grouped ? group_count() : listed, w;
    if (icons || rows) {
        // A ROW never shrinks either: pressure groups, then overflows.
        w = icon_len;
        if (may_group && n * (w + TB_GAP) - TB_GAP > avail) { n = group_count(); grouped = 1; }
    } else {
        int natural = win_btn_w(), floor_w = btn_floor();
        w = fit_width(avail, n, natural);
        if (w < floor_w && may_group) {
            n = group_count();
            grouped = 1;
            w = fit_width(avail, n, natural);
        }
        if (w < floor_w) w = floor_w;   // past this, the overflow button
        // A GROUPED button may be wider than a plain one: its label carries a
        // count as well as a name.
        if (grouped) {
            int icon = tb_icon_size();
            int cap = natural + ugfx_text_width(" (99+)") + (icon ? icon + TB_ICON_GAP : 0);
            int wide = fit_width(avail, n, cap);
            if (wide > w) w = wide;
        }
    }
    // THE OVERFLOW BUTTON takes its room only when something will not fit,
    // the buttons giving way to it down to none -- every window keeps a handle.
    int fit = (avail + TB_GAP) / (w + TB_GAP);
    if (fit > max - npo) fit = max - npo;
    int ovf = 0;
    if (n > fit) {
        struct tb_ovf_metrics om;
        tb_overflow_metrics(&om);
        if (avail >= om.w) {
            ovf = om.w;
            fit = (avail - ovf) / (w + TB_GAP);
            if (fit > max - npo) fit = max - npo;
            if (fit < 0) fit = 0;
        }
    }
    if (n > fit) n = fit;

    // THE PLACE. A centred group is centred on the SCREEN, as Windows' is,
    // and pushed aside only by what it would otherwise overlap.
    int rowlen = n > 0 ? n * (w + TB_GAP) - TB_GAP : 0;
    if (npo) rowlen += pins_w - (n > 0 ? 0 : TB_GAP);
    if (ovf) rowlen += (n > 0 || npo ? TB_GAP : 0) + ovf;
    int group = rowlen + (with_group ? sw + (rowlen > 0 ? TB_GAP : 0) : 0);
    int x = lo;
    if (tb_conf.align_center || with_group) {
        x = mid - group / 2;
        if (x + group > hi) x = hi - group;
        if (x < lo) x = lo;
    }
    if (with_group) {
        g_start_x = x;
        x += sw + TB_GAP;
    }

    // THE ROW: each pin in its order -- its windows' buttons if it runs, else
    // the pin itself -- then every other window in rank order.
    int count = 0, wins = 0, cx = x;
    for (int k = 0; k < g_npins; k++) {
        if (!g_pin_running[k]) {
            if (count < max) {
                fill_pin(&out[count++], g_pin_app[k], cx, pw, label_box);
                cx += pw + TB_GAP;
            }
            continue;
        }
        for (int i = 0; i < nr; i++) {
            if (g_pin_of[i] != k || (grouped && !starts_group(i))) continue;
            int members = grouped ? group_size(i) : 1;
            if (wins >= n || count >= max) { g_hidden += members; note_hidden(i, grouped); continue; }
            fill_button(&out[count], i, grouped ? group_front(i) : i, members, cx, w, icons ? 0 : rows ? label_box : w);
            out[count].pinned = 1;
            count++; wins++;
            cx += w + TB_GAP;
        }
    }
    for (int i = 0; i < nr; i++) {
        if (g_npins && g_pin_of[i] >= 0) continue;
        if (grouped && !starts_group(i)) continue;
        int members = grouped ? group_size(i) : 1;
        if (wins >= n || count >= max) { g_hidden += members; note_hidden(i, grouped); continue; }
        fill_button(&out[count], i, grouped ? group_front(i) : i, members, cx, w, icons ? 0 : rows ? label_box : w);
        count++; wins++;
        cx += w + TB_GAP;
    }
    if (g_hidden && ovf) {
        g_ovf_x = cx;
        g_ovf_w = ovf;
    }
    if (tb_drag.dragging) tb_apply_drag(out, count);
    return count;
}

// --- the rects inside a button ---------------------------------------------------------

int tb_pin_rect(const struct tb_button *b, int pos, int *px, int *py, int *size) {
    if (!b->above) return 0;
    int bx, by, bw, bh;
    tb_button_box(b, pos, &bx, &by, &bw, &bh);
    if (tb_icons_only()) {
        int isz = tb_icon_size();
        *size = isz / 2;
        *px = bx + (bw - isz) / 2 - *size / 3;
        *py = by + (bh - isz) / 2 - *size / 3;
    } else {
        *size = pin_size();
        *px = bx + bw - TB_PAD - *size;
        *py = by + (bh - *size) / 2;
    }
    return 1;
}

// THE GROUP COUNT on an icons-only button, or AN APP'S OWN COUNT, which takes
// that corner on either strip (the group's count moves to the tooltip): 2 for
// an app's, 1 for a group's, 0 for none.
int tb_badge_rect(const struct tb_button *b, int pos, int *bx, int *by, int *bw, int *bh, char *num, int cap) {
    int app = b->first >= 0 && b->app_badge > 0;
    int icons = tb_icons_only();
    if (cap < 3 || !(app || (icons && b->count >= 2))) return 0;
    badge_text(app ? b->app_badge : b->count, num, cap);
    badge_size(num, bw, bh);
    int ox, oy, ow, oh;
    tb_button_box(b, pos, &ox, &oy, &ow, &oh);
    if (!icons) {
        // A LABELLED button's count sits at its right end, left of the pin.
        int px, py, psz, right = ox + ow - TB_PAD;
        if (tb_pin_rect(b, pos, &px, &py, &psz)) right = px - TB_ICON_GAP;
        *bx = right - *bw;
        *by = oy + (oh - *bh) / 2;
        return 2;
    }
    // CENTRED ON THE ICON'S TOP-RIGHT CORNER, a little in, kept inside the button.
    int isz = tb_icon_size();
    int ir = ox + (ow + isz) / 2, it = oy + (oh - isz) / 2;
    *bx = ir - *bw / 2 - 1;
    *by = it + 3 - *bh / 2;
    if (*bx + *bw > ox + ow - 1) *bx = ox + ow - 1 - *bw;
    if (*by < oy + 1) *by = oy + 1;
    return app ? 2 : 1;
}

int tb_progress_rect(const struct tb_button *b, int pos, int *px, int *py, int *pw, int *ph) {
    if (b->first < 0 || b->progress == WIN_PROGRESS_NONE) return 0;
    *ph = tb_pill_h();
    int bx, by, bw, bh;
    tb_button_box(b, pos, &bx, &by, &bw, &bh);
    if (tb_icons_only()) {
        int isz = tb_icon_size();   // the icon's width, on the pill's own row
        *pw = isz;
        *px = bx + (bw - isz) / 2;
        *py = by + bh - *ph - 2;
    } else {
        *px = bx + 8;               // the focus underline's span, at the foot
        *pw = bw - 16;
        *py = by + bh - *ph - 1;
    }
    return *pw > 0;
}

// THE BUSY SWEEP: a third of the bar crossing it every period -- Windows'
// indeterminate state. Clipped to the bar by the caller.
#define TB_BUSY_PERIOD_MS 1500

void tb_busy_segment(int px, int pw, uint64_t now_ns, int *sx, int *sw) {
    int seg = pw / 3 > 4 ? pw / 3 : 4;
    int t = (int)((now_ns / 1000000ull) % TB_BUSY_PERIOD_MS);
    *sx = px - seg + (int)((long)(pw + seg) * t / TB_BUSY_PERIOD_MS);
    *sw = seg;
}

// Super+1..9's number, INSIDE the icon's top-right corner: past it, it covers
// a labelled button's title.
int tb_number_rect(const struct tb_button *b, int index, int pos, int *bx, int *by, int *bw, int *bh) {
    if (!(tb_told.strip & WIN_STRIP_NUMBERS) || index < 0 || index >= 9 || b->dragging) return 0;
    int isz = tb_icon_size();
    int icons = tb_icons_only() || (b->first < 0 && !tb_rows());
    int ox, oy, ow, oh;
    tb_button_box(b, pos, &ox, &oy, &ow, &oh);
    int ix = icons ? ox + (ow - isz) / 2 : ox + TB_PAD;
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_caption());
    *bh = ugfx_char_h();
    ugfx_set_font(was);
    *bw = *bh;
    *bx = ix + isz - *bw;
    *by = oy + 1;
    return 1;
}

// --- attention ----------------------------------------------------------------------------

// Three flashes, then lit for good -- Windows' ForegroundFlashCount; the look
// setting may make it lit at once, flashing for good, or never.
#define FLASH_HALF_MS 500
#define FLASH_COUNT   3
#define FLASH_MS      (FLASH_HALF_MS * 2 * FLASH_COUNT)

static uint64_t flash_ms(void) {
    return tb_conf.attn_look == TB_ATTN_FLASH ? FLASH_MS : tb_conf.attn_look == TB_ATTN_KEEP ? UINT64_MAX : 0;
}

int tb_attention_lit(uint64_t since_ns, uint64_t now) {
    if (tb_conf.attn_look == TB_ATTN_OFF) return 0;
    uint64_t ms = now > since_ns ? (now - since_ns) / 1000000ull : 0;
    if (ms >= flash_ms()) return 1;
    return (ms / FLASH_HALF_MS) % 2 == 0;
}

int tb_attention_next_ms(uint64_t since_ns, uint64_t now) {
    if (tb_conf.attn_look == TB_ATTN_OFF) return -1;
    uint64_t ms = now > since_ns ? (now - since_ns) / 1000000ull : 0;
    if (ms >= flash_ms()) return -1;
    return (int)(FLASH_HALF_MS - ms % FLASH_HALF_MS);
}
