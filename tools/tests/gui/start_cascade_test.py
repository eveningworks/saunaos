#!/usr/bin/env python3
"""tools/tests/gui/start_cascade_test.py -- the Start menu as cascading menus
(desktop.start.layout=menu, userland/apps/system/deskshell/start_cascade.h),
and the strip Classic 95 draws under it.

The pointer here is the REAL one: a submenu opens because the pointer RESTS on
a row, and an injected position lasts one frame. What is asked:

  1. The column stands ON the strip's edge (no gap) with its rows in order.
  2. Resting on Programs opens its folders beside it, resting on a folder its
     apps; every level is on the screen and lies beside the one before. A click
     on an app closes the lot and opens THAT app's window.
  3. The keys: Down and Right walk in, Left walks out one level, Esc closes a
     level and then the menu, Enter opens what is lit.
  4. A letter turns the column into the search with that letter in it; Esc
     empties it back into the column, and Find... opens it empty.
  5. Settings' categories are System Settings' own, and a page opens there.
  6. Documents lists a file that was opened, and opens it.
  7. A right click on an app offers its menu with Start still up; pinned, the
     next opening has Favourites with that app in it, and unpinned it has not.
  8. A press outside closes every level; at each edge of the screen all of the
     column and its submenu are on the screen.
  9. Classic 95 brings the layout with it: a strip 28 px high in the theme's
     own four-line edges, a Start button pressed in while its menu is up, a
     band down the menu's side, twice as wide once the scale is -- and leaving the theme brings back what the
     person had.

    python3 tools/runners/gui_regress.py --only start_cascade
    python3 tools/tests/gui/start_cascade_test.py --instance 0
"""

RUNNER = {
    "covers": "the Start menu as cascading menus, and Classic 95's taskbar",
}

import argparse
import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import port_guard  # noqa: E402
from gui_debug import DebugConsole, enter_gui, wait_scale, DESKTOP_ACCOUNT  # noqa: E402
from harness import Results, poll  # noqa: E402
from qmp_test import QMPSession  # noqa: E402
from settings_gallery_test import gallery_cards, scroll_to  # noqa: E402
from PIL import Image  # noqa: E402

DOWN, LEFT, RIGHT, ENTER, ESC, PAGE_DOWN = "0xf781", "0xf784", "0xf785", "0x0a", "0x1b", "0xf783"
NOTE = f"/home/{DESKTOP_ACCOUNT}/Documents/cascade-note.txt"
KEPT = ("desktop.start.layout", "desktop.theme", "desktop.taskbar.position", "desktop.taskbar.height",
        "desktop.start.button", "desktop.menu_spacing", "desktop.start.power")


def value(dbg, name):
    """`config get`'s first plain line: a name that is a branch too prints
    the names under it after it."""
    for ln in (dbg.send(f"sh config get {name}") or "").splitlines():
        ln = ln.strip()
        if ln and " " not in ln and "=" not in ln and not ln.startswith("("):
            return ln
    return ""


def rows(m):
    return {r["label"]: r for r in m.get("rows", [])}


def level(m, n):
    """Submenu n's rows by label ({} with no such level)."""
    lv = m.get("menu", [])
    return {r["label"]: r for r in lv[n]["rows"]} if len(lv) > n else {}


