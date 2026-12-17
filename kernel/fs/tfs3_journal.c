// TFS3's journal: the fixed-size multi-block transaction, the DEFERRED
// transaction storage.sync=batched uses, and staging an inode through
// it. Split out of tfs3.c; tfs3_internal.h has the map.

#include "tfs3_internal.h"
#include "ktime.h"
#include "caltime.h"
#include "string.h"
#include "storage_config.h" // storage.sync -- whether the barriers are real
#include "klog.h"
#include "kfmt.h"   // klog_printf -- the refused replay target
#include "heap.h"   // a handle's undo copies
#include "mount.h"  // the commit's lock gap and its wait
#include "scheduler.h"
#include "clocksource.h" // the commit wait's bound
#include "barrier.h"  // cpu_relax(), the commit wait's fallback
#include "kthread.h"
#include "tfs3.h"     // tfs3_ops -- which mounts the commit thread serves
#include "timer.h"  // coarse_ticks() -- when a stopped handle's work was staged

// ---- journal: one fixed-size multi-block transaction ---------------------
//
// What goes THROUGH the journal: dirent blocks, inode-table blocks and
// a pointer table the file already has (t3_txn_stage_table()) -- the
// structures whose torn write is namespace or file corruption -- and,
// for a resize only, the bitmaps, descriptors and superblock it moves
// (t3_txn_stage_alloc()). What does NOT, in ordinary operation: bitmap
// and GDT blocks (leak-safe ordering above; a torn bitmap costs a leak
// fsck reclaims), data blocks and a FRESH table (unreachable until the
// inode that points at them commits, behind barrier 0). Bitmaps under the
// leak rule keep an operation's transaction small with the same crash
// guarantees TFS2 gives; docs/design/tfs3-spec.md's journal section records it.
//
// Commit discipline = persist_record()'s, generalized (see TFS2 for
// the two-barrier reasoning): stage images + committed header, FLUSH,
// write targets, FLUSH, clear header (no barrier -- a stale committed
// header just replays idempotently).

// ---- HANDLES on one RUNNING transaction (docs/design/fslock-design.md, 5b) ---
//
// jbd2's shape: each mount has ONE running transaction, and an op stages
// into it through a handle. t3_txn_begin() opens the handle -- joining
// whatever earlier ops left staged under `batched` when its credits fit,
// committing that first when they do not. t3_txn_commit() commits the
// whole running transaction, this handle's work and everything before
// it; t3_txn_stop() leaves it all staged for a later commit; and
// t3_txn_reset() unwinds THIS HANDLE ALONE.
//
// One op runs inside tfs3 at a time (the mount lock), so a handle's own
// slots are always the tail, [txn_hbase, txn_count). A block it patched
// that an EARLIER op had staged is put back from the copy t3_txn_stage()
// took before the first change -- the per-handle undo. Outside a handle
// txn_hbase == txn_count, so "is anything older staged" is txn_hbase > 0.
//
// Under `batched` a write, a create and a delete stop rather than commit;
// many of them then share one commit, which is what removes the barriers
// that are 56-69% of block time on real hardware. What a stopped handle
// leaves staged is only METADATA whose data is already on the disk: a
// write has written its blocks and bitmaps, a create its child's dirent
// block, and a delete has freed nothing yet -- its frees wait on the
// transaction's list (struct t3_pfree) for the commit. A crash loses those ops whole and leaks what they allocated --
// a leak `fsck` reclaims, never a journal that cannot be replayed. A
// staged block is what every read of it sees (t3_vol_read_sectors()),
// so a name resolves and a size reads back before the commit.

// The transaction is over, committed or not: forget every inode it
// staged, since a read while it was open may have cached a copy the
// commit has just changed (tfs3_internal.h, the inode cache).
static void txn_forget_staged(struct t3_state *sbi) {
    if (sbi->txn_nino > T3_TXN_INO) t3_icache_drop(sbi);
    else for (int i = 0; i < sbi->txn_nino; i++) t3_icache_forget(sbi, sbi->txn_ino[i]);
    sbi->txn_nino = 0;
}

// Only [0, txn_hbase) can hold an undo copy, and every caller closes
// before it moves txn_hbase.
static void handle_close(struct t3_state *sbi) {
    for (int i = 0; i < sbi->txn_hbase; i++)
        if (sbi->txn_undo[i]) { kfree(sbi->txn_undo[i]); sbi->txn_undo[i] = 0; }
    sbi->txn_hopen = 0;
    sbi->txn_hnoundo = 0;
    sbi->txn_htables = 0;
    sbi->txn_hbase = sbi->txn_count;
    sbi->txn_hnino = sbi->txn_nino;
}

// Take this handle's work back out of the running transaction, leaving
// what earlier ops staged exactly as they left it.
static void handle_abort(struct t3_state *sbi) {
    if (!sbi->txn_hopen) return;
    int touched = sbi->txn_count > sbi->txn_hbase;
    for (int i = 0; i < sbi->txn_hbase; i++) {
        if (!sbi->txn_undo[i]) continue;
        k_memcpy(sbi->txn_img[i], sbi->txn_undo[i], T3_BLOCK);
        touched = 1;
    }
    // What a read cached from this handle's images is now wrong.
    if (sbi->txn_nino > T3_TXN_INO) t3_icache_drop(sbi);
    else for (int i = sbi->txn_hnino; i < sbi->txn_nino; i++) t3_icache_forget(sbi, sbi->txn_ino[i]);
    sbi->txn_nino = sbi->txn_hnino;
    if (touched) {
        sbi->ino_gen++;
        t3_ncache_flush(sbi);   // a lookup in the op may have seen its staged name
        t3_dh_drop_all(sbi);    // ...and an index, a dirent it staged
        t3_rcache_drop(sbi);    // ...and a read, a pointer table it staged
    }
    sbi->txn_count = sbi->txn_hbase;
    sbi->txn_credits = sbi->txn_hcredits_prev;
    handle_close(sbi);
}

void t3_txn_reset(struct t3_state *sbi) {
    handle_abort(sbi);
}

// Everything staged goes, deferred or not -- only for a mount whose
// state is about to be freed, where nothing is left to commit it into.
void t3_txn_discard(struct t3_state *sbi) {
    handle_abort(sbi);
    sbi->txn_count = 0;
    sbi->txn_credits = 0;
    sbi->txn_deferred = 0;
    t3_pf_drop(sbi, &sbi->pf);    // those deletes never happened
    t3_pf_drop(sbi, &sbi->cpf);
    t3_pf_drop(sbi, &sbi->dpf);   // these did, and leak to fsck
    t3_pf_drop(sbi, &sbi->dbusy);
    txn_forget_staged(sbi);
    handle_close(sbi);
}

// Commit whatever earlier ops left staged on this mount. Safe to call
// with nothing staged; never from inside a handle. Returns 0 only if the
// commit failed: ABORTED keeps the staged work for the next try, and one
// that could not be applied leaves nothing staged and the volume
// read-only (t3_txn_commit()).
static int commit_wait(struct t3_state *sbi);

int t3_txn_flush_deferred(struct t3_state *sbi) {
    // FIRST, even with nothing staged: a commit that aborted in its gap
    // puts its work back only when someone finishes it.
    if (!commit_wait(sbi)) return 0;
    if (!sbi->txn_deferred) return 1;
    int r = t3_txn_commit_staged(sbi);
    if (r < 0) klog_write(KLOG_ERR "tfs3: the volume went away during an op's commit\n");
    return r > 0;
}

