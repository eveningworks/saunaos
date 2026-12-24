// TFS3's fsck: checking a volume against itself, and repairing it.
// Split out of tfs3.c; tfs3_internal.h has the map.

#include "tfs3_internal.h"
#include "string.h"
#include "klog.h"
#include "heap.h"
#include "errno.h"
#include "mount.h"   // a repair waits out other ops (mount_wait())
#include "kfmt.h"    // klog_printf()

// ---- fsck -----------------------------------------------------------------
//
// One pass: walk the namespace from the root, mark every reachable
// block and inode, then reconcile against the allocation bitmaps.
// Result-field mapping keeps fs_check_result's TFS2-era meanings:
// records_used = reachable inodes, leaked/referenced_but_free/
// double_allocated/out_of_range = blocks, exactly as fs.h documents.
// Repair semantics follow the same rules as TFS2's: reclaim leaks
// (and TRIM them), re-mark referenced-but-free, zero out-of-range
// pointers, NEVER resolve a double allocation. TFS3 additions: link
// counts verified against observed name counts (repaired on a repair
// pass), free-count caches recomputed, and a primary superblock that
// was bad at mount (we ran from a backup) is rewritten -- on repair
// only, never automatically (see the design doc's backup rules).

// THE MAPS ARE PER GROUP AND ALLOCATED WHEN A GROUP IS FIRST TOUCHED, so
// a check's memory follows what the volume USES: a whole-volume array was
// 1 bit per block plus a byte per inode, ~480 MB on an 8 TB disk however
// empty (e2fsck's sparse bitmaps answer the same problem). A group nothing
// reaches has no page, and reads as all zero.
struct t3_fsck {
    uint8_t **breach;    // per group: block reachability, T3_BLOCK bytes
    uint8_t **ireach;    // per group: inode reachability, T3_BLOCK bytes
    uint16_t **names;    // per group: observed name count per inode, as wide as the disk's
    int nomem;           // a page could not be had: the result is not trustworthy
    int partial;         // part of the tree could not be read: see tfs3_check()
    int extra;           // walking an open stream: what is marked already is not a double
    uint64_t ino;        // whose blocks are being walked, for the log
    int in_dir;          // walking a directory's blocks: a bad pointer there is never cleared
    int dir_twice;       // a folder had two names: which is its parent is not known
    uint32_t *zap;       // repair: pointer tables holding an out-of-range word, cleared
    uint32_t nzap, zcap; //   after the walk, and only when no block is shared
    struct fsck_dotdot { uint32_t blk, off, was, parent; } *dfix;   // repair: `..` entries to
    uint32_t ndfix, dfcap;                                           //   repoint, likewise
    struct fs_check_result *r;
    int repair;
    int link_mismatches;
    struct fs_check_live *live;
    int stopped;         // FSCK_STOP was honoured: unwind, report nothing
};

// Part of the tree would not read: what is under it is not known, so the
// pass takes nothing back, and says so (fs_check_result's `unread`).
static void fsck_unread(struct t3_fsck *fk) {
    if (fk->extra) return;
    fk->r->unread++;
    fk->partial = 1;
}

// Group g's page of `tab`, allocated zeroed on first use; NULL when out
// of memory (and the pass is then abandoned, not believed).
static uint8_t *fk_page(struct t3_fsck *fk, uint8_t **tab, uint32_t g, size_t bytes) {
    if (!tab[g] && !(tab[g] = kzalloc(bytes))) fk->nomem = 1;
    return tab[g];
}

// One more name seen for `ino`.
static void fk_named(struct t3_state *sbi, struct t3_fsck *fk, uint64_t ino) {
    if (ino >= (uint64_t)sbi->sb.gc * sbi->sb.ipg) return;
    uint32_t g = (uint32_t)(ino / sbi->sb.ipg);
    if (!fk->names[g] && !(fk->names[g] = kzalloc(sbi->sb.ipg * sizeof(uint16_t)))) { fk->nomem = 1; return; }
    uint16_t *n = &fk->names[g][ino % sbi->sb.ipg];
    if (*n < 0xFFFF) (*n)++;
}

static int fk_bit(uint8_t **tab, uint32_t g, uint32_t i) {
    return tab[g] ? (tab[g][i >> 3] >> (i & 7)) & 1 : 0;
}

static int fsck_block_ok(struct t3_state *sbi, uint32_t blk) {
    if (blk < sbi->group0 + sbi->meta_off) return 0;
    uint32_t g = (blk - sbi->group0) / T3_BPG;
    uint32_t i = (blk - sbi->group0) % T3_BPG;
    if (g >= sbi->sb.gc) return 0;
    if (i < sbi->meta_off || i >= t3_group_data_end(sbi, g)) return 0;
    return 1;
}

// Mark one referenced block; counts out-of-range and doubles.
// Returns 1 if the block is usable (in range, first reference).
static int fsck_mark_block(struct t3_state *sbi, struct t3_fsck *fk, uint32_t blk) {
    if (!fsck_block_ok(sbi, blk)) { fk->r->out_of_range++; return 0; }
    uint32_t idx = blk - sbi->group0;
    uint32_t g = idx / T3_BPG, i = idx % T3_BPG;
    uint8_t *page = fk_page(fk, fk->breach, g, T3_BLOCK);
    if (!page) return 0;
    uint8_t *b = &page[i >> 3];
    if (*b & (1u << (i & 7))) { if (!fk->extra) fk->r->double_allocated++; return 0; }
    *b |= (uint8_t)(1u << (i & 7));
    fk->r->blocks_referenced++;
    return 1;
}

