#!/usr/bin/env python3
"""Retro Launcher keeps w16's answers: a second start asks w16 nothing, and the sidebar does not move.

WHAT IT CHECKS, on a fixture of three folders -- `dosexe` (a DOS .EXE alone), `mixed` (a Windows sample, a DOS
.EXE and a WIN.COM: Windows' own directory, so both DOS programs are its helpers), told apart only by
`w16 --check`, and `pad` (forty .COMs, so the checks take more than one of the launcher's batches (ASK_BATCH
programs, a `w16 --check FILE...` apiece) -- from the launcher's own log lines (`sidebar:` when the rows change,
`checked N programs, M asked of w16` when the last answer is in):
  - a first start with nothing kept asks w16 of all 44, and while it does the rows are renamed in place, none lost
    but mixed's two helpers;
  - it ends with `dosexe` (one program: a game, named for its folder as mixed has a file of that name too), `mixed`
    over its Windows program alone and `pad`, a heading closed for its length;
  - the answers are kept in /home/user/.cache/retrolauncher/checks;
  - a second start asks w16 of NONE, and its sidebar is the final one from its first frame: ONE `sidebar:` line;
  - a program whose file changed (touched) is asked again, alone, and its old answer places it meanwhile: again
    ONE `sidebar:` line;
  - a program given a name (`launcher_name=`) keeps it through that: its answer read again used to drop it.

  python3 tools/tests/gui/retro_cache_test.py
Positive control (mutate.py): make retro_cache_peek() answer NULL -- the second start asks w16 of all 44 and its
check reddens; drop the `stale` answer in find_programs() -- the after-a-change sidebar check reddens; drop `custom`
or `dup_file` from forget_answer() -- the kept-name or the after-a-change check reddens.
"""

RUNNER = {
    "name": "retrocache",
    "covers": "Retro Launcher's kept w16 answers: a second start asks nothing and rows and given names stay while checking",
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
from retro_ui import APP, PROG_DIR, STATE, TITLE, W16CONF  # noqa: E402

FIX = "/home/user/cachefix"
CACHE = "/home/user/.cache/retrolauncher/checks"
FINAL = ["Home", "Favourites", "All my programs", "dosexe", "pad:", "System tools:"]   # pad's forty: a closed heading
PAD = 40                                               # past one ASK_BATCH (retrolauncher.c): an answer before the last
N = 4 + PAD


def side(line):
    return line.split("sidebar: ", 1)[1].split(", ")


def start(dbg, res, what):
    """One start of the launcher until its last answer is in: (sidebar lines before it, asked, total), or None."""
    dbg.logs("retrolauncher: ", clear=True)
    win = dbg.spawn(APP, TITLE)
    if not res.check(f"{what}: the Retro Launcher opens", win is not None, "no window"):
        return None
    done = poll(lambda: [l for l in dbg.logs("retrolauncher: ", clear=False) if "retrolauncher: checked " in l], 30, 0.3)
    lines = dbg.logs("retrolauncher: ", clear=False)
    dbg.close_window(TITLE)
    if not res.check(f"{what}: its last answer comes in", bool(done), "no `checked` line"):
        return None
    k = next(i for i, l in enumerate(lines) if "retrolauncher: checked " in l)
    m = re.search(r"checked (\d+) programs, (\d+) asked of w16", lines[k])
    before = [side(l) for l in lines[:k] if "retrolauncher: sidebar: " in l]
    after = [side(l) for l in lines[k:] if "retrolauncher: sidebar: " in l]
    final = (after or before or [None])[-1]
    return before, int(m.group(2)), int(m.group(1)), final


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "retro_cache_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    print("retro_cache: Retro Launcher's kept answers")
    for cmd in (f"rm -r {FIX}", f"mkdir {FIX}", f"mkdir {FIX}/dosexe", f"mkdir {FIX}/mixed",
                f"cp /usr/share/w16/dos/helloexe.exe {FIX}/dosexe/DOSHELLO.EXE",
                f"cp /usr/share/w16/hello.exe {FIX}/mixed/WINHELLO.EXE",
                f"cp /usr/share/w16/dos/helloexe.exe {FIX}/mixed/DOSHELLO.EXE",
                f"cp /usr/share/w16/dos/hello.com {FIX}/mixed/WIN.COM", f"mkdir {FIX}/pad",
                *(f"cp /usr/share/w16/dos/hello.com {FIX}/pad/HELLO{i}.COM" for i in range(PAD)), f"rm {CACHE}", f"rm {STATE}"):
        dbg.send("sh " + cmd)
    dbg.write_lines(W16CONF, ["folders=3", f"folder1={FIX}/dosexe", f"folder2={FIX}/mixed", f"folder3={FIX}/pad"])

    # --- first start: nothing kept ---------------------------------------------------------------------------------
    first = start(dbg, res, "first start")
    if first:
        before, asked, total, final = first
        res.check(f"the first start asks w16 of all {N}", (asked, total) == (N, N), f"asked {asked} of {total}")
        shrank = [i for i, (a, b) in enumerate(zip(before, before[1:]), 1) if len(b) < len(a) - 1]
        res.check("while checking, rows are renamed in place: only mixed's helpers leave", len(before) >= 2 and not shrank,
                  f"{len(before)} lines, {[len(b) for b in before]} rows")
        res.check("...and ends with dosexe (named for its folder), mixed over its Windows program alone, and pad", final == FINAL,
                  f"{final}")
    kept = dbg.send(f"sh ls {CACHE}")
    res.check("the answers are kept in the cache folder", "checks" in kept and "not" not in kept.lower(), kept.strip())

    # --- second start: everything kept -----------------------------------------------------------------------------
    second = start(dbg, res, "second start")
    if second:
        before, asked, total, final = second
        res.check("the second start asks w16 of none", (asked, total) == (0, N), f"asked {asked} of {total}")
        res.check("...and its sidebar is the final one from its first frame: one line", before == [FINAL],
                  f"{before}")

    # --- a changed file is asked again -----------------------------------------------------------------------------
    dbg.send(f"sh touch {FIX}/dosexe/DOSHELLO.EXE")
    third = start(dbg, res, "after a change")
    if third:
        before, asked, total, final = third
        res.check("a touched program is asked again, alone", (asked, total) == (1, N), f"asked {asked} of {total}")
        res.check("...and its old answer places it meanwhile: one sidebar line, the final one", before == [FINAL]
                  and final == FINAL, f"{before} then {final}")

    # --- ...and keeps the name it was given ------------------------------------------------------------------------
    conf = f"{PROG_DIR}/home_user_cachefix_dosexe_DOSHELLO.EXE.conf"
    dbg.send(f"sh mkdir {PROG_DIR}")
    dbg.write_lines(conf, ["launcher_name=My game"])
    dbg.send(f"sh touch {FIX}/dosexe/DOSHELLO.EXE")
    named = start(dbg, res, "named, then changed")
    if named:
        want = ["My game" if r == "dosexe" else r for r in FINAL]
        res.check("a program given a name keeps it when its file changed", named[3] == want and named[1] == 1,
                  f"{named[3]}, asked {named[1]}")
    dbg.send(f"sh rm {conf}")

    for cmd in (f"rm -r {FIX}", f"rm {W16CONF}", f"rm {CACHE}"):
        dbg.send("sh " + cmd)
    dbg.close()
    return res.finish("retro_cache_test")


if __name__ == "__main__":
    sys.exit(main())
