// diff -- what changed between two files, or two folders of them.
//
// The comparing is libbase's (base/udiff.h) and the writing show.c's; here are
// the options, the files and the walk through two folders side by side.
//
// Differs from GNU's on purpose: colour on a terminal without being asked, as
// ls has it. The older forms (-c, -e) are not there.
#include "diff.h"
#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "base/uappend.h"
#include "base/uargs.h"
#include "base/uescape.h"
#include "base/ugrow.h"
#include "base/upath.h"

enum { SAME, DIFFERENT, TROUBLE };

struct settings g_set = { .unified = -1 };
static int g_ignore;                 // UDIFF_*
static const char **g_skip;          // -x
static int g_nskip, g_skip_cap, g_nlabel;
static struct k_text g_heading;      // "diff -ru", what a pair of files in folders is headed with

static int o_unified, o_unified_n, o_lines, o_recursive, o_new, o_brief, o_identical, o_text,
           o_blanks, o_all_blanks, o_case, o_blank_lines, o_function, o_color;
static const char *o_n, *o_u, *o_when;

static int add_skip(const char *v) {
    if (!UGROW(g_skip, g_skip_cap, g_nskip + 1)) return 1;
    g_skip[g_nskip++] = v;
    return 0;
}

static int add_label(const char *v) {
    if (g_nlabel == 2) return 1;
    g_set.label[g_nlabel++] = v;
    return 0;
}