// A POINTER TABLE ALREADY MARKED is not walked again -- and what it maps
// is then marked by nobody else, so it would look leaked: a block shared
// with another file's data or table hides a whole file from the pass.
// The pass reclaims nothing (an open stream's walk expects its tables).
static int fsck_mark_table(struct t3_state *sbi, struct t3_fsck *fk, uint32_t blk) {
    if (fsck_mark_block(sbi, fk, blk)) return 1;
    if (!fk->extra && !fk->partial)
        klog_printf(KLOG_ERR "tfs3 fsck: pointer table %u is shared -- what it maps not walked\n", blk);
    if (!fk->extra) fk->partial = 1;
    return 0;
}

// An out-of-range pointer in a DIRECTORY is never cleared: the names in
// the block it lost would look leaked, and the next pass frees them. It
// stays reported, and the pass reclaims nothing.
static int fsck_bad_ptr(struct t3_fsck *fk) {
    if (fk->extra) return 0;   // an open stream's copy: the file's own walk counted it
    fk->r->out_of_range++;
    if (fk->in_dir) { fk->partial = 1; return 0; }
    return fk->repair;
}

// AN OUT-OF-RANGE POINTER TO A TABLE IS NOT CLEARED EITHER: the table and
// all it maps are whole on the disk, one flipped bit away, and clearing it
// made them leaks the same pass freed -- up to 4 MiB of a file, or all of it.
static void fsck_bad_table_ptr(struct t3_fsck *fk) {
    if (fk->extra) return;
    fk->r->out_of_range++;
    fk->partial = 1;
    klog_printf(KLOG_ERR "tfs3 fsck: inode %u has lost a pointer table -- not repaired; copy what "
                "still reads and delete it\n", (uint32_t)fk->ino);
}

// Walk one inode's whole block tree (data + pointer blocks). On a
// repair pass an out-of-range pointer in the INODE is zeroed at once,
// through the journal; a table holding one is only noted, and cleared
// by fsck_zap_tables() once the walk has shown no block is shared -- a
// "table" cross-linked with another file's data would be that data.
static void fsck_walk_table(struct t3_state *sbi, struct t3_fsck *fk, uint32_t table_blk, int depth) {
    uint8_t *tbl = kmalloc(T3_BLOCK);
    if (!tbl) { fk->nomem = 1; return; }
    if (!t3_read_block(sbi, table_blk, tbl)) { fsck_unread(fk); kfree(tbl); return; }
    int noted = 0;
    for (uint32_t i = 0; i < T3_PTRS_PER_BLOCK; i++) {
        uint32_t e = rd32(tbl + i * 4);
        if (!e) continue;
        if (!fsck_block_ok(sbi, e)) {
            if (depth > 0) { fsck_bad_table_ptr(fk); continue; }
            if (fsck_bad_ptr(fk) && !noted) {
                noted = 1;
                if (fk->nzap == fk->zcap) {
                    uint32_t cap = fk->zcap ? fk->zcap * 2 : 16;
                    uint32_t *z = krealloc(fk->zap, cap * sizeof *z);
                    if (!z) { fk->nomem = 1; break; }
                    fk->zap = z;
                    fk->zcap = cap;
                }
                fk->zap[fk->nzap++] = table_blk;
            }
            continue;
        }
        if (depth == 0) fsck_mark_block(sbi, fk, e);
        else if (fsck_mark_table(sbi, fk, e)) fsck_walk_table(sbi, fk, e, depth - 1);
    }
    kfree(tbl);
}

// Clear the noted tables' out-of-range words, each in its own journaled
// handle (an existing table changes only through the journal).
static void fsck_zap_tables(struct t3_state *sbi, struct t3_fsck *fk) {
    if (!fk->nzap) return;
    // NO DOUBLES PROVES NOTHING ON A PARTIAL PASS: a file it never walked
    // marked nothing, and its data may be the "table" noted here.
    if (fk->r->double_allocated || fk->partial) {
        klog_write(KLOG_ERR "tfs3 fsck: blocks may be shared -- pointer tables not repaired\n");
        return;
    }
    for (uint32_t z = 0; z < fk->nzap; z++) {
        uint32_t blk = fk->zap[z], cleared = 0;
        uint8_t *p;
        if (!t3_txn_begin(sbi, 1) || !(p = t3_txn_stage(sbi, blk))) { t3_txn_reset(sbi); continue; }
        for (uint32_t i = 0; i < T3_PTRS_PER_BLOCK; i++) {
            uint32_t e = rd32(p + i * 4);
            if (e && !fsck_block_ok(sbi, e)) { wr32(p + i * 4, 0); cleared++; }
        }
        if (t3_txn_commit(sbi)) fk->r->pointers_cleared += cleared;
        else t3_txn_reset(sbi);
        t3_map_cache_forget(sbi, blk);   // or a cached copy writes the bad pointer back
        t3_rcache_drop(sbi);
    }
}

