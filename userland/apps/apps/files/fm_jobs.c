// File operations: one at a time on a worker thread, the rest waiting
// their turn in a queue.
//
// One of the File Manager's units -- see fm_internal.h for what is
// where and why these share their state directly.
#include "fm_internal.h"
#include "ui/uui_filedialog.h"
#include "base/udirs.h"
#include "media/icon_cache.h"
#include "base/ufiletype.h"
#include "base/udate.h"
#include "base/human.h"
#include "base/ufileop.h"
#include "base/utrash.h"
#include "base/ufileundo.h"
#include "base/uarchive.h"
#include "ui/uui_dialog.h"
#include "ui/uui_transfers.h"
#include <pthread.h>
#include "media/uclip.h"
#include "base/ulog.h"
#include "kpath.h"
#include "base/uwalk.h"
#include "base/ugrow.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

// --- the job queue ----------------------------------------------------
//
// ONE CHILD AT A TIME, over a QUEUE. Marking a set of files means an
// operation is N operations, and running them concurrently would need N
// pids, N exit codes and a way to say which one failed -- with one
// status line to say it in. Sequential is also what a person expects
// from a progress that counts "3 of 7".
//
// THE PATHS ARE SNAPSHOT WHEN THE QUEUE IS BUILT, not read from the
// marks as it runs. Marks name ROWS, re-applied by path on every reload
// (ui/uui_fileview.h), and this app reloads whenever SYS_FS_GENERATION
// moves -- which a copy in progress makes it do, so the set under a
// running job shifts as files arrive and go.
//
// THE RUNNING JOB'S ARRAYS GROW TO ITS ITEMS (job_reserve(), base/ugrow.h)
// -- they held 64 -- and only while no job runs: the worker reads them.
// Its strings are heap and the job's own, freed when the NEXT job begins
// (job_begin()): the finished job's are read after g_job_count drops.
static char g_job_what[32];
static char **g_job_path;
static int *g_job_isdir;
static int g_job_path_cap, g_job_isdir_cap;
static int g_job_owned;   // the path and result slots holding strings
int g_job_count, g_job_at;
static int g_job_op;
static char *g_job_dest;
static int g_job_failures;
// How many items the worker got through -- all of them unless it was
// cancelled. A cancelled job's undo covers these and no more.
static int g_job_ran;
// WHERE EACH ITEM ENDED UP, written by the worker: the final path of a
// move or copy, an item's place in the bin, NULL when nothing was done or
// the step could not be safely undone. What the undo journal records.
static char **g_job_result;
static int g_job_result_cap;
// What to do once an extraction is done: 1 go to the folder, 2 open the
// one file (opening a member of an archive extracts it to /tmp first,
// Explorer's way).
static int g_extract_then;
static char *g_extract_open;
// An Undo or Redo running as a job: the journal entry and the direction.
static struct ufu_op *g_job_undo;
// A compress's own facts: what to make, and whether to rename it after.
static int g_cmp_kind, g_cmp_level, g_cmp_rename;
static char *g_cmp_out;
static int g_job_redo;

static const char *job_dest(void) { return g_job_dest ? g_job_dest : ""; }

// `*field` becomes a copy of `s` (NULL for none); 0 (logged) out of memory.
static int keep_str(char **field, const char *s) {
    if (upath_set(field, s)) return 1;
    ulogf("files: out of memory keeping %s\n", s);
    return 0;
}

// --- jobs -------------------------------------------------------------
//
// A path handed to a CHILD goes as an argv vector (sys_spawn_argv(),
// uapp_spawn()), never through sys_spawn()'s string, which splits on
// whitespace -- names with spaces exist (F2 can make one).
// --- operations waiting their turn ---------------------------------
//
// A SECOND COPY WAITS rather than being refused "busy". Windows runs
// them side by side in one dialog and Dolphin as separate jobs; one
// worker here runs them in turn, which is what "3 of 7" can say
// honestly and what a single disk does fastest anyway. Only copy, move
// and delete wait: an archive, an Undo or Empty the bin carries state
// beyond a list of paths, and stays "busy".
//
// EVERY BUILDER COLLECTS INTO g_stage FIRST, never into the running
// job's g_job_* -- which a builder writing them while the worker reads
// them would corrupt. stage_take() then makes it the running job, queues
// it or drops it.
struct pending {
    int op;
    char what[32];
    char *dest;                   // heap; NULL when it could not be had
    int count, cap;
    char **path;                  // heap paths, grown to fit
    int *isdir;
};
static struct pending g_stage;
static struct pending g_del_ops;  // what an open Delete card names (do_delete)
static struct pending *g_queue;   // waiting, oldest first; main thread only
static int g_nqueue, g_queue_cap;

static void stage_free(struct pending *p) {
    for (int i = 0; i < p->count; i++) free(p->path[i]);   // NULL once a job took it
    free(p->path);
    free(p->isdir);
    free(p->dest);
    memset(p, 0, sizeof *p);
}

static void stage_begin(int op, const char *what, const char *dest) {
    stage_free(&g_stage);
    g_stage.op = op;
    strlcpy(g_stage.what, what, sizeof g_stage.what);
    g_stage.dest = strdup(dest);   // NULL: stage_take() drops it
}

static int stage_add(const char *path, int isdir) {
    struct pending *p = &g_stage;
    char *copy = strdup(path);
    if (!copy) { ulogf("files: out of memory at %d items\n", p->count); return 0; }
    if (p->count == p->cap) {
        int cap = p->cap ? p->cap * 2 : 16;
        void *np = realloc(p->path, sizeof p->path[0] * (size_t)cap);
        if (!np) { ulogf("files: out of memory at %d items\n", p->count); free(copy); return 0; }
        p->path = np;
        void *ni = realloc(p->isdir, sizeof p->isdir[0] * (size_t)cap);
        if (!ni) { ulogf("files: out of memory at %d items\n", p->count); free(copy); return 0; }
        p->isdir = ni;
        p->cap = cap;
    }
    p->path[p->count] = copy;
    p->isdir[p->count++] = isdir;
    return 1;
}

static int queueable(int op) {
    return op == CMD_COPY || op == CMD_MOVE || op == CMD_TRASH || op == CMD_DELETE;
}

// A FOLDER INTO ITSELF, refused before a byte moves: the engine would
// copy the tree into its own child until the disk filled. Checked where
// every copy and move is accepted, so a queued one cannot slip past it.
static int into_itself(const struct pending *p) {
    if (p->op != CMD_COPY && p->op != CMD_MOVE) return 0;
    for (int i = 0; i < p->count; i++) {
        size_t n = strlen(p->path[i]);
        if (strncmp(p->dest, p->path[i], n) == 0 && (p->dest[n] == '\0' || p->dest[n] == '/'))
            return 1;
    }
    return 0;
}

static int job_reserve(int n);

// The last job's strings go; the arrays stay for the next. Never while
// one runs: the worker reads them.
static void job_clear(void) {
    for (int i = 0; i < g_job_owned; i++) {
        free(g_job_path[i]);
        free(g_job_result[i]);
        g_job_path[i] = g_job_result[i] = 0;
    }
    g_job_owned = 0;
    free(g_job_dest);
    g_job_dest = 0;
}

// A new running job's head, the last one's strings gone and `dest`
// copied. 0 (said) out of memory, and then there is no job.
static int job_begin(int op, const char *what, const char *dest) {
    job_clear();
    g_job_count = g_job_at = g_job_failures = 0;
    g_job_op = op;
    strlcpy(g_job_what, what, sizeof g_job_what);
    if ((g_job_dest = strdup(dest))) return 1;
    ulogf("files: out of memory starting %s\n", what);
    set_note("not enough memory");
    return 0;
}

// `path` (heap, the job's from now on) as the next item; reserved first.
static void job_take(char *path, int isdir) {
    g_job_path[g_job_count] = path;
    g_job_result[g_job_count] = 0;
    g_job_isdir[g_job_count++] = isdir;
    g_job_owned = g_job_count;
}

// The running job, from a staged or a queued one, whose paths it takes.
// Out of memory runs the items that fit and logs the rest.
static void install(struct pending *p) {
    if (!job_begin(p->op, p->what, p->dest ? p->dest : "")) return;
    int fit = job_reserve(p->count);
    for (int i = 0; i < p->count && g_job_count < fit; i++) {
        job_take(p->path[i], p->isdir[i]);
        p->path[i] = 0;
    }
    if (p->count > fit) ulogf("files: out of memory, %d of %d items run\n", fit, p->count);
}

enum { STAGE_DROPPED, STAGE_RUN, STAGE_QUEUED };

