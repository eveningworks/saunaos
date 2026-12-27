// See uui_fileinfo.h.
#include "ui/uui_fileinfo.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "ui/utheme.h"
#include "ui/uui_widget.h"
#include "ui/uui_primitives.h"
#include "ui/uui_stackbar.h"
#include "base/udate.h"
#include "base/human.h"
#include "media/icon_cache.h"
#include "ui/utextflow.h"
#include "userfs_abi.h"
#include "win_proto.h"

#define INK 0xFFFFFFu                        // on the band, whatever the theme

static int margin(const struct uui_fileinfo *w) { return ugfx_px(w->compact ? 10 : 14); }
static int gap(void)   { return ugfx_px(12); }
static int inset(const struct uui_fileinfo *w) { return ugfx_px(w->compact ? 10 : 14); }   // in a card
static int lh(void)    { return ugfx_char_h() + utheme_gap(); }
static int wrap_h(void) { return ugfx_char_h() + ugfx_px(2); }     // the lines of one value
int uui_fileinfo_row_h(const struct uui_fileinfo *w) {
    return w->compact ? ugfx_char_h() + ugfx_px(10) : utheme_control_h() + ugfx_px(8);
}
static int head_h(const struct uui_fileinfo *w) { return uui_fileinfo_row_h(w) + ugfx_px(6); }
static int share_h(const struct uui_fileinfo *w) { return uui_fileinfo_row_h(w) - ugfx_px(6); }
uint32_t uui_fileinfo_line(void) { return ugfx_blend(UTHEME_CARD, UTHEME_SEPARATOR, 130); }
// The share bar's room: the bar is as high as the text asks, and stands clear of the first row.
static int bar_h(void) {
    struct uui_stackbar b;
    int bw, bh;
    uui_stackbar_init(&b, 0);
    uui_stackbar_natural_size(&b, &bw, &bh);
    return bh;
}
static int bar_room(void) { return bar_h() + ugfx_px(8); }
// White text has to read on it: a light picture's colour is taken down until it does.
static uint32_t band_ink_safe(uint32_t c) {
    while (ugfx_luminance(c) > 96) c = ugfx_blend(c, 0x000000u, 40);
    return c;
}
static uint32_t dim(void) { return uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED); }

// --- building the cards from the facts ---------------------------------------

static struct uui_fi_card *find(struct uui_fileinfo *w, const char *title) {
    for (int i = 0; i < w->ncard; i++)
        if (w->card[i].kind == UUI_FI_FOLD && !strcmp(w->card[i].title, title)) return &w->card[i];
    return 0;
}

static struct uui_fi_card *add(struct uui_fileinfo *w, int kind) {
    if (w->ncard >= UUI_FI_CARDS) return 0;
    struct uui_fi_card *c = &w->card[w->ncard++];
    memset(c, 0, sizeof *c);
    c->kind = kind;
    return c;
}

