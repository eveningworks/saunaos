// The screen, as a queryable FACT: the mode on it and the monitor's
// EDID. SCALAR, one record, everything re-read on each fill except the
// EDID, which was read once at probe (display.c) and cannot change.
// QUERY_VBLANK, where the beam is, is the second class here.
#include "query.h"
#include "display.h"
#include "edid.h"
#include "screen.h"   // screen_own_size()
#include "string.h"
#include "initcall.h"

// driver-none: a query provider over the display class

_Static_assert(QUERY_DISPLAY_CAP_MODESET == DISPLAY_CAP_MODESET, "the ABI names the kernel's bit");

static int display_q_count(void) { return 1; }

static void copy_str(char *dst, int cap, const char *src) {
    int n = 0;
    while (src && src[n] && n < cap - 1) { dst[n] = src[n]; n++; }
    dst[n] = 0;
}

static int display_q_fill(int index, void *out) {
    if (index != 0) return 0;
    struct query_display *q = out;
    k_memset(q, 0, sizeof *q);
    const struct display_driver *d = display_active();
    if (!d) return 1;   // a machine with no display still has the fact: all zero
    struct display_surface s;
    display_get_surface(&s);
    q->width = s.width; q->height = s.height; q->bpp = s.bpp; q->pitch = s.pitch;
    q->caps = d->caps;
    q->scanouts = (uint64_t)display_scanout_count();
    if (!display_power_get()) q->flags |= QUERY_DISPLAY_F_OFF;
    if (d->mode_not_kept) q->flags |= QUERY_DISPLAY_F_NOT_KEPT;
    q->now_mhz = display_refresh_mhz();
    uint32_t ow, oh;
    screen_own_size(&ow, &oh);
    q->own_width = ow;
    q->own_height = oh;
    copy_str(q->driver, sizeof q->driver, d->name);
    const struct display_edid *e = display_edid();
    if (e) {
        q->flags |= QUERY_DISPLAY_F_EDID;
        if (e->digital) q->flags |= QUERY_DISPLAY_F_DIGITAL;
        copy_str(q->panel, sizeof q->panel, e->name);
        copy_str(q->vendor, sizeof q->vendor, e->vendor);
        if (e->timing_count > 0) {
            const struct edid_timing *t = &e->timing[0];
            q->native_width = t->hactive;
            q->native_height = t->vactive;
            q->pixel_khz = t->pixel_khz;
            q->refresh_mhz = edid_refresh_mhz(t);
            q->width_mm = t->width_mm;
            q->height_mm = t->height_mm;
        }
    }
    return 1;
}

static const struct query_field display_q_fields[] = {
    QUERY_FIELD(struct query_display, width,         QUERY_TYPE_U64),
    QUERY_FIELD(struct query_display, height,        QUERY_TYPE_U64),
    QUERY_FIELD(struct query_display, bpp,           QUERY_TYPE_U64),
    QUERY_FIELD(struct query_display, pitch,         QUERY_TYPE_U64),
    QUERY_FIELD(struct query_display, caps,          QUERY_TYPE_U64),
    QUERY_FIELD(struct query_display, scanouts,      QUERY_TYPE_U64),
    QUERY_FIELD(struct query_display, flags,         QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_display, native_width, "native.width", QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_display, native_height, "native.height", QUERY_TYPE_U64),
    QUERY_FIELD(struct query_display, pixel_khz,     QUERY_TYPE_U64),
    QUERY_FIELD(struct query_display, refresh_mhz,   QUERY_TYPE_U64),
    QUERY_FIELD(struct query_display, now_mhz,       QUERY_TYPE_U64),
    QUERY_FIELD(struct query_display, own_width,     QUERY_TYPE_U64),
    QUERY_FIELD(struct query_display, own_height,    QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_display, width_mm, "physical.width_mm", QUERY_TYPE_U64),
    QUERY_FIELD_AS(struct query_display, height_mm, "physical.height_mm", QUERY_TYPE_U64),
};

