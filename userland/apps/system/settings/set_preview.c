// The pictures in a gallery's cards (Widget=gallery), chosen by the
// setting's `Preview=` word. A TABLE of painters, so the wallpaper picker
// is one more row. Each painter draws choice `i` of the slot it is handed.
#include "settings_internal.h"
#include "media/ucursor.h"
#include "base/usetting_schema.h"
#include "base/usetting_text.h"
#include "ui/ulivewall.h"
#include "media/uimg.h"
#include "media/uvid.h"
#include "ui/uui_fontsample.h"
#include "ui/uui_tiles.h"
#include "ui/uui_menubar.h"   // uui_menu_spacing_metrics
#include "ui/uui_popup.h"
#include "ui/utheme.h"
#include "ui/utheme_file.h"
#include "ui/uui_caption.h"
#include "base/usetting.h"
#include "media/icon_cache.h"
#include "base/uwallpaper.h"   // the size the desktop decodes for this screen
#include <stdlib.h>

// --- cursor sets and pictures: ui/uui_tiles.h, shared with First-boot setup

// Cached per page; freed by preview_reset().
static struct uui_cursor_tiles g_pv_cursor;
static struct uui_picture_tiles g_pv_pic, g_pv_live;
static struct uui_picture_tiles g_pv_icons, g_pv_menu, g_pv_glass;
// `/usr/share/wallpapers/<stem>/<W>x<H>`: a picked size's directory and name.
#define PICKED_MAX (sizeof "/usr/share/wallpapers" + 2 * SETTING_ABI_VALUE_MAX + 16)
static char g_wi_stem[PICKED_MAX];   // wallpaper_info()'s, below
static struct uimg g_place[2];   // Fill's and Fit's, each at its drawn size
static char g_place_stem[2][PICKED_MAX];
static int g_place_w[2], g_place_h[2];   // the size each was made for
#define PREVIEW_DARK UUI_TILE_DARK

static void pictures_reset(void);
static void fonts_reset(void);

// The theme whose OWN title bar the bars' first card shows, by stem.
static char g_bar_stem[UTHEME_STEM_MAX];
static struct utheme g_bar_theme;

void preview_reset(void) {
    pictures_reset();
    fonts_reset();
    uui_cursor_tiles_reset(&g_pv_cursor);
    theme_tiles_reset();
    g_bar_stem[0] = 0;   // the theme's file may have been edited since
}

static void cursor_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    const struct slot *sl = ctx;
    uui_cursor_tile(s, &g_pv_cursor, i, i >= 0 && i < sl->choice_count ? sl->choice_raw[i] : 0,
                    x, y, w, h);
}

static struct uimg g_mon;
static char g_mon_name[SETTING_ABI_VALUE_MAX];

static void pictures_reset(void) {
    uui_picture_tiles_reset(&g_pv_pic);
    uui_picture_tiles_reset(&g_pv_live);
    for (int k = 0; k < 2; k++) { uimg_free(&g_place[k]); g_place_stem[k][0] = '\0'; }
    uui_picture_tiles_reset(&g_pv_icons);
    uui_picture_tiles_reset(&g_pv_menu);
    g_wi_stem[0] = '\0';
    uui_picture_tiles_reset(&g_pv_glass);
    uimg_free(&g_mon);
    g_mon_name[0] = '\0';
}

// One still frame of an effect, from the effect's own code
// (ui/ulivewall.c), a fixed distance into its clock so it shows what it
// looks like moving rather than its first instant.
static int render_effect(const char *name, int w, int h, struct uimg *out) {
    static struct ulivewall fx;
    if (!ulivewall_open(&fx, name)) return 0;
    ulivewall_step(&fx, 20000);
    out->px = malloc((size_t)w * (size_t)h * 4);
    if (out->px) {
        out->w = w;
        out->h = h;
        struct ugfx_surface t = ugfx_surface_for_pixels(out->px, w, h);
        ulivewall_render(&fx, &t, 4);
    }
    ulivewall_close(&fx);
    return out->px != 0;
}

#define SAVER_PICTURES "/usr/wm/savers"   // a saver's thumbnail beside its descriptor

// A LIVE CHOICE is an effect, or else an animated picture, whose first
// frame stands for it.
static int load_live(const char *name, int w, int h, struct uimg *out, void *ctx) {
    (void)ctx;
    return render_effect(name, w, h, out) ||
           uui_tile_load_cover(LIVEWALL_ANIMATED_DIR, name, w, h, out);
}

static void draw_cached(struct ugfx_surface *s, struct uui_picture_tiles *c, const struct slot *sl,
                        int i, int x, int y, int w, int h, uui_tile_loader load, const char *dir) {
    uui_picture_tile(s, c, i, i >= 0 && i < sl->choice_count ? sl->choice_raw[i] : 0,
                     x, y, w, h, load, (void *)dir);
}

static void picture_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    draw_cached(s, &g_pv_pic, ctx, i, x, y, w, h, uui_tile_load_dir, "/usr/share/wallpapers");
}

static void saver_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    draw_cached(s, &g_pv_pic, ctx, i, x, y, w, h, uui_tile_load_dir, SAVER_PICTURES);
}

// THE PREVIEW MONITOR above the screensaver gallery (mockup G2): the
// chosen saver's picture on a screen with a bezel and a stand. A STILL --
// Windows' preview runs the saver into a child window, and nothing here
// can host another program's window yet.

// The bezel and stand, centred in (x, y, w, h), for a screen of aspect
// aw:ah; the screen's rect comes back black in *sx.. . 0 when it cannot fit.
static int monitor_frame(struct ugfx_surface *s, int x, int y, int w, int h, int aw, int ah,
                         int *sx, int *sy, int *sw, int *sh) {
    int bez = ugfx_char_h() / 2 + 2, stand = ugfx_char_h();
    *sh = h - 2 * bez - stand;
    *sw = *sh * aw / ah;
    if (*sw + 2 * bez > w) { *sw = w - 2 * bez; *sh = *sw * ah / aw; }
    if (*sw <= 0 || *sh <= 0) return 0;
    int mx = x + (w - *sw - 2 * bez) / 2;
    uui_fill_round_rect(s, mx, y, *sw + 2 * bez, *sh + 2 * bez, bez, 0x2b2d31);
    ugfx_fill_rect(s, mx + (*sw + 2 * bez) / 2 - stand, y + *sh + 2 * bez, 2 * stand, stand / 2, 0x2b2d31);
    ugfx_fill_rect(s, mx + (*sw + 2 * bez) / 2 - 2 * stand, y + *sh + 2 * bez + stand / 2, 4 * stand, stand / 2, 0x2b2d31);
    *sx = mx + bez;
    *sy = y + bez;
    ugfx_fill_rect(s, *sx, *sy, *sw, *sh, 0);
    return 1;
}

void preview_monitor(struct ugfx_surface *s, int x, int y, int w, int h, const char *saver) {
    int sx, sy, sw, sh;
    if (!monitor_frame(s, x, y, w, h, 16, 9, &sx, &sy, &sw, &sh)) return;
    if (!saver || !saver[0]) return;
    if (strcmp(g_mon_name, saver) != 0 || g_mon.w < sw || g_mon.h < sh) {
        uimg_free(&g_mon);
        strlcpy(g_mon_name, saver, sizeof g_mon_name);
        uui_tile_load_cover(SAVER_PICTURES, saver, sw, sh, &g_mon);
    }
    if (!g_mon.px) return;
    int ox = (g_mon.w - sw) / 2, oy = (g_mon.h - sh) / 2;
    ugfx_blit(s, sx, sy, sw, sh, g_mon.px + (size_t)oy * (size_t)g_mon.w + ox, g_mon.w);
}

static void live_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    draw_cached(s, &g_pv_live, ctx, i, x, y, w, h, load_live, 0);
}

// --- colour: the swatch -------------------------------------------------

static void colour_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    const struct slot *sl = ctx;
    uint32_t c = i >= 0 && i < sl->choice_count ? ulivewall_colour(sl->choice_raw[i]) : PREVIEW_DARK;
    uui_fill_round_rect(s, x, y, w, h, ugfx_char_h() / 3, c);
}

// --- fonts: each face's sample, drawn in the face itself ------------------
//
// Opened once per page and shared by both galleries (Interface and
// Monospace offer the same faces), keyed by stem. `builtin` has no file:
// it draws through the baked tables (ugfx_font_baked()).
#define PREVIEW_FACES 16
static struct uui_fontface g_faces[PREVIEW_FACES];
static int g_nfaces;

static void fonts_reset(void) {
    for (int i = 0; i < g_nfaces; i++) uui_fontface_close(&g_faces[i]);
    g_nfaces = 0;
}

static struct uui_fontface *face_for(const char *stem) {
    if (!strcmp(stem, "builtin")) return 0;
    for (int i = 0; i < g_nfaces; i++)
        if (!strcmp(g_faces[i].stem, stem)) return &g_faces[i];
    if (g_nfaces < PREVIEW_FACES && uui_fontface_open(&g_faces[g_nfaces], UUI_FONT_DIR, stem))
        return &g_faces[g_nfaces++];
    return 0;
}

static void font_paint(struct ugfx_surface *s, int i, int x, int y, int w, int h,
                       const struct slot *sl, int mono) {
    if (i < 0 || i >= sl->choice_count) return;
    struct uui_fontface *f = face_for(sl->choice_raw[i]);
    uui_fill_round_rect(s, x, y, w, h, ugfx_char_h() / 3, UTHEME_WHITE);
    if (!mono) {
        uui_fontsample_draw(s, f, UUI_FONTSAMPLE_CARD, x, y, w, h, UTHEME_WHITE, 0);
        return;
    }
    // A PROPORTIONAL FACE AS MONOSPACE is allowed -- ring 0 cannot tell --
    // and ruins every column: dimmed, and said so under its sample.
    int prop = f && !f->mono;
    int ch = ugfx_char_h(), note = prop ? ch + ch / 3 : 0;
    uui_fontsample_draw(s, f, UUI_FONTSAMPLE_TERMINAL, x + 4, y + 4, w - 8, h - 8 - note,
                        UTHEME_WHITE, prop);
    if (prop)
        ugfx_draw_string_clipped(s, x + 6, y + h - ch - 4, w - 12, "Not fixed-width",
                                 utheme_current()->severity[UTHEME_SEV_WARNING], UTHEME_WHITE);
}

