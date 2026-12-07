// uui_thumbstrip's caption and cell shape (the DOS window's snapshots, userland/utils/w16/dossnapui16.c):
// with `label` set each cell has its caption drawn centred under it, the strip asks for the caption's
// line, a click on the caption is the cell's, and `aspect_w` x `aspect_h` with `cell_h` make 4:3 cells
// of that height. Without them -- the Image Viewer's strip -- the cell is the font-derived 16:9 one.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include "uitest.h"
#include "ui/uui_thumbstrip.h"

#define W 600
#define CELL 60

static uint32_t px[3][8 * 6];
static struct uimg im[3];

static const struct uimg *thumb(void *ctx, int i, int size) {
    (void)ctx; (void)size;
    return i >= 0 && i < 3 ? &im[i] : 0;
}

static const char *label(void *ctx, int i) {
    (void)ctx;
    static const char *const t[] = { "18:41", "18:34", "18:21" };
    return i >= 0 && i < 3 ? t[i] : "";
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("thumbstrip_caption", "the filmstrip's captions and cell shape");
    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 8 * 6; k++) px[i][k] = 0xFF000000u | (uint32_t)(0x40 * (i + 1)) << 8;
        im[i] = (struct uimg){ 8, 6, px[i], 0 };
    }

    // The Image Viewer's strip: no caption, its 16:9 cell four lines high.
    struct uui_thumbstrip plain;
    uui_thumbstrip_init(&plain);
    uui_thumbstrip_set(&plain, 3, thumb, 0);
    int pw, ph;
    uui_thumbstrip_ops.natural_size(&plain, &pw, &ph);

    struct uui_thumbstrip t;
    uui_thumbstrip_init(&t);
    uui_thumbstrip_set(&t, 3, thumb, 0);
    t.label = label;
    t.aspect_w = 4;
    t.aspect_h = 3;
    t.cell_h = CELL;
    int nw, nh;
    uui_thumbstrip_ops.natural_size(&t, &nw, &nh);
    uitest_check_int("a captioned strip asks for its cell and at least the caption's line more than 2 rings",
                     nh >= CELL + ugfx_char_h(), 1);

    struct uui_item items[] = {
        { .ops = &uui_thumbstrip_ops, .widget = &t, .id = 1, .name = "strip" },
    };
    struct uitest_win win;
    uitest_window(&win, items, 1, 0, W, nh + 40);
    uui_thumbstrip_ops.set_geometry(&t, 0, 20, W, nh);
    uitest_frame(&win);

    int x, y, w, h;
    uitest_check_int("cell 0 is on screen", uui_thumbstrip_cell_rect(&t, 0, &x, &y, &w, &h), 1);
    uitest_check_int("...its height the strip's cell_h", h, CELL);
    uitest_check_int("...its width 4:3 of that", w, CELL * 4 / 3);
    int qx = 0, qy = 0, qw = 0, qh = 0;
    uui_thumbstrip_ops.set_geometry(&plain, 0, 0, W, ph);
    uitest_check_int("the Image Viewer's strip has its cell 0 on screen", uui_thumbstrip_cell_rect(&plain, 0, &qx, &qy, &qw, &qh), 1);
    uitest_check_int("...a 16:9 cell four lines high, as before", qw == qh * 16 / 9 && qh == ugfx_char_h() * 4, 1);

    // The caption: ink in the line under cell 1 (centred under it), none under the gap between cells.
    int x1, y1, w1, h1;
    uui_thumbstrip_cell_rect(&t, 1, &x1, &y1, &w1, &h1);
    int top = y1 + h1 + 1, inked = 0, between = 0;
    uint32_t ground = t.bg & 0xFFFFFF;
    for (int yy = top; yy < top + ugfx_char_h() + 4; yy++) {
        for (int xx = x1; xx < x1 + w1; xx++) inked += (uitest_pixel_at(&win, xx, yy) & 0xFFFFFF) != ground;
        between += (uitest_pixel_at(&win, x1 - 3, yy) & 0xFFFFFF) != ground;
    }
    uitest_check_int("cell 1's caption is drawn in the line under it", inked > 10, 1);
    uitest_check_int("...and nothing is drawn between the cells", between, 0);

    // A click on the caption is the cell's: it selects it, and the app takes it.
    uitest_click_at(&win, x1 + w1 / 2, top + ugfx_char_h() / 2);
    uitest_check_int("a click on cell 1's caption selects cell 1", t.selected, 1);
    uitest_check_int("...and the app takes cell 1", uui_thumbstrip_take(&t), 1);
    uitest_click_at(&win, x1 + w1 / 2, y1 + h1 / 2);
    uitest_check_int("a click on its picture is the same cell", uui_thumbstrip_take(&t), 1);

    uitest_window_free(&win);
    return uitest_end();
}
