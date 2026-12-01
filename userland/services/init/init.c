// init -- pid 1, the process every other ring-3 process ends up under.
//
// Stage 2 of docs/design/init-design.md. It does two things, and the second is
// what makes it an init rather than a reaper:
//
//   REAPS. A zombie is only ever cleared by somebody waiting for it, so
//   before init existed an orphan -- a process whose parent died first
//   -- held its slot for the rest of the boot with nothing in the
//   system able to free it. The kernel does the adopting
//   (sched_exit.c's reparent_children()); this side is the loop that
//   then collects them.
//
//   SUPERVISES. It reads the boot TARGET (api/target.h) and starts
//   every service in /etc/services.d whose `Target=` matches, then
//   restarts one that dies. That is what makes the desktop init's
//   child rather than the shell's: its clients are init's
//   grandchildren, and killing the desktop reparents them here instead
//   of stranding them.
//
// ...and it starts them in a DECLARED ORDER. `After=` and `Before=`
// name other services; init topologically sorts them and spawns in that
// order. That is systemd's shape, and the reason to copy it rather than
// SysV's `S20foo` priority number is this repo's own rule against facts
// somebody else has to keep true -- a number needs renumbering the day a
// service is inserted between two others, while a name does not.
//
// ...and `After=` CAN NOW MEAN "usable", not merely "spawned". A
// service whose descriptor says `Ready=notify` is not considered
// started when sys_spawn() returns a pid -- it is started when it calls
// SYS_NOTIFY_READY, which init sees as a bit on its row in
// SYS_PROC_INFO. Anything ordered after it waits for that. That is
// systemd's Type=notify; the default stays `Ready=spawn`, which is
// Type=simple and the honest description of what a fire-and-forget
// spawn can promise.
//
// THE BARRIER ALWAYS EXPIRES, and that matters more than the barrier.
// `ReadyTimeout=` bounds the wait; when it runs out init logs a line
// naming the service and starts the dependents ANYWAY. Same reasoning
// as the crash-loop give-up below and as the ordering cycle: a machine
// that starts nothing has no console left to fix itself from, so no
// key in a descriptor may be able to reach that state. systemd fails
// the dependents instead, which it can afford because it has a rescue
// target and a journal to read afterwards.
//
// WHY A DIRECTORY OF FILES rather than a compiled-in list: it is the
// same call the Start menu already made when it stopped being a C table
// and became /usr/wm/applications. Adding a service is dropping a file, and
// the format is the parser every other config file here uses. See
// data/etc/services.d/README.md.
//
// THE GIVE-UP MATTERS MORE THAN THE RESTART. `Restart=always` with no
// limit turns a binary that faults at its entry point into a machine
// that spins forever starting it, which is worse than a desktop that is
// simply down -- there is no console left to fix it from. So a service
// that keeps dying QUICKLY is declared a crash loop and left down with
// a line saying so, which is systemd's StartLimitBurst. The backoff
// between attempts is the other half: it doubles, so a service that is
// merely slow to become healthy is not hammered.
//
// THREE STATES, and only the last one polls:
//
//   - Something running, nothing due to restart: blocks in waitpid(-1)
//     and consumes NOTHING until a child dies.
//   - No children at all (a `text` boot with no services): sleeps.
//     waitpid(-1) answers -1, which is PERMANENT -- see its ABI
//     comment -- so there is nothing to block on. A yield loop here
//     would burn a core forever and make every CPU figure meaningless.
//   - A restart pending, or a readiness barrier outstanding: polls with
//     waitpid_nohang, since a blocking wait has no deadline and neither
//     a backoff expiring nor a service calling SYS_NOTIFY_READY wakes a
//     waiter. Both are bounded -- a backoff by its table, a barrier by
//     ReadyTimeout= -- so this state ends on its own.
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

#define SERVICES_DIR   "/etc/services.d"
#define TARGET_SETTING "system.default_target"

// THE CONTROL CHANNEL: a request file plus a doorbell.
//
// /bin/service appends `<verb> <name>` to CONTROL_PATH and sends SIGHUP;
// init reads every line, acts, and deletes the file. That is runit's
// `supervise/control` object plus SysV's `kill -HUP 1`, and it is the
// shape that ports: there are no unix sockets here for systemd's D-Bus
// and no named pipes for /run/initctl.
//
// THE SIGNAL IS THE WAKE, NOT THE MESSAGE, and it has to be: with a
// service running init BLOCKS in waitpid(-1), so a file written while
// the desktop is up is not noticed until something dies. The handler
// carries no payload (a signal cannot), which is why the verb is in a
// file and the file is read by the loop rather than by the handler.
//
// STATUS_PATH is the answer coming back -- one line per service,
// rewritten whenever anything changes, because init is the only thing
// that knows a service is down ON PURPOSE rather than merely absent
// from the process table. runit writes the same file per service; this
// one is text and greppable, so `cat` is a working `service list`.
//
// BOTH LIVE IN /run, which is the FHS's directory for runtime state and
// is what this comment used to say it wanted while settling for /tmp.
// The settling stopped being tenable when /tmp became a MOUNT POINT one
// of init's own services mounts (data/etc/services.d/tmpfs): init's
// control channel cannot live under a filesystem init is responsible
// for putting there, and a status file written before that mount would
// be hidden by it.
//
// /run is not emptied at boot, so a request left by a machine that lost
// power would otherwise be obeyed by the next boot: init deletes the
// control file at startup for that reason.
#include "base/uchan.h"
#include "base/uinitctl.h"
#include "base/ulogin.h"
#include "base/ugrow.h"
#include "base/uconf.h"
#include "base/ulistdir.h"
#include <stdarg.h>

// How long init parks when nothing is due. A BACKSTOP, not a poll --
// a child dying and a client's request both wake it -- so it is long
// enough to cost nothing and short enough that a missed wake is a pause
// rather than a hang.
// The LONGEST init parks when nothing is due. A backstop -- a child
// dying and a client's request both wake it -- so it is long enough to
// cost nothing while idle. It is CLAMPED by the next scheduled deadline
// (next_due_ms below), which is the part that is not optional: a
// service whose restart backoff expires during the park would otherwise
// wait out the whole of it, which is how a 2 s value here failed four
// of tools/tests/sweep/init_test.py's readiness checks. The compositor clamps its
// own wait the same way, against its clients' timers.
#define CHAN_WAIT_MS 2000

// A DESCRIPTOR ADDED AFTER BOOT WAITS THIS LONG BEFORE ITS FIRST START,
// and each later arrival restarts the wait for every one still waiting,
// so a set copied in one file after another starts as a set. Started on
// the first file alone, a service runs before an After=/Before= partner
// is even loaded -- an order init cannot take back. Removals and edits
// are NOT delayed (rm-then-kill must not restart the service), and
// any `service` request (`reload` among them) ends the wait, as an
// explicit daemon-reload is the only thing that loads a unit in systemd.
#define SETTLE_MS 1000
static int g_booted;   // the boot's own scan is done; later ones settle
static int g_arrived;  // a scan added a fresh descriptor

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

// Backoff between attempts, indexed by consecutive fast failures. The
// first restart is immediate on purpose: a desktop the user just killed
// should come straight back, and only a service that is actually
// failing pays the wait.
static const int SVC_BACKOFF_MS[] = { 0, 250, 500, 1000, 2000 };

// Long enough that an idle machine wakes ~4 times a second. A backstop,
// not the mechanism: an adopted zombie wakes init (the kernel's
// reparent_children() notifies the heir), and every wake DRAINS what is
// reapable rather than taking one -- a poll that is load-bearing is a
// poll whose interval is a correctness constant.
#define IDLE_SLEEP_MS  250

// How finely a pending backoff is checked. Only ever used while a
// restart is actually due, never on an idle machine.
#define POLL_SLEEP_MS  50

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
// After SIGKILL, how long init waits for the corpse before going on.
// SIGKILL cannot be caught, so this only ever covers a process the
// kernel has not run yet; init never waits on a service unbounded.
#define SVC_KILL_GRACE_MS 1000
// What everything that is not a service gets between the final SIGTERM
// and SIGKILL -- systemd-shutdown's and sysvinit's killall5 pause.
#define OTHERS_GRACE_MS 2000
#define STOP_POLL_MS 20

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
    // virtual terminal, started on the VT's first switch (vt_shells below).
    int  tty_vt;
};

// Every service init has read, GROWN ON DEMAND (base/ugrow.h) as
// descriptors appear -- it held 16, then 64, and each cap silently lost
// the services past it. A row's index is its identity for the order and
// the edges below, so rows are only ever appended. THE ARRAY MAY MOVE
// in load_service(): nothing keeps a `struct service *` across a scan.
static struct service *g_svc;

static int g_svc_count, g_svc_cap;
static char g_target[SETTING_ABI_VALUE_MAX];
static struct etc_config_buf g_cfg;
// What an absent (or unallocatable) string field holds: "" that is never freed.
static char g_none[1];

// A descriptor key into `*field`, at its length; g_none when absent.
static void svc_str(char **field, const char *key) {
    char *v = uconf_buf_dup(&g_cfg, 0, key);
    if (*field && *field != g_none) free(*field);
    *field = v ? v : g_none;
}
static char g_msg[128];
static unsigned long long g_fs_gen;
// THE SESSION'S ACCOUNT (users D2b), "" while the greeter is up -- the
// one thing logind keeps here: which account the desktop runs as.
static char g_session[256];
// ITS NUMBER, stamped into the cred of everything the session starts
// (abi/cred_abi.h) -- logind's session id -- so Sign out can find every
// process of it, its children included. 0 while the greeter is up.
static uint32_t g_session_id;
// A session that ended: its processes were asked to stop, and those left
// at `g_ending_kill_ms` are killed (session_kill_due()).
static uint32_t g_ending_id;
static unsigned long long g_ending_kill_ms;
// SIGTERM to SIGKILL for a signed-out session's processes: systemd's
// stop timeout is 90 s, but nothing here waits on a session's apps to save.
#define SESSION_KILL_MS 5000

static uint32_t new_session_id(void) {
    static uint32_t last;
    if (++last == 0) last = 1;
    return last;
}

static unsigned long long now_ms(void) {
    return sys_monotonic_ns() / 1000000ull;
}

static void logf1(const char *fmt, const char *a) {
    snprintf(g_msg, sizeof g_msg, fmt, a);
    sys_eprint(g_msg);
}

// A string and two numbers -- the shape a "this is N, the limit is M"
// message needs. Its own function rather than a variadic one because
// init's whole logging surface is three call shapes and a va_list here
// would be the only one.
static void logf2(const char *fmt, const char *a, unsigned b, unsigned c) {
    snprintf(g_msg, sizeof g_msg, fmt, a, b, c);
    sys_eprint(g_msg);
}

// --- the boot target -------------------------------------------------

// Asks the kernel's settings registry rather than reading
// /etc/saunaos.conf directly, so a `target=text` word on the GRUB line --
// which the kernel applies as a LIVE value without writing the file --
// is what init sees. Reading the file here would silently ignore the
// override, which is precisely the escape hatch a desktop that faults
// on boot depends on.
static void load_target(void) {
    struct setting_msg msg;
    k_memset(&msg, 0, sizeof msg);
    msg.op = SETTING_OP_GET;
    k_strlcpy(msg.name, TARGET_SETTING, sizeof msg.name);

    if (sys_setting(&msg) == 0 && msg.value[0]) {
        k_strlcpy(g_target, msg.value, sizeof g_target);
    } else {
        // No registry answer is not a reason to start nothing: a kernel
        // that cannot say what it is for still has a desktop, and a
        // machine that boots to a blank screen because a syscall failed
        // is a worse outcome than one that boots to the wrong target.
        k_strlcpy(g_target, "graphical", sizeof g_target);
        sys_eprint("init: could not read " TARGET_SETTING
                   ", assuming graphical\n");
    }
    logf1("init: target %s\n", g_target);
}

// --- service descriptors ---------------------------------------------

// A descriptor is read WHOLE, at its own size (base/uconf.c); g_cfg is
// reused from one descriptor to the next, so the last one is freed
// before each read. The one refusal left is a file over the sanity
// bound, and it is SAID with both figures: the next line a reader sees
// is "has no Exec=", which would otherwise present a size problem as a
// broken service.
static int read_file(const char *path, struct etc_config_buf *buf) {
    etc_config_buf_free(buf);
    if (uconf_load(path, buf)) return 1;
    struct sys_stat st;
    if (sys_stat(path, &st) == 0 && st.size > ETC_CONFIG_FILE_MAX)
        logf2("init: %s is %u bytes, over the %u a config file may be -- not read\n",
              path, (unsigned)st.size, (unsigned)ETC_CONFIG_FILE_MAX);
    return 0;
}

