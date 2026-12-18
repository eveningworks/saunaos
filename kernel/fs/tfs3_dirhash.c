// TFS3's directory index: a big directory's names hashed in memory, so a
// lookup, a remove and a create's search for room read one block instead
// of walking them all. FreeBSD's UFS dirhash, the same bargain: nothing
// on disk changes, the index is built on the first lookup in a directory
// of T3_DH_MIN_BLOCKS or more, kept in step by every dirent change, and
// dropped whenever something changes a directory behind its back.
// tfs3_internal.h states the rule the rest of tfs3 owes it.
//
// Every index of every mount shares ONE budget, sized from RAM
// (klimit.h); a build or a grow past it evicts this mount's least
// recently used index first, and only a refusal is logged.
#include "tfs3_internal.h"
#include "string.h"
#include "heap.h"
#include "heap_track.h"
#include "klimit.h"

#define DH_EMPTY 0xFFFFu
#define DH_MIN_CAP 64u

static struct klimit g_dh_lim = KLIMIT("tfs3: directory index slots", 512,
                                       sizeof(struct t3_dh_slot), 32768, 1u << 26);
static uint32_t g_dh_charged;   // slots' worth held by every mount's indexes

static uint32_t charge_for(uint32_t cap, uint32_t room_cap) {
    uint32_t bytes = cap * (uint32_t)sizeof(struct t3_dh_slot) + room_cap * 2u;
    return (bytes + sizeof(struct t3_dh_slot) - 1) / sizeof(struct t3_dh_slot);
}

static uint32_t name_hash(const void *name, uint32_t len) { return k_fnv1a(name, len); }

// The longest record a new dirent could take in this block: the largest
// (rec_len - what its own entry needs) over the chain, as dirent_insert()
// tests it. A chain that stops early counts what was walked.
static uint16_t block_room(const uint8_t *img) {
    uint32_t off = 0, best = 0;
    while (off + 8 <= T3_BLOCK) {
        uint32_t e_ino = rd32(img + off);
        uint16_t rec_len = rd16(img + off + 4);
        uint8_t nl = img[off + 6];
        if (t3_dirent_bad(off, rec_len, nl)) break;
        uint32_t used = e_ino ? ((7u + nl + 3u) & ~3u) : 0;
        if (rec_len - used > best) best = rec_len - used;
        off += rec_len;
    }
    return (uint16_t)best;
}

static void dh_free(struct t3_dirhash *dh) {
    __atomic_sub_fetch(&g_dh_charged, dh->charged, __ATOMIC_RELAXED);
    kfree(dh->slot);
    kfree(dh->room);
    kfree(dh);
}

static void unlink_and_free(struct t3_state *sbi, struct t3_dirhash *dh) {
    for (struct t3_dirhash **pp = &sbi->dh; *pp; pp = &(*pp)->next) {
        if (*pp == dh) { *pp = dh->next; break; }
    }
    dh_free(dh);
}

// Make room in the budget for `want` more slots' worth, evicting this
// mount's least recently used indexes other than `keep`. 1 when it fits.
static int budget_take(struct t3_state *sbi, const struct t3_dirhash *keep, uint32_t want) {
    uint32_t lim = klimit_get(&g_dh_lim);
    while (__atomic_load_n(&g_dh_charged, __ATOMIC_RELAXED) + want > lim) {
        struct t3_dirhash *lru = 0;
        for (struct t3_dirhash *d = sbi->dh; d; d = d->next)
            if (d != keep && (!lru || (int32_t)(d->used - lru->used) < 0)) lru = d;
        if (!lru) { klimit_hit(&g_dh_lim); return 0; }
        unlink_and_free(sbi, lru);
    }
    __atomic_add_fetch(&g_dh_charged, want, __ATOMIC_RELAXED);
    return 1;
}

static void slot_put(struct t3_dh_slot *tab, uint32_t cap, uint32_t hash, uint32_t blk, uint32_t off) {
    uint32_t i = hash & (cap - 1);
    while (tab[i].off != DH_EMPTY) i = (i + 1) & (cap - 1);
    tab[i].hash = hash;
    tab[i].blk = (uint16_t)blk;
    tab[i].off = (uint16_t)off;
}

static struct t3_dh_slot *slots_new(uint32_t cap) {
    struct t3_dh_slot *tab = kmalloc(cap * sizeof *tab);
    if (tab) for (uint32_t i = 0; i < cap; i++) tab[i].off = DH_EMPTY;
    return tab;
}

