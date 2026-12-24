// tail -- the last lines (or bytes) of files, or of stdin; `-n +N`
// starts at line N instead, and `-f` goes on printing what is added.
//
// ONE PASS, NO SEEKING: the last N lines are kept in a ring as they go
// by, so a pipe works exactly as a file does. The cost is reading all
// of a large file to print its end.
//
// -f ASKS EACH FILE FOR MORE four times a second (dmesg -w's shape):
// nothing here can wait on a file growing. Each file's descriptor stands
// where the last read ended, so asking again is one read() that answers 0.
#include "base/cmd.h"
#include "base/uargs.h"
#include "rt/sys.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define FOLLOW_POLL_MS 250

// Past this many lines a count is refused rather than allocated for.
#define TAIL_LINES_MAX 100000

static int g_follow;
static const char *g_lines, *g_bytes;

static const struct uargs_opt OPTS[] = {
    { "lines", 'n', "N", "print the last N lines (10), or with +N from line N on", 0, &g_lines, 0 },
    { "bytes", 'c', "N", "print the last N bytes", 0, &g_bytes, 0 },
    { "follow", 'f', 0, "keep printing what is added, until Ctrl-C", &g_follow, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "tail",
    .usage = "[OPTION]... [FILE]...",
    .summary = "Print the end of each FILE, or of standard input (also as `-`).",
    .opts = OPTS,
    .notes = "-N, as in `tail -40`, is the old spelling of -n N.",
};

static int tail_from(FILE *f, unsigned long long from) {
    unsigned long long line = 1;
    int c;
    while ((c = getc(f)) != EOF) {
        if (line >= from) putchar(c);
        if (c == '\n') line++;
    }
    return ferror(f) ? 1 : 0;
}

static int tail_bytes(FILE *f, unsigned long long n) {
    if (n == 0) { while (getc(f) != EOF) {} return ferror(f) ? 1 : 0; }
    unsigned char *ring = malloc((size_t)n);
    if (!ring) { cmd_fail_msg("tail", 0, "out of memory"); return 1; }
    unsigned long long seen = 0;
    int c;
    while ((c = getc(f)) != EOF) ring[seen++ % n] = (unsigned char)c;
    unsigned long long keep = seen < n ? seen : n;
    for (unsigned long long k = seen - keep; k < seen; k++) putchar(ring[k % n]);
    free(ring);
    return ferror(f) ? 1 : 0;
}

static int tail_lines(FILE *f, unsigned long long n) {
    if (n == 0) { while (getc(f) != EOF) {} return ferror(f) ? 1 : 0; }
    char **ring = calloc((size_t)n, sizeof *ring);
    if (!ring) { cmd_fail_msg("tail", 0, "out of memory"); return 1; }
    unsigned long long seen = 0;
    char *line = 0;
    size_t cap = 0;
    while (getline(&line, &cap, f) >= 0) {
        free(ring[seen % n]);
        ring[seen % n] = line;   // kept: getline() allocates the next one
        line = 0;
        cap = 0;
        seen++;
    }
    free(line);
    unsigned long long keep = seen < n ? seen : n;
    for (unsigned long long k = seen - keep; k < seen; k++) fputs(ring[k % n], stdout);
    for (unsigned long long k = 0; k < n; k++) free(ring[k]);
    free(ring);
    return ferror(f) ? 1 : 0;
}

// Prints what is added to `file[0..n)` for as long as the program runs;
// a NULL entry is one there is nothing more to ask.
static int follow(FILE **file, const char *const *names, int n) {
    int last = n - 1;   // whose header is on screen
    for (;;) {
        int open = 0;
        for (int i = 0; i < n; i++) {
            if (!file[i]) continue;
            open = 1;
            int fd = fileno(file[i]);
            struct stat st;
            // Shorter than what was read: rewritten from the start.
            if (fstat(fd, &st) == 0 && st.st_size < lseek(fd, 0, SEEK_CUR)) {
                cmd_fail_msg("tail", names[i], "file truncated");
                lseek(fd, 0, SEEK_SET);
            }
            static char buf[4096];
            ssize_t got;
            while ((got = read(fd, buf, sizeof buf)) > 0) {
                if (last != i) printf("\n==> %s <==\n", names[i]);
                last = i;
                fwrite(buf, 1, (size_t)got, stdout);
            }
            if (got < 0) {
                cmd_fail("tail", names[i]);
                fclose(file[i]);
                file[i] = 0;
            }
        }
        if (fflush(stdout) != 0) return 1;   // nobody is reading any more
        if (!open) return 0;
        sys_sleep_ms(FOLLOW_POLL_MS);
    }
}

// `-40` as `-n40`, which is an option uargs can take. Not the word after
// -n or -c: that is their value, however it looks.
static int old_spelling(int argc, char **argv) {
    for (int i = 1; i < argc && strcmp(argv[i], "--"); i++) {
        if (!strcmp(argv[i], "-n") || !strcmp(argv[i], "-c")) { i++; continue; }
        if (argv[i][0] != '-' || !isdigit((unsigned char)argv[i][1])) continue;
        char *w = 0;
        if (asprintf(&w, "-n%s", argv[i] + 1) < 0) return 0;
        argv[i] = w;
    }
    return 1;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (!old_spelling(argc, argv)) { cmd_fail_msg("tail", 0, "out of memory"); return 1; }
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;

    unsigned long long count = 10;
    int bytes = g_bytes != 0, from = !bytes && g_lines && g_lines[0] == '+';
    const char *v = bytes ? g_bytes : g_lines;
    if (v && !cmd_parse_count(from ? v + 1 : v, &count))
        return uargs_error(&PROG, "not a count: '%s'", v);
    if (!bytes && !from && count > TAIL_LINES_MAX) {
        cmd_fail_msg("tail", 0, "more lines than it will keep (100000)");
        return 1;
    }

    static const char *const just_stdin[] = { "-" };
    const char *const *names = a.argc ? (const char *const *)a.argv : just_stdin;
    int n = a.argc ? a.argc : 1, failed = 0, many = n > 1;
    FILE **file = calloc((size_t)n, sizeof *file);
    if (!file) { cmd_fail_msg("tail", 0, "out of memory"); return 1; }
    for (int i = 0; i < n; i++) {
        FILE *f = strcmp(names[i], "-") ? fopen(names[i], "r") : stdin;
        if (!f) {
            fflush(stdout);
            cmd_fail("tail", names[i]);
            failed = 1;
            continue;
        }
        if (many) printf("%s==> %s <==\n", i ? "\n" : "", names[i]);
        int r = from ? tail_from(f, count) : bytes ? tail_bytes(f, count)
                                                   : tail_lines(f, count);
        if (r) failed = 1;
        // Standard input ended: a pipe has nothing more, ever.
        if (g_follow && f != stdin && !r) file[i] = f;
        else if (f != stdin) fclose(f);
    }
    fflush(stdout);
    if (g_follow && follow(file, names, n)) failed = 1;
    return failed;
}
