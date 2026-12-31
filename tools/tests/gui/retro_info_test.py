#!/usr/bin/env python3
"""Retro Launcher's game information: the download offered on Home, a game's page, "Not this game?", and taking it away.

NOTHING LEAVES THIS MACHINE: `gameinfo_from=` points the launcher at a server this tool runs on loopback, with a small
LaunchBox database of its own (every shape the real one has: other names, entities, other systems, a picture list after
the games) and pictures of plain colours.

WHAT IT CHECKS, on a folder of hello.com copies named like games:
  - the card asks, and nothing is fetched until it is answered; Not now is kept, and the menu brings the card back;
  - a server's 404 and a damaged .zip are said in the card, and keep nothing; Cancel stops a download that stands still;
  - after a download: the page's year, maker, genre, stars (by pixels), facts, box and title screen (their colours), the
    description with More, copied with its entities read; a never-run game's tile has the title screen, and a picture of
    the program's own goes before it;
  - only games' files are asked for, and none for a program outside the category Games that is called like one;
  - a program its version information calls Microsoft's is Microsoft's game of that name, and no other called like it;
  - Find this game... finds one by a part of its name; Not this game? > No information takes the card away, for good;
  - nothing on the page sticks out or overlaps, wide or narrow; Remove game information leaves no file.
The names' rules and the database's reading are tools/hostchecks/gameinfo_hostcheck.py's.

  python3 tools/tests/gui/retro_info_test.py [--shots DIR]
Positive control (mutate.py): pass 1 for `look & 1` in info_of() -- the program outside Games gets a
card; pass "" for str(p->company) there -- Microsoft's two redden; make rinfo_picture() answer 0 -- the box and the title screen go; drop the CRC test in uzip.c's unpack() -- the
damaged .zip is kept.
"""

RUNNER = {
    "name": "retroinfo",
    "covers": "Retro Launcher's game information: download card, About card, pictures, choosing the game, removing it",
}

import argparse
import http.server
import io
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import zipfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results, poll               # noqa: E402
from retro_ui import (STATE, TITLE, W16CONF, click_link, click_row, count, last, more_menu, off_page, open_launcher,  # noqa: E402
                      page)

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../..")
FIX = "/home/user/infofix"
KEPT = "/home/user/.local/share/gameinfo"
ASK = "Which game is this?"
RED, GREEN, BLUE = (200, 30, 40), (20, 160, 60), (30, 60, 200)
ABOUT = ("Aliens & \"friends\" have landed in Los Angeles, and it is up to one man to show them the door. " * 8).strip()

SHORT = 'Guybrush & "friends" <look> for it.'


