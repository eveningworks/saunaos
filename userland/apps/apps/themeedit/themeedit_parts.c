// The Theme Editor's Parts page: a part's states as cards, one of them
// enlarged, and its layers -- or a size -- in the inspector.
//
// THE THEME'S TEXT IS WHAT IS EDITED (ui/ustyle_edit.h): a change writes a
// line, and the style is read from the text again before the next thing
// drawn with it, however many changes a drag made since (parts_flush()).
//
// A FIELD IS READ BY COMPARING IT with the layer it shows (pull()), whoever
// said something changed: a number typed is taken when the focus leaves its
// field, and that is heard with the NEXT control's press.
#include "themeedit_internal.h"
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "base/ufiletype.h"
#include "base/ugrow.h"
#include "ui/ugfx.h"
#include "ui/ustyle_edit.h"
#include "ui/uui_checkbox.h"
#include "ui/uui_colourbutton.h"
#include "ui/uui_dropdown.h"
#include "ui/uui_gallery.h"
#include "ui/uui_label.h"
#include "ui/uui_orderlist.h"
#include "ui/uui_primitives.h"
#include "ui/uui_sbar.h"
#include "ui/uui_spinbox.h"
#include "ui/uui_textbox.h"

#define SCALES 5   // ustyle_scale_step()'s
#define LAYERS_DRAWN 16   // the engine's own limit

static struct ustyle_doc g_doc, g_doc_orig;
static char g_dir[UTHEME_PATH_MAX];     // the theme's pictures
static int g_stale;

static int g_part, g_metric = -1;       // what is shown: an index into ustyle_parts, or a size
static unsigned g_state;
static struct ulayer g_layer[ULAYER_MAX];   // the shown line's, as the file has them: the first painted first
static int g_n, g_cur;                  // g_n is 0 when the line is not the theme's, or no line at all
static int g_given;

// A line taken out by the check box, put back by it.
static char g_stash_key[64], *g_stash;

static struct uui_item *g_part_view, *g_parts_page;
static struct uui_gallery g_states;
static struct uui_custom *g_big;
static struct uui_checkbox *g_given_box, *g_own[SCALES];
static struct uui_orderlist *g_list;
static struct uui_button *g_add, *g_remove;
static struct uui_dropdown *g_kind, *g_corner_shape, *g_name;
static struct uui_spinbox *g_inset, *g_corner, *g_at[4], *g_nudge, *g_px[SCALES];
static struct uui_colourbutton *g_colour[ULAYER_COLOURS];
static struct uui_label *g_title, *g_name_l, *g_at_l, *g_colour_l[ULAYER_COLOURS], *g_line_l;
static struct uui_textbox *g_line;
enum { R_KIND, R_INSET, R_CORNER, R_NAME, R_AT, R_AT2, R_NUDGE, R_C0, ROWS = R_C0 + ULAYER_COLOURS };
static const char *const ROW_NAME[ROWS] = { "r_kind", "r_inset", "r_corner", "r_name", "r_at", "r_at2", "r_nudge",
                                            "r_c0", "r_c1", "r_c2", "r_c3", "r_c4" };
static struct uui_item *g_row[ROWS];

static const struct ustyle_part_info *shown(void) { return &ustyle_parts[g_part]; }

static struct uui_spinbox *const *const SPINS[] = {
    &g_inset, &g_corner, &g_nudge, &g_at[0], &g_at[1], &g_at[2], &g_at[3], &g_px[0], &g_px[1], &g_px[2], &g_px[3], &g_px[4],
};
#define NSPINS (int)(sizeof SPINS / sizeof SPINS[0])

// A number typed and not taken yet is a change too: Save must not be greyed over it.
static int typing(void) {
    for (int i = 0; i < NSPINS; i++)
        if (atoi(uui_textbox_text(&(*SPINS[i])->field)) != (*SPINS[i])->value) return 1;
    return 0;
}

static void commit_spins(void) {
    for (int i = 0; i < NSPINS; i++) if (*SPINS[i]) uui_spinbox_commit(*SPINS[i]);
}

// --- the theme's text --------------------------------------------------------

// The names of its lines, asked for by every row of the list and every card.
static struct { char (*name)[64]; int n, cap, read; } g_lines;
static void keep_name(void *ctx, const char *name) {
    (void)ctx;
    if (!UGROW(g_lines.name, g_lines.cap, g_lines.n + 1)) return;
    strlcpy(g_lines.name[g_lines.n++], name, sizeof g_lines.name[0]);
}
static int has_part(const char *key) {
    if (!g_lines.read) {
        g_lines.n = 0;
        g_lines.read = 1;
        ustyle_doc_names(&g_doc, "parts", keep_name, 0);
    }
    for (int i = 0; i < g_lines.n; i++) if (!strcmp(g_lines.name[i], key)) return 1;
    return 0;
}

void parts_loaded(void) {
    const char *src = ustyle_source(g_edit.style);
    ustyle_doc_set(&g_doc, src);
    ustyle_doc_set(&g_doc_orig, src);
    strlcpy(g_dir, ustyle_dir(g_edit.style), sizeof g_dir);
    g_stale = g_lines.read = 0;
    // The last theme's layer and size are not this one's: a commit before the
    // page is shown again would write them into it.
    g_metric = -1;
    g_n = 0;
    commit_spins();
    free(g_stash);
    g_stash = 0;
}

void parts_saved(void) { ustyle_doc_set(&g_doc_orig, g_doc.text); }
int  parts_dirty(void) { return typing() || strcmp(g_doc.text, g_doc_orig.text) != 0; }

void parts_flush(void) {
    if (!g_stale) return;
    g_stale = 0;
    int bad = 0;
    g_edit.style = ustyle_work(g_doc.text, g_dir, &bad);
}

static int put(const char *section, const char *key, const char *value) {
    if (!ustyle_doc_put(&g_doc, section, key, value)) return 0;
    g_stale = 1;
    g_lines.read = 0;
    return 1;
}

static int has_size(const char *key) {
    char *v = ustyle_doc_get(&g_doc, "metrics", key);
    free(v);
    return v != 0;
}

int parts_drawn(int part) {
    char key[64];
    for (unsigned s = 0; s < USTYLE_STATES; s++) {
        ustyle_line_key(ustyle_parts[part].part, s, key, sizeof key);
        if (has_part(key)) return 1;
    }
    return 0;
}

