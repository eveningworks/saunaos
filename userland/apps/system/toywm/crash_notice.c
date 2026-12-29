// See crash_notice.h.
//
// THE STORE OF THE POP-UPS, NOT THEIR PICTURE: the desktop shell draws each
// card on a surface of its own (wm_toasts.h) from what is published here
// (crash_notice_fill_view(), base/unotifyview.h), and this keeps when each
// goes, what its buttons do and the clicks, hit-tested with the rects the
// shell sent.
//
// FOUR KINDS OF CARD share the timing: a crash (polled
// from the kernel), a FILE a client made (WIN_REQ_NOTICE, a screenshot so
// far), which carries a thumbnail and Open / Copy / Folder, the windows a
// Close all left open, and a REMOTE DESKTOP REQUEST. The compositor acts
// on the first three itself, because the client is usually gone by the
// time anyone clicks; a request is the one whose answer goes BACK to the
// client that asked (WIN_EV_REMOTE_ANSWER), which is waiting for it.
#include "wm_priv.h"   // wm_priv_kill()
#include "wm_internal.h"
#include "base/uworker.h"   // a screenshot card's picture, decoded off the frame
#include "wm_spawn.h"   // starts programs off the frame
#include "wm_overlay.h"
#include "wm_toasts.h"
#include "wm_shell.h"     // wm_shell_want(): a question brings the shell back
#include "crash_notice.h"
#include "wm_notify.h"
#include "wm_flash.h"
#include "base/uappreg.h"
#include "media/icon_cache.h"
#include "ui/uui.h"
#include "ui/utoast.h"      // what a card measures: the shell draws it with the same
#include "base/unotifyview.h"
#include "query_abi.h"
#include "kapi.h"
#include "rt/sys.h"   // sys_query_record(), sys_spawn(), sys_monotonic_ns()
#include "media/uimg.h"
#include "media/uclip.h"
#include "base/ucrash.h"   // the message a report carries
#include "base/uopen.h"
#include "win_proto.h"
#include "wm_log.h"
#include "base/ulog.h"
#include <stdio.h>
#include <stdlib.h>

#define MAX_NOTICES   3
#define SHOW_NS       12000000000ull   // a notice stays 12 s, longer while hovered
#define POLL_NS       500000000ull
#define RECENT_NS     60000000000ull   // "the desktop restarted" only if it just did

// The close box, then up to four actions; what they are is the kind's.
enum { BTN_CLOSE = 0, BTN_A, BTN_B, BTN_C, BTN_D, BTNS };
#define BTN_DETAILS BTN_A   // a crash's
#define BTN_REOPEN  BTN_B
#define BTN_SHOW    BTN_A   // a close-all's
#define BTN_FORCE   BTN_B
#define BTN_DENY    BTN_A   // a remote request's
#define BTN_VIEW    BTN_B
#define BTN_ALLOW   BTN_C
#define BTN_ALWAYS  BTN_D   // its "Always allow" box, a toggle
enum { KIND_CRASH = 0, KIND_SHOT, KIND_STAYED, KIND_REMOTE, KIND_ACTION, KIND_APP };
#define ASK_NS ((uint64_t)WIN_REMOTE_ASK_S * 1000000000ull)

#define PATH_MAX_NOTICE (WIN_NOTICE_PIECES_MAX * (WIN_TITLE_LEN - 1) + 1)

struct notice {
    int kind;
    uint32_t id;                  // the published card's: the shell's surface names it
    char title[WIN_NOTIFY_TITLE_MAX];
    char sub[WIN_NOTIFY_BODY_MAX];
    char icon[32];
    // WHO IS SPEAKING, AND HOW LOUDLY (wm_notify.h): the app a person
    // turns off in Settings, the urgency Do Not Disturb weighs, and
    // whether the history keeps it at all. Set by each kind's producer.
    char app[WIN_NOTIFY_APP_MAX];
    int urgency;
    int transient;
    uint32_t hist;                // its history row, 0 for none
    uint32_t cid;                 // a client's notification id (KIND_APP; `pid` is the sender)
    char act_label[WIN_NOTIFY_ACTIONS][WIN_NOTIFY_ACTION_MAX];
    int nact;
    uint64_t shown_at;            // when it went up: the timeout line runs from here
    char report[QUERY_CRASH_REPORT_MAX];
    char reopen[WM_APP_KEY_MAX];  // a crashed desktop app's entry, by its key; "" for any other program
    char path[PATH_MAX_NOTICE];   // a file notice's file
    int thumb_w, thumb_h;         // ...and its picture's size in the card, 0 for none
    uint32_t *seq;                // a close-all's windows, by open_seq; owned
    int nwin;
    int drawn;                    // the shell has shown it: `gui state` describes it from then
    int pid;                      // a remote request's asker: the answer goes there
    int always;                   // ...and its box
    int no_always;                // ...which this request does not offer
    char peer[16];
    char action[24];              // an action card's one button ("Undo")
    void (*act)(void);            // ...and what it does
    int own;                      // news with its own button: never replaced by an Undo, nor replaces one
    int live;                     // the live-session card: gone once the installer is open
    uint64_t until;
};

int crash_notice_open;
static struct notice g_n[MAX_NOTICES];   // [0] is the newest, drawn lowest
static int g_count;
static uint32_t g_seen;                  // the newest crash seq already told
static uint64_t g_next_poll;
static int g_hover = -1;                 // the button under the pointer: card * BTNS + button
static int g_hover_card = -1;            // the card under it, which does not expire
static uint32_t g_next_id = 1;

// WHO A CRASHED PROCESS WAS, BY ITS WINDOW: the kernel names a crash by its
// executable, and one that runs others (w16, for every Windows and DOS
// program) is as many apps as it has windows' app_ids. Its windows usually
// close before the crash is read here, so each client's is kept as it goes.
struct ident {
    int pid;
    uint64_t gone_ns;
    char key[WM_APP_KEY_MAX];
    char title[WIN_NOTIFY_TITLE_MAX];
};
static struct ident g_gone[8];   // QUERY_CRASH keeps as many
static unsigned g_ngone;

