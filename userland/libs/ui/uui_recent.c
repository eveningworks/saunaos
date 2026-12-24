// uui_recent -- see ui/uui_recent.h.
#include "ui/uui_recent.h"
#include "ui/uui_stdcmd.h"
#include "ui/ugfx.h"
#include "base/urecent.h"
#include "base/ufiletype.h"
#include "base/upath.h"
#include "base/ugrow.h"
#include "base/ulog.h"
#include "kpath.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ELLIPSIS "\xE2\x80\xA6"

static void files_free(struct uui_recent *r) {
    for (int i = 0; i < r->nfile; i++) {
        free(r->files[i].path);
        free(r->files[i].folder);
    }
    r->nfile = 0;
}

// The folder as a person reads it, kept to about 32 characters: a long
// one loses folders from the LEFT ("…/letters/2026"), as the end says
// where the file is.
static char *folder_of(const char *path) {
    char *dir = upath_dirname(path), *t = dir ? upath_tilde(dir) : NULL;
    free(dir);
    if (!t) return NULL;
    int limit = ugfx_char_advance('n') * 32;
    if (ugfx_text_width(t) <= limit) return t;
    const char *tail = strrchr(t, '/');
    for (const char *p = strchr(t + 1, '/'); p; p = strchr(p + 1, '/'))
        if (ugfx_text_width(ELLIPSIS) + ugfx_text_width(p) <= limit) { tail = p; break; }
    size_t cap = sizeof ELLIPSIS + (tail ? strlen(tail) : 0);
    char *e = tail ? malloc(cap) : NULL;
    if (!e) return t;
    snprintf(e, cap, "%s%s", ELLIPSIS, tail);
    free(t);
    return e;
}

// The submenu from `files`, and every row that opens it pointed at it.
// NEVER EMPTY: a submenu with no rows is drawn as a plain row, and the
// open level it sits in was measured with its arrow.
static void rebuild(struct uui_recent *r) {
    int n = 0;
    if (r->nfile == 0) {
        r->rows[n++] = (struct uui_menu_item){ .label = "No recent files", .code = UUI_CMD_RECENT_NONE };
    } else {
        for (int i = 0; i < r->nfile; i++)
            r->rows[n++] = (struct uui_menu_item){
                .label = k_path_basename(r->files[i].path), .accel = r->files[i].folder,
                .code = UUI_CMD_RECENT_0 + i, .icon = ufiletype_icon(r->files[i].path, 0),
                .style = UUI_MIS_NOTE,
            };
        r->rows[n++] = (struct uui_menu_item){ 0 };   // UUI_MENU_SEP
        r->rows[n++] = (struct uui_menu_item){ .label = "Clear list", .code = UUI_CMD_RECENT_CLEAR };
    }
    r->nrow = n;
    for (int i = 0; i < r->nattached; i++) {
        r->attached[i]->sub = r->rows;
        r->attached[i]->sub_count = n;
    }
}

// Rows for `max` files, a separator and Clear list.
static int reserve(struct uui_recent *r) {
    int want = r->max + 2;
    if (want < 1) want = 1;
    if (!UGROW(r->rows, r->row_cap, want)) return 0;
    if (r->max > 0 && !UGROW(r->files, r->file_cap, r->max)) return 0;
    return 1;
}

void uui_recent_init(struct uui_recent *r, const char *app, int max) {
    memset(r, 0, sizeof *r);
    r->app = strdup(app ? app : "?");
    uui_recent_set_max(r, max);
}

void uui_recent_fini(struct uui_recent *r) {
    files_free(r);
    for (int i = 0; i < r->nattached; i++) {
        r->attached[i]->sub = NULL;
        r->attached[i]->sub_count = 0;
    }
    free(r->files);
    free(r->rows);
    free(r->attached);
    free(r->app);
    memset(r, 0, sizeof *r);
}

