// See start_cascade.h.
#include "start_cascade.h"
#include "start_menu.h"
#include "start_search.h"
#include "deskshell_internal.h"
#include "desk_internal.h"   // desk_open_file()
#include "menu_rows.h"
#include "base/uappreg.h"
#include "base/ufiletype.h"
#include "base/ugrow.h"
#include "base/urecent.h"
#include "base/usetting.h"
#include "base/usetting_index.h"
#include "base/ustartstore.h"
#include "media/icon_cache.h"
#include "ui/ustyle.h"
#include "ui/utheme.h"
#include "ui/uui.h"
#include "ui/uui_popup.h"
#include "keyboard.h"
#include "kpath.h"
#include "win_proto.h"
#include "rt/sys.h"
#include <stdlib.h>
#include <string.h>

enum {
    C_NONE = 1, C_FIND, C_SETTINGS, C_HELP, C_LOCK, C_SHUTDOWN,
    C_DOC = 1000, C_PAGE = 100000, C_APP = 200000,
};

#define DOCS      15              // Windows 95's own number
#define DWELL_NS  150000000ull    // as the panel's folders wait

static struct menu_rows g_m;      // Programs', Favourites' and Settings' rows
static struct uui_menu_item g_root[16];
static int g_n;
static int g_docs_row = -1, g_settings_row = -1;
static uint32_t g_settings_gen;   // the index its rows were made from
static int g_settings_pages;
static struct uui_menubar g_sub;  // the submenus: level 0 is beside the column
static int g_open = -1;           // the row whose submenu that is
static int g_hot = -1;
static int g_armed;               // a press began here
static uint64_t g_due;            // when the hot row's submenu opens (or another's closes), 0 for never
static int g_room = 1 << 30;
static int g_menu_row;            // a submenu's row, under the spacing setting

// --- Documents, read off the frame ------------------------------------------------

struct docs { struct urecent_item it[DOCS]; int n; };
static struct docs *g_docs, *g_docs_next;   // shown, and read since
static struct uui_menu_item g_doc_rows[DOCS];
static int g_reading;

static int docs_read(void *ctx) {
    struct docs *d = ctx;
    d->n = urecent_list(d->it, DOCS);
    return 0;
}

static void docs_free(struct docs *d) {
    if (d) urecent_list_free(d->it, d->n);
    free(d);
}

static void docs_done(struct uapp *a, int rc, int err, void *ctx) {
    (void)a; (void)err;
    g_reading = 0;
    if (rc) { docs_free(ctx); return; }
    docs_free(g_docs_next);
    g_docs_next = ctx;
}

static void docs_ask(void) {
    if (g_reading) return;
    struct docs *d = calloc(1, sizeof *d);
    if (!d) return;
    g_reading = 1;
    if (uapp_run_then(shell_app(), docs_read, d, docs_done)) { g_reading = 0; free(d); }
}

// As its submenu opens and never under an open one, whose rows point into it.
static void docs_rows(void) {
    if (g_docs_next) {
        docs_free(g_docs);
        g_docs = g_docs_next;
        g_docs_next = 0;
    }
    int n = 0;
    for (; g_docs && n < g_docs->n; n++)
        g_doc_rows[n] = (struct uui_menu_item){ .label = k_path_basename(g_docs->it[n].path), .code = C_DOC + n,
                                                .icon = ufiletype_icon(g_docs->it[n].path, 0) };
    if (!n) g_doc_rows[n++] = (struct uui_menu_item){ .label = "(Empty)", .code = C_NONE };
    g_root[g_docs_row].sub = g_doc_rows;
    g_root[g_docs_row].sub_count = n;
}

// --- the rows ---------------------------------------------------------------------

static void add(const char *label, int code, const char *icon, const struct uui_menu_item *sub, int n) {
    g_root[g_n++] = (struct uui_menu_item){ .label = label, .code = code, .icon = icon, .sub = sub, .sub_count = n };
}

static const struct uui_menu_item *pin_rows(int *n) {
    struct uui_menu_item *r = menu_rows_new(&g_m, start_store_pin_count());
    *n = 0;
    for (int i = 0; r && i < start_store_pin_count(); i++) {
        const struct gui_app *a = gui_app_by_id(GUI_SHOW_STARTMENU, start_store_pin_at(i));
        if (a) *n += menu_app_row(&g_m, &r[*n], a, C_APP);
    }
    return r;
}

