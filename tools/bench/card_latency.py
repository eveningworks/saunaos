#!/usr/bin/env python3
"""tools/bench/card_latency.py -- how long the tray's cards take to answer, in the guest's own time.

start_latency.py's measure (from the compositor's loop taking an input to the
composed frame that shows the answer), for the cards over the strip: one
number whether the compositor or a client draws them. The bar it is held to is
in docs/design/deskshell-design.md.

N of each:
  quick      Super+A          -> Quick Settings on the screen
  page       its Volume arrow -> the volume page in the card's place
  back       the page's Back  -> the card again
  shut       Super+A          -> the desktop where the card was
  calendar   Super+N          -> the calendar and notifications card
  cal-shut   Super+N          -> the desktop

`--drag` drags Quick Settings' volume slider end to end instead and counts the
pictures of it; the volume is put back.

`--toasts` times the pop-ups in the corner instead:
  toast      `gui toast`      -> the card on the screen (the post counts as the input)
  toast-x    its close box    -> the desktop where it was

TRAPS, beside start_latency.py's:
  * THE CLOCK CARD TICKS, so only its month grid is watched.
  * A PRESS IS MADE WHERE THE REAL POINTER ALREADY IS, warped there before the
    watch is armed: moving onto the arrow lights it, and that is a change too.
  * `back` and `shut` are watched over the rect BOTH cards cover, or the taller
    one's going would not be seen.
  * A POP-UP'S TIMEOUT LINE MOVES EVERY FRAME, so only its title row is watched.

Usage:
    python3 tools/bench/card_latency.py --host 192.0.2.10   # a real machine, nobody at it
    python3 tools/bench/card_latency.py --instance 3        # a VM that is up
    python3 tools/bench/card_latency.py --host ... --json out.json
    python3 tools/bench/card_latency.py --host ... --drag
    python3 tools/bench/card_latency.py --host ... --toasts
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

QUICK, CAL = "a super", "n super"
DRAG_STEPS, DRAG_HZ = 60, 240   # a quarter of a second: 15 refreshes
VOLUME = "system.volume"


def quick(dbg):
    return dbg.json("gui quick --json")


def calendar(dbg):
    return dbg.json("gui calendar --json")


def held(key):
    return f"key {key}; wait {HOLD_MS}; keyup {key}"


def pressed(x, y):
    return f"move {x} {y}; wait 50; press; wait {HOLD_MS}; release"


def answer(dbg, what, rect, steps, state, want):
    """One gesture's sample. `state` is asked once it is over."""
    got = changes(dbg, rect, steps)
    # UP TO THE RELEASE: what follows it counts from it, and begins again low.
    for i in range(1, len(got)):
        if got[i] < got[i - 1]:
            got = got[:i]
            break
    now = state(dbg)
    if now != want:
        raise Refused(f"{what}: the desktop says {now!r}, not {want!r}; the picture changed {got} us after the input")
    if not got:
        raise Refused(f"{what}: the picture never changed")
    return {"first": min(got), "settled": max(got), "frames": len(got)}


def quick_state(dbg):
    q = quick(dbg)
    return q["page"] or "main" if q["open"] else "shut"


def cal_state(dbg):
    return "open" if calendar(dbg)["open"] else "shut"


def park(dbg):
    dbg.send("gui warp 2 2")
    dbg.settle()


