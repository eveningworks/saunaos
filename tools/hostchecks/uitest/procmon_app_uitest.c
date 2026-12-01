// uitest-app: userland/apps/system/procmon
//
// Process Monitor's own main, headless on the host (tools/lib/uitest/
// uitest_app.h), with the case playing the kernel: the program's
// PMON_START is answered with the ring it made, and uitest_pmon_put()
// writes events into it exactly as kernel/proc/pmon.c lays them out (a pad
// before a record that would cross a page). Each uitest_app_tick() is one of
// the program's drains.
//
// WHAT A BROKEN VERSION WOULD STILL PASS: a count of rows says nothing
// about WHICH rows, so every filter is checked by the process the selected
// row names, and the chips by each class's own count; the history cap is
// checked by the number of the oldest event kept moving, not by the row
// count alone, which a store that kept everything would also show.
//
// THE TABLE SCROLLS WITH MORE ROWS THAN FIT: the history test's thousands
// of rows, Home and End (the wheel, the thumb and the trough are the
// table's own, tested with uui_table elsewhere).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uitest_app.h"
#include "keyboard.h"
#include "syscall_abi.h"
#include "setting_abi.h"
#include "pmon_abi.h"
#include "ui/uui_filterbar.h"
#include "ui/uui_textbox.h"

extern struct uui_filterbar g_pm_filters;   // the app's (pm_view.c): its editor's field

static size_t g_mark;

// The value after `key ` on the last `procmon: <what>` line.
static int field(const char *what, const char *key, char *out, size_t cap) {
    char line[1024], needle[64];
    snprintf(needle, sizeof needle, "procmon: %s", what);
    if (!uitest_log_find(g_mark, needle, line, sizeof line)) return 0;
    char k[32];
    snprintf(k, sizeof k, " %s ", key);
    const char *p = strstr(line, k);
    if (!p) return 0;
    p += strlen(k);
    size_t n = strcspn(p, " \n");
    if (n >= cap) n = cap - 1;
    memcpy(out, p, n);
    out[n] = '\0';
    return 1;
}

static long long num(const char *what, const char *key) {
    char v[32];
    return field(what, key, v, sizeof v) ? atoll(v) : -9999;
}

static int chip(int i) {
    char line[512];
    if (!uitest_log_find(g_mark, "procmon: chips ", line, sizeof line)) return -1;
    const char *p = strstr(line, "chips ") + 6;
    for (int k = 0; k < i; k++) p = strchr(p, ' ') + 1;
    return atoi(p);
}

static void status(char *out, size_t cap) {
    char line[512];
    out[0] = '\0';
    if (uitest_log_find(g_mark, "procmon: status ", line, sizeof line))
        snprintf(out, cap, "%s", strstr(line, "status ") + 7);
}

// The centre of the table's row `row`, in view order, at column offset dx.
static void row_at(int row, int dx, int *x, int *y) {
    int tx, ty, tw, th;
    uitest_app_widget("events", &tx, &ty, &tw, &th);
    int rh = (int)num("rows", "rowh");
    *x = tx + dx;
    *y = ty + (int)num("rows", "headh") + (row - (int)num("state", "top")) * rh + rh / 2;
}

// A row's Process cell, for the right-click menu about it.
static void process_cell(int row, int *x, int *y) {
    row_at(row, 0, x, y);
    *x = (int)num("rows", "proc_x") + (int)num("rows", "proc_w") / 2;
}

// The centre of what the layout log names `key` ("chips.slot 2"), clicked. 0 when it is not laid out.
static int click_layout(const char *key) {
    char line[256], needle[64];
    snprintf(needle, sizeof needle, "procmon: layout %s ", key);
    int x, y, w, h;
    if (!uitest_log_find(g_mark, needle, line, sizeof line) ||
        sscanf(strstr(line, needle) + strlen(needle), "%d %d %d %d", &x, &y, &w, &h) != 4)
        return 0;
    uitest_app_click_at(x + w / 2, y + h / 2);
    return 1;
}

static void put_set(void) {
    // toywm (12) starts notepad (214), which looks for its options, opens a
    // file, reads a setting and ends; fontd (30) reads a font; netd (40)
    // reads a socket; privd (50) opens its ring.
    uitest_pmon_put(PMON_CLASS_PROCESS, SYS_SPAWN, 12, 214, 300000, "/bin/notepad", 0, 214);
    uitest_pmon_put(PMON_CLASS_FILE, SYS_OPEN, 214, -2, 21000, "/home/user/.config/notepad.conf", 0, 0);
    uitest_pmon_put(PMON_CLASS_FILE, SYS_OPEN, 214, 3, 30000, "/home/user/notes.txt", 0, 0);
    uitest_pmon_put(PMON_CLASS_SETTINGS, SYS_SETTING, 214, -2, 9000, "notepad.font_size", 0, SETTING_OP_GET);
    uitest_pmon_put(PMON_CLASS_FILE, SYS_READ, 30, 4096, 52000, "/usr/share/fonts/sans.ttf", 0, 4096);
    uitest_pmon_put(PMON_CLASS_NETWORK, SYS_READ, 40, 512, 8000, 0, 0, 3);
    uitest_pmon_put(PMON_CLASS_IPC, SYS_SHM_OPEN, 50, 4, 7000, "privd.ring", 0, 0);
    uitest_pmon_put(PMON_CLASS_PROCESS, PMON_OP_EXIT, 214, 0, 0, 0, 0, 0);
}

