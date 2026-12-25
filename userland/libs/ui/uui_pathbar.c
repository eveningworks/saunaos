// pathbar -- a breadcrumb path. See ui/uui_pathbar.h.
#include "ui/uui_pathbar.h"
#include <stdio.h>
#include "ui/uui_widget.h"
#include "ui/uui_primitives.h"
#include "ui/uui_describe.h"
#include "ui/utheme.h"
#include "ui/ustyle.h"
#include "media/icon_cache.h"
#include "keyboard.h"
#include "win_proto.h"   // WIN_CURSOR_*
#include "base/ulistdir.h"   // ULIST_NAME_MAX
#include "base/ulog.h"
#include <stdlib.h>
#include <string.h>

#define PAD      10  // inside a segment, each side -- clear of the chip's round ends
#define SEP_W    12  // the chevron between segments
#define EDIT_GAP 28  // blank space kept at the right: a click there edits
#define ICON_PAD 7   // either side of a root chip that is an icon alone (Home)

// --- the path, as segments ----------------------------------------------

// How long a "scheme:/" prefix the path opens with -- the root of a
// virtual folder, which is not a component -- or 0.
static int scheme_len(const char *path) {
    int i = 0;
    while ((path[i] >= 'a' && path[i] <= 'z') || (path[i] >= '0' && path[i] <= '9')) i++;
    return (i > 0 && path[i] == ':' && path[i + 1] == '/') ? i + 2 : 0;
}

// Never NULL: "/" when the path could not be had.
static const char *path_of(const struct uui_pathbar *p) { return p->path ? p->path : "/"; }

// How long the home folder is, trailing slashes aside, when the path is in
// it (`home` set, not "/"); else 0.
static int home_len(const struct uui_pathbar *p, const char *path) {
    if (!p->home || p->home[0] != '/' || scheme_len(path)) return 0;
    size_t hl = strlen(p->home);
    while (hl > 1 && p->home[hl - 1] == '/') hl--;
    if (hl <= 1 || strncmp(path, p->home, hl) || (path[hl] && path[hl] != '/')) return 0;
    return (int)hl;
}

// How many bytes of the path the ROOT chip stands for: a "scheme:/"
// prefix, the home folder when the path is in it, else none ("/").
static int base_len(const struct uui_pathbar *p, const char *path) {
    int sl = scheme_len(path);
    return sl ? sl : home_len(p, path);
}

// Component `k` (1-based) of the path past its root: where it starts and
// its length. 0 when there is no such component.
static int component(const struct uui_pathbar *p, int k, int *start, int *len) {
    const char *path = path_of(p);
    int i = base_len(p, path), n = 0;
    while (path[i]) {
        while (path[i] == '/') i++;
        if (!path[i]) break;
        int s = i;
        while (path[i] && path[i] != '/') i++;
        if (++n == k) { *start = s; *len = i - s; return 1; }
    }
    return 0;
}

static int seg_count(const struct uui_pathbar *p) {
    int n = 1, s, l;
    while (component(p, n, &s, &l)) n++;
    return n;   // the root plus each component
}

// Segment `k`'s path, allocated: "/" (or "scheme:/", or the home folder)
// for the root, else the path up to its end. NULL out of memory.
static char *seg_path(const struct uui_pathbar *p, int k) {
    const char *path = path_of(p);
    int s, l;
    if (k <= 0 || !component(p, k, &s, &l)) {
        int bl = base_len(p, path);
        return bl ? strndup(path, (size_t)bl) : strdup("/");
    }
    return strndup(path, (size_t)(s + l));
}

// The root chip's label and icon: a registered scheme's, else the
// filesystem root's.
static int root_scheme(const struct uui_pathbar *p) {
    int sl = scheme_len(path_of(p));
    for (int i = 0; sl && i < p->nscheme; i++)
        if (!strncmp(path_of(p), p->scheme[i].prefix, (size_t)sl) && !p->scheme[i].prefix[sl])
            return i;
    return -1;
}

static const char *root_icon(const struct uui_pathbar *p) {
    int i = root_scheme(p);
    if (i >= 0) return p->scheme[i].icon;
    return home_len(p, path_of(p)) ? p->home_icon : p->root_icon;
}

