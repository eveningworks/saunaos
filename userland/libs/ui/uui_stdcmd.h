#ifndef UUI_STDCMD_H
#define UUI_STDCMD_H

// uui_stdcmd -- THE STANDARD COMMANDS: the thirteen nearly every app has,
// each with ONE label, accelerator and icon across the desktop.
// KStandardAction's and Qt's QKeySequence::StandardKey shape. A .ui row
// says `std=save_as` and the builder fills in "Save as...", Ctrl+Shift+S
// and the icon (docs/design/app-commands-design.md, stage 1b).
//
// A standard command's code is its UUI_CMD_* below, delivered to
// uapp_desc.on_command like any other -- except QUIT, ABOUT and KEYS,
// which uapp CARRIES OUT ITSELF and never delivers (ui/uapp.h), and
// RECENT, a menu row that is a submenu of files (ui/uui_recent.h). An app
// wanting its own About writes `command=about` with its own word; `std=`
// always means the toolkit's.

#ifdef __cplusplus
extern "C" {
#endif

// Reserved codes, beside UUI_CMD_MENU (ui/uui_menubar.h): far above any
// app's CMD_* enum.
enum {
    UUI_CMD_QUIT = 0x7FFF0100,   // the window's close, through on_close as Alt+F4 is
    UUI_CMD_ABOUT,               // the About window: name, icon, one line, the build
    UUI_CMD_KEYS,                // the shortcut list, made from the accelerators
    UUI_CMD_COPY,
    UUI_CMD_SELECT_ALL,
    UUI_CMD_FIND,
    UUI_CMD_OPTIONS,
    UUI_CMD_OPEN,
    UUI_CMD_SAVE,
    UUI_CMD_SAVE_AS,
    UUI_CMD_UNDO,
    UUI_CMD_REDO,
    UUI_CMD_RECENT,              // a SUBMENU the toolkit fills: ui/uui_recent.h
    UUI_CMD_STD_END
};

struct uui_stdcmd {
    const char *word;    // what a .ui file's std= says
    int code;            // UUI_CMD_*
    const char *label;   // "Save as..."; ABOUT's is "About" and the builder adds the app's name
    const char *accel;   // api/keycombo.h's spelling, or NULL
    const char *icon;    // an icon_get() name, or NULL
};

// The command a std= word names, or NULL.
const struct uui_stdcmd *uui_stdcmd_find(const char *word);
// The command with this code, or NULL (an app's own code).
const struct uui_stdcmd *uui_stdcmd_of(int code);
// Every word, comma-separated, for a builder error that lists them.
const char *uui_stdcmd_words(void);

#ifdef __cplusplus
}
#endif

#endif