int parts_size_given(int metric) { return has_size(ustyle_metric_key((enum ustyle_metric)metric, 0, 0)); }

// The state whose line draws `state`: itself, one it falls back to, or -1.
static int drawn_by(enum ustyle_part p, unsigned state) {
    char key[64];
    for (;;) {
        ustyle_line_key(p, state, key, sizeof key);
        if (has_part(key)) return (int)state;
        if (!state || (state == USTYLE_CHECKED && ustyle_says_on(p))) return -1;
        state = (unsigned)ustyle_stand_in(state);
    }
}

// --- drawing a part ------------------------------------------------------------

// How big a part is on its own, what is written on it, what is under it and
// what its `face` is: the controls that draw them know, and nobody else.
enum box { B_LABEL, B_CHECK, B_RADIO, B_ARROW, B_SPIN, B_SCROLL, B_THUMB, B_TRACK, B_CAPTION, B_PANEL, B_LINE, B_GROOVE,
           B_SLIDER, B_BAR, B_GLYPH, B_BAND, B_SIDE };
struct sample { uint8_t box; const char *label; uint32_t face, ink, ground; };
#define ROLE(f) UUI_ROLE(f)
#define TEXT ROLE(text)
#define PAGE ROLE(panel_bg)
#define CTL  ROLE(control_bg)
static const struct sample SAMPLE[USTYLE_PART_COUNT] = {
    [USTYLE_BUTTON] = { B_LABEL, "Button", CTL, TEXT, PAGE },
    [USTYLE_BUTTON_DEFAULT] = { B_LABEL, "OK", ROLE(accent), ROLE(accent_text), PAGE },
    [USTYLE_FIELD] = { B_LABEL, "Some text", ROLE(field_bg), TEXT, PAGE },
    [USTYLE_CHECKBOX] = { B_CHECK, 0, ROLE(field_bg), TEXT, PAGE },
    [USTYLE_RADIO] = { B_RADIO, 0, ROLE(field_bg), TEXT, PAGE },
    [USTYLE_SWITCH] = { B_CHECK, 0, ROLE(field_bg), TEXT, PAGE },
    [USTYLE_SEGMENT] = { B_LABEL, "Week", CTL, TEXT, PAGE },
    [USTYLE_TOOL] = { B_LABEL, "Copy", ROLE(chrome), TEXT, ROLE(chrome) },
    [USTYLE_FOCUS] = { B_LABEL, "Button", ROLE(accent), TEXT, PAGE },
    [USTYLE_DROPDOWN_ARROW] = { B_ARROW, 0, CTL, TEXT, ROLE(field_bg) },
    [USTYLE_SPIN_UP] = { B_SPIN, 0, CTL, TEXT, ROLE(field_bg) },
    [USTYLE_SPIN_DOWN] = { B_SPIN, 0, CTL, TEXT, ROLE(field_bg) },
    [USTYLE_SLIDER_TRACK] = { B_GROOVE, 0, CTL, TEXT, PAGE },
    [USTYLE_SLIDER_THUMB] = { B_SLIDER, 0, CTL, TEXT, PAGE },
    [USTYLE_PROGRESS] = { B_BAR, 0, ROLE(field_bg), TEXT, PAGE },
    [USTYLE_PROGRESS_BAR] = { B_BAR, 0, ROLE(accent), TEXT, PAGE },
    [USTYLE_SCROLL_TRACK] = { B_TRACK, 0, CTL, TEXT, PAGE },
    [USTYLE_SCROLL_THUMB] = { B_THUMB, 0, CTL, TEXT, PAGE },
    [USTYLE_SCROLL_UP] = { B_SCROLL, 0, CTL, TEXT, PAGE },
    [USTYLE_SCROLL_DOWN] = { B_SCROLL, 0, CTL, TEXT, PAGE },
    [USTYLE_SCROLL_LEFT] = { B_SCROLL, 0, CTL, TEXT, PAGE },
    [USTYLE_SCROLL_RIGHT] = { B_SCROLL, 0, CTL, TEXT, PAGE },
    [USTYLE_ROW] = { B_LABEL, "Documents", ROLE(field_bg), TEXT, ROLE(field_bg) },
    [USTYLE_LIST] = { B_PANEL, 0, ROLE(field_bg), TEXT, ROLE(field_bg) },
    [USTYLE_HEADER] = { B_LABEL, "Name", CTL, TEXT, PAGE },
    [USTYLE_TAB] = { B_LABEL, "General", PAGE, TEXT, PAGE },
    [USTYLE_TAB_LINE] = { B_LINE, 0, PAGE, TEXT, PAGE },
    [USTYLE_GROUP] = { B_PANEL, 0, ROLE(card_bg), TEXT, PAGE },
    [USTYLE_STATUS] = { B_LABEL, "4 items", ROLE(bar_bg), TEXT, ROLE(bar_bg) },
    [USTYLE_TOOLTIP] = { B_LABEL, "A tooltip", ROLE(tooltip_bg), ROLE(tooltip_text), PAGE },
    [USTYLE_MENU] = { B_PANEL, 0, ROLE(window_bg), TEXT, PAGE },
    [USTYLE_MENU_TITLE] = { B_LABEL, "File", ROLE(bar_bg), TEXT, ROLE(bar_bg) },
    [USTYLE_MENU_ITEM] = { B_LABEL, "Open...", ROLE(window_bg), TEXT, ROLE(window_bg) },
    [USTYLE_MENU_RULE] = { B_LINE, 0, ROLE(window_bg), TEXT, ROLE(window_bg) },
    [USTYLE_MENU_CHECK] = { B_GLYPH, 0, ROLE(window_bg), TEXT, ROLE(window_bg) },
    [USTYLE_MENU_ARROW] = { B_GLYPH, 0, ROLE(window_bg), TEXT, ROLE(window_bg) },
    [USTYLE_WINDOW] = { B_PANEL, 0, ROLE(window_bg), TEXT, PAGE },
    [USTYLE_CAPTION_MIN] = { B_CAPTION, 0, CTL, TEXT, ROLE(titlebar) },
    [USTYLE_CAPTION_MAX] = { B_CAPTION, 0, CTL, TEXT, ROLE(titlebar) },
    [USTYLE_CAPTION_RESTORE] = { B_CAPTION, 0, CTL, TEXT, ROLE(titlebar) },
    [USTYLE_CAPTION_CLOSE] = { B_CAPTION, 0, CTL, TEXT, ROLE(titlebar) },
    [USTYLE_TASKBAR] = { B_BAND, 0, CTL, TEXT, PAGE },
    [USTYLE_TASK_BUTTON] = { B_LABEL, "Notepad", CTL, TEXT, CTL },
    [USTYLE_TASK_PIN] = { B_LABEL, "Files", CTL, TEXT, CTL },
    [USTYLE_START_BUTTON] = { B_LABEL, "Start", CTL, TEXT, CTL },
    [USTYLE_TRAY] = { B_LABEL, "12:34", CTL, TEXT, CTL },
    [USTYLE_START_SIDE] = { B_SIDE, 0, ROLE(accent), TEXT, ROLE(window_bg) },
};

