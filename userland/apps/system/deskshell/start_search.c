// See start_search.h.
#include "start_search.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "start_menu.h"   // start_actions[], start_menu_refresh()
#include "deskshell_internal.h"
#include "base/uappreg.h"
#include "base/uchange.h"
#include "win_proto.h"
#include "base/uexpr.h"
#include "base/usetting_index.h"
#include "media/uclip.h"

#define SETTINGS_SHOWN 5   // the Settings section's rows before "Show all N in System Settings"

static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

// Case-insensitive substring, which is what every launcher's search
// does. Deliberately not fuzzy: a match a user cannot explain is worse
// than one they have to spell.
static int holds(const char *name, const char *q) {
    for (const char *s = name; *s; s++) {
        const char *a = s, *b = q;
        while (*a && *b && lower(*a) == lower(*b)) { a++; b++; }
        if (!*b) return 1;
    }
    return 0;
}

// An exact name beats a name that starts with the query, which beats
// one that merely holds it -- so "ter" offers Terminal before Crash
// Test, which is what a person typing three letters means.
int start_search_score(const char *name, const char *q) {
    if (!name || !q || !*q) return 0;
    const char *a = name, *b = q;
    while (*a && *b && lower(*a) == lower(*b)) { a++; b++; }
    if (!*b) return *a ? 1 : 0;
    return holds(name, q) ? 2 : START_SEARCH_NONE;
}

// --- the settings index, loaded on the worker --------------------------

static struct usetting_index g_ix;      // the frame thread's
static uint32_t g_ix_gen;               // moves each time one is installed
static uint32_t g_ix_at = (uint32_t)-1; // uchange_settings() it was read at
static int g_ix_loading;

struct ix_job { struct usetting_index ix; uint32_t at; int rc; };

static int ix_run(void *ctx) {
    struct ix_job *j = ctx;
    return j->rc = usetting_index_load(&j->ix);
}

static void ix_done(struct uapp *a, int rc, int err, void *ctx) {
    struct ix_job *j = ctx;
    (void)a; (void)rc; (void)err;
    g_ix_loading = 0;
    usetting_index_free(&g_ix);
    g_ix = j->ix;
    g_ix_gen++;
    // A FAILED READ IS KEPT FOR WHAT IT HOLDS AND READ AGAIN at the next
    // open, rather than standing for that generation for good.
    if (j->rc < 0) fprintf(stderr, "deskshell: the settings index loaded %d entries, then failed\n", j->ix.count);
    g_ix_at = j->rc < 0 ? (uint32_t)-1 : j->at;
    free(j);
    start_menu_refresh();
}

// Keyed on uchange_settings(), which a VALUE change moves too: the
// re-read is the worker's, and the old index answers until it is in.
void start_search_warm(void) {
    uint32_t at = uchange_settings();
    if (g_ix_loading || at == g_ix_at) return;
    struct ix_job *j = calloc(1, sizeof *j);
    if (!j) return;
    j->at = at;
    g_ix_loading = 1;
    if (uapp_run_then(shell_app(), ix_run, j, ix_done)) {
        g_ix_loading = 0;
        free(j);
    }
}

// --- the results -------------------------------------------------------

static struct ss_item *g_res;
static int g_n, g_cap;
static char *g_key_q;                    // the key the results were built for
static int g_key_act = -1;
static uint32_t g_key_apps = (uint32_t)-1, g_key_ix = (uint32_t)-1;
static char g_answer[32];
static char g_sum_label[40];
static char g_more[48];                  // the MORE row's text: a count, no query

// Scratch for the matches before they are grouped, grown like the results.
struct scored { struct ss_item it; int tier; };
static struct scored *g_apps, *g_sets;
static int g_apps_cap, g_sets_cap;

static int grow(void **arr, int *cap, int need, size_t each) {
    if (need <= *cap) return 1;
    int n = *cap ? *cap : 16;
    while (n < need) n *= 2;
    void *g = realloc(*arr, each * (size_t)n);
    if (!g) return 0;
    *arr = g;
    *cap = n;
    return 1;
}

static void push(int kind, struct gui_app *app, int index, const char *label) {
    if (!grow((void **)&g_res, &g_cap, g_n + 1, sizeof *g_res)) return;
    g_res[g_n++] = (struct ss_item){ kind, app, index, label };
}

