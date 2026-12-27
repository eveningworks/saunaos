#!/usr/bin/env python3
"""A desklet's frame drawn from its last one is, byte for byte, the frame drawn from nothing.

WHAT IS UNDER TEST. userland/apps/system/desklets/dk_draw.c: the desklet
host keeps each desklet's last frame and works out again only the rect
where the plugin's content differs. A rect too small leaves stale pixels
-- the ghost of a clock's hand -- that the toolkit's damage cannot see,
because the frame itself is wrong.

The REAL dk_draw.c is compiled with the host gcc under ASan and UBSan, over
stand-ins for the toolkit's few calls, and a plugin that draws blended
rects. Seeded random steps change the content (nothing, one shape, all),
the look, the theme's outline, the scale, the sizes, the strip and a
button's hover; after each, the desklet's frame must equal the one a
new desklet with the same fields draws. The buffer it is drawn into is
filled with noise first, as a back buffer holds some older frame.

Also: a step that changes only the content must not paint the ground
again, or the check would pass with the saving gone.

--positive-control NAME breaks dk_draw.c; each must fail:
  reach     the ink's shadow is redone no wider than the ink
  black     the content is compared on the black ground only
  outline   a new outline colour is not a new ground
  strip     a frame with the strip is kept as if it had none
  ground    the ground is painted every frame

    python3 tools/hostchecks/desklet_draw_hostcheck.py
    python3 tools/hostchecks/desklet_draw_hostcheck.py --positive-control reach

Needs gcc and the standard library.
"""

RUNNER = {"covers": "a desklet's partial redraw is byte-identical to a whole one", "gate": True}

import argparse
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck

ROOT = toolpath.REPO
SRC = "userland/apps/system/desklets/dk_draw.c"
INCLUDES = [os.path.join(ROOT, d) for d in
            ("userland/apps/system/desklets", "userland/libs", "kernel/include/abi")]
# QUOTED ONLY: the kernel's api/ has a string.h of its own.
FLAGS = ("-iquote", os.path.join(ROOT, "kernel/include/api"), "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
         "-fno-sanitize-recover=all")

CONTROLS = {
    "reach": [("#define INK_REACH (ugfx_px(1) + ugfx_px(2))", "#define INK_REACH 0")],
    "black": [("        box_add(diff, px + l,", "        if (g != &k->gw) box_add(diff, px + l,")],
    "outline": [("(int32_t)UTHEME_OUTLINE }", "0 }")],
    "strip": [("k->kept = !strip_up;", "k->kept = 1;")],
    "ground": [("int fresh = !k->kept ||", "int fresh = 1 || !k->kept ||")],
}

