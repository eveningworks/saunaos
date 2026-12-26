// See ui/uui_filedialog.h for the design writeup (what this is, why it
// is a window, why it is in the File Manager's shape, and why Places
// rather than a tree).
#include "net/unetmount.h"
#include "ui/uui_filedialog.h"

#include <string.h>
#include <strings.h>
#include <stdio.h>
#include "rt/sys.h"
#include "kpath.h"
#include "ui/ugfx.h"
#include "ui/utheme.h"
#include "ui/uui_widget.h"
#include "ui/uui_route.h"   // UUI_REASON_*
#include "base/urecent.h"   // a file chosen is Recent's
#include "base/ufileop.h"
#include "base/upath.h"
#include "base/ulog.h"
#include "ui/uui_verbs.h"
#include <errno.h>
#include <stdlib.h>
#include "base/udirs.h"
#include "ui/uui_primitives.h"
#include "media/icon_cache.h"
#include "keyboard.h"

// Widget ids, which are also the toolbar/button codes. One space: the
// window has one on_widget and one switch.
enum {
    ID_NAV = 1, ID_PLACES, ID_VIEW, ID_NAME, ID_TYPE, ID_OK, ID_CANCEL, ID_PATH,
    ID_CTX, ID_ASK, ID_UNDO, ID_TOOLS, ID_SEARCH,
    CMD_UP = 20, CMD_REFRESH, CMD_DETAILS, CMD_ICONS, CMD_BACK, CMD_FORWARD,
    CMD_NEW_FOLDER, CMD_RENAME, CMD_DELETE, CMD_OPEN, CMD_SEARCH, CMD_HIDDEN,
    ASK_DELETE, ASK_CANCEL,
};

// Where each widget sits in the focus ring. NAMED, because a focus ring
// is addressed by index and a bare 2 in a press handler is the "named by
// its position in the array" bug this tree keeps finding.
enum { FOCUS_NAV, FOCUS_PATH, FOCUS_SEARCH, FOCUS_TOOLS, FOCUS_PLACES, FOCUS_VIEW, FOCUS_NAME,
       FOCUS_TYPE, FOCUS_COUNT };

// ...and in the window's widget array, which is also the drawing order:
// the overlays (the right-click menu, the question) come last.
enum { W_NAV, W_PATH, W_SEARCH, W_TOOLS, W_PLACES, W_VIEW, W_NOTE, W_UNDO, W_NAMELABEL, W_NAME,
       W_TYPELABEL, W_TYPE, W_OK, W_CANCEL, W_MENU, W_ASK, W_COUNT };

// THE ONE BAR, the File Manager's (docs/decisions/gui-desktop.md): Back
// and Forward, the breadcrumb, then search, New folder where a folder is
// made to save into, and the grid | list switch. Up is Backspace and
// Alt+Up, Refresh F5 and the right-click menu, as there.
static const struct uui_toolbar_item g_nav_items[] = {
    { "tb-back",    "Back (Alt+Left)",     CMD_BACK,    0, 0, 0, UTHEME_ACT_NAV },
    { "tb-forward", "Forward (Alt+Right)", CMD_FORWARD, 0, 0, 0, UTHEME_ACT_NAV },
};
static const struct uui_toolbar_item g_tool_items[] = {
    { "tb-find",    "Search (Ctrl+F)", CMD_SEARCH,  0, 0, "Ctrl+F", UTHEME_ACT_NAV },
    { UUI_VI_NEW_FOLDER, "New folder (Ctrl+Shift+N)", CMD_NEW_FOLDER, 0, 0, "Ctrl+Shift+N",
      UUI_VT_NEW_FOLDER },
    { "tb-icons",   "Icons",   CMD_ICONS,   0, UUI_TB_PILL, 0, 0 },
    { "tb-details", "Details", CMD_DETAILS, 0, UUI_TB_PILL, 0, 0 },
};
// OPEN HAS NO NEW FOLDER BUTTON -- nothing is saved into one -- but keeps
// its key and its right-click row.
static const struct uui_toolbar_item g_tool_items_open[] = {
    { "tb-find",    "Search (Ctrl+F)", CMD_SEARCH,  0, 0, "Ctrl+F", UTHEME_ACT_NAV },
    { "tb-icons",   "Icons",   CMD_ICONS,   0, UUI_TB_PILL, 0, 0 },
    { "tb-details", "Details", CMD_DETAILS, 0, UUI_TB_PILL, 0, 0 },
};

// THE ONE INSTANCE THE TOOLBAR'S FLAGS CALLBACK CAN SEE. `item_flags`
// takes a code and nothing else (ui/uui_toolbar.h), so the latched view
// button has to be reachable from a file-scope pointer. One chooser at a
// time per process is the rule anyway -- it is modal.
static struct uui_filedialog *g_open;

static unsigned tool_flags(int code) {
    if (!g_open) return 0;
    if (code == CMD_DETAILS) return g_open->view.mode == UUI_FILEVIEW_DETAILS ? UUI_MI_CHECKED : 0;
    if (code == CMD_ICONS)   return g_open->view.mode == UUI_FILEVIEW_ICONS   ? UUI_MI_CHECKED : 0;
    if (code == CMD_SEARCH)  return g_open->searching ? UUI_MI_CHECKED : 0;
    if (code == CMD_BACK || code == CMD_FORWARD)
        return unavhist_can(&g_open->hist, code == CMD_BACK ? -1 : 1) ? 0 : UUI_MI_DISABLED;
    return 0;
}

// --- places ------------------------------------------------------------
//
// Only what is REALLY THERE. A destination that does not resolve is left
// out rather than listed and refused: a chooser whose sidebar offers a
// folder that cannot be opened teaches the user to distrust the rest.
static void add_place(struct uui_filedialog *fd, const char *label, const char *icon,
                      const char *path) {
    struct sys_stat st;
    if (sys_stat(path, &st) != 0 || !st.is_dir) return;
    uui_places_add(&fd->places, label, icon, path);
}

// The column's rows from fd->places: "Places" over the places, "Drives" over the
// volumes a person keeps files on, "Network" over the shares -- the File
// Manager's column without its folder tree (ui/uui_places.h).
static void build_nodes(struct uui_filedialog *fd) {
    const struct uui_places *p = &fd->places;
    int n = 0, cap = (int)(sizeof fd->nodes / sizeof fd->nodes[0]);
    int places = 0, drives = 0, network = 0;   // each caption once, over the first row it heads
    for (int i = 0; i < p->count && n < cap; i++) {
        const struct uui_place *r = &p->row[i];
        if (r->device && uui_places_system_drive(r)) continue;
        int *done = i >= p->network ? &network : i >= p->places ? &drives : &places;
        if (!*done && n + 1 < cap) {
            *done = 1;
            fd->place_of[n] = -1;
            fd->nodes[n] = (struct uui_tree_node){ .label = i >= p->network ? "Network"
                                                          : i >= p->places ? "Drives" : "Places",
                                                   .kind = UUI_TREE_HEADER, .id = n };
            n++;
        }
        fd->place_of[n] = i;
        uui_places_tree_node(r, &fd->nodes[n], fd->notes[i], sizeof fd->notes[i]);
        fd->nodes[n].id = n;
        n++;
    }
    fd->node_n = n;
    uui_tree_set_nodes_keep(&fd->tree, fd->nodes, n);
}

static void build_places(struct uui_filedialog *fd) {
    uui_places_free(&fd->places);
    uui_places_init(&fd->places);
    // The File Manager's list, in its order -- one idea of where
    // Documents is -- then Scratch, which a chooser saves into and a
    // file manager does not need, then every mounted device.
    uui_places_add_pins(&fd->places, 0);   // the File Manager's Places, in its order
    add_place(fd, "Scratch", "folder", "/var/tmp");
    uui_places_refresh(&fd->places);
    build_nodes(fd);
}

// The column and the breadcrumb follow the LISTING, so browsing away
// from a place clears its highlight rather than leaving it claiming to
// be where you are.
static void sync_places(struct uui_filedialog *fd) {
    const char *dir = uui_fileview_dir(&fd->view);
    uui_places_select_path(&fd->places, dir);
    int node = -1;
    for (int i = 0; i < fd->node_n && node < 0; i++)
        if (fd->place_of[i] >= 0 && fd->place_of[i] == fd->places.selected) node = i;
    if (node >= 0) uui_tree_select_id(&fd->tree, node);
    else fd->tree.selected = -1;
    if (!uui_pathbar_is_editing(&fd->path)) uui_pathbar_set_path(&fd->path, dir);
}

// The search's words as applied to the listing; NULL or "" for none.
static char *g_query;

// **A DIRECTORY ALWAYS PASSES, WHATEVER THE ROW SAYS.** The contract is
// in uui_filedialog.h and it has to be ENFORCED here rather than asked
// of every caller: each of the three apps' filters answers "is this a
// file I can open", and every one of them says no to a directory --
// which in a SIDEBAR pinned to one folder is right, and in a chooser
// leaves a root listing with nothing in it and no way to go anywhere.
// Found by looking at the screen; 22 green checks had not noticed,
// because each of them reached its directory by a Places row or a typed
// path rather than by walking one.
static const struct uui_filedialog_filter *chosen_filter(const struct uui_filedialog *fd);