static int page_order(const void *a, const void *b) {
    const struct usetting_index_entry *p = *(const struct usetting_index_entry *const *)a;
    const struct usetting_index_entry *q = *(const struct usetting_index_entry *const *)b;
    if (p->category_order != q->category_order) return p->category_order < q->category_order ? -1 : 1;
    int c = strcmp(p->category, q->category);
    if (c) return c;
    if (p->page_order != q->page_order) return p->page_order < q->page_order ? -1 : 1;
    return p < q ? -1 : p > q;
}

// System Settings, then its categories, each its pages, in the program's order.
static const struct uui_menu_item *setting_rows(int *n) {
    static const struct usetting_index_entry **page;
    static int cap;
    const struct usetting_index *ix = start_search_settings();
    int pages = 0;
    for (int i = 0; i < ix->count && UGROW(page, cap, pages + 1); i++)
        if (ix->e[i].kind == USETTING_INDEX_PAGE) page[pages++] = &ix->e[i];
    g_settings_gen = start_search_settings_gen();
    g_settings_pages = pages;
    if (pages) qsort(page, (size_t)pages, sizeof *page, page_order);
    struct uui_menu_item *r = menu_rows_new(&g_m, pages + 2);
    *n = 0;
    if (!r) return 0;
    r[(*n)++] = (struct uui_menu_item){ .label = "System Settings", .code = C_SETTINGS, .icon = "settings" };
    if (pages) r[(*n)++] = (struct uui_menu_item){ .label = 0 };
    for (int i = 0, end; i < pages; i = end) {
        const char *category = page[i]->category, *icon = menu_keep(&g_m, start_search_category_icon(category));
        for (end = i; end < pages && !strcmp(page[end]->category, category); end++) { }
        struct uui_menu_item *p = menu_rows_new(&g_m, end - i);
        int m = 0;
        for (int j = i; p && j < end; j++) {
            const char *label = menu_keep(&g_m, page[j]->label);
            int at = g_m.nstr;   // its code is the place of its name, which is what opens it
            if (label && menu_keep(&g_m, page[j]->name))
                p[m++] = (struct uui_menu_item){ .label = label, .code = C_PAGE + at, .icon = icon };
        }
        const char *label = m ? menu_keep(&g_m, category) : 0;
        if (label) r[(*n)++] = (struct uui_menu_item){ .label = label, .code = C_NONE, .sub = p, .sub_count = m, .icon = icon };
    }
    return r;
}

static void build(int power) {
    int n;
    menu_rows_forget(&g_m);
    g_n = 0;
    const struct uui_menu_item *r = menu_app_folders(&g_m, GUI_SHOW_STARTMENU, C_APP, C_NONE, &n);
    add("Programs", C_NONE, "cat-all", r, n);
    r = pin_rows(&n);
    if (n) add("Favourites", C_NONE, "cat-favourites", r, n);
    g_docs_row = g_n;
    add("Documents", C_NONE, "folder-documents", 0, 0);
    docs_rows();
    r = setting_rows(&n);
    g_settings_row = g_n;
    add("Settings", C_NONE, "settings", r, n);
    add("Find...", C_FIND, "tb-find", 0, 0);
    if (gui_app_by_id(GUI_SHOW_ALL, "help")) add("Help", C_HELP, "help", 0, 0);
    add(0, 0, 0, 0, 0);
    if (power) add("Lock", C_LOCK, "tb-lock", 0, 0);
    add("Shut Down...", C_SHUTDOWN, "tb-power", 0, 0);
}

static int is_sub(int n) { return g_root[n].sub && g_root[n].sub_count > 0; }

// --- the layout -------------------------------------------------------------------

static int frame(void) { return ustyle_metric(USTYLE_M_MENU_FRAME, 1 + ugfx_char_h() / 3); }
static int pad(void)   { return ugfx_char_h() / 2; }
static int arrow(void) { return ugfx_char_h() + 4; }
static int rule_h(void) { return ugfx_char_h() / 2 + 1; }
static int side(void) {
    return ustyle_face(USTYLE_START_SIDE, UUI_STATE_REST) ? ustyle_metric(USTYLE_M_START_SIDE, ugfx_char_h() + 5) : 0;
}