// g_stage made the running job (STAGE_RUN: the caller starts it), queued
// behind it, or dropped with a note.
static int stage_take(void) {
    if (g_stage.count == 0) { stage_free(&g_stage); return STAGE_DROPPED; }
    if (!g_stage.dest) {
        ulogf("files: out of memory staging %s\n", g_stage.what);
        set_note("not enough memory");
        stage_free(&g_stage);
        return STAGE_DROPPED;
    }
    // A VIEW IS NOT A FOLDER: "recent:/" or a search's results
    // as a destination would reach the engine as a RELATIVE path and make
    // a file called "recent:" in the working directory.
    if ((g_stage.op == CMD_COPY || g_stage.op == CMD_MOVE || g_stage.op == CMD_EXTRACT) &&
        g_stage.dest[0] != '/') {
        set_note(g_stage.op == CMD_MOVE ? "cannot move into that view" : "cannot copy into that view");
        stage_free(&g_stage);
        return STAGE_DROPPED;
    }
    if (into_itself(&g_stage)) {
        set_note("cannot move a folder into itself");
        stage_free(&g_stage);
        return STAGE_DROPPED;
    }
    if (g_job_count > 0) {
        if (!queueable(g_stage.op) || !UGROW(g_queue, g_queue_cap, g_nqueue + 1)) {
            set_note("busy");
            stage_free(&g_stage);
            return STAGE_DROPPED;
        }
        ulogf("files: queued %s, %d item%s, behind %s\n", g_stage.what, g_stage.count,
              g_stage.count == 1 ? "" : "s", g_job_what);
        g_queue[g_nqueue++] = g_stage;
        memset(&g_stage, 0, sizeof g_stage);   // the queue owns its arrays now
        set_note("queued");
        return STAGE_QUEUED;
    }
    install(&g_stage);
    stage_free(&g_stage);
    return g_job_count > 0 ? STAGE_RUN : STAGE_DROPPED;
}

// 1 when `fv`'s operands are the running job and the caller should start
// it; 0 when they were queued (nothing more to do) or there were none.
// `fv`'s operands -- the marks, else the selection -- into g_stage.
static void stage_operands(int op, const char *what, struct uui_fileview *fv, const char *dest) {
    stage_begin(op, what, dest);
    int marks = uui_fileview_mark_count(fv);
    for (int i = 0; i < (marks ? marks : 1); i++) {
        char *path = marks ? uui_fileview_marked_path(fv, i) : uui_fileview_selected_path(fv);
        int isdir = marks ? uui_fileview_marked_is_dir(fv, i) : uui_fileview_selected_is_dir(fv);
        int ok = !path || stage_add(path, isdir);
        free(path);
        if (!ok) break;
    }
}

static int queue_from(int op, const char *what, struct uui_fileview *fv,
                      const char *dest) {
    stage_operands(op, what, fv, dest);
    if (g_stage.count == 0) { set_note("nothing selected"); stage_free(&g_stage); return 0; }
    return stage_take() == STAGE_RUN;
}

// The commander's verbs: the ACTIVE pane's operands into the OTHER pane.
static int queue_from_selection(int op, const char *what) {
    return queue_from(op, what, active(), uui_fileview_dir(other()));
}

static int start_job(void);   // defined with the worker, below

// The queue from a list of PATHS -- a drop whose source is another
// window, whose files are in the drag slot rather than in a pane.
static int queue_from_paths(int op, const char *what, const struct uclip *c,
                            const char *dest) {
    stage_begin(op, what, dest);
    for (int i = 0; i < uclip_count(c); i++) {
        const char *p = uclip_path(c, i);
        if (!p) break;
        struct sys_stat st;
        if (!stage_add(p, sys_stat(p, &st) == 0 && st.is_dir)) break;
    }
    if (g_stage.count == 0) { set_note("nothing to drop"); stage_free(&g_stage); return 0; }
    return stage_take() == STAGE_RUN;
}

static void drop_extern(const struct uclip *c, const char *dest, int copy) {
    // Dropped on the Recycle Bin: deleted, the way a drop on Explorer's
    // bin is -- copy or not.
    if (strcmp(dest, FM_BIN) == 0) {
        if (queue_from_paths(CMD_TRASH, "Delete", c, "")) start_job();
        return;
    }
    if (!queue_from_paths(copy ? CMD_COPY : CMD_MOVE, copy ? "Copy" : "Move", c, dest))
        return;
    for (int i = 0; i < g_job_count; i++) {
        size_t n = strlen(g_job_path[i]);
        const char *jd = job_dest();
        if (strncmp(jd, g_job_path[i], n) == 0 && (jd[n] == '\0' || jd[n] == '/')) {
            g_job_count = 0;
            set_note("cannot move a folder into itself");
            return;
        }
    }
    start_job();
}

void do_drop_extern(const char *dest, int copy) {
    static struct uclip c;
    uclip_drag_load(&c);
    drop_extern(&c, dest, copy);
    uclip_free(&c);
}

void do_drop(struct uui_fileview *src, const char *dest, int copy) {
    if (strcmp(dest, FM_BIN) == 0) {
        if (queue_from(CMD_TRASH, "Delete", src, "")) start_job();
        return;
    }
    // Where they already are is a no-op said out loud, for the one
    // target (a tree node) that does not know the items' directory --
    // asked BEFORE staging, so a drop made while another job runs is not
    // queued as a move of the files onto themselves.
    if (strcmp(dest, uui_fileview_dir(src)) == 0) {
        set_note("already there");
        return;
    }
    // A folder dropped into itself (a tree node under the folder being
    // dragged, the case the target cannot see) is stage_take()'s refusal.
    if (!queue_from(copy ? CMD_COPY : CMD_MOVE, copy ? "Copy" : "Move", src, dest))
        return;
    start_job();
}

// --- the clipboard ----------------------------------------------------
//
// Ctrl+C and Ctrl+X put the marked set (or the selection) on the system
// clipboard; Ctrl+V acts on it. A CUT MOVES NOTHING until the paste --
// Explorer's and Dolphin's rule, and the reason the files are still
// where they were until then.
//
// This does NOT replace F5/F6. The commander's two-pane copy needs no
// carrier at all and stays the faster gesture; the clipboard is what
// lets a copy cross a navigation, which is the thing two panes cannot
// do.
static int clip_put(int op, const char *what) {
    struct uui_fileview *fv = active();
    static struct uclip c;
    uclip_begin(&c, op);

    int marks = uui_fileview_mark_count(fv);
    int n = 0, refused = 0;
    for (int i = 0; i < (marks ? marks : 1) && !refused; i++) {
        char *path = marks ? uui_fileview_marked_path(fv, i) : uui_fileview_selected_path(fv);
        if (path && uclip_add(&c, path)) n++;
        else if (path) refused = 1;
        free(path);
    }

    if (n == 0) { set_note("nothing selected"); return 0; }
    // A REFUSAL IS SAID OUT LOUD and puts nothing on the clipboard: a
    // partial cut set pasted is files silently left behind.
    if (refused || !uclip_commit(&c)) {
        set_note("the clipboard could not take them");
        ulogf("files: clipboard refused %d entries\n", n);
        return 0;
    }
    set_notef("%s %d item%s", what, n,
              n == 1 ? "" : "s");
    return 1;
}

void clip_copy(void) { clip_put(UCLIP_COPY, "Copied"); }
void clip_cut(void)  { clip_put(UCLIP_CUT, "Cut"); }

// The paste. The destination is the ACTIVE pane's directory -- where you
// are -- which is both Explorer's rule and the commander's.
static void paste_from(const struct uclip *c) {
    int op = uclip_op(c), n = uclip_count(c);
    ulogf("files: paste op=%d n=%d jobs=%d into %s\n", op, n, g_job_count,
          uui_fileview_dir(active()));
    if (op == UCLIP_NONE || n == 0) { set_note("clipboard is empty"); return; }

    stage_begin(op == UCLIP_CUT ? CMD_MOVE : CMD_COPY, op == UCLIP_CUT ? "Move" : "Copy",
                uui_fileview_dir(active()));
    for (int i = 0; i < n; i++) {
        const char *src = uclip_path(c, i);
        if (!src) break;
        // PASTING INTO THE DIRECTORY A FILE IS ALREADY IN would ask
        // /bin/cp to copy a file onto itself. Skipped rather than
        // refused: pasting a mixed set where one happens to be here
        // should still move the rest.
        char *dir = upath_dirname(src);
        if (!dir) {
            ulogf("files: out of memory staging %s\n", src);
            set_note("not enough memory");
            stage_free(&g_stage);
            return;
        }
        int here = g_stage.dest && strcmp(dir, g_stage.dest) == 0;
        free(dir);
        if (here) continue;
        if (!stage_add(src, 0)) break;   // the engine asks a path what it is
    }

    if (g_stage.count == 0) { set_note("already here"); stage_free(&g_stage); return; }
    int took = stage_take();
    if (took == STAGE_DROPPED) return;

    // A CUT IS SPENT BY ITS PASTE. Explorer clears the clipboard after a
    // cut-paste for the reason that matters: the files are no longer
    // where the clipboard says they are, so a second paste would fail
    // on every one of them.
    if (op == UCLIP_CUT) { (void)uclip_clear(); refresh_dim(); }
    if (took == STAGE_RUN) start_job();
}

void clip_paste(void) {
    static struct uclip c;
    uclip_load(&c);
    paste_from(&c);
    uclip_free(&c);
}

