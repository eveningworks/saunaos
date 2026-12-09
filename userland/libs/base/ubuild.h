// ubuild.h -- this build's stamps (the commit id, the full version, the source URL, the build date) as
// ARRAYS, for ring 3. Header-only: each array lands in the file that uses it, and an unused one costs
// nothing.
//
// FIXED-SIZE ARRAYS, NEVER THE MACROS AS LITERALS. A literal goes to a string section the linker
// tail-merges: a shorter string ending the same way ("ff" against an id ending ...ff) is stored inside it,
// so it moves with every commit id and the binary's bytes change with no change to the program -- which
// makes the GUI suite's input cache rerun what nothing touched. An array is plain .rodata, never merged;
// and one sized by its string grows with a "-dirty" id and moves what follows, so SAUNAOS_STAMP_ARRAY
// (version.h) gives every stamp one size (tools/checks/check_stamps.py refuses either; the kernel's are in
// kernel/core/kversion.c).
//
// Built for this program, not the machine: the kernel's own answer is QUERY_VERSION.
#ifndef UBUILD_H
#define UBUILD_H

#include "version.h"   // generated -- tools/build/gen_version.sh

SAUNAOS_STAMP_ARRAY(ubuild_id, SAUNAOS_BUILD_ID);                 // "fd5834b98", "...-dirty"
SAUNAOS_STAMP_ARRAY(ubuild_version_full, SAUNAOS_VERSION_FULL);   // "0.7.0-dev (fd5834b98)"
SAUNAOS_STAMP_ARRAY(ubuild_source_url, SAUNAOS_SOURCE_URL);       // the repository at this commit

#endif // UBUILD_H

// The minute it was built, for a file that includes build_date.h (and rebuilds with every build for it)
// BEFORE this header: kept out of the rest, which version.h alone rebuilds only per commit. Its own guard,
// so an earlier include of this header through another one does not hide it.
#if defined(SAUNAOS_BUILD_DATE) && !defined(UBUILD_DATE_DEFINED)
#define UBUILD_DATE_DEFINED
SAUNAOS_STAMP_ARRAY(ubuild_date, SAUNAOS_BUILD_DATE);             // "2026-12-09 10:00"
#endif
