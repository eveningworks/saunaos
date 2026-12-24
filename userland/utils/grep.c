// grep -- print the lines that match a pattern, in files, folder trees
// or standard input.
//
// A front end over tolibc's <regex.h> (userland/libs/libc/regex.c): the
// matching is there; what is here is lines, files, the walk and the flags.
//
// **ERE BY DEFAULT, NOT BRE -- A DELIBERATE DIVERGENCE FROM POSIX.** POSIX
// grep is BRE, where `+ ? |` are literals, because grep predates the
// extended syntax and could not break the scripts written against it.
// -E is accepted and changes nothing, so a GNU habit or script runs; -G
// asks for BRE and -F for fixed strings, as GNU's do. What differs: a
// GNU BRE pattern relying on a literal `+` or `?` without -G.
//
// **-w WRAPS THE PATTERN; IT DOES NOT CHECK THE MATCH AFTERWARDS.** The
// pattern P becomes `(^|[^[:alnum:]_])(P)([^[:alnum:]_]|$)` and the NFA
// finds the leftmost-longest match that fits -- the answer GNU's retry
// with a shorter match reaches ("x y_z" with `x[a-z ]*` gives "x").
// Group 2 is P. -o restarts AT GROUP 2'S END, so the character the last
// match's trailing group consumed is there for the next one's leading
// group to consume again.
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "base/uargs.h"
#include "base/uwalk.h"

struct strlist { char **v; int n, cap; };

static int list_add(struct strlist *l, const char *s, size_t len) {
    if (l->n == l->cap) {
        int cap = l->cap ? 2 * l->cap : 8;
        char **v = realloc(l->v, (size_t)cap * sizeof *v);
        if (!v) return 1;
        l->v = v;
        l->cap = cap;
    }
    char *d = malloc(len + 1);
    if (!d) return 1;
    memcpy(d, s, len);
    d[len] = '\0';
    l->v[l->n++] = d;
    return 0;
}

static struct strlist g_pats, g_inc, g_exc, g_excdir;

// A pattern with newlines in it is several patterns, as GNU's: what
// makes `grep -F "$(cat words)"` work.
static int add_pattern(const char *v) {
    for (;;) {
        const char *nl = strchr(v, '\n');
        if (list_add(&g_pats, v, nl ? (size_t)(nl - v) : strlen(v))) return 1;
        if (!nl) return 0;
        v = nl + 1;
    }
}
static int add_inc(const char *v) { return list_add(&g_inc, v, strlen(v)); }
static int add_exc(const char *v) { return list_add(&g_exc, v, strlen(v)); }
static int add_excdir(const char *v) { return list_add(&g_excdir, v, strlen(v)); }

static int o_E, o_F, o_G, o_e, o_i, o_v, o_w, o_c, o_l, o_L, o_o, o_q, o_s,
           o_n, o_H, o_h, o_r, o_R, o_a, o_I;

static const struct uargs_opt OPTS[] = {
    { "extended-regexp", 'E', 0, "PATTERN is an extended regular expression (the default)", &o_E, 0, 0 },
    { "fixed-strings", 'F', 0, "PATTERN is a plain string, no operators", &o_F, 0, 0 },
    { "basic-regexp", 'G', 0, "PATTERN is a basic regular expression", &o_G, 0, 0 },
    { "regexp", 'e', "PATTERN", "match PATTERN; may be repeated, and a line matching any is selected", &o_e, 0, add_pattern },
    { "ignore-case", 'i', 0, "ignore case", &o_i, 0, 0 },
    { "invert-match", 'v', 0, "select the lines that do NOT match", &o_v, 0, 0 },
    { "word-regexp", 'w', 0, "match whole words only", &o_w, 0, 0 },
    { "count", 'c', 0, "print only a count of selected lines per file", &o_c, 0, 0 },
    { "files-with-matches", 'l', 0, "print only the names of files with selected lines", &o_l, 0, 0 },
    { "files-without-match", 'L', 0, "print only the names of files with none", &o_L, 0, 0 },
    { "only-matching", 'o', 0, "print only the matched parts, each on its own line", &o_o, 0, 0 },
    { "quiet", 'q', 0, "print nothing; exit 0 at the first selected line", &o_q, 0, 0 },
    { "no-messages", 's', 0, "say nothing about missing or unreadable files", &o_s, 0, 0 },
    { "line-number", 'n', 0, "print the line number before each line", &o_n, 0, 0 },
    { "with-filename", 'H', 0, "print the file name before each line", &o_H, 0, 0 },
    { "no-filename", 'h', 0, "never print file names before lines", &o_h, 0, 0 },
    { "recursive", 'r', 0, "search every file in a folder and the folders in it", &o_r, 0, 0 },
    { "dereference-recursive", 'R', 0, "the same as -r", &o_R, 0, 0 },
    { "text", 'a', 0, "search a binary file as if it were text", &o_a, 0, 0 },
    { 0, 'I', 0, "skip binary files", &o_I, 0, 0 },
    { "include", 0, "GLOB", "search only files whose name matches GLOB; may be repeated", 0, 0, add_inc },
    { "exclude", 0, "GLOB", "skip files whose name matches GLOB; may be repeated", 0, 0, add_exc },
    { "exclude-dir", 0, "GLOB", "with -r, skip folders whose name matches GLOB", 0, 0, add_excdir },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "grep",
    .usage = "[OPTION]... PATTERN [FILE]...\n[OPTION]... -e PATTERN... [FILE]...",
    .summary = "Print the lines of each FILE that match PATTERN, an extended regular expression.\n"
               "With no FILE, read standard input -- or with -r, the current folder; - is\n"
               "standard input.",
    .opts = OPTS,
    .notes = "Exit status: 0 if a line was selected, 1 if none was, 2 on an error (with -q,\n"
             "0 whenever a line was selected). A file with a NUL byte is binary: a match\n"
             "there is reported, not printed, unless -a.\n"
             "  grep -rn TODO src    grep -rl --include='*.c' kmalloc .    dmesg | grep -i usb",
};