static const struct uargs_opt OPTS[] = {
    { 0, 'u', 0, "the unified form, with 3 lines of context: what patch reads", &o_unified, 0, 0 },
    { "unified", 0, "[N]", "the same, or with N lines of context", &o_unified_n, &o_n, 0 },
    { 0, 'U', "N", "the unified form, with N lines of context", &o_lines, &o_u, 0 },
    { "recursive", 'r', 0, "compare the folders in the folders too", &o_recursive, 0, 0 },
    { "new-file", 'N', 0, "take a file that is missing for an empty one", &o_new, 0, 0 },
    { "exclude", 'x', "GLOB", "in folders, pass over the names that match GLOB; may be repeated", 0, 0, add_skip },
    { "brief", 'q', 0, "say only which files differ", &o_brief, 0, 0 },
    { "report-identical-files", 's', 0, "say which files are the same, too", &o_identical, 0, 0 },
    { "ignore-space-change", 'b', 0, "ignore how many blanks there are, and those at a line's end", &o_blanks, 0, 0 },
    { "ignore-all-space", 'w', 0, "ignore blanks altogether", &o_all_blanks, 0, 0 },
    { "ignore-blank-lines", 'B', 0, "ignore blank lines put in or taken out", &o_blank_lines, 0, 0 },
    { "ignore-case", 'i', 0, "take capitals and small letters for the same", &o_case, 0, 0 },
    { "text", 'a', 0, "compare binary files as if they were text", &o_text, 0, 0 },
    { "show-c-function", 'p', 0, "name the function each change is in; the unified form", &o_function, 0, 0 },
    { "label", 0, "TEXT", "in the unified form, TEXT for a file's name and time; twice for both", 0, 0, add_label },
    { "color", 0, "[WHEN]", "never, always, or auto (the default: colour on a terminal)", &o_color, &o_when, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "diff",
    .usage = "[OPTION]... OLD NEW",
    .summary = "Show the lines that differ between two files, or between the files two folders have\n"
               "by the same name. Of a file and a folder, the folder's file of that name is meant;\n"
               "- is standard input.",
    .opts = OPTS,
    .notes = "Exit status: 0 when they are the same, 1 when they differ, 2 on an error.\n"
             "  diff old.conf new.conf    diff -u main.c.orig main.c    diff -ruN old/ new/ > my.patch",
};

static int cannot(const char *name, const char *why) {
    fflush(stdout);
    fprintf(stderr, "diff: %s: %s\n", name, why);
    return TROUBLE;
}

static _Noreturn void no_memory(void) {
    fflush(stdout);
    fputs("diff: out of memory\n", stderr);
    exit(TROUBLE);
}

static char *finish(struct k_text *t) {
    char *s = uappend_take(t);
    if (!s) no_memory();
    return s;
}

// --- one file of a pair -------------------------------------------------------------

struct side {
    const char *name;
    int absent;              // and stands for an empty file, or an empty folder
    struct stat st;
    struct k_text data;
};

static int look(struct side *s, const char *name) {
    *s = (struct side){ .name = name };
    uappend_grow(&s->data);
    if ((strcmp(name, "-") ? stat(name, &s->st) : fstat(0, &s->st)) == 0) return 0;
    s->absent = 1;
    return errno;
}

static int is_dir(const struct side *s) { return !s->absent && S_ISDIR(s->st.st_mode); }

static const char *kind(const struct stat *st) {
    return S_ISDIR(st->st_mode) ? "directory" : S_ISCHR(st->st_mode) ? "character special file" :
           S_ISFIFO(st->st_mode) ? "fifo" : S_ISREG(st->st_mode) ? st->st_size ? "regular file" : "regular empty file" :
           "special file";
}

static int read_in(struct side *s) {
    if (s->absent) return 1;
    FILE *f = strcmp(s->name, "-") ? fopen(s->name, "r") : stdin;
    int ok = f && uappend_stream(&s->data, f), why = errno;
    if (f && f != stdin) fclose(f);
    if (!ok) cannot(s->name, strerror(why));
    return ok;
}

// 1, 0, or -1 when that cannot be told: two files of one length read side by
// side, so that a folder's large files need not be held in memory.
static int same_bytes(const struct side s[2]) {
    static char buf[2][32768];
    if (s[0].absent || s[1].absent || !S_ISREG(s[0].st.st_mode) || !S_ISREG(s[1].st.st_mode)) return -1;
    if (s[0].st.st_size != s[1].st.st_size) return 0;
    FILE *a = fopen(s[0].name, "r"), *b = a ? fopen(s[1].name, "r") : 0;
    int same = -1;
    while (b && same < 0) {
        size_t n = fread(buf[0], 1, sizeof buf[0], a), m = fread(buf[1], 1, sizeof buf[1], b);
        if (ferror(a) || ferror(b)) break;             // read_in() meets it again, and names the file
        if (n != m || memcmp(buf[0], buf[1], n)) same = 0;
        else if (n < sizeof buf[0]) same = 1;
    }
    if (a) fclose(a);
    if (b) fclose(b);
    return same;
}

// A sentence about two names: "Files a and b differ".
static int say(const char *before, const char *a, const char *between, const char *b, const char *after) {
    struct k_text t;
    uappend_grow(&t);
    k_append(&t, "%s", before);
    uescape_name(&t, a);
    k_append(&t, "%s", between);
    if (b) uescape_name(&t, b);
    char *s = finish(&t);
    printf("%s%s\n", s, after);
    free(s);
    return DIFFERENT;
}

static int files(struct side s[2], int in_folders) {
    int same = same_bytes(s);
    if (same == 1 || (!strcmp(s[0].name, "-") && !strcmp(s[1].name, "-"))) goto identical;
    if (same == 0 && o_brief && !g_ignore && !g_set.blank_lines) return say("Files ", s[0].name, " and ", s[1].name, " differ");
    if (!read_in(&s[0]) || !read_in(&s[1])) return TROUBLE;
    const char *a = s[0].data.s, *b = s[1].data.s;
    size_t an = s[0].data.len, bn = s[1].data.len;
    if (an == bn && (!an || !memcmp(a, b, an))) goto identical;
    if (!o_text && ((an && memchr(a, 0, an)) || (bn && memchr(b, 0, bn))))
        return say(o_brief ? "Files " : "Binary files ", s[0].name, " and ", s[1].name, " differ");

    struct shown f[2];
    for (int i = 0; i < 2; i++) {
        f[i] = (struct shown){ .name = s[i].name, .time = s[i].st.st_mtim };
        // A pipe has no date, and 1970 would tell patch that there is no such file.
        if (!s[i].absent && !S_ISREG(s[i].st.st_mode)) clock_gettime(CLOCK_REALTIME, &f[i].time);
        if (!udiff_split(&f[i].text, s[i].data.s ? s[i].data.s : "", s[i].data.len)) no_memory();
    }
    struct udiff_change *c;
    int n = udiff(&f[0].text, &f[1].text, g_ignore, &c);
    if (n < 0) no_memory();
    int any = show_any(f, c, n);
    if (any && o_brief) {
        say("Files ", s[0].name, " and ", s[1].name, " differ");
    } else if (any) {
        char *heading = 0;
        if (in_folders) {
            struct k_text t;
            uappend_grow(&t);
            k_append(&t, "%s ", g_heading.s);
            uescape_name(&t, s[0].name);
            k_append_n(&t, " ", 1);
            uescape_name(&t, s[1].name);
            heading = finish(&t);
        }
        show(f, c, n, heading);
        free(heading);
    }
    free(c);
    udiff_free(&f[0].text);
    udiff_free(&f[1].text);
    if (any) return DIFFERENT;
identical:
    if (o_identical) say("Files ", s[0].name, " and ", s[1].name, " are identical");
    return SAME;
}

// --- two folders --------------------------------------------------------------------

static char *join(const char *dir, const char *name) {
    char *p = upath_join(dir, name);
    if (!p) no_memory();
    return p;
}

static int wanted(const struct dirent *e) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) return 0;
    for (int i = 0; i < g_nskip; i++) if (fnmatch(g_skip[i], e->d_name, 0) == 0) return 0;
    return 1;
}

