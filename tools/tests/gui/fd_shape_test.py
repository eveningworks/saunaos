#!/usr/bin/env python3
"""The file chooser in the File Manager's shape (uui_filedialog.c, "F1"):
asserted from the chooser's own report, from the disk and, where only
pixels say it, by pixel. Driven through Notepad's Open and Save As.

1. **The bar spans the top, the places column under it**: the places column
   starts at the window's left edge, under the path's row, and runs to the
   foot; its ground is the chrome grey, not the bar's.
2. **No ".." row**: the listing of a folder with no dot-files has exactly as
   many rows as `ls` names, and Backspace still goes up.
3. **Dot-files are hidden**, and Ctrl+H shows them: in ~ the rows are `ls`'s
   (no .config, no .Trash); after Ctrl+H there are more.
4. **The Home chip**: in ~ the breadcrumb is ONE chip, in ~/Documents two
   (Home, Documents) -- not System > home > user.
5. **Search filters the listing**: Ctrl+F, "beta" -- the rows are the one
   match; Esc closes the search, not the dialog, and the rows come back.
6. **The grid | list switch**: its grid half puts the listing in icons.
7. **Enter in the places column or the search field is theirs**: it lists
   the row (or selects the match) and the dialog stays.
8. **New folder on the bar, in Save**: a click makes "New folder" on disk.
9. **Enter commits**: a name typed in Save As and Enter writes the file.
10. **Esc cancels**: the chooser goes, the owner stays.

What a broken version would still pass: 9 and 10 passed before the redesign
too (they guard the default button and the key handling it moved to); each
was seen red with its handler removed; 7 with Enter left to the default
button. 1-6 and 8 were seen red on d615ca70a, the
chooser before the redesign.
"""

RUNNER = {
    "name": "fdshape",
    "covers": "the file chooser in the File Manager's shape: the one bar, the places column under it, "
              "no '..' row, hidden dot-files and Ctrl+H, the Home chip, search, the view switch, "
              "New folder in Save, Enter commits, Esc cancels",
}

import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import port_guard  # noqa: E402
from qmp_test import QMPSession  # noqa: E402
from gui_debug import DebugConsole, enter_gui  # noqa: E402
from harness import poll, Results  # noqa: E402
import filedialog_test as fdt  # noqa: E402

HOME = "/home/user"
DIR = f"{HOME}/fdshape"
ESC, ENTER, BKSP = "0x1b", "0x0a", "0x08"
CTRL_F, CTRL_H = "0x06", "0x08"


def fd_int(dbg, key):
    for line in reversed(dbg.logs(f"filedialog: layout {key} ", clear=False)):
        try:
            return int(line.split(f"layout {key} ", 1)[1].split()[0])
        except (ValueError, IndexError):
            return None
    return None


def rows(dbg):
    return fd_int(dbg, "view.rows")


def seg_count(dbg):
    """How many breadcrumb chips the last report drew (the pathbar's `chips`)."""
    return fd_int(dbg, "path.chips")


def ls_names(dbg, d, dots=False):
    """`ls`'s names (it lists dot-files too): the plain ones, or with `dots` the dot-files."""
    out = set()
    for ln in (dbg.send(f"sh ls {d}") or "").splitlines():
        ln = ln.strip().rstrip("/")
        if ln and not ln.startswith("ls") and ln not in (".", "..") and ln.startswith(".") == dots:
            out.add(ln)
    return out


