#!/usr/bin/env python3
"""The File Manager's selection bar (ui/uui_selbar.h) end to end, asserted from the
app's own report and by pixel:

1. **Nothing selected, no bar**; Ctrl+A on two files puts it up with **"2 selected"**,
   its pill DRAWN in the accent (a pixel in the pill), a sidebar pixel unchanged.
2. **Rename is greyed for two** (the bar's own rule: one item's verb).
3. **A press on the pill reaches nothing beneath**: the listing under it would take a
   press on empty space as "select nothing", and the count stays 2.
4. **The listing does not light under the card**: the pointer parked on the card over a
   cell (a folder of 60, so cells run under it) leaves the pane's hover at -1, and the
   control -- the pointer on a cell beside the card -- lights one.
5. **The last row scrolls clear of the card**: wheeled to the end with the bar up, the
   last cell's bottom is above the card's top (the listing's tail room).
6. **Copy puts the two on the clipboard**: Ctrl+V in another folder pastes both, a
   file from the build still dated by it.
7. **Delete sends them to the Recycle Bin** (the card's question answered with Enter).
8. **The close lets go**: the bar goes and nothing is selected.
9. **Turned off** (`selection_bar`, View > Selection bar): no bar, and the path bar's
   right end says "2 selected" and the size instead.

What a broken version would still pass: none of 3-5 if the card were not FLOATING or the
listing kept no room (the positive control, mutate.py style: dropping UUI_FLOATING from
files.c's item reddens 4; tail_px 0 in fm_view.c reddens 5).
"""

RUNNER = {
    "name": "fmselbar",
    "covers": "the selection bar: count, Rename greyed for two, presses and hover stop at the card, "
              "the last row scrolls clear, Copy, Delete, the close",
}

import argparse
import os
import re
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

ROOT = "/home/user/selbar"
DEST = "/home/user/selbar-dest"
MANY = "/home/user/selbar-many"
K_CTRL_A = "0x01"
SEL_COPY, SEL_RENAME, SEL_DELETE = 0, 2, 3   # files.c's sel_actions


def load(png):
    from PIL import Image
    return Image.open(png).convert("RGB")


def rgb_at(im, x, y):
    return im.getpixel((x, y)) if 0 <= x < im.width and 0 <= y < im.height else None


def close_to(a, b, tol=24):
    return a is not None and b is not None and all(abs(x - y) <= tol for x, y in zip(a, b))


