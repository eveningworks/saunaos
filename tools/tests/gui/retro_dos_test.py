#!/usr/bin/env python3
"""Retro Launcher's DOS programs (DOS stage 5): the sidebar split by system, a DOS program's settings, Run and the prompt.

WHAT IT CHECKS, on a fixture of four folders -- `dosonly` (a .COM, a .BAT, a .BAS), `mixed` (a Windows sample and
a DOS .EXE, told apart only by `w16 --check`: a DOS game beside its Win16 editor, as Warcraft II's folder),
`windir` (the same two and a WIN.COM: Windows' own directory) and `windir2` (the same, with a SYSTEM\\USER.EXE
and a WFWSYS.CFG beside the WIN.COM: Windows for Workgroups itself):
  - the sidebar's two sections, from its `sidebar:` log line: `dosonly` under MS-DOS ONLY, `mixed` under BOTH,
    `windir` under Windows 3.x only -- a DOS program in Windows' own directory is its helper (C:\\WINDOWS's
    EMM386), not offered -- and `windir2` under both: its WIN.COM is Windows itself;
  - All DOS programs lists dosonly's three, mixed's DOS .EXE and windir2's WIN.COM, none of the helpers (the
    list's own log line);
  - windir2's WIN.COM is listed as "Windows for Workgroups" (`w16 --check`'s name for it), and its panel's
    defaults are drive C: above its folder, HIMEM only and the Tseng ET4000 (`layout dos-name`);
  - the .BAS tile is drawn with QBasic's blue screen (pixels, in the grid; a broken icon choice draws none);
  - a DOS program's Speed set in the panel lands in ITS settings file as `dos_speed=286`, nothing else's, its
    Processor set to 386 as `dos_cpu=386`, its Translate code set to Off as `jit=off`, its Mouse set to Locked
    as `dos_lock=on` and, scrolled to, its Reduce flicker set to Off as `dos_steady=off`;
  - Run starts it in a DOS window, and back in the launcher the panel says what the run used (`layout dos` line:
    "Text" for a program that set no graphics mode) and the footer that it ran;
  - every setting has its ? (`layout help` lines), a click on one opens its bubble (pixels under it, the ? lit), a
    press on the bubble over a dropdown reaches nothing under it, and a press elsewhere, Esc or a second click on the
    ? takes it down, the panel then as it was pixel for pixel;
  - Open DOS prompt here opens a DOS Prompt window;
  - a folder chosen stays chosen when the launcher has the focus back: C:\\WINDOWS changing while away (as the
    launcher's own `w16 --groups` changes it) reads nothing again, and the folder list changing reads it again
    with the same folder chosen (its log line and the row's pixels).

  python3 tools/tests/gui/retro_dos_test.py
Positive control (mutate.py): make side_holdings() mark no helper -- `windir` is listed under MS-DOS and its
helpers counted, and the sidebar and list checks redden; make it mark WIN.COM a helper again (`p->windows` not
asked) -- `windir2` leaves MS-DOS and the sidebar, list and name checks redden; drop w16_prefs_program_defaults()'s
call from fill_panel() -- the defaults check reddens; put back the rule before Warcraft II (any DOS program
beside a checked Windows one a helper: `g_prog[j].ok` for windows_own()) -- `mixed` leaves MS-DOS and both redden;
make prog_sys() answer SYS_WIN for every checked program -- the DOS list check reddens; make on_focus() read the
list again on every focus and choose All after it (the bug, a reload's select_folder_in() dropped) -- the chosen-folder
checks redden.
"""

RUNNER = {
    "name": "retrodos",
    "covers": "Retro Launcher's DOS programs: the sidebar split by system, a DOS program's settings, Run and the prompt",
}

import argparse
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results, poll               # noqa: E402

TITLE = "Retro Launcher"
APP = "/bin/wm/apps/retrolauncher"
FIX = "/home/user/dosfix"
W16CONF = "/home/user/.config/win16.conf"
PROG_DIR = "/home/user/.config/win16"
K_DOWN, K_ENTER, K_ESC = "0xf781", "0x0d", "0x1b"


