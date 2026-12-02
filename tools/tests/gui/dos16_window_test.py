#!/usr/bin/env python3
"""A DOS program in w16's window (docs/design/dos-design.md, stage 0), checked by pixel.

The programs are the project's own NASM samples (userland/utils/w16/samples/dos/,
assembled at seed time into /usr/share/w16/dos), so nothing foreign is involved.

1. **hello.com's screen, dot for dot**: at scale 1 (the program's own
   setting), the window's 720x400 text screen equals the screen rendered here
   from the font itself (userland/utils/w16/vgafont16.c) with the rows the
   program prints -- grey on black, 9-dot cells, the cursor's underline on the
   row below -- so a misplaced cell, a wrong glyph, a lost ninth dot or a
   screen at the wrong scale all differ. The pointer is parked off the window.
2. **The end is told**: the program ends at once, and the status bar's Run
   again and Close appear (they are hidden while it runs).
3. **An MZ program with a command tail**: helloexe.exe, run as
   `w16 helloexe.exe one two`, prints through its relocated data segment and
   a far call, then the tail from its PSP -- the screen equals "Tail: one two"
   and the rest, dot for dot.
4. **Run again and Close**: Run again runs the program afresh -- w16 logs its
   second end, `(run 2)` -- and it ends with the same screen; Close shuts the
   window and w16 with it.

The headless half -- real mode, the loader, INT 21h, the fuzz -- is
tools/hostchecks/dos16_hostcheck.py.
"""

RUNNER = {"name": "dos16_window",
          "covers": "a DOS program's window in w16: the text screen by pixel, the end, Run again, Close"}

import argparse
import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui          # noqa: E402
from qmp_test import QMPSession                        # noqa: E402
import port_guard  # noqa: E402
from harness import Results, poll  # noqa: E402
from dos16_hostcheck import font  # noqa: E402

DIR = "/usr/share/w16/dos"
CONF = "/home/user/.config/win16/usr_share_w16_dos_{}.conf"
W, H = 720, 400
GREY, BLACK = (170, 170, 170), (0, 0, 0)


def expected(rows, cursor):
    """The text screen as vga16.c draws a grey-on-black one at its first frame: the cursor lit."""
    from PIL import Image
    g = font()
    im = Image.new("RGB", (W, H), BLACK)
    px = im.load()
    for r, text in enumerate(rows):
        for c, ch in enumerate(text.encode("cp437")):
            for y in range(16):
                bits = g[ch][y]
                for x in range(8):
                    if bits >> (7 - x) & 1:
                        px[c * 9 + x, r * 16 + y] = GREY
                if 0xC0 <= ch <= 0xDF and bits & 1:
                    px[c * 9 + 8, r * 16 + y] = GREY
    cr, cc = cursor
    for y in (13, 14):
        for x in range(9):
            px[cc * 9 + x, cr * 16 + y] = GREY
    return im


def screen_of(dbg, qmp, win, tmp, name):
    from PIL import Image
    path = os.path.join(tmp, f"dos16_{name}.png")
    qmp.screenshot(path)
    c = win["content"]
    with Image.open(path) as im:
        return im.convert("RGB").crop((c["x"], c["y"], c["x"] + W, c["y"] + H))


def differs(a, b):
    """How many pixels differ, and the first one."""
    pa, pb = a.load(), b.load()
    n, first = 0, None
    for y in range(H):
        for x in range(W):
            if pa[x, y] != pb[x, y]:
                n += 1
                first = first or (x, y, pa[x, y], pb[x, y])
    return n, first


def run_one(dbg, qmp, res, tmp, prog, args, rows, cursor):
    dbg.as_user(f"printf 'scale=1\\n' > {CONF.format(prog)}")
    title = prog.upper() + " - DOS"
    win = dbg.spawn(f"/bin/w16 {DIR}/{prog}{(' ' + args) if args else ''}", title)
    res.check(f"{prog} opens its window ({title})", win is not None, "no window")
    if not win:
        return None
    c = win["content"]
    res.check(f"{prog}: the window holds the 720x400 screen at scale 1", c["w"] == W and c["h"] > H,
              f"content {c['w']}x{c['h']}")
    ended = poll(lambda: "close" in dbg.widgets(title), 10)
    res.check(f"{prog}: its end shows Run again and Close", ended and "again" in dbg.widgets(title),
              f"widgets {sorted(dbg.widgets(title))}")
    dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
    dbg.settle()
    n, first = differs(screen_of(dbg, qmp, win, tmp, prog), expected(rows, cursor))
    res.check(f"{prog}: the screen equals the font's rendering of {rows[-1]!r}, dot for dot", n == 0,
              f"{n} pixels differ, first {first}")
    return win, title


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--logs", default=None)
    ap.add_argument("--tmp", default=tempfile.gettempdir(), help="where screendumps go")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "dos16_window_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    dbg.as_user("mkdir -p /home/user/.config/win16")
    try:
        run_one(dbg, qmp, res, args.tmp, "hello.com", "",
                ["Hello from DOS on SaunaOS!", "This is DOS 5.00!"], (2, 0))
        got = run_one(dbg, qmp, res, args.tmp, "helloexe.exe", "one two",
                      ["Hello from an MZ program!", "A far call through a relocation.", "Tail: one two"], (3, 0))
        if got:
            win, title = got
            dbg.logs("HELLOEXE.EXE ended", clear=True)
            x, y = dbg.widget_center("again", title)
            qmp.click_at(x, y)
            again = poll(lambda: [ln for ln in dbg.logs("HELLOEXE.EXE ended", clear=False) if "(run 2)" in ln], 10)
            # It ends again within a few milliseconds, so the hidden buttons are no signal: its second end is.
            ended = poll(lambda: "close" in dbg.widgets(title), 10)
            dbg.warp_cursor(qmp, win["content"]["x"] + win["content"]["w"] + 40, max(win["content"]["y"] - 60, 5))
            dbg.settle()
            n, first = differs(screen_of(dbg, qmp, dbg.window(title), args.tmp, "again"),
                               expected(["Hello from an MZ program!", "A far call through a relocation.",
                                         "Tail: one two"], (3, 0)))
            res.check("Run again runs the program afresh (its second end is logged) and ends with the same screen",
                      bool(again) and ended and n == 0, f"logged {again}, ended {ended}, {n} pixels differ, first {first}")
            x, y = dbg.widget_center("close", title)
            qmp.click_at(x, y)
            res.check("Close shuts the window", poll(lambda: dbg.window(title) is None, 10), "still open")
        for p in ("hello.com", "helloexe.exe"):
            dbg.as_user(f"rm -f {CONF.format(p)}")
            dbg.close_window(p.upper() + " - DOS")
    finally:
        dbg.close()
    print(f"\ndos16_window_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print(f"  FAILED: {f}")
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
