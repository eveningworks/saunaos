#!/usr/bin/env python3
"""Process Monitor (/bin/wm/system/procmon) on the real desktop: it elevates, captures what a process the test
runs does, finds it, draws it, and lets the monitor go when it closes.

WHAT IT CHECKS, and what a broken version would still pass:
  - the app starts ELEVATED through privd (the test answers the prompt) and its monitor runs: `pmon` run
    beside it is refused as "another monitor is running" -- a window with no ring behind it would pass a
    check of the window alone;
  - a `cat` of a path that does not exist, run as the desktop's account, is captured: Find goes to it, and
    the row names `cat`, the path and NAME NOT FOUND -- read from the app's own record of the selected
    event, not from the table's row count, which any event would raise;
  - the table and the Properties pane are DRAWN, not just alive: the class dot's colour is on screen in the
    events table and the pane holds text (more than its ground) -- "it responds" is not "it is drawn";
  - Ctrl+A, Ctrl+C and Ctrl+V reach the filter editor's field (an overlay) on the guest's real clipboard:
    "abc", select all, copy, End, paste reads "abcabc" -- the host harness has no clipboard to check it;
  - the event table scrolls with more rows than fit (scroll_test.check_view(), capture paused so the rows
    hold still);
  - closing the window lets the monitor go: `pmon` runs afterwards.

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/procmon_test.py
"""

RUNNER = {
    "covers": "Process Monitor end to end: elevated start, a cat's missing file captured and found, drawn table "
              "and pane, Ctrl+A/C/V in the filter editor, the table scrolled, the monitor released on close",
}

import argparse
import os
import random
import re
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results, poll               # noqa: E402
from scroll_test import check_view              # noqa: E402

TITLE = "Process Monitor"
APP = "/bin/wm/system/procmon"
K_ENTER, K_ESC, K_TAB, K_END = "0x0d", "0x1b", "0x09", "0xf787"
# The theme's action colours the class dots are drawn in (ui/utheme.c): File, Process, Settings, Network, IPC.
CLASS_RGB = [(47, 93, 156), (44, 122, 61), (107, 75, 184), (199, 116, 40), (31, 127, 120)]


class View:
    """The app's `procmon:` lines: its layout, its state, the selected event and the filter editor."""

    def __init__(self, dbg):
        self.dbg = dbg
        self.lines = []

    def pump(self):
        self.lines += self.dbg.logs("procmon:", clear=True)
        self.lines = self.lines[-4000:]

    def last(self, pattern):
        self.pump()
        for ln in reversed(self.lines):
            m = re.search(pattern, ln)
            if m:
                return m
        return None

    def state(self):
        m = self.last(r"procmon: state capture (\d) autoscroll (\d) props (\d) find (\d) rows (\d+) events (\d+) "
                      r"filters (\d+) class (\d+) selected (-?\d+) top (\d+) visible (\d+)")
        if not m:
            return None
        k = ["capture", "autoscroll", "props", "find", "rows", "events", "filters", "cls", "selected", "top",
             "visible"]
        return dict(zip(k, (int(g) for g in m.groups())))

    def selected(self):
        m = self.last(r"procmon: selected op (.+?) proc (\S+) result (\S+) path (.*)$")
        return dict(op=m.group(1), proc=m.group(2), result=m.group(3), path=m.group(4)) if m else None

    def editor(self):
        m = self.last(r"procmon: editor (\d) value (.*)$")
        return (int(m.group(1)), m.group(2)) if m else None

    def rect(self, key):
        m = self.last(r"procmon: layout " + re.escape(key) + r" (-?\d+) (-?\d+) (\d+) (\d+)$")
        return tuple(int(g) for g in m.groups()) if m else None

    def wait(self, fn, pred, timeout=15):
        return poll(lambda: (lambda s: s if s is not None and pred(s) else None)(fn()), timeout, 0.3)


def type_text(dbg, text):
    keys = [f"key 0x{ord(c):02x}" for c in text]
    return all(dbg.input(keys[i:i + 8]) for i in range(0, len(keys), 8))


