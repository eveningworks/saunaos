#!/usr/bin/env python3
"""Check which of a folder's programs Retro Launcher takes for the game (apps/apps/retrolauncher/mains.c), on the HOST.

The launcher lists a game's folder as ONE entry, its setup and helpers behind it. Checked, on folders as real
libraries have them:

  - the program named like the folder, or like the name given the folder, is the game: exactly, by its
    beginning, by its initials (CM.BAT in CHMIND); an .EXE before a .COM before a .BAT, then the larger
  - setups, sound configurations and DOS extenders never are, while there is anything else
  - without an exact likeness, the only program ever run is the game
  - the only program somebody gave settings is the game, over a likeness and a run; two of them decide nothing
  - a folder of separate programs stays separate: many of them, or none named like it -- unless the folder was
    given a name and holds a handful; and samples called TEST01, TEST02... are no helpers

    python3 tools/hostchecks/retro_mains_hostcheck.py
    python3 tools/hostchecks/retro_mains_hostcheck.py --positive-control   # each control must turn it RED
"""

# apps/apps/retrolauncher/mains.c -- one entry per game.
RUNNER = {"covers": "Retro Launcher's one entry per game: which program of a folder is the game", "gate": True}

import argparse
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402

SRC = "userland/apps/apps/retrolauncher/mains.c"
DRIVER = r"""
#include "apps/apps/retrolauncher/retrolauncher.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// "dir|name|FILE:size[:ran][:own]|..." a line; the main one's file name out, or "-".
int main(void) {
    static char in[8192];
    while (fgets(in, sizeof in, stdin)) {
        in[strcspn(in, "\n")] = 0;
        char *rest = in, *dir = strsep(&rest, "|"), *name = strsep(&rest, "|");
        struct rmain_file f[64];
        int n = 0;
        for (char *e; rest && n < 64 && (e = strsep(&rest, "|"));) {
            f[n].file = strsep(&e, ":");
            char *size = strsep(&e, ":");
            f[n].size = size ? atoll(size) : 0;
            f[n].own = e && strstr(e, "own");
            f[n++].ran = e && strstr(e, "ran");
        }
        int k = rmain_pick(dir, name, f, n);
        printf("%s\n", k < 0 ? "-" : f[k].file);
    }
    return 0;
}
"""

UTILS = "|".join(f"TOOL{i}.EXE:9" for i in range(21))
CASES = [
    # (folder|name given it|files, the game)
    ("/g/MONKEY|Monkey Island|MONKEY.EXE:90|RUN.BAT:1", "MONKEY.EXE"),
    ("/g/DOTT|Day of the Tentacle|DOTT.BAT:1|PLAY.BAT:1|TENTACLE.EXE:90", "TENTACLE.EXE"),
    ("/g/DUKE3D|Duke Nukem 3D|COMMIT.EXE:9|DN3DHELP.EXE:9|DUKE3D.EXE:1000|SETMAIN.EXE:9|SETUP.EXE:9", "DUKE3D.EXE"),
    ("/g/HERETIC||DM.EXE:9|HERETIC.EXE:700|SETUP.EXE:9|VIOHT.EXE:9|DOS4GW.EXE:250", "HERETIC.EXE"),
    ("/g/MUSIC/CHMIND|Chaotic Mind|CM.BAT:1|MDP.EXE:90", "CM.BAT"),
    ("/g/SERPENT|Serpent Isle|INTRO.EXE:90|MAINMENU.EXE:9|SERPENT.COM:2|SI.EXE:800", "SERPENT.COM"),
    ("/g/TOMBRAID|Tomb Raider Gold|SETUP.EXE:9|TOMB.EXE:800|TOMBUB.EXE:900", "TOMB.EXE"),
    ("/g/ROGUE|Rogue|MKOPT.EXE:9|ROGUE.COM:99|ROGUE.EXE:80", "ROGUE.EXE"),                  # .EXE before .COM
    ("/g/WOLF3D|Wolfenstein 3D|INSTALL.EXE:9|W3D-E1.EXE:90", "W3D-E1.EXE"),                # the only one left
    ("/g/ZORK||ZORK1.EXE:9", "ZORK1.EXE"),
    ("/g/ONLY||SETUP.EXE:9", "SETUP.EXE"),                                                 # there is nothing else
    # No exact likeness: the only one run, else the likest.
    ("/g/ufo|X-COM|CDSPEED.EXE:9|INTRO.EXE:90|RUNXCOM.BAT:1:ran|XCOMUTIL.EXE:9", "RUNXCOM.BAT"),
    ("/g/ufo|X-COM|CDSPEED.EXE:9|INTRO.EXE:90|RUNXCOM.BAT:1|XCOMUTIL.EXE:9", "XCOMUTIL.EXE"),
    ("/g/SQ4|Space Quest IV|INTRO.EXE:90:ran|SQ4.BAT:1", "SQ4.BAT"),                       # an exact one stands
    # The only one with settings of its own: over an exact likeness, over a run; not a setup, not one of two.
    ("/g/S2|Screamer 2|S2.BAT:1:ran|S2_3DFX.EXE:900:own|SETUP.EXE:9|START65L.EXE:950:ran", "S2_3DFX.EXE"),
    ("/g/DESCENT2|Descent II|D2.BAT:1|DESCENT2.EXE:950:ran|SETUP.EXE:9|d2_3dfx.exe:900:ran:own", "d2_3dfx.exe"),
    ("/g/CNC|Command & Conquer|C&C.COM:1:own|C&C.EXE:7|READ_ME.EXE:90:ran|SETUP.EXE:9", "C&C.COM"),
    ("/g/TYRIAN||SETUP.EXE:9:own|TYRIAN.EXE:90", "TYRIAN.EXE"),
    ("/g/COMANCHE||COMANCHE.EXE:90:own|C1.EXE:9:own", "COMANCHE.EXE"),
    ("/g/GAMES||GAME.EXE:9|PONG.EXE:9:own|TETRIS.EXE:9", "-"),                               # merges nothing by itself
    # Given a name, a handful of programs: the largest.
    ("/g/SANXION2|Sanxion AdLib 2|MAYHEM.COM:9|SXN-AMD2.EXE:90", "SXN-AMD2.EXE"),
    # Separate programs.
    ("/g/SANXION2||MAYHEM.COM:9|XN-AMD2.EXE:90", "-"),
    ("/w/Win16|Accessories and games|CALC.EXE:9|CHARMAP.EXE:9|CLOCK.EXE:9|SKI.EXE:9|SOL.EXE:9:ran", "-"),
    ("/usr/share/w16/dos||blinkbox.com:1|cdplay.com:1|hello.com:1:ran|keys.com:1", "-"),
    ("/g/TOOLS|TOOL box|" + UTILS, "-"),                                                   # too many to be one
    ("/g/SDK|3Dfx samples|" + "|".join(f"TEST{i:02}.EXE:9" for i in range(12)) + "|mojo.exe:9", "-"),
    # Begins like the folder, and that is all: a collection's name, or many programs and no setup.
    ("/g/GAMES||GAME.EXE:9|PONG.EXE:9|TETRIS.EXE:9", "-"),
    ("/g/PROGRAMS||PAM.EXE:9|FOO.EXE:9", "-"),
    ("/g/STARS||STAR.EXE:9|FOO.EXE:9|BAR.EXE:9|BAZ.COM:9|QUX.EXE:9", "-"),
    ("/g/STARS||STAR.EXE:9|FOO.EXE:9|BAR.EXE:9|BAZ.COM:9|QUX.EXE:9|SETUP.EXE:9", "STAR.EXE"),
    ("/g/SETUPS||INSTALL.EXE:9|SETUP.EXE:9", "-"),
]

