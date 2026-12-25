// The tray, the clock and the show-desktop strip -- see tray.h. The walk, the
// clock's lines and the drawing are toywm's wm_tray.c's, moved; the icons'
// rules are its battery_popup.c's, network_popup.c's, remote_popup.c's,
// drives_popup.c's, layout_popup.c's and wm_quick.c's.
#include "tray.h"
#include "taskbar.h"
#include "bar.h"
#include "cards.h"
#include "card_wm.h"        // tray_want_shown(), wm_anim_enabled()
#include "battery_card.h"
#include "brightness_card.h"
#include "drives_card.h"
#include "layout_card.h"
#include "network_card.h"
#include "notify_panel.h"
#include "calendar_card.h"
#include "remote_card.h"
#include "slider_card.h"
#include "volume_card.h"
#include "base/udate.h"
#include "base/upower.h"
#include "base/usetting.h"
#include "media/icon_cache.h"
#include "ui/uapp.h"
#include "ui/uui_primitives.h"
#include "ui/utheme.h"
#include "ui/ustyle.h"
#include "win_proto.h"
#include "rt/sys.h"
#include <langinfo.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

// An item's box reaches this far past its content either side, and
// neighbouring boxes stand TRAY_GAP apart.
#define TRAY_PAD 8
#define TRAY_GAP 4
#define TRAY_TEXT_MAX 16

// THE ITEMS, IN THE ORDER toywm registered them: the walk lays them out from
// the highest down, right to left from the clock, which is always rightmost.
enum { T_CLOCK, T_LAYOUT, T_OSK, T_VOLUME, T_BRIGHTNESS, T_NETWORK, T_REMOTE, T_DRIVES, T_BATTERY, T_QUICK, T_N };
static const int KEY[T_N] = {
    WIN_CARD_CALENDAR, WIN_CARD_LAYOUT, WIN_TRAY_OSK, WIN_CARD_VOLUME, WIN_CARD_BRIGHTNESS,
    WIN_CARD_NETWORK, WIN_CARD_REMOTE, WIN_CARD_DRIVES, WIN_CARD_BATTERY, WIN_CARD_QUICK,
};
static const char *const NAME[T_N] = {
    "clock", "layout", "osk", "volume", "brightness", "network", "remote", "drives", "battery", "quick",
};
// QUICK SETTINGS' BUTTON: these four drawn side by side in it, the layout and
// the keyboard folded in without a picture -- Windows 11's cluster.
static const int SHOWN[] = { T_NETWORK, T_VOLUME, T_BRIGHTNESS, T_BATTERY };
static const int SILENT[] = { T_LAYOUT, T_OSK };
#define NSHOWN ((int)(sizeof SHOWN / sizeof SHOWN[0]))
#define NSILENT ((int)(sizeof SILENT / sizeof SILENT[0]))

// What an item shows. Compared whole, so a fact that changes nothing drawn
// asks for no frame.
struct item {
    int hidden;
    int absorbed;                  // folded into Quick Settings' button
    char icon[32];                 // "": text (the layout's code, the clock)
    char text[TRAY_TEXT_MAX];
    int accent;                    // the remote desktop is live: an accent square
    uint32_t ink;                  // its own ink, 0 the panel's: a low battery's
    int anim;                      // the network connecting: its frames
};

// The clock's mark, left of the time: the unread dot, or Do not disturb's bell.
enum { MARK_NONE, MARK_UNREAD, MARK_DND };

static struct {
    struct item it[T_N];
    int mark;
    char date[24], day[24];        // the clock's second line, and a wide column's weekday
} g;

// THE CONNECTING FRAMES: the limited glyph's links drawing in, then held.
// Frame 0 and the last three ARE the limited and connected icons.
static const char *const FRAMES[] = {
    "tray-network-limited", "tray-network-connecting-1", "tray-network-connecting-2",
    "tray-network-connecting-3", "tray-network-connecting-4",
    "tray-network", "tray-network", "tray-network",
};
#define NFRAMES ((int)(sizeof FRAMES / sizeof FRAMES[0]))
#define FRAME_MS 150
#define STILL "tray-network-connecting"   // with animations off
static uint64_t g_anim_t0;
static int g_frame;

static int g_hovered = -1;         // the item under the pointer, or -1
static int g_sd_hovered;           // the pointer is on the show-desktop strip
static int g_pressed = -1;         // the item drawn pressed, or -1
static int g_origin = -1;          // the item the button went down on

// --- the facts -----------------------------------------------------------------

static void set_icon(struct item *it, const char *icon) { snprintf(it->icon, sizeof it->icon, "%s", icon); }

static int quick_grouped(void) {
    char v[16];
    return !(usetting_get("desktop.tray.quick", v, sizeof v) && !strcmp(v, "off"));
}

static int clock_seconds(void) {
    char v[16];
    return !(usetting_get("desktop.clock_seconds", v, sizeof v) && !strcmp(v, "off"));
}

// Read again on a setting's news only: a read is the registry's.
static int g_grouped = 1, g_seconds = 1;
// The mark as the history last said, read on its news only: the history is
// a few hundred rows, not a once-a-second copy.
static int g_mark_read;

