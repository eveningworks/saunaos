#!/usr/bin/env python3
"""A DOS program in w16's window (docs/design/dos-design.md, stages 0, 1 and 1b), checked by pixel.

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
5. **Keys reach the program**: keys.com is typed into through QEMU's own
   keyboard -- `ada`, Enter, `x`, F1, Esc -- so each key takes the whole path:
   the i8042, the kernel, the compositor's keys by position, w16's queue, the
   machine's 8042 and INT 9, and INT 21h 0Ah's line or INT 16h. The screen
   must equal the font's rendering of the echoed name, each key's scan code
   and character, and "Bye.", dot for dot, and the program must END (Esc
   reached it), not merely show text.
6. **The DOS prompt** (`w16 --prompt`, the Start menu's DOS Prompt): typed
   `hello` runs hello.com from the prompt's folder, and the screen equals the
   banner, the command, its output and the next prompt, dot for dot; while
   keys.com waits for a name the title names it (`KEYS - DOS Prompt`) and goes
   back to `DOS Prompt` when it ends; `exit` closes the window.
7. **KEYB with a real layout**: at the prompt, `keyb fi` loads SaunaOS's
   Finnish layout through keyb16.c, and the keys at US ; ' [ -- then the
   dead diaeresis and a, then AltGr+2 -- echo o-umlaut, a-umlaut, a-ring,
   a-umlaut and @ in code page 437, dot for dot: the whole chain from the
   layout file to the BIOS's buffer, which the host check fakes. Then Up
   recalls the line (DOSKEY) and runs it again.
8. **The File Manager's Open** (`open FILE`, uopen as the File Manager
   calls it): helloexe.exe goes through Retro Launcher, which runs it at
   once because `w16 --check` says `dos`; hello.com through the hidden DOS
   entry -- each opens its DOS window and ends. A broken version (the card,
   or "nothing opens") opens no such window.
9. **Graphics** (stage 2): vgademo.com sets mode 13h -- the window grows
   to the 640x480 4:3 picture (G3) -- and swatches of its 16x16 palette grid
   are the VGA's default DAC colours where 320x200 lands at 4:3 (x2, x2.4),
   the status bar unchanged below; a key sets mode 12h, whose 16 bars --
   written through the latches with write mode 2 -- are the EGA colours,
   pixel for pixel; a key sets text mode again, the window shrinks back to
   720x400 and the screen equals the font's "VGA demo done.". A card that
   drew nothing, a wrong palette, a squashed picture or a window that never
   resized each fail a different check.
10. **A 32-bit DOS program** (stage 4): dpmidemo.com switches to protected
   mode through w16's DPMI host, makes a flat 32-bit segment and fills mode
   X -- unchained, its four planes behind the latches -- with 16 bands by
   plain MOV stores, which run translated: each band's middle is its default
   DAC colour at 4:3 (a JIT that wrote past the VGA's window into the arena
   leaves the picture black); a key, text mode, and "DPMI demo done." printed
   through INT 21h from protected mode, dot for dot.
11. **The mouse** (mouse16.c, seamless): mousedemo.com shows the driver's
   cursor; the REAL pointer parked over cell (40,12) makes its top row read
   "column 40, row 12" dot for dot, the compositor draws NO pointer there
   (the shape is none and the pixels where its arrow would be are the black
   screen) while that cell is the driver's inverted one, and a click through
   QEMU's PS/2 mouse is counted. Ctrl+F10 locks the pointer: QEMU's relative
   motion moves the DOS mouse to a higher column while the real pointer stays
   put; Ctrl+F10 again lets go and puts the real pointer where the DOS mouse
   is -- the top row then names the cell under it. Esc ends the program and
   the pointer is drawn again.
12. **VESA** (vbe16.c, V1): vbedemo.com sets 103h -- the window takes the
   800x600 picture at its own size, not G3's 640x480 box -- and its 16x16
   grid's swatches, drawn through the 64 KiB bank, are the VGA's default DAC
   colours where 1:1 puts them, a grid gap black; a key sets 117h, 1024x768 in
   65,536 colours, which the 720-line test screen cannot hold -- the picture
   shrinks to fit at 4:3 -- the window, grown from the text window's place,
   moved up by toywm to stay above the taskbar -- its red, green and blue
   ramps' brightest steps where that scale puts them; a key ends it in text, the window 720x400 again and
   "VESA demo done." dot for dot.
13. **Fullscreen**: vgademo.com in mode 13h, then Alt+Enter through QEMU's
   keyboard -- the window is fullscreen, the program still in 13h (it heard no
   Enter), its swatches where 4:3 fitted to the screen puts them, black at
   the sides -- and the choice is kept in the program's own file. Alt+Enter
   again: the window back to the 640x480 picture over its bar, the file saying
   off. The window menu (Alt+Space) offers Fullscreen for this fixed-size
   window and Exit Fullscreen leaves it. Then `dos_fit=whole` with
   `dos_fullscreen=on`: the program opens fullscreen, its 200 lines a whole
   number of the screen's each, the 4:3 width from that; the "Alt+Enter
   leaves full screen" hint is drawn above the picture and gone seconds later.
14. **The "Run with HIMEM only" offer**: noemm.com opens EMMXXXX0 under the default EMM386 and quits
   saying so. The DOS window then has its offer strip OVER THE PICTURE'S BOTTOM -- its rect ends where
   the picture does, its tint drawn there (the picture above it black), the window's size what it is
   without it -- and the last-run record says `refused emm386`. The strip's ? opens "About HIMEM
   only", Esc closes it; its x hides the strip (black there again, the size unchanged); Run again
   brings it back, and its action runs the program again under HIMEM only: the screen's top row is
   the program's "No EMM386 here" (it found no EMS), the bar says HIMEM only is kept, the program's
   settings file says `dos_manager=himem`, and a key ends it with no offer.

The headless half -- real mode, the loader, INT 21h, the fuzz -- is
tools/hostchecks/dos16_hostcheck.py.
"""

