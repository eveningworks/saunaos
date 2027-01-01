// Tests for the FAT32 backend (kernel/fs/fat32.c).
//
// THEY DRIVE THE BACKEND DIRECTLY, over a RAM volume of their own, not
// through fs_*. The suite runs inside a live kernel with a real root
// mounted and (usually) the real ESP mounted at /boot, so touching the
// active mount would swap it out from under everything else running --
// the same hazard ramfs_test.c and partition_test.c have, and the same
// answer: give the component under test its own device, and put the
// mount back afterwards.
//
// THE VOLUME IS 512 KiB, which is deliberately SMALL and deliberately
// not a round number of clusters. It is big enough for a file that
// spans hundreds of clusters and a directory that outgrows its first
// one -- which are the two places FAT's arithmetic is either right or
// silently truncating -- and small enough that kmalloc()'s contiguous
// allocation succeeds on a fragmented machine.
//
// FAT32 BELOW 65525 CLUSTERS IS OUT OF SPEC, and this volume is (976
// clusters): fat32_parse_bpb() tells FAT32 by its LAYOUT (no root entry
// count, a 32-bit FAT size), and only FAT12/16 by the count. Said here
// because the number will look wrong to anyone who knows the spec.
// FAT12/16 have their own tests (fat_small_test.c).
//
// WHAT A BROKEN VERSION WOULD STILL PASS, and therefore what these
// avoid: a single short file in the root directory works on almost any
// half-written FAT driver. The checks that discriminate are the LONG
// NAME (an LFN set written in the wrong order reads back reversed, and
// this driver shipped that for one build), the MULTI-CLUSTER pattern
// (address-derived, so two clusters aliasing to one is visible rather
// than reading back as the constant that was written), the DIRECTORY
// THAT OUTGROWS A CLUSTER, and PROBE-WHILE-MOUNTED.
#include "ktest.h"
#include "errno.h"
#include "fat32.h"
#include "fs_ident.h"
#include "fs.h"
#include "block.h"
#include "heap.h"
#include "string.h"
#include "kfmt.h"   // k_snprintf
#include "mount.h"  // mount_scratch_begin/end -- every test owns its own state
#include "power_cut_test.h"

#define TEST_SECTORS 1024u          // 512 KiB
#define TEST_BYTES   (TEST_SECTORS * 512u)

static uint8_t *g_img;

// The volume's SIZE, so a test can format a smaller one out of the same
// buffer. Geometry is a function of it, and one size in about sixty
// used to produce a volume this driver could not mount.
static uint32_t g_img_sectors = TEST_SECTORS;

static uint64_t img_sector_count(const struct block_device *self) { (void)self; return g_img_sectors; }

static int img_read(const struct block_device *self, uint64_t lba, int count, void *buf) { (void)self;
    if (!g_img || count <= 0) return 0;
    if ((uint64_t)lba + (uint64_t)count > g_img_sectors) return 0;
    k_memcpy(buf, g_img + (uint64_t)lba * 512, (uint32_t)count * 512);
    return 1;
}

// The writes the device still takes before its power goes, or -1 for no
// cut. A lost write reports success: the guest never learns of a cut.
static int g_cut = -1;
// The write that fails, counted from 1, or 0 for none: the disk refuses it
// and says so, then goes on working.
static int g_refuse;

static int img_write(const struct block_device *self, uint64_t lba, int count, const void *buf) { (void)self;
    if (!g_img || count <= 0) return 0;
    if ((uint64_t)lba + (uint64_t)count > g_img_sectors) return 0;
    if (g_refuse && !--g_refuse) return 0;
    if (g_cut == 0) return 1;
    if (g_cut > 0) g_cut--;
    k_memcpy(g_img + (uint64_t)lba * 512, buf, (uint32_t)count * 512);
    return 1;
}

static int img_max_xfer(const struct block_device *self) { (void)self; return 8; }

// NOT persistent and NO capabilities: a RAM device has nothing that can
// be lost independently of everything else, so claiming FLUSH would be
// claiming a barrier that means nothing. block.h's honesty rule.
static const struct block_device IMG_DEV = {
    .name = "fattest",
    .sector_count = img_sector_count,
    .read_sectors = img_read,
    .write_sectors = img_write,
    .max_sectors_per_xfer = img_max_xfer,
    .persistent = 0,
    .caps = 0,
    .flush = 0,
    .trim = 0,
};

// A SECOND image, for the two-volumes-at-once test. A separate device
// rather than a second window on the first: two mounts of one volume is
// a different (and refused) thing from two volumes.
static uint8_t *g_img2;

static uint64_t img2_sector_count(const struct block_device *self) { (void)self; return TEST_SECTORS; }

static int img2_read(const struct block_device *self, uint64_t lba, int count, void *buf) { (void)self;
    if (!g_img2 || count <= 0) return 0;
    if ((uint64_t)lba + (uint64_t)count > TEST_SECTORS) return 0;
    k_memcpy(buf, g_img2 + (uint64_t)lba * 512, (uint32_t)count * 512);
    return 1;
}

