#ifndef ULIB_UWINVIEW_H
#define ULIB_UWINVIEW_H

#include <stdint.h>
#include "win_proto.h"   // WIN_TEXT_MAX, WIN_APP_ID_LEN
#include "query_abi.h"   // QUERY_PROCPATH_MAX

#ifdef __cplusplus
extern "C" {
#endif

// THE WINDOW LIST AS THE COMPOSITOR PUBLISHES IT, for the desktop shell's
// taskbar (docs/design/deskshell-design.md, stage 4). toywm keeps the
// windows and which of them the strip lists; it rewrites this object when
// anything a row shows changes, and the shell only reads it -- asking for a
// change with WIN_REQ_SHELL_WIN, a window named by its `open_seq`. Plasma's
// task manager hears the same over org_kde_plasma_window_management; here
// it is one object, so a restarted shell reads the whole list at once.
//
// PRIVATE, as base/unotifyview.h's is: the compositor's, granted to the shell
// alone and opened from the compositor's pid (SHM_FROM).
//
// A SEQLOCK: `seq` is odd while the writer rewrites, and a reader retries
// across a change. `serial` moves on every change.
//
// SIZED TO THE WINDOWS: a list longer than the object holds is published in
// a new, larger one under the next GENERATION, which the name carries and
// WIN_SHELL_NEWS_WINDOWS tells the shell (its `mods`). The old one is
// unlinked; a reader that has it mapped keeps reading it until it closes.

#define WIN_VIEW_FMT   "wmwin/%d.%u"   // the compositor's pid, the generation
#define WIN_VIEW_MAGIC 0x31565757u     // 'WWV1'
// A window's program path, and its key -- path, ':', app id (uappreg.h's
// wm_app_key()) -- mirrored from the bounds that set them.
#define WIN_VIEW_PATH_MAX QUERY_PROCPATH_MAX
#define WIN_VIEW_KEY_MAX  (QUERY_PROCPATH_MAX + WIN_APP_ID_LEN)

// A row's state (`flags`).
#define WIN_VIEW_FOCUSED   0x01u   // it has the focus: its button is lit
#define WIN_VIEW_MINIMIZED 0x02u
#define WIN_VIEW_ABOVE     0x04u   // Always on Top
#define WIN_VIEW_ATTENTION 0x08u   // it asks for attention, since `attention_ns`

struct win_view_row {
    uint32_t open_seq;     // what a request names; kept over a desktop restart
    uint32_t flags;        // WIN_VIEW_*
    int32_t  progress;     // WIN_PROGRESS_*
    int32_t  permille;
    int32_t  badge;        // its count, 0 for none
    uint32_t rank;         // its place on the strip (`task_rank`): rows come in this order
    // Its place in the stack among the rows, 0 the bottom: a group's button acts
    // on its member in front.
    uint32_t z;
    // WHICH APP IT IS, as the strip groups (toywm's taskbar_same_app()): two
    // rows of one value are windows of one program -- by the identity the kernel
    // gave its process, else by its pid. Never 0.
    uint32_t group;
    uint64_t attention_ns; // monotonic ns the ask began; 0 without ATTENTION
    char title[WIN_TEXT_MAX];
    char app_id[WIN_APP_ID_LEN];
    char app_key[WIN_VIEW_KEY_MAX];   // what the strip groups by
    char path[WIN_VIEW_PATH_MAX];     // the owning program, for the icon; "" unknown
};

struct win_view {
    uint32_t magic;
    uint32_t seq;          // the seqlock
    uint32_t serial;       // bumped on every change
    uint32_t count;        // rows in `r`, in the strip's order (`rank`)
    uint32_t cap;          // rows the object holds; fixed when it is made
    uint32_t gen;          // the generation its name carries
    uint64_t bytes;        // the object's size, whole pages; fixed too
    struct win_view_row r[];
};

// The writer's (toywm). Makes the object of generation `gen` for at least
// `rows` rows -- the name unlinked from any older -- granted to nobody yet;
// NULL when it cannot. win_view_grant() lets `pid` open it: 1, or 0 when
// refused. win_view_release() unmaps one and unlinks its name; its object
// goes once no reader has it.
//
// A GRANT OUTLIVES ITS PID, and pids cycle: a reader gone is shut out by
// making the object again, never by trusting its pid not to come back.
struct win_view *win_view_create(uint32_t gen, uint32_t rows);
int  win_view_grant(const struct win_view *v, int pid);
void win_view_release(struct win_view *v);
// Around a rewrite of the mapped view: the seqlock's two halves, and `serial`.
void win_view_begin(struct win_view *v);
void win_view_commit(struct win_view *v);

// The reader's copy, its rows allocated to fit at each read.
struct win_view_list {
    uint32_t serial, gen;
    int count;
    struct win_view_row *r;
};

// Copies the compositor's (`writer`, a pid) view of generation `gen` into
// *out. Returns 1, or 0 with *out UNCHANGED when there is none to read (not
// granted, not made, gone for a newer one, or torn past retrying) -- a read
// that fails is no reason to show an empty strip. Strings are terminated here.
int  win_view_read(int writer, uint32_t gen, struct win_view_list *out);
void win_view_list_free(struct win_view_list *l);

#ifdef __cplusplus
}
#endif

#endif
