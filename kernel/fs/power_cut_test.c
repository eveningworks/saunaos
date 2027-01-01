// See power_cut_test.h. No KTEST of its own: a backend's test file brings
// the volume.
#include "power_cut_test.h"
#include "block.h"
#include "heap.h"
#include "kfmt.h"
#include "klog.h"
#include "string.h"

#define F()  (rig->ops)
#define ST   (rig->st())

static uint8_t cut_byte(int v, uint32_t i) { return (uint8_t)(1u + ((uint32_t)v * 83u + i * 7u + i / 512u * 31u) % 251u); }

int cut_state(const struct cut_rig *rig, const char *path, int v) {
    uint8_t got[64];
    if (!F()->exists(ST, path)) return 0;
    if (F()->size(ST, path) != rig->bytes) return -1;
    for (uint32_t off = 0; off < rig->bytes; off += sizeof got) {
        uint32_t want = rig->bytes - off < sizeof got ? rig->bytes - off : (uint32_t)sizeof got;
        if (F()->read_range(ST, path, off, got, want) != want) return -1;
        for (uint32_t i = 0; i < want; i++) if (got[i] != cut_byte(v, off + i)) return -1;
    }
    return 1;
}

int cut_put(const struct cut_rig *rig, const char *path, int v) {
    uint8_t *b = kmalloc(rig->bytes);
    if (!b) return 0;
    for (uint32_t i = 0; i < rig->bytes; i++) b[i] = cut_byte(v, i);
    int ok = F()->write_range(ST, path, 0, b, rig->bytes);
    kfree(b);
    return ok;
}

static int synced(const struct cut_rig *rig) { return !F()->sync || F()->sync(ST); }

// The volume of one round: the set-up done and on the disk. The backends
// look only at `removable`, so a stick is the same device said to be one.
static struct block_device g_stick;   // static: the volume stays mounted on it

static const struct block_device *round_begin(const struct cut_rig *rig, int stick, int layout) {
    const struct block_device *dev = stick ? &g_stick : rig->dev;
    g_stick = *rig->dev;
    g_stick.removable = 1;
    if (!rig->fresh()) return 0;
    F()->umount(ST, rig->dev);
    return F()->init(ST, dev, 0) == 1 && rig->fill(layout) ? dev : 0;
}

int cut_everywhere(const struct cut_rig *rig, const struct cut_case *c, const struct cut_move *m) {
    int bad = 0;
    for (int k = 0; k < rig->layouts * (1 + rig->stick_too); k++) {
        int layout = k % rig->layouts, stick = k / rig->layouts, over = 0;
        for (int cut = 0; !over; cut++) {
            const struct block_device *dev = cut < 64 ? round_begin(rig, stick, layout) : 0;
            if (!dev || !c->setup(rig, m) || !synced(rig)) {
                klog_printf("cut: %s, layout %d, %d writes: no set-up\n", c->what, layout, cut);
                return bad + 1;
            }
            *rig->cut = cut;
            int done = c->act(rig, m) && synced(rig);
            over = *rig->cut != 0;
            *rig->cut = 0;                   // what the unmount would write is lost too
            F()->umount(ST, dev);
            *rig->cut = -1;
            // One the cut landed in may fail -- it reads back what was lost.
            if (F()->init(ST, dev, 0) == 1 && (done || !over) && c->whole(rig, m, over)) continue;
            klog_printf("cut: %s %s, layout %d, removable %d, after %d writes: not whole\n",
                        F()->name, m ? m->to : c->what, layout, stick, cut);
            bad++;
        }
    }
    return bad;
}

static int cut_moves(const struct cut_rig *rig, const struct cut_case *c, const struct cut_move *m, int n) {
    int bad = 0;
    for (int i = 0; i < n; i++) bad += cut_everywhere(rig, c, &m[i]);
    return bad;
}

// ---- rename ----------------------------------------------------------------

static const char *move_file(const struct cut_move *m, const char *name, char *buf, size_t cap) {
    k_snprintf(buf, cap, "%s%s", name, m->dir ? "/leaf" : "");
    return buf;
}
static int move_setup(const struct cut_rig *rig, const struct cut_move *m) {
    char at[80];
    return (!m->dir || F()->mkdir(ST, m->from)) && cut_put(rig, move_file(m, m->from, at, sizeof at), 1);
}
static int move_act(const struct cut_rig *rig, const struct cut_move *m) { return F()->rename(ST, m->from, m->to); }
static int move_whole(const struct cut_rig *rig, const struct cut_move *m, int over) {
    char at[80];
    int from = F()->exists(ST, m->from), to = F()->exists(ST, m->to);
    if (from && cut_state(rig, move_file(m, m->from, at, sizeof at), 1) != 1) return 0;
    if (to && cut_state(rig, move_file(m, m->to, at, sizeof at), 1) != 1) return 0;
    if (from && to && m->one_write) return 0;
    return over ? to && !from : to || from;
}