// With the edited theme pushed: its sizes are the ones asked for.
static void sample_size(enum ustyle_part p, int *w, int *h) {
    const struct sample *m = &SAMPLE[p];
    int ch = ugfx_char_h(), cw = ugfx_char_w(), bar = ustyle_metric(USTYLE_M_SCROLLBAR, uui_sbar_width());
    int frame = ustyle_metric(USTYLE_M_FIELD_FRAME, 1);
    *w = cw * 14;
    *h = ch * 3;
    switch ((enum box)m->box) {
    case B_LABEL:   *w = ugfx_text_width(m->label) + cw * 4; *h = utheme_control_h(); break;
    case B_CHECK:   *w = *h = ustyle_metric(USTYLE_M_CHECKBOX, ch); break;
    case B_RADIO:   *w = *h = ustyle_metric(USTYLE_M_RADIO, ch); break;
    case B_ARROW:   *w = ustyle_metric(USTYLE_M_ARROW, ch); *h = utheme_control_h() - 2 * frame; break;
    case B_SPIN:    *w = ustyle_metric(USTYLE_M_ARROW, ch); *h = (utheme_control_h() - 2 * frame) / 2; break;
    case B_SCROLL:  *w = *h = bar; break;
    case B_THUMB:   *w = bar; *h = bar * 3; break;
    case B_TRACK:   *w = bar; *h = bar * 4; break;
    case B_CAPTION: *w = ustyle_metric(USTYLE_M_CAPTION_W, ch * 2); *h = ustyle_metric(USTYLE_M_CAPTION_H, ch * 2); break;
    case B_PANEL:   break;
    case B_LINE:    *h = ch / 2; break;
    case B_GROOVE:  *h = ugfx_px(4); break;
    case B_SLIDER:  *w = ustyle_metric(USTYLE_M_SLIDER_W, ch); *h = ustyle_metric(USTYLE_M_SLIDER_H, ch); break;
    case B_BAR:     *h = ch; break;
    case B_GLYPH:   *w = *h = ch; break;
    case B_BAND:    *w = cw * 20; *h = ch * 2; break;
    case B_SIDE:    *w = ustyle_metric(USTYLE_M_START_SIDE, ch * 3 / 2); *h = ch * 6; break;
    }
}

// The part, at (x, y) in the edited theme; 0, nothing drawn, when the control
// draws it itself in a way only it knows.
static int draw_part(struct ugfx_surface *s, enum ustyle_part p, unsigned state, int x, int y, int w, int h) {
    const struct sample *m = &SAMPLE[p];
    const struct utheme *t = &g_edit;
    uint32_t face = uui_color_resolve(m->face, 0), ink = uui_color_resolve(m->ink, 0);
    const struct ustyle_face *f = ustyle_face(p, state);
    if (!f) {
        if (state >= USTYLE_CHECKED) return 0;
        if (p == USTYLE_BUTTON || p == USTYLE_BUTTON_DEFAULT) uui_button_draw(s, x, y, w, h, m->label, face, ink, (enum uui_state)state);
        else if (p == USTYLE_FIELD) {
            uui_field_frame(s, x, y, w, h, face, t->outline, state == UUI_STATE_DISABLED);
            ugfx_draw_string_clipped(s, x + ugfx_char_w(), y + (h - ugfx_char_h()) / 2, w, m->label,
                                     state == UUI_STATE_DISABLED ? t->text_muted : ink, UGFX_TRANSPARENT);
        } else return 0;
        return 1;
    }
    ustyle_draw(s, f, x, y, w, h, face);
    ustyle_draw_label(s, f, x, y, w, h, m->label, ink);
    return 1;
}

static uint32_t ground_of(enum ustyle_part p) { return uui_color_resolve(SAMPLE[p].ground, 0); }

// --- the states, as cards --------------------------------------------------------

static unsigned g_card_state[USTYLE_STATES];
static char g_card_text[USTYLE_STATES][48];
static const char *g_card_label[USTYLE_STATES], *g_card_note[USTYLE_STATES];

static void draw_card(struct ugfx_surface *s, int i, int x, int y, int w, int h, void *ctx) {
    (void)ctx;
    enum ustyle_part p = shown()->part;
    parts_flush();
    utheme_push(&g_edit);
    ugfx_fill_rect(s, x, y, w, h, ground_of(p));
    struct ugfx_clip was;
    ugfx_clip_save(s, &was);
    ugfx_clip_intersect(s, x, y, w, h);
    int pw, ph;
    sample_size(p, &pw, &ph);
    if (pw > w - 4) pw = w - 4;       // a panel, a band: no picture of a size
    if (ph > h - 4) ph = h - 4;
    int drawn = draw_part(s, p, g_card_state[i], x + (w - pw) / 2, y + (h - ph) / 2, pw, ph);
    ugfx_clip_restore(s, &was);
    utheme_pop();
    if (!drawn) ugfx_fill_rect(s, x + w / 2 - ugfx_char_w(), y + h / 2, ugfx_char_w() * 2, 1, g_edit.text_muted);
}

