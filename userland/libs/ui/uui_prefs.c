// An app's Options window -- see ui/uui_prefs.h.
#include "ui/uui_prefs.h"

#include <stdio.h>
#include <string.h>

#include "ui/uapp.h"
#include "base/ulog.h"
#include "base/usetting.h"
#include "rt/sys.h"
#include "query_abi.h"
#include "ui/ugfx.h"
#include "ui/utheme.h"
#include "ui/uui_button.h"
#include "ui/uui_checkbox.h"
#include "ui/uui_focus.h"
#include "ui/uui_gallery.h"
#include "ui/uui_section.h"
#include "ui/uui_setting_row.h"
#include "ui/uui_switch.h"
#include "ui/uui_label.h"
#include "ui/uui_layout.h"
#include "ui/uui_route.h"
#include "ui/uui_scrollview.h"
#include "ui/uui_dropdown.h"
#include "ui/uui_textbox.h"
#include "ui/uui_segmented.h"
#include "ui/uui_sidebar.h"
#include "ui/uui_spinbox.h"

enum { ID_PAGES = UUI_PREFS_ID_BASE, ID_DEFAULTS, ID_OK, ID_CANCEL, ID_BOUND,
       ID_BOX = ID_BOUND + UUI_PREFS_ROWS_MAX };   // a font size's box

static struct uui_prefs_desc g_d;
static struct uapp_window *g_win;

// A row: its name, its line, its tag, and up to three controls, which the
// setting row holds -- through `ctl` when there is more than one, or the
// first was widened. Built at open, as uui_prefs_also() may add to it.
static struct {
    int page, section, disabled;
    char title[64];
    const char *desc, *tag;
    struct uui_item items[3];
    int n;
    struct uui_layout ctl;
    struct uui_setting_row sr;
    // A FILL_H row stands outside any card: its caption over it.
    struct uui_label cap;
    struct uui_item alone_items[2];
    struct uui_layout alone;
} g_row[UUI_PREFS_ROWS_MAX];
static int g_rows;

// A card, or a FILL_H row standing alone (`alone` its row). Its rows are
// contiguous -- rows are added in order and each joins the current card.
static struct {
    int page, first, count, alone;
    const char *title;
    struct uui_section sc;
} g_sec[UUI_PREFS_ROWS_MAX];
static int g_nsec, g_cur_sec = -1;
// uui_prefs_section()'s title, for the card the next row opens: A CARD IS
// MADE BY ITS FIRST ROW, so none is ever drawn empty -- a list standing
// alone between the heading and the rows leaves the heading to them.
static const char *g_pend_title;
static int g_pend_page = -1;
static struct uui_item g_sec_items[UUI_PREFS_ROWS_MAX];   // by row: the setting rows

// The bound rows' controls, owned here (uui_prefs.h). A FONT SIZE is a
// number and a checkbox over one field, the box standing for 0.
enum { B_CHECK, B_CHOICE, B_NUMBER, B_FONTSIZE };
static struct {
    int kind, row, is_switch;
    size_t field;
    const int *values;
    int count;
    struct uui_checkbox check;
    struct uui_switch sw;      // a check alone on its row
    struct uui_segmented choice;
    struct uui_spinbox number;
    char check_name[40];   // a font size's box, "<name>-desktop"
} g_bound[UUI_PREFS_ROWS_MAX];
static int g_nbound;

static struct uui_sidebar g_pages;
static struct uui_label g_heading, g_note, g_spacer;
static char g_heading_text[48];
static struct uui_button g_defaults, g_ok, g_cancel;

// The title, the page's note, then the cards.
static struct uui_item g_page_items[2 + UUI_PREFS_ROWS_MAX], g_body_items[2], g_button_items[4],
                       g_root_items[2];
