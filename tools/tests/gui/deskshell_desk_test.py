#!/usr/bin/env python3
"""tools/tests/gui/deskshell_desk_test.py -- the desktop shell's surface for the desktop's icons.

The icons are /bin/wm/system/deskshell's (docs/design/deskshell-design.md,
"The desktop's icons (stage 5)"): a see-through surface the size of the work
area, blended by toywm over the wallpaper and under every window, with the
pointer, the keys and file drags routed to it. What is done with an icon is
desktop_menu_test.py's and desktop_drop_test.py's; alphawin_uitest.c has the
toolkit's half (the alpha, the partial frames), on the host.

  * "Show desktop icons" OFF: the wallpaper alone. That picture is what the
    rest is compared with: on again, the icons are ink on it and everything
    between them is the same pixel for pixel;
  * the tiles with ink are few, and a hover paints an icon, not the screen;
  * a press selects and RAISES AND FOCUSES NOTHING; a right press opens the
    shell's menu and none of toywm's, and a middle one is the shell's too;
  * A FOLDER OPENED FROM IT WHILE ANOTHER WINDOW HAS THE FOCUS takes the focus,
    as what toywm starts does;
  * the selection is laid over the wallpaper once: how white it is, is measured;
  * a window over an icon takes the pointer, its title bar too, and the icon
    under it goes out;
  * the keys are the desktop's only while no window has the focus;
  * an icon carried and let go stands elsewhere, with no second picture of it
    while it is over the desktop; carried over a window it is that window's, and
    nothing of the desktop behind it; Esc ends it whoever has the focus; a file
    from the File Manager is dropped on it;
  * the work area changed, the surface is its size again;
  * the shell is IDLE between its ticks while files keep changing: every
    `gui sync` asked of it is answered (its drives list, read again each time,
    once left it with work pending for ever);
  * the shell KILLED, the icons go, and the next shell has them up, each where
    it was put.

All of it under `gui damage verify on`: a tile blended twice, or one missed, is
a frame that differs from a whole repaint.

Positive controls, each run once when this was written (2026-12-23):
  * the ink not measured after a present reddens the carried icon's pixels alone
    -- once the pointer was off it, whose sprite had passed for the icon;
  * the icons blended again over the frame's box, as toywm's own are drawn,
    reddens the selection's strength alone: the damage check draws both of its
    frames wrong the same way;
  * the keys told whatever has the focus reddens the two about the focus;
  * the surface asked without wm_point_on_desktop() reddens the title bar's;
  * a drag taken for the background's reddens the drop from the File Manager and
    the word over the desktop itself;
  * the desktop's surface told where the pointer is while a window covers it
    reddens the two about an icon carried over one;
  * Esc left to the window with the focus reddens the one about it.

    python3 tools/tests/gui/deskshell_desk_test.py [--instance N] [--in-gui]
"""

RUNNER = {"covers": "the desktop shell's surface for the desktop's icons: its place, its ink over the wallpaper, the pointer, the keys, a drag out of it and into it, the shell killed under it"}

import argparse
import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import port_guard  # noqa: E402
import filemanager_test as fm  # noqa: E402
from deskshell_test import focused, ready, shell  # noqa: E402
from gui_debug import DebugConsole, enter_gui  # noqa: E402
from harness import Results, poll  # noqa: E402
from qmp_test import QMPSession  # noqa: E402

DESKTOP = "/home/user/Desktop"
SRC = "/home/user/desksrc"
CLIENT = "/tests/tbclient"
WRITER, WRITTEN = "/home/user/desk_writer.sh", "/home/user/desk_written"
TITLE = "Alpha"
NONE = {"up": False, "icons": [], "size": [0, 0], "last": {"ev": ""}, "presses": -1, "others": 0, "keys": -1, "drops": -1,
        "selected": -2, "hovered": -2, "frames": 0, "partial": 0, "painted": 0, "focused": False, "drop": "",
        "dragging": False}
KEY_DOWN = "0xF781"   # api/keyboard.h's KEY_ARROW_DOWN


def desk(dbg):
    """toywm's half: `gui shell`'s "desk"."""
    return shell(dbg)["desk"]