// A row's height: large, no smaller than a submenu's, and closing up on a
// screen the column would not fit.
static int row_h(void) {
    int ch = ugfx_char_h(), rows = 0, rules = 0;
    for (int i = 0; i < g_n; i++) *(g_root[i].label ? &rows : &rules) += 1;
    int h = ch * 3 / 2 + ugfx_px(8);
    if (g_menu_row > h) h = g_menu_row;
    int most = rows ? (g_room - 2 * frame() - rules * rule_h()) / rows : h;
    if (h > most) h = most;
    return h < ch + 4 ? ch + 4 : h;
}
static int icon_px(void) {
    int big = ugfx_char_h() * 3 / 2, fits = row_h() - 4;
    return big < fits ? big : fits;
}

void start_cascade_size(int room, int *w, int *h, int *out_row) {
    g_room = room;
    int widest = 0, total = 2 * frame(), rh = row_h();
    for (int i = 0; i < g_n; i++) {
        int lw = g_root[i].label ? ugfx_text_width(g_root[i].label) : 0;
        if (lw > widest) widest = lw;
        total += g_root[i].label ? rh : rule_h();
    }
    *w = 2 * frame() + side() + pad() + icon_px() + pad() + widest + 2 * pad() + arrow();
    *h = total;
    *out_row = rh;
}

int start_cascade_row(int n, const char **label, int *x, int *y, int *w, int *h, int *hot, int *submenu) {
    if (n < 0 || n >= g_n) return 0;
    int cw, ch, rh, at = frame();
    start_cascade_size(g_room, &cw, &ch, &rh);
    for (int i = 0; i < n; i++) at += g_root[i].label ? rh : rule_h();
    *label = g_root[n].label ? g_root[n].label : "-";
    *x = frame() + side();
    *y = at;
    *w = cw - frame() - *x;
    *h = g_root[n].label ? rh : rule_h();
    *hot = n == g_hot;
    *submenu = is_sub(n);
    return 1;
}

static int row_at(int mx, int my) {
    const char *label;
    int x, y, w, h, hot, sub;
    for (int i = 0; start_cascade_row(i, &label, &x, &y, &w, &h, &hot, &sub); i++)
        if (g_root[i].label && uui_hit(x, y, w, h, mx, my)) return i;
    return -1;
}

// --- its submenus -----------------------------------------------------------------

static unsigned flags(void *w, int code) { (void)w; (void)code; return 0; }
static unsigned item_flags(int code) { return code == C_NONE && g_open == g_docs_row ? UUI_MI_DISABLED : 0; }

static void close_sub(void) {
    uui_menubar_close(&g_sub);
    g_open = -1;
}

static void open_sub(int n) {
    const char *label;
    int x, y, w, h, hot, sub;
    g_due = 0;
    if (n == g_open && uui_menubar_is_open(&g_sub)) return;
    close_sub();
    if (n == g_docs_row) docs_rows();
    if (n == g_settings_row && g_settings_gen != start_search_settings_gen())
        g_root[n].sub = setting_rows(&g_root[n].sub_count);
    if (!start_cascade_row(n, &label, &x, &y, &w, &h, &hot, &sub) || !sub) return;
    int ww, wh, rh;
    start_cascade_size(g_room, &ww, &wh, &rh);
    uui_menubar_set_bounds(&g_sub, 0, 0, ww, wh);   // where one goes that is refused a popup
    unsigned was = uapp_window_popup_begin(shell_window());   // the pointer's rest is a tick, in no window's event
    uui_menubar_open_beside(&g_sub, g_root[n].sub, g_root[n].sub_count, x, y, w, h);
    uapp_window_popup_end(was);
    g_open = n;
}

// The settings index is in: a submenu that opened before it had no pages.
void start_cascade_settings_read(void) {
    if (g_open != g_settings_row || g_open < 0 || g_settings_pages) return;
    close_sub();
    open_sub(g_settings_row);
}

static int over_sub(int x, int y) { return uui_menubar_is_open(&g_sub) && uui_menubar_hit(&g_sub, x, y); }

// --- what a row does --------------------------------------------------------------

