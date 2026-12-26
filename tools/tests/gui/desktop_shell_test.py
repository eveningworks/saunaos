#!/usr/bin/env python3
"""tools/tests/gui/desktop_shell_test.py -- the desktop's icons when the shell drawing them dies or hangs under a gesture.

The icons are /bin/wm/system/deskshell's and a drag between windows is toywm's
(docs/design/deskshell-design.md, "The desktop's icons (stage 5)"), so a gesture
lies across two processes. deskshell_desk_test.py has the surface and what each
asks of the other; this is a gesture with one of the two gone:

  * the shell KILLED with an icon carried: the drag is over in toywm, with the
    button still down, and letting go on a folder of the NEXT shell's desktop
    puts nothing in it;
  * KILLED with an icon carried over the File Manager: nothing is dropped there;
  * the control for both: the same drag with nobody killed moves the file;
  * KILLED with a name half typed: the file keeps its name, the next shell has
    no field open, and a rename there works;
  * KILLED under a selection band: the next shell selects nothing and holds
    nothing;
  * STOPPED: the icons stand, a press on one does not hold the desktop (a window
    elsewhere takes the click and the focus), and let go on, the shell answers
    the press it was sent.

All of it under `gui damage verify on`: a carried icon left on the screen by a
dead shell is a frame that differs from a whole repaint.

Positive control, run once when this was written (2026-12-23): a drag not ended
with its source reddens the four of a kill with an icon carried and the one over
the File Manager.

    python3 tools/tests/gui/desktop_shell_test.py [--instance N] [--in-gui]
"""

RUNNER = {"covers": "the desktop's icons with the shell killed under a drag, a rename and a selection band, or stopped under a press"}

import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import port_guard  # noqa: E402
import filemanager_test as fm  # noqa: E402
from deskshell_desk_test import CLIENT, DESKTOP, bare_spot, desk, dnd, icon, mid, report, shown  # noqa: E402
from deskshell_test import close, focused, ready, shell  # noqa: E402
from gui_debug import DebugConsole, enter_gui  # noqa: E402
from harness import Results, poll  # noqa: E402
from qmp_test import QMPSession  # noqa: E402

FILE, BOX, NAME = "dying.txt", "dying_box", "named.txt"
ELSEWHERE = "/home/user/dyingdst"
TITLE = "Alpha"
KEY_F2, KEY_ENTER = "0xf789", "0x0a"
PARK = (2, 2)


def ls(dbg, path):
    return (dbg.send(f"sh ls {path}") or "").split()


def there(dbg):
    """The shell's icons up, the test's own among them."""
    return shown(dbg) and icon(dbg, FILE) and icon(dbg, BOX) and icon(dbg, NAME)


def next_shell(dbg, pid):
    """The shell after `pid`, its icons up. ASKED FOR when it was the third quick
    death, after which toywm waits to be asked (wm_helper.c)."""
    s = ready(dbg, not_pid=pid, timeout=6.0)
    if not s:
        dbg.send("gui shell open")
        s = ready(dbg, not_pid=pid)
        close(dbg)
    return s if s and poll(lambda: there(dbg), 15.0) else None


