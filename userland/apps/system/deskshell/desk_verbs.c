// What the desktop does to files: open, copy, cut, paste, delete, new, rename,
// a drop, and Undo. See desk_internal.h.
//
// THE SHELL DOES NO LONG FILE WORK ITSELF: a copy is `/bin/cp -r`, a move
// `/bin/mv`, a delete `/bin/trash put` (Shift+Delete `/bin/rm -r`). Making an
// empty item and renaming one are single calls, on the worker.
//
// AN APPLICATION IS THE COMPOSITOR'S TO START, asked for by its hash, as Start
// and the taskbar's pins do.
#include "desk.h"
#include "desk_internal.h"
#include "base/uargbatch.h"
#include "base/uconf.h"
#include "base/udclick.h"
#include "base/ulog.h"
#include "base/ugrow.h"
#include "base/uopen.h"
#include "base/upath.h"
#include "media/uclip.h"
#include "ui/unotify.h"
#include "ui/uui_msgbox.h"
#include "keyboard.h"
#include "kpath.h"
#include "rt/sys.h"
#include "win_proto.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- starting programs ---------------------------------------------------------
//
// OFF THE LOOP, each on a thread of its own: a spawn reads the program's file.

struct start { char **argv; char *open; int pid; };

static int start_run(void *arg) {
    struct start *s = arg;
    s->pid = s->open ? uopen_spawn(s->open) : sys_spawn_argv(s->argv[0], s->argv);
    return 0;
}
static void start_done(struct uapp *a, int rc, int err, void *arg) {
    (void)rc; (void)err;
    struct start *s = arg;
    if (s->pid > 0) uapp_track_child(a, s->pid);
    else ulogf("desktop: could not start %s (%d)\n", s->open ? s->open : s->argv[0], s->pid);
    for (int i = 0; s->argv && s->argv[i]; i++) free(s->argv[i]);
    free(s->argv);
    free(s->open);
    free(s);
}
static void start(struct start *s) {
    if (uapp_run_then(shell_app(), start_run, s, start_done) == 0) return;
    start_run(s);
    start_done(shell_app(), 0, 0, s);
}

void desk_spawn(char *const *argv) {
    int n = 0;
    while (argv[n]) n++;
    struct start *s = calloc(1, sizeof *s);
    if (s) s->argv = calloc((size_t)n + 1, sizeof *s->argv);
    int ok = s && s->argv;
    for (int i = 0; ok && i < n; i++) ok = (s->argv[i] = strdup(argv[i])) != 0;
    if (ok) { start(s); return; }
    ulogf("desktop: no memory to start %s\n", argv[0]);
    for (int i = 0; s && s->argv && i < n; i++) free(s->argv[i]);
    if (s) free(s->argv);
    free(s);
}

void desk_open_file(const char *path) {
    struct start *s = calloc(1, sizeof *s);
    if (s && (s->open = strdup(path))) { start(s); return; }
    free(s);
    ulogf("desktop: no memory to open %s\n", path);
}

static void spawn_line(const char *exec, const char *file) {
    char *words, **argv = uopen_exec_argv(exec, file, &words);
    if (!argv) { ulogf("desktop: could not run %s\n", exec); return; }
    desk_spawn(argv);
    free(argv);
    free(words);
}

static void batch_run(char *const *argv, void *ctx) { (void)ctx; desk_spawn(argv); }

// `prog opt path...`, in as many runs as a spawn's argument block needs.
static void spawn_paths(const char *prog, const char *opt, char **paths, int n) {
    char *const head[] = { (char *)prog, (char *)opt };
    if (n > 0 && uargbatch(head, 2, paths, n, batch_run, 0) < 0)
        ulogf("desktop: %s: %s\n", prog, errno == ENAMETOOLONG ? "skipped a path too long to pass"
              : errno == E2BIG ? "the environment leaves no room for any path" : "no memory to run it");
}

// --- open ------------------------------------------------------------------------

static const struct gui_app *app_of(int i) { return gui_app_by_hash(gui_app_hash(desk_items[i].app.app_id)); }

void desk_launch(const char *app_id) { uapp_shell_win_ask(WIN_SHELL_WIN_LAUNCH, gui_app_hash(app_id), 0, 0, 0, 0, 0); }

