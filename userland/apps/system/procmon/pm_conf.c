// Process Monitor's options file, ~/.config/procmon.conf: one base/uprefs.h
// table (Screenshot's arrangement, shot_conf.c), bound to procmon.ui's
// `options #options` by key.
#include <stddef.h>
#include <string.h>
#include "base/uprefs.h"
#include "ui/uui_builder.h"
#include "ui/uui_prefs.h"
#include "base/ulog.h"
#include "pm_internal.h"

#define C struct pm_conf
static const struct upref KEYS[] = {
    UPREF_INT_KEY("history_mib", C, history_mib, 8, 1024, 32),
    UPREF_TEXT_KEY("columns",    C, columns,     "", 0),
};
#undef C
static const struct uprefs PREFS = { "procmon.conf", KEYS, (int)(sizeof KEYS / sizeof KEYS[0]) };

void pm_conf_load(struct pm_conf *c) {
    memset(c, 0, sizeof *c);
    uprefs_load(&PREFS, c);
}

void pm_conf_save(const struct pm_conf *c) {
    struct pm_conf was;
    pm_conf_load(&was);
    if (uprefs_save(&PREFS, c, &was) < 0) ulog("procmon: could not save the options\n");
}

static struct uui_builder *g_ui;
static struct pm_conf g_edit;
static void (*g_on_commit)(const struct pm_conf *next);

int pm_conf_bind(void *builder) {
    static const struct uui_builder_prefs TABLES[] = { { &PREFS, 0 } };
    g_ui = builder;
    return uui_builder_options(g_ui, "options", TABLES, 1);
}

static void edit_defaults(void *edit) {
    struct pm_conf *c = edit;
    char keep[sizeof c->columns];
    memcpy(keep, c->columns, sizeof keep);   // the table's layout is not an option on the page
    uprefs_defaults(&PREFS, c);
    memcpy(c->columns, keep, sizeof keep);
}

static void on_ok(void) {
    if (g_on_commit) g_on_commit(&g_edit);
}

void pm_conf_open(struct uapp *a, const struct pm_conf *c, void (*on_commit)(const struct pm_conf *next)) {
    if (uui_prefs_is_open()) return;
    g_edit = *c;
    g_on_commit = on_commit;
    struct uui_prefs_desc d = {
        .log_prefix = "options",
        .edit = &g_edit,
        .edit_defaults = edit_defaults,
        .on_ok = on_ok,
    };
    if (!uui_builder_options_open(g_ui, "options", &d, a, 0, 0)) ulog("procmon: could not open Options\n");
}