static void row(struct uui_fi_card *c, const char *k, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void row(struct uui_fi_card *c, const char *k, const char *fmt, ...) {
    if (c->nrows >= UUI_FI_ROWS) return;
    strlcpy(c->key[c->nrows], k, sizeof c->key[0]);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(c->val[c->nrows], UUI_FI_VALUE, fmt, ap);
    va_end(ap);
    c->nrows++;
}

// The opening app's facts (ufileinfo.h's `details`), a row a line.
static void details_rows(struct uui_fi_card *c, const char *text) {
    for (const char *l = text; l && *l;) {
        const char *nl = strchr(l, '\n'), *tab = strchr(l, '\t');
        const char *end = nl ? nl : l + strlen(l);
        if (tab && tab < end) {
            char key[48];
            int kn = (int)(tab - l) < (int)sizeof key - 1 ? (int)(tab - l) : (int)sizeof key - 1;
            memcpy(key, l, (size_t)kn);
            key[kn] = 0;
            row(c, key, "%.*s", (int)(end - tab - 1), tab + 1);
        }
        l = nl ? nl + 1 : 0;
    }
}

static void when_row(struct uui_fi_card *c, const char *k, const struct rtc_time *t, int compact) {
    char b[64];
    udate_format(b, sizeof b, t, UDATE_DATE | UDATE_TIME | (compact ? 0 : UDATE_LONG));
    row(c, k, "%s", b);
}

// What it is, how big, and its one telling measure.
static void summary(struct uui_fileinfo *w) {
    const struct ufileinfo *fi = w->fi;
    char h[16], *s = w->subtitle;
    size_t cap = sizeof w->subtitle;
    human_size(h, sizeof h, fi->st.is_dir ? fi->bytes : fi->st.size);
    if (!fi->ok) snprintf(s, cap, "%s, cannot be read", fi->type);
    else if (fi->st.is_dir && w->compact) snprintf(s, cap, fi->files ? "Folder, %d items" : "Folder", fi->files);
    else if (fi->st.is_dir)
        snprintf(s, cap, "Folder \xc2\xb7 %d file%s, %d folder%s \xc2\xb7 %s%s", fi->files, fi->files == 1 ? "" : "s", fi->dirs,
                 fi->dirs == 1 ? "" : "s", h, fi->walking ? ", counting..." : "");
    else if (w->compact && !(fi->img_w || fi->vid_w)) snprintf(s, cap, "%s", fi->type);   // narrow: the size has a row
    else if (w->compact)
        snprintf(s, cap, "%s \xc2\xb7 %d x %d", fi->type, fi->img_w ? fi->img_w : fi->vid_w, fi->img_w ? fi->img_h : fi->vid_h);
    else if (fi->img_w) snprintf(s, cap, "%s \xc2\xb7 %d x %d \xc2\xb7 %s", fi->type, fi->img_w, fi->img_h, h);
    else if (fi->vid_w)
        snprintf(s, cap, "%s \xc2\xb7 %d x %d \xc2\xb7 %u:%02u \xc2\xb7 %s", fi->type, fi->vid_w, fi->vid_h, fi->length_ms / 60000,
                 (fi->length_ms / 1000) % 60, h);
    else if (fi->has_tags && fi->artist[0]) snprintf(s, cap, "%s \xc2\xb7 %s \xc2\xb7 %s", fi->type, fi->artist, h);
    else snprintf(s, cap, "%s \xc2\xb7 %s", fi->type, h);
}

// What the type has to say beyond the summary.
static void media_rows(struct uui_fi_card *c, const struct ufileinfo *fi, int compact) {
    if (fi->img_w && !compact) {
        row(c, "Picture", "%d x %d%s%s", fi->img_w, fi->img_h, fi->img_detail[0] ? ", " : "", fi->img_detail);
    } else if (fi->vid_w) {
        char fps[24] = "";
        if (fi->vid_fps100)
            snprintf(fps, sizeof fps, fi->vid_fps100 % 100 ? ", %u.%02u fps" : ", %u fps", fi->vid_fps100 / 100, fi->vid_fps100 % 100);
        if (compact && fi->length_ms) row(c, "Length", "%u:%02u", fi->length_ms / 60000, (fi->length_ms / 1000) % 60);
        row(c, "Video", "%s%s", fi->vid_detail, compact ? "" : fps);
        row(c, "Sound", "%s", fi->vid_audio[0] ? fi->vid_audio : "none");
    } else if (fi->disc) {
        row(c, "Label", "%s", fi->disc_label[0] ? fi->disc_label : "none");
        if (fi->disc_point[0] || !compact) row(c, "Mounted", "%s", fi->disc_point[0] ? fi->disc_point : "no");
    } else if (fi->has_tags) {
        if (fi->title[0]) row(c, "Title", "%s", fi->title);
        if (fi->artist[0]) row(c, "Artist", "%s", fi->artist);
        if (fi->album[0]) row(c, "Album", "%s", fi->album);
        if (fi->length_ms) row(c, "Length", "%u:%02u", fi->length_ms / 60000, (fi->length_ms / 1000) % 60);
    }
}

void uui_fileinfo_set(struct uui_fileinfo *w, const struct ufileinfo *fi) {
    static struct uui_fi_card old[UUI_FI_CARDS];
    int nold = w->ncard;
    memcpy(old, w->card, sizeof old);
    w->fi = fi;
    w->vi = 0;
    w->name = fi->name;
    w->icon = fi->icon;
    w->dot = 0;
    w->ncard = 0;
    summary(w);

    struct uui_fi_card *f = add(w, UUI_FI_FACTS);
    if (nold && old[0].kind == UUI_FI_FACTS) { f->slot_id = old[0].slot_id; f->slot_label = old[0].slot_label; }
    if (!w->compact) row(f, "Where", "%s", fi->dir[0] ? fi->dir : "/");
    w->nshare = w->nfolders = 0;
    if (fi->ok) {
        if (!fi->st.is_dir) {
            char size[48];
            if (w->compact) human_size(size, sizeof size, fi->st.size);
            else ufileinfo_size_text(fi, size, sizeof size);
            row(f, "Size", "%s", size);
        }
        details_rows(f, fi->details);
        media_rows(f, fi, w->compact);
        if (!w->compact) when_row(f, "Created", &fi->st.created, 0);
        when_row(f, "Modified", &fi->st.modified, w->compact);
        if (fi->st.is_dir && fi->vol_total) {
            char fr[16], tot[16];
            human_size(fr, sizeof fr, fi->vol_total - fi->vol_used);
            human_size(tot, sizeof tot, fi->vol_total);
            if (w->compact) row(f, "Free", "%s of %s", fr, tot);
            else row(f, "Disk", "%s free of %s", fr, tot);
        }
        if (fi->st.is_dir && !w->compact) {
            w->nshare = ufileinfo_shares(fi, w->share, UUI_FI_SHARES, &w->rest, &w->nfolders);
            if (w->nshare) add(w, UUI_FI_SPACE);
        }
    }
    if (w->compact) row(f, "Where", "%s", fi->dir[0] ? fi->dir : "/");
    for (int i = 0; i < nold; i++)
        if (old[i].kind == UUI_FI_FOLD && w->ncard < UUI_FI_CARDS) w->card[w->ncard++] = old[i];
}

static uint32_t state_colour(int state) {
    int act = state == USERFS_ST_CONNECTED ? UTHEME_ACT_CREATE
            : state == USERFS_ST_CONNECTING || state == USERFS_ST_NEED_LOGIN ? UTHEME_ACT_ARRANGE : UTHEME_ACT_DANGER;
    return ugfx_blend(state == USERFS_ST_IDLE ? UTHEME_SEPARATOR : utheme_action(act), INK, 70);   // lighter: on the band
}

void uui_fileinfo_set_volume(struct uui_fileinfo *w, const struct uvolinfo *vi, const struct ufileinfo *walk) {
    w->fi = walk;
    w->vi = vi;
    w->preview = 0;
    w->name = vi->label;
    w->icon = vi->image ? "drive-cd" : vi->remote ? "drive-network" : vi->persistent ? "drive" : "drive-ram";
    w->dot = vi->remote ? state_colour(vi->state) : 0;
    uvolinfo_kind_text(vi, w->compact, w->subtitle, sizeof w->subtitle);
    w->ncard = w->nshare = w->nfolders = 0;
    if (vi->total && !vi->image) {
        add(w, UUI_FI_SPACE);
        if (walk && !w->compact) {
            w->nshare = ufileinfo_shares(walk, w->share, UUI_FI_SHARES, 0, &w->nfolders);
            // What the filesystem says is used, not the files' lengths: its own needs, and what could not
            // be read, are in the rest.
            unsigned long long sum = 0;
            for (int i = 0; i < w->nshare; i++) sum += w->share[i].bytes;
            w->rest = vi->used > sum ? vi->used - sum : 0;
        }
    }
    struct uui_fi_card *f = add(w, UUI_FI_FACTS);
    struct uvolinfo_row r[UVOL_ROWS];
    int n = uvolinfo_rows(vi, r, UVOL_ROWS);
    for (int i = 0; i < n; i++) row(f, r[i].key, "%s", r[i].value);
}

void uui_fileinfo_slot_row(struct uui_fileinfo *w, const char *label, int id) {
    if (!w->ncard) return;
    w->card[0].slot_label = label;
    w->card[0].slot_id = id;
}

int uui_fileinfo_slot(struct uui_fileinfo *w, const char *title, const char *icon, int id, int h) {
    struct uui_fi_card *c = find(w, title);
    if (!c) {
        c = add(w, UUI_FI_FOLD);
        if (!c) return -1;
        strlcpy(c->title, title, sizeof c->title);
    }
    c->icon = icon;
    c->slot_id = id;
    c->slot_h = h;
    return 0;
}

void uui_fileinfo_note(struct uui_fileinfo *w, const char *title, const char *note) {
    struct uui_fi_card *c = find(w, title);
    if (c) strlcpy(c->note, note, sizeof c->note);
}

int uui_fileinfo_take_toggle(struct uui_fileinfo *w) { int t = w->toggled; w->toggled = 0; return t; }
int uui_fileinfo_take_rename(struct uui_fileinfo *w) { int t = w->renamed; w->renamed = 0; return t; }
int uui_fileinfo_take_share(struct uui_fileinfo *w) { int t = w->picked - 1; w->picked = 0; return t; }

// --- the band ----------------------------------------------------------------

// The picture's place: beside the name, or over it in a side pane.
static void pic_box(const struct uui_fileinfo *w, int width, int *bw, int *bh) {
    if (!w->compact) { *bw = ugfx_px(140); *bh = ugfx_px(105); return; }
    *bw = width - 2 * margin(w);
    *bh = *bw * 3 / 5;
    if (*bh > ugfx_char_h() * 11) *bh = ugfx_char_h() * 11;
}

// A picture has its place before its thumbnail arrives, so the window's first size already holds it.
static int pictured(const struct uui_fileinfo *w) {
    return w->preview || (w->fi && (w->fi->img_w || w->fi->vid_w));
}
static int over(const struct uui_fileinfo *w) { return w->compact && pictured(w); }
static int icon_px(const struct uui_fileinfo *w) { return ugfx_px(w->compact ? 40 : 64); }

int uui_fileinfo_preview_px(const struct uui_fileinfo *w, int width) {
    int aw, ah;
    pic_box(w, width, &aw, &ah);
    const struct ufileinfo *fi = w->fi;
    // A picture's own shape, or a video's frame's.
    int pw = fi ? (fi->img_w ? fi->img_w : fi->vid_w) : 0, ph = fi ? (fi->img_w ? fi->img_h : fi->vid_h) : 0;
    if (!pw || !ph) return ah;
    int long_edge = pw > ph ? pw : ph;
    int by_w = (int)((long long)aw * long_edge / pw), by_h = (int)((long long)ah * long_edge / ph);
    int px = by_w < by_h ? by_w : by_h;
    return px < 1 ? 1 : px;
}

static const struct ugfx_font *name_font(const struct uui_fileinfo *w) {
    return w->compact ? ugfx_font_session(UGFX_FONT_BOLD) : ugfx_font_title();
}
static int name_h(const struct uui_fileinfo *w) {
    const struct ugfx_font *was = ugfx_set_font(name_font(w));
    int h = ugfx_char_h();
    ugfx_set_font(was);
    return h;
}

static int band_h(const struct uui_fileinfo *w, int width) {
    int bw, bh, text = name_h(w) + ugfx_px(5) + ugfx_char_h(), m = ugfx_px(w->compact ? 12 : 16);
    pic_box(w, width, &bw, &bh);
    if (over(w)) return m + bh + ugfx_px(10) + text + m;
    if (w->compact) return 2 * m + (icon_px(w) > text ? icon_px(w) : text);
    return 2 * m + bh;                           // one height, picture or icon
}

// The two lines' left and top, and the room to their right.
static void text_at(const struct uui_fileinfo *w, int *x, int *y, int *room) {
    int bw, bh, m = margin(w), Y = w->y - w->scroll, text = name_h(w) + ugfx_px(5) + ugfx_char_h();
    pic_box(w, w->w, &bw, &bh);
    if (over(w)) {
        *x = w->x + m;
        *y = Y + ugfx_px(12) + bh + ugfx_px(10);
    } else {
        int lead = w->compact ? icon_px(w) + ugfx_px(12) : pictured(w) ? bw + ugfx_px(20) : icon_px(w) + ugfx_px(26);
        *x = w->x + m + lead + (w->compact ? 0 : ugfx_px(6));
        *y = Y + (band_h(w, w->w) - text) / 2;
    }
    *room = w->x + w->w - m - *x;
}

static int pencil(void) { return ugfx_px(17); }
int uui_fileinfo_name_rect(const struct uui_fileinfo *w, int *x, int *y, int *ww, int *hh) {
    text_at(w, x, y, ww);
    *hh = name_h(w);
    return *y >= w->y && *y + *hh <= w->y + w->h;
}

// The name as drawn: its width, elided to leave the pencil room.
static int name_w(const struct uui_fileinfo *w, int room) {
    const struct ugfx_font *was = ugfx_set_font(name_font(w));
    int nw = ugfx_text_width(w->name ? w->name : "");
    ugfx_set_font(was);
    if (w->renames) room -= pencil() + ugfx_px(10);
    return nw < room ? nw : room;
}

static void draw_picture(struct ugfx_surface *s, const struct uui_fileinfo *w, int bx, int by, int bw, int bh) {
    const struct uimg *im = w->preview;
    if (!im) return;
    int iw = im->w < bw ? im->w : bw, ih = im->h < bh ? im->h : bh, r = ugfx_px(6);
    int ix = bx + (bw - iw) / 2, iy = by + (bh - ih) / 2;
    uui_soft_shadow(s, ix, iy, iw, ih, r, 3, ugfx_px(3), 24, 24);
    if (im->has_alpha) ugfx_blit_alpha(s, ix, iy, iw, ih, im->px, im->w);
    else uui_blit_round_rect(s, ix, iy, iw, ih, r, im->px, im->w);
    if (!w->fi || !w->fi->vid_w) return;
    // A video's still says so: a play mark on a disc.
    int d = (iw < ih ? iw : ih) / 6, cx = ix + iw / 2, cy = iy + ih / 2;
    uui_fill_round_rect(s, cx - d, cy - d, d * 2, d * 2, UUI_CAPSULE, ugfx_rgb(250, 250, 252));
    int xs[3] = { cx - d / 3, cx - d / 3, cx + d / 2 }, ys[3] = { cy - d / 2, cy + d / 2, cy };
    ugfx_fill_polygon(s, xs, ys, 3, ugfx_rgb(28, 28, 34));
}

enum { PART_NAME = 100, PART_SHARE = 200 };  // else a card's index: its heading

static void draw_band(struct ugfx_surface *s, const struct uui_fileinfo *w) {
    int Y = w->y - w->scroll, bh, bw, m = margin(w), hh = band_h(w, w->w);
    uint32_t a = ugfx_rgb(0x56, 0x60, 0x76), b = ugfx_rgb(0x33, 0x3B, 0x4E);
    if (w->preview) {
        struct uui_fileinfo *mw = (struct uui_fileinfo *)w;   // the cached colours only
        if (mw->amb_for != w->preview) { uambient_from(&mw->amb, w->preview); mw->amb_for = w->preview; }
        a = band_ink_safe(w->amb.centre);
        b = band_ink_safe(w->amb.edge);
    }
    uui_band_fill(s, w->x, Y, w->w, hh, a, b);
    pic_box(w, w->w, &bw, &bh);
    if (pictured(w)) {
        draw_picture(s, w, w->x + m, over(w) ? Y + ugfx_px(12) : Y + (hh - bh) / 2, bw, bh);
    } else {
        int ic = icon_px(w), lead = w->compact ? 0 : ugfx_px(13);
        const struct uimg *icon = icon_get(w->icon ? w->icon : "file", ic);
        if (icon) ugfx_blit_alpha(s, w->x + m + lead, Y + (hh - icon->h) / 2, icon->w, icon->h, icon->px, icon->w);
    }
    int x, y, room, nh = name_h(w);
    text_at(w, &x, &y, &room);
    int nw = name_w(w, room);
    if (!w->naming) {
        const struct ugfx_font *was = ugfx_set_font(name_font(w));
        ugfx_draw_string_elided(s, x, y, nw, w->name ? w->name : "", INK, UGFX_TRANSPARENT);
        ugfx_set_font(was);
        const struct uimg *p = w->renames ? icon_get("tb-rename", pencil()) : 0;
        if (p) ugfx_blit_tinted(s, x + nw + ugfx_px(10), y + (nh - p->h) / 2, p->w, p->h, p->px, p->w,
                                ugfx_blend(a, INK, w->hot == PART_NAME ? 255 : 170));
    }
    if (w->dot) {
        int d = ugfx_px(9);
        uui_fill_round_rect(s, x, y + nh + ugfx_px(5) + (ugfx_char_h() - d) / 2, d, d, UUI_CAPSULE, w->dot);
        x += d + ugfx_px(8);
        room -= d + ugfx_px(8);
    }
    ugfx_draw_string_elided(s, x, y + nh + ugfx_px(5), room, w->subtitle, ugfx_blend(a, INK, 205), UGFX_TRANSPARENT);
}

// --- geometry ----------------------------------------------------------------

// The facts' label column: the widest key and a gap, so a narrow pane gives the values the room a fixed one cut.
static int key_w(const struct uui_fileinfo *w, const struct uui_fi_card *c, int width) {
    int kw = c->slot_id && c->slot_label && !w->compact ? ugfx_text_width(c->slot_label) : 0;
    for (int r = 0; r < c->nrows; r++) {
        int k = ugfx_text_width(c->key[r]);
        if (k > kw) kw = k;
    }
    kw += ugfx_px(w->compact ? 12 : 26);
    int most = (width - 2 * margin(w)) / 2;
    return kw < most ? kw : most;
}

static int value_w(const struct uui_fileinfo *w, const struct uui_fi_card *c, int width) {
    int vw = width - 2 * margin(w) - 2 * inset(w) - key_w(w, c, width);
    return vw > 0 ? vw : 1;
}

// A VOLUME'S VALUE WRAPS: an address or a server's reason ("No answer from nas") says nothing cut short.
static int fact_h(const struct uui_fileinfo *w, const struct uui_fi_card *c, int r, int width) {
    int n = w->vi ? utextflow_measure(c->val[r], (int)strlen(c->val[r]), value_w(w, c, width), 0) : 1;
    return uui_fileinfo_row_h(w) + (n > 1 ? n - 1 : 0) * wrap_h();
}

// The rows under the bar: a folder each and one for the rest; a volume whose folders were not counted has none.
static int space_rows(const struct uui_fileinfo *w) { return w->nshare ? w->nshare + 1 : 0; }

static int card_h(const struct uui_fileinfo *w, const struct uui_fi_card *c, int width) {
    if (c->kind == UUI_FI_FACTS) {
        int h = (c->slot_id && !w->compact ? uui_fileinfo_row_h(w) : 0) + 2;
        for (int r = 0; r < c->nrows; r++) h += fact_h(w, c, r, width);
        return h;
    }
    if (c->kind == UUI_FI_SPACE)
        return head_h(w) + bar_room() + (space_rows(w) ? space_rows(w) * share_h(w) : ugfx_px(6)) + 2;
    return head_h(w) + (c->open ? c->slot_h : 0) + 2;
}

int uui_fileinfo_height(const struct uui_fileinfo *w, int width) {
    int h = band_h(w, width) + margin(w);
    for (int i = 0; i < w->ncard; i++) h += card_h(w, &w->card[i], width) + (i + 1 < w->ncard ? gap() : margin(w));
    return h;
}

static int card_y(const struct uui_fileinfo *w, int i) {
    int y = w->y - w->scroll + band_h(w, w->w) + margin(w);
    for (int k = 0; k < i; k++) y += card_h(w, &w->card[k], w->w) + gap();
    return y;
}

static int seen(const struct uui_fileinfo *w, int y, int h) { return y < w->y + w->h && y + h > w->y; }

int uui_fileinfo_slot_rect(const struct uui_fileinfo *w, int id, int *x, int *y, int *ww, int *hh) {
    for (int i = 0; i < w->ncard; i++) {
        const struct uui_fi_card *c = &w->card[i];
        if (c->slot_id != id || w->compact) continue;
        int facts = c->kind == UUI_FI_FACTS, lead = facts ? key_w(w, c, w->w) : 0;
        if (!facts && !c->open) return 0;
        *x = w->x + margin(w) + inset(w) + lead;
        *y = card_y(w, i) + 1 + (facts ? 0 : head_h(w));
        *ww = w->w - 2 * margin(w) - 2 * inset(w) - lead;
        *hh = facts ? uui_fileinfo_row_h(w) : c->slot_h;
        // Any part in view counts: the app hides each control that is not.
        return seen(w, *y, *hh);
    }
    return 0;
}

int uui_fileinfo_header_rect(const struct uui_fileinfo *w, const char *title, int *x, int *y, int *ww, int *hh) {
    for (int i = 0; i < w->ncard; i++)
        if (w->card[i].kind == UUI_FI_FOLD && !strcmp(w->card[i].title, title)) {
            *x = w->x + margin(w); *y = card_y(w, i); *ww = w->w - 2 * margin(w); *hh = head_h(w);
            return *y >= w->y && *y + *hh <= w->y + w->h;
        }
    return 0;
}

int uui_fileinfo_share_rect(const struct uui_fileinfo *w, int k, int *x, int *y, int *ww, int *hh) {
    for (int i = 0; k >= 0 && k < w->nshare && i < w->ncard; i++)
        if (w->card[i].kind == UUI_FI_SPACE) {
            *x = w->x + margin(w) + 1; *ww = w->w - 2 * margin(w) - 2; *hh = share_h(w);
            *y = card_y(w, i) + 1 + head_h(w) + bar_room() + k * *hh;
            return *y >= w->y && *y + *hh <= w->y + w->h;
        }
    return 0;
}

int uui_fileinfo_bar_rect(const struct uui_fileinfo *w, int *x, int *y, int *ww, int *hh) {
    for (int i = 0; i < w->ncard; i++)
        if (w->card[i].kind == UUI_FI_SPACE) {
            *x = w->x + margin(w) + inset(w); *ww = w->w - 2 * margin(w) - 2 * inset(w); *hh = bar_h();
            *y = card_y(w, i) + 1 + head_h(w);
            return *y >= w->y && *y + *hh <= w->y + w->h;
        }
    return 0;
}

void uui_fileinfo_natural_size(const struct uui_fileinfo *w, int *out_w, int *out_h) {
    int per = ugfx_char_advance('n'), width = (per > 0 ? per : 8) * 44;
    if (out_w) *out_w = width;
    if (out_h) *out_h = uui_fileinfo_height(w, width);
}

// The scroll in range, and the bar told of it.
static void clamp(struct uui_fileinfo *w) {
    int total = uui_fileinfo_height(w, w->w), most = total - w->h;
    if (w->scroll > most) w->scroll = most;
    if (w->scroll < 0) w->scroll = 0;
    uui_sbar_place(&w->bar, w->x + w->w - uui_sbar_width(), w->y, w->h);
    w->bar.step = 3 * lh();
    uui_sbar_set(&w->bar, total, w->h, w->scroll);
}

void uui_fileinfo_set_geometry(struct uui_fileinfo *w, int x, int y, int width, int height) {
    w->x = x; w->y = y; w->w = width; w->h = height;
    clamp(w);
}

// --- drawing the cards ---------------------------------------------------------

static void bold(struct ugfx_surface *s, int x, int y, int w, const char *t, uint32_t fg, uint32_t bg) {
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    ugfx_draw_string_elided(s, x, y, w, t, fg, bg);
    ugfx_set_font(was);
}
static int bold_w(const char *t) {
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    int n = ugfx_text_width(t);
    ugfx_set_font(was);
    return n;
}

// A value too long keeps its END for a path ("...share/wallpapers": the
// end says where), its start otherwise.
static void value(struct ugfx_surface *s, int x, int y, int vw, const char *k, const char *v, uint32_t bg) {
    char buf[UUI_FI_VALUE + 4];
    if (!strcmp(k, "Where") && ugfx_text_width(v) > vw) {
        const char *t = v;
        while (*t && ugfx_text_width(t) + ugfx_text_width("...") > vw) t += ugfx_text_next(t, 0);
        snprintf(buf, sizeof buf, "...%s", t);
        v = buf;
    }
    ugfx_draw_string_elided(s, x, y, vw, v, UTHEME_TEXT, bg);
}

static void draw_facts(struct ugfx_surface *s, const struct uui_fileinfo *w, const struct uui_fi_card *c, int x, int y, int cw) {
    int rh = uui_fileinfo_row_h(w), in = inset(w), kw = key_w(w, c, w->w), mid = (rh - ugfx_char_h()) / 2, top = y;
    if (c->slot_id && !w->compact) {
        ugfx_draw_string_clipped(s, x + in, y + mid, kw - ugfx_px(6), c->slot_label, dim(), UTHEME_CARD);
        y += rh;
    }
    for (int r = 0; r < c->nrows; y += fact_h(w, c, r, w->w), r++) {
        const char *v = c->val[r];
        int vx = x + in + kw, vw = value_w(w, c, w->w), len = (int)strlen(v);
        if (y > top) ugfx_fill_rect(s, x + 1, y, cw - 2, 1, uui_fileinfo_line());
        ugfx_draw_string_clipped(s, x + in, y + mid, kw - ugfx_px(6), c->key[r], dim(), UTHEME_CARD);
        if (!w->vi) { value(s, vx, y + mid, vw, c->key[r], v, UTHEME_CARD); continue; }
        struct utextflow_line fl = { 0 };
        for (int ty = y + mid; !fl.last; ty += wrap_h()) {
            char part[UUI_FI_VALUE];
            utextflow_line(v, len, fl.next, vw, &fl);
            snprintf(part, sizeof part, "%.*s", fl.end - fl.start, v + fl.start);
            ugfx_draw_string_clipped(s, vx, ty, vw, part, UTHEME_TEXT, UTHEME_CARD);
        }
    }
}

static uint32_t share_colour(int i) {
    static const int ROLE[UUI_FI_SHARES] = { 0, UTHEME_ACT_VIEW, UTHEME_ACT_ARRANGE, UTHEME_ACT_EDIT };
    return i >= UUI_FI_SHARES ? uui_state_bg(UTHEME_SEPARATOR, UUI_STATE_PRESSED) : ROLE[i] ? utheme_action(ROLE[i]) : UTHEME_ACCENT;
}

static int nearly_full(const struct uvolinfo *v) { return v->total && v->used / 9 >= v->total / 10; }

// One colour for all of a volume's used part, when nothing says what it is made of.
static uint32_t used_colour(const struct uvolinfo *v) {
    return utheme_action(nearly_full(v) ? UTHEME_ACT_DANGER : v->remote ? UTHEME_ACT_VIEW
                         : !v->persistent ? UTHEME_ACT_EDIT : UTHEME_ACT_CREATE);
}

static void draw_space(struct ugfx_surface *s, const struct uui_fileinfo *w, int x, int y, int cw) {
    int in = inset(w), ch = ugfx_char_h(), hh = head_h(w), rh = share_h(w), arrow = ch * 2 / 3, rows = space_rows(w);
    const struct uvolinfo *v = w->vi;
    char t[48], h[16], used[32];
    human_size(h, sizeof h, v ? v->used : w->fi->bytes);
    if (v && w->compact) {
        char f[16];
        human_size(f, sizeof f, uvolinfo_free(v));
        snprintf(t, sizeof t, "%s free", f);
    } else if (v) uvolinfo_space_text(v, t, sizeof t);
    else snprintf(t, sizeof t, "%s%s", w->fi->overflow ? "at least " : "", h);
    snprintf(used, sizeof used, "%s used", h);
    int tw = ugfx_text_width(t);
    bold(s, x + in, y + (hh - ch) / 2, cw - 2 * in - tw - ugfx_px(8), v ? used : "What takes the space", UTHEME_TEXT, UTHEME_CARD);
    ugfx_draw_string_clipped(s, x + cw - in - tw, y + (hh - ch) / 2, tw, t,
                             v && nearly_full(v) ? utheme_action(UTHEME_ACT_DANGER) : dim(), UTHEME_CARD);
    struct uui_stackbar b;
    uui_stackbar_init(&b, 0);
    b.pill = 1;
    b.bg = UTHEME_CARD;
    b.x = x + in; b.y = y + hh; b.w = cw - 2 * in;
    if (v) {
        b.total = v->total;
        b.track = uui_fileinfo_line();           // the free part: pale, so "Everything else" is not taken for it
    }
    if (v && !rows) uui_stackbar_set(&b, uui_stackbar_add(&b, "", used_colour(v)), v->used, "");
    for (int i = 0; i < rows; i++) {
        int k = i < w->nshare, ry = y + hh + bar_room() + i * rh, dot = ugfx_px(10), mid = ry + (rh - ch) / 2;
        uint32_t bg = UTHEME_CARD, c = share_colour(k ? i : UUI_FI_SHARES);
        uui_stackbar_set(&b, uui_stackbar_add(&b, "", c), k ? w->share[i].bytes : w->rest, "");
        if (k && w->hot == PART_SHARE + i) { bg = uui_state_bg(bg, UUI_STATE_HOVER); ugfx_fill_rect(s, x + 1, ry, cw - 2, rh, bg); }
        ugfx_fill_rect(s, x + 1, ry, cw - 2, 1, uui_fileinfo_line());
        uui_fill_round_rect(s, x + in, ry + (rh - dot) / 2, dot, dot, UUI_CAPSULE, c);
        human_size(h, sizeof h, k ? w->share[i].bytes : w->rest);
        int vw = ugfx_text_width(h), vx = x + cw - in - arrow - ugfx_px(10) - vw, nx = x + in + dot + ugfx_px(12);
        const char *name = k ? w->share[i].name : v && w->fi->walking ? "Still counting..."
                         : v || w->nfolders > w->nshare ? "Everything else" : "Files in this folder";
        ugfx_draw_string_elided(s, nx, mid, vx - gap() - nx, name, UTHEME_TEXT, bg);
        ugfx_draw_string_clipped(s, vx, mid, vw, h, dim(), bg);
        if (k) uui_draw_chevron(s, x + cw - in - arrow / 2, ry + rh / 2, arrow, 0, dim());
    }
    uui_stackbar_draw(s, &b);
}

static void draw_fold(struct ugfx_surface *s, const struct uui_fileinfo *w, int i, int x, int y, int cw) {
    const struct uui_fi_card *c = &w->card[i];
    int in = inset(w), ch = ugfx_char_h(), hh = head_h(w), arrow = ch * 2 / 3, tx = x + in, r = ugfx_px(8);
    uint32_t bg = UTHEME_CARD;
    if (w->hot == i) {                           // the heading alone, its foot square while the card is open
        bg = uui_state_bg(bg, UUI_STATE_HOVER);
        uui_fill_round_rect(s, x + 1, y, cw - 2, hh, r - 1, bg);
        if (c->open) ugfx_fill_rect(s, x + 1, y + hh - r, cw - 2, r, bg);
    }
    const struct uimg *ic = c->icon ? icon_get(c->icon, ugfx_px(18)) : 0;
    if (ic) {
        ugfx_blit_tinted(s, tx, y + (hh - ic->h) / 2, ic->w, ic->h, ic->px, ic->w, UTHEME_TEXT);
        tx += ic->w + ugfx_px(12);
    }
    int nw = bold_w(c->title), end = x + cw - in - arrow - ugfx_px(10);
    bold(s, tx, y + (hh - ch) / 2, end - tx, c->title, UTHEME_TEXT, bg);
    tx += nw + ugfx_px(12);
    if (tx < end) ugfx_draw_string_elided(s, tx, y + (hh - ch) / 2, end - tx, c->note, dim(), bg);
    uui_draw_chevron(s, x + cw - in - arrow / 2, y + hh / 2, arrow, c->open, dim());
    if (c->open) ugfx_fill_rect(s, x + 1, y + hh - 1, cw - 2, 1, uui_fileinfo_line());
}

void uui_fileinfo_draw(struct ugfx_surface *s, const struct uui_fileinfo *w) {
    // The page's ground: a step off the cards'; a side pane's is a step lighter than its window (docs/gui-guidelines.md).
    uint32_t bg = w->compact ? ugfx_blend(UTHEME_PANEL_BG, UTHEME_WHITE, 128) : ugfx_blend(UTHEME_WINDOW_BG, UTHEME_CARD, 150);
    struct ugfx_clip was;                        // intersected: a partial frame's clip stays
    ugfx_clip_save(s, &was);
    ugfx_clip_intersect(s, w->x, w->y, w->w, w->h);
    ugfx_fill_rect(s, w->x, w->y, w->w, w->h, bg);
    draw_band(s, w);
    int x = w->x + margin(w), cw = w->w - 2 * margin(w);
    for (int i = 0; i < w->ncard; i++) {
        const struct uui_fi_card *c = &w->card[i];
        int y = card_y(w, i), h = card_h(w, c, w->w);
        if (!seen(w, y, h)) continue;
        uui_card_frame(s, x, y, cw, h, ugfx_px(8), UTHEME_SEPARATOR, UTHEME_CARD);
        if (c->kind == UUI_FI_FACTS) draw_facts(s, w, c, x, y + 1, cw);
        else if (c->kind == UUI_FI_SPACE) draw_space(s, w, x, y + 1, cw);
        else draw_fold(s, w, i, x, y + 1, cw);
    }
    if (uui_sbar_shown(&w->bar)) uui_sbar_draw(&w->bar, s, bg, UTHEME_TEXT);
    ugfx_clip_restore(s, &was);
}

// --- input: a part answers on release ------------------------------------------

static int part_at(const struct uui_fileinfo *w, int cx, int cy) {
    int x, y, ww, hh;
    if (w->compact || !uui_hit(w->x, w->y, w->w, w->h, cx, cy)) return -1;
    if (w->renames && !w->naming && uui_fileinfo_name_rect(w, &x, &y, &ww, &hh)) {
        int nw = name_w(w, ww) + ugfx_px(10) + pencil(), o = ugfx_px(6);
        if (uui_hit(x - o, y - o, nw + 2 * o, hh + 2 * o, cx, cy)) return PART_NAME;
    }
    for (int i = 0; i < w->nshare; i++)
        if (uui_fileinfo_share_rect(w, i, &x, &y, &ww, &hh) && uui_hit(x, y, ww, hh, cx, cy)) return PART_SHARE + i;
    for (int i = 0; i < w->ncard; i++)
        if (w->card[i].kind == UUI_FI_FOLD && uui_hit(w->x + margin(w), card_y(w, i), w->w - 2 * margin(w), head_h(w), cx, cy)) return i;
    return -1;
}

static void fi_natural(const void *w, int *ow, int *oh) { uui_fileinfo_natural_size(w, ow, oh); }
static void fi_geom(void *w, int x, int y, int ww, int hh) { uui_fileinfo_set_geometry(w, x, y, ww, hh); }
static void fi_bounds(const void *v, int *x, int *y, int *ww, int *hh) {
    const struct uui_fileinfo *w = v;
    *x = w->x; *y = w->y; *ww = w->w; *hh = w->h;
}
static void fi_draw(struct ugfx_surface *s, const void *w) { uui_fileinfo_draw(s, w); }
static int fi_hit(const void *v, int cx, int cy) {
    const struct uui_fileinfo *w = v;
    return uui_hit(w->x, w->y, w->w, w->h, cx, cy);
}
static int fi_press(void *v, int cx, int cy, unsigned mods) {
    (void)mods;
    struct uui_fileinfo *w = v;
    int b = uui_sbar_press(&w->bar, cx, cy);
    if (b & UUI_SBAR_MOVED) w->scroll = w->bar.top;
    w->armed = b & UUI_SBAR_TOOK ? -1 : part_at(w, cx, cy);
    if (w->armed >= PART_SHARE) strlcpy(w->pressed, w->share[w->armed - PART_SHARE].name, sizeof w->pressed);
    return w->armed >= 0 || b;
}
static int fi_motion(void *v, int cx, int cy, unsigned buttons) {
    struct uui_fileinfo *w = v;
    int b = uui_sbar_motion(&w->bar, cx, cy, buttons);
    if (b & UUI_SBAR_MOVED) w->scroll = w->bar.top;
    int p = b & UUI_SBAR_TOOK ? -1 : part_at(w, cx, cy);
    int changed = p != w->hot || (b & (UUI_SBAR_MOVED | UUI_SBAR_REDRAW));
    w->hot = p;
    return changed;
}
static int fi_release(void *v, int cx, int cy) {
    struct uui_fileinfo *w = v;
    if (uui_sbar_release(&w->bar) & UUI_SBAR_TOOK) return 1;
    int p = part_at(w, cx, cy), was = w->armed;
    w->armed = -1;
    if (p < 0 || p != was) return was >= 0;
    if (p == PART_NAME) { w->renamed = 1; return 1; }
    if (p >= PART_SHARE) {
        const char *n = w->share[p - PART_SHARE].name;
        if (!strncmp(n, w->pressed, sizeof w->pressed - 1)) w->picked = p - PART_SHARE + 1;
        return 1;
    }
    w->card[p].open = !w->card[p].open;
    w->toggled = 1;
    clamp(w);
    // Opened near the bottom: scrolled into view, its heading first. (A window that can grow does so instead.)
    if (w->card[p].open) {
        int foot = card_y(w, p) + card_h(w, &w->card[p], w->w) + margin(w) - (w->y + w->h);
        if (foot > 0) w->scroll += foot;
        int top = card_y(w, p);
        if (top < w->y) w->scroll -= w->y - top;
        clamp(w);
    }
    return 1;
}
void uui_fileinfo_scroll(struct uui_fileinfo *w, int by) {
    w->scroll += by;
    clamp(w);
}
static int fi_wheel(void *v, int notches) {
    struct uui_fileinfo *w = v;
    int was = w->scroll;
    uui_fileinfo_scroll(w, -notches * 3 * lh());
    return w->scroll != was;
}
static int fi_cursor(const void *v, int cx, int cy) {
    int p = part_at(v, cx, cy);
    return p == PART_NAME ? WIN_CURSOR_TEXT : p >= PART_SHARE ? WIN_CURSOR_HAND : WIN_CURSOR_DEFAULT;
}

const struct uui_widget_ops uui_fileinfo_ops = {
    .natural_size = fi_natural,
    .set_geometry = fi_geom,
    .bounds       = fi_bounds,
    .draw         = fi_draw,
    .hit          = fi_hit,
    .press        = fi_press,
    .motion       = fi_motion,
    .release      = fi_release,
    .wheel        = fi_wheel,
    .cursor       = fi_cursor,
};

void uui_fileinfo_init(struct uui_fileinfo *w) {
    memset(w, 0, sizeof *w);
    w->hot = w->armed = -1;
    uambient_default(&w->amb);
    uui_sbar_init(&w->bar);
    w->bar.floats = 1;                           // over the cards' margin: the page is as wide with it as without
}
