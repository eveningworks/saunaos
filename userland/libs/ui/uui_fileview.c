// fileview -- a directory listing, as a widget. See ui/uui_fileview.h.
#include "ui/uui_fileview_internal.h"
#include "ui/uui_fileview_desk.h"
#include <time.h>
#include <caltime.h>    // cal_rtc_to_epoch -- Group by date
#include "ui/uui_widget.h"
#include "rt/sys.h"     // sys_ticks()
#include "ui/uui_anim.h" // uui_wheel_step_px()
#include "kpath.h"      // k_path_join/_dirname -- the KERNEL's, linked into ring 3
#include "base/human.h"  // human_size()
#include "base/udate.h"  // the Modified column, in the locale's spelling
#include "media/icon_cache.h" // icon_get() -- the icons view's artwork
#include "base/ufiletype.h"  // a row's type, in words and as an icon
#include "base/ufind.h"      // the size bands, shared with search
#include "base/icon_grid.h"      // cell math, shared with the desktop
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "base/ulistdir.h" // a whole listing, paged
#include "base/ugrow.h"
#include "base/upath.h"
#include "base/ulog.h"
#include "keyboard.h"   // KEY_* codes, as delivered by WIN_EV_KEY
#include "ui/uui_label.h" // uui_label_wrap_next -- the icon caption
#include "media/uclip.h"     // the drag slot -- a drag that leaves the window
#include "ui/uui_route.h" // UUI_NOWHERE -- a drag_over's leave
#include "base/udclick.h"   // the double-click time
#include "ui/uui_sectionpage.h" // the head: a page over the grid

// Column indices in DETAILS mode. LIST mode declares only the first.
// Dolphin's order, and chosen for how it NARROWS: a pane too narrow for
// every column drops them from the end -- Type, then Modified -- so the
// name keeps its room and no column's index ever moves (the sort key IS
// the index; see uui_fileview_set_sort).
#define FV_COL_NAME 0
#define FV_COL_SIZE 1
#define FV_COL_TIME 2
#define FV_COL_TYPE 3

// Widths in CHARACTERS, per docs/gui-guidelines.md -- font-derived, so
// the whole view reflows when the font size changes. Name stretches.
static const struct uui_table_column fv_cols_details[] = {
    { "Name",     0,  UUI_TALIGN_LEFT  },
    { "Size",     9,  UUI_TALIGN_RIGHT },
    // Room for the widest region's "12/31/2026 12:59 PM" (base/udate.h).
    { "Modified", 20, UUI_TALIGN_LEFT  },
    { "Type",     13, UUI_TALIGN_LEFT  },
};
#define FV_NAME_MIN_CHARS 16   // the name column is never squeezed below this

// How many of `cols` fit `w`: all of them, or fewer from the end --
// the name, first, keeps at least FV_NAME_MIN_CHARS.
static int fv_fit_cols(const struct uui_table_column *cols, int count, int w) {
    int per = ugfx_char_advance('0');
    if (per <= 0) per = ugfx_char_w();
    int n = count, fixed = 0;
    for (int i = 1; i < count; i++) fixed += cols[i].width_chars;
    while (n > 2 && w < (fixed + FV_NAME_MIN_CHARS) * per) {
        n--;
        fixed -= cols[n].width_chars;
    }
    return n;
}

static int fv_fit_columns(int w) { return fv_fit_cols(fv_cols_details, 4, w); }
static const struct uui_table_column fv_cols_list[] = {
    { "Name", 0, UUI_TALIGN_LEFT },
};

// --- the row model ----------------------------------------------------
//
// Row 0 is a SYNTHETIC ".." whenever the view is below the root; the
// real entries follow. It is not in `entries` because it is not a
// directory entry -- the filesystem never reported it, and a caller
// asking for the selected path must not be handed the parent.

static int fv_entry_index(const struct uui_fileview *fv, int row) {
    return fv->has_up ? row - 1 : row;
}

const struct ulist_entry *fv_entry(const struct uui_fileview *fv, int row) {
    int i = fv_entry_index(fv, row);
    if (i < 0 || i >= fv->count) return 0;
    return &fv->entries[i];
}

static int fv_is_up_row(const struct uui_fileview *fv, int row) {
    return fv->has_up && row == 0;
}

// Never NULL: "/" when the directory could not be had.
const char *fv_dir(const struct uui_fileview *fv) { return fv->dir ? fv->dir : "/"; }

// An entry's real path, allocated: the source's answer in a virtual
// folder, else the directory joined with its name. NULL out of memory.
char *fv_entry_path(const struct uui_fileview *fv, const struct ulist_entry *e) {
    if (fv->src) return fv->src->path(fv->src->ctx, (int)(e - fv->entries));
    return upath_join(fv_dir(fv), e->name);
}

// `*field` becomes `s`'s copy, or stays as it was (0) out of memory.
static int fv_set_str(char **field, const char *s) {
    if (upath_set(field, s)) return 1;
    ulogf("uui_fileview: out of memory keeping a path\n");
    return 0;
}

static void ic_reveal(struct uui_fileview *fv); // icons mode, below
static void fv_head_drop(struct uui_fileview *fv);
static void fv_details_cols(struct uui_fileview *fv);
static void fv_apply_groups(struct uui_fileview *fv);
static void ic_clamp(struct uui_fileview *fv);   // ...and its range check

int uui_fileview_row_count(const struct uui_fileview *fv) {
    return fv->count + (fv->has_up ? 1 : 0);
}

int uui_fileview_count(const struct uui_fileview *fv) { return fv->count; }
const char *uui_fileview_dir(const struct uui_fileview *fv) { return fv_dir(fv); }

unsigned long long uui_fileview_total_bytes(const struct uui_fileview *fv) {
    unsigned long long n = 0;
    for (int i = 0; i < fv->count; i++)
        if (!fv->entries[i].is_dir) n += fv->entries[i].size;
    return n;
}

// --- ordering ---------------------------------------------------------
//
// THE GROUPS ARE PRE-MULTIPLIED BY THE SORT DIRECTION, AND THAT IS NOT A
// TRICK FOR ITS OWN SAKE. uui_table multiplies whatever this returns by
// `sort_dir` (uui_table.c's order_rebuild), which is exactly right for
// comparing two files and exactly wrong for ".." and for directories:
// those lead the list under EVERY sort, as they do in Explorer, Finder
// and every commander. Multiplying the group difference by `sort_dir`
// here means the table's own multiplication cancels it back out, so the
// groups hold while the rows within them reverse.
//
// The alternative -- sorting the array with dirsort() and giving the
// table no comparator -- costs the click-to-sort header, and would put
// a second ordering beside the one base/dirsort.h exists to keep single.
// A folder's counted size, or -1 (not counted, or nobody counts them).
static long long fv_dir_bytes(const struct uui_fileview *fv, const struct ulist_entry *e) {
    char *p = fv->dirsize ? fv_entry_path(fv, e) : 0;
    long long n = p ? fv->dirsize(fv->dirsize_ctx, p) : -1;
    free(p);
    return n;
}

static int fv_group(const struct uui_fileview *fv, int row) {
    if (fv_is_up_row(fv, row)) return 0;
    const struct ulist_entry *e = fv_entry(fv, row);
    if (!e) return 3;
    return e->is_dir ? 1 : 2;
}

// Which dirsort key a column sorts by, and whether ASCENDING has to
// negate it. dirsort's directions are coreutils' (`ls -S` largest
// first, `ls -t` newest first); a table header's up-arrow means
// smallest and oldest first. Negating here rather than adding a third
// convention keeps the comparison itself in one place (base/dirsort.h).
static enum dirsort_key fv_col_key(int col, int *out_negate) {
    switch (col) {
    case FV_COL_SIZE: *out_negate = 1; return DIRSORT_SIZE;
    case FV_COL_TIME: *out_negate = 1; return DIRSORT_TIME;
    default:          *out_negate = 0; return DIRSORT_NAME;
    }
}

static int fv_compare(void *ctx, int row_a, int row_b, int col) {
    struct uui_fileview *fv = (struct uui_fileview *)ctx;
    int dir = fv->table.sort_dir ? fv->table.sort_dir : 1;

    int ga = fv_group(fv, row_a), gb = fv_group(fv, row_b);
    if (ga != gb) return fv->head_sorted ? ga - gb : (ga - gb) * dir;   // the head's tiles lead

    const struct ulist_entry *a = fv_entry(fv, row_a);
    const struct ulist_entry *b = fv_entry(fv, row_b);
    if (!a || !b) return 0;

    if (fv->src && col > 0) {
        int ia = (int)(a - fv->entries), ib = (int)(b - fv->entries);
        if (fv->src->compare) return fv->src->compare(fv->src->ctx, ia, ib, col);
        char ta[64], tb[64];
        fv->src->cell(fv->src->ctx, ia, col, ta, sizeof ta);
        fv->src->cell(fv->src->ctx, ib, col, tb, sizeof tb);
        return strcmp(ta, tb);
    }

    int negate = 0;
    enum dirsort_key key = fv_col_key(col, &negate);
    // A directory has no meaningful size (SYS_LISTDIR reports 0), so
    // sorting directories by it would order them arbitrarily where the
    // name order is the only one a reader can predict.
    if (key == DIRSORT_SIZE && a->is_dir && b->is_dir) {
        // ...unless they are counted: then by the count, an uncounted
        // folder as the smallest.
        long long sa = fv_dir_bytes(fv, a), sb = fv_dir_bytes(fv, b);
        if (fv->dirsize && (sa >= 0 || sb >= 0)) return -(sa < sb ? -1 : sa > sb);
        key = DIRSORT_NAME;
    }

    if (col == FV_COL_TYPE) {
        int r = strcmp(ufiletype_name(a->name, a->is_dir), ufiletype_name(b->name, b->is_dir));
        if (r) return r;
    }
    int r = dirsort_cmp(a, b, key);
    if (negate && key != DIRSORT_NAME) r = -r;
    return r;
}

// --- cells ------------------------------------------------------------

// The name as SHOWN (base/ufiletype.h).
void fv_display_name(const struct uui_fileview *fv, const struct ulist_entry *e,
                            char *out, int cap) {
    ufiletype_display_name(e->name, e->is_dir, fv->hide_ext, out, cap);
}

static void fv_cell(void *ctx, int row, int col, char *out, int cap) {
    const struct uui_fileview *fv = (const struct uui_fileview *)ctx;

    if (fv_is_up_row(fv, row)) {
        // Nothing but the name: a size or a date against ".." would be
        // a fact about a row that is not a file.
        if (col == FV_COL_NAME) snprintf(out, (size_t)cap, "..");
        else out[0] = '\0';
        return;
    }

    const struct ulist_entry *e = fv_entry(fv, row);
    if (!e) { out[0] = '\0'; return; }
    if (fv->src && col > 0) {
        fv->src->cell(fv->src->ctx, (int)(e - fv->entries), col, out, cap);
        return;
    }

    switch (col) {
    case FV_COL_NAME:
        // Bare: the row's icon says which rows are folders.
        fv_display_name(fv, e, out, cap);
        break;
    case FV_COL_TYPE:
        snprintf(out, (size_t)cap, "%s", ufiletype_name(e->name, e->is_dir));
        break;
    case FV_COL_SIZE:
        // A folder has no size of its own (SYS_LISTDIR reports 0), and
        // a blank says so better than a zero -- unless the app counts
        // them, and then "..." until its count arrives.
        if (e->is_dir) {
            long long b = fv_dir_bytes(fv, e);
            if (b >= 0) human_size(out, (unsigned long)cap, (unsigned long long)b);
            else if (fv->dirsize) snprintf(out, (size_t)cap, "...");
            else out[0] = '\0';
        } else {
            human_size(out, (unsigned long)cap, e->size);
        }
        break;
    case FV_COL_TIME: {
        // Zeroed when the kernel's per-entry stat failed
        // (syscall_abi.h), and a "00-00 00:00" is a worse answer than
        // an empty cell.
        if (!e->modified.year && !e->modified.month && !e->modified.day) {
            out[0] = '\0';
            break;
        }
        udate_format(out, (unsigned long)cap, &e->modified, UDATE_DATE | UDATE_TIME);
        break;
    }
    default:
        out[0] = '\0';
        break;
    }
}

// An entry's icon name: its source's word for it, or its type's.
const char *fv_icon_name(const struct uui_fileview *fv, const struct ulist_entry *e) {
    const char *ic = fv->src && fv->src->icon ? fv->src->icon(fv->src->ctx, (int)(e - fv->entries)) : 0;
    return ic ? ic : ufiletype_icon(e->name, e->is_dir);
}

// The row's type icon, before its name: the table asks, the icon cache
// answers (a lookup, never a decode).
static const struct uimg *fv_icon(void *ctx, int row, int px) {
    const struct uui_fileview *fv = (const struct uui_fileview *)ctx;
    if (fv_is_up_row(fv, row)) return icon_get("folder", px);
    const struct ulist_entry *e = fv_entry(fv, row);
    return e ? icon_get(fv_icon_name(fv, e), px) : 0;
}

// --- marks ------------------------------------------------------------

int uui_fileview_is_marked(const struct uui_fileview *fv, int row) {
    if (row < 0 || row >= uui_fileview_row_count(fv)) return 0;
    if (fv_is_up_row(fv, row)) return 0;
    if (row / 32 >= fv->mark_words) return 0;
    return (fv->marks[row / 32] >> (row % 32)) & 1u;
}

int uui_fileview_toggle_mark(struct uui_fileview *fv, int row) {
    if (row < 0 || row >= uui_fileview_row_count(fv)) return 0;
    if (fv_is_up_row(fv, row) || row / 32 >= fv->mark_words) return 0;
    uint32_t bit = 1u << (row % 32);
    fv->mark_gen++;
    if (fv->marks[row / 32] & bit) {
        fv->marks[row / 32] &= ~bit;
        fv->mark_count--;
    } else {
        fv->marks[row / 32] |= bit;
        fv->mark_count++;
    }
    return 1;
}

int uui_fileview_mark_count(const struct uui_fileview *fv) { return fv->mark_count; }

void uui_fileview_clear_marks(struct uui_fileview *fv) {
    for (int i = 0; i < fv->mark_words; i++)
        fv->marks[i] = 0;
    fv->mark_count = 0;
    fv->mark_gen++;
}

// Row order, not selection order: an operation over a marked set should
// run top to bottom, which is the order the user can see.
// Resumes from the last lookup when it is still good and not past `n`.
static int fv_marked_row(const struct uui_fileview *cfv, int n) {
    struct uui_fileview *fv = (struct uui_fileview *)cfv;   // the seek cache alone
    int rows = uui_fileview_row_count(fv);
    int r = 0, k = n;
    if (fv->mark_seek_gen == fv->mark_gen && fv->mark_seek_rows == rows &&
        fv->mark_seek_n >= 0 && fv->mark_seek_n <= n) {
        r = fv->mark_seek_row;
        k = n - fv->mark_seek_n;
    }
    for (; r < rows; r++) {
        if (!uui_fileview_is_marked(fv, r)) continue;
        if (k-- == 0) {
            fv->mark_seek_gen = fv->mark_gen;
            fv->mark_seek_rows = rows;
            fv->mark_seek_n = n;
            fv->mark_seek_row = r;
            return r;
        }
    }
    return -1;
}

char *uui_fileview_marked_path(const struct uui_fileview *fv, int n) {
    const struct ulist_entry *e = fv_entry(fv, fv_marked_row(fv, n));
    return e ? fv_entry_path(fv, e) : 0;
}

int uui_fileview_marked_is_dir(const struct uui_fileview *fv, int n) {
    const struct ulist_entry *e = fv_entry(fv, fv_marked_row(fv, n));
    return e ? (int)e->is_dir : 0;
}

void uui_fileview_set_dimmed(struct uui_fileview *fv, int row, int on) {
    if (row < 0 || row >= fv->dim_words * 32) return;
    uint32_t bit = 1u << (row & 31);
    int was = (fv->dimmed[row >> 5] & bit) != 0;
    if (was == !!on) return;
    if (on) { fv->dimmed[row >> 5] |= bit;  fv->dim_count++; }
    else    { fv->dimmed[row >> 5] &= ~bit; fv->dim_count--; }
}

int uui_fileview_is_dimmed(const struct uui_fileview *fv, int row) {
    if (row < 0 || row >= fv->dim_words * 32) return 0;
    return (fv->dimmed[row >> 5] & (1u << (row & 31))) != 0;
}

void uui_fileview_clear_dimmed(struct uui_fileview *fv) {
    for (int i = 0; i < fv->dim_words; i++)
        fv->dimmed[i] = 0;
    fv->dim_count = 0;
}

