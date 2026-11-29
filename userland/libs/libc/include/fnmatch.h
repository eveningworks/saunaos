#ifndef _FNMATCH_H
#define _FNMATCH_H

// POSIX shell patterns for tolibc: `*`, `?` and `[...]` against one
// string. What a shell's globbing, `find -name` and `case` all match
// with, and what glob() below each directory entry calls.
//
// A CHARACTER IS A UTF-8 CODE POINT, not a byte: `?` steps over one
// whole sequence and a bracket's range compares code points, so `?.txt`
// matches `ä.txt`. A byte that is not valid UTF-8 counts as one
// character by itself, so a damaged name still matches `*`.
//
// The flag values are glibc's, so a port compiled against them means
// the same thing here. FNM_CASEFOLD folds ASCII only.

#ifdef __cplusplus
extern "C" {
#endif

#define FNM_NOMATCH   1

#define FNM_PATHNAME  (1 << 0)  // `/` only by a `/` in the pattern
#define FNM_NOESCAPE  (1 << 1)  // `\` is an ordinary character
#define FNM_PERIOD    (1 << 2)  // a leading `.` only by a `.` in the pattern
#define FNM_CASEFOLD  (1 << 4)  // GNU: ASCII letters match either case

// 0 when `string` matches `pattern`, else FNM_NOMATCH. An unclosed `[`
// is an ordinary character, as POSIX has it.
int fnmatch(const char *pattern, const char *string, int flags);

#ifdef __cplusplus
}
#endif

#endif
