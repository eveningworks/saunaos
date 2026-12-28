// The patch taken apart: the unified form, git's header lines before it, and
// whatever else a mail or a log has around them.
//
// All of it is read before a file is touched, so a patch that breaks off
// halfway changes nothing.
#include "patch.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "base/uescape.h"
#include "base/ugrow.h"

static struct patch *g_p;
static int g_at;              // the line being read
static int g_crlf;            // this section's lines were given CRs on the way here
static int g_section_cap;

static size_t length(int i) {
    const struct udiff_line *l = &g_p->text.line[i];
    return l->len - (g_crlf && l->len && l->s[l->len - 1] == '\r');
}

static int starts(int i, const char *with) {
    size_t n = strlen(with);
    return i < g_p->text.n && g_p->text.line[i].len >= n && !memcmp(g_p->text.line[i].s, with, n);
}

// A copy of line `i` after its first `skip` characters.
static char *rest(int i, size_t skip) {
    size_t n = length(i);
    char *s = strndup(g_p->text.line[i].s + (skip < n ? skip : n), skip < n ? n - skip : 0);
    if (!s) no_memory();
    return s;
}

// The name at `s`; NULL for none, and for /dev/null.
static char *name_at(const char *s, const char *stop, const char **after) {
    struct k_text t;
    uappend_grow(&t);
    const char *end = uescape_name_read(&t, s, stop);
    char *name = uappend_take(&t);
    if (!name) no_memory();
    if (after) *after = end;
    if (end && *name && strcmp(name, "/dev/null")) return name;
    free(name);
    return 0;
}

static void set(char **field, char *value) {
    free(*field);
    *field = value;
}

// --- header lines ---------------------------------------------------------------------

// "2026-12-28 19:02:00.5 +0200" that is the first moment of 1970: how diff -N
// dates a file that was not there.
static int is_epoch(const char *s) {
    struct tm tm = { 0 };
    int n = 0;
    if (sscanf(s, " %4d-%2d-%2d %2d:%2d:%2d%n", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec, &n) != 6)
        return 0;
    s += n;
    if (*s == '.') s += 1 + strspn(s + 1, "0123456789");
    int zone = 0;
    if (sscanf(s, " %5d", &zone) != 1) return 0;
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    return timegm(&tm) == (zone / 100 * 60 + zone % 100) * 60;
}

// "--- NAME<tab>TIME". A name ends at the tab, or at a blank before a time.
static void file_line(struct section *s, int which) {
    char *text = rest(g_at, 4);
    const char *after;
    char *name = name_at(text, "\t", &after);
    if (name && !*after && *text != '"') {
        for (char *p = name; (p = strchr(p, ' ')) != 0; p++) {
            int y, m, d;
            if (sscanf(p, " %4d-%2d-%2d ", &y, &m, &d) == 3) { after = text + (p - name); *p = '\0'; break; }
        }
    }
    if (!name || (after && is_epoch(after))) s->absent[which] = 1;
    set(&s->name[which], name);
    free(text);
}

// The two names of "diff --git a/x b/x". Unquoted ones may have blanks in them,
// so the place to part them is where both halves name one file.
static void git_line(struct section *s) {
    char *text = rest(g_at, 11);
    const char *after;
    char *a = 0, *b = 0;
    if (*text == '"') {
        a = name_at(text, "", &after);
        if (after && *after == ' ') b = name_at(after + 1, "", 0);
    } else {
        for (char *p = text; !a && (p = strchr(p, ' ')) != 0; p++) {
            const char *x = strchr(text, '/'), *y = strchr(p + 1, '/');
            if (p[1] == '"') { *p = '\0'; a = name_at(text, "", 0); b = name_at(p + 1, "", 0); break; }
            if (!x || x > p || !y || strlen(y) != (size_t)(p - x) || memcmp(x, y, (size_t)(p - x))) continue;
            *p = '\0';
            a = name_at(text, "", 0);
            b = name_at(p + 1, "", 0);
        }
    }
    set(&s->name[OLD], a);
    set(&s->name[NEW], b);
    free(text);
}

static int octal(struct section *sec, const char *s) {
    long mode = strtol(s, 0, 8), type = mode & 0170000;
    if (type == 0120000 || type == 0160000) sec->link = 1;
    return (int)(mode & 0777);
}

static int mode_line(struct section *s, const char *with, int which) {
    if (!starts(g_at, with)) return 0;
    char *t = rest(g_at, strlen(with));
    s->mode[which] = octal(s, t);
    free(t);
    return 1;
}

