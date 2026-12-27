// askgame.c -- "Which game is this?" (info.h; the maintainer's mockup B5): the games kept, looked through by name as it is
// typed, and one of them chosen for a program -- or none of them. Nothing asked here leaves the machine.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "apps/apps/retrolauncher/info.h"
#include "base/ulog.h"
#include "base/upath.h"
#include "ui/uapp.h"
#include "ui/ugfx.h"
#include "ui/utheme.h"
#include "ui/uui_button.h"
#include "ui/uui_choicelist.h"
#include "ui/uui_focus.h"
#include "ui/uui_primitives.h"
#include "ui/uui_scrollview.h"
#include "ui/uui_textbox.h"

#define SHOWN 50                             // of the likest: more than that is a name to type more of

enum { W_USE = 1, W_NONE, W_CANCEL, W_QUERY, W_VIEW, W_LIST };
static struct uapp_window *g_win;
static struct uui_textbox g_query;
static struct uui_choicelist g_list;
static struct uui_item g_list_item[1] = { { .ops = &uui_choicelist_ops, .widget = &g_list, .id = W_LIST, .name = "game_list",
                                            .flags = UUI_FILL_W } };
static struct uui_layout g_list_layout = { .dir = UUI_COLUMN, .items = g_list_item, .count = 1 };
static struct uui_scrollview g_view;
static struct uui_button g_use, g_none, g_cancel;
static struct uui_item g_items[] = {
    { .ops = &uui_textbox_ops,    .widget = &g_query,  .id = W_QUERY,  .name = "game_query" },
    { .ops = &uui_scrollview_ops, .widget = &g_view,   .id = W_VIEW,   .name = "game_view" },
    { .ops = &uui_button_ops,     .widget = &g_use,    .id = W_USE,    .name = "game_use" },
    { .ops = &uui_button_ops,     .widget = &g_none,   .id = W_NONE,   .name = "game_none" },
    { .ops = &uui_button_ops,     .widget = &g_cancel, .id = W_CANCEL, .name = "game_cancel" },
};
static struct uui_focusable g_ring[5];
static struct uui_focus g_focus;

static char *g_exe, *g_path;                 // the program; and as it is shown
static int g_dos;
static void (*g_done)(const char *exe, int id);
static struct uui_choice g_row[SHOWN];
static char g_desc[SHOWN][160];
static int g_id[SHOWN], g_found;
static char g_applied[UUI_TEXTBOX_MAX];

static int pad(void) { return ugfx_px(22); }
static int line(void) { return ugfx_char_h() + ugfx_px(8); }

// The games `g_query` finds, `keep` chosen when it is among them, else the first.
static void look(int keep) {
    const struct ginfo *db = rinfo_db();
    const char *q = uui_textbox_text(&g_query);
    snprintf(g_applied, sizeof g_applied, "%s", q);
    int *at = malloc(sizeof *at * (size_t)(db->ngame + 1)), n = 0, sel = 0;
    g_found = at ? ginfo_search(db, q, g_dos, at) : 0;
    for (; n < g_found && n < SHOWN; n++) {
        const struct ginfo_game *e = &db->game[at[n]];
        const char *who = e->developer[0] ? e->developer : e->publisher;
        snprintf(g_desc[n], sizeof g_desc[n], "%.4s%s%s%s", e->date, e->date[0] && who[0] ? ", " : "", who,
                 e->dos == g_dos ? "" : e->dos ? " \xc2\xb7 MS-DOS" : " \xc2\xb7 Windows 3.x");
        g_row[n] = (struct uui_choice){ .title = e->name, .desc = g_desc[n][0] ? g_desc[n] : 0 };
        g_id[n] = e->id;
        if (e->id == keep) sel = n;
    }
    free(at);
    g_list.count = n;
    g_list.selected = n ? sel : -1;
    g_list.hovered = g_list.armed = -1;
    g_use.disabled = !n;
    uui_scrollview_content_changed(&g_view);
    uui_scrollview_set_offset(&g_view, 0);
    ulogf("retrolauncher: games called \"%s\": %d, first %s\n", q, g_found, n ? g_row[0].title : "-");
}

static int query_changed(void) {
    if (!strcmp(uui_textbox_text(&g_query), g_applied)) return 0;
    look(-1);
    return 1;
}

// The chosen row, moved to by the arrows, kept in view.
static void reveal(void) {
    int w, h, i = g_list.selected;
    if (i < 0 || !g_list.count) return;
    uui_choicelist_natural_size(&g_list, &w, &h);
    int top = h * i / g_list.count, foot = h * (i + 1) / g_list.count, off = uui_scrollview_offset(&g_view);
    if (top < off) uui_scrollview_set_offset(&g_view, top);
    else if (foot > off + g_view.h) uui_scrollview_set_offset(&g_view, foot - g_view.h);
}

