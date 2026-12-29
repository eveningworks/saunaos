#!/usr/bin/env python3
"""The File Manager's left pane menus (userland/apps/apps/files/fm_places.c) and the
volume cards they and the details pane open (ui/uui_fileinfo.h).

1. **Every kind of row has its own menu** -- a named place, Recent, the
   Recycle Bin, a pin at each end of the list, a disk volume, a volume
   in memory, a heading -- read from the app's `placemenu` log line, and
   the popup is OPEN (its rows are laid out), not just logged.
   The row the menu is about is LIT while it is up, by pixel with the real
   pointer in the menu, and dark once it closes.
2. **Move down / Rename / Unpin** change /home/user/.config/places.conf, read back
   with `cat`, and the tree follows. Places is ONE list (base/upins.h):
   the defaults, then the pins.
3. **A default unpins like a pin**, and **Restore default places** on a
   heading brings it back. **Drag and drop**: a row dragged above Home
   lands there; a folder dragged from the pane to the gap below the
   Recycle Bin is pinned there; a volume dragged above System moves
   there (dev: lines) but dragged into Places lands nowhere -- each read
   back from the file.
4. **Properties on a volume opens the volume page**: the window is
   titled "System Properties", logs the volume's rows, and DRAWS its
   bar -- its first pixels a folder's colour, its end the pale free part
   (a blank bar passes every log check). /usr is what `du` says, a big
   folder in /tmp is not listed, and a folder's row opens its Properties.
5. **The details pane describes a volume's root as the volume** -- its
   card, with "Open in Disks" for its button.

`--positive-control` aims step 4 at a FOLDER that is not a mount point:
its Properties is the file page, so the checks of step 4 must go red.
"""

RUNNER = {
    "name": "placesmenu",
    "covers": "left-pane menus: one per row kind, move/rename/unpin, a volume's Properties and what fills it, its details card",
}

import argparse
import os
import re
import sys
import tempfile
import time

from PIL import Image

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import filemanager_test as fm
from gui_debug import DebugConsole, enter_gui          # noqa: E402
from qmp_test import QMPSession                        # noqa: E402
import port_guard  # noqa: E402
from harness import Results, poll  # noqa: E402

PA, PB = "/home/user/pin-a", "/home/user/pin-b"
BIG = "/tmp/fmplaces.big"


