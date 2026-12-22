// Calculator: the window. calc_engine.c is the sum and what a key does to
// it, calc_display.c the display, calc_history.c the remembered sums' file;
// this joins them to calculator.ui (ui/uui_builder.h).
//
// THE KEYBOARD IS THE KEYPAD'S whatever has the focus: a key the History
// list does not use goes to the sum and takes the focus off the list, so the
// Enter after it is `=` and not the list's.
#include "ui/uapp.h"
#include "ui/ugfx.h"
#include "ui/uui.h"
#include "ui/uui_builder.h"
#include "ui/uui_sumlist.h"
#include "ui/uui_toolbar.h"
#include "ui/utheme.h"
#include "media/uclip.h"
#include "base/ulog.h"
#include "base/uprefs.h"
#include "keyboard.h"
#include "win_proto.h"
#include "apps/apps/calculator/calc_display.h"
#include "apps/apps/calculator/calc_engine.h"
#include "apps/apps/calculator/calc_history.h"
#include <errno.h>
#include <locale.h>
#include <stdlib.h>
#include <string.h>

#define PASTE_MAX 4096   // more text than this is not a sum somebody copied

// A key of the pad is calc_input()'s character; the rest are past them.
enum {
    CMD_HISTORY = 0x100, CMD_CLEAR_HISTORY, CMD_COPY, CMD_PASTE, CMD_COPY_ANSWER, CMD_COPY_SUM,
    ID_HISTORY,
};

static const struct uui_builder_name NAMES[] = {
    { "clear", 'C' }, { "backspace", 'B' }, { "percent", '%' }, { "divide", '/' },
    { "seven", '7' }, { "eight", '8' }, { "nine", '9' }, { "multiply", '*' },
    { "four", '4' }, { "five", '5' }, { "six", '6' }, { "minus", '-' },
    { "one", '1' }, { "two", '2' }, { "three", '3' }, { "plus", '+' },
    { "sign", 's' }, { "zero", '0' }, { "point", '.' }, { "equals", '=' },
#define KEYS 20
    { "history", CMD_HISTORY }, { "clear_history", CMD_CLEAR_HISTORY }, { "copy", CMD_COPY },
    { "paste", CMD_PASTE }, { "copy_answer", CMD_COPY_ANSWER }, { "copy_sum", CMD_COPY_SUM },
};

struct calc_prefs { int history; };
static const struct upref PREF_KEYS[] = { UPREF_BOOL_KEY("history", struct calc_prefs, history, 0) };
static const struct uprefs PREFS = { "calculator.conf", PREF_KEYS, 1 };
static struct calc_prefs g_prefs;

static struct calc g_calc;
static struct calc_history g_hist;
static struct uui_sumlist g_list;
static struct uui_sumlist_row g_rows[CALC_HISTORY_MAX];   // strings owned

static struct uui_builder *g_ui;
static struct uui_layout *g_root;
static struct uui_custom *g_display;
static struct uui_item *g_panel_item;
static struct uui_button *g_clear_history, *g_key[KEYS];
static char g_point_label[8] = ".";

// Reached only while the panel shows (uui_focus.page).
static struct uui_focusable g_focusable[2];
static const struct uui_item *g_focus_page[2];
static struct uui_focus g_focus;

static int g_menu_armed, g_menu_x, g_menu_y;   // a right-click's press, for its release
static int g_menu_row = -1;                    // the History row it was on, or -1

static void show_history(void) {
    uui_sumlist_set(&g_list, g_rows, 0);
    for (int i = 0; i < CALC_HISTORY_MAX; i++) {
        free((char *)g_rows[i].sum);
        free((char *)g_rows[i].answer);
        g_rows[i] = (struct uui_sumlist_row){ 0 };
        if (i >= g_hist.count) continue;
        char v[CALC_SHOW_MAX];
        calc_show_value(g_hist.item[i].value, v);
        g_rows[i].sum = calc_show(g_hist.item[i].expr, NULL, 0);
        g_rows[i].answer = strdup(v);
    }
    uui_sumlist_set(&g_list, g_rows, g_hist.count);
    g_clear_history->disabled = !g_hist.count;
    g_menu_row = -1;
}

static void say_unsaved(int rc) {
    if (rc < 0) ulogf("calculator: the history is not saved: %s\n", strerror(-rc));
}