static void read_mark(void) {
    int unread = 0, dnd = 0;
    notify_panel_counts(calendar_open, &unread, &dnd);
    // Under Do not disturb the bell wins even with unread rows -- GNOME's top
    // bar does the same: the person asked not to be told.
    g_mark_read = dnd ? MARK_DND : unread ? MARK_UNREAD : MARK_NONE;
}

// The battery's glyph is the card's; its ink is the strip's, deeper on a light one.
static uint32_t battery_ink(const struct upower *p) {
    if (p->charging || p->percent < 0 || p->plugged) return 0;
    int dark = tb_conf.dark;
    if (p->percent < UPOWER_CRITICAL_PCT) return dark ? ugfx_rgb(255, 107, 107) : ugfx_rgb(196, 43, 28);
    if (p->percent < UPOWER_LOW_PCT) return dark ? ugfx_rgb(240, 160, 48) : ugfx_rgb(176, 88, 0);
    return 0;
}

static void clock_text(char *buf, int cap) {
    struct rtc_time t;
    sys_gettime(&t);   // UTC; udate_format() localises
    udate_format(g.date, sizeof g.date, &t, UDATE_DATE);
    time_t e = (time_t)cal_rtc_to_epoch(&t);
    struct tm tm;
    localtime_r(&e, &tm);
    snprintf(g.day, sizeof g.day, "%s", tm.tm_wday >= 0 && tm.tm_wday < 7 ? nl_langinfo(DAY_1 + tm.tm_wday) : "");
    // A narrow column has no room for the seconds (item_len()).
    int narrow = tb_vertical() && !(tb_told.strip & WIN_STRIP_WIDE);
    udate_format(buf, (size_t)cap, &t, UDATE_TIME | (g_seconds && !narrow ? UDATE_SECONDS : 0));
}

// Everything an item shows, from the facts as the cards last read them.
// The clock's own lines go straight into `g`: tray_refresh() compares them.
static void compute(struct item *it, int *mark) {
    memset(it, 0, sizeof *it * T_N);
    clock_text(it[T_CLOCK].text, sizeof it[T_CLOCK].text);

    // The keyboard layout: the ACTIVE one's code, upper-case as a keycap
    // would; hidden with one layout, as Windows and KDE hide theirs.
    int a = layout_active();
    char cur[SETTING_ABI_VALUE_MAX] = "";
    const char *code = a >= 0 ? layout_code(a) : usetting_get("system.keyboard.layout", cur, sizeof cur) ? cur : "";
    unsigned i = 0;
    for (; code[i] && i + 1 < sizeof it[T_LAYOUT].text; i++)
        it[T_LAYOUT].text[i] = (char)(code[i] >= 'a' && code[i] <= 'z' ? code[i] - 32 : code[i]);
    it[T_LAYOUT].hidden = !tray_want_shown("layout", layout_count() > 1);

    set_icon(&it[T_OSK], "tray-keyboard");
    set_icon(&it[T_VOLUME], volume_icon());
    // The sun only where there is a backlight to move, as Windows 11 and Plasma show it.
    set_icon(&it[T_BRIGHTNESS], "tray-brightness");
    it[T_BRIGHTNESS].hidden = brightness_tray_hidden();

    // THE NETWORK says "connected" only on the evidence of an address
    // (net/unetview.h); while netd asks for one, its frames.
    struct unetview v;
    network_view(&v);
    set_icon(&it[T_NETWORK], unetview_icon(&v));
    it[T_NETWORK].anim = v.connecting;
    it[T_NETWORK].hidden = !tray_want_shown("network", v.have_device);

    // Shown while somebody is on this machine, lit while one sees the desktop.
    set_icon(&it[T_REMOTE], "tray-remote");
    it[T_REMOTE].accent = remote_desktop_live();
    it[T_REMOTE].hidden = !tray_want_shown("remote", remote_live_count() > 0 || remote_session_count() > 0);

    set_icon(&it[T_DRIVES], "tray-usb");
    it[T_DRIVES].hidden = !tray_want_shown("usb", drives_present());

    // A battery with no charge to show (the ASUS's, whose EC reads nothing)
    // is not shown: a full glyph and "?" would be a claim nobody made.
    const struct upower *p = battery_power();
    set_icon(&it[T_BATTERY], battery_icon());
    it[T_BATTERY].ink = battery_ink(p);
    it[T_BATTERY].hidden = !tray_want_shown("battery", p->batteries > 0 && p->percent >= 0);

    it[T_QUICK].hidden = !g_grouped;
    if (g_grouped) {
        for (int k = 0; k < NSHOWN; k++) it[SHOWN[k]].absorbed = 1;
        for (int k = 0; k < NSILENT; k++) it[SILENT[k]].absorbed = 1;
    }

    *mark = g_mark_read;
}

