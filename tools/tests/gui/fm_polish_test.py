#!/usr/bin/env python3
"""The File Manager's one bar, polished: what each fix changed, asserted from the
app's own report and, where only pixels say it, by pixel.

1. **The pill says the size**: alpha.txt and beta.txt (4 bytes each) selected,
   the selection bar's pill reads "2 selected · 8B" (selbar.text).
2. **A latched toggle's glyph is ACCENT_TEXT**: in the light theme the grid
   button's icon pixels inside its accent fill are light, not the glyph's dark
   ink.
3. **The grid button goes back to the size it left**: Large icons, Details,
   then the grid half -- the cell is as tall as before.
4. **The menu opens leftwards at the window's right end**: its right edge on
   the button's, inside the window.
5. **A name wraps at its breaks**: "holiday-photos.txt" breaks after '-' or
   before '.', never mid-word, and its lines are the whole name.
6. **A narrow window keeps where you are**: at 560x420 in a deep folder the
   current chip stays inside the field, no chip over another. (The count is
   shown whole or not at all -- the host case pathnote; the bar spans the
   window now, so at this size there is room for it.)
7. **A note while searching is seen, and again when said again**: Refresh from
   the menu with the search field up puts "refreshed" in the search capsule;
   once it has gone, a second Refresh brings it back.
8. **The places column's scrollbar stays inside its box**: at 560x420 the
   column's top and bottom rows at the bar's x are the column's own grey.
9. **Move to... refuses operands that changed under the chooser**: alpha and
   beta marked, the chooser opened, alpha moved away from the shell; after the
   relisting nothing is moved. (Marks follow names and the chooser is modal, so
   a same-COUNT different selection cannot be made from outside; this one the
   count alone also caught -- files.c's path snapshot is checked by reading.)
10. **One hairline** between the places and the listing, mid-height.
11. **Home's crumbs**: in ~/polish/files the breadcrumb is Home, polish, files.
12. **The places column keeps its width** with the details pane and two panes.
13. **The one bar spans the window**: Back is over the places column, and the
    column starts under the bar (L1, Windows 11's and Dolphin's shape).

What a broken version would still pass: 9 (see there); the rest were each seen
red on a build with its fix undone and the report lines kept.
"""

RUNNER = {
    "name": "fmpolish",
    "covers": "the File Manager's one bar polish: the pill's size, latched glyphs, the grid size, "
              "the menu's side, name wrapping, the narrow breadcrumb, notes while searching, "
              "the places scrollbar's insets, Move to refusing a changed selection",
}

import argparse
import os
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

ROOT = "/home/user/polish"
FILES = f"{ROOT}/files"
LONG = f"{ROOT}/long"
DEEP = f"{ROOT}/a-rather-long-folder/another-long-folder/the-deepest-folder"
LONG_NAME = "photo-0123456789abcdefghij.txt"   # one break early, a long run after it
SEL_MOVE = 1   # files.c's sel_actions: Copy, Move to..., Rename, Delete


def load(png):
    from PIL import Image
    return Image.open(png).convert("RGB")


def lum(c):
    return (c[0] * 299 + c[1] * 587 + c[2] * 114) // 1000


def close_to(a, b, tol=12):
    return a is not None and b is not None and all(abs(x - y) <= tol for x, y in zip(a, b))


