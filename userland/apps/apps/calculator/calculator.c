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
#include "ui/uui_segmented.h"
#include "ui/uui_sumlist.h"
#include "ui/uui_toolbar.h"
#include "ui/utheme.h"
#include "media/uclip.h"
#include "base/ulog.h"
#include "base/uprefs.h"
#include "keyboard.h"
#include "win_proto.h"
#include "rt/sys.h"
#include "apps/apps/calculator/calc_display.h"
#include "apps/apps/calculator/calc_engine.h"
#include "apps/apps/calculator/calc_history.h"
#include <errno.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PASTE_MAX 4096   // more text than this is not a sum somebody copied

// A key of the pad is calc_input()'s character; the rest are past them.
enum {
    CMD_HISTORY = 0x100, CMD_CLEAR_HISTORY, CMD_COPY, CMD_PASTE, CMD_COPY_ANSWER, CMD_COPY_SUM,
    CMD_BASIC, CMD_SCIENTIFIC, CMD_DEGREES, CMD_RADIANS,
    CMD_SECOND, CMD_ANGLE, CMD_RANDOM,
    ID_HISTORY, ID_MODE,
};

static const struct uui_builder_name NAMES[] = {
    { "clear", 'C' }, { "backspace", 'B' }, { "percent", '%' }, { "divide", '/' },
    { "seven", '7' }, { "eight", '8' }, { "nine", '9' }, { "multiply", '*' },
    { "four", '4' }, { "five", '5' }, { "six", '6' }, { "minus", '-' },
    { "one", '1' }, { "two", '2' }, { "three", '3' }, { "plus", '+' },
    { "sign", 's' }, { "zero", '0' }, { "point", '.' }, { "equals", '=' },
    { "second", CMD_SECOND }, { "angle", CMD_ANGLE }, { "open", '(' }, { "close", ')' },
    { "sin", CALC_SIN }, { "cos", CALC_COS }, { "tan", CALC_TAN }, { "pi", CALC_PI },
    { "ln", CALC_LN }, { "log", CALC_LOG }, { "factorial", '!' }, { "euler", CALC_E },
    { "square", CALC_SQUARE }, { "root", CALC_SQRT }, { "power", '^' }, { "inverse", CALC_INVERSE },
    { "abs", CALC_ABS }, { "exponent", 'E' }, { "random", CMD_RANDOM }, { "answer", UEXPR_ANS },
#define KEYS 40
#define KEY_SECOND 20
#define KEY_ANGLE  21
#define KEY_ANSWER 39
    { "mode", ID_MODE },
    { "basic", CMD_BASIC }, { "scientific", CMD_SCIENTIFIC }, { "degrees", CMD_DEGREES }, { "radians", CMD_RADIANS },
    { "history", CMD_HISTORY }, { "clear_history", CMD_CLEAR_HISTORY }, { "copy", CMD_COPY },
    { "paste", CMD_PASTE }, { "copy_answer", CMD_COPY_ANSWER }, { "copy_sum", CMD_COPY_SUM },
};

// While 2nd is lit a key is its second self, and says so.
static const struct { int key, second; const char *label, *second_label; } SECOND[] = {
    { CALC_SIN, CALC_ASIN, "sin", "sin\xE2\x81\xBB\xC2\xB9" }, { CALC_COS, CALC_ACOS, "cos", "cos\xE2\x81\xBB\xC2\xB9" },
    { CALC_TAN, CALC_ATAN, "tan", "tan\xE2\x81\xBB\xC2\xB9" }, { CALC_LN, CALC_EXP, "ln", "e\xCB\xA3" },
    { CALC_LOG, CALC_TEN, "log", "10\xCB\xA3" }, { CALC_SQUARE, CALC_CUBE, "x\xC2\xB2", "x\xC2\xB3" },
    { CALC_SQRT, CALC_CBRT, "\xE2\x88\x9A", "\xE2\x88\x9B" }, { '^', CALC_ROOT, "x\xCA\xB8", "\xCA\xB8\xE2\x88\x9Ax" },
};
#define SECONDS ((int)(sizeof SECOND / sizeof SECOND[0]))
static int g_second;

