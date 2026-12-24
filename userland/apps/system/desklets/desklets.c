// THE DESKLET HOST: /bin/wm/system/desklets, the widgets on the desktop
// (docs/design/desklets-design.md). Spawned by toywm (wm_desklets.c) while
// there is a desklet, and restarted if it dies; toywm grants its windows the
// desklet layer and no one else's. One process for every desklet,
// plasmashell's shape: a plugin is /lib/desklets/<id>.so (ui/udesklet.h),
// described by /usr/share/desklets/<id>.desklet (base/udesklet_file.h).
//
// THE SAVED FILE is the person's half of /etc/desklets.conf (base/uconf.h:
// ~/.config/desklets.conf; root's is /etc's own), KDE's appletsrc: what is
// on the desktop, where, and each one's options, a `[desklet N]` each --
//
//   [desklet 1]
//   type=clock
//   x=930  y=24  w=320  h=128      (one key a line)
//   look=default
//   set.seconds=on
//
// rewritten whole on every change (ufile_replace()), never edited in place.
#include "desklets_internal.h"
#include "ui/uapp.h"
#include "ui/utheme.h"
#include "base/uconf.h"
#include "base/udatadir.h"
#include "base/ufile.h"
#include "base/usetting.h"
#include "base/upath.h"
#include "ui/unotify.h"
#include "rt/sys.h"
#include "base/ugrow.h"
#include "base/ulistdir.h"
#include "win_proto.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

// THE HOST SLEEPS UNTIL THE NEXT TICK ANY DESKLET ASKED FOR (arm_tick()).
#define TICK_SLACK_MS 5         // ticks this close share one wakeup
#define STEP_LOOK_MS  5000      // the longest sleep while a tick is due: a set clock is noticed
#define TICK_NONE_MS  3600000   // no desklet ticks

struct dk **g_dk;
int g_ndk;
static int g_cap;
struct udesklet_type *g_types;
int g_ntypes;
struct uapp *g_app;
// Each type's plugin once loaded, by the type -- a type installed after
// start (adopt_type()) is not in g_types, so this is a list, not an index.
static struct plug { const struct udesklet_type *t; const struct udesklet_plugin *p; } *g_plug;
static int g_nplug, g_plugcap;
// A SAVED DESKLET THAT DID NOT LOAD -- its type gone with a removed
// component, or a plugin that failed -- kept as it was and written back,
// so it comes back with its type and its number is never reused.
static struct orphan { int n; char *type; int x, y, w, h; struct dk_kv *kv; int nkv; } *g_orph;
static int g_norph, g_orphcap;
// A REMOVED DESKLET WHOSE UNDO NOTICE IS STILL UP (dk_remove()): not on the
// desktop or in the file, but its number and folder kept for an Undo.
static struct removed {
    int n;
    const struct udesklet_type *t;
    int x, y, w, h;
    struct dk_kv *kv;
    int nkv;
    uint32_t note;   // the notice's id
} *g_removed;
static int g_nremoved, g_removedcap;
static int g_adds;                                 // WIN_EV_DESKLET_ADDs handled
static char g_global_look[16] = "glass";           // desktop.desklets.look

int dk_margin(void) { return ugfx_px(10); }
int dk_radius(void) { return ugfx_px(10); }
int dk_pad(void) { return ugfx_px(14); }
int dk_btn(void) { return ugfx_px(30); }
int dk_strip_w(void) { return dk_btn() + ugfx_px(8); }
int dk_strip_h(void) { return DK_BTN_COUNT * (dk_btn() + ugfx_px(6)) - ugfx_px(6); }
int g_edit;

static uint64_t now_ms(void) { return sys_monotonic_ns() / 1000000ull; }

// --- options ----------------------------------------------------------------

const char *dk_get(const struct dk *k, const char *key) {
    for (int i = 0; i < k->nkv; i++)
        if (!strcmp(k->kv[i].key, key)) return k->kv[i].val;
    return 0;
}