def report(dbg):
    """The shell's half (`diag start desk`, and its icons); NONE while there is no shell to ask."""
    try:
        r = dbg.json("diag start desk")
    except ValueError:
        return NONE
    r["icons"] = dbg.desktop()["icons"]
    return r


def icon(dbg, name):
    return next((i for i in report(dbg)["icons"] if i["name"] == name), None)


def mid(i):
    return i["x"] + i["w"] // 2, i["y"] + i["w"] // 2


def dnd(dbg):
    try:
        return dbg.json("gui dnd --json") or {}
    except ValueError:
        return {}


def shown(dbg):
    return desk(dbg)["shown"] and report(dbg)["up"] and len(report(dbg)["icons"]) > 0


def picture(qmp, tmp, name):
    from PIL import Image
    path = os.path.join(tmp, name + ".png")
    qmp.screenshot(path)
    return Image.open(path).convert("RGB")


def differing(a, b, box):
    """Pixels of `box` (x, y, w, h) that are not the same in both."""
    x, y, w, h = box
    pa, pb = a.crop((x, y, x + w, y + h)).tobytes(), b.crop((x, y, x + w, y + h)).tobytes()
    return sum(pa[i:i + 3] != pb[i:i + 3] for i in range(0, len(pa), 3))


def outside(a, b, area, boxes, grace):
    """Pixels of `area` that differ and are in none of `boxes`, each grown by `grace`."""
    from PIL import ImageDraw
    a, b = a.copy(), b.copy()
    for im in (a, b):
        d = ImageDraw.Draw(im)
        for i in boxes:
            d.rectangle((i["x"] - grace, i["y"] - grace, i["x"] + i["w"] + grace, i["y"] + i["h"] + grace), fill=0)
    return differing(a, b, area)


