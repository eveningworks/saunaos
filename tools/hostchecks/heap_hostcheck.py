#!/usr/bin/env python3
"""Fuzz kernel/lib/heap_core.c on the HOST, with its own invariants checked.

WHAT IT CHECKS. heap_core.c is malloc for both rings, built here with the
host gcc and four hooks (mmap for memory, a pthread mutex for the lock).
A seeded random mix of kmalloc / krealloc / kfree over a few thousand
live blocks -- most small, some page-sized, a few hundreds of KiB -- with
every block filled with a pattern its slot owns:

  - every byte of every live block is still its pattern before it is
    touched again (an overlap or a lost realloc copy shows here),
  - krealloc keeps the first min(old, new) bytes,
  - every pointer is 16-aligned and kmalloc_size() covers the request,
  - heap_validate() -- the size-class free lists against the block list
    -- is 0 every 20 000 steps,
  - a block from kzalloc() is zero throughout, whatever was there before,
  - a heap with only scraps free does not take a region per request,
  - after freeing everything, nothing is counted as used.

It runs twice: plain, and with `heap debug` on (red-zones and poison,
the second layout every block can have). Then ring 3's slab front end,
userland/libs/libc/malloc.c, over the same heap: the same fuzz through
malloc/calloc/realloc/free, and four threads freeing each other's
blocks (the browser allocates on its fetch and decode threads).

WHY ON THE HOST. A KTEST runs a few thousand steps (kernel/mm/mm_test.c);
the bins took two wrong merges to get right, both found in the first
20 000 steps here and neither by a short run. Millions of steps take
seconds natively and minutes in a guest.

--netsurf PAGE builds the same allocator as an LD_PRELOAD malloc and
times the host's NetSurf (tools/fetch/netsurf_vendor.py's build) laying PAGE
out with it and with glibc: the measurement that found the old
first-fit walk quadratic (a Wikipedia article: 0.1 s against minutes).

  python3 tools/hostchecks/heap_hostcheck.py
  python3 tools/hostchecks/heap_hostcheck.py --steps 5000000 --seed 7
  python3 tools/hostchecks/heap_hostcheck.py --positive-control
  python3 tools/hostchecks/heap_hostcheck.py --netsurf data/tests/web/net.html

Every fuzz runs over three sources of memory (HEAP_RETURNS): 0, a break
that only grows, with somebody else's pieces in between; 1, the kernel's
side, where a region left wholly free goes back (munmap) and after freeing
everything at most the kept cushion may still be mapped; 2, ring 3's mix
of the two.

--positive-control builds broken copies and passes only if each is
caught: release() merging a freed block into its left neighbour BEFORE
listing it (the first bug the bins had), a region given back while a
block in it is still live, scraps counted as the kept cushion, and each of the four places that keep track of
the memory nobody has touched, which kzalloc() leaves uncleared.
"""

# heap_core.c (malloc for both rings) fuzzed natively with its free
# lists validated against its blocks; gcc only, like hash_host.
RUNNER = {
    "name": "heap_host",
    "covers": "the shared heap fuzzed, free lists validated",
    "parallel": True,
}

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
HERE = toolpath.TOOLS
REPO = os.path.dirname(HERE)
CORE = os.path.join(REPO, "kernel", "lib", "heap_core.c")
SLAB = os.path.join(REPO, "userland", "libs", "libc", "malloc.c")
API = os.path.join(REPO, "kernel", "include", "api")

