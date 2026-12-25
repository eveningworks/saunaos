// places -- the Places and Devices list. See ui/uui_places.h.
#include "ui/uui_places.h"
#include "ui/uui_widget.h"
#include "ui/uui_primitives.h"
#include "ui/uui_describe.h"
#include "ui/utheme.h"
#include "media/icon_cache.h"
#include "base/human.h"
#include "rt/sys.h"
#include "query_abi.h"
#include "userfs_abi.h"
#include "net/unetmount.h"
#include "base/upins.h"
#include "net/uvolinfo.h"
#include "kpath.h"
#include "keyboard.h"
#include "base/ulog.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

// --- geometry: rows of two heights, a rule and a caption between groups --

static int place_h(void)  { return ugfx_char_h() + 10; }
static int device_h(void) { return 2 * ugfx_char_h() + 18; }
static int gap_h(void)    { return 9 + ugfx_char_h() + 6; }   // the rule, then "This computer"

// The caption rows: "This computer" over the devices (when places come
// first), "Removable" over the USB sticks, "Network" over the shares.
static int caps_before(const struct uui_places *p, int i) {
    int n = 0;
    if (i >= p->places && p->count > p->places && p->places) n++;
    if (i >= p->removable && p->removable < p->network && p->removable > 0) n++;
    if (i >= p->network && p->network < p->count && p->network > 0) n++;
    return n;
}

static int row_h(const struct uui_places *p, int i) {
    return p->row[i].device ? device_h() : place_h();
}

static int content_h(const struct uui_places *p);

static int row_y(const struct uui_places *p, int i) {
    int y = p->y + 4 - p->scroll;
    for (int j = 0; j < i; j++) y += row_h(p, j);
    // The same condition content_h() and the draw use: no places, no
    // rule and caption above the devices.
    return y + caps_before(p, i) * gap_h();
}

// Every row, the rule and the caption: what scrolls when a short window
// cannot show it all.
static int content_h(const struct uui_places *p) {
    int h = 8;
    for (int i = 0; i < p->count; i++) h += row_h(p, i);
    return h + caps_before(p, p->count) * gap_h();
}

static int max_scroll(const struct uui_places *p) {
    int m = content_h(p) - p->h;
    return m > 0 ? m : 0;
}

static int bar_w(const struct uui_places *p) { return max_scroll(p) ? uui_sbar_width() : 0; }

// The bar follows the strip and the scroll, filled in fresh before
// anything asks it: rows are added and the strip resized from outside.
static void sbar_fill(const struct uui_places *p, struct uui_sbar *b) {
    uui_sbar_place(b, p->x + p->w - uui_sbar_width(), p->y, p->h);
    uui_sbar_set(b, content_h(p), p->h, p->scroll);
    b->step = place_h();
}

static struct uui_sbar *sbar(struct uui_places *p) {
    sbar_fill(p, &p->sb);
    return &p->sb;
}

int uui_places_row_rect(const struct uui_places *p, int i, int *x, int *y, int *w, int *h) {
    if (i < 0 || i >= p->count) return 0;
    if (x) *x = p->x + 4;
    if (y) *y = row_y(p, i);
    if (w) *w = p->w - 8 - bar_w(p);
    if (h) *h = row_h(p, i);
    return 1;
}

static int row_at(const struct uui_places *p, int cx, int cy) {
    for (int i = 0; i < p->count; i++) {
        int x, y, w, h;
        uui_places_row_rect(p, i, &x, &y, &w, &h);
        if (uui_hit(x, y, w, h, cx, cy)) return i;
    }
    return -1;
}

// --- the API ------------------------------------------------------------

void uui_places_init(struct uui_places *p) {
    memset(p, 0, sizeof *p);
    p->selected = p->hot = p->armed = -1;
    uui_sbar_init(&p->sb);
}