// Open a handle that will stage at most `credits` DISTINCT blocks of its
// own, jbd2's reservation discipline in miniature: an operation that
// cannot fit says so before it has changed anything, instead of
// discovering it halfway through when t3_txn_stage() returns 0. Returns
// 0 if this volume's journal is too small -- which is the whole reason it
// exists, since a v1 image (four slots) genuinely cannot express a
// directory move -- or if the older work that had to commit first could
// not. Callers turn that into a refusal, not a corrupt half-operation.
//
// A handle an op left open is unwound here, which is what a begin has
// always done to an unfinished transaction (it zeroed the count).
int t3_txn_begin(struct t3_state *sbi, int credits) {
    handle_abort(sbi);
    if (credits <= 0 || credits > (int)sbi->jslots) return 0;
    // A LOOP: the older work may commit in a lock gap, and other ops stage
    // into the running transaction meanwhile.
    while (sbi->txn_deferred && sbi->txn_count + credits > (int)sbi->jslots)
        if (!t3_txn_flush_deferred(sbi)) return 0;
    if (!sbi->txn_deferred) {
        sbi->txn_count = 0;
        sbi->txn_credits = 0;
        sbi->txn_nino = 0;
    }
    sbi->txn_hcredits_prev = sbi->txn_credits;
    sbi->txn_hbase = sbi->txn_count;
    sbi->txn_hnino = sbi->txn_nino;
    sbi->txn_credits = sbi->txn_count + credits;
    sbi->txn_hopen = 1;
    return 1;
}

// End the handle and leave its work staged in the running transaction,
// to land with the next commit (`batched`). Always 1.
int t3_txn_stop(struct t3_state *sbi) {
    if (sbi->txn_count > 0) {
        // FROM THE FIRST STOP, not the last: a writer appending to one file
        // re-stages the same block forever, and a quiet timer it keeps
        // resetting would never commit (jbd2 times from the start too).
        if (!sbi->txn_deferred) sbi->txn_staged_tick = coarse_ticks();
        sbi->txn_deferred = 1;
    }
    handle_close(sbi);
    return 1;
}

// Stage `blk`'s new image into the transaction. Returns a writable
// pointer to the staged 4 KiB image (pre-loaded from disk so callers
// patch in place), or 0 when full/read-failed. Staging the same block
// twice returns the same image.
static uint8_t *stage(struct t3_state *sbi, uint32_t blk, int load);
static int txn_barrier(struct t3_state *sbi);

uint8_t *t3_txn_stage(struct t3_state *sbi, uint32_t blk) { return stage(sbi, blk, 1); }

static uint8_t *stage(struct t3_state *sbi, uint32_t blk, int load) {
    for (int i = 0; i < sbi->txn_count; i++) {
        if (sbi->txn_target[i] != blk) continue;
        // An earlier op's block: keep its image before this handle's
        // first change, so a failure can put it back (handle_abort()).
        if (sbi->txn_hopen && !sbi->txn_hnoundo && i < sbi->txn_hbase && !sbi->txn_undo[i]) {
            uint8_t *copy = kmalloc(T3_BLOCK);
            if (!copy) return 0;
            k_memcpy(copy, sbi->txn_img[i], T3_BLOCK);
            sbi->txn_undo[i] = copy;
        }
        return sbi->txn_img[i];
    }
    // Past the reservation is a bug in the CALLER's credit count, not
    // a runtime condition -- but refusing here keeps it a failed
    // operation rather than a torn one.
    if (sbi->txn_count >= sbi->txn_credits || sbi->txn_count >= (int)sbi->jslots) return 0;
    if (load && !t3_read_block(sbi, blk, sbi->txn_img[sbi->txn_count])) return 0;
    sbi->txn_target[sbi->txn_count] = blk;
    return sbi->txn_img[sbi->txn_count++];
}

int t3_txn_barrier(struct t3_state *sbi) { return txn_barrier(sbi); }

// Is `blk` in the running transaction, or in a commit still in flight?
// Then a write in place would be undone by that commit's stale image.
int t3_txn_has(struct t3_state *sbi, uint32_t blk) {
    for (int i = 0; i < sbi->txn_count; i++) if (sbi->txn_target[i] == blk) return 1;
    if (__atomic_load_n(&sbi->committing, __ATOMIC_ACQUIRE))
        for (int i = 0; i < sbi->ccount; i++) if (sbi->ctarget[i] == blk) return 1;
    return 0;
}

// A POINTER TABLE THE FILE ALREADY HAD, journaled rather than written in
// place (ext3/4 journal theirs): it is reachable now, and on the media
// ahead of the bitmap bits for the blocks it newly names, a crash would
// leave it naming free blocks. Staged, it lands only with a commit, which
// writes and fences the bitmaps first.
//
// The op's handle is opened here when it has none -- WITHOUT committing
// to make room, since the op is mid-walk with nothing it may drop the
// lock for -- and one credit is always left for the inode the op stages
// last (t3_txn_begin_or_join()). 0 when it does not fit: the caller then
// orders the write itself (table_write()).
int t3_txn_stage_table(struct t3_state *sbi, uint32_t blk, const uint8_t *buf) {
    if (!sbi->txn_hopen) {
        int room = (int)sbi->jslots - (sbi->txn_deferred ? sbi->txn_count : 0);
        int credits = room < T3_TABLE_CREDITS ? room : T3_TABLE_CREDITS;
        if (credits < 2) return 0;
        if (!t3_txn_begin(sbi, credits)) return 0;   // fits as it stands: begin commits nothing
        sbi->txn_htables = 1;
    } else if (!sbi->txn_htables) {
        return 0;   // another kind of handle is open: not ours to stage into
    }
    int have = 0;
    for (int i = 0; i < sbi->txn_count && !have; i++) have = sbi->txn_target[i] == blk;
    if (!have && sbi->txn_count + 1 >= sbi->txn_credits) return 0;   // the inode's credit
    uint8_t *img = stage(sbi, blk, 0);
    if (!img) return 0;
    k_memcpy(img, buf, T3_BLOCK);
    // THE READ SIDE CACHES TABLES TOO, and only a device write drops it
    // (t3_vol_write_sectors()): a staged table is the newer truth.
    t3_rcache_drop(sbi);
    return 1;
}

// Open a handle for an op's last stages -- or keep the one its pointer
// tables opened (t3_txn_stage_table()), which held a credit back for this.
int t3_txn_begin_or_join(struct t3_state *sbi, int credits) {
    if (sbi->txn_hopen && sbi->txn_htables) return credits == 1;   // the one held back
    return t3_txn_begin(sbi, credits);
}

// The header's slot table has to move for v2: four v1 entries end at
// byte 44, which is exactly where v1 put the header checksum, so 32 of
// them would overwrite it. v2 starts the table at 16 and puts the
// checksum in the sector's last four bytes -- room for 60 slots before
// the two would meet again. The version decides which shape is
// written and read; nothing guesses.
#define T3_JH_V1_SLOTS_OFF  12u
#define T3_JH_V1_CKSUM_OFF  44u
#define T3_JH_V2_SLOTS_OFF  16u
#define T3_JH_V2_CKSUM_OFF  508u   // ON-DISK: never derive it from a sector size