def run(dbg, qmp, res, positive_control):
    def sh(cmd):
        return dbg.send(f"sh {cmd}") or ""

    def menu_log(timeout=8.0):
        end = time.time() + timeout
        seen = ""
        while time.time() < end:
            seen += "\n".join(dbg.logs("files: placemenu"))
            m = re.findall(r"files: placemenu (\S+) (\S+) rows (.*)", seen)
            if m:
                return m[-1]
            time.sleep(0.3)
        return None

    for p in (PA, PB):
        sh(f"rm -r {p}")
        sh(f"mkdir {p}")
    dbg.write_lines("/home/user/.config/places.conf", fm.places_lines(PA, PB))
    # system_drives: /tmp's row (Temporary) is one of those Options hides by default.
    dbg.write_lines(fm.FILES_CONF, ["panes=1", "tree=0", "left_view=details", "details_pane=1",
                                    "system_drives=on"])
    win = dbg.spawn(f"{fm.SPAWN_PATH} /home/user", fm.TITLE)
    res.check("the File Manager opens", win is not None, "no window")
    if not win:
        return
    # Tall enough that the column's last row (/tmp, under three headings and
    # eleven places) is on screen: the checks click rows they can see.
    dbg.send("gui resize 960 640")
    win = dbg.window(fm.TITLE) or win
    lay = fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == "/home/user" and l.treebox
                         and "/tmp" in l.treerow.values()) \
        or fm.layout_now(dbg, win)
    # Neither answered: no layout line at all. A check, not an AttributeError
    # three frames later (2026-11-21, once in a full run).
    res.check("the File Manager reports its layout", lay is not None, "no layout line")
    if lay is None:
        return

    def row_of(l, path):
        rows = [r for r, p in sorted(l.treerow.items()) if p == path]
        return rows[0] if rows else None

    def rclick_row(l, r):
        tx, ty, tw, th, trh, _ = l.treebox
        dbg.logs("files: placemenu")       # drop older lines
        fm.sure_rclick(dbg, qmp, l.ox + tx + tw // 3, l.oy + ty + r * trh + trh // 2)
        got = menu_log()
        pop = fm.wait_layout(dbg, win, lambda x: x.ctx == 1 and x.popitems, timeout=6.0)
        return got, pop

    def pick(pop, rows, label):
        """Click the row labelled `label` of the open menu."""
        labels = rows.split("|")
        if not pop or label not in labels:
            return False
        i = labels.index(label)
        if i not in pop.popitems:
            return False
        x, y, w, h = pop.popitems[i]
        fm.sure_click(dbg, qmp, pop.ox + x + w // 2, pop.oy + y + h // 2)
        return True

    def close_menu():
        dbg.key(fm.K_ESC)
        fm.wait_layout(dbg, win, lambda l: l.ctx == 0, timeout=4.0)

    # 1. a menu per kind
    # ONE LIST: the defaults (Home, Recent ... Recycle Bin), then PA and PB
    # -- the old pins-only file is read as the defaults followed by it.
    # Home leads, so Recent can move up as well as down.
    LIST = "Rename...|{up}{down}Unpin from Places"
    def lst(up, down):
        return LIST.format(up="Move up|" if up else "", down="Move down|" if down else "")
    want = {
        "/home/user": ("place", "Open|Open in new tab|-|" + lst(0, 1) + "|-|Copy path|Open in Terminal|-|Properties"),
        "recent:/": ("recent", "Open|Open in new tab|-|Clear list|-|" + lst(1, 1)),
        "trash:/": ("bin", "Open|Open in new tab|-|Restore all|Empty Recycle Bin|Recycle Bin settings...|-|"
                           + lst(1, 1)),
        PA: ("place", "Open|Open in new tab|-|" + lst(1, 1) + "|-|Copy path|Open in Terminal|-|Properties"),
        PB: ("place", "Open|Open in new tab|-|" + lst(1, 0) + "|-|Copy path|Open in Terminal|-|Properties"),
        "/": ("volume", "Open|Open in new tab|-|Copy path|Open in Terminal|-|Open in Disks|Check...|-|Properties"),
        "/tmp": ("volume", "Open|Open in new tab|-|Copy path|Open in Terminal|-|Properties"),
    }
    for path, (kind, rows) in want.items():
        lay = fm.wait_layout(dbg, win, lambda l: l.ctx == 0) or lay
        r = row_of(lay, path)
        if r is None:
            res.check(f"the {path} row's menu", False, f"no row: {lay.treerow}")
            continue
        got, pop = rclick_row(lay, r)
        ok = got is not None and got[0] == kind and got[1] == path and got[2] == rows
        res.check(f"the {kind} row {path} has its own menu, open", ok and pop is not None,
                  f"got={got} popup={pop is not None}")
        close_menu()

    # 1b. the row a menu is about stays lit while the menu is up: read with
    # the REAL pointer inside the menu, so an ordinary hover cannot pass it.
    def lit(l):
        """The tree's rows whose ground is not the column's, by path."""
        tx, ty, _, th, trh, _ = l.treebox
        with tempfile.TemporaryDirectory() as tmp:
            im = Image.open(qmp.screenshot(os.path.join(tmp, "lit.png"))).convert("RGB")
        out = []
        for r, p in sorted(l.treerow.items()):
            y = l.oy + ty + r * trh + trh // 2
            if p != "-" and (r + 1) * trh <= th and im.getpixel((l.ox + tx + 8, y)) != im.getpixel((l.ox + tx + 1, y)):
                out.append(p)
        return out

    def open_on(path):
        """The menu on `path`'s row, the pointer moved into it: the layout then."""
        l = fm.wait_layout(dbg, win, lambda l: l.ctx == 0) or lay
        _, pop = rclick_row(l, row_of(l, path))
        if not pop:
            return l
        x, y, w, h = pop.popitems[min(pop.popitems)]
        dbg.warp_cursor(qmp, pop.ox + x + w - 12, pop.oy + y + h // 2)
        return pop

    home = "/home/user"        # the folder shown: chosen throughout
    now = lit(open_on(PB))
    res.check("the row a menu is about is lit beside the chosen one, the pointer in the menu",
              sorted(now) == sorted([home, PB]), f"lit: {now}")
    close_menu()
    now = lit(fm.layout_now(dbg, win) or lay)
    res.check("Esc closes the menu and the row is not lit", now == [home], f"lit: {now}")
    pop = open_on(PB)
    fm.sure_click(dbg, qmp, pop.ox + 700, pop.oy + 520)       # the listing's bare ground
    l = fm.wait_layout(dbg, win, lambda l: l.ctx == 0) or lay
    now = lit(l)
    res.check("a click elsewhere closes it and the row is not lit", now == [home], f"lit: {now}")

    lay = fm.wait_layout(dbg, win, lambda l: l.ctx == 0) or lay
    heads = [r for r, p in sorted(lay.treerow.items()) if p == "-"]
    head = heads[0] if heads else None     # "This computer": the list has no heading
    got = None
    if head is not None:
        got, pop = rclick_row(lay, head)
        close_menu()
    res.check("a heading opens the pane's own menu", got is not None and got[0] == "pane"
              and got[2] == "Folder tree", f"got={got}")

    def conf():
        return [ln.strip() for ln in sh("cat /home/user/.config/places.conf").splitlines() if ln and not ln.startswith("#")]

    def pins_of(c):
        return [x for x in c if x.startswith((PA, PB))]

    def wait_conf(pred, timeout=8.0):
        end = time.time() + timeout
        while time.time() < end:
            c = conf()
            if pred(c):
                return c
            time.sleep(0.3)
        return conf()

    # 2. Move down, Rename pin, Unpin
    lay = fm.wait_layout(dbg, win, lambda l: l.ctx == 0) or lay
    got, pop = rclick_row(lay, row_of(lay, PA))
    pick(pop, got[2] if got else "", "Move down")
    c = wait_conf(lambda c: pins_of(c) == [PB, PA])
    lay = fm.wait_layout(dbg, win, lambda l: (row_of(l, PB) or 99) < (row_of(l, PA) or -1)) or fm.layout_now(dbg, win)
    res.check("Move down swaps the pins in the file and the tree", pins_of(c) == [PB, PA]
              and (row_of(lay, PB) or 99) < (row_of(lay, PA) or -1), f"conf={c} tree={lay.treerow}")

    got, pop = rclick_row(lay, row_of(lay, PA))
    if pick(pop, got[2] if got else "", "Rename..."):
        fm.wait_layout(dbg, win, lambda l: l.modal == 1, timeout=6.0)
        for ch in "Alpha":
            dbg.key(ch, settle=False)
        dbg.key(fm.K_ENTER)
    c = wait_conf(lambda c: f"{PA}\tAlpha" in c)
    res.check("Rename writes its name beside the path", f"{PA}\tAlpha" in c, f"conf={c}")

    lay = fm.wait_layout(dbg, win, lambda l: l.ctx == 0) or lay
    got, pop = rclick_row(lay, row_of(lay, PB))
    pick(pop, got[2] if got else "", "Unpin from Places")
    c = wait_conf(lambda c: not any(x.startswith(PB) for x in c))
    lay = fm.wait_layout(dbg, win, lambda l: row_of(l, PB) is None) or fm.layout_now(dbg, win)
    res.check("Unpin takes it out of the file and the tree",
              not any(x.startswith(PB) for x in c) and row_of(lay, PB) is None, f"conf={c}")

    # 3. A default unpinned, and Restore default places on a heading
    got, pop = rclick_row(lay, row_of(lay, "/home/user/Music"))
    pick(pop, got[2] if got else "", "Unpin from Places")
    c = wait_conf(lambda c: "udir:music" not in c)
    lay = fm.wait_layout(dbg, win, lambda l: row_of(l, "/home/user/Music") is None) or fm.layout_now(dbg, win)
    res.check("a default place unpins like any other (udir:music leaves the list)",
              "udir:music" not in c and row_of(lay, "/home/user/Music") is None, f"conf={c}")
    heads = [r for r, p in sorted(lay.treerow.items()) if p == "-"]
    got, pop = rclick_row(lay, heads[0]) if heads else (None, None)
    pick(pop, got[2] if got else "", "Restore default places")
    c = wait_conf(lambda c: "udir:music" in c)
    lay = fm.wait_layout(dbg, win, lambda l: row_of(l, "/home/user/Music") is not None) or fm.layout_now(dbg, win)
    res.check("Restore default places brings it back",
              got is not None and "Restore default places" in got[2]
              and "udir:music" in c and row_of(lay, "/home/user/Music") is not None, f"got={got} conf={c}")

    # 3b. Drag and drop: a row to another gap, and a folder from the pane
    def row_y(l, r):
        tx, ty, tw, th, trh, _ = l.treebox
        return l.ox + tx + tw // 3, l.oy + ty + r * trh + trh // 2

    lay = fm.wait_layout(dbg, win, lambda l: l.ctx == 0) or lay
    ra, rh = row_of(lay, PA), row_of(lay, "/home/user")
    if ra is not None and rh is not None:
        x0, y0 = row_y(lay, ra)
        x1, y1 = row_y(lay, rh)
        trh = lay.treebox[4]
        fm.band_drag(dbg, qmp, x0, y0, x1, y1 - trh // 3, steps=6)   # the upper half of Home: before it
    c = wait_conf(lambda c: c.index(next(x for x in c if x.startswith(PA))) < c.index("/home/user")
                  if any(x.startswith(PA) for x in c) and "/home/user" in c else False)
    order = [x.split("\t")[0] for x in c]
    res.check("a place dragged above Home lands there, in the file and the tree",
              PA in order and "/home/user" in order and order.index(PA) == order.index("/home/user") - 1,
              f"conf={c}")

    sh("mkdir /home/user/0pin")   # the first row in any sort order: digits before letters
    # The pane reloads by itself when /home/user changes (its generation).
    fm.wait_listing(dbg, "/home/user", lambda names: "0pin" in [n.rstrip("/") for n in names])
    time.sleep(1.0)
    lay = fm.wait_layout(dbg, win, lambda l: l.rowy and l.dir.get(0) == "/home/user") or fm.layout_now(dbg, win)
    target_row = row_of(lay, "trash:/")
    if target_row is not None and lay.rowy:
        px, py, pw, ph = lay.pane[0]
        vr = 0   # 0pin, the first row (no "..")
        # Its icon: past the name a drag is the selection rectangle.
        sx, sy = lay.ox + px + 14, lay.oy + lay.rowy[0] + lay.rowh * vr + lay.rowh // 2
        tx, ty = row_y(lay, target_row)
        trh = lay.treebox[4]
        fm.band_drag(dbg, qmp, sx, sy, tx, ty + trh // 2 - 2, steps=8)   # the lower edge of Recycle Bin
    c = wait_conf(lambda c: "/home/user/0pin" in c)
    order = [x.split("\t")[0] for x in c]
    res.check("a folder dragged from the pane to a gap is pinned there",
              "/home/user/0pin" in order and "trash:/" in order
              and order.index("/home/user/0pin") == order.index("trash:/") + 1, f"conf={c}")
    sh("rm -r /home/user/0pin")

    # 3c. A volume moves among volumes (dev: lines), and never into Places
    lay = fm.wait_layout(dbg, win, lambda l: l.ctx == 0) or lay
    rt, rs = row_of(lay, "/tmp"), row_of(lay, "/")
    if rt is not None and rs is not None:
        x0, y0 = row_y(lay, rt)
        x1, y1 = row_y(lay, rs)
        fm.band_drag(dbg, qmp, x0, y0, x1, y1 - lay.treebox[4] // 3, steps=6)
    c = wait_conf(lambda c: "dev:/tmp" in c and "dev:/" in c)
    lay = fm.wait_layout(dbg, win, lambda l: (row_of(l, "/tmp") or 99) < (row_of(l, "/") or -1)) \
        or fm.layout_now(dbg, win) or fm.last_layout() or lay
    res.check("a volume dragged above System moves there, in the file (dev: lines) and the tree",
              "dev:/tmp" in c and "dev:/" in c and c.index("dev:/tmp") < c.index("dev:/")
              and (row_of(lay, "/tmp") or 99) < (row_of(lay, "/") or -1), f"conf={c} tree={lay.treerow}")
    before = conf()
    rt, rh2 = row_of(lay, "/tmp"), row_of(lay, "/home/user")
    if rt is not None and rh2 is not None:
        x0, y0 = row_y(lay, rt)
        x1, y1 = row_y(lay, rh2)
        fm.band_drag(dbg, qmp, x0, y0, x1, y1 - lay.treebox[4] // 3, steps=6)
    time.sleep(1.5)
    after = conf()
    res.check("...but dragged up into Places it lands nowhere (the list unchanged)",
              [x for x in after if not x.startswith("dev:")] == [x for x in before if not x.startswith("dev:")]
              and "/tmp" not in after, f"before={before} after={after}")

    # 4. Properties of a volume: the volume page, and what fills it.
    # A copy of /tests in /tmp, another volume: a count that went into it
    # would list tmp among the largest folders.
    sh(f"cp -r /tests {BIG}")
    target = "/home/user" if positive_control else "/"
    title = "home Properties" if positive_control else "System Properties"
    dbg.logs("properties:")
    lay = fm.wait_layout(dbg, win, lambda l: l.ctx == 0) or lay      # the rows moved: a pin was added above
    got, pop = rclick_row(lay, row_of(lay, target))
    pick(pop, got[2] if got else "", "Properties")
    pw = dbg.wait_window(title, timeout=15) and dbg.window_settled(title)   # the WM may still fit it
    # The log is another wire than the window list: wait for the count's last line.
    seen = []
    poll(lambda: seen.extend(dbg.logs("properties:")) or "properties: space - " in "\n".join(seen),
         30 if pw else 0, step=0.1)
    dbg.settle(0.3)
    seen.extend(dbg.logs("properties:"))
    logs = "\n".join(seen)
    space = {n: int(v) for n, v in re.findall(r"properties: space (.+) (\d+)$", logs, re.M)}
    bar = re.findall(r"properties: bar (\d+) (\d+) (\d+) (\d+)$", logs, re.M)
    rows = {n: tuple(map(int, r.split())) for n, r in re.findall(r"properties: share (.+) (\d+ \d+ \d+ \d+)$", logs, re.M)}
    def du(path):
        m = re.search(r"(\d+)", sh(f"du -sb {path}"))
        return int(m.group(1)) if m else -1
    shot = os.path.join(tempfile.mkdtemp(prefix="fmplaces."), "props.png")
    first = last = None
    if pw and bar:
        dbg.warp_cursor(qmp, 5, 5, settle=False)
        qmp.screenshot(shot)
        x, y, w, h = (int(v) for v in bar[-1])   # content-relative
        im = Image.open(shot).convert("RGB")
        cy = pw["content"]["y"] + y + h // 2
        # The largest folder's blue, anywhere in the first few pixels: a small one is a 2 px sliver, then a gap.
        first = max((im.getpixel((pw["content"]["x"] + x + i, cy)) for i in range(8)), key=lambda p: p[2] - p[0])
        last = im.getpixel((pw["content"]["x"] + x + w - w // 8, cy))
    res.check("Properties on System is the volume page, its bar drawn: a folder's colour, then the pale free part",
              pw is not None and "properties: volume / local" in logs
              and "properties: row Filesystem=" in logs and first and first[2] > first[0] + 40
              and min(last) > 215, f"window={pw is not None} bar={bar[-1:]} first={first} last={last} "
              f"shot={shot} logs={logs[-200:]!r}")
    usr, big, least = du("/usr"), du(BIG), min([v for n, v in space.items() if n != "-"] or [0])
    res.check("...what fills it: /usr as du has it, and not what is in /tmp, another volume, though it is larger than one listed",
              space.get("usr") == usr and "tmp" not in space and big > least > 0, f"{space} du /usr {usr} {BIG} {big}")
    if pw and "usr" in rows:
        x, y, w, h = rows["usr"]
        dbg.send("gui click %d %d" % (pw["content"]["x"] + x + w // 2, pw["content"]["y"] + y + h // 2))
    res.check("...and a click on a folder opens its own Properties", "usr" in rows
              and dbg.wait_window("usr Properties", 8) is not None, f"rows={rows}")
    sh(f"rm -r {BIG}")
    for t in ("usr Properties", title):
        if any(w["title"] == t for w in dbg.windows()):
            dbg.close_window(t)

    # 5. the details pane at a volume's root
    dbg.logs("files:")
    lay = fm.wait_layout(dbg, win, lambda l: l.ctx == 0) or lay
    r = row_of(lay, "/")
    if r is not None:
        tx, ty, tw, th, trh, _ = lay.treebox
        fm.sure_click(dbg, qmp, lay.ox + tx + tw // 3, lay.oy + ty + r * trh + trh // 2)
    seen = ""
    end = time.time() + 10
    while time.time() < end and "files: details volume / " not in seen:
        seen += "\n".join(dbg.logs("files: details"))
        time.sleep(0.3)
    res.check("the details pane shows the volume card at /, Open in Disks its button",
              "files: details volume / button Open in Disks" in seen, f"logs={seen[-200:]!r}")

    for p in (PA, PB):
        sh(f"rm -r {p}")
    sh("rm /home/user/.config/places.conf")
    dbg.close_window(fm.TITLE)

    # 6. A drive arriving under an open menu moves the rows: the mark goes with
    # its row. A short list, or the last row is below the window.
    dbg.write_lines("/home/user/.config/places.conf", ["#places 2", fm.PLACES_DEFAULTS[0]])
    win = dbg.spawn(f"{fm.SPAWN_PATH} /home/user", fm.TITLE)
    lay = fm.wait_layout(dbg, win, lambda l: l.treebox and row_of(l, "net:add") is not None and len(l.treerow) < 12)
    if not res.check("a short list shows its last row", lay is not None, "no net:add row"):
        return
    sh("mkdir /tmp/late")
    pop = open_on("net:add")
    was = row_of(pop, "net:add")
    said = sh("mount -t ramfs -o size=1M none /tmp/late")
    l = fm.wait_layout(dbg, win, lambda l: row_of(l, "net:add") not in (None, was), timeout=8.0)
    now = lit(l) if l else []
    res.check("a row a new drive moves under its open menu keeps the mark", sorted(now) == sorted([home, "net:add"]),
              f"rows moved: {l is not None}, lit: {now}, mount: {said!r}")
    close_menu()
    sh("umount /tmp/late")
    sh("rm /home/user/.config/places.conf")
    dbg.close_window(fm.TITLE)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--logs", default=None)
    ap.add_argument("--positive-control", action="store_true",
                    help="aim Properties at a folder: the volume checks must fail")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "fm_places_menu_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    try:
        run(dbg, qmp, res, args.positive_control)
    finally:
        dbg.close()
    print(f"\nfm_places_menu_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print(f"  FAILED: {f}")
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
