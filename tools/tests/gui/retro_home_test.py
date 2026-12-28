#!/usr/bin/env python3
"""Retro Launcher's Home, its System tools, and adding a game.

WHAT IT CHECKS, on a folder of a game in Games, a folder in System, one in no category and the samples:
  - it opens on Home: "Last played" newest first (the records written here), the games below it, none of the system's;
    a click on a tile there opens its page, Enter opens and runs nothing, Esc comes back;
  - the gears: on a picture (its page, settings open), beside Run (open and shut), in the bar (Options); Run on a picture;
  - System tools is the last row, closed, with the folder of the category System and the samples in it; All my programs
    leaves theirs out and a search from Home finds them; opened, it is open at the next start;
  - Add game..., From a .zip: a zip of one folder with a setup in it -- the name, the game (not the setup) and Games are
    filled in; Add unpacks it to ~/DOS under its own name without the zip's folder, and its page opens; the same again
    goes to a second folder; a name with # is refused where it is typed;
  - a zip with no program in it is refused, in words, and nothing is made;
  - a zip with a setup at its top and the game in a folder below starts the game;
  - From a folder: it stays where it is and gets the name typed; the same folder again is only shown;
  - a CD image becomes a drive with the disc's own label, its row among the system tools; closing the
    launcher ejects it -- not while a DOS window runs, and not one mounted by somebody else;
  - a .zip dragged from the desktop onto the window: the window says what a drop does, and the drop asks.

  python3 tools/tests/gui/retro_home_test.py
Positive control (mutate.py): make find_system() leave g_apart 0 -- the System tools checks redden; sort find_recent()
the other way -- the order reddens; make common_top() answer 0 -- the unpacked place reddens; make rmain_pick()'s answer
be 0 in radd_open() -- "starts with" reddens; make zone_over() answer 0 -- the drop checks redden; make quick_hit() answer 0 -- the picture's two redden;
make program_runs() answer 0, or rdisc_end() return at once -- the disc checks redden.
"""

RUNNER = {
    "name": "retrohome",
    "covers": "Retro Launcher's Home and System tools, and adding a game: a .zip, a folder, a CD image, a drop",
}

import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results, poll               # noqa: E402
from retro_ui import (STATE, TITLE, W16CONF, click_row, last, list_line, open_launcher, page, pick, rows,  # noqa: E402
                      shelves, type_search, wait_rows)

FIX = "/home/user/hf"
REC = "/home/user/.local/state/win16/home_user_hf_"
ADD = "Add a game"
K_RIGHT, K_ESC, K_ENTER, K_SELALL = "0xf785", "0x1b", "0x0a", "0x01"


def types(dbg, text):
    for ch in text:
        dbg.key(hex(ord(ch)), settle=False)
    dbg.settle()


