// Layout, drawing, and the geometry a test asserts on.
//
// One of the File Manager's units -- see fm_internal.h for what is
// where and why these share their state directly.
#include "fm_internal.h"
#include "ui/uui_dialog.h"
#include "ui/utheme.h"
#include "base/ulog.h"
#include "base/human.h"
#include "base/ugrow.h"
#include "ui/uui_toast.h"
#include "ui/uui_ctxmenu.h"
#include "ui/uui_anim.h"
#include "ui/uui_primitives.h"
#include "media/icon_cache.h"
#include <string.h>
#include <stdio.h>
#include "kappend.h"

// --- layout and drawing ------------------------------------------------
//
// THE ONE BAR (docs/decisions/gui-desktop.md): one header row across the
// window -- Back/Forward, the breadcrumb capsule (or the search field in
// its place), search, the view switch, the menu -- then, under it, the
// places column on the chrome grey and beside it the panes on the plain
// ground, the selection bar floating over the active one's foot. No
// command bar, no status bar.

// The search strip under the bar: 0 while there is no query; a second
// line for the filter chips when they do not fit beside the switch
// (layout_all() decides, on_draw() paints what it decided).
// THE OPEN MENU: a bar button's drop-down (g_ctx), or the right-click one,
// which is the toolkit's (uapp_context_menu()).
static const struct uui_menubar *open_menu(void) {
    return uui_ctxmenu_is_open() ? uui_ctxmenu_menu() : &g_ctx;
}

static int strip_line_h(void) { return ugfx_char_h() + 16; }
static int g_strip_lines = 1;
static int strip_h(void) { return search_strip_shown() ? strip_line_h() * g_strip_lines : 0; }
static const char *LOOK_IN = "Look in";

// The Image Viewer's neutral chrome (the design language): the places
// column on UTHEME_CHROME, hairlines a darker step, the content and its
// header row on the plain ground.
static uint32_t chrome(void)      { return UTHEME_CHROME; }
static uint32_t chrome_line(void) { return ugfx_blend(UTHEME_CHROME, ugfx_rgb(0, 0, 0), 34); }
// The header row's rule: a faint one, the row being the content's own ground.
static uint32_t bar_line(void)    { return ugfx_blend(UTHEME_PANEL_BG, UTHEME_TEXT, 16); }
// A step off the ground, as Explorer's search options bar.
static uint32_t strip_bg(void) { return ugfx_blend(UTHEME_PANEL_BG, chrome(), 128); }

// Where the content column starts: right of the places and their divider.
static int g_tx;

// The Operations panel's caption band: "Operations \xb7 1 running \xb7 2
// waiting", a rule above it parting it from the panes.
static int ops_header_h(void) { return ugfx_char_h() + 10; }

static void ops_header_draw(struct ugfx_surface *s, int cw) {
    int y = g_ops.y - ops_header_h(), x = g_tx, w = cw - g_tx;
    ugfx_fill_rect(s, x, y, w, ops_header_h(), strip_bg());
    ugfx_fill_rect(s, x, y, w, 1, chrome_line());
    char t[96];
    int waiting = fm_job_waiting();
    struct k_text ot;
    K_TEXT_OVER(&ot, t);
    k_append(&ot, "Operations");
    if (fm_job_running()) k_append(&ot, " \xb7 1 %s", fm_job_paused() ? "paused" : "running");
    if (waiting) k_append(&ot, " \xb7 %d waiting", waiting);
    ugfx_draw_string_clipped(s, x + 12, y + (ops_header_h() - ugfx_char_h()) / 2, w - 24, t,
                             UTHEME_TEXT, strip_bg());
}

// The header row: the breadcrumb capsule with room above and below,
// or the buttons if they are taller.
static int pad8(void) { return ugfx_px(8); }
static int path_h(void) {
    int ph;
    uui_pathbar_ops.natural_size(&g_path, 0, &ph);
    return ph + ugfx_px(4);
}
static int navrow_h(void) {
    int nh = uui_toolbar_height(&g_nav), ph = path_h() + 2 * pad8();
    return nh + 2 * pad8() > ph ? nh + 2 * pad8() : ph;
}

// THE CAPSULE GREY of the breadcrumb (uui_pathbar.c's `capsule` look),
// which the search field and an inactive pane's path strip wear too.
static uint32_t capsule_bg(void) { return uui_pathbar_capsule_bg(); }

// A capsule field's ground: `bg`, ringed in the accent while it has the
// keyboard (a frameless, bare uui_textbox sits inside it).
static void capsule_draw(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t bg, int ring) {
    if (w <= 0 || h <= 0) return;
    if (ring) {
        uui_fill_round_rect(s, x, y, w, h, UUI_CAPSULE, UTHEME_ACCENT);
        uui_fill_round_rect(s, x + 2, y + 2, w - 4, h - 4, UUI_CAPSULE, bg);
    } else {
        uui_fill_round_rect(s, x, y, w, h, UUI_CAPSULE, bg);
    }
}

