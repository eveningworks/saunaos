#!/usr/bin/env python3
"""System Settings > Shortcuts, end to end: a shortcut's combinations as keycaps
(ui/uui_keylist.h; its own logic is tools/hostchecks/uitest/keylist_uitest.c).

  * + RECORDS ANOTHER: Terminal gains Super+Enter beside Ctrl+Alt+T, its row
    grows an undo button, and Apply writes both -- read back with `config`.
  * THE DESKTOP HONOURS THE NEW ONE: Super+Enter opens a terminal window.
  * A CONFLICT ASKS: Super+E recorded for "Screenshot of a region" waits on
    its line; Use it here moves it -- File Manager loses it, the region gains
    it, both written by one Apply. File Manager, left with no key, stores
    `none`: an empty value would read as its default, Super+E, again.
  * THE ROW'S UNDO puts one shortcut back and leaves the others; RESTORE
    DEFAULTS puts every one back. Both written by Apply.

Every rect comes from the app's own `settings: layout <setting>.keylist.*`
lines, never a pixel offset worked out here.

POSITIVE CONTROL (2026-12-16): keys_take() not removing the combination from
its owner reddens "File Manager loses it".
"""

RUNNER = {"name": "shortcutset",
          "covers": "System Settings > Shortcuts: add, conflict, the row's undo, Restore defaults, applied"}

import argparse
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui  # noqa: E402
from qmp_test import QMPSession                # noqa: E402
import port_guard                              # noqa: E402
from harness import Results, poll              # noqa: E402

SETTINGS = "/bin/wm/system/settings"
TERM, FM, REGION = "shortcuts.terminal", "shortcuts.file_manager", "shortcuts.screenshot.region"
KEY_RETURN = "0x0a"
PART_RE = re.compile(r"settings: layout (shortcuts\.\S+?)\.keylist\.(\w+)(?: (\d+))? (-?\d+) (-?\d+) (\d+) (\d+)$")
VALUE_RE = re.compile(r"settings: layout (shortcuts\.\S+?)\.keylist\.value ?(.*)$")
BUTTON_RE = re.compile(r"settings: layout (?:button )?(apply|keys_restore) (-?\d+) (-?\d+) (\d+) (\d+)$")


class Page:
    """The app's own reports, accumulated (logs() clears what it returns)."""

    def __init__(self, dbg):
        self.dbg, self.lines = dbg, []

    def drain(self):
        self.lines.extend(l.strip() for l in self.dbg.logs())

    def parts(self):
        self.drain()
        out = {}
        for l in self.lines:
            m = PART_RE.search(l)
            if m:
                out[(m.group(1), m.group(2), m.group(3))] = tuple(int(v) for v in m.groups()[3:])
            m = BUTTON_RE.search(l)
            if m:
                out[(m.group(1), None, None)] = tuple(int(v) for v in m.groups()[1:])
        return out

    def value(self, name):
        self.drain()
        v = None
        for l in self.lines:
            m = VALUE_RE.search(l)
            if m and m.group(1) == name:
                v = m.group(2).strip()
        return v


def stored(dbg, name):
    """The first line of `config get` -- a branch lists its children after it."""
    out = (dbg.send(f"sh config get {name}") or "").strip().splitlines()
    return out[0].strip() if out else ""


