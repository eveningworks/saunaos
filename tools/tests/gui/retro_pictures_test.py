#!/usr/bin/env python3
"""Retro Launcher's pictures: a program's own screen in place of its icon, kept by w16 as it runs.

WHAT IT CHECKS, on a folder of three programs -- vgademo.com (mode 13h's palette standing still: a title screen),
WORDS.BAT (a screen of text) and hello.exe (a Windows program) -- each run from the launcher:
  - before any run each has its icon; after vgademo's, `NAME.title.qoi` is there and no scene, and its page shows the
    palette over the whole 4:3 frame, sidebar row and tile too (their colours, by pixels), WORDS.BAT's row still an icon;
  - the DOS window's Program > Use this picture keeps the 16 bars it shows then, and the launcher draws those;
  - Automatic picture, in the menu beside Run, takes them away: the palette again;
  - WORDS.BAT's scene is its text, not the empty screen; Keep this picture makes it the person's own;
  - a Windows program's is its window, whole: the tile's ground is seen round it;
  - Home's and a folder's tiles are 4:3.
The choice among a run's screens is tools/hostchecks/dos16_hostcheck.py's ("picture").

  python3 tools/tests/gui/retro_pictures_test.py [--shots DIR]
Positive control (mutate.py): make rpic_find() answer -1 -- every picture check reddens; make rpic_find() look for the
title before the person's own -- the Use this picture check reddens; drop pics_changed() from on_focus() -- the first
run's picture is not seen.
"""

RUNNER = {
    "name": "retropics",
    "covers": "Retro Launcher's pictures: a title screen, a scene, a window, the person's own, on page, tile and row",
}

import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results, poll               # noqa: E402
from dos16_window_test import layout, menu_click   # noqa: E402
from retro_ui import (STATE, TITLE, W16CONF, click_row, count, last, more_menu, open_launcher, page, row_at,  # noqa: E402
                      row_h)

