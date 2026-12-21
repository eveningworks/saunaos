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

struct notify_view {
    uint32_t magic;
    uint32_t seq;        // the seqlock
    uint32_t serial;     // bumped on every change
    uint32_t count;      // rows in `r`, NEWEST FIRST
    uint32_t dnd;        // Do not disturb is on
    uint32_t pad;
    int64_t  dnd_until;  // when it lifts, seconds since the epoch; 0: until turned off
    char dnd_for[8];     // "1h" | "4h" | "off": what the next switch-on lasts
    struct notify_view_row r[NOTIFY_VIEW_ROWS];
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
