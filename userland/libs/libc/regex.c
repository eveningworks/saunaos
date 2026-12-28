// POSIX regular expressions -- a Thompson NFA, compiled and simulated.
//
// See userland/libs/libc/include/regex.h for the API and for what this
// deliberately does not implement. This file is the how.
//
// THE SHAPE, in three parts:
//
//   1. A recursive-descent parser over the pattern emits a PROGRAM --
//      a flat array of instructions, the same idea as a bytecode.
//      Jumps are RELATIVE, which is what makes `{n,m}` a memcpy of an
//      instruction range rather than a rewrite of every target in it.
//   2. regexec() runs that program as a Pike VM: a list of threads,
//      each a program counter plus capture slots, all advanced one
//      input byte at a time. A state already in the list is never
//      added twice, which is the entire reason this cannot blow up --
//      the thread list is bounded by the program length, so the work
//      is O(pattern x text) whatever the input.
//   3. A step is one CHARACTER, decoded as UTF-8: `.` is a whole letter
//      and never half of one. A class is a bitmap for ASCII, so `[a-z0-9_]`
//      and `[[:alpha:]]` cost one lookup, and ranges above it.
//
// WHY NOT BACKTRACKING, which is shorter to write: `(a*)*b` against
// thirty `a`s takes a backtracking engine longer than the age of the
// universe, and patterns arrive here from files and command lines. The
// NFA simulation has no such input. This is Thompson's 1968
// construction and Pike's simulation of it, which is also what RE2 and
// Go's regexp use and what Rob Pike wrote for sam.
#include <regex.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>
#include "kutf8.h"

// Bounds. The program and the classes GROW to fit the pattern; these
// are ceilings, and a pattern past one is REFUSED (REG_ESPACE) rather
// than truncated -- a truncated regex silently matches the wrong thing.
// The program's is what keeps `(a{255}){255}{255}` from duplicating
// itself into gigabytes, and regexec() allocates per instruction.
#define MAX_PROG   65536
#define MAX_GROUPS 9      // captured; POSIX requires at least 9 (later ones match uncaptured)
#define MAX_SLOTS  (2 * (MAX_GROUPS + 1))
#define MAX_CLASS  65535  // distinct bracket expressions; an inst's cls is 16 bits

enum {
    I_CHAR,   // match one character, x
    I_CLASS,  // match one character in classes[cls]
    I_SPLIT,  // try pc+x first, then pc+y
    I_JMP,    // pc += x
    I_SAVE,   // record the current position in slot x
    I_BOL,    // assert start of string (or line, under REG_NEWLINE)
    I_EOL,    // assert end of string (or line)
    I_WORDB,  // GNU's assertions: a word's edge, \b
    I_NWORDB, // not one, \B
    I_WORDL,  // a word starts here, \<
    I_WORDR,  // a word ends here, \>
    I_BUFL,   // the string's start, \`, whatever REG_NEWLINE says
    I_BUFR,   // its end, \'
    I_MATCH,
};

struct inst {
    uint8_t  op;
    uint16_t cls;
    int32_t  x, y;   // RELATIVE offsets; see the top comment
};

struct cset {
    uint8_t ascii[16];   // `negate` is already in it
    uint8_t negate;      // for the rest, which are looked up as they come
    uint8_t named;       // which NAMED ones hold letters above ASCII: a bit each
    int first, n;        // its ranges
};
struct range { uint32_t lo, hi; };

struct prog {
    struct inst *code;
    int len, cap;
    struct cset *classes;
    int nclass, class_cap;
    struct range *ranges;    // every class's, one after the other
    int nrange, range_cap;
    int ngroups;
    int cflags;
};

// ---- parser ---------------------------------------------------------

struct parser {
    const char *p;      // cursor
    const char *end;
    struct prog *prog;
    int ngroups;
    int err;
    int ere;            // REG_EXTENDED
    int icase;
    int at_start;       // nothing yet in this branch: where BRE's `^` is an anchor
    int asserted;       // the last atom was an assertion, which takes no repetition
};

// Room for k more instructions. A `struct inst *` into the program is
// stale after this: take it after the call.
static int reserve(struct parser *ps, int k) {
    struct prog *pr = ps->prog;
    if (pr->len + k <= pr->cap) return 0;
    if (pr->len + k > MAX_PROG) { ps->err = REG_ESPACE; return -1; }
    int cap = pr->cap ? pr->cap : 64;
    while (cap < pr->len + k) cap *= 2;
    if (cap > MAX_PROG) cap = MAX_PROG;
    struct inst *c = realloc(pr->code, (size_t)cap * sizeof *c);
    if (!c) { ps->err = REG_ESPACE; return -1; }
    pr->code = c;
    pr->cap = cap;
    return 0;
}

static int emit(struct parser *ps, uint8_t op, int32_t x, uint16_t cls) {
    if (reserve(ps, 1) < 0) return -1;
    int at = ps->prog->len++;
    struct inst *i = &ps->prog->code[at];
    i->op = op; i->cls = cls; i->x = x; i->y = 0;
    return at;
}

