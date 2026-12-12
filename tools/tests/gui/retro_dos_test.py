#!/usr/bin/env python3
"""Retro Launcher's DOS programs (DOS stage 5): the sidebar split by system, a DOS program's settings, Run and the prompt.

WHAT IT CHECKS, on a fixture of three folders -- `dosonly` (a .COM, a .BAT, a .BAS), `mixed` (a Windows sample and
a DOS .EXE, told apart only by `w16 --check`: a DOS game beside its Win16 editor, as Warcraft II's folder) and
`windir` (the same two and a WIN.COM: Windows' own directory):
  - the sidebar's two sections, from its `sidebar:` log line: `dosonly` under MS-DOS ONLY, `mixed` under BOTH,
    `windir` under Windows 3.x only -- a DOS program in Windows' own directory is its helper (C:\\WINDOWS's
    EMM386), not offered;
  - All DOS programs lists dosonly's three and mixed's DOS .EXE, none of windir's (the list's own log line);
  - the .BAS tile is drawn with QBasic's blue screen (pixels, in the grid; a broken icon choice draws none);
  - a DOS program's Speed set in the panel lands in ITS settings file as `dos_speed=286`, nothing else's, its
    Processor set to 386 as `dos_cpu=386`, its Translate code set to Off as `jit=off` and its Mouse set to Locked
    as `dos_lock=on`;
  - Run starts it in a DOS window, and back in the launcher the panel says what the run used (`layout dos` line:
    "Text" for a program that set no graphics mode) and the footer that it ran;
  - Open DOS prompt here opens a DOS Prompt window;
  - a folder chosen stays chosen when the launcher has the focus back: C:\\WINDOWS changing while away (as the
    launcher's own `w16 --groups` changes it) reads nothing again, and the folder list changing reads it again
    with the same folder chosen (its log line and the row's pixels).

  python3 tools/tests/gui/retro_dos_test.py
Positive control (mutate.py): make side_holdings() mark no helper -- `windir` is listed under MS-DOS and its
helpers counted, and the sidebar and list checks redden; put back the rule before Warcraft II (any DOS program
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
                f"cp /usr/share/w16/dos/hello.com {FIX}/windir/WIN.COM", f"rm -r {PROG_DIR}"):
        dbg.send("sh " + cmd)
    dbg.write_lines(f"{FIX}/dosonly/GO.BAT", ["@ECHO OFF", "ECHO hi"])
    dbg.write_lines(f"{FIX}/dosonly/X.BAS", ["PRINT 1"])
    dbg.write_lines(W16CONF, ["folders=3", f"folder1={FIX}/dosonly", f"folder2={FIX}/mixed", f"folder3={FIX}/windir"])
    win = dbg.spawn(APP, TITLE)
    if not res.check("the Retro Launcher opens", win is not None, "no window"):
        return res.finish("retro_dos_test")

    # --- the sidebar, by what each folder holds ------------------------------------------------------------------
    want = {"Windows 3.x": ["All Windows programs", "mixed", "windir"], "MS-DOS": ["All DOS programs", "dosonly", "mixed"]}
    got = poll(lambda: (lambda s: s if s == want else None)(sidebar(dbg)), 15, 0.3) or sidebar(dbg)
    res.check("dosonly is listed under MS-DOS only, mixed under both, windir (its DOS programs Windows' helpers) under "
              "Windows 3.x only", got == want,
              f"sidebar {got}")

    # --- All DOS programs: dosonly's three and mixed's game, no Windows one or Windows helper ------------------------
    n = len(dbg.logs("retrolauncher: folder:", clear=False))
    click_row(dbg, 5)                                # Windows 3.x, All Windows, mixed, windir, MS-DOS, All DOS
    line = poll(lambda: list_line(dbg, "folder") if len(dbg.logs("retrolauncher: folder:", clear=False)) > n else None,
                6, 0.2)
    res.check("All DOS programs lists dosonly's three and mixed's game, not windir's helpers",
              line is not None and line[0] == 4 and line[1] == 4,
              f"list {line}")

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
    lx, ly = dbg.widget_center("dos-lock", TITLE)
    dbg.click(lx, ly)
    for _ in range(2):                               # Default, Seamless, Locked
        dbg.key(K_DOWN)
    dbg.key(K_ENTER)
    conf = poll(lambda: (lambda t: t if "dos_lock=" in t else None)(dbg.send("sh cat " + key)), 6, 0.3) or ""
    res.check("Mouse: Locked chosen in the panel is HELLO.COM's own dos_lock=on", "dos_lock=on" in conf, conf.strip())
    others = dbg.send(f"sh ls {PROG_DIR}")
    res.check("...and no other program's file was written", others.count(".conf") == 1, others.strip())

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
    # Rows: Windows 3.x, All Windows, mixed, windir, MS-DOS, All DOS, dosonly. C:\WINDOWS changes while a DOS
    # window has the focus, as the launcher's own `w16 --groups` changes it; then the folder list itself does.
    n = len(dbg.logs("retrolauncher: folder:", clear=False))
    click_row(dbg, 6)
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
        return tuple(shot.getpixel((sx0 + 6, sy0 + r * rh + rh // 2)) for r in (5, 6))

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
    dbg.write_lines(W16CONF, ["folders=4", f"folder1={FIX}/dosonly", f"folder2={FIX}/mixed", f"folder3={FIX}/windir",
                              f"folder4={FIX}/more"])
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