static regex_t g_re;
static int g_group;           // which match group is the pattern: 2 with -w, else 0
static int g_show_name;
static int g_any;             // a line was selected somewhere: the exit status
static int g_error;           // a file could not be read: exit 2
static int g_implicit_root;   // -r with no FILE: names print without "./"

// Buffers stay off the 2 KiB ring-3 frame. The line grows to fit the
// longest line seen, so nothing is truncated.
static char g_buf[32768];
static char *g_line;
static size_t g_line_cap;

// A file's state while it is read.
struct file {
    const char *name;     // as printed: "(standard input)" for stdin
    long lineno, count;
    int binary;           // a NUL was seen and -a was not given
    int stop;             // no more lines need reading
};

static void prefix(const struct file *f) {
    if (g_show_name) printf("%s:", f->name);
    if (o_n) printf("%ld:", f->lineno);
}

// A line holding a NUL is matched a NUL-separated piece at a time --
// regexec() takes a C string -- so a binary file's matches are not lost
// behind its first NUL. A NUL is no line edge: `^` and `$` hold only at
// the line's own ends. A match cannot span a NUL.
static int piece_flags(size_t off, size_t seglen, size_t len) {
    return (off ? REG_NOTBOL : 0) | (off + seglen < len ? REG_NOTEOL : 0);
}

static int line_matches(const char *line, size_t len) {
    size_t off = 0;
    do {
        size_t seglen = strlen(line + off);
        if (regexec(&g_re, line + off, 0, NULL, piece_flags(off, seglen, len)) == 0) return 1;
        off += seglen + 1;
    } while (off <= len);
    return 0;
}

static void print_matches(const struct file *f, const char *line, size_t len) {
    size_t off = 0;
    do {
        const char *seg = line + off;
        size_t seglen = strlen(seg), s = 0;
        int eol = piece_flags(off, seglen, len) & REG_NOTEOL;
        while (s <= seglen) {
            regmatch_t m[3];
            if (regexec(&g_re, seg + s, 3, m, (off || s ? REG_NOTBOL : 0) | eol) != 0) break;
            size_t ms = s + (size_t)m[g_group].rm_so, me = s + (size_t)m[g_group].rm_eo;
            if (me > ms) {   // an empty match prints nothing, as GNU's
                prefix(f);
                fwrite(seg + ms, 1, me - ms, stdout);
                putchar('\n');
            }
            s = me > ms ? me : ms + 1;
        }
        off += seglen + 1;
    } while (off <= len);
}

static void one_line(struct file *f, const char *line, size_t len) {
    f->lineno++;
    int hit = line_matches(line, len) != !!o_v;   // a flag holds its POSITION, not 1
    if (!hit) return;
    f->count++;
    g_any = 1;
    if (o_q) exit(0);
    if (o_l || o_L) { f->stop = 1; return; }
    if (o_c) return;
    if (f->binary) {
        fflush(stdout);
        fprintf(stderr, "grep: %s: binary file matches\n", f->name);
        f->stop = 1;
        return;
    }
    if (o_o) {
        if (!o_v) print_matches(f, line, len);
        return;
    }
    prefix(f);
    fwrite(line, 1, len, stdout);
    putchar('\n');
}