static void fill_cards(void) {
    const struct ustyle_part_info *info = shown();
    char key[64];
    int n = 0, sel = 0;
    for (unsigned st = 0; st < USTYLE_STATES; st++) {
        ustyle_line_key(info->part, st, key, sizeof key);
        int own = has_part(key);
        if (!(info->states >> st & 1) && !own) continue;
        if (st == g_state) sel = n;
        g_card_state[n] = st;
        int by = drawn_by(info->part, st);
        g_card_label[n] = ustyle_state_label(info->part, st);
        g_card_note[n] = own ? "drawn" : by < 0 ? "not drawn" : g_card_text[n];
        if (by >= 0) snprintf(g_card_text[n], sizeof g_card_text[n], "as %s", ustyle_state_label(info->part, (unsigned)by));
        n++;
    }
    g_state = g_card_state[sel];
    g_states.labels = g_card_label;
    g_states.notes = g_card_note;
    g_states.count = n;
    g_states.selected = sel;
}

// --- one state, enlarged -----------------------------------------------------------

static void draw_big(struct ugfx_surface *s, const struct uui_custom *c) {
    enum ustyle_part p = shown()->part;
    int ch = ugfx_char_h(), pad = utheme_pad(), foot = utheme_control_h() + pad, area = c->h - foot;
    parts_flush();
    if (area < ch || c->w < ch) return;
    utheme_push(&g_edit);
    uint32_t ground = ground_of(p);
    int w, h, k = 0;
    sample_size(p, &w, &h);
    struct ugfx_surface part = { .w = w, .h = h, .pixels = w > 0 && h > 0 ? malloc((size_t)w * (size_t)h * sizeof(uint32_t)) : 0 };
    ugfx_fill_rect(s, c->x, c->y, c->w, area, g_edit.outline);
    ugfx_fill_rect(s, c->x + 1, c->y + 1, c->w - 2, area - 2, ground);
    if (part.pixels) {
        ugfx_fill_rect(&part, 0, 0, w, h, ground);
        int kx = (c->w - 2 * pad) / w, ky = (area - 2 * pad) / h;
        if (draw_part(&part, p, g_state, 0, 0, w, h)) k = kx < ky ? kx : ky;
        if (k > 16) k = 16;
    }
    int x0 = c->x + (c->w - w * k) / 2, y0 = c->y + (area - h * k) / 2;
    for (int y = 0; k > 0 && y < h; y++)
        for (int x = 0, n; x < w; x += n) {      // a run of one colour is one rect
            uint32_t v = part.pixels[y * w + x];
            for (n = 1; x + n < w && part.pixels[y * w + x + n] == v; n++) { }
            ugfx_fill_rect(s, x0 + x * k, y0 + y * k, n * k, k, v & 0xFFFFFF);
        }
    free(part.pixels);
    // At its own size, in two widths: a gradient or a picture shows its stretch.
    int fy = c->y + area + pad, right = c->x + c->w - 2;
    for (int i = 0; k > 0 && i < 2; i++) {
        int rw = i ? w : w * 7 / 4;
        if (rw > c->w / 4) rw = c->w / 4;         // the words beside them
        int rh = h < foot - pad ? h : foot - pad;
        right -= rw;
        ugfx_fill_rect(s, right - 2, fy, rw + 4, foot - pad, ground);
        draw_part(s, p, g_state, right, fy + (foot - pad - rh) / 2, rw, rh);
        right -= pad + 4;
    }
    utheme_pop();
    int ty = fy + (foot - pad - ch) / 2;
    char line[64];
    if (k > 1) snprintf(line, sizeof line, "Enlarged %d times", k);
    else strlcpy(line, k ? "At its own size" : "Not drawn by this theme", sizeof line);
    ugfx_draw_string_clipped(s, c->x, ty, right - c->x, line, utheme_current()->text_muted, UGFX_TRANSPARENT);
}

// --- the inspector -------------------------------------------------------------------

// A LAYOUT RUNS AT OPEN AND ON A RESIZE ONLY, so a row shown or hidden here
// is placed here: the page again, in the rect it has.
static void place(struct uui_item *page) {
    int x, y, w, h;
    page->ops->bounds(page->widget, &x, &y, &w, &h);
    if (w > 0 && h > 0) page->ops->set_geometry(page->widget, x, y, w, h);
}

// What a row's name can be: a glyph, a picture in the theme's folder, or another line.
static struct { char (*text)[64]; const char **ptr; int n, cap, ptr_cap; } g_names;
static void add_name(void *ctx, const char *name) {
    (void)ctx;
    if (!UGROW(g_names.text, g_names.cap, g_names.n + 1)) return;
    strlcpy(g_names.text[g_names.n++], name, sizeof g_names.text[0]);
}
static void add_line_name(void *ctx, const char *name) {
    char key[64];
    ustyle_line_key(shown()->part, g_state, key, sizeof key);
    if (!ustyle_doc_leads(&g_doc, name, key)) add_name(ctx, name);
}

static void fill_names(const struct ulayer *l) {
    unsigned has = ulayer_kinds[l->kind].has;
    g_names.n = 0;
    if (has & ULAYER_HAS_GLYPH) ustyle_doc_names(&g_doc, "glyphs", add_name, 0);
    if (has & ULAYER_HAS_PART) ustyle_doc_names(&g_doc, "parts", add_line_name, 0);
    DIR *d = (has & ULAYER_HAS_IMAGE) && g_dir[0] ? opendir(g_dir) : 0;
    for (struct dirent *e; d && (e = readdir(d));)
        if (ustyle_picture_name(e->d_name) && !strcmp(ufiletype_icon(e->d_name, e->d_type == DT_DIR), "file-image")) add_name(0, e->d_name);
    if (d) closedir(d);
    int sel = -1;
    if (!UGROW(g_names.ptr, g_names.ptr_cap, g_names.n + 1)) g_names.n = 0;
    for (int i = 0; i < g_names.n; i++) {
        g_names.ptr[i] = g_names.text[i];
        if (!strcmp(g_names.text[i], l->name)) sel = i;
    }
    uui_dropdown_set_items(g_name, g_names.ptr, g_names.n);
    uui_dropdown_set_selected(g_name, sel);
}

// Is there anything for a layer of this kind to name?
static int kind_has_names(int kind) {
    struct ulayer l;
    ulayer_init(&l, kind);
    if (!(ulayer_kinds[kind].has & (ULAYER_HAS_GLYPH | ULAYER_HAS_IMAGE | ULAYER_HAS_PART))) return 1;
    fill_names(&l);
    return g_names.n > 0;
}

