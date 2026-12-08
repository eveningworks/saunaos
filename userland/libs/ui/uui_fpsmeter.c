#include "ui/uui_fpsmeter.h"
#include "ui/uui_primitives.h"
#include "ui/utheme.h"
#include <stdio.h>
#include <string.h>

#define SLOT_NS ((uint64_t)UUI_FPS_SLOT_MS * 1000000ull)

void uui_fpsmeter_init(struct uui_fpsmeter *m) { memset(m, 0, sizeof *m); }

void uui_fpsmeter_set_caption(struct uui_fpsmeter *m, const char *text) {
    snprintf(m->caption, sizeof m->caption, "%s", text ? text : "");
}

// The half second that ended: its pictures a second (this one's and the one before), its slowest
// frame, a sample for the graph.
static void close_slot(struct uui_fpsmeter *m) {
    uint32_t n = m->in_slot + m->prev_slot;
    m->fps = (uint16_t)(n > 0xFFFF ? 0xFFFF : n);
    uint64_t slow = m->slow_ns > m->slow_prev_ns ? m->slow_ns : m->slow_prev_ns;
    m->slow_us = (uint32_t)(slow / 1000);
    if (m->count == UUI_FPS_SLOTS) {
        memmove(m->samples, m->samples + 1, sizeof m->samples - sizeof m->samples[0]);
        m->count--;
    }
    m->samples[m->count++] = m->fps;
    m->prev_slot = m->in_slot;
    m->in_slot = 0;
    m->slow_prev_ns = m->slow_ns;
    m->slow_ns = 0;
}

int uui_fpsmeter_tick(struct uui_fpsmeter *m, uint64_t now_ns) {
    if (!m->slot_ns) { m->slot_ns = now_ns; return 0; }
    int changed = 0;
    // A window asleep for minutes catches up in one go: two empty slots clear the reading, and the
    // graph needs no more than its own length of them.
    int k = 0;
    while (now_ns - m->slot_ns >= SLOT_NS) {
        // A half second with no picture at all: the wait so far is that long a frame already (a
        // shorter one is not known to be a frame until the next picture ends it).
        uint64_t end = m->slot_ns + SLOT_NS;
        if (m->last_ns && m->last_ns <= m->slot_ns && end - m->last_ns > m->slow_ns) m->slow_ns = end - m->last_ns;
        if (k < UUI_FPS_SLOTS + 2) close_slot(m);
        m->slot_ns = end;
        changed = 1;
        k++;
    }
    return changed;
}

void uui_fpsmeter_frame(struct uui_fpsmeter *m, uint64_t now_ns) {
    uui_fpsmeter_tick(m, now_ns);
    if (m->last_ns && now_ns - m->last_ns > m->slow_ns) m->slow_ns = now_ns - m->last_ns;
    m->last_ns = now_ns;
    m->in_slot++;
}

int uui_fpsmeter_next_ms(const struct uui_fpsmeter *m, uint64_t now_ns) {
    if (!m->slot_ns || now_ns - m->slot_ns >= SLOT_NS) return 0;
    return (int)((SLOT_NS - (now_ns - m->slot_ns) + 999999) / 1000000);
}

static void detail(const struct uui_fpsmeter *m, char *out, size_t cap) {
    if (!m->slow_us) snprintf(out, cap, "%s", m->caption);
    else if (m->caption[0]) snprintf(out, cap, "%s  \xC2\xB7  slowest %u.%u ms", m->caption, m->slow_us / 1000, m->slow_us % 1000 / 100);
    else snprintf(out, cap, "slowest %u.%u ms", m->slow_us / 1000, m->slow_us % 1000 / 100);
}

// The pill's inner padding and the graph's height, from the font.
static int pad(void) { return ugfx_char_h() / 2; }
static int graph_h(void) { return ugfx_char_h() * 2; }

void uui_fpsmeter_size(const struct uui_fpsmeter *m, int *w, int *h) {
    char line[96];
    detail(m, line, sizeof line);
    int tw = ugfx_text_width(line), fw = ugfx_text_width("0000 FPS");
    int iw = tw > fw ? tw : fw;
    if (iw < ugfx_char_h() * 9) iw = ugfx_char_h() * 9;   // a graph wide enough to read
    *w = iw + 2 * pad();
    *h = 2 * ugfx_char_h() + graph_h() + 3 * pad();
}

void uui_fpsmeter_draw(struct ugfx_surface *s, const struct uui_fpsmeter *m, int x, int y) {
    int w, h;
    uui_fpsmeter_size(m, &w, &h);
    // A dark glass over the program's picture, as a toast's pill inverts the window's colours.
    uint32_t glass = UTHEME_TEXT, fg = UTHEME_WHITE;
    uui_glass_round_rect(s, x, y, w, h, ugfx_px(6), glass, 190, 60);
    int p = pad(), lh = ugfx_char_h(), iw = w - 2 * p;
    char fig[24], line[96];
    snprintf(fig, sizeof fig, "%u FPS", (unsigned)m->fps);
    detail(m, line, sizeof line);
    ugfx_draw_string_elided(s, x + p, y + p, iw, fig, fg, UGFX_TRANSPARENT);
    ugfx_draw_string_elided(s, x + p, y + p + lh, iw, line, ugfx_blend(glass, fg, 200), UGFX_TRANSPARENT);

    // The graph: newest at the right, scaled to the highest sample shown, rounded up to ten.
    int gx = x + p, gy = y + 2 * p + 2 * lh, gw = iw, gh = graph_h();
    uint32_t rule = ugfx_blend(glass, fg, 70);
    ugfx_draw_line(s, gx, gy, gx + gw - 1, gy, rule, GEOM_ALIASED);
    ugfx_draw_line(s, gx, gy + gh - 1, gx + gw - 1, gy + gh - 1, rule, GEOM_ALIASED);
    if (m->count < 2) return;
    unsigned top = 10;
    for (int i = 0; i < m->count; i++) if (m->samples[i] > top) top = m->samples[i];
    top = (top + 9) / 10 * 10;
    int px = 0, py = 0;
    for (int i = 0; i < m->count; i++) {
        int sx = gx + gw - 1 - (int)((int64_t)(m->count - 1 - i) * (gw - 1) / (UUI_FPS_SLOTS - 1));
        int sy = gy + gh - 2 - (int)((int64_t)m->samples[i] * (gh - 3) / top);
        if (i) ugfx_draw_line(s, px, py, sx, sy, fg, GEOM_AA);
        px = sx;
        py = sy;
    }
}
