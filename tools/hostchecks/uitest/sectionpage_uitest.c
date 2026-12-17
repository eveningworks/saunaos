// uui_sectionpage as a uui_fileview's head, through the real router, over a
// folder of three folders and two files whose filter keeps the folders aside
// as the File Manager's does: the page takes the content's top, the files'
// cells start under it; a click on a tile selects it and lets go of the
// rows, a double click enters the folder; the keys walk tiles -> rows ->
// files and Up comes back out of the grid's first row; Tab goes section to
// section; type-ahead finds a tile or a file; a hover over a tile repaints
// the tile, not the view, and over a recent row its pitch with the
// hairlines, so a partial paint is the full one; the wheel scrolls the page
// with the grid.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "uitest.h"
#include "ui/uui_fileview.h"
#include "ui/uui_sectionpage.h"
#include "ui/uui_widget.h"
#include "rt/sys.h"
#include "keyboard.h"

#define ROOT "/home/sp"

static struct uui_fileview fv;
static struct uui_sectionpage pg;
static char g_tiles[8][32];
static int g_ntiles, g_pend_n;
static char g_pend[8][32];
static const char *const ROWS[] = { "notes.txt", "song.mp3" };
static char g_opened[256];

static int filter(void *ctx, const char *dir, const struct ulist_entry *e) {
    (void)ctx;
    if (!e->is_dir || strcmp(dir, ROOT) != 0 || g_pend_n >= 8) return 1;
    strlcpy(g_pend[g_pend_n++], e->name, sizeof g_pend[0]);
    return 0;
}

static int cmp(const void *a, const void *b) { return strcmp(a, b); }

static void listed(void *ctx) {
    (void)ctx;
    if (strcmp(uui_fileview_dir(&fv), ROOT) != 0) { fv.head = 0; g_pend_n = 0; return; }
    memcpy(g_tiles, g_pend, sizeof g_tiles);
    g_ntiles = g_pend_n;
    g_pend_n = 0;
    qsort(g_tiles, (size_t)g_ntiles, sizeof g_tiles[0], cmp);
    pg.sec[0].count = g_ntiles;
    pg.tail_empty_on = uui_fileview_count(&fv) == 0;
    fv.head = &pg;
}

static void text(void *ctx, int sec, int item, int field, char *out, int cap) {
    (void)ctx;
    if (sec == 0) strlcpy(out, field ? "2 items" : g_tiles[item], (size_t)cap);
    else strlcpy(out, field == 0 ? ROWS[item] : field == 3 ? "1.5K" : "Documents", (size_t)cap);
}

static char *path(void *ctx, int sec, int item, int *is_dir) {
    (void)ctx;
    char buf[128];
    *is_dir = sec == 0;
    snprintf(buf, sizeof buf, "%s/%s", ROOT, sec == 0 ? g_tiles[item] : ROWS[item]);
    return strdup(buf);
}

static void on_open(void *ctx, const char *p) { (void)ctx; strlcpy(g_opened, p, sizeof g_opened); }

static void oki(const char *name, long got, long want) {
    char d[64];
    snprintf(d, sizeof d, "got %ld, want %ld", got, want);
    utest_check_detail(got == want, name, d);
}

// The page's selection as one number (-1 none), and the grid's.
static int page_sel(void) {
    return fv.table.selected < 0 && uui_sectionpage_has_sel(&pg) ? uui_sectionpage_flat(&pg, pg.sel_sec, pg.sel_item) : -1;
}
static const char *grid_sel(void) {
    const char *n = uui_fileview_selected_name(&fv);
    return n ? n : "-";
}

// A key as the File Manager hands one over: straight to the view (its Tab
// included, which a focus ring would take for itself).
static void key(int k) { uui_fileview_key(&fv, k); }

