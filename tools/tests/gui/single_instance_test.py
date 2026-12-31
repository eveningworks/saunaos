#!/usr/bin/env python3
"""Single-instance apps: WIN_REQ_ACTIVATE and UAPP_SINGLE_INSTANCE.

WHAT IS UNDER TEST
------------------
A ring-3 app that declares UAPP_SINGLE_INSTANCE asks TWS, before it
opens anything, whether a window of the same PROGRAM (the kernel's spawn
path) and the same `.app_id` is already up. If one is, TWS raises it and
the second copy exits 0 without ever appearing.

Three separate claims, and the middle one is the load-bearing one:

  1. Launching a single-instance app twice leaves ONE window.
  2. The second launch RAISES the first -- it does not merely decline to
     start. This is the half that makes the behaviour feel correct
     rather than broken, and it is the half an implementation is most
     likely to skip: an app that just exits passes check 1 perfectly.
  3. An app that did NOT opt in still opens as many copies as it is
     asked to. Without this the suite cannot tell "single-instance
     works" from "spawning a second window is broken everywhere", which
     is the same shape as this repo's "pair it changed with something
     that must not change" rule.

Check 3 is the built-in positive control. It is why the test spawns UI
Demo twice as well: UI Demo declares no app id, so two windows is the
correct answer there, and a change that made ACTIVATE match too eagerly
(an empty id matching every window that never set one, say) reddens
exactly that check while leaving 1 and 2 green.

WHAT THE SECOND COPY WAS STARTED TO SHOW goes to the open one
(uapp_desc.ask, WIN_EV_ASKED), in front already or not: a page of System
Settings, a search in it, a program's page in Retro Launcher, a volume in
Disks. A second copy that only exits passes every check above; dropping
the on_asked() call in uapp.c's asked() reddens these alone.

A background launch (the debug console's shell) must NOT raise it: its
button lights. activate_twin_of() without its wm_may_take_focus() check
reddens that alone.

HOW "IT WAS RAISED" IS ASSERTED
-------------------------------
`gui windows --json` reports z-order bottom to top, so the LAST entry is
frontmost and focused (see wm_debug_windows.c's cmd_windows). The test buries
Task Manager under a second window first, then launches it again and
requires it to be back on top. Asserting focus without burying it first
would pass against an implementation that does nothing at all, since a
freshly opened window is already frontmost -- the same trap as this
repo's "a test must not assume the thing it is testing".

Usage (the VM must already be up):

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/single_instance_test.py
    python3 tools/lib/vm.py stop
"""

RUNNER = {"name": "singleinst", "covers": "one copy of an app, and relaunch raises it"}


import argparse
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui          # noqa: E402
from qmp_test import QMPSession             # noqa: E402
import port_guard  # noqa: E402
import harness  # noqa: E402
from harness import Results  # noqa: E402

DEFAULT_SOCK = ".vm.serial"
TASKMGR = "/bin/wm/system/taskmgr"
ABOUT = "/bin/wm/system/about"
# Declares no app id, so it is the multi-instance control.
MULTI = "/bin/wm/demos/uidemo"
# One program, several apps: its calls window is retrolauncher-calls, not the launcher.
LAUNCHER = "/bin/wm/apps/retrolauncher"
SETTINGS = "/bin/wm/system/settings"
DISKS = "/bin/wm/apps/disks"



_res = Results()
check = _res.check
checks = _res.rows


def windows(dbg, title=None):
    """Open windows, bottom to top. The last one is frontmost/focused."""
    wins = dbg.json("gui windows --json")["windows"]
    if title is not None:
        wins = [w for w in wins if w["title"] == title]
    return wins


