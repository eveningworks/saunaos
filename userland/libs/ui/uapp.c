// See ui/uapp.h for what this is and why.
#include "ui/uapp_internal.h"
#include "ui/uui_scrollbar.h"   // the thumbs a whole frame drew, for a test
#include "base/udiag.h"
#include "base/udatadir.h"
#include "base/ufile.h"
#include "base/uutf8.h"   // a title cut between characters
#include "base/uopen.h"   // uapp_open_url()
#include "base/uactivation.h"
#include "rt/ulock.h"
#include "base/ugrow.h"
#include "base/uworker.h"   // uworker_pending(): a job in flight is not idle
#include "base/urace.h"     // a worker's post held back, for tests
#include "keyboard.h"       // KEY_MOD_*: the paste key WIN_EV_PASTE stands for
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>   // uapp_thread_start()'s hand-off

// One process, one TOPLEVEL -- plus its popups, which are surfaces of
// the same app (g_surf[] above) rather than apps of their own. A single
// static instance rather than a heap allocation: there is no allocator
// in libsys, and one toplevel per process makes the multi-instance
// machinery the kernel-space apps need unnecessary here. The handle is
// opaque precisely so a future uapp_window_create() can appear without
// this API changing shape.
struct uapp g_app;

// The leased buffer as a surface: as many pixels wide as the PITCH
// holds, clipped to the window, so a padded stride draws right without
// the surface type learning about padding.
static struct ugfx_surface lease_surface(struct uapp *a) {
    void *px = (void *)(uintptr_t)(WIN_FB_VADDR + (uint64_t)a->lease_back * WIN_FB_BUFFER_STRIDE);
    struct ugfx_surface s = ugfx_surface_for_pixels(px, (int)(a->lease_pitch / 4), a->h);
    ugfx_set_clip_rect(&s, 0, 0, a->w, a->h);
    return s;
}

// --- TWP plumbing, in one place instead of once per client ------------

int wmchan_send(uint32_t type, uint32_t window,
                       int aa, int bb, int cc, const char *text);
int wmchan_call(uint32_t type, uint32_t window, int aa, int bb, int cc,
                       const char *text, int fail);
// `text` and `dmg` share the message's one payload field: pass AT MOST
// ONE. Both callers do; a string would win.
int wmchan_send_damage(uint32_t type, uint32_t window, int aa, int bb, int cc,
                              const char *text, const struct win_damage *dmg);

static void present(struct uapp *a) {
    TOPLEVEL->w = a->w;
    TOPLEVEL->h = a->h;
    if (a->lease_on) {
        // The display's buffer: publish the whole screen and take the
        // next back the kernel names (three buffers, a mailbox flip --
        // see win_surface.c). The shm buffers stay as they were for the
        // day the lease ends.
        struct win_request_msg pr;
        for (unsigned i = 0; i < sizeof pr; i++) ((uint8_t *)&pr)[i] = 0;
        pr.type = WIN_REQ_FB_PRESENT;
        pr.a = 0; pr.b = 0; pr.c = a->w; pr.d = a->h;
        if (sys_win_request(&pr) == 0) {
            if ((int)pr.window < a->lease_count) a->lease_back = (int)pr.window;
            a->surface = lease_surface(a);
        }
    } else {
        // NOT SENT (a full ring), SO STILL OWED, WHOLE: a partial frame after it
        // is painted over the last one that was.
        if (!surf_present(TOPLEVEL)) a->top.dirty = 1;
    }
    a->shown = 1;
    present_popups(a->top.slot);
}

// Draw + present, but only if something actually asked. This is the
// coalescing uapp_redraw() promises: a burst of events costs one round
// trip, not one per event.
static void flush(struct uapp *a) {
    if ((!a->top.dirty && !a->top.part) || !a->has_top) return;
    if (a->hold_until_ms) {
        if (sys_monotonic_ns() / 1000000ULL < a->hold_until_ms) return;
        a->hold_until_ms = 0;
    }
    // NO FREE BUFFER, NO FRAME: it stays dirty and is drawn when the
    // compositor hands one back (WIN_EV_BUF_RELEASE wakes the loop).
    if (!a->lease_on) {
        struct ugfx_surface *sf = surf_back(TOPLEVEL);
        if (!sf) return;
        a->surface = *sf;
    }
    // PARTIAL: the frame on screen, then only the rect -- unless a whole
    // frame is owed, the display is leased, or there is no frame to copy.
    struct ugfx_clip r;
    int part = top_part_begin(&a->top, TOPLEVEL, !a->lease_on && a->shown, &r);
    unsigned long long t0 = sys_monotonic_ns();
    unsigned long long px = (unsigned long long)(r.x1 - r.x0) * (unsigned)(r.y1 - r.y0);
    if (part) {
        ugfx_set_clip_rect(&a->surface, r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0);
        uui_router_paint_rect(r.x0, r.y0, r.x1, r.y1);
    }
    // Where the thumbs are, from a WHOLE frame only: a partial one draws
    // the bars inside its rect and none of the rest.
    int rec = !part && layout_log_enabled();
    if (rec) uui_scrollbar_record_begin(a->surface.pixels);
    uapp_cmd_bounds(a);   // the window's size, before anything opens a popup in it
    top_paint(&a->top, &a->surface, a->desc->layout, a, 0, UTHEME_PANEL_BG);
    if (rec) thumbs_log();
    if (part) {
        uui_router_paint_rect(0, 0, 0, 0);
        ugfx_clear_clip_rect(&a->surface);
    }
    // The layout block this frame produced, emitted only if it differs
    // from the last -- see uapp_log_layout(). Here rather than in the
    // apps because only the toolkit knows when a frame has ended.
    layout_log_flush(0);
    wmap_sync(a);
    present(a);
    paint_stat_add(sys_monotonic_ns() - t0, px, part);
}

// --- public: state ----------------------------------------------------

void uapp_redraw(struct uapp *a) { a->top.dirty = 1; }

void uapp_redraw_rect(struct uapp *a, int x, int y, int w, int h) { top_redraw_rect(&a->top, x, y, w, h); }

// --- posts: the one thing a worker thread may do -----------------------
//
// A private queue in this process, NOT the compositor's inbox: that ring
// has one writer, the compositor, and a second one would race it. The
// worker appends under a spinlock and kicks the loop's wait word;
// the loop drains this before the inbox. Bounded because a worker
// that posts faster than the loop drains is the bug, not the queue.
#define UAPP_POST_MAX 32
static struct { int a0, a1; } g_posts[UAPP_POST_MAX];
static unsigned g_post_head, g_post_tail;   // free-running, like uchan's
static volatile int g_post_lock;
static void loop_kick(void);

static void post_lock(void)   { ulock_take(&g_post_lock); }
static void post_unlock(void) { ulock_drop(&g_post_lock); }

static int post_take(int *a0, int *a1) {
    post_lock();
    int have = g_post_head != g_post_tail;
    if (have) {
        *a0 = g_posts[g_post_tail % UAPP_POST_MAX].a0;
        *a1 = g_posts[g_post_tail % UAPP_POST_MAX].a1;
        g_post_tail++;
    }
    post_unlock();
    return have;
}

// uapp_work_begin()'s count, and whether a test's sync may be answered.
static int g_work;

void uapp_work_begin(struct uapp *a) {
    (void)a;
    __atomic_add_fetch(&g_work, 1, __ATOMIC_SEQ_CST);
}

void uapp_work_end(struct uapp *a) {
    (void)a;
    // The loop re-asks at its next pass, so the last end wakes it.
    if (__atomic_sub_fetch(&g_work, 1, __ATOMIC_SEQ_CST) <= 0) loop_kick();
}

static int (*g_idle_fn)(void *);
static void *g_idle_arg;

void uapp_set_idle_check(struct uapp *a, int (*fn)(void *arg), void *arg) {
    (void)a;
    g_idle_arg = arg;
    g_idle_fn = fn;
}

void uapp_kick(struct uapp *a) {
    (void)a;
    loop_kick();
}

struct work_thread { struct uapp *a; void *(*fn)(void *); void *arg; };

static void *work_thread_main(void *p) {
    struct work_thread t = *(struct work_thread *)p;
    free(p);
    void *r = t.fn(t.arg);
    uapp_work_end(t.a);
    return r;
}

// uapp_run_then()'s finished calls, waiting for the main thread. A list
// under the post lock; the post that follows each wakes the loop.
#define RUN_THEN_POST (-0x7fff0001)   // a0 of the toolkit's own post
struct run_then {
    struct run_then *next;
    struct uapp *a;
    int (*work)(void *);
    void (*done)(struct uapp *, int, int, void *);
    void *arg;
    int rc, err;
};
static struct run_then *g_run_done;

static void *run_then_main(void *p) {
    struct run_then *r = p;
    errno = 0;
    r->rc = r->work(r->arg);
    r->err = errno;
    post_lock();
    r->next = g_run_done;
    g_run_done = r;
    post_unlock();
    uapp_post(r->a, RUN_THEN_POST, 0);
    return 0;
}

int uapp_run_then(struct uapp *a, int (*work)(void *arg), void *arg,
                  void (*done)(struct uapp *a, int rc, int err, void *arg)) {
    struct run_then *r = calloc(1, sizeof *r);
    if (!r) return ENOMEM;
    r->a = a; r->work = work; r->done = done; r->arg = arg;
    int rc = uapp_thread_start(a, 0, run_then_main, r);
    if (rc) free(r);
    return rc;
}

static void run_then_drain(void) {
    post_lock();
    struct run_then *r = g_run_done;
    g_run_done = 0;
    post_unlock();
    while (r) {
        struct run_then *n = r->next;
        if (r->done) r->done(r->a, r->rc, r->err, r->arg);
        free(r);
        r = n;
    }
}

int uapp_thread_start(struct uapp *a, pthread_t *out, void *(*fn)(void *), void *arg) {
    struct work_thread *t = malloc(sizeof *t);
    if (!t) return ENOMEM;
    *t = (struct work_thread){ a, fn, arg };
    pthread_t th;
    pthread_attr_t at;
    pthread_attr_init(&at);
    if (!out) pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    uapp_work_begin(a);
    int rc = pthread_create(out ? out : &th, &at, work_thread_main, t);
    pthread_attr_destroy(&at);
    if (rc != 0) {
        free(t);
        uapp_work_end(a);
    }
    return rc;
}

static int idle(void) {
    post_lock();
    int posts = g_post_head != g_post_tail;
    post_unlock();
    // An animation that asked for another frame (uui_anim.h) is a frame
    // still to come: a click mid-glide lands on a row still moving.
    return !posts && __atomic_load_n(&g_work, __ATOMIC_SEQ_CST) <= 0 && !uworker_pending() &&
           !uui_anim_pending() && (!g_idle_fn || g_idle_fn(g_idle_arg));
}

// The thread uapp_run() runs on: a post from any OTHER thread is a
// worker's result, which the race amplifier holds back (base/urace.h).
static int g_main_tid;

int uapp_post(struct uapp *a, int a0, int a1) {
    (void)a;
    if (g_main_tid && sys_gettid() != g_main_tid) urace_delay();
    post_lock();
    int room = g_post_head - g_post_tail < UAPP_POST_MAX;
    if (room) {
        g_posts[g_post_head % UAPP_POST_MAX].a0 = a0;
        g_posts[g_post_head % UAPP_POST_MAX].a1 = a1;
        g_post_head++;
    }
    post_unlock();
    if (room) loop_kick();
    return room;
}


void uapp_flush(struct uapp *a) { flush(a); }

void uapp_quit(struct uapp *a, int status) {
    a->running = 0;
    a->status = status;
}