static int img2_write(const struct block_device *self, uint64_t lba, int count, const void *buf) { (void)self;
    if (!g_img2 || count <= 0) return 0;
    if ((uint64_t)lba + (uint64_t)count > TEST_SECTORS) return 0;
    k_memcpy(g_img2 + (uint64_t)lba * 512, buf, (uint32_t)count * 512);
    return 1;
}

static const struct block_device IMG2_DEV = {
    .name = "fattest2",
    .sector_count = img2_sector_count,
    .read_sectors = img2_read,
    .write_sectors = img2_write,
    .max_sectors_per_xfer = img_max_xfer,
    .persistent = 0,
    .caps = 0,
    .flush = 0,
    .trim = 0,
};

static const struct fs_ops *F(void) { return &fat32_ops; }

// The state every F()->op() below runs on, unless a test names another.
#define ST g_sc.st

// A fresh, formatted, mounted volume. Returns 0 if the image could not
// be allocated, which is a SKIP rather than a failure -- a fragmented
// heap is not a bug in this filesystem.
// EVERY TEST BELOW RUNS ON ITS OWN STATE, which is what a backend call
// outside vfs.c has to do now: the state a call is handed is what says
// which volume it means. This also retired what restore() used to
// have to do -- driving the backend directly no longer repoints the
// machine's real /boot at a RAM image, because it is not the same state.
static uint32_t g_first_bad;   // the size that failed, so a failure NAMES it
static struct fs_scratch g_sc;
static int g_have_sc;

static int fresh(void) {
    g_img_sectors = TEST_SECTORS;
    if (!g_img) g_img = kmalloc(TEST_BYTES);
    if (!g_img) return 0;
    k_memset(g_img, 0, TEST_BYTES);
    if (g_have_sc) { mount_scratch_end(&g_sc); g_have_sc = 0; }
    if (!mount_scratch_begin(F(), &g_sc)) return 0;
    g_have_sc = 1;
    if (!F()->format(ST, &IMG_DEV) || F()->init(ST, &IMG_DEV, 0) != 1) {
        mount_scratch_end(&g_sc);
        g_have_sc = 0;
        return 0;
    }
    return 1;
}

static void restore(void) {
    if (!g_have_sc) return;
    if (F()->umount) F()->umount(ST, &IMG_DEV);
    mount_scratch_end(&g_sc);
    g_have_sc = 0;
}

KTEST("fat32", "formats a volume, mounts it, and the root is an empty directory") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    KTEST_ASSERT(F()->is_dir(ST, "/"));
    KTEST_ASSERT(F()->exists(ST, "/"));
    KTEST_ASSERT(!F()->exists(ST, "/nothing"));

    uint64_t used = 1, total = 0;
    KTEST_ASSERT(F()->disk_usage(ST, &used, &total));
    // Exactly one cluster is in use on a fresh volume: the root
    // directory's. A driver that counted the reserved entries as data
    // (or forgot the root) reports 0 or 2 here.
    KTEST_ASSERT_EQ((int)(used / 512), 1);
    KTEST_ASSERT(total > 400 * 1024);
    restore();
}

KTEST("fat32", "a probe recognises what format() wrote, and refuses a blank volume") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    KTEST_ASSERT_EQ(F()->probe(ST, &IMG_DEV), 1);
    // A blank volume is "readable, but not mine" -- 0, never -1, which
    // vfs.c reads as "could not read at all" and refuses to touch.
    k_memset(g_img, 0, TEST_BYTES);
    KTEST_ASSERT_EQ(F()->probe(ST, &IMG_DEV), 0);
    // And wipe() must leave it in that state from a formatted one.
    KTEST_ASSERT(F()->format(ST, &IMG_DEV));
    KTEST_ASSERT_EQ(F()->probe(ST, &IMG_DEV), 1);
    // ...and the signature recogniser (Disks, `lsblk -f`) names it too.
    struct fs_ident id;
    KTEST_ASSERT(fs_ident(&IMG_DEV, &id) && !k_strcmp(id.type, "fat32"));
    KTEST_ASSERT(F()->wipe(ST, &IMG_DEV));
    KTEST_ASSERT_EQ(F()->probe(ST, &IMG_DEV), 0);
    restore();
}

// A VOLUME format() WRITES MUST BE ONE probe() ACCEPTS, at EVERY size.
// The FAT-size solver oscillated between two adjacent values for about
// one size in sixty and fell out on the smaller, leaving a FAT eight
// bytes short of the cluster count the layout implies -- a 64 MiB ESP
// formatted and then unmountable, found by an installer rather than by
// this file, whose only volume was 512 KiB.
KTEST("fat32", "every volume size format() accepts is one probe() accepts") {
    if (!g_img) g_img = kmalloc(TEST_BYTES);
    if (!g_img) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }

    struct fs_scratch sc;
    if (!mount_scratch_begin(F(), &sc)) { KTEST_SKIP("could not allocate a backend state"); }

    // Every size in the range, not a sampled one: the failures are two
    // adjacent sizes every ~130, so a stride would step over them.
    int checked = 0, bad = 0;
    for (uint32_t n = 128; n <= TEST_SECTORS; n++) {
        g_img_sectors = n;
        k_memset(g_img, 0, (uint32_t)n * 512);
        if (!F()->format(sc.st, &IMG_DEV)) continue;   // "too small" is a legitimate refusal
        checked++;
        if (F()->probe(sc.st, &IMG_DEV) != 1) { bad++; if (bad == 1) g_first_bad = n; }
    }
    g_img_sectors = TEST_SECTORS;
    mount_scratch_end(&sc);

    KTEST_ASSERT(checked > 800);   // the fixture reached the code
    KTEST_ASSERT_EQ(bad, 0);
    KTEST_ASSERT_EQ((int)g_first_bad, 0);
}