def choose(dbg, how, title, path):
    """Add game..., the menu's row `how`, and `path` typed into the chooser."""
    tb = last(dbg, "layout toolbar.button 1 ")
    x, y, w, h = (int(v) for v in tb.split())
    c = dbg.window(TITLE)["content"]
    dbg.logs("filedialog:", clear=True)
    dbg.logs("retrolauncher add: layout", clear=True)
    pick(dbg, lambda: dbg.click(c["x"] + x + w // 2, c["y"] + y + h // 2), how)
    if not dbg.wait_window(title, 10):
        return False

    def name():
        ln = dbg.logs("filedialog: layout name ", clear=False)
        return tuple(int(v) for v in ln[-1].split()[-4:]) if ln else None
    r, d = poll(name, 8, 0.2), dbg.window(title)
    if not r or not d:
        return False
    dbg.click(d["content"]["x"] + r[0] + r[2] // 2, d["content"]["y"] + r[1] + r[3] // 2)
    types(dbg, path)
    dbg.key(K_ENTER)
    dbg.wait_gone(title, 8)
    return True


ZIP, FOLDER = 1, 0
T_ZIP, T_FOLDER = "Choose the game's .zip or CD image", "Choose the game's folder"


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    port_guard.add_instance_args(ap)
    args = ap.parse_args()
    port_guard.resolve_instance(args, "retro_home_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    print("retro_home: Home, System tools and adding a game")

    def sh(cmd):
        return dbg.send("sh " + cmd)
    hello = "/usr/share/w16/dos/hello.com"
    for cmd in (f"rm -r {FIX}", f"rm {STATE}", "rm -r /home/user/DOS", "rm -r /home/user/.config/win16"):
        sh(cmd)
    # As the desktop's account: the launcher unpacks beside these.
    dirs = [FIX] + [f"{FIX}/{d}" for d in ("ONE", "TWO", "THREE", "TOOLS", "PLAIN", "zip", "zip/DARKSUN", "zip/DARKSUN/DATA")]
    for d in dirs + ["/home/user/.local/state/win16"]:
        dbg.as_user(f"mkdir -p {d}")
    for f in ("ONE/ONE.COM", "TWO/TWO.COM", "THREE/THREE.COM", "TOOLS/APPEND.COM", "TOOLS/SORT.COM", "PLAIN/GAME.COM",
              "zip/DARKSUN/DSUN.COM", "zip/DARKSUN/SETUP.COM", "zip/DARKSUN/DATA/X.DAT"):
        dbg.as_user(f"cp {hello} {FIX}/{f}")
    # Made from inside, as a person's zip is: its names start at DARKSUN/.
    dbg.as_user(f"tosh -c \"cd {FIX}/zip; zip -r ../DARKSUN.zip DARKSUN\"")
    dbg.as_user(f"tosh -c \"cd {FIX}/zip/DARKSUN/DATA; zip {FIX}/NONE.zip X.DAT\"")
    for d in ("deep", "deep/GAME"):
        dbg.as_user(f"mkdir -p {FIX}/{d}")
    dbg.as_user(f"cp {hello} {FIX}/deep/SETUP.COM")
    dbg.as_user(f"cp {hello} {FIX}/deep/GAME/REAL.COM")
    dbg.as_user(f"tosh -c \"cd {FIX}/deep; zip -r {FIX}/DEEP.zip SETUP.COM GAME\"")
    made = sh(f"ls {FIX}")
    if not res.check("the .zips are made", all(z in made for z in ("DARKSUN.zip", "NONE.zip", "DEEP.zip")), made):
        return res.finish("retro_home_test")
    dbg.write_lines(W16CONF, ["folders=5", f"folder1={FIX}/ONE", "folder1_cat=Games", f"folder2={FIX}/TWO",
                              "folder2_cat=Games", f"folder3={FIX}/THREE", f"folder4={FIX}/TOOLS", "folder4_cat=System",
                              "folder5=/usr/share/w16/dos"])
    sh(f"write {REC}ONE_ONE.COM.last 1798000000 ended")
    sh(f"write {REC}THREE_THREE.COM.last 1798200000 ended")
    sh(f"write {REC}TOOLS_SORT.COM.last 1798100000 ended")
    if not res.check("the Retro Launcher opens", open_launcher(dbg) is not None, "no window"):
        return res.finish("retro_home_test")

    def ran():
        """Home's first shelf: how many, and the program that ran last."""
        s = shelves(dbg).get("Last played")
        return s and (s["count"], s["first"])

    # --- Home ---------------------------------------------------------------------------------------------------------
    base = ["All my programs", "THREE.COM", "Games/", "ONE.COM", "TWO.COM", "System/"]
    got = poll(lambda: rows(dbg) if len(rows(dbg) or []) == len(base) else None, 10, 0.3) or rows(dbg)
    res.check("the sidebar: a game in no category, Games, and System tools last and closed",
              got and got[0] == base[0] and got[2] == "Games/" and got[-1] == "System/" and len(got) == len(base), f"{got}")
    res.check("Home's first row is what ran last, newest first: THREE", ran() == (3, "THREE.COM"), f"{shelves(dbg)}")
    res.check("...and under it the games: the two in Games and the one in no category",
              (last(dbg, "layout list ") or "") == "Games, 3 programs",
              f"{last(dbg, 'layout list ')}")
    pic = shelves(dbg)["Last played"]["pic"]
    dbg.click(pic[0] + 50, pic[1] + 50)
    p = poll(lambda: page(dbg), 6, 0.2)
    res.check("a click on its first tile opens that page", p is not None and p["file"] == "THREE.COM", f"{p}")
    dbg.key(K_ESC)
    res.check("Esc comes back to Home", poll(lambda: page(dbg) is None and ran(), 6, 0.2), f"{shelves(dbg)}")

    # --- the quick settings: beside Run, on a picture, in the bar -----------------------------------------------------------
    def shown(state):
        return poll(lambda: (last(dbg, "layout line settings ") or "").startswith(state), 6, 0.2)

    def press(x, y):
        """A click of the real pointer: the buttons on a picture are there for one that rests on it."""
        dbg.warp_cursor(qmp, x, y)
        dbg.settle()
        qmp.mouse_down()
        qmp.mouse_up()
        dbg.settle()
    # From the picture's right edge: Run, then the gear, 34 across, 8 in and 7 apart.
    pic = shelves(dbg)["Last played"]["pic"]
    right, low = pic[0] + pic[2] - 8, pic[1] + pic[3] - 8 - 17
    press(right - 34 - 7 - 17, low)
    p = poll(lambda: page(dbg), 6, 0.2)
    res.check("the gear on a picture opens its page with the settings open", p is not None and p["file"] == "THREE.COM"
              and shown("open"), f"{p} {last(dbg, 'layout line settings ')}")
    dbg.click(*dbg.widget_center("run-settings", TITLE))
    res.check("the gear beside Run shuts them", shown("shut"), f"{last(dbg, 'layout line settings ')}")
    dbg.click(*dbg.widget_center("run-settings", TITLE))
    res.check("...and opens them", shown("open"), f"{last(dbg, 'layout line settings ')}")
    dbg.key(K_ESC)
    poll(ran, 6, 0.2)
    press(right - 17, low)
    res.check("Run on a picture runs it, Home still shown", dbg.wait_window("THREE.COM - DOS", 10) is not None
              and page(dbg) is None, f"{[w['title'] for w in dbg.windows()]} {page(dbg)}")
    dbg.close_window("THREE.COM - DOS")
    dbg.wait_gone("THREE.COM - DOS", 8)
    dbg.warp_cursor(qmp, 4, 4)
    tb = last(dbg, "layout toolbar.button 3 ")
    x, y, w, h = (int(v) for v in tb.split())
    c = dbg.window(TITLE)["content"]
    dbg.click(c["x"] + x + w // 2, c["y"] + y + h // 2)
    res.check("the gear in the bar opens the launcher's Options", dbg.wait_window(TITLE + " Options", 10) is not None,
              f"{[w['title'] for w in dbg.windows()]}")
    dbg.close_window(TITLE + " Options")
    dbg.wait_gone(TITLE + " Options", 8)

    line = click_row(dbg, "All my programs")
    res.check("All my programs leaves the system's out", line and line["total"] == 3, f"{line}")
    click_row(dbg, "Home")
    line = type_search(dbg, "sort")
    res.check("a search from Home finds one of the system's", line and line["shown"] == 1 and line["selected"] == "SORT.COM",
              f"{line}")
    dbg.key(K_ESC)
    line = click_row(dbg, "System/")
    res.check("System tools lists its category's folder and the samples", line and line["total"] >= 10, f"{line}")
    dbg.key(K_RIGHT)
    opened = poll(lambda: rows(dbg) if len(rows(dbg)) > len(base) else None, 6, 0.2)
    res.check("Right opens it: TOOLS and DOS samples are in it", opened and any("TOOLS" in x for x in opened)
              and "DOS samples:" in opened, f"{rows(dbg)}")
    dbg.close_window(TITLE)
    open_launcher(dbg)
    res.check("...and a second start has it open, on Home", poll(lambda: rows(dbg) == opened, 8, 0.3)
              and ran() == (3, "THREE.COM"), f"{rows(dbg)}")

    # --- a .zip ---------------------------------------------------------------------------------------------------------
    def at(name, title=ADD):
        """The middle of the Add window's control `name`: a second window's are in its layout lines."""
        ln = dbg.logs(f"retrolauncher add: layout {name} ", clear=False)
        w = dbg.window(title)
        if not ln or not w:
            return None
        x, y, bw, bh = (int(v) for v in ln[-1].split()[-4:])
        return w["content"]["x"] + x + bw // 2, w["content"]["y"] + y + bh // 2

    def dialog(title=ADD):
        return dbg.wait_window(title, 10) is not None and poll(lambda: at("add_ok", title), 6, 0.2) is not None
    ok = choose(dbg, ZIP, T_ZIP, f"{FIX}/DARKSUN.zip") and dialog()
    said = last(dbg, "add DARKSUN.zip: ")
    res.check("a .zip is looked into: its game is DSUN.COM, not the setup", ok
              and said == "3 files, 2 programs, starts DSUN.COM", f"{said}")
    if ok:
        dbg.key(K_SELALL, mods="ctrl")
        types(dbg, "Dark#Sun")
        dbg.click(*at("add_ok"))
        res.check("a name with # is refused where it is typed", dbg.window(ADD) is not None
                  and "DARKSUN" not in sh("ls /home/user/DOS"), "the window went")
        dbg.click(*at("add_name"))
        dbg.key(K_SELALL, mods="ctrl")
        types(dbg, "Dark Sun")
        dbg.click(*at("add_ok"))
        dbg.wait_gone(ADD, 15)
    p = poll(lambda: (lambda q: q if q and q["title"] == "Dark Sun" else None)(page(dbg)), 10, 0.2)
    res.check("Add unpacks it to ~/DOS/DARKSUN, the zip's own folder left out, and opens its page", p is not None
              and p["path"] == "~/DOS/DARKSUN/DSUN.COM" and "X.DAT" in sh("ls /home/user/DOS/DARKSUN/DATA"),
              f"{page(dbg)} {sh('ls /home/user/DOS/DARKSUN')}")
    conf = dbg.send("sh cat " + W16CONF)
    res.check("...in Games", "folder6_cat=Games" in conf and "folder6_name=Dark Sun" in conf, conf.strip()[-160:])
    if choose(dbg, ZIP, T_ZIP, f"{FIX}/DARKSUN.zip") and dialog():
        dbg.key(K_ENTER)
        dbg.wait_gone(ADD, 15)
    res.check("the same .zip again gets a folder of its own, by Enter alone",
              poll(lambda: "DSUN.COM" in sh("ls /home/user/DOS/DARKSUN2"), 10, 0.3), sh("ls /home/user/DOS"))

    # --- what is not a game ---------------------------------------------------------------------------------------------
    choose(dbg, ZIP, T_ZIP, f"{FIX}/NONE.zip")
    why = poll(lambda: last(dbg, "not added NONE.zip: "), 8, 0.2)
    res.check("a .zip with no program is refused, in words", why == "There is no DOS or Windows program in it."
              and dbg.window(ADD) is None and "NONE" not in sh("ls /home/user/DOS"), f"{why}")
    dbg.key(K_ENTER)

    # A setup over the folder the game is in: the game is what counts, not what comes first.
    if choose(dbg, ZIP, T_ZIP, f"{FIX}/DEEP.zip"):
        dialog()
    said = last(dbg, "add DEEP.zip: ")
    res.check("a .zip with only a setup at its top: the game below it is the one", said == "2 files, 1 programs, starts REAL.COM",
              f"{said}")
    if dbg.window(ADD):
        dbg.click(*at("add_cancel"))
        dbg.wait_gone(ADD, 8)

    # --- a folder, and a CD image -----------------------------------------------------------------------------------------
    if choose(dbg, FOLDER, T_FOLDER, f"{FIX}/PLAIN") and dialog():
        dbg.key(K_SELALL, mods="ctrl")
        types(dbg, "Plain one")
        dbg.click(*at("add_ok"))
        dbg.wait_gone(ADD, 10)
    p = poll(lambda: (lambda q: q if q and q["title"] == "Plain one" else None)(page(dbg)), 10, 0.2)
    res.check("a folder is added where it is, under the name typed", p is not None
              and p["path"] == "~/hf/PLAIN/GAME.COM", f"{page(dbg)}")
    conf = dbg.send("sh cat " + W16CONF)
    choose(dbg, FOLDER, T_FOLDER, f"{FIX}/PLAIN")
    there = poll(lambda: last(dbg, "PLAIN is there already") is not None, 8, 0.2)
    p = poll(lambda: (lambda q: q if q and q["title"] == "Plain one" else None)(page(dbg)), 6, 0.2)
    res.check("the same folder again is shown as it is: nothing asked, its name and category kept", there and p is not None
              and dbg.window(ADD) is None and dbg.send("sh cat " + W16CONF) == conf, f"{there} {page(dbg)}")
    if choose(dbg, ZIP, T_ZIP, "/usr/share/w16/dos/disc1.iso") and dialog("Add a CD"):
        dbg.click(*at("add_ok", "Add a CD"))
        dbg.wait_gone("Add a CD", 10)
    conf = poll(lambda: (lambda c: c if "cd_drives=D" in c else None)(dbg.send("sh cat " + W16CONF)), 8, 0.3) or ""
    res.check("a CD image becomes drive D:, its label the disc's own, and its row is there",
              "drive_d=/usr/share/w16/dos/disc1.iso" in conf and "label_d=" not in conf
              and poll(lambda: any(x.startswith("D: ") for x in rows(dbg)), 10, 0.3), f"{conf.strip()[-200:]} {rows(dbg)}")

    # --- dropped on the window --------------------------------------------------------------------------------------------
    dbg.as_user(f"cp {FIX}/DARKSUN.zip /home/user/Desktop/DARKSUN.zip")
    dbg.send("gui resize 960 560")
    dbg.settle()
    w = dbg.window(TITLE)
    dbg.drag_real(qmp, w["x"] + 300, w["y"] + 12, w["x"] + 300 + 300, w["y"] + 40)
    icon = poll(lambda: next((i for i in dbg.desktop()["icons"] if i["name"].startswith("DARKSUN")), None), 10, 0.3)
    w = dbg.window(TITLE)
    if res.check("the .zip has an icon on the desktop, clear of the window", icon is not None
                 and icon["x"] + icon["w"] <= w["x"], f"icon {icon} window {w['x']}"):
        dbg.warp_cursor(qmp, icon["x"] + icon["w"] // 2, icon["y"] + icon["h"] // 3)
        qmp.mouse_down()
        dbg.settle()
        c = w["content"]
        for k in range(1, 5):
            dbg.warp_cursor(qmp, icon["x"] + (c["x"] + c["w"] // 2 - icon["x"]) * k // 4, icon["y"] + (c["y"] + 300 - icon["y"]) * k // 4)
        dbg.settle()
        says = dbg.send("gui dnd")
        res.check("held over the window, it says what a drop does", "Drop to add DARKSUN.zip" in str(says), f"{says}")
        dbg.logs("retrolauncher add: layout", clear=True)
        qmp.mouse_up()
        res.check("the drop asks about it", dialog(), f"{[x['title'] for x in dbg.windows()]}")
        dbg.click(*at("add_cancel"))
        res.check("...and Cancel adds nothing", dbg.wait_gone(ADD, 8) and "DARKSUN3" not in sh("ls /home/user/DOS"),
                  sh("ls /home/user/DOS"))

    # --- closed: the disc it mounted goes, and no other -------------------------------------------------------------------
    disc = "/usr/share/w16/dos/disc1.iso"

    def closed(want):
        """The launcher closed; what it said of its discs, once it has said `want` ("" for nothing: gone is enough)."""
        dbg.logs("retrolauncher: discs", clear=True)
        dbg.close_window(TITLE)
        dbg.wait_gone(TITLE, 10)
        if not want:
            return poll(lambda: "retrolauncher" not in sh("ps"), 10, 0.2) and not dbg.logs("retrolauncher: discs", clear=False)
        return poll(lambda: any(want in x for x in dbg.logs("retrolauncher: discs", clear=False)), 10, 0.2)

    def mounted():
        return disc in sh("mount")
    res.check("the disc is mounted while the launcher is open", mounted(), sh("mount"))
    res.check("closing the launcher ejects the disc it mounted", closed("1 asked, 1 ejected") and not mounted(), sh("mount"))
    if res.check("the launcher opens again, and mounts it again", open_launcher(dbg) is not None and poll(mounted, 10, 0.2), sh("mount")):
        dos = dbg.spawn("/bin/w16 --prompt /usr/share/w16/dos", "DOS Prompt")
        res.check("closed while a DOS window runs, it leaves the disc", dos is not None and closed("0 ejected, a program runs")
                  and mounted(), sh("mount"))
        dbg.close_window("DOS Prompt")
        dbg.wait_gone("DOS Prompt", 10)
        res.check("a disc mounted before it opened is not its to eject", open_launcher(dbg) is not None and closed("")
                  and mounted(), sh("mount"))
    sh("umount /media/" + next((ln.split("/media/")[1].split()[0] for ln in sh("mount").splitlines() if disc in ln), "none"))
    for cmd in (f"rm -r {FIX}", "rm -r /home/user/DOS", "rm /home/user/Desktop/DARKSUN.zip", f"rm {W16CONF}", f"rm {STATE}"):
        sh(cmd)
    dbg.close()
    return res.finish("retro_home_test")


if __name__ == "__main__":
    sys.exit(main())
