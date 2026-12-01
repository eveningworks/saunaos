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

// The one request: make an object of `len` bytes. The copier fills it,
// then commits the page naming it; clipboardd unlinks it once no page
// names it. One not named yet is kept until its copier asks again or its
// channel goes -- one in flight per process.
#define CLIP_REQ_OBJECT 1
struct clip_req   { uint32_t what; uint32_t pad; uint64_t len; };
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
#define CLIP_MAGIC 0x34504C43u // 'CLP4': `uid` (CLIP, CLP2, CLP3 are older)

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

#endif // ULIB_UCLIP_PAGE_H