void desk_open_path(const char *path) {
    int i = desk_item_of(k_path_basename(path));
    if (i < 0) return;
    // Where one click opens, the second of a double opens nothing more.
    static char last[ULIST_NAME_MAX];
    static uint64_t at;
    uint64_t now = sys_ticks();
    int again = desk_conf.fo.single_click && !strcmp(last, desk_items[i].e.name) && now - at <= udclick_ticks();
    snprintf(last, sizeof last, "%s", desk_items[i].e.name);
    at = now;
    if (again) return;
    if (desk_is_bin(i)) {
        char *const argv[] = { "/bin/wm/apps/files", "trash:/", "trash:/", 0 };
        desk_spawn(argv);
    } else if (desk_is_app(i)) {
        // A launcher can outlive its application's entry: its own Exec= then.
        if (app_of(i)) desk_launch(desk_items[i].app.app_id);
        else spawn_line(desk_items[i].app.exec, 0);
    } else if (desk_items[i].e.is_dir) {
        char *const argv[] = { "/bin/wm/apps/files", (char *)path, (char *)path, 0 };
        desk_spawn(argv);
    } else {
        desk_open_file(path);
    }
}

// --- what is selected: the marked set, else the one ----------------------------------

int desk_selected_count(void) {
    const struct uui_fileview *fv = desk_view();
    if (!fv) return 0;
    int n = uui_fileview_mark_count(fv);
    return n ? n : fv->table.selected >= 0;
}

// Heap paths, desk_items_free_list()'s; NULL and *n 0 for none.
static char **selection(int *n) {
    const struct uui_fileview *fv = desk_view();
    int want = desk_selected_count(), marks = fv ? uui_fileview_mark_count(fv) : 0;
    char **p = want ? malloc((size_t)want * sizeof *p) : 0;
    *n = 0;
    if (want && !p) ulogf("desktop: no memory for %d selected path(s)\n", want);
    for (int i = 0; p && i < want; i++) {
        p[*n] = marks ? uui_fileview_marked_path(fv, i) : uui_fileview_selected_path(fv);
        if (p[*n]) ++*n;
    }
    return p;
}

// --- Undo: the last operation alone -----------------------------------------------------
//
// Explorer's single Undo over file operations. Taking one back RUNS PROGRAMS, as
// doing it did, and the way back from a thing that MADE something is the Recycle
// Bin, never a delete.

enum { NONE, MOVE, COPY, TRASH, RENAME, CREATE };
static struct {
    int kind, n;
    char **from, **to;           // "" where there is none
    int cap_from, cap_to;
    char label[96];              // "Moved 3 items to Box"
    unsigned seq;
} g_undo;
static uint32_t g_card;          // the notification that offers it...
static unsigned g_card_seq;      // ...and what it offered

const char *desk_undo_label(void) { return g_undo.kind == NONE ? 0 : g_undo.label; }

static void undo_begin(int kind) {
    for (int i = 0; i < g_undo.n; i++) { free(g_undo.from[i]); free(g_undo.to[i]); }
    g_undo.n = 0;
    g_undo.kind = kind;
}

static void undo_add(const char *from, const char *to) {
    char *f = strdup(from ? from : ""), *t = strdup(to ? to : "");
    if (f && t && UGROW(g_undo.from, g_undo.cap_from, g_undo.n + 1) && UGROW(g_undo.to, g_undo.cap_to, g_undo.n + 1)) {
        g_undo.from[g_undo.n] = f;
        g_undo.to[g_undo.n++] = t;
        return;
    }
    free(f);
    free(t);
    ulogf("desktop: no memory to keep an undo step\n");
}

static void undo_add_into(const char *src, const char *dir) {
    char *to = upath_join(dir, k_path_basename(src));
    if (to) undo_add(src, to);
    free(to);
}

static void undo(void) {
    if (g_undo.kind == NONE) return;
    if (g_undo.kind == MOVE || g_undo.kind == RENAME) {
        for (int i = 0; i < g_undo.n; i++) {
            char *const mv[] = { "/bin/mv", g_undo.to[i], g_undo.from[i], 0 };
            desk_spawn(mv);
        }
    } else {
        // `trash restore` names a thing by where it was: the latest delete of it.
        int back = g_undo.kind == TRASH;
        spawn_paths("/bin/trash", back ? "restore" : "put", back ? g_undo.from : g_undo.to, g_undo.n);
    }
    ulogf("desktop: undid \"%s\"\n", g_undo.label);
    g_undo.kind = NONE;
}

static void card_seen_run(void *ctx) { (void)ctx; uconf_set(DESK_CONF, "UndoCardShown", "1"); }

