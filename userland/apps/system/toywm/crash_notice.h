#ifndef CRASH_NOTICE_H
#define CRASH_NOTICE_H

#include <stdint.h>

// THE CRASH NOTICE: a card above the tray when a program crashes --
// "Notepad closed unexpectedly", Details and Reopen -- and one after the
// desktop itself restarted. Windows' "display driver stopped responding
// and has recovered" and KDE DrKonqi's notification, in this desktop's
// shape.
//
// **THE KERNEL SAYS WHAT CRASHED** (QUERY_CRASH, this boot's last eight
// ring-3 crashes, each with a `seq`). The WM polls it; it does not infer
// a crash from a window disappearing, which a clean exit also does.
// Details opens /bin/wm/apps/crashreports on the report.
//
// A PASSIVE overlay (wm_overlay.h): it takes clicks on its cards and
// nothing else, and does not count as "a menu is open". The cards are
// DRAWN by the desktop shell, each on a surface of its own (wm_toasts.h),
// from what this publishes; the overlay row hit-tests them and acts.

extern int crash_notice_open;

// At startup: remember the newest crash, and if it was the desktop's own
// within the last minute, say the desktop restarted.
void crash_notice_init(void);
// From the frame loop; throttled inside to twice a second.
void crash_notice_poll(void);

// A client is gone and its windows are about to close: what they called it is
// kept for a crash card, which may come after them.
void crash_notice_client_gone(int pid);

int  crash_notice_handle_click(int mx, int my);
int  crash_notice_hover_at(int mx, int my);
// On a card -- not the gap between two, nor the column between the remote
// request at the top and the stack at the bottom, which the rect spans.
int  crash_notice_contains(int mx, int my);
// The cards changed (or a hover, or the time left): published again and the
// shell told (wm_notify_toasts_changed()).
void crash_notice_damage(void);
int  crash_notice_rect(int *x, int *y, int *w, int *h);

// FOR THE SHELL'S SURFACES (wm_toasts.c): the cards up now, newest first --
// how many, card i's id and whether it is a remote request, which stands
// apart; the index of card `id` (-1 when gone); every surface put where its
// card goes, the oldest dropped while the stack does not fit; a surface of
// the shell's arrived, so it is told.
int  crash_notice_count(void);
uint32_t crash_notice_id_at(int i, int *remote);
int  crash_notice_index(uint32_t id);
void crash_notice_restack(void);
void crash_notice_shell_ready(void);
void crash_notice_drawn(uint32_t id);   // the shell's first frame of it is on the screen
// For wm_notify.c's publishing: up to `max` cards as the shell draws them.
struct notify_view_toast;
int  crash_notice_fill_view(struct notify_view_toast *out, int max);
// For `gui state`: the newest card's title, and its Details and Reopen
// rects as {x, y, w, h} (w 0 when the card has no such button).
const char *crash_notice_describe(int details[4], int reopen[4]);

// A card with ONE action, for the desktop's own news: "Moved 3 items to
// Box" with Undo. A newer one replaces it -- only the latest can be taken
// back. `act` runs on the compositor's thread when its button is pressed.
void crash_notice_action(const char *title, const char *sub, const char *icon,
                         const char *action, void (*act)(void));

// A card that only TELLS -- "ESD-USB can be pulled out" -- with `button`
// (may be NULL) dismissing it. Never replaces an Undo card. `stays`: until
// dismissed, for news the person must not miss.
void crash_notice_info(const char *title, const char *sub, const char *icon,
                       const char *button, int stays);
// The same from another part of the desktop: `app` names it in the
// history ("Power"); crash_notice_info() is the drives' own.
void crash_notice_info_from(const char *app, const char *title, const char *sub, const char *icon,
                            const char *button, int stays);
// ...with a button that DOES something (`act`, on the compositor's
// thread), but no Undo: it neither replaces an Undo card nor is replaced
// by one -- "Running hot" with Task Manager on it.
void crash_notice_info_act(const char *app, const char *title, const char *sub, const char *icon,
                           const char *button, void (*act)(void));
// `gui toast`: an info card from "Shell", not kept in the history.
void crash_notice_test(const char *title);
// The newest card's close box as {x, y, w, h}; 0 when it has none.
int crash_notice_close_rect(int r[4]);
// Takes down an info card (crash_notice_info_from/_act's) by its title --
// news that stopped being true, or that the person turned off.
void crash_notice_drop_info(const char *title);

// A client's notification (WIN_REQ_NOTIFY, assembled by wm_notify.c):
// its card, whose actions and click answer the sender (WIN_EV_NOTIFY).
void crash_notice_client(int pid, uint32_t id, const char *app, const char *icon,
                         const char *title, const char *body, const char *const *actions,
                         int nact, int urgency, int transient);
// The sender withdrew it, or replaced it: its card goes.
void crash_notice_drop_client(int pid, uint32_t id);
// How long the loop may park before a card's timeout line moves; -1: none.
int crash_notice_wait_ms(void);

// A client's WIN_REQ_NOTICE, one piece of its path at a time.
void crash_notice_piece(int pid, int a, int kind, unsigned flags, const char *text);
// The newest card's action `b` (1..4): its label, and its rect in r.
const char *crash_notice_button(int b, int r[4]);
const char *crash_notice_path(void);   // a file card's file, or NULL
const char *crash_notice_sub(void);
// 1 while the toasts step aside for an open tray card (not drawn, not hit).
int crash_notice_covered(void);

// THE WINDOWS A CLOSE-ALL LEFT OPEN (close_batch.h): a card naming them,
// with Show it (the first, raised) and Force Quit (SIGKILL to each one's
// live client). Held by open_seq, copied -- all `n` of them, so the card
// acts on every window the Close all asked; it goes once every one has.
void crash_notice_stayed(const char *title, const char *sub, const char *icon,
                         const uint32_t *seq, int n);
// Whether `sub` shows WHOLE in the card's two lines of sentence -- the
// same wrap the drawing does, so a caller can shorten what it names.
int crash_notice_sub_fits(const char *sub);

#endif