static struct uui_layout g_page_l, g_body_l, g_button_l, g_root_l;
// The page scrolls when the window is shorter than it: so the window's
// floor can be small, as KDE's are.
static struct uui_scrollview g_page_sv;
// The pages, OK and Cancel, then up to three controls a row.
static struct uui_focusable g_focusables[3 + 3 * UUI_PREFS_ROWS_MAX];
// Each control's row, and so its card -- the focus ring's PAGE: a control
// on a hidden page keeps the rect it was last laid out at, and a click
// there would otherwise focus it rather than the one shown.
static int g_focus_row[3 + 3 * UUI_PREFS_ROWS_MAX];
static const struct uui_item *g_focus_page[3 + 3 * UUI_PREFS_ROWS_MAX];
static int g_nfocus;
static struct uui_focus g_focus;

static void show_page(int page) {
    if (page < 0 || page >= g_d.page_count) return;
    // A page is its sidebar row's id, which need not be its place in the list.
    for (int i = 0; i < g_d.page_count; i++)
        if (g_d.pages[i].id == page) strlcpy(g_heading_text, g_d.pages[i].label, sizeof g_heading_text);
    g_note.text = g_d.notes ? g_d.notes[page] : 0;
    g_page_items[1].hidden = !g_note.text || !g_note.text[0];
    for (int i = 0; i < g_nsec; i++) g_page_items[2 + i].hidden = g_sec[i].page != page;
    if (g_page_sv.content) {
        uui_scrollview_set_offset(&g_page_sv, 0);
        uui_scrollview_content_changed(&g_page_sv);
    }
}

// THE WINDOW FITS ITS LARGEST PAGE, not the one showing --
// QStackedWidget's sizeHint. The caller's w/h is a floor: a segmented row
// is as wide as its labels, and under a fixed width the last ones ran
// off the window's edge. Leaves no page shown; the caller picks one.
//
// Measured through the PAGE's own layout, not the scroll view around it,
// whose natural height is a few rows by design. `*min_w` gets the widest
// page's own width: under it a row would be cut, where height only scrolls.
static void fit_pages(int *w, int *h, int *min_w) {
    int side = g_d.page_count > 1 ? ugfx_char_advance('n') * 22 + 2 : 2, bw = 0, bh = 0;
    uui_layout_natural_size(&g_button_l, &bw, &bh);
    for (int p = 0; p < g_d.page_count; p++) {
        show_page(p);
        int nw = 0, nh = 0;
        uui_layout_natural_size(&g_page_l, &nw, &nh);
        nw += side;
        nh += bh + 4;
        if (nw > *w) *w = nw;
        if (nh > *h) *h = nh;
        if (nw > *min_w) *min_w = nw;
    }
    if (bw > *min_w) *min_w = bw;
}

static int *field_of(int b) { return (int *)((char *)g_d.edit + g_bound[b].field); }

// What a font size's number shows while its box says "the desktop's".
static int desktop_font_px(void) {
    int px = 14;
    usetting_get_int("system.font.size", &px);
    return px;
}

static void bound_to_controls(void) {
    for (int b = 0; b < g_nbound; b++) {
        int v = *field_of(b);
        switch (g_bound[b].kind) {
        case B_CHECK: g_bound[b].check.checked = g_bound[b].sw.on = v != 0; break;
        case B_NUMBER: uui_spinbox_set_value(&g_bound[b].number, v); break;
        case B_FONTSIZE:
            g_bound[b].check.checked = v == 0;
            uui_spinbox_set_value(&g_bound[b].number, v ? v : desktop_font_px());
            g_bound[b].number.disabled = v == 0;
            break;
        case B_CHOICE:
            g_bound[b].choice.selected = 0;
            for (int i = 0; i < g_bound[b].count; i++)
                if ((g_bound[b].values ? g_bound[b].values[i] : i) == v) g_bound[b].choice.selected = i;
            break;
        }
    }
}

