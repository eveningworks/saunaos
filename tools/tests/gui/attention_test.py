#!/usr/bin/env python3
"""tools/tests/gui/attention_test.py -- a window asking for attention
(abi/win_proto.h's WIN_REQ_ATTENTION, ui/uapp.h's uapp_request_attention)
and focus stealing prevention (toywm's wm_attention.c), each checked where
it is DRAWN as well as where `gui taskbar --json` and `gui windows --json`
report it.

WHAT THIS IS
------------
Two /tests/tbclient windows, Alpha and Beta, opened by `gui spawn` (a
desktop launch, so each may take the focus); Beta is opened last.

  * a request from the unfocused Alpha marks its button: it FLASHES (lit
    and unlit both seen), then stays lit, drawn amber over the strip while
    Beta's button is not; a request from the focused Beta marks nothing.
  * focusing Alpha (a click on its button) ends the mark.
  * auto-hide: with the strip hidden and the pointer away, a request
    brings the strip out and it STAYS out past the hide delay; focusing
    the asking window lets it hide again.
  * focus stealing prevention: a tbclient started by a shell the desktop
    did not launch (`tsh ... &`, an orphan) opens BELOW the focused window,
    which keeps the focus, and its button is marked; one started by `gui
    spawn` takes the focus as before (the control).
  * the Terminal's bell: `dash -c "sleep 4; printf '\\a'"` typed at its
    shell, then another window focused, marks the Terminal's button.

    python3 tools/lib/vm.py --disk <copy> start
    python3 tools/tests/gui/attention_test.py
    echo $?                            # 0 = every check passed

POSITIVE CONTROL
----------------
wm_attention_set() returning at its top reddens every mark check, the
auto-hide one and the prevention one's mark; may_take_focus() returning 1
reddens "kept from the focus" alone; wm_attention_lit() returning 1 reddens
"it flashes" alone; dropping wm_attention_any() from wants_shown() reddens
the auto-hide checks alone; the Terminal not calling
uapp_request_attention() reddens the bell check alone.

It leaves every taskbar setting UNSET and the shipped pins on the way out.
"""