void uui_recent_set_max(struct uui_recent *r, int max) {
    if (max < 0) max = 0;
    if (max > UUI_RECENT_ROWS_MAX) {
        ulogf("recent: %s asked for %d rows; %d are reserved\n", r->app, max, UUI_RECENT_ROWS_MAX);
        max = UUI_RECENT_ROWS_MAX;
    }
    int was = r->max;
    r->max = max;
    if (!reserve(r)) {   // out of memory: keep what fits
        r->max = was < max ? was : max;
        ulogf("recent: out of memory for %d rows\n", max);
    }
    while (r->nfile > r->max) {
        r->nfile--;
        free(r->files[r->nfile].path);
        free(r->files[r->nfile].folder);
    }
    if (r->max > was) r->fresh = 0;   // more rows than were read
    if (r->rows) rebuild(r);
}

int uui_recent_attach(struct uui_recent *r, struct uui_menu_item *row) {
    if (!r->rows || !UGROW(r->attached, r->attached_cap, r->nattached + 1)) return 0;
    r->attached[r->nattached++] = row;
    row->code = UUI_CMD_RECENT;
    rebuild(r);
    return 1;
}

// Reads the app's files again; 1 when the list was read.
static int reread(struct uui_recent *r, int force) {
    struct sys_stat st;
    int ok = sys_stat(urecent_file(), &st) == 0;
    int same = ok == r->seen_ok && (!ok || (st.ino == r->seen.ino && st.size == r->seen.size &&
                                            !memcmp(&st.modified, &r->seen.modified, sizeof st.modified)));
    if (r->fresh && same && !force) return 0;
    r->seen_ok = ok;
    if (ok) r->seen = st;
    r->fresh = 1;
    files_free(r);
    if (r->max <= 0 || !r->files) { rebuild(r); return 1; }
    struct urecent_item *items = malloc(sizeof *items * (size_t)r->max);
    int n = items ? urecent_list_of(r->app, items, r->max) : 0;
    for (int i = 0; i < n; i++) {
        char *folder = folder_of(items[i].path);
        if (!folder) { free(items[i].path); continue; }
        r->files[r->nfile++] = (struct uui_recent_file){ items[i].path, folder };
        items[i].path = NULL;
    }
    urecent_list_free(items, n);
    free(items);
    rebuild(r);
    return 1;
}

void uui_recent_about_to_show(struct uui_recent *r, int code) {
    if (!r->rows) return;
    int gone = 0;
    // THE SUBMENU ITSELF: a file deleted since leaves no trace in the list's
    // file, so its rows are checked -- the next older file takes its place.
    if (code == UUI_CMD_RECENT)
        for (int i = 0; i < r->nfile && !gone; i++) {
            struct sys_stat st;
            gone = sys_stat(r->files[i].path, &st) != 0;
        }
    reread(r, gone);
}

int uui_recent_flags(const struct uui_recent *r, int code, unsigned *flags) {
    if (code == UUI_CMD_RECENT) { *flags = r->nfile ? 0 : UUI_MI_DISABLED; return 1; }
    if (code == UUI_CMD_RECENT_NONE) { *flags = UUI_MI_DISABLED; return 1; }
    if (code == UUI_CMD_RECENT_CLEAR || (code >= UUI_CMD_RECENT_0 && code < UUI_CMD_RECENT_0 + UUI_RECENT_ROWS_MAX)) {
        *flags = 0;
        return 1;
    }
    return 0;
}

const char *uui_recent_path(const struct uui_recent *r, int code) {
    int i = code - UUI_CMD_RECENT_0;
    return code >= UUI_CMD_RECENT_0 && i < r->nfile ? r->files[i].path : NULL;
}

void uui_recent_add(struct uui_recent *r, const char *path) {
    if (r->max <= 0 || !path) return;   // remembering nothing, here or system-wide
    int e = urecent_add(path, r->app);
    if (e) ulogf("recent: %s: could not record %s (%d)\n", r->app, path, e);
    r->fresh = 0;   // read when a menu next opens
}

void uui_recent_clear(struct uui_recent *r) {
    int e = urecent_forget_app(r->app);
    ulogf("recent: %s: list cleared%s\n", r->app, e ? " -- the system list could not be rewritten" : "");
    files_free(r);
    r->fresh = 0;
    if (r->rows) rebuild(r);
}

int uui_recent_command(struct uui_recent *r, int code) {
    if (code != UUI_CMD_RECENT_CLEAR) return 0;
    uui_recent_clear(r);
    return 1;
}

int uui_recent_count(const struct uui_recent *r) { return r->nfile; }
