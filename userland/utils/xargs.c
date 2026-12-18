// xargs -- run a command with arguments read from standard input.
//
// GNU xargs' reading: items are separated by blanks and newlines, quotes
// ('' and "") and a backslash keep a blank inside one; -0 and -d take
// the input as it is, separated by NUL or one character -- the shape for
// `find -print0` and for file names with spaces. A command gets as many
// items as fit in -s bytes (default 128 KiB, half the kernel's
// SPAWN_ARGS_MAX), or -n of them, or the items of -L lines.
//
// The command's standard input is /dev/null, as in GNU xargs: xargs is
// still reading its own.
#include "base/uargs.h"
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

extern char **environ;

static int o_null, o_noempty, o_verbose;
static const char *o_delim, *o_maxargs, *o_maxlines, *o_replace, *o_maxchars, *o_procs, *o_file;

static const struct uargs_opt OPTS[] = {
    { "null", '0', 0, "items end with NUL, and nothing else is special (find -print0)", &o_null, 0, 0 },
    { "delimiter", 'd', "DELIM", "items end with the character DELIM; \\n for newline", 0, &o_delim, 0 },
    { "max-args", 'n', "N", "at most N items per command", 0, &o_maxargs, 0 },
    { "max-lines", 'L', "N", "the items of at most N input lines per command", 0, &o_maxlines, 0 },
    { "replace", 'I', "STR", "one command per input line, with STR in the arguments replaced by it", 0, &o_replace, 0 },
    { "no-run-if-empty", 'r', 0, "run nothing when there is no input", &o_noempty, 0, 0 },
    { "verbose", 't', 0, "print each command on standard error before running it", &o_verbose, 0, 0 },
    { "max-chars", 's', "N", "at most N bytes of arguments per command", 0, &o_maxchars, 0 },
    { "max-procs", 'P', "N", "run up to N commands at once (0: as many as there are)", 0, &o_procs, 0 },
    { "arg-file", 'a', "FILE", "read the items from FILE; standard input is left alone", 0, &o_file, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "xargs",
    .usage = "[OPTION]... [COMMAND [INITIAL-ARGUMENT]...]",
    .summary = "Run COMMAND (default: echo) with INITIAL-ARGUMENTs and then the items read from\n"
               "standard input, as many times as it takes to use every item.",
    .opts = OPTS,
    .notes = "Exit status: 0; 123 when a command failed; 124 when one exited 255; 125 when one was\n"
             "killed; 126 when the command cannot run; 127 when it is not found.\n"
             "  find . -name '*.o' -print0 | xargs -0 rm    ls | xargs -n 1 echo    xargs -I % cp % /tmp",
    .first_operand_ends_options = 1,
};

static char **g_cmd;      // COMMAND and its INITIAL-ARGUMENTs
static int g_ncmd;
static size_t g_cmd_bytes;
static long g_max_args = -1, g_max_lines = -1, g_procs = 1;
static size_t g_max_chars = 128 * 1024;
static int g_status, g_running;
static FILE *g_in;

struct items { char **v; int n, cap; size_t bytes; };

static void oom(void) {
    fputs("xargs: out of memory\n", stderr);
    exit(1);
}

static void push(struct items *it, char *s) {
    if (it->n == it->cap) {
        it->cap = it->cap ? it->cap * 2 : 64;
        char **v = realloc(it->v, (size_t)it->cap * sizeof *v);
        if (!v) oom();
        it->v = v;
    }
    it->v[it->n++] = s;
    it->bytes += strlen(s) + 1;
}

// One item, or NULL at the end of the input. *eol says a newline (not a
// blank) ended it, for -L.
static char *g_buf;
static size_t g_cap;

static void put(size_t *n, int c) {
    if (*n + 1 >= g_cap) {
        g_cap = g_cap ? g_cap * 2 : 256;
        char *b = realloc(g_buf, g_cap);
        if (!b) oom();
        g_buf = b;
    }
    g_buf[(*n)++] = (char)c;
}

static char *next_item(int sep, int *eol) {
    size_t n = 0;
    int c;
    *eol = 0;
    if (sep >= 0) {   // -0 or -d: the input as it is
        while ((c = getc(g_in)) != EOF && c != sep) put(&n, c);
        if (c == EOF && n == 0) return 0;
        *eol = 1;
    } else {
        while ((c = getc(g_in)) == ' ' || c == '\t' || c == '\n') {}
        if (c == EOF) return 0;
        int quote = 0;
        for (; c != EOF; c = getc(g_in)) {
            if (quote) {
                if (c == quote) quote = 0;
                else if (c == '\n') { fputs("xargs: unmatched quote\n", stderr); exit(1); }
                else put(&n, c);
                continue;
            }
            if (c == '\'' || c == '"') { quote = c; continue; }
            if (c == '\\') {
                c = getc(g_in);
                if (c == EOF) break;
                put(&n, c);
                continue;
            }
            if (c == ' ' || c == '\t') break;
            if (c == '\n') { *eol = 1; break; }
            put(&n, c);
        }
        if (quote) { fputs("xargs: unmatched quote\n", stderr); exit(1); }
    }
    put(&n, 0);
    char *s = strdup(g_buf);
    if (!s) oom();
    return s;
}

// -I's whole line, leading blanks left out.
static char *next_line(int sep) {
    size_t n = 0;
    int c;
    if (sep < 0) sep = '\n';
    while ((c = getc(g_in)) == ' ' || c == '\t') {}
    for (; c != EOF && c != sep; c = getc(g_in)) put(&n, c);
    if (c == EOF && n == 0) return 0;
    put(&n, 0);
    char *s = strdup(g_buf);
    if (!s) oom();
    return s;
}

static void reap(int block) {
    int st;
    while (g_running > 0) {
        int pid = waitpid(-1, &st, block ? 0 : WNOHANG);
        if (pid <= 0) return;
        g_running--;
        if (WIFSIGNALED(st)) {
            fprintf(stderr, "xargs: the command was killed by a signal\n");
            exit(125);
        }
        int code = WIFEXITED(st) ? WEXITSTATUS(st) : 1;
        if (code == 255) {
            fprintf(stderr, "xargs: the command exited with status 255; stopping\n");
            exit(124);
        }
        if (code) g_status = 123;
        block = 0;
    }
}

static void launch(char **argv) {
    if (o_verbose) {
        for (int i = 0; argv[i]; i++) fprintf(stderr, i ? " %s" : "%s", argv[i]);
        fputc('\n', stderr);
    }
    fflush(stdout);
    if (g_procs > 0 && g_running >= g_procs) reap(1);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    pid_t pid;
    int err = posix_spawnp(&pid, argv[0], &fa, 0, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    if (err) {
        fprintf(stderr, "xargs: %s: %s\n", argv[0], strerror(err));
        reap(1);
        exit(err == ENOENT ? 127 : 126);
    }
    g_running++;
    if (g_procs == 1) reap(1);
}

static void run_items(struct items *it) {
    char **argv = malloc((size_t)(g_ncmd + it->n + 1) * sizeof *argv);
    if (!argv) oom();
    for (int i = 0; i < g_ncmd; i++) argv[i] = g_cmd[i];
    for (int i = 0; i < it->n; i++) argv[g_ncmd + i] = it->v[i];
    argv[g_ncmd + it->n] = 0;
    launch(argv);
    for (int i = 0; i < it->n; i++) free(it->v[i]);
    free(argv);
    it->n = 0;
    it->bytes = 0;
}

static char *replace_all(const char *s, const char *what, const char *with) {
    size_t wl = strlen(what), nl = strlen(with), n = strlen(s) + 1;
    for (const char *p = s; wl && (p = strstr(p, what)); p += wl) n += nl;
    char *out = malloc(n), *o = out;
    if (!out) oom();
    while (*s) {
        if (wl && !strncmp(s, what, wl)) { memcpy(o, with, nl); o += nl; s += wl; }
        else *o++ = *s++;
    }
    *o = 0;
    return out;
}

static int parse_pos(const char *s, long *out, long min) {
    char *e;
    errno = 0;
    long v = strtol(s, &e, 10);
    if (!*s || *e || errno || v < min) return 0;
    *out = v;
    return 1;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    static char *echo[] = { "echo", 0 };
    g_cmd = a.argc ? a.argv : echo;
    g_ncmd = a.argc ? a.argc : 1;
    for (int i = 0; i < g_ncmd; i++) g_cmd_bytes += strlen(g_cmd[i]) + 1;

    int sep = -1;
    if (o_null) sep = 0;
    if (o_delim) {
        if (!strcmp(o_delim, "\\n")) sep = '\n';
        else if (!strcmp(o_delim, "\\t")) sep = '\t';
        else if (!strcmp(o_delim, "\\0")) sep = 0;
        else if (strlen(o_delim) == 1) sep = (unsigned char)o_delim[0];
        else return uargs_error(&PROG, "the delimiter must be one character: '%s'", o_delim);
    }
    if (o_maxargs && !parse_pos(o_maxargs, &g_max_args, 1)) return uargs_error(&PROG, "invalid number: '%s'", o_maxargs);
    if (o_maxlines && !parse_pos(o_maxlines, &g_max_lines, 1)) return uargs_error(&PROG, "invalid number: '%s'", o_maxlines);
    if (o_procs && !parse_pos(o_procs, &g_procs, 0)) return uargs_error(&PROG, "invalid number: '%s'", o_procs);
    if (o_maxchars) {
        long v;
        if (!parse_pos(o_maxchars, &v, 1)) return uargs_error(&PROG, "invalid number: '%s'", o_maxchars);
        g_max_chars = (size_t)v;
    }
    if (o_replace && !*o_replace) return uargs_error(&PROG, "-I needs a string to replace");
    g_in = stdin;
    if (o_file && !(g_in = fopen(o_file, "r"))) {
        fprintf(stderr, "xargs: %s: %s\n", o_file, strerror(errno));
        return 1;
    }

    int ran = 0;
    if (o_replace) {
        for (char *line; (line = next_line(sep));) {
            char **cmd = malloc((size_t)(g_ncmd + 1) * sizeof *cmd);
            if (!cmd) oom();
            for (int i = 0; i < g_ncmd; i++) cmd[i] = replace_all(g_cmd[i], o_replace, line);
            cmd[g_ncmd] = 0;
            launch(cmd);
            for (int i = 0; i < g_ncmd; i++) free(cmd[i]);
            free(cmd);
            free(line);
            ran = 1;
        }
    } else {
        struct items it = { 0 };
        long lines = 0;
        int eol;
        for (char *s; (s = next_item(sep, &eol));) {
            size_t len = strlen(s) + 1;
            if (g_cmd_bytes + len > g_max_chars) {
                fprintf(stderr, "xargs: an item is longer than -s allows\n");
                free(s);
                g_status = 1;
                break;
            }
            if (it.n && g_cmd_bytes + it.bytes + len > g_max_chars) { run_items(&it); ran = 1; lines = 0; }
            push(&it, s);
            if (eol) lines++;
            if ((g_max_args > 0 && it.n >= g_max_args) || (g_max_lines > 0 && lines >= g_max_lines)) {
                run_items(&it);
                ran = 1;
                lines = 0;
            }
        }
        if (it.n || (!ran && !o_noempty)) run_items(&it);
    }
    reap(1);
    while (g_running > 0) reap(1);
    if (ferror(g_in)) {
        fprintf(stderr, "xargs: %s: %s\n", o_file ? o_file : "standard input", strerror(errno));
        return 1;
    }
    return g_status;
}