// Repoint the noted `..` entries, each in its own journaled handle -- after
// the walk, so a block shared with another folder or a file's data (the
// pass found doubles) is never written, and only when the pass saw it all.
static void fsck_fix_dotdots(struct t3_state *sbi, struct t3_fsck *fk) {
    if (!fk->ndfix) return;
    if (fk->r->double_allocated || fk->partial) {
        klog_write(KLOG_ERR "tfs3 fsck: blocks may be shared -- `..` entries not repaired\n");
        return;
    }
    // Its parent is whichever name the walk met first -- maybe the stale one.
    if (fk->dir_twice) {
        klog_write(KLOG_ERR "tfs3 fsck: a folder has two names -- `..` entries not repaired\n");
        return;
    }
    for (uint32_t k = 0; k < fk->ndfix; k++) {
        const struct fsck_dotdot *d = &fk->dfix[k];
        uint8_t *p;
        if (!t3_txn_begin(sbi, 1) || !(p = t3_txn_stage(sbi, d->blk))) { t3_txn_reset(sbi); continue; }
        if (rd32(p + d->off) != d->was || p[d->off + 6] != 2 || p[d->off + 7] != '.' || p[d->off + 8] != '.') {
            t3_txn_reset(sbi);   // not what the walk read: leave it
            continue;
        }
        wr32(p + d->off, d->parent);
        if (t3_txn_commit(sbi)) {
            fk->r->dirs_fixed++;
            klog_printf("tfs3 fsck: `..` in block %u repointed at inode %u -- repaired\n", d->blk, d->parent);
        } else {
            t3_txn_reset(sbi);
        }
    }
}

static void fsck_walk_inode_blocks(struct t3_state *sbi, struct t3_fsck *fk, uint64_t ino, struct t3_inode *node) {
    int inode_dirty = 0;
    fk->ino = ino;
    for (int i = 0; i < 12; i++) {
        if (!node->ptrs[i]) continue;
        if (!fsck_block_ok(sbi, node->ptrs[i])) {
            if (fsck_bad_ptr(fk)) { node->ptrs[i] = 0; inode_dirty++; }
        } else {
            fsck_mark_block(sbi, fk, node->ptrs[i]);
        }
    }
    for (int p = 12; p <= 14; p++) {
        if (!node->ptrs[p]) continue;
        if (!fsck_block_ok(sbi, node->ptrs[p])) {
            fsck_bad_table_ptr(fk);
        } else if (fsck_mark_table(sbi, fk, node->ptrs[p])) {
            fsck_walk_table(sbi, fk, node->ptrs[p], p - 12);
        }
    }
    if (inode_dirty) {
        if (t3_txn_begin(sbi, 1) && t3_txn_stage_inode(sbi, ino, node) && t3_txn_commit(sbi))
            fk->r->pointers_cleared += inode_dirty;
        else t3_txn_reset(sbi);
    }
}

static void fsck_mark_ino(struct t3_state *sbi, struct t3_fsck *fk, uint64_t ino) {
    uint32_t g = (uint32_t)(ino / sbi->sb.ipg), i = (uint32_t)(ino % sbi->sb.ipg);
    if (g >= sbi->sb.gc) return;
    uint8_t *page = fk_page(fk, fk->ireach, g, T3_BLOCK);
    if (page) page[i >> 3] |= (uint8_t)(1u << (i & 7));
}

static int fsck_ino_reached(struct t3_state *sbi, struct t3_fsck *fk, uint64_t ino) {
    uint32_t g = (uint32_t)(ino / sbi->sb.ipg), i = (uint32_t)(ino % sbi->sb.ipg);
    if (g >= sbi->sb.gc) return 1;
    return fk_bit(fk->ireach, g, i);
}

// Does the folder map a block at index >= `n`? One past the folder format's
// reach (a double-indirect table) always counts.
static int dir_maps_past(struct t3_state *sbi, const struct t3_inode *dir, uint32_t n) {
    for (uint32_t i = n; i < 12; i++) if (dir->ptrs[i]) return 1;
    if (dir->ptrs[13] || dir->ptrs[14]) return 1;
    if (!dir->ptrs[12]) return 0;
    if (n <= 12) return 1;
    for (uint32_t b = n; b < T3_DIR_MAX_BLOCKS; b++) {
        uint32_t blk;
        if (!t3_block_for_index(sbi, dir, b, &blk) || blk) return 1;
    }
    return 0;
}

// One folder of the walk, kept ON THE HEAP: a frame per level on the
// kernel stack was ~350 bytes, and 33 levels of them most of a 16 KiB
// stack before the disk read beneath the deepest. The stack grows with the
// tree, which cannot be deeper than it has folders: one met again is not
// walked again.
struct fsck_dirframe {
    uint64_t ino, parent;
    struct t3_inode dir;
    uint32_t nblocks, b;     // the next block to read
    uint32_t blk, off;       // the block in `dirblk`, and where its scan resumes
    uint8_t dots;            // FSCK_DOT*: which of `.` and `..` were met
    uint8_t cut;             // part of it was not scanned: a missing one proves nothing
    uint8_t resume;          // `dirblk` was let go in mid-scan: read block b again, keep `off`
    uint8_t *dirblk;         // NULL between blocks
};

enum { FSCK_DOT = 1, FSCK_DOTDOT = 2 };
#define FSCK_FRAMES     32   // to begin with
#define FSCK_HOLD_DEPTH 32   // a folder deeper than this does not keep its block while a child is walked