static int filter_gate(void *ctx, const char *dir, const struct ulist_entry *e) {
    struct uui_filedialog *fd = (struct uui_filedialog *)ctx;
    // DOT-FILES ARE HIDDEN, folders too, as in every desktop's chooser --
    // and a SEARCH narrows folders as well as files, GNOME's: only matches.
    if (!fd->show_hidden && e->name[0] == '.') return 0;
    if (g_query && g_query[0] && !uui_tree_text_matches(e->name, g_query)) return 0;
    if (e->is_dir) return 1;
    const struct uui_filedialog_filter *f = chosen_filter(fd);
    return (f && f->fn) ? f->fn(f->ctx, dir, e) : 1;
}

// The row the combo has selected, or NULL when there are none.
static const struct uui_filedialog_filter *chosen_filter(const struct uui_filedialog *fd) {
    int i = fd->filter_count ? uui_dropdown_selected(&fd->type) : -1;
    if (i < 0 || i >= fd->filter_count) return 0;
    return &fd->filters[i];
}

// The combo changed: the view's filter is always the gate, so only the
// listing has to be redone.
static void apply_filter(struct uui_filedialog *fd) {
    uui_fileview_reload(&fd->view);
}

// SAVE AS TYPE: the name's extension becomes the chosen row's -- the
// last one swapped ("holiday.png" -> "holiday.jpg"), or added to a name
// with none. A row with no `ext` leaves the name alone.
static void retype_name(struct uui_filedialog *fd) {
    const struct uui_filedialog_filter *f = chosen_filter(fd);
    if (!f || !f->ext) return;
    const char *typed = uui_textbox_text(&fd->name);
    if (!typed[0]) return;
    size_t cap = strlen(typed) + strlen(f->ext) + 1;
    char *name = malloc(cap);
    if (!name) return;
    strlcpy(name, typed, cap);
    char *slash = strrchr(name, '/');
    char *dot = strrchr(slash ? slash + 1 : name, '.');
    if (dot && dot != (slash ? slash + 1 : name)) *dot = '\0';
    strlcat(name, f->ext, cap);
    uui_textbox_set_text(&fd->name, name);
    free(name);
}

// A share's mount point (net/unetmount.h): /net/NAME.
#define POINT_MAX (sizeof UNETMOUNT_ROOT + 1 + UNETMOUNT_NAME_MAX)

// --- committing --------------------------------------------------------

static void finish(struct uui_filedialog *fd, const char *path) {
    void (*done)(void *, const char *) = fd->on_done;
    void *ctx = fd->ctx;
    // Copied: `path` may be the view's, which closing frees.
    char *copy = path ? strdup(path) : 0;
    if (path && !copy) ulogf("filedialog: out of memory -- %s not chosen\n", path);
    // CLOSED FIRST, so the callback may open another chooser -- and so
    // the owner is unblocked before it is asked to do anything.
    uui_filedialog_close_window(fd);
    // A file opened or saved is Recent's, as Windows' common dialog does.
    if (copy && fd->mode != UUI_FILEDIALOG_FOLDER) urecent_add(copy, fd->app);
    if (done) done(ctx, copy);
    free(copy);
}

static void set_note(struct uui_filedialog *fd, const char *text, int can_undo);

// What the OK button means, which is different in all three modes.
// Returns 1 if the dialog is finished; 0 keeps it up (a folder was
// entered instead, or the answer is not usable yet).
static int commit(struct uui_filedialog *fd) {
    const char *dir = uui_fileview_dir(&fd->view);
    const char *typed = uui_textbox_text(&fd->name);

    if (fd->mode == UUI_FILEDIALOG_FOLDER && !(typed && typed[0])) {
        // Nothing typed (a typed name wins, below: a row is selected
        // from the start). A directory ROW is the answer if one is selected; otherwise
        // the directory being shown is, which is GTK's SELECT_FOLDER
        // behaviour and what makes "choose this folder" reachable
        // without selecting anything.
        char *sel = uui_fileview_selected_is_dir(&fd->view) ? uui_fileview_selected_path(&fd->view) : 0;
        finish(fd, sel ? sel : dir);
        free(sel);
        return 1;
    }

    char *full;

    if (typed && typed[0]) {
        // AN ABSOLUTE PATH TYPED INTO THE FIELD IS TAKEN AS ONE, which
        // every real chooser allows and is the only way to reach a
        // directory the Places list does not name.
        // A share address (smb://nas/media) opens the share, mounted for
        // the session if nothing has it yet (net/unetmount.h).
        if (unetmount_is_address(typed)) {
            char point[POINT_MAX];
            if ((fd->no_mount ? unetmount_find_address : unetmount_open_address)(typed, point, sizeof point)) return 0;
            build_places(fd);
            full = strdup(point);
        } else {
            full = typed[0] == '/' ? strdup(typed) : upath_join(dir, typed);
        }
    } else {
        full = uui_fileview_selected_path(&fd->view);   // NULL: nothing named and nothing selected
    }
    if (!full) return 0;

    struct sys_stat st;
    int exists = sys_stat(full, &st) == 0, done = 0;
    if (fd->mode == UUI_FILEDIALOG_FOLDER) {
        if (exists && st.is_dir) finish(fd, full), done = 1;
        else set_note(fd, exists ? "That is a file, not a folder." : "There is no such folder.", 0);
    } else if (exists && st.is_dir) {
        // OK ON A FOLDER ENTERS IT and keeps the dialog up, as in
        // Explorer and every GTK chooser.
        uui_fileview_set_dir(&fd->view, full);
        uui_textbox_set_text(&fd->name, "");
        sync_places(fd);
    } else if (fd->mode != UUI_FILEDIALOG_OPEN || exists) {
        finish(fd, full);
        done = 1;
    }
    free(full);
    return done;
}

// --- managing files ------------------------------------------------------
//
// Done here and at once, with no job or progress: a chooser's listing
// is one folder, and only a permanent delete of a tree can take long.

// What Undo would put back, and the paths a question is about: both
// sized by the selection, so they are allocated for it rather than kept.
static void drop_undo(struct uui_filedialog *fd) {
    for (int i = 0; i < fd->undone_n; i++) utrash_item_free(&fd->undone[i]);
    free(fd->undone);
    fd->undone = 0;
    fd->undone_n = 0;
}

static void set_note(struct uui_filedialog *fd, const char *text, int can_undo) {
    if (text != fd->note_text) snprintf(fd->note_text, sizeof fd->note_text, "%s", text ? text : "");   // a line: cut is fine
    if (!can_undo) drop_undo(fd);
    fd->can_undo = can_undo;
    fd->items[W_NOTE].hidden = !fd->note_text[0];
    fd->items[W_UNDO].hidden = !fd->note_text[0] || !can_undo;
}

// The listing again, with `name` selected (and, for a file, in the field
// -- view_select's rule).
static void relist(struct uui_filedialog *fd, const char *name) {
    uui_fileview_reload(&fd->view);
    if (name && name[0]) uui_fileview_select_name(&fd->view, name);
}

// After a delete: the row that took the deleted one's place, Explorer's
// rule, rather than wherever the reload left the selection.
static void relist_at(struct uui_filedialog *fd, int view_row) {
    uui_fileview_reload(&fd->view);
    struct uui_table *t = &fd->view.table;
    int n = uui_fileview_row_count(&fd->view);
    if (view_row >= n) view_row = n - 1;
    if (view_row < 0) return;
    t->selected = uui_table_source_row(t, view_row);
    char name[ULIST_NAME_MAX];
    const char *sel = uui_fileview_selected_name(&fd->view);
    if (sel) {
        snprintf(name, sizeof name, "%s", sel);
        uui_fileview_select_name(&fd->view, name);   // reports it, so a file lands in the field
    }
}

static int selected_view_row(const struct uui_filedialog *fd) {
    const struct uui_table *t = &fd->view.table;
    return t->selected >= 0 ? uui_table_view_row(t, t->selected) : -1;
}

static void new_folder(struct uui_filedialog *fd) {
    const char *dir = uui_fileview_dir(&fd->view);
    char name[ULIST_NAME_MAX];
    struct sys_stat st;
    strlcpy(name, "New folder", sizeof name);
    char *path = upath_join(dir, name);
    if (path && sys_stat(path, &st) == 0) {
        free(path);
        path = ufileop_unique_name(dir, "New folder", name, sizeof name) ? upath_join(dir, name) : 0;
    }
    if (!path) {
        set_note(fd, "There is no free name for a new folder here.", 0);
        return;
    }
    int made = sys_mkdir(path) >= 0;
    free(path);
    if (!made) {
        set_note(fd, "A folder can't be made here.", 0);
        return;
    }
    set_note(fd, "", 0);
    relist(fd, name);
    // NAMED WHERE IT STANDS, Explorer's New folder: the edit is the
    // listing's, so the keys go there.
    if (uui_fileview_begin_rename(&fd->view)) {
        fd->was_renaming = 1;
        uui_focus_set(&fd->focus, FOCUS_VIEW);
        uui_textbox_set_active(&fd->name, 0);
    }
}