static int pair(const char *a, const char *b, int in_folders);

static int folders(const struct side s[2]) {
    struct dirent **e[2] = { 0, 0 };
    int n[2] = { 0, 0 }, at[2] = { 0, 0 }, worst = SAME, listed = 1;
    for (int i = 0; i < 2; i++) {
        if (s[i].absent) continue;
        n[i] = scandir(s[i].name, &e[i], wanted, alphasort);
        if (n[i] < 0) { worst = cannot(s[i].name, strerror(errno)); n[i] = listed = 0; }
    }
    // A folder that cannot be listed is not an empty one: nothing is said of the other.
    while (listed && (at[0] < n[0] || at[1] < n[1])) {
        int order = at[0] == n[0] ? 1 : at[1] == n[1] ? -1 : strcmp(e[0][at[0]]->d_name, e[1][at[1]]->d_name);
        const char *name = order > 0 ? e[1][at[1]]->d_name : e[0][at[0]]->d_name;
        char *a = join(s[0].name, name), *b = join(s[1].name, name);
        struct stat st;
        int got;
        if (order && (!o_new || (!o_recursive && stat(order < 0 ? a : b, &st) == 0 && S_ISDIR(st.st_mode))))
            got = say("Only in ", s[order > 0].name, ": ", name, "");
        else
            got = pair(a, b, 1);
        if (got > worst) worst = got;
        free(a);
        free(b);
        at[0] += order <= 0;
        at[1] += order >= 0;
    }
    for (int i = 0; i < 2; i++) {
        for (int k = 0; k < n[i]; k++) free(e[i][k]);
        free(e[i]);
    }
    return worst;
}