static void font_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    font_paint(s, i, x, y, w, h, ctx, 0);
}

static void fontmono_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    font_paint(s, i, x, y, w, h, ctx, 1);
}

// A card is named by the family the file calls itself, not its stem:
// "DejaVu Sans Mono", not "dejavu-sans-mono".
static void font_labels(struct slot *sl) {
    for (int i = 0; i < sl->choice_count; i++) {
        struct uui_fontface *f = face_for(sl->choice_raw[i]);
        if (f) snprintf(sl->choice[i], sizeof sl->choice[i], "%s", f->family);
        else if (!strcmp(sl->choice_raw[i], "builtin"))
            snprintf(sl->choice[i], sizeof sl->choice[i], "Built-in");
    }
}

// --- window behaviour: the desktop in miniature ---------------------------
//
// One scene for four settings (mockups W1, W3): the desktop's colour, a
// taskbar strip, and windows drawn the way the choice draws them. Every
// size is a fraction of the tile, which the gallery derives from the font.

#define MINI_TITLE_ON  ugfx_rgb(50, 90, 160)     // wm_render.c's title bars
#define MINI_TITLE_OFF ugfx_rgb(120, 120, 130)
#define MINI_TASKBAR   ugfx_rgb(31, 37, 46)
#define MINI_GLASS_A   140

enum { MW_SHADOW = 1, MW_FOCUSED = 2, MW_GLASS_TITLE = 4, MW_GLASS_BODY = 8 };

// The desktop and its taskbar, on a card's rounded tile or (square) a
// monitor's screen; returns the height above the taskbar.
static int mini_desktop(struct ugfx_surface *s, int x, int y, int w, int h, int icons, int square) {
    uui_fill_round_rect(s, x, y, w, h, square ? 0 : ugfx_char_h() / 3, PREVIEW_DARK);
    int bar = h / 9 < 3 ? 3 : h / 9;
    ugfx_fill_rect(s, x, y + h - bar, w, bar, MINI_TASKBAR);
    // Desktop icons, so a see-through window has something to show.
    static const uint32_t ICON[] = { 0xE2A33B, 0x5FA866, 0x7FA7D6, 0xC8CCD4 };
    int is = h / 6;
    for (int i = 0; i < icons; i++)
        uui_fill_round_rect(s, x + is / 2 + (i / 2) * (is * 3 / 2), y + is / 2 + (i % 2) * (is * 3 / 2),
                            is, is, is / 4, ICON[i]);
    return h - bar;
}

static void mini_window(struct ugfx_surface *s, int x, int y, int w, int h, int flags) {
    int tb = h / 6 < 4 ? 4 : h / 6;
    // Three nested panes, offset down and right: the soft edge a real
    // shadow has, at a size where one dark band would read as a border.
    for (int k = 3; (flags & MW_SHADOW) && k >= 1; k--)
        uui_glass_round_rect(s, x + 2 - k, y + 3 - k, w + 2 * k, h + 2 * k, k + 2, 0, 55, 0);
    uint32_t title = (flags & MW_FOCUSED) ? MINI_TITLE_ON : MINI_TITLE_OFF;
    if (flags & MW_GLASS_BODY) uui_glass_round_rect(s, x, y + tb, w, h - tb, 1, UTHEME_WINDOW_BG, MINI_GLASS_A, 0);
    else ugfx_fill_rect(s, x, y + tb, w, h - tb, UTHEME_WINDOW_BG);
    if (flags & MW_GLASS_TITLE) uui_glass_round_rect(s, x, y, w, tb, 1, title, MINI_GLASS_A, 0);
    else ugfx_fill_rect(s, x, y, w, tb, title);
    // Two lines of content, where they fit.
    for (int k = 0; k < 2; k++) {
        int ly = y + tb * (2 + k * 3 / 2);
        if (ly + tb / 2 < y + h - 2) ugfx_fill_rect(s, x + tb, ly, w * (3 - k) / 5, tb / 2 > 1 ? tb / 2 : 2, UTHEME_BORDER);
    }
}

// The rubber band a move or resize drags instead of the window.
static void dashed_rect(struct ugfx_surface *s, int x, int y, int w, int h) {
    int d = ugfx_char_h() / 5 + 1, t = 2;
    for (int i = 0; i < w; i += 2 * d) {
        int n = w - i < d ? w - i : d;
        ugfx_fill_rect(s, x + i, y, n, t, 0xFFFFFF);
        ugfx_fill_rect(s, x + i, y + h - t, n, t, 0xFFFFFF);
    }
    for (int i = 0; i < h; i += 2 * d) {
        int n = h - i < d ? h - i : d;
        ugfx_fill_rect(s, x, y + i, t, n, 0xFFFFFF);
        ugfx_fill_rect(s, x + w - t, y + i, t, n, 0xFFFFFF);
    }
}

// An arrow pointer with its tip at (x, y), sized from the font.
static void mini_pointer(struct ugfx_surface *s, int x, int y) {
    static const int PX[] = { 0, 0, 4, 7, 9, 7, 11 }, PY[] = { 0, 16, 12, 18, 17, 11, 11 };
    int k = ugfx_char_h() >= 24 ? 2 : 1, n = (int)(sizeof PX / sizeof PX[0]);
    int xs[7], ys[7];
    for (int i = 0; i < n; i++) { xs[i] = x + PX[i] * k * 3 / 4; ys[i] = y + PY[i] * k * 3 / 4; }
    ugfx_fill_polygon(s, xs, ys, n, 0xFFFFFF);
    ugfx_draw_polyline(s, xs, ys, n, 1, 0x141414, GEOM_AA);
}

static const char *choice_word(const struct slot *sl, int i) {
    return i >= 0 && i < sl->choice_count ? sl->choice_raw[i] : "";
}

// desktop.move_mode: the window where it was dragged to, or the window
// left behind with the outline there instead.
static void winmove_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    int dh = mini_desktop(s, x, y, w, h, 0, 0);
    int ww = w * 2 / 5, wh = dh * 3 / 5, tx = x + w - ww - w / 8, ty = y + dh / 4;
    int outline = !strcmp(choice_word(ctx, i), "outline");
    if (outline) {
        mini_window(s, x + w / 10, y + dh / 10, ww, wh, MW_SHADOW | MW_FOCUSED);
        dashed_rect(s, tx, ty, ww, wh);
    } else {
        mini_window(s, tx, ty, ww, wh, MW_SHADOW | MW_FOCUSED);
    }
    mini_pointer(s, tx + ww / 2, ty + 2);
}

// desktop.resize_mode: the window grown to the pointer, or kept and the
// outline grown. Automatic shows what it shows when the app keeps up.
static void winresize_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    int dh = mini_desktop(s, x, y, w, h, 0, 0);
    int wx = x + w / 10, wy = y + dh / 10, bw = w * 3 / 4, bh = dh * 4 / 5;
    if (!strcmp(choice_word(ctx, i), "outline")) {
        mini_window(s, wx, wy, bw * 3 / 5, bh * 3 / 5, MW_SHADOW | MW_FOCUSED);
        dashed_rect(s, wx, wy, bw, bh);
    } else {
        mini_window(s, wx, wy, bw, bh, MW_SHADOW | MW_FOCUSED);
    }
    mini_pointer(s, wx + bw - 2, wy + bh - 2);
}

// Two windows, one behind the other: the shadow and see-through settings
// both read in how the pair overlaps.
static void window_pair(struct ugfx_surface *s, int x, int y, int w, int h, int back, int front) {
    int dh = mini_desktop(s, x, y, w, h, 4, 0);
    mini_window(s, x + w / 40, y + dh / 14, w / 2, dh * 2 / 3, back);
    mini_window(s, x + w * 3 / 10, y + dh / 4, w / 2, dh * 2 / 3, front | MW_FOCUSED);
}

// desktop.minimize_effect (mockup A): a still of each effect half way --
// a light desktop, the taskbar with the window's button lit, and the
// window on its way there in outline, the shape the effect gives it.
static void outline_window(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t c) {
    ugfx_fill_rect(s, x, y, w, h, UTHEME_WHITE);
    ugfx_draw_rect(s, x, y, w, h, c);
    ugfx_fill_rect(s, x, y, w, h / 6 > 2 ? h / 6 : 2, c);
}