static const char *colour_name(const char *word) {
    if (!strcmp(word, "face")) return "The control's own";
    if (!word[0]) return "None";
    for (int r = 0; r < utheme_role_count; r++) if (!strcmp(utheme_roles[r].key, word)) return utheme_roles[r].label;
    return word;
}

static uint32_t face_now(void) {
    utheme_push(&g_edit);
    uint32_t c = uui_color_resolve(SAMPLE[shown()->part].face, 0);
    utheme_pop();
    return c;
}

static struct uui_orderrow g_rows[ULAYER_MAX];
static char g_row_text[ULAYER_MAX][96];

// The list has the layer painted LAST at the top, as every layer list does.
static int row_of(int layer) { return g_n - 1 - layer; }

static void show_row(int r, int on) {
    g_row[r]->hidden = !on;
    // The focus ring asks the control, not its row.
    if (r == R_KIND) g_kind->disabled = !on;
    else if (r == R_INSET) g_inset->disabled = !on;
    else if (r == R_CORNER) g_corner_shape->disabled = !on;
    else if (r == R_NAME) g_name->disabled = !on;
    else if (r == R_AT) g_at[0]->disabled = g_at[1]->disabled = !on;
    else if (r == R_AT2) g_at[2]->disabled = g_at[3]->disabled = !on;
    else if (r == R_NUDGE) g_nudge->disabled = !on;
    else g_colour[r - R_C0]->b.disabled = !on;
}

static void fill_layers(void) {
    uint32_t face = face_now();
    for (int i = 0; i < g_n; i++) {
        int r = row_of(i);
        const struct ulayer *l = &g_layer[i];
        ulayer_describe(l, g_row_text[r], sizeof g_row_text[r]);
        g_rows[r].label = g_row_text[r];
        g_rows[r].nswatch = 0;
        for (int c = 0; c < ulayer_kinds[l->kind].colours; c++)
            if (l->colour[c][0]) g_rows[r].swatch[g_rows[r].nswatch++] = ulayer_colour(&g_edit, l->colour[c], face);
    }
    static char empty[64];
    int by = drawn_by(shown()->part, g_state);
    if (g_given) strlcpy(empty, "Edit this one as text, below", sizeof empty);
    else if (by >= 0) snprintf(empty, sizeof empty, "Drawn as %s", ustyle_state_label(shown()->part, (unsigned)by));
    else strlcpy(empty, "Left to the control to draw", sizeof empty);
    g_list->empty = empty;
    g_list->rows = g_rows;
    g_list->count = g_n;
    g_list->current = g_n ? row_of(g_cur) : -1;
    uui_orderlist_show(g_list, g_list->current);
    g_given_box->checked = g_given;
    g_add->disabled = g_n == 0 || g_n >= LAYERS_DRAWN;
    g_remove->disabled = g_n == 0;
}

// The controls of the current layer.
static void fill_fields(void) {
    const struct ulayer *l = g_n ? &g_layer[g_cur] : 0;
    const struct ulayer_kind *k = l ? &ulayer_kinds[l->kind] : 0;
    unsigned has = k ? k->has : 0;
    show_row(R_KIND, l != 0);
    show_row(R_INSET, has & ULAYER_HAS_INSET);
    show_row(R_CORNER, has & ULAYER_HAS_CORNER);
    show_row(R_NAME, has & (ULAYER_HAS_GLYPH | ULAYER_HAS_IMAGE | ULAYER_HAS_PART));
    show_row(R_AT, has & (ULAYER_HAS_GLYPH | ULAYER_HAS_IMAGE));
    show_row(R_AT2, has & ULAYER_HAS_IMAGE);
    show_row(R_NUDGE, has & ULAYER_HAS_NUDGE);
    for (int c = 0; c < ULAYER_COLOURS; c++) show_row(R_C0 + c, k && c < k->colours);
    if (l) {
        uui_dropdown_set_selected(g_kind, l->kind);
        uui_spinbox_set_value(g_inset, l->inset);
        uui_dropdown_set_selected(g_corner_shape, l->corner == ULAYER_CAPSULE);
        g_corner->disabled = !(has & ULAYER_HAS_CORNER) || l->corner == ULAYER_CAPSULE;
        if (l->corner != ULAYER_CAPSULE) uui_spinbox_set_value(g_corner, l->corner);
        uui_spinbox_set_value(g_nudge, l->nudge);
        int image = (has & ULAYER_HAS_IMAGE) != 0;      // a border kept, or an offset either way
        for (int i = 0; i < 4; i++) {
            g_at[i]->min = image ? 0 : -64;
            g_at[i]->max = image ? 256 : 64;
            uui_spinbox_set_value(g_at[i], l->at[i]);
        }
        uui_label_set_text(g_name_l, k->label);
        uui_label_set_text(g_at_l, has & ULAYER_HAS_IMAGE ? "Left, top kept" : "Right, down");
        if (has & (ULAYER_HAS_GLYPH | ULAYER_HAS_IMAGE | ULAYER_HAS_PART)) fill_names(l);
        uint32_t face = face_now();
        for (int c = 0; c < k->colours; c++) {
            uui_label_set_text(g_colour_l[c], k->colour[c]);
            uui_colourbutton_set(g_colour[c], colour_name(l->colour[c]), ulayer_colour(&g_edit, l->colour[c][0] ? l->colour[c] : "panel_bg", face));
        }
    }
    place(g_parts_page);
}

static void line_says(const char *what, int wrong) {
    uui_label_set_text(g_line_l, what);
    g_line_l->dim = !wrong;
    g_line_l->fg = wrong ? UUI_ROLE(severity[UTHEME_SEV_ERROR]) : UUI_COLOR_UNSET;
}

