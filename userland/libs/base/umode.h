#ifndef ULIB_UMODE_H
#define ULIB_UMODE_H

// A chmod MODE -- octal (`755`) or symbolic (`u+x,go-w`, `a=rX`, `g=u`,
// `+t`) -- applied to a file's mode, and a mode as ls prints it.
// POSIX's grammar with GNU's readings, shared by chmod and mkdir -m as
// coreutils' modechange.c is.
//
// GNU's three rules a plain reading of POSIX misses:
//   - A clause that names no who (`+x`, `=r`) is limited by the umask.
//   - A FOLDER keeps its set-user-ID and set-group-ID bits through an
//     octal mode of four digits or fewer and through `=` that does not
//     name `s` -- they decide the owner and group of what is made in it
//     (vfs.c); five digits (`00755`) or `g-s` clear them.
//   - `X` is x where the file is a folder or already has an x.
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

// Applies `spec` to `old` (its 07777 bits are read) for a file that is
// a folder (`is_dir`) or not. 0 with the new permission bits in *out,
// or -1 for a spec that is neither form -- refused, never guessed.
int umode_apply(const char *spec, mode_t old, int is_dir, mode_t umask, mode_t *out);

// "rwsr-xr-t": rwx three times, set-ID and sticky in the x places (S
// and T when the x under them is clear). `out` holds 10 bytes.
void umode_string(mode_t mode, char out[10]);

#ifdef __cplusplus
}
#endif

#endif