static void bound_from_controls(void) {
    for (int b = 0; b < g_nbound; b++) {
        switch (g_bound[b].kind) {
        case B_CHECK: *field_of(b) = g_bound[b].is_switch ? g_bound[b].sw.on : g_bound[b].check.checked; break;
        case B_NUMBER:
            uui_spinbox_commit(&g_bound[b].number);
            *field_of(b) = uui_spinbox_value(&g_bound[b].number);
            break;
        case B_FONTSIZE:
            uui_spinbox_commit(&g_bound[b].number);
            *field_of(b) = g_bound[b].check.checked ? 0 : uui_spinbox_value(&g_bound[b].number);
            break;
        case B_CHOICE: {
            int i = g_bound[b].choice.selected;
            if (i < 0 || i >= g_bound[b].count) break;   // nothing chosen: unchanged
            *field_of(b) = g_bound[b].values ? g_bound[b].values[i] : i;
            break;
        }
        }
    }
}

int uui_prefs_current(size_t field, int dflt) {
    for (int b = 0; b < g_nbound; b++) {
        if (g_bound[b].field != field) continue;
        switch (g_bound[b].kind) {
        case B_CHECK: return g_bound[b].is_switch ? g_bound[b].sw.on : g_bound[b].check.checked;
        case B_NUMBER: return uui_spinbox_value(&g_bound[b].number);
        case B_FONTSIZE: return g_bound[b].check.checked ? 0 : uui_spinbox_value(&g_bound[b].number);
        case B_CHOICE: {
            int i = g_bound[b].choice.selected;
            if (i < 0 || i >= g_bound[b].count) return *field_of(b);
            return g_bound[b].values ? g_bound[b].values[i] : i;
        }
        }
    }
    return dflt;
}

void uui_prefs_begin(const struct uui_prefs_desc *d) {
    g_d = *d;
    if (g_d.page_count > UUI_PREFS_PAGES_MAX) {
        ulogf("uui_prefs: %s has %d pages, past %d; the rest are left out\n", g_d.title, g_d.page_count,
              UUI_PREFS_PAGES_MAX);
        g_d.page_count = UUI_PREFS_PAGES_MAX;
    }
    g_rows = 0;
    g_nsec = 0;
    g_cur_sec = -1;
    g_pend_page = -1;
    g_nbound = 0;
    g_nfocus = 3;   // [0] the pages, [1] OK, [2] Cancel -- filled at open
}

static int new_section(int page, const char *title) {
    if (g_nsec >= UUI_PREFS_ROWS_MAX) return -1;
    int i = g_nsec++;
    g_sec[i].page = page;
    g_sec[i].title = title;
    g_sec[i].first = g_rows;
    g_sec[i].count = 0;
    g_sec[i].alone = -1;
    return i;
}

void uui_prefs_section(int page, const char *title) {
    g_cur_sec = -1;
    g_pend_title = title;
    g_pend_page = page;
}

// "Font size:" names the row "Font size".
static void set_title(int i, const char *text) {
    strlcpy(g_row[i].title, text ? text : "", sizeof g_row[i].title);
    size_t n = strlen(g_row[i].title);
    while (n && (g_row[i].title[n - 1] == ':' || g_row[i].title[n - 1] == ' ')) g_row[i].title[--n] = 0;
}

