// A second window that is see-through (UAPP_WIN_ALPHA), repaints only what
// changed (UAPP_WIN_PARTIAL) and takes part in file drags (UAPP_WIN_FILE_DRAGS)
// -- ui/uapp.h's three flags, with the desktop's own view in it, as the desktop
// shell uses them. THE APP IS IN THIS FILE.
//
// THE LOAD-BEARING CHECK IS did(): after every input the frame on the screen is
// compared, all 32 bits of every pixel, with the one a whole repaint makes. A
// part painted wrong, or one that should have been and was not, is a difference.
// AND THE SIZE OF THE PART IS CHECKED beside it: a window repainted whole every
// time would pass the first.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uitest_app.h"
#include "keyboard.h"
#include "rt/sys.h"
#include "win_proto.h"
#include "base/uwmchan.h"
#include "base/uclip_page.h"
#include "media/uclip.h"
#include "ui/uapp.h"
#include "ui/uui_fileview.h"
#include "ui/uui_fileview_desk.h"
#include "ui/uui_ctxmenu.h"
#include "ui/uui_label.h"

#define DIR "/home/alpha"
#define W 640
#define H 400
#define VIEW 7

static struct uui_fileview fv;
static struct uui_fileview_desk desk;
static struct uui_label g_text;
static struct uui_item g_main[1], g_items[1];
static struct uapp_window *g_win;
static int drops;
static char drop_target[128];

// WHAT WAS ASKED TO BE PAINTED: the clip's area, over the two passes of a frame.
static int passes, area;
static void on_draw(struct uapp_window *w, struct uapp_draw *d) {
    (void)w;
    struct ugfx_clip c;
    ugfx_clip_save(d->surface, &c);
    passes++;
    area = c.active ? (c.x1 - c.x0) * (c.y1 - c.y0) : W * H;
    // Half of white over whatever is beneath: alpha 128 and white, or it is wrong.
    for (int y = H - 20; y < H - 10; y++) ugfx_blend_hspan(d->surface, W - 40, y, 20, 0xFFFFFF, 0, 128);
    ugfx_fill_rect(d->surface, W - 40, H - 40, 20, 10, 0x123456);
}

static void on_widget(struct uapp_window *w, int id, int reason) {
    if (id != VIEW || reason != UUI_REASON_DROP) return;
    drops++;
    const struct uui_drag *dg = uapp_window_drag(w);
    snprintf(drop_target, sizeof drop_target, "%s:%d", uui_fileview_drop_target(&fv), dg ? dg->count : -1);
}

// The window's menu, on the release, as the desktop's. The harness has no popup
// surfaces, so it is drawn IN the window: the way that must still repaint it.
static void on_button(struct uapp_window *w, int x, int y, unsigned buttons, int up) {
    (void)w;
    static int down;
    static const struct uui_menu_item more[] = { { .label = "Small", .code = 3 }, { .label = "Large", .code = 4 } };
    static const struct uui_menu_item rows[] = {
        { .label = "Refresh", .code = 1 }, { .label = "Icon size", .code = 2, .sub = more, .sub_count = 2 },
    };
    static const struct uui_ctxmenu_src src = { .items = rows, .count = 2 };
    if (!up) down = (buttons & 0x2) != 0;
    else if (down) { down = 0; uapp_popup_menu(&src, 0, x, y); }
}

static void on_key(struct uapp *a, int key, unsigned mods) {
    (void)a; (void)mods;
    if (key == 'r') uapp_window_redraw(g_win);
    if (key == 'p') uapp_window_redraw_rect(g_win, -5, -5, 15, 15);
}

static void on_open(struct uapp *a) {
    struct uapp_window_desc d = {
        .title = "Glass", .w = W, .h = H, .widgets = g_items, .widget_count = 1,
        .flags = UAPP_WIN_ALPHA | UAPP_WIN_PARTIAL | UAPP_WIN_FILE_DRAGS,
        .on_draw = on_draw, .on_widget = on_widget, .on_button = on_button,
    };
    g_win = uapp_window_open(a, &d);
}

int uitest_app_main(int argc, char **argv) {
    (void)argc; (void)argv;
    uui_label_init(&g_text, "Main");
    g_main[0] = (struct uui_item){ .ops = &uui_label_ops, .widget = &g_text, .name = "text" };
    uui_fileview_init(&fv, 0, 0, W, H);
    uui_fileview_set_navigable(&fv, 0);
    fv.desk = &desk;
    uui_fileview_set_mode(&fv, UUI_FILEVIEW_DESK);
    uui_fileview_set_dir(&fv, DIR);
    g_items[0] = (struct uui_item){ .ops = &uui_fileview_ops, .widget = &fv, .name = "desk", .id = VIEW };
    struct uapp_desc desc = { .title = "Main", .app_id = "alphawin", .cells_w = 30, .cells_h = 5,
                              .widgets = g_main, .widget_count = 1, .on_open = on_open, .on_key = on_key };
    return uapp_run(&desc);
}