// Rows [from, count) go, their paths with them.
static void drop_rows(struct uui_places *p, int from) {
    for (int i = from; i < p->count; i++) { free(p->row[i].path); p->row[i].path = 0; }
    if (p->count > from) p->count = from;
}

void uui_places_free(struct uui_places *p) {
    drop_rows(p, 0);
    free(p->taken);
    p->taken = 0;
    p->places = 0;
}

// A new row with its own copy of `path`, or NULL (logged) when the list
// is full or memory is out.
static struct uui_place *new_row(struct uui_places *p, const char *path) {
    if (p->count >= UUI_PLACES_MAX) return 0;
    char *copy = strdup(path);
    if (!copy) { ulogf("places: out of memory listing %s\n", path); return 0; }
    struct uui_place *r = &p->row[p->count++];
    memset(r, 0, sizeof *r);
    r->path = copy;
    return r;
}

void uui_places_add(struct uui_places *p, const char *label, const char *icon,
                    const char *path) {
    if (p->count != p->places) return;
    struct uui_place *r = new_row(p, path);
    if (!r) return;
    strlcpy(r->label, label, sizeof r->label);
    r->icon = icon;
    p->places = p->count;
}

void uui_places_add_pins(struct uui_places *p, int virtual_ok) {
    char *pins[UPINS_MAX];
    int n = upins_load(pins, UPINS_MAX);
    p->pinned = 0;
    for (int i = 0; i < n; i++) {
        char label[UPINS_LABEL], *path;
        const char *icon;
        int virt = upins_resolve(pins[i], &path, label, sizeof label, &icon);
        if (path && (!virt || virtual_ok)) {
            int before = p->count;
            uui_places_add(p, label, icon, path);
            if (p->count > before) p->pinned++;
        }
        free(path);
    }
    upins_free(pins, n);
}

void uui_places_refresh(struct uui_places *p) {
    char *keep = p->selected >= 0 ? strdup(p->row[p->selected].path) : 0;
    drop_rows(p, p->places);
    struct query_fsinfo fs;
    // Three passes over the mounts: the local disks, the removable ones
    // (USB sticks), then the shares, each then put in the order the
    // person dragged them into (upins_dev_order); a mount never ordered
    // keeps the kernel's, after.
    static char order[UPINS_DEV_MAX][64];
    int norder = upins_dev_order(order, UPINS_DEV_MAX);
    for (int pass = 0; pass < 3; pass++) {
        if (pass == 1) p->removable = p->count;
        if (pass == 2) p->network = p->count;
        int first = p->count;
        for (int i = 0; p->count < UUI_PLACES_MAX; i++) {
            int n = sys_query_record(QUERY_FSINFO, i, &fs, sizeof fs);
            if (n <= 0) break;
            if ((unsigned)n < sizeof fs || !(fs.flags & QUERY_FS_MOUNTED)) continue;
            int remote = (fs.flags & QUERY_FS_REMOTE) != 0;
            int removable = !remote && (fs.flags & QUERY_FS_REMOVABLE);
            // A pulled stick's mount is going: automountd unmounts it.
            if (removable && (fs.flags & QUERY_FS_GONE)) continue;
            if ((remote ? 2 : removable ? 1 : 0) != pass) continue;
            struct uui_place *r = new_row(p, fs.point);
            if (!r) continue;
            uvolinfo_name(fs.point, r->label, sizeof r->label);
            r->device = 1;
            r->persistent = (fs.flags & QUERY_FS_PERSISTENT) != 0;
            r->readonly = (fs.flags & QUERY_FS_RDONLY) != 0;
            r->image = (fs.flags & QUERY_FS_IMAGE) != 0;
            r->icon = r->image ? "drive-cd" : remote ? "drive-network" : removable ? "drive-usb"
                    : r->persistent ? "drive" : "drive-ram";
            r->removable = removable;
            strlcpy(r->dev, fs.device, sizeof r->dev);
            r->total = fs.total_bytes;
            r->used = fs.used_bytes;
            r->remote = remote;
            r->state = (int)fs.remote_state;
            r->session = remote && unetmount_is_session(fs.point);
            strlcpy(r->source, fs.source, sizeof r->source);
        }
        // Insertion sort, stable: a handful of rows.
        static int rank[UUI_PLACES_MAX];
        for (int i = first; i < p->count; i++) {
            int rk = UPINS_DEV_MAX + i;
            for (int k = 0; k < norder; k++) if (!strcmp(order[k], p->row[i].path)) { rk = k; break; }
            rank[i] = rk;
        }
        for (int i = first + 1; i < p->count; i++) {
            static struct uui_place tmp;
            tmp = p->row[i];
            int rk = rank[i], j = i - 1;
            while (j >= first && rank[j] > rk) { p->row[j + 1] = p->row[j]; rank[j + 1] = rank[j]; j--; }
            p->row[j + 1] = tmp;
            rank[j + 1] = rk;
        }
    }
    if (p->hot >= p->count) p->hot = -1;
    uui_places_select_path(p, keep ? keep : "");
    free(keep);
}

