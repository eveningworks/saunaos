#!/usr/bin/env python3
"""tools/tests/gui/wheel_target_test.py -- the wheel goes to the window under the pointer.

A Terminal with a long scrollback, and a small client opened after it, which
has the focus and keeps it throughout. The oracle is the Terminal's own
scroll position (`sbview` in its layout line), with the REAL pointer parked:

  * over the Terminal, unfocused: the wheel scrolls it, and the focus does
    not move;
  * over the focused client: the Terminal stays where it is;
  * over the bare desktop and over the taskbar: it stays too;
  * over the Terminal's title bar: it stays -- content only, hover's rule.

Then /tests/manywin, whose dialogs are not modal: its main window, pressed,
takes the focus and stays UNDER every dialog of its own (wm_stacking()).

The controls that must go red: the wheel sent to wm_focus_index() fails the
first check and the second; dialogs stacked by activation alone fail the last.

    python3 tools/tests/gui/wheel_target_test.py [--instance N] [--in-gui]
"""

RUNNER = {"name": "wheeltarget",
          "covers": "the wheel scrolls the window under the pointer, focused or not; "
                    "a pressed window stays under its own non-modal dialogs"}

import argparse
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
import harness                                  # noqa: E402
from harness import Results                     # noqa: E402

TERMINAL = "/bin/wm/apps/uterm"
CLIENT = "/tests/tbclient"
MANY = "/tests/manywin"
SB_RE = re.compile(r"uterm: layout cursor .* sbview (\d+) sbcount (\d+)")


class Scroll:
    """The Terminal's scroll position, as its newest layout line said."""

    def __init__(self, dbg):
        self.dbg, self.view, self.count = dbg, 0, 0

    def read(self):
        self.dbg.log_caught_up()
        for line in self.dbg.logs("uterm: layout cursor"):
            m = SB_RE.search(line)
            if m:
                self.view, self.count = int(m.group(1)), int(m.group(2))
        return self.view


def focused(dbg):
    return next((w["title"] for w in dbg.windows() if w.get("focused")), None)


def inside(w, x, y):
    return w["x"] <= x < w["x"] + w["w"] and w["y"] <= y < w["y"] + w["h"]


def uncovered(w, others):
    """A point of w's content none of `others` covers, or None."""
    c = w["content"]
    for y in range(c["y"] + c["h"] - 40, c["y"] + 60, -20):
        for x in range(c["x"] + c["w"] - 60, c["x"] + 20, -20):
            if not any(inside(o, x, y) for o in others):
                return x, y
    return None


