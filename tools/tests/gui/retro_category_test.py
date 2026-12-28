#!/usr/bin/env python3
"""Retro Launcher's sidebar: one row per game, categories over them, and the names shown.

WHAT IT CHECKS, on four DOS folders of one program each -- `games1` (HELLO.COM, given the name "Space game") in
Games, `mus1` and `mus2` (a PLAY.COM each: one player in two music disks' folders) in Music disks, and `loose`
(X.COM) in none:
  - the rows, from the `sidebar:` log line: a game outside any category first, then Games/ over Space game and Music
    disks/ over mus1 and mus2 -- the two PLAY.COMs named for their folders, HELLO.COM by its `launcher_name=`;
  - a category's name is in heavier strokes than the program under it (pixels);
  - choosing Music disks lists its two PLAY.COMs and nothing else; a search for "mus2" finds one, "space" HELLO.COM;
  - Left on the chosen Music disks closes it: its rows leave, `closed=0:Music disks` is kept, and a second start
    draws it closed;
  - X.COM's right-click menu, Category > Games, puts its folder there: `folder4_cat=Games`, the row under Games/;
  - dragging: X.COM dropped ONTO the closed Music disks is in it; Music disks dragged into the gap above Games moves
    its three folders ahead as one block; Space game dragged between All and Music disks leaves Games for none;
  - SEPARATE PROGRAMS: One entry for this folder unticked turns a game's row into a heading with its programs, kept
    as `mains=*GAME:folder`; the page's Undo takes that back, and so does the item, from any of its programs' pages:
    the game is the one it was, by the file kept, or by the rule where an older launcher kept none;
  - NESTED categories, six more folders with paths in folderN_cat (Games/Shooters, Games/Shooters/Retro, Games/RPG,
    Games, Demos, none): the sidebar nests them, a category as its full path ("Games/Shooters/"); choosing Games
    lists every program in it or below it (4, not Demos'), Games/Shooters its two; Left on Games hides everything
    below it, kept over a second start; Rename refuses a '/' and, given Arcade, re-prefixes every folder below
    it in win16.conf and carries its closed state (closed=0:Arcade); New sub-category... on Demos makes an empty
    Demos/Old/ row after its last child (empty=Demos/Old), and F.COM's Category > Demos > Old puts it there
    (folder6_cat=Demos/Old, empty= gone); Demos dragged onto Arcade nests with what is under it, and Arcade
    dragged onto its own Arcade/Shooters moves nothing;
  - with 120 folders, dragging the sidebar's thumb scrolls it and lists the folder again at most twice (the press
    and the release), not once per motion: a drag that listed fell behind the pointer on the ASUS.

  python3 tools/tests/gui/retro_category_test.py
Positive control (mutate.py): make prog_title() skip the dup_file rule -- the rows and the "mus2" search redden; make
build_sidebar() ignore cat_closed() (emit_cat()'s `closed`) -- the closed checks redden; make side_can_drop_on()
answer 0 -- the onto-a-category drag reddens; drop on_widget's MOTION/WHEEL skip for ID_SIDEBAR -- the thumb drag's
listing check reddens; take the '/' test out of cat_name_check() -- the "'/' is refused" check reddens; let
side_can_drop_on() and cat_place() take a category below itself -- the "onto its own Arcade/Shooters is refused" check
reddens; drop emit_cat()'s .bold -- the bold check reddens; make main_set() save nothing -- the mains= check reddens;
drop side_chosen()'s `toggled` -- the arrow check reddens; let conf_path() write '#' as it is -- the A#B.COM restart
check reddens.
"""

RUNNER = {
    "name": "retrocat",
    "covers": "Retro Launcher's sidebar: one row per game, categories, dragging, and the names programs are shown by",
}

import argparse
import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results, poll               # noqa: E402
from retro_ui import (PROG_DIR, STATE, TITLE, W16CONF, click_link, click_row, count, more_menu, open_launcher,  # noqa: E402
                      open_line, page, pick, row_at, row_h, rows, type_search, wait_rows)