// A rename the listing finished (Enter, or a click elsewhere): do it.
static void rename_poll(struct uui_filedialog *fd) {
    char *from, *to;
    if (!uui_fileview_take_rename(&fd->view, &from, &to)) return;
    const char *dir = uui_fileview_dir(&fd->view);
    char *src = upath_join(dir, from), *dst = upath_join(dir, to);
    struct sys_stat st;
    if (strchr(to, '/') || !strcmp(to, ".") || !strcmp(to, "..")) {
        set_note(fd, "A name can't contain / or be . or ..", 0);
    } else if (!src || !dst) {
        set_note(fd, "There is not enough memory to rename it.", 0);
    } else if (sys_stat(dst, &st) == 0) {
        // A RENAME NEVER REPLACES: rename(2) would, silently, and
        // Explorer refuses instead.
        snprintf(fd->note_text, sizeof fd->note_text, "There is already something called %s here.", to);
        set_note(fd, fd->note_text, 0);
    } else if (sys_rename(src, dst) < 0) {
        set_note(fd, "That can't be renamed here.", 0);
    } else {
        set_note(fd, "", 0);
        relist(fd, to);
    }
    free(src);
    free(dst);
    free(from);
    free(to);
}

// The permanent delete, of a file or a whole tree. The walk's state is
// ~100 KB, so it is borrowed for the call rather than kept in every app
// that can open a chooser.
static int delete_for_good(const char *path) {
    struct sys_stat st;
    if (sys_stat(path, &st) != 0) return 0;
    if (!st.is_dir) return sys_unlink(path) == 0;
    struct ufileop *op = malloc(sizeof *op);
    if (!op) return 0;
    memset(op, 0, sizeof *op);
    struct ufileop_policy pol = { 0 };
    int ok = ufileop_remove(path, 1, op, &pol) == UFILEOP_OK;
    free(op);
    return ok;
}

static void free_ops(struct uui_filedialog *fd) {
    for (int i = 0; i < fd->op_n; i++) free(fd->ops[i]);
    free(fd->ops);
    fd->ops = 0;
    fd->op_n = 0;
}

// The operands: the marked set, else the selected row -- the File
// Manager's rule. Into fd->ops; returns how many, or 0 (logged) when one
// could not be had: acting on part of what was chosen would surprise.
static int gather(struct uui_filedialog *fd) {
    free_ops(fd);
    int marks = uui_fileview_mark_count(&fd->view);
    int n = marks > 0 ? marks : uui_fileview_selected_name(&fd->view) ? 1 : 0;
    if (!n || !(fd->ops = malloc((size_t)n * sizeof fd->ops[0]))) return 0;
    for (int i = 0; i < n; i++) {
        char *p = marks > 0 ? uui_fileview_marked_path(&fd->view, i) : uui_fileview_selected_path(&fd->view);
        if (!p) {
            ulogf("filedialog: out of memory gathering %d items\n", n);
            free_ops(fd);
            return 0;
        }
        fd->ops[fd->op_n++] = p;
    }
    return fd->op_n;
}

// "notes.txt" for one operand, "3 items" for several.
static const char *what(const struct uui_filedialog *fd, char *buf, int cap) {
    if (fd->op_n == 1) return k_path_basename(fd->ops[0]);
    snprintf(buf, (size_t)cap, "%d items", fd->op_n);
    return buf;
}

static void ask_for_good(struct uui_filedialog *fd, int no_bin) {
    static const struct uui_dialog_button btns[] = {
        { "Cancel", ASK_CANCEL, 0 }, { "Delete", ASK_DELETE, UUI_DLG_DANGER },
    };
    char n[32];
    snprintf(fd->ask_line, sizeof fd->ask_line, "%s will be deleted permanently.",
             what(fd, n, sizeof n));
    fd->ask_rows[0] = fd->ask_line;
    fd->ask_rows[1] = 0;
    uui_dialog_set_bounds(&fd->ask, 0, 0, fd->cw, fd->ch);
    uui_dialog_open(&fd->ask, "Delete for good?", fd->ask_rows, 1, btns, 2, 0, ASK_CANCEL);
    uui_dialog_set_note(&fd->ask, no_bin ? "This place has no Recycle Bin." : 0);
}

// The name field held one of the deleted: it names nothing now.
static void clear_name_if_gone(struct uui_filedialog *fd) {
    if (fd->mode == UUI_FILEDIALOG_FOLDER) return;
    for (int i = 0; i < fd->op_n; i++)
        if (!strcmp(uui_textbox_text(&fd->name), k_path_basename(fd->ops[i])))
            uui_textbox_set_text(&fd->name, "");
}

static void delete_selected(struct uui_filedialog *fd, int for_good) {
    if (!gather(fd)) return;
    // ONE BIN PER VOLUME, and a listing is one folder: the first item's
    // answer is every item's.
    char *bin = for_good ? 0 : utrash_bin_for(fd->ops[0]);
    int has_bin = bin != 0;
    free(bin);
    if (!has_bin) {
        ask_for_good(fd, !for_good);
        return;
    }
    int at = selected_view_row(fd);
    set_note(fd, "", 0);
    fd->undone = malloc((size_t)fd->op_n * sizeof fd->undone[0]);
    int moved = 0;
    for (int i = 0; i < fd->op_n; i++) {
        struct utrash_item it;
        if (utrash_put(fd->ops[i], &it) != 0) continue;
        if (fd->undone) fd->undone[fd->undone_n++] = it;
        else utrash_item_free(&it);
        moved++;
    }
    char n[32];
    if (moved == fd->op_n)
        snprintf(fd->note_text, sizeof fd->note_text, "Moved %s to the Recycle Bin.", what(fd, n, sizeof n));
    else
        snprintf(fd->note_text, sizeof fd->note_text, "Moved %d of %d to the Recycle Bin; the rest can't be deleted.",
                 moved, fd->op_n);
    set_note(fd, fd->note_text, fd->undone_n > 0);
    clear_name_if_gone(fd);
    relist_at(fd, at);
}

static void ask_answer(struct uui_filedialog *fd, int code) {
    if (code != ASK_DELETE) return;
    int at = selected_view_row(fd);
    int gone = 0;
    for (int i = 0; i < fd->op_n; i++) gone += delete_for_good(fd->ops[i]);
    char n[32];
    if (gone == fd->op_n)
        snprintf(fd->note_text, sizeof fd->note_text, "Deleted %s.", what(fd, n, sizeof n));
    else
        snprintf(fd->note_text, sizeof fd->note_text, "Deleted %d of %d; the rest can't be deleted.",
                 gone, fd->op_n);
    set_note(fd, fd->note_text, 0);
    clear_name_if_gone(fd);
    relist_at(fd, at);
}

static void undo_delete(struct uui_filedialog *fd) {
    if (!fd->can_undo || !fd->undone_n) return;
    int back = 0;
    char first[ULIST_NAME_MAX] = "";
    for (int i = 0; i < fd->undone_n; i++)
        if (utrash_restore(&fd->undone[i]) == 0 && !back++)
            snprintf(first, sizeof first, "%s", k_path_basename(fd->undone[i].orig));
    set_note(fd, back == fd->undone_n ? "" : "Some can't be put back -- see the Recycle Bin.", 0);
    // Back into the folder shown: leaving it clears the strip, Undo too.
    relist(fd, first);
    uui_focus_set(&fd->focus, FOCUS_VIEW);
}

// What a row may do right now: Rename and Delete need a real row.
static unsigned ctx_flags(int code) {
    if (!g_open) return UUI_MI_DISABLED;
    if (code == CMD_RENAME)
        return uui_fileview_selected_name(&g_open->view) ? 0 : UUI_MI_DISABLED;
    if (code == CMD_DELETE)
        return uui_fileview_selected_name(&g_open->view) || uui_fileview_mark_count(&g_open->view)
               ? 0 : UUI_MI_DISABLED;
    if (code == CMD_HIDDEN) return g_open->show_hidden ? UUI_MI_CHECKED : 0;
    return 0;
}

static void ctx_add(struct uui_filedialog *fd, struct uui_menu_item it) {
    if (fd->menu_count < (int)(sizeof fd->menu_rows / sizeof fd->menu_rows[0]))
        fd->menu_rows[fd->menu_count++] = it;
}

// ON A ROW: what OK would do with it, then the row's own verbs. On the
// empty space: the folder's. Windows' common dialog has both menus.
static void ctx_build(struct uui_filedialog *fd, int on_row) {
    fd->menu_count = 0;
    if (on_row) {
        int dir = uui_fileview_selected_is_dir(&fd->view);
        if (dir) ctx_add(fd, (struct uui_menu_item)UUI_MENU_VERB("Open", CMD_OPEN, "Enter", OPEN));
        else if (fd->mode != UUI_FILEDIALOG_FOLDER)
            ctx_add(fd, (struct uui_menu_item)UUI_MENU_VERB(fd->ok.label, CMD_OPEN, "Enter", OPEN));
        if (fd->menu_count) ctx_add(fd, (struct uui_menu_item)UUI_MENU_SEP);
        ctx_add(fd, (struct uui_menu_item)UUI_MENU_VERB("Rename", CMD_RENAME, "F2", RENAME));
        ctx_add(fd, (struct uui_menu_item)UUI_MENU_VERB("Delete", CMD_DELETE, "Del", DELETE));
        ctx_add(fd, (struct uui_menu_item)UUI_MENU_SEP);
    }
    ctx_add(fd, (struct uui_menu_item)UUI_MENU_VERB("New folder", CMD_NEW_FOLDER, "Ctrl+Shift+N",
                                                    NEW_FOLDER));
    if (!on_row) {
        ctx_add(fd, (struct uui_menu_item)UUI_MENU_VERB("Refresh", CMD_REFRESH, "F5", REFRESH));
        ctx_add(fd, (struct uui_menu_item)UUI_MENU_ICON("Show hidden files", CMD_HIDDEN, "Ctrl+H",
                                                        "tb-hide", UTHEME_ACT_VIEW));
    }
}

