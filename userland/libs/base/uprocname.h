#ifndef ULIB_UPROCNAME_H
#define ULIB_UPROCNAME_H

// The running processes a NAME picks out -- what killall, pkill and pgrep
// share, so what pgrep prints is what pkill signals.
//
// Processes only: a thread, a zombie, a kernel thread ("[vt]") and the
// caller itself are never in the answer.
//
// THE KERNEL KEEPS PROC_NAME_MAX - 1 BYTES OF A NAME, so an exact name
// longer than that is compared as far as it goes.
#include <regex.h>
#include "proc_info.h"

#ifdef __cplusplus
extern "C" {
#endif

struct uprocname_want {
    const char *name;     // the whole name, or NULL
    const regex_t *re;    // ...or a pattern found in it, or NULL
    int icase;            // for `name`; a regex has REG_ICASE
    int by_user;          // only `uid`'s processes
    uint32_t uid;
};

// The matches in pid order in a malloc'd *out, and how many; -1 out of memory.
int uprocname_find(const struct uprocname_want *w, struct proc_info **out);

// Compiles pgrep's PATTERN, an extended regular expression; `whole` is -x.
// NULL, or what is wrong with it.
const char *uprocname_regex(regex_t *re, const char *pattern, int whole, int icase);

// An account's name or number: 1 and *uid, or 0.
int uprocname_user(const char *who, uint32_t *uid);

// A leading `-SIGNAL` ("-9", "-KILL"), which an option table cannot hold,
// taken out of argv: the signal, 0 when there is none. An argument that
// is neither a signal nor an option is left for the table to refuse.
int uprocname_dash_signal(int *argc, char **argv);

#ifdef __cplusplus
}
#endif

#endif
