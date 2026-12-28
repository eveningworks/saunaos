// tput -- what the terminal can do, by terminfo's names: `tput bold`,
// `tput setaf 1`, `tput cols`.
//
// THERE IS ONE TERMINAL HERE, so there is no terminfo database and no need
// of $TERM: the console and the Terminal read the same sequences
// (kernel/lib/ansi.c, userland/libs/ui/uvterm.c), and TABLE below is those.
// What they do not do -- underline, blink, 256 colours -- is absent, which
// a script sees as exit 1 and nothing written, as on any terminal without
// it. TERM=dumb has none of it: a log, a pipe, a program that wants no colour.
#include "base/uargs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static const char *o_term;
static int o_stdin;

static const struct uargs_opt OPTS[] = {
    { "term", 'T', "NAME", "ask about NAME: dumb has nothing, any other is this terminal", 0, &o_term, 0 },
    { "stdin", 'S', 0, "read the capabilities from standard input, one a line", &o_stdin, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "tput",
    .usage = "[OPTION]... CAPABILITY [PARAMETER]...",
    .summary = "Write the sequence that does CAPABILITY on this terminal, or the number it is.",
    .opts = OPTS,
    .notes = "Colours: setaf N, setab N (0-7, and 8-15 the bright ones), op, sgr0 back to plain\n"
             "Looks:   bold, rev, smso and rmso\n"
             "Cursor:  cup ROW COLUMN, home, cuu N, cud N, cuf N, cub N, sc, rc, civis, cnorm\n"
             "Screen:  clear, el, ed, smcup and rmcup, init, reset\n"
             "Numbers: cols, lines, colors\n"
             "Exit status: 0, 1 if this terminal lacks it, 2 for wrong use, 4 for no such name.\n"
             "  tput setaf 2; echo done; tput sgr0    w=$(tput cols)",
};

enum { TPUT_LACKS = 1, TPUT_USAGE = 2, TPUT_UNKNOWN = 4 };

// A sequence: %d is the next parameter, %i one more than it (terminfo counts
// rows and columns from 0, the terminal from 1), %c a colour's digits after 3 or 4.
// NULL: a real name this terminal has nothing for.
static const struct { const char *name, *old, *does; int params; int dumb; } TABLE[] = {
    { "sgr0",  "me", "\033[0m", 0, 0 },     { "bold",  "md", "\033[1m", 0, 0 },
    { "rev",   "mr", "\033[7m", 0, 0 },     { "smso",  "so", "\033[7m", 0, 0 },
    { "rmso",  "se", "\033[27m", 0, 0 },    { "op",    "op", "\033[39;49m", 0, 0 },
    { "setaf", "AF", "\033[%fm", 1, 0 },    { "setab", "AB", "\033[%bm", 1, 0 },
    { "setf",  "Sf", "\033[%fm", 1, 0 },    { "setb",  "Sb", "\033[%bm", 1, 0 },
    { "clear", "cl", "\033[H\033[2J", 0, 0 }, { "home", "ho", "\033[H", 0, 0 },
    { "el",    "ce", "\033[K", 0, 0 },      { "el1",   "cb", "\033[1K", 0, 0 },
    { "ed",    "cd", "\033[J", 0, 0 },      { "cup",   "cm", "\033[%i;%iH", 2, 0 },
    { "hpa",   "ch", "\033[%iG", 1, 0 },    { "vpa",   "cv", "\033[%id", 1, 0 },
    { "cuu",   "UP", "\033[%dA", 1, 0 },    { "cud",   "DO", "\033[%dB", 1, 0 },
    { "cuf",   "RI", "\033[%dC", 1, 0 },    { "cub",   "LE", "\033[%dD", 1, 0 },
    { "cuu1",  "up", "\033[A", 0, 0 },      { "cud1",  "do", "\n", 0, 1 },
    { "cuf1",  "nd", "\033[C", 0, 0 },      { "cub1",  "le", "\b", 0, 0 },
    { "sc",    "sc", "\033[s", 0, 0 },      { "rc",    "rc", "\033[u", 0, 0 },
    { "civis", "vi", "\033[?25l", 0, 0 },   { "cnorm", "ve", "\033[?25h", 0, 0 },
    { "smcup", "ti", "\033[?1049h", 0, 0 }, { "rmcup", "te", "\033[?1049l", 0, 0 },
    { "csr",   "cs", "\033[%i;%ir", 2, 0 }, { "ri",    "sr", "\033M", 0, 0 },
    { "il",    "AL", "\033[%dL", 1, 0 },    { "dl",    "DL", "\033[%dM", 1, 0 },
    { "il1",   "al", "\033[L", 0, 0 },      { "dl1",   "dl", "\033[M", 0, 0 },
    { "indn",  "SF", "\033[%dS", 1, 0 },    { "rin",   "SR", "\033[%dT", 1, 0 },
    { "cr",    "cr", "\r", 0, 1 },          { "ind",   "sf", "\n", 0, 1 },
    { "bel",   "bl", "\a", 0, 1 },          { "ht",    "ta", "\t", 0, 0 },
    { "init",  0, "\033[0m\033[?25h", 0, 0 },
    { "reset", 0, "\033[0m\033[r\033[?25h\033[H\033[2J", 0, 0 },
    { "smul", "us", 0, 0, 0 },  { "rmul", "ue", 0, 0, 0 },  { "blink", "mb", 0, 0, 0 },
    { "dim",  "mh", 0, 0, 0 },  { "invis", "mk", 0, 0, 0 }, { "sitm",  "ZH", 0, 0, 0 },
    { "ritm", "ZR", 0, 0, 0 },  { "cvvis", "vs", 0, 0, 0 }, { "flash", "vb", 0, 0, 0 },
    { "smkx", "ks", 0, 0, 0 },  { "rmkx",  "ke", 0, 0, 0 }, { "dch1",  "dc", 0, 0, 0 },
    { "ich1", "ic", 0, 0, 0 },  { "dch",   "DC", 0, 1, 0 }, { "ich",   "IC", 0, 1, 0 },
    { "setrgbf", 0, 0, 3, 0 },  { "setrgbb", 0, 0, 3, 0 },
};

// The window's size, from whichever of the three is a terminal: in
// `$(tput cols)` standard output is a pipe. COLUMNS and LINES win, as in
// ncurses.
static int size_of(int lines) {
    const char *said = getenv(lines ? "LINES" : "COLUMNS");
    int n = said ? atoi(said) : 0;
    if (n > 0) return n;
    static const int FD[] = { STDERR_FILENO, STDOUT_FILENO, STDIN_FILENO };
    for (int i = 0; i < 3; i++) {
        struct winsize w;
        if (ioctl(FD[i], TIOCGWINSZ, &w) == 0 && w.ws_col && w.ws_row) return lines ? w.ws_row : w.ws_col;
    }
    return lines ? 24 : 80;
}

static int is(const char *name, const char *a, const char *b) {
    return !strcmp(name, a) || (b && !strcmp(name, b));
}

static int one(char **word, int n, int dumb) {
    const char *name = word[0];
    if (is(name, "cols", "co"))   { printf("%d\n", size_of(0)); return 0; }
    if (is(name, "lines", "li"))  { printf("%d\n", size_of(1)); return 0; }
    if (is(name, "colors", "Co")) { printf("%d\n", dumb ? -1 : 16); return 0; }
    if (!strcmp(name, "longname")) { fputs(dumb ? "a terminal with no functions" : "the SaunaOS console and Terminal", stdout); return 0; }
    if (is(name, "am", "am")) return 0;   // the cursor goes on to the next line by itself
    unsigned i = 0, count = sizeof TABLE / sizeof TABLE[0];
    while (i < count && !is(name, TABLE[i].name, TABLE[i].old)) i++;
    if (i == count) {
        fprintf(stderr, "tput: unknown capability '%s'\n", name);
        return TPUT_UNKNOWN;
    }
    if (!TABLE[i].does || (dumb && !TABLE[i].dumb)) return TPUT_LACKS;
    if (n - 1 < TABLE[i].params) return uargs_error(&PROG, "%s takes %d number%s", name, TABLE[i].params, TABLE[i].params > 1 ? "s" : "");
    int at = 1;
    for (const char *p = TABLE[i].does; *p; p++) {
        if (*p != '%') { putchar(*p); continue; }
        char *e;
        long v = strtol(word[at], &e, 10);
        if (e == word[at] || *e || v < 0 || v > 9999) return uargs_error(&PROG, "'%s' is not a number %s can take", word[at], name);
        at++;
        int back = *++p == 'b';
        if (*p == 'd') printf("%ld", v);
        else if (*p == 'i') printf("%ld", v + 1);
        else if (v < 8) printf("%ld", (back ? 40 : 30) + v);
        else if (v < 16) printf("%ld", (back ? 100 : 90) + v - 8);
        else printf("%d", back ? 49 : 39);   // a colour there is none of: the plain one
    }
    return 0;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    const char *term = o_term ? o_term : getenv("TERM");
    int dumb = term && !strcmp(term, "dumb"), status = 0;
    if (!o_stdin) {
        if (!a.argc) return uargs_error(&PROG, "no CAPABILITY given");
        status = one(a.argv, a.argc, dumb);
    } else {
        char *line = 0;
        size_t cap = 0;
        while (getline(&line, &cap, stdin) > 0) {
            char *word[4];
            int n = 0;
            for (char *w = strtok(line, " \t\n"); w && n < 4; w = strtok(0, " \t\n")) word[n++] = w;
            int rc = n ? one(word, n, dumb) : 0;
            if (rc > status) status = rc;
        }
        free(line);
    }
    return fflush(stdout) ? TPUT_USAGE : status;
}
