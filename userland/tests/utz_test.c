// The ring-3 timezone conversion: the offset, the summer time rules, and
// what happens when the database cannot answer.
//
// These rules were UNTESTED while they lived in ring 0 -- the kernel's
// tz_test.c said so in its first line, because the math ran off the RTC
// and a loaded database that a KTEST in the live kernel could not pin
// down. In ring 3 both are ordinary inputs: the selection is a setting
// this test writes, and the moment is a `time_t` it chooses.
//
// Every city against tzdata is tools/hostchecks/tz_hostcheck.py's; this is
// the file read, the rule found by name and the conversions in ring 3.
//
// IT RESTORES THE SELECTION, including on a failed check. A test that
// applies a setting changes the machine for every later tool, and this
// one picks cities on the other side of the world.
#include <time.h>
#include <string.h>
#include "base/utest.h"
#include "base/usetting.h"

// A UTC moment, built without the thing under test.
static time_t at(int y, int mo, int d, int h, int mi) {
    struct tm t;
    memset(&t, 0, sizeof t);
    t.tm_year = y - 1900; t.tm_mon = mo - 1; t.tm_mday = d;
    t.tm_hour = h; t.tm_min = mi;
    return timegm(&t);
}

static int local_hour(time_t utc) {
    struct tm out;
    localtime_r(&utc, &out);
    return out.tm_hour;
}

// mktime() of a wall clock's reading, in the selected city.
static time_t wall(int y, int mo, int d, int h, int mi, int isdst) {
    struct tm t;
    memset(&t, 0, sizeof t);
    t.tm_year = y - 1900; t.tm_mon = mo - 1; t.tm_mday = d;
    t.tm_hour = h; t.tm_min = mi; t.tm_isdst = isdst;
    return mktime(&t);
}

static int select_city(const char *name) {
    if (usetting_set("system.timezone", name) == 0) return 0;
    tzset();
    return 1;
}