static int ident_of_windows(int pid, struct ident *out) {
    for (int i = 0; i < window_count; i++) {
        const struct window *w = windows[i];
        if (w->client_pid != pid || w->popup || w->dialog) continue;
        *out = (struct ident){ .pid = pid, .gone_ns = sys_monotonic_ns() };
        k_strlcpy(out->key, w->app_key[0] ? w->app_key : w->app_id, sizeof out->key);
        k_strlcpy(out->title, w->title ? w->title : "", sizeof out->title);
        return 1;
    }
    return 0;
}

void crash_notice_client_gone(int pid) {
    struct ident id;
    if (ident_of_windows(pid, &id)) g_gone[g_ngone++ % (sizeof g_gone / sizeof g_gone[0])] = id;
}

static int ident_of_crash(const struct query_crash *c, struct ident *out) {
    if (ident_of_windows(c->pid, out)) return 1;
    for (unsigned i = 0; i < sizeof g_gone / sizeof g_gone[0]; i++)
        if (g_gone[i].pid == c->pid && g_gone[i].gone_ns >= c->uptime_ns) {   // not an earlier process of that pid
            *out = g_gone[i];
            return 1;
        }
    return 0;
}

// A program that had no window, by its path. Not by an entry that starts it
// with arguments: that is one of the several apps it may have been.
static const struct gui_app *app_by_exec(const char *exec) {
    for (int i = 0; i < gui_app_visible_count(GUI_SHOW_ALL); i++) {
        const struct gui_app *a = gui_app_visible_at(GUI_SHOW_ALL, i);
        if (!a || !a->exec_path) continue;
        if (k_strcmp(a->exec_path, exec) == 0) return a;
    }
    return 0;
}

// What a card owns, given back.
static void release(struct notice *n) {
    free(n->seq);
    n->seq = 0;
}

// A client's card gone UNANSWERED with no history row to answer it later (a
// transient's): its sender hears it closed, or waits for ever. One with a
// row still may be answered there.
static void unanswered(const struct notice *n) {
    if (n->kind == KIND_APP && !n->hist) wm_notify_answer(n->pid, n->cid, WIN_NOTIFY_CLOSED);
}

// The oldest card pushed out by newer ones: what it owns goes with it.
static void push_out_last(void) {
    if (g_hover_card == g_count - 1) g_hover_card = g_hover = -1;
    struct notice *n = &g_n[--g_count];
    unanswered(n);
    release(n);
}

// Records it in the history and puts the card up -- unless Do Not Disturb
// or the app's own setting holds it (wm_notify_note()). 1 when it is up,
// as g_n[0].
static int push(const struct notice *in) {
    struct notice copy = *in;
    struct notice *n = &copy;
    struct nf_note note = {
        .app = n->app[0] ? n->app : 0, .icon = n->icon, .title = n->title, .body = n->sub,
        .urgency = n->urgency, .transient = n->transient,
        .target_kind = n->kind == KIND_SHOT ? NF_TARGET_FILE
                     : n->kind == KIND_CRASH && n->report[0] ? NF_TARGET_REPORT
                     : n->kind == KIND_APP ? NF_TARGET_CLIENT : NF_TARGET_NONE,
        .target = n->kind == KIND_SHOT ? n->path : n->kind == KIND_CRASH ? n->report : 0,
        .pid = n->pid, .cid = n->cid,
    };
    if (!wm_notify_note(&note, &n->hist)) {
        // HELD: the history has it; what the card would have owned goes.
        unanswered(n);
        release(n);
        return 0;
    }
    if (g_count == MAX_NOTICES) push_out_last();
    for (int i = MAX_NOTICES - 1; i > 0; i--) g_n[i] = g_n[i - 1];
    // THE HOVER MOVES WITH ITS CARD, one place older.
    if (g_hover_card >= 0) g_hover_card++;
    if (g_hover >= 0) g_hover += BTNS;
    g_n[0] = *n;
    g_n[0].id = g_next_id++;
    if (!g_n[0].id) g_n[0].id = g_next_id++;   // 0 names no card
    g_n[0].shown_at = sys_monotonic_ns();
    g_n[0].until = g_n[0].shown_at + (n->kind == KIND_REMOTE ? ASK_NS : SHOW_NS);
    // CRITICAL STAYS until answered, as freedesktop's critical does.
    if (n->urgency == WIN_NOTIFY_URGENCY_CRITICAL && n->kind != KIND_REMOTE) g_n[0].until = UINT64_MAX;
    g_count++;
    crash_notice_open = 1;
    // A QUESTION MUST BE SEEN: a shell given up after quick deaths is asked
    // back for one. Not for every card -- a crashing shell's own crash card
    // would bring it back to crash again, for ever.
    if (n->urgency == WIN_NOTIFY_URGENCY_CRITICAL && !wm_shell_host_pid()) wm_shell_want();
    crash_notice_damage();
    return 1;
}

static void drop(int i) {
    // THE HOVER GOES WITH ITS CARD: left on the slot, the next card there
    // would never run out until the pointer moved.
    if (g_hover_card == i) g_hover_card = -1;
    else if (g_hover_card > i) g_hover_card--;
    g_hover = -1;
    release(&g_n[i]);
    for (int j = i; j < g_count - 1; j++) g_n[j] = g_n[j + 1];
    g_count--;
    crash_notice_open = g_count > 0;
    crash_notice_damage();
    crash_notice_restack();   // its surface hidden now, not when the shell has heard
}

// THE STACK FITS THE SCREEN: picture cards are tall, and one off the top
// would have its buttons out of reach. The oldest goes.
void crash_notice_restack(void) {
    while (wm_toasts_restack() && g_count > 1) {
        push_out_last();
        crash_notice_open = g_count > 0;
        crash_notice_damage();
    }
}

int crash_notice_count(void) { return g_count; }

uint32_t crash_notice_id_at(int i, int *remote) {
    *remote = i >= 0 && i < g_count && g_n[i].kind == KIND_REMOTE;
    return i >= 0 && i < g_count ? g_n[i].id : 0;
}

int crash_notice_index(uint32_t id) {
    for (int i = 0; id && i < g_count; i++) if (g_n[i].id == id) return i;
    return -1;
}

