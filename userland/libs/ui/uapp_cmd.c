// uapp_cmd -- desc.on_command's routing: the one door every button, menu
// row, toolbar item, ≡ row and keyboard shortcut reaches an app through
// (ui/uapp.h; docs/design/app-commands-design.md). Win32's WM_COMMAND with
// an accelerator table, GTK's action state in item_flags, Qt's rule that
// a focused widget gets the key before a shortcut does.
//
// Split from uapp.c by concern: what is found in `widgets` at open, the
// accelerators bound from the rows' `accel`, and the ≡ menu. uapp.c and
// uapp_window.c call in at the five points a command can arrive.
#include "ui/uapp_internal.h"
#include "ui/uui_menubar.h"
#include "ui/uui_toolbar.h"
#include "ui/uui_onebar.h"
#include "ui/uui_recent.h"
#include "ui/uui_stdcmd.h"
#include "base/ugrow.h"
#include "base/urecent.h"   // URECENT_APP
#include "keycombo.h"
#include "keyboard.h"
#include <stdlib.h>

// --- the widget tree ---------------------------------------------------------

static void walk(struct uui_item *items, int n, void (*fn)(struct uui_item *, void *), void *ctx) {
    for (int i = 0; i < n; i++) {
        fn(&items[i], ctx);
        int k = 0;
        struct uui_item *sub = items[i].ops && items[i].ops->children
                             ? items[i].ops->children(items[i].widget, &k) : 0;
        if (sub) walk(sub, k, fn, ctx);
    }
}

static void find_toolbar(struct uui_item *it, void *ctx) {
    if (it->ops == &uui_toolbar_ops) *(int *)ctx = 1;
}

int uapp_cmd_wants_tick(const struct uapp_desc *desc) {
    int found = 0;
    if (desc->on_command) walk(desc->widgets, desc->widget_count, find_toolbar, &found);
    return found;
}

static const char *who(const struct uapp *a) {
    return a->desc->app_id ? a->desc->app_id : a->desc->title ? a->desc->title : "app";
}

// --- the accelerators ---------------------------------------------------------

// The compositor takes these before any window hears them, so a binding
// would be dead -- and File > Exit still SAYS Alt+F4, which is right.
static int compositor_owns(const struct keycombo *k) {
    return (k->mods & KEY_MOD_SUPER) ||
           ((k->mods & KEY_MOD_ALT) && (k->key == KEY_F4 || k->key == '\t'));
}

// api/keycombo.h's spelling, and the older C menus' "Ctrl-O": a '-' with
// something after it is read as the '+' it means ("Ctrl--" is Ctrl+-).
static int parse_accel(const char *text, struct keycombo *out) {
    if (keycombo_parse(text, out)) return 1;
    char buf[KEYCOMBO_TEXT_MAX];
    size_t n = strlen(text);
    if (n >= sizeof buf || !strchr(text, '-')) return 0;
    for (size_t i = 0; i <= n; i++) buf[i] = text[i] == '-' && text[i + 1] ? '+' : text[i];
    return keycombo_parse(buf, out);
}

// keycombo's names in ui/uui_keysheet.h's caps: "[Ctrl]+[Shift]+[S]".
// The key is spelled alone, so a "+" key is one cap, never a split.
static int caps_of(const struct keycombo *k, char *out, size_t cap) {
    static const struct { uint8_t bit; const char *name; } MODS[] = {
        { KEY_MOD_CTRL, "Ctrl" }, { KEY_MOD_ALT, "Alt" }, { KEY_MOD_SHIFT, "Shift" }, { KEY_MOD_SUPER, "Super" },
    };
    struct keycombo key = { k->key, 0 };
    char name[KEYCOMBO_TEXT_MAX];
    if (!keycombo_format(&key, name, sizeof name)) return 0;
    size_t n = 0;
    out[0] = '\0';
    for (unsigned i = 0; i < sizeof MODS / sizeof MODS[0]; i++)
        if (k->mods & MODS[i].bit) {
            int w = snprintf(out + n, cap - n, "[%s]+", MODS[i].name);
            if (w < 0 || (size_t)w >= cap - n) return 0;
            n += (size_t)w;
        }
    int w = snprintf(out + n, cap - n, "[%s]", name);
    return w >= 0 && (size_t)w < cap - n;
}