static void item_centre(int sec, int item, int *x, int *y) {
    int hx, hy, hw, ix, iy, iw, ih;
    uui_fileview_head_origin(&fv, &hx, &hy, &hw);
    uui_sectionpage_item_rect(&pg, hw, sec, item, &ix, &iy, &iw, &ih);
    *x = hx + ix + iw / 2;
    *y = hy + iy + ih / 2;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("sectionpage", "a page of sections over a file grid");
    uitest_file(ROOT "/alpha.txt", "a");   // makes the folder, as sys_mkdir() does not make /home
    uitest_file(ROOT "/yankee.txt", "y");
    utest_check(!sys_mkdir(ROOT "/Music") && !sys_mkdir(ROOT "/Documents") && !sys_mkdir(ROOT "/Pictures"),
                "three folders made");

    uui_sectionpage_init(&pg);
    pg.title = "Home";
    pg.note = ROOT;
    pg.nsec = 2;
    pg.sec[0] = (struct uui_section_def){ UUI_SECTION_TILES, "Folders", 0 };
    pg.sec[1] = (struct uui_section_def){ UUI_SECTION_ROWS, "Recent files", 2 };
    pg.tail_caption = "Files";
    pg.tail_empty = "none";
    pg.text = text;
    pg.path = path;

    uui_fileview_init(&fv, 0, 0, 720, 300);
    uui_fileview_set_mode(&fv, UUI_FILEVIEW_ICONS);
    uui_fileview_set_filter(&fv, filter, 0);
    fv.on_listed = listed;
    fv.on_open = on_open;
    fv.no_up = 1;
    fv.enter_unselected = 1;
    uui_fileview_set_dir(&fv, ROOT);

    struct uui_item items[] = { { .ops = &uui_fileview_ops, .widget = &fv, .id = 1, .name = "fv" } };
    struct uitest_win win;
    uitest_window(&win, items, 1, 0, 720, 300);
    uitest_click_at(&win, 700, 290);   // empty space

    oki("the folders are tiles, not cells", g_ntiles, 3);
    oki("the files are the cells", uui_fileview_row_count(&fv), 2);
    int hx, hy, hw, cx, cy, cw, ch;
    utest_check(uui_fileview_head_origin(&fv, &hx, &hy, &hw), "the view has a page");
    int ph = uui_sectionpage_height(&pg, hw);
    uui_fileview_cell_rect(&fv, 0, &cx, &cy, &cw, &ch);
    utest_checkf(cy >= hy + ph, "the first cell starts under the page (cell y %d, page ends %d)", cy, hy + ph);

    // A click selects a tile and lets go of the rows; a double click enters it.
    int x, y;
    item_centre(0, 1, &x, &y);   // Music, sorted
    uitest_click_at(&win, x, y);
    oki("a click selects the tile", page_sel(), 1);
    utest_check(!strcmp(grid_sel(), "-"), "...and no cell");

    // The keys: Left to the first tile, Down to the first recent row, Down to
    // the next, Down on into the files, Up back out of the grid's first row.
    key(KEY_ARROW_LEFT);
    oki("Left: the first tile", page_sel(), 0);
    key(KEY_ARROW_DOWN);
    oki("Down from the one tile row: the first recent row", page_sel(), 3);
    key(KEY_ARROW_DOWN);
    oki("Down: the second row", page_sel(), 4);
    key(KEY_ARROW_DOWN);
    utest_check(!strcmp(grid_sel(), "alpha.txt") && page_sel() < 0, "Down past the rows: the first file");
    key(KEY_ARROW_UP);
    oki("Up out of the grid's first row: the last recent row", page_sel(), 4);
    key('\t');
    utest_check(!strcmp(grid_sel(), "alpha.txt"), "Tab from the last section: the files");
    key('\t');
    oki("Tab from the files: round to the tiles", page_sel(), 0);
    key('\t');
    oki("Tab: the recent rows", page_sel(), 3);

    // Type-ahead over tiles and files as one list.
    uitest_advance_ms(2000);
    key('y');
    utest_check(!strcmp(grid_sel(), "yankee.txt"), "'y' finds the file");
    uitest_advance_ms(2000);
    key('p');
    oki("'p' finds the tile", page_sel(), 2);

    // Enter opens a recent row as a file, through on_open.
    item_centre(1, 0, &x, &y);
    uitest_click_at(&win, x, y);
    key('\n');
    utest_check(!strcmp(g_opened, ROOT "/notes.txt"), "Enter on a recent row opens its file");

    // A hover over a tile repaints the tile.
    uitest_wheel_at(&win, 360, 150, 30);   // the top: the tiles in sight
    uitest_settle(&win);
    uitest_motion_at(&win, 700, 290, 0);
    uui_fileview_head_origin(&fv, &hx, &hy, &hw);
    item_centre(0, 2, &x, &y);
    uitest_motion_at(&win, x, y, 0);
    int dx, dy, dw, dh, ix, iy, iw, ih;
    int part = uui_fileview_ops.damage(&fv, &dx, &dy, &dw, &dh);
    uui_sectionpage_item_rect(&pg, hw, 0, 2, &ix, &iy, &iw, &ih);
    utest_checkf(part && dx >= hx + ix && dy >= hy + iy && dw <= iw && dh <= ih,
                 "a tile's hover damages the tile (%d: %d,%d %dx%d)", part, dx, dy, dw, dh);
    uitest_frame(&win);
    uint32_t lit = uitest_pixel_at(&win, hx + ix + 4, hy + iy + ih / 2);
    uitest_motion_at(&win, 700, 290, 0);
    uitest_frame(&win);
    uint32_t rest = uitest_pixel_at(&win, hx + ix + 4, hy + iy + ih / 2);
    utest_checkf(lit != rest, "the hovered tile is drawn lit (%06x vs %06x)", lit & 0xFFFFFF, rest & 0xFFFFFF);

    // A hover over a recent row repaints what its light changes -- the
    // hairline above it too -- so painting only the damage gives the frame
    // a full paint gives.
    {
        size_t n = (size_t)win.surface.w * (size_t)win.surface.h;
        uint32_t *before = malloc(n * sizeof *before);
        uui_fileview_select_none(&fv);   // a selected row hides its hairline too
        uitest_frame(&win);
        memcpy(before, win.pixels, n * sizeof *before);
        item_centre(1, 1, &x, &y);
        uitest_motion_at(&win, x, y, 0);
        part = uui_fileview_ops.damage(&fv, &dx, &dy, &dw, &dh);
        memcpy(win.pixels, before, n * sizeof *before);
        struct ugfx_clip was;
        ugfx_clip_save(&win.surface, &was);
        ugfx_clip_intersect(&win.surface, dx, dy, dw, dh);
        uui_fileview_draw(&win.surface, &fv);
        ugfx_clip_restore(&win.surface, &was);
        memcpy(before, win.pixels, n * sizeof *before);
        uitest_frame(&win);
        size_t diff = 0;
        for (size_t i = 0; i < n; i++) diff += (before[i] & 0xFFFFFF) != (win.pixels[i] & 0xFFFFFF);
        utest_checkf(part && diff == 0, "a recent row's hover: the damage painted equals a full paint "
                     "(%d: %d,%d %dx%d, %zu pixels differ)", part, dx, dy, dw, dh, diff);
        free(before);
        uitest_motion_at(&win, 700, 290, 0);
    }

    // The wheel scrolls the page with the grid.
    int before_y = hy;
    uitest_wheel_at(&win, 360, 150, -3);
    uitest_settle(&win);
    uui_fileview_head_origin(&fv, &hx, &hy, &hw);
    utest_checkf(hy < before_y, "the wheel moves the page up with the grid (%d -> %d)", before_y, hy);
    uitest_wheel_at(&win, 360, 150, 30);
    uitest_settle(&win);

    // A double click enters the folder, and the page goes with it.
    item_centre(0, 0, &x, &y);
    uitest_double_click_in(&win, "fv", x, y);
    utest_check(!strcmp(uui_fileview_dir(&fv), ROOT "/Documents") && !fv.head,
                "a double click on a tile enters it, the page gone");
    uitest_keep(&win, "end");
    uitest_window_free(&win);
    return uitest_end();
}