// THE SEARCH FIELD is the breadcrumb's capsule with the search icon inside
// (GNOME Files'), and a fresh note at its right end, as on the path: the
// path is hidden while it is up, and a note said then must still be seen.
static int g_scap_x, g_scap_y, g_scap_w, g_scap_h, g_snote_w;
static const char *search_note(void) {
    return g_path.note == g_stat_note && g_stat_note[0] ? g_stat_note : 0;
}
static int search_icon_x(void) { return g_scap_x + g_scap_h / 3; }

// Each pane carries its OWN path above it in SPLIT view -- an address
// bar (a uui_textbox, see fm_internal.h) -- since one breadcrumb cannot
// say where two panes are. One pane needs none: the breadcrumb is it.
// A capsule with air round it, in the one bar's language.
static int addr_air(void) { return ugfx_px(3); }
static int panehdr_h(void) {
    if (g_single) return 0;
    int h;
    uui_textbox_natural_size(&g_addr[0], 0, &h);
    return h + 2 * addr_air();
}

// THE ACTIVE PANE IS ITS PATH STRIP, an accent capsule -- the inactive
// one's the quiet capsule grey, and its selection drawn without the focus
// edge. There is no frame round either listing (Dolphin's split view says
// it the same way, by its URL navigator). While it is EDITED the strip is
// a field, white with a caret and an accent ring: typing over the accent
// is unreadable. on_draw() paints the capsule; the field inside is bare.
static uint32_t addr_ground(int i) {
    return g_addr_edit == i ? UTHEME_WHITE : i == g_active ? UTHEME_ACCENT : capsule_bg();
}
static void addr_style(int i) {
    struct uui_textbox *f = &g_addr[i];
    f->frameless = f->bare = 1;
    f->bg = addr_ground(i);
    f->fg = g_addr_edit != i && i == g_active ? UUI_ROLE(accent_text) : UUI_ROLE(text);
    f->border = UUI_ROLE(accent);
    // Re-synced from the pane while nobody is typing in it, so a
    // navigation by any other route (Enter, Backspace, the tree) shows
    // up here without the field having to be told.
    if (g_addr_edit != i && strcmp(uui_textbox_text(f), uui_fileview_dir(&g_pane[i])) != 0)
        uui_textbox_init(f, uui_fileview_dir(&g_pane[i]));
}

// What a pane or the side column must keep however hard the divider is
// dragged. Font-derived: eight columns is about the least in which a
// filename is still a filename, not a pixel count that stops meaning
// anything at another font size.
static int min_col_w(void) { return ugfx_char_w() * 8; }

// The box the undo toast centres in: the active listing, less the
// selection bar's room while it is up, so the two never overlap.
static void toast_box(int *x, int *y, int *w, int *h) {
    const struct uui_table *t = &active()->table;
    *x = t->x; *y = t->y; *w = t->w; *h = t->h;
    if (!widget_by_id(ID_SELBAR)->hidden) *h -= uui_selbar_room() - ugfx_char_h();
}

