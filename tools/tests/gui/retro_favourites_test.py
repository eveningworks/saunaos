#!/usr/bin/env python3
"""Retro Launcher's Favourites, Home's shelves, and a category's page under its sub-categories.

WHAT IT CHECKS, on ten one-program folders -- one in Games, three in Games/Arcade, five in Games/Shooters, one in no
category -- three of them run before:
  - Home without a favourite: Last played, then the games, no shelf of favourites; the Favourites page says how to make one;
  - the star beside Run turns gold and is kept; the shelf comes between the two, and its heading opens the page of them;
  - the star on a picture: its tile stays under the pointer though a shelf came in above it; Ctrl+D on the chosen
    tile, and Favourite in a picture's and in a sidebar row's right-click menu;
  - a program given a setting of its own is its folder's game, one whose DOS window kept something is not;
  - another main program for the folder, and a second start, keep the star;
  - Games' page: its own program, then each sub-category's under a heading, in the sidebar's order; Down goes over a
    heading and Up back; a heading opens that sub-category, from its top; Sort: Name is a menu, and orders every group;
  - a search is one list;
  - the Details view has Home's shelves over its table, and one chosen program between them.

  python3 tools/tests/gui/retro_favourites_test.py [--shots DIR]
Positive control (mutate.py): make find_entries() leave `fav` 0 -- the shelf's checks redden; take `g_grid.scroll += y1 -
y0` out of fav_toggle() -- "stays under the pointer" reddens; make group_of() answer -1 -- the headings' checks redden;
make row_step() answer s -- the keys' redden; give build_view() the chosen program without g_kept -- "another game put in
Games" reddens; make read_kept() leave `own` 0, or w16_prefs_chosen() answer all that is overridden -- the game with
a setting of its own, or the DOS window's, reddens.
"""

RUNNER = {
    "name": "retrofavourites",
    "covers": "Retro Launcher's favourites, Home's shelves and a category's page under its sub-categories",
}

import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from PIL import Image                           # noqa: E402
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results, poll               # noqa: E402
from retro_ui import (STATE, TITLE, W16CONF, click_row, count, heading, last, list_line, menu_item,  # noqa: E402
                      open_launcher, page, pick, row_at, rows, shelves, type_search)

FIX = "/home/user/ff"
REC = "/home/user/.local/state/win16/home_user_ff_"
CATS = [("SOLO", "Games"), ("ANTS", "Games/Arcade"), ("BALLS", "Games/Arcade"), ("CARS", "Games/Arcade"),
        ("DOOR", "Games/Shooters"), ("EAGLE", "Games/Shooters"), ("FORT", "Games/Shooters"), ("GUNS", "Games/Shooters"),
        ("HAWK", "Games/Shooters"), ("PLAIN", "")]
K_ESC, K_DOWN, K_UP = "0x1b", "0xf781", "0xf780"