// Kept, and said; `card` also offers it on a card -- for what a person may not
// have meant (a drop, a delete), not for a name they just typed.
static void undo_commit(const char *verb, const char *where, int card) {
    if (!g_undo.n) { g_undo.kind = NONE; return; }
    char what[64];
    if (g_undo.n == 1) snprintf(what, sizeof what, "%s", k_path_basename(g_undo.kind == CREATE ? g_undo.to[0] : g_undo.from[0]));
    else snprintf(what, sizeof what, "%d items", g_undo.n);
    snprintf(g_undo.label, sizeof g_undo.label, "%s %s%s%s", verb, what, where ? " to " : "", where ? where : "");
    g_undo.seq++;
    ulogf("desktop: can undo \"%s\"\n", g_undo.label);
    // ONCE, EVER: on every move it was noise within a minute. It teaches that
    // Undo exists; Ctrl+Z and the menu carry it after that.
    char seen[8];
    static int shown;
    if (!card || shown || (uconf_get(DESK_CONF, "UndoCardShown", seen, sizeof seen) && seen[0] == '1')) return;
    shown = 1;
    desk_work(card_seen_run, 0, 0);
    g_card_seq = g_undo.seq;
    g_card = unotify_send(&(struct unotify){
        .app = "Desktop", .icon = "tb-undo", .title = g_undo.label,
        .body = "Ctrl+Z or the desktop menu's Undo takes it back", .actions = { "Undo" },
        .urgency = WIN_NOTIFY_URGENCY_NORMAL, .transient = 1 });
}

// The card's button takes back what the card SAID, or nothing.
int desk_notified(uint32_t id, int action) {
    if (!g_card || id != g_card) return 0;
    if (action == 0 && g_undo.kind != NONE && g_undo.seq == g_card_seq) undo();
    g_card = 0;
    return 1;
}

// --- the clipboard, and files arriving ----------------------------------------------------

int desk_can_paste(void) {
    static struct uclip c;
    uclip_load(&c);
    int can = uclip_op(&c) != UCLIP_NONE && uclip_kind(&c) == UCLIP_KIND_FILES;
    uclip_free(&c);
    return can;
}

// The whole selection or none of it.
static void clip_put(int op) {
    static struct uclip c;
    int n, ok = 1;
    char **p = selection(&n);
    if (n) {
        uclip_begin(&c, op);
        for (int i = 0; i < n && ok; i++) ok = uclip_add(&c, p[i]);
        if (n != desk_selected_count() || !ok || !uclip_commit(&c)) {
            ulogf("desktop: clipboard refused %d item(s)\n", n);
            unotify_send(&(struct unotify){
                .app = "Desktop", .icon = "tb-copy", .title = op == UCLIP_CUT ? "Nothing was cut" : "Nothing was copied",
                .body = "The clipboard could not take the selected items.", .urgency = WIN_NOTIFY_URGENCY_NORMAL });
        }
    }
    desk_items_free_list(p, n);
}

static int in_dir(const char *path, const char *dir) {
    size_t n = strlen(dir);
    return !strncmp(path, dir, n) && path[n] == '/' && !strchr(path + n + 1, '/');
}

// Into a folder: not one already there, nor a folder into itself.
static void bring(const struct uclip *c, const char *dir, const char *said, int copy) {
    size_t dl = strlen(dir);
    undo_begin(copy ? COPY : MOVE);
    for (int i = 0; i < uclip_count(c); i++) {
        const char *src = uclip_path(c, i);
        if (!src) break;
        size_t sl = strlen(src);
        if (in_dir(src, dir) || !strcmp(src, dir) || (dl > sl && !strncmp(dir, src, sl) && dir[sl] == '/')) continue;
        char *const mv[] = { "/bin/mv", (char *)src, (char *)dir, 0 };
        char *const cp[] = { "/bin/cp", "-r", (char *)src, (char *)dir, 0 };
        desk_spawn(copy ? cp : mv);
        undo_add_into(src, dir);
    }
    undo_commit(copy ? "Copied" : "Moved", said, 1);
}

static void paste(void) {
    static struct uclip c;
    uclip_load(&c);
    int op = uclip_op(&c), files = op != UCLIP_NONE && uclip_kind(&c) == UCLIP_KIND_FILES;
    if (files) bring(&c, DESK_DIR, "the desktop", op != UCLIP_CUT);
    uclip_free(&c);
    if (files && op == UCLIP_CUT) (void)uclip_clear();   // a cut is spent by its paste
}

