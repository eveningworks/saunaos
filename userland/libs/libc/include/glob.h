#ifndef _GLOB_H
#define _GLOB_H

// POSIX pathname expansion for tolibc: `/bin/*.c` becomes the names that
// exist, sorted. Each component is matched by fnmatch() with
// FNM_PERIOD, so `*` never picks up a hidden file -- a leading `.` has
// to be written -- and `.` and `..` are never matched, only written
// (bash 5.2's globskipdots), so `.*` does not include the parent folder.
// An error or no match leaves nothing to free.
//
// The flag and error values are glibc's. glob_t has POSIX's three
// fields and no others: GNU's alternate-directory hooks are not here.

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    size_t gl_pathc;   // matches, not counting the gl_offs empty slots
    char **gl_pathv;   // gl_offs NULLs, the matches, a NULL
    size_t gl_offs;    // with GLOB_DOOFFS: NULLs reserved at the front
} glob_t;

#define GLOB_ERR      (1 << 0)  // stop at a directory that cannot be read
#define GLOB_MARK     (1 << 1)  // a `/` after each directory
#define GLOB_NOSORT   (1 << 2)
#define GLOB_DOOFFS   (1 << 3)
#define GLOB_NOCHECK  (1 << 4)  // no match: the pattern itself
#define GLOB_APPEND   (1 << 5)  // add to an earlier call's results
#define GLOB_NOESCAPE (1 << 6)

#define GLOB_NOSPACE  1
#define GLOB_ABORTED  2
#define GLOB_NOMATCH  3

// 0 or one of the errors above. `errfunc`, when given, hears about each
// directory that could not be opened; a nonzero answer from it stops
// the walk with GLOB_ABORTED, as GLOB_ERR does.
int glob(const char *pattern, int flags,
         int (*errfunc)(const char *path, int err), glob_t *pglob);

// Frees what glob() filled in. Safe on a glob_t that matched nothing.
void globfree(glob_t *pglob);

#ifdef __cplusplus
}
#endif

#endif
