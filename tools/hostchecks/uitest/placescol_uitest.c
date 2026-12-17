// The pieces the file chooser shares with the File Manager (F1): the places
// column's rows (ui/uui_places.h's tree helpers), which drives are the
// system's own, the listing with no ".." row whose Ctrl+H is the app's and
// not Up, and the breadcrumb's Home chip counted by its `chips` line.
//
// THE LOAD-BEARING CHECK is Ctrl+Backspace: it is Ctrl+H's code
// (api/keyboard.h), and a listing that took it as Backspace sent the
// chooser up a folder where the person asked for the dot-files.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include <string.h>
#include "ui/uui_places.h"
#include "ui/uui_fileview.h"
#include "ui/uui_pathbar.h"
#include "ui/uui_widget.h"
#include "ui/uui_describe.h"
#include "rt/sys.h"
#include "keyboard.h"
#include "uitest.h"

#define DIR "/home/pc"                                   // this case's own (uitest_host.c)

static struct uui_fileview fv;
static struct uui_pathbar pb;

static void on_line(void *ctx, const char *line) {
    int v;
    if (sscanf(line, "t: layout p.chips %d", &v) == 1) *(int *)ctx = v;
}

static int chips(void) {
    int v = -1;
    struct uui_describe d = { on_line, &v, "t", "p" };
    uui_pathbar_ops.describe(&pb, &d);
    return v;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("placescol", "the chooser's shared pieces: places rows, no '..', Ctrl+H, the Home chip");

    // --- the places column's rows ------------------------------------------
    struct uui_place sys = { .label = "System", .icon = "drive", .path = "/", .device = 1,
                             .total = 1000, .used = 250, .persistent = 1 };
    struct uui_place docs = { .label = "Documents", .icon = "place-documents", .path = DIR "/Documents" };
    struct uui_place devfs = { .label = "dev", .path = "/dev", .device = 1, .persistent = 1 };
    struct uui_place tmp = { .label = "Temporary", .path = "/tmp", .device = 1, .total = 100 };
    struct uui_place stick = { .label = "STICK", .path = "/media/s", .device = 1, .removable = 1 };
    struct uui_tree_node nd;
    char note[24];
    uui_places_tree_node(&sys, &nd, note, sizeof note);
    utest_checkf(nd.label == sys.label && nd.note && strstr(nd.note, "free") && nd.meter_on && nd.meter_pm == 250,
                 "a drive's row: its label, \"... free\" and a meter at 25%% (note '%s', %d per mille)",
                 nd.note ? nd.note : "-", nd.meter_pm);
    uui_places_tree_node(&docs, &nd, note, sizeof note);
    utest_check(nd.label == docs.label && nd.icon == docs.icon && !nd.note && !nd.meter_on,
                "a place's row: its label and icon, no note, no meter");
    utest_check(!uui_places_system_drive(&sys) && !uui_places_system_drive(&docs) &&
                !uui_places_system_drive(&stick),
                "System, a place and a USB stick are a person's");
    utest_check(uui_places_system_drive(&devfs) && uui_places_system_drive(&tmp),
                "/dev and a RAM-backed drive are the system's own");
    struct uui_tree t;
    uui_tree_init(&t, 0, 0, 100, 100, 0, 0);
    uui_places_tree_look(&t);
    utest_check(t.sel_style == UUI_SEL_ROUNDED && t.bar_overlay && t.meter_under && t.row_h > ugfx_char_h(),
                "the column's look: rounded pills, the overlay bar, meters under the names, taller rows");

    // --- the listing: no "..", Ctrl+H is not Up ------------------------------
    sys_mkdir(DIR);
    sys_mkdir(DIR "/sub");
    utest_check(uitest_file(DIR "/sub/a.txt", "a") && uitest_file(DIR "/sub/b.txt", "b"), "two files in a folder");
    struct uui_item items[1] = { { .ops = &uui_fileview_ops, .widget = &fv, .name = "fv" } };
    struct uitest_win win;
    uui_fileview_init(&fv, 0, 0, 600, 300);
    fv.no_up = 1;
    uitest_window(&win, items, 1, NULL, 600, 300);
    utest_check(uui_fileview_set_dir(&fv, DIR "/sub"), "the folder lists");
    utest_checkf(uui_fileview_row_count(&fv) == 2 && !fv.has_up, "no '..' row: two rows for two files (%d)",
                 uui_fileview_row_count(&fv));
    int took = uui_fileview_ops.key(&fv, '\b', KEY_MOD_CTRL);
    utest_checkf(!took && !strcmp(uui_fileview_dir(&fv), DIR "/sub"),
                 "Ctrl+H (Backspace's code with Ctrl) is the app's: not taken, still in sub (%s)",
                 uui_fileview_dir(&fv));
    took = uui_fileview_ops.key(&fv, '\b', 0);
    utest_checkf(took && !strcmp(uui_fileview_dir(&fv), DIR), "Backspace goes up (%s)", uui_fileview_dir(&fv));
    uui_fileview_free(&fv);

    // --- the breadcrumb's Home chip ------------------------------------------
    uui_pathbar_init(&pb, "System", "drive");
    pb.capsule = 1;
    pb.home = DIR;
    pb.home_icon = "place-home";
    pb.home_label = "Home";
    uui_pathbar_ops.set_geometry(&pb, 0, 0, 500, 32);
    uui_pathbar_set_path(&pb, DIR);
    utest_checkf(chips() == 1, "in the home folder: one chip, Home (%d)", chips());
    uui_pathbar_set_path(&pb, DIR "/sub");
    utest_checkf(chips() == 2, "below it: Home, sub (%d)", chips());
    uui_pathbar_set_path(&pb, "/usr/share");
    utest_checkf(chips() == 3, "outside it: System, usr, share (%d)", chips());
    uui_pathbar_free(&pb);
    return uitest_end();
}
