// dossnapui16.c -- the DOS window's snapshots over its picture (dossnapui16.h).
#include "dossnapui16.h"
#include "input_keys.h"
#include "base/udate.h"
#include "ui/utheme.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

static void free_list(struct dos_snapui *u) {
    dos16_snap_list_free(u->v, u->n);
    free(u->im);
    free(u->cap);
    u->v = 0;
    u->im = 0;
    u->cap = 0;
    u->n = 0;
}

void dos_snapui_init(struct dos_snapui *u, int id_restore, int id_delete, int id_back) {
    memset(u, 0, sizeof *u);
    uui_thumbstrip_init(&u->strip);
    u->strip.bg = ugfx_rgb(22, 22, 28);
    u->strip.sel = ugfx_rgb(120, 160, 230);           // the accent the mockup's ring has, light on the dark
    u->strip.aspect_w = 4;
    u->strip.aspect_h = 3;
    uui_button_init(&u->restore, 0, 0, 0, 0, "Go back to this moment", UUI_COLOR_UNSET, UUI_COLOR_UNSET, id_restore);
    uui_button_init(&u->del, 0, 0, 0, 0, "Delete", UUI_COLOR_UNSET, UUI_COLOR_UNSET, id_delete);
    uui_button_init(&u->back, 0, 0, 0, 0, "Back to the program", UUI_COLOR_UNSET, UUI_COLOR_UNSET, id_back);
    u->restore.outlined = u->del.outlined = u->back.outlined = 1;
    uui_button_set_default(&u->restore, 1);
}

static const struct uimg *thumb(void *ctx, int i, int px) {
    (void)px;
    struct dos_snapui *u = ctx;
    return i >= 0 && i < u->n ? &u->im[i] : 0;
}

static const char *caption(void *ctx, int i) {
    struct dos_snapui *u = ctx;
    return i >= 0 && i < u->n ? u->cap[i] : "";
}

void dos_snapui_reload(struct dos_snapui *u, const char *dir) {
    char was[sizeof u->v->file] = "";
    const struct dos16_snap_info *cur = dos_snapui_current(u);
    if (cur) snprintf(was, sizeof was, "%s", cur->file);
    free_list(u);
    struct dos16_snap_info *v = 0;
    int n = dir ? dos16_snap_list(dir, &v) : 0;
    u->im = n ? calloc((size_t)n, sizeof *u->im) : 0;
    u->cap = n ? calloc((size_t)n, sizeof *u->cap) : 0;
    if (n && (!u->im || !u->cap)) {
        free(u->im);
        free(u->cap);
        u->im = 0;
        u->cap = 0;
        dos16_snap_list_free(v, n);
        n = 0;
        v = 0;
    }
    u->v = v;
    u->n = n;
    int sel = n ? 0 : -1;
    for (int i = 0; i < n; i++) {
        for (size_t k = 0; k < (size_t)v[i].tw * v[i].th; k++) v[i].thumb[k] |= 0xFF000000u;   // opaque
        u->im[i] = (struct uimg){ v[i].tw, v[i].th, v[i].thumb, 0 };
        if (v[i].stale) snprintf(u->cap[i], sizeof u->cap[i], "Older w16");
        else {
            time_t t = (time_t)v[i].when;
            struct tm tm;
            localtime_r(&t, &tm);
            udate_format_tm(u->cap[i], sizeof u->cap[i], &tm, UDATE_TIME);
        }
        if (was[0] && !strcmp(was, v[i].file)) sel = i;
    }
    uui_thumbstrip_set(&u->strip, n, thumb, u);
    u->strip.label = caption;
    dos_snapui_select(u, sel);
}

void dos_snapui_free(struct dos_snapui *u) { free_list(u); }

const struct dos16_snap_info *dos_snapui_current(const struct dos_snapui *u) {
    return u->strip.selected >= 0 && u->strip.selected < u->n ? &u->v[u->strip.selected] : 0;
}

void dos_snapui_select(struct dos_snapui *u, int i) {
    uui_thumbstrip_select(&u->strip, i);
    const struct dos16_snap_info *c = dos_snapui_current(u);
    u->restore.disabled = !c || c->stale;              // one from an older w16 cannot be restored
    u->del.disabled = !c;
}

// THE LAYOUT, FONT-DERIVED: the title's two lines at the top, the strip at the bottom with cells a
// sixth of the room high (at least two and a half lines, at most five), the chosen one's picture
// between, as large as leaves the buttons their width beside it.
void dos_snapui_place(struct dos_snapui *u, int x, int y, int w, int h) {
    u->x = x, u->y = y, u->w = w, u->h = h;
    int lh = ugfx_char_h(), pad = lh, cell = h / 6;
    if (cell < lh * 5 / 2) cell = lh * 5 / 2;
    if (cell > lh * 5) cell = lh * 5;
    u->strip.cell_h = cell;
    int sw, sh;
    uui_thumbstrip_ops.natural_size(&u->strip, &sw, &sh);
    uui_thumbstrip_ops.set_geometry(&u->strip, x, y + h - sh, w, sh);
    int bw = 0, bh = 0, k;
    struct uui_button *b[] = { &u->restore, &u->del, &u->back };
    for (int i = 0; i < 3; i++) {
        uui_button_natural_size(b[i], &k, &bh);
        if (k > bw) bw = k;
    }
    int top = y + pad + 2 * lh + pad / 2, bottom = y + h - sh - pad / 2;
    int ph = bottom - top, pw = ph * 4 / 3, room = w - 3 * pad - bw;
    if (pw > room) pw = room, ph = pw * 3 / 4;
    if (ph > lh * 15) ph = lh * 15, pw = ph * 4 / 3;
    if (pw < 0 || ph < 0) pw = ph = 0;
    u->px = x + pad, u->py = top, u->pw = pw, u->ph = ph;
    u->tx = u->px + pw + pad;
    int by = top + 2 * lh + pad / 2;                   // under the time and its "ago"
    for (int i = 0; i < 3; i++) uui_button_set_geometry(b[i], u->tx, by + i * (bh + lh / 2), bw, bh);
}

