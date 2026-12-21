#ifndef ULIB_UNOTIFYVIEW_H
#define ULIB_UNOTIFYVIEW_H

#include <stdint.h>
#include "win_proto.h"   // WIN_NOTIFY_*_MAX

#ifdef __cplusplus
extern "C" {
#endif

// THE NOTIFICATION HISTORY AS THE COMPOSITOR PUBLISHES IT, for the desktop
// shell to draw (docs/design/deskshell-design.md, stage 3b). toywm keeps the
// store -- the rows, Do not disturb, what a click on a row does -- and
// rewrites this object on every change; the shell only reads it, and asks for
// a change with WIN_REQ_SHELL_NOTIFY. Windows' notification platform is the
// shape: a service holds the history, the shell shows it.
//
// PRIVATE, NOT SHM_USER: notifications are what other programs said to the
// person, so the object is the compositor's and granted to the shell alone,
// which opens it from the compositor's pid (SHM_FROM) -- a squatter holding
// the name is refused.
//
// A SEQLOCK: `seq` is odd while the writer rewrites, and a reader retries
// across a change. `serial` moves on every change.
//
// THE POP-UPS IN THE CORNER are here too, as each card is to be drawn (its
// words, its buttons' labels and looks, its time) and never what a button
// does: the shell draws them (ui/utoast.h) and toywm hit-tests and acts.

#define NOTIFY_VIEW_FMT   "wmnotify/%d"   // the compositor's pid
#define NOTIFY_VIEW_MAGIC 0x3148544Eu     // 'NTH1'
// The store's own cap (toywm's wm_notify.c), mirrored: the object's size is
// fixed when it is made.
#define NOTIFY_VIEW_ROWS  200

struct notify_view_row {
    uint32_t id;         // the store's; a request names this
    uint32_t unread;
    int64_t  when;       // seconds since the epoch
    char app[WIN_NOTIFY_APP_MAX];
    char icon[WIN_NOTIFY_ICON_MAX];
    char title[WIN_NOTIFY_TITLE_MAX];
    char body[WIN_NOTIFY_BODY_MAX];
};

// The compositor's own cap on cards up at once (crash_notice.c), mirrored.
#define NOTIFY_VIEW_TOASTS 3
// A picture card's file: WIN_REQ_NOTICE's pieces, put together.
#define NOTIFY_TOAST_PATH_MAX (WIN_NOTICE_PIECES_MAX * (WIN_TITLE_LEN - 1) + 1)
// A button's words: a client's action (WIN_NOTIFY_ACTION_MAX), or "Always
// allow" and an IPv4 address.
#define NOTIFY_TOAST_LABEL_MAX 32

// A card's shape (`flags`).
#define NOTIFY_TOAST_PICTURE   0x01u   // a file's: its title over the picture, one line, buttons from the left
#define NOTIFY_TOAST_COUNTDOWN 0x02u   // a question with a deadline: the time left where the close box is
#define NOTIFY_TOAST_HELD      0x04u   // its time stands still (the pointer is on it): left_ns as it was
#define NOTIFY_TOAST_TIMED     0x08u   // it runs out: the line along its foot
// A button's look (`style`).
#define NOTIFY_TOAST_PRIMARY 0x01u   // bold: what the card is about
#define NOTIFY_TOAST_DANGER  0x02u   // what loses work
#define NOTIFY_TOAST_BOX     0x04u   // a check box on a line of its own, over the buttons
#define NOTIFY_TOAST_ON      0x08u   // ...ticked

struct notify_view_toast {
    uint32_t id;         // the card's; WIN_REQ_SHELL_TOAST names this
    uint32_t flags;      // NOTIFY_TOAST_*
    int32_t  hot;        // the button under the pointer: 0 the close box, 1-4 the buttons; -1 none
    int32_t  thumb_w, thumb_h;   // a picture card's picture, fitted to the card; 0 for none
    uint32_t pad;
    int64_t  shown_at;   // monotonic ns: "now", "2 min" beside the title is counted from here
    int64_t  left_ns;    // its time left at `at_ns` (TIMED or COUNTDOWN)...
    int64_t  all_ns;     // ...of all it had (TIMED)
    int64_t  at_ns;
    char icon[WIN_NOTIFY_ICON_MAX];
    char title[WIN_NOTIFY_TITLE_MAX];
    char body[WIN_NOTIFY_BODY_MAX];
    char button[4][NOTIFY_TOAST_LABEL_MAX];  // left to right; "" for none
    uint8_t style[4];
    char path[NOTIFY_TOAST_PATH_MAX];        // a picture card's file
};

struct notify_view {
    uint32_t magic;
    uint32_t seq;        // the seqlock
    uint32_t serial;     // bumped on every change
    uint32_t count;      // rows in `r`, NEWEST FIRST
    uint32_t dnd;        // Do not disturb is on
    uint32_t pad;
    int64_t  dnd_until;  // when it lifts, seconds since the epoch; 0: until turned off
    char dnd_for[8];     // "1h" | "4h" | "off": what the next switch-on lasts
    uint32_t ntoasts;    // cards in `t`, NEWEST FIRST
    uint32_t pad2;
    struct notify_view_toast t[NOTIFY_VIEW_TOASTS];
    struct notify_view_row r[NOTIFY_VIEW_ROWS];   // last: a reader copies `count` of them
};

// The writer's (toywm). Makes the object -- a new one, the name unlinked from
// any older -- granted to nobody yet; NULL when it cannot.
// notify_view_grant() lets `pid` open it: 1, or 0 when refused.
// notify_view_release() unmaps one; its object goes once no reader has it.
//
// A GRANT OUTLIVES ITS PID, and pids cycle: a reader gone is shut out by
// making the object again, never by trusting its pid not to come back.
struct notify_view *notify_view_create(void);
int  notify_view_grant(int pid);
void notify_view_release(struct notify_view *v);
// Around a rewrite of the mapped view: the seqlock's two halves, and `serial`.
void notify_view_begin(struct notify_view *v);
void notify_view_commit(struct notify_view *v);

// The reader's: copies the compositor's (`writer`, a pid) view into *out.
// Returns 1, or 0 with *out zeroed when there is none to read (not granted,
// not made, or torn past retrying). Strings are terminated here.
int notify_view_read(int writer, struct notify_view *out);

#ifdef __cplusplus
}
#endif

#endif
