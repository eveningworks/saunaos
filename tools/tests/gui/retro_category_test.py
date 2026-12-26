#!/usr/bin/env python3
"""Retro Launcher's categories: folders grouped in the sidebar, a category's programs, and the names shown.

WHAT IT CHECKS, on four DOS folders -- `games1` (HELLO.COM) in Games, `mus1` and `mus2` (a PLAY.COM each: one
player in two music disks' folders) in Music disks, and `loose` (X.COM) in none:
  - the sidebar, from its `sidebar:` log line: MS-DOS lists All, Games/ over games1, Music disks/ over mus1 and
    mus2, then loose -- a category's row where its first folder would be, its folders under it;
  - the groups stand out: the two section headings are a band across the sidebar and no row below them is, and
    Games is drawn in heavier strokes than games1 (pixels);
  - choosing Music disks lists the two PLAY.COMs and nothing else (the list's own log line);
  - the two PLAY.COMs are named for their folders: a search for "mus2" finds one program, whose file name does
    not hold it (with the rule broken it finds none);
  - a program's given name (`launcher_name=` in its settings file) is what it is called: "Space game" finds
    HELLO.COM;
  - Left on the chosen Music disks closes it: its folders leave the sidebar, and the launcher's state keeps it
    closed (`closed=1:Music disks`), and a second start draws it closed;
  - loose's right-click menu, Category > Games, puts it in Games: `folder4_cat=Games` in win16.conf and loose
    under Games/ in the sidebar;
  - dragging: loose dropped ONTO the closed Music disks row is in it; Music disks dragged into the gap above
    Games moves its three folders ahead as one block; games1 dragged between All DOS and Music disks leaves
    Games for no category, first in the list;
  - NESTED categories, six more folders with paths in folderN_cat (Games/Shooters, Games/Shooters/Retro, Games/RPG,
    Games, Demos, none): the sidebar nests them, a category as its full path ("Games/Shooters/"); choosing Games
    lists every program in it or below it (4, not Demos'), Games/Shooters its two; Left on Games hides everything
    below it, kept over a second start; Rename refuses a '/' and, given Arcade, re-prefixes every folder below
    it in win16.conf and carries its closed state (closed=1:Arcade); New sub-category... on Demos makes an empty
    Demos/Old/ row after its last child (empty=Demos/Old), and loose2's Category > Demos > Old puts it there
    (folder6_cat=Demos/Old, empty= gone); Demos dragged onto Arcade nests with what is under it, and Arcade
    dragged onto its own Arcade/Shooters moves nothing;
  - with 120 folders, dragging the sidebar's thumb scrolls it and lists the folder again at most twice (the press
    and the release), not once per motion: each listing reads the panel's files, and a drag fell behind the
    pointer on the ASUS.

  python3 tools/tests/gui/retro_category_test.py
Positive control (mutate.py): make in_cat() answer 0 -- the Music disks list check reddens; make prog_title()
skip the dup_file rule -- the "mus2" search reddens; make build_sidebar_as() ignore cat_closed() -- the closed
checks redden; make side_can_drop_on() answer 0 -- the onto-a-category drag reddens; drop on_widget's MOTION/WHEEL
skip for ID_SIDEBAR -- the thumb drag's listing check reddens; make in_cat() match only its own category -- the
"choosing Games lists ... (4)" check reddens; take the '/' test out of cat_name_check() -- the "'/' is refused"
check reddens; let side_can_drop_on() and cat_place() take a category below itself -- the "onto its own
Arcade/Shooters is refused" check reddens; drop emit_cat()'s .bold -- the bold check reddens; drop
g_side.header_band -- the band check reddens.
"""

RUNNER = {
    "name": "retrocat",
    "covers": "Retro Launcher's sidebar categories, a category's programs, and the names programs are shown by",
}

import argparse
import os
import re
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results, poll               # noqa: E402
from scroll_test import shot, thumb             # noqa: E402

TITLE = "Retro Launcher"
APP = "/bin/wm/apps/retrolauncher"
FIX = "/home/user/catfix"
W16CONF = "/home/user/.config/win16.conf"
STATE = "/home/user/.config/retrolauncher.conf"
PROG_DIR = "/home/user/.config/win16"
K_LEFT = "0xf784"
K_RIGHT = "0xf785"
NEST = [("sh1", "Games/Shooters"), ("retro1", "Games/Shooters/Retro"), ("rpg1", "Games/RPG"), ("g1", "Games"),
        ("demo1", "Demos"), ("loose2", None)]
