// uapp's surfaces: a window's buffers, presenting them, and popups --
// see ui/uapp_internal.h for where the rest of uapp is.
#include "ui/uapp_internal.h"
#include "base/ugrow.h"
#include <stdlib.h>

// The window a popup opened right now should hang off: whichever one is
// dispatching, or the toplevel. A widget cannot say -- it does not know
// it is in a dialog -- so uapp tracks it around the one call that can
// re-enter a widget from a non-toplevel window.
uint32_t g_popup_parent;
static struct uapp_surf g_surf0[UAPP_SLOTS_FIXED];
static struct uapp_surf **g_surf_more;   // slot UAPP_SLOTS_FIXED + k, each its own block
static int g_more_cap;
int g_nslots = UAPP_SLOTS_FIXED;

struct uapp_surf *uapp_surf_at(int i) {
    return i < UAPP_SLOTS_FIXED ? &g_surf0[i] : g_surf_more[i - UAPP_SLOTS_FIXED];
}

int uapp_slot_free(void) {
    for (int i = 1; i < g_nslots; i++)
        if (!SURF(i).used) return i;
    int k = g_nslots - UAPP_SLOTS_FIXED;
    struct uapp_surf *s = calloc(1, sizeof *s);
    if (!s || !UGROW(g_surf_more, g_more_cap, k + 1) || !uapp_dlg_grow(g_nslots + 1)) {
        free(s);
        ulogf("uapp: out of memory for window %d\n", g_nslots);
        return -1;
    }
    s->id = g_nslots;
    g_surf_more[k] = s;
    return g_nslots++;
}

// A PRIMARY PRESS IN FLIGHT ON A POPUP, so a popup closed under it can
// end it. The compositor sends no release to a surface that is gone (nor
// does wl_pointer), and the widget that took the press would otherwise
// hold the router's grab until the next release anywhere -- a value
// committed at the press reached the app only then. The close OWES the
// release, delivered after the event that closed it (owed_release()),
// never from inside the widget call that is closing it.
uint32_t g_press_slot;           // 0: none, or the press was not on a popup
struct win_event g_press_up;     // that press, as a release in its parent's coordinates
int g_release_owed;

void popup_press_closed(int id) {
    if (id > 0 && (uint32_t)id == g_press_slot) {
        g_press_slot = 0;
        g_release_owed = 1;
    }
}

int slot_of(const struct uapp_surf *s) {
    return s >= g_surf0 && s < g_surf0 + UAPP_SLOTS_FIXED ? (int)(s - g_surf0) : s->id;
}

static void buf_name(char *out, unsigned cap, int slot, int buf) {
    snprintf(out, cap, WIN_BUF_NAME_FMT, sys_getpid(), slot, buf);
}

// Lets the compositor open this object. **PER OBJECT, NOT PER NAME**: a
// grant lives on the object, and a resize creates a NEW one under the
// same name with an empty grant list -- so this belongs beside every
// create, not once at startup. Without it the first resize is the last
// frame the compositor ever sees of the window.

static void buf_grant(const char *nm) {
    int pid = comp_pid();
    if (pid > 0) sys_shm_grant(nm, pid);
}

// Creates (or REPLACES) one buffer at `bytes`. A replace unlinks the old
// name first and creates a new object under it -- the old one stays
// alive for whoever still maps it, which is exactly what stops a resize
// pulling the pixels out from under the compositor.
int buf_make(struct uapp_surf *s, int buf, int w, int h) {
    int slot = slot_of(s);
    // **PAGE-ALIGNED, because SYS_MUNMAP requires it** (abi/syscall_abi.h)
    // and refuses anything else. A window's pixels are w*h*4, which is
    // almost never a whole number of pages -- so the unrounded length
    // made every unmap fail silently, the old mapping outlive its
    // replacement, and each resize leak a buffer's worth of frames.
    // Twelve objects after three drags, and then the biggest allocation
    // in the run is the one that fails.
    uint64_t bytes = ((uint64_t)w * (uint64_t)h * 4 + 4095) & ~4095ULL;
    char nm[WIN_BUF_NAME_MAX];
    buf_name(nm, sizeof nm, slot, buf);
    if (s->px[buf]) {
        sys_munmap(s->px[buf], s->px_bytes[buf]);
        s->px[buf] = 0;
    }
    sys_shm_unlink(nm);
    int fd = sys_shm_open(nm, bytes, SHM_CREATE | SHM_EXCL);
    if (fd < 0) return 0;
    buf_grant(nm);
    void *p = sys_mmap(0, bytes, SYS_PROT_READ | SYS_PROT_WRITE,
                       SYS_MAP_SHARED, fd, 0);
    sys_close(fd);
    if (p == (void *)-1) return 0;
    s->px[buf] = p;
    s->px_bytes[buf] = bytes;
    s->px_w[buf] = w;
    s->px_h[buf] = h;
    // A NEW OBJECT, WHATEVER ITS SIZE. Bumping only on a size change
    // would leave the compositor mapping an object nobody draws into
    // when a client re-creates a buffer at the size it already had --
    // a window frozen on its last frame, and reachable from a drag that
    // proposes the size the window has.
    s->px_gen[buf]++;
    return 1;
}

