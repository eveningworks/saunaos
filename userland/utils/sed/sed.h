// The parts of /bin/sed: script.c turns the script into `struct cmd`s,
// run.c runs them over the lines, sed.c has the options, the input files
// and the outputs.
#ifndef SED_H
#define SED_H
#include <regex.h>
#include <stddef.h>
#include <stdio.h>
#include "base/uappend.h"

struct rx {
    regex_t re;
    char *text;          // as written, for a message
};

// A place lines are written to. `missing`: the last line written had no
// newline (the input's last line had none), so one is owed before more.
struct out {
    FILE *f;
    const char *name;
    int missing;
    struct out *next;    // `w` files: one per name, however often it is named
};

enum addr_kind {
    A_NONE,
    A_LINE,    // n
    A_LAST,    // $
    A_RE,      // /re/; rx NULL is the empty one, the last regex used
    A_STEP,    // first~step: n, step
    A_ZERO,    // 0,/re/: a range already open at the first line
    A_PLUS,    // addr1,+n
    A_MULT,    // addr1,~n
};
struct addr { enum addr_kind kind; unsigned long n, step; struct rx *rx; };

// One piece of a replacement: text, a group, or a change of case.
struct part {
    enum { P_TEXT, P_GROUP, P_CASE } kind;
    char *text;
    size_t len;
    int group;
    char how;            // P_CASE: one of U L E u l
};

struct subst {
    struct rx *rx;       // NULL: the last regex used
    struct part *part;
    int nparts, cap;
    int most;            // the highest group named
    int global, print;
    unsigned long nth;   // replace from this match on; 1 unless a number was given
    struct out *to;      // the `w` flag
};

struct pair { char from[4], to[4]; int nfrom, nto; };   // one character of `y`

struct cmd {
    struct addr a1, a2;
    int negate;
    char name;
    enum { R_CLOSED, R_OPEN, R_DONE } range;   // R_DONE: a line-numbered one, over for good
    unsigned long end;   // the open range's last line, by A_LINE, A_PLUS and A_MULT
    char *text;          // a i c: the text; r R w W: the file; b t T: the label
    size_t len;
    int to;              // b t T {: the command to go on at
    long num;            // q Q: the exit status; l: the width
    struct subst *s;
    struct pair *y;
    int ny;
    struct out *out;     // w W
};

struct script { struct cmd *c; int n, cap; };

struct settings {
    int quiet, ere, separate, unbuffered, in_place;
    const char *suffix;  // -i's
    char delim;          // '\n', or NUL with -z
    long width;          // l's
};
extern struct settings g_set;

// Every fatal error: "sed: " and the message, then exit(status).
void die(int status, const char *fmt, ...) __attribute__((format(printf, 2, 3), noreturn));
#define SED_BAD_SCRIPT 1
#define SED_NO_INPUT   2   // a file could not be read; the rest still are
#define SED_IO         4

void *must(void *p);     // the allocation, or die

// script.c
void script_parse(struct script *s, const char *text, size_t len);

// run.c: the exit status.
int script_run(struct script *s);

// sed.c: the input, and where output goes.
extern struct out *g_out;               // standard output, or -i's new file
extern unsigned long g_line;
extern const char *g_name;              // the current line's file
int input_line(struct k_text *line, int *chomped);   // appended; 0 at the end
int input_is_last(void);
struct out *out_named(const char *name);
void out_write(struct out *o, const char *s, size_t n, int newline);
void out_text(struct out *o, const char *s, size_t n);   // no newline of its own
void out_flush(struct out *o);
#endif
