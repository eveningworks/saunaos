// The home folder shown as a page: with one pane, in the grid, the File
// Manager draws /home/<you> as a title, its folders as tiles with how much
// each holds, the files opened lately, then the files kept in it as the
// ordinary grid -- the toolkit's uui_sectionpage as the listing's `head`
// (docs/decisions/gui-desktop.md has why Home is this folder and not a page
// of its own). List view, two panes, a search and View > Home folder as a
// page turned off show the plain listing.
//
// THE TILES ARE THE LISTING'S FOLDER ROWS, laid out by the page: the
// page's Folders section is `external`, so a tile is selected, marked,
// renamed, dragged, dropped on and given the menu as the row it is
// (uui_fileview.h's `head`). This file adds what a row does not have: how
// much each folder holds. The counts are a worker's, cached by each
// folder's own generation and the Show-hidden option they were counted
// under, so a tile shows its name at once and its count when it lands --
// and a visit after that, the count at once.
//
// One of the File Manager's units -- see fm_internal.h.
#include "fm_internal.h"
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <pthread.h>
#include "kpath.h"
#include "base/udirs.h"
#include "base/urecent.h"
#include "base/human.h"
#include "base/udate.h"
#include "base/ufiletype.h"
#include "base/ugrow.h"
#include "base/ulog.h"
#include "ui/uui_sectionpage.h"

#define HOME_RECENT 3      // the newest few; Recent holds the rest

enum { SEC_FOLDERS, SEC_RECENT };

// A tile's count, kept by name (sorted, for the lookup a draw makes): the
// tiles themselves are the listing's rows.
struct tile {
    char *name, *path;     // heap
    int count;             // entries in it, -1 until counted
};

struct recent_row {
    char *path, *dir;      // heap
    char where[64], when[40], size[24];
    struct ulist_entry e;  // for the thumbnail lookup
};

// THE CACHE OF COUNTS: a folder's count as of its generation, counting
// dotfiles or not. A count is good while SYS_FS_GENERATION_OF still says
// that number and Show hidden still says what it said.
struct counted { char *path; long long gen; int count, hidden; };

static struct uui_sectionpage g_page;
static struct tile *g_tiles;
static int g_ntiles, g_tiles_cap;
static struct recent_row g_rows[HOME_RECENT];
static int g_nrows;
static struct counted *g_cache;
static int g_ncache, g_cache_cap;

// One counting job out at a time (main thread's).
struct count_job {
    int n, hidden;
    char **paths;
    int *counts;
    long long *gens;
};
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct count_job *g_done;   // handed back, under g_lock
static int g_counting;             // a job is out

int home_wanted(int pane, const char *dir) {
    return g_opt.home_page && g_single && pane == g_active && g_pane[pane].mode == UUI_FILEVIEW_ICONS &&
           dir && !strcmp(dir, udir_home()) && !pane_filtering(pane);
}

static void tiles_free(void) {
    for (int i = 0; i < g_ntiles; i++) { free(g_tiles[i].name); free(g_tiles[i].path); }
    g_ntiles = 0;
}

static int tile_cmp(const void *a, const void *b) {
    return strcmp(((const struct tile *)a)->name, ((const struct tile *)b)->name);
}

static struct tile *tile_named(const char *name) {
    struct tile key = { (char *)name, 0, 0 };
    return g_ntiles ? bsearch(&key, g_tiles, (size_t)g_ntiles, sizeof *g_tiles, tile_cmp) : 0;
}

static struct counted *cached(const char *path) {
    for (int i = 0; i < g_ncache; i++)
        if (!strcmp(g_cache[i].path, path)) return &g_cache[i];
    return 0;
}

static void rows_load(void);

// --- the counting worker --------------------------------------------------------

static void *count_main(void *arg) {
    struct count_job *j = arg;
    for (int i = 0; i < j->n; i++) {
        j->gens[i] = sys_fs_generation_of(j->paths[i]);   // BEFORE the count: a change during it recounts
        struct ulist_entry *list = 0;
        int n = ulistdir(j->paths[i], &list), c = 0;
        for (int k = 0; k < n; k++) c += j->hidden || list[k].name[0] != '.';
        free(list);
        j->counts[i] = n < 0 ? 0 : c;
    }
    pthread_mutex_lock(&g_lock);
    g_done = j;
    pthread_mutex_unlock(&g_lock);
    uapp_post(g_app, POST_HOME, 0);
    return 0;
}