HOOKS = r"""
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <pthread.h>
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
void heap_os_lock(void) { pthread_mutex_lock(&mu); }
void heap_os_unlock(void) { pthread_mutex_unlock(&mu); }
void heap_os_charge(int64_t bytes) { (void)bytes; }
int heap_os_should_fail_alloc(void) { return 0; }
void heap_os_report(const char *m) { fputs(m, stderr); }
static uint64_t mapped, regions;
uint64_t hooks_regions_taken(void) { return regions; }
uint64_t hooks_mapped_bytes(void) { return mapped; }
// HEAP_RETURNS: 0 = every region from a break that only grows, 1 = every
// region its own mapping (the kernel's side), 2 = ring 3's real mix, where
// 128 KiB and up is a mapping and the rest the break.
static int mode(void) { const char *e = getenv("HEAP_RETURNS"); return e ? *e - '0' : 0; }
int heap_os_zeroed(void) { return 1; }
#define BRK_BYTES (64ull << 30)
static uint8_t *brk_lo, *brk_at;
// Regions run on from each other, as sbrk's do -- except that now and then
// somebody else took some first, and wrote in it.
static void *from_break(uint64_t b) {
    static unsigned calls;
    if (!brk_lo) brk_lo = brk_at = mmap(0, BRK_BYTES, PROT_READ | PROT_WRITE,
                                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (brk_lo == MAP_FAILED) return 0;
    if (++calls % 16 == 0) { memset(brk_at, 0xEE, 4096); brk_at += 4096; }
    void *p = brk_at;
    brk_at += b;
    return brk_at <= brk_lo + BRK_BYTES ? p : 0;
}
void *heap_os_alloc(uint64_t b) {
    regions++;
    if (mode() == 0 || (mode() == 2 && b < 128 * 1024)) {
        void *r = from_break(b);
        if (r) mapped += b;
        return r;
    }
    void *p = mmap(0, b, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return 0;
    mapped += b;
    return p;
}
// A mapping goes back, and munmap makes one given back while still in use
// a crash rather than a quiet pass.
int heap_os_region_returnable(const void *r) {
    const uint8_t *p = r;
    return !(brk_lo && p >= brk_lo && p < brk_lo + BRK_BYTES);
}
void heap_os_free(void *r, uint64_t b) { munmap(r, b); mapped -= b; }
void k_memset(void *d, uint8_t c, size_t n) { memset(d, c, n); }
void k_memcpy(void *d, const void *s, size_t n) { memcpy(d, s, n); }
int k_snprintf(char *b, size_t n, const char *f, ...) {
    va_list a; va_start(a, f); int r = vsnprintf(b, n, f, a); va_end(a); return r;
}
"""

# The preload: ring 3's names over the same calls (userland/libs/libc/include/stdlib.h).
PRELOAD = r"""
#include <stddef.h>
#include <stdint.h>
#include <string.h>
void *kmalloc(size_t); void *kzalloc(size_t); void kfree(void *); void *krealloc(void *, size_t);
uint64_t kmalloc_size(const void *);
void *malloc(size_t n) { return kmalloc(n ? n : 1); }
void free(void *p) { if (p) kfree(p); }
void *calloc(size_t n, size_t s) { return kzalloc(n * s ? n * s : 1); }
void *realloc(void *p, size_t n) { return krealloc(p, n); }
void *memalign(size_t a, size_t n) { return a <= 16 ? kmalloc(n ? n : 1) : 0; }
void *aligned_alloc(size_t a, size_t n) { return memalign(a, n); }
int posix_memalign(void **r, size_t a, size_t n) { *r = memalign(a, n); return *r ? 0 : 12; }
size_t malloc_usable_size(void *p) { return kmalloc_size(p); }
"""

# Random sizes never end a block on the last byte of the untouched top, the
# one case where no split header moves kzalloc()'s mark: so, by hand. A
# first 64 KiB region holds a 48-byte header and 65488 bytes.
EXACT_END = r"""
    {
        enum { ALL = 65536 - 48 };
        unsigned char *p = kmalloc(16), *q = krealloc(p, ALL);
        if (!q || (q != p && !heap_set_debug_was)) { printf("FAIL the first region was not grown into\n"); return 1; }
        for (int k = 0; k < ALL; k++) q[k] = 0xAA;
        kfree(q);
        p = kzalloc(ALL);
        for (int k = 0; k < ALL; k++) if (p[k]) { printf("FAIL a zeroed block was not, grown to the end\n"); return 1; }
        kfree(p);
    }
"""

