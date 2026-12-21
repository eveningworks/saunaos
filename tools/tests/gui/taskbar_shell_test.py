#!/usr/bin/env python3
"""tools/tests/gui/taskbar_shell_test.py -- the taskbar's gestures when the shell drawing it dies or hangs under them.

The strip is /bin/wm/system/deskshell's and what a press does is toywm's
(docs/design/deskshell-design.md, "The taskbar (stage 4)"), so a gesture lies
across two processes. deskshell_test.py has the surface and what each asks of
the other; taskbar_drag_test.py the drags as a person makes them. This is a
gesture with one of the two gone, and the few no other tool makes:

  * the shell KILLED with a button of the strip held: letting go activates
    nothing, the next shell holds nothing pressed, and its first click works;
  * KILLED in the middle of a DRAG: the order is the one before the drag, in
    toywm and in the next shell, and nothing is left lifted;
  * STOPPED: the strip stands, a press on it does not hold the desktop (a
    window elsewhere takes the click and the focus), and let go on, the strip
    catches up with what happened meanwhile;
  * DOWN: Super+1 starts nothing, then or once a shell is back (not owed);
  * the OVERFLOW button's list holds the windows behind it, and a pick brings
    that one forward -- the last one, which no button shows;
  * the wheel over QUICK SETTINGS' button steps the volume, its members being
    drawn in it (a review found it stepping nothing, 09dfc0814);
  * a DRAG sends toywm no rects until the drop, and is drawn at most once a
    motion beside the frames the passed buttons glide in.

Positive controls, each run once when this was written (2026-12-21):
  * send_rects() without its drag guard reddens the no-rects check alone. A drag
    delivered at once left it green: it was over before a frame of it was drawn,
    hence the pace;
  * the order asked on every motion reddens both checks of it after a kill
    mid-drag, and the drag's draws;
  * a press still held given again to the next shell reddens the three of a kill
    with a button held;
  * toywm waiting 40 s at the strip's press reddens the stopped shell's two;
  * tray_wheel() without Quick Settings' button, an Nth owed to the next shell,
    and every overflow row raising the first window redden their own check each.

    python3 tools/tests/gui/taskbar_shell_test.py [--instance N] [--in-gui]
"""

RUNNER = {"covers": "the taskbar with the shell killed or stopped under a press and a drag, Super+N with it down, the overflow list's pick, the wheel over Quick Settings' button, a drag's work per motion"}

import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import port_guard  # noqa: E402
from deskshell_test import bar, bar_report, close, focused, kill_until_down, ready, shell, view  # noqa: E402
from gui_debug import DebugConsole, enter_gui  # noqa: E402
from harness import Results, poll  # noqa: E402
from qmp_test import QMPSession  # noqa: E402

CLIENT = "/tests/tbclient"
NAMES = ("Alpha", "Beta", "Gamma")
PARK = (2, 2)
STEPS, HZ = 60, 40   # a second and a half


def spawn(dbg, pids, title):
    out = dbg.send(f"gui spawn {CLIENT} {title}") or ""
    pid = int(out.split("as pid ")[1].split()[0]) if "as pid " in out else 0
    if pid and dbg.wait_window(title, 15.0, pid=pid):
        pids[title] = pid
    return title in pids


def still(dbg):
    """The merged report once nothing glides; None until."""
    tb = dbg.taskbar()
    return tb if not tb.get("gliding") and bar(dbg)["shown"] else None


def button(dbg, title):
    return next((b for b in dbg.taskbar().get("buttons", []) if b["title"] == title), None)


def order(dbg):
    return [b["title"] for b in dbg.taskbar().get("buttons", []) if b["title"] in NAMES]


def kept_order(dbg):
    """toywm's own order, from the buttons' rects it keeps, by the shell's seqs."""
    seqs = {b["seq"]: b["title"] for b in dbg.taskbar().get("buttons", [])}
    rects = sorted((r for r in shell(dbg)["win"]["rects"] if seqs.get(r[0]) in NAMES), key=lambda r: r[1])
    return [seqs[r[0]] for r in rects]


def front(dbg, title):
    dbg.focus_window(title)
    return bool(poll(lambda: focused(dbg) == title, 5.0))


