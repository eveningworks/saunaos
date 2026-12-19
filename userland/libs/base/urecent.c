// Recent files -- see urecent.h.
#include "base/urecent.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include "rt/sys.h"
#include "kpath.h"
#include "base/uappentry.h"

#include "base/udatadir.h"

// The list and its two companions, named once a process: the person's
// state folder (users stage D1c), root's /var/lib.
static char *g_file, *g_tmp, *g_lockf, *g_dir;
static int names(void) {
    if (g_lockf) return 1;
    char *f = udatadir_state_prepare("recent", "/var/lib/recent"), *t = 0, *l = 0;
    if (!f || asprintf(&t, "%s.new", f) < 0 || asprintf(&l, "%s.lock", f) < 0) {
        free(f);
        free(t);
        return 0;
    }
    g_file = f;
    g_tmp = t;
    if ((g_dir = strdup(f))) *strrchr(g_dir, '/') = '\0';
    g_lockf = l;   // last: names() is done once this is set
    return 1;
}
#define URECENT_FILE g_file
#define TMP_FILE  g_tmp
#define LOCK_FILE g_lockf

// EVERY READ AND EVERY REWRITE HOLDS A LOCK FILE: the double click that
// spawns Notepad records the file, and Notepad records it again as it
// opens, so two writers race on every open -- and a rename does not
// replace a file here, so between the old list's unlink and the new
// one's rename a reader sees no list and writes back only its own line.
// A holder takes milliseconds; one that died holding it is waited out
// for a second and then broken.
static void lock(void) {
    if (!names()) return;
    for (int i = 0; i < 100; i++) {
        int fd = open(LOCK_FILE, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (fd >= 0) { close(fd); return; }
        if (errno != EEXIST) return;   // cannot lock at all: go on unlocked
        sys_sleep_ms(10);
    }
    // Stale: its holder died. Take it over.
}

static void unlock(void) { if (names()) unlink(LOCK_FILE); }

// Every line, oldest first, missing files included. Heap: a full list is
// ~30 KB, and every caller is some app's ring-3 frame.
void urecent_list_free(struct urecent_item *items, int n) {
    for (int i = 0; i < n; i++) { free(items[i].path); items[i].path = 0; }
}

// The last `cap` lines -- the file keeps URECENT_MAX, a hand-edited one
// may hold more, and the newest are at the end.
static int read_all(struct urecent_item *out, int cap) {
    if (!names()) return 0;
    FILE *f = fopen(URECENT_FILE, "r");
    if (!f) return 0;
    int n = 0;
    char *line = 0;
    size_t lcap = 0;
    while (getline(&line, &lcap, f) > 0) {
        size_t l = strlen(line);
        while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
        char *sp = strchr(line, ' '), *tab = sp ? strchr(sp, '\t') : 0;
        if (!sp || !tab || tab[1] != '/') continue;   // not a line this file holds
        *sp = *tab = '\0';
        char *path = strdup(tab + 1);
        if (!path) continue;
        if (n == cap) {   // the oldest goes
            free(out[0].path);
            memmove(out, out + 1, (size_t)(cap - 1) * sizeof *out);
            n--;
        }
        struct urecent_item *it = &out[n++];
        char *end;
        it->when = strtoll(line, &end, 10);
        it->pinned = *end == 'p' ? strtoll(end + 1, 0, 10) : 0;
        strlcpy(it->app, sp + 1, sizeof it->app);
        it->path = path;
    }
    free(line);
    fclose(f);
    return n;
}

static int write_all(const struct urecent_item *in, int n) {
    if (!names()) return -ENOMEM;
    FILE *f = fopen(TMP_FILE, "w");
    if (!f) return -errno;
    for (int i = 0; i < n; i++) {
        if (in[i].pinned) fprintf(f, "%lldp%lld %s\t%s\n", in[i].when, in[i].pinned, in[i].app, in[i].path);
        else fprintf(f, "%lld %s\t%s\n", in[i].when, in[i].app, in[i].path);
    }
    if (fclose(f) != 0) { unlink(TMP_FILE); return -EIO; }
    // A rename does not replace a file here, so the old list goes first:
    // a crash between the two leaves the new one under TMP_FILE.
    unlink(URECENT_FILE);
    return sys_rename(TMP_FILE, URECENT_FILE) == 0 ? 0 : -EIO;
}

// Forget the HISTORY of every line `match` picks: a pinned line keeps
// its pin with no history (its epoch 0), any other goes. Keeps the order;
// the new count, and *changed whether anything was touched.
static int forget_where(struct urecent_item *all, int n, int (*match)(const struct urecent_item *, const void *),
                        const void *arg, int *changed) {
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (match(&all[i], arg)) {
            if (!all[i].pinned) { free(all[i].path); *changed = 1; continue; }
            if (all[i].when) { all[i].when = 0; *changed = 1; }
        }
        if (k != i) all[k] = all[i];
        k++;
    }
    return k;
}
static int is_path(const struct urecent_item *it, const void *path) { return !strcmp(it->path, path); }
static int is_app(const struct urecent_item *it, const void *app) { return !strcmp(it->app, app); }
static int any_line(const struct urecent_item *it, const void *arg) { (void)it; (void)arg; return 1; }