// CPUSchedulingPolicy=/CPUSchedulingPriority= from g_cfg, for a service
// descriptor and an /etc/realtime.d entry alike: *policy is SCHED_*, or
// -1 when absent or bad (said, naming `who`), and *prio 1..99 under RT.
static void parse_sched_keys(const char *who, int *policy, int *prio) {
    char sp[16];
    *policy = -1;
    *prio = 0;
    if (etc_config_buf_get(&g_cfg, "CPUSchedulingPolicy", sp, sizeof sp)) {
        if (k_strcmp(sp, "fifo") == 0)       *policy = SCHED_FIFO;
        else if (k_strcmp(sp, "rr") == 0)    *policy = SCHED_RR;
        else if (k_strcmp(sp, "other") == 0) *policy = SCHED_OTHER;
        else logf1("init: %s has an unknown CPUSchedulingPolicy=, ignoring it\n", who);
    }
    if (*policy == SCHED_FIFO || *policy == SCHED_RR) {
        char *end = 0;
        *prio = etc_config_buf_get(&g_cfg, "CPUSchedulingPriority", sp, sizeof sp)
                ? (int)strtol(sp, &end, 10) : 0;
        if (!end || *end || *prio < SCHED_RT_PRIO_MIN || *prio > SCHED_RT_PRIO_MAX) {
            logf1("init: %s needs a CPUSchedulingPriority= of 1..99, ignoring its policy\n", who);
            *policy = -1;
            *prio = 0;
        }
    }
}

static void load_service(const char *file) {
    char *path = 0;
    if (asprintf(&path, SERVICES_DIR "/%s", file) < 0) path = 0;
    int read = path && read_file(path, &g_cfg);
    if (!read) logf1("init: could not read %s\n", path ? path : file);
    free(path);
    if (!read) return;

    char want[SVC_NAME_MAX];
    // No Target= means EVERY target. That is the useful default: a
    // service with no opinion should run on a text boot as well as a
    // graphical one, and requiring the key would make the common case
    // the verbose one.
    if (etc_config_buf_get(&g_cfg, "Target", want, sizeof want)
        && k_strcmp(want, g_target) != 0)
        return;

    char name[SVC_NAME_MAX];
    if (!etc_config_buf_get(&g_cfg, "Name", name, sizeof name))
        k_strlcpy(name, file, sizeof name);

    // A RESCAN UPDATES IN PLACE. Matching on Name means a service keeps
    // its pid, its failure count and its backoff across a reload -- a
    // fresh entry would look "not running" and be started a second time,
    // which is how a live-reload feature turns into a fork bomb.
    struct service *s = 0;
    for (int i = 0; i < g_svc_count; i++)
        if (k_strcmp(g_svc[i].name, name) == 0) { s = &g_svc[i]; break; }

    if (!s) {
        if (!UGROW(g_svc, g_svc_cap, g_svc_count + 1)) {
            logf1("init: out of memory, ignoring %s\n", file);
            return;
        }
        s = &g_svc[g_svc_count++];
        k_memset(s, 0, sizeof *s);
        k_strlcpy(s->name, name, sizeof s->name);
        s->exec = s->args = s->nosess_exec = s->nosess_args = s->nosess_user = g_none;
        if (g_booted) s->fresh = g_arrived = 1;
    }
    s->seen = 1;
    s->disabled = 0;

    // Exec is the one key with no sensible default: a service with no
    // command is not a service. Refused loudly -- a descriptor that
    // silently does nothing is indistinguishable from one that is not
    // being read at all.
    //
    // AN EMPTY exec IS THE "cannot be started" STATE, and returning
    // without setting it is what made the refusal a lie: the entry is
    // already in g_svc[] by this point, so start_due() spawned the
    // empty path five times over while the log claimed it was ignored.
    // It is deliberately NOT the `disabled` flag, which is sticky
    // across rescans -- a descriptor that gains an Exec= later is
    // re-read here and starts, with no separate un-disable step.
    svc_str(&s->exec, "Exec");
    if (!s->exec[0]) {
        logf1("init: %s has no Exec=, will not start it\n", file);
        return;
    }

    // TTY=vt makes it a TEMPLATE (systemd's getty@/autovt@): see
    // vt_shells below. Read on every scan, like every other key.
    char tty[8];
    s->tty_vt = 0;
    if (etc_config_buf_get(&g_cfg, "TTY", tty, sizeof tty)) {
        if (k_strcmp(tty, "vt") == 0) s->tty_vt = 1;
        else logf1("init: %s has an unknown TTY=, ignoring it\n", s->name);
    }

    // Absent is an empty argument string, not a missing one: a service
    // with no arguments is the common case and says nothing.
    svc_str(&s->args, "Args");
    if (!etc_config_buf_get(&g_cfg, "User", s->user, sizeof s->user))
        s->user[0] = '\0';
    s->user_bad = strlen(s->user) >= sizeof s->user - 1;
    char seat[8];
    s->seat = 0;
    if (etc_config_buf_get(&g_cfg, "Seat", seat, sizeof seat)) {
        if (k_strcmp(seat, "yes") == 0) s->seat = 1;
        else if (k_strcmp(seat, "no") != 0) logf1("init: %s has an unknown Seat=, using no\n", s->name);
    }
    if (s->user_bad) logf1("init: %s has a User= too long to be an account -- not starting it\n", s->name);
    s->user_session = !s->user_bad && strcmp(s->user, "@session") == 0;
    char sess[8];
    s->no_session = etc_config_buf_get(&g_cfg, "Session", sess, sizeof sess) && strcmp(sess, "none") == 0;
    svc_str(&s->nosess_exec, "NoSessionExec");
    svc_str(&s->nosess_args, "NoSessionArgs");
    svc_str(&s->nosess_user, "NoSessionUser");

    // Absent means unconstrained, which is the common case and must
    // stay the terse one. Cleared rather than left alone, so removing
    // the key from a descriptor and letting init rescan actually drops
    // the constraint.
    if (!etc_config_buf_get(&g_cfg, "After", s->after, sizeof s->after))
        s->after[0] = '\0';
    if (!etc_config_buf_get(&g_cfg, "Before", s->before, sizeof s->before))
        s->before[0] = '\0';
    if (k_strlen(s->after) == sizeof s->after - 1 || k_strlen(s->before) == sizeof s->before - 1) {
        snprintf(g_msg, sizeof g_msg, "init: %s: an After=/Before= list is %u bytes or more -- cut\n",
                 s->name, (unsigned)(sizeof s->after - 1));
        sys_eprint(g_msg);
    }

    char restart[16];
    s->restart = SVC_RESTART_ON_FAILURE;
    if (etc_config_buf_get(&g_cfg, "Restart", restart, sizeof restart)) {
        if (k_strcmp(restart, "no") == 0)          s->restart = SVC_RESTART_NO;
        else if (k_strcmp(restart, "always") == 0) s->restart = SVC_RESTART_ALWAYS;
        else if (k_strcmp(restart, "on-failure") != 0)
            // An unrecognised value keeps the default rather than
            // failing the boot, like every other /etc reader here -- but
            // it SAYS so, because a typo that silently changes a restart
            // policy is found the day the service dies and stays dead.
            logf1("init: %s has an unknown Restart=, using on-failure\n",
                  s->name);
    }

    // systemd's StandardOutput=, with its default: a service's output
    // belongs in the log, tagged with the service's name, rather than on
    // a console nothing is watching once the compositor owns the screen.
    // `inherit` is the opt-out, for something that genuinely writes to
    // the terminal it was started from.
    char out[16];
    s->stdout_log = 1;
    if (etc_config_buf_get(&g_cfg, "StandardOutput", out, sizeof out)) {
        if (k_strcmp(out, "inherit") == 0) s->stdout_log = 0;
        else if (k_strcmp(out, "log") != 0)
            logf1("init: %s has an unknown StandardOutput=, using log\n",
                  s->name);
    }

    // systemd's StandardError=, with its two values that mean something
    // here. `kmsg` (the default) puts fd 2 on the kernel log, where a
    // service with nobody watching belongs.
    // `inherit` is systemd's meaning of the word -- the SAME place as
    // stdout -- so the console shell's errors reach its console.
    char err[16];
    s->stderr_as_stdout = 0;
    if (etc_config_buf_get(&g_cfg, "StandardError", err, sizeof err)) {
        if (k_strcmp(err, "inherit") == 0) s->stderr_as_stdout = 1;
        else if (k_strcmp(err, "kmsg") != 0)
            logf1("init: %s has an unknown StandardError=, using kmsg\n",
                  s->name);
    }

    char ready[16];
    s->ready_mode = SVC_READY_SPAWN;
    if (etc_config_buf_get(&g_cfg, "Ready", ready, sizeof ready)) {
        if (k_strcmp(ready, "notify") == 0) s->ready_mode = SVC_READY_NOTIFY;
        else if (k_strcmp(ready, "spawn") != 0)
            // Same call as Restart= above: keep the default rather than
            // fail the boot, but SAY so. A typo here would otherwise
            // read as "readiness silently does not work", which is the
            // hardest kind of not-working to find.
            logf1("init: %s has an unknown Ready=, using spawn\n", s->name);
    }

    char timeout[16];
    s->ready_timeout_ms = SVC_READY_TIMEOUT_MS;
    if (etc_config_buf_get(&g_cfg, "ReadyTimeout", timeout, sizeof timeout)) {
        int ms = atoi(timeout);
        // Zero or negative is not a shorter wait, it is a request for a
        // barrier that expires before the service can possibly answer --
        // so it is refused rather than honoured. There is no way to
        // spell "wait forever" on purpose, and that is the point: see
        // this file's header on why no key may be able to leave the
        // machine with nothing started.
        if (ms > 0) s->ready_timeout_ms = (unsigned long long)ms;
        else logf1("init: %s has a non-positive ReadyTimeout=, using the default\n",
                   s->name);
    }

    // systemd's three CPU keys. A bad value is said and ignored, like every
    // key here: the service then simply runs as an ordinary process.
    char sp[16];
    parse_sched_keys(s->name, &s->sched_policy, &s->sched_prio);
    s->has_nice = 0;
    if (etc_config_buf_get(&g_cfg, "Nice", sp, sizeof sp)) {
        char *end = 0;
        s->nice = (int)strtol(sp, &end, 10);
        if (*end || s->nice < -20 || s->nice > 19)
            logf1("init: %s has a Nice= outside -20..19, ignoring it\n", s->name);
        else
            s->has_nice = 1;
    }

    // Refused the same way, for the same reason: zero would be SIGKILL at
    // once, and no key may be able to make a shutdown wait forever.
    s->stop_timeout_ms = SVC_STOP_TIMEOUT_MS;
    if (etc_config_buf_get(&g_cfg, "StopTimeout", timeout, sizeof timeout)) {
        int ms = atoi(timeout);
        if (ms > 0) s->stop_timeout_ms = (unsigned long long)ms;
        else logf1("init: %s has a non-positive StopTimeout=, using the default\n",
                   s->name);
    }
}

// --- start order -----------------------------------------------------
//
// A topological sort over the After=/Before= edges, recomputed after
// every scan and read by start_due(). Three properties, each a choice
// rather than a consequence:
//
//   IT IS STABLE. Ties are broken by a service's index in g_svc[], i.e.
//   the order its descriptor was read, so services with no ordering
//   constraints between them keep exactly the behaviour they had before
//   this existed. An unstable sort would let an unrelated edit reshuffle
//   unrelated services, which is the failure mode that makes an
//   ordering feature untrustworthy.
//
//   BOTH KEYS PRODUCE THE SAME EDGE. `After=B` on A and `Before=A` on B
//   are the same constraint written from either end, exactly as in
//   systemd -- which matters because the two ends are usually owned by
//   different people: a service can order itself against one it must not
//   have to edit.
//
//   A MALFORMED GRAPH NEVER FAILS A BOOT. A cycle logs a line and has
//   one edge dropped; a name that matches no loaded service logs a line
//   and is ignored. systemd does the former; the reason to do it here is
//   harsher than tidiness -- a machine that starts nothing has no
//   console left to fix itself from, so a typo in an ordering key must
//   never be able to reach that state.

// Both sized to the services at the last build_order(). g_edge is an
// n x n matrix flattened at stride `g_edge_n`, read through edge().
static int *g_order;
static unsigned char *g_edge;   // edge(a, b): a spawns before b
static int g_order_cap, g_edge_cap, g_edge_n;

static unsigned char *edge(int a, int b) {
    static unsigned char none;
    if (a < 0 || b < 0 || a >= g_edge_n || b >= g_edge_n) { none = 0; return &none; }
    return &g_edge[a * g_edge_n + b];
}

// The loaded service called `tok` (a token of `len` bytes, not
// NUL-terminated), or -1.
static int find_service_n(const char *tok, int len) {
    for (int i = 0; i < g_svc_count; i++) {
        if (k_strncmp(g_svc[i].name, tok, (size_t)len) == 0
            && g_svc[i].name[len] == '\0')
            return i;
    }
    return -1;
}

