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
   the status bar unchanged below, its right half `386SX speed, N% · M fps · VGA
   320×200, 256 colours`; a key sets mode 12h, whose 16 bars --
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
   off. The window menu (Alt+Space) offers Fullscreen for the DOS window
   and Exit Fullscreen leaves it. Then `dos_fit=whole` with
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
   **At the DOS prompt** (`himem_prompt`): after `mount d /usr/share/w16`, `noemm w` refuses as WIN386
   does (Windows' start-up broadcast unanswered in V86 mode); the strip shows over the prompt, which runs
   on, until the next line is typed (`cd .` puts it away, `noemm w` brings it back); its action starts
   the prompt again under HIMEM only in the same folder and types `noemm w` again -- the screen the
   banner, the line and NOEMM's "No EMM386 here", dot for dot -- and `d:` then finds MOUNT's D: kept.
15. **The menu bar and free resizing** (M1, R1): vgademo.com in mode 13h. The bar across the top is drawn
   (light, its titles' dark text in it) and the picture starts below it; View opens its menu, a popup
   drawn in the menu's light colour over the picture. View > Screen effect > Classic CRT changes the
   picture as it runs and is kept (`effect=on`); Off gives the very picture back. The window sized to
   900 wide by `gui resize`: the 13h picture fitted at 4:3 below the bar with black either side, each
   swatch where that fit puts it; a key (12h) and another (text, the end) keep the person's size, the
   text picture fitted at 720:400. The window menu's Maximize fits it to the screen's room; View >
   Size > 100% gives it back the 720x400 box. Under typing (5), F10 and Alt+X are the program's: its
   screen shows their scan codes, no menu opens.

16. **Snapshots** (dossnap16.c, the maintainer's C): vgademo.com in mode 13h; Ctrl+F5 through QEMU's
   keyboard writes one file in the program's own folder under ~/.local/share/win16/snapshots. A key:
   mode 12h's bars. Ctrl+F6 lays the overlay over the picture: its strip and its three buttons reported,
   the bars dimmed (12h's red bar much darker). Enter goes back: the overlay gone and 13h's grid on
   screen again, swatch for swatch -- the earlier moment -- and the program runs on from there: a key
   gives 12h again with it still running (from 12h a key would end it), another its text end, "VGA demo
   done." Ctrl+F6 after the end, Delete, and the question's Enter delete the file; Esc closes the overlay.
17. **A restored snapshot runs on by itself** (ticks.com, the BIOS tick count on row 12): a snapshot
   taken 8 seconds in, the count left to run on, then Ctrl+F6 and Enter -- and NO input after. The count
   read from the picture must be back at the snapshot's and then climb a second's worth within a few
   seconds -- with no input, since a key or a pointer move runs a sleeping machine a millisecond. And
   no Ctrl is left held from Ctrl+F5: the BIOS's shift flags beside the count read clear.
18. **The Drives menu and the keys sheet** (`drives_keys`, the maintainer's D1 and K1): the DOS prompt with
   `cd=disc1.iso` -- `type d:\readme.txt` reads disc one; Drives lists D: and an empty A:; Ctrl+F4 swaps to
   disc2.iso, the next image in the folder, and the same command reads disc two with no restart; Eject
   leaves "Not ready reading drive D"; the Recent file is newest first; an image written after the window
   started, picked from Recent, is refused at once by hlpbroker; Help > Keys in this window draws
   its keycaps (the DOS window's menu bar unchanged) and Enter closes it.
18b. **The folder drives** (`drives_folders`, the maintainer's C pick: DOSBox-X's Drive menu): the DOS
   prompt's Drives menu has C:'s row ("C:  WIN16"); `mount e` adds E:'s row; Drives > E: > Remove takes it
   away; Drives > C: > a Recent folder makes that folder C: at once (`type c:\readme.txt` reads it); and
   while keys.com runs, C:'s Change folder... and Mount a folder... are greyed (a program keeps its drives).
   Positive control (mutate.py): make fold_may() answer 1 -- the greyed check reddens; make fold_publish()
   publish nothing new after the first time -- the E: row checks redden.
19. **The floppy drive A:** (`drives_floppy`): the DOS prompt with `floppy=disk1.img` (a copy the person may
   write) -- `type a:\readme.txt` reads disk one; `copy` writes A:; Ctrl+F4 changes the FLOPPY (no CD);
   both floppies are mounted rw in the window's own /media/w16-<pid>/; closing the window unmounts them,
   and the copy is then in disk1.img itself, read by a second mount.
20. **The frame-rate readout** (`frame_rate`, the maintainer's F3): the status bar's right half first says
   "386SX speed, N% · Text 80×25" once a second has run, N 90-100 for an idle prompt; Ctrl+F11 draws it over the picture's
   top-left corner (a far corner of the picture unchanged) and keeps `dos_fps=on` for every program in
   ~/.config/win16.conf; typing at the prompt is pictures, so the figure the window reports rises above 0,
   and falls back to 0 once nothing changes; Ctrl+F11 again takes it away, the corner in the DOS palette's
   colours alone again (the readout's glass blends others), `dos_fps=off`.

21. **A program set to Locked** (`mouse_lock`, the Mouse setting, `dos_lock=on`): mousedemo.com's
   window locks the pointer once the program has taken the mouse up and the pointer is over the picture
   -- QEMU's relative motion then moves the DOS mouse and the real pointer stays put; Ctrl+F10 frees it and keeps `dos_lock=off`, again keeps
   `dos_lock=on`; another window taking the focus frees it, and a click on the picture locks it again
   WITHOUT reaching the program (its top row, clicks and all, unchanged by the click), motion then moving
   the DOS mouse with the real pointer still.

22. **A CD with music** (`cd_music`, cdrom16.c): cdplay.com with `cd=musicdisc.cue` -- the sample sheet naming
   musicdisc.iso, a WAVE and an MP3 -- lists the tracks MSCDEX reports (the data track at 00:02, the two audio
   tracks after the sheet's 2 s PREGAP), dot for dot, and its "Playing track 0" line comes up: PLAY AUDIO went
   through and the Q channel answers. The sheet's data track, musicdisc.iso, is what is mounted; Esc stops the
   music and the program ends. What it sounds like is dos16_hostcheck's (each kind of track's pitch).

23. **A program driving the PS/2 mouse itself** (`mouse_ps2`, Windows 3.1's MOUSE.DRV's way):
   `mousedemo.com p`, set to Seamless, turns the mouse on through INT 15h C2h, and the window locks the
   pointer as soon as it is over the picture -- relative motion adds up on its top row, the real pointer
   stays put; Ctrl+F10 frees it, and a click on the picture locks it again.

24. **Reduce flicker** (`reduce_flicker`, dos16.c's dos16_steady()): blinkbox.com, whose box is gone for 2
   retraces of every 6, opened on Auto -- found, `dos_steady=on` kept, the box in every screendump; View >
   Reduce flicker > Off is kept and the box blinks; On holds it again.

`--only CASE ...` runs some cases alone. Every check above reads the picture below the menu bar, at its
rect from the bar's own reported height.

The headless half -- real mode, the loader, INT 21h, the fuzz -- is
tools/hostchecks/dos16_hostcheck.py.
"""

RUNNER = {"name": "dos16_window",
          "covers": "the Run with HIMEM only offer (the strip over the picture, ?, x, the action, the record; "
                    "at the DOS prompt, Windows' refusal: the strip until a line is typed, the prompt again with "
                    "its drives and the line typed again), "
                    "a DOS program's window in w16: the text screen by pixel, the end, Run again, Close, typing, "
                    "the DOS prompt, KEYB with a real layout, opening DOS files from the File Manager, "
                    "VGA graphics at 4:3, a 32-bit DPMI program drawing mode X, the mouse (seamless, Ctrl+F10's lock, "
                    "a program's Locked setting: at its start, kept by Ctrl+F10, a click locking it again), "
                          "VESA's SVGA modes at their own size and shrunk to fit, fullscreen (Alt+Enter, the window "
                          "menu, fit and whole steps, kept per program), the menu bar (drawn, a menu opened, a "
                          "screen effect live, Alt and F10 still the program's), free resizing (4:3 on black, a "
                          "size kept across modes, maximize, View > Size), snapshots (Ctrl+F5, the Ctrl+F6 "
                          "overlay, going back to an earlier mode and running on, Delete, a restored machine "
                          "running on with no input), Machine > Translate code (JIT) live and kept, Second sound card (kept, its instrument files made), View > Reduce flicker (Auto finding a program, Off, On), the Drives menu (a live disc swap by Ctrl+F4, Eject, Recent), the floppy "
                          "drive A: (read, written, swapped, unmounted with the window) and the "
                          "keycap sheet of the window's keys"}

import argparse
import os
import re
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui          # noqa: E402
from qmp_test import QMPSession                        # noqa: E402
import port_guard  # noqa: E402
from harness import Results, poll  # noqa: E402
from pixel_probe import row_centred, row_gaps  # noqa: E402
from dos16_hostcheck import font  # noqa: E402

DIR = "/usr/share/w16/dos"
CONF = "/home/user/.config/win16/usr_share_w16_dos_{}.conf"
W, H = 720, 400
STATUS_H = [0]                                         # the status bar's height, measured by the first window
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


def bar_h(dbg, title):
    """The menu bar's height: the picture starts below it (0 for a window reporting none)."""
    m = poll(lambda: dbg.widgets(title).get("menu"), 5)
    return m["h"] if m else 0


def pic(dbg, title):
    """The window's content rect from the menu bar down -- the picture, then the status bar."""
    w = dbg.window(title)
    if not w:
        return None
    c, mb = dict(w["content"]), bar_h(dbg, title)
    c["y"] += mb
    c["h"] -= mb
    return c


def status_h(dbg):
    """The status bar's height: run_one's measure, or hello.com's ended window's when no run_one came first."""
    if not STATUS_H[0]:
        conf, title = CONF.format("hello.com"), "HELLO.COM - DOS"
        dbg.as_user(f"printf 'scale=1\\n' > {conf}")
        win = dbg.spawn(f"/bin/w16 {DIR}/hello.com", title)
        if win:
            STATUS_H[0] = win["content"]["h"] - bar_h(dbg, title) - H
            dbg.close_window(title)
        dbg.as_user(f"rm -f {conf}")
    return STATUS_H[0]


def status_info(dbg):
    """The status bar's right half as the window last drew it (its layout log)."""
    LOG.extend(dbg.logs("w16-dos: layout ", clear=True))
    v = [ln.split("w16-dos: layout info ", 1)[1].strip() for ln in LOG if "w16-dos: layout info " in ln]
    return v[-1] if v else ""


def screen_of(dbg, qmp, win, tmp, name):
    from PIL import Image
    path = os.path.join(tmp, f"dos16_{name}.png")
    qmp.screenshot(path)
    c = pic(dbg, win["title"]) or win["content"]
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
    STATUS_H[0] = c["h"] - bar_h(dbg, title) - H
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
    for k in ("a", "d", "a", "ret", "x", "f1", "f10"):   # the BIOS's buffer holds them until the program asks
        qmp.send_key(k)
    qmp.combo(["alt", "x"])                            # Alt and F10 are the program's while it runs, not the bar's
    qmp.send_key("esc")
    ended = poll(lambda: "close" in dbg.widgets(title), 10)
    res.check("keys.com ends once Esc reaches it through the window (Run again and Close appear)", ended,
              f"widgets {sorted(dbg.widgets(title))}")
    dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
    dbg.settle()
    rows = ["What is your name? ada", "Hello, ada!", "Press keys; Esc ends.", "Key 2D78 x", "Key 3B00", "Key 4400",
            "Key 2D00", "Bye."]
    n, first = differs(screen_of(dbg, qmp, win, tmp, "keys"), expected(rows, (8, 0)))
    res.check("the typed name, each key's scan code and character -- F10 and Alt+X the program's, no menu over "
              "the screen -- and the end, dot for dot", n == 0, f"{n} pixels differ, first {first}")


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
    c = pic(dbg, title)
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
    # A graphics mode's frame rate between the speed and the mode (a text mode's bar has none: frame_rate).
    fps_re = r"^386SX speed, \d+% \u00b7 \d+ fps \u00b7 VGA 320\u00d7200, 256 colours$"
    said = poll(lambda: re.match(fps_re, status_info(dbg)), 8)
    res.check("mode 13h's status bar says its frame rate between the speed and the mode", said is not None,
              f"last said {status_info(dbg)!r}")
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

    bar = bar_h(dbg, title) + status_h(dbg)            # the menu bar and the status bar
    # Its own size, 800x600 -- unless the screen's room is less (the 720-line test screen, under a menu bar,
    # a status bar, a title bar and the taskbar, is): then shrunk to fit at 4:3, still past G3's 640.
    grew = poll(lambda: content() and 640 < content()["w"] <= 800 and abs(content()["w"] * 3 - (content()["h"] - bar) * 4) <= 4, 15)
    c = content()
    res.check("103h's 800x600 is shown at its own size (V1) or shrunk only to fit the screen, at 4:3, not in G3's "
              "640x480 box, the status bar below it", grew, f"content {c and (c['w'], c['h'])}, bars {bar}")
    if not grew:
        dbg.as_user(f"rm -f {CONF.format(prog)}")
        dbg.close_window(title)
        return
    sw = c["w"]                                        # 800 at 1:1, or the shrunk width
    dbg.warp_cursor(qmp, 5, 5)
    path = os.path.join(tmp, "dos16_svga.png")

    def shot():
        cc = pic(dbg, title)
        qmp.screenshot(path)
        with Image.open(path) as im:
            return im.convert("RGB").crop((cc["x"], cc["y"], cc["x"] + cc["w"], cc["y"] + cc["h"]))

    def hexat(im, x, y):
        return "%02x%02x%02x" % im.getpixel((x, y))

    def swatch(i):                                     # the grid's (16,12) origin, 48x35 a swatch, at sw/800
        return (16 + (i % 16) * 48 + 20) * sw // 800, (12 + (i // 16) * 35 + 17) * sw // 800

    poll(lambda: hexat(shot(), *swatch(15)) == "ffffff", 20)
    im = shot()
    bad = [f"{i} at {swatch(i)} is {hexat(im, *swatch(i))}, not {want}" for i, want in DAC13.items()
           if hexat(im, *swatch(i)) != want]
    gap = hexat(im, (16 + 46) * sw // 800, 29 * sw // 800)
    res.check("103h's grid through the bank: each swatch the VGA's default colour at its place, a gap black",
              not bad and gap == "000000", "; ".join(bad[:4]) + f"; gap {gap}")
    qmp.send_key("x")
    def ramps():                                       # 117h on screen: its blue ramp's last step, where it fits
        cc = content()
        if not cc or cc["w"] >= 1024:
            return False
        w, h = cc["w"], cc["h"] - bar
        return hexat(shot(), 1008 * w // 1024, 640 * h // 768) == "0000ff"
    # 800x600 and 1024x768 may both be shrunk to the same room: the ramps say the mode changed.
    fit = poll(ramps, 20)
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
    c = pic(dbg, title)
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
    # OPENED UNDER THE POINTER, on what becomes its top row: the arrow drawn there before the program hides it
    # saved the pixels under it, and a save kept past the hiding came back stale at the next move. Opened once
    # to learn where it goes.
    win = dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)
    res.check(f"{prog} opens its window", win is not None, "no window")
    if not win:
        return
    c = pic(dbg, title)
    dbg.close_window(title)
    px, py = c["x"] + c["w"] // 2, c["y"] + 8
    dbg.warp_cursor(qmp, px, py)
    win = dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)
    c = pic(dbg, title) if win else None
    res.check("...and again under the pointer, on its top row",
              c is not None and c["x"] <= px < c["x"] + c["w"] and c["y"] <= py < c["y"] + 16, f"picture {c}")
    if not c:
        return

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


def mouse_lock(dbg, qmp, res, tmp):
    """mousedemo.com set to Locked: locked at its start, Ctrl+F10 kept, a click on the picture locks again."""
    prog, title = "mousedemo.com", "MOUSEDEMO.COM - DOS"
    conf = CONF.format(prog)
    dbg.as_user(f"printf 'scale=1\\ndos_lock=on\\n' > {conf}")
    win = dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)
    res.check(f"{prog} opens its window, set to Locked", win is not None, "no window")
    if not win:
        return
    c = pic(dbg, title)

    def top():
        return row_band(screen_of(dbg, qmp, dbg.window(title), tmp, "lock"), 0)

    def kept():
        return dbg.as_user(f"cat {conf}")

    def locked_motion(why):
        """Relative motion moves the DOS mouse (its top row changes) and leaves the real pointer where it is."""
        before, band = dbg.cursor(), top()
        qmp.move_rel(-60, -30)                         # up and left: a pointer left at the picture's far corner
        dbg.settle()
        moved = poll(lambda: differs(top(), band)[0] > 0, 10)
        res.check(why, moved and dbg.cursor() == before, f"DOS mouse moved {moved}, pointer {before} -> {dbg.cursor()}")

    def lock_taken():                                  # a small motion no longer moves the real pointer
        before = dbg.cursor()
        qmp.move_rel(-2, -2)
        dbg.settle()
        return dbg.cursor() == before

    try:
        # The window has the focus as it opens and the program takes the mouse up at once; the lock waits
        # for the pointer over the picture, so it goes there.
        poll(lambda: (dbg.window(title) or {}).get("focused"), 10)
        dbg.warp_cursor(qmp, c["x"] + c["w"] // 2, c["y"] + c["h"] // 2)
        res.check("Locked: the lock is taken once the pointer is over the picture", poll(lock_taken, 10),
                  f"pointer still moves, at {dbg.cursor()}")
        locked_motion("Locked: the pointer is locked as the program takes the mouse up -- motion moves the DOS mouse, "
                      "the real pointer stays put")
        qmp.combo(["ctrl", "f10"])
        dbg.settle()
        res.check("Ctrl+F10 frees it and keeps the program's Mouse setting Seamless (dos_lock=off)",
                  poll(lambda: "dos_lock=off" in kept(), 10), kept())
        qmp.combo(["ctrl", "f10"])
        dbg.settle()
        res.check("Ctrl+F10 again locks it and keeps Locked (dos_lock=on)", poll(lambda: "dos_lock=on" in kept(), 10),
                  kept())
        # LOCKED ON THE FRAME'S RESIZE ZONE: the picture's last column is inside it, so freed there the pointer is
        # the resize arrow -- and locked there it is the program's (none), and a click is not a resize.
        qmp.combo(["ctrl", "f10"])
        dbg.settle()
        ex, ey = c["x"] + c["w"] - 1, c["y"] + c["h"] // 2
        dbg.warp_cursor(qmp, ex, ey)
        res.check("freed on the picture's last column, the pointer is the frame's resize arrow",
                  poll(lambda: dbg.cursor_shape() == dbg.CURSOR_H, 10), f"shape {dbg.cursor_shape()}")
        qmp.combo(["ctrl", "f10"])
        dbg.settle()
        res.check("locked there, the pointer is the program's: none",
                  poll(lambda: dbg.cursor_shape() == dbg.CURSOR_NONE, 10), f"shape {dbg.cursor_shape()}")
        qmp.mouse_down()
        dbg.settle()
        held = dbg.state()
        qmp.mouse_up()
        dbg.settle()
        res.check("...and a press there is the program's, not a resize of its window",
                  held.get("resizing", 0) < 0, f"resizing {held.get('resizing')}")
        other = dbg.plain_notepad()
        res.check("another window takes the focus", other is not None and
                  poll(lambda: not (dbg.window(title) or {}).get("focused"), 10), f"window {other}")
        if other:
            # A corner of the picture the other window does not cover.
            corners = [(c["x"] + dx, c["y"] + dy) for dx in (24, c["w"] - 24) for dy in (24, H - 24)]
            free = [(x, y) for x, y in corners if not (other["x"] <= x < other["x"] + other["w"]
                                                       and other["y"] <= y < other["y"] + other["h"])]
            res.check("...leaving a corner of the picture uncovered to click", bool(free), f"notepad {other}")
            x, y = free[0] if free else corners[-1]
            dbg.warp_cursor(qmp, x, y)
            dbg.settle()
            qmp.click()
            dbg.settle()
            focused = poll(lambda: (dbg.window(title) or {}).get("focused"), 10)
            # Raised by the click, the picture is whole again: the pointer's cell, and no click counted past
            # the one pressed on the edge while locked.
            col, row = (x - c["x"]) * 640 // 720 // 8, (y - c["y"]) // 16
            text = f"Mouse at column {col}, row {row}. Buttons 0, clicks 1."
            want = row_band(expected([text], None), 0)
            ok = poll(lambda: differs(top(), want)[0] == 0, 10)
            res.check("a click on the picture gives the focus back and is not the program's: its top row says "
                      "the pointer's cell and still one click, the edge's, dot for dot", focused and ok,
                      f"focused {focused}, wanted '{text}', {differs(top(), want)[0]} pixels differ")
            locked_motion("...and that click locked the pointer again: motion moves the DOS mouse, the real pointer "
                          "stays put")
            dbg.close_window("Untitled - Notepad")
        qmp.combo(["ctrl", "f10"])
    finally:
        dbg.as_user(f"rm -f {conf}")
        dbg.close_window(title)
        dbg.warp_cursor(qmp, 1200, 600)                # off any window


def mouse_ps2(dbg, qmp, res, tmp):
    """mousedemo.com p, Seamless, drives the PS/2 mouse itself: locked over the picture, a click relocks."""
    prog, title = "mousedemo.com", "MOUSEDEMO.COM - DOS"
    conf = CONF.format(prog)
    dbg.as_user(f"printf 'scale=1\\n' > {conf}")
    win = dbg.spawn(f"/bin/w16 {DIR}/{prog} p", title)
    res.check(f"{prog} p opens its window, set to Seamless", win is not None, "no window")
    if not win:
        return
    c = pic(dbg, title)

    def top():
        return row_band(screen_of(dbg, qmp, dbg.window(title), tmp, "ps2"), 0)

    def lock_taken():                                  # a small motion no longer moves the real pointer
        before = dbg.cursor()
        qmp.move_rel(-2, -2)
        dbg.settle()
        return dbg.cursor() == before

    try:
        poll(lambda: (dbg.window(title) or {}).get("focused"), 10)
        dbg.warp_cursor(qmp, c["x"] + c["w"] // 2, c["y"] + c["h"] // 2)
        res.check("a program driving the PS/2 mouse is locked once the pointer is over the picture, though its "
                  "Mouse setting is Seamless", poll(lock_taken, 10), f"pointer still moves, at {dbg.cursor()}")
        before, band = dbg.cursor(), top()
        qmp.move_rel(40, 20)
        dbg.settle()
        moved = poll(lambda: differs(top(), band)[0] > 0, 10)
        res.check("...its packets carry the motion (its top row changes), the real pointer stays put",
                  moved and dbg.cursor() == before, f"top row changed {moved}, pointer {before} -> {dbg.cursor()}")
        qmp.combo(["ctrl", "f10"])
        dbg.settle()
        res.check("Ctrl+F10 frees it: the real pointer moves again", poll(lambda: not lock_taken(), 10),
                  f"pointer at {dbg.cursor()}")
        dbg.warp_cursor(qmp, c["x"] + c["w"] // 3, c["y"] + c["h"] // 3)
        dbg.settle()
        qmp.click()
        dbg.settle()
        res.check("...and a click on the picture locks it again", poll(lock_taken, 10), f"pointer at {dbg.cursor()}")
        qmp.combo(["ctrl", "f10"])
        dbg.settle()
        res.check("Ctrl+F10 there keeps nothing: the Mouse setting stays Seamless",
                  "dos_lock=on" not in dbg.as_user(f"cat {conf}"), dbg.as_user(f"cat {conf}"))
    finally:
        dbg.as_user(f"rm -f {conf}")
        dbg.close_window(title)
        dbg.warp_cursor(qmp, 1200, 600)                # off any window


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

    def picture(whole):                                # where dosapp16.c's fit_view() puts 640x480's 4:3 fullscreen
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
        res.check("the window menu offers Fullscreen for the DOS window", row is not None,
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


def himem_prompt(dbg, qmp, res, tmp):
    """At the DOS prompt, NOEMM W refuses as WIN386 does: the strip over the running prompt until a line is
    typed, and its action a new prompt under HIMEM only with MOUNT's D: and the folder kept, the line typed
    again."""
    import re
    conf = CONF.format("COMMAND.COM")
    dbg.as_user(f"printf 'scale=1\\n' > {conf}")
    title = "DOS Prompt"
    win = dbg.spawn(f"/bin/w16 --prompt {DIR}", title)
    res.check("w16 --prompt opens its window", win is not None, "no window")
    if not win:
        return
    try:
        c = win["content"]
        dbg.settle()
        typed_path(qmp, "mount d /usr/share/w16\r")
        typed(qmp, "noemm w\r")
        shown = poll(lambda: "offer" in dbg.widgets(title), 10)
        res.check("NOEMM W, refusing as Windows does, puts the offer strip over the prompt, which runs on",
                  shown and "again" not in dbg.widgets(title), f"widgets {sorted(dbg.widgets(title))}")
        typed_path(qmp, "cd .\r")
        gone = poll(lambda: "offer" not in dbg.widgets(title), 6)
        res.check("the next line typed puts the strip away", gone, f"widgets {sorted(dbg.widgets(title))}")
        typed(qmp, "noemm w\r")
        back = poll(lambda: "offer" in dbg.widgets(title), 10)
        res.check("refused again, the strip is back", back, f"widgets {sorted(dbg.widgets(title))}")
        dbg.logs("memory manager HIMEM only", clear=True)
        acts = dbg.logs(": layout offer.action ", clear=False)
        m = re.search(r"(-?\d+) (-?\d+) (\d+) (\d+)$", acts[-1]) if acts else None
        if m:
            ax, ay, aw, ah = (int(v) for v in m.groups())
            qmp.click_at(c["x"] + ax + aw // 2, c["y"] + ay + ah // 2)
        took = poll(lambda: [ln for ln in dbg.logs("memory manager HIMEM only", clear=False)
                             if ln.endswith("typing again: noemm w")], 6)
        here = "Z:\\USR\\SHARE\\W16\\DOS>"
        banner = ["SaunaOS DOS, MS-DOS 6.22 compatible", "Type HELP for the commands, EXIT to close this window.", ""]
        runs = "No EMM386 here: NOEMM runs. Press a key to end."
        dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
        result = {}

        def screen(rows, cur, name, now):              # the title names the program while it runs
            def same():
                dbg.settle()
                w = dbg.window(now)
                if w is None:
                    result["n"], result["first"] = None, f"no window {now!r}"
                    return False
                result["n"], result["first"] = differs(screen_of(dbg, qmp, w, tmp, name), expected(rows, cur))
                return result["n"] == 0
            return poll(same, 15)
        running = "NOEMM - DOS Prompt"
        ok = screen(banner + [here + "noemm w", runs], (5, 0), "hprompt1", running)
        res.check("Run with HIMEM only starts the prompt again in its folder and types the line again: NOEMM "
                  "runs, dot for dot", bool(took) and ok and "offer" not in dbg.widgets(running),
                  f"logged {took}, {result.get('n')} pixels differ, first {result.get('first')}")
        qmp.send_key("a")
        typed_path(qmp, "d:\r")
        rows = banner + [here + "noemm w", runs, "", here + "d:", "", "D:\\>"]
        ok = screen(rows, (len(rows) - 1, 4), "hprompt2", title)
        res.check("MOUNT's D: is still there in the new prompt", ok,
                  f"{result.get('n')} pixels differ, first {result.get('first')}")
    finally:
        dbg.close_window(title)
        poll(lambda: dbg.window(title) is None, 10)
        dbg.as_user(f"rm -f {conf}")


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
    mb = bar_h(dbg, title)
    dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
    dbg.settle()
    im = shot()
    strip_at = (c["x"] + o["x"] + 6, c["y"] + o["y"] + o["h"] // 2)   # inside the tint, left of the icon
    above = (c["x"] + W // 2, c["y"] + o["y"] - 20)                    # the picture above it: black
    tint, black = im.getpixel(strip_at), im.getpixel(above)
    res.check("the strip lies over the picture's bottom, the bar untouched, the window its size without it",
              o["y"] + o["h"] == mb + H and o["w"] == W and c["w"] == W and c["h"] > mb + H,
              f"offer {o}, content {c['w']}x{c['h']}")
    res.check("the strip's tint is drawn there, the picture above it black",
              sum(tint) > 500 and tint[2] > tint[0] and black == BLACK, f"strip {tint}, above {black}")
    top = shot().crop((c["x"], c["y"] + mb, c["x"] + W, c["y"] + mb + 16))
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
    top = shot().crop((c["x"], c["y"] + mb, c["x"] + W, c["y"] + mb + 16))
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


LOG = []                                               # every w16-dos layout line, kept: the log is read once


def layout(dbg):
    """The DOS window's own report of its LAST frame: {"menu.title 1": (x, y, w, h), "menu.open": 0, ...},
    content-relative. A frame's block starts at the bar's own line -- the bar is in every window frame."""
    LOG.extend(dbg.logs("w16-dos: layout ", clear=True))
    starts = [i for i, ln in enumerate(LOG) if "w16-dos: layout menu " in ln]
    r = {}
    for ln in LOG[starts[-1]:] if starts else []:
        parts = ln.split("w16-dos: layout ", 1)[1].split()
        try:
            nums = [int(v) for v in parts[1:]]
        except ValueError:
            continue
        if len(nums) == 1:
            r[parts[0]] = nums[0]
        elif len(nums) >= 4:
            r[" ".join([parts[0]] + [str(n) for n in nums[:-4]])] = tuple(nums[-4:])
    return r


def menu_click(dbg, title, key):
    """Click the menu part `key` ("menu.title 1", "menu.item 1 3") once the window reports it."""
    lay = {}

    def there():
        lay.update(layout(dbg))
        return key in lay
    if not poll(there, 8):
        return None
    c = dbg.window(title)["content"]
    x, y, w, h = lay[key]
    dbg.click(c["x"] + x + w // 2, c["y"] + y + h // 2)
    return lay[key]


def menu_resize(dbg, qmp, res, tmp):
    """vgademo.com: the menu bar drawn, View opened, an effect live, then the window sized freely."""
    from PIL import Image
    prog, title = "vgademo.com", "VGADEMO.COM - DOS"
    conf = CONF.format(prog)
    dbg.as_user(f"printf 'scale=1\\n' > {conf}")
    LOG.clear()
    dbg.logs("w16-dos: layout ", clear=True)
    win = dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)
    res.check(f"{prog} opens its window for the menu bar", win is not None, "no window")
    if not win:
        return
    path = os.path.join(tmp, "dos16_menu.png")

    def content():
        w = dbg.window(title)
        return w["content"] if w else None

    def shot():
        qmp.screenshot(path)
        with Image.open(path) as im:
            return im.convert("RGB")

    def hexat(im, x, y):
        return "%02x%02x%02x" % im.getpixel((x, y))

    def swatches(im, box):                             # 13h's grid where the picture box puts it
        x0, y0, w, h = box
        out = []
        for i, want in DAC13.items():
            got = hexat(im, x0 + ((i % 16) * 20 + 10) * w // 320, y0 + ((i // 16) * 12 + 6) * h // 200)
            if got != want:
                out.append(f"{i} is {got}, not {want}")
        return out

    try:
        if not poll(lambda: content() and content()["w"] == GW, 15):
            res.check("mode 13h before the menu bar's checks", False, f"content {content()}")
            return
        c, mb = content(), bar_h(dbg, title)
        dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
        dbg.settle()
        box = (c["x"], c["y"] + mb, GW, GH)
        poll(lambda: not swatches(shot(), box), 10)
        im = shot()
        lay = layout(dbg)
        t = lay.get("menu.title 0")                    # Program: its words dark on the light bar
        ink = [im.getpixel((c["x"] + x, c["y"] + y)) for x in range(t[0], t[0] + t[2]) for y in range(t[1], t[1] + t[3])] if t else []
        ground = im.getpixel((c["x"] + c["w"] - 4, c["y"] + mb // 2))
        res.check("the menu bar is drawn across the top, light with its titles' dark text, the picture below it",
                  mb > 0 and sum(ground) > 500 and any(sum(p) < 300 for p in ink) and not swatches(im, box),
                  f"bar {mb} px, ground {ground}, title 0 {t}, darkest {min(map(sum, ink)) if ink else None}, "
                  f"{'; '.join(swatches(im, box)[:3])}")

        before = im.crop(box[:2] + (box[0] + GW, box[1] + GH))   # no menu over it
        # View opens its menu: a popup in the menu's colour over the picture.
        menu_click(dbg, title, "menu.title 1")
        opened = poll(lambda: "menu.popup 0" in layout(dbg), 6)
        pop = layout(dbg).get("menu.popup 0")
        dbg.settle()
        im = shot()
        inside = im.getpixel((c["x"] + pop[0] + pop[2] - 6, c["y"] + pop[1] + pop[3] // 2)) if pop else None
        res.check("View opens its menu, drawn over the picture in the menu's light colour",
                  opened and pop and pop[1] >= mb - 2 and sum(inside) > 600, f"popup {pop}, inside {inside}")

        # Screen effect > Classic CRT: the picture changes as it runs; Off gives it back.
        menu_click(dbg, title, "menu.item 0 1")       # Screen effect
        poll(lambda: "menu.item 1 3" in layout(dbg), 6)
        menu_click(dbg, title, "menu.item 1 3")       # Classic CRT
        dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
        n = {}

        def changed():
            n["d"] = differs(shot().crop(box[:2] + (box[0] + GW, box[1] + GH)), before)[0]
            return n["d"] > GW * GH // 10
        live = poll(changed, 8)
        kept = poll(lambda: "effect=on" in dbg.as_user(f"cat {conf}"), 6)
        res.check("View > Screen effect > Classic CRT changes the running picture, and is kept (effect=on)",
                  live and kept, f"{n.get('d')} pixels changed, conf {dbg.as_user(f'cat {conf}')!r}")
        menu_click(dbg, title, "menu.title 1")
        poll(lambda: "menu.item 0 1" in layout(dbg), 6)
        menu_click(dbg, title, "menu.item 0 1")
        poll(lambda: "menu.item 1 0" in layout(dbg), 6)
        menu_click(dbg, title, "menu.item 1 0")       # Off
        dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
        back = poll(lambda: differs(shot().crop(box[:2] + (box[0] + GW, box[1] + GH)), before)[0] == 0, 8)
        res.check("...and Off gives the very picture back", back,
                  f"{differs(shot().crop(box[:2] + (box[0] + GW, box[1] + GH)), before)} differ, "
                  f"conf {dbg.as_user(f'cat {conf}')!r}")

        # Free resizing: 900 wide, the 4:3 picture fitted below the bar on black.
        sb = c["h"] - mb - GH
        dbg.send(f"gui resize 900 {mb + 420 + sb}")
        grew = poll(lambda: content() and content()["w"] == 900, 8)
        c = content()
        fit = (c["x"] + (900 - 560) // 2, c["y"] + mb, 560, 420)   # 420 lines at 4:3 is 560 wide
        dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
        poll(lambda: not swatches(shot(), fit), 10)
        im = shot()
        side = (hexat(im, c["x"] + 60, c["y"] + mb + 200), hexat(im, c["x"] + 900 - 60, c["y"] + mb + 200))
        res.check("sized 900 wide, the 13h picture is fitted at 4:3 below the bar, black either side",
                  grew and not swatches(im, fit) and side == ("000000", "000000"),
                  f"content {c and (c['w'], c['h'])}, {'; '.join(swatches(im, fit)[:3])}, sides {side}")
        qmp.send_key("x")                              # 12h: the same box
        qmp.send_key("x")                              # text: a new box, and the program's end
        ended = poll(lambda: "close" in dbg.widgets(title), 15)
        c2 = content()
        res.check("a mode change keeps the size the person chose (900 wide, not the text box's 720)",
                  ended and c2 and (c2["w"], c2["h"]) == (c["w"], c["h"]), f"content {c2}")
        if ended:
            # Text at 720:400 in the 900 x 420 room: 420 lines would be 756 wide, so 756 x 420, 72 px of black
            # either side -- the first text row's "VGA demo done." starts 72 px in.
            dbg.settle()
            im = shot()
            row = [hexat(im, c["x"] + x, c["y"] + mb + 8) for x in range(60, 90)]
            res.check("...the text picture fitted at its own shape: black to its left edge, the text from there",
                      all(h == "000000" for h in row[:11]) and any(h != "000000" for h in row[12:]), f"row {row}")

        # Maximize: the picture fitted to the larger room; View > Size > 100% gives the box back.
        dbg.key(ord(" "), mods="alt")
        row = dbg.ctxmenu_row("Maximize")
        if row:
            dbg.click(*row)
        big = poll(lambda: content() and content()["w"] > 900, 8)
        res.check("the window menu's Maximize makes the DOS window as large as the screen's room", row is not None and big,
                  f"row {row}, content {content()}")
        menu_click(dbg, title, "menu.title 1")
        poll(lambda: "menu.item 0 0" in layout(dbg), 6)
        menu_click(dbg, title, "menu.item 0 0")       # Size
        poll(lambda: "menu.item 1 1" in layout(dbg), 6)
        menu_click(dbg, title, "menu.item 1 1")       # 100%
        boxed = poll(lambda: content() and (content()["w"], content()["h"]) == (W, mb + H + sb), 10)
        res.check("View > Size > 100% gives the window back the 720x400 text box", boxed, f"content {content()}")

        # Closed in 13h, the desktop remembers that size and proposes it at the next start; that is not the
        # person's size, so the window still follows the modes: its text end is 720 wide again.
        dbg.close_window(title)
        dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)
        at13 = poll(lambda: content() and content()["w"] == GW, 15)
        dbg.close_window(title)
        dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)
        poll(lambda: content() and content()["w"] == GW, 15)
        qmp.send_key("x")
        qmp.send_key("x")
        follows = poll(lambda: "close" in dbg.widgets(title) and content()["w"] == W, 15)
        res.check("a size the desktop remembered from a run closed in 13h is not the person's: the next run's "
                  "text end is 720 wide again", at13 and follows, f"content {content()}")
    finally:
        dbg.close_window(title)
        dbg.as_user(f"rm -f {conf}")



def snapshots(dbg, qmp, res, tmp):
    """vgademo.com: a snapshot in 13h, a key to 12h, the overlay, back to 13h, the program's end; Delete."""
    from PIL import Image
    prog, title = "vgademo.com", "VGADEMO.COM - DOS"
    snaps = "/home/user/.local/share/win16/snapshots/usr_share_w16_dos_vgademo.com"
    dbg.as_user(f"printf 'scale=1\\n' > {CONF.format(prog)}")
    dbg.as_user(f"rm -rf {snaps}")
    win = dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)
    res.check(f"{prog} opens its window for snapshots", win is not None, "no window")
    if not win:
        return
    path = os.path.join(tmp, "dos16_snap.png")

    def content():
        w = dbg.window(title)
        return w["content"] if w else None

    def files():
        out = dbg.as_user(f"ls {snaps}")
        return [ln for ln in out.split() if ln.endswith(".dsnap")]

    try:
        if not poll(lambda: content() and content()["w"] == GW, 15):
            res.check("mode 13h before the snapshot", False, f"content {content()}")
            return
        c = pic(dbg, title)
        dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))

        def shot():
            qmp.screenshot(path)
            with Image.open(path) as im:
                return im.convert("RGB").crop((c["x"], c["y"], c["x"] + c["w"], c["y"] + c["h"]))

        def hexat(im, x, y):
            return "%02x%02x%02x" % im.getpixel((x, y))

        def grid13(im):                                # 13h's swatches where 4:3 puts them: their misses
            return [i for i, want in DAC13.items()
                    if hexat(im, ((i % 16) * 20 + 10) * GW // 320, ((i // 16) * 12 + 6) * GH // 200) != want]

        poll(lambda: not grid13(shot()), 15)
        qmp.combo(["ctrl", "f5"])
        one = poll(lambda: len(files()) == 1, 15)
        res.check("Ctrl+F5 writes one snapshot in the program's folder under ~/.local/share/win16/snapshots",
                  one, f"files {files()}")
        qmp.send_key("x")                              # 12h: its red bar (4) where 13h had its grid
        in12 = poll(lambda: hexat(shot(), 4 * 40 + 20, 240) == EGA16[4], 15)
        qmp.combo(["ctrl", "f6"])
        shown = poll(lambda: "snap-restore" in dbg.widgets(title), 10)
        dbg.settle()
        im = shot()
        red = im.getpixel((4 * 40 + 20, 240))
        strip = dbg.widgets(title).get("snapshots")
        res.check("Ctrl+F6 lays the snapshots over the picture: the strip and its buttons, 12h's red bar dimmed",
                  in12 and shown and strip is not None and red[0] < 0x60,
                  f"12h {in12}, widgets {sorted(dbg.widgets(title))}, red bar now {red}")
        qmp.send_key("ret")                            # back to the snapshot: 13h again
        gone = poll(lambda: "snap-restore" not in dbg.widgets(title), 10)
        back = poll(lambda: not grid13(shot()), 15)
        res.check("Enter goes back to the snapshot: the overlay gone, 13h's grid on screen again, swatch for swatch",
                  gone and back, f"overlay gone {gone}, misses {grid13(shot())}")
        qmp.send_key("x")                              # from 13h, one key is 12h again -- the program still running
        again12 = poll(lambda: hexat(shot(), 4 * 40 + 20, 240) == EGA16[4], 15) and "close" not in dbg.widgets(title)
        qmp.send_key("x")
        ended = again12 and poll(lambda: content() and content()["w"] == W and "close" in dbg.widgets(title), 15)
        n = [None]

        def done():                                    # once "Back to ..."'s toast has gone from over it
            n[0] = differs(screen_of(dbg, qmp, dbg.window(title), tmp, "snapdone"), expected(["VGA demo done."], (1, 0)))[0]
            return n[0] == 0
        if ended:
            poll(done, 8)
        n = n[0]
        res.check("...and it runs on from there: a key to 12h, still running, another to its text end, 'VGA demo "
                  "done.' dot for dot", ended and n == 0, f"12h again {again12}, ended {ended}, {n} pixels differ")
        qmp.combo(["ctrl", "f6"])
        poll(lambda: "snap-delete" in dbg.widgets(title), 10)
        qmp.send_key("delete")
        dbg.settle()
        qmp.send_key("ret")                            # the question's Delete
        deleted = poll(lambda: not files(), 10)
        qmp.send_key("esc")
        closed = poll(lambda: "snap-delete" not in dbg.widgets(title), 10)
        res.check("after the end, Ctrl+F6, Delete and the question's Enter delete the snapshot; Esc closes",
                  deleted and closed, f"files {files()}, overlay closed {closed}")
    finally:
        dbg.close_window(title)
        dbg.as_user(f"rm -f {CONF.format(prog)}")
        dbg.as_user(f"rm -rf {snaps}")


def snapshot_runs_on(dbg, qmp, res, tmp):
    """ticks.com: a snapshot 8 s in, restored, must count on with no key sent (the window's clock)."""
    from PIL import Image
    prog, title = "ticks.com", "TICKS.COM - DOS"
    snaps = "/home/user/.local/share/win16/snapshots/usr_share_w16_dos_ticks.com"
    dbg.as_user(f"printf 'scale=1\\n' > {CONF.format(prog)}")
    dbg.as_user(f"rm -rf {snaps}")
    win = dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)
    res.check(f"{prog} opens its window", win is not None, "no window")
    if not win:
        return
    g = font()
    glyphs = {}                                        # each digit's cell as vga16.c draws it, grey on black
    for d in "0123456789ABCDEF ":
        glyphs[d] = tuple(GREY if x < 8 and g[ord(d)][y] >> (7 - x) & 1 else BLACK   # the ninth dot blank
                          for y in range(16) for x in range(9))
    path = os.path.join(tmp, "dos16_ticks.png")

    def row12(cells=8):
        """Row 12's first cells as the picture shows them now (it moves: an unsettled frame), or None."""
        c = pic(dbg, title)
        if not c:
            return None
        qmp.screenshot(path, stable=False, settle=0)
        with Image.open(path) as im:
            row = im.convert("RGB").crop((c["x"], c["y"] + 12 * 16, c["x"] + cells * 9, c["y"] + 13 * 16))
        px = row.load()
        out = ""
        for k in range(cells):
            cell = tuple(px[k * 9 + x, y] for y in range(16) for x in range(9))
            hit = [d for d, want in glyphs.items() if want == cell]
            if not hit:
                return None
            out += hit[0]
        return out

    def ticks():                                       # the count alone: the flags beside it need not read
        r = row12(5)
        return int(r) if r and r.isdigit() else None

    def shifts():                                      # the BIOS's Shift, Ctrl and Alt bits (0040:0017's low 4)
        r = row12()
        return int(r[6:], 16) & 0x0F if r and r[:5].isdigit() and r[5] == " " and " " not in r[6:] else None

    def since(a, b):                                   # ticks from a to b, the low word wrapping
        return (b - a) % 65536

    try:
        c = pic(dbg, title)
        dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
        t0 = poll(ticks, 15)
        late = t0 is not None and poll(lambda: (v := ticks()) is not None and since(t0, v) >= 146, 30)
        pre = poll(ticks, 5)                           # the snapshot's count lies between pre and snap
        # Ctrl held first, as a person does, until the program has it (QMP's combo of both at once can
        # take the snapshot before the program sees the Ctrl), then F5.
        qmp.key_down("ctrl")
        try:
            ctrl = poll(lambda: shifts() == 0x04, 5)
            qmp.send_key("f5")
            one = poll(lambda: [ln for ln in dbg.as_user(f"ls {snaps}").split() if ln.endswith(".dsnap")], 15)
            held = poll(lambda: shifts() == 0x04, 3)   # the live program keeps it: only the snapshot lets go
        finally:
            qmp.key_up("ctrl")
        snap = poll(ticks, 5)                          # read once the file is there: after the take
        on = snap is not None and poll(lambda: (v := ticks()) is not None and since(snap, v) >= 72 and [v], 20)
        live = on[0] if on else None                   # a count the program reached before the restore
        qmp.combo(["ctrl", "f6"])
        shown = poll(lambda: "snap-restore" in dbg.widgets(title), 10)
        qmp.send_key("ret")
        gone = poll(lambda: "snap-restore" not in dbg.widgets(title), 10)
        # The overlay leaves the widget list before the restored picture is drawn, so a frame can still
        # show the paused program's count. A count never falls by itself: one below `live` is the restore.
        # Then on by a second's 18 ticks within 4 s, no key or pointer sent: a machine asleep for its 8 s
        # stays put.
        back = None not in (pre, live) and poll(
            lambda: (v := ticks()) is not None and since(pre, v) < since(pre, live) and [v], 10)
        back = back[0] if back else None
        at_snap = back is not None
        runs = back is not None and poll(lambda: (v := ticks()) is not None and 18 <= since(back, v) < 1000, 4)
        # Ctrl+F5's Ctrl went to the program before the F5; the snapshot must hold its release too, or the
        # restored program sees Ctrl held until it is pressed again (DOOM firing on).
        free = poll(lambda: shifts() == 0, 3)
        res.check("a restored snapshot runs on by itself: ticks.com 8 s in, back to the snapshot's count, then "
                  "a second's ticks within 4 s with no input",
                  late and bool(one) and on and shown and gone and at_snap and runs,
                  f"8 s in {late}, file {bool(one)}, ran on {on}, overlay {shown}/{gone}, count at the snapshot "
                  f"{snap}, after the restore {back} (at the snapshot {at_snap}), then {ticks()} (ran {runs})")
        res.check("...with no key held from Ctrl+F5: the BIOS's Shift/Ctrl/Alt bits clear after the restore, "
                  "while the running program kept the Ctrl still held after the take",
                  runs and ctrl and held and free, f"Ctrl seen by the program before F5 {ctrl}, still held after "
                  f"the take {held}, shift flags after the restore {row12()}")
    finally:
        dbg.close_window(title)
        dbg.as_user(f"rm -f {CONF.format(prog)}")
        dbg.as_user(f"rm -rf {snaps}")


def typed_path(qmp, text):
    """typed(), with what a DOS path needs and a bare qcode cannot name: ':', '\\', '/' and '.'."""
    for ch in text:
        if ch == ":":
            qmp.combo(["shift", "semicolon"])
        elif ch == "\\":
            qmp.send_key("backslash")
        elif ch == "/":
            qmp.send_key("slash")
        elif ch == ".":
            qmp.send_key("dot")
        else:
            typed(qmp, ch)


def drive_row(letter="D"):
    """What the DOS window last said a Drives menu row reads ("D:  DISC_ONE", "A:  DISK_ONE"), from its layout
    log -- the CD's by default, or the drive `letter` names."""
    rows = [ln.split("w16-dos: layout drive ", 1)[1].strip() for ln in LOG if "w16-dos: layout drive " in ln]
    rows = [r for r in rows if r.startswith(letter + ":")]
    return rows[-1] if rows else None


def drives_keys(dbg, qmp, res, tmp):
    """The DOS prompt with disc1.iso as its CD: the Drives menu, Ctrl+F4's live swap, Eject, the Keys sheet."""
    from PIL import Image
    conf, title = CONF.format("COMMAND.COM"), "DOS Prompt"
    here = "Z:\\USR\\SHARE\\W16\\DOS>"
    dbg.as_user(f"printf 'scale=1\\ncd={DIR}/disc1.iso\\n' > {conf}")
    # A Recent row for an image that does not exist yet: made once the window is up, so newer than its broker.
    fresh, recent_file = "/home/user/fresh.iso", "/home/user/.local/state/win16/recent-discs"
    dbg.as_user(f"rm -f {fresh}")
    dbg.as_user("mkdir -p /home/user/.local/state/win16")
    dbg.as_user(f"printf '{fresh}\\n' > {recent_file}")
    seeded = dbg.as_user(f"cat {recent_file}")
    LOG.clear()
    dbg.logs("w16-dos: layout ", clear=True)
    dbg.logs("w16: ", clear=True)
    win = dbg.spawn(f"/bin/w16 --prompt {DIR}", title)
    res.check("the DOS prompt opens with disc1.iso as its CD (cd=)", win is not None, "no window")
    if not win:
        return
    path = os.path.join(tmp, "dos16_drives.png")

    def shot():
        qmp.screenshot(path)
        with Image.open(path) as im:
            return im.convert("RGB")

    def row_is(want):
        return poll(lambda: (layout(dbg), drive_row())[1] == want, 20)

    def screen_after(cmd, out, name):
        typed(qmp, "cls\r")
        typed_path(qmp, cmd + "\r")
        rows = ["", here + cmd] + out + ["", here]     # CLS leaves the prompt on the second row
        want = expected(rows, (len(rows) - 1, len(here)))
        got = {}

        def drawn():
            dbg.settle()
            got["n"], got["first"] = differs(screen_of(dbg, qmp, dbg.window(title), tmp, name), want)
            return got["n"] == 0
        return poll(drawn, 15), got

    try:
        c = win["content"]
        dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
        res.check("the Drives menu's CD row names the start disc (D:  DISC_ONE)", row_is("D:  DISC_ONE"),
                  f"row {drive_row()!r}")
        ok, got = screen_after("type d:\\readme.txt", ["This is disc one."], "disc1")
        res.check("type d:\\readme.txt reads disc one's file, dot for dot", ok,
                  f"{got.get('n')} pixels differ, first {got.get('first')}")

        # The menu: Drives is the third title; C:'s row (the folder drives come first), its D: row, the A: floppy's
        # (empty, offered), a rule, Mount a folder..., Swap.
        menu_click(dbg, title, "menu.title 2")
        opened = poll(lambda: "menu.item 0 5" in layout(dbg), 6)
        lay = layout(dbg)
        dbg.settle()
        im = shot()

        def darkest(key):
            r = lay.get(key)
            if not r:
                return None
            x0, y0, w, h = r
            return min(sum(im.getpixel((c["x"] + x, c["y"] + y))) for x in range(x0 + w // 8, x0 + w // 2)
                       for y in range(y0 + 2, y0 + h - 2))
        d_ink, a_ink, swap_ink = darkest("menu.item 0 1"), darkest("menu.item 0 2"), darkest("menu.item 0 5")
        res.check("Drives opens with its D: row, the A: floppy's row (A:  Empty) and Swap, all three enabled "
                  "(dark ink, as D:'s)",
                  opened and None not in (d_ink, a_ink, swap_ink) and abs(a_ink - d_ink) < 150
                  and abs(swap_ink - d_ink) < 150 and drive_row("A") == "A:  Empty",
                  f"opened {opened}, darkest ink D: {d_ink}, A: {a_ink}, Swap {swap_ink}, A: row {drive_row('A')!r}")
        qmp.send_key("esc")
        poll(lambda: "menu.popup 0" not in layout(dbg), 4)

        # Ctrl+F4: the next image in the folder, live -- the running prompt reads disc two's file.
        dbg.logs("drive D:", clear=True)
        qmp.combo(["ctrl", "f4"])
        swapped = row_is("D:  DISC_TWO")
        res.check("Ctrl+F4 puts the next image in the folder in the drive (D:  DISC_TWO)", swapped,
                  f"row {drive_row()!r}, log {dbg.logs('w16: ', clear=False)[-4:]}")
        ok, got = screen_after("type d:\\readme.txt", ["This is disc two."], "disc2")
        res.check("...and the same type, with no restart, reads disc two's file -- F4 never reached the program",
                  ok, f"{got.get('n')} pixels differ, first {got.get('first')}")

        # Drives > D: > Eject: the letter stays, a drive with no disc.
        menu_click(dbg, title, "menu.title 2")
        poll(lambda: "menu.item 0 1" in layout(dbg), 6)
        menu_click(dbg, title, "menu.item 0 1")
        poll(lambda: "menu.item 1 1" in layout(dbg), 6)
        menu_click(dbg, title, "menu.item 1 1")
        res.check("Drives > D: > Eject empties the drive (D:  Empty)", row_is("D:  Empty"), f"row {drive_row()!r}")
        ok, got = screen_after("type d:\\readme.txt", ["Not ready reading drive D"], "eject")
        res.check("...and the program is told the drive is not ready", ok,
                  f"{got.get('n')} pixels differ, first {got.get('first')}")
        recent = dbg.as_user("cat /home/user/.local/state/win16/recent-discs")
        res.check("the discs this run used are its Recent list, newest first",
                  recent.find(f"{DIR}/disc2.iso") >= 0 and recent.find(f"{DIR}/disc2.iso") < recent.find(f"{DIR}/disc1.iso"),
                  f"recent-discs {recent!r}")

        # An image written since the window started is never mounted for it (hlpbroker's rule against an image
        # made to attack the ISO 9660 reader), and the refusal comes at once: Recent's third row, fresh.iso.
        dbg.as_user(f"cp {DIR}/disc2.iso {fresh}")
        dbg.logs("hlpbroker: ", clear=True)
        menu_click(dbg, title, "menu.title 2")
        poll(lambda: "menu.item 0 1" in layout(dbg), 6)
        menu_click(dbg, title, "menu.item 0 1")
        poll(lambda: "menu.item 1 6" in layout(dbg), 6)
        menu_click(dbg, title, "menu.item 1 6")
        said = {}

        def refused():
            said["log"] = said.get("log", []) + dbg.logs("hlpbroker: ", clear=True)
            return any("fresh.iso not mounted" in ln for ln in said["log"]) and (layout(dbg), drive_row())[1] == "D:  Empty"
        t0 = time.monotonic()
        ok = poll(refused, 8)
        res.check("an image written after the window started is refused at once, the drive left empty",
                  ok and time.monotonic() - t0 < 8,
                  f"log {said.get('log', [])[-2:]}, row {drive_row()!r}, Recent seeded {seeded!r}")

        # Help > Keys in this window: the keycap sheet, drawn, in a window of its own; Enter closes it.
        dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
        before = shot()
        dbg.logs("shortcuts: layout", clear=True)
        menu_click(dbg, title, "menu.title 5")
        poll(lambda: "menu.item 0 0" in layout(dbg), 6)
        menu_click(dbg, title, "menu.item 0 0")
        keys = "Keys in this window"
        sheet = {}

        def reported():                                # a dialog's widgets are in its layout log, not the map
            kw = dbg.window(keys)
            for ln in dbg.logs("shortcuts: layout shortcuts ", clear=True):
                sheet["r"] = [int(v) for v in ln.split("shortcuts: layout shortcuts ", 1)[1].split()[:4]]
            if kw and sheet.get("r"):
                sheet["at"] = (kw["content"]["x"] + sheet["r"][0], kw["content"]["y"] + sheet["r"][1])
            return "at" in sheet
        up = poll(reported, 8)
        dbg.settle()
        im = shot()
        caps = left = right = 0
        if up:
            (sx, sy), (sw, sh) = sheet["at"], sheet["r"][2:]
            ground = im.getpixel((sx + sw - 2, sy + 2))
            # The caps: runs of one colour, not the ground, at least a cap's corner-free width, in the left
            # third; the same colour in the right half (the descriptions) only as a stray glyph pixel.
            face = {}
            for y in range(sy, sy + sh):
                for x in range(sx, sx + sw // 3):
                    p = im.getpixel((x, y))
                    if p != ground:
                        face[p] = face.get(p, 0) + 1
            fc = max(face, key=face.get) if face else None
            for y in range(sy, sy + sh):
                run = 0
                for x in range(sx, sx + sw // 3):
                    run = run + 1 if im.getpixel((x, y)) == fc else 0
                    caps += run == 12
            left = face.get(fc, 0)
            right = sum(im.getpixel((x, y)) == fc for y in range(sy, sy + sh, 2) for x in range(sx + sw // 2, sx + sw, 2))
        res.check("Help > Keys in this window opens the keycap sheet, its caps drawn: a face colour in runs "
                  "a cap wide on the left, none of it among the descriptions",
                  up and caps >= 6 * 8 and right < left // 20,
                  f"sheet {sheet.get('at')} {sheet.get('r')}, runs {caps}, "
                  f"face pixels left {left}, right {right}")
        kc = (dbg.window(keys) or {}).get("content")
        got = kc and row_gaps(im, kc, kc["y"] + kc["h"] - 24)      # through Close, the lowest thing in it
        res.check("...its Close in the middle", row_centred(got), f"left and right {got}")
        mb = bar_h(dbg, title)
        # A stretch of the bar the sheet's window and its shadow (24 px, generously) do not reach: its left end
        # when the sheet leaves room there, else its right end.
        kw = dbg.window(keys) or {"x": c["x"] + c["w"], "w": 0}
        lo, hi = kw["x"] - 24, kw["x"] + kw["w"] + 24
        if lo - c["x"] >= 60:
            band = (c["x"] + 2, c["y"] + 2, min(c["x"] + 122, lo), c["y"] + mb - 2)
        else:
            band = (max(c["x"] + c["w"] - 120, hi), c["y"] + 2, c["x"] + c["w"] - 2, c["y"] + mb - 2)
        res.check("...and the DOS window's menu bar, clear of the sheet, is unchanged",
                  differs(before.crop(band), im.crop(band))[0] == 0, f"{differs(before.crop(band), im.crop(band))}")
        qmp.send_key("ret")
        res.check("Enter is Close, the sheet's default button", up and poll(lambda: dbg.window(keys) is None, 6),
                  "never opened" if not up else "still open")
        menu_click(dbg, title, "menu.title 5")
        poll(lambda: "menu.item 0 0" in layout(dbg), 6)
        menu_click(dbg, title, "menu.item 0 0")
        again = dbg.wait_window(keys, 8) and dbg.window_settled(keys)
        qmp.send_key("esc")
        res.check("...and so is Esc", bool(again) and poll(lambda: dbg.window(keys) is None, 6),
                  "never opened again" if not again else "still open")
    finally:
        typed(qmp, "exit\r")
        poll(lambda: dbg.window(title) is None, 10)
        dbg.close_window(title)
        dbg.as_user(f"rm -f {conf} {fresh}")


def frame_drives(dbg):
    """The Drives menu's rows as the DOS window's LAST frame logged them: ["C:  WIN16", "D:  Empty", ...]."""
    layout(dbg)
    starts = [i for i, ln in enumerate(LOG) if "w16-dos: layout menu " in ln]
    return [ln.split("w16-dos: layout drive ", 1)[1].strip() for ln in (LOG[starts[-1]:] if starts else [])
            if "w16-dos: layout drive " in ln]


def drives_folders(dbg, qmp, res, tmp):
    """The DOS prompt's folder drives in its Drives menu: C:'s row, a MOUNTed one's, Remove, Recent, greyed rows."""
    from PIL import Image
    conf, title = CONF.format("COMMAND.COM"), "DOS Prompt"
    here = "Z:\\USR\\SHARE\\W16\\DOS>"
    fold, recent = "/home/user/folddrive", "/home/user/.local/state/win16/recent-folders"
    dbg.as_user(f"printf 'scale=1\\n' > {conf}")
    dbg.as_user(f"mkdir -p {fold} /home/user/.local/state/win16")
    dbg.as_user(f"printf 'Folder drive.\\r\\n' > {fold}/README.TXT")
    dbg.as_user(f"printf '{fold}\\n' > {recent}")
    LOG.clear()
    dbg.logs("w16-dos: layout ", clear=True)
    dbg.logs("w16: ", clear=True)
    win = dbg.spawn(f"/bin/w16 --prompt {DIR}", title)
    res.check("the DOS prompt opens", win is not None, "no window")
    if not win:
        return
    path = os.path.join(tmp, "dos16_folders.png")
    c = win["content"]

    def has_rows(pred):
        return poll(lambda: pred(frame_drives(dbg)), 15)

    def ink(key):
        """The darkest pixel of a menu item's label: low for an enabled item, high for a greyed one."""
        lay = layout(dbg)
        r = lay.get(key)
        if not r:
            return None
        dbg.settle()
        qmp.screenshot(path)
        with Image.open(path) as im:
            im = im.convert("RGB")
            x0, y0, w, h = r
            return min(sum(im.getpixel((c["x"] + x, c["y"] + y))) for x in range(x0 + w // 8, x0 + w // 2)
                       for y in range(y0 + 2, y0 + h - 2))

    def open_sub(row):
        menu_click(dbg, title, "menu.title 2")
        poll(lambda: f"menu.item 0 {row}" in layout(dbg), 6)
        menu_click(dbg, title, f"menu.item 0 {row}")
        return poll(lambda: "menu.item 1 1" in layout(dbg), 6)

    def close_menu():
        """Esc per open popup, each one's effect awaited: a Drives title clicked
        while its menu is still open CLOSES it, and the next read finds nothing."""
        for depth in (1, 0):
            if f"menu.popup {depth}" in layout(dbg):
                qmp.send_key("esc")
                if not poll(lambda: f"menu.popup {depth}" not in layout(dbg), 4):
                    print(f"  note: menu.popup {depth} still open 4 s after its Esc")

    try:
        dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
        ok = has_rows(lambda r: r[:1] == ["C:  WIN16"])
        res.check("Drives' first row is drive C:'s folder (C:  WIN16)", ok, f"rows {frame_drives(dbg)}")

        typed_path(qmp, f"mount e {DIR}\r")
        ok = has_rows(lambda r: r[:2] == ["C:  WIN16", "E:  DOS"])
        res.check("MOUNT E adds E:'s row after C:'s (E:  DOS)", ok, f"rows {frame_drives(dbg)}")

        open_sub(1)                                    # E:'s submenu: Change folder..., Remove, ...
        menu_click(dbg, title, "menu.item 1 1")
        ok = has_rows(lambda r: r[:1] == ["C:  WIN16"] and not any(x.startswith("E:") for x in r))
        said = [ln for ln in dbg.logs("w16: ", clear=False) if "E: removed" in ln]
        res.check("Drives > E: > Remove takes E: away (its row gone, w16 says E: removed)", ok and bool(said),
                  f"rows {frame_drives(dbg)}, said {said}")

        open_sub(0)                                    # C:'s submenu, at the prompt: Change folder... enabled
        at_prompt = ink("menu.item 1 0")
        menu_click(dbg, title, "menu.item 1 4")        # Recent's first row: the folder seeded
        ok = has_rows(lambda r: r[:1] == ["C:  FOLDDRIVE"])
        res.check("Drives > C: > a Recent folder makes it drive C: at once (C:  FOLDDRIVE)", ok, f"rows {frame_drives(dbg)}")
        typed(qmp, "cls\r")
        typed_path(qmp, "type c:\\readme.txt\r")
        rows = ["", here + "type c:\\readme.txt", "Folder drive.", "", here]
        want = expected(rows, (len(rows) - 1, len(here)))
        got = {}

        def drawn():
            dbg.settle()
            got["n"], got["first"] = differs(screen_of(dbg, qmp, dbg.window(title), tmp, "folddrive"), want)
            return got["n"] == 0
        res.check("...and the running prompt reads the new C:'s file (type c:\\readme.txt)", poll(drawn, 15),
                  f"{got.get('n')} pixels differ, first {got.get('first')}")

        typed(qmp, "keys\r")
        named = poll(lambda: dbg.window("KEYS - DOS Prompt") is not None, 10)
        kt = "KEYS - DOS Prompt"
        running = mount_ink = None
        if named:
            title = kt
            open_sub(0)
            running = ink("menu.item 1 0")
            close_menu()
            menu_click(dbg, title, "menu.title 2")
            poll(lambda: "menu.item 0 4" in layout(dbg), 6)
            mount_ink = ink("menu.item 0 4")           # C:, the CD, the floppy, a rule, Mount a folder...
            close_menu()
        res.check("while keys.com runs, C:'s Change folder... and Mount a folder... are greyed (lighter ink than at "
                  "the prompt)", named and None not in (at_prompt, running, mount_ink)
                  and running - at_prompt > 150 and mount_ink - at_prompt > 150,
                  f"named {named}, ink at the prompt {at_prompt}, running {running}, Mount {mount_ink}")
        if named:
            typed(qmp, "a\r")
            qmp.send_key("esc")
            title = "DOS Prompt"
            poll(lambda: dbg.window(title) is not None, 10)
    finally:
        typed(qmp, "exit\r")
        poll(lambda: dbg.window("DOS Prompt") is None, 10)
        dbg.close_window("DOS Prompt")
        dbg.as_user(f"rm -rf {conf} {fold} {recent}")


FLOPPIES = "/home/user/floppies"


def drives_floppy(dbg, qmp, res, tmp):
    """The DOS prompt with floppy=disk1.img: A: read and WRITTEN, Ctrl+F4 to disk two, the window's floppies
    unmounted when it closes -- the written file then in the image file itself."""
    conf, title = CONF.format("COMMAND.COM"), "DOS Prompt"
    here = "Z:\\USR\\SHARE\\W16\\DOS>"
    # Copies the person may write, made BEFORE the window: hlpbroker mounts no image written since it started.
    dbg.as_user(f"rm -rf {FLOPPIES}")
    dbg.as_user(f"mkdir -p {FLOPPIES}")
    for n in ("disk1", "disk2"):
        dbg.as_user(f"cp {DIR}/{n}.img {FLOPPIES}/{n}.img")
    dbg.as_user(f"printf 'scale=1\\nfloppy={FLOPPIES}/disk1.img\\n' > {conf}")
    # ...and OLDER than it: the rule counts whole seconds, so the guest's clock must be past the copies' one --
    # a file touched now must read a later second than the last copy.
    def modified(path):
        return next((ln.split(":", 1)[1].strip() for ln in dbg.as_user(f"stat {path}").splitlines()
                     if ln.strip().startswith("modified:")), "")
    made = modified(f"{FLOPPIES}/disk2.img")
    poll(lambda: (dbg.as_user(f"touch {FLOPPIES}/clock"), modified(f"{FLOPPIES}/clock"))[1] > made, 5)
    LOG.clear()
    dbg.logs("w16-dos: layout ", clear=True)
    win = dbg.spawn(f"/bin/w16 --prompt {DIR}", title)
    res.check("the DOS prompt opens with disk1.img in A: (floppy=)", win is not None, "no window")
    if not win:
        return

    def row_is(want):
        return poll(lambda: (layout(dbg), drive_row("A"))[1] == want, 20)

    def screen_after(cmd, out, name):
        typed(qmp, "cls\r")
        typed_path(qmp, cmd + "\r")
        rows = ["", here + cmd] + out + ["", here]
        want = expected(rows, (len(rows) - 1, len(here)))
        got = {}

        def drawn():
            dbg.settle()
            got["n"], got["first"] = differs(screen_of(dbg, qmp, dbg.window(title), tmp, name), want)
            return got["n"] == 0
        return poll(drawn, 15), got
    closed = False
    try:
        c = win["content"]
        dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
        res.check("the Drives menu's A: row names the floppy by its label (A:  DISK_ONE)", row_is("A:  DISK_ONE"),
                  f"row {drive_row('A')!r}")
        ok, got = screen_after("type a:\\readme.txt", ["This is disk one."], "floppy1")
        res.check("type a:\\readme.txt reads disk one's file", ok, f"{got.get('n')} pixels differ, first {got.get('first')}")
        # A write to A:, by DOS's COPY: the floppy is the window's, mounted writable in its own folder.
        typed(qmp, "cls\r")
        typed_path(qmp, "copy a:\\readme.txt a:\\copy.txt\r")
        ok, got = screen_after("type a:\\copy.txt", ["This is disk one."], "floppy_copy")
        res.check("copy a:\\readme.txt a:\\copy.txt writes to the floppy, and the copy reads back", ok,
                  f"{got.get('n')} pixels differ, first {got.get('first')}")
        # Ctrl+F4: THE FLOPPY's next image (no CD here), live.
        qmp.combo(["ctrl", "f4"])
        res.check("Ctrl+F4 puts the next floppy image in A: (A:  DISK_TWO)", row_is("A:  DISK_TWO"),
                  f"row {drive_row('A')!r}")
        ok, got = screen_after("type a:\\readme.txt", ["This is disk two."], "floppy2")
        res.check("...and the same type, with no restart, reads disk two's file", ok,
                  f"{got.get('n')} pixels differ, first {got.get('first')}")
        mounted = dbg.as_user("mount")
        res.check("the window's floppies are mounted writable in its own folder (/media/w16-<pid>/)",
                  mounted.count("/media/w16-") == 2 and "rw,image" in mounted, mounted)
        typed(qmp, "exit\r")
        closed = poll(lambda: dbg.window(title) is None, 10)
        dbg.close_window(title)
        # The window gone: hlpbroker unmounts its floppies, which lands their writes in the files.
        gone = poll(lambda: "/media/w16-" not in dbg.as_user("mount") and "w16-" not in dbg.as_user("ls /media"), 15)
        res.check("closing the window unmounts its floppies and removes their folder", gone and closed,
                  f"closed {closed}, mount: {dbg.as_user('mount')}")
        # Read back by a mount of root's own: a person may mount only under /media.
        dbg.tsh("mkdir -p /tmp/floppy_check")
        dbg.tsh(f"mount -r {FLOPPIES}/disk1.img /tmp/floppy_check")
        copied = dbg.tsh("cat /tmp/floppy_check/COPY.TXT")
        dbg.tsh("umount /tmp/floppy_check")
        res.check("...and COPY.TXT, written through A:, is in disk1.img itself", "This is disk one." in copied,
                  f"COPY.TXT {copied!r}")
    finally:
        if not closed:
            typed(qmp, "exit\r")
            poll(lambda: dbg.window(title) is None, 10)
            dbg.close_window(title)
        dbg.as_user(f"rm -f {conf}")
        dbg.as_user(f"rm -rf {FLOPPIES}")


def cd_music(dbg, qmp, res, tmp):
    """cdplay.com with the sample music CD (musicdisc.cue: an .iso, a WAVE and an MP3 track) as its own disc."""
    conf, title = CONF.format("cdplay.com"), "CDPLAY.COM - DOS"
    dbg.as_user(f"printf 'scale=1\\ncd={DIR}/musicdisc.cue\\n' > {conf}")
    rows = ["CD player -- the disc:", "  Track 01  data   starts 00:02", "  Track 02  audio  starts 00:04",
            "  Track 03  audio  starts 00:05", "", "N plays the next track, P pauses, Esc stops."]
    win = dbg.spawn(f"/bin/w16 {DIR}/cdplay.com", title)
    res.check("cdplay.com opens its window with the music CD as its disc", win is not None, "no window")
    if not win:
        dbg.as_user(f"rm -f {conf}")
        return
    try:
        dbg.warp_cursor(qmp, win["content"]["x"] + win["content"]["w"] + 40, max(win["content"]["y"] - 60, 5))
        top = (0, 0, W, 16 * len(rows))
        line = (0, 16 * len(rows), 9 * len("Playing track 0"), 16 * (len(rows) + 1))

        def shown():
            got = screen_of(dbg, qmp, dbg.window(title), tmp, "cdplay")
            want = expected(rows + ["Playing track 0"], None)
            return differs(got.crop(top), want.crop(top))[0] == 0 and differs(got.crop(line), want.crop(line))[0] == 0
        res.check("MSCDEX lists the .cue's tracks -- data, then two audio tracks after a 2 s pregap -- and the "
                  "music plays (the Q channel's line), dot for dot", poll(shown, 15), "not drawn")
        mounted = dbg.as_user("mount")
        res.check("the sheet's data track is what is mounted (musicdisc.iso, an image)",
                  "musicdisc.iso" in mounted, mounted)
        qmp.combo(["esc"])
        ended = poll(lambda: "close" in dbg.widgets(title), 10)
        res.check("Esc stops the music and the program ends", ended, f"widgets {sorted(dbg.widgets(title))}")
    finally:
        dbg.close_window(title)
        dbg.as_user(f"rm -f {conf}")


def frame_rate(dbg, qmp, res, tmp):
    """The DOS prompt: the status bar's speed; Ctrl+F11's readout drawn, counting typed pictures, kept, taken away."""
    conf, title = CONF.format("COMMAND.COM"), "DOS Prompt"
    gconf = "/home/user/.config/win16.conf"
    dbg.as_user(f"printf 'scale=1\\n' > {conf}")
    LOG.clear()
    dbg.logs("w16-dos: layout ", clear=True)
    win = dbg.spawn(f"/bin/w16 --prompt {DIR}", title)
    res.check("the DOS prompt opens", win is not None, "no window")
    if not win:
        return
    corner, far = (4, 4, 124, 64), (W - 150, H - 60, W - 10, H - 10)   # under the readout; clear of it

    def fps():
        LOG.extend(dbg.logs("w16-dos: layout ", clear=True))
        v = [ln.split("w16-dos: layout fps ", 1)[1].split()[0] for ln in LOG if "w16-dos: layout fps " in ln]
        return int(v[-1]) if v else None

    def info():
        return status_info(dbg)

    try:
        # The status bar's right half: the last second's speed before the mode, once a second has passed.
        def in_range(t):                               # a reading, and one an idle prompt reaches
            m = re.match(r"^386SX speed, (\d+)% \u00b7 Text 80\u00d725$", t)
            return t if m and 90 <= int(m.group(1)) <= 100 else None
        speed = poll(lambda: in_range(info()), 8)
        res.check("the status bar says the speed before the mode (an idle prompt keeps the wall clock's pace)",
                  speed is not None, f"last said {info()!r}")
        c = win["content"]
        dbg.warp_cursor(qmp, c["x"] + c["w"] + 40, max(c["y"] - 60, 5))
        dbg.settle()
        before = screen_of(dbg, qmp, dbg.window(title), tmp, "fps0")
        qmp.combo(["ctrl", "f11"])
        shown = poll(lambda: fps() is not None, 8)
        dbg.settle()
        on = screen_of(dbg, qmp, dbg.window(title), tmp, "fps1")
        # The text screen's own colours are the DOS palette's; the readout's glass and text blend others.
        palette = set(before.getdata())
        foreign = lambda im: sum(p not in palette for p in im.crop(corner).getdata())
        n_corner, n_far = foreign(on), differs(before.crop(far), on.crop(far))[0]
        res.check("Ctrl+F11 draws the readout over the picture's top-left corner, a far corner unchanged",
                  shown and n_corner > 200 and n_far == 0,
                  f"reported {shown}, {n_corner} corner pixels in no DOS colour, far corner {n_far} changed")
        kept = poll(lambda: "dos_fps=on" in dbg.as_user(f"cat {gconf}"), 6)
        res.check("...and keeps dos_fps=on in win16.conf, every program's", kept, dbg.as_user(f"cat {gconf}"))
        for _ in range(6):
            typed(qmp, "ver\r")
        rose = poll(lambda: (fps() or 0) > 0, 6)
        res.check("typing at the prompt is pictures: the figure rises above 0", rose, f"fps {fps()}")
        fell = poll(lambda: fps() == 0, 8)
        res.check("...and falls back to 0 once nothing changes", fell, f"fps {fps()}")
        typed(qmp, "cls\r")
        dbg.settle()
        qmp.combo(["ctrl", "f11"])
        off = poll(lambda: "dos_fps=off" in dbg.as_user(f"cat {gconf}"), 6)
        dbg.settle()
        after = screen_of(dbg, qmp, dbg.window(title), tmp, "fps2")
        n = foreign(after)
        res.check("Ctrl+F11 again takes it away: the corner only DOS's colours again, dos_fps=off", off and n == 0,
                  f"kept off {off}, {n} corner pixels in no DOS colour")
    finally:
        typed(qmp, "exit\r")
        poll(lambda: dbg.window(title) is None, 10)
        dbg.close_window(title)
        dbg.as_user(f"rm -f {conf}")
        # Left on by a failure between the presses it would cover every later DOS window's corner.
        if "dos_fps=on" in dbg.as_user(f"cat {gconf}"):
            dbg.as_user(f"grep -v dos_fps= {gconf} > {gconf}.t")
            dbg.as_user(f"mv {gconf}.t {gconf}")


def jit_switch(dbg, qmp, res, tmp):
    """Machine > Translate code (JIT): off live (the CPU thread drops the translated code), its checkmark gone, on
    live again, each kept as the program's jit=; a window started with it off turns it on only when reopened."""
    from PIL import Image
    prog, title = "vgademo.com", "VGADEMO.COM - DOS"
    conf = CONF.format(prog)
    path = os.path.join(tmp, "dos16_jit.png")

    def said(text):
        return poll(lambda: any(text in ln for ln in dbg.logs("w16: ", clear=False)), 8)

    def mark():                                        # the JIT row's checkmark: accent pixels left of its words
        if not menu_click(dbg, title, "menu.title 3") or not poll(lambda: "menu.item 0 1" in layout(dbg), 6):
            return None
        c, (x, y, w, h) = dbg.window(title)["content"], layout(dbg)["menu.item 0 1"]
        dbg.settle()
        qmp.screenshot(path)
        with Image.open(path) as im:
            px = [im.convert("RGB").getpixel((c["x"] + x + i, c["y"] + y + j)) for i in range(min(40, w)) for j in range(h)]
        return sum(b > 120 and b > r + 40 for r, g, b in px)

    def start(jit):
        dbg.as_user(f"printf 'scale=1\\njit={jit}\\n' > {conf}")
        dbg.logs("w16: ", clear=True)
        dbg.logs("w16-dos: layout ", clear=True)
        return dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)

    try:
        win = start("on")
        res.check(f"{prog} opens with the JIT on", win is not None, "no window")
        if not win:
            return
        on = mark()
        menu_click(dbg, title, "menu.item 0 1")       # off
        dropped, kept = said("the JIT off, its code dropped"), poll(lambda: "jit=off" in dbg.as_user(f"cat {conf}"), 6)
        off = mark()
        res.check("Machine > Translate code (JIT) shows its checkmark, and a click turns it off live -- the translated "
                  "code dropped, jit=off kept, the checkmark gone",
                  on is not None and on > 10 and dropped and kept and off == 0,
                  f"mark {on} -> {off}, dropped {dropped}, kept {kept}: {dbg.as_user(f'cat {conf}')!r}")
        menu_click(dbg, title, "menu.item 0 1")       # on again, live: this window started with it
        back = said("the JIT on from the next millisecond")
        kept = poll(lambda: "jit=on" in dbg.as_user(f"cat {conf}"), 6)
        res.check("...and a second click turns it on again live, jit=on kept", back and kept,
                  f"logged {back}, kept {kept}: {dbg.as_user(f'cat {conf}')!r}")
        dbg.close_window(title)
        poll(lambda: dbg.window(title) is None, 10)

        win = start("off")                            # the sandbox gives up executable memory at the start
        res.check(f"{prog} opens with the JIT off", win is not None, "no window")
        if not win:
            return
        menu_click(dbg, title, "menu.title 3")
        poll(lambda: "menu.item 0 1" in layout(dbg), 6)
        menu_click(dbg, title, "menu.item 0 1")
        later = said("jit on when reopened")
        live = any("the JIT on from the next" in ln for ln in dbg.logs("w16: ", clear=False))
        kept = poll(lambda: "jit=on" in dbg.as_user(f"cat {conf}"), 6)
        res.check("started with it off, the click keeps jit=on for when it is reopened and does not turn it on live",
                  later and not live and kept, f"logged {later}, live {live}, kept {kept}")
    finally:
        dbg.close_window(title)
        poll(lambda: dbg.window(title) is None, 10)
        dbg.as_user(f"rm -f {conf}")


def second_sound(dbg, qmp, res, tmp):
    """Machine > Second sound card > Gravis Ultrasound: kept as dos_sound2=gus for the next run, which makes the
    instrument files inside w16's sandbox and mounts them -- none of it done while the row says None."""
    prog, title = "vgademo.com", "VGADEMO.COM - DOS"
    conf, made = CONF.format(prog), "/home/user/.local/state/win16/ultrasound"

    def refused():
        return [ln for ln in dbg.send("sh dmesg").splitlines() if "refused path" in ln]

    def files():
        return dbg.as_user(f"ls {made}/ULTRASND/MIDI").count(".pat")

    try:
        dbg.as_user(f"rm -rf {made}")
        before = refused()
        dbg.as_user(f"printf 'scale=1\\n' > {conf}")
        LOG.clear()
        dbg.logs("w16-dos: layout ", clear=True)
        win = dbg.spawn(f"/bin/w16 {DIR}/{prog}", title)
        res.check(f"{prog} opens with no second sound card, and makes no instrument files", win is not None and
                  files() == 0, f"window {win is not None}, {files()} files")
        if not win:
            return
        menu_click(dbg, title, "menu.title 3")
        menu_click(dbg, title, "menu.item 0 6")
        dbg.settle()
        qmp.screenshot(os.path.join(tmp, "dos16_sound2.png"))
        menu_click(dbg, title, "menu.item 1 1")
        kept = poll(lambda: "dos_sound2=gus" in dbg.as_user(f"cat {conf}"), 10)
        res.check("Machine > Second sound card > Gravis Ultrasound is kept as dos_sound2=gus", kept,
                  dbg.as_user(f"cat {conf}"))
        poll(lambda: "menu.popup 0" not in layout(dbg), 6)
        menu_click(dbg, title, "menu.title 3")
        again = menu_click(dbg, title, "menu.item 0 11")   # Run again with these
        if poll(lambda: dbg.window("Run again") is not None, 6):   # it still runs: Enter ends it and runs it again
            dbg.settle()
            dbg.key(ord("\n"))
        n = poll(lambda: files() == 190 and "MADEFROM" in dbg.as_user(f"ls {made}/ULTRASND"), 40)
        log = [ln for ln in refused() if ln not in before]
        res.check("...and Run again with these makes its 190 instrument files, the sandbox refusing nothing",
                  again and n and not log, f"clicked {again}, {files()} files, {log[:3]}")
    finally:
        dbg.close_window(title)
        poll(lambda: dbg.window(title) is None, 10)
        dbg.as_user(f"rm -f {conf}")


def reduce_flicker(dbg, qmp, res, tmp):
    """blinkbox.com's box, gone for 2 retraces of every 6: View > Reduce flicker on Auto finds the program out,
    keeps dos_steady=on and shows the box in every screendump; Off lets it blink again; On holds it."""
    from PIL import Image
    prog, title = "blinkbox.com", "BLINKBOX.COM - DOS"
    conf = CONF.format(prog)
    path = os.path.join(tmp, "dos16_steady.png")
    SHOTS = 20                                         # a blinking box is in all of them once in 3000 runs

    def lacking(n, enough):                            # screendumps (never settled: it blinks) without the box
        p, gone = pic(dbg, title), 0
        x, y = p["x"] + p["w"] // 2, p["y"] + (p["h"] - status_h(dbg)) // 2
        for _ in range(n):
            qmp.screenshot(path, stable=False)
            with Image.open(path) as im:
                gone += min(im.convert("RGB").getpixel((x, y))) < 200
            if gone >= enough:
                break
        return gone

    def kept(word):
        return poll(lambda: f"dos_steady={word}" in dbg.as_user(f"cat {conf}"), 10)

    def choose(row):                                   # View > Reduce flicker > row (Auto, On, Off)
        menu_click(dbg, title, "menu.title 1")
        poll(lambda: "menu.item 0 2" in layout(dbg), 6)
        menu_click(dbg, title, "menu.item 0 2")
        poll(lambda: f"menu.item 1 {row}" in layout(dbg), 6)
        menu_click(dbg, title, f"menu.item 1 {row}")
        dbg.warp_cursor(qmp, 5, 5)
        poll(lambda: "menu.popup 0" not in layout(dbg), 6)

    try:
        status_h(dbg)                                  # measured first: it opens a window of its own
        dbg.as_user(f"printf 'scale=1\\n' > {conf}")
        LOG.clear()
        dbg.logs("w16-dos: layout ", clear=True)
        win = dbg.spawn(f"/bin/w16 {DIR}/{prog} f", title)
        res.check(f"{prog} opens", win is not None, "no window")
        if not win:
            return
        found = kept("on")
        n = lacking(SHOTS, 1)
        res.check("Reduce flicker on Auto finds a program blinking what it draws: dos_steady=on kept, the box in every "
                  "screendump", found and n == 0, f"kept {found}, {n} without the box: {dbg.as_user(f'cat {conf}')!r}")
        choose(2)
        off = kept("off")
        n = lacking(SHOTS * 3, 1)
        res.check("View > Reduce flicker > Off is kept, and the box blinks", off and n > 0,
                  f"kept {off}, {n} without the box")
        choose(1)
        on = kept("on")
        n = lacking(SHOTS, 1)
        res.check("...and On holds it again", on and n == 0, f"kept {on}, {n} without the box")
    finally:
        dbg.close_window(title)
        poll(lambda: dbg.window(title) is None, 10)
        dbg.as_user(f"rm -f {conf}")


CASES = ["hello", "typing", "prompt", "from_files", "graphics", "svga", "dpmi", "mouse", "mouse_lock", "mouse_ps2", "fullscreen",
         "himem_offer", "himem_prompt", "menu_resize", "snapshots", "snapshot_runs_on", "drives_keys", "drives_folders", "drives_floppy", "frame_rate", "cd_music", "jit_switch", "second_sound",
         "reduce_flicker"]


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--logs", default=None)
    ap.add_argument("--tmp", default=tempfile.gettempdir(), help="where screendumps go")
    ap.add_argument("--only", nargs="+", choices=CASES, metavar="CASE",
                    help="run these cases alone: " + ", ".join(CASES))
    args = ap.parse_args()
    want = set(args.only or CASES)
    port_guard.resolve_instance(args, "dos16_window_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    dbg.as_user("mkdir -p /home/user/.config/win16")
    try:
        if "hello" in want:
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
        if "typing" in want:
            typing(dbg, qmp, res, args.tmp)
        if "prompt" in want:
            prompt(dbg, qmp, res, args.tmp)
        if "from_files" in want:
            from_files(dbg, res)
        if "graphics" in want:
            graphics(dbg, qmp, res, args.tmp)
        if "svga" in want:
            svga(dbg, qmp, res, args.tmp)
        if "dpmi" in want:
            dpmi(dbg, qmp, res, args.tmp)
        if "mouse" in want:
            mouse(dbg, qmp, res, args.tmp)
        if "mouse_lock" in want:
            mouse_lock(dbg, qmp, res, args.tmp)
        if "mouse_ps2" in want:
            mouse_ps2(dbg, qmp, res, args.tmp)
        if "fullscreen" in want:
            fullscreen(dbg, qmp, res, args.tmp)
        if "himem_offer" in want:
            himem_offer(dbg, qmp, res, args.tmp)
        if "himem_prompt" in want:
            himem_prompt(dbg, qmp, res, args.tmp)
        if "menu_resize" in want:
            menu_resize(dbg, qmp, res, args.tmp)
        if "snapshots" in want:
            snapshots(dbg, qmp, res, args.tmp)
        if "snapshot_runs_on" in want:
            snapshot_runs_on(dbg, qmp, res, args.tmp)
        if "drives_keys" in want:
            drives_keys(dbg, qmp, res, args.tmp)
        if "drives_folders" in want:
            drives_folders(dbg, qmp, res, args.tmp)
        if "drives_floppy" in want:
            drives_floppy(dbg, qmp, res, args.tmp)
        if "jit_switch" in want:
            jit_switch(dbg, qmp, res, args.tmp)
        if "second_sound" in want:
            second_sound(dbg, qmp, res, args.tmp)
        if "reduce_flicker" in want:
            reduce_flicker(dbg, qmp, res, args.tmp)
        if "frame_rate" in want:
            frame_rate(dbg, qmp, res, args.tmp)
        if "cd_music" in want:
            cd_music(dbg, qmp, res, args.tmp)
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
