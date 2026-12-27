#!/usr/bin/env python3
"""Retro Launcher's DOS programs: the system filter, a DOS program's page and settings, Run and the prompt.

WHAT IT CHECKS, on a fixture of four folders -- `dosonly` (a .COM, a .BAT, a .BAS), `mixed` (a Windows sample and
a DOS .EXE, told apart only by `w16 --check`), `windir` (the same two and a WIN.COM: Windows' own directory) and
`windir2` (the same, with a SYSTEM\\USER.EXE and a WFWSYS.CFG beside the WIN.COM: Windows for Workgroups itself):
  - the sidebar's rows under All, MS-DOS and Windows 3.x, from its `sidebar:` log line: a DOS program in Windows' own
    directory is its helper (C:\\WINDOWS's EMM386) and in none, and windir2's WIN.COM is Windows itself, a DOS row;
  - MS-DOS's All programs lists dosonly's three, mixed's DOS .EXE and windir2's WIN.COM;
  - windir2's WIN.COM is called "Windows for Workgroups" (`w16 --check`'s name for it), and its page's defaults are
    drive C: above its folder, HIMEM only and the Tseng ET4000 (`layout dos-defaults`);
  - the .BAS tile is drawn with QBasic's blue screen (pixels, in the list; a broken icon choice draws none);
  - a DOS program's Speed set on its page lands in ITS settings file as `dos_speed=286`, nothing else's, its
    Processor as `dos_cpu=386`, its Translate code as `jit=off`, its Mouse as
    `dos_lock=on` and its Reduce flicker as `dos_steady=off`;
  - Run starts it in a DOS window, and back in the launcher the page has a chip for what the run used ("Text" for a
    program that set no graphics mode) and says when it ran;
  - every setting has its ? (`layout help` lines), a click on one opens its bubble (pixels under it, the ? lit), a
    press on the bubble over a drop-down reaches nothing under it, and a press elsewhere, Esc or a second click on
    the ? takes it down, the page then as it was pixel for pixel;
  - Open DOS prompt here, in the menu beside Run, opens a DOS Prompt window;
  - a folder chosen stays chosen when the launcher has the focus back: C:\\WINDOWS changing while away (as the
    launcher's own `w16 --groups` changes it) reads nothing again, and the folder list changing reads it again
    with the same folder chosen (its log line and the row's pixels).

  python3 tools/tests/gui/retro_dos_test.py
Positive control (mutate.py): make find_helpers() mark no helper -- EMM386.EXE gets a row and the sidebar and list
checks redden; make it mark WIN.COM a helper again (`p->windows` not asked) -- Windows for Workgroups leaves the rows;
drop w16_prefs_program_defaults()'s call from fill_settings() -- the defaults check reddens; make prog_sys() answer
SYS_WIN for every checked program -- the MS-DOS checks redden; make on_focus() read the list again on every focus and
choose All after it (the bug, a reload's chosen folder dropped) -- the chosen-folder checks redden.
"""

