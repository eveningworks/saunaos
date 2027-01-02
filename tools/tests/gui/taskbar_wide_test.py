#!/usr/bin/env python3
"""tools/tests/gui/taskbar_wide_test.py -- a wide side taskbar: labelled
rows, a packed tray, and its inner edge dragged to resize it, on a side
and at the bottom, once unlocked.

WHAT THIS IS
------------
`desktop.taskbar.width` sets a left or right strip's width; past the wide
minimum its buttons are rows of icon and name, a pin with no window too
(taskbar_rows(), userland/apps/system/toywm/wm_taskbar.h), and the tray
packs its icons side by side. Dragging the strip's inner edge resizes it
(wm_taskbar_resize.c). Each claim is checked where a person would see it:

  * ROWS: the Notepad row and the File Manager pin's row carry INK right
    of the icon -- and the same spot carries none with
    `desktop.taskbar.buttons` = icons at the same width (the control: a
    report saying "rows" over an icon column fails).
  * TRAY: the volume and network items share a row in a wide column and
    stack in the narrow one; a click on the volume item's reported centre
    opens its flyout.
  * THE LOCK: `desktop.taskbar.locked` is on by default, and then the
    edge shows no resize pointer and a drag of it changes nothing.
  * THE HANDLE: unlocked, the resize pointer at the band's inner edge, not
    on the buttons beside it, on both side edges.
  * THE DRAG: the width follows the pointer while held, but a maximized
    window keeps its place until the release -- the work area moves ONCE
    -- then fills the new work area; the width is written to the setting;
    a drag below the wide minimum snaps back to the icon column.
  * THE BOTTOM EDGE: the vertical resize pointer on the band's top edge,
    and a drag up writes `desktop.taskbar.height`.

    python3 tools/lib/vm.py --disk <copy> start
    python3 tools/tests/gui/taskbar_wide_test.py
    echo $?                            # 0 = every check passed

POSITIVE CONTROL
----------------
taskbar_rows() answering 0 turns the ink checks red; tray_walk() never
packing turns the shared-row check red; wm_layout_changed() called on
every motion of the drag turns "keeps its place until the release" red;
taskbar_resize_zone() ignoring taskbar_locked() turns the lock checks red.

It leaves every setting it touched UNSET on the way out.
"""