RUNNER = {"name": "dos16_window",
          "covers": "the Run with HIMEM only offer (the strip over the picture, ?, x, the action, the record), "
                    "a DOS program's window in w16: the text screen by pixel, the end, Run again, Close, typing, "
                    "the DOS prompt, KEYB with a real layout, opening DOS files from the File Manager, "
                    "VGA graphics at 4:3, a 32-bit DPMI program drawing mode X, the mouse (seamless, Ctrl+F10's lock), "
                          "VESA's SVGA modes at their own size and shrunk to fit, fullscreen (Alt+Enter, the window "
                          "menu, fit and whole steps, kept per program)"}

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
    """The text screen as vga16.c draws a grey-on-black one at its first frame: the cursor lit (None: off)."""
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
    cr, cc = cursor or (0, 0)
    for y in ((13, 14) if cursor else ()):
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
    for y in range(min(a.size[1], b.size[1])):
        for x in range(min(a.size[0], b.size[0])):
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


def typing(dbg, qmp, res, tmp):
    prog, title = "keys.com", "KEYS.COM - DOS"
    dbg.as_user(f"printf 'scale=1\\n' > {CONF.format(prog)}")
    win = dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)
    res.check(f"{prog} opens its window", win is not None, "no window")
    if not win:
        return
    c = win["content"]
    dbg.settle()
    for k in ("a", "d", "a", "ret", "x", "f1", "esc"):   # the BIOS's buffer holds them until the program asks
        qmp.send_key(k)
    ended = poll(lambda: "close" in dbg.widgets(title), 10)
    res.check("keys.com ends once Esc reaches it through the window (Run again and Close appear)", ended,
              f"widgets {sorted(dbg.widgets(title))}")
    dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
    dbg.settle()
    rows = ["What is your name? ada", "Hello, ada!", "Press keys; Esc ends.", "Key 2D78 x", "Key 3B00", "Bye."]
    n, first = differs(screen_of(dbg, qmp, win, tmp, "keys"), expected(rows, (6, 0)))
    res.check("the typed name, each key's scan code and character, and the end, dot for dot", n == 0,
              f"{n} pixels differ, first {first}")


def typed(qmp, text):
    for ch in text:
        qmp.send_key({"\r": "ret", " ": "spc"}.get(ch, ch))


def keyb(dbg, qmp, res, tmp, win, here):
    typed(qmp, "cls\r")
    typed(qmp, "keyb fi\r")
    typed(qmp, "echo ")
    for k in ("semicolon", "apostrophe", "bracket_left", "bracket_right", "a"):   # o, a umlaut, a-ring, dead diaeresis + a
        qmp.send_key(k)
    qmp.combo(["alt_r", "2"])                          # AltGr+2: @
    qmp.send_key("ret")
    qmp.send_key("up")                                 # DOSKEY: the line again
    qmp.send_key("ret")
    word = "\u00f6\u00e4\u00e5\u00e4@"
    rows = ["", here + "keyb fi", "", here + "echo " + word, word, "", here + "echo " + word, word, "", here]
    want = expected(rows, (9, len(here)))
    result = {}

    def drawn():
        dbg.settle()
        result["n"], result["first"] = differs(screen_of(dbg, qmp, win, tmp, "keyb"), want)
        return result["n"] == 0
    ok = poll(drawn, 15)
    res.check("keyb fi types the Finnish keys, a dead key and AltGr in code page 437, and Up recalls the line, "
              "dot for dot", ok, f"{result.get('n')} pixels differ, first {result.get('first')}")