KTEST("fat32", "a short-named file is written, read back and deleted") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    KTEST_ASSERT(F()->write(ST, "/hello.txt", "fat32", 0));
    KTEST_ASSERT(F()->exists(ST, "/hello.txt"));
    KTEST_ASSERT(!F()->is_dir(ST, "/hello.txt"));
    KTEST_ASSERT_EQ((int)F()->size(ST, "/hello.txt"), 5);

    char buf[16];
    k_memset(buf, 0, sizeof buf);
    KTEST_ASSERT_EQ((int)F()->read_range(ST, "/hello.txt", 0, buf, sizeof buf), 5);
    KTEST_ASSERT_EQ(k_strcmp(buf, "fat32"), 0);

    KTEST_ASSERT(F()->del(ST, "/hello.txt"));
    KTEST_ASSERT(!F()->exists(ST, "/hello.txt"));
    restore();
}

KTEST("fat32", "set_mtime: a date in the past, to two seconds, and nothing else of the entry") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    KTEST_ASSERT(F()->write(ST, "/a long name.txt", "fat32", 0));
    KTEST_ASSERT(F()->mkdir(ST, "/d"));
    struct fs_stat_info was, a, d, now;
    KTEST_ASSERT(F()->stat(ST, "/a long name.txt", &was));
    KTEST_ASSERT_EQ(F()->set_mtime(ST, "/a long name.txt", 1000000001ull, 5), 0);   // 2001-09-09 01:46:41
    KTEST_ASSERT_EQ(F()->set_mtime(ST, "/d", 1000000000ull, 0), 0);
    KTEST_ASSERT(F()->stat(ST, "/a long name.txt", &a) && F()->stat(ST, "/d", &d));
    KTEST_ASSERT_EQ(a.modified, 1000000000ull);   // the even second below
    KTEST_ASSERT_EQ(d.modified, 1000000000ull);
    KTEST_ASSERT(a.created == was.created && a.size == was.size && a.ino == was.ino);
    KTEST_ASSERT_EQ(F()->set_mtime(ST, "/a long name.txt", 1, 0), 0);
    KTEST_ASSERT(F()->stat(ST, "/a long name.txt", &a));
    KTEST_ASSERT(a.modified >= 315532800ull && a.modified < 347155200ull);   // 1970 is before FAT's 1980
    KTEST_ASSERT_EQ(F()->set_mtime(ST, "/a long name.txt", FS_MTIME_NOW, 0), 0);
    KTEST_ASSERT(F()->stat(ST, "/a long name.txt", &now) && now.modified >= was.modified);
    KTEST_ASSERT_EQ(F()->set_mtime(ST, "/nope", 1, 0), -ENOENT);
    KTEST_ASSERT_EQ(F()->set_mtime(ST, "/", 1, 0), -ENOTSUP);
    restore();
}

// THE ONE A BROKEN LFN WRITER FAILS. The set is stored highest-index
// first on disk; writing it the other way round produces a name that
// reads back in 13-character blocks in reverse order -- which this
// driver did on its first build, and which a short name cannot show.
KTEST("fat32", "a long file name round-trips, and is not its 8.3 alias") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    const char *lname = "/a_very_long_filename_indeed.txt";
    KTEST_ASSERT(F()->write(ST, lname, "longname", 0));
    KTEST_ASSERT(F()->exists(ST, lname));
    KTEST_ASSERT_EQ((int)F()->size(ST, lname), 8);

    // The alias exists on disk and is NOT the name -- so a lookup that
    // silently fell back to the 8.3 entry would fail this, while a
    // lookup that found the long name passes both.
    KTEST_ASSERT(!F()->exists(ST, "/A_VERY~1.TXT"));

    // A SECOND long name sharing the first six characters must get a
    // different alias. Without the ~N collision search both entries
    // claim A_VERY~1.TXT and the second overwrites the first.
    KTEST_ASSERT(F()->write(ST, "/a_very_long_filename_second.txt", "two", 0));
    KTEST_ASSERT(F()->exists(ST, lname));
    KTEST_ASSERT(F()->exists(ST, "/a_very_long_filename_second.txt"));
    KTEST_ASSERT_EQ((int)F()->size(ST, lname), 8);
    restore();
}

static int img_has(const void *needle, uint32_t n) {
    for (uint32_t i = 0; i + n <= g_img_sectors * 512u; i++)
        if (!k_memcmp(g_img + i, needle, n)) return 1;
    return 0;
}

