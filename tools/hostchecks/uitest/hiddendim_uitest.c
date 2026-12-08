// A hidden file shown, drawn faded: uui_fileview's dim_dotfiles fades a
// dot-name's row (Details' text) and washes its artwork (Icons), and
// ugfx_blit_alpha_faded() -- the desktop's way, over a wallpaper -- lets
// what is beneath show through. Explorer's ghosted hidden item.
//
// THE LOAD-BEARING CHECK is the pair of icons with the SAME artwork: off,
// the dot-file's art is drawn like its neighbour's; on, it is lighter.
// A predicate that answered without the art being washed passes the
// first half only.
#include <string.h>
#include <stdlib.h>
#include "ui/uui_fileview.h"
#include "ui/uui_widget.h"
#include "ui/ugfx.h"
#include "rt/sys.h"
#include "uitest.h"

#define DIR "/home/hd"                                   // this case's own (uitest_host.c)

static struct uui_fileview fv;

// The art box's brightness: the channels summed over the cell's top
// `px` rows, where the icon is drawn (the label is below it).
static long art_light(struct uitest_win *w, int row) {
    int x, y, cw, ch;
    if (!uui_fileview_cell_rect(&fv, row, &x, &y, &cw, &ch)) return -1;
    long sum = 0;
    int px = cw < ch / 2 ? cw : ch / 2;
    for (int yy = y + 2; yy < y + 2 + px; yy++)
        for (int xx = x; xx < x + cw; xx++) {
            uint32_t p = uitest_pixel_at(w, fv.table.x + xx, fv.table.y + yy);
            sum += (p >> 16 & 0xFF) + (p >> 8 & 0xFF) + (p & 0xFF);
        }
    return sum;
}

static int faded(int row) { return fv.table.fade && fv.table.fade(fv.table.ctx, row); }

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("hiddendim", "hidden files drawn faded: the file view and the faded blit");

    sys_mkdir(DIR);
    utest_check(uitest_file(DIR "/.secret.txt", "x") && uitest_file(DIR "/plain.txt", "x"),
                "a dot-file and a plain one, of one type");

    struct uui_item items[1] = { { .ops = &uui_fileview_ops, .widget = &fv, .name = "fv" } };
    struct uitest_win win;
    uui_fileview_init(&fv, 0, 0, 600, 300);
    uitest_window(&win, items, 1, NULL, 600, 300);
    utest_check(uui_fileview_set_dir(&fv, DIR), "the folder lists");
    int dot = uui_fileview_row_of(&fv, ".secret.txt"), plain = uui_fileview_row_of(&fv, "plain.txt");
    utest_check(dot >= 0 && plain >= 0, "both are rows (no filter: the view shows what it is given)");

    // --- the predicate, Details' fade -------------------------------------
    utest_check(!faded(dot) && !faded(plain), "off: nothing is faded");
    fv.dim_dotfiles = 1;
    utest_check(faded(dot) && !faded(plain), "on: the dot-file fades, its neighbour does not");
    utest_check(!fv.has_up || !faded(0), "\"..\" is never a hidden file");

    // --- Icons: the art washed ---------------------------------------------
    uui_fileview_set_mode(&fv, UUI_FILEVIEW_ICONS);
    fv.dim_dotfiles = 0;
    uitest_frame(&win);
    long off_dot = art_light(&win, dot), off_plain = art_light(&win, plain);
    fv.dim_dotfiles = 1;
    uitest_frame(&win);
    long on_dot = art_light(&win, dot), on_plain = art_light(&win, plain);
    utest_checkf(off_dot > 0 && labs(off_dot - off_plain) * 50 < off_plain,
                 "off: the two icons are drawn alike (%ld vs %ld)", off_dot, off_plain);
    utest_checkf(on_plain == off_plain, "on: the plain icon is untouched (%ld vs %ld)", on_plain, off_plain);
    utest_checkf(on_dot > off_dot + off_dot / 20,
                 "on: the dot-file's art is washed lighter (%ld, was %ld)", on_dot, off_dot);
    uitest_window_free(&win);
    uui_fileview_free(&fv);

    // --- ugfx_blit_alpha_faded: what is beneath shows through --------------
    uint32_t dst[4], src[4] = { 0xFF000000u, 0xFF000000u, 0x80000000u, 0x00000000u };
    struct ugfx_surface s;
    for (int i = 0; i < 4; i++) dst[i] = 0xFFFFFF;
    memset(&s, 0, sizeof s);
    s.pixels = dst; s.w = 4; s.h = 1;
    ugfx_blit_alpha_faded(&s, 0, 0, 4, 1, src, 4, 128);
    utest_checkf((dst[0] & 0xFF) >= 126 && (dst[0] & 0xFF) <= 129,
                 "an opaque black pixel at 128 is half grey (%u)", dst[0] & 0xFF);
    utest_checkf((dst[2] & 0xFF) > (dst[0] & 0xFF), "a half-transparent one fainter still (%u)", dst[2] & 0xFF);
    utest_check(dst[3] == 0xFFFFFF, "a transparent one leaves the white");
    for (int i = 0; i < 4; i++) dst[i] = 0xFFFFFF;
    ugfx_blit_alpha_faded(&s, 0, 0, 4, 1, src, 4, 255);
    utest_check(dst[0] == 0 && dst[1] == 0, "at 255 it is ugfx_blit_alpha()");
    return uitest_end();
}