static void seg_label(const struct uui_pathbar *p, int k, char *out, int cap) {
    int s, l;
    if (k == 0) {
        int i = root_scheme(p), sl = scheme_len(path_of(p));
        if (i >= 0) strlcpy(out, p->scheme[i].label, (size_t)cap);
        else if (sl) snprintf(out, (size_t)cap, "%.*s", sl, path_of(p));
        // Home: named only where it IS the folder; above another, its icon.
        else if (home_len(p, path_of(p)))
            strlcpy(out, seg_count(p) == 1 && p->home_label ? p->home_label : "", (size_t)cap);
        else strlcpy(out, p->root_label ? p->root_label : "/", (size_t)cap);
        return;
    }
    if (k == UUI_PATHBAR_ELIDED) { strlcpy(out, "...", (size_t)cap); return; }
    if (!component(p, k, &s, &l)) { out[0] = '\0'; return; }
    if (l > cap - 1) l = cap - 1;
    memcpy(out, path_of(p) + s, (size_t)l);
    out[l] = '\0';
}

// --- layout -------------------------------------------------------------

struct lay {
    int n;
    int note;                   // the readout has room beside the crumbs
    int seg[UUI_PATHBAR_SEGS];  // a segment index, or UUI_PATHBAR_ELIDED
    int x[UUI_PATHBAR_SEGS], w[UUI_PATHBAR_SEGS];
};

static int icon_px(void) { return ugfx_char_h(); }

static int text_w(const char *s, int bold) {
    const struct ugfx_font *was = bold ? ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD)) : 0;
    int w = ugfx_text_width(s);
    if (bold) ugfx_set_font(was);
    return w;
}

// A segment's label: one component, so a NAME's bound. Drawn clipped.
#define LABEL_MAX ULIST_NAME_MAX

// The LAST segment is bold -- where you are -- so it is measured bold.
static int seg_w(const struct uui_pathbar *p, int k, int last) {
    char label[LABEL_MAX];
    seg_label(p, k, label, sizeof label);
    if (k == 0 && root_icon(p) && !label[0]) return icon_px() + 2 * ICON_PAD;   // an icon alone
    int w = 2 * PAD + text_w(label, last);
    if (k == 0 && root_icon(p)) w += icon_px() + 4;
    return w;
}

// The note's share of the right end, its gap included; 0 without one, or
// when it would take more than a third -- the crumbs keep the most of the
// bar, and a readout is shown whole or not at all ("6 ite.." says nothing).
static int note_w(const struct uui_pathbar *p) {
    if (!p->note || !p->note[0]) return 0;
    int w = ugfx_text_width(p->note) + 2 * PAD;
    return w > p->w / 3 ? 0 : w;
}
// Where the first chip starts: clear of a capsule's round end.
static int lead(const struct uui_pathbar *p) { return p->capsule ? p->h / 4 + 1 : 2; }

// TOO NARROW, things give way in this order: the readout at the right
// end, then the leading crumbs fold into "..." after the root, then the
// root itself, then the "..." -- where you are is never cut by the field's
// edge or drawn over; at the very last its label is ellipsized in its chip.
static void layout(const struct uui_pathbar *p, struct lay *l) {
    int n = seg_count(p);
    int room = p->w - 2 - lead(p) - EDIT_GAP;
    int total = 0;
    for (int k = 0; k < n; k++) total += seg_w(p, k, k == n - 1) + (k ? SEP_W : 0);
    l->note = note_w(p) > 0 && total <= room - note_w(p);
    int avail = room - (l->note ? note_w(p) : 0);
    int lastw = seg_w(p, n - 1, 1), ellw = seg_w(p, UUI_PATHBAR_ELIDED, 0);

    // Every segment, or the root, "...", and as many of the last as fit
    // -- always at least the last one, which is where you are. The table
    // holds UUI_PATHBAR_SEGS: a deeper path folds even when it would fit.
    int first = 1, root = 1, ell = 0;
    if ((total > avail || n > UUI_PATHBAR_SEGS) && n > 1) {
        ell = 1;
        first = n - 1;
        int used = seg_w(p, 0, 0) + SEP_W + ellw + SEP_W + lastw;
        if (used > avail) {                       // no room for the root
            root = 0;
            if (ellw + SEP_W + lastw > avail) ell = 0;   // nor the "..."
        }
        while (root && first > 1 && n - first < UUI_PATHBAR_SEGS - 2 &&
               used + SEP_W + seg_w(p, first - 1, 0) <= avail) {
            first--;
            used += SEP_W + seg_w(p, first, 0);
        }
        if (root && first == 1) ell = 0;          // nothing left hidden
    }
    l->n = 0;
    int x = p->x + lead(p);
    for (int k = 0; k < n; k++) {
        int seg = k;
        if (k == 0 && !root) continue;
        if (k > 0 && k < first) {
            if (k != 1 || !ell) continue;
            seg = UUI_PATHBAR_ELIDED;
        }
        if (l->n) x += SEP_W;
        l->seg[l->n] = seg;
        l->x[l->n] = x;
        l->w[l->n] = seg_w(p, seg, k == n - 1);
        x += l->w[l->n];
        l->n++;
    }
    // The last chip alone and still too wide: kept inside the field.
    if (l->n > 0) {
        int i = l->n - 1, right = p->x + p->w - lead(p);
        if (l->x[i] + l->w[i] > right) l->w[i] = right - l->x[i] > 0 ? right - l->x[i] : 0;
    }
}