static const char *basename_of(const char *p) {
    const char *b = p;
    for (const char *c = p; *c; c++) if (*c == '/') b = c + 1;
    return b;
}

// What stopped it, as a sentence: "A page fault stopped it." for a
// fault, "It was killed by SIGSEGV." for a core-dumping signal.
static void cause(const char *fault, char *out, int cap) {
    if (k_strncmp(fault, "Killed by ", 10) == 0) {
        snprintf(out, (size_t)cap, "It was killed by %s.", fault + 10);
        return;
    }
    char f[QUERY_CRASH_FAULT_MAX];
    k_strlcpy(f, fault, sizeof f);
    if (f[0] >= 'A' && f[0] <= 'Z') f[0] = (char)(f[0] + 32);
    snprintf(out, (size_t)cap, "A %s stopped it.", f);
}

// The first line of the report's message, or 0 when it has none.
static int report_headline(const char *path, char *out, int cap) {
    static struct ucrash r;
    if (ucrash_load(&r, path) != 0) return 0;
    ucrash_headline(&r, out, cap);
    return out[0] != 0;
}

static void tell(const struct query_crash *c) {
    struct notice n;
    k_memset(&n, 0, sizeof n);
    static struct ident id;   // off the frame loop's stack
    int had_window = ident_of_crash(c, &id);
    const struct gui_app *a = had_window ? wm_entry_of_key(id.key) : app_by_exec(c->program);
    const char *name = a && a->name ? a->name : had_window && id.title[0] ? id.title : basename_of(c->program);
    snprintf(n.title, sizeof n.title, "%s closed unexpectedly", name);
    char why[64];
    cause(c->fault, why, sizeof why);
    snprintf(n.sub, sizeof n.sub, c->report[0] ? "%s A report was saved."
                                                : "%s No report could be saved.", why);
    // WHAT THE PROGRAM SAID IT DIED OF, when it said (set_abort_message()):
    // the report is complete by the time `report` names it.
    char said[sizeof n.sub];
    if (c->report[0] && report_headline(c->report, said, sizeof said)) {
        char sub[sizeof n.sub];
        size_t l = k_strlen(said);
        const char *stop = l && (said[l - 1] == '.' || said[l - 1] == '!' || said[l - 1] == '?') ? "" : ".";
        snprintf(sub, sizeof sub, "%s%s A report was saved.", said, stop);
        if (!crash_notice_sub_fits(sub)) snprintf(sub, sizeof sub, "%s", said);
        if (crash_notice_sub_fits(sub)) k_strlcpy(n.sub, sub, sizeof n.sub);
    }
    k_strlcpy(n.icon, a && a->icon_name && a->icon_name[0] ? a->icon_name : "crashreports",
              sizeof n.icon);
    k_strlcpy(n.report, c->report, sizeof n.report);
    if (a && a->key) k_strlcpy(n.reopen, a->key, sizeof n.reopen);   // a daemon has none: init restarts it
    k_strlcpy(n.app, "Crash Reports", sizeof n.app);
    n.urgency = WIN_NOTIFY_URGENCY_NORMAL;
    push(&n);
}

// --- the windows a Close all left open -------------------------------------

void crash_notice_stayed(const char *title, const char *sub, const char *icon,
                         const uint32_t *seq, int n) {
    struct notice c;
    k_memset(&c, 0, sizeof c);
    c.kind = KIND_STAYED;
    k_strlcpy(c.title, title, sizeof c.title);
    k_strlcpy(c.sub, sub, sizeof c.sub);
    k_strlcpy(c.icon, icon ? icon : "tb-close-all", sizeof c.icon);
    c.seq = n > 0 && seq ? malloc((size_t)n * sizeof *c.seq) : 0;
    if (c.seq) k_memcpy(c.seq, seq, (size_t)n * sizeof *c.seq);
    else if (n > 0) wm_logf("notice: no memory for the windows left -- the card cannot act on them\n");
    c.nwin = c.seq ? n : 0;
    k_strlcpy(c.app, "Desktop", sizeof c.app);
    c.urgency = WIN_NOTIFY_URGENCY_CRITICAL;   // a Close all is waiting on it
    c.transient = 1;
    push(&c);
}

// --- a card with one action -------------------------------------------------

void crash_notice_action(const char *title, const char *sub, const char *icon,
                         const char *action, void (*act)(void)) {
    struct notice c;
    k_memset(&c, 0, sizeof c);
    c.kind = KIND_ACTION;
    k_strlcpy(c.title, title, sizeof c.title);
    k_strlcpy(c.sub, sub ? sub : "", sizeof c.sub);
    k_strlcpy(c.icon, icon ? icon : "tb-undo", sizeof c.icon);
    k_strlcpy(c.action, action, sizeof c.action);
    c.act = act;
    k_strlcpy(c.app, "Desktop", sizeof c.app);
    c.urgency = WIN_NOTIFY_URGENCY_NORMAL;
    c.transient = 1;   // an Undo means nothing once its card is gone
    // A newer action replaces the old one's card: only the latest can be taken back.
    for (int i = g_count - 1; i >= 0; i--) if (g_n[i].kind == KIND_ACTION && g_n[i].act && !g_n[i].own) drop(i);
    push(&c);
}

void crash_notice_info(const char *title, const char *sub, const char *icon,
                       const char *button, int stays) {
    crash_notice_info_from("Drives", title, sub, icon, button, stays);
}

void crash_notice_drop_info(const char *title) {
    for (int i = g_count - 1; i >= 0; i--)
        if (g_n[i].kind == KIND_ACTION && (!g_n[i].act || g_n[i].own) && !k_strcmp(g_n[i].title, title)) drop(i);
}

static void info_card(const char *app, const char *title, const char *sub, const char *icon,
                      const char *button, int stays, void (*act)(void)) {
    struct notice c;
    k_memset(&c, 0, sizeof c);
    c.kind = KIND_ACTION;
    k_strlcpy(c.title, title, sizeof c.title);
    k_strlcpy(c.sub, sub ? sub : "", sizeof c.sub);
    k_strlcpy(c.icon, icon ? icon : "tb-info", sizeof c.icon);
    k_strlcpy(c.action, button ? button : "", sizeof c.action);
    k_strlcpy(c.app, app, sizeof c.app);
    // News that must not be missed stays, and gets through Do Not Disturb.
    c.urgency = stays ? WIN_NOTIFY_URGENCY_CRITICAL : WIN_NOTIFY_URGENCY_NORMAL;
    c.act = act;
    c.own = act != 0;
    push(&c);
}