static int still_a_dir(void *ctx, const char *dir) {
    (void)ctx;
    struct sys_stat st;
    return sys_stat(dir, &st) == 0 && st.is_dir;
}

// Back (-1) or Forward (+1), stepping over a folder that has gone away.
static void go(struct uui_filedialog *fd, int delta) {
    const char *skipped;
    const char *to = unavhist_step(&fd->hist, delta, still_a_dir, 0, &skipped);
    if (!to) return;
    fd->replaying = 1;
    uui_fileview_set_dir(&fd->view, to);   // copies it; nothing is recorded meanwhile
    fd->replaying = 0;
    if (fd->mode != UUI_FILEDIALOG_SAVE) uui_textbox_set_text(&fd->name, "");
    if (skipped) {
        snprintf(fd->note_text, sizeof fd->note_text, "Skipped %s -- it no longer exists.",
                 k_path_basename(skipped));
        set_note(fd, fd->note_text, 0);
    }
}

// THE SEARCH FIELD STANDS IN THE PATH'S PLACE while it is up, as the File
// Manager's does; its words narrow THIS folder's listing as they are typed
// (a chooser's search is a filter: the folder is where the answer goes).
static void apply_query(struct uui_filedialog *fd) {
    const char *t = fd->searching ? uui_textbox_text(&fd->search) : "";
    if (!strcmp(t, g_query ? g_query : "")) return;
    free(g_query);
    g_query = t[0] ? strdup(t) : 0;
    uui_fileview_reload(&fd->view);
}

static void search_open(struct uui_filedialog *fd) {
    if (!fd->searching) {
        fd->searching = 1;
        uui_textbox_init(&fd->search, "");
        fd->search.frameless = fd->search.bare = 1;   // on_draw() paints its capsule
        fd->search.placeholder = "Search this folder";
    }
    uui_pathbar_end_edit(&fd->path);
    uui_focus_set(&fd->focus, FOCUS_SEARCH);
    uui_textbox_set_active(&fd->name, 0);
}

static void search_close(struct uui_filedialog *fd) {
    if (!fd->searching) return;
    fd->searching = 0;
    apply_query(fd);
    uui_textbox_set_active(&fd->search, 0);
    uui_focus_set(&fd->focus, FOCUS_VIEW);
}

static void toggle_hidden(struct uui_filedialog *fd) {
    fd->show_hidden = !fd->show_hidden;
    char *sel = uui_fileview_selected_name(&fd->view) ? strdup(uui_fileview_selected_name(&fd->view)) : 0;
    relist(fd, sel);
    free(sel);
}

static void run_command(struct uui_filedialog *fd, int code) {
    switch (code) {
    case CMD_BACK:    go(fd, -1); break;
    case CMD_FORWARD: go(fd, 1); break;
    case CMD_UP:      uui_fileview_up(&fd->view); sync_places(fd); break;
    case CMD_REFRESH: uui_fileview_reload(&fd->view); break;
    case CMD_DETAILS: uui_fileview_set_mode(&fd->view, UUI_FILEVIEW_DETAILS); break;
    case CMD_ICONS:   uui_fileview_set_mode(&fd->view, UUI_FILEVIEW_ICONS); break;
    case CMD_NEW_FOLDER: new_folder(fd); break;
    case CMD_RENAME:
        if (uui_fileview_begin_rename(&fd->view)) {
            fd->was_renaming = 1;
            uui_focus_set(&fd->focus, FOCUS_VIEW);
            uui_textbox_set_active(&fd->name, 0);
        }
        break;
    case CMD_DELETE:  delete_selected(fd, 0); break;
    case CMD_OPEN:    uui_fileview_activate(&fd->view); break;
    case CMD_SEARCH:  if (fd->searching) search_close(fd); else search_open(fd); break;
    case CMD_HIDDEN:  toggle_hidden(fd); break;
    default: break;
    }
}

static void on_key(struct uapp_window *w, int key, unsigned mods);

// --- the layout --------------------------------------------------------
//
// THE FILE MANAGER'S SHAPE (fm_view.c's layout_all(), docs/decisions/
// gui-toolkit.md): the one bar across the window on the plain ground, the
// places column under it on the chrome grey, the listing beside it, then
// the foot -- the name, the type, the buttons -- on the chrome grey too.
// Placed by hand: the bar and the columns run to the window's edges, which
// a box layout's margins cannot say. Every size from the font or ugfx_px().

static int pad8(void) { return ugfx_px(8); }

static void place(struct uui_filedialog *fd, int i, int x, int y, int w, int h) {
    fd->items[i].ops->set_geometry(fd->items[i].widget, x, y, w > 0 ? w : 0, h > 0 ? h : 0);
}

static void natural(struct uui_filedialog *fd, int i, int *w, int *h) {
    int nw = 0, nh = 0;
    fd->items[i].ops->natural_size(fd->items[i].widget, &nw, &nh);
    if (w) *w = nw;
    if (h) *h = nh;
}

// The places column: wide enough for its labels and the drives' notes,
// within a quarter of the window -- and never so narrow a name is a stub.
static int side_width(struct uui_filedialog *fd, int cw) {
    int nw = 0, note = 0;
    uui_tree_natural_size(&fd->tree, &nw, 0);
    for (int i = 0; i < fd->node_n; i++)
        if (fd->nodes[i].note) {
            int t = ugfx_text_width(fd->nodes[i].note);
            if (t > note) note = t;
        }
    int w = nw + (note ? note + pad8() * 2 : 0);
    int lo = ugfx_char_w() * 9, hi = cw / 4;
    if (w > hi) w = hi;
    if (w < lo) w = lo;
    return w;
}

// The search capsule: the path's rect, the field inside it after the icon.
static void search_rect(const struct uui_filedialog *fd, int *x, int *w) {
    const struct uui_pathbar *p = &fd->path;
    *x = p->x + p->h / 3 + ugfx_char_h() + ugfx_px(4);
    *w = p->x + p->w - p->h / 3 - *x;
}

static void layout(struct uui_filedialog *fd, int cw, int ch) {
    fd->cw = cw;
    fd->ch = ch;
    int pad = pad8();

    // --- the one bar -----------------------------------------------------
    int nw, nth, tw, tth, ph;
    natural(fd, W_NAV, &nw, &nth);
    natural(fd, W_TOOLS, &tw, &tth);
    natural(fd, W_PATH, 0, &ph);
    ph += ugfx_px(4);
    int bh = (nth > ph ? nth : ph) + 2 * pad;
    fd->bar_h = bh;
    place(fd, W_NAV, pad, (bh - nth) / 2, nw, nth);
    int rx = cw - tw - pad;
    place(fd, W_TOOLS, rx, (bh - tth) / 2, tw, tth);
    int px = pad + nw + pad / 2, pw = rx - pad - px;
    place(fd, W_PATH, px, (bh - ph) / 2, pw, ph);
    fd->items[W_PATH].hidden = fd->searching;
    fd->items[W_SEARCH].hidden = !fd->searching;
    int sx, sw;
    search_rect(fd, &sx, &sw);
    place(fd, W_SEARCH, sx, (bh - ph) / 2, sw, ph);

    // --- the foot, from the bottom up -----------------------------------
    int m = pad + ugfx_px(4), gap = pad;
    int okw, okh, cnw, cnh, fh, th;
    natural(fd, W_OK, &okw, &okh);
    natural(fd, W_CANCEL, &cnw, &cnh);
    if (cnw > okw) okw = cnw;   // one width, as a dialog's answers are
    if (okh < cnh) okh = cnh;
    okw += 2 * pad;
    natural(fd, W_NAME, 0, &fh);
    natural(fd, W_TYPE, 0, &th);
    int types = !fd->items[W_TYPE].hidden;
    int foot_h = m + fh + (types ? gap + th : 0) + gap + okh + m;
    int fy = ch - foot_h;
    fd->foot_y = fy;
    // Both captions one width, so the two fields line up (a form layout).
    int lw = ugfx_text_width("Files of type:") + ugfx_char_w();
    int y = fy + m;
    place(fd, W_NAMELABEL, m, y, lw, fh);
    place(fd, W_NAME, m + lw, y, cw - 2 * m - lw, fh);
    y += fh + gap;
    if (types) {
        place(fd, W_TYPELABEL, m, y, lw, th);
        place(fd, W_TYPE, m + lw, y, cw - 2 * m - lw, th);
        y += th + gap;
    }
    place(fd, W_CANCEL, cw - m - okw, y, okw, okh);
    place(fd, W_OK, cw - m - okw - gap - okw, y, okw, okh);

    // --- the places column and the listing between them -----------------
    int side = side_width(fd, cw);
    fd->side_w = side;
    place(fd, W_PLACES, 0, bh, side, fy - bh);
    int lx = side + 1;
    // The strip under the listing -- what the last change did, and Undo.
    int nh = 0;
    if (!fd->items[W_NOTE].hidden) {
        int uw, uh;
        natural(fd, W_UNDO, &uw, &uh);
        nh = uh + ugfx_px(8);
        int ux = cw - pad - uw;
        if (!fd->items[W_UNDO].hidden) place(fd, W_UNDO, ux, fy - nh + (nh - uh) / 2, uw, uh);
        else ux = cw;
        place(fd, W_NOTE, lx + pad, fy - nh, ux - pad - lx - pad, nh);
    }
    fd->note_h = nh;
    place(fd, W_VIEW, lx, bh, cw - lx, fy - nh - bh);

    uui_menubar_set_geometry(&fd->menu, 0, 0, 0, 0);
    uui_menubar_set_bounds(&fd->menu, 0, 0, cw, ch);
    uui_dialog_set_bounds(&fd->ask, 0, 0, cw, ch);
}