uint32_t t3_jh_slots_off(uint32_t version) {
    return version >= 2 ? T3_JH_V2_SLOTS_OFF : T3_JH_V1_SLOTS_OFF;
}
uint32_t t3_jh_cksum_off(uint32_t version) {
    return version >= 2 ? T3_JH_V2_CKSUM_OFF : T3_JH_V1_CKSUM_OFF;
}

// WHAT ONE COMMIT WRITES: the running transaction's own arrays for a
// commit under the lock, or the committing copy for one in a lock gap
// (t3_txn_commit_staged()), which other ops must not be able to change.
struct t3_cset {
    int count;
    const uint32_t *target;
    uint8_t (*img)[T3_BLOCK];
    uint32_t seq;
};

// A device write a lock gap may make: the device and the atomic write
// count, never the per-mount caches t3_vol_write_sectors() also drops --
// the commit drops the read cache itself, under the lock, before it.
static int jwrite(struct t3_state *sbi, uint64_t lba, int count, const void *buf) {
    if (sbi->readonly) return 0;   // t3_vol_write_sectors()'s gate
    if (lba + (uint64_t)count > sbi->vol.sector_count) return 0;
    int ok = blkdev_write_partial(sbi->vol.dev, sbi->vol.base_lba + lba, count, buf);
    t3_note_write(sbi);
    return ok;
}

static int write_journal_header(struct t3_state *sbi, int commit, const struct t3_cset *c) {
    uint8_t sec[T3_SECTOR];
    uint32_t slots = t3_jh_slots_off(sbi->sb.version), ck = t3_jh_cksum_off(sbi->sb.version);
    int n = commit ? c->count : 0;
    k_memset(sec, 0, sizeof(sec));
    sec[0] = 'J'; sec[1] = 'R'; sec[2] = 'N'; sec[3] = '3';
    sec[4] = (uint8_t)commit;
    sec[5] = (uint8_t)n;
    wr32(sec + 8, c->seq);
    for (int i = 0; i < n; i++) {
        wr32(sec + slots + (uint32_t)i * 8, c->target[i]);
        wr32(sec + slots + (uint32_t)i * 8 + 4, k_fnv1a(c->img[i], T3_BLOCK));
    }
    wr32(sec + ck, k_fnv1a(sec, ck));
    return jwrite(sbi, T3_JH_BLOCK * T3_SPB, 1, sec);
}

// A journal barrier, or a no-op under `storage.sync = lazy`.
//
// EVERY barrier of t3_txn_commit()'s goes through here, because none is
// the optional one: barrier 0 orders the bitmaps against the journal,
// barrier 1 orders the journal against the targets so a crash
// mid-target-write can be replayed, and barrier 2 orders the
// targets against clearing the commit flag so a crash cannot leave the
// journal saying "nothing to do" over work that never landed. Turning
// them off trades crash recoverability for throughput, which is ext4's
// `nobarrier` exactly -- see storage_config.c for what it costs and why
// the default is the other one.
//
// It still returns 1 when skipped. A caller must not read "no barrier
// was issued" as "the barrier failed": failure ABANDONS the
// transaction, and doing that on every write would be a filesystem that
// refuses to write at all.
static int txn_barrier(struct t3_state *sbi) {
    if (!storage_sync_strict()) return 1;
    uint32_t covered = __atomic_load_n(&sbi->dev_writes, __ATOMIC_ACQUIRE);
    uint32_t cleared = __atomic_load_n(&sbi->jclear_gen, __ATOMIC_ACQUIRE);
    if (!blkdev_flush(sbi->vol.dev)) {
        // ANY FAILED BARRIER STOPS THE VOLUME (the caller, under the lock:
        // stop_if_lost()). A drive may drop its volatile cache when a flush
        // fails, so data written before it may be gone; a retry whose flush
        // succeeds would commit pointers to it. jbd2 aborts likewise.
        __atomic_store_n(&sbi->lost, 1, __ATOMIC_RELEASE);
        return 0;
    }
    __atomic_store_n(&sbi->fenced_writes, covered, __ATOMIC_RELEASE);   // a gap writes it too
    __atomic_store_n(&sbi->jclear_fenced, cleared, __ATOMIC_RELEASE);
    return 1;
}

static int jlast_quiet(struct t3_state *sbi) {
    // A LOST CLEAR IS NOT AN ORDERING RISK: the committed header is on the
    // media, so `lazy` keeps the blocks too. Only the flush is skipped.
    if (__atomic_load_n(&sbi->jclear_lost, __ATOMIC_ACQUIRE)) return 0;
    if (!storage_sync_strict()) return 1;   // `lazy` issues no barriers: nobarrier's trade
    return __atomic_load_n(&sbi->jclear_gen, __ATOMIC_ACQUIRE) ==
           __atomic_load_n(&sbi->jclear_fenced, __ATOMIC_ACQUIRE);
}

// t3_jlast_fence() for a whole run at once. NOT QUIET IS THE COMMON CASE
// here: a batched delete's release runs straight after the commit that
// cleared its header. 0: some block needs t3_jlast_fence() of its own.
int t3_jlast_fence_run(struct t3_state *sbi, uint32_t start, uint32_t len) {
    if (jlast_quiet(sbi)) return 1;
    int hit = 0;
    for (int i = 0; i < sbi->jlast_n && !hit; i++) hit = sbi->jlast[i] - start < len;
    if (!hit) return 1;
    if (__atomic_load_n(&sbi->jclear_lost, __ATOMIC_ACQUIRE)) return 0;
    return txn_barrier(sbi);
}

// Before `blk` is freed: if the last commit wrote it and its cleared header
// may still be in the device's cache, flush first -- else a crash replays
// the old image over whatever reuses the block (ext3's revoke records
// answer the same hazard). Rare: a commit that both staged and freed it.
int t3_jlast_fence(struct t3_state *sbi, uint32_t blk) {
    if (jlast_quiet(sbi)) return 1;
    int lost = (int)__atomic_load_n(&sbi->jclear_lost, __ATOMIC_ACQUIRE);
    // A cleared header that never wrote: no flush puts it there.
    for (int i = 0; i < sbi->jlast_n; i++)
        if (sbi->jlast[i] == blk) return lost ? 0 : txn_barrier(sbi);
    return 1;
}

// Under the lock, when a commit is done and before its frees are released.
static void jlast_set(struct t3_state *sbi, const uint32_t *target, int n) {
    k_memcpy(sbi->jlast, target, (uint32_t)n * sizeof sbi->jlast[0]);
    sbi->jlast_n = n;
}

// A COMMIT HAS THREE OUTCOMES, AND THE THIRD IS THE POINT.
//
// Past the commit point the journal is durable and WILL be replayed,
// so the blocks the operation allocated are live even though the
// operation failed -- freeing them hands a replayed inode pointers to
// space something else can take. Before the commit point it is the
// exact opposite: nothing landed, and not freeing them leaks. The two
// used to be one `return 0`, and every caller rolled back.
//
// jbd2 draws the same line, and answers it the same way
// (jbd2_journal_abort() plus errors=remount-ro): a filesystem that
// cannot apply its own commit stops writing, because the next mount's
// replay is the only thing that can still finish the job.
enum t3_commit {
    T3_COMMIT_ABORTED   = 0,   // nothing durable -- the caller must roll back
    T3_COMMIT_OK        = 1,
    T3_COMMIT_UNAPPLIED = 2,   // committed; replay owns these blocks now
};

