// ramfs -- a filesystem that lives in the kernel heap and nowhere else.
//
// WHAT IT IS FOR: being the root when there is no usable drive. Before
// this existed, a diskless boot mounted NOTHING while announcing
// `fs: active backend: tfs3 (RAM-only)` -- a label on an absence, with
// every fs_* call failing and two comments in the tree pointing at each
// other about a mode neither implemented. See docs/design/rootfs-design.md.
//
// WHY NOT TFS3 ON A RAM DISK, which the live CD already does through
// block_ram.c: that means running a real on-disk format over memory --
// a superblock, block groups, backups and a JOURNAL, every one of them
// paying for durability that memory cannot have. The journal is the
// point of TFS3 and is pure overhead here. A block device also fixes
// the size at mount, where a filesystem in the heap can grow into
// whatever is actually free.
//
// IT IS `ramfs`, NOT `tmpfs`, and the distinction is real rather than
// cosmetic: tmpfs can page to swap, this kernel has no swap, and
// borrowing the name would promise a mechanism that does not exist.
// **That stays true now that this backs `/tmp`**, which is the obvious
// moment to start calling it tmpfs. What is missing is not the mount,
// it is that nothing can evict these chunks: they are whole frames now,
// as tmpfs's are pages, but there is no swap to page them to. See
// docs/design/swap-design.md, stage 6.
//
// ---- the three decisions worth knowing before editing ----
//
// 1. A NODE KNOWS ITS PARENT, AND NOTHING KNOWS ITS CHILDREN. Listing
//    a directory scans the node table for entries whose parent is that
//    directory. The obvious alternative -- first-child/next-sibling
//    links -- makes listing touch only the directory's own children,
//    and makes create, delete and rename each unlink-and-relink three
//    fields that must agree. This way every one of those is a single
//    field write that cannot leave a dangling link. The cost is a scan
//    of the node table per lookup -- as long as the most nodes this
//    mount has held at once, never a fixed maximum -- not what a
//    directory listing will be waiting on.
//
// 2. FILE DATA IS ONE FRAME PER CHUNK, STRAIGHT FROM pmm. One buffer
//    per file would need a physically contiguous run as large as the
//    file -- 6144 frames for a 24 MiB file -- which fails on a
//    fragmented machine while `meminfo` still shows memory free.
//    Fixed RAMFS_CHUNK frames, addressed through a per-file pointer
//    array, never need a run. They are NOT kmalloc'd: the kernel heap
//    keeps a region until every block in it is free, so a deleted file's
//    chunks, interleaved with live ones, would never reach pmm -- nor,
//    under a hypervisor, the host (page_report.h). A NULL chunk reads as
//    zeroes, which is also what makes fs_truncate()'s "growing does not
//    consume blocks" contract true here for free.
//
// 3. IT HAS A BUDGET, because this kernel has no OOM killer. Linux's
//    ramfs is famously unbounded and relies on one. Here the ramfs and
//    the kernel heap draw from the same frames, so an unbounded write
//    would take out the allocator every other subsystem depends on.
//    Half of free memory at mount, which is tmpfs's own default, and
//    over it every allocating write fails exactly as a full disk does.
#include "fs.h"
#include "fs_ops.h"
#include "block.h" // struct block_device -- the ops signatures take one
#include "ramfs.h"
#include "ktime.h"
#include "caltime.h"
#include "mount.h"
#include "heap.h"
#include "klog.h"
#include "kfmt.h"
#include "errno.h" // ramfs_set_mtime returns a negative errno
#include "errno.h"   // -EEXIST from create_excl
#include "string.h"
#include "pmm.h"
#include "tz.h"
#include "storage_config.h" // storage.ramfs_size -- the budget's middle source

// One frame -- see decision 2 above.
#define RAMFS_CHUNK 4096
// THE LARGEST FILE, Linux's s_maxbytes: every chunk index fits 31 bits,
// so chunk_at()'s uint32_t index and chunks_reserve()'s doubling cannot
// wrap. A write or truncate past it is refused; one at 8 TiB wrapped the
// doubling to 0 and spun forever inside the syscall.
#define RAMFS_MAX_BYTES ((uint64_t)0x7FFFFFFF * RAMFS_CHUNK)

static uint8_t *chunk_new(void) {
    uint64_t phys = pmm_alloc_user_frame();
    return phys ? (uint8_t *)(uintptr_t)phys : 0; // every managed frame is identity-mapped
}

static void chunk_free(uint8_t *c) { pmm_free_frame((uint64_t)(uintptr_t)c); }

// THE NODE TABLE GROWS, from this many pointers, doubling. There is
// no node-count ceiling of its own: every node takes its struct AND
// its table pointer from the mount's byte budget (decision 3), so the
// budget -- half of free memory by default -- is what bounds the
// count, and a full ramfs refuses a create the way a full disk does.
// The first table is allocated with the mount's state, before the
// root exists, so a mount that can allocate its state can hold its
// root (it was a fixed 4096 in that state, 32 KiB, until 2026-10-28).
#define RAMFS_NODES_FIRST 64
#define RAMFS_NODE_COST (sizeof(struct rnode) + sizeof(struct rnode *))