static void minimize_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    const char *c = choice_word(ctx, i);
    uint32_t ground = ugfx_blend(UTHEME_PANEL_BG, UTHEME_WHITE, 160);
    uint32_t line = ugfx_blend(UTHEME_ACCENT, UTHEME_TEXT, 100);
    uui_fill_round_rect(s, x, y, w, h, ugfx_char_h() / 3, ground);
    int bar = h / 9 < 3 ? 3 : h / 9, by = y + h - bar - h / 8;
    ugfx_fill_rect(s, x + w / 12, by, w - w / 6, bar, MINI_TASKBAR);
    int bw = w / 6, bx = x + (w - bw) / 2;
    ugfx_fill_rect(s, bx, by + 1, bw, bar - 2 > 1 ? bar - 2 : 1, ugfx_blend(UTHEME_ACCENT, UTHEME_WHITE, 140));
    int ww = w * 2 / 5, wh = h * 2 / 5, wx = x + (w - ww) / 2, wy = y + h / 10;
    if (!strcmp(c, "genie")) {
        // The tube: the window's top edge narrowing down to the button.
        int xs[4] = { wx - ww / 8, wx + ww + ww / 8, bx + bw, bx };
        int ys[4] = { wy, wy, by - 2, by - 2 };
        ugfx_fill_polygon(s, xs, ys, 4, UTHEME_WHITE);
        int lx[5] = { xs[0], xs[1], xs[2], xs[3], xs[0] }, ly[5] = { ys[0], ys[1], ys[2], ys[3], ys[0] };
        ugfx_draw_polyline(s, lx, ly, 5, 1, line, GEOM_AA);
    } else if (!strcmp(c, "squash")) {
        outline_window(s, wx - ww / 6, wy + wh / 3, ww + ww / 3, wh / 2, line);
        outline_window(s, bx - bw / 2, by - bar - 3, bw * 2, bar + 1, line);
    } else if (!strcmp(c, "glide")) {
        outline_window(s, wx - ww / 4, wy, ww, wh, ugfx_blend(line, ground, 120));
        outline_window(s, wx + ww / 8, wy + wh / 2, ww * 2 / 3, wh * 2 / 3, line);
        ugfx_fill_rect(s, wx + ww / 8 + ww / 3, wy + wh / 2 + wh * 2 / 3, 1, by - (wy + wh / 2 + wh * 2 / 3), line);
    } else if (!strcmp(c, "shatter")) {
        // Shards, scattered where the window was.
        for (int k = 0; k < 9; k++) {
            int px = wx + (k * 37 % 9) * ww / 9, py = wy + (k * 23 % 7) * wh / 7;
            int d = ugfx_char_h() / 3 + 2;
            int xs[3] = { px, px + d, px + d / 3 }, ys[3] = { py, py + d / 3, py + d };
            ugfx_draw_polyline(s, (int[4]){ xs[0], xs[1], xs[2], xs[0] }, (int[4]){ ys[0], ys[1], ys[2], ys[0] },
                               4, 1, line, GEOM_AA);
        }
    } else {
        // Scale: the window shrinking into its button, two steps of it.
        outline_window(s, wx, wy, ww, wh, line);
        outline_window(s, wx + ww / 5, wy + wh / 2, ww * 3 / 5, wh * 3 / 5, line);
        outline_window(s, bx, wy + wh + wh / 3, bw, wh / 4, line);
    }
}

// desktop.transparency.windows: which of the two lets the desktop through.
static void seethrough_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    const char *c = choice_word(ctx, i);
    int title = MW_GLASS_TITLE, all = MW_GLASS_TITLE | MW_GLASS_BODY, back = 0, front = 0;
    if (!strcmp(c, "titlebars")) back = front = title;
    else if (!strcmp(c, "inactive")) back = all;
    else if (!strcmp(c, "all")) back = front = all;
    window_pair(s, x, y, w, h, back | MW_SHADOW, front | MW_SHADOW);
}

// --- the Screen page's monitor (mockup D1) ---------------------------------
//
// The panel, and the mode on it the way the scaler places it. A mode the
// panel shows natively, or a display with no scaler or no EDID, fills it.

static void place_mode(int pw, int ph, int mw, int mh, const char *scaling,
                       int *ow, int *oh) {
    *ow = pw; *oh = ph;
    if (!strcmp(scaling, "center")) {
        *ow = mw < pw ? mw : pw;
        *oh = mh < ph ? mh : ph;
    } else if (!strcmp(scaling, "aspect")) {
        if ((int64_t)mw * ph > (int64_t)pw * mh) *oh = (int)((int64_t)pw * mh / mw);
        else *ow = (int)((int64_t)ph * mw / mh);
    }
}

void preview_screen(struct ugfx_surface *s, int x, int y, int w, int h, struct preview_screen *ps) {
    int ch = ugfx_char_h(), cap = ch + ch / 2;
    ps->caption[0] = '\0';
    int pw = ps->panel_w, ph = ps->panel_h, mw = ps->mode_w, mh = ps->mode_h;
    if (mw <= 0 || mh <= 0) return;
    int scaled = pw > 0 && ph > 0 && ps->can_scale && (pw != mw || ph != mh);
    if (!scaled) { pw = mw; ph = mh; }
    int sx, sy, sw, sh;
    if (!monitor_frame(s, x, y, w, h - cap, pw, ph, &sx, &sy, &sw, &sh)) return;
    int ow, oh;
    place_mode(pw, ph, mw, mh, scaled ? ps->scaling : "full", &ow, &oh);
    int rw = (int)((int64_t)sw * ow / pw), rh = (int)((int64_t)sh * oh / ph);
    int rx = sx + (sw - rw) / 2, ry = sy + (sh - rh) / 2;
    // The scene in the mode's own pixels, so a stretch shows as one.
    int dh = mini_desktop(s, rx, ry, rw, rh, 0, 1);
    int sun = mh / 7;
    ugfx_fill_ellipse(s, rx + rw * (mw - sun) / mw, ry + rh * sun * 3 / 2 / mh,
                      rw * sun / 2 / mw, rh * sun / 2 / mh, 0xE2A33B);
    mini_window(s, rx + rw / 9, ry + dh / 6, rw / 2, dh / 2, MW_SHADOW | MW_FOCUSED);

    char *text = ps->caption;
    size_t cap_n = sizeof ps->caption;
    char hz[24] = "";
    if (ps->hz) snprintf(hz, sizeof hz, ", %d Hz", ps->hz);
    if (!scaled)
        snprintf(text, cap_n, "%dx%d%s%s", mw, mh, hz,
                 ps->panel_w == mw && ps->panel_h == mh ? ", the panel's own size" : "");
    else
        snprintf(text, cap_n, "%dx%d on a %dx%d panel: %s", mw, mh, pw, ph,
                 !strcmp(ps->scaling, "center") ? "centred, not scaled"
                 : !strcmp(ps->scaling, "full") ? "stretched to fill" : "scaled, shape kept");
    int tw = ugfx_text_width(text);
    ugfx_draw_string_clipped(s, x + (tw < w ? (w - tw) / 2 : 0), y + h - ch - ch / 4, w, text,
                             UTHEME_TEXT, UTHEME_WINDOW_BG);
}

// --- the desktop: placement, icon size, menu spacing, corners (round 3) ---
//
// Each drawn from what the setting really does: the wallpaper you have,
// icons at their real size, a menu at its real row height, the corner
// radii utheme.c rounds with. A value from ANOTHER setting is read from
// this page when it is on it (staged), else as it is in force.

#define WALLPAPERS "/usr/share/wallpapers"
static int g_scr_w = 16, g_scr_h = 9;   // the screen's shape, from attach

// Always into `buf`, which is also returned.
static const char *page_value(const char *name, char *buf, int cap) {
    struct slot *sl = slot_find(name);
    if (sl) strlcpy(buf, staged_value(sl), (size_t)cap);
    else if (!usetting_get(name, buf, (size_t)cap)) buf[0] = '\0';
    return buf;
}

static uint32_t desktop_colour(void) {
    char v[SETTING_ABI_VALUE_MAX];
    return ulivewall_colour(page_value("desktop.background_colour", v, sizeof v));
}

// The file the desktop decodes for this screen, as uui_tile_load_cover()
// takes it: `<stem>/<W>x<H>` from the picture's folder of sizes
// (base/uwallpaper.h), else `<stem>` itself, the one file.
static void wallpaper_picked(const char *stem, char *dir, size_t dcap, char *name, size_t ncap) {
    char path[PICKED_MAX];
    if (uwallpaper_path(WALLPAPERS, stem, g_scr_w, g_scr_h, path, sizeof path)) {
        char *slash = strrchr(path, '/');
        char *dot = strrchr(slash, '.');
        if (dot) *dot = '\0';
        strlcpy(name, slash + 1, ncap);
        *slash = '\0';
        strlcpy(dir, path, dcap);
        return;
    }
    strlcpy(dir, WALLPAPERS, dcap);
    strlcpy(name, stem, ncap);
}

// The wallpaper's stem and the size of the file the desktop shows for
// this screen, by the first extension that has a header -- the desktop's
// own order (apps/system/toywm/desktop_wallpaper.c). 0 with no picture.
// Remembered by that file: a header read is up to 256 KiB, and every
// card of three galleries asks on every paint.
static int g_wi_w, g_wi_h;

static int wallpaper_info(char *stem, int cap, int *iw, int *ih) {
    static const char *const EXT[] = { "jpg", "gif", "png", "qoi" };
    page_value("desktop.wallpaper", stem, cap);
    if (!stem[0]) return 0;
    char dir[PICKED_MAX], name[PICKED_MAX], key[PICKED_MAX];
    wallpaper_picked(stem, dir, sizeof dir, name, sizeof name);
    snprintf(key, sizeof key, "%s/%s", dir, name);
    if (strcmp(key, g_wi_stem) != 0) {
        strlcpy(g_wi_stem, key, sizeof g_wi_stem);
        g_wi_w = g_wi_h = 0;
        for (unsigned e = 0; e < sizeof EXT / sizeof EXT[0] && !g_wi_w; e++) {
            char path[PICKED_MAX + 8];
            struct uimg_info in;
            snprintf(path, sizeof path, "%s.%s", key, EXT[e]);
            if (uimg_load_info(path, &in) == 0 && in.w > 0 && in.h > 0) {
                g_wi_w = in.w;
                g_wi_h = in.h;
            }
        }
    }
    *iw = g_wi_w;
    *ih = g_wi_h;
    return g_wi_w > 0;
}

int preview_placement_same(void) {
    char stem[SETTING_ABI_VALUE_MAX];
    int iw, ih;
    if (!wallpaper_info(stem, sizeof stem, &iw, &ih)) return 0;
    int64_t a = (int64_t)iw * g_scr_h, b = (int64_t)ih * g_scr_w;
    return (a > b ? a - b : b - a) * 100 <= a;   // within 1%
}

