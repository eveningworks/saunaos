// File > Recent files (ui/uui_recent.h): a .ui row's `std=recent`, which
// uapp keeps filled with the files THIS app opened, read from the system's
// list (base/urecent.h) as the menu opens. A small app of its own, run
// headless by uapp (tools/lib/uitest/uitest_app.h): the list file seeded
// under the case's own /home, the submenu opened by the pointer and its
// rows read back from the menu bar's levels.
//
// What a broken version would still pass is the point of each check: the
// other app's newer files (a filter applied AFTER the cap shows too few),
// a deleted file (a list re-read only when its file changes keeps it), the
// Clear list that must leave the other app's lines.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "uitest_app.h"
#include "ui/uapp.h"
#include "ui/uui_builder.h"
#include "ui/uui_menubar.h"
#include "ui/uui_recent.h"
#include "ui/uui_stdcmd.h"
#include "base/urecent.h"
#include "base/upath.h"
#include "base/ulog.h"

#define APP "Recent Test"   // the window's title: no Start-menu entry names it otherwise

static const char UI[] =
    "window #main title=\"" APP "\" app-id=recenttest size=60x16 {\n"
    "    column margin=none gap=none {\n"
    "        menubar #menu menu=bar fill-w\n"
    "        label #status \"ready\" fill\n"
    "    }\n"
    "}\n"
    "menu #bar {\n"
    "    menu \"File\" {\n"
    "        item \"Open...\" command=open accel=\"Ctrl+O\"\n"
    "        item std=recent\n"
    "        separator\n"
    "        item std=quit\n"
    "    }\n"
    "}\n";

enum { CMD_OPEN = 1 };
static const struct uui_builder_name NAMES[] = { { "open", CMD_OPEN } };

static struct uui_builder *g_ui;
static struct uui_menubar *g_menu;
static struct uapp *g_app;

static void on_open(struct uapp *a) { g_app = a; }

static void on_command(struct uapp *a, int code) {
    const char *path = uui_recent_path(uapp_recent(a), code);
    ulogf("recenttest: command %d %s\n", code, path ? path : "-");
}

int uitest_app_main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    g_ui = uui_builder_parse("recenttest", UI, sizeof UI - 1, NAMES, 1);
    g_menu = uui_builder_widget(g_ui, "main", "menu", "menubar");
    if (uui_builder_error(g_ui)) return uui_builder_run_error(g_ui);
    struct uapp_desc desc = { .on_command = on_command, .on_open = on_open };
    if (!uui_builder_window(g_ui, "main", &desc)) return uui_builder_run_error(g_ui);
    return uapp_run(&desc);
}

// --- the list's file ----------------------------------------------------------

// Lines oldest first, as urecent writes them: `<epoch> <app>\t<path>`.
static void seed(const char *const *lines, int n) {
    char *text = calloc(1, 8192);
    for (int i = 0; text && i < n; i++) {
        strcat(text, lines[i]);
        strcat(text, "\n");
    }
    utest_check(text && uitest_file(urecent_file(), text), "the recent list is written");
    free(text);
}

static void touch(const char *path) { uitest_file(path, "x\n"); }

// --- the menu ------------------------------------------------------------------

static int open_file_menu(void) {
    int x, y, w, h;
    uitest_app_key(0x1B, 0);
    uitest_app_key(0x1B, 0);
    if (!uui_menubar_title_rect(g_menu, 0, &x, &y, &w, &h)) return 0;
    uitest_app_click_at(x + w / 2, y + h / 2);
    return uui_menubar_depth(g_menu) == 1;
}

// File opened and the pointer on Recent files: the submenu's level, or NULL.
static const struct uui_menu_level *open_recent(void) {
    int x, y, w, h;
    if (!open_file_menu() || !uui_menubar_item_rect(g_menu, 0, 1, &x, &y, &w, &h)) return NULL;
    uitest_app_move_to(x + w / 2, y + h / 2, 0);
    return uui_menubar_depth(g_menu) == 2 ? &g_menu->level[1] : NULL;
}

static unsigned flags(int code) { return g_menu->item_flags ? g_menu->item_flags(code) : 0; }

