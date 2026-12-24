#ifndef ULIB_UINITCTL_H
#define ULIB_UINITCTL_H

#include <stdint.h>
#include "base/uchan_page.h"

#ifdef __cplusplus
extern "C" {
#endif

// The control protocol between init and its clients -- `/bin/service`,
// and everything that restarts or powers off the machine -- over uchan.
//
// WHAT IT REPLACES, and why the old shape existed: a request was a LINE
// APPENDED TO /run/init.ctl and the notification was SIGHUP, because
// "there are no unix sockets here, and no named pipes" -- runit's
// control object plus SysV's `kill -HUP 1`. Neither half could be the
// other: a signal carries no payload, and a file could not be noticed
// because init BLOCKS waiting for children. A channel is both halves at
// once, and it can answer.
//
// **THE FILE AND THE DOORBELL STILL WORK.** init serves both, and
// `/bin/service` falls back to them when no beacon is published -- an
// init too old to answer, or one that failed to open its channel. A
// fallback nothing can reach is a guess (`ata nodma`, `nopat`, TFS3 v1),
// so this one stays producible: stop init's channel and the old path
// carries the same commands.

#define INITCTL_SERVICE "initctl"

#define INITCTL_START    1
#define INITCTL_STOP     2
// The machine, not a service: init stops every service in the reverse of
// its start order, then everything else, then calls SYS_POWEROFF. `name`
// is unused. The reply comes BEFORE any of that starts.
#define INITCTL_REBOOT   3
#define INITCTL_POWEROFF 4
// REALTIME FOR A PROGRAM STARTED BY HAND -- rtkit's MakeThreadRealtime,
// since only init may grant RT. `pid` (0 = the asker) gets `policy` at
// `prio`, or with both 0 the class its listing gives. Granted only when
// that pid's PROGRAM (its exec path, never its say-so) is a loaded
// service's Exec= with a realtime CPUSchedulingPolicy=, or an
// /etc/realtime.d entry's; the listed priority is a CEILING, and a
// request above it is refused, not lowered. `name` is unused. The reply
// carries what was granted in `policy` and `prio`.
#define INITCTL_REALTIME 5
// "Somebody is reading": init publishes its status file (/run's) from
// now on, and writes it on this pass. What the SIGHUP doorbell meant to
// a reader -- a signal to init is root's now (the kill rule, stage B of
// docs/design/users-design.md), and any account may ask this.
#define INITCTL_STATUS   6
// START A SESSION for the account `name` (users D2b): what GDM asks of
// logind once the greeter's password was right. ROOT ONLY -- privd sends
// it after checking the password. init stops the greeter (`Session=none`)
// and starts the desktop as that account (`User=@session`). REFUSED while
// a session runs, or for an account that is root, a system one (uid
// under 1000) or unknown.
#define INITCTL_SESSION  7
// THE SESSION IS LOCKED, or unlocked (users D2c): `name` "on" or "off".
// The text terminals take their login form while it is locked -- the lock
// screen must not be a Ctrl+Alt+F2 away from the session's shell -- and
// their shells again once unlocked. From root or the session's account.
#define INITCTL_LOCK     8
// A SOFT RESTART: as INITCTL_REBOOT, but once everything is stopped the
// kernel applies the staged update and init starts again -- the kernel
// and the firmware do not (systemd's soft-reboot). A full reboot instead
// when the update needs one (UPDATE_REBOOT_REQUIRED_PATH) or the kernel
// refuses.
#define INITCTL_SOFT_RESTART 9

// THE DESKTOP, STARTED: after Exit to shell, or on a text boot, where init
// takes up the graphical target's services too (systemd's `isolate
// graphical.target`; the next boot is as configured). With nobody signed
// in it is the login screen. From root or the seat. `name` is unused.
#define INITCTL_DESKTOP  10

// The desktop's exit code for SIGN OUT: init ends the session and starts
// the greeter again. (0 stays "Exit to shell": the desktop stops and the
// session goes on in the console.)
#define INITCTL_EXIT_SIGN_OUT 10
// The DESKTOP's exit code for RESTART ME, NOW (a `User=@session` service's
// only -- from any other, 11 is EAGAIN as often as not): started again at
// once, with no backoff and no crash count -- Restart desktop, after an
// update replaced it. Not a failure, whatever its Restart= says.
#define INITCTL_EXIT_RESTART  11

// A reply's `result`.
#define INITCTL_OK        0
#define INITCTL_NO_SUCH   1  // no service by that name / no such pid
#define INITCTL_REFUSED   2  // known, but the verb could not be applied
#define INITCTL_NOT_LISTED 3 // REALTIME: that program is on no list
#define INITCTL_TOO_HIGH  4  // REALTIME: above what its listing allows

struct initctl_msg {
    uint32_t verb;
    uint32_t result;   // reply only; a request leaves it 0
    char     name[40];
    int32_t  pid;      // INITCTL_REALTIME only, like the two below
    int32_t  policy;   // SCHED_FIFO / SCHED_RR, or 0 for the listed one
    int32_t  prio;     // 1..99, or 0 for the listed one
};

_Static_assert(sizeof(struct initctl_msg) <= UCHAN_SLOT_BYTES,
               "an initctl message must fit one channel slot");

// RESTART (reboot = 1) OR POWER OFF, the way every caller should: asks
// init, which stops the services first. Returns 0 once init has taken it
// -- the machine goes down shortly, and the caller is among what init
// stops. When init cannot be asked (no channel, no answer) it calls
// SYS_POWEROFF itself, which does not return on success: -1 only if
// that failed too. `reboot --force` is the one caller that skips init
// on purpose -- systemd's `reboot -f`.
int uinitctl_shutdown(int reboot);
// INITCTL_SOFT_RESTART, the same way: 0 once init has taken it; when init
// cannot be asked, the machine is restarted outright.
int uinitctl_soft_restart(void);

// INITCTL_SESSION for `account` (root only; privd after a sign-in): the
// reply's INITCTL_* result, or -1 when init could not be asked.
int uinitctl_session(const char *account);

// INITCTL_DESKTOP: the reply's INITCTL_* result, or -1 when init could not
// be asked. OK is "it is being started", not "it is up".
int uinitctl_desktop(void);

// INITCTL_LOCK: the reply's INITCTL_* result, or -1 when init could not be
// asked. The compositor calls it as its lock screen opens and closes.
int uinitctl_lock(int on);

// INITCTL_REALTIME for `pid` (0 = the caller). Returns an INITCTL_*
// result, or -1 when init could not be asked; on INITCTL_OK the granted
// class is in *got_policy / *got_prio (either may be NULL).
int uinitctl_realtime(int pid, int policy, int prio, int *got_policy, int *got_prio);

// INITCTL_STATUS. 0, or -1 when init could not be asked -- the caller may
// then ring the old doorbell (SIGHUP), which only root's reaches.
int uinitctl_status(void);

#ifdef __cplusplus
}
#endif

#endif