def pmon_busy(dbg):
    """Is the monitor taken? `pmon` run as root says so and exits at once."""
    out = dbg.send("sh pmon -n 1 -t 1") or ""
    return "another monitor is running" in out


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--tmp", default=None, help="keep the screenshots here")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "procmon_test")
    res = Results()
    tmp = args.tmp or tempfile.mkdtemp(prefix="procmon-")
    os.makedirs(tmp, exist_ok=True)
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    print("Process Monitor: elevate, capture, find, draw, Ctrl+A/C/V, scroll, release")
    try:
        run(dbg, qmp, tmp, res)
    finally:
        if dbg.window(TITLE):
            dbg.close_window(TITLE)
        dbg.close()
    return res.finish("procmon_test")


def run(dbg, qmp, tmp, res):
    check = res.check
    v = View(dbg)
    dbg.logs("procmon:", clear=True)
    dbg.prompt_policy("allow")   # privd's question, answered as a person would
    dbg.send(f"gui spawn {APP}")
    win = poll(lambda: dbg.window(TITLE), 30, 0.3)
    if not check("the window opens, elevated", win is not None,
                 f"windows {[w.get('title') for w in dbg.windows() or []]}"):
        return
    s = v.wait(v.state, lambda s: s["capture"] == 1)
    check("it is capturing", s is not None, str(v.state()))
    check("...so the monitor is taken: pmon beside it is refused", pmon_busy(dbg))
    cx, cy = win["content"]["x"], win["content"]["y"]

    # --- a process the test runs, captured and found ------------------------------------------
    token = f"procmon-probe-{random.randrange(1 << 30):08x}"
    probe = f"/tmp/{token}/missing.txt"
    dbg.as_user(f"cat {probe}")
    s = v.wait(v.state, lambda s: s["events"] > 0)
    check("events arrive", s is not None, str(v.state()))
    dbg.key("0x06", mods="ctrl")
    check("Ctrl+F opens Find", v.wait(v.state, lambda s: s["find"] == 1) is not None, str(v.state()))
    type_text(dbg, token)
    sel = None
    for _ in range(10):   # the cat's open may land a drain after the typing
        dbg.key(K_ENTER)
        sel = v.wait(v.selected, lambda e: token in e["path"], timeout=2)
        if sel:
            break
    check("Find goes to the cat's open of the missing file", sel is not None, str(v.selected()))
    if sel:
        check("...named by the process that asked", sel["proc"] == "cat", str(sel))
        check("...and failed NAME NOT FOUND", sel["result"] == "NAME_NOT_FOUND", str(sel))
    dbg.key(K_ESC)
    v.wait(v.state, lambda s: s["find"] == 0)

    # --- drawn: the dots, and the pane ----------------------------------------------------------------
    s = v.wait(v.state, lambda s: s["rows"] > 2 * max(s["visible"], 1), timeout=30)
    check("more rows than the table shows", s is not None, str(v.state()))
    dbg.key("0x05", mods="ctrl")
    check("Ctrl+E pauses the capture", v.wait(v.state, lambda s: s["capture"] == 0) is not None, str(v.state()))
    dbg.settle()
    png = os.path.join(tmp, "procmon.png")
    qmp.screenshot(png)
    from PIL import Image
    im = Image.open(png).convert("RGB")
    ev, props = v.rect("events"), v.rect("properties")
    if check("the table and the pane are laid out", ev is not None and props is not None, f"{ev} {props}"):
        crop = im.crop((cx + ev[0], cy + ev[1], cx + ev[0] + ev[2], cy + ev[1] + ev[3]))
        near = sum(1 for p in crop.get_flattened_data()
                   if any(abs(p[0] - c[0]) + abs(p[1] - c[1]) + abs(p[2] - c[2]) < 24 for c in CLASS_RGB))
        check("the events table draws its class dots", near >= 20, f"{near} pixels near a class colour")
        pane = im.crop((cx + props[0], cy + props[1], cx + props[0] + props[2], cy + props[1] + props[3]))
        colours = len(set(pane.get_flattened_data()))
        check("the Properties pane holds text, not only its ground", colours > 8, f"{colours} colours")

    # --- Ctrl+A, Ctrl+C, Ctrl+V in the filter editor's field ---------------------------------------
    add = v.rect("filters.add")
    if check("the filter bar reports + Add", add is not None, "no filters.add"):
        dbg.click(cx + add[0] + add[2] // 2, cy + add[1] + add[3] // 2)
        check("+ Add opens the editor", v.wait(v.editor, lambda e: e[0] == 1) is not None, str(v.editor()))
        dbg.key(K_TAB)
        dbg.key(K_TAB)
        type_text(dbg, "abc")
        check("typing reaches the value field", v.wait(v.editor, lambda e: e[1] == "abc") is not None,
              str(v.editor()))
        dbg.key("0x01", mods="ctrl")
        dbg.key("0x03", mods="ctrl")
        dbg.key(K_END)
        dbg.key("0x16", mods="ctrl")
        e = v.wait(v.editor, lambda e: e[1] == "abcabc", timeout=5)
        check("Ctrl+A, Ctrl+C and Ctrl+V reach the field, not the window", e is not None, str(v.editor()))
        dbg.key(K_ESC)
        check("Esc closes the editor, adding nothing",
              v.wait(v.editor, lambda e: e[0] == 0) is not None and (v.state() or {}).get("filters") == 0,
              f"{v.editor()} {v.state()}")

    # --- the table scrolls ---------------------------------------------------------------------------
    # A few hundred rows, not thousands: the wheel's three rows a notch must move the thumb visibly.
    clear = v.rect("toolbar.button 2")
    if check("the command bar reports Clear", clear is not None, "no toolbar.button 2"):
        dbg.click(cx + clear[0] + clear[2] // 2, cy + clear[1] + clear[3] // 2)
        check("Clear empties the table", v.wait(v.state, lambda s: s["events"] == 0) is not None, str(v.state()))
    dbg.key("0x05", mods="ctrl")
    s = v.wait(v.state, lambda s: s["rows"] > 3 * max(s["visible"], 1), timeout=30)
    dbg.key("0x05", mods="ctrl")
    s = v.wait(v.state, lambda s: s["capture"] == 0)
    check("rows captured again, then paused", s is not None and s["rows"] > s["visible"], str(v.state()))
    # The busiest machine still has a quiet class: the chip with the fewest rows that is still a few screens.
    m = v.last(r"procmon: chips (\d+) (\d+) (\d+) (\d+) (\d+) (\d+) ")
    vis = max((s or {}).get("visible", 25), 1)
    counts = [int(g) for g in m.groups()] if m else []
    pick = min((i for i in range(1, len(counts)) if counts[i] > 3 * vis), key=lambda i: counts[i], default=0)
    slot = v.rect(f"chips.slot {pick}")
    if pick and slot:
        dbg.click(cx + slot[0] + slot[2] // 2, cy + slot[1] + slot[3] // 2)
        s = v.wait(v.state, lambda s: s["cls"] != 0)
        check(f"a class chip narrows the table to its {counts[pick]} rows",
              s is not None and s["rows"] == counts[pick], str(v.state()))
    m = v.last(r"procmon: layout events.header_h (\d+)$")
    check_view(dbg, qmp, res, tmp, "events table", TITLE, "events",
               lambda sx, sy, w, h: (sx + 40, sy + 6), lambda sx, sy, w, h: (sx + w // 3, sy + h // 2),
               keys=True, top_inset=int(m.group(1)) if m else 0, warp=True)

    # --- closing lets the monitor go ------------------------------------------------------------------
    check("the window closes", dbg.close_window(TITLE, timeout=10))
    free = poll(lambda: True if not pmon_busy(dbg) else None, 10, 0.5)
    check("...and the monitor is free again: pmon runs", free is not None)


if __name__ == "__main__":
    sys.exit(main())