def lit_strength(ground, img, i, px):
    """How much white the selection laid on the wallpaper beside icon `i`'s
    picture, 0..1: the median over a strip the picture does not reach. It is
    laid once, at UUI's 56 of 255; blended twice it is 0.39."""
    got = []
    for y in range(i["y"] + 6, i["y"] + px - 6):
        for x in range(i["x"] - 14, i["x"] - 6):
            g, p = ground.getpixel((x, y)), img.getpixel((x, y))
            if g[1] < 200:
                got.append((p[1] - g[1]) / (255 - g[1]))
    got.sort()
    return got[len(got) // 2] if got else -1.0


def bare_spot(dbg):
    """A point of the desktop with no icon near it and no window on it."""
    x, y, w, h = desk(dbg)["area"]
    icons = report(dbg)["icons"]
    wins = [v for v in dbg.windows() if v.get("state") != "minimized"]
    for py in range(y + h - 60, y + 60, -40):
        for px in range(x + w - 80, x + 80, -40):
            if any(i["x"] - 60 <= px <= i["x"] + i["w"] + 60 and i["y"] - 30 <= py <= i["y"] + i["h"] + 30 for i in icons):
                continue
            if any(v["x"] - 8 <= px <= v["x"] + v["w"] + 8 and v["y"] - 8 <= py <= v["y"] + v["h"] + 8 for v in wins):
                continue
            return px, py
    return x + w // 2, y + h // 2


def ink(dbg, qmp, res, tmp):
    """The picture of the bare wallpaper, or None when there is no surface to go on with.

    The icons are off for it by their own setting: a surface with no ink."""
    dbg.send("gui warp 2 2")
    dbg.send("sh config set desktop.show_icons off")
    bare = poll(lambda: desk(dbg)["shown"] and desk(dbg)["tiles"][0] == 0, 10.0)
    dbg.settle()
    res.check("with the icons off the surface has no ink", bool(bare), str(desk(dbg)))
    ground = picture(qmp, tmp, "ground")
    dbg.send("sh config set desktop.show_icons on")
    up = poll(lambda: shown(dbg), 15.0)
    dbg.settle()
    d, r = desk(dbg), report(dbg)
    if not res.check("the shell's surface is up, the work area's size and place",
                     bool(up) and d["rect"] == d["area"] and r["size"] == d["area"][2:] and r["at"] == d["area"][:2],
                     f"{d} {r}"):
        return None
    over = picture(qmp, tmp, "icons")
    drawn = [differing(ground, over, (i["x"], i["y"], i["w"], i["h"])) for i in r["icons"]]
    res.check("every icon is drawn over the wallpaper", min(drawn) > 200, f"pixels {drawn}")
    # A caption is wider than its icon's picture, which is what a box is.
    stray = outside(ground, over, d["area"], r["icons"], 60)
    res.check("...and between them the wallpaper is untouched", stray == 0, f"{stray} pixels differ")
    n, of = d["tiles"]
    res.check("the tiles it blends are the icons' alone", 0 < n < of // 3 and
              n >= len(r["icons"]), f"{n} of {of}, {len(r['icons'])} icons")
    return ground


def pointer(dbg, qmp, res, tmp, ground, pids):
    a = icon(dbg, "desk_a.txt")
    x, y = mid(a)
    dbg.warp_cursor(qmp, x, y)
    lit = poll(lambda: report(dbg)["hovered"] == a["row"], 5.0)
    r, area = report(dbg), desk(dbg)["area"]
    res.check("the pointer on an icon lights it, painting an icon and not the screen",
              bool(lit) and 0 < r["painted"] < area[2] * area[3] // 20, f"painted {r['painted']} of {area}")
    out = dbg.send(f"gui spawn {CLIENT} {TITLE}") or ""
    pid = int(out.split("as pid ")[1].split()[0]) if "as pid " in out else 0
    pids.append(pid)
    w = dbg.wait_window(TITLE, 15.0, pid=pid)
    if not res.check("a window opens and has the focus", bool(w) and bool(poll(lambda: focused(dbg) == TITLE, 5.0)), str(w)):
        return
    w = dbg.window(TITLE)
    # Clear of the icon first, then over it.
    dbg.drag(w["x"] + w["w"] // 2, w["y"] + 10, area[0] + area[2] - w["w"] // 2 - 20, area[1] + 60)
    dbg.settle()
    w, p0 = dbg.window(TITLE), report(dbg)["presses"]
    dbg.click(x, y)
    r = report(dbg)
    res.check("a click on an icon selects it, the shell's press",
              r["selected"] == a["row"] and r["presses"] == p0 + 1, str({k: r[k] for k in ("selected", "presses")}))
    res.check("...and the window keeps the focus", focused(dbg) == TITLE and not r["focused"], str(focused(dbg)))
    bx, by = bare_spot(dbg)
    dbg.warp_cursor(qmp, bx, by)
    a = icon(dbg, "desk_a.txt")
    s = lit_strength(ground, picture(qmp, tmp, "selected"), a, a["w"])
    res.check("the selection is laid over the wallpaper once: 0.22 of white", 0.18 < s < 0.26, f"{s:.2f}")
    dbg.rclick(bx, by)
    opened = bool(poll(lambda: report(dbg)["menu"], 5.0))
    res.check("a right press opens the shell's menu, and none of toywm's",
              opened and report(dbg)["others"] == 2 and not (dbg.json("gui ctxmenu --json") or {}).get("open"),
              f"{report(dbg)['others']} {report(dbg)['menu']}")
    dbg.key("0x1b")
    res.check("...which Esc closes, though a window has the focus",
              bool(poll(lambda: not report(dbg)["menu"], 5.0)) and focused(dbg) == TITLE, f"{focused(dbg)}")
    dbg.warp_cursor(qmp, bx, by)
    qmp.click("middle")
    res.check("...a middle one too", bool(poll(lambda: report(dbg)["others"] == 6, 5.0)),
              str(report(dbg)["others"]))
    # --- a window over the icon
    dbg.drag(w["x"] + w["w"] // 2, w["y"] + 10, x, y - 20 if y - 20 > area[1] + 12 else area[1] + 12)
    dbg.settle()
    w, p0 = dbg.window(TITLE), report(dbg)["presses"]
    over = w["x"] < x < w["x"] + w["w"] and w["y"] < y < w["y"] + w["h"]
    dbg.click(x, y)
    r = report(dbg)
    res.check("a window over the icon takes the press, and the icon is not lit",
              over and r["presses"] == p0 and r["hovered"] == -1, f"window {w}, at {x},{y}: {r['presses'] - p0} {r['hovered']}")


    # --- ...and its title bar, which is toywm's and no window's content
    dbg.drag(w["x"] + w["w"] - 150, w["y"] + 10, x + 60, y)
    dbg.settle()
    w = dbg.window(TITLE)
    dbg.warp_cursor(qmp, x + 4, y)
    dbg.settle()
    r = report(dbg)
    res.check("...nor under its title bar", w["y"] < y < w["content"]["y"] and w["x"] < x < w["x"] + w["w"] and
              r["hovered"] == -1, f"window {w['x']},{w['y']} content {w['content']}, at {x},{y}: {r['hovered']}")


def opened_from_it(dbg, res):
    """A folder double-clicked while a window has the focus: its window takes it."""
    dbg.focus_window(TITLE)
    was, (x, y) = focused(dbg), mid(icon(dbg, "desk_box"))
    dbg.click(x, y, settle=False)
    dbg.click(x, y)
    up = poll(lambda: (focused(dbg) or "").endswith(fm.TITLE), 20.0)
    res.check("a folder opened from the desktop takes the focus from the window that had it",
              was == TITLE and bool(up), f"{was} -> {focused(dbg)}, {[w['title'] for w in dbg.windows()]}")
    if up:
        t = focused(dbg)
        dbg.close_window(t)
        dbg.wait_gone(t)


def keys(dbg, res, pids):
    k0, s0 = report(dbg)["keys"], report(dbg)["selected"]
    dbg.focus_window(TITLE)
    dbg.key(KEY_DOWN)
    r = report(dbg)
    res.check("with a window focused the desktop hears no key", r["keys"] == k0 and r["selected"] == s0 and
              not desk(dbg)["keys"], f"{k0} -> {r['keys']}")
    dbg.send(f"gui kill {pids[0]}")
    dbg.wait_gone(TITLE)
    told = poll(lambda: report(dbg)["focused"] and desk(dbg)["keys"], 5.0)
    dbg.key(KEY_DOWN)
    r = poll(lambda: report(dbg)["keys"] == k0 + 1 and report(dbg), 5.0) or report(dbg)
    res.check("with none, the keys are its own: an arrow goes to another icon",
              bool(told) and r["keys"] == k0 + 1 and r["selected"] not in (-1, s0), f"keys {k0} -> {r['keys']}, {s0} -> {r['selected']}")


def carry(dbg, qmp, res, tmp, ground):
    a = icon(dbg, "desk_a.txt")
    x, y = mid(a)
    tx, ty = bare_spot(dbg)
    dbg.warp_cursor(qmp, x, y)
    qmp.mouse_down()
    f0 = report(dbg)
    try:
        for k in range(1, 9):
            dbg.warp_cursor(qmp, x + (tx - x) * k // 8, y + (ty - y) * k // 8)
        held, d = report(dbg), dnd(dbg)
    finally:
        qmp.mouse_up()
    dbg.settle()
    res.check("an icon carried is a drag of the desktop's, one file", held["dragging"] and d.get("active") and
              d.get("count") == 1, f"{d}")
    res.check("...with no word on it over the desktop itself, where it is only moved", d.get("chip") == "", str(d))
    n, p = held["frames"] - f0["frames"], held["partial"] - f0["partial"]
    res.check("...painted in parts, but for the frame it began", n > 3 and p >= n - 2, f"{p} of {n} frames")
    b = icon(dbg, "desk_a.txt")
    res.check("let go, it stands there", bool(b) and abs(mid(b)[0] - tx) < 100 and abs(mid(b)[1] - ty) < 100 and
              report(dbg)["drops"] == f0["drops"] and not dnd(dbg).get("active"), f"{mid(a)} -> {b and mid(b)}, let go at {tx},{ty}")
    if b:
        # Off it: the sprite alone is 300 pixels that differ.
        dbg.warp_cursor(qmp, 2, 2)
        img = picture(qmp, tmp, "moved")
        here, there = (differing(ground, img, (i["x"], i["y"], i["w"], i["h"])) for i in (b, a))
        res.check("...drawn there, and the wallpaper where it was", here > 1000 and there == 0, f"{here} and {there} pixels")


def carried_off(dbg, qmp, res):
    """An icon carried over a window: the window's, never also the desktop's under it."""
    out = dbg.send(f"gui spawn {CLIENT} {TITLE}") or ""
    pid = int(out.split("as pid ")[1].split()[0]) if "as pid " in out else 0
    try:
        dbg.wait_window(TITLE, 15.0, pid=pid)
        poll(lambda: focused(dbg) == TITLE, 5.0)
        dbg.settle()
        w = dbg.window(TITLE)["content"]
        # tbclient has no widgets and answers no drag, so the image says nothing.
        # The folder, behind the window: where a drop on the desktop would land.
        box, a = icon(dbg, "desk_box"), icon(dbg, "desk_a.txt")
        bx, by = mid(box)
        dbg.drag(w["x"] + 100, w["y"] - 14, bx + 60, by - 40 if by > 60 else 12)
        dbg.settle()
        w = dbg.window(TITLE)["content"]
        over = w["x"] < bx < w["x"] + w["w"] and w["y"] < by < w["y"] + w["h"]
        x, y = mid(a)
        n0 = report(dbg)["drops"]
        dbg.warp_cursor(qmp, x, y)
        qmp.mouse_down()
        try:
            for k in range(1, 7):
                dbg.warp_cursor(qmp, x + (bx - x) * k // 6, y + (by - y) * k // 6)
            dbg.settle()
            d, held = dnd(dbg), report(dbg)
        finally:
            qmp.mouse_up()
        dbg.settle()
        res.check("an icon carried over a window is the window's to answer, not the folder's behind it",
                  over and held["dragging"] and not held["accepted"] and d.get("active") and d.get("chip") == "",
                  f"window {w}, folder at {bx},{by}: {d}, accepted {held['accepted']}")
        res.check("...and let go there, nothing is dropped and it has its place still",
                  report(dbg)["drops"] == n0 and mid(icon(dbg, "desk_a.txt")) == (x, y),
                  f"drops {n0} -> {report(dbg)['drops']}, {(x, y)} -> {mid(icon(dbg, 'desk_a.txt'))}")
        # --- Esc, with the window focused
        tx, ty = bare_spot(dbg)
        tx -= 200
        dbg.warp_cursor(qmp, x, y)
        qmp.mouse_down()
        try:
            for k in range(1, 7):
                dbg.warp_cursor(qmp, x + (tx - x) * k // 6, y + (ty - y) * k // 6)
            on = report(dbg)["dragging"]
            dbg.key("27")
            off = poll(lambda: not report(dbg)["dragging"] and not dnd(dbg).get("active"), 5.0)
        finally:
            qmp.mouse_up()
        dbg.settle()
        res.check("Esc ends a drag though a window has the focus, and the icon stays",
                  focused(dbg) == TITLE and on and bool(off) and mid(icon(dbg, "desk_a.txt")) == (x, y),
                  f"focused {focused(dbg)}, on {on}, off {off}, {mid(icon(dbg, 'desk_a.txt'))}")
    finally:
        dbg.send(f"gui kill {pid}")
        dbg.wait_gone(TITLE)


def dropped_on(dbg, qmp, res):
    dbg.send(f"sh mkdir {SRC}")
    dbg.write_lines(f"{SRC}/s.txt", ["drag me"])
    dbg.write_lines(fm.FILES_CONF, ["panes=1", "tree=0", "left_view=details", "details_pane=0"])
    win = dbg.spawn(f"{fm.SPAWN_PATH} {SRC}", fm.TITLE)
    if not res.check("the File Manager opens (the precondition)", win is not None, "no window"):
        return
    dbg.send("gui resize 520 340")
    dbg.settle()
    win = dbg.window(fm.TITLE)
    lay = fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == SRC and l.rows.get(0) == 1)
    if not res.check("...on one file", bool(lay) and lay.rowh is not None and 0 in lay.rowy, str(lay and lay.rows)):
        return
    px = lay.ox + lay.pane[0][0] + 40
    py = lay.oy + lay.rowy[0] + lay.rowh // 2
    tx, ty = bare_spot(dbg)
    n0 = report(dbg)["drops"]
    dbg.warp_cursor(qmp, px, py)
    qmp.mouse_down()
    try:
        for k in range(1, 7):
            dbg.warp_cursor(qmp, px + (tx - px) * k // 6, py + (ty - py) * k // 6)
        d = poll(lambda: dnd(dbg).get("chip", "").startswith("Move to") and dnd(dbg), 5.0) or dnd(dbg)
    finally:
        qmp.mouse_up()
    r = poll(lambda: report(dbg)["drops"] == n0 + 1 and report(dbg), 5.0) or report(dbg)
    res.check("a file from the File Manager is dropped on it, the desktop saying so first",
              d.get("chip") == "Move to Desktop" and r["drops"] == n0 + 1 and r["drop"] == f"1 to {DESKTOP}",
              f"{d}, {r['drop']!r} {n0} -> {r['drops']}")
    dbg.close_window(fm.TITLE)


def idle(dbg, res):
    dbg.write_lines(WRITER, [f"while [ -e {WRITER} ]", f"do date > {WRITTEN}", "sleep 0.2", "done"])
    dbg.send("gui warp {} {}".format(*bare_spot(dbg)))
    dbg.send(f"gui spawn /bin/dash {WRITER}")
    first = dbg.send(f"sh cat {WRITTEN}")
    res.check("a program writes a file over and over", bool(poll(lambda: dbg.send(f"sh cat {WRITTEN}") != first, 10.0)))
    answered = [dbg.sync() for _ in range(8)]
    dbg.send(f"sh rm {WRITER}")                      # which ends the writer
    res.check("...and the shell still goes idle: every sync asked of it is answered", all(answered), str(answered))


def life(dbg, res):
    a0 = desk(dbg)["area"]
    dbg.send("sh config set desktop.taskbar.position left")
    fits = poll(lambda: desk(dbg)["area"] != a0 and shown(dbg) and desk(dbg)["rect"] == desk(dbg)["area"], 10.0)
    res.check("the taskbar on the left, the surface is the new work area", bool(fits), f"{a0} -> {desk(dbg)}")
    dbg.send("sh config unset desktop.taskbar.position")
    poll(lambda: desk(dbg)["area"] == a0 and shown(dbg), 10.0)
    pid = shell(dbg)["host"]
    dbg.settle()
    at = {i["name"]: (i["x"], i["y"]) for i in report(dbg)["icons"]}
    dbg.send(f"gui kill {pid}")
    s = ready(dbg, not_pid=pid)
    again = poll(lambda: shown(dbg) and {i["name"]: (i["x"], i["y"]) for i in report(dbg)["icons"]} == at, 15.0)
    res.check("the shell killed, the next one has the icons up, each where it was", bool(s) and bool(again),
              f"{at} -> {[(i['name'], i['x'], i['y']) for i in report(dbg)['icons']]}")


def run(dbg, qmp, res, tmp):
    pids = []
    try:
        dbg.write_lines(f"{DESKTOP}/desk_a.txt", ["a"])
        dbg.send(f"sh mkdir {DESKTOP}/desk_box")
        if not res.check("the desktop shell is up", bool(ready(dbg)), str(shell(dbg))):
            return
        dbg.damage_bugs()
        dbg.damage_verify(True)
        ground = ink(dbg, qmp, res, tmp)
        if ground:
            pointer(dbg, qmp, res, tmp, ground, pids)
            opened_from_it(dbg, res)
            keys(dbg, res, pids)
            carry(dbg, qmp, res, tmp, ground)
            carried_off(dbg, qmp, res)
            dropped_on(dbg, qmp, res)
            idle(dbg, res)
            life(dbg, res)
        dbg.settle()
        bugs = dbg.damage_bugs()
        res.check("and no frame of it differed from a whole repaint", not bugs, str(bugs[:3]))
    finally:
        qmp.mouse_up()
        dbg.damage_verify(False)
        dbg.send("sh config unset desktop.show_icons")
        dbg.send("sh config unset desktop.taskbar.position")
        for pid in pids:
            dbg.send(f"gui kill {pid}")
        for p in (f"{DESKTOP}/desk_a.txt", f"{DESKTOP}/desk_box", SRC, WRITER, WRITTEN):
            dbg.send(f"sh rm -r {p}")
        dbg.send("gui warp 2 2")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true", help="the VM already shows the desktop")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "deskshell_desk_test")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    res = Results()
    print("deskshell_desk_test: checks")
    try:
        with tempfile.TemporaryDirectory() as tmp:
            run(dbg, qmp, res, tmp)
    finally:
        dbg.close()
        qmp.close()
    return res.finish("deskshell_desk_test")


if __name__ == "__main__":
    sys.exit(main())