// The picture COVERING (x, y, w, h), or the desktop's colour without one.
static void desktop_backdrop(struct ugfx_surface *s, struct uui_picture_tiles *c, int i,
                             int x, int y, int w, int h) {
    char stem[SETTING_ABI_VALUE_MAX];
    int iw, ih;
    ugfx_fill_rect(s, x, y, w, h, desktop_colour());
    if (wallpaper_info(stem, sizeof stem, &iw, &ih))
        uui_picture_tile(s, c, i, stem, x, y, w, h, uui_tile_load_dir, (void *)WALLPAPERS);
}

// desktop.wallpaper.mode: the wallpaper on a screen of this screen's
// shape, covering it or whole on the desktop's colour.
static void placement_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    int sx, sy, sw, sh;
    if (!monitor_frame(s, x, y, w, h, g_scr_w, g_scr_h, &sx, &sy, &sw, &sh)) return;
    ugfx_fill_rect(s, sx, sy, sw, sh, desktop_colour());
    char stem[SETTING_ABI_VALUE_MAX];
    int iw, ih, dw = sw, dh = sh;
    if (!wallpaper_info(stem, sizeof stem, &iw, &ih)) return;
    if (!strcmp(choice_word(ctx, i), "fit")) uimg_fit_size(iw, ih, sw, sh, UIMG_FIT_CONTAIN, &dw, &dh);
    // A cover of EXACTLY the drawn size, which fitted is the whole
    // picture -- so made again at any other size, never a centre crop of
    // a bigger one, as uui_picture_tile() would reuse.
    if (i < 0 || i > 1) return;
    struct uimg *im = &g_place[i];
    char dir[PICKED_MAX], name[PICKED_MAX], key[PICKED_MAX];
    wallpaper_picked(stem, dir, sizeof dir, name, sizeof name);
    snprintf(key, sizeof key, "%s/%s", dir, name);
    if (strcmp(g_place_stem[i], key) || g_place_w[i] != dw || g_place_h[i] != dh) {
        uimg_free(im);
        strlcpy(g_place_stem[i], key, sizeof g_place_stem[i]);
        g_place_w[i] = dw;
        g_place_h[i] = dh;
        if (!uui_tile_load_cover(dir, name, dw, dh, im)) return;
    }
    // The cover may be a pixel over in one axis: its centre.
    if (im->px && im->w >= dw && im->h >= dh)
        ugfx_blit(s, sx + (sw - dw) / 2, sy + (sh - dh) / 2, dw, dh,
                  im->px + (size_t)((im->h - dh) / 2) * (size_t)im->w + (im->w - dw) / 2, im->w);
}

// desktop.icon_size: three desktop icons at the size, over the wallpaper.
// The pixel sizes are apps/system/toywm/desktop.c's icon_size_reload().
static int icon_px_of(const char *word) {
    return !strcmp(word, "small") ? 32 : !strcmp(word, "large") ? 64 : 48;
}
#define ICONS_TILE_H (64 + ugfx_char_h() * 2)

static void iconsize_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    static const char *const ICON[] = { "files", "notepad", "trash-empty" };
    static const char *const LABEL[] = { "File Manager", "Notepad", "Recycle Bin" };
    desktop_backdrop(s, &g_pv_icons, i, x, y, w, h);
    int px = icon_px_of(choice_word(ctx, i)), ch = ugfx_char_h();
    int col = (w - ch / 3) / 3;   // a third each: the labels are the width, not the icons
    if (col < px + ch / 2) col = px + ch / 2;
    for (int k = 0; k < 3; k++) {
        int cx = x + ch / 3 + k * col;
        if (cx + col > x + w) break;   // what fits; a larger size shows fewer
        const struct uimg *ic = icon_get(ICON[k], px);
        int iy = y + ch / 3 + (64 - px) / 2;
        if (ic) ugfx_blit_alpha(s, cx + (col - ic->w) / 2, iy, ic->w, ic->h, ic->px, ic->w);
        int tw = ugfx_text_width(LABEL[k]);
        ugfx_draw_string_clipped_shadowed(s, cx + (tw < col ? (col - tw) / 2 : 0), iy + px + 2, col,
                                          LABEL[k], 0xFFFFFF);
    }
}

// desktop.menu_spacing: the desktop's own right-click menu at the row
// height and padding uui_menubar gives the spacing.
static void menuspacing_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    static const struct { const char *label; int sub, tick, dim, hot; } ROW[] = {
        { "New", 1, 0, 0, 0 }, { "Paste", 0, 0, 1, 0 }, { "Refresh", 0, 0, 0, 1 },
        { "Sort by", 1, 0, 0, 0 }, { "Icon size", 1, 0, 0, 0 },
        { "Show desktop icons", 0, 1, 0, 0 }, { "System Settings", 0, 0, 0, 0 },
    };
    desktop_backdrop(s, &g_pv_menu, i, x, y, w, h);
    int row, air, ch = ugfx_char_h();
    uui_menu_spacing_metrics(choice_word(ctx, i), &row, &air);
    int mx = x + ch / 2, my = y + ch / 3, mw = w - ch, r = utheme_radius(UTHEME_R_POPUP);
    int n = 0;
    while (n < (int)(sizeof ROW / sizeof ROW[0]) && my + 2 * air + (n + 1) * row <= y + h) n++;
    int mh = 2 * air + n * row;
    uint32_t bg = uui_popup_bg(), fg = UTHEME_TEXT;
    for (int k = 3; k >= 1; k--)
        uui_glass_round_rect(s, mx + 2 - k, my + 3 - k, mw + 2 * k, mh + 2 * k, r + k, 0, 55, 0);
    uui_fill_round_rect(s, mx, my, mw, mh, r, bg);
    uui_stroke_round_rect(s, mx, my, mw, mh, r, uui_popup_border());
    int gutter = ch + ugfx_char_advance('n') * 2;
    for (int k = 0; k < n; k++) {
        int ry = my + air + k * row;
        uint32_t rbg = bg;
        if (ROW[k].hot) {
            rbg = uui_state_bg(bg, UUI_STATE_HOVER);
            uui_fill_round_rect(s, mx + air, ry, mw - 2 * air, row, air, rbg);
        }
        uint32_t ink = ROW[k].dim ? ugfx_blend(fg, bg, 170) : fg;
        int ty = ry + (row - ch) / 2;
        if (ROW[k].tick) {
            int u = ch / 4, tx = mx + air + ch / 2, cy = ry + row / 2;
            const int xs[] = { tx - u, tx, tx + 2 * u }, ys[] = { cy, cy + u, cy - 2 * u + 1 };
            ugfx_draw_polyline(s, xs, ys, 3, 2, UTHEME_ACCENT, GEOM_AA);
        }
        ugfx_draw_string_clipped(s, mx + air + gutter, ty, mw - 2 * air - gutter - ch, ROW[k].label, ink, rbg);
        if (ROW[k].sub) {
            int u = ch / 5 + 1, cx = mx + mw - air - ch, cy = ry + row / 2;
            const int xs[] = { cx, cx + u, cx }, ys[] = { cy - u, cy, cy + u };
            ugfx_draw_polyline(s, xs, ys, 3, 1, ugfx_blend(fg, bg, 120), GEOM_AA);
        }
    }
}

// desktop.titlebar: the title bars of a window behind and of the one in use,
// at their real size, drawn by what draws the real ones.
static void titlebar_strip(struct ugfx_surface *s, const struct utheme *t, int x, int y, int w, int h,
                           const char *title, int front) {
    uint32_t bar = front ? t->titlebar : t->titlebar_inactive;
    uint32_t ink = front ? t->titlebar_text : t->titlebar_inactive_text;
    int ch = ugfx_char_h(), tb = utheme_titlebar_h_of(t), r = utheme_radius(UTHEME_R_WINDOW);
    for (int k = 3; k >= 1; k--) uui_glass_round_rect(s, x + 2 - k, y + 3 - k, w + 2 * k, h + 2 * k, r + k, 0, 55, 0);
    uui_fill_round_rect(s, x, y, w, h, r, bar);
    ugfx_fill_rect(s, x, y + tb, w, h - tb, UTHEME_WINDOW_BG);
    struct uui_caption c;
    uui_caption_layout(t->caption_style, tb, &c);
    for (int k = UUI_CAPTION_MIN; k <= UUI_CAPTION_CLOSE; k++)
        uui_caption_draw(s, t, &c, k, uui_caption_x(&c, x + w, k), y + c.y, bar, ink, UUI_STATE_REST, 0);
    int tx = x + (tb - ch) / 2 + 2, end = uui_caption_x(&c, x + w, UUI_CAPTION_MIN) - 4, tw = ugfx_text_width(title);
    if (t->title_align == UTHEME_TITLE_CENTER && x + (w - tw) / 2 + tw <= end) tx = x + (w - tw) / 2;
    if (tx + tw <= end) ugfx_draw_string(s, tx, y + (tb - ch) / 2, title, ink, bar);   // whole or not at all
}

static void titlebar_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    // The theme's OWN bar, not the one in force: read when the page's theme
    // changes, never per paint.
    char want[SETTING_ABI_VALUE_MAX];
    page_value("desktop.theme", want, sizeof want);
    if (!want[0]) strlcpy(want, "light", sizeof want);
    if (strcmp(g_bar_stem, want)) {
        strlcpy(g_bar_stem, want, sizeof g_bar_stem);
        utheme_load(want, &g_bar_theme, 0);
    }
    struct utheme t = g_bar_theme;
    utheme_titlebar(&t, choice_word(ctx, i));
    int ch = ugfx_char_h(), in = ch / 2, tb = utheme_titlebar_h_of(&t);
    uui_fill_round_rect(s, x, y, w, h, ch / 3, desktop_colour());
    struct ugfx_clip saved;
    ugfx_clip_save(s, &saved);
    ugfx_clip_intersect(s, x, y, w, h);
    titlebar_strip(s, &t, x + in * 3 / 2, y + in, w - in * 2, h, "Help", 0);
    titlebar_strip(s, &t, x + in / 2, y + in + tb + in, w - in * 2, h, "Files", 1);
    ugfx_clip_restore(s, &saved);
}

