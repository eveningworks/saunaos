// See wm_tray.h for the WM-internal half of this API and wm.h for the
// app-facing half (tray_register()/tray_set_text()/tray_unregister()).
//
// An array of slots rather than a linked list, grown on demand. Slot 0
// is always the built-in clock (registered by tray_init()); apps that
// register later get whatever slot is free, not necessarily in order,
// so `active` is what actually matters, not slot index continuity.
#include "wm_internal.h"
#include "base/uworker.h"   // the zone and region, read off the frame
#include <time.h>
#include <locale.h>
#include "base/udate.h"
#include "wm_conf.h"   // wm_setting_generation()
#include "rt/sys.h"
#include "wm_tray.h"
#include "calendar_popup.h"   // its clock card ticks with the tray's
#include "base/usetting.h"
#include "wm_taskbar.h"     // the band, along the strip
#include "media/icon_cache.h"
#include "kapi.h"
#include "wm_glass.h"
#include "wm_anim.h"        // wm_anim_enabled(): a still frame with animations off
#include "ui/uui_primitives.h" // uui_state_bg(), uui_fill_round_rect()
#include "base/ulog.h"
#include "base/ugrow.h"
#include <stdlib.h>


struct tray_item {
    int active;
    char text[TRAY_TEXT_MAX];
    // An ICON item instead of a text one: the name of an icon file
    // (icon_cache.h's rule -- a name, never a path), or NULL. Its width
    // is the icon's, so the right-to-left walk below needs no other
    // change. Only the panel's own items use this; an app still
    // registers text, which is all wm.h offers.
    const char *icon;
    // HIDDEN KEEPS ITS SLOT. The alternative, tray_unregister(), frees
    // it -- so an item that came back landed in whatever slot was free
    // and the strip silently reordered, since a slot index IS the
    // left-to-right position here. A visibility that can change at
    // runtime (`desktop.tray_*`, or the hardware behind an item
    // appearing) must not be able to move its neighbours.
    int hidden;
    // LIT: an accent square behind the icon, the icon in the accent's
    // text colour -- "something is happening through this item now" (a
    // remote desktop session). Colour may carry it here because the
    // square is the panel's drawing, not the icon file's.
    int accent;
    // A COUNT in a small accent disc at the icon's top-right corner -- the
    // bell's unread notifications. 0 draws none.
    int badge;
    // ITS OWN INK, 0 for the panel's: a low battery's amber and red. The
    // panel's drawing, like `accent`, so colour may carry it.
    uint32_t ink;
    // GROUPED (tray_register_group()): `absorbed` is the group's id + 1 on
    // a member -- it is not drawn on its own, and its rect is the group's,
    // so a flyout anchored to it opens over the group. A GROUP draws its
    // `shown` members' icons side by side as one button: Windows 11's
    // network-volume-battery cluster.
    int absorbed;
    int *shown;
    int nshown;
    int *silent;          // a group's absorbed-but-not-drawn members
    int nsilent;
    // MOVING (tray_set_anim): drawn as anim->frames[frame] instead of
    // `icon`, which stays set -- it is what gives the item its width.
    const struct tray_anim *anim;
    uint64_t anim_t0;
    int frame;
};

// GROWN ON DEMAND (base/ugrow.h): a slot index is a tray id and its
// left-to-right position, so the array grows at the end and never
// shifts. A hidden item KEEPS its slot (see below), so `tray_cap`
// counts items that exist, not items on screen.
static struct tray_item *tray_items;
static int tray_cap;
static int clock_tray_id = -1;
static int clock_mark;           // TRAY_CLOCK_*
// The clock's second line, the short date in the locale's spelling.
static char clock_date[24];
// The weekday, a wide column's line between the time and the date.
static char clock_day[24];

// An item's box reaches this far past its content either side, and
// neighbouring boxes stand TRAY_GAP apart.
#define TRAY_PAD 8
#define TRAY_GAP 4

// This DOES damage the taskbar strip now. It deliberately didn't, for
// two stated reasons, and both have since stopped applying -- the
// lifted-constraint pattern this project keeps hitting.
//
// Reason one was real and still is: tray_init() runs before wm_run()'s
// loop, and damaging from there poisoned the very first frame's "no
// damage reported yet -- draw everything" fallback, narrowing it to the
// taskbar and leaving the desktop never drawn. That's handled by
// `tray_ready` below rather than by refusing to damage at all.
//
// Reason two has expired. It said the once-a-second full-screen repaint
// was load-bearing for the cursor's saved-pixels-underneath snapshot
// staying in sync -- an implicit resync. wm_render_frame() restores the
// cursor before repainting now (see wm_render.c), so nothing depends on
// that accidental resync any more.
//
// And leaving it unscoped had a cost that only became visible once
// there was a way to see it: on any frame where something ELSE reported
// damage, the clock's repaint landed outside that rect. `gui damage
// verify on` reported it immediately -- "93 px changed outside the
// damage rect, first at (1255,699)" -- which is the clock.
static int tray_ready;

static void tray_damage(void) {
    WM_REDRAW();
    // Before the main loop exists there is nothing to scope, and
    // damaging here would narrow the first frame -- see above.
    if (tray_ready) taskbar_damage();
}

static void tray_copy_text(char *dst, const char *src) {
    int i = 0;
    for (; src[i] && i < TRAY_TEXT_MAX - 1; i++) dst[i] = src[i];
    dst[i] = '\0';
}