void crash_notice_info_from(const char *app, const char *title, const char *sub, const char *icon,
                            const char *button, int stays) {
    info_card(app, title, sub, icon, button, stays, 0);
}

void crash_notice_test(const char *title) {
    struct notice c;
    k_memset(&c, 0, sizeof c);
    c.kind = KIND_ACTION;
    k_strlcpy(c.title, title, sizeof c.title);
    k_strlcpy(c.sub, "Posted by gui toast", sizeof c.sub);
    k_strlcpy(c.icon, "tray-bell", sizeof c.icon);
    k_strlcpy(c.app, "Shell", sizeof c.app);
    c.urgency = WIN_NOTIFY_URGENCY_NORMAL;
    c.transient = 1;
    push(&c);
}

void crash_notice_info_act(const char *app, const char *title, const char *sub, const char *icon,
                           const char *button, void (*act)(void)) {
    info_card(app, title, sub, icon, button, 0, act);
}

// --- a client's notification (WIN_REQ_NOTIFY, wm_notify.c) ----------------

void crash_notice_client(int pid, uint32_t id, const char *app, const char *icon,
                         const char *title, const char *body, const char *const *actions,
                         int nact, int urgency, int transient) {
    struct notice c;
    k_memset(&c, 0, sizeof c);
    c.kind = KIND_APP;
    c.pid = pid;
    c.cid = id;
    k_strlcpy(c.app, app, sizeof c.app);
    k_strlcpy(c.icon, icon && icon[0] ? icon : "tray-bell", sizeof c.icon);
    k_strlcpy(c.title, title, sizeof c.title);
    k_strlcpy(c.sub, body ? body : "", sizeof c.sub);
    for (int k = 0; k < nact && k < WIN_NOTIFY_ACTIONS; k++)
        k_strlcpy(c.act_label[c.nact++], actions[k], sizeof c.act_label[0]);
    c.urgency = urgency;
    c.transient = transient;
    push(&c);
}

void crash_notice_drop_client(int pid, uint32_t id) {
    for (int i = g_count - 1; i >= 0; i--)
        if (g_n[i].kind == KIND_APP && g_n[i].pid == pid && g_n[i].cid == id) drop(i);
}

static int installer_open(void) {
    for (int i = 0; i < window_count; i++)
        if (k_strcmp(windows[i]->app_id, "installer") == 0) return 1;
    return 0;
}

static int stayed_open(const struct notice *n) {
    for (int k = 0; k < n->nwin; k++)
        if (wm_window_by_seq(n->seq[k]) >= 0) return 1;
    return 0;
}

// --- a file a client made (WIN_REQ_NOTICE) --------------------------------

static const char *basename_of(const char *p);

// The path arrives in pieces; one assembly per sender, the last piece
// puts the card up.
#define ASSEMBLIES 4
static struct { int pid; int have; char buf[PATH_MAX_NOTICE]; } g_asm[ASSEMBLIES];

// A SCREENSHOT'S PATH ONLY: absolute, a .qoi or .png, plain characters,
// no `..`. Any client may send the request, and the card decodes the
// file in the compositor and offers to open it -- so it is held to what
// the one kind ever names, which also keeps it fit for a JSON string.
// The FOLDER is the person's choice (Screenshot's Options), so it is not
// pinned to Pictures/Screenshots; no SPACE, because Folder hands the path
// to Files as its argument line.
static int fit_path(const char *p) {
    if (p[0] != '/') return 0;
    for (const char *c = p; *c; c++) {
        int ok = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') ||
                 *c == '/' || *c == '-' || *c == '_' || *c == '.';
        if (!ok) return 0;
        if (c[0] == '.' && c[1] == '.') return 0;
    }
    size_t n = k_strlen(p);
    return n > 4 && (!k_strcmp(p + n - 4, ".qoi") || !k_strcmp(p + n - 4, ".png"));
}

#define THUMB_SOURCE_MAX (64u * 1024 * 1024)   // a larger file gets a card without a picture

// THE PICTURE'S SIZE, from its header: the shell decodes it, fitted to this.
struct shot_job { struct notice n; int copied, tw; char dims[24]; };
static void shot_run(void *ctx) {
    struct shot_job *j = ctx;
    struct uimg_info in;
    struct sys_stat st;
    if (sys_stat(j->n.path, &st) != 0 || st.size > THUMB_SOURCE_MAX || uimg_load_info(j->n.path, &in) != 0 ||
        in.w <= 0 || in.h <= 0)
        return;
    int tw = j->tw;
    int th = tw * in.h / in.w;
    int maxh = tw * 9 / 16;
    if (th > maxh) { th = maxh; tw = th * in.w / in.h; }
    if (tw > 0 && th > 0) { j->n.thumb_w = tw; j->n.thumb_h = th; }
    snprintf(j->dims, sizeof j->dims, ", %d x %d", in.w, in.h);
}
static void shot_done(void *ctx) {
    struct shot_job *j = ctx;
    snprintf(j->n.sub, sizeof j->n.sub, "%s%s%s", basename_of(j->n.path), j->dims,
             j->copied ? " -- on the clipboard" : "");
    push(&j->n);
    free(j);
}