// THE CARD GOES WITH ITS ICON: the last stick ejected, the battery or the
// session gone, Quick Settings ungrouped -- what it hung from is not there.
// ON THE ITEM'S GOING, not while it is hidden: a stick's card opens itself as
// the stick arrives, and the list this item is drawn from may be a poll behind.
static void close_orphaned_card(const struct item *was, int was_grouped) {
    static const int ORPHANS[] = { T_BATTERY, T_REMOTE, T_DRIVES };
    for (unsigned k = 0; k < sizeof ORPHANS / sizeof ORPHANS[0]; k++) {
        int i = ORPHANS[k];
        if (cards_shows() == KEY[i] && g.it[i].hidden && !was[i].hidden) shell_cards_done();
    }
    if (was_grouped && !g_grouped && cards_asked() == WIN_CARD_QUICK) shell_cards_done();
}

int tray_refresh(void) {
    layout_poll();             // the layouts' setting, on its generation
    volume_poll_config();      // a level set elsewhere
    brightness_poll_config();
    struct item it[T_N];
    int mark;
    char date[sizeof g.date], day[sizeof g.day];
    snprintf(date, sizeof date, "%s", g.date);
    snprintf(day, sizeof day, "%s", g.day);
    compute(it, &mark);
    int was_anim = g.it[T_NETWORK].anim;
    int changed = memcmp(it, g.it, sizeof it) != 0 || mark != g.mark || strcmp(date, g.date) || strcmp(day, g.day);
    if (it[T_NETWORK].anim && !was_anim) { g_anim_t0 = sys_monotonic_ns(); g_frame = 0; }
    struct item was[T_N];
    memcpy(was, g.it, sizeof was);
    memcpy(g.it, it, sizeof it);
    g.mark = mark;
    close_orphaned_card(was, !was[T_QUICK].hidden);
    return changed;
}

void tray_start(void) {
    g_grouped = quick_grouped();
    g_seconds = clock_seconds();
    read_mark();
    tray_refresh();
}

int tray_notify_changed(void) {
    read_mark();
    return tray_refresh();
}

void tray_setting_changed(void) {
    g_grouped = quick_grouped();
    g_seconds = clock_seconds();
}

// --- the geometry -----------------------------------------------------------------

// The tray's icons run LARGER than a taskbar button's: a tray icon is the
// whole item, where a button's sits beside a label with its padding around it.
static int icon_size(void) {
    int s = tb_bar_h() * 2 / 3;
    if (s > TB_ICON_MAX + 4) s = TB_ICON_MAX + 4;   // still larger than a button's
    if (tb_vertical()) {   // ... and inside a column narrower than the row is tall
        struct tb_geom gm;
        tb_geom(&gm);
        if (s > gm.btn_w - 4) s = gm.btn_w - 4;
    }
    return s < 8 ? 0 : s;
}

static int wide_column(void) { return tb_vertical() && (tb_told.strip & WIN_STRIP_WIDE); }

// The clock takes two lines -- time over date, as Windows 11's and Plasma's
// do -- whenever the buttons are tall enough. THE LINES MAY OVERLAP BY A
// QUARTER: digits and the date's separators use neither the accent's room
// above the capitals nor a tail's below.
static int clock_pitch(void) {
    struct tb_geom gm;
    tb_geom(&gm);
    int ch = ugfx_char_h();
    int pitch = gm.btn_h - ch < ch ? gm.btn_h - ch : ch;
    return pitch >= ch * 3 / 4 ? pitch : 0;
}

static int clock_two_lines(void) { return g.date[0] && clock_pitch() > 0; }

static int shown_member(int m) { return !g.it[m].hidden; }

static int group_width(void) {
    int w = 0, n = 0;
    for (int k = 0; k < NSHOWN; k++) {
        if (!shown_member(SHOWN[k])) continue;
        w += icon_size();
        n++;
    }
    return n ? w + (n - 1) * TRAY_PAD : icon_size();
}

// The mark's room, left of the time: a glyph the size of a text line.
static int mark_w(void) { return g.mark ? ugfx_char_h() + TRAY_PAD : 0; }

// ON A COLUMN the clock is stacked lines, centred, that must FIT the column's
// width -- a clipped "15:0" says nothing. The time in the UI face; else in the
// caption face, as Windows 10's narrow vertical taskbar shrinks it; else the
// hours over the minutes. The date follows in the same face only if it fits whole.
struct col_clock {
    const struct ugfx_font *font;   // NULL: the face already set
    int n;                          // lines of time: 1 or 2
    char line[2][TRAY_TEXT_MAX];
    int day;                        // a wide column's weekday, under the time
    int date;                       // the date fits, under the time
    int line_h;
};

static const char *col_clock_dim(const struct col_clock *c, int k) { return k == 0 && c->day ? g.day : g.date; }

static void col_clock_layout(const char *t, struct col_clock *c) {
    struct tb_geom gm;
    tb_geom(&gm);
    int w = gm.btn_w;
    c->font = 0;
    c->n = 1;
    snprintf(c->line[0], sizeof c->line[0], "%s", t);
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
                snprintf(c->line[0], sizeof c->line[0], "%.*s", k, t);
                snprintf(c->line[1], sizeof c->line[1], "%s", t + k + 1);
            }
        }
    }
    c->line_h = ugfx_char_h();
    c->date = g.date[0] && ugfx_text_width(g.date) <= w;
    c->day = wide_column() && g.day[0] && ugfx_text_width(g.day) <= w;
    if (c->font) ugfx_set_font(was);
}

