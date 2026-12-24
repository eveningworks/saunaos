// What is on the desktop: the Desktop folder's files, which of them are
// launchers and what those are called, where each was put, and the settings
// that say how they are shown. See desk_internal.h.
//
// THE FOLDER, EVERY LAUNCHER AND THE KEPT PLACES ARE READ BY ONE JOB off the
// loop (list_run()), and installed on it whole: into `desk_items` and the view
// together, never under a drag or a band, whose rows they would replace.
#include "desk_internal.h"
#include "base/uconf.h"
#include "base/ucomponent.h"
#include "base/ufiletype.h"
#include "base/ugrow.h"
#include "base/ulog.h"
#include "base/upath.h"
#include "base/usetting.h"
#include "base/utrash.h"
#include "caltime.h"
#include "rt/sys.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct desk_item *desk_items;
int desk_item_n;
struct desk_conf desk_conf = { .icon_px = 48, .show_icons = 1, .show_trash = 1 };

static int g_bin_full;
static struct udesklet_type *g_types;
static int g_ntypes;

int desk_items_bin_full(void) { return g_bin_full; }
const struct udesklet_type *desk_items_desklets(int *n) { *n = g_ntypes; return g_types; }

int desk_item_of(const char *name) {
    for (int i = 0; i < desk_item_n; i++)
        if (!strcmp(desk_items[i].e.name, name)) return i;
    return -1;
}
int desk_is_app(int i) { return desk_items[i].app.name != 0; }
int desk_is_bin(int i) { return desk_is_app(i) && !strcmp(desk_items[i].app.app_id, "trash"); }

const char *desk_label(int i) {
    static char shown[ULIST_NAME_MAX];
    if (desk_is_app(i)) return desk_items[i].app.name;
    ufiletype_display_name(desk_items[i].e.name, desk_items[i].e.is_dir, !desk_conf.fo.extensions, shown, sizeof shown);
    return shown;
}

char *desk_path(const char *name) {
    char *p = upath_join(DESK_DIR, name);
    if (!p) ulogf("desktop: no memory for the path of %s\n", name);
    return p;
}

void desk_items_free_list(char **list, int n) {
    for (int i = 0; list && i < n; i++) free(list[i]);
    free(list);
}

static void item_free(struct desk_item *it) {
    gui_app_entry_free(&it->app);
    uimg_free(&it->thumb);
    for (int k = 0; k < DESK_PEEKS; k++) uimg_free(&it->peek[k]);
}

// --- the listing -----------------------------------------------------------------

struct listing {
    int hidden, force;            // in
    unsigned epoch;               // in: g_epoch as it was asked
    struct desk_item *it;         // out, `n` of them
    int n, err;
    int bin_full;
    struct udesklet_type *types;
    int ntypes;
};
static struct listing *g_ready;   // read, and not in yet
static int g_asked, g_again, g_again_force;
// Moves with what a listing under way has not seen: a cell put by hand, a
// change of what is listed. An answer to an older one is asked for again.
static unsigned g_epoch;
static char *g_rename;            // a new file's name, renamed once it is here

static int is_entry(const struct ulist_entry *e) {
    size_t n = strlen(e->name);
    return !e->is_dir && n > 8 && !strcmp(e->name + n - 8, ".desktop");
}

static void listing_free(struct listing *l) {
    if (!l) return;
    for (int i = 0; l->it && i < l->n; i++) item_free(&l->it[i]);
    free(l->it);
    udesklet_types_free(l->types, l->ntypes);
    free(l);
}

// The saved cells are keyed by FILE name, so a launcher keeps its own whatever
// it is called ("file:" is how desktop.conf has always named them).
static void read_cell(const struct etc_config_buf *conf, struct desk_item *it) {
    char key[ULIST_NAME_MAX + 8], value[24];
    it->cell = (struct icon_cell){ -1, -1 };
    snprintf(key, sizeof key, "file:%s", it->e.name);
    if (conf->valid && etc_config_buf_get(conf, key, value, sizeof value)) icon_cell_parse(value, &it->cell);
}