class Start:
    """The menu under the real pointer. Every wait is on what the shell says
    of itself, never on a pause."""

    def __init__(self, dbg, qmp, tmp):
        self.dbg, self.qmp, self.tmp = dbg, qmp, tmp

    def rest(self, x, y):
        self.dbg.warp_cursor(self.qmp, x, y, settle=False)

    def click(self, x, y, button="left"):
        self.rest(x, y)
        self.qmp.click(button)

    def wait(self, ok, timeout=8.0):
        """The menu once ok(menu) holds, else as it was last."""
        seen = {}

        def ask():
            seen["m"] = self.dbg.menu()
            return ok(seen["m"])
        poll(ask, timeout)
        return seen["m"]

    def open(self):
        if self.dbg.menu()["open"]:
            return self.dbg.menu()
        b = self.dbg.taskbar()["start"]
        self.click(b["cx"], b["cy"])
        return self.wait(lambda m: m["open"] and m["rows"])

    def close(self):
        for _ in range(6):
            if not self.dbg.menu()["open"]:
                return
            self.dbg.key(ESC, settle=False)
            self.wait(lambda m: not m["open"], 0.5)

    def into(self, label, n=0):
        """Rest on row `label` of level n (0 the column) until its submenu is up."""
        m = self.dbg.menu()
        r = (level(m, n - 1) if n else rows(m)).get(label)
        if not r:
            return m
        self.rest(r["cx"], r["cy"])
        # Its place in the light says whose submenu it is.
        return self.wait(lambda m: len(m["menu"]) == n + 1 and
                         (rows(m)[label]["selected"] if not n else
                          m["menu"][n - 1]["rows"][m["menu"][n - 1]["hot"]]["label"] == label))

    def key(self, k, ok):
        self.dbg.key(k, settle=False)
        return self.wait(ok)

    def shot(self, name):
        p = os.path.join(self.tmp, name)
        self.qmp.screenshot(p)
        return Image.open(p).convert("RGB")


def lit(m, n):
    """The label lit in submenu n, or None."""
    lv = m["menu"][n] if len(m["menu"]) > n else None
    return lv["rows"][lv["hot"]]["label"] if lv and lv["hot"] >= 0 else None


def on_screen(m, state):
    return all(b["x"] >= 0 and b["y"] >= 0 and b["x"] + b["w"] <= state["w"] and b["y"] + b["h"] <= state["h"]
               for b in [m] + m["menu"])


def beside(a, b):
    """b lies beside a: at most the frames overlap."""
    return b["x"] >= a["x"] + a["w"] - 8 or b["x"] + b["w"] <= a["x"] + 8


def phase_pointer(s, res, screen):
    m = s.open()
    band = s.dbg.taskbar()["band"]
    res.check("Start is the column", m["open"] and m["layout"] == "menu", m.get("layout"))
    res.check("...standing on the strip's edge", m["y"] + m["h"] == band["y"] and
              m["x"] - s.dbg.taskbar()["start"]["x"] <= 4,
              f"menu {m['x']},{m['y']} {m['w']}x{m['h']}, strip {band}")
    want = ["Programs", "Documents", "Settings", "Find...", "Help", "-", "Lock", "Shut Down..."]
    res.check("...with its rows in order", [r["label"] for r in m["rows"]] == want, [r["label"] for r in m["rows"]])

    m = s.into("Programs")
    folders = set(m["apps"][i]["cat"] for i in range(len(m["apps"])))
    res.check("resting on Programs opens its folders", folders and folders == set(level(m, 0)),
              f"{sorted(level(m, 0))} want {sorted(folders)}")
    by = {}
    for a in m["apps"]:
        by.setdefault(a["cat"], []).append(a["label"])
    folder = next((c for c, names in sorted(by.items()) if "Calculator" in names), None)
    m = s.into(folder, 1)
    res.check(f"resting on {folder} opens exactly its apps", sorted(level(m, 1)) == sorted(by[folder]),
              f"{sorted(level(m, 1))} want {sorted(by[folder])}")
    res.check("...each level beside the one before, all on the screen",
              len(m["menu"]) == 2 and beside(m, m["menu"][0]) and beside(m["menu"][0], m["menu"][1]) and
              on_screen(m, screen), [[b[k] for k in "xywh"] for b in [m] + m["menu"]])

    r = level(m, 1).get("Calculator")
    if r:
        s.click(r["cx"], r["cy"])
    res.check("a click on an app opens its window", s.dbg.wait_window("Calculator") is not None)
    res.check("...and closes the menu", not s.wait(lambda m: not m["open"])["open"])
    s.dbg.close_window("Calculator")


