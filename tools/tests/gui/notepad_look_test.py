#!/usr/bin/env python3
"""Notepad's shape (the 2026-12-23 redesign): tabs in the title bar or under
the toolbar, Edit / Split / Read, the Markdown buttons, Replace, coloured text.

1. **The tabs are the title bar's**, as the compositor reports them, an
   unsaved one marked; the File Manager's and the Browser's are the same code.
2. **A drag of a tab moves the window, a click that trembles does not** -- by
   the window's own place, with the bar's empty part as the control.
3. **More tabs than fit scroll**: the chosen one always has a rect, some of
   the others have none, bar is left to hold the window by, and the arrow at
   an end chooses the tab beyond it.
4. **Edit, Split, Read**: where the text and the page are, and that a key
   typed over the page alone changes nothing in the file.
5. **The Markdown buttons and Replace all**, read back from the saved file --
   and 12000 matches in a CRLF file, which ONE undo must give back whole.
6. **Coloured text**: a keyword's pixels against the same letters in a file
   with no language, and none of it with the option off.
7. **Options > View > Tabs: Under the toolbar** takes them out of the title
   bar and gives the row its height.

    python3 tools/tests/gui/notepad_look_test.py [--instance N] [--in-gui]
"""

RUNNER = {
    "name": "nplook",
    "covers": "Notepad's title-bar tabs (drag, overflow, option), views, Markdown buttons, Replace, colours",
}

import argparse
import hashlib
import os
import re
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui          # noqa: E402
from qmp_test import QMPSession                        # noqa: E402
import port_guard  # noqa: E402
from harness import Results, poll  # noqa: E402

NOTEPAD = "/bin/wm/apps/notepad"
CONF = "/home/user/.config/notepad.conf"
MD, C, TXT, BIG = "/var/tmp/npl.md", "/var/tmp/npl.c", "/var/tmp/npl.txt", "/var/tmp/nplbig.txt"
CTRL = {"n": "0x0e", "s": "0x13", "w": "0x17", "b": "0x02", "r": "0x12", "e": "0x05", "z": "0x1a"}
MANY = 12000   # matches in one Replace all: past what the edit history holds one by one
TAB, ENTER, ESC, DOWN = "0x09", "0x0a", "0x1b", "0xf781"


def rect(dbg, key):
    """The last `notepad: layout <key> x y w h`, content-relative."""
    for line in reversed(dbg.logs(f"notepad: layout {key} ", clear=False)):
        try:
            return [int(v) for v in line.split(f"layout {key} ", 1)[1].split()[:4]]
        except ValueError:
            continue
    return None


def value(dbg, key):
    r = rect(dbg, key)
    return r[0] if r else None


def win_of(dbg, name):
    return next((w for w in dbg.windows() if w["app_id"] == "notepad" and w["title"].startswith(name)), None)


def open_on(dbg, path):
    dbg.logs("notepad: layout", clear=True)
    dbg.send(f"gui spawn {NOTEPAD} {path}")
    name = path.rsplit("/", 1)[-1]
    w = poll(lambda: win_of(dbg, name), 15)
    poll(lambda: rect(dbg, "grid"), 10)
    dbg.settle()
    return w and win_of(dbg, name)


def close(dbg, w):
    dbg.send(f"gui close {w['z']}")
    poll(lambda: not any(x["client_pid"] == w["client_pid"] for x in dbg.windows()), 10)


def press(dbg, k, mods=""):
    dbg.send(f"gui key {k} {mods}".strip())
    dbg.settle()


def typed(dbg, text):
    for ch in text:
        dbg.send(f"gui key {ch}")
    dbg.settle()


def click(dbg, w, r):
    c = w["content"]
    dbg.send(f"gui click {c['x'] + r[0] + r[2] // 2} {c['y'] + r[1] + r[3] // 2}")
    dbg.settle()