static const struct query_provider display_provider = {
    .cls = QUERY_DISPLAY,
    .name = "display",
    .record_size = sizeof(struct query_display),
    .flags = 0, // scalar
    .count = display_q_count,
    .fill = display_q_fill,
    .fields = display_q_fields,
    .field_count = sizeof display_q_fields / sizeof display_q_fields[0],
};

// QUERY_VBLANK: SCALAR, one record, re-read from the hardware each fill.
static int vblank_q_fill(int index, void *out) {
    if (index != 0) return 0;
    struct query_vblank *q = out;
    k_memset(q, 0, sizeof *q);
    struct display_vblank v;
    if (!display_vblank(&v)) return 1;   // the fact exists: "not known"
    q->known = 1;
    q->last_ns = v.last_ns;
    q->period_ns = v.period_ns;
    q->scanline = v.scanline;
    q->vtotal = v.vtotal;
    q->vblank_start = v.vblank_start;
    q->frame_count = v.frame_count;
    return 1;
}

static const struct query_field vblank_q_fields[] = {
    QUERY_FIELD(struct query_vblank, known,        QUERY_TYPE_U64),
    QUERY_FIELD(struct query_vblank, last_ns,      QUERY_TYPE_U64),
    QUERY_FIELD(struct query_vblank, period_ns,    QUERY_TYPE_U64),
    QUERY_FIELD(struct query_vblank, scanline,     QUERY_TYPE_U64),
    QUERY_FIELD(struct query_vblank, vtotal,       QUERY_TYPE_U64),
    QUERY_FIELD(struct query_vblank, vblank_start, QUERY_TYPE_U64),
    QUERY_FIELD(struct query_vblank, frame_count,  QUERY_TYPE_U64),
};

static const struct query_provider vblank_provider = {
    .cls = QUERY_VBLANK,
    .name = "vblank",
    .record_size = sizeof(struct query_vblank),
    .flags = 0, // scalar
    .count = display_q_count,
    .fill = vblank_q_fill,
    .fields = vblank_q_fields,
    .field_count = sizeof vblank_q_fields / sizeof vblank_q_fields[0],
};

// QUERY_DISPLAY_MODES: LIST. Record `index`, or with `out` NULL how many.
static int modes_walk(int index, struct query_display_mode *out) {
    int n = 0;
    for (int i = 0; i < display_mode_count(); i++) {
        struct display_mode m;
        display_mode_at(i, &m);
        int picked = display_rate_at(m.width, m.height, -1);
        for (int r = 0, hz; (hz = display_rate_at(m.width, m.height, r)) || r == 0; r++) {
            if (out && n == index) {
                k_memset(out, 0, sizeof *out);
                out->width = m.width;
                out->height = m.height;
                out->hz = (uint64_t)hz;
                if (hz == picked) out->flags |= QUERY_DISPLAY_MODE_F_PICKED;
                return 1;
            }
            n++;
            if (!hz) break;
        }
    }
    return out ? 0 : n;
}

static int modes_q_count(void) { return modes_walk(0, 0); }
static int modes_q_fill(int index, void *out) { return modes_walk(index, out); }

static const struct query_field modes_q_fields[] = {
    QUERY_FIELD(struct query_display_mode, width,  QUERY_TYPE_U64),
    QUERY_FIELD(struct query_display_mode, height, QUERY_TYPE_U64),
    QUERY_FIELD(struct query_display_mode, hz,     QUERY_TYPE_U64),
    QUERY_FIELD(struct query_display_mode, flags,  QUERY_TYPE_U64),
};

static const struct query_provider modes_provider = {
    .cls = QUERY_DISPLAY_MODES,
    .name = "display_modes",
    .record_size = sizeof(struct query_display_mode),
    .flags = QUERY_F_LIST,
    .count = modes_q_count,
    .fill = modes_q_fill,
    .fields = modes_q_fields,
    .field_count = sizeof modes_q_fields / sizeof modes_q_fields[0],
};

static void display_query_init(void) {
    query_register(&display_provider);
    query_register(&modes_provider);
    query_register(&vblank_provider);
}
INITCALL(display_query_init, INIT_QUERY);
