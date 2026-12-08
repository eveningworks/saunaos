"""A menu's first opening after boot draws its icons, not placeholders.

The compositor never reads the disk on a frame: an icon it has not
decoded is drawn as a placeholder and decoded on the worker, a frame or
two later (media/icon_cache.h's deferred decodes) -- which, for a menu
opened for the first time, is its icons visibly popping in. The menus'
set (tb-*) is decoded on the worker at start, beside the tray's.

1. **The warm lands**: `gui icons --json` reports `warmed`.
2. **The desktop's menu opens with no miss**: the cache's deferred-miss
   count is the same after the right-click as before it -- every row's
   icon was there for the first frame.
3. **It is a menu with icons**: the control that the menu asked for
   any at all (Sort by and Icon size carry tb-sort and tb-icons).

Runs on a fresh boot, before anything else has opened a menu -- a test
run after one would pass with or without the warm.
"""

RUNNER = {
    "name": "menuwarm",
    "covers": "the menus' tb-* icons decoded at start: a menu's first opening after boot draws no placeholder",
}

import argparse
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results                     # noqa: E402

EMPTY_SPOT = (700, 300)   # bare desktop at the default 1280x720


def run(dbg, qmp, res):
    # 1.
    rep = {}
    deadline = time.time() + 30
    while time.time() < deadline:
        rep = dbg.json("gui icons --json")
        if rep.get("warmed"):
            break
        time.sleep(0.5)   # sleep-ok: polling the WM's own report of the worker's install
    res.check("the start-up icon warm is installed", rep.get("warmed") == 1, f"rep={rep}")
    dbg.settle()
    before = dbg.json("gui icons --json")
    cached = before.get("cached", 0)

    # 2.
    dbg.rclick(*EMPTY_SPOT)
    m = dbg.ctxmenu()
    res.check("the desktop's menu opens", m.get("open"), f"ctxmenu={m}")
    after = dbg.json("gui icons --json")
    res.check("its first opening drew no placeholder: no deferred miss",
              after.get("deferred") == before.get("deferred"),
              f"deferred {before.get('deferred')} -> {after.get('deferred')}")

    # 3. The icons it drew were cache hits; a menu that asked for none
    # would pass (2) too. Its labels prove the rows that carry icons.
    labels = [r.get("label") for r in m.get("rows", [])]
    res.check("...and it is the menu with icon rows (Sort by, Icon size)",
              "Sort by" in labels and "Icon size" in labels and cached > 0, f"rows={labels} cached={cached}")
    qmp.send_key("esc")
    dbg.settle()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--logs", default=None)
    args = ap.parse_args()
    port_guard.resolve_instance(args, "menu_icons_warm_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    try:
        run(dbg, qmp, res)
    finally:
        dbg.close()
    print(f"\nmenu_icons_warm_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print(f"  FAILED: {f}")
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
