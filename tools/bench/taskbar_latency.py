#!/usr/bin/env python3
"""tools/bench/taskbar_latency.py -- how long the taskbar's window buttons take to answer, in the guest's own time.

start_latency.py's measure (from the compositor's loop taking an input to the
composed frame that shows the answer), for the strip's window buttons: one
number whether the compositor or the desktop shell draws them. The bar it is
held to is in docs/design/deskshell-design.md.

It opens two small apps of its own (Calculator and Counter), times N of each,
and closes them:
  activate   a click on the window behind -> its button shown focused
  minimize   a click on the focused one  -> its button shown minimized
  restore    a click on it again         -> focused again

`--tray` times the tray's end instead, on the clock: a click on it opening
the calendar card, and one shutting it, watched over the month's grid.

`--drag` drags one button over the other and back instead, and counts the
pictures of the two buttons that were composed.

TRAPS, beside start_latency.py's:
  * ONLY THE BUTTON'S FAR HALF IS WATCHED, and the pointer is put on its near
    quarter: a software-drawn sprite is part of the composed frame.
  * ONLY WHAT FOLLOWS THE RELEASE COUNTS, the button held PRESS_MS before it:
    the pressed look is the desktop shell's frame, and in a click sent as one
    step it came just after the release and passed for the answer (0.1 ms).
  * HOVER IS NOT TIMED: an injected move lasts one pass of the loop, and the
    next reads the real pointer again, so a lit button goes dark ~150 ms on
    by itself (gui_debug.py's hover_frames()). A click is edges, and is made
    where the real pointer has been warped.
  * A BOTTOM STRIP ONLY: a side taskbar's buttons are stacked and refused.
  * A MINIMIZE OR RESTORE ANIMATES THE WINDOW ACROSS ITS BUTTON, so their
    `settled` is the animation's end: compare `first`.

Usage:
    python3 tools/bench/taskbar_latency.py --host 192.0.2.10   # a real machine, nobody at it
    python3 tools/bench/taskbar_latency.py --instance 3        # a VM that is up
    python3 tools/bench/taskbar_latency.py --host ... --json out.json
    python3 tools/bench/taskbar_latency.py --host ... --drag
    python3 tools/bench/taskbar_latency.py --host ... --tray
"""

import argparse
import json
import os
import re
import statistics
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import port_guard  # noqa: E402
from card_latency import CAL, answer, cal_state, calendar, held  # noqa: E402
from start_latency import Refused, HOLD_MS, changes, play, report  # noqa: E402

APPS = ("Calculator", "Counter")
DRAG_STEPS, DRAG_HZ = 60, 240   # a quarter of a second: 15 refreshes
PARK = (2, 2)
PRESS_MS = 100                  # the pressed look is long drawn when the button comes up


def buttons(dbg, titles):
    """{title: button} for the windows named, from `gui taskbar --json`."""
    tb = dbg.taskbar()
    got = {}
    for b in tb.get("buttons", []):
        for t in titles:
            if b["title"] == t and b["count"] == 1:
                got[t] = b
    return tb, got


def far_half(tb, b):
    """The half of a button the pointer is never on: (x, y, w, h)."""
    return b["x"] + b["w"] // 2, tb["btn_y"] + 2, b["w"] // 2 - 2, tb["btn_h"] - 4


def near(b):
    return b["x"] + b["w"] // 4, b["cy"]


def focused(dbg):
    """The focused window's title, or None."""
    for w in dbg.json("gui windows --json").get("windows", []):
        if w.get("focused"):
            return w.get("title")
    return None


def minimized(dbg, title):
    for w in dbg.json("gui windows --json").get("windows", []):
        if w.get("title") == title:
            return w.get("state") == "minimized"
    raise Refused(f"{title} is no longer open")


def open_two(dbg):
    before = {w["title"] for w in dbg.json("gui windows --json").get("windows", [])}
    for app in APPS:
        dbg.open_app(app)
    titles = []
    for w in dbg.json("gui windows --json").get("windows", []):
        if w["title"] not in before:
            titles.append(w["title"])
    if len(titles) != 2:
        raise Refused(f"opening {APPS} gave the windows {titles}")
    dbg.settle()
    tb, got = buttons(dbg, titles)
    if tb.get("position") != "bottom":
        raise Refused("the taskbar is not at the bottom")
    if len(got) != 2:
        raise Refused(f"the strip has no ungrouped button each for {titles}: {list(got)}")
    return titles


def released(dbg, rect, x, y):
    """A click at (x, y), and the changes in `rect` its RELEASE brought, as
    [in_us, ...]. A change's event is `ms` less its in_us; the last event is the release."""
    wid = dbg.watch(*rect)
    try:
        play(dbg, f"move {x} {y}; wait {PRESS_MS}; press; wait {PRESS_MS}; release; wait {HOLD_MS}")
    finally:
        rec = dbg.watched(wid, off=True)
    if rec["changes"] > len(rec["recent"]):
        raise Refused(f"{rec['changes']} changes in one click, more than the record holds")
    got = [(c["ms"] - c["in_us"] / 1000, c["in_us"]) for c in rec["recent"] if 0 <= c["in_us"] < HOLD_MS * 1000]
    last = max((at for at, _ in got), default=0)
    got = [(at, us) for at, us in got if at > last - PRESS_MS / 2]
    # A press alone answered would pass for the release's: its own look is a change before it.
    if got and len(got) == len([c for c in rec["recent"] if 0 <= c["in_us"] < HOLD_MS * 1000]):
        raise Refused("the button showed no pressed look: which change is the answer cannot be told")
    return [us for _, us in got]