def phase_keys(s, res):
    s.open()
    # The pointer rests on Start, off every row: the light is the keys'. Down
    # after it, so an answer to Page Down has been given by then.
    s.dbg.key(PAGE_DOWN, settle=False)
    m = s.key(DOWN, lambda m: rows(m).get("Programs", {}).get("selected"))
    res.check("Page Down is no letter: the column stays, and Down lights its first row",
              m["layout"] == "menu" and rows(m)["Programs"]["selected"], m["layout"])
    m = s.key(RIGHT, lambda m: lit(m, 0) is not None)
    first = m["menu"][0]["rows"][0]["label"] if m["menu"] else None
    res.check("Right goes into its submenu, on the first row", lit(m, 0) == first and first, lit(m, 0))
    m = s.key(RIGHT, lambda m: lit(m, 1) is not None)
    app = lit(m, 1)
    res.check("...and again into the folder", len(m["menu"]) == 2 and app, app)
    m = s.key(LEFT, lambda m: len(m["menu"]) == 1)
    res.check("Left comes out one level", len(m["menu"]) == 1 and lit(m, 0) == first, f"{len(m['menu'])} {lit(m, 0)}")
    m = s.key(ESC, lambda m: not m["menu"])
    res.check("Esc closes a submenu and not the menu", m["open"] and not m["menu"])
    m = s.key(ESC, lambda m: not m["open"])
    res.check("...and then the menu", not m["open"])
    s.open()
    s.into("Programs")
    m = s.key(ESC, lambda m: not m["menu"])
    res.check("...as it does one the pointer opened", m["open"] and not m["menu"])
    s.close()

    s.open()
    s.key(DOWN, lambda m: rows(m)["Programs"]["selected"])
    m = s.key(RIGHT, lambda m: lit(m, 0) is not None)
    names = [r["label"] for r in m["menu"][0]["rows"]] if m["menu"] else []
    folder = next((a["cat"] for a in m["apps"] if a["label"] == "Calculator"), None)
    for _ in range(names.index(folder) if folder in names else 0):
        was = lit(m, 0)
        m = s.key(DOWN, lambda m: lit(m, 0) != was)
    m = s.key(RIGHT, lambda m: lit(m, 1) is not None)
    names = [r["label"] for r in m["menu"][1]["rows"]] if len(m["menu"]) > 1 else []
    for _ in range(names.index("Calculator") if "Calculator" in names else 0):
        was = lit(m, 1)
        m = s.key(DOWN, lambda m: lit(m, 1) != was)
    res.check("the arrows reach an app", lit(m, 1) == "Calculator", lit(m, 1))
    s.key(ENTER, lambda m: not m["open"])
    res.check("Enter opens it", s.dbg.wait_window("Calculator") is not None)
    s.dbg.close_window("Calculator")


def phase_search(s, res):
    m = s.open()
    column = [m[k] for k in "xywh"]
    m = s.key("c", lambda m: m["layout"] == "panel" and m["query"] == "c")
    res.check("a letter turns the column into the search, with the letter in it",
              m["layout"] == "panel" and m["query"] == "c", f"{m['layout']} {m['query']!r}")
    for ch in "alc":
        s.dbg.key(ch, settle=False)
    m = s.wait(lambda m: m["query"] == "calc" and "Calculator" in rows(m))
    res.check("...which finds an app", m["query"] == "calc" and "Calculator" in rows(m), list(rows(m))[:8])
    band = s.dbg.taskbar()["band"]
    m = s.wait(lambda m: m["y"] + m["h"] == band["y"])
    res.check("...and stands on the strip as the column did", m["y"] + m["h"] == band["y"] and m["h"] != column[3],
              f"{[m[k] for k in 'xywh']} strip {band}")
    s.key(ESC, lambda m: m["query"] == "")
    # Its size is the shell's and its place the compositor's, a frame later.
    def back(m): return m["layout"] == "menu" and [m[k] for k in "xywh"] == column
    m = s.key(ESC, back)
    res.check("Esc goes back to the column, where it was",
              m["open"] and m["layout"] == "menu" and [m[k] for k in "xywh"] == column, [m[k] for k in "xywh"])
    r = rows(m).get("Find...")
    if r:
        s.click(r["cx"], r["cy"])
    m = s.wait(lambda m: m["layout"] == "panel" and len(m["rows"]) > 3)
    apps = [r for r in m["rows"] if r["kind"] == "app"]
    res.check("Find... opens the search empty, over all the apps", m["open"] and m["layout"] == "panel" and
              m["query"] == "" and len(apps) > 3, f"{m['layout']} {m['query']!r} {len(apps)} apps")
    s.close()