// An ICON item, registered by the panel rather than by an app. Its
// slot is drawn from the same array and walked by the same loop -- the
// only difference is what fills its box.
int tray_register_group(const int *shown, int nshown, const int *silent, int nsilent) {
    int id = tray_register("");
    if (id < 0) return -1;
    tray_items[id].shown = malloc((size_t)(nshown > 0 ? nshown : 1) * sizeof(int));
    tray_items[id].silent = malloc((size_t)(nsilent > 0 ? nsilent : 1) * sizeof(int));
    if (!tray_items[id].shown || !tray_items[id].silent) { tray_items[id].active = 0; return -1; }
    for (int k = 0; k < nshown; k++) tray_items[id].shown[k] = shown[k];
    for (int k = 0; k < nsilent; k++) tray_items[id].silent[k] = silent[k];
    tray_items[id].nshown = nshown;
    tray_items[id].nsilent = nsilent;
    tray_group_set(id, 1);
    return id;
}

void tray_group_set(int id, int on) {
    if (id < 0 || id >= tray_cap || !tray_items[id].active || !tray_items[id].nshown) return;
    struct tray_item *g = &tray_items[id];
    for (int k = 0; k < g->nshown + g->nsilent; k++) {
        int m = k < g->nshown ? g->shown[k] : g->silent[k - g->nshown];
        if (m >= 0 && m < tray_cap) tray_items[m].absorbed = on ? id + 1 : 0;
    }
    g->hidden = !on;
    tray_damage();
}

int tray_register_icon(const char *icon) {
    int id = tray_register("");
    if (id >= 0) tray_items[id].icon = icon;
    return id;
}

// `desktop.tray.<key>` resolved against whether the hardware behind the
// item exists: `auto` asks the hardware, the other two outrank it.
// Unknown or unset reads as `auto`, which is the registry's default.
int tray_want_shown(const char *key, int hardware_present) {
    char name[SETTING_ABI_QUALIFIED_MAX];
    k_snprintf(name, sizeof name, "desktop.tray.%s", key);

    // usetting_get(), not sys_setting(): these are DECLARED settings
    // (/usr/share/settings), which the syscall alone cannot see.
    char value[SETTING_ABI_VALUE_MAX];
    if (usetting_get(name, value, sizeof value) && value[0]) {
        if (k_strcmp(value, TRAY_SHOW_ALWAYS) == 0) return 1;
        if (k_strcmp(value, TRAY_SHOW_NEVER) == 0) return 0;
    }
    return hardware_present;
}

void tray_set_hidden(int tray_id, int hidden) {
    if (tray_id < 0 || tray_id >= tray_cap) return;
    if (!tray_items[tray_id].active) return;
    if (tray_items[tray_id].hidden == !!hidden) return;
    tray_items[tray_id].hidden = !!hidden;
    tray_damage(); // the strip's whole width moves, not just this box
}

int tray_is_hidden(int tray_id) {
    if (tray_id < 0 || tray_id >= tray_cap) return 0;
    return tray_items[tray_id].hidden;
}

void tray_set_accent(int tray_id, int on) {
    if (tray_id < 0 || tray_id >= tray_cap || !tray_items[tray_id].active) return;
    if (tray_items[tray_id].accent == !!on) return;
    tray_items[tray_id].accent = !!on;
    tray_damage();
}

void tray_set_ink(int tray_id, uint32_t ink) {
    if (tray_id < 0 || tray_id >= tray_cap || !tray_items[tray_id].active) return;
    if (tray_items[tray_id].ink == ink) return;
    tray_items[tray_id].ink = ink;
    tray_damage();
}

void tray_set_badge(int tray_id, int count) {
    if (tray_id < 0 || tray_id >= tray_cap || !tray_items[tray_id].active) return;
    if (count < 0) count = 0;
    if (tray_items[tray_id].badge == count) return;
    tray_items[tray_id].badge = count;
    tray_damage();
}

void tray_set_icon(int tray_id, const char *icon) {
    if (tray_id < 0 || tray_id >= tray_cap) return;
    if (!tray_items[tray_id].active) return;
    tray_set_anim(tray_id, 0);
    if (tray_items[tray_id].icon == icon) return;   // nothing to repaint
    tray_items[tray_id].icon = icon;
    tray_damage();
}

void tray_set_anim(int tray_id, const struct tray_anim *a) {
    if (tray_id < 0 || tray_id >= tray_cap) return;
    struct tray_item *it = &tray_items[tray_id];
    if (!it->active || it->anim == a) return;
    it->anim = a;
    it->anim_t0 = sys_monotonic_ns();
    it->frame = 0;
    tray_damage();
}

const char *tray_icon_now(int tray_id) {
    if (tray_id < 0 || tray_id >= tray_cap) return 0;
    const struct tray_item *it = &tray_items[tray_id];
    if (!it->anim) return it->icon;
    return wm_anim_enabled() ? it->anim->frames[it->frame] : it->anim->still;
}

// The frame `it` should show at `now`, from its own start so two
// animated items never drift into step with each other's waits.
static int frame_at(const struct tray_item *it, uint64_t now) {
    uint64_t ms = (now - it->anim_t0) / 1000000ull;
    return (int)(ms / (uint64_t)it->anim->frame_ms % (uint64_t)it->anim->count);
}