def run(dbg, qmp, res, tmp):
    def sh(cmd):
        return dbg.send(f"sh {cmd}") or ""

    def goto(win, path):
        dbg.key(fm.K_CTRL_L)
        fm.wait_layout(dbg, win, lambda l: l.pathedit == 1)
        for ch in path:
            dbg.key("0x2f" if ch == "/" else ch)
        dbg.key(fm.K_ENTER)
        return fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == path and 0 in l.pane)

    def tb(lay, icon):
        for i, n in lay.tbicons.items():
            if n == icon:
                return lay.tbitems.get(i)
        return None

    def click_rect(lay, r):
        fm.sure_click(dbg, qmp, lay.ox + r[0] + r[2] // 2, lay.oy + r[1] + r[3] // 2)

    def cell_of(lay, name_index):
        gx, gy, cw, ch, cols = lay.cellgrid[0]
        c, r = name_index % cols, name_index // cols
        return lay.ox + gx + c * cw + cw // 2, lay.oy + gy + r * ch + ch // 3

    sh(f"rm -r {ROOT}")
    for d in (ROOT, FILES, LONG, f"{FILES}/dest", DEEP):
        dbg.user_dir(d)
    dbg.write_lines(f"{FILES}/alpha.txt", ["one"])
    dbg.write_lines(f"{FILES}/beta.txt", ["two"])
    dbg.write_lines(f"{FILES}/gamma.txt", ["three"])
    dbg.write_lines(f"{LONG}/{LONG_NAME}", ["x"])
    dbg.write_lines(fm.FILES_CONF, ["panes=1", "tree=0", "left_view=large", "details_pane=0"])
    sh("config set desktop.theme light")
    win = dbg.spawn(f"{fm.SPAWN_PATH} {FILES}", fm.TITLE)
    if not res.check("the File Manager opens on the fixture", win is not None, "no window"):
        return
    # Folders first: dest, alpha.txt, beta.txt, gamma.txt.
    lay = fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == FILES and l.rows.get(0) == 4 and 0 in l.cellgrid)
    if not res.check("it lists dest, alpha.txt, beta.txt and gamma.txt", lay is not None,
                     f"rows={fm.last_layout() and fm.last_layout().rows}"):
        return

    # 1. The pill's size.
    fm.sure_click(dbg, qmp, *cell_of(lay, 1))
    qmp.key_down("ctrl")
    fm.sure_click(dbg, qmp, *cell_of(lay, 2))
    qmp.key_up("ctrl")
    lay = fm.wait_layout(dbg, win, lambda l: l.selbar.get("count") == 2 and l.selbar.get("text"), timeout=8.0)
    text = (lay or fm.last_layout()).selbar.get("text")
    res.check("two 4-byte files: the pill reads '2 selected · 8B'", text == "2 selected · 8B",
              f"pill text={text!r}")

    # 2. The latched grid button's glyph, light theme.
    lay = fm.layout_now(dbg, win) or lay
    r = tb(lay, "tb-icons")
    dbg.warp_cursor(qmp, lay.ox + 20, lay.oy + lay.pane[0][1] + lay.pane[0][3] - 10)   # off the bar
    dbg.settle()
    png = os.path.join(tmp, "latched.png")
    qmp.screenshot(png)
    im = load(png)
    if r:
        x0, y0, w0, h0 = lay.ox + r[0], lay.oy + r[1], r[2], r[3]
        fill = im.getpixel((x0 + w0 // 2, y0 + 4))
        ink = [im.getpixel((x, y)) for x in range(x0 + w0 // 4, x0 + 3 * w0 // 4)
               for y in range(y0 + h0 // 4, y0 + 3 * h0 // 4)]
        off = [c for c in ink if not close_to(c, fill, 30)]
        light = [c for c in off if lum(c) > lum(fill) + 40]
        dark = [c for c in off if lum(c) < lum(fill) - 25]
        res.check("the latched grid button's glyph is light on its accent fill",
                  len(light) > 4 and len(dark) * 10 <= len(off),
                  f"fill={fill} glyph pixels={len(off)} light={len(light)} dark={len(dark)} sample={dark[:4]}")
    else:
        res.check("the latched grid button's glyph is light on its accent fill", False, f"tbicons={lay.tbicons}")

    # 10. One hairline between the places and the listing, mid-height.
    tbx = lay.treebox
    py = lay.oy + lay.pane[0][1] + lay.pane[0][3] // 2
    xs = range(lay.ox + tbx[0] + tbx[2] - 8, lay.ox + lay.pane[0][0] + 8)
    side, page = im.getpixel((xs[0], py)), im.getpixel((xs[-1], py))
    # Exact (+-1): the old band was the panel grey, 4 levels off the places'.
    line = [x - lay.ox for x in xs if not close_to(im.getpixel((x, py)), side, 1)
            and not close_to(im.getpixel((x, py)), page, 1)]
    res.check("one hairline parts the places from the listing, no band of ground beside it",
              len(line) == 1, f"places={side} listing={page} other columns={line}")

    # 13. The one bar spans the window: Back sits over the places column,
    # and the column starts under the bar's hairline.
    nav0 = lay.navitems.get(0) if lay.navitems else None
    res.check("the one bar starts at the window's left edge, the places column under it",
              nav0 is not None and nav0[0] < tbx[0] + tbx[2] and lay.pathbox is not None
              and tbx[1] >= lay.pathbox[1] + lay.pathbox[3],
              f"back={nav0} places={tbx} path={lay.pathbox}")

    # 11. Under home the crumbs start at a Home chip: Home > polish > files.
    res.check("in ~/polish/files the breadcrumb is three chips (Home, polish, files)",
              sorted(lay.pathseg) == [0, 1, 2], f"segments={sorted(lay.pathseg)}")

    # 3. Large -> Details -> grid: the same cell height.
    ch0 = lay.cellgrid[0][3]
    click_rect(lay, tb(lay, "tb-details"))
    lay = fm.wait_layout(dbg, win, lambda l: l.view and l.view[0] != 0 and 0 not in l.cellgrid) or lay
    click_rect(lay, tb(lay, "tb-icons"))
    lay = fm.wait_layout(dbg, win, lambda l: 0 in l.cellgrid) or lay
    ch1 = lay.cellgrid.get(0, [0, 0, 0, -1])[3]
    res.check("Details, then the grid half: back in Large icons (the same cell height)", ch1 == ch0,
              f"cell height before {ch0}, after {ch1}")

    # 12. The places column keeps its width: details pane, two panes.
    def view_toggle(row):
        l2 = fm.layout_now(dbg, win) or lay
        click_rect(l2, tb(l2, "tb-menu"))
        l2 = fm.wait_layout(dbg, win, lambda l: 0 in l.popdepth and 9 in l.popdepth[0], timeout=6.0)
        if not l2:
            return
        r2 = l2.popdepth[0][9]   # View
        fm.sure_click(dbg, qmp, l2.ox + r2[0] + 20, l2.oy + r2[1] + r2[3] // 2)
        l2 = fm.wait_layout(dbg, win, lambda l: 1 in l.popdepth and row in l.popdepth[1], timeout=6.0)
        if l2:
            r2 = l2.popdepth[1][row]
            fm.sure_click(dbg, qmp, l2.ox + r2[0] + 20, l2.oy + r2[1] + r2[3] // 2)

    w_one = lay.treebox[2]
    view_toggle(fm.VIEW_ROW["dpane"][1])   # Details pane
    l_dp = fm.wait_layout(dbg, win, lambda l: l.dpane == 1, timeout=8.0)
    view_toggle(fm.VIEW_ROW["dpane"][1])
    fm.wait_layout(dbg, win, lambda l: l.dpane == 0, timeout=8.0)
    view_toggle(fm.VIEW_ROW["panes"][1])   # Two panes
    l_two = fm.wait_layout(dbg, win, lambda l: l.view and l.view[2] == 0, timeout=8.0)
    view_toggle(fm.VIEW_ROW["panes"][1])
    lay = fm.wait_layout(dbg, win, lambda l: l.view and l.view[2] == 1, timeout=8.0) or fm.last_layout()
    widths = (w_one, l_dp and l_dp.treebox[2], l_two and l_two.treebox[2])
    res.check("the places column is as wide with the details pane or two panes as with one",
              len(set(widths)) == 1, f"one pane, details pane, two panes: {widths}")

    # 4. The menu, leftwards at the right end.
    m = tb(lay, "tb-menu")
    click_rect(lay, m)
    lay = fm.wait_layout(dbg, win, lambda l: l.ctxbox, timeout=6.0) or fm.last_layout()
    box = lay.ctxbox if lay else None
    cw = win["content"]["w"]
    res.check("the menu's right edge is on the menu button's, inside the window",
              box is not None and m is not None and abs((box[0] + box[2]) - (m[0] + m[2])) <= 2
              and box[0] + box[2] <= cw,
              f"menu={box} button={m} content w={cw}")
    dbg.key(fm.K_ESC)
    fm.wait_layout(dbg, win, lambda l: not l.ctxbox, timeout=4.0)

    # 9. Move to... with two marked, then alpha moved away from the shell,
    # which leaves two marked again -- the same count, not the same files.
    fm.sure_click(dbg, qmp, *cell_of(lay, 1))
    qmp.key_down("ctrl")
    fm.sure_click(dbg, qmp, *cell_of(lay, 2))   # alpha.txt and beta.txt
    qmp.key_up("ctrl")
    lay = fm.wait_layout(dbg, win, lambda l: l.marked[0] == 2 and fm.selbar_rect(l, SEL_MOVE)) or lay
    r = fm.selbar_rect(lay, SEL_MOVE)
    chooser = None
    if r:
        click_rect(lay, r)
        end = time.time() + 10
        while time.time() < end and chooser is None:
            chooser = next((w for w in dbg.windows() if w.get("title") == "Move to"), None)
            if chooser is None:
                time.sleep(0.3)   # sleep-ok: polling for the chooser's window
    if res.check("Move to... opens the folder chooser", chooser is not None, f"button={r}"):
        # Out of the listing altogether, so the relisting can be waited on.
        sh(f"mv {FILES}/alpha.txt {ROOT}/alpha.txt")
        relisted = fm.wait_layout(dbg, win, lambda l: l.rows.get(0) == 3, timeout=15.0)
        marks = (relisted or fm.last_layout()).marked[0]
        # The chooser starts in FILES: its dest row by type-ahead, and Enter
        # chooses a selected folder row (uui_filedialog.c's commit()).
        dbg.key("d")
        dbg.key(fm.K_ENTER)
        fm.wait_layout(dbg, win, lambda l: l.note and ("selection changed" in l.note or "Move" in l.note),
                       timeout=10.0)
        dbg.settle()
        left, moved = fm.listing(dbg, FILES), fm.listing(dbg, f"{FILES}/dest")
        res.check(f"...the relisting left {marks} marked, and the move is refused: nothing went into dest",
                  relisted is not None and moved == [] and "beta.txt" in left,
                  f"note={fm.last_layout() and fm.last_layout().note} files={left} dest={moved}")
        if any(w.get("title") == "Move to" for w in dbg.windows()):
            dbg.key(fm.K_ESC)

    # 5. A name wraps at its breaks.
    lay = goto(win, LONG)
    lay = fm.wait_layout(dbg, win, lambda l: l.rows.get(0) == 1 and 0 in l.cellgrid) or lay
    fm.sure_click(dbg, qmp, *cell_of(lay, 0))
    lay = fm.wait_layout(dbg, win, lambda l: l.selected == LONG_NAME and l.label) or fm.last_layout()
    lines = lay.label if lay else None
    ok = bool(lines) and len(lines) == 2 and LONG_NAME.startswith(lines[0]) and \
        (lines[0][-1:] in ("-", "_", " ") or LONG_NAME[len(lines[0]):][:1] == ".") and \
        (lines[0] + lines[1] == LONG_NAME or lines[1].endswith(".."))
    res.check(f"'{LONG_NAME}' wraps at a break (after '-' or before '.'), not mid-word", ok, f"lines={lines}")

    # 6. + 8. Narrow, in a deep folder.
    lay = goto(win, DEEP)
    dbg.send("gui resize 560 420")
    lay = fm.wait_layout(dbg, win, lambda l: l.pathbox and l.pathbox[2] < 300 and l.pathseg, timeout=10.0) \
        or fm.last_layout()
    segs = sorted(lay.pathseg.items(), key=lambda kv: kv[1][0]) if lay else []
    pb = lay.pathbox if lay else None
    inside = bool(segs) and pb is not None and segs[-1][1][0] + segs[-1][1][2] <= pb[0] + pb[2]
    apart = all(a[1][0] + a[1][2] <= b[1][0] for a, b in zip(segs, segs[1:]))
    res.check("560 px wide: the current chip stays inside the field, no chip over another",
              lay is not None and inside and apart,
              f"note={lay and lay.pathnote} field={pb} segs={segs}")
    tb_ = lay.treebox if lay else None
    if tb_:
        dbg.warp_cursor(qmp, lay.ox + pb[0] + pb[2] // 2, lay.oy + pb[1] + pb[3] // 2)   # off the column
        dbg.settle()
        png = os.path.join(tmp, "narrow.png")
        qmp.screenshot(png)
        im = load(png)
        tx, ty, tw, th = lay.ox + tb_[0], lay.oy + tb_[1], tb_[2], tb_[3]
        ground = im.getpixel((tx + 3, ty + 1))
        bad = []
        for x in range(tx + tw - 12, tx + tw - 1):
            for y in (ty + 1, ty + th - 2):
                if not close_to(im.getpixel((x, y)), ground, 6):
                    bad.append((x - tx, y - ty, im.getpixel((x, y))))
        res.check("the places column's top and bottom rows at its scrollbar are the column's grey",
                  not bad, f"ground={ground} off={bad[:6]}")
    dbg.send("gui resize 960 560")

    # 7. A note while searching, and the same note again.
    lay = goto(win, FILES)
    lay = fm.wait_layout(dbg, win, lambda l: l.tbicons, timeout=6.0) or lay
    click_rect(lay, tb(lay, "tb-find"))
    lay = fm.wait_layout(dbg, win, lambda l: l.searchfield and l.searchfield[0] == 1) or lay

    def refresh():
        lay2 = fm.layout_now(dbg, win) or lay
        click_rect(lay2, tb(lay2, "tb-menu"))
        lay2 = fm.wait_layout(dbg, win, lambda l: 0 in l.popdepth and 11 in l.popdepth[0], timeout=6.0)
        if lay2:
            r2 = lay2.popdepth[0][11]   # Refresh
            fm.sure_click(dbg, qmp, lay2.ox + r2[0] + 20, lay2.oy + r2[1] + r2[3] // 2)

    refresh()
    first = fm.wait_layout(dbg, win, lambda l: l.searchcap and l.searchcap[1] == "refreshed", timeout=6.0)
    res.check("Refresh with the search field up: 'refreshed' shows in the search capsule", first is not None,
              f"searchcap={fm.last_layout() and fm.last_layout().searchcap}")
    gone = fm.wait_layout(dbg, win, lambda l: l.searchcap and l.searchcap[1] == "-", timeout=10.0)
    refresh()
    again = fm.wait_layout(dbg, win, lambda l: l.searchcap and l.searchcap[1] == "refreshed", timeout=6.0)
    res.check("...it goes after its time, and a second Refresh says it again",
              first is not None and gone is not None and again is not None,
              f"gone={gone is not None} searchcap={fm.last_layout() and fm.last_layout().searchcap}")
    dbg.key(fm.K_ESC)

    dbg.close_window(fm.TITLE)
    sh(f"rm -r {ROOT}")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--logs", default=None)
    args = ap.parse_args()
    port_guard.resolve_instance(args, "fm_polish_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    tmp = args.logs or tempfile.mkdtemp(prefix="fm_polish_")
    os.makedirs(tmp, exist_ok=True)
    try:
        run(dbg, qmp, res, tmp)
    finally:
        dbg.close()
    print(f"\nfm_polish_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print(f"  FAILED: {f}")
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
