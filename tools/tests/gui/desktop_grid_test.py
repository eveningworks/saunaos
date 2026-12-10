#!/usr/bin/env python3
"""tools/tests/gui/desktop_grid_test.py -- where a dropped desktop icon may land.

WHAT THIS IS
------------
Two faults found on the ASUS's desktop, both in the icon grid
(`userland/apps/system/toywm/desktop.c`, `current_grid()`):

  1. A SINGLE icon dropped just above the taskbar was saved on a row
     below the last one that fits, its label under the taskbar -- a
     group drop already clamped to `rows_that_fit()`, a lone one did not.
     Checked by the icon's whole box (`gui icons --json`) staying above
     the taskbar after the drop.
  2. The grid's pitch was the natural column width, so what whole
     columns left over all sat past the last column: on 1920 px, 110 px
     on the right against 16 on the left. The pitch now shares it out
     (KDE Plasma's folder view). Checked by an icon dropped at the far
     right having the same margin to the screen's edge as the first
     column's has to the left, within the rounding of the division.

Its positive control is a build before the change: the first check fails
on a 1280x720 guest (6 rows fit; the drop saves row 6), and the second
wherever the leftover is wider than the column count.

    python3 tools/lib/vm.py start && python3 tools/tests/gui/desktop_grid_test.py
"""

RUNNER = {
    "name": "deskgrid",
    "covers": "a dropped desktop icon stays above the taskbar; the grid spreads its leftover width",
}

import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results                     # noqa: E402

_res = Results()
check = _res.check


def icons(dbg):
    return (dbg.json("gui icons --json") or {}).get("icons", [])


def by_name(dbg, name):
    return next((i for i in icons(dbg) if i["name"] == name), None)


def drop(dbg, icon, x, y):
    """Drag `icon` by the middle of its picture so that point lands at x, y."""
    gx, gy = icon["x"] + icon["w"] // 2, icon["y"] + icon["w"] // 2
    dbg.drag(gx, gy, x, y, steps=12)
    return by_name(dbg, icon["name"])


def run(dbg):
    st = dbg.state() or {}
    sw = st.get("screen", {}).get("w", 1280)
    work_h = st.get("screen", {}).get("h", 720) - st.get("taskbar_h", 40)
    ic = icons(dbg)
    check("the desktop has icons to move", len(ic) >= 2, f"{len(ic)} icons")
    if len(ic) < 2:
        return
    left_gap = min(i["x"] for i in ic)
    first_col = [i for i in ic if i["x"] == left_gap]

    # 1. Just above the taskbar: the nearest row is one that does not fit.
    a = first_col[-1]
    moved = drop(dbg, a, a["x"] + a["w"] // 2 + 2 * a["w"], work_h - 3)
    check("a lone icon dropped by the taskbar stays wholly above it",
          moved and moved["y"] + moved["h"] <= work_h,
          f"{moved and (moved['y'], moved['h'])} against the work area's {work_h}")
    check("...and it moved", moved and (moved["x"], moved["y"]) != (a["x"], a["y"]),
          f"at {moved and (moved['x'], moved['y'])}, was {(a['x'], a['y'])}")

    # 2. The far right: its margin there against the first column's.
    b = next(i for i in icons(dbg) if i["name"] != a["name"])
    moved = drop(dbg, b, sw - 4, work_h // 2)
    right_gap = moved and sw - (moved["x"] + moved["w"])
    # The pitch is the usable width over the columns, floored: under a
    # pixel a column is left over, and these screens have under 16.
    check("an icon at the far right is as far from the edge as the first column is",
          moved and abs(right_gap - left_gap) < 16,
          f"right margin {right_gap}, left {left_gap}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "desktop_grid_test")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    print("where a dropped desktop icon may land")
    run(dbg)
    print(f"\ndesktop_grid_test: {len(_res.passes)} passed, {len(_res.fails)} failed")
    return 1 if _res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