static void ascii_set(struct cset *c, uint32_t ch) { c->ascii[ch >> 3] |= (uint8_t)(1 << (ch & 7)); }

// The character at `p`, which has `left` bytes, and its length.
static uint32_t char_at(const char *p, size_t left, int *len) {
    if ((unsigned char)*p < 0x80) { *len = 1; return (unsigned char)*p; }
    return kutf8_decode(p, left > 4 ? 4 : (int)left, len);
}
static uint32_t next_char(struct parser *ps) {
    int len;
    uint32_t c = char_at(ps->p, (size_t)(ps->end - ps->p), &len);
    ps->p += len;
    return c;
}

// A pointer into classes is stale after this, as into the program.
static int new_class(struct parser *ps) {
    struct prog *pr = ps->prog;
    if (pr->nclass >= MAX_CLASS) { ps->err = REG_ESPACE; return -1; }
    if (pr->nclass == pr->class_cap) {
        int cap = pr->class_cap ? 2 * pr->class_cap : 8;
        if (cap > MAX_CLASS) cap = MAX_CLASS;
        struct cset *c = realloc(pr->classes, (size_t)cap * sizeof *c);
        if (!c) { ps->err = REG_ESPACE; return -1; }
        pr->classes = c;
        pr->class_cap = cap;
    }
    int idx = pr->nclass++;
    memset(&pr->classes[idx], 0, sizeof pr->classes[idx]);
    pr->classes[idx].first = pr->nrange;
    return idx;
}

// `lo` to `hi` into a class. ASCII is folded here, so matching it stays one
// lookup; above it, in_class() asks for both cases.
static int class_add(struct parser *ps, int idx, uint32_t lo, uint32_t hi) {
    struct prog *pr = ps->prog;
    struct cset *c = &pr->classes[idx];
    for (uint32_t ch = lo; ch <= hi && ch < 0x80; ch++) {
        ascii_set(c, ch);
        if (ps->icase) { ascii_set(c, (uint32_t)tolower((int)ch)); ascii_set(c, (uint32_t)toupper((int)ch)); }
    }
    if (hi < 0x80) return 0;
    if (pr->nrange == pr->range_cap) {
        int cap = pr->range_cap ? 2 * pr->range_cap : 8;
        struct range *r = realloc(pr->ranges, (size_t)cap * sizeof *r);
        if (!r) { ps->err = REG_ESPACE; return -1; }
        pr->ranges = r;
        pr->range_cap = cap;
    }
    pr->ranges[pr->nrange++] = (struct range){ lo, hi };
    c->n++;
    return 0;
}

enum { L_LETTER = 1, L_UPPER = 2, L_LOWER = 4, L_PRINT = 8 };   // a cset's `named`

static const struct { const char *name; int (*fn)(int); uint8_t above; } NAMED[] = {
    { "alpha", isalpha, L_LETTER }, { "digit", isdigit, 0 }, { "alnum", isalnum, L_LETTER },
    { "space", isspace, 0 }, { "upper", isupper, L_UPPER }, { "lower", islower, L_LOWER },
    { "punct", ispunct, 0 }, { "print", isprint, L_PRINT }, { "graph", isgraph, L_PRINT },
    { "cntrl", iscntrl, 0 }, { "blank", NULL, 0 }, { "xdigit", isxdigit, 0 },
};

static int in_class(const struct prog *pr, const struct cset *c, uint32_t ch) {
    if (ch < 0x80) return (c->ascii[ch >> 3] >> (ch & 7)) & 1;
    uint32_t up = kutf8_toupper(ch), low = kutf8_tolower(ch);
    int in = ((c->named & L_LETTER) && kutf8_isalnum(ch)) || ((c->named & L_UPPER) && low != ch) ||
             ((c->named & L_LOWER) && up != ch) || ((c->named & L_PRINT) && ch >= 0xA0);
    int fold = pr->cflags & REG_ICASE;
    for (int i = c->first; !in && i < c->first + c->n; i++) {
        const struct range *r = &pr->ranges[i];
        in = (ch >= r->lo && ch <= r->hi) ||
             (fold && ((up >= r->lo && up <= r->hi) || (low >= r->lo && low <= r->hi)));
    }
    return in != c->negate;
}

static int is_word(uint32_t c) { return c < 0x80 ? isalnum((int)c) || c == '_' : kutf8_isalnum(c); }

// Every character `want` says, of ASCII; the class's `negate` is put in.
static void class_done(struct cset *c, int negate) {
    c->negate = (uint8_t)negate;
    if (negate) for (int i = 0; i < 16; i++) c->ascii[i] = (uint8_t)~c->ascii[i];
}

// A character as it is, or either case of it.
static int emit_char(struct parser *ps, uint32_t c) {
    if (!ps->icase || (kutf8_toupper(c) == c && kutf8_tolower(c) == c)) return emit(ps, I_CHAR, (int32_t)c, 0);
    int idx = new_class(ps);
    if (idx < 0 || class_add(ps, idx, c, c) < 0) return -1;
    return emit(ps, I_CLASS, 0, (uint16_t)idx);
}