void *uapp_state(struct uapp *a) { return a->desc->state; }
int uapp_focused(const struct uapp *a) { return a->focused; }
int uapp_suspended(const struct uapp *a) { return a->suspended; }
int uapp_width(const struct uapp *a) { return a->w; }
int uapp_height(const struct uapp *a) { return a->h; }

// THE SCREEN BOUNDS A BUFFER, not a constant: one bigger than the
// screen is memory nobody can see (xdg-shell's configure_bounds), and
// WIN_CLIENT_MAX_W/H is only the ceiling when the screen cannot be
// asked. Asked FRESH every time, never cached: the WM resizes a
// maximized window BEFORE it forwards WIN_EV_SCREEN, so a cached size
// would still be the old screen's when the bigger resize arrives.
void clamp_to_screen(int *w, int *h) {
    int mw = WIN_CLIENT_MAX_W, mh = WIN_CLIENT_MAX_H;
    struct query_display d;
    if (sys_query_record(QUERY_DISPLAY, 0, &d, sizeof d) >= (int)sizeof d &&
        d.width > 0 && d.height > 0) {
        // The desktop's own size where a game's mode is on screen for now.
        int sw = (int)(d.own_width > d.width ? d.own_width : d.width);
        int sh = (int)(d.own_height > d.height ? d.own_height : d.height);
        if (sw < mw) mw = sw;
        if (sh < mh) mh = sh;
    }
    if (*w > mw) *w = mw;
    if (*h > mh) *h = mh;
}

// **A RESIZE SENDS NOTHING.** It rebuilds the buffer the client is about
// to draw into and re-lays the page out; the new size reaches the
// compositor on the next PRESENT, drawn at it. WIN_REQ_RESIZE existed
// to keep the server's second copy of each buffer's size in step, and
// there is no second copy.
//
// Only the BACK buffer: the front is still showing the last finished
// frame at the old size, and replacing it would be the window of black
// this whole handshake exists to avoid (abi/win_proto.h's
// configure/ack).
//
// **THE CLIENT CLAMPS ITS OWN SIZE NOW.** The kernel refused an
// oversized window because it was allocating the memory; the memory is
// this process's, so the bound is checked where the allocation is.
int uapp_resize(struct uapp *a, int w, int h) {
    if (w <= 0 || h <= 0) return 0;
    clamp_to_screen(&w, &h);

    // The buffer being drawn into, if this frame has one; otherwise the
    // next frame's surf_back() sizes whichever comes back.
    int back = TOPLEVEL->back;
    if (back >= 0 && !buf_make(TOPLEVEL, back, w, h)) return 0;

    a->w = w;
    a->h = h;
    TOPLEVEL->w = w;
    TOPLEVEL->h = h;
    if (back >= 0) TOPLEVEL->surface = ugfx_surface_for_pixels(TOPLEVEL->px[back], w, h);
    a->surface = a->lease_on ? lease_surface(a) : TOPLEVEL->surface;
    if (a->desc->layout) uui_layout_run(a->desc->layout, 0, 0, a->w, a->h);
    return 1;
}


// THE COMPOSITOR'S CHANNEL, opened once and kept. Lazily, because a
// client that never sets a title should not publish a ring, and because
// the compositor may not have its beacon up when an app starts.
struct uchan_client g_wmchan;
static int g_wmchan_state;   // 0 untried, 1 open, -1 no compositor channel

static void loop_kick(void) { uchan_client_kick(&g_wmchan); }

// How long a round trip waits. Generous because the cost of being wrong
// is one-sided in both places: giving up early opens a duplicate window
// or an app with none, where waiting only delays a startup. Nothing but
// a wedged compositor spends it.

int wmchan(void) {
    if (g_wmchan_state) return g_wmchan_state > 0;
    g_wmchan_state = uchan_client_open(&g_wmchan, WMCHAN_SERVICE) == 0 ? 1 : -1;
    // FIRST on the ring, so it is spent before the window it is for.
    if (g_wmchan_state > 0) uactivation_redeem(&g_wmchan);
    // ITS WINDOWS SURVIVE THE DESKTOP, so a desktop that restarts need not
    // ask this program to close (toywm's wm_keep_returns()).
    if (g_wmchan_state > 0) ((struct wmchan_keep *)uchan_client_keep(&g_wmchan))->returns = 1;
    return g_wmchan_state > 0;
}

// WHO TO GRANT A WINDOW BUFFER TO. The beacon this channel is already
// opened through carries the server's pid, so a client needs no new way
// to learn it -- and a compositor with no beacon is one that could not
// be sent a title either.
int comp_pid(void) {
    return wmchan() ? g_wmchan.beacon->server_pid : 0;
}

int uapp_has_desktop(void) { return comp_pid() > 0; }

// Sends one request over the channel. Returns 1 if it went, 0 if there
// is no compositor channel or its ring is full.
// The payload rides the text union: a string, or a present's damage.

int wmchan_send_damage(uint32_t type, uint32_t window, int aa, int bb, int cc,
                              const char *text, const struct win_damage *dmg) {
    if (!wmchan()) return 0;
    struct wmchan_msg m;
    memset(&m, 0, sizeof m);
    m.type = type;
    m.window = window;
    m.a = aa; m.b = bb; m.c = cc;
    if (text) {
        // CUT BETWEEN CHARACTERS: a title past the ABI's bound loses its
        // tail, never half of a UTF-8 sequence that would then draw as a
        // stray Latin-1 letter (base/uutf8.h).
        int n = uutf8_cut(text, (int)strlen(text), (int)sizeof m.text - 1);
        memcpy(m.text, text, (size_t)n);
        m.text[n] = '\0';
    } else if (dmg) m.damage = *dmg;
    // A FULL RING WAITS rather than drops: a window's widget map is a
    // message per named widget, and a page with more than the ring holds
    // lost the PRESENT queued behind them -- a window that opened and
    // never drew (System Settings' Remote Desktop page found it).
    return uchan_send_wait(&g_wmchan, &m, sizeof m, WMCHAN_SEND_WAIT_MS) == 0;
}

int wmchan_send(uint32_t type, uint32_t window,
                       int aa, int bb, int cc, const char *text) {
    return wmchan_send_damage(type, window, aa, bb, cc, text, 0);
}

int wmchan_send_text(uint32_t type, uint32_t window, int aa, int bb, const char *text) {
    if (!text) text = "";
    int len = (int)strlen(text);
    if (len > WIN_TEXT_MAX - 1) {
        // CUT BETWEEN CHARACTERS, past the wire's bound (abi/win_proto.h).
        len = uutf8_cut(text, len, WIN_TEXT_MAX - 1);
        ulogf("uapp: a %d-byte title or label cut to %d (WIN_TEXT_MAX)\n",
              (int)strlen(text), len);
    }
    int piece = WIN_TITLE_LEN - 1;
    if (len <= piece) {
        char one[WIN_TITLE_LEN];
        memcpy(one, text, (size_t)len);
        one[len] = '\0';
        return wmchan_send(type, window, aa, bb, 0, one);
    }
    // In pieces of raw bytes: the compositor joins them before it reads
    // a character, so a piece may end inside one.
    int n = (len + piece - 1) / piece;
    int ok = 1;
    for (int i = 0; i < n && ok; i++) {
        struct wmchan_msg m;
        memset(&m, 0, sizeof m);
        m.type = type;
        m.window = window;
        m.a = aa; m.b = bb; m.c = WIN_TEXT_PIECE(i, n);
        int k = len - i * piece < piece ? len - i * piece : piece;
        memcpy(m.text, text + i * piece, (size_t)k);
        ok = wmchan() && uchan_send_wait(&g_wmchan, &m, sizeof m, WMCHAN_SEND_WAIT_MS) == 0;
    }
    return ok;
}

int uapp_notice(struct uapp *a, int kind, unsigned flags, const char *path) {
    (void)a;
    int piece = WIN_TITLE_LEN - 1;
    int len = (int)strlen(path);
    int pieces = (len + piece - 1) / piece;
    if (pieces < 1) pieces = 1;
    if (pieces > WIN_NOTICE_PIECES_MAX) return 0;
    for (int i = 0; i < pieces; i++) {
        char part[WIN_TITLE_LEN];
        int n = len - i * piece;
        if (n > piece) n = piece;
        if (n < 0) n = 0;
        memcpy(part, path + i * piece, (size_t)n);
        part[n] = '\0';
        // THE LAST PIECE WAITS FOR ITS ANSWER: the client's ring dies
        // with it (wm_client_chan_pump()), so a tool that exits straight
        // after -- every screenshot does -- lost a notice still queued.
        if (i == pieces - 1)
            return wmchan_call(WIN_REQ_NOTICE, 0, i | (pieces << 8), kind, (int)flags, part, -1) == 0;
        if (!wmchan_send(WIN_REQ_NOTICE, 0, i | (pieces << 8), kind, (int)flags, part)) return 0;
    }
    return 1;
}

// The requests that need an answer (base/uwmchan.h). Returns the
// compositor's `a`, or `fail` when there is no channel or no reply --
// both of which the callers read as a refusal.
int wmchan_call(uint32_t type, uint32_t window, int aa, int bb, int cc,
                       const char *text, int fail) {
    return wmchan_call_ms(type, window, aa, bb, cc, text, fail, UAPP_CALL_TIMEOUT_MS);
}

int wmchan_call_ms(uint32_t type, uint32_t window, int aa, int bb, int cc,
                   const char *text, int fail, int timeout_ms) {
    if (!wmchan()) return fail;
    struct wmchan_msg m, r;
    memset(&m, 0, sizeof m);
    m.type = type;
    m.window = window;
    m.a = aa;
    m.b = bb;
    m.c = cc;
    if (text) snprintf(m.text, sizeof m.text, "%s", text);
    if (uchan_call(&g_wmchan, &m, sizeof m, &r, sizeof r, timeout_ms) < 0) return fail;
    return r.a;
}

// Set while uapp dispatches the close IT made up because the compositor
// is gone: nothing may be asked of a compositor that is not there.
static int g_close_synth;

int uapp_press_on_popup(struct uapp *a) {
    (void)a;
    return g_press_slot != 0;
}

void uapp_move_start(struct uapp *a, unsigned edges) {
    wmchan_send(WIN_REQ_MOVE_START, a->window, (int)edges, 0, 0, 0);
}

void uapp_set_cursor(struct uapp *a, int cursor) {
    if (!cursor_valid(cursor)) return;
    if (a->motion_cursor >= 0) { a->motion_cursor = cursor; return; }
    if (a->top.cursor == cursor) return;
    // Either way: a server that refuses this (one built before the
    // request existed) must not be asked again on every motion.
    a->top.cursor = cursor;
    wmchan_send(WIN_REQ_CURSOR, a->window, cursor, 0, 0, 0);
}

// **ASK THE COMPOSITOR TO STOP EATING GLOBAL SHORTCUTS.** Only a program
// that must RECEIVE them has any business calling this -- in this tree
// System Settings' shortcut capture (Super+E) and DOOM while a level is
// played (Alt+Space).
//
// It lapses on its own when this window loses the focus, so a caller
// that forgets to release it cannot leave the desktop without
// shortcuts (abi/win_proto.h). Releasing explicitly is still right:
// the capture control does it the moment it stops listening.
void uapp_inhibit_shortcuts(struct uapp *a, int on) {
    // **SLOT 0 IS A REAL WINDOW.** `a->window` is the compositor's slot
    // number and the first window gets 0, so a `!a->window` guard here
    // refused the only window most apps have -- which presented as the
    // capture control arming and the compositor carrying on eating the
    // very keys it was waiting for.
    if (!a) return;
    a->recording = on ? 1 : 0;
    wmchan_send(WIN_REQ_INHIBIT_SHORTCUTS, a->window, on ? 1 : 0, 0, 0, 0);
}

