// init: what answers /bin/service -- the channel, the request file,
// realtime grants -- and the status file it reads back.
//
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
#include "init_internal.h"
#include <stdarg.h>

// THE CHANNEL, beside the request file rather than instead of it. A
// client that finds no beacon uses the file and the doorbell, so the
// older path stays reachable rather than becoming a guess.
struct uchan_server g_chan;

// The sender of a control message is root (QUERY_PROC's euid).
static int sender_is_root(int pid) {
    struct proc_info pi;
    for (int slot = 0; sys_proc_info(slot, &pi) == 0; slot++)
        if (pi.pid == pid && pi.tgid == pid) return pi.euid == 0;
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

// INITCTL_DESKTOP. The services of the graphical target a text boot passed
// over are read now; what runs already keeps running.
static int control_desktop(int from) {
    struct proc_info pi;
    int ok = 0;
    for (int slot = 0; !ok && sys_proc_info(slot, &pi) == 0; slot++)
        ok = pi.pid == from && pi.tgid == from && (pi.euid == 0 || (pi.cred_flags & CRED_SEAT));
    if (!ok || k_strcmp(g_target, TARGET_RESCUE) == 0) return INITCTL_REFUSED;
    if (k_strcmp(g_target, TARGET_GRAPHICAL) != 0) {
        k_strlcpy(g_target, TARGET_GRAPHICAL, sizeof g_target);
        logf1("init: target %s, asked for\n", g_target);
        load_services(0);
    }
    return control_start(g_session[0] ? "toywm" : "greeter");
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

// One pass: adopt any new client, answer everything queued. Returns how
// many requests it acted on, so the caller knows the pass did work.
int serve_channel(void) {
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
        else if (m.verb == INITCTL_DESKTOP) r = control_desktop(who);
        else if (m.verb == INITCTL_REBOOT || m.verb == INITCTL_POWEROFF ||
                 m.verb == INITCTL_SOFT_RESTART) {
            // ANSWERED FIRST, acted on by the loop: the caller is waiting
            // for this reply, and it is among what the shutdown stops.
            g_shutdown = m.verb == INITCTL_SOFT_RESTART ? POWEROFF_SOFT_RESTART
                       : m.verb == INITCTL_REBOOT;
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

void apply_control(void) {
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
    // Before "stopped": a session's start and end stop these by the same
    // flag, and clear it when the other comes.
    if (!s->gave_up && held_by_session(s))            return "held";
    if (s->admin_stopped)                             return "stopped";
    if (s->gave_up)                                   return "crash-loop";
    if (!s->exec[0])                                  return "no-exec";
    if (s->stopped)                                   return "exited";
    if (s->restart == SVC_RESTART_NO && s->started_once)
        return s->last_exit == 0 ? "done" : "failed";
    if (waits_on_held(s))                             return "held";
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

// One row. NO PROCESS IS A DASH, not a pid of 0; both readers (service.c,
// Task Manager) split on blanks and atoi() it, which is 0 again.
static int status_row(int *n, const char *name, const char *state, int pid, int fails,
                      const char *ready, const char *exec) {
    char num[12] = "-";
    if (pid) snprintf(num, sizeof num, "%d", pid);
    return status_printf(n, "%-18s %-10s %4s %6d  %-7s  %s\n", name, state, num, fails, ready, exec);
}

void write_status(int settled) {
    if (!g_publish || !settled) return;

    int n = 0, ok = status_printf(&n, "# NAME             STATE       PID  FAILS  READY    EXEC\n");
    for (int i = 0; i < g_svc_count && ok; i++) {
        struct service *s = &g_svc[i];
        ok = status_row(&n, s->name, svc_state(s), s->pid, s->fast_failures, svc_ready(s), s->exec);
    }
    // A TEMPLATE'S INSTANCES, one row per VT that has a shell to keep.
    struct service *vt = vt_template();
    for (int k = VT_FIRST; vt && k <= VT_LAST && ok; k++) {
        struct vt_shell *v = &g_vts[k];
        if (!v->wanted) continue;
        char name[SVC_NAME_MAX + 8];
        snprintf(name, sizeof name, "%s@tty%d", vt->name, k);
        ok = status_row(&n, name, v->pid ? "running" : v->gave_up ? "crash-loop" : "waiting",
                        v->pid, v->fast_failures, "-", vt->exec);
    }
    if (!ok) {
        static int said;
        if (!said) logf1("init: out of memory for the status file%s\n", "");
        said = 1;
        return;
    }
    // ...or when somebody removed it: a reader would wait for it in vain.
    struct sys_stat st;
    if (g_status_prev && k_strcmp(g_status, g_status_prev) == 0 && sys_stat(STATUS_PATH, &st) == 0) return;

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