static int is_icon(int i) { return i == T_QUICK || g.it[i].icon[0]; }

// An item's width on a row (or ACROSS a packed column row).
static int item_width(int i) {
    if (i == T_QUICK) return group_width();
    if (g.it[i].icon[0]) return icon_size();
    int w = ugfx_text_width(g.it[i].text);
    if (i == T_CLOCK && clock_two_lines()) {
        int dw = ugfx_text_width(g.date);
        if (dw > w) w = dw;
    }
    if (i == T_CLOCK) w += mark_w();
    return w;
}

// An item's length ALONG the strip: its width on a row; on a column, its
// icons stacked, or its text lines.
static int item_len(int i) {
    if (!tb_vertical()) return item_width(i);
    if (i == T_QUICK) return group_width();
    if (g.it[i].icon[0]) return icon_size();
    int ch = ugfx_char_h();
    if (i != T_CLOCK) return ch;
    struct col_clock c;
    col_clock_layout(g.it[i].text, &c);
    return (g.mark ? ch + TRAY_PAD : 0) + c.line_h * (c.n + c.day + c.date);
}

// THE SHOW-DESKTOP STRIP, Windows 11's sliver past the clock: the panel's
// last few pixels, so the screen's corner is the target.
static int showdesk_w(void) { return ugfx_px(10); }

static void showdesk_rect(int *x, int *y, int *w, int *h) {
    struct tb_geom gm;
    tb_geom(&gm);
    if (tb_vertical()) {
        *h = showdesk_w();
        *x = gm.px; *w = gm.pw;
        *y = gm.py + gm.ph - *h;
    } else {
        *w = showdesk_w();
        *x = gm.px + gm.pw - *w;
        *y = gm.py; *h = gm.ph;
    }
}

static int band_len(void) { return tb_vertical() ? tb_told.h : tb_told.w; }

static int in_rect(int x, int y, int w, int h, int mx, int my) {
    return mx >= x && my >= y && mx < x + w && my < y + h;
}

// The strip's HIT rect: past the panel to the band's end too, as the Start
// button's reaches the screen's edge.
static int showdesk_hit(int mx, int my) {
    int x, y, w, h;
    showdesk_rect(&x, &y, &w, &h);
    int pos = tb_vertical() ? y : x, sx, sy, sw, sh;
    tb_slice(pos, band_len() - pos, &sx, &sy, &sw, &sh);
    return in_rect(sx, sy, sw, sh, mx, my);
}

// THE ONE RIGHT-TO-LEFT WALK: the drawing, the hit tests, where the tray
// starts and the rects sent all ask it, so a click cannot be told a position
// other than the one the item was drawn at. `visit` is called for every item
// shown, in drawing order, with its extent ALONG the strip (`pos`, `len`) and,
// for a wide column's packed row, ACROSS it (`a`, `alen`; 0 is the whole band).
// Returns where the tray starts along the strip.
//
// A WIDE COLUMN PACKS ITS ICONS: consecutive icon items share a row across the
// column, as many as fit, left to right in the order a row of the strip shows
// them -- Plasma's tray in a wide vertical panel. Text keeps a row of its own.
typedef void (*visit_fn)(int id, int pos, int len, int a, int alen, void *ctx);

static int walk(visit_fn visit, void *ctx) {
    struct tb_geom gm;
    tb_geom(&gm);
    int end = tb_vertical() ? gm.py + gm.ph : gm.px + gm.pw;
    int cx = end - showdesk_w() - 4 - TRAY_PAD;   // the last box clear of the strip
    int left = cx;
    // THE CLOCK IS ALWAYS RIGHTMOST: Windows, KDE and GNOME all pin it to the
    // end of the strip.
    int order[T_N], n = 0;
    order[n++] = T_CLOCK;
    for (int i = T_N - 1; i > T_CLOCK; i--)
        if (!g.it[i].hidden && !g.it[i].absorbed) order[n++] = i;
    int pack = wide_column();
    int room = gm.btn_w - 2 * TRAY_PAD;   // across, inside the outer boxes' padding
    for (int k = 0; k < n;) {
        int i = order[k];
        if (!pack || !is_icon(i)) {
            int len = item_len(i);
            cx -= len;
            if (visit) visit(i, cx, len, 0, 0, ctx);
            left = cx - TRAY_PAD;
            cx -= 2 * TRAY_PAD + TRAY_GAP;
            k++;
            continue;
        }
        int e = k, used = 0;
        while (e < n && is_icon(order[e])) {
            int aw = item_width(order[e]) + (e > k ? 2 * TRAY_PAD + TRAY_GAP : 0);
            if (e > k && used + aw > room) break;
            used += aw;
            e++;
        }
        int len = icon_size();
        cx -= len;
        int a = gm.btn_x + TRAY_PAD;
        for (int j = e - 1; j >= k; j--) {   // the walk runs right to left
            int aw = item_width(order[j]);
            if (visit) visit(order[j], cx, len, a, aw, ctx);
            a += aw + 2 * TRAY_PAD + TRAY_GAP;
        }
        left = cx - TRAY_PAD;
        cx -= 2 * TRAY_PAD + TRAY_GAP;
        k = e;
    }
    return left;
}

