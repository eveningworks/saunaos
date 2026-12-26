#!/usr/bin/env python3
"""Drive Disk Mark (userland/apps/apps/diskmark/diskmark.c) and assert on it.

THE APP DOES NO I/O ITSELF -- it spawns /bin/diskbench and polls what
that prints, so this also covers the spawn, the report file and the
reap. The version that ran the passes in its own event loop sat at
"Disk Mark (Not Responding)" for the length of a pass, which is why the
title-bar control below is not optional.

THE LOAD-BEARING CHECK IS THE NUMBERS, NOT THE RUN FINISHING. A build
whose throughput arithmetic truncated to zero logged "all four passes
complete" and drew four tiles reading `0.0 MB/s`, with correct IOPS
beside them -- everything an "it ran" check looks at was green. So every
result is parsed and required to be positive.

AND THE NUMBERS MUST BE DRAWN, not merely logged. That is the
Calculator-with-invisible-buttons failure (docs/gui-guidelines.md): the
ring-3 Calculator shipped with no visible buttons at all because every
check asserted that clicking one changed the display, which it did. So
the tiles are compared as PIXELS before and after the run, with the
window CHROME sampled the same way as a control -- a frame that changed
everywhere is a repaint, not a result.

THE RUN'S CHART, THE HISTORY AND STOP: the chart reports how many
samples and phase marks it holds, the finished run must be a line in
/home/user/.local/state/diskmark/history that F9 shows, and a second run stopped with
Esc must be killed, reaped and leave no files.

THE SIZE AND THE LOCATION: a custom size through its dialog, and a
folder through "Choose folder..." -- run in, remembered, and refused or
dropped once it can no longer hold a disk test.

GEOMETRY COMES FROM THE CLIENT (`diskmark: layout ...`), never
re-derived here. Hand-computed coordinates cost two build-and-test
cycles while this app was being written -- the click landed inside the
button and nothing happened, because the app had declared its widgets
for DRAWING and not for INPUT, and a wrong-looking coordinate was the
first thing suspected.

Usage (the VM must already be up):

    python3 tools/lib/vm.py start
    python3 tools/tests/sweep/diskmark_test.py
    python3 tools/lib/vm.py stop
"""

RUNNER = {"covers": "the Disk Mark GUI benchmark", "shared_vm": True}


import argparse
import os
import re
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui          # noqa: E402
from qmp_test import QMPSession                        # noqa: E402
import port_guard  # noqa: E402
from harness import poll  # noqa: E402

DEFAULT_SOCK = ".vm.serial"
TITLE = "Disk Mark"
# Four passes over 16 MiB on an emulated disk. Generous: the tool waits
# on the app's OWN completion line, so this only bounds a hang.
RUN_TIMEOUT_S = 240.0

PROFILES = ["SEQ Q1T1 READ", "SEQ Q1T1 WRITE",
            "RND4K Q1T1 READ", "RND4K Q1T1 WRITE"]


def layout_of(lines):
    """The rects the client reported, content-relative."""
    run, tiles = None, {}
    for line in lines:
        if "diskmark: layout " not in line:
            continue
        p = line.split("diskmark: layout ", 1)[1].split()
        if p[0] == "run" and len(p) >= 5:
            run = tuple(int(v) for v in p[1:5])
        elif p[0] == "tile" and len(p) >= 6:
            tiles[int(p[1])] = tuple(int(v) for v in p[2:6])
    return run, tiles


def this_run(text):
    """The log from THIS run's spawn onward.

    `dmesg` returns the whole ring, so an earlier run's "all four passes
    complete" satisfies a naive grep -- which is exactly what happened:
    the tool declared success on a stale line, screenshotted mid-run and
    then failed three cleanup checks because the child was still going.
    Every assertion below therefore reads only from the last spawn.
    """
    marker = "diskmark: spawned"
    i = text.rfind(marker)
    return text[i:] if i >= 0 else ""


