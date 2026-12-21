// See toasts.h.
//
// ONE SURFACE PER CARD, made at start and hidden between cards, as Start's
// is: a card waits for a frame, not for a window. A surface keeps its card
// while the card is published -- toywm hides it the moment a card goes, and
// names nothing here; this hears it from the view.
#include "toasts.h"
#include "ui/utoast.h"
#include "base/unotifyview.h"
#include "media/uimg.h"
#include "rt/sys.h"
#include "win_proto.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SLOTS NOTIFY_VIEW_TOASTS

struct slot {
    struct uapp_window *win;
    uint32_t id;                    // the card it shows, 0 for none
    struct notify_view_toast t;     // as last read
    uint32_t *thumb;                // a picture card's picture, t.thumb_w x t.thumb_h
    int loading, no_picture;
};

static struct uapp *g_app;
static struct slot g_slot[SLOTS];
static struct notify_view g_v;      // the history comes with it: too big for the stack

static struct slot *slot_of(struct uapp_window *w) {
    for (int i = 0; i < SLOTS; i++) if (g_slot[i].win == w) return &g_slot[i];
    return 0;
}

static struct slot *slot_showing(uint32_t id) {
    for (int i = 0; id && i < SLOTS; i++) if (g_slot[i].id == id) return &g_slot[i];
    return 0;
}

static void forget(struct slot *s) {
    free(s->thumb);
    s->thumb = 0;
    s->id = 0;
    s->loading = s->no_picture = 0;
}

static void on_draw(struct uapp_window *w, struct uapp_draw *d) {
    struct slot *s = slot_of(w);
    if (s && s->id) utoast_draw(d->surface, &s->t, s->thumb, (int64_t)sys_monotonic_ns());
}

// THE CARD NAMED BEFORE ITS FRAME, and the surface sized to it after: the
// compositor shows the frame that follows the name.
static void show(struct slot *s) {
    int w, h, r[5][4];
    utoast_size(&s->t, &w, &h);
    utoast_layout(&s->t, r);
    uapp_shell_toast(s->win, s->id, r);
    if (w != uapp_window_width(s->win) || h != uapp_window_height(s->win)) uapp_window_resize(s->win, w, h);
    uapp_window_redraw(s->win);
}

// --- a picture card's picture, off the loop -----------------------------------

struct pic_job {
    uint32_t id;
    int w, h;
    char path[NOTIFY_TOAST_PATH_MAX];
    struct uimg out;
};

static int pic_run(void *arg) {
    struct pic_job *j = arg;
    struct uimg full;
    memset(&full, 0, sizeof full);
    if (uimg_load(j->path, &full) != 0) return -1;
    int rc = uimg_scale(&full, j->w, j->h, &j->out);
    uimg_free(&full);
    return rc;
}

static void pic_done(struct uapp *a, int rc, int err, void *arg) {
    (void)a; (void)err;
    struct pic_job *j = arg;
    struct slot *s = slot_showing(j->id);
    if (s) {
        s->loading = 0;
        if (rc == 0 && j->out.px && j->out.w == s->t.thumb_w && j->out.h == s->t.thumb_h) {
            s->thumb = j->out.px;
            j->out.px = 0;
        } else {
            s->no_picture = 1;   // a card without one, as a file that will not decode was
            s->t.thumb_w = s->t.thumb_h = 0;
        }
        show(s);
    }
    uimg_free(&j->out);
    free(j);
}

static int load_picture(struct slot *s) {
    struct pic_job *j = calloc(1, sizeof *j);
    if (!j) return 0;
    j->id = s->id;
    j->w = s->t.thumb_w;
    j->h = s->t.thumb_h;
    strncpy(j->path, s->t.path, sizeof j->path - 1);
    if (uapp_run_then(g_app, pic_run, j, pic_done) != 0) { free(j); return 0; }
    s->loading = 1;
    return 1;
}

// --- what the compositor published ---------------------------------------------

static int in_view(uint32_t id) {
    for (uint32_t i = 0; i < g_v.ntoasts; i++) if (g_v.t[i].id == id) return 1;
    return 0;
}

// The shell is the compositor's child (toywm's wm_shell.c starts it).
// A READ THAT FAILS CHANGES NOTHING: zeroed, it would hide every card.
static void reconcile(void) {
    if (!notify_view_read((int)getppid(), &g_v)) return;
    static const int NONE[5][4];
    for (int i = 0; i < SLOTS; i++) {
        struct slot *s = &g_slot[i];
        if (!s->id || in_view(s->id)) continue;
        forget(s);
        uapp_shell_toast(s->win, 0, NONE);
    }
    for (uint32_t k = 0; k < g_v.ntoasts; k++) {
        const struct notify_view_toast *t = &g_v.t[k];
        struct slot *s = slot_showing(t->id);
        if (!s) {
            for (int i = 0; i < SLOTS && !s; i++) if (g_slot[i].win && !g_slot[i].id) s = &g_slot[i];
            if (!s) continue;
            s->id = t->id;
        }
        s->t = *t;
        if (s->no_picture) s->t.thumb_w = s->t.thumb_h = 0;
        // A PICTURE CARD WAITS FOR ITS PICTURE: it goes up whole.
        if ((t->flags & NOTIFY_TOAST_PICTURE) && t->thumb_w > 0 && !s->thumb && !s->no_picture) {
            if (s->loading || load_picture(s)) continue;
            s->no_picture = 1;
            s->t.thumb_w = s->t.thumb_h = 0;
        }
        show(s);
    }
}

int toasts_event(const struct win_event *ev) {
    if (ev->type != WIN_EV_SHELL_NEWS || ev->a != WIN_SHELL_NEWS_TOASTS) return 0;
    reconcile();
    return 1;
}

void toasts_setting_changed(void) {
    for (int i = 0; i < SLOTS; i++) if (g_slot[i].id && !g_slot[i].loading) show(&g_slot[i]);   // the font, the scale
}

int toasts_next_ms(void) {
    int ms = -1;
    for (int i = 0; i < SLOTS; i++) {
        if (!g_slot[i].id || g_slot[i].loading) continue;
        int m = utoast_next_ms(&g_slot[i].t);
        if (m >= 0 && (ms < 0 || m < ms)) ms = m;
    }
    return ms;
}

void toasts_tick(void) {
    for (int i = 0; i < SLOTS; i++)
        if (g_slot[i].id && !g_slot[i].loading && utoast_next_ms(&g_slot[i].t) >= 0) uapp_window_redraw(g_slot[i].win);
}

void toasts_start(struct uapp *a) {
    g_app = a;
    struct notify_view_toast none;
    memset(&none, 0, sizeof none);
    int w, h;
    utoast_size(&none, &w, &h);
    for (int i = 0; i < SLOTS; i++)
        g_slot[i].win = uapp_window_open(a, &(struct uapp_window_desc){
            .title = "Pop-up", .w = w, .h = h, .shell = 3, .on_draw = on_draw,
        });
    reconcile();   // cards a shell before this one left up
}