def phase_settings(s, res):
    s.open()
    m = s.into("Settings")
    names = [r["label"] for r in m["menu"][0]["rows"]] if m["menu"] else []
    res.check("Settings lists System Settings, then its categories", names[:2] == ["System Settings", "-"] and
              {"Display", "Appearance", "Desktop", "System"} <= set(names), names)
    m = s.into("Desktop", 1)
    r = level(m, 1).get("Start") or level(m, 1).get("Start menu")
    if res.check("...and a category its pages", r is not None, list(level(m, 1))):
        s.click(r["cx"], r["cy"])
        res.check("a page opens in System Settings", s.dbg.wait_window("System Settings") is not None)
        s.dbg.close_window("System Settings")
    s.close()


def phase_documents(s, res):
    title = "cascade-note.txt - Notepad"
    s.dbg.write_lines(NOTE, ["cascade"])
    s.dbg.as_user(f"open {NOTE}")
    res.check("a file opens from the shell", s.dbg.wait_window(title) is not None)
    s.dbg.close_window(title)
    # Read off the frame as the menu opens: the opening after has it at the latest.
    for _ in range(3):
        s.open()
        m = s.into("Documents")
        if "cascade-note.txt" in level(m, 0):
            break
        s.close()
    r = level(m, 0).get("cascade-note.txt")
    if res.check("Documents lists it", r is not None, list(level(m, 0))[:6]):
        s.click(r["cx"], r["cy"])
        res.check("...and opens it", s.dbg.wait_window(title) is not None)
        s.dbg.close_window(title)
    s.close()


def app_menu(s, label):
    """Start > Programs > its folder, a right click on app `label`: the menu's rows."""
    m = s.open()
    folder = next(a["cat"] for a in m["apps"] if a["label"] == label)
    s.into("Programs")
    r = level(s.into(folder, 1), 1).get(label)
    if not r:
        return []
    s.click(r["cx"], r["cy"], "right")
    poll(lambda: s.dbg.ctxmenu().get("open"), 5.0)
    return [r["label"] for r in s.dbg.ctxmenu().get("rows", [])]


def pick(s, label):
    at = s.dbg.ctxmenu_row(label)
    if at:
        s.click(*at)
        poll(lambda: not s.dbg.ctxmenu().get("open"), 5.0)


def phase_pins(s, res):
    got = app_menu(s, "Calculator")
    res.check("a right click on an app offers its menu", "Open" in got and "Pin to Start" in got, got)
    res.check("...with Start still up", s.dbg.menu()["open"])
    pick(s, "Pin to Start")
    s.close()
    # The app's row stays lit once the pointer has left it for the column.
    m = s.open()
    s.into("Programs")
    r = level(s.into(next(a["cat"] for a in m["apps"] if a["label"] == "Calculator"), 1), 1).get("Calculator")
    if r:
        s.rest(r["cx"], r["cy"])
        s.wait(lambda m: lit(m, 1) == "Calculator")
    r = rows(m)["Programs"]
    s.click(r["cx"], r["cy"], "right")
    m = s.wait(lambda m: not m["open"])
    res.check("a right click on a row of the column is about no app", not m["open"] and
              not s.dbg.ctxmenu().get("open"), f"Start open {m['open']}, menu {s.dbg.ctxmenu().get('rows', [])[:1]}")
    m = s.open()
    fav = level(s.into("Favourites"), 0) if "Favourites" in rows(m) else {}
    res.check("pinned, it is under Favourites", list(fav) == ["Calculator"], f"{list(rows(m))} {list(fav)}")
    s.close()
    got = app_menu(s, "Calculator")
    pick(s, "Unpin from Start")
    s.close()
    res.check("unpinned, Favourites is gone", "Favourites" not in rows(s.open()), got)
    s.close()