// Chunk pointers per file: the first array holds this many, and it
// DOUBLES after that -- a fixed step re-copied the array every 128 KiB
// of a growing file. Bounded by the budget in practice; the array itself
// is one contiguous allocation, which is why it is pointers and not data
// (a 24 MiB file's array is 48 KiB, against 24 MiB if the data lived
// there).
#define RAMFS_CHUNKS_GROW 32

struct rnode {
    // kmalloc'd to fit, at most FS_NAME_MAX bytes (what a disk takes), and
    // charged to the budget beside the node. Lock-free readers walk names
    // under the mount's trylocked lock, so a rename never swaps one under them.
    char *name;
    int32_t parent;         // index into sbi->nodes; -1 only for the root
    uint8_t is_dir;
    uint64_t size;          // bytes; a directory's stays 0
    uint64_t created;
    uint64_t modified;
    uint32_t modified_ns;   // what make orders two edits in one second by
    uint16_t mode;          // permission bits; 0755 less the creator's umask
    uint32_t uid, gid;      // whoever made it (fs_new_attrs())
    uint8_t **chunks;       // NULL for a directory, or an empty file
    uint32_t chunk_cap;     // entries in chunks[], not bytes
};

// PER MOUNT, and every function that touches it is handed it as `sbi`
// (fs_ops.h). nodes[] IS the filesystem, so a second ramfs mount is
// simply a second tree.
struct ramfs_state {
    struct rnode **nodes;   // `cap` entries; NULL = free. Under the mount's lock
    int cap;
    int free_hint;          // no free entry below this; a hint, rechecked
    int mounted;
    uint64_t budget;   // bytes ramfs may hold, decided at mount
    uint64_t used;     // bytes it currently holds

    // The whole-file staging buffer read() hands back a pointer into --
    // the same contract tfs3.c's read() has, and the same hazard: it is
    // freed on the next call. fs.h's own comment tells kernel-side
    // callers to prefer fs_read_into(); nothing changes here.
};

// ---- time -----------------------------------------------------------

// One line, one number, said where the number is actually decided --
// the test seam overrides the budget after init() and must not leave a
// log claiming the default.
static void ramfs_log_budget(struct ramfs_state *sbi, const char *why) {
    if (sbi->budget >= 1024 * 1024)
        klog_printf("ramfs: mounted, budget %u MiB (%s)\n",
                    (unsigned)(sbi->budget / (1024 * 1024)), why);
    else
        klog_printf("ramfs: mounted, budget %u KiB (%s)\n",
                    (unsigned)(sbi->budget / 1024), why);
}

static uint64_t now_epoch(void) {
    struct rtc_time t;
    ktime_read(&t);
    return cal_rtc_to_epoch(&t);
}

// `modified` and its nanoseconds, now -- every write's time.
static void stamp(struct rnode *n) {
    uint64_t ns = ktime_now_ns();
    n->modified = ns / 1000000000u;
    n->modified_ns = (uint32_t)(ns % 1000000000u);
}

// ---- the budget -----------------------------------------------------

static int budget_take(struct ramfs_state *sbi, uint64_t bytes) {
    if (sbi->used + bytes > sbi->budget) return 0;
    sbi->used += bytes;
    return 1;
}

static void budget_give(struct ramfs_state *sbi, uint64_t bytes) {
    sbi->used = (sbi->used >= bytes) ? sbi->used - bytes : 0;
}

// ---- nodes ----------------------------------------------------------

static void free_chunks(struct ramfs_state *sbi, struct rnode *n) {
    if (!n->chunks) return;
    for (uint32_t i = 0; i < n->chunk_cap; i++) {
        if (n->chunks[i]) {
            chunk_free(n->chunks[i]);
            budget_give(sbi, RAMFS_CHUNK);
        }
    }
    budget_give(sbi, (uint64_t)n->chunk_cap * sizeof(uint8_t *));
    kfree(n->chunks);
    n->chunks = 0;
    n->chunk_cap = 0;
}

static void node_free(struct ramfs_state *sbi, int idx) {
    if (idx < 0 || idx >= sbi->cap) return;
    struct rnode *n = sbi->nodes[idx];
    if (!n) return;
    free_chunks(sbi, n);
    budget_give(sbi, RAMFS_NODE_COST);
    if (n->name) {   // the root has none
        budget_give(sbi, k_strlen(n->name) + 1);
        kfree(n->name);
    }
    kfree(n);
    sbi->nodes[idx] = 0;
    if (idx < sbi->free_hint) sbi->free_hint = idx;
}

// Doubles the node table. Every caller holds the mount's lock, and
// nothing keeps a pointer into the table across a call -- an index is
// what a node is known by.
static int nodes_grow(struct ramfs_state *sbi) {
    int cap = sbi->cap ? sbi->cap * 2 : RAMFS_NODES_FIRST;
    struct rnode **n = kzalloc((uint32_t)cap * sizeof *n);
    if (!n) return 0;
    if (sbi->nodes) {
        k_memcpy(n, sbi->nodes, (uint32_t)sbi->cap * sizeof *n);
        kfree(sbi->nodes);
    }
    sbi->nodes = n;
    sbi->cap = cap;
    return 1;
}

