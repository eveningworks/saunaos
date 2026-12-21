#ifndef CARD_WM_H
#define CARD_WM_H
// WHAT A CARD ASKED OF THE COMPOSITOR when it was drawn there, answered in
// the desktop shell (cards.c): the cards moved out of toywm with their code
// (docs/design/deskshell-design.md, stage 3), and these names kept them
// close to what they were.
//
// **A CARD'S GEOMETRY IS ITS WINDOW'S**: wm_flyout_dock() answers (0, 0), so
// every rect a card works out is in the window, and the compositor docks the
// window at the tray's end of the strip. A card needs no rect of its item
// (the tray's, tray.c): it is opened by being told to.
#include <stdint.h>
#include "ui/ugfx.h"
#include "ui/uui.h"
#include "ui/uui_primitives.h"
#include "ui/utheme.h"
#include "media/icon_cache.h"
#include "base/ulog.h"
#include "kapi.h"
#include "keyboard.h"   // KEY_ARROW_* / KEY_MOD_*
#include "rt/sys.h"
#include "win_proto.h"

// The surface a card draws into: the window's, during its draw.
struct ugfx_surface *wm_surface(void);

// A card changed: the window is drawn again (and resized, if its card is
// another size now). The name is the card's; any name redraws.
void wm_overlay_damage(const char *name);
#define WM_REDRAW() wm_overlay_damage(0)
static inline void wm_damage_rect(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; WM_REDRAW(); }
// Opening one card closes the others -- `keep` and Quick Settings, whose
// page it may be, stay (cards.c's table).
void wm_overlay_close_others(const char *keep);

// The things a card starts. NOT A COMMAND LINE: each is a request to the
// compositor, which runs its own (wm_shell.c), so the shell starts nothing
// itself. `path` names which, as toywm's wm_spawn() was called.
void wm_spawn(const char *path, const char *args, int a, int b);

// A setting written OFF THE LOOP (a file rewrite, or the kernel asked to
// write one); `done(rc, ctx)` back on it, as toywm's wm_conf.h did.
int  wm_setting_set(const char *name, const char *value, void (*done)(int rc, void *ctx), void *ctx);
// Moves whenever a setting changed (uapp's on_setting): a card's poll compares.
uint32_t wm_setting_generation(void);

uint64_t wm_frame_ns(void);           // the draw's instant
unsigned wm_anim_ms(unsigned base);   // 0 with animations off, scaled by their speed
int  wm_anim_enabled(void);

#define wm_logf ulogf
// privd's seat actions, asked by this process (base/upriv.h).
int  wm_priv_seat_action(const char *action, const char *const *args);

// The compositor's actions, asked (WIN_REQ_SHELL_ACT).
void cards_lock(void);
void cards_shutdown(void);
void cards_osk_toggle(void);
extern int osk_open;                  // as WIN_EV_SHELL_NEWS last said

// A notice in the corner, through the notification server (ui/unotify.h).
void cards_notice(const char *title, const char *sub, const char *icon);

int  cards_screen_w(void);
// `desktop.tray.KEY`'s always or never, else whether the hardware is there:
// whether the tray shows an item (cards.c, once per settings generation).
int  tray_want_shown(const char *key, int hardware_present);
int  cards_itself(void);              // the card opened itself (WIN_CARD_F_ITSELF)
// The card is done with: a pick made, Esc. The compositor ends it.
void shell_cards_done(void);

// No item's rect here: a card was opened by the compositor, on the tray's ask.
static inline int taskbar_band_hit(int x, int y) { (void)x; (void)y; return 0; }
static inline int tray_item_rect(int id, int *x, int *y, int *w, int *h) {
    (void)id; *x = *y = *w = *h = 0; return 0;
}
static inline void tray_fallback_rect(int *x, int *y, int *w, int *h) { *x = *y = *w = *h = 0; }
static inline int wm_damage_verify_enabled(void) { return 0; }

#endif
