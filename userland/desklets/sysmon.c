// The System desklet: how busy the processor is over the last minute, and
// how full memory and the root disk are (ui/udesklet.h; its manifest is
// data/usr/share/desklets/sysmon.desklet). The same queries `top` and
// `df` read: QUERY_CORELOAD, QUERY_MEMINFO, QUERY_FSINFO.
#include "ui/udesklet.h"
#include "ui/ugfx.h"
#include "ui/uui_primitives.h"
#include "base/human.h"
#include "rt/sys.h"
#include "query_abi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HIST 60   // samples, one a second: a minute

struct sysmon {
    uint64_t busy, now;           // the cores' summed busy time, and when
    int have;                     // a first sample taken
    uint8_t hist[HIST];           // per cent, oldest first
    int nhist;
    uint64_t mem_used, mem_total, disk_used, disk_total;
    int show_mem, show_disk;
};

static void sample(struct sysmon *m) {
    struct query_coreload r;
    uint64_t busy = 0, now = 0;
    int cores = 0;
    for (int i = 0; sys_query_record(QUERY_CORELOAD, i, &r, sizeof r) >= (int)sizeof r; i++) {
        busy += r.busy_ns;
        now = r.now_ns;
        cores++;
    }
    if (cores && m->have && now > m->now && busy >= m->busy) {
        uint64_t pct = (busy - m->busy) * 100ull / ((now - m->now) * (uint64_t)cores);
        if (m->nhist == HIST) memmove(m->hist, m->hist + 1, HIST - 1);
        else m->nhist++;
        m->hist[m->nhist - 1] = (uint8_t)(pct > 100 ? 100 : pct);
    }
    m->busy = busy;
    m->now = now;
    m->have = cores > 0;

    struct query_meminfo mi;
    if (sys_query_record(QUERY_MEMINFO, 0, &mi, sizeof mi) >= (int)sizeof mi) {
        m->mem_total = mi.frame_total * mi.frame_bytes;
        uint64_t freeb = mi.frame_free * mi.frame_bytes;
        m->mem_used = m->mem_total > freeb ? m->mem_total - freeb : 0;
    }
    struct query_fsinfo fs;
    for (int i = 0; sys_query_record(QUERY_FSINFO, i, &fs, sizeof fs) >= (int)sizeof fs; i++)
        if ((fs.flags & QUERY_FS_MOUNTED) && !strcmp(fs.point, "/")) {
            m->disk_used = fs.used_bytes;
            m->disk_total = fs.total_bytes;
        }
}

static void read_settings(struct udesklet *d) {
    struct sysmon *m = d->state;
    m->show_mem = d->host->setting_on(d, "memory");
    m->show_disk = d->host->setting_on(d, "disk");
}

static int create(struct udesklet *d) {
    struct sysmon *m = calloc(1, sizeof *m);
    if (!m) return 0;
    d->state = m;
    read_settings(d);
    sample(m);
    d->host->set_tick(d, 1000);
    return 1;
}

static void destroy(struct udesklet *d) { free(d->state); }

static void tick(struct udesklet *d) {
    sample(d->state);
    d->host->redraw(d);
}

static void setting_changed(struct udesklet *d, const char *key) {
    (void)key;
    read_settings(d);
    d->host->redraw(d);
}

// A label on the left and its figure on the right, on one line.
static void row(struct udesklet *d, struct ugfx_surface *s, int y, const char *label, const char *fig) {
    int fw = ugfx_text_width(fig);
    ugfx_draw_string_elided(s, 0, y, d->w - fw - ugfx_px(8), label, d->ink, UGFX_TRANSPARENT);
    ugfx_draw_string(s, d->w - fw, y, fig, d->ink, UGFX_TRANSPARENT);
}

static void bar(struct udesklet *d, struct ugfx_surface *s, int y, uint64_t used, uint64_t total) {
    int h = ugfx_px(6), r = h / 2;
    uui_glass_round_rect(s, 0, y, d->w, h, r, d->ink_muted, 70, 0);
    int fill = total ? (int)((uint64_t)d->w * used / total) : 0;
    if (fill > d->w) fill = d->w;
    if (fill >= h) uui_fill_round_rect(s, 0, y, fill, h, r, d->accent);
}

static void sized(char *out, size_t cap, uint64_t used, uint64_t total) {
    char u[24], t[24];
    human_size_iec(u, sizeof u, used);
    human_size_iec(t, sizeof t, total);
    snprintf(out, cap, "%s of %s", u, t);
}

static void draw(struct udesklet *d, struct ugfx_surface *s) {
    struct sysmon *m = d->state;
    int lh = ugfx_char_h(), gap = ugfx_px(6), barh = ugfx_px(6);
    int rows_h = (m->show_mem ? lh + gap + barh + gap : 0) + (m->show_disk ? lh + gap + barh + gap : 0);
    char fig[64];
    snprintf(fig, sizeof fig, "%d %%", m->nhist ? m->hist[m->nhist - 1] : 0);
    row(d, s, 0, "CPU", fig);

    // THE GRAPH takes what the rows leave, the newest sample at the right.
    int gy = lh + gap, gh = d->h - gy - rows_h - gap;
    if (gh > ugfx_px(12) && m->nhist > 1) {
        int base = gy + gh;
        int px = -1, py = 0;
        for (int i = 0; i < m->nhist; i++) {
            int x = d->w - 1 - (m->nhist - 1 - i) * (d->w - 1) / (HIST - 1);
            int y = base - (int)m->hist[i] * gh / 100;
            if (px >= 0) {
                for (int cx = px; cx <= x; cx++) {
                    int cy = py + (y - py) * (cx - px) / (x > px ? x - px : 1);
                    for (int yy = cy; yy < base; yy++) ugfx_blend_pixel(s, cx, yy, d->accent, 90);
                }
                ugfx_draw_line(s, px, py, x, y, d->accent, GEOM_AA);
            }
            px = x;
            py = y;
        }
    }
    int y = d->h - rows_h;
    if (m->show_mem) {
        sized(fig, sizeof fig, m->mem_used, m->mem_total);
        row(d, s, y, "Memory", fig);
        bar(d, s, y + lh + gap, m->mem_used, m->mem_total);
        y += lh + gap + barh + gap;
    }
    if (m->show_disk) {
        sized(fig, sizeof fig, m->disk_used, m->disk_total);
        row(d, s, y, "Disk /", fig);
        bar(d, s, y + lh + gap, m->disk_used, m->disk_total);
    }
}

const struct udesklet_plugin desklet_plugin = {
    .abi = UDESKLET_ABI,
    .create = create,
    .destroy = destroy,
    .draw = draw,
    .tick = tick,
    .setting_changed = setting_changed,
};
