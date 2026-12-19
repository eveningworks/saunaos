#!/usr/bin/env python3
"""tools/tests/gui/taskbar_edge_test.py -- the taskbar on each screen edge,
and its auto-hide and dodge-windows modes, each checked where it is DRAWN,
where it is HIT and where windows go.

WHAT THIS IS
------------
`desktop.taskbar.position` bottom | top | left | right and
`desktop.taskbar.visibility` show | autohide | dodge
(userland/apps/system/toywm/wm_taskbar.h). One band rectangle and one work
area (wm_workarea(), wm_internal.h) serve every edge, so each edge is
checked three ways the report could not fake on its own:

  * DRAWN: the pixel at the band's middle, between the buttons and the
    tray, is the strip's colour -- and the same spot on the OPPOSITE edge
    is not (the control: a strip drawn on every edge, or on none, fails).
  * HIT: a click on the Notepad button's reported centre minimizes it and
    a second restores it -- the button is where the hit test looks.
  * WHERE WINDOWS GO: Super+Up maximizes Notepad onto the work area, the
    screen less the band on that edge, and Super+Down restores it.

Then, at the bottom edge:

  * auto-hide: nothing reserved -- a maximized window is the whole screen
    -- the band slides off leaving a 2 px sliver; the real pointer at the
    screen's edge brings it back, drawn OVER the window, and it goes
    again once the pointer leaves.
  * dodge windows: hidden while the maximized window is under it, shown
    once the restored window clears its band.

    python3 tools/lib/vm.py --disk <copy> start
    python3 tools/tests/gui/taskbar_edge_test.py
    echo $?                            # 0 = every check passed

POSITIVE CONTROL
----------------
taskbar_band() answering the bottom band for every edge turns each
non-bottom edge's "drawn" and "work area" checks red; wm_workarea()
ignoring taskbar_reserved() turns the auto-hide maximize check red; and
wants_shown() (wm_taskbar_hide.c) ignoring the pointer leaves the strip
hidden when the pointer reaches the edge.

It leaves every setting it touched UNSET on the way out: `make iso`
syncs rather than reformats, so a setting written here outlives the run.
"""

RUNNER = {
    "covers": "the taskbar on each screen edge, auto-hide and dodge windows: drawn, hit and the work area",
}


import argparse
import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results  # noqa: E402

SETTINGS = ("taskbar.position", "taskbar.visibility", "taskbar.float", "taskbar.height",
            "taskbar.buttons", "start.position", "taskbar.align")
NOTEPAD = "Untitled - Notepad"


def rgb(v):
    return ((v >> 16) & 255, (v >> 8) & 255, v & 255)


def taskbar(dbg):
    return dbg.json("gui taskbar --json")


def arrow_codes():
    hdr = os.path.join(toolpath.TOOLS, "..", "kernel", "include", "api", "keyboard.h")
    codes = {}
    with open(hdr) as f:
        for line in f:
            parts = line.split()
            if len(parts) >= 3 and parts[0] == "#define" and parts[1].startswith("KEY_ARROW_"):
                codes[parts[1][len("KEY_ARROW_"):].lower()] = int(parts[2], 0)
    return codes


def wait_for(get, pred, timeout=8.0):
    """Poll `get()` until `pred` holds -- the WM's own report, never a
    guessed pause. The last value either way."""
    deadline = time.time() + timeout
    v = get()
    while not pred(v) and time.time() < deadline:
        time.sleep(0.15)   # sleep-ok: polling the report for a timed slide
        v = get()
    return v


def set_setting(dbg, name, value, pred):
    if value is None:
        dbg.send(f"sh config unset {name}")
    else:
        dbg.send(f"sh config set {name} {value}")
    tb = wait_for(lambda: taskbar(dbg), pred)
    dbg.settle()
    return tb


def expected_band(edge, sw, sh, t):
    return {"bottom": (0, sh - t, sw, t), "top": (0, 0, sw, t),
            "left": (0, 0, t, sh), "right": (sw - t, 0, t, sh)}[edge]


