#ifndef ULIB_UFILECMD_H
#define ULIB_UFILECMD_H

// ufilecmd -- what `cp` and `mv` share above the copy engine
// (base/ufileop.h): several sources into one folder, and -i, -n and -v.

#include "base/ufileop.h"

#ifdef __cplusplus
extern "C" {
#endif

struct ufilecmd {
    const char *name;       // "cp": what its messages start with
    // The options as uargs leaves them, 0 or a position: of -i and -n the
    // LAST on the line wins, as in coreutils.
    int ask, keep, verbose;
    int attrs;              // UFILEOP_KEEP_*: what a copy takes from its source
    // ufileop_copy or ufileop_move.
    int (*one)(const char *src, const char *dst, struct ufileop *s,
               const struct ufileop_policy *p);
    // Says why one source cannot be done and answers 1, before anything
    // is touched; NULL for no refusals beyond the engine's.
    int (*refuse)(const char *src, const char *dst);
    int failed;             // the module's own
    struct ufileop op;      // ditto -- tens of KB, so at file scope
};

// `arg[0 .. n-2]` into or onto `arg[n-1]`, which must be a folder when
// there is more than one source. The program's exit status.
int ufilecmd_run(struct ufilecmd *c, char *const *arg, int n);

#ifdef __cplusplus
}
#endif

#endif