// A row of the shortcut list -- once per command and key, so a toolbar
// item repeating its menu row's key adds nothing.
static void list_key(struct uapp *a, const struct keycombo *k, int code, const char *label, const char *menu) {
    struct uapp_cmds *c = &a->cmds;
    char keys[sizeof c->rows[0].keys];
    if (!label || !caps_of(k, keys, sizeof keys)) return;
    for (int i = 0; i < c->nrow; i++)
        if (c->rows[i].code == code && !strcmp(c->rows[i].keys, keys)) return;
    if (!UGROW(c->rows, c->row_cap, c->nrow + 1)) return;
    struct uapp_keyrow *r = &c->rows[c->nrow++];
    r->label = label;
    r->menu = menu ? menu : "";
    r->code = code;
    memcpy(r->keys, keys, sizeof keys);
}

static void bind(struct uapp *a, const char *accel, int code, const int *branch, int nbranch,
                 const struct uui_toolbar *from, const char *label, const char *menu) {
    struct uapp_cmds *c = &a->cmds;
    struct keycombo k;
    if (!accel || !*accel) return;
    if (!parse_accel(accel, &k) || !k.key) {
        ulogf("uapp: %s: accel \"%s\" on command %d binds no key -- api/keycombo.h cannot read it\n",
              who(a), accel, code);
        return;
    }
    // LISTED AS BOUND: a compositor's key is listed (Exit's Alt+F4 is real,
    // just not ours), a key a row before it took is not -- the list must
    // never name a binding that is not there.
    if (compositor_owns(&k)) {
        list_key(a, &k, code, label, menu);
        return;
    }
    for (int i = 0; i < c->naccel; i++) {
        if (c->accels[i].combo.key != k.key || c->accels[i].combo.mods != k.mods) continue;
        if (c->accels[i].code != code)   // the first row to say it keeps it
            ulogf("uapp: %s: %s is both command %d and %d; %d keeps it\n", who(a), accel,
                  c->accels[i].code, code, c->accels[i].code);
        return;
    }
    list_key(a, &k, code, label, menu);
    if (!UGROW(c->accels, c->accel_cap, c->naccel + 1)) {
        ulogf("uapp: %s: out of memory, %s not bound\n", who(a), accel);
        return;
    }
    struct uapp_accel *ac = &c->accels[c->naccel++];
    ac->combo = k;
    ac->code = code;
    ac->nbranch = nbranch;
    for (int i = 0; i < nbranch; i++) ac->branch[i] = branch[i];
    ac->from = from;
}

// A SUBMENU's accel is its current value ("Speed  Auto"), never a key; its
// code, when it has one, is how item_flags greys the whole branch.
// `menu`: the bar's title the rows live under, for the shortcut list.
static void bind_menu(struct uapp *a, const struct uui_menu_item *items, int n, int *branch, int nbranch,
                      int depth, const char *menu) {
    for (int i = 0; i < n; i++) {
        const struct uui_menu_item *mi = &items[i];
        if (!mi->label || (mi->style & (UUI_MIS_HEADER | UUI_MIS_NOTE))) continue;
        if (!mi->sub) { bind(a, mi->accel, mi->code, branch, nbranch, 0, mi->label, menu); continue; }
        if (depth >= UUI_MENU_MAX_DEPTH) continue;   // deeper than any menu opens
        int k = nbranch;
        if (mi->code) branch[k++] = mi->code;
        bind_menu(a, mi->sub, mi->sub_count, branch, k, depth + 1, depth ? menu : mi->label);
    }
}

static void bind_toolbar(struct uapp *a, const struct uui_toolbar *t) {
    for (int i = 0; i < t->count; i++) {
        const struct uui_toolbar_item *ti = &t->items[i];
        if (ti->icon && !(ti->flags & (UUI_TB_CONTROL | UUI_TB_TEXT)))
            bind(a, ti->accel, ti->code, 0, 0, t, ti->label ? ti->label : ti->tip, "Toolbar");
    }
}

