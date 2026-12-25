#!/usr/bin/env python3
"""A kernel panic on a running desktop fills the screen with what happened.

Every kind of panic ends in panic_finish(), which saves the record and then
draws "SaunaOS stopped working" (kernel/core/fail_screen.c). One guest per
kind, a few side by side, each with its desktop up when `kernel.crash`
breaks it from a program of its own (a command typed over the serial
console has the kernel's text sent there). The words are read back off the
screen, character by character (tools/lib/fail_screen.py):

  - the title, the plain sentence and the failure's name for that kind;
  - the function it happened in, the program and the core;
  - that it stays (`panic=0`), as the console's plain text when drawing the
    screen faults; the first case counts down instead, offers
    "Press a key" because one was pressed before, and restarts on one.

`--vga virtio` and `vmware` run too: there the desktop may be showing
another buffer, and the pointer is a plane of its own.

    python3 tools/tests/sweep/crash_screen_test.py [--instance N] [--only KIND ...] [--shots DIR]

POSITIVE CONTROL: drop display_flip(0) from panic.c's show(): a guest whose
desktop was showing another buffer (about one in two) keeps showing it.
"""

RUNNER = {"covers": "what a kernel panic shows over a running desktop, for each kind of panic"}

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
REPO = os.path.dirname(toolpath.TOOLS)

from PIL import Image  # noqa: E402
import fail_screen  # noqa: E402
import install_grub  # noqa: E402
from harness import Results, copy_disk  # noqa: E402
from qmp_test import QMPSession  # noqa: E402

TOOL = "crash_screen_test"
CANNOT = "The kernel hit an error it cannot continue from."
# The lockups on ONE core: with more, core 0 waits for the kernel lock the
# stuck one holds, and is the one the check finds.
# name, kernel.crash kind, the sentence, the failure's name, the function, vm.py's words
CASES = [
    ("gp-fault", "gp-fault", CANNOT, "General protection fault", "crash_gp_fault", ["--vga", "std"]),
    ("page-fault", "null-write", CANNOT, "Page fault at address 0x0", "crash_null_write", ["--vga", "virtio"]),
    ("other-core", "ap-gp-fault", CANNOT, "General protection fault", "ap_fault_cb", ["--vga", "vmware"]),
    ("stack-overflow", "kstack-overflow", "The kernel ran out of room for its own calls.",
     "Kernel stack overflow", "crash_kstack_overflow", []),
    ("stack-corruption", "stack-smash", "The kernel's memory was overwritten: a stack was damaged.",
     "Stack corruption", "crash_stack_smash", []),
    ("startup-order", "boot-order", "A part of the kernel was used before it was ready.",
     "Startup order: crash_boot_order() ran before an unknown subsystem", "crash_boot_order", []),
    ("lock-twice", "lock-twice", "The kernel would have waited for itself forever.",
     "A lock was taken twice by one core", "crash_lock_twice", []),
    ("soft-lockup", "soft-lockup",
     "The kernel stopped responding: one task held the processor with others waiting.",
     "Soft lockup", "crash_soft_lockup", ["--cpus", "1"]),
    ("hard-lockup", "hard-lockup", "The kernel stopped responding: it stopped taking interrupts.",
     "Hard lockup", "crash_hard_lockup", ["--cpus", "1"]),
]
# A panic whose screen faults as it is drawn: no words to read, the console's text.
CASES.append(("no-screen", "bad-report", None, None, None, ["--vga", "std"]))
KVM = os.access("/dev/kvm", os.W_OK)