// THE JOURNAL IMAGES IN AS FEW COMMANDS AS THE DEVICE TAKES. The
// journal's data blocks are contiguous on disk and txn_img is
// contiguous in memory, so a commit that wrote them one 4 KiB command at
// a time was paying per-command latency up to 32 times for one run.
static int write_journal_images(struct t3_state *sbi, const struct t3_cset *c) {
    uint32_t per = (uint32_t)blkdev_max_sectors_per_xfer(sbi->vol.dev) / T3_SPB;
    if (per == 0) per = 1;
    for (int i = 0; i < c->count; ) {
        uint32_t k = (uint32_t)(c->count - i);
        if (k > per) k = per;
        if (!jwrite(sbi, (sbi->jdata_block + (uint32_t)i) * T3_SPB, (int)(k * T3_SPB), c->img[i]))
            return 0;
        i += (int)k;
    }
    return 1;
}

// THE TARGETS ALL IN FLIGHT AT ONCE. They are scattered, independent,
// and fenced by the barriers either side, so their order among
// themselves never mattered -- which is exactly a batch
// (blkdev_submit_batch(); AHCI queues it with NCQ, others loop). In the
// mount rather than on the stack, for the frame budget.

// txn_io is shared by every commit, which is safe because one runs at a
// time per mount (t3_state.committing).
static int write_targets(struct t3_state *sbi, const struct t3_cset *c) {
    if (sbi->readonly) return 0;             // t3_vol_write_sectors()'s gate
    for (int i = 0; i < c->count; i++) {
        uint64_t lba = c->target[i] * T3_SPB;
        if (lba + T3_SPB > sbi->vol.sector_count) return 0;
        sbi->txn_io[i] = (struct blk_io){ .lba = sbi->vol.base_lba + lba, .count = T3_SPB,
                                       .write = 1, .buf = c->img[i] };
    }
    int ok = blkdev_submit_batch(sbi->vol.dev, sbi->txn_io, c->count);
    t3_note_write(sbi);
    return ok;
}

// A COMMITTED HEADER WAS SENT, AND THE COMMIT FAILED AFTER IT: the header
// may be on the media. Stopped work is kept and committed again, so its
// replay is harmless; an op's OWN work is about to be undone -- its blocks
// freed -- and replay would bring back an inode naming them. That is
// abandoned only once a cleared header is known to be there; else it
// stands, and the volume stops (UNAPPLIED), as jbd2 aborts its journal.
static enum t3_commit header_back(struct t3_state *sbi, const struct t3_cset *c, int own) {
    if (!own) return T3_COMMIT_ABORTED;
    if (write_journal_header(sbi, 0, c) && txn_barrier(sbi)) {
        __atomic_store_n(&sbi->jclear_lost, 0, __ATOMIC_RELEASE);   // nothing on the media replays
        return T3_COMMIT_ABORTED;
    }
    klog_write(KLOG_ERR "tfs3: a failed commit's header could not be taken back\n");
    return T3_COMMIT_UNAPPLIED;
}

// THE COMMIT'S DEVICE WORK, and nothing else: it touches only `c`, the
// device, the atomic write counts and txn_io, so it may run in a lock gap.
// `fence_alloc` asks for barrier 0 -- the caller read and cleared
// alloc_unfenced under the lock.
static enum t3_commit commit_io(struct t3_state *sbi, const struct t3_cset *c, int fence_alloc, int own) {
    // BARRIER 0, only when allocation state went out since the last one:
    // the bitmaps this transaction depends on must be on the media
    // before a header that replay will act on (t3_flush_alloc_state()).
    if (fence_alloc && !txn_barrier(sbi)) return T3_COMMIT_ABORTED;
    if (!write_journal_images(sbi, c)) return T3_COMMIT_ABORTED;
    if (!write_journal_header(sbi, 1, c)) return header_back(sbi, c, own);

    // BARRIER 1, and it is checked. The journal's whole guarantee is
    // that everything written before this point is on the platter, so
    // if the flush cannot say that, the targets below must NOT be
    // overwritten: a half-written target with no durable journal behind
    // it is unrecoverable, while abandoning the transaction here costs
    // nothing that was not already lost. blkdev_flush(sbi->vol.dev) returned void until
    // a write-back cache went in underneath (ata_cache.h) -- that is
    // where a deferred write's failure now surfaces.
    if (!txn_barrier(sbi)) {
        klog_write(KLOG_ERR "tfs3: journal barrier failed -- transaction abandoned, "
                   "targets untouched\n");
        return header_back(sbi, c, own);
    }
    __atomic_store_n(&sbi->jclear_lost, 0, __ATOMIC_RELEASE);   // the old commit replays no more

    int ok = write_targets(sbi, c);

    // BARRIER 2: the targets must be durable before the commit flag is
    // cleared below, or a crash after clearing it loses the record of
    // work that never reached the disk. A failure here takes the same
    // path a failed target write does -- leave the header committed and
    // let replay finish the job next boot.
    if (!txn_barrier(sbi)) ok = 0;
    if (ok) {
        uint32_t before = __atomic_load_n(&sbi->dev_writes, __ATOMIC_ACQUIRE);
        // No barrier -- see the discipline note above. Counted in every
        // mode, so a switch to `strict` still fences the last lazy commit.
        if (write_journal_header(sbi, 0, c)) {
            __atomic_add_fetch(&sbi->jclear_gen, 1, __ATOMIC_ACQ_REL);
        } else {
            // THE MEDIA STILL SAYS COMMITTED: a crash replays this, so
            // none of its targets may be freed and reused until a later
            // header lands over it (t3_jlast_fence()).
            __atomic_store_n(&sbi->jclear_lost, 1, __ATOMIC_RELEASE);
            klog_write(KLOG_ERR "tfs3: a commit's cleared header did not write -- "
                       "its blocks are kept until the next commit\n");
        }
        // ...nor does it unfence the volume: a pull that loses the cleared
        // header replays a committed one, idempotently. Only when it was
        // the one write since barrier 2 -- an overwrite in a lock gap is not.
        if (__atomic_load_n(&sbi->fenced_writes, __ATOMIC_ACQUIRE) == before &&
            __atomic_load_n(&sbi->dev_writes, __ATOMIC_ACQUIRE) == before + 1)
            __atomic_store_n(&sbi->fenced_writes, before + 1, __ATOMIC_RELEASE);
    } else {
        // Leave the header committed: replay finishes the job next
        // boot, same call t3_replay_journal() in TFS2 makes.
        // Either a target write or barrier 2 -- both mean the same
        // thing here, and only the journal can finish it now.
        klog_write(KLOG_ERR "tfs3: transaction could not be applied -- left committed for replay\n");
    }
    return ok ? T3_COMMIT_OK : T3_COMMIT_UNAPPLIED;
}

