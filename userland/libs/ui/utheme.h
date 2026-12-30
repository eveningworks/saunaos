#ifndef UTHEME_H
#define UTHEME_H

#include "ui/ugfx.h"

#ifdef __cplusplus
extern "C" {
#endif

// The ring-3 toolkit's THEME: a PALETTE (colour roles, Qt's QPalette /
// GTK's named colours) and METRICS (font-derived sizes and spacing,
// Qt's QStyle). One live theme that every widget reads through, so a
// colour or a control's size is chosen in ONE place instead of per app
// -- and so a future variant (a dark mode, a user accent colour) is a
// swap of this struct rather than an audit of every call site.
//
// **COLOURS are fixed values; METRICS are functions of the current
// font.** A palette does not change when the font size does, but a
// checkbox box or a row's padding must, so the two are split the way
// QPalette and QStyle are: `utheme_current()` hands back the colours,
// the `utheme_*()` metric calls derive from `ugfx_char_h()` live and
// need no rebuild when `font_size` changes.
//
// This is the ONLY palette (apps/theme.h, the kernel-side copy, is
// gone). A THEME (docs/design/theme-design.md) is a file of these roles,
// picked by the `desktop.theme` setting; a role it leaves out is the
// default's.
//
// THE GREYS ARE A LADDER, AND A WIDGET THAT COPIES ONE AS A LITERAL
// FALLS OFF IT: retuning the ground once left labels as lighter boxes
// and the menu bar invisible, because each had its own 245 or 235.
// Default to UUI_COLOR_UNSET and resolve against a role at draw time.

struct ustyle;

struct utheme {
    uint32_t window_bg;    // frame fill, tab-strip / scroll-view / dialog ground
    uint32_t panel_bg;     // an app's PAGE: what uapp clears a window to
    uint32_t control_bg;   // button / control face, a step below panel_bg
    uint32_t field_bg;     // editable field / display background (white today)
    uint32_t bar_bg;       // menu bar / status bar: chrome, a step below panel_bg
    uint32_t chrome;       // a redesigned app's menu, command and status bars
                           // (docs/gui-guidelines.md's design language)
    uint32_t text;         // body text
    uint32_t border;       // window / menu / control border lines
    uint32_t accent;       // selection / highlight / focus / checkmark
    uint32_t accent_text;  // text drawn on `accent`
    uint32_t tab_rest;     // a resting tab in a strip: a clear step under control_bg
    // A CONTROL'S OUTLINE IS NOT THE WINDOW'S BORDER. `border` frames a
    // window or a menu and is nearly black; the edge of a text field, a
    // scrollbar thumb or a spinbox is a soft grey, and drawing either
    // one with the other's colour is immediately wrong. Qt separates
    // these too (Mid/Dark against WindowText).
    uint32_t outline;
    // The tint behind SELECTED TEXT, which is not `accent`. Selected
    // rows here are a pale wash with ordinary dark text over them --
    // Explorer's treatment -- while `accent` is the saturated colour a
    // focus ring and an icon selection use. One role each, because a
    // dark mode has to move them independently.
    uint32_t selection_bg;
    // A quiet wash of the accent under ORDINARY text: a badge, a latched
    // tile, a partition's block. A theme that leaves it out gets its
    // selection_bg, which is one unless it has an ink of its own.
    uint32_t accent_soft;
    // The ground of a CARD, a group of settings on a page. A theme that
    // leaves it out gets its field_bg; one whose groups are boxes drawn on
    // the page (Windows 95's) gives the page's colour.
    uint32_t card_bg;
    // The text ON a selection. A theme that leaves it out gets its own
    // `text` (a pale wash needs no other ink), never Light's: Dark's rows
    // would go black.
    uint32_t selection_text;
    // A DECORATIVE rule -- a table's grid lines, a divider between
    // sections. Lighter than `outline`, which edges something you can
    // click, and lighter again than `border`, which frames a window.
    uint32_t separator;
    // ACTION COLOURS, by what a command DOES, for a colour-coded command
    // bar (Image Viewer's, the File Manager's): indexed by enum
    // utheme_action. Ink on light chrome, so dark enough for 3:1 there.
    uint32_t action[8];
    // SEVERITY -- a log line's or a notice's level, indexed by enum
    // utheme_severity. Separate from `action` because they mean different
    // things and a palette may move them apart, even where today's error
    // red is the danger red. Text-dark on white (4.5:1), and ALWAYS
    // drawn with a shape that differs too (a cross, a triangle), so the
    // two are told apart by more than hue.
    uint32_t severity[4];

    uint32_t text_muted;   // secondary text: headings, status bars, hints
    uint32_t tooltip_bg, tooltip_text;
    uint32_t find_hit, find_hit_current;   // a search match, and the one Find is on
    uint32_t danger_bg;    // a destructive button's face; the close button's hover

    // THE FRAME, which the compositor draws and a preview copies. Its
    // own text roles, because a title bar's ground is not a page's: the
    // default's is accent blue under white whichever way the pages go.
    uint32_t titlebar, titlebar_text;
    uint32_t titlebar_inactive, titlebar_inactive_text;
    uint32_t caption_bg;   // a caption DISC's face at rest
    uint8_t caption_style; // UTHEME_CAPTION_*
    uint8_t title_align;   // UTHEME_TITLE_*
    uint8_t titlebar_pad;  // px added to the font height for the bar
    uint8_t title_bold;    // the title in the bold weight
    uint8_t own_roles;     // a bit per role that need not follow another (utheme_file.c)

    char name[32];         // Name=, what the gallery calls it

    // How the parts are DRAWN (ui/ustyle.h), or NULL: every widget its own
    // way. Borrowed, and never freed, so a copy of this struct keeps it.
    const struct ustyle *style;
};

// A disc behind every glyph; flat cells as tall as the bar (Windows 11's);
// QUIET -- bare thin glyphs, a small rounded face only under the pointer; or
// ROUND, Breeze's arrows with a disc on close alone; or PARTS, whatever the
// theme's `caption.*` parts draw. Drawn by ui/uui_caption.h.
enum { UTHEME_CAPTION_DISC = 0, UTHEME_CAPTION_RECT, UTHEME_CAPTION_QUIET, UTHEME_CAPTION_ROUND,
       UTHEME_CAPTION_PARTS, UTHEME_CAPTION_COUNT };
enum { UTHEME_TITLE_LEFT = 0, UTHEME_TITLE_CENTER };

// Puts title bar `word` on `t` -- a `desktop.titlebar` choice: "blue",
// "light", "grey", "dark" or "classic", its colours, buttons, alignment and
// height. 0, `t` untouched, for "theme" (the theme's own) or an unknown word.
int utheme_titlebar(struct utheme *t, const char *word);

enum utheme_severity {
    UTHEME_SEV_NONE = 0,   // ordinary text
    UTHEME_SEV_ERROR,      // klog 0..3: emerg, alert, crit, err
    UTHEME_SEV_WARNING,    // klog 4
    UTHEME_SEV_COUNT
};
uint32_t utheme_severity(int sev);

// What a command does, as a colour role -- semantic like the close
// button's red, never decoration. A uui_toolbar_item's `tint` may name
// one of these instead of a colour (a static table cannot call
// utheme_current()).
enum utheme_action {
    UTHEME_ACT_NONE = 0,
    UTHEME_ACT_NAV,      // move about: back, forward, up, previous, next
    UTHEME_ACT_VIEW,     // how it is shown: zoom, refresh, sort
    UTHEME_ACT_CREATE,   // make or start: new, play
    UTHEME_ACT_EDIT,     // change it: rename, rotate
    UTHEME_ACT_DANGER,   // lose it: delete
    UTHEME_ACT_ARRANGE,  // the layout: view mode
    UTHEME_ACT_MEDIA,    // the desktop and the picture: wallpaper
    UTHEME_ACT_COUNT
};
uint32_t utheme_action(int role);

// The live theme. Never NULL: the first read loads the one
// `desktop.theme` names (the default when it names nothing loadable), so
// a UTHEME_* used before uapp_run() still resolves.
// utheme_settings_reload() makes the next read load it again.
// utheme_set() replaces it wholesale until that next reload;
// utheme_default() fills `out` with the built-in Light palette.
const struct utheme *utheme_current(void);
void utheme_init(void);
void utheme_set(const struct utheme *t);
void utheme_default(struct utheme *out);

// DRAW WITH ANOTHER PALETTE for the length of one paint -- a preview of
// a theme that is not live (ui/uui_themepreview.h). Pushes nest two
// deep; a push nobody pops leaves the whole app in that theme, so push
// and pop in ONE function. A settings reload waits until the last pop.
void utheme_push(const struct utheme *t);
void utheme_pop(void);

// A SELECTION WITH AN INK OF ITS OWN (Windows' highlight text, KDE's
// Selection colour set) recolours everything written on it, so a muted note
// or a coloured word is not lost on navy. Both do nothing in a theme whose
// `selection_text` is its `text`.
//
// utheme_on_selection() is one ink as it is on a selected row.
// utheme_select_begin() pushes a palette in which every text role is that
// ink, for a row whose painter reads the roles itself -- an app's grid cell;
// give what it returned to utheme_select_end(), in the same function.
uint32_t utheme_on_selection(uint32_t ink);
int  utheme_select_begin(void);
void utheme_select_end(int begun);

// --- colour roles, spelled as the call sites already spell them ------
//
// Redefined from fixed `ugfx_rgb()` macros to reads of the live theme,
// so every existing UTHEME_* site becomes theme-driven with no edit.
// Safe because `ugfx_rgb()` is a function -- these were already runtime
// expressions, never usable in a file-scope static initialiser, so
// nothing depended on them folding to a constant.
#define UTHEME_WINDOW_BG  (utheme_current()->window_bg)
#define UTHEME_PANEL_BG   (utheme_current()->panel_bg)
#define UTHEME_BUTTON_BG  (utheme_current()->control_bg)
#define UTHEME_WHITE      (utheme_current()->field_bg)
#define UTHEME_CARD       (utheme_current()->card_bg)
#define UTHEME_BAR_BG     (utheme_current()->bar_bg)
#define UTHEME_CHROME     (utheme_current()->chrome)
#define UTHEME_TEXT       (utheme_current()->text)
#define UTHEME_BORDER     (utheme_current()->border)
#define UTHEME_ACCENT     (utheme_current()->accent)
#define UTHEME_ACCENT_TEXT (utheme_current()->accent_text)
#define UTHEME_TAB_REST   (utheme_current()->tab_rest)
#define UTHEME_OUTLINE    (utheme_current()->outline)
#define UTHEME_SELECTION  (utheme_current()->selection_bg)
#define UTHEME_ACCENT_SOFT (utheme_current()->accent_soft)
#define UTHEME_SELECTION_TEXT (utheme_current()->selection_text)
#define UTHEME_SEPARATOR  (utheme_current()->separator)

// --- a widget's own colour, or the theme's ---------------------------
//
// **A WIDGET RESOLVES ITS COLOURS WHEN IT DRAWS, NOT WHEN IT IS
// BUILT.** An init that copied UTHEME_* into the widget would freeze
// whatever palette was live at construction, so a theme change would
// reach only widgets created afterwards -- and every app builds its
// widgets once, at open. Storing "unset" instead keeps the app's
// explicit override working (it is any other value) while leaving the
// default to be looked up per frame, which is how GTK and Qt both
// resolve a style.
//
// The sentinel is outside the 24-bit range ugfx_rgb() produces, so no
// real colour can collide with it.
#define UUI_COLOR_UNSET 0xFF000000u

// A ROLE REFERENCE: what an app stores to pick a role OTHER than the
// widget's default and still follow a theme switch --
// `list.sel_bg = UUI_ROLE(accent)`, never `= UTHEME_ACCENT`, which
// copies today's accent and keeps it. A tag above the 24-bit range plus
// the role's offset in struct utheme; UUI_COLOR() resolves both kinds.
// A tagged value that reaches ugfx unresolved is a wrong colour, so
// only a field the widget passes through UUI_COLOR() may hold one.
#define UUI_ROLE_TAG 0xFE000000u
#define UUI_ROLE(field) (UUI_ROLE_TAG | (uint32_t)__builtin_offsetof(struct utheme, field))
static inline uint32_t uui_color_resolve(uint32_t v, uint32_t dflt) {
    if (v == UUI_COLOR_UNSET) return dflt;
    if ((v & 0xFF000000u) == UUI_ROLE_TAG)
        return *(const uint32_t *)((const char *)utheme_current() + (v & 0xFFFFu));
    return v;
}
#define UUI_COLOR(v, role) uui_color_resolve((v), (role))

// --- metrics (QStyle), FONT-DERIVED and live -------------------------
//
// Every one tracks `ugfx_char_h()`, so raising `font_size` scales the
// chrome with the text -- the same "layout is font-derived, never a
// pixel constant" rule docs/gui-guidelines.md holds apps to, made
// available centrally instead of re-derived per app. All clamp to a
// sane floor when the font is not up yet (char_h == 0 before uapp_run()
// fetches it).
int utheme_pad(void);        // outer padding / margin
int utheme_gap(void);        // spacing between sibling controls
int utheme_border_w(void);   // border stroke width
int utheme_indicator(void);  // checkbox / radio box edge
int utheme_control_h(void);  // a one-line control's height: every widget's, never `char_h + N`
int utheme_bar_h(void);      // a button's or the path's in a window's one bar
int utheme_focus_w(void);    // focus-ring inset / width

// NAMED SPACING STEPS, a short ladder of the pad above (Fluent's spacing
// tokens, libadwaita's 6/12/18): what a .ui file's `gap=small` and a
// layout's UUI_STEP unit mean. Numbered from 1 because 0 is uui_layout's
// "default spacing" -- which is also why NONE exists: an explicit zero,
// the one spacing a plain 0 cannot say.
enum utheme_step { UTHEME_STEP_SMALL = 1, UTHEME_STEP_MEDIUM, UTHEME_STEP_LARGE, UTHEME_STEP_NONE };
int utheme_step(int step);   // half a pad, a pad, two pads; 0 for NONE and any other value

// --- corners and the scrollbar's look: SETTINGS, read once ----------------
//
// desktop.corners picks a preset -- Square, Small (Windows 11's: 4 px
// controls, 8 px popups and windows), Medium, Round -- or Custom, which
// takes the five desktop.corners_* values. Every widget asks HERE for its
// group's radius rather than carrying a number, so one setting reaches
// them all. Pixels, not font-derived: a corner is a style, not a size
// (Windows 11 and Breeze fix theirs in px too). UUI_CAPSULE where a
// preset rounds a group fully.
//
// READ ONCE AND CACHED: a widget asks on every paint. A process re-reads
// on a setting change -- uapp on WIN_EV_SETTING, the compositor in its
// own watch -- through utheme_settings_reload().
enum utheme_round {
    UTHEME_R_CONTROL,     // buttons, fields, dropdowns and their lists, segmented buttons
    UTHEME_R_POPUP,       // menus, right-click menus, flyouts, tooltips
    UTHEME_R_WINDOW,      // window and dialog corners
    UTHEME_R_SELECTION,   // a selected row, card or icon
    UTHEME_R_SCROLLBAR,   // the overlay bar's groove and handle
    UTHEME_R_COUNT
};
int  utheme_radius(enum utheme_round which);
// A `desktop.corners` preset's radius for one kind, in the same units --
// what a picture of a preset (Settings' Corners cards) draws, whatever
// is in force. -2 for a word that is not a preset ("custom").
int  utheme_radius_preset(const char *preset, enum utheme_round which);
// desktop.scrollbars: 1 for Always (the groove and handle drawn at rest),
// 0 for the thin handle that widens when pointed at.
int  utheme_scrollbars_always(void);
void utheme_settings_reload(void);

// The window title bar's height: the font's plus the theme's padding.
int  utheme_titlebar_h(void);
int utheme_titlebar_h_of(const struct utheme *t);   // ...with a theme that is not the live one
// A window's border, each side: 1, or the theme's `frame` metric --
// `frame_fixed` for one that cannot be resized.
int  utheme_frame_w(int fixed);

#ifdef __cplusplus
}
#endif

#endif
