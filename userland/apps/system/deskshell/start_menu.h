#ifndef START_MENU_H
#define START_MENU_H

#include <stdint.h>

struct ugfx_surface;

// The Start menu popup: a CATEGORY SIDEBAR, the selected folder's apps
// beside it, and a search field across the bottom -- KDE's Kickoff and
// XFCE's Whisker in shape, with the search field at the foot as
// Windows 7 put it. It was one flat column of every app until the list
// outgrew it.
//
// The sidebar carries the folders and, below a divider, the system
// actions (Exit to shell, Restart, Shutdown), so a power action stays
// one click away instead of behind a folder -- Kickoff files those
// under a "Leave" tab, Windows 7 keeps them in the footer, and the
// footer is the one that does not make shutting down a two-step.
//
// TYPING GOES TO THE SEARCH FIELD WHENEVER THE MENU IS OPEN. There is
// no focus to move: the field is the only thing here that takes text,
// which is what Windows and KDE both do (start typing, results appear).
// The keys are this window's while Start is up (toywm's wm_shell.h).
//
// EVERYTHING IS IN THE WINDOW'S COORDINATES: the card is the window, and the
// compositor puts it over the Start button (docs/design/deskshell-design.md).

// `icon` is the footer button's glyph (an icon name), NULL for none.
struct start_action { const char *label; void (*on_select)(void); const char *icon; };
extern const struct start_action start_actions[];
extern const int start_action_count;

// Whether the popup is currently open -- read by wm_render.c (draw or
// not) and wm_input.c (route a click here first while open, and to
// pick the taskbar Start button's highlight color).
extern int start_menu_open;

// The menu's outer rect and its row pitch. Everything inside is derived
// from these two by the row walker below, so nothing outside this file
// re-derives where a row is -- tools/lib/gui_flow.py used to hardcode those
// numbers and they drifted. Valid whether or not the menu is open.
void start_menu_geometry(int *out_x, int *out_y, int *out_w, int *out_h,
                         int *out_item_h);
// WITH `desktop.start.layout` = menu it is a column with submenus instead
// (start_cascade.h), and every function here answers for that; a letter typed
// into it, or its Find, turns it into the panel's search without the folders.
int start_menu_is_column(void);
void start_menu_find(void);
void start_menu_release(int mx, int my);     // the left button let go
void start_menu_draw_submenus(struct ugfx_surface *s);   // once a frame, after start_menu_draw()
struct gui_app;
void start_menu_launch(const struct gui_app *a);         // runs it, and into the history
// Asks the compositor how tall the menu may be, which the rows are then fitted
// to. A round trip: at an opening and when a setting moved, never in a draw.
void start_menu_find_room(void);

// What a reported row IS. The sidebar's folders and actions are always
// present; app rows are the SELECTED folder's, or the search results
// while a query is typed; the search field reports itself as a row so a
// test can click it without knowing the layout.
enum start_row_kind {
    START_ROW_CATEGORY = 0,
    START_ROW_ACTION,
    START_ROW_APP,
    // The description of whatever row the pointer or the keyboard is
    // on, from the entry's `Comment=` -- reported for its TEXT with an
    // empty rect, since each app row now draws its own as a second line.
    // Never hit-tested.
    START_ROW_DESC,
    START_ROW_SEARCH,
    START_ROW_SETTINGS,   // the header's button: opens System Settings
    // A search's other rows (start_search.h) -- these stay LAST, the draw
    // takes everything from HEADER on as the result column's: a section's
    // heading (never hit-tested), a setting or a settings page, a sum's
    // answer, and the row opening every match in System Settings.
    START_ROW_HEADER,
    START_ROW_SETTING,
    START_ROW_SUM,
    START_ROW_MORE,
    START_ROW_ENTRY,      // the column's: a command, or one opening a submenu
};

// Walk every row the menu currently DRAWS, in one call per row: the
// categories, the system actions, the visible app rows, then the search
// field. Returns 0 past the end. Any out pointer may be NULL.
//
// `selected` is 1 for the current folder and for the keyboard-
// highlighted app row -- the two things a screenshot cannot tell from a
// hover.
int start_menu_row_count(void);
int start_menu_row_info(int n, const char **label, int *kind,
                        int *x, int *y, int *w, int *h, int *selected);

// Where an app row's icon is drawn, and how big -- 0 for any other
// row. For a test comparing those pixels against the source file; the
// offsets are this file's and nothing else should re-derive them.
int start_menu_row_icon(int n, int *x, int *y, int *sz);

// What the description strip currently says: the `Comment=` of the row
// under the pointer, or of the keyboard's selection, or "" when neither
// has one. Never NULL.
const char *start_menu_description(void);

// How the app column is scrolled: the first row SHOWN, and how many
// rows the open folder has in total. A folder taller than the pane
// scrolls (the wheel, the arrows, Page Up/Down), which is the one place
// a row index and a screen position stop being the same number.
void start_menu_scroll_state(int *out_first, int *out_total);

// Wheel notches at (mx, my): 1 when they were over the menu.
int start_menu_wheel(int mx, int my, int notches);

// The typed query ("" when none) and the selected folder's label --
// state a test would otherwise have to read off pixels.
const char *start_menu_query(void);
const char *start_menu_category(void);

// The nth Recent name as the menu showed it when it last closed, or NULL past
// the end -- what `diag start` prints so a test can see that Recent did not
// reorder under the pointer as a launch from the menu recorded itself.
const char *start_menu_recent_shown(int n);

// The app whose row (mx, my) is on, or NULL.
const struct gui_app *start_menu_app_at(int mx, int my);

// The compositor opened it, and closed it. shell_close() asks for the latter.
void start_menu_opened(void);
void start_menu_closed(void);

// An app pinned or unpinned, by the compositor's own menu: the open folder
// stays the same folder.
void start_menu_set_pin(const char *app_id, int pinned);
// The apps, the pins or the history were read again.
void start_menu_changed(void);
// Decodes every icon an opening can show, at the sizes it shows them.
void start_menu_warm(void);

// With `clear`, over `ground`, which is left showing wherever the card's own
// ground is (ugfx_unmix() wants it on black and on white); else on the card's
// own ground, marked as glass.
void start_menu_draw(int clear, uint32_t ground);
struct win_shell_ground;
void start_menu_ground(struct win_shell_ground *g);

// The pointer moved to (mx, my), (-1, -1) for off it: the hovered control.
int start_menu_hover_at(int mx, int my);
// The settings index arrived: an open search is laid out again.
void start_menu_refresh(void);

int start_menu_handle_click(int mx, int my);   // a press of the left button
void start_menu_update_press(int mx, int my, uint8_t buttons);   // ...and while it is held
int start_menu_key(int key, uint8_t mods);
// What is due by itself, and when the next such thing is (-1: nothing).
void start_menu_update(void);
int start_menu_next_ms(void);

// The scrollbar, 0 when the folder fits; `wide` is where it is heading.
int start_menu_scrollbar(int *x, int *y, int *w, int *h, int *thumb_y, int *thumb_h, int *wide);
int start_menu_scrollbar_grow(void);
// Over the search field's text: the I-beam.
int start_menu_text_at(int mx, int my);

#endif
