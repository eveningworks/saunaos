// base/uwhen.h -- a moment typed by a person.
#include "base/uwhen.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

static int digits(const char **p, int n, int *out) {
    int v = 0;
    for (int i = 0; i < n; i++) {
        if ((*p)[i] < '0' || (*p)[i] > '9') return 0;
        v = v * 10 + ((*p)[i] - '0');
    }
    *p += n;
    *out = v;
    return 1;
}

// HH:MM[:SS] at *p; 1 on success.
static int parse_clock(const char **p, struct tm *tm) {
    if (!digits(p, 2, &tm->tm_hour) || *(*p)++ != ':' || !digits(p, 2, &tm->tm_min)) return 0;
    tm->tm_sec = 0;
    if (**p == ':' && ((*p)++, !digits(p, 2, &tm->tm_sec))) return 0;
    return tm->tm_hour < 24 && tm->tm_min < 60 && tm->tm_sec < 61;
}

int uwhen_parse(const char *s, int utc, struct timespec *when) {
    time_t now = when->tv_sec;
    if (s[0] == '@') {
        char *e;
        errno = 0;
        long long v = strtoll(s + 1, &e, 10);
        if (!s[1] || *e || errno) return 0;
        when->tv_sec = (time_t)v;
        when->tv_nsec = 0;
        return 1;
    }
    if (!strcmp(s, "now") || !strcmp(s, "today")) return 1;
    if (!strcmp(s, "yesterday")) { when->tv_sec -= 86400; return 1; }
    if (!strcmp(s, "tomorrow")) { when->tv_sec += 86400; return 1; }

    struct tm tm;
    if (utc) gmtime_r(&now, &tm);
    else localtime_r(&now, &tm);
    const char *p = s;
    if (strlen(s) >= 10 && s[4] == '-') {
        int y;
        if (!digits(&p, 4, &y) || *p++ != '-' || !digits(&p, 2, &tm.tm_mon) || *p++ != '-' ||
            !digits(&p, 2, &tm.tm_mday))
            return 0;
        if (tm.tm_mon < 1 || tm.tm_mon > 12 || tm.tm_mday < 1 || tm.tm_mday > 31) return 0;
        tm.tm_year = y - 1900;
        tm.tm_mon--;
        tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
        if (*p == ' ' || *p == 'T') {
            p++;
            if (!parse_clock(&p, &tm)) return 0;
        }
    } else if (!parse_clock(&p, &tm)) {
        return 0;
    }
    // The zone: Z or UTC, +HH[:MM] / -HHMM, or none (local, or UTC with -u).
    int zoned = 0;
    long off = 0;
    if (!strcmp(p, "Z") || !strcmp(p, "UTC") || !strcmp(p, " UTC")) {
        zoned = 1;
    } else if (*p == '+' || *p == '-') {
        int sign = *p++ == '-' ? -1 : 1, h, mi = 0;
        if (!digits(&p, 2, &h)) return 0;
        if (*p == ':') p++;
        if (*p && !digits(&p, 2, &mi)) return 0;
        if (*p) return 0;
        zoned = 1;
        off = sign * (h * 3600L + mi * 60L);
    } else if (*p) {
        return 0;
    }
    tm.tm_isdst = -1;
    when->tv_sec = zoned || utc ? timegm(&tm) - off : mktime(&tm);
    when->tv_nsec = 0;
    return 1;
}
