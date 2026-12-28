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
  * the desktop's Edit widgets brings the strip back;
  * the strip's gear opens the settings, where the Station face greys the
    24-hour row and not the seconds' one; OK then draws a white dial with
    the date beside it, a red second hand that MOVES and points at the
    guest's own second, and the dial follows the card when the strip's
    resize makes it square;
  * IDLE WHEN NOBODY CAN SEE A CHANGE, by the frames it presents (`present`
    in `gui desklets`): partly covered by Notepad it goes on ticking (the
    control); wholly covered, by Notepad maximized, not one frame comes in
    four seconds of the tray clock; uncovered, they come again. With its
    seconds off it draws once when the clock is set, then not until the
    minute turns, and then once;
  * the strip's remove button takes the desklet off the desktop;
  * THE HOST RUNS ONLY WHILE THERE IS A DESKLET: not before the first add
    (and Edit widgets is greyed), then as "Desktop widgets" among Task
    Manager's background processes; killed, it comes back with its desklet.
    The last one removed ends edit mode; the host stays for the Undo, which
    puts the desklet back, and goes once the notice does. AN ADD THAT
    CROSSES ITS GOING IS NOT LOST: the host stopped while its notice
    runs out and a widget is added, then let run. Last, an add starts it anew.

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

RUNNER = {"covers": "desklets: Add widget menu, layer below windows, focus, edit mode, drag, remove, the host only while there is one"}

import argparse
import math
import os
import re
import sys
import tempfile
import time
from datetime import datetime, timedelta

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


def host(dbg):
    return dbg.json("gui desklets").get("host")


def hosts(dbg):
    return [p["pid"] for p in dbg.processes_named("desklets")]


def menu_item(dbg, label, at=None):
    """The desktop menu's row `label`, the menu left open."""
    dbg.rclick(*(at or dbg_park(dbg)))
    return next((r for r in dbg.ctxmenu().get("rows", []) if r.get("label") == label), {})


def none_yet(dbg, res):
    dbg.settle()
    res.check("with no desklet there is no host", host(dbg) == 0 and hosts(dbg) == [],
              f"host={host(dbg)} running={hosts(dbg)}")
    row = menu_item(dbg, "Edit widgets", AT)
    res.check("...and Edit widgets is greyed", row.get("disabled") is True, f"row={row}")
    dbg.key(0x1b)


def in_taskmgr(dbg, res):
    pid = host(dbg)
    dbg.spawn("/bin/wm/system/taskmgr", "Task Manager")
    want = f"taskmgr: background {pid} Desktop widgets"
    seen = []
    ok = wait_for(lambda: seen.extend(dbg.logs("taskmgr: background")) or any(want in x for x in seen), 15.0)
    res.check("Task Manager has it among the background processes, as Desktop widgets", bool(ok),
              f"host={pid} logged={seen[-4:]}")
    w = dbg.window("Task Manager")
    if w:
        dbg.send(f"gui close {w['z']}")
        wait_for(lambda: dbg.window("Task Manager") is None, 10.0)


def notice(dbg, title="Clock removed"):
    n = dbg.state().get("notice") or {}
    return n if n.get("title") == title else None


def notice_gone(dbg):
    """The Undo notice left to run out, the pointer nowhere near it."""
    return bool(wait_for(lambda: notice(dbg) is None, 40.0))


def add_again(dbg):
    """Add widget > Clock, the submenu's row clicked."""
    row = menu_item(dbg, "Add widget", AT)
    dbg.send(f"gui warp {dbg.ctxmenu()['x'] + 20} {row['cy']}")
    sub = wait_for(lambda: (lambda m: m.get("sub") if (m.get("sub") or {}).get("rows") else None)(dbg.ctxmenu()), 5.0)
    clock = next(r for r in sub["rows"] if r["label"] == "Clock")
    dbg.click(sub["x"] + 20, clock["cy"])