def carry(dbg, qmp, a, b):
    """The button down on `a` and the pointer brought to `b`, left held."""
    dbg.warp_cursor(qmp, *a)
    qmp.mouse_down()
    for k in range(1, 9):
        dbg.warp_cursor(qmp, a[0] + (b[0] - a[0]) * k // 8, a[1] + (b[1] - a[1]) * k // 8)
    return poll(lambda: report(dbg)["dragging"] and dnd(dbg).get("active"), 5.0)


def killed_dragging(dbg, qmp, res):
    a, box = mid(icon(dbg, FILE)), mid(icon(dbg, BOX))
    pid = shell(dbg)["host"]
    carried = carry(dbg, qmp, a, bare_spot(dbg))
    dbg.send(f"gui kill {pid}")
    over = poll(lambda: shell(dbg)["host"] != pid and not dnd(dbg).get("active"), 5.0)
    s = next_shell(dbg, pid)
    dbg.warp_cursor(qmp, *box)
    dbg.settle()
    r, d = report(dbg), dnd(dbg)
    qmp.mouse_up()
    dbg.settle()
    res.check("killed with an icon carried, the drag is over though the button is down",
              bool(carried) and bool(over), f"carried {carried}, then {d}")
    res.check("...and the next shell knows of none", bool(s) and not r["dragging"] and not d.get("active"),
              f"shell {s and s['host']}, dragging {r['dragging']}, {d}")
    r = report(dbg)
    res.check("...let go on a folder of its desktop, nothing goes into it",
              r["drops"] == 0 and FILE in ls(dbg, DESKTOP) and not ls(dbg, f"{DESKTOP}/{BOX}"),
              f"drops {r['drops']} {r['drop']!r}, {BOX}: {ls(dbg, f'{DESKTOP}/{BOX}')}")
    i = icon(dbg, FILE)
    res.check("...and the icon stands where it did before the drag", bool(i) and mid(i) == a, f"{a} -> {i and mid(i)}")
    if not i:   # it went into the folder: the rest needs it back
        dbg.send(f"sh mv {DESKTOP}/{BOX}/{FILE} {DESKTOP}/{FILE}")
        poll(lambda: there(dbg), 15.0)


def file_manager(dbg):
    """The File Manager on an empty folder, clear of the test's icons: a point of its list, or None."""
    dbg.send(f"sh mkdir {ELSEWHERE}")
    dbg.write_lines(fm.FILES_CONF, ["panes=1", "tree=0", "left_view=details", "details_pane=0"])
    if not dbg.spawn(f"{fm.SPAWN_PATH} {ELSEWHERE}", fm.TITLE):
        return None
    dbg.send("gui resize 520 340")
    dbg.settle()
    w, (x, y, aw, _) = dbg.window(fm.TITLE), desk(dbg)["area"]
    gx = w["w"] - 150   # the bar between its tab and its buttons
    dbg.drag(w["x"] + gx, w["y"] + 10, x + aw - w["w"] + gx - 20, y + 60)
    dbg.settle()
    w = dbg.window(fm.TITLE)
    lay = fm.wait_layout(dbg, w, lambda l: l.dir.get(0) == ELSEWHERE)
    if not lay or any(w["x"] < mid(i)[0] < w["x"] + w["w"] and w["y"] < mid(i)[1] < w["y"] + w["h"]
                      for i in (icon(dbg, FILE), icon(dbg, BOX))):
        return None
    px, py, pw, ph = lay.pane[0]
    return lay.ox + px + pw // 2, lay.oy + py + ph // 2


def killed_over_a_window(dbg, qmp, res):
    at = file_manager(dbg)
    if not res.check("the File Manager stands clear of the icons (the precondition)", bool(at), str(dbg.windows())):
        return
    for kill in (True, False):
        pid = shell(dbg)["host"]
        carry(dbg, qmp, mid(icon(dbg, FILE)), at)
        said = poll(lambda: dnd(dbg).get("chip", "").startswith("Move to") and dnd(dbg)["chip"], 5.0)
        if kill:
            dbg.send(f"gui kill {pid}")
            poll(lambda: shell(dbg)["host"] != pid, 5.0)
        qmp.mouse_up()
        dbg.settle()
        if kill:
            s = next_shell(dbg, pid)
            res.check("killed with an icon carried over the File Manager, letting go drops nothing there",
                      bool(said) and bool(s) and FILE in ls(dbg, DESKTOP) and not ls(dbg, ELSEWHERE),
                      f"said {said!r}, {ELSEWHERE}: {ls(dbg, ELSEWHERE)}")
        else:
            res.check("...where the same drag with nobody killed moves the file (the control)",
                      bool(poll(lambda: FILE in ls(dbg, ELSEWHERE) and FILE not in ls(dbg, DESKTOP), 10.0)),
                      f"said {said!r}, {ELSEWHERE}: {ls(dbg, ELSEWHERE)}")
    dbg.close_window(fm.TITLE)


def rename_to(dbg, name, text):
    """F2 on the icon `name`, and `text` typed; what the report says of the field."""
    dbg.click(*mid(icon(dbg, name)))
    dbg.key(KEY_F2)
    on = poll(lambda: (icon(dbg, name) or {}).get("renaming"), 5.0)
    for c in text:
        dbg.key(c)
    return on


def killed_renaming(dbg, res):
    pid = shell(dbg)["host"]
    on = rename_to(dbg, NAME, "lost")
    dbg.send(f"gui kill {pid}")
    s = next_shell(dbg, pid)
    field = [i["name"] for i in report(dbg)["icons"] if i["renaming"]]
    dbg.key(KEY_ENTER)
    dbg.settle()
    res.check("killed with a name half typed, the file keeps its own",
              bool(on) and bool(s) and NAME in ls(dbg, DESKTOP) and not [n for n in ls(dbg, DESKTOP) if "lost" in n],
              f"field {on}, {ls(dbg, DESKTOP)}")
    res.check("...and the next shell has no field open", not field, str(field))
    rename_to(dbg, NAME, "kept")
    dbg.key(KEY_ENTER)
    got = poll(lambda: [n for n in ls(dbg, DESKTOP) if "kept" in n and icon(dbg, n)], 10.0)
    res.check("...where a rename works", bool(got) and NAME not in ls(dbg, DESKTOP), f"{ls(dbg, DESKTOP)}")
    for n in got or []:
        dbg.send(f"sh mv {DESKTOP}/{n} {DESKTOP}/{NAME}")
    poll(lambda: icon(dbg, NAME), 10.0)


def killed_banding(dbg, qmp, res):
    pid = shell(dbg)["host"]
    icons = [mid(i) for i in report(dbg)["icons"]]
    x, y = bare_spot(dbg)
    far = min(p[0] for p in icons) - 20, min(p[1] for p in icons) - 20
    dbg.warp_cursor(qmp, x, y)
    qmp.mouse_down()
    for k in range(1, 7):
        dbg.warp_cursor(qmp, x + (far[0] - x) * k // 6, y + (far[1] - y) * k // 6)
    held = poll(lambda: sum(i["selected"] for i in report(dbg)["icons"]) > 1, 5.0)
    dbg.send(f"gui kill {pid}")
    s = next_shell(dbg, pid)
    dbg.warp_cursor(qmp, x, y)
    qmp.mouse_up()
    dbg.settle()
    left = [i["name"] for i in report(dbg)["icons"] if i["selected"]]
    res.check("killed under a selection band, the next shell has nothing selected", bool(held) and bool(s) and not left,
              f"banded {held}, then {left}")
    a = icon(dbg, FILE)
    dbg.click(*mid(a))
    res.check("...and its first click selects", report(dbg)["selected"] == a["row"], str(report(dbg)["selected"]))


def answered(ask):
    """`ask()`, or None from a desktop too held up to answer it."""
    try:
        return ask()
    except ValueError:
        return None


def stopped(dbg, res):
    out = dbg.send(f"gui spawn {CLIENT} {TITLE}") or ""
    wpid = int(out.split("as pid ")[1].split()[0]) if "as pid " in out else 0
    pid = shell(dbg)["host"]
    try:
        dbg.wait_window(TITLE, 15.0, pid=wpid)
        w, (x, y, aw, _) = dbg.window(TITLE), desk(dbg)["area"]
        dbg.drag(w["x"] + w["w"] // 2, w["y"] + 10, x + aw - w["w"] // 2 - 20, y + 60)
        dbg.settle()
        dbg.click(*bare_spot(dbg))
        dbg.send("gui shell open")   # something else in front: Alpha's focus is then the click's
        close(dbg)
        w, a = dbg.window(TITLE)["content"], icon(dbg, FILE)
        tiles, presses = desk(dbg)["tiles"], report(dbg)["presses"]
        dbg.send(f"sh kill -STOP {pid}")
        try:
            dbg.send("gui click %d %d" % mid(a))
            dbg.send(f"gui click {w['x'] + w['w'] // 2} {w['y'] + w['h'] // 2}")
            took = poll(lambda: answered(lambda: focused(dbg)) == TITLE, 10.0)
            d = poll(lambda: answered(lambda: desk(dbg)), 20.0) or {"shown": False, "tiles": None}
            res.check("with the shell stopped a press on an icon does not hold the desktop: the window clicked next has the focus",
                      bool(took), f"focused {focused(dbg)}")
            res.check("...and the icons still stand", d["shown"] and d["tiles"] == tiles, f"{tiles} -> {d}")
        finally:
            dbg.send(f"sh kill -CONT {pid}")
        r = poll(lambda: report(dbg)["selected"] == a["row"] and report(dbg), 10.0) or report(dbg)
        res.check("...let go on, it answers the press it was sent, and the window keeps the focus",
                  r["selected"] == a["row"] and r["presses"] == presses + 1 and focused(dbg) == TITLE,
                  f"selected {r['selected']}, presses {presses} -> {r['presses']}, focused {focused(dbg)}")
    finally:
        dbg.send(f"gui kill {wpid}")
        dbg.wait_gone(TITLE)


def run(dbg, qmp, res):
    try:
        for name in (FILE, NAME):
            dbg.write_lines(f"{DESKTOP}/{name}", ["a"])
        dbg.send(f"sh mkdir {DESKTOP}/{BOX}")
        if not res.check("the shell has the test's icons up", bool(ready(dbg)) and bool(poll(lambda: there(dbg), 15.0)),
                         f"{shell(dbg)} {[i['name'] for i in report(dbg)['icons']]}"):
            return
        dbg.damage_bugs()
        dbg.damage_verify(True)
        killed_dragging(dbg, qmp, res)
        stopped(dbg, res)
        killed_renaming(dbg, res)
        killed_banding(dbg, qmp, res)
        killed_over_a_window(dbg, qmp, res)   # last: its control moves the file away
        dbg.settle()
        bugs = dbg.damage_bugs()
        res.check("and no frame of it differed from a whole repaint", not bugs, str(bugs[:3]))
    finally:
        qmp.mouse_up()
        dbg.damage_verify(False)
        if not shell(dbg)["host"]:
            dbg.send("gui shell open")
            if ready(dbg):
                close(dbg)
        for p in (f"{DESKTOP}/{FILE}", f"{DESKTOP}/{NAME}", f"{DESKTOP}/{BOX}", ELSEWHERE):
            dbg.send(f"sh rm -r {p}")
        dbg.send("gui warp %d %d" % PARK)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true", help="the VM already shows the desktop")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "desktop_shell_test")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    res = Results()
    print("desktop_shell_test: checks")
    try:
        run(dbg, qmp, res)
    finally:
        dbg.close()
        qmp.close()
    return res.finish("desktop_shell_test")


if __name__ == "__main__":
    sys.exit(main())