WANT_NEST = ["All DOS programs", "Games/", "Games/Shooters/", "sh1", "Games/Shooters/Retro/", "retro1", "Games/RPG/",
             "rpg1", "g1", "Demos/", "demo1", "loose2"]
MANY = 120               # folders: the thumb well under half the track, which thumb() needs
DRAG_STEPS = 24


def sidebar(dbg):
    """The newest `sidebar:` line, as {section: [rows]}."""
    lines = dbg.logs("retrolauncher: sidebar: ", clear=False)
    if not lines:
        return None
    out = {}
    for part in lines[-1].split("sidebar: ", 1)[1].split("; "):
        head, _, rows = part.partition(": ")
        out[head] = rows.split(", ") if rows else []
    return out


def list_line(dbg, why):
    lines = dbg.logs("retrolauncher: " + why + ":", clear=False)
    m = re.search(r", (\d+) of (\d+) programs, selected ([^\s,]+)", lines[-1]) if lines else None
    return (int(m[1]), int(m[2]), m[3]) if m else None


def row_x(w):
    """Where a sidebar row is pressed: its middle, clear of a nested row's arrow."""
    return w["screen"]["x"] + w["w"] // 2


def click_row(dbg, index):
    """Clicks the sidebar's row `index` (rows in the `sidebar:` line's order, headings counted)."""
    w = dbg.widgets(TITLE)["folders"]
    rh = int(dbg.logs("retrolauncher: layout side-row-h ", clear=False)[-1].rsplit(" ", 1)[1])
    dbg.click(row_x(w), w["screen"]["y"] + index * rh + rh // 2)
    return w, rh


def row_ink(img, w, rh, row):
    """How heavy row `row`'s letters are: the ink in a scan line's average run of it (a bold stem is wider)."""
    x0, y0 = w["screen"]["x"] + rh * 2, w["screen"]["y"] + row * rh
    ground = sum(img.getpixel((w["screen"]["x"] + w["w"] - rh * 2, y0 + rh // 2))[:3])
    ink = runs = 0
    for y in range(y0 + 2, y0 + rh - 2):
        was = 0
        for x in range(x0, x0 + rh * 4):
            d = max(0, ground - sum(img.getpixel((x, y))[:3])) / ground
            on = d > 0.15
            ink += d if on else 0
            runs += on and not was
            was = on
    return ink / runs if runs else 0


def row_of(rows, label):
    """The sidebar row of `label` in the MS-DOS list `rows` (Windows 3.x, All Windows and MS-DOS above it)."""
    return 3 + rows.index(label)


def wait_rows(dbg, want, timeout):
    """The MS-DOS rows once they are `want`, else None."""
    return poll(lambda: (lambda s: s if s and s.get("MS-DOS") == want else None)(sidebar(dbg)), timeout, 0.2)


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


def search(dbg, text):
    """Types `text` into an emptied search box (Esc empties it); the `search` list line after it."""
    sx, sy = dbg.widget_center("search", TITLE)
    dbg.click(sx, sy)
    dbg.key("0x1b")
    dbg.click(sx, sy)
    for ch in text:
        dbg.key(ch, settle=False)
    dbg.settle()
    return poll(lambda: list_line(dbg, "search"), 6, 0.2)


def ctx_item(dbg, level, index):
    """The open in-app menu's item `index` at `level`, from the launcher's layout lines, as a screen point."""
    pat = re.compile(rf"ctxmenu\.item {level} {index} (-?\d+) (-?\d+) (\d+) (\d+)$")
    item = None
    for ln in dbg.logs("retrolauncher: layout", clear=False):
        m = pat.search(ln)
        if m:
            item = tuple(int(v) for v in m.groups())
    if not item:
        return None
    c = dbg.window(TITLE)["content"]
    return c["x"] + item[0] + item[2] // 2, c["y"] + item[1] + item[3] // 2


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
    win = dbg.spawn(APP, TITLE)
    if not res.check("the Retro Launcher opens", win is not None, "no window"):
        return res.finish("retro_category_test")

    # --- the sidebar: each category where its first folder would be, its folders under it ------------------------
    want = ["All DOS programs", "Games/", "games1", "Music disks/", "mus1", "mus2", "loose"]
    got = poll(lambda: (lambda s: s if s and s.get("MS-DOS") == want else None)(sidebar(dbg)), 15, 0.3) or sidebar(dbg)
    res.check("MS-DOS lists Games/ over games1, Music disks/ over mus1 and mus2, then loose",
              got is not None and got.get("MS-DOS") == want, f"sidebar {got}")

    # --- how the groups look: a section heading a band across the sidebar, a category's name bold ------------------
    w = dbg.widgets(TITLE)["folders"]
    rh = int(dbg.logs("retrolauncher: layout side-row-h ", clear=False)[-1].rsplit(" ", 1)[1])
    dbg.warp_cursor(qmp, 2, 2)                       # no row hovered
    img = shot(qmp, args.tmp)
    px = [img.getpixel((w["screen"]["x"] + w["w"] - rh * 2, w["screen"]["y"] + r * rh + rh // 2))[:3] for r in range(8)]
    res.check("Windows 3.x and MS-DOS are a band across the sidebar; the rows below MS-DOS are not",
              px[0] == px[2] and px[0] != px[3] and px[3] == px[4] == px[5], f"right of each row's text {px}")
    cat, fold = row_ink(img, w, rh, 4), row_ink(img, w, rh, 5)
    res.check("a category's name is bold: heavier strokes than its folder's", cat > fold * 1.2,
              f"ink a run: Games {cat:.2f}, games1 {fold:.2f}")

    # --- a category's programs: every folder in it ---------------------------------------------------------------
    n = len(dbg.logs("retrolauncher: folder:", clear=False))
    click_row(dbg, 6)                                # Windows 3.x, All Windows, MS-DOS, All DOS, Games/, games1
    line = poll(lambda: list_line(dbg, "folder") if len(dbg.logs("retrolauncher: folder:", clear=False)) > n else None,
                6, 0.2)
    res.check("Music disks lists its two folders' PLAY.COMs and nothing else",
              line is not None and line[0] == 2 and line[1] == 2, f"list {line}")

    # --- names: a repeated file name shows its folder's; a given name is the program's ----------------------------
    click_row(dbg, 3)                                # All DOS programs
    got = search(dbg, "mus2")
    res.check("a search for mus2 finds one PLAY.COM: the two are named for their folders",
              got is not None and got[0] == 1 and got[2] == "PLAY.COM", f"search {got}")
    got = search(dbg, "space")
    res.check("the name given HELLO.COM in its settings file is what it is called",
              got is not None and got[0] == 1 and got[2] == "HELLO.COM", f"search {got}")
    sx, sy = dbg.widget_center("search", TITLE)
    dbg.click(sx, sy)
    dbg.key("0x1b")

    # --- closing a category: its folders leave, and it stays closed -----------------------------------------------
    click_row(dbg, 6)
    dbg.key(K_LEFT)
    want_closed = ["All DOS programs", "Games/", "games1", "Music disks/", "loose"]
    got = poll(lambda: (lambda s: s if s and s.get("MS-DOS") == want_closed else None)(sidebar(dbg)), 6, 0.2)
    res.check("Left on Music disks closes it: mus1 and mus2 leave the sidebar", got is not None, f"{sidebar(dbg)}")
    state = poll(lambda: (lambda t: t if "closed=" in t else None)(dbg.send("sh cat " + STATE)), 6, 0.3) or ""
    res.check("...and the launcher keeps it closed: closed=1:Music disks", "closed=1:Music disks" in state,
              state.strip())
    dbg.close_window(TITLE)
    dbg.logs("retrolauncher:", clear=True)
    win = dbg.spawn(APP, TITLE)
    got = poll(lambda: (lambda s: s if s and s.get("MS-DOS") == want_closed else None)(sidebar(dbg)), 15, 0.3)
    res.check("a second start draws Music disks closed", got is not None, f"{sidebar(dbg)}")

    # --- Category > Games on loose's right-click menu ------------------------------------------------------------
    # loose is row 7 now: Windows 3.x, All Windows, MS-DOS, All DOS, Games/, games1, Music disks/ (closed), loose.
    w = dbg.widgets(TITLE)["folders"]
    rh = int(dbg.logs("retrolauncher: layout side-row-h ", clear=False)[-1].rsplit(" ", 1)[1])
    dbg.logs("retrolauncher:", clear=True)
    dbg.rclick(row_x(w), w["screen"]["y"] + 7 * rh + rh // 2)
    at = poll(lambda: ctx_item(dbg, 0, 2), 6, 0.2)  # Change folder..., Rename..., Category
    res.check("loose's right-click menu has Category", at is not None, "no menu item 2 in the layout lines")
    if at:
        dbg.click(*at)
        sub = poll(lambda: ctx_item(dbg, 1, 2), 6, 0.2)   # No category, a line, Games, Music disks...
        res.check("...which opens the categories", sub is not None, "no submenu item 2 in the layout lines")
        if sub:
            dbg.click(*sub)
            conf = poll(lambda: (lambda t: t if "folder4_cat=" in t else None)(dbg.send("sh cat " + W16CONF)), 6, 0.3)
            res.check("Category > Games is saved: folder4_cat=Games", conf is not None and "folder4_cat=Games" in conf,
                      f"{dbg.send('sh cat ' + W16CONF).strip()}")
            got = sidebar(dbg)
            res.check("...and loose is listed under Games/",
                      got is not None and got.get("MS-DOS", [])[:4] == ["All DOS programs", "Games/", "games1", "loose"],
                      f"sidebar {got}")
    # --- dragging: a folder onto a closed category, a category above another, a folder out of its category -----
    # MS-DOS now: All DOS (3), Games/ (4), games1 (5), loose (6), Music disks/ (7, closed).
    def conf_keys():
        return dict(ln.split("=", 1) for ln in dbg.send("sh cat " + W16CONF).splitlines() if "=" in ln)

    def drag(row, to_y, why, want_rows, want_conf):
        w = dbg.widgets(TITLE)["folders"]
        x, top = row_x(w), w["screen"]["y"]
        dbg.drag(x, top + row * rh + rh // 2, x, top + to_y, steps=12)
        ok = poll(lambda: (lambda s, c: s and s.get("MS-DOS") == want_rows and
                           all(c.get(k) == v for k, v in want_conf.items()))(sidebar(dbg), conf_keys()), 8, 0.3)
        res.check(why, bool(ok), f"sidebar {sidebar(dbg)}; conf {conf_keys()}")
    drag(6, 7 * rh + rh // 2, "loose dropped onto the closed Music disks is in it: folder4_cat=Music disks",
         ["All DOS programs", "Games/", "games1", "Music disks/"], {"folder4_cat": "Music disks"})
    # Now: All DOS (3), Games/ (4), games1 (5), Music disks/ (6, closed).
    drag(6, 4 * rh + 1, "Music disks dragged above Games moves its folders as one: mus1 first in the list",
         ["All DOS programs", "Music disks/", "Games/", "games1"], {"folder1": f"{FIX}/mus1", "folder3": f"{FIX}/loose"})
    # Now: All DOS (3), Music disks/ (4, closed), Games/ (5), games1 (6).
    drag(6, 4 * rh + 1, "games1 dragged between All DOS and Music disks leaves Games for no category, first",
         ["All DOS programs", "games1", "Music disks/"], {"folder1": f"{FIX}/games1"})
    res.check("...and games1 is in no category", "folder1_cat" not in conf_keys(), f"{conf_keys()}")

    # --- nested categories: paths in folderN_cat ----------------------------------------------------------------
    dbg.close_window(TITLE)
    nest_fix(dbg)
    dbg.logs("retrolauncher:", clear=True)
    win = dbg.spawn(APP, TITLE)
    rows = wait_rows(dbg, WANT_NEST, 15)
    res.check("nested paths in win16.conf: Games/ over Games/Shooters/ over sh1 and Games/Shooters/Retro/, then "
              "Games/RPG/ and g1, Demos/, loose2", rows is not None, f"sidebar {sidebar(dbg)}")

    def choose(label):
        n = len(dbg.logs("retrolauncher: folder:", clear=False))
        click_row(dbg, row_of(WANT_NEST, label))
        return poll(lambda: list_line(dbg, "folder") if len(dbg.logs("retrolauncher: folder:", clear=False)) > n
                    else None, 6, 0.2)
    line = choose("Games/")
    res.check("choosing Games lists the programs of every folder in it or below it (4), not Demos'",
              line is not None and line[:2] == (4, 4), f"list {line}")
    line = choose("Games/Shooters/")
    res.check("...and Games/Shooters lists sh1's and Retro's (2)", line is not None and line[:2] == (2, 2),
              f"list {line}")

    # --- closing a parent hides everything below it, and is kept ---------------------------------------------------
    click_row(dbg, row_of(WANT_NEST, "Games/"))
    dbg.key(K_LEFT)
    shut = ["All DOS programs", "Games/", "Demos/", "demo1", "loose2"]
    res.check("Left on Games closes it: its sub-categories and their folders leave the sidebar",
              wait_rows(dbg, shut, 6) is not None, f"{sidebar(dbg)}")
    dbg.close_window(TITLE)
    dbg.logs("retrolauncher:", clear=True)
    win = dbg.spawn(APP, TITLE)
    res.check("...and a second start draws Games closed, nothing below it", wait_rows(dbg, shut, 15) is not None,
              f"{sidebar(dbg)}")

    # --- Rename on a category: '/' refused; the new name re-prefixes everything below it, closed kept ---------------
    def ctx(row, level, index):
        dbg.logs("retrolauncher:", clear=True)
        w = dbg.widgets(TITLE)["folders"]
        dbg.rclick(row_x(w), w["screen"]["y"] + row * rh + rh // 2)
        at = poll(lambda: ctx_item(dbg, level, index), 6, 0.2)
        if at:
            dbg.click(*at)
        return at

    def ask(title, text):
        """Types `text` into the name dialog `title` and presses Enter; the dialog's window if still open."""
        if not dbg.wait_window(title, 10):
            return "no dialog"
        for ch in text:
            dbg.key(ch, settle=False)
        dbg.key("0x0a")
        return dbg.window(title)

    games = row_of(shut, "Games/")
    res.check("Games' right-click menu has Rename...", ctx(games, 0, 1) is not None, "no item 1")
    still = ask("Rename category", "A/B")
    res.check("a name with / in it is refused: the dialog stays open, nothing renamed",
              still not in (None, "no dialog") and conf_keys().get("folder4_cat") == "Games", f"{still}; {conf_keys()}")
    if still not in (None, "no dialog"):
        dbg.close_window("Rename category")       # as Cancel
    ctx(games, 0, 1)
    ask("Rename category", "Arcade")
    want_conf = {"folder1_cat": "Arcade/Shooters", "folder2_cat": "Arcade/Shooters/Retro", "folder3_cat": "Arcade/RPG",
                 "folder4_cat": "Arcade", "folder5_cat": "Demos"}
    ok = poll(lambda: all(conf_keys().get(k) == v for k, v in want_conf.items()) or None, 6, 0.3)
    res.check("Rename Games to Arcade re-prefixes every folder below it in win16.conf", bool(ok), f"{conf_keys()}")
    state = poll(lambda: (lambda t: t if "1:Arcade" in t else None)(dbg.send("sh cat " + STATE)), 6, 0.3) or ""
    res.check("...and Arcade is closed as Games was: closed=1:Arcade", "1:Arcade" in state and "1:Games" not in state,
              state.strip())
    arcade = ["All DOS programs", "Arcade/", "Arcade/Shooters/", "sh1", "Arcade/Shooters/Retro/", "retro1",
              "Arcade/RPG/", "rpg1", "g1", "Demos/", "demo1", "loose2"]
    click_row(dbg, games)
    dbg.key(K_RIGHT)
    res.check("...and Right opens it on the re-prefixed tree", wait_rows(dbg, arcade, 6) is not None, f"{sidebar(dbg)}")

    # --- New sub-category... makes an empty row; Category puts a folder in it -------------------------------------
    res.check("Demos' right-click menu has New sub-category...", ctx(row_of(arcade, "Demos/"), 0, 0) is not None,
              "no item 0")
    ask("New sub-category", "Old")
    old = arcade[:11] + ["Demos/Old/", "loose2"]
    res.check("New sub-category Old shows Demos/Old/ after Demos' last child, nothing under it",
              wait_rows(dbg, old, 6) is not None, f"{sidebar(dbg)}")
    state = dbg.send("sh cat " + STATE)
    res.check("...kept as an empty category: empty=Demos/Old", "empty=Demos/Old" in state, state.strip())
    at = ctx(row_of(old, "loose2"), 0, 2)             # Change folder..., Rename..., Category
    sub = poll(lambda: ctx_item(dbg, 1, 3), 6, 0.2) if at else None   # No category, a line, Arcade >, Demos >
    if sub:
        dbg.click(*sub)
        sub = poll(lambda: ctx_item(dbg, 2, 2), 6, 0.2)  # Demos, a line, Old
    res.check("loose2's Category menu nests: Demos > Old", sub is not None, "no level-2 item 2")
    if sub:
        dbg.click(*sub)
    ok = poll(lambda: conf_keys().get("folder6_cat") == "Demos/Old" or None, 6, 0.3)
    res.check("Category > Demos > Old puts loose2 in it: folder6_cat=Demos/Old", bool(ok), f"{conf_keys()}")
    state = poll(lambda: (lambda t: t if "empty=" not in t else None)(dbg.send("sh cat " + STATE)), 6, 0.3)
    res.check("...and Old is no longer kept as empty", state is not None, dbg.send("sh cat " + STATE).strip())

    # --- dragging a category onto another nests it; onto its own child is refused ---------------------------------
    nested = ["All DOS programs", "Arcade/", "Arcade/Shooters/", "sh1", "Arcade/Shooters/Retro/", "retro1",
              "Arcade/RPG/", "rpg1", "g1", "Arcade/Demos/", "demo1", "Arcade/Demos/Old/", "loose2"]
    drag(row_of(old, "Demos/"), row_of(old, "Arcade/") * rh + rh // 2,
         "Demos dragged onto Arcade nests in it, Old and loose2 along: folder6_cat=Arcade/Demos/Old",
         nested, {"folder5_cat": "Arcade/Demos", "folder6_cat": "Arcade/Demos/Old"})
    before = conf_keys()
    n = len(dbg.logs("retrolauncher: moved category", clear=False))
    w = dbg.widgets(TITLE)["folders"]
    x, top = row_x(w), w["screen"]["y"]
    dbg.drag(x, top + row_of(nested, "Arcade/") * rh + rh // 2, x,
             top + row_of(nested, "Arcade/Shooters/") * rh + rh // 2, steps=12)
    res.check("Arcade dragged onto its own Arcade/Shooters is refused: nothing moves",
              conf_keys() == before and (sidebar(dbg) or {}).get("MS-DOS") == nested
              and len(dbg.logs("retrolauncher: moved category", clear=False)) == n,
              f"sidebar {sidebar(dbg)}; conf {conf_keys()}")

    # --- a thumb drag lists nothing again: every motion reaches on_widget, and the panel reads files ------------
    dbg.close_window(TITLE)
    many = [f"{FIX}/many{i}" for i in range(MANY)]
    dbg.send("sh mkdir " + " ".join(many))
    lines = ["folders=%d" % MANY] + [f"folder{i + 1}={d}" for i, d in enumerate(many)]
    dbg.write_lines(W16CONF, lines)
    dbg.logs("retrolauncher:", clear=True)
    win = dbg.spawn(APP, TITLE)
    w = poll(lambda: dbg.widgets(TITLE).get("folders"), 10, 0.3) if win else None
    sx, sy, ww, wh = (w["screen"]["x"], w["screen"]["y"], w["w"], w["h"]) if w else (0, 0, 0, 0)
    top = thumb(shot(qmp, args.tmp), sx, sy, ww, wh) if w else None
    if res.check(f"{MANY} folders give the sidebar a thumb to drag", top is not None, f"widget {w}"):
        n = len(dbg.logs("retrolauncher: folder:", clear=False))
        bx, y0 = sx + ww - 2, sy + (top[0] + top[1]) // 2
        dbg.drag(bx, y0, bx, y0 + wh // 2, steps=DRAG_STEPS)
        moved = lambda t: t is not None and t[0] > top[0] + 20   # noqa: E731
        mid = poll(lambda: (lambda t: t if moved(t) else None)(thumb(shot(qmp, args.tmp), sx, sy, ww, wh)), 6, 0.3)
        res.check("dragging the sidebar's thumb scrolls it", mid is not None, f"{top} -> no move")
        relisted = len(dbg.logs("retrolauncher: folder:", clear=False)) - n
        res.check(f"...and its {DRAG_STEPS} motions list the folder again at most at the press and the release",
                  relisted <= 2, f"{relisted} 'folder:' lines")
    dbg.close_window(TITLE)
    for cmd in (f"rm -r {FIX}", f"rm -r {PROG_DIR}", f"rm {W16CONF}", f"rm {STATE}"):
        dbg.send("sh " + cmd)
    dbg.close()
    return res.finish("retro_category_test")


if __name__ == "__main__":
    sys.exit(main())
