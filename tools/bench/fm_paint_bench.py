#!/usr/bin/env python3
"""tools/bench/fm_paint_bench.py -- what the File Manager's frames cost.

Runs against a booted guest (`vm.py start --instance N` first) and reports,
for one File Manager window, the work behind four things a person does:

  - LISTING A BIG FOLDER: 600 files (`mkfiles`), opened in Details and in
    Large icons -- the wall time to the first frame listing them all, and
    what that window's frames cost to paint;
  - SCROLLING: wheel notches down the 600 rows (smooth scrolling off, so a
    notch is one frame): frames, paint time per frame, pixels repainted;
  - ONE HOVER MOTION: the pointer stepped across the places column and
    across the listing, one motion a step: frames painted per motion,
    the client's paint time and pixels, and the pixels the compositor took
    from the window (`gui compositor`'s client_px) -- what reached the screen;
  - ONE RUBBER-BAND STEP: a band dragged over the listing in many steps, from
    uapp's own drag record (event time per motion, frames and paint time).

`--home` measures the home folder instead: the page (Large icons) against
the plain listing (Details) -- the wall time Backspace takes from ~/Documents
to the frame showing ~ (median of several round trips; the page's counts
cached after the first), what that frame cost, and a hover across the
tiles (or the rows) per motion.

THE NUMBERS ARE uapp's (`uapp: paint pid N` at every release, and the drag
line, ui/uapp_log.c), so the layout log must be on, as it is on a test image.
A hover sweep is bracketed between two clicks on empty listing space and the
clicks' own frames are subtracted (a control bracket with nothing between).
The lines are matched by text, not pid: uapp's getpid() is not the
compositor's client_pid, and only the clicked window prints one.

TCG: ABSOLUTE TIMES ARE THE EMULATOR'S. Compare two builds on the same host,
one after the other, nothing else running -- frames and pixels per motion are
the stable figures; microseconds move with the host's load.

    python3 tools/lib/vm.py --instance 9 start
    python3 tools/bench/fm_paint_bench.py --instance 9 [--json out.json]
"""

import argparse
import json
import os
import re
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import filemanager_test as fm                   # noqa: E402
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402

N = 600
DIR = "/home/user/fmbench"
PAINT = re.compile(r"uapp: paint pid (\d+): (\d+) frames, (\d+) partial, (\d+) us, worst (\d+) us, (\d+) kpx")
DRAG = re.compile(r"(\d+) motions, (\d+) on_widget calls, median (\d+) us, worst (\d+) us, total (\d+) us;"
                  r" (\d+) frames, (\d+) partial, paint (\d+) us, (\d+) kpx")


def paint_now(dbg, pid, timeout=8.0):
    """The process's running totals from its last release line: frames, us, kpx."""
    end = time.time() + timeout
    while time.time() < end:
        got = [m for ln in dbg.logs("uapp: paint pid ", clear=False) for m in [PAINT.search(ln)] if m]
        if got:
            m = got[-1]
            return int(m.group(2)), int(m.group(4)), int(m.group(6))
        time.sleep(0.2)   # sleep-ok: polling the guest's log for the line
    return None


def client_px(dbg):
    return dbg.json("gui compositor --json").get("copies", {}).get("client_px", 0)


class Bracket:
    """Totals between two releases: click, act, click; less a control pair."""

    def __init__(self, dbg, qmp, pid, at):
        self.dbg, self.qmp, self.pid, self.at = dbg, qmp, pid, at

    def click(self):
        n = len(self.dbg.logs("uapp: paint pid ", clear=False))
        self.dbg.warp_cursor(self.qmp, *self.at)
        self.qmp.click()
        end = time.time() + 8
        while time.time() < end and len(self.dbg.logs("uapp: paint pid ", clear=False)) <= n:
            time.sleep(0.1)   # sleep-ok: waiting for the release's own line
        self.dbg.settle()
        return paint_now(self.dbg, self.pid)

    def measure(self, act):
        a = self.click()
        px0 = client_px(self.dbg)
        steps = act()
        self.dbg.settle()
        px1 = client_px(self.dbg)
        b = self.click()
        if not a or not b:
            return None
        return {"steps": steps, "frames": b[0] - a[0], "us": b[1] - a[1], "kpx": b[2] - a[2],
                "screen_kpx": (px1 - px0) // 1000}


def per(d, ctl):
    if not d or not d["steps"]:
        return d
    s = d["steps"]
    f = d["frames"] - (ctl["frames"] if ctl else 0)
    u = d["us"] - (ctl["us"] if ctl else 0)
    k = d["kpx"] - (ctl["kpx"] if ctl else 0)
    return dict(d, frames_per_step=round(f / s, 2), us_per_step=round(u / s), kpx_per_step=round(k / s, 1),
                us_per_frame=round(u / f) if f > 0 else 0, screen_kpx_per_step=round(d["screen_kpx"] / s, 1))


def open_fm(dbg, view):
    dbg.write_lines(fm.FILES_CONF, ["panes=1", "tree=0", f"left_view={view}", "details_pane=0"])
    t0 = time.time()
    win = dbg.spawn(f"{fm.SPAWN_PATH} {DIR}", fm.TITLE)
    lay = fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == DIR and l.rows.get(0, 0) >= N, timeout=40) if win else None
    return win, lay, time.time() - t0