void layout_all(int cw, int ch) {
    int nh = navrow_h();

    // The context menu and the drop-downs have no strip of their own;
    // only their popup bounds matter, and they are the whole window.
    uui_menubar_set_geometry(&g_ctx, 0, 0, 0, 0);
    uui_dialog_set_bounds(&g_dialog, 0, 0, cw, ch);

    // --- the side column, under the one bar ------------------------------
    // THE SIDE COLUMN is the navigation tree (fm_tree.c): the places, then
    // the drives, whose folders open under them when the folder tree is
    // on. uui_places is not drawn here; it is the tree's source of rows.
    int split_w = uui_splitter_thickness();
    int minw = min_col_w();
    // THE SAME WIDTH IN EVERY MODE -- one pane, two, the details pane: the
    // track is the whole window and keeps room for two panes whatever is
    // showing, so only the panes beside it give when another opens.
    uui_splitter_set_track(&g_tree_split, 0, cw, minw, 2 * minw + split_w);
    int side_w = uui_splitter_before(&g_tree_split);
    // ONE HAIRLINE per divider, in the middle of its band: the band is the
    // grab zone (wider than the line, as every splitter's), and what is on
    // either side runs up to the line rather than leaving a strip of ground.
    int half = split_w / 2;
    g_places.bg = chrome();
    g_tree_split.line = chrome_line();
    // The places column's look, the file chooser's too (ui/uui_places.h).
    uui_places_tree_look(&g_tree);
    uui_places_ops.set_geometry(&g_places, 0, nh, side_w + half, 0);
    uui_tree_ops.set_geometry(&g_tree, 0, nh, side_w + half, ch - nh);
    uui_splitter_set_geometry(&g_tree_split, uui_splitter_pos(&g_tree_split), nh, split_w, ch - nh);
    int tx = side_w + half + 1;
    g_tx = tx;

    // --- the one bar, the window's full width ---------------------------
    // ACROSS THE WHOLE WINDOW, the places column and the content under it
    // -- Windows 11 Explorer's and Dolphin's shape, so the active title-bar
    // tab (filled in the bar's colour by the compositor) opens into the bar
    // rather than reading as part of a full-height sidebar.
    int nw, nth, tw, tth;
    uui_toolbar_natural_size(&g_nav, &nw, &nth);
    uui_toolbar_ops.set_geometry(&g_nav, pad8(), (nh - nth) / 2, nw, nth);
    g_nav.bg = UTHEME_PANEL_BG;
    uui_toolbar_natural_size(&g_toolbar, &tw, &tth);
    int rx = cw - tw - pad8();
    uui_toolbar_ops.set_geometry(&g_toolbar, rx, (nh - tth) / 2, tw, tth);
    g_toolbar.bg = UTHEME_PANEL_BG;
    int fh = path_h();
    int px = pad8() + nw + pad8() / 2, pw = rx - pad8() - px;
    if (pw < 40) pw = 40;
    // THE SEARCH FIELD STANDS IN THE PATH'S PLACE while it is up -- GNOME
    // Files' search bar -- and the breadcrumb is not drawn or hit.
    int searching = search_field_shown();
    widget_by_id(ID_PATH)->hidden = searching;
    widget_by_id(ID_SEARCH)->hidden = !searching;
    uui_pathbar_ops.set_geometry(&g_path, px, (nh - fh) / 2, pw, fh);
    g_scap_x = px; g_scap_y = (nh - fh) / 2; g_scap_w = pw; g_scap_h = fh;
    {
        const char *sn = searching ? search_note() : 0;
        g_snote_w = sn ? ugfx_text_width(sn) + 2 * pad8() : 0;
        if (g_snote_w > pw / 3) g_snote_w = pw / 3;
        int fx = search_icon_x() + ugfx_char_h() + ugfx_px(4);
        int fw = px + pw - fh / 3 - g_snote_w - fx;
        uui_textbox_set_geometry(&g_search, fx, g_scap_y, fw > 0 ? fw : 0, fh);
    }
    g_search.frameless = g_search.bare = 1;
    g_search.bg = capsule_bg();

    // --- the Operations panel, at the content column's foot --------------
    // While anything runs or waits: the rows are asked for every layout,
    // so a row's figures move on the tick that repaints them.
    // A ROW FOR EVERY OPERATION, the array grown to fit; the panel takes
    // at most half the window, the rest stay counted ("N waiting") until
    // the ones above them finish.
    static struct uui_xfer *rows;
    static int rows_cap;
    int want = fm_job_row_count();
    int fit = (ch / 2 - ops_header_h()) / uui_transfers_row_h();
    if (fit < 1) fit = 1;
    if (want > fit) want = fit;
    if (want > 0 && !UGROW(rows, rows_cap, want)) {
        ulogf("files: out of memory for %d operation rows\n", want);
        want = rows_cap;
    }
    g_ops.count = want > 0 ? fm_job_rows(rows, want) : 0;
    g_ops.items = rows;
    int oph = g_ops.count ? ops_header_h() + g_ops.count * uui_transfers_row_h() : 0;
    widget_by_id(ID_OPS)->hidden = !oph;
    if (oph) uui_transfers_ops.set_geometry(&g_ops, tx, ch - oph + ops_header_h(), cw - tx,
                                            oph - ops_header_h());

    // --- the search strip: Look in, the switch, the status, Stop ---------
    // THE CHIPS WRAP TO A SECOND LINE when the content column is too narrow
    // for them beside the switch -- folding them behind "See more" hid the
    // filters.
    g_strip_lines = 1;
    int sh = strip_h();
    widget_by_id(ID_SCOPE)->hidden = !sh;
    widget_by_id(ID_SEARCH_STOP)->hidden = !sh || !search_running();
    widget_by_id(ID_FILTERS)->hidden = !sh;
    if (sh) {
        int lh = strip_line_h();
        int lx = tx + 12 + ugfx_text_width(LOOK_IN) + 10;
        int sw, shh;
        uui_segmented_natural_size(&g_scope_seg, &sw, &shh);
        uui_segmented_set_geometry(&g_scope_seg, lx, nh + (lh - shh) / 2);
        int right = cw - 10;
        if (search_running()) {
            int bw, bh;
            uui_button_natural_size(&g_search_stop, &bw, &bh);
            uui_button_set_geometry(&g_search_stop, cw - bw - 10, nh + (lh - bh) / 2, bw, bh);
            right = cw - bw - 20;
        }
        // The chips after the switch, ahead of the search's count: that
        // is in the breadcrumb's place too, the filters are nowhere else.
        int fx = g_scope_seg.x + sw + 12, fy = nh, fw, fh2;
        uui_toolbar_natural_size(&g_filter_bar, &fw, &fh2);
        if (fw > right - fx && fw <= cw - 10 - (tx + 12)) {
            g_strip_lines = 2;
            fx = tx + 12;
            fy = nh + lh;
            right = cw - 10;
            sh = strip_h();
        }
        int room = right - fx;
        if (fw > room) fw = room > 0 ? room : 0;
        uui_toolbar_ops.set_geometry(&g_filter_bar, fx, fy + (lh - fh2) / 2, fw, fh2);
        g_filter_bar.bg = strip_bg();
    }

    // --- the body: panes | details pane ---------------------------------
    int top = nh + sh;
    int body_h = ch - top - oph;
    int dw = g_dpane ? details_width(cw - tx) : 0;
    int right_edge = cw - dw;
    widget_by_id(ID_DP_OPEN)->hidden = !g_dpane;
    widget_by_id(ID_DP_PROPS)->hidden = !g_dpane;
    if (g_dpane) details_layout(right_edge, top, dw, body_h);
    int pw2 = right_edge - tx;

    // The Save bar, over the panes, while the active one is in a share
    // opened for the session (fm_network.c).
    int nb = 0;
    widget_by_id(ID_NETBAR)->hidden = !net_bar_wanted();
    if (!widget_by_id(ID_NETBAR)->hidden) {
        int nbw;
        uui_infobar_ops.natural_size(&g_netbar, &nbw, &nb);
        uui_infobar_ops.set_geometry(&g_netbar, tx, top, pw2, nb);
    }
    int hdr = panehdr_h();
    int panes_y = top + nb + hdr;
    int panes_h = body_h - nb - hdr;
    if (panes_h < 1) panes_h = 1;

    selbar_sync();
    // ROOM UNDER THE LAST ROW for the selection bar, while it is up, in
    // the pane it floats over: the last row scrolls clear of the card.
    int bar_up = g_selbar.selected > 0 && g_opt.selbar;
    for (int i = 0; i < 2; i++) g_pane[i].tail_px = bar_up && i == g_active ? uui_selbar_room() : 0;

    if (g_single) {
        // Both panes get the full rect; only the active one is SHOWN.
        // The hidden one keeps sane geometry so nothing draws from junk
        // the frame it comes back.
        uui_fileview_set_geometry(&g_pane[0], tx, panes_y, pw2, panes_h);
        uui_fileview_set_geometry(&g_pane[1], tx, panes_y, pw2, panes_h);
    } else {
        uui_splitter_set_track(&g_pane_split, tx, right_edge, minw, minw);
        int sx = uui_splitter_pos(&g_pane_split);
        uui_fileview_set_geometry(&g_pane[0], tx, panes_y,
                                   uui_splitter_before(&g_pane_split) + half, panes_h);
        uui_splitter_set_geometry(&g_pane_split, sx, top + nb, split_w, body_h - nb);
        uui_fileview_set_geometry(&g_pane[1], sx + half + 1, panes_y,
                                   right_edge - sx - half - 1, panes_h);
    }

    // The address bars sit in the strip above each pane, same width --
    // split view only.
    for (int i = 0; i < 2; i++) {
        int bx, by, bw2, bh2;
        uui_fileview_ops.bounds(&g_pane[i], &bx, &by, &bw2, &bh2);
        // Inside its capsule (on_draw()), clear of the round ends.
        int ch2 = hdr - 2 * addr_air(), ex = ch2 / 3;
        uui_textbox_set_geometry(&g_addr[i], bx + addr_air() + ex, by - hdr + addr_air(),
                                 bw2 - 2 * addr_air() - 2 * ex, ch2 > 0 ? ch2 : 0);
        addr_style(i);
    }

    // Visibility is decided beside the geometry: the router skips a
    // hidden item, so a hidden pane cannot be clicked either.
    widget_by_id(ID_LEFT)->hidden  = g_single && g_active != 0;
    widget_by_id(ID_RIGHT)->hidden = g_single && g_active != 1;
    widget_by_id(ID_ADDR_L)->hidden = g_single || widget_by_id(ID_LEFT)->hidden;
    widget_by_id(ID_ADDR_R)->hidden = g_single || widget_by_id(ID_RIGHT)->hidden;
    widget_by_id(ID_TREE)->hidden = 0;
    widget_by_id(ID_PLACES)->hidden = 1;
    widget_by_id(ID_PANE_SPLIT)->hidden = g_single;

    for (int i = 0; i < 2; i++) {
        // NO OUTLINE ROUND A PANE (addr_style() says which is active). The
        // cursor row wears the focus edge in the active pane only: that is
        // what says which row the keys are on.
        uui_fileview_set_active_mark(&g_pane[i], 0, UTHEME_ACCENT);
        g_pane[i].table.focused = (i == g_active);
        // One pane is Explorer, which opens a folder with nothing
        // selected; two are a commander, whose cursor starts on a row.
        g_pane[i].enter_unselected = g_single;
        // Rows with room to breathe, Explorer's details view: the icon
        // plus a few pixels either side.
        g_pane[i].table.row_h = ugfx_char_h() + 8;
    }

    // THE SELECTION BAR, bottom-centre over the active listing.
    {
        const struct uui_table *t = &active()->table;
        widget_by_id(ID_SELBAR)->hidden = !bar_up;
        if (bar_up) uui_selbar_place(&g_selbar, t->x, t->y, t->w, t->h);
    }

    // THE UNDO TOAST, over the active pane's foot (above the selection bar
    // while that is up), and its button over the action slot -- only once
    // the pill has risen, so the button never sits still under a moving pill.
    {
        int bx, by, bw, bh, ax, ay, aw, ah;
        toast_box(&bx, &by, &bw, &bh);
        int risen = uui_anim_now_ns() >= g_toast.t0_ns + (unsigned long long)g_toast.in_ms * 1000000ull;
        int show = risen && uui_toast_action_rect(&g_toast, bx, by, bw, bh, &ax, &ay, &aw, &ah);
        widget_by_id(ID_TOAST)->hidden = !show;
        if (show) {
            g_toast_btn.label = g_toast.action;
            uui_button_set_geometry(&g_toast_btn, ax, ay, aw, ah);
        }
        int show_x = risen && uui_toast_close_rect(&g_toast, bx, by, bw, bh, &ax, &ay, &aw, &ah);
        widget_by_id(ID_TOAST_X)->hidden = !show_x;
        if (show_x) uui_button_set_geometry(&g_toast_x, ax, ay, aw, ah);
    }
}