// --- a drop --------------------------------------------------------------------------------

static const char *ext_of(const char *path) {
    const char *base = k_path_basename(path), *dot = strrchr(base, '.');
    return dot && dot != base ? dot : 0;
}

// The first dragged file's extension, read from the slot once a drag: this is
// asked on every motion.
static const char *dragged_ext(void) {
    static char ext[32];
    static unsigned seen;
    static int have;
    unsigned serial = uclip_peek_drag_serial();
    if (have && serial == seen) return ext;
    static struct uclip c;
    uclip_drag_load(&c);
    const char *first = uclip_count(&c) > 0 ? uclip_path(&c, 0) : 0, *e = first ? ext_of(first) : 0;
    snprintf(ext, sizeof ext, "%s", e ? e : "");
    uclip_free(&c);
    seen = serial;
    have = 1;
    return ext;
}

int desk_takes(void *ctx, int row, const struct uui_drag *d, char *says, int cap) {
    (void)ctx; (void)d;
    if (row < 0 || row >= desk_item_n || !desk_is_app(row)) return 0;
    const char *name = desk_items[row].app.name;
    if (desk_is_bin(row)) { snprintf(says, (size_t)cap, "Move to %s", name); return 1; }
    const char *ext = dragged_ext();
    const struct gui_app *a = app_of(row);
    if (a && a->handles && ext[0] && uopen_ext_matches(a->handles, ext)) {
        snprintf(says, (size_t)cap, "Open with %s", name);
        return 1;
    }
    if (ext[0]) snprintf(says, (size_t)cap, "%s can't open %s files", name, ext);
    else snprintf(says, (size_t)cap, "%s can't open this", name);
    return -1;
}

static void recycle(char **paths, int n) {
    undo_begin(TRASH);
    for (int i = 0; i < n; i++) undo_add(paths[i], 0);
    spawn_paths("/bin/trash", "put", paths, n);
    undo_commit("Moved", "the Recycle Bin", 1);
}

static void recycle_dragged(const struct uclip *c) {
    int n = uclip_count(c), got = 0;
    char **p = n > 0 ? malloc((size_t)n * sizeof *p) : 0;
    for (int i = 0; p && i < n; i++) if (uclip_path(c, i) && (p[got] = strdup(uclip_path(c, i)))) got++;
    if (p) recycle(p, got);
    desk_items_free_list(p, got);
}

#define OPEN_AT_ONCE 8   // a drop of forty pictures is not forty windows
static void open_with(const struct gui_app *a, const struct uclip *c) {
    int opened = 0;
    for (int i = 0; a && i < uclip_count(c) && opened < OPEN_AT_ONCE; i++) {
        const char *path = uclip_path(c, i), *ext = path ? ext_of(path) : 0;
        if (!ext || !uopen_ext_matches(a->handles, ext)) continue;
        spawn_line(a->exec_path, path);
        opened++;
    }
}

void desk_dropped(const char *target, int copy) {
    static struct uclip c;
    uclip_drag_load(&c);
    if (uclip_count(&c) > 0 && uclip_kind(&c) == UCLIP_KIND_FILES) {
        int i = !strcmp(target, DESK_DIR) ? -1 : desk_item_of(k_path_basename(target));
        if (!strcmp(target, DESK_DIR)) bring(&c, DESK_DIR, "the desktop", copy);
        else if (i >= 0 && desk_is_bin(i)) recycle_dragged(&c);
        else if (i >= 0 && desk_is_app(i)) open_with(app_of(i), &c);
        else if (i >= 0 && desk_items[i].e.is_dir) bring(&c, target, desk_label(i), copy);
    }
    uclip_free(&c);
}

// --- delete ----------------------------------------------------------------------------------

struct asked { char **paths; int n, forever, empty; };   // as they were when it was asked
static char g_question[ULIST_NAME_MAX + 64];
static const char *g_title = "";
const char *desk_asking_title(void) { return g_title; }

const char *desk_asking(void) { return uui_msgbox_is_open() && g_question[0] ? g_question : 0; }

static void delete_now(struct asked *q) {
    if (q->empty) {
        char *const argv[] = { "/bin/trash", "empty", 0 };
        desk_spawn(argv);
    } else if (q->forever) {
        spawn_paths("/bin/rm", "-r", q->paths, q->n);   // nothing to take back
    } else {
        recycle(q->paths, q->n);
    }
}

