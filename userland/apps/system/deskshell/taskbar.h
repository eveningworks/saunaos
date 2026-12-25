#ifndef DESKSHELL_TASKBAR_H
#define DESKSHELL_TASKBAR_H

// THE TASKBAR'S BUTTONS, PINS AND START BUTTON (docs/design/deskshell-design.md,
// "The taskbar (stage 4)"), laid out (taskbar_layout.c) and drawn
// (taskbar_draw.c) on the strip's surface (bar.c), which takes the pointer
// over them; the tray at its far end is tray.c's. Moved from toywm's
// wm_taskbar.c and wm_render.c whole, the pixels included: toywm keeps the
// band, the ground under the surface, the work area, and everything a
// button's click does to a window.
//
// EVERYTHING HERE IS IN THE BAND'S COORDINATES, its corner 0,0. A button's x
// and w are ALONG the strip (x on a row, y on a column), and along the strip a
// band's coordinates are the screen's: a row's band starts at x 0, a column's
// at y 0, wherever auto-hide has slid it.
//
// ONE LAYOUT FOR EVERY COMBINATION of the settings -- labelled or icon
// buttons, left or centred, Start left or centred, any edge, the wide side
// strip's rows, the floating panel -- recomputed on every call rather than
// cached, so the drawing, the hit tests and `diag start taskbar` cannot see
// two different strips. It is Windows' behaviour: buttons take their natural
// width while they fit, SHRINK toward a font-derived floor as more windows
// open, and once even the floor will not fit, windows of one app COLLAPSE into
// one button carrying a count (`desktop.taskbar.combine` moves that point).
// Past it, the buttons that do not fit go behind an OVERFLOW button at the end
// of the row. Grouping is by the view's `group` (toywm's taskbar_same_app()).

#include <stdint.h>
#include "base/uwinview.h"
#include "ui/ugfx.h"
#include "ui/ustrip.h"
#include "ui/ustyle.h"

struct gui_app;

// A labelled button's padding either side, and the gap between its icon and
// label: the layout reserves what the drawing uses. At 100%, scaled.
#define TB_PAD      USTRIP_PAD
#define TB_ICON_GAP USTRIP_ICON_GAP
#define TB_GAP      ugfx_px(4)
#define TB_ICON_MAX ugfx_px(32)   // the 64 px masters stay sharp to 200%
#define TB_LABEL_MAX_CHARS 14     // what a labelled button budgets for a title
#define TB_START_LABEL "Start"
#define TB_START_ICON  "start"

// --- what the compositor told (bar.c) ---------------------------------------------

struct tb_told {
    int ok;                  // WIN_EV_SHELL_BAR heard
    int w, h, x, y;          // the band, and its place on the screen
    uint32_t mods;           // the edge, WIN_BAR_*, the panel's insets
    int strip_ok;            // WIN_EV_SHELL_STRIP heard
    int bar_h, col_w;        // the bar's thickness, the side strip's width (scaled)
    uint32_t strip;          // WIN_STRIP_*
};
extern struct tb_told tb_told;

// --- the settings it reads (taskbar_layout.c) --------------------------------------

enum tb_start_mode { TB_START_TEXT, TB_START_ICON_ONLY, TB_START_BOTH };
enum tb_combine { TB_COMBINE_FULL, TB_COMBINE_ALWAYS, TB_COMBINE_NEVER };
enum tb_attn_look { TB_ATTN_FLASH, TB_ATTN_STAY, TB_ATTN_KEEP, TB_ATTN_OFF };
enum tb_attn_colour { TB_ATTN_AMBER, TB_ATTN_ACCENT, TB_ATTN_RED };

struct tb_conf {
    int icons;                       // `desktop.taskbar.buttons` icons
    enum tb_combine combine;
    int align_center, start_center;  // `desktop.taskbar.align`, `desktop.start.position`
    int dark;                        // `desktop.taskbar.theme`
    enum tb_start_mode start_mode;   // `desktop.start.button`
    enum tb_attn_look attn_look;     // `desktop.taskbar.attention`
    enum tb_attn_colour attn_colour;
    int anim;                        // `desktop.animations`: a dropped button glides
    int shadows;                     // `desktop.shadows`: a dragged button's
};
extern struct tb_conf tb_conf;
// Read them again; 1 when anything the strip shows changed.
int tb_conf_read(void);

// The strip's colours, toywm's ground's too (ui/ustrip.h).
const struct ustrip_palette *tb_palette(void);

// --- the geometry -------------------------------------------------------------------

int tb_edge(void);       // WIN_BAR_EDGE(): 0 bottom, 1 top, 2 left, 3 right
int tb_vertical(void);
int tb_floating(void);   // the panel stands off the band's edges (and is round)
int tb_icons_only(void);
int tb_rows(void);       // a wide column of labelled rows
int tb_bar_h(void);

