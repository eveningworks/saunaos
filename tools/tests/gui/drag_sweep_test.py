#!/usr/bin/env python3
"""Drag every scrollbar thumb of every Start-menu app: no motion may cost much.

A DRAG IS ONE `on_widget` CALL PER MOTION (docs/conventions/gui-testing.md).
Retro Launcher relisted a folder -- reading its programs' settings files --
on every motion of a sidebar thumb drag, 372 times in two seconds on the
ASUS, and its thumb trailed the pointer while every check of where a drag
ENDED passed (8862e0885). This is the class-wide check, hover_sweep_test's
twin: it drags, and judges what each motion COST.

The evidence is the toolkit's, logged only under `desktop.layout_log` (which
enter_gui() turns on):
  - `uapp: thumbs pid N: K -- v X Y W H in T L, ...` -- every thumb a whole,
    settled frame drew (uui_scrollbar_record_begin(): all bars are drawn by
    the one painter), content-relative, with its track along the axis. So
    the sweep presses ONLY on a thumb -- never a toolbar, whose press is a
    command;
  - `uapp: drag pid N: M motions, C on_widget calls, median X us, worst Y us,
    total Z us` -- once per drag, at the release: each held motion timed
    whole (the widget's own drag, the app's on_widget and on_motion).

For each app: open it, read its thumbs, drag each one along half its track
and back (`steps=24`), and fail when the MEDIAN motion took longer than
MEDIAN_US or uapp logged `the loop is behind`. The median, not the worst: under
TCG the first motion through new code pays for translating it (a healthy Web
Browser drag measured one 14 ms motion among 50 us ones). An app with no bar at its default size is
listed, not failed -- most have none; Retro Launcher is given 120 folders
(a win16.conf this tool writes and puts back), so its sidebar has one.
Not covered: a bar in a DIALOG window (its motions are not timed), a slider
or a column border (no thumb report), and an app whose frames never settle.

Positive control: drop Retro Launcher's `case ID_SIDEBAR:` MOTION/WHEEL guard
(retrolauncher.c) -- the sidebar thumb's median motion is several times MEDIAN_US.

Usage (the VM must already be up):
    python3 tools/tests/gui/drag_sweep_test.py [--only "Retro Launcher"]
"""

RUNNER = {"name": "dragsweep", "covers": "a scrollbar thumb drag in any app costs little per motion"}


import argparse
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from harness import poll                        # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402

STEPS = 24
# The median held motion, in microseconds, under TCG: healthy apps measure
# well under a millisecond, a motion that relists Retro Launcher's folder
# (reading its files) several milliseconds.
MEDIAN_US = 1500
BEHIND = "the loop is behind"

# Retro Launcher's fixture: folders enough that the sidebar scrolls.
W16CONF = "/home/user/.config/win16.conf"
FIX = "/home/user/dragfix"
FOLDERS = 120

SKIP = {}

checks = []


def check(name, ok, detail=""):
    checks.append((name, ok))
    print(f"  {'PASS' if ok else 'FAIL'}  {name}" + (f"   {detail}" if detail else ""))


THUMB = re.compile(r"([vh]) (-?\d+) (-?\d+) (\d+) (\d+) in (-?\d+) (\d+)")
DRAG = re.compile(r"(\d+) motions, (\d+) on_widget calls, median (\d+) us, worst (\d+) us, total (\d+) us")


def thumbs(dbg, pid):
    """The newest thumbs line for `pid`, as a list of dicts, or None."""
    lines = dbg.logs(f"uapp: thumbs pid {pid}:", clear=False)
    if not lines:
        return None
    return [dict(axis=m[1], x=int(m[2]), y=int(m[3]), w=int(m[4]), h=int(m[5]),
                 track=int(m[6]), track_len=int(m[7])) for m in THUMB.finditer(lines[-1])]


def drags(dbg, pid):
    return [tuple(int(v) for v in m.groups()) for ln in dbg.logs(f"uapp: drag pid {pid}:", clear=False)
            for m in [DRAG.search(ln)] if m]


def seed_retro(dbg):
    """120 folders in win16.conf; what was there before, to put back."""
    old = dbg.send(f"sh cat {W16CONF}") or ""
    had = "folders=" in old
    many = [f"{FIX}/f{i:03d}" for i in range(FOLDERS)]
    dbg.send(f"sh mkdir {FIX}")
    for i in range(0, FOLDERS, 30):
        dbg.send("sh mkdir " + " ".join(many[i:i + 30]))
    dbg.write_lines(W16CONF, [f"folders={FOLDERS}"] + [f"folder{i + 1}={d}" for i, d in enumerate(many)])
    return [ln for ln in old.splitlines() if "=" in ln] if had else None


