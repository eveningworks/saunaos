// uui_notelist and uui_herocard -- Software's Updates page's two widgets -- through the real router: the
// notes' rows wrap taller when narrower, the folded row says how many hidden notes in which areas, a click
// on it opens them and a second shuts them, a drag across a note selects its text, and the card's buttons
// are reached through it by their own ids, its detail making it taller as it wraps.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include <string.h>
#include "uitest.h"
#include "ui/uui_herocard.h"
#include "ui/uui_notelist.h"

#define LIST_ID 3
#define FILES_ID 11
#define INSTALL_ID 12

static void oki(const char *name, int got, int want) {
    char d[64];
    snprintf(d, sizeof d, "got %d, want %d", got, want);
    utest_check_detail(got == want, name, d);
}

static int natural_h(const struct uui_widget_ops *ops, const void *w) {
    int nw, nh;
    ops->natural_size(w, &nw, &nh);
    return nh;
}

static const struct uui_note NOTES[] = {
    { UUI_NOTE_NEW, 0, "File > Recent files lists the files you opened in this app, from the system's list." },
    { UUI_NOTE_HIDDEN, "Kernel", "The scheduler's idle steal takes the newest waiter." },
    { UUI_NOTE_IMPROVED, 0, "chmod takes symbolic modes (u+x, a=rX, g=u) and -R, -v, -c, --reference." },
    { UUI_NOTE_HIDDEN, "Kernel", "A mount's shared read drains before an exclusive take." },
    { UUI_NOTE_FIXED, 0, "Notepad asks about each unsaved tab when its window is closed." },
    { UUI_NOTE_HIDDEN, "Toolkit", "A paragraph's selection survives a relayout." },
};

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("notelist", "release notes as rows, and the status card above them");

    // ---- the notes ----
    struct uui_notelist l;
    uui_notelist_init(&l);
    oki("six notes are taken", uui_notelist_set(&l, NOTES, 6), 1);
    oki("...three of them shown while the fold is shut", uui_notelist_shown(&l), 3);
    utest_check_detail(strstr(l.fold_text, "3 changes you won't see: Kernel 2, Toolkit 1") != 0,
                       "the folded row counts the hidden notes by area", l.fold_text);
    uui_notelist_set_width(&l, 600);
    int wide = natural_h(&uui_notelist_ops, &l);
    uui_notelist_set_width(&l, 260);
    int narrow = natural_h(&uui_notelist_ops, &l);
    utest_check_detail(narrow > wide, "narrower, the notes wrap onto more lines and the list is taller", "");
    uui_notelist_set_width(&l, 600);

    struct uui_item items[] = {
        { .ops = &uui_notelist_ops, .widget = &l, .id = LIST_ID, .name = "notes" },
    };
    struct uui_layout col = { .dir = UUI_COLUMN, .items = items, .count = 1 };
    struct uitest_win win;
    uitest_window(&win, items, 1, &col, 640, 480);
    oki("a NEW note's chip is drawn, not the page", uitest_pixel_at(&win, l.x + 12, l.para[0].y + 3) !=
                                                    uitest_pixel_at(&win, l.x + 3, l.para[0].y - 3), 1);

    oki("a click on the folded row is the list's", uitest_click_at(&win, l.x + 20, l.fold_y + l.fold_h / 2),
        LIST_ID);
    oki("...it opens: all six shown", uui_notelist_shown(&l), 6);
    oki("...and says it was toggled", l.toggled, 1);
    uitest_relayout(&win);
    utest_check_detail(l.para[3].y > l.fold_y + l.fold_h - 1, "the hidden notes are laid out under the fold", "");
    l.toggled = 0;
    uitest_click_at(&win, l.x + 20, l.fold_y + l.fold_h / 2);
    oki("a second click shuts it", uui_notelist_shown(&l), 3);
    uitest_relayout(&win);

    const struct uui_para *p = &l.para[0];
    uitest_drag_at(&win, p->x + 2, p->y + 3, p->x + 120, p->y + 3, 6);
    oki("a drag across a note selects its text", uui_edit_has_selection(&p->ed), 1);
    oki("...and Ctrl+C is the list's to copy", uui_notelist_key(&l, 0x03, 0), 1);
    const struct uui_para *before = l.para;
    uui_notelist_set(&l, NOTES, 6);
    oki("set again with as many notes, its paragraphs stay where a grab points", l.para == before, 1);
    uitest_window_free(&win);

    // ---- the card ----
    struct uui_herocard c;
    uui_herocard_init(&c);
    uui_button_init(&c.button[0], 0, 0, 0, 0, "Files...", UUI_COLOR_UNSET, UUI_COLOR_UNSET, FILES_ID);
    uui_button_init(&c.button[1], 0, 0, 0, 0, "Install now", UUI_COLOR_UNSET, UUI_COLOR_UNSET, INSTALL_ID);
    uui_herocard_set(&c, "sysupdate", "SaunaOS 0.7.0-dev (077aae32c)",
                     "6 files, 2.3 MiB \xc2\xb7 Dev channel \xc2\xb7 this machine runs 4e4dd4d75 \xc2\xb7 checked 11:30");
    uui_herocard_set_width(&c, 620);
    int one = natural_h(&uui_herocard_ops, &c);
    uui_herocard_set_width(&c, 380);
    int wrapped = natural_h(&uui_herocard_ops, &c);
    utest_check_detail(wrapped > one, "narrower, the detail wraps and the card is taller", "");
    uui_herocard_set_width(&c, 620);
    c.show_bar = 1;
    utest_check_detail(natural_h(&uui_herocard_ops, &c) > one, "with its bar, the card is taller", "");
    c.show_bar = 0;

    struct uui_item citems[] = {
        { .ops = &uui_herocard_ops, .widget = &c, .id = 20, .name = "hero" },
    };
    struct uui_layout ccol = { .dir = UUI_COLUMN, .items = citems, .count = 1 };
    uitest_window(&win, citems, 1, &ccol, 640, 300);
    struct uui_button *b = &c.button[1];
    oki("a click on Install now reaches it by its own id", uitest_click_at(&win, b->x + b->w / 2, b->y + b->h / 2),
        INSTALL_ID);
    utest_check_detail(c.button[0].x + c.button[0].w <= b->x, "Files... sits left of Install now", "");
    c.button[0].label = 0;
    uitest_relayout(&win);
    oki("a button with no label is not shown: the detail and one button", c.nitems, 2);
    uitest_window_free(&win);
    uui_herocard_free(&c);
    uui_notelist_free(&l);
    return uitest_end();
}
