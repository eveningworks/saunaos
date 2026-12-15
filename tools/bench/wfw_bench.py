#!/usr/bin/env python3
"""How long real work under Windows for Workgroups 3.11 takes w16's DOS layer, on the host.

    python3 tools/bench/wfw_bench.py                    # this checkout, best of 3
    python3 tools/bench/wfw_bench.py --perf             # and where the time goes
    python3 tools/bench/wfw_bench.py --exe A --exe B    # two builds, interleaved

The work is WinTach 1.0 (1992: a word processor's, a CAD program's, a
spreadsheet's and a paint program's drawing through GDI), started by WIN
from the reference VM's own C:\\WINDOWS in 386 enhanced mode -- WIN386,
paging, the VGA driver at 640x480 in 16 colours, its test set A4 -- and
run as `dos16_check run`, the DOS machine on the host. Neither is in the
repo: Windows comes from ../saunaos-other/win311-vm/win311.img (mtools),
WinTach from ../saunaos-other/benchmarks/wintach/files.

THE NUMBER IS HOST SECONDS, NOT WINTACH'S RPM. With no wall clock the
machine runs a fixed 100,000 instructions an emulated millisecond
(DOS16_CYCLES_MAX_FIXED), so the RPM WinTach shows is a 100-MIPS 486's
whatever the host; what a change moves is the host time that work took:
the run to the end less the same boot run alone. The final picture is
kept (--png) to read the RPM, and the run is a FAIL unless the Overall box
holds a score -- a build that broke something is not a faster one.
Compare builds on ONE host, best of several runs; a few percent is noise.

THE SAME WORK, PROVED: the host's clock is pinned for every run (time()
through LD_PRELOAD -- the RTC reads it, and a machine that saw another
second differs from the first one on), so a run is deterministic and its
memory digest (`--digest`) is printed; builds given together must agree,
or it is a FAIL -- a speed-up that changed what the guest did.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path

ROOT = toolpath.REPO
OTHER = os.path.join(os.path.dirname(ROOT), "saunaos-other")
REF_IMG = os.path.join(OTHER, "win311-vm", "win311.img")
WINTACH = os.path.join(OTHER, "benchmarks", "wintach", "files")
BOOT_MS = 24000          # WinTach's window up and idle (dev host: ~0.65 s of host time)
END_MS = 60000           # the four tests done (~40 s emulated) and idle after
KEYS = "{w%d}{alt}so" % BOOT_MS   # Start Benchmark > Overall RPM
# The Overall box (640x480): grey until a score is written in it in black.
SCORE_BOX = (492, 406, 604, 462)


def fixture(d):
    """C: for the run -- WINDOWS from the reference image, WINTACH beside it, GO.BAT."""
    for need, what in ((REF_IMG, "the reference VM's image"), (WINTACH, "WinTach's files")):
        if not os.path.exists(need):
            sys.exit(f"wfw_bench: {what} is not here ({need}) -- local files, never in the repo")
    if not shutil.which("mcopy"):
        sys.exit("wfw_bench: needs mtools (mcopy) to copy WINDOWS out of the image")
    subprocess.run(["mcopy", "-s", "-n", "-i", REF_IMG + "@@32256", "::/WINDOWS", d], check=True, capture_output=True)
    shutil.copytree(WINTACH, os.path.join(d, "WINTACH"))
    with open(os.path.join(d, "GO.BAT"), "w", newline="") as fh:
        fh.write("@ECHO OFF\r\nC:\r\nCD \\WINTACH\r\nC:\\WINDOWS\\WIN WINTACH\r\n")


PIN_C = "#include <time.h>\ntime_t time(time_t *t) { time_t v = 1765700000; if (t) *t = v; return v; }\n"


def pin_time(tmp):
    """A shared object answering time() with one second, for LD_PRELOAD."""
    src, so = os.path.join(tmp, "pin.c"), os.path.join(tmp, "pin.so")
    open(src, "w").write(PIN_C)
    subprocess.run(["gcc", "-shared", "-fPIC", "-o", so, src], check=True)
    return so


def run(exe, c, ms, pin, ppm=None, prefix=()):
    cmd = [*prefix, exe, "run", os.path.join(c, "GO.BAT"), "--c", c, "--mem", "16", "--ms", str(ms),
           "--cycles", "max", "--keys", KEYS, "--jit-stats", "--digest"]
    if ppm:
        cmd += ["--ppm", ppm]
    t = time.monotonic()
    r = subprocess.run(cmd, capture_output=True, text=True, errors="replace", env={**os.environ, "LD_PRELOAD": pin})
    took = time.monotonic() - t
    if not re.search(r"^running after", r.stdout, re.M):
        sys.exit(f"wfw_bench: {exe} did not run:\n{r.stdout[:600]}{r.stderr[-600:]}")
    return took, r.stdout


def scored(ppm):
    data = open(ppm, "rb").read()
    m = re.match(rb"P6\s+(\d+)\s+(\d+)\s+255\s", data)
    w, h = int(m.group(1)), int(m.group(2))
    if (w, h) != (640, 480):
        return False
    px = data[m.end():]
    x0, y0, x1, y1 = SCORE_BOX
    return any(px[(y * w + x) * 3:(y * w + x) * 3 + 3] == b"\0\0\0" for y in range(y0, y1) for x in range(x0, x1))


def insns(out):
    m = re.search(r"jit \d+ blocks, (\d+) of (\d+) instructions translated", out)
    return (int(m.group(1)), int(m.group(2))) if m else (0, 0)


def digest(out):
    m = re.search(r"^digest ([0-9a-f]+)", out, re.M)
    return m.group(1) if m else "?"


def perf_split(exe, c, tmp, pin):
    """perf's share by object (translated code is [JIT]) and the hottest functions, flat. A call graph wants
    --user-callchains and a frame-pointer build: at perf_event_paranoid 2 a plain -g is refused outright."""
    data = os.path.join(tmp, "perf.data")
    run(exe, c, END_MS, pin, prefix=("perf", "record", "-q", "-e", "cpu-clock", "-F", "4000", "-o", data, "--"))
    for sort, n in (("dso", 4), ("symbol", 25)):
        rep = subprocess.run(["perf", "report", "-i", data, "--sort", sort, "--stdio"], capture_output=True,
                             text=True).stdout
        rows = [ln for ln in rep.splitlines() if "%" in ln and not ln.lstrip().startswith("#")]
        print(f"  perf by {sort}:")
        for ln in rows[:n]:
            print("   ", re.sub(r"\[JIT\] tid \d+", "[translated]", ln.strip()))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--exe", action="append", help="a dos16_check to time (repeat to compare); "
                    "default: this checkout's, built by dos16_build.py into build/dos16")
    ap.add_argument("--runs", type=int, default=3, help="rounds, interleaved across --exe (default 3)")
    ap.add_argument("--perf", action="store_true", help="also perf's split of one run (the first --exe)")
    ap.add_argument("--png", help="save the last run's final picture here (WinTach's scores)")
    args = ap.parse_args()
    exes = args.exe
    if not exes:
        b = subprocess.run([sys.executable, os.path.join(ROOT, "tools/dev/dos16_build.py")], capture_output=True,
                           text=True)
        if b.returncode:
            sys.exit(f"wfw_bench: the build failed:\n{b.stdout[-2000:]}{b.stderr[-2000:]}")
        exes = [b.stdout.strip().splitlines()[-1]]
    with tempfile.TemporaryDirectory(prefix="wfw_bench.") as tmp:
        c = os.path.join(tmp, "c")
        os.makedirs(c)
        fixture(c)
        pin = pin_time(tmp)
        best = {e: None for e in exes}
        digests = {}
        for r in range(args.runs):
            for e in exes:
                boot, _ = run(e, c, BOOT_MS, pin)
                ppm = os.path.join(tmp, "end.ppm")
                total, out = run(e, c, END_MS, pin, ppm=ppm)
                if not scored(ppm):
                    sys.exit(f"wfw_bench: FAIL -- {e}: no Overall score after {END_MS} emulated ms "
                             f"(the picture: {ppm} is gone with the temp folder; rerun with --png)")
                work = total - boot
                tr, n = insns(out)
                idle = re.search(r"idle (\d+)%", out)
                digests.setdefault(e, set()).add(digest(out))
                print(f"  {e}: round {r + 1}: work {work:.2f} s (run {total:.2f} - boot {boot:.2f}), "
                      f"{n / 1e6:.0f}M instructions, {100 * tr / max(n, 1):.0f}% translated, "
                      f"idle {idle.group(1) if idle else '?'}%, digest {digest(out)}")
                if best[e] is None or work < best[e]:
                    best[e] = work
                if args.png:
                    from PIL import Image
                    Image.open(ppm).save(args.png)
        print("best:")
        for e in exes:
            print(f"  {best[e]:.2f} s  {e}")
        seen = set().union(*digests.values())
        if len(seen) != 1:
            print(f"wfw_bench: FAIL -- the runs' memory differs: {digests}")
            return 1
        if args.perf:
            perf_split(exes[0], c, tmp, pin)
    return 0


if __name__ == "__main__":
    sys.exit(main())