static void tell_file(int kind, unsigned flags, const char *path) {
    if (kind != WIN_NOTICE_SCREENSHOT || !fit_path(path)) return;
    if (flags & WIN_NOTICE_F_FLASH) {
        wm_flash_start();
        WM_REDRAW();
    }
    // THE ACTION A TEST WAITS FOR: the flash lasts a quarter of a second.
    ulogf("wm: notice %s%s %s\n", (flags & WIN_NOTICE_F_FLASH) ? "flash " : "",
            (flags & WIN_NOTICE_F_NO_CARD) ? "no-card" : "card", path);
    if (flags & WIN_NOTICE_F_NO_CARD) return;
    struct notice n;
    k_memset(&n, 0, sizeof n);
    n.kind = KIND_SHOT;
    k_strlcpy(n.path, path, sizeof n.path);
    k_strlcpy(n.title, "Screenshot saved", sizeof n.title);
    k_strlcpy(n.icon, "screenshot", sizeof n.icon);
    k_strlcpy(n.app, "Screenshot", sizeof n.app);
    n.urgency = WIN_NOTIFY_URGENCY_NORMAL;
    // THE PICTURE'S SIZE, ON THE WORKER (a file on disk): the card goes up
    // when it is known, and a file that will not read is a card without one.
    struct shot_job *j = calloc(1, sizeof *j);
    if (!j) { snprintf(n.sub, sizeof n.sub, "%s", basename_of(path)); push(&n); return; }
    j->n = n;
    j->copied = (flags & WIN_NOTICE_F_COPIED) != 0;
    j->tw = utoast_picture_w();   // the font is the frame's
    if (!uworker_call(shot_run, shot_done, j)) { shot_done(j); }
}

// --- a remote desktop request (WIN_NOTICE_REMOTE) ------------------------

static void answer(const struct notice *n, int a, int always) {
    struct win_event ev;
    k_memset(&ev, 0, sizeof ev);
    ev.type = WIN_EV_REMOTE_ANSWER;
    ev.a = a;
    ev.b = always;
    wm_client_push_event(n->pid, &ev);
    ulogf("wm: remote request %s from %s answered %s%s\n", n->peer, n->peer,
          a == WIN_REMOTE_ALLOW ? "allow" : a == WIN_REMOTE_VIEW ? "view-only" : "deny",
          always ? " always" : "");
}

// A REQUEST IS ONLY /bin/remoted's TO MAKE: any client may send the
// message, and a card that asks "let this address use your screen?" is
// exactly what a hostile program would forge to get a click.
static void tell_remote(int pid, unsigned flags, const char *text) {
    if (!wm_pid_exec_is(pid, "/bin/remoted")) {
        wm_logf("notice: remote request from pid %d refused -- not /bin/remoted\n", pid);
        return;
    }
    struct notice n;
    k_memset(&n, 0, sizeof n);
    n.kind = KIND_REMOTE;
    n.pid = pid;
    n.no_always = (flags & WIN_NOTICE_F_NO_ALWAYS) != 0;
    int i = 0;
    for (; text[i] && text[i] != ' ' && i < (int)sizeof n.peer - 1; i++) n.peer[i] = text[i];
    n.peer[i] = 0;
    const char *proto = text[i] == ' ' ? text + i + 1 : "";
    k_strlcpy(n.title, "Remote desktop request", sizeof n.title);
    snprintf(n.sub, sizeof n.sub, "%s wants to see and use this screen. %s, password accepted.",
             n.peer, proto[0] ? proto : "Remote desktop");
    k_strlcpy(n.icon, "tray-remote", sizeof n.icon);
    k_strlcpy(n.app, "Remote Desktop", sizeof n.app);
    n.urgency = WIN_NOTIFY_URGENCY_CRITICAL;   // a question with a deadline
    n.transient = 1;
    if (!push(&n)) answer(&n, WIN_REMOTE_DENY, 0);
    ulogf("wm: remote request from %s (%s)\n", n.peer, proto);
}

// --- a live session (WIN_NOTICE_LIVE) ------------------------------------

static void open_installer(void) {
    wm_spawn("/bin/wm/system/installer", 0, 0, 0);
}

// ONLY THE INSTALLER MAY SAY IT: the card's button starts a program that
// erases disks, so a card claiming to be it is held to its spawn path, as
// a remote request is.
static void tell_live(int pid) {
    if (!wm_pid_exec_is(pid, "/bin/wm/system/installer")) {
        wm_logf("notice: live-session notice from pid %d refused -- not the installer\n", pid);
        return;
    }
    // It stays until closed or used: it arrives at boot, before anybody
    // is looking, and a 12-second card would be gone unread (critical).
    // An installer window, however it was opened, ends it -- the card
    // would sit over the window's own buttons.
    struct notice c;
    k_memset(&c, 0, sizeof c);
    c.kind = KIND_ACTION;
    k_strlcpy(c.title, "This is a live session", sizeof c.title);
    k_strlcpy(c.sub, "Files and settings are lost when the computer is switched off.", sizeof c.sub);
    k_strlcpy(c.icon, "installer", sizeof c.icon);
    k_strlcpy(c.action, "Install SaunaOS", sizeof c.action);
    c.act = open_installer;
    c.live = 1;
    k_strlcpy(c.app, "Installer", sizeof c.app);
    c.urgency = WIN_NOTIFY_URGENCY_CRITICAL;
    c.transient = 1;
    push(&c);
    ulogf("wm: live-session notice\n");
}

// Is the asker still waiting? Its session is in the kernel's list for as
// long as it lives (QUERY_REMOTESESS) -- a viewer that hung up takes its
// question with it.
static int asker_alive(int pid) {
    struct query_remotesess q;
    for (int i = 0; sys_query_record(QUERY_REMOTESESS, i, &q, sizeof q) > 0; i++)
        if ((int)q.pid == pid) return 1;
    return 0;
}

void crash_notice_piece(int pid, int a, int kind, unsigned flags, const char *text) {
    int idx = a & 0xff, pieces = (a >> 8) & 0xff;
    if (pieces < 1 || pieces > WIN_NOTICE_PIECES_MAX || idx >= pieces) return;
    int slot = -1;
    for (int i = 0; i < ASSEMBLIES; i++) if (g_asm[i].pid == pid) slot = i;
    if (slot < 0) for (int i = 0; i < ASSEMBLIES; i++) if (!g_asm[i].pid) { slot = i; break; }
    if (slot < 0) return;     // four senders mid-path already: refused, not stolen
    if (idx == 0) { g_asm[slot].pid = pid; g_asm[slot].have = 0; g_asm[slot].buf[0] = 0; }
    if (g_asm[slot].pid != pid || g_asm[slot].have != idx) { g_asm[slot].pid = 0; return; }
    k_strlcpy(g_asm[slot].buf + idx * (WIN_TITLE_LEN - 1), text,
              sizeof g_asm[slot].buf - (unsigned)(idx * (WIN_TITLE_LEN - 1)));
    g_asm[slot].have = idx + 1;
    if (g_asm[slot].have == pieces) {
        g_asm[slot].pid = 0;
        if (kind == WIN_NOTICE_REMOTE)    tell_remote(pid, flags, g_asm[slot].buf);
        else if (kind == WIN_NOTICE_LIVE) tell_live(pid);
        else                              tell_file(kind, flags, g_asm[slot].buf);
    }
}