struct find_name { const char *want; int seen; };
static void find_name_cb(void *ctx, const char *name, uint32_t size, int is_dir) {
    (void)size; (void)is_dir;
    struct find_name *f = ctx;
    if (!k_strcmp(name, f->want)) f->seen = 1;
}

// UTF-8 here, UTF-16 on the disk, and Windows' alias: the HOST's view of
// the same names is tools/tests/sweep/fat32_test.py's.
KTEST("fat32", "a long name past ASCII is UTF-16 on the disk, with a '_' alias") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    KTEST_ASSERT(F()->write(ST, "/K\xc3\xa4se.txt", "cheese", 0));
    KTEST_ASSERT(F()->exists(ST, "/K\xc3\xa4se.txt"));
    // One '_' for the one character, and the long name's 'a-umlaut' as the
    // UTF-16 unit E4 00 -- not its two UTF-8 bytes, and not '?'.
    KTEST_ASSERT(img_has("K_SE~1  TXT", 11));
    KTEST_ASSERT(img_has("K\0\xe4\0s\0e\0", 8));
    // A character past the BMP is a surrogate pair, and lists back whole.
    const char *emoji = "/\xf0\x9f\x8d\xb5 tea.txt";            // U+1F375
    KTEST_ASSERT(F()->write(ST, emoji, "t", 0));
    KTEST_ASSERT(img_has("\x3c\xd8\x75\xdf", 4));
    struct find_name f = { emoji + 1, 0 };
    F()->list(ST, "/", find_name_cb, &f);
    KTEST_ASSERT(f.seen);
    // Invalid UTF-8 is refused rather than guessed at.
    KTEST_ASSERT(!F()->write(ST, "/K\xe4se.txt", "latin1", 0));
    restore();
}

// Multi-cluster, with an ADDRESS-DERIVED pattern: a constant fill
// cannot detect two file offsets mapping to one cluster, because both
// read back the constant and look perfect. /tests/memtest makes the
// same call for the same reason.
KTEST("fat32", "a file spanning hundreds of clusters reads back exactly") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    enum { N = 200 * 1024 };
    uint8_t *src = kmalloc(N);
    uint8_t *dst = kmalloc(N);
    if (!src || !dst) {
        if (src) kfree(src);
        if (dst) kfree(dst);
        restore();
        KTEST_SKIP("could not allocate the 200 KiB pattern buffers");
    }
    for (unsigned i = 0; i < N; i++) src[i] = (uint8_t)((i * 31u) ^ (i >> 11));

    KTEST_ASSERT(F()->touch(ST, "/big.bin"));
    KTEST_ASSERT(F()->write_range(ST, "/big.bin", 0, src, N));
    KTEST_ASSERT_EQ((int)F()->size(ST, "/big.bin"), N);

    k_memset(dst, 0, N);
    uint32_t got = 0;
    while (got < N) {
        uint32_t n = F()->read_range(ST, "/big.bin", got, dst + got, N - got);
        if (!n) break;
        got += n;
    }
    KTEST_ASSERT_EQ((int)got, N);
    KTEST_ASSERT_EQ(k_memcmp(src, dst, N), 0);

    // And deleting it gives the clusters back -- the free count is what
    // a leak would show up in.
    uint64_t used_before = 0, total = 0;
    F()->disk_usage(ST, &used_before, &total);
    KTEST_ASSERT(F()->del(ST, "/big.bin"));
    uint64_t used_after = 0;
    F()->disk_usage(ST, &used_after, &total);
    KTEST_ASSERT(used_after < used_before);
    KTEST_ASSERT_EQ((int)(used_after / 512), 1); // just the root again

    kfree(src);
    kfree(dst);
    restore();
}

KTEST("fat32", "truncate grows with zeroes and shrinks, and a hole is not stale data") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    // Leave a recognisable pattern on disk first, then delete it, so a
    // grown file landing on those clusters would read back somebody
    // else's bytes if the grow path did not zero them.
    uint8_t *junk = kmalloc(64 * 1024);
    if (!junk) { restore(); KTEST_SKIP("could not allocate the junk buffer"); }
    k_memset(junk, 0xAB, 64 * 1024);
    KTEST_ASSERT(F()->touch(ST, "/junk.bin"));
    KTEST_ASSERT(F()->write_range(ST, "/junk.bin", 0, junk, 64 * 1024));
    KTEST_ASSERT(F()->del(ST, "/junk.bin"));
    kfree(junk);

    KTEST_ASSERT(F()->write(ST, "/grow.txt", "abc", 0));
    KTEST_ASSERT(F()->truncate(ST, "/grow.txt", 40000));
    KTEST_ASSERT_EQ((int)F()->size(ST, "/grow.txt"), 40000);

    uint8_t probe[512];
    k_memset(probe, 0xFF, sizeof probe);
    KTEST_ASSERT_EQ((int)F()->read_range(ST, "/grow.txt", 30000, probe, sizeof probe), 512);
    for (unsigned i = 0; i < sizeof probe; i++) KTEST_ASSERT_EQ(probe[i], 0);

    // The first three bytes survive the grow.
    k_memset(probe, 0, 8);
    KTEST_ASSERT_EQ((int)F()->read_range(ST, "/grow.txt", 0, probe, 3), 3);
    KTEST_ASSERT_EQ(probe[0], 'a');

    KTEST_ASSERT(F()->truncate(ST, "/grow.txt", 3));
    KTEST_ASSERT_EQ((int)F()->size(ST, "/grow.txt"), 3);
    // Reading past the new end is EOF, not the bytes that are still
    // physically in the cluster.
    KTEST_ASSERT_EQ((int)F()->read_range(ST, "/grow.txt", 3, probe, 16), 0);

    KTEST_ASSERT(F()->truncate(ST, "/grow.txt", 0));
    KTEST_ASSERT_EQ((int)F()->size(ST, "/grow.txt"), 0);
    restore();
}