void tray_animate(void) {
    if (!wm_anim_enabled()) return;
    uint64_t now = sys_monotonic_ns();
    for (int i = 0; i < tray_cap; i++) {
        struct tray_item *it = &tray_items[i];
        if (!it->active || it->hidden || !it->anim) continue;
        int f = frame_at(it, now);
        if (f == it->frame) continue;
        it->frame = f;
        int x, y, w, h;
        if (tray_item_rect(i, &x, &y, &w, &h)) {
            WM_REDRAW();
            wm_damage_rect(x, y, w, h);
        }
    }
}

int tray_wait_ms(void) {
    if (!wm_anim_enabled()) return -1;
    uint64_t now = sys_monotonic_ns();
    int best = -1;
    for (int i = 0; i < tray_cap; i++) {
        const struct tray_item *it = &tray_items[i];
        if (!it->active || it->hidden || !it->anim) continue;
        uint64_t ms = (now - it->anim_t0) / 1000000ull;
        int left = it->anim->frame_ms - (int)(ms % (uint64_t)it->anim->frame_ms);
        if (best < 0 || left < best) best = left;
    }
    return best;
}

int tray_register(const char *initial_text) {
    int i = 0;
    while (i < tray_cap && tray_items[i].active) i++;
    if (i == tray_cap) {
        if (!UGROW(tray_items, tray_cap, i + 1)) {
            ulogf("wm: tray: out of memory for item %d, not shown\n", i + 1);
            return -1;
        }
        for (int j = i; j < tray_cap; j++) tray_items[j] = (struct tray_item){ 0 };
    }
    tray_items[i].active = 1;
    tray_items[i].icon = 0;
    tray_copy_text(tray_items[i].text, initial_text);
    tray_damage();
    return i;
}

void tray_set_text(int tray_id, const char *text) {
    if (tray_id < 0 || tray_id >= tray_cap) return;
    if (!tray_items[tray_id].active) return;
    // The same text is no frame: the clock sets itself every second, and
    // without seconds it changes once a minute.
    char was[TRAY_TEXT_MAX];
    k_strlcpy(was, tray_items[tray_id].text, sizeof was);
    tray_copy_text(tray_items[tray_id].text, text);
    if (k_strcmp(was, tray_items[tray_id].text) == 0) return;
    tray_damage();
}

void tray_unregister(int tray_id) {
    if (tray_id < 0 || tray_id >= tray_cap) return;
    if (!tray_items[tray_id].active) return;
    tray_items[tray_id].active = 0;
    tray_damage();
}

void tray_init(void) {
    tray_ready = 0;
    clock_tray_id = tray_register("00:00:00");
    tray_ready = 1; // from here on, scope the clock tick to the taskbar
}

// The compositor is not a uapp, so it follows the zone and the region
// itself whenever the settings registry moves -- one compare per call, the
// shape cursor_theme_poll() uses. libc caches both, so without this the
// clock would keep the old zone and spelling until the desktop restarted.
//
// BOTH ARE READ ON THE WORKER: libc reads its databases with stdio. The
// region becomes a newlocale() there and THIS thread's uselocale() here,
// so the frame never sees a half-built one. tzset() has no such object:
// it runs on the worker only when the zone's VALUE changed, and a clock
// drawn during it may show the old offset for that one frame.
struct locale_job { locale_t loc; int zone; };
static void locale_run(void *ctx) {
    struct locale_job *j = ctx;
    if (j->zone) tzset();
    j->loc = newlocale(LC_ALL_MASK, "", 0);
}
static void locale_done(void *ctx) {
    struct locale_job *j = ctx;
    if (j->loc) {
        locale_t was = uselocale(j->loc);
        if (was != LC_GLOBAL_LOCALE) freelocale(was);
    }
    free(j);
    tray_damage();   // the clock, in its new spelling
}

void wm_locale_sync(void) {
    static uint32_t seen_gen;
    static int primed;
    static char seen_zone[SETTING_ABI_VALUE_MAX];
    uint32_t gen = wm_setting_generation();
    if (primed && gen == seen_gen) return;
    seen_gen = gen;
    // The zone's value -- through usetting, whose kernel snapshot answers
    // this thread (the kernel's own getter reads the zone's file).
    char z[SETTING_ABI_VALUE_MAX];
    int zone = usetting_get("system.timezone", z, sizeof z) && k_strcmp(z, seen_zone) != 0;
    if (zone) k_strlcpy(seen_zone, z, sizeof seen_zone);
    if (!primed) {   // at start, before the first frame: here
        primed = 1;
        tzset();
        setlocale(LC_ALL, "");
        return;
    }
    struct locale_job *j = calloc(1, sizeof *j);
    if (j) j->zone = zone;
    if (!j || !uworker_call(locale_run, locale_done, j)) free(j);
}

// desktop.clock_seconds, re-read only when some setting has changed --
// this runs every second.
static int clock_seconds(void) {
    static uint32_t seen;
    static int on = 1;
    uint32_t gen = wm_setting_generation();
    if (gen != seen) {
        seen = gen;
        char v[SETTING_ABI_VALUE_MAX];
        on = !(usetting_get("desktop.clock_seconds", v, sizeof v) && k_strcmp(v, "off") == 0);
    }
    return on;
}