// desktop.corners: a window, a selected row, a button, a scrollbar and a
// menu at the preset's radii, in pixels; Custom at the five custom values.
static int corner_radius(const char *preset, enum utheme_round k) {
    static const char *const KEY[UTHEME_R_COUNT] = {
        "desktop.corners.controls", "desktop.corners.popups", "desktop.corners.windows",
        "desktop.corners.selection", "desktop.corners.scrollbars",
    };
    int r = utheme_radius_preset(preset, k);
    if (r != -2) return r;
    struct slot *sl = slot_find(KEY[k]);
    r = 0;
    if (sl) r = atoi(staged_value(sl));
    else if (!usetting_get_int(KEY[k], &r)) r = utheme_radius_preset("small", k);
    return r > 16 ? 16 : r < 0 ? UUI_CAPSULE : r;
}

static void corners_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    const char *p = choice_word(ctx, i);
    int rc = corner_radius(p, UTHEME_R_CONTROL), rp = corner_radius(p, UTHEME_R_POPUP);
    int rw = corner_radius(p, UTHEME_R_WINDOW), rs = corner_radius(p, UTHEME_R_SELECTION);
    int rb = corner_radius(p, UTHEME_R_SCROLLBAR);
    int ch = ugfx_char_h();
    uui_fill_round_rect(s, x, y, w, h, ch / 3, desktop_colour());
    // The window: its title in the title colour, its body the window's.
    int wx = x + ch / 2, wy = y + ch / 2, ww = w * 3 / 4, wh = h - ch;
    int tb = ch * 3 / 4;
    for (int k = 3; k >= 1; k--)
        uui_glass_round_rect(s, wx + 2 - k, wy + 3 - k, ww + 2 * k, wh + 2 * k, rw + k, 0, 55, 0);
    uui_fill_round_rect(s, wx, wy, ww, wh, rw, MINI_TITLE_ON);
    ugfx_fill_rect(s, wx, wy + tb, ww, wh - tb - rw, UTHEME_WINDOW_BG);
    uui_fill_round_rect(s, wx, wy + wh - 2 * rw - 1, ww, 2 * rw + 1, rw, UTHEME_WINDOW_BG);
    // A selected row, a line of text, a button and the scrollbar.
    uui_fill_round_rect(s, wx + ch / 3, wy + tb + ch / 3, ww * 2 / 3, ch * 3 / 4, rs, UTHEME_ACCENT);
    ugfx_fill_rect(s, wx + ch / 3, wy + tb + ch * 3 / 2, ww / 2, 3, UTHEME_BORDER);
    int bw = ch * 5 / 2, bh = ch, by = wy + wh - bh - ch / 3;
    uui_fill_round_rect(s, wx + ch / 3, by, bw, bh, rc, UTHEME_BUTTON_BG);
    uui_stroke_round_rect(s, wx + ch / 3, by, bw, bh, rc, UTHEME_BORDER);
    uui_fill_round_rect(s, wx + ww - 7, wy + tb + 3, 4, wh / 2, rb, UTHEME_BORDER);
    // The menu, over the window's corner.
    int pw = w / 2 - ch / 2, ph = h / 2, px = x + w - pw - ch / 3, py = y + h - ph - ch / 3;
    for (int k = 3; k >= 1; k--)
        uui_glass_round_rect(s, px + 2 - k, py + 3 - k, pw + 2 * k, ph + 2 * k, rp + k, 0, 55, 0);
    uui_fill_round_rect(s, px, py, pw, ph, rp, uui_popup_bg());
    uui_stroke_round_rect(s, px, py, pw, ph, rp, uui_popup_border());
    uui_fill_round_rect(s, px + 3, py + 4, pw - 6, ch * 2 / 3, rs, uui_state_bg(uui_popup_bg(), UUI_STATE_HOVER));
    for (int k = 1; k <= 2 && py + 4 + k * ch < py + ph - 3; k++)
        ugfx_fill_rect(s, px + ch / 2, py + 4 + k * ch, pw / 2, 3, UTHEME_BORDER);
}

// --- Desktop > Taskbar and Start: the panel in miniature -------------------
//
// Each card varies ITS setting and draws the rest of the panel as staged
// on the page, so the button-position card shows icon buttons once Icons
// is picked -- bar Combine, labelled always, as a group is told by its
// "(2)", and Button position, icons always. Real app icons; the sizes are fractions of the font, not the
// taskbar's pixels -- a 1920-wide strip does not fit a card.

struct mini_btn { const char *icon, *label; int count; };   // count 0: pinned, no window

struct mini_tb {
    const char *start;              // desktop.start.button's word
    int start_center, align_center, labelled;
    int start_lit;                  // its menu open
    const struct mini_btn *btn;
    int n, active;                  // active: the focused window's button, or -1
};

static int staged_is(const char *name, const char *word) {
    char v[SETTING_ABI_VALUE_MAX];
    return !strcmp(page_value(name, v, sizeof v), word);
}

static void mini_tb_staged(struct mini_tb *t) {
    static char start[16];
    page_value("desktop.start.button", start, sizeof start);
    t->start = start[0] ? start : "icon";
    t->start_center = staged_is("desktop.start.position", "center");
    t->align_center = staged_is("desktop.taskbar.align", "center");
    t->labelled = !staged_is("desktop.taskbar.buttons", "icons");
}

// The desktop's colour over [x, x+w) x [y, y+h), rounded at the card's
// corners, with the taskbar strip along its bottom; returns the strip's top.
static int mini_tb_strip(struct ugfx_surface *s, int x, int y, int w, int h, int bar) {
    int r = ugfx_char_h() / 3;
    uui_fill_round_rect(s, x, y, w, h, r, desktop_colour());
    uui_fill_round_rect(s, x, y + h - bar, w, bar, r, MINI_TASKBAR);
    ugfx_fill_rect(s, x, y + h - bar, w, bar - r, MINI_TASKBAR);
    return y + h - bar;
}

static int mini_label(const struct mini_btn *b, char *buf, int cap) {
    if (b->count > 1) snprintf(buf, (size_t)cap, "%s (%d)", b->label, b->count);
    else snprintf(buf, (size_t)cap, "%s", b->label);
    return ugfx_text_width(buf);
}

// The strip's Start button and window buttons, laid out as the desktop
// shell's tb_layout() does (deskshell/taskbar_layout.c): labelled buttons shrink before they overflow, and
// a centred Start leads the centred group.
static void mini_tb_draw(struct ugfx_surface *s, int x, int y, int w, int bar, const struct mini_tb *t) {
    int ch = ugfx_char_h(), pad = ch / 4, ip = bar - ch / 2 - pad, gap = pad;
    if (ip < 8) ip = 8;
    int ic = strcmp(t->start, "text") != 0, tx = strcmp(t->start, "icon") != 0;
    int tw = ugfx_text_width("Start");
    int sw = tx ? ch + (ic ? ip + pad : 0) + tw : bar;   // the mark alone is a square
    char label[48];
    int natural = ch * 7, bw[8], n = t->n < 8 ? t->n : 8, row = 0;
    for (int k = 0; k < n; k++) {
        int lab = t->labelled && t->btn[k].count;
        bw[k] = lab ? ip + 3 * pad + mini_label(&t->btn[k], label, sizeof label) : bar;
        if (lab && bw[k] > natural) bw[k] = natural;
        row += bw[k] + (k ? gap : 0);
    }
    int lo = x + pad + sw + gap, avail = x + w - pad - lo;
    if (row > avail && n) {   // labelled buttons shrink, as the real strip's do
        int fixed = (n - 1) * gap, flex = 0;
        for (int k = 0; k < n; k++) {
            if (t->labelled && t->btn[k].count) flex += bw[k];
            else fixed += bw[k];
        }
        row = (n - 1) * gap;
        for (int k = 0; k < n; k++) {
            if (t->labelled && t->btn[k].count && flex > 0) bw[k] = bw[k] * (avail - fixed) / flex;
            if (bw[k] < bar) bw[k] = bar;
            row += bw[k];
        }
    }
    int sx = x + pad, bx = lo;
    if (t->start_center) {
        sx = x + (w - (sw + gap + row)) / 2;
        if (sx < x + pad) sx = x + pad;
        bx = sx + sw + gap;
    } else if (t->align_center) {
        bx = x + (w - row) / 2;
        if (bx < lo) bx = lo;
    }
    // Start.
    int iy = y + (bar - ip) / 2, ty = y + (bar - ch) / 2;
    uint32_t lit = ugfx_blend(MINI_TASKBAR, 0xFFFFFF, 44);
    if (t->start_lit) uui_fill_round_rect(s, sx, y + pad, sw, bar - 2 * pad, ch / 4, lit);
    int cx = sx + (tx ? ch / 2 : (sw - ip) / 2);
    if (ic) {
        const struct uimg *im = icon_get("start", ip);   // toywm's START_ICON
        if (im) ugfx_blit_alpha(s, cx, iy, im->w, im->h, im->px, im->w);
        cx += ip + pad;
    }
    if (tx) ugfx_draw_string_clipped(s, cx, ty, sx + sw - cx, "Start", 0xFFFFFF, UGFX_TRANSPARENT);
    // The window buttons: the focused one lit, each with its running line.
    for (int k = 0; k < n; k++) {
        int by = y + pad, bh = bar - 2 * pad;
        if (!t->btn[k].count) {   // pinned: its icon alone
            const struct uimg *im = icon_get(t->btn[k].icon, ip);
            if (im) ugfx_blit_alpha(s, bx + (bw[k] - ip) / 2, iy, im->w, im->h, im->px, im->w);
            bx += bw[k] + gap;
            continue;
        }
        if (k == t->active) uui_fill_round_rect(s, bx, by, bw[k], bh, ch / 4, lit);
        int line = k == t->active ? bw[k] / 3 : bw[k] / 6;
        ugfx_fill_rect(s, bx + (bw[k] - line) / 2, by + bh - 2, line, 2,
                       k == t->active ? UTHEME_ACCENT : ugfx_blend(MINI_TASKBAR, 0xFFFFFF, 140));
        const struct uimg *im = icon_get(t->btn[k].icon, ip);
        int ix = t->labelled ? bx + pad : bx + (bw[k] - ip) / 2;
        if (im && ix + ip <= bx + bw[k]) ugfx_blit_alpha(s, ix, iy, im->w, im->h, im->px, im->w);
        if (t->labelled) {
            mini_label(&t->btn[k], label, sizeof label);
            int lx = ix + ip + pad;
            if (lx < bx + bw[k] - pad)
                ugfx_draw_string_elided(s, lx, ty, bx + bw[k] - pad - lx, label, 0xFFFFFF, UGFX_TRANSPARENT);
        }
        bx += bw[k] + gap;
    }
}