void dk_set(struct dk *k, const char *key, const char *val) {
    for (int i = 0; i < k->nkv; i++)
        if (!strcmp(k->kv[i].key, key)) {
            char *v = strdup(val);
            if (!v) return;
            free(k->kv[i].val);
            k->kv[i].val = v;
            return;
        }
    struct dk_kv *kv = realloc(k->kv, (size_t)(k->nkv + 1) * sizeof *kv);
    if (!kv) return;
    k->kv = kv;
    kv[k->nkv].key = strdup(key);
    kv[k->nkv].val = strdup(val);
    if (!kv[k->nkv].key || !kv[k->nkv].val) { free(kv[k->nkv].key); free(kv[k->nkv].val); return; }
    k->nkv++;
}

static int look_of_word(const char *w) {
    if (w && !strcmp(w, "wallpaper")) return UDESKLET_WALLPAPER;
    if (w && !strcmp(w, "light")) return UDESKLET_LIGHT;
    return UDESKLET_GLASS;
}

int dk_look(const struct dk *k) {
    const char *own = dk_get(k, "look");
    if (own && strcmp(own, "default")) return look_of_word(own);
    return look_of_word(g_global_look);
}

void dk_apply_look(struct dk *k) {
    k->d.look = dk_look(k);
    if (k->d.look == UDESKLET_LIGHT) {
        k->d.ink = UTHEME_TEXT;
        k->d.ink_muted = utheme_current()->text_muted;
        k->d.accent = UTHEME_ACCENT;
    } else {
        k->d.ink = ugfx_rgb(255, 255, 255);
        k->d.ink_muted = ugfx_rgb(205, 209, 219);
        k->d.accent = ugfx_rgb(91, 143, 220);
    }
}

// --- the plugin's half of the host ------------------------------------------

static struct dk *dk_of_d(struct udesklet *d) { return (struct dk *)d->host_priv; }

void dk_redraw(struct dk *k) {
    if (!k->win) return;
    if (uapp_window_suspended(k->win)) k->owed = 1;
    else uapp_window_redraw(k->win);
}

static void on_suspend(struct uapp_window *w, int suspended) {
    struct dk *k = dk_of(w);
    if (!k || suspended || !k->owed) return;
    k->owed = 0;
    uapp_window_redraw(w);
}

// --- the ticks --------------------------------------------------------------

static int64_t wall_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts)) return 0;
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

// The wall clock's next whole multiple of `ms`, in monotonic ms. Rounded UP
// and the monotonic clock read last, so a tick never comes before the second
// it is for -- a clock read then would still say the old one.
static uint64_t next_due(unsigned ms) {
    uint64_t step = ms * 1000000ull, left = step - (uint64_t)wall_ns() % step;
    return (sys_monotonic_ns() + left + 999999) / 1000000;
}

// The app's timer, set for the first tick due -- and those just after it.
static void arm_tick(void) {
    uint64_t now = now_ms(), first = 0, at = 0;
    for (int i = 0; i < g_ndk; i++)
        if (g_dk[i]->tick_ms && (!first || g_dk[i]->tick_due < first)) first = g_dk[i]->tick_due;
    for (int i = 0; i < g_ndk; i++)
        if (g_dk[i]->tick_ms && g_dk[i]->tick_due <= first + TICK_SLACK_MS && g_dk[i]->tick_due > at)
            at = g_dk[i]->tick_due;
    uint64_t in = !first ? TICK_NONE_MS : at > now ? at - now : 1;
    if (first && in > STEP_LOOK_MS) in = STEP_LOOK_MS;
    uapp_set_tick(g_app, (unsigned)in);
}

// The clock was set, or a setting changed (the time zone may be it): a
// desklet that ticks once a minute is not left showing the old time for one.
static void slow_ticks_now(void) {
    for (int i = 0; i < g_ndk; i++)
        if (g_dk[i]->tick_ms > 1000) g_dk[i]->tick_due = now_ms();
    arm_tick();
}

static void host_redraw(struct udesklet *d) { dk_redraw(dk_of_d(d)); }