// The running transaction, committed under the lock.
static enum t3_commit txn_commit_raw(struct t3_state *sbi) {
    if (sbi->txn_count == 0) return T3_COMMIT_OK;
    t3_rcache_drop(sbi);   // the targets go straight to the device
    struct t3_cset c = { sbi->txn_count, sbi->txn_target, sbi->txn_img, ++sbi->jrn_seq };
    enum t3_commit r = commit_io(sbi, &c, sbi->alloc_unfenced, sbi->txn_hopen);
    // Past barrier 1 everything written before it is fenced -- and under
    // the lock nothing else wrote allocation state meanwhile.
    if (r != T3_COMMIT_ABORTED) sbi->alloc_unfenced = 0;
    if (r == T3_COMMIT_OK) jlast_set(sbi, c.target, c.count);
    return r;
}

// ---- ONE COMMIT IN FLIGHT, and the one in a lock gap (fslock 5c) -------
//
// A commit of STOPPED work -- what earlier ops left staged, no handle open
// -- runs its device work with the volume lock dropped: its images are
// copied to the committing set, the running transaction starts empty, and
// ops stage into it meanwhile; every read overlays the running images,
// then the committing ones (t3_vol_read_sectors()). The journal area is
// one, so ONE commit is in flight per mount, and any other waits for it
// (commit_wait()).
//
// `committing` is 1 in flight, 2 done but not yet FINISHED (the result
// folded back under the lock), 0 idle. The gap sets 2 BEFORE it gives
// its gap up, so an exclusion -- which drains gaps first -- only ever
// sees 0 or 2, and finishes the commit itself if it gets the lock first
// (an unmount that won the race then commits what was put back).
//
// WHO MAY OPEN THE GAP: the commit thread, which handles a mount gone
// when it returns; or an op holding an inode lock, which an exclusion --
// and so an unmount -- waits out (fs_exclusive_begin()). Anything else
// commits under the lock, as before.

static void cundo_free(struct t3_state *sbi) {
    for (int i = 0; i < sbi->chbase; i++)
        if (sbi->cundo[i]) { kfree(sbi->cundo[i]); sbi->cundo[i] = 0; }
    sbi->cown = 0;
}

// Under the lock, after a commit: a barrier that failed in it (or in a
// gap) takes the volume read-only, as a failure past the commit point does.
static void stop_if_lost(struct t3_state *sbi) {
    if (__atomic_load_n(&sbi->lost, __ATOMIC_ACQUIRE))
        t3_vol_go_readonly(sbi, "a flush failed, so writes before it may not be on the disk");
}

static void commit_finish(struct t3_state *sbi) {
    if (__atomic_load_n(&sbi->committing, __ATOMIC_ACQUIRE) != 2) return;
    stop_if_lost(sbi);
    enum t3_commit r = (enum t3_commit)sbi->commit_result;
    if (sbi->commit_out) { *sbi->commit_out = (int)r; sbi->commit_out = 0; }
    __atomic_store_n(&sbi->committing, 0, __ATOMIC_RELEASE);
    if (r == T3_COMMIT_OK) {
        cundo_free(sbi);
        jlast_set(sbi, sbi->ctarget, sbi->ccount);
        t3_pf_durable(sbi, &sbi->cpf);   // durable: what its deletes freed may be reused
        return;
    }
    t3_icache_drop(sbi);
    // Every return below that stops the volume drops the frees: replay (or
    // nothing) owns those deletes now, and their blocks can only leak.
    if (r == T3_COMMIT_UNAPPLIED) {
        cundo_free(sbi);
        t3_pf_drop(sbi, &sbi->cpf);
        t3_vol_go_readonly(sbi, "a committed transaction could not be applied");
        return;
    }
    // AN OP'S OWN commit that aborted unwinds that op, as t3_txn_commit()
    // does: its slots go and the earlier ops' blocks it patched come back
    // from its undo copies. Unless something after it re-staged a block it
    // touched -- built on work that never landed -- which only jbd2's
    // answer fits: the volume stops (fslock-design.md, 5c-2).
    int keep = sbi->ccount;
    if (sbi->cown) {
        for (int i = 0; i < sbi->ccount; i++) {
            if (i < sbi->chbase && !sbi->cundo[i]) continue;   // earlier ops' alone
            for (int j = 0; j < sbi->txn_count; j++) {
                if (sbi->txn_target[j] != sbi->ctarget[i]) continue;
                cundo_free(sbi);
                t3_pf_drop(sbi, &sbi->cpf);
                t3_vol_go_readonly(sbi, "a failed commit's block was re-staged before it unwound");
                return;
            }
        }
        for (int i = 0; i < sbi->chbase; i++)
            if (sbi->cundo[i]) k_memcpy(sbi->cimg[i], sbi->cundo[i], T3_BLOCK);
        keep = sbi->chbase;
        cundo_free(sbi);
        sbi->ino_gen++;
        t3_ncache_flush(sbi);   // a lookup in the gap may have seen its staged name
        t3_dh_drop_all(sbi);
    }
    // ABORTED: nothing landed, so the work goes back to be committed
    // again, as slots BEFORE any open handle's (its own stay the tail). A
    // block an earlier op re-staged in the gap already holds the newer
    // image -- it was read through the committing overlay. One an OPEN
    // handle re-staged has no undo copy to fall back on, so that and a
    // journal too full to take the rest stop the volume instead.
    sbi->alloc_unfenced = 1;
    int add[T3_JSLOTS_MAX], m = 0;
    for (int i = 0; i < keep; i++) {
        int at = -1;
        for (int j = 0; j < sbi->txn_count && at < 0; j++)
            if (sbi->txn_target[j] == sbi->ctarget[i]) at = j;
        if (at >= sbi->txn_hbase && sbi->txn_hopen) {
            t3_pf_drop(sbi, &sbi->cpf);
            t3_vol_go_readonly(sbi, "a failed commit's block was re-staged by an open operation");
            return;
        }
        if (at < 0) add[m++] = i;
    }
    if (sbi->txn_count + m > (int)sbi->jslots) {
        t3_pf_drop(sbi, &sbi->cpf);
        t3_vol_go_readonly(sbi, "a failed commit's work no longer fits the journal");
        return;
    }
    int base = sbi->txn_hopen ? sbi->txn_hbase : sbi->txn_count;
    for (int k = sbi->txn_count - 1; k >= base; k--) {
        sbi->txn_target[k + m] = sbi->txn_target[k];
        k_memcpy(sbi->txn_img[k + m], sbi->txn_img[k], T3_BLOCK);
    }
    for (int q = 0; q < m; q++) {
        sbi->txn_target[base + q] = sbi->ctarget[add[q]];
        k_memcpy(sbi->txn_img[base + q], sbi->cimg[add[q]], T3_BLOCK);
    }
    sbi->txn_count += m;
    if (sbi->txn_hopen) {
        sbi->txn_hbase += m;
        sbi->txn_credits += m;
        sbi->txn_hcredits_prev += m;
    } else {
        sbi->txn_hbase = sbi->txn_count;
    }
    if (m > 0) {
        // Re-armed, or every idle tick retries a device that just failed.
        if (!sbi->txn_deferred) sbi->txn_staged_tick = coarse_ticks();
        sbi->txn_deferred = 1;
    }
    // Its deletes are staged again, so their frees wait for the next
    // commit with them. Only an op's OWN slots were unwound, and an op's
    // handle queues no frees -- a delete queues after it has stopped.
    t3_pf_splice(&sbi->pf, &sbi->cpf);
}