static int g_note_y;
static int place(int w) {
    int y = ugfx_px(18) + line(), ch = utheme_control_h(), iw = w - 2 * pad();
    uui_textbox_ops.set_geometry(&g_query, pad(), y, iw, ch);
    y += ch + ugfx_px(12);
    int rows = (2 * ugfx_char_h() + ugfx_px(20)) * 5;
    int in = ugfx_px(5);                         // the frame round it: on_draw()'s
    uui_scrollview_ops.set_geometry(&g_view, pad() + in, y + in, iw - 2 * in, rows);
    y += rows + 2 * in + ugfx_px(8);
    g_note_y = y;
    y += line() + ugfx_px(6);
    struct uui_button *b[] = { &g_use, &g_none, &g_cancel };
    int bw[3], bh = ch + ugfx_px(4), gap = ugfx_px(10), all = 2 * gap, nh;
    for (int i = 0; i < 3; i++) {
        uui_button_ops.natural_size(b[i], &bw[i], &nh);
        if (bw[i] < ugfx_px(96)) bw[i] = ugfx_px(96);
        all += bw[i];
    }
    for (int i = 0, x = (w - all) / 2; i < 3; x += bw[i++] + gap) uui_button_ops.set_geometry(b[i], x, y, bw[i], bh);
    return y + bh + ugfx_px(18);
}

static void on_draw(struct uapp_window *w, struct uapp_draw *d) {
    (void)w;
    struct ugfx_surface *s = d->surface;
    uint32_t dim = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);
    int in = ugfx_px(5);
    g_view.bg = UTHEME_CARD;
    uui_card_frame(s, g_view.x - in, g_view.y - in, g_view.w + 2 * in, g_view.h + 2 * in, ugfx_px(6), UTHEME_SEPARATOR, UTHEME_CARD);
    ugfx_draw_string_elided(s, pad(), ugfx_px(18), s->w - 2 * pad(), g_path, dim, d->bg);
    char t[120] = "";
    if (!g_found) snprintf(t, sizeof t, g_applied[0] ? "No game is called that." : "Type a part of its name.");
    else if (g_found > SHOWN) snprintf(t, sizeof t, "The likest %d of %d. Type more of the name.", SHOWN, g_found);
    ugfx_draw_string_elided(s, pad(), g_note_y, s->w - 2 * pad(), t, dim, d->bg);
}

static void on_widget(struct uapp_window *w, int id, int reason) {
    if (id == W_QUERY) query_changed();
    if (id == W_VIEW || id == W_LIST) if (reason == UUI_REASON_KEY) reveal();
    uapp_window_redraw(w);
}

static void on_key(struct uapp_window *w, int key, unsigned mods) {
    (void)key; (void)mods;
    query_changed();
    reveal();
    uapp_window_redraw(w);
}

static void close_window(struct uapp_window *w) {
    uapp_window_close(w);
    g_win = 0;
}

static void on_action(struct uapp_window *w, int code) {
    query_changed();                             // Enter right after the last letter
    int id = code == W_USE && g_list.selected >= 0 && g_list.selected < g_list.count ? g_id[g_list.selected] : 0;
    if (code == W_USE && !id) return;
    close_window(w);
    if (code != W_CANCEL && g_done) g_done(g_exe, id);
}

void raskgame_follow(void) {                 // the rows point into the list that was
    if (!g_win || !uapp_window_is_open(g_win)) return;
    look(g_list.selected >= 0 && g_list.selected < g_list.count ? g_id[g_list.selected] : -1);
    uapp_window_redraw(g_win);
}

void raskgame_open(struct uapp *a, const char *exe, const char *name, int dos, int now, void (*done)(const char *exe, int id)) {
    if (g_win && uapp_window_is_open(g_win)) return;
    free(g_exe);
    free(g_path);
    g_exe = strdup(exe);
    g_path = upath_tilde(exe);
    if (!g_exe || !g_path) return;
    g_dos = dos;
    g_done = done;
    const struct ginfo_game *e = rinfo_at(now);
    uui_textbox_init(&g_query, e && !strstr(e->name, name) ? e->name : name);
    uui_textbox_select(&g_query, 0, (int)strlen(uui_textbox_text(&g_query)));
    g_query.icon = "tb-find";
    g_query.placeholder = "The game's name";
    uui_choicelist_init(&g_list, g_row, 0, -1);
    uui_scrollview_init(&g_view, &g_list_layout);
    uui_button_init(&g_use, 0, 0, 0, 0, "Use this game", UUI_ROLE(accent), UUI_ROLE(accent_text), W_USE);
    uui_button_init(&g_none, 0, 0, 0, 0, "No information", UUI_ROLE(control_bg), UUI_ROLE(text), W_NONE);
    uui_button_init(&g_cancel, 0, 0, 0, 0, "Cancel", UUI_ROLE(control_bg), UUI_ROLE(text), W_CANCEL);
    look(e ? e->id : -1);
    g_ring[0] = (struct uui_focusable){ &g_query, &uui_textbox_focus_ops };
    g_ring[1] = (struct uui_focusable){ &g_list, &uui_choicelist_ops };
    g_ring[2] = (struct uui_focusable){ &g_use, &uui_button_ops };
    g_ring[3] = (struct uui_focusable){ &g_none, &uui_button_ops };
    g_ring[4] = (struct uui_focusable){ &g_cancel, &uui_button_ops };
    uui_focus_init(&g_focus, g_ring, 5);
    uui_focus_set(&g_focus, 0);
    int w = ugfx_char_advance('0') * 64, h = place(w);
    g_win = uapp_window_open(a, &(struct uapp_window_desc){
        .title = "Which game is this?", .w = w, .h = h, .flags = UAPP_WIN_MODAL, .widgets = g_items,
        .widget_count = (int)(sizeof g_items / sizeof g_items[0]), .focus = &g_focus, .on_action = on_action,
        .on_widget = on_widget, .on_key = on_key, .on_draw = on_draw, .on_close = close_window,
        .log_prefix = "retrolauncher game", .default_button = &g_use,
    });
}