// A copy of the `len` bytes at `name`, charged to the budget: what a
// node's name costs, as its struct does. NULL out of budget or memory.
static char *name_alloc(struct ramfs_state *sbi, const char *name, int len) {
    if (len <= 0 || len > FS_NAME_MAX || !budget_take(sbi, (uint64_t)len + 1)) return 0;
    char *c = kmalloc((size_t)len + 1);
    if (!c) { budget_give(sbi, (uint64_t)len + 1); return 0; }
    k_memcpy(c, name, (size_t)len);
    c[len] = 0;
    return c;
}

static void name_free(struct ramfs_state *sbi, char *name) {
    budget_give(sbi, k_strlen(name) + 1);
    kfree(name);
}

static int node_alloc(struct ramfs_state *sbi, const char *name, int len, int parent, int is_dir) {
    char *nm = name_alloc(sbi, name, len);
    if (!nm) return -1;
    if (!budget_take(sbi, RAMFS_NODE_COST)) { name_free(sbi, nm); return -1; }
    int i = sbi->free_hint;
    while (i < sbi->cap && sbi->nodes[i]) i++;
    struct rnode *n = (i < sbi->cap || nodes_grow(sbi)) ? kmalloc(sizeof(struct rnode)) : 0;
    if (!n) { budget_give(sbi, RAMFS_NODE_COST); name_free(sbi, nm); return -1; }
    k_memset(n, 0, sizeof *n);
    n->name = nm;
    n->parent = (int32_t)parent;
    n->is_dir = (uint8_t)(is_dir != 0);
    stamp(n);
    n->created = n->modified;
    {
        // 0755 for files too, tfs3's default and for its reason
        // (tfs3_internal.h, T3_MODE_DEFAULT): a program built into /tmp
        // by a tool that never chmods must still run.
        struct fs_new_attrs a;
        const struct rnode *pn = parent >= 0 ? sbi->nodes[parent] : 0;
        struct fs_parent_attrs pa = { pn ? pn->uid : 0, pn ? pn->gid : 0, pn ? pn->mode : 0 };
        fs_new_attrs(0755, is_dir, pn ? &pa : 0, &a);
        n->mode = a.mode;
        n->uid = a.uid;
        n->gid = a.gid;
    }
    sbi->nodes[i] = n;
    sbi->free_hint = i + 1;
    return i;
}

// ---- paths ----------------------------------------------------------
//
// Each backend normalizes for itself (fs_ops.h says so, because a
// future filesystem might have different path rules). These are TFS3's
// rules: absolute, no "." or "..", no trailing slash, and a bare name
// is treated as a child of the root for callers that predate
// directories.

static int name_matches(const struct rnode *n, const char *seg, int len) {
    if (len <= 0 || len > FS_NAME_MAX || !n->name) return 0;
    if (k_strlen(n->name) != (size_t)len) return 0;
    return k_memcmp(n->name, seg, (size_t)len) == 0;
}

static int find_child(struct ramfs_state *sbi, int parent, const char *seg, int len) {
    for (int i = 0; i < sbi->cap; i++) {
        struct rnode *n = sbi->nodes[i];
        if (!n || n->parent != parent) continue;
        if (name_matches(n, seg, len)) return i;
    }
    return -1;
}

// Walks `path` and returns its node index, or -1. `stop_before_last`
// resolves only the parent directory and hands back the final
// component through `leaf`/`leaf_len` -- one walker for both jobs, so
// "where does this path live" is answered in exactly one place.
static int walk(struct ramfs_state *sbi, const char *path, int stop_before_last,
                const char **leaf, int *leaf_len) {
    if (!path || !*path) return -1;
    if (k_strlen(path) >= FS_PATH_MAX) return -1;

    const char *p = path;
    if (*p == '/') p++;

    int cur = 0; // the root
    if (!*p) {
        // The root itself. It has no last component, so a caller
        // asking for the parent of "/" is asking something meaningless.
        if (stop_before_last) return -1;
        return 0;
    }

    while (*p) {
        const char *seg = p;
        while (*p && *p != '/') p++;
        int len = (int)(p - seg);
        if (len == 0) return -1;                       // "//" or a trailing slash
        if (len == 1 && seg[0] == '.') return -1;      // not normalized
        if (len == 2 && seg[0] == '.' && seg[1] == '.') return -1;
        if (len > FS_NAME_MAX) return -1;

        int last = (*p == 0);
        if (last && stop_before_last) {
            *leaf = seg;
            *leaf_len = len;
            return cur;
        }
        int next = find_child(sbi, cur, seg, len);
        if (next < 0) return -1;
        if (!last && !sbi->nodes[next]->is_dir) return -1; // a file used as a directory
        cur = next;
        if (*p == '/') {
            p++;
            // A TRAILING SLASH IS NOT NORMALIZED, and accepting it
            // would make "/d" and "/d/" two spellings of one path --
            // fs.h says callers normalize, so a backend that guesses
            // here disagrees with the shell's `cd` about what a path
            // is. Caught by a KTEST, which is why it says so.
            if (!*p) return -1;
        }
    }
    return cur;
}

static int find(struct ramfs_state *sbi, const char *path) {
    const char *leaf; int len;
    return walk(sbi, path, 0, &leaf, &len);
}