struct calc_prefs { int history, scientific, radians; };
static const struct upref PREF_KEYS[] = {
    UPREF_BOOL_KEY("history", struct calc_prefs, history, 0),
    UPREF_BOOL_KEY("scientific", struct calc_prefs, scientific, 0),
    UPREF_BOOL_KEY("radians", struct calc_prefs, radians, 0),
};
static const struct uprefs PREFS = { "calculator.conf", PREF_KEYS, 3 };
static struct calc_prefs g_prefs;

static struct calc g_calc;
static struct calc_history g_hist;
static struct uui_sumlist g_list;
static struct uui_sumlist_row g_rows[CALC_HISTORY_MAX];   // strings owned

static struct uui_builder *g_ui;
static struct uui_layout *g_root;
static struct uui_custom *g_display;
static struct uui_item *g_panel_item, *g_functions;
static struct uui_segmented *g_mode;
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
        char *sum = calc_show(g_hist.item[i].expr, NULL, 0), *with = NULL;
        if (sum && g_hist.item[i].radians && asprintf(&with, "%s rad", sum) > 0) {
            free(sum);
            sum = with;
        }
        g_rows[i].sum = sum;
        g_rows[i].answer = strdup(v);
    }
    uui_sumlist_set(&g_list, g_rows, g_hist.count);
    g_clear_history->disabled = !g_hist.count;
    g_menu_row = -1;
}

static void say_unsaved(int rc) {
    if (rc < 0) ulogf("calculator: the history is not saved: %s\n", strerror(-rc));
}

// The display and the Ans key. The angle's unit is named in Basic too, once
// the sum has one: a pasted or remembered sine can.
static void show_sum(void) {
    calc_display_update(&g_calc);
    calc_display_note(!g_prefs.scientific && !calc_uses_angle(g_calc.expr) ? NULL : g_prefs.radians ? "Radians" : "Degrees");
    g_key[KEY_ANSWER]->disabled = !g_calc.have_last;
}

static void changed(struct uapp *a) {
    show_sum();
    uapp_redraw(a);
}

static void press(struct uapp *a, int key) {
    int keep = calc_input(&g_calc, key);
    changed(a);
    if (!keep) return;
    char *sum = calc_plain(&g_calc);
    if (!sum) return;
    uapp_flush(a);   // the answer first: saving waits for the disk
    say_unsaved(calc_history_add(&g_hist, sum, g_calc.value, g_prefs.radians && calc_uses_angle(sum)));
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
    // what the display wants, or the least is the window as it is. And put
    // back: no layout may follow, and it is drawn at these.
    int was_w = g_display->w, was_h = g_display->h;
    calc_display_measure(g_display);
    uui_layout_natural_size(g_root, w, h);
    g_display->w = was_w;
    g_display->h = was_h;
}

static void measure_least(struct uapp *a) {
    natural_size(&g_min_w, &g_min_h);
    uapp_set_min_size(a, g_min_w, g_min_h);
}

// `part` of the window shown or hidden. It brings its own width and takes it
// away, so the keys beside it stay as they are. A part that `grows` shares a
// larger window's extra room with the pad, so it brings as much again.
static void show_part(struct uapp *a, struct uui_item *part, int shown, int grows) {
    // Per part, the widths either side of showing it: the wider one may be
    // the screen's, and then says nothing about the room there was.
    static struct { int before, after; } width[2];
    int was_w, was_h, from = uapp_width(a);
    natural_size(&was_w, &was_h);
    int spare = uapp_width(a) - was_w;
    if (grows && spare > 0) spare = shown ? spare * 2 : spare / 2;
    part->hidden = !shown;
    measure_least(a);
    int to = g_min_w + spare;
    if (!shown && from == width[grows].after) to = width[grows].before;
    resize_to(a, to, uapp_height(a));
    if (shown) {
        width[grows].before = from;
        width[grows].after = uapp_width(a);
    }
}