void tray_update_clock(void) {
    if (clock_tray_id < 0) return;
    wm_locale_sync();
    struct rtc_time t;
    sys_gettime(&t);   // UTC; udate_format() localises
    udate_format(clock_date, sizeof clock_date, &t, UDATE_DATE);
    {
        time_t e = (time_t)cal_rtc_to_epoch(&t);
        struct tm tm;
        localtime_r(&e, &tm);
        k_strlcpy(clock_day, tm.tm_wday >= 0 && tm.tm_wday < 7 ? nl_langinfo(DAY_1 + tm.tm_wday) : "",
                  sizeof clock_day);
    }
    char buf[TRAY_TEXT_MAX];
    // A narrow column has no room for the seconds (item_len()).
    int narrow = taskbar_vertical() && !taskbar_wide_column();
    udate_format(buf, sizeof buf, &t, UDATE_TIME | (clock_seconds() && !narrow ? UDATE_SECONDS : 0));
    tray_set_text(clock_tray_id, buf);
    // The calendar's clock card ticks with this one, from its own read.
    calendar_clock_tick();
}

// The tray's icons run LARGER than a taskbar button's, because a tray
// icon is the whole item where a button's sits beside a label with the
// button's padding around it. Font-derived like everything else here
// (docs/gui-guidelines.md): the taskbar's height is, so this is.
static int tray_icon_size(void) {
    // 32 at the 48px default. The redesign's mockup drew 20, and on a
    // real 1920-wide panel that read as "really small" (2026-09-29).
    int s = taskbar_bar_h() * 2 / 3;
    if (s > TASKBAR_ICON_MAX + 4) s = TASKBAR_ICON_MAX + 4; // still larger than a button's
    if (taskbar_vertical()) {   // ... and inside a column narrower than the row is tall
        struct taskbar_geom g;
        taskbar_geom(&g);
        if (s > g.btn_w - 4) s = g.btn_w - 4;
    }
    return s < 8 ? 0 : s;
}
int wm_tray_icon_size(void) { return tray_icon_size(); }

// The clock takes two lines -- time over date, as Windows 11's and
// Plasma's do -- whenever the buttons are tall enough to hold them.
//
// THE LINES MAY OVERLAP BY A QUARTER. A line box holds an accent above
// the capitals and a tail below the baseline, and digits and the date's
// separators use neither; demanding two full lines dropped the date at
// font size 18 on a 40 px button once the UI font took its full ascent.
static int clock_pitch(void) {
    struct taskbar_geom g;
    taskbar_geom(&g);
    int ch = ugfx_char_h();
    int pitch = g.btn_h - ch < ch ? g.btn_h - ch : ch;
    return pitch >= ch * 3 / 4 ? pitch : 0;
}

static int clock_two_lines(void) { return clock_date[0] && clock_pitch() > 0; }

static int group_width(int i) {
    int w = 0, n = 0;
    for (int k = 0; k < tray_items[i].nshown; k++) {
        int m = tray_items[i].shown[k];
        if (m < 0 || m >= tray_cap || !tray_items[m].active || tray_items[m].hidden) continue;
        w += tray_icon_size();
        n++;
    }
    return n ? w + (n - 1) * TRAY_PAD : tray_icon_size();
}

// The mark's room, left of the time: a glyph the size of a text line.
static int mark_w(void) { return clock_mark ? ugfx_char_h() + TRAY_PAD : 0; }

void tray_set_clock_mark(int mark) {
    if (mark == clock_mark) return;
    clock_mark = mark;
    tray_damage();   // the clock's width changed: the strip reflows
}
int tray_clock_mark(void) { return clock_mark; }

// ON A COLUMN the clock is stacked lines, centred, that must FIT the
// column's width -- a clipped "15:0" says nothing. The time in the UI
// face; else in the caption face, as Windows 10's narrow vertical
// taskbar shrinks it; else the hours over the minutes. The date follows
// in the same face only if it fits whole.
struct col_clock {
    const struct ugfx_font *font;   // NULL: the face already set
    int n;                          // lines of time: 1 or 2
    char line[2][TRAY_TEXT_MAX];
    int day;                        // a wide column's weekday, under the time
    int date;                       // the date fits, under the time
    int line_h;
};

// The clock's dim lines under the time, in order: the weekday, the date.
static const char *col_clock_dim(const struct col_clock *c, int k) {
    return k == 0 && c->day ? clock_day : clock_date;
}

static void col_clock_layout(const char *t, struct col_clock *c) {
    struct taskbar_geom g;
    taskbar_geom(&g);
    int w = g.btn_w;
    c->font = 0;
    c->n = 1;
    k_strlcpy(c->line[0], t, sizeof c->line[0]);
    const struct ugfx_font *was = 0;
    if (ugfx_text_width(t) > w) {
        c->font = ugfx_font_caption();
        was = ugfx_set_font(c->font);
        if (ugfx_text_width(t) > w) {
            // At the first separator: "15:05" is "15" over "05".
            int k = 0;
            while (t[k] && t[k] >= '0' && t[k] <= '9') k++;
            if (t[k] && k > 0) {
                c->n = 2;
                k_strlcpy(c->line[0], t, (size_t)k + 1 < sizeof c->line[0] ? (size_t)k + 1 : sizeof c->line[0]);
                k_strlcpy(c->line[1], t + k + 1, sizeof c->line[1]);
            }
        }
    }
    c->line_h = ugfx_char_h();
    c->date = clock_date[0] && ugfx_text_width(clock_date) <= w;
    c->day = taskbar_wide_column() && clock_day[0] && ugfx_text_width(clock_day) <= w;
    if (c->font) ugfx_set_font(was);
}

// An item's length ALONG the strip: its width on a row; on a column,
// its icons stacked, or its text lines.
static int item_width(int i);
static int item_len(int i) {
    if (!taskbar_vertical()) return item_width(i);
    if (tray_items[i].nshown) return group_width(i);
    if (tray_items[i].icon) return tray_icon_size();
    int ch = ugfx_char_h();
    if (i != clock_tray_id) return ch;
    struct col_clock c;
    col_clock_layout(tray_items[i].text, &c);
    return (clock_mark ? ch + TRAY_PAD : 0) + c.line_h * (c.n + c.day + c.date);
}

