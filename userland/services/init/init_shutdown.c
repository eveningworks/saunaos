// init: stopping everything, in reverse start order, then the machine.
#include "init_internal.h"
#include "update_abi.h"   // UPDATE_REBOOT_REQUIRED_PATH

// After SIGKILL, how long init waits for the corpse before going on.
// SIGKILL cannot be caught, so this only ever covers a process the
// kernel has not run yet; init never waits on a service unbounded.
#define SVC_KILL_GRACE_MS 1000
// What everything that is not a service gets between the final SIGTERM
// and SIGKILL -- systemd-shutdown's and sysvinit's killall5 pause.
#define OTHERS_GRACE_MS 2000
#define STOP_POLL_MS 20

// -1 none, else SYS_POWEROFF's argument (1 = reboot, POWEROFF_SOFT_RESTART
// = everything above the kernel): a shutdown asked
// for, and while it runs, the reason a service's exit is not reported --
// its "stopping" line already said what is happening to it.
int g_shutdown = -1;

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
    // Zeroed each time: an older kernel (kernel.old) fills less of it.
    for (int slot = 0; memset(&pi, 0, sizeof pi), sys_proc_info(slot, &pi) == 0; slot++) {
        if (pi.pid <= 1 || pi.tgid != pi.pid || pi.state == PROC_STATE_ZOMBIE ||
            (pi.flags & PROC_INFO_F_KTHREAD)) continue;
        if (sys_kill(pi.pid, sig) == 0) n++;
    }
    return n;
}

static int count_others(void) {
    struct proc_info pi;
    int n = 0;
    for (int slot = 0; memset(&pi, 0, sizeof pi), sys_proc_info(slot, &pi) == 0; slot++)
        if (pi.pid > 1 && pi.tgid == pi.pid && pi.state != PROC_STATE_ZOMBIE &&
            !(pi.flags & PROC_INFO_F_KTHREAD)) n++;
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

// THE SOFT RESTART, once everything else is gone: the kernel applies the
// staged update, and init execs itself -- a new init, which starts the
// services and the session as at boot. A KERNEL OR LOADED MODULE in the
// update (UPDATE_REBOOT_REQUIRED_PATH) needs the machine restarted, and
// so does a refusal; either way the answer is the full reboot.
static void soft_restart(void) {
    unsigned long long deadline = now_ms() + SVC_KILL_GRACE_MS;
    int code, got;
    while (count_others() && now_ms() < deadline) {
        while ((got = sys_waitpid_nohang(-1, &code)) > 0) reaped(got, code);
        sys_sleep_ms(STOP_POLL_MS);
    }
    if (access(UPDATE_REBOOT_REQUIRED_PATH, F_OK) == 0) {
        logf1("init: %s -- restarting the machine instead\n", UPDATE_REBOOT_REQUIRED_PATH);
        return;
    }
    // THE SCRATCH DIRECTORY STARTS EMPTY, as at a boot: the tmpfs service
    // mounts it again, and a mount still there would fail it.
    const char *tmp = tmpdir_for(TMP_VOLATILE);
    int urc = sys_umount(tmp);
    snprintf(g_msg, sizeof g_msg, urc == 0 ? "init: unmounted %s\n"
             : "init: could not unmount %s (%d) -- it keeps its files\n", tmp, urc);
    sys_eprint(g_msg);
    // A PROGRAM STARTED AFTER THE SWEEP is refused by the kernel (-EBUSY):
    // the debug console's commands are started by the kernel itself, at any
    // moment. Swept again and asked again, for a moment, before the machine
    // restarts instead.
    int rc = sys_poweroff(POWEROFF_SOFT_RESTART);
    for (deadline = now_ms() + SVC_KILL_GRACE_MS; rc < 0 && now_ms() < deadline; ) {
        signal_others(SIGKILL);
        while ((got = sys_waitpid_nohang(-1, &code)) > 0) reaped(got, code);
        sys_sleep_ms(STOP_POLL_MS);
        rc = sys_poweroff(POWEROFF_SOFT_RESTART);
    }
    if (rc < 0) {
        snprintf(g_msg, sizeof g_msg, "init: soft restart refused (%d) -- restarting the machine\n", rc);
        sys_eprint(g_msg);
        return;
    }
    sys_eprint("init: soft restart -- starting init again\n");
    char *const argv[] = { "/bin/init", 0 };
    rc = sys_execve(argv[0], argv, 0);
    snprintf(g_msg, sizeof g_msg, "init: could not exec /bin/init (%d) -- restarting the machine\n", rc);
    sys_eprint(g_msg);
}

void shutdown_machine(int reboot) {
    logf1("init: shutting down for %s\n", reboot == POWEROFF_SOFT_RESTART ? "a soft restart"
                                         : reboot ? "reboot" : "power-off");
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

    if (reboot == POWEROFF_SOFT_RESTART) {
        soft_restart();   // returns only when it could not: then a real restart
        reboot = 1;
    }
    logf1("init: %s\n", reboot ? "rebooting" : "powering off");
    sys_poweroff(reboot);
    // Only reached if the platform refused. The services stay down --
    // there is nobody left to want them -- and init goes back to reaping.
    logf1("init: the kernel did not %s the machine\n", reboot ? "restart" : "power off");
}
