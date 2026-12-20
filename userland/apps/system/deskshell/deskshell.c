// THE DESKTOP SHELL: /bin/wm/system/deskshell, the Start menu in a process of
// its own (docs/design/deskshell-design.md). Run by toywm from sign-in
// (wm_shell.c), which says when Start opens and when it is over, and puts its
// window where it goes; this lays the menu out and draws it.
//
// ONE WINDOW, opened at start and hidden between openings: what an opening
// waits for is a frame, not a window.
//
// A PLAIN CARD FOR NOW, reached only with `gui shell open`: the menu itself
// moves here in the design's next step.
#include "ui/uapp.h"
#include "ui/utheme.h"
#include "ui/uui_popup.h"
#include "win_proto.h"
#include <stdio.h>
#include <string.h>

static struct uapp_window *g_win;
static uint32_t g_serial;      // the opening being shown, 0 for none
static char g_typed[32];

static void card_size(int *w, int *h) {
    *w = ugfx_char_h() * 24;
    *h = ugfx_char_h() * 16;
}

static void on_draw(struct uapp_window *win, struct uapp_draw *d) {
    int w = uapp_window_width(win), h = uapp_window_height(win), pad = ugfx_char_h();
    ugfx_fill_rect(d->surface, 0, 0, w, h, uui_popup_bg());
    ugfx_draw_string_clipped(d->surface, pad, pad, w - 2 * pad, "Start", UTHEME_TEXT, uui_popup_bg());
    ugfx_draw_string_clipped(d->surface, pad, 3 * pad, w - 2 * pad, g_typed, UTHEME_TEXT, uui_popup_bg());
}

static void on_key(struct uapp_window *win, int key, unsigned mods) {
    (void)mods;
    if (key == 0x1B) { uapp_shell_start_done(g_serial); return; }
    size_t n = strlen(g_typed);
    if (key < ' ' || key > '~' || n + 1 >= sizeof g_typed) return;
    g_typed[n] = (char)key;
    g_typed[n + 1] = '\0';
    fprintf(stderr, "deskshell: typed '%s'\n", g_typed);
    uapp_window_redraw(win);
}

static int on_event(struct uapp *a, const struct win_event *ev) {
    (void)a;
    if (ev->type != WIN_EV_SHELL_START || !g_win) return 0;
    if (!ev->a) { g_serial = 0; return 0; }
    g_serial = (uint32_t)ev->b;
    g_typed[0] = '\0';
    int w, h;
    card_size(&w, &h);
    if (w != uapp_window_width(g_win) || h != uapp_window_height(g_win)) uapp_window_resize(g_win, w, h);
    uapp_shell_start_ready(g_win, g_serial);
    return 0;
}

static void on_start(struct uapp *a) {
    int w, h;
    card_size(&w, &h);
    g_win = uapp_window_open(a, &(struct uapp_window_desc){
        .title = "Start", .w = w, .h = h, .shell = 1,
        .on_draw = on_draw, .on_key = on_key,
    });
    if (!g_win) { fprintf(stderr, "deskshell: no window for Start\n"); uapp_quit(a, 1); }
}

int main(void) {
    return uapp_run(&(struct uapp_desc){
        .title = "Desktop shell",
        .flags = UAPP_NO_TOPLEVEL,
        .on_start = on_start,
        .on_event = on_event,
    });
}
