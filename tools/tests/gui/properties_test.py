#!/usr/bin/env python3
"""Properties: the facts it shows, the cards it opens, and the edits it makes.

WHAT IT CHECKS, and what a broken version would still pass:

  - it opens on a picture and REPORTS its facts (`properties: row ...`),
    and the band is DRAWN: it is dark, the page below it light, and the
    picture area is not flat -- a window that logged rows and painted a
    blank band passes every log check; all of it fits, nothing to scroll;
  - Permissions opens in place (the window reports it open, the boxes get a
    place) and the window GROWS by it, whole on the screen;
  - clearing Others > Read changes the file's mode as `stat` -- an
    independent reader -- sees it;
  - Permissions names the owner and group: "User (you)" on the desktop
    account's own file, "root" on /etc/passwd -- whose boxes are GREYED
    (the checked Owner > Read box not filled in the accent, as it is on
    the account's own file), since chmod would refuse;
  - Compute SHA-256 yields the digest `sum -a sha256` prints for the file;
  - choosing another app under Opens with writes /home/user/.config/mimeapps.conf;
  - a click on the name makes it a field; Esc leaves it as it was; a new
    name and Enter renames the file (`ls` sees it) and the title follows,
    and a second Enter opens nothing;
  - on a window too short for it, Page Down reaches the last card and F2
    comes back up to the name;
  - a folder's Contains settles on the true recursive count, and "What takes
    the space" on what `du` says of each of its folders, a tree of ninety
    folders in a row counted whole; a row opens that folder's Properties.

Geometry is the app's own report (`properties: layout ...` and
`properties: section ...`), never re-derived here.
"""

ACCENT_BLUE = lambda px: px[2] > px[0] + 40   # utheme's accent (70,110,160): a live checked box