static int command_since(size_t mark, char *path, size_t cap) {
    char line[256];
    if (!uitest_log_find(mark, "recenttest: command ", line, sizeof line)) return -1;
    int code = -1;
    char p[200] = "";
    sscanf(strstr(line, "command ") + 8, "%d %199s", &code, p);
    snprintf(path, cap, "%s", p);
    return code;
}

// --- upath_tilde ----------------------------------------------------------------

static void check_tilde(void) {
    char *a = upath_tilde("/home/user/Documents"), *b = upath_tilde("/home/user"),
         *c = upath_tilde("/home/username/x"), *d = upath_tilde("/tmp/x");
    utest_check(a && !strcmp(a, "~/Documents"), "upath_tilde: a folder in the home is ~/...");
    utest_check(b && !strcmp(b, "~"), "upath_tilde: the home itself is ~");
    utest_check(c && !strcmp(c, "/home/username/x"), "upath_tilde: a home's NAME as a prefix is not the home");
    utest_check(d && !strcmp(d, "/tmp/x"), "upath_tilde: a path elsewhere is as it was");
    free(a); free(b); free(c); free(d);
}

int main(void) {
    uitest_begin("recent", "File > Recent files: std=recent filled from the system's list, this app's files");
    setenv("HOME", "/home/user", 1);
    check_tilde();

    // Four of ours, one gone from the disk; a dozen of another app's, NEWER
    // than all of ours, so a cap taken before the filter shows none of ours.
    const char *mine[] = { "/home/user/Documents/oldest.txt", "/home/user/Documents/letters/landlord.txt",
                           "/home/user/Desktop/todo.txt", "/home/user/Documents/shopping list.txt",
                           "/home/user/Documents/Customers/Northwind Traders/Invoices 2026/Quarter four/notes.md" };
    for (int i = 0; i < 5; i++) touch(mine[i]);
    static char lines[40][320];
    const char *seeded[40];
    int n = 0;
    snprintf(lines[n++], sizeof lines[0], "1797000000 " APP "\t%s", mine[0]);
    snprintf(lines[n++], sizeof lines[0], "1797000010 " APP "\t/home/user/gone.txt");   // never made
    snprintf(lines[n++], sizeof lines[0], "1797000020 " APP "\t%s", mine[1]);
    snprintf(lines[n++], sizeof lines[0], "1797000030 " APP "\t%s", mine[2]);
    snprintf(lines[n++], sizeof lines[0], "1797000040 " APP "\t%s", mine[4]);
    snprintf(lines[n++], sizeof lines[0], "1797000050 " APP "\t%s", mine[3]);
    for (int i = 0; i < 12; i++) {
        snprintf(lines[n], sizeof lines[0], "%d Image Viewer\t/home/user/Pictures/p%d.png", 1797000100 + i, i);
        touch(strchr(lines[n], '\t') + 1);
        n++;
    }
    for (int i = 0; i < n; i++) seeded[i] = lines[i];
    seed(seeded, n);

    char *argv[] = { "recenttest", NULL };
    if (!uitest_app_start(1, argv)) return uitest_end();

    utest_check(uapp_recent(g_app) != NULL, "a std=recent row gives the window a Recent list");
    const struct uui_menu_level *lv = open_recent();
    utest_check(lv != NULL, "Recent files opens a submenu on hover");
    if (!lv) { uitest_app_close(); return uitest_end(); }
    // 5 of ours on disk minus the one never made = 5 files, newest first, then a separator and Clear list.
    uitest_check_int("five files, a separator and Clear list -- the other app's dozen newer ones left out",
                     lv->count, 7);
    utest_check(!strcmp(lv->items[0].label, "shopping list.txt") && !strcmp(lv->items[0].accel, "~/Documents"),
                "the newest first: its name as the label, its folder (home as ~) where a key would be");
    utest_check(!strcmp(lv->items[2].label, "todo.txt") && !strcmp(lv->items[2].accel, "~/Desktop") &&
                !strcmp(lv->items[3].label, "landlord.txt") && !strcmp(lv->items[3].accel, "~/Documents/letters"),
                "...then the older ones in order; a file not on the disk is left out");
    utest_check(!strncmp(lv->items[1].accel, "\xE2\x80\xA6/", 4) && strstr(lv->items[1].accel, "/Quarter four") && !strstr(lv->items[1].accel, "Documents") &&
                strlen(lv->items[1].accel) < 60,
                "a long folder loses folders from the left (\xE2\x80\xA6/.../Quarter four)");
    utest_check(lv->items[0].icon && lv->items[0].style == UUI_MIS_NOTE,
                "each row has its file's icon, and its folder is a note, never bound as a key");
    utest_check(lv->items[5].label == NULL && !strcmp(lv->items[6].label, "Clear list") &&
                lv->items[6].code == UUI_CMD_RECENT_CLEAR,
                "a separator, then Clear list");
    utest_check(!(flags(UUI_CMD_RECENT) & UUI_MI_DISABLED) && !(flags(UUI_CMD_RECENT_0) & UUI_MI_DISABLED),
                "Recent files and its rows are enabled while it lists files");

    // A row's commit reaches on_command with its file.
    int x, y, w, h;
    size_t m = uitest_log_mark();
    char path[200];
    utest_check(uui_menubar_item_rect(g_menu, 1, 2, &x, &y, &w, &h), "the third row has a rect");
    uitest_app_click_at(x + w / 2, y + h / 2);
    utest_check(command_since(m, path, sizeof path) == UUI_CMD_RECENT_0 + 2 && !strcmp(path, mine[2]),
                "clicking a file's row sends UUI_CMD_RECENT_0 + i, and uui_recent_path() names the file");

    // A file deleted since: the list's file is unchanged, so only the
    // submenu's own check can see it.
    unlink(mine[3]);
    lv = open_recent();
    utest_check(lv && lv->count == 6 && !strcmp(lv->items[0].label, "notes.md"),
                "a file deleted since the list was read is gone when the submenu next opens");

    // Recorded by the app: to the top.
    struct uui_recent *r = uapp_recent(g_app);
    uui_recent_add(r, mine[0]);
    lv = open_recent();
    utest_check(lv && !strcmp(lv->items[0].label, "oldest.txt"), "a file the app records goes to the top");

    // Clear list: ours off the system list, the other app's kept.
    m = uitest_log_mark();
    utest_check(lv && uui_menubar_item_rect(g_menu, 1, lv->count - 1, &x, &y, &w, &h), "Clear list has a rect");
    uitest_app_click_at(x + w / 2, y + h / 2);
    char text[8192];
    uitest_read_file(urecent_file(), text, sizeof text);
    utest_check(command_since(m, path, sizeof path) < 0, "Clear list is carried out by uapp, never delivered");
    utest_check(!strstr(text, APP "\t") && strstr(text, "Image Viewer\t/home/user/Pictures/p11.png"),
                "...and takes this app's files off the system list, leaving the other app's");
    utest_check(open_file_menu() && (flags(UUI_CMD_RECENT) & UUI_MI_DISABLED),
                "with nothing to list, Recent files is greyed");
    utest_check(r->nrow == 1 && !strcmp(r->rows[0].label, "No recent files") && r->rows[0].sub == NULL &&
                g_menu->level[0].items[1].sub_count == 1,
                "...and keeps one greyed row, so it stays a submenu");

    // An app that remembers nothing records nothing.
    uui_recent_set_max(r, 0);
    uui_recent_add(r, mine[1]);
    uitest_read_file(urecent_file(), text, sizeof text);
    utest_check(!strstr(text, mine[1]), "with 0 rows wanted, an open is not recorded at all");
    uui_recent_set_max(r, 3);
    uui_recent_add(r, mine[1]);
    uui_recent_add(r, mine[2]);
    lv = open_recent();
    utest_check(lv && lv->count == 4 && !strcmp(lv->items[0].label, "todo.txt"),
                "recorded again, the list shows them; set_max() caps the rows");

    uitest_app_key(0x1B, 0);
    uitest_app_key(0x1B, 0);
    uitest_app_close();
    return uitest_end();
}
