// The Recycle Bin's limits (base/utrash.h), kept by `trash expire` run from
// here: a while after sign-in, every hour, when a limit changes and a few
// seconds after the bin does -- Windows trims at the delete, GNOME's
// housekeeping on a timer.
#include "desk_internal.h"
#include "base/utrash.h"
#include "rt/sys.h"
#include <string.h>

#define FIRST_MS   10000u      // past the sign-in's busiest seconds
#define SETTLE_MS  3000u
#define HOURLY_MS  3600000u

static struct utrash_limits g_limits;
static uint64_t g_due, g_last;   // ms; 0 for none due

static uint64_t now_ms(void) { return sys_monotonic_ns() / 1000000ull; }
static int limited(void) { return g_limits.max_age_days || g_limits.max_size_pct; }
static void soon(unsigned ms) { if (limited()) g_due = now_ms() + ms; }

void desk_bin_changed(void) { if (!g_due) soon(SETTLE_MS); }

void desk_bin_conf(void) {
    struct utrash_limits was = g_limits;
    utrash_limits_get(&g_limits);
    if (!g_last) { g_last = now_ms(); soon(FIRST_MS); }
    else if (memcmp(&was, &g_limits, sizeof was)) soon(1000);
}

int desk_bin_next_ms(void) {
    if (!limited()) return -1;
    uint64_t now = now_ms(), at = g_due ? g_due : g_last + HOURLY_MS;
    return at <= now ? 1 : (int)(at - now);
}

void desk_bin_tick(void) {
    if (desk_bin_next_ms() != 1) return;
    char *const argv[] = { "/bin/trash", "expire", 0 };
    g_due = 0;
    g_last = now_ms();
    desk_spawn(argv);
}