def run(dbg, qmp, res, tmp):
    def sh(cmd):
        return dbg.send(f"sh {cmd}") or ""

    def wait(pred, timeout=15.0):
        end = time.time() + timeout
        while time.time() < end:
            if pred():
                return True
            time.sleep(0.3)   # sleep-ok: polling the guest's listing, not a pause
        return False

    dbg.user_dir(ROOT)
    dbg.user_dir(DEST)
    dbg.user_dir(MANY)
    # Dated by the build: a copy made now is told from one that kept its date.
    dbg.as_user(f"cp -p /etc/os-release {ROOT}/alpha.txt")
    dbg.write_lines(f"{ROOT}/beta.txt", ["two"])
    sh(f"mkfiles {MANY} 60")
    dbg.write_lines(fm.FILES_CONF, ["panes=1", "tree=0", "left_view=large", "details_pane=0"])
    win = dbg.spawn(f"{fm.SPAWN_PATH} {ROOT}", fm.TITLE)
    if not res.check("the File Manager opens on the fixture", win is not None, "no window"):
        return
    lay = fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == ROOT and l.rows.get(0) == 2 and 0 in l.cellgrid)
    if not res.check("it lists the two files", lay is not None, f"rows={fm.last_layout() and fm.last_layout().rows}"):
        return
    res.check("nothing selected: no selection bar", not lay.selbar.get("count"), f"selbar={lay.selbar}")

    # 1. Ctrl+A: two selected.
    tb = lay.treebox
    side = (lay.ox + tb[0] + 6, lay.oy + tb[1] + tb[3] - 6)   # low in the places column: no row there
    dbg.settle()
    png0 = os.path.join(tmp, "selbar_before.png")
    qmp.screenshot(png0)
    dbg.key(K_CTRL_A)
    lay = fm.wait_layout(dbg, win, lambda l: l.selbar.get("count") == 2 and fm.selbar_rect(l, "pill"))
    if not res.check("Ctrl+A on two files: the bar says 2", lay is not None,
                     f"selbar={fm.last_layout() and fm.last_layout().selbar}"):
        return
    dbg.settle()
    png1 = os.path.join(tmp, "selbar_up.png")
    qmp.screenshot(png1)
    im0, im1 = load(png0), load(png1)
    px, py, pw, ph = fm.selbar_rect(lay, "pill")
    pill = rgb_at(im1, lay.ox + px + 6, lay.oy + py + ph // 2)
    seg = lay.pathseg[max(lay.pathseg)] if lay.pathseg else None   # where you are: the accent chip
    accent = rgb_at(im1, lay.ox + seg[0] + 6, lay.oy + seg[1] + seg[3] // 2) if seg else None
    res.check("...its pill is drawn in the accent (the path's own chip's colour)", close_to(pill, accent),
              f"pill={pill} accent={accent}")
    res.check("...and the places column did not change (the control)",
              rgb_at(im0, *side) == rgb_at(im1, *side), f"{rgb_at(im0, *side)} -> {rgb_at(im1, *side)}")

    # 2.
    res.check("Rename is greyed for two, the others live", lay.selbar.get("greyed") == [SEL_RENAME],
              f"greyed={lay.selbar.get('greyed')}")

    # 3. A press on the pill: the listing beneath would have selected nothing.
    # A click on empty listing space beside the card is what the listing would
    # do with it: select nothing. Settled first, so the frame after the
    # click is the one read, not the cached one before it.
    fm.sure_click(dbg, qmp, lay.ox + px + pw // 2, lay.oy + py + ph // 2)
    dbg.settle()
    lay = fm.wait_layout(dbg, win, lambda l: l.selbar.get("count") is not None, timeout=6.0) or fm.last_layout()
    res.check("a click on the bar's pill reaches nothing beneath: still 2 selected",
              lay is not None and lay.selbar.get("count") == 2 and lay.marked[0] == 2,
              f"selbar={lay and lay.selbar} marked={lay and lay.marked}")

    # 6. Copy, then paste in another folder.
    r = fm.selbar_rect(lay, SEL_COPY)
    if r:
        fm.sure_click(dbg, qmp, lay.ox + r[0] + r[2] // 2, lay.oy + r[1] + r[3] // 2)
    dbg.settle()
    dbg.key(fm.K_CTRL_L)
    fm.wait_layout(dbg, win, lambda l: l.pathedit == 1)
    for ch in DEST:
        dbg.key("0x2f" if ch == "/" else ch)
    dbg.key(fm.K_ENTER)
    fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == DEST)
    dbg.key(fm.K_CTRL_V)
    pasted = wait(lambda: sorted(fm.listing(dbg, DEST)) == ["alpha.txt", "beta.txt"])
    res.check("the bar's Copy put both on the clipboard: Ctrl+V pastes them elsewhere", r is not None and pasted,
              f"button={r} dest={fm.listing(dbg, DEST)}")
    dates = [re.findall(r"modified:\s*(.+)", dbg.as_user(f"stat {d}/alpha.txt") or "") for d in (ROOT, DEST)]
    built = re.findall(r"modified:\s*(.+)", dbg.send("sh stat /etc/os-release") or "")
    res.check("...and the copy keeps its date", built and dates == [built, built], f"built {built}, {dates}")

    # 4. + 5. The big folder: cells run under the card.
    dbg.key(fm.K_CTRL_L)
    fm.wait_layout(dbg, win, lambda l: l.pathedit == 1)
    for ch in MANY:
        dbg.key("0x2f" if ch == "/" else ch)
    dbg.key(fm.K_ENTER)
    lay = fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == MANY and l.rows.get(0) == 60 and 0 in l.cellgrid)
    dbg.key(K_CTRL_A)
    lay = fm.wait_layout(dbg, win, lambda l: l.selbar.get("count") == 60 and fm.selbar_rect(l, "box")) or lay
    box = fm.selbar_rect(lay, "box") if lay else None
    if res.check("Ctrl+A on 60: the bar is up", box is not None, f"selbar={lay and lay.selbar}"):
        gx, gy, cw, ch, cols = lay.cellgrid[0]
        # A point on the card's pill-less stretch (its close button's left), over a cell.
        cx, cy = fm.selbar_rect(lay, "close")[0] - 4, box[1] + box[3] // 2
        dbg.warp_cursor(qmp, lay.ox + cx, lay.oy + cy)
        dbg.settle()
        # NO REPORT IS THE RIGHT ANSWER: a pointer that lights nothing draws no
        # frame, and the app logs only a changed one. The last report stands.
        now = fm.layout_now(dbg, win, tries=20) or (fm.last_layout() if fm.layout_is_current() else None)
        under = now.hoverv.get(0) if now else None
        res.check("the pointer on the card lights no cell beneath it", under == -1, f"hoverv={under}")
        # The control: the same column, a cell above the card.
        dbg.warp_cursor(qmp, lay.ox + cx, lay.oy + gy + ch // 2)
        lit = fm.wait_layout(dbg, win, lambda l: l.hoverv.get(0, -1) >= 0, timeout=6.0)
        res.check("...and beside the card a cell lights (the control)", lit is not None,
                  f"hoverv={fm.last_layout() and fm.last_layout().hoverv}")
        # 5. To the end with the wheel.
        dbg.warp_cursor(qmp, lay.ox + gx + cw // 2, lay.oy + gy + ch // 2)
        for _ in range(30):
            qmp.wheel("down", 1)
        dbg.settle()
        lay = fm.layout_now(dbg, win)
        gx, gy, cw, ch, cols = lay.cellgrid[0]
        last_bottom = gy + ((60 - 1) // cols + 1) * ch
        res.check("wheeled to the end, the last row's bottom is above the card",
                  last_bottom <= box[1], f"last row bottom {last_bottom}, card top {box[1]}, grid {lay.cellgrid[0]}")

    # 7. Delete: back in the two-file folder, both to the bin.
    dbg.key(fm.K_LEFT, mods="alt")
    dbg.key(fm.K_LEFT, mods="alt")
    lay = fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == ROOT)
    dbg.key(K_CTRL_A)
    lay = fm.wait_layout(dbg, win, lambda l: l.selbar.get("count") == 2 and fm.selbar_rect(l, SEL_DELETE)) or lay
    r = fm.selbar_rect(lay, SEL_DELETE) if lay else None
    if r:
        fm.sure_click(dbg, qmp, lay.ox + r[0] + r[2] // 2, lay.oy + r[1] + r[3] // 2)
    asked = fm.wait_layout(dbg, win, lambda l: l.dialog == 1, timeout=8.0) is not None
    if asked:
        dbg.key(fm.K_ENTER)
    gone = wait(lambda: fm.listing(dbg, ROOT) == [])
    res.check("the bar's Delete asks, then both go", r is not None and asked and gone,
              f"button={r} asked={asked} left={fm.listing(dbg, ROOT)}")

    # 8. The close: in DEST, two selected, then the close.
    dbg.key(fm.K_CTRL_L)
    fm.wait_layout(dbg, win, lambda l: l.pathedit == 1)
    for ch in DEST:
        dbg.key("0x2f" if ch == "/" else ch)
    dbg.key(fm.K_ENTER)
    fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == DEST and l.rows.get(0) == 2)
    dbg.key(K_CTRL_A)
    lay = fm.wait_layout(dbg, win, lambda l: l.selbar.get("count") == 2 and fm.selbar_rect(l, "close"))
    r = fm.selbar_rect(lay, "close") if lay else None
    if r:
        fm.sure_click(dbg, qmp, lay.ox + r[0] + r[2] // 2, lay.oy + r[1] + r[3] // 2)
    lay = fm.wait_layout(dbg, win, lambda l: not l.selbar.get("count") and l.marked[0] == 0)
    res.check("the bar's close lets go: no bar, nothing marked", r is not None and lay is not None,
              f"button={r} selbar={fm.last_layout() and fm.last_layout().selbar}")

    # 9. View > Selection bar off: a selection brings no bar, the path says it instead.
    dbg.close_window(fm.TITLE)
    dbg.write_lines(fm.FILES_CONF, ["panes=1", "tree=0", "left_view=details", "details_pane=0", "selection_bar=off"])
    win = dbg.spawn(f"{fm.SPAWN_PATH} {DEST}", fm.TITLE)
    fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == DEST and l.rows.get(0) == 2)
    dbg.key(K_CTRL_A)
    lay = fm.wait_layout(dbg, win, lambda l: l.marked[0] == 2)
    res.check("the bar turned off: two selected bring none", lay is not None and not lay.selbar.get("count"),
              f"selbar={lay and lay.selbar}")
    res.check("...and the path bar says how many and how big",
              lay is not None and re.fullmatch("2 selected \u00b7 .+", lay.notetext) is not None, f"note={lay and lay.notetext!r}")
    dbg.key(fm.K_ESC)
    lay = fm.wait_layout(dbg, win, lambda l: l.marked[0] == 0)
    res.check("...Esc lets go, and it counts the folder again", lay is not None and lay.notetext == "2 items",
              f"note={lay and lay.notetext!r}")
    dbg.close_window(fm.TITLE)
    dbg.write_lines(fm.FILES_CONF, ["panes=1", "tree=0", "left_view=large", "details_pane=0"])
    sh(f"rm -r {ROOT}")
    sh(f"rm -r {DEST}")
    sh(f"rm -r {MANY}")
    sh("trash empty")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--logs", default=None)
    args = ap.parse_args()
    port_guard.resolve_instance(args, "fm_selbar_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    tmp = args.logs or tempfile.mkdtemp(prefix="fm_selbar_")
    os.makedirs(tmp, exist_ok=True)
    try:
        run(dbg, qmp, res, tmp)
    finally:
        dbg.close()
    print(f"\nfm_selbar_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print(f"  FAILED: {f}")
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