// One of the lines git puts between "diff --git" and the hunks.
static int git_detail(struct section *s) {
    if (mode_line(s, "new file mode ", NEW)) s->absent[OLD] = 1;
    else if (mode_line(s, "deleted file mode ", OLD)) s->absent[NEW] = 1;
    else if (mode_line(s, "old mode ", OLD) || mode_line(s, "new mode ", NEW)) return 1;
    else if (starts(g_at, "index ")) {
        char *t = rest(g_at, 6), *mode = strchr(t, ' ');       // "index 1a2b..3c4d 120000"
        if (mode) octal(s, mode);
        free(t);
    } else if (starts(g_at, "rename from ") || starts(g_at, "copy from ")) {
        s->copy = starts(g_at, "copy");
        char *t = rest(g_at, s->copy ? 10 : 12);
        set(&s->from, name_at(t, "", 0));
        free(t);
    } else if (starts(g_at, "rename to ") || starts(g_at, "copy to ")) {
        char *t = rest(g_at, starts(g_at, "copy") ? 8 : 10);
        set(&s->to, name_at(t, "", 0));
        free(t);
    } else if (starts(g_at, "GIT binary patch") || starts(g_at, "Binary files ")) s->binary = 1;
    else return starts(g_at, "similarity index ") || starts(g_at, "dissimilarity index ");
    return 1;
}

// --- hunks -----------------------------------------------------------------------------

// "12" or "12,3" at *s. 0 when it is neither.
static int range(const char **s, const char *end, int *from, int *n) {
    long v[2] = { 0, 1 };
    for (int i = 0; i < 2; i++) {
        const char *was = *s;
        for (v[i] = 0; *s < end && **s >= '0' && **s <= '9'; (*s)++)
            if ((v[i] = v[i] * 10 + (**s - '0')) > INT_MAX / 2) return 0;
        if (*s == was) return 0;
        if (i || *s == end || **s != ',') { v[1] = i ? v[1] : 1; break; }
        (*s)++;
    }
    *n = (int)v[1];
    *from = (int)v[0] - (v[1] && v[0]);      // no lines at all: the line it comes after
    return 1;
}

static int hunk_line(int i, struct hunk *h) {
    if (!starts(i, "@@ -")) return 0;
    const char *s = g_p->text.line[i].s + 4, *end = g_p->text.line[i].s + length(i);
    if (!range(&s, end, &h->a, &h->an) || end - s < 2 || s[0] != ' ' || s[1] != '+') return 0;
    s += 2;
    if (!range(&s, end, &h->b, &h->bn) || end - s < 3 || memcmp(s, " @@", 3)) return 0;
    h->where = s + 3;
    h->where_len = (size_t)(end - h->where);
    return 1;
}

static void read_hunk(struct section *s) {
    struct hunk h = { 0 };
    hunk_line(g_at, &h);
    int head = g_at++, cap = 0, a = 0, b = 0;
    while (a < h.an || b < h.bn) {
        if (g_at == g_p->text.n) die("the patch ends in the middle of the hunk that starts on line %d", head + 1);
        const char *l = g_p->text.line[g_at].s;
        size_t n = length(g_at);
        // Mail programs take the blank off an empty line.
        struct pline line = { n ? *l : ' ', 0, n ? l + 1 : l, n ? n - 1 : 0 };
        if (line.op == '\\' && h.n) { h.line[h.n - 1].open = 1; g_at++; continue; }
        if (!line.op || !strchr(" -+", line.op) || (a += line.op != '+') > h.an || (b += line.op != '-') > h.bn)
            die("line %d of the patch does not belong in the hunk that starts on line %d", g_at + 1, head + 1);
        if (!UGROW(h.line, cap, h.n + 1)) no_memory();
        h.line[h.n++] = line;
        g_at++;
    }
    if (starts(g_at, "\\") && h.n) { h.line[h.n - 1].open = 1; g_at++; }
    while (h.above < h.n && h.line[h.above].op == ' ') h.above++;
    while (h.below < h.n - h.above && h.line[h.n - 1 - h.below].op == ' ') h.below++;
    s->hunk = realloc(s->hunk, (size_t)(s->nhunks + 1) * sizeof *s->hunk);
    if (!s->hunk) no_memory();
    s->hunk[s->nhunks++] = h;
}