// Resolves `path` to (parent, leaf) and refuses anything that could not
// be created there: a missing parent, a parent that is a file, or a
// name already taken.
static int resolve_new(struct ramfs_state *sbi, const char *path, int *out_parent,
                       const char **out_leaf, int *out_len) {
    const char *leaf; int len;
    int parent = walk(sbi, path, 1, &leaf, &len);
    if (parent < 0 || !sbi->nodes[parent] || !sbi->nodes[parent]->is_dir) return 0;
    *out_parent = parent;
    *out_leaf = leaf;
    *out_len = len;
    return 1;
}

static int has_children(struct ramfs_state *sbi, int idx) {
    for (int i = 0; i < sbi->cap; i++)
        if (sbi->nodes[i] && sbi->nodes[i]->parent == idx) return 1;
    return 0;
}

// ---- file data ------------------------------------------------------

static int chunks_reserve(struct ramfs_state *sbi, struct rnode *n, uint32_t want) {
    if (want <= n->chunk_cap) return 1;
    uint32_t cap = n->chunk_cap ? n->chunk_cap : RAMFS_CHUNKS_GROW;
    while (cap < want) cap *= 2;

    uint64_t bytes = (uint64_t)cap * sizeof(uint8_t *);
    if (!budget_take(sbi, bytes - (uint64_t)n->chunk_cap * sizeof(uint8_t *))) return 0;
    uint8_t **grown = kmalloc((size_t)bytes);
    if (!grown) {
        budget_give(sbi, bytes - (uint64_t)n->chunk_cap * sizeof(uint8_t *));
        return 0;
    }
    k_memset(grown, 0, (size_t)bytes);
    if (n->chunks) {
        k_memcpy(grown, n->chunks, (size_t)n->chunk_cap * sizeof(uint8_t *));
        kfree(n->chunks);
    }
    n->chunks = grown;
    n->chunk_cap = cap;
    return 1;
}

// The chunk holding byte `off`, allocating it if `create`. A NULL
// return with create==0 is a HOLE, which reads as zeroes -- that is
// what makes a grown-but-unwritten range cost nothing.
static uint8_t *chunk_at(struct ramfs_state *sbi, struct rnode *n, uint64_t off, int create) {
    if (off >= RAMFS_MAX_BYTES) return 0;   // a hole: never a wrapped index
    uint32_t idx = (uint32_t)(off / RAMFS_CHUNK);
    if (idx >= n->chunk_cap) {
        if (!create) return 0;
        if (!chunks_reserve(sbi, n, idx + 1)) return 0;
    }
    if (!n->chunks[idx] && create) {
        if (!budget_take(sbi, RAMFS_CHUNK)) return 0;
        n->chunks[idx] = chunk_new();
        if (!n->chunks[idx]) { budget_give(sbi, RAMFS_CHUNK); return 0; }
        k_memset(n->chunks[idx], 0, RAMFS_CHUNK);
    }
    return n->chunks[idx];
}

static uint32_t read_at(struct ramfs_state *sbi, struct rnode *n, uint64_t off, void *buf, uint32_t len) {
    if (off >= n->size) return 0;
    if (off + len > n->size) len = (uint32_t)(n->size - off);
    uint8_t *out = buf;
    uint32_t done = 0;
    while (done < len) {
        uint64_t at = off + done;
        uint32_t in_chunk = (uint32_t)(at % RAMFS_CHUNK);
        uint32_t take = RAMFS_CHUNK - in_chunk;
        if (take > len - done) take = len - done;
        uint8_t *c = chunk_at(sbi, n, at, 0);
        if (c) k_memcpy(out + done, c + in_chunk, take);
        else k_memset(out + done, 0, take);   // a hole
        done += take;
    }
    return done;
}

static int write_at(struct ramfs_state *sbi, struct rnode *n, uint64_t off, const void *buf, uint32_t len) {
    const uint8_t *in = buf;
    uint32_t done = 0;
    while (done < len) {
        uint64_t at = off + done;
        uint32_t in_chunk = (uint32_t)(at % RAMFS_CHUNK);
        uint32_t take = RAMFS_CHUNK - in_chunk;
        if (take > len - done) take = len - done;
        uint8_t *c = chunk_at(sbi, n, at, 1);
        if (!c) return 0;                      // out of budget or memory
        k_memcpy(c + in_chunk, in + done, take);
        done += take;
    }
    if (off + len > n->size) n->size = off + len;
    stamp(n);
    return 1;
}

// ---- fs_ops ---------------------------------------------------------

static int ramfs_probe(void *st, const struct block_device *dev) {
    (void)st;
    (void)dev;
    // NEVER claims a device. ramfs is chosen by POLICY in vfs.c, not by
    // detection -- there is no superblock to recognise, and a backend
    // that claimed a disk it cannot read would be the worst possible
    // answer to "what is on this drive".
    return 0;
}

static int ramfs_wipe(void *st, const struct block_device *dev) {
    (void)st;
    (void)dev;
    // Nothing on any disk bears its signature, so there is nothing to
    // erase. Success, per fs_ops.h ("nothing to wipe counts as
    // success").
    return 1;
}

static void drop_everything(struct ramfs_state *sbi) {
    for (int i = 1; i < sbi->cap; i++) node_free(sbi, i);
    node_free(sbi, 0);
    sbi->used = 0;
    sbi->free_hint = 0;
}