static int line_reserve(size_t need) {
    if (need <= g_line_cap) return 0;
    size_t cap = g_line_cap ? g_line_cap : 256;
    while (cap < need) cap *= 2;
    char *p = realloc(g_line, cap);
    if (!p) return 1;
    g_line = p;
    g_line_cap = cap;
    return 0;
}

static void grep_fd(int fd, const char *name) {
    struct file f = { name, 0, 0, 0, 0 };
    size_t len = 0;
    while (!f.stop) {
        long n = read(fd, g_buf, sizeof g_buf);
        // A SHORT READ IS NOT EOF -- it is how a pipe delivers whatever
        // is ready. Only 0 ends the stream.
        if (n < 0) {
            if (!o_s) fprintf(stderr, "grep: %s: %s\n", name, strerror(errno));
            g_error = 1;
            break;
        }
        if (n == 0) {
            // A last line with no newline still counts.
            if (len > 0) { g_line[len] = '\0'; one_line(&f, g_line, len); }
            break;
        }
        if (!o_a && !f.binary && memchr(g_buf, '\0', (size_t)n)) {
            f.binary = 1;
            if (o_I) { f.count = 0; break; }   // -I: as if nothing matched
        }
        for (long i = 0; i < n && !f.stop; i++) {
            if (g_buf[i] != '\n') {
                if (len + 2 > g_line_cap && line_reserve(len + 2)) {
                    fprintf(stderr, "grep: %s: out of memory for a line\n", name);
                    g_error = 1;
                    return;
                }
                g_line[len++] = g_buf[i];
                continue;
            }
            if (line_reserve(len + 1)) { g_error = 1; return; }
            g_line[len] = '\0';
            one_line(&f, g_line, len);
            len = 0;
        }
    }
    if (o_c && !o_l && !o_L) {
        if (g_show_name) printf("%s:", name);
        printf("%ld\n", f.count);
    }
    if (o_l && f.count) printf("%s\n", name);
    if (o_L && !f.count) printf("%s\n", name);
}

// --include/--exclude look at the NAME, not the path, as GNU's do.
static int name_wanted(const char *path) {
    const char *base = strrchr(path, '/');
    base = base && base[1] ? base + 1 : path;
    for (int i = 0; i < g_exc.n; i++)
        if (fnmatch(g_exc.v[i], base, 0) == 0) return 0;
    if (!g_inc.n) return 1;
    for (int i = 0; i < g_inc.n; i++)
        if (fnmatch(g_inc.v[i], base, 0) == 0) return 1;
    return 0;
}

static void grep_file(const char *path, const char *shown) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        if (!o_s) fprintf(stderr, "grep: %s: %s\n", shown, strerror(errno));
        g_error = 1;
        return;
    }
    grep_fd(fd, shown);
    close(fd);
}

static struct uwalk g_walk;

static int walk_fn(void *ctx, const char *path, const struct ulist_entry *e) {
    (void)ctx;
    // With no FILE, the walk is of "." and GNU prints "src/x.c", not "./src/x.c".
    const char *shown = g_implicit_root && path[0] == '.' && path[1] == '/' ? path + 2 : path;
    if (e->is_dir) {
        for (int i = 0; i < g_excdir.n; i++)
            if (fnmatch(g_excdir.v[i], e->name, 0) == 0) return 0;
        return 1;
    }
    if (e->is_dev) return 0;   // /dev/zero would never end
    if (name_wanted(e->name)) grep_file(path, shown);
    return 0;
}

static void grep_tree(const char *root) {
    if (!uwalk_begin(&g_walk, root)) {
        if (!o_s) fprintf(stderr, "grep: %s: %s\n", root, strerror(errno));
        g_error = 1;
        return;
    }
    unsigned unreadable = 0;
    while (uwalk_step(&g_walk, walk_fn, 0)) {
        if (g_walk.unreadable != unreadable) {
            if (!o_s) fprintf(stderr, "grep: %s: a folder in it could not be read\n", root);
            unreadable = g_walk.unreadable;
            g_error = 1;
        }
    }
    if (g_walk.too_deep) {
        if (!o_s) fprintf(stderr, "grep: %s: %u folders more than %d levels down were not searched\n",
                          root, g_walk.too_deep, UWALK_DEPTH);
        g_error = 1;
    }
    if (g_walk.nomem) {
        fprintf(stderr, "grep: %s: out of memory; the search stopped partway\n", root);
        g_error = 1;
    }
    uwalk_end(&g_walk);
}

