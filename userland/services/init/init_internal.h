// init_internal.h -- what init's files share: a service, the constants
// its keys default to, and each file's names the others call. Not a
// header anything outside userland/services/init/ includes.
#ifndef INIT_INTERNAL_H
#define INIT_INTERNAL_H

#include "rt/sys.h"
#include "target.h"   // TARGET_RESCUE
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "etc_config.h"
#include "setting_abi.h"
#include "syscall_abi.h" // struct ulist_entry
#include "tty_abi.h"     // TTY_VT_COUNT -- the shells on VT2..VTn
#include <fcntl.h>
#include <unistd.h>
#include <sched.h>
#include <sys/resource.h>
#include <pwd.h>    // User=
#include <grp.h>
#include "tmppath.h"

#include "base/uchan.h"
#include "base/uinitctl.h"
#include "base/ulogin.h"
#include "base/ugrow.h"
#include "base/uconf.h"
#include "base/ulistdir.h"

#define SERVICES_DIR   "/etc/services.d"
#define CONTROL_PATH   TMP_RUNDIR "/init.ctl"
#define STATUS_PATH    TMP_RUNDIR "/init.status"

#define SVC_NAME_MAX   24
// After= and Before= are stored as the raw space-separated text and
// resolved to indices only once the WHOLE directory has been scanned --
// a descriptor may name a service whose file has not been read yet, so
// resolving as we parse would depend on listdir order, which is exactly
// what this feature exists to stop depending on. A list that fills the
// field is LOGGED, because a cut one names half a service (a one-shot's
// Before= once lost "netd" at 64 bytes).
#define SVC_DEPS_MAX   256

// A service that dies within this of starting counts as a FAST failure,
// which is what a crash loop is made of. Anything longer ran, did
// something, and stopped -- that is a restart, not a loop, so the
// attempt counter goes back to zero.
#define SVC_FAST_MS    2000
#define SVC_MAX_FAST   5    // consecutive fast failures before giving up

// Restart= -- what a service's EXIT means.
//
// The default is ON_FAILURE, and the reason is a real feature: the Start
// menu's "Exit to shell" makes the desktop return 0, i.e. it ASKED to
// stop. Under `always` init restarted it immediately and the menu item
// silently did nothing. A process that chose to leave stays gone; one
// that crashed or was killed comes back. That is systemd's
// `on-failure`, and it is the sensible default here for the same reason
// it is there.
#define SVC_RESTART_NO         0
#define SVC_RESTART_ON_FAILURE 1
#define SVC_RESTART_ALWAYS     2

// Ready= -- what "started" MEANS for this service.
//
// SPAWN is the default and is what every service did before this
// existed: started is sys_spawn() returning a pid. NOTIFY is systemd's
// Type=notify -- started is the process calling SYS_NOTIFY_READY, and
// anything ordered after it waits.
//
// The default has to be SPAWN, and not only for compatibility: a
// service that never calls the syscall would otherwise hold up
// everything after it for a whole timeout on every boot, so opting IN
// is the only default under which a descriptor that says nothing about
// readiness behaves sensibly.
#define SVC_READY_SPAWN  0
#define SVC_READY_NOTIFY 1

// How long init waits for a `Ready=notify` service to announce itself
// before starting its dependents anyway. Five seconds, against a
// desktop that reaches its first composited frame in well under one on
// every machine this has been run on -- long enough to absorb a slow
// boot, short enough that a service which will never report does not
// look like a hang.
//
// systemd's equivalent (TimeoutStartSec) is 90s and KILLS the unit when
// it expires. Both differ here deliberately: 90s of a black screen is
// not a diagnosis anyone waits for on a machine with one console, and
// killing the service would take a desktop that is merely slow and
// remove it, which is the opposite of what the timeout is protecting.
#define SVC_READY_TIMEOUT_MS 5000

// How long a service gets, after SIGTERM at shutdown, before SIGKILL --
// unless its descriptor says `StopTimeout=`. systemd's TimeoutStopSec is
// 90 s and launchd's ExitTimeOut 20 s; five is the readiness timeout's
// reasoning again: on a machine with one console, a shutdown that sits
// for a minute and a half looks hung, and a service that needs longer
// than five seconds to stop says so in its own descriptor.
#define SVC_STOP_TIMEOUT_MS 5000