def tabs_and_moving(dbg, res):
    w = open_on(dbg, MD)
    res.check("a file opens with its tab in the title bar, and no row of tabs in the window",
              bool(w) and [t["label"] for t in w["tabs"]] == ["npl.md"] and rect(dbg, "tabs") is None,
              f"tabs {w and w['tabs']}, row {rect(dbg, 'tabs')}")
    if not w or not w["tabs"]:
        return
    me = lambda: next(x for x in dbg.windows() if x["client_pid"] == w["client_pid"])   # noqa: E731
    press(dbg, DOWN)
    typed(dbg, "z")
    res.check("typing marks the tab unsaved", bool(poll(lambda: me()["tabs"][0]["modified"], 5)), f"{me()['tabs']}")
    press(dbg, "0x1a")   # Ctrl+Z
    res.check("...and undoing it clears the mark", bool(poll(lambda: not me()["tabs"][0]["modified"], 5)), f"{me()['tabs']}")

    def dragged(x, y, dx, dy):
        a = me()
        dbg.drag(x, y, x + dx, y + dy, steps=8)
        b = me()
        return b["x"] - a["x"], b["y"] - a["y"]

    def on_tab(i=0):
        t = me()["tabs"][i]
        return t["x"] + t["w"] // 3, t["y"] + t["h"] // 2

    n = me()["new_tab"]
    bare = (n["x"] + 3 * n["size"], n["y"] + n["size"] // 2)
    got = dragged(*bare, 60, 40)
    res.check("a drag of the bar's empty part moves the window (the control)", got == (60, 40), f"moved {got}")
    got = dragged(*on_tab(), 50, 30)
    res.check("a drag of a tab moves the window with it", got == (50, 30), f"moved {got}")
    got = dragged(*on_tab(), 2, 1)
    res.check("a click on a tab that trembles by 2 px does not", got == (0, 0), f"moved {got}")

    many = 24
    for _ in range(many):
        dbg.send(f"gui key {CTRL['n']}")
    dbg.settle()
    a = poll(lambda: (lambda x: x if len(x["tabs"]) == many + 1 else None)(me()), 10) or me()
    shown = [i for i, t in enumerate(a["tabs"]) if t["w"] > 0]
    res.check(f"{many + 1} tabs, past the 8 the title bar once held: the chosen one is in it",
              len(a["tabs"]) == many + 1 and a["active_tab"] == many and many in shown, f"{len(a['tabs'])} tabs, shown {shown}")
    res.check("...some scrolled out of it", 0 < len(shown) < many + 1, f"shown {shown}")
    btn = a["x"] + a["w"] - 3 * a["new_tab"]["size"]
    room = btn - (a["new_tab"]["x"] + a["new_tab"]["size"])
    res.check("...and bar left before the buttons to hold the window by", room >= a["new_tab"]["size"], f"{room} px")
    t0 = a["tabs"][shown[0]]
    dbg.send(f"gui click {t0['x'] - 2 - t0['close']['size'] // 2} {t0['y'] + t0['h'] // 2}")
    b = poll(lambda: (lambda x: x if x["active_tab"] == shown[0] - 1 else None)(me()), 5) or me()
    res.check("the arrow at the left end chooses the tab beyond it, now in the bar",
              b["active_tab"] == shown[0] - 1 and b["tabs"][shown[0] - 1]["w"] > 0, f"active {b['active_tab']}, was {shown[0]}")
    for _ in range(many):
        dbg.send(f"gui key {CTRL['w']}")
    dbg.settle()
    res.check("closing them leaves the file's", bool(poll(lambda: [t["label"] for t in me()["tabs"]] in (["npl.md"], ["Untitled"]), 10)),
              f"{[t['label'] for t in me()['tabs']]}")
    close(dbg, me())


def views_and_buttons(dbg, res):
    w = open_on(dbg, MD)
    if not w:
        res.check("the Markdown file opens again", False)
        return
    text, page = rect(dbg, "text"), rect(dbg, "markdown")
    res.check("Markdown opens Split: the text, then the page beside it",
              value(dbg, "mode") == 1 and page and page[0] >= text[0] + text[2], f"text {text} page {page}")
    seg = rect(dbg, "view")
    slots = [rect(dbg, f"toolbar.view.slot {i}") or rect(dbg, f"view.slot {i}") for i in range(3)]
    res.check("the switch reports its three segments", all(slots), f"{slots} {seg}")
    if not all(slots):
        return
    dbg.logs("notepad: layout", clear=True)
    click(dbg, w, slots[2])
    page = rect(dbg, "markdown")
    res.check("Read: the page has the window's width", value(dbg, "mode") == 2 and page and page[2] == w["content"]["w"], f"page {page}")
    typed(dbg, "qqq")
    dbg.logs("notepad: layout", clear=True)
    click(dbg, w, slots[0])
    res.check("Edit: the text alone", value(dbg, "mode") == 0 and rect(dbg, "markdown") is None and rect(dbg, "text")[2] > text[2],
              f"text {rect(dbg, 'text')}")

    # "# Title", "", "keep bold here", "one", "two", "one"
    press(dbg, DOWN)
    press(dbg, DOWN)
    press(dbg, "0xf786")          # Home, on "keep"
    press(dbg, CTRL["b"], "ctrl")
    press(dbg, CTRL["r"], "ctrl")
    typed(dbg, "one")
    press(dbg, TAB)
    typed(dbg, "three")
    press(dbg, ENTER, "alt")
    res.check("Replace all says how many", bool(poll(lambda: dbg.logs("notepad: replaced 2", clear=False), 5)),
              f"{dbg.logs('notepad: replaced', clear=False)[-2:]}")
    press(dbg, ESC)
    press(dbg, CTRL["s"])
    want = ["# Title", "", "**keep** bold here", "three", "two", "three"]
    read = lambda: [ln.rstrip("\r") for ln in (dbg.send(f"sh cat {MD}") or "").split("\n")]   # noqa: E731
    got = poll(lambda: (lambda g: g if g[:len(want)] == want else None)(read()), 8) or read()
    res.check("the file: the word at the caret bold, both matches replaced, nothing typed while reading",
              got[:len(want)] == want, f"{got}")
    close(dbg, w)


def replace_many(dbg, res):
    """A change bigger than the history, taken back whole; and Read's guard."""
    total = lambda: next(iter(re.findall(r"[0-9a-f]{64}", dbg.send(f"sh sum -a sha256 {BIG}") or "")), None)   # noqa: E731
    line = "one x\r\n"
    want = {n: hashlib.sha256((line.replace("one", n) * MANY).encode()).hexdigest() for n in ("one", "three")}
    dbg.as_user(f"printf 'one x\\r\\n' > /tmp/b0")
    for i in range(3):   # ten times as many lines each time; the console takes a short line only
        dbg.as_user(f"cat {' '.join([f'/tmp/b{i}'] * 10)} > /tmp/b{i + 1}")
    for how in (">", ">>"):
        dbg.as_user(f"cat {' '.join(['/tmp/b3'] * (MANY // 2000))} {how} {BIG}")
    if total() != want["one"]:
        res.check("the fixture is a CRLF file of one line many times", False, f"{total()} {dbg.send(f'sh head -n 2 {BIG}')!r}")
        return
    w = open_on(dbg, BIG)
    press(dbg, CTRL["r"], "ctrl")
    typed(dbg, "one")
    press(dbg, TAB)
    typed(dbg, "three")
    press(dbg, ENTER, "alt")
    res.check(f"Replace all of {MANY} matches", bool(poll(lambda: dbg.logs(f"notepad: replaced {MANY}", clear=False), 20)),
              f"{dbg.logs('notepad: replaced', clear=False)[-1:]}")
    press(dbg, ESC)
    press(dbg, CTRL["s"])
    res.check("...every one, and nothing else in the file", bool(poll(lambda: total() == want["three"], 10)), f"{total()}")
    press(dbg, CTRL["z"])
    press(dbg, CTRL["s"])
    res.check("...and ONE undo gives the whole file back", bool(poll(lambda: total() == want["one"], 10)), f"{total()}")
    if w:
        close(dbg, w)


def ink(dbg, qmp, tmp, w, name):
    """How many of the first six cells' pixels are coloured rather than grey."""
    from PIL import Image
    g = rect(dbg, "grid")
    qmp.goto(dbg.state()["screen"]["w"] - 2, 2)   # the I-beam off the text
    dbg.settle()
    im = Image.open(qmp.screenshot(os.path.join(tmp, name))).convert("RGB")
    c = w["content"]
    x0, y0 = c["x"] + g[0] + 2, c["y"] + g[1] + g[3]   # line 2: the caret's line is tinted
    px = [im.getpixel((x, y)) for x in range(x0, x0 + 6 * g[2]) for y in range(y0, y0 + g[3])]
    return sum(max(p) - min(p) > 60 for p in px), sum(max(p) < 110 for p in px)


def colours_and_option(dbg, qmp, tmp, res):
    seen = {}
    for tag, path, conf in (("C", C, ""), ("text", TXT, ""), ("off", C, "colours=off")):
        dbg.as_user(f"printf '{conf}\\n' > {CONF}")
        w = open_on(dbg, path)
        if not w:
            res.check(f"{path} opens", False)
            return
        seen[tag] = ink(dbg, qmp, tmp, w, f"npl_{tag}.png")
        close(dbg, w)
    res.check("a C keyword is drawn in colour", seen["C"][0] > 40, f"coloured, dark pixels: {seen}")
    res.check("...the same word in a .txt is not, though it is drawn", seen["text"][0] == 0 and seen["text"][1] > 40, f"{seen}")
    res.check("...nor in the C file with the option off", seen["off"] == seen["text"], f"{seen}")

    dbg.as_user(f"printf 'tabs=toolbar\\n' > {CONF}")
    w = open_on(dbg, MD)
    row, bar, text = rect(dbg, "tabs"), rect(dbg, "toolbar"), rect(dbg, "text")
    res.check("Tabs: Under the toolbar puts the row there, the title bar back to the file's name",
              bool(w and row and bar and text) and not w["tabs"] and w["title"] == "npl.md - Notepad"
              and row[1] == bar[1] + bar[3] and text[1] == row[1] + row[3], f"row {row} bar {bar} text {text}, {w and w['tabs']}")
    if w:
        close(dbg, w)


def run(dbg, qmp, tmp, res):
    dbg.send(f"sh rm {CONF}")
    dbg.as_user(f"printf '# Title\\n\\nkeep bold here\\none\\ntwo\\none\\n' > {MD}")
    dbg.as_user(f"printf 'int a;\\nreturn;\\n' > {C}")
    dbg.as_user(f"cp {C} {TXT}")
    tabs_and_moving(dbg, res)
    views_and_buttons(dbg, res)
    replace_many(dbg, res)
    colours_and_option(dbg, qmp, tmp, res)
    dbg.send(f"sh rm {CONF}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true", help="the VM already shows the desktop")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "notepad_look_test")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    res = Results()
    print("notepad_look_test: checks")
    try:
        with tempfile.TemporaryDirectory(prefix="nplook-") as tmp:
            run(dbg, qmp, tmp, res)
    finally:
        dbg.close()
        qmp.close()
    print(f"\nnotepad_look_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print("  FAILED:", f)
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