int tray_left(void) { return tb_told.ok && tb_told.strip_ok ? walk(0, 0) : band_len(); }

// Item `id`'s BOX, not its content: the ground drawn runs TRAY_PAD either
// side of it, and a press in that padding is a press on the item.
static void box_of(int pos, int len, int a, int alen, int *x, int *y, int *w, int *h) {
    tb_slice(pos - TRAY_PAD, len + 2 * TRAY_PAD, x, y, w, h);
    if (alen) { *x = a - TRAY_PAD; *w = alen + 2 * TRAY_PAD; }   // a packed row's
}

struct boxes { int x[T_N], y[T_N], w[T_N], h[T_N]; };

static void box_visit(int id, int pos, int len, int a, int alen, void *ctx) {
    struct boxes *b = ctx;
    box_of(pos, len, a, alen, &b->x[id], &b->y[id], &b->w[id], &b->h[id]);
}

// Every item's box, w 0 for one not on the strip; a folded item has its
// button's when it is shown.
static void boxes(struct boxes *b) {
    memset(b, 0, sizeof *b);
    walk(box_visit, b);
    if (!g.it[T_QUICK].hidden)
        for (int i = 0; i < T_N; i++)
            if (g.it[i].absorbed && !g.it[i].hidden) {
                b->x[i] = b->x[T_QUICK]; b->y[i] = b->y[T_QUICK];
                b->w[i] = b->w[T_QUICK]; b->h[i] = b->h[T_QUICK];
            }
}

static int item_at(int mx, int my) {
    struct boxes b;
    memset(&b, 0, sizeof b);
    walk(box_visit, &b);
    for (int i = 0; i < T_N; i++)
        if (b.w[i] > 0 && !g.it[i].absorbed && in_rect(b.x[i], b.y[i], b.w[i], b.h[i], mx, my)) return i;
    return -1;
}

// --- the pointer ---------------------------------------------------------------------
//
// An item lights on HOVER and darker while HELD, as the strip's own buttons
// do -- Windows 11's and Plasma's rule. Armed on the press, and dragged off its
// item it goes out again (docs/gui-guidelines.md). Nothing latches: the ground
// clears on release even when the press opened a card.

int tray_motion(int x, int y, unsigned buttons) {
    int down = buttons & 0x1;
    if (!down) g_origin = -1;
    int under = x < 0 ? -1 : item_at(x, y);
    int now = g_origin >= 0 && under == g_origin ? g_origin : -1;
    // No hover while the button is down: a press dragged off its item falls
    // back to REST, not hover.
    int hov = down ? -1 : under;
    int sd = !down && x >= 0 && showdesk_hit(x, y);
    if (now == g_pressed && hov == g_hovered && sd == g_sd_hovered) return 0;
    g_pressed = now;
    g_hovered = hov;
    g_sd_hovered = sd;
    return 1;
}

int tray_press(int x, int y) {
    if (!tb_told.ok || !tb_told.strip_ok) return 0;
    int sd = showdesk_hit(x, y);
    if (!sd && tb_along(x, y) < tray_left()) return 0;
    g_origin = sd ? -1 : item_at(x, y);
    g_pressed = g_origin;
    g_hovered = -1;
    if (sd) uapp_shell_win(WIN_SHELL_WIN_TRAY, WIN_TRAY_SHOWDESK);
    else if (g_origin >= 0) uapp_shell_win(WIN_SHELL_WIN_TRAY, (uint32_t)KEY[g_origin]);
    return 1;
}

int tray_release(void) {
    g_origin = -1;
    if (g_pressed < 0) return 0;
    g_pressed = -1;
    return 1;
}

// WHERE KDE, GNOME AND WINDOWS ALL PUT VOLUME-BY-WHEEL: over the item itself
// -- and over Quick Settings' button, which the speaker is drawn in (Windows
// 11's cluster takes the wheel for the volume the same way).
int tray_wheel(int x, int y, int notches) {
    if (!notches || x < 0) return 0;
    int i = item_at(x, y);
    if (i == T_QUICK) i = T_VOLUME;
    struct tray_slider_popup *p = i == T_VOLUME ? volume_slider() : i == T_BRIGHTNESS ? brightness_slider() : 0;
    if (!p) return 0;
    tray_slider_set_level(p, p->level + notches * p->step, 0);   // consumed even when unavailable
    return 1;
}

// --- the ticks -------------------------------------------------------------------------

static uint64_t g_next_facts;

