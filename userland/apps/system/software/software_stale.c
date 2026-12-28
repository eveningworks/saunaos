// software_stale.c -- the Updates page's "Still running the old version" rows (software_stale.h).
//
// THREE KINDS OF ROW, by who started the program -- read from the
// process table, never from what a program says about itself:
//   the desktop (toywm itself): Restart desktop, a Leave page action --
//     the compositor alone restarts, and open apps stay open;
//   an app the desktop started: Restart -- asked to close as its X button
//     would ask, then started again by the compositor, as the person. One
//     that outlived its desktop is init's child: known by its desktop entry;
//   a service init started: one row for them all, Restart programs --
//     the soft restart, since init and the session depend on them.
// Anything else (a command run in a terminal) is left out: there is no
// one to restart it for.
#include "software_stale.h"
#include "base/ustale.h"
#include "base/uappentry.h"
#include "base/ugrow.h"
#include "base/ulog.h"
#include "ui/uleave.h"
#include "rt/sys.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DESKTOP_PATH "/bin/wm/system/toywm"
#define INIT_PATH    "/bin/init"
#define POLL_NS      250000000ULL
// An app still open this long after it was asked is waiting on the person
// (a save question): its row says so and offers Restart again.
#define CLOSE_WAIT_NS 5000000000ULL

enum kind { K_DESKTOP, K_APP, K_SERVICES };
enum state { S_IDLE, S_CLOSING, S_REFUSED };

struct prog {
    enum kind kind;
    enum state state;
    char path[QUERY_PROCPATH_MAX];
    char name[64], icon[48];
    int *pid;               // its processes: two windows of an app may be two
    int npid, pid_cap;
    int nasked;             // the first of pid[]: asked to close, or gone before that
    int said_none;          // logged once that one has no window to ask
    unsigned long long asked_ns;   // S_CLOSING: when
    int owed;               // to be restarted once the desktop has (stale_restart_all())
};

struct uui_actionlist g_stale_list;
static struct uui_actionlist_row *g_rows;
static int g_row_cap;
static struct prog *g_prog;
static int g_nprog, g_prog_cap;
static struct ustale *g_stale;
static int g_stale_cap;
static char g_services[96];      // the services row's line: their names
static unsigned long long g_polled;
static unsigned long long g_owed_until;   // the apps' restart is given up on then
#define OWED_NS 60000000000ULL

static int has_entry(const char *path) {
    struct uappentry e;
    if (!uappentry_find_exec(path, &e)) return 0;
    uappentry_free(&e);
    return 1;
}

static int path_of(int pid, char *out, size_t cap) {
    struct query_procpath r;
    QUERY_FOREACH(QUERY_PROCPATH, r, i)
        if (r.pid == pid) return snprintf(out, cap, "%s", r.path) < (int)cap;
    return 0;
}

static int alive(int pid) {
    struct query_procpath r;
    QUERY_FOREACH(QUERY_PROCPATH, r, i)
        if (r.pid == pid) return 1;
    return 0;
}

// A program's row, kept across refreshes so a Restart under way keeps its state.
static struct prog *prog_for(enum kind k, const char *path) {
    for (int i = 0; i < g_nprog; i++)
        if (g_prog[i].kind == k && !strcmp(g_prog[i].path, path)) return &g_prog[i];
    if (!UGROW(g_prog, g_prog_cap, g_nprog + 1)) return 0;
    struct prog *p = &g_prog[g_nprog++];
    memset(p, 0, sizeof *p);
    p->kind = k;
    snprintf(p->path, sizeof p->path, "%s", path);
    struct uappentry e;
    if (k == K_APP && uappentry_find_exec(path, &e)) {
        snprintf(p->name, sizeof p->name, "%s", e.name);
        snprintf(p->icon, sizeof p->icon, "%s", e.icon);
        uappentry_free(&e);
    } else {
        const char *base = strrchr(path, '/');
        snprintf(p->name, sizeof p->name, "%s", base ? base + 1 : path);
    }
    return p;
}

static void add_pid(struct prog *p, int pid) {
    for (int i = 0; i < p->npid; i++) if (p->pid[i] == pid) return;
    if (UGROW(p->pid, p->pid_cap, p->npid + 1)) p->pid[p->npid++] = pid;
}