static void job_free(struct count_job *j) {
    if (!j) return;
    for (int i = 0; i < j->n; i++) free(j->paths[i]);
    free(j->paths);
    free(j->counts);
    free(j->gens);
    free(j);
}

// The tiles not counted yet, to the worker -- unless a job is out already;
// its answer starts the next.
static void count_start(void) {
    if (g_counting) return;
    int n = 0;
    for (int i = 0; i < g_ntiles; i++) n += g_tiles[i].count < 0;
    if (!n) return;
    struct count_job *j = calloc(1, sizeof *j);
    if (j) {
        j->paths = calloc((size_t)n, sizeof *j->paths);
        j->counts = calloc((size_t)n, sizeof *j->counts);
        j->gens = calloc((size_t)n, sizeof *j->gens);
    }
    if (!j || !j->paths || !j->counts || !j->gens) {
        ulogf("files: out of memory counting the home folder's folders\n");
        job_free(j);
        return;
    }
    j->hidden = g_opt.folder.hidden;
    for (int i = 0; i < g_ntiles; i++)
        if (g_tiles[i].count < 0 && (j->paths[j->n] = strdup(g_tiles[i].path))) j->n++;
    if (!j->n) { job_free(j); return; }   // nothing could be asked: no job, no loop
    g_counting = 1;
    if (uapp_thread_start(g_app, 0, count_main, j) != 0) {
        g_counting = 0;
        job_free(j);
    }
}

// A tile's count from the cache, when its folder has not changed since.
static void tile_from_cache(struct tile *t) {
    const struct counted *c = cached(t->path);
    t->count = c && c->hidden == g_opt.folder.hidden && c->gen == sys_fs_generation_of(t->path) ? c->count : -1;
}

int home_posted(void) {
    pthread_mutex_lock(&g_lock);
    struct count_job *j = g_done;
    g_done = 0;
    pthread_mutex_unlock(&g_lock);
    if (!j) return 0;
    g_counting = 0;
    for (int i = 0; i < j->n; i++) {
        struct counted *c = cached(j->paths[i]);
        if (!c && UGROW(g_cache, g_cache_cap, g_ncache + 1) && (g_cache[g_ncache].path = strdup(j->paths[i])))
            c = &g_cache[g_ncache++];
        if (!c) continue;
        c->gen = j->gens[i];
        c->count = j->counts[i];
        c->hidden = j->hidden;
        ulogf("files: home count %d %s\n", c->count, c->path);
    }
    // The job's own answer, cached or not (memory out): it stands even if
    // the folder moved on during it -- the tick sees the newer generation --
    // unless Show hidden changed under it, when the tiles wait for a recount.
    for (int i = 0; i < g_ntiles && j->hidden == g_opt.folder.hidden; i++)
        for (int k = 0; k < j->n; k++)
            if (!strcmp(j->paths[k], g_tiles[i].path)) g_tiles[i].count = j->counts[k];
    job_free(j);
    count_start();
    return 1;
}

// A tile's folder changed under the page (a file made in Music): counted again.
int home_tick(void) {
    int pane = g_active, again = 0;
    if (g_pane[pane].head != &g_page) return 0;
    for (int i = 0; i < g_ntiles; i++) {
        const struct counted *c = cached(g_tiles[i].path);
        if (c && g_tiles[i].count >= 0 && c->gen != sys_fs_generation_of(g_tiles[i].path)) {
            g_tiles[i].count = -1;
            again = 1;
        }
    }
    if (again) count_start();
    // A file opened elsewhere moves the recent list, not this folder.
    int had = g_nrows;
    rows_load();
    g_page.sec[SEC_RECENT].count = g_nrows;
    return again || had != g_nrows;
}

// --- recent files ----------------------------------------------------------------

// The recent list's file as last read: read again only when it moved.
static struct sys_stat g_recent_st;
static int g_recent_read;

