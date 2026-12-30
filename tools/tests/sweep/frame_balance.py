#!/usr/bin/env python3
"""Does a process's teardown balance? -- physical frame accounting.

Spawns a process, lets it exit, and compares the physical allocator's
free-frame count against the baseline. A correct teardown returns
exactly what the process took: the count comes back to where it started.

Two failure directions, and they need opposite fixes:

  * The count goes DOWN and keeps going down -- a LEAK. Frames the
    process took were not returned.
  * The count goes UP -- an OVER-FREE, which is far worse and far
    quieter: teardown handed back frames the process never owned, and
    the allocator will hand them out again while their real owner is
    still using them.

The over-free direction is what this tool was written for.
`vmm_destroy_address_space()` used to free every present user PTE, and
every GUI client maps the kernel's own glyph tables read-only
(WIN_FONT_VADDR) -- so closing a GUI app returned four pages of kernel
.rodata to the allocator. Nothing failed at the time; nothing could,
until those frames were handed out and written to.

THE TRAP THIS ENCODES, and it is why the first measurement of the bug
looked like a clean bill of health: **an over-free shows up ONCE and
then stops.** `pmm_free_frame()` only counts a frame that was marked
used, so the second exit finds the same frames already free and changes
nothing. A run of "cycle 2: +0, cycle 3: +0" is not evidence of health
-- only the FIRST cycle after a fresh boot measures anything, which is
why this tool boots its own VM rather than reusing a running one.

The non-GUI control matters for the same reason: a plain ring-3 program
maps nothing it does not own, so its cycles must be flat. If the
control drifts, the fault is in the harness or in ordinary process
teardown, not in the borrowed-mapping path.

Usage:
    python3 tools/tests/sweep/frame_balance.py [--cycles N] [--keep]
"""

RUNNER = {"covers": "a process's teardown gives back every physical frame it took"}

import argparse
import re
import shutil
import subprocess
import sys
import tempfile
import time

import os  # noqa: E402
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole  # noqa: E402
from harness import copy_disk  # noqa: E402
import port_guard  # noqa: E402

# The books are several reads, not one, so a page taken between them moves
# the count by a frame or two.
NOISE = 2
HEAP_LEAK = 1024   # bytes of kernel heap a cycle keeps, on average, before it is a leak


def fact(con, name):
    out = con.send("sh config get " + name)
    m = re.search(r"^\s*(\d+)\s*$", out, re.M)
    if not m:
        raise RuntimeError(f"no {name}:\n{out}")
    return int(m.group(1))