int uui_prefs_row(int page, const char *caption, const struct uui_widget_ops *ops,
                  void *widget, int id, const char *name, unsigned flags) {
    if (g_rows >= UUI_PREFS_ROWS_MAX) {
        ulogf("uui_prefs: %s: past %d rows, \"%s\" (%s) is left out\n", g_d.title, UUI_PREFS_ROWS_MAX,
              caption, name ? name : "");
        return -1;
    }
    int alone = (flags & UUI_FILL_H) != 0;
    if (alone) {
        g_cur_sec = new_section(page, 0);
    } else if (g_cur_sec < 0 || g_sec[g_cur_sec].page != page) {
        g_cur_sec = new_section(page, g_pend_page == page ? g_pend_title : 0);
        g_pend_page = -1;
    }
    if (g_cur_sec < 0) return -1;
    int i = g_rows++;
    g_row[i].page = page;
    g_row[i].section = g_cur_sec;
    g_row[i].disabled = 0;
    g_row[i].desc = g_row[i].tag = 0;
    set_title(i, caption);
    // A text field or a dropdown takes a share of the row's width, as in
    // KDE's dialogs and Windows 11's cards; the rest keep their own.
    if (ops == &uui_textbox_ops || ops == &uui_dropdown_ops) flags |= UUI_FILL_W;
    g_row[i].items[0] = (struct uui_item){ .ops = ops, .widget = widget, .id = id, .name = name,
                                           .flags = flags };
    g_row[i].n = 1;
    g_sec[g_cur_sec].count++;
    if (alone) {
        g_sec[g_cur_sec].alone = i;
        g_cur_sec = -1;   // the rows after it open a card of their own
    }
    g_focus_row[g_nfocus] = i;
    g_focusables[g_nfocus++] = (struct uui_focusable){ widget, ops };
    return i;
}

void uui_prefs_describe(int row, const char *desc) {
    if (row >= 0 && row < g_rows) g_row[row].desc = desc;
}

void uui_prefs_tag(int row, const char *tag) {
    if (row >= 0 && row < g_rows) g_row[row].tag = tag;
}

static int bound(int kind, size_t field) {
    if (!g_d.edit || g_nbound >= UUI_PREFS_ROWS_MAX) return -1;
    int b = g_nbound++;
    g_bound[b].kind = kind;
    g_bound[b].row = -1;
    g_bound[b].is_switch = 0;
    g_bound[b].field = field;
    g_bound[b].values = 0;
    g_bound[b].count = 0;
    return b;
}

int uui_prefs_check(int page, const char *caption, const char *text, size_t field,
                    const char *name) {
    int b = bound(B_CHECK, field);
    if (b < 0) return -1;
    g_bound[b].is_switch = 1;
    uui_switch_init(&g_bound[b].sw, 0);
    int r = uui_prefs_row(page, caption, &uui_switch_ops, &g_bound[b].sw, ID_BOUND + b, name, 0);
    if (r >= 0 && text && text[0]) set_title(r, text);
    return g_bound[b].row = r;
}

int uui_prefs_choice(int page, const char *caption, const char *const *labels,
                     const int *values, int count, size_t field, const char *name) {
    int b = bound(B_CHOICE, field);
    if (b < 0) return -1;
    g_bound[b].values = values;
    g_bound[b].count = count;
    uui_segmented_init(&g_bound[b].choice, labels, count, 0);
    return g_bound[b].row = uui_prefs_row(page, caption, &uui_segmented_ops, &g_bound[b].choice, ID_BOUND + b,
                                          name, 0);
}

int uui_prefs_number(int page, const char *caption, int lo, int hi, int step, const char *unit,
                     size_t field, const char *name) {
    int b = bound(B_NUMBER, field);
    if (b < 0) return -1;
    uui_spinbox_init(&g_bound[b].number, lo, lo, hi, step, unit);
    return g_bound[b].row = uui_prefs_row(page, caption, &uui_spinbox_ops, &g_bound[b].number, ID_BOUND + b,
                                          name, 0);
}

int uui_prefs_fontsize(int page, const char *caption, int lo, int hi, const char *unit, const char *text,
                       size_t field, const char *name) {
    int b = bound(B_FONTSIZE, field);
    if (b < 0) return -1;
    uui_spinbox_init(&g_bound[b].number, lo, lo, hi, 1, unit);
    uui_checkbox_init(&g_bound[b].check, 0, 0, 0, text, UUI_ROLE(field_bg), UUI_ROLE(text));
    snprintf(g_bound[b].check_name, sizeof g_bound[b].check_name, "%s-desktop", name ? name : "fontsize");
    int r = uui_prefs_row(page, caption, &uui_spinbox_ops, &g_bound[b].number, ID_BOUND + b, name, 0);
    uui_prefs_also(r, &uui_checkbox_ops, &g_bound[b].check, ID_BOX + b, g_bound[b].check_name);
    return g_bound[b].row = r;
}

