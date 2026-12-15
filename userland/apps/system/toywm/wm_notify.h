#ifndef WM_NOTIFY_H
#define WM_NOTIFY_H

// NOTIFICATIONS: the history in the clock's card, Do Not Disturb, each
// app's own setting, and the server half of WIN_REQ_NOTIFY. The TOAST is
// crash_notice.c's card -- every card it puts up, from a crash to a
// client's notification, comes through wm_notify_note() first, which
// records it and says whether it may show. KDE's notification applet and
// Windows' notification center are the two shapes; this is the first's
// bell with the second's per-app switches.
//
//   desktop.notifications.dnd        on | off
//   desktop.notifications.dnd_for    1h | 4h | off -- how long it lasts
//   ~/.config/notify.conf  app.<name>=on | quiet | off, one per app seen
//                     (quiet: the history only; the name with every
//                     character a key cannot hold as `_`), and
//                     dnd_until=<seconds since 1970> when Do Not Disturb
//                     lifts, 0: until turned off
//
// CRITICAL urgency shows under Do Not Disturb and with an app quieted --
// a remote desktop request, the windows a Close all could not close --
// as freedesktop's critical does. A TRANSIENT one (the desktop's Undo)
// is never kept: it means nothing once its card is gone.

#include <stdint.h>
#include "win_proto.h"

// What a history row does when clicked.
enum nf_target {
    NF_TARGET_NONE = 0,
    NF_TARGET_FILE,     // open `target` with its default app
    NF_TARGET_REPORT,   // Crash Reports on report `target`
    NF_TARGET_CLIENT,   // WIN_EV_NOTIFY (CLICKED) to `pid`, notification `cid`
};

struct nf_note {
    const char *app, *icon, *title, *body;
    int urgency;           // WIN_NOTIFY_URGENCY_*
    int transient;
    enum nf_target target_kind;
    const char *target;
    int pid;               // NF_TARGET_CLIENT's sender
    uint32_t cid;          // ...and the id it was answered
};

// A card is about to go up: record it (unless transient or the app is
// off) and say whether the card may SHOW -- not under Do Not Disturb or
// for a quieted app, unless critical. *hist gets the history row's id,
// 0 when none was kept.
int wm_notify_note(const struct nf_note *n, uint32_t *hist);

// A card was acted on or dismissed: its history row goes with it, as a
// toast answered in Windows leaves its notification center.
void wm_notify_forget(uint32_t hist);

// The server half (wm_client.c): one WIN_REQ_NOTIFY piece. Returns 1 and
// sets *reply when the message was END and must be answered.
int  wm_notify_piece(int pid, int a, int b, int c, const char *text, int *reply);
void wm_notify_close_request(int pid, uint32_t id);
// A client's notification `id` was answered at its card (crash_notice.c).
void wm_notify_answer(int pid, uint32_t id, int action);

int  wm_notify_dnd(void);              // in force now
void wm_notify_tray_init(void);
void wm_notify_poll(void);             // per frame: settings, DND's end, the badge

// THE CLOCK CARD'S LEFT COLUMN: calendar_popup.c owns the card (an
// overlay) and hands this the column's rect and its foot band's height.
// The history newest first with Clear all, Do not disturb as a capsule
// (ui/uui_capsule.h) whose chevron opens the durations, and the link to
// Settings. The bell is gone from the tray: the clock carries the mark
// (tray_set_clock_mark()), a dot for unread, the bell-slash while on.
int  wm_notify_panel_w(void);
void wm_notify_panel_opened(void);   // the card opened: every row seen
void wm_notify_panel_closed(void);
void wm_notify_panel_draw(int x, int y, int w, int h, int foot_h);
// 0 not ours, 1 handled, 2 handled and the card should close (a row
// opened what it was about, the Settings link).
int  wm_notify_panel_click(int x, int y, int w, int h, int foot_h, int mx, int my);
int  wm_notify_panel_hover(int x, int y, int w, int h, int foot_h, int mx, int my);
int  wm_notify_panel_key(int key);   // Esc closes the durations menu first
int  wm_notify_panel_menu_open(void);   // the calendar's controls light for nothing meanwhile
void wm_notify_damage(void);         // the card's

// For `gui notify --json`: the history newest first, unread, DND, and the
// panel's rows, Do not disturb's body and chevron, Clear all, the clock
// that opens it, and the durations menu (its first row; three of them).
struct wm_notify_row_info {
    uint32_t id;
    const char *app, *title, *body;
    int x, y, w, h;
    int cx, cy, cs;          // the row's x, drawn while it is hovered
};
int wm_notify_state(int *unread, int *dnd, int *open, int *rx, int *ry, int *rw, int *rh,
                    int sw[4], int chev[4], int clear[4], int button[4], int menu[4],
                    struct wm_notify_row_info *out, int max);

#endif // WM_NOTIFY_H