# A heap with plenty free and none of it in one piece: a request that only a
# new region can hold, made and freed over and over, must not take one from
# the platform every time. The kernel did, 25 times a program start.
SCRAPS = r"""
    {
        void *a[24], *b[24];
        for (int k = 0; k < 24; k++) { a[k] = kmalloc(30000); b[k] = kmalloc(30000); }
        for (int k = 0; k < 24; k++) kfree(a[k]);
        uint64_t was = hooks_regions_taken();
        for (int k = 0; k < 1000; k++) {
            void *p = kmalloc(40000), *q = kmalloc(50000);
            kfree(p); kfree(q);
        }
        if (!heap_set_debug_was && hooks_regions_taken() - was > 4) {
            printf("FAIL %d regions taken for 1000 rounds of the same two blocks\n", (int)(hooks_regions_taken() - was));
            return 1;
        }
        for (int k = 0; k < 24; k++) kfree(b[k]);
    }
"""

FUZZ = r"""
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
void *kmalloc(size_t); void kfree(void *); void *krealloc(void *, size_t);
void *kzalloc(size_t);
uint64_t kmalloc_size(const void *); uint64_t heap_used_bytes(void);
uint64_t heap_validate(void); uint64_t heap_violations(void); void heap_set_debug(int);
uint64_t hooks_mapped_bytes(void); uint64_t hooks_regions_taken(void);
#define N 4096
static unsigned char *ptr[N]; static size_t len[N]; static unsigned char tag[N];
static uint64_t rng; static int heap_set_debug_was;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }
static size_t rsize(void) {
    uint64_t r = rnd() % 100;
    return r < 70 ? 1 + rnd() % 256 : r < 95 ? 1 + rnd() % 8192 : 1 + rnd() % 300000;
}
static int intact(int i) {
    for (size_t k = 0; k < len[i]; k++) if (ptr[i][k] != (unsigned char)(tag[i] + k)) return 0;
    return 1;
}
static void fill(int i) { for (size_t k = 0; k < len[i]; k++) ptr[i][k] = (unsigned char)(tag[i] + k); }
int main(int argc, char **argv) {
    long steps = atol(argv[1]); rng = strtoull(argv[2], 0, 0) | 1; heap_set_debug(atoi(argv[3]));
    heap_set_debug_was = atoi(argv[3]);   // poisoned blocks never merge, so debug keeps regions
@EXACT_END@    for (long it = 0; it < steps; it++) {
        if (it % 20000 == 0 && heap_validate()) { printf("FAIL validate at step %ld\n", it); return 1; }
        int i = rnd() % N, op = rnd() % 3;
        if (ptr[i] && !intact(i)) { printf("FAIL block %d overwritten at step %ld\n", i, it); return 1; }
        if (!ptr[i] || op == 0) {
            if (ptr[i]) kfree(ptr[i]);
            len[i] = rsize(); tag[i] = (unsigned char)rnd();
            int zero = (int)(rnd() & 1);
            ptr[i] = zero ? kzalloc(len[i]) : kmalloc(len[i]);
            if (!ptr[i]) { printf("FAIL out of memory at step %ld\n", it); return 1; }
            for (size_t k = 0; zero && k < len[i]; k++)
                if (ptr[i][k]) { printf("FAIL a zeroed block was not, byte %zu of %zu at step %ld\n", k, len[i], it); return 1; }
            if (((uintptr_t)ptr[i] & 15) || kmalloc_size(ptr[i]) < len[i]) {
                printf("FAIL alignment or size at step %ld\n", it); return 1;
            }
            fill(i);
        } else if (op == 1) {
            size_t n = rsize(); unsigned char *q = krealloc(ptr[i], n);
            if (!q) { printf("FAIL realloc out of memory at step %ld\n", it); return 1; }
            for (size_t k = 0; k < (n < len[i] ? n : len[i]); k++)
                if (q[k] != (unsigned char)(tag[i] + k)) { printf("FAIL realloc lost data at step %ld\n", it); return 1; }
            ptr[i] = q; len[i] = n; fill(i);
        } else { kfree(ptr[i]); ptr[i] = 0; }
    }
    for (int i = 0; i < N; i++) if (ptr[i]) kfree(ptr[i]);
    unsigned long v = (unsigned long)heap_validate(), u = (unsigned long)heap_used_bytes();
    // Giving back: what is still mapped is at most the kept cushion
    // (256 KiB) plus the one small region kept on top of it.
    unsigned long m = (unsigned long)hooks_mapped_bytes();
    const char *ret = getenv("HEAP_RETURNS");
    int kept = ret && *ret == '1' && !heap_set_debug_was && m > 512 * 1024;
    printf("%s %ld steps, validate %lu, used after freeing all %lu, still mapped %lu KiB, violations %lu\n",
           v || u || kept ? "FAIL" : "ok", steps, v, u, m / 1024, (unsigned long)heap_violations());
    return v || u || kept;
}
""".replace("@EXACT_END@", EXACT_END + SCRAPS)