void uui_places_select_path(struct uui_places *p, const char *dir) {
    p->selected = -1;
    for (int i = 0; i < p->count; i++)
        if (!strcmp(p->row[i].path, dir)) { p->selected = i; return; }
}

char *uui_places_take(struct uui_places *p) {
    char *t = p->taken;
    p->taken = 0;
    return t;
}

// --- drawing ------------------------------------------------------------

static uint32_t bg_of(const struct uui_places *p) {
    if (p->well) return UTHEME_WHITE;
    uint32_t dflt = ugfx_blend(UTHEME_PANEL_BG, UTHEME_WHITE, 128);
    return p->bg ? UUI_COLOR(p->bg, dflt) : dflt;
}

// A DRIVE'S BAR IS COLOURED BY WHAT IT IS, so the three read apart at a
// glance -- and turns red when nearly full, Explorer's warning.
uint32_t uui_places_bar_colour(const struct uui_place *r) {
    if (r->image)       return utheme_action(UTHEME_ACT_ARRANGE);   // a disc is always full: no warning
    if (r->total && r->used * 10 >= r->total * 9) return utheme_action(UTHEME_ACT_DANGER);
    if (r->remote)      return utheme_action(UTHEME_ACT_MEDIA);     // a share: teal
    if (!r->persistent) return utheme_action(UTHEME_ACT_EDIT);      // RAM: violet
    if (r->readonly)    return utheme_action(UTHEME_ACT_ARRANGE);   // read-only: orange
    return utheme_action(UTHEME_ACT_CREATE);                        // a disk: green
}

void uui_places_short_note(const struct uui_place *r, char *out, int cap) {
    if (cap <= 0) return;
    out[0] = '\0';
    if (!r->device) return;
    if (r->remote && r->state != USERFS_ST_CONNECTED) {
        static const char *const word[] = { "", "not connected", "connecting", "",
                                            "sign in", "no answer", "failed", "stopped" };
        snprintf(out, (size_t)cap, "%s", r->state >= 0 && r->state < 8 ? word[r->state] : "");
        return;
    }
    if (r->image) { snprintf(out, (size_t)cap, "CD"); return; }
    if (r->remote && r->session) { snprintf(out, (size_t)cap, "this session"); return; }
    if (r->remote) {
        char free_s[16];
        human_size(free_s, sizeof free_s, r->total > r->used ? r->total - r->used : 0);
        snprintf(out, (size_t)cap, r->total ? "%s free" : "connected", free_s);
        return;
    }
    if (r->readonly) { snprintf(out, (size_t)cap, "read-only"); return; }
    if (!r->persistent) { snprintf(out, (size_t)cap, "not kept"); return; }
    char free_s[16];
    human_size(free_s, sizeof free_s, r->total > r->used ? r->total - r->used : 0);
    snprintf(out, (size_t)cap, "%s free", free_s);
}