static void open_app(uint32_t hash) {
    const struct gui_app *a = gui_app_by_hash(hash);
    if (a) start_menu_launch(a);
}

static void run(int code) {
    if (code == C_NONE) return;
    if (code == C_FIND) { start_menu_find(); return; }
    if (code >= C_APP) open_app(g_m.hash[code - C_APP]);
    else if (code >= C_PAGE) uapp_shell_settings(WIN_SHELL_SETTING, g_m.str[code - C_PAGE]);
    else if (code >= C_DOC) desk_open_file(g_docs->it[code - C_DOC].path);
    else if (code == C_SETTINGS || code == C_HELP) open_app(gui_app_hash(code == C_HELP ? "help" : "settings"));
    else uapp_shell_act(code == C_LOCK ? WIN_SHELL_LOCK : WIN_SHELL_SHUTDOWN);
    shell_close();
}

static const char *spacing(void) {
    static char v[16];
    return usetting_get("desktop.menu_spacing", v, sizeof v) ? v : "comfortable";
}

// --- open and close ---------------------------------------------------------------

void start_cascade_opened(int power) {
    if (!g_sub.item_flags) {
        uui_menubar_init(&g_sub, 0, 0);
        g_sub.item_flags = item_flags;
    }
    close_sub();
    docs_ask();
    build(power);
    uui_menu_spacing_metrics(spacing(), &g_menu_row, 0);
    g_hot = -1;
    g_armed = 0;
    g_due = 0;
}

void start_cascade_closed(void) {
    close_sub();
    g_hot = -1;
    g_armed = 0;
    g_due = 0;
}

void start_cascade_warm(void) {
    build(1);
    uui_menu_spacing_metrics(spacing(), &g_menu_row, 0);
    if (side()) ugfx_font_title();   // rasterized by its first asker
    for (int i = 0; i < g_n; i++)
        if (g_root[i].icon) icon_get(g_root[i].icon, icon_px());
    for (int i = 0; i < g_n; i++)
        if (is_sub(i)) menu_rows_warm(g_root[i].sub, g_root[i].sub_count);
    docs_ask();
}

// --- drawing ----------------------------------------------------------------------

// THE BAND'S NAME READS UPWARDS: drawn flat on the band's own colour, then
// turned a quarter, "OS" in the face's second ink.
static void draw_side(struct ugfx_surface *s, int x, int y, int w, int h) {
    const struct ustyle_face *f = ustyle_face(USTYLE_START_SIDE, UUI_STATE_REST);
    // STRAIGHT INTO THE PIXELS below, and the surface may be a size behind the
    // layout for a frame, when the font or the scale moves under an open Start.
    if (!f || x < 0 || y < 0 || x + w > s->w || y + h > s->h) return;
    ustyle_draw(s, f, x, y, w, h, UTHEME_CHROME);
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_title());
    int ch = ugfx_char_h(), first = ugfx_text_width("Sauna"), len = first + ugfx_text_width("OS");
    int top = y + h - ch / 3 - len, left = x + (w - ch) / 2;
    uint32_t *px = top >= y ? malloc((size_t)len * (size_t)ch * 4) : 0;
    if (px) {
        struct ugfx_surface flat = ugfx_surface_for_pixels(px, len, ch);
        uint32_t ink = UUI_COLOR(f->text, UTHEME_TEXT);
        ugfx_fill_rect(&flat, 0, 0, len, ch, s->pixels[(size_t)(y + h / 2) * (size_t)s->w + (size_t)(x + w / 2)]);
        ugfx_draw_string(&flat, 0, 0, "Sauna", ink, UGFX_TRANSPARENT);
        ugfx_draw_string(&flat, first, 0, "OS", UUI_COLOR(f->emboss, ink), UGFX_TRANSPARENT);
        for (int i = 0; i < len; i++)
            for (int j = left < x ? x - left : 0; j < ch && left + j < x + w; j++)
                s->pixels[(size_t)(top + len - 1 - i) * (size_t)s->w + (size_t)(left + j)] = px[j * len + i];
        ugfx_mark_dirty_rect(s, x, top, w, len);
        free(px);
    }
    ugfx_set_font(was);
}

