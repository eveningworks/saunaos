// KTESTs for the exFAT backend, on a RAM volume this file formats with
// the backend's own format(). What a broken version would still pass is
// the reason for each: a round trip that crosses clusters and a sector
// boundary, a name outside ASCII (UTF-8 here, UTF-16 on the disk), the
// zeros past ValidDataLength, a NoFatChain file forced onto a chain, and
// the backend's own check finding no cluster leaked or claimed twice
// after all of it. The host's fsck.exfat judges the same code on a real
// image: tools/hostchecks/exfat_hostcheck.py.
#include "ktest.h"
#include "errno.h"
#include "exfat.h"
#include "fs.h"
#include "block.h"
#include "heap.h"
#include "string.h"
#include "mount.h"
#include "exfat_internal.h"   // the corrupt-volume tests reach inside
#include "kfmt.h"
#include "power_cut_test.h"

#define EX_SECTORS (64u * 2048u)   // 64 MiB: 4 KiB clusters
static uint8_t *g_img;
static uint32_t g_reads;   // device reads, for a walk that must stop early

static uint32_t g_secs = EX_SECTORS;   // the volume's size, inside g_img
static int g_cut = -1, g_refuse;       // power_cut_test.h's: writes left before the cut, the write refused

static uint64_t ex_count(const struct block_device *self) { (void)self; return g_secs; }
static int ex_read(const struct block_device *self, uint64_t lba, int count, void *buf) {
    (void)self;
    g_reads++;
    if (!g_img || count <= 0 || lba + (uint64_t)count > g_secs) return 0;
    k_memcpy(buf, g_img + lba * 512, (uint32_t)count * 512);
    return 1;
}
static int ex_write(const struct block_device *self, uint64_t lba, int count, const void *buf) {
    (void)self;
    if (!g_img || count <= 0 || lba + (uint64_t)count > g_secs) return 0;
    if (g_refuse && !--g_refuse) return 0;
    if (g_cut == 0) return 1;
    if (g_cut > 0) g_cut--;
    k_memcpy(g_img + lba * 512, buf, (uint32_t)count * 512);
    return 1;
}
static int ex_xfer(const struct block_device *self) { (void)self; return 128; }

static const struct block_device EX_DEV = {
    .name = "extest",
    .sector_count = ex_count,
    .read_sectors = ex_read,
    .write_sectors = ex_write,
    .max_sectors_per_xfer = ex_xfer,
};

static const struct fs_ops *F(void) { return &exfat_ops; }
static struct fs_scratch g_sc;
#define ST g_sc.st

// Formatted and mounted, or 0 (a SKIP: no 64 MiB to spare).
static int fresh_sized(uint32_t sectors) {
    if (!g_img) g_img = kmalloc(EX_SECTORS * 512u);
    if (!g_img) return 0;
    g_secs = sectors;
    k_memset(g_img, 0xA5, (size_t)sectors * 512u);   // not zeros: an unwritten byte must not pass for one
    if (!mount_scratch_begin(F(), &g_sc)) return 0;
    if (!F()->format(ST, &EX_DEV) || F()->probe(ST, &EX_DEV) != 1 || F()->init(ST, &EX_DEV, 0) != 1) {
        mount_scratch_end(&g_sc);
        return 0;
    }
    return 1;
}

static int fresh(void) { return fresh_sized(EX_SECTORS); }

static void done(void) {
    F()->umount(ST, &EX_DEV);
    mount_scratch_end(&g_sc);
}

static int clean(void) {
    struct fs_check_result r;
    k_memset(&r, 0, sizeof r);
    return F()->check(ST, 0, &r, 0) == 1 && r.leaked == 0 && r.double_allocated == 0;
}

static int no_double(void) {   // clusters lost to a cut are allowed
    struct fs_check_result r;
    k_memset(&r, 0, sizeof r);
    return F()->check(ST, 0, &r, 0) == 1 && !r.double_allocated && !r.referenced_but_free;
}

struct listing { int n, saw_dir, saw_name; };
static void count_cb(void *ctx, const char *name, uint32_t size, int is_dir) {
    struct listing *l = ctx;
    (void)size;
    l->n++;
    if (is_dir && k_strcmp(name, "Kansio") == 0) l->saw_dir = 1;
    if (k_strcmp(name, "Käyttäjä ÄÖ ž.txt") == 0) l->saw_name = 1;
}