static void list_run(void *ctx) {
    struct listing *l = ctx;
    struct ulist_entry *e = 0;
    l->bin_full = utrash_any() > 0;
    l->ntypes = udesklet_types_list(UDESKLET_DIR, &l->types);
    int n = ulistdir(DESK_DIR, &e);
    if (n < 0) { l->err = errno; return; }
    l->it = calloc(n > 0 ? (size_t)n : 1, sizeof *l->it);
    if (!l->it) { l->err = ENOMEM; free(e); return; }
    // THE GPL SWITCH (software.show_gpl): a launcher into a GPL component is not
    // listed while it is off, as the Start menu does not (base/uappreg.c).
    struct ucomponent_view view;
    memset(&view, 0, sizeof view);
    ucomponent_view_load(&view);
    struct etc_config_buf conf;
    uconf_load(DESK_CONF, &conf);
    uint64_t now = sys_ticks();
    for (int i = 0; i < n; i++) {
        struct desk_item *it = &l->it[l->n];
        if (!l->hidden && e[i].name[0] == '.') continue;
        memset(it, 0, sizeof *it);
        it->e = e[i];
        it->changed = now;
        if (is_entry(&e[i])) {
            char *path = desk_path(e[i].name);
            if (path) gui_app_read_entry(path, &it->app);
            free(path);
            if (it->app.name && ucomponent_view_hides_exec(&view, it->app.exec)) {
                gui_app_entry_free(&it->app);
                continue;
            }
        }
        read_cell(&conf, it);
        l->n++;
    }
    etc_config_buf_free(&conf);
    ucomponent_view_free(&view);
    free(e);
}

static int same_file(const struct ulist_entry *a, const struct ulist_entry *b) {
    return a->is_dir == b->is_dir && a->size == b->size && !strcmp(a->name, b->name) &&
           !memcmp(&a->modified, &b->modified, sizeof a->modified);
}

static int same_list(const struct listing *l) {
    if (l->n != desk_item_n) return 0;
    for (int i = 0; i < l->n; i++)
        if (!same_file(&l->it[i].e, &desk_items[i].e) || l->it[i].cell.col != desk_items[i].cell.col ||
            l->it[i].cell.row != desk_items[i].cell.row)
            return 0;
    return 1;
}

// The view's own copy of the names, which it frees.
static void give_view(void) {
    struct uui_fileview *fv = desk_view();
    if (!fv) return;
    struct ulist_entry *e = malloc((size_t)(desk_item_n ? desk_item_n : 1) * sizeof *e);
    if (!e) { ulogf("desktop: no memory to show %d icons\n", desk_item_n); return; }
    for (int i = 0; i < desk_item_n; i++) e[i] = desk_items[i].e;
    uui_fileview_reload_with(fv, e, desk_item_n);
    desk_redraw();
}

void desk_items_attach(void) { give_view(); desk_thumbs_refresh(); }

static void begin_pending_rename(void) {
    struct uui_fileview *fv = desk_view();
    int row = g_rename && fv ? uui_fileview_row_of(fv, g_rename) : -1, x, y, w, h;
    if (row < 0) return;
    int seen = uui_fileview_desk_box(fv, row, &x, &y, &w, &h);
    if (seen) uui_fileview_select_name(fv, g_rename);
    free(g_rename);
    g_rename = 0;
    if (!seen) return;   // the icons are off: a field nobody sees would take the keys
    uui_fileview_clear_marks(fv);
    uui_fileview_begin_rename(fv);
    desk_redraw();
}