void start_cascade_draw(struct ugfx_surface *s, int clear, uint32_t ground) {
    int w, h, rh;
    start_cascade_size(g_room, &w, &h, &rh);
    uint32_t bg = uui_popup_bg(), fg = UTHEME_TEXT, line = uui_popup_border();
    const struct ustyle_face *card = ustyle_face(USTYLE_MENU, UUI_STATE_REST);
    if (card) {
        ustyle_draw(s, card, 0, 0, w, h, bg);
    } else {   // square, its corners and its glass the compositor's
        ugfx_fill_rect(s, 0, 0, w, h, clear ? ground : bg | WIN_GLASS_PX);
        ugfx_draw_rect(s, 0, 0, w, h, line);
    }
    draw_side(s, frame(), frame(), side(), h - 2 * frame());

    const char *label;
    int x, y, rw, hh, hot, sub, isz = icon_px();
    for (int i = 0; start_cascade_row(i, &label, &x, &y, &rw, &hh, &hot, &sub); i++) {
        if (!g_root[i].label) {
            const struct ustyle_face *rule = ustyle_face(USTYLE_MENU_RULE, UUI_STATE_REST);
            if (rule) ustyle_draw(s, rule, x, y, rw, hh, bg);
            else ugfx_fill_rect(s, 1, y + hh / 2, w - 2, 1, ugfx_blend(line, bg, 96));
            continue;
        }
        const struct ustyle_face *f = ustyle_face(USTYLE_MENU_ITEM, hot ? UUI_STATE_HOVER : UUI_STATE_REST);
        uint32_t under = clear ? UGFX_TRANSPARENT : bg, ink = f ? UUI_COLOR(f->text, fg) : fg, glyph;
        if (f) ustyle_draw(s, f, x, y, rw, hh, bg);
        else if (hot) uui_fill_round_rect(s, x, y, rw, hh, ugfx_char_h() / 3, under = uui_state_bg(bg, UUI_STATE_HOVER));

        const struct uimg *ico = icon_get(g_root[i].icon, isz);
        int ix = x + pad(), tx = ix + isz + pad(), ty = y + (hh - ugfx_char_h()) / 2;
        if (ico && uui_glyph_ink(g_root[i].icon, ink, bg, &glyph))
            ugfx_blit_tinted(s, ix, y + (hh - ico->h) / 2, ico->w, ico->h, ico->px, ico->w, glyph);
        else if (ico)
            ugfx_blit_alpha(s, ix, y + (hh - ico->h) / 2, ico->w, ico->h, ico->px, ico->w);
        int room = x + rw - arrow() - tx;
        if (f) ustyle_draw_text(s, f, tx, ty, room, label, fg);
        else ugfx_draw_string_clipped(s, tx, ty, room, label, fg, under);
        if (sub) uui_menu_draw_arrow(s, x + rw - arrow(), y, arrow(), hh, hot, ink);
    }
}

void start_cascade_draw_submenus(struct ugfx_surface *s) {
    if (uui_menubar_is_open(&g_sub)) uui_menubar_draw_popup(s, &g_sub);
}

void start_cascade_ground(struct win_shell_ground *g) {
    uint32_t bg = uui_popup_bg();
    *g = (struct win_shell_ground){ .tint = bg, .band = bg, .flush = 1 };
}

// --- the pointer ------------------------------------------------------------------

void start_cascade_hover(int x, int y) {
    if (over_sub(x, y)) {
        // THE ROW THAT OPENED IT STAYS LIT, and is lit again when the way
        // here crossed another.
        g_due = 0;
        if (g_hot != g_open) { g_hot = g_open; shell_redraw(); }
        if (uui_menubar_motion(&g_sub, x, y)) shell_redraw();
        return;
    }
    int n = row_at(x, y);
    if (n < 0 && uui_menubar_is_open(&g_sub)) n = g_open;   // off it all, or on its frame: as it was
    if (n == g_hot) return;
    g_hot = n;
    g_due = n >= 0 && n != g_open ? sys_monotonic_ns() + DWELL_NS : 0;
    shell_redraw();
}

void start_cascade_update(void) {
    if (!g_due || sys_monotonic_ns() < g_due) return;
    g_due = 0;
    if (g_hot >= 0 && is_sub(g_hot)) open_sub(g_hot);
    else close_sub();
    shell_redraw();
}

