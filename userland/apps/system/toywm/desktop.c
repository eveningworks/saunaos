// The desktop's ground, besides the picture: the version text in its corner,
// and the poll that notices a setting of it changed. See desktop.h.
#include "desktop.h"
#include "desktop_internal.h"
#include "wm_internal.h"
#include "wm_watch.h"
#include "build_date.h" // GENERATED, and included ONLY here -- see gen_version.sh
#include "kapi.h"

// Does x,y,w,h meet the surface's clip? Text is composed before a clip
// discards it, and a dragged window's damage rarely reaches the corner.
static int meets_clip(int x, int y, int w, int h) {
    struct ugfx_clip c;
    ugfx_clip_save(wm_surface(), &c);
    return !c.active || (x < c.x1 && y < c.y1 && x + w > c.x0 && y + h > c.y0);
}

// WHAT BUILD AM I LOOKING AT, as Windows marks a preview build: quiet, a light
// grey rather than white, and shadowed, as the ground is any photograph. The
// version carries the commit and the -dirty mark (api/version.h); the build
// DATE under it tells two builds of one commit apart, at day granularity and
// from a header of its own, so that it rebuilds this file and not the tree
// (tools/build/gen_version.sh).
void desktop_draw_version(void) {
    // Arrays, not literals: a stamp in a merged string section moves other strings with every build
    // (base/ubuild.h, tools/checks/check_stamps.py).
    SAUNAOS_STAMP_ARRAY(line_version, "SaunaOS " SAUNAOS_VERSION_FULL);
    SAUNAOS_STAMP_ARRAY(line_built, "built " SAUNAOS_BUILD_DATE);
    const char *lines[2] = { line_version, line_built };
    int w[2] = { ugfx_text_width(lines[0]), ugfx_text_width(lines[1]) };
    int widest = w[0] > w[1] ? w[0] : w[1], line_h = ugfx_char_h() + 2;
    struct urect wa;
    wm_workarea(&wa);
    int right = wa.x + wa.w, base_y = wa.y + wa.h - line_h - 8;
    if (!meets_clip(right - widest - 16, base_y - line_h - 4, widest + 16, 2 * line_h + 8)) return;
    for (int i = 0; i < 2; i++)
        ugfx_draw_string_clipped_shadowed(wm_surface(), right - w[i] - 12, base_y - (1 - i) * line_h, w[i],
                                          lines[i], ugfx_rgb(198, 210, 220));
}

void desktop_poll_config(void) {
    static uint64_t seen_gen;
    static int primed;
    uint64_t gen = wm_watch_config_gen();
    if (primed) desktop_wall_poll();
    if (primed && gen == seen_gen) return;
    primed = 1;
    seen_gen = gen;
    desktop_wall_reload();   // the first call is the initial load
}
