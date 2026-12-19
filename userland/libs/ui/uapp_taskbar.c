// uapp's taskbar button: a progress bar and a count on the main window's
// button (abi/win_proto.h's WIN_REQ_TASKBAR_PROGRESS, _BADGE), set by
// the app or followed from a uui_transfers list. See ui/uapp.h.
#include "ui/uapp_internal.h"
#include "ui/uui_transfers.h"
#include "base/ulog.h"

void uapp_taskbar_progress(struct uapp *a, int state, int per_mille) {
    if (!a) return;
    if (state < WIN_PROGRESS_NONE || state > WIN_PROGRESS_BUSY) state = WIN_PROGRESS_NONE;
    if (per_mille < 0) per_mille = 0;
    if (per_mille > 1000) per_mille = 1000;
    if (state == WIN_PROGRESS_NONE || state == WIN_PROGRESS_BUSY) per_mille = 0;
    a->tb_state = state;
    a->tb_permille = per_mille;
}

void uapp_taskbar_badge(struct uapp *a, int count) {
    if (a) a->tb_badge = count < 0 ? 0 : count;
}

// IN FRONT: the main window or one of the app's dialog windows has the
// focus -- a finish while a conflict dialog is up was seen.
static int in_front(const struct uapp *a) {
    if (a->focused) return 1;
    for (int i = 0; i < g_nslots; i++)
        if (DLG(i).top.slot && DLG(i).focused) return 1;
    return 0;
}

void uapp_taskbar_finished(struct uapp *a) {
    if (a && !in_front(a)) a->tb_away++;
}

// ONCE PER ABSENCE: the mark lasts until the app is in front again, so a
// bell loop must not send a request per bell and fill the channel.
void uapp_request_attention(struct uapp *a) {
    if (!a || !a->has_top || !a->running || in_front(a) || a->attn_asked) return;
    if (wmchan_send(WIN_REQ_ATTENTION, a->window, 1, 0, 0, 0)) a->attn_asked = 1;
    else ulogf("uapp: the attention request was not sent\n");
}

void uapp_taskbar_follow(struct uapp *a, const struct uui_transfers *t) {
    if (!a) return;
    a->tb_follow = t;
    a->tb_done_seen = 0;
    if (!t) { a->tb_state = WIN_PROGRESS_NONE; a->tb_permille = 0; return; }
    for (int i = 0; i < t->count; i++)
        if (t->items[i].state == UUI_XFER_DONE) a->tb_done_seen++;
}

// The list as one button: what Explorer's single copy dialog says for
// every operation at once. A row's fraction, not its bytes, is averaged,
// since one row may count items and the next bytes.
static void follow(struct uapp *a, const struct uui_transfers *t) {
    int active = 0, running = 0, paused = 0, fractions = 0, done = 0;
    long sum = 0;
    for (int i = 0; i < t->count; i++) {
        const struct uui_xfer *x = &t->items[i];
        if (x->state == UUI_XFER_DONE) { done++; continue; }
        if (x->state != UUI_XFER_RUNNING && x->state != UUI_XFER_PAUSED &&
            x->state != UUI_XFER_QUEUED) continue;
        active++;
        running += x->state == UUI_XFER_RUNNING;
        paused += x->state == UUI_XFER_PAUSED;
        if (x->total) {
            unsigned long long got = x->got < x->total ? x->got : x->total;
            sum += (long)(got * 1000ull / x->total);
            fractions++;
        }
    }
    if (!active) uapp_taskbar_progress(a, WIN_PROGRESS_NONE, 0);
    else if (!running && paused) uapp_taskbar_progress(a, WIN_PROGRESS_PAUSED, fractions ? (int)(sum / fractions) : 0);
    else if (!fractions) uapp_taskbar_progress(a, WIN_PROGRESS_BUSY, 0);
    else uapp_taskbar_progress(a, WIN_PROGRESS_NORMAL, (int)(sum / fractions));
    // A row newly DONE is a finish; a list cleared moves the mark down.
    for (int k = a->tb_done_seen; k < done; k++) uapp_taskbar_finished(a);
    a->tb_done_seen = done;
}

void uapp_taskbar_sync(struct uapp *a) {
    if (!a->has_top || !a->running) return;
    if (a->tb_follow) follow(a, a->tb_follow);
    if (a->tb_state != a->tb_sent_state || a->tb_permille != a->tb_sent_permille) {
        // A refused send is retried next pass: nothing is marked sent.
        if (wmchan_send(WIN_REQ_TASKBAR_PROGRESS, a->window, a->tb_state, a->tb_permille, 0, 0)) {
            a->tb_sent_state = a->tb_state;
            a->tb_sent_permille = a->tb_permille;
        }
    }
    if (in_front(a)) a->tb_away = a->attn_asked = 0;
    int badge = a->tb_badge + a->tb_away;
    if (badge != a->tb_sent_badge &&
        wmchan_send(WIN_REQ_TASKBAR_BADGE, a->window, badge, 0, 0, 0))
        a->tb_sent_badge = badge;
}