// Walks a space-separated name list and records one edge per name.
// `self_first` is what the key means: Before= puts self first, After=
// puts the named service first.
static void add_edges(int self, const char *list, int self_first,
                      const char *key) {
    const char *p = list;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        const char *start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != ',') p++;
        int len = (int)(p - start);
        if (len <= 0) continue;

        int other = find_service_n(start, len);
        if (other < 0) {
            // Not necessarily a typo: a service on the OTHER boot target
            // was never loaded, and naming it is a perfectly reasonable
            // thing for a descriptor to do. init cannot tell the two
            // apart, so it says what it saw rather than guessing which.
            char nm[SVC_NAME_MAX];
            int n = len < (int)sizeof nm - 1 ? len : (int)sizeof nm - 1;
            k_memcpy(nm, start, (size_t)n);
            nm[n] = '\0';
            snprintf(g_msg, sizeof g_msg,
                     "init: %s: %s=%s names no loaded service, ignoring it\n",
                     g_svc[self].name, key, nm);
            sys_eprint(g_msg);
            continue;
        }
        if (other == self) continue; // ordering against yourself is a no-op

        if (self_first) *edge(self, other) = 1;
        else            *edge(other, self) = 1;
    }
}

// Recomputes g_order[]. Called once per scan, never per pass -- the
// graph can only change when a descriptor does.
static void build_order(void) {
    static unsigned char *done;
    static int done_cap;
    int n = g_svc_count;
    if (!UGROW(g_order, g_order_cap, n) || !UGROW(g_edge, g_edge_cap, n * n) ||
        !UGROW(done, done_cap, n)) {
        // The OLD order stays, for the services it covers; a service
        // read since is not started until memory allows a rebuild.
        logf1("init: out of memory ordering services%s\n", "");
        return;
    }
    g_edge_n = n;
    k_memset(g_edge, 0, (size_t)n * (size_t)n);
    for (int i = 0; i < g_svc_count; i++) {
        if (g_svc[i].after[0])  add_edges(i, g_svc[i].after, 0, "After");
        if (g_svc[i].before[0]) add_edges(i, g_svc[i].before, 1, "Before");
    }

    // Kahn's algorithm, scanning from the front each round so the first
    // eligible service always wins -- that is what makes it stable.
    k_memset(done, 0, (size_t)n);

    for (int out = 0; out < g_svc_count; out++) {
        int pick = -1;
        for (int i = 0; i < g_svc_count && pick < 0; i++) {
            if (done[i]) continue;
            int blocked = 0;
            for (int j = 0; j < g_svc_count; j++)
                if (!done[j] && *edge(j, i)) { blocked = 1; break; }
            if (!blocked) pick = i;
        }

        if (pick < 0) {
            // Everything left is inside a cycle. Take the lowest index,
            // which drops its incoming edges -- systemd's "breaking
            // ordering cycle by deleting job". Named loudly: an ordering
            // that is silently not honoured is worse than none, because
            // the descriptor still says it was asked for.
            for (int i = 0; i < g_svc_count; i++)
                if (!done[i]) { pick = i; break; }
            logf1("init: ordering cycle -- starting %s anyway\n",
                  g_svc[pick].name);
            // AND THE EDGES ARE REALLY DROPPED, not merely stepped over.
            // The sort alone could leave them in g_edge because it
            // only ever reads them once; the readiness barrier reads
            // them EVERY pass, so a surviving cycle edge would be a
            // wait for something that is itself waiting -- the exact
            // "machine with nothing started" this init refuses to be
            // able to reach.
            for (int j = 0; j < g_svc_count; j++) *edge(j, pick) = 0;
        }

        done[pick] = 1;
        g_order[out] = pick;
    }
}

// Sets when every fresh, never-started service may first start -- one
// moment for all of them, so start_due() starts them in g_order.
static void hold_fresh(unsigned long long due) {
    for (int i = 0; i < g_svc_count; i++)
        if (g_svc[i].fresh && !g_svc[i].started_once) g_svc[i].due_ms = due;
}

// Scans /etc/services.d and reconciles it against what is running.
// `announce` keeps the boot message off every subsequent rescan.
static void load_services(int announce) {
    for (int i = 0; i < g_svc_count; i++) g_svc[i].seen = 0;

    // **RESCUE STARTS NOTHING, and that is the whole of what it is.**
    // No desktop, no console shell, no daemons -- so the KERNEL's own
    // shell owns the console, which is the shell that still works when
    // the filesystem is too broken for /bin/tosh to load and the one
    // carrying the kernel introspection commands ring 3 has no
    // equivalent for. systemd's rescue.target.
    //
    // Enforced HERE rather than by a Target= on every descriptor,
    // because "no Target= means every target" is the useful default for
    // an ordinary service and would otherwise make rescue the one target
    // every one of them had to name.
    if (k_strcmp(g_target, TARGET_RESCUE) == 0) {
        if (announce)
            sys_eprint("init: target rescue -- starting no services; the "
                       "kernel shell owns the console\n");
        return;
    }

    // PAGED, at the directory's own size (base/ulistdir.h).
    struct ulist_entry *ents = NULL;
    int n = ulistdir(SERVICES_DIR, &ents);
    if (n <= 0) {
        // Not an error. A machine with no service files is a machine
        // that starts nothing, which is what a bare disk image gives
        // you -- and is recoverable, since the kernel's own shell only
        // stands down for a console service that exists.
        if (announce) sys_eprint("init: no services in " SERVICES_DIR "\n");
    }

    g_arrived = 0;
    for (int i = 0; i < n; i++) {
        if (ents[i].is_dir) continue;
        load_service(ents[i].name);
    }
    free(ents);
    g_booted = 1;
    if (g_arrived) hold_fresh(now_ms() + SETTLE_MS);

    // A DESCRIPTOR THAT HAS GONE AWAY DISABLES ITS SERVICE, and does not
    // stop it. That is systemd's `disable`, not `stop`, and the split is
    // deliberate: killing a running process because someone edited a
    // file in /etc is a surprise, while quietly refusing to restart it
    // is what "I no longer want this service" actually means. It is also
    // the only way to take a supervised service out of init's hands
    // without a reboot -- `delete /etc/services.d/toywm` then `kill` the
    // pid, which is exactly what a test needing the compositor role has
    // to do.
    for (int i = 0; i < g_svc_count; i++) {
        struct service *sv = &g_svc[i];
        if (sv->seen || sv->disabled) continue;
        sv->disabled = 1;
        logf1("init: %s -- descriptor gone, will not restart it\n", sv->name);
    }

    build_order();
}

// Has anything in SERVICES_DIR changed since the last look? One integer
// compare, no I/O. SCOPED TO THE DIRECTORY (SYS_FS_GENERATION_OF): the
// whole-filesystem counter moved for every log line logd wrote, and each
// move re-read every descriptor -- about forty file calls per wake, all
// taking the volume lock. It says something there changed, never what,
// so a move means rescan.
static unsigned long long services_gen(void) {
    long long g = sys_fs_generation_of(SERVICES_DIR);
    return g > 0 ? (unsigned long long)g : sys_fs_generation();   // a refusal: the old scope
}

static int services_changed(void) {
    unsigned long long gen = services_gen();
    if (gen == g_fs_gen) return 0;
    g_fs_gen = gen;
    return 1;
}

// --- supervision -----------------------------------------------------

// The backoff for the Nth consecutive fast failure. Clamped rather than
// wrapped: past the end of the table the wait simply stops growing,
// which is only ever reached on the attempt before giving up anyway.
static unsigned long long backoff_ms(int fast_failures) {
    int max = (int)(sizeof SVC_BACKOFF_MS / sizeof SVC_BACKOFF_MS[0]) - 1;
    int idx = fast_failures < 0 ? 0 : fast_failures;
    if (idx > max) idx = max;
    return (unsigned long long)SVC_BACKOFF_MS[idx];
}

// Records a failure and either schedules the next attempt or gives up.
static void session_end(void);
static void vt_reset_all(void);
static void vt_hangup_all(void);

static void service_failed(struct service *s) {
    if (s->fast_failures >= SVC_MAX_FAST) {
        s->gave_up = 1;
        logf1("init: %s is crash-looping, giving up\n", s->name);
        // A desktop that cannot start ends its session: the login screen
        // comes back rather than nothing at all.
        if (s->user_session && g_session[0]) session_end();
        return;
    }
    s->due_ms = now_ms() + backoff_ms(s->fast_failures);
}

// %T and %V into the configured directories; every other character is
// copied through. A specifier that would not fit is dropped along with
// the rest of the line rather than half-written -- the same rule every
// formatter here follows -- and the caller then spawns with the raw
// text, which fails visibly instead of silently naming the wrong path.
// `in` with %T and %V expanded, allocated (the caller frees it), or NULL
// when memory is out.
static char *expand_specifiers(const char *in) {
    size_t need = 1;
    for (size_t i = 0; in[i]; i++) {
        if (in[i] == '%' && (in[i + 1] == 'T' || in[i + 1] == 'V')) {
            need += strlen(tmpdir_for(in[i + 1] == 'V' ? TMP_PERSISTENT : TMP_VOLATILE));
            i++;
        } else {
            need++;
        }
    }
    char *out = malloc(need);
    if (!out) return 0;
    size_t o = 0;
    for (size_t i = 0; in[i]; i++) {
        if (in[i] == '%' && (in[i + 1] == 'T' || in[i + 1] == 'V')) {
            const char *dir = tmpdir_for(in[i + 1] == 'V' ? TMP_PERSISTENT : TMP_VOLATILE);
            for (size_t k = 0; dir[k]; k++) out[o++] = dir[k];
            i++;
        } else {
            out[o++] = in[i];
        }
    }
    out[o] = '\0';
    return out;
}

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

// 0 with `o` and `c` filled (nothing to do for root), -1 when the
// account is unknown or memory ran out -- the service is not started.
// The identity and the login variables are base/ulogin.h's, as /bin/login's.
static void creds_release(struct svc_creds *c) {
    ulogin_creds_release(&c->lc);
}

// THE FORM IT RUNS IN NOW: a User=@session service with a NoSessionExec=
// runs that, as root, while no session is on or it is locked; one with a
// NoSessionUser= runs as that account while no session is on.
static int g_locked;   // INITCTL_LOCK: the session's desktop is locked

static int has_no_session_form(const struct service *s) {
    return s->user_session && (s->nosess_exec[0] || s->nosess_user[0]);
}

static int no_session_form(const struct service *s) {
    if (!s->user_session) return 0;
    if (s->nosess_exec[0]) return !g_session[0] || g_locked;
    return s->nosess_user[0] && !g_session[0];
}

// The exec and arguments of the form it runs in now.
static const char *form_exec(const struct service *s) {
    return no_session_form(s) && s->nosess_exec[0] ? s->nosess_exec : s->exec;
}
static const char *form_args(const struct service *s) {
    return no_session_form(s) && s->nosess_exec[0] ? s->nosess_args : s->args;
}

// Stopped to come back in its other form. NOT READY from now: a service
// ordered after it (the desktop After=fontd) waits for the new one, or it
// maps the old one's objects as it dies.
static void switch_form(struct service *s) {
    s->switching = 1;
    s->ready = 0;
    sys_kill(s->pid, SIGTERM);
}

// THE KERNEL'S PERSON SETTINGS BACK TO THE MACHINE'S (users D3c), as a
// session begins and ends: the login screen, and the next person, start
// from /etc's. The session's compositor applies the person's own.
static void settings_revert(void) {
    struct setting_msg m;
    memset(&m, 0, sizeof m);
    m.op = SETTING_OP_REVERT;
    if (sys_setting(&m) == 0 && m.count) {
        char n[16];
        snprintf(n, sizeof n, "%u", (unsigned)m.count);
        logf1("init: %s settings back to the machine's\n", n);
    }
}

static int creds_for(const struct service *s, struct sys_spawn_opts *o, struct svc_creds *c) {
    memset(c, 0, sizeof *c);
    if (s->user_bad) return -1;   // said when read
    const char *who = s->user_session ? g_session : s->user;
    if (no_session_form(s)) {
        if (!s->nosess_user[0]) return 0;   // root's: /bin/login drops to the account itself
        who = s->nosess_user;
    }
    if (s->user_session && !who[0]) return -1;   // no session: start_due() never asks
    if (!who[0]) return 0;
    if (ulogin_creds(who, s->seat ? CRED_SEAT : 0, o, &c->lc) < 0) {
        logf1("init: User=%s is not in /etc/passwd, or its identity could not be built -- not starting it\n", who);
        return -1;
    }
    if (s->user_session) o->session = g_session_id;   // its login form returned above
    if (s->seat) c->dir = c->lc.home;
    return 0;
}

// A spawn standing in `dir` (a cwd is inherited, and there is no spawn
// option for one); init itself goes back to `/`.
static int spawn_in(const char *dir, const char *exec, struct sys_spawn_opts *o, const char *name);

// A kernel from before SPAWN_CREDS refuses the flag (-EINVAL, its rule
// for unknown bits) -- a GRUB fallback to kernel.old, or a flash cut
// half-way. Nothing is enforced in stage A, so the service runs as root,
// as every service did on that kernel, rather than leaving the machine
// with no shell and no desktop. Said once.
static int spawn_as(const char *exec, struct sys_spawn_opts *o, const char *name) {
    static int said;
    int pid = sys_spawn_opts(exec, o);
    if (pid < 0 && (o->flags & SPAWN_CREDS) && sys_errno() == EINVAL) {
        if (!said++)
            logf1("init: this kernel cannot start a process as another user -- %s and the "
                  "other User= services run as root\n", name);
        o->flags &= ~SPAWN_CREDS;
        pid = sys_spawn_opts(exec, o);
    }
    return pid;
}

