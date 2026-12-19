"""tools/tests/gui/jumplist_test.py -- a taskbar button's jump list.

WHAT THIS IS
------------
Since 2026-12-16 a right-click on a taskbar button opens its app's JUMP
LIST (userland/apps/system/toywm/taskbar_jumplist.c), KDE Plasma's task
manager shape: the entry's Tasks (desktop actions with no %f), a "Recent
Files" caption and the newest five files the app opened
(base/urecent.h, held by wm_recent.c), Pin, the window's controls under
More, and Close. This seeds the recent list and drives it:

  1. Notepad's button: its rows in order -- New window, the caption (a
     HEADER row), its five newest files newest first -- not a sixth, not
     Paint's, not one that no longer exists -- then Pin, More, Close.
  2. More holds the window menu's controls.
  3. A click on the caption runs nothing and leaves the list up.
  4. A file row opens that file in a new Notepad window.
  5. A file row's right-click: Open / Open file location / Remove from
     this list; Remove takes it off the reopened list AND the file.
  6. The New window task opens another Notepad window.
  7. A pin with no window: the File Manager's Tasks, the app and Unpin --
     and its Recycle Bin task opens the File Manager there.
  8. The control: the title bar's right-click is still the flat window
     menu, with no jump list rows.
  9. A listed file deleted since leaves the list once the pointer has
     reached a button (wm_recent_refresh()).
 11. A file row has a button at its right end, drawn while the row is
     hovered (ink in the button's box, none in the resting row's).
 12. Its button pins the file: the list stays up with it under "Pinned",
     above "Recent Files" and not repeated there; its line in the recent
     file is `<when>p<pinned>` (base/urecent.h).
 13. A pinned file's right-click: Open / Open file location / Unpin.
 14. Delete on a highlighted recent file removes it; the list stays up.
 15. A pinned row's button unpins it, back under Recent.
 16. "Pin to this list" from the right-click pins; Delete then unpins.
 10. A collapsed button (`desktop.taskbar.combine` always): its
     right-click is the same Tasks and files, Pin, then "Close all N
     windows", no window rows, and that row closes them; the control,
     its left click, is still the list of its windows.
  0. Before all of it, the desktop goes idle: a read of the list must not
     set off the next (wm_recent.c, THE FILE AS LAST READ).

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/jumplist_test.py --instance 0

POSITIVE CONTROLS, run when this was written:
  * wm_recent_of() answering 0 -> checks 1, 4 and 5 go red (the
    caption and the file rows are missing), the Tasks and More stay green.
  * wm_recent.c reading without its stat first -> check 0 goes red
    (`gui sync` waits out its 3 s) and the run takes 91 s against 11.
  * no wm_recent_refresh() on reaching a button -> check 9 goes red.
  * a group's right-click routed back to open_group_menu() -> check 10
    and "...lists none of its windows" go red, the rest stay green.
  * context_menu_secondary() returning 0 -> check 5 goes red (and 6, as
    the row's right-click then lands on what is under the menu), the
    rest stay green.

  * (2026-12-19, pins) the row button never drawn (draw_row_btn()
    returning at once) -> check 11's ink goes red; a pin that does not
    reopen the list (pin_file_here() without reopen()) -> 12 goes red;
    Delete ignored by context_menu_key() -> 14 and the last check red.

CAVEAT
------
Injected input enters below the PS/2 driver (tools/lib/gui_debug.py), so a
clean run says nothing about the real mouse path.
"""