// THE FACTS WITH NO GENERATION TO WAIT ON are read each second, as toywm read
// them: the network (a memcpy out of a kernel table), the remote sessions and
// the drives (their worker asks only when the filesystem moved); the battery
// compares a generation. The clock is set at the same tick.
int tray_next_ms(void) {
    uint64_t now = sys_monotonic_ns();
    int ms = g_next_facts > now ? (int)((g_next_facts - now + 999999) / 1000000) : 0;
    if (g.it[T_NETWORK].anim && wm_anim_enabled() && !g.it[T_NETWORK].hidden) {
        uint64_t in = (now - g_anim_t0) / 1000000ull;
        int left = FRAME_MS - (int)(in % FRAME_MS);
        if (left < ms) ms = left;
    }
    return ms > 0 ? ms : 1;   // due now: uapp_set_tick() takes no 0
}

int tray_tick(void) {
    uint64_t now = sys_monotonic_ns();
    int changed = 0;
    if (now >= g_next_facts) {
        // On the second, so the seconds turn as the RTC's does near enough.
        g_next_facts = (now / 1000000000ull + 1) * 1000000000ull;
        network_poll();
        battery_poll();
        remote_poll();
        drives_poll();
        changed |= tray_refresh();
    }
    if (g.it[T_NETWORK].anim && wm_anim_enabled()) {
        int f = (int)((now - g_anim_t0) / 1000000ull / FRAME_MS % NFRAMES);
        if (f != g_frame) { g_frame = f; changed = 1; }
    }
    return changed;
}

// --- the drawing -------------------------------------------------------------------------

static const char *icon_now(int i) {
    if (!g.it[i].anim) return g.it[i].icon;
    return wm_anim_enabled() ? FRAMES[g_frame] : STILL;
}

// The `bg` to hand a text call: nothing where it sits straight on a glass
// ground (the letter's edge blends with the glass through the unmix).
static uint32_t ink_bg(uint32_t bg) {
    return (tb_told.strip & WIN_STRIP_GLASS) && bg == tb_palette()->bar ? UGFX_TRANSPARENT : bg;
}

struct draw_ctx { struct ugfx_surface *s; const struct tb_geom *g; const struct ustrip_palette *p; };

