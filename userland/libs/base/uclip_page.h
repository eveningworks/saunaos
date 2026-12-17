#ifndef ULIB_UCLIP_PAGE_H
#define ULIB_UCLIP_PAGE_H

#include <stdint.h>

// The clipboard's shared page: the contract between every app's
// media/uclip.c and /bin/clipboardd, and between no other two things.
//
// **IT IS NOT IN kernel/include/abi/ ON PURPOSE.** That directory is
// the kernel<->userland contract, and the kernel has no part in this
// any more: the clipboard is a named shared-memory object created by a
// ring-3 service, so this is a userland<->userland contract and lives
// with the library that speaks it.
//
// WHY A SERVICE AND NOT THE KERNEL. It used to be a buffer inside
// kernel/proc/win_server.c, reached by a syscall. That put untrusted
// user data and a piece of DESKTOP POLICY -- what a clipboard is,
// what a cut means -- in ring 0, which is the one thing CLAUDE.md says
// ring 0 must not contain. Every system that has thought about it
// agrees: macOS has `pboard`, Android's ClipboardManager lives in
// system_server, and Windows' copy-into-system-memory design is the
// outlier that sat in win32k.sys and has been moving out ever since.
// `/bin/soundd` is this repository's own worked example of the shape.
//
// WHY THE DATA PATH HAS NO SERVER IN IT. The daemon does not carry
// bytes. It CREATES the object and owns its lifetime -- which is the
// whole reason the clipboard survives every app exiting, and the
// original argument for keeping it in the kernel -- and it breaks a
// lock whose owner died. Clients read and write the page directly, so
// a paste costs no syscall and no context switch, and an app that
// wants to grey out its Paste item can watch `serial` for free.
//
// THE BEACON IS THE OBJECT. There is no separate "is it running" name:
// opening CLIP_SHM_NAME either works, or the service is not up.

#define CLIP_SHM_NAME "clipboard"

// THE INLINE AREA: a payload this size or smaller is copied into the page
// itself, a memcpy under its lock. A larger one goes in an OBJECT of its
// own, "clipboard/<n>", made to its size by clipboardd on request over
// CLIP_SERVER_NAME (docs/design/clipboard-design.md, option B1). Every name is
// under "clipboard/", so one unveil("shm:clipboard") reaches the page,
// the server and every object (sandbox.c's covers()).
#define CLIP_BYTES 65536

#define CLIP_INLINE 0   // `where`: the payload is in `data`
#define CLIP_OBJECT 1   // `where`: the payload is object `object`

#define CLIP_SERVER_NAME "clipboard/ctl"   // a uchan (base/uchan.h)
#define CLIP_OBJECT_FMT  "clipboard/%u"    // an object's name, from its number

// CLIP_REQ_OBJECT: make an object of `len` bytes. The copier fills it,
// then commits the page naming it; clipboardd unlinks it once neither the
// page nor the history names it. One not named yet is kept until its copier asks again or its
// channel goes -- one in flight per process.
//
// The others are the HISTORY's (CLIP_HIST_NAME below), each naming an
// entry by `id`: put it back on the clipboard, as a copy; forget it; pin
// it (`len` 1) or unpin it (`len` 0); forget every entry not pinned (`id`
// unused). Only the compositor, or root unpledged, may ask: the history
// is past copies, which a sandbox's unveil of the clipboard does not reach.
#define CLIP_REQ_OBJECT       1
#define CLIP_REQ_HIST_RESTORE 2
#define CLIP_REQ_HIST_REMOVE  3
#define CLIP_REQ_HIST_PIN     4
#define CLIP_REQ_HIST_CLEAR   5
struct clip_req   { uint32_t what; uint32_t id; uint64_t len; };
struct clip_reply { int32_t status; uint32_t object; };   // status: 0 or -errno

// No ceiling but memory -- Windows has none either -- and clipboardd
// logs every object past this, so a copy holding a lot of RAM is seen.
#define CLIP_OBJECT_LOG_BYTES (64ull * 1024 * 1024)
#define CLIP_DRAG_BYTES 8192 // the drag slot's inline area; a larger drag goes in an object too

#define CLIP_OP_NONE 0
#define CLIP_OP_COPY 1
#define CLIP_OP_CUT  2

#define CLIP_KIND_FILES 0
#define CLIP_KIND_TEXT  1
#define CLIP_KIND_IMAGE 2   // one entry: a QOI file under CLIP_IMAGE_DIR_FMT

// Where a copied picture's file lives: the copier writes it, the page
// names it, and clipboardd deletes the ones no page names any more. ONE
// FOLDER PER ACCOUNT, the page's `uid`, mode 0700 and that account's --
// clipboardd makes it, and a copier refuses one anybody else owns. In
// RAM: a clipboard does not outlive a boot.
#define CLIP_IMAGE_DIR_FMT "/tmp/clipboard-%u"

// Written LAST when the daemon initialises the page, and checked by
// every client: a mapping whose magic is unset is one whose other
// fields have not been written yet.
#define CLIP_MAGIC 0x35504C43u // 'CLP5': `src_pid` (CLIP, CLP2..CLP4 are older)

// A writer that cannot take the lock this many spins gives up and
// REFUSES the copy. Contention is a memcpy wide, so reaching this at
// all means the holder is stuck rather than slow.
#define CLIP_LOCK_SPINS 200000

// And the daemon breaks a lock held longer than this, because the only
// way one stays taken is an owner that died inside it.
#define CLIP_LOCK_STALE_MS 2000