int uui_fileview_row_of(const struct uui_fileview *fv, const char *name) {
    if (!name) return -1;
    for (int r = 0; r < uui_fileview_row_count(fv); r++) {
        const struct ulist_entry *e = fv_entry(fv, r);
        if (e && strcmp(e->name, name) == 0) return r;
    }
    return -1;
}

// Drawn faded: a staged cut, or a dot-file under dim_dotfiles.
int fv_faded(const struct uui_fileview *fv, int row) {
    if (uui_fileview_is_dimmed(fv, row)) return 1;
    if (!fv->dim_dotfiles || fv_is_up_row(fv, row)) return 0;
    const struct ulist_entry *e = fv_entry(fv, row);
    return e && e->name[0] == '.';
}

// Faded rows -- see uui_table_fade_fn.
static int fv_fade(void *ctx, int row) {
    return fv_faded((const struct uui_fileview *)ctx, row);
}

// The marked rows' own background. Selection and hover outrank it (see
// uui_table.h): a mark says what an operation will act on, and it must
// not hide where the keyboard is.
static uint32_t fv_tint(void *ctx, int row) {
    const struct uui_fileview *fv = (const struct uui_fileview *)ctx;
    return uui_fileview_is_marked(fv, row)
           ? UUI_COLOR(fv->mark_bg, uui_table_c_sel_bg(&fv->table)) : 0;
}

// --- listing ----------------------------------------------------------

void uui_fileview_free(struct uui_fileview *fv) {
    free(fv->entries);
    free(fv->marks);
    free(fv->dimmed);
    fv->entries = 0; fv->marks = fv->dimmed = 0;
    fv->cap = fv->count = fv->mark_words = fv->dim_words = fv->mark_count = fv->dim_count = 0;
    rb_free(&fv->band);
    char **owned[] = { &fv->dir, &fv->drop_target, &fv->drag_label, &fv->drag_dir,
                       &fv->rename_from, &fv->rename_to };
    for (size_t i = 0; i < sizeof owned / sizeof owned[0]; i++) { free(*owned[i]); *owned[i] = 0; }
    fv->renaming = fv->rename_parked = 0;
}

// Room for `n` listing entries; 0 when there is no memory (the caller then keeps what it has).
static int fv_grow(struct uui_fileview *fv, int n) {
    if (n <= fv->cap) return 1;
    struct ulist_entry *g = realloc(fv->entries, sizeof *g * (size_t)n);
    if (!g) return 0;
    fv->entries = g;
    fv->cap = n;
    return 1;
}

// A bit per ROW in each bitmap, new words clear. Called once the listing is known, before any
// mark is put back.
static void fv_size_bits(struct uui_fileview *fv) {
    int words = (fv->count + 1 + 31) / 32;
    fv->mark_gen++;   // the rows changed
    if (words > fv->mark_words) {
        uint32_t *m = realloc(fv->marks, sizeof *m * (size_t)words);
        if (m) {
            memset(m + fv->mark_words, 0, sizeof *m * (size_t)(words - fv->mark_words));
            fv->marks = m;
            fv->mark_words = words;
        }
    }
    if (words > fv->dim_words) {
        uint32_t *d = realloc(fv->dimmed, sizeof *d * (size_t)words);
        if (d) {
            memset(d + fv->dim_words, 0, sizeof *d * (size_t)(words - fv->dim_words));
            fv->dimmed = d;
            fv->dim_words = words;
        }
    }
}

void uui_fileview_init(struct uui_fileview *fv, int x, int y, int w, int h) {
    memset(fv, 0, sizeof *fv);
    fv->anchor = -1;
    fv->press_row = -1;
    fv->drop_row = -2;
    fv->last_click_row = -1;
    fv->head_sec = -1;
    fv->navigable = 1;
    fv->dir = strdup("/");
    fv->mode = UUI_FILEVIEW_DETAILS;

    uui_table_init(&fv->table, x, y, w, h,
                    fv_cols_details, 4, fv_cell, fv);
    uui_table_set_icon(&fv->table, fv_icon);
    uui_table_set_compare(&fv->table, fv_compare);
    uui_table_set_tint(&fv->table, fv_tint);
    uui_table_set_fade(&fv->table, fv_fade);
    // Marked rows wear the SELECTION colour, as in Explorer and Dolphin:
    // a multi-selection is one selection with several rows, not a
    // second kind of highlight. The cursor row is told apart by its
    // focus ring, which is what the ring is for.
    // UNSET, not resolved here: this runs at construction, and taking
    // the colour now would freeze today's palette into every file view
    // ever built -- the exact thing the sentinel exists to stop.
    fv->mark_bg = UUI_COLOR_UNSET;
    uui_table_set_sort(&fv->table, FV_COL_NAME, 1);
    // Typing a letter seeks by NAME, in both modes. Stated rather than
    // left to the default, so a reordered column list moves it too.
    uui_table_set_seek_col(&fv->table, FV_COL_NAME);
}

// The enum IS the column order in details mode; stated so a reordered
// column list cannot silently re-map the menu.
_Static_assert(UUI_FILEVIEW_SORT_NAME == FV_COL_NAME && UUI_FILEVIEW_SORT_MODIFIED == FV_COL_TIME &&
               UUI_FILEVIEW_SORT_TYPE == FV_COL_TYPE && UUI_FILEVIEW_SORT_SIZE == FV_COL_SIZE,
               "the sort keys are the details columns");

// Sorting by a column a narrow pane is not showing is still sorting:
// the comparator reads the entries, not the drawn cells.
void uui_fileview_set_sort(struct uui_fileview *fv, enum uui_fileview_sort key, int dir) {
    int shown = fv->table.col_count;
    if (fv->table.cols == fv_cols_details) fv->table.col_count = 4;
    else if (fv->src && fv->table.cols == fv->src->cols) fv->table.col_count = fv->src->ncols;
    uui_table_set_sort(&fv->table, (int)key, dir);
    fv->table.col_count = shown;
}

enum uui_fileview_sort uui_fileview_sort(const struct uui_fileview *fv, int *dir) {
    if (dir) *dir = fv->table.sort_dir < 0 ? -1 : 1;
    return fv->table.sort_col >= 0 ? (enum uui_fileview_sort)fv->table.sort_col
                                   : UUI_FILEVIEW_SORT_NAME;
}

void uui_fileview_set_mode(struct uui_fileview *fv, enum uui_fileview_mode mode) {
    fv->mode = mode;
    if ((fv->src && fv->src->group) || fv->group_by) {
        fv_apply_groups(fv);
        uui_table_set_rows(&fv->table, uui_fileview_row_count(fv));
    }
    if (mode == UUI_FILEVIEW_ICONS) {
        // The table keeps its columns and sort: the grid displays the
        // same order, and switching back finds the header as it was.
        fv->icon_scroll = 0;
        uui_scrollanim_cancel(&fv->ic_anim);
        rb_clear(&fv->band);
        return;
    }
    if (mode == UUI_FILEVIEW_DESK) {
        rb_clear(&fv->band);
        dk_listed(fv);
        return;
    }
    if (mode == UUI_FILEVIEW_LIST) {
        fv->table.cols = fv_cols_list;
        fv->table.col_count = 1;
        uui_table_set_header(&fv->table, 0);
        // A one-column view has nothing to sort BY, so it stays on the
        // name -- not "unsorted", which would show the filesystem's own
        // walk order and differ from `ls` (base/dirsort.h's whole point).
        uui_table_set_sort(&fv->table, FV_COL_NAME, 1);
    } else {
        fv_details_cols(fv);
        uui_table_set_header(&fv->table, 1);
    }
}

void uui_fileview_set_navigable(struct uui_fileview *fv, int navigable) {
    fv->navigable = navigable ? 1 : 0;
}

void uui_fileview_set_filter(struct uui_fileview *fv,
                              uui_fileview_filter_fn fn, void *ctx) {
    fv->filter = fn;
    fv->filter_ctx = ctx;
}

void uui_fileview_set_badge(struct uui_fileview *fv, uui_fileview_badge_fn fn) {
    fv->badge = fn;
}

void uui_fileview_set_thumb(struct uui_fileview *fv,
                             uui_fileview_thumb_fn fn, void *ctx) {
    fv->thumb = fn;
    fv->thumb_ctx = ctx;
}

// Each row's share of the folder, on its Size cell.
static int fv_meter(void *ctx, int row, int col) {
    const struct uui_fileview *fv = (const struct uui_fileview *)ctx;
    if (!fv->dirsize || col != FV_COL_SIZE || !fv->sized_total) return -1;
    const struct ulist_entry *e = fv_entry(fv, row);
    if (!e) return -1;
    long long b = e->is_dir ? fv_dir_bytes(fv, e) : (long long)e->size;
    if (b < 0) return -1;
    return (int)((unsigned long long)b * 1000ull / fv->sized_total);
}

void uui_fileview_sizes_changed(struct uui_fileview *fv) {
    unsigned long long t = 0;
    for (int i = 0; i < fv->count; i++) {
        long long b = fv->entries[i].is_dir ? fv_dir_bytes(fv, &fv->entries[i])
                                            : (long long)fv->entries[i].size;
        if (b > 0) t += (unsigned long long)b;
    }
    fv->sized_total = t;
    uui_table_set_rows(&fv->table, uui_fileview_row_count(fv));   // re-sort by the new sizes
}

void uui_fileview_set_dirsize(struct uui_fileview *fv, uui_fileview_dirsize_fn fn, void *ctx) {
    fv->dirsize = fn;
    fv->dirsize_ctx = ctx;
    uui_table_set_meter(&fv->table, fn ? fv_meter : 0);
    uui_fileview_sizes_changed(fv);
}

void uui_fileview_set_resolver(struct uui_fileview *fv,
                                uui_fileview_resolve_fn fn, void *ctx) {
    fv->resolve = fn;
    fv->resolve_ctx = ctx;
}

const struct uui_fileview_source *uui_fileview_source(const struct uui_fileview *fv) {
    return fv->src;
}

// --- group by -----------------------------------------------------------
//
// The bands' numbers ARE their order (uui_table shows groups ascending,
// never re-sorted), so each list below is in the order a person reads it:
// newest first, smallest first, folders before files.

static int fv_has_src_groups(const struct uui_fileview *fv) {
    return fv->src && fv->src->group;
}

// Local calendar days since the epoch, ordered: equal on the same day.
static long fv_local_day(long long when, struct tm *out) {
    time_t t = (time_t)when;
    struct tm tm;
    localtime_r(&t, &tm);
    if (out) *out = tm;
    return (long)tm.tm_year * 366 + tm.tm_yday;
}

enum { AGE_TODAY, AGE_YESTERDAY, AGE_WEEK, AGE_MONTH, AGE_YEAR, AGE_OLDER };
static const char *const AGE_NAMES[] = {
    "Today", "Yesterday", "Earlier this week", "Earlier this month", "Earlier this year", "Older",
};

static int fv_age_group(const struct rtc_time *mod) {
    long long when = (long long)cal_rtc_to_epoch(mod), now = (long long)time(0);
    struct tm a, b;
    long dn = fv_local_day(now, &a), dw = fv_local_day(when, &b);
    if (dw >= dn) return AGE_TODAY;           // a clock ahead of ours is still today
    if (dw == dn - 1) return AGE_YESTERDAY;
    if (dn - dw < 7 && b.tm_wday < a.tm_wday) return AGE_WEEK;
    if (b.tm_year == a.tm_year && b.tm_mon == a.tm_mon) return AGE_MONTH;
    if (b.tm_year == a.tm_year) return AGE_YEAR;
    return AGE_OLDER;
}

// Type and size bands are ufiletype's and ufind's, so Group by and the
// search filters hold the same files under one name.
static int fv_kind_group(const struct ulist_entry *e) { return (int)ufiletype_kind(e->name, e->is_dir); }

// 0 is the folders' band; a file's is ufind's, UFIND_EMPTY onward.
static int fv_size_group(const struct ulist_entry *e) {
    return e->is_dir ? 0 : ufind_size_band(e->size);
}

static const char *const NAME_NAMES[] = { "0 - 9", "A - H", "I - P", "Q - Z", "Other" };

static int fv_name_group(const struct ulist_entry *e) {
    unsigned char c = (unsigned char)e->name[0];
    if (c >= 'a' && c <= 'z') c = (unsigned char)(c - 'a' + 'A');
    if (c >= '0' && c <= '9') return 0;
    if (c >= 'A' && c <= 'H') return 1;
    if (c >= 'I' && c <= 'P') return 2;
    if (c >= 'Q' && c <= 'Z') return 3;
    return 4;
}

// A row's group, in the table's row numbers: the source's own, or the
// chosen group-by's.
static int fv_group_of(void *ctx, int row) {
    const struct uui_fileview *fv = ctx;
    const struct ulist_entry *e = fv_entry(fv, row);
    if (!e) return 0;
    if (fv_has_src_groups(fv)) return fv->src->group(fv->src->ctx, (int)(e - fv->entries));
    switch (fv->group_by) {
    case UUI_FILEVIEW_GROUP_NAME:     return fv_name_group(e);
    case UUI_FILEVIEW_GROUP_MODIFIED: return fv_age_group(&e->modified);
    case UUI_FILEVIEW_GROUP_TYPE:     return fv_kind_group(e);
    case UUI_FILEVIEW_GROUP_SIZE:     return fv_size_group(e);
    default:                          return 0;
    }
}

static void fv_group_title(void *ctx, int g, char *out, int cap) {
    const struct uui_fileview *fv = ctx;
    out[0] = '\0';
    if (fv_has_src_groups(fv)) {
        if (fv->src->group_title) fv->src->group_title(fv->src->ctx, g, out, cap);
        return;
    }
    const char *const *names = 0;
    int n = 0;
    switch (fv->group_by) {
    case UUI_FILEVIEW_GROUP_NAME:     names = NAME_NAMES; n = (int)(sizeof NAME_NAMES / sizeof *NAME_NAMES); break;
    case UUI_FILEVIEW_GROUP_MODIFIED: names = AGE_NAMES;  n = (int)(sizeof AGE_NAMES / sizeof *AGE_NAMES); break;
    case UUI_FILEVIEW_GROUP_TYPE:
        snprintf(out, (size_t)cap, "%s", ufiletype_kind_name((enum ufiletype_kind)g));
        return;
    case UUI_FILEVIEW_GROUP_SIZE:
        snprintf(out, (size_t)cap, "%s", g == 0 ? "Folders" : ufind_size_name(g));
        return;
    default: break;
    }
    if (names && g >= 0 && g < n) snprintf(out, (size_t)cap, "%s", names[g]);
}

// Groups in the details view only: the icon grid walks the table's
// view rows, and a caption there would be a blank tile.
static void fv_apply_groups(struct uui_fileview *fv) {
    int on = fv->mode == UUI_FILEVIEW_DETAILS && (fv_has_src_groups(fv) || fv->group_by);
    uui_table_set_groups(&fv->table, on ? fv_group_of : 0, on ? fv_group_title : 0);
}

void uui_fileview_set_group(struct uui_fileview *fv, enum uui_fileview_group g) {
    if (fv->group_by == (int)g) return;
    fv->group_by = (int)g;
    fv_apply_groups(fv);
    uui_fileview_reload(fv);   // ".." comes and goes with it
}

// The details columns for the current listing: a source's, or the four.
// THE FOLDER'S COLUMN LAYOUT is the table's while the folder columns are,
// and kept aside in `cols_layout` while a virtual folder's are: the
// table's order, hidden set and widths are by index, and Recent's column
// 2 is not a folder's. Saved and loaded at the full four, whatever a
// narrow pane is showing.
static void fv_layout_save(struct uui_fileview *fv) {
    int shown = fv->table.col_count;
    fv->table.col_count = 4;
    uui_table_columns_save(&fv->table, fv->cols_layout, (int)sizeof fv->cols_layout);
    fv->table.col_count = shown;
}

static void fv_layout_load(struct uui_fileview *fv) {
    int shown = fv->table.col_count;
    fv->table.col_count = 4;
    uui_table_columns_reset(&fv->table);
    if (fv->cols_layout[0]) uui_table_columns_load(&fv->table, fv->cols_layout);
    fv->table.col_count = shown;
    fv->table.layout_changed = 0;
}