// THE OTHER HOLE: inside the LAST cluster, past EOF. A shrink leaves the
// old bytes there, and a file growing back over them -- by a write past
// the end or a truncate up -- must read zeros, not its own old data.
// Found by /tests/fstorture (a byte past an earlier write's end read 0x28).
KTEST("fat32", "growing over the last cluster's tail reads zeros, not the old bytes") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    uint8_t old[300], probe[300];
    k_memset(old, 0xCD, sizeof old);
    for (int grow_by_write = 0; grow_by_write < 2; grow_by_write++) {
        KTEST_ASSERT(F()->touch(ST, "/tail.bin"));
        KTEST_ASSERT(F()->write_range(ST, "/tail.bin", 0, old, sizeof old));
        KTEST_ASSERT(F()->truncate(ST, "/tail.bin", 10));
        if (grow_by_write) {
            uint8_t one = 0x11;
            KTEST_ASSERT(F()->write_range(ST, "/tail.bin", 250, &one, 1));
        } else {
            KTEST_ASSERT(F()->truncate(ST, "/tail.bin", 251));
        }
        KTEST_ASSERT_EQ((int)F()->read_range(ST, "/tail.bin", 0, probe, 251), 251);
        KTEST_ASSERT_EQ(probe[9], 0xCD);
        for (int i = 10; i < 250; i++) KTEST_ASSERT_EQ(probe[i], 0);
        KTEST_ASSERT(F()->del(ST, "/tail.bin"));
    }
    restore();
}

KTEST("fat32", "directories nest, refuse deletion while occupied, and survive a rename") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    KTEST_ASSERT(F()->mkdir(ST, "/a"));
    KTEST_ASSERT(F()->is_dir(ST, "/a"));
    KTEST_ASSERT(F()->mkdir(ST, "/a/b"));
    KTEST_ASSERT(F()->write(ST, "/a/b/leaf.txt", "deep", 0));
    KTEST_ASSERT_EQ((int)F()->size(ST, "/a/b/leaf.txt"), 4);

    // A non-empty directory is refused, which is fs.h's contract.
    KTEST_ASSERT(!F()->del(ST, "/a"));
    KTEST_ASSERT(!F()->del(ST, "/a/b"));

    // Moving a directory has to fix its `..`, or its children point at
    // a parent it no longer lives in. The check that sees it: the
    // subtree is still reachable by its new path.
    KTEST_ASSERT(F()->mkdir(ST, "/c"));
    KTEST_ASSERT(F()->rename(ST, "/a/b", "/c/moved"));
    KTEST_ASSERT(F()->is_dir(ST, "/c/moved"));
    KTEST_ASSERT(!F()->exists(ST, "/a/b"));
    KTEST_ASSERT_EQ((int)F()->size(ST, "/c/moved/leaf.txt"), 4);

    KTEST_ASSERT(F()->del(ST, "/a"));     // empty now
    restore();
}

// ---- a power cut after every write of one operation (power_cut_test.h) ---

// Twelve of a sector's sixteen entries, so a long name's set crosses into a
// directory sector that does not exist yet.
static int cut_fill(int layout) {
    (void)layout;
    if (!F()->mkdir(ST, "/one") || !F()->mkdir(ST, "/two")) return 0;
    for (int i = 0; i < 10; i++) {
        char n[16];
        k_snprintf(n, sizeof n, "/fill%d", i);
        if (!F()->touch(ST, n)) return 0;
    }
    return 1;
}

static void *cut_state_ptr(void) { return ST; }

// Three clusters a file: a chain to lose, not one entry.
static const struct cut_rig RIG = {
    .ops = &fat32_ops, .st = cut_state_ptr, .dev = &IMG_DEV, .fresh = fresh, .fill = cut_fill,
    .cut = &g_cut, .refuse = &g_refuse, .bytes = 1500, .layouts = 1, .stick_too = 1,
};

KTEST("fat32", "a rename cut by a power loss at any write leaves the file whole") {
    static const struct cut_move MOVES[] = {
        { "/tmp", "/c12", 0, 1 },
        { "/tmp", "/a name long enough for five entries, and more.txt", 0, 0 },   // grows the folder
        { "/one/tmp", "/two/c12", 0, 0 },
        { "/dir", "/two/moved", 1, 0 },
    };
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    int bad = cut_renames(&RIG, MOVES, 4);
    restore();
    KTEST_ASSERT_EQ(bad, 0);
}