SLAB_FUZZ = FUZZ.replace(EXACT_END + SCRAPS, "").replace("kmalloc(len[i])", "malloc(len[i])") \
    .replace("kzalloc(len[i])", "calloc(1, len[i])") \
    .replace("krealloc(ptr[i], n)", "realloc(ptr[i], n)") \
    .replace("kfree(", "free(") \
    .replace("|| kmalloc_size(ptr[i]) < len[i]", "") \
    .replace("void *kmalloc(size_t); void free(void *); void *realloc(void *, size_t);",
             "void *malloc(size_t); void free(void *); void *realloc(void *, size_t);") \
    .replace("u = (unsigned long)heap_used_bytes()", "u = 0") \
    .replace("ret && *ret == '1' && ", "0 && ")

THREADS = r"""
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
uint64_t heap_validate(void);
#define Q 1024
static void *volatile handoff[Q];
static void *run(void *arg) {
    uint64_t x = (uintptr_t)arg * 0x9e3779b97f4a7c15ull + 1;
    void *mine[256] = {0}; unsigned char tag[256];
    for (long it = 0; it < 300000; it++) {
        x ^= x << 13; x ^= x >> 7; x ^= x << 17;
        int i = x % 256; size_t n = 1 + (x >> 20) % ((x & 0x300) ? 200 : 3000);
        if (mine[i]) {
            if (((unsigned char *)mine[i])[0] != tag[i]) { printf("FAIL a block changed under its owner\n"); exit(1); }
            free(__atomic_exchange_n(&handoff[(x >> 40) % Q], mine[i], __ATOMIC_ACQ_REL));
            mine[i] = 0;
        } else {
            mine[i] = (x & 1) ? malloc(n) : calloc(1, n);
            if (!mine[i]) { printf("FAIL out of memory\n"); exit(1); }
            tag[i] = (unsigned char)x; memset(mine[i], tag[i], n);
            if (x & 0x8000) { void *q = realloc(mine[i], n * 2); if (!q) exit(1); mine[i] = q; }
        }
    }
    for (int i = 0; i < 256; i++) free(mine[i]);
    return 0;
}
int main(void) {
    pthread_t t[4];
    for (long i = 0; i < 4; i++) pthread_create(&t[i], 0, run, (void *)(i + 1));
    for (int i = 0; i < 4; i++) pthread_join(t[i], 0);
    for (int i = 0; i < Q; i++) free(handoff[i]);
    unsigned long v = (unsigned long)heap_validate();
    printf("%s 4 threads x 300000 steps, validate %lu\n", v ? "FAIL" : "ok", v);
    return v != 0;
}
"""

# Two controls, each a past or plausible bug the checks must catch:
# a block merged into its left neighbour before it was ever listed (the
# first bug the bins had), and a region given back while a block in it
# is still live (giving back's own trap -- munmap turns it into a crash).
CONTROLS = {
    "merge-before-list": ("""    bin_insert(b);   // before the merge below, which takes `b` out again
    struct heap_block *p = b->prev;
    if (p && p->free == HEAP_FREE && may_absorb(p, b)) {
        bin_remove(p);
        try_merge_next(p);
        bin_insert(p);
        b = p;
    }""", """    struct heap_block *p = b->prev;
    if (p && p->free == HEAP_FREE && may_absorb(p, b)) {
        bin_remove(p);
        try_merge_next(p);
        b = p;
    }
    bin_insert(b);"""),
    "give-back-live-region": ("""    if (b->next && !starts_region(b->next)) return;
""", ""),
    # The old rule: any free memory counted as the cushion, scraps and all.
    "scraps-as-cushion": ("g_empty_bytes + bytes <= HEAP_KEEP_FREE_BYTES",
                          "g_total_bytes - g_used_bytes - b->size < HEAP_KEEP_FREE_BYTES"),
    # Each place that must move the mark kzalloc() trusts.
    "fresh-split-header": ("    fresh_used(rem + 1);\n", ""),
    "fresh-whole-block": ("    fresh_used(block_end(b));\n    b->free = HEAP_IN_USE;\n",
                          "    b->free = HEAP_IN_USE;\n"),
    "fresh-grown-in-place": ("            fresh_used(block_end(b));\n", ""),
    "fresh-region-header": ("            k_memset(b, 0, sizeof *b);\n", ""),
}


