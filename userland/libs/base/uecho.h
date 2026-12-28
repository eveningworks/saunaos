#ifndef ULIB_UECHO_H
#define ULIB_UECHO_H

// What `echo` prints, for /bin/echo and the shell's own: bash's rules --
// `-n` no newline, `-e` read backslash escapes, `-E` do not (the default,
// so `echo C:\new` says what was typed), together as `-ne`; any other word
// is text.

#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

// The text of `argv[1]` and on: allocated, `*len` bytes (a NUL may be
// among them), NULL out of memory.
char *uecho_text(char *const *argv, int argc, size_t *len);

// One escape, `s` just past its backslash: the bytes it took, and in
// `*out` the byte it means. 0: it is none, and the backslash is text. -1:
// `\c`, which ends all output. Octal is `\0NNN`, as POSIX has it for echo
// and for printf's %b; `octal3` takes `\NNN` too, as printf's format does.
int uecho_escape(const char *s, int octal3, char *out);

#ifdef __cplusplus
}
#endif

#endif