static int item_width(int i) {
    if (tray_items[i].nshown) return group_width(i);
    if (tray_items[i].icon) return tray_icon_size();
    int w = ugfx_text_width(tray_items[i].text);
    if (i == clock_tray_id && clock_two_lines()) {
        int dw = ugfx_text_width(clock_date);
        if (dw > w) w = dw;
    }
    if (i == clock_tray_id) w += mark_w();
    return w;
}

// THE one right-to-left walk. draw_tray(), tray_left() and
// tray_clock_rect() all used to be separate copies of this loop in
// spirit -- and the taskbar's own history says what that costs: window
// buttons laid out against a separately-guessed tray width ran under
// the clock (docs/roadmap/bugs.md, fixed). `want` is the item whose rect the
// caller is after, or -1 for "just tell me where the strip ends";
// `visit` (nullable) is called for every active item in draw order.
// Returns the leftmost x the tray occupies -- along the strip, so the
// topmost y on a column; `x` and `w` below are along it too.
// THE SHOW-DESKTOP STRIP, Windows 11's sliver past the clock: the
// panel's last few pixels, so the screen's corner is the target.
static int showdesk_w(void) { return ugfx_px(10); }

int tray_showdesk_rect(int *x, int *y, int *w, int *h) {
    struct taskbar_geom g;
    taskbar_geom(&g);
    if (taskbar_vertical()) {
        *h = showdesk_w();
        *x = g.px; *w = g.pw;
        *y = g.py + g.ph - *h;
    } else {
        *w = showdesk_w();
        *x = g.px + g.pw - *w;
        *y = g.py; *h = g.ph;
    }
    return 1;
}

// The strip's HIT rect: past the panel to the screen's corner too, as
// the Start button's reaches the screen's edge.
static int showdesk_hit(int mx, int my) {
    int x, y, w, h;
    tray_showdesk_rect(&x, &y, &w, &h);
    int vert = taskbar_vertical();
    int pos = vert ? y : x, end = vert ? screen_h : screen_w;
    int sx, sy, sw, sh;
    taskbar_slice_rect(pos, end - pos, &sx, &sy, &sw, &sh);
    return uui_hit(sx, sy, sw, sh, mx, my);
}

// A WIDE COLUMN PACKS ITS ICONS: consecutive icon items share a row
// across the column, as many as fit, left to right in the order a row of
// the strip shows them -- Plasma's tray in a wide vertical panel. Text
// (the clock) keeps a row of its own. A packed item's `a`/`alen` are its
// extent ACROSS the column; `alen` 0 is the whole band.
static int packable(int i) { return tray_items[i].nshown || tray_items[i].icon; }

static int *tray_order;   // the walk's items, grown to the tray
static int tray_order_cap;

struct tray_want { int id, x, w, a, alen; };

static void tray_emit(int i, int pos, int len, int a, int alen, struct tray_want *want,
                      void (*visit)(int, int, int, int, int, void *), void *ctx) {
    // The item's BOX, not its text: the ground draw_tray() paints
    // runs TRAY_PAD either side of the content, and a click landing
    // in that padding is a click on the item.
    if (want && i == want->id) {
        want->x = pos - TRAY_PAD; want->w = len + 2 * TRAY_PAD;
        want->a = alen ? a - TRAY_PAD : 0; want->alen = alen ? alen + 2 * TRAY_PAD : 0;
    }
    if (visit) visit(i, pos, len, a, alen, ctx);
}

static int tray_walk(struct tray_want *want,
                     void (*visit)(int id, int x, int w, int a, int alen, void *ctx), void *ctx) {
    struct taskbar_geom g;
    taskbar_geom(&g);
    // ALONG THE STRIP, from its far end: x on a row, y on a column.
    int end = taskbar_vertical() ? g.py + g.ph : g.px + g.pw;
    int cx = end - showdesk_w() - 4 - TRAY_PAD;   // the last box clear of the strip
    int left = cx;
    // THE CLOCK IS ALWAYS RIGHTMOST, whatever slot it holds. It used to
    // be leftmost by accident -- it takes slot 0 and the walk runs from
    // the highest slot down -- so the first item registered after it
    // (the volume icon) landed between the clock and the screen edge,
    // which is the one position no desktop puts a tray icon in. Windows,
    // KDE and GNOME all pin the clock to the end of the strip.
    int n = 0;
    for (int pass = 0; pass < 2; pass++)
    for (int i = tray_cap - 1; i >= 0; i--) {
        if (!tray_items[i].active || tray_items[i].hidden || tray_items[i].absorbed) continue;
        if ((pass == 0) != (i == clock_tray_id)) continue;
        if (!UGROW(tray_order, tray_order_cap, n + 1)) break;   // the rest stay off the strip
        tray_order[n++] = i;
    }
    int pack = taskbar_wide_column();
    int room = g.btn_w - 2 * TRAY_PAD;   // across, inside the outer boxes' padding
    for (int k = 0; k < n; ) {
        int i = tray_order[k];
        if (!pack || !packable(i)) {
            // Measured, never strlen * char_w: the face is proportional now.
            int len = item_len(i);
            cx -= len;
            tray_emit(i, cx, len, 0, 0, want, visit, ctx);
            left = cx - TRAY_PAD;
            cx -= 2 * TRAY_PAD + TRAY_GAP;
            k++;
            continue;
        }
        int e = k, used = 0;
        while (e < n && packable(tray_order[e])) {
            int aw = item_width(tray_order[e]) + (e > k ? 2 * TRAY_PAD + TRAY_GAP : 0);
            if (e > k && used + aw > room) break;
            used += aw;
            e++;
        }
        int len = tray_icon_size();
        cx -= len;
        int a = g.btn_x + TRAY_PAD;
        for (int j = e - 1; j >= k; j--) {   // the walk runs right to left
            int aw = item_width(tray_order[j]);
            tray_emit(tray_order[j], cx, len, a, aw, want, visit, ctx);
            a += aw + 2 * TRAY_PAD + TRAY_GAP;
        }
        left = cx - TRAY_PAD;
        cx -= 2 * TRAY_PAD + TRAY_GAP;
        k = e;
    }
    return left;
}