void uapp_poll_pause(struct uapp *a, int paused) { a->poll_paused = paused ? 1 : 0; }

int uapp_set_tick(struct uapp *a, unsigned ms) {
    if (!ms || !a->tick_ms) return 0;   // a UAPP_POLL app, or no on_tick
    a->tick_ms = ms;
    if (a->tick_local) {
        a->tick_due_ms = sys_monotonic_ns() / 1000000ull + ms;
        return 1;
    }
    return wmchan_send(WIN_REQ_TIMER, a->window, (int)ms, 0, 0, 0) ? 1 : 0;
}

void uapp_busy_begin(struct uapp *a) {
    // The wait cursor is work too: a test's sync waits it out.
    uapp_work_begin(a);
    a->cursor_before_busy = a->top.cursor;
    uapp_set_cursor(a, WIN_CURSOR_WAIT);
    // The shape has to be ON THE WIRE before the caller blocks, and
    // uapp_set_cursor() is a syscall, so it already is -- the compositor
    // reads its queue on its own schedule. Nothing to flush.
}

void uapp_busy_end(struct uapp *a) {
    uapp_set_cursor(a, a->cursor_before_busy);
    uapp_work_end(a);
}

void uapp_set_fullscreen(struct uapp *a, int on) {
    if (!a || !a->running) return;   // the toplevel is window 0, so no id test
    on = on ? 1 : 0;
    if (a->fullscreen == on) return;
    a->fullscreen = on;
    a->fs_asked = 1;
    if (on && !a->shown) a->hold_until_ms = sys_monotonic_ns() / 1000000ULL + 300;
    wmchan_send(WIN_REQ_FULLSCREEN, a->window, on, 0, 0, 0);
}

void uapp_set_screen_mode(struct uapp *a, int w, int h, int hz, int any) {
    if (!a || !a->running) return;
    if (a->mode_w == w && a->mode_h == h && a->mode_hz == hz && a->mode_any == any) return;
    a->mode_w = w;
    a->mode_h = h;
    a->mode_hz = hz;
    a->mode_any = any;
    wmchan_send(WIN_REQ_SCREEN_MODE, a->window, w, h, hz | (any ? WIN_SCREEN_MODE_ANY : 0), 0);
}

// The toolkit's own channel, for a library that must not open a second
// one: a process may hold only ONE ring per server, because the ring is
// named after its pid. media/ushot.h is the caller.
struct uchan_client *uapp_wmchan(void) {
    return wmchan() ? &g_wmchan : 0;
}

// SWAP THE WIDGET SET. An app with two modes -- a form, and a
// full-window canvas over it -- otherwise has to draw and hit-test the
// second one itself, because `widgets` is fixed at uapp_run() and
// emptying the LAYOUT leaves the router still drawing every item.
//
// The array is the caller's and must outlive the swap, the same
// ownership rule uapp_desc.widgets follows. A count of 0 is legal and
// means "nothing routed and nothing drawn", which is the point.
void uapp_set_widgets(struct uapp *a, struct uui_item *items, int count) {
    if (!a) return;
    uui_router_init(&a->top.router, items, count > 0 ? count : 0);
    const char *who = a->desc ? a->desc->title : 0;
    if (!ids_unique(&a->top.router, who) ||
        !buttons_heard(&a->top.router, a->desc && a->desc->on_action, who))
        a->top.router.count = 0;
    a->top.dirty = 1;
}

int uapp_fullscreen(const struct uapp *a) { return a ? a->fullscreen : 0; }
int uapp_maximized(const struct uapp *a)  { return a ? a->maximized : 0; }

void uapp_minimize(struct uapp *a) {
    if (a && a->running) wmchan_send(WIN_REQ_WINDOW_STATE, a->window, WIN_STATE_MINIMIZE, 0, 0, 0);
}

void uapp_set_pointer(struct uapp *a, int x, int y) {
    if (a && a->running) wmchan_send(WIN_REQ_SET_POINTER, a->window, x, y, 0, 0);
}

void uapp_lock_pointer(struct uapp *a, int on) {
    if (a && a->running) wmchan_send(WIN_REQ_POINTER_LOCK, a->window, on ? 1 : 0, 0, 0, 0);
}

void uapp_set_maximized(struct uapp *a, int on) {
    if (a && a->running)
        wmchan_send(WIN_REQ_WINDOW_STATE, a->window, on ? WIN_STATE_MAXIMIZE : WIN_STATE_RESTORE, 0, 0, 0);
}

void uapp_set_above(struct uapp *a, int on) {
    if (a && a->running)
        wmchan_send(WIN_REQ_WINDOW_STATE, a->window, on ? WIN_STATE_ABOVE : WIN_STATE_NOT_ABOVE, 0, 0, 0);
}
int uapp_scanout(const struct uapp *a)    { return a ? a->lease_on : 0; }

void uapp_display_name(const struct uapp *a, char *out, int cap) {
    struct uappentry e;
    char *path = 0;
    const char *id = a ? a->desc->app_id : 0;
    if (id && asprintf(&path, "/usr/wm/applications/%s.desktop", id) < 0) path = 0;
    int got = path && uappentry_read(path, &e);
    free(path);
    if (got && e.name[0]) strlcpy(out, e.name, (size_t)cap);
    else strlcpy(out, a && a->desc->title ? a->desc->title : "", (size_t)cap);
    if (got) uappentry_free(&e);
}

void text_keep(char **to, const char *s) {
    char *n = strdup(s ? s : "");
    if (!n) return;
    free(*to);
    *to = n;
}

// The tabs as last set, for uapp_declare(), and whether each has been told.
struct title_tab { char *label; int icon; int sent; };
static struct title_tab *g_tab;
static int g_tab_cap, g_ntabs, g_tab_active, g_tabs_told = -1;

// Room for `n`, new slots empty.
static int tabs_reserve(int n) {
    int was = g_tab_cap;
    if (!UGROW(g_tab, g_tab_cap, n)) return 0;
    memset(g_tab + was, 0, (size_t)(g_tab_cap - was) * sizeof *g_tab);
    return 1;
}

void uapp_set_tab_icons(struct uapp *a, const int *icons, int n) {
    (void)a;
    if (!tabs_reserve(n)) return;
    for (int i = 0; i < g_tab_cap; i++) {
        int icon = icons && i < n ? icons[i] : 0;
        if (icon != g_tab[i].icon) g_tab[i].sent = 0;
        g_tab[i].icon = icon;
    }
}

// ONLY THE TABS THAT CHANGED are told: a request each, and a client that
// opens its thirtieth tab would otherwise send thirty-one.
static int send_tabs(struct uapp *a) {
    int ok = wmchan_send(WIN_REQ_TABS, a->window, g_ntabs, g_tab_active, 0, 0);
    for (int i = 0; i < g_ntabs && ok; i++) {
        if (g_tab[i].sent && i < g_tabs_told) continue;   // past the last count, the compositor forgot it
        ok = wmchan_send_text(WIN_REQ_TAB, a->window, i, g_tab[i].icon, g_tab[i].label ? g_tab[i].label : "");
        g_tab[i].sent = ok;
    }
    g_tabs_told = ok ? g_ntabs : 0;
    return ok;
}

int uapp_set_tabs(struct uapp *a, const char *const *labels, int n, int active) {
    if (n < 0) n = 0;
    if (n > WIN_TABS_LIMIT) n = WIN_TABS_LIMIT;
    if (!tabs_reserve(n)) return 0;
    for (int i = 0; i < n; i++) {
        if (g_tab[i].label && !strcmp(g_tab[i].label, labels[i])) continue;
        text_keep(&g_tab[i].label, labels[i]);
        g_tab[i].sent = 0;
    }
    g_ntabs = n;
    g_tab_active = active;
    return send_tabs(a);
}

int uapp_set_title(struct uapp *a, const char *title) {
    // OVER THE CHANNEL, which carries the string itself. The kernel path
    // below can only say "it changed" -- struct win_event is 24 bytes --
    // so the compositor has to read the title back out of the kernel,
    // which is why the kernel stores one at all.
    // THE CHANNEL IS THE ONLY PATH NOW. The kernel used to take this
    // request, store the string and tell the compositor to read it back;
    // it stores nothing of the sort any more.
    text_keep(&a->title, title);
    return wmchan_send_text(WIN_REQ_TITLE, a->window, 0, 0, title);
}

// Asks the window manager to close every window belonging to `pid` --
// Task Manager's "End Task". POLITE: the target may refuse, exactly as
// it may refuse its own X button, because the WM runs the same
// wm_request_close() for all of them. sys_kill() is the half that
// cannot be refused.
//
// Returns how many windows were asked, 0 if that pid has none (a process
// with no window is not an error -- it simply cannot be asked this way,
// and the caller should say so rather than appear to have done
// something), or -1 with no answer from the desktop.
int uapp_request_close_pid(struct uapp *a, int pid) {
    (void)a; // not about this app's own window
    return wmchan_call(WIN_REQ_CLOSE_PID, 0, pid, 1, 0, 0, -1);
}

// --- public: drawing --------------------------------------------------

struct ugfx_surface *uapp_surface(struct uapp_draw *d) { return d->surface; }

void uapp_text(struct uapp_draw *d, int x, int y, const char *s) {
    ugfx_draw_string_clipped(d->surface, x, y, d->surface->w - x, s, d->fg, d->bg);
}

void uapp_text_centred(struct uapp_draw *d, int x, int y, int w, const char *s) {
    ugfx_draw_string_centred(d->surface, x, y, w, s, d->fg, d->bg);
}

void uapp_text_right(struct uapp_draw *d, int x, int y, int w, const char *s) {
    ugfx_draw_string_right(d->surface, x, y, w, s, d->fg, d->bg);
}

// --- event dispatch ---------------------------------------------------

// THE CLIPBOARD IS POLLED, NOT BROADCAST, and that is a consequence of
// it living in shared memory rather than in the kernel (media/uclip.h).
// There is no WIN_EV_CLIPBOARD any more because there is nobody in the
// kernel left to send one -- and asking is a single shared-memory read,
// which is cheaper than the event was. Checked on every event, so an
// app hears about a change the moment anything at all happens to it.
static unsigned g_clip_seen;
static int g_clip_first = 1;

static void clip_poll(struct uapp *a) {
    const struct uapp_desc *d = a->desc;
    if (!d->on_clipboard) return;
    unsigned now = uclip_peek_serial();
    if (g_clip_first) { g_clip_first = 0; g_clip_seen = now; return; }
    if (now == g_clip_seen) return;
    g_clip_seen = now;
    // THE REAL OP, peeked rather than loaded. It was hardcoded to 0
    // while uapp.h promised a UCLIP_*, so the one app that believed the
    // header saw every cut as UCLIP_NONE and never drew one as staged.
    d->on_clipboard(a, uclip_peek_op(), now);
}

// --- children this app launched --------------------------------------
//
// See uapp.h. GROWN TO WHAT IS RUNNING: a paste of forty files is forty
// programs, and one not kept here stays a zombie as long as the app lives.
static int *g_children;
static int g_nchildren, g_children_cap;

void uapp_track_child(struct uapp *a, int pid) {
    (void)a;
    if (pid <= 0) return;
    if (UGROW(g_children, g_children_cap, g_nchildren + 1)) g_children[g_nchildren++] = pid;
    else ulogf("uapp: out of memory -- pid %d will not be reaped\n", pid);
}

int uapp_open_url(struct uapp *a, const char *url) {
    int pid = uopen_url(url);
    if (pid > 0 && a) uapp_track_child(a, pid);
    return pid;
}

int uapp_spawn(struct uapp *a, const char *path, const char *arg) {
    char *const argv[] = { (char *)path, (char *)arg, 0 };
    int pid = sys_spawn_argv(path, argv);
    if (pid > 0) uapp_track_child(a, pid);
    return pid;
}