// --- open ----------------------------------------------------------------------

static void collect(struct uui_item *it, void *ctx) {
    struct uapp_cmds *c = ctx;
    if (it->ops == &uui_menubar_ops && UGROW(c->menus, c->menu_cap, c->nmenu + 1))
        c->menus[c->nmenu++] = it;
    else if (it->ops == &uui_toolbar_ops && UGROW(c->bars, c->bar_cap, c->nbar + 1))
        c->bars[c->nbar++] = it;
}

static void find_onebar(struct uui_item *it, void *ctx) {
    if (it->ops == &uui_menubar_ops && ((struct uui_menubar *)it->widget)->onebar) *(int *)ctx = 1;
}

// 1: Ctrl+M in an app WITHOUT on_command whose bar is a one bar -- its
// on_key takes it (uui_onebar_key()), so it skips the focused widget.
int uapp_cmd_onebar_first(const struct uapp *a, int key, unsigned mods) {
    const struct uapp_desc *d = a->desc;
    if (d->on_command || key != 0x0D || !(mods & KEY_MOD_CTRL)) return 0;
    int found = 0;
    walk(d->widgets, d->widget_count, find_onebar, &found);
    return found;
}

// --- Recent files ------------------------------------------------------------------

// The window whose list the menu bars' two callbacks below read: the main
// window's, as the commands are (one uapp per process).
static struct uapp *g_recent_app;

static unsigned recent_flags(int code) {
    struct uapp *a = g_recent_app;
    unsigned f;
    if (a && a->cmds.recent && uui_recent_flags(a->cmds.recent, code, &f)) return f;
    return a && a->desc->item_flags ? a->desc->item_flags(code) : 0;
}

static void recent_show(int code) {
    if (g_recent_app && g_recent_app->cmds.recent) uui_recent_about_to_show(g_recent_app->cmds.recent, code);
}

// Every `std=recent` row: a leaf as the builder made it, a submenu from here.
// The rows are the builder's heap, not the app's const table.
static int attach_recent(struct uapp *a, const struct uui_menu_item *items, int n, int depth) {
    int found = 0;
    for (int i = 0; i < n; i++) {
        const struct uui_menu_item *mi = &items[i];
        if (mi->sub && mi->code != UUI_CMD_RECENT && depth < UUI_MENU_MAX_DEPTH)
            found |= attach_recent(a, mi->sub, mi->sub_count, depth + 1);
        if (!mi->label || mi->code != UUI_CMD_RECENT) continue;
        if (!a->cmds.recent) {
            char name[URECENT_APP];
            uapp_std_name(a, name, sizeof name);
            if (!(a->cmds.recent = malloc(sizeof *a->cmds.recent))) return found;
            uui_recent_init(a->cmds.recent, name, UUI_RECENT_DEFAULT);
        }
        found |= uui_recent_attach(a->cmds.recent, (struct uui_menu_item *)mi);
    }
    return found;
}

struct uui_recent *uapp_recent(struct uapp *a) { return a ? a->cmds.recent : 0; }

static int has_menu_button(const struct uui_toolbar *t) {
    for (int i = 0; i < t->count; i++)
        if (t->items[i].code == UUI_CMD_MENU && t->items[i].icon) return 1;
    return 0;
}

