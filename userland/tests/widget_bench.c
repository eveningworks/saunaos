// A BENCHMARK, not a test: what the common controls cost to draw, in the
// theme a person has or in the one a file holds -- 200 of each into a
// buffer, the best of 40 rounds, in ns each. Not in the gate: a timing
// varies with the machine. Run it on the slowest one there is.
//
//     /tests/widget_bench [FILE.theme]
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "rt/sys.h"
#include "ui/utheme.h"
#include "ui/utheme_file.h"
#include "ui/uui_button.h"
#include "ui/uui_checkbox.h"
#include "ui/uui_scrollbar.h"
#include "ui/uui_textbox.h"

#define say(...) fprintf(stderr, __VA_ARGS__)
enum { W = 1280, H = 720, EACH = 200, ROUNDS = 40 };

static struct uui_button g_button;
static struct uui_checkbox g_check;
static struct uui_textbox g_field;

static void at(int i, int *x, int *y) { *x = 10 + i % 7 * 150; *y = 10 + i % 11 * 40; }

static void button(struct ugfx_surface *s, int i) {
    at(i, &g_button.x, &g_button.y);
    uui_button_draw_one(s, &g_button);
}
static void check(struct ugfx_surface *s, int i) {
    at(i, &g_check.x, &g_check.y);
    uui_checkbox_draw(s, &g_check);
}
static void field(struct ugfx_surface *s, int i) {
    at(i, &g_field.x, &g_field.y);
    uui_textbox_draw(s, &g_field);
}
static void bar(struct ugfx_surface *s, int i) {
    int x, y;
    at(i, &x, &y);
    uui_scrollbar_draw(s, x, 10, 16, 600, 100, 20, i % 60, UUI_COLOR_UNSET, UUI_COLOR_UNSET, 0);
}

int main(int argc, char **argv) {
    static struct utheme t;
    ugfx_font_init();
    utheme_settings_reload();
    if (argc > 1) {
        if (!utheme_load_path(argv[1], &t, 0, 0)) { say("widget_bench: cannot read %s\n", argv[1]); return 1; }
        utheme_set(&t);
    }
    struct ugfx_surface s = { .pixels = calloc((size_t)W * H, 4), .w = W, .h = H };
    if (!s.pixels) return 1;
    uui_button_init(&g_button, 0, 0, 100, 28, "Apply", UUI_COLOR_UNSET, UUI_COLOR_UNSET, 1);
    uui_checkbox_init(&g_check, 0, 0, 0, "Show hidden files", UUI_COLOR_UNSET, UUI_COLOR_UNSET);
    g_check.checked = 1;
    uui_textbox_init(&g_field, "/usr/share/themes");
    g_field.w = 140;
    g_field.h = 28;

    static const struct { const char *name; void (*draw)(struct ugfx_surface *, int); } WHAT[] = {
        { "button", button }, { "checkbox", check }, { "field", field }, { "scrollbar", bar },
    };
    say("widget_bench: %s:", utheme_current()->name);
    for (unsigned k = 0; k < sizeof WHAT / sizeof WHAT[0]; k++) {
        unsigned long long best = ~0ull;
        for (int r = 0; r < ROUNDS; r++) {
            unsigned long long t0 = sys_monotonic_ns();
            for (int i = 0; i < EACH; i++) WHAT[k].draw(&s, i);
            unsigned long long dt = sys_monotonic_ns() - t0;
            if (dt < best) best = dt;
        }
        say(" %s %llu ns", WHAT[k].name, best / EACH);
    }
    say("\n");
    free(s.pixels);
    return 0;
}