KTEST("fat32", "a replace cut by a power loss at any write leaves the old file or the new one") {
    static const struct cut_move MOVES[] = {
        { "/tmp", "/c12", 0, 1 },
        { "/one/tmp", "/two/c12", 0, 0 },
        { "/one/tmp", "/two/a name long enough for five entries, and more.txt", 0, 0 },
    };
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    int bad = cut_replaces(&RIG, MOVES, 3);
    restore();
    KTEST_ASSERT_EQ(bad, 0);
}

KTEST("fat32", "a rename one refused write fails can be cleaned up after, and the file is whole") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    int failed = 0, bad = refuse_renames(&RIG, &failed);
    restore();
    KTEST_ASSERT(failed >= 8);
    KTEST_ASSERT_EQ(bad, 0);
}

// Two names on one chain: what a cut in an earlier rename left. Finishing it
// must not free the file.
KTEST("fat32", "a replace over a name already on the same clusters keeps the file") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    static const char *const FROM = "/one/tmp", *const TO = "/two/c12";
    int seen = 0, bad = 0;
    for (int cut = 0; cut < 16; cut++) {
        if (!fresh() || !cut_fill(0) || !cut_put(&RIG, TO, 2) || !cut_put(&RIG, FROM, 1)) { bad++; break; }
        g_cut = cut;
        (void)F()->rename_replace(ST, FROM, TO);
        g_cut = 0;
        F()->umount(ST, &IMG_DEV);
        g_cut = -1;
        if (F()->init(ST, &IMG_DEV, 0) != 1) { bad++; break; }
        if (cut_state(&RIG, FROM, 1) != 1 || cut_state(&RIG, TO, 1) != 1) continue;
        seen++;
        if (!F()->rename_replace(ST, FROM, TO) || !cut_put(&RIG, "/after", 3)) bad++;
        if (F()->exists(ST, FROM) || cut_state(&RIG, TO, 1) != 1) bad++;
    }
    restore();
    KTEST_ASSERT(seen > 0);
    KTEST_ASSERT_EQ(bad, 0);
}

static void spelled_cb(void *ctx, const char *name, uint32_t size, int is_dir) {
    (void)size; (void)is_dir;
    if (!k_strcmp(name, "ReadMe.Text")) *(int *)ctx = 1;
}

KTEST("fat32", "a replace frees the old file, keeps the name, and refuses a folder") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    uint64_t before = 0, after = 0, total = 0;
    KTEST_ASSERT(cut_put(&RIG, "/new", 1));
    KTEST_ASSERT(F()->disk_usage(ST, &before, &total));
    KTEST_ASSERT(cut_put(&RIG, "/ReadMe.Text", 2));
    KTEST_ASSERT(F()->rename_replace(ST, "/new", "/readme.text"));
    KTEST_ASSERT(!F()->exists(ST, "/new"));
    KTEST_ASSERT_EQ(cut_state(&RIG, "/ReadMe.Text", 1), 1);
    int spelled = 0;
    F()->list(ST, "/", spelled_cb, &spelled);
    KTEST_ASSERT(spelled);
    KTEST_ASSERT(F()->disk_usage(ST, &after, &total));
    KTEST_ASSERT_EQ((int)after, (int)before);
    // The same file by another spelling is renamed, not freed under itself.
    KTEST_ASSERT(F()->rename_replace(ST, "/ReadMe.Text", "/README.TEXT"));
    KTEST_ASSERT_EQ(cut_state(&RIG, "/readme.text", 1), 1);
    spelled = 0;
    F()->list(ST, "/", spelled_cb, &spelled);
    KTEST_ASSERT(!spelled);
    KTEST_ASSERT(F()->mkdir(ST, "/dir"));
    KTEST_ASSERT(!F()->rename_replace(ST, "/dir", "/readme.text"));
    KTEST_ASSERT(!F()->rename_replace(ST, "/readme.text", "/dir"));
    KTEST_ASSERT(!F()->rename(ST, "/dir", "/readme.text"));   // plain rename still refuses
    KTEST_ASSERT_EQ(cut_state(&RIG, "/readme.text", 1), 1);
    restore();
}

KTEST("fat32", "a folder renamed to its own name in another case stays, and is one entry with it") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    KTEST_ASSERT(F()->mkdir(ST, "/readme.text"));
    KTEST_ASSERT(F()->same_entry(ST, "/readme.text", "/ReadMe.Text"));
    KTEST_ASSERT(F()->rename(ST, "/readme.text", "/ReadMe.Text"));
    int spelled = 0;
    F()->list(ST, "/", spelled_cb, &spelled);
    KTEST_ASSERT(spelled && F()->is_dir(ST, "/README.TEXT"));
    KTEST_ASSERT(F()->mkdir(ST, "/other"));
    KTEST_ASSERT(!F()->same_entry(ST, "/other", "/ReadMe.Text"));
    KTEST_ASSERT(!F()->rename(ST, "/other", "/README.text"));   // another's name is still taken
    restore();
}