DRIVER = r"""
#include "desklets_internal.h"
#include "ui/utheme.h"
#include "ui/uui_primitives.h"
#include "media/icon_cache.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t g_rng;
static uint32_t rnd(void) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
    return (uint32_t)(g_rng >> 16);
}
static int upto(int n) { return (int)(rnd() % (uint32_t)n); }

// --- the toolkit, stood in for -----------------------------------------
static int g_scale = 100, g_grounds;
static struct utheme g_theme;
int ugfx_px(int n) { int v = n * g_scale / 100; return v ? v : 1; }
uint32_t ugfx_rgb(uint8_t r, uint8_t g, uint8_t b) { return (uint32_t)r << 16 | (uint32_t)g << 8 | b; }
struct ugfx_surface ugfx_surface_for_pixels(void *p, int w, int h) {
    struct ugfx_surface s;
    memset(&s, 0, sizeof s);
    s.pixels = p; s.w = w; s.h = h;
    return s;
}
// A whole ground starts with a fill, and nothing else dk_draw.c does is one.
void ugfx_fill(struct ugfx_surface *s, uint32_t c) {
    g_grounds++;
    for (int i = 0; i < s->w * s->h; i++) s->pixels[i] = c;
}
void ugfx_mark_dirty_rect(struct ugfx_surface *s, int x, int y, int w, int h) {
    (void)s; (void)x; (void)y; (void)w; (void)h;
}
void ugfx_blit_tinted(struct ugfx_surface *s, int x, int y, int w, int h, const uint32_t *src,
                      int stride, uint32_t c) {
    (void)s; (void)x; (void)y; (void)w; (void)h; (void)src; (void)stride; (void)c;
}
const struct utheme *utheme_current(void) { return &g_theme; }
uint32_t utheme_action(int role) { return 0x902020u + (uint32_t)role; }
uint32_t uui_state_bg(uint32_t base, enum uui_state st) { return (base ^ (uint32_t)st * 0x111111u) & 0xFFFFFF; }
int uui_control_radius(int in) { (void)in; return 4; }
const struct uimg *icon_get(const char *n, int s) { (void)n; (void)s; return 0; }

static void mix(struct ugfx_surface *s, int x, int y, uint32_t c, unsigned a) {
    if (x < 0 || y < 0 || x >= s->w || y >= s->h || !a) return;
    uint32_t *p = &s->pixels[y * s->w + x], o = 0;
    for (int sh = 0; sh < 24; sh += 8)
        o |= ((((*p >> sh) & 255) * (255 - a) + ((c >> sh) & 255) * a) / 255) << sh;
    *p = o;
}
void uui_glass_round_rect(struct ugfx_surface *s, int x, int y, int w, int h, int r, uint32_t c,
                          uint8_t fill_a, uint8_t edge_a) {
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            int cut = r / 3, ex = i < cut || i >= w - cut, ey = j < cut || j >= h - cut;
            if (ex && ey) continue;
            mix(s, x + i, y + j, c, !i || !j || i == w - 1 || j == h - 1 ? edge_a : fill_a);
        }
}
void uui_fill_round_rect(struct ugfx_surface *s, int x, int y, int w, int h, int r, uint32_t c) {
    uui_glass_round_rect(s, x, y, w, h, r, c, 255, 255);
}
void uui_soft_shadow(struct ugfx_surface *s, int x, int y, int w, int h, int r, int reach, int drop,
                     uint8_t outer_a, uint8_t inner_a) {
    for (int i = reach; i >= 1; i--)
        uui_glass_round_rect(s, x - i, y - i + drop, w + 2 * i, h + 2 * i, r + i, 0,
                             (uint8_t)(outer_a + (inner_a - outer_a) * (reach - i) / reach), 0);
}

// --- the host's geometry ------------------------------------------------
int dk_margin(void) { return ugfx_px(10); }
int dk_radius(void) { return ugfx_px(10); }
int dk_pad(void) { return ugfx_px(14); }
int dk_btn(void) { return ugfx_px(30); }

// --- a plugin of blended rects -------------------------------------------
#define SHAPES 9
static struct shape { int x, y, w, h; uint32_t c; unsigned a; } g_sh[SHAPES];
static void reshape(struct shape *q) {
    static const uint32_t C[] = { 0x000000, 0xFFFFFF, 0x5B8FDC, 0xD8342C };
    static const unsigned A[] = { 255, 255, 200, 90, 12 };
    *q = (struct shape){ upto(130) - 10, upto(90) - 10, 1 + upto(40), 1 + upto(25), C[upto(4)], A[upto(5)] };
}
static void draw(struct udesklet *d, struct ugfx_surface *s) {
    (void)d;
    for (int n = 0; n < SHAPES; n++)
        for (int j = 0; j < g_sh[n].h; j++)
            for (int i = 0; i < g_sh[n].w; i++) mix(s, g_sh[n].x + i, g_sh[n].y + j, g_sh[n].c, g_sh[n].a);
}
static const struct udesklet_plugin g_plugin = { .abi = UDESKLET_ABI, .draw = draw };

// What a desklet is described by; never what dk_draw.c keeps.
static void describe(struct dk *to, const struct dk *from) {
    memset(to, 0, sizeof *to);
    to->plugin = from->plugin; to->d = from->d;
    to->cw = from->cw; to->ch = from->ch;
    to->card_x = from->card_x; to->card_y = from->card_y;
    to->strip = from->strip; to->strip_x = from->strip_x; to->strip_y = from->strip_y;
    to->hover_btn = from->hover_btn; to->pressed_btn = from->pressed_btn; to->drag = from->drag;
}

static void size(struct dk *k, int *w, int *h) {
    k->cw = 60 + upto(100); k->ch = 60 + upto(60);
    k->card_x = dk_margin() + upto(3); k->card_y = dk_margin() + upto(3);
    k->strip_x = k->card_x + k->cw + 4 - upto(60); k->strip_y = k->card_y;
    // At times a window too small for the card, as a capped one is.
    int cut = upto(6) ? 0 : 1 + upto(40);
    *w = k->card_x + k->cw + dk_margin() + 10 - cut;
    *h = k->card_y + k->ch + dk_margin() + 10 - cut;
}

static void inside(struct dk *k) {
    k->d.w = k->cw - 2 * dk_pad(); k->d.h = k->ch - 2 * dk_pad();
    if (k->d.w < 1) k->d.w = 1;
    if (k->d.h < 1) k->d.h = 1;
}

// Every frame's pixels: two versions of dk_draw.c that draw the same print the same.
static uint64_t g_hash = 1469598103934665603ull;

int main(int argc, char **argv) {
    int seeds = argc > 1 ? atoi(argv[1]) : 60, bad = 0, partial = 0, steps = 0, regrounds = 0;
    static uint32_t a[400 * 400], b[400 * 400];
    for (int seed = 1; seed <= seeds; seed++) {
        g_rng = 0x9E3779B97F4A7C15ull * (uint64_t)seed;
        g_scale = 100;
        g_theme.outline = 0x808080;
        struct dk k;
        memset(&k, 0, sizeof k);
        k.plugin = &g_plugin;
        k.hover_btn = k.pressed_btn = -1;
        k.d.look = seed % 3;
        int w, h;
        size(&k, &w, &h);
        inside(&k);
        for (int i = 0; i < SHAPES; i++) reshape(&g_sh[i]);
        int strip_was = 0;
        for (int step = 0; step < 50; step++) {
            int op = step ? upto(16) : 0, only_content = step > 0 && op < 9;
            if (op < 6) reshape(&g_sh[upto(SHAPES)]);
            else if (op == 6) for (int i = 0; i < SHAPES; i++) reshape(&g_sh[i]);
            else if (op < 9) { }                                  // nothing changed
            else if (op == 9) k.d.look = upto(3);
            else if (op == 10) g_theme.outline = rnd() & 0xFFFFFF;
            else if (op == 11) { g_scale = upto(2) ? 125 : 100; inside(&k); }
            else if (op == 12) { size(&k, &w, &h); inside(&k); }
            else if (op == 13) { k.strip = !k.strip; }
            else if (op == 14) k.hover_btn = upto(DK_BTN_COUNT + 1) - 1;
            else k.drag = k.drag ? DK_DRAG_NONE : DK_DRAG_MOVE;
            for (int i = 0; i < w * h; i++) a[i] = rnd(), b[i] = rnd();
            struct ugfx_surface sa = ugfx_surface_for_pixels(a, w, h), sb = ugfx_surface_for_pixels(b, w, h);
            g_grounds = 0;
            dk_draw(&k, &sa);
            int grounds = g_grounds;
            struct dk f;
            describe(&f, &k);
            dk_draw(&f, &sb);
            dk_draw_free(&f);
            steps++;
            int strip = dk_strip_shown(&k);
            if (only_content && !strip && !strip_was) { partial++; if (grounds) regrounds++; }
            strip_was = strip;
            for (int i = 0; i < w * h; i++) g_hash = (g_hash ^ a[i]) * 1099511628211ull;
            for (int i = 0; i < w * h; i++)
                if (a[i] != b[i]) {
                    if (bad++ < 4)
                        printf("FAIL seed %d step %d op %d look %d: (%d, %d) of %dx%d is %08x, drawn whole %08x\n",
                               seed, step, op, k.d.look, i % w, i / w, w, h, a[i], b[i]);
                    break;
                }
        }
        dk_draw_free(&k);
    }
    if (regrounds) printf("FAIL the ground was painted again in %d of %d content-only frames\n", regrounds, partial);
    if (!partial) printf("FAIL no content-only frame was drawn\n");
    printf("%d frames, %d of them content only, %d wrong; hash %016llx\n", steps, partial, bad,
           (unsigned long long)g_hash);
    return bad || regrounds || !partial;
}
"""


def run(control):
    with tempfile.TemporaryDirectory() as tmp:
        src = hostcheck.stage(tmp, SRC, edits=CONTROLS.get(control, ()), apply=bool(control),
                              tool="desklet_draw_hostcheck")
        drv = hostcheck.write(tmp, "driver.c", DRIVER)
        exe = hostcheck.compile(tmp, "drv", [drv, src], FLAGS, INCLUDES, tool="desklet_draw_hostcheck")
        r = subprocess.run([exe], capture_output=True, text=True)
        return r.returncode, r.stdout + r.stderr[-2000:]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--positive-control", choices=sorted(CONTROLS), help="break dk_draw.c; the run must then fail")
    args = ap.parse_args()
    rc, out = run(args.positive_control)
    print(out, end="")
    if args.positive_control:
        print(f"desklet_draw_hostcheck: positive control {args.positive_control} "
              + ("FAILED as it must" if rc else "PASSED -- the check cannot see it"))
        return 0 if rc else 1
    print("desklet_draw_hostcheck: " + ("FAILED" if rc else "passed"))
    return 1 if rc else 0


if __name__ == "__main__":
    sys.exit(main())
