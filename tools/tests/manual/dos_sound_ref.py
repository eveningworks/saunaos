#!/usr/bin/env python3
"""tools/tests/manual/dos_sound_ref.py -- sbdemo.com on the MS-DOS 6.22 reference VM, beside w16.

WHY THIS EXISTS
---------------
w16's Sound Blaster 16, DMA controllers and OPL (userland/utils/w16/sb16.c, dma16.c) are checked
against our own expectations by dos16_hostcheck.py; this runs the SAME program,
userland/utils/w16/samples/dos/sbdemo.asm, on another machine -- the maintainer's MS-DOS 6.22 VM
(~/CodingProjects/saunaos-other, local only) with QEMU's sb16, adlib and PC speaker -- and reports
what each part printed there and the tones the VM played, so a difference is seen rather than
assumed. QEMU is itself an emulation: where it and w16 differ, the hardware's documentation
decides (docs/design/dos-design.md, "Stage 3 as built", lists the differences found).

WHAT IT DOES
------------
Assembles sbdemo.com, puts it on a scratch copy of the reference disk with an AUTOEXEC.BAT that
runs each part (D, S, P, W, F) and appends its line to C:\\SBREF.TXT, boots it headless with the
three devices recorded into one WAV, waits for the file's last line, and prints both.

    python3 tools/tests/manual/dos_sound_ref.py [--keep]

Needs qemu-system-i386, nasm and mtools. Prints a line and exits 0 when the reference image is
not on this machine.
"""

RUNNER = {
    "covers": "sbdemo.com on the MS-DOS 6.22 reference VM with QEMU's sb16 and adlib",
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
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from harness import poll, scratch_dir  # noqa: E402
import tree_lock  # noqa: E402
from audio_test import tones  # noqa: E402

REPO = os.path.dirname(toolpath.TOOLS)
W311 = os.path.expanduser(os.environ.get("SAUNAOS_W311", "~/CodingProjects/saunaos-other/win311"))
REF_IMG = os.path.join(os.path.dirname(W311), "win311-vm", "win311.img")
PART_OFFSET = 63 * 512                                 # its one FAT16 partition, from sector 63
PARTS = "DSPWF"
AUTOEXEC = ("C:\\DOS\\SMARTDRV.EXE /X\r\n@ECHO OFF\r\nPROMPT $p$g\r\nPATH C:\\WINDOWS;C:\\DOS\r\n"
            "SET TEMP=C:\\DOS\r\nSET BLASTER=A220 I7 D1 H5 T6\r\n" +
            "".join(f"ECHO {p}: >> C:\\SBREF.TXT\r\nC:\\SBDEMO {p} >> C:\\SBREF.TXT\r\n" for p in PARTS) +
            "ECHO END >> C:\\SBREF.TXT\r\n")


def mread(img, name):
    r = subprocess.run(["mtype", "-i", f"{img}@@{PART_OFFSET}", f"::/{name}"], capture_output=True, text=True,
                       errors="replace")
    return r.stdout if r.returncode == 0 else ""


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--keep", action="store_true", help="keep the scratch folder (the WAV) and print it")
    args = ap.parse_args()
    if not os.path.exists(REF_IMG):
        print(f"dos_sound_ref: no reference image at {REF_IMG}: skipped")
        return 0
    tree_lock.hold("dos_sound_ref")                    # it assembles the tree's sbdemo.asm
    tmp = scratch_dir("dos_sound_ref_", keep=args.keep)
    img, wav, pid, qmp = (os.path.join(tmp, n) for n in ("ref.img", "ref.wav", "qemu.pid", "qmp.sock"))
    com, bat = os.path.join(tmp, "sbdemo.com"), os.path.join(tmp, "autoexec.bat")
    subprocess.run(["nasm", "-f", "bin", os.path.join(REPO, "userland/utils/w16/samples/dos/sbdemo.asm"), "-o", com],
                   check=True)
    subprocess.run(["cp", "--reflink=auto", "--sparse=always", REF_IMG, img], check=True)
    with open(bat, "w", newline="") as fh:
        fh.write(AUTOEXEC)
    for src, name in ((com, "SBDEMO.COM"), (bat, "AUTOEXEC.BAT")):
        subprocess.run(["mcopy", "-o", "-i", f"{img}@@{PART_OFFSET}", src, f"::/{name}"], check=True)
    subprocess.run(["mdel", "-i", f"{img}@@{PART_OFFSET}", "::/SBREF.TXT"], capture_output=True)
    qemu = subprocess.Popen(
        ["qemu-system-i386", "-machine", "pc,pcspk-audiodev=snd", "-cpu", "486", "-m", "32",
         "-drive", f"file={img},format=raw,if=ide,index=0", "-boot", "c", "-vga", "std", "-rtc", "base=localtime",
         "-nic", "none", "-display", "none", "-audiodev", f"wav,id=snd,path={wav}",
         "-device", "sb16,audiodev=snd,irq=7", "-device", "adlib,audiodev=snd",
         "-qmp", f"unix:{qmp},server,nowait", "-pidfile", pid])
    try:
        # SMARTDRV /X writes through, so the file is on the image as each part ends.
        done = poll(lambda: "END" in mread(img, "SBREF.TXT"), 120)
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
    print("On the MS-DOS 6.22 reference VM (QEMU's sb16, adlib and PC speaker):")
    for line in mread(img, "SBREF.TXT").splitlines():
        if line.strip() and line.strip() != "END":
            print(f"  {line.rstrip()}")
    print("  tones: " + ", ".join(f"{hz:.1f} Hz for {ms} ms" for hz, ms in tones(wav)))
    if not done:
        print("dos_sound_ref: the VM did not finish the parts within 2 minutes")
    if not args.keep:
        shutil.rmtree(tmp, ignore_errors=True)
    else:
        print(f"  kept: {tmp}")
    return 0 if done else 1


if __name__ == "__main__":
    sys.exit(main())