void uapp_hand_over(void) {
    if (wmchan()) uactivation_export(&g_wmchan);
}

// A program the compositor starts for this one (WIN_REQ_LAUNCH): each argument in pieces, the last
// message answered with the pid. An argument too long for the compositor is refused here, whole.
int uapp_launch(struct uapp *a, char *const argv[]) {
    (void)a;
    for (int i = 0; argv[i]; i++) {
        size_t len = strlen(argv[i]);
        if (i >= WIN_LAUNCH_ARGS || len >= WIN_LAUNCH_ARG_MAX) return -E2BIG;
        char part[WIN_TITLE_LEN];
        if (!len && !wmchan_send(WIN_REQ_LAUNCH, 0, i, 0, 0, "")) return -EIO;   // an empty one is counted too
        for (size_t at = 0; at < len; at += WIN_TITLE_LEN - 1) {
            size_t n = len - at < WIN_TITLE_LEN - 1 ? len - at : WIN_TITLE_LEN - 1;
            memcpy(part, argv[i] + at, n);
            part[n] = 0;
            if (!wmchan_send(WIN_REQ_LAUNCH, 0, i, 0, 0, part)) return -EIO;
        }
    }
    // ANSWERED WHEN THE SPAWN IS DONE, on the compositor's spawn thread and
    // behind any launch queued there: a cold disk under TCG takes seconds,
    // and an answer arriving after a call gave up would be taken as the
    // NEXT call's.
    return wmchan_call_ms(WIN_REQ_LAUNCH, 0, WIN_LAUNCH_END, 0, 0, 0, -EIO, UAPP_LAUNCH_TIMEOUT_MS);
}

static void reap_children(void) {
    for (int i = 0; i < g_nchildren; ) {
        int code = 0;
        // NOHANG, and that distinction is the whole app: the blocking
        // sys_waitpid() parks until the child exits, so reaping one
        // that is merely RUNNING would freeze the window for as long as
        // somebody had the launched program open. SYS_RETRY means
        // "still running" here rather than "ask again".
        if (sys_waitpid_nohang(g_children[i], &code) != SYS_RETRY)
            g_children[i] = g_children[--g_nchildren];
        else i++;
    }
}

static void dispatch(struct uapp *a, const struct win_event *in);

// The key WIN_EV_PASTE stands for: Ctrl+V, folded as the keyboard folds
// it (api/keyboard.h: Ctrl+<letter> arrives as its control code).
static int g_paste_key = 0x16;
static unsigned g_paste_mods = KEY_MOD_CTRL;

void uapp_set_paste_key(int key, unsigned mods) {
    g_paste_key = key;
    g_paste_mods = mods;
}
static int next_event(struct win_event *ev);

// The release a closed popup owes its press (g_press_slot above).
static void owed_release(struct uapp *a) {
    if (!g_release_owed) return;
    g_release_owed = 0;
    struct win_event up = g_press_up;
    // The PRIMARY's release only: another button of the chord is still
    // down, and naming none would read as its release too -- the edit
    // menu opening under a held right button.
    up.mods = (up.mods & ~0xFFu) | (g_btn_held & ~0x1u);
    dispatch(a, &up);
}

// The modifiers held, as of the last input event that said: a key's
// press or release carries them, a pointer event in its high byte, and
// the wheel in `mods` (abi/win_proto.h).
static unsigned g_kbd_mods;

unsigned uapp_keyboard_mods(void) { return g_kbd_mods; }

static void note_mods(const struct win_event *ev) {
    switch (ev->type) {
    case WIN_EV_KEY: case WIN_EV_KEY_UP: case WIN_EV_WHEEL:
        g_kbd_mods = ev->mods & 0xFFu;
        break;
    case WIN_EV_MOUSE_DOWN: case WIN_EV_MOUSE_UP: case WIN_EV_MOUSE_MOVE:
        g_kbd_mods = WIN_MOUSE_MODS(ev->mods);
        break;
    default:
        break;
    }
}

// A TEST'S SYNC, OWED until the loop's frame has gone out (abi/
// win_proto.h, WIN_EV_SYNC): the serial, 0 for none. Whichever window it
// names, the answer waits for every surface this process draws.
static uint32_t g_sync_owed;

// THE BUTTONS DOWN, as this process has heard them, and the ones the UP
// being dispatched let go. An UP names those STILL held (abi/win_proto.h),
// so which came up is the difference -- Qt's button() beside buttons().
// One set per process is enough: the compositor sends every button of a
// press to the one window that has it (toywm's wm_press_join()).
unsigned g_btn_held, g_btn_released;

static void note_buttons(const struct win_event *in) {
    static int odd;   // protocol surprises logged, the first few
    unsigned b = WIN_MOUSE_BUTTONS(in->mods);
    if (in->type == WIN_EV_MOUSE_DOWN) {
        if ((g_btn_held & b) && odd < 4) {
            odd++;
            ulogf("uapp: pid %d: a press of button 0x%x, already down\n", (int)sys_getpid(), b);
        }
        g_btn_held |= b;
        return;
    }
    g_btn_released = g_btn_held & ~b;
    // An UP with nothing held either way ends a press this side did not
    // see begin (a synthetic one, a window opened mid-press): the primary's.
    if (!g_btn_released && !b) g_btn_released = WIN_MOUSE_BTN_PRIMARY;
    g_btn_held = b;
}

// The default ACCEPTS -- except while a question is open IN the window
// ("File already exists", "Disable device"), whose answer decides. A
// separate chooser window guards no data, so it does not hold the close
// (uapp_desc.on_close). File > Exit (UUI_CMD_QUIT) comes here too.
void uapp_close_asked(struct uapp *a, int from_wm) {
    const struct uapp_desc *d = a->desc;
    // ONE walk for the question, taken where the answer is needed:
    // before the default decides, or after an on_close that refused
    // (it may just have OPENED its prompt, Notepad's "Save changes?").
    int asking;
    if (!d->on_close) {
        asking = uapp_inwindow_question_open(a);
        if (!asking) { uapp_quit(a, 0); return; }
        ulogf("uapp: close refused -- a question is open\n");
    } else {
        if (d->on_close(a)) { uapp_quit(a, 0); return; }
        // ANY question counts here, a window of its own too: on_close may
        // just have opened one over a MINIMIZED window (ui/uui_document.h's
        // "Save changes?"), which nobody sees until the owner comes back.
        asking = uapp_question_open(a);
    }
    // A REFUSED close's question has to be SEEN, and the compositor
    // cannot see one drawn in here: ask for THIS window to come
    // forward. One-way; the compositor grants it only in answer to
    // a single close it just sent (win_proto.h). Never for the close
    // uapp makes up when the compositor is gone -- nobody to ask -- nor
    // for File > Exit, whose window has the focus already.
    if (asking && from_wm && !g_close_synth) {
        wmchan_send(WIN_REQ_ACTIVATE_OWN, a->window, 0, 0, 0, 0);
        ulogf("uapp: asked to be brought forward for its question\n");
    }
}

static void asked(struct uapp *a, int pid);   // below, with activate_existing()

