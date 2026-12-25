#ifndef UTHEMEPATH_H
#define UTHEMEPATH_H

// Where a `.theme` file is, and the font the chosen one names. The half of
// ui/utheme_file.h that needs no toolkit: fontd reads it too.

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UTHEME_SHIPPED_DIR "/usr/share/themes"
#define UTHEME_LOCAL_DIR   "/etc/themes"
#define UTHEME_USER_DIR    "themes"   // under $XDG_DATA_HOME (base/udatadir.h)
#define UTHEME_STEM_MAX    32
#define UTHEME_PATH_MAX    512

// A stem a file may be saved under: 1..UTHEME_STEM_MAX-1 of [a-z0-9-],
// so it is a file name and a setting value at once.
int utheme_stem_ok(const char *stem);

// The folders a theme is looked up in, `i` from 0 in that order (the
// person's only when there is one): 1 with `out` filled, 0 past the last.
int utheme_dir(int i, char *out, size_t cap);
// The file `stem` loads from: the first folder that has it. 0 when none.
int utheme_path(const char *stem, char *out, size_t cap);
// The person's own folder; 0 for root, who has none.
int utheme_user_dir(char *out, size_t cap);

// The interface font the theme in `desktop.theme` brings (`[font]`): 1 with
// the face's stem and its size at 100 %, 0 when it names none or
// `desktop.theme_font` is off. A THEME'S FONT IS NEVER WRITTEN INTO
// `system.font.*`: that is the machine's, and leaving the theme gives the
// person's own back with nothing to restore.
int utheme_font(char *face, size_t cap, int *px);

#ifdef __cplusplus
}
#endif

#endif
