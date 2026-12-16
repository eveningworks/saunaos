#!/usr/bin/env python3
"""tools/tests/gui/kbdmove_test.py -- a window moved and sized from the keyboard.

toywm's keyboard move and size (userland/apps/system/toywm/wm_kbdmove.c),
asserted by where the window lands:

  * Notepad's window menu has Move (Alt+F7) and Size (Alt+F8) after
    Fullscreen, both enabled;
  * Alt+F7 shows the move pointer on the caption; three Rights, two Downs
    and a Ctrl+Right, then Enter, move it 8+8+8+1 right and 16 down;
  * Alt+F7, four Rights (the pointer goes 32 px), Esc: back where it was;
  * Alt+F7, two Rights, a click: it stays 16 px over, the click ending it;
  * Alt+F8, Right picks the right edge and three more grow it 24 px;
    Left then Up make the top-left corner, two Lefts and an Up move it;
  * maximized, Move and Size are grey and Alt+F7 moves nothing.

w16 (userland/utils/w16/), the control menus 3.1 had:

  * mdi.exe's frame: Alt+Space, M, two Rights, Enter -- toywm's move,
    asked with WIN_KBD_MOVE -- puts the frame 16 px right;
  * its active document, Two: Alt+-, M, two Rights, Enter moves its
    caption 16 px in the frame (w16's own loop, user16.c); Alt+-, S and
    three Rights widen it 16 px (the first picks the edge); Alt+-, M, two
    Downs, Esc leave it where it was;
  * dialog.exe's Number dialog: Alt+Space, M, three Downs, Enter: 24 px down.

What a broken version would still pass: none of the geometry checks -- a
key that moves nothing leaves the window where it began, and each Esc
check is preceded by one that shows the same keys move it.

    python3 tools/tests/gui/kbdmove_test.py [--instance N] [--in-gui] [--keep DIR]
"""

RUNNER = {"covers": "keyboard Move/Size: toywm's Alt+F7/F8 and window menu, w16's control menus"}

import argparse
import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui          # noqa: E402
from qmp_test import QMPSession                        # noqa: E402
import port_guard  # noqa: E402
from harness import Results, poll  # noqa: E402

F7, F8 = "0xF79D", "0xF79E"
LEFT, RIGHT, UP, DOWN = "0xF784", "0xF785", "0xF780", "0xF781"
CTRL_RIGHT = "0xF792"
ENTER, ESC = "0x0a", "0x1b"
STEP = 8                     # ugfx_px(8) at display.scale 100 %, and w16's 1x pixels at scale 1
MDI_TITLE = "MDI test"
DLG_TITLE = "Dialog test (Win16)"
CAPTION = (0, 0, 168)        # w16's active caption


def keys(dbg, *ks, mods=""):
    for k in ks:
        dbg.key(k, mods=mods)


def notepad(dbg):
    for w in dbg.windows():
        if w.get("app_id") == "notepad" and not w.get("popup"):
            return w
    return None


def rect(w):
    return (w["x"], w["y"], w["w"], w["h"]) if w else None


def close_all(dbg):
    """Every top-level window gone, for the next part's clean desktop: by
    KILLING its process, not asking -- Notepad holds an edit here, asks
    before it closes, and the question nobody answered ate ten seconds a
    call while the window stayed."""
    for _ in range(12):
        ws = [w for w in dbg.windows() if not w.get("popup") and not w.get("dialog")]
        if not ws:
            break
        pid = ws[-1].get("client_pid")
        dbg.send(f"gui kill {pid}" if pid else f"gui close {ws[-1]['z']}")
        poll(lambda: len([w for w in dbg.windows() if not w.get("popup") and not w.get("dialog")])
             < len(ws), 5.0, step=0.05)
    dbg.settle()


def wait_rect(dbg, find, want, timeout=6.0):
    """The window's rect once it is `want`, or what it is at the timeout: a client's size arrives
    when it presents at it."""
    deadline = time.time() + timeout
    while True:
        r = rect(find())
        if r == want or time.time() > deadline:
            return r
        dbg.settle(0.3)


