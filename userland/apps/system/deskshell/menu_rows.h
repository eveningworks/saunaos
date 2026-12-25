#ifndef DESKSHELL_MENU_ROWS_H
#define DESKSHELL_MENU_ROWS_H
// THE ROWS OF A MENU FILLED AS IT OPENS: the desktop's right-click menu
// (desk_menu.c) and the cascading Start (start_cascade.c). WHAT A ROW SAYS IS
// COPIED: the applications, the desklets and the settings are all replaced
// while a menu may be up. Everything is freed together, as the next one opens.
#include <stdint.h>
#include "ui/uui_menubar.h"

struct gui_app;

struct menu_rows {
    char **str;
    int nstr, str_cap;
    uint32_t *hash;               // an application's, by its row's code
    int nhash, hash_cap;
    struct uui_menu_item **sub;
    int nsub, sub_cap;
};

const char *menu_keep(struct menu_rows *m, const char *s);      // NULL for "" and for no memory
int menu_keep_hash(struct menu_rows *m, uint32_t h);            // its index, -1
struct uui_menu_item *menu_rows_new(struct menu_rows *m, int n);   // zeroed; NULL for none
void menu_rows_forget(struct menu_rows *m);

// An application's row, its code `base` + menu_keep_hash()'s index. 0: no memory.
int menu_app_row(struct menu_rows *m, struct uui_menu_item *to, const struct gui_app *a, int base);
// The applications by their Start folder, so no list is too long: a row a
// folder, its code `none`. *n rows.
const struct uui_menu_item *menu_app_folders(struct menu_rows *m, unsigned show, int base, int none, int *n);

// Decodes every picture under these rows, before one is asked for.
void menu_rows_warm(const struct uui_menu_item *r, int n);

// The open levels as `"menu":[...]`, in the shape `gui ctxmenu --json` gives
// the compositor's own, (ox, oy) added to every place. Its length.
int menu_rows_report(char *out, int cap, const struct uui_menubar *m, unsigned (*flags)(void *w, int code),
                     int ox, int oy);
#endif
