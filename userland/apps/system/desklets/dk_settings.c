// A desklet's settings dialog -- see desklets_internal.h.
//
// BUILT FROM THE MANIFEST'S [Setting ...] ROWS in the shared Options look
// (ui/uui_prefs.h), KDE's Configure... built from an applet's schema: the
// Look first (Default follows the desktop's), then the plugin's own. The
// plugin writes no UI. Every row is a BOUND int -- a switch's 0/1, a
// choice's index -- in one array the window edits; OK turns them back
// into words and saves.
#include "desklets_internal.h"
#include "ui/uapp.h"
#include "ui/uui_prefs.h"
#include "ui/uui_sidebar.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const LOOK_LABELS[] = { "Default", "Glass", "Wallpaper", "Light" };
static const char *const LOOK_WORDS[] = { "default", "glass", "wallpaper", "light" };
#define LOOKS ((int)(sizeof LOOK_WORDS / sizeof LOOK_WORDS[0]))

static struct dk *g_k;           // whose dialog is up, or NULL
static int *g_vals;              // [0] the look, then one per setting
static const char ***g_labels;   // each choice's labels, for its segments
static int g_nlabels;
static char g_title[96];
static struct uui_sidebar_row g_page;

static int choice_index(const struct udesklet_setting *s, const char *v) {
    for (int i = 0; i < s->n_choices; i++)
        if (v && !strcmp(s->choices[i].value, v)) return i;
    return 0;
}

static int value_index(const struct udesklet_setting *s, const char *v) {
    if (s->type == UDESKLET_SET_SWITCH) return v && !strcmp(v, "on");
    return choice_index(s, v);
}

static const char *saved(const struct dk *k, const struct udesklet_setting *s) {
    char name[96];
    snprintf(name, sizeof name, "set.%s", s->key);
    const char *v = dk_get(k, name);
    return v ? v : s->def;
}

static void put_defaults(void *edit) {
    int *v = edit;
    v[0] = 0;
    for (int i = 0; g_k && i < g_k->type->n_settings; i++)
        v[1 + i] = value_index(&g_k->type->settings[i], g_k->type->settings[i].def);
}

// Each Requires= row greyed or not, by what the rows say now.
static void apply_requires(void) {
    const struct udesklet_type *t = g_k ? g_k->type : 0;
    for (int i = 0; t && i < t->n_settings; i++) {
        if (!t->settings[i].req_key) continue;
        const struct udesklet_setting *on = udesklet_setting_find(t, t->settings[i].req_key);
        if (!on) continue;
        int j = (int)(on - t->settings);
        int now = uui_prefs_current((size_t)(1 + j) * sizeof *g_vals, g_vals[1 + j]);
        uui_prefs_enable((size_t)(1 + i) * sizeof *g_vals, now == value_index(on, t->settings[i].req_value));
    }
}

static void on_widget(int id, int reason) {
    (void)id; (void)reason;
    apply_requires();
}

static void free_tables(void) {
    for (int i = 0; g_labels && i < g_nlabels; i++) free(g_labels[i]);
    free(g_labels);
    free(g_vals);
    g_labels = 0;
    g_vals = 0;
    g_nlabels = 0;
}

static void on_ok(void) {
    struct dk *k = g_k;
    if (!k) return;
    int was_look = dk_look(k);
    dk_set(k, "look", LOOK_WORDS[g_vals[0] >= 0 && g_vals[0] < LOOKS ? g_vals[0] : 0]);
    for (int i = 0; i < k->type->n_settings; i++) {
        const struct udesklet_setting *s = &k->type->settings[i];
        char name[96];
        snprintf(name, sizeof name, "set.%s", s->key);
        if (s->type == UDESKLET_SET_SWITCH) dk_set(k, name, g_vals[1 + i] ? "on" : "off");
        else if (g_vals[1 + i] >= 0 && g_vals[1 + i] < s->n_choices)
            dk_set(k, name, s->choices[g_vals[1 + i]].value);
    }
    dk_save();
    dk_apply_look(k);
    if (k->plugin->setting_changed) k->plugin->setting_changed(&k->d, 0);
    if (dk_look(k) != was_look) dk_place(k);   // the blur follows the look
    dk_redraw(k);
    g_k = 0;
}

// THE WINDOW GOES BEFORE on_ok RUNS (uui_prefs.c's keep()), so the tables
// outlive it: freed by the next open, and g_k forgotten with its desklet.
static void on_close(void) {}

void dk_settings_open(struct dk *k) {
    if (uui_prefs_is_open()) return;   // one Options window a process (uui_prefs.h)
    free_tables();   // a Cancel's, left for this
    g_k = k;
    const struct udesklet_type *t = k->type;
    g_vals = calloc((size_t)t->n_settings + 1, sizeof *g_vals);
    g_labels = calloc((size_t)t->n_settings + 1, sizeof *g_labels);
    if (!g_vals || !g_labels) { free_tables(); g_k = 0; return; }
    g_nlabels = t->n_settings;
    const char *own = dk_get(k, "look");
    for (int i = 0; i < LOOKS; i++)
        if (own && !strcmp(own, LOOK_WORDS[i])) g_vals[0] = i;
    for (int i = 0; i < t->n_settings; i++) g_vals[1 + i] = value_index(&t->settings[i], saved(k, &t->settings[i]));

    snprintf(g_title, sizeof g_title, "%s settings", t->name);
    g_page = (struct uui_sidebar_row){ .label = t->name, .kind = UUI_SIDEBAR_ITEM, .id = 0 };
    static const char *note[1];
    note[0] = t->comment;
    uui_prefs_begin(&(struct uui_prefs_desc){
        .title = g_title,
        .pages = &g_page,
        .page_count = 1,
        .w = ugfx_char_advance('n') * 64,
        .h = ugfx_char_h() * 30,
        .log_prefix = "desklet-settings",
        .on_ok = on_ok,
        .on_defaults = apply_requires,
        .on_widget = on_widget,
        .notes = note,
        .edit = g_vals,
        .edit_defaults = put_defaults,
        .on_close = on_close,
    });
    uui_prefs_section(0, "Look");
    int r = uui_prefs_choice(0, "Look", LOOK_LABELS, 0, LOOKS, 0, "look");
    if (r >= 0) uui_prefs_describe(r, "Default follows Settings > Desktop");
    if (t->n_settings) uui_prefs_section(0, t->name);
    for (int i = 0; i < t->n_settings; i++) {
        const struct udesklet_setting *s = &t->settings[i];
        size_t field = (size_t)(1 + i) * sizeof *g_vals;
        if (s->type == UDESKLET_SET_SWITCH) {
            uui_prefs_check(0, 0, s->label, field, s->key);
            continue;
        }
        g_labels[i] = calloc((size_t)s->n_choices, sizeof *g_labels[i]);
        if (!g_labels[i]) continue;
        for (int c = 0; c < s->n_choices; c++) g_labels[i][c] = s->choices[c].label;
        uui_prefs_choice(0, s->label, g_labels[i], 0, s->n_choices, field, s->key);
    }
    if (!uui_prefs_open(g_app)) g_k = 0;
    else apply_requires();
}

void dk_settings_forget(struct dk *k) {
    if (g_k != k) return;
    uui_prefs_close();
    g_k = 0;
}