def goto(dbg, dlg, path):
    """Type a path into the breadcrumb (a click on its blank end edits it)."""
    p = fdt.fd_geom(dbg, "path")
    if not p:
        return False
    fdt.click_in(dbg, dlg, p[0] + p[2] - 8, p[1] + p[3] // 2)
    fdt.type_text(dbg, path)
    dbg.key(ENTER)
    dbg.settle()
    return poll(lambda: fdt.fd_dir(dbg) == path, 5)


def open_notepad(dbg, save=False):
    fdt.close_all(dbg)
    owner, dlg = fdt.open_chooser(dbg, fdt.NOTEPAD, "Untitled - Notepad") if not save else (None, None)
    if save:
        dbg.spawn(fdt.NOTEPAD, title="Untitled - Notepad")
        dbg.settle()
        dbg.key(fdt.CTRL_S, mods="ctrl")
        dlg = fdt.wait_dialog(dbg, True)
        dbg.settle()
    return dlg


def check_shape(dbg, res, qmp, dlg, shots):
    places, path, name = fdt.fd_geom(dbg, "places"), fdt.fd_geom(dbg, "path"), fdt.fd_geom(dbg, "name")
    ok = places and path and name
    res.check("the places column starts at the window's left edge, under the bar",
              bool(ok) and places[0] == 0 and places[1] >= path[1] + path[3],
              f"places={places} path={path}")
    res.check("...and runs down to the foot, beside the listing",
              bool(ok) and places[1] + places[3] <= name[1] and places[1] + places[3] >= name[1] - 3 * name[3],
              f"places={places} name={name}")
    if not ok:
        return
    png = os.path.join(shots, "fdshape.png")
    qmp.screenshot(png)
    from PIL import Image
    im = Image.open(png).convert("RGB")
    cx, cy = dlg["content"]["x"], dlg["content"]["y"]
    bar = im.getpixel((cx + path[0] + path[2] + 2, cy + path[1] - 2))
    col = im.getpixel((cx + places[0] + 3, cy + places[1] + places[3] - 3))
    res.check("...on the chrome grey, the bar on the plain ground", bar != col,
              f"bar {bar} column {col}")


def make_fixture(dbg):
    dbg.send(f"sh rm -r {DIR}")
    dbg.as_user(f"mkdir {DIR}")
    for n in ("alpha.txt", "beta.txt", "gamma.txt"):
        dbg.write_lines(f"{DIR}/{n}", [n])
    dbg.as_user(f"mkdir {DIR}/sub")
    dbg.write_lines(f"{HOME}/Documents/doc.txt", ["doc"])


def check_places_enter(dbg, res, dlg):
    """Enter in the places column is the column's: it lists the row and hands
    the listing the keyboard -- not the dialog's answer, which would open the
    file the new folder's listing happened to select first."""
    target = None
    for line in reversed(dbg.logs("filedialog: layout places.row ", clear=False)):
        parts = line.split("places.row", 1)[1].split()
        if len(parts) >= 6 and parts[5] == f"{HOME}/Documents":
            target = tuple(int(v) for v in parts[1:5])
            break
    if not target:
        res.check("Enter in the places column lists the row and keeps the dialog", False, "no Documents row")
        return
    fdt.click_in(dbg, dlg, target[0] + 20, target[1] + target[3] // 2)
    dbg.key(ENTER)
    dbg.settle()
    res.check("Enter in the places column lists the row and keeps the dialog",
              fdt.dialog(dbg) is not None and fdt.fd_dir(dbg) == f"{HOME}/Documents",
              f"dialog={fdt.dialog(dbg) is not None} dir={fdt.fd_dir(dbg)!r}")


def check_listing(dbg, res, dlg):
    # 2. In ~: the Home chip, and the dot-files hidden.
    res.check("the chooser opens in the home folder", fdt.fd_dir(dbg) == HOME, f"dir {fdt.fd_dir(dbg)!r}")
    res.check("in ~ the breadcrumb is one Home chip", seg_count(dbg) == 1, f"chips {seg_count(dbg)}")
    want = len(ls_names(dbg, HOME))
    dots = len(ls_names(dbg, HOME, True))
    res.check("~ lists no dot-files and no '..' row", rows(dbg) == want,
              f"rows {rows(dbg)}, ls names {want} (+{dots} dot-files)")
    dbg.key(CTRL_H, mods="ctrl")
    dbg.settle()
    res.check("...and Ctrl+H shows the dot-files", dots > 0 and rows(dbg) == want + dots,
              f"rows {rows(dbg)}, want {want + dots}")
    dbg.key(CTRL_H, mods="ctrl")
    dbg.settle()
    if goto(dbg, dlg, f"{HOME}/Documents"):
        res.check("in ~/Documents the breadcrumb is Home, Documents", seg_count(dbg) == 2,
                  f"chips {seg_count(dbg)}")
    else:
        res.check("in ~/Documents the breadcrumb is Home, Documents", False, f"dir {fdt.fd_dir(dbg)!r}")
    # 3. No ".." row in a folder of plain names; Backspace goes up.
    goto(dbg, dlg, f"{DIR}/sub")
    dbg.key(BKSP)
    dbg.settle()
    res.check("Backspace goes up", fdt.fd_dir(dbg) == DIR, f"dir {fdt.fd_dir(dbg)!r}")
    # The type is "All files", so the three files and sub are listed.
    type_box = fdt.fd_geom(dbg, "type")
    if type_box:
        fdt.click_in(dbg, dlg, type_box[0] + 10, type_box[1] + type_box[3] // 2)
        dbg.key("0xf782")   # Down: "All files"
        dbg.key(ENTER)
        dbg.settle()
    res.check("a folder lists no '..' row", rows(dbg) == 4, f"rows {rows(dbg)} for alpha, beta, gamma, sub")
    # 5. Search.
    dbg.key(CTRL_F, mods="ctrl")
    fdt.type_text(dbg, "beta")
    res.check("Ctrl+F and a word filter the listing", rows(dbg) == 1, f"rows {rows(dbg)}")
    dbg.key(ENTER)
    dbg.settle()
    sel = fdt.fd_quoted(dbg, "view.selected")[0]
    res.check("...Enter there hands the listing the match, the dialog stays",
              fdt.dialog(dbg) is not None and sel == "beta.txt", f"selected {sel!r}")
    dbg.key(CTRL_F, mods="ctrl")   # back into the field: the next Esc is the search's
    dbg.key(ESC)
    dbg.settle()
    res.check("...and Esc ends the search, not the dialog",
              fdt.dialog(dbg) is not None and rows(dbg) == 4, f"rows {rows(dbg)}")
    # 6. The switch's grid half.
    grid = fdt.fd_geom(dbg, "tool.grid")
    if grid:
        fdt.click_in(dbg, dlg, grid[0] + grid[2] // 2, grid[1] + grid[3] // 2)
    mode = [ln.split("view.mode ", 1)[1].strip() for ln in dbg.logs("filedialog: layout view.mode ", clear=False)]
    res.check("the switch's grid half shows icons", bool(grid) and mode and mode[-1] == "icons",
              f"grid={grid} mode={mode[-1:] if mode else None}")
    lst = fdt.fd_geom(dbg, "tool.list")
    if lst:
        fdt.click_in(dbg, dlg, lst[0] + lst[2] // 2, lst[1] + lst[3] // 2)


def check_save(dbg, res):
    dlg = open_notepad(dbg, save=True)
    if not dlg or not goto(dbg, dlg, DIR):
        res.check("Save As lists the test folder", False, f"dlg={dlg is not None} dir={fdt.fd_dir(dbg)!r}")
        return
    mk = fdt.fd_geom(dbg, "tool.mkdir")
    if mk:
        fdt.click_in(dbg, dlg, mk[0] + mk[2] // 2, mk[1] + mk[3] // 2)
        dbg.key(ESC)   # keeps the name it was given
        dbg.settle()
    res.check("Save's bar has New folder, and it makes one",
              bool(mk) and "New folder" in ls_names(dbg, DIR), f"mkdir={mk} {sorted(ls_names(dbg, DIR))}")
    name = fdt.fd_geom(dbg, "name")
    if name:
        fdt.click_in(dbg, dlg, name[0] + 10, name[1] + name[3] // 2)
    fdt.type_text(dbg, "saved.txt")
    dbg.key(ENTER)
    gone = fdt.wait_dialog(dbg, False) is None
    res.check("Enter in the name field saves", gone and poll(lambda: "saved.txt" in ls_names(dbg, DIR), 5),
              f"dialog gone {gone}, {sorted(ls_names(dbg, DIR))}")


def check_cancel(dbg, res):
    dlg = open_notepad(dbg)
    dbg.key(ESC)
    gone = fdt.wait_dialog(dbg, False) is None
    owner = [w for w in fdt.windows(dbg) if w.get("title") == "Untitled - Notepad"]
    res.check("Esc cancels: the chooser goes, the owner stays", dlg is not None and gone and bool(owner),
              f"dlg={dlg is not None} gone={gone} owner={bool(owner)}")


def run(dbg, res, qmp, shots):
    dbg.send("sh config set desktop.layout_log on")
    make_fixture(dbg)   # before the chooser lists ~
    dlg = open_notepad(dbg)
    if not dlg:
        res.check("Notepad's Ctrl+O opens the chooser", False, "no dialog")
        return
    print("the shape")
    check_shape(dbg, res, qmp, dlg, shots)
    print("the listing")
    check_listing(dbg, res, dlg)
    print("Enter in the places column")
    check_places_enter(dbg, res, dlg)
    fdt.close_all(dbg)
    print("save")
    check_save(dbg, res)
    fdt.close_all(dbg)
    print("cancel")
    check_cancel(dbg, res)
    fdt.close_all(dbg)
    dbg.send(f"sh rm -r {DIR}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--shots", default=None, help="where the screenshot goes (default: a temp dir)")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "fd_shape_test")
    import tempfile
    shots = args.shots or tempfile.mkdtemp(prefix="fdshape-")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    res = Results()
    with DebugConsole(args.sock) as dbg:
        dbg.settle()
        run(dbg, res, qmp, shots)
    n_ok, n_bad = len(res.passes), len(res.fails)
    print(f"\nfd_shape_test: {n_ok} passed, {n_bad} failed")
    return 1 if n_bad else 0


if __name__ == "__main__":
    sys.exit(main())
