// media/icon_cache.h: the cache grows past any working set, an icon's
// pointer stays put while it grows, names that are not there are a pool
// that does not grow, and a deferred miss is counted.
//
// THE LOAD-BEARING CHECKS: 150 real icons all still cached (an LRU at 96
// dropped the start-up warm's tail, which is a menu's icons popping in),
// and the first icon's pointer unchanged and its pixels intact after the
// table grew three times over.
#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include "media/icon_cache.h"
#include "rt/sys.h"
#include "uitest.h"

#define REAL 150
#ifndef SYS_O_WRITE   // abi/syscall_abi.h's, which this build does not reach
#define SYS_O_WRITE 1
#define SYS_O_CREAT 2
#define SYS_O_TRUNC 4
#endif

// A 2x2 QOI of one colour per icon: QOI_OP_RGBA for each pixel.
static int write_qoi(const char *name, uint8_t r) {
    char path[96];
    snprintf(path, sizeof path, "/usr/share/icons/%s.qoi", name);
    uint8_t q[14 + 4 * 5 + 8] = { 'q', 'o', 'i', 'f', 0, 0, 0, 2, 0, 0, 0, 2, 4, 0 };
    int n = 14;
    for (int i = 0; i < 4; i++) { q[n++] = 0xFF; q[n++] = r; q[n++] = 7; q[n++] = 9; q[n++] = 255; }
    for (int i = 0; i < 7; i++) q[n++] = 0;
    q[n++] = 1;
    int fd = sys_open(path, SYS_O_WRITE | SYS_O_CREAT | SYS_O_TRUNC);
    if (fd < 0) return 0;
    int ok = sys_write(fd, q, (size_t)n) == n;
    sys_close(fd);
    return ok;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("iconcache", "the icon cache grows, keeps its pointers, pools missing names");

    sys_mkdir("/usr");
    sys_mkdir("/usr/share");
    sys_mkdir("/usr/share/icons");
    char name[32];
    int wrote = 1;
    for (int i = 0; i < REAL; i++) {
        snprintf(name, sizeof name, "uitest-ic-%d", i);
        wrote &= write_qoi(name, (uint8_t)i);
    }
    utest_check(wrote, "150 icon files");

    const struct uimg *first = icon_get("uitest-ic-0", 2);
    utest_check(first && first->px, "the first decodes");
    for (int i = 1; i < REAL; i++) {
        snprintf(name, sizeof name, "uitest-ic-%d", i);
        icon_get(name, 2);
    }
    utest_checkf(icon_cache_count() == REAL, "all %d are cached, past the old cap of 96 (%d)",
                 REAL, icon_cache_count());
    utest_check(icon_get("uitest-ic-0", 2) == first && (first->px[0] & 0xFF0000) == 0,
                "the first's pointer and pixels are unchanged after the table grew");
    snprintf(name, sizeof name, "uitest-ic-%d", REAL - 1);
    const struct uimg *last = icon_get(name, 2);
    utest_checkf(last && ((last->px[0] >> 16) & 0xFF) == REAL - 1, "...and the last is its own picture");
    unsigned long inl = icon_cache_inline_decodes();
    for (int i = 0; i < REAL; i++) {
        snprintf(name, sizeof name, "uitest-ic-%d", i);
        icon_get(name, 2);
    }
    utest_check(icon_cache_inline_decodes() == inl, "a second pass over all of them decodes nothing");

    // Names that are not there: a client's to choose, so a pool.
    for (int i = 0; i < 300; i++) {
        snprintf(name, sizeof name, "uitest-none-%d", i);
        icon_get(name, 2);
    }
    int n = icon_cache_count();
    utest_checkf(n > REAL && n <= REAL + 64, "300 missing names keep at most 64 entries (%d)", n - REAL);
    utest_check(icon_get("uitest-ic-0", 2) == first, "...and evict no real icon");

    // Deferred: a miss is queued and counted, then installed by a batch.
    icon_cache_defer(1);
    unsigned long d = icon_cache_deferred_misses();
    utest_check(icon_get("uitest-ic-1", 5) == 0, "deferred: a new size answers the placeholder");
    utest_check(icon_cache_deferred_misses() == d + 1, "...and is counted as a deferred miss");
    struct icon_batch b = { 0 };
    utest_check(icon_cache_take_deferred(&b) == 1, "...and queued for a worker");
    icon_batch_decode(&b);
    icon_cache_install(&b);
    const struct uimg *got = icon_get("uitest-ic-1", 5);
    utest_check(got && got->w == 5, "installed, it is a hit at that size");
    utest_check(icon_cache_deferred_misses() == d + 1, "...with no second miss");
    icon_cache_defer(0);
    return uitest_end();
}
