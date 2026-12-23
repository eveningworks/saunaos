// The desktop: uui_fileview's UUI_FILEVIEW_DESK (ui/uui_fileview_desk.h).
// Where the icons stand, what a press, a band, a drag and the keys do, and
// that nothing is painted under them.
//
// THE LOAD-BEARING CHECK IS did(): every input here goes through it, and every
// pixel the next frame changes must be inside the rect the view said it had
// changed (its damage op). The view repaints only that on a screen-sized
// surface, so a pixel outside it stays wrong on the glass.
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "ui/uui_fileview.h"
#include "ui/uui_fileview_desk.h"
#include "keyboard.h"
#include "rt/sys.h"
#include "uitest.h"

#define DIR "/home/desk"
#define W 700
#define H 420

static struct uui_fileview fv;
static struct uitest_win win;
static uint32_t *before;
static int chg;

// --- the caller's half ---------------------------------------------------------

static struct { char name[32]; struct icon_cell c; } saved[32];
static int nsaved, saves;
static char hide[32];

static int load_cell(void *ctx, const char *name, struct icon_cell *out) {
    (void)ctx;
    for (int i = 0; i < nsaved; i++)
        if (!strcmp(saved[i].name, name)) { *out = saved[i].c; return 1; }
    return 0;
}
static void save_cell(void *ctx, const char *name, struct icon_cell c) {
    (void)ctx;
    int i = 0;
    while (i < nsaved && strcmp(saved[i].name, name)) i++;
    if (i == nsaved) nsaved++;
    snprintf(saved[i].name, sizeof saved[i].name, "%s", name);
    saved[i].c = c;
    saves++;
}
static void item(void *ctx, int row, const struct ulist_entry *e, struct uui_desk_item *out) {
    (void)ctx; (void)row;
    out->hidden = !strcmp(e->name, hide);
    if (!strcmp(e->name, "app.desktop")) out->label = "An application";
}
static int app_says = 1;
static int takes(void *ctx, int row, const struct uui_drag *d, char *says, int cap) {
    (void)ctx; (void)d;
    if (row != uui_fileview_row_of(&fv, "app.desktop")) return 0;
    snprintf(says, (size_t)cap, app_says > 0 ? "Open with it" : "It can't open this");
    return app_says;
}
static int opened;
static void on_open(void *ctx, const char *path) { (void)ctx; (void)path; opened++; }
static struct uui_fileview_desk desk = { .item = item, .load_cell = load_cell, .save_cell = save_cell, .takes = takes };

// --- looking --------------------------------------------------------------------

static int row(const char *name) { return uui_fileview_row_of(&fv, name); }
static struct icon_cell cell(const char *name) { return desk.place.at[row(name)]; }
static int at(const char *name, int col, int r) { struct icon_cell c = cell(name); return c.col == col && c.row == r; }
static void mid(const char *name, int *x, int *y) {
    int w, h;
    if (!uui_fileview_desk_box(&fv, row(name), x, y, &w, &h)) { utest_checkf(0, "%s has a box", name); return; }
    *x += w / 2;
    *y += w / 2;
}

static int bounded, whole;   // inputs answered by a rect, and by the whole view
static void did(const char *what) {
    int x, y, w, h, out = 0, changed = 0, x0 = 0, y0 = 0;
    int part = uui_fileview_ops.damage(&fv, &x, &y, &w, &h);
    if (!part) { x = y = 0; w = W; h = H; }
    memcpy(before, win.pixels, W * H * 4);
    uitest_frame(&win);
    for (int i = 0; i < W * H; i++) {
        if (((before[i] ^ win.pixels[i]) & 0xFFFFFF) == 0) continue;
        changed++;
        if (i % W < x || i % W >= x + w || i / W < y || i / W >= y + h) { if (!out++) { x0 = i % W; y0 = i / W; } }
    }
    if (part && changed) bounded++;
    if (!part && changed) whole++;
    if (out) utest_checkf(0, "%s: %d changed pixels outside the damage %d,%d %dx%d, the first at %d,%d",
                          what, out, x, y, w, h, x0, y0);
}

