#!/usr/bin/env python3
"""Check userland/libs/base/uwinview.c -- the window list toywm publishes for
the desktop shell's taskbar -- with the host gcc, its shared-memory calls
over POSIX shm.

What it asserts:

  - a view made for 3 rows holds them, in whole pages, and reads back as
    written, its serial moved by the commit;
  - SIZED TO THE WINDOWS: a list of 40 goes into a new object of the next
    generation; the old one, released, reads no more, and a failed read
    leaves the reader's copy as it was;
  - the SEQLOCK: a view mid-rewrite (an odd `seq`) is never read, and is
    once the rewrite commits;
  - a count past the object's rows, or a title with no terminator, is not
    trusted: refused, and terminated.

    python3 tools/hostchecks/uwinview_hostcheck.py
    python3 tools/hostchecks/uwinview_hostcheck.py --positive-control   # must FAIL

Needs only gcc and the standard library.
"""

# The taskbar's window view, its growing and its seqlock, on the host.
RUNNER = {
    "name": "uwinview_host",
    "covers": "the window view toywm publishes: rows read back, a new generation when it grows, the seqlock",
    "parallel": True,
}

import argparse
import os
import subprocess
import sys
import tempfile
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402

# rt/sys.h's calls over POSIX shm, the names under this run's own prefix.
SHIM_SYS_H = r"""
#ifndef HOST_SYS_H
#define HOST_SYS_H
#include <stdint.h>
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#define SHM_NAME_MAX 32
#define SHM_CREATE 0x1
#define SHM_EXCL   0x2
#define SYS_PROT_READ  PROT_READ
#define SYS_PROT_WRITE PROT_WRITE
#define SYS_MAP_SHARED MAP_SHARED
static inline void host_name(char *o, const char *name) {
    int n = snprintf(o, 96, "/uwvhc.%d.", (int)getpid());
    for (; *name && n < 94; name++) o[n++] = *name == '/' ? '_' : *name;
    o[n] = 0;
}
static inline int sys_getpid(void) { return 4242; }
static inline int sys_close(int fd) { return close(fd); }
static inline int sys_shm_open(const char *name, uint64_t len, int flags) {
    char n[96];
    host_name(n, name);
    int fd = shm_open(n, O_RDWR | O_CREAT | ((flags & SHM_EXCL) ? O_EXCL : 0), 0600);
    if (fd >= 0 && ftruncate(fd, (off_t)len) != 0) { close(fd); return -1; }
    return fd;
}
static inline int sys_shm_open_from(const char *name, int pid) {
    char n[96];
    if (pid != 4242) return -1;
    host_name(n, name);
    return shm_open(n, O_RDONLY, 0);
}
static inline int sys_shm_grant(const char *name, int pid) { (void)name; return pid > 0 ? 0 : -1; }
static inline int sys_shm_unlink(const char *name) { char n[96]; host_name(n, name); return shm_unlink(n); }
static inline void *sys_mmap(void *a, uint64_t len, int prot, int flags, int fd, uint64_t off) {
    return mmap(a, len, prot, flags, fd, (off_t)off);
}
static inline int sys_munmap(void *a, uint64_t len) { return munmap(a, len); }
#endif
"""

