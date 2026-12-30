// A theme's PARTS (ui/ustyle.h): the shipped Classic 95 file reads with nothing refused and its button,
// check box, radio button, field and scrollbar are the dots Windows draws, its tabs, menus, lists and sliders too; a theme without parts leaves
// every widget alone; what a file gets wrong costs that part and no other; a picture is stretched between
// its borders, and one that is missing, too big or named by a path gives the widget its own drawing back;
// each of its marks at 125 and 150 % is Windows' own there, and one drawn for 100 % alone grows with the scale;
// a theme saved and read again is the same style; and the pixel font is dots at its own sizes alone.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "uitest.h"
#include "ttf.h"
#include "font_shm.h"
#include "syscall_abi.h"
#include "rt/sys.h"
#include "base/ufile.h"
#include "base/ufontface.h"
#include "base/uthemepath.h"
#include "base/usetting.h"
#include "ui/ustrip.h"
#include "ui/ustyle.h"
#include "ui/utheme.h"
#include "ui/utheme_file.h"
#include "ui/uui_caption.h"
#include "ui/uui_button.h"
#include "ui/uui_checkbox.h"
#include "ui/uui_primitives.h"
#include "ui/uui_scrollbar.h"
#include "ui/uui_listbox.h"
#include "ui/uui_dropdown.h"
#include "ui/uui_segmented.h"
#include "ui/uui_switch.h"
#include "ui/uui_table.h"

#define SW 120
#define SH 80
#define BG 0x123456u
static uint32_t g_px[SW * SH];
static struct ugfx_surface g_s = { .pixels = g_px, .w = SW, .h = SH };
static uint32_t at(int x, int y) { return g_px[y * SW + x] & 0xFFFFFFu; }
static void ground(void) { for (int i = 0; i < SW * SH; i++) g_px[i] = BG; }

// The surface at (x, y) against rows of letters: W white, L DFDFDF, F C0C0C0, D 808080, K black, N navy,
// `.` the ground. Says the first dot that differs.
static void dots(const char *what, int x, int y, const char *const *rows, int n) {
    static const char KEY[] = "WLFDKN.";
    static const uint32_t C[] = { 0xFFFFFF, 0xDFDFDF, 0xC0C0C0, 0x808080, 0, 0x000080, BG };
    char d[96] = "";
    int bad = 0;
    for (int j = 0; j < n; j++)
        for (int i = 0; rows[j][i]; i++) {
            uint32_t want = C[strchr(KEY, rows[j][i]) - KEY], got = at(x + i, y + j);
            if (want != got && !bad++) snprintf(d, sizeof d, "(%d,%d) is %06x, not %06x", i, j, got, want);
        }
    utest_check_detail(bad == 0, what, d);
}

static int load(const char *stem, struct utheme *t) {
    int bad = -1;
    char path[UTHEME_PATH_MAX];
    if (!utheme_path(stem, path, sizeof path) || !utheme_load_path(path, t, 0, &bad)) return -1;
    return bad;
}

static void classic95(void) {
    struct utheme t;
    int bad = load("classic-95", &t);
    char d[64];
    snprintf(d, sizeof d, "%d line(s) refused", bad);
    utest_check_detail(bad == 0, "the Classic 95 theme reads, every line of it", d);
    utheme_set(&t);

    ground();
    uui_button_draw(&g_s, 10, 10, 12, 9, "", UTHEME_BUTTON_BG, UTHEME_TEXT, UUI_STATE_REST);
    static const char *const BUTTON[] = { ".............", ".WWWWWWWWWWWK", ".WLLLLLLLLLDK", ".WLFFFFFFFFDK",
        ".WLFFFFFFFFDK", ".WLFFFFFFFFDK", ".WLFFFFFFFFDK", ".WLFFFFFFFFDK", ".WDDDDDDDDDDK", ".KKKKKKKKKKKK" };
    dots("a button's four lines", 9, 9, BUTTON, 10);
    uui_button_draw(&g_s, 10, 10, 12, 9, "", UTHEME_BUTTON_BG, UTHEME_TEXT, UUI_STATE_PRESSED);
    static const char *const HELD[] = { "KKKKKKKKKKKW", "KDDDDDDDDDLW", "KDFFFFFFFFLW", "KDFFFFFFFFLW",
        "KDFFFFFFFFLW", "KDFFFFFFFFLW", "KDFFFFFFFFLW", "KLLLLLLLLLLW", "WWWWWWWWWWWW" };
    dots("...held, turned inside out", 10, 10, HELD, 9);
    uui_button_draw(&g_s, 10, 10, 12, 9, "", UTHEME_ACCENT, UTHEME_ACCENT_TEXT, UUI_STATE_REST);
    static const char *const ENTER[] = { "KKKKKKKKKKKK", "KWWWWWWWWWKK", "KWLLLLLLLDKK", "KWLFFFFFFDKK",
        "KWLFFFFFFDKK", "KWLFFFFFFDKK", "KWDDDDDDDDKK", "KKKKKKKKKKKK", "KKKKKKKKKKKK" };
    dots("...the one Enter presses, in a black line", 10, 10, ENTER, 9);

    struct uui_checkbox cb;
    memset(&cb, 0, sizeof cb);
    cb.x = 20; cb.y = 20; cb.w = 60; cb.h = 13; cb.checked = 1;
    cb.bg = BG;
    ground();
    uui_checkbox_draw(&g_s, &cb);
    static const char *const TICKED[] = { "DDDDDDDDDDDDW", "DKKKKKKKKKKLW", "DKWWWWWWWWWLW", "DKWWWWWWWKWLW",
        "DKWWWWWWKKWLW", "DKWKWWWKKKWLW", "DKWKKWKKKWWLW", "DKWKKKKKWWWLW", "DKWWKKKWWWWLW", "DKWWWKWWWWWLW",
        "DKWWWWWWWWWLW", "DLLLLLLLLLLLW", "WWWWWWWWWWWWW" };
    dots("a ticked box", 20, 20, TICKED, 13);

    ground();
    const struct ustyle_face *f = ustyle_face(USTYLE_RADIO, USTYLE_CHECKED);
    if (f) ustyle_draw(&g_s, f, 40, 20, 12, 12, UTHEME_WHITE);
    static const char *const CHOSEN[] = { "....DDDD....", "..DDKKKKDD..", ".DKKWWWWKKW.", ".DKWWWWWWLW.",
        "DKWWWKKWWWLW", "DKWWKKKKWWLW", "DKWWKKKKWWLW", "DKWWWKKWWWLW", ".DKWWWWWWLW.", ".DLLWWWWLLW.",
        "..WWLLLLWW..", "....WWWW...." };
    dots("a chosen radio button", 40, 20, CHOSEN, 12);

    ground();
    uui_field_frame(&g_s, 10, 10, 8, 6, UTHEME_WHITE, UTHEME_OUTLINE, 0);
    static const char *const FIELD[] = { "DDDDDDDW", "DKKKKKLW", "DKWWWWLW", "DKWWWWLW", "DLLLLLLW", "WWWWWWWW" };
    dots("a text field's box", 10, 10, FIELD, 6);

    ground();
    uui_scrollbar_draw(&g_s, 10, 4, 16, 70, 100, 10, 0, UTHEME_CHROME, UTHEME_BUTTON_BG, 0);
    static const char *const UP[] = { "LLLLLLLLLLLLLLLK", "LWWWWWWWWWWWWWDK", "LWFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFDK",
        "LWFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFDK", "LWFFFFFKFFFFFFDK", "LWFFFFKKKFFFFFDK", "LWFFFKKKKKFFFFDK",
        "LWFFKKKKKKKFFFDK", "LWFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFDK",
        "LDDDDDDDDDDDDDDK", "KKKKKKKKKKKKKKKK" };
    dots("a scrollbar has its arrow, though the app asked for none", 10, 4, UP, 16);
    int odd = 0;
    for (int y = 22; y < 28; y++) for (int x = 10; x < 26; x++) odd += at(x, y) != ((x ^ y) & 1 ? 0xC0C0C0u : 0xFFFFFFu);
    int even = 0;
    for (int y = 22; y < 28; y++) for (int x = 10; x < 26; x++) even += at(x, y) != ((x ^ y) & 1 ? 0xFFFFFFu : 0xC0C0C0u);
    utest_checkf(odd == 0 || even == 0, "...and its trough is every other dot (%d, %d)", odd, even);

    struct uui_caption c;
    uui_caption_layout(t.caption_style, 18, &c);
    utest_checkf(c.w == 16 && c.h == 14 && c.y == 2 && uui_caption_x(&c, 100, UUI_CAPTION_CLOSE) == 82 &&
                 uui_caption_x(&c, 100, UUI_CAPTION_MAX) == 64 && uui_caption_x(&c, 100, UUI_CAPTION_MIN) == 48,
                 "close stands two pixels off maximize, which touches minimize (%d %d %d)",
                 uui_caption_x(&c, 100, 0), uui_caption_x(&c, 100, 1), uui_caption_x(&c, 100, 2));
    ground();
    uui_caption_draw(&g_s, &t, &c, UUI_CAPTION_CLOSE, 10, 10, t.titlebar, t.titlebar_text, UUI_STATE_REST, 0);
    static const char *const CLOSE[] = { "WWWWWWWWWWWWWWWK", "WLLLLLLLLLLLLLDK", "WLFFFFFFFFFFFFDK", "WLFFKKFFFFKKFFDK",
        "WLFFFKKFFKKFFFDK", "WLFFFFKKKKFFFFDK", "WLFFFFFKKFFFFFDK", "WLFFFFKKKKFFFFDK", "WLFFFKKFFKKFFFDK",
        "WLFFKKFFFFKKFFDK", "WLFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFDK", "WDDDDDDDDDDDDDDK", "KKKKKKKKKKKKKKKK" };
    dots("the close button and its cross", 10, 10, CLOSE, 14);
    ground();
    uui_caption_draw(&g_s, &t, &c, UUI_CAPTION_MAX, 10, 10, t.titlebar, t.titlebar_text, UUI_STATE_REST, 0);
    static const char *const MAX[] = { "WWWWWWWWWWWWWWWK", "WLLLLLLLLLLLLLDK", "WLFKKKKKKKKKFFDK", "WLFKKKKKKKKKFFDK",
        "WLFKFFFFFFFKFFDK", "WLFKFFFFFFFKFFDK", "WLFKFFFFFFFKFFDK", "WLFKFFFFFFFKFFDK", "WLFKFFFFFFFKFFDK",
        "WLFKFFFFFFFKFFDK", "WLFKKKKKKKKKFFDK", "WLFFFFFFFFFFFFDK", "WDDDDDDDDDDDDDDK", "KKKKKKKKKKKKKKKK" };
    dots("the maximize button and its box", 10, 10, MAX, 14);
    ground();
    uui_caption_draw(&g_s, &t, &c, UUI_CAPTION_MAX, 10, 10, t.titlebar, t.titlebar_text, UUI_STATE_PRESSED, 0);
    static const char *const MAX_HELD[] = { "KKKKKKKKKKKKKKKW", "KDDDDDDDDDDDDDLW", "KDFFFFFFFFFFFFLW", "KDFFKKKKKKKKKFLW",
        "KDFFKKKKKKKKKFLW", "KDFFKFFFFFFFKFLW", "KDFFKFFFFFFFKFLW", "KDFFKFFFFFFFKFLW", "KDFFKFFFFFFFKFLW",
        "KDFFKFFFFFFFKFLW", "KDFFKFFFFFFFKFLW", "KDFFKKKKKKKKKFLW", "KLLLLLLLLLLLLLLW", "WWWWWWWWWWWWWWWW" };
    dots("...held down, a dot right and a dot lower", 10, 10, MAX_HELD, 14);
    ground();
    uui_caption_draw(&g_s, &t, &c, UUI_CAPTION_RESTORE, 10, 10, t.titlebar, t.titlebar_text, UUI_STATE_REST, 0);
    static const char *const RESTORE[] = { "WWWWWWWWWWWWWWWK", "WLLLLLLLLLLLLLDK", "WLFFFKKKKKKFFFDK", "WLFFFKKKKKKFFFDK",
        "WLFFFKFFFFKFFFDK", "WLFKKKKKKFKFFFDK", "WLFKKKKKKFKFFFDK", "WLFKFFFFKKKFFFDK", "WLFKFFFFKFFFFFDK",
        "WLFKFFFFKFFFFFDK", "WLFKKKKKKFFFFFDK", "WLFFFFFFFFFFFFDK", "WDDDDDDDDDDDDDDK", "KKKKKKKKKKKKKKKK" };
    dots("the restore button and its two windows", 10, 10, RESTORE, 14);
}

