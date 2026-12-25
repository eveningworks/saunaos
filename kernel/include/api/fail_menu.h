#ifndef FAIL_MENU_H
#define FAIL_MENU_H

// A FAILURE SCREEN WITH A MENU: the full screen a crash gets, in amber, for
// a machine that is running but has nothing to show. It only draws; the
// caller has the keyboard.

struct fail_menu_row { const char *label, *note; };   // `note` after it, or NULL

struct fail_menu {
    const char *title, *text;
    const char *found;                 // after "Found: "; NULL for none
    const char *advice;                // below it, or NULL
    const struct fail_menu_row *rows;  // numbered from 1; at most 9
    int count;
    const char *keys, *error;          // dim, below the rows; `error` may be NULL
};

// Draws it with row `sel` marked; again with another `sel`, only the rows.
// `m` is kept until fail_menu_close(), to draw it once more when another
// text console or a desktop has had the screen; the kernel's own console
// collects what is written to it and shows nothing until then. 0: there is no framebuffer to draw on.
int  fail_menu_draw(const struct fail_menu *m, int sel);
void fail_menu_close(void);

#endif