static void rows_load(void) {
    struct sys_stat st;
    int have = sys_stat(urecent_file(), &st) == 0;
    // A rewrite renames a new file in, so its inode says so within a second too.
    if (g_recent_read && have && st.size == g_recent_st.size && st.ino == g_recent_st.ino &&
        !memcmp(&st.modified, &g_recent_st.modified, sizeof st.modified)) return;
    if (have) g_recent_st = st;
    g_recent_read = have;
    for (int i = 0; i < g_nrows; i++) { free(g_rows[i].path); free(g_rows[i].dir); }
    g_nrows = 0;
    struct urecent_item items[HOME_RECENT];
    int n = urecent_list(items, HOME_RECENT);
    time_t now = time(0);
    for (int i = 0; i < n; i++) {
        struct recent_row *r = &g_rows[g_nrows];
        memset(r, 0, sizeof *r);
        r->path = strdup(items[i].path);
        r->dir = upath_dirname(items[i].path);
        if (!r->path || !r->dir) { free(r->path); free(r->dir); continue; }
        strlcpy(r->e.name, k_path_basename(r->path), sizeof r->e.name);
        struct sys_stat st;
        if (sys_stat(r->path, &st) == 0) {
            r->e.size = (uint32_t)st.size;
            r->e.modified = st.modified;
            human_size(r->size, sizeof r->size, st.size);
        }
        strlcpy(r->where, !strcmp(r->dir, udir_home()) ? "Home" : k_path_basename(r->dir), sizeof r->where);
        udate_when(r->when, sizeof r->when, (time_t)items[i].when, now);
        g_nrows++;
    }
    urecent_list_free(items, n);
}

// --- the page's callbacks --------------------------------------------------------

static void page_text(void *ctx, int sec, int item, int field, char *out, int cap) {
    out[0] = '\0';
    if (sec == SEC_FOLDERS) {
        const struct ulist_entry *e = uui_fileview_tile_entry(&g_pane[(int)(intptr_t)ctx], item);
        if (!e) return;
        if (field == 0) { strlcpy(out, e->name, (size_t)cap); return; }
        const struct tile *t = tile_named(e->name);
        if (!t) return;
        if (t->count == 0) strlcpy(out, "Empty", (size_t)cap);
        else if (t->count > 0) snprintf(out, (size_t)cap, "%d item%s", t->count, t->count == 1 ? "" : "s");
    } else if (sec == SEC_RECENT && item < g_nrows) {
        const struct recent_row *r = &g_rows[item];
        strlcpy(out, field == 0 ? r->e.name : field == 1 ? r->where : field == 2 ? r->when : r->size,
                (size_t)cap);
    }
}

static const char *page_icon(void *ctx, int sec, int item) {
    if (sec == SEC_FOLDERS) {
        const struct ulist_entry *e = uui_fileview_tile_entry(&g_pane[(int)(intptr_t)ctx], item);
        const struct tile *t = e ? tile_named(e->name) : 0;
        int d = t ? udir_of(t->path) : -1;
        return d >= 0 ? udir_icon((enum udir)d) : "folder";
    }
    if (sec == SEC_RECENT && item < g_nrows) return ufiletype_icon(g_rows[item].e.name, 0);
    return 0;
}

static const struct uimg *page_thumb(void *ctx, int sec, int item, int px) {
    if (sec != SEC_RECENT || item >= g_nrows || !g_opt.folder.thumbs) return 0;
    return pane_thumb(ctx, g_rows[item].dir, &g_rows[item].e, px);
}

// A recent row's file (a tile opens as its row does, never through here).
static char *page_path(void *ctx, int sec, int item, int *is_dir) {
    (void)ctx;
    *is_dir = 0;
    if (sec == SEC_RECENT && item < g_nrows) return strdup(g_rows[item].path);
    return 0;
}

