// uapp's layout log and the widget map `gui probe` reads -- see
// ui/uapp_internal.h for where the rest of uapp is.
#include "ui/uapp_internal.h"
#include "ui/uui_scrollbar.h"   // the thumbs a frame drew
#include "base/ugrow.h"
#include <stdlib.h>
#include "base/uappend.h"

// Fill a request's `text` from a NUL-terminated string, truncating to
// fit. Shared by the title and the app id -- both ride that one field
// (never at the same time) and both truncate rather than fail.
static void copy_text(char *dst, const char *src) {
    int i = 0;
    for (; src && src[i] && i < WIN_TITLE_LEN - 1; i++) dst[i] = src[i];
    dst[i] = '\0';
}

// --- the layout log ---------------------------------------------------
//
// **OFF UNLESS A TEST TURNS IT ON, AND DEDUPED WHEN IT IS.** This is the
// "log my geometry so a test can drive me by asking, not by guessing
// pixels" report, and it used to be written on EVERY FRAME,
// unconditionally, to the kernel log. Nine apps do it. The result was
// that `dmesg` on a machine with a window open was mostly one app
// repeating itself -- and `dmesg -w` was a FEEDBACK LOOP: printing a
// line moved the Terminal's caret, which redrew, which logged the new
// caret, which printed a line.
//
// `desktop.layout_log` gates it, off by default, the same call
// `kernel.kbdtap` makes: the cost of recording is trivial, and the
// default is about what the machine SHOWS.
//
// READ ONCE, at first use. A test sets the setting before launching the
// app it intends to watch, which tools/lib/gui_debug.py's enter_gui() does
// for every tool at once. Re-reading per frame would put a syscall on
// the draw path to answer a question whose answer does not change
// during a run.
static int g_layout_log = -1;   // -1 = not yet asked

int layout_log_enabled(void) {
    if (g_layout_log < 0) {
        // The qualified name: identity is (namespace, name), and the
        // namespace is the registered name of the file it lives in.
        //
        // **usetting_get(), NOT sys_setting().** This setting is
        // DECLARED in desktop.conf's [layout_log], so the
        // syscall -- which answers for the kernel's registry alone --
        // reads it as unset and silently turns layout logging off for
        // every GUI tool that depends on it. Fourteen of them failed at
        // once that way.
        char value[SETTING_ABI_VALUE_MAX];
        g_layout_log = (usetting_get("desktop.layout_log", value, sizeof value)
                        && value[0] == 'o' && value[1] == 'n') ? 1 : 0;
    }
    return g_layout_log;
}

// THE BLOCK A FRAME PRODUCES, held so it can be compared with the last
// one. Deduping LINE BY LINE would not work: an app logs several lines
// per frame, and each differs from the line before it, so nothing would
// ever match. What repeats is the whole block, which is exactly what an
// idle window emits over and over.
//
// **AN OVERFLOW SAYS SO.** Dropping what does not fit is silent, and
// what it drops is whatever an app logs LAST -- so a test asserting on
// those lines reads a working app as broken (it did). The marker's room
// is reserved so it cannot itself be the line that will not fit, and it
// goes INSIDE the block so the dedupe covers it: outside, it would
// print every frame.
#define LAYOUT_BLOCK_MAX 8192
#define LAYOUT_BLOCK_MARK "uapp: layout log TRUNCATED -- raise LAYOUT_BLOCK_MAX\n"
#define LAYOUT_BLOCK_USABLE (LAYOUT_BLOCK_MAX - (int)sizeof(LAYOUT_BLOCK_MARK))
static char g_block[LAYOUT_BLOCK_MAX];
static int  g_block_len;
static int  g_block_over;
// THE DEDUPE IS PER SURFACE. A dialog window draws its own frame after
// the toplevel's, so one shared "previous block" would see two different
// reports alternating and never match -- the dedupe would be off exactly
// when two windows are open. Source 0 is the toplevel, 1 any dialog.
#define LAYOUT_LOG_SOURCES 2
static char g_block_prev[LAYOUT_LOG_SOURCES][LAYOUT_BLOCK_MAX];
static int  g_block_prev_len[LAYOUT_LOG_SOURCES];