// One character of a bracket: itself, or `[.x.]` or `[=x=]`, which is how a
// script writes a hyphen it cannot misplace. The C locale has no longer ones.
static uint32_t bracket_char(struct parser *ps) {
    if (*ps->p != '[' || ps->end - ps->p < 2 || (ps->p[1] != '.' && ps->p[1] != '=')) return next_char(ps);
    char kind = ps->p[1];
    ps->p += 2;
    uint32_t c = ps->p < ps->end ? next_char(ps) : 0;
    if (ps->end - ps->p < 2 || ps->p[0] != kind || ps->p[1] != ']') { ps->err = REG_ECOLLATE; return 0; }
    ps->p += 2;
    return c;
}

// `[...]`. The cursor is just past '['. POSIX's awkward corners are all
// here: a ']' first in the set is a literal, a '-' first or last is a
// literal, and '^' first negates.
static int parse_bracket(struct parser *ps) {
    int idx = new_class(ps);
    if (idx < 0) return -1;
    int negate = 0;
    if (ps->p < ps->end && *ps->p == '^') { negate = 1; ps->p++; }

    int first = 1;
    for (;;) {
        if (ps->p >= ps->end) { ps->err = REG_EBRACK; return -1; }
        if (*ps->p == ']' && !first) { ps->p++; break; }
        first = 0;

        // [[:name:]]
        if (*ps->p == '[' && ps->p + 1 < ps->end && ps->p[1] == ':') {
            const char *s = ps->p + 2;
            const char *e = s;
            while (e < ps->end && *e != ':') e++;
            if (e + 1 >= ps->end || e[1] != ']') { ps->err = REG_ECTYPE; return -1; }
            size_t n = (size_t)(e - s);
            int found = 0;
            for (size_t k = 0; k < sizeof NAMED / sizeof NAMED[0]; k++) {
                if (strlen(NAMED[k].name) != n || memcmp(NAMED[k].name, s, n) != 0) continue;
                found = 1;
                // Either case, folded, is every letter.
                int (*fn)(int) = NAMED[k].fn;
                if (ps->icase && (fn == isupper || fn == islower)) fn = isalpha;
                struct cset *cs = &ps->prog->classes[idx];
                for (int c = 0; c < 0x80; c++)
                    if (fn ? fn(c) : (c == ' ' || c == '\t')) ascii_set(cs, (uint32_t)c);
                cs->named |= fn == isalpha ? L_LETTER : NAMED[k].above;
                break;
            }
            if (!found) { ps->err = REG_ECTYPE; return -1; }
            ps->p = e + 2;
            continue;
        }

        // A backslash in a bracket is an ordinary character, in POSIX and
        // in glibc: `[\]]` is a backslash, then a `]`.
        uint32_t lo = bracket_char(ps), hi = lo;
        if (!ps->err && ps->p + 1 < ps->end && *ps->p == '-' && ps->p[1] != ']') {
            ps->p++;
            hi = bracket_char(ps);
            if (!ps->err && hi < lo) { ps->err = REG_ERANGE; return -1; }
        }
        if (ps->err || class_add(ps, idx, lo, hi) < 0) return -1;
    }

    class_done(&ps->prog->classes[idx], negate);
    // A negated class never matches a newline under REG_NEWLINE --
    // POSIX says so, and it is what makes a line-oriented tool work
    // on a buffer that still has its separators in it.
    if (negate && (ps->prog->cflags & REG_NEWLINE)) ps->prog->classes[idx].ascii['\n' >> 3] &= (uint8_t)~(1 << ('\n' & 7));
    return idx;
}

static int parse_alt(struct parser *ps);

// Is `c` an operator in the current syntax? In BRE the repetition and
// grouping operators are spelled with a backslash, so this is the one
// place the two dialects actually differ.
static int at_group_open(struct parser *ps) {
    if (ps->ere) return *ps->p == '(';
    return *ps->p == '\\' && ps->p + 1 < ps->end && ps->p[1] == '(';
}
static int at_group_close(struct parser *ps) {
    if (ps->p >= ps->end) return 0;
    if (ps->ere) return *ps->p == ')';
    return *ps->p == '\\' && ps->p + 1 < ps->end && ps->p[1] == ')';
}
static int at_alternation(struct parser *ps) {
    if (ps->p >= ps->end) return 0;
    if (ps->ere) return *ps->p == '|';
    return *ps->p == '\\' && ps->p + 1 < ps->end && ps->p[1] == '|';
}
static int at_brace_open(struct parser *ps) {
    if (ps->p >= ps->end) return 0;
    if (ps->ere) return *ps->p == '{';
    return *ps->p == '\\' && ps->p + 1 < ps->end && ps->p[1] == '{';
}