def phase_edges(s, res, screen):
    s.open()
    m = s.into("Programs")
    res.check("two levels are up", len(m["menu"]) == 1)
    s.click(screen["w"] - 60, screen["h"] // 3)
    m = s.wait(lambda m: not m["open"])
    res.check("a press outside closes them both", not m["open"] and not m["menu"], f"{m['open']} {len(m['menu'])}")
    for edge in ("top", "left", "right"):
        s.dbg.set_setting("desktop.taskbar.position", edge)
        poll(lambda: s.dbg.taskbar().get("position") == edge, 8.0)
        s.open()
        s.into("Programs")
        folder = next(iter(level(s.dbg.menu(), 0)), "")
        m = s.into(folder, 1)
        res.check(f"at the {edge} edge every level is on the screen",
                  len(m["menu"]) == 2 and on_screen(m, screen) and beside(m, m["menu"][0]),
                  [[b[k] for k in "xywh"] for b in [m] + m["menu"]])
        s.close()
    s.dbg.set_setting("desktop.taskbar.position", "bottom")
    poll(lambda: s.dbg.taskbar().get("position") == "bottom", 8.0)


def pick_theme(s, name, stem):
    """Pick a theme's card in System Settings and Apply: what writes the
    settings the theme brings, which `config set desktop.theme` does not."""
    dbg = s.dbg
    dbg.logs()
    dbg.send("gui spawn /bin/wm/system/settings desktop.theme")
    win = dbg.wait_window("System Settings")
    if not win:
        return False
    cards = {}

    def shown():
        cards.update(gallery_cards(dbg.logs(clear=False), "desktop.theme"))
        return name in cards
    poll(shown, 10.0)
    c = cards.get(name)
    if c and (c["y"] < 0 or c["y"] + c["h"] > win["content"]["h"]):
        c = scroll_to(dbg, s.qmp, win, "desktop.theme", name).get(name)
    if c:
        dbg.click(win["content"]["x"] + c["x"] + c["w"] // 2, win["content"]["y"] + c["y"] + c["h"] // 2)
        dbg.wait_widget("System Settings", "apply")
        b = dbg.widgets("System Settings").get("apply")
        if b:
            dbg.click(b["screen"]["x"] + b["w"] // 2, b["screen"]["y"] + b["h"] // 2)
    done = poll(lambda: value(dbg, "desktop.theme") == stem, 10.0)
    dbg.close_window("System Settings")
    return done


GREY, LIGHT, BLACK, WHITE = (192,) * 3, (223,) * 3, (0,) * 3, (255,) * 3


def phase_classic(s, res):
    dbg = s.dbg
    dbg.set_setting("desktop.start.layout", "panel")
    before = {k: value(dbg, k) for k in KEPT}
    plain = s.shot("cascade-light.png")
    band = dbg.taskbar()["band"]
    top = [plain.getpixel((band["x"] + band["w"] // 2, band["y"] + i)) for i in range(2)]
    res.check("Light's strip has no such edge", top != [LIGHT, WHITE], top)

    res.check("Classic 95 is picked in System Settings", pick_theme(s, "Classic 95", "classic-95"))
    poll(lambda: dbg.taskbar()["band"]["h"] == 28 and dbg.menu()["layout"] == "menu", 10.0)
    t = dbg.taskbar()
    band = t["band"]
    res.check("Classic 95's strip is 28 px high", band["h"] == 28, band)
    res.check("...and its Start the column", dbg.menu()["layout"] == "menu")
    im = s.shot("cascade-95.png")
    mid = band["x"] + band["w"] // 2
    top = [im.getpixel((mid, band["y"] + i)) for i in range(3)]
    res.check("the strip's edge is the theme's", top == [LIGHT, WHITE, GREY], top)
    b = t["start"]

    def edges(im):
        """The button's outermost lines, over the strip's face: its rect is the
        strip's height, and the strip's own edge is two lines."""
        col = [im.getpixel((b["x"] + 10, y)) for y in range(band["y"] + 2, band["y"] + band["h"])]
        ink = [c for c in col if c != GREY]
        return [ink[0], ink[-1]] if ink else []
    up = edges(im)
    res.check("Start is a raised button", up == [WHITE, BLACK], up)
    m = s.open()
    im = s.shot("cascade-95-open.png")
    down = edges(im)
    res.check("...pressed in while its menu is up", down == [BLACK, WHITE], down)
    r = rows(m)["Programs"]
    side = {im.getpixel((x, m["y"] + 8)) for x in range(m["x"] + 4, r["x"] - 2)}
    res.check("a band stands at the menu's side", r["x"] - m["x"] > 15 and side and not side & {GREY, WHITE},
              f"{r['x'] - m['x']} px, {sorted(side)[:4]}")
    s.close()

    # A LIVE change of scale: the shell has no tick, and takes it from the event.
    # Start is up as it comes, which the compositor ends.
    s.open()
    dbg.send("sh config set display.scale 200")
    wait_scale(dbg, 200)
    s.wait(lambda m: not m["open"])
    s.open()
    m = s.wait(lambda m: m["rows"][0]["x"] - m["x"] == 45, 10.0)
    res.check("at 200 % the band is twice as wide", m["rows"][0]["x"] - m["x"] == 45, m["rows"][0]["x"] - m["x"])
    m = s.wait(lambda m: m["y"] + m["h"] == dbg.taskbar()["band"]["y"])
    band = dbg.taskbar()["band"]
    res.check("...and the menu stands on the strip at its new size",
              m["open"] and m["y"] + m["h"] == band["y"], f"menu {m['y']}+{m['h']}, strip {band['y']}")
    s.close()
    dbg.send("sh config unset display.scale")
    wait_scale(dbg, 100)

    pick_theme(s, "Light", "light")
    poll(lambda: value(dbg, "desktop.taskbar.height") == before["desktop.taskbar.height"], 10.0)
    after = {k: value(dbg, k) for k in KEPT}
    res.check("leaving the theme brings back what the person had", after == before,
              {k: (before[k], after[k]) for k in KEPT if before[k] != after[k]})


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)
    ap.add_argument("--tmp", default=tempfile.gettempdir())
    args = ap.parse_args()
    port_guard.resolve_instance(args, "start_cascade_test")
    qmp = QMPSession(port=args.qmp_port)
    enter_gui(qmp, args.sock)
    res = Results()
    with DebugConsole(args.sock) as dbg:
        dbg.settle()
        s = Start(dbg, qmp, args.tmp)
        screen = dbg.state()["screen"]
        keep = {k: value(dbg, k) for k in KEPT}
        try:
            dbg.set_setting("desktop.start.power", "all")
            dbg.set_setting("desktop.start.layout", "menu")
            phase_pointer(s, res, screen)
            phase_keys(s, res)
            phase_search(s, res)
            phase_settings(s, res)
            phase_documents(s, res)
            phase_pins(s, res)
            phase_edges(s, res, screen)
            phase_classic(s, res)
        finally:
            s.close()
            for k, v in keep.items():
                dbg.send(f"sh config set {k} {v}" if v else f"sh config unset {k}")
            dbg.send(f"sh rm {NOTE}")
    return res.finish("start_cascade_test")


if __name__ == "__main__":
    sys.exit(main())