static void install(struct listing *l) {
    int bin = l->bin_full != g_bin_full;
    g_bin_full = l->bin_full;
    udesklet_types_free(g_types, g_ntypes);
    g_types = l->types;
    g_ntypes = l->ntypes;
    l->types = 0;
    l->ntypes = 0;
    if (l->err == ENOMEM) {
        ulogf("desktop: no memory to list %s -- the icons left as they were\n", DESK_DIR);
    } else if (!same_list(l) || l->force) {   // a folder that cannot be read lists nothing
        // A FILE THAT DID NOT CHANGE KEEPS ITS PICTURE.
        for (int i = 0; i < l->n; i++) {
            int k = desk_item_of(l->it[i].e.name);
            if (k < 0 || l->force || !same_file(&l->it[i].e, &desk_items[k].e)) continue;
            struct desk_item *to = &l->it[i], *from = &desk_items[k];
            to->thumb = from->thumb;
            memcpy(to->peek, from->peek, sizeof to->peek);
            to->asked = from->asked;
            to->changed = from->changed;
            memset(&from->thumb, 0, sizeof from->thumb);
            memset(from->peek, 0, sizeof from->peek);
        }
        struct desk_item *was = desk_items;
        int nwas = desk_item_n;
        desk_items = l->it;
        desk_item_n = l->n;
        l->it = 0;
        l->n = 0;
        give_view();
        for (int i = 0; i < nwas; i++) item_free(&was[i]);
        free(was);
        desk_thumbs_refresh();
    } else if (bin) {
        for (int i = 0; i < desk_item_n; i++) if (desk_is_bin(i)) desk_redraw_item(i);
    }
    listing_free(l);
    begin_pending_rename();
}

void desk_items_settle(void) {
    struct uui_fileview *fv = desk_view();
    // FROM THE PRESS ON, not from the drag it may become: the view holds the
    // pressed ROW, which would be another file's in a new list.
    if (!g_ready || (fv && (desk_held() || uui_fileview_band_active(fv) || uapp_window_drag_active(desk_window())))) return;
    struct listing *l = g_ready;
    g_ready = 0;
    if (l->epoch != g_epoch) {
        int force = l->force;
        listing_free(l);
        desk_items_ask(force);
        return;
    }
    install(l);
    if (g_again) desk_items_ask(g_again_force);
}

static void list_done(void *ctx) {
    g_asked = 0;
    g_ready = ctx;
    desk_items_settle();
}

static struct listing *listing_new(int force) {
    struct listing *l = calloc(1, sizeof *l);
    if (!l) { ulogf("desktop: no memory to list %s\n", DESK_DIR); return 0; }
    l->hidden = desk_conf.fo.hidden;
    l->force = force;
    l->epoch = g_epoch;
    return l;
}

void desk_items_ask(int force) {
    if (g_asked || g_ready) { g_again = 1; g_again_force |= force; return; }
    struct listing *l = listing_new(force | g_again_force);
    g_again = g_again_force = 0;
    if (!l) return;
    g_asked = 1;
    desk_work(list_run, list_done, l);
}

void desk_items_start(void) {
    desk_items_conf();
    struct listing *l = listing_new(1);
    if (!l) return;
    list_run(l);
    install(l);
}

void desk_items_rename_when_listed(const char *name) {
    free(g_rename);
    g_rename = strdup(name);
}

// --- where each was put ------------------------------------------------------------

struct cell_write { char *name; struct icon_cell c; };
struct cell_batch { struct cell_write *w; int n; };
static struct cell_write *g_moved;
static int g_nmoved, g_moved_cap;

static void cells_run(void *ctx) {
    struct cell_batch *b = ctx;
    for (int i = 0; i < b->n; i++) {
        char key[ULIST_NAME_MAX + 8], value[24];
        snprintf(key, sizeof key, "file:%s", b->w[i].name);
        icon_cell_format(value, sizeof value, b->w[i].c);
        if (!uconf_set(DESK_CONF, key, value)) ulogf("desktop: could not keep the place of %s\n", b->w[i].name);
    }
}
static void cells_done(void *ctx) {
    struct cell_batch *b = ctx;
    for (int i = 0; i < b->n; i++) free(b->w[i].name);
    free(b->w);
    free(b);
}

void desk_items_cell(const char *name, struct icon_cell c) {
    int i = desk_item_of(name);
    if (i < 0) return;
    desk_items[i].cell = c;
    g_epoch++;
    if (!UGROW(g_moved, g_moved_cap, g_nmoved + 1) || !(g_moved[g_nmoved].name = strdup(name))) {
        ulogf("desktop: no memory to keep the place of %s\n", name);
        return;
    }
    g_moved[g_nmoved++].c = c;
}

void desk_items_write_cells(void) {
    if (!g_nmoved) return;
    struct cell_batch *b = malloc(sizeof *b);
    if (!b) return;   // with the next ones
    *b = (struct cell_batch){ g_moved, g_nmoved };
    g_moved = 0;
    g_nmoved = g_moved_cap = 0;
    desk_work(cells_run, cells_done, b);
}

