#ifndef _REGEX_H
#define _REGEX_H

// POSIX regular expressions for tolibc.
//
// WHY THIS IS IN THE LIBRARY AND NOT INSIDE /bin/grep. tolibc's bar is
// the OPPOSITE of the rest of this project (see docs/design/libc-design.md):
// complete rather than second-real-caller, because its audience is code
// not yet written. `grep`, `sed`, `expr` and the pager's search share it.
//
// THE ENGINE IS A THOMPSON NFA, SIMULATED. It tracks a SET of active
// states rather than backtracking, so matching is O(pattern x text) and
// there is no input that makes it explode -- `(a*)*b` against a long
// run of `a` is linear here and is the classic catastrophic case for a
// backtracking engine. That property is the reason for the choice: a
// regex is attacker-shaped data in exactly the way a font file is, and
// this one is fed strings from files and pipes.
//
// WHAT IT DOES NOT DO, stated rather than discovered:
//
//   - **Submatch positions are not full POSIX.** The overall match
//     (pmatch[0]) is leftmost-longest, which is POSIX's rule. Group
//     positions come from whichever thread produced that match, which
//     is leftmost-first (Perl's rule) where the two disagree:
//     `(v|version)(.*)` puts "v" in the first group. glibc, GNU sed and
//     bash answer the same, and scripts are written against those.
//   - **No back-references** (`\1` inside a pattern). They are what
//     makes matching NP-hard and are precisely what an NFA cannot do;
//     POSIX puts them in BRE only, and regcomp() reports REG_ESUBREG.
//   - **Collating elements and equivalence classes of ONE character
//     only** (`[[.-.]]`, `[[=a=]]`): no locale here has longer ones.
//
// A CHARACTER IS UTF-8's, whatever setlocale() was told: `.` matches a
// whole letter and `[à-ö]` is a range of code points. A byte that starts
// no sequence is one character, its Latin-1 letter (api/kutf8.h), so
// nothing in a binary file goes unmatched.

#include <stddef.h>
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef ptrdiff_t regoff_t;

typedef struct {
    size_t re_nsub;   // number of parenthesised subexpressions
    void  *re_prog;   // opaque compiled program -- regfree() owns it
} regex_t;

typedef struct {
    regoff_t rm_so;   // byte offset of the match start, -1 if unset
    regoff_t rm_eo;   // byte offset one past the match end
} regmatch_t;

// regcomp() cflags
#define REG_EXTENDED 0x01 // ERE rather than BRE -- see the note below
#define REG_ICASE    0x02 // case-insensitive
#define REG_NOSUB    0x04 // report match/no-match only; ignore pmatch
#define REG_NEWLINE  0x08 // '.' and a negated class do not match '\n',
                          // and ^/$ anchor at embedded newlines too

// regexec() eflags
#define REG_NOTBOL   0x01 // the string's start is not a line start
#define REG_NOTEOL   0x02 // the string's end is not a line end
// The string is the bytes from pmatch[0].rm_so to pmatch[0].rm_eo, both set
// by the CALLER, and need not end in a NUL -- BSD's and glibc's extension.
// Offsets come back from `string`. What makes finding EVERY match in a long
// line linear: without it each call measures the rest of the line first.
// `^` matches at rm_so unless REG_NOTBOL is given (BSD's reading); with it,
// `\b` still sees the character before rm_so.
#define REG_STARTEND 0x04

// Return codes. REG_NOMATCH is 1 rather than 0 because 0 is success.
#define REG_NOMATCH   1
#define REG_BADPAT    2
#define REG_ECOLLATE  3
#define REG_ECTYPE    4
#define REG_EESCAPE   5
#define REG_ESUBREG   6
#define REG_EBRACK    7
#define REG_EPAREN    8
#define REG_EBRACE    9
#define REG_BADBR    10
#define REG_ERANGE   11
#define REG_ESPACE   12
#define REG_BADRPT   13

// BRE vs ERE, since the difference is pure lexis and trips everyone:
// without REG_EXTENDED, `( ) { } | + ?` are ORDINARY characters, and it is
// `\( \) \{ \} \| \+ \?` that group, count and choose (the last three
// GNU's). With it, those are the operators and a backslash makes them
// literal. `grep`, `sed` and `expr` are BRE unless told -E.
//
// In BRE `^` is an anchor where a branch starts (the pattern, after `\(`
// or `\|`), `$` where one ends, and either is a literal elsewhere; a `*`
// with nothing before it is a literal too. GNU's \w \W \s \S \b \B \< \>
// \` and \' are in both, and a backslash in a bracket is a backslash.
int    regcomp(regex_t *preg, const char *pattern, int cflags);
int    regexec(const regex_t *preg, const char *string,
               size_t nmatch, regmatch_t pmatch[], int eflags);
size_t regerror(int errcode, const regex_t *preg, char *errbuf, size_t errbuf_size);
void   regfree(regex_t *preg);

#ifdef __cplusplus
}
#endif

#endif
