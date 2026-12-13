// uui_helptip -- a setting's ? and its bubble -- through the real router, a button under where the bubble
// hangs: a click on the ? opens it under the ?, a press on the bubble reaches nothing beneath it, a press
// anywhere else takes it down and is taken with it (the button hears neither), Esc takes it down, and a
// press on the ? whose bubble is up does not open it again. On the host (tools/lib/uitest/), where no
// popup provider is installed, so the bubble is drawn in the window and its rect comes from that.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include "uitest.h"
#include "ui/uui_button.h"
#include "ui/uui_helptip.h"

#define QX 40
#define QY 20
#define BUTTON_ID 7
#define HELP_ID 9

static void oki(const char *name, int got, int want) {
    char d[64];
    snprintf(d, sizeof d, "got %d, want %d", got, want);
    utest_check_detail(got == want, name, d);
}

static struct uui_helptip h;

// The owner's ?: a press and a release over it, as Retro Launcher's panel drives them.
static void click_q(int key) {
    int d = uui_helptip_size();
    uui_helptip_press(&h, key);
    uui_helptip_release(&h, key, QX, QY, d, d, "Memory manager", "How the program gets memory past the first "
                        "640 KB. EMM386 also gives EMS; HIMEM only gives plain extended memory.");
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("helptip", "a setting's ? and its bubble");
    uui_helptip_init(&h);
    // A button under where the bubble hangs, and one far from it.
    struct uui_button under, far;
    uui_button_init(&under, QX, QY + 40, 200, 30, "Under", UUI_COLOR_UNSET, UUI_COLOR_UNSET, BUTTON_ID);
    uui_button_init(&far, 500, 400, 90, 30, "Far", UUI_COLOR_UNSET, UUI_COLOR_UNSET, BUTTON_ID + 1);
    struct uui_item items[] = {
        { .ops = &uui_button_ops, .widget = &under, .id = BUTTON_ID, .name = "under" },
        { .ops = &uui_button_ops, .widget = &far, .id = BUTTON_ID + 1, .name = "far" },
        { .ops = &uui_helptip_ops, .widget = &h, .id = HELP_ID, .name = "helptip" },
    };
    struct uitest_win win;
    uitest_window(&win, items, 3, 0, 640, 480);

    oki("closed, it reports no rect", h.key, -1);
    click_q(3);
    uitest_frame(&win);
    int bx, by, bw, bh;
    uitest_rect(&win, "helptip", &bx, &by, &bw, &bh);
    oki("a click on ? 3 opens its bubble", h.key, 3);
    utest_check_detail(bx == QX && by > QY + uui_helptip_size() - 1 && bw > 100 && bh > ugfx_char_h() * 2,
                       "...under the ?, its left edge at the ?'s, big enough for a title and the text", "");
    utest_check_detail(by < QY + 40 + 15 && by + bh > QY + 40 + 15, "...covering the button below", "");

    oki("a press on the bubble over the button is the bubble's", uitest_click_at(&win, QX + 20, QY + 55), HELP_ID);
    oki("...and the bubble is still up", h.key, 3);
    oki("a press elsewhere is the bubble's too: the far button does not hear it", uitest_click(&win, "far"), HELP_ID);
    oki("...and the bubble is down", h.key, -1);
    oki("closed again, the far button works", uitest_click(&win, "far"), BUTTON_ID + 1);

    click_q(3);
    int took = uitest_key(&win, 27, 0);
    oki("Esc takes an open bubble down", took * 10 + (h.key < 0), 11);
    oki("...and with none up Esc is not its", uitest_key(&win, 27, 0), 0);

    click_q(5);
    uitest_frame(&win);
    // Its ? pressed again while up: the router offers the press to the overlay first (it closes), and the
    // owner's own press handler does not run -- as if it did, uui_helptip_press() must not reopen it either.
    uitest_click_at(&win, QX + 2, QY + 2);
    oki("a press on the ? whose bubble is up takes it down", h.key, -1);
    click_q(5);
    oki("...and the next click opens it again", h.key, 5);
    uui_helptip_press(&h, 5);
    uui_helptip_release(&h, 5, QX, QY, 10, 10, "x", "y");
    oki("the owner's own press on the open ? closes it and its release does not reopen it", h.key, -1);
    uui_helptip_press(&h, 2);
    uui_helptip_release(&h, -1, 0, 0, 0, 0, 0, 0);
    oki("a press on a ? released off it opens nothing", h.key, -1);

    uitest_window_free(&win);
    return uitest_end();
}