int cut_renames(const struct cut_rig *rig, const struct cut_move *m, int n) {
    static const struct cut_case C = { "rename", move_setup, move_act, move_whole };
    return cut_moves(rig, &C, m, n);
}

// ---- replace ---------------------------------------------------------------

// `to` is there already: at every cut it is the old file or the new one,
// whole -- and still is once another file has taken what was freed.
static int replace_setup(const struct cut_rig *rig, const struct cut_move *m) {
    return cut_put(rig, m->to, 2) && cut_put(rig, m->from, 1);
}
static int replace_act(const struct cut_rig *rig, const struct cut_move *m) {
    return F()->rename_replace && F()->rename_replace(ST, m->from, m->to);
}
static int replace_whole(const struct cut_rig *rig, const struct cut_move *m, int over) {
    if (!cut_put(rig, "/after", 3) || cut_state(rig, "/after", 3) != 1) return 0;
    int from = cut_state(rig, m->from, 1), old = cut_state(rig, m->to, 2) == 1, new = cut_state(rig, m->to, 1) == 1;
    if (from < 0 || !(old || new) || (old && !from)) return 0;
    if (from && new && m->one_write) return 0;
    return !over || (new && !from);
}

int cut_replaces(const struct cut_rig *rig, const struct cut_move *m, int n) {
    static const struct cut_case C = { "replace", replace_setup, replace_act, replace_whole };
    return cut_moves(rig, &C, m, n);
}

// THE CALLER OF A FAILED REPLACE DELETES ITS TEMPORARY FILE, as every
// write-new-then-rename program does. The file it meant to replace must
// not be on the clusters that frees.
int refuse_renames(const struct cut_rig *rig, int *failed) {
    static const struct cut_move MOVES[] = { { "/tmp", "/c12", 0, 0 }, { "/one/tmp", "/two/c12", 0, 0 } };
    int bad = 0;
    for (int k = 0; k < 8 * rig->layouts; k++) {   // a stick or not, one folder or two, over a file or not
        const struct cut_move *m = &MOVES[k >> 1 & 1];
        int over = 0, replace = k >> 2 & 1, stick = k & 1;
        if (stick && !rig->stick_too) continue;
        for (int n = 1; !over; n++) {
            if (n == 64 || !round_begin(rig, stick, k / 8) || !move_setup(rig, m) ||
                (replace && !cut_put(rig, m->to, 2)) || !synced(rig)) { bad++; break; }
            *rig->refuse = n;
            int ok = replace ? replace_act(rig, m) : move_act(rig, m);
            over = *rig->refuse != 0;
            *rig->refuse = 0;
            *failed += !ok;
            int was = bad, tmp = F()->exists(ST, m->from);
            if (tmp && !F()->del(ST, m->from)) bad++;
            // Mounted again, so the next file is given what was just freed.
            F()->umount(ST, stick ? &g_stick : rig->dev);
            if (F()->init(ST, stick ? &g_stick : rig->dev, 0) != 1) { bad++; break; }
            if (!cut_put(rig, "/after", 3) || cut_state(rig, "/after", 3) != 1) bad++;
            int new = cut_state(rig, m->to, 1), old = replace && cut_state(rig, m->to, 2) == 1;
            int there = F()->exists(ST, m->to);
            if (ok ? new != 1 : there && new != 1 && !old) bad++;
            if (!ok && !tmp && !there) bad++;   // both names gone
            if (over && !ok) bad++;             // nothing was refused
            if (bad != was)
                klog_printf("refuse: %s case %d, write %d: %s after rename said %d\n", F()->name, k, n, m->to, ok);
        }
    }
    return bad;
}

// ---- mkdir -----------------------------------------------------------------

// A folder on the disk before its cluster is marked used is a folder the
// next file is written over.
static int nothing(const struct cut_rig *rig, const struct cut_move *m) { (void)rig; (void)m; return 1; }
static int mkdir_act(const struct cut_rig *rig, const struct cut_move *m) { (void)m; return F()->mkdir(ST, "/new"); }
static int mkdir_whole(const struct cut_rig *rig, const struct cut_move *m, int over) {
    (void)m;
    int there = F()->exists(ST, "/new");
    if (there ? !F()->is_dir(ST, "/new") : over) return 0;
    // The child first: the file then takes the next free cluster.
    if (there && !F()->touch(ST, "/new/child")) return 0;
    if (!cut_put(rig, "/after", 3) || cut_state(rig, "/after", 3) != 1) return 0;
    return !there || F()->exists(ST, "/new/child");
}