static int hit_seg(const struct uui_pathbar *p, int cx, int cy) {
    if (!uui_hit(p->x, p->y, p->w, p->h, cx, cy)) return -1;
    struct lay l;
    layout(p, &l);
    for (int i = 0; i < l.n; i++)
        if (cx >= l.x[i] && cx < l.x[i] + l.w[i]) return l.seg[i];
    return -1;
}

// Where a segment (or the "...") takes you, allocated.
static char *target_of(const struct uui_pathbar *p, int seg) {
    if (seg == UUI_PATHBAR_ELIDED) {
        struct lay l;
        layout(p, &l);
        // The parent of the first segment shown after the "...".
        int after = 1;
        for (int i = 0; i + 1 < l.n; i++)
            if (l.seg[i] == UUI_PATHBAR_ELIDED) after = l.seg[i + 1];
        return seg_path(p, after - 1);
    }
    return seg_path(p, seg);
}

// A navigation parked for uui_pathbar_take(); NULL is logged and dropped.
static void park(struct uui_pathbar *p, char *to) {
    if (!to) { ulogf("pathbar: out of memory taking a path\n"); return; }
    free(p->taken);
    p->taken = to;
}

// --- the API ------------------------------------------------------------

void uui_pathbar_init(struct uui_pathbar *p, const char *root_label, const char *root_icon) {
    memset(p, 0, sizeof *p);
    p->root_label = root_label;
    p->root_icon = root_icon;
    p->hot = p->armed = -1;
    p->path = strdup("/");
    uui_textbox_init(&p->edit, "");
}

void uui_pathbar_free(struct uui_pathbar *p) {
    free(p->path);
    free(p->taken);
    p->path = p->taken = 0;
}

const char *uui_pathbar_path(const struct uui_pathbar *p) { return path_of(p); }

void uui_pathbar_set_scheme(struct uui_pathbar *p, const char *prefix,
                            const char *label, const char *icon) {
    if (p->nscheme >= (int)(sizeof p->scheme / sizeof p->scheme[0])) return;
    p->scheme[p->nscheme].prefix = prefix;
    p->scheme[p->nscheme].label = label;
    p->scheme[p->nscheme].icon = icon;
    p->nscheme++;
}

void uui_pathbar_set_path(struct uui_pathbar *p, const char *path) {
    char *was = p->path;
    p->path = strdup(path && path[0] ? path : "/");
    if (!p->path) ulogf("pathbar: out of memory showing a path\n");   // shown as "/"
    free(was);
    p->editing = 0;
    uui_textbox_set_active(&p->edit, 0);
    p->hot = p->armed = -1;
}

void uui_pathbar_begin_edit(struct uui_pathbar *p) {
    uui_textbox_init(&p->edit, path_of(p));
    uui_textbox_set_geometry(&p->edit, p->x, p->y, p->w, p->h);
    uui_textbox_set_active(&p->edit, 1);
    uui_textbox_key(&p->edit, 0x01);   // Ctrl-A: typing replaces the path
    p->editing = 1;
    p->hot = p->armed = -1;
}

void uui_pathbar_end_edit(struct uui_pathbar *p) {
    p->editing = 0;
    uui_textbox_set_active(&p->edit, 0);
}

int uui_pathbar_is_editing(const struct uui_pathbar *p) { return p->editing; }

char *uui_pathbar_take(struct uui_pathbar *p) {
    char *t = p->taken;
    p->taken = 0;
    return t;
}

int uui_pathbar_segment_count(const struct uui_pathbar *p) {
    struct lay l;
    layout(p, &l);
    return l.n;
}

int uui_pathbar_segment_rect(const struct uui_pathbar *p, int i,
                             int *x, int *y, int *w, int *h) {
    struct lay l;
    layout(p, &l);
    for (int j = 0; j < l.n; j++) {
        if (l.seg[j] != i) continue;
        if (x) *x = l.x[j];
        if (y) *y = p->y + 2;
        if (w) *w = l.w[j];
        if (h) *h = p->h - 4;
        return 1;
    }
    return 0;
}

// --- drawing ------------------------------------------------------------

