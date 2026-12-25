#ifndef UTHEME_FILE_H
#define UTHEME_FILE_H

// Theme FILES: reading, writing and applying the `.theme` files a
// `desktop.theme` setting names (docs/design/theme-design.md).
//
// THREE FOLDERS, the first holding a stem winning: the PERSON'S
// ($XDG_DATA_HOME/themes, ~/.local/share/themes -- where Save as, Import
// and the Theme Editor write; root has none, and writes the machine's),
// the MACHINE'S (UTHEME_LOCAL_DIR, /etc/themes, an administrator's), and
// the SHIPPED ones (UTHEME_SHIPPED_DIR) -- XDG's data-dir order, as
// ~/.local/share/plasma/look-and-feel is read before /usr's (users D3b2a).
// The format is /etc's `name=value` (etc_config.h): the colour roles at
// top level, the frame's style in `[frame]`, the settings it carries in
// `[apply]`.

#include <stddef.h>
#include <stdint.h>
#include "ui/utheme.h"
#include "setting_abi.h"
#include "base/uthemepath.h"   // the folders, the stem and the path

#ifdef __cplusplus
extern "C" {
#endif


// Every colour role a file may set, by its key: the parser's table, the
// writer's and the Theme Editor's list. `group` is the editor's heading.
struct utheme_role {
    const char *key;
    const char *label;
    const char *group;
    uint16_t offset;   // into struct utheme, a uint32_t
};
extern const struct utheme_role utheme_roles[];
extern const int utheme_role_count;
uint32_t *utheme_role_ptr(struct utheme *t, int role);
// Gives a role a colour, and with it every role that was following it.
void utheme_role_set(struct utheme *t, int role, uint32_t rgb);

// The settings a theme CARRIES, applied with it -- Windows' `.theme`
// file writing the wallpaper and the cursors. Applied in this order
// (the wallpaper's type before the wallpaper). An empty value is "this
// theme leaves it alone".
#define UTHEME_BUNDLE_COUNT 12
extern const char *const utheme_bundle_names[UTHEME_BUNDLE_COUNT];
struct utheme_bundle {
    char value[UTHEME_BUNDLE_COUNT][SETTING_ABI_VALUE_MAX];
};

// "RRGGBB" and nothing else -- a REJECTION, not a partial parse. No
// '#': in an /etc file that starts a comment (etc_config.h), so
// "#2B2B30" reads as an empty value -- the terminal's .scheme files
// write their colours bare for the same reason.
int utheme_parse_colour(const char *s, uint32_t *out);

// "My Paper 2" -> "my-paper-2"; 1 when the result is a stem.
int utheme_stem_from_name(const char *name, char *out, size_t cap);

int utheme_is_shipped(const char *stem);
// Where a theme this process makes is written -- the person's folder, made
// if missing, or /etc/themes for root. 0 for a bad stem or no folder.
int utheme_own_path(const char *stem, char *out, size_t cap);
// `stem` is in that folder: one this person may write over or delete.
int utheme_is_own(const char *stem);

// Loads `stem` over the default palette into `out`, and its bundle into
// `b` (nullable). 1 when the file was found; a role whose value does not
// parse keeps the default's and is counted in `*rejected` (nullable).
int utheme_load(const char *stem, struct utheme *out, struct utheme_bundle *b);
int utheme_load_path(const char *path, struct utheme *out, struct utheme_bundle *b,
                     int *rejected);

// Writes a complete file -- every role, the frame, the non-empty bundle
// entries. 1 on success; a short write is a failure.
int utheme_save(const char *path, const struct utheme *t, const struct utheme_bundle *b,
                const char *description);

// `t`, read from a file anywhere, as the person's own theme `stem`, with
// the pictures beside that file copied into the folder of that name.
// `*lost` counts those that could not be. 1 when the theme was written.
int utheme_import(const char *stem, const struct utheme *t, const struct utheme_bundle *b, int *lost);

// What a person picking `stem` gets: its bundle written through the
// registry (a refused value is skipped) -- and what the theme before it
// wrote there put back where this one names nothing -- its own title bar
// (`desktop.titlebar` back at "theme"), then `desktop.theme`. Returns
// how many bundled settings were applied, or -1 when `stem` loads
// nothing.
int utheme_apply(const char *stem);

#ifdef __cplusplus
}
#endif

#endif
