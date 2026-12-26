// Task Manager's Performance page: a list of devices, each with its own
// small trace, and the selected one in full -- Windows' Performance tab.
// The network cards are devices here, which is where Windows puts
// Ethernet and what the Network tab on the roadmap asked for: per-card
// throughput, address, lease, and the connection log (QUERY_CONNLOG,
// the ring `netlog` reads).
//
// EVERY DEVICE IS SAMPLED EVERY TICK, the page showing or not, so a
// spike from before the page was opened is still on its chart.
//
// The device list is a widget of this file's own, not the toolkit's: a
// list whose rows draw a trace has one caller, and Toykit takes a
// widget on its second (CLAUDE.md, "a second real caller").
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "base/udate.h"
#include <stdlib.h>
#include <stdarg.h>
#include <time.h>
#include "rt/sys.h"
#include "base/ulog.h"
#include "net/udhcp.h"      // udhcp_lease_path()
#include "ui/ugfx.h"
#include "ui/uapp.h"
#include "ui/utheme.h"
#include "ui/uui_widget.h"
#include "ui/uui_primitives.h"
#include "ui/uui_layout.h"
#include "ui/uui_stackbar.h"   // Memory's composition
#include "ui/uui_label.h"
#include "ui/uui_segmented.h"
#include "ui/uui_toolbar.h"
#include "ui/uui_chart.h"
#include "ui/uui_table.h"
#include "ui/uui_focus.h"
#include "ui/uui_describe.h"
#include "base/human.h"
#include "base/uconf.h"
#include "base/udevice.h"
#include "base/ugrow.h"
#include "keyboard.h"
#include "query_abi.h"
#include "apps/system/taskmgr/tm_internal.h"

enum { ID_DEVICES = TM_ID_PERF, ID_CHART, ID_CONNS, ID_OPS, ID_TOP, ID_SPEED };

// The list's ORDER is not this enum's: Temperature sits under CPU when
// the machine has a sensor (dev_of() finds a kind).
enum dev_kind { DEV_CPU, DEV_MEM, DEV_DISK, DEV_NET, DEV_TEMP };
#define NET_MAX 4
#define DEV_MAX (4 + NET_MAX)

struct dev {
    enum dev_kind kind;
    char name[24];         // "Ethernet", the card's own name below it
    char line1[40], line2[40];
    struct uui_chart chart;
    char reading[40];      // the chart's top-right value
    // A network card's last counters, for its rate. By NAME, since the
    // record index can move when a card is hot-plugged.
    char card[16];
    unsigned long long rx, tx;
    unsigned long long rx_rate, tx_rate;
    int seen;
    int spark_shift;       // the device list's trace, gliding (tm_perf_glide())
};

static struct dev g_dev[DEV_MAX];
static int g_ndev;
static int g_sel;   // selected device index

static struct dev *dev_of(enum dev_kind k) {
    for (int i = 0; i < g_ndev; i++)
        if (g_dev[i].kind == k) return &g_dev[i];
    return 0;
}

// --- sampling -----------------------------------------------------------------

static unsigned long long g_disk_r, g_disk_w, g_disk_rrate, g_disk_wrate;
static int g_disk_seen;
// Operations as well as bytes, and what each took: QUERY_BLKSTAT's calls
// and nanoseconds, so a second's average is the change in both (iostat's
// r/s, w/s, r_await, w_await). Rates in thousandths, for "0.4".
static unsigned long long g_disk_rc, g_disk_wc, g_disk_rns, g_disk_wns;
static unsigned long long g_disk_rops_m, g_disk_wops_m, g_disk_rwait_us, g_disk_wwait_us;
static struct uui_chart g_ops_chart;
static char g_ops_val[24];
static int g_smooth;   // tm_perf_set_smooth()'s, for a card that appears later

// --- the Disk page's top users (base/uprocio.h, sampled with the model) ---

#define TOP_ROWS 5
static struct { int pid; char name[TM_NAME_MAX]; struct uprocio_rate r; } g_top[TOP_ROWS];
static int g_ntop;
static struct uui_table g_toptable;
static struct uui_label g_toplabel;
static const struct uui_table_column TOP_COLS[] = {
    { "Name", 0, UUI_TALIGN_LEFT },
    { "PID", 6, UUI_TALIGN_RIGHT },
    { "Read", 11, UUI_TALIGN_RIGHT },
    { "Write", 11, UUI_TALIGN_RIGHT },
    { "Reads/s", 8, UUI_TALIGN_RIGHT },
    { "Writes/s", 8, UUI_TALIGN_RIGHT },
};

static void top_cell(void *ctx, int row, int col, char *out, int cap);

// The busiest by bytes a second, read + write; an idle second lists
// nobody rather than five zeros.
static void read_top(void) {
    g_ntop = 0;
    struct uprocio_rate r;
    for (int i = 0; uprocio_rate_at(&g_io, i, &r); i++) {
        unsigned long long b = r.read_bps + r.write_bps;
        if (!b) continue;
        int at = g_ntop;
        while (at > 0 && g_top[at - 1].r.read_bps + g_top[at - 1].r.write_bps < b) at--;
        if (at >= TOP_ROWS) continue;
        int last = g_ntop < TOP_ROWS ? g_ntop : TOP_ROWS - 1;
        for (int k = last; k > at; k--) g_top[k] = g_top[k - 1];
        g_top[at].pid = r.pid;
        g_top[at].r = r;
        int pr = r.pid ? tm_proc_row(r.pid) : -1;
        strlcpy(g_top[at].name, r.pid == 0 ? "Kernel" : pr >= 0 ? g_proc[pr].title : "?",
                sizeof g_top[at].name);
        if (g_ntop < TOP_ROWS) g_ntop++;
    }
    uui_table_set_rows(&g_toptable, g_ntop);
}

// A per-second count in thousandths, as "301" or "0.4".
static void ops_str(char *out, int cap, unsigned long long m) {
    if (m < 10000) snprintf(out, (size_t)cap, "%llu.%llu", m / 1000, m / 100 % 10);
    else snprintf(out, (size_t)cap, "%llu", m / 1000);
}

// An average in microseconds, as "0.21 ms" or "-" when nothing ran.
static void wait_str(char *out, int cap, unsigned long long us, unsigned long long ops_m) {
    if (!ops_m) { snprintf(out, (size_t)cap, "-"); return; }
    snprintf(out, (size_t)cap, "%llu.%02llu ms", us / 1000, us / 10 % 100);
}

static void rate_str(char *out, int cap, unsigned long long bps) {
    char h[16];
    human_size_iec(h, sizeof h, bps);
    snprintf(out, (size_t)cap, "%s/s", h);
}

static struct dev *net_dev(const char *card) {
    for (int i = 0; i < g_ndev; i++)
        if (g_dev[i].kind == DEV_NET && strcmp(g_dev[i].card, card) == 0) return &g_dev[i];
    if (g_ndev >= DEV_MAX) return 0;
    struct dev *d = &g_dev[g_ndev++];
    memset(d, 0, sizeof *d);
    d->kind = DEV_NET;
    strlcpy(d->name, "Ethernet", sizeof d->name);
    strlcpy(d->card, card, sizeof d->card);
    uui_chart_init(&d->chart, "Receive + send (darker: send)");
    uui_chart_set_interval(&d->chart, (int)tm_interval_ms());
    uui_chart_set_scale(&d->chart, 0);
    uui_chart_set_smooth(&d->chart, g_smooth);
    d->chart.card = 1;
    return d;
}

