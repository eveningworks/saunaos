// uui_sectionpage as a uui_fileview's head, through the real router, over a
// folder of three folders and two files, the page's Folders section
// EXTERNAL as the File Manager's is: the folders are the listing's rows laid
// out as tiles, the files the cells under the page. A click on a tile
// selects its row; marks, the drop target, rename-in-place and the context
// menu's row are the row's; the keys walk tiles -> recent rows -> files and
// Up comes back out of the grid's first row; Tab goes section to section;
// type-ahead finds a tile or a file; a hover over a tile repaints the tile,
// and over a recent row its pitch with the hairlines, so a partial paint is
// the full one; the wheel scrolls the page with the grid.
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
static const char *const ROWS[] = { "notes.txt", "song.mp3" };
static char g_opened[256];

static void listed(void *ctx) {
    (void)ctx;
    fv.head = strcmp(uui_fileview_dir(&fv), ROOT) ? 0 : &pg;
}

static void text(void *ctx, int sec, int item, int field, char *out, int cap) {
    (void)ctx;
    if (sec == 0) {
        const struct ulist_entry *e = uui_fileview_tile_entry(&fv, item);
        strlcpy(out, field ? "2 items" : e ? e->name : "?", (size_t)cap);
    } else {
        strlcpy(out, field == 0 ? ROWS[item] : field == 3 ? "1.5K" : "Documents", (size_t)cap);
    }
}

static char *path(void *ctx, int sec, int item, int *is_dir) {
    (void)ctx;
    char buf[128];
    *is_dir = 0;
    if (sec == 0) return 0;
    snprintf(buf, sizeof buf, "%s/%s", ROOT, ROWS[item]);
    return strdup(buf);
}

static void on_open(void *ctx, const char *p) { (void)ctx; strlcpy(g_opened, p, sizeof g_opened); }

static void oki(const char *name, long got, long want) {
    char d[64];
    snprintf(d, sizeof d, "got %ld, want %ld", got, want);
    utest_check_detail(got == want, name, d);
}

// The page's selection as one number (-1 none): a tile's (its row selected)
// or the page's own; and the listing's selected name.
static int page_sel(void) {
    int tile = uui_fileview_tile_of(&fv, fv.table.selected);
    if (tile >= 0) return tile;
    return fv.table.selected < 0 && uui_sectionpage_has_sel(&pg) && pg.sel_sec != 0
               ? uui_sectionpage_flat(&pg, pg.sel_sec, pg.sel_item) : -1;
}
static const char *grid_sel(void) {
    const char *n = uui_fileview_selected_name(&fv);
    return n ? n : "-";
}

