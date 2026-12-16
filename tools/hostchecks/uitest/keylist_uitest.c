// uui_keylist -- a shortcut's combinations as keycaps -- through the real router: the value reads back
// canonically; a click on a keycap records it again and the next combination replaces only that one;
// + records another and a bare modifier keeps it listening; Esc cancels and Backspace removes; the x
// removes one; a combination the list already holds is not doubled; one ANOTHER action owns waits on
// a conflict line (Cancel leaves both lists alone, Use it here moves it); the undo button shows only
// while the list differs from its default, and puts the default back.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include <string.h>
#include "uitest.h"
#include "ui/uui_keylist.h"
#include "keyboard.h"

static struct uui_keylist k;
static int arms, changes, takes;
static const char *owned_by_other;   // a combination another action holds, or NULL
static char taken[KEYCOMBO_TEXT_MAX];

static void on_arm(void *ctx, int armed) { (void)ctx; arms += armed ? 1 : 0; }
static void on_change(void *ctx) { (void)ctx; changes++; }
static const char *owner_of(void *ctx, const char *combo) {
    (void)ctx;
    return owned_by_other && !strcmp(combo, owned_by_other) ? "File Manager" : 0;
}
static void on_take(void *ctx, const char *combo) {
    (void)ctx;
    takes++;
    snprintf(taken, sizeof taken, "%s", combo);
}

static void oks(const char *name, const char *got, const char *want) {
    char d[160];
    snprintf(d, sizeof d, "got \"%s\", want \"%s\"", got, want);
    utest_check_detail(!strcmp(got, want), name, d);
}

static const char *value(void) {
    static char v[256];
    if (!uui_keylist_value(&k, v, sizeof v)) v[0] = '\0';
    return v;
}

// WHERE EACH PART IS, from the widget's own describe -- never an offset worked out here.
struct find { const char *part; int index, x, y, w, h, found; };
static void on_line(void *ctx, const char *line) {
    struct find *f = ctx;
    char part[48];
    int i, x, y, w, h;
    if (sscanf(line, "t: layout k.%47s %d %d %d %d %d", part, &i, &x, &y, &w, &h) == 6 &&
        !strcmp(part, f->part) && i == f->index) {
        f->x = x; f->y = y; f->w = w; f->h = h; f->found = 1;
    } else if (sscanf(line, "t: layout k.%47s %d %d %d %d", part, &x, &y, &w, &h) == 5 &&
               !strcmp(part, f->part) && f->index < 0) {
        f->x = x; f->y = y; f->w = w; f->h = h; f->found = 1;
    }
}
static int find(const char *part, int index, int *cx, int *cy) {
    struct find f = { part, index, 0, 0, 0, 0, 0 };
    struct uui_describe d = { on_line, &f, "t", "k" };
    uui_keylist_ops.describe(&k, &d);
    *cx = f.x + f.w / 2;
    *cy = f.y + f.h / 2;
    return f.found;
}

static struct uitest_win win;

// Its natural size, at the window's right edge, as a settings row would place it.
static void place(void) {
    int w, h;
    uui_keylist_ops.natural_size(&k, &w, &h);
    uui_keylist_ops.set_geometry(&k, 600 - w, 20, w, h);
}

static int click(const char *part, int index) {
    int x, y;
    place();
    if (!find(part, index, &x, &y)) return 0;
    uitest_click_at(&win, x, y);
    place();
    return 1;
}

