#ifndef USTYLE_H
#define USTYLE_H

// ustyle -- how a theme DRAWS the parts of the desktop: a button, a check
// box, a scrollbar's thumb, a window's frame. The other half of
// ui/utheme.h, which is what colour they are.
//
// PARTS AND STATES, as Windows' visual styles are (uxtheme's part and state
// ids): a widget asks for the FACE of a part in a state and paints it in a
// rect. A theme file gives the parts it wants in `[parts]`, each a line of
// LAYERS (docs/design/theme-design.md has the whole language):
//
//     button=fill C0C0C0 + bevel FFFFFF 000000 + inset 1 bevel DFDFDF 808080
//
// A PART THE THEME LEAVES OUT IS NULL, and the widget draws itself as it
// always did: that is what keeps every theme without `[parts]` exactly as
// it was, and a half-written one drawable.
//
// COMPILED ONCE, when the theme is read: a face is an array of steps with
// its colours, glyph runs and pictures resolved, so a paint parses nothing
// and looks nothing up by name. A colour that names a palette role stays a
// ROLE REFERENCE (UUI_ROLE), so editing a palette recompiles nothing.
//
// STYLES ARE KEPT, NEVER FREED: a `struct utheme` is copied about by value
// (a preview's push, a gallery's cards) with a borrowed pointer in it. Two
// themes whose text is the same share one.

#include <stddef.h>
#include <stdint.h>
#include "ui/ugfx.h"
#include "ui/uui_primitives.h"   // enum uui_state