// Bytes over the MEASURED interval since the last sample, not the
// nominal tick: a late tick (a blocked service request, a loaded
// machine) would otherwise chart several ticks' traffic as one's.
static unsigned long long g_sample_ns, g_interval_ms = TM_REFRESH_MS;

static unsigned long long per_second(unsigned long long now, unsigned long long was) {
    return (now > was ? now - was : 0) * 1000ULL / g_interval_ms;
}

// The legend's words, one pair per core, grown with g_ncore. The chart
// holds pointers into this array, so they are set again after any grow.
static struct core_text { char name[16], value[8]; } *g_core_text;
static int g_core_text_cap;

// THE LINES FIRST, THEN THEIR WORDS: the chart's labels point into
// g_core_text, so a grow that moved it followed by a failed set_lines
// would leave them pointing at the freed block. A grow that fails moves
// nothing, and the lines go back to what had words.
static void sample_cores(struct uui_chart *c) {
    int n = g_ncore, had = c->nlines;
    if (n != c->nlines && !uui_chart_set_lines(c, n)) {
        ulogf("taskmgr: out of memory for %d CPU lines\n", n);   // keeps the lines it had
        return;
    }
    if (!UGROW(g_core_text, g_core_text_cap, n > 0 ? n : 1)) {
        uui_chart_set_lines(c, had < n ? had : n);   // a shrink: it cannot fail
        ulogf("taskmgr: out of memory for %d CPU lines\n", n);
        return;
    }
    for (int k = 0; k < n; k++) {
        snprintf(g_core_text[k].name, sizeof g_core_text[k].name, "CPU %u", g_core[k].index);
        snprintf(g_core_text[k].value, sizeof g_core_text[k].value, "%u%%", g_core[k].pm / 10);
        uui_chart_set_line_label(c, k, g_core_text[k].name, g_core_text[k].value);
        uui_chart_push_line(c, k, g_core[k].pm / 10);
    }
}

// --- Temperature: QUERY_THERMAL's sensors, a line each ---------------------

// The records, and the legend's words, grown with the sensors; the chart
// holds pointers into g_therm_text, so they are set again after a grow
// (sample_cores()'s order: the lines first, then their words).
static struct query_thermal *g_therm;
static int g_ntherm, g_therm_cap;
static struct therm_text { char name[16], value[12]; } *g_therm_text;
static int g_therm_text_cap;
static int g_primary;              // the sensor the page leads with: a zone, else the package
static char g_ref_text[2][32];

static int read_therm(void) {
    int n = 0;
    struct query_thermal t;
    QUERY_FOREACH(QUERY_THERMAL, t, i) {
        if (!UGROW(g_therm, g_therm_cap, n + 1)) break;
        t.name[sizeof t.name - 1] = 0;
        t.path[sizeof t.path - 1] = 0;
        t.why[sizeof t.why - 1] = 0;
        g_therm[n++] = t;
    }
    g_ntherm = n;
    g_primary = 0;
    for (int i = 0; i < n; i++)
        if (g_therm[i].kind == QUERY_THERMAL_ZONE) { g_primary = i; break; }
    return n;
}

static int whole_c(int64_t mc) { return (int)((mc >= 0 ? mc + 500 : mc - 500) / 1000); }

// A zone by its own name without ACPI's padding ("TZ0_" -> "TZ0").
static void sensor_name(const struct query_thermal *t, char *out, int cap) {
    strlcpy(out, t->name, (size_t)cap);
    int n = (int)strlen(out);
    while (t->kind == QUERY_THERMAL_ZONE && n > 1 && out[n - 1] == '_') out[--n] = 0;
}

static void sample_temp(struct dev *d) {
    struct uui_chart *c = &d->chart;
    int n = read_therm(), had = c->nlines;
    if (!n) return;
    if (n != c->nlines && !uui_chart_set_lines(c, n)) return;
    if (!UGROW(g_therm_text, g_therm_text_cap, n)) {
        uui_chart_set_lines(c, had < n ? had : n);
        return;
    }
    int64_t top = 0;
    for (int k = 0; k < n; k++) {
        const struct query_thermal *t = &g_therm[k];
        int deg = (t->flags & QUERY_THERMAL_VALID) ? whole_c(t->temp_mc) : 0;
        sensor_name(t, g_therm_text[k].name, sizeof g_therm_text[k].name);
        if (t->flags & QUERY_THERMAL_VALID) snprintf(g_therm_text[k].value, sizeof g_therm_text[k].value, "%d °C", deg);
        else strlcpy(g_therm_text[k].value, "?", sizeof g_therm_text[k].value);
        uui_chart_set_line_label(c, k, g_therm_text[k].name, g_therm_text[k].value);
        uui_chart_push_line(c, k, deg > 0 ? (uint32_t)deg : 0);
        if (t->critical_mc != QUERY_THERMAL_NONE && t->critical_mc > top) top = t->critical_mc;
    }
    // A fixed scale, so the trips are lines: ten degrees over the highest
    // critical, rounded up to ten.
    int scale = top ? (whole_c(top) + 10 + 9) / 10 * 10 : 110;
    uui_chart_set_scale(c, (uint32_t)scale);
    const struct query_thermal *p = &g_therm[g_primary];
    uui_chart_clear_refs(c);
    if (p->critical_mc != QUERY_THERMAL_NONE && p->kind == QUERY_THERMAL_ZONE) {
        snprintf(g_ref_text[0], sizeof g_ref_text[0], "Shuts down %d °C", whole_c(p->critical_mc));
        uui_chart_add_ref(c, (uint32_t)whole_c(p->critical_mc), UUI_ROLE(severity[UTHEME_SEV_ERROR]), g_ref_text[0]);
    }
    if (p->passive_mc != QUERY_THERMAL_NONE) {
        snprintf(g_ref_text[1], sizeof g_ref_text[1], "Slows down %d °C", whole_c(p->passive_mc));
        uui_chart_add_ref(c, (uint32_t)whole_c(p->passive_mc), UUI_ROLE(severity[UTHEME_SEV_WARNING]), g_ref_text[1]);
    }
    int deg = (p->flags & QUERY_THERMAL_VALID) ? whole_c(p->temp_mc) : 0;
    uui_chart_push(c, deg > 0 ? (uint32_t)deg : 0);
    snprintf(d->reading, sizeof d->reading, "%s", g_therm_text[g_primary].value);
    snprintf(d->line1, sizeof d->line1, "%s", g_therm_text[g_primary].value);
    if (p->max_mc != QUERY_THERMAL_NONE) snprintf(d->line2, sizeof d->line2, "highest %d °C", whole_c(p->max_mc));
    else d->line2[0] = 0;
}

