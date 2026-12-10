#!/usr/bin/env python3
"""Retro Launcher keeps w16's answers: a second start asks w16 nothing, and the sidebar does not move.

WHAT IT CHECKS, on a fixture of three folders -- `dosexe` (a DOS .EXE alone), `mixed` (a Windows sample, a DOS
.EXE and a WIN.COM: Windows' own directory, so both DOS programs are its helpers), told apart only by
`w16 --check`, and `pad` (forty .COMs, so the checks take more than one of the launcher's batches (ASK_BATCH
programs, a `w16 --check FILE...` apiece) -- from the launcher's own log lines (`sidebar:` when the rows change,
`checked N programs, M asked of w16` when the last answer is in):
  - a first start with nothing kept asks w16 of all 44, and while it does a folder only GAINS sections -- every
    `sidebar:` line before the `checked` one holds every row of the line before it (each answer used to move
    `dosexe` from Windows 3.x to MS-DOS as it came in);
  - it ends with `dosexe` and `pad` under MS-DOS only and `mixed` under Windows 3.x only;
  - the answers are kept in /home/user/.cache/retrolauncher/checks;
  - a second start asks w16 of NONE, and its sidebar is the final one from its first frame: ONE `sidebar:` line;
  - a program whose file changed (touched) is asked again, alone, and its old answer places it meanwhile: again
    ONE `sidebar:` line.

  python3 tools/tests/gui/retro_cache_test.py
Positive control (mutate.py): make retro_cache_peek() answer NULL -- the second start asks w16 of all 44 and its
check reddens; make side_listing() ignore `keep` -- the first start's gains-only check reddens; drop the `stale`
answer in find_programs() -- the after-a-change sidebar check reddens.
"""

RUNNER = {
    "name": "retrocache",
    "covers": "Retro Launcher's kept w16 answers: a second start asks nothing and the sidebar only gains rows while checking",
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
FIX = "/home/user/cachefix"
W16CONF = "/home/user/.config/win16.conf"
CACHE = "/home/user/.cache/retrolauncher/checks"
FINAL = {"Windows 3.x": ["All Windows programs", "mixed"], "MS-DOS": ["All DOS programs", "dosexe", "pad"]}
PAD = 40                                               # past one ASK_BATCH (retrolauncher.c): an answer before the last
N = 4 + PAD


def rows(line):
    """A `sidebar:` line as {section: [rows]}."""
    out = {}
    for part in line.split("sidebar: ", 1)[1].split("; "):
        head, _, rs = part.partition(": ")
        out[head.strip()] = [r.strip() for r in rs.split(", ") if r.strip()]
    return out


def pairs(side):
    return {(head, r) for head, rs in side.items() for r in rs}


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
    before = [rows(l) for l in lines[:k] if "retrolauncher: sidebar: " in l]
    after = [rows(l) for l in lines[k:] if "retrolauncher: sidebar: " in l]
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
                *(f"cp /usr/share/w16/dos/hello.com {FIX}/pad/HELLO{i}.COM" for i in range(PAD)), f"rm {CACHE}"):
        dbg.send("sh " + cmd)
    dbg.write_lines(W16CONF, ["folders=3", f"folder1={FIX}/dosexe", f"folder2={FIX}/mixed", f"folder3={FIX}/pad"])

    # --- first start: nothing kept ---------------------------------------------------------------------------------
    first = start(dbg, res, "first start")
    if first:
        before, asked, total, final = first
        res.check(f"the first start asks w16 of all {N}", (asked, total) == (N, N), f"asked {asked} of {total}")
        lost = [(i, sorted(pairs(a) - pairs(b))) for i, (a, b) in enumerate(zip(before, before[1:]), 1)
                if pairs(a) - pairs(b)]
        res.check("while checking, a folder only gains sections", len(before) >= 2 and not lost,
                  f"{len(before)} lines; rows lost at {lost}")
        res.check("...and ends with dosexe and pad under MS-DOS only, mixed under Windows 3.x only", final == FINAL,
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

    for cmd in (f"rm -r {FIX}", f"rm {W16CONF}", f"rm {CACHE}"):
        dbg.send("sh " + cmd)
    dbg.close()
    return res.finish("retro_cache_test")


if __name__ == "__main__":
    sys.exit(main())