// The panel inside the band, and a button's box across it (y/h on a row,
// x/w on a column; on a column btn_h is a button's length along it).
struct tb_geom {
    int px, py, pw, ph, radius;
    int btn_y, btn_h, btn_x, btn_w, btn_r;
};
void tb_geom(struct tb_geom *g);
// The band's slice from `pos` for `len` along the strip.
void tb_slice(int pos, int len, int *x, int *y, int *w, int *h);
int  tb_along(int x, int y);
int  tb_icon_size(void);
int  tb_pill_h(void);

// --- the buttons --------------------------------------------------------------------

struct tb_button {
    const char *icon;             // a name in the icon theme, or NULL
    int x, w;                     // along the strip
    int first;                    // the row a click acts on (a group's in front), -1 a pin
    int count;                    // the windows it stands for
    int elided;                   // the label was cut short to fit
    uint32_t key;                 // the open_seq it starts with, or a pin's own: what a drag follows
    int dragging;                 // under the pointer in a drag; x follows it
    int above;                    // a window it stands for is Always on Top: the pin
    char label[32];
    const struct gui_app *pin_app;   // a pinned app with no window
    int pinned;                   // a pin, or a window of a pinned app
    int progress, permille, app_badge;
    int attention;
    uint64_t attention_ns;
};

// The face a window's button is drawn with, NULL when the theme has none.
const struct ustyle_face *tb_button_face(int focused, int hovered, int pressed);
// The face's weight made the current font; what was, to put back.
const struct ugfx_font *tb_face_font(const struct ustyle_face *f);

// Lays the strip out into `*b`, grown to fit. Returns how many.
int tb_layout(struct tb_button **b, int *cap);
// After the last layout: the windows behind the overflow button (their
// open_seqs in strip order), and the button itself (0: there is none).
int tb_hidden(const uint32_t **seqs);
int tb_overflow(int *x, int *w);
void tb_overflow_label(char *buf, int cap, int hidden);
struct tb_ovf_metrics { int w, pad, k, v, gap; };
void tb_overflow_metrics(struct tb_ovf_metrics *m);
// The Start button's box, and its hit rect (to the band's corner when it is
// the first thing on the strip); its width; its mark's place, or NULL for the word.
void tb_start_box(int *x, int *y, int *w, int *h);
void tb_start_hit(int *x, int *y, int *w, int *h);
const struct uimg *tb_start_icon(int *x, int *y, int *size);
// A button's box when it is at `pos` along the strip.
void tb_button_box(const struct tb_button *b, int pos, int *x, int *y, int *w, int *h);
int tb_pin_rect(const struct tb_button *b, int pos, int *px, int *py, int *size);
int tb_badge_rect(const struct tb_button *b, int pos, int *bx, int *by, int *bw, int *bh, char *num, int cap);
int tb_progress_rect(const struct tb_button *b, int pos, int *px, int *py, int *pw, int *ph);
int tb_number_rect(const struct tb_button *b, int index, int pos, int *bx, int *by, int *bw, int *bh);
// The busy sweep's segment inside a progress bar, at `now_ns`.
void tb_busy_segment(int px, int pw, uint64_t now_ns, int *sx, int *sw);
// Is an attention mark set at `since_ns` drawn lit at `now_ns`: flashing,
// then lit; and ms to the next flash edge (-1 none).
int tb_attention_lit(uint64_t since_ns, uint64_t now_ns);
int tb_attention_next_ms(uint64_t since_ns, uint64_t now_ns);
// The view's row a button's window is, by open_seq; -1 gone.
int tb_row_of(uint32_t seq);
// The app a row's window was started from (its entry), or NULL.
const struct gui_app *tb_entry_of(int row);

// --- the press, the drag and the glide (bar.c) --------------------------------------

struct tb_drag {
    int armed, dragging;
    uint32_t key;
    int press_x, press_y;   // in the band
    int grab_dx;            // the pointer along, less the button's x, at the press
    int mx;                 // the pointer along now
};
extern struct tb_drag tb_drag;
// A drag in flight moves the dragged button to the pointer and the others aside.
void tb_apply_drag(struct tb_button *out, int count);
// Where button `b` is DRAWN this frame: glided to its layout x.
int tb_draw_x(const struct tb_button *b, uint64_t now_ns);
int tb_gliding(void);
uint32_t tb_glide_frames(void);
void tb_glide_frame_done(void);

// What the pointer is over: a row index (a group's front), TB_HOVER_START,
// TB_HOVER_OVERFLOW, TB_HOVER_PIN(registry index), or -1.
#define TB_HOVER_START    (-2)
#define TB_HOVER_OVERFLOW (-3)
#define TB_HOVER_PIN(reg) (-16 - (reg))
extern int tb_hover;
extern int tb_ovf_armed;
extern int tb_start_up;   // Start's menu is up: its button is lit

// --- the drawing (taskbar_draw.c) ---------------------------------------------------

// The strip into `s` (the band's size): `ground` is what nothing drawn is,
// black or white -- drawn twice, for its alpha (ugfx_unmix()).
void tb_draw(struct ugfx_surface *s, uint64_t now_ns);

#endif
