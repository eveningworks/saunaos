// Calculator: the window. calc_engine.c is the sum and what a key does to
// it, calc_prog.c the same for Programmer mode, calc_display.c the display,
// calc_history.c the remembered sums' file; this joins them to calculator.ui
// (ui/uui_builder.h).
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
#include "ui/uui_wordview.h"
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
#include "apps/apps/calculator/calc_prog.h"
#include <errno.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PASTE_MAX 4096   // more text than this is not a sum somebody copied

// A key of the pad is calc_input()'s character, one of Programmer's own keys
// CMD_PROG and calc_prog_input()'s; the rest are past them.
enum {
    CMD_HISTORY = 0x100, CMD_CLEAR_HISTORY, CMD_COPY, CMD_PASTE, CMD_COPY_ANSWER, CMD_COPY_SUM,
    CMD_BASIC, CMD_SCIENTIFIC, CMD_DEGREES, CMD_RADIANS,
    CMD_SECOND, CMD_ANGLE, CMD_RANDOM,
    CMD_PROGRAMMER, CMD_HEX, CMD_DEC, CMD_OCT,   // the bases, in BASES' order
    CMD_64, CMD_32, CMD_16, CMD_8,               // the sizes, in SIZES'
    CMD_SIZE, CMD_SIGNED,
    ID_HISTORY, ID_MODE, ID_WORD,
    CMD_PROG = 0x200,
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
    { "size", CMD_SIZE }, { "signed", CMD_SIGNED }, { "bit_open", CMD_PROG + '(' }, { "bit_close", CMD_PROG + ')' },
    { "and", CMD_PROG + PROG_AND }, { "or", CMD_PROG + PROG_OR }, { "xor", CMD_PROG + PROG_XOR }, { "not", CMD_PROG + PROG_NOT },
    { "lsh", CMD_PROG + PROG_LSH }, { "rsh", CMD_PROG + PROG_RSH }, { "rol", CMD_PROG + PROG_ROL }, { "ror", CMD_PROG + PROG_ROR },
    { "hex_d", CMD_PROG + 'D' }, { "hex_e", CMD_PROG + 'E' }, { "hex_f", CMD_PROG + 'F' }, { "swap", CMD_PROG + PROG_SWAP },
    { "hex_a", CMD_PROG + 'A' }, { "hex_b", CMD_PROG + 'B' }, { "hex_c", CMD_PROG + 'C' }, { "bit_answer", CMD_PROG + PROG_ANS },
#define KEYS 60
#define KEY_CLEAR  0
#define KEY_MOD    2
#define KEY_EIGHT  5
#define KEY_NINE   6
#define KEY_POINT  18
#define KEY_SECOND 20
#define KEY_ANGLE  21
#define KEY_ANSWER 39
#define KEY_SIZE   40
#define KEY_SIGNED 41
#define KEY_BIT_ANSWER 59
    { "mode", ID_MODE },
    { "basic", CMD_BASIC }, { "scientific", CMD_SCIENTIFIC }, { "programmer", CMD_PROGRAMMER },
    { "hex", CMD_HEX }, { "dec", CMD_DEC }, { "oct", CMD_OCT }, { "bits64", CMD_64 }, { "bits32", CMD_32 },
    { "bits16", CMD_16 }, { "bits8", CMD_8 }, { "degrees", CMD_DEGREES }, { "radians", CMD_RADIANS },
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

enum { BASIC, SCIENTIFIC, PROGRAMMER, MODES };
static const char *const MODE_WORDS[MODES] = { "basic", "scientific", "programmer" };
static const int BASES[] = { 16, 10, 8 }, SIZES[] = { 64, 32, 16, 8 };
static const char *const BASE_WORDS[] = { "hex", "dec", "oct" }, *const SIZE_WORDS[] = { "64", "32", "16", "8" };

struct calc_prefs { int history, mode, radians, base, size, is_unsigned; };   // `base` and `size` are indexes
static const struct upref PREF_KEYS[] = {
    UPREF_BOOL_KEY("history", struct calc_prefs, history, 0),
    UPREF_WORD_KEY("mode", struct calc_prefs, mode, MODE_WORDS, MODES, BASIC),
    UPREF_BOOL_KEY("radians", struct calc_prefs, radians, 0),
    UPREF_WORD_KEY("base", struct calc_prefs, base, BASE_WORDS, 3, 1),
    UPREF_WORD_KEY("bits", struct calc_prefs, size, SIZE_WORDS, 4, 0),
    UPREF_BOOL_KEY("unsigned", struct calc_prefs, is_unsigned, 0),
};
static const struct uprefs PREFS = { "calculator.conf", PREF_KEYS, (int)(sizeof PREF_KEYS / sizeof PREF_KEYS[0]) };
static struct calc_prefs g_prefs;

static struct calc g_calc;
static struct calc_prog g_prog;   // Programmer mode's sum: the other two share g_calc
static char *g_brought;           // sum_state() as Programmer, or the other two, was opened
static struct calc_history g_hist;
static struct uui_sumlist g_list;
static struct uui_sumlist_row g_rows[CALC_HISTORY_MAX];   // strings owned

static struct uui_builder *g_ui;
static struct uui_layout *g_root;
static struct uui_custom *g_display;
static struct uui_item *g_panel_item, *g_functions, *g_bit_keys, *g_word_item;
static struct uui_wordview g_word;
static struct uui_segmented *g_mode;
static struct uui_button *g_clear_history, *g_key[KEYS];
static char g_point_label[8] = ".";

// Reached only while the panel shows (uui_focus.page).
static struct uui_focusable g_focusable[3];
static const struct uui_item *g_focus_page[3];
static struct uui_focus g_focus;

static int g_menu_armed, g_menu_x, g_menu_y;   // a right-click's press, for its release
static int g_menu_row = -1;                    // the History row it was on, or -1

static int programmer(void) { return g_prefs.mode == PROGRAMMER; }

static struct prog_mode prog_mode(void) {
    return (struct prog_mode){ BASES[g_prefs.base], { SIZES[g_prefs.size], g_prefs.is_unsigned } };
}

// A history row's sum as a person reads it, to free(). `unit` says how it is
// to be read as well: "sin(90) rad", "A0 OR F hex 16-bit".
static char *row_sum(const struct calc_hist_item *it, int unit) {
    char *sum = NULL, *with = NULL;
    if (it->is_prog) {
        struct calc_prog p;
        calc_prog_init(&p);
        if (calc_prog_recall(&p, it->expr, it->mode, it->word)) sum = calc_prog_show(&p, 0);
        calc_prog_free(&p);
    } else {
        sum = calc_show(it->expr, NULL, 0);
    }
    if (!sum || !unit || (!it->is_prog && !it->radians)) return sum;
    char bits[16] = "";
    if (it->is_prog && it->mode.type.bits != 64) snprintf(bits, sizeof bits, " %d-bit", it->mode.type.bits);
    int n = it->is_prog ? asprintf(&with, "%s  %s%s%s", sum, it->mode.base == 16 ? "hex" : it->mode.base == 10 ? "dec" : "oct",
                                   bits, it->mode.type.is_unsigned ? " unsigned" : "")
                        : asprintf(&with, "%s rad", sum);
    if (n <= 0) return sum;
    free(sum);
    return with;
}

static void show_history(void) {
    uui_sumlist_set(&g_list, g_rows, 0);
    for (int i = 0; i < CALC_HISTORY_MAX; i++) {
        free((char *)g_rows[i].sum);
        free((char *)g_rows[i].answer);
        g_rows[i] = (struct uui_sumlist_row){ 0 };
        if (i >= g_hist.count) continue;
        const struct calc_hist_item *it = &g_hist.item[i];
        char v[CALC_SHOW_MAX > PROG_SHOW_MAX ? CALC_SHOW_MAX : PROG_SHOW_MAX];
        if (it->is_prog) calc_prog_show_value(it->word, it->mode, v);
        else calc_show_value(it->value, v);
        g_rows[i].sum = row_sum(it, 1);
        g_rows[i].answer = strdup(v);
    }
    uui_sumlist_set(&g_list, g_rows, g_hist.count);
    g_clear_history->disabled = !g_hist.count;
    g_menu_row = -1;
}

static void say_unsaved(int rc) {
    if (rc < 0) ulogf("calculator: the history is not saved: %s\n", strerror(-rc));
}

// The display, the word under it and the keys that depend on the sum. The
// angle's unit is named in Basic too, once the sum has one: a pasted or
// remembered sine can.
static void show_sum(void) {
    if (programmer()) {
        calc_display_update_prog(&g_prog);
        calc_display_note(NULL);
        g_word.blank = !calc_prog_word(&g_prog, &g_word.value);
        g_word.type = g_prog.mode.type;
        g_word.base = g_prog.mode.base;
        g_key[KEY_BIT_ANSWER]->disabled = !g_prog.have_last;
        return;
    }
    calc_display_update(&g_calc);
    calc_display_note(g_prefs.mode == BASIC && !calc_uses_angle(g_calc.expr) ? NULL : g_prefs.radians ? "Radians" : "Degrees");
    g_key[KEY_ANSWER]->disabled = !g_calc.have_last;
}

static void changed(struct uapp *a) {
    show_sum();
    uapp_redraw(a);
}

// `key` is calc_prog_input()'s in Programmer mode, else calc_input()'s.
static void press(struct uapp *a, int key) {
    int keep = programmer() ? calc_prog_input(&g_prog, key) : calc_input(&g_calc, key);
    changed(a);
    if (!keep) return;
    struct calc_hist_item it = { .is_prog = programmer() };
    it.expr = it.is_prog ? calc_prog_plain(&g_prog) : calc_plain(&g_calc);
    if (!it.expr) return;
    it.value = g_calc.value;
    it.word = g_prog.value;
    it.mode = g_prog.mode;
    it.radians = !it.is_prog && g_prefs.radians && calc_uses_angle(it.expr);
    uapp_flush(a);   // the answer first: saving waits for the disk
    say_unsaved(calc_history_add(&g_hist, &it));
    free(it.expr);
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
    // The panel brings its own width and takes it away, so the keys beside it
    // stay as they are. The wider window may be the screen's width, and then
    // says nothing about the room there was.
    static int before, after;
    int least, h, from = uapp_width(a);
    natural_size(&least, &h);
    g_panel_item->hidden = !g_prefs.history;
    measure_least(a);
    resize_to(a, !g_prefs.history && from == after ? before : from + g_min_w - least, uapp_height(a));
    if (g_prefs.history) {
        before = from;
        after = uapp_width(a);
    }
    save_prefs(a, &was);
}

static void show_parts(void) {
    g_panel_item->hidden = !g_prefs.history;
    g_functions->hidden = g_prefs.mode != SCIENTIFIC;
    g_bit_keys->hidden = g_word_item->hidden = !programmer();
}

static void light(struct uui_button *b, int on) {
    b->bg = on ? UUI_ROLE(accent) : UUI_COLOR_UNSET;
    b->fg = on ? UUI_ROLE(accent_text) : UUI_COLOR_UNSET;
}

// The keys' names and which there are, the display's note and the sum's
// unit or word, from the prefs and 2nd.
static void show_mode(void) {
    int prog = programmer();
    g_mode->selected = g_prefs.mode;
    calc_set_angle(&g_calc, g_prefs.radians ? UEXPR_RADIANS : UEXPR_DEGREES);
    calc_prog_set_mode(&g_prog, prog_mode());
    show_sum();
    g_key[KEY_CLEAR]->label = prog ? "AC" : "C";   // C is a digit there
    g_key[KEY_MOD]->label = prog ? "mod" : "%";
    g_key[KEY_POINT]->disabled = prog;
    g_key[KEY_EIGHT]->disabled = g_key[KEY_NINE]->disabled = prog && g_prog.mode.base < 10;
    for (int i = 0; i < KEYS; i++)
        if (NAMES[i].value >= CMD_PROG + 'A' && NAMES[i].value <= CMD_PROG + 'F') g_key[i]->disabled = g_prog.mode.base < 16;
    static const char *const SIZE_NAMES[] = { "64-bit", "32-bit", "16-bit", "8-bit" };
    g_key[KEY_SIZE]->label = SIZE_NAMES[g_prefs.size];
    g_key[KEY_ANGLE]->label = g_prefs.radians ? "Rad" : "Deg";
    light(g_key[KEY_SECOND], g_second);
    light(g_key[KEY_SIGNED], !g_prefs.is_unsigned);
    for (int i = 0; i < KEYS; i++)
        for (int k = 0; k < SECONDS; k++)
            if (NAMES[i].value == SECOND[k].key) g_key[i]->label = g_second ? SECOND[k].second_label : SECOND[k].label;
}

// The mode's sum and its answer as one string, to free(): is it still the one
// that was here before? Not the base, which only reads it another way.
static char *sum_state(void) {
    char *s = NULL, *plain = programmer() ? calc_prog_plain(&g_prog) : calc_plain(&g_calc);
    uint64_t v = 0;
    int done = programmer() ? g_prog.done : g_calc.done;
    if (programmer()) calc_prog_word(&g_prog, &v);
    else if (done) memcpy(&v, &g_calc.value, sizeof v);
    if (plain && asprintf(&s, "%s %d %llx", plain, done, (unsigned long long)v) < 0) s = NULL;
    free(plain);
    return s;
}

// THE NUMBER ON SHOW GOES ALONG between Programmer and the other two, its
// fraction dropped on the way in; a sum not worked out stays behind, and so
// does everything while the sum is what it was at the last switch, so looking
// at a number in the other mode and coming back changes neither. A number no
// word holds stays too, and one the word is too small for makes it 64 bits.
static void carry_over(int to) {
    char *now = sum_state();
    int same = now && g_brought && !strcmp(now, g_brought);
    free(now);
    if (same) return;
    double v;
    uint64_t w;
    if (to != PROGRAMMER) {
        if (!g_prog.len) { calc_input(&g_calc, 'C'); return; }
        if (!calc_prog_word(&g_prog, &w) || (!g_prog.done && (g_prog.len > 1 || g_prog.tok[0].kind != PROG_NUM))) return;
        v = g_prefs.is_unsigned ? (double)w : (double)(int64_t)w;
        char t[CALC_SHOW_MAX];
        uexpr_format(v, t, sizeof t);
        calc_recall(&g_calc, t, v);
        return;
    }
    if (!g_calc.len) { calc_prog_input(&g_prog, PROG_CLEAR); return; }
    if (!calc_lone_number(&g_calc, &v)) return;
    if (g_prefs.is_unsigned ? v <= -1 || v >= 0x1p64 : v < -0x1p63 || v >= 0x1p63) return;
    w = v < 0 ? (uint64_t)(int64_t)v : (uint64_t)v;
    if (uword_view(w, prog_mode().type) != w) g_prefs.size = 0;
    calc_prog_set_mode(&g_prog, prog_mode());
    calc_prog_set_answer(&g_prog, w);
}

// To another mode, whose keys bring their own size. The keys beside the pad
// share a larger window's extra width with it, so they bring as much again.
static void set_mode(struct uapp *a, int mode, int carry) {
    // Each mode's size as it was left, while the window is as the last switch
    // made it: a larger mode's may be the screen's, which says nothing about
    // the room there was.
    static struct { int w, h; } left[MODES], given;
    if (mode == g_prefs.mode) { show_mode(); return; }
    int from = g_prefs.mode, w = uapp_width(a), h = uapp_height(a), least_w, least_h;
    struct calc_prefs was = g_prefs;
    int crossing = from == PROGRAMMER || mode == PROGRAMMER;
    if (crossing && carry) carry_over(mode);
    g_prefs.mode = mode;
    g_second = 0;   // it would be lit out of sight
    if (!programmer() && g_focus.current == 2) uui_focus_set(&g_focus, -1);

    natural_size(&least_w, &least_h);
    int spare = w - least_w;
    if (spare > 0 && from == BASIC) spare *= 2;
    else if (spare > 0 && mode == BASIC) spare /= 2;
    show_parts();
    show_mode();
    if (crossing) {
        free(g_brought);
        g_brought = sum_state();
    }
    measure_least(a);
    if (w != given.w || h != given.h) memset(left, 0, sizeof left);
    left[from].w = w;
    left[from].h = h;
    if (left[mode].w) resize_to(a, left[mode].w, left[mode].h);
    else resize_to(a, g_min_w + spare, h + g_min_h - least_h);
    given.w = uapp_width(a);
    given.h = uapp_height(a);
    save_prefs(a, &was);
}

// The prefs after a change of `was`, shown and kept.
static void changed_prefs(struct uapp *a, const struct calc_prefs *was) {
    show_mode();
    save_prefs(a, was);
}

static void set_radians(struct uapp *a, int on) {
    struct calc_prefs was = g_prefs;
    g_prefs.radians = on;
    changed_prefs(a, &was);
}

static void set_word(struct uapp *a, int base, int size, int is_unsigned) {
    struct calc_prefs was = g_prefs;
    g_prefs.base = base;
    g_prefs.size = size;
    g_prefs.is_unsigned = is_unsigned;
    changed_prefs(a, &was);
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

static void copy_word(uint64_t v, struct prog_mode m) {
    char t[UWORD_TEXT_MAX];
    uword_format(v, m.type, m.base, 0, t);
    copy_text(t);
}

static void copy(void) {
    if (programmer()) {
        if (g_prog.done) { copy_word(g_prog.value, g_prog.mode); return; }
        char *s = g_prog.len ? calc_prog_show(&g_prog, 0) : strdup("0");
        copy_text(s);
        free(s);
        return;
    }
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
    int took = !text ? 0 : programmer() ? calc_prog_paste(&g_prog, text) : calc_paste(&g_calc, text);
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
    const struct calc_hist_item *it = &g_hist.item[g_menu_row];
    if (cmd == CMD_COPY_SUM) {
        char *sum = row_sum(it, 0);
        copy_text(sum);
        free(sum);
    } else if (it->is_prog) {
        copy_word(it->word, it->mode);
    } else {
        char v[CALC_SHOW_MAX];
        calc_copy_value(it->value, v);
        copy_text(v);
    }
}

// --- what uapp calls --------------------------------------------------------------

// The pad's key as calc_prog_input() has it: its letters are digits there.
static int prog_key(int code) {
    return code == 'C' ? PROG_CLEAR : code == 'B' ? PROG_BACK : code == 's' ? PROG_SIGN : code == '.' ? 0 : code;
}

static void on_command(struct uapp *a, int code) {
    if (code >= CMD_HEX && code <= CMD_8) {   // Base and Word size, each a run of choices
        if (code <= CMD_OCT) set_word(a, code - CMD_HEX, g_prefs.size, g_prefs.is_unsigned);
        else set_word(a, g_prefs.base, code - CMD_64, g_prefs.is_unsigned);
        return;
    }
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
    case CMD_SCIENTIFIC:
    case CMD_PROGRAMMER: set_mode(a, code == CMD_BASIC ? BASIC : code == CMD_SCIENTIFIC ? SCIENTIFIC : PROGRAMMER, 1); break;
    case CMD_SIZE:
        uui_focus_set(&g_focus, -1);
        set_word(a, g_prefs.base, (g_prefs.size + 1) % 4, g_prefs.is_unsigned);
        break;
    case CMD_SIGNED:
        uui_focus_set(&g_focus, -1);
        set_word(a, g_prefs.base, g_prefs.size, !g_prefs.is_unsigned);
        break;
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
        press(a, !programmer() ? second_of(code) : code >= CMD_PROG ? code - CMD_PROG : prog_key(code));
    }
    uapp_redraw(a);
}

static unsigned item_flags(int code) {
    switch (code) {
    case CMD_HISTORY: return g_prefs.history ? UUI_MI_CHECKED : 0;
    case CMD_BASIC: return g_prefs.mode == BASIC ? UUI_MI_CHECKED : 0;
    case CMD_SCIENTIFIC: return g_prefs.mode == SCIENTIFIC ? UUI_MI_CHECKED : 0;
    case CMD_PROGRAMMER: return programmer() ? UUI_MI_CHECKED : 0;
    case CMD_DEGREES: return g_prefs.mode != SCIENTIFIC ? UUI_MI_DISABLED : g_prefs.radians ? 0 : UUI_MI_CHECKED;
    case CMD_RADIANS: return g_prefs.mode != SCIENTIFIC ? UUI_MI_DISABLED : g_prefs.radians ? UUI_MI_CHECKED : 0;
    case CMD_HEX:
    case CMD_DEC:
    case CMD_OCT: return !programmer() ? UUI_MI_DISABLED : code - CMD_HEX == g_prefs.base ? UUI_MI_CHECKED : 0;
    case CMD_64:
    case CMD_32:
    case CMD_16:
    case CMD_8: return !programmer() ? UUI_MI_DISABLED : code - CMD_64 == g_prefs.size ? UUI_MI_CHECKED : 0;
    case CMD_SIGNED: return !programmer() ? UUI_MI_DISABLED : g_prefs.is_unsigned ? 0 : UUI_MI_CHECKED;
    case CMD_CLEAR_HISTORY: return g_hist.count ? 0 : UUI_MI_DISABLED;
    case CMD_COPY:
        if (programmer()) return g_prog.done && g_prog.result != UEXPR_OK ? UUI_MI_DISABLED : 0;
        return g_calc.done && g_calc.result != UEXPR_OK ? UUI_MI_DISABLED : 0;
    case CMD_PASTE: return uclip_peek_op() == UCLIP_NONE ? UUI_MI_DISABLED : 0;
    }
    return 0;
}

static int index_of(const int *list, int n, int v) {
    for (int i = 0; i < n; i++)
        if (list[i] == v) return i;
    return 0;
}

// A remembered sum again, in the mode, the word and the unit it was worked
// out in, which are then the window's.
static void use_again(struct uapp *a, int row) {
    if (row < 0 || row >= g_hist.count) return;
    const struct calc_hist_item *it = &g_hist.item[row];
    if (it->is_prog || programmer()) set_mode(a, it->is_prog ? PROGRAMMER : calc_uses_angle(it->expr) ? SCIENTIFIC : BASIC, 0);
    struct calc_prefs was = g_prefs;
    if (it->is_prog) {
        g_prefs.base = index_of(BASES, 3, it->mode.base);
        g_prefs.size = index_of(SIZES, 4, it->mode.type.bits);
        g_prefs.is_unsigned = it->mode.type.is_unsigned;
        calc_prog_recall(&g_prog, it->expr, it->mode, it->word);
    } else {
        if (calc_uses_angle(it->expr)) g_prefs.radians = it->radians;
        show_mode();
        calc_recall(&g_calc, it->expr, it->value);
    }
    show_mode();
    changed(a);
    if (memcmp(&was, &g_prefs, sizeof was)) save_prefs(a, &was);
}

static void on_widget(struct uapp *a, int id, int reason) {
    if (id == ID_MODE) {
        set_mode(a, g_mode->selected, 1);
        uapp_redraw(a);
    } else if (id == ID_HISTORY) {
        use_again(a, uui_sumlist_take(&g_list));
    } else if (id == ID_WORD) {
        int what = uui_wordview_take(&g_word);
        if (what == UUI_WORDVIEW_NONE) return;
        if (reason != UUI_REASON_KEY) uui_focus_set(&g_focus, -1);   // the pad's keys again
        if (what >= UUI_WORDVIEW_HEX) { set_word(a, what - UUI_WORDVIEW_HEX, g_prefs.size, g_prefs.is_unsigned); return; }
        calc_prog_flip(&g_prog, what);
        changed(a);
    }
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

// C's signs, and no letter but hex's digits: 'c' clears nothing here.
static int prog_key_of(int key) {
    if (key >= 'a' && key <= 'f') return key - 'a' + 'A';
    if ((key >= 'A' && key <= 'F') || (key > 0 && key < 0x7F && strchr("0123456789+-*/%&|^~<>()=", key))) return key;
    switch (key) {
    case 'x': case 'X': case 0xD7: return '*';
    case 0xF7: return '/';
    case 0x2212: return '-';
    case '\r': case '\n': return '=';
    case '\b': return PROG_BACK;
    case KEY_DELETE: case 27: return PROG_CLEAR;
    }
    return 0;
}

static int key_of(int key) {
    if (programmer()) return prog_key_of(key);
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
    return g_prefs.mode == SCIENTIFIC ? letter_of(key) : 0;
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
    calc_prog_init(&g_prog);
    uprefs_load(&PREFS, &g_prefs);
    calc_history_load(&g_hist);

    g_ui = uui_builder_load("calculator", NAMES, (int)(sizeof NAMES / sizeof NAMES[0]));
    if (!g_ui) return 1;
    g_display = uui_builder_widget(g_ui, "main", "display", "custom");
    g_clear_history = uui_builder_widget(g_ui, "main", "clear_history", "button");
    struct uui_toolbar *tb = uui_builder_widget(g_ui, "main", "toolbar", "toolbar");
    struct uui_item *list = uui_builder_item(g_ui, "main", "sums");
    g_mode = uui_builder_widget(g_ui, "main", "mode", "segmented");
    if (g_mode) g_mode->snug = 1;   // three of the longest name's width is wider than Basic's keys
    g_functions = uui_builder_item(g_ui, "main", "functions");
    g_bit_keys = uui_builder_item(g_ui, "main", "bit_keys");
    g_word_item = uui_builder_item(g_ui, "main", "word");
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
    uui_wordview_init(&g_word);
    g_word_item->ops = &uui_wordview_ops;
    g_word_item->widget = &g_word;
    g_word_item->id = ID_WORD;
    show_parts();
    show_mode();
    g_brought = sum_state();

    g_focusable[0] = (struct uui_focusable){ &g_list, &uui_sumlist_ops };
    g_focusable[1] = (struct uui_focusable){ g_clear_history, &uui_button_ops };
    g_focusable[2] = (struct uui_focusable){ &g_word, &uui_wordview_ops };
    g_focus_page[0] = g_focus_page[1] = g_panel_item;
    g_focus_page[2] = g_word_item;
    uui_focus_init(&g_focus, g_focusable, 3);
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