int cut_mkdir(const struct cut_rig *rig) {
    static const struct cut_case C = { "mkdir", nothing, mkdir_act, mkdir_whole };
    return cut_everywhere(rig, &C, 0);
}

// ---- what frees clusters ---------------------------------------------------

// CLUSTERS ARE FREED AFTER THE NAME HAS LET GO OF THEM ON THE DISK: the other
// way round, the next file is written into a file that still has its name.
// So `whole` writes one, and only then looks.
static int free_setup(const struct cut_rig *rig, const struct cut_move *m) { (void)m; return cut_put(rig, "/f", 1); }
static int del_act(const struct cut_rig *rig, const struct cut_move *m) { (void)m; return F()->del(ST, "/f"); }
static int empty_act(const struct cut_rig *rig, const struct cut_move *m) { (void)m; return F()->truncate(ST, "/f", 0); }
static int over_act(const struct cut_rig *rig, const struct cut_move *m) { (void)m; return F()->write(ST, "/f", "short", 0); }
static int free_whole(const struct cut_rig *rig, const struct cut_move *m, int over) {
    (void)m;
    if (!cut_put(rig, "/after", 3) || cut_state(rig, "/after", 3) != 1) return 0;
    uint64_t n = F()->exists(ST, "/f") ? F()->size(ST, "/f") : 0;
    return n == rig->bytes ? !over && cut_state(rig, "/f", 1) == 1 : n == 0 || n == 5;
}

int cut_frees(const struct cut_rig *rig) {
    static const struct cut_case CASES[] = {
        { "delete", free_setup, del_act, free_whole },
        { "truncate", free_setup, empty_act, free_whole },
        { "overwrite", free_setup, over_act, free_whole },
    };
    int bad = 0;
    for (int i = 0; i < 3; i++) bad += cut_everywhere(rig, &CASES[i], 0);
    return bad;
}

// ---- a burst ---------------------------------------------------------------

// A COPY OF MANY FILES WITH ONE SYNC AT ITS END, what a stick gets
// (vfs.c's owe()): at any cut a name is missing, empty or its whole file,
// and no two share a cluster -- a delete in the middle frees some.
static const char *const BURST[] = { "/b0", "/one/b1", "/b2", "/two/b3", "/one/b4", "/b5" };
enum { NBURST = sizeof BURST / sizeof BURST[0] };
static int burst_act(const struct cut_rig *rig, const struct cut_move *m) {
    (void)m;
    for (int i = 0; i < NBURST; i++) {
        if (i == 3 && !F()->del(ST, "/f")) return 0;
        if (!F()->touch(ST, BURST[i]) || !cut_put(rig, BURST[i], 4 + i)) return 0;
    }
    return 1;
}
static int burst_whole(const struct cut_rig *rig, const struct cut_move *m, int over) {
    (void)m;
    if (!cut_put(rig, "/after", 3) || cut_state(rig, "/after", 3) != 1) return 0;
    if (over ? F()->exists(ST, "/f") : cut_state(rig, "/f", 1) < 0) return 0;
    for (int i = 0; i < NBURST; i++) {
        int is = cut_state(rig, BURST[i], 4 + i);
        if (is != 1 && (over || (is < 0 && F()->size(ST, BURST[i]) != 0))) return 0;
    }
    return 1;
}

int cut_burst(const struct cut_rig *rig) {
    static const struct cut_case C = { "burst", free_setup, burst_act, burst_whole };
    return cut_everywhere(rig, &C, 0);
}

