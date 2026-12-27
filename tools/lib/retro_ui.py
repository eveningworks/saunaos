"""Reading and driving Retro Launcher's window, for the tests of it: rows by their NAME, the page by what it says.

The launcher logs what it draws (`desktop.layout_log`): its sidebar's rows, the page's title, chips and links, the
list's order. A test names a row or a link and this finds it on the screen, so a row that moved breaks nothing.
"""
import re

from harness import poll

TITLE = "Retro Launcher"
APP = "/bin/wm/apps/retrolauncher"
W16CONF = "/home/user/.config/win16.conf"
STATE = "/home/user/.config/retrolauncher.conf"
PROG_DIR = "/home/user/.config/win16"
FIXED = ["Home", "Favourites"]             # the rows every sidebar begins with


def last(dbg, what, since=0):
    """What follows `retrolauncher: <what>` in the newest such line past the `since`-th, or None."""
    lines = dbg.logs("retrolauncher: " + what, clear=False)
    return lines[-1].split("retrolauncher: " + what, 1)[1] if len(lines) > since else None


def count(dbg, what):
    return len(dbg.logs("retrolauncher: " + what, clear=False))


def rows(dbg):
    """The sidebar's rows, top to bottom: "Games/" a category (its whole path), "Samples:" a folder of separate
    programs, anything else a program. Without the first two, Home and Favourites, which are always there."""
    ln = last(dbg, "sidebar: ")
    return ln.split(", ")[len(FIXED):] if ln else None


def wait_rows(dbg, want, timeout=8):
    """The rows once they are `want`, else None."""
    return poll(lambda: want if rows(dbg) == want else None, timeout, 0.2)


def row_h(dbg):
    return int(last(dbg, "layout side-row-h "))


def row_at(dbg, label):
    """The middle of row `label` on the screen, clear of its arrow. Only for a sidebar that is not scrolled."""
    w, rh = dbg.widgets(TITLE)["folders"], row_h(dbg)
    return w["screen"]["x"] + w["w"] // 2, w["screen"]["y"] + (FIXED + rows(dbg)).index(label) * rh + rh // 2


def click_row(dbg, label):
    """Row `label` clicked; the list line (list_line()) or, for a program, its page (page()) after it."""
    n = count(dbg, "folder:")
    dbg.click(*row_at(dbg, label))
    if not label.endswith(("/", ":")) and label not in (*FIXED, "All programs", "All my programs"):
        return poll(lambda: (lambda p: p if p and p["title"] == label else None)(page(dbg)), 6, 0.2)
    return poll(lambda: list_line(dbg, "folder", n), 6, 0.2)


def list_line(dbg, why, since=0):
    """The newest `<why>: details by missing descending, 3 of 9 programs, selected X` line as a dict, or None."""
    ln = last(dbg, why + ": ", since)
    m = ln and re.match(r"(\w+) by (\w+) (\w+), (\d+) of (\d+) programs, selected ([^\s,]+)"
                        r"(?:, first (\S+) \((\d+) calls, (\d+) missing\), last (\S+) \((\d+) calls, (\d+) missing\))?", ln)
    if not m:
        return None
    d = dict(why=why, view=m[1], key=m[2], order=m[3], shown=int(m[4]), total=int(m[5]), selected=m[6])
    if m[7]:
        d.update(first=m[7], first_calls=int(m[8]), first_missing=int(m[9]), last=m[10], last_calls=int(m[11]),
                 last_missing=int(m[12]))
    return d


def page(dbg):
    """The page as last drawn -- file, title, meta, path, chips, notices, links -- or None when a list was."""
    lines = dbg.logs("retrolauncher: layout ", clear=False)
    d, at = None, -1
    for i in range(len(lines) - 1, -1, -1):
        m = re.search(r"layout page (\S+) (.*)\|(.*)\|(.*)$", lines[i])
        if m:
            d, at = dict(file=m[1], title=m[2], meta=m[3], path=m[4], chips=[], notices=[], links={}), i
            break
        if "layout list " in lines[i]:
            return None
    if d is None:
        return None
    for ln in lines[at:]:
        said = ln.split("retrolauncher: layout ", 1)[1]
        if said.startswith("chips "):
            d["chips"] = [c for c in said[6:].split("|") if c]
        elif said.startswith("notice "):
            d["notices"].append(said[7:])
        elif said.startswith("link "):
            name, *box = said[5:].split()
            d["links"][name] = tuple(int(v) for v in box)
    return d