static void fv_details_cols(struct uui_fileview *fv) {
    int was_folder = fv->table.cols == fv_cols_details;
    if (fv->src) {
        if (was_folder && fv->columns_on) fv_layout_save(fv);
        fv->table.cols = fv->src->cols;
        fv->table.col_count = fv_fit_cols(fv->src->cols, fv->src->ncols, fv->table.w);
        uui_table_columns_reset(&fv->table);       // a virtual folder's, as declared
        fv->table.layout_changed = 0;
        uui_table_set_columns_mode(&fv->table, UUI_TABLE_COLS_FIXED);
    } else {
        fv->table.cols = fv_cols_details;
        fv->table.col_count = fv_fit_columns(fv->table.w);
        if (!was_folder) fv_layout_load(fv);
        uui_table_set_columns_mode(&fv->table, fv->columns_on ? UUI_TABLE_COLS_HEADER
                                                              : UUI_TABLE_COLS_FIXED);
    }
}

void uui_fileview_set_columns(struct uui_fileview *fv, int on) {
    fv->columns_on = on ? 1 : 0;
    if (fv->table.cols == fv_cols_details)
        uui_table_set_columns_mode(&fv->table, on ? UUI_TABLE_COLS_HEADER : UUI_TABLE_COLS_FIXED);
}

int uui_fileview_columns_save(const struct uui_fileview *fv, char *out, int cap) {
    if (fv->table.cols == fv_cols_details) fv_layout_save((struct uui_fileview *)fv);
    return snprintf(out, (size_t)cap, "%s", fv->cols_layout) < cap;
}

void uui_fileview_columns_load(struct uui_fileview *fv, const char *layout) {
    snprintf(fv->cols_layout, sizeof fv->cols_layout, "%s", layout ? layout : "");
    if (fv->table.cols == fv_cols_details) fv_layout_load(fv);
}

int uui_fileview_take_columns_changed(struct uui_fileview *fv) {
    return fv->table.cols == fv_cols_details && uui_table_take_layout_changed(&fv->table);
}

static int fv_at_root(const struct uui_fileview *fv) {
    return !strcmp(fv_dir(fv), "/");
}

// Defined below, beside the public wrapper -- see its comment on why
// `reveal` is an argument at all.
static int fv_select_name(struct uui_fileview *fv, const char *name, int reveal);