def box_px(qmp, tmp, win, rect):
    """How many pixels in the accent across a checkbox's box (its first
    h pixels, at mid-height) -- a live checked box is filled with it."""
    from PIL import Image
    shot = os.path.join(tmp, f"props_box_{os.getpid()}.png")
    qmp.screenshot(shot)
    c = win["content"]
    x, y, w, h = rect[:4]
    im = Image.open(shot).convert("RGB")
    return sum(ACCENT_BLUE(im.getpixel((c["x"] + x + dx, c["y"] + y + h // 2))) for dx in range(h + 2))


RUNNER = {
    "covers": "Properties: hero by pixel, sections, chmod/rename/opens-with/SHA-256 checked outside the app",
}

import os
import tempfile
import re
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard  # noqa: E402
from harness import Results  # noqa: E402

PROPS = "/bin/wm/apps/properties"
PIC = "/var/tmp/props_test.jpg"
NEW = "props_renamed.jpg"
DIR = "/var/tmp/props_dir"
K_DOWN, K_ENTER, K_SELALL, K_ESC = "0xf781", "0x0a", "0x01", "0x1b"
K_PGUP, K_PGDN, K_F2 = "0xf782", "0xf783", "0xf789"

_res = Results()
check = _res.check


class Layout:
    def __init__(self):
        self.rect, self.sec, self.rows, self.share, self.space = {}, {}, {}, {}, {}

    def read(self, dbg):
        for line in dbg.logs("properties:", clear=True):
            m = re.search(r"properties: layout (\S+) (-?\d+) (-?\d+) (\d+) (\d+)$", line)
            if m:
                # Each frame reports what is shown; `info` comes first, so
                # it starts a fresh picture -- a hidden control or a header
                # scrolled away must not linger at its old place.
                if m.group(1) == "info":
                    self.rect, self.sec, self.share = {}, {}, {}
                self.rect[m.group(1)] = tuple(int(v) for v in m.groups()[1:])
            m = re.search(r"properties: section (.+?) (\d+) (\d+) (\d+) (\d+) (\d)$", line)
            if m:
                self.sec[m.group(1)] = tuple(int(v) for v in m.groups()[1:])
            m = re.search(r"properties: heading (\d+) (\d+) (\d+) (\d+)$", line)
            if m:
                self.rect["heading"] = tuple(int(v) for v in m.groups())
            m = re.search(r"properties: share (.+) (\d+) (\d+) (\d+) (\d+)$", line)
            if m:
                self.share[m.group(1)] = tuple(int(v) for v in m.groups()[1:])
            m = re.search(r"properties: space (.+) (\d+)$", line)
            if m:
                self.space[m.group(1)] = int(m.group(2))
            m = re.search(r"properties: row ([^=]+)=(.*)$", line)
            if m:
                self.rows[m.group(1)] = m.group(2).strip()
        return self


def wait(dbg, lay, ok, timeout=6.0):
    deadline = time.time() + timeout
    lay.read(dbg)
    while not ok(lay) and time.time() < deadline:
        time.sleep(0.2)
        lay.read(dbg)
    return lay


def window(dbg, part):
    wins = [w for w in dbg.windows() if part in w["title"] and "Properties" in w["title"]]
    return wins[-1] if wins else None


def click(dbg, win, rect, dx=None):
    c = win["content"]
    x, y, w, h = rect[:4]
    dbg.send("gui click %d %d" % (c["x"] + x + (w // 2 if dx is None else dx), c["y"] + y + h // 2))
    dbg.settle(0.6)


def toggle(dbg, win, lay, title, want_open):
    s = lay.sec.get(title)
    if not s or s[4] == want_open:
        return lay
    click(dbg, win, s, dx=40)
    return wait(dbg, lay, lambda l: l.sec.get(title, (0, 0, 0, 0, -1))[4] == want_open)


def close_all(dbg):
    for w in sorted(dbg.windows(), key=lambda w: -w["z"]):
        if "Properties" in w["title"]:
            dbg.send(f"gui close {w['z']}")
            time.sleep(0.3)


def main():
    import argparse
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--tmp", default=tempfile.gettempdir())
    args = ap.parse_args()
    port_guard.resolve_instance(args, "properties_test")

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    print("properties (media/ufileinfo.h, ui/uui_fileinfo.h)")
    close_all(dbg)
    dbg.send(f"sh rm {PIC}")
    dbg.send(f"sh rm /var/tmp/{NEW}")
    dbg.as_user(f"cp /usr/share/wallpapers/aurora.jpg {PIC}")

    dbg.logs("properties:", clear=True)
    win = dbg.spawn(f"{PROPS} {PIC}", "props_test.jpg Properties")
    lay = wait(dbg, Layout(), lambda l: "Inode" in l.rows and "Checksum" in l.sec and "heading" in l.rect)
    if not check("Properties opens on a picture and reports its facts",
                 win and lay.rows.get("Name") == "props_test.jpg" and lay.rows.get("Type") == "JPEG image"
                 and "bytes" in lay.rows.get("Size", ""), f"rows={lay.rows}"):
        return finish()

    # DRAWN: the band is dark, the page light, the picture area not flat.
    # The thumbnail arrives from a worker, so give it a moment.
    time.sleep(1.5)
    dbg.settle(0.5)
    win = window(dbg, "props_test.jpg")
    from PIL import Image
    shot = os.path.join(args.tmp, f"props_{os.getpid()}.png")
    qmp.screenshot(shot)
    im = Image.open(shot).convert("RGB")
    c = win["content"]
    hx, hy, _, hh = lay.rect["heading"]
    band_px = im.getpixel((c["x"] + 4, c["y"] + 4))
    page_px = im.getpixel((c["x"] + 4, c["y"] + lay.sec["Checksum"][1] + 10))
    px = [im.getpixel((c["x"] + dx, c["y"] + hy + dy)) for dx in range(30, hx - 30, 6) for dy in range(-20, 40, 6)]
    spread = max(sum(p) for p in px) - min(sum(p) for p in px)
    check("the band is drawn, dark, and the page under it light", sum(band_px) < 400 and min(page_px) > 200, f"band {band_px} page {page_px}")
    check("...and the picture is in it (not flat)", spread > 30, f"brightness spread {spread}")
    foot = lay.sec["Checksum"][1] + lay.sec["Checksum"][3]
    check("a picture's facts, what opens it, Permissions and Checksum all fit, nothing to scroll",
          "opens" in lay.rect and "Permissions" in lay.sec and foot <= lay.rect["open"][1], f"{lay.sec} {lay.rect.get('open')}")

    # A card opens in place, and the window makes the room.
    was_h = c["h"]
    lay = toggle(dbg, win, lay, "Permissions", 1)
    lay = wait(dbg, lay, lambda l: "perm6" in l.rect)
    win = window(dbg, "props_test.jpg")
    c = win["content"]
    check("a click on Permissions opens it", lay.sec.get("Permissions", (0,) * 5)[4] == 1 and "perm6" in lay.rect,
          f"sec={lay.sec.get('Permissions')} perm6={lay.rect.get('perm6')}")
    screen = im.size[1]
    check("...the window grows by it, whole on the screen", c["h"] > was_h and c["y"] + c["h"] <= screen, f"{was_h} -> {c} of {screen}")
    check("Permissions names the owner: the account's own file is 'User (you)', group user",
          lay.rows.get("Owner") == "User (you)" and lay.rows.get("Group") == "user",
          f"Owner={lay.rows.get('Owner')} Group={lay.rows.get('Group')}")
    dbg.warp_cursor(qmp, 5, 5, settle=False)
    own_px = box_px(qmp, args.tmp, win, lay.rect["perm0"]) if "perm0" in lay.rect else None
    check("...and its checked Owner > Read box is live, in the accent", bool(own_px), f"{own_px} accent pixels")

    before = re.search(r"mode:\s+(\d+)", dbg.send(f"sh stat {PIC}"))
    if "perm6" in lay.rect:
        click(dbg, win, lay.rect["perm6"], dx=6)
    time.sleep(0.5)
    after = re.search(r"mode:\s+(\d+)", dbg.send(f"sh stat {PIC}"))
    b, a = (before.group(1) if before else "?"), (after.group(1) if after else "?")
    check("clearing Others > Read changes the mode (stat agrees)",
          before and after and int(b, 8) & 0o4 and not int(a, 8) & 0o4 and (int(b, 8) & ~0o4) == int(a, 8),
          f"{b} -> {a}")

    # The checksum, against sum.
    lay = toggle(dbg, win, lay, "Permissions", 0)
    lay = toggle(dbg, win, lay, "Checksum", 1)
    lay = wait(dbg, lay, lambda l: "sum" in l.rect and "compare" in l.rect)
    win = window(dbg, "props_test.jpg")
    check("opening Checksum shows its button and compare field at once",
          "sum" in lay.rect and "compare" in lay.rect, f"rects={sorted(lay.rect)}")
    want = (dbg.send(f"sh sum -a sha256 {PIC}").split() or ["?"])[0]
    # The expected sum typed BEFORE computing, as one pastes it from a site.
    if "compare" in lay.rect:
        click(dbg, win, lay.rect["compare"])
        for ch in want:
            dbg.send("gui key 0x%02x" % ord(ch))
        dbg.settle(0.5)
    if "sum" in lay.rect:
        click(dbg, win, lay.rect["sum"])
    lay = wait(dbg, lay, lambda l: "SHA-256" in l.rows and l.rows.get("Compare") == "match", 8.0)
    check("Compute SHA-256 gives the digest `sum -a sha256` prints",
          lay.rows.get("SHA-256") == want and len(want) == 64, f"got {lay.rows.get('SHA-256')} want {want}")
    check("...and a sum typed before computing is compared: match",
          lay.rows.get("Compare") == "match", f"Compare={lay.rows.get('Compare')}")
    # Still on screen once computed, with no scroll: a slot that grew on
    # Compute once took its whole contents out of view.
    lay = wait(dbg, lay, lambda l: "compare" in l.rect, 3.0)
    check("...with the compare field still shown after Compute, no scroll needed",
          "compare" in lay.rect, f"rects={sorted(lay.rect)}")

    # Opens with: the next app in the list, into /home/user/.config/mimeapps.conf.
    lay = toggle(dbg, win, lay, "Checksum", 0)
    win = window(dbg, "props_test.jpg")
    lay = wait(dbg, lay, lambda l: "opens" in l.rect)
    was_opens = lay.rows.get("Opens with")
    if "opens" in lay.rect:
        click(dbg, win, lay.rect["opens"])
        dbg.key(K_DOWN)
        dbg.key(K_ENTER)
    lay = wait(dbg, lay, lambda l: l.rows.get("Opens with") != was_opens, 4.0)
    conf = dbg.send("sh cat /home/user/.config/mimeapps.conf")
    check("choosing another app writes /home/user/.config/mimeapps.conf",
          lay.rows.get("Opens with") != was_opens and re.search(r"^\.jpg=\S+", conf, re.M) is not None,
          f"opens {was_opens} -> {lay.rows.get('Opens with')}; conf: {conf.strip()[-160:]}")
    dbg.as_user("open -s .jpg imgview")   # put the type back, in the person's file

    # Rename: the name is a field once clicked.
    def name_field():
        click(dbg, win, lay.rect["heading"], dx=20)
        return "name" in wait(dbg, lay, lambda l: "name" in l.rect, 4.0).rect
    was_field = "name" in lay.rect
    ok = name_field()
    dbg.send("gui key 0x78")
    dbg.key(K_ESC)
    lay = wait(dbg, lay, lambda l: "name" not in l.rect and "heading" in l.rect, 4.0)
    check("a click on the name makes it a field, and Esc leaves the name as it was", ok and not was_field
          and "name" not in lay.rect and "props_test.jpg" in dbg.send("sh ls /var/tmp"), f"rects={sorted(lay.rect)}")
    if name_field():
        dbg.key(K_SELALL)
        for ch in NEW:
            dbg.send("gui key 0x%02x" % ord(ch))
        dbg.key(K_ENTER)
    time.sleep(0.8)
    listing = dbg.send("sh ls /var/tmp")
    titles = [w["title"] for w in dbg.windows()]
    check("typing a name and Enter renames the file (ls agrees)",
          NEW in listing and "props_test.jpg" not in listing, listing.strip()[-200:])
    check("...and the window's title follows", f"{NEW} Properties" in titles, f"{titles}")
    n = len(dbg.logs("spawn", clear=False))
    dbg.key(K_ENTER)
    dbg.settle()
    check("...and Enter again opens nothing: the keys are on no control", [w["title"] for w in dbg.windows()] == titles
          and len(dbg.logs("spawn", clear=False)) == n,
          f"{[w['title'] for w in dbg.windows()]}")

    # Both cards open: more than a 720-line screen has room for.
    win = window(dbg, NEW)
    lay = wait(dbg, lay, lambda l: "Permissions" in l.sec)
    lay = toggle(dbg, win, lay, "Permissions", 1)
    win = window(dbg, NEW)
    for _ in range(3):
        dbg.key(K_PGDN)
    lay = wait(dbg, lay, lambda l: "Checksum" in l.sec)
    lay = toggle(dbg, win, lay, "Checksum", 1)
    win = window(dbg, NEW)
    dbg.key(K_PGUP)
    dbg.key(K_PGUP)
    top = wait(dbg, lay, lambda l: "heading" in l.rect, 4.0).rect.get("heading")
    for _ in range(3):
        dbg.key(K_PGDN)
    lay = wait(dbg, lay, lambda l: "heading" not in l.rect and "compare" in l.rect, 4.0)
    check("too tall for the screen: Page Down goes to the last card's field, Page Up to the name", top is not None
          and "compare" in lay.rect and "heading" not in lay.rect, f"top {top}, then {sorted(lay.rect)}")
    dbg.key(K_F2)
    lay = wait(dbg, lay, lambda l: "name" in l.rect, 4.0)
    check("...and F2 comes back up to the name", "name" in lay.rect, f"{sorted(lay.rect)}")
    dbg.key(K_ESC)
    close_all(dbg)
    dbg.send(f"sh rm /var/tmp/{NEW}")

    # ROOT'S FILE, opened as the desktop's account: named, and greyed.
    dbg.logs("properties:", clear=True)
    win = dbg.spawn(f"{PROPS} /etc/passwd", "passwd Properties")
    lay = wait(dbg, Layout(), lambda l: "Owner" in l.rows and "Permissions" in l.sec)
    check("root's /etc/passwd: owner root, group root",
          lay.rows.get("Owner") == "root" and lay.rows.get("Group") == "root", f"rows={lay.rows}")
    if win:
        lay = toggle(dbg, win, lay, "Permissions", 1)
        lay = wait(dbg, lay, lambda l: "perm0" in l.rect)
        dbg.warp_cursor(qmp, 5, 5, settle=False)
        root_px = box_px(qmp, args.tmp, win, lay.rect["perm0"]) if "perm0" in lay.rect else None
        check("...its boxes greyed: the checked Owner > Read box is not in the accent",
              root_px == 0 and own_px, f"{root_px} accent pixels (own file {own_px})")
    close_all(dbg)

    # A folder settles on its recursive count, and shares it out.
    # Wallpapers, not /etc files: a fresh image is not guaranteed to have
    # written its config yet, and a failed cp made an empty folder. Ninety
    # folders beside each other: a walk that held 64 lost the rest.
    for cmd in (f"mkdir {DIR}", f"mkdir {DIR}/sub", f"mkdir {DIR}/many", f"cp /usr/share/wallpapers/dusk.jpg {DIR}/a.jpg",
                f"cp /usr/share/wallpapers/tide.jpg {DIR}/sub/b.jpg"):
        dbg.send("sh " + cmd)
    dbg.write_lines("/var/tmp/props_many", [f"cd {DIR}/many", "i=0", "while [ $i -lt 90 ]; do i=$((i+1))",
                                            "mkdir d$i; echo 12345 > d$i/f; done"])
    dbg.send("sh dash /var/tmp/props_many")
    dbg.logs("properties:", clear=True)
    win = dbg.spawn(f"{PROPS} {DIR}", "props_dir Properties")
    lay = wait(dbg, Layout(), lambda l: "-" in l.space and l.share, 15.0)
    check("a folder's Contains settles on the recursive count, ninety folders in one among them",
          lay.rows.get("Contains") == "92 files, 92 folders" and lay.rows.get("Type") == "Folder" and "at least" not in lay.rows.get("Size", ""),
          f"rows={lay.rows}")

    def du(path):
        m = re.search(r"(\d+)", dbg.send(f"sh du -sb {path}"))
        return int(m.group(1)) if m else -1
    sizes = {n: du(f"{DIR}/{n}") for n in ("sub", "many")}
    check("What takes the space: each of its folders as du has it, and the rest the file beside them",
          {k: v for k, v in lay.space.items() if k != "-"} == sizes and lay.space.get("-") == du(f"{DIR}/a.jpg"), f"{lay.space} du {sizes}")
    if "sub" in lay.share:
        click(dbg, win, lay.share["sub"])
    check("a click on one opens its Properties", dbg.wait_window("sub Properties", 8) is not None, f"{lay.share}")
    close_all(dbg)
    dbg.send(f"sh rm -r {DIR}")
    dbg.send("sh rm /var/tmp/props_many")
    return finish()


def finish():
    return _res.finish("properties_test")


if __name__ == "__main__":
    sys.exit(main())