static void changed(struct uapp *a) {
    calc_display_update(&g_calc);
    uapp_redraw(a);
}

static void press(struct uapp *a, char key) {
    int keep = calc_input(&g_calc, key);
    changed(a);
    if (!keep) return;
    char *sum = calc_plain(&g_calc);
    if (!sum) return;
    uapp_flush(a);   // the answer first: saving waits for the disk
    say_unsaved(calc_history_add(&g_hist, sum, g_calc.value));
    free(sum);
    show_history();
    uapp_redraw(a);
}

// THE LEAST THE WINDOW MAY BE is its layout's natural size, which the panel
// and the font change.
static int g_min_w, g_min_h;

// To (w, h) or the least, laid out either way.
static void resize_to(struct uapp *a, int w, int h) {
    if (w < g_min_w) w = g_min_w;
    if (h < g_min_h) h = g_min_h;
    // A maximized window's size is the desktop's.
    if (!uapp_maximized(a) && (w != uapp_width(a) || h != uapp_height(a)) && uapp_resize(a, w, h)) return;
    uui_layout_run(g_root, 0, 0, uapp_width(a), uapp_height(a));
}

static void natural_size(int *w, int *h) {
    // A uui_custom asks for whatever its last layout GAVE it: say again
    // what the display wants, or the least is the window as it is.
    calc_display_measure(g_display);
    uui_layout_natural_size(g_root, w, h);
}

static void measure_least(struct uapp *a) {
    natural_size(&g_min_w, &g_min_h);
    uapp_set_min_size(a, g_min_w, g_min_h);
}

static void toggle_history(struct uapp *a) {
    struct calc_prefs was = g_prefs;
    int was_w, was_h;
    natural_size(&was_w, &was_h);
    g_prefs.history = !g_prefs.history;
    g_panel_item->hidden = !g_prefs.history;
    if (!g_prefs.history) uui_focus_set(&g_focus, -1);
    measure_least(a);
    // The panel brings its own width and takes it away: the keys stay as they are.
    resize_to(a, uapp_width(a) + g_min_w - was_w, uapp_height(a));
    uprefs_save(&PREFS, &g_prefs, &was);
}

// --- the clipboard ----------------------------------------------------------------

static void copy_text(const char *s) {
    if (s && *s && !uclip_set_text(s, (int)strlen(s))) ulog("calculator: the clipboard did not take the copy\n");
}

static void copy(void) {
    if (g_calc.done) {
        char v[CALC_SHOW_MAX];
        calc_copy_value(g_calc.value, v);
        copy_text(v);
        return;
    }
    char *s = calc_show(g_calc.len ? g_calc.expr : "0", &g_calc.ans, 0);
    copy_text(s);
    free(s);
}

static void paste(struct uapp *a) {
    static struct uclip clip;
    uclip_load(&clip);
    int n = 0;
    const char *t = uclip_op(&clip) != UCLIP_NONE && uclip_kind(&clip) == UCLIP_KIND_TEXT ? uclip_text(&clip, &n) : NULL;
    char *text = t && n > 0 && n <= PASTE_MAX ? strndup(t, (size_t)n) : NULL;
    int took = text ? calc_paste(&g_calc, text) : 0;
    if (took) {
        uui_focus_set(&g_focus, -1);   // the Enter after it is the sum's
        changed(a);
    }
    if (took == 2) press(a, '=');
    free(text);
    uclip_free(&clip);
}

static void copy_row(int cmd) {
    if (g_menu_row < 0 || g_menu_row >= g_hist.count) return;
    char v[CALC_SHOW_MAX];
    calc_copy_value(g_hist.item[g_menu_row].value, v);
    copy_text(cmd == CMD_COPY_SUM ? g_rows[g_menu_row].sum : v);
}

// --- what uapp calls --------------------------------------------------------------

static void on_command(struct uapp *a, int code) {
    switch (code) {
    case CMD_HISTORY: toggle_history(a); break;
    case CMD_CLEAR_HISTORY:
        say_unsaved(calc_history_clear(&g_hist));
        uui_focus_set(&g_focus, -1);
        show_history();
        break;
    case CMD_COPY:  copy(); break;
    case CMD_PASTE: paste(a); break;
    case CMD_COPY_ANSWER:
    case CMD_COPY_SUM: copy_row(code); break;
    default:
        uui_focus_set(&g_focus, -1);
        press(a, (char)code);
    }
    uapp_redraw(a);
}