// The display scale, as fontd's beacon gives it.
static void scale(int pct) {
    static struct font_beacon *b;
    if (!b) {
        int fd = sys_shm_open(FONT_BEACON_NAME, sizeof *b, SHM_CREATE | SHM_PUBLIC);
        b = sys_mmap(0, sizeof *b, SYS_PROT_READ | SYS_PROT_WRITE, SYS_MAP_SHARED, fd, 0);
        b->magic = FONT_BEACON_MAGIC;
    }
    b->scale_pct = (uint32_t)pct;
    b->generation++;
    ugfx_font_recheck();
    utest_checkf(ugfx_scale_pct() == pct, "the display scale is %d %%", ugfx_scale_pct());
}

static void part(const char *what, enum ustyle_part p, unsigned st, int w, int h, const char *const *rows) {
    const struct ustyle_face *f = ustyle_face(p, st);
    ground();
    if (f) ustyle_draw(&g_s, f, 10, 10, w, h, UTHEME_BUTTON_BG);
    dots(what, 10, 10, rows, h);
}

// The inked box of a part's black dots in a w x h rect.
static void black(enum ustyle_part p, unsigned st, int w, int h, int *bx, int *by, int *bw, int *bh) {
    const struct ustyle_face *f = ustyle_face(p, st);
    int x0 = w, y0 = h, x1 = -1, y1 = -1;
    ground();
    if (f) ustyle_draw(&g_s, f, 10, 10, w, h, UTHEME_BUTTON_BG);
    for (int y = 2; y < h - 2; y++)
        for (int x = 2; x < w - 2; x++) {
            if (at(10 + x, 10 + y)) continue;
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
        }
    *bx = x0; *by = y0; *bw = x1 - x0 + 1; *bh = y1 - y0 + 1;
}

static int theme(const char *stem, const char *body, struct utheme *t);

// The lists, menus and tabs, whose dots are read off the same screens.
static void classic95_lists(void) {
    struct utheme t;
    load("classic-95", &t);
    utheme_set(&t);
    static const char *const FRONT[] = { "..WWWWWW..", ".WLLLLLLK.", "WLFFFFFFDK", "WLFFFFFFDK", "WLFFFFFFDK" };
    part("a tab: two light lines, cut corners, two dark lines, no foot", USTYLE_TAB, USTYLE_CHECKED, 10, 5, FRONT);
    static const char *const EDGE[] = { "WWWWWW", "LLLLLL" };
    part("...over the page's two", USTYLE_TAB_LINE, 0, 6, 2, EDGE);
    static const char *const MENU[] = { "LLLLLLLK", "LWWWWWDK", "LWFFFFDK", "LWFFFFDK", "LDDDDDDK", "KKKKKKKK" };
    part("a menu's card is a window's frame", USTYLE_MENU, 0, 8, 6, MENU);
    static const char *const RULE[] = { "......", "......", "DDDDDD", "WWWWWW", "......", "......" };
    part("...its separator a groove in the middle of its row", USTYLE_MENU_RULE, 0, 6, 6, RULE);
    static const char *const UPRIGHT[] = { "..DW..", "..DW.." };
    const struct ustyle_face *f = ustyle_face(USTYLE_MENU_RULE, 0);
    ground();
    if (f) ustyle_draw(&g_s, f, 10, 10, 6, 7, 0);
    dots("...and one taller than wide stands up", 10, 11, UPRIGHT, 2);
    static const char *const TIP[] = { "KKKK", "K", "K", "KKKK" };
    part("a tooltip stands in a black line", USTYLE_TOOLTIP, 0, 4, 4, TIP);
    static const char *const BLOCKS[] = { "NNNN..NNNN..NNNN", "NNNN..NNNN..NNNN", "NNNN..NNNN..NNNN", "NNNN..NNNN..NNNN",
                                          "NNNN..NNNN..NNNN", "NNNN..NNNN..NNNN" };
    f = ustyle_face(USTYLE_PROGRESS_BAR, 0);
    ground();
    if (f) ustyle_draw(&g_s, f, 10, 10, 13, 6, UTHEME_ACCENT);
    dots("what is done is blocks, the last one whole", 10, 10, BLOCKS, 6);
    static const char *const ROW[] = { "NNNN", "NNNN" };
    part("a chosen row is navy", USTYLE_ROW, USTYLE_CHECKED, 4, 2, ROW);
    f = ustyle_face(USTYLE_ROW, USTYLE_CHECKED);
    utest_check(f && (UUI_COLOR(f->text, 0) & 0xFFFFFF) == 0xFFFFFF, "...and what is written on it white");
    utest_check(!ustyle_face(USTYLE_MENU_ITEM, UUI_STATE_HOVER) ? 0 : ustyle_face(USTYLE_MENU_ITEM, UUI_STATE_HOVER)->n > 0,
                "a menu's row lights under the pointer");
}

