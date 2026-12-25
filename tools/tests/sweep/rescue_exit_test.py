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
  5. the error line names the cause ("it is missing"), and `rescue dmesg
     warn` shows it with nothing quieter than a warning;
  6. `rescue reboot previous` restarts into GRUB's previous-kernel entry
     -- that boot's words carry `kernel=previous` -- once;
  7. `rescue poweroff` ends the guest: QEMU exits.

Each restart is judged by UPTIME FALLING, never by a log line: the serial
log of the boot that printed the line is gone with it.

Runs against a COPY of disk.img.

    python3 tools/tests/sweep/rescue_exit_test.py [--instance N]

POSITIVE CONTROL: drop the shell_ctrl_alt_del() call from shell.c's
shell_next_key() -- "Ctrl+Alt+Del restarts" goes red while "a typed line runs"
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
import install_grub  # noqa: E402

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
    # A fresh image has no kernel.old (an update or an install writes it):
    # this build's kernel under that name, so the previous entry boots.
    _bios, esp = install_grub.parts_of(disk)
    install_grub.mcopy_into(disk, esp, [os.path.join(REPO, "build", "kernel.bin")], "::/kernel.old")
    # ...and a variable of GRUB's own, which the kernel's grubenv write
    # must keep (an empty read once dropped every other variable).
    env = os.path.join(tmp, "grubenv")
    with open(env, "w") as f:
        blk = "# GRUB Environment Block\nrescue_test_mark=kept\n"
        f.write(blk + "#" * (1024 - len(blk)))
    install_grub.mcopy_into(disk, esp, [env], "::/grub/grubenv")
    try:
        out = vm(inst, "--disk", disk, "--reboot", "start", timeout=300)
        if "ready" not in out:
            print(f"rescue_exit_test: guest did not boot\n{out}")
            return 1
        out = vm(inst, "exec", "rescue")
        r.check("`rescue` lists reboot and poweroff",
                "rescue reboot [previous] [force]" in out and "rescue poweroff [force]" in out, out[-300:])

        vm(inst, "exec", "mv /bin/init /bin/init.off", "sync")
        before = uptime(inst) or 0
        vm(inst, "exec", "rescue reboot", timeout=20)
        r.check("`rescue reboot` restarts", restarted_after(inst, before + 5))
        r.check("...into a boot with no init, at the kernel shell", poll(lambda: no_init(inst), 60, 2))
        log = vm(inst, "exec", "dmesg -n 800")
        r.check("the error line says why: /bin/init is missing",
                "could not spawn /bin/init (it is missing)" in log, log[-300:])
        warn = vm(inst, "exec", "rescue dmesg warn")
        levels = set(re.findall(r"<(\d)>", warn))
        err = vm(inst, "exec", "rescue dmesg err")
        r.check("`rescue dmesg err` -- what the banner names -- shows it too",
                "could not spawn /bin/init" in err and not re.search(r"<[4-7]>", err), err[-300:])
        r.check("`rescue dmesg warn` shows that line and nothing quieter than a warning",
                "could not spawn /bin/init" in warn and levels and levels <= {"0", "1", "2", "3", "4"},
                f"levels {sorted(levels)}")

        # The splash gives the screen up when init fails, not at its own
        # 30 s limit: until then the prompt and its advice are under the logo.
        off = re.search(r"splash: off", log)
        r.check("the splash is gone as soon as init failed", off and "nothing claimed the screen" not in log, log[-600:])
        r.check("the menu names init", bool(poll(lambda: "failed-start menu -- /bin/init" in
                                                 vm(inst, "exec", "dmesg -n 800"), 10, 1)), log[-300:])
        out = vm(inst, "exec", "rescue check")
        r.check("`rescue check` says a new system is needed, not a repair",
                re.search(r"init +it is missing", out) and "live disc" in out, out[-500:])
        qmp = QMPSession(port=port_guard.instance_qmp(inst))
        # Nothing to repair here: check, previous kernel, restart, turn off, prompt.
        qmp.send_key("5")
        r.check("...and its last row is the prompt, whose advice names it too",
                bool(poll(lambda: "tips shown -- /bin/init" in vm(inst, "exec", "dmesg -n 800"), 10, 1)))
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
        poll(lambda: "failed-start menu" in vm(inst, "exec", "dmesg -n 800"), 10, 1)
        before = uptime(inst) or 0
        qmp.combo(["ctrl", "alt", "delete"])
        r.check("Ctrl+Alt+Del restarts from the menu too", restarted_after(inst, before))
        poll(lambda: no_init(inst), 60, 2)

        # The rescue entry once: GRUB's next_entry, found by `kernel=previous`.
        before = uptime(inst) or 0
        out = vm(inst, "exec", "rescue reboot previous", timeout=20)
        r.check("`rescue reboot previous` names the entry and restarts",
                restarted_after(inst, before), out[-300:])
        words = vm(inst, "exec", "bootcfg")
        r.check("...into the previous-kernel entry (`kernel=previous` this boot)",
                "kernel=previous" in words.split("this boot's words:")[-1], words[-300:])
        env = vm(inst, "exec", "cat /boot/grub/grubenv")
        r.check("...once: GRUB emptied next_entry", re.search(r"^next_entry=.", env, re.M) is None,
                env[-200:])
        r.check("...and the kernel's write kept GRUB's other variables",
                "rescue_test_mark=kept" in env, env[-200:])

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