// docs/gui-guidelines.md: a GUI test asks the app where things are
// rather than re-deriving geometry in Python. The grammar is notepad's
// and imgview's, deliberately -- one parser in tools/.
void log_layout(void) {
    int x, y, w, h;
    for (int i = 0; i < 2; i++) {
        uui_fileview_ops.bounds(&g_pane[i], &x, &y, &w, &h);
        uapp_logf_layout("files: layout pane %d %d %d %d %d\n", i, x, y, w, h);
        uapp_logf_layout("files: layout dir %d %s\n", i, uui_fileview_dir(&g_pane[i]));
        uapp_logf_layout("files: layout rows %d %d\n", i, uui_fileview_row_count(&g_pane[i]));
        // Caption rows (Recent's day bands): the table's view rows past its app rows.
        uapp_logf_layout("files: layout captions %d %d\n", i,
                         uui_table_view_count(&g_pane[i].table) - uui_fileview_row_count(&g_pane[i]));
        // THE SCROLL OFFSET, because a test that cannot see it cannot
        // tell "the view stayed put" from "the view moved and came
        // back". Both modes: icons scroll by PIXEL, details by table
        // row, and only one of the two is meaningful at a time.
        uapp_logf_layout("files: layout scroll %d %d %d\n", i,
                         g_pane[i].icon_scroll, g_pane[i].table.top);
    }
    const char *sel = uui_fileview_selected_name(active());
    uapp_logf_layout("files: layout active %d\n", g_active);
    home_log();   // the home page's tiles and rows, early: a test aims at them
    // EARLY in the block, before the tree's per-row lines: an overflow
    // drops what comes LAST, and these are what a drag test reads.
    // A drag in flight: its size and copy bit, and each pane's drop
    // row (-2 none, -1 the pane, else the row) plus the tree node
    // under it as a PATH ("-" for none), so a test names its target.
    {
        const struct uui_drag *dg = uapp_drag(g_app);
        int live = dg && dg->kind == UUI_DRAG_FILES && uapp_drag_active(g_app);
        int tn = g_tree.drop_node;
        // ...with the pointer, so every motion of a drag is a NEW block:
        // the dedupe would otherwise emit nothing while the pointer
        // moves within one target, and a test confirming "the pointer
        // is over the row for /x" would read no frame at all.
        uapp_logf_layout("files: layout drag %d %d %d %d %d\n", live,
                          live ? dg->count : 0, live ? dg->copy : 0,
                          live ? dg->x : -1, live ? dg->y : -1);
        uapp_logf_layout("files: layout drop %d %d %s\n", g_pane[0].drop_row,
                          g_pane[1].drop_row,
                          tn >= 0 && tn < g_tree_count ? g_tree_path[tn] : "-");
    }
    // THE ROW HEIGHT, because a test aiming at "row 2" otherwise
    // guesses it -- and a guess that is a few pixels out lands on empty
    // space below the last row, which selects nothing and reads exactly
    // like a broken click.
    uapp_logf_layout("files: layout rowh %d\n", uui_table_row_h(&g_pane[0].table));
    // The one bar's right end (search, the view switch, the menu), each
    // with its ICON NAME, which is what a test asks for.
    uui_toolbar_ops.bounds(&g_toolbar, &x, &y, &w, &h);
    uapp_logf_layout("files: layout toolbar %d %d %d %d\n", x, y, w, h);
    uapp_logf_layout("files: layout tbcount %d\n", g_toolbar.count);
    for (int i = 0; uui_toolbar_item_rect(&g_toolbar, i, &x, &y, &w, &h); i++) {
        const char *ic = i < g_toolbar.count && g_toolbar.items[i].icon ? g_toolbar.items[i].icon : "-";
        uapp_logf_layout("files: layout tbitem %d %d %d %d %d %s\n", i, x, y, w, h, ic);
    }
    for (int i = 0; uui_toolbar_item_rect(&g_nav, i, &x, &y, &w, &h); i++)
        uapp_logf_layout("files: layout navitem %d %d %d %d %d\n", i, x, y, w, h);
    // The search field up in the breadcrumb's place, and its rect.
    uapp_logf_layout("files: layout searchfield %d %d %d %d %d\n", search_field_shown(),
                     g_search.x, g_search.y, g_search.w, g_search.h);
    // The breadcrumb's field, which its chips must stay inside.
    uapp_logf_layout("files: layout pathbox %d %d %d %d\n", g_path.x, g_path.y, g_path.w, g_path.h);
    // The search capsule, and the note shown at its right end ("-" none).
    uapp_logf_layout("files: layout searchcap %d %d %d %d %s\n", g_scap_x, g_scap_y, g_scap_w,
                     g_scap_h, search_field_shown() && g_snote_w && search_note() ? search_note() : "-");
    // The popup's rect is the menu's own `menu.popup 0` line now.
    // Depth and the top popup's hot row: the one logged fact that CHANGES
    // as the pointer crosses an open menu. Without it a hover test's
    // frames are identical, the dedup drops them, and "nothing arrived"
    // reads as a wedge.
    const struct uui_menubar *om = open_menu();
    uapp_logf_layout("files: layout menuhot %d %d\n", om->depth, om->depth > 0 ? om->level[0].hot : -1);
    // The details pane, and the facts it shows: its own report, since
    // nothing else on screen says which file it is describing.
    uapp_logf_layout("files: layout dpane %d %s\n", g_dpane,
                      uui_fileview_selected_name(active()) ? uui_fileview_selected_name(active()) : "-");
    uapp_logf_layout("files: layout status %s | %s\n", g_stat_dir, g_stat_items);
    uapp_logf_layout("files: layout notetext %s\n", g_path.note ? g_path.note : "");
    // Whether the search box has the keyboard: a test types only once it
    // does, since a key can overtake the click that gave it focus.
    uapp_logf_layout("files: layout searching %d\n", g_search_on);
    char fs[64];
    filter_describe(fs, sizeof fs);
    uapp_logf_layout("files: layout filter %d %s\n", search_strip_shown(), fs);
    uapp_logf_layout("files: layout split %d %d\n",
          uui_splitter_frac(&g_tree_split), uui_splitter_frac(&g_pane_split));
    for (int i = 0; i < 2; i++) {
        const struct uui_splitter *sp = i ? &g_pane_split : &g_tree_split;
        uui_splitter_ops.bounds(sp, &x, &y, &w, &h);
        uapp_logf_layout("files: layout splitbox %d %d %d %d %d\n", i, x, y, w, h);
    }
    uapp_logf_layout("files: layout view %d %d single %d tree %d %d\n",
          (int)g_pane[0].mode, (int)g_pane[1].mode, g_single, g_tree_on,
          g_tree_on ? g_tree_count : 0);
    {   // the side column is always the tree (fm_tree.c)
        uui_tree_ops.bounds(&g_tree, &x, &y, &w, &h);
        uapp_logf_layout("files: layout treebox %d %d %d %d %d %d\n", x, y, w, h,
              uui_tree_row_h(&g_tree), uui_tree_selected_id(&g_tree));
        // The selected node as a PATH, and the visible-row count -- a
        // test asserting "the tree followed" needs the path, and "it
        // expanded" needs the rows.
        int tid = uui_tree_selected_id(&g_tree);
        uapp_logf_layout("files: layout treesel %s %d\n",
              tid >= 0 && tid < g_tree_count ? g_tree_path[tid] : "-",
              uui_tree_visible_count(&g_tree));
        // Each VISIBLE row's path, so a test can aim at "the row for
        // /x" rather than hover down the rows reading hits back.
        int vis = uui_tree_visible_rows(&g_tree);
        for (int r = 0; r < vis; r++) {
            int node = uui_tree_node_at_row(&g_tree, g_tree.top + r);
            if (node < 0 || node >= g_tree_count) break;
            uapp_logf_layout("files: layout treerow %d %s\n", r,
                             g_tree_path[node][0] ? g_tree_path[node] : "-");
        }
    }
    uapp_logf_layout("files: layout selected %s\n", sel ? sel : "-");
    // ...and how its caption wraps under its icon, the lines joined by '|'.
    if (sel && active()->mode == UUI_FILEVIEW_ICONS) {
        char lb[160];
        uui_fileview_label_lines(active(), sel, lb, sizeof lb);
        uapp_logf_layout("files: layout label %s\n", lb);
    }
    // The active pane's group captions, top to bottom ("-" for none):
    // what a Group by test asserts, in the words a person reads.
    {
        const struct uui_table *t = &active()->table;
        char caps[256] = "", title[48];
        int n = uui_table_view_count(t);
        for (int v = 0; v < n && t->group_title; v++) {
            int g = uui_table_caption_at(t, v);
            if (g < 0) continue;
            t->group_title(t->ctx, g, title, sizeof title);
            if (strlen(caps) + strlen(title) + 2 >= sizeof caps) break;
            if (caps[0]) strlcat(caps, "|", sizeof caps);
            strlcat(caps, title, sizeof caps);
        }
        uapp_logf_layout("files: layout groups %d %s\n", active()->group_by, caps[0] ? caps : "-");
    }
    uapp_logf_layout("files: layout modal %d\n", (int)g_modal);
    // An in-place rename, per pane, and what its field holds.
    uapp_logf_layout("files: layout renaming %d %d %s\n", g_pane[0].renaming, g_pane[1].renaming,
                     active()->renaming ? uui_textbox_text(&active()->rename_box) : "-");
    // The note, which is where a refusal is said (the path's right end shows it).
    uapp_logf_layout("files: layout note %s\n", g_stat_note);
    // Which address bar is being edited, -1 for none -- and its text,
    // since "the field holds what was typed" is what a test asserts.
    uapp_logf_layout("files: layout addr %d %s\n", g_addr_edit,
                      g_addr_edit >= 0 ? uui_textbox_text(&g_addr[g_addr_edit]) : "-");
    // WHERE ROW 0 ACTUALLY STARTS, per pane. A test that derives it as
    // "pane top + n * row height" is off by the column header and lands
    // on the row above -- silently, since a neighbouring row is a
    // perfectly plausible thing to have clicked.
    for (int i = 0; i < 2; i++)
        uapp_logf_layout("files: layout rowy %d %d\n", i,
                          g_pane[i].table.y + uui_table_header_h(&g_pane[i].table));

    // The DIMMED count per pane -- a staged cut, which is otherwise only
    // visible as a shade of grey no test can assert on.
    uapp_logf_layout("files: layout dim %d %d\n", g_pane[0].dim_count,
                      g_pane[1].dim_count);
    // ...and whether a Cancel is offered -- the Operations panel is up --
    // which is exactly "is an operation running or waiting" as far as
    // anything on screen is concerned. The rows are the panel's own
    // `ops.*` lines.
    uapp_logf_layout("files: layout cancel %d\n", widget_by_id(ID_OPS)->hidden ? 0 : 1);
    uapp_logf_layout("files: layout marked %d %d\n", uui_fileview_mark_count(&g_pane[0]),
          uui_fileview_mark_count(&g_pane[1]));
    // ...and the hovered row as a VIEW position too. `hover` above is a
    // SOURCE row, which a test cannot turn back into a screen row -- so
    // aiming the pointer at "the third row down" had no way to confirm
    // it got there, and an 18px row plus pointer acceleration means it
    // often did not.
    for (int i = 0; i < 2; i++)
        uapp_logf_layout("files: layout hoverv %d %d\n", i,
                          uui_table_view_row(&g_pane[i].table,
                                              g_pane[i].table.hovered));
    uapp_logf_layout("files: layout hover %d %d\n", g_pane[0].table.hovered,
          g_pane[1].table.hovered);
    for (int i = 0; i < 2; i++) {
        // The GRID's first cell: on the home page the folders before it are tiles.
        int t0, nt = uui_fileview_tiles(&g_pane[i], &t0), v0 = nt && t0 == 0 ? nt : 0;
        int cx, cy, cw2, ch2;
        if (!uui_fileview_cell_rect(&g_pane[i], v0, &cx, &cy, &cw2, &ch2))
            continue;
        int cols = 1, xx, yy, ww, hh;
        while (uui_fileview_cell_rect(&g_pane[i], v0 + cols, &xx, &yy, &ww, &hh) &&
                yy == cy)
            cols++;
        uapp_logf_layout("files: layout cellgrid %d %d %d %d %d %d\n", i,
              cx, cy, cw2, ch2, cols);
    }
    uapp_logf_layout("files: layout job %d %d\n", g_job_at, g_job_count);
    // ...and its row count as ONE line: the popup's own per-row lines
    // are what overflow the layout block, and a count is the fact a
    // test wants ("Edit in Notepad is there, or is not").
    uapp_logf_layout("files: layout ctx %d %d\n", uui_menubar_is_open(open_menu()),
                      uui_menubar_is_open(open_menu()) ? g_ctx_rows : 0);
    // Whether the conflict dialog is UP. A test that sleeps and then
    // types is a test whose keys go to the listing when the dialog is
    // half a second late -- and Enter on a listing descends.
    // ...and WHICH BUTTON a Return would commit. A test that counts
    // arrow presses is measuring its own keystroke delivery, not the
    // dialog (four sent, three arrived, and "Rename" read as broken).
    {
        int bx, by, bw, bh, tx, ty, tw, th;
        toast_box(&bx, &by, &bw, &bh);
        if (uui_toast_rect(&g_toast, bx, by, bw, bh, &tx, &ty, &tw, &th))
            uapp_logf_layout("files: layout toast %d %d %d %d %d %d %d %d %d %s\n", tx, ty, tw, th,
                              widget_by_id(ID_TOAST)->hidden ? 0 : 1,
                              g_toast_btn.x, g_toast_btn.y, g_toast_btn.w, g_toast_btn.h,
                              g_toast.action[0] ? g_toast.action : "-");
    }
    // LAST UNCONDITIONAL LINE: the tests read a report as whole once it arrives.
    uapp_logf_layout("files: layout dialog %d %d\n",
                      uui_dialog_is_open(&g_dialog), g_dialog.hot);
    if (uui_menubar_popup_rect(open_menu(), 0, &x, &y, &w, &h))
        uapp_logf_layout("files: layout ctxbox %d %d %d %d\n", x, y, w, h);
}