// The formatted form, which is what every app's own report uses. It
// exists so those lines go through the SAME gate and the same per-frame
// dedupe as the widget walk -- a line written straight to ulogf() is
// one this cannot suppress, and it was about twenty such lines a frame
// that made `dmesg` useless.
void uapp_logf_layout(const char *fmt, ...) {
    if (!layout_log_enabled()) return;
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    uapp_log_layout_line(line);
}

int uapp_layout_log_on(void) { return layout_log_enabled(); }

void uapp_log_layout_line(const char *line) {
    if (!layout_log_enabled()) return;
    for (const char *p = line; *p; p++) {
        if (g_block_len >= LAYOUT_BLOCK_USABLE) { g_block_over = 1; return; }
        g_block[g_block_len++] = *p;
    }
}

// Called by the draw path once the app has finished. Emits the block
// only if it differs from the previous frame's.
void layout_log_flush(int src) {
    if (!g_layout_log || !g_block_len) { g_block_len = g_block_over = 0; return; }
    char *prev = g_block_prev[src];
    int *prev_len = &g_block_prev_len[src];
    if (g_block_over) {
        for (const char *p = LAYOUT_BLOCK_MARK; *p; p++) g_block[g_block_len++] = *p;
        g_block_over = 0;
    }
    int same = (g_block_len == *prev_len);
    for (int i = 0; same && i < g_block_len; i++)
        if (g_block[i] != prev[i]) same = 0;
    if (!same) {
        g_block[g_block_len] = '\0';
        ulog(g_block);
        for (int i = 0; i < g_block_len; i++) prev[i] = g_block[i];
        *prev_len = g_block_len;
    }
    g_block_len = 0;
}

// The layout walk (ui/uui_describe.h has the vocabulary). Every NAMED
// item with a `bounds` op gets `<prefix>: layout <name> x y w h`, then
// whatever its `describe` op adds; containers are entered through
// `children`, so a widget inside a scroll view or a splitter is reported
// like any other. Content-relative; a test adds the window's content
// origin. Unnamed and hidden items are skipped -- a name is what says
// "a test may want this".
static void describe_line(void *ctx, const char *line) {
    (void)ctx;
    uapp_log_layout_line(line);
}

// --- a drag's cost, one line at its release ------------------------------
//
// **EVERY MOTION OF A HELD BUTTON IS ONE on_widget CALL** (a thumb, a column
// border, a slider), and an app that reads files there falls behind the
// pointer while every check of where the drag ENDED passes
// (docs/conventions/gui-testing.md, "A DRAG IS ONE `on_widget` CALL PER
// MOTION"). So each held motion is timed whole -- the widgets' own drag, the
// app's on_widget and on_motion -- and the release logs ONE line: never one
// per motion, which would outrun the log it is evidence in. Only under the
// layout log, like everything else here a test reads.
// **THE MEDIAN IS THE VERDICT, NOT THE WORST**: under TCG the first motion
// through new code pays for translating it, and a healthy browser drag
// showed one 14 ms motion among 23 of 50 us.
struct drag_rec g_drag_rec;
struct paint_stat g_paint_stat;

void paint_stat_add(unsigned long long ns, unsigned long long px, int partial) {
    g_paint_stat.frames++;
    g_paint_stat.partial += partial != 0;
    g_paint_stat.ns += ns;
    g_paint_stat.px += px;
    if (ns > g_paint_stat.worst_ns) g_paint_stat.worst_ns = ns;
}

void drag_rec_press(void) {
    unsigned *us = g_drag_rec.us;
    int cap = g_drag_rec.us_cap;
    memset(&g_drag_rec, 0, sizeof g_drag_rec);
    g_drag_rec.us = us;
    g_drag_rec.us_cap = cap;
    g_drag_rec.on = layout_log_enabled();
    g_drag_rec.p0 = g_paint_stat;
}