def shelves(dbg):
    """The icon view's sections as last drawn, by title: note, how many cells, the first one's program ("-" out of
    view), where its picture is on the screen, and the section's number (its heading: heading())."""
    lines = dbg.logs("retrolauncher: layout ", clear=False)
    at = max((i for i, ln in enumerate(lines) if "layout list " in ln), default=-1)
    c = dbg.window(TITLE)["content"]
    d = {}
    for ln in lines[at:] if at >= 0 else []:
        m = re.search(r"layout shelf (\d+) (.*)\|(.*)\|(\d+) (\S+) (-?\d+) (-?\d+) (-?\d+) (\d+)$", ln)
        if m:
            d[m[2]] = dict(sec=int(m[1]), note=m[3], count=int(m[4]), first=m[5],
                           pic=(c["x"] + int(m[6]), c["y"] + int(m[7]), int(m[8]), int(m[9])))
    return d


def heading(dbg, title, part="heading"):
    """The middle of section `title`'s heading on the screen, or of its "action" (Sort); None out of view."""
    s = shelves(dbg).get(title)
    ln = s and last(dbg, f"layout programs.{part} {s['sec']} ")
    if not ln:
        return None
    c = dbg.window(TITLE)["content"]
    x, y, w, h = (int(v) for v in ln.split())
    return c["x"] + x + w // 2, c["y"] + y + h // 2


def link_in_view(dbg, name):
    """Where the page's link or chip `name` is, when it is wholly inside the view; else None."""
    p, view = page(dbg), dbg.widgets(TITLE).get("page")
    box = p and p["links"].get(name)
    return box if box and view and box[1] >= view["y"] and box[1] + box[3] <= view["y"] + view["h"] else None