void uui_prefs_also_number(int row, int lo, int hi, int step, const char *unit, size_t field,
                           const char *name) {
    int b = bound(B_NUMBER, field);
    if (b < 0) return;
    uui_spinbox_init(&g_bound[b].number, lo, lo, hi, step, unit);
    g_bound[b].row = row;
    uui_prefs_also(row, &uui_spinbox_ops, &g_bound[b].number, ID_BOUND + b, name);
}

void uui_prefs_also_check(int row, const char *text, size_t field, const char *name) {
    int b = bound(B_CHECK, field);
    if (b < 0) return;
    uui_checkbox_init(&g_bound[b].check, 0, 0, 0, text, UUI_ROLE(field_bg), UUI_ROLE(text));
    g_bound[b].row = row;
    uui_prefs_also(row, &uui_checkbox_ops, &g_bound[b].check, ID_BOUND + b, name);
}

void uui_prefs_widen(int row, int width) {
    if (row >= 0 && row < g_rows) g_row[row].items[0].main_size = width;
}

void uui_prefs_also(int row, const struct uui_widget_ops *ops, void *widget, int id,
                    const char *name) {
    if (row < 0 || row >= g_rows || g_row[row].n >= 3) return;
    g_row[row].items[g_row[row].n++] =
        (struct uui_item){ .ops = ops, .widget = widget, .id = id, .name = name };
    g_focus_row[g_nfocus] = row;
    g_focusables[g_nfocus++] = (struct uui_focusable){ widget, ops };
}

void uui_prefs_enable(size_t field, int on) {
    for (int b = 0; b < g_nbound; b++) {
        if (g_bound[b].field != field) continue;
        switch (g_bound[b].kind) {
        case B_CHECK: g_bound[b].sw.disabled = g_bound[b].check.disabled = !on; break;
        case B_CHOICE: g_bound[b].choice.disabled = !on; break;
        default: g_bound[b].number.disabled = !on; break;
        }
        int r = g_bound[b].row;
        // A row's words grey with its FIRST control, not one beside it.
        if (r >= 0 && r < g_rows && g_row[r].items[0].id == ID_BOUND + b)
            g_row[r].disabled = g_row[r].sr.disabled = !on;
    }
    if (g_win) uapp_window_redraw(g_win);
}

int uui_prefs_is_open(void) { return g_win != 0; }

void uui_prefs_close(void) {
    if (!g_win) return;
    uapp_window_close(g_win);
    g_win = 0;
    if (g_d.on_close) g_d.on_close();
}

void uui_prefs_redraw(void) {
    if (g_win) uapp_window_redraw(g_win);
}

static int refit(int w, int h);

static void on_widget(struct uapp_window *w, int id, int reason) {
    int b = id - ID_BOX;
    if (b >= 0 && b < g_nbound && g_bound[b].kind == B_FONTSIZE)
        g_bound[b].number.disabled = g_bound[b].check.checked;
    if (id == ID_PAGES) {
        show_page(uui_sidebar_selected_id(&g_pages));
        // Laid out and fitted HERE, so the next frame's layout -- the one
        // logged and routed -- is the settled page, not a pass behind it.
        uui_layout_run(&g_root_l, 0, 0, g_root_l.w, g_root_l.h);
        refit(g_root_l.w, g_root_l.h);
    } else if (g_d.on_widget) g_d.on_widget(id, reason);
    uapp_window_redraw(w);
}

static void keep(void) {
    bound_from_controls();
    void (*ok)(void) = g_d.on_ok;
    uui_prefs_close();   // FIRST: what OK applies may resize or redraw the app
    if (ok) ok();
}