// Room for one more line: past URECENT_MAX the oldest UNPINNED line goes
// (the oldest line at all once every one is pinned). The new count.
static int make_room(struct urecent_item *all, int n) {
    while (n >= URECENT_MAX) {
        int i = 0;
        while (i < n && all[i].pinned) i++;
        if (i == n) i = 0;
        free(all[i].path);
        memmove(&all[i], &all[i + 1], (size_t)(n - i - 1) * sizeof *all);
        n--;
    }
    return n;
}

// A PINNED FILE DELETED SINCE is unpinned (a line with no history goes):
// its row is never listed, so nothing else could unpin it, and a pin is
// never aged out. One whose FOLDER is gone too keeps its pin -- an
// unplugged disk comes back, as a missing file's history does. The new
// count.
static int prune_pins(struct urecent_item *all, int n) {
    int k = 0;
    for (int i = 0; i < n; i++) {
        struct sys_stat st;
        if (all[i].pinned && sys_stat(all[i].path, &st) != 0) {
            char *dir = strdup(all[i].path);
            char *slash = dir ? strrchr(dir, '/') : 0;
            if (slash) *(slash == dir ? slash + 1 : slash) = '\0';
            if (slash && sys_stat(dir, &st) == 0) all[i].pinned = 0;
            free(dir);
            if (!all[i].pinned && !all[i].when) { free(all[i].path); continue; }
        }
        if (k != i) all[k] = all[i];
        k++;
    }
    return k;
}

// The app's name is one field of a tab-separated line.
static void set_app(struct urecent_item *it, const char *app) {
    int k = 0;
    for (const char *s = app && app[0] ? app : "?"; *s && k < URECENT_APP - 1; s++)
        it->app[k++] = (*s == '\t' || *s == '\n') ? ' ' : *s;
    it->app[k] = '\0';
}

int urecent_add(const char *path, const char *app) {
    if (!path || path[0] != '/' || strchr(path, '\n')) return -EINVAL;
    struct urecent_item *all = malloc((URECENT_MAX + 1) * sizeof *all);
    char *copy = strdup(path);
    if (!all || !copy) { free(all); free(copy); return -ENOMEM; }
    struct urecent_item it = { .when = (long long)time(0), .path = copy };
    set_app(&it, app);
    lock();
    int n = read_all(all, URECENT_MAX), k = 0;
    // The file's history moves to this app: its own pinned line comes
    // along (to the end, pin kept), another app's keeps only its pin.
    for (int i = 0; i < n; i++) {
        if (!strcmp(all[i].path, path)) {
            if (all[i].pinned && !strcmp(all[i].app, it.app)) { it.pinned = all[i].pinned; free(all[i].path); continue; }
            if (!all[i].pinned) { free(all[i].path); continue; }
            all[i].when = 0;
        }
        all[k++] = all[i];
    }
    n = make_room(all, prune_pins(all, k));
    all[n++] = it;
    int e = write_all(all, n);
    unlock();
    urecent_list_free(all, n);
    free(all);
    return e;
}