// \w and \s, and \W and \S for what they are not (GNU's).
static int emit_named(struct parser *ps, char e) {
    int idx = new_class(ps);
    if (idx < 0) return -1;
    struct cset *cs = &ps->prog->classes[idx];
    int word = e == 'w' || e == 'W';
    for (uint32_t c = 0; c < 0x80; c++)
        if (word ? is_word(c) : isspace((int)c)) ascii_set(cs, c);
    if (word) cs->named = L_LETTER;
    class_done(cs, e == 'W' || e == 'S');
    return emit(ps, I_CLASS, 0, (uint16_t)idx);
}

static int assertion(char e) {
    switch (e) {
    case 'b':  return I_WORDB;
    case 'B':  return I_NWORDB;
    case '<':  return I_WORDL;
    case '>':  return I_WORDR;
    case '`':  return I_BUFL;
    case '\'': return I_BUFR;
    default:   return -1;
    }
}

// In BRE a `$` is an anchor only where a branch ends.
static int bre_branch_ends(struct parser *ps) {
    return ps->p >= ps->end || at_alternation(ps) || at_group_close(ps);
}

// One atom, leaving its code at [start, prog->len).
static int parse_atom(struct parser *ps) {
    if (ps->p >= ps->end) return ps->prog->len;
    int start = ps->prog->len, at_start = ps->at_start;
    ps->at_start = 0;
    ps->asserted = 0;

    if (at_group_open(ps)) {
        ps->p += ps->ere ? 1 : 2;
        // A group past MAX_GROUPS is matched but not captured: its slots
        // are past nslots, and an I_SAVE there is skipped.
        int g = ++ps->ngroups;
        if (emit(ps, I_SAVE, 0, 0) < 0) return -1;
        ps->prog->code[ps->prog->len - 1].x = 2 * g;
        if (parse_alt(ps) < 0) return -1;
        if (!at_group_close(ps)) { ps->err = REG_EPAREN; return -1; }
        ps->p += ps->ere ? 1 : 2;
        ps->at_start = 0;
        ps->asserted = 0;
        if (emit(ps, I_SAVE, 0, 0) < 0) return -1;
        ps->prog->code[ps->prog->len - 1].x = 2 * g + 1;
        return start;
    }

    char c = *ps->p;

    if (c == '[') {
        ps->p++;
        int idx = parse_bracket(ps);
        if (idx < 0) return -1;
        if (emit(ps, I_CLASS, 0, (uint16_t)idx) < 0) return -1;
        return start;
    }

    if (c == '.') {
        ps->p++;
        int idx = new_class(ps);
        if (idx < 0) return -1;
        if (ps->prog->cflags & REG_NEWLINE) ascii_set(&ps->prog->classes[idx], '\n');
        class_done(&ps->prog->classes[idx], 1);
        if (emit(ps, I_CLASS, 0, (uint16_t)idx) < 0) return -1;
        return start;
    }

    if (c == '\\') {
        if (ps->p + 1 >= ps->end) { ps->err = REG_EESCAPE; return -1; }
        char e = ps->p[1];
        // A back-reference is what an NFA fundamentally cannot do -- it
        // is the feature that makes matching NP-hard. Refused by name
        // rather than silently treated as a literal digit.
        if (e >= '1' && e <= '9') { ps->err = REG_ESUBREG; return -1; }
        ps->p++;
        uint32_t ch = next_char(ps);
        if (e == 'w' || e == 'W' || e == 's' || e == 'S') return emit_named(ps, e) < 0 ? -1 : start;
        int as = assertion(e);
        if (as >= 0) {
            ps->asserted = 1;
            return emit(ps, (uint8_t)as, 0, 0) < 0 ? -1 : start;
        }
        switch (e) {
        case 'n': ch = '\n'; break;
        case 't': ch = '\t'; break;
        case 'r': ch = '\r'; break;
        case 'f': ch = '\f'; break;
        case 'v': ch = '\v'; break;
        default:  break;
        }
        return emit_char(ps, ch) < 0 ? -1 : start;
    }

    // ERE: always an anchor. BRE: `^` where a branch starts, `$` where one
    // ends, and an ordinary character anywhere else.
    if (c == '^' && (ps->ere || at_start)) {
        ps->p++;
        ps->asserted = 1;
        return emit(ps, I_BOL, 0, 0) < 0 ? -1 : start;
    }
    if (c == '$') {
        ps->p++;
        if (ps->ere || bre_branch_ends(ps)) {
            ps->asserted = 1;
            return emit(ps, I_EOL, 0, 0) < 0 ? -1 : start;
        }
        return emit(ps, I_CHAR, '$', 0) < 0 ? -1 : start;
    }

    return emit_char(ps, next_char(ps)) < 0 ? -1 : start;
}

