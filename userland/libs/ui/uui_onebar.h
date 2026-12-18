#ifndef UUI_ONEBAR_H
#define UUI_ONEBAR_H

// uui_onebar -- an app's half of the menu bar folded into its toolbar's
// ≡ (ui/uui_menubar.h, "FOLDED"): one row of commands, the menus behind
// the button at its right end, and Ctrl+M to bring the bar back.
//
// THE CHOICE IS THE APP'S, SAVED IN ITS OWN OPTIONS FILE -- KDE keeps
// MenuBar= in each app's rc the same way: `menubar=on` in
// ~/.config/<app>.conf shows the bar, anything else leaves it folded.
//
//     uui_onebar_load(g_menu, "imgview");          // at start
//     case CMD_MENU: uui_onebar_open(g_menu, g_tb, CMD_MENU); break;
//     if (uui_onebar_command(g_menu, "imgview", code)) relayout();
//     if (uui_onebar_key(g_menu, "imgview", key, mods)) relayout();
//
// AN APP WITH desc.on_command MAKES NONE OF THESE CALLS: its ≡ item is
// `command=menu` (UUI_CMD_MENU) and uapp does all four (ui/uapp.h).
//
// The ≡ button is the toolbar's own item (`icon=tb-menu ... end` in a
// .ui file), so it overflows, greys and reports itself as any button.

#include "ui/uui_menubar.h"
#include "ui/uui_toolbar.h"

#ifdef __cplusplus
extern "C" {
#endif

// Folds the bar unless the app's options file says `menubar=on`.
void uui_onebar_load(struct uui_menubar *m, const char *app);

// 1 when `code` is the ≡ menu's "Show the menu bar": the bar is flipped
// and the choice saved, and the caller lays its window out again.
int uui_onebar_command(struct uui_menubar *m, const char *app, int code);

// Ctrl+M, the same flip. 1 when it was that key.
int uui_onebar_key(struct uui_menubar *m, const char *app, int key, unsigned mods);

// Opens the bar's menus under the toolbar item whose code is `code`.
void uui_onebar_open(struct uui_menubar *m, const struct uui_toolbar *t, int code);

#ifdef __cplusplus
}
#endif

#endif