// Text on the dimmed picture: the window's own ink is for its face, not this.
static void text(struct ugfx_surface *s, int x, int y, int max_w, const char *t, uint32_t c) {
    ugfx_draw_string_elided(s, x, y, max_w, t, c, UGFX_TRANSPARENT);
}

void dos_snapui_draw(struct dos_snapui *u, struct ugfx_surface *s, const char *prog, int running) {
    for (int r = 0; r < u->h; r++) ugfx_blend_hspan(s, u->x, u->y + r, u->w, ugfx_rgb(10, 10, 16), 0, 200);
    int lh = ugfx_char_h(), pad = lh, max = u->w - 2 * pad;
    uint32_t white = ugfx_rgb(255, 255, 255), soft = ugfx_rgb(200, 200, 210);
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    text(s, u->x + pad, u->y + pad, max, "Snapshots", white);
    ugfx_set_font(was);
    char sub[96];
    snprintf(sub, sizeof sub, "%s \xC2\xB7 %s", prog[0] ? prog : "DOS",
             running ? "paused while this is open" : "it has ended");
    text(s, u->x + pad, u->y + pad + lh, max, sub, soft);
    const struct dos16_snap_info *c = dos_snapui_current(u);
    int right = u->x + u->w - pad - u->tx;
    if (!c) {
        text(s, u->px, u->py, max, "No snapshots yet.", white);
        text(s, u->px, u->py + lh, max, running ? "Ctrl+F5 takes one of this moment, and goes on."
                                                 : "Snapshots are taken while the program runs: Ctrl+F5.", soft);
        return;
    }
    if (u->pw > 0 && u->ph > 0) {
        int dw, dh;
        uimg_fit_size(c->tw, c->th, u->pw, u->ph, UIMG_FIT_CONTAIN, &dw, &dh);
        ugfx_fill_rect(s, u->px, u->py, u->pw, u->ph, 0);
        ugfx_blit_scaled_alpha(s, u->px + (u->pw - dw) / 2, u->py + (u->ph - dh) / 2, dw, dh, c->thumb, c->tw, c->th,
                               c->tw, 255);
        ugfx_draw_rect(s, u->px - 1, u->py - 1, u->pw + 2, u->ph + 2, u->strip.sel);
    }
    char when[48], ago[48];
    time_t now = time(0);
    udate_when(when, sizeof when, (time_t)c->when, now);
    udate_ago(ago, sizeof ago, (time_t)c->when, now);
    was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    text(s, u->tx, u->py, right, when, white);
    ugfx_set_font(was);
    text(s, u->tx, u->py + lh, right, c->stale ? "Made by an older w16: it cannot be restored" : ago, soft);
    // The keys beside the buttons they mean, and the one with no button.
    struct { const struct uui_button *b; const char *key; } hint[] = {
        { &u->restore, "Enter" }, { &u->del, "Del" }, { &u->back, "Esc" } };
    for (int i = 0; i < 3; i++) {
        const struct uui_button *b = hint[i].b;
        int x = b->x + b->w + lh / 2;
        if (x < u->x + u->w - pad) text(s, x, b->y + (b->h - lh) / 2, u->x + u->w - pad - x, hint[i].key, soft);
    }
    const struct uui_button *last = &u->back;
    text(s, u->tx, last->y + last->h + lh / 2, right,
         running ? "Ctrl+F5 takes another of this moment" : "", soft);
}

int dos_snapui_key(struct dos_snapui *u, int code, unsigned mods) {
    int sel = u->strip.selected;
    switch (code) {
    case INPUT_KEY_LEFT: if (sel > 0) { dos_snapui_select(u, sel - 1); return SNAPUI_MOVED; } return SNAPUI_NONE;
    case INPUT_KEY_RIGHT:
        if (sel + 1 < u->n) { dos_snapui_select(u, sel + 1); return SNAPUI_MOVED; }
        return SNAPUI_NONE;
    case INPUT_KEY_HOME: if (u->n) { dos_snapui_select(u, 0); return SNAPUI_MOVED; } return SNAPUI_NONE;
    case INPUT_KEY_END: if (u->n) { dos_snapui_select(u, u->n - 1); return SNAPUI_MOVED; } return SNAPUI_NONE;
    case INPUT_KEY_ENTER: case INPUT_KEY_KPENTER: return u->restore.disabled ? SNAPUI_NONE : SNAPUI_RESTORE;
    case INPUT_KEY_DELETE: return u->del.disabled ? SNAPUI_NONE : SNAPUI_DELETE;
    case INPUT_KEY_ESC: return SNAPUI_CLOSE;
    case INPUT_KEY_F6: return (mods & KEY_MOD_CTRL) ? SNAPUI_CLOSE : SNAPUI_NONE;
    case INPUT_KEY_F5: return (mods & KEY_MOD_CTRL) ? SNAPUI_TAKE : SNAPUI_NONE;
    }
    return SNAPUI_NONE;
}