// clipboardd's page, which holds the drag slot.
static int clip_page(void) {
    int fd = sys_shm_open(CLIP_SHM_NAME, sizeof(struct clip_page), SHM_CREATE | SHM_EXCL | SHM_USER);
    struct clip_page *p = fd < 0 ? (void *)-1
        : sys_mmap(0, sizeof *p, SYS_PROT_READ | SYS_PROT_WRITE, SYS_MAP_SHARED, fd, 0);
    if (p == (void *)-1) return 0;
    memset(p, 0, sizeof *p);
    p->daemon_pid = (uint32_t)sys_getpid();
    p->magic = CLIP_MAGIC;
    return 1;
}

static uint32_t *kept;
static int bounded, frames;   // inputs drawn as a part under a quarter of the window; inputs drawn at all
static void did(const char *what) {
    int part = passes ? area : 0, n = passes;
    memcpy(kept, uitest_app_argb(), W * H * 4);
    uitest_app_window(0);
    uitest_app_key('r', 0);
    uitest_app_window(1);
    int out = 0, at = 0;
    for (int i = 0; i < W * H; i++)
        if (kept[i] != uitest_app_argb()[i] && !out++) at = i;
    if (out) utest_checkf(0, "%s: %d pixels differ from a whole repaint, the first at %d,%d (%08x, %08x)", what, out,
                          at % W, at / W, kept[at], uitest_app_argb()[at]);
    if (n & 1) utest_checkf(0, "%s: a frame is two passes (%d)", what, n);
    if (n) frames++;
    if (n && part < W * H / 4) bounded++;
    passes = 0;
}

static void mid(const char *name, int *x, int *y) {
    int w, h;
    if (!uui_fileview_desk_box(&fv, uui_fileview_row_of(&fv, name), x, y, &w, &h)) {
        utest_checkf(0, "%s has a box", name);
        return;
    }
    *x += w / 2;
    *y += w / 2;
}

static void drag_to(int x0, int y0, int x1, int y1) {
    uitest_app_press_at(x0, y0);
    did("a press");
    for (int k = 1; k <= 8; k++) {
        uitest_app_move_to(x0 + (x1 - x0) * k / 8, y0 + (y1 - y0) * k / 8, 1);
        did("a held motion");
    }
}