static const char *host_setting(struct udesklet *d, const char *key) {
    struct dk *k = dk_of_d(d);
    char name[96];
    snprintf(name, sizeof name, "set.%s", key);
    const char *v = dk_get(k, name);
    if (!v) {
        const struct udesklet_setting *s = udesklet_setting_find(k->type, key);
        v = s ? s->def : "";
    }
    char *copy = strdup(v);
    if (copy) { free(k->setting_buf); k->setting_buf = copy; }
    return k->setting_buf ? k->setting_buf : "";
}

static int host_setting_on(struct udesklet *d, const char *key) {
    return !strcmp(host_setting(d, key), "on");
}

static void host_set_tick(struct udesklet *d, unsigned ms) {
    struct dk *k = dk_of_d(d);
    if (ms == k->tick_ms) return;
    k->tick_ms = ms;
    k->tick_due = ms ? next_due(ms) : 0;
    arm_tick();
}

static const char *host_data_dir(struct udesklet *d) {
    struct dk *k = dk_of_d(d);
    if (k->data_dir) return k->data_dir;
    char rel[64];
    snprintf(rel, sizeof rel, "desklets/%d/.keep", k->n);
    char *p = udatadir_prepare(rel);   // every folder above it made
    if (!p) return 0;
    char *slash = strrchr(p, '/');
    if (slash) *slash = '\0';
    k->data_dir = p;
    return p;
}

static const struct udesklet_host g_host = {
    host_redraw, host_setting, host_setting_on, host_set_tick, host_data_dir,
};

// --- the state file ---------------------------------------------------------

static const char *state_path(void) {
    static char p[UCONF_USER_PATH_MAX];
    if (!p[0] && uconf_user_path(UDESKLET_CONF, p, sizeof p) != 1) snprintf(p, sizeof p, "%s", UDESKLET_CONF);
    return p;
}

// One `[desklet N]` section onto `*out`. 0 when out of memory.
static int put_section(char **out, size_t *cap, size_t *len, int n, const char *type, int x, int y,
                       int w, int h, const struct dk_kv *kv, int nkv) {
    char head[192];
    snprintf(head, sizeof head, "%s[desklet %d]\ntype=%s\nx=%d\ny=%d\nw=%d\nh=%d\n",
             *len ? "\n" : "", n, type, x, y, w, h);
    size_t need = *len + strlen(head) + 1;
    for (int j = 0; j < nkv; j++) need += strlen(kv[j].key) + strlen(kv[j].val) + 2;
    if (need > *cap) {
        size_t c = *cap;
        while (c < need) c *= 2;
        char *g = realloc(*out, c);
        if (!g) return 0;
        *out = g;
        *cap = c;
    }
    *len += (size_t)snprintf(*out + *len, *cap - *len, "%s", head);
    for (int j = 0; j < nkv; j++)
        *len += (size_t)snprintf(*out + *len, *cap - *len, "%s=%s\n", kv[j].key, kv[j].val);
    return 1;
}

void dk_save(void) {
    size_t cap = 256, len = 0;
    char *out = malloc(cap);
    if (!out) return;
    out[0] = '\0';
    for (int i = 0; i < g_ndk; i++) {
        const struct dk *k = g_dk[i];
        if (!put_section(&out, &cap, &len, k->n, k->type->id, k->x, k->y, k->cw, k->ch, k->kv, k->nkv)) {
            free(out);
            return;
        }
    }
    for (int i = 0; i < g_norph; i++) {
        const struct orphan *o = &g_orph[i];
        if (!put_section(&out, &cap, &len, o->n, o->type, o->x, o->y, o->w, o->h, o->kv, o->nkv)) {
            free(out);
            return;
        }
    }
    int r = ufile_replace(state_path(), out, len, (unsigned)getuid(), (unsigned)getgid(), 0644);
    if (r < 0) fprintf(stderr, "desklets: cannot save %s (%d)\n", state_path(), r);
    free(out);
}

// --- one desklet ------------------------------------------------------------