// The taskbar and the Start menu's band, whose dots are read off its screens too.
static void classic95_strip(void) {
    struct utheme t;
    load("classic-95", &t);
    utheme_set(&t);
    static const char *const FRONT[] = { "KKKKKKKW", "KDDDDDLW", "KDFWFWLW", "KDWFWFLW", "KLLLLLLW", "WWWWWWWW" };
    part("the front window's button is held in over a dither", USTYLE_TASK_BUTTON, USTYLE_CHECKED, 8, 6, FRONT);
    const struct ustyle_face *on = ustyle_face(USTYLE_TASK_BUTTON, USTYLE_CHECKED), *off = ustyle_face(USTYLE_TASK_BUTTON, 0);
    utest_check(on && off && on->bold && on->nudge == 1 && !off->bold && !off->nudge,
                "...its name bold and a dot down and right, the others' plain");
    static const char *const TRAY[] = { "DDDDW", "D...W", "D...W", "WWWWW" };
    part("the tray's box is a status bar's pane", USTYLE_TRAY, 0, 5, 4, TRAY);
    utest_check(!ustyle_face(USTYLE_TASK_PIN, UUI_STATE_REST) && ustyle_face(USTYLE_TASK_PIN, UUI_STATE_HOVER),
                "a pinned app is flat until it is pointed at");
    const struct ustyle_face *side = ustyle_face(USTYLE_START_SIDE, 0);
    utest_check(side && ustyle_metric(USTYLE_M_START_SIDE, 0) == 21 && (UUI_COLOR(side->emboss, 0) & 0xFFFFFF) == 0xFFFFFF,
                "the Start menu's band is 21 wide, the end of its name white");
    scale(200);
    utest_checkf(ustyle_metric(USTYLE_M_START_SIDE, 0) == 42 && ustyle_metric(USTYLE_M_TASK_BUTTON_W, 0) == 320 &&
                 ustyle_metric(USTYLE_M_TASKBAR_FRAME, 0) == 2, "...twice that at 200 %%, as a button is and the strip's edge is not (%d %d)",
                 ustyle_metric(USTYLE_M_START_SIDE, 0), ustyle_metric(USTYLE_M_TASK_BUTTON_W, 0));
    scale(100);
    struct ustrip_buttons b;
    ustrip_buttons(28, USTRIP_BOTTOM, 0, 0, 640, 28, 0, &b);
    utest_checkf(ustrip_themed() && !ustrip_dark(1) && b.y == 4 && b.h == 22, "a strip of 28 has buttons of 22, 4 down (%d, %d)", b.h, b.y);

    utheme_default(&t);
    utheme_set(&t);
    utest_check(!ustrip_themed() && ustrip_dark(1) && !ustrip_dark(0), "a theme that draws no strip leaves it to the setting");
    utest_check(theme("wide", "[metrics]\ntaskbar_button_width=400\nstart_side=49\n[parts]\ntaskbar.button=fill FFFFFF\n"
                      "start.button=fill FFFFFF\n", &t) == 1 && ustyle_metric(USTYLE_M_TASK_BUTTON_W, 0) == 400,
                "a button may be 400 wide, and a band no wider than 48");
    int plain = utheme_control_h();
    utest_check(theme("tall", "[metrics]\ncontrol_height=40\n", &t) == 0, "a theme says how high a control is");
    utheme_set(&t);
    struct uui_button tall;
    int w = 0, h = 0;
    uui_button_set(&tall, "OK", 1);
    uui_button_natural_size(&tall, &w, &h);
    utest_checkf(plain != 40 && utheme_control_h() == 40 && h == 40, "...and every control follows it (%d without, %d, a button %d)",
                 plain, utheme_control_h(), h);
    theme("wide", "[metrics]\ntaskbar_button_width=400\nstart_side=49\n[parts]\ntaskbar.button=fill FFFFFF\n"
          "start.button=fill FFFFFF\n", &t);
    utheme_set(&t);
    utest_check(!ustyle_face(USTYLE_TASK_BUTTON, USTYLE_CHECKED) && !ustyle_face(USTYLE_START_BUTTON, USTYLE_CHECKED),
                "a theme that draws no front window's button leaves that to the taskbar");
}

// The rest of the controls. The slider, the status bar's panes and the list's
// frame are dots read from Windows 95's own.
static void classic95_controls(void) {
    struct utheme t;
    load("classic-95", &t);
    utheme_set(&t);
    static const char *const THUMB[] = {
        "WWWWWWWWWWK", "WLLLLLLLLDK", "WLFFFFFFFDK", "WLFFFFFFFDK", "WLFFFFFFFDK", "WLFFFFFFFDK", "WLFFFFFFFDK",
        "WLFFFFFFFDK", "WLFFFFFFFDK", "WLFFFFFFFDK", "WLFFFFFFFDK", "WLFFFFFFFDK", "WLFFFFFFFDK", "WLFFFFFFFDK",
        "WLFFFFFFFDK", "WLFFFFFFFDK", ".WLFFFFFDK.", "..WLFFFDK..", "...WLFDK...", "....WDK....", ".....K....." };
    part("a slider's thumb is a pointer with its foot at the ticks", USTYLE_SLIDER_THUMB, 0, 11, 21, THUMB);
    static const char *const GROOVE[] = { "DDDDDDDW", "DKKKKKLW", "DLLLLLLW", "WWWWWWWW" };
    part("...in a groove four lines deep", USTYLE_SLIDER_TRACK, 0, 8, 4, GROOVE);
    int w, h;
    uui_thumb_size(14, &w, &h);
    utest_check(w == 11 && h == 21, "...as large as the theme says");
    const struct ustyle_face *f = ustyle_face(USTYLE_SLIDER_THUMB, UUI_STATE_DISABLED);
    ground();
    if (f) ustyle_draw(&g_s, f, 10, 10, 11, 21, UTHEME_BUTTON_BG);
    int white = 0;
    for (int y = 13; y < 23; y++) for (int x = 12; x < 19; x++) white += (g_px[y * SW + x] & 0xFFFFFF) == 0xFFFFFF;
    utest_check(white == 35, "...and dithered when it cannot be moved");
    static const char *const PANE[] = { "DDDDW", "D...W", "D...W", "WWWWW" };
    part("a status bar's pane is sunken by one line", USTYLE_STATUS, 0, 5, 4, PANE);
    static const char *const WELL[] = { "DDDDDW", "DKKKLW", "DK..LW", "DLLLLW", "WWWWWW" };
    part("a list stands in a frame of two", USTYLE_LIST, 0, 6, 5, WELL);
    static const char *const ETCH[] = { "DDDDDF", "DWWWDW", "DWFFDW", "DDDDDW", "FWWWWW" };
    part("a group is one line etched into the page", USTYLE_GROUP, 0, 6, 5, ETCH);
    utest_check(!ustyle_face(USTYLE_TOOL, UUI_STATE_REST) && ustyle_face(USTYLE_TOOL, UUI_STATE_HOVER) &&
                ustyle_face(USTYLE_TOOL, USTYLE_CHECKED), "a toolbar's button is flat until it is pointed at or latched");
    utest_check(UTHEME_CARD == UTHEME_PANEL_BG && UTHEME_WHITE != UTHEME_PANEL_BG, "a card is the page's colour, a field is not");

    // Lists take their frame out of the rect they are given, and give it back.
    static const char *const ROWS[] = { "one", "two" };
    struct uui_listbox lb = { 0 };
    uui_listbox_init(&lb, 0, 0, 0, 0, ROWS, 2);
    int nw, nh, bx, by, bw, bh;
    uui_listbox_ops.natural_size(&lb, &nw, &nh);
    for (int i = 0; i < 2; i++) uui_listbox_ops.set_geometry(&lb, 10, 10, 60, nh);
    uui_listbox_ops.bounds(&lb, &bx, &by, &bw, &bh);
    utest_check(lb.x == 12 && lb.w == 56 && bx == 10 && by == 10 && bw == 60 && bh == nh,
                "a list placed twice stands where it was put, its rows inside the frame");
    utest_check(nh == 2 * uui_listbox_row_h(&lb) + 4 && uui_listbox_visible_rows(&lb) == 2, "...and asks for room for both");
    utheme_default(&t);
    utheme_set(&t);
    uui_listbox_ops.set_geometry(&lb, 10, 10, 60, nh);
    utest_check(lb.x == 10 && lb.w == 60 && !lb.well, "...and with a theme that frames none, to the edge");
    // A half-written theme: a switch with no drawing for ON may not show OFF's.
    theme("halfon", "[parts]\nswitch=fill FFFFFF\nsegment=fill FFFFFF\ntoolbar.button=fill FFFFFF\n", &t);
    utheme_set(&t);
    utest_check(ustyle_face(USTYLE_SWITCH, 0) && !ustyle_face(USTYLE_SWITCH, USTYLE_CHECKED) &&
                !ustyle_face(USTYLE_SEGMENT, USTYLE_CHECKED) && !ustyle_face(USTYLE_TOOL, USTYLE_CHECKED),
                "a theme that draws a switch only off leaves on to the widget");
    struct uui_switch sw;
    int w0, h0;
    uui_switch_init(&sw, 1);
    uui_switch_natural_size(&sw, &nw, &nh);
    utheme_default(&t);
    utheme_set(&t);
    uui_switch_natural_size(&sw, &w0, &h0);
    utest_check(nw == w0 && nh == h0, "...in the widget's own size");
    // ...and segments drawn only when chosen: the others may not vanish.
    static const char *const SEG[] = { "One", "Two" };
    struct uui_segmented sg = { 0 };
    theme("halfseg", "[parts]\nsegment.checked=fill FFFFFF\n", &t);
    utheme_set(&t);
    uui_segmented_init(&sg, SEG, 2, 0);
    uui_segmented_set_geometry(&sg, 10, 10);
    ground();
    uui_segmented_draw(&g_s, &sg);
    utest_check(at(sg.x + sg.w - 4, sg.y + sg.h / 2) != BG, "...and one that draws only the chosen segment, all of them");
}