void bufs_release(struct uapp_surf *s);

// Claims slot `slot` for a surface of w x h and makes two of its
// buffers; the third is made the first time both others are busy.
int bufs_create(struct uapp_surf *s, int w, int h) {
    if (w <= 0 || h <= 0 || s->used) return 0;
    s->used = 1;
    s->front = 0;
    s->back = -1;
    s->stall_ms = 0;
    s->w = w;
    s->h = h;
    s->dirty = 0;
    for (int b = 0; b < UAPP_BUFS; b++) { s->busy[b] = 0; s->busy_seq[b] = 0; }
    s->busy[0] = 1;   // the compositor shows buffer 0 from the create on
    for (int b = 0; b < 2; b++)
        if (!buf_make(s, b, w, h)) { bufs_release(s); return 0; }
    return 1;
}

// Makes sure buffer `buf` is `w` x `h` before the client draws into it.
//
// **THE STALE HALF IS THE CLIENT'S PROBLEM.** A resize replaces only the
// buffer being drawn into; the other one is still the old size and is
// the one the client draws into NEXT.

static int buf_ensure(struct uapp_surf *s, int buf, int w, int h) {
    // **THE DIMENSIONS DECIDE, NOT THE LENGTH.** Comparing page-rounded
    // byte counts here made a one-pixel resize look like no resize at
    // all -- and NOBODY WAS TOLD, because the size lived in a second
    // record the client had to keep in step. It does not any more: the
    // present carries it, so this only has to make the memory right.
    if (s->px[buf] && s->px_w[buf] == w && s->px_h[buf] == h) return 1;

    // The OBJECT is replaced only when the rounded length actually
    // moved; rebuilding on every present would hand the app a freshly
    // zeroed buffer each frame, which shows up as a scene that will not
    // hold still.
    uint64_t want = ((uint64_t)w * (uint64_t)h * 4 + 4095) & ~4095ULL;
    if (!s->px[buf] || s->px_bytes[buf] != want) return buf_make(s, buf, w, h);
    s->px_w[buf] = w;
    s->px_h[buf] = h;
    return 1;
}

static unsigned long long g_present_seq;

// The buffer to draw this frame into, sized and wrapped as s->surface;
// 0 when every one is busy, and the caller leaves its frame dirty for
// the release to wake. Prefers the lowest free index, so with prompt
// releases two buffers alternate and the third is never made.
struct ugfx_surface *surf_back(struct uapp_surf *s) {
    if (s->back < 0) {
        int pick = -1;
        for (int b = 0; b < UAPP_BUFS && pick < 0; b++)
            if (b != s->front && !s->busy[b]) pick = b;
        if (pick < 0) {
            // A RELEASE THAT NEVER CAME (an overflowed event queue) must
            // not freeze the window: after a quarter second the oldest is
            // long past being read, so it is taken back.
            unsigned long long now = sys_monotonic_ns() / 1000000ULL;
            if (!s->stall_ms) s->stall_ms = now ? now : 1;
            if (now - s->stall_ms < 250) return 0;
            for (int b = 0; b < UAPP_BUFS; b++)
                if (b != s->front && (pick < 0 || s->busy_seq[b] < s->busy_seq[pick]))
                    pick = b;
            s->busy[pick] = 0;
            // SAID, because if the compositor was merely slow rather
            // than the release lost, this frame draws into pixels it may
            // still be reading -- a torn window, and this line its cause.
            ulogf("uapp: buffer %d taken back unreleased after %llu ms\n",
                  pick, now - s->stall_ms);
        }
        s->stall_ms = 0;
        if (!buf_ensure(s, pick, s->w, s->h)) return 0;
        s->back = pick;
    }
    s->surface = ugfx_surface_for_pixels(s->px[s->back], s->w, s->h);
    return &s->surface;
}