static void dispatch(struct uapp *a, const struct win_event *in) {
    const struct uapp_desc *d = a->desc;

    if (in->type == WIN_EV_SYNC) {
        g_sync_owed = (uint32_t)in->a;
        return;
    }
    // PASTE NOW (WIN_EV_PASTE): the app's own paste key, pressed and let go,
    // to the window the compositor named -- so the paste goes wherever a
    // typed one would, the focused field or the app's Paste command.
    if (in->type == WIN_EV_PASTE) {
        struct win_event k = *in;
        k.type = WIN_EV_KEY;
        k.a = g_paste_key;
        k.b = 0;
        k.mods = g_paste_mods;
        dispatch(a, &k);
        k.type = WIN_EV_KEY_UP;
        dispatch(a, &k);
        return;
    }
    clip_poll(a);
    reap_children();
    if (in->type == WIN_EV_ASKED) { asked(a, (int)in->a); return; }
    note_mods(in);

    // Typing or clicking shows the caret solid and restarts its blink,
    // whichever window or widget the event is for (ui/uui_caret.h).
    if (in->type == WIN_EV_KEY || in->type == WIN_EV_MOUSE_DOWN) uui_caret_reset();
    if (in->type == WIN_EV_MOUSE_DOWN) udclick_note_press();

    // Not for a popup slot already closed: its release was owed and
    // dispatched (owed_release()), and this one is dropped below.
    if ((in->type == WIN_EV_MOUSE_DOWN || in->type == WIN_EV_MOUSE_UP) &&
        (in->window == a->window || dlg_for(in->window) ||
         (in->window < (uint32_t)g_nslots && SURF(in->window).used)))
        note_buttons(in);

    if (in->type == WIN_EV_MOUSE_DOWN && (WIN_MOUSE_BUTTONS(in->mods) & 0x1)) {
        g_press_slot = 0;
        // A DIALOG IS A TOPLEVEL, NOT A POPUP, though it holds a g_surf
        // slot too: its press owes nothing, and recording it made
        // dlg_dispatch() skip the click's focus move -- a dialog's text
        // field could not be clicked into.
        if (in->window != a->window && in->window < (uint32_t)g_nslots && SURF(in->window).used &&
            !dlg_for(in->window)) {
            const struct uapp_surf *ps = &SURF(in->window);
            g_press_slot = in->window;
            g_press_up = *in;
            g_press_up.type = WIN_EV_MOUSE_UP;
            g_press_up.window = ps->parent ? ps->parent : a->window;
            g_press_up.a = in->a + ps->ox;
            g_press_up.b = in->b + ps->oy;
            g_press_up.mods = WIN_MOUSE_MODS(in->mods) << WIN_MOUSE_MODS_SHIFT;
        }
    } else if (in->type == WIN_EV_MOUSE_UP && (g_btn_released & 0x1)) {
        g_press_slot = 0;
    }

    // AN EVENT ON A POPUP IS THE TOPLEVEL'S, TRANSLATED. The widgets
    // hit-test one coordinate space -- the toplevel's content -- and a
    // popup's place in it is known from the compositor's reply, so a
    // pointer event arriving popup-local is moved by that offset and
    // then handled exactly as if it had landed on the toplevel; the
    // menu that is open takes it first (ui/uui_route.h). Keys need no
    // translation. What a popup does NOT share: focus (the toplevel
    // keeps it), resize (a popup has one size) and close (which for a
    // popup is a dismissal).
    // A BUFFER CAME BACK, for any surface: the next frame may draw into
    // it. A stale one -- a generation since replaced, or an earlier
    // present of a buffer shown again since -- is ignored.
    if (in->type == WIN_EV_BUF_RELEASE) {
        if (in->window < (uint32_t)g_nslots && SURF(in->window).used &&
            in->a >= 0 && in->a < UAPP_BUFS &&
            SURF(in->window).px_gen[in->a] == (uint32_t)in->b &&
            (!in->mods || in->mods == (uint32_t)SURF(in->window).busy_seq[in->a]))
            SURF(in->window).busy[in->a] = 0;
        return;
    }

    struct win_event copy = *in;
    const struct win_event *ev = in;
    // PROCESS-WIDE NEWS -- a setting, the font -- is sent to EVERY window,
    // so an app with no main window (UAPP_NO_TOPLEVEL: the desklet host)
    // hears it only through its others: handled here as the main window's
    // would be, or nobody in the process would ever hear it.
    int process_wide = (in->type == WIN_EV_SETTING || in->type == WIN_EV_FONT) && !uapp_has_toplevel(a);
    if (in->window != a->window && !process_wide) {
        // A DIALOG WINDOW IS ITS OWN TOPLEVEL, so its event is handled
        // in its own coordinates and goes no further -- the translation
        // below is a POPUP's, and applying it here would move a press
        // by the offset of a surface that has none.
        struct uapp_window *dw = dlg_for(in->window);
        if (dw) {
            uint32_t prev = g_popup_parent;
            g_popup_parent = dw->top.slot;
            dlg_dispatch(dw, in);
            g_popup_parent = prev;
            return;
        }
        // STALE IF THE SLOT IS NOT IN USE: the compositor answered a
        // popup this side has since closed (a menu switched titles while
        // a press was in flight). Read as the toplevel's, its raw
        // coordinates would land on whatever sits at that point in the
        // window -- which was the menu bar.
        if (in->window >= (uint32_t)g_nslots || !SURF(in->window).used) return;
        struct uapp_surf *s = &SURF(in->window);
        switch (in->type) {
        case WIN_EV_MOUSE_MOVE:
            // A LEAVE CARRIES NO POSITION. The compositor says "the
            // pointer left you" as a move to (-1,-1) in the surface's own
            // coordinates, which for the toplevel hit-tests as nothing;
            // moved by a popup's offset it is a REAL point one pixel
            // above-left of the popup, and a menu bar there switched
            // menus every time a submenu was left. wl_pointer.leave has
            // no coordinates for this reason.
            if (in->a < 0 || in->b < 0 || in->a >= s->w || in->b >= s->h) return;
            /* fallthrough */
        case WIN_EV_MOUSE_DOWN:
        case WIN_EV_MOUSE_UP:
            copy.a += s->ox;
            copy.b += s->oy;
            ev = &copy;
            break;
        case WIN_EV_PING:
            wmchan_send(WIN_REQ_PONG, in->window, (int)in->a, 0, 0, 0);
            return;
        case WIN_EV_CLOSE:
            // ASKED to close, which a dismissal is not: the compositor
            // still holds the window and waits for it to go, so it is
            // destroyed here -- or it stays up with nobody drawing it and
            // the compositor calls it hung.
            if (in->window > 0 && in->window < (uint32_t)g_nslots &&
                SURF(in->window).used)
                wmchan_send(WIN_REQ_DESTROY, in->window, 0, 0, 0, 0);
            popup_dismissed((int)in->window);
            return;
        case WIN_EV_POPUP_DONE:
            popup_dismissed((int)in->window);
            return;
        case WIN_EV_FOCUS:
        case WIN_EV_RESIZE:
            return;
        default:
            break;
        }
        // BACK TO THE WINDOW THAT OWNS IT, not always the toplevel. A
        // dialog is its own toplevel with its own router, so a popup
        // anchored to one delivers THERE -- and for KEYS as much as for
        // the pointer, because the compositor sends a grabbing popup's
        // keys to the popup's slot. Routing only the pointer left a
        // dropdown in a dialog seeking with keys that reached the main
        // window's widgets instead.
        if (s->parent && s->parent != a->window) {
            struct uapp_window *ow = dlg_for(s->parent);
            if (ow) {
                struct win_event out = *ev;
                out.window = s->parent;
                uint32_t prev = g_popup_parent;
                g_popup_parent = ow->top.slot;
                dlg_dispatch(ow, &out);
                g_popup_parent = prev;
                return;
            }
        }
    } else if (in->type == WIN_EV_POPUP_DONE) {
        return;   // never for the toplevel
    }

    switch (ev->type) {  // dispatch-ok: one case per WIN_EV_* the toolkit answers; the protocol bounds it
    case WIN_EV_SCANOUT:
        if (ev->a) {
            a->lease_on    = 1;
            a->lease_pitch = (uint32_t)ev->b;
            a->lease_count = (int)(ev->mods & 0xFF);
            a->lease_back  = (int)(ev->mods >> 8);
            if (a->lease_count < 1) a->lease_count = 1;
            if (a->lease_back >= a->lease_count) a->lease_back = 0;
            a->surface = lease_surface(a);
        } else {
            a->lease_on = 0;
            a->surface = TOPLEVEL->surface;
        }
        // Whatever the last frame drew is in the OTHER buffer: repaint.
        a->top.dirty = 1;
        break;
    case WIN_EV_PING: {
        // Answered HERE, with no app involvement and no callback --
        // deliberately. A liveness check an app could forget to answer
        // would report every app that had not been updated as hung, and
        // one an app could answer from a background thread would report
        // a wedged app as healthy (there are no threads here, but the
        // principle is why xdg_shell puts pong in the toolkit too).
        //
        // Answering from the event loop is exactly the right test: this
        // line only runs if the loop is turning. An app stuck inside its
        // own on_draw or on_key never reaches it, which is precisely
        // what "not responding" should mean.
        wmchan_send(WIN_REQ_PONG, a->window, (int)ev->a, 0, 0, 0);
        break;
    }

    // A drag from ANOTHER window (uapp_drag.c).
    case WIN_EV_DRAG_OVER:
    case WIN_EV_DRAG_LEAVE:
    case WIN_EV_DROP: {
        int id = drag_from_outside(a, &a->top, ev);
        if (id && d->on_widget) d->on_widget(a, id, UUI_REASON_DROP);
        break;
    }

    case WIN_EV_TAB:
        if ((ev->b & WIN_TAB_ACTION_MASK) == WIN_TAB_MOVE) {
            // EVERY TAB IS TOLD AGAIN, the ones the app did not change too: the
            // compositor has moved its copy, and a label sent before it did may
            // have landed on another tab.
            int from = (int)ev->a, to = (int)ev->b >> WIN_TAB_MOVE_SHIFT;
            g_tabs_told = 0;
            if (d->on_tab_move && from >= 0 && from < g_ntabs && to >= 0 && to < g_ntabs) d->on_tab_move(a, from, to);
            if (!g_tabs_told) send_tabs(a);
            a->top.dirty = 1;
        } else if (d->on_tab) { d->on_tab(a, (int)ev->a, (int)ev->b); a->top.dirty = 1; }
        break;

    case WIN_EV_NOTIFY:
        if (d->on_notify) { d->on_notify(a, (uint32_t)ev->a, (int)ev->b); a->top.dirty = 1; }
        break;

    case WIN_EV_USER:
        // Posted by this program itself, almost always from a worker
        // thread -- see uapp_post(). Nothing in the toolkit interprets
        // the payload; waking the loop IS the message.
        if ((int)ev->a == RUN_THEN_POST) { run_then_drain(); a->top.dirty = 1; break; }
        if (d->on_user && d->on_user(a, (int)ev->a, (int)ev->b)) a->top.dirty = 1;
        break;

    case WIN_EV_TIMER:
        // The app asked to be woken on a schedule (desc.tick_ms), so
        // this is its on_tick -- reached from the BLOCKING loop, which
        // is the entire point: the same callback, without the process
        // being runnable the whole time in between.
        if (d->on_tick && d->on_tick(a)) a->top.dirty = 1;
        if (uapp_cmd_tick(a)) a->top.dirty = 1;   // the toolbars' tooltips
        // THE SESSION FONT MAY HAVE BEEN REPUBLISHED. Asked here rather
        // than only on WIN_EV_FONT because that event fires when the
        // SETTING changes and fontd rebuilds a moment later -- so the
        // event alone re-maps the atlas that is about to be replaced.
        if (ugfx_font_recheck()) {
            if (d->layout) uui_layout_run(d->layout, 0, 0, a->w, a->h);
            if (d->on_font) d->on_font(a);
            a->top.dirty = 1;
        }
        break;

    case WIN_EV_FONT:
        // The desktop's font changed. Re-map it (the mapping is at a
        // fixed address, so this writes over itself and needs no unmap),
        // re-run the layout because every widget's natural size is
        // measured from the cell, and repaint. An app gets all of this
        // without knowing fonts exist -- the same deal WIN_EV_RESIZE
        // gives it, and for the same reason: an app that has never heard
        // of the thing should still behave correctly when it happens.
        // RECHECKED, not only re-mapped: the scale is taken with it, and a
        // program with no tick (the desktop shell) asks nowhere else. By
        // name first: the font service may be another one than it was.
        ugfx_font_relook();
        if (!ugfx_font_recheck()) ugfx_font_init();
        if (d->layout) uui_layout_run(d->layout, 0, 0, a->w, a->h);
        // AFTER the re-map and the re-layout, never before: an app's
        // on_font almost always re-measures something, and measuring
        // against the font that just went away is the one mistake this
        // callback exists to prevent.
        if (d->on_font) d->on_font(a);
        a->top.dirty = 1;
        // AND EVERY DIALOG WINDOW. The event names the toplevel's slot,
        // so marking only `a` would leave a chooser laid out for the
        // font that just went away until something else touched it.
        for (int i = 1; i < g_nslots; i++)
            if (DLG(i).top.slot) DLG(i).top.dirty = 1;
        break;

    case WIN_EV_SETTING:
        // A setting changed somewhere (the compositor forwards the
        // kernel's notice). Re-reading the zone and the formats is a few
        // small reads, so it is done for ANY setting rather than asking
        // which -- Windows' WM_SETTINGCHANGE carries no more than this.
        tzset();
        if (!(d->flags & UAPP_NO_SETLOCALE)) setlocale(LC_ALL, "");
        udclick_reload();
        utheme_settings_reload();   // corners, the scrollbar's look
        if (d->on_setting) d->on_setting(a);
        a->top.dirty = 1;
        for (int i = 1; i < g_nslots; i++)
            if (DLG(i).top.slot) DLG(i).top.dirty = 1;
        break;

    case WIN_EV_CLOSE:
        uapp_close_asked(a, 1);
        break;

    case WIN_EV_RESIZE: {
        a->hold_until_ms = 0;
        a->maximized = (ev->mods & WIN_RESIZE_MAXIMIZED) != 0;
        // The window menu's toggle too -- but while a request of the app's own is unanswered, a
        // proposal in the other state was sent before the compositor heard it, and says nothing.
        int was_full = a->fullscreen, st = (ev->mods & WIN_RESIZE_FULLSCREEN) != 0;
        if (!a->fs_asked) a->fullscreen = st;
        else if (st == a->fullscreen) a->fs_asked = 0;
        // A PROPOSAL from TWS, answered here. Everything an app would
        // otherwise have to remember -- ask the server, rebuild the
        // surface, re-lay-out, repaint -- happens for it. An app that
        // has never heard of resizing gets all of it; one that cares
        // adds on_resize.
        //
        // A refusal is normal (out of memory, over WIN_CLIENT_MAX_*),
        // and the answer is to keep the size we had and repaint
        // nothing: the window is unchanged, so there is nothing to
        // show.
        //
        // **A FIXED-SIZE APP DECLINES**, and the proposal is the WM's to
        // make either way -- a client commits its own size, which is
        // Wayland's rule for a configure. Without this, any single wrong
        // size becomes permanent: geometry is remembered per app and
        // restored as a proposal, so one bad value (a `gui resize`, a
        // font change moving the natural size) reopens the app that way
        // for ever, with the layout adrift in the extra room.
        // A FULLSCREEN one -- it asked, or the window menu put a UAPP_FULLSCREEN one there -- takes
        // the screen's size whatever its flags: it draws its own
        // picture into it (w16 fits a Win16 game's 640 x 480 there), as a secondary window does.
        if (!(d->flags & WIN_HINT_RESIZABLE) && !a->fullscreen) {
            // Out of a fullscreen it did not end itself (the window menu's): back to its own size, and
            // told, as a Wayland client leaving fullscreen commits its own.
            if (was_full && d->on_size) {
                int w = a->w, h = a->h;
                d->on_size(&w, &h);
                uapp_resize(a, w, h);
                if (d->on_resize) d->on_resize(a, a->w, a->h);   // told it left, even at the size it had
            }
            // **REFUSING SILENTLY IS NOT ENOUGH.** The WM has already
            // moved its frame to the size it proposed, so a client that
            // just ignores the event leaves a window drawn at its real
            // size inside a bigger frame -- the whitespace this whole
            // thing is about. Presenting is the answer the protocol
            // already has: the frame carries the front buffer's own
            // dimensions and the compositor adopts THOSE.
            a->top.dirty = 1;
            break;
        }
        {
            // NOT BELOW THE APP'S OWN MINIMUM: TWS clamps a proposal to
            // the declared minimum, but a remembered geometry is proposed
            // at create, BEFORE the hints that declare it arrive. The
            // client commits its size, so it holds the line itself.
            int rw = ev->a, rh = ev->b;
            if (d->min_w > 0 && rw < d->min_w) rw = d->min_w;
            if (d->min_h > 0 && rh < d->min_h) rh = d->min_h;
            if (uapp_resize(a, rw, rh)) {
                if (d->on_resize) d->on_resize(a, a->w, a->h);
                a->top.dirty = 1;
            }
        }
        break;
    }

    case WIN_EV_MOUSE_REL:
        if (d->on_rel_motion) d->on_rel_motion(a, ev->a, ev->b);
        break;

    case WIN_EV_WHEEL:
        // The app's own on_wheel fires for anything the widgets did not take.
        if (!top_wheel(&a->top, ev->a) && d->on_wheel) { d->on_wheel(a, ev->a); a->top.dirty = 1; }
        break;

    case WIN_EV_FOCUS:
        // Recorded and repainted for the app, so the common case --
        // "stop drawing my caret when I am not focused" -- needs no
        // callback, just uapp_focused() in on_draw.
        // Logged on a CHANGE only: what the client was told is the oracle
        // for the compositor's focus events (tools/tests/gui/focus_state_test.py).
        if (a->focused != (ev->a ? 1 : 0))
            ulogf("uapp: pid %d focus %d\n", (int)sys_getpid(), ev->a ? 1 : 0);
        a->focused = ev->a ? 1 : 0;
        if (d->on_focus) d->on_focus(a, a->focused);
        a->top.dirty = 1;
        break;

    case WIN_EV_SUSPENDED:
        // Nothing to redraw: the compositor keeps the last frame. Coming
        // back, a frame is drawn anyway, since what animates stood still.
        if (ev->window != a->window || a->suspended == (ev->a ? 1 : 0)) break;
        a->suspended = ev->a ? 1 : 0;
        ulogf("uapp: pid %d suspended %d\n", (int)sys_getpid(), a->suspended);
        if (d->on_suspend) d->on_suspend(a, a->suspended);
        if (!a->suspended) a->top.dirty = 1;
        break;

    case WIN_EV_KEY:
        // ESC CANCELS A DRAG before anything else sees the key: the
        // pointer is still held, so nothing else can be meant by it.
        if (drag_escaped(a, &a->top, ev->a)) break;
        top_key(&a->top, ev);
        break;

    case WIN_EV_KEY_PHYS:
        if (d->on_phys_key) d->on_phys_key(a, ev->a, ev->b, ev->mods);
        break;

    case WIN_EV_KEY_UP:
        // NOT offered to the focus ring. Tab moves focus on the way DOWN
        // and doing it again on the way up would move it twice per press;
        // no widget here acts on a key release at all. An app that wants
        // releases is doing something the widgets are not -- tracking a
        // held key -- so this goes straight to it.
        if (d->on_key_up) d->on_key_up(a, ev->a, ev->mods);
        break;

    case WIN_EV_MOUSE_DOWN:
        a->top.mouse_x = ev->a;
        a->top.mouse_y = ev->b;
        // ONLY THE PRIMARY BUTTON ACTIVATES A WIDGET. TWS delivers a
        // secondary click inside a client's content like any other press,
        // and no toolkit lets a right-click arm buttons, move the focus or
        // commit menu items -- Qt and GTK both hand every button to the
        // app and act on button 1 alone. on_press still fires for EVERY
        // button: only the app knows what a secondary click means to it
        // (Minesweeper flags a cell). `mods` is TWO fields
        // (WIN_MOUSE_MODS_SHIFT): the buttons now down, and the keys held.
        if (WIN_MOUSE_BUTTONS(ev->mods) & 0x1) {
            uui_scrollbar_press_begin();
            drag_rec_press();
            top_press(&a->top, ev->a, ev->b, WIN_MOUSE_MODS(ev->mods));
            if (d->buttons && uui_button_group_press(d->buttons, ev->a, ev->b)) a->top.dirty = 1;
        } else if ((WIN_MOUSE_BUTTONS(ev->mods) & 0x2) &&
                   top_secondary(&a->top, ev->a, ev->b, 0)) {
            break;   // over editable text: the shared edit menu's (uapp_window.c)
        } else if ((WIN_MOUSE_BUTTONS(ev->mods) & 0x4) && top_middle(&a->top, ev->a, ev->b, 0)) {
            break;   // a widget's (a tab strip's close), uui_widget.h's `middle`
        }
        // HEARD whether or not the app has an on_press: an app with only
        // on_release still hears the press end.
        a->press_heard = 1;
        if (d->on_press) d->on_press(a, ev->a, ev->b, ev->mods);
        // An arrow of a scroll bar went down -- also at the end of its run,
        // where nothing scrolled and no widget asked for the frame.
        if (uui_scrollbar_press_end()) a->top.dirty = 1;
        break;

    case WIN_EV_MOUSE_MOVE: {
        a->top.mouse_x = ev->a;
        a->top.mouse_y = ev->b;
        // Masked to the PRIMARY button, as the press is: a drag with only
        // the secondary held is hover with something else held down.
        unsigned held = ev->mods & 0x1;
        if (uui_scrollbar_press_motion(ev->a, ev->b, held != 0)) a->top.dirty = 1;
        unsigned long long t0 = held && g_drag_rec.on ? sys_monotonic_ns() : 0;
        int was_dragging = a->top.router.count && uui_router_drag_active(&a->top.router);
        top_motion(&a->top, ev->a, ev->b, held, WIN_MOUSE_MODS(ev->mods));
        drag_moved(a, &a->top, was_dragging);
        if (d->buttons) {
            int changed = held ? uui_button_group_press(d->buttons, ev->a, ev->b)
                                : uui_button_group_hover(d->buttons, ev->a, ev->b);
            if (changed) a->top.dirty = 1;
        }
        // The widget tree answers first; on_motion below overrides, and
        // only the final answer is sent (motion_cursor).
        a->motion_cursor = a->top.cursor;
        if (a->top.router.count) uapp_set_cursor(a, uui_router_cursor(&a->top.router, ev->a, ev->b));
        if (d->on_motion) d->on_motion(a, ev->a, ev->b, ev->mods);
        int want = a->motion_cursor;
        // AN OPEN POPUP OR DIALOG OWNS THE POINTER, over the app's own
        // choice too: a pan hand or a crosshair picked in on_motion for
        // the content under a modal is not the pointer's to show.
        if (a->top.router.count && uui_router_overlay_open(&a->top.router))
            want = uui_router_cursor(&a->top.router, ev->a, ev->b);
        a->motion_cursor = -1;
        uapp_set_cursor(a, want);
        if (t0) drag_rec_motion(sys_monotonic_ns() - t0);
        break;
    }

    case WIN_EV_MOUSE_UP: {
        a->top.mouse_x = ev->a;
        a->top.mouse_y = ev->b;
        // WHICH BUTTON CAME UP decides where the release goes, not what is
        // still held: in a chord the other button's release is not the
        // widgets', nor the edit menu's (note_buttons()).
        unsigned rel = g_btn_released;
        if (rel & 0x1) drag_rec_release();
        if (rel & 0x2) top_secondary(&a->top, ev->a, ev->b, 1);
        // A middle release a widget took is its; a primary one let go in the
        // same event still goes on below.
        if ((rel & 0x4) && top_middle(&a->top, ev->a, ev->b, 1) && !(rel & 0x1)) {
            if (!WIN_MOUSE_BUTTONS(ev->mods)) a->press_heard = 0;
            break;
        }
        // The press is over when nothing is still down; on_release hears
        // it then, once, if on_press heard any of it.
        int over = !WIN_MOUSE_BUTTONS(ev->mods);
        int tell = d->on_release && a->press_heard && (over || (d->flags & UAPP_EVERY_RELEASE));
        if (over) a->press_heard = 0;
        if (!(rel & 0x1)) {
            if (tell) d->on_release(a, ev->a, ev->b, ev->mods);
            break;
        }
        if (uui_scrollbar_press_over()) a->top.dirty = 1;
        if (top_routes(&a->top)) {
            int was_dragging = uui_router_drag_active(&a->top.router);
            top_release(&a->top, ev->a, ev->b);
            // A release that DROPPED names the target instead. The
            // payload is still readable through uapp_drag() here and
            // nowhere later -- the router has already let go of it.
            int drop = drag_released(a, &a->top, was_dragging);
            if (drop && d->on_widget) d->on_widget(a, drop, UUI_REASON_DROP);
        }
        if (d->buttons) {
            // The commit point. A press dragged off its button was
            // already cleared by the moves above, so this returns -1
            // and correctly does nothing.
            int code = uui_button_group_release(d->buttons);
            a->top.dirty = 1;
            if (code >= 0) uapp_cmd_commit(a, code);
        }
        if (tell) d->on_release(a, ev->a, ev->b, ev->mods);
        break;
    }

    default:
        // An event type this build does not know about. Ignoring it is
        // the whole point: TWS can start sending something new without
        // every app being edited.
        if (d->on_event && d->on_event(a, ev)) a->top.dirty = 1;
        break;
    }
}