void uapp_cmd_open(struct uapp *a) {
    const struct uapp_desc *d = a->desc;
    struct uapp_cmds *c = &a->cmds;
    c->nmenu = c->nbar = c->naccel = c->nrow = 0;
    c->onebar = 0;
    c->onebar_tb = 0;
    if (!d->on_command) return;
    walk(d->widgets, d->widget_count, collect, c);
    // THE ROUTER TELLS AN ID, AND 0 IS "UNNAMED", which it never tells: a
    // bar the app gave no id would take clicks and deliver nothing.
    static int next_id = 0x7FFE0000;
    int menu_button = 0;
    for (int i = 0; i < c->nmenu; i++) {
        struct uui_menubar *m = c->menus[i]->widget;
        if (!c->menus[i]->id) c->menus[i]->id = next_id++;
        if (d->item_flags) m->item_flags = d->item_flags;
        if (attach_recent(a, m->items, m->count, 0)) {
            g_recent_app = a;
            m->item_flags = recent_flags;
            m->about_to_show = recent_show;
        }
        int branch[UUI_MENU_MAX_DEPTH];
        bind_menu(a, m->items, m->count, branch, 0, 0, 0);
    }
    for (int i = 0; i < c->nbar; i++) {
        struct uui_toolbar *t = c->bars[i]->widget;
        if (!c->bars[i]->id) c->bars[i]->id = next_id++;
        if (d->item_flags) t->item_flags = d->item_flags;
        bind_toolbar(a, t);
        if (!menu_button && has_menu_button(t)) {
            menu_button = 1;
            c->onebar_tb = t;
        }
    }
    if (menu_button && c->nmenu) {
        if (d->app_id) {
            c->onebar = c->menus[0]->widget;
            uui_onebar_load(c->onebar, d->app_id);
        } else {
            ulogf("uapp: BUG: %s has a toolbar menu button and no app_id to keep the menu bar's choice in\n",
                  who(a));
        }
    }
    // The menu bar's own keys end the list (uui_menubar_key(), uui_onebar_key()).
    if (c->nmenu) {
        struct keycombo f10 = { KEY_F10, 0 }, ctrl_m = { 'M', KEY_MOD_CTRL };
        list_key(a, &f10, UUI_CMD_MENU, "Open the menu bar", "Menus");
        if (c->onebar) list_key(a, &ctrl_m, UUI_MENU_SHOW_BAR, "Show or fold the menu bar", "Menus");
    }
    uapp_cmd_bounds(a);
}

// --- delivery --------------------------------------------------------------------

// The three standard commands uapp carries out, never delivered; 0 for
// every other code, which is the app's.
static int carry_out(struct uapp *a, int code) {
    switch (code) {
    case UUI_CMD_QUIT: uapp_close_asked(a, 0); return 1;
    case UUI_CMD_ABOUT: uapp_std_about(a); return 1;
    case UUI_CMD_KEYS: uapp_std_keys(a); return 1;
    case UUI_CMD_RECENT_CLEAR: return a->cmds.recent && uui_recent_command(a->cmds.recent, code);
    default: return 0;
    }
}

void uapp_cmd_commit(struct uapp *a, int code) {
    if (a->desc->on_command) {
        if (!carry_out(a, code)) a->desc->on_command(a, code);
    } else if (a->desc->on_action) {
        a->desc->on_action(a, code);
    }
}

static void relayout(struct uapp *a) {
    if (a->desc->layout) uui_layout_run(a->desc->layout, 0, 0, a->w, a->h);
}

// `from`: the toolbar whose item it was, which the ≡ menu opens under.
static void dispatch(struct uapp *a, int code, const struct uui_toolbar *from) {
    struct uapp_cmds *c = &a->cmds;
    a->top.dirty = 1;
    if (code < 0) return;   // a menu opened, closed or moved: drawn, no command
    if (code == UUI_MENU_SHOW_BAR) {
        if (c->onebar && uui_onebar_command(c->onebar, a->desc->app_id, code)) relayout(a);
        return;
    }
    if (code == UUI_CMD_MENU) {
        if (c->onebar && from) uui_onebar_open(c->onebar, from, UUI_CMD_MENU);
        return;
    }
    if (!carry_out(a, code)) a->desc->on_command(a, code);
}

int uapp_cmd_tell(struct uapp *a, int id) {
    struct uapp_cmds *c = &a->cmds;
    if (!a->desc->on_command) return 0;
    for (int i = 0; i < c->nmenu; i++)
        if (c->menus[i]->id == id) {
            dispatch(a, uui_menubar_take_code(c->menus[i]->widget), 0);
            return 1;
        }
    for (int i = 0; i < c->nbar; i++)
        if (c->bars[i]->id == id) {
            struct uui_toolbar *t = c->bars[i]->widget;
            dispatch(a, uui_toolbar_take_code(t), t);
            return 1;
        }
    return 0;
}