void tm_perf_sample(void) {
    char a[16], b[16];
    unsigned long long t = sys_monotonic_ns();
    if (g_sample_ns && t > g_sample_ns) {
        g_interval_ms = (t - g_sample_ns) / 1000000ULL;
        if (!g_interval_ms) g_interval_ms = 1;
    }
    g_sample_ns = t;

    struct dev *cpu = dev_of(DEV_CPU);
    // The machine's total in the main series -- the device list's trace
    // reads it -- and a line per core, which is what the page draws.
    uui_chart_push(&cpu->chart, g_cpu_pm / 10);
    sample_cores(&cpu->chart);
    snprintf(cpu->reading, sizeof cpu->reading, "%u%%", g_cpu_pm / 10);
    snprintf(cpu->line1, sizeof cpu->line1, "%u%%", g_cpu_pm / 10);
    snprintf(cpu->line2, sizeof cpu->line2, "%d processes", g_nproc);

    struct dev *temp = dev_of(DEV_TEMP);
    if (temp) sample_temp(temp);

    struct dev *mem = dev_of(DEV_MEM);
    uui_chart_set_scale(&mem->chart, (uint32_t)(g_mem_total >> 10));
    uui_chart_push(&mem->chart, (uint32_t)(g_mem_used >> 10));
    human_size_iec(a, sizeof a, g_mem_used);
    human_size_iec(b, sizeof b, g_mem_total);
    snprintf(mem->reading, sizeof mem->reading, "%s of %s", a, b);
    snprintf(mem->line1, sizeof mem->line1, "%s / %s", a, b);
    snprintf(mem->line2, sizeof mem->line2, "%llu%%",
             g_mem_total ? g_mem_used * 100ULL / g_mem_total : 0ULL);

    // Disk: every block transfer, read and written -- QUERY_BLKSTAT is
    // the whole machine's, not per device.
    unsigned long long r = 0, w = 0, rc = 0, wc = 0, rns = 0, wns = 0;
    struct query_blkstat bs;
    QUERY_FOREACH(QUERY_BLKSTAT, bs, i) {
        if (!strcmp(bs.name, "read"))  { r += bs.sectors * 512ULL; rc += bs.calls; rns += bs.ns; }
        if (!strcmp(bs.name, "write")) { w += bs.sectors * 512ULL; wc += bs.calls; wns += bs.ns; }
    }
    if (g_disk_seen) {
        g_disk_rrate = per_second(r, g_disk_r);
        g_disk_wrate = per_second(w, g_disk_w);
        g_disk_rops_m = per_second(rc * 1000, g_disk_rc * 1000);
        g_disk_wops_m = per_second(wc * 1000, g_disk_wc * 1000);
        g_disk_rwait_us = rc > g_disk_rc ? (rns - g_disk_rns) / (rc - g_disk_rc) / 1000 : 0;
        g_disk_wwait_us = wc > g_disk_wc ? (wns - g_disk_wns) / (wc - g_disk_wc) / 1000 : 0;
    }
    g_disk_r = r; g_disk_w = w; g_disk_seen = 1;
    g_disk_rc = rc; g_disk_wc = wc; g_disk_rns = rns; g_disk_wns = wns;
    uui_chart_push_split(&g_ops_chart, (uint32_t)((g_disk_rops_m + g_disk_wops_m) / 1000),
                         (uint32_t)(g_disk_wops_m / 1000));
    {
        char o[16];
        ops_str(o, sizeof o, g_disk_rops_m + g_disk_wops_m);
        snprintf(g_ops_val, sizeof g_ops_val, "%s /s", o);
    }
    struct dev *disk = dev_of(DEV_DISK);
    uui_chart_push_split(&disk->chart, (uint32_t)(g_disk_rrate + g_disk_wrate),
                         (uint32_t)g_disk_wrate);
    rate_str(a, sizeof a, g_disk_rrate);
    rate_str(b, sizeof b, g_disk_wrate);
    snprintf(disk->reading, sizeof disk->reading, "R %s  W %s", a, b);
    snprintf(disk->line1, sizeof disk->line1, "R %s", a);
    snprintf(disk->line2, sizeof disk->line2, "W %s", b);

    struct query_netdev nd;
    QUERY_FOREACH(QUERY_NETDEV, nd, j) {
        struct dev *d = net_dev(nd.name);
        if (!d) break;
        if (d->seen) {
            d->rx_rate = per_second(nd.rx_bytes, d->rx);
            d->tx_rate = per_second(nd.tx_bytes, d->tx);
        }
        d->rx = nd.rx_bytes; d->tx = nd.tx_bytes; d->seen = 1;
        uui_chart_push_split(&d->chart, (uint32_t)(d->rx_rate + d->tx_rate), (uint32_t)d->tx_rate);
        rate_str(a, sizeof a, d->rx_rate);
        rate_str(b, sizeof b, d->tx_rate);
        snprintf(d->reading, sizeof d->reading, "R %s  S %s", a, b);
        strlcpy(d->line1, d->card, sizeof d->line1);
        snprintf(d->line2, sizeof d->line2, "R %s  S %s", a, b);
    }
    for (int i = 0; i < g_ndev; i++) uui_chart_set_value(&g_dev[i].chart, g_dev[i].reading);
}

// --- the device list: this file's own widget ------------------------------------

struct devlist { int x, y, w, h; int hovered, focused; };
static struct devlist g_list = { .hovered = -1 };

// Every inset from the font (userland/CLAUDE.md, "Layout is
// FONT-DERIVED"): a quarter line of padding, three text lines.
static int pad(void) { int p = ugfx_char_h() / 4; return p > 2 ? p : 2; }
static int item_h(void) { return ugfx_char_h() * 3 + 3 * pad(); }

static void dl_natural_size(const void *w, int *ow, int *oh) {
    (void)w;
    if (ow) *ow = ugfx_char_w() * 15;
    if (oh) *oh = item_h() * 3;
}
static void dl_set_geometry(void *w, int x, int y, int ww, int hh) {
    struct devlist *l = w;
    l->x = x; l->y = y; l->w = ww; l->h = hh;
}
static void dl_bounds(const void *w, int *x, int *y, int *ww, int *hh) {
    const struct devlist *l = w;
    *x = l->x; *y = l->y; *ww = l->w; *hh = l->h;
}
static int dl_at(const struct devlist *l, int cx, int cy) {
    if (cx < l->x || cx >= l->x + l->w || cy < l->y) return -1;
    int i = (cy - l->y) / item_h();
    return i < g_ndev ? i : -1;
}

// A trace in a box: the chart's last SPARK_N samples (32 s at High),
// newest at the right edge. GLIDING -- the chart's smooth flag, and a
// column wide enough to glide (UUI_CHART_GLIDE_MIN_Q16) -- the sample
// before the newest is at the edge and the trace `shift` pixels on, as
// uui_chart draws its own lines. At the list's usual width a column is
// about a pixel, so it steps.
#define SPARK_N 64
static int spark_w(void) { return ugfx_char_h() * 4; }
static int32_t spark_col(const struct uui_chart *c, int w) {
    int n = c->count < SPARK_N ? c->count : SPARK_N;
    return n >= 2 && w > 3 ? (int32_t)(((int64_t)(w - 3) << 16) / (n - 1)) : 0;
}
static void spark(struct ugfx_surface *s, int x, int y, int w, int h, const struct uui_chart *c,
                  int shift) {
    uui_card_frame(s, x, y, w, h, uui_control_radius(0), UTHEME_SEPARATOR, UTHEME_WHITE);
    int n = c->count < SPARK_N ? c->count : SPARK_N;
    if (n < 2) return;
    int behind = c->smooth && spark_col(c, w) >= UUI_CHART_GLIDE_MIN_Q16;
    int all = n + behind <= c->count ? n + behind : n;   // the newest, coming in
    uint32_t max = c->scale_max;
    if (!max) for (int i = 0; i < all; i++) if (uui_chart_recent(c, i) > max) max = uui_chart_recent(c, i);
    if (!max) max = 1;
    int xs[SPARK_N + 1], ys[SPARK_N + 1], m = 0;
    for (int i = all - 1; i >= 0; i--, m++) {      // oldest first, left to right
        xs[m] = x + 1 + (w - 3) * (n - 1 - i + behind) / (n - 1) - (behind ? shift : 0);
        uint32_t v = uui_chart_recent(c, i);
        if (v > max) v = max;
        ys[m] = y + h - 2 - (int)((unsigned long long)(h - 3) * v / max);
    }
    struct ugfx_clip was;
    ugfx_clip_save(s, &was);
    if (behind) ugfx_clip_intersect(s, x + 1, y + 1, w - 2, h - 2);
    ugfx_draw_polyline(s, xs, ys, m, 0, UTHEME_ACCENT, GEOM_AA);
    ugfx_clip_restore(s, &was);
}