// The keyboard's row and the pointer's, on a selection that is dark.
static int count(uint32_t c) {
    int n = 0;
    for (int i = 0; i < SW * SH; i++) n += (g_px[i] & 0xFFFFFFu) == c;
    return n;
}
static uint32_t tint_all(void *ctx, int row) { (void)ctx; (void)row; return UTHEME_SELECTION; }
static void no_cell(void *ctx, int row, int col, char *out, int cap) { (void)ctx; (void)row; (void)col; if (cap) out[0] = 0; }
static void classic95_rows(void) {
    struct utheme t;
    load("classic-95", &t);
    utheme_set(&t);
    ground();
    uui_select_fill(&g_s, 10, 10, 40, 20, 0);
    int quiet = count(0xFFFF7F);
    uui_select_fill(&g_s, 10, 10, 40, 20, 1);
    utest_check(!quiet && count(0xFFFF7F) > 40, "a chosen cell shows the keyboard on it, in dots that show on navy");
    static const char *const ROWS[] = { "one", "two", "three" };
    struct uui_dropdown d = { 0 };
    uui_dropdown_init(&d, 10, 2, 60, 20, ROWS, 3);
    uui_dropdown_key(&d, '\n');
    int rh = uui_listbox_row_h(&d.list);
    uui_listbox_hover(&d.list, d.list.x + 4, d.list.y + rh + rh / 2);
    ground();
    uui_dropdown_draw_popup(&g_s, &d);
    int rx = d.list.x + d.list.w - 5;
    utest_check(at(rx, d.list.y + 3) == 0xFFFFFF && at(rx, d.list.y + rh + 3) == 0x000080, "an open drop-down's bar is on the row under the pointer");
    uui_dropdown_key(&d, '\n');
    utest_check(d.list.selected == 1 && !d.open, "...and Enter takes the row that is lit");
    static const struct uui_table_column COLS[] = { { .title = "A" } };
    static struct uui_table tb;
    uui_table_init(&tb, 0, 0, 0, 0, COLS, 1, no_cell, 0);
    uui_table_set_rows(&tb, 2);
    tb.tint = tint_all;
    uui_table_ops.set_geometry(&tb, 4, 4, 100, 74);
    tb.selected = -1;
    tb.hovered = 0;
    ground();
    uui_table_draw(&g_s, &tb);
    int with = count(0x000080);
    tb.hovered = -1;
    ground();
    uui_table_draw(&g_s, &tb);
    utest_check(with > 1000 && with == count(0x000080), "a marked row stays marked under the pointer");
    utheme_default(&t);
    utheme_set(&t);
}

static void palette(const char *path, const char *stem, const char *text, struct utheme *t) {
    uitest_file(path, text);
    load(stem, t);
    utheme_set(t);
}

// `selection_text` and `accent_soft` follow another role until a theme gives them.
static void following(void) {
    struct utheme t, u;
    struct utheme_bundle b;
    memset(&b, 0, sizeof b);
    palette("/etc/themes/plainsel.theme", "plainsel", "Name=P\ntext=112233\nselection_bg=445566\nfield_bg=EEDDCC\n", &t);
    utheme_set(&t);
    utest_check((t.selection_text & 0xFFFFFF) == 0x112233 && (t.accent_soft & 0xFFFFFF) == 0x445566,
                "a theme that names no selection text has its own text there, and its selection for a wash");
    utest_check((UTHEME_CARD & 0xFFFFFF) == 0xEEDDCC, "...and its field's colour for a card");
    int field = -1;
    for (int r = 0; r < utheme_role_count; r++) if (!strcmp(utheme_roles[r].key, "field_bg")) field = r;
    u = t;
    utheme_role_set(&u, field, 0x010203);
    utest_check(u.field_bg == 0x010203 && u.card_bg == 0x010203, "...which it goes on being when that one is edited");
    int card = -1;
    for (int r = 0; r < utheme_role_count; r++) if (!strcmp(utheme_roles[r].key, "card_bg")) card = r;
    utheme_role_set(&u, card, 0x040506);
    utheme_role_set(&u, field, 0x070809);
    utest_check(u.field_bg == 0x070809 && u.card_bg == 0x040506, "...until it is given its own");
    utheme_role_set(&u, field, 0x040506);
    utheme_role_set(&u, field, 0x070809);
    utest_check(u.card_bg == 0x040506, "...and one dragged past that colour does not take it along");
    utest_check(utheme_on_selection(0x778899) == 0x778899 && !utheme_select_begin(), "...so nothing on a chosen row changes ink");
    char text[4096] = "";
    utest_check(utheme_save("/etc/themes/plainsel2.theme", &t, &b, "x") &&
                uitest_read_file("/etc/themes/plainsel2.theme", text, sizeof text) && !strstr(text, "selection_text") &&
                !strstr(text, "accent_soft") && !strstr(text, "card_bg"), "...and saved, it still names neither");
    palette("/etc/themes/inksel.theme", "inksel", "Name=I\ntext=112233\nselection_bg=000080\nselection_text=FFFFFF\naccent_soft=AABBCC\n", &t);
    utheme_set(&t);
    int begun = utheme_select_begin();
    utest_check(begun && (UTHEME_TEXT & 0xFFFFFF) == 0xFFFFFF && (utheme_current()->text_muted & 0xFFFFFF) == 0xFFFFFF &&
                (utheme_action(UTHEME_ACT_DANGER) & 0xFFFFFF) == 0xFFFFFF, "one that does puts every ink on a chosen row in it");
    utheme_select_end(begun);
    utest_check((UTHEME_TEXT & 0xFFFFFF) == 0x112233 && (utheme_on_selection(0x778899) & 0xFFFFFF) == 0xFFFFFF,
                "...and the row after it in its own");
    utest_check(utheme_save("/etc/themes/inksel2.theme", &t, &b, "x") && load("inksel2", &u) == 0 &&
                u.selection_text == t.selection_text && u.accent_soft == t.accent_soft, "...and saved, both come back");
}