// Enter a folder: mark its blocks, count it. 0 when there is nothing to scan.
static int fsck_dir_enter(struct t3_state *sbi, struct t3_fsck *fk, struct fsck_dirframe *fr) {
    fr->b = 0;
    fr->dirblk = 0;
    fr->dots = fr->cut = fr->resume = 0;
    if (!t3_read_inode(sbi, fr->ino, &fr->dir)) { fsck_unread(fk); return 0; }
    if (fr->dir.type != T3_TYPE_DIR) return 0;
    fk->r->records_used++;
    if (fsck_step(fk->live, fk->r->records_used, fk->r)) fk->stopped = 1;
    fk->in_dir = 1;
    fsck_walk_inode_blocks(sbi, fk, fr->ino, &fr->dir);
    fk->in_dir = 0;

    fr->nblocks = t3_dir_blocks(fr->dir.size);
    // BLOCKS PAST WHAT ITS SIZE CLAIMS were marked above, but no name in
    // them is read (lookup reads none either): what they reach must not
    // be reclaimed as unreached.
    if (dir_maps_past(sbi, &fr->dir, fr->nblocks)) {
        fk->r->dir_errors++;
        fk->partial = 1;
        klog_printf(KLOG_ERR "tfs3 fsck: folder inode %u has blocks past its size\n", (uint32_t)fr->ino);
    }
    return 1;
}

// The live entry at `off` of the frame's block. A folder to walk next is
// left in *descend; 0 when out of memory (the pass is then not believed).
static int fsck_dirent(struct t3_state *sbi, struct t3_fsck *fk, struct fsck_dirframe *fr,
                       uint32_t off, uint8_t nl, uint32_t e_ino, uint64_t *descend) {
    if (e_ino && t3_name_bad(fr->dirblk + off + 7, nl)) {
        // Unreachable by any path, and never listed; what it names
        // is still walked, so it is not reclaimed.
        fk->r->dir_errors++;
        klog_printf(KLOG_ERR "tfs3 fsck: a name in inode %u holds '/' or NUL\n", (uint32_t)fr->ino);
    }
    if (e_ino != 0) {
        int is_dot = (nl == 1 && fr->dirblk[off + 7] == '.');
        int is_dotdot = (nl == 2 && fr->dirblk[off + 7] == '.' && fr->dirblk[off + 8] == '.');
        uint64_t child = e_ino;
        // `.` AND `..` COUNT FOR WHAT THE WALK KNOWS THEY NAME: one
        // pointing away is reported, and must not "repair" the
        // link count of the inode it wrongly names.
        fk_named(sbi, fk, is_dot ? fr->ino : is_dotdot ? fr->parent : child);
        if (is_dot) fr->dots |= FSCK_DOT;
        if (is_dotdot) fr->dots |= FSCK_DOTDOT;
        if (is_dot) {
            if (child != fr->ino) {
                fk->r->dir_errors++;
                klog_write("tfs3 fsck: `.` points away from its own directory\n");
            }
        } else if (is_dotdot) {
            if (child != fr->parent) {
                fk->r->dir_errors++;
                klog_write("tfs3 fsck: `..` points away from the parent\n");
                // The walk knows the parent, so this one is
                // repairable -- a shrink interrupted while it
                // renumbered a big folder leaves exactly this.
                // Noted, and written after the walk (fsck_fix_dotdots()).
                if (fk->repair) {
                    if (fk->ndfix == fk->dfcap) {
                        uint32_t cap = fk->dfcap ? fk->dfcap * 2 : 8;
                        struct fsck_dotdot *d = krealloc(fk->dfix, cap * sizeof *d);
                        if (!d) { fk->nomem = 1; return 0; }
                        fk->dfix = d;
                        fk->dfcap = cap;
                    }
                    fk->dfix[fk->ndfix++] = (struct fsck_dotdot){ fr->blk, off, (uint32_t)child,
                                                                  (uint32_t)fr->parent };
                }
            }
        } else {
            struct t3_inode cn;
            if (!t3_read_inode(sbi, child, &cn)) {
                // Its blocks -- a folder's whole subtree -- are not
                // known, so nothing may be reclaimed as unreached.
                fk->r->bad_names++;
                fk->partial = 1;
                fsck_mark_ino(sbi, fk, child);
                klog_write(KLOG_ERR "tfs3 fsck: dirent -> inode ");
                klog_write_dec((uint32_t)child);
                klog_write(" whose checksum fails (not repaired -- deleting a name is data loss)\n");
            } else if (fsck_ino_reached(sbi, fk, child)) {
                // Already visited: fine for files (hardlink),
                // never for dirs.
                if (cn.type == T3_TYPE_DIR) {
                    fk->r->dir_errors++;
                    fk->dir_twice = 1;
                    klog_write("tfs3 fsck: directory reachable by two names\n");
                }
            } else {
                fsck_mark_ino(sbi, fk, child);
                if (cn.type == T3_TYPE_DIR) {
                    *descend = child;
                } else {
                    fk->r->records_used++;
                    if (fsck_step(fk->live, fk->r->records_used, fk->r)) fk->stopped = 1;
                    fsck_walk_inode_blocks(sbi, fk, child, &cn);
                }
            }
        }
    }
    return 1;
}