void uapp_dispatch(struct uapp *a, const struct win_event *ev) { dispatch(a, ev); }

void uapp_input_forget(struct uapp *a) {
    g_btn_held = g_btn_released = 0;
    g_sync_owed = 0;
    a->press_heard = 0;
    drag_forget(a, &a->top);
}

// --- lifecycle --------------------------------------------------------


// For UAPP_SINGLE_INSTANCE: is a copy of this app already on screen? If
// so the compositor raises its window and this returns 1, meaning "you
// are the second copy, go away quietly".
//
// Asked BEFORE the window is created, and before the font is mapped,
// so the redundant copy costs one round trip and never appears -- a
// window that flashes up and vanishes is worse than no single-instance
// support at all.
//
// WHAT IT WAS STARTED TO SHOW (uapp_desc.ask) goes to the open copy in a
// file named by this pid, written before the question: the compositor
// tells the open copy that pid (WIN_EV_ASKED), and nothing else could be
// asked of this process, which is gone by then.
#define ASK_MAX 65536
static char *ask_path(int pid) {
    char rel[32], machine[48];
    snprintf(rel, sizeof rel, "uapp/ask.%d", pid);
    snprintf(machine, sizeof machine, "/var/lib/%s", rel);
    return udatadir_state_prepare(rel, machine);
}

static char *ask_write(const char *what) {
    char *path = ask_path((int)sys_getpid());
    size_t n = strlen(what);
    int fd = path ? open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600) : -1;
    int ok = fd >= 0 && n < ASK_MAX && write(fd, what, n) == (ssize_t)n;
    if (fd >= 0) close(fd);
    if (ok) return path;
    fprintf(stderr, "uapp: the open copy is not told what this one was started for\n");
    if (fd >= 0) unlink(path);
    free(path);
    return 0;
}