static void scaled(void) {
    static const char *const MIN125[] = {
        "WWWWWWWWWWWWWWWWWWWWK", "WLLLLLLLLLLLLLLLLLLDK", "WLFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFFFFFFFFFFFFFDK", "WLFFFKKKKKKKKFFFFFFDK", "WLFFFKKKKKKKKFFFFFFDK", "WLFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFFFFFFFFFFFFFDK", "WDDDDDDDDDDDDDDDDDDDK", "KKKKKKKKKKKKKKKKKKKKK" };
    static const char *const MAX125[] = {
        "WWWWWWWWWWWWWWWWWWWWK", "WLLLLLLLLLLLLLLLLLLDK", "WLFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFDK",
        "WLFFKKKKKKKKKKKFFFFDK", "WLFFKKKKKKKKKKKFFFFDK", "WLFFKFFFFFFFFFKFFFFDK", "WLFFKFFFFFFFFFKFFFFDK",
        "WLFFKFFFFFFFFFKFFFFDK", "WLFFKFFFFFFFFFKFFFFDK", "WLFFKFFFFFFFFFKFFFFDK", "WLFFKFFFFFFFFFKFFFFDK",
        "WLFFKFFFFFFFFFKFFFFDK", "WLFFKFFFFFFFFFKFFFFDK", "WLFFKKKKKKKKKKKFFFFDK", "WLFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFFFFFFFFFFFFFDK", "WDDDDDDDDDDDDDDDDDDDK", "KKKKKKKKKKKKKKKKKKKKK" };
    static const char *const RESTORE125[] = {
        "WWWWWWWWWWWWWWWWWWWWK", "WLLLLLLLLLLLLLLLLLLDK", "WLFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFKKKKKKKKKFFFDK", "WLFFFFFKKKKKKKKKFFFDK", "WLFFFFFKFFFFFFFKFFFDK", "WLFFFFFKFFFFFFFKFFFDK",
        "WLFFKKKKKKKKKFFKFFFDK", "WLFFKKKKKKKKKFFKFFFDK", "WLFFKFFFFFFFKKKKFFFDK", "WLFFKFFFFFFFKFFFFFFDK",
        "WLFFKFFFFFFFKFFFFFFDK", "WLFFKFFFFFFFKFFFFFFDK", "WLFFKKKKKKKKKFFFFFFDK", "WLFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFFFFFFFFFFFFFDK", "WDDDDDDDDDDDDDDDDDDDK", "KKKKKKKKKKKKKKKKKKKKK" };
    static const char *const CLOSE125[] = {
        "WWWWWWWWWWWWWWWWWWWWK", "WLLLLLLLLLLLLLLLLLLDK", "WLFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFFFFFFFFFFFFFDK", "WLFFFFKKFFFFFKKFFFFDK", "WLFFFFKKKFFFKKKFFFFDK", "WLFFFFFKKKFKKKFFFFFDK",
        "WLFFFFFFKKKKKFFFFFFDK", "WLFFFFFFFKKKFFFFFFFDK", "WLFFFFFFKKKKKFFFFFFDK", "WLFFFFFKKKFKKKFFFFFDK",
        "WLFFFFKKKFFFKKKFFFFDK", "WLFFFFKKFFFFFKKFFFFDK", "WLFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFFFFFFFFFFFFFDK", "WDDDDDDDDDDDDDDDDDDDK", "KKKKKKKKKKKKKKKKKKKKK" };
    static const char *const UP125[] = {
        "LLLLLLLLLLLLLLLLLLLK", "LWWWWWWWWWWWWWWWWWDK", "LWFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFDK",
        "LWFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFDK", "LWFFFFFFFKFFFFFFFFDK",
        "LWFFFFFFKKKFFFFFFFDK", "LWFFFFFKKKKKFFFFFFDK", "LWFFFFKKKKKKKFFFFFDK", "LWFFFKKKKKKKKKFFFFDK",
        "LWFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFDK",
        "LWFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFDK", "LDDDDDDDDDDDDDDDDDDK", "KKKKKKKKKKKKKKKKKKKK" };
    static const char *const DOWN125[] = {
        "LLLLLLLLLLLLLLLLLLLK", "LWWWWWWWWWWWWWWWWWDK", "LWFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFDK",
        "LWFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFDK",
        "LWFFFKKKKKKKKKFFFFDK", "LWFFFFKKKKKKKFFFFFDK", "LWFFFFFKKKKKFFFFFFDK", "LWFFFFFFKKKFFFFFFFDK",
        "LWFFFFFFFKFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFDK",
        "LWFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFDK", "LDDDDDDDDDDDDDDDDDDK", "KKKKKKKKKKKKKKKKKKKK" };
    static const char *const MIN150[] = {
        "WWWWWWWWWWWWWWWWWWWWWWWWK", "WLLLLLLLLLLLLLLLLLLLLLLDK", "WLFFFFFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFKKKKKKKKKKFFFFFFFFDK",
        "WLFFFKKKKKKKKKKFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK",
        "WDDDDDDDDDDDDDDDDDDDDDDDK", "KKKKKKKKKKKKKKKKKKKKKKKKK" };
    static const char *const MAX150[] = {
        "WWWWWWWWWWWWWWWWWWWWWWWWK", "WLLLLLLLLLLLLLLLLLLLLLLDK", "WLFFFFFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK",
        "WLFFFKKKKKKKKKKKKKKFFFFDK", "WLFFFKKKKKKKKKKKKKKFFFFDK", "WLFFFKFFFFFFFFFFFFKFFFFDK",
        "WLFFFKFFFFFFFFFFFFKFFFFDK", "WLFFFKFFFFFFFFFFFFKFFFFDK", "WLFFFKFFFFFFFFFFFFKFFFFDK",
        "WLFFFKFFFFFFFFFFFFKFFFFDK", "WLFFFKFFFFFFFFFFFFKFFFFDK", "WLFFFKFFFFFFFFFFFFKFFFFDK",
        "WLFFFKFFFFFFFFFFFFKFFFFDK", "WLFFFKFFFFFFFFFFFFKFFFFDK", "WLFFFKFFFFFFFFFFFFKFFFFDK",
        "WLFFFKKKKKKKKKKKKKKFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK",
        "WDDDDDDDDDDDDDDDDDDDDDDDK", "KKKKKKKKKKKKKKKKKKKKKKKKK" };
    static const char *const RESTORE150[] = {
        "WWWWWWWWWWWWWWWWWWWWWWWWK", "WLLLLLLLLLLLLLLLLLLLLLLDK", "WLFFFFFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFFKKKKKKKKKKFFFFFDK", "WLFFFFFFKKKKKKKKKKFFFFFDK", "WLFFFFFFKFFFFFFFFKFFFFFDK",
        "WLFFFFFFKFFFFFFFFKFFFFFDK", "WLFFFFFFKFFFFFFFFKFFFFFDK", "WLFFKKKKKKKKKKFFFKFFFFFDK",
        "WLFFKKKKKKKKKKFFFKFFFFFDK", "WLFFKFFFFFFFFKKKKKFFFFFDK", "WLFFKFFFFFFFFKFFFFFFFFFDK",
        "WLFFKFFFFFFFFKFFFFFFFFFDK", "WLFFKFFFFFFFFKFFFFFFFFFDK", "WLFFKFFFFFFFFKFFFFFFFFFDK",
        "WLFFKKKKKKKKKKFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK",
        "WDDDDDDDDDDDDDDDDDDDDDDDK", "KKKKKKKKKKKKKKKKKKKKKKKKK" };
    static const char *const CLOSE150[] = {
        "WWWWWWWWWWWWWWWWWWWWWWWWK", "WLLLLLLLLLLLLLLLLLLLLLLDK", "WLFFFFFFFFFFFFFFFFFFFFFDK",
        "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFKKFFFFFFFFFKKFFFFDK",
        "WLFFFFKKKFFFFFFFKKKFFFFDK", "WLFFFFFKKKFFFFFKKKFFFFFDK", "WLFFFFFFKKKFFFKKKFFFFFFDK",
        "WLFFFFFFFKKKFKKKFFFFFFFDK", "WLFFFFFFFFKKKKKFFFFFFFFDK", "WLFFFFFFFFFKKKFFFFFFFFFDK",
        "WLFFFFFFFFKKKKKFFFFFFFFDK", "WLFFFFFFFKKKFKKKFFFFFFFDK", "WLFFFFFFKKKFFFKKKFFFFFFDK",
        "WLFFFFFKKKFFFFFKKKFFFFFDK", "WLFFFFKKKFFFFFFFKKKFFFFDK", "WLFFFFKKFFFFFFFFFKKFFFFDK",
        "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK", "WLFFFFFFFFFFFFFFFFFFFFFDK",
        "WDDDDDDDDDDDDDDDDDDDDDDDK", "KKKKKKKKKKKKKKKKKKKKKKKKK" };
    static const char *const UP150[] = {
        "LLLLLLLLLLLLLLLLLLLLLLLK", "LWWWWWWWWWWWWWWWWWWWWWDK", "LWFFFFFFFFFFFFFFFFFFFFDK",
        "LWFFFFFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFFFFFDK",
        "LWFFFFFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFKFFFFFFFFFFDK",
        "LWFFFFFFFFKKKFFFFFFFFFDK", "LWFFFFFFFKKKKKFFFFFFFFDK", "LWFFFFFFKKKKKKKFFFFFFFDK",
        "LWFFFFFKKKKKKKKKFFFFFFDK", "LWFFFFKKKKKKKKKKKFFFFFDK", "LWFFFFFFFFFFFFFFFFFFFFDK",
        "LWFFFFFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFFFFFDK",
        "LWFFFFFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFFFFFDK",
        "LWFFFFFFFFFFFFFFFFFFFFDK", "LDDDDDDDDDDDDDDDDDDDDDDK", "KKKKKKKKKKKKKKKKKKKKKKKK" };
    static const char *const DOWN150[] = {
        "LLLLLLLLLLLLLLLLLLLLLLLK", "LWWWWWWWWWWWWWWWWWWWWWDK", "LWFFFFFFFFFFFFFFFFFFFFDK",
        "LWFFFFFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFFFFFDK",
        "LWFFFFFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFFFFFDK",
        "LWFFFFFFFFFFFFFFFFFFFFDK", "LWFFFFKKKKKKKKKKKFFFFFDK", "LWFFFFFKKKKKKKKKFFFFFFDK",
        "LWFFFFFFKKKKKKKFFFFFFFDK", "LWFFFFFFFKKKKKFFFFFFFFDK", "LWFFFFFFFFKKKFFFFFFFFFDK",
        "LWFFFFFFFFFKFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFFFFFDK",
        "LWFFFFFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFFFFFDK", "LWFFFFFFFFFFFFFFFFFFFFDK",
        "LWFFFFFFFFFFFFFFFFFFFFDK", "LDDDDDDDDDDDDDDDDDDDDDDK", "KKKKKKKKKKKKKKKKKKKKKKKK" };
    static const struct { int pct, w, h, sb; const char *const *min, *const *max, *const *restore, *const *close, *const *up, *const *down; } AT[] = {
        { 125, 21, 19, 20, MIN125, MAX125, RESTORE125, CLOSE125, UP125, DOWN125 },
        { 150, 25, 23, 24, MIN150, MAX150, RESTORE150, CLOSE150, UP150, DOWN150 } };
    struct utheme t;
    load("classic-95", &t);
    utheme_set(&t);
    for (int i = 0; i < 2; i++) {
        scale(AT[i].pct);
        utest_checkf(ustyle_metric(USTYLE_M_CAPTION_W, 0) == AT[i].w && ustyle_metric(USTYLE_M_CAPTION_H, 0) == AT[i].h &&
                     ustyle_metric(USTYLE_M_SCROLLBAR, 0) == AT[i].sb && ustyle_metric(USTYLE_M_FRAME, 0) == 4 &&
                     ustyle_metric(USTYLE_M_CAPTION_GAP, 0) == 2, "...where a title button is %d x %d and a frame still 4",
                     ustyle_metric(USTYLE_M_CAPTION_W, 0), ustyle_metric(USTYLE_M_CAPTION_H, 0));
        utest_checkf(utheme_titlebar_h() == (i ? 27 : 23), "...the title bar as tall as the real one (%d)", utheme_titlebar_h());
        // A bar taller than its scale's, for its text: the next drawing's buttons.
        static const int BAR[2][3] = { { 23, 26, 27 }, { 27, 29, 36 } }, WANT[2][3] = { { 21, 21, 25 }, { 25, 25, 33 } };
        for (int k = 0; k < 3; k++) {
            struct uui_caption c;
            uui_caption_layout(UTHEME_CAPTION_PARTS, BAR[i][k], &c);
            utest_checkf(c.w == WANT[i][k] && ustyle_metric(USTYLE_M_CAPTION_W, 0) == AT[i].w,
                         "...a %d px bar's buttons are %d wide (%d), and the scale is put back", BAR[i][k], WANT[i][k], c.w);
        }
        struct utheme over = t;
        utheme_titlebar(&over, "blue");
        utest_checkf(utheme_titlebar_h_of(&over) == ugfx_char_h() + ugfx_px(16), "...and another look put on it has its own height (%d)",
                     utheme_titlebar_h_of(&over));
        part("...minimize", USTYLE_CAPTION_MIN, 0, AT[i].w, AT[i].h, AT[i].min);
        part("...maximize", USTYLE_CAPTION_MAX, 0, AT[i].w, AT[i].h, AT[i].max);
        part("...restore", USTYLE_CAPTION_RESTORE, 0, AT[i].w, AT[i].h, AT[i].restore);
        part("...close", USTYLE_CAPTION_CLOSE, 0, AT[i].w, AT[i].h, AT[i].close);
        part("...the arrow up", USTYLE_SCROLL_UP, 0, AT[i].sb, AT[i].sb, AT[i].up);
        part("...the arrow down", USTYLE_SCROLL_DOWN, 0, AT[i].sb, AT[i].sb, AT[i].down);
        int x, y, m = ustyle_metric(USTYLE_M_CHECKBOX, 0), d = ustyle_metric(USTYLE_M_RADIO, 0);
        const struct ustyle_face *f = ustyle_face(USTYLE_CHECKBOX, USTYLE_CHECKED);
        ground();
        if (f) ustyle_draw(&g_s, f, 10, 10, m, m, 0);
        int left = at(12, 10 + m / 2 + 1) == 0xFFFFFF, ink = 0;
        for (y = 2; y < m - 2; y++) for (x = 2; x < m - 2; x++) ink += at(10 + x, 10 + y) == 0;
        utest_checkf(left && ink * 100 / ((m - 4) * (m - 4)) >= 20, "...a tick that fills its %d px box as it does at 100 %% (%d dots)", m, ink);
        f = ustyle_face(USTYLE_RADIO, USTYLE_CHECKED);
        ground();
        if (f) ustyle_draw(&g_s, f, 10, 10, d, d, UTHEME_WHITE);
        int holes = 0;
        for (y = 0; y < d; y++) {      // no dot of the ground inside the ring
            int a = 0, b = d - 1;
            while (a < d && at(10 + a, 10 + y) == BG) a++;
            while (b >= 0 && at(10 + b, 10 + y) == BG) b--;
            for (x = a; x <= b; x++) holes += at(10 + x, 10 + y) == BG;
            holes += a + b != d - 1;   // and as far in on the right as on the left
        }
        utest_checkf(holes == 0 && at(10 + d / 2, 10) == 0x808080 && at(10 + d / 2, 10 + d - 1) == 0xFFFFFF && at(10 + d / 2, 10 + d / 2) == 0,
                     "...a round radio button of %d px, whole, with its dot (%d)", d, holes);
    }
    // A theme that draws a mark for 100 % alone: it grows with everything else.
    static const int PCT[] = { 125, 150, 175, 200 }, WIDE[] = { 11, 14, 16, 18 };
    theme("plain", "[metrics]\nframe=4\nframe_fixed=4\nframe_fixed@200=4\narrow=10\narrow@150=20\n"
          "[glyphs]\nbox=xxxxxxxxx/x.......x/x.......x/x.......x/x.......x/x.......x/x.......x/x.......x/xxxxxxxxx\n"
          "[parts]\ncaption.maximize=fill FFFFFF + glyph box 000000\n", &t);
    for (int i = 0; i < 4; i++) {
        int x, y, w, h;
        scale(PCT[i]);
        black(USTYLE_CAPTION_MAX, 0, 40, 40, &x, &y, &w, &h);
        utest_checkf(w == WIDE[i] && h == WIDE[i] && x == (40 - w) / 2 && y == (40 - h) / 2,
                     "...a mark drawn once is %d x %d there, in the middle", w, h);
    }
    scale(175);
    utest_checkf(ustyle_metric(USTYLE_M_FRAME, 0) == 7 && ustyle_metric(USTYLE_M_FRAME_FIXED, 0) == 4 && ustyle_metric(USTYLE_M_ARROW, 0) == 23,
                 "a size grows with the scale, between the ones given and from the last (%d %d %d)",
                 ustyle_metric(USTYLE_M_FRAME, 0), ustyle_metric(USTYLE_M_FRAME_FIXED, 0), ustyle_metric(USTYLE_M_ARROW, 0));
    scale(125);
    utest_checkf(ustyle_metric(USTYLE_M_ARROW, 0) == 15, "...half way between two at 125 %% (%d)", ustyle_metric(USTYLE_M_ARROW, 0));
    utest_check(theme("odd", "[metrics]\nframe@150=6\n[glyphs]\ng@130=x\n@125=x\ng@=x\n", &t) == 4,
                "a scale there is not, a mark with no name and a size with no 100 % are refused");
    scale(100);
}

