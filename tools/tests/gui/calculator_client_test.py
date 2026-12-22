#!/usr/bin/env python3
"""Drive the RING-3 Calculator (userland/apps/apps/calculator/) on the real desktop.

ONE END-TO-END PASS (docs/design/gui-unittest-design.md, stage 2). What a
key does to a sum, the answers, the History panel, the keyboard and a press
dragged off a button run on the HOST, in seconds
(tools/hostchecks/uitest/calc_engine_uitest.c, calculator_app_uitest.c,
sumlist_uitest.c). This keeps what needs the real stack: a ring-3 process,
its frame composited onto the screen, a click from the compositor, the
window widening for the panel, the clipboard, TWO CALCULATORS SHARING ONE
HISTORY, and that history still there after both have closed.

Widgets are found by the names in calculator.ui (`gui widgets`), and what the
display says is the app's own `calculator: shows` line -- which the host case
has tied to the pixels; the pixels here are asked only whether the buttons
are DRAWN, since a Calculator once shipped with none and every click worked.

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/calculator_client_test.py
    python3 tools/lib/vm.py stop
"""

RUNNER = {"name": "calculator", "covers": "Calculator in ring 3, its history shared and kept"}

import argparse
import os
import re
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui          # noqa: E402
from qmp_test import QMPSession             # noqa: E402
import port_guard  # noqa: E402
from harness import Results, poll  # noqa: E402

TITLE = "Calculator"
SPAWN_PATH = "/bin/wm/apps/calculator"
CTRL_H = "0x08"
HISTORY = "/home/user/.local/state/calculator/history"


class Calc:
    """The Calculator in front: its keys by name, and what it last said it shows."""

    def __init__(self, dbg):
        self.dbg = dbg
        self.text = self.sum = ""
        self.history = -1

    def read(self):
        for line in self.dbg.logs("calculator: shows", clear=True):
            m = re.search(r'shows "(.*)" sum "(.*)" history (\d+)', line)
            if m:
                self.text, self.sum, self.history = m.group(1), m.group(2), int(m.group(3))
        return self.text

    def click(self, *names):
        for n in names:
            self.dbg.click(*self.dbg.widget_center(n, TITLE))
        return self.read()

    def type(self, keys):
        for k in keys:
            self.dbg.send(f"gui key {k}")
        self.dbg.settle()
        return self.read()