int start_cascade_next_ms(void) {
    if (!g_due) return -1;
    uint64_t now = sys_monotonic_ns();
    return g_due > now ? (int)((g_due - now + 999999) / 1000000) : 1;
}

void start_cascade_press(int x, int y) {
    g_armed = 1;
    if (over_sub(x, y)) { uui_menubar_press(&g_sub, x, y); shell_redraw(); return; }
    int n = row_at(x, y);
    if (n < 0) return;
    g_hot = n;
    if (is_sub(n)) open_sub(n);
    else close_sub();
    shell_redraw();
}

void start_cascade_release(int x, int y) {
    if (!g_armed) return;
    g_armed = 0;
    if (over_sub(x, y)) {
        int code = uui_menubar_release(&g_sub, x, y);
        shell_redraw();
        if (code >= 0) run(code);
        return;
    }
    int n = row_at(x, y);
    if (n >= 0 && !is_sub(n)) run(g_root[n].code);
}

int start_cascade_wheel(int notches) {
    if (uui_menubar_wheel(&g_sub, notches)) shell_redraw();
    return 1;
}

// By the point and not by what is lit: a row stays lit once the pointer left it.
const struct gui_app *start_cascade_app(int px, int py) {
    int x, y, w, h;
    for (int l = uui_menubar_depth(&g_sub) - 1; l >= 0; l--) {
        if (!uui_menubar_popup_rect(&g_sub, l, &x, &y, &w, &h) || !uui_hit(x, y, w, h, px, py)) continue;
        const struct uui_menu_level *lv = &g_sub.level[l];
        for (int i = 0; i < lv->count; i++) {
            int code = lv->items[i].code;
            if (code >= C_APP && uui_menubar_item_rect(&g_sub, l, i, &x, &y, &w, &h) && uui_hit(x, y, w, h, px, py))
                return gui_app_by_hash(g_m.hash[code - C_APP]);
        }
        return 0;
    }
    return 0;
}

// --- the keyboard -----------------------------------------------------------------

static int step(int from, int dir) {
    int n = from < 0 ? (dir > 0 ? 0 : g_n - 1) : (from + dir + g_n) % g_n;
    while (!g_root[n].label) n = (n + dir + g_n) % g_n;
    return n;
}

static void go(int n) {
    close_sub();
    g_due = 0;
    g_hot = n;
}

static void enter_sub(void) {
    int code;
    open_sub(g_hot);
    uui_menubar_key(&g_sub, KEY_HOME, &code);
}

static int is_nav(int key) {
    return key == 0x1B || key == '\n' || key == '\r' || key == KEY_ARROW_UP || key == KEY_ARROW_DOWN ||
           key == KEY_ARROW_LEFT || key == KEY_ARROW_RIGHT || key == KEY_HOME || key == KEY_END;
}

int start_cascade_key(int key) {
    if (!is_nav(key)) return 0;   // a letter, a space: the search's
    shell_redraw();
    // THE KEYS ARE THE SUBMENU'S ONCE A ROW OF IT IS LIT; one the pointer only
    // opened leaves them in the column, as it leaves the light there.
    int depth = uui_menubar_depth(&g_sub);
    if (depth > 1 || (depth == 1 && g_sub.level[0].hot >= 0)) {
        int code = -1;
        if (depth == 1 && (key == KEY_ARROW_LEFT || key == 0x1B)) { close_sub(); return 1; }
        uui_menubar_key(&g_sub, key, &code);
        if (code >= 0) run(code);
        return 1;
    }
    if (key == 0x1B) {
        if (depth) close_sub();
        else shell_close();
    } else if (key == KEY_ARROW_DOWN || key == KEY_ARROW_UP) {
        go(step(g_hot, key == KEY_ARROW_DOWN ? 1 : -1));
    } else if (key == KEY_HOME || key == KEY_END) {
        go(step(-1, key == KEY_HOME ? 1 : -1));
    } else if (key != KEY_ARROW_LEFT && g_hot >= 0) {
        if (is_sub(g_hot)) enter_sub();
        else if (key != KEY_ARROW_RIGHT) run(g_root[g_hot].code);
    }
    return 1;
}

int start_cascade_report(char *out, int cap) { return menu_rows_report(out, cap, &g_sub, flags, 0, 0); }