static void on_action(struct uapp_window *w, int code) {
    if (code == ID_DEFAULTS) {
        if (g_d.edit_defaults && g_d.edit) {
            g_d.edit_defaults(g_d.edit);
            bound_to_controls();
        }
        if (g_d.on_defaults) g_d.on_defaults();
    } else if (code == ID_OK) {
        keep();
        return;
    } else if (code == ID_CANCEL) {
        uui_prefs_close();
        return;
    } else if (g_d.on_action) {
        g_d.on_action(code);
    }
    uapp_window_redraw(w);
}

static void on_key(struct uapp_window *w, int key, unsigned mods) {
    (void)mods;
    if (key == 0x1B) { uui_prefs_close(); return; }
    if (key == '\n' || key == '\r') { keep(); return; }
    uapp_window_redraw(w);
}

static void on_close(struct uapp_window *w) {
    (void)w;
    uui_prefs_close();
}

// The setting rows and the cards over them, from what the rows were given.
static void build_cards(void) {
    for (int i = 0; i < g_rows; i++) {
        struct uui_item ctl = g_row[i].items[0];
        // MORE THAN ONE CONTROL, OR A WIDENED ONE, GOES THROUGH A ROW
        // LAYOUT: a setting row measures its control by natural size alone.
        if (g_row[i].n > 1 || ctl.main_size) {
            for (int k = 0; k < g_row[i].n; k++) g_row[i].items[k].flags |= UUI_CENTER;   // a box beside a field
            g_row[i].ctl = (struct uui_layout){ .dir = UUI_ROW, .items = g_row[i].items, .count = g_row[i].n,
                                                .gap = 8, .gap_unit = UUI_PX };
            ctl = (struct uui_item){ .ops = &uui_layout_ops, .widget = &g_row[i].ctl,
                                     .flags = g_row[i].items[0].flags & UUI_FILL_W };
        }
        uui_setting_row_init(&g_row[i].sr, g_row[i].title, g_row[i].desc, ctl);
        g_row[i].sr.flat = 1;
        g_row[i].sr.tag = g_row[i].tag;
        g_row[i].sr.disabled = g_row[i].disabled;
        // A gallery, and a control with nothing to name it that asks for the
        // width, go under the row's text rather than beside it.
        g_row[i].sr.stacked = g_row[i].items[0].ops == &uui_gallery_ops ||
                              (!g_row[i].title[0] && (ctl.flags & UUI_FILL_W));
        g_sec_items[i] = (struct uui_item){ .ops = &uui_setting_row_ops, .widget = &g_row[i].sr,
                                            .flags = UUI_FILL_W };
    }
    for (int s = 0; s < g_nsec; s++) {
        int r = g_sec[s].alone;
        if (r >= 0) {
            uui_label_init(&g_row[r].cap, g_row[r].title);
            g_row[r].cap.font = ugfx_font_session(UGFX_FONT_BOLD);
            g_row[r].alone_items[0] = (struct uui_item){ .ops = &uui_label_ops, .widget = &g_row[r].cap,
                                                         .flags = UUI_FILL_W, .hidden = !g_row[r].title[0] };
            g_row[r].alone_items[1] = g_row[r].items[0];
            g_row[r].alone_items[1].flags |= UUI_FILL_W;
            g_row[r].alone = (struct uui_layout){ .dir = UUI_COLUMN, .items = g_row[r].alone_items, .count = 2,
                                                  .gap = 4, .gap_unit = UUI_PX };
            g_page_items[2 + s] = (struct uui_item){ .ops = &uui_layout_ops, .widget = &g_row[r].alone,
                                                     .flags = UUI_FILL_W | UUI_FILL_H };
        } else {
            uui_section_init(&g_sec[s].sc, g_sec[s].title, &g_sec_items[g_sec[s].first], g_sec[s].count);
            g_page_items[2 + s] = (struct uui_item){ .ops = &uui_section_ops, .widget = &g_sec[s].sc,
                                                     .flags = UUI_FILL_W };
        }
    }
}

