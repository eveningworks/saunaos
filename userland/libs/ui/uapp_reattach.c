// An app outlives the desktop: when the compositor goes, its windows are
// opened again on the next one (base/uwmchan.h, "what a desktop leaves for
// the next one"). See ui/uapp_internal.h for where the rest of uapp is.
//
// THE APP IS HELD WHILE IT WAITS, as Qt's Wayland plugin holds one: no
// callback runs with no desktop, so no app has to know what a window that
// cannot open, or a title nobody hears, would mean. What it last SAID of its
// windows is kept as it says it, and said again here.
#include "ui/uapp_internal.h"

// How long to wait for a desktop: the kernel holds the dead one's last
// frame this long (VGA_HOLD_S) before it gives the screen to the console.
#define BACK_WAIT_MS 15000
#define BACK_POLL_MS 50
// A desktop that crashes again this soon may be crashing on one of OUR
// windows, so the app does not bring them a third time.
#define CRASH_AGAIN_MS 60000
// A new desktop answers its first message only once it has read its
// settings, its fonts and the app list.
#define BACK_CALL_MS 10000

static uint64_t now_ms(void) { return sys_monotonic_ns() / 1000000ull; }

// This surface's buffers made anew for the new compositor: an object's
// grants name processes, and a window's first is shown from its create on.
static int surf_again(struct uapp_surf *s) {
    bufs_release(s);
    return bufs_create(s, s->w, s->h);
}

static void top_again(struct uapp_top *t) {
    t->dirty = 1;
    t->part = t->menu = 0;
    t->caret_sent = 0;
    if (t->cursor != WIN_CURSOR_DEFAULT) wmchan_send(WIN_REQ_CURSOR, t->slot, t->cursor, 0, 0, 0);
}

static int toplevel_again(struct uapp *a) {
    if (a->lease_on) {   // the display's buffers were lent by the one that died
        a->lease_on = 0;
        a->surface = TOPLEVEL->surface;
    }
    if (!surf_again(TOPLEVEL)) return 0;
    if (wmchan_call_ms(WIN_REQ_CREATE, a->window, a->w, a->h, (int)(a->desc->flags & UAPP_NO_DECOR),
                       a->desc->app_id, -1, BACK_CALL_MS) < 0)
        return 0;
    uapp_declare(a);
    if (a->fullscreen) wmchan_send(WIN_REQ_FULLSCREEN, a->window, 1, 0, 0, 0);
    if (a->mode_w)
        wmchan_send(WIN_REQ_SCREEN_MODE, a->window, a->mode_w, a->mode_h,
                    a->mode_hz | (a->mode_any ? WIN_SCREEN_MODE_ANY : 0), 0);
    a->tb_sent_state = a->tb_sent_permille = a->tb_sent_badge = -1;
    a->attn_asked = 0;
    top_again(&a->top);
    if (surf_back(TOPLEVEL)) a->surface = TOPLEVEL->surface;
    return 1;
}

// The dialogs, those with no owner first: one owned by another is refused
// until its owner is there.
static int dialogs_again(void) {
    int n = 0;
    for (int owned = 0; owned < 2; owned++)
        for (int i = 1; i < g_nslots; i++) {
            struct uapp_window *w = &DLG(i);
            if (!w->top.slot || (w->owner_slot != WIN_DIALOG_NO_OWNER) != owned) continue;
            if (!surf_again(&SURF(i)) || !dlg_create(w, i, BACK_CALL_MS)) {
                // THIS desktop died as well: the window is kept for the next.
                if (!uchan_client_server_alive(&g_wmchan)) return n;
                // LOST, SO ITS APP IS TOLD, as by its X button -- an SDL
                // program has no other window to hear it on -- and then it is
                // gone whatever the answer was.
                ulogf("uapp: window %d did not come back -- closing it\n", i);
                struct win_event ev;
                memset(&ev, 0, sizeof ev);
                ev.type = WIN_EV_CLOSE;
                ev.window = (uint32_t)i;
                dlg_dispatch(w, &ev);
                if (w->top.slot) { bufs_release(&SURF(i)); w->top.slot = 0; }
                continue;
            }
            dlg_declare(w, i);
            if (w->fullscreen) wmchan_send(WIN_REQ_FULLSCREEN, (uint32_t)i, 1, 0, 0, 0);
            top_again(&w->top);
            n++;
        }
    return n;
}

// What was under way with the old desktop is over: menus close, a press or
// a drag ends where it is, and no window has the focus until told. The
// window list is walked by slot, since a callback may close one.
static void let_go(struct uapp *a) {
    for (int i = 1; i < g_nslots; i++)
        if (SURF(i).used && !DLG(i).top.slot) popup_dismissed(i);
    g_press_slot = 0;
    g_release_owed = 0;
    uapp_input_forget(a);
    struct win_event ev;
    for (int i = 0; i < g_nslots; i++) {
        struct uapp_top *t = i ? &DLG(i).top : &a->top;
        if (i ? !t->slot : !a->has_top) continue;
        if (uui_router_drag_active(&t->router)) uui_router_drag_cancel(&t->router);
        uui_router_reset(&t->router);
        drag_forget(a, t);
        memset(&ev, 0, sizeof ev);
        ev.window = (uint32_t)i;
        ev.type = WIN_EV_FOCUS;
        uapp_dispatch(a, &ev);
        // Told again if it is still hidden: the new one starts from "seen".
        ev.type = WIN_EV_SUSPENDED;
        uapp_dispatch(a, &ev);
    }
}

int uapp_reattach(struct uapp *a) {
    static uint64_t crashed_ms;
    struct wmchan_keep *keep = uchan_client_keep(&g_wmchan);
    if (!keep || !a->running || keep->fate == WMCHAN_FATE_GONE) return 0;
    uint64_t from = now_ms();
    if (keep->fate != WMCHAN_FATE_RESTART) {
        if (crashed_ms && from - crashed_ms < CRASH_AGAIN_MS) {
            ulog("uapp: the desktop crashed again -- not coming back to it\n");
            return 0;
        }
        crashed_ms = from;
    }
    ulog("uapp: the desktop is gone -- waiting for the next\n");
    while (uchan_client_reopen(&g_wmchan) != 0) {
        if (now_ms() - from > BACK_WAIT_MS) {
            ulog("uapp: no desktop came back\n");
            return 0;
        }
        sys_sleep_ms(BACK_POLL_MS);
    }
    keep->fate = WMCHAN_FATE_NONE;
    let_go(a);
    if (!a->running) return 1;   // a callback quit: the loop ends by itself
    // A WINDOW CLOSED SINCE THE CRASH left its place behind, and the next
    // to take its slot is not that window.
    for (int i = 0; i < WMCHAN_PLACES; i++)
        if (i ? i >= g_nslots || !DLG(i).top.slot : !a->has_top) keep->place[i].used = 0;
    cursor_images_again();
    g_gone_asked = 0;
    if (a->has_top && !toplevel_again(a)) {
        if (!uchan_client_server_alive(&g_wmchan)) return 1;   // it died too: asked about again
        ulog("uapp: the new desktop refused the window\n");
        return 0;
    }
    int n = dialogs_again() + (a->has_top != 0);
    wmap_forget();
    ulogf("uapp: pid %d back on the desktop, %d window(s), after %llu ms\n", (int)sys_getpid(), n,
          (unsigned long long)(now_ms() - from));
    return 1;
}