def run(case, tmp, slot, shots):
    """One guest's checks, as Results.check() arguments."""
    name, kind, why, what, where, words = case
    disk, log = os.path.join(tmp, name + ".img"), os.path.join(tmp, name + ".log")
    copy_disk(os.path.join(REPO, "disk.img"), disk)
    counts = name == "gp-fault"
    for w in ("faultinject", "panic=40" if counts else "panic=0"):
        install_grub.add_boot_word(disk, w)
    base = [sys.executable, toolpath.tool("vm.py"), "--instance", str(slot), "--disk", disk]

    def vm(*a, timeout=120):
        try:
            p = subprocess.run(base + list(a), cwd=REPO, capture_output=True, text=True, timeout=timeout)
        except subprocess.TimeoutExpired:
            return ""
        return p.stdout + p.stderr

    def serial():
        try:
            with open(log, "rb") as f:
                return f.read().decode("latin-1")
        except OSError:
            return ""

    def wait(text, limit):
        end = time.monotonic() + limit
        while text not in serial() and time.monotonic() < end:
            time.sleep(0.2)  # sleep-ok: the poll's own interval
        return text in serial()

    png = os.path.join(shots or tmp, name + ".png")
    try:
        said = vm("--serial-log", log, "--cpus", "3", *(["--kvm"] if KVM else []), *words, *(["--reboot"] if counts else []), "start")
        if not wait("icons warmed", 60):
            return [(f"{name}: the desktop comes up", False, said[-300:] + serial()[-300:])]
        if counts:
            press(slot)
        vm("exec", f'spawn /bin/tosh -c "sleep 1; config set kernel.crash {kind}"', timeout=20)
        halted = wait("panic: restarting" if counts else "panic: halted", 60)
        last = r"Restarting in \d+ s\. Press a key to restart now\." if counts else r"Stopped here \(panic=0\)\."
        if why is None:
            return no_screen(name, serial, wait, lambda: vm("shot", png), png)
        lines, end = None, time.monotonic() + 10
        while halted and time.monotonic() < end:
            vm("shot", png)
            lines = fail_screen.read(Image.open(png)) if os.path.exists(png) else None
            if lines and re.match(last, lines[-1]):
                break
        got = "\n".join(lines or ["(not the crash screen)"])
        detail = got if halted else serial()[-500:]
        out = [
            (f"{name}: the screen says the kernel stopped, and why", bool(lines) and
             lines[0] == "SaunaOS stopped working" and why in " ".join(lines[1:3]), detail),
            (f"{name}: ...the failure by name", what in got.split("\n"), detail),
            (f"{name}: ...the function, the core and what happens next", where + "+0x" in got and
             "on core " in got and bool(lines) and re.match(last, lines[-1]) is not None, detail),
        ]
        if counts:
            press(slot)
            again = lambda: "kernel_main reached" in serial().split("PANIC:")[-1]  # noqa: E731
            end = time.monotonic() + 20
            while not again() and time.monotonic() < end:
                time.sleep(0.2)  # sleep-ok: the poll's own interval
            out.append((f"{name}: a key restarts it before the countdown ends",
                        again(), serial()[-300:]))
        return out
    finally:
        vm("stop")


def no_screen(name, serial, wait, shot, png):
    both = wait("General protection fault", 10) and wait("fail_screen_line+0x", 10)
    time.sleep(4)  # sleep-ok: that it does NOT restart is what is asked
    shot()
    if not os.path.exists(png):   # started without --reboot, so a restart ends the guest
        return [(f"{name}: panic=0 still halts", False, "the guest restarted: " + serial()[-300:])]
    im = Image.open(png).convert("RGB")
    colours = {c: n for n, c in im.getcolors(1 << 24)}
    lit = sum(n for c, n in colours.items() if max(c) > 100)
    left = [c for c in (*fail_screen.BANDS, fail_screen.BACK) if c in colours]
    after = serial().split("panic: halted", 1)[-1]
    return [
        (f"{name}: the fault in the drawing is reported too", both, after[-500:]),
        (f"{name}: panic=0 still halts", "panic: halted" in after and "kernel_main reached" not in after, after[-300:]),
        (f"{name}: the console's text is on the screen, nothing left of the other one",
         lit > 5000 and colours.get((0, 0, 0), 0) > im.width * im.height // 2 and not left, f"{lit} lit, {left}"),
    ]


def press(slot):
    """Shift, on the PS/2 keyboard."""
    q = QMPSession(port=4445 + slot)
    try:
        q.send_key("shift")
    finally:
        q.close()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--instance", type=int, default=20, help="the first of the VM slots used")
    ap.add_argument("--only", nargs="+", metavar="KIND", help="only these cases")
    ap.add_argument("--shots", metavar="DIR", help="keep each guest's screen there, as KIND.png")
    args = ap.parse_args()
    r = Results()
    if args.shots:
        os.makedirs(args.shots, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="crashscr_")
    cases = [c for c in CASES if not args.only or c[0] in args.only]
    if not KVM and any(c[0] == "hard-lockup" for c in cases):
        r.skip("hard-lockup", "needs KVM: the check runs off the CPU's cycle counter")
        cases = [c for c in cases if c[0] != "hard-lockup"]
    fail_screen.fonts()
    try:
        with ThreadPoolExecutor(5) as pool:
            for checks in pool.map(lambda ic: run(ic[1], tmp, args.instance + ic[0], args.shots), enumerate(cases)):
                for name, ok, detail in checks:
                    r.check(name, ok, "" if ok else detail)
        return r.finish(TOOL)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