void on_draw(struct uapp *a, struct uapp_draw *d) {
    compress_sync();   // the Compress dialog's rows follow its choices
    layout_all(d->surface->w, d->surface->h);
    int cw = d->surface->w, nh = navrow_h(), tx = g_tx;
    // The bar's ground and its rule, the window's full width; the content
    // column's ground under it. The places column paints itself (the tree,
    // on the chrome grey) and the splitter draws the hairline at tx - 1.
    ugfx_fill_rect(d->surface, 0, 0, cw, nh, UTHEME_PANEL_BG);
    ugfx_fill_rect(d->surface, tx, nh, cw - tx, d->surface->h - nh, UTHEME_PANEL_BG);
    ugfx_fill_rect(d->surface, 0, nh - 1, cw, 1, bar_line());
    int sh = strip_h();
    if (sh) {
        int y = nh;
        uint32_t sbg = strip_bg();
        ugfx_fill_rect(d->surface, tx, y, cw - tx, sh, sbg);
        ugfx_fill_rect(d->surface, tx, y + sh - 1, cw - tx, 1, bar_line());
        uint32_t dim = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);
        int ty = y + (strip_line_h() - ugfx_char_h()) / 2;
        ugfx_draw_string_clipped(d->surface, tx + 12, ty, cw - tx, LOOK_IN, dim, sbg);
        if (search_scope(uui_fileview_dir(active()))) {
            char st[96];
            search_status(st, sizeof st);
            int sx = g_strip_lines > 1 ? g_scope_seg.x + g_scope_seg.w + 16 : g_filter_bar.x + g_filter_bar.w + 16;
            int right = widget_by_id(ID_SEARCH_STOP)->hidden ? cw - 10 : g_search_stop.x - 10;
            if (right - sx >= ugfx_char_w() * 12)   // else the breadcrumb's alone
                ugfx_draw_string_elided(d->surface, sx, ty, right - sx, st, dim, sbg);
        }
    }
    // The capsules the bare fields sit in: the search field, the panes' paths.
    if (search_field_shown()) {
        capsule_draw(d->surface, g_scap_x, g_scap_y, g_scap_w, g_scap_h, capsule_bg(), g_search.active);
        uint32_t dim = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);
        const struct uimg *ico = icon_get("tb-find", ugfx_char_h());
        if (ico) ugfx_blit_tinted(d->surface, search_icon_x(), g_scap_y + (g_scap_h - ico->h) / 2,
                                  ico->w, ico->h, ico->px, ico->w, dim);
        const char *sn = search_note();
        if (sn && g_snote_w)
            ugfx_draw_string_elided(d->surface, g_scap_x + g_scap_w - g_scap_h / 3 - g_snote_w + pad8(),
                                    g_scap_y + (g_scap_h - ugfx_char_h()) / 2, g_snote_w - pad8(),
                                    sn, dim, capsule_bg());
    }
    for (int i = 0; i < 2 && !g_single; i++) {
        if (widget_by_id(i ? ID_ADDR_R : ID_ADDR_L)->hidden) continue;
        int bx, by, bw2, bh2, a = addr_air(), hdr = panehdr_h();
        uui_fileview_ops.bounds(&g_pane[i], &bx, &by, &bw2, &bh2);
        capsule_draw(d->surface, bx + a, by - hdr + a, bw2 - 2 * a, hdr - 2 * a,
                     addr_ground(i), g_addr_edit == i);
    }
    if (g_dpane) details_draw(d->surface);
    if (!widget_by_id(ID_OPS)->hidden) ops_header_draw(d->surface, cw);
    log_layout();
    // AFTER the app's own report: tools/tests/sweep/filemanager_test.py takes `pane 0`
    // as the start of a frame, so the widgets' lines must follow it.
    uapp_log_layout(a, "files");   // the widgets by name (ui/uui_describe.h)
}