// Wrap [start, len) in the repetition `c` describes.
static int apply_repeat(struct parser *ps, int start, char kind) {
    int n = ps->prog->len - start;
    if (n <= 0) { ps->err = REG_BADRPT; return -1; }

    if (kind == '?') {
        // SPLIT over the atom.
        if (reserve(ps, 1) < 0) return -1;
        memmove(&ps->prog->code[start + 1], &ps->prog->code[start],
                (size_t)n * sizeof(struct inst));
        ps->prog->len++;
        struct inst *sp = &ps->prog->code[start];
        sp->op = I_SPLIT; sp->cls = 0;
        sp->x = 1;        // into the atom
        sp->y = n + 1;    // past it
        return 0;
    }
    if (kind == '*') {
        if (reserve(ps, 2) < 0) return -1;
        memmove(&ps->prog->code[start + 1], &ps->prog->code[start],
                (size_t)n * sizeof(struct inst));
        ps->prog->len += 2;
        struct inst *sp = &ps->prog->code[start];
        sp->op = I_SPLIT; sp->cls = 0;
        sp->x = 1; sp->y = n + 2;
        struct inst *jp = &ps->prog->code[start + 1 + n];
        jp->op = I_JMP; jp->cls = 0;
        jp->x = -(n + 1); jp->y = 0;
        return 0;
    }
    if (kind == '+') {
        // atom, then SPLIT back.
        if (emit(ps, I_SPLIT, 0, 0) < 0) return -1;
        struct inst *sp = &ps->prog->code[ps->prog->len - 1];
        sp->x = -n; sp->y = 1;
        return 0;
    }
    ps->err = REG_BADRPT;
    return -1;
}

// `{n,m}` / `{n,}` / `{,m}` / `{n}` by duplication: a memcpy, because jumps
// are RELATIVE. With absolute targets every jump in the copy would need
// rewriting, which is what `{n,m}` implementations are famous for getting wrong.
static int apply_interval(struct parser *ps, int start) {
    ps->p += ps->ere ? 1 : 2;   // past '{' or '\{'
    int lo = 0, hi = -1, digits = 0;
    while (ps->p < ps->end && isdigit((unsigned char)*ps->p)) {
        lo = lo * 10 + (*ps->p++ - '0');
        digits++;
        if (lo > 255) { ps->err = REG_BADBR; return -1; }
    }
    if (!digits && (ps->p >= ps->end || *ps->p != ',')) { ps->err = REG_BADBR; return -1; }
    if (ps->p < ps->end && *ps->p == ',') {
        ps->p++;
        if (ps->p < ps->end && isdigit((unsigned char)*ps->p)) {
            hi = 0;
            while (ps->p < ps->end && isdigit((unsigned char)*ps->p)) {
                hi = hi * 10 + (*ps->p++ - '0');
                if (hi > 255) { ps->err = REG_BADBR; return -1; }
            }
        }
    } else {
        hi = lo;
    }
    int closed = 0;
    if (ps->ere) {
        if (ps->p < ps->end && *ps->p == '}') { ps->p++; closed = 1; }
    } else if (ps->p + 1 < ps->end && *ps->p == '\\' && ps->p[1] == '}') {
        ps->p += 2; closed = 1;
    }
    if (!closed) { ps->err = REG_EBRACE; return -1; }
    if (hi >= 0 && hi < lo) { ps->err = REG_BADBR; return -1; }

    int n = ps->prog->len - start;
    if (n <= 0) { ps->err = REG_BADRPT; return -1; }

    // Keep one pristine copy of the atom to duplicate from. It is at
    // [start, start+n) and the program is rebuilt after it.
    struct inst *atom = malloc((size_t)n * sizeof(struct inst));
    if (!atom) { ps->err = REG_ESPACE; return -1; }
    memcpy(atom, &ps->prog->code[start], (size_t)n * sizeof(struct inst));
    ps->prog->len = start;

    int rc = 0;
    for (int i = 0; i < lo && !rc; i++) {
        if (reserve(ps, n) < 0) { rc = -1; break; }
        memcpy(&ps->prog->code[ps->prog->len], atom, (size_t)n * sizeof(struct inst));
        ps->prog->len += n;
    }
    if (!rc && hi < 0) {
        // {n,} -- one more copy under a star.
        int s = ps->prog->len;
        if (reserve(ps, n) < 0) { rc = -1; }
        else {
            memcpy(&ps->prog->code[ps->prog->len], atom, (size_t)n * sizeof(struct inst));
            ps->prog->len += n;
            rc = apply_repeat(ps, s, '*');
        }
    } else if (!rc) {
        for (int i = lo; i < hi && !rc; i++) {
            int s = ps->prog->len;
            if (reserve(ps, n) < 0) { rc = -1; break; }
            memcpy(&ps->prog->code[ps->prog->len], atom, (size_t)n * sizeof(struct inst));
            ps->prog->len += n;
            rc = apply_repeat(ps, s, '?');
        }
    }
    free(atom);
    return rc;
}