RUNNER = {
    "covers": "a wide side taskbar: labelled rows, the packed tray, the lock, dragging its edge to resize",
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

SETTINGS = ("taskbar.position", "taskbar.width", "taskbar.buttons", "taskbar.visibility",
            "taskbar.float", "taskbar.height", "taskbar.locked")
NOTEPAD = "Untitled - Notepad"
CURSOR_NORMAL, CURSOR_H, CURSOR_V = 0, 1, 2
WIDE = 220


def taskbar(dbg):
    return dbg.json("gui taskbar --json")


def wait_for(get, pred, timeout=8.0):
    """Poll `get()` until `pred` holds -- the WM's own report, never a
    guessed pause. The last value either way."""
    deadline = time.time() + timeout
    v = get()
    while not pred(v) and time.time() < deadline:
        time.sleep(0.15)   # sleep-ok: polling the WM's report
        v = get()
    return v


def set_setting(dbg, name, value, pred):
    dbg.send(f"sh config unset {name}" if value is None else f"sh config set {name} {value}")
    tb = wait_for(lambda: taskbar(dbg), pred)
    dbg.settle()
    return tb


def shot(qmp, tmp, name):
    from PIL import Image
    p = os.path.join(tmp, name + ".png")
    qmp.screenshot(p)
    return Image.open(p).convert("RGB")


def ink(im, x0, x1, cy, bg):
    """Pixels in the band x0..x1, 6 rows either side of cy, far from the
    strip's ground -- the label's glyphs, if it has any."""
    n = 0
    for y in range(cy - 6, cy + 7):
        for x in range(x0, x1):
            p = im.getpixel((x, y))
            if sum(abs(p[k] - bg[k]) for k in range(3)) > 120:
                n += 1
    return n


def rgb(v):
    return ((v >> 16) & 255, (v >> 8) & 255, v & 255)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "taskbar_wide_test")

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    tmp = tempfile.mkdtemp(prefix="taskbar_wide_")
    res = Results()

    with DebugConsole(args.sock) as dbg:
        dbg.settle()
        for k in SETTINGS:
            dbg.send(f"sh config unset desktop.{k}")
        dbg.send("gui pins set files")   # one pin with no window: a row of its own
        dbg.settle()
        if not dbg.window(NOTEPAD):   # exactly one: the checks follow it by title
            dbg.open_app("Notepad")
        wait_for(lambda: taskbar(dbg), lambda t: any(b["title"] == NOTEPAD for b in t.get("buttons", [])), 20)
        dbg.settle()
        screen = dbg.state()["screen"]
        sw, sh = screen["w"], screen["h"]
        dbg.warp_cursor(qmp, sw // 2, sh // 2)

        def notepad():
            return dbg.window(NOTEPAD) or {}

        def tray_group(pred):
            # Volume and network share one tray button (a group), whose
            # icons run ALONG a narrow column and ACROSS a packed row. Its
            # box is the SHELL'S, sent once it has drawn the strip anew: the
            # WM can report the new band before it has the new boxes.
            return wait_for(lambda: dbg.json("gui volume --json")["tray"], pred)

        # --- the narrow column, the control --------------------------
        tb = set_setting(dbg, "desktop.taskbar.position", "left", lambda t: t.get("position") == "left")
        narrow = tb["band"]["w"]
        grp = tray_group(lambda g: g["h"] > g["w"])
        res.check("a left strip starts as the icon column: narrow, no rows",
                  not tb["wide"] and not tb["rows"] and narrow == tb["btn_h"] + 2 * (tb["btn_x"] - tb["band"]["x"]),
                  f"wide {tb['wide']} rows {tb['rows']} band {tb['band']}")
        res.check("the narrow column stacks the tray group's icons along it",
                  grp["h"] > grp["w"], f"group {grp}")

        # --- wide: rows ----------------------------------------------
        tb = set_setting(dbg, "desktop.taskbar.width", WIDE, lambda t: t.get("col_w") == WIDE)
        res.check(f"width {WIDE}: the band is {WIDE} wide and the buttons are rows",
                  tb["band"]["w"] == WIDE and tb["reserved"] == WIDE and tb["wide"] and tb["rows"],
                  f"band {tb['band']} reserved {tb['reserved']} wide {tb['wide']} rows {tb['rows']}")
        btn = next((b for b in tb["buttons"] if b["title"] == NOTEPAD), None)
        pin = next((p for p in tb.get("pins", []) if p["app_id"] == "files"), None)
        res.check("the Notepad button and the File Manager pin are labelled in full",
                  btn and btn["label"] == NOTEPAD and pin and pin["label"] == "File Manager",
                  f"button {btn and btn['label']} pin {pin and pin['label']}")
        dbg.warp_cursor(qmp, sw - 40, sh // 2)   # off the strip: no hover ground
        im = shot(qmp, tmp, "rows")
        bg = rgb(tb["bar"])
        # Where a row's name starts, short of the column's middle -- where an
        # icon-only button centres its icon.
        x0, x1 = tb["btn_x"] + 44, tb["btn_x"] + tb["btn_w"] // 2 - 24
        row_ink = ink(im, x0, x1, btn["cy"], bg) if btn else 0
        pin_ink = ink(im, x0, x1, pin["cy"], bg) if pin else 0

        tb2 = set_setting(dbg, "desktop.taskbar.buttons", "icons", lambda t: not t.get("rows"))
        im2 = shot(qmp, tmp, "icons")
        btn2 = next((b for b in tb2["buttons"] if b["title"] == NOTEPAD), None)
        ctl_ink = ink(im2, x0, x1, btn2["cy"], bg) if btn2 else -1
        res.check("the rows carry their names as ink; an icon column of the same width does not",
                  row_ink > 40 and pin_ink > 40 and ctl_ink == 0,
                  f"notepad row {row_ink} pin row {pin_ink} icons-only {ctl_ink}")
        set_setting(dbg, "desktop.taskbar.buttons", None, lambda t: t.get("rows"))

        # --- the packed tray -----------------------------------------
        grp = tray_group(lambda g: g["w"] > g["h"] and g["h"] <= tb["btn_h"] + 16)
        res.check("the wide column packs the tray group's icons across one row",
                  grp["w"] > grp["h"] and grp["x"] + grp["w"] <= WIDE and grp["h"] <= tb["btn_h"] + 16,
                  f"group {grp}")
        dbg.click(grp["cx"], grp["cy"])
        opened = wait_for(lambda: dbg.json("gui quick --json"), lambda q: q["open"])
        res.check("a click on the packed group opens Quick Settings", opened["open"], f"{opened['open']}")
        dbg.click(sw - 40, sh // 2)   # a click away closes it
        wait_for(lambda: dbg.json("gui quick --json"), lambda q: not q["open"])

        # --- the lock ------------------------------------------------
        hx = WIDE - 2

        def drag(x0, y0, x1, y1, steps=4):
            dbg.warp_cursor(qmp, x0, y0)
            qmp.mouse_down()
            dbg.settle()
            for i in range(1, steps + 1):
                dbg.warp_cursor(qmp, x0 + (x1 - x0) * i // steps, y0 + (y1 - y0) * i // steps)
            qmp.mouse_up()
            dbg.settle()

        locked_cursor = dbg.probe(hx, sh // 2).get("cursor")
        drag(hx, sh // 2, hx + 60, sh // 2)
        tl = taskbar(dbg)
        res.check("locked by default: no resize pointer at the edge, and a drag of it changes nothing",
                  tl["locked"] and locked_cursor == CURSOR_NORMAL and tl["col_w"] == WIDE,
                  f"locked {tl['locked']} cursor {locked_cursor} col_w {tl['col_w']}")
        dbg.warp_cursor(qmp, sw - 40, sh // 2)
        set_setting(dbg, "desktop.taskbar.locked", "off", lambda t: not t.get("locked"))

        # --- the handle ----------------------------------------------
        res.check("the resize pointer at the inner edge, not on the buttons beside it",
                  dbg.probe(hx, sh // 2).get("cursor") == CURSOR_H
                  and dbg.probe(WIDE - 12, sh // 2).get("cursor") == CURSOR_NORMAL,
                  f"edge {dbg.probe(hx, sh // 2).get('cursor')} inside {dbg.probe(WIDE - 12, sh // 2).get('cursor')}")

        # --- the drag ------------------------------------------------
        dbg.click(btn["cx"], btn["cy"])   # minimizes the focused Notepad ...
        if notepad().get("state") == "minimized":
            dbg.click(btn["cx"], btn["cy"])   # ... and restores it, focused
        up = None
        hdr = os.path.join(toolpath.TOOLS, "..", "kernel", "include", "api", "keyboard.h")
        with open(hdr) as f:
            for line in f:
                p = line.split()
                if len(p) >= 3 and p[0] == "#define" and p[1] == "KEY_ARROW_UP":
                    up = int(p[2], 0)
        dbg.key(hex(up), mods="super")
        w = wait_for(notepad, lambda w: w.get("state") == "maximized")
        res.check("a maximized window starts beside the wide strip", w.get("x") == WIDE, f"window x {w.get('x')}")

        to = WIDE + 80
        dbg.warp_cursor(qmp, hx, sh // 2)
        qmp.mouse_down()
        dbg.settle()
        for x in range(hx + 20, to - 1, 20):
            dbg.warp_cursor(qmp, x, sh // 2)
        dbg.warp_cursor(qmp, to - 2, sh // 2)
        mid = taskbar(dbg)
        mid_w = notepad()
        res.check("while held, the width follows the pointer and the resize pointer stays",
                  mid["resizing"] and mid["col_w"] == WIDE + 80 and dbg.cursor_shape() == CURSOR_H,
                  f"resizing {mid['resizing']} col_w {mid['col_w']} cursor {dbg.cursor_shape()}")
        res.check("while held, the maximized window keeps its place (the work area moves once)",
                  mid_w.get("x") == WIDE, f"window x {mid_w.get('x')}")
        qmp.mouse_up()
        dbg.settle()
        after = wait_for(lambda: taskbar(dbg), lambda t: not t["resizing"])
        w = wait_for(notepad, lambda w: w.get("x") == WIDE + 80)
        stored = (dbg.send("sh config get desktop.taskbar.width") or "").strip().splitlines()
        res.check("the release keeps the width, writes it, and refits the maximized window",
                  after["col_w"] == WIDE + 80 and w.get("x") == WIDE + 80 and w.get("w") == sw - WIDE - 80
                  and any(l.strip() == str(WIDE + 80) for l in stored),
                  f"col_w {after['col_w']} window x {w.get('x')} w {w.get('w')} stored {stored}")

        # Below the wide minimum: the icon column again.
        x = after["band"]["w"] - 2
        dbg.warp_cursor(qmp, x, sh // 2)
        qmp.mouse_down()
        dbg.settle()
        for x in (x - 60, x - 140, 80):
            dbg.warp_cursor(qmp, x, sh // 2)
        qmp.mouse_up()
        dbg.settle()
        snap = wait_for(lambda: taskbar(dbg), lambda t: not t["resizing"] and t["band"]["w"] == narrow)
        res.check("a drag below the wide minimum snaps back to the icon column",
                  snap["band"]["w"] == narrow and not snap["rows"],
                  f"band {snap['band']} rows {snap['rows']} want {narrow}")

        # --- the right edge's handle ---------------------------------
        tb = set_setting(dbg, "desktop.taskbar.width", WIDE, lambda t: t.get("col_w") == WIDE)
        tb = set_setting(dbg, "desktop.taskbar.position", "right", lambda t: t.get("position") == "right")
        bx = tb["band"]["x"]
        res.check("on the right edge the handle is the band's left edge, and the rows stay",
                  tb["rows"] and dbg.probe(bx + 1, sh // 2).get("cursor") == CURSOR_H
                  and dbg.probe(bx + 12, sh // 2).get("cursor") == CURSOR_NORMAL,
                  f"rows {tb['rows']} band {tb['band']} edge {dbg.probe(bx + 1, sh // 2).get('cursor')}")

        # --- the bottom edge: the height ------------------------------
        tb = set_setting(dbg, "desktop.taskbar.position", None, lambda t: t.get("position") == "bottom")
        h0, by = tb["band"]["h"], tb["band"]["y"]
        edge_cursor = dbg.probe(sw // 2 + 200, by + 1).get("cursor")
        drag(sw // 2 + 200, by + 1, sw // 2 + 200, by - 19)
        tb = wait_for(lambda: taskbar(dbg), lambda t: not t["resizing"] and t["band"]["h"] == h0 + 20)
        stored = (dbg.send("sh config get desktop.taskbar.height") or "").strip().splitlines()
        res.check("at the bottom the band's top edge resizes it: a drag up writes the height",
                  edge_cursor == CURSOR_V and tb["band"]["h"] == h0 + 20 and tb["bar_h"] == h0 + 20
                  and any(l.strip() == str(h0 + 20) for l in stored),
                  f"cursor {edge_cursor} band {tb['band']} bar_h {tb['bar_h']} stored {stored}")

        for k in SETTINGS:
            dbg.send(f"sh config unset desktop.{k}")
        dbg.send("gui pins set files browser terminal")   # the shipped pins
        dbg.settle()

    return res.finish("taskbar_wide_test")


if __name__ == "__main__":
    sys.exit(main())