static void asked(struct uapp *a, int pid) {
    char *path = ask_path(pid);
    unsigned char *what = 0;
    size_t n = 0;
    if (path && ufile_slurp(path, ASK_MAX, &what, &n) == UFILE_OK) {
        unlink(path);
        char *text = strndup((const char *)what, n);
        ulogf("uapp: pid %d asked to show \"%s\"\n", (int)sys_getpid(), text ? text : "");
        if (text && a->desc->on_asked) { a->desc->on_asked(a, text); a->top.dirty = 1; }
        free(text);
    }
    free(what);
    free(path);
}

static int activate_existing(const struct uapp_desc *desc) {
    if (!(desc->flags & UAPP_SINGLE_INSTANCE)) return 0;
    char *ask = desc->ask && desc->ask[0] ? ask_write(desc->ask) : 0;
    // **ASKED OF THE COMPOSITOR, AND THE ONLY CHANNEL MESSAGE THAT
    // WAITS.** The compositor asks the kernel what program the ASKING
    // pid is (QUERY_PROCPATH); the app_id only says which app OF that
    // program, so no string an app declares can reach another's windows.
    //
    // NO CHANNEL, NO TWIN -- and a timeout says the same. The wrong
    // direction here is a false "yes", which makes a single-instance
    // app exit without ever drawing; a false "no" opens a second
    // window, which the user can see and close.
    int up = wmchan_call(WIN_REQ_ACTIVATE, 0, 0, 0, 0, desc->app_id, 0) == 1;
    if (ask && !up) unlink(ask);
    free(ask);
    return up;
}

static void send_hints(struct uapp *a);

void uapp_declare(struct uapp *a) {
    const struct uapp_desc *desc = a->desc;
    if (a->title) wmchan_send_text(WIN_REQ_TITLE, a->window, 0, 0, a->title);

    // Declare behaviour. Sent unconditionally, including when the app
    // asked for nothing: "fixed size, no minimum" is a statement, and
    // leaving TWS to assume it would be the inference this protocol
    // deliberately avoids.
    send_hints(a);

    // Arm the repeating timer for every on_tick that does not poll --
    // at the app's rate, or UAPP_TICK_DEFAULT_MS when it named none. Not
    // without an on_tick, which is the only thing it drives: arming it
    // then would wake the process to do nothing.
    if ((desc->on_tick || uapp_cmd_wants_tick(desc)) && !(desc->flags & UAPP_POLL) && !a->tick_local) {
        // A refusal is survivable: uapp_run() then keeps the same time
        // itself (tick_local), so an older server that has never heard
        // of this still gets an app that ticks.
        a->timer_armed = wmchan_send(WIN_REQ_TIMER, a->window, (int)a->tick_ms, 0, 0, 0);
    }
    g_tabs_told = 0;   // a new compositor knows none of them
    if (g_ntabs) send_tabs(a);
}

static void send_hints(struct uapp *a) {
    const struct uapp_desc *desc = a->desc;
    _Static_assert(UAPP_RESIZABLE == WIN_HINT_RESIZABLE && UAPP_SCANOUT == WIN_HINT_SCANOUT &&
                   UAPP_NO_DECOR == WIN_HINT_NO_DECOR && UAPP_CENTRED == WIN_HINT_CENTRED &&
                   UAPP_FULLSCREEN == WIN_HINT_FULLSCREEN,
                   "uapp's flags are sent to TWS as its hints");
    wmchan_send(WIN_REQ_HINTS, a->window,
                (int)((desc->flags & ~(UAPP_POLL | UAPP_NO_TOPLEVEL | UAPP_EVERY_RELEASE | UAPP_NO_SETLOCALE | UAPP_OPAQUE)) | (desc->on_phys_key ? WIN_HINT_PHYS_KEYS : 0)),
                a->min_w ? a->min_w : desc->min_w, a->min_h ? a->min_h : desc->min_h, 0);
}

void uapp_set_min_size(struct uapp *a, int w, int h) {
    if (w == a->min_w && h == a->min_h) return;
    a->min_w = w;
    a->min_h = h;
    send_hints(a);
}

// The toplevel: sized, created, titled, hinted, ticked and laid out. `first`: opened by uapp_run()
// before the loop, which drains the inbox here.
static int open_toplevel(struct uapp *a, int first) {
    const struct uapp_desc *desc = a->desc;
    // Precedence: an explicit on_size wins, then a size in cells (a .ui
    // file's size=), then the layout's natural size, then a fixed w/h. The layout case is the one that makes
    // "the window is exactly big enough for its content" free rather
    // than a third copy of the same arithmetic in every app.
    a->w = desc->w;
    a->h = desc->h;
    int cmds = 0;
    if (desc->on_size)     desc->on_size(&a->w, &a->h);
    else if (desc->cells_w > 0 && desc->cells_h > 0) {
        a->w = desc->cells_w * ugfx_char_advance('n');
        a->h = desc->cells_h * ugfx_char_h();
    } else if (desc->layout) {
        // The commands first: they fold a one-bar app's menu bar, whose
        // height the window would otherwise keep, empty, at its foot.
        uapp_cmd_open(a);
        cmds = 1;
        uui_layout_natural_size(desc->layout, &a->w, &a->h);
    }
    if (a->w <= 0) a->w = UAPP_DEFAULT_COLS * ugfx_char_advance('n');
    if (a->h <= 0) a->h = UAPP_DEFAULT_ROWS * ugfx_char_h();
    clamp_to_screen(&a->w, &a->h);

    // THE CLIENT ALLOCATES, AND PROPOSES ITS OWN SLOT -- which is what
    // lets the buffers be NAMED, granted and mapped before anyone has
    // answered. One toplevel per process, so the proposal is always 0;
    // its popups take the slots above (popup_open()).
    if (!bufs_create(TOPLEVEL, a->w, a->h)) return no_window(desc->title, "out of memory for its pixels");

    // The x/y an app used to ask for are GONE from this message: the
    // compositor has always placed windows itself (a cascade), and a
    // field nobody reads is a field that eventually gets believed.
    int slot = wmchan_call(WIN_REQ_CREATE, 0, a->w, a->h, (int)(desc->flags & UAPP_NO_DECOR), desc->app_id, -1);
    if (slot < 0) { bufs_release(TOPLEVEL); return no_window(desc->title, "the desktop refused it"); }
    a->window = (uint32_t)slot;
    a->top.slot = a->window;
    a->top.ops = &APP_OPS;
    a->top.focus = desc->focus;
    a->top.hears = desc->on_widget || desc->on_command;

    if (desc->title) text_keep(&a->title, desc->title);
    uapp_declare(a);
    // THE BACK BUFFER, never buffer 0: the compositor shows that one
    // from the create on, so painting it reads as a window that opens
    // and draws nothing (surf_back() skips the busy front).
    if (surf_back(TOPLEVEL)) a->surface = TOPLEVEL->surface;

    // Now that the content size is settled, place everything in it.
    // Re-run rather than trusting the natural-size pass: the window may
    // have been created at a different size than was asked for.
    // After uapp_cmd_open(), which folds a one-bar app's menu bar: laid out
    // before it, the bar kept its height until the first resize.
    uui_router_init(&a->top.router, desc->widgets, desc->widget_count);
    if (!cmds) uapp_cmd_open(a);
    else uapp_cmd_bounds(a);
    if (desc->layout) uui_layout_run(desc->layout, 0, 0, a->w, a->h);

    a->has_top = 1;
    // A new window knows no taskbar state: what the app set is sent again.
    a->tb_sent_state = a->tb_sent_permille = a->tb_sent_badge = -1;
    if (desc->on_open) desc->on_open(a);
    // A LATE TOPLEVEL is opened from inside the loop, which handles
    // what is queued -- the compositor's size proposal too -- before its
    // next frame; only a toplevel opened before the loop drains here.
    if (!first) return 1;
    // THE INBOX BEFORE THE FIRST FRAME. The compositor proposes a
    // remembered size while it creates the window (wm_geometry.c), so
    // that WIN_EV_RESIZE is already queued when the create returns --
    // and a window is on screen from its first frame. Drawn first, the
    // window appeared at the app's default size and then jumped:
    // Wayland's initial configure, answered before the first commit,
    // exists for exactly this.
    struct win_event ev;
    while (a->running && next_event(&ev)) dispatch(a, &ev);
    flush(a); // the first frame, at the size the compositor asked for
    return 1;
}

int uapp_open_toplevel(struct uapp *a) { return a && !a->has_top && a->running ? open_toplevel(a, 0) : 0; }
int uapp_has_toplevel(const struct uapp *a) { return a && a->has_top; }

int uapp_open(struct uapp **out, const struct uapp_desc *desc) {
    g_main_tid = sys_gettid();
    struct uapp *a = &g_app;
    // EVERY GUI APP SPEAKS THE SYSTEM'S REGION, and follows a change to
    // it (WIN_EV_SETTING below) -- what the person chose in System
    // Settings is not something an app should have to opt into -- unless
    // it is a port that assumes "C" (UAPP_NO_SETLOCALE).
    if (!(desc->flags & UAPP_NO_SETLOCALE)) setlocale(LC_ALL, "");
    a->desc = desc;
    a->top.part_ok = (desc->flags & UAPP_HOVER_PARTIAL) != 0;
    a->top.dirty = 1;
    a->running = 1;
    // A window is frontmost the moment it is created, so TWS sends no
    // event to say so -- see wm_client.c's on_window_created().
    a->focused = 1;
    a->status = 0;
    a->motion_cursor = -1;   // not in a motion; 0 is WIN_CURSOR_DEFAULT

    // The font FIRST: on_size derives the window size from the metrics,
    // and WIN_REQ_FONT needs a registered server rather than a window,
    // so the order is legal. (Calculator worked this out the hard way --
    // see its comment on why it cannot create-then-resize.)
    if (!ugfx_font_init()) return no_window(desc->title, "no font to size it by");

    // **NO COMPOSITOR CHANNEL, NO WINDOW.** The pixels are this
    // process's own memory and the compositor gets at them only because
    // this grants it -- so without the beacon that names it, a window
    // would open, draw, present and never appear. Refusing here is the
    // loud version of that, and it is what stage 6 does anyway: no
    // compositor, no window.
    if (comp_pid() <= 0) return no_window(desc->title, "no desktop is running");
    uui_popup_set_provider(&g_popup_ops, a);
    if (desc->on_tick && !(desc->flags & UAPP_POLL))
        a->tick_ms = desc->tick_ms ? desc->tick_ms : UAPP_TICK_DEFAULT_MS;
    // A TOOLTIP RIDES A TICK (ui/uui_toolbar.h), and an app with on_command
    // and no on_tick of its own still has a toolbar's to show.
    else if (uapp_cmd_wants_tick(desc) && !(desc->flags & UAPP_POLL))
        a->tick_ms = desc->tick_ms ? desc->tick_ms : UAPP_TIP_TICK_MS;
    if (desc->flags & UAPP_NO_TOPLEVEL) {
        if (desc->on_start) desc->on_start(a);
        *out = a;
        return 1;
    }
    if (!open_toplevel(a, 1)) return 0;
    *out = a;
    return 1;
}

// How long one park lasts before the loop looks around. Not a cadence
// anything is delivered on -- an event wakes it at once -- but the
// interval at which a client with nothing to do notices the compositor
// has died (uchan_client_server_alive), which is what a WIN_EV_CLOSE
// from the kernel used to say.
#define UAPP_WAIT_MS 500

// The next event: a post from this process's own worker first, then the
// compositor's inbox. Returns 1 with `ev` filled, 0 when both are empty.
// TURNS, when both have one: a worker that posts faster than this thread
// handles them would otherwise keep the compositor's input waiting --
// w16 playing a program's recorded pointer moves held a click back until
// the demonstration paused.
static int next_event(struct win_event *ev) {
    static int post_last;
    int a0, a1;
    if (post_last && uchan_client_pending(&g_wmchan)) {
        post_last = 0;
        if (uchan_client_recv(&g_wmchan, ev, sizeof *ev)) return 1;
    }
    if (post_take(&a0, &a1)) {
        post_last = 1;
        memset(ev, 0, sizeof *ev);
        ev->type = WIN_EV_USER;
        ev->window = g_app.window;
        ev->a = a0;
        ev->b = a1;
        return 1;
    }
    return uchan_client_recv(&g_wmchan, ev, sizeof *ev);
}