// 0 when memory ran out, the results then empty.
static int build(const char *q, int act_lo) {
    g_n = 0;
    g_answer[0] = '\0';
    double v;
    if (uexpr_eval(q, &v)) {
        uexpr_format(v, g_answer, sizeof g_answer);
        snprintf(g_sum_label, sizeof g_sum_label, "= %s", g_answer);
    }

    // Apps then the footer's actions, tier by tier: ties keep the list's
    // own order, which is alphabetical within a folder.
    int apps = gui_app_visible_count(GUI_SHOW_STARTMENU);
    int na = 0;
    if (!grow((void **)&g_apps, &g_apps_cap, apps + start_action_count, sizeof *g_apps)) return 0;
    for (int tier = 0; tier < START_SEARCH_NONE; tier++) {
        for (int i = 0; i < apps; i++) {
            struct gui_app *a = gui_app_visible_at(GUI_SHOW_STARTMENU, i);
            if (start_search_score(a->name, q) == tier)
                g_apps[na++] = (struct scored){ { SS_APP, a, -1, a->name }, tier };
        }
        for (int i = act_lo; i < start_action_count; i++)
            if (start_search_score(start_actions[i].label, q) == tier)
                g_apps[na++] = (struct scored){ { SS_ACTION, 0, i, start_actions[i].label }, tier };
    }
    int ns = 0;
    if (!grow((void **)&g_sets, &g_sets_cap, g_ix.count, sizeof *g_sets)) return 0;
    for (int tier = 0; tier < USETTING_NO_MATCH; tier++)
        for (int i = 0; i < g_ix.count; i++)
            if (usetting_index_score(&g_ix.e[i], q) == tier)
                g_sets[ns++] = (struct scored){ { SS_SETTING, 0, i, g_ix.e[i].label }, tier };
    if (!g_answer[0] && !na && !ns) return 1;

    // THE BEST MATCH: the answer to a sum; else an app that starts with
    // the query, or a setting that does when no app does; else whichever
    // merely holds it, apps first.
    int app_best = na && (g_apps[0].tier <= 1 || !ns || g_sets[0].tier > 1);
    push(SS_HEADER, 0, -1, "Best match");
    int a0 = 0, s0 = 0;
    if (g_answer[0]) push(SS_SUM, 0, -1, g_sum_label);
    else if (app_best) push(g_apps[a0].it.kind, g_apps[a0].it.app, g_apps[a0].it.index,
                            g_apps[a0].it.label), a0++;
    else push(SS_SETTING, 0, g_sets[s0].it.index, g_sets[s0].it.label), s0++;

    if (a0 < na) {
        push(SS_HEADER, 0, -1, "Apps");
        for (int i = a0; i < na; i++)
            push(g_apps[i].it.kind, g_apps[i].it.app, g_apps[i].it.index, g_apps[i].it.label);
    }
    if (s0 < ns) {
        push(SS_HEADER, 0, -1, "Settings");
        int shown = 0;
        for (int i = s0; i < ns && shown < SETTINGS_SHOWN; i++, shown++)
            push(SS_SETTING, 0, g_sets[i].it.index, g_sets[i].it.label);
        if (ns - s0 > shown) {
            // Short enough for the Compact list's narrow column.
            snprintf(g_more, sizeof g_more, "Show all %d in System Settings", ns);
            push(SS_MORE, 0, -1, g_more);
        }
    }
    return 1;
}

void start_search_update(const char *q, int act_lo) {
    uint32_t apps = gui_apps_generation();
    if (g_key_q && !strcmp(g_key_q, q) && g_key_act == act_lo && g_key_apps == apps &&
        g_key_ix == g_ix_gen)
        return;
    char *k = strdup(q);
    if (!k) { g_n = 0; return; }
    free(g_key_q);
    g_key_q = k;
    g_key_act = act_lo;
    g_key_apps = apps;
    g_key_ix = g_ix_gen;
    if (!build(q, act_lo)) {   // not kept: the next call tries again
        g_n = 0;
        free(g_key_q);
        g_key_q = 0;
    }
}

int start_search_count(void) { return g_n; }

const struct ss_item *start_search_at(int n) {
    return n >= 0 && n < g_n ? &g_res[n] : 0;
}

const char *start_search_answer(void) { return g_answer; }

static const struct usetting_index_entry *entry_of(const struct ss_item *it) {
    return it && it->kind == SS_SETTING && it->index >= 0 && it->index < g_ix.count
               ? &g_ix.e[it->index] : 0;
}

const char *start_search_crumb(const struct ss_item *it) {
    static char *buf;
    static size_t cap;
    const struct usetting_index_entry *e = entry_of(it);
    if (!e) return "";
    const char *sep = e->kind == USETTING_INDEX_PAGE ? " \xc2\xb7 " : " \xe2\x80\xba ";
    const char *tail = e->kind == USETTING_INDEX_PAGE ? e->description : e->page;
    size_t need = strlen(e->category) + strlen(sep) + strlen(tail) + 1;
    if (need > cap) {
        char *b = realloc(buf, need);
        if (!b) return e->category;
        buf = b;
        cap = need;
    }
    if (tail[0]) snprintf(buf, cap, "%s%s%s", e->category, sep, tail);
    else snprintf(buf, cap, "%s", e->category);
    return buf;
}

// "cat-" and the category's first word, lowercased: Display is
// cat-display, Time & Locale cat-time -- the folders' own icons.
const char *start_search_icon(const struct ss_item *it) {
    const struct usetting_index_entry *e = entry_of(it);
    return e ? start_search_category_icon(e->category) : "settings";
}

const struct usetting_index *start_search_settings(void) { return &g_ix; }
uint32_t start_search_settings_gen(void) { return g_ix_gen; }

const char *start_search_category_icon(const char *category) {
    static char name[40];
    int n = snprintf(name, sizeof name, "cat-");
    for (const char *c = category; *c && n < (int)sizeof name - 1; c++) {
        char l = lower(*c);
        if (l < 'a' || l > 'z') break;
        name[n++] = l;
    }
    name[n] = '\0';
    return name;
}

int start_search_open(const struct ss_item *it, const char *query) {
    if (!it) return 0;
    if (it->kind == SS_SUM) {
        // 0 is "nothing happened" (uclip.h): the menu then stays up.
        return g_answer[0] && uclip_set_text(g_answer, (int)strlen(g_answer)) > 0;
    }
    if (it->kind == SS_MORE) {
        uapp_shell_settings(WIN_SHELL_FIND, query);
        return 1;
    }
    const struct usetting_index_entry *e = entry_of(it);
    if (!e) return 0;
    uapp_shell_settings(WIN_SHELL_SETTING, e->name);
    return 1;
}