static int spawn_in(const char *dir, const char *exec, struct sys_spawn_opts *o, const char *name) {
    if (dir && chdir(dir) != 0) {
        logf1("init: %s's home is not there -- starting it in /\n", name);
        dir = 0;
    }
    int pid = spawn_as(exec, o, name);
    if (dir) chdir("/");
    return pid;
}

// A Session=none service still running: the session's desktop waits for
// it, or two compositors would ask for the screen at once.
static int greeter_up(void) {
    for (int i = 0; i < g_svc_count; i++)
        if (g_svc[i].no_session && g_svc[i].pid) return 1;
    return 0;
}

// An account a session may be for: in /etc/passwd, not root and not a
// system account (uid under 1000, the greeter among them).
static int session_account_ok(const char *name) {
    struct passwd *pw = name[0] ? getpwnam(name) : 0;
    return pw && pw->pw_uid >= 1000;
}

// THE SESSION BEGINS: the greeter is stopped (as `service stop` does,
// so its SIGTERM death is not a failure) and the desktop cleared to start
// as the account once it has gone.
static int session_begin(const char *name) {
    if (g_session[0]) { logf1("init: a session for %s is already on\n", g_session); return INITCTL_REFUSED; }
    if (!session_account_ok(name)) { logf1("init: no session for %s: not a person's account\n", name); return INITCTL_REFUSED; }
    snprintf(g_session, sizeof g_session, "%s", name);
    g_session_id = new_session_id();
    g_locked = 0;
    logf1("init: session for %s begins\n", g_session);
    settings_revert();
    vt_reset_all();   // a VT shown before it gets its shell now
    for (int i = 0; i < g_svc_count; i++) {
        struct service *s = &g_svc[i];
        if (s->no_session) {
            s->admin_stopped = 1;
            if (s->pid) sys_kill(s->pid, SIGTERM);
        }
        if (s->user_session) {
            s->stopped = s->gave_up = s->fast_failures = s->admin_stopped = 0;
            s->due_ms = 0;
            s->started_once = 0;
            // Its login form (a text terminal's /bin/login, the greeter's
            // fontd) gives way to the account's.
            if (s->pid && has_no_session_form(s)) switch_form(s);
        }
    }
    vt_hangup_all();
    return INITCTL_OK;
}

// Signals every process (a thread group's leader) in login session `id`;
// how many it reached.
static int signal_session(uint32_t id, int sig) {
    struct proc_info pi;
    int n = 0;
    for (int slot = 0; sys_proc_info(slot, &pi) == 0; slot++)
        if (pi.pid > 1 && pi.pid == pi.tgid && pi.session == id && pi.state != PROC_STATE_ZOMBIE &&
            sys_kill(pi.pid, sig) == 0)
            n++;
    return n;
}

// SIGN OUT ENDS THE SESSION'S PROCESSES, not only its windows -- logind's
// KillUserProcesses=yes, Windows' logoff: SIGTERM now, SIGKILL to what is
// left SESSION_KILL_MS later. A telnet or VT login is a session of its own
// (0 here) and stays.
static void session_kill_due(void) {
    if (!g_ending_id || now_ms() < g_ending_kill_ms) return;
    int n = signal_session(g_ending_id, SIGKILL);
    if (n) {
        char nb[16];
        snprintf(nb, sizeof nb, "%d", n);
        logf1("init: %s of the ended session's processes killed\n", nb);
    }
    g_ending_id = 0;
}

// THE SESSION ENDS (the desktop signed out): the greeter comes back.
static void session_end(void) {
    logf1("init: session for %s ends\n", g_session);
    g_session[0] = '\0';
    g_locked = 0;
    settings_revert();
    // THE SESSION'S SHELLS GO WITH IT: the console's and each VT's run as
    // the account, and left up they would be a shell behind the login
    // screen. Stopped as `service stop` stops one; session_begin() clears it.
    for (int i = 0; i < g_svc_count; i++) {
        struct service *s = &g_svc[i];
        if (!s->user_session) continue;
        if (!has_no_session_form(s)) s->admin_stopped = 1;   // the desktop: until the next session
        if (s->pid) {
            if (has_no_session_form(s)) switch_form(s);      // back to its login form
            else sys_kill(s->pid, SIGTERM);
        }
    }
    vt_hangup_all();
    // Everything else it started: the apps, what a terminal ran, an
    // elevated tool. A session still being killed is finished first.
    if (g_ending_id) { g_ending_kill_ms = 0; session_kill_due(); }
    if (g_session_id) {
        int n = signal_session(g_session_id, SIGTERM);
        char nb[16];
        snprintf(nb, sizeof nb, "%d", n);
        logf1("init: %s of the session's processes asked to end\n", nb);
        g_ending_id = g_session_id;
        g_ending_kill_ms = now_ms() + SESSION_KILL_MS;
    }
    g_session_id = 0;
    for (int i = 0; i < g_svc_count; i++) {
        struct service *s = &g_svc[i];
        if (!s->no_session) continue;
        s->admin_stopped = s->stopped = s->gave_up = s->fast_failures = 0;
        s->due_ms = 0;
        s->started_once = 0;
    }
}

// THE DESKTOP LOCKED OR UNLOCKED: each text terminal changes form, so a
// locked session has no shell a VT switch away (the VT switch is the
// kernel's and cannot be refused).
static int session_lock(int from, const char *how) {
    int on = !strcmp(how, "on");
    if (!on && strcmp(how, "off")) return INITCTL_REFUSED;
    if (!g_session[0]) return INITCTL_REFUSED;
    struct passwd *pw = getpwnam(g_session);
    struct proc_info pi;
    int ok = 0;
    for (int slot = 0; sys_proc_info(slot, &pi) == 0; slot++)
        if (pi.pid == from && pi.tgid == from) { ok = pi.euid == 0 || (pw && pi.euid == pw->pw_uid); break; }
    if (!ok) return INITCTL_REFUSED;
    if (g_locked == on) return INITCTL_OK;
    g_locked = on;
    logf1("init: the session is %s\n", on ? "locked" : "unlocked");
    for (int i = 0; i < g_svc_count; i++) {
        struct service *s = &g_svc[i];
        if (s->user_session && s->nosess_exec[0] && s->pid) switch_form(s);
    }
    vt_hangup_all();
    return INITCTL_OK;
}

// At boot: `login.autologin` (/etc/login.conf, the machine's) naming a
// person's account starts its session straight away; anything else, the
// greeter. ABSENT IS EMPTY, as the setting's declared default is, so init,
// Settings and privd agree: the file is seeded with `autologin=user`.
static void session_boot(void) {
    char who[256] = "";
    struct etc_config_buf c = { 0 };
    if (read_file("/etc/login.conf", &c)) {
        if (!etc_config_buf_get(&c, "autologin", who, sizeof who)) who[0] = '\0';
        etc_config_buf_free(&c);
    }
    if (who[0] && session_account_ok(who)) {
        snprintf(g_session, sizeof g_session, "%s", who);
        g_session_id = new_session_id();
        logf1("init: signing %s in automatically\n", g_session);
    } else {
        logf1("init: the login screen, then a session\n", "");
    }
}

// The sender of a control message is root (QUERY_PROC's euid).
static int sender_is_root(int pid) {
    struct proc_info pi;
    for (int slot = 0; sys_proc_info(slot, &pi) == 0; slot++)
        if (pi.pid == pid && pi.tgid == pid) return pi.euid == 0;
    return 0;
}

static void start_service(struct service *s) {
    s->started_once = 1;
    s->last_exit = 0;

    // SPECIFIERS, expanded here rather than baked into the descriptor:
    // %T is the volatile scratch directory and %V the persistent one,
    // which are systemd's letters for exactly these two categories.
    // Without this the tmpfs service would carry a literal path and
    // stop agreeing with `storage.tmpdir` the moment anyone changed it
    // -- the mount would be in one place and every caller looking in
    // another.
    const char *argsrc = form_args(s);
    const char *exec = form_exec(s);
    char *use = argsrc[0] ? expand_specifiers(argsrc) : 0;
    if (argsrc[0] && !use) logf1("init: out of memory for %s's arguments\n", s->name);
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.args = use;
    o.env = environ;
    o.stdout_fd = s->stdout_log ? SPAWN_FD_LOG : -1;
    // Named even for the default, so `kmsg` means the kernel log however
    // init itself was started. fd 1 is init's own stdout, the console.
    if (s->stderr_as_stdout) o.stderr_fd = s->stdout_log ? SPAWN_FD_LOG : 1;
    else o.stderr_fd = SPAWN_FD_KMSG;
    struct svc_creds cr;
    memset(&cr, 0, sizeof cr);
    int pid = (argsrc[0] && !use) || creds_for(s, &o, &cr) < 0 ? -1 : spawn_in(cr.dir, exec, &o, s->name);
    creds_release(&cr);
    free(use);
    if (pid > 0) {
        // Before it has run a slice, since the spawn only made it READY.
        // A failure is said and the service runs as an ordinary process.
        if (s->has_nice && setpriority(PRIO_PROCESS, pid, s->nice) != 0)
            logf1("init: could not apply Nice= to %s\n", s->name);
        struct sched_param sp = { s->sched_prio };
        if (s->sched_policy >= 0 && sched_setscheduler(pid, s->sched_policy, &sp) != 0)
            logf1("init: could not apply CPUSchedulingPolicy= to %s\n", s->name);
        s->pid = pid;
        s->started_ms = now_ms();
        // A NEW PROCESS HAS ANNOUNCED NOTHING. Cleared on every start,
        // not only the first, so a restarted service is waited for
        // again -- while ready_timed_out deliberately is NOT (see the
        // field). The deadline is armed from the spawn rather than from
        // the boot, so a service restarted an hour in gets its full
        // timeout and not a deadline that expired long ago.
        s->ready = 0;
        s->ready_deadline_ms = s->started_ms + s->ready_timeout_ms;
        snprintf(g_msg, sizeof g_msg, "init: started %s as pid %d\n",
                 s->name, pid);
        sys_eprint(g_msg);
        return;
    }

    // A spawn that fails is a fast failure like any other -- it is the
    // shape a missing or unseeded binary takes, and without counting it
    // a bad Exec= path retries forever. It is also an EXIT for status
    // purposes: a one-shot that never ran is not `done`, and nothing
    // else would set the code, since no child exists to report one.
    s->fast_failures++;
    s->last_exit = -1;
    snprintf(g_msg, sizeof g_msg, "init: %s failed to start (%s)\n",
             s->name, form_exec(s));
    sys_eprint(g_msg);
    service_failed(s);
}

// Records an exit and decides what happens next. Returns 1 if `pid`
// was one of ours.
// -1 none, else SYS_POWEROFF's argument (1 = reboot): a shutdown asked
// for, and while it runs, the reason a service's exit is not reported --
// its "stopping" line already said what is happening to it.
static int g_shutdown = -1;

static int service_exited(int pid, int code) {
    for (int i = 0; i < g_svc_count; i++) {
        struct service *s = &g_svc[i];
        if (s->pid != pid) continue;

        unsigned long long ran = now_ms() - s->started_ms;
        s->pid = 0;
        s->last_exit = code;

        if (g_shutdown >= 0 && s->admin_stopped) return 1;
        if (s->switching) {   // a session began or ended: its other form, now
            s->switching = 0;
            s->due_ms = 0;
            s->started_once = 0;
            logf1("init: %s changes form with the session\n", s->name);
            return 1;
        }
        snprintf(g_msg, sizeof g_msg,
                 "init: %s (pid %d) exited with code %d after %u ms\n",
                 s->name, pid, code, (unsigned)ran);
        sys_eprint(g_msg);

        // AN ADMIN STOP OUTRANKS THE RESTART POLICY, including
        // `Restart=always`. It is checked before the policy for the same
        // reason the flag exists at all: the exit code here is 128 +
        // SIGTERM, which every policy below reads as a failure.
        if (s->admin_stopped) {
            logf1("init: %s stopped\n", s->name);
            return 1;
        }
        // SIGN OUT: the session ends, the greeter comes back, and this
        // service waits for the next session (start_due()).
        if (s->user_session && code == INITCTL_EXIT_SIGN_OUT && g_session[0]) {
            session_end();
            return 1;
        }

        if (s->restart == SVC_RESTART_NO) return 1;

        // A CLEAN exit is a request to stop, not a failure. Only
        // `Restart=always` overrides that -- see the enum's comment.
        if (code == 0 && s->restart != SVC_RESTART_ALWAYS) {
            s->stopped = 1;
            logf1("init: %s exited cleanly -- not restarting it\n", s->name);
            return 1;
        }

        // A service that ran for a while and then stopped is a restart;
        // one that died immediately is a loop forming. Only the second
        // kind accumulates, which is what lets a desktop be killed
        // repeatedly by hand without ever being given up on.
        if (ran < SVC_FAST_MS) s->fast_failures++;
        else s->fast_failures = 0;

        service_failed(s);
        return 1;
    }
    return 0;
}