static const struct udesklet_plugin *plugin_for(const struct udesklet_type *t) {
    for (int i = 0; i < g_nplug; i++)
        if (g_plug[i].t == t) return g_plug[i].p;
    void *h = dlopen(t->library, RTLD_NOW);
    if (!h) {
        fprintf(stderr, "desklets: %s: %s\n", t->library, dlerror());
        return 0;
    }
    const struct udesklet_plugin *p = dlsym(h, "desklet_plugin");
    if (!p || p->abi != UDESKLET_ABI || !p->create || !p->draw) {
        fprintf(stderr, "desklets: %s is not a desklet plugin of ABI %d\n", t->library, UDESKLET_ABI);
        return 0;
    }
    if (UGROW(g_plug, g_plugcap, g_nplug + 1)) g_plug[g_nplug++] = (struct plug){ t, p };
    return p;
}

struct dk *dk_of(struct uapp_window *w) { return (struct dk *)uapp_window_state(w); }

static void content_size(struct dk *k) {
    k->d.w = k->cw - 2 * dk_pad();
    k->d.h = k->ch - 2 * dk_pad();
    if (k->d.w < 1) k->d.w = 1;
    if (k->d.h < 1) k->d.h = 1;
}

// The window round the card: its margin, and the strip beside it -- on the
// right, or on the left when the right has no room, or over a card as wide
// as the screen; level with the card's top, or as far up as it must be for
// every button to clear the taskbar.
static void layout(struct dk *k, int *ww, int *wh) {
    int m = dk_margin(), l = 0, t = 0, r = k->cw, b = k->ch, sx = 0, sy = 0;
    if (k->strip) {
        int ax, ay, aw, ah, btn = dk_btn(), gap = dk_strip_w() - btn;
        uapp_work_area(1, &ax, &ay, &aw, &ah);
        sx = k->cw + gap;
        if (k->x + sx + btn > ax + aw) sx = -gap - btn;
        if (k->x + sx < ax) sx = ax + aw - btn - k->x;
        if (k->y + dk_strip_h() > ay + ah) sy = ay + ah - dk_strip_h() - k->y;
        if (k->y + sy < ay) sy = ay - k->y;
        if (sx < l) l = sx;
        if (sy < t) t = sy;
        if (sx + btn > r) r = sx + btn;
        if (sy + dk_strip_h() > b) b = sy + dk_strip_h();
    }
    k->card_x = m - l;
    k->card_y = m - t;
    k->strip_x = k->card_x + sx;
    k->strip_y = k->card_y + sy;
    *ww = r - l + 2 * m;
    *wh = b - t + 2 * m;
}

static struct uapp_desklet place_of(const struct dk *k) {
    return (struct uapp_desklet){ k->x, k->y, { k->card_x, k->card_y, k->cw, k->ch },
                                  dk_look(k) == UDESKLET_GLASS ? WIN_DESKLET_BLUR : 0 };
}

void dk_place(struct dk *k) {
    if (!k->win) return;
    int ox = k->card_x, oy = k->card_y, ww, wh;
    if (k->drag == DK_DRAG_MOVE || k->drag == DK_DRAG_RESIZE) {
        // THE CARD STAYS WHERE IT IS IN THE WINDOW under a held pointer.
        ww = k->card_x + k->cw + dk_margin();
        wh = k->card_y + k->ch + dk_margin();
    } else {
        layout(k, &ww, &wh);
    }
    int resized = ww != k->win_w || wh != k->win_h, shifted = ox != k->card_x || oy != k->card_y;
    if (resized) uapp_window_resize(k->win, ww, wh);
    struct uapp_desklet p = place_of(k);
    if (shifted || resized) p.flags |= WIN_DESKLET_WITH_FRAME;
    if (k->guides) p.flags |= WIN_DESKLET_GUIDES;
    uapp_window_desklet(k->win, &p);
    k->win_x = k->x - k->card_x; k->win_y = k->y - k->card_y; k->win_w = ww; k->win_h = wh;
    // A NEW SIZE IS DRAWN EVEN OUT OF SIGHT: the compositor takes the size from
    // the frame, so one kept owed could never come into view. So is a shift,
    // whose place waits for it.
    if (resized || shifted) uapp_window_redraw(k->win);
    else dk_redraw(k);
}

