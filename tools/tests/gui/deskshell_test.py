#!/usr/bin/env python3
"""tools/tests/gui/deskshell_test.py -- the desktop shell's process and Start's surface.

The Start menu is moving into /bin/wm/system/deskshell
(docs/design/deskshell-design.md): the compositor runs it from sign-in, says
when Start opens and ends, and places its window; the shell draws it. Opens it
with `gui shell open` and asserts:

  * the shell RUNS from sign-in, its surface made and hidden;
  * an opening shows the card WHERE TODAY'S START GOES (`gui menu`'s own left
    and bottom edges, worked out by other code), drawn, over the
    window there, and not on the taskbar;
  * the window under it KEEPS THE FOCUS and hears none of the keys, which
    reach the shell;
  * a press outside ends it and is SWALLOWED: the client under the press hears
    nothing. The control is the same press again, which it does hear;
  * a right press on the card leaves it up and opens no menu under it; one
    outside ends it and opens none either;
  * Esc ends it, and Super, and another popup opening; while the compositor's
    own Start is still there, opening either closes the other;
  * KILLED with Start showing, the card goes and the shell comes back; an
    opening it died on is OWED and shown by the next one; the third quick death
    leaves it alone until Start is asked for again, and what is typed before it
    is there is typed into it;
  * STOPPED, it cannot hold the desktop: the opening is given up after a while,
    at once by a press or Esc, and the keys are the focused window's again;
  * a STRANGER asking for the surface is refused and logged, and gets an
    ordinary window.

Positive controls, each run once when this was written (2026-12-20):
  * wm_shell_key_target() answering -1 reddens what is typed reaching the shell
    and not the window under it, Esc, and what follows from Start staying up;
  * wm_shell_client_gone() dropping an opening reddens the one the shell died
    on, and nothing else;
  * from_shell() answering 1 for anyone reddens the stranger's refusal.

    python3 tools/tests/gui/deskshell_test.py [--instance N] [--in-gui]
"""

RUNNER = {"covers": "the desktop shell: run from sign-in, Start's surface, its keys and grab, crash, hang, a stranger refused"}

import argparse
import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import port_guard  # noqa: E402
from gui_debug import DebugConsole, enter_gui  # noqa: E402
from harness import Results, poll  # noqa: E402
from qmp_test import QMPSession  # noqa: E402

UNDER, UNDER_TITLE = "/tests/winclient", "Ring 3 Client"
ESC = 0x1B


def shell(dbg):
    return dbg.json("gui shell")


def is_(dbg, state, timeout=10.0):
    return bool(poll(lambda: shell(dbg)["start"] == state, timeout))


def open_start(dbg):
    dbg.send("gui shell open")
    return is_(dbg, "up")


def ready(dbg, not_pid=0, timeout=20.0):
    """The shell is there, its surface made; a pid other than `not_pid`."""
    def there():
        s = shell(dbg)
        return s if s["host"] and s["host"] != not_pid and s["surface"] >= 0 else None
    return poll(there, timeout)


def crop(qmp, tmp, name, rect):
    from PIL import Image
    path = os.path.join(tmp, name + ".png")
    qmp.screenshot(path)
    x, y, w, h = rect
    return Image.open(path).convert("RGB").crop((x, y, x + w, y + h))


def share_changed(a, b):
    pa, pb = a.load(), b.load()
    w, h = a.size
    return sum(pa[x, y] != pb[x, y] for y in range(h) for x in range(w)) / float(w * h)


def focused(dbg):
    return next((w["title"] for w in dbg.windows() if w.get("focused")), None)


def typed(dbg, want):
    """The shell logged that it has `want`."""
    return bool(poll(lambda: dbg.logs(f"deskshell: typed '{want}'"), 5.0))