static uint32_t cap_for(uint32_t count) {
    uint32_t cap = DH_MIN_CAP;
    while (cap < count * 2u) cap <<= 1;   // at most half full when built or grown
    return cap;
}

// Rehash into a table twice the size. 0: refused, and the caller drops
// the index rather than run it fuller than a probe can stand.
static int grow_slots(struct t3_state *sbi, struct t3_dirhash *dh) {
    uint32_t ncap = dh->cap * 2u;
    uint32_t ncharge = charge_for(ncap, dh->room_cap);
    if (!budget_take(sbi, dh, ncharge - dh->charged)) return 0;
    struct t3_dh_slot *tab = slots_new(ncap);
    if (!tab) { __atomic_sub_fetch(&g_dh_charged, ncharge - dh->charged, __ATOMIC_RELAXED); return 0; }
    heap_track_ignore(tab);
    for (uint32_t i = 0; i < dh->cap; i++)
        if (dh->slot[i].off != DH_EMPTY) slot_put(tab, ncap, dh->slot[i].hash, dh->slot[i].blk, dh->slot[i].off);
    kfree(dh->slot);
    dh->slot = tab;
    dh->cap = ncap;
    dh->charged = ncharge;
    return 1;
}

// One more block's room. 0: refused (the caller drops the index).
static int grow_room(struct t3_state *sbi, struct t3_dirhash *dh, uint32_t nblk) {
    if (nblk <= dh->room_cap) return 1;
    uint32_t ncap = dh->room_cap ? dh->room_cap : 16u;
    while (ncap < nblk) ncap *= 2u;
    uint32_t ncharge = charge_for(dh->cap, ncap);
    if (!budget_take(sbi, dh, ncharge - dh->charged)) return 0;
    uint16_t *room = kmalloc(ncap * sizeof *room);
    if (!room) { __atomic_sub_fetch(&g_dh_charged, ncharge - dh->charged, __ATOMIC_RELAXED); return 0; }
    heap_track_ignore(room);
    for (uint32_t i = 0; i < ncap; i++) room[i] = i < dh->nblk ? dh->room[i] : 0;
    kfree(dh->room);
    dh->room = room;
    dh->room_cap = ncap;
    dh->charged = ncharge;
    return 1;
}

static struct t3_dirhash *find(struct t3_state *sbi, uint64_t dir_ino) {
    for (struct t3_dirhash *d = sbi->dh; d; d = d->next)
        if (d->dir == dir_ino) return d;
    return 0;
}

// Walk every block twice: once to count the names (so the table is sized
// and charged before anything is allocated), once to fill it.
static struct t3_dirhash *build(struct t3_state *sbi, uint64_t dir_ino, const struct t3_inode *dir,
                                uint8_t *scratch) {
    uint32_t nblk = t3_dir_blocks(dir->size);
    uint32_t room_cap = 16u;
    while (room_cap < nblk) room_cap *= 2u;
    // Not even the smallest table fits: refuse before the walk, or every
    // lookup over budget would walk the directory twice.
    uint32_t least = charge_for(DH_MIN_CAP, room_cap);
    if (!budget_take(sbi, 0, least)) return 0;
    __atomic_sub_fetch(&g_dh_charged, least, __ATOMIC_RELAXED);
    uint32_t count = 0;
    for (int pass = 0; pass < 2; pass++) {
        struct t3_dirhash *dh = 0;
        if (pass == 1) {
            uint32_t cap = cap_for(count);
            uint32_t charge = charge_for(cap, room_cap);
            if (!budget_take(sbi, 0, charge)) return 0;
            dh = kmalloc(sizeof *dh);
            struct t3_dh_slot *tab = dh ? slots_new(cap) : 0;
            uint16_t *room = tab ? kmalloc(room_cap * sizeof *room) : 0;
            if (!room) {
                __atomic_sub_fetch(&g_dh_charged, charge, __ATOMIC_RELAXED);
                kfree(tab);
                kfree(dh);
                return 0;
            }
            // The mount's index, not the lookup's that built it.
            heap_track_ignore(dh);
            heap_track_ignore(tab);
            heap_track_ignore(room);
            k_memset(dh, 0, sizeof *dh);
            dh->dir = dir_ino;
            dh->cap = cap;
            dh->slot = tab;
            dh->room = room;
            dh->room_cap = room_cap;
            dh->nblk = nblk;
            dh->charged = charge;
        }
        for (uint32_t b = 0; b < nblk; b++) {
            uint32_t blk;
            if (!t3_block_for_index(sbi, dir, b, &blk) || !blk || !t3_read_block(sbi, blk, scratch)) {
                if (dh) dh_free(dh);
                return 0;
            }
            uint32_t off = 0;
            while (off + 8 <= T3_BLOCK) {
                uint32_t e_ino = rd32(scratch + off);
                uint16_t rec_len = rd16(scratch + off + 4);
                uint8_t nl = scratch[off + 6];
                if (t3_dirent_bad(off, rec_len, nl)) break;
                if (e_ino && nl) {
                    if (!dh) count++;
                    else { slot_put(dh->slot, dh->cap, name_hash(scratch + off + 7, nl), b, off); dh->count++; }
                }
                off += rec_len;
            }
            if (dh) dh->room[b] = block_room(scratch);
        }
        if (dh) {
            dh->next = sbi->dh;
            sbi->dh = dh;
            return dh;
        }
    }
    return 0;
}