static int parse_piece(struct parser *ps) {
    // A repetition operator with nothing to repeat. POSIX calls this
    // undefined in ERE; treating it as a literal (which is what falling
    // through to parse_atom does) means `*abc` silently searches for a
    // string containing an asterisk. Refuse instead -- a parser rejects
    // rather than guesses.
    //
    // BRE is the exception and it is not an inconsistency: there, `*`
    // at the start of a branch, or after the `^` that starts one, IS a
    // literal by specification, so nothing is being guessed.
    if (ps->ere && ps->p < ps->end &&
        (*ps->p == '*' || *ps->p == '+' || *ps->p == '?')) {
        ps->err = REG_BADRPT;
        return -1;
    }
    int start = parse_atom(ps);
    if (start < 0) return -1;
    if (ps->asserted && !ps->ere) return 0;   // BRE's `^*` is an anchor and a literal `*`
    for (;;) {
        if (ps->p >= ps->end) return 0;
        char c = *ps->p;
        if (ps->ere && (c == '*' || c == '+' || c == '?')) {
            ps->p++;
            if (apply_repeat(ps, start, c) < 0) return -1;
            continue;
        }
        if (!ps->ere && c == '*') {
            ps->p++;
            if (apply_repeat(ps, start, '*') < 0) return -1;
            continue;
        }
        if (!ps->ere && c == '\\' && ps->p + 1 < ps->end && (ps->p[1] == '+' || ps->p[1] == '?')) {
            ps->p += 2;       // GNU's
            if (apply_repeat(ps, start, ps->p[-1]) < 0) return -1;
            continue;
        }
        if (at_brace_open(ps)) {
            if (apply_interval(ps, start) < 0) return -1;
            continue;
        }
        return 0;
    }
}

static int parse_concat(struct parser *ps) {
    ps->at_start = 1;
    while (ps->p < ps->end && !at_alternation(ps) && !at_group_close(ps)) {
        if (parse_piece(ps) < 0) return -1;
    }
    return 0;
}

static int parse_alt(struct parser *ps) {
    int start = ps->prog->len;
    if (parse_concat(ps) < 0) return -1;
    while (at_alternation(ps)) {
        ps->p += ps->ere ? 1 : 2;
        int left = ps->prog->len - start;
        // SPLIT before the left arm, JMP after it, then the right arm.
        if (reserve(ps, 2) < 0) return -1;
        memmove(&ps->prog->code[start + 1], &ps->prog->code[start],
                (size_t)left * sizeof(struct inst));
        ps->prog->len++;
        struct inst *sp = &ps->prog->code[start];
        sp->op = I_SPLIT; sp->cls = 0;
        sp->x = 1; sp->y = left + 2;
        int jat = emit(ps, I_JMP, 0, 0);
        if (jat < 0) return -1;
        if (parse_concat(ps) < 0) return -1;
        ps->prog->code[jat].x = ps->prog->len - jat;
    }
    return 0;
}

// ---- the VM ---------------------------------------------------------

struct thread { int pc; int caps[MAX_SLOTS]; };

struct tlist {
    struct thread *t;
    int n;
    int *seen;     // pc -> generation, for O(1) dedup
    int gen;
};

// Work the closure has left: a pc to visit, or (pc < 0) a slot to put back.
struct todo { int pc, slot, old; };

struct vm {
    const struct prog *prog;
    const char *s;
    size_t len;
    int before;          // the character before s[0], -1 for none: what \b and ^ see there
    int eflags;
    int nslots;
    struct todo *stack;  // explicit, so epsilon closure is not recursive
};

// The character ending at byte `at` of `s`.
static int char_before(const char *s, size_t at) {
    int len, back = at < 4 ? (int)at : 4;
    const char *from = s + at - back;
    int start = kutf8_prev(from, back);
    return (int)char_at(from + start, (size_t)(back - start), &len);
}

static int word_at(int c) { return c >= 0 && is_word((uint32_t)c); }

// Does the assertion `op` hold at `sp`?
static int holds(const struct vm *vm, int op, size_t sp) {
    int len, prev = sp > 0 ? char_before(vm->s, sp) : vm->before;
    int next = sp < vm->len ? (int)char_at(vm->s + sp, vm->len - sp, &len) : -1;
    int lines = vm->prog->cflags & REG_NEWLINE;
    int first = sp == 0 && !(vm->eflags & REG_NOTBOL), last = sp == vm->len && !(vm->eflags & REG_NOTEOL);
    switch (op) {
    case I_BOL:    return first || (lines && prev == '\n');
    case I_EOL:    return last || (lines && next == '\n');
    case I_BUFL:   return first;
    case I_BUFR:   return last;
    case I_WORDB:  return word_at(prev) != word_at(next);
    case I_NWORDB: return word_at(prev) == word_at(next);
    case I_WORDL:  return !word_at(prev) && word_at(next);
    default:       return word_at(prev) && !word_at(next);
    }
}

