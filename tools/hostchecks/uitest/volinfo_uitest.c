// A volume in uui_fileinfo's cards (Properties of a disk or a share, and
// the File Manager's pane): how full it is and of what.
//
// THE LOAD-BEARING CHECKS: a count that went into a volume mounted below
// this one is right about everything but which folder is the largest; and
// the bar's free part, which a bar drawn over the USED bytes alone has not,
// while every number beside it is still true.
#include <stdio.h>
#include <string.h>
#include "ui/uui_fileinfo.h"
#include "ui/utheme.h"
#include "rt/sys.h"
#include "userfs_abi.h"
#include "uitest.h"

#define DISK "/home/disk"                                // this case's own (uitest_host.c)

static struct uui_fileinfo info;
static struct ufileinfo fi;
static struct uitest_win win;
static struct uui_item items[1] = { { .ops = &uui_fileinfo_ops, .widget = &info, .name = "info" } };

static int sized(const char *path, int bytes) {
    char text[4001];
    memset(text, 'x', sizeof text);
    text[bytes] = 0;
    return uitest_file(path, text);
}

static void show(int w) {
    int h = uui_fileinfo_height(&info, w);
    uitest_window_free(&win);
    uitest_window(&win, items, 1, NULL, w, h);
    uui_fileinfo_set_geometry(&info, 0, 0, w, h);
    uitest_frame(&win);
}

// The bar's colour at `pm` of its length, half way down.
static uint32_t bar_at(int pm) {
    int x, y, w, h;
    if (!uui_fileinfo_bar_rect(&info, &x, &y, &w, &h)) { utest_check(0, "the bar is there"); return 0; }
    return uitest_pixel_at(&win, x + w * pm / 1000, y + h / 2);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("volinfo", "a volume's cards: what fills it, what is free, a share's state");

    // --- the count stays on the volume ---------------------------------------
    sys_mkdir(DISK);
    sys_mkdir(DISK "/big"); sys_mkdir(DISK "/small"); sys_mkdir(DISK "/other"); sys_mkdir(DISK "/other/in");
    utest_check(sized(DISK "/big/a", 3000) && sized(DISK "/small/b", 1000) && sized(DISK "/loose", 500) &&
                sized(DISK "/other/in/c", 4000), "a disk of three folders, one with another disk in it");
    uitest_mount(DISK, 5000, 10000);
    uitest_mount(DISK "/other/in", 4000, 8000);
    utest_check(ufileinfo_load(&fi, DISK, UFI_WALK), "it loads");
    while (ufileinfo_walk(&fi, 1)) {}
    uitest_check_int("what another volume holds is not counted", (long)fi.bytes, 4500);

    struct uvolinfo v;
    utest_check(uvolinfo_load(DISK, &v), "the volume mounted there is found");
    uui_fileinfo_init(&info);
    uui_fileinfo_set_volume(&info, &v, &fi);
    show(480);
    uitest_keep(&win, "disk");
    utest_checkf(info.nshare == 3 && !strcmp(info.share[0].name, "big") && !strcmp(info.share[1].name, "small"),
                 "its folders, the largest first (%s, %s)", info.share[0].name, info.share[1].name);
    uitest_check_int("the rest is what the filesystem uses beyond them", (long)info.rest, 1000);
    utest_check(bar_at(150) == UTHEME_ACCENT, "the bar begins with the largest folder, in the accent");
    utest_check(bar_at(350) == utheme_action(UTHEME_ACT_VIEW), "...then the next, in its own colour");
    utest_check(bar_at(600) == uui_fileinfo_line() && bar_at(950) == uui_fileinfo_line(), "...and its second half, free, is pale");

    int x, y, w, h;
    utest_check(uui_fileinfo_share_rect(&info, 1, &x, &y, &w, &h), "the second folder's row is there");
    uitest_click_at(&win, x + w / 2, y + h / 2);
    uitest_check_int("a click on it picks it", uui_fileinfo_take_share(&info), 1);

    // --- a share: nothing counted, its state in words and on a dot -------------
    struct uvolinfo s = { .point = "/net/media", .label = "media", .server = "nas", .fs = "smb", .remote = 1,
                          .source = "//nas/media", .state = USERFS_ST_CONNECTED, .note = "SMB 3.1.1, signed",
                          .total = 1000, .used = 250 };
    uui_fileinfo_set_volume(&info, &s, 0);
    show(480);
    uitest_keep(&win, "share");
    utest_checkf(!strcmp(info.subtitle, "Network share on nas \xc2\xb7 connected"), "a share says where and how it is ('%s')", info.subtitle);
    utest_check(!info.nshare && bar_at(100) == utheme_action(UTHEME_ACT_VIEW) && bar_at(500) == uui_fileinfo_line(),
                "...used and free alone on its bar");
    uint32_t up = info.dot;
    s.used = 950;
    uui_fileinfo_set_volume(&info, &s, 0);
    show(480);
    utest_check(bar_at(500) == utheme_action(UTHEME_ACT_DANGER), "nearly full, it is drawn as a danger");

    s.state = USERFS_ST_UNREACHABLE;
    s.total = s.used = 0;
    strlcpy(s.note, "No answer from nas on port 445 for ten seconds", sizeof s.note);
    uui_fileinfo_set_volume(&info, &s, 0);
    show(480);
    uitest_keep(&win, "noanswer");
    utest_check(info.dot && info.dot != up && !uui_fileinfo_bar_rect(&info, &x, &y, &w, &h),
                "no answer: another dot, and no bar of a size nobody knows");

    // --- the File Manager's pane: narrow, a value too long for it wraps --------
    info.compact = 1;
    uui_fileinfo_set_volume(&info, &s, 0);
    int tall = uui_fileinfo_height(&info, 220);
    show(220);
    uitest_keep(&win, "pane");
    strlcpy(s.note, "No answer", sizeof s.note);
    uui_fileinfo_set_volume(&info, &s, 0);
    utest_checkf(tall > uui_fileinfo_height(&info, 220), "in the pane a long reason takes the lines it needs (%d, %d)",
                 tall, uui_fileinfo_height(&info, 220));

    // --- a disc image is always full: no bar -----------------------------------
    struct uvolinfo cd = { .point = "/media/D", .label = "D", .fs = "iso9660", .image = 1, .readonly = 1, .total = 10, .used = 10 };
    uui_fileinfo_set_volume(&info, &cd, 0);
    show(220);
    utest_check(!uui_fileinfo_bar_rect(&info, &x, &y, &w, &h), "a disc image has no bar: it is always full");
    return uitest_end();
}
