// uapp's FILE DRAGS between windows: a drag that began in one of this
// program's windows offered to the compositor, and one from another program
// brought to the widgets of the window it is over -- the main window, or one
// opened with UAPP_WIN_FILE_DRAGS. The session inside a window is the router's
// (ui/uui_route.h, rule 3); see ui/uapp_internal.h for the rest of uapp.
//
// ONE POINTER, SO ONE DRAG: what the compositor was last told is the app's,
// whichever window it is about.
#include "ui/uapp_internal.h"

// WHAT A RELEASE HERE WOULD DO, for the compositor's drag image
// (WIN_REQ_DRAG_FEEDBACK): "Move to Pictures" when a widget would take
// it, or the widget's own line; sent only when it changes, so a held pointer sends nothing.
static void feedback(struct uapp *a, const struct uapp_top *t, const struct uui_drag *dg) {
    int acc = dg && dg->accepted, copy = dg && dg->copy;
    char text[sizeof a->fb_text] = "";
    if (dg && dg->says && dg->says[0])
        snprintf(text, sizeof text, "%s", dg->says);
    else if (acc && dg->target_name && dg->target_name[0])
        snprintf(text, sizeof text, "%s to %s", copy ? "Copy" : "Move", dg->target_name);
    if (a->fb_sent && acc == a->fb_acc && copy == a->fb_copy && !strcmp(text, a->fb_text)) return;
    a->fb_sent = 1;
    a->fb_acc = acc;
    a->fb_copy = copy;
    snprintf(a->fb_text, sizeof a->fb_text, "%s", text);
    wmchan_send(WIN_REQ_DRAG_FEEDBACK, t->slot, acc, copy, 0, text);
}

void drag_forget(struct uapp *a, struct uapp_top *t) {
    a->drag_exported = 0;
    a->fb_sent = 0;
    t->router.ghost_elsewhere = 0;
}

// An exported drag is over: the toolkit draws its own ghosts again.
static void export_end(struct uapp *a, struct uapp_top *t) {
    if (a->drag_exported) wmchan_send(WIN_REQ_DRAG_END, t->slot, 0, 0, 0, 0);
    drag_forget(a, t);
}

void drag_moved(struct uapp *a, struct uapp_top *t, int was) {
    const struct uui_drag *dg = uui_router_drag(&t->router);
    // A drag just began: tell the compositor, so it can offer it to
    // whatever the pointer leaves this window for. The source widget
    // has filled the drag slot (media/uclip.h) in drag_start.
    // FILES only: a row moved within its own widget (UUI_DRAG_ROW) is
    // nothing another window could take, and the slot it would offer
    // is whatever the last file drag left there.
    if (dg && !was && dg->kind == UUI_DRAG_FILES) {
        wmchan_send(WIN_REQ_DRAG_START, t->slot, dg->count, 0, 0, 0);
        a->drag_exported = 1;
        t->router.ghost_elsewhere = 1;   // the compositor draws it now
    }
    if (a->drag_exported) feedback(a, t, dg);
}

int drag_released(struct uapp *a, struct uapp_top *t, int was) {
    // The slot stays: a target in another window reads it AFTER
    // this release reaches the compositor (wm_dnd.c says why).
    if (was) export_end(a, t);
    else a->drag_exported = 0;
    return uui_router_take_drop(&t->router);
}

int drag_escaped(struct uapp *a, struct uapp_top *t, int key) {
    if (!t->router.count || key != 0x1B || !uui_router_drag_active(&t->router)) return 0;
    uui_router_drag_cancel(&t->router);
    export_end(a, t);
    t->dirty = 1;
    return 1;
}

int drag_from_outside(struct uapp *a, struct uapp_top *t, const struct win_event *ev) {
    if (!t->router.count) return 0;
    if (ev->type == WIN_EV_DRAG_LEAVE) {
        a->fb_sent = 0;   // a return here answers afresh
        uui_router_extern_leave(&t->router);
        top_changed(t);
        return 0;
    }
    // The files are in the drag slot; the directory they are in and the
    // count come from it, so the fileview's own refusal ("their own
    // directory") still works.
    // READ ONCE PER DRAG, not per motion: a large drag's slot is a
    // mapping, and DRAG_OVER comes with every pointer move.
    static struct uclip c;
    static char dir[80], label[80];
    static unsigned seen_serial;
    static int seen_valid, n;
    unsigned serial = uclip_peek_drag_serial();
    if (!seen_valid || serial != seen_serial) {
        uclip_drag_load(&c);
        n = uclip_kind(&c) == UCLIP_KIND_FILES ? uclip_count(&c) : 0;
        const char *first = n > 0 ? uclip_path(&c, 0) : 0;
        if (!first) n = 0;
        if (n > 0) {
            k_path_dirname(first, dir, sizeof dir);
            if (n == 1) snprintf(label, sizeof label, "%s", k_path_basename(first));
            else snprintf(label, sizeof label, "%d items", n);
        }
        uclip_free(&c);   // `first` is spent: dir and label are copies
        seen_serial = serial;
        seen_valid = 1;
    }
    if (n <= 0) return 0;
    unsigned mods = WIN_MOUSE_MODS(ev->mods);
    int id = 0;
    if (ev->type == WIN_EV_DRAG_OVER) {
        uui_router_extern_over(&t->router, ev->a, ev->b, mods, dir, n, label);
        feedback(a, t, &t->router.drag);
    } else {
        id = uui_router_extern_drop(&t->router, ev->a, ev->b, mods);
    }
    top_changed(t);
    return id;
}

// The payload of the drag going on in `t`, else of the drop just reported.
static const struct uui_drag *payload(const struct uapp_top *t) {
    return uui_router_drag_active(&t->router) ? uui_router_drag(&t->router) : uui_router_dropped(&t->router);
}

int uapp_drag_active(struct uapp *a) { return uui_router_drag_active(&a->top.router); }
const struct uui_drag *uapp_drag(struct uapp *a) { return payload(&a->top); }
int uapp_window_drag_active(const struct uapp_window *w) {
    return w && w->top.slot && uui_router_drag_active(&w->top.router);
}
const struct uui_drag *uapp_window_drag(const struct uapp_window *w) { return w ? payload(&w->top) : 0; }