from scroll_test import shot, thumb             # noqa: E402

FIX = "/home/user/catfix"
K_LEFT, K_RIGHT, K_ESC, K_ENTER = "0xf784", "0xf785", "0x1b", "0x0a"
NEST = [("sh1", "Games/Shooters"), ("retro1", "Games/Shooters/Retro"), ("rpg1", "Games/RPG"), ("g1", "Games"),
        ("demo1", "Demos"), ("loose2", None)]              # A.COM .. F.COM in them
WANT_NEST = ["All programs", "F.COM", "Games/", "Games/Shooters/", "A.COM", "Games/Shooters/Retro/", "B.COM",
             "Games/RPG/", "C.COM", "D.COM", "Demos/", "E.COM"]
MANY = 120               # folders: the thumb well under half the track, which thumb() needs
DRAG_STEPS = 24
BAR_IN = 4               # the floating bar stands off the sidebar's edge


def row_ink(img, x0, y0, rh):
    """How wide a row's letter strokes are from x0 on: the ink in a scan line's average run, by the row's darkest."""
    def dark(x, y):
        return 765 - sum(img.getpixel((x, y))[:3])
    px = [[dark(x, y) for x in range(x0, x0 + rh * 3)] for y in range(y0 + 3, y0 + rh - 3)]
    ground, peak = min(min(r) for r in px), max(max(r) for r in px)
    ink = runs = 0
    for r in px:
        was = 0
        for v in r:
            d = (v - ground) / max(1, peak - ground)
            on = d > 0.15
            ink += d if on else 0
            runs += on and not was
            was = on
    return ink / runs if runs else 0


