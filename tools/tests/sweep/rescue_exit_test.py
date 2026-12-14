#!/usr/bin/env python3
"""The kernel shell's way out: `rescue reboot`, Ctrl+Alt+Del at its prompt
and `rescue poweroff`, on a boot whose /bin/init is gone.

WHAT IT PROVES
--------------
A machine whose /bin/init will not start lands at the ring-0 shell (the
X99 after an update cut short, 2026-12-14), and until these existed the
only way off it was the reset button, which skips the sync:

  1. `rescue` lists reboot and poweroff;
  2. `rescue reboot` restarts -- the next boot is a new one (uptime back
     near zero) and, /bin/init still moved aside, lands at the shell again;
  3. a line typed at that prompt runs (`touch /kprobe`), so the shell has
     the keyboard -- the control for step 4, which would otherwise pass a
     shell that read nothing at all;
  4. Ctrl+Alt+Del there restarts it: uptime falls below what it was;
  5. `rescue poweroff` ends the guest: QEMU exits.

Each restart is judged by UPTIME FALLING, never by a log line: the serial
log of the boot that printed the line is gone with it.

Runs against a COPY of disk.img.

    python3 tools/tests/sweep/rescue_exit_test.py [--instance N]

POSITIVE CONTROL: drop the shell_ctrl_alt_del() call from shell.c's
next_key() -- "Ctrl+Alt+Del restarts" goes red while "a typed line runs"
stays green.
"""

RUNNER = {"covers": "the kernel shell's rescue reboot, Ctrl+Alt+Del and rescue poweroff, with no init"}

import argparse
import os
import re
import subprocess
import sys
import tempfile
import shutil

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from harness import copy_disk, poll  # noqa: E402
from qmp_test import QMPSession  # noqa: E402
import port_guard  # noqa: E402

REPO = os.path.dirname(toolpath.TOOLS)
VM = toolpath.tool("vm.py")


class Result:
    def __init__(self):
        self.fails = 0

    def check(self, what, ok, detail=""):
        print(f"  {'ok  ' if ok else 'FAIL'}  {what}" + (f"\n          {detail}" if detail and not ok else ""))
        self.fails += 0 if ok else 1


def vm(inst, *args, timeout=60):
    try:
        p = subprocess.run([sys.executable, VM, "--instance", str(inst), *args], cwd=REPO,
                           capture_output=True, text=True, timeout=timeout)
        return p.stdout + p.stderr
    except subprocess.TimeoutExpired:
        return ""


def uptime(inst):
    m = re.search(r"up (?:(\d+) min )?([\d.]+) sec", vm(inst, "exec", "uptime", timeout=20))
    return int(m.group(1) or 0) * 60 + float(m.group(2)) if m else None


def no_init(inst):
    return "could not spawn /bin/init" in vm(inst, "exec", "dmesg -n 800", timeout=20)


def restarted_after(inst, before, deadline=120):
    """A boot newer than one `before` seconds old, that is up again."""
    return poll(lambda: (lambda s: s is not None and s < before)(uptime(inst)), deadline, 2)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--instance", type=int, default=0)
    a = ap.parse_args()
    inst = a.instance
    r = Result()
    tmp = tempfile.mkdtemp(prefix="rescue_exit_test_")
    disk = os.path.join(tmp, "disk.img")
    copy_disk(os.path.join(REPO, "disk.img"), disk)
    try:
        out = vm(inst, "--disk", disk, "--reboot", "start", timeout=300)
        if "ready" not in out:
            print(f"rescue_exit_test: guest did not boot\n{out}")
            return 1
        out = vm(inst, "exec", "rescue")
        r.check("`rescue` lists reboot and poweroff",
                "rescue reboot [force]" in out and "rescue poweroff [force]" in out, out[-300:])

        vm(inst, "exec", "mv /bin/init /bin/init.off", "sync")
        before = uptime(inst) or 0
        vm(inst, "exec", "rescue reboot", timeout=20)
        r.check("`rescue reboot` restarts", restarted_after(inst, before + 5))
        r.check("...into a boot with no init, at the kernel shell", poll(lambda: no_init(inst), 60, 2))

        # The prompt is the shell's once the splash gives up the screen.
        poll(lambda: (uptime(inst) or 0) > 35, 90, 2)
        qmp = QMPSession(port=port_guard.instance_qmp(inst))
        qmp.send_text("touch")
        qmp.send_key("spc")
        qmp.send_key("slash")
        qmp.send_text("kprobe")
        qmp.send_key("ret")
        r.check("a line typed at the prompt runs (the shell has the keyboard)",
                bool(poll(lambda: "kprobe" in vm(inst, "exec", "ls /", timeout=20), 15, 1)))

        before = uptime(inst) or 0
        qmp.combo(["ctrl", "alt", "delete"])
        r.check("Ctrl+Alt+Del restarts", restarted_after(inst, before))
        r.check("...and that boot has no init either", poll(lambda: no_init(inst), 60, 2))

        vm(inst, "exec", "rescue poweroff", timeout=20)
        gone = poll(lambda: "not running" in vm(inst, "status", timeout=20), 60, 2)
        r.check("`rescue poweroff` ends the guest", bool(gone), vm(inst, "status")[-200:])
    finally:
        vm(inst, "stop")
        shutil.rmtree(tmp, ignore_errors=True)
    print(f"rescue_exit_test: {'PASS' if not r.fails else f'{r.fails} FAILED'}")
    return 1 if r.fails else 0


if __name__ == "__main__":
    sys.exit(main())