void on_draw_over(struct uapp *a, struct uapp_draw *d) {
    (void)a;
    // Only the undo toast, and NOT while a menu or a dialog is up:
    // anything drawn here sits on top of the router's overlays.
    if (!g_toast.shown || uui_menubar_is_open(open_menu()) || uui_dialog_is_open(&g_dialog)) return;
    int bx, by, bw, bh;
    toast_box(&bx, &by, &bw, &bh);
    uui_toast_draw(d->surface, &g_toast, bx, by, bw, bh, uui_anim_now_ns());
    if (!widget_by_id(ID_TOAST)->hidden) uui_button_draw_one(d->surface, &g_toast_btn);
    if (!widget_by_id(ID_TOAST_X)->hidden) uui_button_draw_one(d->surface, &g_toast_x);
}

// Which VISIBLE pane holds this point, or -1. The pane's RECT, so a
// right-click on the empty space below the rows still gets a menu
// (Paste and New folder need no row) -- and not uui_fileview_hit(),
// which answers a ROW INDEX with -1 for a miss: tested as a boolean, a
// miss on the left pane read as a hit and every right-click in the
// right pane acted on the left one (the CLAUDE.md `hit` trap).
int pane_at(int x, int y) {
    for (int i = 0; i < 2; i++) {
        if (widget_by_id(i ? ID_RIGHT : ID_LEFT)->hidden) continue;
        int px, py, pw, ph;
        uui_fileview_ops.bounds(&g_pane[i], &px, &py, &pw, &ph);
        if (uui_hit(px, py, pw, ph, x, y)) return i;
    }
    return -1;
}