def workarea(edge, sw, sh, t):
    return {"bottom": (0, 0, sw, sh - t), "top": (0, t, sw, sh - t),
            "left": (t, 0, sw - t, sh), "right": (0, 0, sw - t, sh)}[edge]


def shot(qmp, tmp, name):
    from PIL import Image
    p = os.path.join(tmp, name + ".png")
    qmp.screenshot(p)
    return Image.open(p).convert("RGB")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "taskbar_edge_test")

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    tmp = tempfile.mkdtemp(prefix="taskbar_edge_")
    res = Results()
    arrow = arrow_codes()

    def notepad():
        return dbg.window(NOTEPAD) or {}

    def super_key(name):
        dbg.key(hex(arrow[name]), mods="super")

    with DebugConsole(args.sock) as dbg:
        dbg.settle()
        for k in SETTINGS:
            dbg.send(f"sh config unset desktop.{k}")
        dbg.send("gui pins set")   # window buttons only: the pins sit among them
        dbg.settle()
        dbg.open_app("Notepad")
        wait_for(lambda: taskbar(dbg), lambda t: any(b["title"] == NOTEPAD for b in t.get("buttons", [])), 20)
        dbg.settle()
        screen = dbg.state()["screen"]
        sw, sh = screen["w"], screen["h"]
        dbg.warp_cursor(qmp, sw // 2, sh // 2)

        for edge in ("bottom", "top", "left", "right"):
            print(edge)
            tb = set_setting(dbg, "desktop.taskbar.position", None if edge == "bottom" else edge,
                             lambda t: t.get("position") == edge)
            t = tb["h"]
            b = tb["band"]
            want = expected_band(edge, sw, sh, t)
            res.check(f"{edge}: the band is on the {edge} edge and reserved",
                      (b["x"], b["y"], b["w"], b["h"]) == want and tb["reserved"] == t
                      and tb["vertical"] == (edge in ("left", "right")),
                      f"band {b} want {want} reserved {tb['reserved']} vertical {tb['vertical']}")
            # Everything below is placed from the EXPECTED band, never the
            # reported one: a band reported on the wrong edge would carry
            # every probe there with it.
            ex, ey, ew, eh = want
            btn = next((x for x in tb["buttons"] if x["title"] == NOTEPAD), None)
            inside = lambda x, y: ex <= x < ex + ew and ey <= y < ey + eh
            st = tb["start"]
            res.check(f"{edge}: Start and the Notepad button lie in the band",
                      btn is not None and inside(st["cx"], st["cy"]) and inside(btn["cx"], btn["cy"]),
                      f"start ({st['cx']},{st['cy']}) button {btn and (btn['cx'], btn['cy'])}")

            # DRAWN: between the last button and the tray, mid-band; the
            # same spot mirrored onto the opposite edge is the desktop.
            along = tb["tray_x"] - 12
            if edge in ("left", "right"):
                spot = (ex + ew // 2, along)
                off = (sw - 1 - spot[0], spot[1])
            else:
                spot = (along, ey + eh // 2)
                off = (spot[0], sh - 1 - spot[1])
            im = shot(qmp, tmp, edge)
            res.check(f"{edge}: the strip is drawn there and not on the opposite edge",
                      im.getpixel(spot) == rgb(tb["bar"]) and im.getpixel(off) != rgb(tb["bar"]),
                      f"{spot}={im.getpixel(spot)} {off}={im.getpixel(off)} bar {rgb(tb['bar'])}")

            # HIT: the button where it is reported.
            if btn:
                dbg.click(btn["cx"], btn["cy"])
                gone = wait_for(notepad, lambda w: w.get("state") == "minimized")
                dbg.click(btn["cx"], btn["cy"])
                back = wait_for(notepad, lambda w: w.get("state") == "normal")
                res.check(f"{edge}: clicking the button minimizes and restores Notepad",
                          gone.get("state") == "minimized" and back.get("state") == "normal",
                          f"{gone.get('state')} then {back.get('state')}")

            # WHERE WINDOWS GO: maximized onto the work area.
            super_key("up")
            w = wait_for(notepad, lambda w: w.get("state") == "maximized")
            wa = workarea(edge, sw, sh, t)
            res.check(f"{edge}: a maximized window fills the work area beside the strip",
                      (w.get("x"), w.get("y"), w.get("w"), w.get("h")) == wa,
                      f"window {(w.get('x'), w.get('y'), w.get('w'), w.get('h'))} want {wa}")
            super_key("down")
            wait_for(notepad, lambda w: w.get("state") == "normal")
            dbg.settle()

        # --- auto-hide, at the bottom --------------------------------
        print("auto-hide")
        tb = set_setting(dbg, "desktop.taskbar.position", None, lambda t: t.get("position") == "bottom")
        t = tb["h"]
        dbg.warp_cursor(qmp, sw // 2, sh // 2)
        set_setting(dbg, "desktop.taskbar.visibility", "autohide", lambda t: t.get("visibility") == "autohide")
        tb = wait_for(lambda: taskbar(dbg), lambda t: t["band"]["y"] == sh - 2)
        res.check("auto-hide reserves nothing and slides off to a 2 px sliver",
                  tb["reserved"] == 0 and tb["band"]["y"] == sh - 2,
                  f"reserved {tb['reserved']} band {tb['band']}")
        super_key("up")
        w = wait_for(notepad, lambda w: w.get("state") == "maximized")
        res.check("auto-hide: a maximized window is the whole screen",
                  (w.get("x"), w.get("y"), w.get("w"), w.get("h")) == (0, 0, sw, sh),
                  f"window {(w.get('x'), w.get('y'), w.get('w'), w.get('h'))}")
        dbg.warp_cursor(qmp, sw // 2 + 100, sh - 1)
        tb = wait_for(lambda: taskbar(dbg), lambda t: t["band"]["y"] == sh - t["h"])
        dbg.settle()
        im = shot(qmp, tmp, "revealed")
        spot = (tb["tray_x"] - 12, sh - t // 2)
        res.check("the pointer at the screen's edge brings it back, drawn over the window",
                  tb["band"]["y"] == sh - t and im.getpixel(spot) == rgb(tb["bar"]),
                  f"band {tb['band']} {spot}={im.getpixel(spot)} bar {rgb(tb['bar'])}")
        dbg.warp_cursor(qmp, sw // 2, sh // 2)
        tb = wait_for(lambda: taskbar(dbg), lambda t: t["band"]["y"] == sh - 2)
        res.check("and it hides again once the pointer leaves", tb["band"]["y"] == sh - 2, f"band {tb['band']}")

        # --- dodge windows -------------------------------------------
        print("dodge")
        set_setting(dbg, "desktop.taskbar.visibility", "dodge", lambda t: t.get("visibility") == "dodge")
        tb = wait_for(lambda: taskbar(dbg), lambda t: t["band"]["y"] == sh - 2)
        res.check("dodge: hidden while the maximized window is under the strip",
                  tb["band"]["y"] == sh - 2 and tb["reserved"] == 0, f"band {tb['band']}")
        super_key("down")
        w = wait_for(notepad, lambda w: w.get("state") == "normal")
        clear = w.get("y", sh) + w.get("h", 0) <= sh - t
        tb = wait_for(lambda: taskbar(dbg), lambda t: t["band"]["y"] == sh - t["h"])
        res.check("dodge: shown once the restored window clears its band",
                  clear and tb["band"]["y"] == sh - t, f"window bottom {w.get('y', 0) + w.get('h', 0)} band {tb['band']}")

        for k in SETTINGS:
            dbg.send(f"sh config unset desktop.{k}")
        dbg.send("gui pins set files browser terminal")   # the shipped pins
        dbg.settle()

    return res.finish("taskbar_edge_test")


if __name__ == "__main__":
    sys.exit(main())