static void dl_draw(struct ugfx_surface *s, const void *w) {
    const struct devlist *l = w;
    int ih = item_h(), ch = ugfx_char_h();
    for (int i = 0; i < g_ndev; i++) {
        int y = l->y + i * ih;
        if (y >= l->y + l->h) break;
        uint32_t bg = i == g_sel ? UTHEME_SELECTION
                    : i == l->hovered ? uui_state_bg(UTHEME_PANEL_BG, UUI_STATE_HOVER)
                    : UTHEME_PANEL_BG;
        int p = pad();
        if (i == g_sel) uui_select_fill(s, l->x, y, l->w, ih - p / 2, l->focused);   // its edge is the focus ring
        else ugfx_fill_rect(s, l->x, y, l->w, ih - p / 2, UTHEME_PANEL_BG);
        if (i != g_sel && i == l->hovered) uui_fill_round_rect(s, l->x, y, l->w, ih - p / 2, uui_select_radius(0), bg);
        int sw = spark_w(), sx = l->x + p;
        spark(s, sx, y + p, sw, ih - 2 * p, &g_dev[i].chart, g_dev[i].spark_shift);
        int tx = sx + sw + 2 * p, avail = l->x + l->w - tx - p;
        int ty = y + p;
        const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
        uint32_t fg = UTHEME_TEXT, dim = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);
        if (i == g_sel) { fg = UTHEME_SELECTION_TEXT; dim = utheme_on_selection(dim); }
        ugfx_draw_string_clipped(s, tx, ty, avail, g_dev[i].name, fg, bg);
        ugfx_set_font(was);
        ugfx_draw_string_clipped(s, tx, ty + ch, avail, g_dev[i].line1, dim, bg);
        ugfx_draw_string_clipped(s, tx, ty + 2 * ch, avail, g_dev[i].line2, dim, bg);
    }
}

static int dl_hit(const void *w, int cx, int cy) {
    const struct devlist *l = w;
    return uui_hit(l->x, l->y, l->w, l->h, cx, cy);
}
static void select_dev(int i);
static int dl_press(void *w, int cx, int cy, unsigned mods) {
    (void)mods;
    int i = dl_at(w, cx, cy);
    if (i < 0 || i == g_sel) return 0;
    select_dev(i);
    return 1;
}
static int dl_release(void *w, int cx, int cy) { (void)w; (void)cx; (void)cy; return 0; }
static int dl_motion(void *w, int cx, int cy, unsigned buttons) {
    (void)buttons;
    struct devlist *l = w;
    int i = dl_at(l, cx, cy);
    if (i == l->hovered) return 0;
    l->hovered = i;
    return 1;
}
static int dl_key(void *w, int key, unsigned mods) {
    (void)w; (void)mods;
    if (key == KEY_ARROW_UP && g_sel > 0) { select_dev(g_sel - 1); return 1; }
    if (key == KEY_ARROW_DOWN && g_sel < g_ndev - 1) { select_dev(g_sel + 1); return 1; }
    return 0;
}
static int dl_accepts_focus(const void *w) { (void)w; return 1; }
static void dl_set_focused(void *w, int f) { ((struct devlist *)w)->focused = f; }
static void dl_describe(const void *w, const struct uui_describe *d) {
    const struct devlist *l = w;
    uui_describe_int(d, "item_h", item_h());
    uui_describe_int(d, "count", g_ndev);
    uui_describe_int(d, "selected", g_sel);
    (void)l;
}

static const struct uui_widget_ops devlist_ops = {
    .natural_size = dl_natural_size, .set_geometry = dl_set_geometry, .bounds = dl_bounds,
    .draw = dl_draw, .hit = dl_hit, .press = dl_press, .release = dl_release,
    .motion = dl_motion, .key = dl_key, .accepts_focus = dl_accepts_focus,
    .set_focused = dl_set_focused, .describe = dl_describe,
};

// --- the detail side ---------------------------------------------------------------

#define STATS 12
static struct uui_label g_title, g_subtitle, g_spacer;
// Memory's composition: four rows summing to In use (base/umemcomp.h),
// and a fifth only while a balloon's lent memory counts in the total.
static struct uui_stackbar g_comp;
enum { COMP_APPS, COMP_SHARED, COMP_GRAPHICS, COMP_KERNEL, COMP_LENT, COMP_COUNT };

static void fill_comp(void) {
    // From the theme on every fill, so a theme change follows.
    g_comp.seg[COMP_APPS].color = UTHEME_ACCENT;
    g_comp.seg[COMP_SHARED].color = ugfx_blend(UTHEME_WHITE, UTHEME_ACCENT, 110);
    g_comp.seg[COMP_GRAPHICS].color = utheme_action(UTHEME_ACT_ARRANGE);
    g_comp.seg[COMP_KERNEL].color = ugfx_blend(UTHEME_TEXT, UTHEME_WHITE, 70);
    g_comp.seg[COMP_LENT].color = utheme_action(UTHEME_ACT_VIEW);
    const unsigned long long v[COMP_COUNT] = { g_mem_comp.apps, g_mem_comp.shared,
                                               g_mem_comp.graphics, g_mem_comp.kernel,
                                               g_mem_comp.lent };
    int count = g_mem_comp.lent ? COMP_COUNT : COMP_LENT;
    int relayout = g_comp.count != count;   // a legend row more or less
    g_comp.count = count;                   // first: _set() ignores an index past it
    for (int i = 0; i < count; i++) {
        char t[16];
        human_size_iec(t, sizeof t, v[i]);
        uui_stackbar_set(&g_comp, i, v[i], t);
    }
    if (relayout) tm_relayout();
}
static char g_title_text[32], g_subtitle_text[64];
static struct uui_label g_key[STATS], g_val[STATS];
static char g_key_text[STATS][24], g_val_text[STATS][48];
static int g_nstats;

// The connection log, newest first.
#define CONNS_MAX 32
static struct query_connlog g_conns[CONNS_MAX];
static int g_nconns;
static long long g_local_offset;   // netlog.c's: time() is local, QUERY_CLOCK's utc is not
static struct uui_table g_conntable;
static const struct uui_table_column CONN_COLS[] = {
    { "Time", 8, UUI_TALIGN_LEFT }, { "Dir", 4, UUI_TALIGN_LEFT },
    { "Proto", 6, UUI_TALIGN_LEFT }, { "Program", 10, UUI_TALIGN_LEFT },
    { "Remote", 0, UUI_TALIGN_LEFT },
};