RUNNER = {
    "name": "jumplist",
    "covers": "a taskbar button's jump list: Tasks, Recent Files, Remove, pinned files, More, a pin's",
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
from gui_debug import DebugConsole, enter_gui  # noqa: E402
from qmp_test import QMPSession                # noqa: E402
from harness import Results, poll              # noqa: E402
import port_guard                              # noqa: E402

DOCS = "/home/user/Documents/jl"
RECENT = "/home/user/.local/state/recent"
FILES = [f"note{i}.txt" for i in range(1, 8)]   # note7 is the newest


def labels(m):
    return [r["label"] for r in m.get("rows", [])]


def row(m, label):
    for r in m.get("rows", []):
        if r["label"] == label:
            return r
    return None


def notepad_windows(dbg):
    return [w for w in dbg.windows() if w["title"].startswith(DOCS) or "Notepad" in w["title"]
            or w["title"].startswith("Untitled")]


def button_for(dbg, want):
    for b in dbg.taskbar().get("buttons", []):
        if want(b):
            return b
    return None


def pin_for(dbg, app_id):
    for p in dbg.taskbar().get("pins", []):
        if p.get("app_id") == app_id and not p.get("running"):
            return p
    return None


def have(res, name, r, m):
    """A row the next check acts on: missing is that check's FAIL, never a skip."""
    if r is None:
        res.check(name, False, f"no such row in {labels(m)}")
    return r is not None


def open_menu(dbg, x, y):
    dbg.key("0x1b")
    dbg.rclick(x, y)
    return dbg.ctxmenu()


def seed(dbg):
    dbg.send(f"sh mkdir -p {DOCS}")
    for f in FILES:
        dbg.write_lines(f"{DOCS}/{f}", [f])
    lines = [f"{1765000000 + i} Notepad\t{DOCS}/{f}" for i, f in enumerate(FILES)]
    # A newer file of another app's, and a newer one that is gone.
    lines.append(f"1765000100 Paint\t{DOCS}/note1.txt")
    lines.append(f"1765000101 Notepad\t{DOCS}/gone.txt")
    return dbg.write_lines(RECENT, lines)


def run(dbg, res, qmp):
    res.check("the recent list was seeded", seed(dbg), RECENT)
    dbg.spawn(f"/bin/wm/apps/notepad {DOCS}/note1.txt", title=None)
    b = poll(lambda: button_for(dbg, lambda b: "note1" in b.get("title", "")), timeout=15)
    res.check("Notepad has a taskbar button", b is not None, dbg.taskbar().get("buttons"))
    if not b:
        return
    # A read of the list takes its lock file in the folder the WM watches;
    # a cache that read on every event never went idle again.
    t0 = time.time()
    idle = dbg.sync()
    took = time.time() - t0
    res.check("0. the desktop goes idle once the list has changed", idle and took < 2.0,
              f"sync {idle} in {took:.1f} s")
    # note1 is the newest now: Notepad records what it opens.
    want_files = ["note1.txt", "note7.txt", "note6.txt", "note5.txt", "note4.txt"]
    want = ["New window", "Recent Files"] + want_files + ["-", "Pin to taskbar", "More", "-", "Close"]
    m = poll(lambda: (lambda m: m if labels(m) == want else None)(open_menu(dbg, b["cx"], b["cy"])),
             timeout=10)
    m = m or dbg.ctxmenu()
    res.check("1. the jump list's rows, newest five first", labels(m) == want, labels(m))
    cap = row(m, "Recent Files")
    res.check("...and the caption is a header row", bool(cap and cap.get("header")), cap)
    res.check("...and a file row is not", row(m, "note7.txt") and not row(m, "note7.txt").get("header"),
              row(m, "note7.txt"))

    more = row(m, "More")
    if have(res, "2. More holds the window's controls", more, m):
        dbg.click(more["cx"], more["cy"])
        sub = dbg.ctxmenu().get("sub", {})
        got = [r["label"] for r in sub.get("rows", [])]
        res.check("2. More holds the window's controls",
                  got[:1] == ["Minimize"] and "Always on Top" in got and "Forget Saved Position" in got, got)

    m = open_menu(dbg, b["cx"], b["cy"])
    cap = row(m, "Recent Files")
    before = len(dbg.windows())
    if have(res, "3. a click on the caption leaves the list up and runs nothing", cap, m):
        dbg.click(cap["cx"], cap["cy"])
        res.check("3. a click on the caption leaves the list up and runs nothing",
                  dbg.ctxmenu().get("open") and len(dbg.windows()) == before, dbg.ctxmenu().get("open"))

    m = open_menu(dbg, b["cx"], b["cy"])
    r = row(m, "note6.txt")
    if have(res, "4. a file row opens it in Notepad", r, m):
        dbg.click(r["cx"], r["cy"])
        w = poll(lambda: [w for w in dbg.windows() if "note6.txt" in w["title"]], timeout=15)
        res.check("4. a file row opens it in Notepad", bool(w), [w["title"] for w in dbg.windows()])

    m = open_menu(dbg, b["cx"], b["cy"])
    r = row(m, "note5.txt")
    if have(res, "5. a file's right-click: its own menu", r, m):
        dbg.rclick(r["cx"], r["cy"])
        fm = dbg.ctxmenu()
        res.check("5. a file's right-click: its own menu",
                  labels(fm) == ["Open", "Open file location", "-", "Pin to this list", "Remove from this list"],
                  labels(fm))
        rm = row(fm, "Remove from this list")
        if have(res, "...Remove takes it off the list, and the next moves up", rm, fm):
            dbg.click(rm["cx"], rm["cy"])
            m2 = poll(lambda: (lambda m: m if row(m, "Recent Files") and not row(m, "note5.txt") else None)(
                open_menu(dbg, b["cx"], b["cy"])), timeout=10) or dbg.ctxmenu()
            res.check("...Remove takes it off the list, and the next moves up",
                      row(m2, "note5.txt") is None and row(m2, "note3.txt") is not None, labels(m2))
            txt = poll(lambda: (lambda t: t if "note5.txt" not in t else None)(
                dbg.send(f"sh cat {RECENT}") or "note5.txt"), timeout=10)
            res.check("...and off the recent file", txt is not None and "note4.txt" in txt, txt)

    m = open_menu(dbg, b["cx"], b["cy"])
    r = row(m, "New window")
    if have(res, "6. the New window task opens another window", r, m):
        n0 = len(dbg.windows())
        dbg.click(r["cx"], r["cy"])
        res.check("6. the New window task opens another window",
                  poll(lambda: len(dbg.windows()) > n0, timeout=15), [w["title"] for w in dbg.windows()])

    p = pin_for(dbg, "files")
    res.check("the File Manager is pinned with no window", p is not None, dbg.taskbar().get("pins"))
    if p:
        m = open_menu(dbg, p["cx"], p["cy"])
        res.check("7. a pin's jump list: its Tasks, the app, Unpin",
                  labels(m) == ["Recent", "Recycle Bin", "-", "File Manager", "Unpin from taskbar"], labels(m))
        r = row(m, "Recycle Bin")
        if have(res, "...and its Recycle Bin task opens the File Manager there", r, m):
            dbg.click(r["cx"], r["cy"])
            w = poll(lambda: [w for w in dbg.windows() if w.get("app_id") == "files" and
                              [t["label"] for t in w.get("tabs", [])] == ["Recycle Bin"]], timeout=15)
            res.check("...and its Recycle Bin task opens the File Manager there", bool(w),
                      [(w["title"], w.get("tabs")) for w in dbg.windows()])

    # A listed file deleted since: the pointer reaching a button re-reads
    # the list, which drops it (the list file itself did not change).
    dbg.send(f"sh rm {DOCS}/note7.txt")
    b = button_for(dbg, lambda b: "note1" in b.get("title", ""))
    if have(res, "9. a deleted file leaves the list", b, {}):
        def without7():
            dbg.key("0x1b")
            dbg.move(640, 300)
            m = open_menu(dbg, b["cx"], b["cy"])
            return m if row(m, "Recent Files") and not row(m, "note7.txt") else None
        m = poll(without7, timeout=10) or dbg.ctxmenu()
        res.check("9. a deleted file leaves the list", row(m, "note7.txt") is None and
                  row(m, "Recent Files") is not None, labels(m))

    if b:
        run_pins(dbg, res, qmp, b)
    dbg.key("0x1b")
    t = [w for w in dbg.windows() if "note1.txt" in w["title"]]
    if t:
        w = t[0]
        m = open_menu(dbg, w["x"] + w["w"] // 2, w["y"] + 8)
        got = labels(m)
        res.check("8. the control: the title bar's menu is the flat window menu",
                  got[:1] == ["Minimize"] and "Close" in got and "Recent Files" not in got and "More" not in got,
                  got)
    dbg.key("0x1b")
    run_group(dbg, res)


KEY_DELETE, KEY_ARROW_DOWN, KEY_HOME = "0xf788", "0xf781", "0xf786"   # keyboard.h


def section(m, caption):
    """The file rows under `caption` ("Pinned", "Recent Files"), in order."""
    got = labels(m)
    if caption not in got:
        return []
    out = []
    for r in m["rows"][got.index(caption) + 1:]:
        if r.get("header") or r["label"] == "-":
            break
        out.append(r["label"])
    return out


def recent_text(dbg):
    return dbg.send(f"sh cat {RECENT}") or ""


def pinned_line(text, name):
    """The recent file's line for Notepad's `name`, and whether it is pinned."""
    for ln in text.splitlines():
        if ln.endswith("/" + name) and "Notepad\t" in ln:
            return ln, bool(re.match(r"^\d+p\d+ ", ln))
    return None, False


def press_on(dbg, m, label):
    """Highlights row `label` from the keyboard: Home, then Down, which
    steps over captions and rules. The pointer must be off the menu (a
    hovered row is the highlight too)."""
    order = [r["label"] for r in m["rows"] if not r.get("header") and r["label"] != "-"]
    dbg.key(KEY_HOME)
    for _ in range(order.index(label)):
        dbg.key(KEY_ARROW_DOWN)


def ink(png, box):
    """Dark pixels in `box` -- a drawn glyph's, against the menu's light ground."""
    im = Image.open(png).convert("L")
    x, y, w, h = box
    return sum(1 for yy in range(y, y + h) for xx in range(x, x + w) if im.getpixel((xx, yy)) < 110)


def run_pins(dbg, res, qmp, b):
    """11-16. Pinning a file to the list: the row's button, the file's
    right-click, Delete -- and what the recent file says after each."""
    m = open_menu(dbg, b["cx"], b["cy"])
    recent = section(m, "Recent Files")
    if not have(res, "11. the hovered file row draws its pin button", recent and row(m, recent[1]), m):
        return
    first, target = row(m, recent[0]), row(m, recent[1])
    bt = target.get("button")
    res.check("11. a file row has a button at its right end",
              bool(bt) and bt["x"] > target["x"] + target["w"] // 2, target)
    if not bt:
        return
    with tempfile.TemporaryDirectory() as tmp:
        rest, hot = dbg.hover_frames(qmp, tmp, (first["x"] + 40, first["cy"]), (target["x"] + 40, target["cy"]))
        box = (bt["x"], bt["y"], bt["w"], bt["h"])
        above = (first["button"]["x"], first["button"]["y"], first["button"]["w"], first["button"]["h"])
        res.check("11. the hovered file row draws its pin button, the resting one none",
                  ink(hot, box) > 20 and ink(rest, box) == 0 and ink(hot, above) == 0 and ink(rest, above) > 20,
                  f"target {ink(rest, box)} -> {ink(hot, box)}, the row above {ink(rest, above)} -> {ink(hot, above)}")
    name = target["label"]
    dbg.click(bt["cx"], bt["cy"])
    m = dbg.ctxmenu()
    res.check("12. its button pins it: the list stays up with the file under Pinned, not Recent",
              m.get("open") and section(m, "Pinned") == [name] and name not in section(m, "Recent Files")
              and labels(m).index("Pinned") < labels(m).index("Recent Files"), labels(m))
    res.check("...and Recent still shows the others", set(recent) - {name} <= set(section(m, "Recent Files")),
              section(m, "Recent Files"))
    ln = poll(lambda: (lambda t: pinned_line(t, name)[0] if pinned_line(t, name)[1] else None)(recent_text(dbg)),
              timeout=10)
    res.check("...and its line in the recent file is pinned (`<when>p<pinned>`)", ln is not None,
              recent_text(dbg))

    r = row(m, name)
    if have(res, "13. a pinned file's right-click: Open, location, Unpin", r, m):
        dbg.rclick(r["cx"], r["cy"])
        fm = dbg.ctxmenu()
        res.check("13. a pinned file's right-click: Open, location, Unpin",
                  labels(fm) == ["Open", "Open file location", "-", "Unpin from this list"], labels(fm))

    # Delete on a highlighted recent row: off the list, which stays up.
    dbg.warp_cursor(qmp, 1000, 150)   # off the menu: only the keyboard highlights
    m = open_menu(dbg, b["cx"], b["cy"])
    gone = section(m, "Recent Files")[-1]
    press_on(dbg, m, gone)
    dbg.key(KEY_DELETE)
    m = dbg.ctxmenu()
    res.check("14. Delete on a highlighted recent file takes it off; the list stays up",
              m.get("open") and gone not in labels(m) and section(m, "Pinned") == [name], labels(m))
    txt = poll(lambda: (lambda t: t if not pinned_line(t, gone)[0] else None)(recent_text(dbg)), timeout=10)
    res.check("...and off the recent file", txt is not None, recent_text(dbg))

    # The pinned row's button unpins it: back under Recent (it has history).
    r = row(m, name)
    if have(res, "15. a pinned row's button unpins it, back under Recent", r and r.get("button"), m):
        dbg.click(r["button"]["cx"], r["button"]["cy"])
        m = dbg.ctxmenu()
        res.check("15. a pinned row's button unpins it, back under Recent",
                  m.get("open") and "Pinned" not in labels(m) and name in section(m, "Recent Files"), labels(m))
        ln = poll(lambda: (lambda t: t if pinned_line(t, name)[0] and not pinned_line(t, name)[1] else None)(
            recent_text(dbg)), timeout=10)
        res.check("...and its line is plain history again", ln is not None, recent_text(dbg))

    # Pin from the file's right-click, then Delete on the pinned row unpins.
    m = open_menu(dbg, b["cx"], b["cy"])
    other = section(m, "Recent Files")[0]
    r = row(m, other)
    dbg.rclick(r["cx"], r["cy"])
    pin = row(dbg.ctxmenu(), "Pin to this list")
    if have(res, "16. Pin to this list from the right-click pins it", pin, dbg.ctxmenu()):
        dbg.click(pin["cx"], pin["cy"])
        m = poll(lambda: (lambda m: m if section(m, "Pinned") == [other] else None)(open_menu(dbg, b["cx"], b["cy"])),
                 timeout=10) or dbg.ctxmenu()
        res.check("16. Pin to this list from the right-click pins it", section(m, "Pinned") == [other], labels(m))
        press_on(dbg, m, other)
        dbg.key(KEY_DELETE)
        m = dbg.ctxmenu()
        res.check("...and Delete on the pinned row unpins it", m.get("open") and "Pinned" not in labels(m) and
                  other in section(m, "Recent Files"), labels(m))
    dbg.key("0x1b")


def file_rows(m):
    got = labels(m)
    if "Recent Files" not in got:
        return []
    rest = got[got.index("Recent Files") + 1:]
    return rest[:rest.index("-")] if "-" in rest else rest


def run_group(dbg, res):
    """10. A collapsed button's right-click is the app's jump list ending in
    Close all; its left click is still the list of its windows."""
    def nw():
        return [w for w in dbg.windows() if w.get("app_id") == "notepad"]
    b = button_for(dbg, lambda b: b.get("app_id") == "notepad")
    if not have(res, "10. a group's right-click is the jump list, Close all last", b, {}):
        return
    files = file_rows(open_menu(dbg, b["cx"], b["cy"]))
    dbg.key("0x1b")
    dbg.send("sh config set desktop.taskbar.combine always")
    try:
        g = poll(lambda: button_for(dbg, lambda b: b.get("app_id") == "notepad" and b.get("count", 1) > 1),
                 timeout=10)
        if not have(res, "10. a group's right-click is the jump list, Close all last", g, dbg.taskbar()):
            return
        titles = [w["title"] for w in nw()]
        want = ["New window", "Recent Files"] + files + ["-", "Pin to taskbar", "-",
                                                         f"Close all {g['count']} windows"]
        m = open_menu(dbg, g["cx"], g["cy"])
        res.check("10. a group's right-click is the jump list, Close all last",
                  bool(files) and labels(m) == want, f"{labels(m)} want {want}")
        res.check("...and lists none of its windows", not set(labels(m)) & set(titles), labels(m))
        def left_list():   # a click with a menu up only takes the menu down
            dbg.click(g["cx"], g["cy"])
            m = dbg.ctxmenu()
            return m if m.get("open") and "Pin to taskbar" in labels(m) and "New window" not in labels(m) else None
        got = labels(poll(left_list, timeout=5) or dbg.ctxmenu())
        res.check("...the control: its left click is still the list of its windows",
                  sorted(got[:len(titles)]) == sorted(titles) and "Recent Files" not in got, got)
        dbg.key("0x1b")
        m = open_menu(dbg, g["cx"], g["cy"])
        r = row(m, f"Close all {g['count']} windows")
        if have(res, "...and its Close all closes every one", r, m):
            dbg.click(r["cx"], r["cy"])
            gone = poll(lambda: not nw(), timeout=15)
            res.check("...and its Close all closes every one", gone,
                      [w["title"] for w in nw()])
    finally:
        dbg.key("0x1b")
        dbg.send("sh config unset desktop.taskbar.combine")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "jumplist_test")

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    res = Results()
    print("jumplist_test: checks")
    try:
        run(dbg, res, qmp)
    finally:
        dbg.close()
    print(f"\njumplist_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print("  FAILED:", f)
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
