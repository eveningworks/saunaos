// uui_fpsmeter (the DOS window's frame-rate readout): pictures counted a second from the two last
// half seconds, a program that stops showing pictures read as 0 and its stall as the slowest frame,
// the graph's samples capped at its length, and the pill drawn inside the size it reports.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include <string.h>
#include "uitest.h"
#include "ui/uui_fpsmeter.h"

#define MS 1000000ull

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("fpsmeter", "the frame-rate readout");
    struct uui_fpsmeter m;
    uui_fpsmeter_init(&m);
    uint64_t t = 1000 * MS;
    uui_fpsmeter_tick(&m, t);

    // DOOM's pace: 35 pictures a second, evenly, for two seconds.
    for (int i = 0; i < 70; i++) uui_fpsmeter_frame(&m, t + (uint64_t)i * 1000 * MS / 35);
    t += 2000 * MS;
    uui_fpsmeter_tick(&m, t);
    uitest_check_int("35 pictures a second read as 35 FPS", m.fps >= 34 && m.fps <= 36, 1);
    uitest_check_int("an even pace's slowest frame is its own, about 28.6 ms",
                     m.slow_us >= 28000 && m.slow_us <= 29000, 1);
    int at = m.count;

    // A stall: a tenth of a second between two pictures, the rest at pace.
    uint64_t s = t;
    for (int i = 0; i < 10; i++) uui_fpsmeter_frame(&m, s + (uint64_t)i * 28 * MS);
    uui_fpsmeter_frame(&m, s + 9 * 28 * MS + 100 * MS);
    uui_fpsmeter_tick(&m, s + 500 * MS);
    uitest_check_int("a 100 ms stall is the slowest frame", m.slow_us >= 99000 && m.slow_us <= 101000, 1);
    uitest_check_int("every half second is a sample", m.count >= at + 1, 1);

    // The program stops showing pictures: a second later the reading is 0.
    t = s + 500 * MS;
    uui_fpsmeter_tick(&m, t + 1100 * MS);
    uitest_check_int("no pictures for a second read as 0 FPS", m.fps, 0);
    uitest_check_int("...and the wait is the slowest frame", m.slow_us >= 1000000, 1);
    int next = uui_fpsmeter_next_ms(&m, t + 1100 * MS);
    uitest_check_int("the next wake is within half a second", next >= 0 && next <= UUI_FPS_SLOT_MS, 1);

    // Minutes asleep: the graph holds its own length, no more.
    uui_fpsmeter_tick(&m, t + 300000 * MS);
    uitest_check_int("the graph keeps its length", m.count, UUI_FPS_SLOTS);

    // Drawn: inside its reported size, and the pill darkens the picture under it.
    for (int i = 0; i < 60; i++) uui_fpsmeter_frame(&m, t + 300000 * MS + (uint64_t)i * 1000 * MS / 30);
    uui_fpsmeter_tick(&m, t + 302000 * MS);
    uui_fpsmeter_set_caption(&m, "speed 100%");
    int w, h, w0, h0;
    uui_fpsmeter_size(&m, &w, &h);
    struct uui_fpsmeter bare;
    uui_fpsmeter_init(&bare);
    uui_fpsmeter_size(&bare, &w0, &h0);
    uitest_check_int("a longer caption widens it, never narrows it", w >= w0, 1);
    uitest_check_int("its height is from the font: two lines and a two-line graph", h >= 4 * ugfx_char_h(), 1);

    struct uitest_win win;
    uitest_window(&win, 0, 0, 0, 400, 300);
    struct ugfx_surface *sf = &win.surface;
    for (int i = 0; i < 400 * 300; i++) win.pixels[i] = ugfx_rgb(200, 200, 200);
    uui_fpsmeter_draw(sf, &m, 20, 30);
    int outside = 0, darker = 0, light = 0;
    for (int y = 0; y < 300; y++)
        for (int x = 0; x < 400; x++) {
            uint32_t v = win.pixels[y * 400 + x] & 0xFFFFFF;
            int in = x >= 20 && x < 20 + w && y >= 30 && y < 30 + h;
            if (!in && v != (ugfx_rgb(200, 200, 200) & 0xFFFFFF)) outside++;
            if (in && ((v >> 8) & 0xFF) < 120) darker++;
            if (in && y >= 30 + h / 2 && ((v >> 8) & 0xFF) > 200) light++;
        }
    uitest_check_int("nothing drawn outside its size", outside, 0);
    uitest_check_int("the glass darkens most of its box", darker * 2 > w * h, 1);
    uitest_check_int("the graph's line is drawn in its lower half", light > 10, 1);
    uitest_keep(&win, "drawn");
    uitest_window_free(&win);
    return uitest_end();
}