CONTROLS = [
    ("a setup may be the game", "        if (rmain_helper(f[i].file)) { helpers++; continue; }\n", ""),
    ("the name given a folder is not looked at", "    int best = like(s, w), k = initials(s, w);",
     "    name = \"\";\n    int best = like(s, w), k = initials(s, w);"),
    ("initials are no likeness", "    return *s ? 0 : 3;", "    return 0;"),
    ("a .COM is as good as an .EXE", '!strcasecmp(e, ".com") ? 2', '!strcasecmp(e, ".com") ? 3'),
    ("the only one run does not count", "    if (nran == 1) return ran;", "    if (0) return ran;"),
    ("...and counts over an exact likeness", "    if (bs == 5) return nown == 1 ? own : best;\n", ""),
    ("settings do not count over an exact likeness", "return nown == 1 ? own : best;", "return best;"),
    ("settings do not count over a run", "    if (nown == 1) return own;\n", ""),
    ("one of two with settings is the game", "return nown == 1 ? own : best;", "return nown ? own : best;"),
    ("any folder without a likeness is one game", "    if (bs <= 0 && !(name[0] && games <= NAMED_MAX)) return -1;\n", ""),
    ("a collection may be one game", " || games > ONE_MAX) return -1;", ") return -1;"),
    ("GAMES is a game's name", "called_many(dir) || ", ""),
    ("many programs and one likeness are a game", " || (games > NAMED_MAX && !helpers)", ""),
    ("samples called TEST are helpers", "(helpers > HELPERS_MAX && helpers > games) || ", ""),
]


def run(tmp, edits=()):
    src = hostcheck.stage(tmp, SRC, edits=list(edits), apply=bool(edits), tool="retro_mains_hostcheck")
    drv = os.path.join(tmp, "driver.c")
    with open(drv, "w") as fh:
        fh.write("#define _GNU_SOURCE\n" + DRIVER)
    exe = os.path.join(tmp, "check")
    subprocess.run(["gcc", "-std=gnu11", "-Wall", "-Wextra", "-g", "-fsanitize=address,undefined",
                    "-I", os.path.join(hostcheck.ROOT, "userland"), drv, src, "-o", exe], check=True)
    out = subprocess.run([exe], input="\n".join(c for c, _ in CASES) + "\n", capture_output=True, text=True)
    got = out.stdout.splitlines()
    if out.returncode or len(got) != len(CASES):
        return [f"the check itself: {out.stderr[-400:]}"]
    return [f"{c.split('|')[0]} ({c.split('|')[1]}): took {g}, not {w}" for (c, w), g in zip(CASES, got) if g != w]


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--positive-control", action="store_true", help="break each rule in a copy; every one must go RED")
    args = ap.parse_args()
    if args.positive_control:
        red = 0
        for what, old, new in CONTROLS:
            with tempfile.TemporaryDirectory() as tmp:
                fails = run(tmp, [(old, new)])
            red += bool(fails)
            print(f"  {'RED  ' if fails else 'green'} {what}" + (f": {fails[0]}" if fails else ""))
        print(f"retro_mains_hostcheck: positive control: {red} of {len(CONTROLS)} RED")
        return 0 if red == len(CONTROLS) else 1
    with tempfile.TemporaryDirectory() as tmp:
        fails = run(tmp)
    for f in fails:
        print("  FAIL", f)
    print(f"retro_mains_hostcheck: {'PASS' if not fails else 'FAIL'}, {len(CASES) - len(fails)} of {len(CASES)} folders")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