// Wait until no commit is in flight on this mount, finishing one that is
// done. 1 when none is; 0 when this caller cannot drop its lock to wait
// (nested) -- then it must not commit. BOUNDED waits: the gap's wake is
// sent without the lock, so one can land between the test and the park.
//
// AN OPEN HANDLE WAITS HOLDING THE LOCK. The handle is the mount's one,
// and an op let in by a dropped lock unwound it at its t3_txn_begin() and
// staged its own -- which the waiter then committed as its own, leaving
// the other op to commit nothing and report success. The gap marks 2
// before it wants the lock back, so this cannot deadlock. Without a
// handle it drops the lock, parking an armed rollback log: an op
// allocates BEFORE its t3_txn_begin(), which can wait here.
//
// ONLY A CALLER HOLDING AN INODE LOCK DROPS IT: exclusion waits those
// out, so the mount cannot go in the wait. Anyone else (fsck, sync, the
// idle path) waits holding it -- an unmount in the gap freed the state
// their next line read.
static int i_hold_an_inode(struct t3_state *sbi);
static int commit_wait(struct t3_state *sbi) {
    for (;;) {
        int c = __atomic_load_n(&sbi->committing, __ATOMIC_ACQUIRE);
        if (c == 0) return 1;
        if (c == 2) { commit_finish(sbi); continue; }
        sbi->commit_waits++;
        uint64_t until = clocksource_now_ns() + 5000000ull;
        if (sbi->txn_hopen || !i_hold_an_inode(sbi)) {
            scheduler_wait_arm(&sbi->commit_chan);
            if (__atomic_load_n(&sbi->committing, __ATOMIC_ACQUIRE) != 1 ||
                !scheduler_block_kernel_until(&sbi->commit_chan, SCHED_WAIT_DISK, until)) {
                scheduler_wait_disarm();
                cpu_relax();
            }
            continue;
        }
        struct t3_alog saved;
        t3_alog_park(sbi, &saved);
        int w = mount_wait_until(sbi, &sbi->commit_chan, until);
        if (w >= 0) t3_alog_unpark(sbi, &saved);
        else t3_alog_free(&saved);   // the mount went: touch nothing of it
        if (w == 0) {
            klog_write(KLOG_ERR "tfs3: a commit is in flight and this caller cannot wait for it\n");
            return 0;
        }
        if (w < 0) {
            // Unreachable: an inode lock is held (above); say so loudly if not.
            klog_write(KLOG_ERR "tfs3: the volume went away during a commit wait\n");
            return 0;
        }
    }
}

static int i_hold_an_inode(struct t3_state *sbi) {
    int me = scheduler_current_pid();
    for (unsigned i = 0; i < sizeof sbi->holds / sizeof sbi->holds[0]; i++)
        if (sbi->holds[i].used && sbi->holds[i].pid == me) return 1;
    return 0;
}

static int g_commit_pid;   // the commit thread, once started

int t3_txn_commit_staged(struct t3_state *sbi) {
    if (!commit_wait(sbi)) return 0;
    if (!sbi->txn_deferred || sbi->txn_hopen) return 1;
    int may_gap = scheduler_current_pid() == g_commit_pid ? g_commit_pid != 0 : i_hold_an_inode(sbi);
    if (may_gap && !sbi->cimg) sbi->cimg = kmalloc(sbi->jslots * T3_BLOCK);
    if (!may_gap || !sbi->cimg) return t3_txn_commit(sbi);

    // Under the lock: the bitmaps out, the images copied, the running
    // transaction emptied for the ops that stage while this one writes.
    if (!t3_flush_alloc_state(sbi)) {
        sbi->txn_staged_tick = coarse_ticks();   // or the timer retries at once, every idle pass
        return 0;
    }
    int n = sbi->txn_count;
    k_memcpy(sbi->cimg, sbi->txn_img, (uint32_t)n * T3_BLOCK);
    k_memcpy(sbi->ctarget, sbi->txn_target, (uint32_t)n * sizeof sbi->ctarget[0]);
    sbi->ccount = n;
    t3_pf_splice(&sbi->cpf, &sbi->pf);   // the frees go with their transaction
    struct t3_cset c = { n, sbi->ctarget, sbi->cimg, ++sbi->jrn_seq };
    int fence = sbi->alloc_unfenced;
    sbi->alloc_unfenced = 0;   // a write in the gap sets it again, for the next commit
    t3_rcache_drop(sbi);
    txn_forget_staged(sbi);
    sbi->txn_count = 0;
    sbi->txn_credits = 0;
    sbi->txn_deferred = 0;
    handle_close(sbi);
    __atomic_store_n(&sbi->committing, 1, __ATOMIC_RELEASE);

    struct t3_alog saved;   // an op at its t3_txn_begin() may have one armed
    t3_alog_park(sbi, &saved);
    struct mount_io g;
    int gapped = mount_io_begin(sbi, &g);
    // KEPT HERE TOO: an op that finishes this commit while we wait for the
    // lock may start its own, which overwrites commit_result.
    int result = (int)commit_io(sbi, &c, fence, 0);
    sbi->commit_result = result;
    __atomic_store_n(&sbi->committing, 2, __ATOMIC_RELEASE);   // BEFORE the gap closes
    scheduler_wake(&sbi->commit_chan, 0);
    if (gapped && !mount_io_end(&g)) { t3_alog_free(&saved); return -1; }   // the mount went: touch nothing
    t3_alog_unpark(sbi, &saved);
    int ok = result == T3_COMMIT_OK;
    commit_finish(sbi);   // a no-op if an exclusion finished it first
    return ok;
}

// AN OP'S OWN COMMIT IN THE GAP (fslock 5c-2): strict writes and creates,
// a delete, a rename, a link, a truncate. The op's handle moves into the
// committing set with its undo copies, its rollback log is parked, and
// the device work runs with the lock dropped -- the op holds its inode
// locks, which an unmount waits out. An abort unwinds the op unless a
// later op built on it (commit_finish()). Ops let in by the gap DO stage
// -- the running transaction is empty -- and one that re-stages a block
// of this commit turns its abort into a read-only volume.
int t3_txn_commit_last(struct t3_state *sbi) {
    if (!commit_wait(sbi)) { handle_abort(sbi); return 0; }
    if (!sbi->txn_hopen || sbi->txn_count == 0 || !i_hold_an_inode(sbi) ||
        scheduler_current_pid() == g_commit_pid)
        return t3_txn_commit(sbi);
    if (!sbi->cimg) sbi->cimg = kmalloc(sbi->jslots * T3_BLOCK);
    if (!sbi->cimg) return t3_txn_commit(sbi);
    if (sbi->txn_deferred && !t3_flush_alloc_state(sbi)) return t3_txn_commit(sbi);

    int n = sbi->txn_count;
    k_memcpy(sbi->cimg, sbi->txn_img, (uint32_t)n * T3_BLOCK);
    k_memcpy(sbi->ctarget, sbi->txn_target, (uint32_t)n * sizeof sbi->ctarget[0]);
    sbi->ccount = n;
    t3_pf_splice(&sbi->cpf, &sbi->pf);
    sbi->cown = 1;
    sbi->chbase = sbi->txn_hbase;
    for (int i = 0; i < sbi->txn_hbase; i++) {
        sbi->cundo[i] = sbi->txn_undo[i];
        sbi->txn_undo[i] = 0;   // moved, so handle_close() frees none of them
    }
    int result = T3_COMMIT_ABORTED;
    sbi->commit_out = &result;
    struct t3_cset c = { n, sbi->ctarget, sbi->cimg, ++sbi->jrn_seq };
    int fence = sbi->alloc_unfenced;
    sbi->alloc_unfenced = 0;
    t3_rcache_drop(sbi);
    txn_forget_staged(sbi);
    sbi->txn_count = 0;
    sbi->txn_credits = 0;
    sbi->txn_deferred = 0;
    handle_close(sbi);
    __atomic_store_n(&sbi->committing, 1, __ATOMIC_RELEASE);

    struct t3_alog saved;
    t3_alog_park(sbi, &saved);
    struct mount_io g;
    int gapped = mount_io_begin(sbi, &g);
    sbi->commit_result = (int)commit_io(sbi, &c, fence, 1);
    __atomic_store_n(&sbi->committing, 2, __ATOMIC_RELEASE);   // BEFORE the gap closes
    scheduler_wake(&sbi->commit_chan, 0);
    if (gapped && !mount_io_end(&g)) { t3_alog_free(&saved); return 0; }   // unreachable: an inode lock is held
    t3_alog_unpark(sbi, &saved);
    commit_finish(sbi);   // a no-op if an op that met it first finished it
    if (result == T3_COMMIT_UNAPPLIED) t3_alog_cancel(sbi);
    return result == T3_COMMIT_OK;
}

