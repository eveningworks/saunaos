#ifndef ULIB_UCLIP_H
#define ULIB_UCLIP_H

#include <stdint.h>
#include "base/uclip_page.h"   // the page layout, shared with /bin/clipboardd

#ifdef __cplusplus
extern "C" {
#endif

// uclip -- the system clipboard, for a ring-3 app.
//
// **THE CLIPBOARD IS NOT IN THE KERNEL.** It is a named shared-memory
// object created and owned by `/bin/clipboardd`, and this library maps
// it directly -- so a paste costs no syscall at all, and an app that
// greys out its Paste item can watch the serial every frame for free.
// base/uclip_page.h has the reasoning and the page layout; the short
// version is that what a clipboard IS is desktop policy, and ring 0
// contains no applications.
//
// **NO SERVICE MEANS AN EMPTY CLIPBOARD, NOT AN ERROR.** A machine can
// boot with clipboardd disabled. Reading then answers UCLIP_NONE and
// writing returns 0, which an app should report -- silence is the one
// outcome a Copy must never have.
//
// This exists as a library, rather than each app poking the page, for
// one reason: the payload is a PACKED list of NUL-terminated strings
// under a seqlock, and an app that packs it by hand is an app that
// will one day forget the terminator on the last entry, or read a
// half-written clipboard.
//
// **THREE KINDS: FILES, TEXT AND A PICTURE.** A picture is the path of
// a file the copier wrote under CLIP_IMAGE_DIR_FMT -- the page holds no
// pixels (docs/decisions.md, "A copied picture is a file the clipboard
// names"). Files are absolute paths, the shape
// `text/uri-list` has on a real desktop; text is one run of characters.
// A commit replaces whatever was there, so copying text discards a
// pending file cut -- one clipboard, as X11, Wayland and Win32 all have
// for this selection. **ALWAYS ASK `uclip_kind()` BEFORE READING**: a
// paster that assumes its own kind reads a path as a line of text, or
// the reverse.
//
// The CUT is a promise, not an act: `UCLIP_CUT` means the files are
// still where they were and a paste is what moves them (Explorer's and
// Dolphin's rule). An app that shows a pending cut should draw it as
// pending -- dimmed rows -- and stop when the serial changes under it.
// **A CUT IS MEANINGLESS FOR TEXT**, because there is nothing left to
// move it from once the page holds a copy: an app cutting text deletes
// its own selection and COPIES, which is what every editor does.
//
// **A LOAD IS PAIRED WITH `uclip_free()`.** A snapshot holds the payload
// OUT of line -- a copy of an inline one, or a read-only mapping of a
// large one's object -- and a mapping kept keeps the object's memory
// alive after clipboardd lets it go. A `struct uclip` starts ZEROED
// (static, or `= {0}`): uclip_load() releases what it held before, so a
// reused one cannot leak, but only uclip_free() hands the memory back
// before the next load.

// A snapshot, taken under the page's seqlock. Not the page itself: the
// pointers uclip_path() and uclip_text() hand back have to stay still
// while the caller uses them, and the page can change under it at any
// moment.
struct uclip {
    uint32_t op;
    uint32_t kind;
    uint32_t count;
    uint32_t len;
    uint32_t serial;
    const char *data;   // `len` bytes; never NULL once loaded
    void *own;          // what uclip_free() releases: a malloc'd copy, or a mapping
    unsigned long own_map;   // the mapping's length; 0 for a copy
    // uclip_path()'s place, so a walk in order is linear: entry `at_i`
    // starts at byte `at_off`. The library's, not the caller's.
    int at_i;
    uint32_t at_off;
};

#define UCLIP_NONE CLIP_OP_NONE
#define UCLIP_COPY CLIP_OP_COPY
#define UCLIP_CUT  CLIP_OP_CUT

#define UCLIP_KIND_FILES CLIP_KIND_FILES
#define UCLIP_KIND_TEXT  CLIP_KIND_TEXT
#define UCLIP_KIND_IMAGE CLIP_KIND_IMAGE

// Reads the clipboard into `c`, releasing what `c` held. Returns 1; an
// EMPTY clipboard is not a failure, it is `uclip_op() == UCLIP_NONE` --
// and nor is one too large to take into memory, which reads as empty
// and logs.
int uclip_load(struct uclip *c);

// Releases a load's payload and empties `c`. Safe on an empty one.
void uclip_free(struct uclip *c);

int uclip_op(const struct uclip *c);
int uclip_count(const struct uclip *c);
unsigned uclip_serial(const struct uclip *c);
int uclip_kind(const struct uclip *c);

// The page's serial WITHOUT taking a snapshot -- one shared-memory
// read. What a per-frame "has the clipboard changed?" poll should use,
// since copying the payload to answer it would be absurd.
unsigned uclip_peek_serial(void);

// The drag slot's serial, as uclip_peek_serial(): what a window under a
// drag compares to load the slot once per drag, not once per motion.
unsigned uclip_peek_drag_serial(void);

// How long a LARGE copy waits for clipboardd to make its object, in ms;
// 0 (the default) scales it to the copy. A process that must not stall
// -- the compositor -- sets a short one, and a copy it outlasts is
// refused, never sent twice.
void uclip_set_wait_ms(int ms);

// The current op, read from the shared page without loading the payload.
// UCLIP_NONE when the clipboard is empty or unreachable.
int uclip_peek_op(void);

// Entry `i`, or NULL past the end. Points into `c` -- it does not
// outlive the next uclip_load() on the same object.
const char *uclip_path(const struct uclip *c, int i);

// --- putting something on it -----------------------------------------
//
// Built up, then committed. There is no room to run out of but memory:
// `uclip_add` returns 0 only when that is out (or the path is empty), and
// `uclip_commit` then puts NOTHING on the clipboard -- a partial cut set
// is files silently left behind. A large set costs one round trip to
// clipboardd at the commit, for its object.

// The `struct uclip *` is ignored and kept only so existing call sites
// read the same; the staging buffer is this library's, because it must
// not be on a caller's stack either.
void uclip_begin(struct uclip *c, int op);
int  uclip_add(struct uclip *c, const char *path);
int  uclip_commit(struct uclip *c);

// Empties it. Not `uclip_commit` on an empty set -- that is REFUSED, so
// that an app which failed to add anything cannot wipe the clipboard by
// accident. Clearing is a deliberate act and says so.
int  uclip_clear(void);

// --- text ------------------------------------------------------------
//
// One call each way, because a text clipboard has nothing to build up:
// there is exactly one entry and the app already holds it.

// Puts `n` bytes of text on the clipboard. Returns 0 without touching
// the clipboard if memory ran out or the server refused -- a caller
// should say so to the person, since "nothing happened" is the one
// outcome a Copy must never have.
//
// **THE CLIPBOARD IS UTF-8, ALWAYS** (docs/design/utf8-design.md, "Decided
// here", 8). A byte that does not start a valid sequence is taken as its
// Latin-1 letter and stored as that letter's UTF-8 -- the same rule the
// drawing uses -- so text copied out of an old Latin-1 file, or from the
// terminal's Latin-1 cells, pastes as itself everywhere. A paster reads
// UTF-8 and converts at its own edge if it must (w16, VNC, the terminal).
//
int uclip_set_text(const char *s, int n);

// The clipboard's text, or NULL when it holds something else (ALWAYS
// check -- a file list read as text is a path pasted into a document).
// `*out_len` gets the length without the NUL. Points into `c`.
const char *uclip_text(const struct uclip *c, int *out_len);

// --- a picture ---------------------------------------------------------

struct uimg;

// Puts `im` on the clipboard as a PICTURE: written as QOI under
// CLIP_IMAGE_DIR_FMT (the account's own folder), then named. 0 when it
// could not be written (no room, a folder someone else owns) or the
// server refused -- say so, as for text.
int uclip_set_image(const struct uimg *im);

// The picture's file, or NULL when the clipboard holds something else.
// Points into `c`.
const char *uclip_image(const struct uclip *c);

// --- the drag slot (uclip_page.h) ------------------------------------
//
// A drag in flight carries its files HERE, beside the clipboard: the
// source fills it when the drag starts (`uclip_drag_begin`, then
// `uclip_add`, then `uclip_drag_commit`), the window the compositor
// offers the drag to reads it with `uclip_drag_load`, and
// `uclip_drag_clear` empties it when the drag ends. Loaded into an
// ordinary `struct uclip` with `op` UCLIP_COPY, so `uclip_path()` and
// `uclip_count()` read it. No cap but memory: a drag past the slot's
// CLIP_DRAG_BYTES goes in an object, as a large copy does.
//
// IT IS NOT CLEARED WHEN THE DRAG ENDS. The drop reaches its target as
// an event, after the source's release, so a source that cleared on
// release handed the target nothing. The next drag's begin overwrites
// it, and only WIN_EV_DRAG_OVER/DROP ever read it. `uclip_drag_clear`
// exists for a source that wants a payload gone NOW (nothing does yet).
void uclip_drag_begin(struct uclip *c);
int  uclip_drag_commit(struct uclip *c);
int  uclip_drag_load(struct uclip *c);
int  uclip_drag_clear(void);

// THE HISTORY (Super+V): what clipboardd kept of earlier copies, as the
// summaries base/uclip_page.h's struct clip_hist describes, newest first.
// 1 with `out` filled; 0, `out` empty, when there is no service or it
// kept nothing readable.
int uclip_history_read(struct clip_hist *out);

// Asks clipboardd to act on history entry `id`: CLIP_REQ_HIST_RESTORE
// (back on the clipboard, as a copy), _REMOVE, _PIN (`arg` 1 pins, 0
// unpins) or _CLEAR (every unpinned one; `id` unused). 0 when done,
// -errno when refused, -1 when the daemon did not answer. A restore has
// committed the page by the time it answers, so a paste after it pastes
// the entry.
int uclip_history_ask(int what, unsigned id, int arg);

#ifdef __cplusplus
}
#endif

#endif // ULIB_UCLIP_H
