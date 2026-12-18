// The app's half of the folded menu bar. See ui/uui_onebar.h.
#include "ui/uui_onebar.h"
#include "base/uconf.h"
#include "keyboard.h" // KEY_MOD_CTRL
#include <stdio.h>
#include <string.h>

static void conf_name(const char *app, char *out, size_t cap) {
    snprintf(out, cap, "%s.conf", app);
}

void uui_onebar_load(struct uui_menubar *m, const char *app) {
    char name[96], v[16];
    conf_name(app, name, sizeof name);
    int shown = uconf_get(name, "menubar", v, sizeof v) && !strcmp(v, "on");
    uui_menubar_set_folded(m, !shown);
    m->onebar = 1;
}

static void flip(struct uui_menubar *m, const char *app) {
    char name[96];
    uui_menubar_set_folded(m, !m->folded);
    conf_name(app, name, sizeof name);
    (void)uconf_set(name, "menubar", m->folded ? "off" : "on");
}

int uui_onebar_command(struct uui_menubar *m, const char *app, int code) {
    if (code != UUI_MENU_SHOW_BAR) return 0;
    flip(m, app);
    return 1;
}

// Ctrl+M arrives as 0x0D, Enter's code, told apart only by the modifier --
// so Ctrl+Enter is the same key, and an app that wants it cannot have both.
int uui_onebar_key(struct uui_menubar *m, const char *app, int key, unsigned mods) {
    if (key != 0x0D || !(mods & KEY_MOD_CTRL)) return 0;
    flip(m, app);
    return 1;
}

void uui_onebar_open(struct uui_menubar *m, const struct uui_toolbar *t, int code) {
    for (int i = 0; i < t->count; i++) {
        int x, y, w, h;
        if (t->items[i].code != code || !t->items[i].icon) continue;
        if (uui_toolbar_item_rect(t, i, &x, &y, &w, &h)) uui_menubar_open_folded(m, x, y, w, h);
        return;
    }
}