// Kept once the window shows what changed: saving waits for the disk.
static void save_prefs(struct uapp *a, const struct calc_prefs *was) {
    uapp_redraw(a);
    uapp_flush(a);
    uprefs_save(&PREFS, &g_prefs, was);
}

static void toggle_history(struct uapp *a) {
    struct calc_prefs was = g_prefs;
    g_prefs.history = !g_prefs.history;
    if (!g_prefs.history) uui_focus_set(&g_focus, -1);
    show_part(a, g_panel_item, g_prefs.history, 0);
    save_prefs(a, &was);
}

// The keys' names, the display's note and the sum's angles, from the prefs and 2nd.
static void show_mode(void) {
    g_mode->selected = g_prefs.scientific;
    calc_set_angle(&g_calc, g_prefs.radians ? UEXPR_RADIANS : UEXPR_DEGREES);
    show_sum();
    g_key[KEY_ANGLE]->label = g_prefs.radians ? "Rad" : "Deg";
    g_key[KEY_SECOND]->bg = g_second ? UUI_ROLE(accent) : UUI_COLOR_UNSET;
    g_key[KEY_SECOND]->fg = g_second ? UUI_ROLE(accent_text) : UUI_COLOR_UNSET;
    for (int i = 0; i < KEYS; i++)
        for (int k = 0; k < SECONDS; k++)
            if (NAMES[i].value == SECOND[k].key) g_key[i]->label = g_second ? SECOND[k].second_label : SECOND[k].label;
}

static void set_scientific(struct uapp *a, int on) {
    if (on == g_prefs.scientific) { show_mode(); return; }
    struct calc_prefs was = g_prefs;
    g_prefs.scientific = on;
    g_second = 0;   // it would be lit out of sight
    show_part(a, g_functions, on, 1);
    show_mode();
    save_prefs(a, &was);
}

static void set_radians(struct uapp *a, int on) {
    struct calc_prefs was = g_prefs;
    g_prefs.radians = on;
    show_mode();
    save_prefs(a, &was);
}

static int second_of(int key) {
    for (int k = 0; g_second && k < SECONDS; k++)
        if (SECOND[k].key == key) return SECOND[k].second;
    return key;
}

static void random_number(struct uapp *a) {
    uint64_t r = 0;
    if (sys_getrandom(&r, sizeof r) != (int)sizeof r) return;
    calc_number(&g_calc, (double)(r >> 11) * 0x1p-53);
    changed(a);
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
    // Not the row's text: its "rad" is no part of a sum somebody pastes.
    char *sum = calc_show(g_hist.item[g_menu_row].expr, NULL, 0);
    copy_text(cmd == CMD_COPY_SUM ? sum : v);
    free(sum);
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
    case CMD_BASIC:
    case CMD_SCIENTIFIC: set_scientific(a, code == CMD_SCIENTIFIC); break;
    case CMD_DEGREES:
    case CMD_RADIANS: set_radians(a, code == CMD_RADIANS); break;
    case CMD_ANGLE:
        uui_focus_set(&g_focus, -1);
        set_radians(a, !g_prefs.radians);
        break;
    case CMD_SECOND:
        uui_focus_set(&g_focus, -1);
        g_second = !g_second;
        show_mode();
        break;
    case CMD_RANDOM:
        uui_focus_set(&g_focus, -1);
        random_number(a);
        break;
    default:
        uui_focus_set(&g_focus, -1);
        press(a, second_of(code));
    }
    uapp_redraw(a);
}

