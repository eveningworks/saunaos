#!/usr/bin/env python3
"""Corners (desktop.corners) and the always-visible scrollbar
(desktop.scrollbars) reach a running app, by pixel.

WHAT IT CHECKS, and what a broken version would still pass:

  - About's Close button, its exact top-left pixel: under Square it is
    the button's own edge, under Small (4 px) the window behind it -- and
    the change lands in an app ALREADY OPEN (WIN_EV_SETTING ->
    utheme_settings_reload()). A radius that only read the setting at
    start would pass a test that opened the app afterwards;
  - desktop.titlebar on About, ALREADY OPEN: Soft grey's bar is its grey
    with no blue left, Classic's is 8 px (at 100%) lower than Blue's; the
    page keeps its size under each;
  - a settled frame of a scrollable list at rest: with Always the bar's
    column shows the groove, with "When pointed at" plain field white.
    A pointer resting on the list would widen the bar in either mode, so
    the pointer is parked away first;
  - the bar's far column is the groove, not field: an inset left a
    one-pixel gap that a whole-widget focus ring filled only while the
    selection was scrolled away.

Geometry from `gui widgets`; pixels from settled screendumps.
"""

RUNNER = {
    "covers": "desktop.titlebar changes an open window's bar; desktop.corners reaches an open app's button corner; desktop.scrollbars draws the groove at rest, flush with the edge",
}

import os
import tempfile
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard  # noqa: E402
from harness import Results  # noqa: E402

_res = Results()
check = _res.check


def luminance(p):
    return (p[0] * 299 + p[1] * 587 + p[2] * 114) // 1000


def pixel(qmp, path, x, y):
    from PIL import Image
    qmp.screenshot(path)
    with Image.open(path) as im:
        return im.convert("RGB").getpixel((x, y))


def setting(dbg, name, value, machine=False):
    # A root app (First-boot setup, started by `sh`) has no person's layer
    # and follows the MACHINE's value (base/uconf.h): --machine writes /etc.
    dbg.send(f"sh config {'--machine ' if machine else ''}set {name} {value}")
    time.sleep(1.5)
    dbg.settle()


def finish():
    return _res.finish("corners_test")


def main():
    import argparse
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--tmp", default=tempfile.gettempdir())
    args = ap.parse_args()
    port_guard.resolve_instance(args, "corners_test")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    shot = os.path.join(args.tmp, f"corners_{os.getpid()}.png")
    print("corners and scrollbars (ui/utheme.h)")

    win = dbg.spawn("/bin/wm/system/about", "About")
    if not check("About opens", win is not None):
        return finish()
    dbg.settle()
    w = dbg.widgets("About").get("close")
    if not check("About reports its Close button", w is not None):
        return finish()
    cx, cy = w["screen"]["x"], w["screen"]["y"]
    dbg.move(10, 10)
    setting(dbg, "desktop.corners", "square")
    sq = pixel(qmp, shot, cx, cy)
    setting(dbg, "desktop.corners", "small")
    sm = pixel(qmp, shot, cx, cy)
    check("under Square the button's corner pixel is its edge, under Small the window behind it",
          luminance(sm) - luminance(sq) > 40, f"square {sq} small {sm}")

    # The title bar's look, on the window that is open.
    def bar(word):
        setting(dbg, "desktop.titlebar", word)
        now = dbg.window("About")
        c = now["content"]
        # Above the content's middle, just under the bar's top: clear of the title and the buttons.
        px = pixel(qmp, shot, c["x"] + c["w"] // 2 + c["w"] // 5, now["y"] + 4)
        return c["y"] - now["y"], (c["w"], c["h"]), px
    blue, grey, classic = bar("blue"), bar("grey"), bar("classic")
    check("Blue and Soft grey paint an open window's bar their own colour",
          blue[2] == (0x32, 0x5A, 0xA0) and grey[2] == (0xCF, 0xD3, 0xD9), f"blue {blue[2]} grey {grey[2]}")
    check("Classic's bar is 8 px lower, and the page under every bar keeps its size",
          blue[0] == grey[0] == classic[0] + 8 and blue[1] == grey[1] == classic[1], f"{blue} {grey} {classic}")
    dbg.send("sh config unset desktop.titlebar")
    dbg.settle()

    # A scrollable list at rest: First-boot setup's keyboard layouts.
    dbg.send("sh fbs now")
    end = time.time() + 10
    while time.time() < end and "next" not in dbg.widgets("First-boot setup"):
        time.sleep(0.3)
    nx, ny = dbg.widget_center("next", "First-boot setup")
    dbg.click(nx, ny)
    time.sleep(1.5)
    lb = dbg.widgets("First-boot setup").get("layouts")
    if not check("the Keyboard step reports its layout list", lb is not None):
        return finish()
    bx = lb["screen"]["x"] + lb["w"] - 4
    by = lb["screen"]["y"] + lb["h"] - 6     # low in the bar, below the thumb at the top
    dbg.move(10, 10)
    setting(dbg, "desktop.scrollbars", "always", machine=True)
    al = pixel(qmp, shot, bx, by)
    edge = pixel(qmp, shot, lb["screen"]["x"] + lb["w"] - 1, by)
    setting(dbg, "desktop.scrollbars", "auto", machine=True)
    au = pixel(qmp, shot, bx, by)
    setting(dbg, "desktop.scrollbars", "always", machine=True)
    check("Always draws the groove at rest; When pointed at leaves the field white there",
          luminance(au) - luminance(al) > 4 and luminance(au) > 245, f"always {al} auto {au}")
    check("the bar is flush with the list's far edge -- no column of field between",
          abs(luminance(edge) - luminance(al)) <= 4, f"edge {edge} groove {al}")
    return finish()


if __name__ == "__main__":
    sys.exit(main())