def nest_fix(dbg):
    """Six DOS folders, a program each, in nested categories (NEST); no launcher state."""
    cmds = [f"rm -r {FIX}/nest", f"mkdir {FIX}/nest", f"rm {STATE}"]
    lines = [f"folders={len(NEST)}"]
    for i, (d, cat) in enumerate(NEST):
        cmds += [f"mkdir {FIX}/nest/{d}", f"cp /usr/share/w16/dos/hello.com {FIX}/nest/{d}/{chr(65 + i)}.COM"]
        lines.append(f"folder{i + 1}={FIX}/nest/{d}")
        if cat:
            lines.append(f"folder{i + 1}_cat={cat}")
    for c in cmds:
        dbg.send("sh " + c)
    dbg.write_lines(W16CONF, lines)


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--tmp", default=tempfile.gettempdir())
    args = ap.parse_args()
    port_guard.resolve_instance(args, "retro_category_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    print("retro_category: categories in Retro Launcher")

    def cat(path):
        return dbg.send("sh cat " + path)

    def conf_keys():
        return dict(ln.split("=", 1) for ln in cat(W16CONF).splitlines() if "=" in ln)

    def state_has(want, absent=None):
        return poll(lambda: (lambda t: want in t and not (absent and absent in t))(cat(STATE)), 6, 0.3)

    for cmd in (f"rm -r {FIX}", f"mkdir {FIX}", f"mkdir {FIX}/games1", f"mkdir {FIX}/mus1", f"mkdir {FIX}/mus2",
                f"mkdir {FIX}/loose", f"cp /usr/share/w16/dos/hello.com {FIX}/games1/HELLO.COM",
                f"cp /usr/share/w16/dos/hello.com {FIX}/mus1/PLAY.COM",
                f"cp /usr/share/w16/dos/hello.com {FIX}/mus2/PLAY.COM",
                f"cp /usr/share/w16/dos/hello.com {FIX}/loose/X.COM", f"rm -r {PROG_DIR}", f"rm {STATE}",
                f"mkdir {PROG_DIR}"):
        dbg.send("sh " + cmd)
    dbg.write_lines(W16CONF, ["folders=4", f"folder1={FIX}/games1", "folder1_cat=Games",
                              f"folder2={FIX}/mus1", "folder2_cat=Music disks",
                              f"folder3={FIX}/mus2", "folder3_cat=Music disks", f"folder4={FIX}/loose"])
    dbg.write_lines(f"{PROG_DIR}/home_user_catfix_games1_HELLO.COM.conf", ["launcher_name=Space game"])
    if not res.check("the Retro Launcher opens", open_launcher(dbg) is not None, "no window"):
        return res.finish("retro_category_test")

    # --- the rows: a game each, a category where its first folder would be ----------------------------------------
    want = ["All programs", "X.COM", "Games/", "Space game", "Music disks/", "mus1", "mus2"]
    res.check("a row a game: X.COM, Games/ over Space game, Music disks/ over mus1 and mus2",
              wait_rows(dbg, want) is not None, f"sidebar {rows(dbg)}")
    w, rh = dbg.widgets(TITLE)["folders"], row_h(dbg)
    dbg.warp_cursor(qmp, 2, 2)                       # no row hovered
    img, x0, y0 = shot(qmp, args.tmp), w["screen"]["x"], w["screen"]["y"]
    # A heading's name starts past its arrow, a program's past its tile.
    head, prog = (row_ink(img, x0 + rh, row_at(dbg, "Games/")[1] - rh // 2, rh),
                  row_ink(img, x0 + rh * 2, row_at(dbg, "Space game")[1] - rh // 2, rh))
    res.check("a category's name is bold: wider strokes than its program's", head > prog * 1.15,
              f"ink a run: Games {head:.2f}, Space game {prog:.2f}")

    # --- a category's programs, and the names ---------------------------------------------------------------------
    line = click_row(dbg, "Music disks/")
    res.check("Music disks lists its two folders' PLAY.COMs and nothing else",
              line is not None and (line["shown"], line["total"]) == (2, 2), f"list {line}")
    click_row(dbg, "All programs")
    got = type_search(dbg, "mus2")
    res.check("a search for mus2 finds one PLAY.COM: the two are named for their folders",
              got is not None and got["shown"] == 1 and got["selected"] == "PLAY.COM", f"search {got}")
    got = type_search(dbg, "space")
    res.check("the name given HELLO.COM in its settings file is what it is called",
              got is not None and got["shown"] == 1 and got["selected"] == "HELLO.COM", f"search {got}")
    dbg.key(K_ESC)
    wait_rows(dbg, want)

    # --- closing a category: its rows leave, and it stays closed ---------------------------------------------------
    click_row(dbg, "Music disks/")
    dbg.key(K_LEFT)
    shut = want[:5]
    res.check("Left on Music disks closes it: mus1 and mus2 leave the sidebar", wait_rows(dbg, shut) is not None,
              f"{rows(dbg)}")
    res.check("...and the launcher keeps it closed: closed=0:Music disks", state_has("closed=0:Music disks"),
              cat(STATE).strip())
    dbg.close_window(TITLE)
    open_launcher(dbg)
    res.check("a second start draws Music disks closed", wait_rows(dbg, shut) is not None, f"{rows(dbg)}")

    # --- Category > Games on X.COM's right-click menu: Change folder..., Rename..., Category > -, |, Games --------
    def ctx(label, *path):
        if not label.endswith(("/", ":")):           # a game's menu begins with Favourite and a line
            path = (path[0] + 2, *path[1:])
        return pick(dbg, lambda: dbg.rclick(*row_at(dbg, label)), *path)
    n = ctx("X.COM", 2, 2)
    res.check("X.COM's right-click menu has Category, which opens the categories", n == 2, f"{n} of 2 items found")
    ok = poll(lambda: conf_keys().get("folder4_cat") == "Games", 6, 0.3)
    res.check("Category > Games is saved: folder4_cat=Games", ok, f"{conf_keys()}")
    now = ["All programs", "Games/", "Space game", "X.COM", "Music disks/"]
    res.check("...and X.COM is listed under Games/", wait_rows(dbg, now) is not None, f"sidebar {rows(dbg)}")

    # --- dragging: a game onto a closed category, a category above another, a game out of its category -------------
    def drag(label, target, above, why, want_rows, want_conf):
        """`label` dropped on `target`, or into the gap `above` it."""
        x, y = row_at(dbg, label)
        _, ty = row_at(dbg, target)
        dbg.drag(x, y, x, ty - row_h(dbg) // 2 + 1 if above else ty, steps=12)
        ok = poll(lambda: rows(dbg) == want_rows and all(conf_keys().get(k) == v for k, v in want_conf.items()), 8, 0.3)
        res.check(why, ok, f"sidebar {rows(dbg)}; conf {conf_keys()}")
    drag("X.COM", "Music disks/", 0, "X.COM dropped onto the closed Music disks is in it: folder4_cat=Music disks",
         ["All programs", "Games/", "Space game", "Music disks/"], {"folder4_cat": "Music disks"})
    drag("Music disks/", "Games/", 1, "Music disks dragged above Games moves its folders as one: mus1 first in the list",
         ["All programs", "Music disks/", "Games/", "Space game"], {"folder1": f"{FIX}/mus1", "folder3": f"{FIX}/loose"})
    drag("Space game", "Music disks/", 1, "Space game dragged between All and Music disks leaves Games for no category",
         ["All programs", "Space game", "Music disks/"], {"folder1": f"{FIX}/games1"})
    res.check("...and its folder is in no category", "folder1_cat" not in conf_keys(), f"{conf_keys()}")

    # --- a folder's programs apart, and one entry again (the page's menu; a separator counts one) -------------------
    dbg.send(f"sh cp /usr/share/w16/dos/hello.com {FIX}/games1/SETUP.COM")
    dbg.close_window(TITLE)
    open_launcher(dbg)
    one, apart = ["All programs", "Space game", "Music disks/"], ["All programs", "games1:", "SETUP.COM", "Space game",
                                                                  "Music disks/"]
    res.check("a game's SETUP.COM gets no row of its own", wait_rows(dbg, one) is not None, f"{rows(dbg)}")
    click_row(dbg, "Space game")
    open_line(dbg, "files")
    p = poll(lambda: (lambda q: q if q and "others" in q["links"] else None)(page(dbg)), 6, 0.2)
    res.check("...it is behind the page's Files, in Other programs", p is not None and "others" in p["links"], f"{p}")
    more_menu(dbg, "One entry")
    res.check("One entry for this folder unticked: the folder is a heading over its two programs",
              wait_rows(dbg, apart) is not None, f"{rows(dbg)}")
    res.check("...and that is kept, with the game it was: mains=*HELLO.COM:games1",
              state_has(f"*HELLO.COM:{FIX}/games1"), cat(STATE).strip())
    p = page(dbg)
    res.check("...and its page says so, with Undo", p and "undo" in p["links"]
              and p["notices"] == ["Space game's programs are now shown separately."], f"{p}")
    click_link(dbg, "undo")
    ok = wait_rows(dbg, one) is not None
    p = poll(lambda: (lambda q: q if q and not q["notices"] else None)(page(dbg)), 6, 0.2)
    res.check("Undo: one entry again, the bar gone and nothing kept of the folder",
              ok and p and "mains=" not in cat(STATE), f"{rows(dbg)} {page(dbg)} {cat(STATE).strip()}")

    # From Setup's page: the game is the one it was, not the program the menu was opened on.
    def setup_then_tick(why):
        p = click_row(dbg, "SETUP.COM")
        more_menu(dbg, "One entry")
        ok = wait_rows(dbg, one) is not None
        res.check(why, ok and p and p["file"] == "SETUP.COM", f"{rows(dbg)} {p} {cat(STATE).strip()}")
    more_menu(dbg, "One entry")
    wait_rows(dbg, apart)
    setup_then_tick("ticked on SETUP.COM's page: Space game is the entry again, not SETUP.COM")
    dbg.close_window(TITLE)
    state = [ln for ln in cat(STATE).splitlines() if "=" in ln and not ln.startswith("mains=")]
    dbg.write_lines(STATE, state + [f"mains=*:{FIX}/games1"])
    open_launcher(dbg)
    wait_rows(dbg, apart)
    setup_then_tick("...and where an older launcher kept no game, the rule finds it")
    click_row(dbg, "Space game")
    more_menu(dbg, "One entry")
    wait_rows(dbg, apart)
    # The folder listed, then one of its programs' page: the list Esc goes back to is gone once it is one entry.
    click_row(dbg, "games1:")
    click_row(dbg, "Space game")
    more_menu(dbg, "One entry")
    res.check("One entry for this folder ticked undoes it", wait_rows(dbg, one) is not None, f"{rows(dbg)}")
    dbg.key(K_ESC)
    res.check("...and Esc still leaves the page, for All", poll(lambda: page(dbg) is None, 6, 0.2), f"{page(dbg)}")

    # --- a program behind a game: its page, and back by the game's own row, which is the chosen one all along -------
    def other(index, file):
        """The game's page, then its Other programs menu's item `index`, which is `file`: that one's page, or None."""
        click_row(dbg, rows(dbg)[1])
        open_line(dbg, "files")
        pick(dbg, lambda: click_link(dbg, "others"), index)
        return poll(lambda: (lambda p: p if p and p["file"] == file else None)(page(dbg)), 6, 0.2)
    res.check("Other programs opens SETUP.COM's page", other(0, "SETUP.COM") is not None, f"{page(dbg)}")
    p = click_row(dbg, "Space game")
    res.check("a click on the game's row goes back to its page", p is not None and p["file"] == "HELLO.COM", f"{page(dbg)}")

    # --- Rename... left as it is changes nothing: the name shown is the one offered ----------------------------------
    more_menu(dbg, "Rename")
    ok = dbg.wait_window("Rename", 10)
    dbg.key(K_ENTER)
    dbg.wait_gone("Rename", 5)
    given = cat(f"{PROG_DIR}/home_user_catfix_games1_HELLO.COM.conf")
    res.check("Rename... pressed Enter on: Space game is still its name, its folder given none",
              ok and rows(dbg) == one and "Space game" in given and "folder1_name" not in conf_keys(),
              f"{ok} {rows(dbg)} {given!r} {conf_keys()}")

    # --- a main program with a # in its name, which begins a comment in a settings file ---------------------------
    dbg.send(f"sh cp /usr/share/w16/dos/hello.com {FIX}/games1/A#B.COM")
    dbg.close_window(TITLE)
    open_launcher(dbg)
    p = other(1, "A#B.COM")
    if p:
        more_menu(dbg, "Make this")
    hashed = ["All programs", "A#B.COM", "Music disks/"]
    res.check("Make this the main program on A#B.COM makes it the folder's entry",
              p is not None and wait_rows(dbg, hashed) is not None, f"{p or page(dbg)} {rows(dbg)}")
    state_has("A%23B.COM")
    dbg.close_window(TITLE)
    open_launcher(dbg)
    res.check("...and a second start has it so", wait_rows(dbg, hashed) is not None, f"{rows(dbg)}; {cat(STATE).strip()}")

    # --- nested categories: paths in folderN_cat ----------------------------------------------------------------
    dbg.close_window(TITLE)
    nest_fix(dbg)
    open_launcher(dbg)
    res.check("nested paths in win16.conf: Games/ over Games/Shooters/ over A.COM and Games/Shooters/Retro/, then "
              "Games/RPG/ and D.COM, Demos/", wait_rows(dbg, WANT_NEST) is not None, f"sidebar {rows(dbg)}")
    line = click_row(dbg, "Games/")
    res.check("choosing Games lists the programs of every folder in it or below it (4), not Demos'",
              line is not None and (line["shown"], line["total"]) == (4, 4), f"list {line}")
    line = click_row(dbg, "Games/Shooters/")
    res.check("...and Games/Shooters lists A.COM and Retro's (2)",
              line is not None and (line["shown"], line["total"]) == (2, 2), f"list {line}")

    # --- a heading's arrow, clicked while the page of a game under it is shown ---------------------------------------
    shut = ["All programs", "F.COM", "Games/", "Demos/", "E.COM"]
    click_row(dbg, "D.COM")
    x, y = row_at(dbg, "Games/")
    x = dbg.widgets(TITLE)["folders"]["screen"]["x"] + row_h(dbg) // 3
    dbg.click(x, y)
    ok = wait_rows(dbg, shut) is not None
    p = page(dbg)
    res.check("Games' arrow closes it and leaves D.COM's page shown", ok and p is not None and p["title"] == "D.COM",
              f"{rows(dbg)} {p}")
    dbg.click(x, y)
    wait_rows(dbg, WANT_NEST)

    # --- closing a parent hides everything below it, and is kept ---------------------------------------------------
    click_row(dbg, "Games/")
    dbg.key(K_LEFT)
    res.check("Left on Games closes it: its sub-categories and their programs leave the sidebar",
              wait_rows(dbg, shut) is not None, f"{rows(dbg)}")
    dbg.close_window(TITLE)
    open_launcher(dbg)
    res.check("...and a second start draws Games closed, nothing below it", wait_rows(dbg, shut) is not None,
              f"{rows(dbg)}")

    # --- Rename on a category: '/' refused; the new name re-prefixes everything below it, closed kept ---------------
    def ask(title, text):
        """Types `text` into the name dialog `title` and presses Enter; the dialog's window if still open."""
        if not dbg.wait_window(title, 10):
            return "no dialog"
        for ch in text:
            dbg.key(ch, settle=False)
        dbg.key(K_ENTER)
        return dbg.window(title)

    res.check("Games' right-click menu has Rename...", ctx("Games/", 1) == 1, "no item 1")
    still = ask("Rename category", "A/B")
    res.check("a name with / in it is refused: the dialog stays open, nothing renamed",
              still not in (None, "no dialog") and conf_keys().get("folder4_cat") == "Games", f"{still}; {conf_keys()}")
    if still not in (None, "no dialog"):
        dbg.close_window("Rename category")       # as Cancel
    ctx("Games/", 1)
    ask("Rename category", "Arcade")
    want_conf = {"folder1_cat": "Arcade/Shooters", "folder2_cat": "Arcade/Shooters/Retro", "folder3_cat": "Arcade/RPG",
                 "folder4_cat": "Arcade", "folder5_cat": "Demos"}
    ok = poll(lambda: all(conf_keys().get(k) == v for k, v in want_conf.items()), 6, 0.3)
    res.check("Rename Games to Arcade re-prefixes every folder below it in win16.conf", ok, f"{conf_keys()}")
    res.check("...and Arcade is closed as Games was: closed=0:Arcade", state_has("0:Arcade", "0:Games"),
              cat(STATE).strip())
    arcade = [r.replace("Games/", "Arcade/", 1) for r in WANT_NEST]
    click_row(dbg, "Arcade/")
    dbg.key(K_RIGHT)
    res.check("...and Right opens it on the re-prefixed tree", wait_rows(dbg, arcade) is not None, f"{rows(dbg)}")

    # --- New sub-category... makes an empty row; Category puts a folder in it -------------------------------------
    res.check("Demos' right-click menu has New sub-category...", ctx("Demos/", 0) == 1, "no item 0")
    ask("New sub-category", "Old")
    old = arcade + ["Demos/Old/"]
    res.check("New sub-category Old shows Demos/Old/ after Demos' last child, nothing under it",
              wait_rows(dbg, old) is not None, f"{rows(dbg)}")
    res.check("...kept as an empty category: empty=Demos/Old", state_has("empty=Demos/Old"), cat(STATE).strip())
    # Change folder..., Rename..., Category > No category, a line, Arcade >, Demos > Demos, a line, Old
    n = ctx("F.COM", 2, 3, 2)
    res.check("F.COM's Category menu nests: Demos > Old", n == 3, f"{n} of 3 items found")
    ok = poll(lambda: conf_keys().get("folder6_cat") == "Demos/Old", 6, 0.3)
    res.check("Category > Demos > Old puts F.COM's folder in it: folder6_cat=Demos/Old", ok, f"{conf_keys()}")
    ok = poll(lambda: "empty=" not in cat(STATE), 6, 0.3)
    res.check("...and Old is no longer kept as empty", ok, cat(STATE).strip())

    # --- dragging a category onto another nests it; onto its own child is refused ---------------------------------
    nested = ["All programs"] + arcade[2:10] + ["Arcade/Demos/", "E.COM", "Arcade/Demos/Old/", "F.COM"]
    drag("Demos/", "Arcade/", 0, "Demos dragged onto Arcade nests in it, Old and F.COM along: "
         "folder6_cat=Arcade/Demos/Old", nested, {"folder5_cat": "Arcade/Demos", "folder6_cat": "Arcade/Demos/Old"})
    before, n = conf_keys(), count(dbg, "moved category")
    if rows(dbg) == nested:
        x, y = row_at(dbg, "Arcade/")
        dbg.drag(x, y, x, row_at(dbg, "Arcade/Shooters/")[1], steps=12)
    res.check("Arcade dragged onto its own Arcade/Shooters is refused: nothing moves",
              conf_keys() == before and rows(dbg) == nested and count(dbg, "moved category") == n,
              f"sidebar {rows(dbg)}; conf {conf_keys()}")

    # --- a thumb drag lists nothing again: every motion reaches on_widget ----------------------------------------
    dbg.close_window(TITLE)
    many = [f"{FIX}/many{i}" for i in range(MANY)]
    dbg.send("sh mkdir " + " ".join(many))
    dbg.write_lines(W16CONF, ["folders=%d" % MANY] + [f"folder{i + 1}={d}" for i, d in enumerate(many)])
    win = open_launcher(dbg)
    w = dbg.widgets(TITLE).get("folders") if win else None
    sx, sy, ww, wh = (w["screen"]["x"], w["screen"]["y"], w["w"], w["h"]) if w else (0, 0, 0, 0)
    top = thumb(shot(qmp, args.tmp), sx, sy, ww - BAR_IN, wh, inset=2) if w else None
    if res.check(f"{MANY} folders give the sidebar a thumb to drag", top is not None, f"widget {w}"):
        n = count(dbg, "folder:")
        bx, y0 = sx + ww - 2 - BAR_IN, sy + (top[0] + top[1]) // 2
        dbg.drag(bx, y0, bx, y0 + wh // 2, steps=DRAG_STEPS)
        moved = lambda t: t is not None and t[0] > top[0] + 20   # noqa: E731
        mid = poll(lambda: moved(thumb(shot(qmp, args.tmp), sx, sy, ww - BAR_IN, wh, inset=2)), 6, 0.3)
        res.check("dragging the sidebar's thumb scrolls it", mid, f"{top} -> no move")
        relisted = count(dbg, "folder:") - n
        res.check(f"...and its {DRAG_STEPS} motions list the folder again at most at the press and the release",
                  relisted <= 2, f"{relisted} 'folder:' lines")
    dbg.close_window(TITLE)
    for cmd in (f"rm -r {FIX}", f"rm -r {PROG_DIR}", f"rm {W16CONF}", f"rm {STATE}"):
        dbg.send("sh " + cmd)
    dbg.close()
    return res.finish("retro_category_test")


if __name__ == "__main__":
    sys.exit(main())