static void asked_free(struct asked *q) { desk_items_free_list(q->paths, q->n); free(q); }

static void answered(void *ctx, int code) {
    struct asked *q = ctx;
    g_question[0] = 0;
    if (code == 1) delete_now(q);
    asked_free(q);
}

static void ask(struct asked *q, const char *title, const char *yes) {
    g_title = title;
    const struct uui_msgbox_button b[] = {
        { yes, 1, UUI_MSGBOX_RETURN }, { "Cancel", 0, UUI_MSGBOX_ESCAPE },
    };
    struct uui_msgbox m = { .title = title, .message = g_question, .buttons = b, .count = 2,
                            .kind = q->forever || q->empty ? UUI_MSGBOX_WARNING : UUI_MSGBOX_INFO };
    if (!uui_msgbox_open(shell_app(), &m, answered, q)) asked_free(q);   // one is up already
}

static void delete_selected(int forever) {
    struct asked *q = calloc(1, sizeof *q);
    if (!q) return;
    q->forever = forever;
    q->paths = selection(&q->n);
    if (!q->n) { asked_free(q); return; }
    // Folder Options' "Ask before moving to the Recycle Bin". One for good
    // always asks: Undo cannot take it back.
    if (!forever && !desk_conf.fo.confirm_delete) { delete_now(q); asked_free(q); return; }
    if (uui_msgbox_is_open()) { asked_free(q); return; }
    char what[ULIST_NAME_MAX + 16];
    int i = q->n == 1 ? desk_item_of(k_path_basename(q->paths[0])) : -1;
    if (i >= 0) snprintf(what, sizeof what, "%s", desk_label(i));
    else snprintf(what, sizeof what, "%d items", q->n);
    snprintf(g_question, sizeof g_question, forever ? "Permanently delete %s?" : "Move %s to the Recycle Bin?", what);
    ask(q, forever ? "Delete" : "Move to the Recycle Bin", forever ? "Delete" : "Move");
}

static void empty_bin(void) {
    struct asked *q = uui_msgbox_is_open() ? 0 : calloc(1, sizeof *q);
    if (!q) return;
    q->empty = 1;
    snprintf(g_question, sizeof g_question, "Permanently delete everything in the Recycle Bin?");
    ask(q, "Empty Recycle Bin", "Empty");
}

// --- a new item --------------------------------------------------------------------------------

struct make { int folder, ok; char *path; };

// "New folder", "New folder 2", ...: the first name nothing has.
static void make_run(void *ctx) {
    struct make *m = ctx;
    const char *stem = m->folder ? "New folder" : "New text document", *ext = m->folder ? "" : ".txt";
    for (int n = 1; n < 1000; n++) {
        char name[48];
        struct sys_stat st;
        if (n == 1) snprintf(name, sizeof name, "%s%s", stem, ext);
        else snprintf(name, sizeof name, "%s %d%s", stem, n, ext);
        char *path = desk_path(name);
        if (!path) return;
        if (sys_stat(path, &st) == 0) { free(path); continue; }
        if (m->folder) {
            m->ok = sys_mkdir(path) >= 0;
        } else {
            int fd = sys_open(path, SYS_O_WRITE | SYS_O_CREAT | SYS_O_TRUNC);
            m->ok = fd >= 0;
            if (m->ok) sys_close(fd);
        }
        m->path = path;
        return;
    }
}
static void make_done(void *ctx) {
    struct make *m = ctx;
    if (m->ok) {
        desk_items_rename_when_listed(k_path_basename(m->path));   // Explorer's: its name is asked at once
        undo_begin(CREATE);
        undo_add(0, m->path);
        undo_commit("Created", 0, 0);
        desk_items_ask(0);
    } else {
        ulogf("desktop: could not make %s\n", m->path ? m->path : "a new item");
    }
    free(m->path);
    free(m);
}
static void make_new(int folder) {
    struct make *m = calloc(1, sizeof *m);
    if (!m) return;
    m->folder = folder;
    desk_work(make_run, make_done, m);
}

// --- rename ----------------------------------------------------------------------------------------
//
// A FILE is renamed (sys_rename() refuses a name that is taken). A LAUNCHER's
// caption is its Name=, so that is what changes: the file keeps its name, its
// place and its AppId.