def toywm_checks(dbg, res):
    dbg.open_app("Notepad")
    dbg.settle(2.0)
    w = notepad(dbg)
    res.check("Notepad opens", w is not None, "no window")
    if not w:
        return
    x, y, ww, wh = rect(w)

    dbg.rclick(x + ww // 3, y + 8)
    dbg.settle()
    rows = [r for r in dbg.ctxmenu().get("rows", [])]
    labels = [r["label"] for r in rows]
    by = {r["label"]: r for r in rows}
    ok = "Fullscreen" in labels and labels[labels.index("Fullscreen") + 1:][:2] == ["Move", "Size"]
    res.check("the window menu has Move and Size after Fullscreen", ok, f"rows {labels}")
    res.check("...both enabled", ok and not by["Move"]["disabled"] and not by["Size"]["disabled"],
              f"Move {by.get('Move')} Size {by.get('Size')}")
    dbg.key(ESC)
    dbg.settle(0.3)

    dbg.key(F7, mods="alt")
    cx, cy = dbg.cursor()
    res.check("Alt+F7 puts the pointer on the caption, the move pointer",
              x <= cx < x + ww and y <= cy < y + 30 and dbg.cursor_shape() == DebugConsole.CURSOR_MOVE,
              f"pointer {(cx, cy)} shape {dbg.cursor_shape()} window {rect(w)}")
    keys(dbg, RIGHT, RIGHT, RIGHT, DOWN, DOWN)
    dbg.key(CTRL_RIGHT, mods="ctrl")
    dbg.key(ENTER)
    dbg.settle(0.5)
    want = (x + 3 * STEP + 1, y + 2 * STEP, ww, wh)
    got = wait_rect(dbg, lambda: notepad(dbg), want)
    res.check("...three Rights, two Downs, Ctrl+Right, Enter: 25 right, 16 down", got == want,
              f"{got}, wanted {want}")
    x, y = want[0], want[1]

    dbg.key(F7, mods="alt")
    p0 = dbg.cursor()
    keys(dbg, RIGHT, RIGHT, RIGHT, RIGHT)
    p1 = dbg.cursor()
    dbg.key(ESC)
    dbg.settle(0.5)
    got = rect(notepad(dbg))
    res.check("Alt+F7, four Rights take the pointer 32 px, and Esc puts the window back",
              p1[0] - p0[0] == 4 * STEP and got == (x, y, ww, wh), f"pointer {p0} -> {p1}, window {got}")

    dbg.key(F7, mods="alt")
    keys(dbg, RIGHT, RIGHT)
    cx, cy = dbg.cursor()
    dbg.click(cx, cy)
    dbg.settle(0.5)
    want = (x + 2 * STEP, y, ww, wh)
    got = wait_rect(dbg, lambda: notepad(dbg), want)
    res.check("Alt+F7, two Rights, a click: the click ends it there", got == want, f"{got}, wanted {want}")
    x = want[0]

    dbg.key(F8, mods="alt")
    keys(dbg, RIGHT, RIGHT, RIGHT, RIGHT)
    dbg.key(ENTER)
    want = (x, y, ww + 3 * STEP, wh)
    got = wait_rect(dbg, lambda: notepad(dbg), want)
    res.check("Alt+F8, Right picks the right edge and three more widen it 24 px", got == want,
              f"{got}, wanted {want}")
    ww = want[2]

    dbg.key(F8, mods="alt")
    keys(dbg, LEFT, UP, LEFT, LEFT, UP)
    dbg.key(ENTER)
    want = (x - 2 * STEP, y - STEP, ww + 2 * STEP, wh + STEP)
    got = wait_rect(dbg, lambda: notepad(dbg), want)
    res.check("...Left, Up make the top-left corner; two Lefts and an Up move it", got == want,
              f"{got}, wanted {want}")
    x, y, ww, wh = want

    dbg.key(F8, mods="alt")
    keys(dbg, DOWN, DOWN, DOWN)
    dbg.key(ESC)
    dbg.settle(0.5)
    got = wait_rect(dbg, lambda: notepad(dbg), (x, y, ww, wh))
    res.check("Alt+F8, Down, two Downs, Esc: the size it had", got == (x, y, ww, wh),
              f"{got}, wanted {(x, y, ww, wh)}")

    dbg.key(LEFT, mods="super")                  # Super+Left: snapped to the left half
    dbg.settle(1.0)
    w = notepad(dbg)
    snapped = (rect(w), w.get("snap"))
    if w.get("snap"):
        dbg.key(F7, mods="alt")
        keys(dbg, RIGHT, RIGHT, RIGHT, RIGHT, RIGHT, RIGHT)
        dbg.key(ESC)
        got = wait_rect(dbg, lambda: notepad(dbg), snapped[0])
        w = notepad(dbg)
        res.check("snapped, Alt+F7, six Rights, Esc: back in its tile", (got, w.get("snap")) == snapped,
                  f"{got} snap {w.get('snap')!r}, was {snapped}")
    else:
        res.check("Super+Left snaps Notepad, for the Esc check", False, f"{rect(w)} snap {w.get('snap')!r}")

    w = notepad(dbg)                             # maximized, from its window menu
    dbg.rclick(w["x"] + w["w"] // 3, w["y"] + 8)
    dbg.settle()
    row = dbg.ctxmenu_row("Maximize")
    if row:
        dbg.click(*row)
    dbg.settle(1.0)
    w = notepad(dbg)
    if w.get("state") != "maximized":
        res.check("the window menu maximizes Notepad, for the greyed check", False, f"state {w.get('state')}")
        return
    dbg.rclick(w["x"] + w["w"] // 3, w["y"] + 8)
    dbg.settle()
    by = {r["label"]: r for r in dbg.ctxmenu().get("rows", [])}
    res.check("maximized, Move and Size are grey",
              by.get("Move", {}).get("disabled") is True and by.get("Size", {}).get("disabled") is True,
              f"Move {by.get('Move')} Size {by.get('Size')}")
    dbg.key(ESC)
    before = rect(notepad(dbg))
    dbg.key(F7, mods="alt")
    keys(dbg, RIGHT, RIGHT)
    dbg.key(ENTER)
    dbg.settle(0.5)
    w = notepad(dbg)
    res.check("...and Alt+F7 moves nothing", rect(w) == before and w.get("state") == "maximized",
              f"{rect(w)} {w.get('state')}, was {before}")
    close_all(dbg)


def caption_box(qmp, tmp, name, frame):
    """Two's caption, as the active caption's colour below the frame's own, relative to the frame."""
    from PIL import Image
    path = os.path.join(tmp, name + ".png")
    qmp.screenshot(path)
    im = Image.open(path).convert("RGB")
    fx, fy, fw, fh = frame
    xs, ys = [], []
    for yy in range(fy + 40, fy + fh):
        for xx in range(fx, fx + fw):
            if im.getpixel((xx, yy)) == CAPTION:
                xs.append(xx - fx)
                ys.append(yy - fy)
    return (min(xs), min(ys), max(xs), max(ys)) if xs else None


def w16_checks(dbg, qmp, res, tmp):
    win = dbg.spawn("/bin/w16 /usr/share/w16/mdi.exe", MDI_TITLE)
    res.check("mdi.exe opens its frame", win is not None, "no window")
    if not win:
        return
    dbg.settle(1.5)
    f0 = rect(dbg.window(MDI_TITLE))
    dbg.key("0x20", mods="alt")
    dbg.settle(0.5)
    dbg.key("m")
    dbg.settle(0.5)
    keys(dbg, RIGHT, RIGHT)
    dbg.key(ENTER)
    want = (f0[0] + 2 * STEP, f0[1], f0[2], f0[3])
    got = wait_rect(dbg, lambda: dbg.window(MDI_TITLE), want)
    res.check("mdi.exe: Alt+Space, M, two Rights, Enter move the frame 16 px", got == want,
              f"{got}, wanted {want}")
    frame = got

    # A window reading keys by position (w16's: DOS's Alt+F7 is DOSKEY's) keeps Alt+F7 for itself.
    dbg.key(F7, mods="alt")
    keys(dbg, RIGHT, RIGHT)
    dbg.key(ENTER)
    dbg.settle(0.5)
    got = rect(dbg.window(MDI_TITLE))
    res.check("...and Alt+F7 is mdi.exe's own key: nothing moves", got == frame, f"{got}, was {frame}")

    c0 = caption_box(qmp, tmp, "two0", frame)
    res.check("...its active document's caption is found", c0 is not None, "no caption colour")
    if not c0:
        close_all(dbg)
        return
    dbg.key("-", mods="alt")
    dbg.settle(0.5)
    dbg.key("m")
    dbg.settle(0.5)
    keys(dbg, RIGHT, RIGHT)
    dbg.key(ENTER)
    dbg.settle(1.0)
    c1 = caption_box(qmp, tmp, "two1", frame)
    want = (c0[0] + 2 * STEP, c0[1], c0[2] + 2 * STEP, c0[3])
    res.check("Two: Alt+-, M, two Rights, Enter move it 16 px", c1 == want, f"{c1}, wanted {want}")

    dbg.key("-", mods="alt")
    dbg.settle(0.5)
    dbg.key("s")
    dbg.settle(0.5)
    keys(dbg, RIGHT, RIGHT, RIGHT)
    dbg.key(ENTER)
    dbg.settle(1.0)
    c2 = caption_box(qmp, tmp, "two2", frame)
    want = (c1[0], c1[1], c1[2] + 2 * STEP, c1[3]) if c1 else None
    res.check("...Alt+-, S, three Rights, Enter widen it 16 px", c2 == want, f"{c2}, wanted {want}")

    dbg.key("-", mods="alt")
    dbg.settle(0.5)
    dbg.key("m")
    dbg.settle(0.5)
    keys(dbg, DOWN, DOWN)
    dbg.key(ESC)
    dbg.settle(1.0)
    c3 = caption_box(qmp, tmp, "two3", frame)
    res.check("...Alt+-, M, two Downs, Esc leave it there", c3 == c2, f"{c3}, wanted {c2}")
    close_all(dbg)

    win = dbg.spawn("/bin/w16 /usr/share/w16/dialog.exe", DLG_TITLE)
    res.check("dialog.exe opens its window", win is not None, "no window")
    if not win:
        return
    dbg.settle(1.5)
    dbg.key("0xF789")                            # F2: the Number dialog
    dbg.settle(1.5)
    d = [w for w in dbg.windows() if "Number" in w["title"]]
    res.check("...F2 opens the Number dialog", len(d) == 1, f"windows {[w['title'] for w in dbg.windows()]}")
    if len(d) == 1:
        d0 = rect(d[0])
        dbg.key("0x20", mods="alt")
        dbg.settle(0.5)
        dbg.key("m")
        dbg.settle(0.5)
        keys(dbg, DOWN, DOWN, DOWN)
        dbg.key(ENTER)
        want = (d0[0], d0[1] + 3 * STEP, d0[2], d0[3])
        got = wait_rect(dbg, lambda: next((w for w in dbg.windows() if "Number" in w["title"]), None), want)
        res.check("the dialog: Alt+Space, M, three Downs, Enter: 24 px down", got == want,
                  f"{got}, wanted {want}")
        dbg.key(ESC)
    close_all(dbg)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true", help="the VM already shows the desktop")
    ap.add_argument("--keep", metavar="DIR", help="keep the screenshots in DIR")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "kbdmove_test")

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    res = Results()
    print("kbdmove_test: checks")
    try:
        toywm_checks(dbg, res)
        if args.keep:
            os.makedirs(args.keep, exist_ok=True)
            w16_checks(dbg, qmp, res, args.keep)
        else:
            with tempfile.TemporaryDirectory() as tmp:
                w16_checks(dbg, qmp, res, tmp)
    finally:
        dbg.close()
        qmp.close()
    print(f"\nkbdmove_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print("  FAILED:", f)
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
