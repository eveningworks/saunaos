#!/usr/bin/env python3
"""Tabs dragged into another order: the title bar's (toywm/wm_tabdrag.c, told
to the app as WIN_TAB_MOVE) and the toolkit's strip (ui/uui_tabs.h).

1. **Notepad, title bar**: a tab dragged past its neighbour changes places with
   it, the window stays where it is, and every tab still opens ITS file -- read
   from the window's title, since labels alone could be shuffled.
2. **A drag down out of the bar** moves neither the window nor the tab.
3. **While it is held** the tab is under the pointer, its neighbour in the place
   it left, and the app has heard nothing.
4. **More tabs than fit**: held against the bar's end, the bar scrolls under it.
5. **The File Manager**, with tabs of the SAME name, where only the
   chosen tab's place says that one moved -- and **the Browser**.
6. **The Terminal**, and **Notepad with its tabs under the toolbar**.

    python3 tools/tests/gui/tab_reorder_test.py [--instance N] [--in-gui]
"""

RUNNER = {
    "name": "tabreorder",
    "covers": "tabs dragged into another order: Notepad, File Manager, Browser, Terminal; the bar scrolling under a held tab",
}

import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui          # noqa: E402
from qmp_test import QMPSession                        # noqa: E402
import port_guard  # noqa: E402
from harness import Results, poll  # noqa: E402

CONF = "/home/user/.config/notepad.conf"
NAMES = ["a.txt", "b.txt", "c.txt"]


class App:
    """One window, found by the process that owns it."""

    def __init__(self, dbg, path, app_id):
        self.dbg = dbg
        before = {w["client_pid"] for w in dbg.windows()}
        dbg.send(f"gui spawn {path}")
        new = lambda: next((w for w in dbg.windows() if w["app_id"] == app_id and w["client_pid"] not in before), None)  # noqa: E731
        w = poll(new, 20)
        self.pid = w["client_pid"] if w else None
        dbg.settle()

    def win(self):
        return next((w for w in self.dbg.windows() if w["client_pid"] == self.pid), None)

    def labels(self):
        return [t["label"] for t in self.win()["tabs"]]

    def grip(self, i):
        t = self.win()["tabs"][i]
        return t["x"] + 30, t["y"] + t["h"] // 2

    def drag(self, i, dx, dy=0):
        x, y = self.grip(i)
        self.dbg.drag(x, y, x + dx, y + dy, steps=12)

    def key(self, k, mods=""):
        self.dbg.send(f"gui key {k} {mods}".strip())
        self.dbg.settle()

    def close(self):
        self.dbg.send(f"gui close {self.win()['z']}")
        poll(lambda: not self.win(), 10)


def notepad(dbg):
    n = App(dbg, "/bin/wm/apps/notepad /var/tmp/a.txt", "notepad")
    for i, name in enumerate(NAMES[1:], 2):
        n.key("0x0f")   # Ctrl+O
        for c in f"/var/tmp/{name}":
            dbg.send(f"gui key {c}")
        n.key("0x0a")
        poll(lambda: n.win()["title"].startswith(name), 10)
    return n