static int fv_path_cmp(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

// The row whose entry's real path is `path` becomes the selection. A
// directory's rows are its names, unique in it, so the name is enough there.
static int fv_select_path(struct uui_fileview *fv, const char *path) {
    if (!fv->src) return fv_select_name(fv, k_path_basename(path), 0);
    for (int r = 0; r < uui_fileview_row_count(fv); r++) {
        const struct ulist_entry *e = fv_entry(fv, r);
        char *p = e ? fv_entry_path(fv, e) : 0;
        int hit = p && !strcmp(p, path);
        free(p);
        if (hit) {
            fv->table.selected = r;
            return 1;
        }
    }
    return 0;
}

int uui_fileview_reload(struct uui_fileview *fv) { return uui_fileview_reload_with(fv, 0, 0); }

int uui_fileview_reload_with(struct uui_fileview *fv, struct ulist_entry *read, int nread) {
    // Remember the selected row's PATH, not the row: a reload can insert
    // or remove entries above it, and a row index would then point at a
    // different file with nothing to say it moved. Not the NAME either:
    // a search's results and Recent hold rows of one name from several
    // folders, and the name would snap the selection to the first.
    char *keep = uui_fileview_selected_path(fv);
    // NOTHING selected stays nothing: an empty-space click deselects,
    // and a refresh half a second later must not undo it.
    int had_none = fv->table.selected < 0;

    // THE MARKS SURVIVE BY PATH TOO. A mark names a ROW and the rows
    // are re-read, so the bitmap cannot be kept -- but the paths can,
    // and re-marking them is how Explorer and Dolphin keep a selection
    // across a refresh. Without this, any write anywhere on the volume
    // (the app's own config file included) had the next tick's reload
    // silently unmark everything -- which is what made "Insert marks
    // files" flaky for weeks. EVERY mark, grown to fit: an operation on
    // 300 marked files must not run on the 64 a reload kept. STATIC
    // scratch (heap paths, freed below), sorted to be searched; reload is
    // not re-entrant.
    static char **kept;
    static int kept_cap;
    int nkept = 0;
    if (fv->mark_count > 0 && !UGROW(kept, kept_cap, fv->mark_count))
        ulogf("uui_fileview: out of memory keeping %d marks\n", fv->mark_count);
    for (int n = 0; n < fv->mark_count && nkept < kept_cap; n++)
        if ((kept[nkept] = uui_fileview_marked_path(fv, n))) nkept++;
    if (nkept > 1) qsort(kept, (size_t)nkept, sizeof kept[0], fv_path_cmp);

    fv->count = 0;
    fv->failed = 0;
    uui_fileview_clear_marks(fv); // see uui_fileview.h -- a mark names a ROW
    uui_fileview_clear_dimmed(fv); // ...and so do the dim bits and the anchor
    fv->anchor = -1;
    rb_clear(&fv->band);           // its selection is those rows

    // A virtual folder, or a directory again: the columns follow, and a
    // sort on a column the new set lacks falls back to the name.
    const struct uui_fileview_source *was = fv->src;
    fv->src = fv->resolve ? fv->resolve(fv->resolve_ctx, fv_dir(fv)) : 0;
    if (fv->src != was) {
        if (fv->mode == UUI_FILEVIEW_DETAILS) fv_details_cols(fv);
        int ncols = fv->src ? fv->src->ncols : 4;
        if (fv->table.sort_col >= ncols || (was && was->sort_dir))
            uui_table_set_sort(&fv->table, FV_COL_NAME, 1);
        if (fv->src && fv->src->sort_dir)
            uui_table_set_sort(&fv->table, fv->src->sort_col, fv->src->sort_dir);
        fv_apply_groups(fv);
    }
    fv->has_up = !fv->src && fv->navigable && !fv->no_up && !fv_at_root(fv) && !fv->group_by;

    int n;
    if (fv->src) {
        free(read);
        // A virtual folder lists into the view's own array, which doubles until the answer
        // no longer fills it.
        fv_grow(fv, 256);
        for (;;) {
            n = fv->src->list(fv->src->ctx, fv_dir(fv), fv->entries, fv->cap);
            if (n < fv->cap) break;
            if (!fv_grow(fv, fv->cap * 2)) { fv->failed = 1; break; }   // out of memory: not "empty"
        }
    } else {
        struct ulist_entry *list = read;
        n = read ? nread : ulistdir(fv_dir(fv), &list);
        if (n >= 0) {
            free(fv->entries);
            fv->entries = list;
            fv->cap = n;
        }
    }
    if (n < 0) {
        // A directory that cannot be read is NOT an empty one, and a
        // caller conflating the two reports a missing path as empty
        // (wm_fs.h learned this first).
        fv->failed = 1;
        n = 0;
    }
    if (fv->filter && !fv->src) {
        int kept = 0;
        for (int i = 0; i < n; i++) {
            if (!fv->filter(fv->filter_ctx, fv_dir(fv), &fv->entries[i])) continue;
            if (kept != i) fv->entries[kept] = fv->entries[i];
            kept++;
        }
        n = kept;
    }
    fv->count = n;
    fv_size_bits(fv);

    // The table permutes; nothing sorts the array itself. set_rows()
    // rebuilds the order and clamps the scroll and the selection. The
    // groups are re-applied first: a group-by set before the first
    // listing has nothing else to reach the table through. The fields
    // only -- set_rows() is the one rebuild.
    int grouped = fv->mode == UUI_FILEVIEW_DETAILS && (fv_has_src_groups(fv) || fv->group_by);
    fv->table.group = grouped ? fv_group_of : 0;
    fv->table.group_title = grouped ? fv_group_title : 0;
    uui_table_set_rows(&fv->table, uui_fileview_row_count(fv));

    // NO REVEAL: this is a refresh, and the scroll offset is the
    // user's -- see fv_select_name().
    if (keep && fv_select_path(fv, keep)) {
        /* kept */
    } else if (had_none || fv->mode == UUI_FILEVIEW_DESK) {
        fv->table.selected = -1;
    } else {
        fv->table.selected = uui_fileview_row_count(fv) > 0
                              ? uui_table_source_row(&fv->table, 0) : -1;
    }
    free(keep);
    if (nkept) {
        for (int r = 0; r < uui_fileview_row_count(fv); r++) {
            const struct ulist_entry *e = fv_entry(fv, r);
            char *p = e ? fv_entry_path(fv, e) : 0;
            if (p && bsearch(&p, kept, (size_t)nkept, sizeof kept[0], fv_path_cmp))
                uui_fileview_toggle_mark(fv, r);
            free(p);
        }
        for (int i = 0; i < nkept; i++) free(kept[i]);
    }
    fv->last_click_row = -1;
    // **CLAMP, NOT REVEAL.** The grid may have shrunk under the offset,
    // so it has to be brought back into range -- but moving the view to
    // the SELECTION is what made a scrolled pane jump to the top on
    // every refresh, and a refresh happens on any write anywhere on the
    // volume. It only ever bit the icons view because it is the only
    // mode this line ran in, which is why /bin -- no thumbnails, no
    // cache writes -- did it too.
    if (fv->dirsize) uui_fileview_sizes_changed(fv);   // a new listing, a new total
    // The caller may attach or detach the page here, which moves the grid:
    // clamped after.
    if (fv->on_listed) fv->on_listed(fv->ctx);
    uui_fileview_head_layout(fv);
    if (fv->mode == UUI_FILEVIEW_ICONS) ic_clamp(fv);
    if (fv->mode == UUI_FILEVIEW_DESK) dk_listed(fv);
    return !fv->failed;
}

int uui_fileview_name_dir(struct uui_fileview *fv, const char *dir) { return fv_set_str(&fv->dir, dir); }

int uui_fileview_set_dir(struct uui_fileview *fv, const char *dir) {
    if (!dir || !dir[0]) return 0;
    // `dir` may BE fv->dir (or inside it): copied before the old goes.
    if (!fv_set_str(&fv->dir, dir)) return 0;
    fv->renaming = 0;
    // Nothing to keep across a directory CHANGE -- reload()'s
    // preserve-by-name is for a refresh of the same directory.
    fv->table.selected = -1;
    fv->table.top = 0;
    fv->icon_scroll = 0;
    uui_scrollanim_cancel(&fv->ic_anim);
    fv_head_drop(fv);
    int ok = uui_fileview_reload(fv);
    // A directory just entered starts on its first row (reload keeps
    // "nothing selected" only for a refresh of the same one), unless the
    // caller asked for Explorer's empty selection.
    if (!(fv->enter_unselected || fv->mode == UUI_FILEVIEW_DESK) && fv->table.selected < 0 && uui_fileview_row_count(fv) > 0)
        fv->table.selected = uui_table_source_row(&fv->table, 0);
    if (fv->on_dir_changed) fv->on_dir_changed(fv->ctx, fv_dir(fv));
    return ok;
}

int uui_fileview_up(struct uui_fileview *fv) {
    if (!fv->navigable || fv_at_root(fv)) return 0;

    // The directory being left, so it can be selected on arrival --
    // Backspace then Enter returns where you were, which is what every
    // file manager does and what makes Backspace safe to press.
    char *was = strdup(k_path_basename(fv_dir(fv)));
    char *parent = 0;
    if (fv->src)   // a virtual folder says where its Up goes, if anywhere
        parent = fv->src->up ? fv->src->up(fv->src->ctx, fv_dir(fv)) : 0;
    else
        parent = upath_dirname(fv_dir(fv));
    int ok = parent && was && uui_fileview_set_dir(fv, parent);
    if (ok && was[0]) uui_fileview_select_name(fv, was);
    free(parent);
    free(was);
    return ok;
}

// --- the selection ----------------------------------------------------

const struct ulist_entry *uui_fileview_selected_entry(const struct uui_fileview *fv) {
    if (fv_is_up_row(fv, fv->table.selected)) return 0;
    return fv_entry(fv, fv->table.selected);
}

const char *uui_fileview_selected_name(const struct uui_fileview *fv) {
    const struct ulist_entry *e = fv_entry(fv, fv->table.selected);
    return e ? e->name : 0;
}

int uui_fileview_selected_is_dir(const struct uui_fileview *fv) {
    const struct ulist_entry *e = fv_entry(fv, fv->table.selected);
    return e ? (int)e->is_dir : 0;
}

char *uui_fileview_selected_path(const struct uui_fileview *fv) {
    const struct ulist_entry *e = fv_entry(fv, fv->table.selected);
    if (!e) return 0; // nothing selected, or the ".." row -- see the header
    return fv_entry_path(fv, e);
}

// **A REFRESH MUST NOT MOVE THE VIEW, AND THAT IS WHY `reveal` IS AN
// ARGUMENT.** Restoring the selection after a reload and selecting a
// file because the user asked are the same search and opposite
// intentions: the second should scroll the file into sight, and the
// first must leave the scroll exactly where the user put it.
//
// Conflating them shipped as a file manager that scrolled itself back
// to the top every half second in any directory full of images. The
// loop: decoding a thumbnail WRITES it to ~/.cache/thumbnails, which
// bumps sys_fs_generation(), which has files.c's tick reload both
// panes, which restored the selection, which revealed it. Explorer and
// Dolphin both keep the offset across a refresh for this reason -- a
// live view the user cannot scroll is not a live view.
static int fv_select_name(struct uui_fileview *fv, const char *name, int reveal) {
    if (!name || !name[0]) return 0;
    for (int i = 0; i < fv->count; i++) {
        if (strcmp(fv->entries[i].name, name) != 0) continue;
        fv->table.selected = fv->has_up ? i + 1 : i;
        if (!reveal) return 1;
        // Scroll it into view: a selection the user cannot see is a
        // selection they will act on by accident.
        if (fv->mode == UUI_FILEVIEW_ICONS) { ic_reveal(fv); return 1; }
        int view = uui_table_view_row(&fv->table, fv->table.selected);
        int vis = uui_table_visible_rows(&fv->table);
        if (view >= 0) {
            if (view < fv->table.top) fv->table.top = view;
            else if (view >= fv->table.top + vis) fv->table.top = view - vis + 1;
        }
        return 1;
    }
    return 0;
}

int uui_fileview_select_name(struct uui_fileview *fv, const char *name) {
    return fv_select_name(fv, name, 1);
}

void uui_fileview_select_none(struct uui_fileview *fv) {
    fv->table.selected = -1;
    fv_head_drop(fv);
}

void fv_report_select(struct uui_fileview *fv) {
    if (!fv->on_select) return;
    char *p = uui_fileview_selected_path(fv);
    if (p) fv->on_select(fv->ctx, p, uui_fileview_selected_is_dir(fv));
    free(p);
}

int uui_fileview_activate(struct uui_fileview *fv) {
    int row = fv->table.selected;
    if (row < 0) return 0;

    if (fv_is_up_row(fv, row)) return uui_fileview_up(fv);

    const struct ulist_entry *e = fv_entry(fv, row);
    if (!e) return 0;

    if (e->is_dir && (fv->src ? fv->src->descends : fv->navigable)) {
        char *next = fv_entry_path(fv, e);
        int ok = next && uui_fileview_set_dir(fv, next);
        free(next);
        return ok;
    }
    // A desktop shows its one folder: another opens elsewhere, the app's to do.
    if (e->is_dir && !fv->src && fv->mode != UUI_FILEVIEW_DESK) return 0;

    if (fv->on_open) {
        char *p = fv_entry_path(fv, e);
        if (p) fv->on_open(fv->ctx, p);
        free(p);
    }
    return 1;
}

// --- icons mode -------------------------------------------------------
//
// The cell math is icon_grid.h's (the desktop's, compiled into ring 3);
// the artwork is icon_cache's "folder"/"file" at a font-derived size.
// Everything below speaks VIEW positions -- the table's sorted order --
// and converts through uui_table_source_row()/_view_row() at the edges,
// so selection, marks and sorting are ONE state across all three modes.

// The icon box: the app's `icon_px`, or two text lines.
static int ic_px(const struct uui_fileview *fv) {
    return fv->icon_px > 0 ? fv->icon_px : ugfx_char_h() * 2;
}
static int ic_pad(void)  { return 4; }

static int ic_min_cell_w(const struct uui_fileview *fv) {
    // A label's worth of pitch, never narrower than the icon -- the
    // desktop's icon_col_w() tradeoff (fixed pitch, clipped labels),
    // including its reservation in a REPRESENTATIVE glyph. `char_w` is
    // the widest advance in the face, so fourteen of it is ~1.7x the
    // pitch these labels were sized against, and the selection
    // highlight is a cell wide.
    int per = ugfx_char_advance('n');
    if (per <= 0) per = ugfx_char_w();
    int w = 14 * per;
    int m = ic_px(fv) + 8;
    return w < m ? m : w;
}

// Two label lines under the icon, the desktop's DESKTOP_LABEL_LINES and
// KDE's/Windows' default; the second is cut with ".." when a name runs on.
#define IC_LABEL_LINES 2

// Caption line `n` of the name at `rest`, into `out`; where the next one
// starts. Wrapped at the name's breaks (uui_label_wrap_name()), and the
// LAST line is the whole remainder ellipsized -- never a word cut short
// with nothing to say so.
static const char *ic_label_line(const char *rest, int n, int max_w, char *out, int cap) {
    const char *next = uui_label_wrap_name(rest, max_w, out, cap);
    if (n == IC_LABEL_LINES - 1 && *next) {
        while (*rest == ' ') rest++;
        ugfx_text_elide(out, cap, rest, max_w);
        while (*next) next++;
    }
    return next;
}
static int ic_cell_h(const struct uui_fileview *fv) { return ic_px(fv) + IC_LABEL_LINES * (ugfx_char_h() + 1) + 10; }

static int ic_cell_w(const struct uui_fileview *fv);
int uui_fileview_label_lines(const struct uui_fileview *fv, const char *name, char *out, int cap) {
    if (!out || cap <= 0) return 0;
    out[0] = '\0';
    int max_w = ic_cell_w(fv) - 6, n = 0;
    char line[64];
    for (const char *rest = name ? name : ""; n < IC_LABEL_LINES && *rest; n++) {
        rest = ic_label_line(rest, n, max_w, line, sizeof line);
        if (n) strlcat(out, "|", (size_t)cap);
        strlcat(out, line, (size_t)cap);
    }
    return n;
}

static int ic_cols(const struct uui_fileview *fv) {
    int n = (fv->table.w - uui_sbar_width() - 2 * ic_pad()) / ic_min_cell_w(fv);
    return n > 0 ? n : 1;
}

// THE CELL IS AT LEAST ic_min_cell_w() AND IS STRETCHED TO FILL THE ROW: the columns share the
// width left over once the last whole one is placed, so dragging the window wider widens every
// column a little and one more drops in -- instead of a blank strip on the right that grows
// until a column fits (Android's grids and Dolphin's wide view do this; Explorer and Finder
// leave the strip). Icons and labels stay centred in their cell.
static int ic_cell_w(const struct uui_fileview *fv) {
    int w = (fv->table.w - uui_sbar_width() - 2 * ic_pad()) / ic_cols(fv);
    int m = ic_min_cell_w(fv);
    return w > m ? w : m;
}

static int ic_slots(const struct uui_fileview *fv);
static int ic_total_rows(const struct uui_fileview *fv) {
    int cols = ic_cols(fv);
    return (ic_slots(fv) + cols - 1) / cols;
}

static int ic_vis_rows(const struct uui_fileview *fv) {
    int n = (fv->table.h - 2 * ic_pad()) / ic_cell_h(fv);
    return n > 0 ? n : 1;
}

// THE GRID SCROLLS BY PIXEL, NOT BY ROW -- Explorer's and Dolphin's
// icon views do, and a cell here is ~6 text lines tall, so a row-
// stepped thumb had a handful of positions and leapt between them
// under the cursor. The scrollbar helpers are unit-agnostic: they get
// pixels for total, visible and offset alike.
static int ic_view_h(const struct uui_fileview *fv) {
    int h = fv->table.h - 2 * ic_pad();
    return h > 0 ? h : 1;
}

// --- the head: a page over the grid (ui/uui_sectionpage.h) ---------------
//
// It occupies the content's top ic_head_h() pixels, scrolled with the cells
// by the one offset; everything below that speaks grid coordinates shifted
// by it. Its selection is LIVE only while the listing has none of its own.
static int ic_head_w(const struct uui_fileview *fv) {
    int w = fv->table.w - uui_sbar_width() - 2 * ic_pad();
    return w > 1 ? w : 1;
}
static int ic_head_h(const struct uui_fileview *fv) {
    return fv->head && fv->mode == UUI_FILEVIEW_ICONS ? uui_sectionpage_height(fv->head, ic_head_w(fv)) : 0;
}
// The page's OWN selection (a recent row) is the one shown.
static int fv_head_live(const struct uui_fileview *fv) {
    return fv->head && fv->mode == UUI_FILEVIEW_ICONS && fv->table.selected < 0 &&
           fv->mark_count == 0 && uui_sectionpage_has_sel(fv->head) && fv->head->sel_sec != fv->head_sec;
}

// THE TILES: the folder rows the page draws, view rows [head_t0, head_t0 +
// head_nt). The grid's SLOTS are the other view rows in order, so slot <->
// view skips the tiles.
static int ic_nt(const struct uui_fileview *fv) {
    return fv->head && fv->mode == UUI_FILEVIEW_ICONS && fv->head_sec >= 0 ? fv->head_nt : 0;
}
static int ic_tile_of_view(const struct uui_fileview *fv, int view) {
    int nt = ic_nt(fv);
    return nt && view >= fv->head_t0 && view < fv->head_t0 + nt ? view - fv->head_t0 : -1;
}
static int ic_slots(const struct uui_fileview *fv) { return uui_fileview_row_count(fv) - ic_nt(fv); }
static int ic_slot_of(const struct uui_fileview *fv, int view) {
    int nt = ic_nt(fv);
    if (view < 0 || !nt || view < fv->head_t0) return view;
    return view < fv->head_t0 + nt ? -1 : view - nt;
}
static int ic_view_of_slot(const struct uui_fileview *fv, int slot) {
    int nt = ic_nt(fv);
    return slot < 0 || !nt || slot < fv->head_t0 ? slot : slot + nt;
}

int uui_fileview_head_layout(struct uui_fileview *fv) {
    struct uui_sectionpage *p = fv->head;
    fv->head_sec = -1;
    fv->head_t0 = fv->head_nt = 0;
    for (int k = 0; p && k < p->nsec; k++)
        if (p->sec[k].external) { fv->head_sec = k; break; }
    int want = fv->head_sec >= 0;
    if (want != fv->head_sorted) {
        fv->head_sorted = want;
        // Only a descending order puts the folders anywhere but first.
        if (fv->table.sort_dir < 0) uui_table_set_rows(&fv->table, uui_fileview_row_count(fv));
    }
    if (!want) return 0;
    int rows = uui_fileview_row_count(fv), t0 = fv->has_up ? 1 : 0, n = 0;
    for (const struct ulist_entry *e; t0 + n < rows; n++)
        if (!(e = fv_entry(fv, uui_table_source_row(&fv->table, t0 + n))) || !e->is_dir) break;
    fv->head_t0 = t0;
    fv->head_nt = n;
    p->sec[fv->head_sec].count = n;
    if (p->sel_sec == fv->head_sec) p->sel_sec = p->sel_item = -1;
    if (p->hov_sec == fv->head_sec) p->hov_sec = p->hov_item = -1;
    return n;
}

int uui_fileview_tiles(const struct uui_fileview *fv, int *first) {
    if (first) *first = fv->head_t0;
    return ic_nt(fv);
}

const struct ulist_entry *uui_fileview_tile_entry(const struct uui_fileview *fv, int item) {
    if (item < 0 || item >= ic_nt(fv)) return 0;
    return fv_entry(fv, uui_table_source_row(&fv->table, fv->head_t0 + item));
}

int uui_fileview_tile_of(const struct uui_fileview *fv, int row) {
    return row < 0 ? -1 : ic_tile_of_view(fv, uui_table_view_row(&fv->table, row));
}
static void fv_head_drop(struct uui_fileview *fv) {
    if (fv->head) fv->head->sel_sec = fv->head->sel_item = -1;
}

static int ic_content_h(const struct uui_fileview *fv) {
    return ic_head_h(fv) + ic_total_rows(fv) * ic_cell_h(fv) + (fv->tail_px > 0 ? fv->tail_px : 0);
}

static int ic_max_scroll(const struct uui_fileview *fv) {
    int m = ic_content_h(fv) - ic_view_h(fv);
    return m > 0 ? m : 0;
}

static int ic_bar_visible(const struct uui_fileview *fv) {
    return ic_max_scroll(fv) > 0;
}

static void ic_clamp(struct uui_fileview *fv) {
    int max_scroll = ic_max_scroll(fv);
    if (fv->icon_scroll > max_scroll) fv->icon_scroll = max_scroll;
    if (fv->icon_scroll < 0) fv->icon_scroll = 0;
}

// Where the grid is DRAWN this frame: the canonical position less the
// glide's displacement (ui/uui_scrollanim.h). Geometry and hit-testing
// both read this, so a click mid-glide lands on what is on screen.
static int ic_eff_scroll(const struct uui_fileview *fv) {
    return fv->icon_scroll - fv->ic_anim.disp;
}

// The grid's bar, IN PIXELS, sharing the table's state (one mode shows
// at a time). A page is the view less one cell -- Explorer's paging.
static struct uui_sbar *ic_sbar(struct uui_fileview *fv) {
    struct uui_table *t = &fv->table;
    uui_sbar_place(&t->sb, t->x + t->w - uui_sbar_width(), t->y, ic_bar_visible(fv) ? t->h : 0);
    uui_sbar_set(&t->sb, ic_content_h(fv), ic_view_h(fv), fv->icon_scroll);
    t->sb.step = ic_cell_h(fv);
    return &t->sb;
}

static struct icon_grid ic_grid(const struct uui_fileview *fv) {
    struct icon_grid g;
    g.origin_x = fv->table.x + ic_pad();
    g.origin_y = fv->table.y + ic_pad() - ic_eff_scroll(fv) + ic_head_h(fv);
    g.cell_w = ic_cell_w(fv);
    g.cell_h = ic_cell_h(fv);
    g.cols = ic_cols(fv);
    return g;
}

// A grid SLOT's cell rectangle, on screen.
static void ic_cell_rect(const struct uui_fileview *fv, int slot,
                          int *out_x, int *out_y) {
    struct icon_grid g = ic_grid(fv);
    icon_grid_cell_rect(&g, slot % g.cols, slot / g.cols, out_x, out_y);
}

static void ic_head_xy(const struct uui_fileview *fv, int *x, int *y);

// A VIEW position's rectangle on screen: its tile's, or its cell's. 0: none.
static int ic_item_rect(const struct uui_fileview *fv, int view, int *x, int *y, int *w, int *h) {
    if (view < 0 || view >= uui_fileview_row_count(fv)) return 0;
    int tile = ic_tile_of_view(fv, view);
    if (tile >= 0) {
        int hx, hy;
        ic_head_xy(fv, &hx, &hy);
        if (!uui_sectionpage_item_rect(fv->head, ic_head_w(fv), fv->head_sec, tile, x, y, w, h)) return 0;
        *x += hx;
        *y += hy;
        return 1;
    }
    ic_cell_rect(fv, ic_slot_of(fv, view), x, y);
    *w = ic_cell_w(fv);
    *h = ic_cell_h(fv);
    return 1;
}

int uui_fileview_cell_rect(const struct uui_fileview *fv, int view,
                            int *x, int *y, int *w, int *h) {
    if (fv->mode != UUI_FILEVIEW_ICONS) return 0;
    int ww, hh;
    if (!ic_item_rect(fv, view, x, y, &ww, &hh)) return 0;
    if (w) *w = ww;
    if (h) *h = hh;
    return 1;
}

// VIEW position at (cx, cy), or -1. Exact, not nearest-cell:
// icon_grid_nearest_cell() clamps, and "empty space" must stay
// answerable here or the rubber band could never begin.
static int ic_hit_view(const struct uui_fileview *fv, int cx, int cy) {
    const struct uui_table *t = &fv->table;
    if (!uui_hit(t->x, t->y, t->w, t->h, cx, cy)) return -1;
    if (ic_bar_visible(fv) && cx >= t->x + t->w - uui_sbar_width()) return -1;
    int lx = cx - (t->x + ic_pad());
    int ly = cy - (t->y + ic_pad()) + ic_eff_scroll(fv) - ic_head_h(fv);
    if (ly < 0 && ic_nt(fv)) {   // on the page: a tile is its folder's row
        int hx, hy, sec, item;
        ic_head_xy(fv, &hx, &hy);
        if (uui_sectionpage_item_at(fv->head, ic_head_w(fv), cx - hx, cy - hy, &sec, &item) && sec == fv->head_sec)
            return fv->head_t0 + item;
        return -1;
    }
    if (lx < 0 || ly < 0) return -1;
    int col = lx / ic_cell_w(fv);
    if (col >= ic_cols(fv)) return -1;
    int slot = (ly / ic_cell_h(fv)) * ic_cols(fv) + col;
    return slot < ic_slots(fv) ? ic_view_of_slot(fv, slot) : -1;
}

// Content pixels [top, bottom) brought into the view.
static void ic_reveal_span(struct uui_fileview *fv, int top, int bottom) {
    int view_h = ic_view_h(fv);
    if (top < fv->icon_scroll) fv->icon_scroll = top;
    else if (bottom > fv->icon_scroll + view_h) fv->icon_scroll = bottom - view_h;
    ic_clamp(fv);
}

static void ic_reveal(struct uui_fileview *fv) {
    int view = uui_table_view_row(&fv->table, fv->table.selected), tile = ic_tile_of_view(fv, view);
    if (tile >= 0 || (view < 0 && fv_head_live(fv))) {
        int x, y, w, h, sec = tile >= 0 ? fv->head_sec : fv->head->sel_sec, item = tile >= 0 ? tile : fv->head->sel_item;
        // The page's first item shows the title above it too.
        if (uui_sectionpage_item_rect(fv->head, ic_head_w(fv), sec, item, &x, &y, &w, &h))
            ic_reveal_span(fv, uui_sectionpage_flat(fv->head, sec, item) ? y : 0, y + h);
        return;
    }
    if (view < 0) { ic_clamp(fv); return; }
    int slot = ic_slot_of(fv, view);
    int top = ic_head_h(fv) + (slot / ic_cols(fv)) * ic_cell_h(fv), bottom = top + ic_cell_h(fv);
    int view_h = ic_view_h(fv);
    if (top < fv->icon_scroll) fv->icon_scroll = top;
    else if (bottom > fv->icon_scroll + view_h) fv->icon_scroll = bottom - view_h;
    ic_clamp(fv);
}

// Move the selection by `delta` grid SLOTS, clamped to the ends.
static int ic_step(struct uui_fileview *fv, int delta) {
    int rows = ic_slots(fv);
    if (rows <= 0) return 0;
    int view = uui_table_view_row(&fv->table, fv->table.selected), slot = ic_slot_of(fv, view);
    // From a tile (a view row with no slot) the grid starts just past it:
    // End goes to the last file, Page Down a page in, Page Up nowhere.
    int tile = view >= 0 && slot < 0;
    if (tile && delta < 0) return 0;
    int next = slot >= 0 ? slot + delta : tile ? delta - 1 : 0;
    if (next < 0) next = 0;
    if (next >= rows) next = rows - 1;
    if (slot == next) return 0;
    fv->table.selected = uui_table_source_row(&fv->table, ic_view_of_slot(fv, next));
    fv_head_drop(fv);
    ic_reveal(fv);
    fv_report_select(fv);
    return 1;
}

// The band's items are view positions; rubberband.h asks geometry only.
static int ic_rb_count(void *ctx) {
    return uui_fileview_row_count((const struct uui_fileview *)ctx);
}

static void ic_rb_rect(void *ctx, int index, int *x, int *y, int *w, int *h) {
    if (!ic_item_rect((const struct uui_fileview *)ctx, index, x, y, w, h)) *x = *y = *w = *h = 0;
}

// Make the MARKS agree with the band's selection. Toggle-by-difference,
// so mark_count stays right and ".." (never markable) stays out.
static void ic_apply_band(struct uui_fileview *fv) {
    int rows = uui_fileview_row_count(fv);
    for (int view = 0; view < rows; view++) {
        int src = uui_table_source_row(&fv->table, view);
        if (fv_is_up_row(fv, src)) continue;
        int want = rb_is_selected(&fv->band, view);
        if (want != uui_fileview_is_marked(fv, src))
            uui_fileview_toggle_mark(fv, src);
    }
}

int uui_fileview_band_active(const struct uui_fileview *fv) {
    return fv->band.armed || (fv->mode == UUI_FILEVIEW_DESK && fv->desk && fv->desk->carry);
}

// The band's rects in the TABLE modes: a view row is the full row
// width at its screen y, so the same rubberband.h engine marks rows.
static void tb_rb_rect(void *ctx, int index, int *x, int *y, int *w, int *h) {
    const struct uui_fileview *fv = (const struct uui_fileview *)ctx;
    const struct uui_table *t = &fv->table;
    int bar = uui_table_scrollbar_visible(t) ? uui_sbar_width() : 0;
    *x = t->x;
    *y = t->y + uui_table_header_h(t) + (index - t->top) * uui_table_row_h(t);
    *w = t->w - bar;
    *h = uui_table_row_h(t);
}

// ON THE ROW'S ICON OR NAME, in a table mode: what a drag picks the file up
// by. The rest of the row is bare for a drag and draws the rectangle --
// Dolphin's and Explorer's details view.
static int tb_on_name(const struct uui_fileview *fv, int row, int cx) {
    const struct uui_table *t = &fv->table;
    char name[256];
    int x, w;
    uui_table_column_rect(t, 0, &x, &w);
    fv_cell((void *)fv, row, 0, name, sizeof name);
    int end = UUI_TABLE_PAD_X + (t->icon ? ugfx_char_h() + UUI_TABLE_PAD_X : 0) + ugfx_text_width(name) + UUI_TABLE_PAD_X;
    return cx >= x && cx < x + (end < w ? end : w);
}

// The band begins from what is MARKED: what Ctrl adds to is the choice on the
// screen, not what the last band left. A desktop's has said so itself, by its
// own rows (dk_press()).
static void fv_band_begin(struct uui_fileview *fv, int cx, int cy, int add) {
    if (fv->mode == UUI_FILEVIEW_DESK) { rb_begin(&fv->band, cx, cy, add ? RB_ADD : RB_REPLACE); return; }
    rb_clear(&fv->band);
    int rows = add && fv->mark_count ? uui_fileview_row_count(fv) : 0;
    for (int view = 0; view < rows; view++)
        if (uui_fileview_is_marked(fv, uui_table_source_row(&fv->table, view))) rb_select(&fv->band, view, 1);
    rb_begin(&fv->band, cx, cy, add ? RB_ADD : RB_REPLACE);
}

static void fv_band_motion(struct uui_fileview *fv, int cx, int cy, const struct rb_ops *ops) {
    rb_motion(&fv->band, cx, cy, ops, fv);
    if (!fv->band.active) return;        // still a click
    fv->dragged = 1;                     // no longer one: nothing opens at the release,
    fv->deferred_clear = 0;              // the set is the band's,
    fv->last_click_row = -1;             // and the next click is not a double
    ic_apply_band(fv);
}

// A PRESS ON EMPTY SPACE, any view: the selection goes -- marks and the
// cursor row both, Explorer's and Dolphin's rule -- unless Ctrl/Shift
// says the band that may follow should ADD (what KDE, Windows and this
// desktop's own icons all do on that gesture). Deciding the deselect
// here rather than at rb_end() is what makes it the same in the table
// modes, which have no band-clear to fall out of.
void fv_empty_press(struct uui_fileview *fv, int cx, int cy, unsigned mods) {
    int add = (mods & (KEY_MOD_CTRL | KEY_MOD_SHIFT)) != 0;
    if (!add) {
        uui_fileview_clear_marks(fv);
        fv->anchor = -1;
        fv->table.selected = -1;
        fv_head_drop(fv);
    }
    // A lone selection is the cursor, unmarked: it joins what Ctrl adds to, as
    // in fv_apply_mods().
    else if (fv->mode != UUI_FILEVIEW_DESK && !fv->mark_count && fv->table.selected >= 0 &&
             !fv_is_up_row(fv, fv->table.selected))
        uui_fileview_toggle_mark(fv, fv->table.selected);
    fv_band_begin(fv, cx, cy, add);
}

static int fv_apply_mods(struct uui_fileview *fv, int prev, int row, unsigned mods);

// The press half of fv_apply_mods(): a PLAIN press on a row already in
// the marked set leaves the set alone until the release says it was a
// click (see `deferred_clear`), so a drag from it carries the set.
int fv_press_mods(struct uui_fileview *fv, int prev, int row, unsigned mods) {
    if (!(mods & (KEY_MOD_CTRL | KEY_MOD_SHIFT)) &&
        uui_fileview_is_marked(fv, row)) {
        fv->deferred_clear = 1;
        return 0;
    }
    return fv_apply_mods(fv, prev, row, mods);
}

// A staged cut's artwork, taken HALFWAY TO THE BACKGROUND -- Explorer's
// and Dolphin's translucent icon. The table fades its TEXT instead
// (uui_table.c's fade), because a text row has no artwork to fade.
static void ic_wash(struct ugfx_surface *s, int x, int y, int w, int h,
                    uint32_t bg) {
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++)
            ugfx_blend_pixel(s, xx, yy, bg, 128);
}