// The grounds the widgets are drawn over: the bar and the listing on the
// plain ground, the column and the foot on the chrome grey, one hairline
// between each; the search's capsule and its icon while it is up.
static uint32_t bar_line(void)    { return ugfx_blend(UTHEME_PANEL_BG, UTHEME_TEXT, 16); }
static uint32_t chrome_line(void) { return ugfx_blend(UTHEME_CHROME, ugfx_rgb(0, 0, 0), 34); }

static void on_draw(struct uapp_window *w, struct uapp_draw *d) {
    struct uui_filedialog *fd = (struct uui_filedialog *)uapp_window_state(w);
    if (!fd) return;
    struct ugfx_surface *s = d->surface;
    layout(fd, s->w, s->h);
    int cw = s->w, bh = fd->bar_h, fy = fd->foot_y;
    ugfx_fill_rect(s, 0, 0, cw, bh, UTHEME_PANEL_BG);
    ugfx_fill_rect(s, 0, bh - 1, cw, 1, bar_line());
    ugfx_fill_rect(s, fd->side_w + 1, bh, cw - fd->side_w - 1, fy - bh, UTHEME_PANEL_BG);
    ugfx_fill_rect(s, fd->side_w, bh, 1, fy - bh, chrome_line());
    ugfx_fill_rect(s, 0, fy, cw, s->h - fy, UTHEME_CHROME);
    ugfx_fill_rect(s, 0, fy, cw, 1, chrome_line());
    if (fd->searching) {
        const struct uui_pathbar *p = &fd->path;
        uint32_t bg = uui_pathbar_capsule_bg();
        if (fd->search.active) {
            uui_fill_round_rect(s, p->x, p->y, p->w, p->h, UUI_CAPSULE, UTHEME_ACCENT);
            uui_fill_round_rect(s, p->x + 2, p->y + 2, p->w - 4, p->h - 4, UUI_CAPSULE, bg);
        } else {
            uui_fill_round_rect(s, p->x, p->y, p->w, p->h, UUI_CAPSULE, bg);
        }
        fd->search.bg = bg;
        const struct uimg *ico = icon_get("tb-find", ugfx_char_h());
        if (ico)
            ugfx_blit_tinted(s, p->x + p->h / 3, p->y + (p->h - ico->h) / 2, ico->w, ico->h, ico->px,
                             ico->w, uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED));
    }
}

// EVERY CHANGE IS LAID OUT AT ONCE, not at the next paint: a note strip
// shown, the search up, the type row -- the layout log reports a frame's
// geometry, and a hit test before the paint would aim at the old rects.
static void redraw(struct uapp_window *w) {
    struct uui_filedialog *fd = (struct uui_filedialog *)uapp_window_state(w);
    if (fd && fd->cw > 0) layout(fd, fd->cw, fd->ch);
    uapp_window_redraw(w);
}

// --- the window's callbacks --------------------------------------------

// Resized: laid out at the new size now, before the frame's report.
static void on_resize(struct uapp_window *w, int width, int height) {
    struct uui_filedialog *fd = (struct uui_filedialog *)uapp_window_state(w);
    if (fd) layout(fd, width, height);
    uapp_window_redraw(w);
}

// A press moved the focus to what was pressed: the router names the child,
// not the container, so nothing else does this -- and typing after
// clicking the list would otherwise go to the name field.
static void focus_on(struct uui_filedialog *fd, int which) {
    uui_focus_set(&fd->focus, which);
    if (which != FOCUS_NAME) uui_textbox_set_active(&fd->name, 0);
    if (which != FOCUS_SEARCH) uui_textbox_set_active(&fd->search, 0);
}

// ENTER IN THE PLACES COLUMN OR THE SEARCH FIELD is theirs, not the dialog's
// answer: taken here (so the window's default_button does not fire), it
// hands the keyboard to the listing -- Explorer's navigation pane, GNOME's
// search. Their ops are the widgets' own with this key in front; the flag
// says to on_widget() which key the report was.
static struct uui_widget_ops g_places_ops, g_search_ops;
static int g_enter_taken;

static int places_key(void *w, int key, unsigned mods) {
    if (key == '\n' || key == '\r') { g_enter_taken = 1; return 1; }
    return uui_tree_ops.key(w, key, mods);
}

static int search_key(void *w, int key, unsigned mods) {
    if (key == '\n' || key == '\r') { g_enter_taken = 1; return 1; }
    return uui_textbox_focus_ops.key(w, key, mods);
}

// A places row chosen (a click, or the arrows): list it. A pinned folder
// deleted since the column was built leaves the listing where it was and
// the column loses the row.
static void goto_place(struct uui_filedialog *fd) {
    int node = uui_tree_selected_id(&fd->tree);
    int row = node >= 0 && node < fd->node_n ? fd->place_of[node] : -1;
    if (row < 0 || row >= fd->places.count) return;
    const char *to = fd->places.row[row].path;
    if (!strcmp(to, uui_fileview_dir(&fd->view))) return;
    char *dest = strdup(to), *was = strdup(uui_fileview_dir(&fd->view));
    if (dest && !uui_fileview_set_dir(&fd->view, dest)) {
        if (was) uui_fileview_set_dir(&fd->view, was);
        build_places(fd);
    }
    free(dest);
    free(was);
    if (fd->mode != UUI_FILEDIALOG_SAVE) uui_textbox_set_text(&fd->name, "");
    sync_places(fd);
}

static void on_widget(struct uapp_window *w, int id, int reason) {
    struct uui_filedialog *fd = (struct uui_filedialog *)uapp_window_state(w);
    if (!fd) return;

    switch (id) {
    case ID_NAV:
        run_command(fd, uui_toolbar_take_code(&fd->nav));
        break;
    case ID_TOOLS:
        run_command(fd, uui_toolbar_take_code(&fd->tools));
        break;
    case ID_CTX: {
        int code = uui_menubar_take_code(&fd->menu);
        if (!uui_menubar_is_open(&fd->menu) && fd->focus.current < 0)
            uui_focus_set(&fd->focus, FOCUS_VIEW);
        if (code > 0) run_command(fd, code);
        break;
    }
    case ID_ASK: {
        int code = uui_dialog_take_code(&fd->ask);
        if (code > 0) {
            uui_dialog_close(&fd->ask);
            ask_answer(fd, code);
        }
        break;
    }
    case ID_PLACES:
        // NOT ON A HOVER OR THE WHEEL: motion reaches every widget, and a
        // pointer resting over the column must not re-list the folder and
        // wipe the typed name. A click and the arrows move the selection.
        if (reason == UUI_REASON_PRESS) focus_on(fd, FOCUS_PLACES);
        if (reason == UUI_REASON_RELEASE || reason == UUI_REASON_KEY) goto_place(fd);
        if (reason == UUI_REASON_KEY && g_enter_taken) focus_on(fd, FOCUS_VIEW);
        g_enter_taken = 0;
        break;
    case ID_PATH: {
        // A segment, or a typed path (relative to the listing). One that
        // is not a folder leaves the field up, holding what was typed.
        if (reason == UUI_REASON_KEY) fd->swallow_key = 1;
        if (reason == UUI_REASON_PRESS && uui_pathbar_is_editing(&fd->path))
            focus_on(fd, FOCUS_PATH);
        char *to = uui_pathbar_take(&fd->path);
        if (!to) break;
        struct sys_stat st;
        char point[POINT_MAX];
        int addr = unetmount_is_address(to), refused = 0;
        if (addr) {
            refused = (fd->no_mount ? unetmount_find_address : unetmount_open_address)(to, point, sizeof point) != 0;
            if (!refused) build_places(fd);
        }
        char *full = refused ? 0 : upath_resolve(uui_fileview_dir(&fd->view), addr ? point : to);
        if (full && sys_stat(full, &st) == 0 && st.is_dir) {
            uui_fileview_set_dir(&fd->view, full);
            uui_pathbar_set_path(&fd->path, uui_fileview_dir(&fd->view));
            sync_places(fd);
            focus_on(fd, FOCUS_VIEW);
        }
        free(full);
        free(to);
        break;
    }
    case ID_SEARCH:
        if (reason == UUI_REASON_PRESS) focus_on(fd, FOCUS_SEARCH);
        apply_query(fd);
        if (reason == UUI_REASON_KEY && g_enter_taken) {
            focus_on(fd, FOCUS_VIEW);
            if (!uui_fileview_selected_name(&fd->view) && uui_fileview_row_count(&fd->view) > 0)
                uui_fileview_key(&fd->view, KEY_HOME, 0);
        }
        g_enter_taken = 0;
        break;
    case ID_VIEW:
        if (reason == UUI_REASON_PRESS) focus_on(fd, FOCUS_VIEW);
        break;
    case ID_NAME:
        if (reason == UUI_REASON_PRESS) focus_on(fd, FOCUS_NAME);
        break;
    case ID_TYPE:
        // THE LISTING FOLLOWS THE COMBO. Re-listed on every report the
        // widget makes rather than only on a release: a dropdown commits
        // from the keyboard too, and a chooser showing the wrong set
        // until the next click is worse than one that re-lists twice.
        if (reason == UUI_REASON_PRESS) focus_on(fd, FOCUS_TYPE);
        apply_filter(fd);
        if (fd->mode == UUI_FILEDIALOG_SAVE) retype_name(fd);
        break;
    default:
        break;
    }
    rename_poll(fd);
    // NOT FOR A KEY: the toolkit reports a key the listing took BEFORE
    // on_key hears it, and on_key must still see that the field had it.
    if (reason != UUI_REASON_KEY) fd->was_renaming = uui_fileview_renaming(&fd->view);
    redraw(w);
}

