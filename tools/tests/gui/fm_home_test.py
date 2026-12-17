#!/usr/bin/env python3
"""The home folder drawn as a page (fm_home.c over ui/uui_sectionpage.h),
asserted from the app's own report against the shell's view of ~.

1. **The tiles are ~'s real folders**: the page is up at /home/user (one pane,
   the grid), and its tiles are exactly the folders `/bin/sh` globs there -- a
   file is no tile.
2. **Counts arrive and are right**: ~/HomeTest3 holds three files; its tile
   reads 3 once the worker's count lands.
3. **A recent file is listed**: the recent list seeded with ~/hometest-recent.txt
   shows it as a row under Recent files.
4. **The loose files are the grid**: ~/hometest-loose.txt is a cell under the
   page; a click selects it and the selection bar says "1 selected".
5. **Keys walk tiles -> rows -> files**: Home to the first tile, Tab to the
   first recent row, Tab on into the files, Up back out to the last row.
6. **The list half gives the plain listing**: Details shows every folder and
   file of ~ as rows, the page gone; the grid half brings it back.
7. **One meaning of Home**: from ~/HomeTest3 the path's Home chip and the
   Places' Home row both land on /home/user with the page up.
8. **A tile is a full item -- its folder's row**: at the default size six
   tiles fit a row; a click selects the folder (the selection bar counts it),
   F2 renames it in place, Ctrl+X stages it as a cut, a right-click gives the
   item's menu with the folder selected, type-ahead finds it, Ctrl+A marks
   folders and files alike, Show hidden recounts the tiles, a tile dragged onto
   another moves into it, Delete sends one to the Recycle Bin, and F7's new
   folder is selected with its name being edited.
9. (The path's count whole or gone is the host case pathnote's: with the bar
   across the window a narrow ~ has room for it.)
10. **The page is a View option**: View > Home folder as a page, off, shows
   ~ in the grid as a plain folder (its folders ordinary cells), files.conf
   keeps it and a new window opens that way; on again, the page.
11. **The places column's overlay bar reserves nothing**: with the column
   scrolling (760x420) the selected Home row's pill ends where it does at
   960x560 -- not a classic bar's width short of it.

What a broken version would still pass: with the page off (home_wanted()
answering 0) every page check went red; the loose file's selection, Tab into
the files and finding the Home chip and row passed, as they test the listing
and the chrome, not the page. On the build whose tiles were kept aside from
the listing (9ac156425) every check of 8 was red but the first, which is a
guard (six tiles already fitted there at this font), and 10 was red with no
such View item, and 11 was red (the pill a bar's width short).
"""

RUNNER = {
    "name": "fmhome",
    "covers": "the File Manager's home page: tiles = ~'s folders with counts, recent files, "
              "the loose files' grid and its selection, keys across the sections, the list "
              "toggle, the Home chip and the Places' Home row; a tile as a full item (select, "
              "rename, cut, menu, type-ahead, select all, drag and drop, delete, new folder), "
              "counts under Show hidden, six tiles a row, the narrow path's count, the page as a View option",
}

import argparse
import os
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import filemanager_test as fm                   # noqa: E402
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results                     # noqa: E402

HOME = "/home/user"
THREE = f"{HOME}/HomeTest3"
DRAG = "HomeDrag"
DOOMED = "HomeDel"
MADE = "HomeMade"
K_DELETE = "0xf788"
LOOSE = "hometest-loose.txt"
RECENT_FILE = "hometest-recent.txt"
RECENT = f"{HOME}/.local/state/recent"
SEED = "/tmp/fm_home.seed"
K_HOME = "0xf786"   # api/keyboard.h's KEY_HOME


