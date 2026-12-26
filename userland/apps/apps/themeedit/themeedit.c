// The Theme Editor: every colour of a theme, its window frame, how it
// draws each control and the desktop settings it carries, edited against
// a preview drawn in the theme being edited, the desktop left alone until
// Apply. How it draws is themeedit_parts.c's. Opened by System Settings' Customize... with the theme to edit,
// or from the Start menu on the one in use.
//
// The theme file is userland/libs/ui/utheme_file.h's; the preview is
// ui/uui_themepreview.h, the same drawing as Settings' gallery cards;
// the picker is ui/uui_colourpick.h. A shipped theme is never written
// over: Save on one is Save as.
//
// THE THEME IS A ui/uui_document.h DOCUMENT for its title (`Paper* -
// Theme Editor`) and the close's "Save changes to Paper?". Not a file:
// its save is this file's, through the name prompt when it has to ask.
//
// THE WINDOW IS themeedit.ui, read at start (ui/uui_builder.h): this file
// finds the widgets by name and keeps the behaviour.
#include "themeedit_internal.h"
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include "ui/uapp.h"
#include "ui/ustyle_edit.h"
#include "ui/uui.h"
#include "ui/uui_label.h"
#include "ui/uui_layout.h"
#include "ui/uui_toolbar.h"
#include "ui/uui_dropdown.h"
#include "ui/uui_builder.h"
#include "ui/uui_stack.h"
#include "ui/uui_themepreview.h"
#include "ui/uui_colourpick.h"
#include "ui/uui_nameask.h"
#include "ui/uui_document.h"
#include "ui/uui_sbar.h"
#include "ui/uui_segmented.h"
#include "ui/utheme_file.h"
#include "ui/ugfx.h"
#include "base/ugrow.h"
#include "base/ulog.h"
#include "base/ucolour.h"
#include "base/usetting.h"
#include "keyboard.h"

// --- the theme being edited ---------------------------------------------

struct utheme g_edit;
static struct utheme g_orig;
static struct utheme_bundle g_bundle, g_orig_bundle;
static char g_stem[UTHEME_STEM_MAX] = "light";
static char g_status[160];
static char g_title[96];

static int dirty(void) {
    struct utheme was = g_orig;
    was.style = g_edit.style;      // compared by its text: parts_dirty()
    return memcmp(&g_edit, &was, sizeof was) || parts_dirty() || memcmp(&g_bundle, &g_orig_bundle, sizeof g_bundle);
}

// --- the list on the left: the page's rows, under their groups ------------

enum { PAGE_COLOURS, PAGE_FRAME, PAGE_PARTS, PAGES };
static const char *const PAGE_ID[PAGES] = { "colours", "frame", "parts" };
enum { ROW_HEAD, ROW_COLOUR, ROW_FRAME, ROW_DESKTOP, ROW_PART, ROW_SIZE };
struct row { int kind, index; const char *text; };
// Each page keeps its own place.
static struct view { struct row *rows; int n, cap, sel, top; } g_view[PAGES], *g_v = g_view;
static struct uui_custom *g_list;
static struct uui_sbar g_sb;   // the list's scrollbar (ui/uui_sbar.h)
static struct uui_segmented *g_page;

static void add_row(int page, int kind, int index, const char *text) {
    struct view *v = &g_view[page];
    if (!UGROW(v->rows, v->cap, v->n + 1)) return;
    v->rows[v->n++] = (struct row){ kind, index, text };
}

static void build_rows(void) {
    const char *group = "";
    for (int r = 0; r < utheme_role_count; r++) {
        if (strcmp(group, utheme_roles[r].group)) add_row(PAGE_COLOURS, ROW_HEAD, 0, group = utheme_roles[r].group);
        add_row(PAGE_COLOURS, ROW_COLOUR, r, utheme_roles[r].label);
    }
    add_row(PAGE_FRAME, ROW_HEAD, 0, "Shape and desktop");
    add_row(PAGE_FRAME, ROW_FRAME, 0, "Window frame style");
    add_row(PAGE_FRAME, ROW_DESKTOP, 0, "Desktop");
    group = "";
    for (int p = 0; p < USTYLE_PART_COUNT; p++) {
        if (strcmp(group, ustyle_parts[p].group)) add_row(PAGE_PARTS, ROW_HEAD, 0, group = ustyle_parts[p].group);
        add_row(PAGE_PARTS, ROW_PART, p, ustyle_parts[p].label);
    }
    add_row(PAGE_PARTS, ROW_HEAD, 0, "Sizes");
    for (int m = 0; m < USTYLE_METRIC_COUNT; m++) add_row(PAGE_PARTS, ROW_SIZE, m, ustyle_metrics[m].label);
    for (int p = 0; p < PAGES; p++) g_view[p].sel = 1;
}

static const struct row *current(void) { return &g_v->rows[g_v->sel]; }
static int current_role(void) { return current()->kind == ROW_COLOUR ? current()->index : -1; }

// The theme says nothing of it: the control's own drawing, or size.
static int left_out(const struct row *r) {
    return (r->kind == ROW_PART && !parts_drawn(r->index)) || (r->kind == ROW_SIZE && !parts_size_given(r->index));
}

static int row_h(void) { return ugfx_char_h() + utheme_pad(); }

static struct uui_sbar *list_sbar(void) {
    uui_sbar_place(&g_sb, g_list->x + g_list->w - uui_sbar_width(), g_list->y, g_list->h);
    uui_sbar_set(&g_sb, g_v->n, g_list->h / row_h(), g_v->top);
    g_v->top = g_sb.top;   // clamped there
    return &g_sb;
}

static void draw_list(struct ugfx_surface *s, const struct uui_custom *c) {
    ugfx_fill_rect(s, c->x, c->y, c->w, c->h, UTHEME_PANEL_BG);
    struct ugfx_clip saved;
    ugfx_clip_save(s, &saved);
    ugfx_clip_intersect(s, c->x, c->y, c->w, c->h);
    int rh = row_h(), pad = utheme_pad(), sw = ugfx_char_h() * 3 / 2;
    int bar = uui_sbar_shown(list_sbar()) ? uui_sbar_width() : 0;
    int lw = c->w - bar;
    for (int i = g_v->top; i < g_v->n; i++) {
        int y = c->y + (i - g_v->top) * rh;
        if (y > c->y + c->h) break;
        const struct row *r = &g_v->rows[i];
        if (r->kind == ROW_HEAD) {
            const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
            ugfx_draw_string_clipped(s, c->x + pad, y + (rh - ugfx_char_h()) / 2 + 2, lw - 2 * pad,
                                     r->text, UTHEME_TEXT, UGFX_TRANSPARENT);
            ugfx_set_font(was);
            continue;
        }
        uint32_t bg = UTHEME_PANEL_BG;
        if (i == g_v->sel) {
            bg = UTHEME_SELECTION;
            uui_fill_round_rect(s, c->x + 2, y + 1, lw - 4, rh - 2, utheme_radius(UTHEME_R_SELECTION), UTHEME_ACCENT);
            uui_fill_round_rect(s, c->x + 3, y + 2, lw - 6, rh - 4, utheme_radius(UTHEME_R_SELECTION), bg);
            uui_row_draw(s, c->x, y, lw, rh, UTHEME_PANEL_BG, 1, 0);
        }
        int tx = c->x + pad;
        if (r->kind == ROW_COLOUR) {
            uint32_t v = *utheme_role_ptr(&g_edit, r->index);
            ugfx_fill_rect(s, tx, y + rh / 4, sw, rh / 2, UTHEME_OUTLINE);
            ugfx_fill_rect(s, tx + 1, y + rh / 4 + 1, sw - 2, rh / 2 - 2, v);
            tx += sw + pad;
        }
        ugfx_draw_string_clipped(s, tx, y + (rh - ugfx_char_h()) / 2, c->x + lw - tx - pad,
                                 r->text, i == g_v->sel ? UTHEME_SELECTION_TEXT
                                 : left_out(r) ? utheme_current()->text_muted : UTHEME_TEXT, bg);
    }
    uui_sbar_draw(&g_sb, s, UTHEME_PANEL_BG, UTHEME_TEXT);
    ugfx_clip_restore(s, &saved);
}

// --- the preview --------------------------------------------------------

static struct uui_themepreview *g_preview;

static void sync_preview(void) {
    g_preview->theme = &g_edit;
    uui_themepreview_bundle(g_preview, &g_bundle);
}

// --- the inspector: a colour, the frame, the desktop, a part or a size ------------------

static struct uui_label *g_ins_title, *g_ins_desc;
static struct uui_colourpick *g_pick;
static struct uui_custom *g_contrast;
static struct uui_stack *g_pages, *g_middle;   // the inspector's pages; the preview, or a part
static struct uui_item *g_colour_page, *g_frame_page, *g_desktop_page, *g_parts_page, *g_size_page, *g_desktop_view, *g_part_view;

// What a role is read against, and how much contrast that needs: WCAG
// AA's 4.5:1 for text, 3:1 for an edge or an icon a person must find.
struct pair { const char *role, *other, *words; int need10; };
static const struct pair PAIRS[] = {
    { "text", "panel_bg", "on the page", 45 },        { "text", "field_bg", "in a field", 45 },
    { "selection_text", "selection_bg", "on a selection", 45 }, { "text_muted", "panel_bg", "on the page", 45 },
    { "accent", "accent_text", "under its text", 45 }, { "accent", "panel_bg", "as a ring on the page", 30 },
    { "accent_text", "accent", "on the accent", 45 }, { "titlebar_text", "titlebar", "on the title bar", 45 },
    { "titlebar", "titlebar_text", "under the title", 45 },
    { "titlebar_inactive_text", "titlebar_inactive", "on an inactive bar", 30 },
    { "titlebar_inactive", "titlebar_inactive_text", "under an inactive title", 30 },
    { "selection_bg", "selection_text", "under its text", 45 },      { "panel_bg", "text", "under text", 45 },
    { "accent_soft", "text", "under text", 45 },
    { "card_bg", "text", "under text", 45 },
    { "field_bg", "text", "under text", 45 },          { "window_bg", "text", "under text", 45 },
    { "control_bg", "text", "under a label", 45 },     { "bar_bg", "text", "under text", 45 },
    { "chrome", "text", "under text", 45 },            { "outline", "field_bg", "as a field's edge", 30 },
    { "find_hit", "text", "under text", 45 },          { "find_hit_current", "text", "under text", 45 },
    { "tooltip_bg", "tooltip_text", "under its text", 45 },
    { "tooltip_text", "tooltip_bg", "on a tooltip", 45 },
    { "danger_bg", 0, "under white text", 45 },       { "border", "window_bg", "around a window", 30 },
    { "severity_error", "field_bg", "as text", 45 },  { "severity_warning", "field_bg", "as text", 45 },
};

static int role_index(const char *key) {
    for (int r = 0; r < utheme_role_count; r++) if (!strcmp(utheme_roles[r].key, key)) return r;
    return -1;
}

static void draw_contrast(struct ugfx_surface *s, const struct uui_custom *c) {
    int role = current_role();
    if (role < 0) return;
    const char *key = utheme_roles[role].key;
    int rh = ugfx_char_h() + 4, y = c->y, any = 0;
    uint32_t me = *utheme_role_ptr(&g_edit, role);
    for (unsigned i = 0; i < sizeof PAIRS / sizeof PAIRS[0]; i++) {
        int need = PAIRS[i].need10;
        if (strcmp(PAIRS[i].role, key) && !(!strncmp(key, "action_", 7) && !strcmp(PAIRS[i].role, "chrome")))
            continue;
        int o = PAIRS[i].other ? role_index(PAIRS[i].other) : -1;
        uint32_t other = o >= 0 ? *utheme_role_ptr(&g_edit, o) : 0xFFFFFF;
        int c10 = ucolour_contrast10(me, other);
        char line[96], verdict[24];
        snprintf(line, sizeof line, "%s", PAIRS[i].words);
        snprintf(verdict, sizeof verdict, "%d.%d:1 %s", c10 / 10, c10 % 10, c10 >= need ? "passes" : "too low");
        ugfx_draw_string_clipped(s, c->x, y, c->w / 2, line, UTHEME_TEXT, UGFX_TRANSPARENT);
        uint32_t ink = c10 >= need ? utheme_action(UTHEME_ACT_CREATE) : utheme_severity(UTHEME_SEV_ERROR);
        ugfx_draw_string_clipped(s, c->x + c->w / 2, y, c->w / 2, verdict, ink, UGFX_TRANSPARENT);
        y += rh;
        any = 1;
    }
    // A command colour is ink on the command bar.
    if (!any && !strncmp(key, "action_", 7)) {
        int c10 = ucolour_contrast10(me, g_edit.chrome);
        char verdict[48];
        snprintf(verdict, sizeof verdict, "On the command bar: %d.%d:1 %s", c10 / 10, c10 % 10,
                 c10 >= 30 ? "passes" : "too low");
        ugfx_draw_string_clipped(s, c->x, y, c->w, verdict, c10 >= 30 ? utheme_action(UTHEME_ACT_CREATE)
                                 : utheme_severity(UTHEME_SEV_ERROR), UGFX_TRANSPARENT);
    }
}

// The frame and desktop pages: three and two dropdowns. Their items are
// themeedit.ui's and are known by their id=, never their place, so the file
// may reorder or relabel them; these are the ids this file means.
static struct uui_builder *g_ui;
static struct uui_dropdown *g_caption, *g_align, *g_pad, *g_corners, *g_taskbar;
static const struct { const char *id; int px; } PADS[] = {
    { "compact", 4 }, { "normal", 8 }, { "roomy", 16 }, { "tall", 20 },
};
static const char *const CORNER_WORDS[] = { "square", "small", "medium", "round" };
// By UTHEME_CAPTION_*.
static const char *const CAPTIONS[UTHEME_CAPTION_COUNT] = { "discs", "rectangles", "quiet", "arrows", "own" };
static const struct { const char *name; const char *ids[5]; } CHOICES[] = {
    { "caption_buttons", { "discs", "rectangles", "quiet", "arrows", "own" } }, { "title_align", { "left", "centred" } },
    { "titlebar_pad", { "compact", "normal", "roomy", "tall" } },
    { "corners", { "square", "small", "medium", "round" } }, { "taskbar", { "dark", "light" } },
};

static void choose(struct uui_dropdown *d, const char *name, const char *id) {
    int i = uui_builder_choice(g_ui, "main", name, id);
    if (i >= 0) uui_dropdown_set_selected(d, i);
}
static const char *chosen(struct uui_dropdown *d, const char *name) {
    return uui_builder_choice_id(g_ui, "main", name, uui_dropdown_selected(d));
}

// --- layout ---------------------------------------------------------------

static struct uui_dropdown *g_themes;
static char g_theme_stems[24][UTHEME_STEM_MAX];
static char g_theme_names[24][32];
static const char *g_theme_ptr[24];
static int g_ntheme;

// Save and Revert have something to do only once the theme differs from what was saved.
static unsigned tb_flags(int code) {
    if (code == CMD_SAVE || code == CMD_REVERT) return dirty() ? 0 : UUI_MI_DISABLED;
    return 0;
}

static struct uui_label *g_status_l;

// What the inspector and the middle show for the row chosen.
static void show_page(void) {
    int role = current_role();
    const struct row *r = current();
    int colour = r->kind == ROW_COLOUR, frame = r->kind == ROW_FRAME, part = r->kind == ROW_PART, size = r->kind == ROW_SIZE;
    parts_flush();
    uui_stack_show(g_middle, part || size ? g_part_view : g_desktop_view);
    uui_stack_show(g_pages, colour ? g_colour_page : frame ? g_frame_page : part ? g_parts_page : size ? g_size_page : g_desktop_page);
    if (part || size) {
        uui_label_set_text(g_ins_title, r->text);
        uui_label_set_text(g_ins_desc, part ? ustyle_parts[r->index].group : "Sizes");
        if (part) parts_show(r->index);
        else parts_show_size(r->index);
    } else if (colour) {
        uui_label_set_text(g_ins_title, utheme_roles[role].label);
        uui_label_set_text(g_ins_desc, utheme_roles[role].group);
        uui_colourpick_set(g_pick, *utheme_role_ptr(&g_edit, role));
    } else if (frame) {
        uui_label_set_text(g_ins_title, "Window frame style");
        uui_label_set_text(g_ins_desc, "The title bar's buttons, where its title sits, and how tall it is");
        choose(g_caption, "caption_buttons", CAPTIONS[g_edit.caption_style < UTHEME_CAPTION_COUNT ? g_edit.caption_style : 0]);
        choose(g_align, "title_align", g_edit.title_align == UTHEME_TITLE_CENTER ? "centred" : "left");
        // The nearest word: a file may hold any height (Paper's is 14).
        const char *pad = PADS[0].id;
        int off = 1000;
        for (unsigned k = 0; k < sizeof PADS / sizeof PADS[0]; k++) {
            int d = PADS[k].px - g_edit.titlebar_pad;
            if (d < 0) d = -d;
            if (d < off) { off = d; pad = PADS[k].id; }
        }
        choose(g_pad, "titlebar_pad", pad);
        // A style that gives its own bar a height leaves nothing to pick.
        g_pad->disabled = g_edit.caption_style == UTHEME_CAPTION_PARTS && ustyle_metric_of(g_edit.style, USTYLE_M_TITLEBAR, 0) > 0;
    } else {
        uui_label_set_text(g_ins_title, "Desktop");
        uui_label_set_text(g_ins_desc, "Settings the theme sets when it is applied");
        const char *corner = "small";
        for (int k = 0; k < 4; k++) if (!strcmp(g_bundle.value[0], CORNER_WORDS[k])) corner = CORNER_WORDS[k];
        choose(g_corners, "corners", corner);
        choose(g_taskbar, "taskbar", !strcmp(g_bundle.value[1], "light") ? "light" : "dark");
    }
}

// --- loading, saving --------------------------------------------------------

static struct uui_document g_doc;
static struct uapp *g_app;

// The window's first title is g_title; the document keeps it after.
static void set_title(struct uapp *a) {
    (void)a;
    snprintf(g_title, sizeof g_title, "%s%s - Theme Editor", g_edit.name, dirty() ? "*" : "");
    uui_document_set_name(&g_doc, g_edit.name);
    uui_document_set_dirty(&g_doc, dirty());
}

static void list_themes(void) {
    g_ntheme = 0;
    // Every folder, the SHIPPED first: the list is capped, and a person's
    // two dozen themes must not push Light out. A stem is listed once,
    // and utheme_load() picks the file that wins.
    char dirpath[UTHEME_PATH_MAX];
    int ndirs = 0;
    while (utheme_dir(ndirs, dirpath, sizeof dirpath)) ndirs++;
    for (int d = ndirs - 1; d >= 0 && utheme_dir(d, dirpath, sizeof dirpath); d--) {
        DIR *dir = opendir(dirpath);
        if (!dir) continue;
        struct dirent *e;
        while ((e = readdir(dir)) && g_ntheme < 24) {
            size_t n = strlen(e->d_name);
            if (n < 7 || strcmp(e->d_name + n - 6, ".theme")) continue;
            char stem[UTHEME_STEM_MAX];
            if (n - 6 >= sizeof stem) continue;
            memcpy(stem, e->d_name, n - 6);
            stem[n - 6] = '\0';
            int dup = 0;
            for (int k = 0; k < g_ntheme; k++) if (!strcmp(g_theme_stems[k], stem)) dup = 1;
            if (dup) continue;
            struct utheme t;
            utheme_load(stem, &t, 0);
            strlcpy(g_theme_stems[g_ntheme], stem, sizeof g_theme_stems[0]);
            strlcpy(g_theme_names[g_ntheme], t.name, sizeof g_theme_names[0]);
            g_theme_ptr[g_ntheme] = g_theme_names[g_ntheme];
            g_ntheme++;
        }
        closedir(dir);
    }
    uui_dropdown_set_items(g_themes, g_theme_ptr, g_ntheme);
    for (int k = 0; k < g_ntheme; k++)
        if (!strcmp(g_theme_stems[k], g_stem)) uui_dropdown_set_selected(g_themes, k);
}

static void load(struct uapp *a, const char *stem) {
    if (!utheme_load(stem, &g_orig, &g_orig_bundle)) {
        snprintf(g_status, sizeof g_status, "No theme named %s -- showing Light", stem);
        stem = "light";
        utheme_load(stem, &g_orig, &g_orig_bundle);
    }
    strlcpy(g_stem, stem, sizeof g_stem);
    g_edit = g_orig;
    g_bundle = g_orig_bundle;
    parts_loaded();
    sync_preview();
    show_page();
    set_title(a);
    ulogf("themeedit: editing %s (%s)\n", g_stem, g_edit.name);
}

static struct uui_nameask g_ask;

static int write_to(const char *stem) {
    char path[UTHEME_PATH_MAX];
    parts_flush();
    int ok = utheme_own_path(stem, path, sizeof path) &&
             utheme_save(path, &g_edit, &g_bundle, "Made on this computer");
    ulogf("themeedit: saved %s %s\n", path, ok ? "ok" : "FAILED");
    if (ok) {
        strlcpy(g_stem, stem, sizeof g_stem);
        g_orig = g_edit;
        g_orig_bundle = g_bundle;
        parts_saved();
    }
    return ok;
}

static const char *saveas_check(void *ctx, const char *name) {
    (void)ctx;
    char stem[UTHEME_STEM_MAX], path[UTHEME_PATH_MAX];
    if (!utheme_stem_from_name(name, stem, sizeof stem)) return "Use letters and digits";
    if (utheme_path(stem, path, sizeof path)) return "A theme of that name exists";
    return 0;
}

static int g_apply_after_save;
// The name prompt is the DOCUMENT'S save (doc_save answered PENDING), so
// its answer is uui_document_saved()'s. A prompt cancelled tells nobody
// (ui/uui_nameask.h): the next prompt opened for anything else clears it
// first, or that one's Save would answer an old close and quit the app.
static int g_doc_pending;

static void saveas_done(void *ctx, const char *name) {
    struct uapp *a = ctx;
    char stem[UTHEME_STEM_MAX];
    utheme_stem_from_name(name, stem, sizeof stem);
    strlcpy(g_edit.name, name, sizeof g_edit.name);
    if (write_to(stem)) {
        snprintf(g_status, sizeof g_status, "Saved as %s", name);
        if (g_apply_after_save && utheme_apply(stem) >= 0)
            snprintf(g_status, sizeof g_status, "Saved as %s and applied to the desktop", name);
    } else {
        snprintf(g_status, sizeof g_status, "Could not save %s", name);
    }
    g_apply_after_save = 0;
    list_themes();
    set_title(a);
    // A close waiting on the prompt goes on, or stops (ui/uui_document.h).
    if (g_doc_pending) {
        g_doc_pending = 0;
        uui_document_saved(&g_doc, dirty() ? UUI_DOC_FAILED : UUI_DOC_DONE);
    }
    uapp_redraw(a);
}

static void saveas(struct uapp *a) {
    static char suggestion[48];
    if (g_doc_pending) {   // a document save's prompt was cancelled: nobody waits on it now
        g_doc_pending = 0;
        uui_document_saved(&g_doc, UUI_DOC_CANCELLED);
    }
    snprintf(suggestion, sizeof suggestion, utheme_is_shipped(g_stem) ? "My %s" : "%s copy", g_edit.name);
    uui_nameask_open(&g_ask, a, "Save as new theme", "Name", suggestion, "Save", saveas_check, saveas_done, a);
}

// Save, the document's: a shipped theme is never written over, so the
// first save of one asks for a name -- and answers later, in saveas_done().
static int doc_save(struct uui_document *d, const char *path) {
    (void)d; (void)path;
    parts_commit(g_app);      // Save in the question a close asks comes here directly
    if (!utheme_is_own(g_stem)) {
        g_apply_after_save = 0;
        g_doc_pending = 0;   // the helper started this save afresh: an old prompt is not to be cancelled now
        saveas(g_app);
        g_doc_pending = 1;
        return UUI_DOC_PENDING;
    }
    int ok = write_to(g_stem);
    snprintf(g_status, sizeof g_status, ok ? "Saved" : "Could not save");
    set_title(g_app);
    return ok ? UUI_DOC_DONE : UUI_DOC_FAILED;
}

static const struct uui_document_desc DOC_DESC = {
    .app_name = "Theme Editor",
    .no_file = 1,
    .save = doc_save,
};

static void save(struct uapp *a) {
    (void)a;
    uui_document_save(&g_doc);
}

static void apply(struct uapp *a) {
    if (dirty()) {
        if (!utheme_is_own(g_stem)) { g_apply_after_save = 1; saveas(a); return; }
        if (!write_to(g_stem)) { snprintf(g_status, sizeof g_status, "Could not save"); return; }
    }
    int n = utheme_apply(g_stem);
    snprintf(g_status, sizeof g_status, n >= 0 ? "Applied %s to the desktop" : "Could not apply %s", g_edit.name);
    set_title(a);
}

// --- events -------------------------------------------------------------

void edited(struct uapp *a) {
    sync_preview();
    set_title(a);
    uapp_redraw(a);
}

// The toolbar's and the menus' one door (ui/uapp.h, on_command).
static void on_command(struct uapp *a, int code) {
    if (parts_on_action(a, code)) return;
    if (code != CMD_REVERT) parts_commit(a);
    if (code == CMD_SAVE) save(a);
    else if (code == CMD_SAVEAS) { g_apply_after_save = 0; saveas(a); }
    else if (code == CMD_APPLY) apply(a);
    else if (code == CMD_REVERT) { load(a, g_stem); snprintf(g_status, sizeof g_status, "Reverted"); }
    uapp_redraw(a);
}

static void on_widget(struct uapp *a, int id, int reason) {
    (void)reason;
    int role = current_role();
    if (role >= 0 && uui_colourpick_on_widget(g_pick, id)) {
        utheme_role_set(&g_edit, role, g_pick->rgb);
        // The "none" slots follow the text, as the loader's do.
        g_edit.action[UTHEME_ACT_NONE] = g_edit.severity[UTHEME_SEV_NONE] = g_edit.text;
        edited(a);
        return;
    }
    if (parts_on_widget(a, id)) return;
    switch (id) {
    case ID_PAGE: {
        const char *want = uui_builder_choice_id(g_ui, "main", "page", g_page->selected);
        for (int p = 0; want && p < PAGES; p++) {
            if (strcmp(PAGE_ID[p], want) || g_v == &g_view[p]) continue;
            parts_commit(a);
            g_v = &g_view[p];
            show_page();
            ulogf("themeedit: page %s\n", want);
            uapp_redraw(a);
        }
        return;
    }
    case ID_THEMES: {
        parts_commit(a);
        int k = uui_dropdown_selected(g_themes);
        if (k < 0 || k >= g_ntheme || !strcmp(g_theme_stems[k], g_stem)) return;
        if (dirty()) {
            // Nothing is thrown away unasked: back to the one being edited.
            for (int j = 0; j < g_ntheme; j++)
                if (!strcmp(g_theme_stems[j], g_stem)) uui_dropdown_set_selected(g_themes, j);
            snprintf(g_status, sizeof g_status, "Save or Revert the changes first");
        } else {
            load(a, g_theme_stems[k]);
        }
        uapp_redraw(a);
        return;
    }
    case ID_CAPTION: case ID_ALIGN: case ID_PAD: case ID_CORNERS: case ID_TASKBAR: {
        // The CHOSEN ITEM'S id, so an edited file's order cannot change a meaning.
        static const char *const NAME[] = { [ID_CAPTION] = "caption_buttons", [ID_ALIGN] = "title_align",
            [ID_PAD] = "titlebar_pad", [ID_CORNERS] = "corners", [ID_TASKBAR] = "taskbar" };
        struct uui_dropdown *dd = id == ID_CAPTION ? g_caption : id == ID_ALIGN ? g_align : id == ID_PAD ? g_pad
                                : id == ID_CORNERS ? g_corners : g_taskbar;
        const char *c = chosen(dd, NAME[id]);
        if (!c) return;
        if (id == ID_CAPTION) {
            for (int k = 0; k < UTHEME_CAPTION_COUNT; k++)
                if (!strcmp(c, CAPTIONS[k])) g_edit.caption_style = (uint8_t)k;
        } else if (id == ID_ALIGN) g_edit.title_align = !strcmp(c, "centred") ? UTHEME_TITLE_CENTER : UTHEME_TITLE_LEFT;
        else if (id == ID_PAD) {
            for (unsigned k = 0; k < sizeof PADS / sizeof PADS[0]; k++)
                if (!strcmp(c, PADS[k].id)) g_edit.titlebar_pad = (uint8_t)PADS[k].px;
        } else strlcpy(g_bundle.value[id == ID_CORNERS ? 0 : 1], c, sizeof g_bundle.value[0]);
        break;
    }
    default: return;
    }
    edited(a);
}

static void select_row(struct uapp *a, int i) {
    if (i < 0 || i >= g_v->n || g_v->rows[i].kind == ROW_HEAD) return;
    parts_commit(a);
    g_v->sel = i;
    int vis = g_list->h / row_h();
    int first = i && g_v->rows[i - 1].kind == ROW_HEAD ? i - 1 : i;      // its group's name with it
    if (first < g_v->top) g_v->top = first;
    if (vis > 0 && g_v->sel >= g_v->top + vis) g_v->top = g_v->sel - vis + 1;
    show_page();
    ulogf("themeedit: selected %s\n", g_v->rows[g_v->sel].text);
    uapp_redraw(a);
}

static int g_mx, g_my;

static int in_list(int x, int y) {
    return x >= g_list->x && y >= g_list->y && x < g_list->x + g_list->w && y < g_list->y + g_list->h;
}

static void on_press(struct uapp *a, int x, int y, unsigned buttons) {
    if (!(buttons & 1) || !in_list(x, y)) return;
    int r = uui_sbar_press(list_sbar(), x, y);
    if (r & UUI_SBAR_TOOK) {
        g_v->top = g_sb.top;
        uapp_redraw(a);
        return;
    }
    select_row(a, g_v->top + (y - g_list->y) / row_h());
}

static void on_motion(struct uapp *a, int x, int y, unsigned buttons) {
    g_mx = x;
    g_my = y;
    int r = in_list(x, y) || g_sb.grab >= 0 ? uui_sbar_motion(list_sbar(), x, y, buttons)
                                             : uui_sbar_leave(&g_sb);
    if (r & UUI_SBAR_MOVED) g_v->top = g_sb.top;
    if (r & (UUI_SBAR_MOVED | UUI_SBAR_REDRAW)) uapp_redraw(a);
}

static void on_release(struct uapp *a, int x, int y, unsigned buttons) {
    (void)x; (void)y; (void)buttons;
    if (uui_sbar_release(&g_sb) & UUI_SBAR_REDRAW) uapp_redraw(a);
}

static void on_wheel(struct uapp *a, int notches) {
    if (!in_list(g_mx, g_my)) return;
    int vis = g_list->h / row_h(), top = g_v->top - notches * 3;   // a notch up is positive
    if (top > g_v->n - vis) top = g_v->n - vis;
    if (top < 0) top = 0;
    g_v->top = top;
    uapp_redraw(a);
}

// on_key() hears every key, one a focused control used among them; this is
// asked only about those left over, and Up and Down of them are the list's.
static int g_list_key;
static int wants_key(struct uapp *a, int key, unsigned mods) {
    (void)a;
    g_list_key = !mods && (key == KEY_ARROW_DOWN || key == KEY_ARROW_UP);
    return g_list_key;
}

static void on_key(struct uapp *a, int key, unsigned mods) {
    (void)mods;
    if (!g_list_key) return;
    g_list_key = 0;
    int step = key == KEY_ARROW_DOWN ? 1 : -1;
    int i = g_v->sel + step;
    while (i >= 0 && i < g_v->n && g_v->rows[i].kind == ROW_HEAD) i += step;
    select_row(a, i);
}

static void on_draw(struct uapp *a, struct uapp_draw *d) {
    (void)d;
    uui_label_set_text(g_status_l, g_status);
    uapp_log_layout(a, "themeedit");
}

static void on_open(struct uapp *a) {
    g_app = a;
    set_title(a);
    uui_document_show(a, &g_doc);
}

// What themeedit.ui's names and commands mean here.
static const struct uui_builder_name NAMES[] = {
    { "toolbar", ID_TOOLBAR }, { "themes", ID_THEMES }, { "caption_buttons", ID_CAPTION },
    { "title_align", ID_ALIGN }, { "titlebar_pad", ID_PAD }, { "corners", ID_CORNERS },
    { "taskbar", ID_TASKBAR }, { "pick", ID_PICK },
    { "page", ID_PAGE }, { "states", ID_STATES }, { "given", ID_GIVEN }, { "layers", ID_LAYERS },
    { "addlayer", CMD_ADD_LAYER }, { "removelayer", CMD_REMOVE_LAYER }, { "kind", ID_KIND }, { "inset", ID_INSET },
    { "corner_shape", ID_CORNER_SHAPE }, { "corner", ID_CORNER }, { "name", ID_NAME }, { "nudge", ID_NUDGE },
    { "line", ID_LINE }, { "at0", ID_AT }, { "at1", ID_AT + 1 }, { "at2", ID_AT + 2 }, { "at3", ID_AT + 3 },
    { "c0", ID_COLOUR }, { "c1", ID_COLOUR + 1 }, { "c2", ID_COLOUR + 2 }, { "c3", ID_COLOUR + 3 }, { "c4", ID_COLOUR + 4 },
    { "own100", ID_OWN }, { "own125", ID_OWN + 1 }, { "own150", ID_OWN + 2 }, { "own175", ID_OWN + 3 }, { "own200", ID_OWN + 4 },
    { "px100", ID_PX }, { "px125", ID_PX + 1 }, { "px150", ID_PX + 2 }, { "px175", ID_PX + 3 }, { "px200", ID_PX + 4 },
    { "save", CMD_SAVE }, { "saveas", CMD_SAVEAS }, { "apply", CMD_APPLY }, { "revert", CMD_REVERT },
};

