#!/usr/bin/env python3
"""tools/tests/manual/dos_ref.py -- DOS programs on the MS-DOS 6.22 reference VM, as an oracle for w16.

WHY THIS EXISTS
---------------
dos16_hostcheck.py checks w16's DOS machine against what its test programs expect; this runs the SAME
programs on the maintainer's MS-DOS 6.22 VM (~/CodingProjects/saunaos-other, local only) in QEMU and
prints what each wrote, so w16 is compared with a real DOS on an emulated 486 instead of with our own
reading of the books. Its CONFIG.SYS loads HIMEM alone, no EMM386: real mode is bare, as w16's
`HIMEM only: real mode` memory manager makes it -- what tools/w16/dos/unreal.asm and rawpm.asm need.
QEMU is an emulation too: where it and w16 differ, the 386's documentation decides.

WHAT IT DOES
------------
Assembles each .asm (or takes a .COM/.EXE as it is), copies them onto a scratch copy of the reference
disk, in a folder of their own (C:\\REFRUN), with an AUTOEXEC.BAT that runs each there with its output
appended to C:\\REF.TXT, boots it headless,
waits for the file's last line, and prints each program's lines.

    python3 tools/tests/manual/dos_ref.py tools/w16/dos/unreal.asm tools/w16/dos/rawpm.asm

Needs qemu-system-i386, nasm and mtools. Prints a line and exits 0 when the reference image is not on
this machine.
"""

RUNNER = {
    "covers": "any DOS program on the MS-DOS 6.22 reference VM (HIMEM alone), its output printed",
    "manual": "needs the maintainer's local MS-DOS 6.22 image, which never enters the repo",
}

import argparse
import json
import os
import shutil
import signal
import socket
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from harness import poll, scratch_dir  # noqa: E402
import tree_lock  # noqa: E402
from dos_sound_ref import REF_IMG, PART_OFFSET, mread  # noqa: E402

AUTOEXEC_HEAD = "C:\\DOS\\SMARTDRV.EXE /X\r\n@ECHO OFF\r\nPATH C:\\WINDOWS;C:\\DOS\r\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("programs", nargs="+", help=".asm files to assemble, or .COM/.EXE files to run as they are")
    ap.add_argument("--keep", action="store_true", help="keep the scratch folder and print it")
    args = ap.parse_args()
    if not os.path.exists(REF_IMG):
        print(f"dos_ref: no reference image at {REF_IMG}: skipped")
        return 0
    tree_lock.hold("dos_ref")                          # it assembles the tree's programs
    tmp = scratch_dir("dos_ref_", keep=args.keep)
    img, pid, qmp = (os.path.join(tmp, n) for n in ("ref.img", "qemu.pid", "qmp.sock"))
    subprocess.run(["cp", "--reflink=auto", "--sparse=always", REF_IMG, img], check=True)
    # Each program runs in a folder of its own, C:\\REFRUN, as dos16_hostcheck gives each its own C:.
    subprocess.run(["mmd", "-i", f"{img}@@{PART_OFFSET}", "::/REFRUN"], check=True)
    names, bat = [], AUTOEXEC_HEAD + "CD \\REFRUN\r\n"
    for p in args.programs:
        base = os.path.splitext(os.path.basename(p))[0].upper()[:8]
        if p.endswith(".asm"):
            out = os.path.join(tmp, base + ".COM")
            subprocess.run(["nasm", "-f", "bin", p, "-o", out], check=True)
        else:
            out = p
        dos = base + os.path.splitext(out)[1].upper()
        subprocess.run(["mcopy", "-o", "-i", f"{img}@@{PART_OFFSET}", out, f"::/REFRUN/{dos}"], check=True)
        names.append(dos)
        bat += (f"ECHO == {dos} >> C:\\REF.TXT\r\n{dos} >> C:\\REF.TXT\r\n"
                "IF ERRORLEVEL 1 ECHO ended non-zero >> C:\\REF.TXT\r\n")
    bat += "ECHO END >> C:\\REF.TXT\r\n"
    with open(os.path.join(tmp, "autoexec.bat"), "w", newline="") as fh:
        fh.write(bat)
    subprocess.run(["mcopy", "-o", "-i", f"{img}@@{PART_OFFSET}", os.path.join(tmp, "autoexec.bat"),
                    "::/AUTOEXEC.BAT"], check=True)
    subprocess.run(["mdel", "-i", f"{img}@@{PART_OFFSET}", "::/REF.TXT"], capture_output=True)
    qemu = subprocess.Popen(
        ["qemu-system-i386", "-cpu", "486", "-m", "32", "-drive", f"file={img},format=raw,if=ide,index=0",
         "-boot", "c", "-vga", "std", "-rtc", "base=localtime", "-nic", "none", "-display", "none",
         "-qmp", f"unix:{qmp},server,nowait", "-pidfile", pid])
    try:
        done = poll(lambda: "END" in mread(img, "REF.TXT"), 120)
    finally:
        try:
            s = socket.socket(socket.AF_UNIX)
            s.connect(qmp)
            f = s.makefile("rw")
            f.readline()
            for cmd in ("qmp_capabilities", "quit"):
                f.write(json.dumps({"execute": cmd}) + "\n")
                f.flush()
                f.readline()
        except OSError:
            pass
        try:
            qemu.wait(timeout=20)
        except subprocess.TimeoutExpired:
            os.kill(qemu.pid, signal.SIGTERM)          # the PID we started, never a name
            qemu.wait(timeout=20)
    print("On the MS-DOS 6.22 reference VM (HIMEM alone, QEMU's 486):")
    for line in mread(img, "REF.TXT").splitlines():
        if line.strip() and line.strip() != "END":
            print(f"  {line.rstrip()}")
    if not done:
        print("dos_ref: the VM did not finish within 2 minutes")
    if not args.keep:
        shutil.rmtree(tmp, ignore_errors=True)
    else:
        print(f"  kept: {tmp}")
    return 0 if done else 1


if __name__ == "__main__":
    sys.exit(main())
