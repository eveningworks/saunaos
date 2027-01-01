#!/usr/bin/env python3
"""tools/tests/sweep/reboot_mode_test.py -- which reset `kernel.reboot_mode` picks.

A restart is the firmware's ordinary reset unless this boot had a USB fault
only a loss of power clears (usb_power_cycle_reason(), docs/commands/reboot.md);
then it is the chipset's full reset. Two guests side by side, each on its own
disk copy, judged from the kernel's last lines in a file-backed serial log,
because the machine they describe is gone by then:

  1. `auto`, the default, on a machine with no USB fault: the ordinary reset;
  2. `cold`: the full reset, port 0xCF9.

On q35: the default `pc` machine's tables name no reset register at all.
Each must also END the guest (-no-reboot), so a reset that did nothing fails.
What a guest cannot show is the power going off: that is measured on hardware.

    python3 tools/tests/sweep/reboot_mode_test.py [--instance N]

It uses slots N and N+1. POSITIVE CONTROL: each guest is the other's -- a
kernel that ignores the mode fails one of them.
"""

RUNNER = {"covers": "a restart's reset: ordinary by default, the full one at kernel.reboot_mode=cold"}

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
REPO = os.path.dirname(toolpath.TOOLS)
VM = toolpath.tool("vm.py")
from harness import copy_disk, poll  # noqa: E402

FULL = "acpi: full reset via port 0xcf9"
PLAIN = "acpi: reset via"


def vm(inst, *args, timeout=300):
    p = subprocess.run([sys.executable, VM, "--instance", str(inst), *args], cwd=REPO,
                       capture_output=True, text=True, timeout=timeout)
    return p.stdout + p.stderr


def restart_in(mode, inst, tmp):
    """Boot, set `mode` (None leaves the default), restart: (value read, ended, log)."""
    disk, log = (os.path.join(tmp, f"{inst}.{x}") for x in ("img", "log"))
    copy_disk(os.path.join(REPO, "disk.img"), disk)
    try:
        if "ready" not in vm(inst, "--machine", "q35", "--disk", disk, "--serial-log", log, "start"):
            return "no boot", False, ""
        if mode:
            vm(inst, "exec", f"config set kernel.reboot_mode {mode}")
        value = vm(inst, "exec", "config get kernel.reboot_mode")
        try:
            vm(inst, "exec", "reboot", timeout=40)
        except subprocess.TimeoutExpired:
            pass
        gone = poll(lambda: any(w in vm(inst, "status") for w in ("not running", "stopped")), 30)
        with open(log, "rb") as f:
            return value, bool(gone), f.read().decode("utf-8", "replace")
    finally:
        vm(inst, "stop")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--instance", type=int, default=0)
    a = ap.parse_args()
    tmp = tempfile.mkdtemp(prefix="reboot_mode_test_")
    fails = 0

    def check(what, ok, detail=""):
        nonlocal fails
        fails += not ok
        print(f"  {'PASS' if ok else 'FAIL'}  {what}" + (f"   {detail}" if detail and not ok else ""))

    print("reboot_mode_test: checks")
    try:
        with ThreadPoolExecutor(2) as pool:
            auto = pool.submit(restart_in, None, a.instance, tmp)
            cold = pool.submit(restart_in, "cold", a.instance + 1, tmp)
            (av, ag, al), (cv, cg, cl) = auto.result(), cold.result()
        check("the mode is auto at boot", "auto" in av, av[-200:])
        check("auto, no USB fault: the ordinary reset, and the guest ended",
              ag and PLAIN in al and FULL not in al, al[-400:])
        check("the mode reads back cold", "cold" in cv, cv[-200:])
        check("cold: the full reset, and the guest ended", cg and FULL in cl, cl[-400:])
        check("the full reset was enough: no second one was tried", PLAIN not in cl, cl[-400:])
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print(f"reboot_mode_test: {'PASSED' if not fails else f'FAILED ({fails})'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
