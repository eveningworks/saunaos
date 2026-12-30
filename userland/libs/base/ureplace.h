#ifndef ULIB_UREPLACE_H
#define ULIB_UREPLACE_H

// A file REPLACED by a new one written beside it: a full disk or a power cut
// leaves the old file whole. For a program that edits the user's own files
// (`sed -i`, `patch`); a system file whose owner and mode are known is
// ufile_replace()'s (base/ufile.h).
//
//     char *tmp;
//     int fd = ureplace_begin(path, &st, "sed", &tmp);
//     ... write to fd and close it; unlink(tmp) to give up ...
//     if (ureplace_end(tmp, path) != 0) ... errno; the new text is still in tmp ...
//     free(tmp);
#include <sys/stat.h>
#ifdef __cplusplus
extern "C" {
#endif

// A new empty file in `path`'s folder, its name starting with `prefix`, with
// `st`'s owner and mode (NULL: the caller's, as for any new file). Its
// descriptor, and its name in `*tmp` (free() it); -1 with errno.
int ureplace_begin(const char *path, const struct stat *st, const char *prefix, char **tmp);

// `tmp` becomes `path`, over what is there. 0, or -1 with errno. Where a
// rename cannot replace a file (exFAT, a share) the text is written into the old
// one, and there a failure can leave `path` half written -- `tmp` is whole.
int ureplace_end(const char *tmp, const char *path);

#ifdef __cplusplus
}
#endif
#endif