// --- the worker -------------------------------------------------------
//
// THE OPERATION RUNS ON A THREAD, not on the event loop and not in a
// spawned child. A loop here would freeze the window (CLAUDE.md's
// long-work rule); a child cannot report progress, be cancelled, or be
// asked anything. A thread can do all three, and base/ufileop.h is the
// engine it drives -- the same one /bin/cp runs, so the copying is
// still tested as text at a prompt.
//
// **THE WORKER TOUCHES NOTHING IN TOYKIT.** It writes into the block
// below under `g_lock` and posts; every widget, every draw and every
// decision happens on the main thread (ui/uapp.h's rule). The one thing
// it reads without the lock is `g_cancel`, which is a single int that
// only ever goes 0 -> 1.
static pthread_t g_worker;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct ufileop g_engine;     // ~30 KB; the worker's alone
// g_app is fm_internal.h's now -- one app pointer, set in on_open(),
// used here for uapp_post and by files.c for uapp_spawn.

static volatile int g_running;      // a job is in flight
static int g_worker_joinable;       // g_worker is a thread nobody has joined yet
static volatile int g_cancel;       // the main thread asked it to stop

// Progress. Written by the worker under the lock and read by the main
// thread ON ITS TICK -- NOT posted per chunk, which at 4 KB a post
// would be thousands of events for one file. A status line does not
// need finer than the tick it is already drawn on.
static char g_cur_name[ULIST_NAME_MAX];   // a basename
static unsigned long long g_cur_done, g_cur_size;
static int g_cur_index;
// THE WHOLE OPERATION IN BYTES, for a copy or a move: counted before the
// first byte moves (g_counting while it is), then advanced per chunk.
// Explorer's "Calculating..." pass, and the only way a bar can say how
// far through ALL of it rather than through one file.
static int g_counting, g_by_bytes;
static unsigned long long g_bytes_total, g_bytes_done;
static unsigned long long *g_item_bytes;
static int g_item_bytes_cap;

// Every per-item array of the running job grown to `n` items (at least
// one: an archive's or compress's single result). How many fit -- `n`,
// or fewer when memory ran out. Never while a job runs.
static int job_reserve(int n) {
    if (n < 1) n = 1;
    int ok = UGROW(g_job_path, g_job_path_cap, n);
    ok &= UGROW(g_job_isdir, g_job_isdir_cap, n);
    ok &= UGROW(g_job_result, g_job_result_cap, n);
    ok &= UGROW(g_item_bytes, g_item_bytes_cap, n);
    if (ok) return n;
    int fit = g_job_path_cap;
    if (g_job_isdir_cap < fit) fit = g_job_isdir_cap;
    if (g_job_result_cap < fit) fit = g_job_result_cap;
    if (g_item_bytes_cap < fit) fit = g_item_bytes_cap;
    return fit;
}
static unsigned long long g_item_base;    // bytes of the items before this one
static unsigned long long g_file_base;    // ...and of this item's files before this file
static unsigned long long g_file_size;
static char *g_file_path;   // the worker's alone, heap
// PAUSED by the person: the worker waits between chunks, holding no lock.
// Written by the main thread, a single int, read without the lock.
static volatile int g_paused;

// The conflict handshake. The worker parks here until the main thread
// answers -- see fm_conflict_answer().
static volatile int g_conflict_pending;
static volatile int g_conflict_answer = -1;
static int g_item_first;   // the FIRST conflict answer this item drew, -1 for none
static char *g_conflict_src, *g_conflict_dst;   // heap, replaced under g_lock per question
static char g_conflict_rename[ULIST_NAME_MAX];  // a basename

// --- the policy the worker supplies to the engine ---------------------

// WAITING FOR THE PERSON IS NOT WORK: the job's count (uapp_thread_start)
// is let go while it waits on a pause or a question, so a test can act
// on the window then -- and taken again when it goes on.
static void waiting_for_user(int on) {
    if (on) uapp_work_end(g_app);
    else uapp_work_begin(g_app);
}

// Waits out a pause; 0 once cancelled.
static int pause_point(void) {
    if (!g_paused || g_cancel) return !g_cancel;
    waiting_for_user(1);
    while (g_paused && !g_cancel) sys_sleep_ms(50);
    waiting_for_user(0);
    return !g_cancel;
}

static int worker_progress(void *ctx, const char *path,
                            uint64_t done, uint64_t total) {
    (void)ctx;
    pthread_mutex_lock(&g_lock);
    strlcpy(g_cur_name, k_path_basename(path), sizeof g_cur_name);
    g_cur_done = done;
    g_cur_size = total;
    // A NEW FILE: the one before it is whole. The engine reports per
    // chunk and by path, and a file of no bytes is never reported at all.
    if (!g_file_path || strcmp(path, g_file_path) != 0) {
        g_file_base += g_file_size;
        g_file_size = total;
        free(g_file_path);
        g_file_path = strdup(path);   // NULL out of memory: the next chunk counts as a new file
    }
    if (g_by_bytes) {
        unsigned long long at = g_item_base + g_file_base + done;
        unsigned long long end = g_item_base + g_item_bytes[g_cur_index];
        g_bytes_done = at < end ? at : end;   // a file that grew mid-copy
    }
    pthread_mutex_unlock(&g_lock);
    return pause_point();  // 0 cancels the whole operation
}

// One item's bytes: a file's size, a folder's files summed (base/uwalk.h).
static int count_visit(void *ctx, const char *path, const struct ulist_entry *e) {
    (void)path;
    if (g_cancel) return -1;
    if (!e->is_dir) *(unsigned long long *)ctx += e->size;
    return 1;
}

static unsigned long long item_bytes(const char *path, int isdir) {
    unsigned long long n = 0;
    struct sys_stat st;
    if (!isdir && sys_stat(path, &st) == 0 && !st.is_dir) return st.size;
    static struct uwalk w;   // several KB; the worker's alone
    if (uwalk_begin(&w, path))
        while (!g_cancel && uwalk_step(&w, count_visit, &n)) {
            pthread_mutex_lock(&g_lock);
            g_bytes_total = g_item_base + n;   // the count, as it grows
            pthread_mutex_unlock(&g_lock);
        }
    uwalk_end(&w);
    return n;
}

static void count_job(void) {
    pthread_mutex_lock(&g_lock);
    g_by_bytes = g_job_op == CMD_COPY || g_job_op == CMD_MOVE;
    g_bytes_total = g_bytes_done = g_item_base = 0;
    g_counting = g_by_bytes;
    pthread_mutex_unlock(&g_lock);
    if (!g_by_bytes) return;
    unsigned long long sum = 0;
    for (int i = 0; i < g_job_count && !g_cancel; i++) {
        g_item_base = sum;   // item_bytes() reports the running total from it
        g_item_bytes[i] = item_bytes(g_job_path[i], g_job_isdir[i]);
        sum += g_item_bytes[i];
    }
    pthread_mutex_lock(&g_lock);
    g_bytes_total = sum;
    g_item_base = 0;
    g_counting = 0;
    pthread_mutex_unlock(&g_lock);
}

// A POST THE WORKER CANNOT LOSE: uapp_post() refuses when the app's queue
// is full (searches, thumbnails and sizes post to it too), and a dropped
// DONE leaves the job "running" forever, a dropped CONFLICT a card nobody
// was shown. So it waits for room; the main thread drains the queue --
// UNLESS the main thread is in fm_job_stop_all()'s join, draining
// nothing: the window is closing, nobody reads the post, and waiting
// would hang the close.
static volatile int g_stopping;
static void post_surely(int code) {
    while (!uapp_post(g_app, code, 0) && !(code == POST_CONFLICT && g_cancel) && !g_stopping)
        sys_sleep_ms(10);
}

static void worker_error(void *ctx, const char *path, int err) {
    (void)ctx;
    // COUNTED, not shown one by one: a tree with fifty unreadable files
    // would otherwise be fifty dialogs. The count reaches the status
    // line and the detail reaches the log.
    pthread_mutex_lock(&g_lock);
    g_job_failures++;
    pthread_mutex_unlock(&g_lock);
    ulogf("files: %s: errno %d\n", path, err);
}

static int worker_conflict(void *ctx, const char *src, const char *dst,
                            char *rename_out, int cap) {
    (void)ctx;
    char *s = strdup(src), *d0 = strdup(dst);
    if (!s || !d0) {   // a card that cannot name the files asks nothing
        free(s);
        free(d0);
        worker_error(0, dst, ENOMEM);
        return UFILEOP_SKIP;
    }
    pthread_mutex_lock(&g_lock);
    free(g_conflict_src);
    free(g_conflict_dst);
    g_conflict_src = s;
    g_conflict_dst = d0;
    g_conflict_rename[0] = '\0';
    g_conflict_answer = -1;
    g_conflict_pending = 1;
    pthread_mutex_unlock(&g_lock);

    post_surely(POST_CONFLICT);

    // PARKED BY SLEEPING, not by pthread_cond_wait, and not by yielding.
    // This wait lasts as long as a person takes to read a dialog --
    // seconds, sometimes minutes -- chosen while cond_wait spun on
    // sys_yield() (it parks on a futex since d9369aa9, so a condition
    // variable would do now). 30 ms is invisible to a human and costs nothing.
    // `< 0` IS THE WAIT, not `!answer`. -1 is the no-answer sentinel and
    // it is TRUTHY, so `!g_conflict_answer` fell through instantly: the
    // worker never waited, read -1 as a decision, and overwrote the file
    // while the dialog was still on screen asking about it.
    waiting_for_user(1);
    while (g_conflict_answer < 0 && !g_cancel) sys_sleep_ms(30);
    waiting_for_user(0);
    if (g_cancel) {
        pthread_mutex_lock(&g_lock);
        g_conflict_pending = 0;   // nobody is asking any more: no card to raise later
        pthread_mutex_unlock(&g_lock);
        return UFILEOP_CANCEL;
    }

    pthread_mutex_lock(&g_lock);
    int d = g_conflict_answer;
    if (g_item_first < 0) g_item_first = d;
    if (d == UFILEOP_RENAME) strlcpy(rename_out, g_conflict_rename, (size_t)cap);
    g_conflict_pending = 0;
    pthread_mutex_unlock(&g_lock);
    ulogf("files: conflict answered d=%d name=%s\n", d,
          d == UFILEOP_RENAME ? rename_out : "-");
    return d;
}