int surf_seed_back(struct uapp_surf *s, int x, int y, int w, int h) {
    int f = s->front, b = s->back;
    if (b < 0 || f == b || !s->px[f] || !s->px[b] || s->px_w[f] != s->w || s->px_h[f] != s->h)
        return 0;
    uint32_t *to = s->px[b];
    const uint32_t *from = s->px[f];
    size_t row = (size_t)s->w;
    memcpy(to, from, (size_t)y * row * 4);                               // above
    for (int r = y; r < y + h; r++) {                                     // beside
        memcpy(to + r * row, from + r * row, (size_t)x * 4);
        memcpy(to + r * row + x + w, from + r * row + x + w, (size_t)(s->w - x - w) * 4);
    }
    memcpy(to + (size_t)(y + h) * row, from + (size_t)(y + h) * row,      // below
           (size_t)(s->h - y - h) * row * 4);
    s->part_x = x; s->part_y = y; s->part_w = w; s->part_h = h;
    return 1;
}

void bufs_release(struct uapp_surf *s) {
    for (int b = 0; b < UAPP_BUFS; b++) {
        if (!s->px[b]) continue;
        char nm[WIN_BUF_NAME_MAX];
        buf_name(nm, sizeof nm, slot_of(s), b);
        sys_munmap(s->px[b], s->px_bytes[b]);
        sys_shm_unlink(nm);
        s->px[b] = 0;
    }
    s->used = 0;
    s->done = 0;
    s->owner = 0;
}

// WHAT THIS FRAME CHANGED, against the frame the compositor shows now --
// the buffer last presented, which nothing draws into. The toolkit
// repaints the whole buffer every frame and keeps no invalidation record,
// so the damage is MEASURED rather than declared: a row compare of the
// two buffers (uregion_diff()), which cannot miss a change the way a
// forgotten uapp_redraw_rect() would. A caret blink is then a caret-sized
// present, not a window-sized one. A buffer of another size, or the
// front itself (a single-buffered window), damages everything.
static void present_damage(const struct uapp_surf *s, int shown, struct win_damage *d) {
    memset(d, 0, sizeof *d);
    int f = s->front;
    if (f == shown || !s->px[f] || s->px_w[f] != s->w || s->px_h[f] != s->h ||
        s->px_w[shown] != s->w || s->px_h[shown] != s->h) return;
    d->flags = WIN_DAMAGE_LIST;
    if (s->part_w > 0) {
        // A PARTIAL FRAME, MEASURED INSIDE ITS RECT: a hover's rect is two
        // rows' width and height, and the pixels that moved are a few.
        // Outside it the two buffers are the same by construction.
        struct uregion g;
        size_t off = (size_t)s->part_y * (size_t)s->w + (size_t)s->part_x;
        uregion_diff(&g, (const uint32_t *)s->px[shown] + off, (const uint32_t *)s->px[f] + off,
                     s->part_w, s->part_h, s->w, WIN_DAMAGE_MAX, 16);
        d->n = (uint16_t)g.n;
        for (int i = 0; i < g.n; i++) {
            d->r[i].x = (uint16_t)(g.r[i].x + s->part_x); d->r[i].y = (uint16_t)(g.r[i].y + s->part_y);
            d->r[i].w = (uint16_t)g.r[i].w; d->r[i].h = (uint16_t)g.r[i].h;
        }
        return;
    }
    struct uregion g;
    uregion_diff(&g, (const uint32_t *)s->px[shown], (const uint32_t *)s->px[f],
                 s->w, s->h, s->w, WIN_DAMAGE_MAX, 16);
    d->n = (uint16_t)g.n;
    for (int i = 0; i < g.n; i++) {
        d->r[i].x = (uint16_t)g.r[i].x; d->r[i].y = (uint16_t)g.r[i].y;
        d->r[i].w = (uint16_t)g.r[i].w; d->r[i].h = (uint16_t)g.r[i].h;
    }
}

