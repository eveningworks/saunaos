#!/usr/bin/env python3
"""tools/tests/gui/taskbar_menu_test.py -- the taskbar's empty-strip menu and the Start button's.

WHAT THIS IS
------------
A right-click on the taskbar used to open a menu only on a window
button; the empty strip and the Start button opened nothing. Since
2026-10-05 (userland/apps/system/toywm/taskbar_menu.c) the strip offers Task Manager,
the taskbar's own options in place and Taskbar settings, and the Start
button offers the system tools and Leave. This drives both through the
WM's own geometry (`gui taskbar --json`, `gui ctxmenu --json`).

  1. The strip's rows, in order -- and a tray click opens NOTHING, and a
     window button still opens that window's menu (the control: a
     strip handler that swallowed the buttons would pass check 1).
  2. A choice is a ROUND TRIP: Combine buttons > Always writes the
     setting, the taskbar adopts it, and the reopened submenu has moved
     its tick -- then it is put back.
  3. Floating panel and Lock the taskbar toggle both ways.
  4. The Start button's rows, in order, Leave > its three actions.
  5. A tool row launches: Task Manager opens a window.
  6. Leave > Shut down opens the Leave page on Shut down (dry run, so
     nothing powers off), and Esc backs out.

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/taskbar_menu_test.py --instance 0

POSITIVE CONTROLS, run when this was written:
  * taskbar_handle_right_click() returning 0 before the Start check ->
    every menu check goes red (9), while the tray check and the
    window-button control stay green.
  * set_choice() not writing the setting -> checks 2 and 3 go red (3),
    and the menus' rows stay green.

CAVEAT
------
Injected input enters below the PS/2 driver (tools/lib/gui_debug.py), so a
clean run says nothing about the real mouse path.
"""

RUNNER = {
    "name": "taskbarmenu",
    "covers": "the taskbar strip's and the Start button's right-click menus",
}


import argparse
import sys
import time
import os

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui  # noqa: E402
from qmp_test import QMPSession                # noqa: E402
from harness import Results, poll                    # noqa: E402
import port_guard                              # noqa: E402

STRIP_ROWS = ["Task Manager", "-", "Combine buttons", "Button position", "Buttons",
              "Floating panel", "Lock the taskbar", "-", "Taskbar settings"]
START_ROWS = ["Terminal", "File Manager", "-", "Task Manager", "Device Manager",
              "Log Viewer", "Crash Reports", "Boot Manager", "Updates", "-",
              "System Settings", "-", "Leave"]


def labels(m):
    return [r["label"] for r in m.get("rows", [])]


def row(m, label):
    for r in m.get("rows", []):
        if r["label"] == label:
            return r
    return None


def close_menu(dbg):
    for _ in range(4):
        if not dbg.ctxmenu().get("open"):
            return
        dbg.key("0x1b")


def setting(dbg, name):
    out = dbg.send(f"sh config get {name}")
    lines = [ln.strip() for ln in out.splitlines() if ln.strip() and not ln.startswith("---")]
    return lines[-1] if lines else ""


def empty_strip_point(tb):
    """A point on the strip between the last window button and the tray."""
    right = max([b["x"] + b["w"] for b in tb["buttons"]] + [tb["start"]["x"] + tb["start"]["w"]])
    x = (right + tb["tray_x"]) // 2
    return x, tb["y"] + tb["h"] // 2


def open_sub(dbg, m, label):
    r = row(m, label)
    if not r:
        return {}
    dbg.send(f"gui warp {m['x'] + 20} {r['cy']}")
    dbg.settle()
    return dbg.ctxmenu().get("sub") or {}