RUNNER = {
    "name": "retrodos",
    "covers": "Retro Launcher's DOS programs: the system filter, a DOS program's page and settings, Run and the prompt",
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
from retro_ui import (PROG_DIR, STATE, TITLE, W16CONF, choose_system, click_link, click_row, count, in_view,  # noqa: E402
                      last, link_in_view, line_text, list_line, more_menu, open_launcher, open_line, page, row_at, rows, scroll_to, type_search, wait_rows)

FIX = "/home/user/dosfix"
K_DOWN, K_RIGHT, K_ENTER, K_ESC = "0xf781", "0xf785", "0x0d", "0x1b"


def helps(dbg):
    """The newest `layout help` lines as {caption: (x, y, side)}, window content coordinates."""
    got = {}
    for ln in dbg.logs("retrolauncher: layout help ", clear=False):
        parts = ln.split("layout help ", 1)[1].split(" ", 4)
        got[parts[4]] = tuple(int(v) for v in parts[1:4])
    return got


def help_tips(dbg, qmp, res):
    """Each setting's ?: one after every caption; a click opens its bubble under it, and a press elsewhere, Esc or
    a second click on the ? takes it down -- the page then as it was, pixel for pixel."""
    from PIL import Image, ImageChops
    want = ["Speed", "Processor", "Translate code", "Video card", "Sound card", "Second sound card", "3D card", "Memory", "Memory manager", "Opens",
            "Full screen picture", "Mouse", "Scale", "Scaled by", "Screen effect", "Drive C:", "Its CD", "As drive"]
    got = poll(lambda: (lambda h: h if all(c in h for c in want) else None)(helps(dbg)), 6, 0.3) or helps(dbg)
    res.check("a DOS program's every setting has its ?", all(c in got for c in want),
              f"missing {[c for c in want if c not in got]}")
    if "Memory manager" not in got:
        return
    win = dbg.window(TITLE)
    ox, oy = win["content"]["x"], win["content"]["y"]
    hx, hy, d = got["Memory manager"]
    qx, qy = ox + hx + d // 2, oy + hy + d // 2
    v = dbg.widgets(TITLE)["page"]
    bare = (v["screen"]["x"] + 6, v["screen"]["y"] + v["h"] // 2)   # the page's left margin: nothing to press there
    park = bare                                              # the pointer's sprite off the box compared
    box = (ox + hx - 8, oy + hy - 4, ox + win["content"]["w"] - 24, oy + hy + d + 120)   # the ?, its bubble, the rows beside

    def shot():
        dbg.warp_cursor(qmp, *park)
        dbg.settle()
        path = os.path.join(os.environ.get("TMPDIR", "/tmp"), f"retro_help_{os.getpid()}.png")
        qmp.screenshot(path)
        im = Image.open(path).convert("RGB").crop(box)
        os.unlink(path)
        return im

    def changed(a, b):
        diff = ImageChops.difference(a, b).convert("L").point(lambda v: 255 if v else 0)
        return sum(1 for v in diff.getdata() if v)

    before = shot()
    n = len(dbg.logs("retrolauncher: help ", clear=False))
    dbg.click(qx, qy)
    opened = shot()
    said = dbg.logs("retrolauncher: help ", clear=False)[n:]
    lit = opened.getpixel((hx - (box[0] - ox) + d // 2 - d // 3, hy - (box[1] - oy) + d // 2))
    res.check("a click on Memory manager's ? opens its bubble under it (the box below changes) and lights the ?",
              changed(before, opened) > 3000 and said == ["retrolauncher: help Memory manager"] and lit[2] > lit[0] + 40,
              f"{changed(before, opened)} pixels changed, said {said}, the ? {lit}")
    # A press ON the bubble where it covers a drop-down reaches nothing under it: no list, no focus ring,
    # the bubble still up -- the picture exactly as it was opened.
    bub, full = dbg.widgets(TITLE).get("helptip", {}), dbg.widgets(TITLE).get("dos-video", {})
    ix0, iy0 = max(bub.get("x", 0), full.get("x", 0)), max(bub.get("y", 0), full.get("y", 0))
    ix1 = min(bub.get("x", 0) + bub.get("w", 0), full.get("x", 0) + full.get("w", 0))
    iy1 = min(bub.get("y", 0) + bub.get("h", 0), full.get("y", 0) + full.get("h", 0))
    if res.check("the bubble reports where it is, over the Video card drop-down", ix1 > ix0 and iy1 > iy0,
                 f"bubble {bub}, drop-down {full}"):
        dbg.click(ox + (ix0 + ix1) // 2, oy + (iy0 + iy1) // 2)
        res.check("a press on the bubble over a dropdown opens nothing under it: the picture as it was",
                  changed(opened, shot()) == 0, f"{changed(opened, shot())} pixels differ")
    dbg.click(*bare)                                          # a press elsewhere: the grab drops it
    res.check("a press elsewhere takes it down: the page as it was, pixel for pixel",
              changed(before, shot()) == 0, f"{changed(before, shot())} pixels differ")
    dbg.click(qx, qy)
    dbg.key(K_ESC)
    res.check("Esc takes it down", changed(before, shot()) == 0, f"{changed(before, shot())} pixels differ")
    dbg.click(qx, qy)
    dbg.click(qx, qy)
    res.check("a second click on the ? takes it down and does not open it again", changed(before, shot()) == 0,
              f"{changed(before, shot())} pixels differ")


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "retro_dos_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    print("retro_dos: DOS programs in Retro Launcher")
    for cmd in (f"rm -r {FIX}", "rm /home/user/.local/state/win16/home_user_dosfix_dosonly_HELLO.COM.last", f"mkdir {FIX}", f"mkdir {FIX}/dosonly", f"mkdir {FIX}/mixed", f"mkdir {FIX}/windir",
                f"cp /usr/share/w16/dos/hello.com {FIX}/dosonly/HELLO.COM",
                f"cp /usr/share/w16/hello.exe {FIX}/mixed/WINHELLO.EXE",
                f"cp /usr/share/w16/dos/helloexe.exe {FIX}/mixed/DOSHELLO.EXE",
                f"cp /usr/share/w16/hello.exe {FIX}/windir/WINHELLO.EXE",
                f"cp /usr/share/w16/dos/helloexe.exe {FIX}/windir/EMM386.EXE",
                f"cp /usr/share/w16/dos/hello.com {FIX}/windir/WIN.COM",
                f"mkdir {FIX}/windir2", f"mkdir {FIX}/windir2/SYSTEM",
                f"cp /usr/share/w16/hello.exe {FIX}/windir2/WINHELLO.EXE",
                f"cp /usr/share/w16/dos/helloexe.exe {FIX}/windir2/EMM386.EXE",
                f"cp /usr/share/w16/dos/hello.com {FIX}/windir2/WIN.COM",
                f"cp /usr/share/w16/hello.exe {FIX}/windir2/SYSTEM/USER.EXE", f"rm -r {PROG_DIR}", f"rm {STATE}"):
        dbg.send("sh " + cmd)
    dbg.write_lines(f"{FIX}/dosonly/GO.BAT", ["@ECHO OFF", "ECHO hi"])
    dbg.write_lines(f"{FIX}/dosonly/X.BAS", ["PRINT 1"])
    rec = "/home/user/.local/state/win16/home_user_dosfix_dosonly_"
    # GO.BAT's last run, as w16 records one: what it used is a chip each on its page.
    dbg.as_user("mkdir -p /home/user/.local/state/win16")
    dbg.write_lines("/home/user/.local/state/win16/home_user_dosfix_dosonly_GO.BAT.last",
                    ["1798000000 ended", "exit 0", "used mode 13", "used mouse", "used sb", "used xms 512"])
    dbg.send(f"sh write {rec}X.BAS.last 1798000000 stopped by closing its window")
    dbg.write_lines(f"{FIX}/windir2/WFWSYS.CFG", ["wfw"])
    dbg.write_lines(W16CONF, ["folders=4", f"folder1={FIX}/dosonly", f"folder2={FIX}/mixed", f"folder3={FIX}/windir",
                              f"folder4={FIX}/windir2"])
    if not res.check("the Retro Launcher opens", open_launcher(dbg) is not None, "no window"):
        return res.finish("retro_dos_test")

    # --- the sidebar, by system ------------------------------------------------------------------------------------
    dosonly = ["dosonly:", "GO.BAT", "HELLO.COM", "X.BAS"]
    mine = ["All my programs"] + dosonly + ["mixed:", "DOSHELLO.EXE", "Hello"]
    res.check("All: every program of its own; Windows' own two folders are under System tools, closed",
              wait_rows(dbg, mine + ["System tools:"], 15) is not None, f"sidebar {rows(dbg)}")
    line = click_row(dbg, "System tools:")
    res.check("System tools lists theirs: a Windows sample each and WIN.COM, no helper of Windows'",
              line is not None and (line["shown"], line["total"]) == (3, 3), f"list {line}")
    dbg.key(K_RIGHT)
    tools = ["System tools:", "windir:", "Hello", "windir2:", "Hello", "Windows for Workgroups"]
    res.check("...and Right opens it", wait_rows(dbg, mine + tools) is not None, f"sidebar {rows(dbg)}")
    click_row(dbg, "dosonly:")
    n = count(dbg, "system:")
    choose_system(dbg, 2)
    line = poll(lambda: list_line(dbg, "system", n), 6, 0.2)
    res.check("Windows 3.x while dosonly is listed: its row goes, and the list is All's, not an empty one",
              line is not None and line["total"] == 1, f"list {line}")
    want = ["All my programs", "mixed:", "Hello", "System tools:", "windir:", "Hello", "windir2:", "Hello"]
    res.check("Windows 3.x: the Windows samples alone, dosonly gone", wait_rows(dbg, want) is not None,
              f"sidebar {rows(dbg)}")
    n = count(dbg, "system:")
    choose_system(dbg, 1)
    dos_rows = ["All my programs"] + dosonly + ["mixed:", "DOSHELLO.EXE", "System tools:", "windir2:", "Windows for Workgroups"]
    res.check("MS-DOS: dosonly's three, mixed's DOS program and windir2's WIN.COM, windir gone",
              wait_rows(dbg, dos_rows) is not None, f"sidebar {rows(dbg)}")
    line = poll(lambda: list_line(dbg, "system", n), 6, 0.2)
    # X.BAS was closed by its window, as most games are: an end like any other.
    p = click_row(dbg, "X.BAS")
    res.check("a program closed by its window is not one that stopped: no notice", p is not None
              and not any("stopped" in n for n in p["notices"])
              and "never run" not in p["meta"], f"{p}")
    p = click_row(dbg, "GO.BAT")
    res.check("GO.BAT's page has a chip for each thing its last run used", p is not None and p["chips"] ==
              ["VGA 320x200, 256 colours", "The mouse", "Sound Blaster (digital)", "512 KB of XMS"], f"{p}")
    res.check("...and its list has the four that are not the system's", line is not None and (line["shown"], line["total"]) == (4, 4),
              f"list {line}")

    # --- Windows itself: windir2's WIN.COM, named by w16, with Windows' defaults ----------------------------------
    p = click_row(dbg, "Windows for Workgroups")
    want = f" WIN.COM Default ({FIX})|Default (HIMEM only)|Default (Tseng ET4000)"
    got = poll(lambda: last(dbg, "layout dos-defaults") == want, 8, 0.3)
    res.check("WIN.COM's page is called Windows for Workgroups, its defaults drive C: above its folder, HIMEM only "
              "and the ET4000", got and p is not None and p["title"] == "Windows for Workgroups",
              f"page {p}, defaults {last(dbg, 'layout dos-defaults')}")
    click_row(dbg, "All my programs")                   # for the .BAS tile

    # --- the .BAS tile's icon: QBasic's blue screen ---------------------------------------------------------------
    g = dbg.widgets(TITLE)["programs"]
    from PIL import Image
    path = os.path.join(os.environ.get("TMPDIR", "/tmp"), f"retro_dos_{os.getpid()}.png")
    qmp.screenshot(path)
    shot = Image.open(path).convert("RGB")
    os.unlink(path)
    x0, y0 = g["screen"]["x"], g["screen"]["y"]
    blue = sum(1 for x in range(x0, x0 + g["w"], 2) for y in range(y0, y0 + g["h"], 2)
               if (lambda p: p[0] < 50 and p[1] < 60 and p[2] > 140)(shot.getpixel((x, y))))
    res.check("the .BAS tile is drawn with QBasic's blue screen", blue >= 20, f"{blue} blue samples in the grid")

    # --- a setting of its own --------------------------------------------------------------------------------------
    sel = type_search(dbg, "hello.com")
    res.check("the search finds HELLO.COM and selects it", sel is not None and sel["selected"] == "HELLO.COM", f"{sel}")
    p = click_row(dbg, "HELLO.COM")
    res.check("its row opens its page: MS-DOS, dosonly, never run", p is not None and p["file"] == "HELLO.COM"
              and all(t in p["meta"] for t in ("MS-DOS", "dosonly", "never run")), f"{p}")
    res.check("a program's settings are one line, shut: all at their defaults",
              line_text(dbg, "settings") == "All at their defaults" and "dos-speed" not in dbg.widgets(TITLE),
              f"{line_text(dbg, 'settings')} {sorted(dbg.widgets(TITLE))}")
    res.check("...and it opens in place", open_line(dbg, "settings") and dbg.wait_widget(TITLE, "dos-speed"),
              f"{sorted(dbg.widgets(TITLE))}")
    cx, cy = dbg.widget_center("dos-speed", TITLE)
    dbg.click(cx, cy)
    for _ in range(3):                               # Default, Auto, 8088, 286
        dbg.key(K_DOWN)
    dbg.key(K_ENTER)
    key = f"{PROG_DIR}/home_user_dosfix_dosonly_HELLO.COM.conf"
    conf = poll(lambda: (lambda t: t if "dos_speed=" in t else None)(dbg.send("sh cat " + key)), 6, 0.3) or ""
    res.check("Speed chosen on the page is HELLO.COM's own dos_speed=286", "dos_speed=286" in conf, conf.strip())
    px, py = dbg.widget_center("dos-cpu", TITLE)
    dbg.click(px, py)
    dbg.key(K_DOWN)                                  # Default, 386
    dbg.key(K_ENTER)
    conf = poll(lambda: (lambda t: t if "dos_cpu=" in t else None)(dbg.send("sh cat " + key)), 6, 0.3) or ""
    res.check("Processor: 386 chosen on the page is HELLO.COM's own dos_cpu=386", "dos_cpu=386" in conf, conf.strip())
    scroll_to(dbg, qmp, lambda: in_view(dbg, "dos-jit"))
    # All of them at once, as many on each side: the two columns' last rows end level.
    w = dbg.widgets(TITLE)
    left = [w[n] for n in ("dos-manager", "dos-sound2") if n in w]
    right = [w[n] for n in ("method", "dos-jit") if n in w]
    res.check("the settings are all there, in two columns as long as each other", len(left) == 2 and len(right) == 2
              and left[0]["y"] == right[0]["y"] and left[1]["y"] == right[1]["y"], f"{left} {right}")
    scroll_to(dbg, qmp, lambda: in_view(dbg, "dos-jit"))
    jx, jy = dbg.widget_center("dos-jit", TITLE)
    dbg.click(jx, jy)
    dbg.key(K_DOWN)                                  # Default, Off
    dbg.key(K_ENTER)
    conf = poll(lambda: (lambda t: t if "jit=" in t else None)(dbg.send("sh cat " + key)), 6, 0.3) or ""
    res.check("Translate code: Off chosen on the page is HELLO.COM's own jit=off", "jit=off" in conf, conf.strip())
    scroll_to(dbg, qmp, lambda: in_view(dbg, "dos-lock"))
    lx, ly = dbg.widget_center("dos-lock", TITLE)
    dbg.click(lx, ly)
    for _ in range(2):                               # Default, Seamless, Locked
        dbg.key(K_DOWN)
    dbg.key(K_ENTER)
    conf = poll(lambda: (lambda t: t if "dos_lock=" in t else None)(dbg.send("sh cat " + key)), 6, 0.3) or ""
    res.check("Mouse: Locked chosen on the page is HELLO.COM's own dos_lock=on", "dos_lock=on" in conf, conf.strip())
    scroll_to(dbg, qmp, lambda: in_view(dbg, "dos-steady"))
    fx, fy = dbg.widget_center("dos-steady", TITLE)
    dbg.click(fx, fy)
    for _ in range(3):                               # Default, Auto, On, Off
        dbg.key(K_DOWN)
    dbg.key(K_ENTER)
    conf = poll(lambda: (lambda t: t if "dos_steady=" in t else None)(dbg.send("sh cat " + key)), 6, 0.3) or ""
    res.check("Reduce flicker: Off chosen on the page is HELLO.COM's own dos_steady=off", "dos_steady=off" in conf, conf.strip())
    qmp.wheel("up", 40)
    dbg.settle()
    said = line_text(dbg, "settings")
    res.check("the line names what was changed, and only that", said == "You changed 5: 286 speed, 386 processor, "
              "reduce flicker off, mouse locked, translate code off", f"{said!r}")
    scroll_to(dbg, qmp, lambda: link_in_view(dbg, "files"))
    dbg.settle()
    open_line(dbg, "files")      # its drives too, for the ?s below
    v = dbg.widgets(TITLE)["page"]
    dbg.warp_cursor(qmp, v["screen"]["x"] + 6, v["screen"]["y"] + v["h"] // 2)
    qmp.wheel("up", 40)
    dbg.settle()
    scroll_to(dbg, qmp, lambda: in_view(dbg, "dos-video"))
    others = dbg.send(f"sh ls {PROG_DIR}")
    res.check("...and no other program's file was written", others.count(".conf") == 1, others.strip())
    help_tips(dbg, qmp, res)

    qmp.wheel("up", 40)
    dbg.settle()
    click_link(dbg, "defaults")
    ok = poll(lambda: line_text(dbg, "settings") == "All at their defaults", 6, 0.2)
    conf = dbg.send("sh cat " + key)
    res.check("Set all to default: the line says so and HELLO.COM's file keeps none of the five", ok
              and not any(k in conf for k in ("dos_speed", "dos_cpu", "jit", "dos_lock", "dos_steady")), conf.strip())
    # --- Run, and what it used --------------------------------------------------------------------------------------
    rx, ry = dbg.widget_center("run", TITLE)
    dbg.click(rx, ry)
    dos = dbg.wait_window("HELLO.COM - DOS")
    res.check("Run opens HELLO.COM in a DOS window", dos is not None, "no 'HELLO.COM - DOS' window")
    if dos is not None:
        record = "/home/user/.local/state/win16/home_user_dosfix_dosonly_HELLO.COM.last"
        rec = poll(lambda: (lambda t: t if "exit " in t else None)(dbg.send("sh cat " + record)), 10, 0.3)
        res.check("its run is recorded with an exit code", rec is not None, dbg.send("sh cat " + record).strip())
        dbg.close_window("HELLO.COM - DOS")     # the launcher has the focus again: its last-run record read
    used = poll(lambda: (lambda p: p if p and p["chips"] else None)(page(dbg)), 10, 0.3) or page(dbg)
    res.check("back in the launcher, its page has a chip for what the run used: Text",
              used is not None and used["chips"][:1] == ["Text"], f"{used}")
    res.check("...and says it ran today", used is not None and "never run" not in used["meta"]
              and "today" in used["meta"], f"{used}")

    # --- the prompt -------------------------------------------------------------------------------------------------
    more_menu(dbg, "Open DOS prompt")
    p = dbg.wait_window("DOS Prompt")
    res.check("Open DOS prompt here opens a DOS Prompt", p is not None, "no 'DOS Prompt' window")
    if p is not None:
        dbg.close_window("DOS Prompt")

    # --- a chosen folder stays chosen when the launcher has the focus again ------------------------------------------
    # C:\\WINDOWS changes while another window has the focus, as the launcher's own `w16 --groups` changes it; then
    # the folder list itself does.
    type_search(dbg, "")
    dbg.key(K_ESC)
    wait_rows(dbg, dos_rows)
    line = click_row(dbg, "dosonly:")
    res.check("dosonly chosen: its three programs", line is not None and line["total"] == 3, f"list {line}")

    def rows_seen():
        """The ground beside All programs' name and beside dosonly's: (unchosen, chosen) when dosonly is the choice."""
        from PIL import Image
        tmp = os.path.join(os.environ.get("TMPDIR", "/tmp"), f"retro_dos_rows_{os.getpid()}.png")
        dbg.warp_cursor(qmp, 2, 2)                   # no row hovered
        qmp.screenshot(tmp)
        shot = Image.open(tmp).convert("RGB")
        os.unlink(tmp)
        return tuple(shot.getpixel((x + 50, y)) for x, y in (row_at(dbg, "All my programs"), row_at(dbg, "dosonly:")))

    chosen = rows_seen()
    res.check("...and its row is drawn chosen, All programs' not", chosen[0] != chosen[1], f"rows {chosen}")

    def away_and_back(what):
        if dbg.spawn("/bin/wm/apps/calculator", "Calculator") is None:
            return res.check(f"{what}: another window takes the focus", False, "no Calculator")
        return dbg.close_window("Calculator")

    again = len(dbg.logs("retrolauncher: folders read again", clear=False))
    windir_made = "no such file" in dbg.send("sh ls /home/user/Win16/WINDOWS")
    for cmd in ("mkdir /home/user/Win16", "mkdir /home/user/Win16/WINDOWS", "touch /home/user/Win16/WINDOWS/RL99.GRP"):
        dbg.send("sh " + cmd)
    away_and_back("C:\\WINDOWS changed")
    dbg.settle()
    res.check("C:\\WINDOWS changed while away: the list is not read again",
              len(dbg.logs("retrolauncher: folders read again", clear=False)) == again,
              dbg.logs("retrolauncher: folders read again", clear=False)[again:])
    res.check("...and dosonly is still the choice", rows_seen() == chosen, f"rows {rows_seen()}, were {chosen}")

    dbg.send(f"sh mkdir {FIX}/more")
    dbg.send(f"sh cp /usr/share/w16/dos/hello.com {FIX}/more/MORE.COM")
    dbg.write_lines(W16CONF, ["folders=5", f"folder1={FIX}/dosonly", f"folder2={FIX}/mixed", f"folder3={FIX}/windir",
                              f"folder4={FIX}/windir2", f"folder5={FIX}/more"])
    away_and_back("a folder added")
    got = poll(lambda: dbg.logs("retrolauncher: folders read again", clear=False)[again:] or None, 10, 0.3)
    res.check("a folder added while away: the list is read again, dosonly still chosen",
              got is not None and got[-1].endswith("chosen dosonly"), f"{got}")
    res.check("...and drawn chosen", rows_seen() == chosen, f"rows {rows_seen()}, were {chosen}")

    dbg.close_window(TITLE)
    for cmd in (f"rm -r {FIX}", f"rm -r {PROG_DIR}", f"rm {W16CONF}",
                "rm -r /home/user/Win16/WINDOWS" if windir_made else "rm /home/user/Win16/WINDOWS/RL99.GRP"):
        dbg.send("sh " + cmd)
    dbg.close()
    return res.finish("retro_dos_test")


if __name__ == "__main__":
    sys.exit(main())
