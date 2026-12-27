// pics.c -- the programs' pictures (w16prefs.h's W16_PIC_*): which one a program has, read and fitted to a tile.
//
// w16 WROTE THEM, a sandboxed process that ran a hostile program: they are decoded as QOI and nothing else, so
// a file of another format under the name reaches no other decoder (uthumb_load_cached()'s rule).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "base/ufile.h"
#include "common/w16prefs.h"
#include "ui/ugfx.h"
#include "apps/apps/retrolauncher/pics.h"

#define PIC_FILE_MAX (8u << 20)              // 720 x 480 at QOI's worst is under 2 MB

int rpic_find(const char *exe, long long *stamp) {
    char path[W16_PROG_PATH];
    struct stat st;
    for (int which = 0; which < W16_PIC_COUNT; which++) {
        w16_prog_picture(exe, which, path, sizeof path);
        if (!path[0] || stat(path, &st) != 0) continue;
        *stamp = (long long)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec + which;
        return which;
    }
    *stamp = 0;
    return -1;
}

int rpic_load(const char *exe, int which, struct uimg *out) {
    char path[W16_PROG_PATH];
    uint8_t *d = 0;
    size_t n = 0;
    memset(out, 0, sizeof *out);
    w16_prog_picture(exe, which, path, sizeof path);
    if (!path[0] || ufile_slurp(path, PIC_FILE_MAX, &d, &n) != UFILE_OK) return -1;
    int rc = uimg_codec_qoi.probe(d, n) ? uimg_codec_qoi.decode(d, n, out) : -1;
    free(d);
    return rc == 0 ? 0 : -1;
}

int rpic_fit(const struct uimg *src, int fill, int w, int h, struct uimg *out) {
    if (!fill) {
        int fw, fh;
        uimg_fit_size(src->w, src->h, w, h, UIMG_FIT_CONTAIN, &fw, &fh);
        if (fw > src->w || fh > src->h) { fw = src->w; fh = src->h; }   // a small window is not blown up
        w = fw;
        h = fh;
    }
    uimg_free(out);
    return uimg_scale(src, w, h, out);
}

// How much of pixel (x, y) is inside a corner's arc of radius r, 0-255, by 4 x 4 samples.
static uint32_t corner_alpha(int x, int y, int r) {
    int in = 0, full = 8 * r * 8 * r;
    for (int j = 1; j < 8; j += 2)
        for (int i = 1; i < 8; i += 2) {
            int dx = 8 * r - (8 * x + i), dy = 8 * r - (8 * y + j);
            in += dx * dx + dy * dy <= full;
        }
    return (uint32_t)(in * 255 / 16);
}

void rpic_round(struct uimg *im, int r) {
    if (r > im->w / 2) r = im->w / 2;
    if (r > im->h / 2) r = im->h / 2;
    for (int y = 0; y < r; y++)
        for (int x = 0; x < r; x++) {
            uint32_t a = corner_alpha(x, y, r) << 24;
            int at[4] = { y * im->w + x, y * im->w + im->w - 1 - x, (im->h - 1 - y) * im->w + x,
                          (im->h - 1 - y) * im->w + im->w - 1 - x };
            for (int k = 0; k < 4; k++) im->px[at[k]] = (im->px[at[k]] & 0xFFFFFF) | a;
        }
    im->has_alpha = 1;
}

// The mean colour of columns x0..x1, darkened until white text reads on it.
static uint32_t ground(const struct uimg *im, int x0, int x1) {
    uint64_t r = 0, g = 0, b = 0, n = 0;
    for (int y = 0; y < im->h; y += 2)
        for (int x = x0; x < x1; x += 2, n++) {
            uint32_t p = im->px[y * im->w + x];
            r += p >> 16 & 0xFF;
            g += p >> 8 & 0xFF;
            b += p & 0xFF;
        }
    if (!n) return 0x181A24;
    int c[3] = { (int)(r / n), (int)(g / n), (int)(b / n) };
    for (int i = 0; i < 3; i++) c[i] = c[i] * 2 / 5 + 12;
    return ugfx_rgb((uint8_t)c[0], (uint8_t)c[1], (uint8_t)c[2]);
}

void rpic_grounds(const struct uimg *im, uint32_t *left, uint32_t *right) {
    *left = ground(im, 0, im->w / 2);
    *right = ugfx_blend(ground(im, im->w / 2, im->w), 0x0C0E16, 130);
}

int rpic_own(const char *exe) {
    char own[W16_PROG_PATH], scene[W16_PROG_PATH];
    w16_prog_picture(exe, W16_PIC_OWN, own, sizeof own);
    w16_prog_picture(exe, W16_PIC_SCENE, scene, sizeof scene);
    return own[0] && scene[0] ? rename(scene, own) : -1;
}

int rpic_automatic(const char *exe) {
    char own[W16_PROG_PATH];
    w16_prog_picture(exe, W16_PIC_OWN, own, sizeof own);
    return own[0] ? unlink(own) : -1;
}