def prompt(dbg, qmp, res, tmp):
    conf = CONF.format("COMMAND.COM")
    dbg.as_user(f"printf 'scale=1\\n' > {conf}")
    title = "DOS Prompt"
    win = dbg.spawn(f"/bin/w16 --prompt {DIR}", title)
    res.check("w16 --prompt opens a window titled DOS Prompt", win is not None, "no window")
    if not win:
        return
    c = win["content"]
    dbg.settle()
    typed(qmp, "hello\r")
    here = "Z:\\USR\\SHARE\\W16\\DOS>"
    rows = ["SaunaOS DOS, MS-DOS 6.22 compatible", "Type HELP for the commands, EXIT to close this window.", "",
            here + "hello", "Hello from DOS on SaunaOS!", "This is DOS 6.22!", "", here]
    want = expected(rows, (7, len(here)))
    dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
    result = {}

    def drawn():                                       # the program runs and ends within the poll
        dbg.settle()
        result["n"], result["first"] = differs(screen_of(dbg, qmp, win, tmp, "prompt"), want)
        return result["n"] == 0
    ok = poll(drawn, 15)
    res.check("typed at the prompt, hello runs and the screen is the banner, the command, its output and the "
              "next prompt, dot for dot", ok, f"{result.get('n')} pixels differ, first {result.get('first')}")
    keyb(dbg, qmp, res, tmp, win, here)
    typed(qmp, "keys\r")
    named = poll(lambda: dbg.window("KEYS - DOS Prompt") is not None, 10)
    res.check("while keys.com runs, the title names it (KEYS - DOS Prompt)", named, "title unchanged")
    typed(qmp, "a\r")
    qmp.send_key("esc")
    back = poll(lambda: dbg.window(title) is not None, 10)
    res.check("when keys.com ends, the title is DOS Prompt again", back, "title not back")
    typed(qmp, "exit\r")
    res.check("exit closes the prompt's window", poll(lambda: dbg.window(title) is None, 10), "still open")
    dbg.as_user(f"rm -f {conf}")


GW, GH = 640, 480                                      # every graphics mode's picture (dosapp16.c, G3)
# The VGA's default 256-colour DAC (documented, not read from w16): index -> RRGGBB.
DAC13 = {1: "0000aa", 4: "aa0000", 14: "ffff55", 15: "ffffff", 28: "b6b6b6", 32: "0000ff", 40: "ff0000", 255: "000000"}
EGA16 = ["000000", "0000aa", "00aa00", "00aaaa", "aa0000", "aa00aa", "aa5500", "aaaaaa",
         "555555", "5555ff", "55ff55", "55ffff", "ff5555", "ff55ff", "ffff55", "ffffff"]