static void draw_chevron(struct ugfx_surface *s, int x, int y, int h, uint32_t c) {
    int cy = y + h / 2;
    for (int r = 0; r < 4; r++) {
        ugfx_fill_rect(s, x + 4 + r, cy - 3 + r, 1, 1, c);
        ugfx_fill_rect(s, x + 4 + r, cy + 3 - r, 1, 1, c);
    }
}

static void op_draw(struct ugfx_surface *s, const void *w) {
    const struct uui_pathbar *p = w;
    if (p->editing) { uui_textbox_draw(s, &p->edit); return; }

    // THE FIELD'S OWN FRAME, rounded as the theme's Corners say -- the
    // same call a text field draws with, so the bar and the field it turns
    // into when clicked (and the search box beside it) match.
    uint32_t bg = UTHEME_WHITE, fg = UTHEME_TEXT;
    int square = ustyle_face(USTYLE_FIELD, UUI_STATE_REST) != 0;   // the field is the theme's: no capsules in it
    if (p->capsule && !square) {
        bg = uui_pathbar_capsule_bg();
        uui_fill_round_rect(s, p->x, p->y, p->w, p->h, UUI_CAPSULE, bg);
    } else {
        uui_field_frame(s, p->x, p->y, p->w, p->h, bg, UTHEME_BORDER, 0);
    }

    struct lay l;
    layout(p, &l);
    int n = seg_count(p);
    uint32_t dim = uui_state_bg(fg, UUI_STATE_DISABLED);
    struct ugfx_clip saved;   // intersected, never replaced: a partial frame's clip stays
    ugfx_clip_save(s, &saved);
    ugfx_clip_intersect(s, p->x + 1, p->y + 1, p->w - 2, p->h - 2);
    for (int i = 0; i < l.n; i++) {
        int k = l.seg[i], x = l.x[i], sw = l.w[i];
        int last = (k == n - 1);
        if (i) draw_chevron(s, x - SEP_W, p->y, p->h, dim);
        // EACH SEGMENT A CHIP: an accent wash for the folders above, the
        // folder you are in filled in the accent -- the colour-coded File
        // Manager's breadcrumb (2026-10-01), and where you are reads first.
        // The capsule look keeps only where you are as a chip; the folders
        // above are words until the pointer is on one.
        uint32_t chip = last ? UTHEME_ACCENT : p->capsule ? bg : ugfx_blend(bg, UTHEME_ACCENT, 34);
        uint32_t cfg = last ? UTHEME_ACCENT_TEXT : fg;
        if (k == p->armed) chip = uui_state_bg(chip, UUI_STATE_PRESSED);
        else if (k == p->hot) chip = uui_state_bg(chip, UUI_STATE_HOVER);
        if (chip != bg) uui_fill_round_rect(s, x, p->y + 3, sw, p->h - 6, square ? 0 : UUI_CAPSULE, chip);
        uint32_t sbg = chip;

        char label[LABEL_MAX];
        seg_label(p, k, label, sizeof label);
        int tx = x + PAD;
        if (k == 0 && root_icon(p)) {
            const struct uimg *ico = icon_get(root_icon(p), icon_px());
            int ix = label[0] ? tx : x + (sw - icon_px()) / 2;   // an icon alone is centred
            if (ico) ugfx_blit_alpha(s, ix, p->y + (p->h - ico->h) / 2,
                                     ico->w, ico->h, ico->px, ico->w);
            tx += icon_px() + 4;
        }
        if (label[0] && x + sw - PAD > tx) {
            const struct ugfx_font *was = last ? ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD)) : 0;
            ugfx_draw_string_elided(s, tx, p->y + (p->h - ugfx_char_h()) / 2,
                                    x + sw - PAD - tx, label, cfg, sbg);
            if (last) ugfx_set_font(was);
        }
    }
    int nw = l.note ? note_w(p) : 0;
    if (nw && nw < p->w - lead(p))
        ugfx_draw_string_elided(s, p->x + p->w - nw + PAD, p->y + (p->h - ugfx_char_h()) / 2,
                                nw - 2 * PAD, p->note, dim, bg);
    ugfx_clip_restore(s, &saved);
    if (p->focused) uui_focus_ring(s, p->x, p->y, p->w, p->h);
}

// --- input ----------------------------------------------------------------

static int op_press(void *w, int cx, int cy, unsigned mods) {
    struct uui_pathbar *p = w;
    if (p->editing) return uui_textbox_ops.press(&p->edit, cx, cy, mods);
    int k = hit_seg(p, cx, cy);
    if (k != -1) { p->armed = k; return 1; }
    // Past the last segment: the path as text, to type over.
    uui_pathbar_begin_edit(p);
    return 1;
}