def check_wheel(dbg, qmp, res):
    print("the wheel")
    dbg.send(f"gui spawn {TERMINAL}")
    term = dbg.wait_window("Terminal", 20)
    dbg.settle()
    for ch in "ls -l /bin":
        dbg.send(f"gui key {ch if ch.isalnum() else hex(ord(ch))}")
    dbg.send("gui key 0x0d")
    sb = Scroll(dbg)
    harness.poll(lambda: sb.read() == 0 and sb.count > 40, 20)
    dbg.send(f"gui spawn {CLIENT} Front")
    front = dbg.wait_window("Front", 15)
    term = dbg.window("Terminal")
    ok = term is not None and front is not None and focused(dbg) == "Front" and sb.count > 40
    res.check("a Terminal with a scrollback, and Front focused over it", ok,
              f"terminal {term is not None}, focused {focused(dbg)}, scrollback {sb.count}")
    pt = uncovered(term, [front]) if ok else None
    if not pt:
        res.check("part of the Terminal is left uncovered", False, f"{term} {front}")
        return

    def notches(x, y, n):
        """The view before and after `n` notches with the real pointer at x, y."""
        dbg.warp_cursor(qmp, x, y)
        was = sb.read()
        dbg.wheel(n)
        harness.poll(lambda: sb.read() != was, 2)
        dbg.settle()
        return was, sb.read()

    was, now = notches(*pt, 3)
    res.check("over the unfocused Terminal, the wheel scrolls it", now > was, f"view {was} -> {now} at {pt}")
    res.check("...and the focus stays with Front", focused(dbg) == "Front", f"focused {focused(dbg)}")
    fc = front["content"]
    was, now = notches(fc["x"] + fc["w"] // 2, fc["y"] + fc["h"] // 2, 3)
    res.check("over Front, the Terminal does not move", now == was, f"view {was} -> {now}")
    scr = dbg.state()["screen"]
    was, now = notches(scr["w"] - 30, scr["h"] // 2, 3)
    res.check("over the bare desktop, nothing scrolls", now == was, f"view {was} -> {now}")
    band = dbg.taskbar()["band"]
    was, now = notches(scr["w"] // 2, band["y"] + band["h"] // 2, 3)
    res.check("over the taskbar, nothing scrolls", now == was, f"view {was} -> {now}")
    was, now = notches(term["x"] + term["w"] // 2, term["y"] + 8, 3)
    res.check("over the Terminal's title bar, nothing scrolls", now == was, f"view {was} -> {now}")
    was, now = notches(*pt, -1)
    res.check("back over its content, the wheel down scrolls it back", now < was, f"view {was} -> {now}")
    for w in (term, front):
        dbg.send(f"gui kill {w['client_pid']}")
    dbg.wait_gone("Terminal")
    dbg.wait_gone("Front")


def check_stacking(dbg, res):
    print("a window under its own dialogs")
    dbg.send(f"gui spawn {MANY}")
    harness.poll(lambda: sum(w["title"].startswith("Many ") for w in dbg.windows()) >= 13, 20)
    dbg.settle()
    wins = dbg.windows()
    main = next((w for w in wins if w["title"] == "Many Windows"), None)
    kids = [w for w in wins if w.get("dialog")]
    res.check("manywin opened its main window and twelve dialogs, none modal",
              main is not None and len(kids) == 12 and not any(k["modal"] for k in kids),
              f"{[w['title'] for w in wins]}")
    if not main or not kids:
        return
    # They open clear of their owner: one is dragged over its right half.
    top = max(kids, key=lambda k: k["stack"])
    dbg.drag(top["x"] + 40, top["y"] + 10, main["x"] + main["w"] // 2 + 40, main["y"] + 40, steps=6)
    wins = dbg.windows()
    main = next(w for w in wins if w["title"] == "Many Windows")
    kids = [w for w in wins if w.get("dialog")]
    over = [k for k in kids if k["x"] < main["x"] + main["w"] and main["x"] < k["x"] + k["w"]
            and k["y"] < main["y"] + main["h"] and main["y"] < k["y"] + k["h"]]
    c = main["content"]
    pt = next(((x, y) for y in range(c["y"] + 2, c["y"] + c["h"] - 2, 3)
               for x in range(c["x"] + 2, c["x"] + c["w"] - 2, 3)
               if not any(inside(k, x, y) for k in kids)), None)
    res.check("a dialog overlaps it, and part of it is uncovered", bool(over) and pt is not None,
              f"{len(over)} overlap, point {pt}")
    if not over or not pt:
        dbg.send(f"gui kill {main['client_pid']}")
        return
    dbg.click(*pt)
    harness.poll(lambda: focused(dbg) == "Many Windows", 5)
    wins = {w["title"]: w for w in dbg.windows()}
    mine = wins["Many Windows"]["stack"]
    under = [k["title"] for k in kids if wins[k["title"]]["stack"] < mine]
    res.check("a press in its content focuses it, and every dialog stays above it",
              focused(dbg) == "Many Windows" and not under, f"focused {focused(dbg)}, under it {under}")
    k = over[0]
    x = (max(k["x"], main["x"]) + min(k["x"] + k["w"], main["x"] + main["w"])) // 2
    y = (max(k["y"], main["y"]) + min(k["y"] + k["h"], main["y"] + main["h"])) // 2
    hit = dbg.json(f"gui probe {x} {y} --json") or {}
    res.check("...and a press where they overlap reaches a dialog",
              hit.get("title") in {d["title"] for d in kids}, f"probe {hit.get('title')!r}")
    # KILLED WITH THE OWNER ON TOP: it takes its twelve dialogs in one go,
    # which walked the compositor off the end of windows[] (a page fault).
    wm = [p["pid"] for p in dbg.processes_named("toywm")]
    dbg.send(f"gui kill {main['client_pid']}")
    harness.poll(lambda: not any(w["title"].startswith("Many ") for w in dbg.windows()), 10)
    left = [w["title"] for w in dbg.windows() if w["title"].startswith("Many ")]
    now = [p["pid"] for p in dbg.processes_named("toywm")]
    res.check("killed, all thirteen windows close and the desktop is the same process",
              not left and bool(wm) and now == wm, f"left {left}, toywm {wm} -> {now}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "wheel_target_test")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    res = Results()
    with DebugConsole(args.sock) as dbg:
        dbg.settle()
        dbg.prompt_policy("allow")
        check_wheel(dbg, qmp, res)
        check_stacking(dbg, res)
    return res.finish("wheel_target_test")


if __name__ == "__main__":
    sys.exit(main())