def next_shell(dbg, pid):
    """The shell after `pid`, its strip shown and laid out: None when it never came."""
    s = ready(dbg, not_pid=pid)
    up = s and poll(lambda: bar(dbg)["shown"] and set(NAMES) <= set(order(dbg)), 15.0)
    return s if up else None


def killed_held(dbg, qmp, res):
    front(dbg, "Alpha")
    b = button(dbg, "Beta")
    dbg.warp_cursor(qmp, b["cx"], b["cy"])
    qmp.mouse_down()
    armed = poll(lambda: dbg.taskbar().get("armed"), 5.0)
    pid = shell(dbg)["host"]
    dbg.send(f"gui kill {pid}")
    s = next_shell(dbg, pid)
    after = dbg.taskbar()
    qmp.mouse_up()
    dbg.settle()
    res.check("killed with a button held, the next shell draws the strip and holds nothing pressed",
              bool(armed) and bool(s) and not after["armed"] and not after["dragging"],
              f"armed before {armed}, shell {s}, after armed={after['armed']} dragging={after['dragging']}")
    res.check("...and letting go activates nothing", focused(dbg) == "Alpha", str(focused(dbg)))
    b = button(dbg, "Beta")
    dbg.click(b["cx"], b["cy"])
    res.check("...where the next click does", bool(poll(lambda: focused(dbg) == "Beta", 5.0)), str(focused(dbg)))