struct service {
    char name[SVC_NAME_MAX];
    // exec, args and the NoSession pair are HEAP strings sized to the
    // descriptor's values, never NULL: g_none when absent (svc_str()).
    char *exec;
    // Whitespace-separated arguments, as SYS_SPAWN has always taken --
    // the descriptor format simply had no way to say them, so a service
    // that needed one had to be a program with the arguments baked in.
    // `inetd -p 23 /bin/telnetd` is the first that genuinely does.
    char *args;
    // User=: the account the service runs as (/etc/passwd), empty for
    // root. Resolved at every start, so an edited passwd is seen. Linux's
    // LOGIN_NAME_MAX; a value that FILLS it may have been cut, so it is
    // refused (user_bad) rather than resolved as a shorter, other name.
    char user[256];
    int  user_bad;
    // User=@session: the account whose SESSION is on (users D2b) -- the
    // desktop. It runs only while one is, and as that account.
    int  user_session;
    // Session=none: runs only while NO session is on -- the greeter.
    int  no_session;
    // NoSessionExec= / NoSessionArgs= (users D2c): what a User=@session
    // service runs, AS ROOT, while no session is on -- /bin/login on the
    // console and the VTs, so a text terminal asks instead of staying dark.
    char *nosess_exec;
    char *nosess_args;
    // NoSessionUser= (users D3c): the account a User=@session service runs
    // as, its own Exec=, while no session is on -- fontd, as `greeter`,
    // so the login screen has the machine's fonts. Not switched by a lock.
    char *nosess_user;
    // Stopped to change between its two forms at a session's start or end:
    // the exit is no failure, and it starts again at once.
    int  switching;
    // Seat=yes: with User=, the service is the person AT the machine
    // (CRED_SEAT, abi/cred_abi.h) -- the desktop and the console shells,
    // never a network service. logind's active local session.
    int  seat;
    // Rights=: CRED_RIGHT_* (abi/cred_abi.h) armed with User='s identity --
    // systemd's AmbientCapabilities=, the one admin power a service needs
    // without being root. A word init does not know starts nothing.
    unsigned rights;
    // Sandbox=: the PROMISE_* bits the service keeps (SPAWN_SANDBOX) -- a
    // CEILING it may narrow further in code; systemd's SystemCallFilter=.
    unsigned promises;
    int  sandboxed;
    int  bad_words;    // an unknown word in Rights= or Sandbox=: said, not started
    int  restart;      // SVC_RESTART_*
    int  pid;          // 0 when not running
    unsigned long long started_ms;
    unsigned long long due_ms;  // when it may next be started
    int  fresh;        // its descriptor arrived after boot; see SETTLE_MS
    int  fast_failures;
    int  started_once;
    // What the last run RETURNED, which is the only thing that tells a
    // one-shot that did its job from one that could not: both are down
    // for good, and `Restart=no` never records a failure anywhere else.
    int  last_exit;
    int  stdout_log;            // 1 = stdout goes to the log, 0 = inherited
    int  stderr_as_stdout;      // StandardError=inherit: fd 2 follows fd 1
    char after[SVC_DEPS_MAX];   // names that must be spawned before this
    char before[SVC_DEPS_MAX];  // names this must be spawned before
    int  seen;         // survived the last scan
    int  stopped;      // exited cleanly and asked to stay down
    int  disabled;     // its descriptor is gone -- do not start it again
    // An operator asked for this service to be DOWN (`service stop`).
    // Separate from `stopped` because the two are cleared by different
    // things and one of them must survive a non-zero exit: a service
    // stopped by hand is SIGTERMed, so it dies with 128 + SIGTERM, and
    // reusing `stopped` would leave the restart policy looking at a
    // failure and putting it straight back.
    int  admin_stopped;
    int  gave_up;

    int  ready_mode;   // SVC_READY_*
    // Set when this service called SYS_NOTIFY_READY. Cleared at every
    // start: a restarted service is a new process that has announced
    // nothing yet.
    int  ready;
    // Set when the wait for that announcement ran out. STICKY ACROSS
    // RESTARTS, unlike `ready`, so a service that keeps failing to
    // report cannot re-arm the barrier once per restart and hold its
    // dependents down for the whole crash-loop budget.
    int  ready_timed_out;
    unsigned long long ready_timeout_ms;
    unsigned long long ready_deadline_ms;
    unsigned long long stop_timeout_ms;   // StopTimeout=: SIGTERM to SIGKILL at shutdown
    // CPUSchedulingPolicy=/CPUSchedulingPriority=/Nice=, applied by init
    // to the new pid -- init holds the only right to ask for better.
    int  sched_policy; // SCHED_*, or -1 for none given
    int  sched_prio;
    int  nice;
    int  has_nice;
    // TTY=vt: a TEMPLATE, never started itself -- one instance per text
    // virtual terminal, started on the VT's first switch (init_session.c).
    int  tty_vt;
};

