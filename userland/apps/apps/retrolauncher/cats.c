// cats.c -- Retro Launcher's categories as a tree of PATHS (the maintainer's picks, 2026-12-11):
// `folderN_cat=Games/Shooters` in win16.conf, a flat name a top-level category. A category exists
// while a folder is in it or below it, or as an EMPTY one made with New sub-category..., kept in the
// launcher's state (`empty=`) until something is in or under it. What is here is the model -- the
// table of categories, the closed and empty ones kept between runs, renaming a subtree, the menus
// listing them; retrolauncher.c draws the sidebar and drags rows from it. Split out of
// retrolauncher.c, which had grown past finding things in.
//
// THE TABLE IS IN ORDER OF FIRST APPEARANCE, folder order and then the empty ones, every category
// after its parent -- so a category's sub-categories come in the order the sidebar shows them, and a
// row's id (CAT_ID0 + an index here) is stable until the folders or the empty ones change.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "base/uconf.h"
#include "etc_config.h"
#include "ui/uui_menubar.h"
#include "common/w16prefs.h"
#include "apps/apps/retrolauncher/retrolauncher.h"

static char **g_cats;                        // the table: each category's full path
static int *g_parent;                        // ...its parent's index, -1 at the top
static unsigned char *g_vacant;              // ...no folder in it or under it
static int g_ncats;
static char **g_empty;                       // the empty ones kept (`empty=`)
static int g_nempty;
static char **g_closed;                      // the closed ones (`closed=`), each "S:path", S the section
static int g_nclosed;

int rcat_under(const char *path, const char *cat) {
    size_t n = strlen(cat);
    return n && !strncmp(path, cat, n) && (path[n] == 0 || path[n] == '/');
}

