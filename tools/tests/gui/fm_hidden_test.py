"""The File Manager's hidden files, from the keyboard and the View menu,
and how a shown one is drawn.

1. **Off** (hidden=off in files.conf): the fixture's dot-file is not listed.
2. **Ctrl+H** lists it, and writes hidden=on -- the one key the Options
   window and the desktop read.
3. **It is drawn washed**: of two text files with the same artwork, the
   dot-file's icon box is lighter; the plain one is the control.
4. **View > Hidden files** takes it away again and writes hidden=off --
   the row reached by its label, read from files.c.
5. **The desktop follows**: with hidden=on, a dot-file on ~/Desktop is
   drawn at half strength over the wallpaper -- its brightest ink well
   below the plain file's beside it -- and so is a hidden picture's
   thumbnail, which is drawn by a path of its own.

The fixture is /hid and two files on the Desktop, removed at the end,
and files.conf is put back as it was found.
"""

RUNNER = {
    "name": "fmhidden",
    "covers": "hidden files: Ctrl+H and View > Hidden files toggle and save it, a shown dot-file washed in Files and faded on the desktop",
}

import argparse
import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import filemanager_test as fm                          # noqa: E402
from gui_debug import enter_gui, DebugConsole          # noqa: E402
from qmp_test import QMPSession                        # noqa: E402
import port_guard  # noqa: E402
from harness import Results  # noqa: E402

ROOT = "/hid"
DESKTOP = "/home/user/Desktop"
VIEW_HIDDEN_ROW = fm.menu_rows("view_items")["Hidden files"]


def conf_hidden(dbg):
    conf = dbg.send(f"sh cat {fm.FILES_CONF}") or ""
    for line in conf.splitlines():
        if line.strip().startswith("hidden="):
            return line.strip().split("=", 1)[1]
    return None


def ink(png, rect):
    """How far `rect` is from white, summed: the artwork on a white pane.
    A wash halfway to the background halves it; a bright-sum would move
    by a percent, the icon being a small part of its cell."""
    from PIL import Image
    im = Image.open(png).convert("RGB")
    x, y, w, h = rect
    return sum(765 - sum(im.getpixel((xx, yy))) for yy in range(y, y + h) for xx in range(x, x + w))


def bright(png, rect, frac=0.9):
    """The `frac` percentile of the box's channel sums -- its brightest
    INK, past a stray star in the wallpaper."""
    from PIL import Image
    im = Image.open(png).convert("RGB")
    x, y, w, h = rect
    v = sorted(sum(im.getpixel((xx, yy))) for yy in range(y, y + h) for xx in range(x, x + w))
    return v[int(len(v) * frac)] if v else 0


def run(dbg, qmp, res, tmp):
    """The checks, with files.conf and the fixtures put back however they end:
    a setting left on changes the machine for every later tool."""
    had = dbg.send(f"sh cat {fm.FILES_CONF}") or ""   # absent: an error, no key=value line
    was = [l for l in had.splitlines() if "=" in l]
    try:
        checks(dbg, qmp, res, tmp)
    finally:
        dbg.send(f"sh rm -f {DESKTOP}/.zz-hidden.txt {DESKTOP}/zz-plain.txt "
                 f"{DESKTOP}/.zz-pic.gif {DESKTOP}/zz-pic.gif")
        dbg.send(f"sh rm -r {ROOT}")
        if was:
            dbg.write_lines(fm.FILES_CONF, was)
        else:
            dbg.send(f"sh rm -f {fm.FILES_CONF}")