int tray_left(void) { return tray_walk(0, 0, 0); }

// --- hover and the pressed ground ----------------------------------------
//
// A tray item lights on HOVER and darker while HELD, as the strip's own
// buttons do -- Windows 11's and Plasma's rule. (It was press-only, the
// macOS menu-bar rule, until the taskbar redesign gave every control on
// the strip a hover.) Nothing latches: the ground clears on release even
// when the click opened a popup.
static int tray_hovered = -1;        // the item under the pointer, or -1
static int showdesk_hovered;         // the pointer is on the show-desktop strip
static int tray_pressed = -1;        // the item drawn pressed, or -1
static int tray_press_origin = -1;   // the item the button went down on
static uint8_t tray_prev_buttons;

struct tray_at_ctx { int mx, my, id; };

static void tray_at_visit(int id, int x, int w, int a, int alen, void *vctx) {
    struct tray_at_ctx *c = (struct tray_at_ctx *)vctx;
    // The item's BOX, the same 4px-either-side padding draw_tray()
    // fills and tray_item_rect() reports -- asked of the one walk, so a
    // press cannot light up an item a click would miss.
    int bx, by, bw, bh;
    taskbar_slice_rect(x - TRAY_PAD, w + 2 * TRAY_PAD, &bx, &by, &bw, &bh);
    if (alen) { bx = a - TRAY_PAD; bw = alen + 2 * TRAY_PAD; }   // a packed row's
    if (uui_hit(bx, by, bw, bh, c->mx, c->my))
        c->id = id;
}

static int tray_item_at(int mx, int my) {
    struct tray_at_ctx c = { mx, my, -1 };
    tray_walk(0, tray_at_visit, &c);
    return c.id;
}

void tray_update_press(int mx, int my, uint8_t buttons) {
    int down = buttons & 0x1;
    if (down && !(tray_prev_buttons & 0x1)) tray_press_origin = tray_item_at(mx, my);
    if (!down) tray_press_origin = -1;
    tray_prev_buttons = buttons;

    // Armed on press, and dragged off its item it goes out again --
    // docs/gui-guidelines.md's rule for every control here. Nothing
    // arms while a fullscreen window covers the strip, which is the
    // same condition wm_handle_left_click() refuses the taskbar under.
    int under = wm_top_covers_screen() ? -1 : tray_item_at(mx, my);
    int now = -1;
    if (tray_press_origin >= 0 && under == tray_press_origin)
        now = tray_press_origin;
    // No hover while the button is down: a press dragged off its item
    // falls back to REST, not hover (docs/gui-guidelines.md).
    int hov = down ? -1 : under;
    int sd = !down && !wm_top_covers_screen() && showdesk_hit(mx, my);
    if (now == tray_pressed && hov == tray_hovered && sd == showdesk_hovered) return;
    tray_pressed = now;
    tray_hovered = hov;
    showdesk_hovered = sd;
    tray_damage();
}

int tray_pressed_item(void) { return tray_pressed; }
int tray_showdesk_hovered(void) { return showdesk_hovered; }

int tray_showdesk_at(int mx, int my) { return showdesk_hit(mx, my); }


// An along-the-strip extent as the band's screen rectangle, into the
// nullable outputs.
static int slice_out(int pos, int len, int *out_x, int *out_y, int *out_w, int *out_h) {
    int x, y, w, h;
    taskbar_slice_rect(pos, len, &x, &y, &w, &h);
    if (out_x) *out_x = x;
    if (out_y) *out_y = y;
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return 1;
}

// Item `id`'s box from the walk: the band's slice, or a packed row's own
// extent across the column.
static int want_rect(int id, int *out_x, int *out_y, int *out_w, int *out_h) {
    struct tray_want t = { id, 0, 0, 0, 0 };
    tray_walk(&t, 0, 0);
    if (t.w <= 0) return 0;
    slice_out(t.x, t.w, out_x, out_y, out_w, out_h);
    if (t.alen) {
        if (out_x) *out_x = t.a;
        if (out_w) *out_w = t.alen;
    }
    return 1;
}

void tray_fallback_rect(int *x, int *y, int *w, int *h) {
    int end = taskbar_vertical() ? screen_h : screen_w;
    slice_out(end - ugfx_px(32), ugfx_px(16), x, y, w, h);
}