# Each check prints "ok NAME" or "FAIL NAME: why".
DRIVER = r"""
#include "base/uwinview.h"
#include <stdio.h>
#include <string.h>

#define W 4242
static int fails;
static void check(int ok, const char *name, const char *why) {
    printf(ok ? "ok %s\n" : "FAIL %s: %s\n", name, why);
    fails += !ok;
}

static void fill(struct win_view *v, int n, const char *stem) {
    win_view_begin(v);
    for (int i = 0; i < n; i++) {
        memset(&v->r[i], 0, sizeof v->r[i]);
        v->r[i].open_seq = (uint32_t)(10 + i);
        v->r[i].flags = i == 0 ? WIN_VIEW_FOCUSED : 0;
        snprintf(v->r[i].title, sizeof v->r[i].title, "%s %d", stem, i);
        snprintf(v->r[i].app_id, sizeof v->r[i].app_id, "app%d", i);
    }
    v->count = (uint32_t)n;
    win_view_commit(v);
}

int main(void) {
    struct win_view_list l;
    memset(&l, 0, sizeof l);

    struct win_view *a = win_view_create(1, 3);
    check(a && a->cap >= 3 && a->bytes % 4096 == 0 && a->gen == 1, "made for 3 rows, in whole pages", "no");
    if (!a) return 1;
    check(win_view_grant(a, 77), "granted", "refused");
    fill(a, 3, "Small");
    int ok = win_view_read(W, 1, &l);
    check(ok && l.count == 3 && l.gen == 1 && l.serial == 1 && !strcmp(l.r[2].title, "Small 2") &&
          l.r[1].open_seq == 11 && (l.r[0].flags & WIN_VIEW_FOCUSED), "reads back as written", l.count ? l.r[0].title : "");

    // Grown: the next generation, the old one released.
    struct win_view *b = win_view_create(2, 40);
    check(b && b->cap >= 40, "a new generation holds 40", "no");
    if (!b) return 1;
    fill(b, 40, "Big");
    win_view_release(a);
    ok = win_view_read(W, 1, &l);
    check(!ok && l.count == 3 && !strcmp(l.r[2].title, "Small 2"), "the old one released reads no more, the copy kept",
          ok ? "it read" : "the copy changed");
    ok = win_view_read(W, 2, &l);
    check(ok && l.count == 40 && l.gen == 2 && !strcmp(l.r[39].title, "Big 39"), "the new one reads all 40", "no");

    // The seqlock: mid-rewrite it is not read; committed, it is.
    win_view_begin(b);
    b->count = 2;
    ok = win_view_read(W, 2, &l);
    check(!ok && l.count == 40, "a view mid-rewrite is not read", "it was");
    win_view_commit(b);
    ok = win_view_read(W, 2, &l);
    check(ok && l.count == 2 && l.serial == 2, "...and is once it commits", "no");

    // Not trusted: a count past the rows, a title with no end.
    win_view_begin(b);
    b->count = b->cap + 1;
    win_view_commit(b);
    check(!win_view_read(W, 2, &l) && l.count == 2, "a count past the rows is refused", "read");
    win_view_begin(b);
    b->count = 1;
    memset(b->r[0].title, 'x', sizeof b->r[0].title);
    win_view_commit(b);
    ok = win_view_read(W, 2, &l);
    check(ok && strlen(l.r[0].title) == sizeof l.r[0].title - 1, "a title with no end is terminated", "no");

    check(!win_view_read(77, 2, &l), "another pid's name is not opened from the writer", "it was");
    win_view_release(b);
    check(!win_view_read(W, 2, &l), "released, it reads no more", "it read");
    win_view_list_free(&l);
    return fails ? 1 : 0;
}
"""


def build(tmp, poison=False):
    hostcheck.stage(tmp, "kernel/include/abi/win_proto.h")
    hostcheck.stage(tmp, "kernel/include/abi/query_abi.h")
    hostcheck.stage(tmp, "kernel/include/abi/ktrace_abi.h")
    hostcheck.stage(tmp, "userland/libs/base/uwinview.h", dest="base/uwinview.h")
    hostcheck.write(tmp, "rt/sys.h", SHIM_SYS_H)
    # The control: the reader no longer waits out an odd `seq`.
    src = hostcheck.stage(tmp, "userland/libs/base/uwinview.c", apply=poison, tool="uwinview_hostcheck",
                          edits=[("if (s1 & 1u) continue;", "(void)0;")])
    drv = hostcheck.write(tmp, "driver.c", DRIVER)
    return hostcheck.compile(tmp, "uwinview_host", [src, drv], includes=[tmp], tool="uwinview_hostcheck",
                             libs=["rt"])


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--positive-control", action="store_true",
                    help="compile a reader that ignores the seqlock; the run must then fail")
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        exe = build(tmp, poison=args.positive_control)
        r = subprocess.run([exe], capture_output=True, text=True)
    lines = [ln for ln in r.stdout.splitlines() if ln.strip()]
    fails = [ln for ln in lines if ln.startswith("FAIL")]
    if r.returncode and not fails:
        fails = [f"the driver exited {r.returncode}: {r.stderr.strip()}"]
    if args.positive_control:
        if fails:
            print(f"uwinview_hostcheck: positive control FAILED as it must ({fails[0]})")
            return 0
        print("uwinview_hostcheck: positive control passed -- the harness cannot see a torn read", file=sys.stderr)
        return 1
    for f in fails:
        print("  " + f)
    print(f"uwinview_hostcheck: {len(lines) - len(fails)} passed, {len(fails)} failed")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