def killed_dragging(dbg, qmp, res):
    poll(lambda: still(dbg), 5.0)
    before, kept = order(dbg), kept_order(dbg)
    a, c = button(dbg, before[0]), button(dbg, before[-1])
    dbg.warp_cursor(qmp, a["cx"], a["cy"])
    qmp.mouse_down()
    poll(lambda: dbg.taskbar().get("armed"), 5.0)
    for k in range(1, 9):
        dbg.warp_cursor(qmp, a["cx"] + (c["cx"] + c["w"] // 4 - a["cx"]) * k // 8, a["cy"])
    moved = poll(lambda: dbg.taskbar().get("dragging") and order(dbg) != before and order(dbg), 5.0)
    pid = shell(dbg)["host"]
    dbg.send(f"gui kill {pid}")
    s = next_shell(dbg, pid)
    qmp.mouse_up()
    dbg.settle()
    tb = poll(lambda: still(dbg), 5.0) or dbg.taskbar()
    res.check("killed in the middle of a drag, the strip is in the order it had before it",
              bool(moved) and bool(s) and order(dbg) == before,
              f"{before} -> held {moved} -> {order(dbg)}")
    res.check("...toywm's order too", kept == before and bool(poll(lambda: kept_order(dbg) == before, 5.0)),
              f"{kept} -> {kept_order(dbg)}")
    res.check("...and nothing is left lifted", not tb["armed"] and not tb["dragging"] and
              not any(b.get("dragging") for b in tb["buttons"]), f"armed={tb['armed']} dragging={tb['dragging']}")


def answered(ask):
    """`ask()`, or None from a desktop too held up to answer it."""
    try:
        return ask()
    except ValueError:
        return None


def stopped(dbg, qmp, res):
    front(dbg, "Alpha")
    w = dbg.window("Gamma")["content"]   # not its title bar, whose buttons act
    b = button(dbg, "Beta")
    # Where Gamma shows beside the others: the first point of it none covers.
    others = [v for v in dbg.windows() if v["title"] in NAMES and v["title"] != "Gamma"]
    spot = next(((x, y) for y in range(w["y"] + 8, w["y"] + w["h"] - 4, 8)
                 for x in range(w["x"] + 8, w["x"] + w["w"] - 4, 8)
                 if not any(o["x"] <= x < o["x"] + o["w"] and o["y"] <= y < o["y"] + o["h"] for o in others)), None)
    if not res.check("Gamma shows beside the others (the precondition)", spot is not None, f"{w} vs {others}"):
        return
    pid = shell(dbg)["host"]
    dbg.send(f"sh kill -STOP {pid}")
    try:
        dbg.send(f"gui click {b['cx']} {b['cy']}")
        dbg.send(f"gui click {spot[0]} {spot[1]}")
        took = poll(lambda: answered(lambda: focused(dbg)) == "Gamma", 10.0)
        s = poll(lambda: answered(lambda: bar(dbg)), 20.0) or {"shown": False}
        res.check("with the shell stopped a press on the strip does not hold the desktop: the next window clicked has the focus",
                  bool(took), f"clicked {spot}, focused {focused(dbg)}")
        res.check("...and the strip still stands", s["shown"] and shell(dbg)["host"] == pid, str(s))
    finally:
        dbg.send(f"sh kill -CONT {pid}")
    # The press it had queued is a click made: Beta comes forward, late.
    late = poll(lambda: focused(dbg) == "Beta", 10.0)
    row = lambda: next((r for r in view(dbg)["windows"] if r.get("focused")), {})   # noqa: E731
    res.check("...let go on, it answers the press it was sent, and its list agrees with toywm's focus",
              bool(late) and bool(poll(lambda: row().get("title") == focused(dbg), 5.0)),
              f"focused {focused(dbg)}, the shell's {row().get('title')}")


def nth_down(dbg, res):
    front(dbg, "Alpha")
    n0 = len(dbg.windows())
    down = kill_until_down(dbg)
    dbg.key("0x31", mods="super")
    res.check("with the shell down Super+1 starts nothing", down and len(dbg.windows()) == n0,
              f"down {down}, {n0} -> {len(dbg.windows())} windows")
    dbg.send("gui shell open")
    s = ready(dbg)
    close(dbg)
    poll(lambda: bar(dbg)["shown"] and set(NAMES) <= set(order(dbg)), 15.0)
    dbg.settle()
    res.check("...nor once a shell is back", bool(s) and len(dbg.windows()) == n0,
              f"{n0} -> {[w['title'] for w in dbg.windows()]}")
    dbg.key("0x31", mods="super")
    res.check("...where Super+1 again does (the control)", bool(poll(lambda: len(dbg.windows()) > n0, 15.0)),
              f"{n0} -> {[w['title'] for w in dbg.windows()]}")
    for w in dbg.windows():
        if w["title"] == "File Manager":
            dbg.close_window(w["title"])


def overflow(dbg, res, pids):
    """A narrow column on the left, never grouped, until the last windows have no button."""
    dbg.send("sh config set desktop.taskbar.combine never")
    dbg.send("sh config set desktop.taskbar.position left")
    poll(lambda: dbg.taskbar().get("position") == "left" and dbg.taskbar().get("combine") == "never", 10.0)
    k = 0
    while k < 24 and not dbg.taskbar().get("overflow"):
        k += 1
        if not spawn(dbg, pids, f"More{k}"):
            break
        dbg.settle()
    spawn(dbg, pids, "Last")
    tb = poll(lambda: (still(dbg) or {}).get("overflow") and dbg.taskbar(), 10.0) or dbg.taskbar()
    ov = tb.get("overflow")
    if not res.check("windows past the column's room are behind an overflow button",
                     bool(ov) and ov["count"] == tb["hidden"] and not button(dbg, "Last"),
                     f"after {k}: overflow {ov}, hidden {tb.get('hidden')}"):
        return
    front(dbg, "Alpha")
    dbg.click(ov["cx"], ov["cy"])
    menu = poll(lambda: dbg.ctxmenu().get("open") and dbg.ctxmenu(), 5.0) or {}
    rows = [r.get("label") for r in menu.get("rows", [])]
    lit = poll(lambda: (dbg.taskbar().get("overflow") or {}).get("open"), 5.0)
    res.check("a click on it lists them, and it is lit while the list is up",
              len([r for r in rows if r and r != "-"]) == ov["count"] and "Last" in rows and bool(lit),
              f"count {ov['count']}, rows {rows}, lit {lit}")
    row = dbg.ctxmenu_row("Last")
    if row:
        dbg.click(*row)
    res.check("...and a pick brings that one forward", bool(poll(lambda: focused(dbg) == "Last", 5.0)),
              f"row {row}, focused {focused(dbg)}")


def wheel_quick(dbg, qmp, res):
    vol = lambda: dbg.json("gui volume --json")   # noqa: E731
    dbg.send("sh config set desktop.tray.quick on")
    grouped = poll(lambda: next((i for i in dbg.taskbar().get("tray", []) if i.get("name") == "quick"), None), 10.0)
    if not res.check("the tray has Quick Settings' button (the precondition)", bool(grouped),
                     str(dbg.taskbar().get("tray"))):
        return
    dbg.warp_cursor(qmp, grouped["x"] + grouped["w"] // 2, grouped["y"] + grouped["h"] // 2)
    at = vol()["level"]
    step = -1 if at >= 50 else 1
    dbg.wheel(step)
    res.check("a wheel notch over Quick Settings' button steps the volume",
              bool(poll(lambda: vol()["level"] == at + 5 * step, 5.0)), f"{at} -> {vol()['level']}")
    dbg.wheel(-step)
    res.check("...and the other way steps it back", bool(poll(lambda: vol()["level"] == at, 5.0)),
              f"{at} -> {vol()['level']}")


def drag_work(dbg, res):
    dbg.send("gui warp %d %d" % PARK)
    poll(lambda: still(dbg), 5.0)
    was = order(dbg)
    a, c = button(dbg, was[0]), button(dbg, was[-1])
    r0, g0 = bar_report(dbg), dbg.taskbar()["glide_frames"]
    # PACED: a drag delivered at once is over before the shell draws a frame of
    # it, and nothing sent from one could be seen (a control stayed green).
    dbg.send(f"gui drag {a['cx']} {a['cy']} {c['cx'] + c['w'] // 4} {a['cy']} {STEPS} {HZ}")
    seen = poll(lambda: dbg.taskbar().get("dragging"), 5.0, step=0.02)
    poll(lambda: not dbg.taskbar().get("armed"), 10.0)
    dbg.settle()
    poll(lambda: still(dbg), 5.0)
    r1 = bar_report(dbg)
    d = {k: r1[k] - r0[k] for k in ("motions", "redraws", "tray_redraws", "drag_rects")}
    d["glide"] = dbg.taskbar()["glide_frames"] - g0   # the passed buttons sliding over: frames of their own
    # The press, the drop and the hover after it each draw the strip once more.
    res.check(f"a drag of {STEPS} steps is heard, and asks to be drawn at most once a motion beside the others' glide",
              d["motions"] >= STEPS // 2 and d["redraws"] - d["tray_redraws"] <= d["motions"] + d["glide"] + 3, str(d))
    res.check("...sends toywm no button's rect before the drop", bool(seen) and d["drag_rects"] == 0,
              f"seen under way {bool(seen)}, {d}")
    res.check("...and lands (the control)", order(dbg) == was[1:] + was[:1] and
              bool(poll(lambda: kept_order(dbg) == was[1:] + was[:1], 5.0)),
              f"{was} -> {order(dbg)}, toywm {kept_order(dbg)}")


def run(dbg, qmp, res):
    pids = {}
    try:
        for k, v in (("combine", "never"), ("peek", "off")):
            dbg.send(f"sh config set desktop.taskbar.{k} {v}")
        s = ready(dbg)
        opened = all([spawn(dbg, pids, t) for t in NAMES])
        shown = poll(lambda: bar(dbg)["shown"] and set(NAMES) <= set(order(dbg)), 10.0)
        if not res.check("the shell's strip shows three windows", bool(s) and opened and bool(shown),
                         f"{shell(dbg)} {order(dbg)}"):
            return
        drag_work(dbg, res)
        killed_held(dbg, qmp, res)
        killed_dragging(dbg, qmp, res)
        stopped(dbg, qmp, res)
        wheel_quick(dbg, qmp, res)
        nth_down(dbg, res)
        overflow(dbg, res, pids)
    finally:
        qmp.mouse_up()
        for k in ("taskbar.combine", "taskbar.peek", "taskbar.position", "tray.quick"):
            dbg.send(f"sh config unset desktop.{k}")
        if not shell(dbg)["host"]:
            dbg.send("gui shell open")
            if ready(dbg):
                close(dbg)
        for pid in pids.values():
            dbg.send(f"gui kill {pid}")
        for t in pids:
            dbg.wait_gone(t)
        dbg.send("gui warp %d %d" % PARK)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true", help="the VM already shows the desktop")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "taskbar_shell_test")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    res = Results()
    print("taskbar_shell_test: checks")
    try:
        run(dbg, qmp, res)
    finally:
        dbg.close()
        qmp.close()
    return res.finish("taskbar_shell_test")


if __name__ == "__main__":
    sys.exit(main())