// --- the settings --------------------------------------------------------------------

static int on(const char *name, int none) {
    char v[SETTING_ABI_VALUE_MAX];
    return usetting_get(name, v, sizeof v) && v[0] ? strcmp(v, "off") != 0 : none;
}

static void bin_entry_run(void *ctx) {
    static const char text[] = "Name=Recycle Bin\nExec=/bin/wm/apps/files\nIcon=trash-empty\nAppId=trash\n";
    char *path = desk_path("trash.desktop");
    (void)ctx;
    int fd = path ? sys_open(path, SYS_O_WRITE | SYS_O_CREAT | SYS_O_TRUNC) : -1;
    if (fd < 0 || sys_write(fd, text, sizeof text - 1) != (int64_t)sizeof text - 1)
        ulogf("desktop: cannot write trash.desktop\n");
    if (fd >= 0) sys_close(fd);
    free(path);
}

void desk_items_conf(void) {
    static int loaded;
    struct desk_conf was = desk_conf, now = desk_conf;
    char v[SETTING_ABI_VALUE_MAX];
    if (!usetting_get("desktop.icon_size", v, sizeof v) || !v[0]) strlcpy(v, "medium", sizeof v);
    snprintf(now.size_word, sizeof now.size_word, "%s", v);
    now.icon_px = ugfx_px(!strcmp(v, "small") ? 32 : !strcmp(v, "large") ? 64 : 48);
    if (!usetting_get("desktop.sort_by", v, sizeof v)) v[0] = 0;
    now.sort_by = !strcmp(v, "type") ? DESK_SORT_TYPE : !strcmp(v, "size") ? DESK_SORT_SIZE
                : !strcmp(v, "date") ? DESK_SORT_DATE : DESK_SORT_NAME;
    now.auto_arrange = on("desktop.auto_arrange", 0);
    now.show_icons = on("desktop.show_icons", 1);
    now.show_trash = on("desktop.show_trash", 1);
    now.show_gpl = ucomponent_show_gpl();
    ufolderopts_load(&now.fo);
    desk_bin_conf();
    desk_conf = now;

    struct uui_fileview *fv = desk_view();
    if (fv) {
        fv->icon_px = now.icon_px;
        fv->single_click = now.fo.single_click;
        fv->hide_ext = !now.fo.extensions;
        fv->dim_dotfiles = 1;
        fv->desk->auto_arrange = now.auto_arrange;
    }
    if (!loaded) { loaded = 1; return; }
    if (now.fo.hidden != was.fo.hidden || now.show_gpl != was.show_gpl) { g_epoch++; desk_items_ask(0); }
    if (now.icon_px != was.icon_px || now.fo.thumbs != was.fo.thumbs || now.fo.thumb_max_mb != was.fo.thumb_max_mb)
        desk_thumbs_reset();
    // TURNING THE BIN ON brings its entry back if it was deleted, as Windows'
    // "Desktop icons" box does. On the switch alone: one deleted with it on
    // stays deleted.
    if (now.show_trash && !was.show_trash) {
        int have = 0;
        for (int i = 0; i < desk_item_n; i++) have |= desk_is_bin(i);
        if (!have) { desk_work(bin_entry_run, 0, 0); desk_items_ask(0); }
    }
    if (!fv || !memcmp(&was, &now, sizeof was)) return;
    if (now.sort_by != was.sort_by) uui_fileview_desk_resort(fv);   // from anywhere, a new order is a sort
    else uui_fileview_desk_relay(fv);
    desk_items_write_cells();
    desk_redraw();
}

static void sort_run(void *key) { usetting_set("desktop.sort_by", key); }

void desk_items_sort(const char *key) {
    static const char *const WORD[] = { "name", "type", "size", "date" };
    // A new key sorts when the setting comes back changed.
    if (key && strcmp(key, WORD[desk_conf.sort_by]) != 0) { desk_work(sort_run, 0, (void *)key); return; }
    if (!desk_view()) return;
    uui_fileview_desk_resort(desk_view());
    desk_items_write_cells();
    desk_redraw();
}
