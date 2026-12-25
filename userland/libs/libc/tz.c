// THE TIMEZONE, IN RING 3. The city database, the DST rules and the
// UTC -> local conversion, which the kernel carried until they moved
// here (api/tz.h). This is where a C library keeps them: glibc reads
// /usr/share/zoneinfo, and the kernel it runs on knows only UTC.
//
// THE SELECTION COMES FROM THE REGISTRY, THE DATABASE FROM A FILE.
// `system.timezone` is a registered setting, so `SYS_SETTING` answers
// what city is chosen -- including the default when nothing was ever
// set. `/etc/timezones` is the database: one
// "name,offset_minutes,dst,Display Name" row per city, shipped in
// data/etc and staged by `make iso`. `dst` names a rule in tz_rules.c.
//
// NOT `/etc/saunaos.conf` DIRECTLY, though that is where the registry
// persists it. A fresh disk has no such file until something writes a
// setting, and an `fopen` of a missing file makes the kernel log a
// "open() rejected" line -- once per process, which put a kernel log
// line in the middle of every `ls -l` and broke the console-parsing
// tools reading it. Asking the registry costs one syscall and cannot
// miss.
//
// READ ONCE, on the first conversion, and again on tzset() -- C's own
// contract, and the reason tzset() exists at all. A long-running
// program that wants to follow a change made in System Settings calls
// tzset() again; nothing polls a file from inside localtime().
#include <time.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <caltime.h>
#include "rt/sys.h"
#include "setting_abi.h"
#include "tz_rules.h"

#define DB_FILE  "/etc/timezones"
#define TZ_SETTING "system.timezone"

// The SELECTED city only. The whole database is read to find it and
// then forgotten: nothing in ring 3 lists cities any more -- System
// Settings gets its dropdown from the registry, which enumerates the
// same file (api/setting.h's `choice_file`).
static char g_name[32] = "utc";
static char g_label[40] = "UTC";
static int g_offset_minutes;
static int g_rule;              // tz_rules.h; 0 is no summer time
static int g_loaded;

// tzname/timezone/daylight, which POSIX programs read directly.
char *tzname[2] = { (char *)"UTC", (char *)"UTC" };
long timezone;      // SECONDS WEST of UTC, which is POSIX's sign, the
int daylight;       // opposite of the database's minutes EAST

// Fills the globals from the database row for `want`. Leaves them at
// UTC when the file is missing or names no such city -- a wrong clock
// by a known amount beats refusing to tell the time.
static void load_city(const char *want) {
    FILE *f = fopen(DB_FILE, "r");
    if (!f) return;
    char line[160];
    while (fgets(line, sizeof line, f)) {
        char *name = line, *off = NULL, *dst = NULL, *label = NULL;
        for (char *p = line; *p; p++) {
            if (*p != ',') continue;
            *p = '\0';
            if (!off) off = p + 1;
            else if (!dst) dst = p + 1;
            else if (!label) label = p + 1;
        }
        if (!off || !dst) continue;
        if (strcasecmp(name, want) != 0) continue;
        if (!label) dst[strcspn(dst, "\r\n")] = '\0';   // the last field, its newline still on
        size_t n = strlen(label ? label : dst);
        char *end = (label ? label : dst) + n;
        while (end > (label ? label : dst) && (end[-1] == '\n' || end[-1] == '\r')) *--end = '\0';
        strlcpy(g_name, name, sizeof g_name);
        strlcpy(g_label, label && *label ? label : name, sizeof g_label);
        g_offset_minutes = atoi(off);
        g_rule = tz_rule_named(dst);
        break;
    }
    fclose(f);
}

void tzset(void) {
    char want[32] = "utc";
    struct setting_msg m;
    memset(&m, 0, sizeof m);
    m.op = SETTING_OP_GET;
    strlcpy(m.name, TZ_SETTING, sizeof m.name);
    if (sys_setting(&m) == 0 && m.value[0]) strlcpy(want, m.value, sizeof want);
    g_offset_minutes = 0;
    g_rule = 0;
    strlcpy(g_name, want, sizeof g_name);
    strlcpy(g_label, want, sizeof g_label);
    load_city(want);
    tzname[0] = tzname[1] = g_label;
    timezone = -(long)g_offset_minutes * 60;   // POSIX counts west
    daylight = g_rule != 0;
    g_loaded = 1;
}

// Minutes EAST of UTC for a moment, DST included.
static int offset_at(const time_t *t) {
    if (!g_loaded) tzset();
    return tz_rule_offset(g_rule, g_offset_minutes, *t);
}

// C's mktime, which reads its `struct tm` as LOCAL time and is the inverse
// of localtime(). `tm_isdst` is read only for an hour the clock shows
// twice (tz_rules.h); glibc also shifts a time by it, which this does not.
time_t mktime(struct tm *tm) {
    if (!tm) return -1;
    if (!g_loaded) tzset();
    int isdst = tm->tm_isdst;           // timegm() clears it
    time_t utc = tz_rule_from_wall(g_rule, g_offset_minutes, timegm(tm), isdst);
    // Re-normalise against the moment actually meant, so tm_wday,
    // tm_yday and tm_isdst describe it rather than the UTC reading.
    localtime_r(&utc, tm);
    return utc;
}

struct tm *localtime_r(const time_t *t, struct tm *out) {
    if (!t || !out) return 0;
    int off = offset_at(t);
    time_t shifted = *t + (time_t)off * 60;
    if (!gmtime_r(&shifted, out)) return 0;
    // tm_isdst says whether the offset above INCLUDED an hour, which is
    // the one thing a caller cannot recover from the fields alone.
    out->tm_isdst = (off != g_offset_minutes);
    return out;
}

static struct tm g_local_tm;
struct tm *localtime(const time_t *t) { return localtime_r(t, &g_local_tm); }

const char *tz_current_name(void) {
    if (!g_loaded) tzset();
    return g_name;
}

// THE SAME CONVERSION FOR A BROKEN-DOWN TIME, which is the shape
// SYS_GETTIME hands back -- so a caller reading the clock does not have
// to round-trip through an epoch to display it. In place.
void tz_localize(struct rtc_time *t) {
    if (!t) return;
    time_t e = (time_t)cal_rtc_to_epoch(t);
    int off = offset_at(&e);
    e += (time_t)off * 60;
    cal_epoch_to_rtc((uint64_t)e, t);
}

// Seconds EAST of UTC at `t`, DST included.
// `timezone` is the standard-time offset and counts the other way.
long tz_offset_seconds(const time_t *t) {
    if (!t) return 0;
    return (long)offset_at(t) * 60;
}