// OK (a click, or Enter through the window's default_button) and Cancel.
static void on_action(struct uapp_window *w, int code) {
    struct uui_filedialog *fd = (struct uui_filedialog *)uapp_window_state(w);
    if (!fd) return;
    if (code == ID_OK) {
        // AN ENTER THAT WAS SOMEBODY ELSE'S reaches here too: the open
        // menu's (its row runs), the in-place rename's (it ended the name,
        // and answers nothing) and the question's. (The places column and
        // the search field take theirs: places_key(), search_key().)
        if (uui_menubar_is_open(&fd->menu)) { on_key(w, '\n', 0); return; }
        int was = fd->was_renaming;
        rename_poll(fd);
        fd->was_renaming = uui_fileview_renaming(&fd->view);
        if (was || fd->was_renaming || uui_dialog_is_open(&fd->ask)) { redraw(w); return; }
        if (commit(fd)) return;
    }
    if (code == ID_CANCEL) { finish(fd, 0); return; }
    if (code == ID_UNDO) undo_delete(fd);
    redraw(w);
}

static void on_key(struct uapp_window *w, int key, unsigned mods) {
    struct uui_filedialog *fd = (struct uui_filedialog *)uapp_window_state(w);
    if (!fd) return;
    // THE OPEN MENU HAS THE KEYS -- arrows, Enter, Esc -- as in every
    // app here (uui_menubar_key()). The focus was parked when it opened,
    // so the listing behind it did not move or open anything first.
    if (uui_menubar_is_open(&fd->menu)) {
        int code = 0;
        if (key == '\t') uui_menubar_close(&fd->menu);   // Tab moved the focus: let it go
        else uui_menubar_key(&fd->menu, key, &code);
        if (!uui_menubar_is_open(&fd->menu)) {
            uui_focus_set(&fd->focus, FOCUS_VIEW);
            if (code > 0) run_command(fd, code);
        }
        redraw(w);
        return;
    }
    // THE NAME BEING EDITED IN THE LISTING had this key: its Enter kept
    // the name and its Esc dropped it, and neither answers the dialog.
    // So did an open menu or question, whose keys the router gave them.
    int was = fd->was_renaming;
    rename_poll(fd);
    fd->was_renaming = uui_fileview_renaming(&fd->view);
    if (was || uui_dialog_is_open(&fd->ask)) {
        redraw(w);
        return;
    }
    if ((mods & KEY_MOD_ALT) && (key == KEY_ARROW_LEFT || key == KEY_ARROW_RIGHT)) {
        go(fd, key == KEY_ARROW_LEFT ? -1 : 1);
        redraw(w);
        return;
    }
    if ((mods & KEY_MOD_ALT) && key == KEY_ARROW_UP) {
        run_command(fd, CMD_UP);
        redraw(w);
        return;
    }
    if (key == 0x0E && (mods & KEY_MOD_CTRL) && (mods & KEY_MOD_SHIFT)) {   // Ctrl+Shift+N
        new_folder(fd);
        redraw(w);
        return;
    }
    // Ctrl+F searches, Ctrl+H shows the dot-files, F5 lists again -- the
    // File Manager's keys.
    if ((mods & KEY_MOD_CTRL) && (key == 0x06 || key == 'h')) {
        // Ctrl+F puts the keyboard in the search field (opening it); the
        // bar's button is the one that toggles it shut.
        if (key == 0x06) search_open(fd);
        else run_command(fd, CMD_HIDDEN);
        redraw(w);
        return;
    }
    if (key == KEY_F5) {
        run_command(fd, CMD_REFRESH);
        redraw(w);
        return;
    }
    // F2 and Del are the LISTING's: in the name field, Del deletes text.
    if (fd->focus.current == FOCUS_VIEW && (key == KEY_F2 || key == KEY_DELETE)) {
        if (key == KEY_F2) run_command(fd, CMD_RENAME);
        else delete_selected(fd, (mods & KEY_MOD_SHIFT) != 0);
        redraw(w);
        return;
    }
    // ESCAPE CANCELS, in a dialog, on every system there is (Enter, the
    // other answer, is the window's default_button) -- unless the
    // breadcrumb was being typed in, whose Esc closed the field, or a
    // search is up, which Esc ends first (GNOME's).
    if (fd->swallow_key) { fd->swallow_key = 0; redraw(w); return; }
    if (key == 0x1B && fd->searching) { search_close(fd); redraw(w); return; }
    if (key == 0x1B) { finish(fd, 0); return; }
    redraw(w);
}

// THE PRESS MOVES THE SELECTION FIRST, Explorer's rule: a menu acting
// on a row other than the one pointed at deletes the wrong file. The
// release opens the menu.
static void on_button(struct uapp_window *w, int x, int y, unsigned buttons, int up) {
    struct uui_filedialog *fd = (struct uui_filedialog *)uapp_window_state(w);
    if (!fd) return;
    // THE THUMB BUTTONS ARE BACK AND FORWARD, the one nearer the thumb's
    // rest going back -- Explorer's, Dolphin's, every browser's. On the
    // press; the release that follows is nobody's.
    if (!up && (buttons & (WIN_MOUSE_BTN_SIDE | WIN_MOUSE_BTN_EXTRA))) {
        fd->menu_armed = 0;
        if (!uui_dialog_is_open(&fd->ask) && !uui_menubar_is_open(&fd->menu) &&
            !uui_fileview_renaming(&fd->view))
            go(fd, (buttons & WIN_MOUSE_BTN_SIDE) ? -1 : 1);
        redraw(w);
        return;
    }
    if (!up && !(buttons & 0x2)) return;
    if (!up) {
        fd->menu_armed = !uui_dialog_is_open(&fd->ask) && uui_fileview_ops.hit(&fd->view, x, y);
        if (fd->menu_armed) {
            uui_fileview_finish_rename(&fd->view);
            rename_poll(fd);
            fd->was_renaming = 0;
            // Below the rows is the FOLDER's menu, so nothing stays selected.
            if (uui_fileview_row_at(&fd->view, x, y) < 0) uui_fileview_select_none(&fd->view);
            else uui_fileview_select_at(&fd->view, x, y);
            uui_focus_set(&fd->focus, FOCUS_VIEW);
            uui_textbox_set_active(&fd->name, 0);
        }
        redraw(w);
        return;
    }
    if (!fd->menu_armed) return;
    fd->menu_armed = 0;
    // On a row is "the press selected one under the pointer": the
    // selection after select_at() is the row there, or none.
    int on_row = uui_fileview_selected_name(&fd->view) != 0;
    ctx_build(fd, on_row);
    char rows[200] = "";
    for (int i = 0; i < fd->menu_count; i++) {
        size_t l = strlen(rows);
        snprintf(rows + l, sizeof rows - l, "%s%s", i ? "|" : "",
                 fd->menu_rows[i].label ? fd->menu_rows[i].label : "-");
    }
    ulogf("filedialog: ctxmenu rows %s\n", rows);
    uui_menubar_set_bounds(&fd->menu, 0, 0, fd->cw, fd->ch);
    uui_menubar_open_at(&fd->menu, fd->menu_rows, fd->menu_count, x, y);
    uui_focus_set(&fd->focus, -1);   // parked: on_key gives the menu its keys
    redraw(w);
}