static int ramfs_format(void *st, const struct block_device *dev) {
    struct ramfs_state *sbi = st;
    (void)dev;
    drop_everything(sbi);
    return 1;
}

static int ramfs_init(void *st, const struct block_device *dev, uint64_t size_bytes) {
    struct ramfs_state *sbi = st;
    (void)dev; // ramfs has no volume -- it IS the volume
    drop_everything(sbi);

    // THE BUDGET, IN THREE STEPS, MOST SPECIFIC FIRST: what this mount
    // asked for (`mount -o size=`), then `storage.ramfs_size`, then half
    // of what the frame allocator says is free -- tmpfs's own default.
    //
    // The last step is not merely a fallback, it is what keeps a
    // DISKLESS BOOT working: the root ramfs is mounted from fs_init(),
    // before /etc is readable and before storage_config_init() has run,
    // so the setting is still 0 there and the root gets the whole rule
    // rather than a /tmp-sized cap. Anything that gave the setting a
    // non-zero compiled default would shrink a diskless root to it, and
    // nothing would say so.
    const char *why = "half of free memory";
    if (size_bytes) {
        sbi->budget = size_bytes;
        why = "this mount";
    } else if (storage_ramfs_size_bytes()) {
        sbi->budget = storage_ramfs_size_bytes();
        why = "storage.ramfs_size";
    } else {
        uint64_t free_bytes = pmm_zone_free_frames(PMM_ZONE_DMA32) * 4096ull;
        sbi->budget = free_bytes / 2;
    }

    // The root. If this fails the machine has no filesystem at all,
    // which is exactly what ramfs exists to prevent -- so it is the one
    // allocation whose failure is worth a loud line. Slot 0: the state
    // came with a table (ramfs_state_alloc()).
    sbi->nodes[0] = sbi->cap ? kmalloc(sizeof(struct rnode)) : 0;
    if (!sbi->nodes[0]) {
        klog_write(KLOG_ERR "ramfs: cannot allocate a root directory -- not mounted\n");
        return -1;
    }
    k_memset(sbi->nodes[0], 0, sizeof(struct rnode));
    sbi->nodes[0]->parent = -1;
    sbi->nodes[0]->is_dir = 1;
    stamp(sbi->nodes[0]);
    sbi->nodes[0]->created = sbi->nodes[0]->modified;
    sbi->used = RAMFS_NODE_COST;
    sbi->free_hint = 1;
    sbi->mounted = 1;

    ramfs_log_budget(sbi, why);
    // 0, NOT 1: mounted, and never persistent. fs_is_persistent()
    // reports this straight through to `df`, `fsck` and About, so the
    // truth is stated once here rather than special-cased there.
    return 0;
}

static int ramfs_create_excl(void *st, const char *path) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted) return 0;
    if (find(sbi, path) >= 0) return -EEXIST;
    int parent; const char *leaf; int len;
    if (!resolve_new(sbi, path, &parent, &leaf, &len)) return 0;
    return node_alloc(sbi, leaf, len, parent, 0) >= 0;
}

static int ramfs_touch(void *st, const char *path) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted) return 0;
    int existing = find(sbi, path);
    if (existing >= 0) {
        if (sbi->nodes[existing]->is_dir) return 0;
        stamp(sbi->nodes[existing]);
        return 1;
    }
    int parent; const char *leaf; int len;
    if (!resolve_new(sbi, path, &parent, &leaf, &len)) return 0;
    return node_alloc(sbi, leaf, len, parent, 0) >= 0;
}

static int ramfs_mkdir(void *st, const char *path) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted) return 0;
    if (find(sbi, path) >= 0) return 0;
    int parent; const char *leaf; int len;
    if (!resolve_new(sbi, path, &parent, &leaf, &len)) return 0;
    return node_alloc(sbi, leaf, len, parent, 1) >= 0;
}

static int ramfs_write(void *st, const char *path, const char *data, int append) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted || !data) return 0;
    int idx = find(sbi, path);
    if (idx < 0) {
        if (!ramfs_touch(st, path)) return 0;
        idx = find(sbi, path);
        if (idx < 0) return 0;
    }
    struct rnode *n = sbi->nodes[idx];
    if (n->is_dir) return 0;
    uint32_t len = (uint32_t)k_strlen(data);
    if (!append) {
        free_chunks(sbi, n);
        n->size = 0;
    }
    if (len == 0) { stamp(n); return 1; }
    return write_at(sbi, n, n->size, data, len);
}

static int ramfs_del(void *st, const char *path) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted) return 0;
    int idx = find(sbi, path);
    if (idx <= 0) return 0;                  // no such thing, or the root
    if (sbi->nodes[idx]->is_dir && has_children(sbi, idx)) return 0;
    node_free(sbi, idx);
    return 1;
}

static uint64_t ramfs_size(void *st, const char *path) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted) return 0;
    int idx = find(sbi, path);
    if (idx < 0 || sbi->nodes[idx]->is_dir) return 0;
    return sbi->nodes[idx]->size;
}