static unsigned item_flags(int code) {
    switch (code) {
    case CMD_HISTORY: return g_prefs.history ? UUI_MI_CHECKED : 0;
    case CMD_CLEAR_HISTORY: return g_hist.count ? 0 : UUI_MI_DISABLED;
    case CMD_COPY:  return g_calc.done && g_calc.result != UEXPR_OK ? UUI_MI_DISABLED : 0;
    case CMD_PASTE: return uclip_peek_op() == UCLIP_NONE ? UUI_MI_DISABLED : 0;
    }
    return 0;
}

static void on_widget(struct uapp *a, int id, int reason) {
    (void)reason;
    int row = id == ID_HISTORY ? uui_sumlist_take(&g_list) : -1;
    if (row < 0 || row >= g_hist.count) return;
    calc_recall(&g_calc, g_hist.item[row].expr, g_hist.item[row].value);
    changed(a);
}

static char key_of(int key) {
    if (key > 0 && key < 0x7F && strchr("0123456789.+-*/^%()=", key)) return (char)key;
    switch (key) {
    case ',':  return '.';   // the Finnish keypad's decimal key types it
    case 'x': case 'X': case 0xD7: return '*';
    case 0xF7: return '/';
    case 0x2212: return '-';
    case '\r': case '\n': return '=';
    case '\b': return 'B';
    // Esc closes nothing here (docs/gui-guidelines.md): it clears, as Windows'.
    case 'c': case 'C': case KEY_DELETE: case 27: return 'C';
    }
    return 0;
}

static void on_key(struct uapp *a, int key, unsigned mods) {
    if (mods & (KEY_MOD_CTRL | KEY_MOD_ALT)) return;
    char k = key_of(key);
    // Also called after a key the focused list took: that Enter was the list's.
    int enter = key == '\r' || key == '\n';
    if (!k || (enter && g_focus.current == 0 && g_list.grid.selected >= 0)) return;
    uui_focus_set(&g_focus, -1);
    press(a, k);
}

static void on_press(struct uapp *a, int x, int y, unsigned buttons) {
    (void)a;
    if (!(WIN_MOUSE_BUTTONS(buttons) & WIN_MOUSE_BTN_SECONDARY)) return;
    g_menu_row = g_prefs.history ? uui_sumlist_row_at(&g_list, x, y) : -1;
    g_menu_armed = g_menu_row >= 0 || uui_hit(g_display->x, g_display->y, g_display->w, g_display->h, x, y);
    g_menu_x = x;
    g_menu_y = y;
}

static void on_release(struct uapp *a, int x, int y, unsigned buttons) {
    (void)x; (void)y; (void)buttons;
    if (!g_menu_armed) return;
    g_menu_armed = 0;
    int n;
    const struct uui_menu_item *rows = uui_builder_menu(g_ui, g_menu_row >= 0 ? "sum_menu" : "display_menu", &n);
    if (rows) uapp_context_menu(a, rows, n, g_menu_x, g_menu_y);
    uapp_redraw(a);
}

// Another Calculator may have added to the one list since.
static void on_focus(struct uapp *a, int focused) {
    if (!focused || !calc_history_load(&g_hist)) return;
    show_history();
    uapp_redraw(a);
}

static void read_locale(void) { strlcpy(g_point_label, localeconv()->decimal_point, sizeof g_point_label); }

// The number format may be what changed.
static void on_setting(struct uapp *a) {
    read_locale();
    show_history();
    changed(a);
}

static void measure(void) {
    calc_display_measure(g_display);
    for (int i = 0; i < KEYS; i++) g_key[i]->font = calc_key_font();
}

static void on_font(struct uapp *a) {
    int was_w = g_min_w, was_h = g_min_h;
    measure();
    measure_least(a);
    // The room a person gave it beyond the least, kept.
    resize_to(a, uapp_width(a) + g_min_w - was_w, uapp_height(a) + g_min_h - was_h);
}

// A size remembered from before the panel, or a larger font, is too small.
static void on_resize(struct uapp *a, int w, int h) {
    if (w < g_min_w || h < g_min_h) resize_to(a, w, h);
}

