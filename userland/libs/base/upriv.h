#ifndef ULIB_UPRIV_H
#define ULIB_UPRIV_H
// Administrator rights through privd, the root broker -- polkit's and
// UAC's shape, never setuid (docs/design/users-design.md, stage B). A program
// that is not root asks privd for ONE thing: an ACTION from its fixed
// table, or an ELEVATED SPAWN of exactly one command line. privd checks
// who is asking, asks the person through the desktop's prompt, and
// answers. Also the AGENT half: the compositor registers here to draw
// that prompt.
//
// **EVERY CALL BLOCKS UNTIL THE PERSON ANSWERS** (UPRIV_TIMEOUT_MS at
// most): a GUI program asks through ui/uapp.h's uapp_run_then(), off its frame.
//
// **EACH CALL BELOW IS A CONNECTION OF ITS OWN** (base/uchan.h: a ring
// per connection), opened and closed around it -- in the agent's process
// too, beside the agent's, which it leaves alone.
#include <stdint.h>
#include "rt/sys.h"
#ifdef __cplusplus
extern "C" {
#endif

#define UPRIV_SERVICE    "privd"
#define UPRIV_TIMEOUT_MS (5 * 60 * 1000)

// The record types on the channel (base/ubulk.h); `id` pairs an answer
// with its request.
#define UPRIV_T_SPAWN   1   // client: u32 flags, path\0, argv[0]\0 argv[1]\0 ...
#define UPRIV_T_ACTION  2   // client: u32 flags, action\0, arg\0 ...
#define UPRIV_T_ANSWER  3   // privd: i32 0 or -errno
#define UPRIV_T_AGENT   4   // agent: "I draw the prompt" (no payload)
#define UPRIV_T_PROMPT  5   // privd -> agent: headline\0 body\0 action\0 program\0 asker\0
                            //   password_for\0 -- the account whose password to ask, "" for none
                            //   admins\0 -- a STANDARD asker's: who may sign, comma-separated,
                            //     or UPRIV_NO_SIGNER; "" for anyone else's (users D3b2b)
                            //   then key\0 value\0 per detail row (what changes: users D3b)
#define UPRIV_T_VERDICT 6   // agent: u32 1 allow, 0 cancel; then the password\0 if one was asked,
                            //   then the signer\0 -- one of `admins` -- when the prompt listed them
#define UPRIV_T_CANCEL  7   // privd -> agent: close prompt `id`, its asker is gone
#define UPRIV_T_AUTH    8   // client: u32 flags, account\0 password\0 -- is it right?
#define UPRIV_T_RETRY   9   // privd -> agent: prompt `id`'s password was wrong; u32 tries left
#define UPRIV_T_LOGIN  10   // the greeter: u32 flags, account\0 password\0 -- sign in (D2b)
#define UPRIV_T_FORGET 11   // agent: forget every remembered password (no payload)
#define UPRIV_T_LEAVING 12  // agent: the person chose Exit to shell (no payload); answered

// The request's flags. SELF_CONSENT: the asker already asked the
// person on its own terminal -- `sudo` where no desktop draws a prompt.
// privd honours it only on a text boot, or after the desktop said the
// person left it (UPRIV_T_LEAVING) -- never because the desktop is merely
// GONE, or a program would kill it and answer for the person. A typo
// guard, not a boundary: a password is what makes a text prompt one.
#define UPRIV_SELF_CONSENT 1u
// WITH_PASSWORD: the request's first string is the ASKER's password,
// read on its own terminal (`sudo`) -- a right one from an account in
// wheel is consent, at the machine or not, as sudo's is.
#define UPRIV_WITH_PASSWORD 2u
// PROBE, on UPRIV_T_AUTH: does the account have a password at all? The
// password sent is ignored and "" tested, so it answers at once.
#define UPRIV_PROBE 4u
// A wrong password costs this long before the answer (pam_faildelay),
// and the prompt asks this many times before the request is refused.
#define UPRIV_FAIL_DELAY_MS 2000
#define UPRIV_AUTH_TRIES    3
// A STANDARD ACCOUNT's request at the machine is signed by an
// administrator's name and password in the prompt (users D3b2b; polkit's
// auth_admin, UAC's credential prompt), never remembered. `admins` is
// this when no administrator has a password: the prompt only says so and
// the request is refused (EPERM) -- Allow alone would let anyone at a
// Standard account approve their own change.
#define UPRIV_NO_SIGNER "!"

// The actions privd runs itself. Arguments are strings.
#define UPRIV_ACT_SETTIME   "settime"     // seconds since 1970, UTC
#define UPRIV_ACT_MODLOAD   "modload"     // a module's path
#define UPRIV_ACT_MODUNLOAD "modunload"   // a module's name
#define UPRIV_ACT_KILL      "kill"        // pid, signal number
#define UPRIV_ACT_BOOTCFG   "bootcfg"     // grub.cfg's whole new text
// A card's link settings, APPLIED AND SAVED in /etc/net.conf (net/unetlink.h):
// card, which, rates, eee, flow, moderation. `which` NET_LINK_DEFAULTS puts
// the card back on its defaults and forgets what was saved.
#define UPRIV_ACT_NETLINK   "netlink"
// Remote desktop (net/uremote.h, users D3b2a): key, then "=value" or "-",
// per change, over a FIXED set of keys -- uremote_change_ok() says which.
// The prompt lists each as a row, never a password's value.
#define UPRIV_ACT_REMOTEDESKTOP "remotedesktop"
// Device Manager's disable (base/udevice.h): "disable" or "enable", the
// device's id ("pci:00:1b.0"), and "1" to keep it disabled after a
// restart (/etc/devices.conf), else "0".
#define UPRIV_ACT_DEVICE    "device"
// An account's password (docs/design/users-design.md, D2a): account, its current
// password, the new one ("" removes it). Root may set any account's and
// sends no current one; anyone else only their own, with the current one
// ("" when it has none). Never prompted: the current password is the proof.
#define UPRIV_ACT_PASSWD    "passwd"
// Automatic sign-in (users D2b): the account to sign in at boot, or ""
// for the login screen. "" is the seat's without asking -- it only makes
// the machine ask for more; naming an account is ASKED (with its
// password once it has one), and only for the asker's own account.
#define UPRIV_ACT_AUTOLOGIN "autologin"
// What the prompt asks of an administrator at the machine: one of
// `login.admin_prompt`'s choices -- "password", "remember5",
// "remember15" or "consent". A choice that asks LESS than the current one
// is asked, with the password even under "consent"; one that asks more is
// the seat's without asking. sudo and remote sessions are not changed.
#define UPRIV_ACT_ADMINPROMPT "adminprompt"
// The SEAT's, granted to the person at the machine WITHOUT asking --
// logind's set-reboot-to-boot-loader-entry is allow_active: which entry
// the next boot takes, and the screen size it tries.
#define UPRIV_ACT_BOOTENV   "bootenv"     // a boot-menu variable, its value or ""
#define UPRIV_ACT_BOOTMODE  "bootmode"    // a screen size to try, or ""
// ...and who is on this machine remotely: end a remote session, or make it
// view-only (SIGTERM, SIGUSR1, SIGUSR2 to a QUERY_REMOTESESS leader only).
#define UPRIV_ACT_REMOTE    "remote"      // pid, signal number
// ...and the sound the person at the machine hears (users D3b2a): one
// program's volume in /etc/sound.conf, which soundd (root) applies -- the
// program's name, and 0..100 -- and a card's output format in
// /etc/sound-cards.conf (media/usndfmt.h): card, rate, allowed, bits, as
// the file spells them.
#define UPRIV_ACT_APPVOLUME   "appvolume"
#define UPRIV_ACT_SOUNDFORMAT "soundformat"
// The people's accounts (users D3a, base/uusers.h), an administrator's:
#define UPRIV_ACT_USERADD   "useradd"     // name, full name, admin 0/1, password or ""
#define UPRIV_ACT_USERDEL   "userdel"     // name, "keep" or "delete" (its home)
#define UPRIV_ACT_USERMOD   "usermod"     // name, field (admin/real/password), value
// The machine's settings (users D3b, base/usetting.h): name, then "=value"
// to set it or "-" to put back its default, per setting, applied in order.
// A request whose every setting is the SEAT's (display.scale) is granted
// to the person at the machine without asking: the seat's file is root's.
#define UPRIV_ACT_SETTINGS  "settings"
// The most rows one prompt lists: what the dialog shows whole on an 800x600
// screen. A request with more is refused (E2BIG), as any prompt that cannot
// be shown whole is; usetting_apply_admin() asks in batches of it.
#define UPRIV_PROMPT_ROWS   8

// Runs `path` with `argv` (argv[0] included, NULL-terminated) as root,
// as a child of this process -- `o` gives its streams and the rest, as
// sys_spawn_opts() takes them (NULL: the defaults). The pid, or -1 with
// errno: EPERM (privd refused, or this account may not ask), ECANCELED
// (the person said no), ENXIO (no one to ask: the desktop is not
// running), ENOENT (no privd), ETIMEDOUT.
int upriv_spawn(const char *path, char *const *argv, const struct sys_spawn_opts *o,
                unsigned flags);

// Runs one action. `args` is NULL-terminated. 0, or -1 with errno as
// above, or what the action itself failed with.
int upriv_action(const char *action, const char *const *args, unsigned flags);

// upriv_action() with the asker's own password (UPRIV_WITH_PASSWORD):
// sudo's shape for an action. EACCES: the password was wrong.
int upriv_action_password(const char *action, const char *const *args, const char *password);

// AN ACTION ASKED FROM A TERMINAL -- what `sudo` does for a command,
// for a command-line tool's one action (`user add`): root runs it
// straight; an account with a password is asked for it on the terminal
// (`[what] password for NAME: `, UPRIV_AUTH_TRIES times); one without
// is asked through the desktop's prompt, or y/N here when no desktop
// runs. 0, or -1 with errno as upriv_action(), or EINTR when the person
// ended the password prompt (Ctrl+D), ENOTTY when there is no terminal.
int upriv_action_tty(const char *what, const char *action, const char *const *args);

// What a failed upriv_*() call's errno means, in a person's words --
// "the password was wrong", "not allowed" -- for a tool's message.
const char *upriv_strerror(int err);

// upriv_spawn() with the asker's own password, read on its terminal
// (UPRIV_WITH_PASSWORD). EACCES: the password was wrong.
int upriv_spawn_password(const char *path, char *const *argv, const struct sys_spawn_opts *o,
                         const char *password);
// Is `password` the account's? 0 yes; -1 with errno EACCES (no -- after
// UPRIV_FAIL_DELAY_MS), EPERM (not root, and not this account's own),
// ENOENT (no privd). An account with no password matches only "".
int upriv_auth(const char *account, const char *password);
// 1 when the account has a password, 0 when it has none, -1 with errno.
// Root, or the account's own.
int upriv_has_password(const char *account);
// SIGN IN (users D2b), the greeter's alone: privd checks the password and
// asks init to start `account`'s session (INITCTL_SESSION). 0 when it
// has; -1 with errno EACCES (wrong, after the fail delay), EPERM (not the
// greeter, or not a person's account), EBUSY (a session is on), EAGAIN (a
// wrong answer still pending), EIO (init did not answer).
int upriv_login(const char *account, const char *password);
// Sets (or, with `password` "", removes) the account's password --
// UPRIV_ACT_PASSWD. `current` NULL for root. An account's FIRST password
// is asked about in the desktop's prompt, and only from the machine: with
// it set, whoever chose it may use sudo. EPERM, ECANCELED, ENXIO as
// upriv_spawn().
int upriv_passwd(const char *account, const char *current, const char *password);

// An ADMINISTRATOR TOOL's first line -- Disks, the Installer, System
// Update; Windows' requireAdministrator manifest. Root: returns 0 and the
// program carries on. Anyone else: asks privd to run this same program
// with these same arguments elevated, waits for it and EXITS with its
// code (this pid stays what the launcher knows);
// refused or declined, returns -1 with errno, and the program decides
// (an administrator tool exits).
int upriv_elevate_self(char **argv);

// --- the agent (the compositor) ----------------------------------------

struct upriv_prompt {
    uint32_t id;
    const char *headline, *body, *action, *program, *asker;   // into `buf`
    const char *password_for;   // "" when Allow alone answers
    // A Standard asker's (users D3b2b): the administrators who may sign,
    // comma-separated -- the prompt asks for ONE's password and answers
    // with upriv_agent_answer_signed() -- or UPRIV_NO_SIGNER, when the
    // prompt only says why it cannot be allowed. "" for anyone else.
    const char *admins;
    // What the request changes, a row each ("Time zone", "Helsinki -> Stockholm").
    int nrows;
    const char *row_key[UPRIV_PROMPT_ROWS], *row_val[UPRIV_PROMPT_ROWS];
    uint32_t tries_left;        // a RETRY's
    char buf[4096];
};

struct ubulk_client;
// Registers as the prompt's agent. A handle, or NULL when privd is not
// running (try again later). privd believes only the desktop.
struct ubulk_client *upriv_agent_open(void);
// The next prompt to show: 1 with `p` filled, -1 for a cancel of `p->id`
// (close that prompt unanswered), 2 for a RETRY of `p->id` (its password
// was wrong; `p->tries_left` more), 0 for nothing waiting.
int  upriv_agent_next(struct ubulk_client *a, struct upriv_prompt *p);
void upriv_agent_answer(struct ubulk_client *a, uint32_t id, int allow);
// Allow, with the password the prompt asked for.
void upriv_agent_answer_password(struct ubulk_client *a, uint32_t id, const char *password);
// Allow, signed by `signer` (one of the prompt's `admins`) with their password.
void upriv_agent_answer_signed(struct ubulk_client *a, uint32_t id, const char *signer,
                               const char *password);
// The screen locked, or came back from the saver: privd forgets every
// password a `remember` choice of login.admin_prompt was keeping.
void upriv_agent_forget(struct ubulk_client *a);
// The person chose Exit to shell: from now on a terminal's own y/N is
// consent (UPRIV_SELF_CONSENT). Waits for privd to have read it, a second
// at most -- a record from a process already gone is never read.
void upriv_agent_leaving(struct ubulk_client *a);
void upriv_agent_close(struct ubulk_client *a);

#ifdef __cplusplus
}
#endif
#endif
