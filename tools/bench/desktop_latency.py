#!/usr/bin/env python3
"""tools/bench/desktop_latency.py -- how long the desktop's icons take to answer, in the guest's own time.

start_latency.py's measure (from the compositor's loop taking an input to the
composed frame that shows the answer), for the icons on the desktop: one
number whether the compositor or the desktop shell draws them. The bar it is
held to is in docs/design/deskshell-design.md.

It uses the Recycle Bin's icon, which every desktop has, and changes nothing:
  select     a press on the icon         -> its highlight
  clear      a click on the bare desktop -> the highlight gone
  menu       a right click there         -> the desktop's menu
  menu-shut  Esc                         -> the desktop where the menu was

`--drag` drags the icon to another cell of its row and back to its own, and
`--band` sweeps a selection band over the bare desktop; each counts the
pictures that were composed.

TRAPS, beside start_latency.py's:
  * THE POINTER IS NEVER IN THE RECT WATCHED: a software-drawn sprite is part
    of the composed frame. The icon is pressed on its picture and watched over
    its caption; the band is watched where the pointer has been and gone.
  * HOVER IS NOT TIMED: an injected move lasts one pass of the loop
    (gui_debug.py's hover_frames()).
  * A PRESS IS MADE WHERE THE REAL POINTER HAS BEEN WARPED, so that the icon
    lighting under it is not timed as the answer.
  * NO WINDOW MAY BE OPEN over what is watched: the tool refuses.

Usage:
    python3 tools/bench/desktop_latency.py --host 192.0.2.10   # a real machine, nobody at it
    python3 tools/bench/desktop_latency.py --instance 3        # a VM that is up
    python3 tools/bench/desktop_latency.py --host ... --json out.json
    python3 tools/bench/desktop_latency.py --host ... --drag
    python3 tools/bench/desktop_latency.py --host ... --band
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
from card_latency import answer  # noqa: E402
from start_latency import Refused, HOLD_MS, changes, held, play, report  # noqa: E402

KEY_ESC = "27"
DRAG_STEPS, DRAG_HZ = 60, 240   # a quarter of a second: 15 refreshes
BAND_W, BAND_H = 320, 240
DRAG_W = 320


def desktop(dbg):
    return dbg.json("gui icons --json") or {}


def the_bin(dbg):
    """The Recycle Bin's icon, with the size its picture is drawn at as `px`."""
    d = desktop(dbg)
    for i in d.get("icons", []):
        if i["art"].startswith("trash-"):
            return dict(i, px=d["size"])
    raise Refused("the desktop has no Recycle Bin")


def grip(icon):
    """The middle of the icon's picture, at the top of its box."""
    return icon["x"] + icon["w"] // 2, icon["y"] + icon["px"] // 2


def caption(icon):
    """The icon's rect below its picture: what the pointer on the picture never covers."""
    top = icon["y"] + icon["px"] + 2
    return icon["x"], top, icon["w"], icon["y"] + icon["h"] - top


def selected(dbg):
    return "selected" if the_bin(dbg)["selected"] else "clear"


def menu(dbg):
    return "open" if dbg.ctxmenu().get("open") else "shut"


def overlap(a, b):
    return a[0] < b[0] + b[2] and b[0] < a[0] + a[2] and a[1] < b[1] + b[3] and b[1] < a[1] + a[3]