// --- the places column, as a uui_tree ------------------------------------

void uui_places_tree_look(struct uui_tree *t) {
    t->bg = UTHEME_CHROME;
    t->sel_bg = UUI_ROLE(selection_bg);
    t->sel_style = UUI_SEL_ROUNDED;
    t->row_h = ugfx_char_h() + ugfx_px(16);
    t->icon_px = ugfx_char_h() + ugfx_px(2);
    t->meter_under = 1;
    t->bar_overlay = 1;
}

void uui_places_tree_node(const struct uui_place *r, struct uui_tree_node *nd,
                          char *note, int note_cap) {
    *nd = (struct uui_tree_node){ .label = r->label, .icon = r->icon };
    if (!r->device) return;
    uui_places_short_note(r, note, note_cap);
    nd->note = note[0] ? note : 0;
    nd->meter_on = r->total != 0 && !r->readonly;   // a bar where there is room to fill
    nd->meter_pm = r->total ? (int)((r->used > r->total ? r->total : r->used) * 1000 / r->total) : 0;
    nd->meter_color = uui_places_bar_colour(r);
}

int uui_places_system_drive(const struct uui_place *r) {
    if (!r->device || r->removable || r->image || r->remote) return 0;
    if (!strcmp(r->path, "/")) return 0;
    return !strcmp(r->path, "/dev") || !r->persistent;
}