// The section turned round: what was taken out is put in.
static void turn(struct section *s) {
    char *name = s->name[OLD];
    s->name[OLD] = s->name[NEW];
    s->name[NEW] = name;
    int absent = s->absent[OLD];
    s->absent[OLD] = s->absent[NEW];
    s->absent[NEW] = absent;
    name = s->from;
    s->from = s->to;
    s->to = name;
    if (s->copy) { set(&s->to, 0); s->uncopy = s->from != 0; }
    int mode = s->mode[OLD];
    s->mode[OLD] = s->mode[NEW];
    s->mode[NEW] = mode;
    for (int i = 0; i < s->nhunks; i++) {
        struct hunk *h = &s->hunk[i];
        int a = h->a, an = h->an;
        h->a = h->b; h->an = h->bn;
        h->b = a; h->bn = an;
        struct pline *turned = malloc((size_t)(h->n + 1) * sizeof *turned);
        if (!turned) no_memory();
        // In each change the lines taken out still come first.
        for (int k = 0, end, n = 0; k < h->n; k = end) {
            for (end = k; end < h->n && h->line[end].op != ' '; end++) {}
            if (end == k) { turned[n++] = h->line[end++]; continue; }
            for (int pass = 0; pass < 2; pass++)
                for (int j = k; j < end; j++)
                    if (h->line[j].op == "+-"[pass]) { turned[n] = h->line[j]; turned[n++].op = "-+"[pass]; }
        }
        free(h->line);
        h->line = turned;
    }
}

// --- the whole -------------------------------------------------------------------------

static const struct section NONE = { .first = -1 };

// The line being read is one of those that say which file.
static void leads(struct section *s) {
    if (s->first < 0) s->first = g_at;
    s->last = g_at;
}

static void add(struct section *s, int reverse) {
    if (reverse) turn(s);
    if (!UGROW(g_p->section, g_section_cap, g_p->n + 1)) no_memory();
    g_p->section[g_p->n++] = *s;
}

void patch_read(struct patch *p, const char *data, size_t n, int reverse) {
    *p = (struct patch){ 0 };
    g_p = p;
    if (!udiff_split(&p->text, data, n)) no_memory();
    struct section s = NONE;
    struct hunk h;
    int end = -1;                   // where the section before ended
    int git = 0, other = 0;         // inside git's header; a form this does not read was met
    while (g_at < p->text.n) {
        if (starts(g_at, "diff --git ")) {
            if (git) { add(&s, reverse); end = s.last + 1; }
            s = NONE;
            s.follows = end == g_at;
            leads(&s);
            git = 1;
            g_crlf = 0;
            g_crlf = length(g_at) && p->text.line[g_at].s[length(g_at) - 1] == '\r';
            git_line(&s);
        } else if (git && git_detail(&s)) {
            leads(&s);
        } else if (starts(g_at, "Index: ")) {
            char *t = rest(g_at, 7);
            set(&s.name[INDEX], name_at(t, "\r", 0));
            free(t);
            leads(&s);
        } else if (starts(g_at, "--- ") && starts(g_at + 1, "+++ ") && hunk_line(g_at + 2, &h)) {
            size_t len = p->text.line[g_at].len;
            g_crlf = p->text.line[g_at].s[len - 1] == '\r';
            for (int which = OLD; which <= NEW; which++, g_at++) { leads(&s); file_line(&s, which); }
            continue;
        } else if (hunk_line(g_at, &h)) {
            if (s.first < 0) leads(&s);
            while (hunk_line(g_at, &h)) read_hunk(&s);
            add(&s, reverse);
            end = g_at;
            s = NONE;
            git = g_crlf = 0;
            continue;
        } else if (starts(g_at, "*** ") && starts(g_at + 1, "--- ") && starts(g_at + 2, "***************")) {
            die("line %d starts a context diff, and only the unified form is read here: make it with diff -u", g_at + 1);
        } else {
            const struct udiff_line *l = &p->text.line[g_at];
            size_t k = 0;
            while (k < l->len && ((l->s[k] >= '0' && l->s[k] <= '9') || l->s[k] == ',')) k++;
            if (k && k < l->len && strchr("acd", l->s[k]) && (starts(g_at + 1, "< ") || starts(g_at + 1, "> "))) other = 1;
        }
        g_at++;
    }
    if (git) add(&s, reverse);
    if (!p->n && other) die("a diff in the plain form does not say enough to apply safely: make it with diff -u");
    if (!p->n && p->text.n) die("there is no patch in the input");
}