// How a tile is lit: its row's selection, marks, hover and staged cut, as a
// cell's would be.
static int ic_tile_lit(const void *ctx, int sec, int item) {
    const struct uui_fileview *fv = ctx;
    if (sec != fv->head_sec) return 0;
    int src = uui_table_source_row(&fv->table, fv->head_t0 + item), l = 0;
    if (src < 0) return 0;
    if (src == fv->table.selected || uui_fileview_is_marked(fv, src)) l |= UUI_SECTIONPAGE_LIT_SEL;
    if (src == fv->table.selected && fv->table.focused) l |= UUI_SECTIONPAGE_LIT_FOCUS;
    if (src == fv->table.hovered) l |= UUI_SECTIONPAGE_LIT_HOVER;
    if (fv_faded(fv, src)) l |= UUI_SECTIONPAGE_LIT_FADED;
    return l;
}

// The band as GLASS in the accent, what it covers showing through: Dolphin's
// and Explorer's (docs/gui-guidelines.md; the desktop's is white, over a picture).
static void draw_band(struct ugfx_surface *s, const struct uui_fileview *fv) {
    int x, y, w, h;
    if (rb_rect(&fv->band, &x, &y, &w, &h)) uui_glass_round_rect(s, x, y, w, h, 0, UTHEME_ACCENT, 40, 200);
}

static void ic_draw(struct ugfx_surface *s, const struct uui_fileview *fv) {
    const struct uui_table *t = &fv->table;
    ugfx_fill_rect(s, t->x, t->y, t->w, t->h, uui_table_c_bg(t));

    // THE BOTTOM ROW IS DELIBERATELY PARTIAL (`last`, below), so this
    // must clip or that row paints over whatever follows the pane -- the
    // File Manager's status bar, which is what it did.
    struct ugfx_clip ic_saved;   // intersected, never replaced: a partial frame's clip stays
    ugfx_clip_save(s, &ic_saved);
    ugfx_clip_intersect(s, t->x, t->y, t->w, t->h);

    int rows = ic_slots(fv);   // the grid's: a tile is drawn by the page
    int cols = ic_cols(fv), vis = ic_vis_rows(fv);
    int px = ic_px(fv), cw = ic_cell_w(fv), chh = ic_cell_h(fv);
    // The glide: the state is the draw's own; the view is const to its
    // caller. Everything below reads ic_eff_scroll(), which is what the
    // displacement moved.
    int disp = uui_scrollanim_sync((struct uui_scrollanim *)&fv->ic_anim, fv->icon_scroll);
    int eff = ic_eff_scroll(fv);
    if (eff < 0) eff = 0;
    int head_h = ic_head_h(fv), below = eff - head_h;
    int first = (below > 0 ? below / chh : 0) * cols;
    int last = first + (vis + 2) * cols; // +2: a partial row at each end
    if (last > rows) last = rows;

    int cursor_drawn = 0;       // the cursor cell carried the focus edge
    if (head_h > eff) {
        int live = fv_head_live(fv);
        uui_sectionpage_draw(s, fv->head, t->x + ic_pad(), t->y + ic_pad() - ic_eff_scroll(fv),
                             ic_head_w(fv), uui_table_c_bg(t), live, t->focused, ic_tile_lit, fv);
        if ((live || uui_fileview_tile_of(fv, t->selected) >= 0) && t->focused) cursor_drawn = 1;
    }

    for (int slot = first; slot < last; slot++) {
        int src = uui_table_source_row(t, ic_view_of_slot(fv, slot));
        int x, y;
        ic_cell_rect(fv, slot, &x, &y);

        // Same precedence as the table's rows: selection, hover, tint.
        uint32_t bg = uui_table_c_bg(t);
        int selected = (src == t->selected);
        int marked = uui_fileview_is_marked(fv, src);
        if (selected || marked) bg = UUI_COLOR(fv->mark_bg, uui_table_c_sel_bg(t));
        else if (src == t->hovered) bg = uui_state_bg(uui_table_c_bg(t), UUI_STATE_HOVER);
        // A SELECTED CELL IS A SOFT FILL WITH A 1px EDGE, the label plain
        // -- Windows 11 Explorer's shape, chosen from mockups 2026-10-01.
        // The cursor's edge is the full accent in a focused pane: that is
        // the focus ring, rounded, so no square ring is drawn over it.
        if (selected || marked) {
            int cur = selected && t->focused;
            uint32_t edge = cur ? UTHEME_ACCENT : ugfx_blend(UTHEME_WHITE, UTHEME_ACCENT, 130);
            if (bg != UTHEME_SELECTION || !uui_row_draw(s, x, y, cw - 2, chh - 2, uui_table_c_bg(t), cur ? UUI_CHOSEN_FOCUSED : 1, 0)) {
                uui_fill_round_rect(s, x, y, cw - 2, chh - 2, uui_select_radius(0), edge);
                uui_fill_round_rect(s, x + 1, y + 1, cw - 4, chh - 4, uui_select_radius(1), bg);
            }
            if (cur) cursor_drawn = 1;
        } else if (bg != uui_table_c_bg(t)) {
            uui_fill_round_rect(s, x, y, cw - 2, chh - 2, uui_select_radius(0), bg);
        }

        int is_up = fv_is_up_row(fv, src);
        const struct ulist_entry *e = fv_entry(fv, src);
        char shown[ULIST_NAME_MAX];
        if (e && !is_up) fv_display_name(fv, e, shown, sizeof shown);
        const char *name = is_up ? ".." : (e ? shown : "");
        int is_dir = is_up || (e && e->is_dir);

        // A thumbnail if the app has one READY (see uui_fileview_thumb_fn
        // -- this is a lookup, never a decode), else the generic icon.
        const struct uimg *thumb = 0;
        if (!is_dir && e && fv->thumb) {
            // A virtual folder's file lives somewhere real: its folder.
            if (!fv->src) {
                thumb = fv->thumb(fv->thumb_ctx, fv_dir(fv), e, px);
            } else {
                char *real = fv_entry_path(fv, e), *parent = real ? upath_dirname(real) : 0;
                if (parent) thumb = fv->thumb(fv->thumb_ctx, parent, e, px);
                free(parent);
                free(real);
            }
        }
        int ax = x, ay = y + 2, aw = cw, ah = px; // the artwork, for ic_wash
        if (thumb) {
            int tx2 = x + (cw - thumb->w) / 2;
            int ty2 = y + 2 + (px - thumb->h) / 2;
            ax = tx2; ay = ty2; aw = thumb->w; ah = thumb->h;
            if (thumb->has_alpha)
                ugfx_blit_alpha(s, tx2, ty2, thumb->w, thumb->h, thumb->px, thumb->w);
            else
                ugfx_blit(s, tx2, ty2, thumb->w, thumb->h, thumb->px, thumb->w);
            // A hairline frame: a photo's edge can match the pane and a
            // frameless thumbnail reads as a rendering glitch.
            ugfx_draw_rect(s, tx2 - 1, ty2 - 1, thumb->w + 2, thumb->h + 2,
                            uui_table_c_grid(t));
            char badge[16];
            if (fv->badge && !fv->src && fv->badge(fv->thumb_ctx, fv_dir(fv), e, px, badge, sizeof badge)) {
                const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
                int bw = ugfx_text_width(badge) + 8, bh = ugfx_char_h();
                if (bw < thumb->w && bh < thumb->h) {
                    int bx = tx2 + thumb->w - bw - 2, by = ty2 + thumb->h - bh - 2;
                    uui_fill_round_rect(s, bx, by, bw, bh, UUI_CAPSULE, ugfx_rgb(20, 20, 24));
                    ugfx_draw_string_clipped(s, bx + 4, by, bw - 8, badge, ugfx_rgb(255, 255, 255), ugfx_rgb(20, 20, 24));
                }
                ugfx_set_font(was);
            }
        } else {
            const struct uimg *ico = icon_get(is_up || !e ? "folder" : fv_icon_name(fv, e), px);
            int ix = x + (cw - px) / 2;
            ax = ix; ay = y + 2; aw = px; ah = px;
            if (ico) {
                ugfx_blit_alpha(s, ix, y + 2, ico->w, ico->h, ico->px, ico->w);
            } else {
                // The desktop's letter tile, for a build whose icon
                // files are missing rather than merely unthemed.
                ugfx_fill_rect(s, ix, y + 2, px, px, ugfx_rgb(60, 90, 130));
                char initial[2] = { name[0] ? name[0] : '?', 0 };
                ugfx_draw_string_centred(s, ix, y + 2 + (px - ugfx_char_h()) / 2, px, initial,
                                         ugfx_rgb(230, 230, 235), ugfx_rgb(60, 90, 130));
            }
        }

        // The LABEL stays at full strength: it is how the file is
        // identified, and Explorer and Dolphin both fade only the icon.
        if (fv_faded(fv, src)) ic_wash(s, ax, ay, aw, ah, bg);

        uint32_t ink = uui_table_c_fg(t);
        if (bg == UTHEME_SELECTION) ink = utheme_on_selection(ink);
        // Wrapped at a NAME's breaks into IC_LABEL_LINES centred lines,
        // the last ellipsized when the name runs on (ic_label_line()).
        int max_w = cw - 6;
        const char *rest = name;
        char line[64];
        for (int n = 0; n < IC_LABEL_LINES && *rest; n++) {
            rest = ic_label_line(rest, n, max_w, line, sizeof line);
            int ly = y + 2 + px + 2 + n * (ugfx_char_h() + 1);
            int tw = ugfx_text_width(line);
            if (tw > max_w) tw = max_w;
            int lx = x + 3 + (max_w - tw) / 2;
            ugfx_draw_string_clipped(s, lx, ly, max_w, line, ink, bg);
        }
    }

    if (ic_bar_visible(fv)) {
        // The thumb glides with the grid: the displacement folded in.
        struct uui_sbar sb = t->sb;
        uui_sbar_place(&sb, t->x + t->w - uui_sbar_width(), t->y, t->h);
        uui_sbar_set(&sb, ic_content_h(fv), ic_view_h(fv), fv->icon_scroll - disp);
        uui_sbar_draw(&sb, s, uui_table_c_bg(t), uui_table_c_fg(t));
    }

    draw_band(s, fv);   // above everything it crosses

    // No cursor cell on screen (none, or scrolled away): the ring goes
    // round the pane instead.
    if (t->focused && !cursor_drawn && !t->ring_rows_only) uui_focus_ring(s, t->x, t->y, t->w, t->h);

    ugfx_clip_restore(s, &ic_saved);
}

// A hover's damage, in the view's coordinates (the damage op answers it).
void fv_damage(struct uui_fileview *fv, int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    if (fv->dmg_x1 <= fv->dmg_x0) { fv->dmg_x0 = x; fv->dmg_y0 = y; fv->dmg_x1 = x + w; fv->dmg_y1 = y + h; return; }
    if (x < fv->dmg_x0) fv->dmg_x0 = x;
    if (y < fv->dmg_y0) fv->dmg_y0 = y;
    if (x + w > fv->dmg_x1) fv->dmg_x1 = x + w;
    if (y + h > fv->dmg_y1) fv->dmg_y1 = y + h;
}

static void ic_damage_cell(struct uui_fileview *fv, int src) {
    int view = src >= 0 ? uui_table_view_row(&fv->table, src) : -1, x, y, w, h;
    if (ic_item_rect(fv, view, &x, &y, &w, &h)) fv_damage(fv, x, y, w, h);
}

// The page's origin on screen now.
static void ic_head_xy(const struct uui_fileview *fv, int *x, int *y) {
    *x = fv->table.x + ic_pad();
    *y = fv->table.y + ic_pad() - ic_eff_scroll(fv);
}

int uui_fileview_head_origin(const struct uui_fileview *fv, int *x, int *y, int *w) {
    if (!fv->head || fv->mode != UUI_FILEVIEW_ICONS) return 0;
    ic_head_xy(fv, x, y);
    *w = ic_head_w(fv);
    return 1;
}

