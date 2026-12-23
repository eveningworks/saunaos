#!/usr/bin/env python3
"""One bar: an app's menu bar folded behind its toolbar's ≡ (ui/uui_onebar.h), end to end in Log Viewer, then in every app that has one.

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

Then EVERY OTHER APP WITH THE ONE BAR (APPS below), through the named
controls it reports (`gui widgets`), not its own log: it opens folded (the
menu bar's height 0, the toolbar under nothing); a click at the toolbar's
right end opens a popup window anchored under that end -- an app whose ≡
is missing, routed nowhere or opened elsewhere fails; Ctrl+M shows the bar
above the toolbar and folds it again.

The host half (tools/hostchecks/uitest/onebar_uitest.c) checks the widget:
no titles while folded, the arrows staying in the popup, the toggle's tick.
"""

RUNNER = {"covers": "the menu bar folded behind ≡: the popup, a command through it, Ctrl+M, kept per app; every app with one"}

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

# (path, window title, the toolbar's name in `gui widgets`). Paint's title
# names its picture and Theme Editor's its theme: matched by suffix.
APPS = [
    ("/bin/wm/apps/imgview", "Image Viewer", "toolbar"),
    ("/bin/wm/apps/hexview", "Hex Viewer", "toolbar"),
    ("/bin/wm/apps/disks", "Disks", "toolbar"),
    ("/bin/wm/system/bootmgr", "Boot Manager", "toolbar"),
    ("/bin/wm/system/confedit", "Configuration Editor", "toolbar"),
    ("/bin/wm/system/devmgr", "Device Manager", "toolbar"),
    ("/bin/wm/apps/diskmark", "Disk Mark", "toolbar"),
    ("/bin/wm/apps/paint", "- Paint", "bar"),
    ("/bin/wm/apps/player", "Audio Player", "toolbar"),
    ("/bin/wm/apps/video", "Video Player", "toolbar"),
    ("/bin/wm/apps/crashreports", "Crash Reports", "tb"),
    ("/bin/wm/apps/themeedit", "- Theme Editor", "toolbar"),
]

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

    dbg.key("m", mods="ctrl")                                 # Ctrl+M
    shown = wait(dbg, lay, lambda l: l["menu"][3] > 0)
    check("Ctrl+M shows the menu bar above the toolbar",
          shown and lay["toolbar"][1] >= lay["menu"][3], f"menu {lay['menu']} toolbar {lay['toolbar']}")
    check("...and writes menubar=on to the app's options file", conf_says(dbg) == "on", f"conf={conf_says(dbg)!r}")

    close_app(dbg, win)
    win, lay = open_app(dbg)
    check("opened again, the bar is still shown", win and lay.get("menu", (0, 0, 0, 0))[3] > 0,
          f"menu {lay.get('menu')}")

    dbg.key("m", mods="ctrl")
    wait(dbg, lay, lambda l: l["menu"][3] == 0)
    check("Ctrl+M folds it again, and the file says off", lay["menu"][3] == 0 and conf_says(dbg) == "off",
          f"menu {lay['menu']} conf={conf_says(dbg)!r}")
    close_app(dbg, win)


def find_window(dbg, title):
    for w in dbg.json("gui windows --json").get("windows", []):
        if w.get("title", "").endswith(title):
            return w
    return None


def wait_widgets(dbg, title, ok, timeout=8.0):
    deadline = time.time() + timeout
    w = dbg.widgets(title)
    while not ok(w) and time.time() < deadline:
        time.sleep(0.2)   # sleep-ok: a poll's interval; the loop waits on the condition asserted
        w = dbg.widgets(title)
    return w


def sweep_one(dbg, path, title, tbname):
    name = title.lstrip("- ")
    dbg.send(f"gui spawn {path}")
    deadline = time.time() + 20
    win = find_window(dbg, title)
    while not win and time.time() < deadline:
        time.sleep(0.3)   # sleep-ok: a poll's interval; the loop waits for the window
        win = find_window(dbg, title)
    if not check(f"{name} opens", win is not None, "no window"):
        return
    full = win["title"]
    dbg.settle(0.5)
    w = wait_widgets(dbg, full, lambda w: "menu" in w and tbname in w)
    if not check(f"{name} reports its menu bar and toolbar", "menu" in w and tbname in w, f"have {sorted(w)[:12]}"):
        return dbg.send(f"gui close {win['z']}")
    m, t = w["menu"], w[tbname]
    check(f"{name} opens folded: the menu bar has no height and nothing above the toolbar",
          m["h"] == 0 and t["y"] <= 1, f"menu {m['h']} high, toolbar at y {t['y']}")

    # ≡ is the strip's last button: its centre is half a button in from the
    # strip's 4 px end padding (uui_toolbar.c).
    tx, ty = t["screen"]["x"] + t["w"] - 4 - t["h"] // 2, t["screen"]["y"] + t["h"] // 2
    dbg.send(f"gui click {tx} {ty}")
    dbg.settle(0.5)
    pop = find_window(dbg, "Popup")
    bottom = t["screen"]["y"] + t["h"]
    check(f"{name}: the toolbar's last button opens a popup under it",
          pop is not None and abs(pop["y"] - bottom) <= 4 and pop["x"] <= tx <= pop["x"] + pop["w"] + 4,
          f"popup {pop and (pop['x'], pop['y'], pop['w'], pop['h'])}, button at {tx},{ty}, bar ends at y {bottom}")
    dbg.key(0x1B)                                             # Esc closes it
    dbg.settle(0.3)

    dbg.key("m", mods="ctrl")                                 # Ctrl+M
    w = wait_widgets(dbg, full, lambda w: w.get("menu", {}).get("h", 0) > 0)
    shown = w.get("menu", {}).get("h", 0)
    check(f"{name}: Ctrl+M shows the menu bar above the toolbar",
          shown > 0 and w.get(tbname, {}).get("y", 0) >= shown, f"menu {shown} high, toolbar {w.get(tbname)}")
    dbg.key("m", mods="ctrl")
    w = wait_widgets(dbg, full, lambda w: w.get("menu", {}).get("h", 1) == 0)
    check(f"{name}: Ctrl+M folds it again", w.get("menu", {}).get("h", 1) == 0, f"menu {w.get('menu')}")
    win = find_window(dbg, title)
    if win:
        dbg.send(f"gui close {win['z']}")
    deadline = time.time() + 10
    while find_window(dbg, title) and time.time() < deadline:
        time.sleep(0.2)   # sleep-ok: a poll's interval; the loop waits for the window to go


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
        for path, title, tbname in APPS:
            sweep_one(dbg, path, title, tbname)
    finally:
        dbg.close()
    return _res.finish("onebar_test")


if __name__ == "__main__":
    sys.exit(main())
