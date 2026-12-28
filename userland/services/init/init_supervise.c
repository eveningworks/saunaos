// init: starting a service, deciding what its exit means, and the
// readiness barrier. The design is init.c's header.
#include "init_internal.h"

// Backoff between attempts, indexed by consecutive fast failures. The
// first restart is immediate on purpose: a desktop the user just killed
// should come straight back, and only a service that is actually
// failing pays the wait.
static const int SVC_BACKOFF_MS[] = { 0, 250, 500, 1000, 2000 };

// --- supervision -----------------------------------------------------

// The backoff for the Nth consecutive fast failure. Clamped rather than
// wrapped: past the end of the table the wait simply stops growing,
// which is only ever reached on the attempt before giving up anyway.
unsigned long long backoff_ms(int fast_failures) {
    int max = (int)(sizeof SVC_BACKOFF_MS / sizeof SVC_BACKOFF_MS[0]) - 1;
    int idx = fast_failures < 0 ? 0 : fast_failures;
    if (idx > max) idx = max;
    return (unsigned long long)SVC_BACKOFF_MS[idx];
}

// Records a failure and either schedules the next attempt or gives up.
static void service_failed(struct service *s) {
    if (s->fast_failures >= SVC_MAX_FAST) {
        s->gave_up = 1;
        logf1("<3>init: %s is crash-looping, giving up\n", s->name);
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
char *expand_specifiers(const char *in) {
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

// 0 with `o` and `c` filled (nothing to do for root), -1 when the
// account is unknown or memory ran out -- the service is not started.
// The identity and the login variables are base/ulogin.h's, as /bin/login's.
void creds_release(struct svc_creds *c) {
    ulogin_creds_release(&c->lc);
}

int creds_for(const struct service *s, struct sys_spawn_opts *o, struct svc_creds *c) {
    memset(c, 0, sizeof *c);
    if (s->user_bad || s->bad_words) return -1;   // said when read
    if (s->sandboxed) {
        o->flags |= SPAWN_SANDBOX;
        o->promises = s->promises;
    }
    const char *who = s->user_session ? g_session : s->user;
    if (no_session_form(s)) {
        if (!s->nosess_user[0]) return 0;   // root's: /bin/login drops to the account itself
        who = s->nosess_user;
    }
    if (s->user_session && !who[0]) return -1;   // no session: start_due() never asks
    if (!who[0]) return 0;
    if (ulogin_creds(who, (s->seat ? CRED_SEAT : 0) | s->rights, o, &c->lc) < 0) {
        logf1("init: User=%s is not in /etc/passwd, or its identity could not be built -- not starting it\n", who);
        return -1;
    }
    if (s->user_session) o->session = g_session_id;   // its login form returned above
    if (s->seat) c->dir = c->lc.home;
    return 0;
}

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
    // A kernel that knows SPAWN_CREDS but not a Rights= bit refuses the
    // bit (-EPERM to root alone): the service runs as root, as it did on
    // that kernel, rather than as an account that cannot do its job.
    static int said_rights;
    if (pid < 0 && (o->flags & SPAWN_CREDS) && (o->cred_flags & CRED_RIGHTS_ALL) &&
        sys_errno() == EPERM) {
        if (!said_rights++)
            logf1("init: this kernel knows no Rights= -- %s and the other services "
                  "holding one run as root\n", name);
        o->flags &= ~SPAWN_CREDS;
        pid = sys_spawn_opts(exec, o);
    }
    return pid;
}

// A spawn standing in `dir` (a cwd is inherited, and there is no spawn
// option for one); init itself goes back to `/`.
int spawn_in(const char *dir, const char *exec, struct sys_spawn_opts *o, const char *name) {
    if (dir && chdir(dir) != 0) {
        logf1("init: %s's home is not there -- starting it in /\n", name);
        dir = 0;
    }
    int pid = spawn_as(exec, o, name);
    if (dir) chdir("/");
    return pid;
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
    snprintf(g_msg, sizeof g_msg, "<3>init: %s failed to start (%s)\n",
             s->name, form_exec(s));
    sys_eprint(g_msg);
    service_failed(s);
}

// Records an exit and decides what happens next. Returns 1 if `pid`
// was one of ours.
int service_exited(int pid, int code) {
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

        if (s->user_session && code == INITCTL_EXIT_RESTART) {
            s->fast_failures = 0;
            s->due_ms = now_ms();
            logf1("init: %s asked to be restarted\n", s->name);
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
int count_awaiting_ready(void) {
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
void poll_readiness(void) {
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

// Would start_due() start this one, now or after a wait?
static int may_start(const struct service *s) {
    if (s->gave_up || s->disabled) return 0;
    if (s->tty_vt) return 0;        // a template: vt_start_due() starts its instances
    // A descriptor with no Exec= (see load_service). Skipped rather
    // than spawned-and-failed, so the log's refusal is the truth.
    if (!s->exec[0]) return 0;
    // `Restart=no` still gets its ONE start -- the key says what
    // happens when it EXITS, not whether it runs at all. Reading it
    // as "do not start" is the obvious misreading and would leave a
    // one-shot service silently never running.
    if (s->restart == SVC_RESTART_NO && s->started_once) return 0;
    if (s->stopped) return 0;       // it asked to stay down
    if (s->admin_stopped) return 0; // somebody else asked it to
    return !held_by_session(s);
}

// Down only because of who is signed in, and started when that changes.
int held_by_session(const struct service *s) {
    if (s->no_session) return g_session[0] != 0;   // the greeter, during a session
    if (!s->user_session || has_no_session_form(s)) return 0;
    return !g_session[0] || greeter_up();
}

// Ordered after a service the session holds down (First-boot setup after the
// desktop, at the login screen). Recursion ends: build_order() left no cycle.
int waits_on_held(const struct service *s) {
    int idx = (int)(s - g_svc);
    for (int j = 0; j < g_svc_count; j++) {
        const struct service *dep = &g_svc[j];
        if (*edge(j, idx) && !dep->pid && svc_gates_dependents(dep) &&
            (held_by_session(dep) || waits_on_held(dep))) return 1;
    }
    return 0;
}

// NOBODY IS LEFT TO OWN THE SCREEN: of the seat's services (the desktop,
// the login screen, the console's shell) none runs, none will be started,
// and one was given up on. One a person stopped is not a failure, and a
// shell on another VT is somebody at the machine.
int seat_is_lost(void) {
    int gave_up = 0;
    if (vt_in_use()) return 0;
    for (int i = 0; i < g_svc_count; i++) {
        const struct service *s = &g_svc[i];
        if (!s->seat || s->tty_vt) continue;
        if (s->pid || may_start(s)) return 0;
        gave_up |= s->gave_up;
    }
    return gave_up;
}

// Starts everything that is down and due. Returns the number of
// services still waiting on a backoff or on a dependency, which is what
// decides whether the loop may block.
int start_due(void) {
    unsigned long long now = now_ms();
    int pending = 0;

    for (int oi = 0; oi < g_svc_count; oi++) {
        // g_order[] is the topological order, not g_svc[]'s. A service
        // waiting on a backoff does NOT hold up the ones after it: this
        // is launch ORDER, not a barrier, and blocking here would let a
        // crash-looping service keep the rest of the machine down.
        struct service *s = &g_svc[g_order[oi]];
        if (s->pid || !may_start(s)) continue;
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
        // NOT PENDING behind a held service: that ends with somebody
        // signing in, which wakes the loop itself. Counted, it kept init
        // polling at the login screen, its startup never finished and its
        // status never published.
        if (svc_waiting_on_deps(g_order[oi])) { pending += !waits_on_held(s); continue; }
        start_service(s);
        if (!s->pid && !s->gave_up) pending++;
    }
    return pending;
}
