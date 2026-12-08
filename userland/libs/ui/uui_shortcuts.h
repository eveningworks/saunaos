#ifndef UUI_SHORTCUTS_H
#define UUI_SHORTCUTS_H

#include <stdint.h>
#include "ui/uui_widget.h"

#ifdef __cplusplus
extern "C" {
#endif

// uui_shortcuts -- A SHEET OF KEYBOARD SHORTCUTS: each key drawn as a small
// rounded keycap, "+" between the keys of a chord, what it does beside it,
// the rows grouped under small headings -- GtkShortcutsWindow's shape, and
// Windows 11's keyboard-shortcut sheets. uui_shortcuts_open() shows one in a
// dialog of its own with a note under it and Close (the DOS window's "Keys in
// this window").
//
// MEASURED FROM THE FONT: a cap is the text's line high and its label wide,
// never narrower than it is high; the descriptions start in one column past
// the widest chord. Gaps and the cap's depth go through ugfx_px(), its
// corners are the theme's control radius.
//
// SELECTABLE BY ROW: a drag over rows selects them, Ctrl+A all of them,
// Ctrl+C copies the selection -- or, with none, the whole sheet -- as text
// ("Ctrl+F5<TAB>Take a snapshot of this moment"), and a right-click offers
// Copy and Select All. A ROW IS THE UNIT: a sheet is read a shortcut at a
// time, and a part of a key's name copied alone is no use to anyone.

#define UUI_SHORTCUT_KEYS 4           // the keys of one chord: Ctrl+Alt+Shift+X at most

struct uui_shortcut {
    const char *keys[UUI_SHORTCUT_KEYS];   // the chord's keys in order, NULL-ended: { "Ctrl", "F5" }
    const char *text;                      // what it does
};

struct uui_shortcut_group {
    const char *title;                     // its heading, drawn as written ("WINDOW"); NULL for none
    const struct uui_shortcut *rows;
    int count;
};

struct uui_shortcuts {
    const struct uui_shortcut_group *groups;   // caller-owned, outliving the widget
    int count;
    uint32_t bg;                  // what it is drawn on: a colour or UUI_ROLE(); UNSET = panel_bg
    int x, y, w, h;
    int anchor, cur;              // the selected rows, flat indices anchor..cur either way; -1 none
    int dragging;
};

void uui_shortcuts_init(struct uui_shortcuts *s, const struct uui_shortcut_group *groups, int count);

// Every group's rows, counted as one list -- the index the rects below and the selection use.
int uui_shortcuts_rows(const struct uui_shortcuts *s);
// Where row `row` is (content-relative), its keycap `key`, a group's heading, and the x the
// descriptions start at. 0 for one that does not exist.
int uui_shortcuts_row_rect(const struct uui_shortcuts *s, int row, int *x, int *y, int *w, int *h);
int uui_shortcuts_cap_rect(const struct uui_shortcuts *s, int row, int key, int *x, int *y, int *w, int *h);
int uui_shortcuts_heading_rect(const struct uui_shortcuts *s, int group, int *x, int *y, int *w, int *h);
int uui_shortcuts_text_x(const struct uui_shortcuts *s);

void uui_shortcuts_select_all(struct uui_shortcuts *s);
int uui_shortcuts_has_selection(const struct uui_shortcuts *s);
// The selected rows as text, a line each -- or, with none, the whole sheet with its headings: malloc'd,
// the caller frees it. NULL with no memory.
char *uui_shortcuts_text(const struct uui_shortcuts *s);
// A key its window did not use: Ctrl+A selects every row, Ctrl+C copies (uui_shortcuts_text()). 1 taken.
int uui_shortcuts_key(struct uui_shortcuts *s, int key, unsigned mods);

extern const struct uui_widget_ops uui_shortcuts_ops;

// --- the sheet in a dialog of its own ------------------------------------------------------

struct uapp;
struct uapp_window;

struct uui_shortcuts_sheet {
    const char *title;                         // the window's: "Keys in this window"
    const struct uui_shortcut_group *groups;   // caller-owned, outliving the window
    int count;
    const char *note;                          // under a rule, selectable; NULL for none (copied)
    struct uapp_window *owner;                 // NULL: the app's main window
};

// Opens it, modal over its owner, and returns at once: the sheet, the rule and the note, and Close --
// the default button (Enter), Esc and the window's X too. ONE AT A TIME per process. 1 opened, 0 when
// one is up already or the compositor refused.
int uui_shortcuts_open(struct uapp *a, const struct uui_shortcuts_sheet *sh);
int uui_shortcuts_is_open(void);

#ifdef __cplusplus
}
#endif

#endif