// --- text virtual terminals ------------------------------------------
//
// A `TTY=vt` descriptor is a TEMPLATE: one instance of it, `<name>@ttyN`,
// runs on each of VT2..VT4 (Ctrl+Alt+F2..F4) from the first time that VT
// is shown -- systemd's autovt@, which logind starts on a VT switch. The
// kernel sends SIGWINCH when a VT with nobody on it comes on screen
// (Linux sends init the same signal for its keyboard request), and
// /dev/ttyN opens only once VT N has been shown, so the open IS the
// question "does this VT want a shell?". An instance's exit puts a fresh
// one on a CLEARED screen, getty's Restart=always; the crash-loop rule
// is the services' own.
#define VT_FIRST 2
#define VT_LAST  TTY_VT_COUNT

struct vt_shell {
    int wanted;              // VT shown at least once: keep a shell on it
    int pid;
    int switching;           // stopped to change form (login <-> shell): no failure
    int fast_failures, gave_up;
    unsigned long long started_ms, due_ms;
};
static struct vt_shell g_vts[VT_LAST + 1];

// Every VT's shell, ended: it comes back with the next session.
static void vt_hangup_all(void) {
    for (int n = VT_FIRST; n <= VT_LAST; n++)
        if (g_vts[n].pid) {
            g_vts[n].switching = 1;
            sys_kill(g_vts[n].pid, SIGTERM);
        }
}

static void vt_reset_all(void) {
    for (int n = VT_FIRST; n <= VT_LAST; n++) {
        g_vts[n].gave_up = g_vts[n].fast_failures = 0;
        g_vts[n].due_ms = 0;
    }
}
static volatile int g_winch;   // set by on_winch(), with the signal handlers
static int g_vt_rescan;        // the descriptors were (re)read: look again

static struct service *vt_template(void) {
    for (int i = 0; i < g_svc_count; i++)
        if (g_svc[i].tty_vt && !g_svc[i].disabled && g_svc[i].exec[0]) return &g_svc[i];
    return 0;
}

static void vt_path(int n, char *out, unsigned cap) {
    snprintf(out, cap, "/dev/tty%d", n);
}

// Which VTs have come on screen since the last look.
static void vt_scan(void) {
    if (!vt_template()) return;
    for (int n = VT_FIRST; n <= VT_LAST; n++) {
        if (g_vts[n].wanted) continue;
        char path[16];
        vt_path(n, path, sizeof path);
        int fd = open(path, O_RDWR);
        if (fd < 0) continue;      // ENXIO: never shown
        close(fd);
        g_vts[n].wanted = 1;
        g_vts[n].due_ms = 0;
    }
}

// A fast exit or a failed spawn: the services' crash-loop rule.
static void vt_failed(int n) {
    struct vt_shell *v = &g_vts[n];
    v->fast_failures++;
    if (v->fast_failures >= SVC_MAX_FAST) {
        v->gave_up = 1;
        snprintf(g_msg, sizeof g_msg, "init: the shell on tty%d is crash-looping, giving up\n", n);
        sys_eprint(g_msg);
        return;
    }
    v->due_ms = now_ms() + backoff_ms(v->fast_failures);
}

static void vt_start(int n, struct service *t) {
    struct vt_shell *v = &g_vts[n];
    char path[16], msg[96];
    vt_path(n, path, sizeof path);
    int fd = open(path, O_RDWR);
    if (fd < 0) {
        v->gave_up = 1;
        logf1("init: cannot open %s -- no shell on it\n", path);
        return;
    }
    // THE OPEN HUNG THE VT UP AND CLEARED IT (kernel/vt.h's vt_open_desc()):
    // what the last shell left can neither stay on screen nor write to it.
    int desktop = k_strcmp(g_target, "graphical") == 0;
    int len = snprintf(msg, sizeof msg, "SaunaOS -- tty%d \xc2\xb7 Ctrl+Alt+F1 returns to the %s\n\n",
                       n, desktop ? "desktop" : "console");
    if (len > 0 && len < (int)sizeof msg) write(fd, msg, (size_t)len);

    // The VT is the child's 0/1/2: dup2 around the spawn, as uvterm does
    // for a pty -- SYS_SPAWN inherits the descriptor table. Its own
    // SESSION, so it claims the VT and Ctrl-C there reaches its jobs.
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    const char *argsrc = form_args(t);
    char *args = argsrc[0] ? expand_specifiers(argsrc) : 0;
    o.args = args;
    o.env = environ;
    o.pgid = PGID_NEW;
    o.flags = SPAWN_SETSID;
    // The identity BEFORE the dup2s below: its errors go to init's fd 2.
    struct svc_creds cr;
    memset(&cr, 0, sizeof cr);
    int ok = (!argsrc[0] || args) && creds_for(t, &o, &cr) == 0;
    int in0 = dup(0), out1 = dup(1), err2 = dup(2);
    dup2(fd, 0);
    dup2(fd, 1);
    dup2(fd, 2);
    int pid = ok ? spawn_in(cr.dir, form_exec(t), &o, t->name) : -1;
    creds_release(&cr);
    free(args);
    if (in0 >= 0)  { dup2(in0, 0);  close(in0); }
    if (out1 >= 0) { dup2(out1, 1); close(out1); }
    if (err2 >= 0) { dup2(err2, 2); close(err2); }
    close(fd);

    if (pid > 0) {
        v->pid = pid;
        v->started_ms = now_ms();
        snprintf(g_msg, sizeof g_msg, "init: started %s@tty%d as pid %d\n", t->name, n, pid);
        sys_eprint(g_msg);
        return;
    }
    snprintf(g_msg, sizeof g_msg, "init: %s@tty%d failed to start (%s)\n", t->name, n,
             form_exec(t));
    sys_eprint(g_msg);
    vt_failed(n);
}

// Starts what is due; returns how many wait on a backoff.
static int vt_start_due(void) {
    struct service *t = vt_template();
    if (!t || g_shutdown >= 0) return 0;
    if (t->user_session && !g_session[0] && !has_no_session_form(t)) return 0;   // the login screen first
    int pending = 0;
    unsigned long long now = now_ms();
    for (int n = VT_FIRST; n <= VT_LAST; n++) {
        struct vt_shell *v = &g_vts[n];
        if (!v->wanted || v->pid || v->gave_up) continue;
        if (now < v->due_ms) { pending++; continue; }
        vt_start(n, t);
        if (!v->pid && !v->gave_up) pending++;
    }
    return pending;
}

// Returns 1 if `pid` was a VT's shell.
static int vt_exited(int pid, int code) {
    for (int n = VT_FIRST; n <= VT_LAST; n++) {
        struct vt_shell *v = &g_vts[n];
        if (v->pid != pid) continue;
        unsigned long long ran = now_ms() - v->started_ms;
        v->pid = 0;
        if (g_shutdown >= 0) return 1;
        snprintf(g_msg, sizeof g_msg, "init: shell on tty%d (pid %d) exited with code %d after %u ms\n",
                 n, pid, code, (unsigned)ran);
        sys_eprint(g_msg);
        if (v->switching) {   // a session began or ended: its other form, now
            v->switching = 0;
            v->due_ms = 0;
            return 1;
        }
        if (ran < SVC_FAST_MS) vt_failed(n);
        else {
            v->fast_failures = 0;
            v->due_ms = now_ms() + backoff_ms(0);
        }
        return 1;
    }
    return 0;
}

// A child is gone: a service's exit, or an orphan the kernel handed us.
// Every orphan reap is reported on stderr, which reaches the kernel log
// -- an init that silently absorbs corpses is one nobody can tell apart
// from an init that has died.
static void reaped(int pid, int code) {
    if (service_exited(pid, code)) return;
    if (vt_exited(pid, code)) return;
    snprintf(g_msg, sizeof g_msg, "init: reaped orphan pid %d (code %d)\n", pid, code);
    sys_eprint(g_msg);
}

// --- readiness -------------------------------------------------------
//
// Does this service still hold up anything ordered after it?
//
// EVERY "it will never answer" CASE RELEASES THE BARRIER, and that list
// is the whole safety argument: a `Ready=notify` service that was given
// up on, disabled, asked to stay down, or is a one-shot that has
// already run cannot ever call SYS_NOTIFY_READY, so waiting for it
// would be waiting forever. The timeout covers the remaining case --
// a service that is alive and simply never says anything.
static int svc_gates_dependents(const struct service *s) {
    if (s->ready_mode != SVC_READY_NOTIFY) return 0; // launch order only
    if (s->ready || s->ready_timed_out) return 0;
    if (s->gave_up || s->disabled || s->stopped || s->admin_stopped) return 0;
    if (!s->exec[0]) return 0;                       // nothing to run
    if (s->restart == SVC_RESTART_NO && s->started_once && !s->pid) return 0;
    return 1;
}

// Whether anything `idx` is ordered after has yet to become available.
// Reads g_edge rather than the After= text, so `Before=` on the
// other end gates exactly the same way -- the two keys were made one
// edge for precisely this reason.
static int svc_waiting_on_deps(int idx) {
    for (int j = 0; j < g_svc_count; j++)
        if (*edge(j, idx) && svc_gates_dependents(&g_svc[j])) return 1;
    return 0;
}

// How many services have been started and have yet to resolve -- either
// by announcing themselves or by running out of time.
//
// **COUNTED AFTER start_due(), NEVER BEFORE IT.** A service started on
// this pass is exactly the one whose announcement is about to arrive,
// and counting before the start left init blocking in waitpid(-1) with
// nothing that could wake it: the readiness bit sets no channel, and a
// desktop reporting ready produces no event at all. It cost a boot
// where the desktop came up perfectly and init never noticed.
static int count_awaiting_ready(void) {
    int n = 0;
    for (int i = 0; i < g_svc_count; i++)
        if (g_svc[i].started_once && svc_gates_dependents(&g_svc[i])) n++;
    return n;
}

// Collects readiness announcements and expires the ones that never
// came.
//
// **IT READS THE PROCESS TABLE, WHICH IS THE ONLY CHANNEL THERE IS.**
// SYS_NOTIFY_READY sets a bit on the caller's row and does not wake
// anybody -- deliberately, so the kernel holds no service-manager
// policy -- so this is a poll, and it is bounded twice over: it runs
// only while some notify service has yet to resolve, and each such
// service resolves within its ReadyTimeout. An idle machine never
// reaches this function's second line.
//
// The table is walked by SLOT and matched by PID, not indexed: pid ==
// slot + 1 is a scheduler internal, and SYS_PROC_INFO's contract is
// that a caller enumerates.
static void poll_readiness(void) {
    unsigned long long now = now_ms();
    if (!count_awaiting_ready()) return;

    struct proc_info pi;
    for (int slot = 0; sys_proc_info(slot, &pi) == 0; slot++) {
        if (pi.pid == 0 || !pi.ready) continue;
        for (int i = 0; i < g_svc_count; i++) {
            struct service *s = &g_svc[i];
            if (s->pid != pi.pid || s->ready) continue;
            if (s->ready_mode != SVC_READY_NOTIFY) continue;
            s->ready = 1;
            // The INTERVAL rather than a timestamp, because that is the
            // number a person reads: "how long was this service up
            // before it was usable" is the question readiness exists to
            // make answerable at all.
            snprintf(g_msg, sizeof g_msg, "init: %s is ready after %u ms\n",
                     s->name, (unsigned)(now - s->started_ms));
            sys_eprint(g_msg);
        }
    }

    for (int i = 0; i < g_svc_count; i++) {
        struct service *s = &g_svc[i];
        if (!s->started_once || !svc_gates_dependents(s)) continue;
        if (now < s->ready_deadline_ms) continue;
        s->ready_timed_out = 1;
        snprintf(g_msg, sizeof g_msg,
                 "init: %s did not report ready in %u ms -- starting the rest anyway\n",
                 s->name, (unsigned)s->ready_timeout_ms);
        sys_eprint(g_msg);
    }
}

// --- the control channel ---------------------------------------------

// Set by the SIGHUP handler and read by the loop. A FLAG IS ALL A
// HANDLER MAY DO: it interrupts the loop between any two instructions,
// so reading a file, spawning or logging from inside it would run in
// the middle of whatever the loop was halfway through -- and `malloc`
// here is not async-signal-safe (its lock is not recursive).
// THE CHANNEL, beside the request file rather than instead of it. A
// client that finds no beacon uses the file and the doorbell, so the
// older path stays reachable rather than becoming a guess.
static struct uchan_server g_chan;

extern int g_publish;   // defined with the status writer below
static volatile int g_hup;

