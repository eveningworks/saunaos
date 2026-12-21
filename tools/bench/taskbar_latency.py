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

`--drag` drags one button over the other and back instead, and counts the
pictures of the two buttons that were composed.

TRAPS, beside start_latency.py's:
  * ONLY THE BUTTON'S FAR HALF IS WATCHED, and the pointer is put on its near
    quarter: a software-drawn sprite is part of the composed frame.
  * A CLICK IS ONE STEP (`click X Y`), so `in_us` counts from its release and
    the pressed look in between is not timed as the answer.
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
from start_latency import Refused, HOLD_MS, changes, play, report  # noqa: E402

APPS = ("Calculator", "Counter")
DRAG_STEPS, DRAG_HZ = 60, 240   # a quarter of a second: 15 refreshes
PARK = (2, 2)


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


def measure(dbg, n, titles):
    # THE CONTROL: time passing, and an event nothing answers.
    tb, got = buttons(dbg, titles)
    idle = changes(dbg, far_half(tb, got[titles[0]]), f"move {PARK[0]} {PARK[1]}; wait {HOLD_MS}; "
                                                     f"move {PARK[0]} {PARK[1]}")
    if idle:
        raise Refused(f"something moves on the button with nothing pressed: {idle} us")
    rows = {k: [] for k in ("activate", "minimize", "restore")}

    def gesture(name, rect, steps, check):
        got = changes(dbg, rect, steps)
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
        gesture("activate", rect, f"click {x} {y}; wait {HOLD_MS}",
                lambda: None if focused(dbg) == back else f"{back} is not focused")
        gesture("minimize", rect, f"click {x} {y}; wait {HOLD_MS}",
                lambda: None if minimized(dbg, back) else f"{back} is not minimized")
        gesture("restore", rect, f"click {x} {y}; wait {HOLD_MS}",
                lambda: None if focused(dbg) == back and not minimized(dbg, back)
                else f"{back} is not back")
        dbg.send(f"gui warp {PARK[0]} {PARK[1]}")
        dbg.settle()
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
