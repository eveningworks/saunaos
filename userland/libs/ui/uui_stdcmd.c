// uui_stdcmd -- see ui/uui_stdcmd.h.
#include "ui/uui_stdcmd.h"
#include <string.h>

// One spelling each. Redo is Ctrl+Y, as every SaunaOS app already binds it
// (Windows'); Options has no key, as on Windows and in GNOME.
static const struct uui_stdcmd STD[] = {
    { "quit",       UUI_CMD_QUIT,       "Exit",               "Alt+F4",       0 },
    { "about",      UUI_CMD_ABOUT,      "About",              0,              "tb-info" },
    { "keys",       UUI_CMD_KEYS,       "Keyboard shortcuts", "F1",           "tb-key" },
    { "copy",       UUI_CMD_COPY,       "Copy",               "Ctrl+C",       "tb-copy" },
    { "select_all", UUI_CMD_SELECT_ALL, "Select all",         "Ctrl+A",       "tb-select" },
    { "find",       UUI_CMD_FIND,       "Find...",            "Ctrl+F",       "tb-find" },
    { "options",    UUI_CMD_OPTIONS,    "Options...",         0,              "tb-gear" },
    { "open",       UUI_CMD_OPEN,       "Open...",            "Ctrl+O",       "tb-open" },
    { "save",       UUI_CMD_SAVE,       "Save",               "Ctrl+S",       "tb-save" },
    { "save_as",    UUI_CMD_SAVE_AS,    "Save as...",         "Ctrl+Shift+S", "tb-save" },
    { "undo",       UUI_CMD_UNDO,       "Undo",               "Ctrl+Z",       "tb-undo" },
    { "redo",       UUI_CMD_REDO,       "Redo",               "Ctrl+Y",       "tb-redo" },
    { "recent",     UUI_CMD_RECENT,     "Recent files",       0,              0 },
};
#define NSTD ((int)(sizeof STD / sizeof STD[0]))
_Static_assert(NSTD == UUI_CMD_STD_END - UUI_CMD_QUIT, "one row per UUI_CMD_*, in order");

const struct uui_stdcmd *uui_stdcmd_find(const char *word) {
    for (int i = 0; word && i < NSTD; i++)
        if (!strcmp(STD[i].word, word)) return &STD[i];
    return 0;
}

const struct uui_stdcmd *uui_stdcmd_of(int code) {
    return code >= UUI_CMD_QUIT && code < UUI_CMD_STD_END ? &STD[code - UUI_CMD_QUIT] : 0;
}

const char *uui_stdcmd_words(void) {
    return "quit, about, keys, copy, select_all, find, options, open, save, save_as, undo, redo, recent";
}