void drag_rec_motion(unsigned long long ns) {
    int i = g_drag_rec.motions;
    if (!UGROW(g_drag_rec.us, g_drag_rec.us_cap, i + 1)) return;   // uncounted, not a hole
    g_drag_rec.us[i] = (unsigned)(ns / 1000);
    g_drag_rec.motions++;
    g_drag_rec.total_ns += ns;
    if (ns > g_drag_rec.worst_ns) g_drag_rec.worst_ns = ns;
}

static int by_value(const void *a, const void *b) {
    unsigned x = *(const unsigned *)a, y = *(const unsigned *)b;
    return x < y ? -1 : x > y;
}

// ...and THE FRAMES IT DREW, since an event handled in 50 us can still
// owe a whole-window repaint per motion. The second line is the process's
// running total at every release, so a tool brackets anything (a hover
// sweep) between two clicks and subtracts.
void drag_rec_release(void) {
    int n = g_drag_rec.motions;
    const struct paint_stat *p = &g_paint_stat, *q = &g_drag_rec.p0;
    if (g_drag_rec.on && n) {
        qsort(g_drag_rec.us, (size_t)n, sizeof *g_drag_rec.us, by_value);
        ulogf("uapp: drag pid %d: %d motions, %d on_widget calls, median %u us, worst %u us, total %u us;"
              " %u frames, %u partial, paint %u us, %llu kpx\n",
              sys_getpid(), n, g_drag_rec.told, g_drag_rec.us[n / 2],
              (unsigned)(g_drag_rec.worst_ns / 1000), (unsigned)(g_drag_rec.total_ns / 1000),
              p->frames - q->frames, p->partial - q->partial, (unsigned)((p->ns - q->ns) / 1000),
              (p->px - q->px) / 1000);
    }
    if (g_drag_rec.on)
        ulogf("uapp: paint pid %d: %u frames, %u partial, %llu us, worst %llu us, %llu kpx\n",
              sys_getpid(), p->frames, p->partial, p->ns / 1000, p->worst_ns / 1000, p->px / 1000);
    g_drag_rec.on = 0;
}

// --- where the thumbs are, once the frame has settled ---------------------
//
// The thumbs a WHOLE frame drew (ui/uui_scrollbar.h), content-relative, as
// one line -- and only when they differ from the last line and the frame is
// a settled one: not while a button is held (a thumb drag would log every
// frame) nor while something animates (a smooth scroll moves the thumb each
// frame). The first settled frame always logs, `0` when there is no bar, so
// a test can tell "no thumb" from "no report".
static char *g_thumbs_prev;
static int g_thumbs_prev_cap;

void thumbs_log(void) {
    const struct uui_thumb_rec *r;
    int n = uui_scrollbar_record_end(&r);
    if ((g_btn_held & 0x1) || uui_anim_pending()) return;
    struct k_text t;
    uappend_grow(&t);
    k_append(&t, "uapp: thumbs pid %d: %d", sys_getpid(), n);
    for (int i = 0; i < n; i++)
        k_append(&t, "%s%c %d %d %d %d in %d %d", i ? ", " : " -- ", r[i].horiz ? 'h' : 'v', r[i].x, r[i].y,
                 r[i].w, r[i].h, r[i].track, r[i].track_len);
    k_append(&t, "\n");
    int len = (int)t.len;
    char *line = uappend_take(&t);
    if (!line) return;
    if (!g_thumbs_prev || strcmp(line, g_thumbs_prev)) {
        ulog(line);
        if (UGROW(g_thumbs_prev, g_thumbs_prev_cap, len + 1)) memcpy(g_thumbs_prev, line, (size_t)len + 1);
    }
    free(line);
}

