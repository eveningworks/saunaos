#ifndef WM_LOGIN_H
#define WM_LOGIN_H
// The login screen and the lock screen -- ONE full-screen overlay
// (users D2b/D2c, docs/design/users-design.md; mockup L1): the clock, the
// account's picture, name and password, the computer's name, Restart and
// Shut down. In the GREETER (toywm --greeter, the `greeter` account) it
// signs in through privd, which asks init for the session; in the
// person's own desktop it LOCKS, and unlocks through privd's check of
// their own password. The compositor never reads /etc/shadow either way.
#include <stdint.h>

#define WM_LOGIN_GREETER 0
#define WM_LOGIN_LOCK    1

extern int wm_login_open;

void wm_login_show(int mode);
// THE SESSION'S OWN ACCOUNT -- its name, full name and whether it has a
// password -- looked up on the worker, so a lock never reads /etc/passwd
// or asks privd on the frame. At start, and again whenever the screen
// goes dark or the saver starts, so a lock on return uses a fresh answer.
// The blurred wallpaper behind the screen is made there too, also on the
// worker, and again whenever the wallpaper or the screen's size changes.
void wm_login_prepare(void);
// Whether the session's account has a password: 1, 0, or -1 not known yet.
int  wm_login_self_has_password(void);
// Each frame: the sign-in's answer from its worker, and the clock.
void wm_login_poll(void);
// Until the trial's countdown next moves (the greeter's "Keep this
// resolution?"); -1 when nothing counts down.
int  wm_login_wait_ms(void);

// The overlay registry's ops (wm_overlay.h).
void wm_login_draw(int mx, int my);
int  wm_login_click(int mx, int my);
void wm_login_update_press(int mx, int my, uint8_t buttons);
int  wm_login_hover_at(int mx, int my);
void wm_login_damage(void);
int  wm_login_key(int key, uint8_t mods);
// Over the password field: the pointer is the text cursor there.
int  wm_login_text_at(int mx, int my);
// The keyboard-layout button's screen rect, where the layout list opens
// above; 0 when the screen is closed or there is one layout.
int  wm_login_keyboard_rect(int *x, int *y, int *w, int *h);
// It hides the whole scene: windows, desktop and taskbar are not drawn.
int  wm_login_covers(void);

// A PASSWORD IS BEING TYPED to the compositor itself -- this screen, or
// the Authentication Required dialog's field: NO key edge of any kind
// reaches a client then, not even the releases (which otherwise go
// straight to the focused one) or a key by position. A window under the
// lock could read the password key by key from its key-ups.
int  wm_keys_private(void);

// For `gui login --json`: the mode, the account shown, the error line,
// BUSY, the characters typed, and each control's rect by name.
int  wm_login_state(int *mode, const char **account, const char **err, int *busy, int *typed);
// "Caps Lock is on" is written under the field.
int  wm_login_caps(void);
// The backdrop: whether the last open found it ready, stale or none,
// how many the worker has made, and whether one is being made.
void wm_login_backdrop(const char **at_open, unsigned *made, int *busy);
int  wm_login_hot(void);   // the lit control or person, wm_login_control()'s index; -1 none
int  wm_login_control(int i, const char **name, int *x, int *y, int *w, int *h);

#endif