// `pos` and `len` are ALONG the strip (walk()). The item's box is the button
// band across it -- or a packed row's `a`/`alen` -- and an icon sits at `pos`,
// centred across.
static void draw_item(int id, int pos, int len, int a, int alen, void *vctx) {
    struct draw_ctx *c = vctx;
    struct ugfx_surface *s = c->s;
    const struct tb_geom *gm = c->g;
    const struct ustrip_palette *p = c->p;
    const struct item *it = &g.it[id];
    int vert = tb_vertical();
    int bx = vert ? gm->btn_x : pos - TRAY_PAD, by = vert ? pos - TRAY_PAD : gm->btn_y;
    int bw = vert ? gm->btn_w : len + 2 * TRAY_PAD, bh = vert ? len + 2 * TRAY_PAD : gm->btn_h;
    int across = vert && !alen ? gm->btn_w : gm->btn_h;
    if (alen) { bx = a - TRAY_PAD; bw = alen + 2 * TRAY_PAD; }
    uint32_t bg = p->bar;
    // Derived from the strip's own colour, never a picked tint (uui_state_bg()).
    if (id == g_pressed)      bg = uui_state_bg(p->bar, UUI_STATE_PRESSED);
    else if (id == g_hovered) bg = p->hover;
    if (bg != p->bar) {
        int in = ustyle_face(USTYLE_TRAY, UUI_STATE_REST) ? 1 : 0;   // inside the box's line
        uui_fill_round_rect(s, bx + in, by + in, bw - 2 * in, bh - 2 * in, gm->btn_r, bg);
    }
    if (id == T_QUICK) {
        // ONE BUTTON, its members' icons in a row (a column on a column, laid
        // across in a packed row), each as it is now.
        int across_run = vert && !alen;
        int at = alen ? a : pos, sz = icon_size();
        for (int k = 0; k < NSHOWN; k++) {
            int m = SHOWN[k];
            if (!shown_member(m)) continue;
            const struct uimg *ico = icon_get(icon_now(m), sz);
            if (ico)
                ugfx_blit_tinted(s, across_run ? gm->btn_x + (gm->btn_w - ico->w) / 2 : at,
                                 across_run ? at : alen ? pos + (len - ico->h) / 2 : gm->btn_y + (gm->btn_h - ico->h) / 2,
                                 ico->w, ico->h, ico->px, ico->w, g.it[m].ink ? g.it[m].ink : p->text);
            at += sz + TRAY_PAD;
        }
        return;
    }
    if (it->icon[0]) {
        int sz = len;   // an icon item is as long as its icon, either way
        const struct uimg *ico = icon_get(icon_now(id), sz);
        int ix = alen ? a : vert ? gm->btn_x + (gm->btn_w - sz) / 2 : pos;
        int iy = vert ? pos : gm->btn_y + (gm->btn_h - sz) / 2;
        // SYMBOLIC: in the clock's ink, so it follows the panel; no letter
        // tile for a missing file, which would read as a control nobody made.
        uint32_t ink = it->ink ? it->ink : p->text;
        if (it->accent) {
            int sq = across * 3 / 4;
            uui_fill_round_rect(s, ix + (sz - sq) / 2, iy + (sz - sq) / 2, sq, sq, gm->btn_r,
                                uui_state_bg(UTHEME_ACCENT, id == g_hovered ? UUI_STATE_HOVER : UUI_STATE_REST));
            ink = UTHEME_ACCENT_TEXT;
        }
        if (ico) ugfx_blit_tinted(s, ix + (sz - ico->w) / 2, iy + (sz - ico->h) / 2, ico->w, ico->h, ico->px, ico->w, ink);
        return;
    }
    int ch = ugfx_char_h();
    // `bg`, not the strip's: the glyph cells are painted opaque, so a lit item
    // would otherwise punch the strip's colour back through its own ground.
    bg = ink_bg(bg);
    if (vert) {
        // A COLUMN: the mark, the time and (if it fits) the date, each centred
        // on its own line, clipped to the column.
        int y = pos;
        if (id == T_CLOCK && g.mark) {
            int cx = gm->btn_x + gm->btn_w / 2, cy = y + ch / 2;
            if (g.mark == MARK_DND) {
                const struct uimg *ico = icon_get("tray-bell-dnd", ch);
                if (ico) ugfx_blit_tinted(s, cx - ico->w / 2, cy - ico->h / 2, ico->w, ico->h, ico->px, ico->w, p->text);
            } else {
                int d = ch / 3 > 4 ? ch / 3 : 4;
                uui_fill_round_rect(s, cx - d / 2, cy - d / 2, d, d, UUI_CAPSULE, p->accent);
            }
            y += ch + TRAY_PAD;
        }
        struct col_clock cc;
        if (id == T_CLOCK) {
            col_clock_layout(it->text, &cc);
        } else {
            cc.font = 0; cc.n = 1; cc.day = 0; cc.date = 0; cc.line_h = ch;
            snprintf(cc.line[0], sizeof cc.line[0], "%s", it->text);
        }
        const struct ugfx_font *was = cc.font ? ugfx_set_font(cc.font) : 0;
        for (int k = 0; k < cc.n + cc.day + cc.date; k++) {
            const char *t = k < cc.n ? cc.line[k] : col_clock_dim(&cc, k - cc.n);
            int tw = ugfx_text_width(t);
            int tx = tw < gm->btn_w ? gm->btn_x + (gm->btn_w - tw) / 2 : gm->btn_x;
            ugfx_draw_string_clipped(s, tx, y + k * cc.line_h, gm->btn_x + gm->btn_w - tx, t, k < cc.n ? p->text : p->dim, bg);
        }
        if (cc.font) ugfx_set_font(was);
        return;
    }
    int x = pos, w = len;
    if (id == T_CLOCK && g.mark) {
        int my = gm->btn_y + gm->btn_h / 2;
        if (g.mark == MARK_DND) {
            const struct uimg *ico = icon_get("tray-bell-dnd", ch);
            if (ico) ugfx_blit_tinted(s, x, my - ico->h / 2, ico->w, ico->h, ico->px, ico->w, p->text);
        } else {
            int d = ch / 3 > 4 ? ch / 3 : 4;
            uui_fill_round_rect(s, x + (ch - d) / 2, my - d / 2, d, d, UUI_CAPSULE, p->accent);
        }
        x += mark_w();
        w -= mark_w();
    }
    if (id == T_CLOCK && clock_two_lines()) {
        int pitch = clock_pitch();
        int y = gm->btn_y + (gm->btn_h - pitch - ch) / 2;
        // Right-aligned, both lines, against the screen edge. The date last:
        // its cell's empty top may cover the time's empty tail.
        ugfx_draw_string_clipped(s, x + w - ugfx_text_width(it->text), y, w, it->text, p->text, bg);
        ugfx_draw_string_clipped(s, x + w - ugfx_text_width(g.date), y + pitch, w, g.date, p->dim, bg);
        return;
    }
    ugfx_draw_string_clipped(s, x, gm->btn_y + (gm->btn_h - ch) / 2, w, it->text, p->text, bg);
}

void tray_draw(struct ugfx_surface *s) {
    if (!tb_told.ok || !tb_told.strip_ok) return;
    const struct ustrip_palette *p = tb_palette();
    struct tb_geom gm;
    tb_geom(&gm);
    struct draw_ctx c = { s, &gm, p };
    const struct ustyle_face *box = ustyle_face(USTYLE_TRAY, UUI_STATE_REST);
    if (box) {   // round all of it, as far as the show-desktop strip
        int left = tray_left(), bx, by, bw, bh, dx, dy, dw, dh;
        showdesk_rect(&dx, &dy, &dw, &dh);
        tb_slice(left, (tb_vertical() ? dy : dx) - 2 - left, &bx, &by, &bw, &bh);
        if (tb_vertical()) { bx = gm.btn_x; bw = gm.btn_w; }
        else               { by = gm.btn_y; bh = gm.btn_h; }
        ustyle_draw(s, box, bx, by, bw, bh, p->bar);
    }
    walk(draw_item, &c);
    // THE STRIP: a hairline at its inner end, lit while the pointer is on it.
    int x, y, w, h;
    showdesk_rect(&x, &y, &w, &h);
    int cut = gm.radius ? 2 : 0;
    if (tb_vertical()) {
        if (g_sd_hovered) ugfx_fill_rect(s, gm.btn_x, y + 1, gm.btn_w, h - 1 - cut, p->hover);
        ugfx_fill_rect(s, gm.btn_x + gm.btn_w / 4, y, gm.btn_w / 2, 1, p->edge);
    } else {
        if (g_sd_hovered) ugfx_fill_rect(s, x + 1, gm.btn_y, w - 1 - cut, gm.btn_h, p->hover);
        ugfx_fill_rect(s, x, gm.btn_y + gm.btn_h / 4, 1, gm.btn_h / 2, p->edge);
    }
}

