// sed -- edit a stream of lines by a script: every POSIX command, and the
// GNU ones scripts use.
//
// The matching is libc's <regex.h>, a basic expression unless -E; what is
// not there, and refused by name, is a back-reference inside a pattern, and
// `e`, which runs a program from the middle of a file's text.
//
// -i writes a new file beside the old and renames it over, so a full disk
// or a power cut leaves the old one whole -- where a rename can replace a
// file, which it cannot on FAT32.
#include "sed.h"
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "base/uargs.h"

struct settings g_set = { .delim = '\n', .width = 70 };

static int o_quiet, o_ere, o_ere2, o_in_place, o_separate, o_unbuffered, o_zero, o_script, o_version;
static const char *o_suffix, *o_width;
static struct k_text g_script;

static int add_script(const char *text) {
    if (o_script++) k_append_n(&g_script, "\n", 1);
    return !k_append(&g_script, "%s", text);
}

static int add_file(const char *path) {
    static char buf[4096];
    FILE *f = strcmp(path, "-") ? fopen(path, "r") : stdin;
    if (!f) die(SED_BAD_SCRIPT, "%s: %s", path, strerror(errno));
    if (o_script++) k_append_n(&g_script, "\n", 1);
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) k_append_n(&g_script, buf, n);
    if (ferror(f)) die(SED_BAD_SCRIPT, "%s: %s", path, strerror(errno));
    if (f != stdin) fclose(f);
    if (g_script.len && g_script.s[g_script.len - 1] == '\n') g_script.s[--g_script.len] = '\0';
    return 0;
}