def faces(dbg, qmp, tmp, res):
    from PIL import Image
    shot = os.path.abspath(os.path.join(tmp, "calc_faces.png"))
    qmp.screenshot(shot)
    win = dbg.window(TITLE)
    with Image.open(shot) as im:
        px = im.convert("RGB")

        def near_edge(name):   # inside the face, away from its centred label
            x, y = dbg.widget_center(name, TITLE)
            return px.getpixel((x - 14, y - 10))
        digit, operator, equals = (near_edge(n) for n in ("seven", "divide", "equals"))
        page = px.getpixel((win["content"]["x"] + 3, win["content"]["y"] + win["content"]["h"] // 2))
    res.check("the buttons are drawn, not just clickable", page not in (digit, operator, equals),
              f"digit {digit}, operator {operator}, = {equals}, page {page}")
    res.check("a digit, an operator and = are three different faces", len({digit, operator, equals}) == 3,
              f"{digit}, {operator}, {equals}")


def key_size(dbg):
    w = dbg.widgets(TITLE)["seven"]
    return w["w"], w["h"]


def resizing(dbg, narrow, wide, res):
    """By the content size, as a drag of the edge asks for it. Begins and ends
    with the panel open at the size `wide`."""
    chrome_w, chrome_h = narrow["w"] - narrow["content"]["w"], narrow["h"] - narrow["content"]["h"]

    def ask(w, h):
        dbg.send(f"gui resize {w} {h}")
        dbg.window_settled(TITLE)
        dbg.settle()
        win = dbg.window(TITLE)
        return win["w"] - chrome_w, win["h"] - chrome_h
    small = key_size(dbg)
    got = ask(800, 520)
    big = key_size(dbg)
    res.check("a larger window is larger keys", got == (800, 520) and big[0] > small[0] and big[1] > small[1],
              f"{got}, keys {small} -> {big}")
    dbg.key(CTRL_H, mods="ctrl")
    shut, still = dbg.window(TITLE)["w"] - chrome_w, key_size(dbg)
    dbg.key(CTRL_H, mods="ctrl")
    res.check("the panel shut gives back what it took, and takes it again",
              (shut, dbg.window(TITLE)["w"] - chrome_w) == (800 - (wide["w"] - narrow["w"]), 800), f"{shut}")
    res.check("...the keys the same size without it", still == big, f"{big} -> {still}")
    least = ask(50, 50)
    res.check("it goes no smaller than its keys, display and open panel",
              least == (wide["w"] - chrome_w, wide["h"] - chrome_h), f"{least}")


def scientific(dbg, calc, res):
    """Ctrl+2 and back in a window larger than its least: the pad's keys stay as large. In
    the guest because the functions are SaunaOS's own libm, which the host tests do not run."""
    dbg.send("gui resize 460 460")
    dbg.window_settled(TITLE)
    dbg.settle()
    win, small = dbg.window(TITLE), key_size(dbg)
    dbg.key("0x32", mods="ctrl")
    wide, big = dbg.window(TITLE), key_size(dbg)
    res.check("Ctrl+2 opens the scientific keys beside the pad, whose keys keep their size",
              wide["w"] > win["w"] and wide["h"] == win["h"] and abs(big[0] - small[0]) <= 1 and big[1] == small[1],
              f"{win['w']}x{win['h']} -> {wide['w']}x{wide['h']}, keys {small} -> {big}")
    calc.type("c")
    calc.click("root", "three", "square", "plus", "four", "square", "close", "multiply", "sin", "three", "zero", "equals")
    res.check("the root of 3\u00b2 + 4\u00b2, times sin 30, by mouse", (calc.text, calc.sum) ==
              ("2.5", "\u221a(3\u00b2 + 4\u00b2) \u00d7 sin(30) ="), f"{calc.text!r} under {calc.sum!r}")
    for keys, want in (("n10)=", "2.302585093"), ("l1000)=", "3"), ("t45)=", "1"), ("2^0.5=", "1.4142135624"),
                       ("1/10^11=", "1 \u00d7 10\u207b\u00b9\u00b9"), ("e^2=", "7.3890560989")):
        calc.type("c" + keys)
        res.check(f"{keys} is {want}", calc.text == want, f"{calc.text!r} under {calc.sum!r}")
    calc.click("second", "sin")
    calc.type("0.5)=")
    res.check("2nd makes sin its inverse", calc.text == "30", f"{calc.text!r} under {calc.sum!r}")
    dbg.key("0x31", mods="ctrl")
    after = dbg.window(TITLE)
    res.check("Ctrl+1 gives the window back its size", (after["w"], after["h"]) == (win["w"], win["h"]),
              f"{after['w']}x{after['h']}")
    calc.type("c")


def programmer(dbg, calc, res):
    """Ctrl+3: on the screen whole, a base and a bit clicked, a word through clipboardd."""
    win = dbg.window(TITLE)
    dbg.key("0x33", mods="ctrl")
    big = dbg.window(TITLE)
    screen_h = dbg.state()["screen"]["h"]
    res.check("Ctrl+3 opens Programmer, taller, its last keys on the screen",
              big["h"] > win["h"] and dbg.widget_center("equals", TITLE)[1] < screen_h - 40,
              f"{win['w']}x{win['h']} -> {big['w']}x{big['h']} at {big['y']}")
    calc.type("c")
    word = dbg.widgets(TITLE)["word"]
    x, y = dbg.widget_center("word", TITLE)
    top = y - word["h"] // 2
    dbg.click(x, top + 10)   # HEX
    dbg.key("0x1b")
    calc.type("ffff0000")
    calc.click("not")
    calc.type("=")
    res.check("ffff0000 NOT, in hex", (calc.text, calc.sum) == ("FFFF FFFF 0000 FFFF", "NOT FFFF0000 ="),
              f"{calc.text!r} under {calc.sum!r}")
    dbg.key("0x03", mods="ctrl")
    dbg.key("0x1b")
    dbg.key("0x16", mods="ctrl")
    calc.read()
    res.check("...copied as digits, and pasted", calc.text == "FFFF FFFF 0000 FFFF", repr(calc.text))
    dbg.key("0x1b")
    dbg.click(x + word["w"] // 2 - 5, y + word["h"] // 2 - 24)   # bit 0, at the right end of the low line
    calc.read()
    res.check("a click on the last bit is 1", calc.text == "1", repr(calc.text))
    calc.click("size", "size", "size")
    calc.type("+ff=")
    res.check("1 + FF in 8 bits is 0", (calc.text, calc.sum) == ("0", "1 + FF ="), f"{calc.text!r} under {calc.sum!r}")
    calc.click("size")
    dbg.key("0x1b")
    dbg.key("0x31", mods="ctrl")
    after = dbg.window(TITLE)
    res.check("Ctrl+1 gives the window back its size again", (after["w"], after["h"]) == (win["w"], win["h"]),
              f"{after['w']}x{after['h']}")


def run(dbg, qmp, tmp, res):
    dbg.tsh(f"rm -f {HISTORY}")
    win = dbg.spawn(SPAWN_PATH, TITLE)
    res.check("Calculator runs as a ring-3 process with its own window", win is not None)
    if not win:
        return
    dbg.settle()
    calc = Calc(dbg)
    calc.read()
    faces(dbg, qmp, tmp, res)

    calc.click("seven", "plus", "three", "equals")
    res.check("7 + 3 = by mouse is 10, its sum above it", (calc.text, calc.sum) == ("10", "7 + 3 ="),
              f"{calc.text!r} under {calc.sum!r}")

    dbg.key(CTRL_H, mods="ctrl")
    wide = dbg.window(TITLE)
    res.check("Ctrl+H widens the window for the History panel", wide["w"] > win["w"] and wide["h"] == win["h"],
              f"{win['w']}x{win['h']} -> {wide['w']}x{wide['h']}")

    resizing(dbg, win, wide, res)

    # The clipboard, through clipboardd: Copy takes the answer, Paste types it.
    calc.type("6*7=")
    dbg.key("0x03", mods="ctrl")
    calc.type("c")
    dbg.key("0x16", mods="ctrl")
    calc.read()
    res.check("an answer copied is an answer pasted", calc.text == "42", repr(calc.text))
    dbg.close_window(TITLE)
    res.check("it closes on request", dbg.wait_gone(TITLE))

    # A SECOND CALCULATOR: the first's sums, and the panel as it was left.
    # Then a third beside it, whose sum the second has when it comes forward.
    second = dbg.spawn(SPAWN_PATH, TITLE)
    dbg.settle()
    calc.read()
    res.check("the next Calculator has the sums and the open panel",
              calc.history == 2 and second["w"] == wide["w"], f"{calc.history} sums, {second['w']} wide")
    dbg.spawn(SPAWN_PATH, TITLE)   # answered by the first: the title is the same
    poll(lambda: sum(w["title"] == TITLE and w["first_frame"]["w"] > 0 for w in dbg.windows()) == 2, 15)
    dbg.settle()
    calc.type("8*8=")
    res.check("a second one beside it adds to the same list", calc.history == 3, f"{calc.history} sums")
    dbg.close_window(TITLE)
    dbg.settle()
    calc.read()
    calc.type("9-1=")
    res.check("the first adds after it, losing neither", calc.history == 4, f"{calc.history} sums")
    mode = dbg.tsh(f"ls -l {HISTORY}")
    res.check("the file is its owner's alone", "-rw-------" in mode, mode.strip()[:120])
    calc.click("clear_history")
    res.check("the bin empties it", calc.history == 0, f"{calc.history} sums")
    dbg.key(CTRL_H, mods="ctrl")   # the panel shut again, for whatever runs next
    scientific(dbg, calc, res)
    programmer(dbg, calc, res)
    dbg.send("gui resize 50 50")   # its least again, which the maximize below restores to
    dbg.window_settled(TITLE)
    dbg.tsh(f"rm -f {HISTORY}")
    # MAXIMIZED IS KEPT, though the app says its least size as it opens, which
    # is a second set of hints before the first frame.
    def maximize():
        w = dbg.window(TITLE)
        dbg.click(w["x"] + w["w"] - 40, w["y"] + 13)
        return dbg.window_settled(TITLE)
    big = maximize()
    dbg.close_window(TITLE)
    dbg.wait_gone(TITLE)
    dbg.spawn(SPAWN_PATH, TITLE)
    again = dbg.window_settled(TITLE)
    res.check("a maximized one opens maximized", big["w"] > 1000 and (again["w"], again["h"]) == (big["w"], big["h"]),
              f"{big['w']}x{big['h']}, then {again['w']}x{again['h']}")
    maximize()
    res.check("...and restores to its narrow size", dbg.window(TITLE)["w"] == win["w"], f"{dbg.window(TITLE)['w']}")
    dbg.close_window(TITLE)
    res.check("and it closes", dbg.wait_gone(TITLE))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)   # --instance N, or the legacy --sock/--qmp-port
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--tmp", default=tempfile.gettempdir())
    args = ap.parse_args()
    port_guard.resolve_instance(args, "calculator_client_test")

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    res = Results()
    try:
        run(dbg, qmp, args.tmp, res)
    finally:
        dbg.close()

    print(f"\ncalculator_client_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print("  FAILED:", f)
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