def run(dbg, qmp, res):
    def sh(cmd):
        return dbg.send(f"sh {cmd}") or ""

    def tb(lay, icon):
        for i, n in lay.tbicons.items():
            if n == icon:
                return lay.tbitems.get(i)
        return None

    def click_rect(lay, r):
        fm.sure_click(dbg, qmp, lay.ox + r[0] + r[2] // 2, lay.oy + r[1] + r[3] // 2)

    def tidy():
        for d in (THREE, f"{HOME}/{DRAG}", f"{HOME}/{DOOMED}", f"{HOME}/{MADE}", f"{HOME}/New folder"):
            sh(f"rm -r \"{d}\"")
        sh(f"rm {HOME}/{LOOSE}")

    tidy()
    dbg.user_dir(THREE)
    dbg.user_dir(f"{HOME}/{DRAG}")
    dbg.user_dir(f"{HOME}/{DOOMED}")
    for n in ("a.txt", "b.txt", "c.txt", ".d.txt"):   # a dotfile: counted only with Show hidden
        dbg.write_lines(f"{THREE}/{n}", [n])
    dbg.write_lines(f"{HOME}/{LOOSE}", ["loose"])
    dbg.write_lines(f"{HOME}/{RECENT_FILE}", ["recent"])
    sh(f"rm {RECENT}")
    dbg.as_user(f"cp {SEED} {RECENT}")
    dbg.write_lines(fm.FILES_CONF, ["panes=1", "tree=0", "left_view=large", "details_pane=0"])
    # The folders as the shell sees them: a reader other than the app.
    out = dbg.tsh(f"cd {HOME} && for d in */; do echo \"D:$d\"; done") or ""
    want = sorted(ln.strip()[2:].rstrip("/") for ln in out.splitlines() if ln.strip().startswith("D:"))

    win = dbg.spawn(f"{fm.SPAWN_PATH} {HOME}", fm.TITLE)
    if not res.check("the File Manager opens in ~", win is not None, "no window"):
        return

    # 1. The tiles.
    lay = fm.wait_layout(dbg, win, lambda l: l.home and l.home[0] == 1 and len(l.hometile) == l.home[1])
    got = sorted(t[2] for t in lay.hometile.values()) if lay else []
    res.check("the page is up and its tiles are ~'s folders, no file among them",
              lay is not None and got == want and LOOSE not in got,
              f"tiles={got} shell={want} home={lay and lay.home}")

    # 2. The count.
    def three(l):
        return next((t for t in l.hometile.values() if t[2] == "HomeTest3"), None)
    lay = fm.wait_layout(dbg, win, lambda l: l.home and three(l) and three(l)[1] >= 0, timeout=15.0) \
        or fm.last_layout()
    t3 = three(lay) if lay else None
    res.check("HomeTest3's tile counts its three files", t3 is not None and t3[1] == 3, f"tile={t3}")

    # 3. The recent row.
    rows = [r[2] for _, r in sorted(lay.homerow.items())] if lay else []
    res.check("the seeded recent file is a row", RECENT_FILE in rows, f"rows={rows}")

    # 4. A loose file, selected by a click; the cells start under the page.
    lay = fm.layout_now(dbg, win) or lay
    grid = lay.cellgrid.get(0) if lay else None
    cells = (lay.rows.get(0) or 0) if lay else 0
    page_bottom = max((r[0][1] + r[0][3] for r in list(lay.hometile.values()) + list(lay.homerow.values())),
                      default=0) if lay else 0
    res.check("the files are the grid, under the page", grid is not None and page_bottom > 0
              and grid[1] >= page_bottom and cells >= 1, f"cellgrid={grid} page bottom={page_bottom} cells={cells}")
    if grid:
        # The grid is sorted by name; find the loose file's cell from the ls order is
        # not the app's -- click every cell until the details line names it.
        gx, gy, cw, ch, cols = grid
        for i in range(min(cells, 12)):
            fm.sure_click(dbg, qmp, lay.ox + gx + (i % cols) * cw + cw // 2,
                          lay.oy + gy + (i // cols) * ch + ch // 3)
            l2 = fm.wait_layout(dbg, win, lambda l: l.dpsel not in (None, "-"), timeout=4.0)
            if l2 and l2.dpsel == LOOSE:
                break
        lay = fm.wait_layout(dbg, win, lambda l: l.selbar.get("count") == 1 and l.dpsel == LOOSE,
                             timeout=6.0) or fm.last_layout()
        res.check("a click selects the loose file and the selection bar counts it",
                  lay is not None and lay.dpsel == LOOSE and lay.selbar.get("count") == 1
                  and lay.home[3] == -1,
                  f"selected={lay and lay.dpsel} selbar={lay and lay.selbar} home={lay and lay.home}")

    # 5. Keys: Home -> first tile, Tab -> first recent row, Tab -> the files, Up -> last row.
    dbg.key(K_HOME)
    lay = fm.wait_layout(dbg, win, lambda l: l.home and l.home[3] == 0, timeout=6.0) or fm.last_layout()
    res.check("Home selects the first tile", lay is not None and lay.home[3] == 0, f"home={lay and lay.home}")
    nt, nr = (lay.home[1], lay.home[2]) if lay else (0, 0)
    dbg.key(fm.K_TAB)
    lay = fm.wait_layout(dbg, win, lambda l: l.home and l.home[3] == nt, timeout=6.0) or fm.last_layout()
    res.check("Tab goes to the first recent row", lay is not None and lay.home[3] == nt,
              f"home={lay and lay.home} tiles={nt}")
    dbg.key(fm.K_TAB)
    lay = fm.wait_layout(dbg, win, lambda l: l.home and l.home[3] == -1 and l.dpsel not in (None, "-"),
                         timeout=6.0) or fm.last_layout()
    res.check("Tab again goes on into the files", lay is not None and lay.home[3] == -1
              and lay.dpsel not in (None, "-"), f"home={lay and lay.home} selected={lay and lay.dpsel}")
    dbg.key(fm.K_UP)
    lay = fm.wait_layout(dbg, win, lambda l: l.home and l.home[3] == nt + nr - 1, timeout=6.0) \
        or fm.last_layout()
    res.check("Up out of the grid's first row lands on the last recent row",
              lay is not None and nt > 0 and nr > 0 and lay.home[3] == nt + nr - 1, f"home={lay and lay.home} want={nt + nr - 1}")

    # 6. List, then grid again: the folders are rows of the listing either way.
    lay = fm.layout_now(dbg, win) or lay
    click_rect(lay, tb(lay, "tb-details"))
    total = cells
    lay = fm.wait_layout(dbg, win, lambda l: l.home and l.home[0] == 0 and l.rows.get(0) == total,
                         timeout=8.0) or fm.last_layout()
    res.check("the list half shows ~ as plain rows, folders and files, no page",
              lay is not None and lay.home[0] == 0 and lay.rows.get(0) == total,
              f"home={lay and lay.home} rows={lay and lay.rows.get(0)} want={total}")
    click_rect(lay, tb(lay, "tb-icons"))
    lay = fm.wait_layout(dbg, win, lambda l: l.home and l.home[0] == 1, timeout=8.0) or fm.last_layout()
    res.check("the grid half brings the page back", lay is not None and lay.home[0] == 1,
              f"home={lay and lay.home}")

    # 7. The Home chip and the Places' Home row, from inside HomeTest3.
    def into_three():
        dbg.key(fm.K_CTRL_L)
        fm.wait_layout(dbg, win, lambda l: l.pathedit == 1)
        for ch in THREE:
            dbg.key("0x2f" if ch == "/" else ch)
        dbg.key(fm.K_ENTER)
        return fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == THREE and l.pathseg)

    lay = into_three()
    seg = lay.pathseg.get(0) if lay else None
    if res.check("in HomeTest3 the path starts at the Home chip", seg is not None,
                 f"segments={lay and lay.pathseg}"):
        click_rect(lay, seg)
        lay = fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == HOME and l.home and l.home[0] == 1,
                             timeout=10.0) or fm.last_layout()
        res.check("the Home chip lands on ~ with the page up",
                  lay is not None and lay.dir.get(0) == HOME and lay.home[0] == 1,
                  f"dir={lay and lay.dir.get(0)} home={lay and lay.home}")
    lay = into_three()
    row = next((r for r, p in sorted(lay.treerow.items()) if p == HOME), None) if lay else None
    if res.check("Places has a Home row", row is not None, f"treerows={lay and lay.treerow}"):
        tx, ty, tw, th, trh, _ = lay.treebox
        fm.sure_click(dbg, qmp, lay.ox + tx + tw // 2, lay.oy + ty + row * trh + trh // 2)
        lay = fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == HOME and l.home and l.home[0] == 1,
                             timeout=10.0) or fm.last_layout()
        res.check("the Places' Home row lands on ~ with the page up",
                  lay is not None and lay.dir.get(0) == HOME and lay.home[0] == 1,
                  f"dir={lay and lay.dir.get(0)} home={lay and lay.home}")

    tiles_are_items(dbg, qmp, res, win, sh)
    tidy()
    sh(f"rm {HOME}/{RECENT_FILE}")


SHOTS = os.environ.get("FM_HOME_SHOTS")   # keep the places column's frames here


def tile(lay, name):
    """Tile `name`'s (index, rect) from the layout, or (None, None)."""
    for i, t in (lay.hometile.items() if lay else []):
        if t[2] == name:
            return i, t[0]
    return None, None


def tiles_are_items(dbg, qmp, res, win, sh):
    """8 and 9: a tile does what its folder's row does."""
    def page_up(l):
        return l.dir.get(0) == HOME and l.home and l.home[0] == 1 and len(l.hometile) == l.home[1]

    def click_tile(lay, name, button="left"):
        _, r = tile(lay, name)
        if r is None:
            return False
        x, y = lay.ox + r[0] + r[2] // 2, lay.oy + r[1] + r[3] // 2
        (fm.sure_rclick if button == "right" else fm.sure_click)(dbg, qmp, x, y)
        return True

    def names(path):
        """`ls` of `path` as bare names (a folder's trailing "/" dropped), or
        None when ls could not run -- never a list that misses a name."""
        out = dbg.send(f"sh ls {path}") or ""
        if "could not start" in out:
            return None
        return [n.rstrip("/") for n in out.split()]

    def wait_names(path, pred, timeout=15.0):
        end = time.time() + timeout
        got = names(path)
        while (got is None or not pred(got)) and time.time() < end:
            dbg.settle(0.3)
            got = names(path)
        return got or []

    lay = fm.wait_layout(dbg, win, page_up, timeout=10.0) or fm.last_layout()

    # Six tiles a row at the default size (the mockup's), stretched to fill it.
    row0 = sorted(t[0][0] for t in lay.hometile.values() if t[0][1] == lay.hometile[0][0][1]) if lay and 0 in lay.hometile else []
    res.check("at the default size the first row holds six tiles", len(row0) >= 6,
              f"first row x={row0} tiles={lay and lay.home}")

    # A click selects the folder; the selection bar counts it.
    click_tile(lay, "HomeTest3")
    lay = fm.wait_layout(dbg, win, lambda l: l.selected == "HomeTest3", timeout=6.0) or fm.last_layout()
    i3, _ = tile(lay, "HomeTest3")
    res.check("a click on a tile selects its folder, and the selection bar counts it",
              lay is not None and lay.selected == "HomeTest3" and lay.selbar.get("count") == 1
              and lay.home[3] == i3,
              f"selected={lay and lay.selected} selbar={lay and lay.selbar.get('count')} home={lay and lay.home}")

    # F2 renames it in place; Esc leaves it as it was.
    dbg.key(fm.K_F2)
    lay = fm.wait_layout(dbg, win, lambda l: l.renaming and l.renaming[0] == 1, timeout=6.0) or fm.last_layout()
    res.check("F2 on a tile edits its folder's name in place",
              lay is not None and lay.renaming and lay.renaming[0] == 1 and lay.renaming[2] == "HomeTest3",
              f"renaming={lay and lay.renaming} note={lay and lay.note}")
    dbg.key(fm.K_ESC)
    fm.wait_layout(dbg, win, lambda l: l.renaming and l.renaming[0] == 0, timeout=6.0)

    # Ctrl+X stages it as a cut (washed out); Ctrl+C makes it a copy again.
    dbg.key(fm.K_CTRL_X)
    lay = fm.wait_layout(dbg, win, lambda l: l.dim[0] == 1, timeout=6.0) or fm.last_layout()
    res.check("Ctrl+X on a tile stages its folder as a cut", lay is not None and lay.dim[0] == 1,
              f"dim={lay and lay.dim} note={lay and lay.note}")
    dbg.key(fm.K_CTRL_C)
    fm.wait_layout(dbg, win, lambda l: l.dim[0] == 0, timeout=6.0)

    # A right-click: the item's menu, the folder under the pointer selected.
    lay = fm.layout_now(dbg, win) or lay
    mark = fm.ctx_mark(dbg)
    click_tile(lay, DRAG, "right")
    rows = fm.ctx_rows(dbg, mark) or []
    lay = fm.wait_layout(dbg, win, lambda l: l.ctx == 1, timeout=6.0) or fm.last_layout()
    res.check("a right-click on a tile opens the item's menu on that folder",
              "Rename" in rows and lay is not None and lay.selected == DRAG,
              f"rows={rows} selected={lay and lay.selected}")
    dbg.key(fm.K_ESC)
    fm.wait_layout(dbg, win, lambda l: l.ctx == 0, timeout=6.0)

    # Type-ahead finds a tile's folder.
    for ch in "HomeT":
        dbg.key(ch)
    lay = fm.wait_layout(dbg, win, lambda l: l.selected == "HomeTest3", timeout=6.0) or fm.last_layout()
    res.check("typing a tile's name selects its folder", lay is not None and lay.selected == "HomeTest3",
              f"selected={lay and lay.selected} home={lay and lay.home}")

    # Ctrl+A marks the folders as well as the files.
    every = [n for n in (names(HOME) or []) if not n.startswith(".")]
    dbg.key("0x01")
    lay = fm.wait_layout(dbg, win, lambda l: l.marked[0] == len(every), timeout=6.0) or fm.last_layout()
    res.check("Ctrl+A marks every folder and file of ~", lay is not None and lay.marked[0] == len(every),
              f"marked={lay and lay.marked} ls={len(every)}")
    lay = fm.layout_now(dbg, win) or lay
    click_tile(lay, "HomeTest3")   # a plain click: the marks give way to one folder
    fm.wait_layout(dbg, win, lambda l: l.marked[0] == 0 and l.selected == "HomeTest3", timeout=6.0)

    # Show hidden recounts: HomeTest3 holds a dotfile beside its three files.
    qmp.combo(["ctrl", "h"])
    lay = fm.wait_layout(dbg, win, lambda l: page_up(l) and tile(l, "HomeTest3")[0] is not None
                         and l.hometile[tile(l, "HomeTest3")[0]][1] == 4, timeout=15.0) or fm.last_layout()
    i3, _ = tile(lay, "HomeTest3")
    res.check("Show hidden counts the dotfile on the tile too",
              i3 is not None and lay.hometile[i3][1] == 4, f"tile={lay and i3 is not None and lay.hometile[i3]}")
    qmp.combo(["ctrl", "h"])
    lay = fm.wait_layout(dbg, win, lambda l: page_up(l) and tile(l, "HomeTest3")[0] is not None
                         and l.hometile[tile(l, "HomeTest3")[0]][1] == 3, timeout=15.0) or fm.last_layout()

    # A tile dragged onto another moves its folder into that one.
    _, rd = tile(lay, DRAG)
    _, rt = tile(lay, "HomeTest3")
    if rd and rt:
        x0, y0 = lay.ox + rd[0] + rd[2] // 2, lay.oy + rd[1] + rd[3] // 2
        x1, y1 = lay.ox + rt[0] + rt[2] // 2, lay.oy + rt[1] + rt[3] // 2
        dbg.warp_cursor(qmp, x0, y0)
        qmp.mouse_down()
        try:
            for i in range(1, 7):
                dbg.warp_cursor(qmp, x0 + (x1 - x0) * i // 6, y0 + (y1 - y0) * i // 6)
        finally:
            qmp.mouse_up()
    got = wait_names(THREE, lambda n: DRAG in n)
    res.check("a tile dragged onto another moves its folder into it",
              DRAG in got and DRAG not in (names(HOME) or [DRAG]), f"{THREE} holds {got}")

    # Delete sends a tile's folder to the Recycle Bin.
    lay = fm.wait_layout(dbg, win, lambda l: page_up(l) and tile(l, DOOMED)[0] is not None, timeout=8.0) \
        or fm.last_layout()
    click_tile(lay, DOOMED)
    fm.wait_layout(dbg, win, lambda l: l.selected == DOOMED, timeout=6.0)
    dbg.key(K_DELETE)
    dbg.settle()
    dbg.key(fm.K_ENTER)   # "Move ... to the Recycle Bin?": Move is the default
    got = wait_names(HOME, lambda n: DOOMED not in n)
    res.check("Delete on a tile sends its folder to the Recycle Bin", got and DOOMED not in got, f"~ holds {got}")
    sh("trash empty")

    # F7's new folder is selected, its name in the field.
    dbg.key(fm.K_F7)
    lay = fm.wait_layout(dbg, win, lambda l: l.renaming and l.renaming[0] == 1, timeout=8.0) or fm.last_layout()
    res.check("F7 in ~ makes a folder, selected, its name being edited",
              lay is not None and lay.renaming and lay.renaming[0] == 1 and lay.renaming[2] == "New folder",
              f"renaming={lay and lay.renaming} selected={lay and lay.selected}")
    if lay and lay.renaming and lay.renaming[0] == 1:
        for _ in range(12):
            dbg.key(fm.K_BACKSPACE)
        for ch in MADE:
            dbg.key(ch)
        dbg.key(fm.K_ENTER)
        got = wait_names(HOME, lambda n: MADE in n)
        lay = fm.wait_layout(dbg, win, lambda l: page_up(l) and tile(l, MADE)[0] is not None, timeout=8.0) \
            or fm.last_layout()
        res.check("...typed over, it is renamed and stays a selected tile",
                  MADE in got and lay is not None and lay.selected == MADE,
                  f"~ holds {got} selected={lay and lay.selected}")

    dbg.send("gui resize 960 560")

    # 10. View > Home folder as a page, off: ~ is a plain folder in the grid,
    # its folders cells; remembered by a new window; on again, the page.
    lay = fm.wait_layout(dbg, win, page_up, timeout=10.0) or fm.last_layout()
    every = [n for n in (names(HOME) or []) if not n.startswith(".")]
    pop = fm.view_pick(dbg, qmp, win, lay, "homepage", res, "View > Home folder as a page") if lay else None
    lay = fm.wait_layout(dbg, win, lambda l: l.home and l.home[0] == 0 and 0 in l.cellgrid, timeout=10.0) \
        or fm.last_layout()
    res.check("off: ~ in the grid is a plain folder, its folders ordinary cells",
              pop is not None and lay is not None and lay.home[0] == 0 and lay.rows.get(0) == len(every)
              and 0 in lay.cellgrid and lay.dir.get(0) == HOME,
              f"home={lay and lay.home} rows={lay and lay.rows.get(0)} want={len(every)} cellgrid={lay and lay.cellgrid}")
    conf = dbg.send(f"sh cat {fm.FILES_CONF}") or ""
    res.check("...and files.conf remembers it", "home_page=off" in conf or "home_page=0" in conf,
              conf.replace("\n", " ")[:300])
    dbg.close_window(fm.TITLE)
    win = dbg.spawn(f"{fm.SPAWN_PATH} {HOME}", fm.TITLE)
    lay = fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == HOME and l.home and 0 in l.cellgrid, timeout=10.0) \
        if win else None
    res.check("a new window opens ~ plain too", lay is not None and lay.home[0] == 0,
              f"home={lay and lay.home}")
    pop = fm.view_pick(dbg, qmp, win, lay, "homepage", res, "View > Home folder as a page") if lay else None
    lay = fm.wait_layout(dbg, win, page_up, timeout=10.0) or fm.last_layout()
    res.check("on again: the page is back", pop is not None and lay is not None and lay.home[0] == 1,
              f"home={lay and lay.home}")

    # 11. The places column's overlay bar reserves nothing: the selected Home
    # row's pill ends at the same x with the column scrolling as without.
    def pill_right(tag):
        lay = fm.wait_layout(dbg, win, lambda l: page_up(l) and l.treebox, timeout=10.0) or fm.last_layout()
        row = next((r for r, p in sorted(lay.treerow.items()) if p == HOME), None) if lay else None
        if row is None:
            return None, lay
        tx, ty, tw, th, trh, _ = lay.treebox
        dbg.warp_cursor(qmp, lay.ox + tx + tw + 200, lay.oy + ty + th // 2)   # off the column
        png = os.path.join(SHOTS or tempfile.gettempdir(), f"places_{tag}.png")
        qmp.screenshot(png)
        from PIL import Image
        im = Image.open(png).convert("RGB")
        # From inside the pill, right of the short label, along its middle
        # line to where its fill stops.
        y = lay.oy + ty + row * trh + trh // 2
        x = lay.ox + tx + tw * 3 // 5
        pill = im.getpixel((x, y))
        while x + 1 < lay.ox + tx + tw and im.getpixel((x + 1, y)) == pill:
            x += 1
        return lay.ox + tx + tw - 1 - x, lay   # its gap to the column's right edge

    full, _ = pill_right("full")
    dbg.send("gui resize 760 420")
    fm.wait_layout(dbg, win, lambda l: l.pathbox and l.pathbox[2] < 400, timeout=10.0)
    short, lay = pill_right("short")
    res.check("the places column scrolling, its selected pill ends where it does without a bar",
              full is not None and short is not None and abs(full - short) <= 3,
              f"pill {short} px short of the column's edge at 760x420, {full} at 960x560 ("
              f"{lay and len(lay.treerow)} rows shown)")
    dbg.send("gui resize 960 560")


def put_seed(instance):
    """The recent list's one line, written on the host: the guest's echo cannot
    write the tab (recent_gui_test.py's way). The guest's clock is the host's."""
    with tempfile.NamedTemporaryFile("w", suffix=".recent", delete=False) as f:
        f.write(f"{int(time.time()) - 60} Notepad\t{HOME}/{RECENT_FILE}\n")
    r = subprocess.run([sys.executable, toolpath.tool("vm.py"), "--instance", str(instance),
                        "put", f.name, SEED], capture_output=True, text=True)
    os.unlink(f.name)
    print(f"put {SEED}: rc={r.returncode} {(r.stdout + r.stderr).strip()[-200:]}")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--logs", default=None)
    args = ap.parse_args()
    port_guard.resolve_instance(args, "fm_home_test")
    res = Results()
    put_seed(args.instance if args.instance is not None else 0)
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    try:
        run(dbg, qmp, res)
    finally:
        dbg.close()
    print(f"\nfm_home_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print(f"  FAILED: {f}")
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
