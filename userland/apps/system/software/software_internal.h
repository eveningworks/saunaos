#ifndef SOFTWARE_INTERNAL_H
#define SOFTWARE_INTERNAL_H

// Software's two halves: software.c is the store (the components, the
// sidebar, the window) and software_updates.c the Updates page -- the
// update engine's window, which was System Update until it folded in here
// (Discover's and GNOME Software's shape). The page is one scrolling item
// the store places and shows; everything inside it is the page's own.

#include "ui/uapp.h"
#include "ui/uui_dialog.h"
#include "ui/uui_scrollview.h"

// The page's events and widget ids start here, clear of the store's.
#define UPD_PAGE_BASE 100
enum {
    UPD_ID_PAGE = UPD_PAGE_BASE, UPD_ID_FILES, UPD_ID_MAIN, UPD_ID_NOTES, UPD_ID_STALE, UPD_ID_BOOTBAR,
    UPD_ID_SERVER_LINK, UPD_ID_CHANNEL_LINK, UPD_ID_VERIFY_LINK, UPD_ID_DIALOG, UPD_ID_CHOICES,
    UPD_ID_SERVERS, UPD_ID_SERVER_EDIT, UPD_ID_TEST, UPD_ID_TABLE, UPD_ID_LOGVIEW, UPD_ID_TABS,
};

// The page and its dialog, for the store's widget table (which shows and
// hides the page): the page where the cards go, the dialog last so it
// draws over everything.
extern struct uui_scrollview upd_page_view;
extern struct uui_dialog upd_dialog;

void upd_page_init(void);                         // before uapp_run()
void upd_page_open(struct uapp *a);               // the window is up: the first check
void upd_page_show(int shown);                    // the store shows the page: keys reach it
void upd_page_layout(int x, int y, int w, int h);
int  upd_page_badge(void);                        // the sidebar's count, 0 for none
// What the store hands on; each answers 1 when it was the page's.
int  upd_page_widget(struct uapp *a, int id, int reason);
int  upd_page_action(struct uapp *a, int code);
int  upd_page_user(struct uapp *a, int kind, int arg);
int  upd_page_key(struct uapp *a, int key, unsigned mods);
void upd_page_check(struct uapp *a);              // F5 and Check server while it is shown
int  upd_page_busy(void);                         // a check or an install is running
int  upd_page_tick(struct uapp *a);               // 1 while something animates
int  upd_page_close(struct uapp *a);              // 0 refuses (an install is stopping first)
void upd_page_draw_over(struct uapp *a);

#endif
