#ifndef ULIB_UWHEN_H
#define ULIB_UWHEN_H

// A MOMENT typed by a person, for date -d and touch -d: "@SECONDS",
// "YYYY-MM-DD[ HH:MM[:SS]][Z|+HH[:MM]]" (or with a T), "HH:MM[:SS]"
// today, "now", "today", "yesterday", "tomorrow". With no zone it is
// local time, or UTC when `utc` is set. (A LENGTH of time is
// base/uduration.h.)
//
// It REJECTS what it does not read, never guesses.
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

// The one list of what is read, for a program's --help.
#define UWHEN_FORMS "@SECONDS, YYYY-MM-DD[ HH:MM[:SS]][Z|+HH:MM], HH:MM[:SS], yesterday, tomorrow"

// *when is NOW on entry -- what a relative form counts from -- and the
// moment read on success (1); 0 leaves it untouched.
int uwhen_parse(const char *s, int utc, struct timespec *when);

#ifdef __cplusplus
}
#endif

#endif