// Is the frame just drawn the one already on screen? Never for a first
// frame: presenting it is what maps the window.
int surf_unchanged(const struct uapp_surf *s) {
    int b = s->back, f = s->front;
    if (b < 0 || b == f || !s->busy_seq[f] || !s->px[b] || !s->px[f]) return 0;
    if (s->px_w[f] != s->w || s->px_h[f] != s->h || s->px_w[b] != s->w || s->px_h[b] != s->h) return 0;
    return !memcmp(s->px[b], s->px[f], (size_t)s->w * (size_t)s->h * 4);
}

// **THE FRAME NAMES ITSELF.** A present says which buffer holds the
// finished pixels, which OBJECT is behind it, and how big it is -- so
// the compositor adopts the geometry of what it is about to show and
// never a size it was promised earlier. The kernel used to hold that
// per buffer and answer from its copy; nothing does now.
//
// FIRE AND FORGET, which is what lets it run once a frame per client.
// The flip is this side's: the buffer just handed over is the one the
// compositor reads, so the next frame goes into the other.
int surf_present(struct uapp_surf *s) {
    int shown = s->back;        // the one that has been drawn into
    if (shown < 0 || !s->px[shown]) return 0;

    // A FULL RING MEANS NO FLIP. Dropping the frame is fine -- the next
    // present supersedes it -- but flipping anyway would leave the
    // compositor reading the buffer this process is about to draw into,
    // which is the tearing double buffering exists to remove.
    // THE SEQUENCE TRAVELS, so a late release of an EARLIER present of
    // this buffer cannot free it while the compositor shows this one.
    unsigned long long seq = g_present_seq + 1;
    if ((uint32_t)seq == 0) seq++;   // 0 means "no sequence" on the wire
    struct win_damage dmg;
    present_damage(s, shown, &dmg);
    s->part_w = 0;
    if (!wmchan_send_damage(WIN_REQ_PRESENT, (uint32_t)slot_of(s),
                            WIN_PRESENT_B(shown, s->px_gen[shown]),
                            (int)WIN_PRESENT_SIZE(s->w, s->h), (int)(uint32_t)seq,
                            0, &dmg)) return 0;

    g_present_seq = seq;
    s->front = shown;
    s->busy[shown] = 1;
    s->busy_seq[shown] = seq;
    s->back = -1;     // the next frame picks one that has come back
    s->dirty = 0;
    return 1;
}

// THE POPUPS AFTER THEIR PARENT, in slot order -- the order they were
// opened, which is the order the compositor stacks them. Only those
// drawn into this frame: a menu nobody hovered is unchanged and
// re-presenting it would be a wake-up for nothing. EVERY toplevel's
// frame calls this for its own: a dialog's dropdown sent only on the
// MAIN window's frame never appeared over an idle app.
void present_popups(uint32_t parent) {
    for (int i = 1; i < g_nslots; i++)
        if (SURF(i).used && SURF(i).dirty && SURF(i).parent == parent)
            surf_present(&SURF(i));
}

// --- popup surfaces: the provider ui/uui_popup.h asks through --------
//
// A popup is a slot above 0 with its own two buffers, opened by the
// third round trip (WIN_REQ_POPUP) and placed by the compositor; the
// reply's offset is what turns its input back into toplevel coordinates
// in dispatch(). Widgets never see a slot: they get an id, which IS the
// slot, and a surface to draw into.