static void build_rows(void) {
    if (!UGROW(g_rows, g_row_cap, g_nprog > 0 ? g_nprog : 1)) g_nprog = 0;
    for (int i = 0; i < g_nprog; i++) {
        const struct prog *p = &g_prog[i];
        struct uui_actionlist_row *r = &g_rows[i];
        memset(r, 0, sizeof *r);
        r->primary = -1;
        if (p->kind == K_DESKTOP) {
            snprintf(r->title, sizeof r->title, "The desktop");
            snprintf(r->sub, sizeof r->sub, "Taskbar, Start menu and window frames -- your apps stay open");
            r->icon = "cat-desktop";
            r->btn[1] = "Restart desktop";
        } else if (p->kind == K_SERVICES) {
            snprintf(r->title, sizeof r->title, "Background services");
            snprintf(r->sub, sizeof r->sub, "%s -- every program restarts", g_services);
            r->icon = "settings";
            r->btn[1] = "Restart programs";
        } else {
            snprintf(r->title, sizeof r->title, "%s", p->name);
            if (p->state == S_CLOSING)
                snprintf(r->sub, sizeof r->sub, "Closing -- it opens again once it has");
            else if (p->state == S_REFUSED)
                snprintf(r->sub, sizeof r->sub, "Still open -- it may be asking to save");
            else
                snprintf(r->sub, sizeof r->sub, "%s -- %d window%s", p->path, p->npid,
                         p->npid == 1 ? "" : "s");
            r->icon = p->icon[0] ? p->icon : 0;
            r->btn[1] = p->state == S_CLOSING ? 0 : "Restart";
        }
    }
    g_stale_list.rows = g_rows;
    g_stale_list.count = g_nprog;
}

int stale_refresh(struct uapp *a) {
    (void)a;
    int n = ustale_list(&g_stale, &g_stale_cap);
    if (n < 0) n = 0;
    // Rows whose programs are gone go; a closing app's row stays until it reopens.
    int kept = 0;
    for (int i = 0; i < g_nprog; i++) {
        int live = 0;
        for (int k = 0; k < g_prog[i].npid; k++) live += alive(g_prog[i].pid[k]);
        // Closing: the tick reopens it. Refused and closed since by hand: gone.
        if (g_prog[i].state == S_CLOSING || ((g_prog[i].state == S_REFUSED || g_prog[i].owed) && live))
            g_prog[kept++] = g_prog[i];
        else free(g_prog[i].pid);
    }
    g_nprog = kept;
    g_services[0] = '\0';
    int self = sys_getpid();
    for (int i = 0; i < n; i++) {
        const struct ustale *s = &g_stale[i];
        char parent[QUERY_PROCPATH_MAX];
        if (s->pid == self || !path_of(s->ppid, parent, sizeof parent)) continue;
        struct prog *p = 0;
        if (!strcmp(s->path, DESKTOP_PATH)) {
            p = prog_for(K_DESKTOP, s->path);
        } else if (!strcmp(parent, DESKTOP_PATH) || (!strcmp(parent, INIT_PATH) && has_entry(s->path))) {
            p = prog_for(K_APP, s->path);
        } else if (!strcmp(parent, INIT_PATH) && s->pgid == s->ppid) {
            // A SERVICE runs in init's group; an orphan init adopted (a job
            // whose terminal closed) keeps its own, and nobody restarts it.
            p = prog_for(K_SERVICES, "");
            size_t l = strlen(g_services);
            if (l + strlen(s->name) + 3 < sizeof g_services)
                snprintf(g_services + l, sizeof g_services - l, "%s%s", l ? ", " : "", s->name);
        }
        if (p) add_pid(p, s->pid);
    }
    // The desktop first, the services last: the order of how much each restarts.
    for (int i = 1; i < g_nprog; i++)
        for (int j = i; j > 0 && g_prog[j].kind < g_prog[j - 1].kind; j--) {
            struct prog t = g_prog[j]; g_prog[j] = g_prog[j - 1]; g_prog[j - 1] = t;
        }
    build_rows();
    ulogf("updates: %d stale program%s, %d row%s\n", n, n == 1 ? "" : "s", g_nprog,
          g_nprog == 1 ? "" : "s");
    return g_nprog;
}

int stale_count(void) { return g_nprog; }

// Asks each process not asked yet. One with no window stays unasked, for the
// next tick: it may be on its way back to a restarted desktop. NEVER KILLED
// for having none, since it may have something to save. Returns how many were
// asked now.
static int ask_pids(struct uapp *a, struct prog *p) {
    int asked = 0;
    for (int i = p->nasked; i < p->npid; i++) {
        int pid = p->pid[i], took = uapp_request_close_pid(a, pid) > 0;
        if (!took && alive(pid)) {
            if (!p->said_none++) ulogf("updates: %s (pid %d) has no window to ask yet\n", p->path, pid);
            continue;
        }
        asked += took;
        p->pid[i] = p->pid[p->nasked];
        p->pid[p->nasked++] = pid;
    }
    return asked;
}