static int pair(const char *a, const char *b, int in_folders) {
    struct side s[2];
    int why[2] = { look(&s[0], a), look(&s[1], b) }, got = SAME;
    for (int i = 0; i < 2; i++)
        if (why[i] && !(o_new && why[i] == ENOENT && !why[!i])) got = cannot(s[i].name, strerror(why[i]));
    if (got) return got;
    if ((is_dir(&s[0]) || s[0].absent) && (is_dir(&s[1]) || s[1].absent)) {
        if (in_folders && !o_recursive) { say("Common subdirectories: ", a, " and ", b, ""); return SAME; }
        return folders(s);
    }
    int odd = 0;                     // a device in a folder may never end, so none is read
    for (int i = 0; i < 2; i++) odd |= is_dir(&s[i]) || (in_folders && !s[i].absent && !S_ISREG(s[i].st.st_mode));
    if (odd) {
        struct k_text t;
        uappend_grow(&t);
        for (int i = 0; i < 2; i++) {
            k_append(&t, i ? " while file " : "File ");
            uescape_name(&t, s[i].name);
            k_append(&t, " is %s%s", s[i].absent ? "missing" : "a ", s[i].absent ? "" : kind(&s[i].st));
        }
        char *text = finish(&t);
        puts(text);
        free(text);
        return DIFFERENT;
    }
    got = files(s, in_folders);
    uappend_free(&s[0].data);
    uappend_free(&s[1].data);
    return got;
}

static int context(const char *v) {
    char *e;
    long n = strtol(v, &e, 10);
    return e == v || *e || n < 0 || n > 0x7FFFFFFF ? -1 : (int)n;
}

int main(int argc, char **argv) {
    char **word = malloc((size_t)(argc + 1) * sizeof *word);
    if (!word) no_memory();
    memcpy(word, argv, (size_t)argc * sizeof *word);
    int words = argc;
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc != 2) return uargs_error(&PROG, a.argc < 2 ? "two files or folders are needed" : "too many files: '%s'", a.argc < 2 ? "" : a.argv[2]);

    if (o_unified || o_unified_n || o_lines || o_function) g_set.unified = 3;
    const char *n = o_lines > o_unified_n ? o_u : o_n;
    if (n && (g_set.unified = context(n)) < 0) return uargs_error(&PROG, "not a number of lines: '%s'", n);
    g_set.functions = !!o_function;
    g_set.blank_lines = !!o_blank_lines;
    g_set.blanks = o_blanks || o_all_blanks;
    g_ignore = (o_case ? UDIFF_CASE : 0) | (o_all_blanks ? UDIFF_NO_BLANKS : o_blanks ? UDIFF_BLANKS : 0);
    if (o_when && strcmp(o_when, "always") && strcmp(o_when, "never") && strcmp(o_when, "auto"))
        return uargs_error(&PROG, "--color takes never, always or auto, not '%s'", o_when);
    g_set.color = !o_when || !strcmp(o_when, "auto") ? isatty(1) : !strcmp(o_when, "always");

    uappend_grow(&g_heading);
    k_append(&g_heading, "diff");
    for (int i = 1; i < words; i++) {
        if (word[i] == a.argv[0] || word[i] == a.argv[1]) continue;
        k_append_n(&g_heading, " ", 1);
        uescape_name(&g_heading, word[i]);
    }
    if (g_heading.cut) no_memory();

    // A file and a folder: the folder's file of that name.
    const char *name[2] = { a.argv[0], a.argv[1] };
    struct stat st;
    int dir[2];
    for (int i = 0; i < 2; i++) dir[i] = strcmp(name[i], "-") && stat(name[i], &st) == 0 && S_ISDIR(st.st_mode);
    for (int i = 0; i < 2; i++) {
        if (!dir[i] || dir[!i]) continue;
        if (!strcmp(name[!i], "-")) return uargs_error(&PROG, "standard input cannot be compared with a folder");
        if (stat(name[!i], &st) != 0) break;           // pair() says so, or -N takes it for an empty folder
        const char *slash = strrchr(name[!i], '/');
        name[i] = join(name[i], slash ? slash + 1 : name[!i]);
        break;
    }
    int got = pair(name[0], name[1], 0);
    if (fflush(stdout) != 0 || ferror(stdout)) return cannot("standard output", strerror(errno));
    return got;
}
