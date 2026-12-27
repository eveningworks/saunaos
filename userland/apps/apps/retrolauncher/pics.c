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

// The mean colour of columns x0..x1, darkened until white text reads on it.
static uint32_t ground(const struct uimg *im, int x0, int x1) {
    return ugfx_blend(uimg_mean(im, x0, 0, x1 - x0, im->h), 0x141414, 153);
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