static const struct mini_btn MINI_THREE[] = {
    { "files", "Files", 0 }, { "notepad", "Notepad", 1 }, { "browser", "Browser", 1 },
};
// Where a card is about WHERE things sit, one window: a narrow card has
// no room to centre three, and a centred row that meets Start draws Left.
static const struct mini_btn MINI_TWO[] = { { "files", "Files", 0 }, { "notepad", "Notepad", 1 } };

// One desktop with its taskbar, over the whole tile.
static void mini_tb_tile(struct ugfx_surface *s, int x, int y, int w, int h, const struct mini_tb *t) {
    int bar = ugfx_char_h() * 2;
    if (bar > h / 2) bar = h / 2;
    int top = mini_tb_strip(s, x, y, w, h, bar);
    mini_tb_draw(s, x, top, w, bar, t);
}

// desktop.taskbar.buttons: labelled, or icons alone.
static void tbbuttons_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    struct mini_tb t = { .btn = MINI_THREE, .n = 3, .active = 1 };
    mini_tb_staged(&t);
    t.labelled = strcmp(choice_word(ctx, i), "icons") != 0;
    mini_tb_tile(s, x, y, w, h, &t);
}

// desktop.taskbar.align: the window buttons after Start, or centred. It
// means something only with Start at the left (its Requires=), so Start
// is drawn there whatever is staged; and the buttons are icons whatever is
// staged, as labelled ones fill a card and leave Centre nowhere to move.
static void tbalign_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    struct mini_tb t = { .btn = MINI_THREE, .n = 3, .active = 1 };
    mini_tb_staged(&t);
    t.start_center = 0;
    t.labelled = 0;
    t.align_center = !strcmp(choice_word(ctx, i), "center");
    mini_tb_tile(s, x, y, w, h, &t);
}

// desktop.taskbar.combine: two desktops, two Notepads over four windows. Always
// groups both, Never neither, When full only the crowded one.
static void tbcombine_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    static const struct mini_btn FEW[] = { { "notepad", "Notepad", 1 }, { "notepad", "Notepad", 1 } };
    static const struct mini_btn FEW_G[] = { { "notepad", "Notepad", 2 } };
    static const struct mini_btn MANY[] = {
        { "notepad", "Notepad", 1 }, { "notepad", "Notepad", 1 },
        { "browser", "Browser", 1 }, { "browser", "Browser", 1 },
    };
    static const struct mini_btn MANY_G[] = { { "notepad", "Notepad", 2 }, { "browser", "Browser", 2 } };
    const char *c = choice_word(ctx, i);
    int g_few = !strcmp(c, "always"), g_many = strcmp(c, "never") != 0;
    int ch = ugfx_char_h(), gap = ch / 3, half = (h - gap) / 2;
    int bar = ch * 2 > half * 2 / 3 ? half * 2 / 3 : ch * 2;
    struct mini_tb t = { 0 };
    mini_tb_staged(&t);
    t.labelled = 1;   // a group is told by its "(2)"
    t.btn = g_few ? FEW_G : FEW;
    t.n = g_few ? 1 : 2;
    t.active = 0;
    mini_tb_draw(s, x, mini_tb_strip(s, x, y, w, half, bar), w, bar, &t);
    t.btn = g_many ? MANY_G : MANY;
    t.n = g_many ? 2 : 4;
    int y2 = y + h - half;
    mini_tb_draw(s, x, mini_tb_strip(s, x, y2, w, half, bar), w, bar, &t);
}

// desktop.taskbar.position: the strip on that edge -- Start first, two
// apps after it; a column's icons stacked from the top.
static void tbedge_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    const char *e = choice_word(ctx, i);
    int r = ugfx_char_h() / 3, bar = ugfx_char_h() * 3 / 2;
    if (bar > h / 3) bar = h / 3;
    int vert = !strcmp(e, "left") || !strcmp(e, "right");
    uui_fill_round_rect(s, x, y, w, h, r, desktop_colour());
    int sx = x, sy = y, sw = w, sh = h;
    if (!strcmp(e, "top"))        sh = bar;
    else if (!strcmp(e, "left"))  sw = bar;
    else if (!strcmp(e, "right")) { sx = x + w - bar; sw = bar; }
    else                          { sy = y + h - bar; sh = bar; }
    uui_fill_round_rect(s, sx, sy, sw, sh, r, MINI_TASKBAR);
    static const char *const ICONS[] = { "start", "files", "notepad" };
    int ip = bar - bar / 3, step = bar;
    for (int k = 0; k < 3; k++) {
        const struct uimg *im = icon_get(ICONS[k], ip);
        if (!im) continue;
        int ix = vert ? sx + (bar - ip) / 2 : sx + bar / 4 + k * step;
        int iy = vert ? sy + bar / 4 + k * step : sy + (bar - ip) / 2;
        ugfx_blit_alpha(s, ix, iy, im->w, im->h, im->px, im->w);
    }
}

// desktop.taskbar.visibility: a window and the strip. Always visible, the
// window stops at it; Auto-hide, the window runs to the edge over a
// sliver; Dodge windows, a window clear of it and the strip there.
static void tbvis_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    const char *v = choice_word(ctx, i);
    int r = ugfx_char_h() / 3, bar = ugfx_char_h() * 3 / 2;
    if (bar > h / 3) bar = h / 3;
    uui_fill_round_rect(s, x, y, w, h, r, desktop_colour());
    int m = ugfx_char_h() / 2;
    if (!strcmp(v, "autohide")) {
        mini_window(s, x + m, y + m, w - 2 * m, h - m - 2, MW_FOCUSED);
        ugfx_fill_rect(s, x + r, y + h - 2, w - 2 * r, 2, MINI_TASKBAR);
        return;
    }
    if (!strcmp(v, "dodge")) mini_window(s, x + w / 4, y + m, w / 2, (h - bar) / 2, MW_FOCUSED);
    else                     mini_window(s, x + m, y + m, w - 2 * m, h - bar - m, MW_FOCUSED);
    uui_fill_round_rect(s, x, y + h - bar, w, bar, r, MINI_TASKBAR);
    ugfx_fill_rect(s, x, y + h - bar, w, bar - r, MINI_TASKBAR);
}

// desktop.taskbar.attention: one window button on the strip, lit as the
// WM lights it (wm_render.c) in the staged colour -- dots over it for the
// flashing, three for a few, six for for good; Off a plain button.
static uint32_t attention_ink(void) {
    char c[SETTING_ABI_VALUE_MAX];
    page_value("desktop.taskbar.attention.colour", c, sizeof c);
    if (!strcmp(c, "accent")) return UTHEME_ACCENT;
    if (!strcmp(c, "red")) return ugfx_rgb(0xEC, 0x7B, 0x70);
    return ugfx_rgb(0xE8, 0xB4, 0x5A);
}

static void tbattn_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    const char *v = choice_word(ctx, i);
    int ch = ugfx_char_h(), bar = ch * 2;
    if (bar > h / 2) bar = h / 2;
    int top = mini_tb_strip(s, x, y, w, h, bar);
    uint32_t ink = attention_ink();
    int bw = ugfx_text_width("Notepad") + ch * 2 + ch / 2, bx = x + (w - bw) / 2, by = top + 2, bh = bar - 4;
    int off = !strcmp(v, "off"), keep = !strcmp(v, "keep");
    if (!off) uui_fill_round_rect(s, bx, by, bw, bh, ch / 4, ugfx_blend(MINI_TASKBAR, ink, keep ? 150 : 97));
    const struct uimg *im = icon_get("notepad", ch);
    if (im) ugfx_blit_alpha(s, bx + ch / 2, by + (bh - im->h) / 2, im->w, im->h, im->px, im->w);
    uint32_t ground = off ? MINI_TASKBAR : ugfx_blend(MINI_TASKBAR, ink, keep ? 150 : 97);
    ugfx_draw_string_clipped(s, bx + ch * 2, by + (bh - ch) / 2, bw - ch * 2, "Notepad", 0xFFFFFF, ground);
    if (off) ugfx_fill_rect(s, bx + bw / 2 - ch / 2, by + bh - 2, ch, 2, ugfx_rgb(0x8A, 0x8F, 0x99));
    else ugfx_fill_rect(s, bx + ch / 3, by + bh - 2, bw - 2 * (ch / 3), 2, ink);
    // THE FLASHING, as marks over the button: a few, or for good.
    int dots = !strcmp(v, "flash") ? 3 : keep ? 6 : 0, d = ugfx_px(4), gap = ugfx_px(3);
    for (int k = 0; k < dots; k++)
        uui_fill_round_rect(s, bx + bw - (dots - k) * (d + gap), by - d - gap, d, d, UUI_CAPSULE, ink);
}

