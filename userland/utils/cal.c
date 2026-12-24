// cal -- a calendar, as the region writes one: the week's first day, the
// week numbers and the names are LC_TIME's (langinfo.h), and today is in
// reverse video when a terminal is reading.
#include "base/uargs.h"
#include "base/uutf8.h"
#include "base/uwcwidth.h"
#include <caltime.h>
#include <langinfo.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

static int o_three, o_year, o_week;

static const struct uargs_opt OPTS[] = {
    { "three", '3', 0, "the month before and the one after too", &o_three, 0, 0 },
    { "year", 'y', 0, "the whole year", &o_year, 0, 0 },
    { "week", 'w', 0, "number the weeks, whatever the region does", &o_week, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "cal",
    .usage = "[OPTION]... [[MONTH] YEAR]",
    .summary = "Show this month, or MONTH of YEAR, or all of YEAR.",
    .opts = OPTS,
    .notes = "MONTH is 1 to 12 or a name; YEAR is written in full (26 is the year 26). The week\n"
             "starts on the day the region says.\n"
             "  cal    cal -3    cal 2027    cal 7 2027    cal jul 2027",
};

static int g_first, g_weeks, g_tty;   // the week's first day, 0 = Sunday
static struct tm g_today;

// The first `cells` columns of `s`, padded to them.
static void clip(const char *s, int cells) {
    int w = 0, len;
    for (; *s; s += len) {
        uint32_t c = uutf8_decode(s, -1, &len);
        if (w + uwcwidth(c) > cells) break;
        w += uwcwidth(c);
        fwrite(s, 1, (size_t)len, stdout);
    }
    printf("%*s", cells - w, "");
}

static int width(void) { return 20 + (g_weeks ? 3 : 0); }

static void centred(const char *s) {
    int w = 0, len;
    for (const char *p = s; *p; p += len) w += uwcwidth(uutf8_decode(p, -1, &len));
    int left = w < width() ? (width() - w) / 2 : 0;
    printf("%*s", left, "");
    clip(s, width() - left);
}

// Line `row` of a month: 0 its title, 1 the days' names, 2..7 the weeks.
// Always width() cells, so months stand side by side.
static void month_line(int y, int m, int row, int with_year) {
    if (row == 0) {
        char t[64];
        const char *name = nl_langinfo(MON_1 + m);
        if (with_year) snprintf(t, sizeof t, "%s %d", name, y);
        else snprintf(t, sizeof t, "%s", name);
        centred(t);
        return;
    }
    if (row == 1) {
        if (g_weeks) fputs("   ", stdout);
        for (int i = 0; i < 7; i++) {
            if (i) putchar(' ');
            clip(nl_langinfo(ABDAY_1 + (g_first + i) % 7), 2);
        }
        return;
    }
    int lead = (cal_day_of_week(y, m + 1, 1) - g_first + 7) % 7, n = cal_days_in_month(y, m + 1);
    int day = (row - 2) * 7 - lead + 1;
    if (g_weeks) {
        // The number of the ISO week the row's THURSDAY is in.
        int thu = day + (4 - g_first + 7) % 7;
        if (day > n) fputs("   ", stdout);
        else printf("%2d ", cal_iso_week(cal_days_from_civil(y, m + 1, 1) + thu - 1));
    }
    for (int i = 0; i < 7; i++, day++) {
        if (i) putchar(' ');
        int today = g_tty && day == g_today.tm_mday && m == g_today.tm_mon && y == g_today.tm_year + 1900;
        if (day < 1 || day > n) fputs("  ", stdout);
        else printf(today ? "\x1b[7m%2d\x1b[27m" : "%2d", day);
    }
}

// `n` months from y, m, `across` to a row.
static void months(int y, int m, int n, int across, int with_year) {
    for (int at = 0; at < n; at += across) {
        if (at) putchar('\n');
        for (int row = 0; row < 8; row++) {
            for (int i = 0; i < across && at + i < n; i++) {
                int k = m + at + i, yy = y + k / 12;
                if (i) fputs("  ", stdout);
                month_line(yy, k % 12, row, with_year);
            }
            putchar('\n');
        }
    }
}

static int parse_month(const char *s, int *m) {
    char *e;
    long v = strtol(s, &e, 10);
    if (*s && !*e) { *m = (int)v - 1; return v >= 1 && v <= 12; }
    size_t n = strlen(s);
    for (int i = 0; n >= 3 && i < 12; i++) {
        if (!strncasecmp(s, nl_langinfo(MON_1 + i), n)) { *m = i; return 1; }
    }
    return 0;
}

int main(int argc, char **argv) {
    setlocale(LC_ALL, "");
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc > 2) return uargs_error(&PROG, "extra operand '%s'", a.argv[2]);
    time_t now = time(0);
    localtime_r(&now, &g_today);
    int y = g_today.tm_year + 1900, m = g_today.tm_mon;
    if (a.argc) {
        const char *ys = a.argv[a.argc - 1];
        char *e;
        long v = strtol(ys, &e, 10);
        if (*e || v < 1 || v > 9999) return uargs_error(&PROG, "not a year from 1 to 9999: '%s'", ys);
        y = (int)v;
        if (a.argc == 1) o_year = 1;
        else if (!parse_month(a.argv[0], &m)) return uargs_error(&PROG, "not a month: '%s'", a.argv[0]);
    }
    g_first = nl_langinfo(_NL_TIME_FIRST_WEEKDAY)[0] - 1;
    if (g_first < 0 || g_first > 6) g_first = 1;
    g_weeks = o_week || nl_langinfo(_TOY_WEEK_NUMBERS)[0] == '1';
    g_tty = isatty(1);
    if (o_year) {
        char t[8];
        int total = 3 * width() + 4, n = snprintf(t, sizeof t, "%d", y);
        printf("%*s%s\n\n", (total - n) / 2, "", t);
        months(y, 0, 12, 3, 0);
    } else if (o_three) {
        // December before a January, and year 0 does not exist.
        if (y == 1 && m == 0) months(y, m, 2, 3, 1);
        else months(m ? y : y - 1, m ? m - 1 : 11, 3, 3, 1);
    } else {
        months(y, m, 1, 1, 1);
    }
    return 0;
}