static uint32_t ramfs_read_range(void *st, const char *path, uint64_t offset, void *buf, uint32_t len) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted || !buf || !len) return 0;
    int idx = find(sbi, path);
    if (idx < 0 || sbi->nodes[idx]->is_dir) return 0;
    return read_at(sbi, sbi->nodes[idx], offset, buf, len);
}

static int ramfs_write_range(void *st, const char *path, uint64_t offset, const void *buf, uint32_t len) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted || !buf) return 0;
    int idx = find(sbi, path);
    if (idx < 0) {
        if (!ramfs_touch(st, path)) return 0;
        idx = find(sbi, path);
        if (idx < 0) return 0;
    }
    if (sbi->nodes[idx]->is_dir) return 0;
    if (offset == FS_OFFSET_END) offset = sbi->nodes[idx]->size;
    if (len == 0) return 1;
    if (offset > RAMFS_MAX_BYTES || len > RAMFS_MAX_BYTES - offset) return 0;
    return write_at(sbi, sbi->nodes[idx], offset, buf, len);
}

// A chunk table a lock-free write may grow to, in entries: 128 KiB, a
// 64 MiB file. Its doubling copies and zeroes the whole table with
// interrupts off; past this the locked path grows it.
#define RAMFS_LOCKLESS_TABLE 16384u

// fs_ops.lockless_write_ok: an existing file, and a table that needs no
// growth past RAMFS_LOCKLESS_TABLE -- so a byte written at 64 GiB, or
// appended to a file that big, costs what its length does.
static int ramfs_lockless_write_ok(void *st, const char *path, uint64_t offset, uint32_t len) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted || len == 0) return 0;
    int idx = find(sbi, path);
    if (idx < 0 || sbi->nodes[idx]->is_dir) return 0;
    struct rnode *n = sbi->nodes[idx];
    if (offset == FS_OFFSET_END) offset = n->size;
    if (offset > RAMFS_MAX_BYTES || len > RAMFS_MAX_BYTES - offset) return 0;
    uint64_t last = (offset + len - 1) / RAMFS_CHUNK;
    return last < n->chunk_cap || last < RAMFS_LOCKLESS_TABLE / 2;
}

// The steppable pairs. They exist so a caller can avoid BLOCKING on
// slow I/O (fs.h's async-I/O item); a memcpy has nothing to yield
// between, so each begins by doing the whole thing and the first step
// reports the result. The handle is still allocated and still freed on
// the terminal result, because that is the contract callers are
// written against -- honouring it cheaply beats reinterpreting it.
struct ramfs_step {
    int ok;
    uint32_t total;
};

static void *ramfs_write_range_begin(void *st, const char *path, uint64_t offset,
                                     const void *buf, uint32_t len) {
    struct ramfs_step *h = kmalloc(sizeof *h);
    if (!h) return 0;
    h->ok = ramfs_write_range(st, path, offset, buf, len);
    h->total = h->ok ? len : 0;
    return h;
}

static int ramfs_write_range_step(void *st, void *handle) {
    (void)st;
    struct ramfs_step *h = handle;
    if (!h) return FS_STEP_FAILED;
    int ok = h->ok;
    kfree(h);
    return ok ? FS_STEP_DONE : FS_STEP_FAILED;
}

static void *ramfs_read_range_begin(void *st, const char *path, uint64_t offset,
                                    void *buf, uint32_t len) {
    struct ramfs_step *h = kmalloc(sizeof *h);
    if (!h) return 0;
    h->total = ramfs_read_range(st, path, offset, buf, len);
    h->ok = 1;   // a short read at EOF is a success, same as fs_read_range()
    return h;
}

static int ramfs_read_range_step(void *st, void *handle, uint32_t *out_total) {
    (void)st;
    struct ramfs_step *h = handle;
    if (!h) return FS_STEP_FAILED;
    if (out_total) *out_total = h->total;
    kfree(h);
    return FS_STEP_DONE;
}

static int ramfs_rename(void *st, const char *oldpath, const char *newpath) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted) return 0;
    int idx = find(sbi, oldpath);
    if (idx <= 0) return 0;                   // nothing there, or the root
    if (find(sbi, newpath) >= 0) return 0;         // destination taken

    int parent; const char *leaf; int len;
    if (!resolve_new(sbi, newpath, &parent, &leaf, &len)) return 0;

    // A directory may not be moved inside itself -- that detaches the
    // subtree from the root and makes the tree a forest, which nothing
    // below would ever notice.
    for (int p = parent; p >= 0; p = sbi->nodes[p]->parent)
        if (p == idx) return 0;

    // The new name first: out of budget leaves the node as it was.
    char *nm = name_alloc(sbi, leaf, len);
    if (!nm) return 0;
    struct rnode *n = sbi->nodes[idx];
    name_free(sbi, n->name);
    n->name = nm;
    n->parent = (int32_t)parent;
    stamp(n);
    return 1;
}

// Atomic by construction: the whole tree is memory, and the mount lock
// is held across both steps, so nothing can observe the gap.
static int ramfs_rename_replace(void *st, const char *oldpath, const char *newpath) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted) return 0;
    int src = find(sbi, oldpath), dst = find(sbi, newpath);
    if (src <= 0 || dst <= 0) return 0;
    if (src == dst) return 1;
    if (sbi->nodes[src]->is_dir || sbi->nodes[dst]->is_dir) return 0;
    if (!ramfs_del(st, newpath)) return 0;
    return ramfs_rename(st, oldpath, newpath);
}

