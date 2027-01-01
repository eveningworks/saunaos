#!/usr/bin/env python3
"""Disks shows what a drive is made of: an SSD, a hard disk, or neither when it does not say.

Two boots of a guest with two SATA disks. QEMU's `rotation_rate` is
IDENTIFY word 217, the drive's own word: 1 and 7200 in the first boot,
nothing in the second. Disks logs the icon it draws for each drive
(drive_icon(), what the card calls), and RAM volumes keep theirs.

A version that guessed from TRIM support would still pass the first boot's
SSD: both disks claim TRIM in both boots, and the second expects the plain
drive.

    python3 tools/tests/sweep/disks_icons_test.py [--instance N] [--kvm] [--shot FILE]
"""

RUNNER = {"covers": "Disks' icon for an SSD, a hard disk, and a drive that does not say"}

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import port_guard  # noqa: E402
from gui_debug import DebugConsole, enter_gui  # noqa: E402
from harness import Results, copy_disk, poll  # noqa: E402
from qmp_test import QMPSession  # noqa: E402

REPO = toolpath.REPO


def icons(args, tmp, rpm, res, shot=None):
    """{drive: icon} as Disks logged them on one boot."""
    root, extra = os.path.join(tmp, "root.img"), os.path.join(tmp, "extra.img")
    copy_disk("disk.img", root, cwd=REPO)
    with open(extra, "wb") as f:
        f.truncate(64 << 20)
    said = [] if rpm is None else ["--disk-rpm", str(rpm[0]), "--extra-disk-rpm", str(rpm[1])]

    def vm(*argv):
        r = subprocess.run([sys.executable, toolpath.tool("vm.py"), "--instance", str(args.instance), "--disk", root,
                            "--disk-kind", "ahci", "--extra-disk", extra, "--extra-disk-kind", "ahci", *said,
                            *(["--kvm"] if args.kvm else []), *argv],
                           cwd=REPO, capture_output=True, text=True, check=False, timeout=300)
        return r.stdout + r.stderr

    vm("stop")
    if not res.check(f"the guest came up ({rpm})", "ready" in vm("start")):
        return {}
    got = {}
    try:
        qmp = QMPSession(port=port_guard.instance_qmp(args.instance))
        sock = port_guard.instance_sock(args.instance)
        enter_gui(qmp, sock)
        dbg = DebugConsole(sock)
        try:
            dbg.send("gui spawn /bin/wm/apps/disks")

            def read():
                for line in dbg.logs("disks: icon"):
                    m = re.search(r"disks: icon (\S+) (\S+)", line)
                    if m:
                        got[m.group(1)] = m.group(2)
                return "ahci0" in got and "ahci1" in got
            res.check("Disks lists both drives", poll(read, 30))
            if shot:
                poll(lambda: dbg.window("Disks"), 20)
                dbg.settle()
                qmp.screenshot(shot)
        finally:
            dbg.close()
    finally:
        vm("stop")
    return got


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--instance", type=int, default=None)
    ap.add_argument("--kvm", action="store_true")
    ap.add_argument("--shot", metavar="FILE", help="keep a picture of the first boot's window")
    args = ap.parse_args()
    if args.instance is None:
        args.instance = port_guard.find_free_instance()
    res = Results()
    tmp = tempfile.mkdtemp(prefix="disks-icons-", dir=os.path.join(REPO, "build"))
    try:
        got = icons(args, tmp, (1, 7200), res, args.shot)
        res.check("a disk that does not spin is an SSD", got.get("ahci0") == "drive-ssd", str(got))
        res.check("one at 7200 rpm is a hard disk", got.get("ahci1") == "drive-hdd", str(got))
        res.check("a RAM volume is neither", got.get("/tmp") == "drive-ram", str(got))
        got = icons(args, tmp, None, res)
        res.check("drives that do not say are plain drives",
                  got.get("ahci0") == "drive" and got.get("ahci1") == "drive", str(got))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return res.finish("disks_icons_test")


if __name__ == "__main__":
    sys.exit(main())