// WHAT THE WIDGET WALK CANNOT SAY: which directory is listed and which
// type row is selected. Reported HERE rather than from uui_fileview's
// describe op, where it would cost every fileview in the tree two log
// lines a frame -- the File Manager has two panes, and its own test
// reads the same serial console the log goes out on.
static void log_layout(struct uapp_window *w) {
    struct uui_filedialog *fd = (struct uui_filedialog *)uapp_window_state(w);
    if (!fd) return;
    uapp_logf_layout("filedialog: layout view.dir %s\n", uui_fileview_dir(&fd->view));
    // Quoted, so an EMPTY field is a visible fact rather than a line
    // that looks truncated -- which is the state a test asserting the
    // name survived a hover has to tell apart from no line at all.
    uapp_logf_layout("filedialog: layout name.text \"%s\"\n",
                     uui_textbox_text(&fd->name));
    uapp_logf_layout("filedialog: layout view.rows %d\n", uui_fileview_row_count(&fd->view));
    // The selected row and where it is (details view), so a test can
    // right-click the row it means rather than guess the row height.
    const struct uui_table *t = &fd->view.table;
    const char *sel = uui_fileview_selected_name(&fd->view);
    int vr = t->selected >= 0 ? uui_table_view_row(t, t->selected) - t->top : 0;
    uapp_logf_layout("filedialog: layout view.selected \"%s\" %d %d %d %d\n", sel ? sel : "",
                     t->x, t->y + uui_table_header_h(t) + vr * uui_table_row_h(t), t->w,
                     uui_table_row_h(t));
    uapp_logf_layout("filedialog: layout note \"%s\" undo %d\n", fd->note_text, fd->can_undo);
    uapp_logf_layout("filedialog: layout renaming %d ctx %d ask %d\n",
                     uui_fileview_renaming(&fd->view), uui_menubar_is_open(&fd->menu),
                     uui_dialog_is_open(&fd->ask));
    if (fd->filter_count)
        uapp_logf_layout("filedialog: layout type.selected %d\n",
                         uui_dropdown_selected(&fd->type));
    // The one bar's ground and its buttons by name, the view's mode, the
    // search and the dot-files' state, and each places row with its path,
    // so a test aims at "the row for /x" and "the New folder button".
    uapp_logf_layout("filedialog: layout onebar 0 0 %d %d\n", fd->cw, fd->bar_h);
    static const char *const tool_name[] = { [CMD_SEARCH] = "search", [CMD_NEW_FOLDER] = "mkdir",
                                             [CMD_ICONS] = "grid", [CMD_DETAILS] = "list" };
    int x, y, bw, bh;
    for (int i = 0; uui_toolbar_item_rect(&fd->tools, i, &x, &y, &bw, &bh) && i < fd->tools.count; i++) {
        int c = fd->tools.items[i].code;
        if (c > 0 && c < (int)(sizeof tool_name / sizeof tool_name[0]) && tool_name[c])
            uapp_logf_layout("filedialog: layout tool.%s %d %d %d %d\n", tool_name[c], x, y, bw, bh);
    }
    uapp_logf_layout("filedialog: layout view.mode %s\n",
                     fd->view.mode == UUI_FILEVIEW_ICONS ? "icons" : "details");
    uapp_logf_layout("filedialog: layout search %d \"%s\" hidden %d\n", fd->searching,
                     g_query ? g_query : "", fd->show_hidden);
    // Every row, scrolled ones too (y above the column), so a scroll is seen as row 0 moving up.
    int n = uui_tree_visible_count(&fd->tree), rh = uui_tree_row_h(&fd->tree);
    for (int r = 0; r < n; r++) {
        int node = uui_tree_node_at_row(&fd->tree, r);
        if (node < 0 || node >= fd->node_n) break;
        int row = fd->place_of[node];
        uapp_logf_layout("filedialog: layout places.row %d %d %d %d %d %s\n", r, fd->tree.x,
                         fd->tree.y + (r - fd->tree.top) * rh, fd->tree.w, rh,
                         row >= 0 ? fd->places.row[row].path : "-");
    }
}

static void on_close(struct uapp_window *w) {
    struct uui_filedialog *fd = (struct uui_filedialog *)uapp_window_state(w);
    if (fd) finish(fd, 0);
    else uapp_window_close(w);
}

// --- the fileview's callbacks ------------------------------------------

static void view_select(void *ctx, const char *path, int is_dir) {
    struct uui_filedialog *fd = (struct uui_filedialog *)ctx;
    if (fd->mode == UUI_FILEDIALOG_FOLDER) {     // the row is the answer now, not a path typed before it
        uui_textbox_set_text(&fd->name, "");
        return;
    }
    if (is_dir) return;
    // THE SELECTED NAME LANDS IN THE FIELD, which is what makes saving
    // over an existing file one click. The BASENAME, because the field
    // is relative to the listing.
    if (path) uui_textbox_set_text(&fd->name, k_path_basename(path));
}

static void view_open(void *ctx, const char *path) {
    struct uui_filedialog *fd = (struct uui_filedialog *)ctx;
    // A double click (or Enter) on a FILE is the commit. A directory
    // never reaches here -- the widget descends into those itself.
    if (fd->mode == UUI_FILEDIALOG_FOLDER) return;
    finish(fd, path);
}

static void view_dir_changed(void *ctx, const char *dir) {
    struct uui_filedialog *fd = (struct uui_filedialog *)ctx;
    (void)dir;
    set_note(fd, "", 0);   // the strip was about the folder left
    // EVERY CHANGE IS RECORDED HERE, by result: Places, the breadcrumb,
    // Up and a double click all end in set_dir(), which reports here.
    if (!fd->replaying) unavhist_record(&fd->hist, uui_fileview_dir(&fd->view));
    // A SEARCH IS THE FOLDER'S: going elsewhere ends it, and the new
    // folder, listed through it, is listed again whole.
    if (fd->searching) {
        fd->searching = 0;
        if (fd->focus.current == FOCUS_SEARCH) uui_focus_set(&fd->focus, FOCUS_VIEW);
        uui_textbox_set_active(&fd->search, 0);
        free(g_query);
        g_query = 0;
        uui_fileview_reload(&fd->view);
    }
    sync_places(fd);
}

// --- opening -----------------------------------------------------------

void uui_filedialog_close_window(struct uui_filedialog *fd) {
    if (!fd || !fd->win) return;
    struct uapp_window *w = fd->win;
    fd->win = 0;
    drop_undo(fd);
    uui_fileview_free(&fd->view);       // its listing is the view's own, grown to the folder
    uui_pathbar_free(&fd->path);
    uui_places_free(&fd->places);
    unavhist_init(&fd->hist);           // frees the Back/Forward paths
    free_ops(fd);
    free(g_query);
    g_query = 0;
    if (g_open == fd) g_open = 0;
    uapp_window_close(w);
    uui_textbox_release(&fd->name);   // its path-sized text: init frees nothing
    uui_textbox_release(&fd->search);
}

int uui_filedialog_by_ext(void *ctx, const char *dir, const struct ulist_entry *e) {
    (void)dir;
    const char *ext = ctx;
    size_t n = strlen(e->name), k = ext ? strlen(ext) : 0;
    return e->is_dir || (k && n > k && !strcasecmp(e->name + n - k, ext));
}

int uui_filedialog_is_open(const struct uui_filedialog *fd) {
    return fd && fd->win && uapp_window_is_open(fd->win);
}