def click_link(dbg, name):
    """The page's link or chip `name` ("calls", "ini", "others", "settings"...) clicked; False when the
    page has none in view (scroll_to() with link_in_view() brings one there)."""
    box = poll(lambda: link_in_view(dbg, name), 6, 0.2)
    if not box:
        return False
    c = dbg.window(TITLE)["content"]
    dbg.click(c["x"] + box[0] + box[2] // 2, c["y"] + box[1] + box[3] // 2)
    return True


def scroll_to(dbg, qmp, seen, notches=40):
    """The page wheeled a notch down at a time until `seen()` says so; whether it did."""
    v = dbg.widgets(TITLE)["page"]
    dbg.warp_cursor(qmp, v["screen"]["x"] + 6, v["screen"]["y"] + v["h"] // 2)
    for _ in range(notches):
        if seen():
            return True
        qmp.wheel("down")
        dbg.settle()
    return bool(seen())


def in_view(dbg, name):
    """Is widget `name` wholly inside the page's view?"""
    w = dbg.widgets(TITLE)
    v, it = w.get("page"), w.get(name)
    return bool(v and it and it["y"] >= v["y"] and it["y"] + it["h"] <= v["y"] + v["h"])


def menu_item(dbg, level, index):
    """The open menu's item `index` at `level` as a screen point, or None."""
    pat = re.compile(rf"ctxmenu\.item {level} {index} (-?\d+) (-?\d+) (\d+) (\d+)$")
    for ln in reversed(dbg.logs("retrolauncher: layout ctxmenu.item", clear=False)):
        m = pat.search(ln)
        if m:
            c = dbg.window(TITLE)["content"]
            x, y, w, h = (int(v) for v in m.groups())
            return c["x"] + x + w // 2, c["y"] + y + h // 2
    return None


def pick(dbg, open_it, *path, fresh=True):
    """open_it() opens a menu; then its item path[0], that submenu's path[1]... clicked. How many were."""
    if fresh:
        dbg.logs("retrolauncher: layout ctxmenu", clear=True)
    open_it()
    for level, index in enumerate(path):
        at = poll(lambda: menu_item(dbg, level, index), 6, 0.2)
        if not at:
            return level
        dbg.click(*at)
    return len(path)


def more_menu(dbg, label):
    """The item `label` (or what it begins with) of the page's menu beside Run; False when it is not in it. The menu
    leaves out what never applies to the program, so an item is found by its words (page_menu())."""
    n = count(dbg, "page menu ")
    dbg.logs("retrolauncher: layout ctxmenu", clear=True)
    dbg.click(*dbg.widget_center("run-more", TITLE))
    said = poll(lambda: last(dbg, "page menu ", n), 6, 0.2) or ""
    at = [i for i, row in enumerate(said.split("|")) if row.startswith(label)]
    if not at:
        dbg.key("0x1b")
        return False
    return pick(dbg, lambda: None, at[0], fresh=False) == 1


def open_line(dbg, name):
    """The page's line `name` ("settings" or "files") opened, if it is shut; whether it is open."""
    def state():
        ln = last(dbg, f"layout line {name} ")
        return ln and ln.split()[0]
    if state() == "shut":
        click_link(dbg, name)
    return poll(lambda: state() == "open", 6, 0.2)


def line_text(dbg, name):
    """What the page's line `name` says of what is behind it."""
    ln = last(dbg, f"layout line {name} ")
    return ln.split(" ", 1)[1] if ln and " " in ln else None


def choose_system(dbg, index):
    """All, MS-DOS or Windows 3.x (0..2) in the bar."""
    w = dbg.widgets(TITLE)["system"]
    # Not equal parts: each as wide as its word. A point well inside each.
    part = (0.08, 0.45, 0.82)[index]
    dbg.click(w["screen"]["x"] + int(w["w"] * part), w["screen"]["y"] + w["h"] // 2)


def checked(dbg, timeout=30):
    """Waits for w16's last answer: (programs, asked of w16), or None."""
    ln = poll(lambda: last(dbg, "checked "), timeout, 0.3)
    m = ln and re.match(r"(\d+) programs, (\d+) asked", ln)
    return (int(m[1]), int(m[2])) if m else None


def open_launcher(dbg, args="", timeout=30):
    """A launcher started afresh and done asking w16; its window, or None. One left open by a run that
    stopped half way is closed: it is a single-instance app, and that one would only come to the front."""
    if dbg.window(TITLE):
        dbg.close_window(TITLE)
        dbg.wait_gone(TITLE, 10)
    dbg.logs("retrolauncher:", clear=True)
    win = dbg.spawn(APP + args, TITLE)
    if win is None or checked(dbg, timeout) is None:
        return None
    dbg.settle()
    return win


def type_search(dbg, text):
    """Types `text` into the emptied search box; the `search` list line after it."""
    sx, sy = dbg.widget_center("search", TITLE)
    dbg.click(sx, sy)
    dbg.key("0x1b")
    dbg.click(sx, sy)
    n = count(dbg, "search:")
    for ch in text:
        dbg.key(ch if ch.isalnum() else hex(ord(ch)), settle=False)
    dbg.settle()
    return poll(lambda: list_line(dbg, "search", n), 6, 0.2)


def show(dbg, path, size=None):
    """The launcher on `path`'s own page (--show), the window `size` wide and high; the page (page()), or None."""
    if open_launcher(dbg, " --show " + path) is None:
        return None
    if size:
        dbg.send("gui resize %d %d" % size)
        poll(lambda: (lambda c: (c["w"], c["h"]) == size)(dbg.window(TITLE)["content"]), 6, 0.2)
        dbg.settle()
    name = path.rsplit("/", 1)[-1]
    return poll(lambda: (lambda p: p if p and p["file"] == name else None)(page(dbg)), 8, 0.2)


def open_options(dbg):
    """The menu's Tools > Options..., by its keys; the Options window, or None."""
    dbg.logs("retrolauncher options", clear=True)
    for key in ("0xf793", "T", "O"):            # F10, Tools, Options...
        dbg.key(key)
    return poll(lambda: dbg.window(TITLE + " Options"), 8, 0.2)


def off_page(dbg):
    """What of the page's controls and links sticks out of its view sideways or lies over another: [] when all is
    well. Up and down is the page's scrolling."""
    p, w = page(dbg), dbg.widgets(TITLE)
    v = w.get("page")
    if not p or not v:
        return ["no page"]
    boxes = {"link " + n: b for n, b in p["links"].items()}
    boxes.update({n: (d["x"], d["y"], d["w"], d["h"]) for n, d in w.items()
                  if n not in ("menu", "toolbar", "system", "folders", "page", "search", "winbar", "helptip") and d["w"]})
    bad = [n for n, b in boxes.items() if b[0] < v["x"] or b[0] + b[2] > v["x"] + v["w"]]
    names = sorted(boxes)
    for i, a in enumerate(names):
        for b in names[i + 1:]:
            if {"link settings", "link files"} & {a, b}:     # a whole line, its own link in it
                continue
            (ax, ay, aw, ah), (bx, by, bw, bh) = boxes[a], boxes[b]
            if ax < bx + bw and bx < ax + aw and ay < by + bh and by < ay + ah:
                bad.append(f"{a} over {b}")
    return bad