// Reads the shown line from the text into the model, and shows it.
static void read_line(int keep_field) {
    char key[64];
    fill_cards();       // first: a state whose card went with its line is not shown
    ustyle_line_key(shown()->part, g_state, key, sizeof key);
    char *line = ustyle_doc_get(&g_doc, "parts", key);
    g_given = line != 0;
    g_n = line ? ulayer_parse(line, g_layer, ULAYER_MAX) : 0;
    if (g_n < 0) g_n = 0;
    if (g_cur >= g_n) g_cur = g_n ? g_n - 1 : 0;
    if (!keep_field) {
        uui_textbox_set_text(g_line, line ? line : "");
        line_says("As written in the theme file", 0);
    }
    free(line);
    fill_layers();
    fill_fields();
    // "Button, pressed": its lines are that state's alone.
    static char title[96];
    const char *state = ustyle_state_label(shown()->part, g_state);
    if (g_state) snprintf(title, sizeof title, "%s, %c%s", shown()->label, tolower((unsigned char)state[0]), state + 1);
    else strlcpy(title, shown()->label, sizeof title);
    uui_label_set_text(g_title, title);
}

// The theme's line is one the engine took.
static int line_drawn(void) {
    parts_flush();
    utheme_push(&g_edit);
    int drawn = ustyle_face(shown()->part, g_state) != 0;
    utheme_pop();
    return drawn;
}
static const char LACKS[] = "It names something this theme lacks";

// Writes the model as the shown line. No layer left is no line.
static void write_line(int keep_field) {
    char key[64], line[1024];
    ustyle_line_key(shown()->part, g_state, key, sizeof key);
    if (g_n && !ulayer_format(g_layer, g_n, line, sizeof line)) return;
    put("parts", key, g_n ? line : 0);
    read_line(keep_field);
    // Only a name can be wrong, and asking reads the whole theme again.
    int names = 0;
    for (int i = 0; i < g_n; i++) names |= ulayer_kinds[g_layer[i].kind].has & (ULAYER_HAS_GLYPH | ULAYER_HAS_IMAGE | ULAYER_HAS_PART);
    if (names && !line_drawn()) line_says(LACKS, 1);
}

void parts_show(int part) {
    if (part != g_part || g_metric >= 0) { g_state = UUI_STATE_REST; g_cur = 0; }
    g_metric = -1;
    g_part = part;
    parts_flush();
    read_line(0);
    g_cur = g_n ? g_n - 1 : 0;       // the top one, which is what is seen
    fill_layers();
    fill_fields();
    place(g_part_view);              // a part with more than four states has two rows of cards
}

// --- a size -----------------------------------------------------------------------------

static void size_key(int i, char *out, size_t cap) {
    const char *name = ustyle_metric_key((enum ustyle_metric)g_metric, 0, 0);
    if (i) snprintf(out, cap, "%s@%d", name, ustyle_scale_step(i));
    else strlcpy(out, name, cap);
}

static void fill_sizes(void) {
    parts_flush();
    for (int i = 0; i < SCALES; i++) {
        char key[40];
        size_key(i, key, sizeof key);
        char *v = ustyle_doc_get(&g_doc, "metrics", key);
        int base = parts_size_given(g_metric), pct = ustyle_scale_step(i), lo, hi;
        ustyle_metric_key((enum ustyle_metric)g_metric, &lo, &hi);
        g_px[i]->min = lo;
        g_px[i]->max = hi * pct / 100;
        // One not given shows what it comes to.
        int was = ustyle_scale(pct);
        int now = ustyle_metric_of(g_edit.style, (enum ustyle_metric)g_metric, ustyle_metrics[g_metric].start * pct / 100);
        ustyle_scale(was);
        uui_spinbox_set_value(g_px[i], v ? atoi(v) : now);
        g_own[i]->checked = v != 0;
        g_own[i]->disabled = i && !base;      // a size for a scale needs the one at 100 %
        g_px[i]->disabled = !v;
        free(v);
    }
    fill_cards();
}

void parts_show_size(int metric) {
    for (int i = 0; i < USTYLE_PART_COUNT; i++) if (ustyle_parts[i].part == ustyle_metrics[metric].part) g_part = i;
    g_metric = metric;
    g_state = UUI_STATE_REST;
    fill_sizes();
    place(g_part_view);
}

// What the check boxes and numbers say, as lines.
static void pull_sizes(void) {
    char key[40], v[16];
    for (int i = 0; i < SCALES; i++) {
        size_key(i, key, sizeof key);
        if (g_own[i]->checked) {
            snprintf(v, sizeof v, "%d", uui_spinbox_value(g_px[i]));
            put("metrics", key, v);
        } else if (put("metrics", key, 0) && !i) {
            // The other scales' go with the one at 100 %, which they need.
            for (i = 1; i < SCALES; i++) { size_key(i, key, sizeof key); put("metrics", key, 0); }
        }
    }
}

// --- what a control says -------------------------------------------------------------------

// The numbers and choices that differ from the layer they show. 1 when one did.
// AN OPEN LIST HAS CHOSEN NOTHING YET: the arrows move through it, and Esc
// puts back what it opened on.
static int pull(void) {
    if (g_metric >= 0 || !g_n) return 0;
    struct ulayer *l = &g_layer[g_cur], was = *l;
    unsigned has = ulayer_kinds[l->kind].has;
    int kind = g_kind->open ? l->kind : uui_dropdown_selected(g_kind);
    if (kind >= 0 && kind != l->kind) {
        ulayer_change(l, kind);
        if (!kind_has_names(kind)) {
            *l = was;
            uui_dropdown_set_selected(g_kind, l->kind);
            if (has & (ULAYER_HAS_GLYPH | ULAYER_HAS_IMAGE | ULAYER_HAS_PART)) fill_names(l);
            line_says("The theme has nothing for it to show", 1);
            return 0;
        }
        if (ulayer_kinds[kind].has & (ULAYER_HAS_GLYPH | ULAYER_HAS_IMAGE | ULAYER_HAS_PART))
            strlcpy(l->name, g_names.text[0], sizeof l->name);
        return 1;
    }
    if (has & ULAYER_HAS_INSET) l->inset = uui_spinbox_value(g_inset);
    if (has & ULAYER_HAS_NUDGE) l->nudge = uui_spinbox_value(g_nudge);
    if ((has & ULAYER_HAS_CORNER) && !g_corner_shape->open) l->corner = uui_dropdown_selected(g_corner_shape) == 1 ? ULAYER_CAPSULE : uui_spinbox_value(g_corner);
    int nat = has & ULAYER_HAS_IMAGE ? 4 : has & ULAYER_HAS_GLYPH ? 2 : 0;
    for (int i = 0; i < nat; i++) l->at[i] = (int16_t)uui_spinbox_value(g_at[i]);
    int name = g_name->open ? -1 : uui_dropdown_selected(g_name);
    if ((has & (ULAYER_HAS_GLYPH | ULAYER_HAS_IMAGE | ULAYER_HAS_PART)) && name >= 0 && name < g_names.n)
        strlcpy(l->name, g_names.text[name], sizeof l->name);
    return memcmp(l, &was, sizeof was) != 0;
}