static void on_hup(int sig) {
    (void)sig;
    g_hup = 1;
    // AND BUMP THE WAKEWORD, because the wait this interrupts is
    // RESTARTED rather than failed: a signal rewinds RIP over the
    // syscall (kernel/proc/sched_job.c), so a futex wait re-runs, finds
    // its word unchanged and parks again with the doorbell unanswered.
    // Moving the word is what makes the restarted wait return at once.
    // The waitpid path below needs no such thing -- it uses the
    // interruptible variant, which is what NO SA_RESTART buys it.
    if (g_chan.beacon) g_chan.beacon->wake++;
}

// THE POWER BUTTON: the kernel's SIGPWR (kernel/acpi/acpi_sci.c), turned
// into a power-off at the same points a `poweroff` request is read. Bumps
// the wakeword for on_hup()'s reason.
static volatile int g_pwr;

static void on_pwr(int sig) {
    (void)sig;
    g_pwr = 1;
    if (g_chan.beacon) g_chan.beacon->wake++;
}

// A VT with nobody on it came on screen (the `vt` thread's SIGWINCH):
// vt_scan() on the next pass.
static void on_winch(int sig) {
    (void)sig;
    g_winch = 1;
    if (g_chan.beacon) g_chan.beacon->wake++;   // on_hup()'s reason
}

// Folds a press into g_shutdown; 1 when a shutdown is asked for.
static int shutdown_asked(void) {
    if (g_pwr) {
        g_pwr = 0;
        sys_eprint("init: power button pressed -- powering off\n");
        if (g_shutdown < 0) g_shutdown = 0;
    }
    return g_shutdown >= 0;
}

// NO SA_RESTART, and that is the entire point of using sigaction()
// here rather than sys_signal(): a restarted waitpid(-1) goes straight
// back to blocking and the loop never gets a chance to read the request.
// The doorbell IS the -EINTR.
static void install_hup_handler(void) {
    struct k_sigaction act = {
        .handler  = (uint64_t)(uintptr_t)on_hup,
        .restorer = (uint64_t)(uintptr_t)__sigrestore,
        .flags    = 0,
    };
    if (sys_sigaction(SIGHUP, &act, 0) < 0)
        sys_eprint("init: could not install the SIGHUP handler -- "
                   "`service` will not be able to reach me\n");
    act.handler = (uint64_t)(uintptr_t)on_pwr;
    if (sys_sigaction(SIGPWR, &act, 0) < 0)
        sys_eprint("init: could not install the SIGPWR handler -- "
                   "the power button will do nothing\n");
    act.handler = (uint64_t)(uintptr_t)on_winch;
    if (sys_sigaction(SIGWINCH, &act, 0) < 0)
        sys_eprint("init: could not install the SIGWINCH handler -- "
                   "Ctrl+Alt+F2..F4 will get no shell\n");
}

// Finds a service by name, or NULL. Names are what a descriptor's
// `Name=` says, which is also what After=/Before= resolve against.
static struct service *find_service(const char *name) {
    for (int i = 0; i < g_svc_count; i++)
        if (k_strcmp(g_svc[i].name, name) == 0) return &g_svc[i];
    return 0;
}

// Returns an INITCTL_* code, which the channel path sends back and the
// file path throws away -- a line in a file has nobody to answer.
static int control_start(const char *name) {
    struct service *s = find_service(name);
    if (!s) { logf1("init: start: no service named %s\n", name); return INITCTL_NO_SUCH; }
    if (s->disabled) {
        logf1("init: start: %s has no descriptor -- put one back in "
              SERVICES_DIR "\n", s->name);
        return INITCTL_REFUSED;
    }
    if (s->pid) { logf1("init: start: %s is already running\n", s->name); return INITCTL_OK; }
    // A TEMPLATE IS STARTED BY ITS INSTANCES: `start` overrules a VT's
    // crash-loop give-up as it does a service's, and each runs again.
    if (s->tty_vt) {
        for (int n = VT_FIRST; n <= VT_LAST; n++) {
            g_vts[n].gave_up = 0;
            g_vts[n].fast_failures = 0;
            g_vts[n].due_ms = 0;
        }
        logf1("init: start: %s's instances\n", s->name);
        return INITCTL_OK;
    }

    // EVERY reason it is down is cleared, which is what makes `start`
    // mean "start it" rather than "start it unless something earlier
    // decided otherwise". The crash-loop counter goes with them: an
    // operator asking again is explicitly overruling the give-up, and
    // leaving the count would give the service one attempt before it
    // gave up again.
    s->admin_stopped = 0;
    s->stopped       = 0;
    s->gave_up       = 0;
    s->fast_failures = 0;
    s->due_ms        = 0;
    // A `Restart=no` service has already had its one run; asking for it
    // again is a second run, not a restart, so the flag that would skip
    // it is cleared too.
    s->started_once  = 0;
    logf1("init: start: %s\n", s->name);
    return INITCTL_OK;
}

static int control_stop(const char *name) {
    struct service *s = find_service(name);
    if (!s) { logf1("init: stop: no service named %s\n", name); return INITCTL_NO_SUCH; }

    // SET BEFORE THE SIGNAL, never after: the child's death is what
    // wakes the loop, and a flag set after sending it races the exit
    // handling that would otherwise restart the service.
    s->admin_stopped = 1;
    if (!s->pid) { logf1("init: stop: %s is not running\n", s->name); return INITCTL_OK; }

    // SIGTERM, and no escalation to SIGKILL after a timeout the way
    // systemd does. A service that ignores it stays up and says so in
    // the status file, which is a state an operator can see and reach
    // with `kill -9`; a timeout that force-kills would be a policy this
    // has no second caller for yet.
    snprintf(g_msg, sizeof g_msg, "init: stop: sending SIGTERM to %s (pid %d)\n",
             s->name, s->pid);
    sys_eprint(g_msg);
    sys_kill(s->pid, SIGTERM);
    // OK means the request was accepted, not that the service is down:
    // it dies when it chooses to, and the status file is where an
    // operator watches that happen.
    return INITCTL_OK;
}

// --- realtime for a program started by hand ----------------------------
//
// rtkit's job, done by the one process allowed to grant RT. WHAT IS
// CHECKED IS THE PROGRAM -- the kernel's record of what the target pid
// was spawned or exec'd from (QUERY_PROCPATH), never anything the asker
// says -- against two lists: a loaded service with a realtime
// CPUSchedulingPolicy=, which is the class that program runs as anyway,
// and /etc/realtime.d for one that is not a service. Both are read per
// request, so an edit counts at once. The listed priority is a CEILING.
// There are no users, so this keeps a program from going realtime by
// accident; it is not a security boundary (anything may write /bin).
#define REALTIME_DIR "/etc/realtime.d"

static char g_rt_msg[384];

static int pid_exec_path(int pid, char *out, unsigned cap) {
    struct query_procpath r;
    QUERY_FOREACH(QUERY_PROCPATH, r, i) {
        if (r.pid != pid) continue;
        k_strlcpy(out, r.path, cap);
        return out[0] != '\0';
    }
    return 0;
}

// The class `exec` may have: 1 with *policy and *prio (and what listed
// it in `from`), or 0 when nothing does.
static int realtime_listing(const char *exec, int *policy, int *prio,
                            char *from, unsigned from_cap) {
    for (int i = 0; i < g_svc_count; i++) {
        struct service *sv = &g_svc[i];
        if (sv->disabled || k_strcmp(sv->exec, exec) != 0) continue;
        if (sv->sched_policy != SCHED_FIFO && sv->sched_policy != SCHED_RR) continue;
        *policy = sv->sched_policy;
        *prio = sv->sched_prio;
        snprintf(from, from_cap, "service %s", sv->name);
        return 1;
    }
    struct ulist_entry *ents = NULL;
    int n = ulistdir(REALTIME_DIR, &ents);
    for (int i = 0; i < n; i++) {
        if (ents[i].is_dir) continue;
        char path[128], want[QUERY_PROCPATH_MAX];
        snprintf(path, sizeof path, REALTIME_DIR "/%s", ents[i].name);
        if (!read_file(path, &g_cfg)) continue;
        if (!etc_config_buf_get(&g_cfg, "Exec", want, sizeof want) ||
            k_strcmp(want, exec) != 0)
            continue;
        int p, q;
        parse_sched_keys(path, &p, &q);
        if (p != SCHED_FIFO && p != SCHED_RR) continue;
        *policy = p;
        *prio = q;
        snprintf(from, from_cap, "%s", path);
        free(ents);
        return 1;
    }
    free(ents);
    return 0;
}

static const char *policy_name(int policy) {
    return policy == SCHED_FIFO ? "SCHED_FIFO" : policy == SCHED_RR ? "SCHED_RR" : "SCHED_OTHER";
}

// INITCTL_REALTIME from `asker` (base/uinitctl.h has the contract). The
// granted class goes back in `reply`.
static int control_realtime(int asker, const struct initctl_msg *m,
                            struct initctl_msg *reply) {
    int pid = m->pid ? m->pid : asker;
    char exec[QUERY_PROCPATH_MAX], from[96];
    if (!pid_exec_path(pid, exec, sizeof exec)) {
        snprintf(g_rt_msg, sizeof g_rt_msg,
                 "init: realtime: no process %d (asked by %d)\n", pid, asker);
        sys_eprint(g_rt_msg);
        return INITCTL_NO_SUCH;
    }
    int policy = 0, ceiling = 0;
    if (!realtime_listing(exec, &policy, &ceiling, from, sizeof from)) {
        snprintf(g_rt_msg, sizeof g_rt_msg,
                 "init: realtime refused for pid %d (%s) -- no service or "
                 REALTIME_DIR " entry lists it\n", pid, exec);
        sys_eprint(g_rt_msg);
        return INITCTL_NOT_LISTED;
    }
    // 0 means "what the listing says", for either half.
    if (m->policy == SCHED_FIFO || m->policy == SCHED_RR) policy = m->policy;
    else if (m->policy != 0) return INITCTL_REFUSED;
    int prio = m->prio ? m->prio : ceiling;
    if (prio < SCHED_RT_PRIO_MIN || prio > ceiling) {
        snprintf(g_rt_msg, sizeof g_rt_msg,
                 "init: realtime refused for pid %d (%s) -- priority %d, %s allows 1..%d\n",
                 pid, exec, prio, from, ceiling);
        sys_eprint(g_rt_msg);
        return INITCTL_TOO_HIGH;
    }
    struct sched_param sp = { prio };
    if (sched_setscheduler(pid, policy, &sp) != 0) return INITCTL_REFUSED;
    snprintf(g_rt_msg, sizeof g_rt_msg,
             "init: realtime %s %d for pid %d (%s, from %s), asked by pid %d\n",
             policy_name(policy), prio, pid, exec, from, asker);
    sys_eprint(g_rt_msg);
    reply->pid = pid;
    reply->policy = policy;
    reply->prio = prio;
    return INITCTL_OK;
}

// --- the hardware watchdog -----------------------------------------
//
// INIT FEEDS IT, systemd's RuntimeWatchdogSec= shape: the kernel resets
// the machine when nothing writes /dev/watchdog for the timeout it was
// booted with (`watchdog=`, kernel/watchdog.h), so a kernel that stops
// scheduling, or an init that stops running, restarts the machine. It
// catches init only: a hung service, desktop included, is not noticed.
// Every wait in the loop below is bounded (CHAN_WAIT_MS at most), and each
// pass feeds. Absent device: nothing to do, and nothing said.
#define WDOG_FEED_MS 2000
static int g_wdog = -1;
static unsigned long long g_wdog_fed;

static void watchdog_open(void) {
    int fd = sys_open("/dev/watchdog", SYS_O_WRITE);
    if (fd < 0) return;
    sys_fd_cloexec(fd, 1);   // no program init starts may hold it
    g_wdog = fd;
    g_wdog_fed = now_ms();
    sys_eprint("init: feeding /dev/watchdog\n");
}

static void watchdog_feed(void) {
    if (g_wdog < 0) return;
    unsigned long long now = now_ms();
    if (now - g_wdog_fed < WDOG_FEED_MS) return;
    g_wdog_fed = now;
    sys_write(g_wdog, "1", 1);
}

// The magic close: a shutdown may take longer than the timeout, and is
// not a hang. The kernel stops it at SYS_POWEROFF too.
static void watchdog_release(void) {
    if (g_wdog < 0) return;
    sys_write(g_wdog, "V", 1);
    sys_close(g_wdog);
    g_wdog = -1;
}

// One pass: adopt any new client, answer everything queued. Returns how
// many requests it acted on, so the caller knows the pass did work.
// How long until the soonest thing init has scheduled, or CHAN_WAIT_MS
// when nothing is. Only backoffs are on a clock; everything else that
// should wake this wakes it.
static int next_due_ms(void) {
    unsigned long long now = now_ms(), best = 0;
    for (int i = 0; i < g_svc_count; i++) {
        unsigned long long d = g_svc[i].due_ms;
        if (!d || d <= now) continue;
        if (!best || d < best) best = d;
    }
    for (int n = VT_FIRST; n <= VT_LAST; n++) {
        unsigned long long d = g_vts[n].due_ms;
        if (!g_vts[n].wanted || !d || d <= now) continue;
        if (!best || d < best) best = d;
    }
    if (g_ending_id && g_ending_kill_ms > now && (!best || g_ending_kill_ms < best)) best = g_ending_kill_ms;
    if (g_ending_id && g_ending_kill_ms <= now) return 0;
    if (!best) return CHAN_WAIT_MS;
    unsigned long long in = best - now;
    return in < CHAN_WAIT_MS ? (int)in : CHAN_WAIT_MS;
}

