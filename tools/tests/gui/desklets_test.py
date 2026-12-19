"""tools/tests/gui/desklets_test.py -- a desklet added, stacked, moved and removed.

Desklets are widgets on the desktop (docs/design/desklets-design.md): a
host process draws each into a window the compositor keeps in a layer of
its own. Adds a Clock through the desktop's right-click menu (Add widget >
Clock), the way a person does, then asserts:

  * `gui desklets` lists it, its card's corner where the desktop was
    right-clicked, and the screen there CHANGED -- it is drawn, not just
    listed;
  * it is NOT on the taskbar, and `gui windows` calls it a desklet;
  * adding it entered EDIT MODE: its strip is up, and a drag of its card
    moves it by the drag; the strip's Done ends edit mode, the strip goes,
    and a drag then moves nothing;
  * a window opened over it stacks ABOVE it, and pressing the desklet
    raises it among desklets only: Notepad stays over it;
  * the press gives it the keyboard (`focus` in `gui desklets`), and a
    press on the empty desktop takes it back;
  * the desktop's Edit widgets brings the strip back, and its remove
    button takes the desklet off the desktop.

What a broken version would still pass: nothing of the stacking or the
taskbar -- a desklet left an ordinary window is listed on the strip,
stacks in activation order (over Notepad once pressed) and keeps the
focus after the desktop is pressed.

THE STRIP IS FOUND BY THE HOST'S GEOMETRY (apps/system/desklets:
dk_margin() 10, dk_btn() 30, a 6 px gap, the strip 30 + 8, each through
ugfx_px() at the screen's scale): the host reports no widget map for a
desklet.

    python3 tools/tests/gui/desklets_test.py [--instance N] [--in-gui] [--keep DIR]
"""

RUNNER = {"covers": "desklets: Add widget menu, layer below windows, focus, edit mode, drag, remove"}

import argparse
import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui          # noqa: E402
from qmp_test import QMPSession                        # noqa: E402
import port_guard  # noqa: E402
from harness import Results, poll  # noqa: E402

MARGIN = BTN = GAP = STRIP = CLOCK_W = 0   # the host's geometry, scaled in run()
AT = (600, 220)                           # empty desktop: right of the icons, under the sky


def desklets(dbg):
    return dbg.json("gui desklets").get("desklets", [])


def wait_for(fn, timeout=15.0):
    return poll(fn, timeout)


def crop(qmp, tmp, name, box):
    from PIL import Image
    path = f"{tmp}/{name}.png"
    qmp.screenshot(path)
    return Image.open(path).convert("RGB").crop(box)


def changed_share(a, b):
    pa, pb = a.load(), b.load()
    w, h = a.size
    diff = sum(1 for y in range(h) for x in range(w) if pa[x, y] != pb[x, y])
    return diff / float(w * h)


def add_clock(dbg, res):
    # THE TYPES ARE READ ON THE WM'S WORKER after the desktop comes up, so
    # a menu opened at once may still offer none (greyed): ask again.
    def menu_row():
        dbg.rclick(*AT)
        m = dbg.ctxmenu()
        r = next((r for r in m.get("rows", []) if r.get("label") == "Add widget"), None)
        if r and not r.get("disabled"):
            return m, r
        dbg.key(0x1b)   # closed, to ask again
        return None
    got = poll(menu_row, 20.0, step=1.0)
    m, row = got if got else (dbg.ctxmenu(), None)
    res.check("the desktop's menu has Add widget", row is not None, f"menu={m}")
    if not row:
        return False
    dbg.send(f"gui warp {m['x'] + 20} {row['cy']}")
    dbg.settle()
    # THE SUBMENU OPENS ON HOVER, a frame or more after the pointer arrives.
    sub = wait_for(lambda: (dbg.ctxmenu().get("sub") or {}).get("rows") and dbg.ctxmenu()["sub"], 5.0) or {}
    labels = [r["label"] for r in sub.get("rows", [])]
    res.check("Add widget lists Clock, Note and System",
              {"Clock", "Note", "System"} <= set(labels), f"sub={labels}")
    clock = next((r for r in sub.get("rows", []) if r["label"] == "Clock"), None)
    if not clock:
        return False
    dbg.click(sub["x"] + 20, clock["cy"])
    return True