// --- the widget map the compositor answers `gui probe` from ----------
//
// **THE COMPOSITOR CANNOT SEE INSIDE A WINDOW**, so a test could ask it
// what window and what chrome were under a point and never what CONTROL
// was. The client exports its own map instead -- AT-SPI's shape, which
// is also what uui_describe.h is modelled on (abi/win_proto.h's
// WIN_REQ_WIDGET has the reasoning).
//
// SENT ONLY WHEN IT CHANGES. The walk runs every frame because it is a
// few dozen pointer derefs and no formatting; what it produces is
// compared against the last set and the messages go out only on a
// difference, which in practice is a resize or a layout swap. That is
// what keeps this off the per-frame cost of an app that redraws
// constantly, and out of the LOG -- the string-building layout log is
// still opt-in behind `desktop.layout_log`, and deliberately separate.
struct wmap_entry { char name[WIN_TITLE_LEN]; int x, y, w, h; };
static struct wmap_entry g_wmap[WIN_WIDGET_MAX];
static int g_wmap_n;
static struct wmap_entry g_wmap_sent[WIN_WIDGET_MAX];
static int g_wmap_sent_n = -1;   // -1: nothing sent yet, so the first
                                 // walk always reports

static void wmap_add(const char *name, int x, int y, int w, int h) {
    if (g_wmap_n >= WIN_WIDGET_MAX) return;
    struct wmap_entry *e = &g_wmap[g_wmap_n++];
    copy_text(e->name, name);
    e->x = x; e->y = y; e->w = w; e->h = h;
}

// A widget reachable both through `.layout` and through `.widgets` (the
// usual shape: the tree draws it, the flat list routes it) is reported
// ONCE -- the second sighting is skipped, not re-logged.
#define LOG_SEEN_MAX 128
static const void *g_log_seen[LOG_SEEN_MAX];
int g_log_seen_n;

static int log_seen(const void *w) {
    for (int i = 0; i < g_log_seen_n; i++) if (g_log_seen[i] == w) return 1;
    if (g_log_seen_n < LOG_SEEN_MAX) g_log_seen[g_log_seen_n++] = w;
    return 0;
}

// CONTROLS SIDE BY SIDE ARE ONE HEIGHT (docs/gui-guidelines.md): two of the
// same list that share a top, a bottom or a middle, and not both edges, are
// said by name, and gui_regress.py fails the tool that saw it. One a list.
static const struct uui_item *one_line_at(const struct uui_item *it, int *y, int *h) {
    int x, w;
    if (it->hidden || (it->flags & UUI_UNEVEN_OK) || !it->ops || !it->ops->one_line || !it->ops->bounds) return 0;
    it->ops->bounds(it->widget, &x, y, &w, h);
    return w > 0 && *h > 0 ? it : 0;
}

static void uneven_row(const char *prefix, const struct uui_item *items, int count) {
    int ay, ah, by, bh;
    for (int i = 0; i < count; i++) {
        const struct uui_item *a = one_line_at(&items[i], &ay, &ah), *b;
        for (int k = i + 1; a && k < count; k++) {
            if (!(b = one_line_at(&items[k], &by, &bh)) || ah == bh) continue;
            int mid = (2 * ay + ah) - (2 * by + bh);
            if (ay != by && ay + ah != by + bh && (mid < -2 || mid > 2)) continue;
            uapp_logf_layout("uapp: uneven row in %s: %s (id %d) %d px, %s (id %d) %d px\n", prefix,
                             a->name ? a->name : "?", a->id, ah, b->name ? b->name : "?", b->id, bh);
            return;
        }
    }
}

void log_items(const char *prefix, struct uui_item *items, int count) {
    uneven_row(prefix, items, count);
    for (int i = 0; i < count; i++) {
        struct uui_item *it = &items[i];
        if (it->hidden || !it->ops) continue;
        if (it->name && it->ops->bounds && !log_seen(it->widget)) {
            int x, y, w, h;
            it->ops->bounds(it->widget, &x, &y, &w, &h);
            char line[96];
            snprintf(line, sizeof line, "%s: layout %s %d %d %d %d\n",
                     prefix, it->name, x, y, w, h);
            uapp_log_layout_line(line);
            if (it->ops->describe) {
                struct uui_describe d = { describe_line, 0, prefix, it->name };
                it->ops->describe(it->widget, &d);
            }
        }
        if (it->ops->children) {
            int n = 0;
            struct uui_item *sub = it->ops->children(it->widget, &n);
            if (sub) log_items(prefix, sub, n);
        }
    }
}