def gcc(*args):
    r = subprocess.run(["gcc", "-O2", "-fPIC", *args], capture_output=True, text=True)
    if r.returncode:
        sys.exit("heap_hostcheck: gcc failed:\n" + r.stderr)


def build(tmp, broken=None):
    core = CORE
    if broken:
        old, new = CONTROLS[broken]
        text = open(CORE).read()
        assert text.count(old) == 1, f"positive control {broken} could not find its code"
        core = os.path.join(tmp, "heap_core_broken.c")
        open(core, "w").write(text.replace(old, new))
    for name, src in (("hooks", HOOKS), ("preload", PRELOAD), ("fuzz", FUZZ)):
        open(os.path.join(tmp, name + ".c"), "w").write(src)
    obj = lambda n: os.path.join(tmp, n + ".o")
    gcc("-ffreestanding", "-I" + API, "-c", core, "-o", obj("heap_core"))
    gcc("-c", os.path.join(tmp, "hooks.c"), "-o", obj("hooks"))
    gcc("-c", os.path.join(tmp, "preload.c"), "-o", obj("preload"))
    fuzz = os.path.join(tmp, "fuzz")
    gcc(os.path.join(tmp, "fuzz.c"), obj("heap_core"), obj("hooks"), "-o", fuzz)
    lib = os.path.join(tmp, "libtoyheap.so")
    gcc("-shared", obj("heap_core"), obj("hooks"), obj("preload"), "-o", lib)
    # The slab, over the same heap: its includes stand in for ring 3's.
    inc = os.path.join(tmp, "inc")
    os.makedirs(os.path.join(inc, "rt"), exist_ok=True)
    shutil.copy(os.path.join(API, "heap.h"), inc)
    # The REAL ulock.h (its futex lock is what four threads contend on),
    # over Linux's futex for the two calls it makes.
    shutil.copy(os.path.join(REPO, "userland", "libs", "rt", "ulock.h"), os.path.join(inc, "rt"))
    open(os.path.join(inc, "rt", "sys.h"), "w").write(
        "#pragma once\n#include <sched.h>\n#include <stdint.h>\n#include <unistd.h>\n"
        "#include <sys/syscall.h>\n#include <linux/futex.h>\n"
        "static inline void sys_yield(void) { sched_yield(); }\n"
        "static inline int sys_futex_wait(volatile uint32_t *w, uint32_t v, int ms) {\n"
        "    (void)ms; return (int)syscall(SYS_futex, w, FUTEX_WAIT_PRIVATE, v, 0, 0, 0); }\n"
        "static inline int sys_futex_wake(volatile uint32_t *w, int n) {\n"
        "    return (int)syscall(SYS_futex, w, FUTEX_WAKE_PRIVATE, n, 0, 0, 0); }\n")
    gcc("-I" + inc, "-c", SLAB, "-o", obj("slab"))
    slab = os.path.join(tmp, "libslab.so")
    gcc("-shared", obj("slab"), obj("heap_core"), obj("hooks"), "-o", slab)
    for name, src in (("slab_fuzz", SLAB_FUZZ), ("threads", THREADS)):
        open(os.path.join(tmp, name + ".c"), "w").write(src)
        gcc(os.path.join(tmp, name + ".c"), "-L" + tmp, "-lslab", "-Wl,-rpath," + tmp,
            "-lpthread", "-o", os.path.join(tmp, name))
    return fuzz, lib