def run(dbg, qmp, out):
    dbg.send(f"sh mkdir {DIR}")
    dbg.send(f"sh mkfiles {DIR} {N}")
    dbg.send("sh config set desktop.smooth_scroll off")
    try:
        for view in ("details", "large"):
            win, lay, secs = open_fm(dbg, view)
            if not lay:
                out[view] = {"error": "no listing"}
                dbg.close_window(fm.TITLE)
                continue
            pid = win["client_pid"]
            r = {"open_s": round(secs, 2), "pid": pid}
            x, y, w, h = lay.pane[0]
            ox, oy = lay.ox, lay.oy
            empty = (ox + x + w - 30, oy + y + h - 12)   # bottom-right of the listing: no row there
            br = Bracket(dbg, qmp, pid, empty)
            ctl = br.measure(lambda: 1)
            r["control"] = ctl

            def wheel():
                dbg.warp_cursor(qmp, ox + x + w // 2, oy + y + h // 2)
                for _ in range(10):
                    qmp.wheel("down", 1)
                    time.sleep(0.15)   # sleep-ok: one notch, one frame, counted after
                return 10
            r["scroll"] = per(br.measure(wheel), ctl)

            tb = lay.treebox
            def hover_side():
                n = 0
                for k in range(12):
                    dbg.warp_cursor(qmp, ox + tb[0] + tb[2] // 2, oy + tb[1] + 8 + k * tb[4] // 2)
                    n += 1
                return n
            r["hover_side"] = per(br.measure(hover_side), ctl)

            def hover_list():
                n = 0
                for k in range(12):
                    dbg.warp_cursor(qmp, ox + x + 40 + k * (w - 80) // 12, oy + y + h // 3)
                    n += 1
                return n
            r["hover_list"] = per(br.measure(hover_list), ctl)

            # A rubber band in many steps, from empty space low in the pane.
            n0 = len(dbg.logs("uapp: drag pid ", clear=False))
            sx, sy = ox + x + w - 20, oy + y + h - 8
            dbg.warp_cursor(qmp, sx, sy)
            qmp.mouse_down()
            steps = 30
            for k in range(1, steps + 1):
                dbg.warp_cursor(qmp, sx - k * (w // 2) // steps, sy - k * (h // 2) // steps)
            qmp.mouse_up()
            dbg.settle()
            lines = dbg.logs("uapp: drag pid ", clear=False)[n0:]
            m = DRAG.search(lines[-1]) if lines else None
            if m:
                g = [int(v) for v in m.groups()]
                r["band"] = {"motions": g[0], "median_us": g[2], "worst_us": g[3], "frames": g[5],
                             "paint_us": g[7], "kpx": g[8],
                             "paint_us_per_frame": round(g[7] / g[5]) if g[5] else 0,
                             "kpx_per_frame": round(g[8] / g[5], 1) if g[5] else 0}
            out[view] = r
            dbg.close_window(fm.TITLE)
    finally:
        dbg.send("sh config set desktop.smooth_scroll on")
        dbg.send(f"sh rm -r {DIR}")


HOME = "/home/user"


def run_home(dbg, qmp, out, trips=7):
    dbg.send("sh config set desktop.smooth_scroll off")
    try:
        for view in ("large", "details"):
            dbg.write_lines(fm.FILES_CONF, ["panes=1", "tree=0", f"left_view={view}", "details_pane=0"])
            win = dbg.spawn(f"{fm.SPAWN_PATH} {HOME}/Documents", fm.TITLE)
            lay = fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == f"{HOME}/Documents", timeout=40) if win else None
            if not lay:
                out[view] = {"error": "no window"}
                continue
            pid = win["client_pid"]
            page = view == "large"
            times = []
            for _ in range(trips):
                t0 = time.time()
                dbg.key(fm.K_BACKSPACE, settle=False)
                got = fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == HOME and l.home
                                     and l.home[0] == (1 if page else 0), timeout=20)
                times.append(time.time() - t0)
                if not got:
                    break
                lay = got
                fm_goto(dbg, win, f"{HOME}/Documents")
            times.sort()
            r = {"pid": pid, "backspace_s_median": round(times[len(times) // 2], 3) if times else None,
                 "backspace_s_all": [round(t, 3) for t in times]}
            dbg.key(fm.K_BACKSPACE)
            lay = fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == HOME, timeout=20) or lay
            x, y, w, h = lay.pane[0]
            ox, oy = lay.ox, lay.oy
            br = Bracket(dbg, qmp, pid, (ox + x + w - 30, oy + y + h - 12))
            ctl = br.measure(lambda: 1)

            def hover_page():
                n = 0
                tiles = sorted(lay.hometile.values(), key=lambda t: t[0][0])
                yy = oy + tiles[0][0][1] + tiles[0][0][3] // 2 if tiles else oy + y + 60
                for k in range(12):
                    dbg.warp_cursor(qmp, ox + x + 40 + k * (w - 80) // 12, yy)
                    n += 1
                return n
            r["hover"] = per(br.measure(hover_page), ctl)
            out["home_" + ("page" if page else "list")] = r
            dbg.close_window(fm.TITLE)
    finally:
        dbg.send("sh config set desktop.smooth_scroll on")


def fm_goto(dbg, win, path):
    dbg.key(fm.K_CTRL_L, settle=False)
    fm.wait_layout(dbg, win, lambda l: l.pathedit == 1, timeout=5)
    for ch in path:
        dbg.key("0x2f" if ch == "/" else ch, settle=False)
    dbg.key(fm.K_ENTER, settle=False)
    fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == path, timeout=10)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--json", default=None, help="write the figures here too")
    ap.add_argument("--home", action="store_true", help="the home page against ~'s plain listing")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "fm_paint_bench")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    out = {}
    try:
        (run_home if args.home else run)(dbg, qmp, out)
    finally:
        dbg.close()
    print(json.dumps(out, indent=2))
    if args.json:
        with open(args.json, "w") as f:
            json.dump(out, f, indent=2)
    return 0


if __name__ == "__main__":
    sys.exit(main())
