// See screen.h. THE INVARIANT: no ring-3 mapping reaches the old
// scanouts once the driver may free them -- win_surface_remode_prepare()
// puts the holder and any lessee on the scratch frame first, because this
// call is preemptible (interrupts are on in syscalls) and ring 3 runs
// while the driver works. win_surface keeps every address the holder ever
// had mapped, so a blit it was preempted in lands on a page either way.
#include "screen.h"
#include "display.h"
#include "gfx.h"
#include "vga.h"
#include "mouse.h"
#include "win_surface.h"
#include "win_role.h"
#include "kmutex.h"
#include "klog.h"
#include "kfmt.h"

int screen_mode_listed(uint32_t w, uint32_t h) {
    int n = display_mode_count();
    for (int i = 0; i < n; i++) {
        struct display_mode m;
        display_mode_at(i, &m);
        if (m.width == w && m.height == h) return 1;
    }
    return 0;
}

// What screen_return() goes back to, under g_lock.
static struct { int on; uint32_t w, h, hz; } g_own;

void screen_own_size(uint32_t *w, uint32_t *h) {
    int on = g_own.on;
    *w = on ? g_own.w : (uint32_t)gfx_width();
    *h = on ? g_own.h : (uint32_t)gfx_height();
}

int screen_borrowed(void) { return __atomic_load_n(&g_own.on, __ATOMIC_RELAXED); }

int screen_set_mode(uint32_t w, uint32_t h) {
    // Not when it is only borrowed: asked for by a person, it is to stay.
    if ((uint32_t)gfx_width() == w && (uint32_t)gfx_height() == h && !g_own.on) return 1;
    if (!screen_mode_listed(w, h)) return 0;
    return screen_set_mode_at(w, h, 0);
}

// One change at a time: each is many steps, and preemptible between them.
static struct kmutex g_lock;
static int set_mode_at(uint32_t w, uint32_t h, uint32_t hz, int tell);

int screen_set_mode_at(uint32_t w, uint32_t h, uint32_t hz) {
    kmutex_lock(&g_lock);
    int ok = set_mode_at(w, h, hz, 1);
    if (ok) g_own.on = 0;
    kmutex_unlock(&g_lock);
    return ok;
}

static int own_rate(int i) { return display_rate_at(g_own.w, g_own.h, i); }

// ANY PROGRAM'S WINDOW CAN ASK, so not every size a driver might take: what
// a person could set, and VGA's own three that no list shows.
static int borrowable(uint32_t w, uint32_t h) {
    return (w == 640 && (h == 350 || h == 400)) || (w == 720 && h == 400) || screen_mode_listed(w, h);
}

int screen_borrow(uint32_t w, uint32_t h, uint32_t hz) {
    if (!borrowable(w, h)) return 0;
    kmutex_lock(&g_lock);
    if (!g_own.on) {
        g_own.w = (uint32_t)gfx_width();
        g_own.h = (uint32_t)gfx_height();
        // 0 where the display has no choice of rate: whatever it gives.
        g_own.hz = own_rate(0) ? (uint32_t)display_rate_name(display_refresh_mhz(), own_rate) : 0;
    }
    int ok = set_mode_at(w, h, hz, 0);
    if (ok) g_own.on = 1;
    kmutex_unlock(&g_lock);
    return ok;
}

int screen_return(void) {
    kmutex_lock(&g_lock);
    int ok = !g_own.on || set_mode_at(g_own.w, g_own.h, g_own.hz, 0);
    if (ok) g_own.on = 0;
    kmutex_unlock(&g_lock);
    return ok;
}

// `tell`: the compositor hears of it, and the consoles take the new size,
// blank. Not for a borrowed mode: the compositor asked, and the consoles'
// own size comes back before one is shown.
static int set_mode_at(uint32_t w, uint32_t h, uint32_t hz, int tell) {
    if (!display_has(DISPLAY_CAP_MODESET) || hz > 255) return 0;

    struct display_mode m = { .width = w, .height = h, .bpp = 32, .hz = (uint8_t)hz };
    // The holder and a lessee off the scanouts FIRST: the driver frees the
    // old ones, and this call is preemptible -- ring 3 runs in between.
    win_surface_remode_prepare();
    if (!display_set_mode(&m)) {
        klog_printf(KLOG_ERR "screen: the driver refused %ux%u -- keeping %dx%d\n",
                    w, h, gfx_width(), gfx_height());
        win_surface_remode();   // the old scanouts, mapped again
        return 0;
    }
    // Bottom-up from here: the surface moved, so everything that cached
    // it is re-read in the order it was first built.
    display_refresh_write_combining();
    if (!gfx_remode()) {
        klog_write(KLOG_ERR "screen: gfx could not adopt the new surface\n");
        win_surface_remode();   // ends the prepare's no-op presents
        return 0;
    }
    if (tell) vga_reflow();
    mouse_set_bounds(gfx_width(), gfx_height());
    if (!win_surface_remode())
        klog_write(KLOG_ERR "screen: the compositor's grant could not be re-mapped\n");
    if (tell) win_server_screen_changed(gfx_width(), gfx_height());
    klog_printf("screen: mode %dx%d, %d scanout(s)\n", gfx_width(), gfx_height(),
                display_scanout_count());
    return 1;
}