static void grep_operand(const char *path) {
    if (!strcmp(path, "-")) { grep_fd(0, "(standard input)"); return; }
    struct stat st;
    if (stat(path, &st) < 0) {
        if (!o_s) fprintf(stderr, "grep: %s: %s\n", path, strerror(errno));
        g_error = 1;
        return;
    }
    if (S_ISDIR(st.st_mode)) {
        if (o_r) { grep_tree(path); return; }
        if (!o_s) fprintf(stderr, "grep: %s: Is a directory\n", path);
        g_error = 1;
        return;
    }
    if (name_wanted(path)) grep_file(path, path);
}

// The patterns as ONE expression: joined by alternation, -F's escaped,
// -w's wrapped. BRE's `^` is an anchor only at the start or after `\(`,
// so a BRE pattern is grouped before it is joined.
static char *build_pattern(int bre) {
    size_t cap = 64;
    for (int i = 0; i < g_pats.n; i++) cap += 2 * strlen(g_pats.v[i]) + 8;
    char *out = malloc(cap), *p = out;
    if (!out) return NULL;
    const char *end = out + cap;
    const char *open = bre ? "\\(" : "(", *close = bre ? "\\)" : ")", *alt = bre ? "\\|" : "|";
    if (o_w) p += snprintf(p, (size_t)(end - p), "%s^%s[^[:alnum:]_]%s%s", open, alt, close, open);
    for (int i = 0; i < g_pats.n; i++) {
        if (i) p += snprintf(p, (size_t)(end - p), "%s", alt);
        int group = bre && g_pats.n > 1;
        if (group) p += snprintf(p, (size_t)(end - p), "%s", open);
        for (const char *s = g_pats.v[i]; *s; s++) {
            if (o_F && strchr("\\.[]()*+?{}|^$", *s)) *p++ = '\\';
            *p++ = *s;
        }
        if (group) p += snprintf(p, (size_t)(end - p), "%s", close);
    }
    if (o_w) p += snprintf(p, (size_t)(end - p), "%s%s[^[:alnum:]_]%s$%s", close, open, alt, close);
    *p = '\0';
    return out;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    int ai = 0;
    if (!o_e) {
        if (a.argc < 1) return uargs_error(&PROG, "no PATTERN given");
        if (add_pattern(a.argv[ai++])) return uargs_error(&PROG, "out of memory");
    }
    if (o_R) o_r = o_R;
    // The last of -E, -F and -G wins (a flag holds its position).
    int bre = o_G > o_E && o_G > o_F;
    o_F = o_F > o_E && o_F > o_G;
    if (o_F) bre = 0;   // a fixed string is escaped for ERE
    int cflags = (bre ? 0 : REG_EXTENDED) | (o_i ? REG_ICASE : 0);

    // Each pattern alone first, so an error names the pattern that has it.
    for (int i = 0; i < g_pats.n && !o_F; i++) {
        int rc = regcomp(&g_re, g_pats.v[i], cflags);
        if (rc) {
            char eb[96];
            regerror(rc, &g_re, eb, sizeof eb);
            fprintf(stderr, "grep: %s: %s\n", g_pats.v[i], eb);
            return 2;
        }
        regfree(&g_re);
    }
    char *pat = build_pattern(bre);
    if (!pat) return uargs_error(&PROG, "out of memory");
    int rc = regcomp(&g_re, pat, cflags);
    if (rc) {
        char eb[96];
        regerror(rc, &g_re, eb, sizeof eb);
        fprintf(stderr, "grep: the patterns together: %s\n", eb);
        return 2;
    }
    free(pat);
    g_group = o_w ? 2 : 0;

    int nfiles = a.argc - ai;
    struct stat st;
    int one_dir = nfiles == 1 && o_r && stat(a.argv[ai], &st) == 0 && S_ISDIR(st.st_mode);
    g_show_name = (nfiles > 1 || one_dir || (o_r && !nfiles)) && !o_h;
    if (o_H > o_h) g_show_name = 1;

    if (!nfiles && o_r) {
        g_implicit_root = 1;
        grep_tree(".");
    } else if (!nfiles) {
        grep_fd(0, "(standard input)");
    } else {
        for (; ai < a.argc; ai++) grep_operand(a.argv[ai]);
    }
    regfree(&g_re);
    if (fflush(stdout)) g_error = 1;
    if (o_q && g_any) return 0;
    if (g_error) return 2;
    return g_any ? 0 : 1;
}
