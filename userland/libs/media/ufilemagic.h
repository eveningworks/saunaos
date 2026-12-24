#ifndef ULIB_UFILEMAGIC_H
#define ULIB_UFILEMAGIC_H

// WHAT A FILE IS, FROM ITS CONTENT, in one line a person reads -- "PNG
// image, 640 x 480", "ELF 64-bit program, x86-64", "UTF-8 text" -- the
// answer /bin/file prints. The name is never asked: base/ufiletype.h is
// the by-extension answer a file list wants, with no read per row.
//
// Pictures, sound and video are the media library's own probes, so a
// format it learns is one this knows. It lives here and not in base for
// them.
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// 0 with the line in `out`; -errno when `path` cannot be looked at.
// Opens the file, so not for a draw path.
int ufilemagic(const char *path, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif
