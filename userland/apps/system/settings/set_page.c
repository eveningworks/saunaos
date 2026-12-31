// System Settings: one page -- its slots, their controls, staging and Apply.
//
// A PAGE IS A COLUMN OF CARDS (ui/uui_setting_row.h): each setting's name
// and description on the left, its control on the right, or under the
// text when the control is a list. Which control a setting gets is
// decided here from what its values ARE -- see pick_kind().
#include "apps/system/settings/settings_internal.h"
#include "base/udisplaysize.h" // the desktop's size
#include "base/upriv.h"       // upriv_strerror
#include "base/ushortcuts.h"  // SHORTCUT_UNBOUND
#include "base/usetting_schema.h" // WhenUnmet= and Requires=, read from the declaration
#include "ui/uui_actionlist.h" // flat in a section
#include "query_abi.h"
#include <errno.h>
#include <stdlib.h>

char g_status[160];
int  g_loaded;
int  g_show_sysinfo;

// Set once the open page's cards have been fitted at the width they were
// laid out at; a CHANGE of that width asks again (on_draw). Refitting on
// every frame relayouts under the user and resets the scroll position.
int  g_prose_fitted;
int  g_prose_fit_w;
int  g_show_advanced;
int  g_page_group = -1;
// The sidebar node the open page came from. A release the sidebar took
// for a SCROLLBAR drag names the sidebar just like a row click does, so
// without this a thumb drag re-opens the page and discards what was
// staged on it.
int  g_page_node = -1;
int  g_advanced_has;
// The last control geometry reported, so a CHANGE -- a page change or a
// scroll -- is what triggers the next report.
int g_last_y[PAGE_MAX];
int g_last_reported_count = -1;

struct slot g_slot[PAGE_MAX];
int g_slot_count;

struct uui_label     g_page_title;
struct uui_label     g_page_desc;
struct uui_link      g_page_crumb;
char g_page_crumb_text[SETTING_ABI_CATEGORY_MAX];
// "Advanced" at the page's foot, opening the settings marked Advanced=1.
struct uui_expander  g_advanced_exp;
// THE SCREENSAVER'S "Test" BUTTON -- Windows' Preview. An ACTION, which
// the registry has no way to declare, so it is the page's own; shown only
// where `g_test_has` says it means something.
struct uui_button    g_test_btn;
int g_test_has;

char g_page_title_text[SETTING_ABI_LABEL_MAX];
char g_page_desc_text[SETTING_ABI_DESC_MAX];

// THE HEADER'S WORDS (mockup A, 2026-12-15): "Category >" over the page's
// name, Windows 11's breadcrumb -- or the category alone when it has one
// page, whose row in the sidebar is that page.
void page_heading(const char *cat, const char *page) {
    if (cat && cat[0] && !category_single(cat)) {
        strlcpy(g_page_crumb_text, cat, sizeof g_page_crumb_text);
        strlcpy(g_page_title_text, page, sizeof g_page_title_text);
    } else {
        g_page_crumb_text[0] = '\0';
        strlcpy(g_page_title_text, cat && cat[0] ? cat : page, sizeof g_page_title_text);
    }
}

// --- prose ------------------------------------------------------------

// How many rows the PAGE description needs at the width its label had in
// the last layout -- the app deciding before layout, which the
// natural_size rule allows (the cards do the same in uui_setting_row_fit).
#define PROSE_ROWS_MAX 4
void fit_rows(struct uui_label *l, const char *text) {
    l->text = text;
    uui_label_fit_wrap(l, PROSE_ROWS_MAX);
}

// The `unavailable` reason when there is one, otherwise the description.
// ONE place decides, because the rows reserved and the text drawn must be
// measured from the same string.
const char *slot_prose(int idx) {
    if (idx < 0) return "";
    return g_unavail[idx][0] ? g_unavail[idx] : g_desc[idx];
}

// **THE COMPOSITOR HAS TO STAND DOWN WHILE A CAPTURE IS ARMED.** Global
// shortcuts are matched before any client sees a key, so without this
// pressing Super+E to bind it would launch a file manager. It lapses if
// this window loses the focus, so a crash mid-capture cannot leave the
// desktop without shortcuts.
struct uapp *g_app;

void keycap_armed(void *ctx, int armed) {
    (void)ctx;
    if (g_app) uapp_inhibit_shortcuts(g_app, armed);
}

// THE LIST AS IT WOULD BE STORED: emptied, a shortcut whose default has keys
// stores SHORTCUT_UNBOUND, since an empty value reads as that default.
// A list that does not fit keeps the last value that did -- never "none"
// (the widget's max_len keeps it from happening).
static void keys_stored_form(struct slot *sl) {
    char v[SETTING_ABI_VALUE_MAX];
    if (!uui_keylist_value(&sl->keys, v, sizeof v)) return;
    strlcpy(sl->keys_value, v, sizeof sl->keys_value);
    if (!sl->keys_value[0] && sl->keys.deflt && sl->keys.deflt[0])
        strlcpy(sl->keys_value, SHORTCUT_UNBOUND, sizeof sl->keys_value);
}

// Nothing is WRITTEN: a shortcut stages like every other control, through
// control_changed() at the release or key that changed it, and Apply commits.
static void keys_changed(void *ctx) {
    (void)ctx;
    if (g_app) uapp_redraw(g_app);
}

// ANOTHER SHORTCUT ON THIS PAGE BOUND TO `combo`, as staged -- every
// shortcut is on one page, so the page's slots are all of them.
static const char *keys_owner(void *ctx, const char *combo) {
    for (int j = 0; j < g_slot_count; j++) {
        struct slot *o = &g_slot[j];
        if (o != ctx && o->kind == CTRL_KEYCAP && o->setting >= 0 && uui_keylist_has(&o->keys, combo))
            return g_label[o->setting];
    }
    return 0;
}

// "Use it here": the owner gives it up, staged like any other change.
static void keys_take(void *ctx, const char *combo) {
    for (int j = 0; j < g_slot_count; j++) {
        struct slot *o = &g_slot[j];
        if (o != ctx && o->kind == CTRL_KEYCAP && uui_keylist_remove(&o->keys, combo))
            control_changed(j);
    }
}

int keys_on_page(void) {
    for (int j = 0; j < g_slot_count; j++)
        if (g_slot[j].kind == CTRL_KEYCAP && g_slot[j].keys.deflt) return 1;
    return 0;
}

int keys_all_default(void) {
    for (int j = 0; j < g_slot_count; j++)
        if (g_slot[j].kind == CTRL_KEYCAP && !uui_keylist_is_default(&g_slot[j].keys)) return 0;
    return 1;
}

void keys_restore_all(void) {
    for (int j = 0; j < g_slot_count; j++) {
        if (g_slot[j].kind != CTRL_KEYCAP || uui_keylist_is_default(&g_slot[j].keys)) continue;
        uui_keylist_restore(&g_slot[j].keys);
        control_changed(j);
    }
}

// Every presentation disabled together, not just the one showing: a
// `Widget=` line can swap which one that is.
void set_slot_enabled(struct slot *sl, int idx) {
    int off = idx >= 0 && g_unavail[idx][0] != '\0';
    sl->radio.disabled  = off;
    sl->combo.disabled  = off;
    sl->slider.disabled = off;
    sl->spin.disabled   = off;
    sl->text.disabled   = off;
    sl->sw.disabled     = off;
    sl->seg.disabled    = off;
    sl->gallery.disabled = off;
    sl->dots.disabled   = off;
    sl->scale.disabled  = off;
    sl->row.disabled    = off;
}

// --- which control ------------------------------------------------------

// A two-valued setting whose values are a state and its absence gets a
// SWITCH. Returns the index of the "on" value, or -1.
static int onoff_index(const struct slot *sl) {
    static const char *const PAIRS[][2] = {
        { "on", "off" }, { "yes", "no" }, { "true", "false" },
        { "enabled", "disabled" }, { "1", "0" },
    };
    if (sl->choice_count != 2) return -1;
    for (unsigned p = 0; p < sizeof PAIRS / sizeof PAIRS[0]; p++)
        for (int on = 0; on < 2; on++)
            if (!strcmp(sl->choice_raw[on], PAIRS[p][0]) &&
                !strcmp(sl->choice_raw[1 - on], PAIRS[p][1]))
                return on;
    return -1;
}

// Few choices with SHORT names sit side by side as one segmented control;
// the budget is font-derived, so a bigger font tips a setting into a list
// rather than overflowing its card.
// The current page's slot for setting `name`, or -1 -- how a page's own
// card finds the row it follows.
int slot_named(const char *name) {
    for (int i = 0; i < g_slot_count; i++)
        if (g_slot[i].setting >= 0 && strcmp(g_name[g_slot[i].setting], name) == 0) return i;
    return -1;
}

// UP TO FIVE, measured as the control will draw them -- each segment as
// wide as its own label (`snug`) -- against a budget of a card's text
// column: wider than that and the card would have to stack it.
static int fits_segmented(const struct slot *sl) {
    if (sl->choice_count < 2 || sl->choice_count > 5) return 0;
    int total = 0;
    for (int c = 0; c < sl->choice_count; c++) {
        int w = ugfx_text_width(sl->choice[c]);
        if (w > ugfx_char_w() * 11) return 0;   // a name, not a sentence
        total += w + 2 * UUI_PAD_X;
    }
    return total <= ugfx_char_w() * 40;
}

// A CHOICE setting's control, from what its values ARE. /usr/share/settings's
// `Widget=dropdown` and `Widget=slider` are honoured as they always were;
// `radio` and no word at all both mean "pick by the values": a switch for
// on/off, a segmented control for a few short names, a list inside the
// card for a few long ones, a dropdown for many.
static int pick_kind(struct slot *sl, int idx) {
    sl->on_idx = onoff_index(sl);
    if (g_widget[idx] == SETTING_ABI_WIDGET_DROPDOWN) return CTRL_COMBO;
    if (g_widget[idx] == SETTING_ABI_WIDGET_SLIDER)   return CTRL_SLIDER;
    if (g_widget[idx] == SETTING_ABI_WIDGET_GALLERY)  return CTRL_GALLERY;
    if (g_widget[idx] == SETTING_ABI_WIDGET_SEGMENTED) return CTRL_SEGMENTED;
    if (g_widget[idx] == SETTING_ABI_WIDGET_COLOURS)  return CTRL_COLOURS;
    if (sl->on_idx >= 0)   return CTRL_SWITCH;
    if (fits_segmented(sl)) return CTRL_SEGMENTED;
    return sl->choice_count >= CHOICES_DROPDOWN_MIN ? CTRL_COMBO : CTRL_RADIO;
}

static void dots_attach(struct slot *sl, int idx);

// The page's next card. Its place is the last page's until it is laid out: forgotten, or its
// description is measured at that card's width.
void slot_add(int idx) {
    struct slot *sl = &g_slot[g_slot_count++];
    sl->row.x = sl->row.y = sl->row.w = sl->row.h = 0;
    load_slot(sl, idx);
}

void load_slot(struct slot *sl, int idx) {
    sl->setting = idx;
    sl->choice_count = 0;
    sl->staged = -1;
    sl->baseline = -1;
    sl->on_idx = -1;
    // A new page: the card's fit starts over.
    sl->row.desc_rows = 1;
    sl->row.stacked_auto = 0;
    sl->row.changed = 0;
    sl->row.shield = !opt_of(idx) && usetting_needs_admin_flags(g_sflags[idx]);
    sl->section[0] = '\0';
    if (!opt_of(idx)) {
        // g_name is "<ns>.<name>"; the text file is named the same way.
        const char *name = g_name[idx];
        size_t nl = strlen(g_ns[idx]);
        if (nl && !strncmp(name, g_ns[idx], nl) && name[nl] == '.') name += nl + 1;
        uschema_text_word(g_ns[idx], name, SETTING_TEXT_KEY_SECTION, sl->section, sizeof sl->section);
    }

    if (g_type[idx] == SETTING_ABI_TYPE_INT) {
        // A NUMBER GETS A SPINBOX bounded by the REGISTRY's range, so it
        // can never offer a value setting_set() would refuse.
        int cur = 0;
        for (const char *p = g_value[idx]; *p >= '0' && *p <= '9'; p++)
            cur = cur * 10 + (*p - '0');
        uui_spinbox_init(&sl->spin, cur, g_imin[idx], g_imax[idx],
                          g_istep[idx], g_unit[idx][0] ? g_unit[idx] : 0);
        sl->baseline = uui_spinbox_value(&sl->spin);   // the NUMBER -- see struct slot
        sl->staged = sl->baseline;
        // A SMALL RANGE IS DRAGGED: a slider with the value beside it
        // (Windows 11's and GNOME's shape for a number), the same range.
        int step = g_istep[idx] > 0 ? g_istep[idx] : 1;
        long span = (long)g_imax[idx] - g_imin[idx];
        sl->kind = span > 0 && span / step <= SCALE_STEPS_MAX ? CTRL_SCALE : CTRL_SPIN;
        uui_scale_init(&sl->scale, g_imin[idx], g_imax[idx], sl->baseline);
        sl->scale.step = step;
        sl->scale.page = step * 10;
        scale_text(sl);
        // ONCE, here: init zeroes the label's rect, and the readout is
        // rewritten on every drag motion with no relayout after it.
        uui_label_init(&sl->scale_lbl, sl->scale_txt);
        set_slot_enabled(sl, idx);
        return;
    }

    if (g_type[idx] == SETTING_ABI_TYPE_KEYCOMBO) {
        // Pressed, not spelled -- why KEYCOMBO is a type of its own.
        sl->kind = CTRL_KEYCAP;
        // Its DEFAULT is the declaration's, the value an unset key reads as.
        static struct uschema s;
        int declared = uschema_find(g_name[idx], &s);
        uui_keylist_free(&sl->keys);
        uui_keylist_init(&sl->keys, g_value[idx], declared ? s.def : 0);
        sl->keys.on_arm = keycap_armed;
        sl->keys.on_change = keys_changed;
        sl->keys.owner_of = keys_owner;
        sl->keys.on_take = keys_take;
        sl->keys.ctx = sl;
        sl->keys.max_len = SETTING_ABI_VALUE_MAX - 1;
        sl->keys_value[0] = '\0';
        // The baseline as the control SPELLS it, so a hand-edited "win+e"
        // does not read as a change the moment the page opens.
        keys_stored_form(sl);
        strlcpy(sl->baseline_buf, sl->keys_value, sizeof sl->baseline_buf);
        sl->baseline = 0;
        sl->staged = 0;
        set_slot_enabled(sl, idx);
        return;
    }

    if (g_type[idx] != SETTING_ABI_TYPE_ENUM) {
        // FREE TEXT: `staged` is a changed FLAG here (see struct slot).
        sl->kind = CTRL_TEXT;
        uui_textbox_init(&sl->text, g_value[idx]);
        strlcpy(sl->baseline_buf, g_value[idx], sizeof sl->baseline_buf);
        sl->baseline = 0;
        sl->staged = 0;
        set_slot_enabled(sl, idx);
        return;
    }

    const struct usaver_opt *o = opt_of(idx);
    // THE DESKTOP'S SIZE IS SHOWN AS A SIZE: `auto` is no stop on its slider,
    // and while it is the value the one in effect is where the thumb stands
    // -- not staged, so it is stored only once a person moves it.
    int is_size = !o && !strcmp(g_name[idx], UDISPLAYSIZE_SETTING);
    char now[SETTING_ABI_VALUE_MAX];
    strlcpy(now, g_value[idx], sizeof now);
    if (is_size && !strcmp(now, UDISPLAYSIZE_AUTO)) snprintf(now, sizeof now, "%d", ugfx_scale_pct());
    int c = 0;
    for (int at = 0; ; at++) {
        // THE RAW VALUE IS WHAT GETS STORED; the label is what is shown.
        char raw[SETTING_ABI_VALUE_MAX], disp[SETTING_ABI_LABEL_MAX];
        if (o) {
            if (at >= o->choice_count) break;
            strlcpy(raw, o->choice[at], sizeof raw);
            usaver_display(raw, disp, sizeof disp);
        } else {
            struct setting_msg m;
            memset(&m, 0, sizeof m);
            m.op = SETTING_OP_CHOICE;
            m.index = idx;
            m.choice = at;
            if (usetting_dispatch(&m) != 0) break; // past the last one
            strlcpy(raw, m.value, sizeof raw);
            strlcpy(disp, m.label, sizeof disp);
            if (is_size && !strcmp(raw, UDISPLAYSIZE_AUTO)) continue;
        }
        if (!UGROW(sl->choice, sl->choice_cap, c + 1) || !UGROW(sl->choice_raw, sl->raw_cap, c + 1) ||
            !UGROW(sl->choice_ptr, sl->ptr_cap, c + 1)) {
            ulogf("settings: out of memory at %s's choice %d\n", g_name[idx], c);
            break;
        }
        strlcpy(sl->choice_raw[c], raw, sizeof sl->choice_raw[c]);
        strlcpy(sl->choice[c], disp, sizeof sl->choice[c]);
        if (strcmp(raw, now) == 0) {
            sl->baseline = c;
            sl->staged = c;
        }
        sl->choice_count = ++c;
    }
    for (c = 0; c < sl->choice_count; c++) sl->choice_ptr[c] = sl->choice[c];
    sl->kind = pick_kind(sl, idx);

    sl->radio.options = sl->choice_ptr;
    sl->radio.count = sl->choice_count;
    sl->radio.cols = 1;
    sl->radio.selected = sl->staged;
    // init IS a dropdown's setter, and re-initing resets its popup scroll.
    uui_dropdown_init(&sl->combo, 0, 0, 0, 0, sl->choice_ptr, sl->choice_count);
    sl->combo.list.selected = sl->staged;
    uui_slider_set_options(&sl->slider, sl->choice_ptr, sl->choice_count);
    sl->slider.selected = sl->staged;
    // Every stop named, and the wheel left to the page: a sweep past one of
    // these would resize the desktop at the next Apply.
    sl->slider.name_all = sl->slider.no_wheel = is_size || (!o && !strcmp(g_name[idx], UDISPLAYSIZE_TEXT_SETTING));
    sl->slider.mark = 0;
    int best = is_size ? udisplaysize_recommended() : 0;   // 0: the screen does not say how wide it is
    for (c = 0; best && c < sl->choice_count; c++)
        if (atoi(sl->choice_raw[c]) == best) { sl->slider.mark = "Recommended"; sl->slider.mark_at = c; }
    uui_segmented_init(&sl->seg, sl->choice_ptr, sl->choice_count, sl->staged);
    sl->seg.snug = 1;   // fits_segmented() measured it so
    uui_switch_init(&sl->sw, sl->on_idx >= 0 && sl->staged == sl->on_idx);
    uui_gallery_init(&sl->gallery, sl->choice_ptr, sl->choice_count, sl->staged);
    if (sl->kind == CTRL_GALLERY) preview_attach(sl, idx);
    if (sl->kind == CTRL_COLOURS) dots_attach(sl, idx);
    set_slot_enabled(sl, idx);
}

// `auto` SHOWS THE SIZE IN EFFECT, which fontd changes AFTER the setting: a
// slot loaded between the two has the old one. Called when the font moves.
void slot_size_follow(void) {
    struct slot *sl = slot_find(UDISPLAYSIZE_SETTING);
    if (!sl || sl->staged != sl->baseline || strcmp(g_value[sl->setting], UDISPLAYSIZE_AUTO)) return;
    for (int c = 0; c < sl->choice_count; c++)
        if (atoi(sl->choice_raw[c]) == ugfx_scale_pct()) sl->baseline = sl->staged = sl->slider.selected = c;
}

// Widget=colours: each choice's dot from `Colour.<value>=` -- RRGGBB, or
// `accent` for the theme's; grey when the file names none.
static void dots_attach(struct slot *sl, int idx) {
    if (!UGROW(sl->dot_rgb, sl->dot_cap, sl->choice_count > 0 ? sl->choice_count : 1)) {
        sl->kind = CTRL_SEGMENTED;   // the names alone, rather than no control
        return;
    }
    const char *name = g_name[idx];
    size_t nl = strlen(g_ns[idx]);
    if (nl && !strncmp(name, g_ns[idx], nl) && name[nl] == '.') name += nl + 1;
    for (int c = 0; c < sl->choice_count; c++) {
        char key[SETTING_ABI_VALUE_MAX + 8], word[16];
        snprintf(key, sizeof key, "%s%s", SETTING_TEXT_KEY_COLOUR, sl->choice_raw[c]);
        uint32_t rgb = UTHEME_OUTLINE;
        if (uschema_text_word(g_ns[idx], name, key, word, sizeof word)) {
            if (!strcmp(word, "accent")) rgb = UTHEME_ACCENT;
            else rgb = (uint32_t)strtoul(word, 0, 16) & 0xFFFFFF;
        }
        sl->dot_rgb[c] = rgb;
    }
    uui_colourdots_init(&sl->dots, sl->choice_ptr, sl->dot_rgb, sl->choice_count, sl->staged);
}

// A slider's readout: the number and its unit, "60 min", "0 = off" left
// to the description. Followed live while it is dragged (settings.c).
void scale_text(struct slot *sl) {
    int idx = sl->setting;
    long v = uui_scale_value(&sl->scale);
    if (idx >= 0 && g_unit[idx][0])
        snprintf(sl->scale_txt, sizeof sl->scale_txt, "%ld %s", v, g_unit[idx]);
    else
        snprintf(sl->scale_txt, sizeof sl->scale_txt, "%ld", v);
}

// The value this slot would store, whichever control it is showing -- the
// one function the commit, its log line and the status text all ask.
const char *staged_value(struct slot *sl) {
    if (sl->kind == CTRL_TEXT) return uui_textbox_text(&sl->text);
    if (sl->kind == CTRL_KEYCAP) return sl->keys_value;
    if (sl->kind == CTRL_SPIN || sl->kind == CTRL_SCALE) {
        snprintf(sl->staged_buf, sizeof sl->staged_buf, "%d", sl->staged);
        return sl->staged_buf;
    }
    if (sl->staged < 0 || sl->staged >= sl->choice_count) return "";
    return sl->choice_raw[sl->staged];
}

// How many of the page's settings are staged but not yet applied.
int page_changes(void) {
    if (g_show_remote) return remote_changes();   // a page of its own, staged there
    int n = 0;
    for (int i = 0; i < g_slot_count; i++)
        if (g_slot[i].setting >= 0 && g_slot[i].staged != g_slot[i].baseline) n++;
    return n;
}
int page_dirty(void) { return page_changes() > 0; }
// Of those, how many are the machine's -- Apply asks for administrator rights.
int page_admin_changes(void) {
    if (g_show_remote) return usetting_needs_admin_flags(0) ? remote_changes() : 0;
    int n = 0;
    for (int i = 0; i < g_slot_count; i++)
        if (g_slot[i].setting >= 0 && g_slot[i].staged != g_slot[i].baseline &&
            !opt_of(g_slot[i].setting) && usetting_needs_admin_flags(g_sflags[g_slot[i].setting]))
            n++;
    return n;
}

int g_page_captions;

// Shows the page for group `g`: its settings in Order= then registration
// order, with advanced ones held back unless asked for.
void open_group(int g) {
    g_page_group = g;
    g_prose_fitted = 0;   // load_slot() resets every card's fit: ask again
    g_show_sysinfo = 0;
    g_show_startup = 0;
    g_show_adapters = 0;
    g_show_remote = 0;
    g_slot_count = 0;
    g_saver_slot = -1;
    g_saver_base = -1;
    preview_reset();   // a new page: the last one's decoded pictures go

    int hidden_advanced = 0, page_advanced = 0;
    // A selection sort over the group's settings: the registry's own
    // order has to survive as the tie-break.
    static int *taken;
    static int taken_cap;
    if (taken_cap < g_cap) {
        int *t = realloc(taken, (size_t)g_cap * sizeof *t);
        if (!t) return;
        taken = t;
        taken_cap = g_cap;
    }
    for (int i = 0; i < g_setting_count; i++) taken[i] = 0;
    for (;;) {
        int best = -1;
        for (int i = 0; i < g_setting_count; i++) {
            if (taken[i]) continue;
            if (strcmp(g_cat_of[i], g_group_cat[g]) != 0) continue;
            if (strcmp(group_key_of(i), g_group_key[g]) != 0) continue;
            // HIDDEN: on no page, yet still loaded -- a slot's index is the
            // registry's (SETTING_OP_CHOICE by idx), so the table never skips.
            if (g_sflags[i] & SETTING_ABI_SF_HIDDEN) { taken[i] = 1; continue; }
            if (g_sflags[i] & SETTING_ABI_SF_ADVANCED) {
                page_advanced++;
                if (!g_show_advanced) {
                    hidden_advanced++;
                    taken[i] = 1;
                    continue;
                }
            }
            if (best < 0 || g_order[i] < g_order[best]) best = i;
        }
        if (best < 0) break;
        taken[best] = 1;
        if (g_slot_count >= PAGE_MAX) {
            // REPORTED, never silently cut.
            snprintf(g_status, sizeof g_status,
                     "%s: too many settings for one page -- use `config list`",
                     g_group_label[g]);
            break;
        }
        slot_add(best);
    }

    page_heading(g_group_cat[g], g_group_label[g]);
    g_page_desc_text[0] = '\0';
    struct setting_msg m;
    memset(&m, 0, sizeof m);
    m.op = SETTING_OP_GROUP_TEXT;
    snprintf(m.name, sizeof m.name, "%s/%s", g_group_cat[g], g_group_key[g]);
    if (usetting_dispatch(&m) == 0 && m.description[0])
        strlcpy(g_page_desc_text, m.description, sizeof g_page_desc_text);
    fit_rows(&g_page_desc, g_page_desc_text);

    find_requirements();

    // Found by the setting it carries, not the page's NAME, so a page
    // renamed in /usr/share/settings keeps it.
    g_test_has = 0;
    for (int i = 0; i < g_slot_count; i++)
        if (g_slot[i].setting >= 0 && strcmp(g_name[g_slot[i].setting], OWNER_SAVER) == 0)
            g_test_has = 1;

    // The chosen saver's or effect's own options, after the settings that
    // select it (set_owner.c).
    const char *own_kind = 0;
    const char *own_name = page_owner(&own_kind);
    g_page_owner_kind = own_kind;
    if (own_kind) {
        g_saver_slot = g_slot_count;
        rebuild_owner_options(own_kind, own_name);
    } else {
        // NO OWNER MEANS NO OPTIONS, and g_saver must say so -- the count
        // is read from it, and the previous page may have filled it.
        g_saver.opt_count = 0;
        g_saver.name[0] = '\0';
    }
    ulogf("settings: owner %s %s opts %d\n",
          own_kind ? own_kind : "-", own_name ? own_name : "-", g_saver.opt_count);

    g_advanced_exp.open = g_show_advanced;
    // Only on a page that HAS an advanced setting. Not `|| g_show_advanced`:
    // the flag is global, so that put the toggle on every page once checked.
    g_advanced_has = page_advanced > 0;
    static char adv_sub[48];
    // The same words open or closed, so the header keeps its height.
    snprintf(adv_sub, sizeof adv_sub, "%d setting%s", page_advanced,
             page_advanced == 1 ? "" : "s");
    g_advanced_exp.subtitle = adv_sub;

    clock_page_opened();
    kbd_page_opened();
    bootmode_page_opened();
    mouse_page_opened();
    trash_page_opened();
    notify_page_opened();
    snd_page_opened();
    relayout_page();
    // `captions` and `disabled` are otherwise INVISIBLE to a test.
    int off = 0;
    for (int i = 0; i < g_slot_count; i++)
        if (g_slot[i].setting >= 0 && g_unavail[g_slot[i].setting][0]) off++;
    ulogf("settings: page %s/%s slots %d advanced %d captions %d disabled %d\n",
          g_group_cat[g], g_group_key[g], g_slot_count, hidden_advanced,
          g_page_captions, off);
}

// THE MACHINE'S CHANGES ON A PAGE (users D3b): collected by apply_page()
// and made by privd after ONE administrator prompt, off the frame.
static struct usetting_change *g_adm;
static char (*g_adm_name)[SETTING_ABI_QUALIFIED_MAX], (*g_adm_val)[SETTING_ABI_VALUE_MAX];
static int g_adm_n, g_adm_busy, g_adm_group, g_adm_reboot;
static char g_adm_note[96];   // the person's own changes' outcome, said after

int page_admin_pending(void) { return g_adm_busy || remote_busy(); }

static void adm_free(void) {
    free(g_adm); free(g_adm_name); free(g_adm_val);
    g_adm = 0; g_adm_name = 0; g_adm_val = 0;
    g_adm_n = 0;
}

static int adm_work(void *arg) {
    (void)arg;
    return usetting_apply_admin(g_adm, g_adm_n) < 0 ? -errno : 0;
}

static void reload_page(void) {
    char keep[sizeof g_status];
    strlcpy(keep, g_status, sizeof keep);
    int keep_node = uui_sidebar_selected_id(&g_tree);
    reload_settings();
    uui_sidebar_select_id(&g_tree, keep_node);
    if (g_page_group >= 0 && g_page_group < g_group_count) open_group(g_page_group);
    strlcpy(g_status, keep, sizeof g_status);   // what Apply said, kept over the reload
}

static void adm_done(struct uapp *a, int rc, int err, void *arg) {
    (void)arg; (void)err;
    int n = g_adm_n;
    g_adm_busy = 0;
    if (rc == 0 && g_adm_reboot)
        snprintf(g_status, sizeof g_status, "Saved for everyone -- %d take effect at the next boot%s", g_adm_reboot, g_adm_note);
    else if (rc == 0) snprintf(g_status, sizeof g_status, "Saved %d change(s) for everyone on this computer%s", n, g_adm_note);
    else if (rc == -ECANCELED) snprintf(g_status, sizeof g_status, "Not applied -- administrator rights were not given%s", g_adm_note);
    else if (rc == -EINVAL) snprintf(g_status, sizeof g_status, "A value was refused -- the page shows what applied%s", g_adm_note);
    else snprintf(g_status, sizeof g_status, "Not applied -- %s%s", upriv_strerror(-rc), g_adm_note);
    ulogf("settings: machine changes %d result %d\n", n, rc);
    adm_free();
    // What is in effect, the person's changes made before the prompt too --
    // on the page that asked; another one, opened meanwhile, keeps its edits.
    if (g_page_group == g_adm_group) reload_page();
    uapp_redraw(a);
}

// Display's three rows about the mode, which know of each other.
#define SET_RESOLUTION "system.resolution"
#define SET_SCALING    "system.scaling"
#define SET_REFRESH    "system.refresh_rate"
static int is_resolution(const struct slot *sl) {
    return sl->setting >= 0 && !opt_of(sl->setting) && !strcmp(g_name[sl->setting], SET_RESOLUTION);
}

// Applies every staged change on the page, and reports the OUTCOME:
// SETTING_UNSAVED is live but will not survive a reboot, which a settings
// UI must never report as plain success. A machine-wide change goes to
// privd instead (adm_work()), and the page answers 0 -- not applied YET.
int apply_page(void) {
    int changed = 0, failed = 0, unsaved = 0, needs_reboot = 0;
    if (g_adm_busy) return 0;
    if (g_show_remote) return remote_apply();
    adm_free();
    g_adm_reboot = 0;
    g_adm = calloc((size_t)g_slot_count + 1, sizeof *g_adm);
    g_adm_name = calloc((size_t)g_slot_count + 1, sizeof *g_adm_name);
    g_adm_val = calloc((size_t)g_slot_count + 1, sizeof *g_adm_val);
    if (!g_adm || !g_adm_name || !g_adm_val) { adm_free(); strlcpy(g_status, "Out of memory", sizeof g_status); return 0; }

    // A NEW SIZE AND ITS RATE ARE ONE CHANGE, "1024x768@60": a CRT goes dark once.
    struct slot *res_sl = slot_find(SET_RESOLUTION), *rate_with = slot_find(SET_REFRESH);
    if (!res_sl || res_sl->staged == res_sl->baseline || (rate_with && slot_disabled(rate_with))) rate_with = 0;
    for (int i = 0; i < g_slot_count; i++) {
        struct slot *sl = &g_slot[i];
        if (sl->setting < 0 || sl->staged < 0) continue;
        if (sl->staged == sl->baseline) continue;
        if (sl == rate_with) continue;   // went with its size, below
        struct slot *rate = is_resolution(sl) ? rate_with : 0;

        // A SAVER OPTION IS A LINE IN A FILE: the write is the change.
        const struct usaver_opt *o = opt_of(sl->setting);
        if (o) {
            int ok = uconf_set(g_file[sl->setting], o->key, staged_value(sl));
            if (ok) changed++; else failed++;
            ulogf("settings: set %s %s result %s\n", g_name[sl->setting],
                  staged_value(sl), ok ? "saved" : "FAILED");
            continue;
        }

        // A THEME carries settings of its own (set_theme.c).
        if (theme_apply_slot(sl, &changed)) continue;

        if (usetting_needs_admin_flags(g_sflags[sl->setting])) {
            strlcpy(g_adm_name[g_adm_n], g_name[sl->setting], sizeof g_adm_name[0]);
            strlcpy(g_adm_val[g_adm_n], staged_value(sl), sizeof g_adm_val[0]);
            g_adm[g_adm_n].name = g_adm_name[g_adm_n];
            g_adm[g_adm_n].value = g_adm_val[g_adm_n];
            g_adm_n++;
            if (g_sflags[sl->setting] & SETTING_ABI_SF_REBOOT) g_adm_reboot++;
            continue;
        }

        struct setting_msg m;
        memset(&m, 0, sizeof m);
        m.op = SETTING_OP_SET;
        strlcpy(m.name, g_name[sl->setting], sizeof m.name);
        strlcpy(m.value, staged_value(sl), sizeof m.value);
        if (rate) snprintf(m.value, sizeof m.value, "%s@%s", staged_value(sl), staged_value(rate));
        if (usetting_dispatch(&m) != 0) { failed++; continue; }

        ulogf("settings: set %s %s result %u\n", g_name[sl->setting],
              staged_value(sl), m.result);
        if (m.result == SETTING_SAVED) changed++;
        else if (m.result == SETTING_UNSAVED) { changed++; unsaved++; }
        else failed++;
        if (g_sflags[sl->setting] & SETTING_ABI_SF_REBOOT) needs_reboot++;
    }

    if (failed)
        snprintf(g_status, sizeof g_status, "%d change(s) were refused", failed);
    else if (unsaved)
        snprintf(g_status, sizeof g_status,
                 "Applied, but %d did not save -- they revert at the next boot", unsaved);
    else if (needs_reboot)
        snprintf(g_status, sizeof g_status,
                 "Saved -- %d change(s) take effect at the next boot", needs_reboot);
    else if (changed)
        snprintf(g_status, sizeof g_status, "Saved %d change(s)", changed);
    else
        strlcpy(g_status, "Nothing to apply", sizeof g_status);

    if (g_adm_n) {
        // The person's own changes are made already; the page reloads once
        // privd has answered for the rest.
        if (!g_app || uapp_run_then(g_app, adm_work, 0, adm_done) != 0) {
            adm_free();
            strlcpy(g_status, "Could not ask for administrator rights", sizeof g_status);
            return 0;
        }
        g_adm_busy = 1;
        g_adm_group = g_page_group;
        g_adm_note[0] = '\0';
        if (failed) snprintf(g_adm_note, sizeof g_adm_note, "; %d of yours refused", failed);
        else if (unsaved) snprintf(g_adm_note, sizeof g_adm_note, "; %d of yours did not save", unsaved);
        strlcpy(g_status, "Asking for administrator rights...", sizeof g_status);
        return 0;
    }
    adm_free();
    // Re-read: what is in effect is what the registry now says, not what
    // was asked for.
    if (changed) reload_page();
    return failed == 0;
}

// --- rows that follow another row's STAGED value -------------------------
//
// `WhenUnmet=hide` beside a Requires= that names a setting ON THE SAME
// PAGE: the row is shown only while that setting's STAGED value matches,
// so the Wallpaper page's Picture / Live / Plain colour switch swaps the
// rows under it as it is clicked, before Apply -- Windows' and KDE's
// background pages. Without the key a Requires= row greys, as before.
//
// Apply writes slots in page order and the controller sorts first, so
// the requirement is met by the time a shown row is written.
// The controlling slot PLUS ONE, so the zeroed array before any page
// opens reads as "follows nothing" rather than "follows slot 0".
static int g_req_slot[PAGE_MAX];
static char g_req_value[PAGE_MAX][SETTING_ABI_VALUE_MAX];

void find_requirements(void) {
    for (int i = 0; i < PAGE_MAX; i++) g_req_slot[i] = 0;
    for (int i = 0; i < g_slot_count; i++) {
        int k = g_slot[i].setting;
        if (k < 0 || opt_of(k)) continue;
        const char *name = g_name[k];
        size_t nl = strlen(g_ns[k]);
        if (nl && !strncmp(name, g_ns[k], nl) && name[nl] == '.') name += nl + 1;
        char word[16];
        if (!uschema_text_word(g_ns[k], name, "WhenUnmet", word, sizeof word) || strcmp(word, "hide"))
            continue;
        struct uschema s;
        if (!uschema_find(g_name[k], &s) || !s.req_name[0]) continue;
        for (int j = 0; j < g_slot_count; j++) {
            int c = g_slot[j].setting;
            if (j == i || c < 0 || strcmp(g_name[c], s.req_name)) continue;
            g_req_slot[i] = j + 1;
            strlcpy(g_req_value[i], s.req_value, sizeof g_req_value[i]);
            // ITS VISIBILITY SAYS IT. Greyed as well, a row shown because
            // the switch was just moved would be shown disabled until Apply.
            g_unavail[k][0] = '\0';
            set_slot_enabled(&g_slot[i], k);
        }
    }
}

int slot_hidden(int i) {
    if (i < 0 || i >= g_slot_count) return 0;
    // An owner's synthesised options go wherever the owner goes.
    if (g_saver_slot >= 0 && i >= g_saver_slot) {
        for (int o = 0; o < g_saver_slot; o++)
            if (g_slot[o].setting >= 0 && owner_kind(g_slot[o].setting)) return slot_hidden(o);
        return 0;
    }
    int j = g_req_slot[i] - 1;
    return j >= 0 && strcmp(staged_value(&g_slot[j]), g_req_value[i]) != 0;
}

static int controls_rows(int slot_index) {
    for (int i = 0; i < g_slot_count; i++)
        if (g_req_slot[i] == slot_index + 1) return 1;
    return 0;
}

// --- the page's items ---------------------------------------------------

struct uui_item PAGE[PAGE_ITEMS];
int PAGE_COUNT;
// The sections' cards and the rows inside them: a section's rows are a
// contiguous run of g_sec_rows, moved there from PAGE by group_sections().
static struct uui_section g_sec[PAGE_MAX];
static struct uui_item g_sec_rows[PAGE_ITEMS];
// THE SECTION EACH PAGE ITEM JOINS, by PAGE index (NULL: none), read by
// group_sections() once the page is emitted -- so a card a page draws in
// code joins a section as a registry row does.
static const char *g_item_sec[PAGE_ITEMS];

void page_join(int from, int to, const char *title) {
    for (int k = from; k < to && k < PAGE_ITEMS; k++) g_item_sec[k] = title && title[0] ? title : 0;
}

// A card-drawing item draws none of its own inside a section's card.
static void set_flat(const struct uui_item *it, int flat) {
    if (it->ops == &uui_setting_row_ops) ((struct uui_setting_row *)it->widget)->flat = flat;
    else if (it->ops == &uui_actionlist_ops) ((struct uui_actionlist *)it->widget)->flat = flat;
}

// CONSECUTIVE items tagged with one title become one uui_section in their
// place; an untagged item between two ends the first. A section named as
// the page has no heading: the header says it already (Recovery, Web
// Browser). Every item in range is flat exactly when it is in one.
static int group_sections(int from, int n) {
    int w = from, nsec = 0, nrows = 0;
    for (int i = from; i < n;) {
        set_flat(&PAGE[i], 0);
        const char *t = g_item_sec[i];
        if (!t || nsec >= PAGE_MAX) { PAGE[w++] = PAGE[i++]; continue; }
        int at = nrows;
        for (; i < n && g_item_sec[i] && !strcmp(g_item_sec[i], t) && nrows < PAGE_ITEMS; i++) {
            set_flat(&PAGE[i], 1);
            g_sec_rows[nrows++] = PAGE[i];
        }
        struct uui_section *sc = &g_sec[nsec++];
        uui_section_init(sc, strcmp(t, g_page_title_text) ? t : "", &g_sec_rows[at], nrows - at);
        PAGE[w++] = (struct uui_item)UUI_ITEM(section, *sc, "section",
                                       .flags = UUI_FILL_W);
    }
    for (int k = from; k < n; k++) g_item_sec[k] = 0;
    return w;
}
static struct uui_item g_adv_rows[PAGE_MAX];   // the Advanced card's, while open

// AN ADVANCED SETTING IS SHOWN INSIDE THE ADVANCED CARD, never on the page
// above it -- the chevron says where it opened (uui_expander.h).
static int slot_is_advanced(const struct slot *sl) {
    return sl->setting >= 0 && (g_sflags[sl->setting] & SETTING_ABI_SF_ADVANCED);
}
static struct uui_space g_bar_room;
static int g_bar_room_at = -1, g_bar_room_shown;

// The room is there only while the bar is, so a page that fits has no
// scrollbar for it.
void page_bar_room(int show) {
    g_bar_room_shown = show;
    if (g_bar_room_at < 0 || g_bar_room_at >= PAGE_COUNT || PAGE[g_bar_room_at].hidden == !show) return;
    PAGE[g_bar_room_at].hidden = !show;
    uui_scrollview_content_changed(&PAGE_SCROLL);
}
struct uui_layout PAGE_LAYOUT;
struct uui_scrollview PAGE_SCROLL;

// THE FOCUS RING: search, sidebar, the page's controls, then the Apply bar's
// buttons -- everything, in reading order (settings.c fills the ends).
struct uui_focusable FOCUS[FOCUS_MAX];
int FOCUS_COUNT;
struct uui_focus PAGE_FOCUS;

// The control item a slot shows, and its focus entry.
static struct uui_item slot_control(struct slot *sl, int i, struct uui_focusable *f) {
    struct uui_item it = { .id = ID_CONTROL_BASE + i };
    switch (sl->kind) {
    case CTRL_COMBO:     it.ops = &uui_dropdown_ops;    it.widget = &sl->combo;  break;
    case CTRL_SLIDER:    it.ops = &uui_slider_ops;      it.widget = &sl->slider;
                         it.flags = UUI_FILL_W; break;
    // A field has no natural width at all, so it is stretched.
    case CTRL_TEXT:      it.ops = &uui_textbox_ops;     it.widget = &sl->text;
                         it.flags = UUI_FILL_W; break;
    case CTRL_KEYCAP:    it.ops = &uui_keylist_ops;     it.widget = &sl->keys; break;
    case CTRL_SPIN:      it.ops = &uui_spinbox_ops;     it.widget = &sl->spin;   break;
    case CTRL_SWITCH:    it.ops = &uui_switch_ops;      it.widget = &sl->sw;     break;
    case CTRL_SEGMENTED: it.ops = &uui_segmented_ops;   it.widget = &sl->seg;    break;
    case CTRL_COLOURS:   it.ops = &uui_colourdots_ops;  it.widget = &sl->dots;   break;
    // Cards across the card's whole width, under its text.
    case CTRL_GALLERY:   it.ops = &uui_gallery_ops;     it.widget = &sl->gallery;
                         it.flags = UUI_FILL_W; break;
    case CTRL_SCALE:
        // The slider and its readout in a row; the SLIDER carries the id
        // and the focus, the row is what the card places.
        sl->scale_items[0] = (struct uui_item)UUI_ITEM(scale, sl->scale, 0,
                                                .id = ID_CONTROL_BASE + i, .flags = UUI_FILL_W);
        // The readout as wide as the LONGEST value, so a drag never
        // reflows the row under the pointer.
        {
            char widest[32];
            int idx = sl->setting;
            snprintf(widest, sizeof widest, "%ld %s", sl->scale.max < -sl->scale.min ?
                     sl->scale.min : sl->scale.max, idx >= 0 ? g_unit[idx] : "");
            sl->scale_items[1] = (struct uui_item)UUI_ITEM(label, sl->scale_lbl, 0,
                                                    .main_size = ugfx_text_width(widest) + ugfx_char_w());
        }
        sl->scale_row = (struct uui_layout){ .dir = UUI_ROW, .items = sl->scale_items, .count = 2 };
        it = (struct uui_item)UUI_ITEM(layout, sl->scale_row, 0,
                                .flags = UUI_FILL_W);
        *f = (struct uui_focusable){ &sl->scale, &uui_scale_ops };
        return it;
    default:             it.ops = &uui_radio_list_ops;  it.widget = &sl->radio;  break;
    }
    *f = (struct uui_focusable){ it.widget, it.ops };
    return it;
}

// ONE SLOT'S CARD, written into a caller's array -- the page and the
// options dialog build the same cards from the same slots.
//
// The card's fit state (desc_rows, stacked_auto) is NOT reset here: this
// runs on every relayout, and resetting it would undo the fit that asked
// for the relayout.
int emit_slot(struct uui_item *out, int n, int i,
              struct uui_focusable *focus, int *nfocus) {
    struct slot *sl = &g_slot[i];
    struct uui_setting_row *r = &sl->row;
    r->control = slot_control(sl, i, &focus[(*nfocus)++]);
    r->title = sl->setting >= 0 ? g_label[sl->setting] : "";
    r->desc = slot_prose(sl->setting);
    // PICTURES NAMED ALREADY: a gallery under a section heading of its own
    // name is the pictures alone (Effects' Minimize effect), and one named
    // as the page says it once, in the header (Theme). Any other card keeps
    // its title, read on its own as Windows 11's are; a reason a setting is
    // unavailable, and the admin shield that sits before a title, are never
    // dropped.
    if (sl->setting >= 0 && sl->kind == CTRL_GALLERY && !g_unavail[sl->setting][0] && !r->shield) {
        if (sl->section[0] && !strcmp(sl->section, r->title)) r->title = r->desc = "";
        else if (!strcmp(r->title, g_page_title_text)) r->title = "";
    }
    r->stacked = sl->kind == CTRL_RADIO || sl->kind == CTRL_GALLERY;
    r->changed = sl->setting >= 0 && sl->staged != sl->baseline;
    out[n++] = (struct uui_item)UUI_ITEM(setting_row, *r, 0,
                                  .flags = UUI_FILL_W);
    g_page_captions++;
    return n;
}

static struct uui_custom g_monitor;
static void draw_monitor(struct ugfx_surface *s, const struct uui_custom *c) {
    preview_monitor(s, c->x, c->y, c->w, c->h, staged_value((struct slot *)c->state));
}

// DISPLAY > SCREEN'S MONITOR, above Resolution (mockup D1): the staged
// mode, placed on the panel as the staged Scaling places it. A scaling
// row the kernel calls unavailable means no scaler.
static struct uui_custom g_screen;
static struct preview_screen g_screen_ps;

// ANOTHER SIZE BRINGS ITS OWN RATES, before Apply: the Refresh rate row lists
// those of the size staged, on the one it gets if nobody chooses -- or, for
// the size on screen, the one it has. A display with no choice of rate has
// its row left alone.
static void rates_follow(struct slot *res) {
    struct slot *sl = slot_find(SET_REFRESH);
    char size[SETTING_ABI_VALUE_MAX];
    if (!sl || sl->kind != CTRL_COMBO || res->staged < 0) return;
    struct query_display_mode m;
    int n = 0, sel = -1, here = res->staged == res->baseline;
    for (unsigned i = 0; sys_query_record(QUERY_DISPLAY_MODES, i, &m, sizeof m) >= (int)sizeof m; i++) {
        snprintf(size, sizeof size, "%llux%llu", (unsigned long long)m.width, (unsigned long long)m.height);
        if (!m.hz || strcmp(size, staged_value(res))) continue;
        if (!UGROW(sl->choice, sl->choice_cap, n + 1) || !UGROW(sl->choice_raw, sl->raw_cap, n + 1) ||
            !UGROW(sl->choice_ptr, sl->ptr_cap, n + 1))
            break;
        snprintf(sl->choice_raw[n], sizeof sl->choice_raw[n], "%llu", (unsigned long long)m.hz);
        snprintf(sl->choice[n], sizeof sl->choice[n], "%llu Hz", (unsigned long long)m.hz);
        if (here ? !strcmp(sl->choice_raw[n], g_value[sl->setting]) : (m.flags & QUERY_DISPLAY_MODE_F_PICKED) != 0)
            sel = n;
        n++;
    }
    if (!n) return;
    for (int c = 0; c < n; c++) sl->choice_ptr[c] = sl->choice[c];
    sl->choice_count = n;
    sl->baseline = sl->staged = sel < 0 ? 0 : sel;
    sl->row.changed = 0;
    uui_dropdown_set_items(&sl->combo, sl->choice_ptr, n);
    uui_dropdown_set_selected(&sl->combo, sl->staged);
    sl->combo.disabled = n < 2;
}

struct slot *slot_find(const char *name) {
    for (int i = 0; i < g_slot_count; i++)
        if (g_slot[i].setting >= 0 && !strcmp(g_name[g_slot[i].setting], name)) return &g_slot[i];
    return 0;
}

static void draw_screen(struct ugfx_surface *s, const struct uui_custom *c) {
    struct slot *res = slot_find(SET_RESOLUTION), *sc = slot_find(SET_SCALING);
    if (!res) return;
    char *e;
    const char *v = staged_value(res);
    long mw = strtol(v, &e, 10);
    if (*e != 'x') return;
    long mh = strtol(e + 1, &e, 10);
    if (*e || mw <= 0 || mh <= 0) return;
    g_screen_ps.mode_w = (int)mw;
    g_screen_ps.mode_h = (int)mh;
    g_screen_ps.can_scale = sc && !slot_disabled(sc);
    g_screen_ps.scaling = sc ? staged_value(sc) : "full";
    struct slot *hz = slot_find(SET_REFRESH);
    g_screen_ps.hz = hz ? atoi(staged_value(hz)) : 0;
    preview_screen(s, c->x, c->y, c->w, c->h, &g_screen_ps);
    uapp_logf_layout("settings: screen %s\n", g_screen_ps.caption);
}

// APPEARANCE > TRANSPARENCY'S SAMPLE, under the switch (mockup T1), and
// under Desktop's Placement the line that says when its two cards match.
#define SET_GLASS     "desktop.transparency"
#define SET_PLACEMENT "desktop.wallpaper.mode"
static struct uui_custom g_glass;
static struct uui_label g_place_note;

static void draw_glass(struct ugfx_surface *s, const struct uui_custom *c) {
    preview_glass(s, c->x, c->y, c->w, c->h);
}

// DISPLAY > SIZE'S SAMPLE, above its slider (mockup A, 2026-12-25): a
// window at the STAGED step, as large as it would be.
static struct uui_custom g_scale_sample;
static struct uui_scalesample g_ss;
static int g_ss_opened;
static uint32_t g_ss_gen;   // the session font it was opened for

static void draw_scale(struct ugfx_surface *s, const struct uui_custom *c) {
    struct slot *sl = slot_find(UDISPLAYSIZE_SETTING), *tx = slot_find(UDISPLAYSIZE_TEXT_SETTING);
    int pct = udisplaysize_pct(sl ? staged_value(sl) : "", 0);
    int text = udisplaysize_text_pct(tx ? staged_value(tx) : "");
    if (g_ss_opened && g_ss_gen != ugfx_font_generation()) { uui_scalesample_close(&g_ss); g_ss_opened = 0; }
    if (!g_ss_opened) { uui_scalesample_open(&g_ss); g_ss_opened = 1; g_ss_gen = ugfx_font_generation(); }
    uui_scalesample_draw(s, &g_ss, c->x, c->y, c->w, c->h, pct, text);
    uapp_logf_layout("settings: scale sample %d%% text %d%%\n", pct, text);
}

static int emit_page_previews(struct uui_item *out, int n, int i) {
    const char *nm = g_slot[i].setting >= 0 ? g_name[g_slot[i].setting] : "";
    if (!strcmp(nm, SET_GLASS)) {
        g_glass = (struct uui_custom){ .w = 0, .h = ugfx_char_h() * 12, .draw = draw_glass };
        out[n++] = (struct uui_item)UUI_ITEM(custom, g_glass, "glass_sample",
                                      .flags = UUI_FILL_W);
    }
    if (!strcmp(nm, SET_PLACEMENT) && preview_placement_same()) {
        uui_label_init(&g_place_note, "This picture is the screen's shape, so both look the same.");
        uui_label_set_wrap(&g_place_note, 2);
        out[n++] = (struct uui_item)UUI_ITEM(label, g_place_note, "placement_note",
                                      .flags = UUI_FILL_W);
    }
    return n;
}

// ABOVE the row it is about, as the saver's monitor is.
static void emit_screen(struct uui_item *out, int *n, const char *setting) {
    if (!strcmp(setting, UDISPLAYSIZE_SETTING)) {
        // The height is fixed by the LARGEST step, so a drag reflows nothing.
        g_scale_sample = (struct uui_custom){ .w = 0, .h = UUI_SCALESAMPLE_TALL, .draw = draw_scale };
        out[(*n)++] = (struct uui_item)UUI_ITEM(custom, g_scale_sample, "scale_sample",
                                         .flags = UUI_FILL_W);
    }
    if (strcmp(setting, SET_RESOLUTION)) return;
    struct query_display d;
    memset(&d, 0, sizeof d);
    sys_query_record(QUERY_DISPLAY, 0, &d, sizeof d);
    g_screen_ps.panel_w = (int)d.native_width;
    g_screen_ps.panel_h = (int)d.native_height;
    g_screen = (struct uui_custom){ .w = 0, .h = ugfx_char_h() * 12, .draw = draw_screen };
    out[(*n)++] = (struct uui_item)UUI_ITEM(custom, g_screen, "screen_monitor",
                                     .flags = UUI_FILL_W);
}

void relayout_page(void) {
    int n = 0;
    focus_ring_open();          // settings.c: remember what has focus
    FOCUS_COUNT = FOCUS_LEAD;   // settings.c's search and sidebar go first

    g_page_captions = 0;
    if (!g_show_sysinfo && !g_show_startup && !g_show_adapters && !g_show_remote)
        n = clock_emit_top(PAGE, n);
    if (g_show_startup) n = startup_emit(PAGE, n, FOCUS, &FOCUS_COUNT);
    if (g_show_adapters) n = adapters_emit(PAGE, n, FOCUS, &FOCUS_COUNT);
    if (g_show_remote) n = remote_emit(PAGE, n, FOCUS, &FOCUS_COUNT);
    // SYSTEM INFORMATION: drawn rows in two sections, and two buttons (set_sysinfo.c).
    if (g_show_sysinfo) {
        static struct uui_item si_btns[2];
        static struct uui_layout si_row;
        g_si_head.h = sysinfo_head_height();
        g_si_head.w = 0;
        PAGE[n++] = (struct uui_item)UUI_ITEM(custom, g_si_head, 0,
                                       .flags = UUI_FILL_W);
        sysinfo_name_refresh();
        PAGE[n++] = (struct uui_item)UUI_ITEM(setting_row, g_si_name, 0,
                                       .flags = UUI_FILL_W);
        FOCUS[FOCUS_COUNT++] = (struct uui_focusable){ &g_si_rename, &uui_button_ops };
        g_si_sw = (struct uui_custom){ .h = sysinfo_rows_height(0), .draw = g_si_sw.draw };
        PAGE[n++] = (struct uui_item)UUI_ITEM(custom, g_si_sw, "si_software",
                                       .flags = UUI_FILL_W);
        page_join(n - 1, n, "Software");
        g_si_hw = (struct uui_custom){ .h = sysinfo_rows_height(1), .draw = g_si_hw.draw };
        PAGE[n++] = (struct uui_item)UUI_ITEM(custom, g_si_hw, "si_hardware",
                                       .flags = UUI_FILL_W);
        page_join(n - 1, n, "Hardware");
        si_btns[0] = (struct uui_item)UUI_ITEM(button, g_si_devmgr, "si_devmgr",
                                        .id = ID_SI_DEVMGR);
        si_btns[1] = (struct uui_item)UUI_ITEM(button, g_si_copy, "si_copy",
                                        .id = ID_SI_COPY);
        si_row = (struct uui_layout){ .dir = UUI_ROW, .items = si_btns, .count = 2 };
        PAGE[n++] = (struct uui_item)UUI_ITEM(layout, si_row, 0);
        FOCUS[FOCUS_COUNT++] = (struct uui_focusable){ &g_si_devmgr, &uui_button_ops };
        FOCUS[FOCUS_COUNT++] = (struct uui_focusable){ &g_si_copy, &uui_button_ops };
        g_si_debug_cb.checked = g_show_debug;
        PAGE[n++] = (struct uui_item)UUI_ITEM(setting_row, g_si_debug, 0,
                                       .flags = UUI_FILL_W);
        FOCUS[FOCUS_COUNT++] = (struct uui_focusable){ &g_si_debug_cb, &uui_checkbox_ops };
    }
    // An effect's options live in its Settings... dialog, not on the page.
    int page_slots = (g_saver_slot >= 0 && owner_uses_dialog(g_page_owner_kind))
                     ? g_saver_slot : g_slot_count;
    for (int i = 0; i < page_slots; i++) {
        struct slot *sl = &g_slot[i];
        if (slot_hidden(i) || slot_is_advanced(sl)) continue;   // advanced: below
        if (sl->setting >= 0) emit_screen(PAGE, &n, g_name[sl->setting]);
        // THE SAVER GALLERY'S MONITOR, above it: the chosen saver, big.
        if (sl->setting >= 0 && sl->kind == CTRL_GALLERY && !strcmp(g_name[sl->setting], OWNER_SAVER)) {
            g_monitor = (struct uui_custom){ .w = 0, .h = ugfx_char_h() * 11, .draw = draw_monitor, .state = sl };
            PAGE[n++] = (struct uui_item)UUI_ITEM(custom, g_monitor, "saver_monitor",
                                           .flags = UUI_FILL_W);
        }
        // A page's own card for the slot comes first, and is never in a
        // section: it ends any open one by being emitted after it.
        int kn = kbd_emit_slot(PAGE, n, i, FOCUS, &FOCUS_COUNT);
        if (kn < 0) kn = bootmode_emit_slot(PAGE, n, i, FOCUS, &FOCUS_COUNT);
        if (kn < 0) kn = users_emit_slot(PAGE, n, i, FOCUS, &FOCUS_COUNT);
        if (kn >= 0) {
            n = kn;
        } else {
            int at = n;
            n = emit_slot(PAGE, n, i, FOCUS, &FOCUS_COUNT);
            if (sl->setting >= 0)
                page_join(at, n, opt_of(sl->setting) ? owner_section() : sl->section);
        }
        n = clock_emit_after(PAGE, n, i, FOCUS, &FOCUS_COUNT);
        n = kbd_emit_after(PAGE, n, i, FOCUS, &FOCUS_COUNT);
        n = snd_emit_after(PAGE, n, i, FOCUS, &FOCUS_COUNT);
        n = mouse_emit_after(PAGE, n, i);
        n = trash_emit_after(PAGE, n, i);
        n = users_emit_after(PAGE, n, i, FOCUS, &FOCUS_COUNT);
        n = notify_emit_after(PAGE, n, i, FOCUS, &FOCUS_COUNT);
        n = theme_emit_after(PAGE, n, i, FOCUS, &FOCUS_COUNT);
        n = emit_page_previews(PAGE, n, i);
        // Test, under the saver it previews (Windows puts Preview there).
        if (g_test_has && sl->setting >= 0 && strcmp(g_name[sl->setting], OWNER_SAVER) == 0) {
            PAGE[n++] = (struct uui_item)UUI_ITEM(button, g_test_btn, 0,
                                           .id = ID_TEST);
            FOCUS[FOCUS_COUNT++] = (struct uui_focusable){ &g_test_btn, &uui_button_ops };
        }
        // Settings..., under the effect it configures -- only when there
        // is something to configure.
        if (sl->setting >= 0 && owner_uses_dialog(owner_kind(sl->setting)) &&
            g_saver.opt_count > 0) {
            PAGE[n++] = (struct uui_item)UUI_ITEM(button, g_opts_btn, 0,
                                           .id = ID_OPTS);
            FOCUS[FOCUS_COUNT++] = (struct uui_focusable){ &g_opts_btn, &uui_button_ops };
        }
    }
    n = group_sections(0, n);
    PAGE[n++] = (struct uui_item)UUI_ITEM(expander, g_advanced_exp, "advanced",
                                   .id = ID_ADVANCED, .hidden = !g_advanced_has,
                                   .flags = UUI_FILL_W);
    if (g_advanced_has)
        FOCUS[FOCUS_COUNT++] = (struct uui_focusable){ &g_advanced_exp, &uui_expander_ops };
    // Its rows, flat, in the card -- after it in the focus ring too.
    int nadv = 0;
    for (int i = 0; g_advanced_has && g_advanced_exp.open && i < page_slots; i++) {
        struct slot *sl = &g_slot[i];
        if (!slot_is_advanced(sl) || slot_hidden(i)) continue;
        nadv = emit_slot(g_adv_rows, nadv, i, FOCUS, &FOCUS_COUNT);
        sl->row.flat = 1;
    }
    uui_expander_set_body(&g_advanced_exp, g_adv_rows, nadv);
    // ROOM UNDER THE LAST CARD for the floating Apply bar, so a staged
    // change never hides the row it was made on (settings.c places it).
    g_bar_room = (struct uui_space){ .v = 400, .unit = UUI_LH, .axis = UUI_COLUMN };
    g_bar_room_at = n;
    PAGE[n++] = (struct uui_item)UUI_ITEM(space, g_bar_room, 0,
                                   .hidden = !g_bar_room_shown);
    PAGE_COUNT = n;
    PAGE_LAYOUT.count = n;
    focus_ring_close();   // settings.c: the Apply bar's buttons, then init
    uui_scrollview_content_changed(&PAGE_SCROLL);
}

