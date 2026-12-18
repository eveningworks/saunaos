#!/usr/bin/env python3
"""Clipboard history (Super+V): the emoji panel's Clipboard tab lists the copies and pastes the one picked.

WHY THIS EXISTS. The history is three processes' work: clipboardd keeps each copy (userland/services/clipboardd/
history.c), the compositor lists the summaries on the panel's Clipboard tab (toywm's clip_history.c and
emoji_picker.c, ui/uui_cliplist), and a pick is a restore in clipboardd followed by WIN_EV_PASTE, which the APP's
toolkit turns into its own paste key. clipboardd's half has cliphist_test (usertest); this is the rest, end to end.
A panel that lists nothing, a pick that restores but never pastes, or a paste sent as Ctrl+V to the Terminal (which
types 0x16) each fail a check here.

THE CHECKS, over Notepad, three lines typed and copied in turn:
  1. Super+V opens the panel on its Clipboard tab, the three copies listed newest first and named "Notepad";
  2. the focused row draws its text and its two buttons (pixels, inside their rects);
  3. Down twice then Enter pastes the OLDEST of the three into Notepad -- the panel closes and the saved file gains
     it -- and it is the top of the list, listed once, when the panel opens again;
  4. typing "beta" narrows the list to the one copy holding it; Esc closes;
  5. a click on the focused row's Pin button pins it; a click on another row's Remove button removes that one;
  6. over the Terminal, picking the copied `echo ... > FILE` line and pressing Enter runs it: the file appears, which
     only a paste through the Terminal's own Ctrl+Shift+V can do;
  7. the Image Viewer's Copy is listed as a picture with a thumbnail, which its row draws.

  python3 tools/tests/gui/clipboard_history_test.py [--instance N]
"""

RUNNER = {
    "covers": "clipboard history (Super+V): the Clipboard tab's list, a pick pasted into Notepad and the Terminal "
              "through the app's own paste key, search, Pin and Remove, a picture's thumbnail",
}

import argparse
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results, poll               # noqa: E402

PATH = "/tmp/cliphist.txt"
OUT = "/tmp/cliphist-term.txt"
PICTURE = "/usr/share/wallpapers/tide.jpg"
LINES = ["first copy alpha", "second copy beta", f"echo cliphist-term > {OUT}"]
K_ENTER, K_ESC, K_DOWN, K_HOME, K_END = "0x0a", "0x1b", "0xf781", "0xf786", "0xf787"
K_SAVE, K_COPY, K_ALL = "0x13", "0x03", "0x01"


def panel(dbg):
    return dbg.json("gui emoji --json")


def rows(j):
    return (j.get("history") or {}).get("rows") or []


def read_file(dbg, path):
    out = dbg.send(f"readfile {path}")
    m = re.search(r"<<<FILE (-?\d+)\n(.*)\n>>>END", out, re.S)
    return m.group(2) if m and int(m.group(1)) >= 0 else None


def np_title(path):
    """Notepad's title for a clean document (ui/uui_document.h): the
    file's name, then " - Notepad"."""
    return path.rsplit("/", 1)[-1] + " - Notepad"



def typed(dbg, text):
    for ch in text:
        dbg.key("0x20" if ch == " " else ch, settle=False)   # `gui key  ` would send nothing
    dbg.settle()


def ink(qmp, path, rect):
    """Pixels in `rect` unlike its top-left one: something drawn there."""
    from PIL import Image
    qmp.screenshot(path)
    x, y, w, h = rect
    im = Image.open(path).convert("RGB").crop((x, y, x + w, y + h))
    px = list(im.get_flattened_data()) if hasattr(im, 'get_flattened_data') else list(im.getdata())
    return sum(1 for p in px if p != px[0])


def copy_lines(dbg):
    """Each line typed over the whole document and copied (Ctrl+A, Ctrl+C), in turn; the caret then left at the
    end, so a paste adds rather than replaces."""
    for line in LINES:
        dbg.key(K_ALL, mods="ctrl")
        typed(dbg, line)
        dbg.key(K_ALL, mods="ctrl")
        dbg.key(K_COPY, mods="ctrl")
    dbg.key(K_END, mods="ctrl")