static const char *const HEAD = "Name=T\n[frame]\ncaption_buttons=parts\n";

static int theme(const char *stem, const char *body, struct utheme *t) {
    char path[96], text[2048];
    snprintf(path, sizeof path, "/etc/themes/%s.theme", stem);
    snprintf(text, sizeof text, "%s%s", HEAD, body);
    if (!uitest_file(path, text)) return -1;
    int bad = load(stem, t);
    utheme_set(t);
    return bad;
}

static void broken_files(void) {
    struct utheme t;
    int bad = theme("bad", "[metrics]\nframe=400\ncheckbox=20\n[glyphs]\ng=xx/xx\nempty=../..\n[parts]\n"
                    "button=fill 112233 + bevle 1 2\nfield=fill nothere\nradio=as radio\nscroll.thumb=fill 445566 777\n"
                    "scroll.up=glyph nothere 000000\nfocus=inset 99 dots 000000\ncheckbox=fill 778899\n", &t);
    utest_checkf(bad == 8, "each line that is wrong is counted: a size, an empty glyph and six parts (%d)", bad);
    utest_check(!ustyle_face(USTYLE_BUTTON, 0) && !ustyle_face(USTYLE_FIELD, 0) && !ustyle_face(USTYLE_RADIO, 0) &&
                !ustyle_face(USTYLE_SCROLL_THUMB, 0) && !ustyle_face(USTYLE_FOCUS, 0), "...its part is the widget's own again");
    utest_check(ustyle_face(USTYLE_CHECKBOX, 0) && ustyle_metric(USTYLE_M_CHECKBOX, 5) == 20 &&
                ustyle_metric(USTYLE_M_FRAME, 7) == 7, "...and the good lines beside it stand");
    utest_check(ustyle_face(USTYLE_CHECKBOX, UUI_STATE_HOVER) != 0,
                "a state the file leaves out is drawn as the nearest it gives");
    theme("half", "[parts]\ncheckbox=fill FFFFFF\nradio=fill FFFFFF\n", &t);
    utest_check(ustyle_face(USTYLE_CHECKBOX, 0) && !ustyle_face(USTYLE_CHECKBOX, USTYLE_CHECKED) &&
                !ustyle_face(USTYLE_RADIO, USTYLE_CHECKED | UUI_STATE_HOVER), "...but a ticked box is never drawn as an unticked one");
}