// --- shutdown ------------------------------------------------------
//
// THE REVERSE OF THE START ORDER, one service at a time: SIGTERM, up to
// its StopTimeout=, then SIGKILL. What started after a service may need
// it until it stops -- the desktop logs through logd, which therefore
// goes late -- so the order that was safe to start in is the one that
// is safe to stop in backwards. systemd stops units in reverse
// dependency order too; it stops independent ones in parallel, which
// saves seconds on a machine with hundreds and nothing here.
//
// Then EVERYTHING ELSE -- apps, orphans, what a shell spawned -- gets
// SIGTERM, a grace, and SIGKILL, as systemd-shutdown and sysvinit's
// killall5 do, and only then SYS_POWEROFF. No sync: the kernel flushes
// on its way down (reboot.c says why that is the one place).
//
// EVERY WAIT IS BOUNDED. A service that ignores SIGTERM delays the
// shutdown by its timeout and never blocks it.

static void stop_for_shutdown(struct service *s) {
    int pid = s->pid;
    s->admin_stopped = 1;   // before the signal: see control_stop()
    snprintf(g_msg, sizeof g_msg, "init: stopping %s (pid %d)\n", s->name, pid);
    sys_eprint(g_msg);
    sys_kill(pid, SIGTERM);
    unsigned long long t0 = now_ms(), deadline = t0 + s->stop_timeout_ms;
    int killed = 0;
    while (s->pid == pid) {
        int code, got = sys_waitpid_nohang(-1, &code);
        if (got > 0) { reaped(got, code); continue; }
        if (now_ms() >= deadline) {
            if (killed) {
                logf1("init: %s did not die even of SIGKILL -- going on\n", s->name);
                return;
            }
            unsigned ms = (unsigned)(now_ms() - t0);
            snprintf(g_msg, sizeof g_msg, "init: %s took %u.%u s, killed\n",
                     s->name, ms / 1000, ms % 1000 / 100);
            sys_eprint(g_msg);
            sys_kill(pid, SIGKILL);
            killed = 1;
            deadline = now_ms() + SVC_KILL_GRACE_MS;
        }
        sys_sleep_ms(STOP_POLL_MS);
    }
}

// Signals every process but init itself -- a thread slot is reached
// through its leader, and a zombie is past signalling. Returns how many.
static int signal_others(int sig) {
    struct proc_info pi;
    int n = 0;
    for (int slot = 0; sys_proc_info(slot, &pi) == 0; slot++) {
        if (pi.pid <= 1 || pi.tgid != pi.pid || pi.state == PROC_STATE_ZOMBIE) continue;
        if (sys_kill(pi.pid, sig) == 0) n++;
    }
    return n;
}

static int count_others(void) {
    struct proc_info pi;
    int n = 0;
    for (int slot = 0; sys_proc_info(slot, &pi) == 0; slot++)
        if (pi.pid > 1 && pi.tgid == pi.pid && pi.state != PROC_STATE_ZOMBIE) n++;
    return n;
}

// THE SHUTDOWN SCREEN's two lines (SYS_SHUTDOWN_STATUS): what is
// stopping now, as systemd tells Plymouth. The kernel adds its own last
// two, "Saving files..." and "Powering off..." / "Restarting...".
static void say_stage(int reboot, const char *line, const char *detail) {
    struct shutdown_status st;
    memset(&st, 0, sizeof st);
    st.flags = SHUTDOWN_F_ACTIVE | (reboot ? SHUTDOWN_F_REBOOT : 0);
    snprintf(st.line, sizeof st.line, "%s", line);
    snprintf(st.detail, sizeof st.detail, "%s", detail);
    sys_shutdown_status(SHUTDOWN_OP_SET, &st);
}

static void shutdown_machine(int reboot) {
    logf1("init: shutting down for %s\n", reboot ? "reboot" : "power-off");
    watchdog_release();
    int total = 0, done = 0;
    for (int i = 0; i < g_svc_count; i++) if (g_svc[i].pid) total++;
    say_stage(reboot, "Stopping services...", "");
    for (int oi = g_svc_count - 1; oi >= 0; oi--) {
        struct service *s = &g_svc[g_order[oi]];
        if (!s->pid) continue;
        char detail[SHUTDOWN_LINE_MAX];
        snprintf(detail, sizeof detail, "%s (%d of %d)", s->name, ++done, total);
        say_stage(reboot, "Stopping services...", detail);
        stop_for_shutdown(s);
    }

    say_stage(reboot, "Closing programs...", "");
    int code, got, n = signal_others(SIGTERM);
    if (n) {
        snprintf(g_msg, sizeof g_msg, "init: %d other process%s, SIGTERM\n", n, n == 1 ? "" : "es");
        sys_eprint(g_msg);
        unsigned long long deadline = now_ms() + OTHERS_GRACE_MS;
        while (count_others() && now_ms() < deadline) {
            while ((got = sys_waitpid_nohang(-1, &code)) > 0) reaped(got, code);
            sys_sleep_ms(STOP_POLL_MS);
        }
        n = signal_others(SIGKILL);
        if (n) {
            snprintf(g_msg, sizeof g_msg, "init: %d still running, SIGKILL\n", n);
            sys_eprint(g_msg);
        }
    }

    logf1("init: %s\n", reboot ? "rebooting" : "powering off");
    sys_poweroff(reboot);
    // Only reached if the platform refused. The services stay down --
    // there is nobody left to want them -- and init goes back to reaping.
    logf1("init: the kernel did not %s the machine\n", reboot ? "restart" : "power off");
}

static int serve_channel(void) {
    if (!g_chan.beacon) return 0;
    uchan_server_scan(&g_chan, 0, 0);

    int acted = 0, from;
    struct initctl_msg m;
    while ((from = uchan_server_recv(&g_chan, &m, sizeof m)) != 0) {
        // FROM HERE ON THERE IS A READER, exactly as the doorbell means
        // it: somebody is watching, so the status file is worth writing.
        g_publish = 1;
        int r = INITCTL_REFUSED;
        m.name[sizeof m.name - 1] = '\0';
        int who = uchan_server_peer_pid(&g_chan, from);   // `from` is where the answer goes
        struct initctl_msg reply;
        k_memset(&reply, 0, sizeof reply);
        if (m.verb == INITCTL_START)      r = control_start(m.name);
        else if (m.verb == INITCTL_REALTIME) r = control_realtime(who, &m, &reply);
        else if (m.verb == INITCTL_STOP)  r = control_stop(m.name);
        else if (m.verb == INITCTL_STATUS) { r = INITCTL_OK; g_hup = 1; }   // a reader: publish now
        else if (m.verb == INITCTL_SESSION) r = sender_is_root(who) ? session_begin(m.name) : INITCTL_REFUSED;
        else if (m.verb == INITCTL_LOCK) r = session_lock(who, m.name);
        else if (m.verb == INITCTL_REBOOT || m.verb == INITCTL_POWEROFF) {
            // ANSWERED FIRST, acted on by the loop: the caller is waiting
            // for this reply, and it is among what the shutdown stops.
            g_shutdown = m.verb == INITCTL_REBOOT;
            r = INITCTL_OK;
        }
        else logf1("init: unknown control verb over the channel\n", "");

        reply.verb = m.verb;
        reply.result = (uint32_t)r;
        uchan_server_reply(&g_chan, from, &reply, sizeof reply);
        acted++;
    }
    return acted;
}

// Reads and obeys the request file. Deleted afterwards WHETHER OR NOT
// every line made sense -- a request that could not be parsed has been
// reported, and leaving it would make init re-run it on every later
// doorbell.
static char g_ctl[512];

static void apply_control(void) {
    int fd = open(CONTROL_PATH, O_RDONLY);
    if (fd < 0) return;                       // a bare `reload`: no file
    int64_t n = read(fd, g_ctl, sizeof g_ctl - 1);
    close(fd);
    unlink(CONTROL_PATH);
    if (n <= 0) return;
    g_ctl[n] = '\0';

    char *p = g_ctl;
    while (*p) {
        char *line = p;
        while (*p && *p != '\n') p++;
        if (*p) *p++ = '\0';

        char *sp = line;
        while (*sp && *sp != ' ') sp++;
        if (!*sp) continue;                   // no name: nothing to act on
        *sp++ = '\0';
        while (*sp == ' ') sp++;
        if (!*sp) continue;

        if (k_strcmp(line, "start") == 0)      control_start(sp);
        else if (k_strcmp(line, "stop") == 0)  control_stop(sp);
        else logf1("init: unknown control request %s\n", line);
    }
}

// --- the status file -------------------------------------------------

// One word for why a service is where it is. Ordered by how much it
// overrides: a running service is running whatever else is set, and
// `disabled` outranks the rest because a service with no descriptor is
// no longer declared at all.
static const char *svc_state(const struct service *s) {
    if (s->pid)                                       return "running";
    if (s->disabled)                                  return "disabled";
    if (s->tty_vt)                                    return "template";
    if (s->admin_stopped)                             return "stopped";
    if (s->gave_up)                                   return "crash-loop";
    if (!s->exec[0])                                  return "no-exec";
    if (s->stopped)                                   return "exited";
    if (s->restart == SVC_RESTART_NO && s->started_once)
        return s->last_exit == 0 ? "done" : "failed";
    if (s->due_ms > now_ms())                         return "waiting";
    return "starting";
}

// `-` for a service that never announces anything, so the column does
// not claim a spawn-mode service is "not ready" -- it has nothing to be.
static const char *svc_ready(const struct service *s) {
    if (s->ready_mode != SVC_READY_NOTIFY) return "-";
    // The column is about the process that is RUNNING. `ready` is left
    // set after an exit (it is cleared at the next start, so that the
    // readiness barrier is not re-armed on the way down), which would
    // otherwise show a stopped service as ready.
    if (!s->pid)            return "-";
    if (s->ready)           return "yes";
    if (s->ready_timed_out) return "timeout";
    return "no";
}

// PUBLISHED ON DEMAND, AND ONLY WHEN THE MACHINE IS SETTLED. Two gates,
// and each one is load-bearing:
//
//   g_publish -- nothing is written until somebody rings the doorbell.
//   There is no tmpfs here, so every write is a real disk transaction,
//   and a status nobody has asked for is one nobody reads.
//
//   `settled` -- never while a service is in a restart backoff or has
//   yet to announce itself. That is the honest description of the file:
//   it says where things CAME TO REST. It was ALSO believed to dodge a
//   compositor that a startup write wedged; there was no such bug --
//   the stall was serial_putc() waiting on a stalled COM1 consumer.
//
// WRITTEN ONLY WHEN IT CHANGED, once both gates are open: the loop runs
// on every child exit and every doorbell, and a service manager that
// rewrites a file each pass writes to the disk forever on an idle
// machine.
// GROWN TO EVERY ROW (base/ugrow.h). A status that cannot be built whole
// is not written at all -- a half list would say services are missing.
static char *g_status, *g_status_prev;
static int g_status_cap, g_status_prev_cap;
int g_publish;

// Appends to g_status at *n, growing it; 0 when memory ran out.
static int status_printf(int *n, const char *fmt, ...) {
    for (;;) {
        int room = g_status_cap - *n;
        va_list ap;
        va_start(ap, fmt);
        int w = vsnprintf(room > 0 ? g_status + *n : NULL, room > 0 ? (size_t)room : 0, fmt, ap);
        va_end(ap);
        if (w < 0) return 0;
        if (w < room) { *n += w; return 1; }
        if (!UGROW(g_status, g_status_cap, *n + w + 1)) return 0;
    }
}