static int op_motion(void *w, int cx, int cy, unsigned buttons) {
    struct uui_pathbar *p = w;
    if (p->editing)
        return uui_textbox_ops.motion ? uui_textbox_ops.motion(&p->edit, cx, cy, buttons) : 0;
    int k = hit_seg(p, cx, cy);
    if (k == p->hot) return 0;
    p->hot = k;
    return 1;
}

// A click is a press and a release on the SAME segment.
static int op_release(void *w, int cx, int cy) {
    struct uui_pathbar *p = w;
    if (p->editing) {
        if (uui_textbox_ops.release) uui_textbox_ops.release(&p->edit, cx, cy);
        return 1;
    }
    int k = p->armed;
    p->armed = -1;
    if (k != -1 && hit_seg(p, cx, cy) == k) park(p, target_of(p, k));
    return 1;
}

static int op_key(void *w, int key, unsigned mods) {
    struct uui_pathbar *p = w;
    if (!p->editing) return 0;
    if (key == '\n' || key == '\r') {
        park(p, strdup(uui_textbox_text(&p->edit)));
        return 1;
    }
    if (key == 0x1B) { uui_pathbar_end_edit(p); return 1; }
    return uui_textbox_key_mods(&p->edit, key, mods);
}

static int op_accepts_focus(const void *w) { return ((const struct uui_pathbar *)w)->editing; }
static void op_set_focused(void *w, int on) {
    struct uui_pathbar *p = w;
    p->focused = on;
    if (!on && p->editing) uui_pathbar_end_edit(p);
}

static int op_cursor(const void *w, int cx, int cy) {
    (void)cx; (void)cy;
    return ((const struct uui_pathbar *)w)->editing ? WIN_CURSOR_TEXT : WIN_CURSOR_DEFAULT;
}

static void op_natural(const void *w, int *out_w, int *out_h) {
    const struct uui_pathbar *p = w;
    int h;
    uui_textbox_natural_size(&p->edit, 0, &h);
    if (h < ugfx_char_h() + 8) h = ugfx_char_h() + 8;
    if (out_w) *out_w = 0;    // no preference: it stretches
    if (out_h) *out_h = h;
}

static void op_geometry(void *w, int x, int y, int width, int height) {
    struct uui_pathbar *p = w;
    p->x = x; p->y = y; p->w = width; p->h = height;
    uui_textbox_set_geometry(&p->edit, x, y, width, height);
}

static void op_bounds(const void *w, int *x, int *y, int *bw, int *bh) {
    const struct uui_pathbar *p = w;
    if (x) *x = p->x;
    if (y) *y = p->y;
    if (bw) *bw = p->w;
    if (bh) *bh = p->h;
}

static int op_hit(const void *w, int cx, int cy) {
    const struct uui_pathbar *p = w;
    return uui_hit(p->x, p->y, p->w, p->h, cx, cy);
}

uint32_t uui_pathbar_capsule_bg(void) {
    if (ustyle_face(USTYLE_FIELD, UUI_STATE_REST)) return UTHEME_WHITE;
    return ugfx_blend(UTHEME_PANEL_BG, UTHEME_TEXT, 14);
}

static void op_describe(const void *w, const struct uui_describe *d) {
    const struct uui_pathbar *p = w;
    struct lay l;
    layout(p, &l);
    for (int i = 0; i < l.n; i++)
        uui_describe_rect_i(d, "seg", l.seg[i], l.x[i], p->y + 2, l.w[i], p->h - 4);
    uui_describe_int(d, "editing", p->editing);
    uui_describe_int(d, "note", l.note);
    uui_describe_int(d, "chips", l.n);
}

// The inner field's, for the shared edit menu (ui/uui_widget.h).
static int pathbar_edit_target(void *w, int cx, int cy, struct uui_edit_target *out) {
    struct uui_pathbar *p = (struct uui_pathbar *)w;
    if (!p->editing) return 0;   // the field shows only then
    return uui_textbox_edit_target(&p->edit, cx, cy, out);
}

const struct uui_widget_ops uui_pathbar_ops = {
    .natural_size  = op_natural,
    .set_geometry  = op_geometry,
    .bounds        = op_bounds,
    .draw          = op_draw,
    .hit           = op_hit,
    .press         = op_press,
    .motion        = op_motion,
    .release       = op_release,
    .key           = op_key,
    .accepts_focus = op_accepts_focus,
    .set_focused   = op_set_focused,
    .cursor        = op_cursor,
    .describe      = op_describe,
    .edit_target = pathbar_edit_target,
};