static void toggle_given(void) {
    enum ustyle_part p = shown()->part;
    char key[64];
    ustyle_line_key(p, g_state, key, sizeof key);
    if (g_given) {
        free(g_stash);
        g_stash = ustyle_doc_get(&g_doc, "parts", key);
        strlcpy(g_stash_key, key, sizeof g_stash_key);
        put("parts", key, 0);
    } else if (g_stash && !strcmp(g_stash_key, key)) {
        put("parts", key, g_stash);
    } else {
        // From what draws it now, to be changed; from nothing, a plain box.
        int by = drawn_by(p, g_state);
        char from[64];
        ustyle_line_key(p, by < 0 ? 0 : (unsigned)by, from, sizeof from);
        char *line = by < 0 ? 0 : ustyle_doc_get(&g_doc, "parts", from);
        put("parts", key, line ? line : "fill face + line outline");
        free(line);
    }
    g_cur = ULAYER_MAX;       // the top one, once it is read
    read_line(0);
}

// The line typed. Each whole one is taken as it stands; the rest say so.
static void typed(void) {
    char key[64], text[1024];
    strlcpy(text, uui_textbox_text(g_line), sizeof text);
    for (size_t n = strlen(text); n && text[n - 1] == ' ';) text[--n] = '\0';
    ustyle_line_key(shown()->part, g_state, key, sizeof key);
    char *now = ustyle_doc_get(&g_doc, "parts", key);
    int same = !strcmp(now ? now : "", text);
    free(now);
    if (same) { line_says("As written in the theme file", 0); return; }
    struct ulayer l[ULAYER_MAX];
    if (text[0] && ulayer_parse(text, l, ULAYER_MAX) < 0) { line_says("Not a line a theme can have", 1); return; }
    put("parts", key, text[0] ? text : 0);
    int drawn = line_drawn();
    read_line(1);
    if (text[0] && !drawn) line_says(LACKS, 1);
    else line_says("As written in the theme file", 0);
}

static struct uui_colourask g_ask;
static struct uui_colourname g_ask_names[2 + 64];
static int g_ask_roles, g_ask_colour;       // the roles' first index: after "None", where a colour may be left out
static struct { int name; uint32_t rgb; char word[32]; } g_ask_was;     // what Cancel says again, and what it was
static struct uapp *g_ask_app;

static void colour_changed(void *ctx, int name, uint32_t rgb) {
    (void)ctx;
    if (!g_n || g_ask_colour >= ulayer_kinds[g_layer[g_cur].kind].colours) return;
    char *w = g_layer[g_cur].colour[g_ask_colour];
    if (name == g_ask_was.name && rgb == g_ask_was.rgb) strlcpy(w, g_ask_was.word, sizeof g_layer[0].colour[0]);
    else if (name == 0) strlcpy(w, "face", sizeof g_layer[0].colour[0]);
    else if (name > 0 && name < g_ask_roles) w[0] = '\0';
    else if (name > 0) strlcpy(w, utheme_roles[name - g_ask_roles].key, sizeof g_layer[0].colour[0]);
    else snprintf(w, sizeof g_layer[0].colour[0], "%06X", (unsigned)(rgb & 0xFFFFFF));
    write_line(0);
    edited(g_ask_app);
}

static void ask_colour(struct uapp *a, int c) {
    const struct ulayer *l = &g_layer[g_cur];
    uint32_t face = face_now();
    int n = 0, sel = -1;
    const struct ulayer_kind *k = &ulayer_kinds[l->kind];
    g_ask_names[n++] = (struct uui_colourname){ "The control's own", face };
    if (c >= k->colours - k->optional) g_ask_names[n++] = (struct uui_colourname){ "None", face };
    g_ask_roles = n;
    for (int r = 0; r < utheme_role_count && n < (int)(sizeof g_ask_names / sizeof g_ask_names[0]); r++)
        g_ask_names[n++] = (struct uui_colourname){ utheme_roles[r].label, *utheme_role_ptr(&g_edit, r) };
    if (!strcmp(l->colour[c], "face")) sel = 0;
    else if (!l->colour[c][0]) sel = 1;
    for (int r = 0; r + g_ask_roles < n; r++) if (!strcmp(l->colour[c], utheme_roles[r].key)) sel = r + g_ask_roles;
    g_ask_colour = c;
    g_ask_app = a;
    g_ask_was.name = sel;
    g_ask_was.rgb = ulayer_colour(&g_edit, l->colour[c][0] ? l->colour[c] : "face", face) & 0xFFFFFF;
    strlcpy(g_ask_was.word, l->colour[c], sizeof g_ask_was.word);
    uui_colourask_open(&g_ask, a, k->colour[c], g_ask_names, n, sel, g_ask_was.rgb, colour_changed, 0);
}

static void take_layers(void) {
    int row, to;
    enum uui_order_event e = uui_orderlist_take(g_list, &row, &to);
    if (e == UUI_ORDER_NONE || row < 0 || row >= g_n) return;
    int from = row_of(row), dst = row_of(to);
    if (e == UUI_ORDER_PICK) {
        g_cur = from;
        fill_layers();
        fill_fields();
    } else if (e == UUI_ORDER_MOVE) {
        struct ulayer l = g_layer[from];
        memmove(&g_layer[from], &g_layer[from + 1], sizeof l * (size_t)(g_n - 1 - from));
        memmove(&g_layer[dst + 1], &g_layer[dst], sizeof l * (size_t)(g_n - 1 - dst));
        g_layer[dst] = l;
        g_cur = dst;
        write_line(0);
    } else {
        g_cur = from;
        memmove(&g_layer[from], &g_layer[from + 1], sizeof g_layer[0] * (size_t)(g_n - 1 - from));
        g_n--;
        if (g_cur) g_cur--;
        write_line(0);
    }
}