void dk_set_size(struct dk *k, int cw, int ch) {
    k->cw = cw;
    k->ch = ch;
    content_size(k);
    if (k->plugin->resized) k->plugin->resized(&k->d);
    dk_place(k);
}

static void on_draw(struct uapp_window *w, struct uapp_draw *d) {
    struct dk *k = dk_of(w);
    if (k) dk_draw(k, d->surface);
}

static int open_window(struct dk *k) {
    k->strip = g_edit;   // in edit mode it opens with its strip
    layout(k, &k->win_w, &k->win_h);
    k->win_x = k->x - k->card_x;
    k->win_y = k->y - k->card_y;
    struct uapp_desklet p = place_of(k);
    k->win = uapp_window_open(g_app, &(struct uapp_window_desc){
        .title = k->type->name,
        .w = k->win_w, .h = k->win_h,
        .flags = UAPP_WIN_NO_DECOR | UAPP_WIN_NO_SHADOW,
        .state = k,
        .desklet = &p,
        // LAST, after anything the toolkit draws into the window (uapp.h).
        .on_draw_over = on_draw,
        .on_press = dk_on_press,
        .on_motion = dk_on_motion,
        .on_release = dk_on_release,
        .on_button = dk_on_button,
        .on_leave = dk_on_leave,
        .on_key = dk_on_key,
        .on_wheel = dk_on_wheel,
        .on_focus = dk_on_focus,
        .on_placed = dk_on_placed,
        .on_suspend = on_suspend,
    });
    return k->win != 0;
}

static void dk_free(struct dk *k) {
    if (!k) return;
    for (int i = 0; i < k->nkv; i++) { free(k->kv[i].key); free(k->kv[i].val); }
    free(k->kv);
    free(k->setting_buf);
    free(k->data_dir);
    dk_draw_free(k);
    free(k);
}

// A desklet from its saved fields; NULL when its type will not load.
static struct dk *make(const struct udesklet_type *t, int n, int x, int y, int w, int h,
                       struct dk_kv *kv, int nkv) {
    const struct udesklet_plugin *p = plugin_for(t);
    if (!p || !UGROW(g_dk, g_cap, g_ndk + 1)) return 0;
    struct dk *k = calloc(1, sizeof *k);
    if (!k) return 0;
    k->n = n;
    k->type = t;
    k->plugin = p;
    k->kv = kv;
    k->nkv = nkv;
    k->x = x; k->y = y;
    // NO BIGGER THAN THE SCREEN WITH ITS MARGIN AND STRIP -- one saved on a
    // bigger screen -- and no smaller than its MinSize.
    int sw, sh;
    dk_screen(&sw, &sh);
    if (w > sw - 2 * dk_margin() - dk_strip_w()) w = sw - 2 * dk_margin() - dk_strip_w();
    if (h > sh - 2 * dk_margin()) h = sh - 2 * dk_margin();
    k->cw = w < ugfx_px(t->min_w) ? ugfx_px(t->min_w) : w;
    k->ch = h < ugfx_px(t->min_h) ? ugfx_px(t->min_h) : h;
    k->hover_btn = k->pressed_btn = -1;
    k->d.host = &g_host;
    k->d.host_priv = k;
    content_size(k);
    dk_apply_look(k);
    if (!p->create(&k->d)) {
        fprintf(stderr, "desklets: %s refused desklet %d\n", t->id, n);
        k->kv = 0; k->nkv = 0;   // the caller's
        dk_free(k);
        return 0;
    }
    g_dk[g_ndk++] = k;
    arm_tick();   // what create() asked for, before the list held it
    if (!open_window(k)) fprintf(stderr, "desklets: no window for desklet %d\n", n);
    return k;
}

struct dk *dk_add(const struct udesklet_type *t, int x, int y) {
    int n = 1;
    for (int i = 0; i < g_ndk; i++)
        if (g_dk[i]->n >= n) n = g_dk[i]->n + 1;
    for (int i = 0; i < g_norph; i++)
        if (g_orph[i].n >= n) n = g_orph[i].n + 1;
    for (int i = 0; i < g_nremoved; i++)
        if (g_removed[i].n >= n) n = g_removed[i].n + 1;
    struct dk *k = make(t, n, x, y, ugfx_px(t->w), ugfx_px(t->h), 0, 0);
    if (k) dk_save();
    return k;
}