static unsigned item_flags(int code) {
    switch (code) {
    case CMD_HISTORY: return g_prefs.history ? UUI_MI_CHECKED : 0;
    case CMD_BASIC: return g_prefs.scientific ? 0 : UUI_MI_CHECKED;
    case CMD_SCIENTIFIC: return g_prefs.scientific ? UUI_MI_CHECKED : 0;
    case CMD_DEGREES: return !g_prefs.scientific ? UUI_MI_DISABLED : g_prefs.radians ? 0 : UUI_MI_CHECKED;
    case CMD_RADIANS: return !g_prefs.scientific ? UUI_MI_DISABLED : g_prefs.radians ? UUI_MI_CHECKED : 0;
    case CMD_CLEAR_HISTORY: return g_hist.count ? 0 : UUI_MI_DISABLED;
    case CMD_COPY:  return g_calc.done && g_calc.result != UEXPR_OK ? UUI_MI_DISABLED : 0;
    case CMD_PASTE: return uclip_peek_op() == UCLIP_NONE ? UUI_MI_DISABLED : 0;
    }
    return 0;
}

static void on_widget(struct uapp *a, int id, int reason) {
    (void)reason;
    if (id == ID_MODE) {
        set_scientific(a, g_mode->selected == 1);
        uapp_redraw(a);
        return;
    }
    int row = id == ID_HISTORY ? uui_sumlist_take(&g_list) : -1;
    if (row < 0 || row >= g_hist.count) return;
    // In the unit it was worked out in, which is then the window's.
    struct calc_prefs was = g_prefs;
    if (calc_uses_angle(g_hist.item[row].expr)) g_prefs.radians = g_hist.item[row].radians;
    show_mode();
    calc_recall(&g_calc, g_hist.item[row].expr, g_hist.item[row].value);
    changed(a);
    if (was.radians != g_prefs.radians) save_prefs(a, &was);
}

// The letters are Windows' Calculator's where it has one. Caps Lock is not
// a key of its own, but for e and E, which are two.
static int letter_of(int key) {
    if (key >= 'A' && key <= 'Z' && key != 'E') key += 'a' - 'A';
    static const struct { char letter; int key; } LETTERS[] = {
        { 's', CALC_SIN }, { 'o', CALC_COS }, { 't', CALC_TAN }, { 'n', CALC_LN }, { 'l', CALC_LOG },
        { 'p', CALC_PI }, { 'e', CALC_E }, { 'E', 'E' }, { 'q', CALC_SQUARE }, { '@', CALC_SQRT },
        { 'y', '^' }, { 'r', CALC_INVERSE }, { '|', CALC_ABS }, { 'a', UEXPR_ANS },
    };
    for (unsigned i = 0; i < sizeof LETTERS / sizeof LETTERS[0]; i++)
        if (LETTERS[i].letter == key) return second_of(LETTERS[i].key);
    return 0;
}

static int key_of(int key) {
    if (key > 0 && key < 0x7F && strchr("0123456789.+-*/^%()=!", key)) return key;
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
    return g_prefs.scientific ? letter_of(key) : 0;
}

static void on_key(struct uapp *a, int key, unsigned mods) {
    if (mods & (KEY_MOD_CTRL | KEY_MOD_ALT)) return;
    int k = key_of(key);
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
    show_sum();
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
    g_mode = uui_builder_widget(g_ui, "main", "mode", "segmented");
    g_functions = uui_builder_item(g_ui, "main", "functions");
    g_panel_item = uui_builder_item(g_ui, "main", "panel");
    for (int i = 0; i < KEYS; i++) g_key[i] = uui_builder_widget(g_ui, "main", NAMES[i].name, "button");
    uui_builder_menu(g_ui, "display_menu", NULL);   // a missing one is an error now,
    uui_builder_menu(g_ui, "sum_menu", NULL);       // not at the first right-click
    if (uui_builder_error(g_ui)) return uui_builder_run_error(g_ui);

    // Roles, resolved when a button draws, so a theme switch reaches them.
    for (int i = 0; i < KEYS; i++) {
        int c = NAMES[i].value;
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
    g_functions->hidden = !g_prefs.scientific;
    show_mode();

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