struct uapp_window *uui_filedialog_open(struct uapp *a, struct uui_filedialog *fd,
                                         const struct uui_filedialog_opts *opts,
                                         void (*on_done)(void *ctx, const char *path),
                                         void *ctx) {
    if (!a || !fd || !opts) return 0;
    if (fd->win) return 0;   // modal: one at a time

    fd->on_done = on_done;
    fd->ctx = ctx;
    fd->mode = opts->mode;
    fd->no_mount = opts->no_mount;
    fd->show_hidden = opts->show_hidden;
    fd->searching = 0;
    fd->swallow_key = 0;
    free(g_query);
    g_query = 0;
    uapp_display_name(a, fd->app, sizeof fd->app);

    const char *deflt = opts->mode == UUI_FILEDIALOG_SAVE   ? "Save File"
                      : opts->mode == UUI_FILEDIALOG_FOLDER ? "Choose Folder"
                                                            : "Open File";
    strlcpy(fd->title, opts->title && opts->title[0] ? opts->title : deflt, sizeof fd->title);

    // --- the one bar ---------------------------------------------------
    uui_toolbar_init(&fd->nav, g_nav_items, (int)(sizeof g_nav_items / sizeof g_nav_items[0]));
    fd->nav.item_flags = tool_flags;
    fd->nav.edgeless = fd->nav.round = 1;   // part of the one bar, not a strip of its own
    if (opts->mode == UUI_FILEDIALOG_OPEN)
        uui_toolbar_init(&fd->tools, g_tool_items_open,
                         (int)(sizeof g_tool_items_open / sizeof g_tool_items_open[0]));
    else
        uui_toolbar_init(&fd->tools, g_tool_items, (int)(sizeof g_tool_items / sizeof g_tool_items[0]));
    fd->tools.item_flags = tool_flags;
    fd->tools.edgeless = fd->tools.round = 1;
    fd->tools.accent_latch = 1;   // the switch's current half, and search while it is up
    uui_pathbar_init(&fd->path, "System", "drive");
    fd->path.capsule = 1;
    // In the home folder the crumbs start at a Home chip, as the File Manager's.
    fd->path.home = udir_home();
    fd->path.home_icon = "place-home";
    fd->path.home_label = "Home";
    uui_textbox_init(&fd->search, "");
    fd->search.frameless = fd->search.bare = 1;

    // --- the places column --------------------------------------------
    uui_tree_init(&fd->tree, 0, 0, 10, 10, fd->nodes, 0);
    uui_places_tree_look(&fd->tree);
    fd->node_n = 0;
    build_places(fd);

    // --- the listing ---------------------------------------------------
    uui_fileview_init(&fd->view, 0, 0, 10, 10);
    uui_fileview_set_mode(&fd->view, UUI_FILEVIEW_DETAILS);
    fd->view.no_up = 1;                  // Up is Backspace, Alt+Up and the path, the File Manager's way
    fd->view.dim_dotfiles = 1;           // drawn only when shown
    fd->view.table.ring_rows_only = 1;   // no frame round the listing, the column's hairline parts them
    fd->filters = opts->filters;
    fd->filter_count = opts->filter_count > UUI_FILEDIALOG_FILTERS
                           ? UUI_FILEDIALOG_FILTERS : opts->filter_count;
    if (fd->filter_count < 0) fd->filter_count = 0;
    for (int i = 0; i < fd->filter_count; i++)
        fd->type_labels[i] = fd->filters[i].label;
    uui_dropdown_init(&fd->type, 0, 0, 10, 10, fd->type_labels, fd->filter_count);
    if (opts->filter_index > 0 && opts->filter_index < fd->filter_count)
        fd->type.list.selected = opts->filter_index;
    uui_fileview_set_filter(&fd->view, filter_gate, fd);
    fd->view.on_select = view_select;
    fd->view.on_open = view_open;
    fd->view.on_dir_changed = view_dir_changed;
    fd->view.ctx = fd;
    unavhist_init(&fd->hist);
    fd->replaying = 0;
    fd->undone = 0;
    fd->undone_n = 0;
    fd->ops = 0;
    fd->op_n = 0;
    fd->can_undo = 0;
    fd->note_text[0] = '\0';
    // Unnamed, it opens in the person's own folder ($HOME), as Windows'
    // and GNOME's do -- `/` is root's, and a bare name saved there is
    // refused once file permissions are enforced (users stage C).
    const char *start = (opts->start_dir && opts->start_dir[0]) ? opts->start_dir : udir_home();
    if (!uui_fileview_set_dir(&fd->view, start)) uui_fileview_set_dir(&fd->view, "/");

    // --- the foot ------------------------------------------------------
    // In the folder mode the field starts empty: a path typed there is the
    // answer, else the selected row, else the folder being listed.
    uui_label_init(&fd->name_label, opts->mode == UUI_FILEDIALOG_FOLDER ? "Folder:" : "File name:");
    uui_label_init(&fd->type_label, "Files of type:");
    // A path may be typed, not only a name.
    uui_textbox_init_max(&fd->name, opts->initial_name ? opts->initial_name : "", UUI_TEXTBOX_PATH_MAX);
    uui_label_init(&fd->note, fd->note_text);
    uui_button_init(&fd->undo, 0, 0, 0, 0, "Undo", UUI_ROLE(control_bg), UUI_ROLE(text), ID_UNDO);
    uui_menubar_init(&fd->menu, 0, 0);   // no bar: a context menu (ui/uui_menubar.h)
    fd->menu.item_flags = ctx_flags;
    fd->menu_armed = 0;
    uui_dialog_init(&fd->ask);
    fd->was_renaming = 0;

    const char *ok_label = opts->mode == UUI_FILEDIALOG_SAVE   ? "Save"
                         : opts->mode == UUI_FILEDIALOG_FOLDER ? "Choose"
                                                               : "Open";
    uui_button_init(&fd->ok, 0, 0, 0, 0, ok_label, UUI_ROLE(accent), UUI_ROLE(accent_text), ID_OK);
    uui_button_init(&fd->cancel, 0, 0, 0, 0, "Cancel", UUI_ROLE(control_bg), UUI_ROLE(text), ID_CANCEL);

    // --- the widgets, in drawing order (layout() places them) ----------
    struct uui_item *it = fd->items;
    it[W_NAV]    = (struct uui_item){ .ops = &uui_toolbar_ops, .widget = &fd->nav, .id = ID_NAV, .name = "nav" };
    it[W_PATH]   = (struct uui_item){ .ops = &uui_pathbar_ops, .widget = &fd->path, .id = ID_PATH, .name = "path" };
    it[W_SEARCH] = (struct uui_item){ .ops = &uui_textbox_ops, .widget = &fd->search, .id = ID_SEARCH,
                                      .name = "search", .hidden = 1 };
    it[W_TOOLS]  = (struct uui_item){ .ops = &uui_toolbar_ops, .widget = &fd->tools, .id = ID_TOOLS,
                                      .name = "tools" };
    g_places_ops = uui_tree_ops;
    g_places_ops.key = places_key;
    g_search_ops = uui_textbox_focus_ops;
    g_search_ops.key = search_key;
    g_enter_taken = 0;
    it[W_PLACES] = (struct uui_item){ .ops = &g_places_ops, .widget = &fd->tree, .id = ID_PLACES,
                                      .name = "places" };
    it[W_VIEW]   = (struct uui_item){ .ops = &uui_fileview_ops, .widget = &fd->view, .id = ID_VIEW,
                                      .name = "view" };
    it[W_NOTE]   = (struct uui_item){ .ops = &uui_label_ops, .widget = &fd->note, .name = "note" };
    it[W_UNDO]   = (struct uui_item){ .ops = &uui_button_ops, .widget = &fd->undo, .id = ID_UNDO,
                                      .name = "undo" };
    it[W_NAMELABEL] = (struct uui_item){ .ops = &uui_label_ops, .widget = &fd->name_label,
                                         .name = "namelabel" };
    it[W_NAME]   = (struct uui_item){ .ops = &uui_textbox_ops, .widget = &fd->name, .id = ID_NAME,
                                      .name = "name" };
    // THE TYPE ROW IS HIDDEN WHEN THERE ARE NO FILTERS rather than
    // absent: a combo with nothing in it is a control that reads as
    // broken, and an app that opens anything has no types to offer.
    it[W_TYPELABEL] = (struct uui_item){ .ops = &uui_label_ops, .widget = &fd->type_label,
                                         .name = "typelabel", .hidden = fd->filter_count == 0 };
    it[W_TYPE]   = (struct uui_item){ .ops = &uui_dropdown_ops, .widget = &fd->type, .id = ID_TYPE,
                                      .name = "type", .hidden = fd->filter_count == 0 };
    it[W_OK]     = (struct uui_item){ .ops = &uui_button_ops, .widget = &fd->ok, .id = ID_OK, .name = "ok" };
    it[W_CANCEL] = (struct uui_item){ .ops = &uui_button_ops, .widget = &fd->cancel, .id = ID_CANCEL,
                                      .name = "cancel" };
    // THE OVERLAYS COME LAST: the question is a modal over the window, so
    // it is the last of all (ui/uui_dialog.h).
    it[W_MENU]   = (struct uui_item){ .ops = &uui_menubar_ops, .widget = &fd->menu, .id = ID_CTX,
                                      .name = "ctxmenu" };
    it[W_ASK]    = (struct uui_item){ .ops = &uui_dialog_ops, .widget = &fd->ask, .id = ID_ASK, .name = "ask" };
    set_note(fd, "", 0);

    // Tab order: the bar first, then the column and the list, then the
    // foot. The list is what opens focused -- it is what the user came to
    // use -- and Save's name field, which is typed as often as chosen. A
    // hidden widget (the path while searching, the search otherwise, the
    // type row without filters) is passed over: its item is its "page".
    fd->focusables[FOCUS_NAV]    = (struct uui_focusable){ &fd->nav, &uui_toolbar_ops };
    fd->focusables[FOCUS_PATH]   = (struct uui_focusable){ &fd->path, &uui_pathbar_ops };
    fd->focusables[FOCUS_SEARCH] = (struct uui_focusable){ &fd->search, &g_search_ops };
    fd->focusables[FOCUS_TOOLS]  = (struct uui_focusable){ &fd->tools, &uui_toolbar_ops };
    fd->focusables[FOCUS_PLACES] = (struct uui_focusable){ &fd->tree, &g_places_ops };
    fd->focusables[FOCUS_VIEW]   = (struct uui_focusable){ &fd->view, &uui_fileview_ops };
    fd->focusables[FOCUS_NAME]   = (struct uui_focusable){ &fd->name, &uui_textbox_focus_ops };
    fd->focusables[FOCUS_TYPE]   = (struct uui_focusable){ &fd->type, &uui_dropdown_ops };
    static const struct uui_item *pages[FOCUS_COUNT];
    pages[FOCUS_PATH] = &it[W_PATH];
    pages[FOCUS_SEARCH] = &it[W_SEARCH];
    pages[FOCUS_TYPE] = &it[W_TYPE];
    uui_focus_init(&fd->focus, fd->focusables, FOCUS_COUNT);
    fd->focus.page = pages;
    uui_focus_set(&fd->focus, opts->mode == UUI_FILEDIALOG_SAVE ? FOCUS_NAME : FOCUS_VIEW);

    // --- the window ----------------------------------------------------
    //
    // FONT-DERIVED, like every size here (docs/gui-guidelines.md): wide
    // enough for the places column and a details view with the Modified
    // column, tall enough for the places and the System drive (more scroll)
    // yet inside a 720-line screen at 125% -- and RESIZABLE, down to where the
    // bar, the column and the foot still fit whole.
    int w = ugfx_char_w() * 64;
    int h = ugfx_char_h() * 31;
    layout(fd, w, h);

    struct uapp_window_desc d = {
        .title = fd->title,
        .w = w, .h = h,
        .min_w = ugfx_char_w() * 44, .min_h = ugfx_char_h() * 20,
        .flags = UAPP_WIN_MODAL | UAPP_WIN_RESIZABLE,
        .widgets = fd->items,
        .widget_count = W_COUNT,
        .focus = &fd->focus,
        .state = fd,
        .on_widget = on_widget,
        .on_action = on_action,
        .on_key = on_key,
        .on_close = on_close,
        .on_button = on_button,
        .on_resize = on_resize,
        .on_draw = on_draw,
        // Enter commits, in the name field and anywhere else no control
        // keeps it (ui/uapp.h); on_action sorts out whose Enter it was.
        .default_button = &fd->ok,
        // ONE PREFIX FOR EVERY APP'S CHOOSER, because it is one widget:
        // a test that can drive Notepad's Open can drive the Image
        // Viewer's without learning a second vocabulary.
        .log_prefix = "filedialog",
        .on_log_layout = log_layout,
    };
    // BEFORE the window opens: its first frame asks tool_flags() what is latched.
    g_open = fd;
    fd->win = uapp_window_open(a, &d);
    if (!fd->win) {
        g_open = 0;
        return 0;
    }
    sync_places(fd);
    return fd->win;
}