def remove_by_menu(dbg):
    d = desklets(dbg)[0]
    dbg.rclick(d["x"] + d["w"] // 2, d["y"] + d["h"] // 2)
    # THE HOST'S OWN POPUP, not the desktop's menu: its row by its letter.
    up = wait_for(lambda: any(w.get("popup") for w in dbg.windows()), 5.0)
    if up:
        dbg.settle()
        dbg.key(ord("r"))
    return bool(up) and bool(wait_for(lambda: desklets(dbg) == [], 5.0))


def lifetime(dbg, qmp, res):
    """From the last desklet's removal on, its notice still up."""
    dbg.warp_cursor(qmp, AT[0], 60)   # a notice under the pointer never runs out
    pid = host(dbg)
    res.check("removing the last one ends edit mode", bool(wait_for(
        lambda: not menu_checked(dbg), 5.0)))
    n = wait_for(lambda: notice(dbg), 10.0) or {}
    undo = next((b for b in n.get("buttons", []) if b["label"] == "Undo"), None)
    res.check("the host stays while the removal can be undone", bool(undo) and pid and hosts(dbg) == [pid],
              f"host={pid} running={hosts(dbg)} notice={n}")
    if not undo:
        return
    dbg.click(undo["x"] + undo["w"] // 2, undo["y"] + undo["h"] // 2)
    res.check("Undo puts it back, by the same host",
              bool(wait_for(lambda: len(desklets(dbg)) == 1, 5.0)) and host(dbg) == pid, f"{desklets(dbg)}")

    # On the screen before it is in the file: killed between the two, it is not saved.
    res.check("...and it is saved again", bool(wait_for(
        lambda: "[desklet " in (dbg.send("sh cat /home/user/.config/desklets.conf") or ""), 5.0)))
    dbg.send(f"sh kill -9 {pid}")
    back = wait_for(lambda: host(dbg) not in (0, pid) and desklets(dbg), 20.0)
    res.check("killed, the host comes back with its desklet", bool(back), f"{dbg.json('gui desklets')}")
    res.check("...in its place from its first frame, as at a sign-in",
              bool(back) and not any(d["late"] for d in desklets(dbg)), f"{desklets(dbg)}")
    if not back:
        return

    pid = host(dbg)
    if not res.check("the desklet's own menu removes it", remove_by_menu(dbg), f"{desklets(dbg)}"):
        return
    wait_for(lambda: notice(dbg), 10.0)
    # THE CROSSING: stopped, the host has both the notice's end and the add
    # waiting, in that order, so it says it is idle having handled neither add.
    dbg.send(f"sh kill -STOP {pid}")
    closed = notice_gone(dbg)
    add_again(dbg)
    dbg.send(f"sh kill -CONT {pid}")
    res.check("an add that crosses the host's going is kept",
              bool(closed) and bool(wait_for(lambda: len(desklets(dbg)) == 1, 15.0)),
              f"closed={closed} {dbg.json('gui desklets')}")
    dbg.settle()
    res.check("...by the same host, which was not let go", host(dbg) == pid and len(desklets(dbg)) == 1,
              f"was {pid}: {dbg.json('gui desklets')}")

    pid = host(dbg)
    if not res.check("it is removed again", remove_by_menu(dbg), f"{desklets(dbg)}"):
        return
    wait_for(lambda: notice(dbg), 10.0)
    notice_gone(dbg)
    gone = wait_for(lambda: host(dbg) == 0 and hosts(dbg) == [], 15.0)
    res.check("the notice gone, so is the host", bool(gone), f"host={host(dbg)} running={hosts(dbg)}")
    folders = dbg.send("sh ls /home/user/.local/share/desklets") or ""
    res.check("...leaving no folder of a removed desklet", not re.search(r"^\s*\d+/?\s*$", folders, re.M), folders)
    # LONGER THAN A RESTART WOULD TAKE (wm_desklets.c's RETRY_TICKS, 2 s).
    c0 = dbg.clock_ticks()
    wait_for(lambda: dbg.clock_ticks() >= c0 + 4, 20.0)
    res.check("...and it is not started again", host(dbg) == 0 and hosts(dbg) == [], f"running={hosts(dbg)}")
    add_again(dbg)
    res.check("an add starts it anew", bool(wait_for(lambda: host(dbg) and len(desklets(dbg)) == 1, 15.0)),
              f"{dbg.json('gui desklets')}")
    # UNDER DO NOT DISTURB no notice is shown, so there is no Undo to wait for:
    # its answer comes before the sender even has its id.
    dbg.settle()
    dbg.send("sh config set desktop.notifications.dnd on")
    quiet = wait_for(lambda: dbg.json("gui notify --json").get("dnd"), 10.0)
    ok = bool(quiet) and remove_by_menu(dbg)
    gone = ok and wait_for(lambda: host(dbg) == 0 and hosts(dbg) == [], 8.0)
    res.check("removed under Do Not Disturb, the host goes at once", bool(gone),
              f"dnd={quiet} removed={ok} host={host(dbg)} notice={notice(dbg)}")
    dbg.send("sh config set desktop.notifications.dnd off")


def menu_checked(dbg):
    row = menu_item(dbg, "Edit widgets")
    dbg.key(0x1b)
    return bool(row.get("checked"))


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
    if not before:   # a disk with a desklet on it has a host
        none_yet(dbg, res)
    if not add_clock(dbg, res):
        return
    new = wait_for(lambda: [d for d in desklets(dbg) if d["win"] not in before])
    res.check("Add widget > Clock puts a desklet on the desktop", bool(new), f"desklets={desklets(dbg)}")
    if not new:
        return
    d = new[0]
    base_w = CLOCK_W + 2 * MARGIN   # its window with no strip
    # ADDING ENTERS EDIT MODE (KDE 6's): the strip is up, on the side with
    # room. LISTED BEFORE ITS FIRST FRAME, which the picture below needs.
    d = wait_for(lambda: next((x for x in desklets(dbg) if x["win"] == d["win"] and x["w"] > base_w and x["present"]),
                              None), 5.0) or d
    res.check("adding enters edit mode: its strip is up", d["w"] == base_w + STRIP, f"desklet={d}")
    card = lambda x: tuple(x["card"][:2])   # noqa: E731
    cx0, cy0 = card(d)
    res.check("its card's corner is where the desktop was right-clicked",
              abs(cx0 - AT[0]) <= 2 and abs(cy0 - AT[1]) <= 2, f"desklet={d}")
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
        # THE WINDOW IS THE CARD AND THE STRIP with a margin round both.
        left = x["card"][0] - x["x"] > MARGIN
        bx = x["x"] + MARGIN if left else x["x"] + x["w"] - MARGIN - BTN
        return bx + BTN // 2, x["y"] + MARGIN + b * (BTN + GAP) + BTN // 2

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
    moved = edges(dbg, qmp, res, tmp, me, strip_btn)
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
    def uncovered(np, edge=16):   # clear of the border too: a press just outside it takes the resize edge
        return [(x, y) for x, y in pts
                if not (np["x"] - edge <= x < np["x"] + np["w"] + edge and
                        np["y"] - edge <= y < np["y"] + np["h"] + edge)]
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
    in_taskmgr(dbg, res)
    covered(dbg, res, me, lambda: next((w for w in dbg.windows() if is_np(w)), None))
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
    sized = faces(dbg, qmp, res, tmp, me, card, strip_btn, sc)
    if sized:
        minute(dbg, qmp, res, me, strip_btn)
    dbg.click(*strip_btn(sized or me(), 3))
    gone = wait_for(lambda: me() is None, 5.0)
    res.check("the strip's remove button takes it off the desktop", gone, f"desklets={desklets(dbg)}")
    if gone and not before:
        lifetime(dbg, qmp, res)


def edges(dbg, qmp, res, tmp, me, strip_btn):
    """The card dragged by the strip's Move button against each edge of the
    screen and into a corner, then back. The desklet as it is left, or None."""
    s = dbg.state()["screen"]
    sw, sh, home = s["w"], s["h"], me()["card"]

    def done_px(name):
        """Done's face, where the strip is in the window, off its icon."""
        x, y = strip_btn(me(), 4)
        x -= BTN // 2 - 4
        return crop(qmp, tmp, name, (x, y, x + 1, y + 1)).getpixel((0, 0))

    dbg.settle()   # the strip is drawn: this colour is what the rest compare with
    accent = done_px("accent")
    spots = (("right", (sw - 1, 300), lambda c: c[0] + c[2] == sw),
             ("left", (0, 300), lambda c: c[0] == 0),
             ("bottom", (500, sh - 1), lambda c: c[1] + c[3] == sh),
             ("top", (500, 0), lambda c: c[1] == 0),
             ("bottom right corner", (sw - 1, sh - 1), lambda c: (c[0] + c[2], c[1] + c[3]) == (sw, sh)))
    for name, (tx, ty), there in spots:
        c0, (bx, by) = me()["card"], strip_btn(me(), 0)
        dbg.warp_cursor(qmp, bx, by)
        qmp.mouse_down()
        wait_for(lambda: dbg.state().get("dragging", -1) >= 0, 5.0)
        hx, hy = (bx + tx) // 2, (by + ty) // 2
        dbg.warp_cursor(qmp, hx, hy)
        at = wait_for(lambda: (lambda c: abs(c[0] - c0[0] - hx + bx) <= 1 and c)(me()["card"]), 5.0)
        hidden = done_px("held")
        res.check(f"dragged to the {name}, the card keeps its place under the pointer, its strip hidden",
                  bool(at) and hidden != accent, f"from {c0} by {(hx - bx, hy - by)}: {me()['card']}, Done {hidden} was {accent}")
        dbg.warp_cursor(qmp, tx, ty)
        res.check(f"...and reaches the {name}", bool(wait_for(lambda: there(me()["card"]), 5.0)), f"{me()} on {sw}x{sh}")
        end = me()["card"]
        qmp.mouse_up()
        seen = [me()["card"] for _ in range(12)]   # the strip coming back meanwhile
        back = wait_for(lambda: done_px("back") == accent, 5.0)
        res.check("...let go, it stays there and its strip comes back", bool(back) and all(c == end for c in seen),
                  f"reached {end}, then {seen}, Done {done_px('back')}")
        pts = [strip_btn(me(), b) for b in range(5)]
        regions = [(lambda q: (q.get("region"), q.get("overlay")))(dbg.probe(*p)) for p in pts]
        res.check("...with every button on the screen, clear of the taskbar",
                  all(BTN // 2 <= x <= sw - BTN // 2 and BTN // 2 <= y for x, y in pts) and
                  all(r == ("content", "none") for r in regions), f"{pts} over {regions}")
    c = me()["card"]
    dbg.warp_cursor(qmp, c[0] + 40, c[1] + 30)
    qmp.mouse_down()
    wait_for(lambda: dbg.state().get("dragging", -1) >= 0, 5.0)
    dbg.warp_cursor(qmp, home[0] + 40, home[1] + 30)
    wait_for(lambda: all(abs(a - b) <= 3 for a, b in zip(me()["card"], home)), 5.0)
    qmp.mouse_up()
    wait_for(lambda: dbg.state().get("dragging", -1) < 0 and done_px("home") == accent, 5.0)   # its strip is back
    ok = wait_for(lambda: all(abs(a - b) <= 3 for a, b in zip(me()["card"], home)) and me(), 5.0)
    res.check("dragged back by its card", bool(ok), f"from {c} to {home}: {me()}")
    return ok or None


def frames_in(dbg, me, ticks):
    """Frames the desklet presented while the tray clock ticked `ticks` times."""
    first, c0 = me()["present"], dbg.clock_ticks()
    if not wait_for(lambda: dbg.clock_ticks() >= c0 + ticks, 10.0 + ticks):
        return None
    return first, me()["present"]


def covered(dbg, res, me, np):
    """Notepad over a part of it, then over all of it, then off it again."""
    # ITS RIGHT EDGE AT THE CARD'S MIDDLE, by its title bar.
    w, d = np(), me()
    tx, ty = w["x"] + w["w"] // 2, w["y"] + 8
    dbg.drag(tx, ty, tx + d["x"] + d["w"] // 2 - (w["x"] + w["w"]), ty, steps=12)
    over = wait_for(lambda: (lambda n: d["x"] < n["x"] + n["w"] < d["x"] + d["w"] and n)(np()), 5.0)
    if not res.check("Notepad is dragged over half of it",
                     bool(over) and over["y"] < d["y"] + d["h"] and over["y"] + over["h"] > d["y"],
                     f"notepad={np()} desklet={d}"):
        return
    p0 = me()["present"]
    res.check("partly covered, the clock goes on drawing",
              bool(wait_for(lambda: me()["present"] != p0, 5.0)) and not me()["suspended"], f"desklet={me()}")

    def title_menu(label):
        w = np()
        dbg.rclick(w["x"] + w["w"] // 2, w["y"] + 8)
        row = wait_for(lambda: dbg.ctxmenu_row(label), 5.0)
        if row:
            dbg.click(*row)
        return bool(row)

    if not res.check("Notepad is maximized over it",
                     title_menu("Maximize") and bool(wait_for(lambda: np()["state"] == "maximized", 5.0)),
                     f"notepad={np()}"):
        return
    hidden = wait_for(lambda: me()["suspended"], 5.0)
    res.check("wholly covered, the desklet is told it is out of sight", bool(hidden), f"desklet={me()}")
    dbg.wait_clock_tick(3.0)   # a frame on its way as it was told
    got = frames_in(dbg, me, 4)
    res.check("...and draws nothing for four seconds", bool(got) and got[0] == got[1], f"first, last={got}")
    p0 = me()["present"]
    title_menu("Restore")
    res.check("uncovered, it draws again",
              bool(wait_for(lambda: not me()["suspended"] and me()["present"] != p0, 5.0)),
              f"present {p0} before, desklet={me()}")


def minute(dbg, qmp, res, me, strip_btn):
    """The seconds switched off, and the clock set just before a minute."""
    dbg.click(*strip_btn(me(), 2))
    secs = wait_for(lambda: dbg.window("Clock settings") and dialog_rect(dbg, "seconds"), 10.0)
    ok = dialog_rect(dbg, "ok")
    if not res.check("the settings open again", bool(secs and ok), f"seconds={secs} ok={ok}"):
        return
    dbg.click(secs[0] + secs[2] // 2, secs[1] + secs[3] // 2)
    dbg.click(ok[0] + ok[2] // 2, ok[1] + ok[3] // 2)
    wait_for(lambda: dbg.window("Clock settings") is None, 5.0)
    dbg.warp_cursor(qmp, *dbg_park(dbg))
    # PUT BACK AFTER: this runs on a person's own machine too (--host).
    ntp = re.search(r"\b(on|off)\b", dbg.tsh("config get system.ntp") or "")
    now = re.search(r"\d{4}-\d\d-\d\d \d\d:\d\d:\d\d", dbg.tsh('date "+%Y-%m-%d %H:%M:%S"') or "")
    t0 = time.monotonic()
    try:
        set_clock_checks(dbg, res, me)
    finally:
        if now:
            back = datetime.strptime(now.group(0), "%Y-%m-%d %H:%M:%S") + timedelta(seconds=time.monotonic() - t0)
            dbg.send(f'sh time -s "{back:%Y-%m-%d %H:%M:%S}"')
        if ntp:
            dbg.send(f"sh config set system.ntp {ntp.group(1)}")
        after = dbg.tsh('date "+%Y-%m-%d %H:%M"') or ""
        res.check("the clock and its NTP setting are put back",
                  bool(now and ntp) and f"{back:%Y-%m-%d %H:}" in after
                  and ntp.group(1) in (dbg.tsh("config get system.ntp") or "").split(),
                  f"was {now and now.group(0)}, now {after.strip()}, ntp {ntp and ntp.group(1)}")


def set_clock_checks(dbg, res, me):
    # A CHANGED SETTING IS A FRAME TOO (it may be the time zone): this one's,
    # and the dialog's before it, are over before the clock is set.
    dbg.send("sh config set system.ntp off")
    wait_for(lambda: (lambda f: f and f[0] == f[1])(frames_in(dbg, me, 2)), 15.0)
    p0 = me()["present"]
    dbg.send('sh time -s "2026-12-20 10:20:48"')
    res.check("a clock that is set is drawn within seconds, not at the next minute",
              bool(wait_for(lambda: me()["present"] != p0, 8.0)), f"desklet={me()} at {guest_time(dbg)}")
    p1 = me()["present"]
    turned = wait_for(lambda: me()["present"] != p1, 20.0)
    at = guest_time(dbg)
    res.check("with no seconds shown the next frame is the minute's turn",
              bool(turned) and at[:5] == "10:21" and int(at[6:8]) <= 3, f"present {p1} -> {me()['present']} at {at}")
    got = frames_in(dbg, me, 4)
    res.check("...and the only one", bool(got) and got[0] == got[1], f"first, last={got}")


def guest_time(dbg):
    m = re.search(r"\b\d\d:\d\d:\d\d\b", dbg.tsh("date +%H:%M:%S") or "")
    return m.group(0) if m else "00:00:00"


def dialog_rect(dbg, name):
    """The settings dialog's control `name`, on the screen, or None."""
    w = dbg.window("Clock settings")
    for line in reversed(dbg.logs(f"desklet-settings: layout {name} ", clear=False)):
        x, y, cw, ch = (int(v) for v in line.split(f"layout {name} ", 1)[1].split()[:4])
        return (w["content"]["x"] + x, w["content"]["y"] + y, cw, ch) if w else None
    return None


def is_white(p):
    return min(p) >= 245


def is_red(p):
    # BY HUE, NOT BY SHADE: a hand dead level or upright lies across two rows
    # of pixels, half red each, and reads pink on the dial and dark on a tick.
    return p[0] - max(p[1], p[2]) > 50


def share(im, pred):
    px_ = im.load()
    return sum(1 for y in range(im.height) for x in range(im.width) if pred(px_[x, y])) / float(im.width * im.height)


def red_at(im):
    px_ = im.load()
    return frozenset((x, y) for y in range(im.height) for x in range(im.width) if is_red(px_[x, y]))


def hand_second(im):
    """The second Station's red hand points at: its tip is the far red."""
    c = (im.width - 1) / 2.0
    reds = sorted(((x - c) ** 2 + (y - c) ** 2, x, y) for x, y in red_at(im))
    far = reds[-max(1, len(reds) // 5):]
    dx = sum(p[1] for p in far) / len(far) - c
    dy = sum(p[2] for p in far) / len(far) - c
    return round(math.degrees(math.atan2(dx, -dy)) / 6) % 60


def on_time(dbg, qmp, res, tmp, box):
    """The second SHOWN is the guest's own, each time it is looked at.

    THE RAW SCREEN AND NOTHING ASKED OF THE HOST: a settled screenshot or a
    `gui sync` wakes it, and a paint left for its next wake comes out then.
    """
    from PIL import Image
    x, y, side = box
    seen, last = [], None
    for i in range(8):
        # A SECOND NOT LOOKED AT YET: eight looks inside one prove nothing.
        wait_for(lambda: guest_time(dbg)[6:8] != last, 5.0)
        # SOME TIME IN THAT SECOND: the first look falls as it turns, its frame
        # not yet out. A frame left for the next tick never shows in its own.
        path = f"{tmp}/second{i}.png"
        before = int(guest_time(dbg)[6:8])
        while True:
            qmp.screenshot(path, stable=False, settle=0)
            after = int(guest_time(dbg)[6:8])
            shown = hand_second(Image.open(path).convert("RGB").crop((x, y, x + side, y + side)))
            if shown == before or after != before:
                break
        seen.append((before, shown, after))
        last = f"{after:02d}"
    # ONE MAY BE MISSED: a second all but over when it was first looked at.
    good = sum(1 for b, s, a in seen if s == b)
    res.check("the second hand shows the second it is", good >= 7 and len({b for b, _, _ in seen}) >= 7,
              f"(before, shown, after) {seen}")


def faces(dbg, qmp, res, tmp, me, card, strip_btn, sc):
    """The analog faces, through the settings dialog. The desklet as it is
    left (resized square), or None when a step could not be taken."""
    dbg.click(*strip_btn(me(), 2))
    face = wait_for(lambda: dialog_rect(dbg, "face"), 10.0)
    h24, secs, ok = (dialog_rect(dbg, n) for n in ("24h", "seconds", "ok"))
    res.check("the strip's gear opens the settings, with a Face row", bool(face and h24 and secs and ok),
              f"face={face} 24h={h24} seconds={secs} ok={ok}")
    if not (face and h24 and secs and ok):
        return None

    def rows(name):
        return [crop(qmp, tmp, f"{name}{i}", (r[0], r[1], r[0] + r[2], r[1] + r[3])) for i, r in enumerate((h24, secs))]

    before = rows("digital")
    dbg.click(face[0] + face[2] - px(14, sc), face[1] + face[3] // 2)   # the last segment
    dbg.settle()
    after = rows("station")
    res.check("a dial greys the 24-hour switch", changed_share(before[0], after[0]) > 0.1,
              f"{changed_share(before[0], after[0]):.0%} changed")
    res.check("...and leaves Show seconds as it was", changed_share(before[1], after[1]) == 0,
              f"{changed_share(before[1], after[1]):.0%} changed")
    dbg.click(ok[0] + ok[2] // 2, ok[1] + ok[3] // 2)
    wait_for(lambda: dbg.window("Clock settings") is None, 5.0)
    dbg.warp_cursor(qmp, *dbg_park(dbg))

    pad = px(14, sc)

    def dial(name, side):
        x, y = card(me())
        return crop(qmp, tmp, name, (x + pad, y + pad, x + pad + side, y + pad + side))

    side = px(128, sc) - 2 * pad                           # clock.desklet's Size=
    im = wait_for(lambda: (lambda i: share(i, is_white) > 0.4 and i)(dial("dial", side)), 10.0) or dial("dial", side)
    white = share(im, is_white)
    res.check("Station draws its white dial at the card's left", white > 0.4, f"{white:.0%} white")
    res.check("...round: the square's corners are not white",
              not any(is_white(im.getpixel(c)) for c in ((1, 1), (side - 2, 1), (1, side - 2), (side - 2, side - 2))))
    x, y = card(me())
    text = crop(qmp, tmp, "date", (x + pad + side + px(8, sc), y + pad, x + CLOCK_W - pad, y + pad + side))
    res.check("...and the date beside it", share(text, lambda p: min(p) > 200) > 0.01,
              f"{share(text, lambda p: min(p) > 200):.1%} bright")
    first = red_at(im)
    moved = wait_for(lambda: (lambda n: n and n != first)(red_at(dial("dial2", side))), 10.0)
    res.check("the red second hand is drawn and moves", bool(first) and bool(moved), f"{len(first)} red pixels")

    on_time(dbg, qmp, res, tmp, (x + pad, y + pad, side))

    # THE DIAL FOLLOWS THE CARD: 320x128 dragged to 180x180.
    want = px(180, sc)
    rx, ry = strip_btn(me(), 1)
    dbg.warp_cursor(qmp, rx, ry)
    qmp.drag(rx, ry, rx + want - CLOCK_W, ry + want - px(128, sc))
    sq = wait_for(lambda: abs(me()["w"] - 2 * MARGIN - STRIP - want) <= 3 and me(), 5.0)
    res.check("the strip's resize makes the card square", bool(sq), f"desklet={me()}")
    if not sq:
        return None
    dbg.warp_cursor(qmp, *dbg_park(dbg))
    big = want - 2 * pad
    im = wait_for(lambda: (lambda i: share(i, is_white) > 0.4 and i)(dial("square", big)), 10.0) or dial("square", big)
    res.check("...and the dial fills it", share(im, is_white) > 0.4, f"{share(im, is_white):.0%} white")
    return me()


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