def run(dbg, qmp, res):
    for n in (TERM, FM, REGION):
        dbg.send(f"sh config unset {n}")
    page = Page(dbg)
    dbg.logs()
    dbg.send(f"gui spawn {SETTINGS} {TERM}")
    dbg.wait_window("System Settings")
    if not poll(lambda: (TERM, "add", None) in page.parts() or None, 15):
        res.check("the Shortcuts page reports its keycaps", False, f"{len(page.lines)} lines")
        return
    win = next(w for w in dbg.json("gui windows --json")["windows"] if w["title"] == "System Settings")
    ox, oy = win["content"]["x"], win["content"]["y"]

    def click(name, part=None, idx=None):
        key = (name, part, idx)
        r = poll(lambda: page.parts().get(key), 5)
        if not r:
            return False
        x, y, w, h = r
        dbg.click(ox + x + w // 2, oy + y + h // 2)
        dbg.settle()
        return True

    def apply():
        return click("apply")   # each check after it polls the stored value

    # --- + records another, and Apply writes both ------------------------------
    click(TERM, "add")
    dbg.key(KEY_RETURN, mods="super")
    v = poll(lambda: page.value(TERM) if page.value(TERM) == "Ctrl+Alt+T, Super+Enter" else None, 5)
    res.check("+ on Terminal records Super+Enter beside Ctrl+Alt+T", bool(v), page.value(TERM))
    res.check("...and its row grows an undo button", poll(lambda: (TERM, "undo", None) in page.parts() or None, 5),
              str([k for k in page.parts() if k[0] == TERM]))
    res.check("nothing is written before Apply", stored(dbg, TERM) == "Ctrl+Alt+T", stored(dbg, TERM))
    apply()
    res.check("Apply writes both", poll(lambda: stored(dbg, TERM) == "Ctrl+Alt+T, Super+Enter" or None, 10),
              stored(dbg, TERM))

    # --- the desktop honours it --------------------------------------------------
    before = sum(1 for w in dbg.windows() if w.get("app_id") == "terminal")
    dbg.key(KEY_RETURN, mods="super")
    res.check("Super+Enter now opens a terminal window",
              poll(lambda: sum(1 for w in dbg.windows() if w.get("app_id") == "terminal") > before or None, 15),
              str([(w["title"], w.get("app_id")) for w in dbg.windows()]))
    dbg.close_window("Terminal")
    dbg.click(ox + 20, oy + 10)   # the Settings window, focused again
    dbg.settle()

    # --- a conflict asks, and Use it here moves it ---------------------------------
    click(REGION, "add")
    dbg.key("0x65", mods="super")   # Super+E, File Manager's
    res.check("Super+E on the region waits on a conflict line",
              poll(lambda: (REGION, "take", None) in page.parts() or None, 5),
              str([k for k in page.parts() if k[0] == REGION]))
    click(REGION, "take")
    res.check("Use it here gives the region Super+E", poll(lambda: page.value(REGION) == "Super+E" or None, 5),
              page.value(REGION))
    res.check("...and File Manager loses it", poll(lambda: page.value(FM) == "" or None, 5), page.value(FM))
    apply()
    # Emptied, a shortcut with a default stores "none": an empty value reads as the default.
    res.check("one Apply writes both, File Manager as none",
              poll(lambda: (stored(dbg, REGION), stored(dbg, FM)) == ("Super+E", "none") or None, 10),
              f"region {stored(dbg, REGION)!r} file manager {stored(dbg, FM)!r}")

    # --- the row's undo: one shortcut back, the others left ---------------------------
    click(TERM, "undo")
    res.check("the Terminal row's undo puts its default back", poll(lambda: page.value(TERM) == "Ctrl+Alt+T" or None, 5),
              page.value(TERM))
    res.check("...and leaves the others as they are", page.value(REGION) == "Super+E" and page.value(FM) == "",
              f"region {page.value(REGION)!r} file manager {page.value(FM)!r}")
    apply()
    res.check("Apply writes the one put back", poll(lambda: stored(dbg, TERM) == "Ctrl+Alt+T" or None, 10),
              stored(dbg, TERM))

    # --- Restore defaults: every one ---------------------------------------------------
    click("keys_restore")
    res.check("Restore defaults puts every shortcut back",
              poll(lambda: (page.value(FM), page.value(REGION)) == ("Super+E", "") or None, 5),
              f"file manager {page.value(FM)!r} region {page.value(REGION)!r}")
    apply()
    res.check("...written by Apply", poll(lambda: (stored(dbg, FM), stored(dbg, REGION)) == ("Super+E", "") or None, 10),
              f"file manager {stored(dbg, FM)!r} region {stored(dbg, REGION)!r}")
    dbg.close_window("System Settings")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "shortcuts_settings_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    try:
        run(dbg, qmp, res)
    finally:
        dbg.close()
    print(f"\nshortcuts_settings_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print(f"  FAILED: {f}")
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
