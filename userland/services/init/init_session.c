// init: the login session (users D2b) and the shells on the text VTs.
// The design is init.c's header.
#include "init_internal.h"

// THE SESSION'S ACCOUNT (users D2b), "" while the greeter is up -- the
// one thing logind keeps here: which account the desktop runs as.
char g_session[256];
// ITS NUMBER, stamped into the cred of everything the session starts
// (abi/cred_abi.h) -- logind's session id -- so Sign out can find every
// process of it, its children included. 0 while the greeter is up.
uint32_t g_session_id;
// A session that ended: its processes were asked to stop, and those left
// at `g_ending_kill_ms` are killed (session_kill_due()).
uint32_t g_ending_id;
unsigned long long g_ending_kill_ms;
// SIGTERM to SIGKILL for a signed-out session's processes: systemd's
// stop timeout is 90 s, but nothing here waits on a session's apps to save.
#define SESSION_KILL_MS 5000

static uint32_t new_session_id(void) {
    static uint32_t last;
    if (++last == 0) last = 1;
    return last;
}

// THE FORM IT RUNS IN NOW: a User=@session service with a NoSessionExec=
// runs that, as root, while no session is on or it is locked; one with a
// NoSessionUser= runs as that account while no session is on.
static int g_locked;   // INITCTL_LOCK: the session's desktop is locked

int has_no_session_form(const struct service *s) {
    return s->user_session && (s->nosess_exec[0] || s->nosess_user[0]);
}

int no_session_form(const struct service *s) {
    if (!s->user_session) return 0;
    if (s->nosess_exec[0]) return !g_session[0] || g_locked;
    return s->nosess_user[0] && !g_session[0];
}

// The exec and arguments of the form it runs in now.
const char *form_exec(const struct service *s) {
    return no_session_form(s) && s->nosess_exec[0] ? s->nosess_exec : s->exec;
}
const char *form_args(const struct service *s) {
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

static void vt_reset_all(void);
static void vt_hangup_all(void);

// A Session=none service still running: the session's desktop waits for
// it, or two compositors would ask for the screen at once.
int greeter_up(void) {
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
int session_begin(const char *name) {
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
void session_kill_due(void) {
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
void session_end(void) {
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
int session_lock(int from, const char *how) {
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
void session_boot(void) {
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

struct vt_shell g_vts[VT_LAST + 1];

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

struct service *vt_template(void) {
    for (int i = 0; i < g_svc_count; i++)
        if (g_svc[i].tty_vt && !g_svc[i].disabled && g_svc[i].exec[0]) return &g_svc[i];
    return 0;
}

static void vt_path(int n, char *out, unsigned cap) {
    snprintf(out, cap, "/dev/tty%d", n);
}

// Which VTs have come on screen since the last look.
void vt_scan(void) {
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

// Is a person at a shell or a login on another VT, or about to be?
int vt_in_use(void) {
    if (!vt_template()) return 0;
    for (int n = VT_FIRST; n <= VT_LAST; n++)
        if (g_vts[n].pid || (g_vts[n].wanted && !g_vts[n].gave_up)) return 1;
    return 0;
}

// A fast exit or a failed spawn: the services' crash-loop rule.
static void vt_failed(int n) {
    struct vt_shell *v = &g_vts[n];
    v->fast_failures++;
    if (v->fast_failures >= SVC_MAX_FAST) {
        v->gave_up = 1;
        snprintf(g_msg, sizeof g_msg, "<3>init: the shell on tty%d is crash-looping, giving up\n", n);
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
        logf1("<3>init: cannot open %s -- no shell on it\n", path);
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
    snprintf(g_msg, sizeof g_msg, "<3>init: %s@tty%d failed to start (%s)\n", t->name, n,
             form_exec(t));
    sys_eprint(g_msg);
    vt_failed(n);
}

// Starts what is due; returns how many wait on a backoff.
int vt_start_due(void) {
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
int vt_exited(int pid, int code) {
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