static int ic_hover(struct uui_fileview *fv, int cx, int cy) {
    int r = uui_sbar_motion(ic_sbar(fv), cx, cy, 0);   // the bar's hover
    if (r & UUI_SBAR_REDRAW) fv->dmg_all = 1;
    if (r & UUI_SBAR_TOOK) cx = cy = UUI_NOWHERE;       // no cell under the bar
    int changed = (r & UUI_SBAR_REDRAW) != 0;
    if (fv->head) {
        int hx, hy, dx, dy, dw, dh;
        ic_head_xy(fv, &hx, &hy);
        int in = cx != UUI_NOWHERE && uui_hit(fv->table.x, fv->table.y, fv->table.w, fv->table.h, cx, cy);
        if (uui_sectionpage_hover(fv->head, ic_head_w(fv), in ? cx - hx : UUI_NOWHERE, in ? cy - hy : UUI_NOWHERE,
                                  &dx, &dy, &dw, &dh)) {
            fv_damage(fv, hx + dx, hy + dy, dw, dh);
            changed = 1;
        }
    }
    int view = ic_hit_view(fv, cx, cy);
    int src = view >= 0 ? uui_table_source_row(&fv->table, view) : -1;
    if (src == fv->table.hovered) return changed;
    ic_damage_cell(fv, fv->table.hovered);
    ic_damage_cell(fv, src);
    fv->table.hovered = src;
    return 1;
}

// A press on the page: an item is selected (the rows let go) and opened on
// a double click; empty page is the listing's empty space. -1: not the page.
static int ic_head_press(struct uui_fileview *fv, int cx, int cy, unsigned mods) {
    struct uui_sectionpage *p = fv->head;
    if (!p) return -1;
    p->press_sec = p->press_item = -1;
    if (cy - fv->table.y + ic_eff_scroll(fv) - ic_pad() >= ic_head_h(fv)) return -1;
    int hx, hy, sec, item;
    ic_head_xy(fv, &hx, &hy);
    if (!uui_sectionpage_item_at(p, ic_head_w(fv), cx - hx, cy - hy, &sec, &item)) return -1;
    if (sec == fv->head_sec) return -1;   // a tile is its folder's row: the cells' press
    uui_fileview_clear_marks(fv);
    fv->anchor = -1;
    fv->table.selected = -1;
    fv->last_click_row = -1;
    uui_sectionpage_select(p, sec, item);
    p->press_sec = sec;
    p->press_item = item;
    unsigned long now = sys_ticks();
    int dbl = sec == p->last_sec && item == p->last_item && now - p->last_tick <= udclick_ticks();
    p->last_tick = now;
    p->last_sec = dbl ? -1 : sec;
    p->last_item = dbl ? -1 : item;
    if (dbl && !(mods & (KEY_MOD_CTRL | KEY_MOD_SHIFT))) {
        p->press_sec = p->press_item = -1;
        uui_fileview_head_activate(fv, sec, item);
    }
    return 1;
}

int uui_fileview_head_activate(struct uui_fileview *fv, int sec, int item) {
    struct uui_sectionpage *p = fv->head;
    if (!p || !p->path) return 0;
    int is_dir = 0;
    char *path = p->path(p->ctx, sec, item, &is_dir);
    if (!path) return 0;
    // THE PAGE MAY GO with the folder: nothing of it is touched after this.
    int ok = 1;
    if (is_dir) ok = fv->navigable && uui_fileview_set_dir(fv, path);
    else if (fv->on_open) fv->on_open(fv->ctx, path);
    free(path);
    return ok;
}

int fv_press_double(struct uui_fileview *fv, int row) {
    unsigned long now = sys_ticks();
    int is_double = (row == fv->last_click_row &&
                      now - fv->last_click_tick <= udclick_ticks());
    fv->last_click_tick = now;
    fv->last_click_row = is_double ? -1 : row;   // a third click is not a second double
    if (!is_double) return 0;
    fv->deferred_clear = 0;
    uui_fileview_activate(fv);
    return 1;
}

static int ic_press(struct uui_fileview *fv, int cx, int cy, unsigned mods) {
    struct uui_table *t = &fv->table;
    if (!uui_hit(t->x, t->y, t->w, t->h, cx, cy)) return 0;
    // FORGOTTEN BEFORE THE SCROLLBAR, which returns early: a thumb drag
    // read the LAST click's row as this press's and dragged that file.
    fv->press_row = -1;
    fv->deferred_clear = 0;

    int r = uui_sbar_press(ic_sbar(fv), cx, cy);
    if (t->sb.grab >= 0) uui_scrollanim_cancel(&fv->ic_anim); // a drag draws where the thumb is, at once
    if (r & UUI_SBAR_MOVED) {
        uui_scrollanim_arm(&fv->ic_anim);   // a page glides
        fv->icon_scroll = t->sb.top;
    }
    if (r & UUI_SBAR_TOOK) return 1;

    if (fv->head && ic_head_press(fv, cx, cy, mods) >= 0) return 1;
    int view = ic_hit_view(fv, cx, cy);
    if (view < 0) {
        fv_empty_press(fv, cx, cy, mods);
        return 1;
    }

    int src = uui_table_source_row(t, view);
    fv->press_row = src;
    fv_head_drop(fv);
    int prev = t->selected;
    int changed = (prev != src);
    t->selected = src;

    fv_press_mods(fv, prev, src, mods);
    if (mods & (KEY_MOD_CTRL | KEY_MOD_SHIFT)) {
        if (changed) fv_report_select(fv);
        fv->last_click_row = -1;
        return 1;
    }

    if (fv_press_double(fv, src)) return 1;
    if (changed) fv_report_select(fv);
    return 1;
}

static int ic_drag(struct uui_fileview *fv, int cx, int cy) {
    struct uui_table *t = &fv->table;
    if (t->sb.grab >= 0) {
        int r = uui_sbar_motion(ic_sbar(fv), cx, cy, 1);
        if (r & UUI_SBAR_MOVED) fv->icon_scroll = t->sb.top;
        return (r & UUI_SBAR_MOVED) != 0;
    }
    if (fv->band.armed) {
        struct rb_ops ops = { ic_rb_count, ic_rb_rect };
        fv_band_motion(fv, cx, cy, &ops);
        return 1;
    }
    return 0;
}

static void ic_drag_end(struct uui_fileview *fv) {
    uui_sbar_release(&fv->table.sb);
    rb_end(&fv->band);   // the marks are the last motion's, or the press's
}

static int ic_wheel(struct uui_fileview *fv, int notches) {
    int before = fv->icon_scroll;
    // MINUS, like every scrolling widget here: positive notches mean
    // the wheel rolled AWAY (mouse.c negates the raw byte), which
    // scrolls the view UP. This shipped as += and read exactly like an
    // inverted mouse. Three text lines a notch, the toolkit's one step
    // (ui/uui_anim.h), and it glides.
    uui_scrollanim_arm(&fv->ic_anim);
    fv->icon_scroll -= notches * uui_wheel_step_px();
    ic_clamp(fv);
    return fv->icon_scroll != before;
}

// TYPE-AHEAD OVER THE PAGE AND THE FILES AS ONE LIST: the page's items in
// its order, then the cells in view order -- one prefix finds either.
static void ic_seek_text(void *ctx, int idx, char *out, int cap) {
    const struct uui_fileview *fv = ctx;
    int n = uui_sectionpage_count(fv->head), sec, item;
    out[0] = '\0';
    if (idx < n) {
        if (!uui_sectionpage_unflat(fv->head, idx, &sec, &item)) return;
        if (sec != fv->head_sec) {
            fv->head->text(fv->head->ctx, sec, item, 0, out, cap);
            return;
        }
        idx = fv->head_t0 + item;   // a tile: its row's name
    } else {
        idx = ic_view_of_slot(fv, idx - n);
    }
    const struct ulist_entry *e = fv_entry(fv, uui_table_source_row(&fv->table, idx));
    if (e) strlcpy(out, e->name, (size_t)cap);
}

// VIEW row `view` becomes the selection, by a key.
static int ic_key_select(struct uui_fileview *fv, int view) {
    fv->table.selected = uui_table_source_row(&fv->table, view);
    fv_head_drop(fv);
    ic_reveal(fv);
    fv_report_select(fv);
    return 1;
}

// The page selects `flat`: a tile selects its row; the page's own item lets
// go of the rows.
static int ic_head_take(struct uui_fileview *fv, int flat) {
    int sec, item;
    if (!uui_sectionpage_unflat(fv->head, flat, &sec, &item)) return 0;
    if (sec == fv->head_sec) return ic_key_select(fv, fv->head_t0 + item);
    uui_fileview_clear_marks(fv);
    fv->anchor = -1;
    fv->table.selected = -1;
    uui_sectionpage_select(fv->head, sec, item);
    ic_reveal(fv);
    return 1;
}

// The keys with a page above the grid: they walk its items (a tile is its
// folder's row), step on into the cells and come back up out of the first
// row. -1: the grid's to do.
static int ic_head_key(struct uui_fileview *fv, int key) {
    struct uui_sectionpage *p = fv->head;
    int n = uui_sectionpage_count(p), slots = ic_slots(fv);
    int view = uui_table_view_row(&fv->table, fv->table.selected), tile = ic_tile_of_view(fv, view);
    int slot = tile < 0 ? ic_slot_of(fv, view) : -1;
    if (uui_seek_is_key(key)) {
        int cur = tile >= 0 ? uui_sectionpage_flat(p, fv->head_sec, tile)
                  : fv_head_live(fv) ? uui_sectionpage_flat(p, p->sel_sec, p->sel_item)
                  : slot >= 0 ? n + slot : -1;
        int idx = uui_seek_key(&p->seek, key, n + slots, cur, ic_seek_text, fv);
        if (idx < 0) return 0;
        if (idx < n) return ic_head_take(fv, idx);
        return ic_key_select(fv, ic_view_of_slot(fv, idx - n));
    }
    uui_seek_reset(&p->seek);
    int nav = key == KEY_ARROW_UP || key == KEY_ARROW_DOWN || key == KEY_ARROW_LEFT ||
              key == KEY_ARROW_RIGHT || key == KEY_HOME || key == '\t';
    if (!nav) return -1;
    if (tile >= 0 || fv_head_live(fv) || (view < 0 && fv->mark_count == 0)) {
        if (tile >= 0) uui_sectionpage_select(p, fv->head_sec, tile);   // walked from where the rows are
        else if (!fv_head_live(fv)) fv_head_drop(fv);
        int r = uui_sectionpage_key(p, ic_head_w(fv), key);
        if (r == 1) return ic_head_take(fv, uui_sectionpage_flat(p, p->sel_sec, p->sel_item));
        if (tile >= 0) fv_head_drop(fv);
        if (r != UUI_SECTIONPAGE_PAST) return r;
        if (slots <= 0) return key == '\t' && n > 0 ? ic_head_take(fv, 0) : 0;
        return ic_key_select(fv, ic_view_of_slot(fv, 0));   // on into the files
    }
    // In the grid: back up out of its first row (or its first cell), Home to
    // the page's top, Tab round to the first section.
    if (n > 0 && slot >= 0 && ((key == KEY_ARROW_UP && slot < ic_cols(fv)) || (key == KEY_ARROW_LEFT && slot == 0)))
        return ic_head_take(fv, n - 1);
    if (n > 0 && (key == KEY_HOME || key == '\t')) return ic_head_take(fv, 0);
    return -1;
}

static int ic_key(struct uui_fileview *fv, int key) {
    if (fv->head) {
        int r = ic_head_key(fv, key);
        if (r >= 0) return r;
    }
    int cols = ic_cols(fv), vis = ic_vis_rows(fv);
    int rows = uui_fileview_row_count(fv);
    if (rows <= 0) return 0;
    uui_scrollanim_arm(&fv->ic_anim); // a key that scrolls the view glides it

    switch (key) {
    case KEY_ARROW_LEFT:  return ic_step(fv, -1);
    case KEY_ARROW_RIGHT: return ic_step(fv, 1);
    case KEY_ARROW_UP:    return ic_step(fv, -cols);
    case KEY_ARROW_DOWN:  return ic_step(fv, cols);
    case KEY_PAGE_UP:     return ic_step(fv, -vis * cols);
    case KEY_PAGE_DOWN:   return ic_step(fv, vis * cols);
    case KEY_HOME:        return ic_step(fv, -rows);
    case KEY_END:         return ic_step(fv, rows);   // slots are fewer than rows
    default:
        // Letters: the table's type-ahead moves the selection in the
        // shared sort order; only the scroll state is this mode's.
        if (uui_table_key(&fv->table, key)) {
            ic_reveal(fv);
            fv_report_select(fv);
            return 1;
        }
        return 0;
    }
}

// --- the direct interface ---------------------------------------------

void uui_fileview_set_geometry(struct uui_fileview *fv, int x, int y, int w, int h) {
    fv->table.x = x; fv->table.y = y; fv->table.w = w; fv->table.h = h;
    int rh = uui_table_row_h(&fv->table);
    fv->table.tail_rows = fv->tail_px > 0 && rh > 0 ? (fv->tail_px + rh - 1) / rh : 0;
    if (fv->table.cols == fv_cols_details) fv->table.col_count = fv_fit_columns(w);
    else if (fv->src && fv->table.cols == fv->src->cols)
        fv->table.col_count = fv_fit_cols(fv->src->cols, fv->src->ncols, w);
    uui_table_set_rows(&fv->table, uui_fileview_row_count(fv));
    // A TALLER OR WIDER VIEW SHRINKS THE GRID'S RANGE, and a scroll left past the new end drew
    // nothing at all until the next wheel step clamped it (the details table clamps in
    // set_rows() above).
    if (fv->mode == UUI_FILEVIEW_ICONS) ic_clamp(fv);
    if (fv->mode == UUI_FILEVIEW_DESK) dk_listed(fv);   // the columns and rows that fit
}

void uui_fileview_set_active_mark(struct uui_fileview *fv, int on, uint32_t color) {
    fv->active_mark = on ? 1 : 0;
    fv->active_mark_color = color;
}

// The drop target's outline: the directory row under the pointer, or
// the whole pane when the drop is "into here". The focus ring's
// accent, so it reads as "this one" in the theme's own colour.
static void fv_draw_drop(struct ugfx_surface *s, const struct uui_fileview *fv) {
    const struct uui_table *t = &fv->table;
    if (fv->drop_row == -2 || fv->mode == UUI_FILEVIEW_DESK) return;   // a desktop's lights the icon
    if (fv->drop_row == -1) {
        uui_focus_ring(s, t->x + 2, t->y + 2, t->w - 4, t->h - 4);
        return;
    }
    int view = uui_table_view_row(t, fv->drop_row);
    if (view < 0) return;
    int x, y, w, h;
    if (fv->mode == UUI_FILEVIEW_ICONS) {
        if (!ic_item_rect(fv, view, &x, &y, &w, &h)) return;
        int cell = ic_tile_of_view(fv, view) < 0 ? 2 : 0;   // a cell's box stops 2px short of its pitch
        uui_focus_ring(s, x, y, w - cell, h - cell);
        return;
    }
    if (view < t->top || view >= t->top + uui_table_visible_rows(t)) return;
    tb_rb_rect((void *)fv, view, &x, &y, &w, &h);
    uui_focus_ring(s, x, y, w, h);
}

// --- rename in place --------------------------------------------------

// Where the name being edited is drawn now: the label under an icon, or
// the name cell of a details row. 0 when that row is gone or scrolled
// out of sight -- the field is drawn nowhere then, and still edits.
static int fv_rename_rect(const struct uui_fileview *fv, int *x, int *y, int *w, int *h) {
    const struct uui_table *t = &fv->table;
    int row = uui_fileview_row_of(fv, fv->rename_from);
    if (row < 0) return 0;
    if (fv->mode == UUI_FILEVIEW_DESK) return dk_rename_rect(fv, row, x, y, w, h);
    int view = uui_table_view_row(t, row);
    if (view < 0) return 0;
    int fh = ugfx_char_h() + 6;
    int tile = fv->mode == UUI_FILEVIEW_ICONS ? ic_tile_of_view(fv, view) : -1, hx, hy;
    if (tile >= 0) {   // over the tile's name line
        ic_head_xy(fv, &hx, &hy);
        if (!uui_sectionpage_label_rect(fv->head, ic_head_w(fv), fv->head_sec, tile, x, y, w, h)) return 0;
        *x += hx;
        *y += hy + (*h - fh) / 2;
        *h = fh;
        return 1;
    }
    if (fv->mode == UUI_FILEVIEW_ICONS) {
        int cx, cy;
        ic_cell_rect(fv, ic_slot_of(fv, view), &cx, &cy);
        *x = cx + 2;
        *y = cy + 2 + ic_px(fv) + 1;
        *w = ic_cell_w(fv) - 6;
        *h = fh;
        return 1;
    }
    int rh = uui_table_row_h(t), hh = uui_table_header_h(t);
    if (view < t->top || (view - t->top + 1) * rh > t->h - hh) return 0;
    int cx, cw;
    uui_table_column_rect(t, 0, &cx, &cw);
    int icon = t->icon ? ugfx_char_h() + UUI_TABLE_PAD_X : 0;
    *x = cx + UUI_TABLE_PAD_X + icon - 3;
    *y = t->y + hh + (view - t->top) * rh + (rh - fh) / 2;
    *w = cw - UUI_TABLE_PAD_X - icon;
    *h = fh;
    return 1;
}