static void press(int x, int y, unsigned mods) {
    uitest_advance_ms(1000);
    uitest_motion_at(&win, x, y, 0);
    did("a hover");
    uui_router_press(&win.router, x, y, mods, &chg);
    did("a press");
}
static void release(int x, int y) { uui_router_release(&win.router, x, y, &chg); did("a release"); }
static void click(const char *name, unsigned mods) { int x, y; mid(name, &x, &y); press(x, y, mods); release(x, y); }
static void drag(int x0, int y0, int x1, int y1, unsigned mods, int let_go) {
    press(x0, y0, mods);
    for (int k = 1; k <= 10; k++) {
        uitest_motion_at(&win, x0 + (x1 - x0) * k / 10, y0 + (y1 - y0) * k / 10, 1);
        did("a held motion");
    }
    if (let_go) release(x1, y1);
}
static int marked(void) { return uui_fileview_mark_count(&fv); }

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("desk", "the desktop's icons: uui_fileview over a picture");
    before = malloc(W * H * 4);

    sys_mkdir(DIR);
    utest_check(uitest_file(DIR "/a.txt", "x") && uitest_file(DIR "/b.txt", "x") &&
                uitest_file(DIR "/c.txt", "x") && uitest_file(DIR "/app.desktop", "x") &&
                sys_mkdir(DIR "/folder") == 0, "a folder of five");
    save_cell(0, "b.txt", (struct icon_cell){ 2, 1 });
    saves = 0;

    struct uui_item items[1] = { { .ops = &uui_fileview_ops, .widget = &fv, .name = "desk" } };
    uui_fileview_init(&fv, 0, 0, W, H);
    uui_fileview_set_navigable(&fv, 0);
    fv.on_open = on_open;
    fv.desk = &desk;
    uui_fileview_set_mode(&fv, UUI_FILEVIEW_DESK);
    uitest_window(&win, items, 1, NULL, W, H);
    win.router.ghost_elsewhere = 1;   // the compositor draws a file drag's image, as uapp says
    uint32_t bare = uitest_pixel_at(&win, W - 3, H - 3);
    utest_check(uui_fileview_set_dir(&fv, DIR), "the folder lists");
    uitest_frame(&win);
    uitest_keep(&win, "rest");

    // --- where they stand -------------------------------------------------------
    utest_checkf(desk.place.cols > 3 && desk.place.rows > 1, "the grid is %dx%d", desk.place.cols, desk.place.rows);
    utest_check(at("folder", 0, 0) && at("a.txt", 0, 1), "with no saved cell: down the first column, folders first");
    utest_check(at("b.txt", 2, 1), "with one: there");
    utest_check(fv.table.selected == -1 && saves == 0, "nothing selected, and nothing saved by being shown");
    utest_checkf(uitest_pixel_at(&win, W - 3, H - 3) == bare && uitest_pixel_at(&win, 2, 2) == bare,
                 "no ground is painted (%06x)", bare);

    // --- a click, two, and the modifiers --------------------------------------------
    click("a.txt", 0);
    utest_check(fv.table.selected == row("a.txt") && marked() == 0, "a click selects");
    uitest_keep(&win, "selected");
    click("b.txt", KEY_MOD_CTRL);
    utest_check(marked() == 2 && uui_fileview_is_marked(&fv, row("a.txt")), "Ctrl adds the second to the first");
    click("c.txt", KEY_MOD_SHIFT);
    utest_check(marked() == 3 && !uui_fileview_is_marked(&fv, row("folder")), "Shift adds one, no range");
    click("c.txt", KEY_MOD_CTRL);
    utest_check(marked() == 2 && fv.table.selected == -1, "Ctrl on a selected one lets it go");
    press(W - 60, H - 60, 0);
    release(W - 60, H - 60);
    utest_check(marked() == 0 && fv.table.selected == -1, "a click on the bare desktop: nothing selected");
    int x, y;
    mid("folder", &x, &y);
    click("folder", 0);
    uui_router_press(&win.router, x, y, 0, &chg);
    release(x, y);
    utest_checkf(opened == 1, "a double click opens a folder, the caller's to do (%d)", opened);

    // --- a band --------------------------------------------------------------------
    int bx, by;
    mid("b.txt", &bx, &by);
    drag(bx + 90, by + 90, bx - 60, by - 60, 0, 0);
    utest_check(marked() == 1 && uui_fileview_is_marked(&fv, row("b.txt")), "a band selects what it covers");
    uitest_keep(&win, "band");
    release(bx - 60, by - 60);
    click("a.txt", 0);
    drag(bx + 90, by + 90, bx - 60, by - 60, KEY_MOD_CTRL, 1);
    utest_check(marked() == 2 && uui_fileview_is_marked(&fv, row("a.txt")), "with Ctrl it adds to what was");

    // --- a drag ---------------------------------------------------------------------
    int cw = desk.place.cols > 1 ? (W - 32) / desk.place.cols : 0;
    click("c.txt", 0);
    struct icon_cell c0 = cell("c.txt"), a0 = cell("a.txt"), b0 = cell("b.txt");
    mid("c.txt", &x, &y);
    drag(x, y, x + 3 * cw, y, 0, 0);
    utest_check(at("c.txt", c0.col, c0.row) && saves == 0, "held, it has its cell still");
    utest_check(uui_fileview_band_active(&fv), "and a reload is to wait");
    uitest_keep(&win, "carried");
    uui_router_release(&win.router, x + 3 * cw, y, &chg);
    did("the drop");
    utest_checkf(at("c.txt", c0.col + 3, c0.row) && saves == 1, "let go, it is three columns on, and saved (%d,%d; %d)",
                 cell("c.txt").col, cell("c.txt").row, saves);
    utest_check(uui_router_dropped(&win.router) == NULL || win.last_id == 0, "and no drop is the app's");
    utest_check(!uui_fileview_band_active(&fv), "the drag is over");

    click("a.txt", 0);
    click("b.txt", KEY_MOD_CTRL);
    mid("a.txt", &x, &y);
    saves = 0;
    drag(x, y, x + cw, y, 0, 1);
    utest_checkf(at("a.txt", a0.col + 1, a0.row) && at("b.txt", b0.col + 1, b0.row) && saves == 2,
                 "two selected move as they stood (%d,%d %d,%d)", cell("a.txt").col, cell("a.txt").row,
                 cell("b.txt").col, cell("b.txt").row);

    // --- onto a folder, and onto an app ------------------------------------------------
    int fx, fy;
    mid("folder", &fx, &fy);
    click("c.txt", 0);
    mid("c.txt", &x, &y);
    drag(x, y, fx, fy, 0, 0);
    utest_check(fv.drop_row == row("folder"), "over a folder, the folder is lit");
    uitest_keep(&win, "onfolder");
    release(fx, fy);
    utest_check(!strcmp(uui_fileview_drop_target(&fv), DIR "/folder") && at("c.txt", c0.col + 3, c0.row),
                "the drop is into it, and the icon has its cell");
    mid("app.desktop", &fx, &fy);
    drag(x, y, fx, fy, 0, 1);
    utest_check(!strcmp(uui_fileview_drop_target(&fv), DIR "/app.desktop"), "an app takes one the caller says it takes");
    // REFUSED: lit, its reason said, and the icon back in its cell -- not moved
    // to the free one nearest, which is what a drop on the bare desktop does.
    app_says = -1;
    saves = 0;
    drag(x, y, fx, fy, 0, 0);
    const struct uui_drag *dg = uui_router_drag(&win.router);
    utest_checkf(dg && !dg->accepted && dg->says && !strcmp(dg->says, "It can't open this") && fv.drop_row == row("app.desktop"),
                 "refused, it is lit and says why (%s)", dg && dg->says ? dg->says : "-");
    release(fx, fy);
    utest_check(saves == 0 && at("c.txt", c0.col + 3, c0.row) && (!uui_router_dropped(&win.router) || win.last_id == 0) &&
                fv.drop_row == -2,
                "...and the drop does nothing");
    drag(x, y, fx, fy, 0, 0);
    uitest_motion_at(&win, x, y + 4, 1);
    did("a held motion");
    dg = uui_router_drag(&win.router);
    utest_check(dg && !dg->says, "off it, nothing is said");
    release(x, y + 4);
    // A FAST DRAG'S LAST STEP COMES WITH THE RELEASE: let go on the bare
    // desktop, with the last motion heard over the one that refuses.
    int gx = x + cw;
    saves = 0;
    drag(x, y, fx, fy, 0, 0);
    release(gx, y);
    utest_checkf(saves == 1 && at("c.txt", c0.col + 4, c0.row), "let go past the last motion, it lands where it was let go (%d,%d)",
                 cell("c.txt").col, cell("c.txt").row);
    drag(gx, y, x, y, 0, 1);
    utest_check(at("c.txt", c0.col + 3, c0.row), "...and back");
    app_says = 1;

    // --- the keys ----------------------------------------------------------------------
    click("folder", 0);
    uui_fileview_ops.key(&fv, KEY_ARROW_DOWN, 0);
    did("an arrow");
    utest_checkf(fv.table.selected >= 0 && desk.place.at[fv.table.selected].col == 0 &&
                 desk.place.at[fv.table.selected].row > 0, "Down goes down the column");
    int s = fv.table.selected;
    uui_fileview_ops.key(&fv, KEY_ARROW_UP, 0);
    did("an arrow");
    utest_check(fv.table.selected == row("folder") && s != fv.table.selected, "and Up back");
    uui_fileview_ops.key(&fv, KEY_ARROW_LEFT, 0);
    utest_check(fv.table.selected == row("folder"), "Left of the first column is nowhere");

    // --- rename, a hidden one, order --------------------------------------------------------
    uui_fileview_select_name(&fv, "a.txt");
    utest_check(uui_fileview_begin_rename(&fv), "a name is edited");
    uitest_frame(&win);
    uitest_keep(&win, "rename");
    uui_fileview_ops.key(&fv, 'z', 0);
    did("a letter in the name");
    uui_fileview_ops.key(&fv, '\n', 0);
    did("the name kept");
    char *from = 0, *to = 0;
    utest_checkf(uui_fileview_take_rename(&fv, &from, &to) && !strcmp(from, "a.txt") && !strcmp(to, "z.txt"),
                 "Enter hands it over (%s to %s)", from ? from : "-", to ? to : "-");
    free(from);
    free(to);
    // A LAUNCHER, by what it is called and not by its file.
    uui_fileview_select_name(&fv, "app.desktop");
    utest_check(uui_fileview_begin_rename(&fv) && !strcmp(uui_textbox_text(&fv.rename_box), "An application"),
                "a labelled one is edited by its label");
    uui_fileview_ops.key(&fv, '\n', 0);
    utest_check(!uui_fileview_take_rename(&fv, &from, &to), "...left as it was, it is no rename");
    uui_fileview_begin_rename(&fv);
    uui_fileview_ops.key(&fv, 'q', 0);
    uui_fileview_ops.key(&fv, '\n', 0);
    did("a label kept");
    utest_checkf(uui_fileview_take_rename(&fv, &from, &to) && !strcmp(from, "app.desktop") && !strcmp(to, "q"),
                 "...typed over whole, the file's name and the new label (%s to %s)", from ? from : "-", to ? to : "-");
    free(from);
    free(to);
    strcpy(hide, "c.txt");
    uui_fileview_desk_relay(&fv);
    did("one hidden");
    utest_check(cell("c.txt").col == -1 && uui_fileview_desk_box(&fv, row("c.txt"), &x, &y, &bx, &by) == 0,
                "a hidden item has no cell and no box");
    // ...and is not what a key acts on: not left selected, nor typed ahead to.
    hide[0] = 0;
    uui_fileview_desk_relay(&fv);
    uui_fileview_select_name(&fv, "c.txt");
    strcpy(hide, "c.txt");
    uui_fileview_desk_relay(&fv);
    utest_check(fv.table.selected == -1, "a selected one hidden is selected no more");
    uitest_advance_ms(3000);
    uui_fileview_ops.key(&fv, 'c', 0);
    did("a letter");
    utest_check(fv.table.selected != row("c.txt"), "...and its letter does not reach it");
    uitest_advance_ms(3000);
    uui_fileview_ops.key(&fv, 'b', 0);
    did("a letter");
    utest_check(fv.table.selected == row("b.txt"), "...where a shown one's does (the control)");
    hide[0] = 0;
    uui_fileview_desk_relay(&fv);
    did("and back");
    utest_check(at("c.txt", c0.col + 3, c0.row), "shown again, it is where it was saved");

    // --- a smaller desktop and a bigger one ----------------------------------------------------
    struct icon_cell far = cell("c.txt");
    uui_fileview_set_geometry(&fv, 0, 0, 2 * cw + 32, H);
    utest_checkf(cell("c.txt").col < 2 && desk.place.home[row("c.txt")].col == far.col,
                 "narrower: shown inside (%d of %d)", cell("c.txt").col, desk.place.cols);
    uui_fileview_set_geometry(&fv, 0, 0, W, H);
    utest_check(at("c.txt", far.col, far.row), "wide again: back where it was");
    uitest_frame(&win);

    mid("b.txt", &x, &y);
    uitest_motion_at(&win, x, y, 0);
    utest_check(fv.table.hovered == row("b.txt"), "an icon under the pointer is lit");
    uui_fileview_reload(&fv);
    did("the folder read again");
    utest_check(fv.table.hovered == -1, "read again, none is until the pointer moves: rows are other files");

    saves = 0;
    uui_fileview_desk_resort(&fv);
    did("a sort");
    utest_check(at("folder", 0, 0) && at("a.txt", 0, 1) && saves == 5, "sorted: packed from the first cell, each saved");

    // THE POINT OF THE RECT: most inputs repaint a part.
    utest_checkf(bounded > 60 && whole < bounded / 4, "%d inputs repainted a part, %d the whole view", bounded, whole);
    uitest_window_free(&win);
    uui_fileview_free(&fv);
    uui_fileview_desk_free(&desk);
    free(before);
    return uitest_end();
}