static void on_draw(struct uapp *a, struct uapp_draw *d) {
    const struct utheme *t = utheme_current();
    const struct uui_layout *p = g_panel_item->widget;
    if (g_prefs.history) {
        uint32_t ground = ugfx_blend(t->panel_bg, t->field_bg, 96);
        g_list.grid.bg = g_clear_history->bg = ground;
        ugfx_fill_rect(d->surface, p->x, p->y, p->w, p->h, ground);
        ugfx_fill_rect(d->surface, p->x, p->y, 1, p->h, t->separator);
    }
    uapp_log_layout(a, "calculator");
    uapp_logf_layout("calculator: shows \"%s\" sum \"%s\" history %d\n", calc_display_text(), calc_display_sum(),
                     g_hist.count);
}

static void on_open(struct uapp *a) {
    read_locale();   // uapp_open() has read the person's formats by now
    show_history();
    calc_display_update(&g_calc);
    measure_least(a);
    ulog("calculator: ready\n");
}

int main(void) {
    if (!ugfx_font_init()) return 2;   // the display's size is font-derived
    if (!calc_init(&g_calc)) return 1;
    uprefs_load(&PREFS, &g_prefs);
    calc_history_load(&g_hist);

    g_ui = uui_builder_load("calculator", NAMES, (int)(sizeof NAMES / sizeof NAMES[0]));
    if (!g_ui) return 1;
    g_display = uui_builder_widget(g_ui, "main", "display", "custom");
    g_clear_history = uui_builder_widget(g_ui, "main", "clear_history", "button");
    struct uui_toolbar *tb = uui_builder_widget(g_ui, "main", "toolbar", "toolbar");
    struct uui_item *list = uui_builder_item(g_ui, "main", "sums");
    g_panel_item = uui_builder_item(g_ui, "main", "panel");
    for (int i = 0; i < KEYS; i++) g_key[i] = uui_builder_widget(g_ui, "main", NAMES[i].name, "button");
    uui_builder_menu(g_ui, "display_menu", NULL);   // a missing one is an error now,
    uui_builder_menu(g_ui, "sum_menu", NULL);       // not at the first right-click
    if (uui_builder_error(g_ui)) return uui_builder_run_error(g_ui);

    // Roles, resolved when a button draws, so a theme switch reaches them.
    for (int i = 0; i < KEYS; i++) {
        char c = (char)NAMES[i].value;
        if (c == '+' || c == '-' || c == '*' || c == '/') g_key[i]->bg = UUI_ROLE(selection_bg);
        if (g_key[i]->outlined) g_key[i]->bg = UUI_ROLE(field_bg);
        if (c == '.') g_key[i]->label = g_point_label;
    }
    tb->edgeless = tb->round = tb->accent_latch = 1;
    tb->bg = UUI_ROLE(panel_bg);
    measure();
    g_display->draw = calc_display_draw;

    uui_sumlist_init(&g_list);
    g_list.empty = "Nothing worked out yet";
    list->ops = &uui_sumlist_ops;
    list->widget = &g_list;
    list->id = ID_HISTORY;
    g_panel_item->hidden = !g_prefs.history;

    g_focusable[0] = (struct uui_focusable){ &g_list, &uui_sumlist_ops };
    g_focusable[1] = (struct uui_focusable){ g_clear_history, &uui_button_ops };
    g_focus_page[0] = g_focus_page[1] = g_panel_item;
    uui_focus_init(&g_focus, g_focusable, 2);
    g_focus.page = g_focus_page;

    struct uapp_desc desc = {
        .x          = 340,
        .y          = 150,
        .focus      = &g_focus,
        .on_open    = on_open,
        .on_draw    = on_draw,
        .on_widget  = on_widget,
        .on_command = on_command,
        .item_flags = item_flags,
        .on_key     = on_key,
        .on_press   = on_press,
        .on_release = on_release,
        .on_focus   = on_focus,
        .on_setting = on_setting,
        .on_font    = on_font,
        .on_resize  = on_resize,
    };
    if (!uui_builder_window(g_ui, "main", &desc)) return uui_builder_run_error(g_ui);
    g_root = desc.layout;
    return uapp_run(&desc);
}