// A TREE DELETED WITH ONE SYNC AT ITS END: at any cut each name is gone or
// its whole file, also once other files have taken what was freed. One is
// written in the middle, which must not be given clusters whose name may
// still be on the disk.
static int deletes_setup(const struct cut_rig *rig, const struct cut_move *m) {
    (void)m;
    for (int i = 0; i < NBURST; i++) if (!cut_put(rig, BURST[i], 4 + i)) return 0;
    return F()->mkdir(ST, "/gone") && cut_put(rig, "/gone/f", 1);
}
static int deletes_act(const struct cut_rig *rig, const struct cut_move *m) {
    (void)m;
    for (int i = 0; i < NBURST; i++) {
        if (i == 3 && !cut_put(rig, "/mid", 2)) return 0;
        if (!F()->del(ST, BURST[i])) return 0;
    }
    return F()->del(ST, "/gone/f") && F()->del(ST, "/gone");
}
static int deletes_whole(const struct cut_rig *rig, const struct cut_move *m, int over) {
    (void)m;
    static const char *const AFTER[] = { "/after", "/after2", "/after3" };
    for (int i = 0; i < 3; i++) if (!cut_put(rig, AFTER[i], 20 + i)) return 0;
    for (int i = 0; i < 3; i++) if (cut_state(rig, AFTER[i], 20 + i) != 1) return 0;
    for (int i = 0; i < NBURST; i++) {
        int is = cut_state(rig, BURST[i], 4 + i);
        if (is < 0 || (is && over)) return 0;
    }
    if (F()->exists(ST, "/gone") && (over || cut_state(rig, "/gone/f", 1) < 0)) return 0;
    int mid = cut_state(rig, "/mid", 2);
    return mid == 1 || (!over && (mid == 0 || F()->size(ST, "/mid") == 0));
}

int cut_deletes(const struct cut_rig *rig) {
    static const struct cut_case C = { "deletes", deletes_setup, deletes_act, deletes_whole };
    return cut_everywhere(rig, &C, 0);
}

// A FULL VOLUME: the new file can only have the deleted one's clusters, so
// it asks for them before any sync -- and the old name must be off the disk
// by then. `/g` takes `/f`'s entry too: the folder needs no cluster.
static int full_setup(const struct cut_rig *rig, const struct cut_move *m) {
    (void)m;
    static uint8_t zeros[4096];
    uint64_t used = 0, total = 0, at = 0;
    if (!cut_put(rig, "/f", 1) || !F()->touch(ST, "/hog")) return 0;
    while (F()->disk_usage(ST, &used, &total) && used < total) {
        uint32_t n = total - used < sizeof zeros ? (uint32_t)(total - used) : (uint32_t)sizeof zeros;
        if (!F()->write_range(ST, "/hog", at, zeros, n)) return 0;
        at += n;
    }
    return at && used == total;
}
static int full_act(const struct cut_rig *rig, const struct cut_move *m) {
    (void)m;
    return F()->del(ST, "/f") && cut_put(rig, "/g", 2);
}
static int full_whole(const struct cut_rig *rig, const struct cut_move *m, int over) {
    (void)m;
    int f = cut_state(rig, "/f", 1), g = cut_state(rig, "/g", 2);
    if (over) return !f && g == 1;
    return f >= 0 && (g >= 0 || F()->size(ST, "/g") == 0);
}

int cut_full(const struct cut_rig *rig) {
    static const struct cut_case C = { "full", full_setup, full_act, full_whole };
    return cut_everywhere(rig, &C, 0);
}

// The sector a refused write was for may hold the names of files already
// reported done, and the FAT edits they need.
int refuse_burst(const struct cut_rig *rig) {
    int bad = 0;
    for (int n = 1, over = 0; !over; n++) {
        const struct block_device *dev = n < 64 ? round_begin(rig, 1, 0) : 0;
        if (!dev || !free_setup(rig, 0) || !synced(rig)) {
            klog_printf("refuse: burst, write %d: no set-up\n", n);
            return bad + 1;
        }
        int done[NBURST], was = bad;
        *rig->refuse = n;
        for (int i = 0; i < NBURST; i++) {
            if (i == 3) F()->del(ST, "/f");
            if (i == 5) F()->rename(ST, BURST[1], "/one/moved");   // beside b4, whose name waits with it
            done[i] = F()->touch(ST, BURST[i]) && cut_put(rig, BURST[i], 4 + i);
        }
        int refused = !synced(rig);          // the settle may be what it hits
        over = *rig->refuse != 0;
        *rig->refuse = 0;
        if (!synced(rig)) bad++;             // and the next one lands it all
        F()->umount(ST, dev);
        if (F()->init(ST, dev, 0) != 1 || !cut_put(rig, "/after", 3) || cut_state(rig, "/after", 3) != 1) bad++;
        else for (int i = 0; i < NBURST; i++)
            if (done[i] && cut_state(rig, BURST[i], 4 + i) != 1 &&
                !(i == 1 && cut_state(rig, "/one/moved", 4 + i) == 1)) bad++;
        if (bad != was)
            klog_printf("refuse: %s burst, write %d (at the sync: %d): %d not whole\n", F()->name, n, refused, bad - was);
    }
    return bad;
}
