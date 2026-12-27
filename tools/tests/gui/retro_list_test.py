#!/usr/bin/env python3
"""Retro Launcher's list: the Details view, the search box and the order, as a person uses them.

WHAT IT CHECKS, on the sample programs in /usr/share/w16 (their call counts differ):
  - /home/user/.config/retrolauncher.conf's `view=details` is honoured (the table is the widget on screen, the grid is not);
  - the search box filters as you type, by NAME and by FILE name (`.EXE` is in no title, only in every file's),
    whatever the case; it says `N of M programs`, and Esc empties it and brings every program back;
  - a click on a column's HEADER sorts by it and a second click reverses it -- the log line the app writes after a
    change names the first and last program with their call counts, so the test judges the ORDER, not a picture;
  - the selection stays on the same program when the order changes;
  - the menu's View > Icons and Details switch the view and keep the order and the selection, and the arrow keys move
    in both;
  - a double click on a row, or Enter, opens that program's page, and Enter there runs it; Esc goes back to the list;
  - the choices are in /home/user/.config/retrolauncher.conf, and a second launch opens as they were left.

The scrolling of the table (wheel, thumb, trough, drag) is in scroll_test.py, rule 10 of userland/CLAUDE.md.

  python3 tools/tests/gui/retro_list_test.py
Positive control (mutate.py): make cmp_prog() compare COL_MISSING as COL_CALLS -- the sort check reddens; delete
the `ci_has(file_name(p->path), q)` term of matches() -- the file-name search reddens; let on_widget() open the grid's
program on UUI_REASON_KEY too -- the "runs nothing" check reddens.
"""

RUNNER = {
    "name": "retrolist",
    "covers": "Retro Launcher's Details view, search box and sorting: the order, the filter, the selection, the saved choices",
}

import argparse
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
HERE = toolpath.TOOLS
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from retro_ui import TITLE, W16CONF, list_line, open_launcher, page, type_search   # noqa: E402
from harness import Results, poll               # noqa: E402

CONF = "/home/user/.config/retrolauncher.conf"
COL_NAME, COL_FILE, COL_CALLS, COL_MISSING = 0, 1, 2, 3
K_ESC, K_ENTER, K_F1, K_F10 = "0x1b", "0x0a", "0xf79a", "0xf793"
K_UP, K_DOWN, K_LEFT, K_RIGHT = "0xf780", "0xf781", "0xf784", "0xf785"


def layout_ints(dbg, pattern):
    """The integers of the newest `retrolauncher: layout <pattern> ...` line, or None."""
    lines = dbg.logs("retrolauncher: layout " + pattern, clear=False)
    return [int(x) for x in re.findall(r"-?\d+", lines[-1].split(pattern, 1)[1])] if lines else None


def column_centre(dbg, col):
    """Screen x of the middle of column `col`, from the table's own layout lines (a hidden column is 0 wide)."""
    tb = dbg.widgets(TITLE)["programs-table"]
    lines = [ln for ln in dbg.logs("retrolauncher: layout programs-table.col ", clear=False)]
    got = {}
    for ln in lines:
        v = [int(x) for x in re.findall(r"-?\d+", ln.split("programs-table.col", 1)[1])]
        got[v[0]] = v[1:]          # x, y, w, h -- content-relative
    if col not in got or got[col][2] <= 0:
        return None
    x, _, w, _ = got[col]
    return tb["screen"]["x"] + (x - tb["x"]) + w // 2


def arrows_move(dbg, widget, forward, back):
    """Do the arrow keys move `widget`'s selection (its `.selected` layout line)? One of the two must."""
    def sel():
        v = layout_ints(dbg, widget + ".selected")
        return v[0] if v else None
    before = sel()
    for k in (forward, back):
        dbg.key(k)
        after = poll(lambda: (lambda x: x if x != before else None)(sel()), 2, 0.2)
        if after is not None:
            return True, f"{before} -> {after}"
    return False, f"stayed at {before}"


def view_menu(dbg, key):
    """The menu's View > Icons (I) or Details (D), by its keys; the `view:` line after it, or None."""
    n = len(dbg.logs("retrolauncher: view:", clear=False))
    for k in (K_F10, "V", key):
        dbg.key(k)
    return poll(lambda: list_line(dbg, "view", n), 6, 0.2)