struct rename { int launcher, ok; char *from, *to, *name; };
static void rename_run(void *ctx) {
    struct rename *r = ctx;
    static char old[1024];   // the worker's alone: is it there, under the header?
    if (r->launcher)
        r->ok = uconf_get_in(r->from, "Desktop Entry", "Name", old, sizeof old) ||
                uconf_get_in(r->from, "Desktop Entry", "Exec", old, sizeof old)
                    ? uconf_set_in(r->from, "Desktop Entry", "Name", r->name)
                    : uconf_set(r->from, "Name", r->name);
    else
        r->ok = sys_rename(r->from, r->to) >= 0;
}
static void rename_done(void *ctx) {
    struct rename *r = ctx;
    if (!r->ok) {
        ulogf("desktop: rename to %s refused\n", r->name);
    } else if (!r->launcher) {
        undo_begin(RENAME);
        undo_add(r->from, r->to);
        undo_commit("Renamed", r->name, 0);
    }
    free(r->from); free(r->to); free(r->name); free(r);
    desk_items_ask(0);
}

void desk_renamed(const char *from, const char *to) {
    int i = desk_item_of(from);
    if (i < 0) return;
    struct rename *r = calloc(1, sizeof *r);
    if (!r) return;
    r->launcher = desk_is_app(i);
    if (!r->launcher && strchr(to, '/')) { free(r); return; }
    r->from = desk_path(from);
    r->to = r->launcher ? strdup("") : desk_path(to);
    r->name = strdup(to);
    if (r->from && r->to && r->name) { desk_work(rename_run, rename_done, r); return; }
    free(r->from); free(r->to); free(r->name); free(r);
}

// --- Start's "Add to desktop" -------------------------------------------------------------------------

struct launcher { char *path, *text; };
static void launcher_run(void *ctx) {
    struct launcher *l = ctx;
    size_t n = strlen(l->text);
    int fd = sys_open(l->path, SYS_O_WRITE | SYS_O_CREAT | SYS_O_TRUNC);
    if (fd < 0 || sys_write(fd, l->text, n) != (int64_t)n) ulogf("desktop: cannot write %s\n", l->path);
    if (fd >= 0) sys_close(fd);
}
static void launcher_done(void *ctx) {
    struct launcher *l = ctx;
    free(l->path); free(l->text); free(l);
    desk_items_ask(0);
}

// From the registry's fields: it does not keep which file an entry came from.
void desk_add_launcher(uint32_t app) {
    const struct gui_app *a = gui_app_by_hash(app);
    struct launcher *l = a ? calloc(1, sizeof *l) : 0;
    char name[ULIST_NAME_MAX], glyph[2] = { a ? a->icon : 0, 0 };
    if (!l) return;
    snprintf(name, sizeof name, "%s.desktop", a->app_id);
    l->path = desk_path(name);
    if (asprintf(&l->text, "Name=%s\nExec=%s\nIcon=%s\nAppId=%s\n", a->name, a->exec_path,
                 a->icon_name[0] ? a->icon_name : glyph, a->app_id) < 0) l->text = 0;
    if (l->path && l->text) { desk_work(launcher_run, launcher_done, l); return; }
    free(l->path); free(l->text); free(l);
}

// --- the verbs by name ------------------------------------------------------------------------------------

#define PROPERTIES_AT_ONCE 4
static void properties(void) {
    int n;
    char **p = selection(&n);
    for (int i = 0; i < n && i < PROPERTIES_AT_ONCE; i++) {
        char *const argv[] = { "/bin/wm/apps/properties", p[i], 0 };
        desk_spawn(argv);
    }
    desk_items_free_list(p, n);
}

void desk_do(enum desk_verb v) {
    struct uui_fileview *fv = desk_view();
    if (!fv) return;
    switch (v) {
    case DESK_OPEN: uui_fileview_activate(fv); break;
    case DESK_CUT: clip_put(UCLIP_CUT); break;
    case DESK_COPY: clip_put(UCLIP_COPY); break;
    case DESK_PASTE: paste(); break;
    case DESK_DELETE: delete_selected(0); break;
    case DESK_DELETE_FOREVER: delete_selected(1); break;
    case DESK_RENAME:
        if (uui_fileview_mark_count(fv) < 2 && uui_fileview_begin_rename(fv)) desk_redraw();
        break;
    case DESK_PROPERTIES: properties(); break;
    case DESK_NEW_FOLDER: make_new(1); break;
    case DESK_NEW_TEXT: make_new(0); break;
    case DESK_UNDO: undo(); break;
    case DESK_REFRESH: desk_items_ask(1); break;
    case DESK_EMPTY_BIN: empty_bin(); break;
    }
}