const char *rcat_leaf(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

size_t rcat_parent_len(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? (size_t)(s - path) : 0;
}

void rcat_norm(char *s) {
    if (!s) return;
    char *w = s;
    for (const char *r = s; *r; r++)
        if (*r != '/' || (w > s && w[-1] != '/')) *w++ = *r;
    if (w > s && w[-1] == '/') w--;
    *w = 0;
}

int rcat_count(void) { return g_ncats; }
const char *rcat_path(int i) { return i >= 0 && i < g_ncats ? g_cats[i] : ""; }
int rcat_parent(int i) { return i >= 0 && i < g_ncats ? g_parent[i] : -1; }
int rcat_vacant(int i) { return i >= 0 && i < g_ncats && g_vacant[i]; }

static int find_in(char *const *t, int n, const char *s, size_t len) {
    for (int i = 0; i < n; i++)
        if (strlen(t[i]) == len && !strncmp(t[i], s, len)) return i;
    return -1;
}

int rcat_find(const char *path, size_t len) { return find_in(g_cats, g_ncats, path, len); }

// --- the launcher's state: the closed and the empty categories, each a '|'-separated line ---------------

static void save_list(const char *key, char *const *t, int n) {
    size_t cap = 1;
    for (int i = 0; i < n; i++) cap += strlen(t[i]) + 1;
    char *v = malloc(cap);
    if (!v) return;
    v[0] = 0;
    for (int i = 0; i < n; i++) {
        if (i) strlcat(v, "|", cap);
        strlcat(v, t[i], cap);
    }
    if (v[0]) uconf_set(LAUNCHER_CONF, key, v);
    else uconf_unset(LAUNCHER_CONF, key);
    free(v);
}

static int push(char ***t, int *n, const char *s) {
    char **g = realloc(*t, sizeof **t * (size_t)(*n + 1)), *c = g ? strdup(s) : 0;
    if (g) *t = g;
    if (!c) return 0;
    (*t)[(*n)++] = c;
    return 1;
}

static void drop(char **t, int *n, int i) {
    free(t[i]);
    memmove(t + i, t + i + 1, sizeof *t * (size_t)(*n - i - 1));
    (*n)--;
}

void rcat_load(void) {
    struct etc_config_buf buf;
    if (uconf_load(LAUNCHER_CONF, &buf)) {
        char *v = uconf_buf_dup(&buf, 0, "closed");
        for (char *e = v ? strtok(v, "|") : 0; e; e = strtok(0, "|"))
            if (e[0] >= '0' && e[0] <= '3' && e[1] == ':' && e[2]) push(&g_closed, &g_nclosed, e);
        free(v);
        v = uconf_buf_dup(&buf, 0, "empty");
        for (char *e = v ? strtok(v, "|") : 0; e; e = strtok(0, "|")) {
            rcat_norm(e);
            if (e[0] && find_in(g_empty, g_nempty, e, strlen(e)) < 0) push(&g_empty, &g_nempty, e);
        }
        free(v);
    }
    etc_config_buf_free(&buf);
}

static int closed_at(int kind, const char *path) {
    for (int i = 0; i < g_nclosed; i++)
        if (g_closed[i][0] == '0' + kind && !strcmp(g_closed[i] + 2, path)) return i;
    return -1;
}

int rcat_closed(int kind, const char *path) { return closed_at(kind, path) >= 0; }

void rcat_set_closed(int kind, const char *path, int closed) {
    int at = closed_at(kind, path);
    if ((at >= 0) == !!closed) return;
    if (closed) {
        size_t n = strlen(path) + 3;
        char *e = malloc(n);
        if (!e) return;
        snprintf(e, n, "%c:%s", '0' + kind, path);
        push(&g_closed, &g_nclosed, e);
        free(e);
    } else {
        drop(g_closed, &g_nclosed, at);
    }
    save_list("closed", g_closed, g_nclosed);
}

int rcat_add_empty(const char *path) {
    if (!path[0] || rcat_find(path, strlen(path)) >= 0 || !push(&g_empty, &g_nempty, path)) return 0;
    save_list("empty", g_empty, g_nempty);
    return 1;
}

// `s` with its prefix `from` swapped for `to`, allocated; NULL when it is not at or under `from`.
static char *reprefix(const char *s, const char *from, const char *to) {
    if (!s || !rcat_under(s, from)) return 0;
    const char *rest = s + strlen(from);
    size_t cap = strlen(to) + strlen(rest) + 1;
    char *out = malloc(cap);
    if (out) snprintf(out, cap, "%s%s", to, rest);
    return out;
}

void rcat_move(struct w16_folder *f, int n, const char *from, const char *to) {
    char *was = strdup(from), *now = strdup(to);
    if (!was || !now || !was[0] || !now[0]) { free(was); free(now); return; }
    for (int i = 0; i < n; i++) {
        char *c = reprefix(f[i].cat, was, now);
        if (c) { free(f[i].cat); f[i].cat = c; }
    }
    int changed = 0;
    for (int i = 0; i < g_nempty; i++) {
        char *c = reprefix(g_empty[i], was, now);
        if (c) { free(g_empty[i]); g_empty[i] = c; changed = 1; }
    }
    if (changed) save_list("empty", g_empty, g_nempty);
    changed = 0;
    for (int i = 0; i < g_nclosed; i++) {
        char *c = reprefix(g_closed[i] + 2, was, now);
        size_t cap = c ? strlen(c) + 3 : 0;
        char *e = c ? malloc(cap) : 0;
        if (e) {
            snprintf(e, cap, "%c:%s", g_closed[i][0], c);
            free(g_closed[i]);
            g_closed[i] = e;
            changed = 1;
        }
        free(c);
    }
    if (changed) save_list("closed", g_closed, g_nclosed);
    free(was);
    free(now);
}

// --- the table ---------------------------------------------------------------------------------------------

// Every category `path` names -- each ancestor, then itself -- added to `t` where it is not yet.
static int add_path(char ***t, int *n, const char *path) {
    for (const char *p = path;; p++)
        if (*p == '/' || !*p) {
            size_t len = (size_t)(p - path);
            if (len && find_in(*t, *n, path, len) < 0) {
                char *c = malloc(len + 1), **g = c ? realloc(*t, sizeof **t * (size_t)(*n + 1)) : 0;
                if (!g) { free(c); return 0; }
                memcpy(c, path, len);
                c[len] = 0;
                *t = g;
                (*t)[(*n)++] = c;
            }
            if (!*p) return 1;
        }
}

int rcat_build(const struct w16_folder *f, int n) {
    // An empty category something is now in or under is no longer kept: it exists through that.
    int pruned = 0;
    for (int i = g_nempty - 1; i >= 0; i--) {
        int held = 0;
        for (int j = 0; j < n && !held; j++) held = f[j].cat && rcat_under(f[j].cat, g_empty[i]);
        for (int j = 0; j < g_nempty && !held; j++) held = j != i && rcat_under(g_empty[j], g_empty[i]);
        if (held) { drop(g_empty, &g_nempty, i); pruned = 1; }
    }
    if (pruned) save_list("empty", g_empty, g_nempty);
    char **t = 0;
    int k = 0, ok = 1;
    for (int i = 0; i < n && ok; i++)
        if (f[i].cat && f[i].cat[0]) ok = add_path(&t, &k, f[i].cat);
    for (int i = 0; i < g_nempty && ok; i++) ok = add_path(&t, &k, g_empty[i]);
    int same = ok && k == g_ncats;
    for (int i = 0; same && i < k; i++) same = !strcmp(t[i], g_cats[i]);
    if (!ok || same) {                       // the old table stays: a menu may be pointing into it
        for (int i = 0; i < k; i++) free(t[i]);
        free(t);
    } else {
        int *p = malloc(sizeof *p * (size_t)(k ? k : 1));
        unsigned char *v = malloc((size_t)(k ? k : 1));
        if (!p || !v) {
            for (int i = 0; i < k; i++) free(t[i]);
            free(t); free(p); free(v);
            return 0;
        }
        for (int i = 0; i < g_ncats; i++) free(g_cats[i]);
        free(g_cats); free(g_parent); free(g_vacant);
        g_cats = t; g_parent = p; g_vacant = v; g_ncats = k;
        for (int i = 0; i < k; i++) {
            size_t pl = rcat_parent_len(t[i]);
            p[i] = pl ? find_in(t, k, t[i], pl) : -1;
        }
    }
    for (int i = 0; i < g_ncats; i++) {
        g_vacant[i] = 1;
        for (int j = 0; j < n && g_vacant[i]; j++) g_vacant[i] = !(f[j].cat && rcat_under(f[j].cat, g_cats[i]));
    }
    return !same && ok;
}

// --- the categories as a menu --------------------------------------------------------------------------------
//
// KDE's Copy To / Move To shape: a category with sub-categories is a submenu, its own entry first and a line,
// then its children -- a submenu row only opens, it never commits. The menu nests UUI_MENU_MAX_DEPTH popups
// deep; where no level is left, a category's descendants are listed flat under it by their path from there.

static int has_kids(int c) {
    for (int i = c + 1; i < g_ncats; i++)
        if (g_parent[i] == c) return 1;
    return 0;
}

static int count_below(int c) {
    int k = 0;
    for (int i = c + 1; i < g_ncats; i++)
        if (g_parent[i] == c) k += 1 + count_below(i);
    return k;
}

struct mb { struct uui_menu_item *pool; int used, code0; };

// `c`'s descendants, depth first, labelled by their path below `base` (-1: the full path).
static void flat_below(struct mb *b, struct uui_menu_item *out, int *k, int c, int base) {
    size_t skip = base >= 0 ? strlen(g_cats[base]) + 1 : 0;
    for (int i = c + 1; i < g_ncats; i++)
        if (g_parent[i] == c) {
            out[(*k)++] = (struct uui_menu_item)UUI_MENU(g_cats[i] + skip, b->code0 + i, 0);
            flat_below(b, out, k, i, base);
        }
}

// The children of `p` (-1 the top) into `out` at *k, `room` more levels below this one.
static void list_into(struct mb *b, struct uui_menu_item *out, int *k, int p, int room) {
    for (int c = 0; c < g_ncats; c++) {
        if (g_parent[c] != p) continue;
        if (has_kids(c) && room > 0) {
            int size = 2 + count_below(c), sk = 0;   // more than its own level needs: never short
            struct uui_menu_item *sub = b->pool + b->used;
            b->used += size;
            sub[sk++] = (struct uui_menu_item)UUI_MENU(rcat_leaf(g_cats[c]), b->code0 + c, 0);
            sub[sk++] = (struct uui_menu_item)UUI_MENU_SEP;
            list_into(b, sub, &sk, c, room - 1);
            out[(*k)++] = (struct uui_menu_item){ rcat_leaf(g_cats[c]), 0, b->code0 + c, sub, sk, 0, 0, 0, 0, 0, 0 };
        } else {
            out[(*k)++] = (struct uui_menu_item)UUI_MENU(rcat_leaf(g_cats[c]), b->code0 + c, 0);
            flat_below(b, out, k, c, p);
        }
    }
}

void rcat_menu_build(struct rcat_menu *m, int code0, const struct uui_menu_item *head, int nhead,
                     const struct uui_menu_item *tail, int ntail) {
    free(m->pool);
    m->items = 0;
    m->count = 0;
    // Each category is at most three items (its row, and as a submenu its own entry and a line); a submenu's
    // block is sized for everything below it, at most three submenus deep: eight a category bounds the pool.
    size_t cap = (size_t)nhead + (size_t)ntail + 8 * (size_t)g_ncats + 1;
    m->pool = calloc(cap, sizeof *m->pool);
    if (!m->pool) return;
    struct mb b = { m->pool, nhead + ntail + g_ncats + 1, code0 };
    int k = 0;
    for (int i = 0; i < nhead; i++) m->pool[k++] = head[i];
    int before = k;
    list_into(&b, m->pool, &k, -1, UUI_MENU_MAX_DEPTH - 2);   // the menu's own level and this list's are two
    if (k == before && nhead && !head[nhead - 1].label) k--;   // no categories: no line under the head
    for (int i = 0; i < ntail; i++) m->pool[k++] = tail[i];
    m->items = m->pool;
    m->count = k;
}