static int ramfs_truncate(void *st, const char *path, uint64_t size) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted) return 0;
    int idx = find(sbi, path);
    if (idx < 0 || sbi->nodes[idx]->is_dir) return 0;
    struct rnode *n = sbi->nodes[idx];
    if (size == n->size) return 1;
    if (size > RAMFS_MAX_BYTES) return 0;

    if (size < n->size) {
        // Free every chunk entirely past the new end. The chunk holding
        // the new end keeps its allocation and has its tail zeroed, so
        // a later grow reads zeroes rather than the old contents.
        uint32_t keep = (uint32_t)((size + RAMFS_CHUNK - 1) / RAMFS_CHUNK);
        for (uint32_t i = keep; i < n->chunk_cap; i++) {
            if (n->chunks[i]) {
                chunk_free(n->chunks[i]);
                n->chunks[i] = 0;
                budget_give(sbi, RAMFS_CHUNK);
            }
        }
        uint32_t tail = (uint32_t)(size % RAMFS_CHUNK);
        if (tail && keep > 0 && keep - 1 < n->chunk_cap && n->chunks[keep - 1])
            k_memset(n->chunks[keep - 1] + tail, 0, RAMFS_CHUNK - tail);
    }
    // Growing allocates NOTHING: the new range is holes, which read as
    // zeroes (fs.h: "growing a file to a gigabyte is a metadata-only
    // operation").
    n->size = size;
    stamp(n);
    return 1;
}

static int ramfs_is_dir(void *st, const char *path) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted) return 0;
    int idx = find(sbi, path);
    return idx >= 0 && sbi->nodes[idx]->is_dir;
}

static int ramfs_exists(void *st, const char *path) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted) return 0;
    return find(sbi, path) >= 0;
}

static void ramfs_list(void *st, const char *dir_path, fs_list_cb cb, void *ctx) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted || !cb) return;
    int dir = find(sbi, dir_path);
    if (dir < 0 || !sbi->nodes[dir]->is_dir) return;
    // EVERY child, with no cap of its own: SYS_LISTDIR_AT pages by
    // re-walking and skipping in the callback, so a backend that stops
    // early makes the entries past it unreachable at any offset.
    for (int i = 0; i < sbi->cap; i++) {
        struct rnode *n = sbi->nodes[i];
        if (!n || n->parent != dir) continue;
        cb(ctx, n->name, (uint32_t)n->size, n->is_dir);
    }
}

static int ramfs_stat(void *st, const char *path, struct fs_stat_info *out) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted || !out) return 0;
    int idx = find(sbi, path);
    if (idx < 0) return 0;
    // The node index IS the inode number: stable for the life of the
    // node, unique, and never reused while the node exists. It is
    // synthetic in the sense FS_CAP_INODES means (nothing on a disk
    // carries it), which is why that bit stays clear.
    out->ino = (uint64_t)idx;
    out->created = sbi->nodes[idx]->created;
    out->modified = sbi->nodes[idx]->modified;
    out->modified_ns = sbi->nodes[idx]->modified_ns;
    out->mode = sbi->nodes[idx]->mode;
    out->uid = sbi->nodes[idx]->uid;
    out->gid = sbi->nodes[idx]->gid;
    out->nlink = 1;
    out->is_dir = sbi->nodes[idx]->is_dir ? 1 : 0;
    out->size = sbi->nodes[idx]->is_dir ? 0 : sbi->nodes[idx]->size;
    return 1;
}

// Kept in the node, like everything else here: gone at unmount.
static int ramfs_chmod(void *st, const char *path, uint16_t mode) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted) return -ENOENT;
    int idx = find(sbi, path);
    if (idx < 0) return -ENOENT;
    sbi->nodes[idx]->mode = (uint16_t)(mode & 07777);
    return 0;
}

static int ramfs_chown(void *st, const char *path, uint32_t uid, uint32_t gid) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted) return -ENOENT;
    int idx = find(sbi, path);
    if (idx < 0) return -ENOENT;
    if (uid != FS_OWNER_KEEP) sbi->nodes[idx]->uid = uid;
    if (gid != FS_OWNER_KEEP) sbi->nodes[idx]->gid = gid;
    return 0;
}

// A node keeps `modified` like any other field, so it can be told one.
static int ramfs_set_mtime(void *st, const char *path, uint64_t epoch, uint32_t nsec) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted) return -ENOENT;
    int idx = find(sbi, path);
    if (idx < 0) return -ENOENT;
    if (epoch == FS_MTIME_NOW) {
        stamp(sbi->nodes[idx]);
    } else {
        sbi->nodes[idx]->modified = epoch;
        sbi->nodes[idx]->modified_ns = nsec < 1000000000u ? nsec : 0;
    }
    return 0;
}

static int ramfs_disk_usage(void *st, uint64_t *out_used, uint64_t *out_total) {
    struct ramfs_state *sbi = st;
    if (!sbi->mounted) return 0;
    if (out_used) *out_used = sbi->used;
    if (out_total) *out_total = sbi->budget;
    return 1;
}

