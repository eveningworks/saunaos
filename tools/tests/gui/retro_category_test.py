#!/usr/bin/env python3
"""Retro Launcher's categories: folders grouped in the sidebar, a category's programs, and the names shown.

WHAT IT CHECKS, on four DOS folders -- `games1` (HELLO.COM) in Games, `mus1` and `mus2` (a PLAY.COM each: one
player in two music disks' folders) in Music disks, and `loose` (X.COM) in none:
  - the sidebar, from its `sidebar:` log line: MS-DOS lists All, Games/ over games1, Music disks/ over mus1 and
    mus2, then loose -- a category's row where its first folder would be, its folders under it;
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
  - with 120 folders, dragging the sidebar's thumb scrolls it and lists the folder again at most twice (the press
    and the release), not once per motion: each listing reads the panel's files, and a drag fell behind the
    pointer on the ASUS.

  python3 tools/tests/gui/retro_category_test.py
Positive control (mutate.py): make in_cat() answer 0 -- the Music disks list check reddens; make prog_title()
skip the dup_file rule -- the "mus2" search reddens; make build_sidebar_as() ignore cat_closed() -- the closed
checks redden; make side_can_drop_on() answer 0 -- the onto-a-category drag reddens; drop on_widget's MOTION/WHEEL
skip for ID_SIDEBAR -- the thumb drag's listing check reddens.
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


def click_row(dbg, index):
    """Clicks the sidebar's row `index` (rows in the `sidebar:` line's order, headings counted)."""
    w = dbg.widgets(TITLE)["folders"]
    rh = int(dbg.logs("retrolauncher: layout side-row-h ", clear=False)[-1].rsplit(" ", 1)[1])
    dbg.click(w["screen"]["x"] + 60, w["screen"]["y"] + index * rh + rh // 2)
    return w, rh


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
    dbg.rclick(w["screen"]["x"] + 60, w["screen"]["y"] + 7 * rh + rh // 2)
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
        x, top = w["screen"]["x"] + 60, w["screen"]["y"]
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
