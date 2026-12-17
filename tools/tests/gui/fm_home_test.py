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

What a broken version would still pass: with the page off (home_wanted()
answering 0) every page check went red; the loose file's selection, Tab into
the files and finding the Home chip and row passed, as they test the listing
and the chrome, not the page.
"""

RUNNER = {
    "name": "fmhome",
    "covers": "the File Manager's home page: tiles = ~'s folders with counts, recent files, "
              "the loose files' grid and its selection, keys across the sections, the list "
              "toggle, the Home chip and the Places' Home row",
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

    sh(f"rm -r {THREE}")
    sh(f"rm {HOME}/{LOOSE}")
    dbg.user_dir(THREE)
    for n in ("a.txt", "b.txt", "c.txt"):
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

    # 6. List, then grid again.
    lay = fm.layout_now(dbg, win) or lay
    click_rect(lay, tb(lay, "tb-details"))
    total = len(want) + cells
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

    sh(f"rm -r {THREE}")
    sh(f"rm {HOME}/{LOOSE}")
    sh(f"rm {HOME}/{RECENT_FILE}")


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
