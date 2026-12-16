#!/usr/bin/env python3
"""tools/tests/gui/taskbar_progress_test.py -- an app's progress and count
on its taskbar button (abi/win_proto.h's WIN_REQ_TASKBAR_PROGRESS and
_BADGE, ui/uapp.h's uapp_taskbar_*), each checked where it is DRAWN as
well as where `gui taskbar --json` reports it.

WHAT THIS IS
------------
Two /tests/tbclient windows, Alpha and Beta, whose buttons the test drives
through a command file each (tbclient.c). Beta has the focus throughout
unless a check says otherwise, so Alpha's button is the unlit one.

  * progress, labelled strip: the report carries Alpha's state and per
    mille, Beta's none; the bar is drawn along the button's foot -- the
    fill left of the fraction differs from the track right of it, and
    Beta's foot has no bar. Paused is drawn amber, an error red, a busy
    button's sweep MOVES between two frames, and NONE takes the bar away.
  * the count, labelled: at the button's right end, the app's (`app`
    true), in the accent rather than the strip's ink.
  * icons strip: the bar spans the icon, on the pill's row; a count past
    nine reads "9+".
  * finished while away: two uapp_taskbar_finished() on the unfocused
    Alpha count 2; focusing it clears the count.
  * a group (`desktop.taskbar.combine` always): the worst state and the
    mean per mille of its windows -- an error at 1000 and a fraction at
    200 read error 600.

    python3 tools/lib/vm.py --disk <copy> start
    python3 tools/tests/gui/taskbar_progress_test.py
    echo $?                            # 0 = every check passed

POSITIVE CONTROL
----------------
fill_button() leaving `progress` NONE reddens every report check and the
pixel checks after them; draw_tb_progress() returning 0 at its top keeps
the report checks green and reddens the drawn ones -- the reason both
exist. Skipping the away count in uapp_taskbar_finished() reddens "two
finishes while away count 2" alone; a sum in place of the group's mean
reddens the group check alone.

It leaves every taskbar setting UNSET and the shipped pins on the way out.
"""

RUNNER = {
    "covers": "an app's progress bar and count on its taskbar button, reported and drawn",
}


import argparse
import os
import re
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
import harness                                  # noqa: E402
from harness import Results  # noqa: E402

CLIENT = "/tests/tbclient"
NORMAL, PAUSED, ERROR, BUSY = 1, 2, 3, 4


def rgb(v):
    return ((v >> 16) & 255, (v >> 8) & 255, v & 255)


class Client:
    """One tbclient: its pid, and the next serial for its command file."""

    def __init__(self, dbg, title):
        self.dbg, self.title, self.serial = dbg, title, 0
        dbg.prompt_policy("allow")
        out = dbg.send(f"gui spawn {CLIENT} {title}") or ""
        m = re.search(r"as pid (\d+)", out)
        self.pid = int(m.group(1)) if m else None
        self.win = dbg.wait_window(title, 15, pid=self.pid) if self.pid else None

    def cmd(self, line):
        self.serial += 1
        self.dbg.send(f"sh dash -c 'printf \"{self.serial} {line}\\n\" "
                      f">> /tmp/tbclient.{self.pid}.cmd'")


def taskbar(dbg):
    return dbg.json("gui taskbar --json") or {}


def button(tb, title):
    return next((b for b in tb.get("buttons", []) if b["title"] == title), None)


def wait_button(dbg, title, pred, timeout=8.0):
    """The button titled `title` once pred(button) holds -- or the last
    one seen, for the check to report."""
    seen = [None]

    def look():
        b = button(taskbar(dbg), title)
        seen[0] = b
        return b if b is not None and pred(b) else None
    b = harness.poll(look, timeout)
    return b or seen[0]


def state_is(st, pm=None):
    names = {0: None, NORMAL: "normal", PAUSED: "paused", ERROR: "error", BUSY: "busy"}

    def pred(b):
        p = b.get("progress")
        if st == 0:
            return p is None
        return p is not None and p["state"] == names[st] and (pm is None or p["permille"] == pm)
    return pred