FIX = "/home/user/picfix"
KEPT = "/home/user/.local/state/win16"
KEY = f"{KEPT}/home_user_picfix_"
ICON_GROUND = 190                                  # a tile's pale ground: every channel over it


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--shots", default=os.environ.get("RETROPICS_SHOTS"),
                    help="keep a screenshot of each step in this folder (or $RETROPICS_SHOTS, through gui_regress.py)")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "retro_pictures_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    from PIL import Image
    print("retro_pictures: a program's own screen in Retro Launcher")
    for cmd in (f"rm -r {FIX}", f"mkdir {FIX}", f"cp /usr/share/w16/dos/vgademo.com {FIX}/VGADEMO.COM",
                f"cp /usr/share/w16/hello.exe {FIX}/WINHELLO.EXE", f"rm {STATE}"):
        dbg.send("sh " + cmd)
    for name in ("VGADEMO.COM", "WORDS.BAT", "WINHELLO.EXE"):
        for ext in ("last", "own.qoi", "title.qoi", "scene.qoi"):
            dbg.send(f"sh rm {KEY}{name}.{ext}")
    dbg.write_lines(f"{FIX}/WORDS.BAT", ["@ECHO OFF"] + ["ECHO " + "#" * 60] * 20)
    dbg.write_lines(W16CONF, ["folders=1", f"folder1={FIX}"])
    shots = [0]

    def shot(name):
        """The settled screen, the pointer out of the way."""
        dbg.warp_cursor(qmp, 2, 2)
        dbg.settle()
        shots[0] += 1
        path = os.path.join(args.shots or os.environ.get("TMPDIR", "/tmp"), f"retropics_{os.getpid()}_{shots[0]}_{name}.png")
        qmp.screenshot(path)
        im = Image.open(path).convert("RGB")
        if not args.shots:
            os.unlink(path)
        return im

    def kept(name):
        """Which pictures of `name` are there: {"title", "scene", "own"}."""
        ls = dbg.send(f"sh ls {KEPT}")
        return {k for k in ("title", "scene", "own") if f"home_user_picfix_{name}.{k}.qoi" in ls}

    def row_colours(im, name):
        """The colours of `name`'s sidebar tile, along its middle."""
        side = dbg.widgets(TITLE)["folders"]["screen"]
        y = row_at(dbg, name)[1]
        return [im.getpixel((x, y + dy)) for x in range(side["x"] + 8, side["x"] + 75) for dy in range(-10, 11, 2)]

    def vivid(px):
        """Pixels no icon tile, text or selection has: strong colours that are not the desktop's blues."""
        return sum(1 for r, g, b in px if max(r, g, b) - min(r, g, b) > 110 and max(r, g) > b)

    def frame(im):
        """The page's picture frame as an image: `layout shot X Y W H`, window content coordinates."""
        c = dbg.window(TITLE)["content"]
        x, y, w, h = (int(v) for v in last(dbg, "layout shot ").split()[:4])
        return im.crop((c["x"] + x, c["y"] + y, c["x"] + x + w, c["y"] + y + h))

    def said(what):
        return any(what in ln for ln in dbg.logs("w16: ", clear=False))

    def run_it(name, window, until, then=None):
        """`name` run from its page and its window closed again once until() holds; the page after."""
        click_row(dbg, name)
        n = count(dbg, "pictures seen ")
        dbg.click(*dbg.widget_center("run", TITLE))
        if not res.check(f"{name} runs in its window", dbg.wait_window(window) is not None, f"no {window!r}"):
            return None
        ok = poll(until, 60, 0.5)
        if then:
            then()
        dbg.close_window(window)
        dbg.wait_gone(window, 10)
        seen = poll(lambda: count(dbg, "pictures seen ") > n, 10, 0.2)
        dbg.settle()
        return ok and seen

    if not res.check("the Retro Launcher opens", open_launcher(dbg) is not None, "no window"):
        return res.finish("retro_pictures_test")
    click_row(dbg, "VGADEMO.COM")
    im = shot("before")
    res.check("before any run: icons", vivid(row_colours(im, "VGADEMO.COM")) == 0 and last(dbg, "layout shot ") is None,
              f"{vivid(row_colours(im, 'VGADEMO.COM'))} vivid in the row, shot {last(dbg, 'layout shot ')}")

    # --- a title screen ---------------------------------------------------------------------------------------------
    demo = "VGADEMO.COM - DOS"
    ok = run_it("VGADEMO.COM", demo, lambda: said("VGADEMO.COM: a title screen seen"))
    res.check("vgademo's palette, standing still, is its title: kept, with no scene", ok and kept("VGADEMO.COM") == {"title"},
              f"kept {kept('VGADEMO.COM')}")
    im = shot("title")
    row = vivid(row_colours(im, "VGADEMO.COM"))
    res.check("its row in the sidebar has it, WORDS.BAT's still its icon", row > 5 and vivid(row_colours(im, "WORDS.BAT")) == 0,
              f"{row} vivid, WORDS.BAT {vivid(row_colours(im, 'WORDS.BAT'))}")
    f = frame(im)
    # The 16 x 16 swatches of 320x200 stretched to the frame: swatch 4 (red) and 2 (green) in its first row, 12 lines high.
    at = lambda f, col, line: f.getpixel(((col * 20 + 10) * f.width // 320, line * f.height // 200))
    r, g = at(f, 4, 6), at(f, 2, 6)
    res.check("the page draws it over the whole frame, 4:3", r[0] > 140 and r[1] < 40 and g[1] > 140 and g[0] < 40
              and abs(f.width * 3 - f.height * 4) <= 6, f"red {r}, green {g}, frame {f.size}")

    # --- the person's own -------------------------------------------------------------------------------------------
    def bars():
        c = dbg.window(demo)["content"]
        qmp.send_key("x")                                     # its second screen: mode 12h's 16 bars, 40 wide
        poll(lambda: shot("bars").getpixel((c["x"] + 4 * 40 + 20, c["y"] + c["h"] // 2)) == (170, 0, 0), 15)
        menu_click(dbg, demo, "menu.title 0")
        poll(lambda: "menu.item 0 2" in layout(dbg), 6)
        menu_click(dbg, demo, "menu.item 0 2")                # Use this picture
        poll(lambda: "own" in kept("VGADEMO.COM"), 10, 0.3)

    run_it("VGADEMO.COM", demo, lambda: dbg.window(demo), bars)
    res.check("Program > Use this picture keeps the screen shown then", kept("VGADEMO.COM") == {"title", "own"},
              f"kept {kept('VGADEMO.COM')}")
    f2 = frame(shot("own"))
    res.check("...and the page draws it, not the title", f2.size == f.size and at(f2, 4, 100) != at(f, 4, 100)
              and at(f2, 4, 100)[0] > 140, f"{at(f2, 4, 100)}, the title {at(f, 4, 100)}")
    n = count(dbg, "pictures seen ")
    ok = more_menu(dbg, "Automatic picture")
    poll(lambda: count(dbg, "pictures seen ") > n, 8, 0.2)
    f3 = frame(shot("automatic"))
    res.check("Automatic picture, beside Run: the title again", ok and kept("VGADEMO.COM") == {"title"} and f3.tobytes() == f.tobytes(),
              f"kept {kept('VGADEMO.COM')}, {at(f3, 4, 100)}")
    res.check("...and it is no longer in the menu", not more_menu(dbg, "Automatic picture"), "still there")

    # --- a scene, of text -------------------------------------------------------------------------------------------
    run_it("WORDS.BAT", "WORDS.BAT - DOS", lambda: said("WORDS.BAT ended"))
    f = frame(shot("text"))
    lit = sum(1 for p in f.getdata() if min(p) > 60) * 100 // (f.width * f.height)
    res.check("WORDS.BAT's is a scene, its text on black", kept("WORDS.BAT") == {"scene"} and 5 < lit < 80, f"{kept('WORDS.BAT')}, {lit}% lit")
    ok = more_menu(dbg, "Keep this picture")
    got = poll(lambda: kept("WORDS.BAT") == {"own"}, 6, 0.3)
    res.check("Keep this picture makes the scene the person's own", ok and got, f"kept {kept('WORDS.BAT')}")

    # --- a Windows program's window ---------------------------------------------------------------------------------
    before = {w["title"] for w in dbg.windows()}
    click_row(dbg, "Hello")
    n = count(dbg, "pictures seen ")
    dbg.click(*dbg.widget_center("run", TITLE))
    win = poll(lambda: next((w["title"] for w in dbg.windows() if w["title"] not in before), None), 20, 0.3)
    if res.check("the Windows sample opens", win is not None, f"{before}"):
        dbg.settle()
        dbg.close_window(win)
        dbg.wait_gone(win, 10)
        poll(lambda: count(dbg, "pictures seen ") > n, 10, 0.2)
        f = frame(shot("window"))
        edge, mid = f.getpixel((3, f.height // 2)), f.getpixel((f.width // 2, f.height // 2))
        res.check("its window is its picture, whole, on the tile's pale ground", kept("WINHELLO.EXE") == {"scene"}
                  and min(edge) > ICON_GROUND and edge != mid, f"{kept('WINHELLO.EXE')}, edge {edge}, middle {mid}")

    # --- the tiles --------------------------------------------------------------------------------------------------
    click_row(dbg, "All programs")
    im = shot("list")
    g = dbg.widgets(TITLE)["programs"]
    tw, th = (int(v) for v in last(dbg, "layout tile ").split())
    box = im.crop((g["screen"]["x"], g["screen"]["y"], g["screen"]["x"] + g["w"], g["screen"]["y"] + g["h"]))
    res.check("the list's tiles are 4:3, vgademo's palette in one", abs(tw * 3 - th * 4) <= 4 and vivid(box.getdata()) > 200,
              f"tile {tw}x{th}, {vivid(box.getdata())} vivid")

    dbg.close_window(TITLE)
    for cmd in (f"rm -r {FIX}", f"rm {W16CONF}", f"rm {STATE}"):
        dbg.send("sh " + cmd)
    dbg.close()
    return res.finish("retro_pictures_test")


if __name__ == "__main__":
    sys.exit(main())