static int popup_open(void *ctx, int ax, int ay, int aw, int ah, int w, int h,
                      int gravity, unsigned flags, void (*done)(void *owner),
                      void *owner, int *out_x, int *out_y) {
    (void)ctx;
    if (w <= 0 || h <= 0 || comp_pid() <= 0) return 0;
    clamp_to_screen(&w, &h);
    int slot = uapp_slot_free();
    struct uapp_surf *s = slot > 0 ? &SURF(slot) : 0;
    if (!s) return 0;
    if (!bufs_create(s, w, h)) return 0;

    struct wmchan_msg m, r;
    memset(&m, 0, sizeof m);
    m.type = WIN_REQ_POPUP;
    m.window = (uint32_t)slot_of(s);
    m.a = w;
    m.b = h;
    m.c = (int32_t)(g_popup_parent ? g_popup_parent : g_app.window);
    m.pos.ax = ax; m.pos.ay = ay; m.pos.aw = aw; m.pos.ah = ah;
    m.pos.gravity = gravity == UUI_POPUP_RIGHT ? WIN_POPUP_RIGHT : WIN_POPUP_BELOW;
    _Static_assert(UUI_POPUP_GLASS_PX == WIN_GLASS_PX, "one glass mark, two names");
    m.pos.flags = ((flags & UUI_POPUP_GRAB) ? WIN_POPUP_GRAB : 0) |
                  ((flags & UUI_POPUP_GLASS) ? WIN_POPUP_GLASS : 0) |
                  ((flags & UUI_POPUP_CONTROL) ? WIN_POPUP_CONTROL : 0) |
                  ((flags & UUI_POPUP_NO_DECOR) ? WIN_POPUP_NO_DECOR : 0);
    if (!wmchan() ||
        uchan_call(&g_wmchan, &m, sizeof m, &r, sizeof r, UAPP_CALL_TIMEOUT_MS) < 0 ||
        r.a < 0) {
        bufs_release(s);
        return 0;
    }
    s->ox = r.b;
    s->oy = r.c;
    s->parent = g_popup_parent ? g_popup_parent : g_app.window;
    s->done = done;
    s->owner = owner;
    surf_back(s);
    if (out_x) *out_x = r.b;
    if (out_y) *out_y = r.c;
    return slot_of(s);
}

void popup_close(void *ctx, int id) {
    (void)ctx;
    if (id <= 0 || id >= g_nslots || !SURF(id).used) return;
    popup_press_closed(id);
    wmchan_send(WIN_REQ_DESTROY, (uint32_t)id, 0, 0, 0, 0);
    bufs_release(&SURF(id));
    g_app.top.dirty = 1;   // the widget that owned it repaints its own state
}

// A popup's frame is still owed: the window it belongs to draws it again. That
// is not always the main one, which a program may be without.
static void popup_owed(const struct uapp_surf *s) {
    int parent = (int)s->parent;
    if (parent > 0 && parent < g_nslots && DLG(parent).top.slot) DLG(parent).top.dirty = 1;
    else g_app.top.dirty = 1;
}

static struct ugfx_surface *popup_surface(void *ctx, int id) {
    (void)ctx;
    if (id <= 0 || id >= g_nslots || !SURF(id).used) return 0;
    struct uapp_surf *s = &SURF(id);
    struct ugfx_surface *sf = surf_back(s);
    if (!sf) { popup_owed(s); return 0; }   // drawn once a buffer is back
    s->dirty = 1;   // present() sends it after the toplevel
    return sf;
}

void uapp_work_area(int popup, int *x, int *y, int *w, int *h) {
    *x = *y = 0;
    *w = *h = 1 << 30;
    clamp_to_screen(w, h);
    struct wmchan_msg m, r;
    memset(&m, 0, sizeof m);
    m.type = WIN_REQ_WORK_AREA;
    m.a = !popup;
    if (!wmchan() || uchan_call(&g_wmchan, &m, sizeof m, &r, sizeof r, UAPP_CALL_TIMEOUT_MS) < 0 ||
        r.pos.aw <= 0 || r.pos.ah <= 0)
        return;
    *x = r.pos.ax;
    *y = r.pos.ay;
    *w = r.pos.aw;
    *h = r.pos.ah;
}

// The compositor places a popup inside its work area, so a menu taller
// would run under the taskbar.
static int popup_max_h(void *ctx) {
    (void)ctx;
    int x, y, w, h;
    uapp_work_area(1, &x, &y, &w, &h);
    return h;
}

const struct uui_popup_ops g_popup_ops = {
    .open = popup_open,
    .close = popup_close,
    .surface = popup_surface,
    .max_h = popup_max_h,
};

// The compositor dismissed popup `id` (WIN_EV_POPUP_DONE) -- or asked it
// to close, which for a popup means the same. The window is already
// gone, so no DESTROY goes back; the widget is told and the buffers
// released.
void popup_dismissed(int id) {
    if (id <= 0 || id >= g_nslots || !SURF(id).used) return;
    struct uapp_surf *s = &SURF(id);
    void (*done)(void *) = s->done;
    void *owner = s->owner;
    popup_press_closed(id);
    bufs_release(s);
    struct uapp_window *ow = uui_ctxmenu_owned() ? dlg_for(s->parent) : 0;
    if (done) done(owner);
    if (ow) ow->top.dirty = 1;   // the row a menu was about loses its mark
    g_app.top.dirty = 1;
}