def unseed_retro(dbg, old):
    if old:
        dbg.write_lines(W16CONF, old)
    else:
        dbg.send(f"sh rm {W16CONF}")
    dbg.send(f"sh rm -r {FIX}")


def drag_thumb(dbg, win, pid, t, sign):
    """Drags thumb `t` half its track (sign +1 down/right, -1 back); the
    release's drag line, or None."""
    ox, oy = win["content"]["x"], win["content"]["y"]
    cx, cy = ox + t["x"] + t["w"] // 2, oy + t["y"] + t["h"] // 2
    d = sign * max(t["track_len"] // 2, 8)
    n = len(drags(dbg, pid))
    if t["axis"] == "v":
        dbg.drag(cx, cy, cx, cy + d, steps=STEPS)
    else:
        dbg.drag(cx, cy, cx + d, cy, steps=STEPS)
    got = poll(lambda: drags(dbg, pid)[n:], 6)
    return got[0] if got else None


def sweep(dbg, label, measured):
    print(label)
    before = {w["client_pid"] for w in dbg.windows()}
    dbg.logs()                                    # drop what came before
    dbg.open_app(label)
    win = poll(lambda: next((w for w in dbg.windows() if w["client_pid"] not in before), None), 8)
    if not win:
        check(f"{label}: it opened a window", False, "none appeared")
        return
    pid = win["client_pid"]
    dbg.settle()
    win = dbg.window_settled(win["title"]) or win
    # A report of NO thumbs is an answer too: polled as a 1-tuple, or every
    # app without a bar would cost the whole bound.
    got = poll(lambda: (lambda t: (t,) if t is not None else None)(thumbs(dbg, pid)), 8)
    ts = got[0] if got else None
    if ts is None:
        print("  NOTE  no thumbs report: its frames never settled (or the layout log is off)")
    elif not ts:
        print("  NOTE  no scrollbar thumb at its default size")
    for i in range(len(ts or [])):
        now = thumbs(dbg, pid) or []
        if i >= len(now):
            break
        t = now[i]
        for sign in (+1, -1):
            r = drag_thumb(dbg, win, pid, t, sign)
            if r is None:
                check(f"{label}: thumb {i} ({t['axis']}) logged its drag", False, "no `uapp: drag` line")
                break
            motions, calls, median, worst, total = r
            measured.append((label, median))
            check(f"{label}: thumb {i} ({t['axis']}) {'there' if sign > 0 else 'back'}: {motions} motions, "
                  f"{calls} on_widget calls, median {median} us, worst {worst} us, total {total} us",
                  median <= MEDIAN_US, f"median over {MEDIAN_US} us" if median > MEDIAN_US else "")
            moved = thumbs(dbg, pid) or []      # back from where the drag left it
            if len(moved) > i:
                t = moved[i]
    behind = dbg.logs(BEHIND, clear=False)
    check(f"{label}: no event was dropped", not behind, behind[0] if behind else "")

    dbg.send(f"gui kill {pid}")
    poll(lambda: all(w["client_pid"] != pid for w in dbg.windows()), 8)
    dbg.settle()


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--only", action="append", default=[],
                    help="sweep only this app (repeatable)")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "drag_sweep_test")

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    print("drag sweep")

    def desktop_up():
        try:
            return "screen" in dbg.json("gui state --json")
        except ValueError:
            return False
    if not poll(desktop_up, 60, 0.4):
        check("the desktop answers", False, "no `gui state` within 60 s")
        return 1

    apps = sorted(dbg.menu_apps())
    check("the Start menu lists apps", bool(apps), f"{len(apps)} app(s)")
    old = seed_retro(dbg)
    measured = []
    try:
        for label in apps:
            if args.only and label not in args.only:
                continue
            if label in SKIP:
                print(f"{label}\n  SKIP  {SKIP[label]}")
                continue
            sweep(dbg, label, measured)
    finally:
        unseed_retro(dbg, old)

    if measured:
        worst = max(measured, key=lambda m: m[1])
        print(f"\nhighest median motion: {worst[1]} us ({worst[0]}), {len(measured)} drag(s) in "
              f"{len({m[0] for m in measured})} app(s)")
    failed = sum(1 for _, ok in checks if not ok)
    print(f"\ndrag_sweep_test: {len(checks) - failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