// NOTHING LEFT TO RUN FOR: said to the compositor, which lets this process
// go (WIN_REQ_DESKLET_IDLE). An orphan is not shown, and stays in the file.
static void idle_check(void) {
    if (!g_ndk && !g_nremoved) uapp_desklet_idle(g_adds);
}

// A desklet's own folder, and everything in it, deleted.
static void delete_data(int n) {
    char rel[64];
    snprintf(rel, sizeof rel, "desklets/%d", n);
    char *dir = udatadir_home(rel);
    if (!dir) return;
    struct ulist_entry *e = 0;
    int ne = ulistdir(dir, &e);
    for (int j = 0; j < ne; j++) {
        char *path = upath_join(dir, e[j].name);
        if (path) unlink(path);
        free(path);
    }
    free(e);
    rmdir(dir);
    free(dir);
}

void dk_remove(struct dk *k) {
    int i = 0;
    while (i < g_ndk && g_dk[i] != k) i++;
    if (i == g_ndk) return;
    memmove(&g_dk[i], &g_dk[i + 1], (size_t)(g_ndk - i - 1) * sizeof *g_dk);
    g_ndk--;
    dk_settings_forget(k);
    if (k->plugin->destroy) k->plugin->destroy(&k->d);   // the Note saves its text
    if (k->win) uapp_window_close(k->win);
    // KEPT UNTIL ITS UNDO NOTICE GOES (KDE 6's "Widget removed -- Undo"): its
    // place, options and folder, so Undo puts back the same desklet. A slip
    // of the menu -- a typed "r" picks Remove -- is then not a lost note.
    char title[96];
    snprintf(title, sizeof title, "%s removed", k->type->name);
    struct removed r = { k->n, k->type, k->x, k->y, k->cw, k->ch, k->kv, k->nkv, 0 };
    r.note = unotify_send(&(struct unotify){
        .app = "Widgets", .icon = k->type->icon, .title = title,
        .actions = { "Undo", 0 }, .urgency = WIN_NOTIFY_URGENCY_NORMAL, .transient = 1 });
    k->kv = 0;   // the record's now
    k->nkv = 0;
    if (r.note && UGROW(g_removed, g_removedcap, g_nremoved + 1)) {
        g_removed[g_nremoved++] = r;
    } else {   // no notice could be shown: no Undo to wait for
        for (int j = 0; j < r.nkv; j++) { free(r.kv[j].key); free(r.kv[j].val); }
        free(r.kv);
        delete_data(r.n);
    }
    dk_free(k);
    dk_save();
    if (!g_ndk && g_edit) uapp_desklet_edit(0);   // no strip left to say Done on
    idle_check();
}

// The answer to a removal's notice: Undo puts the desklet back; the notice
// going any other way lets its folder go.
static void on_notify(struct uapp *a, uint32_t id, int action) {
    (void)a;
    for (int i = 0; i < g_nremoved; i++) {
        if (g_removed[i].note != id) continue;
        struct removed r = g_removed[i];
        memmove(&g_removed[i], &g_removed[i + 1], (size_t)(g_nremoved - i - 1) * sizeof *g_removed);
        g_nremoved--;
        // UNDO, or the notice itself clicked -- its default action, as a
        // freedesktop notification's: the card goes on a click either way.
        if ((action == 0 || action == WIN_NOTIFY_CLICKED) &&
            make(r.t, r.n, r.x, r.y, r.w, r.h, r.kv, r.nkv)) {
            dk_save();
            return;
        }
        for (int j = 0; j < r.nkv; j++) { free(r.kv[j].key); free(r.kv[j].val); }
        free(r.kv);
        delete_data(r.n);
        idle_check();
        return;
    }
}