// The end of a folder: did it have both `.` and `..`? A missing one is the
// folder's damage and nobody else's, so it is counted as if it were there
// -- the parent's link count is right, and was "repaired" to be wrong.
static void fsck_dir_done(struct t3_state *sbi, struct t3_fsck *fk, const struct fsck_dirframe *fr) {
    static const struct { uint8_t bit; const char *name; } DOTS[] = { { FSCK_DOT, "." }, { FSCK_DOTDOT, ".." } };
    for (int i = 0; i < 2; i++) {
        if (fr->dots & DOTS[i].bit) continue;
        fk_named(sbi, fk, i ? fr->parent : fr->ino);
        if (fr->cut) continue;
        fk->r->dir_errors++;
        klog_printf(KLOG_ERR "tfs3 fsck: folder inode %u has no `%s` entry -- not repaired\n",
                    (uint32_t)fr->ino, DOTS[i].name);
    }
}

// A LOOP OVER A HEAP STACK, NOT RECURSION (see the frame), visiting in the
// same order: a folder's names in block order, each child folder walked
// where its entry stands.
static void fsck_walk_dir(struct t3_state *sbi, struct t3_fsck *fk, uint64_t root) {
    int cap = FSCK_FRAMES;
    struct fsck_dirframe *st = kzalloc(sizeof *st * (size_t)cap);
    if (!st) { fk->nomem = 1; return; }
    int top = 0;
    st[0].ino = root;
    st[0].parent = root;
    if (fk->stopped || !fsck_dir_enter(sbi, fk, &st[0])) top = -1;
    while (top >= 0 && !fk->stopped && !fk->nomem) {
        struct fsck_dirframe *fr = &st[top];
        if (!fr->dirblk) {
            if (fr->b >= fr->nblocks) { fsck_dir_done(sbi, fk, fr); top--; continue; }
            uint32_t b = fr->b++, blk;
            int resume = fr->resume;
            fr->resume = 0;
            if (!t3_block_for_index(sbi, &fr->dir, b, &blk)) { fr->cut = 1; fsck_unread(fk); continue; }
            if (!blk) {
                // A HOLE ENDS EVERY OTHER WALK of the folder (lookup, list,
                // insert): the names past it are walked here, and nowhere else.
                fk->r->dir_errors++;
                fr->cut = 1;
                klog_printf(KLOG_ERR "tfs3 fsck: folder inode %u has a hole at block %u\n", (uint32_t)fr->ino, b);
                continue;
            }
            if (!fsck_block_ok(sbi, blk)) { fr->cut = 1; continue; }   // counted by the walk above; partial
            if (!(fr->dirblk = kmalloc(T3_BLOCK))) { fk->nomem = 1; break; }
            if (!t3_read_block(sbi, blk, fr->dirblk)) {
                fr->cut = 1;
                fsck_unread(fk);
                kfree(fr->dirblk);
                fr->dirblk = 0;
                continue;
            }
            fr->blk = blk;
            if (!resume) fr->off = 0;
        }
        uint64_t descend = 0;
        while (fr->off + 8 <= T3_BLOCK && !fk->stopped && !descend) {
            uint32_t off = fr->off;
            uint32_t e_ino = rd32(fr->dirblk + off);
            uint16_t rec_len = rd16(fr->dirblk + off + 4);
            uint8_t nl = fr->dirblk[off + 6];
            // A BROKEN CHAIN HIDES THE REST OF THE BLOCK, and what those
            // names reach must not be reclaimed as unreached.
            if (t3_dirent_bad(off, rec_len, nl) || (e_ino && !nl)) {
                fk->r->dir_errors++;
                fk->partial = 1;
                fr->cut = 1;
                klog_printf(KLOG_ERR "tfs3 fsck: corrupt dirent chain in inode %u\n", (uint32_t)fr->ino);
                fr->off = T3_BLOCK;
                break;
            }
            fr->off = off + rec_len;
            if (!fsck_dirent(sbi, fk, fr, off, nl, e_ino, &descend)) break;
        }
        if (fk->nomem) break;
        if (descend) {
            if (top >= FSCK_HOLD_DEPTH) {
                kfree(fr->dirblk);
                fr->dirblk = 0;
                fr->b--;
                fr->resume = 1;
            }
            if (top + 1 == cap) {
                struct fsck_dirframe *more = krealloc(st, sizeof *st * (size_t)cap * 2);
                if (!more) { fk->nomem = 1; break; }
                st = more;
                k_memset(&st[cap], 0, sizeof *st * (size_t)cap);
                cap *= 2;
            }
            struct fsck_dirframe *ch = &st[top + 1];   // `fr` may have moved
            ch->ino = descend;
            ch->parent = st[top].ino;
            if (fsck_dir_enter(sbi, fk, ch)) top++;
            continue;
        }
        kfree(fr->dirblk);
        fr->dirblk = 0;
    }
    for (int i = 0; i < cap; i++) kfree(st[i].dirblk);
    kfree(st);
}