// BEFORE THE FOCUSED WIDGET: an open menu takes every key (a focused field
// would otherwise move its caret on the Left meant for the next title), and
// Ctrl+M is the bar's own -- it arrives as Enter's 0x0D, which a focused
// button would take as a press.
int uapp_cmd_menu_key(struct uapp *a, int key, unsigned mods) {
    struct uapp_cmds *c = &a->cmds;
    for (int i = 0; i < c->nmenu; i++) {
        struct uui_menubar *m = c->menus[i]->widget;
        int code;
        if (uui_menubar_is_open(m) && uui_menubar_key(m, key, &code)) {
            dispatch(a, code, 0);
            return 1;
        }
    }
    // ANOTHER POPUP IS UP (a drop-down's list, a toolbar's overflow): it was
    // offered the key first and declined it, and F10 must not open a menu
    // over it.
    if (uui_router_overlay_open(&a->top.router)) return 0;
    if (c->onebar && uui_onebar_key(c->onebar, a->desc->app_id, key, mods)) {
        relayout(a);
        return 1;
    }
    // F10 WITH THE BAR FOLDED OPENS ≡, as a KDE app's does with its menu bar
    // hidden: the key the shortcut list names still opens the menus.
    if (key == KEY_F10 && !(mods & (KEY_MOD_SHIFT | KEY_MOD_CTRL | KEY_MOD_ALT)) && c->onebar &&
        c->onebar->folded && c->onebar_tb) {
        uui_onebar_open(c->onebar, c->onebar_tb, UUI_CMD_MENU);
        a->top.dirty = 1;
        return 1;
    }
    for (int i = 0; i < c->nmenu; i++) {
        int code;
        if (!c->menus[i]->hidden && uui_menubar_key(c->menus[i]->widget, key, &code)) {
            dispatch(a, code, 0);
            return 1;
        }
    }
    return 0;
}

static int greyed(const struct uapp_desc *d, int code) {
    return d->item_flags && (d->item_flags(code) & UUI_MI_DISABLED);
}

// AFTER THE FOCUSED WIDGET, which declined the key.
int uapp_cmd_key(struct uapp *a, int key, unsigned mods) {
    const struct uapp_desc *d = a->desc;
    struct uapp_cmds *c = &a->cmds;
    if (!d->on_command) return 0;
    uint8_t m = (uint8_t)(mods & (KEY_MOD_SHIFT | KEY_MOD_CTRL | KEY_MOD_ALT | KEY_MOD_SUPER));
    for (int i = 0; i < c->naccel; i++) {
        const struct uapp_accel *ac = &c->accels[i];
        if (!keycombo_matches(&ac->combo, key, m)) continue;
        // GREYED IS GREYED FROM THE KEYBOARD TOO -- the row, or a branch it
        // is in: the key is spent, nothing done.
        if (greyed(d, ac->code)) return 1;
        for (int b = 0; b < ac->nbranch; b++)
            if (greyed(d, ac->branch[b])) return 1;
        dispatch(a, ac->code, ac->from);   // the ≡'s own key opens it, too
        return 1;
    }
    return 0;
}

int uapp_cmd_tick(struct uapp *a) {
    int changed = 0;
    for (int i = 0; i < a->cmds.nbar; i++) changed |= uui_toolbar_tick(a->cmds.bars[i]->widget);
    return changed;
}

// Where an in-window popup may go: the window, as every app set by hand.
void uapp_cmd_bounds(struct uapp *a) {
    struct uapp_cmds *c = &a->cmds;
    for (int i = 0; i < c->nmenu; i++) uui_menubar_set_bounds(c->menus[i]->widget, 0, 0, a->w, a->h);
    for (int i = 0; i < c->nbar; i++) uui_toolbar_set_bounds(c->bars[i]->widget, 0, 0, a->w, a->h);
}