void crash_notice_init(void) {
    struct query_crash c, last;
    int have = 0;
    uint64_t desk[2] = { 0, 0 };   // when a desktop last crashed, and the time before
    // g_seen covers every record, quiet ones too; the "desktop restarted"
    // question is asked of the newest crash a person would have seen.
    for (int i = 0; sys_query_record(QUERY_CRASH, i, &c, sizeof c) > 0; i++) {
        if (c.seq > g_seen) g_seen = c.seq;
        if (k_strcmp(basename_of(c.program), "toywm") == 0) {
            if (c.uptime_ns > desk[0]) { desk[1] = desk[0]; desk[0] = c.uptime_ns; }
            else if (c.uptime_ns > desk[1]) desk[1] = c.uptime_ns;
        }
        if (!(c.flags & QUERY_CRASH_QUIET)) { last = c; have = 1; }
    }
    if (!have) return;
    // WE ARE THE RESTARTED DESKTOP when the newest crash is a toywm's and
    // recent -- init brings it back within a second or two.
    uint64_t now = sys_monotonic_ns();
    if (k_strcmp(basename_of(last.program), "toywm") != 0 || now - last.uptime_ns > RECENT_NS) return;
    struct notice n;
    k_memset(&n, 0, sizeof n);
    k_strlcpy(n.title, "The desktop restarted after a problem", sizeof n.title);
    char why[64];
    cause(last.fault, why, sizeof why);
    // Apps do not come back to a desktop that crashed twice in a minute
    // (ui/uapp_reattach.c), which is RECENT_NS too.
    int twice = desk[1] && desk[0] - desk[1] < RECENT_NS;
    snprintf(n.sub, sizeof n.sub, twice ? "%s It happened twice, so open apps were closed."
                                        : "%s Your apps are still open.", why);
    k_strlcpy(n.icon, "crashreports", sizeof n.icon);
    k_strlcpy(n.report, last.report, sizeof n.report);
    k_strlcpy(n.app, "Crash Reports", sizeof n.app);
    n.urgency = WIN_NOTIFY_URGENCY_NORMAL;
    push(&n);
}

static uint64_t g_last_poll;

// THE TOASTS STEP ASIDE FOR AN OPEN TRAY CARD, which docks where they
// stack: not drawn, not hit, and their time held, so none runs out
// unseen -- unless one is a question that must be answered (a remote
// desktop request, the windows a close could not close).
static int covered(void) {
    if (!wm_overlay_tray_card_open()) return 0;
    for (int i = 0; i < g_count; i++)
        if (g_n[i].kind == KIND_REMOTE || g_n[i].kind == KIND_STAYED) return 0;
    return 1;
}
static int g_was_covered;
int crash_notice_covered(void) { return g_count && covered(); }

int crash_notice_wait_ms(void) {
    for (int i = 0; i < g_count; i++)
        if (g_n[i].until != UINT64_MAX) return 100;   // a card to run out, covered or not
    return -1;
}

void crash_notice_poll(void) {
    uint64_t now = sys_monotonic_ns();
    // HOVERING HOLDS THE CLOCK: a card under the pointer keeps the time
    // it had left, as KDE's and Windows' do -- its line does not move.
    uint64_t dt = g_last_poll && now > g_last_poll ? now - g_last_poll : 0;
    g_last_poll = now;
    if (g_hover_card >= 0 && g_hover_card < g_count && g_n[g_hover_card].until != UINT64_MAX &&
        g_n[g_hover_card].kind != KIND_REMOTE) {
        g_n[g_hover_card].until += dt;
        g_n[g_hover_card].shown_at += dt;
    }
    int cov = covered();
    if (cov != g_was_covered) {
        // STEPPED ASIDE OR BACK: the surfaces hidden or shown, and the time
        // left published again, which the shell counts down from.
        g_was_covered = cov;
        g_hover_card = -1;
        g_hover = -1;
        crash_notice_damage();
        crash_notice_restack();
    }
    for (int i = 0; cov && i < g_count; i++)
        if (g_n[i].until != UINT64_MAX) { g_n[i].until += dt; g_n[i].shown_at += dt; }
    for (int i = g_count - 1; i >= 0; i--) {
        if (g_n[i].kind == KIND_REMOTE) {
            // NOT KEPT BY HOVERING, unlike the others: the asker's own
            // wait ends a little after this, and the answer must be ours.
            if (now >= g_n[i].until) { answer(&g_n[i], WIN_REMOTE_DENY, 0); drop(i); }
            else if (now >= g_next_poll && !asker_alive(g_n[i].pid)) drop(i);
            continue;
        }
        if ((now >= g_n[i].until && g_hover_card != i) ||
            (g_n[i].kind == KIND_STAYED && !stayed_open(&g_n[i])) ||   // saved and closed meanwhile
            (g_n[i].live && installer_open())) {
            unanswered(&g_n[i]);
            drop(i);
        }
    }
    if (now < g_next_poll) return;
    g_next_poll = now + POLL_NS;
    struct query_crash c;
    for (int i = 0; sys_query_record(QUERY_CRASH, i, &c, sizeof c) > 0; i++) {
        if (c.seq <= g_seen) continue;
        g_seen = c.seq;
        if (!(c.flags & QUERY_CRASH_QUIET)) tell(&c);   // a test's planned crash
    }
}

// --- what the shell draws ---------------------------------------------------

int crash_notice_sub_fits(const char *sub) { return utoast_sub_fits(sub); }

static const char *remote_label(int b) {
    return b == BTN_DENY ? "Deny" : b == BTN_VIEW ? "View only" : "Allow";
}

static const char *stayed_label(int b) { return b == BTN_SHOW ? "Show it" : "Force Quit"; }