def measure(dbg, n, titles):
    # THE CONTROL: time passing, and an event nothing answers.
    tb, got = buttons(dbg, titles)
    idle = changes(dbg, far_half(tb, got[titles[0]]), f"move {PARK[0]} {PARK[1]}; wait {HOLD_MS}; "
                                                     f"move {PARK[0]} {PARK[1]}")
    if idle:
        raise Refused(f"something moves on the button with nothing pressed: {idle} us")
    rows = {k: [] for k in ("activate", "minimize", "restore")}

    def gesture(name, rect, x, y, check):
        got = released(dbg, rect, x, y)
        dbg.settle()
        why = check()
        if why:
            raise Refused(f"{name}: {why}, the picture having changed {got} us after the input")
        if not got:
            raise Refused(f"{name}: the picture never changed")
        rows[name].append({"first": min(got), "settled": max(got), "frames": len(got)})

    for i in range(n):
        tb, got = buttons(dbg, titles)
        front = focused(dbg)
        back = titles[1] if front == titles[0] else titles[0]
        b = got[back]
        rect = far_half(tb, b)
        x, y = near(b)
        dbg.send(f"gui warp {x} {y}")
        dbg.settle()
        gesture("activate", rect, x, y,
                lambda: None if focused(dbg) == back else f"{back} is not focused")
        gesture("minimize", rect, x, y,
                lambda: None if minimized(dbg, back) else f"{back} is not minimized")
        gesture("restore", rect, x, y,
                lambda: None if focused(dbg) == back and not minimized(dbg, back)
                else f"{back} is not back")
        dbg.send(f"gui warp {PARK[0]} {PARK[1]}")
        dbg.settle()
    return rows


def tray(dbg, n):
    """The clock clicked, n times open and shut: the calendar card's grid."""
    if cal_state(dbg) != "shut":
        raise Refused("the calendar is already open: somebody is using this machine")
    clock = calendar(dbg).get("clock") or {}
    if not clock.get("w"):
        raise Refused("the tray shows no clock")
    x, y = clock["cx"], clock["cy"]
    play(dbg, held(CAL))
    c = calendar(dbg)
    play(dbg, held(CAL))
    if not c["open"]:
        raise Refused("Super+N does not open the calendar")
    grid = (c["grid_x"], c["grid_y"], c["cell_w"] * 7, c["cell_h"] * 6)
    dbg.send(f"gui warp {x} {y}")
    dbg.settle()
    idle = changes(dbg, grid, f"move {x} {y}; wait {HOLD_MS}; move {x} {y}")
    if idle:
        raise Refused(f"something moves where the card goes, with nothing pressed: {idle} us")
    rows = {"clock": [], "clock-shut": []}
    click = f"click {x} {y}; wait {HOLD_MS}"
    try:
        for _ in range(n):
            rows["clock"].append(answer(dbg, "clock", grid, click, cal_state, "open"))
            rows["clock-shut"].append(answer(dbg, "clock-shut", grid, click, cal_state, "shut"))
    finally:
        if cal_state(dbg) != "shut":
            play(dbg, held(CAL))
    return rows


def drags(dbg, n, titles):
    """One button dragged over the other and back, n times: how many different
    pictures of the pair were composed."""
    got_n = []
    for _ in range(n):
        tb, got = buttons(dbg, titles)
        a, b = sorted(got.values(), key=lambda v: v["x"])
        x0, x1 = a["x"], b["x"] + b["w"]
        wid = dbg.watch(x0, tb["btn_y"] + 2, x1 - x0, tb["btn_h"] - 4)
        y = a["cy"]
        dbg.send(f"gui drag {a['cx']} {y} {b['cx'] + b['w'] // 4} {y} {DRAG_STEPS} {DRAG_HZ}")
        time.sleep(DRAG_STEPS / DRAG_HZ + 0.4)   # sleep-ok: nothing is asked of the loop being timed
        dbg.settle()
        got_n.append({"pictures": dbg.watched(wid, off=True)["changes"] - 1})
        dbg.send(f"gui warp {PARK[0]} {PARK[1]}")
    return got_n


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)
    ap.add_argument("--host", help="a real machine's address, over the remote console")
    ap.add_argument("-n", type=int, default=20, help="samples of each gesture (default 20)")
    ap.add_argument("--drag", action="store_true", help="a button dragged over the other and back: the pictures")
    ap.add_argument("--tray", action="store_true", help="the clock clicked: its card opening and shutting")
    ap.add_argument("--json", metavar="FILE", help="write every sample there")
    args = ap.parse_args()
    if args.host:
        os.environ["SAUNAOS_REMOTE_HOST"] = args.host
    else:
        port_guard.resolve_instance(args, "taskbar_latency")
    from gui_debug import DebugConsole
    with DebugConsole(args.sock) as dbg:
        m = re.search(r"cursor \((\d+),(\d+)\)", dbg.send("gui state"))
        dbg.send(f"gui warp {PARK[0]} {PARK[1]}")
        titles = []
        try:
            if args.tray:
                rows = tray(dbg, args.n)
            else:
                titles = open_two(dbg)
                rows = drags(dbg, args.n, titles) if args.drag else measure(dbg, args.n, titles)
        except Refused as e:
            print(f"taskbar_latency: refused -- {e}", file=sys.stderr)
            return 2
        finally:
            for t in titles:
                dbg.close_window(t)
            if m:
                dbg.send(f"gui warp {m.group(1)} {m.group(2)}")
    if args.drag:
        p = [r["pictures"] for r in rows]
        print(f"drag: {statistics.median(p):.0f} pictures at the median of {len(p)} ({min(p)} to {max(p)}) "
              f"in {DRAG_STEPS / DRAG_HZ:.2f} s")
    else:
        report(rows)
    if args.json:
        with open(args.json, "w") as f:
            json.dump(rows, f, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