static int ramfs_check(void *st, int repair, struct fs_check_result *out, struct fs_check_live *live) {
    struct ramfs_state *sbi = st;
    (void)repair;
    (void)live;    // a walk of RAM: over before anyone could draw a bar
    if (!sbi->mounted || !out) return 0;
    k_memset(out, 0, sizeof *out);
    // A filesystem with no on-disk representation cannot be corrupt in
    // the sense fsck means: there is no bitmap to disagree with a
    // pointer, and a leaked chunk would be a kernel heap bug rather
    // than a filesystem one. What IS worth reporting is the shape of
    // what is here, so `fsck` says something true instead of nothing.
    for (int i = 0; i < sbi->cap; i++) {
        if (!sbi->nodes[i]) continue;
        out->records_used++;
        for (uint32_t c = 0; c < sbi->nodes[i]->chunk_cap; c++)
            if (sbi->nodes[i]->chunks[c]) out->blocks_referenced++;
    }
    return 1;
}

// ---- per-mount state ------------------------------------------------

static void *ramfs_state_alloc(void) {
    struct ramfs_state *st = kzalloc(sizeof *st);
    if (!st) return NULL;
    if (!nodes_grow(st)) { kfree(st); return NULL; }   // the root's slot, now
    return st;
}

static void ramfs_state_free(void *st) {
    struct ramfs_state *sbi = st;
    if (!sbi) return;
    drop_everything(sbi);                 // every node, and the chunks under it
    kfree(sbi->nodes);
    kfree(sbi);
}

const struct fs_ops ramfs_ops = {
    .name = "ramfs",
    .attrs_local = 1,   // modes and owners change only through fs_* (kernel/dirattr.h)
    // No FS_CAP_INODES: the ino is the node index, not something a
    // format carries. No FS_CAP_HARDLINKS, and .link stays NULL to
    // match -- one fact stated twice, which vfs.c's caps_are_honest()
    // checks both ways.
    .caps = FS_CAP_REPLACE | FS_CAP_MODE | FS_CAP_OWNER,
    // 0, and it is the first honest 0 this field has ever had: ramfs
    // does not go through the block layer at all, so try_partitions()
    // must never offer it a partition. See fs_ops.h.
    .volume_relative = 0,
    // MORE THAN ONCE: nodes[] is per mount now, so a second ramfs is
    // simply a second tree. Each one takes its own budget at mount --
    // half of what was free THEN -- so two of them can between them
    // promise more than the machine has; the allocator refusing is what
    // stops that, not the budget.
    .max_mounts = FS_MOUNTS_ANY,
    .mpsafe = 1,   // read_range, write_range and size: memory and the allocators' own locks
    .lockless_write_ok = ramfs_lockless_write_ok,
    .state_alloc = ramfs_state_alloc,
    .state_free = ramfs_state_free,
    .probe = ramfs_probe,
    .wipe = ramfs_wipe,
    .format = ramfs_format,
    .init = ramfs_init,
    .touch = ramfs_touch,
    .create_excl = ramfs_create_excl,
    .write = ramfs_write,
    .mkdir = ramfs_mkdir,
    .del = ramfs_del,
    .size = ramfs_size,
    .read_range = ramfs_read_range,
    .write_range = ramfs_write_range,
    .write_range_begin = ramfs_write_range_begin,
    .write_range_step = ramfs_write_range_step,
    .read_range_begin = ramfs_read_range_begin,
    .read_range_step = ramfs_read_range_step,
    .rename = ramfs_rename,
    .set_mtime = ramfs_set_mtime,
    .chmod = ramfs_chmod,
    .chown = ramfs_chown,
    .truncate = ramfs_truncate,
    .is_dir = ramfs_is_dir,
    .exists = ramfs_exists,
    .list = ramfs_list,
    .stat = ramfs_stat,
    .disk_usage = ramfs_disk_usage,
    .check = ramfs_check,
    .link = 0,
    .rename_replace = ramfs_rename_replace,
};

// ---- test seam ------------------------------------------------------
//
// The KTESTs run in a LIVE kernel with a real root mounted, so they
// cannot simply mount ramfs and swap the active backend out from under
// the rest of the suite. They drive these directly instead, which is
// the same shape partition_test.c uses for the block device.
// THE TEST SEAM OWNS A STATE, because a KTEST drives this backend
// directly and fs_ops.h's contract is that no state is current between
// calls. One at a time, which is all a KTEST needs; mount_test.c is
// where two ramfs mounts at once are asserted.
static void *g_test_state;

int ramfs_test_mount(uint64_t budget_bytes) {
    ramfs_test_unmount();
    g_test_state = ramfs_state_alloc();
    if (!g_test_state) return 0;
    // Straight through init() now that a mount carries its own size --
    // this used to poke the budget afterwards, which meant the test seam
    // exercised a path no real mount took.
    if (ramfs_init(g_test_state, NULL, budget_bytes) < 0) { ramfs_test_unmount(); return 0; }
    return 1;
}

void ramfs_test_unmount(void) {
    if (!g_test_state) return;
    ramfs_state_free(g_test_state);
    g_test_state = 0;
}

uint64_t ramfs_test_used(void) { return ((struct ramfs_state *)g_test_state)->used; }
void *ramfs_test_state(void) { return g_test_state; }