static const struct uargs_opt OPTS[] = {
    { "quiet", 'n', 0, "print only what the script prints", &o_quiet, 0, 0 },
    { "silent", 0, 0, "the same as --quiet", &o_quiet, 0, 0 },
    { "expression", 'e', "SCRIPT", "add SCRIPT to the commands; may be repeated", 0, 0, add_script },
    { "file", 'f', "FILE", "add the commands in FILE; may be repeated", 0, 0, add_file },
    { "regexp-extended", 'E', 0, "patterns are extended regular expressions", &o_ere, 0, 0 },
    { 0, 'r', 0, "the same as -E", &o_ere2, 0, 0 },
    { "in-place", 'i', "[SUFFIX]", "change each FILE itself, keeping the old one as FILE and SUFFIX if there is one", &o_in_place, &o_suffix, 0 },
    { "separate", 's', 0, "count lines, and find the last one, in each FILE by itself", &o_separate, 0, 0 },
    { "null-data", 'z', 0, "lines end with NUL, not newline", &o_zero, 0, 0 },
    { "line-length", 'l', "N", "fold the l command's lines at N columns (default 70; 0 or 1: never)", 0, &o_width, 0 },
    { "unbuffered", 'u', 0, "write each line out as it is done", &o_unbuffered, 0, 0 },
    { "version", 0, 0, "say which sed this is", &o_version, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "sed",
    .usage = "[OPTION]... SCRIPT [FILE]...\n[OPTION]... -e SCRIPT... [FILE]...",
    .summary = "Edit each line of each FILE, or of standard input, by the commands in SCRIPT, and\n"
               "print it.",
    .opts = OPTS,
    .notes = "A command is an address, or two for a range, and a letter: s/PATTERN/TEXT/, d, p...\n"
             "  sed 's/old/new/g' notes.txt    sed -n '10,20p' log    sed -i.bak '/^#/d' my.conf",
};

void die(int status, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fflush(stdout);
    fputs("sed: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(status);
}

void *must(void *p) {
    if (!p) die(SED_IO, "out of memory");
    return p;
}

// --- output --------------------------------------------------------------------

static struct out g_stdout = { .name = "/dev/stdout" }, g_stderr = { .name = "/dev/stderr" }, g_edited;
static struct out *g_files;
struct out *g_out = &g_stdout;

struct out *out_named(const char *name) {
    if (!strcmp(name, g_stdout.name)) return &g_stdout;
    if (!strcmp(name, g_stderr.name)) return &g_stderr;
    for (struct out *o = g_files; o; o = o->next)
        if (!strcmp(o->name, name)) return o;
    struct out *o = must(calloc(1, sizeof *o));
    o->name = name;
    o->f = fopen(name, "w");
    if (!o->f) die(SED_IO, "%s: %s", name, strerror(errno));
    o->next = g_files;
    return g_files = o;
}

static void wrote(struct out *o, int ok) {
    if (!ok) die(SED_IO, "%s: %s", o->name, strerror(errno));
}

static void owed_newline(struct out *o) {
    if (o->missing) wrote(o, fputc(g_set.delim, o->f) != EOF);
    o->missing = 0;
}

void out_text(struct out *o, const char *s, size_t n) {
    owed_newline(o);
    wrote(o, !n || fwrite(s, 1, n, o->f) == n);
}

void out_write(struct out *o, const char *s, size_t n, int newline) {
    out_text(o, s, n);
    if (newline) wrote(o, fputc(g_set.delim, o->f) != EOF);
    else o->missing = 1;
    // Another command may read the file the next moment (`w x` then `r x`).
    if (o != g_out) out_flush(o);
}

void out_flush(struct out *o) { wrote(o, fflush(o->f) == 0); }

// --- input ----------------------------------------------------------------------

static char **g_paths;
static int g_npaths, g_next, g_failed;
static FILE *g_in;
static const char *g_open;   // g_in's name
static char *g_tmp;          // -i's new file, while it is written
static struct stat g_st;
unsigned long g_line;
const char *g_name = "-";

static void drop_tmp(void) { if (g_tmp) unlink(g_tmp); }

static void cannot(const char *path, const char *why) {
    fflush(stdout);
    fprintf(stderr, "sed: %s: %s\n", path, why);
    g_failed = SED_NO_INPUT;
}

// -i: the new file, in the old one's folder so that rename() can put it there.
static int begin_edit(const char *path) {
    const char *slash = strrchr(path, '/');
    int dir = slash ? (int)(slash + 1 - path) : 0;
    struct k_text t;
    uappend_grow(&t);
    k_append(&t, "%.*ssedXXXXXX", dir, path);
    char *tmp = must(uappend_take(&t));
    int fd = mkstemp(tmp);
    if (fd < 0) { cannot(path, strerror(errno)); free(tmp); return 0; }
    g_tmp = tmp;
    // The owner first: a change of owner may clear bits of the mode. Only
    // root can give a file away, so a refusal leaves it the caller's.
    if (fchown(fd, g_st.st_uid, g_st.st_gid) != 0) errno = 0;
    // FAT32 and exFAT keep no modes, so there is none to lose.
    if (fchmod(fd, g_st.st_mode & 07777) != 0 && errno != ENOTSUP) die(SED_IO, "%s: %s", tmp, strerror(errno));
    g_edited = (struct out){ .f = must(fdopen(fd, "w")), .name = tmp };
    g_out = &g_edited;
    return 1;
}

// `*` in a suffix is the file's name: `-i bak_*`, `-i 'old/*'`.
static char *backup_name(const char *path) {
    const char *slash = strrchr(path, '/'), *base = slash ? slash + 1 : path;
    struct k_text t;
    uappend_grow(&t);
    if (!strchr(g_set.suffix, '*')) k_append(&t, "%s%s", path, g_set.suffix);
    else {
        if (!strchr(g_set.suffix, '/')) k_append_n(&t, path, (size_t)(base - path));
        for (const char *p = g_set.suffix; *p; p++) {
            if (*p == '*') k_append(&t, "%s", base);
            else k_append_n(&t, p, 1);
        }
    }
    return must(uappend_take(&t));
}

// Where a rename cannot replace a file (FAT32, exFAT), the new text is
// written into the old one. Failing halfway leaves the new file, and says so.
static void write_over(const char *path) {
    static char buf[4096];
    FILE *from = fopen(g_tmp, "r"), *to = from ? fopen(path, "w") : 0;
    size_t n;
    int ok = to != 0;
    while (ok && (n = fread(buf, 1, sizeof buf, from)) > 0) ok = fwrite(buf, 1, n, to) == n;
    ok = ok && !ferror(from);
    if (to && fclose(to) != 0) ok = 0;
    if (from) fclose(from);
    if (ok) { unlink(g_tmp); return; }
    const char *kept = g_tmp;
    g_tmp = 0;
    die(SED_IO, "%s: %s; the new text is in %s", path, strerror(errno), kept);
}

static void end_edit(int whole) {
    int closed = fclose(g_edited.f) == 0;
    g_out = &g_stdout;
    if (!whole) {                 // the file was not read to its end: it stays as it was
        unlink(g_tmp);
        free(g_tmp);
        g_tmp = 0;
        return;
    }
    if (!closed) die(SED_IO, "%s: %s", g_edited.name, strerror(errno));
    if (g_set.suffix) {
        char *old = backup_name(g_open);
        if (rename(g_open, old) != 0) die(SED_IO, "%s: %s", old, strerror(errno));
        free(old);
    }
    if (rename(g_tmp, g_open) != 0) {
        if (errno != ENOTSUP) die(SED_IO, "%s: %s", g_open, strerror(errno));
        write_over(g_open);
    }
    free(g_tmp);
    g_tmp = 0;
}

static void close_input(void) {
    if (!g_in) return;
    int whole = !ferror(g_in);
    if (!whole) cannot(g_open, strerror(errno));
    if (g_in != stdin) fclose(g_in);
    g_in = 0;
    if (g_tmp) end_edit(whole);
}

static int open_next(void) {
    while (g_next < g_npaths) {
        const char *path = g_paths[g_next++];
        g_open = path;
        if (!strcmp(path, "-") && !g_set.in_place) { g_in = stdin; return 1; }
        g_in = fopen(path, "r");
        if (!g_in) { cannot(path, strerror(errno)); continue; }
        if (fstat(fileno(g_in), &g_st) == 0 && S_ISDIR(g_st.st_mode)) cannot(path, "is a folder");
        else if (g_set.in_place && !S_ISREG(g_st.st_mode)) cannot(path, "is not a regular file, so -i leaves it alone");
        else if (!g_set.in_place || begin_edit(path)) return 1;
        fclose(g_in);
        g_in = 0;
    }
    return 0;
}

// Is there more in the open file?
static int more_here(void) {
    int c = getc(g_in);
    if (c == EOF) return 0;
    ungetc(c, g_in);
    return 1;
}

int input_is_last(void) {
    if (g_in && more_here()) return 0;
    if (g_set.separate) return 1;
    do close_input(); while (open_next() && !more_here());
    return !g_in;
}

int input_line(struct k_text *line, int *chomped) {
    static char *buf;
    static size_t cap;
    for (;;) {
        if (!g_in) {
            if (!open_next()) return 0;
            if (g_set.separate) g_line = 0;
        }
        ssize_t n = getdelim(&buf, &cap, g_set.delim, g_in);
        if (n <= 0) { close_input(); continue; }
        *chomped = buf[n - 1] == g_set.delim;
        if (*chomped) n--;
        if (n && !k_append_n(line, buf, (size_t)n)) die(SED_IO, "out of memory");
        g_line++;
        g_name = g_open;
        return 1;
    }
}

int main(int argc, char **argv) {
    g_stdout.f = stdout;
    g_stderr.f = stderr;
    uappend_grow(&g_script);
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    // Scripts tell GNU's sed from BSD's, whose -i differs, by this succeeding.
    if (o_version) {
        puts("sed (SaunaOS), with GNU sed's options");
        return 0;
    }
    int at = 0;
    if (!o_script) {
        if (!a.argc) return uargs_error(&PROG, "no SCRIPT given");
        add_script(a.argv[at++]);
    }
    if (g_script.cut) die(SED_IO, "out of memory");
    g_set.quiet = !!o_quiet;
    g_set.ere = o_ere || o_ere2;
    g_set.in_place = !!o_in_place;
    g_set.separate = o_separate || o_in_place;
    g_set.unbuffered = !!o_unbuffered;
    g_set.suffix = o_suffix;
    if (o_zero) g_set.delim = '\0';
    if (o_width) {
        char *e;
        g_set.width = strtol(o_width, &e, 10);
        if (e == o_width || *e || g_set.width < 0) return uargs_error(&PROG, "invalid width: '%s'", o_width);
    }
    static struct script s;
    script_parse(&s, g_script.s ? g_script.s : "", g_script.len);

    static char *standard_input[] = { "-" };
    g_paths = a.argc > at ? a.argv + at : standard_input;
    g_npaths = a.argc > at ? a.argc - at : 1;
    if (g_set.in_place && a.argc <= at) return uargs_error(&PROG, "-i needs a FILE to change");
    atexit(drop_tmp);
    int status = script_run(&s);
    close_input();
    out_flush(&g_stdout);
    return g_failed ? g_failed : status;
}