def shot(qmp, tmp, name, stable=True):
    from PIL import Image
    p = os.path.join(tmp, name + ".png")
    qmp.screenshot(p, stable=stable)
    return Image.open(p).convert("RGB")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "taskbar_progress_test")

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    tmp = tempfile.mkdtemp(prefix="taskbar_progress_")
    res = Results()

    with DebugConsole(args.sock) as dbg:
        dbg.settle()
        for k in ("taskbar.buttons", "taskbar.align", "taskbar.float", "start.position",
                  "taskbar.theme", "taskbar.height", "taskbar.combine", "taskbar.peek"):
            dbg.send(f"sh config unset desktop.{k}")
        dbg.send("gui pins set")
        dbg.settle()
        alpha = Client(dbg, "Alpha")
        beta = Client(dbg, "Beta")   # opened last: it has the focus
        res.check("both clients opened", alpha.win is not None and beta.win is not None,
                  f"alpha pid {alpha.pid} {alpha.win is not None}, beta pid {beta.pid} {beta.win is not None}")
        if alpha.win is None or beta.win is None:
            print(f"\ntaskbar_progress_test: {len(res.passes)} passed, {len(res.fails)} failed")
            return 1

        # --- progress on a labelled strip -----------------------------
        print("progress, labelled")
        alpha.cmd(f"p {NORMAL} 420")
        a = wait_button(dbg, "Alpha", state_is(NORMAL, 420))
        tb = taskbar(dbg)
        b = button(tb, "Beta")
        res.check("Alpha's progress reaches its button; Beta's has none",
                  a is not None and state_is(NORMAL, 420)(a) and b is not None and b.get("progress") is None,
                  f"alpha {a and a.get('progress')}, beta {b and b.get('progress')}")
        bar = rgb(tb.get("bar", 0))
        if a and a.get("progress") and b:
            p = a["progress"]
            dbg.settle()
            im = shot(qmp, tmp, "normal")
            row = p["y"] + p["h"] // 2
            fill = im.getpixel((p["x"] + p["w"] // 5, row))
            track = im.getpixel((p["x"] + p["w"] * 4 // 5, row))
            # Beta's foot at the same offset: no bar on a button with none.
            other = im.getpixel((b["x"] + (p["x"] - a["x"]) + p["w"] // 5, row))
            res.check("...drawn at its foot: the fill, then the track, and none on Beta",
                      fill != track and fill != bar and track != bar and other != fill,
                      f"fill {fill}, track {track}, bar {bar}, beta's foot {other}")
            res.check("...the bar spans the button less its insets",
                      p["x"] > a["x"] and p["x"] + p["w"] < a["x"] + a["w"] and p["w"] > a["w"] // 2,
                      f"bar {p}, button x={a['x']} w={a['w']}")

            alpha.cmd(f"p {PAUSED} 420")
            wait_button(dbg, "Alpha", state_is(PAUSED, 420))
            dbg.settle()
            c = shot(qmp, tmp, "paused").getpixel((p["x"] + p["w"] // 5, row))
            res.check("paused is drawn amber", c[0] > c[1] > c[2] and c[0] - c[2] > 60, f"{c}")

            alpha.cmd(f"p {ERROR} 1000")
            wait_button(dbg, "Alpha", state_is(ERROR, 1000))
            dbg.settle()
            c = shot(qmp, tmp, "error").getpixel((p["x"] + p["w"] * 4 // 5, row))
            res.check("an error is drawn red, the bar whole", c[0] - c[1] > 50 and c[0] - c[2] > 50, f"{c}")

            alpha.cmd(f"p {BUSY} 0")
            a = wait_button(dbg, "Alpha", state_is(BUSY))
            dbg.settle()
            # Two frames a few sweep steps apart: the bar moved, the label did not.
            f1 = shot(qmp, tmp, "busy1", stable=False)
            time.sleep(0.4)   # sleep-ok: a timed sweep -- two frames must be apart in time
            f2 = shot(qmp, tmp, "busy2", stable=False)
            moved = any(f1.getpixel((x, row)) != f2.getpixel((x, row)) for x in range(p["x"], p["x"] + p["w"]))
            ly = a["cy"]
            still = all(f1.getpixel((x, ly)) == f2.getpixel((x, ly)) for x in range(a["x"] + 4, a["x"] + a["w"] - 4))
            res.check("busy: the sweep moves between two frames, the label stays",
                      a is not None and state_is(BUSY)(a) and moved and still,
                      f"report {a and a.get('progress')}, bar moved {moved}, label still {still}")

            alpha.cmd("p 0 0")
            a = wait_button(dbg, "Alpha", state_is(0))
            dbg.settle()
            c = shot(qmp, tmp, "none").getpixel((p["x"] + p["w"] // 5, row))
            res.check("NONE takes the bar away", a is not None and a.get("progress") is None and c == bar,
                      f"report {a and a.get('progress')}, foot {c}, bar {bar}")

        # --- the count, labelled -------------------------------------
        print("the count, labelled")
        alpha.cmd("b 3")
        a = wait_button(dbg, "Alpha", lambda b: (b.get("badge") or {}).get("text") == "3")
        bd = a and a.get("badge")
        res.check("the app's count is at the button's right end",
                  bd is not None and bd.get("app") is True and bd["text"] == "3"
                  and bd["x"] > a["x"] + a["w"] // 2 and bd["x"] + bd["w"] <= a["x"] + a["w"],
                  f"badge {bd}, button x={a and a['x']} w={a and a['w']}")
        if bd:
            dbg.settle()
            c = shot(qmp, tmp, "badge").getpixel((bd["x"] + 2, bd["y"] + bd["h"] // 2))
            ink = rgb(tb.get("ink", 0))
            res.check("...in the accent, not the strip's ink", c != ink and c != bar,
                      f"capsule {c}, ink {ink}, bar {bar}")

        # --- the icons strip -----------------------------------------
        print("icons")
        dbg.send("sh config set desktop.taskbar.buttons icons")
        alpha.cmd(f"p {NORMAL} 500")
        alpha.cmd("b 12")
        # The bar is reported where the button is DRAWN, which glides to
        # its new place: wait for it to land under the layout's centre.
        a = wait_button(dbg, "Alpha", lambda b: b["w"] < 80 and state_is(NORMAL, 500)(b)
                        and abs(b["progress"]["x"] + b["progress"]["w"] // 2 - b["cx"]) <= 1
                        and (b.get("badge") or {}).get("text") == "9+")
        p = a and a.get("progress")
        res.check("icons: the bar spans the icon, centred, and a count past nine reads 9+",
                  p is not None and p["w"] < a["w"] and abs((p["x"] + p["w"] // 2) - a["cx"]) <= 1
                  and a["badge"]["text"] == "9+" and a["badge"]["app"] is True,
                  f"bar {p}, button cx={a and a['cx']} w={a and a['w']}, badge {a and a.get('badge')}")
        if p:
            dbg.settle()
            im = shot(qmp, tmp, "icons")
            row = p["y"] + p["h"] // 2
            fill = im.getpixel((p["x"] + p["w"] // 5, row))
            track = im.getpixel((p["x"] + p["w"] * 4 // 5, row))
            res.check("...drawn: fill then track", fill != track and fill != bar,
                      f"fill {fill}, track {track}, bar {bar}")

        # --- finished while away -------------------------------------
        print("finished while away")
        alpha.cmd("b 0")
        alpha.cmd("f")
        alpha.cmd("f")
        a = wait_button(dbg, "Alpha", lambda b: (b.get("badge") or {}).get("text") == "2")
        res.check("two finishes while away count 2", a is not None and (a.get("badge") or {}).get("text") == "2",
                  f"badge {a and a.get('badge')}")
        if a:
            dbg.click(a["cx"], a["cy"])
            a = wait_button(dbg, "Alpha", lambda b: b.get("badge") is None)
            res.check("...and focusing the window clears them", a is not None and a.get("badge") is None,
                      f"badge {a and a.get('badge')}")

        # --- a group --------------------------------------------------
        print("a group")
        dbg.send("sh config set desktop.taskbar.combine always")
        alpha.cmd(f"p {NORMAL} 200")
        beta.cmd(f"p {ERROR} 1000")

        def grouped():
            g = next((b for b in taskbar(dbg).get("buttons", []) if b["count"] == 2), None)
            return g if g and state_is(ERROR, 600)(g) else None
        g = harness.poll(grouped, 8.0)
        res.check("a group shows the worst state and the mean: error 600",
                  g is not None, f"{[(b['label'], b['count'], b.get('progress')) for b in taskbar(dbg).get('buttons', [])]}")

        for k in ("taskbar.buttons", "taskbar.combine"):
            dbg.send(f"sh config unset desktop.{k}")
        alpha.cmd("q")
        beta.cmd("q")
        dbg.send("gui pins set files browser terminal")   # the shipped pins

    print(f"\ntaskbar_progress_test: {len(res.passes)} passed, {len(res.fails)} failed")
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