// desktop.start.button: text, the mark, or both.
static void startbutton_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    struct mini_tb t = { .btn = MINI_TWO, .n = 2, .active = 1 };
    mini_tb_staged(&t);
    t.start = choice_word(ctx, i);
    mini_tb_tile(s, x, y, w, h, &t);
}

// desktop.start.position: at the left edge, or leading the centred buttons.
// While Start is centred the button position reads its Otherwise= `center`,
// not what it will be back at; Left then draws its default, after Start.
static void startpos_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    struct mini_tb t = { .btn = MINI_TWO, .n = 2, .active = 1 };
    mini_tb_staged(&t);
    if (t.start_center) t.align_center = 0;
    t.start_center = !strcmp(choice_word(ctx, i), "center");
    mini_tb_tile(s, x, y, w, h, &t);
}

// desktop.start.list: the menu open over the taskbar -- the folder rail,
// then the apps as start_menu.c lays them out: Detailed a row with the
// Comment= line under the name, Compact one line, Grid icons over names.
static void startlist_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    static const struct { const char *icon, *name, *desc; } APP[] = {
        { "calculator", "Calculator", "Arithmetic, with a keypad and a keyboard" },
        { "charmap", "Character Map", "Find any character the fonts have" },
        { "files", "File Manager", "Browse, copy and rename what is on the disk" },
        { "notepad", "Notepad", "Writes and edits plain text files" },
        { "terminal", "Terminal", "A shell in a window" },
        { "browser", "Web Browser", "Websites and local pages" },
    };
    const int napps = (int)(sizeof APP / sizeof APP[0]);
    const char *c = choice_word(ctx, i);
    int ch = ugfx_char_h(), bar = ch * 2;
    struct mini_tb t = { .btn = MINI_THREE, .n = 0, .active = -1, .start_lit = 1 };
    mini_tb_staged(&t);
    int top = mini_tb_strip(s, x, y, w, h, bar);
    mini_tb_draw(s, x, top, w, bar, &t);
    // The card: over the Start button's side, as tall as the desktop allows.
    int r = utheme_radius(UTHEME_R_POPUP), mx = x + ch / 2, my = y + ch / 2;
    int mw = w - ch, mh = top - my - ch / 3;
    uint32_t bg = uui_popup_bg(), fg = UTHEME_TEXT, dim = ugfx_blend(fg, bg, 140);
    for (int k = 3; k >= 1; k--)
        uui_glass_round_rect(s, mx + 2 - k, my + 3 - k, mw + 2 * k, mh + 2 * k, r + k, 0, 55, 0);
    uui_fill_round_rect(s, mx, my, mw, mh, r, bg);
    uui_stroke_round_rect(s, mx, my, mw, mh, r, uui_popup_border());
    // The search field across the top, then the rail: four folders, All
    // Apps open, on the rail's own tint.
    int pad = ch / 3, fs = ch, rail = mw / 4, head = ch + 2 * pad;
    uui_stroke_round_rect(s, mx + pad, my + pad, mw - 2 * pad, ch, ch / 3, uui_popup_border());
    ugfx_fill_rect(s, mx + 1, my + head, mw - 2, 1, UTHEME_SEPARATOR);
    ugfx_fill_rect(s, mx + 1, my + head + 1, rail - 1, mh - head - r - 1, ugfx_blend(bg, fg, 10));
    my += head;
    mh -= head;
    static const char *const CAT[] = { "cat-favourites", "cat-recent", "cat-all", "cat-system" };
    for (int k = 0; k < 4 && my + pad + (k + 1) * (fs + pad) <= my + mh; k++) {
        int ry = my + pad + k * (fs + pad);
        if (k == 2) uui_fill_round_rect(s, mx + pad / 2, ry - pad / 2, rail - pad, fs + pad, ch / 4, UTHEME_SELECTION);
        const struct uimg *im = icon_get(CAT[k], fs);
        if (im) ugfx_blit_alpha(s, mx + pad, ry, im->w, im->h, im->px, im->w);
        ugfx_fill_rect(s, mx + pad * 2 + fs, ry + fs / 2 - 1, rail - fs - pad * 4, 3, ugfx_blend(fg, bg, 150));
    }
    ugfx_fill_rect(s, mx + rail, my + pad, 1, mh - 2 * pad, UTHEME_SEPARATOR);
    int px = mx + rail + pad, pw = mw - rail - 2 * pad, py = my + pad, bottom = my + mh - pad;
    if (!strcmp(c, "grid")) {
        int gi = ch * 2, cols = pw / (ch * 4) < 1 ? 1 : pw / (ch * 4), cw = pw / cols;
        int rh = gi + ch + pad;
        for (int k = 0; k < napps && py + (k / cols + 1) * rh <= bottom; k++) {
            int cx = px + (k % cols) * cw, cy = py + (k / cols) * rh;
            const struct uimg *im = icon_get(APP[k].icon, gi);
            if (im) ugfx_blit_alpha(s, cx + (cw - gi) / 2, cy, im->w, im->h, im->px, im->w);
            int nw = ugfx_text_width(APP[k].name);
            ugfx_draw_string_elided(s, cx + (nw < cw ? (cw - nw) / 2 : 0), cy + gi + 2, cw, APP[k].name, fg, bg);
        }
        return;
    }
    int detailed = strcmp(c, "compact") != 0;
    int ai = detailed ? ch * 2 : ch + pad, rh = detailed ? ch * 5 / 2 : ch + pad * 2;
    for (int k = 0; k < napps && py + (k + 1) * rh <= bottom; k++) {
        int ry = py + k * rh;
        const struct uimg *im = icon_get(APP[k].icon, ai);
        if (im) ugfx_blit_alpha(s, px, ry + (rh - ai) / 2, im->w, im->h, im->px, im->w);
        int lx = px + ai + pad * 2, lw = px + pw - lx;
        if (detailed) {
            int ny = ry + (rh - 2 * ch) / 2;
            ugfx_draw_string_elided(s, lx, ny, lw, APP[k].name, fg, bg);
            ugfx_draw_string_elided(s, lx, ny + ch, lw, APP[k].desc, dim, bg);
        } else {
            ugfx_draw_string_elided(s, lx, ry + (rh - ch) / 2, lw, APP[k].name, fg, bg);
        }
    }
}

// --- Appearance > Transparency's sample (mockup T1) ---------------------
//
// The taskbar, Start, a menu and a window over the wallpaper, each at the
// opacity and glass its own settings stage -- so a slider is seen moving
// before Apply. A frosted pane blurs what is under it at the compositor's
// radius (wm_glass.c); "wallpaper" has only wallpaper under it here, so
// it reads as frosted. The window is the FOCUSED one: "inactive" leaves it
// solid, which is what that choice does to it.

static uint32_t *g_glass_buf;   // a backdrop: the surface's size, its coordinates
static int g_glass_w, g_glass_h;

static int stage_pct(const char *name, int dflt) {
    char v[SETTING_ABI_VALUE_MAX];
    const char *s = page_value(name, v, sizeof v);
    int p = s[0] ? atoi(s) : dflt;
    return p < 1 ? dflt : p > 100 ? 100 : p;
}

static void glass_pane(struct ugfx_surface *s, int x, int y, int w, int h, int r,
                       uint32_t tint, int alpha, int frosted) {
    if (alpha >= 255) { uui_fill_round_rect(s, x, y, w, h, r, tint); return; }
    const uint32_t *b = 0;
    if (frosted && g_glass_buf) {
        int br = ugfx_char_h() < 4 ? 4 : ugfx_char_h();
        ugfx_blur_rect(s, x, y, w, h, br, g_glass_buf);
        b = g_glass_buf;
    }
    uui_backdrop_round_rect(s, x, y, w, h, r, b, tint, (uint8_t)alpha);
}