// The listing ended (uui_fileview's on_listed): the page goes on or off the
// pane, and its folder rows' counts come from the cache or the worker.
void home_listed(int pane) {
    struct uui_fileview *fv = &g_pane[pane];
    if (!home_wanted(pane, uui_fileview_dir(fv))) {
        if (fv->head == &g_page) fv->head = 0;
        return;
    }
    if (!g_page.text) {
        uui_sectionpage_init(&g_page);
        g_page.text = page_text;
        g_page.icon = page_icon;
        g_page.thumb = page_thumb;
        g_page.path = page_path;
        g_page.title = "Home";
        g_page.tail_caption = "Files";
        g_page.tail_empty = "No files directly in your home folder.";
    }
    int was = fv->head == &g_page;
    if (!was) uui_sectionpage_reset(&g_page);
    g_page.note = udir_home();
    g_page.nsec = 2;
    g_page.sec[SEC_FOLDERS] = (struct uui_section_def){ UUI_SECTION_TILES, "Folders", 0, 1 };
    g_page.sec[SEC_RECENT] = (struct uui_section_def){ UUI_SECTION_ROWS, "Recent files", 0, 0 };
    g_page.ctx = (void *)(intptr_t)pane;
    fv->head = &g_page;
    g_pane[!pane].head = g_pane[!pane].head == &g_page ? 0 : g_pane[!pane].head;
    int n = uui_fileview_head_layout(fv);
    tiles_free();
    if (UGROW(g_tiles, g_tiles_cap, n)) {
        for (int i = 0; i < n; i++) {
            const struct ulist_entry *e = uui_fileview_tile_entry(fv, i);
            struct tile *t = &g_tiles[g_ntiles];
            t->name = e ? strdup(e->name) : 0;
            t->path = e ? upath_join(udir_home(), e->name) : 0;
            if (!t->name || !t->path) { free(t->name); free(t->path); continue; }
            tile_from_cache(t);
            g_ntiles++;
        }
    } else {
        ulogf("files: out of memory for the home folder's %d folders\n", n);
    }
    if (g_ntiles > 1) qsort(g_tiles, (size_t)g_ntiles, sizeof *g_tiles, tile_cmp);
    rows_load();
    g_page.sec[SEC_RECENT].count = g_nrows;
    if (g_page.sel_sec >= 0 && !uui_sectionpage_has_sel(&g_page)) g_page.sel_sec = g_page.sel_item = -1;
    g_page.tail_empty_on = uui_fileview_count(fv) == n;   // folders only: no files under the page
    count_start();
}

// The page follows a change that relists nothing by itself -- the grid |
// list switch, one pane or two, a search typed or cleared.
void home_sync(void) {
    for (int p = 0; p < 2; p++) {
        int want = home_wanted(p, uui_fileview_dir(&g_pane[p]));
        if (want != (g_pane[p].head == &g_page)) reload_pane(&g_pane[p]);
    }
}

// The page for the layout log, as a test reads it: the tiles with their
// counts (-1 pending) and rects in the window, the recent rows, the selection.
void home_log(void) {
    struct uui_fileview *fv = active();
    int on = fv->head == &g_page, hx = 0, hy = 0, hw = 0, nt = on ? uui_fileview_tiles(fv, 0) : 0;
    if (on) uui_fileview_head_origin(fv, &hx, &hy, &hw);
    // The page's selection as one flat index: a tile's (its row selected), or
    // a recent row's (the page's own, with no row selected or marked).
    int tile = on ? uui_fileview_tile_of(fv, fv->table.selected) : -1;
    int sel = tile >= 0 ? tile
              : on && uui_sectionpage_has_sel(&g_page) && g_page.sel_sec != SEC_FOLDERS &&
                fv->table.selected < 0 && !fv->mark_count
                  ? uui_sectionpage_flat(&g_page, g_page.sel_sec, g_page.sel_item) : -1;
    uapp_logf_layout("files: layout home %d %d %d %d %d\n", on, nt, on ? g_nrows : 0, sel,
                     on ? uui_sectionpage_height(&g_page, hw) : 0);
    if (!on) return;
    for (int k = 0; k < 2; k++)
        for (int i = 0; i < g_page.sec[k].count; i++) {
            int x, y, w, h;
            char name[ULIST_NAME_MAX];
            if (!uui_sectionpage_item_rect(&g_page, hw, k, i, &x, &y, &w, &h)) continue;
            page_text(g_page.ctx, k, i, 0, name, sizeof name);
            const struct tile *t = k ? 0 : tile_named(name);
            uapp_logf_layout("files: layout home%s %d %d %d %d %d %d %s\n", k ? "row" : "tile", i,
                             hx + x, hy + y, w, h, t ? t->count : -1, name);
        }
}