// An open stream's inode copy, walked like a file's: only to MARK. Its
// repairs would commit the stream's half-built copy over the real inode.
static void fsck_walk_stream(struct t3_state *sbi, uint64_t ino, const struct t3_inode *node, void *ctx) {
    struct t3_fsck *fk = ctx;
    struct t3_inode copy = *node;
    int repair = fk->repair;
    fk->repair = 0;
    fk->extra = 1;
    fsck_walk_inode_blocks(sbi, fk, ino, &copy);
    fk->extra = 0;
    fk->repair = repair;
}

// What fsck_begin() names; Disks lists them, `fsck` prints the current one.
static const struct fsck_stage_desc T3_STAGES[] = {
    { "Walk every file", "files" },
    { "Compare the allocation maps", "groups" },
    { "Check link counts", "inodes" },
};

// The maps the pass allocated; every return after them goes through here.
static void fsck_free(struct t3_fsck *fk, uint32_t gc) {
    for (uint32_t g = 0; g < gc; g++) {
        if (fk->breach) kfree(fk->breach[g]);
        if (fk->ireach) kfree(fk->ireach[g]);
        if (fk->names) kfree(fk->names[g]);
    }
    kfree(fk->breach);
    kfree(fk->ireach);
    kfree(fk->names);
    kfree(fk->zap);
    kfree(fk->dfix);
}

