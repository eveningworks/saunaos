#ifndef TOSH_INTERNAL_H
#define TOSH_INTERNAL_H

// What tosh.c (running a line) and tosh_lex.c (reading and expanding
// one) share. Neither half is an API of its own.

#include "base/tosh.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    T_WORD, T_PIPE, T_IN, T_OUT, T_APPEND, T_AMP, T_SEMI, T_AND, T_OR,
    T_LPAREN, T_RPAREN,   // `( list )`, a subshell
};

static inline int tosh_is_redir(int kind) {
    return kind == T_IN || kind == T_OUT || kind == T_APPEND;
}

void tosh_emit(struct tosh *sh, const char *s);

// Splits `line` into sh->toks, with aliases replaced as they are read.
// Returns the token count, or -1 after saying why.
int tosh_lex(struct tosh *sh, const char *line);
void tosh_toks_free(struct tosh *sh);

// A growable, NULL-terminated vector of allocated strings.
struct tosh_argv {
    char **v;
    int n, cap;
};
int  tosh_argv_push(struct tosh_argv *a, char *s);   // takes `s`; 0 out of memory
void tosh_argv_free(struct tosh_argv *a);

// Expands one word as typed: `~`, `$NAME`/`${NAME}`/`$?`, then quote
// removal. TOSH_X_FIELDS also splits an unquoted expansion at blanks and
// globs each field (POSIX's order); TOSH_X_ONE keeps one string, for an
// assignment's value and a redirection's file. Appends to `out`; -1
// after saying why.
enum { TOSH_X_FIELDS, TOSH_X_ONE };
int tosh_expand(struct tosh *sh, const char *raw, int mode, struct tosh_argv *out);

// The length of NAME when `raw` is `NAME=...` with NAME a valid,
// unquoted identifier, else 0.
int tosh_assign_len(const char *raw);
int tosh_valid_name(const char *s, int len);

const char *tosh_alias_get(const struct tosh *sh, const char *name);
int  tosh_alias_set(struct tosh *sh, const char *name, int nlen, const char *value);
int  tosh_alias_unset(struct tosh *sh, const char *name);
void tosh_alias_clear(struct tosh *sh);

#ifdef __cplusplus
}
#endif

#endif