// One key of a saved section, kept unless it is a field of its own.
static int each(const char *key, uint32_t kl, const char *val, uint32_t vl, void *ctx) {
    static const char *const FIELDS[] = { "type", "x", "y", "w", "h" };
    char k[96], v[512];
    if (kl >= sizeof k || vl >= sizeof v) return 0;
    memcpy(k, key, kl); k[kl] = '\0';
    memcpy(v, val, vl); v[vl] = '\0';
    for (unsigned i = 0; i < sizeof FIELDS / sizeof FIELDS[0]; i++)
        if (!strcmp(k, FIELDS[i])) return 0;
    dk_set((struct dk *)ctx, k, v);
    return 0;
}

static void load_state(void) {
    struct etc_config_buf b = { 0 };
    if (!uconf_load(state_path(), &b)) { etc_config_buf_free(&b); return; }
    int ns = etc_config_section_count(&b);
    for (int i = 0; i < ns; i++) {
        char sec[ETC_CONFIG_SECTION_MAX], v[64];
        if (!etc_config_section_name(&b, i, sec, sizeof sec)) continue;
        if (strncmp(sec, "desklet ", 8)) continue;
        int n = atoi(sec + 8);
        if (n <= 0 || !etc_config_buf_get_in(&b, sec, "type", v, sizeof v)) continue;
        const struct udesklet_type *t = udesklet_type_find(g_types, g_ntypes, v);
        char type[64];
        snprintf(type, sizeof type, "%s", v);
        int x = 0, y = 0, w = 0, h = 0;
        if (etc_config_buf_get_in(&b, sec, "x", v, sizeof v)) x = atoi(v);
        if (etc_config_buf_get_in(&b, sec, "y", v, sizeof v)) y = atoi(v);
        if (etc_config_buf_get_in(&b, sec, "w", v, sizeof v)) w = atoi(v);
        if (etc_config_buf_get_in(&b, sec, "h", v, sizeof v)) h = atoi(v);
        // Its options: every other key of the section, gathered on a blank one.
        struct dk tmp = { 0 };
        etc_config_buf_each_in(&b, sec, each, &tmp);
        if (t && make(t, n, x, y, w, h, tmp.kv, tmp.nkv)) continue;
        // NOT SHOWN, AND NOT FORGOTTEN (g_orph's comment).
        fprintf(stderr, "desklets: desklet %d (%s) did not load; kept for its type\n", n, type);
        char *tc = strdup(type);
        if (tc && UGROW(g_orph, g_orphcap, g_norph + 1)) {
            g_orph[g_norph++] = (struct orphan){ n, tc, x, y, w, h, tmp.kv, tmp.nkv };
            continue;
        }
        free(tc);
        for (int j = 0; j < tmp.nkv; j++) { free(tmp.kv[j].key); free(tmp.kv[j].val); }
        free(tmp.kv);
    }
    etc_config_buf_free(&b);
}

static void read_global_look(void) {
    char v[16] = "glass";
    usetting_get("desktop.desklets.look", v, sizeof v);
    if (!strcmp(v, g_global_look)) return;
    snprintf(g_global_look, sizeof g_global_look, "%s", v);
    for (int i = 0; i < g_ndk; i++) {
        struct dk *k = g_dk[i];
        int was = k->d.look;
        dk_apply_look(k);
        if (was == k->d.look) continue;
        if (k->plugin->setting_changed) k->plugin->setting_changed(&k->d, 0);
        dk_place(k);   // the blur flag follows the look
    }
}

// --- the loop ---------------------------------------------------------------

static int on_tick(struct uapp *a) {
    (void)a;
    static int64_t was;
    int64_t off = wall_ns() - (int64_t)sys_monotonic_ns();
    if (was && (off - was > 500000000 || was - off > 500000000)) slow_ticks_now();
    was = off;
    uint64_t now = now_ms();
    for (int i = 0; i < g_ndk; i++) {
        struct dk *k = g_dk[i];
        if (!k->tick_ms || now < k->tick_due) continue;
        k->tick_due = next_due(k->tick_ms);
        if (k->plugin->tick) k->plugin->tick(&k->d);
    }
    arm_tick();
    return 0;
}