struct t3_dirhash *t3_dh_get(struct t3_state *sbi, uint64_t dir_ino, const struct t3_inode *dir,
                             int may_write, uint8_t *scratch) {
    uint32_t nblk = t3_dir_blocks(dir->size);
    struct t3_dirhash *dh = find(sbi, dir_ino);
    if (dh && dh->nblk != nblk) {
        // The directory grew without the index hearing of it (a grow whose
        // insert was then abandoned): not trustworthy for a miss.
        if (!may_write) return 0;
        unlink_and_free(sbi, dh);
        dh = 0;
    }
    if (!dh) {
        if (!may_write || nblk < T3_DH_MIN_BLOCKS) return 0;
        dh = build(sbi, dir_ino, dir, scratch);
        if (!dh) return 0;
    }
    if (may_write) dh->used = ++sbi->dh_tick;
    return dh;
}

int t3_dh_lookup(struct t3_state *sbi, struct t3_dirhash *dh, const struct t3_inode *dir,
                 const char *name, uint32_t len, int may_write, uint8_t *scratch,
                 uint64_t *out_ino, uint32_t *out_blk, uint32_t *out_off) {
    uint32_t hash = name_hash(name, len);
    uint32_t mask = dh->cap - 1;
    uint32_t have = 0xFFFFFFFFu;   // the block index in `scratch`
    for (uint32_t i = hash & mask, n = 0; dh->slot[i].off != DH_EMPTY && n < dh->cap; i = (i + 1) & mask, n++) {
        const struct t3_dh_slot *s = &dh->slot[i];
        if (s->hash != hash) continue;
        if (s->blk != have) {
            uint32_t blk;
            if (!t3_block_for_index(sbi, dir, s->blk, &blk) || !blk || !t3_read_block(sbi, blk, scratch))
                return -1;   // a read error: the scan reports it as before
            have = s->blk;
        }
        uint32_t off = s->off;
        uint32_t e_ino = off + 8 <= T3_BLOCK ? rd32(scratch + off) : 0;
        uint16_t rec_len = e_ino ? rd16(scratch + off + 4) : 0;
        uint8_t nl = e_ino ? scratch[off + 6] : 0;
        if (!e_ino || t3_dirent_bad(off, rec_len, nl) || name_hash(scratch + off + 7, nl) != hash) {
            // Not the name this slot was made for: the index is wrong.
            if (may_write) unlink_and_free(sbi, dh);
            return -1;
        }
        if (nl == len && k_memcmp(scratch + off + 7, name, len) == 0) {
            if (out_ino) *out_ino = e_ino;
            if (out_blk) *out_blk = s->blk;
            if (out_off) *out_off = off;
            return 1;
        }
        // Another name with the same hash: keep probing.
    }
    return 0;
}

void t3_dh_add(struct t3_state *sbi, uint64_t dir_ino, const char *name, uint32_t len,
               uint32_t blk, uint32_t off, const uint8_t *img) {
    struct t3_dirhash *dh = find(sbi, dir_ino);
    if (!dh) return;
    if (blk > dh->nblk || (blk == dh->nblk && !grow_room(sbi, dh, blk + 1)) ||
        ((dh->count + 1) * 4u > dh->cap * 3u && !grow_slots(sbi, dh))) {
        unlink_and_free(sbi, dh);   // cannot follow it: the next lookup rebuilds or scans
        return;
    }
    if (blk == dh->nblk) dh->nblk++;
    slot_put(dh->slot, dh->cap, name_hash(name, len), blk, off);
    dh->count++;
    dh->room[blk] = block_room(img);
}