int parts_on_widget(struct uapp *a, int id) {
    if (id < ID_PARTS || id >= ID_PARTS_END) return 0;
    // First what the control before this one still held -- also a number the
    // press has not taken from its field yet, unless it is still being typed.
    // Writing that shows the cards again, on the state that was.
    int given = g_given_box->checked, card = g_states.selected;
    if (id == ID_STATES || id == ID_GIVEN || id == ID_LAYERS || id == ID_KIND || id == ID_NAME || id == ID_CORNER_SHAPE || id == ID_LINE ||
        (id >= ID_COLOUR && id < ID_PX)) commit_spins();
    if (pull()) { write_line(0); edited(a); }
    char *before = strdup(g_doc.text);
    if (id == ID_STATES) {
        unsigned st = g_card_state[card];
        g_states.selected = card;
        if (st != g_state) {
            g_state = st;
            if (g_metric < 0) { g_cur = ULAYER_MAX; read_line(0); }
        }
    } else if (id == ID_GIVEN) { if (given != g_given) toggle_given(); }
    else if (id == ID_LAYERS) take_layers();
    else if (id == ID_LINE) typed();
    else if (id >= ID_COLOUR && id < ID_COLOUR + ULAYER_COLOURS) {
        if (uui_colourbutton_take(g_colour[id - ID_COLOUR]) && g_n) ask_colour(a, id - ID_COLOUR);
    } else if (g_metric >= 0 && id >= ID_OWN) {
        pull_sizes();
        if (before && strcmp(before, g_doc.text)) fill_sizes();
    }
    static int was_typing;
    if ((before && strcmp(before, g_doc.text)) || typing() != was_typing) edited(a);
    was_typing = typing();
    free(before);
    uapp_redraw(a);
    return 1;
}

void parts_commit(struct uapp *a) {
    commit_spins();
    if (g_metric < 0 && !g_n) return;
    if (g_metric >= 0) pull_sizes();
    else if (pull()) write_line(0);
    else return;
    edited(a);
}

int parts_on_action(struct uapp *a, int code) {
    if (code != CMD_ADD_LAYER && code != CMD_REMOVE_LAYER) return 0;
    parts_commit(a);
    if (code == CMD_REMOVE_LAYER && g_n) {
        g_list->ev = UUI_ORDER_REMOVE;
        g_list->ev_row = row_of(g_cur);
        take_layers();
    } else if (code == CMD_ADD_LAYER && g_n && g_n < LAYERS_DRAWN) {
        // Above the current one, an outline: seen at once, and changed from there.
        memmove(&g_layer[g_cur + 2], &g_layer[g_cur + 1], sizeof g_layer[0] * (size_t)(g_n - 1 - g_cur));
        ulayer_init(&g_layer[++g_cur], ulayer_kind_find("line"));
        g_n++;
        write_line(0);
    }
    edited(a);
    return 1;
}

int parts_init(struct uui_builder *b) {
    char name[16];
    static const char *kinds[32];
    for (int k = 0; k < ulayer_kind_count && k < 32; k++) kinds[k] = ulayer_kinds[k].label;
    struct uui_item *states = uui_builder_item(b, "main", "states");
    uui_gallery_init(&g_states, 0, 0, 0);
    g_states.draw_tile = draw_card;
    g_states.min_w = ugfx_char_h() * 7;
    g_states.tile_h = ugfx_char_h() * 3;
    if (states) { states->ops = &uui_gallery_ops; states->widget = &g_states; }
    g_big = uui_builder_widget(b, "main", "enlarged", "custom");
    g_part_view = uui_builder_page(b, "main", "middle", "part_view");
    g_parts_page = uui_builder_page(b, "main", "pages", "parts_page");
    g_title = uui_builder_widget(b, "main", "inspector_title", "label");
    g_given_box = uui_builder_widget(b, "main", "given", "checkbox");
    g_list = uui_builder_widget(b, "main", "layers", "orderlist");
    g_add = uui_builder_widget(b, "main", "addlayer", "button");
    g_remove = uui_builder_widget(b, "main", "removelayer", "button");
    g_kind = uui_builder_widget(b, "main", "kind", "dropdown");
    g_inset = uui_builder_widget(b, "main", "inset", "spinbox");
    g_corner_shape = uui_builder_widget(b, "main", "corner_shape", "dropdown");
    g_corner = uui_builder_widget(b, "main", "corner", "spinbox");
    g_name = uui_builder_widget(b, "main", "name", "dropdown");
    g_name_l = uui_builder_widget(b, "main", "name_label", "label");
    g_at_l = uui_builder_widget(b, "main", "at_label", "label");
    g_nudge = uui_builder_widget(b, "main", "nudge", "spinbox");
    g_line_l = uui_builder_widget(b, "main", "line_label", "label");
    g_line = uui_builder_widget(b, "main", "line", "textbox");
    for (int i = 0; i < 4; i++) {
        snprintf(name, sizeof name, "at%d", i);
        g_at[i] = uui_builder_widget(b, "main", name, "spinbox");
    }
    for (int i = 0; i < ULAYER_COLOURS; i++) {
        snprintf(name, sizeof name, "c%d", i);
        g_colour[i] = uui_builder_widget(b, "main", name, "colourbutton");
        snprintf(name, sizeof name, "c%d_label", i);
        g_colour_l[i] = uui_builder_widget(b, "main", name, "label");
    }
    for (int i = 0; i < SCALES; i++) {
        snprintf(name, sizeof name, "own%d", ustyle_scale_step(i));
        g_own[i] = uui_builder_widget(b, "main", name, "checkbox");
        snprintf(name, sizeof name, "px%d", ustyle_scale_step(i));
        g_px[i] = uui_builder_widget(b, "main", name, "spinbox");
    }
    for (int i = 0; i < ROWS; i++) g_row[i] = uui_builder_item(b, "main", ROW_NAME[i]);
    if (uui_builder_error(b)) return 0;
    uui_textbox_set_max(g_line, 1000);      // a caption button is a long line
    uui_dropdown_set_items(g_kind, kinds, ulayer_kind_count);
    g_big->w = ugfx_char_h() * 31;      // four cards over it
    g_big->h = ugfx_char_h() * 12;
    g_big->draw = draw_big;
    return 1;
}
