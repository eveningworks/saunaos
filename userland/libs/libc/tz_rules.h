#ifndef LIBC_TZ_RULES_H
#define LIBC_TZ_RULES_H

// Summer time rules: when a city's clock is an hour ahead of its standard
// time. Pure arithmetic over a table, so tools/hostchecks/tz_hostcheck.py
// builds it on the host and holds it to tzdata. The rules are TODAY'S,
// applied to every year: a moment from before a country changed its rule
// is converted by the new one.
#include <stdint.h>

// The rule named in /etc/timezones' third field, or 0 for "none" and for a
// name this libc does not know.
int tz_rule_named(const char *name);

// Minutes EAST of UTC at the UTC moment `t`, for a city `std` minutes east
// in standard time.
int tz_rule_offset(int rule, int std, int64_t t);

// The UTC moment a wall clock reads `wall` (its date and time as if they
// were UTC). An hour the clock shows twice is the first one, or the second
// with `isdst` 0; an hour it skips is read an hour later.
int64_t tz_rule_from_wall(int rule, int std, int64_t wall, int isdst);

#endif