// Adds `pc` and everything reachable from it through epsilon
// transitions. ITERATIVE ON PURPOSE: the recursive form is the obvious
// one and its depth is the program length, against a 2 KiB ring-3 frame
// budget -- a 2000-instruction pattern would walk off the stack.
//
// `caps` is one array the branches share, so what an I_SAVE sets is put
// back once everything after it has been followed: the branch beside it
// must not see a group it never entered.
static void addthread(struct vm *vm, struct tlist *l, int pc, int *caps, size_t sp) {
    int top = 0;
    vm->stack[top++] = (struct todo){ pc, 0, 0 };
    while (top > 0) {
        struct todo t = vm->stack[--top];
        if (t.pc < 0) { caps[t.slot] = t.old; continue; }
        if (t.pc >= vm->prog->len || l->seen[t.pc] == l->gen) continue;
        l->seen[t.pc] = l->gen;

        const struct inst *in = &vm->prog->code[t.pc];
        switch (in->op) {
        case I_JMP:
            vm->stack[top++] = (struct todo){ t.pc + in->x, 0, 0 };
            break;
        case I_SPLIT:
            // y pushed first so x is popped first -- x is the preferred
            // branch, and preference is what makes `a*` greedy.
            vm->stack[top++] = (struct todo){ t.pc + in->y, 0, 0 };
            vm->stack[top++] = (struct todo){ t.pc + in->x, 0, 0 };
            break;
        case I_SAVE:
            if (in->x < vm->nslots) {
                vm->stack[top++] = (struct todo){ -1, in->x, caps[in->x] };
                caps[in->x] = (int)sp;
            }
            vm->stack[top++] = (struct todo){ t.pc + 1, 0, 0 };
            break;
        case I_CHAR: case I_CLASS: case I_MATCH: {
            struct thread *th = &l->t[l->n++];
            th->pc = t.pc;
            memcpy(th->caps, caps, sizeof(int) * (size_t)vm->nslots);
            break;
        }
        default:
            if (holds(vm, in->op, sp)) vm->stack[top++] = (struct todo){ t.pc + 1, 0, 0 };
            break;
        }
    }
}

// ---- the API --------------------------------------------------------

int regcomp(regex_t *preg, const char *pattern, int cflags) {
    if (!preg || !pattern) return REG_BADPAT;
    preg->re_prog = NULL;
    preg->re_nsub = 0;

    struct prog *pr = calloc(1, sizeof *pr);
    if (!pr) return REG_ESPACE;
    pr->cflags = cflags;

    struct parser ps = {
        .p = pattern, .end = pattern + strlen(pattern), .prog = pr,
        .ngroups = 0, .err = 0,
        .ere = (cflags & REG_EXTENDED) != 0,
        .icase = (cflags & REG_ICASE) != 0,
    };

    // Slot 0/1 are the whole match.
    if (emit(&ps, I_SAVE, 0, 0) >= 0) pr->code[pr->len - 1].x = 0;
    if (!ps.err) parse_alt(&ps);
    if (!ps.err && ps.p < ps.end) {
        // Left over input means an unbalanced ')' -- parse_concat stops
        // at one and nothing above it consumed it.
        ps.err = REG_EPAREN;
    }
    if (!ps.err) {
        if (emit(&ps, I_SAVE, 0, 0) >= 0) pr->code[pr->len - 1].x = 1;
    }
    if (!ps.err) emit(&ps, I_MATCH, 0, 0);

    if (ps.err) {
        free(pr->code); free(pr->classes); free(pr->ranges); free(pr);
        return ps.err;
    }

    pr->ngroups = ps.ngroups;
    preg->re_nsub = (size_t)ps.ngroups;
    preg->re_prog = pr;
    return 0;
}

void regfree(regex_t *preg) {
    if (!preg || !preg->re_prog) return;
    struct prog *pr = preg->re_prog;
    free(pr->code);
    free(pr->classes);
    free(pr->ranges);
    free(pr);
    preg->re_prog = NULL;
    preg->re_nsub = 0;
}