static void restart_app(struct uapp *a, struct prog *p) {
    p->nasked = p->said_none = 0;
    int asked = ask_pids(a, p);
    p->state = S_CLOSING;
    p->asked_ns = sys_monotonic_ns();
    ulogf("updates: restarting %s (%d process%s, %d asked)\n", p->path, p->npid,
          p->npid == 1 ? "" : "es", asked);
}

static int leave(int (*fn)(void), const char *what) {
    int ok = fn() >= 0;
    if (!ok) ulogf("updates: %s refused (%d)\n", what, errno);
    else ulogf("updates: %s asked\n", what);
    return ok;
}

static void act(struct uapp *a, struct prog *p) {
    if (p->kind == K_DESKTOP) leave(uleave_restart_desktop, "desktop restart");
    else if (p->kind == K_SERVICES) leave(uleave_soft_restart, "soft restart");
    else restart_app(a, p);
}

void stale_fired(struct uapp *a) {
    int r = g_stale_list.fired_row;
    g_stale_list.fired_row = g_stale_list.fired_btn = -1;
    if (r < 0 || r >= g_nprog) return;
    act(a, &g_prog[r]);
    build_rows();
}

// EVERYTHING: the services' soft restart takes the rest with it. The desktop
// restarts FIRST and the apps after it -- an app started again just before
// would be opening its window as the desktop goes, and find none.
void stale_restart_all(struct uapp *a) {
    for (int i = 0; i < g_nprog; i++)
        if (g_prog[i].kind == K_SERVICES) { act(a, &g_prog[i]); return; }
    for (int i = 0; i < g_nprog; i++) {
        if (g_prog[i].kind != K_DESKTOP) continue;
        int ok = leave(uleave_restart_desktop, "desktop restart");
        g_owed_until = sys_monotonic_ns() + OWED_NS;
        for (int k = 0; k < g_nprog; k++) {
            g_prog[k].owed = ok && g_prog[k].kind == K_APP;
            g_prog[k].nasked = g_prog[k].said_none = 0;
        }
        return;
    }
    for (int i = 0; i < g_nprog; i++)
        if (g_prog[i].state != S_CLOSING) restart_app(a, &g_prog[i]);
    build_rows();
}

// The apps owed a restart, each asked once its window is on the new desktop.
static void ask_owed(struct uapp *a, unsigned long long now) {
    for (int i = 0; i < g_nprog; i++)
        for (int k = 0; g_prog[i].kind == K_DESKTOP && k < g_prog[i].npid; k++)
            if (alive(g_prog[i].pid[k])) return;   // the old one is still here
    for (int i = 0; i < g_nprog; i++) {
        struct prog *p = &g_prog[i];
        if (!p->owed) continue;
        int asked = ask_pids(a, p);
        if (!p->nasked) continue;
        p->owed = 0;
        p->state = S_CLOSING;
        p->asked_ns = now;
        ulogf("updates: restarting %s after the desktop (%d asked)\n", p->path, asked);
    }
}

int stale_tick(struct uapp *a) {
    int closing = 0, owed = 0;
    for (int i = 0; i < g_nprog; i++) closing |= g_prog[i].state == S_CLOSING, owed |= g_prog[i].owed;
    if (!closing && !owed) return 0;
    unsigned long long now = sys_monotonic_ns();
    if (now - g_polled < POLL_NS) return 1;
    g_polled = now;
    if (owed && now > g_owed_until)
        for (int i = 0; i < g_nprog; i++) g_prog[i].owed = 0;
    else if (owed) ask_owed(a, now);
    int changed = 0;
    for (int i = 0; i < g_nprog; i++) {
        struct prog *p = &g_prog[i];
        if (p->state != S_CLOSING) continue;
        if (ask_pids(a, p)) p->asked_ns = now;   // another of its windows is back
        int left = 0;
        for (int k = 0; k < p->npid; k++) left += alive(p->pid[k]);
        if (left) {
            if (now - p->asked_ns < CLOSE_WAIT_NS) continue;
            p->state = S_REFUSED;
            ulogf("updates: %s is still open\n", p->path);
            build_rows();
            uapp_redraw(a);
            continue;
        }
        char *argv[] = { p->path, 0 };
        int pid = uapp_launch(a, argv);
        ulogf("updates: %s closed, started again as pid %d\n", p->path, pid);
        p->state = S_IDLE;
        changed = 1;
    }
    return changed ? -1 : 1;
}