int tfs3_check(void *st, int repair, struct fs_check_result *out, struct fs_check_live *live) {
    struct t3_state *sbi = st;
    struct fs_check_result local;
    struct fs_check_result *r = out ? out : &local;
    k_memset(r, 0, sizeof(*r));
    if (!sbi->mounted) return 0;

    // LAND ANY DEFERRED COMMIT FIRST. fsck walks what is ON THE DISK,
    // and under `storage.sync = batched` an inode update can be sitting
    // in the journal staging buffer -- so the blocks it references look
    // allocated-but-unreferenced and get counted as LEAKED. They are
    // not: they are referenced by an inode that has not landed yet.
    // Reporting a healthy filesystem as leaking is exactly the kind of
    // false alarm that teaches people to ignore the checker.
    // AND IT MUST LAND WHEN DELETES' FREES WAIT FOR IT: their blocks are
    // allocated and named by no inode, so they look leaked -- and a repair
    // clearing them lets the delete's commit free them a second time.
    if (t3_txn_flush_deferred(sbi)) t3_pf_settle(sbi, 0);
    if (t3_pf_pending(sbi)) {
        klog_write(KLOG_ERR "tfs3 fsck: a delete's commit could not land -- not checked\n");
        return 0;
    }

    // A REPAIR OF A READ-ONLY VOLUME IS REFUSED, and asked again here: the
    // flush above may just have made it one. A journal it could not apply
    // names blocks that look leaked until the next mount replays it.
    if (repair && sbi->readonly) return -EROFS;

    // A PASS WAITS OUT EVERY OP HOLDING ONE OF THIS VOLUME'S INODES: each
    // op that drops the lock mid-way holds one, so none is in a gap, and a
    // block a delete is between freeing is neither reclaimed under it nor
    // reported leaked. Waited like t3_lock() does, and run again from the
    // top. AFTER THE FLUSH, which can wait out a commit with the lock
    // dropped: a delete let in there is between frees when it returns.
    if (tfs3_locks_held(sbi)) {
        if (!mount_can_wait(sbi)) {
            klog_write("tfs3 fsck: the volume is busy -- not checked\n");
            return 0;
        }
        if (mount_wait(sbi, &sbi->ilock_chan) > 0) mount_op_restart(sbi);
        return 0;
    }

    // A BITMAP THAT WILL NOT READ stops the pass (below) -- before anything
    // is repaired, not after the groups ahead of it were.
    for (uint32_t g = 0; repair && g < sbi->sb.gc; g++) {
        if (!t3_bmap_readable(sbi, g, T3_BMAP_BLOCK) || !t3_bmap_readable(sbi, g, T3_BMAP_INODE)) {
            klog_printf(KLOG_ERR "tfs3 fsck: group %u's bitmaps cannot be read -- not repaired\n", g);
            return 0;
        }
    }

    struct t3_fsck fk;
    k_memset(&fk, 0, sizeof(fk));
    fk.r = r;
    fk.repair = repair;
    fk.live = live;
    uint32_t gc = sbi->sb.gc;
    uint64_t total_inodes = (uint64_t)gc * sbi->sb.ipg;
    fk.breach = kzalloc(sizeof(uint8_t *) * gc);
    fk.ireach = kzalloc(sizeof(uint8_t *) * gc);
    fk.names = kzalloc(sizeof(uint16_t *) * gc);
    if (!fk.breach || !fk.ireach || !fk.names) {
        klog_write("tfs3 fsck: not enough memory for the reachability maps -- not checked\n");
        fsck_free(&fk, 0);
        return 0;
    }

    fsck_begin(live, repair, T3_STAGES, 3);
    uint64_t in_use = total_inodes;
    for (uint32_t g = 0; g < sbi->sb.gc; g++) in_use -= sbi->gd[g].free_inodes;
    fsck_stage(live, 0, (uint32_t)in_use);
    fsck_mark_ino(sbi, &fk, T3_INO_ROOT);
    fsck_walk_dir(sbi, &fk, T3_INO_ROOT);
    t3_steps_each(sbi, fsck_walk_stream, &fk);
    if (repair && !fk.nomem && !fk.stopped) {
        fsck_zap_tables(sbi, &fk);
        fsck_fix_dotdots(sbi, &fk);
    }
    if (fk.nomem) {
        klog_write("tfs3 fsck: ran out of memory for the reachability maps -- not checked\n");
        fsck_free(&fk, gc);
        fsck_end(live);
        return 0;
    }
    if (fk.stopped) { fsck_free(&fk, gc); fsck_end(live); return -ECANCELED; }
    // A WALK THAT MISSED PART OF THE TREE undercounts: what it could not
    // read looks leaked, and its names look missing. Reported, but a
    // repair takes nothing back and changes no link count -- reclaiming
    // a block an unread table still names hands it out twice. Marking a
    // referenced block allocated stays safe, and still runs.
    int whole = repair && !fk.partial;
    // Nor after a DOUBLE: of two owners of one block, the one walked second
    // may be a file whose real table was written over, and what that table
    // mapped is named by nothing now -- its only copy.
    int reclaim = whole && !r->double_allocated;
    if (fk.partial)
        klog_write(KLOG_ERR "tfs3 fsck: part of the tree could not be read -- "
                   "leaks and link counts reported, not repaired\n");

    fsck_stage(live, 1, sbi->sb.gc);
    int forgot = 0;

    // Reconcile blocks: reach map vs allocation bitmap, per group.
    // Metadata and backup regions are allocated-by-design and outside
    // the reach map, so only the data area is compared.
    for (uint32_t g = 0; g < sbi->sb.gc; g++) {
        uint32_t end = t3_group_data_end(sbi, g);
        uint32_t free_b = 0, was_free_b = 0;   // after this pass's repairs, and before them
        uint32_t leak_run_start = 0, leak_run_len = 0;
        // A group whose bitmap was never written and that nothing reaches
        // agrees with itself by construction: every data block free.
        int untouched_b = (sbi->gd[g].flags & T3_BG_BLOCK_UNINIT) && !fk.breach[g];
        if (untouched_b) free_b = was_free_b = end > sbi->meta_off ? end - sbi->meta_off : 0;
        // A BITMAP THAT WILL NOT READ answers "allocated" for every bit, and
        // a repair would reclaim -- and TRIM -- whatever nothing reached.
        // The pass stops there, believed by nobody; the groups before it
        // were compared against bitmaps that did read.
        if (!t3_bmap_readable(sbi, g, T3_BMAP_BLOCK) || !t3_bmap_readable(sbi, g, T3_BMAP_INODE)) {
            klog_printf(KLOG_ERR "tfs3 fsck: group %u's bitmaps cannot be read -- not checked\n", g);
            fsck_free(&fk, gc);
            fsck_end(live);
            return 0;
        }
        for (uint32_t i = 0; i < T3_BPG && !untouched_b; i++) {
            int alloc = t3_bbm_test(sbi, g, i);
            if (i < sbi->meta_off || i >= end) {
                // Format-owned: the group's metadata, a backup region,
                // blocks past the volume's end. Always in use -- a clear
                // bit here would hand out a bitmap or the table.
                if (!alloc) {
                    r->referenced_but_free++;
                    if (repair) { t3_bbm_set(sbi, g, i, 1); r->marked_allocated++; }
                }
                continue;
            }
            int reach = fk_bit(fk.breach, g, i);
            was_free_b += !alloc;
            uint32_t blk = t3_group_base(sbi, g) + i;
            // A RECLAIM IS A FREE: behind the last commit's fence, as
            // t3_free_block_bit() is, and no cached copy of its old life
            // may outlive it -- a fresh table would be handed that image.
            if (alloc && !reach) {
                r->leaked++;
                if (reclaim && t3_jlast_fence(sbi, blk)) {
                    t3_bbm_set(sbi, g, i, 0);
                    r->reclaimed++;
                    t3_map_cache_forget(sbi, blk);
                    forgot = 1;
                    if (leak_run_len && blk == leak_run_start + leak_run_len) leak_run_len++;
                    else { t3_trim_run(sbi, leak_run_start, leak_run_len); leak_run_start = blk; leak_run_len = 1; }
                }
            } else if (!alloc && reach) {
                r->referenced_but_free++;
                if (repair) { t3_bbm_set(sbi, g, i, 1); r->marked_allocated++; }
            }
            if (!t3_bbm_test(sbi, g, i)) free_b++;
        }
        if (repair) { t3_trim_run(sbi, leak_run_start, leak_run_len); t3_trim_flush(sbi); }
        if (forgot) { t3_rcache_drop(sbi); forgot = 0; }

        // Inode bitmap + free counts: reconcile, repair-only writes.
        uint32_t free_i = 0, was_free_i = 0;
        int untouched_i = (sbi->gd[g].flags & T3_BG_INODE_UNINIT) && !fk.ireach[g];
        if (untouched_i) free_i = was_free_i = sbi->sb.ipg;
        for (uint32_t i = 0; i < sbi->sb.ipg && !untouched_i; i++) {
            uint64_t ino = (uint64_t)g * sbi->sb.ipg + i;
            int alloc = t3_ibm_test(sbi, g, i);
            int reach = fk_bit(fk.ireach, g, i);
            was_free_i += !alloc;
            if (g == 0 && i == 0) { free_i += !alloc; continue; } // ino 0 reserved
            if (alloc && !reach) {
                // An orphaned inode: the inode-space leak, counted apart
                // -- it is no 4 KiB block. Its own blocks are leaks above.
                r->orphans++;
                if (reclaim) {
                    t3_ibm_set(sbi, g, i, 0);
                    r->orphans_freed++;
                    if (t3_txn_begin(sbi, 1) && t3_txn_stage_inode(sbi, ino, 0)) t3_txn_commit(sbi); else t3_txn_reset(sbi);
                }
            } else if (!alloc && reach) {
                r->referenced_but_free++;
                if (repair) { t3_ibm_set(sbi, g, i, 1); r->marked_allocated++; }
            }
            if (!t3_ibm_test(sbi, g, i)) free_i++;
        }

        // WRONG IS AGAINST THE BITMAPS AS FOUND: what this pass gave back
        // changes the count without the count having been wrong.
        int wrong = sbi->gd[g].free_blocks != was_free_b || sbi->gd[g].free_inodes != was_free_i;
        if (wrong) r->counts_wrong++;
        if (repair && (sbi->gd[g].free_blocks != free_b || sbi->gd[g].free_inodes != free_i)) {
            sbi->gd[g].free_blocks = free_b;
            sbi->gd[g].free_inodes = free_i;
            t3_mark_dirty(sbi->gdt_dirty, g);
        }
        if (wrong && repair) r->counts_fixed++;
        if (fsck_step(live, g + 1, r)) { fk.stopped = 1; break; }
    }
    if (fk.stopped) { fsck_free(&fk, gc); fsck_end(live); return -ECANCELED; }
    uint32_t named = 0;
    for (uint32_t g = 0; g < gc; g++) named += fk.names[g] != 0;
    fsck_stage(live, 2, named * sbi->sb.ipg);

    // Link counts: observed names vs stored counts. A directory's
    // observed count from the walk is its own dirent + `.` + each
    // child's `..`, which is exactly the 2+subdirs rule -- so one
    // comparison covers both types. Only groups something named.
    uint32_t walked = 0;
    for (uint64_t ino = 1; ino < total_inodes && !fk.stopped; ino++) {
        uint32_t g = (uint32_t)(ino / sbi->sb.ipg), i = (uint32_t)(ino % sbi->sb.ipg);
        if (!fk.names[g]) { ino = (uint64_t)(g + 1) * sbi->sb.ipg - 1; continue; }
        if (!(++walked & 255) && fsck_step(live, walked, r)) { fk.stopped = 1; break; }
        uint16_t nm = fk.names[g][i];
        if (!fsck_ino_reached(sbi, &fk, ino) && ino != T3_INO_ROOT) continue;
        if (!nm && ino != T3_INO_ROOT) continue;
        struct t3_inode node;
        if (!t3_read_inode(sbi, ino, &node)) {
            if (!fk.partial) r->unread++;   // the walk read it; else it is counted already
            continue;
        }
        // One rule covers files, dirs AND the root: names[] counted
        // every dirent pointing at the inode, including `.`/`..`. A
        // dir gets parent-entry + own-`.` + children's `..` = 2+subdirs;
        // the root lacks a parent entry but its own `..` points at
        // itself, which restores the same total. Files get their
        // hardlink count.
        uint16_t want = nm;
        // A folder counted under two names would be "repaired" to both.
        if (node.links != want && nm < 0xFFFF && !(fk.dir_twice && node.type == T3_TYPE_DIR)) {
            fk.link_mismatches++;
            r->links_wrong++;
            klog_write("tfs3 fsck: inode "); klog_write_dec((uint32_t)ino);
            klog_write(" links="); klog_write_dec(node.links);
            klog_write(" but "); klog_write_dec(want);
            klog_write(" name(s) observed");
            if (whole) {
                node.links = want;
                if (t3_txn_begin(sbi, 1) && t3_txn_stage_inode(sbi, ino, &node) && t3_txn_commit(sbi)) {
                    r->links_fixed++;
                    klog_write(" -- repaired");
                }
                else t3_txn_reset(sbi);
            }
            klog_write("\n");
        }
    }

    if (repair) {
        t3_dh_drop_all(sbi);   // a repair may have cut a folder's block map
        if (!t3_flush_alloc_state(sbi)) {
            klog_write(KLOG_ERR "tfs3 fsck: the repaired allocation maps could not be written\n");
            fsck_free(&fk, gc);
            fsck_end(live);
            return 0;
        }
    }

    // The superblock's copies, the main one included: rewritten from the one
    // this mount runs on, deliberately here and never automatically at
    // mount -- see the design doc. READ AGAIN after, so "repaired" is what
    // the disk says.
    int primary_bad;
    r->supers_wrong = t3_superblocks_wrong(sbi, &primary_bad);
    if (repair && r->supers_wrong) {
        t3_write_superblock_everywhere(sbi);
        uint32_t left = t3_superblocks_wrong(sbi, &primary_bad);
        r->supers_fixed = r->supers_wrong > left ? r->supers_wrong - left : 0;
        if (!primary_bad) sbi->mounted_from_backup = 0;
        if (r->supers_fixed) klog_printf("tfs3 fsck: %u superblock copies written again\n", r->supers_fixed);
    }

    fsck_free(&fk, gc);
    fsck_end(live);
    return fk.stopped ? -ECANCELED : 1;
}