def fuzz_runs(fuzz, steps, seed):
    names = {"0": ", one break", "1": ", giving back", "2": ", ring 3's mix"}
    legs = [(r, d) for r in names for d in (0, 1)]
    procs = [subprocess.Popen([fuzz, str(max(steps // 5, 20000) if d else steps), str(seed), str(d)],
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True,
                              env=dict(os.environ, HEAP_RETURNS=r)) for r, d in legs]
    ok, lines = True, []
    for (r, d), p in zip(legs, procs):
        line = (p.communicate()[0].strip().splitlines() or [f"(no output, exit {p.returncode})"])[-1]
        lines.append(f"  {'debug' if d else 'plain'}{names[r]}: {line}")
        ok &= p.returncode == 0
    return ok, lines


def netsurf(lib, page):
    from netsurf_vendor import DEFAULT_WORK
    mdir = os.path.join(DEFAULT_WORK, "src", "netsurf")
    if not os.access(os.path.join(mdir, "nsmonkey"), os.X_OK):
        sys.exit("heap_hostcheck: no host NetSurf -- run `python3 tools/fetch/netsurf_vendor.py --no-copy`")
    url = "file://" + os.path.abspath(page)
    for name, pre in (("glibc", None), ("heap_core", lib)):
        env = dict(os.environ, LANGUAGE="en", LANG="C")
        if pre:
            env["LD_PRELOAD"] = pre
        p = subprocess.Popen(["./nsmonkey"], cwd=mdir, env=env, text=True,
                             stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        t0 = time.time()
        p.stdin.write(f"WINDOW NEW {url}\n")
        p.stdin.flush()
        extent, done = "-", None
        for line in p.stdout:
            if "UPDATE_EXTENT" in line:
                extent = " ".join(line.split()[-3::2])
            if "SET_STATUS" in line and "Done" in line:
                done = time.time() - t0
                break
            if time.time() - t0 > 300:
                break
        try:
            p.stdin.write("QUIT\n")
            p.stdin.close()
        except BrokenPipeError:
            pass
        p.wait(timeout=10)
        print(f"  {name:9s} {'%.2f s' % done if done is not None else 'not done in 300 s'}"
              f"  extent {extent}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--steps", type=int, default=2000000)
    ap.add_argument("--seed", type=lambda s: int(s, 0), default=0x2545F4914F6CDD1D)
    ap.add_argument("--positive-control", action="store_true")
    ap.add_argument("--netsurf", metavar="PAGE")
    a = ap.parse_args()
    if not shutil.which("gcc"):
        sys.exit("heap_hostcheck: needs gcc")
    with tempfile.TemporaryDirectory(prefix="heap_hostcheck.") as tmp:
        if a.positive_control:
            def control(name):
                sub = os.path.join(tmp, name)
                os.makedirs(sub)
                return name, fuzz_runs(build(sub, broken=name)[0], a.steps, a.seed)
            all_caught = True
            with ThreadPoolExecutor(3) as pool:   # six fuzzers each, most dead at once
                for name, (ok, lines) in pool.map(control, CONTROLS):
                    print("\n".join(lines))
                    print(f"positive control {name}:", "MISSED -- the check is blind" if ok else "CAUGHT (good)")
                    all_caught &= not ok
            return 0 if all_caught else 1
        fuzz, lib = build(tmp)
        print(f"heap_core.c, {a.steps} steps, seed {a.seed:#x}")
        ok, lines = fuzz_runs(fuzz, a.steps, a.seed)
        print("\n".join(lines))
        print("userland/libs/libc/malloc.c (the slab) over it")
        for name, argv in (("slab_fuzz", [str(a.steps), str(a.seed), "0"]), ("threads", [])):
            r = subprocess.run([os.path.join(tmp, name)] + argv, capture_output=True, text=True)
            print(f"  {name}: " + (r.stdout.strip().splitlines() or ["(no output)"])[-1])
            ok &= r.returncode == 0
        if a.netsurf:
            netsurf(lib, a.netsurf)
        return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