static const char *shot_label(int b) {
    return b == BTN_A ? "Open" : b == BTN_B ? "Copy" : b == BTN_C ? "Folder" : "Save as...";
}

// Button b (BTN_A..BTN_D) of card n: its words and its look; NULL for none.
static const char *label_of(const struct notice *n, int b, unsigned *style) {
    *style = 0;
    switch (n->kind) {
    case KIND_REMOTE:
        if (b == BTN_ALWAYS) {
            if (n->no_always) return 0;
            *style = NOTIFY_TOAST_BOX | (n->always ? NOTIFY_TOAST_ON : 0);
            return "Always allow";
        }
        if (b == BTN_ALLOW) *style = NOTIFY_TOAST_PRIMARY;
        return remote_label(b);
    case KIND_SHOT:
        if (b == BTN_A) *style = NOTIFY_TOAST_PRIMARY;
        return shot_label(b);
    case KIND_STAYED:
        if (b > BTN_FORCE) return 0;
        if (b == BTN_FORCE) *style = NOTIFY_TOAST_DANGER;
        return stayed_label(b);
    case KIND_ACTION:
        *style = NOTIFY_TOAST_PRIMARY;
        return b == BTN_A && n->action[0] ? n->action : 0;
    case KIND_APP:
        if (b == BTN_A) *style = NOTIFY_TOAST_PRIMARY;
        return b - BTN_A < n->nact ? n->act_label[b - BTN_A] : 0;
    default:   // a crash: Details with a report, Reopen for a desktop app
        if (b == BTN_DETAILS) return n->report[0] ? "Details" : 0;
        *style = NOTIFY_TOAST_PRIMARY;
        return b == BTN_REOPEN && n->reopen[0] ? "Reopen" : 0;
    }
}

int crash_notice_fill_view(struct notify_view_toast *out, int max) {
    int64_t now = (int64_t)sys_monotonic_ns();
    int cov = covered(), k = 0;
    for (int i = 0; i < g_count && k < max; i++, k++) {
        const struct notice *n = &g_n[i];
        struct notify_view_toast *t = &out[k];
        k_memset(t, 0, sizeof *t);
        t->id = n->id;
        if (n->kind == KIND_SHOT) t->flags |= NOTIFY_TOAST_PICTURE;
        if (n->kind == KIND_REMOTE) t->flags |= NOTIFY_TOAST_COUNTDOWN;
        else if (n->until != UINT64_MAX && n->until > n->shown_at) t->flags |= NOTIFY_TOAST_TIMED;
        if (n->kind != KIND_REMOTE && (cov || g_hover_card == i)) t->flags |= NOTIFY_TOAST_HELD;
        t->hot = g_hover >= 0 && g_hover / BTNS == i ? g_hover % BTNS : -1;
        t->thumb_w = n->thumb_w;
        t->thumb_h = n->thumb_h;
        t->shown_at = (int64_t)n->shown_at;
        t->at_ns = now;
        if (n->until != UINT64_MAX) {
            t->left_ns = (int64_t)n->until > now ? (int64_t)n->until - now : 0;
            t->all_ns = (int64_t)(n->until - n->shown_at);
        }
        k_strlcpy(t->icon, n->icon, sizeof t->icon);
        k_strlcpy(t->title, n->title, sizeof t->title);
        k_strlcpy(t->body, n->sub, sizeof t->body);
        for (int b = BTN_A; b <= BTN_D; b++) {
            unsigned style;
            const char *l = label_of(n, b, &style);
            if (!l) continue;
            if (style & NOTIFY_TOAST_BOX) snprintf(t->button[b - BTN_A], sizeof t->button[0], "%s %s", l, n->peer);
            else k_strlcpy(t->button[b - BTN_A], l, sizeof t->button[0]);
            t->style[b - BTN_A] = (uint8_t)style;
        }
        if (n->kind == KIND_SHOT) k_strlcpy(t->path, n->path, sizeof t->path);
    }
    return k;
}

// --- geometry: the shell's, as it sent it with each frame ----------------------

static void card_rect(int i, int *x, int *y, int *w, int *h) {
    if (!wm_toasts_rect(g_n[i].id, x, y, w, h)) *x = *y = *w = *h = 0;
}

static int button_rect(int i, int b, int *x, int *y, int *w, int *h) {
    int r[4];
    if (!wm_toasts_button(g_n[i].id, b, r)) return 0;
    *x = r[0]; *y = r[1]; *w = r[2]; *h = r[3];
    return 1;
}

int crash_notice_rect(int *x, int *y, int *w, int *h) { return g_count && wm_toasts_union(x, y, w, h); }

const char *crash_notice_button(int b, int r[4]) {
    if (!g_count || b < BTN_A || b > BTN_D) return 0;
    unsigned style;
    const char *l = label_of(&g_n[0], b, &style);
    if (!l || !button_rect(0, b, &r[0], &r[1], &r[2], &r[3])) return 0;
    return l;
}

int crash_notice_close_rect(int r[4]) {
    return g_count && button_rect(0, BTN_CLOSE, &r[0], &r[1], &r[2], &r[3]);
}

const char *crash_notice_path(void) { return g_count && g_n[0].kind == KIND_SHOT ? g_n[0].path : 0; }
const char *crash_notice_sub(void)  { return g_count ? g_n[0].sub : 0; }

void crash_notice_drawn(uint32_t id) {
    int i = crash_notice_index(id);
    if (i >= 0) g_n[i].drawn = 1;
}

// NOT BEFORE ITS FIRST FRAME: its rects are the shell's, and a test that saw
// the title would read them as zeros.
const char *crash_notice_describe(int details[4], int reopen[4]) {
    if (!g_count || !g_n[0].drawn) return 0;
    if (g_n[0].kind != KIND_CRASH) {   // only a crash has Details and Reopen
        for (int i = 0; i < 4; i++) details[i] = reopen[i] = 0;
        return g_n[0].title;
    }
    for (int b = 0; b < 2; b++) {
        int *r = b ? reopen : details;
        if (!button_rect(0, b ? BTN_REOPEN : BTN_DETAILS, &r[0], &r[1], &r[2], &r[3]))
            r[0] = r[1] = r[2] = r[3] = 0;
    }
    return g_n[0].title;
}