// What every caller in this file actually wants: 1 on success, 0 on
// failure. The three-way answer is consumed HERE rather than at the
// sixteen call sites, which is what makes the rule impossible to
// forget. After an UNAPPLIED one a caller's own t3_alog_rollback() frees
// nothing, because there is nothing it may undo.
int t3_txn_commit(struct t3_state *sbi) {
    if (!commit_wait(sbi)) { handle_abort(sbi); return 0; }
    int was_deferred = sbi->txn_deferred;
    enum t3_commit r = T3_COMMIT_ABORTED;
    // Earlier ops' allocation state goes first, BEFORE the commit that
    // makes those blocks reachable -- a stopped write skips it, which is
    // the whole saving (do_write_inner()).
    if (!was_deferred || t3_flush_alloc_state(sbi)) {
        sbi->txn_deferred = 0;
        r = txn_commit_raw(sbi);
    }
    stop_if_lost(sbi);
    if (r == T3_COMMIT_ABORTED) {
        // Nothing landed. This handle's work comes off, so its caller can
        // roll back what it allocated; what earlier ops staged is KEPT
        // for the next commit -- dropping it lost other processes'
        // completed writes whenever an unrelated op failed its journal
        // write.
        handle_abort(sbi);
        sbi->txn_deferred = was_deferred && sbi->txn_count > 0;
        if (sbi->txn_deferred) sbi->txn_staged_tick = coarse_ticks();   // or the timer retries at once
        t3_icache_drop(sbi);   // staged and disk may now disagree
        return 0;
    }
    txn_forget_staged(sbi);
    sbi->txn_count = 0;
    sbi->txn_credits = 0;
    handle_close(sbi);
    if (r == T3_COMMIT_UNAPPLIED) {
        t3_icache_drop(sbi);
        t3_alog_cancel(sbi);
        t3_pf_drop(sbi, &sbi->pf);
        t3_vol_go_readonly(sbi, "a committed transaction could not be applied");
        return 0;
    }
    t3_pf_durable(sbi, &sbi->pf);   // durable: the frees its deletes queued
    return 1;
}

// ENOSPC WITH FREES PENDING (ext4_should_retry_alloc()'s shape): an
// allocation found nothing while deletes wait for their commit, so commit
// -- finishing one in flight, then the running transaction -- and say
// whether anything came free. Only for a caller with no handle open and
// nothing half-built: t3_alog_rollback(), which then has FS_OP run the op
// again from the top. The commit may open a lock gap, so nothing the op
// looked up is trusted across it.
int t3_pf_reclaim(struct t3_state *sbi, uint32_t nospace_before) {
    if (sbi->nospace_gen == nospace_before || !t3_pf_pending(sbi) || sbi->txn_hopen) return 0;
    uint64_t released = sbi->pf_released;
    if (!t3_txn_flush_deferred(sbi)) return 0;
    t3_pf_settle(sbi, 0);
    return sbi->pf_released != released;
}

// 1 if nothing is outstanding -- torn and discarded, or none to begin
// with -- and 2 when a transaction was REPLAYED, which the caller must
// treat as "any block may have changed, the superblock too" (tfs3_init()).
// 0 when a COMMITTED transaction is still on the
// disk unapplied, which the caller must not mount writable over: a
// write could reuse a block the journal names, and the replay is the
// only thing that can still finish it. `*wrote` says whether any target
// was written, which a 0 can follow: the superblock may be the new one.
// WHERE A TRANSACTION MAY WRITE: past the reserved area, the journal and
// the superblock -- dirents, inode and pointer tables, bitmaps and the
// descriptor table -- inside the volume; or the superblock itself, which a
// grow or shrink commits, only as a block that IS one. The checksums prove
// a transaction whole, not that a stick did not write it (a crafted
// header computes them as easily).
static int replay_target_ok(const struct t3_state *sbi, uint32_t target, const uint8_t *img) {
    if (target == T3_SB_BLOCK)
        return img[0] == 'T' && img[1] == 'F' && img[2] == 'S' && img[3] == '3' &&
               img[4] == sbi->sb.version && k_fnv1a(img, 44) == rd32(img + 44);
    return target >= sbi->gdt_block && target < sbi->sb.total_blocks;
}