int main(void) {
    utest_begin("utz_test", "the timezone conversion in ring 3", 0);

    char original[64] = "utc";
    usetting_get("system.timezone", original, sizeof original);

    // --- a fixed offset, no DST rule -----------------------------------
    int picked = select_city("tokyo");
    utest_check(picked, "the timezone can be selected");
    if (picked) {
        // Tokyo is UTC+9 all year, so the same offset in both seasons is
        // the check -- a rule applied to it would show up as a
        // difference between these two.
        utest_checkf(local_hour(at(2026, 1, 15, 3, 0)) == 12,
                     "a fixed +9 zone shifts a winter moment (got %d, wanted 12)",
                     local_hour(at(2026, 1, 15, 3, 0)));
        utest_checkf(local_hour(at(2026, 7, 15, 3, 0)) == 12,
                     "...and a summer one by the SAME amount (got %d, wanted 12)",
                     local_hour(at(2026, 7, 15, 3, 0)));
    }

    // --- the EU rule ----------------------------------------------------
    if (select_city("helsinki")) {
        utest_checkf(local_hour(at(2026, 1, 15, 10, 0)) == 12,
                     "Helsinki is +2 in January (got %d, wanted 12)",
                     local_hour(at(2026, 1, 15, 10, 0)));
        utest_checkf(local_hour(at(2026, 7, 15, 10, 0)) == 13,
                     "...and +3 in July, which is the EU rule (got %d, wanted 13)",
                     local_hour(at(2026, 7, 15, 10, 0)));
        // The transition is the last Sunday of March -- 2026-03-29 --
        // and the day before it is still winter time. A rule that
        // switched on a fixed date would pass the two above and fail
        // this pair.
        utest_checkf(local_hour(at(2026, 3, 28, 10, 0)) == 12,
                     "the day BEFORE the last Sunday of March is still +2 (got %d)",
                     local_hour(at(2026, 3, 28, 10, 0)));
        utest_checkf(local_hour(at(2026, 3, 29, 10, 0)) == 13,
                     "the last Sunday of March itself is +3 (got %d)",
                     local_hour(at(2026, 3, 29, 10, 0)));
        utest_check(localtime(&(time_t){at(2026, 7, 15, 10, 0)})->tm_isdst == 1,
                    "a summer moment reports tm_isdst");
        utest_check(localtime(&(time_t){at(2026, 1, 15, 10, 0)})->tm_isdst == 0,
                    "...and a winter one does not");
        // The changeover is a MOMENT, 01:00 UTC, not the whole day.
        utest_checkf(local_hour(at(2026, 3, 29, 0, 59)) == 2,
                     "a minute before the change it is still 02:59 (got %d)",
                     local_hour(at(2026, 3, 29, 0, 59)));
        utest_checkf(local_hour(at(2026, 3, 29, 1, 0)) == 4,
                     "...and then 04:00 (got %d)", local_hour(at(2026, 3, 29, 1, 0)));
        // 25 October has 03:30 twice.
        utest_check(wall(2026, 10, 25, 3, 30, -1) == at(2026, 10, 25, 0, 30),
                    "mktime() takes the first of an hour shown twice");
        utest_check(wall(2026, 10, 25, 3, 30, 0) == at(2026, 10, 25, 1, 30),
                    "...and the second when told it is not summer time");
        utest_check(wall(2026, 3, 29, 3, 30, -1) == at(2026, 3, 29, 1, 30),
                    "...and reads an hour that was skipped an hour later");
    }

    // --- south of the equator, summer runs over New Year ----------------
    if (select_city("sydney")) {
        utest_checkf(local_hour(at(2026, 1, 15, 1, 0)) == 12,
                     "Sydney is +11 in January (got %d, wanted 12)",
                     local_hour(at(2026, 1, 15, 1, 0)));
        utest_checkf(local_hour(at(2026, 7, 15, 1, 0)) == 11,
                     "...and +10 in July (got %d, wanted 11)",
                     local_hour(at(2026, 7, 15, 1, 0)));
        // The change is 16:00 UTC the day BEFORE Sydney's own Sunday, 5 April.
        utest_check(wall(2026, 4, 4, 23, 0, -1) == at(2026, 4, 4, 12, 0),
                    "mktime() is right the evening before the change");
        utest_check(wall(2026, 4, 5, 12, 0, -1) == at(2026, 4, 5, 2, 0),
                    "...and at noon after it");
    }

    // --- the US rule, which differs from the EU one by weeks ------------
    if (select_city("newyork")) {
        // 2026: US DST starts March 8 (second Sunday), EU on March 29.
        // A moment between them is the check that tells the two rules
        // apart -- one rule applied to both zones would agree here.
        utest_checkf(local_hour(at(2026, 3, 15, 17, 0)) == 13,
                     "New York is already on DST on March 15 (got %d, wanted 13)",
                     local_hour(at(2026, 3, 15, 17, 0)));
        utest_checkf(local_hour(at(2026, 3, 1, 17, 0)) == 12,
                     "...and was not on March 1 (got %d, wanted 12)",
                     local_hour(at(2026, 3, 1, 17, 0)));
        // November 1 is the first Sunday, so DST has ended.
        utest_checkf(local_hour(at(2026, 11, 1, 17, 0)) == 12,
                     "the first Sunday of November is back to standard (got %d)",
                     local_hour(at(2026, 11, 1, 17, 0)));
    }

    // --- what the database cannot answer --------------------------------
    // The registry refuses a city that is not one of the choices, which
    // is the file's own list -- so a typo never reaches libc at all.
    utest_check(usetting_set("system.timezone", "notacity") == 0,
                "the registry refuses a city the database does not list");

    if (select_city("utc")) {
        utest_checkf(local_hour(at(2026, 7, 15, 10, 0)) == 10,
                     "UTC is its own local time (got %d, wanted 10)",
                     local_hour(at(2026, 7, 15, 10, 0)));
        utest_check(strcmp(tz_current_name(), "utc") == 0,
                    "...and the selected name is what was set");
    }

    if (original[0]) usetting_set("system.timezone", original);
    return utest_end();
}