def graphics(dbg, qmp, res, tmp):
    from PIL import Image
    prog, title = "vgademo.com", "VGADEMO.COM - DOS"
    dbg.as_user(f"printf 'scale=1\\n' > {CONF.format(prog)}")
    win = dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)
    res.check(f"{prog} opens its window", win is not None, "no window")
    if not win:
        return

    def content():
        w = dbg.window(title)
        return w["content"] if w else None

    grew = poll(lambda: content() and content()["w"] == GW and content()["h"] > GH, 15)
    c = content()
    res.check("mode 13h gives the window the 640x480 4:3 picture (G3), the status bar below it", grew,
              f"content {c and (c['w'], c['h'])}")
    if not grew:
        return
    dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
    path = os.path.join(tmp, "dos16_gfx.png")

    def shot():
        qmp.screenshot(path)
        with Image.open(path) as im:
            return im.convert("RGB").crop((c["x"], c["y"], c["x"] + c["w"], c["y"] + c["h"]))

    def hexat(im, x, y):
        return "%02x%02x%02x" % im.getpixel((x, y))

    def swatch(i):                                     # its centre in 320x200, where 4:3 puts it
        sx, sy = (i % 16) * 20 + 10, (i // 16) * 12 + 6
        return sx * GW // 320, sy * GH // 200

    poll(lambda: hexat(shot(), *swatch(15)) == "ffffff", 15)
    im = shot()
    bad = [f"{i} at {swatch(i)} is {hexat(im, *swatch(i))}, not {want}" for i, want in DAC13.items()
           if hexat(im, *swatch(i)) != want]
    bar = hexat(im, 4, GH + 10)
    res.check("mode 13h's grid: each swatch the VGA's default colour at its 4:3 place, the status bar intact",
              not bad and bar not in ("000000",), "; ".join(bad[:4]) + f"; bar {bar}")
    qmp.send_key("x")
    poll(lambda: hexat(shot(), 4 * 40 + 20, 240) == EGA16[4], 15)
    im = shot()
    bad = [f"bar {i} is {hexat(im, i * 40 + 20, 240)}, not {want}" for i, want in enumerate(EGA16)
           if hexat(im, i * 40 + 20, 240) != want]
    edges = [hexat(im, i * 40 + 39, 300) == EGA16[i] and hexat(im, i * 40 + 40, 300) == EGA16[(i + 1) % 16]
             for i in range(15)]
    res.check("mode 12h: 16 bars through write mode 2, each its EGA colour, edges pixel for pixel",
              not bad and all(edges) and content()["w"] == GW, "; ".join(bad[:4]) + f"; edges {edges.count(False)} off")
    qmp.send_key("x")
    back = poll(lambda: content() and content()["w"] == W and "close" in dbg.widgets(title), 15)
    res.check("text mode again: the window back to 720x400, the program ended", back, f"content {content()}")
    if back:
        c = content()
        dbg.settle()
        n, first = differs(screen_of(dbg, qmp, dbg.window(title), tmp, "gfxdone"), expected(["VGA demo done."], (1, 0)))
        res.check("the text screen after graphics equals the font's 'VGA demo done.', dot for dot", n == 0,
                  f"{n} pixels differ, first {first}")
    dbg.as_user(f"rm -f {CONF.format(prog)}")
    dbg.close_window(title)


def svga(dbg, qmp, res, tmp):
    """vbedemo.com: VESA's 800x600 at its own size (V1), then 1024x768 shrunk to fit the screen."""
    from PIL import Image
    prog, title = "vbedemo.com", "VBEDEMO.COM - DOS"
    dbg.as_user(f"printf 'scale=1\\n' > {CONF.format(prog)}")
    win = dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)
    res.check(f"{prog} opens its window", win is not None, "no window")
    if not win:
        return

    def content():
        w = dbg.window(title)
        return w["content"] if w else None

    grew = poll(lambda: content() and content()["w"] == 800 and content()["h"] > 600, 15)
    c = content()
    res.check("103h's 800x600 is shown at its own size (V1), not in G3's 640x480 box, the status bar below it", grew,
              f"content {c and (c['w'], c['h'])}")
    if not grew:
        dbg.as_user(f"rm -f {CONF.format(prog)}")
        dbg.close_window(title)
        return
    bar = c["h"] - 600
    dbg.warp_cursor(qmp, 5, 5)
    path = os.path.join(tmp, "dos16_svga.png")

    def shot():
        cc = content()
        qmp.screenshot(path)
        with Image.open(path) as im:
            return im.convert("RGB").crop((cc["x"], cc["y"], cc["x"] + cc["w"], cc["y"] + cc["h"]))

    def hexat(im, x, y):
        return "%02x%02x%02x" % im.getpixel((x, y))

    def swatch(i):                                     # the grid's (16,12) origin, 48x35 a swatch, 1:1
        return 16 + (i % 16) * 48 + 20, 12 + (i // 16) * 35 + 17

    poll(lambda: hexat(shot(), *swatch(15)) == "ffffff", 20)
    im = shot()
    bad = [f"{i} at {swatch(i)} is {hexat(im, *swatch(i))}, not {want}" for i, want in DAC13.items()
           if hexat(im, *swatch(i)) != want]
    gap = hexat(im, 16 + 44 + 1, 29)
    res.check("103h's grid through the bank: each swatch the VGA's default colour at its 1:1 place, a gap black",
              not bad and gap == "000000", "; ".join(bad[:4]) + f"; gap {gap}")
    qmp.send_key("x")
    fit = poll(lambda: content() and content()["w"] != 800 and content()["w"] < 1024, 20)
    c = content()
    pw, ph = (c["w"], c["h"] - bar) if c else (0, 0)
    res.check("117h's 1024x768 is shrunk to fit the 720-line screen, at 4:3", fit and abs(pw * 3 - ph * 4) <= 4,
              f"picture {pw}x{ph}")
    # It grew from where the text window stood: toywm moves a window its client grows back inside the
    # work area (Mutter's rule), so the status bar is above the taskbar, not under it.
    top = dbg.taskbar()["y"]
    res.check("the grown window is moved up to stay above the taskbar, its status bar on screen",
              bool(c) and c["y"] + c["h"] <= top, f"content bottom {c and c['y'] + c['h']}, taskbar at {top}")
    if fit:
        want = {"ff0000": 128, "00fb00": 384, "0000ff": 640}   # each band's middle line, its step 31 at x 1008
        poll(lambda: hexat(shot(), 1008 * pw // 1024, 640 * ph // 768) == "0000ff", 20)
        im = shot()
        got = {k: hexat(im, 1008 * pw // 1024, y * ph // 768) for k, y in want.items()}
        dark = hexat(im, 16 * pw // 1024, 128 * ph // 768)
        res.check("117h's ramps in 65,536 colours: each band's brightest step its pure colour, its first black",
                  all(k == v for k, v in got.items()) and dark == "000000", f"{got}, step 0 {dark}")
    qmp.send_key("x")
    back = poll(lambda: content() and content()["w"] == W and "close" in dbg.widgets(title), 20)
    res.check("text mode again: the window back to 720x400, the program ended", back, f"content {content()}")
    if back:
        dbg.settle()
        n, first = differs(screen_of(dbg, qmp, dbg.window(title), tmp, "svgadone"), expected(["VESA demo done."], (1, 0)))
        res.check("the text screen after VESA equals the font's 'VESA demo done.', dot for dot", n == 0,
                  f"{n} pixels differ, first {first}")
    dbg.as_user(f"rm -f {CONF.format(prog)}")
    dbg.close_window(title)


def dpmi(dbg, qmp, res, tmp):
    """dpmidemo.com: DPMI's switch, a flat 32-bit segment, mode X filled by translated MOV stores."""
    from PIL import Image
    prog, title = "dpmidemo.com", "DPMIDEMO.COM - DOS"
    dbg.as_user(f"printf 'scale=1\\n' > {CONF.format(prog)}")
    win = dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)
    res.check(f"{prog} opens its window", win is not None, "no window")
    if not win:
        return

    def content():
        w = dbg.window(title)
        return w["content"] if w else None

    grew = poll(lambda: content() and content()["w"] == GW and content()["h"] > GH, 15)
    c = content()
    res.check("the DPMI program's mode 13h gives the window its 4:3 picture", grew, f"content {c and (c['w'], c['h'])}")
    if not grew:
        return
    dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
    path = os.path.join(tmp, "dos16_dpmi.png")

    def shot():
        qmp.screenshot(path)
        with Image.open(path) as im:
            return im.convert("RGB").crop((c["x"], c["y"], c["x"] + c["w"], c["y"] + c["h"]))

    def band(im, k):                                   # band k's middle row, at 4:3
        return "%02x%02x%02x" % im.getpixel((GW // 2, (k * 200 // 16 + 6) * GH // 200))

    # Colours 20h + k: the default DAC's hue circle -- blue, magenta, red, yellow every fourth band.
    want = {0: "0000ff", 4: "ff00ff", 8: "ff0000", 12: "ffff00"}
    poll(lambda: band(shot(), 12) == want[12], 20)
    im = shot()
    bad = [f"band {k} is {band(im, k)}, not {w}" for k, w in want.items() if band(im, k) != w]
    res.check("mode X filled by 32-bit protected-mode stores: each band its colour, through the latches",
              not bad, "; ".join(bad))
    qmp.send_key("x")
    back = poll(lambda: content() and content()["w"] == W and "close" in dbg.widgets(title), 15)
    res.check("a key: text mode again, back in real mode, the program ended", back, f"content {content()}")
    if back:
        dbg.settle()
        n, first = differs(screen_of(dbg, qmp, dbg.window(title), tmp, "dpmidone"), expected(["DPMI demo done."], (1, 0)))
        res.check("its last line, printed through INT 21h from protected mode, equals the font's, dot for dot",
                  n == 0, f"{n} pixels differ, first {first}")
    dbg.as_user(f"rm -f {CONF.format(prog)}")
    dbg.close_window(title)


def row_band(im, r):
    return im.crop((0, r * 16, W, r * 16 + 16))


def mouse(dbg, qmp, res, tmp):
    prog, title = "mousedemo.com", "MOUSEDEMO.COM - DOS"
    dbg.as_user(f"printf 'scale=1\\n' > {CONF.format(prog)}")
    win = dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)
    res.check(f"{prog} opens its window", win is not None, "no window")
    if not win:
        return
    c = win["content"]
    def top(col, row, clicks):
        return f"Mouse at column {col}, row {row}. Buttons 0, clicks {clicks}."

    def top_is(text):
        want = row_band(expected([text], None), 0)
        return differs(row_band(screen_of(dbg, qmp, win, tmp, "mouse"), 0), want)[0] == 0

    # Cell (40,12)'s middle: 364 of 720 is position 323 of 640, column 40; 200 of 400 is row 12.
    dbg.warp_cursor(qmp, c["x"] + 364, c["y"] + 200)
    at = poll(lambda: top_is(top(40, 12, 0)), 10)
    res.check("the real pointer over cell (40,12) is the DOS mouse there: the top row says so, dot for dot", at,
              "top row differs")
    shape = dbg.cursor_shape()
    im = screen_of(dbg, qmp, win, tmp, "mouse_cell")
    cell = im.getpixel((40 * 9 + 1, 12 * 16 + 1))
    arrow = [im.getpixel((x, y)) for x in range(369, 377) for y in range(201, 219)]   # column 41: blank
    res.check("over the picture the compositor draws no pointer (shape none, black where its arrow would be) "
              "and the driver's cell is inverted", shape == dbg.CURSOR_NONE and cell == GREY and
              all(p == BLACK for p in arrow), f"shape {shape}, cell {cell}, arrow area {set(arrow)}")
    qmp.click()
    res.check("a click through QEMU's mouse is counted", poll(lambda: top_is(top(40, 12, 1)), 10), "not counted")

    before = dbg.cursor()
    qmp.combo(["ctrl", "f10"])
    dbg.settle()
    qmp.move_rel(60, 0)
    dbg.settle()

    def moved_on():                                    # some column past 40 on row 12, whatever the speed
        return any(top_is(top(col, 12, 1)) for col in range(41, 80))
    on = poll(moved_on, 10)
    res.check("Ctrl+F10 locks the pointer: relative motion moves the DOS mouse on, the real pointer stays put",
              on and dbg.cursor() == before, f"moved on {on}, pointer {before} -> {dbg.cursor()}")
    qmp.combo(["ctrl", "f10"])
    dbg.settle()
    px, py = dbg.cursor()
    col = (px - c["x"]) * 640 // 720 // 8
    res.check("Ctrl+F10 again lets go and puts the real pointer where the DOS mouse is",
              (px, py) != before and poll(lambda: top_is(top(col, 12, 1)), 10),
              f"pointer {before} -> {(px, py)}, column {col}")
    qmp.send_key("esc")
    ended = poll(lambda: "close" in dbg.widgets(title), 10)
    dbg.warp_cursor(qmp, c["x"] + 300, c["y"] + 300)
    res.check("Esc ends the program, and the pointer is drawn over the picture again",
              ended and dbg.cursor_shape() == dbg.CURSOR_NORMAL, f"ended {ended}, shape {dbg.cursor_shape()}")
    dbg.as_user(f"rm -f {CONF.format(prog)}")
    dbg.close_window(title)


def fullscreen(dbg, qmp, res, tmp):
    """vgademo.com fullscreen: Alt+Enter, the window menu, Fit and Whole steps, kept for its next start."""
    from PIL import Image
    prog, title = "vgademo.com", "VGADEMO.COM - DOS"
    conf = CONF.format(prog)
    dbg.as_user(f"printf 'scale=1\\n' > {conf}")
    win = dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)
    res.check(f"{prog} opens its window for fullscreen", win is not None, "no window")
    if not win:
        return

    def content():
        w = dbg.window(title)
        return w["content"] if w else None

    def state():
        w = dbg.window(title)
        return w.get("state") if w else None

    path = os.path.join(tmp, "dos16_full.png")

    def shot():
        qmp.screenshot(path)
        with Image.open(path) as im:
            return im.convert("RGB")

    def hexat(im, x, y):
        return "%02x%02x%02x" % im.getpixel((x, y))

    def kept():
        return dbg.as_user(f"cat {conf}")

    def picture(whole):                                # where dosapp16.c's full_fit() puts 640x480's 4:3
        sw, sh = shot().size
        w, h = sw, GH * sw // GW
        if h > sh:
            w, h = GW * sh // GH, sh
        if whole:
            h = h // 200 * 200
            w = GW * h // GH
        return (sw - w) // 2, (sh - h) // 2, w, h

    def swatches_at(im, box):
        x0, y0, w, h = box
        return [f"{i} is {hexat(im, x0 + ((i % 16) * 20 + 10) * w // 320, y0 + ((i // 16) * 12 + 6) * h // 200)}, "
                f"not {want}" for i, want in DAC13.items()
                if hexat(im, x0 + ((i % 16) * 20 + 10) * w // 320, y0 + ((i // 16) * 12 + 6) * h // 200) != want]

    try:
        if not poll(lambda: content() and content()["w"] == GW, 15):
            res.check("mode 13h before fullscreen", False, f"content {content()}")
            return
        qmp.combo(["alt", "ret"])
        full = poll(lambda: state() == "fullscreen", 10)
        box = picture(False)
        dbg.warp_cursor(qmp, 2, 2)
        poll(lambda: not swatches_at(shot(), box), 10)
        im = shot()
        bad = swatches_at(im, box)
        side = hexat(im, box[0] // 2, im.size[1] // 2) if box[0] >= 2 else "000000"
        res.check("Alt+Enter: fullscreen, still mode 13h (no Enter reached it), each swatch where 4:3 fitted to the "
                  "screen puts it, black beside the picture", full and not bad and side == "000000",
                  f"state {state()}, {'; '.join(bad[:4])}, side {side}, box {box}")
        on = poll(lambda: "dos_fullscreen=on" in kept(), 10)
        res.check("...and kept in the program's own file (dos_fullscreen=on)", on, kept())
        qmp.combo(["alt", "ret"])
        back = poll(lambda: state() != "fullscreen" and content() and content()["w"] == GW and content()["h"] > GH, 10)
        res.check("Alt+Enter again: the window back to the 640x480 picture over its bar, kept off", back
                  and poll(lambda: "dos_fullscreen=off" in kept(), 10), f"state {state()}, content {content()}, {kept()}")
        dbg.key(ord(" "), mods="alt")
        row = dbg.ctxmenu_row("Fullscreen")
        res.check("the window menu offers Fullscreen for the fixed-size DOS window", row is not None,
                  dbg.send("gui ctxmenu"))
        if row:
            dbg.click(*row)
            full = poll(lambda: state() == "fullscreen", 10)
            poll(lambda: not swatches_at(shot(), box), 10)
            bad = swatches_at(shot(), box)
            res.check("...which puts it fullscreen, the picture fitted the same way", full and not bad,
                      f"state {state()}, {'; '.join(bad[:4])}")
            dbg.key(ord(" "), mods="alt")
            row = dbg.ctxmenu_row("Exit Fullscreen")
            if row:
                dbg.click(*row)
            back = poll(lambda: state() != "fullscreen" and content() and content()["w"] == GW and content()["h"] > GH, 10)
            res.check("...and Exit Fullscreen puts the window back at its own size", row is not None and back,
                      f"row {row}, state {state()}, content {content()}")
        dbg.close_window(title)
        dbg.as_user(f"printf 'scale=1\\ndos_fullscreen=on\\ndos_fit=whole\\n' > {conf}")
        win = dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)
        res.check(f"{prog} opens again with dos_fullscreen=on", win is not None, "no window")
        if not win:
            return
        full = poll(lambda: state() == "fullscreen", 10)
        box = picture(True)
        dbg.warp_cursor(qmp, 2, 2)

        def hint_drawn(im):                                # the pill, centred in the black above the picture
            return any(hexat(im, im.size[0] // 2, y) != "000000" for y in range(box[1]))
        shown = poll(lambda: hint_drawn(shot()), 3)        # at once: it lasts three seconds
        poll(lambda: not swatches_at(shot(), box), 10)
        im = shot()
        bad = swatches_at(im, box)
        above = hexat(im, box[0] + 4, box[1] - 1) if box[1] >= 1 else "000000"
        res.check("dos_fullscreen=on opens it fullscreen; dos_fit=whole: 200 lines a whole number of the screen's each, "
                  "4:3 from that, black above", full and not bad and above == "000000",
                  f"state {state()}, box {box}, {'; '.join(bad[:4])}, above {above}")
        gone = poll(lambda: not hint_drawn(shot()), 6)
        res.check("the hint shows on entering and is gone a few seconds later", box[1] > 0 and shown and gone,
                  f"shown {shown}, gone {gone}")
    finally:
        dbg.close_window(title)
        dbg.as_user(f"rm -f {conf}")


def from_files(dbg, res):
    for prog in ("helloexe.exe", "hello.com"):
        title = prog.upper() + " - DOS"
        out = dbg.as_user(f"open {DIR}/{prog}")
        opened = poll(lambda: dbg.window(title) is not None, 15)
        ended = opened and poll(lambda: "close" in dbg.widgets(title), 10)
        res.check(f"the File Manager's Open runs {prog} in its DOS window, which ends", opened and ended,
                  f"window {opened}, ended {ended}, open said {out!r}")
        if opened:
            dbg.close_window(title)


def himem_offer(dbg, qmp, res, tmp):
    """noemm.com refuses EMM386: the offer strip over the last screen, ?, x, and its action."""
    import re
    from PIL import Image
    prog, title = "noemm.com", "NOEMM.COM - DOS"
    conf, last = CONF.format(prog), "/home/user/.local/state/win16/usr_share_w16_dos_noemm.com.last"
    dbg.as_user(f"printf 'scale=1\\n' > {conf}")
    dbg.as_user(f"rm -f {last}")
    dbg.logs(": layout offer.", clear=True)
    win = dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)
    res.check(f"{prog} opens its window", win is not None, "no window")
    if not win:
        return
    shown = poll(lambda: "offer" in dbg.widgets(title), 10)
    res.check("noemm.com, refusing EMM386, ends with the offer strip", shown, f"widgets {sorted(dbg.widgets(title))}")
    if not shown:
        dbg.close_window(title)
        return
    path = os.path.join(tmp, "dos16_offer.png")

    def shot():
        qmp.screenshot(path)
        with Image.open(path) as im:
            return im.convert("RGB")

    def part(name):                                    # the strip's ? or x, content-relative, from the layout log
        for ln in reversed(dbg.logs(f": layout offer.{name} ", clear=False)):
            m = re.search(r"layout offer\.%s (-?\d+) (-?\d+) (\d+) (\d+)$" % name, ln)
            if m:
                return [int(v) for v in m.groups()]
        return None

    def click_part(name):
        r = poll(lambda: part(name), 6)
        c = dbg.window(title)["content"]
        if r:
            qmp.click_at(c["x"] + r[0] + r[2] // 2, c["y"] + r[1] + r[3] // 2)
        return r

    c = dbg.window(title)["content"]
    o = dbg.widgets(title)["offer"]
    dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
    dbg.settle()
    im = shot()
    strip_at = (c["x"] + o["x"] + 6, c["y"] + o["y"] + o["h"] // 2)   # inside the tint, left of the icon
    above = (c["x"] + W // 2, c["y"] + o["y"] - 20)                    # the picture above it: black
    tint, black = im.getpixel(strip_at), im.getpixel(above)
    res.check("the strip lies over the picture's bottom, the bar untouched, the window its size without it",
              o["y"] + o["h"] == H and o["w"] == W and c["w"] == W and c["h"] > H,
              f"offer {o}, content {c['w']}x{c['h']}")
    res.check("the strip's tint is drawn there, the picture above it black",
              sum(tint) > 500 and tint[2] > tint[0] and black == BLACK, f"strip {tint}, above {black}")
    top = shot().crop((c["x"], c["y"], c["x"] + W, c["y"] + 16))
    n, first = differs(top, expected(["NOEMM needs the whole machine: please remove EMM386 and run it again."],
                                     None).crop((0, 0, W, 16)))
    res.check("its screen's top row is the program's refusal, dot for dot", n == 0, f"{n} pixels differ, first {first}")
    record = dbg.as_user(f"cat {last}")
    res.check("the last-run record says `refused emm386`", "refused emm386" in record, f"record {record!r}")

    # ? -> About HIMEM only; Esc closes it.
    click_part("help")
    box = poll(lambda: dbg.window("About HIMEM only"), 6)
    res.check("? opens \"About HIMEM only\"", box is not None, "no box")
    if box:
        qmp.send_key("esc")
        res.check("Esc closes the box", poll(lambda: dbg.window("About HIMEM only") is None, 6), "still open")

    # x hides the strip: the picture there again, the window its size.
    click_part("close")
    gone = poll(lambda: "offer" not in dbg.widgets(title), 6)
    dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
    dbg.settle()
    c2 = dbg.window(title)["content"]
    res.check("x hides the strip: black where it was, the window's size unchanged",
              gone and shot().getpixel(strip_at) == BLACK and (c2["w"], c2["h"]) == (c["w"], c["h"]),
              f"gone {gone}, content {c2['w']}x{c2['h']} was {c['w']}x{c['h']}")

    # Run again: refused again, the strip back; its action runs it under HIMEM only and keeps that.
    x, y = dbg.widget_center("again", title)
    qmp.click_at(x, y)
    back = poll(lambda: "offer" in dbg.widgets(title), 10)
    res.check("Run again refuses again and the strip is back", back, f"widgets {sorted(dbg.widgets(title))}")
    dbg.logs("memory manager HIMEM only", clear=True)
    acts = dbg.logs(": layout offer.action ", clear=False)
    m = re.search(r"(-?\d+) (-?\d+) (\d+) (\d+)$", acts[-1]) if acts else None
    if m:
        ax, ay, aw, ah = (int(v) for v in m.groups())
        qmp.click_at(c["x"] + ax + aw // 2, c["y"] + ay + ah // 2)
    took = poll(lambda: dbg.logs("memory manager HIMEM only", clear=False), 6)
    running = poll(lambda: "again" not in dbg.widgets(title) and "offer" not in dbg.widgets(title), 6)
    dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
    dbg.settle()
    top = shot().crop((c["x"], c["y"], c["x"] + W, c["y"] + 16))
    n, first = differs(top, expected(["No EMM386 here: NOEMM runs. Press a key to end."], None).crop((0, 0, W, 16)))
    kept = poll(lambda: "dos_manager=himem" in dbg.as_user(f"cat {conf}"), 6)
    res.check("Run with HIMEM only runs it again under HIMEM only (no EMS found, dot for dot) and keeps that",
              bool(took) and running and n == 0 and kept,
              f"logged {took}, running {running}, {n} pixels differ (first {first}), conf kept {kept}")
    qmp.send_key("a")
    ended = poll(lambda: "close" in dbg.widgets(title), 10)
    res.check("a key ends it, and HIMEM only raises no offer", ended and "offer" not in dbg.widgets(title),
              f"widgets {sorted(dbg.widgets(title))}")
    dbg.close_window(title)
    dbg.as_user(f"rm -f {conf} {last}")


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
                ["Hello from DOS on SaunaOS!", "This is DOS 6.22!"], (2, 0))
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
        typing(dbg, qmp, res, args.tmp)
        prompt(dbg, qmp, res, args.tmp)
        from_files(dbg, res)
        graphics(dbg, qmp, res, args.tmp)
        svga(dbg, qmp, res, args.tmp)
        dpmi(dbg, qmp, res, args.tmp)
        mouse(dbg, qmp, res, args.tmp)
        fullscreen(dbg, qmp, res, args.tmp)
        himem_offer(dbg, qmp, res, args.tmp)
        for p in ("hello.com", "helloexe.exe", "keys.com"):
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