void preview_glass(struct ugfx_surface *s, int x, int y, int w, int h) {
    if (g_glass_w != s->w || g_glass_h != s->h) {
        free(g_glass_buf);
        g_glass_buf = malloc((size_t)s->w * (size_t)s->h * 4);
        g_glass_w = g_glass_buf ? s->w : 0;
        g_glass_h = g_glass_buf ? s->h : 0;
    }
    int on = staged_is("desktop.transparency", "on");
    static const char *const PCT[] = { "desktop.transparency.taskbar", "desktop.transparency.start",
                                       "desktop.transparency.menus",
                                       "desktop.transparency.window.opacity" };
    static const char *const KIND[] = { "desktop.transparency.taskbar.glass",
                                        "desktop.transparency.start.glass",
                                        "desktop.transparency.menus.glass",
                                        "desktop.transparency.window.glass" };
    static const int DFLT[] = { 75, 85, 85, 85 };   // wm_glass.c's
    int a[4], fr[4];
    for (int k = 0; k < 4; k++) {
        a[k] = on ? stage_pct(PCT[k], DFLT[k]) * 255 / 100 : 255;
        fr[k] = !staged_is(KIND[k], "clear");
    }
    int wins_title = on && (staged_is("desktop.transparency.windows", "titlebars") ||
                            staged_is("desktop.transparency.windows", "all"));
    int wins_body = on && staged_is("desktop.transparency.windows", "all");

    int ch = ugfx_char_h(), r = utheme_radius(UTHEME_R_POPUP);
    desktop_backdrop(s, &g_pv_glass, 0, x, y, w, h);
    int bar = ch * 2, top = y + ch / 2, room = h - bar - ch;

    // The window, behind the rest.
    int wx = x + w * 2 / 5, wy = top, ww = w / 2, wh = room * 4 / 5, tb = utheme_titlebar_h();
    int rw = utheme_radius(UTHEME_R_WINDOW);
    glass_pane(s, wx, wy, ww, tb + rw, rw, MINI_TITLE_ON, wins_title ? a[3] : 255, fr[3]);
    glass_pane(s, wx, wy + tb, ww, wh - tb, 0, UTHEME_WINDOW_BG, wins_body ? a[3] : 255, fr[3]);
    ugfx_draw_string_clipped(s, wx + ch / 2, wy + (tb - ch) / 2, ww - ch, "Notepad", 0xFFFFFF, UGFX_TRANSPARENT);
    ugfx_draw_string_clipped(s, wx + ch / 2, wy + tb + ch / 2, ww - ch, "Terve vaan!", UTHEME_TEXT, UGFX_TRANSPARENT);

    // Start, at the left, with a few of its apps.
    int sx = x + ch / 2, sw = w / 3, sh = room;
    glass_pane(s, sx, top, sw, sh, r, MINI_TASKBAR, a[1], fr[1]);
    ugfx_draw_string_clipped(s, sx + ch / 2, top + ch / 2, sw - ch, "Start", 0xFFFFFF, UGFX_TRANSPARENT);
    static const char *const APPS[] = { "files", "notepad", "calculator", "browser", "charmap", "diskmark" };
    int ip = ch * 2, gap = (sw - 3 * ip) / 4;
    for (int k = 0; k < 6; k++) {
        const struct uimg *ic = icon_get(APPS[k], ip);
        int ix = sx + gap + (k % 3) * (ip + gap), iy = top + ch * 2 + (k / 3) * (ip + ch / 2);
        if (ic && iy + ip < top + sh) ugfx_blit_alpha(s, ix, iy, ic->w, ic->h, ic->px, ic->w);
    }

    // A menu over the window's edge.
    int row, air;
    uui_menu_spacing_metrics(0, &row, &air);
    int mw = ch * 8, mx = wx - mw / 3, my = top + room * 3 / 5, mh = 2 * air + 3 * row;
    if (my + mh > y + h - bar) my = y + h - bar - mh - 2;
    glass_pane(s, mx, my, mw, mh, r, uui_popup_bg(), a[2], fr[2]);
    static const char *const ROWS[] = { "New", "Refresh", "Sort by" };
    for (int k = 0; k < 3; k++)
        ugfx_draw_string_clipped(s, mx + air + ch, my + air + k * row + (row - ch) / 2, mw - 2 * air - ch,
                                 ROWS[k], UTHEME_TEXT, UGFX_TRANSPARENT);

    // The taskbar along the bottom.
    glass_pane(s, x, y + h - bar, w, bar, 0, MINI_TASKBAR, a[0], fr[0]);
    ugfx_draw_string(s, x + ch / 2, y + h - bar + (bar - ch) / 2, "Start", 0xFFFFFF, UGFX_TRANSPARENT);
    uapp_logf_layout("settings: glass on %d taskbar %d start %d menus %d window %d\n",
                     on, a[0], a[1], a[2], a[3]);
}

// --- the table -----------------------------------------------------------

// desktop.start.layout: Start over the taskbar -- the panel, its folders beside
// their apps; or the column, a submenu open beside it (start_cascade.c).
static void startlayout_tile(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    static const char *const ROW[] = { "cat-all", "folder-documents", "settings", "help" };
    static const char *const APP[] = { "calculator", "files", "notepad", "terminal" };
    int menu = !strcmp(choice_word(ctx, i), "menu"), ch = ugfx_char_h(), pad = ch / 4, is = ch * 3 / 4;
    struct mini_tb t = { .btn = MINI_THREE, .n = 0, .active = -1, .start_lit = 1 };
    mini_tb_staged(&t);
    int top = mini_tb_strip(s, x, y, w, h, ch * 3 / 2), rh = is + pad;
    mini_tb_draw(s, x, top, w, ch * 3 / 2, &t);
    uint32_t bg = uui_popup_bg(), ink = ugfx_blend(UTHEME_TEXT, bg, 150);
    int cw = w * 3 / 8, mh = 4 * rh + 2 * pad, mx = x + pad, my = top - mh - (menu ? 0 : pad);
    int second = mx + cw + (menu ? 0 : -1);
    uui_popup_card(s, mx, my, menu ? cw : 2 * cw, mh);
    int up = menu ? rh : 0;   // the submenu starts at its row and runs up
    if (menu) uui_popup_card(s, second, my - up, cw, mh);
    else ugfx_fill_rect(s, second, my + 1, 1, mh - 2, UTHEME_SEPARATOR);
    for (int k = 0; k < 4; k++) {
        int ry = my + pad + k * rh;
        if (!k) uui_fill_round_rect(s, mx + 2, ry - pad / 2, cw - 4, rh, ch / 5, UTHEME_SELECTION);
        for (int col = 0; col < 2; col++) {
            int cx = (col ? second : mx) + pad + 1, cy = ry - (col ? up : 0);
            const struct uimg *im = icon_get(col ? APP[k] : ROW[k], is);
            if (im) ugfx_blit_alpha(s, cx, cy, im->w, im->h, im->px, im->w);
            ugfx_fill_rect(s, cx + is + pad, cy + is / 2 - 1, cw / 2 - pad, 2, !col && !k ? UTHEME_SELECTION_TEXT : ink);
        }
    }
}

static const struct {
    const char *word;
    void (*paint)(struct ugfx_surface *, int, int, int, int, int, void *);
} PAINTERS[] = {
    { "cursor", cursor_tile },
    { "picture", picture_tile },
    { "live", live_tile },
    { "colour", colour_tile },
    { "saver", saver_tile },
    { "font", font_tile },
    { "fontmono", fontmono_tile },
    { "winmove", winmove_tile },
    { "winresize", winresize_tile },
    { "minimize", minimize_tile },
    { "seethrough", seethrough_tile },
    { "theme", theme_tile },
    { "placement", placement_tile },
    { "iconsize", iconsize_tile },
    { "menuspacing", menuspacing_tile },
    { "titlebar", titlebar_tile },
    { "corners", corners_tile },
    { "tbbuttons", tbbuttons_tile },
    { "tbalign", tbalign_tile },
    { "tbcombine", tbcombine_tile },
    { "tbedge", tbedge_tile },
    { "tbvis", tbvis_tile },
    { "tbattn", tbattn_tile },
    { "startbutton", startbutton_tile },
    { "startpos", startpos_tile },
    { "startlist", startlist_tile },
    { "startlayout", startlayout_tile },
};

void preview_attach(struct slot *sl, int idx) {
    sl->gallery.draw_tile = 0;
    sl->gallery.ctx = sl;
    // g_name is "<ns>.<name>"; the text file is named the same way.
    const char *name = g_name[idx];
    size_t nl = strlen(g_ns[idx]);
    if (nl && !strncmp(name, g_ns[idx], nl) && name[nl] == '.') name += nl + 1;
    char word[16];
    if (!uschema_text_word(g_ns[idx], name, SETTING_TEXT_KEY_PREVIEW, word, sizeof word)) return;
    for (unsigned p = 0; p < sizeof PAINTERS / sizeof PAINTERS[0]; p++)
        if (!strcmp(word, PAINTERS[p].word)) sl->gallery.draw_tile = PAINTERS[p].paint;
    // Seven savers on a page half as wide as the wallpapers': smaller
    // cards, four across, under the monitor that shows the chosen one big.
    if (!strcmp(word, "saver")) sl->gallery.min_w = ugfx_char_h() * 8;
    // A theme is a window: four across keeps a card near the screen's
    // shape, where two stretched one into a strip.
    if (!strcmp(word, "theme")) sl->gallery.min_w = ugfx_char_h() * 8;
    // Five effects across one card (mockup A).
    if (!strcmp(word, "minimize")) sl->gallery.min_w = ugfx_char_h() * 6;
    if (!strcmp(word, "font") || !strcmp(word, "fontmono")) font_labels(sl);
    // Real sizes: a 64 px icon and seven rows of a menu do not fit the
    // default tile. Corners: five across, the preset row and Custom.
    int ch = ugfx_char_h();
    if (!strcmp(word, "iconsize")) sl->gallery.tile_h = ICONS_TILE_H;
    if (!strcmp(word, "menuspacing")) sl->gallery.tile_h = ch * 9;
    // Real bars: three across, two bars and a strip of window below.
    if (!strcmp(word, "titlebar")) { sl->gallery.min_w = ch * 11; sl->gallery.tile_h = ch * 6 + ch / 2; }
    if (!strcmp(word, "corners")) { sl->gallery.min_w = ch * 8; sl->gallery.tile_h = ch * 6; }
    // The panel's cards: a strip wide enough for three labelled buttons;
    // Combine stacks two desktops, the app list holds a menu.
    if (!strncmp(word, "tb", 2) || !strncmp(word, "start", 5)) {
        sl->gallery.min_w = ch * 16;
        sl->gallery.tile_h = ch * 5;
    }
    if (!strcmp(word, "tbcombine")) sl->gallery.tile_h = ch * 7;
    if (!strcmp(word, "startlist")) sl->gallery.tile_h = ch * 12;
    if (!strcmp(word, "startlayout")) sl->gallery.tile_h = ch * 8;
    if (!strcmp(word, "placement")) {
        struct query_display d;
        memset(&d, 0, sizeof d);
        if (sys_query_record(QUERY_DISPLAY, 0, &d, sizeof d) > 0 && d.width && d.height) {
            g_scr_w = (int)d.width;
            g_scr_h = (int)d.height;
        }
        sl->gallery.tile_h = ch * 6;
    }
}
