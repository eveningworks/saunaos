#!/usr/bin/env python3
"""A kernel crash before idt_init() is reported, not a silent reset.

`earlycrash=<point>` on the boot line faults the kernel on purpose at one
of the named points of its start (kernel/core/early_fault.c), from the
relocation, before the log's serial port is set up, to the last line
before the ordinary fault handlers. One guest per point, side by side,
each on its own copy of disk.img under OVMF. For each:

  - the serial log has the report, naming what the kernel was doing;
  - the screen has it too: the red band across the top and text below,
    drawn on GRUB's framebuffer without the console;
  - the countdown then restarts the machine.

A seventh guest (vm.py, BIOS) boots normally, crashes early on its next
boot and then boots normally again. That last boot must have filed the
report as a boot of its own, not at the end of the healthy boot's log:
logd was not running in the boot that crashed.

    python3 tools/tests/sweep/early_crash_test.py [--shots DIR] [--instance N]
"""

RUNNER = {"covers": "a crash before idt_init(), in the log, on the screen and after the restart"}

import argparse
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
REPO = os.path.dirname(toolpath.TOOLS)

from PIL import Image  # noqa: E402
import install_grub  # noqa: E402
import ovmf  # noqa: E402
from harness import Results, copy_disk  # noqa: E402

TOOL = "early_crash_test"
BAND = (0xA3, 0x26, 0x2E)
BACK = (0x17, 0x1C, 0x28)
# point -> what the report says the kernel was doing
POINTS = {
    "reloc": "moving itself to a random address",
    "copied": "moving itself to a random address",     # still in the old image
    "main": "reading the firmware's tables",
    "memory": "setting up memory",
    "display": "looking for the graphics card",
    "console": "drawing to the screen",
    "traps": "installing its fault handlers",
}
KEPT = "memory"     # the kept guest's point: any that is after the reloc
LIMIT = 90