// --- extraction (the inside of a .zip, fm_zip.c) --------------------------

// Every folder of `path` that is not there yet. 0, or -errno.
static int mkdirs(const char *path) {
    char *p = strdup(path);
    if (!p) return -ENOMEM;
    int rc = 0;
    for (char *s = p + 1; !rc; s++) {
        if (*s == '/' || !*s) {
            char c = *s;
            *s = '\0';
            struct sys_stat st;
            if (sys_stat(p, &st) != 0 && sys_mkdir(p) != 0) rc = -sys_errno();
            *s = c;
            if (!c) break;
        }
    }
    free(p);
    return rc;
}

struct xjob { const char *archive, *prefix, *dest; size_t plen, cut; };

static int x_progress(void *ctx, unsigned long long done, unsigned long long total) {
    (void)ctx;
    pthread_mutex_lock(&g_lock);
    g_cur_done = (unsigned long)done;
    if (total) g_cur_size = (unsigned long)total;
    pthread_mutex_unlock(&g_lock);
    return g_cancel;   // non-zero stops
}

// One member, if it is the item or under it: routed under `dest` by its
// name from the item's PARENT on, so the item keeps its own name. A
// folder's record is made here and passed by.
static char *x_route(void *ctx, const struct uarchive_entry *e) {
    struct xjob *x = ctx;
    const char *name = e->name;
    if (g_cancel) return 0;
    if (x->plen && strcmp(name, x->prefix) &&
        (strncmp(name, x->prefix, x->plen) || name[x->plen] != '/')) return 0;
    char *out;
    if (asprintf(&out, "%s/%s", x->dest, name + x->cut) < 0) {
        worker_error(0, name, ENOMEM);
        return 0;
    }
    size_t l = strlen(out);
    if (e->is_dir) {
        if (l && out[l - 1] == '/') out[l - 1] = '\0';
        if (mkdirs(out)) worker_error(0, out, EIO);
        free(out);
        return 0;
    }
    char *parent = upath_dirname(out);
    if (!parent) { worker_error(0, out, ENOMEM); free(out); return 0; }
    mkdirs(parent);
    // SOMETHING IS THERE ALREADY: the same Replace-or-skip card a copy
    // gets, never a silent overwrite -- the archive's writer replaces
    // the target once the member is verified (uzip.c, utar.c). Opening a
    // member (then == 2) writes a scratch copy, which is replaced unasked.
    struct sys_stat st;
    int take = 1;
    if (g_extract_then != 2 && sys_stat(out, &st) == 0) {
        char rn[ULIST_NAME_MAX], *src = 0;
        int d = asprintf(&src, "%s%s/%s", FM_ARC, x->archive, name) < 0 ? UFILEOP_SKIP
              : worker_conflict(0, src, out, rn, sizeof rn);
        free(src);
        char *to = d == UFILEOP_RENAME && ufileop_name_ok(rn) ? upath_join(parent, rn) : 0;
        if (d == UFILEOP_CANCEL) {
            g_cancel = 1;
            take = 0;
        } else if (d == UFILEOP_SKIP) {
            take = 0;
        } else if (d == UFILEOP_RENAME && !to) {
            worker_error(0, out, EINVAL);
            take = 0;
        } else if (d == UFILEOP_RENAME) {
            free(out);
            out = to;
            to = 0;
        } else if (d == UFILEOP_OVERWRITE && st.is_dir) {   // a member cannot replace a folder
            worker_error(0, out, EISDIR);
            take = 0;
        }
        free(to);
    }
    free(parent);
    if (!take) { free(out); return 0; }
    pthread_mutex_lock(&g_lock);
    strlcpy(g_cur_name, k_path_basename(out), sizeof g_cur_name);
    g_cur_size = (unsigned long)e->size;
    pthread_mutex_unlock(&g_lock);
    return out;
}

static void extract_one(const char *item, const char *dest) {
    char err[96];
    const char *inner;
    char *archive = arc_split(item, &inner);
    if (!archive) { worker_error(0, item, EINVAL); return; }
    struct xjob x = { archive, inner, dest, strlen(inner), 0 };
    const char *slash = strrchr(inner, '/');
    x.cut = slash ? (size_t)(slash - inner) + 1 : 0;   // the item's parent, cut off
    // ONE PASS over the archive for all the members: a tar has no index.
    int rc = uarchive_extract_many(archive, x_route, &x, x_progress, 0, err, sizeof err);
    if (rc < 0 && !g_cancel) {
        worker_error(0, archive, -rc);
        ulogf("files: extract %s: %s\n", archive, err);
    }
    free(archive);
}

static int c_progress(void *ctx, unsigned long long done, unsigned long long total) {
    (void)ctx;
    pthread_mutex_lock(&g_lock);
    g_cur_done = (unsigned long)done;
    g_cur_size = (unsigned long)total;
    pthread_mutex_unlock(&g_lock);
    return g_cancel;
}

// ALL the items into one archive, run once rather than per item: the
// archive is the single result, and every member is named from the
// folder they share.
static void compress_all(void) {
    const char **names = malloc(sizeof *names * (size_t)(g_job_count ? g_job_count : 1));
    if (!names) { worker_error(0, g_cmp_out, ENOMEM); return; }
    for (int i = 0; i < g_job_count; i++) names[i] = k_path_basename(g_job_path[i]);
    pthread_mutex_lock(&g_lock);
    strlcpy(g_cur_name, k_path_basename(g_cmp_out), sizeof g_cur_name);
    pthread_mutex_unlock(&g_lock);
    char err[128];
    int rc = uarchive_create(g_cmp_out, g_cmp_kind, g_cmp_level, job_dest(), names, g_job_count,
                             c_progress, 0, err, sizeof err);
    free(names);
    if (rc < 0) {
        if (!g_cancel) worker_error(0, g_cmp_out, -rc);
        ulogf("files: compress %s: %s\n", g_cmp_out, err);
        return;
    }
    g_job_result[0] = strdup(g_cmp_out);   // NULL: made, but not undoable
}

static void *worker_main(void *arg) {
    (void)arg;
    struct ufileop_policy policy = {
        .on_conflict = worker_conflict,
        .on_progress = worker_progress,
        .on_error = worker_error,
        // A copy keeps its date, as Explorer's and Dolphin's do, and is
        // its maker's; a move to another disk keeps what a rename would.
        .keep = g_job_op == CMD_COPY ? UFILEOP_KEEP_TIME : UFILEOP_KEEP_ALL,
    };

    count_job();
    // EVERY RESULT STARTS EMPTY (job_take()): an item the loop never
    // reaches -- a Compress makes one archive in its first pass, a cancel
    // stops early -- must not hand the undo journal anything to put in
    // the bin.
    unsigned long long base = 0;
    for (int i = 0; i < g_job_count && pause_point(); i++) {
        pthread_mutex_lock(&g_lock);
        g_cur_index = i;
        g_job_at = i;
        strlcpy(g_cur_name, k_path_basename(g_job_path[i]), sizeof g_cur_name);
        g_cur_done = g_cur_size = 0;
        g_item_base = base;
        g_file_base = g_file_size = 0;
        free(g_file_path);
        g_file_path = 0;
        if (g_by_bytes) g_bytes_done = base;
        pthread_mutex_unlock(&g_lock);
        base += g_by_bytes ? g_item_bytes[i] : 0;

        g_item_first = -1;
        switch (g_job_op) {
        case CMD_COPY:
        case CMD_MOVE: {
            // A DESTINATION THAT ALREADY EXISTED is a merge or an
            // overwrite, and undoing one would recycle what was there
            // before -- so it is not recorded unless the first answer
            // renamed this item to a fresh name.
            struct sys_stat st;
            char *dest = ufileop_resolve_dest(g_job_path[i], job_dest());
            int existed = dest && sys_stat(dest, &st) == 0;
            int r = g_job_op == CMD_COPY
                  ? ufileop_copy(g_job_path[i], job_dest(), &g_engine, &policy)
                  : ufileop_move(g_job_path[i], job_dest(), &g_engine, &policy);
            if (r == UFILEOP_OK && dest && !existed) {
                g_job_result[i] = dest;
                dest = 0;
            } else if (r == UFILEOP_OK && dest && g_item_first == UFILEOP_RENAME) {
                char *dir = upath_dirname(dest);
                g_job_result[i] = dir ? upath_join(dir, g_conflict_rename) : 0;
                free(dir);
            }
            free(dest);
            break;
        }
        case CMD_DELETE:
            ufileop_remove(g_job_path[i], 1, &g_engine, &policy);
            break;
        case CMD_TRASH: {
            struct utrash_item it;
            int e = utrash_put(g_job_path[i], &it);
            if (e) worker_error(0, g_job_path[i], -e);
            else g_job_result[i] = utrash_item_path(&it);
            if (!e) utrash_item_free(&it);
            break;
        }
        case CMD_EXTRACT:
            extract_one(g_job_path[i], job_dest());
            break;
        case CMD_COMPRESS:
            compress_all();
            i = g_job_count;   // one archive for them all
            break;
        case CMD_UNDO: {
            int e = ufileundo_apply(g_job_undo, ufileundo_step_at(g_job_undo, i, g_job_redo),
                                    g_job_redo, &g_engine, &policy);
            if (e) worker_error(0, g_job_path[i], -e);
            break;
        }
        case CMD_PURGE:
            // The info file goes only once its item is gone: a half-
            // deleted folder stays listed, and Empty again finishes it.
            if (ufileop_remove(g_job_path[i], 1, &g_engine, &policy) == UFILEOP_OK &&
                utrash_forget_path(g_job_path[i]) != 0)
                worker_error(0, g_job_path[i], EIO);
            break;
        default: break;
        }
        g_job_ran = i < g_job_count ? i + 1 : g_job_count;
    }

    // "Done" means on the stick. An archive's files are not the engine's:
    // everything this program wrote, then.
    int late = ufileop_settle(&g_engine);
    if (g_job_op == CMD_EXTRACT && sys_sync() < 0) late = -EIO;
    if (late) worker_error(0, job_dest(), -late);

    pthread_mutex_lock(&g_lock);
    if (g_by_bytes && !g_cancel) g_bytes_done = g_bytes_total;
    pthread_mutex_unlock(&g_lock);
    g_running = 0;
    post_surely(POST_DONE);
    return 0;
}

