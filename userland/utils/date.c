// date -- the date and time, or another moment's, formatted.
//
// READ-ONLY: setting the clock is ntpd's and the clock settings'.
//
// ITS OWN FORMATTER over libc's strftime(), as GNU date has one: %z, %:z,
// %Z, %s, %N and the ISO week (%V, %G) need the moment's offset and its
// time_t, and a struct tm here carries neither (no tm_gmtoff -- adding
// one would change the struct under programs already built). Every
// other conversion is strftime()'s, one at a time.
//
// %Z IS THE OFFSET, "+02" (UTC itself is "UTC"), the way tzdata names a
// zone with no abbreviation: this system keeps a zone's offset and DST rule, not its
// abbreviations (libc's tz.c).
#include "base/uargs.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

static int o_utc, o_iso_flag, o_rfc;
static const char *o_date, *o_ref, *o_iso;

static const struct uargs_opt OPTS[] = {
    { "utc", 'u', 0, "in UTC, not local time", &o_utc, 0, 0 },
    { "date", 'd', "STRING", "show STRING's moment, not now: @SECONDS, YYYY-MM-DD[ HH:MM[:SS]][Z|+HH:MM], HH:MM[:SS], yesterday, tomorrow", 0, &o_date, 0 },
    { "reference", 'r', "FILE", "show when FILE was last changed", 0, &o_ref, 0 },
    { 0, 'I', 0, "ISO 8601, the date only; -ITIMESPEC is --iso-8601=TIMESPEC", &o_iso_flag, 0, 0 },
    { "iso-8601", 0, "TIMESPEC", "ISO 8601 to date, hours, minutes or seconds", 0, &o_iso, 0 },
    { "rfc-email", 'R', 0, "RFC 5322, as mail headers write it", &o_rfc, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "date",
    .usage = "[OPTION]... [+FORMAT]",
    .summary = "Print the date and time, or another moment's, in FORMAT.",
    .opts = OPTS,
    .notes = "FORMAT is strftime's: %Y %m %d %H %M %S %a %A %b %B %e %j %u %w %p %F %T %R %D\n"
             "%x %X %r, and date's own %z (+0200) %:z (+02:00) %Z (+02) %s (seconds since\n"
             "1970) %N (nanoseconds) %V (ISO week) %G (its year) %n %t %%.\n"
             "  date +%F    date -u -Iseconds    date -d @0    date -d 2026-12-24 +%A    date +%V",
};

struct moment { time_t t; long nsec; };

static long g_offset;   // seconds east of UTC at the moment shown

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

// -d's STRING. Returns 0 for one it does not read.
static int parse_date(const char *s, struct moment *m) {
    struct moment now = *m;
    if (s[0] == '@') {
        char *e;
        errno = 0;
        long long v = strtoll(s + 1, &e, 10);
        if (!s[1] || *e || errno) return 0;
        m->t = (time_t)v;
        m->nsec = 0;
        return 1;
    }
    if (!strcmp(s, "now") || !strcmp(s, "today")) return 1;
    if (!strcmp(s, "yesterday")) { m->t -= 86400; return 1; }
    if (!strcmp(s, "tomorrow")) { m->t += 86400; return 1; }

    struct tm tm;
    if (o_utc) gmtime_r(&now.t, &tm);
    else localtime_r(&now.t, &tm);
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
    m->t = zoned || o_utc ? timegm(&tm) - off : mktime(&tm);
    m->nsec = 0;
    return 1;
}

// ISO 8601 week and its year: weeks start on Monday, and week 1 holds
// the year's first Thursday.
static int weeks_in(int year) {
    int y = year - 1;
    int jan1 = (1 + 5 * (y % 4) + 4 * (y % 100) + 6 * (y % 400)) % 7;   // 0 = Sunday
    int leap = (year % 4 == 0 && year % 100) || year % 400 == 0;
    return jan1 == 4 || (leap && jan1 == 3) ? 53 : 52;
}

static void iso_week(const struct tm *tm, int *week, int *year) {
    int y = tm->tm_year + 1900;
    int wday_mon = (tm->tm_wday + 6) % 7;
    int w = (tm->tm_yday - wday_mon + 10) / 7;
    if (w < 1) { y--; w = weeks_in(y); }
    else if (w > weeks_in(y)) { y++; w = 1; }
    *week = w;
    *year = y;
}

static void put_offset(long off, int colon, int minutes) {
    long a = off < 0 ? -off : off;
    printf("%c%02ld", off < 0 ? '-' : '+', a / 3600);
    if (minutes) printf(colon ? ":%02ld" : "%02ld", a / 60 % 60);
}

static void format(const char *f, const struct moment *m, const struct tm *tm) {
    for (; *f; f++) {
        if (*f != '%' || !f[1]) { putchar(*f); continue; }
        const char *spec = f++;
        int nopad = 0;
        if (*f == '-') { nopad = 1; f++; }
        int week, year;
        switch (*f) {
        case 'z': put_offset(g_offset, 0, 1); continue;
        case ':':
            if (f[1] == 'z') { f++; put_offset(g_offset, 1, 1); continue; }
            break;
        case 'Z':
            if (o_utc || (!g_offset && !strcasecmp(tz_current_name(), "utc"))) fputs("UTC", stdout);
            else put_offset(g_offset, 0, g_offset % 3600 != 0);
            continue;
        case 's': printf("%lld", (long long)m->t); continue;
        case 'N': printf("%09ld", m->nsec); continue;
        case 'n': putchar('\n'); continue;
        case 't': putchar('\t'); continue;
        case 'V': iso_week(tm, &week, &year); printf(nopad ? "%d" : "%02d", week); continue;
        case 'G': iso_week(tm, &week, &year); printf("%d", year); continue;
        case 'C': printf(nopad ? "%d" : "%02d", (tm->tm_year + 1900) / 100); continue;
        case 0: putchar('%'); return;
        }
        char one[8], out[128];
        size_t n = (size_t)(f - spec) + 1;
        if (n >= sizeof one) n = sizeof one - 1;
        memcpy(one, spec, n);
        one[n] = 0;
        size_t w = strftime(out, sizeof out, one, tm);
        fwrite(out, 1, w, stdout);
    }
}

int main(int argc, char **argv) {
    // GNU's -Iseconds: the value joined to -I, which the table cannot say
    // for a flag that also stands alone.
    for (int i = 1; i < argc && strcmp(argv[i], "--"); i++) {
        if (strncmp(argv[i], "-I", 2) || !argv[i][2]) continue;
        size_t n = strlen(argv[i]) + 12;
        char *s = malloc(n);
        if (!s) { perror("date"); return 1; }
        snprintf(s, n, "--iso-8601=%s", argv[i] + 2);
        argv[i] = s;
    }
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    const char *fmt = "%a %b %e %H:%M:%S %Z %Y";
    for (int i = 0; i < a.argc; i++) {
        if (a.argv[i][0] != '+') return uargs_error(&PROG, "a format starts with '+': '%s'", a.argv[i]);
        if (i) return uargs_error(&PROG, "extra operand '%s'", a.argv[i]);
        fmt = a.argv[i] + 1;
    }
    int styles = !!(o_iso_flag || o_iso) + !!o_rfc + (a.argc > 0);
    if (styles > 1) return uargs_error(&PROG, "give one of +FORMAT, -I and -R");
    if (o_date && o_ref) return uargs_error(&PROG, "give -d or -r, not both");

    struct moment m;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    m.t = ts.tv_sec;
    m.nsec = ts.tv_nsec;
    if (o_date && !parse_date(o_date, &m)) {
        fprintf(stderr, "date: invalid date '%s'\n", o_date);
        return 1;
    }
    if (o_ref) {
        struct stat st;
        if (stat(o_ref, &st) < 0) {
            fprintf(stderr, "date: %s: %s\n", o_ref, strerror(errno));
            return 1;
        }
        m.t = st.st_mtim.tv_sec;
        m.nsec = st.st_mtim.tv_nsec;
    }

    if (o_iso_flag || o_iso) {
        const char *spec = o_iso ? o_iso : "date";
        if (!strcmp(spec, "date")) fmt = "%Y-%m-%d";
        else if (!strcmp(spec, "hours")) fmt = "%Y-%m-%dT%H%:z";
        else if (!strcmp(spec, "minutes")) fmt = "%Y-%m-%dT%H:%M%:z";
        else if (!strcmp(spec, "seconds")) fmt = "%Y-%m-%dT%H:%M:%S%:z";
        else return uargs_error(&PROG, "--iso-8601 takes date, hours, minutes or seconds, not '%s'", spec);
    }
    if (o_rfc) fmt = "%a, %d %b %Y %H:%M:%S %z";

    struct tm tm;
    if (o_utc) {
        gmtime_r(&m.t, &tm);
        g_offset = 0;
    } else {
        localtime_r(&m.t, &tm);
        g_offset = tz_offset_seconds(&m.t);
    }
    format(fmt, &m, &tm);
    putchar('\n');
    return fflush(stdout) ? 1 : 0;
}
