#ifndef ULIB_UFILEOP_H
#define ULIB_UFILEOP_H

#include <stdint.h>
#include "rt/sys.h"
#include "base/ulistdir.h"   // struct ulist_entry

#ifdef __cplusplus
extern "C" {
#endif

// ufileop -- copying, moving and deleting files and trees, once.
//
// **THE PRIMITIVE AND THE WALK ARE SHARED; THE POLICY IS THE CALLER'S.**
// Windows shares `CopyFileEx` between its shell and its command line and
// lets each build its own engine on top; Linux shares nothing at all
// (coreutils' `copy.c`, GIO's `g_file_copy` and KIO's file worker are
// three unrelated implementations of copying a file on one machine).
// This shares more than Windows does, because at this scale a second
// copy loop is pure cost with no compatibility story to justify it.
//
// So `/bin/cp`, `/bin/mv` and `/bin/rm` are thin front ends over this,
// and so is the File Manager. What differs between them is POLICY --
// what to do when the destination exists, what to report while it runs,
// whether to stop -- and that arrives as callbacks. `cp` says
// "overwrite, silently, run to completion"; the File Manager says "ask
// me, and tell me about every file".
//
// **THE STATE IS THE CALLER'S, not this file's.** A GUI does this on a
// worker thread while its main thread is listing directories, and
// file-scope scratch shared between the two is the re-entrancy bug this
// codebase keeps rediscovering (`tfs3.c` carries a preemption guard for
// the kernel's version of it). `ttf.h` solved the same problem the same
// way and for the same reason: one implementation then serves a
// program, a thread and a test with no shared mutable state at all.
// `struct ufileop` is tens of KB, so it belongs at file scope or on a heap,
// never on a ring-3 frame (those are capped at 2 KiB).

// 64 KiB per read: each read() is a call, and on a network share a call
// is a round trip, so 4 KiB ran a copy at a few MB/s (2026-10-11).
#define UFILEOP_BUF (64 * 1024)

// What a caller decides when a destination already exists.
enum ufileop_decision {
    UFILEOP_OVERWRITE = 0, // replace it
    UFILEOP_SKIP,          // leave both alone, keep going
    UFILEOP_RENAME,        // write a new BASENAME into `rename_out`
    UFILEOP_CANCEL,        // stop the whole operation
};

// How an operation ended. A CANCEL is not a failure -- it is what the
// caller asked for -- and they are kept apart so a status line can say
// "cancelled" rather than "failed".
enum ufileop_result {
    UFILEOP_OK = 0,
    UFILEOP_FAILED,
    UFILEOP_CANCELLED,
};

struct ufileop_policy {
    void *ctx;

    // A destination exists. NULL means UFILEOP_OVERWRITE, which is what
    // `cp` has always done and what makes the /bin front ends one line.
    //
    // For UFILEOP_RENAME, write a basename (not a path) into
    // `rename_out` (`cap` is ULIST_NAME_MAX, a name's own bound);
    // ufileop_unique_name() produces the "file (1).txt" form if that is
    // what you want.
    int (*on_conflict)(void *ctx, const char *src, const char *dst,
                        char *rename_out, int cap);

    // Progress. `done`/`total` are BYTES within the current file, so a
    // caller can drive a bar; `path` is what is being worked on.
    // Return 0 to cancel. NULL means no progress and no cancelling.
    //
    // CALLED OFTEN -- once per buffer -- so a caller that repaints here
    // is a caller that will not finish. Record and let the frame do the
    // drawing, which is what the File Manager does.
    int (*on_progress)(void *ctx, const char *path,
                        uint64_t done, uint64_t total);

    // Something failed, by path and errno. The operation CONTINUES: one
    // unreadable file in a tree of a thousand should not abandon the
    // other 999, which is coreutils' behaviour too. NULL discards them,
    // and the overall result still says FAILED.
    void (*on_error)(void *ctx, const char *path, int err);

    // `src` is now at `dst`: a file copied or moved, or a folder made or
    // moved whole. What `cp -v` prints. NULL for nobody listening.
    void (*on_done)(void *ctx, const char *src, const char *dst);

    // May a tree copy go INTO this source directory? 0 makes it on the
    // destination EMPTY and copies nothing below it -- a mount point,
    // for a copy that stays on one filesystem (`cp -x`, rsync's -x).
    // NULL enters every directory.
    int (*enter_dir)(void *ctx, const char *src);

    // Does a tree copy leave this source entry OUT -- no file, and for a
    // directory nothing made and nothing below it (rsync's --exclude)?
    // Asked of every entry INSIDE the tree, never of the tree's own root.
    // NULL leaves nothing out.
    int (*leave_out)(void *ctx, const char *src, int is_dir);

    // What a copy takes from its source beside the bytes: UFILEOP_KEEP_*,
    // or 0 for a file that is its creator's and dated now, as `cp`'s is.
    // What the destination cannot hold (a FAT stick's owner) or the
    // caller may not set (another account's file, unless root) is left
    // out without a word, as GNU cp does; see KEEP_MUST. A move that has
    // to copy asks for all of them: a rename would have kept them.
    int keep;
};

enum {
    UFILEOP_KEEP_TIME   = 1,
    UFILEOP_KEEP_MODE   = 2,    // the permission bits, where the source's disk has any
    UFILEOP_KEEP_OWNER  = 4,
    UFILEOP_KEEP_LINKS  = 8,    // two names of one file in the tree stay one file
                                // -- unless another disk is mounted inside it
    UFILEOP_KEEP_ALL    = 15,
    UFILEOP_KEEP_MERGED = 16,   // a folder that was ALREADY there takes its source's too
    UFILEOP_KEEP_MUST   = 32,   // a refused owner or mode is an error (an installer's)
};

// A folder's, read before the walk: a move empties its source.
struct ufileop_attr {
    int on;
    int has_mode, has_owner;
    uint32_t mode, uid, gid;
    int64_t sec;
    long nsec;
};

// The first copy of a file with several names, until all have been met.
struct ufileop_link {
    uint64_t dev, ino, dst_ino;
    unsigned left;
    char *dst;
};

// The working state. Caller-owned; see the header comment for why.
struct ufileop {
    char buf[UFILEOP_BUF];

    // The tree walk's queue. BREADTH-FIRST OVER AN EXPLICIT QUEUE, not
    // recursion: a listing is bigger than a 2 KiB ring-3 frame, so what
    // goes on the queue is a PATH, and each directory's listing is read
    // whole, used and freed before the next pops.
    // GROWN ON DEMAND and freed when the walk ends: the queue holds every
    // directory the walk has seen (a removal unlinks them deepest-first
    // from it), so its length is the tree's folder count, not a depth.
    // Each entry is a heap path sized to fit (a removal's `qdst` is NULL).
    char **qsrc;
    char **qdst;
    struct ufileop_attr *qattr;
    int qhead, qtail, qcap_src, qcap_dst, qcap_attr;

    // UFILEOP_KEEP_LINKS, one operation's.
    int keep_links;
    struct ufileop_link *links;
    int nlinks, links_cap;

    // Set when a policy callback asked to stop, so the walk unwinds
    // without every level having to check a return value.
    int cancelled;
    int failed;

    char *last;   // the last file copied, for ufileop_settle(); heap
};

// --- the operations ---------------------------------------------------
//
// `dst` may be a directory, in which case the source lands INSIDE it
// (`cp f /tmp` means `/tmp/f`) -- cp's oldest behaviour, and what a
// paste into a folder means too.

// Copies a file, or a whole tree when `src` is a directory. A file it
// REPLACES is set aside until the new one is whole, and put back if the
// copy fails or is cancelled.
int ufileop_copy(const char *src, const char *dst, struct ufileop *s,
                  const struct ufileop_policy *p);

// Renames when it can, and falls back to copy-then-delete when it
// cannot. **A rename across parents can be REFUSED on a v1 TFS3 volume**
// (five journal credits, four slots -- see fs.h), which arrives as EIO;
// the fallback is what makes a move work anyway rather than reporting a
// journal detail to somebody dragging a file. A TREE moves file by file:
// what was skipped at a conflict, or failed, stays in the source.
int ufileop_move(const char *src, const char *dst, struct ufileop *s,
                  const struct ufileop_policy *p);

// Before telling somebody a copy is DONE, in a program that goes on
// running, or its exit status: what the copies since the last call wrote
// to a USB stick is on it (a stick is written once a second, or when the
// writer exits, which is too late to say it failed). Nothing on any other
// disk. 0, or -errno when the stick refused.
int ufileop_settle(struct ufileop *s);

// Deletes a file, or a tree when `recursive`. Directories go DEEPEST
// FIRST, since a directory with anything in it cannot be unlinked.
int ufileop_remove(const char *path, int recursive, struct ufileop *s,
                    const struct ufileop_policy *p);

// --- helpers ----------------------------------------------------------

// The name a "keep both" would use: "notes.txt" -> "notes (1).txt",
// counting up until nothing in `dir` has that name.
//
// THE NUMBER GOES BEFORE THE EXTENSION so the copy still opens with the
// same app -- "notes (1).txt", never "notes.txt (1)". Windows starts at
// (2) on the reasoning that the original is number one; KDE starts at
// (1); this starts at (1). A directory has no extension and takes the
// suffix at the end.
int ufileop_unique_name(const char *dir, const char *name, char *out, int cap);

// 1 when `name` is ONE name a person may give a file -- not empty, no
// '/', not "." or "..". A typed "../x" or "sub/x" would otherwise make a
// rename a move, and a New file land in another folder.
int ufileop_name_ok(const char *name);

// Where `src` lands when copied "to" `dst` -- into it if it is a
// directory, otherwise dst itself. Allocated (free() it); NULL only when
// out of memory.
char *ufileop_resolve_dest(const char *src, const char *dst);

// Do both paths, which may be relative, name one file or folder? `foo` and
// `Foo` do where names fold case (FAT, exFAT), as a short name and its long
// one do. Two hard links do not: they are two names, and one may replace the
// other.
int ufileop_same(const char *a, const char *b);

// Is `dst` inside `src` (or `src` itself), by ufileop_same()'s measure?
// Copying a directory into itself never terminates; coreutils refuses it too, and finding out by filling the
// disk is a bad way to learn.
int ufileop_inside(const char *src, const char *dst);

#ifdef __cplusplus
}
#endif

#endif // ULIB_UFILEOP_H