RUNNER = {
    "covers": "a window asking for attention: its taskbar button flashing then lit, a hidden "
              "taskbar coming out, focus stealing prevention, the Terminal's bell",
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
TERMINAL = "/bin/wm/apps/uterm"
FLASH_S = 3.0          # wm_attention.c: three flashes of 2 x 500 ms
SETTINGS = ("taskbar.buttons", "taskbar.align", "taskbar.float", "start.position", "taskbar.theme",
            "taskbar.height", "taskbar.combine", "taskbar.peek", "taskbar.visibility",
            "taskbar.position")


def rgb(v):
    return ((v >> 16) & 255, (v >> 8) & 255, v & 255)


class Client:
    """One tbclient: its pid, and the next serial for its command file."""

    def __init__(self, dbg, title):
        self.dbg, self.title, self.serial = dbg, title, 0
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
    seen = [None]

    def look():
        b = button(taskbar(dbg), title)
        seen[0] = b
        return b if b is not None and pred(b) else None
    return harness.poll(look, timeout) or seen[0]


def focused_title(dbg):
    return next((w["title"] for w in dbg.windows() if w.get("focused")), None)


def amber(c, bar):
    """Lit: warmer than the strip -- red over blue by a margin the strip's grey has not."""
    return c[0] - c[2] > 30 and c != bar


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "attention_test")

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    tmp = tempfile.mkdtemp(prefix="attention_")
    res = Results()

    def shot(name):
        from PIL import Image
        p = os.path.join(tmp, name + ".png")
        qmp.screenshot(p)
        return Image.open(p).convert("RGB")

    with DebugConsole(args.sock) as dbg:
        dbg.settle()
        for k in SETTINGS:
            dbg.send(f"sh config unset desktop.{k}")
        dbg.send("gui pins set")
        dbg.prompt_policy("allow")
        dbg.settle()
        alpha = Client(dbg, "Alpha")
        beta = Client(dbg, "Beta")   # opened last: it has the focus
        res.check("both clients opened, Beta focused",
                  alpha.win is not None and beta.win is not None and focused_title(dbg) == "Beta",
                  f"alpha {alpha.pid}, beta {beta.pid}, focused {focused_title(dbg)}")
        if alpha.win is None or beta.win is None:
            return res.finish("attention_test")

        # --- a request, drawn ----------------------------------------
        print("a request")
        alpha.cmd("a")
        t0 = time.time()
        a = wait_button(dbg, "Alpha", lambda b: b.get("attention"))
        res.check("Alpha's request marks its button", a is not None and a.get("attention") is True,
                  f"{a and (a.get('attention'), a.get('lit'))}")
        lit_seen, unlit_seen = set(), set()
        while time.time() - t0 < FLASH_S - 0.3:
            b = button(taskbar(dbg), "Alpha") or {}
            (lit_seen if b.get("lit") else unlit_seen).add(round(time.time() - t0, 1))
        res.check("...it flashes: lit and unlit both seen while flashing",
                  bool(lit_seen) and bool(unlit_seen), f"lit at {sorted(lit_seen)}, unlit at {sorted(unlit_seen)}")
        left = FLASH_S + 0.4 - (time.time() - t0)
        if left > 0:
            time.sleep(left)   # sleep-ok: the flashing is timed; past it the button stays lit
        tb = taskbar(dbg)
        a, b = button(tb, "Alpha"), button(tb, "Beta")
        bar = rgb(tb.get("bar", 0))
        im = shot("lit")
        # Inside the button, clear of its icon and label: the ground.
        spot_a = (a["x"] + a["w"] - 6, a["cy"] - 10) if a else (0, 0)
        spot_b = (b["x"] + b["w"] - 6, b["cy"] - 10) if b else (0, 0)
        ca, cb = im.getpixel(spot_a), im.getpixel(spot_b)
        res.check("...then stays lit, drawn amber; Beta's button is not",
                  a is not None and a.get("lit") is True and amber(ca, bar) and not amber(cb, bar),
                  f"lit {a and a.get('lit')}, Alpha {spot_a}={ca}, Beta {spot_b}={cb}, bar {bar}")

        beta.cmd("a")
        time.sleep(0.5)   # sleep-ok: proving a NON-event -- the request had its chance to land
        b = button(taskbar(dbg), "Beta")
        res.check("a request from the focused window marks nothing", b is not None and not b.get("attention"),
                  f"{b and b.get('attention')}")

        dbg.click(a["cx"], a["cy"])
        a = wait_button(dbg, "Alpha", lambda b: not b.get("attention"))
        res.check("focusing Alpha ends its mark",
                  a is not None and not a.get("attention") and focused_title(dbg) == "Alpha",
                  f"{a and a.get('attention')}, focused {focused_title(dbg)}")

        # --- auto-hide -------------------------------------------------
        print("auto-hide")
        band = taskbar(dbg).get("band", {})   # shown at the bottom: the screen's width and foot
        sw, sh = band.get("w", 1280), band.get("y", 672) + band.get("h", 48)
        dbg.warp_cursor(qmp, sw // 2, sh // 3)
        dbg.send("sh config set desktop.taskbar.visibility autohide")
        hidden = harness.poll(lambda: (lambda t: t if t.get("band", {}).get("y") == sh - 2 else None)(taskbar(dbg)), 8)
        res.check("auto-hide: the strip hides with the pointer away", hidden is not None,
                  f"band {taskbar(dbg).get('band')}")
        beta.cmd("a")
        shown = harness.poll(lambda: (lambda t: t if t.get("band", {}).get("y") == sh - t.get("h", 0) else None)(taskbar(dbg)), 8)
        res.check("Beta's request brings the hidden strip out", shown is not None,
                  f"band {taskbar(dbg).get('band')}")
        time.sleep(1.2)   # sleep-ok: past the 400 ms hide delay -- it must NOT hide
        tb = taskbar(dbg)
        res.check("...and it stays out past the hide delay",
                  tb.get("band", {}).get("y") == sh - tb.get("h", 0), f"band {tb.get('band')}")
        b = button(tb, "Beta")
        if b:
            dbg.click(b["cx"], b["cy"])
            dbg.warp_cursor(qmp, sw // 2, sh // 3)
        rehidden = harness.poll(lambda: (lambda t: t if t.get("band", {}).get("y") == sh - 2 else None)(taskbar(dbg)), 8)
        res.check("focusing Beta lets it hide again", rehidden is not None and focused_title(dbg) == "Beta",
                  f"band {taskbar(dbg).get('band')}, focused {focused_title(dbg)}")
        dbg.send("sh config unset desktop.taskbar.visibility")
        harness.poll(lambda: (lambda t: t if t.get("visibility") == "show" else None)(taskbar(dbg)), 8)

        # --- focus stealing prevention -----------------------------------
        print("focus stealing prevention")
        dbg.send(f"tsh {CLIENT} Gamma </dev/null >/dev/null 2>&1 &")
        g = dbg.wait_window("Gamma", 15)
        wins = dbg.windows()
        z = {w["title"]: w["z"] for w in wins}
        gb = wait_button(dbg, "Gamma", lambda b: b.get("attention"))
        res.check("a window from a process the desktop did not start is kept from the focus",
                  g is not None and focused_title(dbg) == "Beta" and z.get("Gamma", 99) < z.get("Beta", -1),
                  f"focused {focused_title(dbg)}, z {z}")
        res.check("...and its button is marked", gb is not None and gb.get("attention") is True,
                  f"{gb and gb.get('attention')}")
        delta = Client(dbg, "Delta")
        res.check("a window `gui spawn` started takes the focus (the control)",
                  delta.win is not None and focused_title(dbg) == "Delta", f"focused {focused_title(dbg)}")

        # --- the Terminal's bell --------------------------------------
        print("the Terminal's bell")
        dbg.send(f"gui spawn {TERMINAL}")
        term = harness.poll(lambda: next((w for w in dbg.windows() if w["title"] == "Terminal"), None), 15)
        if term:
            dbg.settle()
            # A bell four seconds on, typed at its shell while it has the focus.
            for ch in "dash -c \"sleep 4; printf '\\a'\"":
                dbg.send(f"gui key {ch if ch.isalnum() else hex(ord(ch))}")
            dbg.send("gui key 0x0d")
            d = button(taskbar(dbg), "Delta")
            if d:
                dbg.click(d["cx"], d["cy"])
        tb_term = harness.poll(lambda: next((x for x in taskbar(dbg).get("buttons", [])
                                             if x["title"] == "Terminal" and x.get("attention")), None), 15)
        res.check("a bell in the Terminal while another window is focused marks its button",
                  term is not None and tb_term is not None and focused_title(dbg) == "Delta",
                  f"terminal {term and term['title']}, focused {focused_title(dbg)}")

        for c in (alpha, beta, delta):
            c.cmd("q")
        if g:
            dbg.send(f"gui kill {g['client_pid']}")
        if term:
            dbg.send(f"gui kill {term['client_pid']}")
        for k in SETTINGS:
            dbg.send(f"sh config unset desktop.{k}")
        dbg.send("gui pins set files browser terminal")   # the shipped pins
        dbg.settle()

    return res.finish("attention_test")


if __name__ == "__main__":
    sys.exit(main())