// A `w` x `h` picture whose dot (x, y) is (x, y, 7), as the QOI file `path`.
static void picture(const char *path, int w, int h, int say_w) {
    uitest_file(path, "");
    FILE *f = fopen(path, "wb");
    if (!f) return;
    unsigned char head[14] = { 'q', 'o', 'i', 'f', (unsigned char)(say_w >> 24), (unsigned char)(say_w >> 16),
                               (unsigned char)(say_w >> 8), (unsigned char)say_w, 0, 0, 0, (unsigned char)h, 3, 0 };
    fwrite(head, 1, sizeof head, f);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            unsigned char p[4] = { 0xFE, (unsigned char)x, (unsigned char)y, 7 };
            fwrite(p, 1, 4, f);
        }
    fwrite("\0\0\0\0\0\0\0\1", 1, 8, f);
    fclose(f);
}

static void pictures(void) {
    struct utheme t;
    picture("/etc/themes/pic/b.qoi", 8, 6, 8);
    utest_check(theme("pic", "[parts]\nbutton=image b.qoi 2 1 3 2\n", &t) == 0, "a part may be a picture");
    ground();
    const struct ustyle_face *f = ustyle_face(USTYLE_BUTTON, 0);
    utest_check(f != 0, "...found in the folder named as the theme is");
    if (f) ustyle_draw(&g_s, f, 10, 10, 40, 30, 0);
    utest_check(at(10, 10) == 0x000007 && at(11, 10) == 0x010007 && at(49, 39) == 0x070507 && at(47, 38) == 0x050407,
                "its borders are kept, dot for dot");
    utest_check(at(12, 20) >> 16 == 2 && at(46, 20) >> 16 == 4 && (at(30, 11) >> 8 & 255) == 1 && (at(30, 37) >> 8 & 255) == 3,
                "...and only what is between them is stretched");
    ground();
    ugfx_set_clip_rect(&g_s, 20, 15, 5, 5);
    if (f) ustyle_draw(&g_s, f, 10, 10, 40, 30, 0);
    ugfx_clear_clip_rect(&g_s);
    utest_check(at(19, 17) == BG && at(25, 17) == BG && at(22, 14) == BG && at(22, 20) == BG && at(22, 17) != BG, "a clip holds it");

    theme("gone", "[parts]\nbutton=image none.qoi 1 1 1 1\n", &t);
    utest_check(!ustyle_face(USTYLE_BUTTON, 0), "a picture that is not there: the button draws itself");
    picture("/etc/themes/huge/b.qoi", 4, 4, 1 << 20);
    theme("huge", "[parts]\nbutton=image b.qoi 1 1 1 1\n", &t);
    utest_check(!ustyle_face(USTYLE_BUTTON, 0), "...nor one that says it is a million wide");
    picture("/etc/themes/thin/b.qoi", 4, 4, 4);
    theme("thin", "[parts]\nbutton=image b.qoi 2 1 2 1\n", &t);
    utest_check(!ustyle_face(USTYLE_BUTTON, 0), "...nor one its borders use up");
    utest_check(theme("path", "[parts]\nbutton=image ../pic/b.qoi 1 1 1 1\nfield=image .b.qoi 1 1 1 1\n", &t) == 2,
                "a picture is a file's name, never a path");
    char many[1024] = "[parts]\nfield=nudge 1\nbutton=as field";
    for (int i = 0; i < 70; i++) strcat(many, " + as field");
    strcat(many, "\n");
    utest_check(theme("many", many, &t) == 1 && !ustyle_face(USTYLE_BUTTON, 0) && ustyle_face(USTYLE_FIELD, 0),
                "a line that leads to too many others is not read for ever");
}

static void saved(void) {
    struct utheme t, u;
    struct utheme_bundle b;
    memset(&b, 0, sizeof b);
    load("classic-95", &t);
    utest_check(utheme_save("/etc/themes/copy.theme", &t, &b, "x") && load("copy", &u) == 0, "a theme with parts saves and reads");
    utest_check(t.style && u.style == t.style && u.title_bold && u.caption_style == UTHEME_CAPTION_PARTS && u.titlebar_pad == 5,
                "...as the same style, its frame and its font's weight with it");
    char face[32] = "";
    int px = 0;
    uitest_setting("desktop.theme", "copy");
    utest_check(utheme_font(face, sizeof face, &px) && !strcmp(face, "wine-sans") && px == 16, "...and the font it names");
    uitest_setting("desktop.theme_font", "off");
    utest_check(!utheme_font(face, sizeof face, &px), "which the person can turn off");
    uitest_setting("desktop.theme_font", 0);
    theme("evil", "[font]\nface=../../x\nsize=13\n", &t);
    uitest_setting("desktop.theme", "evil");
    utest_check(!utheme_font(face, sizeof face, &px), "...and a path is no font");
    load("pic", &t);
    utest_check(utheme_save("/etc/themes/pic2.theme", &t, &b, "x") && load("pic2", &u) == 0, "one with pictures saves too");
    utheme_set(&u);
    utest_check(ustyle_face(USTYLE_BUTTON, 0) != 0, "...and still finds them, under another name");
    // From a folder that is no theme folder, as an import is.
    picture("/tmp/got/brass/b.qoi", 8, 6, 8);
    uitest_file("/tmp/got/brass.theme", "Name=Brass\n[parts]\nbutton=image b.qoi 1 1 1 1\nfield=image gone.qoi 1 1 1 1\n");
    int lost = 0;
    utest_check(utheme_load_path("/tmp/got/brass.theme", &t, &b, 0) && utheme_import("brassy", &t, &b, &lost) && lost == 1 &&
                load("brassy", &u) == 0, "an imported theme brings its pictures, and says which it could not");
    utheme_set(&u);
    utest_check(ustyle_face(USTYLE_BUTTON, 0) && !ustyle_face(USTYLE_FIELD, 0), "...found again from where it now is");
}

