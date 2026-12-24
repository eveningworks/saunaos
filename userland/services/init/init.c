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
//
// THE FILES, split by concern (toywm's shape, state shared through
// init_internal.h): this one is the loop, the signals, the watchdog and
// the environment; init_service.c reads the descriptors and orders them;
// init_supervise.c starts services and decides what an exit means;
// init_session.c is the login session and the VT shells; init_control.c
// answers `service` and writes the status file; init_shutdown.c stops it
// all. One file had grown to six concerns, each read on its own.
#include "init_internal.h"

#define TARGET_SETTING "system.default_target"

// The LONGEST init parks when nothing is due. A backstop -- a child
// dying and a client's request both wake it -- so it is long enough to
// cost nothing while idle. It is CLAMPED by the next scheduled deadline
// (next_due_ms below), which is the part that is not optional: a
// service whose restart backoff expires during the park would otherwise
// wait out the whole of it, which is how a 2 s value here failed four
// of tools/tests/sweep/init_test.py's readiness checks. The compositor clamps its
// own wait the same way, against its clients' timers.
#define CHAN_WAIT_MS 2000

// Long enough that an idle machine wakes ~4 times a second. A backstop,
// not the mechanism: an adopted zombie wakes init (the kernel's
// reparent_children() notifies the heir), and every wake DRAINS what is
// reapable rather than taking one -- a poll that is load-bearing is a
// poll whose interval is a correctness constant.
#define IDLE_SLEEP_MS  250

// How finely a pending backoff is checked. Only ever used while a
// restart is actually due, never on an idle machine.
#define POLL_SLEEP_MS  50

char g_target[SETTING_ABI_VALUE_MAX];

char g_msg[128];

unsigned long long now_ms(void) {
    return sys_monotonic_ns() / 1000000ull;
}

void logf1(const char *fmt, const char *a) {
    snprintf(g_msg, sizeof g_msg, fmt, a);
    sys_eprint(g_msg);
}

// A string and two numbers -- the shape a "this is N, the limit is M"
// message needs. Its own function rather than a variadic one because
// init's whole logging surface is three call shapes and a va_list here
// would be the only one.
void logf2(const char *fmt, const char *a, unsigned b, unsigned c) {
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

static volatile int g_winch;   // set by on_winch(), with the signal handlers
static int g_vt_rescan;        // the descriptors were (re)read: look again

// A child is gone: a service's exit, or an orphan the kernel handed us.
// Every orphan reap is reported on stderr, which reaches the kernel log
// -- an init that silently absorbs corpses is one nobody can tell apart
// from an init that has died.
void reaped(int pid, int code) {
    if (service_exited(pid, code)) return;
    if (vt_exited(pid, code)) return;
    snprintf(g_msg, sizeof g_msg, "init: reaped orphan pid %d (code %d)\n", pid, code);
    sys_eprint(g_msg);
}

// --- signals -----------------------------------------------------------

// Set by the SIGHUP handler and read by the loop. A FLAG IS ALL A
// HANDLER MAY DO: it interrupts the loop between any two instructions,
// so reading a file, spawning or logging from inside it would run in
// the middle of whatever the loop was halfway through -- and `malloc`
// here is not async-signal-safe (its lock is not recursive).
volatile int g_hup;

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
void watchdog_release(void) {
    if (g_wdog < 0) return;
    sys_write(g_wdog, "V", 1);
    sys_close(g_wdog);
    g_wdog = -1;
}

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
    services_changed();   // the generation the boot's scan reads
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

        // A SCREEN WITH NOBODY BEHIND IT takes typing and answers nothing. The
        // kernel's own shell needs no program from the disk, and says what to
        // try -- systemd's emergency.target.
        static int gave_up_console;
        if (!gave_up_console && g_shutdown < 0 && seat_is_lost()) {
            gave_up_console = 1;
            sys_eprint("<3>init: neither the desktop nor a login can be started -- giving the console to the kernel's shell\n");
            sys_prctl(PR_GIVE_UP_CONSOLE, 0);
        }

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