#define VT_FIRST 2
#define VT_LAST  TTY_VT_COUNT

struct vt_shell {
    int wanted;              // VT shown at least once: keep a shell on it
    int pid;
    int switching;           // stopped to change form (login <-> shell): no failure
    int fast_failures, gave_up;
    unsigned long long started_ms, due_ms;
};

// --- User= -------------------------------------------------------------
//
// systemd's User=: the child is started AS the account (SPAWN_CREDS --
// its uid, primary group and every group naming it in /etc/group), with
// HOME, USER, LOGNAME and SHELL from its passwd line in place of init's,
// and XDG's four base directories under that HOME -- pam_systemd's and
// a login shell's job on Linux, here because init is what logs in.
// A root service gets none of the XDG ones (/etc/environment sets none),
// so it can never be steered by a file a person wrote.
// An account that does not exist starts NOTHING, as systemd refuses the
// unit: running it as root instead would turn a typo into privilege.
struct svc_creds {
    struct ulogin_creds lc;   // the account's identity (base/ulogin.h); empty for root
    // Where a SEAT service starts: its account's home, as login(1)
    // chdir()s to pw_dir -- so what the desktop and the console shells
    // start saves a bare name into their home, not into root's `/`. NULL: `/`.
    const char *dir;
};

// --- init.c: the loop ---------------------------------------------------
extern char g_target[SETTING_ABI_VALUE_MAX];   // the boot target, e.g. "graphical"
extern char g_msg[128];                         // the log line being built
extern volatile int g_hup;                      // a doorbell: a request, or a reader
unsigned long long now_ms(void);
void logf1(const char *fmt, const char *a);
void logf2(const char *fmt, const char *a, unsigned b, unsigned c);
void reaped(int pid, int code);                 // a child is gone: whose was it
void watchdog_release(void);

// --- init_service.c: the descriptors and their order ---------------------
//
// THE ARRAY MAY MOVE in load_services(): nothing keeps a `struct service *`
// across a scan.
extern struct service *g_svc;
extern int g_svc_count;
extern int *g_order;                    // g_svc[] indices, in start order
extern struct etc_config_buf g_cfg;     // the last file read_file() loaded
unsigned char *edge(int a, int b);      // a spawns before b
int read_file(const char *path, struct etc_config_buf *buf);
void parse_sched_keys(const char *who, int *policy, int *prio);
void hold_fresh(unsigned long long due);
void load_services(int announce);
int services_changed(void);
struct service *find_service(const char *name);

// --- init_supervise.c: starts, exits, readiness ----------------------------
unsigned long long backoff_ms(int fast_failures);
char *expand_specifiers(const char *in);
int creds_for(const struct service *s, struct sys_spawn_opts *o, struct svc_creds *c);
void creds_release(struct svc_creds *c);
int spawn_in(const char *dir, const char *exec, struct sys_spawn_opts *o, const char *name);
int service_exited(int pid, int code);
void poll_readiness(void);
int count_awaiting_ready(void);
int start_due(void);
int seat_is_lost(void);
int vt_in_use(void);

// --- init_session.c: the login session and the VT shells -----------------
extern char g_session[256];             // the session's account; "" at the login screen
extern uint32_t g_session_id;
extern uint32_t g_ending_id;            // a signed-out session still being killed
extern unsigned long long g_ending_kill_ms;
extern struct vt_shell g_vts[VT_LAST + 1];
int no_session_form(const struct service *s);
int has_no_session_form(const struct service *s);
const char *form_exec(const struct service *s);
const char *form_args(const struct service *s);
int greeter_up(void);
int held_by_session(const struct service *s);   // these two: init_supervise.c
int waits_on_held(const struct service *s);
int session_begin(const char *name);
int session_lock(int from, const char *how);
void session_end(void);
void session_kill_due(void);
void session_boot(void);
struct service *vt_template(void);
void vt_scan(void);
int vt_start_due(void);
int vt_exited(int pid, int code);

// --- init_control.c: /bin/service and the status file ---------------------
extern struct uchan_server g_chan;
extern int g_publish;                   // somebody reads the status file
int serve_channel(void);
void apply_control(void);
void write_status(int settled);

// --- init_shutdown.c -------------------------------------------------------
extern int g_shutdown;                  // -1, or SYS_POWEROFF's argument (POWEROFF_SOFT_RESTART too)
void shutdown_machine(int reboot);

#endif