static void press(int key, unsigned mods) {
    uitest_key(&win, key, mods);
    place();
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("keylist", "a shortcut's combinations as keycaps");
    uui_keylist_init(&k, "shift+super+s,  print screen", "Shift+Super+S, Print Screen");
    k.on_arm = on_arm;
    k.on_change = on_change;
    k.owner_of = owner_of;
    k.on_take = on_take;
    struct uui_item items[] = { { .ops = &uui_keylist_ops, .widget = &k, .id = 5, .name = "k" } };
    uitest_window(&win, items, 1, 0, 640, 200);
    struct uui_focusable ring[] = { { &k, &uui_keylist_ops } };
    struct uui_focus focus;
    uui_focus_init(&focus, ring, 1);
    uitest_set_focus(&win, &focus);
    uui_focus_set(&focus, 0);
    place();

    oks("a hand-written list reads back canonically", value(), "Shift+Super+S, Print Screen");
    int x, y;
    utest_check_detail(!find("keylist.undo", -1, &x, &y), "at its default there is no undo button", "");
    utest_check_detail(find("keylist.key", 1, &x, &y) && find("keylist.x", 1, &x, &y) && find("keylist.add", -1, &x, &y),
                       "each combination is a keycap with its x, and + follows them", "");

    // Re-record the second only.
    utest_check_detail(click("keylist.key", 1) && k.armed == 1 && arms == 1,
                       "a click on a keycap records that one (and asks the app to stand its shortcuts down)", "");
    press(KEY_CTRL, KEY_MOD_CTRL);
    utest_check_detail(k.armed == 1, "a bare modifier keeps it listening", "");
    press(0x10, KEY_MOD_CTRL | KEY_MOD_SHIFT);   // Ctrl+Shift+P arrives as its control code
    oks("the next combination replaces only that keycap", value(), "Shift+Super+S, Ctrl+Shift+P");
    utest_check_detail(k.armed == -1, "...and it stops listening", "");
    utest_check_detail(find("keylist.undo", -1, &x, &y), "differing from its default, the undo button shows", "");

    // + adds one; a duplicate of its own is not doubled.
    click("keylist.add", -1);
    utest_check_detail(k.armed == k.count, "+ records a new one", "");
    press('E', KEY_MOD_SUPER);
    oks("...appended", value(), "Shift+Super+S, Ctrl+Shift+P, Super+E");
    click("keylist.add", -1);
    press('E', KEY_MOD_SUPER);
    oks("one it already holds is not doubled", value(), "Shift+Super+S, Ctrl+Shift+P, Super+E");

    // Esc cancels, Backspace removes the one being recorded.
    click("keylist.key", 0);
    press(0x1B, 0);
    oks("Esc cancels a recording and changes nothing", value(), "Shift+Super+S, Ctrl+Shift+P, Super+E");
    click("keylist.key", 2);
    press(0x08, 0);
    oks("Backspace while recording removes that keycap", value(), "Shift+Super+S, Ctrl+Shift+P");

    // The x.
    click("keylist.x", 1);
    oks("a keycap's x removes it", value(), "Shift+Super+S");

    // A conflict: Cancel, then Use it here.
    owned_by_other = "Super+E";
    click("keylist.add", -1);
    press('E', KEY_MOD_SUPER);
    utest_check_detail(k.pending_at >= 0 && find("keylist.take", -1, &x, &y) && find("keylist.cancel", -1, &x, &y),
                       "a combination another action owns waits on a conflict line", "");
    int h0 = k.h;
    utest_check_detail(h0 > ugfx_char_h() * 2, "...which makes the control taller", "");
    oks("...and is not added yet", value(), "Shift+Super+S");
    click("keylist.cancel", -1);
    oks("Cancel leaves the list as it was", value(), "Shift+Super+S");
    utest_check_detail(k.pending_at < 0 && takes == 0, "...the owner untouched, and the line gone", "");
    click("keylist.add", -1);
    press('E', KEY_MOD_SUPER);
    click("keylist.take", -1);
    oks("Use it here adds it", value(), "Shift+Super+S, Super+E");
    utest_check_detail(takes == 1 && !strcmp(taken, "Super+E"), "...and asks the app to take it from its owner", taken);
    owned_by_other = 0;

    // Undo.
    int before = changes;
    click("keylist.undo", -1);
    oks("the undo button puts the default back", value(), "Shift+Super+S, Print Screen");
    utest_check_detail(changes > before && !find("keylist.undo", -1, &x, &y), "...announced, and the button goes", "");

    // "none" is unbound on purpose (base/ushortcuts.h): no keycap.
    uui_keylist_set(&k, "none");
    oks("a stored \"none\" reads as no keys", value(), "");
    uui_keylist_set(&k, "Shift+Super+S, Print Screen");

    // The keyboard: Right steps to a keycap, Delete removes it.
    k.focus = 1;   // the first keycap's body
    press(KEY_ARROW_RIGHT, 0);
    press(KEY_DELETE, 0);
    oks("Right then Delete removes the next keycap", value(), "Shift+Super+S");

    // A conflict waiting while Delete removes another keycap: the conflict is dropped, not shifted.
    uui_keylist_set(&k, "Ctrl+A, Ctrl+B");
    owned_by_other = "Super+E";
    click("keylist.key", 1);
    press('E', KEY_MOD_SUPER);
    k.focus = 1;   // the first keycap's body
    press(KEY_DELETE, 0);
    utest_check_detail(k.pending_at < 0, "Delete while a conflict waits drops the conflict", "");
    oks("...and removes only the focused keycap", value(), "Ctrl+B");
    owned_by_other = 0;

    // THE STORE'S LIMIT: no + once the longest combination would not fit, and a re-recording past it refused.
    uui_keylist_set(&k, "Ctrl+Alt+Shift+Super+Print Screen");
    k.max_len = 40;
    place();
    utest_check_detail(!find("keylist.add", -1, &x, &y), "past the store's limit + is not offered", "");
    k.max_len = 63;
    uui_keylist_set(&k, "Ctrl+A, Ctrl+B");
    click("keylist.key", 0);
    k.max_len = 16;   // the list now holds 14 bytes; a longer first key would pass 16
    press(0x10, KEY_MOD_CTRL | KEY_MOD_ALT | KEY_MOD_SHIFT);
    oks("a re-recording that would not fit is refused", value(), "Ctrl+A, Ctrl+B");
    k.max_len = 0;

    uui_keylist_free(&k);
    uitest_window_free(&win);
    return uitest_end();
}
