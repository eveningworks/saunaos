#!/usr/bin/env python3
"""One bar: an app's menu bar folded behind its toolbar's ≡ (ui/uui_onebar.h), end to end in Log Viewer.

WHAT IT CHECKS, and what a broken version would still pass:

  - the window opens FOLDED: the menu bar's reported height is 0 and the
    toolbar starts at the top -- a bar merely drawn over would still
    report its height;
  - ≡ opens one popup whose rows are File, Edit, View, Go, Help, a
    separator and Show the menu bar;
  - View > Details chosen THROUGH it flips the app's own `details` state
    -- a popup that opened but routed nothing fails here;
  - Ctrl+M shows the bar (height > 0, the toolbar below it) and writes
    `menubar=on` to /home/user/.config/logview.conf, read back with
    `cat`; the app opened again keeps it -- a choice held only in memory
    fails; Ctrl+M folds it again and writes `off`.

The host half (tools/hostchecks/uitest/onebar_uitest.c) checks the widget:
no titles while folded, the arrows staying in the popup, the toggle's tick.
"""

RUNNER = {"covers": "the menu bar folded behind ≡: the popup, a command through it, Ctrl+M, kept per app"}

import os
import re
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard  # noqa: E402
from harness import Results  # noqa: E402

APP = "/bin/wm/apps/logview"
TITLE = "Log Viewer"
CONF = "/home/user/.config/logview.conf"

_res = Results()
check = _res.check


def report(dbg, lay):
    for line in dbg.logs("logview:", clear=True):
        m = re.search(r"logview: layout (\S+)((?: -?\d+)+)$", line)
        if m:
            nums = [int(v) for v in m.group(2).split()]
            if len(nums) >= 4:
                lay[" ".join([m.group(1)] + [str(n) for n in nums[:-4]])] = tuple(nums[-4:])
            elif len(nums) == 1:
                lay[m.group(1)] = nums[0]
            continue
        m = re.search(r"logview: follow (\d) timeline (\d) details (\d)", line)
        if m:
            lay["details"] = int(m.group(3))
    return lay


def wait(dbg, lay, ok, timeout=6.0):
    deadline = time.time() + timeout
    report(dbg, lay)
    while not ok(lay) and time.time() < deadline:
        time.sleep(0.15)   # sleep-ok: a poll's interval; the loop waits on the condition asserted
        report(dbg, lay)
    return ok(lay)


def click(dbg, win, rect):
    c = win["content"]
    x, y, w, h = rect
    dbg.send("gui click %d %d" % (c["x"] + x + w // 2, c["y"] + y + h // 2))
    dbg.settle(0.5)


def conf_says(dbg):
    m = re.search(r"menubar=(\w+)", dbg.send(f"sh cat {CONF}") or "")
    return m.group(1) if m else None


def open_app(dbg):
    win = dbg.spawn(APP, TITLE)
    lay = {}
    wait(dbg, lay, lambda l: "menu" in l and "toolbar" in l and "details" in l)
    return win, lay


def close_app(dbg, win):
    w = dbg.window(TITLE)
    if w:
        dbg.send(f"gui close {w['z']}")
    deadline = time.time() + 10
    while dbg.window(TITLE) and time.time() < deadline:
        time.sleep(0.2)   # sleep-ok: a poll's interval; the loop waits for the window to go


def run(dbg):
    dbg.send(f"sh rm {CONF}")
    win, lay = open_app(dbg)
    if not check("Log Viewer opens and reports its layout", win and "menu" in lay and "toolbar" in lay,
                 f"window={bool(win)} keys={sorted(lay)[:12]}"):
        return
    mh, ty = lay["menu"][3], lay["toolbar"][1]
    check("it opens with the menu bar folded: no height, the toolbar at the top", mh == 0 and ty == 0,
          f"menu height {mh}, toolbar y {ty}")

    # ≡ is the strip's last button, after the source dropdown it hosts:
    # between that dropdown's right edge and the toolbar's.
    if not check("the toolbar and its source dropdown report where they are", "source" in lay,
                 f"keys={sorted(lay)[:20]}"):
        return
    sx, _, sw, _ = lay["source"]
    tx, tyy, tw, th = lay["toolbar"]
    menu_btn = (sx + sw, tyy, tx + tw - (sx + sw), th)
    click(dbg, win, menu_btn)
    rows = lambda l: sorted(int(k.split()[2]) for k in l if k.startswith("menu.item 0 "))
    wait(dbg, lay, lambda l: l.get("menu.open") == 1 and len(rows(l)) == 7)
    check("≡ opens File, Edit, View, Go, Help, a separator and Show the menu bar", len(rows(lay)) == 7,
          f"open={lay.get('menu.open')} rows={rows(lay)}")

    before = lay.get("details")
    if "menu.item 0 2" in lay:
        click(dbg, win, lay["menu.item 0 2"])                 # View: its submenu opens
        wait(dbg, lay, lambda l: "menu.item 1 1" in l)
    if "menu.item 1 1" in lay:
        click(dbg, win, lay["menu.item 1 1"])                 # View > Details
    lay.pop("details", None)
    wait(dbg, lay, lambda l: "details" in l and l["details"] != before)
    check("View > Details chosen through ≡ flips the app's details", lay.get("details") not in (None, before),
          f"details {before} -> {lay.get('details')}")

    dbg.key(13, mods="ctrl")                                  # Ctrl+M
    shown = wait(dbg, lay, lambda l: l["menu"][3] > 0)
    check("Ctrl+M shows the menu bar above the toolbar",
          shown and lay["toolbar"][1] >= lay["menu"][3], f"menu {lay['menu']} toolbar {lay['toolbar']}")
    check("...and writes menubar=on to the app's options file", conf_says(dbg) == "on", f"conf={conf_says(dbg)!r}")

    close_app(dbg, win)
    win, lay = open_app(dbg)
    check("opened again, the bar is still shown", win and lay.get("menu", (0, 0, 0, 0))[3] > 0,
          f"menu {lay.get('menu')}")

    dbg.key(13, mods="ctrl")
    wait(dbg, lay, lambda l: l["menu"][3] == 0)
    check("Ctrl+M folds it again, and the file says off", lay["menu"][3] == 0 and conf_says(dbg) == "off",
          f"menu {lay['menu']} conf={conf_says(dbg)!r}")
    close_app(dbg, win)


def main():
    import argparse
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "onebar_test")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    try:
        run(dbg)
    finally:
        dbg.close()
    return _res.finish("onebar_test")


if __name__ == "__main__":
    sys.exit(main())