def spawn(dbg, path, settle=1.2):
    """Launch a binary and give it time to present its first frame.

    Deliberately NOT DebugConsole.spawn(): that waits for a window to
    appear, and the whole point here is that the second launch must
    NOT produce one. Waiting for something that should never happen
    would turn a pass into a timeout.
    """
    dbg.send(f"gui spawn {path}")
    dbg.settle()
    time.sleep(settle)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)   # --instance N, or the legacy --sock/--qmp-port
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "single_instance_test")

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)

    dbg = DebugConsole(args.sock)
    print("single instance (WIN_REQ_ACTIVATE, UAPP_SINGLE_INSTANCE)")

    # --- 1. it opens once -------------------------------------------
    spawn(dbg, TASKMGR, settle=1.6)
    tm = windows(dbg, "Task Manager")
    if not check("Task Manager opened", len(tm) == 1, f"{len(tm)} window(s)"):
        print("\nnothing to drive -- the checks below would be vacuous")
        return report()

    # --- 2. a second launch adds no window ---------------------------
    spawn(dbg, TASKMGR)
    tm = windows(dbg, "Task Manager")
    check("second launch opened no second window", len(tm) == 1,
          f"{len(tm)} window(s)")

    # --- 3. ...and it RAISED the first one ---------------------------
    # Bury it first, or "it is frontmost" is satisfied by doing nothing.
    #
    # The window is identified by its client_pid, not by its title. That
    # is what makes this check load-bearing: with the raise disabled, a
    # brand-new Task Manager window opens and IS frontmost, so a
    # title-only assertion passes against exactly the bug it exists to
    # catch. Measured -- it stayed green through the positive control
    # until this was changed to compare pids.
    original_pid = tm[0]["client_pid"]

    spawn(dbg, MULTI, settle=1.6)
    top = windows(dbg)
    buried = bool(top) and top[-1]["title"] != "Task Manager"
    check("Task Manager buried under another window", buried,
          f"top is {top[-1]['title'] if top else 'nothing'}")

    spawn(dbg, TASKMGR)
    top = windows(dbg)
    raised = bool(top) and top[-1].get("client_pid") == original_pid
    check("relaunch raised the ORIGINAL window (same pid)", raised,
          f"top pid {top[-1].get('client_pid') if top else '-'}, "
          f"original {original_pid}")
    check("...and still only one of it", len(windows(dbg, "Task Manager")) == 1)

    # --- 3b. ...but not for a launch nobody at the desktop made -------
    # The debug console's shell is not the desktop's: the second copy still
    # gives way, and the window it would have raised asks instead.
    bury = dbg.focus_window("UI Demo")
    dbg.tsh(f"{TASKMGR} </dev/null >/dev/null 2>&1")
    lit = harness.poll(lambda: next((b for b in dbg.taskbar()["buttons"]
                                     if b["title"] == "Task Manager" and b.get("attention")), None), 10)
    top = windows(dbg)
    check("a background launch does not raise it, its button lights",
          bury and lit is not None and top[-1]["title"] == "UI Demo",
          f"top {top[-1]['title'] if top else '-'}, lit {lit is not None}")
    check("...and opens no second window", len(windows(dbg, "Task Manager")) == 1)

    # --- 4. the control: an app that did NOT opt in ------------------
    # UI Demo is already open once from the burying step above.
    before = len(windows(dbg, "UI Demo"))
    spawn(dbg, MULTI, settle=1.6)
    after = len(windows(dbg, "UI Demo"))
    check("a non-single-instance app still opens twice", after == before + 1,
          f"{before} -> {after}")

    # --- 5. a second single-instance app is independent --------------
    # Two different ids must not match each other -- a truncation bug or
    # a prefix match would make About raise Task Manager instead.
    spawn(dbg, ABOUT, settle=1.6)
    ab = windows(dbg, "About")
    check("About opened despite Task Manager holding an id", len(ab) == 1,
          f"{len(ab)} window(s)")
    spawn(dbg, ABOUT)
    check("About is single-instance too", len(windows(dbg, "About")) == 1)
    check("...and did not disturb Task Manager",
          len(windows(dbg, "Task Manager")) == 1)

    # --- 6. another app OF THE SAME PROGRAM is not a twin -------------
    # Matched by path alone, Retro Launcher's calls window was taken for
    # the launcher: the launch raised it and no launcher ever opened.
    calls = dbg.spawn(f"{LAUNCHER} --calls /usr/share/w16/gdi.exe", "GDI test - calls")
    check("Retro Launcher's calls window opened", calls is not None)
    spawn(dbg, LAUNCHER, settle=2.0)
    check("Retro Launcher opens beside its own program's calls window",
          len(windows(dbg, "Retro Launcher")) == 1,
          f"windows {[w['title'] for w in windows(dbg)]}")
    spawn(dbg, LAUNCHER)
    check("...and is still single-instance itself", len(windows(dbg, "Retro Launcher")) == 1)

    # --- 7. what the second copy was started to show ------------------
    def last_page():
        ln = dbg.logs("settings: page ", clear=False)
        return ln[-1].split("settings: page ", 1)[1].split(" slots")[0] if ln else None

    def one(title, pid):
        ws = windows(dbg, title)
        return len(ws) == 1 and ws[0]["client_pid"] == pid

    def searches():
        return dbg.logs("settings: filter ", clear=False)

    launcher = windows(dbg, "Retro Launcher")[0]["client_pid"]
    home = "run-star" not in dbg.widgets("Retro Launcher")        # a program's page has a star, Home none
    spawn(dbg, f"{LAUNCHER} --show /usr/share/w16/gdi.exe", settle=2.0)
    check("Retro Launcher, in front already, opens the page a second copy asks for", home and
          harness.poll(lambda: "run-star" in dbg.widgets("Retro Launcher"), 8, 0.3) and one("Retro Launcher", launcher),
          f"on Home before: {home}")

    dbg.spawn(f"{SETTINGS} system.timezone", "System Settings")
    first = harness.poll(last_page, 8, 0.2)
    pid = windows(dbg, "System Settings")[0]["client_pid"]
    spawn(dbg, f"{SETTINGS} desktop.notifications.dnd")
    second = harness.poll(lambda: (lambda p: p if p != first else None)(last_page()), 6, 0.2)
    check("Settings goes to the page a second copy asks for", second is not None and one("System Settings", pid),
          f"{first} -> {second or last_page()}")
    dbg.focus_window("UI Demo")
    spawn(dbg, f"{SETTINGS} system.timezone")
    check("...and from behind another window, brought forward",
          harness.poll(lambda: last_page() == first, 6, 0.2) and windows(dbg)[-1].get("client_pid") == pid, f"{last_page()}")
    spawn(dbg, f"{SETTINGS} --find wallpaper")
    check("...or searches for what it asks", harness.poll(lambda: any('"wallpaper"' in ln for ln in searches()), 6, 0.2),
          f"{searches()[-1:]}")
    spawn(dbg, SETTINGS)
    check("...and one that asks for nothing changes nothing",
          one("System Settings", pid) and bool(searches()) and '"wallpaper"' in searches()[-1])

    # A search with no match, then a page: the emptied search has a first match of its own, due 300 ms
    # later, which took the window off the page asked for. spawn() has waited longer than that.
    spawn(dbg, f"{SETTINGS} --find zzzz")
    spawn(dbg, f"{SETTINGS} desktop.notifications.dnd")
    check("a page asked for over a search with no match stays open", last_page() == second and '""' in searches()[-1],
          f"{last_page()}, {searches()[-1:]}")

    dbg.spawn(DISKS, "Disks")
    pid = windows(dbg, "Disks")[0]["client_pid"]
    spawn(dbg, f"{DISKS} --check /boot")
    ran = harness.poll(lambda: dbg.logs("disks: check /boot read-only started", clear=False), 8, 0.2)
    check("Disks checks the volume a second copy asks for", ran and one("Disks", pid),
          f"{dbg.logs('disks: ', clear=False)[-3:]}")
    left = dbg.send("sh ls /home/user/.local/state/uapp")
    check("no request is left on the disk", "ask." not in left, left.strip())

    return report()


def report():
    passed = sum(1 for _, ok, _ in checks if ok)
    print(f"\nsingle_instance_test: {passed} passed, {len(checks) - passed} failed")
    return 0 if passed == len(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