static void op_draw(struct ugfx_surface *s, const void *w) {
    const struct uui_places *p = w;
    uint32_t bg = bg_of(p), fg = UTHEME_TEXT;
    uint32_t dim = uui_state_bg(fg, UUI_STATE_DISABLED);
    uui_well_draw(s, p->well, p->x, p->y, p->w, p->h);
    ugfx_fill_rect(s, p->x, p->y, p->w, p->h, bg);
    ugfx_set_clip_rect(s, p->x, p->y, p->w, p->h);
    int px = ugfx_char_h();

    for (int i = 0; i < p->count; i++) {
        const struct uui_place *r = &p->row[i];
        int x, y, rw, rh;
        uui_places_row_rect(p, i, &x, &y, &rw, &rh);
        int removable_head = i == p->removable && i < p->network && i != p->places;
        if ((i == p->places && i > 0) || (i == p->network && i > 0) || (removable_head && i > 0)) {
            // The rule and the caption over the devices, the sticks or the shares.
            int ry = y - gap_h();
            ugfx_fill_rect(s, x + 6, ry + 4, rw - 12, 1, UTHEME_SEPARATOR);
            const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
            ugfx_draw_string_clipped(s, x + 6, ry + 9, rw - 12,
                                     i == p->network ? "Network" : removable_head ? "Removable"
                                                                             : "This computer", dim, bg);
            ugfx_set_font(was);
        }
        uint32_t rbg = bg, rfg = fg;
        if (i == p->selected) rbg = UTHEME_SELECTION;
        else if (i == p->armed) rbg = uui_state_bg(bg, UUI_STATE_PRESSED);
        else if (i == p->hot) rbg = uui_row_hover_bg(bg);
        if (i == p->selected) rfg = UTHEME_SELECTION_TEXT;
        if (!uui_row_draw(s, x, y, rw, rh, bg, i == p->selected, i == p->hot && i != p->armed) && rbg != bg)
            ugfx_fill_rect(s, x, y, rw, rh, rbg);

        int line_y = y + (place_h() - px) / 2;
        const struct uimg *ico = r->icon ? icon_get(r->icon, px) : 0;
        if (ico) ugfx_blit_alpha(s, x + 8, line_y, ico->w, ico->h, ico->px, ico->w);
        int tx = x + 8 + px + 8;
        ugfx_draw_string_clipped(s, tx, line_y, x + rw - tx - 4, r->label, rfg, rbg);
        if (!r->device) continue;
        if (r->remote) {
            // Its state, or its free space once connected; no "read-only"
            // badge -- every share is, and the caption already says where.
            char note[32];
            uui_places_short_note(r, note, sizeof note);
            int bar_y = line_y + px + 4, bw = x + rw - tx - 10;
            if (bw > 4 && r->total && r->state == USERFS_ST_CONNECTED) {
                ugfx_fill_rect(s, tx, bar_y, bw, 4, ugfx_blend(rbg, UTHEME_BORDER, 90));
                uint64_t used = r->used > r->total ? r->total : r->used;
                ugfx_fill_rect(s, tx, bar_y, (int)((uint64_t)bw * used / r->total), 4,
                               uui_places_bar_colour(r));
            }
            ugfx_draw_string_clipped(s, tx, bar_y + 8, x + rw - tx - 4, note,
                                     i == p->selected ? rfg : dim, rbg);
            continue;
        }
        if (r->readonly) {
            // Beside the name, where it cannot be cut off with the sizes.
            int lw = ugfx_text_width(r->label), rw2 = ugfx_text_width("read-only");
            if (tx + lw + 8 + rw2 < x + rw - 4)
                ugfx_draw_string(s, x + rw - 4 - rw2, line_y, "read-only",
                                 i == p->selected ? rfg : dim, rbg);
        }

        // How full, as a bar and in words -- Explorer's This PC and
        // Dolphin's device rows both show both.
        int bar_y = line_y + px + 4, bar_w = x + rw - tx - 10;
        if (bar_w > 4 && r->total) {
            ugfx_fill_rect(s, tx, bar_y, bar_w, 4, ugfx_blend(rbg, UTHEME_BORDER, 90));
            uint64_t used = r->used > r->total ? r->total : r->used;
            int fill = (int)((uint64_t)bar_w * used / r->total);
            if (fill < 1 && used) fill = 1;
            ugfx_fill_rect(s, tx, bar_y, fill, 4, uui_places_bar_colour(r));
        }
        char free_s[16], total_s[16], line[64];
        human_size(free_s, sizeof free_s, r->total > r->used ? r->total - r->used : 0);
        human_size(total_s, sizeof total_s, r->total);
        if (!r->persistent)
            snprintf(line, sizeof line, "%s free, not kept", free_s);
        else
            snprintf(line, sizeof line, "%s free of %s", free_s, total_s);
        ugfx_draw_string_clipped(s, tx, bar_y + 8, x + rw - tx - 4, line,
                                  i == p->selected ? rfg : dim, rbg);
    }
    ugfx_clear_clip_rect(s);
    struct uui_sbar sb = p->sb;
    sbar_fill(p, &sb);
    uui_sbar_draw(&sb, s, bg, UTHEME_TEXT);
    if (p->focused && p->selected >= 0) {
        int x, y, rw, rh;
        uui_places_row_rect(p, p->selected, &x, &y, &rw, &rh);
        uui_row_ring(s, x, y, rw, rh);
    }
}

// --- input ----------------------------------------------------------------

static void take_row(struct uui_places *p, int i) {
    char *t = strdup(p->row[i].path);
    if (!t) { ulogf("places: out of memory taking %s\n", p->row[i].path); return; }
    free(p->taken);
    p->taken = t;
}

static void set_scroll(struct uui_places *p, int px) {
    if (px > max_scroll(p)) px = max_scroll(p);
    p->scroll = px < 0 ? 0 : px;
}

static int op_press(void *w, int cx, int cy, unsigned mods) {
    (void)mods;
    struct uui_places *p = w;
    int r = uui_sbar_press(sbar(p), cx, cy);
    if (r & UUI_SBAR_MOVED) p->scroll = p->sb.top;
    if (r & UUI_SBAR_TOOK) { p->armed = -1; return 1; }
    p->armed = row_at(p, cx, cy);
    return p->armed >= 0;
}