def wait_window(dbg, title, timeout=15.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        w = dbg.window(title)
        if w:
            return w
        time.sleep(0.3)
    return None


def close_window(dbg, w):
    dbg.send(f"gui click {w['x'] + w['w'] - 14} {w['y'] + 14}")
    dbg.settle()


def run(dbg, res):
    dbg.send("gui spawn /bin/wm/apps/notepad")
    note = wait_window(dbg, "Untitled - Notepad")
    res.check("a window to give the taskbar a button", note is not None)
    tb = dbg.taskbar()

    # --- 1. the strip ---------------------------------------------------
    sx, sy = empty_strip_point(tb)
    dbg.rclick(sx, sy)
    m = dbg.ctxmenu()
    res.check("a right-click on the empty strip opens its menu",
              labels(m) == STRIP_ROWS, f"rows={labels(m)}")
    close_menu(dbg)

    dbg.rclick(tb["tray_x"] + 4, sy)
    res.check("...and one on the tray opens nothing", not dbg.ctxmenu().get("open"),
              f"menu={labels(dbg.ctxmenu())}")
    close_menu(dbg)

    if tb["buttons"]:
        b = tb["buttons"][0]
        dbg.rclick(b["cx"], b["cy"])
        got = labels(dbg.ctxmenu())
        # An app's jump list holds the window's controls under More
        # (jumplist_test.py); a window no entry claims, the flat menu.
        res.check("...while a window button still opens its window's menu",
                  ("More" in got or "Minimize" in got) and "Close" in got, f"rows={got}")
        close_menu(dbg)

    # --- 2. a choice, round trip -----------------------------------------
    before = setting(dbg, "desktop.taskbar.combine")
    dbg.rclick(sx, sy)
    sub = open_sub(dbg, dbg.ctxmenu(), "Combine buttons")
    ticked = [r["label"] for r in sub.get("rows", []) if r.get("checked")]
    want_tick = {"always": "Always", "full": "When full", "never": "Never"}.get(before or "full")
    res.check("Combine buttons > ticks what is set now",
              labels(sub) == ["Always", "When full", "Never"] and ticked == [want_tick],
              f"rows={labels(sub)} ticked={ticked} setting={before!r}")
    target = "Never" if want_tick != "Never" else "Always"
    r = row(sub, target)
    if r:
        dbg.send(f"gui click {sub['x'] + 20} {r['cy']}")
        dbg.settle()
    word = {"Always": "always", "Never": "never"}[target]
    adopted = None
    for _ in range(20):
        adopted = dbg.taskbar().get("combine")
        if adopted == word:
            break
        time.sleep(0.2)
    res.check(f"...choosing {target} writes the setting and the taskbar adopts it",
              setting(dbg, "desktop.taskbar.combine") == word and adopted == word,
              f"setting={setting(dbg, 'desktop.taskbar.combine')!r} taskbar={adopted!r}")
    dbg.rclick(sx, sy)
    sub = open_sub(dbg, dbg.ctxmenu(), "Combine buttons")
    ticked = [x["label"] for x in sub.get("rows", []) if x.get("checked")]
    res.check("...and the reopened menu has moved its tick", ticked == [target], f"ticked={ticked}")
    close_menu(dbg)
    dbg.send(f"sh config set desktop.taskbar.combine {before or 'full'}")

    # --- 3. the toggles: floating panel, lock --------------------------
    for label, key in (("Floating panel", "float"), ("Lock the taskbar", "locked")):
        was = dbg.taskbar().get(key)
        for step in range(2):
            tb = dbg.taskbar()
            sx, sy = empty_strip_point(tb)
            dbg.rclick(sx, sy)
            m = dbg.ctxmenu()
            r = row(m, label)
            if r:
                dbg.send(f"gui click {r['cx']} {r['cy']}")
                dbg.settle()
            now = None
            for _ in range(20):
                now = dbg.taskbar().get(key)
                if now == (not was if step == 0 else was):
                    break
                time.sleep(0.2)   # sleep-ok: polling the taskbar's report, as before
            res.check(f"{label} toggles ({'on' if not was else 'off'} and back)"
                      if step == 0 else f"{label}: ...and back", now == (not was if step == 0 else was),
                      f"{key}={now} was={was}")

    # --- 4. the Start button --------------------------------------------
    tb = dbg.taskbar()
    dbg.rclick(tb["start"]["cx"], tb["start"]["cy"])
    m = dbg.ctxmenu()
    res.check("a right-click on the Start button opens its tools menu",
              labels(m) == START_ROWS, f"rows={labels(m)}")
    sub = open_sub(dbg, m, "Leave")
    res.check("...with Leave > Restart, Shut down, Exit to shell",
              labels(sub) == ["Restart", "Shut down", "Exit to shell"], f"sub={labels(sub)}")
    close_menu(dbg)

    # --- 5. a tool row launches -----------------------------------------
    dbg.rclick(tb["start"]["cx"], tb["start"]["cy"])
    r = row(dbg.ctxmenu(), "Task Manager")
    if r:
        dbg.send(f"gui click {r['cx']} {r['cy']}")
    tm = wait_window(dbg, "Task Manager")
    res.check("Task Manager from the Start button opens its window", tm is not None)
    if tm:
        close_window(dbg, tm)

    # --- 6. Leave > Shut down, dry ---------------------------------------
    dbg.send("gui leave dry on")
    dbg.rclick(tb["start"]["cx"], tb["start"]["cy"])
    sub = open_sub(dbg, dbg.ctxmenu(), "Leave")
    r = row(sub, "Shut down")
    if r:
        dbg.send(f"gui click {sub['x'] + 20} {r['cy']}")
        dbg.settle()
    lv = dbg.json("gui leave --json")
    # focus 1 is LEAVE_SHUTDOWN (leave_page.h's enum)
    res.check("Leave > Shut down opens the Leave page on Shut down",
              lv.get("phase") == "choose" and lv.get("focus") == 1,
              f"phase={lv.get('phase')} focus={lv.get('focus')}")
    dbg.key("0x1b")
    dbg.settle()
    after = dbg.json("gui leave --json").get("phase")
    res.check("...and Esc backs out of it", after == "closed", f"phase={after}")
    dbg.send("gui leave dry off")

    if note:
        close_window(dbg, note)


GROUP = 30   # windows of one program: more rows than a 720-line screen holds


def check_group_scroll(dbg, qmp, res):
    """A window group taller than the screen scrolls (round 4 B).

    The group popup stopped at 12 rows and said nothing of the rest; now
    every window is a row and the menu (ui/uui_menubar.c) caps itself at
    the screen and scrolls. Thirty /tests/winclient windows -- a client
    that blocks, so thirty cost nothing -- make one group: its popup holds
    all of them plus the pin and Close all, shows the first rows with the
    last out of view, and the wheel (at the REAL pointer) and End bring
    the rest in. Close all, reached by End, then closes the thirty.
    """
    before = len(dbg.windows())
    for _ in range(GROUP):
        dbg.send("gui spawn /tests/winclient")
    got = poll(lambda: (lambda n: n if n >= GROUP else None)(
        sum(1 for w in dbg.windows() if w["title"] == "Ring 3 Client")), 180)
    res.check(f"{GROUP} windows of one program", bool(got), f"{got}")
    tb = dbg.taskbar()
    btn = next((b for b in tb.get("buttons", []) if b.get("count", 0) >= GROUP), None)
    res.check("...on one group button", btn is not None, str([b.get("label") for b in tb.get("buttons", [])]))
    if not btn:
        return
    dbg.click(btn["cx"], btn["cy"])
    dbg.settle()
    m = dbg.ctxmenu()
    rows = m.get("rows", [])
    shown = [r for r in rows if r.get("shown")]
    res.check(f"the group popup lists every window ({GROUP}) and its own rows",
              sum(1 for r in rows if r["label"] == "Ring 3 Client") == GROUP and
              any(r["label"].startswith("Close all") for r in rows), f"{len(rows)} rows")
    res.check("...taller than the screen, it scrolls: the first row shows, Close all does not",
              bool(rows) and rows[0].get("shown") and not rows[-1].get("shown") and 4 <= len(shown) < len(rows),
              f"{len(shown)} of {len(rows)} shown")
    if not shown:
        close_menu(dbg)
        return
    dbg.warp_cursor(qmp, shown[len(shown) // 2]["cx"], shown[len(shown) // 2]["cy"])
    dbg.wheel(-1)
    after = dbg.ctxmenu().get("rows", [])
    res.check("the wheel scrolls it: the first row leaves the view",
              len(after) == len(rows) and not after[0].get("shown") and after[3].get("shown"),
              str([r.get("shown") for r in after[:5]]))
    dbg.key("0xf787")   # KEY_END (api/keyboard.h)
    dbg.settle()
    last = dbg.ctxmenu().get("rows", [])
    res.check("End brings Close all into view", bool(last) and last[-1].get("shown"),
              str(last[-1] if last else None))
    dbg.logs("closeall:", clear=True)
    dbg.key("0x0d")
    dbg.settle()
    asked = poll(lambda: next(iter(dbg.logs("closeall: asking", clear=False)), None), 20)
    res.check(f"...and Enter on it asks all {GROUP} to close", bool(asked) and f"asking {GROUP}" in asked,
              str(asked))
    close_menu(dbg)
    # winclient refuses two closes and takes the third (its on_close veto):
    # Close all twice more, through the same scrolled menu.
    for _ in range(2):
        dbg.click(btn["cx"], btn["cy"])
        dbg.settle()
        dbg.key("0xf787")
        dbg.key("0x0d")
        dbg.settle()
    poll(lambda: True if len(dbg.windows()) <= before else None, 60)
    close_menu(dbg)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "taskbar_menu_test")

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    res = Results()
    print("taskbar_menu_test: checks")
    try:
        run(dbg, res)
        check_group_scroll(dbg, qmp, res)
    finally:
        dbg.close()
    print(f"\ntaskbar_menu_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print("  FAILED:", f)
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