def checks(dbg, qmp, res, tmp):
    dbg.user_dir(ROOT)
    dbg.write_lines(f"{ROOT}/.a.txt", ["hidden"])
    dbg.write_lines(f"{ROOT}/b.txt", ["plain"])
    dbg.write_lines(fm.FILES_CONF, ["panes=1", "tree=0", "left_view=icons",
                                    "details_pane=0", "hidden=off"])
    win = dbg.spawn(f"{fm.SPAWN_PATH} {ROOT}", fm.TITLE)
    res.check("the File Manager opens", win is not None, "no window")
    if not win:
        return

    # 1.
    lay = fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == ROOT and l.rows.get(0) == 2)
    res.check("off: only '..' and b.txt are listed", lay is not None,
              f"rows={fm.last_layout() and fm.last_layout().rows}")

    # 2.
    dbg.settle()
    qmp.combo(["ctrl", "h"])
    lay = fm.wait_layout(dbg, win, lambda l: l.rows.get(0) == 3 and 0 in l.cellgrid)
    res.check("Ctrl+H lists the dot-file", lay is not None,
              f"rows={fm.last_layout() and fm.last_layout().rows}")
    res.check("...and saves hidden=on", conf_hidden(dbg) == "on", f"hidden={conf_hidden(dbg)}")

    # 3. Rows: ..(0) .a.txt(1) b.txt(2) -- one artwork, the type's.
    if lay:
        gx, gy, gcw, gch, gcols = lay.cellgrid[0]

        def art(view):    # the cell's top part: the icon, not its label
            return (lay.ox + gx + (view % gcols) * gcw, lay.oy + gy + (view // gcols) * gch,
                    gcw, gch * 45 // 100)
        dbg.settle()
        png = os.path.join(tmp, "fm_hidden.png")
        qmp.screenshot(png)
        dot, plain = ink(png, art(1)), ink(png, art(2))
        res.check("a shown dot-file's icon is washed: well under its neighbour's ink",
                  0 < dot < plain * 70 // 100, f"dot={dot} plain={plain} grid={lay.cellgrid[0]}")

    # 4.
    at = lay or fm.last_layout()
    r = fm.btn_rect(at, "view") if at else None
    pop = None
    for _ in range(2):
        if not r:
            break
        dbg.warp_cursor(qmp, at.ox + r[0] + r[2] // 2, at.oy + r[1] + r[3] // 2)
        time.sleep(0.4)   # sleep-ok: the hover lands before the click (fm_group_test.settled_click)
        qmp.click()
        pop = fm.wait_layout(dbg, win, lambda l: VIEW_HIDDEN_ROW in l.popitems, timeout=6.0)
        if pop:
            break
    res.check("View opens with a Hidden files row", pop is not None,
              f"popup={fm._popup_state(dbg, win)}")
    if pop:
        x, y, w, h = pop.popitems[VIEW_HIDDEN_ROW]
        dbg.warp_cursor(qmp, pop.ox + x + w // 2, pop.oy + y + h // 2)
        time.sleep(0.4)   # sleep-ok: the hover lands before the click (fm_group_test.settled_click)
        qmp.click()
        lay = fm.wait_layout(dbg, win, lambda l: l.rows.get(0) == 2)
        res.check("View > Hidden files takes the dot-file away again", lay is not None,
                  f"rows={fm.last_layout() and fm.last_layout().rows}")
        res.check("...and saves hidden=off", conf_hidden(dbg) == "off", f"hidden={conf_hidden(dbg)}")
    dbg.close_window(fm.TITLE)

    # 5. The desktop: the option on, a dot-file beside a plain one.
    dbg.write_lines(fm.FILES_CONF, ["hidden=on"])
    dbg.write_lines(f"{DESKTOP}/.zz-hidden.txt", ["hidden"])
    dbg.write_lines(f"{DESKTOP}/zz-plain.txt", ["plain"])
    # ...and a picture twice: a thumbnail is drawn by its own path.
    dbg.as_user(f"cp /usr/share/pictures/swatches.gif {DESKTOP}/.zz-pic.gif")
    dbg.as_user(f"cp /usr/share/pictures/swatches.gif {DESKTOP}/zz-pic.gif")
    want = (".zz-hidden.txt", "zz-plain.txt", ".zz-pic.gif", "zz-pic.gif")

    def ready(icons):
        return all(n in icons for n in want) and icons[".zz-pic.gif"]["thumb"] and icons["zz-pic.gif"]["thumb"]
    icons = {}
    deadline = time.time() + 15
    while time.time() < deadline:
        icons = {i["name"]: i for i in dbg.json("gui icons --json")["icons"]}
        if ready(icons):
            break
        time.sleep(0.5)   # sleep-ok: polling the desktop's own report, not a pause
    have = ready(icons)
    res.check("the desktop shows the dot-files under hidden=on, the pictures as thumbnails", have,
              f"icons={sorted(icons)}")
    if have:
        px = dbg.json("gui icons --json")["size"]
        dbg.settle()
        png = os.path.join(tmp, "desk_hidden.png")
        qmp.screenshot(png)

        # ASSUMES A DARK WALLPAPER under the icons, which a fresh image's
        # default is: faded, a white page sinks toward it.
        def box(i):     # the artwork square, centred over the label
            return (i["x"] + (i["w"] - px) // 2, i["y"], px, px)
        hid, pl = bright(png, box(icons[".zz-hidden.txt"])), bright(png, box(icons["zz-plain.txt"]))
        res.check("the desktop draws it faded: its brightest ink well under the plain file's",
                  hid < pl * 85 // 100, f"hidden={hid} plain={pl} at {icons['.zz-hidden.txt']} {icons['zz-plain.txt']}")
        # The brightest 1%: the white frame, the box being mostly wallpaper.
        hid, pl = (bright(png, box(icons[".zz-pic.gif"]), 0.99),
                   bright(png, box(icons["zz-pic.gif"]), 0.99))
        res.check("...and a hidden picture's thumbnail too, frame and all",
                  hid < pl * 85 // 100, f"hidden={hid} plain={pl}")



def main():
    ap = argparse.ArgumentParser(description=__doc__)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--logs", default=None)
    args = ap.parse_args()
    port_guard.resolve_instance(args, "fm_hidden_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    tmp = args.logs or tempfile.mkdtemp(prefix="fm_hidden_")
    os.makedirs(tmp, exist_ok=True)
    try:
        run(dbg, qmp, res, tmp)
    finally:
        dbg.close()
    print(f"\nfm_hidden_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print(f"  FAILED: {f}")
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