// A TYPE INSTALLED SINCE START -- a component Software added -- which the
// compositor's menu already lists: read from its directory and kept for
// the life of the process (a desklet points at its type).
static struct udesklet_type **g_late;
static int g_nlate, g_latecap;

static const struct udesklet_type *adopt_type(uint32_t hash) {
    struct udesklet_type *all = 0, *t = 0;
    int n = udesklet_types_list(UDESKLET_DIR, &all);
    for (int i = 0; i < n && !t; i++) {
        if (udesklet_type_hash(all[i].id) != hash) continue;
        if (!UGROW(g_late, g_latecap, g_nlate + 1) || !(t = malloc(sizeof *t))) break;
        *t = all[i];                          // its strings move to the copy...
        memset(&all[i], 0, sizeof all[i]);    // ...and are not freed with the list
        g_late[g_nlate++] = t;
    }
    udesklet_types_free(all, n);
    return t;
}

static void add_by_hash(uint32_t hash, int x, int y) {
    for (int i = 0; i < g_ntypes; i++)
        if (udesklet_type_hash(g_types[i].id) == hash) {
            dk_add(&g_types[i], x, y);
            return;
        }
    for (int i = 0; i < g_nlate; i++)
        if (udesklet_type_hash(g_late[i]->id) == hash) {
            dk_add(g_late[i], x, y);
            return;
        }
    const struct udesklet_type *t = adopt_type(hash);
    if (t) dk_add(t, x, y);
    else fprintf(stderr, "desklets: no type with hash %08x\n", (unsigned)hash);
}

// WIN_EV_DESKLET_ADD: the desktop's Add widget menu. WIN_EV_DESKLET_EDIT:
// edit mode came or went. WIN_EV_DESKLET_QUIT: idle_check()'s answer.
static int on_event(struct uapp *a, const struct win_event *ev) {
    if (ev->type == WIN_EV_DESKLET_EDIT) {
        g_edit = ev->a != 0;
        for (int i = 0; i < g_ndk; i++) dk_show_strip(g_dk[i], g_edit);
        return 0;
    }
    if (ev->type == WIN_EV_DESKLET_QUIT) uapp_quit(a, 0);
    if (ev->type != WIN_EV_DESKLET_ADD) return 0;
    add_by_hash(ev->mods, ev->a, ev->b);
    g_adds++;
    idle_check();   // it may not have loaded
    return 0;
}

static void on_setting(struct uapp *a) {
    (void)a;
    read_global_look();
    slow_ticks_now();
}

// A FOLDER NO SAVED DESKLET OWNS was a removal's whose notice outlived the
// last host: deleted, or a new desklet given its number would find its text.
static void sweep_folders(void) {
    char *dir = udatadir_home("desklets");
    if (!dir) return;
    struct ulist_entry *e = 0;
    int ne = ulistdir(dir, &e);
    for (int i = 0; i < ne; i++) {
        int n = atoi(e[i].name), owned = 0;
        if (n <= 0 || !e[i].is_dir) continue;
        for (int j = 0; j < g_ndk && !owned; j++) owned = g_dk[j]->n == n;
        for (int j = 0; j < g_norph && !owned; j++) owned = g_orph[j].n == n;
        if (!owned) delete_data(n);
    }
    free(e);
    free(dir);
}

static void on_start(struct uapp *a) {
    g_app = a;
    read_global_look();
    load_state();
    sweep_folders();
    idle_check();   // started for an add, or nothing saved would load
}

int main(void) {
    g_ntypes = udesklet_types_list(UDESKLET_DIR, &g_types);
    return uapp_run(&(struct uapp_desc){
        .title = "Desklets",
        .flags = UAPP_NO_TOPLEVEL,
        .tick_ms = TICK_NONE_MS,   // until a desklet asks (arm_tick())
        .on_start = on_start,
        .on_tick = on_tick,
        .on_event = on_event,
        .on_setting = on_setting,
        .on_command = dk_on_command,
        .on_notify = on_notify,
    });
}
