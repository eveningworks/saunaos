#!/usr/bin/env python3
"""The compositor composes at most one frame per refresh, and a lone
change after a quiet moment is composed at once.

WHAT IS UNDER TEST (userland/apps/system/toywm/wm.c, "FRAMES ARE PACED TO THE REFRESH"):
a fast mouse wakes toywm's loop hundreds of times a second, and before
pacing every wake that owed a frame composed one -- the ASUS composed
8161 frames in one Notepad drag, 8143 of them within a refresh of the
last, none of which the panel ever showed.

1. **A window dragged by its title bar with FAST motion** -- relative
   QMP moves with no sleep, ~3000 a second; `warp_cursor()` is ~0.3 s a
   step and would never reach the cap -- composes no more frames a
   second than the monitor's refresh (its EDID, from `lsdisplay`), plus
   a margin for the clock.
2. **The cap is what held it**: passes that owed a frame and waited are
   counted (`paced`), and the count moves during the same drag paced to
   SLOW_HZ (`gui pacing hz`) and stands still with `gui pacing off`. The
   positive control, built in: a drag with nothing to hold back would pass
   check 1 without testing anything -- and beside eleven other guests a
   frame costs more than a 60 Hz refresh, so at the monitor's own rate
   nothing waits (23 of 36 runs, 2026-12-27).
3. **After a quiet moment, one change waits for nothing**: the pacing
   counter (passes that owed a frame and waited) does not move across a
   single press on the close button, which draws one frame. A fixed frame
   clock would delay it.

Calculator, because the WM draws its frame: a client that draws its own
title bar (the File Manager's tabs) moves itself, and a press there is
the client's.

Usage (the VM must already be up):

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/frame_pacing_test.py
    python3 tools/lib/vm.py stop
"""

RUNNER = {
    "name": "pacing",
    "covers": "frames paced to the refresh: a fast drag capped by waiting, unpaced nothing waits, a lone press waits for nothing",
    "local": "counts composed frames a second against the refresh rate",
}

import argparse
import re
import sys
import time

import os  # noqa: E402
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import enter_gui, DebugConsole   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard  # noqa: E402
from harness import Results  # noqa: E402

TITLE = "Calculator"
SPAWN = "/bin/wm/apps/calculator"
MOVES = 1800           # relative steps per drag, sent back to back
MARGIN = 1.25          # frames a second over the refresh still counted as paced
SLOW_HZ = 10           # a refresh longer than a frame costs on any host


def refresh_hz(dbg):
    out = dbg.send("sh lsdisplay") or ""
    m = re.search(r"@ (\d+(?:\.\d+)?) Hz", out)
    return float(m.group(1)) if m else 60.0


def frames(c):
    return c["frame_full"]["n"] + c["frame_partial"]["n"]


def drag(dbg, qmp, x, y):
    """Hold the title bar at (x, y) and shake the window: MOVES steps out
    and back, so it ends where it began. Frames a second while held."""
    dbg.warp_cursor(qmp, x, y)
    time.sleep(0.3)
    qmp.mouse_down()
    time.sleep(0.2)
    c0 = dbg.json("gui compositor --json")
    t0 = time.time()
    for i in range(MOVES):
        d = 2 if (i // 150) % 2 == 0 else -2
        qmp.move_rel(d, 1 if d > 0 else -1)
    secs = time.time() - t0
    c1 = dbg.json("gui compositor --json")
    qmp.mouse_up()
    time.sleep(0.4)
    return (frames(c1) - frames(c0)) / secs, frames(c1) - frames(c0), c1["paced"] - c0["paced"]


def run(dbg, qmp, res):
    hz = refresh_hz(dbg)
    print(f"frame pacing (the monitor says {hz:.2f} Hz)")
    win = dbg.window(TITLE) or dbg.spawn(SPAWN, TITLE)
    win = dbg.window(TITLE)
    res.check("Calculator opens", win is not None, f"window {win and win['title']}")
    if not win:
        return
    x, y = win["x"] + win["w"] // 2, win["y"] + 8
    cap = hz * MARGIN
    try:
        dbg.send("gui pacing on")
        paced_rate, n_on, _ = drag(dbg, qmp, x, y)
        dbg.send(f"gui pacing hz {SLOW_HZ}")
        slow_rate, n_slow, held_slow = drag(dbg, qmp, x, y)
        dbg.send("gui pacing off")
        free_rate, n_off, held_off = drag(dbg, qmp, x, y)
    finally:
        dbg.send("gui pacing on")   # leave the machine as found
        dbg.send("gui pacing hz 0")
    res.check("a fast window drag composes no more than one frame per refresh",
              n_on > 0 and paced_rate <= cap,
              f"{paced_rate:.0f}/s ({n_on} frames), cap {cap:.0f}/s")
    res.check(f"...nor at a {SLOW_HZ} Hz refresh, where frames wait for it, and none waits with pacing off",
              0 < slow_rate <= SLOW_HZ * MARGIN and held_slow > 0 and held_off == 0 and n_off > 0,
              f"{slow_rate:.0f}/s ({n_slow} frames, {held_slow} waits) paced to {SLOW_HZ} Hz, "
              f"{held_off} waits unpaced ({n_off} frames, {free_rate:.0f}/s)")

    # 3. A lone change after a quiet moment: the close button's pressed look.
    # A press on the bar itself draws nothing in a window that has the focus.
    # The counts are read AFTER the pointer's move, whose several steps are
    # frames of their own, close enough together to wait; and again when the
    # tray clock ticked in between, whose frame can meet the press's.
    bx, by = dbg.caption_button(TITLE, "close")
    for _ in range(5):
        dbg.warp_cursor(qmp, bx, by)
        time.sleep(0.6)   # sleep-ok: the quiet moment is what is under test
        dbg.wait_clock_tick(3)
        time.sleep(0.2)   # sleep-ok: the tick's own frame, then quiet again
        ticks = dbg.clock_ticks()
        c = dbg.json("gui compositor --json")
        qmp.mouse_down()
        time.sleep(0.3)   # sleep-ok: a frame that waited would be counted by now
        now = dbg.json("gui compositor --json")
        lone = dbg.clock_ticks() == ticks
        dbg.warp_cursor(qmp, x, y)   # let go off the button: nothing closes
        qmp.mouse_up()
        if lone:
            break
    res.check("after a quiet moment, a single press waits for nothing",
              lone and now["paced"] == c["paced"] and frames(now) > frames(c),
              f"paced {c['paced']} -> {now['paced']}, frames {frames(c)} -> {frames(now)}, no clock tick {lone}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--logs", default=None)
    args = ap.parse_args()
    port_guard.resolve_instance(args, "frame_pacing_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    try:
        run(dbg, qmp, res)
    finally:
        dbg.close()
    print(f"\nframe_pacing_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print(f"  FAILED: {f}")
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