int main(void) {
    uitest_begin("procmon_app", "Process Monitor's own main, headless: events, chips, filters, find, history");
    uitest_setting("desktop.layout_log", "on");
    uitest_euid = 0;   // what privd's elevated spawn makes it
    // 8 MiB of history, so the history test fills it with a few thousand events.
    uitest_file("/etc/procmon.conf", "history_mib=8\n");

    g_mark = uitest_log_mark();
    char *argv[] = { "procmon", NULL };
    if (!uitest_app_start(1, argv)) return uitest_end();
    utest_check(!strcmp(uitest_app_title(), "Process Monitor"), "the window is titled Process Monitor");
    uitest_check_int("the monitor is armed for every class", uitest_pmon_classes(), PMON_CLASS_ALL);
    uitest_check_int("nothing is shown before anything happened", num("state", "rows"), 0);

    // --- events arrive, and each chip counts its class --------------------------
    put_set();
    uitest_app_tick(1);
    uitest_check_int("every event is a row", num("state", "rows"), 8);
    uitest_check_int("...and is kept", num("state", "events"), 8);
    uitest_check_int("All counts every event", chip(0), 8);
    uitest_check_int("File counts the three file calls", chip(1), 3);
    uitest_check_int("Settings counts the setting", chip(2), 1);
    uitest_check_int("Process counts the spawn and the exit", chip(3), 2);
    uitest_check_int("Network counts the socket read", chip(4), 1);
    uitest_check_int("IPC counts the ring", chip(5), 1);
    uitest_check_int("autoscroll keeps the newest in view", num("state", "autoscroll"), 1);

    // --- a row, and the process it names ---------------------------------------
    int x, y;
    row_at(1, 40, &x, &y);
    uitest_app_click_at(x, y);
    char v[160];
    field("selected", "op", v, sizeof v);
    utest_checkf(!strcmp(v, "Open"), "the second row is notepad's Open (%s)", v);
    field("selected", "proc", v, sizeof v);
    utest_checkf(!strcmp(v, "notepad"), "...named by the spawn before it (%s)", v);
    field("selected", "path", v, sizeof v);
    utest_checkf(!strcmp(v, "/home/user/.config/notepad.conf"), "...with its path (%s)", v);

    // --- a chip picks a class -----------------------------------------------------
    // The chips in order: All, File, Settings, Process, Network, IPC.
    utest_check(click_layout("chips.slot 2"), "the Settings chip is laid out");
    uitest_check_int("a click on the Settings chip picks the Settings class", num("state", "class"),
                     PMON_CLASS_SETTINGS);
    uitest_check_int("...and only the setting shows", num("state", "rows"), 1);
    click_layout("chips.slot 0");
    uitest_check_int("All shows every event again", num("state", "rows"), 8);

    // --- Include and Exclude from a cell's right-click menu ------------------------
    // The Process column is the second; the first row's process is toywm.
    process_cell(1, &x, &y);
    uitest_app_rclick_at(x, y);
    uitest_app_key(KEY_ARROW_DOWN, 0);
    uitest_app_key('\n', 0);
    uitest_check_int("Include 'notepad' adds a filter", num("state", "filters"), 1);
    uitest_check_int("...and only notepad's four events show", num("state", "rows"), 4);
    row_at(0, 40, &x, &y);
    uitest_app_click_at(x, y);
    field("selected", "proc", v, sizeof v);
    utest_checkf(!strcmp(v, "notepad"), "the first row left is notepad's (%s)", v);

    // The pill's remove button takes the filter away.
    int px, py, pw, ph;
    utest_check(uui_filterbar_rect(&g_pm_filters, 0, &px, &py, &pw, &ph), "the filter is a pill");
    int part = -1;
    for (int dx = pw - 1; dx > 0; dx--)
        if (uui_filterbar_at(&g_pm_filters, px + dx, py + ph / 2, &part) == 0 && part == UUI_FB_REMOVE) {
            uitest_app_click_at(px + dx, py + ph / 2);
            break;
        }
    uitest_check_int("its x removes it", num("state", "filters"), 0);
    uitest_check_int("...and every event shows again", num("state", "rows"), 8);

    process_cell(1, &x, &y);
    uitest_app_rclick_at(x, y);
    uitest_app_key(KEY_ARROW_DOWN, 0);
    uitest_app_key(KEY_ARROW_DOWN, 0);
    uitest_app_key('\n', 0);
    uitest_check_int("Exclude 'notepad' adds a filter", num("state", "filters"), 1);
    uitest_check_int("...and the four others show", num("state", "rows"), 4);
    // Off again through the pill's own menu: right-click, Remove (its third row).
    utest_check(uui_filterbar_rect(&g_pm_filters, 0, &px, &py, &pw, &ph), "the Exclude filter is a pill");
    uitest_app_rclick_at(px + pw / 3, py + ph / 2);
    uitest_app_key(KEY_ARROW_DOWN, 0);
    uitest_app_key(KEY_ARROW_DOWN, 0);
    uitest_app_key('\n', 0);
    uitest_check_int("the pill's menu removes it", num("state", "filters"), 0);

    // --- the filter editor's field takes Ctrl+A, not the window -----------------
    utest_check(uui_filterbar_rect(&g_pm_filters, uui_filterbar_count(&g_pm_filters), &px, &py, &pw, &ph),
                "+ Add is drawn");
    uitest_app_click_at(px + pw / 2, py + ph / 2);
    utest_check(uui_filterbar_editing(&g_pm_filters), "+ Add opens the filter editor");
    uitest_app_key('\t', 0);
    uitest_app_key('\t', 0);
    uitest_app_type("abc");
    utest_checkf(!strcmp(uui_textbox_text(&g_pm_filters.value), "abc"), "typing reaches its value field (%s)",
                 uui_textbox_text(&g_pm_filters.value));
    uitest_app_key(0x01, KEY_MOD_CTRL);   // Ctrl+A: select all of it
    uitest_app_type("z");
    utest_checkf(!strcmp(uui_textbox_text(&g_pm_filters.value), "z"),
                 "Ctrl+A selected the field's text, so a key replaced it (%s)", uui_textbox_text(&g_pm_filters.value));
    // Ctrl+C and Ctrl+V need the clipboard, which the host has not got:
    // tools/tests/gui/procmon_test.py checks them on the guest.
    uitest_app_key(0x1B, 0);
    utest_check(!uui_filterbar_editing(&g_pm_filters), "Esc closes the editor");
    uitest_check_int("...and adds nothing", num("state", "filters"), 0);

    // --- Find ---------------------------------------------------------------------
    uitest_app_key(0x06, KEY_MOD_CTRL);
    uitest_check_int("Ctrl+F opens the find bar", num("state", "find"), 1);
    uitest_app_type("fonts");
    uitest_app_key('\n', 0);
    field("selected", "proc", v, sizeof v);
    utest_checkf(!strcmp(v, "30") || !strcmp(v, "?"), "Enter goes to fontd's read (%s)", v);
    field("selected", "path", v, sizeof v);
    utest_checkf(!strcmp(v, "/usr/share/fonts/sans.ttf"), "...the event holding the text (%s)", v);
    // The filter bar had the focus (+ Add was clicked): the find field's
    // keys must not reach it too, or Enter opens its editor.
    utest_check(!uui_filterbar_editing(&g_pm_filters), "...and the keys typed there reach nothing else");
    uitest_check_int("a found event turns autoscroll off, so it stays in view", num("state", "autoscroll"), 0);
    uitest_app_key(0x1B, 0);
    uitest_check_int("Esc closes the find bar", num("state", "find"), 0);

    // --- Pause --------------------------------------------------------------------
    uitest_app_key(0x05, KEY_MOD_CTRL);
    uitest_check_int("Ctrl+E pauses: nothing is armed", uitest_pmon_classes(), 0);
    utest_check(!uitest_pmon_put(PMON_CLASS_FILE, SYS_OPEN, 214, 0, 0, "/x", 0, 0),
                "...so the kernel records nothing");
    uitest_app_key(0x05, KEY_MOD_CTRL);
    uitest_check_int("Ctrl+E again captures every class", uitest_pmon_classes(), PMON_CLASS_ALL);

    // What the ring holds at a pause is shown then, not after a Clear.
    long long before = num("state", "events");
    uitest_pmon_put(PMON_CLASS_FILE, SYS_OPEN, 214, 0, 0, "/tmp/at-the-pause", 0, 0);
    uitest_app_key(0x05, KEY_MOD_CTRL);
    uitest_check_int("pausing shows what the ring took before it", num("state", "events"), before + 1);
    utest_check(click_layout("toolbar.button 2"), "the Clear button is laid out");
    uitest_check_int("Clear empties the table", num("state", "events"), 0);
    uitest_app_key(0x05, KEY_MOD_CTRL);
    uitest_app_tick(1);
    uitest_check_int("...and nothing from before it comes back", num("state", "events"), 0);
    long long first0 = num("chips", "first");   // numbers go on counting past a Clear

    // --- exec and fork: who a pid is changes ---------------------------------------
    // toywm spawns sh (300), which forks a subshell (301) and then execs
    // cat in place: 300's later events are cat's, 301's still sh's.
    uitest_pmon_put(PMON_CLASS_PROCESS, SYS_SPAWN, 12, 300, 1000, "/bin/sh", 0, 300);
    uitest_pmon_put(PMON_CLASS_PROCESS, SYS_FORK, 300, 301, 1000, 0, 0, 301);
    uitest_pmon_put(PMON_CLASS_FILE, SYS_OPEN, 300, -2, 1000, "/tmp/before-exec", 0, 0);
    uitest_pmon_put(PMON_CLASS_PROCESS, SYS_EXEC, 300, 0, 1000, "/bin/cat", 0, 0);
    uitest_pmon_put(PMON_CLASS_FILE, SYS_OPEN, 300, -2, 1000, "/tmp/after-exec", 0, 0);
    uitest_pmon_put(PMON_CLASS_FILE, SYS_OPEN, 301, -2, 1000, "/tmp/in-the-fork", 0, 0);
    uitest_app_tick(1);
    uitest_app_key(0x06, KEY_MOD_CTRL);
    uitest_app_type("after-exec");
    uitest_app_key('\n', 0);
    field("selected", "proc", v, sizeof v);
    utest_checkf(!strcmp(v, "cat"), "after an exec the pid is the new program's (%s)", v);
    uitest_app_key(0x1B, 0);
    uitest_app_key(0x06, KEY_MOD_CTRL);
    for (int i = 0; i < 10; i++) uitest_app_key(0x08, 0);
    uitest_app_type("before-exec");
    uitest_app_key('\n', 0);
    field("selected", "proc", v, sizeof v);
    utest_checkf(!strcmp(v, "sh"), "...and what it did before the exec stays sh's (%s)", v);
    for (int i = 0; i < 11; i++) uitest_app_key(0x08, 0);
    uitest_app_type("in-the-fork");
    uitest_app_key('\n', 0);
    field("selected", "path", v, sizeof v);
    utest_checkf(!strcmp(v, "/tmp/in-the-fork"), "Find goes to the forked child's open (%s)", v);
    field("selected", "proc", v, sizeof v);
    utest_checkf(!strcmp(v, "sh"), "a fork's child is its parent's copy (%s)", v);
    uitest_app_key(0x1B, 0);

    utest_check(click_layout("toolbar.button 1"), "the Autoscroll button is laid out");
    uitest_check_int("the Autoscroll button turns it on again", num("state", "autoscroll"), 1);

    // --- the history: 8 MiB, the oldest dropped ------------------------------------
    static char path[1001];
    memset(path, 'p', sizeof path - 1);
    path[0] = '/';
    int put = 0;
    for (int batch = 0; batch < 6; batch++) {
        for (int i = 0; i < 2000; i++) put += uitest_pmon_put(PMON_CLASS_FILE, SYS_OPEN, 214, 3, 1000, path, 0, 0);
        uitest_app_tick(1);
    }
    uitest_check_int("the kernel's ring kept every event between two drains", put, 12000);
    long long kept = num("state", "events");
    utest_checkf(kept > 4000 && kept < 12000, "8 MiB keeps some of 12 000 events of 1 KiB (%lld)", kept);
    long long first = num("chips", "first");
    utest_checkf(first > first0, "the oldest went first: the first event kept is %lld, not %lld", first, first0);
    utest_checkf(num("chips", "evicted") == first - first0, "...and every dropped one is counted (%lld)",
                 num("chips", "evicted"));
    utest_checkf(num("chips", "bytes") <= 8 << 20, "the store stays under its size (%lld)", num("chips", "bytes"));
    uitest_check_int("every kept event is a row", num("state", "rows"), kept);
    long long rows = num("state", "rows"), vis = num("state", "visible");
    uitest_check_int("autoscroll shows the last rows", num("state", "top"), rows - vis);
    char st[256];
    status(st, sizeof st);
    utest_checkf(strstr(st, "History ") && strstr(st, " of 8 MiB"), "the status bar says how full the history is (%s)", st);

    // Home and End move the view over more rows than fit.
    uitest_app_click("events");
    uitest_app_key(KEY_HOME, 0);
    uitest_check_int("Home goes to the first row", num("state", "top"), 0);
    uitest_app_key(KEY_END, 0);
    uitest_check_int("End goes to the last", num("state", "top"), rows - vis);

    uitest_check_int("closing it ends the monitor", uitest_app_close(), 0);
    uitest_check_int("...which lets the ring go", uitest_pmon_classes(), -1);
    return uitest_end();
}