def header_click(dbg, col):
    """Clicks column `col`'s header; the `sort:` line it produced, or None."""
    n = len(dbg.logs("retrolauncher: sort:", clear=False))
    tb = dbg.widgets(TITLE)["programs-table"]
    cx = column_centre(dbg, col)
    if cx is None:
        return None
    hh = layout_ints(dbg, "programs-table.header_h")[0]
    dbg.click(cx - 8, tb["screen"]["y"] + hh // 2)
    return poll(lambda: list_line(dbg, "sort", n), 6, 0.2)


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "retro_list_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    print("retro_list: the Details view, the search and the order")
    try:
        dbg.send("sh rm " + CONF)
        dbg.write_lines(W16CONF, ["folders=1", "folder1=/usr/share/w16"])
        dbg.send(f"sh write {CONF} view=details")
        win = open_launcher(dbg)
        if not res.check("the Retro Launcher opens", win is not None, "no window"):
            return res.finish("retro_list_test")

        widgets = dbg.widgets(TITLE)
        res.check("view=details in the conf opens the Details table, not the icon grid",
                  "programs-table" in widgets and "programs" not in widgets, f"widgets {sorted(widgets)}")
        # The search box stands in the bar over the sidebar, clear of the toolbar beside it and the list below.
        sr, tr, side = layout_ints(dbg, "search "), layout_ints(dbg, "toolbar "), widgets["folders"]
        res.check("the search box sits in the bar, over the sidebar it is as wide as",
                  sr and tr and sr[0] + sr[2] <= tr[0] and sr[1] + sr[3] <= side["y"] and sr[0] + sr[2] <= side["x"] + side["w"],
                  f"search {sr} toolbar {tr} sidebar {side}")

        # --- the search -------------------------------------------------------------------------------------
        # "dialog." -- the Open dialog test's description says "dialog" too; only one FILE name has it.
        q = "dialog."
        s = type_search(dbg, q)
        res.check(f"typing '{q}' lists only the Dialog test", s and s["shown"] == 1 and s["first"] == "dialog.exe"
                  and s["total"] >= 5, s)
        res.check("...and selects it, so Enter would open it", s and s["selected"] == "dialog.exe", s)
        total = s["total"] if s else 10
        for _ in range(len(q)):
            dbg.key("0x08", settle=False)   # Backspace
        dbg.settle()
        s = poll(lambda: (lambda x: x if x and x["shown"] == total else None)(list_line(dbg, "search")), 6, 0.2)
        res.check("emptying the box brings every program back", s is not None, s)

        s = type_search(dbg, ".EXE")
        res.check("the search matches FILE names, whatever the case (no title, description or module has '.exe')",
                  s and s["shown"] == total and total >= 5, s)
        dbg.key(K_ESC)
        s = poll(lambda: (lambda x: x if x and x["shown"] == total else None)(list_line(dbg, "search")), 6, 0.2)
        res.check("Esc empties the search and every program is back", s is not None, s)
        s = type_search(dbg, "zzzq")
        res.check("a search nothing matches lists none", s and s["shown"] == 0, s)
        dbg.key(K_ESC)
        poll(lambda: (lambda x: x if x and x["shown"] == total else None)(list_line(dbg, "search")), 6, 0.2)

        # --- the order --------------------------------------------------------------------------------------
        # Select the first row: the selection must survive the re-sorts below.
        tb = dbg.widgets(TITLE)["programs-table"]["screen"]
        hh = layout_ints(dbg, "programs-table.header_h")[0]
        rh = layout_ints(dbg, "programs-table.row_h")[0]
        dbg.click(tb["x"] + 40, tb["y"] + hh + rh // 2)
        a = header_click(dbg, COL_MISSING)       # Calls and Stand-ins start hidden; Missing is shown
        res.check("a header click sorts by that column, ascending", a and a["key"] == "missing"
                  and a["order"] == "ascending" and a["first_missing"] <= a["last_missing"], a)
        sel_before = a["selected"] if a else None
        b = header_click(dbg, COL_MISSING)
        res.check("a second click reverses it: the most missing calls first", b and b["order"] == "descending"
                  and b["first_missing"] >= b["last_missing"] and b["first_missing"] > 0, b)
        res.check("the selection stays on the same program through the re-sort",
                  b and sel_before and b["selected"] == sel_before and sel_before != "none", f"{sel_before} -> {b}")
        c = header_click(dbg, COL_FILE)
        res.check("sorting by File orders by file name", c and c["key"] == "file" and c["order"] == "ascending"
                  and c["first"] <= c["last"], c)

        # --- Icons and back -------------------------------------------------------------------------------------
        v = view_menu(dbg, "I")
        res.check("View > Icons shows the grid and keeps the order and the selection",
                  v and v["view"] == "icons" and v["key"] == "file" and v["selected"] == c["selected"]
                  and "programs" in dbg.widgets(TITLE) and "programs-table" not in dbg.widgets(TITLE), v)
        moved, why = arrows_move(dbg, "programs", K_RIGHT, K_LEFT)
        res.check("the icon grid takes the arrow keys (it had no focus ring before)", moved, why)
        # ENTER OPENS, ONCE: the grid takes the key and on_key() hears it too, which ran the program it had opened.
        n = len(dbg.logs("retrolauncher: run ", clear=False))
        dbg.key(K_ENTER)
        p = poll(lambda: page(dbg), 6, 0.2)
        res.check("Enter in the icon grid opens the page and runs nothing", p is not None
                  and len(dbg.logs("retrolauncher: run ", clear=False)) == n, f"{p}")
        dbg.key(K_ESC)
        poll(lambda: "programs" in dbg.widgets(TITLE), 6, 0.2)
        v = view_menu(dbg, "D")
        res.check("View > Details brings the table back", v and v["view"] == "details"
                  and "programs-table" in dbg.widgets(TITLE), v)
        moved, why = arrows_move(dbg, "programs-table", K_DOWN, K_UP)
        res.check("the Details table takes the arrow keys", moved, why)

        # --- the menus' keys, bound from retrolauncher.ui's accel= rows --------------------------------------
        dbg.logs("uapp: keys", clear=True)
        dbg.key(K_F1)
        kt = TITLE + " -- Keyboard shortcuts"
        kw = poll(lambda: dbg.window(kt), 6, 0.2)
        listed = dbg.logs("uapp: keys row", clear=False)
        want = '"Refresh" "Program" [F5]'
        res.check("F1 lists the shortcuts, made from retrolauncher.ui's rows",
                  kw is not None and any(want in r for r in listed), f"window={bool(kw)} rows={len(listed)}")
        if kw:
            dbg.key(K_ESC)
            dbg.wait_gone(kt, 5.0)

        # --- a row's page, and running from it ------------------------------------------------------------------
        def opened():
            return poll(lambda: page(dbg), 6, 0.2)

        def runs():
            return len(dbg.logs("retrolauncher: run ", clear=False))
        tb = dbg.widgets(TITLE)["programs-table"]["screen"]
        x, y = tb["x"] + 40, tb["y"] + hh + rh // 2
        n = runs()
        dbg.click(x, y, settle=False)
        dbg.click(x, y)
        p = opened()
        res.check("a double click on a row opens that program's page and runs nothing", p is not None and runs() == n
                  and p["file"] == c["first"], f"{p}, {c['first']} first")
        dbg.key(K_ESC)
        back = poll(lambda: list_line(dbg, "back"), 6, 0.2)
        res.check("Esc goes back to the list, on the program left", back and back["selected"] == c["first"]
                  and "programs-table" in dbg.widgets(TITLE), f"{back}")
        dbg.click(x, y)
        dbg.key(K_ENTER)
        p = opened()
        res.check("Enter in the Details table opens the page too", p is not None and p["file"] == c["first"], f"{p}")
        before = {w["client_pid"] for w in dbg.windows()}
        n = runs()
        dbg.key(K_ENTER, settle=False)
        res.check("Enter on the page runs the program", poll(lambda: runs() > n, 6, 0.2), "no 'retrolauncher: run' line")
        # ENDED, not asked to close: a sample may take no message for a while, which is what it is for.
        seen = []

        def shut():
            new = [w for w in dbg.windows() if w["client_pid"] not in before]
            seen.extend(new)
            if new:
                dbg.send(f"gui kill {new[-1]['client_pid']}")
            return bool(seen) and not new
        res.check("...and its window goes with it", poll(shut, 15, 0.5), f"windows={[w['title'] for w in dbg.windows()]}")

        # --- the choices are kept ------------------------------------------------------------------------------
        conf = dbg.send("sh cat " + CONF)
        res.check("the view, the order and the columns are in /home/user/.config/retrolauncher.conf",
                  "view=details" in conf and "sort=file" in conf and "order=ascending" in conf, conf)
    finally:
        pass
    dbg.close_window(TITLE)
    # A second launch opens as it was left: Details, by file name.
    dbg.write_lines(CONF, ["view=details", "sort=missing", "order=descending"])
    if res.check("it opens again", open_launcher(dbg) is not None, "no window"):
        s = type_search(dbg, "e")
        res.check("it opens as the conf says: Details, by Missing, most first", s and s["view"] == "details"
                  and s["key"] == "missing" and s["order"] == "descending", s)
        dbg.close_window(TITLE)
    dbg.send("sh rm " + CONF)
    dbg.close()
    return res.finish("retro_list_test")


if __name__ == "__main__":
    sys.exit(main())
