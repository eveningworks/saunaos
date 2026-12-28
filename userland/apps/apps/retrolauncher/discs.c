// THE DISC IMAGES THAT ARE DRIVES (retrolauncher.h's rdisc_*): mounted through automountd so their
// programs can be listed, and ejected again as the launcher closes.
//
// ONLY ONES IT ASKED FOR ITSELF: an image found mounted already is the File Manager's or a program's.
// AND NONE WHILE A PROGRAM RUNS: a DOS program holds no file of its CD open between reads, so the kernel
// would let the disc go from under it.
#include "retrolauncher.h"
#include "base/udrive.h"
#include "base/ulog.h"
#include "base/uprocname.h"
#include "rt/sys.h"
#include <stdlib.h>
#include <string.h>

static struct { char **s; int n; } g_asked;    // each image asked for, once
static int g_waiting;                          // of them, not answered yet

static int asked(const char *image) {
    for (int i = 0; i < g_asked.n; i++) if (!strcmp(g_asked.s[i], image)) return 1;
    return 0;
}

int rdisc_root(const char *image, char *out, size_t cap) {
    if (udrive_image_point(image, out, cap)) return 1;
    if (asked(image)) return 0;
    char **s = realloc(g_asked.s, sizeof *s * (size_t)(g_asked.n + 1));
    if (!s) return 0;
    g_asked.s = s;
    if (!(s[g_asked.n] = strdup(image))) return 0;
    g_asked.n++;
    if (udrive_ask_mount_image(image) == 0) g_waiting++;
    return 0;
}

int rdisc_tick(void) {
    struct udrive_msg m;
    int mounted = 0;
    while (udrive_take_reply(&m)) {
        if (m.verb != UDRIVE_MOUNT_IMAGE) continue;
        g_waiting--;
        mounted |= !m.result;
    }
    return mounted;
}

// Is a program still running? The launcher's own questions of w16 are processes of the same name, done in
// milliseconds: given a second.
static int program_runs(void) {
    struct uprocname_want w = { .name = "w16" };
    for (int waited = 0;; waited += 50) {
        struct proc_info *p = 0;
        int n = uprocname_find(&w, &p);
        free(p);
        if (n == 0) return 0;
        if (waited >= 1000) return 1;          // (or no memory to tell: the discs stay)
        sys_sleep_ms(50);
    }
}

void rdisc_end(void) {
    if (!g_asked.n) return;
    // One asked for as the window closed is on its way: it would come after us, and stay.
    for (int waited = 0; g_waiting > 0 && waited < 3000; waited += 50) {
        rdisc_tick();
        if (g_waiting > 0) sys_sleep_ms(50);
    }
    int left = program_runs(), ejected = 0;
    for (int i = 0; i < g_asked.n && !left; i++) {
        char point[64];
        if (udrive_image_point(g_asked.s[i], point, sizeof point) && udrive_eject_image_wait(point, 3000) == 0) ejected++;
    }
    ulogf("retrolauncher: discs %d asked, %d ejected%s\n", g_asked.n, ejected, left ? ", a program runs" : "");
}
