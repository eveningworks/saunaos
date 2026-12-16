#ifndef UUI_KEYLIST_H
#define UUI_KEYLIST_H

#include "uui_widget.h"
#include "keycombo.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// A SHORTCUT'S KEY COMBINATIONS, EACH ITS OWN KEYCAP -- KDE's shape for an
// action with several bindings. Click a keycap to record it again, its x
// to remove it, + to record another; an undo button shows while the list
// differs from its default and puts the default back. A combination
// another action owns is not taken silently: the control grows a second
// line, "Super+E is already used by File Manager.", with Cancel and Use it
// here.
//
// The value is the comma-separated list the settings store
// ("Shift+Super+S, Print Screen"), each combination spelled canonically.
//
// **WHILE ONE IS RECORDING THE APP MUST HOLD uapp_inhibit_shortcuts()**,
// exactly as for uui_keycapture (its header says why): `on_arm` says when.
// **ITS SIZE CHANGES** with the list, a recording keycap and a conflict's
// line, so the app relays out on `on_change` and `on_arm`.

struct uui_keylist {
    int x, y, w, h;

    char (*key)[KEYCOMBO_TEXT_MAX];   // grown to fit, never capped
    int count, cap;
    char *deflt;                       // the default list, or NULL: no undo button
    // The longest value the app can store, or 0 for none. Past it + is not
    // offered and a re-recording that would not fit is refused (logged):
    // a value cut short would drop combinations silently.
    size_t max_len;

    int armed;      // -1, or the keycap recording; == count records a new one
    int hover;      // the part under the pointer, -1 none (uui_keylist.c's encoding)
    int press;      // the part pressed, acted on at its release
    int focused;
    int focus;      // the part the keyboard is on

    // A conflict waiting for its answer: the combination recorded, where it
    // goes (an index, or count for a new one), and who owns it.
    char pending[KEYCOMBO_TEXT_MAX];
    int pending_at;
    char owner[64];

    void (*on_arm)(void *ctx, int armed);
    void (*on_change)(void *ctx);
    // The label of ANOTHER action already bound to `combo`, or NULL.
    const char *(*owner_of)(void *ctx, const char *combo);
    // "Use it here": the app takes `combo` from its owner (whose list it
    // edits with uui_keylist_remove()).
    void (*on_take)(void *ctx, const char *combo);
    void *ctx;
};

// `value` and `deflt` are comma-separated lists; `deflt` NULL means none.
void uui_keylist_init(struct uui_keylist *k, const char *value, const char *deflt);
void uui_keylist_free(struct uui_keylist *k);

// Replace the list; nothing is announced.
void uui_keylist_set(struct uui_keylist *k, const char *value);
// The list, comma-separated. 0 (and `out` empty) when it does not fit.
int uui_keylist_value(const struct uui_keylist *k, char *out, size_t cap);
// Remove one combination, as its x does; 1 if it was there. Not announced.
int uui_keylist_remove(struct uui_keylist *k, const char *combo);
// Does the list hold `combo` (compared canonically)?
int uui_keylist_has(const struct uui_keylist *k, const char *combo);
// Is the list its default? 1 when it has none.
int uui_keylist_is_default(const struct uui_keylist *k);
// Put the default back, as the undo button does; announced.
void uui_keylist_restore(struct uui_keylist *k);
// Stop recording and drop a pending conflict. Safe when idle.
void uui_keylist_cancel(struct uui_keylist *k);

extern const struct uui_widget_ops uui_keylist_ops;

#ifdef __cplusplus
}
#endif

#endif