def title_bar(dbg, qmp, res):
    n = notepad(dbg)
    res.check("Notepad has the three files, the last chosen", n.labels() == NAMES and n.win()["active_tab"] == 2, f"{n.labels()}")
    at = lambda: (n.win()["x"], n.win()["y"])   # noqa: E731
    home, step = at(), n.win()["tabs"][1]["x"] - n.win()["tabs"][0]["x"]
    n.drag(0, step * 3 // 4)
    want = ["b.txt", "a.txt", "c.txt"]
    ok = poll(lambda: n.labels() == want and n.win()["active_tab"] == 1, 5)
    res.check("the first tab dragged past the second changes places with it", bool(ok), f"{n.labels()}, active {n.win()['active_tab']}")
    res.check("...and the window has not moved", at() == home, f"{home} -> {at()}")
    n.drag(2, -step * 2)
    want = ["c.txt", "b.txt", "a.txt"]
    ok = poll(lambda: n.labels() == want and n.win()["active_tab"] == 0, 5)
    res.check("the last dragged back over two is the first", bool(ok), f"{n.labels()}, active {n.win()['active_tab']}")
    opened = []
    for i in range(3):
        x, y = n.grip(i)
        dbg.send(f"gui click {x} {y}")
        poll(lambda: n.win()["active_tab"] == i and n.win()["title"].startswith(want[i]), 5)
        opened.append(n.win()["title"].split(" - ")[0])
    res.check("every tab opens its own file", opened == want, f"{opened}")
    n.key("0x09", "ctrl")
    ok = poll(lambda: n.win()["title"].startswith("c.txt"), 5)
    res.check("Ctrl+Tab walks the new order, round to its first", bool(ok), n.win()["title"])

    n.drag(1, 6, 160)
    res.check("a drag down out of the bar moves neither window nor tab", at() == home and n.labels() == want, f"{at()}, {n.labels()}")

    # Held: the real pointer, since an injected one lets go between commands.
    t = n.win()["tabs"]
    x, y = n.grip(0)
    dbg.warp_cursor(qmp, x, y)
    qmp.mouse_down()
    dbg.warp_cursor(qmp, x + 8, y)
    dbg.warp_cursor(qmp, x + step * 3 // 4, y)
    held = lambda: n.win()["tabs"]   # noqa: E731
    ok = poll(lambda: held()[0]["x"] == t[0]["x"] + step * 3 // 4 and held()[1]["x"] == t[0]["x"], 5)
    res.check("held, the tab is under the pointer and its neighbour where it was", bool(ok), f"{[k['x'] for k in held()]}, were {[k['x'] for k in t]}")
    res.check("...and the app has not been told", n.labels() == want, f"{n.labels()}")
    dbg.warp_cursor(qmp, x + 2, y)
    qmp.mouse_up()
    dbg.settle()
    ok = poll(lambda: [k["x"] for k in held()] == [k["x"] for k in t], 5)
    res.check("brought home and let go, it is as it was", bool(ok) and n.labels() == want, f"{n.labels()}, {[k['x'] for k in held()]}")

    for _ in range(20):
        dbg.send("gui key 0x0e")   # Ctrl+N
    dbg.settle()
    poll(lambda: len(n.labels()) == 23, 10)
    dbg.send(f"gui click {n.grip(22)[0]} {n.grip(22)[1]}")
    dbg.settle()
    w = n.win()
    shown = [i for i, k in enumerate(w["tabs"]) if k["w"] > 0]
    x, y = n.grip(22)
    dbg.warp_cursor(qmp, x, y)
    qmp.mouse_down()
    dbg.warp_cursor(qmp, x - 8, y)
    dbg.warp_cursor(qmp, w["tabs"][shown[0]]["x"] - 10, y)
    ok = poll(lambda: n.win()["tabs"][0]["w"] > 0, 15)
    qmp.mouse_up()
    dbg.settle()
    ok2 = poll(lambda: n.win()["active_tab"] == 0, 5)
    res.check(f"a tab held at the bar's end scrolls it, past the {len(shown)} shown, to the first place",
              bool(ok) and bool(ok2) and n.labels()[1:4] == want, f"active {n.win()['active_tab']}, first {n.labels()[:4]}, shown {shown}")
    n.close()


def files_and_browser(dbg, res):
    f = App(dbg, "/bin/wm/apps/files /usr/share/wallpapers", "files")
    if not f.pid:
        res.check("the File Manager opens", False)
        return
    f.key("0x14")
    f.key("0x14")
    poll(lambda: len(f.labels()) == 3, 10)
    was = f.labels()
    step = f.win()["tabs"][1]["x"] - f.win()["tabs"][0]["x"]
    f.drag(2, -step)
    ok = poll(lambda: f.win()["active_tab"] == 1, 5)
    dbg.settle()
    res.check("File Manager: a tab dragged past one of the same name is still the chosen one",
              bool(ok) and was[1] == was[2] and f.win()["active_tab"] == 1, f"{was}, active {f.win()['active_tab']}")
    f.drag(0, 2 * step)
    ok = poll(lambda: f.labels() == [was[1], was[2], was[0]] and f.win()["active_tab"] == 2, 5)
    res.check("...and the first goes to the end", bool(ok), f"{f.labels()}, active {f.win()['active_tab']}")
    f.close()

    b = App(dbg, "/bin/wm/apps/browser file:///usr/share/netsurf/start.html", "browser")
    if not b.pid:
        res.check("the Browser opens", False)
        return
    n0 = len(b.labels())
    b.key("0x14", "ctrl")
    poll(lambda: len(b.labels()) == n0 + 1, 10)
    a = b.win()["active_tab"]
    step = b.win()["tabs"][1]["x"] - b.win()["tabs"][0]["x"]
    b.drag(a, -step * a - 10)
    ok = poll(lambda: b.win()["active_tab"] == 0, 5)
    dbg.settle()
    res.check("Browser: the new tab dragged to the front stays the chosen one", bool(ok) and b.win()["active_tab"] == 0,
              f"was {a}, active {b.win()['active_tab']}")
    b.close()


def strip_slots(dbg, app):
    """The toolkit strip's tab rects, by index, as `app` last laid them out."""
    out = {}
    for line in dbg.logs(f"{app}: layout tabs.slot ", clear=False):
        i, x, y, w, h = (int(v) for v in line.split("tabs.slot ", 1)[1].split()[:5])
        out[i] = (x, y, w, h)
    return out


def in_window(dbg, qmp, res):
    t = App(dbg, "/bin/wm/apps/uterm", "terminal")
    if not t.pid:
        res.check("the Terminal opens", False)
        return

    def order():
        slot = {}
        for line in dbg.logs("uterm: layout tabslot ", clear=False):
            i, s = (int(v) for v in line.split("tabslot ", 1)[1].split()[:2])
            slot[i] = s
        return [slot[i] for i in sorted(slot)]

    for n in (2, 3):
        x = strip_slots(dbg, "uterm")
        c = t.win()["content"]
        b = poll(lambda: next((ln for ln in dbg.logs("uterm: layout tabs.new ", clear=False)), None), 5)
        if not b:
            break
        bx, by, bw, bh = (int(v) for v in b.split("tabs.new ", 1)[1].split()[:4])
        dbg.send(f"gui click {c['x'] + bx + bw // 2} {c['y'] + by + bh // 2}")
        poll(lambda: len(order()) == n, 10)
        dbg.settle()
    res.check("the Terminal has three tabs, in the order they were opened", order() == [0, 1, 2], f"{order()}")
    c, s = t.win()["content"], strip_slots(dbg, "uterm")
    if len(s) == 3:
        x, y = c["x"] + s[0][0] + 12, c["y"] + s[0][1] + s[0][3] // 2
        dbg.drag_real(qmp, x, y, x + s[1][2] * 3 // 4, y, steps=4)
        ok = poll(lambda: order() == [1, 0, 2], 5)
        res.check("Terminal: the first tab dragged past the second changes places with it", bool(ok), f"{order()}, slots {s}")
    t.close()

    dbg.as_user(f"printf 'confirm_close=off\\ntabs=toolbar\\n' > {CONF}")
    n = notepad(dbg)
    s = strip_slots(dbg, "notepad")
    res.check("Notepad's tabs are under the toolbar", len(s) == 3 and not n.win()["tabs"], f"{s}")
    if len(s) == 3:
        c, home = n.win()["content"], (n.win()["x"], n.win()["y"])
        x, y = c["x"] + s[2][0] + 12, c["y"] + s[2][1] + s[2][3] // 2
        dbg.drag_real(qmp, x, y, c["x"] + s[0][0] + 12, y, steps=5)
        seen = []
        for want in ("c.txt", "a.txt", "b.txt"):
            poll(lambda: n.win()["title"].startswith(want), 3)
            seen.append(n.win()["title"].split(" - ")[0])
            n.key("0x09", "ctrl")
        res.check("...the last dragged to the front: c, a, b by Ctrl+Tab", seen == ["c.txt", "a.txt", "b.txt"], f"{seen}")
        res.check("...with the window where it was", (n.win()["x"], n.win()["y"]) == home, f"{home}")
    n.close()


def run(dbg, qmp, res):
    dbg.as_user(f"printf 'confirm_close=off\\n' > {CONF}")
    for f in NAMES:
        dbg.as_user(f"printf 'in {f}\\n' > /var/tmp/{f}")
    title_bar(dbg, qmp, res)
    files_and_browser(dbg, res)
    in_window(dbg, qmp, res)
    dbg.as_user(f"rm {CONF}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true", help="the VM already shows the desktop")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "tab_reorder_test")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    res = Results()
    print("tab_reorder_test: checks")
    try:
        run(dbg, qmp, res)
    finally:
        dbg.close()
        qmp.close()
    print(f"\ntab_reorder_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print("  FAILED:", f)
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