static void conn_cell(void *ctx, int row, int col, char *out, int cap) {
    (void)ctx;
    out[0] = '\0';
    if (row < 0 || row >= g_nconns) return;
    const struct query_connlog *r = &g_conns[row];
    unsigned long long ip = r->remote_ip;
    switch (col) {
    case 0: {
        time_t t = (time_t)((long long)r->utc + g_local_offset);
        struct tm tm;
        if (r->utc && gmtime_r(&t, &tm))
            udate_format_tm(out, (unsigned long)cap, &tm, UDATE_TIME | UDATE_SECONDS);
        break;
    }
    case 1: strlcpy(out, r->direction == QUERY_CONNLOG_IN ? "in" : "out", (size_t)cap); break;
    case 2: strlcpy(out, r->proto == 6 ? "tcp" : r->proto == 17 ? "udp" : r->proto == 1 ? "icmp" : "?",
                    (size_t)cap); break;
    case 3: strlcpy(out, r->comm[0] ? r->comm : "-", (size_t)cap); break;
    case 4:
        if (r->remote_port)
            snprintf(out, (size_t)cap, "%llu.%llu.%llu.%llu:%llu%s%s%s", (ip >> 24) & 255,
                     (ip >> 16) & 255, (ip >> 8) & 255, ip & 255,
                     (unsigned long long)r->remote_port, r->host[0] ? " (" : "", r->host,
                     r->host[0] ? ")" : "");
        else
            snprintf(out, (size_t)cap, "%llu.%llu.%llu.%llu", (ip >> 24) & 255,
                     (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
        break;
    default: break;
    }
}

static void read_conns(void) {
    static struct query_connlog all[128];
    int n = 0;
    struct query_connlog r;
    QUERY_FOREACH(QUERY_CONNLOG, r, i) {
        if (n < 128) all[n++] = r;
    }
    g_nconns = 0;
    for (int i = n - 1; i >= 0 && g_nconns < CONNS_MAX; i--) g_conns[g_nconns++] = all[i];
    uui_table_set_rows(&g_conntable, g_nconns);
}

static void add_stat(const char *k, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void add_stat(const char *k, const char *fmt, ...) {
    if (g_nstats >= STATS) return;
    strlcpy(g_key_text[g_nstats], k, sizeof g_key_text[0]);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_val_text[g_nstats], sizeof g_val_text[0], fmt, ap);
    va_end(ap);
    g_nstats++;
}

static void top_cell(void *ctx, int row, int col, char *out, int cap) {
    (void)ctx;
    out[0] = '\0';
    if (row < 0 || row >= g_ntop) return;
    const struct uprocio_rate *r = &g_top[row].r;
    switch (col) {
    case 0: strlcpy(out, g_top[row].name, (size_t)cap); break;
    case 1: if (g_top[row].pid) snprintf(out, (size_t)cap, "%d", g_top[row].pid); break;
    case 2: rate_str(out, cap, r->read_bps); break;
    case 3: rate_str(out, cap, r->write_bps); break;
    case 4: ops_str(out, cap, r->read_mops); break;
    case 5: ops_str(out, cap, r->write_mops); break;
    default: break;
    }
}

static void ip_str(char *out, int cap, unsigned long long ip) {
    snprintf(out, (size_t)cap, "%llu.%llu.%llu.%llu", (ip >> 24) & 255, (ip >> 16) & 255,
             (ip >> 8) & 255, ip & 255);
}

static int mask_bits(unsigned long long m) {
    int n = 0;
    for (int i = 0; i < 32; i++) if (m & (1ULL << i)) n++;
    return n;
}

static void fill_stats(void) {
    char a[16], b[16];
    g_nstats = 0;
    const struct dev *d = &g_dev[g_sel];
    switch (d->kind) {
    case DEV_CPU: {
        strlcpy(g_title_text, "CPU", sizeof g_title_text);
        // Asked ONCE: none of it changes, and CPUID is a VM exit.
        static char brand[64];
        static int ncpu = -1, ncores;
        if (!brand[0]) udevice_cpu_brand(brand, sizeof brand);
        if (ncpu < 0) {
            ncpu = 0;
            struct query_cpu qc;
            QUERY_FOREACH(QUERY_CPUS, qc, i)
                if (qc.flags & QUERY_CPU_ENABLED) ncpu++;
            if (!ncpu) ncpu = 1;   // no MADT: only this one was counted
            static struct cpu_info ci;   // 300+ bytes: not a stack local
            ncores = sys_cpu_info(&ci) == 0 ? udevice_cpu_cores(&ci, ncpu) : 0;
        }
        strlcpy(g_subtitle_text, brand, sizeof g_subtitle_text);
        unsigned long long s = sys_monotonic_ns() / 1000000000ULL;
        add_stat("Utilization", "%u%%", g_cpu_pm / 10);
        add_stat("Processes", "%d", g_nproc);
        add_stat("Threads", "%d", g_threads);
        add_stat("Up time", "%llu:%02llu:%02llu", s / 3600, (s / 60) % 60, s % 60);
        if (ncores) add_stat("Cores", "%d", ncores);
        add_stat("Logical CPUs", "%d", ncpu);
        // Windows' Task Manager has no such line; it exists because a
        // core can be online and run nothing (smp=park).
        add_stat("Running processes", "%d of %d", g_ncore_sched, ncpu);
        break;
    }
    case DEV_TEMP: {
        strlcpy(g_title_text, "Temperature", sizeof g_title_text);
        if (!g_ntherm) break;
        const struct query_thermal *p = &g_therm[g_primary];
        if (p->kind == QUERY_THERMAL_ZONE)
            snprintf(g_subtitle_text, sizeof g_subtitle_text, "%s, the firmware's thermal zone", p->path);
        else
            strlcpy(g_subtitle_text, "the processor's own sensors", sizeof g_subtitle_text);
        add_stat("Temperature", "%s", g_therm_text[g_primary].value);
        if (p->max_mc != QUERY_THERMAL_NONE) add_stat("Highest this boot", "%d °C", whole_c(p->max_mc));
        if (p->passive_mc != QUERY_THERMAL_NONE) add_stat("Slows down at", "%d °C", whole_c(p->passive_mc));
        if (p->critical_mc != QUERY_THERMAL_NONE)
            add_stat(p->kind == QUERY_THERMAL_ZONE ? "Shuts down at" : "Its limit (TjMax)", "%d °C",
                     whole_c(p->critical_mc));
        if (p->kind == QUERY_THERMAL_ZONE) {
            if (!(p->flags & QUERY_THERMAL_PASSIVE)) add_stat("Cooling", "not slowed");
            else if (p->flags & QUERY_THERMAL_APPLIED) add_stat("Cooling", "slowed to %llu%%", (unsigned long long)p->perf_pct);
            else add_stat("Cooling", "%llu%%, not applied: %s", (unsigned long long)p->perf_pct, p->why);
        }
        // Each sensor's reading is in the chart's legend, a line each.
        break;
    }
    case DEV_MEM: {
        strlcpy(g_title_text, "Memory", sizeof g_title_text);
        struct query_meminfo mi;
        int have = sys_query_record(QUERY_MEMINFO, 0, &mi, sizeof mi) >= (int)sizeof mi;
        // The total from the same read as the lent figure: the sampled
        // one can be a tick old, from before the host's request.
        human_size_iec(a, sizeof a, have ? mi.frame_total * mi.frame_bytes : g_mem_total);
        if (have && mi.host_lent_bytes) {
            // Lent memory is out of the total (Linux's rule), or in it as
            // used while pressure can take it back.
            human_size_iec(b, sizeof b, mi.host_lent_bytes);
            snprintf(g_subtitle_text, sizeof g_subtitle_text,
                     mi.host_lent_in_total ? "%s usable, %s of it lent to the host"
                                           : "%s usable (%s lent to the host)", a, b);
        } else {
            snprintf(g_subtitle_text, sizeof g_subtitle_text, "%s usable", a);
        }
        fill_comp();
        human_size_iec(a, sizeof a, g_mem_used);
        add_stat("In use", "%s", a);
        human_size_iec(a, sizeof a, g_mem_total - g_mem_used);
        add_stat("Available", "%s", a);
        if (have) {
            if (mi.host_report_on) {   // part of Available: costs the host nothing until used
                human_size_iec(a, sizeof a, mi.host_held_bytes);
                add_stat("Returned to host", "%s", a);
            }
            if (mi.host_lent_bytes) {   // NOT available: out of the total, or in use
                human_size_iec(a, sizeof a, mi.host_lent_bytes);
                add_stat("Lent to host", "%s", a);
            }
            human_size_iec(a, sizeof a, mi.heap_used_bytes);
            human_size_iec(b, sizeof b, mi.heap_total_bytes);
            add_stat("Kernel heap", "%s of %s", a, b);
            add_stat("Page size", "%llu bytes", (unsigned long long)mi.frame_bytes);
        }
        break;
    }
    case DEV_DISK: {
        strlcpy(g_title_text, "Disk", sizeof g_title_text);
        strlcpy(g_subtitle_text, "every block device", sizeof g_subtitle_text);
        rate_str(a, sizeof a, g_disk_rrate);
        add_stat("Read", "%s", a);
        rate_str(a, sizeof a, g_disk_wrate);
        add_stat("Write", "%s", a);
        ops_str(a, sizeof a, g_disk_rops_m);
        add_stat("Reads per second", "%s", a);
        ops_str(a, sizeof a, g_disk_wops_m);
        add_stat("Writes per second", "%s", a);
        wait_str(a, sizeof a, g_disk_rwait_us, g_disk_rops_m);
        add_stat("Average read", "%s", a);
        wait_str(a, sizeof a, g_disk_wwait_us, g_disk_wops_m);
        add_stat("Average write", "%s", a);
        human_size_iec(a, sizeof a, g_disk_r);
        add_stat("Read since boot", "%s", a);
        human_size_iec(a, sizeof a, g_disk_w);
        add_stat("Written since boot", "%s", a);
        struct query_fsinfo fs;
        QUERY_FOREACH(QUERY_FSINFO, fs, i) {
            if (!(fs.flags & QUERY_FS_MOUNTED) || !fs.total_bytes) continue;
            human_size_iec(a, sizeof a, fs.used_bytes);
            human_size_iec(b, sizeof b, fs.total_bytes);
            char k[24];
            snprintf(k, sizeof k, "%s (%s)", fs.point, fs.name);
            add_stat(k, "%s of %s", a, b);
        }
        read_top();
        break;
    }
    case DEV_NET: {
        strlcpy(g_title_text, "Ethernet", sizeof g_title_text);
        struct query_netdev nd;
        int found = 0;
        QUERY_FOREACH(QUERY_NETDEV, nd, i) if (!strcmp(nd.name, d->card)) { found = 1; break; }
        snprintf(g_subtitle_text, sizeof g_subtitle_text, "%s, %s", d->card,
                 found ? nd.driver : "gone");
        if (!found) break;
        rate_str(a, sizeof a, d->rx_rate);
        add_stat("Receive", "%s", a);
        rate_str(a, sizeof a, d->tx_rate);
        add_stat("Send", "%s", a);
        human_size_iec(a, sizeof a, nd.rx_bytes);
        add_stat("Received", "%s, %llu packets", a, (unsigned long long)nd.rx_packets);
        human_size_iec(a, sizeof a, nd.tx_bytes);
        add_stat("Sent", "%s, %llu packets", a, (unsigned long long)nd.tx_packets);
        add_stat("Dropped", "%llu in, %llu out", (unsigned long long)nd.rx_dropped,
             (unsigned long long)nd.tx_dropped);
        if (nd.ip) {
            ip_str(a, sizeof a, nd.ip);
            add_stat("IPv4 address", "%s / %d", a, mask_bits(nd.netmask));
            ip_str(a, sizeof a, nd.gateway);
            add_stat("Gateway", "%s", a);
        } else {
            add_stat("IPv4 address", "none");
        }
        // udhcp.c's lease file: the length and the server that granted it.
        char path[UDHCP_LEASE_PATH_MAX], secs[16], server[24];
        if (udhcp_lease_path(d->card, path, sizeof path) && uconf_get(path, "seconds", secs, sizeof secs) &&
            uconf_get(path, "server", server, sizeof server)) {
            unsigned long long sec = strtoull(secs, 0, 10);
            if (sec >= 3600) add_stat("DHCP lease", "%llu h, from %s", sec / 3600, server);
            else add_stat("DHCP lease", "%llu min, from %s", sec / 60, server);
        }
        unsigned long long m = nd.mac;
        add_stat("MAC", "%02llx:%02llx:%02llx:%02llx:%02llx:%02llx", m & 255, (m >> 8) & 255,
             (m >> 16) & 255, (m >> 24) & 255, (m >> 32) & 255, (m >> 40) & 255);
        if (nd.link_known)
            add_stat("Link", nd.link_up ? "up, %llu Mb/s" : "down", nd.link_bps / 1000000ULL);
        add_stat("Bus", "%s, MTU %llu", nd.location, (unsigned long long)nd.mtu);
        break;
    }
    }
    for (int i = 0; i < STATS; i++) {
        uui_label_set_text(&g_key[i], i < g_nstats ? g_key_text[i] : "");
        uui_label_set_text(&g_val[i], i < g_nstats ? g_val_text[i] : "");
    }
}

// --- gliding (tm_internal.h) ----------------------------------------------------

void tm_perf_set_smooth(int on) {
    g_smooth = on ? 1 : 0;
    for (int i = 0; i < DEV_MAX; i++) uui_chart_set_smooth(&g_dev[i].chart, g_smooth);
    uui_chart_set_smooth(&g_ops_chart, g_smooth);
    for (int i = 0; i < DEV_MAX; i++) g_dev[i].spark_shift = 0;
}

void tm_perf_set_interval(unsigned ms) {
    for (int i = 0; i < DEV_MAX; i++) uui_chart_set_interval(&g_dev[i].chart, (int)ms);
    uui_chart_set_interval(&g_ops_chart, (int)ms);
}

static int ops_shown(void);

// A moved chart's framed part -- its legend and readings are as they
// were -- asked of the window as a partial repaint.
static void chart_damage(struct uapp *a, const struct uui_chart *c) {
    int lx, ly, lw, lh, h = c->h;
    if (uui_chart_legend_rect(c, 0, &lx, &ly, &lw, &lh)) h = ly - c->y;
    if (a) uapp_redraw_rect(a, c->x, c->y, c->w, h);
}

// The page's traces: the selected device's chart (and Operations beside
// Disk's), and every device's trace in the list.
int tm_perf_glide(struct uapp *a, unsigned long long now) {
    int moved = 0;
    if (uui_chart_glide(&g_dev[g_sel].chart, now)) { chart_damage(a, &g_dev[g_sel].chart); moved = 1; }
    if (ops_shown() && uui_chart_glide(&g_ops_chart, now)) { chart_damage(a, &g_ops_chart); moved = 1; }
    int sw = spark_w(), ih = item_h(), p = pad();
    for (int i = 0; i < g_ndev; i++) {
        int px = uui_chart_glide_px(&g_dev[i].chart, spark_col(&g_dev[i].chart, sw), now);
        if (px == g_dev[i].spark_shift) continue;
        g_dev[i].spark_shift = px;
        moved = 1;
        if (a) uapp_redraw_rect(a, g_list.x + p, g_list.y + i * ih + p, sw, ih - 2 * p);
    }
    return moved;
}

static int sooner(int a, int b) { return a < 0 ? b : b < 0 ? a : a < b ? a : b; }

int tm_perf_glide_next_ms(unsigned long long now) {
    int ms = uui_chart_glide_next_ms(&g_dev[g_sel].chart, now);
    if (ops_shown()) ms = sooner(ms, uui_chart_glide_next_ms(&g_ops_chart, now));
    int sw = spark_w();
    for (int i = 0; i < g_ndev; i++)
        ms = sooner(ms, uui_chart_glide_wait_ms(&g_dev[i].chart, spark_col(&g_dev[i].chart, sw), now));
    return ms;
}

// --- layout and hooks ----------------------------------------------------------

static struct uui_item HEAD_ITEMS[3];
static struct uui_layout HEAD;
static struct uui_item STAT_ITEMS[STATS * 2];
static struct uui_layout STATS_GRID;
static struct uui_item CHART_ITEMS[2];
static struct uui_layout CHART_ROW;
static struct uui_item SIDE_ITEMS[7];
static struct uui_layout SIDE;
static struct uui_item DEVS_ITEMS[1];   // the device list, in a margin
static struct uui_layout DEVS;
static struct uui_item PAGE_ITEMS[2];
static struct uui_layout PAGE;
static struct uui_item g_root = { .ops = &uui_layout_ops, .widget = &PAGE, .name = "perf" };

static int ops_shown(void) { return !CHART_ITEMS[1].hidden; }

static void select_dev(int i) {
    if (i < 0 || i >= g_ndev) return;
    g_sel = i;
    int disk = g_dev[i].kind == DEV_DISK;
    CHART_ITEMS[0].widget = &g_dev[i].chart;
    CHART_ITEMS[1].hidden = !disk;   // Operations, beside Bytes
    SIDE_ITEMS[2].hidden = g_dev[i].kind != DEV_MEM;
    // The CPU chart takes the height the page has: a line per core and
    // its legend need it more than another page's single trace does.
    SIDE_ITEMS[1].flags = UUI_FILL_W | (g_dev[i].kind == DEV_CPU || g_dev[i].kind == DEV_TEMP ? UUI_FILL_H : 0);
    SIDE_ITEMS[4].hidden = g_dev[i].kind != DEV_NET;
    SIDE_ITEMS[5].hidden = SIDE_ITEMS[6].hidden = !disk;
    if (!SIDE_ITEMS[4].hidden) read_conns();
    fill_stats();
    // A different chart and a shown/hidden log: lay out NOW, or both
    // draw at the old (or no) geometry until the next tick -- and the
    // newly shown chart brought to now, or it draws the glide it had.
    tm_relayout();
    uui_chart_glide(&g_dev[i].chart, sys_monotonic_ns());
    if (disk) uui_chart_glide(&g_ops_chart, sys_monotonic_ns());
    ulogf("taskmgr: device %d %s\n", i, g_dev[i].name);
    char keys[STATS * 24 + 1] = "";   // the rows shown, for a test: once per switch
    for (int k = 0; k < g_nstats; k++) {
        if (k) strlcat(keys, "|", sizeof keys);
        strlcat(keys, g_key_text[k], sizeof keys);
    }
    ulogf("taskmgr: stats %s\n", keys);
    ulogf("taskmgr: subtitle %s\n", g_subtitle_text);
}

// --- its bar: the update speed, and Refresh ---

static const char *const SPEED_NAMES[TM_SPEEDS] = { "High", "Normal", "Low", "Paused" };
static struct uui_label g_name, g_speed_label;
static struct uui_segmented g_speedsel;
static struct uui_item BAR_CONTROLS[3];
static const struct uui_toolbar_item BAR[] = {
    { .code = 0, .flags = UUI_TB_CONTROL },   // the page's name
    { .code = 1, .flags = UUI_TB_CONTROL | UUI_TB_END },
    { .code = 2, .flags = UUI_TB_CONTROL },
    { "tb-refresh", "Read everything again now (F5)", TM_CMD_REFRESH, "Refresh", 0, 0, UTHEME_ACT_NAV },
    UUI_TOOLBAR_SEP,
    { "tb-menu", "Menu", UUI_CMD_MENU, 0, 0, 0, 0 },
};

void tm_perf_show_speed(int speed) { g_speedsel.selected = speed; }

static int on_widget(struct uapp *a, int id, int reason) {
    (void)reason;
    if (id == ID_SPEED) {
        // Reported for a hover too: only a CHOICE sets it.
        if (g_speedsel.selected >= 0 && g_speedsel.selected != tm_speed()) tm_set_speed(a, g_speedsel.selected);
        return 1;
    }
    if (id == ID_DEVICES) return 1;   // select_dev() already ran from the press or key
    if (id == ID_CHART || id == ID_OPS || id == ID_TOP) return 1;
    return 0;
}

static void tick(struct uapp *a, int shown) {
    (void)a;
    if (!shown) return;
    fill_stats();
    if (g_dev[g_sel].kind == DEV_NET) read_conns();
}

static void page_open(struct uapp *a) {
    (void)a;
    select_dev(g_sel);
}

static int focusables(struct uui_focusable *out, int cap) {
    int n = 0;
    if (n < cap) out[n++] = (struct uui_focusable){ &g_list, &devlist_ops };
    if (n < cap) out[n++] = (struct uui_focusable){ &g_speedsel, &uui_segmented_ops };
    return n;
}

// The rule between the devices and the page.
static void draw(struct ugfx_surface *s) {
    ugfx_fill_rect(s, DEVS.x + DEVS.w, PAGE.y, 1, PAGE.h, UTHEME_SEPARATOR);
}

void tm_perf_init(struct tm_page *page) {
    struct query_clock c;
    if (sys_query_record(QUERY_CLOCK, 0, &c, sizeof c) >= (int)sizeof c)
        g_local_offset = (long long)time(0) - (long long)c.utc;

    // Temperature only where something measures it: a firmware zone
    // (the AML interpreter) or the CPU's own sensors -- never in a guest.
    static const struct { enum dev_kind kind; const char *name, *chart; } KINDS[] = {
        { DEV_CPU, "CPU", "Utilization, each logical CPU" },
        { DEV_TEMP, "Temperature", "Temperature, each sensor" },
        { DEV_MEM, "Memory", "In use" },
        { DEV_DISK, "Disk", "Read + write (darker: write)" },
    };
    int sensors = read_therm();
    g_ndev = 0;
    for (unsigned i = 0; i < sizeof KINDS / sizeof KINDS[0]; i++) {
        if (KINDS[i].kind == DEV_TEMP && !sensors) continue;
        struct dev *d = &g_dev[g_ndev++];
        memset(d, 0, sizeof *d);
        d->kind = KINDS[i].kind;
        strlcpy(d->name, KINDS[i].name, sizeof d->name);
        uui_chart_init(&d->chart, KINDS[i].chart);
        uui_chart_set_interval(&d->chart, (int)tm_interval_ms());
        d->chart.card = 1;
    }
    uui_chart_set_scale(&dev_of(DEV_CPU)->chart, 100);
    dev_of(DEV_CPU)->chart.legend_widest = "100%";
    uui_chart_set_scale(&dev_of(DEV_DISK)->chart, 0);
    if (dev_of(DEV_TEMP)) dev_of(DEV_TEMP)->chart.legend_widest = "100 °C";

    uui_label_init(&g_title, g_title_text);
    g_title.font = ugfx_font_session(UGFX_FONT_BOLD);
    uui_label_init(&g_subtitle, g_subtitle_text);
    uui_label_init(&g_spacer, "");
    HEAD_ITEMS[0] = (struct uui_item){ .ops = &uui_label_ops, .widget = &g_title, .name = "perftitle" };
    HEAD_ITEMS[1] = (struct uui_item){ .ops = &uui_label_ops, .widget = &g_spacer, .flags = UUI_FILL_W };
    HEAD_ITEMS[2] = (struct uui_item){ .ops = &uui_label_ops, .widget = &g_subtitle };
    HEAD = (struct uui_layout){ .dir = UUI_ROW, .items = HEAD_ITEMS, .count = 3 };

    for (int i = 0; i < STATS; i++) {
        uui_label_init(&g_key[i], "");
        g_key[i].dim = 1;
        uui_label_init(&g_val[i], "");
        STAT_ITEMS[2 * i] = (struct uui_item){ .ops = &uui_label_ops, .widget = &g_key[i] };
        STAT_ITEMS[2 * i + 1] = (struct uui_item){ .ops = &uui_label_ops, .widget = &g_val[i],
                                                   .flags = UUI_FILL_W };
    }
    // Four columns -- key, value, key, value -- so twelve facts take six
    // rows and leave the chart its height.
    STATS_GRID = (struct uui_layout){ .dir = UUI_GRID, .cols = 4, .items = STAT_ITEMS,
                                      .count = STATS * 2 };

    uui_table_init(&g_conntable, 0, 0, 100, 100, CONN_COLS,
                   (int)(sizeof CONN_COLS / sizeof CONN_COLS[0]), conn_cell, 0);
    uui_table_set_seek_col(&g_conntable, 3);

    SIDE_ITEMS[0] = (struct uui_item){ .ops = &uui_layout_ops, .widget = &HEAD, .flags = UUI_FILL_W };
    // The chart slot is a ROW: one chart, and on the Disk page a second
    // beside it -- operations a second, which bytes alone do not show (a
    // poller reading 4 KiB 300 times a second is 1.2 MB/s and 300 ops).
    uui_chart_init(&g_ops_chart, "Operations (darker: write)");
    uui_chart_set_interval(&g_ops_chart, (int)tm_interval_ms());
    uui_chart_set_scale(&g_ops_chart, 0);
    g_ops_chart.card = 1;
    uui_chart_set_value(&g_ops_chart, g_ops_val);
    CHART_ITEMS[0] = (struct uui_item){ .ops = &uui_chart_ops, .widget = &g_dev[0].chart,
                                         .id = ID_CHART, .name = "perfchart",
                                         .flags = UUI_FILL_W | UUI_FILL_H };
    CHART_ITEMS[1] = (struct uui_item){ .ops = &uui_chart_ops, .widget = &g_ops_chart,
                                         .id = ID_OPS, .name = "perfops", .flags = UUI_FILL_W,
                                         .hidden = 1 };
    CHART_ROW = (struct uui_layout){ .dir = UUI_ROW, .items = CHART_ITEMS, .count = 2 };
    SIDE_ITEMS[1] = (struct uui_item){ .ops = &uui_layout_ops, .widget = &CHART_ROW,
                                        .flags = UUI_FILL_W };
    uui_stackbar_init(&g_comp, 2);
    uui_stackbar_add(&g_comp, "Apps and services", 0);
    uui_stackbar_add(&g_comp, "Shared (window buffers)", 0);
    uui_stackbar_add(&g_comp, "Graphics", 0);
    uui_stackbar_add(&g_comp, "Kernel", 0);
    uui_stackbar_add(&g_comp, "Lent to host", 0);
    g_comp.count = COMP_LENT;   // the fifth only while lent memory counts in the total
    SIDE_ITEMS[2] = (struct uui_item){ .ops = &uui_stackbar_ops, .widget = &g_comp,
                                        .name = "memcomp", .flags = UUI_FILL_W, .hidden = 1 };
    SIDE_ITEMS[3] = (struct uui_item){ .ops = &uui_layout_ops, .widget = &STATS_GRID,
                                        .name = "perfstats", .flags = UUI_FILL_W };
    SIDE_ITEMS[4] = (struct uui_item){ .ops = &uui_table_ops, .widget = &g_conntable,
                                        .id = ID_CONNS, .name = "connlog",
                                        .flags = UUI_FILL_W | UUI_FILL_H, .hidden = 1 };
    uui_label_init(&g_toplabel, "Top disk users");
    g_toplabel.font = ugfx_font_session(UGFX_FONT_BOLD);
    uui_table_init(&g_toptable, 0, 0, 100, 100, TOP_COLS,
                   (int)(sizeof TOP_COLS / sizeof TOP_COLS[0]), top_cell, 0);
    SIDE_ITEMS[5] = (struct uui_item){ .ops = &uui_label_ops, .widget = &g_toplabel,
                                        .name = "toplabel", .hidden = 1 };
    SIDE_ITEMS[6] = (struct uui_item){ .ops = &uui_table_ops, .widget = &g_toptable,
                                        .id = ID_TOP, .name = "topdisk",
                                        .flags = UUI_FILL_W | UUI_FILL_H, .hidden = 1 };
    SIDE = (struct uui_layout){ .dir = UUI_COLUMN, .items = SIDE_ITEMS, .margin = 80, .margin_unit = UUI_LH,
                                .margin_x = 100, .margin_x_unit = UUI_LH, .gap = 65, .gap_unit = UUI_LH,
                                .count = (int)(sizeof SIDE_ITEMS / sizeof SIDE_ITEMS[0]) };

    DEVS_ITEMS[0] = (struct uui_item){ .ops = &devlist_ops, .widget = &g_list, .id = ID_DEVICES,
                                        .name = "devices", .flags = UUI_FILL_H | UUI_FILL_W };
    DEVS = (struct uui_layout){ .dir = UUI_COLUMN, .items = DEVS_ITEMS, .count = 1, .margin = 50, .margin_unit = UUI_LH };
    PAGE_ITEMS[0] = (struct uui_item){ .ops = &uui_layout_ops, .widget = &DEVS, .flags = UUI_FILL_H };
    PAGE_ITEMS[1] = (struct uui_item){ .ops = &uui_layout_ops, .widget = &SIDE,
                                        .flags = UUI_FILL_W | UUI_FILL_H };
    PAGE = (struct uui_layout){ .dir = UUI_ROW, .items = PAGE_ITEMS, .count = 2, .gap = 1 };

    tm_bar_title(&BAR_CONTROLS[0], &g_name, "Performance");
    uui_label_init(&g_speed_label, "Update speed");
    g_speed_label.dim = 1;
    BAR_CONTROLS[1] = (struct uui_item){ .ops = &uui_label_ops, .widget = &g_speed_label };
    uui_segmented_init(&g_speedsel, SPEED_NAMES, TM_SPEEDS, tm_speed());
    BAR_CONTROLS[2] = (struct uui_item){ .ops = &uui_segmented_ops, .widget = &g_speedsel,
                                          .id = ID_SPEED, .name = "speed" };

    *page = (struct tm_page){
        .label = "Performance", .icon = "tb-chart", .root = &g_root,
        .open = page_open, .tick = tick, .widget = on_widget, .focusables = focusables,
        .bar = BAR, .bar_count = (int)(sizeof BAR / sizeof BAR[0]),
        .bar_controls = BAR_CONTROLS, .bar_control_count = 3, .draw = draw,
    };
}