int main(int argc, char **argv) {
    if (!ugfx_font_init()) return 2;
    char stem[UTHEME_STEM_MAX] = "";
    if (argc > 1 && utheme_stem_ok(argv[1])) strlcpy(stem, argv[1], sizeof stem);
    else if (!usetting_get("desktop.theme", stem, sizeof stem) || !stem[0]) strlcpy(stem, "light", sizeof stem);

    struct uui_builder *ui = g_ui = uui_builder_load("themeedit", NAMES, (int)(sizeof NAMES / sizeof NAMES[0]));
    if (!ui) return 1;
    g_themes = uui_builder_widget(ui, "main", "themes", "dropdown");
    g_list = uui_builder_widget(ui, "main", "roles", "custom");
    g_preview = uui_builder_widget(ui, "main", "preview", "themepreview");
    g_ins_title = uui_builder_widget(ui, "main", "inspector_title", "label");
    g_ins_desc = uui_builder_widget(ui, "main", "inspector_desc", "label");
    g_pick = uui_builder_widget(ui, "main", "pick", "colourpick");
    g_contrast = uui_builder_widget(ui, "main", "contrast", "custom");
    g_caption = uui_builder_widget(ui, "main", "caption_buttons", "dropdown");
    g_align = uui_builder_widget(ui, "main", "title_align", "dropdown");
    g_pad = uui_builder_widget(ui, "main", "titlebar_pad", "dropdown");
    g_corners = uui_builder_widget(ui, "main", "corners", "dropdown");
    g_taskbar = uui_builder_widget(ui, "main", "taskbar", "dropdown");
    g_status_l = uui_builder_widget(ui, "main", "status", "label");
    g_pages = uui_builder_widget(ui, "main", "pages", "stack");
    g_colour_page = uui_builder_page(ui, "main", "pages", "colour_page");
    g_frame_page = uui_builder_page(ui, "main", "pages", "frame_page");
    g_desktop_page = uui_builder_page(ui, "main", "pages", "desktop_page");
    g_parts_page = uui_builder_page(ui, "main", "pages", "parts_page");
    g_size_page = uui_builder_page(ui, "main", "pages", "size_page");
    g_middle = uui_builder_widget(ui, "main", "middle", "stack");
    g_desktop_view = uui_builder_page(ui, "main", "middle", "desktop_view");
    g_part_view = uui_builder_page(ui, "main", "middle", "part_view");
    g_page = uui_builder_widget(ui, "main", "page", "segmented");
    for (int p = 0; p < PAGES; p++) uui_builder_choice(ui, "main", "page", PAGE_ID[p]);
    // Every choice this file means must be in the file, asked now so a
    // missing one is the error window rather than a setting that never sets.
    for (unsigned i = 0; i < sizeof CHOICES / sizeof CHOICES[0]; i++)
        for (int k = 0; k < 4 && CHOICES[i].ids[k]; k++) uui_builder_choice(ui, "main", CHOICES[i].name, CHOICES[i].ids[k]);
    if (uui_builder_error(ui) || !parts_init(ui)) return uui_builder_run_error(ui);

    // The two areas this file draws, sized from what they draw: the list's
    // rows, the contrast lines' four rows of (char_h + 4).
    int ch = ugfx_char_h(), cw = ugfx_char_w();
    g_list->w = cw * 18;
    g_list->h = ch * 20;
    g_list->draw = draw_list;
    g_contrast->w = cw * 22;
    g_contrast->h = (ch + 4) * 4;
    g_contrast->draw = draw_contrast;
    build_rows();
    uui_sbar_init(&g_sb);
    uui_label_set_text(g_status_l, g_status);

    uui_document_init(&g_doc, &DOC_DESC, NULL);
    load(0, stem);
    list_themes();

    struct uapp_desc desc = {
        .title = g_title,
        .on_open = on_open,
        .on_widget = on_widget,
        .on_draw = on_draw,
        .on_press = on_press,
        .on_motion = on_motion,
        .on_release = on_release,
        .on_wheel = on_wheel,
        .on_key = on_key,
        .wants_key = wants_key,
        .on_command = on_command,
        .item_flags = tb_flags,
        .on_close = uui_document_close_all,   // "Save changes to Paper?"
    };
    if (!uui_builder_window(ui, "main", &desc)) return uui_builder_run_error(ui);
    return uapp_run(&desc);
}