int t3_replay_journal(struct t3_state *sbi, int *wrote) {
    uint8_t sec[T3_SECTOR];
    *wrote = 0;
    // A READ THAT FAILS IS NOT A TORN TRANSACTION: only a checksum says
    // that. Unknown state mounts read-only, as jbd2 refuses the mount.
    if (!t3_vol_read_sectors(sbi, T3_JH_BLOCK * T3_SPB, 1, sec)) {
        klog_write(KLOG_ERR "tfs3: the journal header could not be read\n");
        return 0;
    }
    if (!(sec[0] == 'J' && sec[1] == 'R' && sec[2] == 'N' && sec[3] == '3')) return 1;
    uint32_t slots = t3_jh_slots_off(sbi->sb.version), ck = t3_jh_cksum_off(sbi->sb.version);
    if (k_fnv1a(sec, ck) != rd32(sec + ck)) return 1; // torn header = no transaction
    sbi->jrn_seq = rd32(sec + 8);
    if (!sec[4]) return 1; // not committed
    uint32_t count = sec[5];
    if (count == 0 || count > sbi->jslots) count = 0;

    int all_ok = (count > 0);
    for (uint32_t i = 0; i < count && all_ok; i++) {
        if (!t3_read_block(sbi, sbi->jdata_block + i, sbi->txn_img[i])) {
            klog_write(KLOG_ERR "tfs3: a committed journal image could not be read -- "
                       "left for the next mount\n");
            return 0;
        } else if (k_fnv1a(sbi->txn_img[i], T3_BLOCK) != rd32(sec + slots + i * 8 + 4)) all_ok = 0;
    }
    // EVERY TARGET BEFORE ANY WRITE: one refused after others were written
    // left a half-applied transaction committed -- rewritten, and the
    // volume read-only, at every mount after.
    for (uint32_t i = 0; i < count && all_ok; i++) {
        if (!replay_target_ok(sbi, rd32(sec + slots + i * 8), sbi->txn_img[i])) {
            klog_printf(KLOG_ERR "tfs3: a journal transaction names block %u, which it may not "
                        "write -- discarded\n", rd32(sec + slots + i * 8));
            all_ok = 0;
        }
    }
    if (all_ok) {
        *wrote = 1;
        for (uint32_t i = 0; i < count && all_ok; i++) {
            if (!t3_write_block(sbi, rd32(sec + slots + i * 8), sbi->txn_img[i])) all_ok = 0;
        }
        if (all_ok && !blkdev_flush(sbi->vol.dev)) {
            // Same rule as t3_txn_commit()'s barrier 2: if the replayed
            // targets are not durable, do NOT clear the committed flag
            // below -- the next boot must replay them again.
            klog_write(KLOG_ERR "tfs3: journal replay barrier failed -- left committed "
                       "for next boot\n");
            return 0;
        }
        if (all_ok) {
            klog_write("tfs3: replayed a committed journal transaction (");
            klog_write_dec(count); klog_write(" blocks)\n");
        } else {
            klog_write(KLOG_ERR "tfs3: journal replay write failed -- left committed for next boot\n");
            return 0;
        }
    } else {
        klog_write("tfs3: discarded a torn journal transaction\n");
    }
    sbi->txn_count = 0;
    struct t3_cset none = { 0, sbi->txn_target, sbi->txn_img, sbi->jrn_seq };
    int cleared = write_journal_header(sbi, 0, &none);
    // A REPLAYED TRANSACTION'S CLEAR IS FLUSHED: its targets are free to
    // be freed and reused from here, and a crash with the clear still in
    // the device's cache would replay it over their next owners (the
    // runtime answer is t3_jlast_fence()). One that did not write leaves
    // it committed, so the volume is not written over it.
    if (all_ok && (!cleared || !blkdev_flush(sbi->vol.dev))) {
        klog_write(KLOG_ERR "tfs3: a replayed journal could not be cleared -- left for next boot\n");
        return 0;
    }
    return all_ok ? 2 : 1;
}

// ---- inode staging (through the transaction) ------------------------------

static void pack_inode_into(uint8_t *p, const struct t3_inode *node) {
    k_memset(p, 0, T3_INODE_SIZE);
    p[0] = node->type;
    wr16(p + 2, node->links);
    wr64(p + 4, node->size);
    wr64(p + 12, node->created);
    wr64(p + 20, node->modified);
    for (int i = 0; i < 15; i++) wr32(p + 28 + i * 4, node->ptrs[i]);
    wr16(p + 92, node->mode);   // see struct t3_inode -- inside the checksum
    wr32(p + 96, node->modified_ns);   // ...and so is this
    wr32(p + 100, node->uid);           // ...and the owner
    wr32(p + 104, node->gid);
    uint8_t chk[124];
    k_memcpy(chk, p, 88);
    k_memcpy(chk + 88, p + 92, 36);
    wr32(p + 88, k_fnv1a(chk, sizeof(chk)));
}

// Patch inode `ino`'s 128 bytes inside its (journal-staged) table
// block. `node == 0` zeroes the slot -- a dead inode fails its
// checksum by design, the bitmap is the allocation authority.
int t3_txn_stage_inode(struct t3_state *sbi, uint64_t ino, const struct t3_inode *node) {
    sbi->ino_gen++;   // see t3_state.ino_gen
    t3_icache_forget(sbi, ino);
    // Only a directory can be cached again before this ends (a freed
    // inode's type is unknown here, so it counts too). Recording every
    // file a deferred transaction stages would overflow the list and
    // empty the cache at each deferred commit.
    if (!node || node->type == T3_TYPE_DIR) {
        if (sbi->txn_nino < T3_TXN_INO) sbi->txn_ino[sbi->txn_nino] = ino;
        if (sbi->txn_nino <= T3_TXN_INO) sbi->txn_nino++;   // one past: "too many, drop all"
    }
    uint64_t lba;
    uint32_t off;
    if (!t3_inode_pos(sbi, ino, &lba, &off)) return 0;
    uint32_t blk = (uint32_t)(lba / T3_SPB);
    uint32_t within = (uint32_t)(lba % T3_SPB) * T3_SECTOR + off;
    uint8_t *img = t3_txn_stage(sbi, blk);
    if (!img) return 0;
    if (node) pack_inode_into(img + within, node);
    else k_memset(img + within, 0, T3_INODE_SIZE);
    return 1;
}

uint64_t t3_now_epoch(void) {
    struct rtc_time t;
    ktime_read(&t);
    return cal_rtc_to_epoch(&t);
}

void t3_touch(struct t3_inode *n) {
    uint64_t ns = ktime_now_ns();
    n->modified = ns / 1000000000u;
    n->modified_ns = (uint32_t)(ns % 1000000000u);
}

// ---- the commit thread -------------------------------------------------
//
// One kernel thread for every tfs3 mount -- Linux's flusher threads more
// than jbd2's thread per journal: what it runs is the TIMED commit, which
// waits in the background, while an op that needs its own commit runs it
// itself. Woken by tfs3_idle() when a mount's staged work has sat quiet
// for storage.writeback; the commit's device work runs in a lock gap
// (t3_txn_commit_staged()), so the volume is not held across its flushes.
// Before it starts -- boot, until init exists -- tfs3_idle() commits
// inline, as it always did.
static char g_commit_kick;   // an address to park on
static int g_kicked;

void t3_commit_kick(void) {
    __atomic_store_n(&g_kicked, 1, __ATOMIC_RELEASE);
    scheduler_wake(&g_commit_kick, 0);
}

int t3_commit_thread_running(void) { return g_commit_pid != 0; }

static void commit_thread(void *arg) {
    (void)arg;
    for (;;) {
        scheduler_wait_arm(&g_commit_kick);
        if (!__atomic_exchange_n(&g_kicked, 0, __ATOMIC_ACQ_REL)) {
            scheduler_block_kernel(&g_commit_kick, SCHED_WAIT_EVENT);
            continue;
        }
        scheduler_wait_disarm();
        for (int i = 0; i < mount_count(); i++) {
            const struct mount *m = mount_at(i);
            if (!m || m->fs != &tfs3_ops) continue;
            mount_lock(m);
            if (m->used && m->fs == &tfs3_ops && m->state) {
                struct t3_state *sbi = m->state;
                int r = 1;
                if (t3_commit_due(sbi)) {
                    t3_note_idle_commit();
                    r = t3_txn_commit_staged(sbi);   // -1, the mount gone: nothing to touch
                }
                if (r >= 0) t3_pf_settle(sbi, 1);   // a commit's frees, TRIM in a gap (t3_pf_durable())
            }
            mount_unlock(m);
        }
    }
}

void tfs3_threads_start(void) {
    if (g_commit_pid) return;
    int pid = kthread_start("tfs3commit", commit_thread, 0);
    if (pid > 0) g_commit_pid = pid;
}