// THE WRAPPED WORDS ARE COUNTED AT THE WIDTH THE LAST LAYOUT GAVE, then
// laid out again -- which settles, as width never depends on height
// (uui_setting_row.h); a scroll bar appearing narrows the page, hence a
// few passes. Returns 1 if anything moved.
static int refit(int w, int h) {
    int page = uui_sidebar_selected_id(&g_pages), moved = 0;
    for (int pass = 0; pass < 3 && w > 0 && h > 0; pass++) {
        int changed = !g_page_items[1].hidden && uui_label_fit_wrap(&g_note, 4);
        for (int i = 0; i < g_rows; i++)
            if (g_row[i].page == page && uui_setting_row_fit(&g_row[i].sr)) changed = 1;
        if (!changed) break;
        moved = 1;
        uui_scrollview_content_changed(&g_page_sv);
        uui_layout_run(&g_root_l, 0, 0, w, h);
    }
    return moved;
}

// Before the window paints, so no frame shows a cut line -- but AFTER this
// frame's layout was logged and routed: a fit that moved anything asks for
// one more frame, whose layout is the settled one.
static void on_draw(struct uapp_window *w, struct uapp_draw *d) {
    if (refit(d->surface->w, d->surface->h)) uapp_window_redraw(w);
}

int uui_prefs_open(struct uapp *a) {
    if (g_win || g_d.page_count <= 0) return 0;
    bound_to_controls();

    uui_sidebar_init(&g_pages, 0, 0, 0, 0, g_d.pages, g_d.page_count);
    g_pages.bg = UUI_ROLE(panel_bg);
    g_pages.fg = UUI_ROLE(text);
    g_pages.navview = 1;   // System Settings': a soft fill, the accent pill at its edge
    uui_label_init(&g_heading, g_heading_text);
    g_heading.font = ugfx_font_title();
    uui_label_init(&g_note, 0);
    g_note.dim = 1;
    uui_label_set_wrap(&g_note, 1);   // grown to its text by on_draw's fit
    uui_label_init(&g_spacer, "");
    uui_button_init(&g_defaults, 0, 0, 0, 0, "Defaults", UUI_ROLE(control_bg), UUI_ROLE(text), ID_DEFAULTS);
    uui_button_init(&g_ok, 0, 0, 0, 0, "OK", UUI_ROLE(accent), UUI_ROLE(accent_text), ID_OK);
    uui_button_init(&g_cancel, 0, 0, 0, 0, "Cancel", UUI_ROLE(control_bg), UUI_ROLE(text), ID_CANCEL);

    g_focusables[0] = (struct uui_focusable){ &g_pages, &uui_sidebar_ops };
    g_focusables[1] = (struct uui_focusable){ &g_ok, &uui_button_ops };
    g_focusables[2] = (struct uui_focusable){ &g_cancel, &uui_button_ops };
    g_page_items[0] = (struct uui_item){ .ops = &uui_label_ops, .widget = &g_heading,
                                         .flags = UUI_FILL_W, .name = "heading" };
    g_page_items[1] = (struct uui_item){ .ops = &uui_label_ops, .widget = &g_note,
                                         .flags = UUI_FILL_W, .name = "note" };
    build_cards();
    int first = g_d.first_page >= 0 && g_d.first_page < g_d.page_count ? g_d.first_page : 0;
    show_page(first);
    uui_sidebar_select_id(&g_pages, first);

    g_page_l = (struct uui_layout){ .dir = UUI_COLUMN, .items = g_page_items, .count = 2 + g_nsec,
                                    .margin = 16, .gap = 12, .gap_unit = UUI_PX };
    g_body_items[0] = (struct uui_item){ .ops = &uui_sidebar_ops, .widget = &g_pages, .id = ID_PAGES,
                                         .flags = UUI_FILL_H, .name = "pages",
                                         .main_size = ugfx_char_advance('n') * 22 };
    uui_scrollview_init(&g_page_sv, &g_page_l);
    g_page_sv.bg = UUI_ROLE(panel_bg);   // one grey under sidebar and cards, as System Settings
    g_body_items[1] = (struct uui_item){ .ops = &uui_scrollview_ops, .widget = &g_page_sv,
                                         .flags = UUI_FILL_W | UUI_FILL_H, .name = "page" };
    // ONE PAGE HAS NO SIDEBAR -- nothing to choose between (KDE's one-page
    // Configure dialogs): the page alone, and the ring starts after it.
    int one = g_d.page_count == 1;
    g_body_l = (struct uui_layout){ .dir = UUI_ROW, .items = g_body_items + one, .count = 2 - one,
                                    .margin = 1 };
    g_button_items[0] = (struct uui_item){ .ops = &uui_button_ops, .widget = &g_defaults,
                                           .id = ID_DEFAULTS, .name = "defaults" };
    g_button_items[1] = (struct uui_item){ .ops = &uui_label_ops, .widget = &g_spacer,
                                           .flags = UUI_FILL_W };
    g_button_items[2] = (struct uui_item){ .ops = &uui_button_ops, .widget = &g_ok,
                                           .id = ID_OK, .name = "ok" };
    g_button_items[3] = (struct uui_item){ .ops = &uui_button_ops, .widget = &g_cancel,
                                           .id = ID_CANCEL, .name = "cancel" };
    g_button_l = (struct uui_layout){ .dir = UUI_ROW, .items = g_button_items, .count = 4,
                                      .margin = 10 };
    g_root_items[0] = (struct uui_item){ .ops = &uui_layout_ops, .widget = &g_body_l,
                                         .flags = UUI_FILL_W | UUI_FILL_H };
    g_root_items[1] = (struct uui_item){ .ops = &uui_layout_ops, .widget = &g_button_l,
                                         .flags = UUI_FILL_W };
    g_root_l = (struct uui_layout){ .dir = UUI_COLUMN, .items = g_root_items, .count = 2,
                                    .margin = 1, .gap = 1 };
    uui_focus_init(&g_focus, g_focusables + one, g_nfocus - one);
    for (int k = 0; k < g_nfocus; k++)
        g_focus_page[k] = k >= 3 ? &g_page_items[2 + g_row[g_focus_row[k]].section] : 0;
    g_focus.page = g_focus_page + one;
    // The sidebar first, as KDE's; with none, the first row's control.
    uui_focus_set(&g_focus, one && g_nfocus > 3 ? 3 - one : 0);

    int w = g_d.w > 0 ? g_d.w : ugfx_char_advance('n') * 96;
    int h = g_d.h > 0 ? g_d.h : ugfx_char_h() * 30;
    int min_w = 0;
    fit_pages(&w, &h, &min_w);
    show_page(first);
    // OPENED CLEAR OF THE TASKBAR: the tallest page's height may pass the
    // screen's, and the page scrolls -- KWin and Mutter constrain a new
    // window to the work area, which the toolkit's screen clamp does not.
    struct query_display disp;
    if (sys_query_record(QUERY_DISPLAY, 0, &disp, sizeof disp) >= (int)sizeof disp && disp.height > 0 &&
        h > (int)disp.height * 4 / 5)
        h = (int)disp.height * 4 / 5;

    struct uapp_window_desc d = {
        .title = g_d.title,
        .w = w,
        .h = h,
        .flags = UAPP_WIN_MODAL | UAPP_WIN_RESIZABLE,
        .min_w = min_w,
        .min_h = ugfx_char_h() * 14,
        .widgets = g_root_items,
        .widget_count = 2,
        .layout = &g_root_l,
        .focus = &g_focus,
        .on_widget = on_widget,
        .on_action = on_action,
        .on_key = on_key,
        .on_close = on_close,
        .on_draw = on_draw,
        .log_prefix = g_d.log_prefix,
    };
    g_win = uapp_window_open(a, &d);
    return g_win != 0;
}