// A CONTROL MOVED: stage its value, mark its card, and -- for the control
// that owns a page's options -- rebuild them. Shared with the options
// dialog: staging is the slot's, not the surface's. Returns 1 when the
// page's item list has to be rebuilt.
int control_changed(int slot_index) {
    int relayout = 0;
    struct slot *sl = &g_slot[slot_index];
    // A spinbox reports the NUMBER and a field or capture whether it
    // DIFFERS; everything else an index (see struct slot).
    switch (sl->kind) {
    case CTRL_KEYCAP:
        keys_stored_form(sl);
        sl->staged = strcmp(sl->keys_value, sl->baseline_buf) != 0;
        relayout = 1;   // its width follows the list, its height a conflict's line
        g_last_reported_count = -1;   // its parts moved: report them again
        g_prose_fitted = 0;           // a conflict's line may need the card stacked
        break;
    case CTRL_TEXT:      sl->staged = strcmp(uui_textbox_text(&sl->text), sl->baseline_buf) != 0; break;
    case CTRL_COMBO:     sl->staged = uui_dropdown_selected(&sl->combo); break;
    case CTRL_SLIDER:    sl->staged = sl->slider.selected; break;
    case CTRL_SPIN:      sl->staged = uui_spinbox_value(&sl->spin); break;
    case CTRL_SCALE:     sl->staged = (int)uui_scale_value(&sl->scale); scale_text(sl); break;
    case CTRL_SWITCH:    sl->staged = sl->sw.on ? sl->on_idx : 1 - sl->on_idx; break;
    case CTRL_SEGMENTED: sl->staged = sl->seg.selected; break;
    case CTRL_GALLERY:   sl->staged = sl->gallery.selected; break;
    case CTRL_COLOURS:   sl->staged = sl->dots.selected; break;
    default:             sl->staged = sl->radio.selected; break;
    }
    sl->row.changed = sl->setting >= 0 && sl->staged != sl->baseline;
    region_preview_refresh();   // the preview shows what Apply would give
    // LOGGED: a test asserts on facts, not pixels. The page shows it as
    // the row's dot and the Apply bar's count.
    if (sl->setting >= 0 && sl->staged >= 0)
        ulogf("settings: staged %s %s\n", g_name[sl->setting], staged_value(sl));
    if (is_resolution(sl)) rates_follow(sl);
    // A SWITCH OTHER ROWS FOLLOW (WhenUnmet=hide) changes which are shown.
    if (controls_rows(slot_index)) {
        g_prose_fitted = 0;
        relayout = 1;
    }
    // A NEW PICTURE may be the screen's shape or not: the line under
    // Placement comes or goes.
    if (sl->setting >= 0 && !strcmp(g_name[sl->setting], "desktop.wallpaper")) relayout = 1;
    // PICKING A SAVER CHANGES WHAT IS BELOW IT.
    if (sl->setting >= 0 && !opt_of(sl->setting) && owner_kind(sl->setting)) {
        rebuild_owner_options(owner_kind(sl->setting), staged_value(sl));
        g_prose_fitted = 0;   // the new cards have never been fitted
        relayout = 1;
    }
    return relayout;
}

// Re-fits the page description and every card on the page to the widths
// the last layout gave them, and relayouts if any answer changed. Safe
// as a feedback loop: the answers change HEIGHT only, and width never
// depends on height, so the second pass settles.
int refit_prose(void) {
    int changed = 0;
    int was = g_page_desc.rows;
    fit_rows(&g_page_desc, g_page_desc_text);
    if (g_page_desc.rows != was) changed = 1;
    // The page fits what the PAGE shows; option cards in the dialog are
    // fitted by the dialog, at its width.
    int page_slots = (g_saver_slot >= 0 && owner_uses_dialog(g_page_owner_kind))
                     ? g_saver_slot : g_slot_count;
    for (int i = 0; i < page_slots; i++)
        if (g_slot[i].setting >= 0 && uui_setting_row_fit(&g_slot[i].row)) changed = 1;
    if (g_show_sysinfo && uui_setting_row_fit(&g_si_debug)) changed = 1;
    if (g_show_sysinfo && uui_setting_row_fit(&g_si_name)) changed = 1;
    if (g_show_startup && startup_fit()) changed = 1;
    if (g_show_adapters && adapters_fit()) changed = 1;
    if (snd_fit()) changed = 1;
    if (mouse_fit()) changed = 1;
    if (bootmode_fit()) changed = 1;
    if (g_show_remote && remote_fit()) changed = 1;
    if (users_fit()) changed = 1;
    if (changed) relayout_page();
    return changed;
}

// --- what a test reads ----------------------------------------------------

// A slider's report is the SLIDER's rect, not its row with the readout:
// what a test drags is the track.
static const struct uui_item *slot_item(const struct slot *sl) {
    return sl->kind == CTRL_SCALE ? &sl->scale_items[0] : &sl->row.control;
}

void slot_rect(const struct slot *sl, int *x, int *y, int *w, int *h) {
    const struct uui_item *it = slot_item(sl);
    *x = *y = *w = *h = 0;
    if (it->ops && it->ops->bounds) it->ops->bounds(it->widget, x, y, w, h);
}

const char *slot_kind_name(const struct slot *sl) {
    switch (sl->kind) {
    case CTRL_COMBO:     return "combo";
    case CTRL_SLIDER:    return "slider";
    case CTRL_SPIN:      return "spin";
    case CTRL_TEXT:      return "text";
    case CTRL_KEYCAP:    return "keycap";
    case CTRL_SWITCH:    return "switch";
    case CTRL_SEGMENTED: return "segmented";
    case CTRL_GALLERY:   return "gallery";
    case CTRL_COLOURS:   return "colours";
    case CTRL_SCALE:     return "scale";
    default:             return "radio";
    }
}

// A key-capture control has no disabled state of its own.
int slot_disabled(const struct slot *sl) {
    switch (sl->kind) {
    case CTRL_COMBO:     return sl->combo.disabled;
    case CTRL_SLIDER:    return sl->slider.disabled;
    case CTRL_SPIN:      return sl->spin.disabled;
    case CTRL_TEXT:      return sl->text.disabled;
    case CTRL_KEYCAP:    return 0;
    case CTRL_SWITCH:    return sl->sw.disabled;
    case CTRL_SEGMENTED: return sl->seg.disabled;
    case CTRL_GALLERY:   return sl->gallery.disabled;
    case CTRL_COLOURS:   return sl->dots.disabled;
    case CTRL_SCALE:     return sl->scale.disabled;
    default:             return sl->radio.disabled;
    }
}