def database(how=zipfile.ZIP_DEFLATED):
    """Metadata.zip: the real one's shape, small."""
    def rec(kind, **f):
        esc = lambda s: str(s).replace("&", "&amp;").replace("<", "&lt;").replace('"', "&quot;")
        return f"  <{kind}>\n" + "".join(f"    <{k}>{esc(v)}</{k}>\n" if v != "" else f"    <{k} />\n" for k, v in f.items()) + f"  </{kind}>\n"
    x = ['<?xml version="1.0" standalone="yes"?>\n<LaunchBox>\n']
    x.append(rec("Game", Name="Duke Nukem 3D", ReleaseYear=1996, Overview=ABOUT, MaxPlayers=8, ReleaseDate="1996-01-29", DatabaseID=11,
                 CommunityRating=4.42, Platform="MS-DOS", CommunityRatingCount=176, Genres="Shooter; Action",
                 Developer="3D Realms", Publisher="GT Interactive"))
    x.append(rec("Game", Name="Duke Nukem 3D", DatabaseID=12, CommunityRating=5, Platform="Sega Saturn", CommunityRatingCount=900, Genres=""))
    x.append(rec("Game", Name="The Secret of Monkey Island", ReleaseYear=1990, Overview=SHORT, DatabaseID=13, Platform="MS-DOS", Genres="Adventure",
                 Developer="Lucasfilm Games", Publisher=""))
    x.append(rec("Game", Name="Norton Commander Quest", ReleaseYear=1988, DatabaseID=14, Platform="MS-DOS", Genres="Puzzle", Developer="Nobody"))
    # Windows' own programs and what has a like name: only Microsoft's own is Patience, and nothing is Timepiece.
    x.append(rec("Game", Name="Grand Book of Games: Patience", ReleaseYear=1990, DatabaseID=15, Platform="MS-DOS", CommunityRatingCount=9, Developer="Nobody"))
    x.append(rec("Game", Name="Microsoft Patience", ReleaseYear=1991, DatabaseID=16, Platform="Windows 3.X", Developer="Microsoft"))
    x.append(rec("Game", Name="Animated Timepiece", ReleaseYear=1994, DatabaseID=17, Platform="MS-DOS", Developer="Nobody"))
    x.append(rec("GameAlternateName", AlternateName="Monkey Island 1", DatabaseID=13, Region=""))
    pics = [(12, "saturn.png", "Box - Front"), (11, "duke-back.png", "Box - Back"), (11, "duke-de.png", "Box - Front", "Germany"),
            (11, "duke-box.jpg", "Box - Front", "North America"), (11, "duke-play.png", "Screenshot - Gameplay"),
            (11, "duke-title.png", "Screenshot - Game Title"), (13, "monkey-play.png", "Screenshot - Gameplay"),
            (14, "../../etc/passwd", "Box - Front"), (14, "norton-title.png", "Screenshot - Game Title")]
    for p in pics:
        x.append(rec("GameImage", DatabaseID=p[0], FileName=p[1], Type=p[2], Region=p[3] if len(p) > 3 else "", CRC32=1))
    x.append("</LaunchBox>\n")
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w", how) as z:
        z.writestr("Metadata.xml", "".join(x))
        z.writestr("Files.xml", "<LaunchBox />")
    return b.getvalue()


def picture(name):
    from PIL import Image
    colour, size = {"duke-box.jpg": (RED, (600, 800)), "duke-title.png": (GREEN, (320, 200)),
                    "monkey-play.png": (BLUE, (320, 200)), "norton-title.png": (BLUE, (320, 200))}[name]
    b = io.BytesIO()
    Image.new("RGB", size, colour).save(b, "JPEG" if name.endswith("jpg") else "PNG")
    return b.getvalue()


def by_microsoft():
    """A Windows program whose version information says Microsoft made it: the hello sample with that one line more."""
    samples = os.path.join(ROOT, "userland/utils/w16/samples")
    with open(os.path.join(samples, "hello.asm"), encoding="utf-8") as fh:
        src = ';w16: verstring CompanyName "Microsoft Corporation"\n' + fh.read()
    with tempfile.TemporaryDirectory() as tmp:
        asm, exe = os.path.join(tmp, "hello.asm"), os.path.join(tmp, "hello.exe")
        with open(asm, "w", encoding="utf-8") as fh:
            fh.write(src)
        shutil.copy(os.path.join(samples, "ne16.inc"), tmp)       # looked for beside the source
        subprocess.run([sys.executable, toolpath.tool("gen_ne.py"), asm, "-o", exe], check=True)
        with open(exe, "rb") as fh:
            return fh.read()