KTEST("fat32", "a folder is not moved into itself, under any spelling") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    KTEST_ASSERT(F()->mkdir(ST, "/Photos") && F()->mkdir(ST, "/Photos/x"));
    KTEST_ASSERT(cut_put(&RIG, "/Photos/x/f", 1));
    KTEST_ASSERT(!F()->rename(ST, "/Photos", "/Photos/old"));
    KTEST_ASSERT(!F()->rename(ST, "/Photos", "/photos/X/old"));
    KTEST_ASSERT_EQ(cut_state(&RIG, "/Photos/x/f", 1), 1);
    KTEST_ASSERT(F()->mkdir(ST, "/two"));
    KTEST_ASSERT(F()->rename(ST, "/Photos/x", "/two/x"));   // beside it is fine
    KTEST_ASSERT_EQ(cut_state(&RIG, "/two/x/f", 1), 1);
    restore();
}

KTEST("fat32", "a mkdir cut by a power loss at any write leaves no folder a file can land in") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    int bad = cut_mkdir(&RIG);
    restore();
    KTEST_ASSERT_EQ(bad, 0);
}

KTEST("fat32", "a delete, truncate or overwrite cut at any write leaves no name on freed clusters") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    int bad = cut_frees(&RIG);
    restore();
    KTEST_ASSERT_EQ(bad, 0);
}

KTEST("fat32", "a burst with any one write refused keeps every file it reported written") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    int bad = refuse_burst(&RIG);
    restore();
    KTEST_ASSERT_EQ(bad, 0);
}

// A file's odd bytes at its end go out with the sectors before them
// (write_with_tail()), which must never zero bytes that follow a write in
// the MIDDLE of a file: writes of every alignment, against a copy in memory.
KTEST("fat32", "writes of any offset and length read back as a copy in memory says") {
    enum { MOST = 24000 };
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    uint8_t *want = kzalloc(MOST), *b = kmalloc(MOST);
    int ok = want && b && F()->touch(ST, "/mix");
    uint32_t size = 0, seed = 12345;
    for (int i = 0; ok && i < 300; i++) {
        seed = seed * 1103515245u + 12345u;
        uint32_t off = (seed >> 8) % (size + 1);
        if (seed & 64) off &= ~511u;
        seed = seed * 1103515245u + 12345u;
        uint32_t len = 1 + (seed >> 8) % 6000;
        if (off + len > MOST) len = MOST - off;
        if (!len) continue;
        if (i % 40 == 39) {   // back to small, so files keep ending in odd places
            size = off < size ? off : size;
            ok = F()->truncate(ST, "/mix", size);
            k_memset(want + size, 0, MOST - size);
            continue;
        }
        for (uint32_t k = 0; k < len; k++) want[off + k] = (uint8_t)(i * 37 + k);
        ok = F()->write_range(ST, "/mix", off, want + off, len);
        if (off + len > size) size = off + len;
        ok = ok && F()->size(ST, "/mix") == size && F()->read_range(ST, "/mix", 0, b, size) == size &&
             k_memcmp(b, want, size) == 0;
        if (!ok) klog_printf("fat32: write %d, %u bytes at %u of %u, reads back wrong\n", i, len, off, size);
    }
    kfree(want);
    kfree(b);
    restore();
    KTEST_ASSERT(ok);
}

KTEST("fat32", "a burst of files cut at any write leaves each one whole, empty or missing") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    int bad = cut_burst(&RIG);
    restore();
    KTEST_ASSERT_EQ(bad, 0);
}

KTEST("fat32", "a burst of deletes cut at any write leaves each file whole or gone") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    int bad = cut_deletes(&RIG);
    restore();
    KTEST_ASSERT_EQ(bad, 0);
}

KTEST("fat32", "on a full volume, a file in a deleted one's place is never mixed up with it") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    int bad = cut_full(&RIG);
    restore();
    KTEST_ASSERT_EQ(bad, 0);
}

// What a delete lets go of on a stick is freed at the settle; until then it
// is free space to whoever asks, and to the file that needs the last of it.
KTEST("fat32", "a file deleted on a stick is free space at once") {
    static struct block_device stick;
    stick = IMG_DEV;
    stick.removable = 1;
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    F()->umount(ST, &IMG_DEV);
    int up = F()->init(ST, &stick, 0) == 1;
    uint64_t before = 0, after = 1, total = 0;
    int ok = up && F()->disk_usage(ST, &before, &total) && cut_put(&RIG, "/a", 1) && F()->del(ST, "/a") &&
             F()->disk_usage(ST, &after, &total);
    // Full to the last cluster, then one file gone and another in its place.
    char path[24];
    int n = 0;
    for (; ok && n < 2000; n++) {
        k_snprintf(path, sizeof path, "/full%d", n);
        if (!cut_put(&RIG, path, 1)) break;
    }
    if (ok) F()->del(ST, path);   // the one that did not fit
    ok = ok && n > 2 && F()->sync(ST) && F()->del(ST, "/full1");
    int took = ok && cut_put(&RIG, "/last", 5) && cut_state(&RIG, "/last", 5) == 1;
    int whole = ok && cut_state(&RIG, "/full0", 1) == 1 && cut_state(&RIG, "/full2", 1) == 1;
    F()->umount(ST, &stick);
    restore();
    KTEST_ASSERT(ok);
    KTEST_ASSERT_EQ((int)after, (int)before);
    KTEST_ASSERT(took);
    KTEST_ASSERT(whole);
}