def books(con):
    """(frames, kernel heap bytes): what a process's teardown must put back.

    FRAMES are the free ones, the image cache's (a page of a program's file
    outlives the process on purpose) and the kernel heap's, which grows and
    seldom shrinks. What is IN the heap is the second figure, less the disk
    cache's pages, which live there. Counting free frames alone, a first run
    of any program "kept" as many as it read and hid what teardown did."""
    frames = (fact(con, "mem.frame.free") + fact(con, "mem.imgcache.frames") +
              fact(con, "mem.heap.total") // 4096)
    return frames, fact(con, "mem.heap.used") - fact(con, "diskcache.pages") * 4096


def compositor_maps(con):
    """How many mappings the compositor holds. A frame each at most, so the
    books above cannot tell one kept per program from noise -- but there is
    a ceiling on them, and past it no window can open."""
    pid = next((p["pid"] for p in con.processes() if p["name"] == "toywm"), None)
    out = con.send(f"sh pmap {pid}") if pid else ""
    return sum(1 for ln in out.splitlines() if re.match(r"\s*0x", ln))


def settled(con, still_s=0.5):
    """The books once the frames have held still that long: a page read or
    written back between two of the reads is counted twice or not at all,
    and a desktop still starting takes thousands of frames, which the first
    cycle would be charged for."""
    last = None
    for _ in range(60):
        now = books(con)
        if last is not None and now[0] == last[0]:
            return now
        last = now
        time.sleep(still_s)   # sleep-ok: unchanged over it IS the condition
    raise RuntimeError("the free-frame count never settled")


def cycle_gui(con):
    """Open a GUI client and let it exit through the close handshake.

    Alt+F4 rather than `gui kill`: a killed process becomes a zombie and
    its address space is not torn down at all, so a kill measures
    nothing about teardown. That mistake cost a run.
    """
    con.send("gui spawn /bin/wm/apps/calculator")
    time.sleep(2.0)
    con.settle()
    con.send("gui key 0xf794 alt")
    time.sleep(2.0)
    con.settle()


def cycle_plain(con):
    con.send("gui spawn /bin/hello")
    time.sleep(1.5)
    con.settle()


def cycle_fork(con):
    """A process that forks twenty children, each exiting, then exits.

    fork() shares every page copy-on-write and raises the frame
    refcount; the children's teardowns must decrement rather than free,
    and the parent's must free what is then private. A miscount in
    either direction shows here as a moved count, and nothing about it
    is GUI-shaped -- it is a control on the refcount itself.
    """
    con.send("gui spawn /tests/fork_test --forks 20")
    time.sleep(2.0)
    con.settle()


def cycle_kill(con):
    """Open a GUI client and KILL it, rather than letting it exit.

    A different teardown path entirely, and it used to free nothing at
    all: scheduler_kill() zombied the process and scheduler_poll() reaped
    it by marking the slot unused, while the address space -- ELF pages,
    stack, heap, window buffer -- was only ever destroyed by a process
    calling sys_exit on ITSELF. ~18 frames a kill, compounding, and Force
    Quit reaches it from the desktop.
    """
    con.send("gui spawn /bin/wm/apps/calculator")
    time.sleep(2.0)
    con.settle()
    out = con.send("gui windows --json")
    for pid in sorted(set(re.findall(r'"client_pid":\s*(\d+)', out))):
        if pid != "0":
            con.send("gui kill %s" % pid)
    time.sleep(1.5)
    con.settle()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cycles", type=int, default=5)
    ap.add_argument("--keep", action="store_true", help="leave the VM running")
    ap.add_argument("--instance", type=int, default=0, help="the VM slot")
    args = ap.parse_args()

    tmp = tempfile.mkdtemp(prefix="frame_balance.")
    disk = os.path.join(tmp, "disk.img")
    copy_disk("disk.img", disk)   # an app writes its state folder
    vm = ["python3", "tools/lib/vm.py", "--instance", str(args.instance), "--disk", disk]
    subprocess.run(vm + ["stop"], capture_output=True)
    launch = subprocess.run(vm + ["start"], capture_output=True)
    if launch.returncode != 0:
        print(launch.stderr.decode()[-2000:])
        return 2

    failures = []
    try:
        con = DebugConsole(port_guard.instance_sock(args.instance))
        con.send("sh spawn /bin/wm/system/toywm")
        con.settle()

        base, _heap = settled(con, 2.0)
        print("fresh boot, desktop up: %d frames accounted for" % base)

        for label, run in (("control", cycle_plain), ("fork", cycle_fork),
                           ("GUI exit", cycle_gui), ("GUI kill", cycle_kill)):
            seen, heap = map(list, zip(settled(con)))
            maps = []
            for i in range(args.cycles):
                run(con)
                maps.append(compositor_maps(con))
                f, h = settled(con)
                seen.append(f)
                heap.append(h)
                print("  %-8s cycle %d: %d (%+d), kernel heap %+d bytes"
                      % (label, i + 1, f, f - seen[-2], h - heap[-2]))
            # ONLY THE FIRST CYCLE CAN SEE AN OVER-FREE: afterwards those
            # frames are already free. What it LOSES is one-time cost (a
            # table, a cache's growth) -- A LEAK COSTS EVERY CYCLE, so it is
            # the later ones together that must balance.
            if seen[1] - seen[0] > NOISE:
                failures.append("OVER-FREE: the first %s teardown returned %d frames it did not own"
                                % (label, seen[1] - seen[0]))
            later = args.cycles - 1
            if abs(seen[-1] - seen[1]) >= max(later, NOISE + 1):
                failures.append("%s: %d cycles after the first moved the count by %+d"
                                % (label, later, seen[-1] - seen[1]))
            if not maps[0]:
                failures.append("%s: pmap shows nothing for the compositor" % label)
            elif all(b > a for a, b in zip(maps, maps[1:])) and len(maps) > 1:
                failures.append("%s: the compositor keeps a mapping every cycle (%s)"
                                % (label, ", ".join(map(str, maps))))
            kept = [b - a for a, b in zip(heap[1:], heap[2:])]
            if kept and sum(kept) / len(kept) >= HEAP_LEAK:
                failures.append("%s: a cycle keeps %d bytes of kernel heap on average"
                                % (label, sum(kept) // len(kept)))
    finally:
        if not args.keep:
            subprocess.run(vm + ["stop"], capture_output=True)
            shutil.rmtree(tmp, ignore_errors=True)

    if failures:
        print("\nframe_balance: FAIL")
        for f in failures:
            print("  " + f)
        return 1
    print("\nframe_balance: PASS -- every teardown balanced")
    return 0


if __name__ == "__main__":
    sys.exit(main())