class Server:
    """how: "ok", "missing" (404), "unsized" (no Content-Length), "damaged" (one letter of it another: only its CRC says so) or "stalls" (half of it, then silence)."""
    def __init__(self):
        self.how, self.hits, self.go = "ok", [], threading.Event()
        me, data, stored, program = self, database(), database(zipfile.ZIP_STORED), by_microsoft()

        class H(http.server.BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def do_GET(self):
                name = self.path.lstrip("/")
                if name != "program.exe":                # the test's own errand
                    me.hits.append(name)
                if name == "Metadata.zip" and me.how != "missing":
                    body = bytearray(stored if me.how == "damaged" else data)
                    if me.how == "damaged":
                        body[body.find(b"Duke")] = ord("L")
                    self.send_response(200)
                    if me.how != "unsized":
                        self.send_header("Content-Length", str(len(body)))
                    self.end_headers()
                    if me.how == "stalls":
                        self.wfile.write(body[:len(body) // 2])
                        self.wfile.flush()
                        me.go.wait(60)
                        return
                    self.wfile.write(body)
                    return
                try:
                    body = program if name == "program.exe" else picture(name) if name != "Metadata.zip" else None
                except KeyError:
                    body = None
                self.send_response(200 if body else 404)
                self.send_header("Content-Length", str(len(body or b"")))
                self.end_headers()
                self.wfile.write(body or b"")

        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.httpd.daemon_threads = True
        self.port = self.httpd.server_address[1]
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()


def near(a, b, by=40):
    return all(abs(x - y) <= by for x, y in zip(a, b))


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--shots", default=os.environ.get("RETROINFO_SHOTS"), help="keep a screenshot of each step in this folder")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "retro_info_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    from PIL import Image
    srv = Server()
    print("retro_info: what LaunchBox's database says of the games")
    games = [("DUKE3D", "Duke Nukem 3D", "Games/Shooters"), ("MONKEY", "Monkey Island", "Games"), ("NC", "Norton Commander Quest", "Applications")]
    windows = [("PAT", "Patience"), ("TIMEP", "Timepiece")]      # by_microsoft()'s
    dbg.send(f"sh rm -r {KEPT}")
    dbg.send(f"sh rm {STATE}")
    dbg.as_user(f"mkdir -p {FIX}")
    conf = [f"folders={len(games) + len(windows)}"]
    for i, (d, name, cat) in enumerate(games, 1):
        dbg.as_user(f"mkdir -p {FIX}/{d}")
        dbg.as_user(f"cp /usr/share/w16/dos/hello.com {FIX}/{d}/{d}.COM")
        conf += [f"folder{i}={FIX}/{d}", f"folder{i}_name={name}", f"folder{i}_cat={cat}"]
    for i, (d, name) in enumerate(windows, len(games) + 1):
        dbg.as_user(f"mkdir -p {FIX}/{d}")
        dbg.as_user(f"wget -O {FIX}/{d}/{d}.EXE http://10.0.2.2:{srv.port}/program.exe")
        conf += [f"folder{i}={FIX}/{d}", f"folder{i}_name={name}", f"folder{i}_cat=Games"]
    dbg.write_lines(W16CONF, conf)
    dbg.write_lines(STATE, [f"gameinfo_from=http://10.0.2.2:{srv.port}"])
    shots = [0]

    def shot(name):
        dbg.warp_cursor(qmp, 2, 2)
        dbg.settle()
        shots[0] += 1
        path = os.path.join(args.shots or os.environ.get("TMPDIR", "/tmp"), f"retroinfo_{os.getpid()}_{shots[0]}_{name}.png")
        qmp.screenshot(path)
        im = Image.open(path).convert("RGB")
        if not args.shots:
            os.unlink(path)
        return im

    def card():
        """What the card on Home is: "ask", "busy", "failed: WHY", "off"."""
        return last(dbg, "information card ")

    def press(button, settle=True):
        ln = last(dbg, f"layout information.button {button} ")
        c = dbg.window(TITLE)["content"]
        x, y, w, h = (int(v) for v in ln.split()[:4])
        dbg.click(c["x"] + x + w // 2, c["y"] + y + h // 2, **({} if settle else {"settle": False}))

    def at(name):
        """The middle of the picker's control `name`, on the screen."""
        c = dbg.window(ASK)["content"]
        ln = poll(lambda: dbg.logs(f"retrolauncher game: layout {name} ", clear=False), 6, 0.2)
        x, y, w, h = (int(v) for v in ln[-1].split()[-4:])
        return c["x"] + x + w // 2, c["y"] + y + h // 2

    def tools_menu(letter):
        for key in ("0xf793", "T", letter):     # F10, Tools, the item
            dbg.key(key)

    def kept():
        return "games" in dbg.send(f"sh ls {KEPT}").split()

    def about():
        """The About card as last drawn, after the page: {box, rated, facts} or None."""
        dbg.settle()
        lines = [ln.split("retrolauncher: layout ", 1)[1] for ln in dbg.logs("retrolauncher: layout ", clear=False)]
        at = max((i for i, ln in enumerate(lines) if ln.startswith("page ")), default=-1)
        end = next((i for i in range(at + 1, len(lines)) if lines[i].startswith("scroll ")), len(lines))
        own = [ln for ln in lines[at:end] if ln.startswith(("about open", "about shut"))]
        if at < 0 or not own:
            return None
        w = own[0].split()
        return dict(open=w[1] == "open", box=(int(w[3]), int(w[4])), rated=own[0].split("rated ")[1],
                    facts=dict(ln[5:].split(": ", 1) for ln in lines[at:end] if ln.startswith("fact ")))

    # --- asked, and answered no ---------------------------------------------------------------------------------------
    if not res.check("the Retro Launcher opens", open_launcher(dbg) is not None, "no window"):
        return res.finish("retro_info_test")
    dbg.send("gui maximize")
    res.check("Home offers the information", card() == "ask" and "information" in dbg.widgets(TITLE), f"{card()}")
    click_row(dbg, "Duke Nukem 3D")
    res.check("...and nothing is fetched, or said on a page, before it is answered", not srv.hits and about() is None, f"{srv.hits} {about()}")
    click_row(dbg, "Home")
    shot("ask")
    press(1)
    res.check("Not now puts the card away", card() == "off" and "information" not in dbg.widgets(TITLE), f"{card()}")
    open_launcher(dbg)
    dbg.send("gui maximize")
    res.check("...for good", card() == "off", f"{card()}")
    click_row(dbg, "Monkey Island")
    tools_menu("D")
    res.check("Tools > Download game information... brings it back, on Home", poll(lambda: card() == "ask", 5) and page(dbg) is None, f"{card()}")

    # --- what can go wrong --------------------------------------------------------------------------------------------
    dbg.settle()
    srv.how = "missing"
    press(0)
    poll(lambda: card().startswith("failed"), 20)
    res.check("a server without it: the card says so", card() == "failed: the server answered 404", card())
    shot("failed")
    srv.how = "damaged"
    press(0)
    n = count(dbg, "information card failed")
    ok = poll(lambda: count(dbg, "information card failed") > 1, 20)
    res.check("a damaged .zip is refused, and nothing is kept", ok and "Metadata.xml" in card() and not kept(), f"{card()}, {n} failed")
    srv.how = "stalls"
    dbg.settle()
    press(0, settle=False)
    poll(lambda: card() == "busy" and srv.hits.count("Metadata.zip") == 3, 10)
    press(0, settle=False)
    ok = poll(lambda: card() == "ask", 15)
    srv.go.set()
    left = dbg.send(f"sh ls {KEPT}")
    res.check("Cancel stops a download that stands still; nothing is left of it", ok and "Metadata" not in left, f"{card()}, {left!r}")

    # --- downloaded ---------------------------------------------------------------------------------------------------
    srv.how = "ok"
    dbg.settle()
    press(0)
    ok = poll(lambda: last(dbg, "game information ") == "6 games", 30)
    res.check("the MS-DOS games are kept, the Saturn's not", ok, f"{last(dbg, 'game information ')}")
    poll(lambda: last(dbg, "pictures seen ") == "2", 20)
    res.check("...the card is gone", card() == "off" and "information" not in dbg.widgets(TITLE), card())
    im = shot("home")
    g = dbg.widgets(TITLE)["programs"]
    box = im.crop((g["screen"]["x"], g["screen"]["y"], g["screen"]["x"] + g["w"], g["screen"]["y"] + g["h"]))
    px = list(box.get_flattened_data())
    greens, blues = sum(near(p, GREEN, 12) for p in px), sum(near(p, BLUE, 12) for p in px)
    res.check("games never run have their title screen, or one being played, as their tile", greens > 5000 and blues > 5000,
              f"{greens} green, {blues} blue")
    res.check("only those games' files were asked for", sorted(set(srv.hits) - {"Metadata.zip"}) == ["duke-title.png", "monkey-play.png"], f"{srv.hits}")

    click_row(dbg, "Duke Nukem 3D")
    poll(lambda: (about() or {}).get("box", (0, 0))[0] > 0, 15)
    a, p = about() or {}, page(dbg)
    res.check("a game's page: year, maker and genre", p["meta"].startswith("1996 \u00b7 3D Realms \u00b7 Shooter \u00b7 never run"), p["meta"])
    res.check("...how it is rated", a.get("rated") == "4.4, 176 ratings, LaunchBox", f"{a}")
    res.check("...the facts", a.get("facts") == {"Released": "29 January 1996", "Developer": "3D Realms", "Publisher": "GT Interactive",
              "Genre": "Shooter, Action", "Players": "Up to 8"}, f"{a.get('facts')}")
    im = shot("page")
    c, w = dbg.window(TITLE)["content"], dbg.widgets(TITLE)
    t = w["about"]
    bw, bh = a["box"]
    left_of = im.getpixel((t["screen"]["x"] - 22 - bw // 2, t["screen"]["y"] + bh // 2))
    sx, sy, sw, sh = (int(v) for v in last(dbg, "layout shot ").split()[:4])
    res.check("...its box, whole, and the title screen", near(left_of, RED) and near(im.getpixel((c["x"] + sx + sw // 2, c["y"] + sy + sh // 2)), GREEN)
              and abs(bw * 4 - bh * 3) <= 4 and "duke-box.jpg" in srv.hits, f"box {left_of} {bw}x{bh}")
    band = im.crop((c["x"] + sx + sw, c["y"] + sy, c["x"] + c["w"], c["y"] + sy + sh))
    gold = [x for i, q in enumerate(band.get_flattened_data()) if near(q, (0xF5, 0xB9, 0x4A), 12) for x in [i % band.width]]
    gaps = sum(1 for u, v in zip(sorted(set(gold)), sorted(set(gold))[1:]) if v - u > 1)
    res.check("...its stars, the fifth in part", len(gold) > 200 and gaps == 4, f"{len(gold)} gold pixels, {gaps} gaps")

    short = t["h"]
    click_link(dbg, "more")
    dbg.settle()
    res.check("More opens the whole description", dbg.widgets(TITLE)["about"]["h"] > short and about()["open"], f"{short} -> {dbg.widgets(TITLE)['about']['h']}")
    shot("more")
    res.check("nothing on the page sticks out or lies over another", off_page(dbg) == [], f"{off_page(dbg)}")
    dbg.send("gui restore")
    for size in ((640, 480), (900, 600)):
        dbg.send("gui resize %d %d" % size)
        dbg.settle()
        res.check(f"...nor in a window {size[0]} wide", off_page(dbg) == [], f"{off_page(dbg)}")
        shot(f"narrow{size[0]}")
    dbg.send("gui maximize")
    dbg.settle()

    # --- which game it is ---------------------------------------------------------------------------------------------
    click_row(dbg, "Monkey Island")
    a = about()
    res.check("a game with little known of it says that little", a and a["rated"] == "-, -" and not a["open"] and a["facts"].get("Released") == "1990", f"{a}")
    x, y = dbg.widget_center("about", TITLE)
    dbg.click(x, y)
    dbg.key("0x01")
    dbg.key("0x03", mods="ctrl")
    dbg.settle()
    # Pasted where text can be read back: the picker's box, whose search is logged.
    click_link(dbg, "wrong")
    dbg.wait_window(ASK, 8)
    dbg.settle()
    dbg.key("0x01")
    dbg.key("0x16", mods="ctrl")
    dbg.settle()
    got = last(dbg, "games called ") or ""
    res.check("the description is copied, its entities read", SHORT in got, got[:120])
    dbg.key("0x1b")
    res.check("Esc, its Cancel, closes it", dbg.wait_gone(ASK, 8), f"{[w['title'] for w in dbg.windows()]}")

    click_row(dbg, "Norton Commander Quest")
    res.check("a program outside Games is not taken for the game called like it", about() is None and "norton-title.png" not in srv.hits, f"{about()}")
    click_row(dbg, "Patience")
    a = about()
    res.check("a program that says it is Microsoft's is Microsoft's game of that name, not a better known one",
              (a or {}).get("facts", {}).get("Developer") == "Microsoft", f"{a}")
    click_row(dbg, "Timepiece")
    res.check("...and none at all when Microsoft has none", page(dbg) and about() is None, f"{about()}")
    click_row(dbg, "Norton Commander Quest")
    ok = more_menu(dbg, "Find this game...") and dbg.wait_window(ASK, 8) is not None
    if res.check("Find this game..., in the menu beside Run, asks", ok, "no window"):
        dbg.settle()
        shot("find")
        dbg.key("0x01")
        for ch in "monk is":
            dbg.key(hex(ord(ch)), settle=False)
        dbg.settle()
        res.check("...and finds one as its name is typed", last(dbg, "games called ") == '"monk is": 1, first The Secret of Monkey Island',
                  f"{last(dbg, 'games called ')}")
        dbg.key("0x0a")
        dbg.wait_gone(ASK, 8)
        dbg.settle()
        res.check("...Enter uses it", (about() or {}).get("facts", {}).get("Developer") == "Lucasfilm Games", f"{about()}")
    click_row(dbg, "Duke Nukem 3D")
    click_link(dbg, "wrong")
    if res.check("Not this game? asks too", dbg.wait_window(ASK, 8) is not None, "no window"):
        dbg.settle()
        shot("wrong")
        dbg.click(*at("game_none"))
        dbg.wait_gone(ASK, 8)
    res.check("No information: the card goes, and its picture", about() is None and last(dbg, "layout shot ", 10**6) is None, f"{about()}")
    open_launcher(dbg)
    dbg.send("gui maximize")
    click_row(dbg, "Duke Nukem 3D")
    res.check("...kept", about() is None, f"{about()}")
    click_row(dbg, "Norton Commander Quest")
    res.check("...as the chosen one is", (about() or {}).get("facts", {}).get("Developer") == "Lucasfilm Games", f"{about()}")

    # --- the program's own picture first ------------------------------------------------------------------------------
    click_row(dbg, "Monkey Island")
    rec = f"/home/user/.local/state/win16/{FIX[1:].replace('/', '_')}_MONKEY_MONKEY.COM"
    dbg.as_user("mkdir -p /home/user/.local/state/win16")
    dbg.as_user(f"cp {KEPT}/pictures/11-shot.qoi /tmp/infofix.qoi")   # in two: a line to the console has a length
    dbg.as_user(f"cp /tmp/infofix.qoi {rec}.title.qoi")
    dbg.write_lines(f"{rec}.last", ["1700000000 ended"])
    open_launcher(dbg)
    dbg.send("gui maximize")
    click_row(dbg, "Monkey Island")
    im = shot("own")
    c = dbg.window(TITLE)["content"]
    sx, sy, sw, sh = (int(v) for v in last(dbg, "layout shot ").split()[:4])
    at = im.getpixel((c["x"] + sx + sw // 2, c["y"] + sy + sh // 2))
    res.check("a picture of the program's own goes before the fetched one", near(at, GREEN), f"{at}")

    # --- taken away ---------------------------------------------------------------------------------------------------
    tools_menu("R")
    ok = poll(lambda: card() == "ask", 10)
    dbg.settle()
    res.check("Tools > Remove game information leaves no file, and offers it again", ok and not kept() and about() is None
              and "pictures" not in dbg.send(f"sh ls {KEPT}"), f"{card()} {about()}")

    # Asked for again and removed at once, a download after it: in that order, or the new list would go.
    click_row(dbg, "Home")
    srv.how = "unsized"
    press(0)
    poll(lambda: last(dbg, "game information ") == "6 games", 30)
    tools_menu("R")
    tools_menu("D")
    n = count(dbg, "game information ")
    dbg.settle()
    press(0)
    ok = poll(lambda: count(dbg, "game information ") > n and card() == "off", 30)
    dbg.settle()
    res.check("a download asked for right after a removal is there in the end", ok and kept(), f"{card()}, {last(dbg, 'game information ')}")

    dbg.close_window(TITLE)
    for cmd in (f"rm -r {FIX}", f"rm {W16CONF}", f"rm {STATE}", f"rm {rec}.last", f"rm {rec}.title.qoi", "rm /tmp/infofix.qoi"):
        dbg.send("sh " + cmd)
    dbg.close()
    return res.finish("retro_info_test")


if __name__ == "__main__":
    sys.exit(main())