// --- what the app calls -----------------------------------------------

int fm_job_running(void) { return g_running; }

int fm_conflict_pending(void) { return g_conflict_pending; }
const char *fm_conflict_src(void) { return g_conflict_src ? g_conflict_src : ""; }
const char *fm_conflict_dst(void) { return g_conflict_dst ? g_conflict_dst : ""; }

// The main thread's answer. `rename` is a basename and only read for
// UFILEOP_RENAME.
void fm_conflict_answer(int decision, const char *rename) {
    pthread_mutex_lock(&g_lock);
    if (rename) strlcpy(g_conflict_rename, rename, sizeof g_conflict_rename);
    // LAST, and after the payload: the worker wakes on this one word,
    // so anything it will read has to be in place before it is set.
    g_conflict_answer = decision;
    pthread_mutex_unlock(&g_lock);
}

void fm_job_cancel(void) { g_cancel = 1; }

void fm_job_stop_all(void) {
    for (int i = 0; i < g_nqueue; i++) stage_free(&g_queue[i]);
    g_nqueue = 0;
    g_cancel = 1;
    g_stopping = 1;
    if (g_worker_joinable) {
        pthread_join(g_worker, 0);   // short: the copy loop checks g_cancel per buffer
        g_worker_joinable = 0;
    }
}

void fm_job_pause(int paused) {
    if (!g_running) return;
    g_paused = paused ? 1 : 0;
    ulogf("files: job %s\n", paused ? "paused" : "resumed");
}

int fm_job_paused(void) { return g_running && g_paused; }

// "Copying", "Moving to the Recycle Bin" -- an operation as a row says it.
static const char *doing(int op, const char *what) {
    switch (op) {
    case CMD_COPY:     return "Copying";
    case CMD_MOVE:     return "Moving";
    case CMD_TRASH:    return "Moving to the Recycle Bin";
    case CMD_DELETE:   return "Deleting";
    case CMD_PURGE:    return !strcmp(what, "Empty") ? "Emptying the Recycle Bin" : "Deleting";
    case CMD_EXTRACT:  return "Extracting";
    case CMD_COMPRESS: return "Compressing";
    case CMD_UNDO:     return !strcmp(what, "Redo") ? "Redoing" : "Undoing";
    }
    return what;
}

static const char *icon_for(int op) {
    switch (op) {
    case CMD_MOVE:     return "tb-move";
    case CMD_TRASH: case CMD_DELETE: case CMD_PURGE: return "tb-delete";
    case CMD_EXTRACT: case CMD_COMPRESS: return "tb-archive";
    case CMD_UNDO:     return "tb-undo";
    }
    return "tb-copy";
}

// "Copying 12 items to Photos", "Copying dusk.bmp to Photos".
static void title(char *out, int cap, int op, const char *what, int count,
                  const char *first, const char *dest) {
    char items[ULIST_NAME_MAX];
    if (count == 1) strlcpy(items, k_path_basename(first), sizeof items);
    else snprintf(items, sizeof items, "%d items", count);
    if (!dest) dest = "";
    const char *where = dest[0] && (op == CMD_COPY || op == CMD_MOVE || op == CMD_EXTRACT)
                      ? k_path_basename(dest) : 0;
    if (where && !where[0]) where = "System";
    snprintf(out, (size_t)cap, "%s %s%s%s", doing(op, what), items, where ? " to " : "",
             where ? where : "");
}

// THE RATE, MEASURED HERE on the main thread from what the worker last
// recorded: sampled at most twice a second and smoothed, so one slow
// chunk does not make "about 4 s left" jump to minutes. A pause is not a
// slow second: the clock restarts on resume.
static unsigned long long g_rate, g_rate_bytes;
static uint64_t g_rate_t0;

static void rate_sample(unsigned long long done) {
    uint64_t now = sys_monotonic_ns();
    if (g_paused || g_counting || !g_rate_t0 || done < g_rate_bytes) {
        g_rate_t0 = now;
        g_rate_bytes = done;
        return;
    }
    if (now - g_rate_t0 < 500000000ull) return;
    unsigned long long inst = (done - g_rate_bytes) * 1000000000ull / (now - g_rate_t0);
    g_rate = g_rate ? (g_rate * 7 + inst * 3) / 10 : inst;
    g_rate_t0 = now;
    g_rate_bytes = done;
}

// The panel's rows: the running operation, then each one waiting.
// ROW 0 IS THE INSTALLED JOB until the main thread has finished it --
// g_job_count, not the worker's g_running, which drops a moment before
// POST_DONE is handled: a Cancel clicked in between would otherwise
// count the rows one short and take out the wrong waiting operation.
static int job_row(void) { return g_job_count > 0; }

int fm_job_rows(struct uui_xfer *out, int cap) {
    static char note[96];
    int n = 0;
    if (job_row() && n < cap) {
        struct uui_xfer *x = &out[n++];
        memset(x, 0, sizeof *x);
        pthread_mutex_lock(&g_lock);
        int counting = g_counting, by_bytes = g_by_bytes, idx = g_cur_index;
        unsigned long long total = g_bytes_total, done = g_bytes_done;
        unsigned long long cdone = g_cur_done, csize = g_cur_size;
        strlcpy(note, g_cur_name, sizeof note);
        pthread_mutex_unlock(&g_lock);
        title(x->name, sizeof x->name, g_job_op, g_job_what, g_job_count, g_job_path[0], job_dest());
        x->state = g_paused ? UUI_XFER_PAUSED : UUI_XFER_RUNNING;
        // An archive is made or unpacked in one library call that never
        // waits (base/uarchive.h), so it offers no Pause it could not keep.
        x->can_pause = g_job_op != CMD_EXTRACT && g_job_op != CMD_COMPRESS;
        x->icon = icon_for(g_job_op);
        if (counting) {
            // Nothing to measure yet: the figure is the count so far.
            char h[24];
            human_size_iec(h, sizeof h, total);
            snprintf(x->note, sizeof x->note, "counting first, %s so far", h);
        } else if (by_bytes) {
            x->got = done;
            x->total = total;
            rate_sample(done);
            x->rate = g_rate;
            strlcpy(x->note, note, sizeof x->note);
        } else if (g_job_op == CMD_EXTRACT || g_job_op == CMD_COMPRESS) {
            x->got = cdone;          // the archive's own count, in bytes
            x->total = csize;
            strlcpy(x->note, note, sizeof x->note);
        } else {
            x->items = 1;
            x->got = (unsigned long long)idx;
            x->total = (unsigned long long)g_job_count;
            strlcpy(x->note, note, sizeof x->note);
        }
    }
    for (int q = 0; q < g_nqueue && n < cap; q++) {
        const struct pending *p = &g_queue[q];
        struct uui_xfer *x = &out[n++];
        memset(x, 0, sizeof *x);
        title(x->name, sizeof x->name, p->op, p->what, p->count, p->path[0], p->dest);
        x->state = UUI_XFER_QUEUED;
        x->icon = icon_for(p->op);
    }
    return n;
}