def run(dbg, qmp, res, tmp):
    s = ready(dbg)
    res.check("the shell runs from sign-in, its surface made", bool(s), str(shell(dbg)))
    if not s:
        return
    res.check("...and nothing of it shows", s["start"] == "down" and s["failures"] == 0, str(s))
    res.check("one shell is running", len(dbg.processes_named("deskshell")) == 1,
              str(dbg.processes_named("deskshell")))

    win = dbg.spawn(UNDER, UNDER_TITLE)
    res.check("a window to open it over", win is not None, "no winclient")
    if not win:
        return
    # HALF UNDER THE CARD, whose place only an opening tells: what it covers
    # shows it is on top, and the rest is where a press outside it lands.
    open_start(dbg)
    x, y, w, h = shell(dbg)["rect"]
    dbg.key(ESC)
    is_(dbg, "down")
    dbg.drag(win["x"] + win["w"] // 2, win["y"] + 8, x + w, y + 60)
    win = dbg.window(UNDER_TITLE)
    c = win["content"]
    res.check("...half under where the card goes", c["x"] < x + w - 20 and c["x"] + c["w"] > x + w + 40,
              f"window {c}, card {[x, y, w, h]}")

    # --- shown, and where
    menu = dbg.json("gui menu --json")
    dbg.send("gui warp 2 2")
    dbg.settle()
    sx, sbottom = menu["x"], menu["y"] + menu["h"]
    sc = dbg.state()["screen"]
    before = crop(qmp, tmp, "before", (0, 0, sc["w"], sc["h"]))
    res.check("an opening shows", open_start(dbg), str(shell(dbg)))
    dbg.settle()
    x, y, w, h = rect = shell(dbg)["rect"]
    res.check("...at today's Start's left and bottom edges", (x, y + h) == (sx, sbottom),
              f"card {rect}, today's left {sx} bottom {sbottom}")
    after = crop(qmp, tmp, "after", (0, 0, sc["w"], sc["h"]))
    box = (x, y, x + w, y + h)
    share = share_changed(before.crop(box), after.crop(box))
    res.check("...and is drawn", share > 0.9, f"{share:.0%} of the card's box changed")
    on_win, bare = (x + w - 10, c["y"] + c["h"] // 2), (x + 10, y + h - 10)
    res.check("...over the window", after.getpixel(on_win) == after.getpixel(bare) != before.getpixel(on_win),
              f"{before.getpixel(on_win)} -> {after.getpixel(on_win)}, the card {after.getpixel(bare)}")
    tb = dbg.json("gui taskbar --json")
    res.check("it has no taskbar button", "Start" not in [b.get("title") for b in tb.get("windows", [])],
              str(tb.get("windows")))

    # --- the keys
    res.check("the window under it keeps the focus", focused(dbg) == UNDER_TITLE, str(focused(dbg)))
    dbg.logs("winclient: key")
    dbg.key("a")
    dbg.key("b")
    res.check("what is typed reaches the shell", typed(dbg, "ab"), str(dbg.logs("deskshell:", clear=False)[-3:]))
    heard = dbg.logs("winclient: keydown")
    res.check("...and not the window under it", heard == [], str(heard))

    # --- how it ends
    cx, cy = (x + w + c["x"] + c["w"]) // 2, c["y"] + c["h"] // 2   # the window, clear of the card
    pixel = after.getpixel((cx, cy))
    dbg.click(cx, cy)
    res.check("a press outside ends it", is_(dbg, "down"), str(shell(dbg)))
    dbg.settle()
    still = crop(qmp, tmp, "dismissed", (cx, cy, 1, 1)).getpixel((0, 0))
    gone = crop(qmp, tmp, "gone", rect)
    share = share_changed(before.crop(box), gone)
    res.check("...and the card is gone from the screen", share == 0, f"{share:.1%} of its box differs")
    res.check("...the press swallowed", still == pixel, f"{pixel} -> {still}")
    dbg.click(cx, cy)   # winclient takes a press as it takes a key: its next colour
    dbg.settle()
    now = crop(qmp, tmp, "control", (cx, cy, 1, 1)).getpixel((0, 0))
    res.check("...where the same press again is heard (the control)", now != still, f"{still} -> {now}")

    # A right press: inside, it is the card's; outside, it ends it like a left one.
    open_start(dbg)
    dbg.rclick(x + w - 10, c["y"] + c["h"] // 2)
    menu = dbg.ctxmenu().get("open")
    res.check("a right press on the card leaves it up, and opens nothing under it",
              shell(dbg)["start"] == "up" and not menu, f"{shell(dbg)} menu={menu}")
    dbg.rclick(sc["w"] - 80, 200)
    menu = dbg.ctxmenu().get("open")
    res.check("...and one outside ends it, swallowed", is_(dbg, "down") and not menu, f"{shell(dbg)} menu={menu}")

    open_start(dbg)
    dbg.key(ESC)
    res.check("Esc ends it", is_(dbg, "down"), str(shell(dbg)))
    # SUPER, and one Start at a time while there are two.
    open_start(dbg)
    dbg.input("key 0xF795; wait 30; keyup 0xF795")
    res.check("Super ends it, and opens no other", is_(dbg, "down") and not dbg.json("gui menu --json")["open"],
              str(shell(dbg)))
    dbg.input("key 0xF795; wait 30; keyup 0xF795")
    was = dbg.json("gui menu --json")["open"]
    open_start(dbg)
    res.check("opening it closes the compositor's own", was and not dbg.json("gui menu --json")["open"], f"was open: {was}")
    dbg.key(ESC)
    is_(dbg, "down")
    open_start(dbg)
    dbg.send("gui key n super")   # Super+N: the notifications card
    res.check("another popup opening ends it", is_(dbg, "down") and dbg.state().get("overlay") != "none",
              str(shell(dbg)))
    dbg.key(ESC)

    # --- the shell dies
    pid = shell(dbg)["host"]
    open_start(dbg)
    dbg.send(f"gui kill {pid}")
    res.check("killed with Start showing, the card goes", is_(dbg, "down"), str(shell(dbg)))
    s = ready(dbg, not_pid=pid)
    res.check("...and the shell comes back", bool(s), str(shell(dbg)))
    # Asked for, and the shell dies before it answered: stopped, so that it
    # has the question and no frame.
    pid = s["host"]
    dbg.send(f"sh kill -STOP {pid}")
    dbg.send("gui shell open")
    poll(lambda: shell(dbg)["start"] == "opening", 5.0)
    dbg.send(f"gui kill {pid}")
    res.check("an opening the shell died on is owed to the next one", is_(dbg, "up", 20.0), str(shell(dbg)))
    dbg.key(ESC)
    is_(dbg, "down")
    # THE THIRD QUICK DEATH is the last it is started after by itself. Killed as
    # soon as each is there, however many that takes: the first one's death, long
    # after sign-in, may not have counted.
    for _ in range(4):
        s = poll(lambda: (lambda v: v if v["host"] or v["failures"] >= 3 else None)(shell(dbg)), 10.0)
        if not s or not s["host"]:
            break
        dbg.send(f"gui kill {s['host']}")
        poll(lambda: shell(dbg)["host"] != s["host"], 5.0)
    s = shell(dbg)
    res.check("dying three times at once, it is left alone", s["failures"] >= 3 and not s["host"], str(s))
    dbg.logs("deskshell: typed")
    dbg.logs("winclient: key")
    dbg.send("gui shell open")
    dbg.key("c", settle=False)   # nothing is there to type into yet
    res.check("...until Start is asked for, which is owed and shows", is_(dbg, "up", 20.0), str(shell(dbg)))
    res.check("what was typed meanwhile is typed into it", typed(dbg, "c"), str(dbg.logs("deskshell:", clear=False)[-3:]))
    heard = dbg.logs("winclient: keydown")
    res.check("...and not into the window under it", heard == [], str(heard))
    dbg.key(ESC)
    is_(dbg, "down")

    # --- the shell hangs
    pid = ready(dbg)["host"]
    dbg.send(f"sh kill -STOP {pid}")
    dbg.send("gui shell open")
    res.check("a stopped shell shows nothing", shell(dbg)["start"] == "opening", str(shell(dbg)))
    res.check("...and the opening is given up", is_(dbg, "down", 15.0), str(shell(dbg)))
    pixel = crop(qmp, tmp, "stopped", (cx, cy, 1, 1)).getpixel((0, 0))
    dbg.send("gui shell open")
    dbg.click(cx, cy)
    s = shell(dbg)
    now = crop(qmp, tmp, "cancelled", (cx, cy, 1, 1)).getpixel((0, 0))
    res.check("...at once by a press, which goes no further", s["start"] == "down" and now == pixel,
              f"{s} {pixel} -> {now}")
    dbg.send("gui shell open")
    dbg.key(ESC)
    res.check("...or by Esc", shell(dbg)["start"] == "down", str(shell(dbg)))
    dbg.logs("winclient: key")
    dbg.key("d")
    heard = poll(lambda: dbg.logs("winclient: keydown 100"), 5.0)
    res.check("...the keys the window's again", bool(heard), str(heard))
    dbg.send(f"sh kill -CONT {pid}")
    res.check("let go on, it shows the next one", open_start(dbg), str(shell(dbg)))
    dbg.key(ESC)
    is_(dbg, "down")

    # --- a stranger
    dbg.key("$")
    line = poll(lambda: dbg.logs("is not the shell -- ignored"), 10.0)
    res.check("a stranger asking for Start's surface is refused, and logged", bool(line), "no such line")
    res.check("...and its window is an ordinary one", dbg.wait_window("Not the shell", 10.0) is not None,
              str([w["title"] for w in dbg.windows()]))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true", help="the VM already shows the desktop")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "deskshell_test")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    res = Results()
    print("deskshell_test: checks")
    try:
        with tempfile.TemporaryDirectory() as tmp:
            run(dbg, qmp, res, tmp)
    finally:
        dbg.close()
        qmp.close()
    print(f"\ndeskshell_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print("  FAILED:", f)
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