int urecent_pin(const char *path, const char *app, int on) {
    if (!path || path[0] != '/' || strchr(path, '\n')) return -EINVAL;
    struct urecent_item *all = malloc((URECENT_MAX + 1) * sizeof *all);
    if (!all) return -ENOMEM;
    struct urecent_item it = { 0 };
    set_app(&it, app);
    lock();
    int n = prune_pins(all, read_all(all, URECENT_MAX)), at = -1, e = 0;
    for (int i = 0; i < n && at < 0; i++)
        if (!strcmp(all[i].path, path) && !strcmp(all[i].app, it.app)) at = i;
    if (on && at >= 0) {
        if (!all[at].pinned) all[at].pinned = (long long)time(0);
    } else if (on) {   // a pin with no history in this app
        it.pinned = (long long)time(0);
        if ((it.path = strdup(path))) {
            n = make_room(all, n);
            all[n++] = it;
        } else {
            e = -ENOMEM;
        }
    } else if (at >= 0 && all[at].pinned) {
        all[at].pinned = 0;
        if (!all[at].when) {
            free(all[at].path);
            memmove(&all[at], &all[at + 1], (size_t)(n - at - 1) * sizeof *all);
            n--;
        }
    } else {
        e = -ENOENT;
    }
    if (!e) e = write_all(all, n);
    unlock();
    urecent_list_free(all, n);
    free(all);
    return e;
}

// Newest first, missing files left out; `app` NULL for every app's.
static int list_of(const char *app, struct urecent_item *out, int cap) {
    struct urecent_item *all = malloc(URECENT_MAX * sizeof *all);
    if (!all) return 0;
    lock();
    int n = read_all(all, URECENT_MAX), k = 0;
    unlock();
    for (int i = n - 1; i >= 0; i--) {
        struct sys_stat st;
        if (k < cap && all[i].when && (!app || !strcmp(all[i].app, app)) && sys_stat(all[i].path, &st) == 0) {
            out[k++] = all[i];
            all[i].path = 0;
        } else {
            free(all[i].path);
        }
    }
    free(all);
    return k;
}

int urecent_pinned_of(const char *app, struct urecent_item *out, int cap) {
    struct urecent_item *all = malloc(URECENT_MAX * sizeof *all);
    if (!all) return 0;
    lock();
    int n = read_all(all, URECENT_MAX), k = 0;
    unlock();
    for (int i = 0; i < n; i++) {
        struct sys_stat st;
        if (k < cap && all[i].pinned && (!app || !strcmp(all[i].app, app)) && sys_stat(all[i].path, &st) == 0) {
            // In pin order: an insertion, the file order breaking a tie.
            int j = k++;
            while (j > 0 && out[j - 1].pinned > all[i].pinned) { out[j] = out[j - 1]; j--; }
            out[j] = all[i];
            all[i].path = 0;
        } else {
            free(all[i].path);
        }
    }
    free(all);
    return k;
}

int urecent_list(struct urecent_item *out, int cap) { return list_of(0, out, cap); }
int urecent_list_of(const char *app, struct urecent_item *out, int cap) { return app ? list_of(app, out, cap) : 0; }

int urecent_any(void) {
    struct urecent_item one;
    int n = urecent_list(&one, 1);
    urecent_list_free(&one, n);
    return n > 0;
}

// Forget the history `match` picks (see PINNED in urecent.h).
static int forget(int (*match)(const struct urecent_item *, const void *), const void *arg, int missing) {
    struct urecent_item *all = malloc(URECENT_MAX * sizeof *all);
    if (!all) return -ENOMEM;
    lock();
    int changed = 0, n = forget_where(all, read_all(all, URECENT_MAX), match, arg, &changed);
    int e = changed ? write_all(all, n) : missing;
    unlock();
    urecent_list_free(all, n);
    free(all);
    return e;
}

int urecent_forget(const char *path) { return path ? forget(is_path, path, -ENOENT) : -EINVAL; }
int urecent_forget_app(const char *app) { return app ? forget(is_app, app, 0) : -EINVAL; }
int urecent_clear(void) { return forget(any_line, 0, 0); }

void urecent_app_of_exec(const char *exec, char *out, int cap) {
    struct uappentry e;
    if (uappentry_find_exec(exec, &e)) { strlcpy(out, e.name, (size_t)cap); uappentry_free(&e); }
    else strlcpy(out, k_path_basename(exec), (size_t)cap);
}

const char *urecent_dir(void) { return names() && g_dir ? g_dir : "/var/lib"; }
const char *urecent_file(void) { return names() ? g_file : "/var/lib/recent"; }