#ifdef __cplusplus
extern "C" {
#endif

struct etc_config_buf;

enum ustyle_part {
    USTYLE_BUTTON,
    USTYLE_BUTTON_DEFAULT,   // the one Enter presses
    USTYLE_FIELD,            // a text field's box, a spinbox's, a dropdown's
    USTYLE_CHECKBOX,         // the box alone
    USTYLE_RADIO,            // the ring alone
    USTYLE_DROPDOWN_ARROW,   // the button at a dropdown's end, glyph and all
    USTYLE_SPIN_UP,
    USTYLE_SPIN_DOWN,
    USTYLE_SCROLL_TRACK,
    USTYLE_SCROLL_THUMB,
    USTYLE_SCROLL_UP,        // the arrow buttons, glyph and all
    USTYLE_SCROLL_DOWN,
    USTYLE_SCROLL_LEFT,
    USTYLE_SCROLL_RIGHT,
    USTYLE_WINDOW,           // a window's frame and ground; `.inactive`
    USTYLE_CAPTION_MIN,      // the title bar's buttons ([frame] caption_buttons=parts)
    USTYLE_CAPTION_MAX,
    USTYLE_CAPTION_RESTORE,
    USTYLE_CAPTION_CLOSE,
    USTYLE_FOCUS,            // the keyboard's mark round a control
    USTYLE_ROW,              // a list's row: `.hover`, and `.checked` for the selected one
    USTYLE_MENU,             // a menu's card, a drop-down list's
    USTYLE_MENU_ITEM,        // its row: `.hover` under the pointer, `.disabled`
    USTYLE_MENU_RULE,        // its separator, in the row's whole height
    USTYLE_MENU_CHECK,       // its tick and its submenu's arrow, `.hover` on a lit row
    USTYLE_MENU_ARROW,
    USTYLE_MENU_TITLE,       // a menu bar's title: `.hover`, `.pressed` while its menu is open
    USTYLE_TAB,              // `.checked` for the one in front
    USTYLE_TAB_LINE,         // the page's top edge, under the strip
    USTYLE_TOOLTIP,
    USTYLE_PROGRESS,         // the trough
    USTYLE_PROGRESS_BAR,     // what is done, drawn over the trough's inside
    USTYLE_SWITCH,           // an on/off switch as a box with its word beside it: `.checked` is on
    USTYLE_SEGMENT,          // one button of a segmented control, a quick-settings tile
    USTYLE_TOOL,             // a toolbar's button; one without a rest state is flat until pointed at
    USTYLE_SLIDER_TRACK,     // the groove
    USTYLE_SLIDER_THUMB,
    USTYLE_GROUP,            // the box round a group of settings: a card, a section
    USTYLE_LIST,             // the frame round a list, a table, a tree, `field_frame` wide
    USTYLE_HEADER,           // a table's column title
    USTYLE_STATUS,           // a status bar's pane
    USTYLE_TASKBAR,          // the taskbar's ground: docked, only its edge facing the desktop shows
    USTYLE_TASK_BUTTON,      // a window's button on it: `.checked` is the window in front
    USTYLE_TASK_PIN,         // a pinned app with no window: one without a rest state is flat
    USTYLE_START_BUTTON,     // `.checked` while the menu is up
    USTYLE_TRAY,             // the box round the tray and the clock
    USTYLE_START_SIDE,       // the band down the side of the cascading Start menu, none without it;
                             // its name in `text`, the end of it in `emboss`
    USTYLE_PART_COUNT
};

// Added to an enum uui_state: a ticked box, a chosen radio button.
#define USTYLE_CHECKED 4u
#define USTYLE_STATES  8u
// A window behind the others takes the DISABLED slot, spelled `.inactive`.
#define USTYLE_INACTIVE UUI_STATE_DISABLED

// Sizes a theme may set in `[metrics]`, in pixels at 100 %; `name@125` is
// the size at that display scale, and one between two given is in proportion.
enum ustyle_metric {
    USTYLE_M_FRAME,          // a window's border, each side
    USTYLE_M_FRAME_FIXED,    // ...of one that cannot be resized
    USTYLE_M_CHECKBOX,       // the box's edge
    USTYLE_M_RADIO,
    USTYLE_M_SCROLLBAR,      // a bar's thickness, and its arrows' length
    USTYLE_M_CAPTION_W,      // a title bar button
    USTYLE_M_CAPTION_H,
    USTYLE_M_CAPTION_GAP,    // before the close button
    USTYLE_M_FIELD_FRAME,    // a field's border: where a button inside it starts
    USTYLE_M_ARROW,          // the width of those buttons, a dropdown's and a spinbox's
    USTYLE_M_FOCUS_IN,       // how far inside a button its focus mark sits
    USTYLE_M_TITLEBAR,       // the title bar's height, never under its text's
    USTYLE_M_MENU_FRAME,     // a menu's border: its rows start inside it
    USTYLE_M_TAB_RAISE,      // how far the tab in front stands out of the strip, up and each side
    USTYLE_M_PROGRESS_FRAME, // the trough's border and the gap inside it
    USTYLE_M_SLIDER_W,       // a slider's thumb
    USTYLE_M_SLIDER_H,
    USTYLE_M_TASKBAR_FRAME,  // the taskbar's lines along the desktop: its buttons start inside them
    USTYLE_M_TASK_BUTTON_W,  // a window's button with room to spare
    USTYLE_M_START_SIDE,     // the Start menu's band
    USTYLE_M_CONTROL,        // every one-line control: a button, a field, a list (utheme_control_h())
    USTYLE_METRIC_COUNT
};

struct ustep;

struct ustyle_face {
    const struct ustep *steps;
    uint8_t n;
    uint8_t nudge;           // the label moves this far down and right
    uint8_t bold;            // ...in the bold weight: for a caller that measures with it (the taskbar)
    uint32_t text;           // the label's colour: read with UUI_COLOR(), it may be a role or unset
    uint32_t emboss;         // a second label a pixel down and right, under it
};

struct ustyle;

// The live theme's face for a part, or NULL when it leaves the part to the
// widget. `state` is an enum uui_state, with USTYLE_CHECKED added. A state
// the theme does not give is the part's nearest that it does.
const struct ustyle_face *ustyle_face(enum ustyle_part part, unsigned state);

// Paints it. `face` is the control's OWN colour, what a layer's `face`
// means -- an app's orange key stays orange in any theme.
void ustyle_draw(struct ugfx_surface *s, const struct ustyle_face *f,
                 int x, int y, int w, int h, uint32_t face);

// The label of a part drawn by ustyle_draw(), centred: `fg` is the
// control's own ink, used unless the face names one.
void ustyle_draw_label(struct ugfx_surface *s, const struct ustyle_face *f,
                       int x, int y, int w, int h, const char *label, uint32_t fg);

// A string at (x, y) in the face's ink and emboss, cut to `w`.
void ustyle_draw_text(struct ugfx_surface *s, const struct ustyle_face *f,
                      int x, int y, int w, const char *text, uint32_t fg);

// A metric at the current display scale, or `dflt` as given: the live
// theme's, and any style's (NULL has none).
int ustyle_metric(enum ustyle_metric m, int dflt);
int ustyle_metric_of(const struct ustyle *st, enum ustyle_metric m, int dflt);

// Parts whose room follows the TEXT -- a title bar's buttons -- take the
// drawing that fits it. ustyle_fit() is the largest scale from the display's
// up at which metric `m` is within `px`; ustyle_scale() draws and measures at
// one until it is given what it returned (0: the display's).
int ustyle_fit(enum ustyle_metric m, int px);
int ustyle_scale(int pct);

// --- the theme file's half (ui/utheme_file.c) -------------------------

// The style a theme file describes, or NULL when it has no `[parts]` or
// `[metrics]`. `dir` is where its pictures are ("" for none). Lines that do
// not parse are counted in `*rejected` and their parts left out.
const struct ustyle *ustyle_from_conf(const struct etc_config_buf *buf, const char *dir, int *rejected);

// The sections it was read from, as text to write into another theme file.
const char *ustyle_source(const struct ustyle *st);
// The folder its pictures are in, by name; "" when it draws none.
const char *ustyle_pictures(const struct ustyle *st);
// Copies them into the folder `dir`; how many could not be.
int ustyle_copy_pictures(const struct ustyle *st, const char *dir);

// --- the Theme Editor's half (ui/ustyle_edit.h) ------------------------

// A style being CHANGED, read from the text of its sections. ONE PER
// PROCESS, read into the same memory each time -- a colour dragged is a
// style a frame, and ustyle_from_conf()'s are never freed -- so the pointer
// stays the same while what it draws does not, and a `struct utheme` holding
// it is never compared by it. NULL when the text describes no style.
const struct ustyle *ustyle_work(const char *text, const char *dir, int *rejected);

// What a theme file calls them: "button.default"; ".checked.hover", "" at
// rest; "scrollbar", with the sizes it may be at 100 %.
const char *ustyle_part_key(enum ustyle_part p);
const char *ustyle_state_key(unsigned state);
const char *ustyle_metric_key(enum ustyle_metric m, int *min, int *max);
int ustyle_scale_step(int i);                // the scales a `name@125=` may name, 100 first; 0 past the last
int ustyle_says_on(enum ustyle_part p);      // its `.checked` never falls back to the part that is off
int ustyle_stand_in(unsigned state);         // the state drawn for one the theme leaves out
const char *ustyle_dir(const struct ustyle *st);   // where its pictures are
int ustyle_picture_name(const char *name);   // a line can name it: no space, no path

#ifdef __cplusplus
}
#endif

#endif