def gold(px):
    r, g, b = px[:3]
    return r > 200 and 150 < g < 215 and b < 130


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--shots", help="keep a screenshot of each page here")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "retro_favourites_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    print("retro_favourites: favourites, shelves and groups")

    def sh(cmd):
        return dbg.send("sh " + cmd)

    def shot(name, park=True):
        if park:
            dbg.warp_cursor(qmp, 2, 2)
            dbg.settle()
        path = os.path.join(args.shots or os.environ.get("TMPDIR", "/tmp"), f"retrofav_{os.getpid()}_{name}.png")
        qmp.screenshot(path)
        im = Image.open(path).convert("RGB")
        if not args.shots:
            os.unlink(path)
        return im

    def golds(im, box):
        x, y, w, h = box
        return sum(gold(im.getpixel((i, j))) for i in range(x, x + w) for j in range(y, y + h))

    def said(what, n):
        return poll(lambda: last(dbg, "favourite ", n) == what, 6, 0.2)

    def shelf(name, test, timeout=6):
        """Section `name` once test() holds of it, else what the sections are."""
        return poll(lambda: (lambda s: s if s and test(s) else None)(shelves(dbg).get(name)), timeout, 0.2)

    sh(f"rm -r {FIX}")
    sh(f"rm {STATE}")
    for d in ["", *(f"/{n}" for n, _ in CATS)]:
        dbg.as_user(f"mkdir -p {FIX}{d}")
    dbg.as_user("mkdir -p /home/user/.local/state/win16")
    dbg.as_user("mkdir -p /home/user/.config/win16")
    conf = [f"folders={len(CATS)}"]
    for i, (n, cat) in enumerate(CATS, 1):
        dbg.as_user(f"cp /usr/share/w16/dos/hello.com {FIX}/{n}/{n}.COM")
        conf += [f"folder{i}={FIX}/{n}"] + ([f"folder{i}_cat={cat}"] if cat else [])
    dbg.as_user(f"cp /usr/share/w16/dos/hello.com {FIX}/SOLO/OTHER.COM")
    dbg.write_lines(W16CONF, conf)
    for n, when in (("SOLO", 1798000000), ("GUNS", 1798200000), ("BALLS", 1798100000)):
        sh(f"write {REC}{n}_{n}.COM.last {when} ended")
    if not res.check("the Retro Launcher opens", open_launcher(dbg) is not None, "no window"):
        return res.finish("retro_favourites_test")

    # --- none yet ---------------------------------------------------------------------------------------------------
    s = shelves(dbg)
    res.check("Home without a favourite: Last played, newest first, then the games", list(s) == ["Last played", "Games"]
              and s["Last played"]["first"] == "GUNS.COM" and s["Last played"]["count"] == 3 and s["Games"]["count"] == 10, f"{s}")
    shot("home-none")
    click_row(dbg, "Favourites")
    s = shelves(dbg)
    res.check("the Favourites page says how one is made", list(s) == ["Favourites"] and "star" in s["Favourites"]["note"], f"{s}")
    shot("favourites-none")

    # --- the star beside Run -------------------------------------------------------------------------------------------
    click_row(dbg, "PLAIN")
    b = dbg.widgets(TITLE)["run-star"]["screen"]
    box = (b["x"], b["y"], dbg.widgets(TITLE)["run-star"]["w"], dbg.widgets(TITLE)["run-star"]["h"])
    before = golds(shot("page"), box)
    n = count(dbg, "favourite ")
    dbg.click(*dbg.widget_center("run-star", TITLE))
    ok = said("on PLAIN.COM", n)
    after = golds(shot("page-starred"), box)
    res.check("the star beside Run turns gold, and is kept", ok and before == 0 and after > 40
              and f"favourites={FIX}/PLAIN/PLAIN.COM" in sh("cat " + STATE), f"{before} -> {after} gold, {sh('cat ' + STATE)}")
    click_row(dbg, "Home")
    s = shelves(dbg)
    res.check("Home has a shelf of it, between Last played and the games", list(s) == ["Last played", "Favourites", "Games"]
              and s["Favourites"]["count"] == 1 and s["Favourites"]["first"] == "PLAIN.COM", f"{s}")
    dbg.click(*heading(dbg, "Favourites"))
    s = poll(lambda: (lambda d: d if list(d) == ["Favourites"] else None)(shelves(dbg)), 6, 0.2)
    res.check("a click on its heading opens the Favourites page", s and s["Favourites"]["note"] == "1 program", f"{shelves(dbg)}")
    n = count(dbg, "favourite ")
    click_row(dbg, "PLAIN")
    dbg.click(*dbg.widget_center("run-star", TITLE))
    res.check("the star again takes it off", said("off PLAIN.COM", n) and "favourites=" not in sh("cat " + STATE), sh("cat " + STATE))

    # --- the star on a picture -------------------------------------------------------------------------------------------
    def star_at(pic):
        """The middle of the star on a picture: 34 across, 8 in, 7 apart, before the gear and Run."""
        return pic[0] + pic[2] - 8 - 17 - 2 * 41, pic[1] + pic[3] - 8 - 17

    def press(x, y, button="left"):
        dbg.warp_cursor(qmp, x, y)
        dbg.settle()
        qmp.mouse_down(button)
        qmp.mouse_up(button)
        dbg.settle()
    click_row(dbg, "Home")
    first = shelves(dbg)["Games"]
    n = count(dbg, "favourite ")
    press(*star_at(first["pic"]))
    ok = said("on " + first["first"], n)
    now = shelf("Games", lambda d: d["first"] != "-") or {}
    res.check("the star on a picture: on, no page opened, and its tile stays under the pointer", ok and page(dbg) is None
              and now.get("pic") == first["pic"] and "Favourites" in shelves(dbg), f"{first} -> {now}")
    im = shot("picture-starred", park=False)
    x, y = star_at(first["pic"])
    fav = shelves(dbg)["Favourites"]["pic"]
    res.check("...gold there, and after its name on the shelf", golds(im, (x - 12, y - 12, 24, 24)) > 30
              and golds(im, (fav[0], fav[1] + fav[3] + 4, fav[2], 22)) > 20, f"star at {x}, {y}; the shelf's tile {fav}")

    # --- Ctrl+D, and the right-click menus --------------------------------------------------------------------------------
    n = count(dbg, "favourite ")
    dbg.key("0x04", mods="ctrl")
    res.check("Ctrl+D takes the chosen tile's off", said("off " + first["first"], n), f"{last(dbg, 'favourite ')}")
    pic = (shelf("Games", lambda d: d["first"] != "-") or first)["pic"]
    n, m = count(dbg, "favourite "), count(dbg, "page menu ")
    dbg.logs("retrolauncher: layout ctxmenu", clear=True)
    press(pic[0] + 20, pic[1] + 20, "right")
    menu = poll(lambda: last(dbg, "page menu ", m), 6, 0.2) or ""
    at = poll(lambda: menu_item(dbg, 0, 0), 6, 0.2)
    if at:
        dbg.click(*at)
    res.check("a right click on a picture: its page's menu, Favourite first, its folder's commands in it", menu.startswith("Favourite|")
              and "|Category|" in menu and "|Remove from the list|" in menu and said("on " + first["first"], n),
              f"{menu} {last(dbg, 'favourite ')}")
    n = count(dbg, "favourite ")
    dbg.logs("retrolauncher: layout ctxmenu", clear=True)
    press(*row_at(dbg, "PLAIN"), "right")
    at = poll(lambda: menu_item(dbg, 0, 0), 6, 0.2)
    if at:
        dbg.click(*at)
    res.check("a right click on a game in the sidebar has it too", said("on PLAIN.COM", n), f"{last(dbg, 'favourite ')}")

    # --- another main program, a second start -----------------------------------------------------------------------------
    def again():
        dbg.close_window(TITLE)
        dbg.wait_gone(TITLE, 8)
    own = "/home/user/.config/win16/home_user_ff_SOLO_OTHER.COM.conf"
    for line, game, what in (("dos_fullscreen=on", "SOLO", "what a DOS window keeps by itself makes no program the game"),
                             ("dos_speed=8088", "OTHER.COM", "a folder's only program with a setting somebody chose is its game")):
        again()
        dbg.write_lines(own, [line])
        open_launcher(dbg)
        got = [r for r in rows(dbg) or [] if r in ("SOLO", "OTHER.COM")]
        res.check(what, got == [game], f"{got}")
    again()
    sh(f"rm {own}")
    dbg.write_lines(STATE, [f"mains=OTHER.COM:{FIX}/SOLO", "gameinfo=not-now", f"favourites={FIX}/SOLO/SOLO.COM|/gone/X.COM"])
    open_launcher(dbg)
    s = shelves(dbg).get("Favourites") or {}
    res.check("a second start has them, a folder's new main program with the old one's star, a file gone in none",
              s.get("count") == 1 and s.get("first") == "OTHER.COM", f"{shelves(dbg)}")
    shot("home")

    # --- the Details view: the shelves over the table ----------------------------------------------------------------------
    def details(on):
        for key in ("0xf793", "V", "D" if on else "I"):
            dbg.key(key)
        return poll(lambda: ("programs-table" in dbg.widgets(TITLE)) == on, 6, 0.2)
    details(True)
    s, w = shelves(dbg), dbg.widgets(TITLE)
    big = dbg.window(TITLE)["content"]["h"]
    res.check("Details on Home: its shelves over the table, neither over the other", s and "Games" not in s
              and list(s) == ["Last played", "Favourites"][:len(s)] and w["programs"]["y"] + w["programs"]["h"] <= w["programs-table"]["y"]
              and w["programs-table"]["h"] >= 150, f"{s} in {big}: {w.get('programs')} {w.get('programs-table')}")
    shot("home-details")
    t = w["programs-table"]["screen"]
    dbg.click(t["x"] + 60, t["y"] + 60)
    n = count(dbg, "favourite ")
    dbg.key("0x04", mods="ctrl")
    row = poll(lambda: last(dbg, "favourite ", n), 6, 0.2)
    dbg.key("0x04", mods="ctrl")
    pic = shelves(dbg)["Last played"]["pic"]
    dbg.click(pic[0] + 20, pic[1] + 20)
    p = poll(lambda: page(dbg), 6, 0.2)
    dbg.key(K_ESC)
    poll(lambda: page(dbg) is None, 6, 0.2)
    dbg.key("0x04", mods="ctrl")
    res.check("...a command is for the row chosen last, or the picture", row and p and p["file"] == "GUNS.COM" and not row.endswith("GUNS.COM")
              and poll(lambda: last(dbg, "favourite ") == "on GUNS.COM", 6, 0.2), f"{row}, {p and p['file']}, {last(dbg, 'favourite ')}")
    dbg.key("0x04", mods="ctrl")
    res.check("back among icons the games are on the page again", details(False) and "Games" in shelves(dbg), f"{shelves(dbg)}")

    # --- a category's page ---------------------------------------------------------------------------------------------
    click_row(dbg, "Games/")
    s = shelves(dbg)
    side = [r[len("Games/"):-1] for r in (last(dbg, "sidebar: ") or "").split(", ") if r.startswith("Games/") and r != "Games/"]
    res.check("Games: its own program, then each sub-category's under its heading, in the sidebar's order",
              list(s) == ["Games", *side] and side == ["Arcade", "Shooters"] and [d["count"] for d in s.values()] == [1, 3, 5]
              and s["Games"]["note"] == "9 programs" and s["Shooters"]["note"] == "5", f"{s} sidebar {side}")
    shot("category")
    # Its own program's page and back: the list has the keys, that program chosen.
    pic = s["Games"]["pic"]
    dbg.click(pic[0] + 20, pic[1] + 20)
    poll(lambda: page(dbg), 6, 0.2)
    dbg.key(K_ESC)
    poll(lambda: page(dbg) is None, 6, 0.2)

    def chosen():
        return int(last(dbg, "layout programs.selected ") or -1)
    dbg.key(K_DOWN)
    down = chosen()
    dbg.key(K_UP)
    up = chosen()
    res.check("Down from its own program goes over the heading to the first of Arcade, Up back", (down, up) == (1, 0), f"{down}, {up}")

    # A folder changed reads every program again: the list's first is not the page's, and the chosen one stays chosen.
    n = count(dbg, "favourite ")
    pick(dbg, lambda: dbg.rclick(*row_at(dbg, "PLAIN")), 4, 2, 0)   # Category > Games > itself
    dbg.settle()
    moved = shelf("Games", lambda d: d["count"] == 2)
    dbg.key("0x04", mods="ctrl")
    res.check("another game put in Games: the chosen one is still what Ctrl+D is for", moved and said("off OTHER.COM", n),
              f"{shelves(dbg)} {last(dbg, 'favourite ')}")

    # --- Sort ----------------------------------------------------------------------------------------------------------
    dbg.logs("retrolauncher: layout ctxmenu", clear=True)
    dbg.click(*heading(dbg, "Games", "action"))
    at = poll(lambda: menu_item(dbg, 0, 5), 6, 0.2)      # Last run
    if at:
        shot("sort-menu", park=False)
        dbg.click(*at)
    line = poll(lambda: (lambda d: d if d and d["key"] == "last" else None)(list_line(dbg, "sort")), 6, 0.2)
    s = shelves(dbg)
    first = [s.get(k, {}).get("first") for k in ("Arcade", "Shooters")]
    dbg.logs("retrolauncher: layout ctxmenu", clear=True)
    dbg.click(*heading(dbg, "Games", "action"))
    at = poll(lambda: menu_item(dbg, 0, 11), 6, 0.2)     # Descending
    if at:
        dbg.click(*at)
    s = poll(lambda: (lambda d: d if d.get("Shooters", {}).get("first") != first[1] else None)(shelves(dbg)), 6, 0.2) or shelves(dbg)
    first2 = [s.get(k, {}).get("first") for k in ("Arcade", "Shooters")]
    res.check("Sort: Last run orders each group by it, one way and the other", line is not None
              and "BALLS.COM" in (first[0], first2[0]) and "GUNS.COM" in (first[1], first2[1]) and first != first2, f"{first} {first2}")

    # --- a heading's click, and a search ---------------------------------------------------------------------------------
    dbg.click(*heading(dbg, "Shooters"))
    s = poll(lambda: (lambda d: d if list(d) == ["Shooters"] else None)(shelves(dbg)), 6, 0.2)
    res.check("a heading opens its sub-category, from its top", s and s["Shooters"]["count"] == 5
              and heading(dbg, "Shooters") is not None, f"{shelves(dbg)}")
    click_row(dbg, "Home")
    type_search(dbg, "a")
    s = shelves(dbg)
    res.check("a search is one list", list(s) == ["Search results"] and "match" in s["Search results"]["note"], f"{s}")

    dbg.close_window(TITLE)
    for cmd in (f"rm -r {FIX}", f"rm {W16CONF}", f"rm {STATE}"):
        sh(cmd)
    dbg.close()
    return res.finish("retro_favourites_test")


if __name__ == "__main__":
    sys.exit(main())