static void write_status(int settled) {
    if (!g_publish || !settled) return;

    int n = 0, ok = status_printf(&n, "# NAME             STATE       PID  FAILS  READY    EXEC\n");
    for (int i = 0; i < g_svc_count && ok; i++) {
        struct service *s = &g_svc[i];
        ok = status_printf(&n, "%-18s %-10s %4d %6d  %-7s  %s\n",
                           s->name, svc_state(s), s->pid, s->fast_failures,
                           svc_ready(s), s->exec);
    }
    // A TEMPLATE'S INSTANCES, one row per VT that has a shell to keep.
    struct service *vt = vt_template();
    for (int k = VT_FIRST; vt && k <= VT_LAST && ok; k++) {
        struct vt_shell *v = &g_vts[k];
        if (!v->wanted) continue;
        char name[SVC_NAME_MAX + 8];
        snprintf(name, sizeof name, "%s@tty%d", vt->name, k);
        ok = status_printf(&n, "%-18s %-10s %4d %6d  %-7s  %s\n", name,
                           v->pid ? "running" : v->gave_up ? "crash-loop" : "waiting",
                           v->pid, v->fast_failures, "-", vt->exec);
    }
    if (!ok) {
        static int said;
        if (!said) logf1("init: out of memory for the status file%s\n", "");
        said = 1;
        return;
    }
    if (g_status_prev && k_strcmp(g_status, g_status_prev) == 0) return;

    // **PUBLISHED, NEVER REWRITTEN IN PLACE.** A truncate-then-write
    // let `service` read the file between the two and find it EMPTY --
    // "init supervises no service called toywm" about a desktop that was
    // up -- and once a disk write could sleep, that gap was a whole disk
    // transfer wide. So: write a new file, move the old aside, rename the
    // new in (tftpd.c has the same three steps; rename() replaces since
    // SYS_RENAME2, so the aside is now belt and braces). A reader sees the
    // old file, the new one, or for an instant none, and none is what
    // service already retries on.
    int fd = open(STATUS_PATH ".new", O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;                // no disk, or a full one: not fatal
    int wrote = (int)write(fd, g_status, (size_t)n) == n;
    close(fd);
    if (!wrote) { remove(STATUS_PATH ".new"); return; }
    int had_old = rename(STATUS_PATH, STATUS_PATH ".old") == 0;
    if (rename(STATUS_PATH ".new", STATUS_PATH) != 0) {
        if (had_old) rename(STATUS_PATH ".old", STATUS_PATH);
        remove(STATUS_PATH ".new");
        return;
    }
    if (had_old) remove(STATUS_PATH ".old");
    if (UGROW(g_status_prev, g_status_prev_cap, n + 1)) k_memcpy(g_status_prev, g_status, (size_t)n + 1);
}

// Starts everything that is down and due. Returns the number of
// services still waiting on a backoff or on a dependency, which is what
// decides whether the loop may block.
static int start_due(void) {
    unsigned long long now = now_ms();
    int pending = 0;

    for (int oi = 0; oi < g_svc_count; oi++) {
        // g_order[] is the topological order, not g_svc[]'s. A service
        // waiting on a backoff does NOT hold up the ones after it: this
        // is launch ORDER, not a barrier, and blocking here would let a
        // crash-looping service keep the rest of the machine down.
        struct service *s = &g_svc[g_order[oi]];
        // `Restart=no` still gets its ONE start -- the key says what
        // happens when it EXITS, not whether it runs at all. Reading it
        // as "do not start" is the obvious misreading and would leave a
        // one-shot service silently never running.
        if (s->pid || s->gave_up || s->disabled) continue;
        if (s->tty_vt) continue;        // a template: vt_start_due() starts its instances
        // A descriptor with no Exec= (see load_service). Skipped rather
        // than spawned-and-failed, so the log's refusal is the truth.
        if (!s->exec[0]) continue;
        if (s->restart == SVC_RESTART_NO && s->started_once) continue;
        if (s->stopped) continue;       // it asked to stay down
        if (s->admin_stopped) continue; // somebody else asked it to
        if (s->no_session && g_session[0]) continue;   // the greeter, during a session
        if (s->user_session && !g_session[0] && !has_no_session_form(s)) continue;
        if (s->user_session && g_session[0] && !has_no_session_form(s) && greeter_up()) continue;
        if (now < s->due_ms) { pending++; continue; }
        // THE BARRIER, and the one place launch order stops being the
        // whole story. Counted as pending rather than skipped, so the
        // loop keeps polling instead of blocking on a wake that a
        // readiness announcement will not produce.
        //
        // It holds up only the services ordered after this one. A
        // notify service that is slow does not delay an unrelated one,
        // for the same reason a backoff does not: this is an ordering
        // constraint, not a boot phase.
        if (svc_waiting_on_deps(g_order[oi])) { pending++; continue; }
        start_service(s);
        if (!s->pid && !s->gave_up) pending++;
    }
    return pending;
}

// THE ENVIRONMENT EVERY PROCESS ON THIS SYSTEM INHERITS.
//
// init is pid 1 and the ancestor of everything, and inheritance here is
// a library convention rather than a kernel one (sys_spawn passes
// `environ`) -- so whatever init sets is what the whole tree gets, and
// this is the one place it comes from. That is how a real system does
// it too: on Linux the environment a login shell has was put there by
// pid 1 and passed down, not stored anywhere.
//
// The variables come from /etc/environment, `NAME=value` lines read by
// the shared /etc parser -- Linux's pam_env file, minus its `${}`
// expansion. Read once, at boot: a change reaches processes started
// after the next one, as a Linux edit reaches the next login.
//
// Deliberately SMALL as shipped (data/etc/environment): two variables
// that are true about this system. Anything that cannot be answered
// honestly (TERM, USER, SHELL) is better absent: a program reading
// TERM=xterm here would be told a lie it then acts on.
#define ENVIRONMENT_FILE "/etc/environment"

// A name a shell could export -- [A-Za-z_][A-Za-z0-9_]*. Anything else
// is refused rather than set: dash would not see it, and `=` in a name
// makes environ ambiguous.
static int env_name_ok(const char *k, uint32_t n) {
    if (n == 0 || (k[0] >= '0' && k[0] <= '9')) return 0;
    for (uint32_t i = 0; i < n; i++) {
        char c = k[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_')) return 0;
    }
    return 1;
}

static int env_line(const char *k, uint32_t kl, const char *v, uint32_t vl, void *ctx) {
    (void)ctx;
    char *name = strndup(k, kl), *value = strndup(v, vl);
    if (!name || !value) {
        sys_eprint("init: out of memory reading " ENVIRONMENT_FILE "\n");
    } else if (!env_name_ok(k, kl)) {
        logf1("init: " ENVIRONMENT_FILE ": '%s' is not a variable name -- skipped\n", name);
    } else {
        // NOT overwriting: a repeated name keeps its FIRST value, the
        // one etc_config_get() would answer for it.
        setenv(name, value, 0);
    }
    free(name);
    free(value);
    return 0;
}

static void seed_environment(void) {
    struct etc_config_buf buf = {0};
    if (uconf_load(ENVIRONMENT_FILE, &buf)) {
        etc_config_buf_each_in(&buf, 0, env_line, 0);
        etc_config_buf_free(&buf);
        return;
    }
    etc_config_buf_free(&buf);
    // Missing, unreadable or empty: what it ships with, said in the log
    // so a deleted file does not pass for one that was read. /bin is
    // the system's programs and /usr/bin the native compiler's; HOME is
    // the root because there is one user and ported code reaches for it.
    sys_eprint("init: no " ENVIRONMENT_FILE " -- PATH=/bin:/usr/bin HOME=/\n");
    setenv("PATH", "/bin:/usr/bin", 1);
    setenv("HOME", "/", 1);
}

int main(void) {
    // No pid of its own to report -- there is no getpid() in this ABI,
    // and the kernel names the pid it spawned init as anyway.
    sys_eprint("init: starting\n");

    seed_environment();
    install_hup_handler();

    // THE CHANNEL, if it can be had. A failure here is not fatal and is
    // not silent: init keeps the request file and the doorbell, which is
    // what every `service` falls back to when it finds no beacon.
    if (uchan_server_open(&g_chan, INITCTL_SERVICE) < 0)
        sys_eprint("init: no control channel -- the request file and "
                   "SIGHUP still work\n");

    // NEITHER FILE SURVIVES A BOOT. /run is not emptied here, which is
    // the one way it differs from /run being a tmpfs on a real system:
    // a request left behind by a machine that lost power would
    // otherwise be obeyed by the next one, and last boot's status would
    // be read as this boot's.
    //
    // BEFORE ANYTHING IS SPAWNED, deliberately. These are the only
    // writes init makes during startup, and doing them here puts them
    // ahead of the desktop existing at all -- see write_status() on why
    // a write once it is starting up is not harmless.
    unlink(CONTROL_PATH);
    unlink(STATUS_PATH);
    watchdog_open();
    load_target();
    g_fs_gen = services_gen();
    load_services(1);
    session_boot();
    g_vt_rescan = 1;

    for (;;) {
        watchdog_feed();
        // A DOORBELL IS BOTH A REQUEST AND A RESCAN. Read before
        // deciding what to start, so a `service start` takes effect on
        // this pass rather than the next one.
        if (g_hup) {
            g_hup = 0;
            // FROM HERE ON THERE IS A READER. Everything before the
            // first doorbell is a boot nobody was watching, and init
            // writes nothing during it -- see write_status().
            g_publish = 1;
            apply_control();
            // Resync the generation our own read-and-delete moved, so
            // the branch below does not rescan a second time for it.
            services_changed();
            load_services(0);
            g_vt_rescan = 1;
            hold_fresh(0);   // an explicit reload does not settle
        } else if (services_changed()) {
            // Rescan before deciding what to start, so a descriptor
            // added or removed since the last pass is honoured on this
            // one rather than one iteration late.
            load_services(0);
            g_vt_rescan = 1;
        }

        // BEFORE start_due(), so a service that became ready since the
        // last pass releases its dependents in THIS one rather than a
        // poll interval later -- and the count comes AFTER it, because
        // a service started on this very pass is one whose announcement
        // has not arrived yet. See count_awaiting_ready().
        poll_readiness();
        // ON SIGWINCH -- and after every read of the descriptors: a VT
        // shown before the TTY=vt template was read must not be lost.
        if (g_winch || g_vt_rescan) {
            g_winch = 0;
            g_vt_rescan = 0;
            vt_scan();
        }
        session_kill_due();
        int pending = start_due() + count_awaiting_ready() + vt_start_due();

        // AFTER the pass, not before: what an operator wants to read is
        // where this pass left things, and writing first would publish
        // the previous state with a fresh timestamp on it. `!pending` is
        // the settled test -- see write_status().
        write_status(!pending);

        // STARTUP FINISHED, said ONCE: the first pass with nothing
        // starting or backing off. systemd's "Startup finished in"; a
        // harness waits for this line rather than for the console, which
        // answers before /tmp's ramfs is mounted over what it wrote.
        static int said_finished;
        if (!pending && !said_finished) {
            said_finished = 1;
            snprintf(g_msg, sizeof g_msg, "init: startup finished at %u ms, %d services\n",
                     (unsigned)now_ms(), g_svc_count);
            sys_eprint(g_msg);
        }

        int code = 0;
        int pid;

        if (pending) {
            // A backoff is running, so the wait needs a deadline and
            // waitpid has none. This is the only polling state.
            //
            // THE CHANNEL IS ANSWERED HERE TOO, without waiting: a boot
            // spends its first seconds in this state, and a `reboot` typed
            // then would otherwise time out and stop the machine with
            // every service still running.
            serve_channel();
            if (shutdown_asked()) {
                shutdown_machine(g_shutdown);
                g_shutdown = -1;
            }
            pid = sys_waitpid_nohang(-1, &code);
            if (pid == SYS_RETRY || pid < 0) {
                sys_sleep_ms(POLL_SLEEP_MS);
                continue;
            }
        } else if (g_chan.beacon) {
            // ONE WAIT OVER BOTH, which is what the wakeword is for: a
            // client's request bumps it and so does a child dying
            // (notify_parent(), kernel/proc/sched_exit.c), so this parks
            // for either. Without it a supervisor has to choose which of
            // the two it is willing to notice.
            //
            // The deadline is a backstop, not a poll: everything that
            // should wake this wakes it.
            uchan_server_wait(&g_chan, next_due_ms());
            serve_channel();
            if (shutdown_asked()) {
                shutdown_machine(g_shutdown);
                g_shutdown = -1;
            }
            // DRAIN, THEN PARK. The wakeword counts wakes, not corpses:
            // one bump can stand for several deaths, and re-parking after
            // a single reap left the rest to the next deadline, 2 s each.
            while ((pid = sys_waitpid_nohang(-1, &code)) > 0) reaped(pid, code);
            continue;   // re-run the pass: a reap may have made a restart due
        } else {
            // NO CHANNEL -- the older path, still exercised whenever the
            // beacon could not be published. INTERRUPTIBLE, because a
            // control request is not a child exiting: sys_waitpid()
            // retries -EINTR and would park init again with the doorbell
            // unanswered. A fed watchdog needs a deadline, which a
            // blocking waitpid does not have.
            if (g_wdog >= 0) {
                pid = sys_waitpid_nohang(-1, &code);
                if (pid == SYS_RETRY || pid == 0) { sys_sleep_ms(IDLE_SLEEP_MS); continue; }
            } else {
                pid = sys_waitpid_intr(-1, &code);
            }
        }

        if (pid > 0) { reaped(pid, code); continue; }
        if (shutdown_asked()) {
            shutdown_machine(g_shutdown);
            g_shutdown = -1;
            continue;
        }

        // A DOORBELL LOOKS EXACTLY LIKE "no children" HERE -- both
        // land as a negative return. Sleeping on it would delay every
        // request by the idle interval for no reason, so the flag is
        // asked before the sleep rather than after it.
        if (g_hup || g_winch) continue;

        // -1: no children at all. Nothing to wait on, so idle.
        sys_sleep_ms(IDLE_SLEEP_MS);
    }
}