// The taskbar button's bar for the job running, from the figures its
// Operations row shows -- read here rather than from the row, whose
// fm_job_rows() samples the rate as it goes.
void fm_job_taskbar(int *state, int *permille) {
    *state = WIN_PROGRESS_NONE;
    *permille = 0;
    if (!job_row()) return;
    pthread_mutex_lock(&g_lock);
    int counting = g_counting, by_bytes = g_by_bytes, idx = g_cur_index;
    unsigned long long total = g_bytes_total, done = g_bytes_done;
    unsigned long long cdone = g_cur_done, csize = g_cur_size;
    pthread_mutex_unlock(&g_lock);
    unsigned long long got = (unsigned long long)idx, of = (unsigned long long)g_job_count;
    if (by_bytes) { got = done; of = total; }
    else if (g_job_op == CMD_EXTRACT || g_job_op == CMD_COMPRESS) { got = cdone; of = csize; }
    if (counting || !of) {
        *state = g_paused ? WIN_PROGRESS_PAUSED : WIN_PROGRESS_BUSY;
        return;
    }
    *state = g_paused ? WIN_PROGRESS_PAUSED : WIN_PROGRESS_NORMAL;
    *permille = (int)((got < of ? got : of) * 1000ull / of);
}

int fm_job_waiting(void) { return g_nqueue; }
int fm_job_row_count(void) { return job_row() + g_nqueue; }

// Whether another name clash can follow the one being asked: an item
// after this one, or this one a folder (its files are each a question).
int fm_job_has_rest(void) {
    if (g_job_count - g_job_at > 1) return 1;
    struct sys_stat st;
    return sys_stat(g_job_path[g_job_at], &st) == 0 && st.is_dir;
}

// A row's action: row 0 is the running one while there is one.
void fm_job_action(int ev, int row) {
    int q = row - job_row();
    if (job_row() && row == 0) {
        if (ev == UUI_XFER_EV_PAUSE)  fm_job_pause(1);
        if (ev == UUI_XFER_EV_RESUME) fm_job_pause(0);
        if (ev == UUI_XFER_EV_CANCEL) fm_job_cancel();
        return;
    }
    if (ev != UUI_XFER_EV_CANCEL || q < 0 || q >= g_nqueue) return;
    ulogf("files: dequeued %s, %d items\n", g_queue[q].what, g_queue[q].count);
    stage_free(&g_queue[q]);
    memmove(&g_queue[q], &g_queue[q + 1], sizeof g_queue[0] * (size_t)(g_nqueue - q - 1));
    g_nqueue--;
}

// The status line's text, built on the MAIN thread from the same row the
// panel draws: "Copying 5 of 12 \xb7 64%".
void fm_job_status(char *out, int cap) {
    struct uui_xfer x;
    if (!fm_job_rows(&x, 1)) { out[0] = '\0'; return; }
    int pct = x.total ? (int)(x.got * 100 / x.total) : 0;
    char tail[48] = "";
    if (g_nqueue) snprintf(tail, sizeof tail, " \xb7 %d waiting", g_nqueue);
    // One item is named; several are counted, "5 of 12".
    char which[ULIST_NAME_MAX];
    if (g_job_count == 1) strlcpy(which, k_path_basename(g_job_path[0]), sizeof which);
    else snprintf(which, sizeof which, "%d of %d", g_cur_index + 1, g_job_count);
    if (x.state == UUI_XFER_PAUSED)
        snprintf(out, (size_t)cap, "%s, paused at %d%%%s", doing(g_job_op, g_job_what), pct, tail);
    else if (!x.total)
        snprintf(out, (size_t)cap, "%s %s%s", doing(g_job_op, g_job_what), which, tail);
    else
        snprintf(out, (size_t)cap, "%s %s \xb7 %d%%%s", doing(g_job_op, g_job_what), which, pct, tail);
}

static int start_job(void) {
    if (g_job_count == 0) return 0;
    g_cancel = 0;
    g_paused = 0;
    g_rate = 0;
    g_rate_t0 = 0;
    // THE LAST WORKER IS JOINED HERE, when the next one starts: it has
    // posted DONE and is returning, so the join is immediate -- and it is
    // the join that frees the thread's stack (libc/pthread.c). Joining at
    // the post instead would be the main-thread freeze this arrangement
    // exists to avoid.
    if (g_worker_joinable) {
        pthread_join(g_worker, 0);
        g_worker_joinable = 0;
    }
    g_running = 1;
    g_job_failures = g_job_ran = 0;
    if (uapp_thread_start(g_app, &g_worker, worker_main, 0) != 0) {
        // NOT LEFT INSTALLED: a job with no worker is "busy" for ever, and
        // the ones waiting behind it would never start.
        g_running = 0;
        g_job_count = g_job_at = 0;
        for (int i = 0; i < g_nqueue; i++) stage_free(&g_queue[i]);
        g_nqueue = 0;
        set_note("could not start the operation");
        ulog("files: pthread_create for the file worker FAILED\n");
        return 0;
    }
    g_worker_joinable = 1;
    return 1;
}

// Called from the tick. Returns 1 if the screen should be repainted:
// ONLY WHEN A FIGURE MOVED. A worker parked on a conflict card, or a
// paused one, changes nothing, and a repaint per tick then is a frame of
// work -- and a frame of layout log -- that shows nothing new.
int poll_job(void) {
    static unsigned long long last;
    if (!g_running) { last = 0; return 0; }
    pthread_mutex_lock(&g_lock);
    unsigned long long sig = g_bytes_done * 31 + g_bytes_total * 7 + g_cur_done * 3 +
                             (unsigned long long)g_cur_index * 1000003ull +
                             (unsigned long long)g_counting * 17 + 1;
    pthread_mutex_unlock(&g_lock);
    sig += (unsigned long long)g_paused * 5 + (unsigned long long)g_nqueue * 11;
    if (sig == last) return 0;
    last = sig;
    return 1;
}

// The post arrived: the operation is over.
int fm_job_finished(void) {
    char select_after[ULIST_NAME_MAX] = "";
    int whole = !g_cancel && !g_job_failures;
    set_notef("%s %s", g_job_what,
              g_cancel ? "cancelled" : (g_job_failures ? "FAILED" : "done"));
    if (g_job_op == CMD_EXTRACT && !g_cancel && !g_job_failures) {
        int then = g_extract_then;
        g_extract_then = 0;
        if (then == 1) {
            g_job_count = g_job_at = 0;
            fm_goto(g_active, job_dest());   // fm_goto() copies it
        } else if (then == 2) {
            g_job_count = g_job_at = 0;
            if (g_extract_open) open_path(g_extract_open);
        } else if (then == 3) {
            // Extract here: stay, and show the folder it made selected --
            // after the reload below, which would otherwise drop it.
            strlcpy(select_after, k_path_basename(job_dest()), sizeof select_after);
        }
    }
    // A CANCELLED job still did its first items: the journal records
    // those (and a stopped Undo moves past the steps it ran), or Ctrl+Z
    // would reach past them to an older operation.
    int ran = g_cancel ? g_job_ran : g_job_count;
    if (g_job_op == CMD_UNDO) undo_applied(g_job_redo, g_job_failures, ran);
    else undo_record_job(g_job_op, g_job_what, g_job_path, g_job_result, ran, job_dest());
    int compressed = g_job_op == CMD_COMPRESS && !g_cancel && !g_job_failures &&
                     g_job_owned > 0 && g_job_result[0];
    g_job_count = g_job_at = 0;
    reload_panes();
    // THE NEW ARCHIVE, selected -- and for Compress to ZIP named in place,
    // Explorer's: the name it was given is a guess the user may not want.
    if (compressed && uui_fileview_select_name(active(), k_path_basename(g_job_result[0])) &&
        g_cmp_rename)
        uui_fileview_begin_rename(active());
    if (select_after[0]) uui_fileview_select_name(active(), select_after);
    // THE NEXT ONE WAITING starts now. Its paths were snapshot when it was
    // asked for, so a file it names may be gone: the engine reports that
    // per file, as for any other.
    if (g_nqueue > 0) {
        struct pending p = g_queue[0];
        memmove(&g_queue[0], &g_queue[1], sizeof g_queue[0] * (size_t)(g_nqueue - 1));
        g_nqueue--;
        install(&p);
        stage_free(&p);
        ulogf("files: starting the next, %s %d items\n", g_job_what, g_job_count);
        start_job();
    }
    refresh_status();
    return whole;
}

void do_compress(int kind, int level, const char *out, int rename_after) {
    struct uui_fileview *fv = active();
    if (!queue_from(CMD_COMPRESS, "Compress", fv, uui_fileview_dir(fv))) return;
    g_cmp_kind = kind;
    g_cmp_level = level;
    g_cmp_rename = rename_after;
    if (!keep_str(&g_cmp_out, out)) {
        g_job_count = 0;
        set_note("not enough memory");
        return;
    }
    start_job();
}

// The running job: the whole of `archive` into `dest`. 0 (said) when it
// cannot be had.
static int extract_whole(const char *archive, const char *dest) {
    char *item = 0;
    if (!job_begin(CMD_EXTRACT, "Extract", dest)) return 0;
    if (!job_reserve(1) || asprintf(&item, "%s%s", FM_ARC, archive) < 0) {
        set_note("out of memory");
        return 0;
    }
    job_take(item, 1);
    return 1;
}