struct clip_page {
    uint32_t magic;
    // THE ACCOUNT WHOSE CLIPBOARD THIS IS: clipboardd's, one per session
    // (services.d/clipboardd's User=@session), and only its processes
    // and root's may open the page (SHM_USER). Names the picture folder.
    uint32_t uid;
    // clipboardd's pid: a client checks now and then that the name is
    // still this daemon's (SHM_FROM), since a daemon killed outright
    // never clears the magic.
    uint32_t daemon_pid;

    // SEQLOCK. Odd while a writer is mid-update; a reader takes it
    // before and after its copy and retries if the two differ. That is
    // what makes a paste lock-free and syscall-free -- readers never
    // block a writer and never block each other, which matters because
    // reading is what happens on every frame that greys a menu item.
    uint32_t seq;

    // WRITER MUTUAL EXCLUSION, separate from the seqlock because a
    // seqlock alone assumes ONE writer and any app may copy. Holds the
    // owner's pid rather than a flag, so a stuck lock names who stuck
    // it in the daemon's log.
    uint32_t lock;
    uint32_t lock_pid;
    uint64_t lock_ms;   // monotonic ms at which it was taken

    uint32_t op;        // CLIP_OP_*
    uint32_t kind;      // CLIP_KIND_*
    uint32_t count;     // entries packed into `data`
    uint32_t len;       // bytes of `data` in use, the NULs included

    // BUMPED ON EVERY COMMIT, and never reused. It is how a client
    // notices that somebody else replaced the clipboard underneath it,
    // and comparing payloads to decide that would be both slower and
    // wrong -- copying the same file twice is a real change to the
    // cut/copy mode.
    uint32_t serial;

    // WHERE THE PAYLOAD IS: CLIP_INLINE, in `data`, or CLIP_OBJECT, in
    // object number `object`, `len` bytes of it. An object is FILLED
    // BEFORE the page names it and never written after, so a reader that
    // mapped it holds a whole clipboard however the page moves on.
    uint32_t where;
    uint32_t object;

    // WHO COMMITTED the clipboard: the copier's pid, for the history's
    // "copied from" -- clipboardd reads it as the copy lands, while the
    // copier is most likely still alive to be named. 0 for clipboardd's own.
    uint32_t src_pid;
    uint32_t pad0;

    // `count` NUL-terminated strings packed end to end: absolute paths
    // when the kind is FILES, one run of text (count 1, its NUL
    // included in `len`) when it is TEXT. Inline only.
    char data[CLIP_BYTES];

    // THE DRAG SLOT: what a drag in flight is carrying, beside the
    // clipboard and never in it -- X11's XdndSelection and Wayland's
    // data source are separate from the clipboard for the same reason,
    // that a drag must not clobber what was copied. Written by the
    // SOURCE when its drag starts, read by whatever the compositor
    // offers it to, cleared when the drag ends. Same seqlock and lock
    // as the clipboard: one writer at a time, readers retry.
    uint32_t drag_kind;    // CLIP_KIND_*
    uint32_t drag_count;
    uint32_t drag_len;
    uint32_t drag_serial;
    uint32_t drag_pid;     // who is dragging; 0 for nobody
    uint32_t drag_where;   // CLIP_INLINE | CLIP_OBJECT, as `where`
    uint32_t drag_object;
    char drag_data[CLIP_DRAG_BYTES];
};

// --- THE HISTORY: Super+V's list ----------------------------------------
//
// clipboardd KEEPS what was on the clipboard -- the last CLIP_HIST_KEEP
// copies, and every one pinned (saved in the account's home, so a pin
// outlives the session) -- and publishes a SUMMARY of each in this object
// for the compositor's panel to draw. The payloads stay in the daemon; a
// pick asks for one back with CLIP_REQ_HIST_RESTORE, which the daemon
// commits to the page as a copy. Windows' Clipboard User Service is the
// shape: a service holds the history, the shell shows it.
//
// NOT UNDER "clipboard/" ON PURPOSE: a sandbox's unveil("shm:clipboard")
// reaches the clipboard and must not reach past copies. SHM_USER like the
// page; root opens it from the page's daemon_pid.
//
// ONE WRITER, the daemon, so the seqlock alone is enough: odd while it
// rewrites, and a reader retries across a change. `serial` moves on every
// change, for a panel to notice one.
#define CLIP_HIST_NAME    "cliphist"
#define CLIP_HIST_MAGIC   0x31484C43u   // 'CLH1'
#define CLIP_HIST_KEEP    25            // unpinned entries kept, Windows' number
#define CLIP_HIST_SLOTS   50            // and pins beside them
#define CLIP_HIST_PREVIEW 256
// A copy larger than this is not kept -- Windows' 4 MB per item.
#define CLIP_HIST_MAX_BYTES (4u * 1024 * 1024)

#define CLIP_HIST_PINNED 1u

struct clip_hist_entry {
    uint32_t id;        // never reused while the daemon runs; a request names this
    uint32_t kind;      // CLIP_KIND_*
    uint32_t count;
    uint32_t flags;     // CLIP_HIST_*
    uint64_t len;       // the whole payload's bytes
    int64_t  when;      // when copied, seconds since the epoch
    char source[24];    // the copier's program name, "" when not known
    // TEXT: its first bytes, cut on a character, NUL-terminated. FILES:
    // the first paths, packed NUL-separated as the page packs them, as
    // many WHOLE ones as fit. IMAGE: the picture file's path.
    char preview[CLIP_HIST_PREVIEW];
};

struct clip_hist {
    uint32_t magic;
    uint32_t seq;       // the seqlock
    uint32_t serial;    // bumped on every change
    uint32_t count;     // entries in `e`, NEWEST FIRST
    struct clip_hist_entry e[CLIP_HIST_SLOTS];
};

#endif // ULIB_UCLIP_PAGE_H