// --- the rects toywm keeps --------------------------------------------------------------

struct sent { int key, x, y, w, h; };
static struct sent g_sent[T_N + 2];
static int g_nsent = -1;           // -1: nothing sent to this compositor yet

static int collect(struct sent *out) {
    int n = 0, sx, sy, sw, sh;
    int left = walk(0, 0);
    tb_slice(left, band_len() - left, &sx, &sy, &sw, &sh);
    out[n++] = (struct sent){ WIN_TRAY_ALL, sx, sy, sw, sh };
    struct boxes b;
    boxes(&b);
    for (int i = 0; i < T_N; i++)
        if (b.w[i] > 0) out[n++] = (struct sent){ KEY[i], b.x[i], b.y[i], b.w[i], b.h[i] };
    showdesk_rect(&sx, &sy, &sw, &sh);
    out[n++] = (struct sent){ WIN_TRAY_SHOWDESK, sx, sy, sw, sh };
    return n;
}

void tray_send_rects(void) {
    if (!tb_told.ok || !tb_told.strip_ok) return;
    struct sent now[T_N + 2];
    int n = collect(now);
    if (n == g_nsent && !memcmp(now, g_sent, (size_t)n * sizeof now[0])) return;
    for (int k = 0; k < n; k++)
        uapp_shell_win_ask(WIN_SHELL_WIN_TRAY_RECTS, (uint32_t)now[k].key, k ? 0 : WIN_RECT_FIRST, now[k].x,
                           now[k].y, now[k].w, now[k].h);
    memcpy(g_sent, now, (size_t)n * sizeof now[0]);
    g_nsent = n;
}

// --- the report ---------------------------------------------------------------------------

struct out { char *buf; int len, cap; };
static void put(struct out *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put(struct out *o, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(o->buf + o->len, (size_t)(o->cap - o->len), fmt, ap);
    va_end(ap);
    o->len = n < 0 ? o->len : n >= o->cap - o->len ? o->cap - 1 : o->len + n;
}

int tray_report(char *buf, int cap, int bx, int by) {
    struct out o = { buf, 0, cap };
    int left = tray_left();
    int x, y, w, h;
    showdesk_rect(&x, &y, &w, &h);
    // Along the strip the band's coordinates are the screen's.
    put(&o, "\"tray_x\":%d,\"tray_pressed\":%d,\"show_desktop\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,"
            "\"cy\":%d,\"hover\":%s},\"tray\":[",
        tb_vertical() ? by + left : bx + left, g_pressed, bx + x, by + y, w, h, bx + x + w / 2, by + y + h / 2,
        g_sd_hovered ? "true" : "false");
    for (int k = 0; k < g_nsent; k++) {
        const struct sent *e = &g_sent[k];
        const char *name = e->key == WIN_TRAY_ALL ? "all" : e->key == WIN_TRAY_SHOWDESK ? "show_desktop" : "?";
        for (int i = 0; i < T_N; i++) if (KEY[i] == e->key) name = NAME[i];
        put(&o, "%s{\"key\":%d,\"name\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}", k ? "," : "", e->key, name,
            bx + e->x, by + e->y, e->w, e->h);
    }
    put(&o, "],\"clock\":{\"text\":\"%s\",\"date\":\"%s\",\"day\":\"%s\",\"mark\":%d},\"items\":[",
        g.it[T_CLOCK].text, g.date, g.day, g.mark);
    for (int i = 0; i < T_N; i++)
        put(&o, "%s{\"name\":\"%s\",\"hidden\":%s,\"grouped\":%s,\"icon\":\"%s\",\"text\":\"%s\",\"accent\":%s,"
                "\"ink\":%u,\"moving\":%s}",
            i ? "," : "", NAME[i], g.it[i].hidden ? "true" : "false", g.it[i].absorbed ? "true" : "false",
            g.it[i].icon[0] ? icon_now(i) : "", i == T_CLOCK ? "" : g.it[i].text, g.it[i].accent ? "true" : "false",
            (unsigned)g.it[i].ink, g.it[i].anim ? "true" : "false");
    put(&o, "]");
    return o.len;
}

const char *tray_battery_icon(void) { return g.it[T_BATTERY].icon; }
uint32_t tray_battery_ink(void) { return g.it[T_BATTERY].ink; }
int tray_mark(void) { return g.mark; }