// A key as the File Manager hands one over: straight to the view (its Tab
// included, which a focus ring would take for itself).
static void key(int k) { uui_fileview_key(&fv, k, 0); }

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
    pg.sec[0] = (struct uui_section_def){ UUI_SECTION_TILES, "Folders", 0, 1 };
    pg.sec[1] = (struct uui_section_def){ UUI_SECTION_ROWS, "Recent files", 2, 0 };
    pg.tail_caption = "Files";
    pg.tail_empty = "none";
    pg.text = text;
    pg.path = path;

    // The tiles fill each row evenly at any width: the last column ends a
    // margin from the right as the first starts a margin from the left.
    {
        struct uui_sectionpage q;
        uui_sectionpage_init(&q);
        q.nsec = 1;
        q.sec[0] = (struct uui_section_def){ UUI_SECTION_TILES, "Folders", 40, 0 };
        q.text = text;
        int bad_w = -1, bad_gap = 0;
        for (int w = 200; w <= 1000 && bad_w < 0; w += 7) {
            int cols = uui_sectionpage_tile_cols(&q, w), x0, x1, y, tw, th;
            uui_sectionpage_item_rect(&q, w, 0, 0, &x0, &y, &tw, &th);
            uui_sectionpage_item_rect(&q, w, 0, cols - 1, &x1, &y, &tw, &th);
            int gap = (w - (x1 + tw)) - x0;   // the right margin past the left one
            if (gap < 0 || gap >= cols) { bad_w = w; bad_gap = gap; }
        }
        utest_checkf(bad_w < 0, "the tiles fill the row at every width (%d px wide: %d px over the margin)",
                     bad_w, bad_gap);
    }

    uui_fileview_init(&fv, 0, 0, 720, 300);
    uui_fileview_set_mode(&fv, UUI_FILEVIEW_ICONS);
    fv.on_listed = listed;
    fv.on_open = on_open;
    fv.no_up = 1;
    fv.enter_unselected = 1;
    uui_fileview_set_dir(&fv, ROOT);

    struct uui_item items[] = { { .ops = &uui_fileview_ops, .widget = &fv, .id = 1, .name = "fv" } };
    struct uitest_win win;
    uitest_window(&win, items, 1, 0, 720, 300);
    uitest_click_at(&win, 700, 290);   // empty space

    int first = -1;
    oki("the folders are tiles", uui_fileview_tiles(&fv, &first), 3);
    oki("...and still the listing's rows", uui_fileview_row_count(&fv), 5);
    oki("...the first of them", first, 0);
    oki("the page's Folders section counts them", pg.sec[0].count, 3);
    int hx, hy, hw, cx, cy, cw, ch;
    utest_check(uui_fileview_head_origin(&fv, &hx, &hy, &hw), "the view has a page");
    int ph = uui_sectionpage_height(&pg, hw);
    uui_fileview_cell_rect(&fv, 3, &cx, &cy, &cw, &ch);
    utest_checkf(cy >= hy + ph, "the first file's cell starts under the page (cell y %d, page ends %d)", cy, hy + ph);

    // A click selects a tile's row; a right-click's row is the tile's.
    int x, y, ix, iy, iw, ih;
    item_centre(0, 1, &x, &y);   // Music, sorted
    uitest_click_at(&win, x, y);
    oki("a click selects the tile", page_sel(), 1);
    utest_check(!strcmp(grid_sel(), "Music"), "...as its folder's row");
    uui_fileview_select_none(&fv);
    item_centre(0, 2, &x, &y);
    uui_fileview_select_at(&fv, x, y);   // the File Manager's right-click
    utest_check(!strcmp(grid_sel(), "Pictures"), "a right-click on a tile selects its row for the menu");

    // Marks light a tile as they light a cell.
    uui_fileview_select_none(&fv);
    uitest_motion_at(&win, 700, 290, 0);
    uitest_frame(&win);
    uui_fileview_head_origin(&fv, &hx, &hy, &hw);
    uui_sectionpage_item_rect(&pg, hw, 0, 0, &ix, &iy, &iw, &ih);
    uint32_t plain = uitest_pixel_at(&win, hx + ix + 4, hy + iy + ih / 2);
    uui_fileview_toggle_mark(&fv, uui_fileview_row_of(&fv, "Documents"));
    uitest_frame(&win);
    uint32_t marked = uitest_pixel_at(&win, hx + ix + 4, hy + iy + ih / 2);
    utest_checkf(marked != plain, "a marked tile is drawn selected (%06x vs %06x)", marked & 0xFFFFFF, plain & 0xFFFFFF);
    uui_fileview_clear_marks(&fv);

    // A drag of files over a tile drops into its folder.
    struct uui_drag d;
    memset(&d, 0, sizeof d);
    d.kind = UUI_DRAG_FILES;
    d.dir = "/elsewhere";
    item_centre(0, 1, &x, &y);
    int ok = uui_fileview_ops.drag_over(&fv, x, y, &d);
    const char *dt = uui_fileview_drop_target(&fv);
    utest_checkf(ok && dt && !strcmp(dt, ROOT "/Music"), "a drop on a tile goes into its folder (%s)", dt ? dt : "-");
    uui_fileview_ops.drag_over(&fv, UUI_NOWHERE, UUI_NOWHERE, &d);

    // Rename in place: the field over the tile's name line.
    uui_fileview_select_name(&fv, "Music");
    utest_check(uui_fileview_begin_rename(&fv), "a tile's folder can be renamed in place");
    uitest_frame(&win);
    uui_fileview_head_origin(&fv, &hx, &hy, &hw);
    int lx, ly, lw, lh;
    uui_sectionpage_label_rect(&pg, hw, 0, 1, &lx, &ly, &lw, &lh);
    const struct uui_textbox *rb = &fv.rename_box;
    utest_checkf(rb->x == hx + lx && rb->y <= hy + ly && rb->y + rb->h >= hy + ly + lh && rb->w == lw,
                 "the name field sits over the tile's name (%d,%d %dx%d; name %d,%d %dx%d)",
                 rb->x, rb->y, rb->w, rb->h, hx + lx, hy + ly, lw, lh);
    uui_fileview_cancel_rename(&fv);

    // The keys: Left to the first tile, Down to the first recent row, Down to
    // the next, Down on into the files, Up back out of the grid's first row.
    uui_fileview_select_name(&fv, "Music");
    key(KEY_ARROW_LEFT);
    oki("Left: the first tile", page_sel(), 0);
    utest_check(!strcmp(grid_sel(), "Documents"), "...its row selected");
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

    // End from a tile: the last file, not the first.
    uui_fileview_select_name(&fv, "Music");
    key(KEY_END);
    utest_check(!strcmp(grid_sel(), "yankee.txt"), "End from a tile: the last file");
    uui_fileview_select_name(&fv, "Music");
    key(KEY_PAGE_UP);
    utest_check(!strcmp(grid_sel(), "Music"), "Page Up from a tile stays on it");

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
    int dx, dy, dw, dh;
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
