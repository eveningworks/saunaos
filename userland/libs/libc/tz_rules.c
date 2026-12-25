// The summer time rules' table and its arithmetic -- see tz_rules.h.
#include "tz_rules.h"
#include <caltime.h>
#include <string.h>

// One changeover: a weekday of a month, and the minute counted from that
// day's 00:00. A negative minute is the evening before.
struct change {
    uint8_t month;
    uint8_t wday;     // 0 = Sunday
    uint8_t from;     // the first such weekday on or after this day; 0: the month's last
    uint8_t utc;      // `minute` is in UTC, not in the city's STANDARD time
    int16_t minute;
};

// STANDARD time at both ends: a clock that goes back at 02:00 summer time
// goes back at 01:00 here.
static const struct rule {
    const char *name;
    struct change on, off;
} RULES[] = {
    { "none", { 0 }, { 0 } },
    { "eu", { 3, 0, 0, 1, 60 },   { 10, 0, 0, 1, 60 } },     // all of the EU at one moment
    { "us", { 3, 0, 8, 0, 120 },  { 11, 0, 1, 0, 60 } },
    { "au", { 10, 0, 1, 0, 120 }, { 4, 0, 1, 0, 120 } },
    { "nz", { 9, 0, 0, 1, -600 }, { 4, 0, 1, 1, -600 } },    // Chatham with the mainland
    { "cl", { 9, 0, 2, 1, 240 },  { 4, 0, 2, 1, 180 } },
    { "eg", { 4, 5, 0, 0, 0 },    { 10, 4, 0, 0, 23 * 60 } },
};
#define RULE_COUNT ((int)(sizeof RULES / sizeof RULES[0]))

int tz_rule_named(const char *name) {
    for (int i = 0; i < RULE_COUNT; i++)
        if (!strcmp(RULES[i].name, name)) return i;
    return 0;
}

static int64_t change_at(const struct change *c, int year, int std) {
    int day;
    if (c->from) {
        day = c->from + (c->wday - cal_day_of_week(year, c->month, c->from) + 7) % 7;
    } else {
        day = cal_days_in_month(year, c->month);
        day -= (cal_day_of_week(year, c->month, day) - c->wday + 7) % 7;
    }
    int64_t minutes = cal_days_from_civil(year, c->month, day) * 1440 + c->minute;
    return (minutes - (c->utc ? 0 : std)) * 60;
}

int tz_rule_offset(int rule, int std, int64_t t) {
    if (rule <= 0 || rule >= RULE_COUNT) return std;
    int64_t days = t / 86400 - (t % 86400 < 0);
    int year, month, day;
    // The UTC year does for the local one: no rule changes near New Year.
    cal_civil_from_days(days, &year, &month, &day);
    int64_t on = change_at(&RULES[rule].on, year, std);
    int64_t off = change_at(&RULES[rule].off, year, std);
    // South of the equator summer runs over New Year.
    int summer = on < off ? t >= on && t < off : t >= on || t < off;
    return std + (summer ? 60 : 0);
}

int64_t tz_rule_from_wall(int rule, int std, int64_t wall, int isdst) {
    int64_t winter = wall - (int64_t)std * 60, summer = winter - 3600;
    int is_summer = tz_rule_offset(rule, std, summer) != std;
    int is_winter = tz_rule_offset(rule, std, winter) == std;
    return is_summer && !(is_winter && isdst == 0) ? summer : winter;
}