static void wmap_items(struct uui_item *items, int count) {
    for (int i = 0; i < count; i++) {
        struct uui_item *it = &items[i];
        if (it->hidden || !it->ops) continue;
        if (it->name && it->ops->bounds && !log_seen(it->widget)) {
            int x, y, w, h;
            it->ops->bounds(it->widget, &x, &y, &w, &h);
            wmap_add(it->name, x, y, w, h);
        }
        if (it->ops->children) {
            int n = 0;
            struct uui_item *sub = it->ops->children(it->widget, &n);
            if (sub) wmap_items(sub, n);
        }
    }
}

void wmap_forget(void) { g_wmap_sent_n = -1; }

// Walk, compare, and report only a change. Called from the draw path.
void wmap_sync(struct uapp *a) {
    const struct uapp_desc *d = a->desc;
    if (!d) return;
    g_wmap_n = 0;
    g_log_seen_n = 0;
    if (d->layout) {
        struct uui_item root = { .ops = &uui_layout_ops, .widget = (void *)d->layout };
        wmap_items(&root, 1);
    }
    if (d->widgets && d->widget_count) wmap_items(d->widgets, d->widget_count);

    int same = (g_wmap_n == g_wmap_sent_n);
    for (int i = 0; same && i < g_wmap_n; i++) {
        const struct wmap_entry *x = &g_wmap[i], *y = &g_wmap_sent[i];
        if (x->x != y->x || x->y != y->y || x->w != y->w || x->h != y->h ||
            strcmp(x->name, y->name) != 0) same = 0;
    }
    if (same) return;

    wmchan_send(WIN_REQ_WIDGET_RESET, a->window, WIN_WIDGET_BUFFERED, 0, 0, 0);
    for (int i = 0; i < g_wmap_n; i++) {
        const struct wmap_entry *e = &g_wmap[i];
        wmchan_send(WIN_REQ_WIDGET, a->window, e->x, e->y,
                    WIN_WIDGET_WH(e->w, e->h), e->name);
        g_wmap_sent[i] = *e;
    }
    wmchan_send(WIN_REQ_WIDGET_COMMIT, a->window, g_wmap_n, 0, 0, 0);
    g_wmap_sent_n = g_wmap_n;
}

void uapp_log_widget(struct uapp *a, const char *prefix, const char *name,
                     const struct uui_widget_ops *ops, const void *widget) {
    (void)a;
    if (!layout_log_enabled() || !ops || !ops->bounds) return;
    int x, y, w, h;
    ops->bounds(widget, &x, &y, &w, &h);
    char line[96];
    snprintf(line, sizeof line, "%s: layout %s %d %d %d %d\n", prefix, name, x, y, w, h);
    uapp_log_layout_line(line);
    if (ops->describe) {
        struct uui_describe d = { describe_line, 0, prefix, name };
        ops->describe(widget, &d);
    }
}

void uapp_log_layout(struct uapp *a, const char *prefix) {
    if (!layout_log_enabled()) return;
    g_log_seen_n = 0;
    if (a->desc->layout) log_items(prefix, a->desc->layout->items, a->desc->layout->count);
    if (a->top.router.count) log_items(prefix, a->top.router.items, a->top.router.count);
    // The shared edit menu, while it is up: its rows, by the same
    // describe lines any menu reports (ui/uui_editmenu.h).
    if (a->top.router.extra && (uui_editmenu_is_open() || uui_ctxmenu_is_open())) log_items(prefix, a->top.router.extra, 1);
}