def sidebar(dbg):
    """The newest `sidebar:` line, as {section: [rows]}."""
    lines = dbg.logs("retrolauncher: sidebar: ", clear=False)
    if not lines:
        return None
    out = {}
    for part in lines[-1].split("sidebar: ", 1)[1].split("; "):
        head, _, rows = part.partition(": ")
        out[head.strip()] = [r.strip() for r in rows.split(", ") if r.strip()]
    return out


def list_line(dbg, why):
    lines = dbg.logs("retrolauncher: " + why + ":", clear=False)
    m = re.search(r", (\d+) of (\d+) programs, selected ([^\s,]+)", lines[-1]) if lines else None
    return (int(m[1]), int(m[2]), m[3]) if m else None


def dos_line(dbg, name):
    """The newest `layout dos NAME video|more|footer` line, split, or None."""
    for ln in reversed(dbg.logs("retrolauncher: layout dos " + name + " ", clear=False)):
        return ln.split("layout dos " + name + " ", 1)[1].split("|")
    return None


def click_row(dbg, label_index):
    """Clicks the sidebar's row `label_index` (rows in the `sidebar:` line's order, headings counted)."""
    w = dbg.widgets(TITLE)["folders"]
    rh = int(dbg.logs("retrolauncher: layout side-row-h ", clear=False)[-1].rsplit(" ", 1)[1])
    dbg.click(w["screen"]["x"] + 60, w["screen"]["y"] + label_index * rh + rh // 2)


def helps(dbg):
    """The newest `layout help` lines as {caption: (x, y, side)}, window content coordinates."""
    got = {}
    for ln in dbg.logs("retrolauncher: layout help ", clear=False):
        parts = ln.split("layout help ", 1)[1].split(" ", 4)
        got[parts[4]] = tuple(int(v) for v in parts[1:4])
    return got


def help_tips(dbg, qmp, res):
    """Each setting's ?: one after every caption; a click opens its bubble under it, and a press elsewhere, Esc or
    a second click on the ? takes it down -- the panel then as it was, pixel for pixel."""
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
    park = (ox + 40, oy + win["content"]["h"] - 40)          # the pointer's sprite off the box compared
    box = (ox + hx - 8, oy + hy - 4, ox + win["content"]["w"] - 4, oy + hy + d + 160)   # the ?, its bubble, the rows beside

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
    # A press ON the bubble where it covers the Opens dropdown reaches nothing under it: no list, no focus ring,
    # the bubble still up -- the picture exactly as it was opened.
    bub, full = dbg.widgets(TITLE).get("helptip", {}), dbg.widgets(TITLE).get("dos-full", {})
    ix0, iy0 = max(bub.get("x", 0), full.get("x", 0)), max(bub.get("y", 0), full.get("y", 0))
    ix1 = min(bub.get("x", 0) + bub.get("w", 0), full.get("x", 0) + full.get("w", 0))
    iy1 = min(bub.get("y", 0) + bub.get("h", 0), full.get("y", 0) + full.get("h", 0))
    if res.check("the bubble reports where it is, over the Opens dropdown", ix1 > ix0 and iy1 > iy0,
                 f"bubble {bub}, Opens {full}"):
        dbg.click(ox + (ix0 + ix1) // 2, oy + (iy0 + iy1) // 2)
        res.check("a press on the bubble over a dropdown opens nothing under it: the picture as it was",
                  changed(opened, shot()) == 0, f"{changed(opened, shot())} pixels differ")
    dbg.click(ox + 200, oy + win["content"]["h"] - 6)        # a press elsewhere (the status bar): the grab drops it
    res.check("a press elsewhere takes it down: the panel as it was, pixel for pixel",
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
    for cmd in (f"rm -r {FIX}", f"mkdir {FIX}", f"mkdir {FIX}/dosonly", f"mkdir {FIX}/mixed", f"mkdir {FIX}/windir",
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
                f"cp /usr/share/w16/hello.exe {FIX}/windir2/SYSTEM/USER.EXE", f"rm -r {PROG_DIR}"):
        dbg.send("sh " + cmd)
    dbg.write_lines(f"{FIX}/dosonly/GO.BAT", ["@ECHO OFF", "ECHO hi"])
    dbg.write_lines(f"{FIX}/dosonly/X.BAS", ["PRINT 1"])
    dbg.write_lines(f"{FIX}/windir2/WFWSYS.CFG", ["wfw"])
    dbg.write_lines(W16CONF, ["folders=4", f"folder1={FIX}/dosonly", f"folder2={FIX}/mixed", f"folder3={FIX}/windir",
                              f"folder4={FIX}/windir2"])
    win = dbg.spawn(APP, TITLE)
    if not res.check("the Retro Launcher opens", win is not None, "no window"):
        return res.finish("retro_dos_test")

    # --- the sidebar, by what each folder holds ------------------------------------------------------------------
    want = {"Windows 3.x": ["All Windows programs", "mixed", "windir", "windir2"],
            "MS-DOS": ["All DOS programs", "dosonly", "mixed", "windir2"]}
    got = poll(lambda: (lambda s: s if s == want else None)(sidebar(dbg)), 15, 0.3) or sidebar(dbg)
    res.check("dosonly is listed under MS-DOS only, mixed under both, windir (its DOS programs Windows' helpers) under "
              "Windows 3.x only, windir2 (its WIN.COM Windows itself) under both", got == want,
              f"sidebar {got}")

    # --- All DOS programs: dosonly's three and mixed's game, no Windows one or Windows helper ------------------------
    n = len(dbg.logs("retrolauncher: folder:", clear=False))
    click_row(dbg, 6)                                # Windows 3.x, All Windows, mixed, windir, windir2, MS-DOS, All DOS
    line = poll(lambda: list_line(dbg, "folder") if len(dbg.logs("retrolauncher: folder:", clear=False)) > n else None,
                6, 0.2)
    res.check("All DOS programs lists dosonly's three, mixed's game and windir2's WIN.COM, no Windows helper",
              line is not None and line[0] == 5 and line[1] == 5,
              f"list {line}")

    # --- Windows itself: windir2's WIN.COM, named by w16, with Windows' defaults ----------------------------------
    n = len(dbg.logs("retrolauncher: folder:", clear=False))
    click_row(dbg, 9)                                # ... All DOS, dosonly, mixed, windir2
    line = poll(lambda: list_line(dbg, "folder") if len(dbg.logs("retrolauncher: folder:", clear=False)) > n else None,
                6, 0.2)
    res.check("windir2 under MS-DOS lists its WIN.COM alone", line is not None and line[:2] == (1, 1), f"list {line}")
    g = dbg.widgets(TITLE)["programs"]
    dbg.click(g["screen"]["x"] + 40, g["screen"]["y"] + 30)     # its tile, for the panel
    want_name = ["Windows for Workgroups", f"Default ({FIX})", "Default (HIMEM only)", "Default (Tseng ET4000)"]

    def dos_name():
        lines = dbg.logs("retrolauncher: layout dos-name WIN.COM ", clear=False)
        return lines[-1].split("layout dos-name WIN.COM ", 1)[1].split("|") if lines else None
    name = poll(lambda: (lambda d: d if d == want_name else None)(dos_name()), 8, 0.3) or dos_name()
    res.check("WIN.COM is listed as Windows for Workgroups, its panel's defaults drive C: above its folder, HIMEM "
              "only and the ET4000", name == want_name, f"got {name}, want {want_name}")
    n = len(dbg.logs("retrolauncher: folder:", clear=False))
    click_row(dbg, 6)                                # All DOS programs again, for the grid's .BAS tile
    poll(lambda: len(dbg.logs("retrolauncher: folder:", clear=False)) > n, 6, 0.2)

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
    sx, sy = dbg.widget_center("search", TITLE)
    dbg.click(sx, sy)
    for ch in "hello.com":
        dbg.key(ch, settle=False)
    dbg.settle()
    sel = poll(lambda: (lambda l: l if l and l[2] == "HELLO.COM" else None)(list_line(dbg, "search")), 6, 0.2)
    res.check("the search finds HELLO.COM and selects it", sel is not None, f"{list_line(dbg, 'search')}")
    cx, cy = dbg.widget_center("dos-speed", TITLE)
    dbg.click(cx, cy)
    for _ in range(3):                               # Default, Auto, 8088, 286
        dbg.key(K_DOWN)
    dbg.key(K_ENTER)
    key = f"{PROG_DIR}/home_user_dosfix_dosonly_HELLO.COM.conf"
    conf = poll(lambda: (lambda t: t if "dos_speed=" in t else None)(dbg.send("sh cat " + key)), 6, 0.3) or ""
    res.check("Speed chosen in the panel is HELLO.COM's own dos_speed=286", "dos_speed=286" in conf, conf.strip())
    px, py = dbg.widget_center("dos-cpu", TITLE)
    dbg.click(px, py)
    dbg.key(K_DOWN)                                  # Default, 386
    dbg.key(K_ENTER)
    conf = poll(lambda: (lambda t: t if "dos_cpu=" in t else None)(dbg.send("sh cat " + key)), 6, 0.3) or ""
    res.check("Processor: 386 chosen in the panel is HELLO.COM's own dos_cpu=386", "dos_cpu=386" in conf, conf.strip())
    jx, jy = dbg.widget_center("dos-jit", TITLE)     # the row under Processor
    dbg.click(jx, jy)
    dbg.key(K_DOWN)                                  # Default, Off
    dbg.key(K_ENTER)
    conf = poll(lambda: (lambda t: t if "jit=" in t else None)(dbg.send("sh cat " + key)), 6, 0.3) or ""
    res.check("Translate code: Off chosen in the panel is HELLO.COM's own jit=off", "jit=off" in conf, conf.strip())
    dbg.warp_cursor(qmp, jx, jy)                     # the wheel goes where the real pointer is
    for _ in range(10):                              # the rows below what the panel shows at first
        if "dos-lock" in dbg.widgets(TITLE):
            break
        qmp.wheel("down")
        dbg.settle()
    lx, ly = dbg.widget_center("dos-lock", TITLE)
    dbg.click(lx, ly)
    for _ in range(2):                               # Default, Seamless, Locked
        dbg.key(K_DOWN)
    dbg.key(K_ENTER)
    conf = poll(lambda: (lambda t: t if "dos_lock=" in t else None)(dbg.send("sh cat " + key)), 6, 0.3) or ""
    res.check("Mouse: Locked chosen in the panel is HELLO.COM's own dos_lock=on", "dos_lock=on" in conf, conf.strip())
    dbg.warp_cursor(qmp, lx, ly)
    for _ in range(10):                              # the row under Mouse
        if "dos-steady" in dbg.widgets(TITLE):
            break
        qmp.wheel("down")
        dbg.settle()
    fx, fy = dbg.widget_center("dos-steady", TITLE)
    dbg.click(fx, fy)
    for _ in range(3):                               # Default, Auto, On, Off
        dbg.key(K_DOWN)
    dbg.key(K_ENTER)
    conf = poll(lambda: (lambda t: t if "dos_steady=" in t else None)(dbg.send("sh cat " + key)), 6, 0.3) or ""
    res.check("Reduce flicker: Off chosen in the panel is HELLO.COM's own dos_steady=off", "dos_steady=off" in conf, conf.strip())
    dbg.warp_cursor(qmp, lx, ly)
    qmp.wheel("up", 20)                              # the panel as it opened, for the checks below
    dbg.settle()
    others = dbg.send(f"sh ls {PROG_DIR}")
    res.check("...and no other program's file was written", others.count(".conf") == 1, others.strip())
    help_tips(dbg, qmp, res)

    # --- Run, and what it used --------------------------------------------------------------------------------------
    rx, ry = dbg.widget_center("run", TITLE)
    dbg.click(rx, ry)
    dos = dbg.wait_window("HELLO.COM - DOS")
    res.check("Run opens HELLO.COM in a DOS window", dos is not None, "no 'HELLO.COM - DOS' window")
    if dos is not None:
        last = "/home/user/.local/state/win16/home_user_dosfix_dosonly_HELLO.COM.last"
        rec = poll(lambda: (lambda t: t if "exit " in t else None)(dbg.send("sh cat " + last)), 10, 0.3)
        res.check("its run is recorded with an exit code", rec is not None, dbg.send("sh cat " + last).strip())
        dbg.close_window("HELLO.COM - DOS")     # the launcher has the focus again: its last-run record read
    used = poll(lambda: (lambda d: d if d and d[0] != "-" else None)(dos_line(dbg, "HELLO.COM")), 10, 0.3)
    res.check("back in the launcher, the panel says what the run used: Text", used is not None and used[0] == "Text",
              f"{dos_line(dbg, 'HELLO.COM')}")
    res.check("...and the footer that it ran", used is not None and len(used) > 2 and used[2].startswith("Ran"), f"{used}")

    # --- the prompt -------------------------------------------------------------------------------------------------
    px, py = dbg.widget_center("prompt", TITLE)
    dbg.click(px, py)
    p = dbg.wait_window("DOS Prompt")
    res.check("Open DOS prompt here opens a DOS Prompt", p is not None, "no 'DOS Prompt' window")
    if p is not None:
        dbg.close_window("DOS Prompt")

    # --- a chosen folder stays chosen when the launcher has the focus again ------------------------------------------
    # Rows: Windows 3.x, All Windows, mixed, windir, windir2, MS-DOS, All DOS, dosonly. C:\WINDOWS changes while a DOS
    # window has the focus, as the launcher's own `w16 --groups` changes it; then the folder list itself does.
    n = len(dbg.logs("retrolauncher: folder:", clear=False))
    click_row(dbg, 7)
    line = poll(lambda: list_line(dbg, "folder") if len(dbg.logs("retrolauncher: folder:", clear=False)) > n else None,
                6, 0.2)
    res.check("dosonly chosen: its three programs", line is not None and line[1] == 3, f"list {line}")
    side = dbg.widgets(TITLE)["folders"]
    rh = int(dbg.logs("retrolauncher: layout side-row-h ", clear=False)[-1].rsplit(" ", 1)[1])
    sx0, sy0 = side["screen"]["x"], side["screen"]["y"]
    g = dbg.widgets(TITLE)["programs"]
    dbg.click(g["screen"]["x"] + 40, g["screen"]["y"] + 30)     # a program, for the prompt; the pointer off the rows

    def rows_seen():
        """The fill left of the label in All DOS's row and dosonly's: (unchosen, chosen) when dosonly is the choice."""
        from PIL import Image
        tmp = os.path.join(os.environ.get("TMPDIR", "/tmp"), f"retro_dos_rows_{os.getpid()}.png")
        qmp.screenshot(tmp)
        shot = Image.open(tmp).convert("RGB")
        os.unlink(tmp)
        return tuple(shot.getpixel((sx0 + 6, sy0 + r * rh + rh // 2)) for r in (6, 7))

    chosen = rows_seen()
    res.check("...and its row is drawn chosen, All DOS's not", chosen[0] != chosen[1], f"rows {chosen}")

    def away_and_back(what):
        px, py = dbg.widget_center("prompt", TITLE)
        dbg.click(px, py)
        if dbg.wait_window("DOS Prompt") is None:
            return res.check(f"{what}: a DOS Prompt takes the focus", False, "no 'DOS Prompt' window")
        return dbg.close_window("DOS Prompt")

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