// What the name being edited is a LABEL of (a desktop's launcher), or NULL.
static const char *fv_rename_label(const struct uui_fileview *fv) {
    return fv->mode == UUI_FILEVIEW_DESK ? dk_rename_label(fv, uui_fileview_row_of(fv, fv->rename_from)) : 0;
}

int uui_fileview_begin_rename(struct uui_fileview *fv) {
    const struct ulist_entry *e = uui_fileview_selected_entry(fv);
    if (!e) return 0;
    if (!fv_set_str(&fv->rename_from, e->name)) return 0;
    const char *label = fv_rename_label(fv);
    uui_textbox_release(&fv->rename_box);
    uui_textbox_init_max(&fv->rename_box, label ? label : e->name, UUI_TEXTBOX_NAME_MAX);
    uui_textbox_set_active(&fv->rename_box, 1);
    // The NAME selected, not the extension: typing replaces "dusk" and
    // keeps ".jpg" -- what every desktop does, and what keeps the file
    // opening with the same app.
    int n = (int)strlen(label ? label : e->name), stem = n;
    const char *dot = strrchr(e->name, '.');
    if (!label && !e->is_dir && dot && dot != e->name) stem = (int)(dot - e->name);
    uui_textbox_select(&fv->rename_box, 0, stem);
    fv->renaming = 1;
    fv->rename_parked = 0;
    if (fv->mode == UUI_FILEVIEW_ICONS) ic_reveal(fv);
    return 1;
}

int uui_fileview_renaming(struct uui_fileview *fv) {
    // The file went (another program, a reload): nothing left to name.
    if (fv->renaming && uui_fileview_row_of(fv, fv->rename_from) < 0) fv->renaming = 0;
    return fv->renaming;
}

void uui_fileview_cancel_rename(struct uui_fileview *fv) {
    fv->renaming = 0;
    uui_textbox_set_active(&fv->rename_box, 0);
}

// Parks the typed name when it is a change; an unchanged or empty one is
// simply the edit ending.
static void fv_rename_commit(struct uui_fileview *fv) {
    const char *to = uui_textbox_text(&fv->rename_box);
    const char *label = fv_rename_label(fv);
    if (to[0] && strcmp(to, label ? label : fv->rename_from) != 0 && fv_set_str(&fv->rename_to, to))
        fv->rename_parked = 1;
    uui_fileview_cancel_rename(fv);
}

void uui_fileview_finish_rename(struct uui_fileview *fv) {
    if (fv->renaming) fv_rename_commit(fv);
}

int uui_fileview_take_rename(struct uui_fileview *fv, char **from, char **to) {
    if (!fv->rename_parked) return 0;
    fv->rename_parked = 0;
    *from = fv->rename_from;
    *to = fv->rename_to;
    fv->rename_from = fv->rename_to = 0;
    return 1;
}

static void fv_draw_rename(struct ugfx_surface *s, const struct uui_fileview *fv) {
    if (!fv->renaming) return;
    int x, y, w, h;
    if (!fv_rename_rect(fv, &x, &y, &w, &h)) return;
    struct uui_fileview *mut = (struct uui_fileview *)fv;   // the field's geometry is the draw's
    uui_textbox_set_geometry(&mut->rename_box, x, y, w, h);
    mut->rename_box.border = UUI_ROLE(accent);
    struct ugfx_clip saved;
    ugfx_clip_save(s, &saved);
    ugfx_clip_intersect(s, fv->table.x, fv->table.y, fv->table.w, fv->table.h);
    uui_textbox_draw(s, &fv->rename_box);
    ugfx_clip_restore(s, &saved);
}

void uui_fileview_draw(struct ugfx_surface *s, const struct uui_fileview *fv) {
    if (fv->mode == UUI_FILEVIEW_ICONS) {
        ic_draw(s, fv);
    } else if (fv->mode == UUI_FILEVIEW_DESK) {
        dk_draw(s, fv);
        // What it changed has been drawn (the damage op).
        ((struct uui_fileview *)fv)->dmg_x0 = ((struct uui_fileview *)fv)->dmg_x1 = 0;
        ((struct uui_fileview *)fv)->dmg_all = 0;
    } else {
        uui_table_draw(s, &fv->table);
        // The band, over the rows and clipped to them (ic_draw does its
        // own inside its clip).
        const struct uui_table *t = &fv->table;
        int hh = uui_table_header_h(t);
        struct ugfx_clip saved;
        ugfx_clip_save(s, &saved);
        ugfx_clip_intersect(s, t->x, t->y + hh, t->w, t->h - hh);
        draw_band(s, fv);
        ugfx_clip_restore(s, &saved);
    }
    fv_draw_drop(s, fv);
    fv_draw_rename(s, fv);
    if (fv->active_mark) {
        const struct uui_table *t = &fv->table;
        ugfx_draw_rect(s, t->x, t->y, t->w, t->h, fv->active_mark_color);
        ugfx_draw_rect(s, t->x + 1, t->y + 1, t->w - 2, t->h - 2,
                        fv->active_mark_color);
    }
}

void uui_fileview_natural_size(const struct uui_fileview *fv, int *out_w, int *out_h) {
    uui_table_natural_size(&fv->table, out_w, out_h);
}

int uui_fileview_hit(const struct uui_fileview *fv, int cx, int cy) {
    if (fv->mode == UUI_FILEVIEW_ICONS) {
        int view = ic_hit_view(fv, cx, cy);
        return view >= 0 ? uui_table_source_row(&fv->table, view) : -1;
    }
    if (fv->mode == UUI_FILEVIEW_DESK) return dk_hit(fv, cx, cy);
    return uui_table_hit(&fv->table, cx, cy);
}

int uui_fileview_hover(struct uui_fileview *fv, int cx, int cy) {
    if (fv->mode == UUI_FILEVIEW_ICONS) return ic_hover(fv, cx, cy);
    if (fv->mode == UUI_FILEVIEW_DESK) return dk_hover(fv, cx, cy);
    int on = 0, redraw = uui_table_bar_hover(&fv->table, cx, cy, &on);
    if (on) return uui_table_hover(&fv->table, UUI_NOWHERE, UUI_NOWHERE) | redraw;
    return uui_table_hover(&fv->table, cx, cy) | redraw;
}

// THE SELECTION AND THE MARKED SET ARE ONE THING, which is Explorer's
// and Dolphin's model: a plain click replaces the set, Ctrl toggles one
// row, Shift takes the range from the anchor. `row` is a SOURCE row;
// the range is walked in VIEW order, because what a person means by
// "everything between these two" is what they can see, not what the
// unsorted array happens to hold. `prev` is the cursor BEFORE this
// press moved it (-1 when there was none).
//
// Returns 1 if anything changed. The ".." row is never markable -- it
// is not a file, and an operation over a set containing it would act on
// the parent directory.
static int fv_apply_mods(struct uui_fileview *fv, int prev, int row, unsigned mods) {
    if (fv_is_up_row(fv, row)) { fv->anchor = -1; return 0; }

    if (mods & KEY_MOD_CTRL) {
        // A LONE SELECTION IS THE CURSOR, UNMARKED, and Ctrl ADDS to the
        // selection -- so the cursor joins the set before the new row.
        // Without this the first Ctrl+click dropped the item selected
        // before it.
        if (fv->mark_count == 0 && prev >= 0 && prev != row)
            uui_fileview_toggle_mark(fv, prev);
        uui_fileview_toggle_mark(fv, row);
        fv->anchor = row;
        return 1;
    }

    if ((mods & KEY_MOD_SHIFT) && fv->anchor >= 0) {
        int a = uui_table_view_row(&fv->table, fv->anchor);
        int b = uui_table_view_row(&fv->table, row);
        if (a < 0 || b < 0) return 0;
        if (a > b) { int t = a; a = b; b = t; }
        // REPLACED, not added to: Shift means "this range", so dragging
        // the far end back in has to un-mark what it passed over.
        uui_fileview_clear_marks(fv);
        for (int view = a; view <= b; view++) {
            int src = uui_table_source_row(&fv->table, view);
            if (src >= 0 && !fv_is_up_row(fv, src))
                uui_fileview_toggle_mark(fv, src);
        }
        return 1;   // the anchor STAYS: a second Shift-click re-ranges
    }

    // Plain: the set becomes this one row, and this is where a range
    // will start from.
    int had = fv->mark_count > 0;
    uui_fileview_clear_marks(fv);
    fv->anchor = row;
    return had;
}

int uui_fileview_press(struct uui_fileview *fv, int cx, int cy, unsigned mods) {
    // A press in the field being edited places the caret there; anywhere
    // else it ENDS the edit, keeping what was typed -- Explorer's rule --
    // and then does what it would have done.
    if (fv->renaming) {
        fv->dmg_all = 1;
        if (uui_textbox_hit(&fv->rename_box, cx, cy))
            return uui_textbox_ops.press(&fv->rename_box, cx, cy, mods) || 1;
        fv_rename_commit(fv);
    }
    fv->press_plain = !(mods & (KEY_MOD_CTRL | KEY_MOD_SHIFT));
    fv->dragged = 0;
    fv->press_bare = 0;
    // A PRESS ANYWHERE INSIDE IS CONSUMED, even on the empty space below
    // the last row. Returning 0 there does two things a caller cannot
    // work around: the router does not take the pointer grab, so no
    // release is delivered, and it never NAMES this widget to the app
    // (ui/uui_route.c) -- which is how clicking the blank part of a file
    // manager pane failed to make that pane the active one, while
    // clicking a row worked.
    if (fv->mode == UUI_FILEVIEW_ICONS) return ic_press(fv, cx, cy, mods);
    if (fv->mode == UUI_FILEVIEW_DESK) return dk_press(fv, cx, cy, mods);

    int inside = uui_hit(fv->table.x, fv->table.y, fv->table.w, fv->table.h, cx, cy);
    fv->press_row = -1;
    fv->deferred_clear = 0;

    if (uui_table_press(&fv->table, cx, cy)) return 1; // the scrollbar

    int row = uui_table_hit(&fv->table, cx, cy);
    int prev = fv->table.selected;   // before the click moves the cursor
    int changed = uui_table_click(&fv->table, cx, cy);
    if (row < 0) {
        // The header sorts; anywhere else inside is empty space.
        if (uui_table_header_hit(&fv->table, cx, cy) >= 0 || !inside)
            return changed || inside;
        fv_empty_press(fv, cx, cy, mods);
        return 1;
    }
    fv->press_row = row;

    // The modifiers act on the SET; the click still moves the cursor.
    // Ctrl+click deliberately does NOT count toward a double click --
    // toggling a row twice is not an "open".
    int set_changed = fv_press_mods(fv, prev, row, mods);
    fv->press_bare = !tb_on_name(fv, row, cx);
    if (fv->press_bare) fv_band_begin(fv, cx, cy, (mods & (KEY_MOD_CTRL | KEY_MOD_SHIFT)) != 0);
    if (mods & (KEY_MOD_CTRL | KEY_MOD_SHIFT)) {
        if (changed) fv_report_select(fv);
        fv->last_click_row = -1;
        return set_changed || changed || inside;
    }

    unsigned long now = sys_ticks();
    int is_double = (row == fv->last_click_row &&
                      now - fv->last_click_tick <= udclick_ticks());
    fv->last_click_tick = now;
    // A third click inside the window must not re-trigger as a second
    // double -- the same guard the desktop's icons carry.
    fv->last_click_row = is_double ? -1 : row;

    if (is_double) { fv->deferred_clear = 0; rb_clear(&fv->band); return uui_fileview_activate(fv) || changed; }
    if (changed) fv_report_select(fv);
    return set_changed || changed || inside;
}

int uui_fileview_row_at(const struct uui_fileview *fv, int cx, int cy) { return uui_fileview_hit(fv, cx, cy); }

int uui_fileview_select_at(struct uui_fileview *fv, int cx, int cy) {
    struct uui_table *t = &fv->table;
    int row = uui_fileview_row_at(fv, cx, cy);
    if (row < 0) return 0;

    // A SECONDARY CLICK INSIDE THE SET KEEPS IT. This is the one place
    // a click does not replace the marks, and every file manager does
    // the same: right-clicking one of five selected files must offer to
    // act on the five, not silently drop four. Outside the set it
    // replaces, which is the plain-click rule.
    if (!uui_fileview_is_marked(fv, row)) {
        uui_fileview_clear_marks(fv);
        fv->anchor = row;
    }

    if (row == t->selected) return 0;
    t->selected = row;
    fv_report_select(fv);
    return 1;
}

int uui_fileview_drag(struct uui_fileview *fv, int cx, int cy) {
    if (fv->mode == UUI_FILEVIEW_ICONS) return ic_drag(fv, cx, cy);
    if (fv->mode == UUI_FILEVIEW_DESK) return dk_drag(fv, cx, cy);
    if (uui_table_drag(&fv->table, cx, cy)) return 1;
    if (fv->band.armed) {
        struct rb_ops ops = { ic_rb_count, tb_rb_rect };
        fv_band_motion(fv, cx, cy, &ops);
        return 1;
    }
    return 0;
}

void uui_fileview_drag_end(struct uui_fileview *fv) {
    if (fv->mode == UUI_FILEVIEW_ICONS) { ic_drag_end(fv); return; }
    if (fv->mode == UUI_FILEVIEW_DESK) { dk_release(fv); return; }
    uui_table_drag_end(&fv->table);
    rb_end(&fv->band);   // the marks are the last motion's, or the press's
}

int uui_fileview_wheel(struct uui_fileview *fv, int notches) {
    if (fv->mode == UUI_FILEVIEW_ICONS) return ic_wheel(fv, notches);
    if (fv->mode == UUI_FILEVIEW_DESK) return 0;   // it does not scroll
    return uui_table_wheel(&fv->table, notches);
}

int uui_fileview_key(struct uui_fileview *fv, int key, unsigned mods) {
    // The name being edited takes every key: Enter keeps it, Esc drops it.
    if (fv->renaming) {
        if (key == '\n' || key == '\r') fv_rename_commit(fv);
        else if (key == 0x1B) uui_fileview_cancel_rename(fv);
        else uui_textbox_key_mods(&fv->rename_box, key, mods);
        fv->dmg_all = 1;
        return 1;
    }
    if ((key == '\n' || key == '\r') && fv_head_live(fv))
        return uui_fileview_head_activate(fv, fv->head->sel_sec, fv->head->sel_item);
    if (key == '\n' || key == '\r') return uui_fileview_activate(fv);
    // Ctrl+Backspace deletes a word in a field and is not Up in a list.
    if (key == '\b') return mods & KEY_MOD_CTRL ? 0 : uui_fileview_up(fv);
    if (key == KEY_INSERT || key == ' ') {
        // Toggle and STEP ON, which is what makes marking a run of
        // files one repeated keystroke -- every commander does this, and
        // a toggle that stayed put would need two keys per file. "On"
        // is the next row in the table modes and the next CELL in the
        // grid, which is the same view position either way.
        if (!uui_fileview_toggle_mark(fv, fv->table.selected)) return 0;
        if (fv->mode == UUI_FILEVIEW_ICONS) ic_step(fv, 1);
        else if (fv->mode == UUI_FILEVIEW_DESK) fv->dmg_all = 1;   // no next one: they stand anywhere
        else uui_table_key(&fv->table, KEY_ARROW_DOWN);
        return 1;
    }
    if (fv->mode == UUI_FILEVIEW_ICONS) return ic_key(fv, key);
    if (fv->mode == UUI_FILEVIEW_DESK) return dk_key(fv, key);
    if (uui_table_key(&fv->table, key)) {
        fv_report_select(fv);
        return 1;
    }
    return 0;
}