KTEST("exfat", "formats, mounts empty, and its own check is clean") {
    if (!fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    struct listing l = { 0, 0, 0 };
    F()->list(ST, "/", count_cb, &l);
    uint64_t used = 0, total = 0;
    int du = F()->disk_usage(ST, &used, &total);
    int ok = clean();
    done();
    KTEST_ASSERT_EQ(l.n, 0);
    KTEST_ASSERT(du && total > 60ull << 20 && used < (1u << 20));
    KTEST_ASSERT(ok);
}

KTEST("exfat", "a file spanning clusters and sector edges reads back, and so does its name") {
    if (!fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    enum { N = 3 * 4096 + 777 };
    static uint8_t data[N], back[N];
    for (int i = 0; i < N; i++) data[i] = (uint8_t)(i * 7 + (i >> 9));
    const char *name = "/Käyttäjä ÄÖ ž.txt";
    int wrote = F()->write_range(ST, name, 0, data, N);
    // A second write at an unaligned offset across a sector and a cluster.
    static uint8_t patch[600];
    for (int i = 0; i < 600; i++) patch[i] = (uint8_t)(0xC0 + i);
    int patched = F()->write_range(ST, name, 4096 - 300, patch, 600);
    k_memcpy(data + 4096 - 300, patch, 600);
    uint32_t got = F()->read_range(ST, name, 0, back, N);
    uint64_t size = F()->size(ST, name);
    struct listing l = { 0, 0, 0 };
    F()->list(ST, "/", count_cb, &l);
    // Case-insensitively, through the volume's up-case table.
    int upper = F()->exists(ST, "/KÄYTTÄJÄ äö Ž.TXT");
    int ok = clean();
    done();
    KTEST_ASSERT(wrote && patched);
    KTEST_ASSERT_EQ(size, (uint64_t)N);
    KTEST_ASSERT_EQ(got, (uint32_t)N);
    KTEST_ASSERT(k_memcmp(data, back, N) == 0);
    KTEST_ASSERT(l.saw_name);
    KTEST_ASSERT(upper);
    KTEST_ASSERT(ok);
}

KTEST("exfat", "a write past the end leaves zeros in the gap, and truncate frees clusters") {
    if (!fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    static uint8_t buf[9000];
    int w1 = F()->write_range(ST, "/gap.bin", 0, "head", 4);
    int w2 = F()->write_range(ST, "/gap.bin", 8000, "tail", 4);
    uint32_t got = F()->read_range(ST, "/gap.bin", 0, buf, sizeof buf);
    int zeros = 1;
    for (int i = 4; i < 8000; i++) if (buf[i]) { zeros = 0; break; }
    uint64_t used_before = 0, used_after = 0;
    F()->disk_usage(ST, &used_before, 0);
    int t = F()->truncate(ST, "/gap.bin", 2);
    F()->disk_usage(ST, &used_after, 0);
    // Growing again: allocated, not written -- reads as zeros past the
    // valid length whatever the disk holds there.
    int g = F()->truncate(ST, "/gap.bin", 6000);
    uint32_t got2 = F()->read_range(ST, "/gap.bin", 0, buf, sizeof buf);
    int zeros2 = buf[0] == 'h' && buf[1] == 'e';
    for (int i = 2; i < 6000; i++) if (buf[i]) { zeros2 = 0; break; }
    int ok = clean();
    done();
    KTEST_ASSERT(w1 && w2);
    KTEST_ASSERT_EQ(got, 8004u);
    KTEST_ASSERT(k_memcmp(buf, "he", 2) == 0);
    KTEST_ASSERT(zeros);
    KTEST_ASSERT(t && used_after < used_before);
    KTEST_ASSERT(g && got2 == 6000u && zeros2);
    KTEST_ASSERT(ok);
}

KTEST("exfat", "directories nest, rename moves, delete frees, and a contiguous file can chain") {
    if (!fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    int m1 = F()->mkdir(ST, "/Kansio");
    int m2 = F()->mkdir(ST, "/Kansio/sub");
    int w = F()->write(ST, "/Kansio/sub/a.txt", "alpha", 0);
    // A contiguous file that cannot grow in place: another file is
    // written straight after it, so growing it forces a FAT chain.
    static uint8_t blk[4096];
    k_memset(blk, 'x', sizeof blk);
    int c1 = F()->write_range(ST, "/run.bin", 0, blk, sizeof blk);
    int c2 = F()->write_range(ST, "/after.bin", 0, blk, sizeof blk);
    k_memset(blk, 'y', sizeof blk);
    int c3 = F()->write_range(ST, "/run.bin", 4096, blk, sizeof blk);
    static uint8_t back[8192];
    uint32_t got = F()->read_range(ST, "/run.bin", 0, back, sizeof back);
    int run_ok = got == 8192 && back[0] == 'x' && back[4095] == 'x' && back[4096] == 'y' && back[8191] == 'y';
    int r = F()->rename(ST, "/Kansio/sub/a.txt", "/b.txt");
    char text[8] = { 0 };
    uint32_t tn = F()->read_range(ST, "/b.txt", 0, text, 7);
    int gone = !F()->exists(ST, "/Kansio/sub/a.txt");
    int rm_full = F()->del(ST, "/Kansio");            // not empty: refused
    int rm_sub = F()->del(ST, "/Kansio/sub");
    struct listing l = { 0, 0, 0 };
    F()->list(ST, "/", count_cb, &l);
    int ok = clean();
    done();
    KTEST_ASSERT(m1 && m2 && w);
    KTEST_ASSERT(c1 && c2 && c3 && run_ok);
    KTEST_ASSERT(r && tn == 5 && k_strcmp(text, "alpha") == 0 && gone);
    KTEST_ASSERT(!rm_full && rm_sub);
    KTEST_ASSERT(l.saw_dir);
    KTEST_ASSERT(ok);
}

KTEST("exfat", "set_mtime: an odd second in the past, a file and a folder, the set still whole") {
    if (!fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    F()->write(ST, "/a.txt", "a", 0);
    F()->mkdir(ST, "/d");
    struct fs_stat_info was, a, d, now;
    F()->stat(ST, "/a.txt", &was);
    int ra = F()->set_mtime(ST, "/a.txt", 1000000001ull, 0);   // 2001-09-09 01:46:41
    int rd = F()->set_mtime(ST, "/d", 1000000000ull, 0);
    int sa = F()->stat(ST, "/a.txt", &a), sd = F()->stat(ST, "/d", &d);
    int gone = F()->set_mtime(ST, "/nope", 1, 0), root = F()->set_mtime(ST, "/", 1, 0);
    int rn = F()->set_mtime(ST, "/a.txt", FS_MTIME_NOW, 0);
    F()->stat(ST, "/a.txt", &now);
    done();
    KTEST_ASSERT_EQ(ra, 0);
    KTEST_ASSERT_EQ(rd, 0);
    KTEST_ASSERT(sa && sd);   // a set whose checksum is wrong does not stat
    KTEST_ASSERT_EQ(a.modified, 1000000001ull);
    KTEST_ASSERT_EQ(a.created, was.created);
    KTEST_ASSERT_EQ(a.size, was.size);
    KTEST_ASSERT_EQ(d.modified, 1000000000ull);
    KTEST_ASSERT_EQ(gone, -ENOENT);
    KTEST_ASSERT_EQ(root, -ENOTSUP);
    KTEST_ASSERT(rn == 0 && now.modified >= was.modified);
}

KTEST("exfat", "a directory that outgrows its cluster keeps every name") {
    if (!fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    // 4 KiB holds 128 entries; a 30-letter name takes 4, so 60 files is two
    // clusters' worth -- the directory has to grow.
    int made = 0, found = 0;
    char p[64];
    F()->mkdir(ST, "/many");
    for (int i = 0; i < 60; i++) {
        k_strlcpy(p, "/many/a-rather-long-file-name-", sizeof p);
        int n = (int)k_strlen(p);
        p[n] = (char)('0' + i / 10); p[n + 1] = (char)('0' + i % 10); p[n + 2] = 0;
        made += F()->touch(ST, p);
    }
    for (int i = 0; i < 60; i++) {
        k_strlcpy(p, "/many/a-rather-long-file-name-", sizeof p);
        int n = (int)k_strlen(p);
        p[n] = (char)('0' + i / 10); p[n + 1] = (char)('0' + i % 10); p[n + 2] = 0;
        found += F()->exists(ST, p);
    }
    int ok = clean();
    done();
    KTEST_ASSERT_EQ(made, 60);
    KTEST_ASSERT_EQ(found, 60);
    KTEST_ASSERT(ok);
}

// ---- what a corrupt or crafted stick must not do ---------------------------
//
// automountd mounts a stick the moment it is plugged in, so these are the
// volumes nobody chose to trust. Each corrupts a fresh volume through the
// backend's own internals, then asks for an ordinary operation.

// Mounts the image as it is now, without formatting it.
static int remount(void) {
    if (!mount_scratch_begin(F(), &g_sc)) return 0;
    if (F()->probe(ST, &EX_DEV) != 1 || F()->init(ST, &EX_DEV, 0) != 1) {
        mount_scratch_end(&g_sc);
        return 0;
    }
    return 1;
}

KTEST("exfat", "a directory moved into itself under another case is refused") {
    if (!fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    F()->mkdir(ST, "/Photos");
    F()->mkdir(ST, "/Photos/x");
    F()->mkdir(ST, "/Empty");
    int r1 = F()->rename(ST, "/Photos", "/photos/old");
    int r2 = F()->rename(ST, "/Empty", "/EMPTY/inner");
    int still = F()->exists(ST, "/Photos/x") && F()->exists(ST, "/Empty");
    int ok = clean();
    done();
    KTEST_ASSERT(!r1 && !r2);
    KTEST_ASSERT(still);
    KTEST_ASSERT(ok);
}

KTEST("exfat", "a contiguous file whose length runs off the heap is refused, nothing freed") {
    if (!fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    static uint8_t blk[4096];
    k_memset(blk, 'z', sizeof blk);
    int w = F()->write_range(ST, "/f.bin", 0, blk, sizeof blk);
    struct exfat_state *x = ST;
    struct exf_node n;
    int found = exf_lookup(x, "/f.bin", &n) && n.s.nofat;
    // DataLength claims twice the volume: a delete would free past the bitmap.
    uint8_t set[3 * 32];
    for (int i = 0; found && i < 3; i++) found = exf_dir_entry(x, &n.loc.dir, n.loc.index + (uint32_t)i, set + i * 32);
    uint64_t huge = (uint64_t)x->cluster_count * x->cluster_bytes * 2;
    for (int i = 0; i < 8; i++) set[32 + 24 + i] = (uint8_t)(huge >> (8 * i));
    uint16_t sum = exf_set_checksum(set, 3);
    set[2] = (uint8_t)sum;
    set[3] = (uint8_t)(sum >> 8);
    int put = found && exf_dir_put_set(x, &n.loc.dir, n.loc.index, set, 3);
    uint64_t used0 = 0, used1 = 0, total = 0;
    F()->disk_usage(ST, &used0, &total);
    int del = F()->del(ST, "/f.bin");
    F()->disk_usage(ST, &used1, &total);
    done();
    KTEST_ASSERT(w && found && put);
    KTEST_ASSERT(!del);
    KTEST_ASSERT_EQ(used1, used0);
}

KTEST("exfat", "VolumeDirty: set by a write, kept when it came dirty, untouched by a read-only life") {
    if (!fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    F()->write(ST, "/a.txt", "a", 0);
    int dirty_while = (g_img[106] & 2) != 0;
    done();
    int clean_after = !(g_img[106] & 2);
    // Mounted and unmounted with nothing written: sector 0 is untouched.
    static uint8_t before[512];
    k_memcpy(before, g_img, 512);
    int m1 = remount();
    if (m1) { F()->exists(ST, "/a.txt"); done(); }
    int untouched = k_memcmp(before, g_img, 512) == 0;
    // Dirty on arrival: a write and a clean unmount leave it dirty.
    g_img[106] |= 2;
    int m2 = remount();
    if (m2) { F()->write(ST, "/b.txt", "b", 0); done(); }
    int kept = (g_img[106] & 2) != 0;
    KTEST_ASSERT(dirty_while && clean_after);
    KTEST_ASSERT(m1 && untouched);
    KTEST_ASSERT(m2 && kept);
}

KTEST("exfat", "a root whose cluster chain loops is walked to an end, not forever") {
    if (!fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    // Enough names that the root's first cluster holds no end marker, then
    // its chain pointed back at itself.
    char p[16];
    int made = 0;
    for (int i = 0; i < 45; i++) {
        k_strlcpy(p, "/f00", sizeof p);
        p[2] = (char)('0' + i / 10);
        p[3] = (char)('0' + i % 10);
        made += F()->touch(ST, p);
    }
    struct exfat_state *x = ST;
    int looped = exf_fat_set(x, x->root, x->root);
    g_reads = 0;
    int missing = F()->exists(ST, "/not-there");   // a full walk of the root
    struct listing l = { 0, 0, 0 };
    F()->list(ST, "/", count_cb, &l);
    uint32_t reads = g_reads;
    struct fs_check_result r;
    k_memset(&r, 0, sizeof r);
    int verdict = F()->check(ST, 0, &r, 0);
    done();
    KTEST_ASSERT_EQ(made, 45);
    KTEST_ASSERT(looped && !missing);
    KTEST_ASSERT(l.n >= 1);
    // THE LOOP IS SEEN, not walked until the heap runs out: going round
    // costs a read per sector for every cluster on the volume. Found,
    // both walks read the root's first cluster and the FAT, a few dozen.
    KTEST_ASSERT(reads < 256);
    // ...and fsck names it: a chain that reaches a cluster it holds.
    KTEST_ASSERT_EQ(verdict, 1);   // checked: what it found is in the counts
    KTEST_ASSERT(r.double_allocated > 0);
}

// ---- a power cut after every write of one operation (power_cut_test.h) ---

static int g_cut_up;   // the cut volume is mounted
static void cut_done(void) {
    if (g_cut_up) done();
    g_cut_up = 0;
}
static int cut_fresh(void) {   // 1 MiB: one is made for every cut
    cut_done();
    return g_cut_up = fresh_sized(2048);
}

// A short name's set is three entries and a sector holds sixteen, so each
// layout starts the names under test at another entry of a sector: with
// their File entry last in one, too, where no other entry of the set is.
static int cut_fill(int layout) {
    if (!F()->mkdir(ST, "/one") || !F()->mkdir(ST, "/two")) return 0;
    for (int i = 0; i < layout; i++) {
        char n[16];
        k_snprintf(n, sizeof n, "/fill%d", i);
        if (!F()->touch(ST, n)) return 0;
        k_snprintf(n, sizeof n, "/two/fill%d", i);
        if (!F()->touch(ST, n)) return 0;
    }
    return 1;
}

static void *cut_st(void) { return ST; }
static const struct cut_rig RIG = {
    .ops = &exfat_ops, .st = cut_st, .dev = &EX_DEV, .fresh = cut_fresh, .fill = cut_fill,
    .cut = &g_cut, .refuse = &g_refuse, .bytes = 5000, .layouts = 6,   // two clusters
};

KTEST("exfat", "a rename cut by a power loss at any write leaves the file whole") {
    static const struct cut_move MOVES[] = {
        { "/tmp", "/c12", 0, 0 },
        { "/tmp", "/a name long enough for five entries, and more than that, over a sector.txt", 0, 0 },
        { "/one/tmp", "/two/c12", 0, 0 },
        { "/dir", "/two/moved", 1, 0 },
    };
    if (!cut_fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    int bad = cut_renames(&RIG, MOVES, 4);
    cut_done();
    KTEST_ASSERT_EQ(bad, 0);
}

KTEST("exfat", "a replace cut by a power loss at any write leaves the old file or the new one") {
    static const struct cut_move MOVES[] = {
        { "/tmp", "/c12", 0, 0 },
        { "/one/tmp", "/two/c12", 0, 0 },
        { "/one/tmp", "/two/a name long enough for five entries, and more than that, over a sector.txt", 0, 0 },
    };
    if (!cut_fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    int bad = cut_replaces(&RIG, MOVES, 3);
    cut_done();
    KTEST_ASSERT_EQ(bad, 0);
}

KTEST("exfat", "a rename one refused write fails can be cleaned up after, and the file is whole") {
    if (!cut_fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    int failed = 0, bad = refuse_renames(&RIG, &failed);
    cut_done();
    KTEST_ASSERT(failed >= 8);
    KTEST_ASSERT_EQ(bad, 0);
}

KTEST("exfat", "a mkdir cut by a power loss at any write leaves no folder a file can land in") {
    if (!cut_fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    int bad = cut_mkdir(&RIG);
    cut_done();
    KTEST_ASSERT_EQ(bad, 0);
}

KTEST("exfat", "a delete, truncate or overwrite cut at any write leaves no name on freed clusters") {
    if (!cut_fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    int bad = cut_frees(&RIG);
    cut_done();
    KTEST_ASSERT_EQ(bad, 0);
}

KTEST("exfat", "a burst of files cut at any write leaves each one whole, empty or missing") {
    if (!cut_fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    int bad = cut_burst(&RIG);
    cut_done();
    KTEST_ASSERT_EQ(bad, 0);
}

KTEST("exfat", "a burst of deletes cut at any write leaves each file whole or gone") {
    if (!cut_fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    int bad = cut_deletes(&RIG);
    cut_done();
    KTEST_ASSERT_EQ(bad, 0);
}

KTEST("exfat", "on a full volume, a file in a deleted one's place is never mixed up with it") {
    if (!cut_fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    int bad = cut_full(&RIG);
    cut_done();
    KTEST_ASSERT_EQ(bad, 0);
}

// Two names in one directory sector change in one write: no cut shows both.
KTEST("exfat", "names in one directory sector are renamed and replaced in one write") {
    static const struct cut_move M = { "/tmp", "/c12", 0, 1 };
    if (!cut_fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    struct cut_rig one = RIG;
    one.layouts = 1;                       // entries 9 to 14: all in the first sector
    int bad = cut_replaces(&one, &M, 1);
    cut_done();
    KTEST_ASSERT_EQ(bad, 0);
}

// ANOTHER SYSTEM'S FILE whose File entry is the last in its sector: the
// checksum is in one sector and all it covers in the next, so rewriting it
// in place is two writes with no file between them. This driver places none
// so; `/f` is moved back onto such an entry here.
static int put_split(const char *path) {
    struct exfat_state *x = ST;
    struct exf_node n;
    if (!exf_lookup(x, path, &n)) return 0;
    uint8_t set[4 * 32];
    k_memset(set, 0, sizeof set);
    if (n.loc.index % 16 == 0)
        for (int i = 0; i < 3; i++)
            if (!exf_dir_entry(x, &n.loc.dir, n.loc.index + (uint32_t)i, set + i * 32)) return 0;
    if (n.loc.index % 16 == 0 && !exf_dir_put_set(x, &n.loc.dir, n.loc.index - 1, set, 4)) return 0;
    return exf_lookup(x, path, &n) && n.loc.index % 16 == 15;
}
static int split_setup(const struct cut_rig *rig, const struct cut_move *m) {
    return cut_put(rig, "/f", 2) && put_split("/f") && (!m || cut_put(rig, m->from, 1));
}
static int grow_act(const struct cut_rig *rig, const struct cut_move *m) { (void)m; return F()->write_range(ST, "/f", rig->bytes, "x", 1); }
static int grow_whole(const struct cut_rig *rig, const struct cut_move *m, int over) {
    (void)m;
    uint8_t first[2] = { 0, 0 }, now[2];
    uint32_t got = F()->read_range(ST, "/f", 0, first, 2);
    if (F()->size(ST, "/f") != rig->bytes + 1u && (over || cut_state(rig, "/f", 2) != 1)) return 0;
    return cut_put(rig, "/after", 3) && got == 2 && F()->read_range(ST, "/f", 0, now, 2) == 2 &&
           !k_memcmp(first, now, 2);
}
static int split_act(const struct cut_rig *rig, const struct cut_move *m) {
    (void)rig;
    return F()->rename_replace && F()->rename_replace(ST, m->from, m->to);
}
static int split_whole(const struct cut_rig *rig, const struct cut_move *m, int over) {
    if (!cut_put(rig, "/after", 3) || cut_state(rig, "/after", 3) != 1) return 0;
    int new = cut_state(rig, m->to, 1) == 1, old = cut_state(rig, m->to, 2) == 1;
    return over ? new && !F()->exists(ST, m->from) : new || (old && cut_state(rig, m->from, 1) == 1);
}
// After any cut in the move: the file deleted is gone, once, and the next
// file is not on clusters a second entry of that name still holds.
static int gone_whole(const struct cut_rig *rig, const struct cut_move *m, int over) {
    (void)m; (void)over;
    return F()->del(ST, "/f") && !F()->exists(ST, "/f") && cut_put(rig, "/after", 3) &&
           cut_state(rig, "/after", 3) == 1 && no_double();
}
static int split_fill(int layout) { (void)layout; return cut_fill(2); }   // the next set starts at 15 or 16

KTEST("exfat", "a file another system put across two sectors survives a cut in an update or a replace") {
    static const struct cut_case GROW = { "grow split", split_setup, grow_act, grow_whole };
    static const struct cut_case REPLACE = { "replace split", split_setup, split_act, split_whole };
    static const struct cut_case TWIN = { "delete after", split_setup, grow_act, gone_whole };
    static const struct cut_move M = { "/one/tmp", "/f", 0, 0 };
    if (!cut_fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    struct cut_rig rig = RIG;
    rig.layouts = 1;
    rig.fill = split_fill;
    int grow = cut_everywhere(&rig, &GROW, 0), replace = cut_everywhere(&rig, &REPLACE, &M),
        twin = cut_everywhere(&rig, &TWIN, 0);
    cut_done();
    KTEST_ASSERT_EQ(grow, 0);
    KTEST_ASSERT_EQ(replace, 0);
    KTEST_ASSERT_EQ(twin, 0);
}

static void spelled_cb(void *ctx, const char *name, uint32_t size, int is_dir) {
    (void)size; (void)is_dir;
    if (!k_strcmp(name, "ReadMe.Text")) *(int *)ctx = 1;
}

KTEST("exfat", "a replace frees the old file, keeps the name, and refuses a folder") {
    if (!cut_fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    if (!F()->rename_replace) { cut_done(); KTEST_ASSERT(!"no rename_replace"); }
    uint64_t before = 0, after = 0, total = 0;
    int spelled = 0, still = 0;
    int put = cut_put(&RIG, "/new", 1) && F()->disk_usage(ST, &before, &total) && cut_put(&RIG, "/ReadMe.Text", 2);
    int r = F()->rename_replace(ST, "/new", "/readme.text");
    int took = !F()->exists(ST, "/new") && cut_state(&RIG, "/ReadMe.Text", 1) == 1;
    F()->disk_usage(ST, &after, &total);
    F()->list(ST, "/", spelled_cb, &spelled);
    // The same file by another spelling is renamed, not freed under itself.
    int again = F()->rename_replace(ST, "/ReadMe.Text", "/README.TEXT") && cut_state(&RIG, "/readme.text", 1) == 1;
    F()->list(ST, "/", spelled_cb, &still);
    int dir = F()->mkdir(ST, "/dir");
    int refused = !F()->rename_replace(ST, "/dir", "/readme.text") && !F()->rename_replace(ST, "/readme.text", "/dir") &&
                  !F()->rename(ST, "/dir", "/readme.text");
    int kept = cut_state(&RIG, "/readme.text", 1) == 1, ok = clean();
    cut_done();
    KTEST_ASSERT(put && r && took);
    KTEST_ASSERT_EQ(after, before);
    KTEST_ASSERT(spelled && again && !still);
    KTEST_ASSERT(dir && refused && kept);
    KTEST_ASSERT(ok);
}

KTEST("exfat", "a folder renamed to its own name in another case stays, and is one entry with it") {
    if (!cut_fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    int spelled = 0;
    int made = F()->mkdir(ST, "/readme.text") && F()->mkdir(ST, "/other");
    int one = F()->same_entry(ST, "/readme.text", "/ReadMe.Text"), two = F()->same_entry(ST, "/other", "/ReadMe.Text");
    int r = F()->rename(ST, "/readme.text", "/ReadMe.Text"), taken = F()->rename(ST, "/other", "/README.text");
    F()->list(ST, "/", spelled_cb, &spelled);
    int there = F()->is_dir(ST, "/README.TEXT"), ok = clean();
    cut_done();
    KTEST_ASSERT(made && one && !two);
    KTEST_ASSERT(r && spelled && there && !taken);
    KTEST_ASSERT(ok);
}

KTEST("exfat", "a write at FS_OFFSET_END appends, which is every O_APPEND write") {
    if (!cut_fresh()) KTEST_SKIP("no 64 MiB for a test volume");
    char got[16] = { 0 };
    int w = F()->write_range(ST, "/log", FS_OFFSET_END, "one,", 4) && F()->write_range(ST, "/log", FS_OFFSET_END, "two", 3);
    uint32_t n = F()->read_range(ST, "/log", 0, got, sizeof got - 1);
    int ok = clean();
    cut_done();
    KTEST_ASSERT(w);
    KTEST_ASSERT_EQ(n, 7u);
    KTEST_ASSERT(!k_strcmp(got, "one,two"));
    KTEST_ASSERT(ok);
}
