// The pop-ups' surfaces, the desktop shell's to draw -- see wm_toasts.h.
#include "wm_toasts.h"

#include "wm_internal.h"
#include "wm_shell.h"
#include "wm_shadow.h"     // wm_damage_window_rect(), wm_shadow_margin()
#include "wm_log.h"
#include "crash_notice.h"
#include "win_proto.h"
#include "ui/ugfx.h"

static int is_toast(int i) {
    int host = wm_shell_host_pid();
    return host && windows[i]->shell == WM_SHELL_TOAST && windows[i]->client_pid == host;
}

static int shown(int i) { return windows[i]->state != WIN_MINIMIZED; }

static int index_of(const struct window *w) {
    for (int i = 0; i < window_count; i++) if (windows[i] == w) return i;
    return -1;
}

// The surface whose frame shows card `id`, shown or not; -1 for none.
static int surface_of(uint32_t id) {
    for (int i = 0; id && i < window_count; i++)
        if (is_toast(i) && windows[i]->toast_id == id) return i;
    return -1;
}

static void hide(int i) {
    struct window *w = windows[i];
    wm_damage_window_rect(w->x, w->y, w->w, w->h);
    wm_shell_hide(i);
    WM_REDRAW();
}

// Over every window, as Start is when it shows -- with no grab, so input
// still goes past it.
static void show(int i, int x, int y) {
    struct window *w = windows[i];
    for (int k = i; k < window_count - 1; k++) windows[k] = windows[k + 1];
    windows[window_count - 1] = w;
    if (!w->open_seq) w->open_seq = wm_open_seq_for(w->client_pid);
    w->x = x;
    w->y = y;
    w->state = WIN_NORMAL;
    w->popup_grab = 0;
    w->client_damage_all = 1;
    wm_damage_window_rect(x, y, w->w, w->h);
    WM_REDRAW();
}

void wm_toasts_adopt(int idx) {
    struct window *w = windows[idx];
    w->shell = WM_SHELL_TOAST;
    w->popup = 1;
    w->popup_grab = 0;
    w->popup_parent = WIN_DIALOG_NO_OWNER;
    w->dialog = 0;
    w->modal = 0;
    w->w = w->client_w;
    w->h = w->client_h;
    w->toast_id = w->toast_next = 0;
    wm_logf("wm: pid %d's window %u is a pop-up's\n", w->client_pid, w->client_win);
    wm_shell_hide(idx);
    crash_notice_shell_ready();   // the cards up now, published to it and told
}

static void unpack(int16_t r[4], int32_t xy, int32_t wh) {
    r[0] = (int16_t)(xy & 0xFFFF); r[1] = (int16_t)((uint32_t)xy >> 16);
    r[2] = (int16_t)(wh & 0xFFFF); r[3] = (int16_t)((uint32_t)wh >> 16);
}

void wm_toasts_request(int idx, uint32_t id, int32_t b, int32_t c, const struct win_shell_toast *t) {
    struct window *w = windows[idx];
    if (w->shell != WM_SHELL_TOAST) return;
    w->toast_next = id;
    unpack(w->toast_btn_next[0], b, c);
    for (int k = 0; k < 4; k++)
        for (int j = 0; j < 4; j++) w->toast_btn_next[k + 1][j] = (int16_t)t->r[k][j];
    if (id) return;
    w->toast_id = 0;
    if (shown(idx)) hide(idx);
}

// THE FIRST FRAME FOR A CARD SHOWS IT; one of another size is placed again.
int wm_toasts_presented(int idx, int cw, int ch) {
    struct window *w = windows[idx];
    if (!w->toast_next) return idx;
    if (shown(idx) && (cw != w->w || ch != w->h)) wm_damage_window_rect(w->x, w->y, w->w, w->h);
    w->toast_id = w->toast_next;
    crash_notice_drawn(w->toast_id);
    for (int k = 0; k < 5; k++)
        for (int j = 0; j < 4; j++) w->toast_btn[k][j] = w->toast_btn_next[k][j];
    w->w = cw;
    w->h = ch;
    crash_notice_restack();
    return index_of(w);
}

static int pad(void) { return ugfx_char_h() * 2 / 3; }

// A REMOTE REQUEST STANDS AT THE TOP RIGHT, apart from the stack at the bottom
// right (both inside the dock area, whichever edge the strip is on): it is a
// question with a deadline, and it must not sit under the tray card that shows
// the session it would open.
int wm_toasts_restack(void) {
    int cov = crash_notice_covered();
    // ONE AT A TIME: hiding one moves the others in windows[].
    for (int again = 1; again;) {
        again = 0;
        for (int i = 0; i < window_count; i++) {
            if (!is_toast(i) || !shown(i)) continue;
            uint32_t id = windows[i]->toast_id;
            if (cov || !id || crash_notice_index(id) < 0) { hide(i); again = 1; break; }
        }
    }
    struct urect a;
    wm_dock_area(&a);
    int before[2] = { 0, 0 }, over = 0;
    for (int k = 0; k < crash_notice_count(); k++) {
        int remote;
        uint32_t id = crash_notice_id_at(k, &remote);
        int i = surface_of(id);
        if (i < 0) continue;
        struct window *w = windows[i];
        int x = a.x + a.w - w->w - pad();
        int y = remote ? a.y + pad() + before[1] : a.y + a.h - pad() - before[0] - w->h;
        before[remote] += w->h + pad();
        if (remote ? y + w->h > a.y + a.h : y < a.y) over = 1;
        if (cov) continue;
        if (!shown(i)) {
            show(i, x, y);
        } else if (x != w->x || y != w->y) {
            wm_damage_window_rect(w->x, w->y, w->w, w->h);
            w->x = x;
            w->y = y;
            wm_damage_window_rect(x, y, w->w, w->h);
            WM_REDRAW();
        }
    }
    return over;
}

int wm_toasts_rect(uint32_t id, int *x, int *y, int *w, int *h) {
    int i = surface_of(id);
    if (i < 0 || !shown(i)) return 0;
    *x = windows[i]->x; *y = windows[i]->y; *w = windows[i]->w; *h = windows[i]->h;
    return 1;
}

int wm_toasts_button(uint32_t id, int b, int r[4]) {
    int i = surface_of(id);
    if (b < 0 || b > 4 || i < 0 || !shown(i)) return 0;
    const int16_t *q = windows[i]->toast_btn[b];
    if (q[2] <= 0 || q[3] <= 0) return 0;
    r[0] = windows[i]->x + q[0]; r[1] = windows[i]->y + q[1]; r[2] = q[2]; r[3] = q[3];
    return 1;
}

int wm_toasts_union(int *x, int *y, int *w, int *h) {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0, any = 0;
    for (int i = 0; i < window_count; i++) {
        if (!is_toast(i) || !shown(i)) continue;
        const struct window *t = windows[i];
        if (!any || t->x < x0) x0 = t->x;
        if (!any || t->y < y0) y0 = t->y;
        if (!any || t->x + t->w > x1) x1 = t->x + t->w;
        if (!any || t->y + t->h > y1) y1 = t->y + t->h;
        any = 1;
    }
    if (!any) return 0;
    int m = wm_shadow_margin();
    *x = x0 - m; *y = y0 - m; *w = x1 - x0 + 2 * m; *h = y1 - y0 + 2 * m;
    return 1;
}