// A directory OUTGROWING ITS FIRST CLUSTER. At 512-byte clusters that
// is 16 entries, and a long name costs four of them -- so twenty files
// is several clusters' worth. A driver that never extends a directory
// fails at the sixteenth entry; one that extends it but loses the chain
// fails on the read back.
KTEST("fat32", "a directory grows past one cluster and every entry survives") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    KTEST_ASSERT(F()->mkdir(ST, "/many"));
    char path[64];
    for (int i = 0; i < 20; i++) {
        k_snprintf(path, sizeof path, "/many/entry_number_%d_of_twenty.txt", i);
        KTEST_ASSERT(F()->write(ST, path, "x", 0));
    }
    for (int i = 0; i < 20; i++) {
        k_snprintf(path, sizeof path, "/many/entry_number_%d_of_twenty.txt", i);
        KTEST_ASSERT(F()->exists(ST, path));
        KTEST_ASSERT_EQ((int)F()->size(ST, path), 1);
    }
    // And they all go away again, leaving the directory deletable.
    for (int i = 0; i < 20; i++) {
        k_snprintf(path, sizeof path, "/many/entry_number_%d_of_twenty.txt", i);
        KTEST_ASSERT(F()->del(ST, path));
    }
    KTEST_ASSERT(F()->del(ST, "/many"));
    restore();
}

// THE BUG THIS DRIVER SHIPPED FOR ONE BOOT, in its own words: a probe
// is documented as side-effect-free, and both backends here record the
// device they were handed. Mounting /boot probes every backend against
// the ESP, so a TFS3 already serving `/` was repointed at partition 2
// and the root went silently empty. This asserts the FAT32 half of the
// same rule, which is the half a test can drive.
KTEST("fat32", "probing a second volume does not disturb the mounted one") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    KTEST_ASSERT(F()->write(ST, "/mounted.txt", "still here", 0));

    // A PROBE RUNS ON A SCRATCH STATE. That is mount.c's rule now
    // rather than a save/restore inside fat32_probe(), so this drives
    // it the way mount.c does: a second state, a probe on it, then back.
    const struct block_device *elsewhere = blk_root();
    if (elsewhere && elsewhere != &IMG_DEV) {
        struct fs_scratch sc;
        if (mount_scratch_begin(F(), &sc)) {
            F()->probe(sc.st, elsewhere);
            mount_scratch_end(&sc);   // puts this test's volume back
        }
    }

    // The mount is untouched.
    KTEST_ASSERT(F()->exists(ST, "/mounted.txt"));
    KTEST_ASSERT_EQ((int)F()->size(ST, "/mounted.txt"), 10);
    restore();
}

// TWO VOLUMES AT ONCE, which is what an installer needs and what
// max_mounts refused until per-mount state existed: the running
// system's ESP at /boot, and the target's. Driven at the backend here
// because a KTEST cannot conjure a second FAT partition; mount_test.c
// asserts the same property through the mount table.
KTEST("fat32", "two volumes are mounted at once and neither sees the other") {
    if (!fresh()) { KTEST_SKIP("could not allocate a 512 KiB test volume"); }
    void *first = g_sc.st;
    KTEST_ASSERT(F()->write(first, "/first.txt", "volume one", 0));

    uint8_t *img2 = kmalloc(TEST_BYTES);
    if (!img2) { restore(); KTEST_SKIP("could not allocate a second test volume"); }
    k_memset(img2, 0, TEST_BYTES);
    g_img2 = img2;

    struct fs_scratch sc2;
    if (!mount_scratch_begin(F(), &sc2)) {
        kfree(img2); g_img2 = 0; restore();
        KTEST_SKIP("could not allocate a second backend state");
    }
    void *second = sc2.st;
    int ok = F()->format(second, &IMG2_DEV) && F()->init(second, &IMG2_DEV, 0) == 1 &&
             F()->write(second, "/second.txt", "volume two, which is longer", 0);
    KTEST_ASSERT(ok);

    // Each state sees only its own volume -- alternate, so a stale
    // pointer cannot pass.
    KTEST_ASSERT(F()->exists(first, "/first.txt"));
    KTEST_ASSERT(!F()->exists(first, "/second.txt"));
    KTEST_ASSERT(F()->exists(second, "/second.txt"));
    KTEST_ASSERT(!F()->exists(second, "/first.txt"));
    KTEST_ASSERT_EQ((int)F()->size(first, "/first.txt"), 10);
    KTEST_ASSERT_EQ((int)F()->size(second, "/second.txt"), 27);

    if (F()->umount) F()->umount(second, &IMG2_DEV);
    mount_scratch_end(&sc2);
    kfree(img2);
    g_img2 = 0;

    restore();
}
