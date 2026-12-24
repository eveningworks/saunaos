#!/usr/bin/env python3
"""The boot menu a person can reach: Shift held from power-on (Esc on UEFI,
whose firmware need not report Shift) shows it though its timeout is 0, and its rescue entry starts the kernel's own shell.

WHAT IT PROVES
--------------
  1. a start with nothing held goes straight to the system -- the control:
     a menu that always waits would pass 2;
  2. with Shift held from the reset the system does NOT start by itself:
     four seconds later the screen still shows the menu;
  3. the third entry, picked with the arrow keys, boots `target=rescue`
     into the kernel's shell with what to try above its prompt.

Runs on a COPY of disk.img; about 40 s.

    python3 tools/tests/sweep/boot_menu_test.py [--instance N] [--uefi] [--shot DIR]

POSITIVE CONTROL: drop the `keystatus` line from boot/grub.cfg -- 2 and 3
go red, 1 stays green.
"""

RUNNER = {"covers": "the boot menu shown by a held Shift, and its rescue entry"}

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from harness import copy_disk, poll  # noqa: E402
import port_guard  # noqa: E402
from qmp_test import QMPSession  # noqa: E402
from PIL import Image  # noqa: E402

REPO = os.path.dirname(toolpath.TOOLS)
VM = toolpath.tool("vm.py")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--instance", type=int, default=6)
    ap.add_argument("--uefi", action="store_true", help="through OVMF instead of the BIOS")
    ap.add_argument("--shot", metavar="DIR", help="keep pictures of the menu and the shell here")
    a = ap.parse_args()
    fails = 0

    def vm(*args, timeout=30):
        try:
            p = subprocess.run([sys.executable, VM, "--instance", str(a.instance), *args], cwd=REPO,
                               capture_output=True, text=True, timeout=timeout)
            return p.stdout + p.stderr
        except subprocess.TimeoutExpired:
            return ""

    def check(what, ok, detail=""):
        nonlocal fails
        fails += not ok
        print(f"  {'ok  ' if ok else 'FAIL'}  {what}" + (f"\n          {detail[-400:]}" if not ok else ""), flush=True)

    with tempfile.TemporaryDirectory(prefix="boot_menu_") as tmp:
        disk = os.path.join(tmp, "disk.img")
        copy_disk(os.path.join(REPO, "disk.img"), disk)
        try:
            out = vm("--disk", disk, "--reboot", *(["--uefi"] if a.uefi else []), "start", timeout=180)
            check("with nothing held it starts by itself", "vm: ready" in out, out)
            if fails:
                return 1
            q = QMPSession(port=port_guard.instance_qmp(a.instance))
            key = "esc" if a.uefi else "shift"
            q.key_down(key)
            q._cmd({"execute": "system_reset"})
            # A real key repeats while held; the firmware's own reset of the
            # keyboard loses a single press.
            end = time.time() + (12 if a.uefi else 5)
            while time.time() < end:
                q.key_down(key)
                time.sleep(0.1)     # sleep-ok: the key's repeat rate
            q.key_up(key)
            # BY THE SCREEN, never by asking the guest: UEFI firmware takes the
            # serial ports as keyboards, and a question's Enter there picked
            # the first entry. GRUB's menu is text in two colours; the boot
            # logo and the desktop are not.
            time.sleep(4)           # sleep-ok: that it does NOT start is what is watched
            menu = os.path.join(tmp, "menu.png")
            q.screenshot(menu)
            colours = len(Image.open(menu).convert("RGB").getcolors(1 << 24))
            check(f"{key} held: the menu waits, nothing starts", 2 <= colours <= 4, f"{colours} colours on the screen")
            if a.shot:
                os.makedirs(a.shot, exist_ok=True)
                shutil.copy(menu, a.shot)
            for k in ("down", "down", "ret"):
                q.send_key(k)
                time.sleep(0.3)     # sleep-ok: GRUB redraws, and shows nothing a tool can read
            log = poll(lambda: (lambda o: o if "tips shown" in o else "")(vm("exec", "rescue dmesg", timeout=8)), 60, 1)
            check("its third entry is the rescue shell, with what to try", "boot target 'rescue'" in log, log[-400:])
            if a.shot:
                q.screenshot(os.path.join(os.path.abspath(a.shot), "rescue.png"))
        finally:
            vm("stop", "--hard")
    print("boot_menu_test: " + ("PASS" if not fails else f"FAIL ({fails})"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