// A pointer image of this client's own (abi/win_proto.h, WIN_REQ_CURSOR_IMAGE):
// written into a fresh object, handed to the compositor, and unlinked once its
// reply says the pixels were copied -- so nothing stays in the kernel's table.
static int cursor_image_send(int id, int w, int h, int hot_x, int hot_y,
                             const uint32_t *argb, const uint8_t *invert) {
    if (id < 0 || id >= WIN_CURSOR_IMAGE_IDS || w < 1 || h < 1 ||
        w > WIN_CURSOR_IMAGE_MAX || h > WIN_CURSOR_IMAGE_MAX ||
        hot_x < 0 || hot_y < 0 || hot_x >= w || hot_y >= h) return -1;
    char nm[SHM_NAME_MAX];
    snprintf(nm, sizeof nm, WIN_CURSOR_NAME_FMT, sys_getpid(), id);
    uint64_t bytes = (WIN_CURSOR_IMAGE_BYTES(w, h) + 4095) & ~4095ULL;
    sys_shm_unlink(nm);
    int fd = sys_shm_open(nm, bytes, SHM_CREATE | SHM_EXCL);
    if (fd < 0) return -1;
    buf_grant(nm);
    uint8_t *p = sys_mmap(0, bytes, SYS_PROT_READ | SYS_PROT_WRITE, SYS_MAP_SHARED, fd, 0);
    sys_close(fd);
    if (p == (void *)-1) { sys_shm_unlink(nm); return -1; }
    struct win_cursor_image hd = { (uint16_t)w, (uint16_t)h, (uint16_t)hot_x, (uint16_t)hot_y };
    int n = w * h;
    memcpy(p, &hd, sizeof hd);
    memcpy(p + sizeof hd, argb, (size_t)n * 4);
    if (invert) memcpy(p + sizeof hd + (size_t)n * 4, invert, (size_t)n);
    else memset(p + sizeof hd + (size_t)n * 4, 0, (size_t)n);
    // MAPPED UNTIL THE REPLY: an object with no mapping and no fd left is
    // freed, name and all, before the compositor could open it.
    int r = wmchan_call(WIN_REQ_CURSOR_IMAGE, 0, id, 0, 0, 0, -1);
    sys_munmap(p, bytes);
    sys_shm_unlink(nm);
    return r == 0 ? 0 : -1;
}

// EVERY IMAGE DEFINED, kept to define again on the next desktop: the app
// made each once and may not have its pixels any more. Grown to the ids used.
struct cursor_image { int w, h, hot_x, hot_y; uint32_t *argb; uint8_t *invert; };
static struct cursor_image *g_cimg;
static int g_ncimg, g_cimg_cap;

static void cursor_image_keep(int id, int w, int h, int hot_x, int hot_y,
                              const uint32_t *argb, const uint8_t *invert) {
    if (!UGROW(g_cimg, g_cimg_cap, id + 1)) return;
    while (g_ncimg <= id) memset(&g_cimg[g_ncimg++], 0, sizeof *g_cimg);
    size_t n = (size_t)w * (size_t)h;
    uint32_t *px = malloc(n * 4);
    uint8_t *inv = invert ? malloc(n) : 0;
    if (!px || (invert && !inv)) { free(px); free(inv); return; }
    memcpy(px, argb, n * 4);
    if (inv) memcpy(inv, invert, n);
    struct cursor_image *c = &g_cimg[id];
    free(c->argb);
    free(c->invert);
    *c = (struct cursor_image){ w, h, hot_x, hot_y, px, inv };
}

int uapp_cursor_image(struct uapp *a, int id, int w, int h, int hot_x, int hot_y,
                      const uint32_t *argb, const uint8_t *invert) {
    (void)a;
    int r = cursor_image_send(id, w, h, hot_x, hot_y, argb, invert);
    if (r == 0) cursor_image_keep(id, w, h, hot_x, hot_y, argb, invert);
    return r;
}

void cursor_images_again(void) {
    for (int i = 0; i < g_ncimg; i++)
        if (g_cimg[i].argb)
            cursor_image_send(i, g_cimg[i].w, g_cimg[i].h, g_cimg[i].hot_x, g_cimg[i].hot_y,
                              g_cimg[i].argb, g_cimg[i].invert);
}