// A WHOLE ARCHIVE named by its path, from outside it -- Extract here and
// Extract to... on an archive in an ordinary folder. `then` as do_extract().
void do_extract_archive(const char *archive, const char *dest, int then) {
    if (g_job_count > 0) { set_note("busy"); return; }
    if (dest[0] != '/') { set_note("cannot extract into that view"); return; }
    if (mkdirs(dest)) { set_note("could not make the folder to extract into"); return; }
    if (!extract_whole(archive, dest)) return;
    g_extract_then = then;
    start_job();
}

void do_extract(int all, const char *dest, int then) {
    struct uui_fileview *fv = active();
    if (!in_archive(fv)) { set_note("open the archive to extract from it"); return; }
    if (dest[0] != '/') { set_note("cannot extract into that view"); return; }
    if (mkdirs(dest)) { set_note("could not make the folder to extract into"); return; }
    if (all) {
        const char *inner;
        if (g_job_count > 0) { set_note("busy"); return; }
        char *archive = arc_split(uui_fileview_dir(fv), &inner);
        int ok = archive && extract_whole(archive, dest);
        free(archive);
        if (!ok) return;
    } else if (!queue_from(CMD_EXTRACT, "Extract", fv, dest)) {
        return;
    }
    g_extract_then = then;
    free(g_extract_open);
    g_extract_open = then == 2 ? upath_join(dest, k_path_basename(g_job_path[0])) : 0;
    start_job();
}

// Undo or Redo as a job: the steps run on the worker, a long move with
// progress like any other.
void fm_job_undo(struct ufu_op *op, int redo) {
    if (g_job_count > 0) { set_note("busy"); return; }
    if (!job_begin(CMD_UNDO, redo ? "Redo" : "Undo", "")) return;
    g_job_undo = op;
    g_job_redo = redo;
    int fit = job_reserve(op->count);
    if (fit > op->count) fit = op->count;
    for (int i = 0; i < fit; i++) {
        const struct ufu_step *s = &op->step[ufileundo_step_at(op, i, redo)];   // the worker's order
        char *p = strdup(s->b[0] ? s->b : s->a);
        if (!p) break;
        job_take(p, 0);
    }
    if (g_job_count < op->count) ulogf("files: out of memory, %d of %d steps run\n", g_job_count, op->count);
    start_job();
}

// How many files an operation would act on, and what to call them.
int operand_count(void) {
    int marks = uui_fileview_mark_count(active());
    if (marks > 0) return marks;
    return uui_fileview_selected_name(active()) ? 1 : 0;
}

void do_copy(void) {
    if (queue_from_selection(CMD_COPY, "Copy")) start_job();
}

void do_move(void) {
    if (queue_from_selection(CMD_MOVE, "Move")) start_job();
}

// MOVE TO...: the selection bar's -- a folder asked for in the file
// chooser (a window of its own, so the panes stay live behind it), then the
// move a drop there would make. The answer must not move whatever came to
// be selected meanwhile: the pane and the operands' paths are checked again
// -- a different selection of the same size is still a different one.
static struct uui_filedialog g_mfd;   // ~20 KB: never a local
static char *g_m_dir, *g_m_ops;       // the folder; the operands' paths, NUL-separated
static size_t g_m_ops_len;
static int g_m_pane;

// The active pane's operands as one block of NUL-terminated paths, in the
// order a job would take them; 0 when there are none or memory ran out.
static char *operands_snapshot(size_t *len) {
    struct uui_fileview *fv = active();
    int marks = uui_fileview_mark_count(fv);
    char *buf = 0;
    size_t n = 0, cap = 0;
    for (int i = 0; i < (marks ? marks : 1); i++) {
        char *path = marks ? uui_fileview_marked_path(fv, i) : uui_fileview_selected_path(fv);
        if (!path) continue;
        size_t pl = strlen(path) + 1;
        if (n + pl > cap) {
            size_t nc = cap ? cap * 2 : 256;
            while (nc < n + pl) nc *= 2;
            char *nb = realloc(buf, nc);
            if (!nb) { free(path); free(buf); return 0; }
            buf = nb; cap = nc;
        }
        memcpy(buf + n, path, pl);
        n += pl;
        free(path);
    }
    *len = n;
    return buf;
}

static void move_to_chosen(void *ctx, const char *path) {
    (void)ctx;
    if (!path) { set_note("cancelled"); return; }
    size_t len = 0;
    char *now = g_active == g_m_pane ? operands_snapshot(&len) : 0;
    int same = now && g_m_ops && len == g_m_ops_len && memcmp(now, g_m_ops, len) == 0;
    free(now);
    if (!same) {
        set_note("the selection changed -- nothing was moved");
        return;
    }
    do_drop(active(), path, 0);
}

void move_to_command(void) {
    if (uui_filedialog_is_open(&g_mfd)) return;
    if (!operand_count()) { set_note("nothing selected"); return; }
    free(g_m_dir);
    free(g_m_ops);
    g_m_dir = strdup(uui_fileview_dir(active()));
    g_m_ops = operands_snapshot(&g_m_ops_len);
    g_m_pane = g_active;
    if (!g_m_dir || !g_m_ops) { set_note("not enough memory"); return; }
    struct uui_filedialog_opts o = {
        .mode = UUI_FILEDIALOG_FOLDER,
        .title = "Move to",
        .start_dir = g_m_dir[0] == '/' ? g_m_dir : udir_home(),
    };
    if (!uui_filedialog_open(g_app, &g_mfd, &o, move_to_chosen, 0))
        set_note("could not open the folder chooser");
}

// The dialog's rows are caller-owned for as long as it is up
// (ui/uui_dialog.h), so they live here rather than on the stack.
// The delete card's words, and its picture. File-scope because the dialog
// keeps pointers (ui/uui_dialog.h).
static char g_del_title[ULIST_NAME_MAX + 48];   // a name and the words around it
static char g_del_facts[96];
static char g_del_where[FM_LINE_MAX];            // "in <folder>", cut to a line
static const char *const g_del_rows[] = { g_del_facts, g_del_where };
static char *g_del_path;   // the one file shown, for its thumbnail (heap); NULL for several

// The picture on the card: the file's own thumbnail when one is ready,
// else its type's icon. Asked again when a thumbnail lands (files.c's
// on_user), since the first ask usually only queued the decode.
void delete_picture(void) {
    if (g_dialog_kind != DIALOG_DELETE || !uui_dialog_is_open(&g_dialog)) return;
    int px = ugfx_char_h() * 4;
    const struct uimg *pic = 0;
    if (g_del_path) {
        struct sys_stat st;
        if (sys_stat(g_del_path, &st) == 0) {
            if (!st.is_dir && g_opt.folder.thumbs) {
                struct ulist_entry e;
                memset(&e, 0, sizeof e);
                strlcpy(e.name, k_path_basename(g_del_path), sizeof e.name);
                e.size = (uint32_t)st.size;
                e.modified = st.modified;
                char *dir = upath_dirname(g_del_path);
                if (dir) pic = pane_thumb(0, dir, &e, px);
                free(dir);
            }
            if (!pic) pic = icon_get(ufiletype_icon(k_path_basename(g_del_path), st.is_dir), px);
        }
    } else {
        pic = icon_get("file", px);
    }
    if (pic != g_dialog.picture) uui_dialog_set_picture(&g_dialog, pic);
}

// WHAT A DELETE DOES, decided when it is asked for: into the Recycle Bin
// (the default), for good (Shift+Delete, or a volume with no bin), or
// out of the bin itself (Delete inside it, or Empty).
enum { DEL_TRASH, DEL_FOREVER, DEL_PURGE, DEL_EMPTY };
static int g_del_mode;
static char g_del_note[96];

// Every operand has a bin to go to. One that does not -- /tmp is RAM,
// /boot is read-only -- makes the whole delete a permanent one, said
// on the card, rather than splitting one request into two behaviours.
static int all_binnable(struct uui_fileview *fv, char *volume, int cap) {
    int marks = uui_fileview_mark_count(fv), all = 1;
    for (int i = 0; i < (marks ? marks : 1) && all; i++) {
        char *path = marks ? uui_fileview_marked_path(fv, i) : uui_fileview_selected_path(fv);
        char *bin = path ? utrash_bin_for(path) : 0;
        if (path && !bin) {
            fm_cell_dirname(path, volume, cap);   // said on the card: a line
            all = 0;
        }
        free(bin);
        free(path);
    }
    return all;
}