def results_of(text):
    """{profile: (mbps, detail)} from the client's own result lines."""
    out = {}
    for m in re.finditer(r"diskmark: result (.+?) = ([\d.]+) MB/s (.*)", text):
        out[m.group(1).strip()] = (float(m.group(2)), m.group(3).strip())
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)   # --instance N, or the legacy --sock/--qmp-port
    ap.add_argument("--logs", default=None, help="directory for screenshots")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "diskmark_test")

    # Never the current directory: run from the checkout, that left two
    # untracked screenshots in the repository's root.
    tmp = args.logs or tempfile.mkdtemp(prefix="diskmark_test-")
    os.makedirs(tmp, exist_ok=True)

    checks = []

    def check(name, ok, detail=""):
        checks.append((name, ok))
        print(f"  {'ok  ' if ok else 'FAIL'}  {name}" + (f"  -- {detail}" if detail and not ok else ""))

    qmp = QMPSession(port=args.qmp_port)
    # enter_gui() takes the SESSION, not the port -- and it is what turns
    # `desktop.layout_log` on for every tool, before any app starts. It
    # opens its own console on the socket, so it goes BEFORE this tool's:
    # two consoles on one socket steal each other's replies, and the
    # setting write was lost that way while ulogf() hid it.
    enter_gui(qmp, sock=args.sock)
    con = DebugConsole(args.sock)

    con.open_app(TITLE)
    con.settle()

    wins = con.send("gui windows")
    check("the window opened", TITLE in wins)

    # Content origin, so the client's content-relative rects can be
    # turned into screen coordinates.
    content = None
    for line in wins.splitlines():
        if TITLE in line:
            nums = [int(v) for v in re.findall(r"-?\d+", line)]
            # z, x, y, w, h, then content x/y/w/h
            if len(nums) >= 9:
                content = (nums[5], nums[6], nums[7], nums[8])
    check("the window reported its content rect", content is not None)
    if not content:
        return 1
    ox, oy, cw, ch = content

    log = con.send("sh dmesg")
    run_rect, tiles = layout_of(log.splitlines())
    check("the client reported its Run button's geometry", run_rect is not None)
    check("the client reported four tile rects", len(tiles) == 4,
          f"{len(tiles)} reported")
    if not run_rect or len(tiles) != 4:
        return 1

    # A tile's interior, in screen coordinates, inset past its border.
    def tile_box(i):
        x, y, w, h = tiles[i]
        return (ox + x + 2, oy + y + 2, ox + x + w - 2, oy + y + h - 2)

    before = os.path.join(tmp, "diskmark_before.png")
    after = os.path.join(tmp, "diskmark_after.png")
    qmp.screenshot(before)

    # Click Run, at the rect the CLIENT reported.
    rx, ry, rw, rh = run_rect
    con.click(ox + rx + rw // 2, oy + ry + rh // 2)

    deadline = time.time() + RUN_TIMEOUT_S
    done = False
    log = ""
    while time.time() < deadline:
        time.sleep(4)
        log = this_run(con.send("sh dmesg"))
        if "diskmark: all four passes complete" in log:
            done = True
            break
        if "diskbench failed" in log or "could not start" in log:
            break
    check("the run completed", done)

    results = results_of(log)
    check("all four profiles reported a result", len(results) == 4,
          f"{sorted(results)}")

    # THE ONE THAT CATCHES A ZERO. Every result must be positive; a
    # build with broken arithmetic passes every check above.
    zeros = [n for n, (mbps, _) in results.items() if mbps <= 0.0]
    check("no profile reported 0 MB/s", not zeros, f"zero: {zeros}")

    # The random profiles carry IOPS and a latency; the sequential ones
    # deliberately do not -- MB/s at 1 MiB is the figure that means
    # something there.
    rnd_ok = all("IOPS" in results.get(p, (0, ""))[1] for p in PROFILES[2:])
    seq_ok = all("IOPS" not in results.get(p, (0, ""))[1] for p in PROFILES[:2])
    check("the random profiles report IOPS and latency", rnd_ok)
    check("the sequential ones do not", seq_ok)

    qmp.screenshot(after)

    # DRAWN, not just logged. Every tile must differ from its own
    # before-image; the TITLE BAR must not, which is the control that
    # separates "the results were painted" from "the window repainted".
    try:
        from PIL import Image
    except ImportError:
        print("  skip  the results are actually drawn -- Pillow not installed")
    else:
        b = Image.open(before).convert("RGB")
        a = Image.open(after).convert("RGB")
        changed = []
        for i in range(4):
            box = tile_box(i)
            changed.append(list(b.crop(box).getdata()) != list(a.crop(box).getdata()))
        check("every tile was repainted with its result", all(changed),
              f"unchanged: {[i for i, c in enumerate(changed) if not c]}")

        chrome = (ox, oy - 18, ox + cw, oy - 4)   # the title bar, above the content
        check("the title bar did NOT change (the control)",
              list(b.crop(chrome).getdata()) == list(a.crop(chrome).getdata()))

    # SELF-CLEANING. The temp file is the only litter this app can leave,
    # and the size picker exists to bound it.
    # TWO directories now: the worker's scratch is on real storage
    # (/var/tmp) because a disk benchmark against a ramfs measures
    # memcpy, while the report the GUI polls is ordinary runtime litter.
    ls = con.send("sh ls /var/tmp") + con.send("sh ls /tmp")
    # BOTH of them: the worker's scratch file and the report the GUI
    # polls. An interrupted run leaving either behind is the litter the
    # size picker exists to bound.
    check("the worker's temp file was removed", "diskmark.tmp" not in ls)
    check("the report file was removed", "diskmark.out" not in ls)

    # The child must be REAPED, not left a zombie -- the GUI polls with
    # sys_waitpid_nohang() and a missed reap is a slot that never returns.
    ps = con.send("sh ps")
    check("the diskbench child was reaped", "diskbench" not in ps)

    # And each result logged EXACTLY ONCE. The drain re-reads the whole
    # report every tick and is idempotent by design, so a show_result()
    # that did not check for "unchanged" reprinted every result on every
    # tick and buried dmesg.
    once = all(log.count(f"diskmark: result {p} ") <= 1 for p in PROFILES)
    check("each result was logged once, not every tick", once)

    # THE RUN'S GRAPH: a trace with the four phases marked. Each phase
    # is at least two points (a short one is drawn as its result), so a
    # chart that never received a sample has fewer than eight.
    chart = None
    for line in con.send("sh dmesg").splitlines():
        m = re.search(r"diskmark: layout chart (-?\d+) (-?\d+) (\d+) (\d+) samples (\d+) marks (\d+)", line)
        if m:
            chart = [int(v) for v in m.groups()]
    check("the chart reported its rect, samples and marks", chart is not None)
    if chart:
        check("the chart holds the run (eight samples or more)", chart[4] >= 8,
              f"{chart[4]} samples")
        check("...with the four phases marked", chart[5] == 4, f"{chart[5]} marks")

    # THE HISTORY: the finished run is a line in the file, and F9 shows it.
    hist = con.send("sh cat /home/user/.local/state/diskmark/history")
    rows = [l.split() for l in hist.splitlines() if len(l.split()) == 12 and l.split()[0].isdigit()]
    check("the finished run was added to the history", any(r[1] == "16" for r in rows),
          f"{len(rows)} rows")
    # The WHOLE log, not its tail: the table is one line among a frame's
    # dozens, and the items logged after it pushed it out of a last-60
    # window. It is never shown before F9, which the first read proves.
    def history_logged():
        return "diskmark: layout history " in con.send("sh dmesg")
    hidden = not history_logged()
    con.send("gui key 0xf79f")   # F9
    con.settle()
    check("F9 shows the history table", hidden and history_logged(),
          "already logged before F9" if not hidden else "")
    con.send("gui key 0xf79f")
    con.settle()

    def last_rect(name):
        rect = None
        for line in con.send("sh dmesg").splitlines():
            if f"diskmark: layout {name} " in line:
                nums = line.split(f"diskmark: layout {name} ", 1)[1].split()
                if len(nums) >= 4 and all(n.lstrip("-").isdigit() for n in nums[:4]):
                    rect = tuple(int(n) for n in nums[:4])
        return rect

    def centre(r):
        return (ox + r[0] + r[2] // 2, oy + r[1] + r[3] // 2)

    def choose_size_row(down):
        """Open the size dropdown and walk to a row: Down `down` times
        from the top (Up saturates there first), then Enter."""
        con.click(*centre(last_rect("size")))
        for _ in range(8):
            con.key("0xf780", settle=False)   # Up
        for _ in range(down):
            con.key("0xf781", settle=False)   # Down
        con.key("0x0d")

    # STOP: a second run, stopped once it has started. The child is killed
    # AND reaped, and its scratch file goes with it -- diskbench has no
    # handler. AT THE LARGEST PRESET, so it is still running whatever the
    # host's speed: 16 MiB finished inside the fixed second this used to
    # wait, so Esc found nothing to stop and the check failed every run on
    # an idle host. Killed at once, the size costs nothing.
    # The LAST spawn's line, never a count of them: the ring drops the first
    # run's as this one's arrives.
    def last_spawn():
        return this_run(con.send("sh dmesg")).split("\n", 1)[0]
    spawned = last_spawn()
    choose_size_row(4)                                   # 1024 MiB
    con.click(ox + rx + rw // 2, oy + ry + rh // 2)
    started = poll(lambda: last_spawn() not in ("", spawned), 15)
    check("the run to stop has started", bool(started))
    con.send("gui key 0x1b")   # Esc is Stop
    stopped = poll(lambda: "diskmark: stopped" in this_run(con.send("sh dmesg")), 30, step=1.0)
    check("Esc stops a run", bool(stopped))
    ls = con.send("sh ls /var/tmp") + con.send("sh ls /tmp")
    check("...and the stopped run left no files", "diskmark.tmp" not in ls and "diskmark.out" not in ls)
    check("...and its child was reaped", "diskbench" not in con.send("sh ps"))
    choose_size_row(0)                                   # 16 MiB again for what follows

    # THE TEST SIZE: the dropdown's last row, Custom..., opens a dialog
    # bounded by the volume's room; OK sets the size, which survives a
    # restart (/home/user/.config/diskmark.conf). Nothing here RUNS a large size -- a
    # GiB is minutes under TCG -- so what is asserted is the choice, the
    # bound and diskbench's own refusal.
    def sizes_said():
        return re.findall(r"diskmark: size (\d+) MiB", con.send("sh dmesg"))

    size_rect = last_rect("size")
    check("the size is a dropdown the client reported", size_rect is not None)
    if size_rect:
        choose_size_row(8)                    # past the last row: Custom...
        con.settle()
        m = re.findall(r"diskmark: custom size dialog, room (-?\d+) MiB", con.send("sh dmesg"))
        room = int(m[-1]) if m else -1
        check("Custom... opens the dialog, bounded by the volume's room", room > 3072, f"room {room}")
        num = last_rect("customsize.number")
        check("...with the size field in it", num is not None)
        if num:
            con.click(*centre(num))
            con.key("0x01")                   # select all
            for ch in "3g":
                con.key(str(ord(ch)), settle=False)
            con.key("0x0d")                   # Enter: the field, then OK
            said = sizes_said()
            check("3, g, Enter sets 3 GiB", said[-1:] == ["3072"], f"{said[-3:]}")
            conf = con.send("sh cat /home/user/.config/diskmark.conf")
            check("...and it is remembered", "size=3072" in conf, conf.strip()[-60:])

            # Over the room: the field refuses it and OK keeps 3 GiB.
            choose_size_row(8)
            con.settle()
            num = last_rect("customsize.number")
            con.click(*centre(num))
            con.key("0x01")
            for ch in "99999g":
                con.key(str(ord(ch)), settle=False)
            con.key("0x0d")
            said = sizes_said()
            check("a size over the volume's room is refused", said[-1:] == ["3072"], f"{said[-3:]}")

            # A restart keeps it.
            con.close_window(TITLE)
            con.open_app(TITLE)
            con.settle()
            w = con.window(TITLE)
            if w:
                ox, oy = w["content"]["x"], w["content"]["y"]
            ready = re.findall(r"diskmark: ready, size (\d+) MiB", con.send("sh dmesg"))
            check("a restart opens on the remembered size", ready[-1:] == ["3072"], f"{ready[-3:]}")

        # Back to the first preset, so no later tool inherits a GiB run.
        choose_size_row(0)
        conf = con.send("sh cat /home/user/.config/diskmark.conf")
        check("the first preset puts it back to 16 MiB", "size=16" in conf, conf.strip()[-60:])

    # THE LOCATION: "Choose folder...", the location dropdown's last row,
    # opens the shared chooser; the folder chosen is where the run's test
    # file goes, it is remembered, and one that can no longer hold a test
    # is refused at Run and dropped at the next start. The name has a
    # SPACE: a string spawn splits on whitespace, and diskbench would then
    # refuse the second half as an unexpected argument.
    folder = "/home/user/Documents/dm test"
    con.send(f'sh mkdir "{folder}"')

    def said(what):
        return [l.split(what, 1)[1].strip() for l in con.send("sh dmesg").splitlines() if what in l]

    loc = last_rect("location")
    check("the location is a dropdown the client reported", loc is not None)
    if loc:
        con.click(*centre(loc))
        for _ in range(12):
            con.key("0xf781", settle=False)   # Down saturates on the last row
        con.key("0x0d")
        con.settle()
        opened = said("diskmark: folder chooser open at ")
        check("Choose folder... opens the chooser at Documents", opened[-1:] == ["/home/user/Documents"],
              f"{opened[-2:]}")
        # The listing opens on "..": Down is the folder, Enter goes into it
        # (as in the Open dialog), and Choose takes the folder shown.
        con.key("0xf781")
        con.key("0x0d")
        con.settle()
        ok = [l.split()[-4:] for l in con.send("sh dmesg").splitlines() if "filedialog: layout ok " in l]
        dlg = con.window("Choose Test Folder")
        if ok and dlg:
            x, y, w, h = (int(n) for n in ok[-1])
            con.click(dlg["content"]["x"] + x + w // 2, dlg["content"]["y"] + y + h // 2)
        con.settle()
        chosen = said("diskmark: location ")
        check("...and the folder chosen there is the location", chosen[-1:] == [folder], f"{chosen[-2:]}")
        conf = con.send("sh cat /home/user/.config/diskmark.conf")
        check("...remembered as the newest folder", f"folder1={folder}" in conf and
              f"location={folder}" in conf, conf.strip()[-120:])

        con.click(ox + rx + rw // 2, oy + ry + rh // 2)
        deadline = time.time() + RUN_TIMEOUT_S
        log = ""
        while time.time() < deadline:
            time.sleep(2)
            log = this_run(con.send("sh dmesg"))
            if "diskmark: all four passes complete" in log or "diskbench failed" in log:
                break
        check("Run puts the test file in the folder, its path whole",
              f"file {folder}/diskmark-" in log.split("\n", 1)[0], log.split("\n", 1)[0][-100:])
        res = results_of(log)
        check("...and the run there completes with four results",
              len(res) == 4 and all(v > 0 for v, _ in res.values()), f"{sorted(res)}")
        ls = con.send(f'sh ls "{folder}"')
        check("...and leaves nothing in the folder", "diskmark-" not in ls, ls.strip()[-80:])

        # Deleted since it was chosen: refused at Run with the reason.
        con.send(f'sh rm -r "{folder}"')
        con.click(ox + rx + rw // 2, oy + ry + rh // 2)
        con.settle()
        refused = said("diskmark: run refused: ")
        check("a folder deleted since is refused at Run", refused and "no longer exists" in refused[-1],
              f"{refused[-1:]}")

        # ...and dropped at the next start, with one in RAM beside it.
        con.send("sh mkdir /tmp/dmram")
        con.append_line("/home/user/.config/diskmark.conf", "folder2=/tmp/dmram")
        con.close_window(TITLE)
        con.open_app(TITLE)
        con.settle()
        w = con.window(TITLE)
        if w:
            ox, oy = w["content"]["x"], w["content"]["y"]
        dropped = said("diskmark: folder dropped: ")
        check("a missing folder is dropped at start", any(d.startswith(folder) and "no longer exists" in d
                                                         for d in dropped), f"{dropped[-2:]}")
        check("...and a folder in RAM", any(d.startswith("/tmp/dmram is in memory") for d in dropped),
              f"{dropped[-2:]}")
        conf = con.send("sh cat /home/user/.config/diskmark.conf")
        check("...and the file no longer names them, back on the root volume",
              folder not in conf and "/tmp/dmram" not in conf and
              re.search(r"^location=/\s*$", conf, re.M) is not None,
              conf.strip()[-120:])
        con.send("sh rm -r /tmp/dmram")

    out = con.send("sh diskbench --size 100T")
    check("diskbench refuses a size the volume cannot hold", "error does-not-fit" in out, out.strip()[-80:])
    out = con.send("sh diskbench --size 1Gx")
    check("...and one it cannot read", "error size-out-of-range" in out, out.strip()[-80:])
    out = con.send("sh diskbench --help")
    check("...and --help names --size", "--size SIZE" in out, out.strip()[-80:])

    failures = [n for n, ok in checks if not ok]
    print()
    print(f"diskmark_test: {len(checks) - len(failures)}/{len(checks)} checks passed")
    if failures:
        print("diskmark_test: FAILED -- " + "; ".join(failures))
        return 1
    print("diskmark_test: PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
