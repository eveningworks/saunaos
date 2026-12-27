// page.h -- A PROGRAM'S PAGE (the maintainer's B, 2026-12-27): a dark band with its picture, its name and Run,
// what there is to say about it, its settings on one line and its files on another, each opening in place. The page is ONE container
// widget inside a uui_scrollview; it places the launcher's own drop-downs and buttons and draws everything
// round them. It knows nothing of programs: retrolauncher.c fills in texts, rows and controls (fill_page()).
#ifndef RETROLAUNCHER_PAGE_H
#define RETROLAUNCHER_PAGE_H

#include "media/uimg.h"
#include "ui/uui_helptip.h"
#include "ui/uui_widget.h"

// Every string is the owner's and lives until the next fill. `act` is what a click on the thing reports
// (rpage_take()); 0: it is only text.
struct rpage_chip   { const char *text; uint32_t dot; int act; };                      // dot: 0 none
struct rpage_notice { int sev; const char *head, *text, *link; int act; struct uui_item *button; };
struct rpage_link   { const char *text; int act; };
struct rpage_row    { const char *caption, *sub; struct uui_item *control; int dim; };
struct rpage_card   { struct rpage_row row[12]; int n; };
// A line that says what is behind it and opens in place: Settings, over the first two cards, and Files, over the
// links and the third. `link`, beside its arrow while it is open. No `head`: not there.
struct rpage_line   { const char *icon, *head, *text, *link; int act, open; int y, h; };   // y, h: the page's, from its top

// WHAT IS KNOWN OF THE GAME (info.h): its box, a paragraph and a few facts in a card over the lines. `on` 0: not there.
#define RPAGE_FACTS 6
struct rpage_about {
    int on, open;                          // `open`: all of the paragraph, not its first lines
    const struct uimg *box;                // the cover, drawn as it is; NULL: none, and no room kept for it
    struct uui_item *text;                 // the paragraph, a uui_para: selected and copied
    struct { const char *cap, *value; } fact[RPAGE_FACTS]; int nfact;
    const char *from, *from_short;         // "From the LaunchBox Games Database"; where that has no room
    int act_more, act_wrong;               // More, and "Not this game?"
};

enum { RPAGE_LEFT, RPAGE_RIGHT, RPAGE_DRIVES, RPAGE_CARDS };
enum { RPAGE_SETTINGS, RPAGE_FILES, RPAGE_LINES };
#define RPAGE_ACT_LINE 1                   // ..+ RPAGE_LINES: a line opened or shut; the owner's start above
#define RPAGE_ACT0 16
#define RPAGE_HOT 40
#define RPAGE_HELPS 32

struct rpage {
    int x, y, w, h;
    // The owner's.
    const char *title, *meta, *path;
    const struct uimg *pic;                // drawn as it is, in the middle of its frame
    const struct uimg *shot;               // ...or this, fitted to the frame (pics.h): NULL none
    int shot_fill;                         // ...all of it, a DOS screen's
    unsigned shot_gen;                     // the owner's count of the shots it gave: another one, another picture
    uint32_t hero_a, hero_b;               // the band's ground, left to right
    uint32_t ground;                       // the page's: the scroll view's
    struct rpage_chip chip[8];     int nchip;
    int rating;                            // out of 500, as stars under the name; `rated` NULL: none
    const char *score, *rated;             // "4.4", "176 ratings, LaunchBox"
    struct rpage_about about;
    struct rpage_notice notice[6]; int nnotice;
    struct rpage_card card[RPAGE_CARDS];
    struct rpage_line line[RPAGE_LINES];
    struct rpage_link link[4];     int nlink;
    struct uui_item *run, *star, *gear, *more;   // the band's buttons; no run: none shown; no gear: the others
    struct uui_item *items;        int nitems;   // every control the page may show
    struct uui_helptip *help;              // the ? after a caption help_text() knows
    const char *(*help_text)(const char *caption);
    // The page's.
    int view_w, view_h, natural_h, drop_w;
    struct uimg fit; int fit_w, fit_h; unsigned fit_gen;   // `shot` as last fitted
    int frame_x, frame_y, frame_w, frame_h;                // the picture's frame as last placed
    struct { int x, y, w, h, act; } hot[RPAGE_HOT];
    int nhot, hover, armed, taken;
    struct { const char *cap; int x, y; } helps[RPAGE_HELPS];
    int nhelp;
};

void rpage_init(struct rpage *p);
// The page measured for a view this size, its scroll bar left room for. Call after every change of what is on
// it, before the scroll view lays it out. 1 when its height changed.
int  rpage_measure(struct rpage *p, int view_w, int view_h);
int  rpage_box_w(void), rpage_box_h(void);   // the room `about.box` is to fit
int  rpage_take(struct rpage *p);          // the `act` a click committed, once; 0 none

// The ground a program's picture stands on, on its page and in the lists.
void rpage_tile(struct ugfx_surface *s, int x, int y, int w, int h, int radius, int hot);

extern const struct uui_widget_ops rpage_ops;

#endif