int regexec(const regex_t *preg, const char *string,
            size_t nmatch, regmatch_t pmatch[], int eflags) {
    if (!preg || !preg->re_prog || !string) return REG_NOMATCH;
    const struct prog *pr = preg->re_prog;

    // Only the groups somebody asked for are followed.
    int nslots = 2;
    if (pmatch && nmatch > 1 && !(pr->cflags & REG_NOSUB))
        nslots = 2 * (int)(nmatch < (size_t)pr->ngroups + 1 ? nmatch : (size_t)pr->ngroups + 1);
    if (nslots > MAX_SLOTS) nslots = MAX_SLOTS;

    size_t base = 0, len;
    if (eflags & REG_STARTEND) {
        if (!pmatch || pmatch[0].rm_so < 0 || pmatch[0].rm_eo < pmatch[0].rm_so) return REG_NOMATCH;
        base = (size_t)pmatch[0].rm_so;
        len = (size_t)pmatch[0].rm_eo - base;
        string += base;
    } else {
        len = strlen(string);
    }
    size_t n = (size_t)pr->len;
    struct tlist a = {0}, b = {0};
    a.t = calloc(n, sizeof(struct thread));
    b.t = calloc(n, sizeof(struct thread));
    a.seen = calloc(n, sizeof(int));
    b.seen = calloc(n, sizeof(int));
    struct todo *stack = calloc(2 * n + 2, sizeof *stack);   // a state is visited once, and leaves two at most
    int caps[MAX_SLOTS];
    if (!a.t || !b.t || !a.seen || !b.seen || !stack) {
        free(a.t); free(b.t); free(a.seen); free(b.seen); free(stack);
        return REG_ESPACE;
    }

    // A search going on from inside a line (REG_NOTBOL with REG_STARTEND)
    // still sees the character it goes on after, as FreeBSD's does.
    int before = base > 0 && (eflags & REG_NOTBOL) ? char_before(string - base, base) : -1;
    struct vm vm = { .prog = pr, .s = string, .len = len, .before = before,
                     .eflags = eflags, .nslots = nslots, .stack = stack };

    int matched = 0;
    int best[MAX_SLOTS];
    for (int i = 0; i < MAX_SLOTS; i++) best[i] = -1;

    struct tlist *clist = &a, *nlist = &b;
    clist->n = 0; clist->gen = 1;
    nlist->gen = 1;

    int step;
    for (size_t sp = 0; ; sp += (size_t)step) {
        // A new start position is only worth trying while nothing has
        // matched yet. Once something has, every later start is further
        // right and cannot be leftmost -- which is what makes the
        // overall match LEFTMOST, and stopping here rather than at the
        // first MATCH is what keeps it LONGEST.
        if (!matched) {
            for (int i = 0; i < MAX_SLOTS; i++) caps[i] = -1;
            addthread(&vm, clist, 0, caps, sp);
        }
        if (clist->n == 0 && matched) break;
        if (clist->n == 0 && sp > len) break;

        nlist->n = 0;
        nlist->gen++;
        step = 1;
        int64_t ch = sp < len ? (int64_t)char_at(string + sp, len - sp, &step) : -1;

        for (int i = 0; i < clist->n; i++) {
            struct thread *th = &clist->t[i];
            const struct inst *in = &pr->code[th->pc];
            switch (in->op) {
            case I_CHAR:
                if (ch == in->x)
                    addthread(&vm, nlist, th->pc + 1, th->caps, sp + (size_t)step);
                break;
            case I_CLASS:
                if (ch >= 0 && in_class(pr, &pr->classes[in->cls], (uint32_t)ch))
                    addthread(&vm, nlist, th->pc + 1, th->caps, sp + (size_t)step);
                break;
            case I_MATCH:
                // Leftmost-longest: a match starting earlier always
                // wins; at the same start, a longer one does.
                if (!matched || th->caps[0] < best[0] ||
                    (th->caps[0] == best[0] && th->caps[1] > best[1])) {
                    memcpy(best, th->caps, sizeof(int) * (size_t)nslots);
                    matched = 1;
                }
                break;
            default:
                break;
            }
        }

        struct tlist *tmp = clist; clist = nlist; nlist = tmp;
        if (sp >= len) break;
    }

    free(a.t); free(b.t); free(a.seen); free(b.seen); free(stack);

    if (!matched) return REG_NOMATCH;
    if (pmatch && nmatch > 0 && !(pr->cflags & REG_NOSUB)) {
        for (size_t i = 0; i < nmatch; i++) {
            int so = (2 * i < (size_t)nslots) ? best[2 * i] : -1;
            int eo = (2 * i + 1 < (size_t)nslots) ? best[2 * i + 1] : -1;
            pmatch[i].rm_so = so < 0 ? -1 : so + (regoff_t)base;
            pmatch[i].rm_eo = eo < 0 ? -1 : eo + (regoff_t)base;
        }
    }
    return 0;
}

static const char *ERRTEXT[] = {
    [0]            = "success",
    [REG_NOMATCH]  = "no match",
    [REG_BADPAT]   = "invalid regular expression",
    [REG_ECOLLATE] = "invalid collating element",
    [REG_ECTYPE]   = "invalid character class name",
    [REG_EESCAPE]  = "trailing backslash",
    [REG_ESUBREG]  = "a back-reference (\\1) in a pattern is not supported",
    [REG_EBRACK]   = "unmatched [",
    [REG_EPAREN]   = "unmatched ( or )",
    [REG_EBRACE]   = "unmatched { or }",
    [REG_BADBR]    = "invalid repetition count",
    [REG_ERANGE]   = "invalid range end",
    [REG_ESPACE]   = "regex too big",
    [REG_BADRPT]   = "repetition operator with nothing to repeat",
};

size_t regerror(int errcode, const regex_t *preg, char *errbuf, size_t errbuf_size) {
    (void)preg;
    const char *msg = "unknown error";
    if (errcode >= 0 && errcode < (int)(sizeof ERRTEXT / sizeof ERRTEXT[0]) && ERRTEXT[errcode])
        msg = ERRTEXT[errcode];
    size_t need = strlen(msg) + 1;
    if (errbuf && errbuf_size > 0) {
        size_t n = need <= errbuf_size ? need - 1 : errbuf_size - 1;
        memcpy(errbuf, msg, n);
        errbuf[n] = '\0';
    }
    return need;
}