// --- the generic ops table --------------------------------------------

static void fv_ops_natural_size(const void *w, int *out_w, int *out_h) {
    uui_fileview_natural_size((const struct uui_fileview *)w, out_w, out_h);
}

static void fv_ops_set_geometry(void *w, int x, int y, int width, int height) {
    uui_fileview_set_geometry((struct uui_fileview *)w, x, y, width, height);
}

static void fv_ops_bounds(const void *w, int *x, int *y, int *out_w, int *out_h) {
    const struct uui_fileview *fv = (const struct uui_fileview *)w;
    if (x) *x = fv->table.x;
    if (y) *y = fv->table.y;
    if (out_w) *out_w = fv->table.w;
    if (out_h) *out_h = fv->table.h;
}

static void fv_ops_draw(struct ugfx_surface *s, const void *w) {
    uui_fileview_draw(s, (const struct uui_fileview *)w);
}

// `>= 0`, NOT the row index: the router tests this as a BOOLEAN, so
// returning the index makes row 0 report "not hit" (CLAUDE.md's rule,
// and the bug two widgets here shipped). The WHOLE widget, because a
// press on the header or the scrollbar must reach it too.
static int fv_ops_hit(const void *w, int cx, int cy) {
    const struct uui_fileview *fv = (const struct uui_fileview *)w;
    return uui_hit(fv->table.x, fv->table.y, fv->table.w, fv->table.h, cx, cy);
}

static int fv_ops_key(void *w, int key, unsigned mods) {
    // ALT+ANYTHING IS THE APP'S -- Alt+Left is Back, not a step left.
    if (mods & KEY_MOD_ALT) return 0;
    return uui_fileview_key((struct uui_fileview *)w, key, mods);
}

static int fv_ops_accepts_focus(const void *w) { (void)w; return 1; }

// Forwarded to the table it composes, which is what draws the ring.
static void fv_ops_set_focused(void *w, int focused) {
    ((struct uui_fileview *)w)->table.focused = focused;
}

// THE HEADER IS THE TABLE'S when its columns can be chosen: a divider
// resizes, a title moves or sorts, a right-click is the checklist --
// uui_table's own ops, handed the whole press-to-release.
static int fv_header_live(const struct uui_fileview *fv, int cx, int cy) {
    const struct uui_table *t = &fv->table;
    int hh = uui_table_header_h(t);
    return fv->mode == UUI_FILEVIEW_DETAILS && t->col_mode != UUI_TABLE_COLS_FIXED && hh > 0 &&
           uui_hit(t->x, t->y, t->w, hh, cx, cy);
}

static int fv_ops_press(void *w, int cx, int cy, unsigned mods) {
    struct uui_fileview *fv = (struct uui_fileview *)w;
    if (fv_header_live(fv, cx, cy)) {
        fv->hdr_held = 1;
        return uui_table_ops.press(&fv->table, cx, cy, mods);
    }
    return uui_fileview_press(fv, cx, cy, mods);
}

static int fv_ops_motion(void *w, int cx, int cy, unsigned buttons) {
    struct uui_fileview *fv = (struct uui_fileview *)w;
    if (fv->mode != UUI_FILEVIEW_DESK) fv->dmg_x0 = fv->dmg_x1 = fv->dmg_all = 0;   // a desktop's: its draw
    if (fv->hdr_held) return uui_table_ops.motion(&fv->table, cx, cy, buttons);
    if (buttons & 1) return uui_fileview_drag(fv, cx, cy);
    return uui_fileview_hover(fv, cx, cy);
}

// A HOVER REPAINTS THE CELLS (or the page's items) IT LIT AND UNLIT, in the
// grid; the table modes, a glide or anything else changed: the whole view. The
// desktop's answers for a press, a drag and a drop too (2), empty for nothing.
static int fv_ops_damage(const void *w, int *x, int *y, int *dw, int *dh) {
    const struct uui_fileview *fv = (const struct uui_fileview *)w;
    const struct uui_table *t = &fv->table;
    int desk = fv->mode == UUI_FILEVIEW_DESK;
    if ((fv->mode != UUI_FILEVIEW_ICONS && !desk) || fv->dmg_all || fv->ic_anim.disp) return 0;
    if (desk && fv->renaming) return 0;   // the field draws itself, and says nothing
    int none = fv->dmg_x1 <= fv->dmg_x0;
    if (none && !desk) return 0;
    int x0 = fv->dmg_x0 < t->x ? t->x : fv->dmg_x0, y0 = fv->dmg_y0 < t->y ? t->y : fv->dmg_y0;
    int x1 = fv->dmg_x1 > t->x + t->w ? t->x + t->w : fv->dmg_x1;
    int y1 = fv->dmg_y1 > t->y + t->h ? t->y + t->h : fv->dmg_y1;
    *x = x0; *y = y0; *dw = none ? 0 : x1 - x0; *dh = none ? 0 : y1 - y0;
    if (desk) return 2;
    return *dw > 0 && *dh > 0;
}

static int fv_ops_cursor(const void *w, int cx, int cy) {
    const struct uui_fileview *fv = (const struct uui_fileview *)w;
    if (fv->hdr_held || fv_header_live(fv, cx, cy)) return uui_table_ops.cursor(&fv->table, cx, cy);
    // A click opens it, as a link does.
    if (fv->mode == UUI_FILEVIEW_DESK && fv->single_click && !fv->desk->carry && dk_hit(fv, cx, cy) >= 0) return WIN_CURSOR_HAND;
    return WIN_CURSOR_DEFAULT;
}

static int fv_ops_context_menu(void *w, int cx, int cy, struct uui_ctxmenu_src *out) {
    struct uui_fileview *fv = (struct uui_fileview *)w;
    if (!fv_header_live(fv, cx, cy)) return 0;
    return uui_table_ops.context_menu(&fv->table, cx, cy, out);
}

static int fv_ops_release(void *w, int cx, int cy) {
    struct uui_fileview *fv = (struct uui_fileview *)w;
    if (fv->hdr_held) {
        fv->hdr_held = 0;
        return uui_table_ops.release(&fv->table, cx, cy);
    }
    int bx, by, bw, bh, band = rb_rect(&fv->band, &bx, &by, &bw, &bh);   // gone now: a change
    uui_fileview_drag_end(fv);
    // A page item opens on the release of a single click the same way.
    if (fv->head && fv->head->press_sec >= 0) {
        struct uui_sectionpage *p = fv->head;
        int sec = p->press_sec, item = p->press_item, hx, hy, s2, i2;
        p->press_sec = p->press_item = -1;
        ic_head_xy(fv, &hx, &hy);
        if (fv->single_click && fv->press_plain && !fv->dragged &&
            uui_sectionpage_item_at(p, ic_head_w(fv), cx - hx, cy - hy, &s2, &i2) && s2 == sec && i2 == item)
            return uui_fileview_head_activate(fv, sec, item) || 1;
        return 0;
    }
    // SINGLE-CLICK MODE opens on the release of a plain click that stayed
    // on its row -- not on the press, which would open every file a drag
    // started from.
    if (fv->single_click && fv->press_plain && !fv->dragged && fv->press_row >= 0 &&
        !fv->renaming) {
        int row = uui_fileview_hit(fv, cx, cy);
        if (row == fv->press_row) {
            fv->deferred_clear = 0;
            fv->press_row = -1;
            return uui_fileview_activate(fv) || 1;
        }
    }
    // The press was a click after all: the deferred plain-click clear.
    if (fv->deferred_clear && fv->press_row >= 0) {
        fv->deferred_clear = 0;
        if (fv->mode == UUI_FILEVIEW_DESK) fv->dmg_all = 1;
        return fv_apply_mods(fv, -1, fv->press_row, 0);
    }
    fv->deferred_clear = 0;
    return band;
}

// --- drag and drop ----------------------------------------------------

static int fv_ops_drag_start(void *w, int cx, int cy, struct uui_drag *d) {
    (void)cx; (void)cy;
    struct uui_fileview *fv = (struct uui_fileview *)w;
    int row = fv->press_row;
    if (row < 0 || fv->press_bare || fv_is_up_row(fv, row)) return 0;   // empty space: a band
    if (fv->src) return 0;   // a virtual folder's rows are not files to carry

    // This press is a drag now, not a click: no band, no deferred
    // clear, and the next click is not a double.
    rb_clear(&fv->band);
    fv->deferred_clear = 0;
    fv->last_click_row = -1;
    fv->dragged = 1;

    // The set, or the row alone (made the whole selection, so the
    // app's operand rule names exactly what is carried).
    if (!uui_fileview_is_marked(fv, row)) {
        uui_fileview_clear_marks(fv);
        fv->anchor = row;
        fv->table.selected = row;
    }
    int n = fv->mark_count > 0 ? fv->mark_count : 1;
    char *one = n == 1 && fv->mark_count ? uui_fileview_marked_path(fv, 0) : 0;
    const struct ulist_entry *e = fv_entry(fv, row);
    char count[24];
    snprintf(count, sizeof count, "%d items", n);
    int ok = fv_set_str(&fv->drag_label, n > 1 ? count : one ? k_path_basename(one) : e ? e->name : "?") &&
             fv_set_str(&fv->drag_dir, fv_dir(fv));   // the drag outlives a set_dir() of this view
    free(one);
    if (!ok) return 0;
    d->kind = UUI_DRAG_FILES;
    d->dir = fv->drag_dir;
    d->count = n;
    d->label = fv->drag_label;

    // THE DRAG SLOT, for a drop in ANOTHER window: the paths, as the
    // clipboard would carry them. Local targets never read it.
    static struct uclip c;   // ignored by the staging calls
    uclip_drag_begin(&c);
    for (int i = 0; i < (fv->mark_count ? fv->mark_count : 1); i++) {
        char *path = fv->mark_count ? uui_fileview_marked_path(fv, i) : uui_fileview_selected_path(fv);
        if (path) uclip_add(&c, path);
        free(path);
    }
    (void)uclip_drag_commit(&c);
    if (fv->mode == UUI_FILEVIEW_DESK) dk_carry(fv, 1);
    return 1;
}

static void fv_ops_drag_end(void *w, int dropped) {
    (void)dropped;
    ((struct uui_fileview *)w)->deferred_clear = 0;
    if (((struct uui_fileview *)w)->mode == UUI_FILEVIEW_DESK) dk_carry((struct uui_fileview *)w, 0);
}

static int fv_ops_drag_over(void *w, int cx, int cy, const struct uui_drag *d) {
    struct uui_fileview *fv = (struct uui_fileview *)w;
    if (fv->mode == UUI_FILEVIEW_DESK) return dk_drag_over(fv, cx, cy, d);
    fv->drop_row = -2;
    if (d->kind != UUI_DRAG_FILES || cx == UUI_NOWHERE || fv->src) return 0;

    int row = uui_fileview_hit(fv, cx, cy);
    int trow = -1;
    char *target;
    if (row >= 0 && fv_is_up_row(fv, row)) {
        trow = row;
        target = upath_dirname(fv_dir(fv));
    } else if (row >= 0 && fv_entry(fv, row) && fv_entry(fv, row)->is_dir) {
        trow = row;
        target = upath_join(fv_dir(fv), fv_entry(fv, row)->name);
    } else {
        target = strdup(fv_dir(fv));
    }
    // Their own directory is a no-op, and one of the dragged items is
    // not a place to put them.
    int ok = target && strcmp(target, d->dir) != 0 &&
             !(d->source == fv && trow >= 0 &&
               (uui_fileview_is_marked(fv, trow) || trow == fv->table.selected));
    if (ok) {
        fv->drop_row = trow;
        free(fv->drop_target);
        fv->drop_target = target;
    } else {
        free(target);
    }
    return ok;
}

static int fv_ops_drop(void *w, int cx, int cy, const struct uui_drag *d) {
    struct uui_fileview *fv = (struct uui_fileview *)w;
    if (fv->mode == UUI_FILEVIEW_DESK) return dk_drop(fv, cx, cy, d);
    if (fv->drop_row == -2) return 0;
    fv->drop_row = -2;   // the highlight goes; drop_target stays for the app
    return 1;
}

const char *uui_fileview_drop_target(const struct uui_fileview *fv) {
    return fv->drop_target ? fv->drop_target : "";
}

static const char *fv_ops_drop_name(const void *w) {
    const struct uui_fileview *fv = (const struct uui_fileview *)w;
    // A DESKTOP'S OWN ICONS over its ground are only moved about: no "Move to".
    if (fv->mode == UUI_FILEVIEW_DESK && fv->desk && fv->desk->carry && fv->drop_row == -1) return 0;
    const char *t = uui_fileview_drop_target((const struct uui_fileview *)w);
    const char *b = k_path_basename(t);
    return b && b[0] ? b : t;   // "/" names itself
}

static const char *fv_ops_drop_says(const void *w) {
    const struct uui_fileview *fv = (const struct uui_fileview *)w;
    return fv->mode == UUI_FILEVIEW_DESK ? dk_drop_says(fv) : 0;
}

// The ghost: icon and label beside the pointer, a "+" when Ctrl says
// copy -- the feedback Explorer and Dolphin give, minus their cursor.
static void fv_ops_drag_draw(struct ugfx_surface *s, const void *w, const struct uui_drag *d) {
    const struct uui_fileview *fv = (const struct uui_fileview *)w;
    const struct uui_table *t = &fv->table;
    int px = ugfx_char_h();
    int is_dir = 0;
    if (d->count == 1) {
        if (fv->mark_count) is_dir = uui_fileview_marked_is_dir(fv, 0);
        else if (fv_entry(fv, t->selected)) is_dir = fv_entry(fv, t->selected)->is_dir;
    }
    const struct uimg *ico = icon_get(d->count == 1 ? ufiletype_icon(d->label, is_dir)
                                                    : "file", px);
    int tw = ugfx_text_width(d->label);
    int gx = d->x + 12, gy = d->y + 12;
    int gw = px + 6 + tw + 8, gh = px + 6;
    ugfx_fill_rect(s, gx, gy, gw, gh, uui_table_c_sel_bg(t));
    ugfx_draw_rect(s, gx, gy, gw, gh, uui_table_c_fg(t));
    if (ico) ugfx_blit_alpha(s, gx + 3, gy + 3, ico->w, ico->h, ico->px, ico->w);
    ugfx_draw_string(s, gx + px + 6, gy + (gh - ugfx_char_h()) / 2, d->label,
                     uui_table_c_sel_fg(t), uui_table_c_sel_bg(t));
    if (d->copy)
        ugfx_draw_string(s, gx + gw + 2, gy, "+", uui_table_c_fg(t), uui_table_c_bg(t));
}

static int fv_ops_wheel(void *w, int notches) {
    return uui_fileview_wheel((struct uui_fileview *)w, notches);
}

// The details view is the table's: its columns' rects and layout too.
static void ops_describe(const void *w, const struct uui_describe *d) {
    const struct uui_fileview *fv = (const struct uui_fileview *)w;
    if (fv->mode == UUI_FILEVIEW_DETAILS) uui_table_ops.describe(&fv->table, d);
    else uui_describe_int(d, "selected", fv->table.selected);
}

// The inner field's, for the shared edit menu (ui/uui_widget.h).
static int fileview_edit_target(void *w, int cx, int cy, struct uui_edit_target *out) {
    struct uui_fileview *p = (struct uui_fileview *)w;
    if (!p->renaming) return 0;   // the field shows only then
    return uui_textbox_edit_target(&p->rename_box, cx, cy, out);
}

const struct uui_widget_ops uui_fileview_ops = {
    .natural_size = fv_ops_natural_size,
    .set_geometry = fv_ops_set_geometry,
    .bounds = fv_ops_bounds,
    .draw = fv_ops_draw,
    .hit = fv_ops_hit,
    .key = fv_ops_key,
    .accepts_focus = fv_ops_accepts_focus,
    .set_focused = fv_ops_set_focused,
    .press = fv_ops_press,
    .motion = fv_ops_motion,
    .release = fv_ops_release,
    .wheel = fv_ops_wheel,
    .cursor = fv_ops_cursor,
    .damage = fv_ops_damage,
    .context_menu = fv_ops_context_menu,
    .describe     = ops_describe,
    .drag_start = fv_ops_drag_start,
    .drag_end   = fv_ops_drag_end,
    .drag_over  = fv_ops_drag_over,
    .drop       = fv_ops_drop,
    .drag_draw  = fv_ops_drag_draw,
    .drop_name  = fv_ops_drop_name,
    .drop_says  = fv_ops_drop_says,
    .edit_target = fileview_edit_target,
};