class Guest:
    def __init__(self, tmp, point):
        self.point = point
        self.dir = os.path.join(tmp, point)
        os.mkdir(self.dir)
        disk = os.path.join(self.dir, "disk.img")
        copy_disk(os.path.join(REPO, "disk.img"), disk)
        for word in (f"earlycrash={point}", "panic=8"):
            ok, why = install_grub.add_boot_word(disk, word)
            if not ok:
                raise RuntimeError(why)
        self.log = os.path.join(self.dir, "serial.log")
        self.sock = os.path.join(self.dir, "qmp")
        accel = ["-enable-kvm", "-cpu", "host"] if os.access("/dev/kvm", os.W_OK) else ["-cpu", "max"]
        self.qemu = subprocess.Popen(
            ["qemu-system-x86_64", *accel, "-machine", "q35", "-m", "1G", "-smp", "2",
             "-drive", f"file={disk},format=raw,if=none,id=d", "-device", "virtio-blk-pci,drive=d",
             "-vga", "std", "-net", "none", "-display", "none", "-monitor", "none",
             "-no-reboot", "-serial", f"file:{self.log}", "-qmp", f"unix:{self.sock},server,nowait",
             *ovmf.qemu_args(os.path.join(self.dir, "vars.fd"))],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def serial(self):
        try:
            with open(self.log, "rb") as f:
                return f.read().decode("latin-1")
        except OSError:
            return ""

    def wait(self, pred):
        end = time.monotonic() + LIMIT
        while time.monotonic() < end:
            if pred():
                return True
            time.sleep(0.1)  # sleep-ok: the poll's own interval
        return False

    def shot(self):
        """The screen once the countdown is on it, or None."""
        path = os.path.join(self.dir, "shot.png")
        with socket.socket(socket.AF_UNIX) as s:
            s.connect(self.sock)
            f = s.makefile("rw")

            def cmd(name, **a):
                f.write(json.dumps({"execute": name, "arguments": a}) + "\n")
                f.flush()
                while True:
                    r = json.loads(f.readline())
                    if "return" in r or "error" in r:
                        return r
            f.readline()
            cmd("qmp_capabilities")

            def drawn():
                cmd("screendump", filename=path, format="png")
                im = Image.open(path).convert("RGB")
                return im.getpixel((im.width - 3, 3)) == BAND and rows(im) > 8
            return Image.open(path).convert("RGB") if self.wait(drawn) else None

    def stop(self):
        if self.qemu.poll() is None:
            self.qemu.kill()
        self.qemu.wait()


def rows(im):
    """Lines of text below the band: runs of rows that are not all background."""
    n, was = 0, False
    for y in range(im.height):
        line = {im.getpixel((x, y)) for x in range(im.width // 20, im.width // 2, 2)}
        ink = BAND not in line and line != {BACK}
        n += ink and not was
        was = ink
    return n


def run_point(g, shots):
    """One guest's checks, as Results.check() arguments."""
    out = []
    want = f"before the fault handlers were up, while {POINTS[g.point]}"
    ok = g.wait(lambda: "panic: restarting in" in g.serial() or g.qemu.poll() is not None)
    log = g.serial()
    out.append((f"{g.point}: the log says what the kernel was doing", ok and want in log, log[-400:]))
    named = "in early_fault_point+" in log and "faulted too" not in log
    out.append((f"{g.point}: ...with the crash named, and nothing in the report failing", named, log[-600:]))
    im = g.shot() if g.qemu.poll() is None else None
    out.append((f"{g.point}: the screen shows the report", im is not None, ""))
    if im and shots:
        im.save(os.path.join(shots, f"{g.point}.png"))
    out.append((f"{g.point}: the countdown restarts the machine", g.wait(lambda: g.qemu.poll() is not None), ""))
    return out


def run_kept(tmp, instance):
    """Healthy boot, early crash, healthy boot: where the report was filed."""
    disk, log = os.path.join(tmp, "kept.img"), os.path.join(tmp, "kept.log")
    copy_disk(os.path.join(REPO, "disk.img"), disk)
    base = [sys.executable, toolpath.tool("vm.py"), "--instance", str(instance), "--disk", disk]

    def vm(*a, timeout=150):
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

    vm("start")
    healthy = re.search(r"(\d+) .*\(this boot\)", vm("exec", "log --list"))
    vm("exec", "sync")
    vm("stop")
    out = [("kept: a healthy boot first", healthy is not None, "")]
    if not healthy:
        return out
    good = int(healthy.group(1))
    for word in (f"earlycrash={KEPT}", "panic=8"):
        install_grub.add_boot_word(disk, word)
    start = subprocess.Popen(base + ["--serial-log", log, "--reboot", "start"], cwd=REPO,
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        end = time.monotonic() + LIMIT
        while "panic: restarting in" not in serial() and time.monotonic() < end:
            time.sleep(0.1)  # sleep-ok: the poll's own interval
        install_grub.drop_boot_word(disk, "earlycrash=")   # inside the countdown: GRUB reads it next
        start.wait(timeout=150)
        lst = vm("exec", "log --list")
        panics = vm("exec", "crashlog --panics")
        shown = vm("exec", f"crashlog --panics {good + 1}")
    finally:
        vm("stop")
        if start.poll() is None:
            start.kill()
    listed = [int(n) for n in re.findall(r"boot (\d+)\s+PANIC: Page fault before", panics)]
    out.append(("kept: `crashlog --panics` lists it as the boot after the healthy one",
                listed == [good + 1], f"healthy boot {good}; {panics[-300:]}"))
    out.append(("kept: ...with the whole report", "in early_fault_point+" in shown and "SaunaOS kernel " in shown,
                shown[-500:]))
    out.append(("kept: `log --list` says it never had a log, and this boot is the next",
                re.search(rf"{good + 1} .*panicked before its log began", lst) is not None
                and re.search(rf"{good + 2} .*\(this boot\)", lst) is not None, lst[-500:]))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--shots", metavar="DIR", help="keep each guest's screen there, as POINT.png")
    ap.add_argument("--instance", type=int, default=3, help="VM slot of the guest that boots again")
    args = ap.parse_args()
    r = Results()
    if args.shots:
        os.makedirs(args.shots, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="ecrash_")
    guests = []
    try:
        if ovmf.firmware():
            for p in POINTS:
                guests.append(Guest(tmp, p))
        else:
            r.skip("the report at each point, under UEFI", ovmf.NOT_FOUND)
        with ThreadPoolExecutor(len(POINTS) + 1) as pool:
            jobs = [pool.submit(run_point, g, args.shots) for g in guests]
            jobs.append(pool.submit(run_kept, tmp, args.instance))
            for job in jobs:
                for name, ok, detail in job.result():
                    r.check(name, ok, "" if ok else detail)
        return r.finish(TOOL)
    finally:
        for g in guests:
            g.stop()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