def px(n, scale):
    """ugfx_px(): a fixed pixel at the display's scale, rounded."""
    return n if scale == 100 else max(1, (n * scale + 50) // 100)


def run(dbg, qmp, res, tmp):
    global MARGIN, BTN, GAP, STRIP, CLOCK_W
    sc = dbg.state().get("scale", 100)
    MARGIN, BTN, GAP = px(10, sc), px(30, sc), px(6, sc)
    STRIP, CLOCK_W = px(30, sc) + px(8, sc), px(320, sc)   # clock.desklet's Size=
    before = {d["win"] for d in desklets(dbg)}
    crop_box = (AT[0] + 4, AT[1] + 4, AT[0] + 200, AT[1] + 80)
    empty = crop(qmp, tmp, "empty", crop_box)
    if not add_clock(dbg, res):
        return
    new = wait_for(lambda: [d for d in desklets(dbg) if d["win"] not in before])
    res.check("Add widget > Clock puts a desklet on the desktop", bool(new), f"desklets={desklets(dbg)}")
    if not new:
        return
    d = new[0]
    base_w = CLOCK_W + 2 * MARGIN   # its window with no strip
    # ADDING ENTERS EDIT MODE (KDE 6's): the strip is up, on the side with room.
    res.check("adding enters edit mode: its strip is up", d["w"] == base_w + STRIP, f"desklet={d}")
    left = d["x"] + MARGIN + STRIP == AT[0]
    card = lambda x: (x["x"] + MARGIN + (STRIP if left else 0), x["y"] + MARGIN)   # noqa: E731
    cx0, cy0 = card(d)
    res.check("its card's corner is where the desktop was right-clicked",
              abs(cx0 - AT[0]) <= 2 and abs(cy0 - AT[1]) <= 2, f"desklet={d} left={left}")
    dbg.warp_cursor(qmp, *dbg_park(dbg))   # the pointer out of the crop
    drawn = crop(qmp, tmp, "drawn", crop_box)
    share = changed_share(empty, drawn)
    res.check("...and it is DRAWN: the desktop under it changed", share > 0.3, f"{share:.0%} of the card changed")

    titles = [b.get("title") for b in dbg.taskbar()["buttons"]]
    res.check("it has no taskbar button", "Clock" not in titles, f"taskbar={titles}")
    w = next((w for w in dbg.windows() if w.get("desklet")), None)
    res.check("gui windows calls it a desklet", w is not None, f"windows={dbg.windows()}")

    def me():
        return next((x for x in desklets(dbg) if x["win"] == d["win"]), None)

    def strip_btn(x, b):
        """Centre of strip button b (move, resize, settings, remove, done)."""
        cx, cy = card(x)
        bx = x["x"] + MARGIN if left else cx + CLOCK_W + (STRIP - BTN)
        return bx + BTN // 2, cy + b * (BTN + GAP) + BTN // 2

    # THE DRAG, in edit mode: by the card, which a clock takes no press in.
    x0, y0 = cx0 + 30, cy0 + 30
    # A REAL drag (QMP), held before it moves as a hand holds it: the move
    # is the compositor's once the host asks (WIN_REQ_MOVE_START), and a
    # synthetic `gui drag` is over before that request arrives.
    dbg.warp_cursor(qmp, x0, y0)
    qmp.drag(x0, y0, x0 + 80, y0 + 60)
    moved = wait_for(lambda: (me() or {}).get("y") != d["y"] and me(), 5.0)
    res.check("in edit mode a drag of the card moves it by the drag",
              bool(moved) and abs(moved["x"] - d["x"] - 80) <= 3 and abs(moved["y"] - d["y"] - 60) <= 3,
              f"before={d} after={moved}")
    if not moved:
        return

    # DONE ends edit mode: the strip goes, and the card no longer moves.
    dbg.click(*strip_btn(moved, 4))
    locked = wait_for(lambda: (me() or {}).get("w") == base_w and me(), 5.0)
    res.check("Done ends edit mode: the strip goes", bool(locked), f"desklets={desklets(dbg)}")
    if not locked:
        return
    lx, ly = locked["x"] + MARGIN + 30, locked["y"] + MARGIN + 30
    dbg.warp_cursor(qmp, lx, ly)
    qmp.drag(lx, ly, lx + 80, ly + 60)
    dbg.settle()
    still = me()
    res.check("...and out of it a drag moves nothing",
              still and (still["x"], still["y"]) == (locked["x"], locked["y"]), f"before={locked} after={still}")

    dbg.open_app("Notepad")
    np = wait_for(lambda: dbg.window("Untitled - Notepad") or next(
        (w for w in dbg.windows() if (w.get("icon") or {}).get("name") == "notepad"), None))
    res.check("Notepad opened", np is not None, f"windows={dbg.windows()}")
    if not np:
        return

    def stack(pred):
        return next((w["stack"] for w in dbg.windows() if pred(w)), None)

    np_pid = np["client_pid"]
    is_np = (lambda w: w["client_pid"] == np_pid and not w.get("desklet") and not w.get("popup"))
    res.check("Notepad stacks over the desklet",
              stack(lambda w: w.get("desklet")) < stack(is_np), f"windows={dbg.windows()}")

    # A press on the desklet's card where Notepad does not cover it.
    dl = me()
    pts = [(dl["x"] + MARGIN + dx, dl["y"] + MARGIN + dy)
           for dy in range(10, dl["h"] - 2 * MARGIN - 10, 12) for dx in range(10, dl["w"] - 2 * MARGIN - 10, 12)]
    def uncovered(np):
        return [(x, y) for x, y in pts
                if not (np["x"] <= x < np["x"] + np["w"] and np["y"] <= y < np["y"] + np["h"])]
    free = uncovered(np)
    if not free:   # a big screen's Notepad covers it all: dragged aside by its title bar
        tx, ty = np["x"] + 200, np["y"] + 10
        dbg.drag(tx, ty, tx + dl["x"] + dl["w"] - np["x"] + 20, ty, steps=12)
        np = next((w for w in dbg.windows() if is_np(w)), np)
        free = uncovered(np)
    res.check("part of the desklet is not under Notepad", bool(free), f"notepad={np} desklet={dl}")
    if not free:
        return
    dbg.click(*free[0])
    res.check("pressing the desklet keeps Notepad over it",
              stack(lambda w: w.get("desklet")) < stack(is_np), f"windows={dbg.windows()}")
    res.check("...and gives the desklet the keyboard", bool((me() or {}).get("focus")), f"desklets={desklets(dbg)}")
    dbg.click(*dbg_park(dbg))
    res.check("a press on the desktop takes the keyboard back",
              not (me() or {}).get("focus"), f"desklets={desklets(dbg)}")
    z = next((w["z"] for w in dbg.windows() if is_np(w)), None)
    if z is not None:
        dbg.send(f"gui close {z}")
        dbg.settle(1.0)

    # EDIT WIDGETS on the desktop's menu brings the strips back; the strip's
    # remove button then takes it off the desktop.
    px_, py_ = dbg_park(dbg)
    dbg.rclick(px_, py_)
    row = dbg.ctxmenu_row("Edit widgets")
    res.check("the desktop's menu has Edit widgets", row is not None, f"menu={dbg.ctxmenu()}")
    if not row:
        return
    dbg.click(*row)
    editing = wait_for(lambda: (me() or {}).get("w") == base_w + STRIP and me(), 5.0)
    res.check("Edit widgets brings the strip back", bool(editing), f"desklets={desklets(dbg)}")
    if not editing:
        return
    left = editing["x"] + STRIP == still["x"]   # the side with room, chosen again
    dbg.click(*strip_btn(editing, 3))
    gone = wait_for(lambda: me() is None, 5.0)
    res.check("the strip's remove button takes it off the desktop", gone, f"desklets={desklets(dbg)}")


def dbg_park(dbg):
    """An empty spot of the desktop -- asked of `gui probe`, since where
    Notepad opens (and is dragged to) depends on the screen."""
    sw = dbg.state()["screen"]["w"]
    for x, y in ((sw - 120, AT[1] + 300), (AT[0] - 60, AT[1] + 340), (sw - 120, 60), (AT[0] + 40, 60)):
        if dbg.probe(x, y).get("region") == "desktop":
            return (x, y)
    return (sw - 120, AT[1] + 300)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true", help="the VM already shows the desktop")
    ap.add_argument("--keep", metavar="DIR", help="keep the screenshots in DIR")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "desklets_test")

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    res = Results()
    print("desklets_test: checks")
    try:
        if args.keep:
            run(dbg, qmp, res, args.keep)
        else:
            with tempfile.TemporaryDirectory() as tmp:
                run(dbg, qmp, res, tmp)
    finally:
        dbg.close()
        qmp.close()
    print(f"\ndesklets_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print("  FAILED:", f)
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