def notepad_part(dbg, qmp, res, tmp):
    res.check(f"{PATH} is written", dbg.write_lines(PATH, ["x"]))
    dbg.send(f"gui spawn /bin/wm/apps/notepad {PATH}")
    win = dbg.window_settled(np_title(PATH))
    if not res.check("Notepad opens", win is not None):
        return
    copy_lines(dbg)

    # 1. Opened on the Clipboard tab, newest first.
    dbg.key("v", mods="super")
    j = poll(lambda: (lambda p: p if p["open"] and len(rows(p)) >= 3 else None)(panel(dbg)), 10, 0.3) or panel(dbg)
    res.check("Super+V opens the panel on its Clipboard tab", j["open"] and j["tab"] == "Clipboard",
              f"open {j['open']} tab {j['tab']}")
    got = [r["text"] for r in rows(j)[:3]]
    res.check("the three copies are listed, newest first", got == LINES[::-1], str(got))
    res.check("...each named by the program it came from",
              all(r["meta"].startswith("Notepad") for r in rows(j)[:3]), str([r["meta"] for r in rows(j)[:3]]))

    # 2. The focused row draws, and so do its buttons.
    lst = j.get("list") or {}
    r0 = (lst.get("rows") or [{}])[0]
    res.check("the focused row draws its text",
              bool(r0) and ink(qmp, os.path.join(tmp, "row.png"), (r0["x"] + 40, r0["y"] + 4, r0["w"] // 2,
                                                                    r0["h"] - 8)) > 50, str(r0))
    for name in ("pin", "remove"):
        b = lst.get(name)
        res.check(f"...and its {name.capitalize()} button",
                  bool(b) and ink(qmp, os.path.join(tmp, "btn.png"), (b["x"] + 4, b["y"] + 4, b["w"] - 8,
                                                                      b["h"] - 8)) > 10, str(b))

    # 3. Down, Down, Enter: the oldest pasted.
    dbg.logs("cliphist: pasted", clear=True)
    dbg.key(K_DOWN)
    dbg.key(K_DOWN)
    dbg.key(K_ENTER)
    res.check("Enter pastes and closes the panel", not panel(dbg)["open"])
    pasted = poll(lambda: dbg.logs("cliphist: pasted", clear=False), 10, 0.3)
    res.check("the compositor restored the entry and asked Notepad to paste", bool(pasted), str(pasted))
    dbg.key(K_SAVE, mods="ctrl")
    # ADDED, wherever the caret was: the document held only the last line.
    text = poll(lambda: (lambda t: t if t and t.count(LINES[0]) == 1 and t.count(LINES[2]) == 1 and
                         len(t.rstrip("\n")) == len(LINES[0]) + len(LINES[2]) else None)(read_file(dbg, PATH)),
                10, 0.5)
    res.check("the saved file gained the oldest copy, pasted beside the last line", text is not None,
              repr(read_file(dbg, PATH)))
    dbg.key("v", mods="super")
    j = panel(dbg)
    res.check("...and it is the newest now, listed once",
              [r["text"] for r in rows(j)].count(LINES[0]) == 1 and rows(j)[0]["text"] == LINES[0],
              str([r["text"] for r in rows(j)[:4]]))

    # 4. Search.
    typed(dbg, "beta")
    j = panel(dbg)
    res.check("typing narrows the list to the copy that matches",
              j["query"] == "beta" and [r["text"] for r in rows(j)] == [LINES[1]],
              f"query {j['query']!r} rows {[r['text'] for r in rows(j)]}")
    dbg.key(K_ESC)
    res.check("Esc closes it", not panel(dbg)["open"])

    # 5. Pin the focused row; remove the second by its own button.
    dbg.key("v", mods="super")
    j = panel(dbg)
    b = (j.get("list") or {}).get("pin")
    was = rows(j)[0]["pinned"] if rows(j) else None   # pinned already on an image a run left behind
    if b:
        dbg.click(b["x"] + b["w"] // 2, b["y"] + b["h"] // 2)
    j = panel(dbg)
    res.check("a click on Pin pins the row (or unpins a pinned one), the panel staying up",
              j["open"] and rows(j) and was is not None and rows(j)[0]["pinned"] == 1 - was, f"was {was}, {rows(j)[:1]}")
    lr = (j.get("list") or {}).get("rows") or []
    rm = (j.get("list") or {}).get("remove") or {}
    # THE THIRD ROW'S Remove (the second is the Terminal's echo line): the
    # focused row's, two rows down -- a click is where the pointer is.
    second = rows(j)[2]["text"] if len(rows(j)) > 2 else None
    if len(lr) > 2 and rm:
        dbg.click(rm["x"] + rm["w"] // 2, rm["y"] + lr[2]["y"] - lr[0]["y"] + rm["h"] // 2)
    j = panel(dbg)
    res.check("a click on another row's Remove removes that one",
              second is not None and second not in [r["text"] for r in rows(j)],
              f"removed {second!r}, left {[r['text'] for r in rows(j)[:4]]}")
    dbg.key(K_ESC)
    dbg.close_window(np_title(PATH))


def terminal_part(dbg, qmp, res):
    dbg.send(f"sh rm -f {OUT}")
    dbg.send("gui spawn /bin/wm/apps/uterm")
    win = poll(lambda: dbg.window_settled("Terminal"), 15, 0.3)
    if not res.check("the Terminal opens", win is not None):
        return
    dbg.settle()
    dbg.key("v", mods="super")
    j = panel(dbg)
    texts = [r["text"] for r in rows(j)]
    idx = texts.index(LINES[2]) if LINES[2] in texts else -1
    res.check("the echo line is in the list", idx >= 0, str(texts[:5]))
    for _ in range(max(idx, 0)):
        dbg.key(K_DOWN)
    dbg.key(K_ENTER)
    dbg.settle()
    dbg.key(K_ENTER)   # run it
    made = poll(lambda: read_file(dbg, OUT), 10, 0.5)
    res.check("picked in the Terminal, it pastes through Ctrl+Shift+V and runs: the file appears",
              made is not None and "cliphist-term" in made, repr(made))
    dbg.close_window("Terminal")


def picture_part(dbg, qmp, res, tmp):
    """The Image Viewer's Copy puts a PICTURE on the clipboard: listed with a thumbnail, decoded by the compositor
    through the QOI decoder alone, and drawn."""
    dbg.logs("imgview: shown", clear=True)
    dbg.send(f"gui spawn /bin/wm/apps/imgview {PICTURE}")
    shown = poll(lambda: dbg.logs("imgview: shown", clear=False), 30, 0.5)
    if not res.check("the Image Viewer shows a picture", bool(shown)):
        return
    dbg.key(K_COPY, mods="ctrl")
    dbg.key("v", mods="super")
    j = poll(lambda: (lambda p: p if rows(p) and rows(p)[0]["kind"] == 2 else None)(panel(dbg)), 10, 0.3) or panel(dbg)
    top = rows(j)[0] if rows(j) else {}
    res.check("a copied picture is listed first, as a picture, with a thumbnail",
              top.get("kind") == 2 and top.get("thumb") == 1, str(top))
    r0 = ((j.get("list") or {}).get("rows") or [{}])[0]
    # THE THUMBNAIL FILLS ITS RECT, after the kind's icon; text there -- what a row with no thumbnail draws in its
    # place -- leaves most of it the row's ground. So: the share of pixels unlike the ground, which is read left of
    # the icon. (A count of colours could not tell: anti-aliased text has hundreds.)
    covered = 0.0
    if r0:
        from PIL import Image
        path = os.path.join(tmp, "thumb.png")
        qmp.screenshot(path)
        im = Image.open(path).convert("RGB")
        ground = im.getpixel((r0["x"] + 6, r0["y"] + r0["h"] // 2))
        box = (r0["x"] + 40, r0["y"] + 10, r0["x"] + 90, r0["y"] + r0["h"] - 10)
        px = list(im.crop(box).getdata())
        far = sum(1 for p in px if sum(abs(a - b) for a, b in zip(p, ground)) > 40)
        covered = far / max(len(px), 1)
    res.check("...and its row draws the thumbnail", covered > 0.7,
              f"{covered:.0%} of the thumbnail's place is not the row's ground")
    dbg.key(K_ESC)
    dbg.close_window(PICTURE.rsplit("/", 1)[-1])


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "clipboard_history_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    print("clipboard history: Super+V over Notepad and the Terminal")
    import tempfile
    with tempfile.TemporaryDirectory() as tmp:
        try:
            notepad_part(dbg, qmp, res, tmp)
            terminal_part(dbg, qmp, res)
            picture_part(dbg, qmp, res, tmp)
        finally:
            dbg.close()
    return res.finish("clipboard_history_test")


if __name__ == "__main__":
    sys.exit(main())