// The clock's own box, for the two callers that need to know where it
// is rather than what it says: wm_input.c hit-tests a click against it,
// and calendar_popup.c anchors its panel to it. Both ask the walk above
// rather than re-deriving "the leftmost item, probably" -- the clock is
// item 0 and therefore leftmost TODAY, and an app registering a tray
// item does not change where the clock is drawn but would change any
// guess phrased that way.
int tray_item_rect(int tray_id, int *out_x, int *out_y, int *out_w, int *out_h) {
    if (tray_id < 0 || tray_id >= tray_cap || !tray_items[tray_id].active)
        return 0;
    if (tray_items[tray_id].absorbed) tray_id = tray_items[tray_id].absorbed - 1;
    return want_rect(tray_id, out_x, out_y, out_w, out_h);
}

int tray_clock_rect(int *out_x, int *out_y, int *out_w, int *out_h) {
    if (clock_tray_id < 0) return 0;
    return want_rect(clock_tray_id, out_x, out_y, out_w, out_h);
}

struct tray_draw_ctx {
    const struct taskbar_geom *g;
    const struct taskbar_palette *p;
};

// `pos` and `len` are ALONG the strip (tray_walk()). The item's box is
// the button band across it -- or a packed row's `a`/`alen` -- and an
// icon sits at `pos`, centred across.
static void tray_draw_item(int id, int pos, int len, int a, int alen, void *vctx) {
    struct tray_draw_ctx *c = (struct tray_draw_ctx *)vctx;
    const struct taskbar_geom *g = c->g;
    const struct taskbar_palette *p = c->p;
    int vert = taskbar_vertical();
    // The box across the strip: btn_y/btn_h on a row, btn_x/btn_w on a column.
    int bx = vert ? g->btn_x : pos - TRAY_PAD, by = vert ? pos - TRAY_PAD : g->btn_y;
    int bw = vert ? g->btn_w : len + 2 * TRAY_PAD, bh = vert ? len + 2 * TRAY_PAD : g->btn_h;
    int across = vert && !alen ? g->btn_w : g->btn_h;
    if (alen) { bx = a - TRAY_PAD; bw = alen + 2 * TRAY_PAD; }
    uint32_t bg = p->bar;
    // Derived from the strip's own colour, never a picked tint
    // (uui_state_bg()), as the window buttons' hover is.
    if (id == tray_pressed)      bg = uui_state_bg(p->bar, UUI_STATE_PRESSED);
    else if (id == tray_hovered) bg = p->hover;
    if (bg != p->bar)
        uui_fill_round_rect(wm_surface(), bx, by, bw, bh, g->btn_r, bg);
    if (tray_items[id].nshown) {
        // ONE BUTTON, its members' icons in a row (a column on a column),
        // each as it is now.
        // A packed row lays them across, as a row of the strip does.
        int across_run = vert && !alen;
        int at = alen ? a : pos, sz = tray_icon_size();
        for (int k = 0; k < tray_items[id].nshown; k++) {
            int m = tray_items[id].shown[k];
            if (m < 0 || m >= tray_cap || !tray_items[m].active || tray_items[m].hidden) continue;
            const struct uimg *ico = icon_get(tray_icon_now(m), sz);
            if (ico) ugfx_blit_tinted(wm_surface(),
                                      across_run ? g->btn_x + (g->btn_w - ico->w) / 2 : at,
                                      across_run ? at : alen ? pos + (len - ico->h) / 2
                                                             : g->btn_y + (g->btn_h - ico->h) / 2,
                                      ico->w, ico->h, ico->px, ico->w,
                                      tray_items[m].ink ? tray_items[m].ink : p->text);
            at += sz + TRAY_PAD;
        }
        return;
    }
    if (tray_items[id].icon) {
        int sz = len;   // an icon item is as long as its icon, either way
        const struct uimg *ico = icon_get(tray_icon_now(id), sz);
        // The icon's square: at `pos` along, centred across.
        int ix = alen ? a : vert ? g->btn_x + (g->btn_w - sz) / 2 : pos;
        int iy = vert ? pos : g->btn_y + (g->btn_h - sz) / 2;
        // No letter-tile fallback here, unlike an app icon: a tray item
        // with no file draws NOTHING rather than a lone initial, which
        // would read as a control the panel invented.
        //
        // SYMBOLIC: drawn in the SAME ink as the clock beside it rather
        // than in its own, so it follows the panel instead of assuming
        // one. Every tray item today is the shell's own indicator; an
        // app-registered icon would have to say it is not symbolic.
        uint32_t ink = tray_items[id].ink ? tray_items[id].ink : p->text;
        if (tray_items[id].accent) {
            int sq = across * 3 / 4;
            uui_fill_round_rect(wm_surface(), ix + (sz - sq) / 2, iy + (sz - sq) / 2,
                                sq, sq, g->btn_r, uui_state_bg(UTHEME_ACCENT, id == tray_hovered
                                                               ? UUI_STATE_HOVER : UUI_STATE_REST));
            ink = UTHEME_ACCENT_TEXT;
        }
        if (ico)
            ugfx_blit_tinted(wm_surface(), ix + (sz - ico->w) / 2, iy + (sz - ico->h) / 2,
                             ico->w, ico->h, ico->px, ico->w, ink);
        if (tray_items[id].badge > 0) {
            // Over the icon's top-right corner: the count, "9+" past nine.
            char num[4];
            if (tray_items[id].badge > 9) k_strlcpy(num, "9+", sizeof num);
            else { num[0] = (char)('0' + tray_items[id].badge); num[1] = 0; }
            const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
            int tw = ugfx_text_width(num), dh = ugfx_char_h() * 3 / 4 + 2;
            int dw = tw + 6 > dh ? tw + 6 : dh;
            int dx = ix + sz - dw / 2 - 1, dy = iy - dh / 3;
            if (dy < by) dy = by;
            uui_fill_round_rect(wm_surface(), dx, dy, dw, dh, dh / 2, p->accent);
            ugfx_draw_string(wm_surface(), dx + (dw - tw) / 2, dy + (dh - ugfx_char_h()) / 2, num,
                             taskbar_dark() ? ugfx_rgb(20, 20, 20) : UTHEME_ACCENT_TEXT, UGFX_TRANSPARENT);
            ugfx_set_font(was);
        }
        return;
    }
    int ch = ugfx_char_h();
    // `bg`, not the strip's: the glyph cells are painted opaque, so a
    // lit item would otherwise punch the strip's colour back through
    // its own ground. On glass, an unlit item's text blends against it.
    bg = wm_glass_ink_bg(WM_GLASS_TASKBAR, bg, p->bar);
    if (vert) {
        // A COLUMN: the mark, the time and (if it fits) the date, each
        // centred on its own line, clipped to the column.
        int y = pos;
        if (id == clock_tray_id && clock_mark) {
            int cx = g->btn_x + g->btn_w / 2, cy = y + ch / 2;
            if (clock_mark == TRAY_CLOCK_DND) {
                const struct uimg *ico = icon_get("tray-bell-dnd", ch);
                if (ico) ugfx_blit_tinted(wm_surface(), cx - ico->w / 2, cy - ico->h / 2, ico->w, ico->h, ico->px, ico->w, p->text);
            } else {
                int d = ch / 3 > 4 ? ch / 3 : 4;
                uui_fill_round_rect(wm_surface(), cx - d / 2, cy - d / 2, d, d, UUI_CAPSULE, p->accent);
            }
            y += ch + TRAY_PAD;
        }
        struct col_clock c;
        if (id == clock_tray_id) {
            col_clock_layout(tray_items[id].text, &c);
        } else {
            c.font = 0; c.n = 1; c.day = 0; c.date = 0; c.line_h = ch;
            k_strlcpy(c.line[0], tray_items[id].text, sizeof c.line[0]);
        }
        const struct ugfx_font *was = c.font ? ugfx_set_font(c.font) : 0;
        for (int k = 0; k < c.n + c.day + c.date; k++) {
            const char *t = k < c.n ? c.line[k] : col_clock_dim(&c, k - c.n);
            int tw = ugfx_text_width(t);
            int tx = tw < g->btn_w ? g->btn_x + (g->btn_w - tw) / 2 : g->btn_x;
            ugfx_draw_string_clipped(wm_surface(), tx, y + k * c.line_h, g->btn_x + g->btn_w - tx, t,
                                     k < c.n ? p->text : p->dim, bg);
        }
        if (c.font) ugfx_set_font(was);
        return;
    }
    int x = pos, w = len;
    if (id == clock_tray_id && clock_mark) {
        int my = g->btn_y + g->btn_h / 2;
        if (clock_mark == TRAY_CLOCK_DND) {
            const struct uimg *ico = icon_get("tray-bell-dnd", ch);
            if (ico) ugfx_blit_tinted(wm_surface(), x, my - ico->h / 2, ico->w, ico->h, ico->px, ico->w, p->text);
        } else {
            int d = ch / 3 > 4 ? ch / 3 : 4;
            uui_fill_round_rect(wm_surface(), x + (ch - d) / 2, my - d / 2, d, d, UUI_CAPSULE, p->accent);
        }
        x += mark_w();
        w -= mark_w();
    }
    if (id == clock_tray_id && clock_two_lines()) {
        int pitch = clock_pitch();
        int y = g->btn_y + (g->btn_h - pitch - ch) / 2;
        const char *t = tray_items[id].text;
        // Right-aligned, both lines, against the screen edge. The date
        // last: its cell's empty top may cover the time's empty tail.
        ugfx_draw_string_clipped(wm_surface(), x + w - ugfx_text_width(t), y, w, t, p->text, bg);
        ugfx_draw_string_clipped(wm_surface(), x + w - ugfx_text_width(clock_date), y + pitch, w,
                                 clock_date, p->dim, bg);
        return;
    }
    ugfx_draw_string_clipped(wm_surface(), x, g->btn_y + (g->btn_h - ch) / 2, w,
                             tray_items[id].text, p->text, bg);
}

void draw_tray(const struct taskbar_geom *g, const struct taskbar_palette *p) {
    struct tray_draw_ctx ctx = { g, p };
    tray_walk(0, tray_draw_item, &ctx);
    // THE STRIP: a hairline at its inner end, lit while the pointer is on it.
    int x, y, w, h;
    tray_showdesk_rect(&x, &y, &w, &h);
    int cut = g->radius ? 2 : 0;
    if (taskbar_vertical()) {
        if (showdesk_hovered)
            ugfx_fill_rect(wm_surface(), g->btn_x, y + 1, g->btn_w, h - 1 - cut, p->hover);
        ugfx_fill_rect(wm_surface(), g->btn_x + g->btn_w / 4, y, g->btn_w / 2, 1, p->edge);
    } else {
        if (showdesk_hovered)
            ugfx_fill_rect(wm_surface(), x + 1, g->btn_y, w - 1 - cut, g->btn_h, p->hover);
        ugfx_fill_rect(wm_surface(), x, g->btn_y + g->btn_h / 4, 1, g->btn_h / 2, p->edge);
    }
}