void do_delete(int forever) {
    int n = operand_count();
    if (n == 0) { set_note("nothing selected"); return; }
    struct uui_fileview *fv = active();
    char where[FM_LINE_MAX] = "";
    g_del_mode = in_bin(fv) ? DEL_PURGE
               : forever ? DEL_FOREVER
               : all_binnable(fv, where, sizeof where) ? DEL_TRASH : DEL_FOREVER;
    stage_operands(g_del_mode == DEL_TRASH ? CMD_TRASH : g_del_mode == DEL_PURGE ? CMD_PURGE : CMD_DELETE,
                   "Delete", fv, "");
    stage_free(&g_del_ops);
    g_del_ops = g_stage;   // the card's operands, kept until it is answered
    memset(&g_stage, 0, sizeof g_stage);
    // Options can say not to ask before the BIN -- never before a delete
    // that cannot be taken back.
    if (g_del_mode == DEL_TRASH && !g_opt.folder.confirm_delete) { commit_delete(); return; }

    int marks = uui_fileview_mark_count(fv);
    const char *verb = g_del_mode == DEL_TRASH ? "Move" : "Permanently delete";
    const char *tail = g_del_mode == DEL_TRASH ? " to the Recycle Bin?" : "?";
    free(g_del_path);
    g_del_path = 0;
    if (n == 1) {
        g_del_path = marks == 1 ? uui_fileview_marked_path(fv, 0) : uui_fileview_selected_path(fv);
        const char *one = g_del_path ? g_del_path : "";
        const char *name = g_del_mode == DEL_PURGE ? uui_fileview_selected_name(fv)
                                                    : k_path_basename(one);
        if (!name) name = k_path_basename(one);
        snprintf(g_del_title, sizeof g_del_title, "%s %s%s", verb, name, tail);
        struct sys_stat st;
        char h[24], when[48];
        if (sys_stat(one, &st) == 0) {
            udate_format(when, sizeof when, &st.modified, UDATE_DATE | UDATE_TIME);
            if (st.is_dir) {
                snprintf(g_del_facts, sizeof g_del_facts, "Folder, modified %s -- and everything in it", when);
            } else {
                human_size(h, sizeof h, st.size);
                snprintf(g_del_facts, sizeof g_del_facts, "%s, %s, modified %s",
                         ufiletype_name(name, 0), h, when);
            }
        } else {
            g_del_facts[0] = '\0';
        }
    } else {
        unsigned long long bytes = 0;
        int dirs = 0;
        char h[24];
        for (int i = 0; i < marks; i++) {
            struct sys_stat st;
            if (uui_fileview_marked_is_dir(fv, i)) { dirs++; continue; }
            char *path = uui_fileview_marked_path(fv, i);
            if (path && sys_stat(path, &st) == 0) bytes += st.size;
            free(path);
        }
        human_size(h, sizeof h, bytes);
        snprintf(g_del_title, sizeof g_del_title, "%s %d items%s", verb, n, tail);
        if (dirs)
            snprintf(g_del_facts, sizeof g_del_facts, "%d file%s (%s) and %d folder%s with what is in them",
                     n - dirs, n - dirs == 1 ? "" : "s", h, dirs, dirs == 1 ? "" : "s");
        else
            snprintf(g_del_facts, sizeof g_del_facts, "%d files, %s in all", n, h);
    }
    if (g_del_mode == DEL_PURGE) strlcpy(g_del_where, "in the Recycle Bin", sizeof g_del_where);
    else snprintf(g_del_where, sizeof g_del_where, "in %s", uui_fileview_dir(fv));

    if (g_del_mode == DEL_TRASH)
        strlcpy(g_del_note, "You can restore it from the Recycle Bin.", sizeof g_del_note);
    else if (where[0])
        snprintf(g_del_note, sizeof g_del_note,
                 "%s has no Recycle Bin, so this cannot be taken back.", where);
    else
        strlcpy(g_del_note, "This cannot be taken back.", sizeof g_del_note);

    // Verb buttons, the KDE/GNOME/macOS rule: the button says what it
    // does. Red only for what cannot be taken back.
    static const struct uui_dialog_button bin_btns[] = {
        { "Cancel", DLG_CANCEL, 0 },
        { "Move",   DLG_DELETE, 0 },
    };
    static const struct uui_dialog_button del_btns[] = {
        { "Cancel", DLG_CANCEL, 0 },
        { "Delete", DLG_DELETE, UUI_DLG_DANGER },
    };
    g_dialog_kind = DIALOG_DELETE;
    uui_dialog_open(&g_dialog, g_del_title, g_del_rows, 2,
                    g_del_mode == DEL_TRASH ? bin_btns : del_btns, 2, 1, DLG_CANCEL);
    uui_dialog_set_note(&g_dialog, g_del_note);
    delete_picture();
}

void do_empty_bin(void) {
    if (bin_count() == 0) { set_note("the Recycle Bin is empty"); return; }
    char h[24];
    human_size(h, sizeof h, bin_bytes());
    g_del_mode = DEL_EMPTY;
    free(g_del_path);
    g_del_path = 0;
    snprintf(g_del_title, sizeof g_del_title, "Empty the Recycle Bin?");
    snprintf(g_del_facts, sizeof g_del_facts, "%d item%s, %s in all", bin_count(),
             bin_count() == 1 ? "" : "s", h);
    strlcpy(g_del_where, "on every disk", sizeof g_del_where);
    static const struct uui_dialog_button btns[] = {
        { "Cancel", DLG_CANCEL, 0 },
        { "Empty",  DLG_DELETE, UUI_DLG_DANGER },
    };
    g_dialog_kind = DIALOG_DELETE;
    uui_dialog_open(&g_dialog, g_del_title, g_del_rows, 2, btns, 2, 1, DLG_CANCEL);
    uui_dialog_set_note(&g_dialog, "They are deleted for good.");
    delete_picture();
}

void delete_forget(void) { stage_free(&g_del_ops); }

void commit_delete(void) {
    switch (g_del_mode) {
    case DEL_TRASH:
    case DEL_FOREVER:
    case DEL_PURGE:
        // THE CARD'S OWN OPERANDS, staged when it opened: a tab switched,
        // a share answering or a click behind the card may have moved the
        // selection since, and the delete must hit what the card named.
        stage_free(&g_stage);
        g_stage = g_del_ops;
        memset(&g_del_ops, 0, sizeof g_del_ops);
        if (g_stage.count == 0) { set_note("nothing selected"); stage_free(&g_stage); return; }
        if (stage_take() == STAGE_RUN) start_job();
        break;
    case DEL_EMPTY: {
        if (g_job_count > 0) { set_note("busy"); return; }
        char **paths;
        int n = bin_paths(&paths);
        if (n < 0 || !job_begin(CMD_PURGE, "Empty", "")) {
            if (n < 0) { ulogf("files: out of memory listing the bins\n"); set_note("not enough memory"); }
            for (int i = 0; i < n; i++) free(paths[i]);
            free(n > 0 ? paths : 0);
            return;
        }
        int fit = job_reserve(n);
        for (int i = 0; i < n; i++) {
            if (i < fit) job_take(paths[i], 0);
            else free(paths[i]);
        }
        if (n > fit) ulogf("files: out of memory, %d of %d items run\n", fit, n);
        free(paths);
        start_job();
        break;
    }
    }
}

int fm_undo_busy(void) {
    if (g_job_count == 0 || g_job_op != CMD_UNDO) return 0;
    set_note("wait for the Undo to finish");
    return 1;
}

// A typed name with a '/' in it, or "." or "..", is refused with a note:
// the kernel would resolve it, and a rename would become a move. So is
// any edit while an Undo runs: recording one rewrites the journal the
// worker is reading its steps from.
static int name_ok(const char *name) {
    if (fm_undo_busy()) return 0;
    if (ufileop_name_ok(name)) return 1;
    set_note("a name cannot contain / or be . or ..");
    return 0;
}

void commit_mkdir(const char *name) {
    ulogf("files: mkdir %s in %s\n", name, uui_fileview_dir(active()));
    if (!name[0]) return;
    if (!name_ok(name)) return;
    char *path = upath_join(uui_fileview_dir(active()), name);
    if (!path) {
        set_note("not enough memory");
        return;
    }
    // Straight to the syscall: mkdir is one call that cannot block, so
    // spawning /bin/mkdir would buy the process isolation a long copy
    // needs and nothing else.
    if (sys_mkdir(path) < 0) {
        set_notef("could not create %s", name);
    } else {
        set_note("created");
        undo_record(UFU_CREATE, 0, path);
        reload_pane(active());
        uui_fileview_select_name(active(), name);
    }
    free(path);
    refresh_status();
}

// An empty file, named by the prompt. Refused, not overwritten, when
// the name is taken: "New" never destroys anything.
void commit_newfile(const char *name) {
    if (!name[0]) return;
    if (!name_ok(name)) return;
    char *path = upath_join(uui_fileview_dir(active()), name);
    if (!path) {
        set_note("not enough memory");
        return;
    }
    struct sys_stat st;
    FILE *f = 0;
    if (sys_stat(path, &st) == 0) {
        set_notef("%s already exists", name);
    } else if (!(f = fopen(path, "w"))) {
        set_notef("could not create %s", name);
    } else {
        fclose(f);
        set_note("created");
        undo_record(UFU_CREATE, 0, path);
        reload_pane(active());
        uui_fileview_select_name(active(), name);
        refresh_status();
    }
    free(path);
}

void commit_rename_named(const char *from_name, const char *name) {
    ulogf("files: rename %s to %s in %s\n", from_name, name, uui_fileview_dir(active()));
    if (!name[0]) return;
    if (!name_ok(name)) return;
    char *from = upath_join(uui_fileview_dir(active()), from_name);
    char *to = upath_join(uui_fileview_dir(active()), name);
    if (!from || !to) {
        set_note("not enough memory");
    } else if (sys_rename(from, to) < 0) {
        set_notef("could not rename to %s", name);
    } else {
        set_note("renamed");
        if (strcmp(from, to)) undo_record(UFU_RENAME, from, to);
        reload_pane(active());
        uui_fileview_select_name(active(), name);
    }
    free(from);
    free(to);
    refresh_status();
}