def rects(dbg):
    """Where each card goes, asked while it is up: (both quick cards' union, the month's grid)."""
    if quick_state(dbg) != "shut" or cal_state(dbg) != "shut":
        raise Refused("a card is already open: somebody is using this machine")
    play(dbg, held(QUICK))
    q = quick(dbg)
    if not q["open"]:
        raise Refused("Super+A does not open Quick Settings")
    vol = next(s for s in q["sliders"] if s["name"] == "volume")
    if not vol["shown"]:
        raise Refused("this machine has no volume slider")
    cx, cy, cs = vol["chevron"]
    arrow = (cx + cs // 2, cy + cs // 2)
    play(dbg, pressed(*arrow))
    v, q2 = dbg.json("gui volume --json"), quick(dbg)
    if q2["page"] != "volume":
        raise Refused("the Volume arrow does not open its page")
    back = (q2["back"][0] + q2["back"][2] // 2, q2["back"][1] + q2["back"][2] // 2)
    play(dbg, held(QUICK))
    x0, y0 = min(q["x"], v["x"]), min(q["y"], v["y"])
    x1, y1 = max(q["x"] + q["w"], v["x"] + v["w"]), max(q["y"] + q["h"], v["y"] + v["h"])
    play(dbg, held(CAL))
    c = calendar(dbg)
    play(dbg, held(CAL))
    return (x0, y0, x1 - x0, y1 - y0), arrow, back, (c["grid_x"], c["grid_y"], c["cell_w"] * 7, c["cell_h"] * 6)


def measure(dbg, n):
    m = re.search(r"cursor \((\d+),(\d+)\)", dbg.send("gui state"))
    park(dbg)
    try:
        both, arrow, back, grid = rects(dbg)
        park(dbg)
        for r in (both, grid):
            idle = changes(dbg, r, f"move 2 2; wait {HOLD_MS}; move 2 2")
            if idle:
                raise Refused(f"something moves where a card goes, with nothing pressed: {idle} us")
        rows = {k: [] for k in ("quick", "page", "back", "shut", "calendar", "cal-shut")}
        for _ in range(n):
            rows["quick"].append(answer(dbg, "quick", both, held(QUICK), quick_state, "main"))
            dbg.send(f"gui warp {arrow[0]} {arrow[1]}")
            dbg.settle()
            rows["page"].append(answer(dbg, "page", both, pressed(*arrow), quick_state, "volume"))
            dbg.send(f"gui warp {back[0]} {back[1]}")
            dbg.settle()
            rows["back"].append(answer(dbg, "back", both, pressed(*back), quick_state, "main"))
            park(dbg)
            rows["shut"].append(answer(dbg, "shut", both, held(QUICK), quick_state, "shut"))
            rows["calendar"].append(answer(dbg, "calendar", grid, held(CAL), cal_state, "open"))
            rows["cal-shut"].append(answer(dbg, "cal-shut", grid, held(CAL), cal_state, "shut"))
        return rows
    finally:
        tidy(dbg, m)


def notice(dbg):
    return dbg.json("gui state --json").get("notice")


def toast_rect(dbg):
    """The newest pop-up's title row, shadow and all, and its close box's centre."""
    n = notice(dbg)
    x, y, w, _ = n["rect"]
    cx, cy, cw, ch = n["close"]
    return (x, y, w, cy + ch + 2 - y), (cx + cw // 2, cy + ch // 2)


def posted(dbg, rect):
    wid = dbg.watch(*rect)
    try:
        dbg.send("gui toast Timing a pop-up")
        time.sleep(HOLD_MS / 1000)   # sleep-ok: nothing is asked of the loop being timed
    finally:
        rec = dbg.watched(wid, off=True)
    got = [c["in_us"] for c in rec["recent"] if 0 <= c["in_us"] < HOLD_MS * 1000]
    n = notice(dbg)
    if not n or n["title"] != "Timing a pop-up":
        raise Refused(f"`gui toast` showed nothing (Do not disturb?): {n!r}")
    if not got:
        raise Refused("toast: the picture never changed")
    return {"first": min(got), "settled": max(got), "frames": len(got)}


def toasts(dbg, n):
    m = re.search(r"cursor \((\d+),(\d+)\)", dbg.send("gui state"))
    if notice(dbg):
        raise Refused("a pop-up is already up: somebody is using this machine")
    park(dbg)
    try:
        dbg.send("gui toast Timing a pop-up")
        dbg.settle()
        rect, close = toast_rect(dbg)
        dbg.send(f"gui warp {close[0]} {close[1]}")
        dbg.settle()
        play(dbg, pressed(*close))
        if notice(dbg):
            raise Refused("its close box does not close it")
        rows = {"toast": [], "toast-x": []}
        for _ in range(n):
            park(dbg)
            rows["toast"].append(posted(dbg, rect))
            dbg.send(f"gui warp {close[0]} {close[1]}")
            dbg.settle()
            rows["toast-x"].append(answer(dbg, "toast-x", rect, pressed(*close),
                                          lambda d: "up" if notice(d) else "gone", "gone"))
        return rows
    finally:
        while notice(dbg):
            r = notice(dbg)["close"]
            dbg.click(r[0] + r[2] // 2, r[1] + r[3] // 2)
            dbg.settle()
        if m:
            dbg.send(f"gui warp {m.group(1)} {m.group(2)}")


def tidy(dbg, m):
    if quick(dbg)["open"]:
        dbg.input(held(QUICK))
    if calendar(dbg)["open"]:
        dbg.input(held(CAL))
    if m:
        dbg.send(f"gui warp {m.group(1)} {m.group(2)}")


def drags(dbg, n):
    """The volume slider dragged from end to end, n times: how many different
    pictures of it were composed, of the most a 60 Hz display could show."""
    m = re.search(r"cursor \((\d+),(\d+)\)", dbg.send("gui state"))
    was = quick(dbg)
    if was["open"]:
        raise Refused("Quick Settings is already open: somebody is using this machine")
    # THE SETTING, not the card's slider: a shut card's level can be stale.
    level = dbg.send(f"sh config get {VOLUME}").split("=")[-1].split()[0]
    got = []
    park(dbg)
    try:
        play(dbg, held(QUICK))
        s = next(s for s in quick(dbg)["sliders"] if s["name"] == "volume")
        y, ends = s["y"] + s["h"] // 2, (s["x"] + 1, s["x"] + s["w"] - 1)
        dbg.drag(ends[0] + 4, y, ends[0], y)          # every drag starts at an end
        for i in range(n):
            a, b = ends if i % 2 == 0 else ends[::-1]
            wid = dbg.watch(s["x"], s["y"], s["w"], s["h"])
            dbg.send(f"gui drag {a} {y} {b} {y} {DRAG_STEPS} {DRAG_HZ}")
            time.sleep(DRAG_STEPS / DRAG_HZ + 0.4)   # sleep-ok: nothing is asked of the loop being timed
            dbg.settle()
            got.append({"pictures": dbg.watched(wid, off=True)["changes"] - 1})
    finally:
        dbg.set_setting(VOLUME, str(level))
        tidy(dbg, m)
    return got


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)
    ap.add_argument("--host", help="a real machine's address, over the remote console")
    ap.add_argument("-n", type=int, default=20, help="samples of each gesture (default 20)")
    ap.add_argument("--drag", action="store_true", help="the volume slider, dragged fast: the pictures it showed")
    ap.add_argument("--toasts", action="store_true", help="the pop-ups in the corner: posted, then closed")
    ap.add_argument("--json", metavar="FILE", help="write every sample there")
    args = ap.parse_args()
    if args.host:
        os.environ["SAUNAOS_REMOTE_HOST"] = args.host
    else:
        port_guard.resolve_instance(args, "card_latency")
    from gui_debug import DebugConsole
    with DebugConsole(args.sock) as dbg:
        try:
            rows = (drags(dbg, args.n) if args.drag else toasts(dbg, args.n) if args.toasts
                    else measure(dbg, args.n))
        except Refused as e:
            print(f"card_latency: refused -- {e}", file=sys.stderr)
            return 2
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