// EVERY CHANGE IS PUBLISHED, and the shell told: there is nothing of the
// compositor's own to repaint.
void crash_notice_damage(void) { wm_notify_toasts_changed(); }

void crash_notice_shell_ready(void) {
    crash_notice_damage();
    crash_notice_restack();
}

// --- input -----------------------------------------------------------------

#define CARD_TOKEN 1000   // + card index: on a card, not on a button

static int token_at(int mx, int my) {
    if (covered()) return -1;
    for (int i = 0; i < g_count; i++)
        for (int b = 0; b < BTNS; b++) {
            int x, y, w, h;
            if (button_rect(i, b, &x, &y, &w, &h) && uui_hit(x, y, w, h, mx, my)) return i * BTNS + b;
        }
    for (int i = 0; i < g_count; i++) {
        int x, y, w, h;
        card_rect(i, &x, &y, &w, &h);
        if (uui_hit(x, y, w, h, mx, my)) return CARD_TOKEN + i;
    }
    return -1;
}

int crash_notice_contains(int mx, int my) { return token_at(mx, my) >= 0; }

int crash_notice_hover_at(int mx, int my) {
    int t = token_at(mx, my);
    int hover = t >= 0 && t < CARD_TOKEN ? t : -1;
    int card = t < 0 ? -1 : t >= CARD_TOKEN ? t - CARD_TOKEN : t / BTNS;
    if (hover != g_hover || card != g_hover_card) {
        g_hover = hover;
        g_hover_card = card;
        crash_notice_damage();   // the shell lights the button, and holds the line
    }
    return t + 1;   // the core compares it, and 0 means "nothing"
}

int crash_notice_handle_click(int mx, int my) {
    int t = token_at(mx, my);
    if (t < 0) return 0;
    if (t >= CARD_TOKEN) {
        // A CLIENT'S CARD IS ITSELF A TARGET -- freedesktop's "default"
        // action, Windows' click on a toast. Anything else swallows it.
        int i = t - CARD_TOKEN;
        if (g_n[i].kind == KIND_APP) {
            wm_notify_answer(g_n[i].pid, g_n[i].cid, WIN_NOTIFY_CLICKED);
            wm_notify_forget(g_n[i].hist);
            drop(i);
        }
        return 1;
    }
    int i = t / BTNS, b = t % BTNS;
    // ANSWERED OR DISMISSED, its history row goes too -- a toast acted on
    // in Windows leaves its notification center. A timed-out one stays.
    if (!(g_n[i].kind == KIND_REMOTE && b == BTN_ALWAYS)) wm_notify_forget(g_n[i].hist);
    if (g_n[i].kind == KIND_APP) {
        int pid = g_n[i].pid;
        uint32_t cid = g_n[i].cid;
        drop(i);
        wm_notify_answer(pid, cid, b == BTN_CLOSE ? WIN_NOTIFY_CLOSED : b - BTN_A);
        return 1;
    }
    if (g_n[i].kind == KIND_REMOTE) {
        if (b == BTN_ALWAYS) {   // a toggle: the question stays up
            g_n[i].always = !g_n[i].always;
            crash_notice_damage();
            return 1;
        }
        struct notice q = g_n[i];
        drop(i);
        answer(&q, b == BTN_ALLOW ? WIN_REMOTE_ALLOW : b == BTN_VIEW ? WIN_REMOTE_VIEW
                   : WIN_REMOTE_DENY, q.always);
        return 1;
    }
    struct notice n = g_n[i];
    g_n[i].seq = 0;   // the window list moves to the copy, freed below
    drop(i);
    if (n.kind == KIND_ACTION) {
        if (b == BTN_A && n.act) n.act();
        return 1;
    }
    if (n.kind == KIND_SHOT) {
        if (b == BTN_A) {
            int pid = uopen_spawn(n.path);
            if (pid > 0) wm_track_launched(pid);
        } else if (b == BTN_B) {
            // THE FILE, as the File Manager's Copy puts one: this
            // clipboard holds files or text, not pixels (media/uclip.h).
            uclip_begin(0, UCLIP_COPY);
            if (uclip_add(0, n.path)) uclip_commit(0);
        } else if (b == BTN_C) {
            // Handed the FILE, the File Manager opens its folder with it
            // selected (docs/conventions/INDEX.md).
            wm_spawn("/bin/wm/apps/files", n.path, 0, 0);
        } else if (b == BTN_D) {
            // The compositor cannot hold a chooser: Screenshot opens one
            // over a preview of the file and writes the copy.
            char args[PATH_MAX_NOTICE + 16];
            snprintf(args, sizeof args, "--save-as %s", n.path);
            wm_spawn("/bin/wm/apps/screenshot", args, 0, 0);
        }
        return 1;
    }
    if (n.kind == KIND_STAYED) {
        if (b == BTN_SHOW) {
            for (int k = 0; k < n.nwin; k++) {
                int w = wm_window_by_seq(n.seq[k]);
                if (w < 0) continue;
                wm_bring_forward(w);   // its question with it
                break;
            }
        } else if (b == BTN_FORCE) {
            // SIGKILL, as Task Manager's Force Quit: the client's exit
            // takes its windows down through the ordinary path.
            for (int k = 0; k < n.nwin; k++) {
                int w = wm_window_by_seq(n.seq[k]);
                if (w < 0) continue;
                if (windows[w]->client_pid > 0) {
                    wm_logf("closeall: force-quitting pid %d\n", windows[w]->client_pid);
                    wm_priv_kill(windows[w]->client_pid, SIGKILL);   // an elevated one's too
                } else {
                    close_window(w);
                }
            }
        }
        free(n.seq);
        return 1;
    }
    if (b == BTN_DETAILS && n.report[0]) {
        char args[QUERY_CRASH_REPORT_MAX + 16];
        snprintf(args, sizeof args, "--report %s", n.report);
        wm_spawn("/bin/wm/apps/crashreports", args, 0, 0);
    } else if (b == BTN_REOPEN && n.reopen[0]) {
        open_app(wm_entry_of_key(n.reopen));   // its whole Exec= line; nothing if the entry went meanwhile
    }
    return 1;
}