// Linear probing's delete: shift back every later entry of the run that
// may now sit in front of its home slot, so no probe stops at the hole.
static void slot_delete(struct t3_dirhash *dh, uint32_t i) {
    uint32_t mask = dh->cap - 1, j = i;
    for (;;) {
        dh->slot[i].off = DH_EMPTY;
        for (;;) {
            j = (j + 1) & mask;
            if (dh->slot[j].off == DH_EMPTY) return;
            uint32_t home = dh->slot[j].hash & mask;
            int stays = i <= j ? (i < home && home <= j) : (i < home || home <= j);
            if (!stays) break;
        }
        dh->slot[i] = dh->slot[j];
        i = j;
    }
}

void t3_dh_remove(struct t3_state *sbi, uint64_t dir_ino, const char *name, uint32_t len,
                  uint32_t blk, uint32_t off, const uint8_t *img) {
    struct t3_dirhash *dh = find(sbi, dir_ino);
    if (!dh) return;
    uint32_t hash = name_hash(name, len), mask = dh->cap - 1;
    for (uint32_t i = hash & mask, n = 0; dh->slot[i].off != DH_EMPTY && n < dh->cap; i = (i + 1) & mask, n++) {
        if (dh->slot[i].hash == hash && dh->slot[i].blk == blk && dh->slot[i].off == off) {
            slot_delete(dh, i);
            dh->count--;
            if (blk < dh->nblk) dh->room[blk] = block_room(img);
            return;
        }
    }
    unlink_and_free(sbi, dh);   // it never had the name: it is wrong
}

void t3_dh_note_room(struct t3_dirhash *dh, uint32_t blk, const uint8_t *img) {
    if (blk < dh->nblk) dh->room[blk] = block_room(img);
}

uint32_t t3_dh_room(const struct t3_dirhash *dh, uint32_t blk) {
    return blk < dh->nblk ? dh->room[blk] : T3_DH_NO_ROOM_KNOWN;
}

void t3_dh_forget(struct t3_state *sbi, uint64_t dir_ino) {
    struct t3_dirhash *dh = find(sbi, dir_ino);
    if (dh) unlink_and_free(sbi, dh);
}

void t3_dh_drop_all(struct t3_state *sbi) {
    while (sbi->dh) unlink_and_free(sbi, sbi->dh);
}

uint32_t t3_dh_count(struct t3_state *sbi) {
    uint32_t n = 0;
    for (struct t3_dirhash *d = sbi->dh; d; d = d->next) n++;
    return n;
}

static int has_slot(const struct t3_dirhash *dh, const struct t3_dh_slot *s) {
    uint32_t mask = dh->cap - 1;
    for (uint32_t i = s->hash & mask, n = 0; dh->slot[i].off != DH_EMPTY && n < dh->cap; i = (i + 1) & mask, n++)
        if (dh->slot[i].hash == s->hash && dh->slot[i].blk == s->blk && dh->slot[i].off == s->off) return 1;
    return 0;
}

int t3_dh_check(struct t3_state *sbi, uint64_t dir_ino, uint8_t *scratch) {
    struct t3_dirhash *live = find(sbi, dir_ino);
    if (!live) return 1;
    struct t3_inode dir;
    if (!t3_read_inode(sbi, dir_ino, &dir)) return 0;
    // Built off the list, so find() keeps answering with the live one.
    struct t3_dirhash *saved = sbi->dh;
    sbi->dh = 0;
    struct t3_dirhash *fresh = build(sbi, dir_ino, &dir, scratch);
    sbi->dh = saved;
    if (!fresh) return 0;
    int ok = fresh->count == live->count && fresh->nblk == live->nblk;
    for (uint32_t b = 0; ok && b < fresh->nblk; b++) ok = fresh->room[b] == live->room[b];
    for (uint32_t i = 0; ok && i < fresh->cap; i++)
        if (fresh->slot[i].off != DH_EMPTY) ok = has_slot(live, &fresh->slot[i]);
    fresh->next = 0;
    dh_free(fresh);
    return ok;
}

uint32_t t3_dh_test_budget(uint32_t slots) { return klimit_test_set(&g_dh_lim, slots); }