static int op_release(void *w, int cx, int cy) {
    struct uui_places *p = w;
    int i = p->armed;
    p->armed = -1;
    if (uui_sbar_release(&p->sb)) return 1;
    if (i >= 0 && row_at(p, cx, cy) == i) take_row(p, i);
    return 1;
}

static int op_motion(void *w, int cx, int cy, unsigned buttons) {
    struct uui_places *p = w;
    int r = uui_sbar_motion(sbar(p), cx, cy, buttons);
    if (r & UUI_SBAR_MOVED) p->scroll = p->sb.top;
    if (r & UUI_SBAR_TOOK) {
        if (p->hot != -1) { p->hot = -1; r |= UUI_SBAR_REDRAW; }
        return (r & (UUI_SBAR_MOVED | UUI_SBAR_REDRAW)) != 0;
    }
    int i = row_at(p, cx, cy);
    if (i == p->hot) return 0;
    p->hot = i;
    return 1;
}

// Up and Down go to the next place, as arrowing through any sidebar does.
static int op_key(void *w, int key, unsigned mods) {
    (void)mods;
    struct uui_places *p = w;
    if (!p->count) return 0;
    int i = p->selected;
    if (key == KEY_ARROW_DOWN) i = i < 0 ? 0 : (i + 1 < p->count ? i + 1 : i);
    else if (key == KEY_ARROW_UP) i = i <= 0 ? 0 : i - 1;
    else if ((key == '\n' || key == '\r') && i >= 0) { take_row(p, i); return 1; }
    else return 0;
    if (i == p->selected) return 1;
    p->selected = i;
    take_row(p, i);
    return 1;
}

static int op_wheel(void *w, int notches) {
    struct uui_places *p = w;
    int was = p->scroll;
    set_scroll(p, p->scroll - notches * place_h() * 2);
    return p->scroll != was;
}

static int op_accepts_focus(const void *w) { return ((const struct uui_places *)w)->count > 0; }
static void op_set_focused(void *w, int on) { ((struct uui_places *)w)->focused = on; }

static void op_natural(const void *w, int *out_w, int *out_h) {
    const struct uui_places *p = w;
    if (out_w) *out_w = ugfx_char_advance('n') * 20;
    if (out_h) *out_h = content_h(p) + 2 * uui_well();
}

static void op_geometry(void *w, int x, int y, int width, int height) {
    struct uui_places *p = w;
    uui_well_take(&p->well, &x, &y, &width, &height);
    p->x = x; p->y = y; p->w = width; p->h = height;
    if (p->scroll > max_scroll(p)) p->scroll = max_scroll(p);
}

static void op_bounds(const void *w, int *x, int *y, int *bw, int *bh) {
    const struct uui_places *p = w;
    if (x) *x = p->x - p->well;
    if (y) *y = p->y - p->well;
    if (bw) *bw = p->w + 2 * p->well;
    if (bh) *bh = p->h + 2 * p->well;
}

static int op_hit(const void *w, int cx, int cy) {
    const struct uui_places *p = w;
    return uui_hit(p->x, p->y, p->w, p->h, cx, cy);
}

static void op_describe(const void *w, const struct uui_describe *d) {
    const struct uui_places *p = w;
    for (int i = 0; i < p->count; i++) {
        int x, y, rw, rh;
        uui_places_row_rect(p, i, &x, &y, &rw, &rh);
        uui_describe_rect_i(d, "row", i, x, y, rw, rh);
    }
    uui_describe_int(d, "selected", p->selected);
}

const struct uui_widget_ops uui_places_ops = {
    .natural_size  = op_natural,
    .set_geometry  = op_geometry,
    .bounds        = op_bounds,
    .draw          = op_draw,
    .hit           = op_hit,
    .press         = op_press,
    .motion        = op_motion,
    .release       = op_release,
    .wheel         = op_wheel,
    .key           = op_key,
    .accepts_focus = op_accepts_focus,
    .set_focused   = op_set_focused,
    .describe      = op_describe,
};
