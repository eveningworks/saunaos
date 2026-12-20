#ifndef ULIB_UDESKLET_FILE_H
#define ULIB_UDESKLET_FILE_H

// A DESKLET TYPE'S MANIFEST: /usr/share/desklets/<id>.desklet -- a widget
// for the desktop described without loading its code, read by the desklet
// host, the desktop's Add widget menu and Software alike
// (docs/design/desklets-design.md). KDE's metadata.json beside a plasmoid.
//
//   [Desklet]
//   Name=Clock
//   Comment=The time and date
//   Icon=clock
//   Library=/lib/desklets/clock.so
//   Size=320x128            the size it opens at
//   MinSize=200x96          the smallest it may be resized to
//
//   [Setting seconds]       one per option, in the order its dialog shows
//   Label=Show seconds
//   Type=switch             switch | choice
//   Default=on              on|off for a switch; a choice's value
//   Choices=long:Long;short:Short;off:Off    value:label, a choice's only
//   Requires=face=digital   optional: greyed unless that setting has that value
//
// The id is the file's stem. A manifest with no Name or Library is
// REFUSED, not guessed at; a setting with an unknown Type is skipped.
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UDESKLET_DIR    "/usr/share/desklets"
#define UDESKLET_SUFFIX ".desklet"
// What is on the desktop: the person's half of this (base/uconf.h), a
// `[desklet N]` section each, written by the host.
#define UDESKLET_CONF   "/etc/desklets.conf"

enum udesklet_setting_type { UDESKLET_SET_SWITCH, UDESKLET_SET_CHOICE };

struct udesklet_choice {
    char *value, *label;
};

struct udesklet_setting {
    char *key, *label, *def;
    int type;                          // enum udesklet_setting_type
    struct udesklet_choice *choices;   // a choice's, n_choices of them
    int n_choices;
    char *req_key, *req_value;         // Requires=, or both NULL
};

struct udesklet_type {
    char *id, *name, *comment, *icon, *library;
    int w, h, min_w, min_h;
    struct udesklet_setting *settings;
    int n_settings;
};

// One manifest; `id` is its stem. 1 on success (free with
// udesklet_type_free()), 0 refused or unreadable (nothing to free).
int udesklet_type_load(const char *path, const char *id, struct udesklet_type *t);
void udesklet_type_free(struct udesklet_type *t);

// Every manifest in `dir` (UDESKLET_DIR), by Name. `*out` is allocated
// (udesklet_types_free()); returns how many, 0 for none or no directory.
int udesklet_types_list(const char *dir, struct udesklet_type **out);
void udesklet_types_free(struct udesklet_type *t, int n);

// The type with this id among `t`, or NULL.
const struct udesklet_type *udesklet_type_find(const struct udesklet_type *t, int n,
                                               const char *id);
// A setting of `t` by key, or NULL.
const struct udesklet_setting *udesklet_setting_find(const struct udesklet_type *t,
                                                     const char *key);

// 1 when UDESKLET_CONF holds a desklet, its type installed or not.
int udesklet_any_saved(void);

// FNV-1a over the id, 32 bits: what WIN_EV_DESKLET_ADD names a type by.
uint32_t udesklet_type_hash(const char *id);

#ifdef __cplusplus
}
#endif

#endif // ULIB_UDESKLET_FILE_H