def bare(dbg, w, h):
    """A w x h rect of the desktop with no icon, window or desklet on it."""
    screen = dbg.state()["screen"]
    sw, sh = screen["w"], screen["h"]
    taken = [(i["x"] - 8, i["y"] - 8, i["w"] + 16, i["h"] + 16) for i in desktop(dbg)["icons"]]
    for win in dbg.json("gui windows --json").get("windows", []):
        if win.get("state") != "minimized":
            taken.append((win["x"], win["y"], win["w"], win["h"]))
    for d in (dbg.json("gui desklets") or {}).get("desklets", []):
        taken.append((d["x"], d["y"], d["w"], d["h"]))
    for y in range(40, sh - h - 120, 40):
        for x in range(sw // 4, sw - w - 40, 40):
            if not any(overlap((x, y, w, h), t) for t in taken):
                return x, y
    raise Refused(f"no {w}x{h} of the desktop is bare: close the windows on it")


def warp(dbg, x, y):
    dbg.send(f"gui warp {x} {y}")
    dbg.settle()


def measure(dbg, n):
    icon = the_bin(dbg)
    ix, iy = grip(icon)
    bx, by = bare(dbg, BAND_W, BAND_H)
    cap = caption(icon)
    if menu(dbg) != "shut":
        raise Refused("a menu is already open: somebody is using this machine")
    # The menu opens at the pointer; its rows are watched clear of the sprite.
    rows_at = (bx + 60, by + 40, 80, 80)
    play(dbg, f"click {bx} {by}; wait {HOLD_MS}")
    idle = changes(dbg, cap, f"move {bx} {by}; wait {HOLD_MS}; move {bx} {by}")
    if idle:
        raise Refused(f"something moves on the icon with nothing pressed: {idle} us")
    rows = {k: [] for k in ("select", "clear", "menu", "menu-shut")}
    try:
        for _ in range(n):
            warp(dbg, ix, iy)
            rows["select"].append(answer(
                dbg, "select", cap, f"move {ix} {iy}; wait 50; press; wait {HOLD_MS}; release", selected, "selected"))
            warp(dbg, bx, by)
            # The selection goes on the RELEASE, so that is the event waited on.
            rows["clear"].append(answer(
                dbg, "clear", cap, f"move {bx} {by}; press; wait 100; release; wait {HOLD_MS}; move {bx} {by}", selected, "clear"))
            rows["menu"].append(answer(
                dbg, "menu", rows_at, f"move {bx} {by}; wait 50; press 2; wait {HOLD_MS}; release 2", menu, "open"))
            rows["menu-shut"].append(answer(
                dbg, "menu-shut", rows_at, held(KEY_ESC), menu, "shut"))
    finally:
        if menu(dbg) != "shut":
            play(dbg, held(KEY_ESC))
    return rows


def swept(dbg, rect, x0, y0, x1, y1):
    """The pictures of `rect` one drag composed."""
    wid = dbg.watch(*rect)
    dbg.send(f"gui drag {x0} {y0} {x1} {y1} {DRAG_STEPS} {DRAG_HZ}")
    time.sleep(DRAG_STEPS / DRAG_HZ + 0.4)   # sleep-ok: nothing is asked of the loop being timed
    dbg.settle()
    return dbg.watched(wid, off=True)["changes"] - 1


def drags(dbg, n):
    """The icon dragged to another cell of its row by its picture, and back:
    two samples, each watched over the row its caption passes along."""
    got = []
    was = the_bin(dbg)
    home = grip(was)
    for _ in range(n):
        for back in (False, True):
            icon = the_bin(dbg)
            x, y = grip(icon)
            to = home if back else (home[0] + DRAG_W, home[1])
            cx, cy, cw, ch = caption(was)
            dbg.send(f"gui warp {x} {y}")
            got.append({"pictures": swept(dbg, (cx, cy, DRAG_W + cw, ch), x, y, *to)})
            now = the_bin(dbg)
            if ((now["x"], now["y"]) == (was["x"], was["y"])) != back:
                raise Refused(f"the icon is at {now['x']},{now['y']} after being dragged {'back' if back else 'out'}")
    return got


def bands(dbg, n):
    x, y = bare(dbg, BAND_W, BAND_H)
    # By the time the band's lower edge is in it the pointer is far to the right.
    rect = (x, y + BAND_H * 2 // 5, 40, BAND_H * 3 // 5)
    dbg.send(f"gui warp {x} {y}")
    return [{"pictures": swept(dbg, rect, x, y, x + BAND_W, y + BAND_H)} for _ in range(n)]


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)
    ap.add_argument("--host", help="a real machine's address, over the remote console")
    ap.add_argument("-n", type=int, default=20, help="samples of each gesture (default 20)")
    ap.add_argument("--drag", action="store_true", help="the icon dragged away and back: the pictures")
    ap.add_argument("--band", action="store_true", help="a selection band swept: the pictures")
    ap.add_argument("--json", metavar="FILE", help="write every sample there")
    args = ap.parse_args()
    if args.host:
        os.environ["SAUNAOS_REMOTE_HOST"] = args.host
    else:
        port_guard.resolve_instance(args, "desktop_latency")
    from gui_debug import DebugConsole
    with DebugConsole(args.sock) as dbg:
        m = re.search(r"cursor \((\d+),(\d+)\)", dbg.send("gui state"))
        try:
            rows = drags(dbg, args.n) if args.drag else bands(dbg, args.n) if args.band else measure(dbg, args.n)
        except Refused as e:
            print(f"desktop_latency: refused -- {e}", file=sys.stderr)
            return 2
        finally:
            if m:
                dbg.send(f"gui warp {m.group(1)} {m.group(2)}")
    if args.drag or args.band:
        p = [r["pictures"] for r in rows]
        print(f"{'drag' if args.drag else 'band'}: {statistics.median(p):.0f} pictures at the median of {len(p)} "
              f"({min(p)} to {max(p)}) in {DRAG_STEPS / DRAG_HZ:.2f} s")
    else:
        report(rows)
    if args.json:
        with open(args.json, "w") as f:
            json.dump(rows, f, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