// THE DESKTOP IS GONE when its beacon is: a dead compositor's is
// unlinked with it, so this is the close it can no longer ask for. Asked
// ONCE -- ASKED, not destroyed, the same courtesy the desktop extends
// when it is alive; an app that refuses lingers with no window, which is
// a leak and not a fault, and is what it asked for. 1 when that quit it.
//
// FIRST THE NEXT DESKTOP IS WAITED FOR (uapp_reattach.c), and the windows
// go on there; -1 then says a frame is owed.
int g_gone_asked;
static int compositor_gone(struct uapp *a) {
    if (g_gone_asked || uchan_client_server_alive(&g_wmchan)) return 0;
    if (uapp_reattach(a)) return a->running ? -1 : 1;
    g_gone_asked = 1;
    ulog("uapp: the compositor is gone -- asked to close\n");
    struct win_event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = WIN_EV_CLOSE;
    ev.window = a->window;
    g_close_synth = 1;
    dispatch(a, &ev);
    g_close_synth = 0;
    return !a->running;
}

static const char *g_diag_name;
static int (*g_diag_answer)(const struct diag_msg *ask, char *out, int cap);

void uapp_serve_diag(const char *name, int (*answer)(const struct diag_msg *ask, char *out, int cap)) {
    g_diag_name = name;
    g_diag_answer = answer;
    udiag_serve(name, answer);   // claimed now
}

// Is there a frame to draw, in a window already on the screen? Before its
// first one the main window's is not hurried, nor any other's then.
static int frame_owed(const struct uapp *a) {
    if (a->has_top && !a->shown) return 0;
    if (a->has_top && (a->top.dirty || a->top.part)) return 1;
    for (int i = 1; i < g_nslots; i++)
        if (DLG(i).top.slot && SURF(i).busy_seq[SURF(i).front] && (DLG(i).top.dirty || DLG(i).top.part || DLG(i).top.menu)) return 1;
    return 0;
}

int uapp_pump(struct uapp *a, int timeout_ms) {
    struct win_event ev;
    static uint32_t dropped_seen;

    if (!a->running) return -1;
    // HERE TOO, not only after a park: a program kept busy never parks, and
    // is the one most worth asking.
    if (g_diag_name) udiag_serve(g_diag_name, g_diag_answer);
    // ONCE A PARK'S LENGTH APART, whatever the timeout: a program that
    // polls, or waits less than a park (a game's 16 ms frame), never sits
    // through the silent wait whose end checks below.
    static uint64_t checked_ms;
    uint64_t now_ms = sys_monotonic_ns() / 1000000ull;
    if (now_ms - checked_ms >= UAPP_WAIT_MS) {
        checked_ms = now_ms;
        int gone = compositor_gone(a);
        if (gone > 0) return -1;
        if (gone < 0) timeout_ms = 0;
    }
    if (timeout_ms != 0) {
        // A bounded wait (the step API's) ends at its deadline as a tick
        // or a caret flip would; -1 is uapp_run()'s park, which has none.
        uint64_t deadline = timeout_ms > 0
            ? sys_monotonic_ns() / 1000000ull + (uint64_t)timeout_ms : 0;
        for (;;) {
            // BEFORE the look at the posts: a worker's post landing after
            // it moves this, and the park below returns at once.
            uint32_t mark = uchan_client_mark(&g_wmchan);
            if (uchan_client_pending(&g_wmchan) || g_post_head != g_post_tail) break;
            // ONE FRAME while something animates (ui/uui_anim.h), the
            // long park otherwise -- and the frame's wake is not "a whole
            // wait with nobody there", so the liveness check below stays
            // on the long one.
            int animating = uui_anim_pending();
            int wait = animating ? UUI_ANIM_FRAME_MS : UAPP_WAIT_MS;
            // A drawn caret's next flip (ui/uui_caret.h) shortens the
            // park like a frame does; it asks for nothing once solid.
            int caret = uui_caret_wait_ms();
            if (caret == 0) {
                // Which surface drew the caret is not recorded, so all
                // of them repaint -- two frames a second, for ten seconds.
                a->top.dirty = 1;
                for (int i = 0; i < g_nslots; i++)
                    if (DLG(i).top.slot) DLG(i).top.dirty = 1;
                break;
            }
            if (caret > 0 && caret < wait) wait = caret;
            int left = -1;
            if (deadline) {
                uint64_t now = sys_monotonic_ns() / 1000000ull;
                if (now >= deadline) break;
                left = (int)(deadline - now);
                if (left < wait) wait = left;
            }
            // A tick kept HERE (the server declined the timer) is one
            // more deadline the park must not outlast.
            int tick = -1;
            if (a->tick_local) {
                uint64_t now = sys_monotonic_ns() / 1000000ull;
                tick = a->tick_due_ms > now ? (int)(a->tick_due_ms - now) : 0;
                if (tick == 0) break;
                if (tick < wait) wait = tick;
            }
            uchan_client_wait_since(&g_wmchan, mark, wait);
            if (g_diag_name) udiag_serve(g_diag_name, g_diag_answer);
            if (uchan_client_pending(&g_wmchan) || g_post_head != g_post_tail) break;
            if (animating) break;
            if (wait == tick) break;       // a tick is due
            if (wait == left) break;       // the caller's deadline
            if (wait == caret) continue;   // the flip, not a silent server
            // Nothing arrived in a whole wait: is anyone still there to send?
            int gone = compositor_gone(a);
            if (gone > 0) return -1;
            if (gone < 0) break;
        }
    }
    // Drain everything queued, blocking or not: one wake often carries
    // several events, and handling them together is what makes the
    // single coalesced present below correct rather than laggy.
    // **BUT NOT FOR EVER ONCE A FRAME IS OWED.** Motion that arrives as
    // fast as it is handled never empties the queue, and a paint stroke
    // drew nothing until the hand stopped; after a frame's worth of
    // events the frame goes out, and the rest are handled after it.
    unsigned long long drain_from = sys_monotonic_ns();
    int handled = 0;
    while (a->running && next_event(&ev)) {
        dispatch(a, &ev);
        handled++;
        owed_release(a);
        // Not before the FIRST frame: what a window does as it opens --
        // made, then sized, then fullscreen -- is handled whole, or the
        // compositor is shown an interim size.
        if (frame_owed(a) && sys_monotonic_ns() - drain_from > 16000000ull) break;
    }

    // A widget asked for another frame from its last draw: paint every
    // surface, since nothing says which one it was on. Only while
    // something moves, so the over-paint is bounded by the motion.
    if (uui_anim_take()) {
        a->top.dirty = 1;
        for (int i = 0; i < g_nslots; i++)
            if (DLG(i).top.slot) DLG(i).top.dirty = 1;
    }

    // Input the inbox could not hold went missing, and that is worth
    // one line per rise: a client that sees this is not keeping up.
    uint32_t dropped = uchan_client_dropped(&g_wmchan);
    if (dropped != dropped_seen) {
        ulogf("uapp: %u event(s) dropped -- the loop is behind\n", (unsigned)(dropped - dropped_seen));
        dropped_seen = dropped;
    }

    uapp_taskbar_sync(a);
    flush(a);
    // AND THE DIALOG WINDOWS, in slot order. Separate from the popup
    // pass inside present(): a popup is drawn by the widget that owns it
    // during the toplevel's own frame, while a dialog has its own
    // content and paints itself.
    for (int i = 1; i < g_nslots; i++)
        if (DLG(i).top.slot) dlg_flush(&DLG(i));
    // A sync is answered once nothing is left to draw: a frame held for a
    // free buffer, or a fullscreen's first, keeps it owed until it goes out
    // -- and once the program is IDLE (uapp_work_begin()): a worker's
    // result still to post is a frame still to come. A program with no
    // toplevel (UAPP_NO_TOPLEVEL: SDL, w16) never clears the toplevel's
    // dirty flag, since flush() has nothing to present it on; only its
    // dialog slots count.
    if (g_sync_owed && (!a->has_top || (!a->top.dirty && !a->top.part)) && idle()) {
        int clean = 1;
        for (int i = 1; i < g_nslots; i++)
            if (DLG(i).top.slot && (DLG(i).top.dirty || DLG(i).top.part || DLG(i).top.menu)) clean = 0;
        if (clean) {
            wmchan_send(WIN_REQ_SYNC_DONE, a->window, (int)g_sync_owed, 0, 0, 0);
            g_sync_owed = 0;
        }
    }
    return a->running ? handled : -1;
}

int uapp_close(struct uapp *a) {
    for (int i = 1; i < g_nslots; i++)
        if (SURF(i).used) popup_close(0, i);
    if (a->has_top) wmchan_send(WIN_REQ_DESTROY, a->window, 0, 0, 0, 0);
    return a->status;
}

int uapp_run(const struct uapp_desc *desc) {
    struct uapp *a;

    // Already running? Its window has been raised; this copy's whole
    // job is done. Exit 0 -- the user asked for the app and got it, so
    // the launch SUCCEEDED, and reporting a failure here would put an
    // error in the log for the case that works.
    if (activate_existing(desc)) return 0;

    // Before any window exists: a refusal leaves nothing on screen.
    if (desc->widgets && desc->widget_count > 0) {
        struct uui_router probe;
        uui_router_init(&probe, desc->widgets, desc->widget_count);
        if (!ids_unique(&probe, desc->title)) return 1;
        if (!buttons_heard(&probe, desc->on_action || desc->on_command, desc->title)) return 1;
    }

    if (!uapp_open(&a, desc)) return 1;

    if (desc->on_tick && (desc->flags & UAPP_POLL)) {
        // UAPP_POLL: on_tick on every pass, and the loop never blocks.
        // The yield is politeness, not a workaround: a client doing real
        // work every frame would otherwise take its whole timeslice and
        // make the desktop feel sticky.
        while (a->running) {
            if (a->poll_paused) {   // nothing to animate: wait like any app
                if (uapp_pump(a, -1) < 0) break;
                continue;
            }
            if (desc->on_tick(a)) a->top.dirty = 1;
            if (uapp_cmd_tick(a)) a->top.dirty = 1;
            if (uapp_pump(a, 0) < 0) break;
            sys_yield();
        }
    } else if (a->tick_ms && !a->timer_armed) {
        // THE SERVER DECLINED THE TIMER: the same rate, kept here, in the
        // same blocking wait (uapp_pump() parks no longer than the next
        // tick). Never the polling loop -- that is UAPP_POLL's alone.
        a->tick_local = 1;
        a->tick_due_ms = sys_monotonic_ns() / 1000000ull + a->tick_ms;
        while (a->running) {
            uint64_t now = sys_monotonic_ns() / 1000000ull;
            int ticked = now >= a->tick_due_ms;
            if (ticked) {
                a->tick_due_ms = now + a->tick_ms;
                if (desc->on_tick && desc->on_tick(a)) a->top.dirty = 1;
                if (uapp_cmd_tick(a)) a->top.dirty = 1;
            }
            // PAINTED BEFORE THE NEXT PARK: uapp_pump() waits first and
            // paints after, so what a tick drew came out at the next one.
            if (uapp_pump(a, ticked ? 0 : -1) < 0) break;
        }
    } else {
        while (uapp_pump(a, -1) >= 0) { }
    }

    return uapp_close(a);
}
