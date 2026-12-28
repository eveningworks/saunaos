// What changed, written out: the plain form (3c3, <, >) and the unified one,
// both byte for byte GNU's.
#include "diff.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "base/uappend.h"
#include "base/uescape.h"

// GNU diff's own colours, so that they mean what they do elsewhere.
#define BOLD  "\x1b[1m"
#define RED   "\x1b[31m"
#define GREEN "\x1b[32m"
#define CYAN  "\x1b[36m"
static void color(const char *c) { if (g_set.color) fputs(c ? c : "\x1b[0m", stdout); }

static void line(const char *mark, const struct udiff_text *t, int i, const char *c) {
    if (c) color(c);
    fputs(mark, stdout);
    fwrite(t->line[i].s, 1, t->line[i].len, stdout);
    if (c) color(0);
    putchar('\n');
    if (t->open_end && i == t->n - 1) puts("\\ No newline at end of file");
}

// --- which changes count ------------------------------------------------------------

static int only_blank(const struct udiff_text *t, int from, int n) {
    for (int i = from; i < from + n; i++) {
        const struct udiff_line *l = &t->line[i];
        size_t k = 0;
        while (g_set.blanks && k < l->len && (l->s[k] == ' ' || (l->s[k] >= '\t' && l->s[k] <= '\r'))) k++;
        if (k < l->len) return 0;
    }
    return 1;
}

static int ignored(const struct shown f[2], const struct udiff_change *c) {
    return g_set.blank_lines && only_blank(&f[0].text, c->a, c->an) && only_blank(&f[1].text, c->b, c->bn);
}

int show_any(const struct shown f[2], const struct udiff_change *c, int n) {
    for (int i = 0; i < n; i++) if (!ignored(f, &c[i])) return 1;
    return 0;
}

// --- the plain form -----------------------------------------------------------------

// Lines count from 1; none at all is the line they would come after.
static void range(int from, int n) {
    if (n > 1) printf("%d,%d", from + 1, from + n);
    else printf("%d", from + n);
}

static void plain(const struct shown f[2], const struct udiff_change *c) {
    color(CYAN);
    range(c->a, c->an);
    putchar(!c->an ? 'a' : !c->bn ? 'd' : 'c');
    range(c->b, c->bn);
    color(0);
    putchar('\n');
    for (int i = 0; i < c->an; i++) line("< ", &f[0].text, c->a + i, RED);
    if (c->an && c->bn) puts("---");
    for (int i = 0; i < c->bn; i++) line("> ", &f[1].text, c->b + i, GREEN);
}

// --- the unified form ---------------------------------------------------------------

static void file_line(const char *mark, const struct shown *f, const char *label) {
    color(BOLD);
    printf("%s ", mark);
    if (label) {
        fputs(label, stdout);
    } else {
        struct k_text name;
        uappend_grow(&name);
        uescape_name(&name, f->name);
        struct tm tm;
        char when[32];
        localtime_r(&f->time.tv_sec, &tm);
        strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", &tm);
        long off = (long)(timegm(&tm) - f->time.tv_sec), a = labs(off);
        printf("%s\t%s.%09ld %c%02ld%02ld", name.s ? name.s : f->name, when, f->time.tv_nsec, off < 0 ? '-' : '+', a / 3600, a / 60 % 60);
        uappend_free(&name);
    }
    color(0);
    putchar('\n');
}

static void unified_range(char mark, int from, int n) {
    if (n == 1) printf("%c%d", mark, from + 1);
    else printf("%c%d,%d", mark, n ? from + 1 : from, n);
}

// The last line before `from` that starts as a function's or a heading does.
static void function(const struct udiff_text *t, int from) {
    while (--from >= 0) {
        const char *s = t->line[from].s;
        int n = (int)(t->line[from].len > 40 ? 40 : t->line[from].len);
        if (!n || !((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || *s == '_' || *s == '$')) continue;
        if ((size_t)n < t->line[from].len) while (n && (s[n] & 0xC0) == 0x80) n--;    // no half character
        while (n && (s[n - 1] == ' ' || (s[n - 1] >= '\t' && s[n - 1] <= '\r'))) n--;
        printf(" %.*s", n, s);
        return;
    }
}

static void hunk(const struct shown f[2], const struct udiff_change *c, int n) {
    const struct udiff_text *a = &f[0].text, *b = &f[1].text;
    const struct udiff_change *last = &c[n - 1];
    int above = c->a < g_set.unified ? c->a : g_set.unified, left = a->n - (last->a + last->an);
    int below = left < g_set.unified ? left : g_set.unified;
    int at = c->a - above, bat = c->b - above, end = last->a + last->an + below;
    color(CYAN);
    fputs("@@ ", stdout);
    unified_range('-', at, end - at);
    putchar(' ');
    unified_range('+', bat, last->b + last->bn + below - bat);
    fputs(" @@", stdout);
    color(0);
    if (g_set.functions) function(a, at);
    putchar('\n');
    for (int i = 0; i < n; i++) {
        while (at < c[i].a) line(" ", a, at++, 0);
        while (at < c[i].a + c[i].an) line("-", a, at++, RED);
        for (int k = 0; k < c[i].bn; k++) line("+", b, c[i].b + k, GREEN);
    }
    while (at < end) line(" ", a, at++, 0);
}

static void unified(const struct shown f[2], const struct udiff_change *c, int n) {
    for (int i = 0, k; i < n; i = k) {
        // Two changes whose context would meet are one hunk; one that does not
        // count is taken along only when it lies in the context itself.
        for (k = i + 1; k < n; k++) {
            int gap = c[k].a - (c[k - 1].a + c[k - 1].an);
            if (ignored(f, &c[k]) ? gap >= g_set.unified : gap > (int64_t)2 * g_set.unified) break;
        }
        if (show_any(f, c + i, k - i)) hunk(f, c + i, k - i);
    }
}

void show(const struct shown f[2], const struct udiff_change *c, int n, const char *heading) {
    if (heading) {
        color(BOLD);
        fputs(heading, stdout);
        color(0);
        putchar('\n');
    }
    if (g_set.unified < 0) {
        for (int i = 0; i < n; i++) if (!ignored(f, &c[i])) plain(f, &c[i]);
        return;
    }
    file_line("---", &f[0], g_set.label[0]);
    file_line("+++", &f[1], g_set.label[1]);
    unified(f, c, n);
}