int main(void) {
    uitest_begin("alphawin", "a second window: see-through, repainted in part, files dragged in and out");
    kept = malloc(W * H * 4);
    sys_mkdir(DIR);
    utest_check(uitest_file(DIR "/a.txt", "x") && uitest_file(DIR "/b.txt", "x") && sys_mkdir(DIR "/folder") == 0,
                "a folder of three");
    utest_check(clip_page(), "a clipboard page");
    uitest_app_dialogs(1);
    char *argv[] = { "alphawin", NULL };
    if (!uitest_app_start(1, argv)) return uitest_end();
    uitest_app_window(1);
    utest_check(uapp_window_is_open(g_win) && uitest_app_frames() == 1 && uitest_app_w() == W, "the window is up, one frame");

    // --- the alpha --------------------------------------------------------------
    const uint32_t *px = uitest_app_argb();
#define AT(x, y) uitest_app_argb()[(y) * W + (x)]
    utest_checkf(AT(W / 2, H - 5) == 0, "nothing drawn: alpha 0 (%08x)", px[(H - 5) * W + W / 2]);
    utest_checkf(AT(W - 30, H - 35) == 0xFF123456u, "an opaque pixel is opaque (%08x)", AT(W - 30, H - 35));
    uint32_t half = AT(W - 30, H - 15);
    utest_checkf(half >> 24 >= 126 && half >> 24 <= 130 && (half & 0xFFFFFF) == 0xFFFFFF,
                 "half of white over nothing is white at half (%08x)", half);
    int ink = 0, soft = 0;
    for (int i = 0; i < W * H; i++) { ink += AT(i % W, i / W) >> 24 == 255; soft += (AT(i % W, i / W) >> 24) % 255 != 0; }
    utest_checkf(ink > 1000 && soft > 500, "the icons are there, their edges soft (%d opaque, %d between)", ink, soft);
    uitest_app_keep("rest");
    passes = 0;

    // --- the part -----------------------------------------------------------------
    int x, y, fx, fy;
    mid("a.txt", &x, &y);
    int n = uitest_app_frames();
    uitest_app_move_to(x, y, 0);
    utest_checkf(uitest_app_frames() == n + 1 && passes == 2 && area < W * H / 10, "a hover paints its icon (%d px)", area);
    int dx, dy, dw, dh;
    int listed = uitest_app_damage(&dx, &dy, &dw, &dh);
    utest_checkf(listed && dw * dh < W * H / 10 && dw > 0, "and says so (%dx%d)", dw, dh);
    did("a hover");
    uitest_app_move_to(-1, -1, 0);
    utest_check(fv.table.hovered == -1 && passes == 2, "the pointer gone, the icon is not lit");
    did("a leave");
    uitest_app_move_to(x, y, 0);
    did("a hover again");
    uitest_app_move_to(x + 1, y, 0);
    utest_check(passes == 0, "a motion that changes nothing draws nothing");
    uitest_app_press_at(x, y);
    did("a press");
    uitest_app_release_at(x, y);
    did("a release");
    utest_check(fv.table.selected == uui_fileview_row_of(&fv, "a.txt"), "a click selects");
    drag_to(W - 200, H - 60, W - 300, H - 160);   // a band over the bare ground
    uitest_app_release_at(W - 300, H - 160);
    did("a band let go");
    uitest_app_window(0);
    uitest_app_key('p', 0);
    uitest_app_window(1);
    utest_checkf(passes == 2 && area == 100, "a rect asked for past the corner is cut to the window (%d px)", area);
    did("a rect asked for");

    // --- a drag out -----------------------------------------------------------------
    struct wmchan_msg m;
    utest_check(uitest_app_asked(WIN_REQ_DRAG_START, NULL) == 0, "no drag has been told of");
    drag_to(x, y, x + 220, y + 30);
    int asked = uitest_app_asked(WIN_REQ_DRAG_START, &m);
    utest_checkf(asked == 1 && m.window == 1 && m.a == 1,
                 "a dragged icon is offered to the desktop, once (%d, window %u, %d file)",
                 asked, m.window, m.a);
    utest_check(uapp_window_drag_active(g_win), "and the drag is on");
    uitest_app_asked(WIN_REQ_DRAG_FEEDBACK, &m);
    utest_checkf(m.a == 1 && !m.text[0], "over its own ground it may be let go, with no \"Move to\" (%s)", m.text);
    uitest_app_key(0x1B, 0);
    utest_check(!uapp_window_drag_active(g_win) && uitest_app_asked(WIN_REQ_DRAG_END, NULL) == 1, "Esc ends it, and says so");
    did("Esc");
    uitest_app_release_at(x + 220, y + 30);
    did("the button up after it");
    utest_check(drops == 0, "nothing was dropped");

    mid("folder", &fx, &fy);
    drag_to(x, y, fx, fy);
    uitest_app_asked(WIN_REQ_DRAG_FEEDBACK, &m);
    utest_checkf(m.a == 1 && !strcmp(m.text, "Move to folder"),
                 "over a folder it says what a release does (%s)", m.text);
    uitest_app_release_at(fx, fy);
    utest_checkf(drops == 1 && !strcmp(drop_target, DIR "/folder:1"), "let go there, the window is told (%d, %s)", drops, drop_target);
    utest_check(uitest_app_asked(WIN_REQ_DRAG_END, NULL) == 2, "and the drag is over");
    did("a drop");

    // --- one from another program -------------------------------------------------------
    static struct uclip c;
    uclip_drag_begin(&c);
    uclip_add(&c, "/home/other/one.txt");
    uclip_add(&c, "/home/other/two.txt");
    utest_check(uclip_drag_commit(&c), "two files of another folder in the drag slot");
    uitest_app_event(WIN_EV_DRAG_OVER, W - 200, H - 60, 0);
    uitest_app_asked(WIN_REQ_DRAG_FEEDBACK, &m);
    utest_check(m.a == 1, "the bare desktop takes them");
    did("a drag over the ground");
    uitest_app_event(WIN_EV_DRAG_OVER, fx, fy, 0);
    uitest_app_asked(WIN_REQ_DRAG_FEEDBACK, &m);
    utest_checkf(!strcmp(m.text, "Move to folder"), "a folder on it too (%s)", m.text);
    did("a drag over a folder");
    uitest_app_event(WIN_EV_DRAG_LEAVE, 0, 0, 0);
    utest_check(fv.drop_row == -2, "gone, the folder is not lit");
    did("a drag gone");
    uitest_app_event(WIN_EV_DRAG_OVER, W - 200, H - 60, 0);
    uitest_app_event(WIN_EV_DROP, W - 200, H - 60, 0);
    utest_checkf(drops == 2 && !strcmp(drop_target, DIR ":2"), "let go on the ground, the window is told (%s)", drop_target);
    did("a drop from outside");

    // --- its menu, drawn in the window -------------------------------------------------
    int bounded0 = bounded, frames0 = frames;
    uitest_app_rclick_at(60, H - 120);
    utest_check(uui_ctxmenu_is_open() && passes >= 2, "a right click opens the menu, and it is drawn");
    did("the menu open");
    const struct uui_menu_level *lv = &uui_ctxmenu_menu()->level[0];
    uitest_app_move_to(lv->x + 20, lv->y + 12, 0);
    utest_check(lv->hot == 0 && passes == 2, "a row under the pointer is lit, and drawn");
    did("a row lit");
    uitest_app_key(0x1B, 0);
    utest_check(!uui_ctxmenu_is_open() && passes >= 2, "Esc shuts it, and the window is drawn without it");
    did("the menu shut");
    frames = frames0;
    bounded = bounded0;

    utest_checkf(bounded > 20 && bounded * 10 >= frames * 7, "%d of %d inputs drew a part", bounded, frames);
    uitest_app_close();
    free(kept);
    return uitest_end();
}