static void left_alone(void) {
    static const char *const OLD[] = { "light", "dark", "paper", "high-contrast" };
    int none = 1;
    struct utheme t;
    for (int i = 0; i < 4; i++) none &= load(OLD[i], &t) == 0 && !t.style;
    utest_check(none, "a theme without parts has no style at all");
    load("light", &t);
    utheme_set(&t);
    utest_check(!ustyle_face(USTYLE_BUTTON, 0) && ustyle_metric(USTYLE_M_FRAME, 1) == 1 && utheme_frame_w(1) == 1,
                "...and every widget its own look and sizes");
}

static void given_back(void) {
    uitest_kernel_setting("desktop.corners", "round", SETTING_ABI_TYPE_STRING, 0, 0);
    uitest_kernel_setting("desktop.taskbar.theme", "dark", SETTING_ABI_TYPE_STRING, 0, 0);
    uitest_kernel_setting("desktop.wallpaper.type", "picture", SETTING_ABI_TYPE_STRING, 0, 0);
    uitest_kernel_setting("desktop.background_colour", "plum", SETTING_ABI_TYPE_STRING, 0, 0);
    uitest_kernel_setting("desktop.transparency", "on", SETTING_ABI_TYPE_STRING, 0, 0);
    uitest_kernel_setting("desktop.shadows", "on", SETTING_ABI_TYPE_STRING, 0, 0);
    uitest_setting_requires("desktop.background_colour", "desktop.wallpaper.type", "colour");
    char v[SETTING_ABI_VALUE_MAX] = "", w[SETTING_ABI_VALUE_MAX] = "";
    utheme_apply("classic-95");
    utheme_apply("light");
    usetting_get("desktop.wallpaper.type", v, sizeof v);
    usetting_get("desktop.background_colour", w, sizeof w);
    utest_check_detail(!strcmp(v, "picture") && !strcmp(w, "plum"),
                       "a theme left gives back a setting that needs another one, too", w);
    utheme_apply("classic-95");
    usetting_get("desktop.shadows", v, sizeof v);
    utest_check(!strcmp(v, "off"), "a theme applied sets what it carries");
    uitest_setting("desktop.wallpaper.type", "picture");     // a wallpaper picked since: the colour cannot go back yet
    utheme_apply("light");
    uitest_setting("desktop.wallpaper.type", "colour");
    utheme_apply("light");
    usetting_get("desktop.background_colour", w, sizeof w);
    utest_check_detail(!strcmp(w, "plum"), "...what could not be given back is, by the next theme", w);
    uitest_setting("desktop.wallpaper.type", "picture");
    utheme_apply("classic-95");
    uitest_setting("desktop.background_colour", "forest");   // the person's own pick, since
    utheme_apply("high-contrast");                           // carries shadows and transparency too
    usetting_get("desktop.wallpaper.type", v, sizeof v);
    usetting_get("desktop.background_colour", w, sizeof w);
    utest_check(!strcmp(v, "picture") && !strcmp(w, "forest"),
                "...and left, gives back what it changed, but not what the person changed after it");
    utheme_apply("dark");
    usetting_get("desktop.shadows", v, sizeof v);
    usetting_get("desktop.transparency", w, sizeof w);
    utest_check(!strcmp(v, "on") && !strcmp(w, "on"), "...through a second theme that set the same");
}

static int greys(struct ttf_font *f, int cp, int px, struct ttf_scratch *sc, int *ink) {
    static uint8_t cov[64 * 64];
    memset(cov, 0, sizeof cov);
    int grey = 0;
    ttf_render_glyph(f, ttf_glyph_index(f, (uint32_t)cp), px, cov, 64, 64, 2, 48, sc);
    for (int i = 0; i < 64 * 64; i++) { grey += cov[i] && cov[i] != 255; *ink += cov[i] == 255; }
    return grey;
}

static void pixel_font(void) {
    static const struct { const char *path; int px; } F[] = { { "/usr/share/fonts/wine-sans.ttf", 13 },
        { "/usr/share/fonts/strikes/wine-sans-16.ttf", 16 }, { "/usr/share/fonts/strikes/wine-sans-20.ttf", 20 } };
    struct ttf_scratch *sc = malloc(sizeof *sc);
    int grey = 0, ink = 0, sizes = 1, twice = 0, tink = 0;
    for (int i = 0; sc && i < 3; i++) {
        uint8_t *b = 0;
        size_t n = 0;
        struct ttf_font f;
        if (ufile_slurp(F[i].path, 0, &b, &n) != UFILE_OK || !ttf_open(&f, b, (uint32_t)n)) { sizes = 0; continue; }
        sizes &= f.strike == F[i].px && ttf_advance_px(&f, ttf_glyph_index(&f, 'W'), F[i].px + 1) ==
                                        ttf_advance_px(&f, ttf_glyph_index(&f, 'W'), F[i].px);
        for (int cp = 33; cp < 256; cp++) if (cp < 127 || cp > 160) grey += greys(&f, cp, F[i].px, sc, &ink);
        for (int cp = 33; cp < 127; cp++) twice += greys(&f, cp, 2 * F[i].px, sc, &tink);
        free(b);
    }
    utest_check(sizes, "the pixel font's three files say their size, and are drawn at it");
    utest_checkf(ink > 5000 && grey == 0, "...every letter in whole dots (%d inked, %d grey)", ink, grey);
    utest_checkf(tink > 5000 && twice == 0, "...and at twice the size (%d inked, %d grey)", tink, twice);
    // Which file a size is drawn from: never one whose dots are doubled.
    static const struct { int px, strike; const char *stem; } W[] = { { 13, 13, "" }, { 16, 16, "strikes/wine-sans-16" },
        { 18, 20, "strikes/wine-sans-20" }, { 20, 20, "strikes/wine-sans-20" }, { 22, 20, "strikes/wine-sans-20" },
        { 25, 0, UFONT_SMOOTH }, { 26, 0, UFONT_SMOOTH }, { 32, 0, UFONT_SMOOTH }, { 48, 0, UFONT_SMOOTH } };
    for (int i = 0; i < (int)(sizeof W / sizeof W[0]); i++) {
        char stem[64] = "";
        int s = ufont_strike("wine-sans", 13, W[i].px, stem, sizeof stem);
        utest_checkf(s == W[i].strike && !strcmp(stem, W[i].stem), "%d px is drawn from `%s` (got %d `%s`)",
                     W[i].px, W[i].stem[0] ? W[i].stem : "wine-sans", s, stem);
    }
    uint8_t *b = 0;
    size_t n = 0;
    struct ttf_font f;
    utest_check(ufile_slurp("/usr/share/fonts/liberation-sans.ttf", 0, &b, &n) == UFILE_OK && ttf_open(&f, b, (uint32_t)n) &&
                !f.strike && !f.no_hint, "an ordinary face is hinted and smoothed as ever");
    free(b);
    free(sc);
}

// AN INACTIVE ICON IS TOLD FROM A LIVE ONE BY BRIGHTNESS, in every theme: on a thin
// arrow the hue alone was not enough. And it can still be seen on the bar.
static void icon_off(void) {
    static const char *const THEMES[] = { "light", "dark", "paper", "high-contrast", "classic-95" };
    for (size_t i = 0; i < sizeof THEMES / sizeof THEMES[0]; i++) {
        struct utheme t;
        load(THEMES[i], &t);
        utheme_set(&t);
        int ground = ugfx_luminance(UTHEME_PANEL_BG), off = ugfx_luminance(uui_icon_off(UTHEME_TEXT));
        int nav = ugfx_luminance(utheme_action(UTHEME_ACT_NAV));
        int seen = off > ground ? off - ground : ground - off, live = nav > ground ? nav - ground : ground - nav;
        utest_checkf(seen >= 25 && live >= seen + 40, "%s: an inactive icon is fainter than Back's blue, and there (%d and %d from the bar)",
                     THEMES[i], seen, live);
    }
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("ustyle", "how a theme draws the parts");
    classic95();
    classic95_lists();
    classic95_controls();
    icon_off();
    classic95_strip();
    classic95_rows();
    following();
    scaled();
    broken_files();
    pictures();
    saved();
    left_alone();
    given_back();
    pixel_font();
    return utest_end();
}
