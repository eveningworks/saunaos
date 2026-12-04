#!/usr/bin/env python3
"""Check Retro Launcher's words for a DOS program's last run (apps/apps/retrolauncher/dos.c), on the HOST.

w16 records what a DOS program used -- `used mode 13`, `used sb`, `used dpmi 7424` (common/w16prefs.h)
-- and the launcher's panel and tiles say it in words. Checked, against the sentences written out here:

  - the panel's video line names each GRAPHICS mode set, in order, and says Text only when none was;
    text modes between them say nothing (a game sets mode 3 again on its way out)
  - its second line names the sound, most telling first, and each memory's peak in KB or MB
  - the tile's short form names the best card of the modes used and the main sound
  - a .COM, .BAT and .BAS are DOS by name, with their own icons; an .EXE is not known by name

    python3 tools/hostchecks/retro_dos_hostcheck.py
    python3 tools/hostchecks/retro_dos_hostcheck.py --positive-control   # must FAIL
"""

# apps/apps/retrolauncher/dos.c -- a DOS program's last run in words.
RUNNER = {"covers": "Retro Launcher's words for a DOS program's last run and its icon by kind", "gate": True}

import argparse
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402

DRIVER = r"""
#include "apps/apps/retrolauncher/retrolauncher.h"
#include <stdio.h>
#include <string.h>

// A line of `|`-separated used lines in; the video line, the more line and the summary out.
int main(void) {
    char in[512];
    while (fgets(in, sizeof in, stdin)) {
        in[strcspn(in, "\n")] = 0;
        if (in[0] == '?') {                 // ?NAME: by name, and its icon
            printf("%d %d %s\n", retro_dos_by_name(in + 1), retro_is_program(in + 1), retro_dos_icon(in + 1));
            continue;
        }
        char *lines[16];
        int n = 0;
        for (char *t = strtok(in, "|"); t && n < 16; t = strtok(0, "|")) lines[n++] = t;
        char video[200], more[200], sum[100];
        retro_dos_used(lines, n, video, sizeof video, more, sizeof more);
        retro_dos_summary(lines, n, sum, sizeof sum);
        printf("%s|%s|%s\n", video, more, sum);
    }
    return 0;
}
"""

DOT = "\xb7"
CASES = [
    ("", f"Text||Text"),
    ("mode 3", f"Text||Text"),
    ("mode 13|sb|fm|mouse|dpmi 7424",
     f"VGA 320x200, 256 colours {DOT} the mouse|Sound Blaster (digital + FM) {DOT} 7.2 MB through DPMI|"
     f"VGA {DOT} Sound Blaster"),
    ("mode 3|mode d|mode 3", f"EGA 320x200, 16 colours||EGA"),
    ("mode 4|mode 12|speaker", f"CGA 320x200, 4 colours, then VGA 640x480, 16 colours|PC speaker|VGA {DOT} PC speaker"),
    ("fm|midi|xms 512|ems 1024", f"Text|FM music (OPL) {DOT} MIDI {DOT} 512 KB of XMS {DOT} 1 MB of EMS|"
                                 f"Text {DOT} FM music {DOT} MIDI"),
    ("mouse", f"Text {DOT} the mouse||Text {DOT} mouse"),
    ("sb|speaker", f"Text|Sound Blaster (digital) {DOT} PC speaker|Text {DOT} Sound Blaster"),
]
NAMES = [("?GAME.COM", "1 1 dosprompt"), ("?gorilla.bas", "1 1 dosbasic"), ("?GO.BAT", "1 1 dosbatch"),
         ("?DOOM.EXE", "0 1 dosprompt"), ("?README.TXT", "0 0 dosprompt"), ("?.bas", "0 0 dosprompt")]

# The tile names the WORST card of the modes it set, not the best.
CONTROL = ("if (k >= 0 && MODES[k].card > card) card = MODES[k].card;",
           "if (k >= 0 && (card == CARD_TEXT || MODES[k].card < card)) card = MODES[k].card;")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--positive-control", action="store_true",
                    help="compile a summary that names the worst card; the run must fail")
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        rl = "userland/apps/apps/retrolauncher/"
        hostcheck.stage(tmp, rl + "retrolauncher.h", dest="apps/apps/retrolauncher/retrolauncher.h")
        src = hostcheck.stage(tmp, rl + "dos.c", edits=[CONTROL], apply=args.positive_control,
                              tool="retro_dos_hostcheck")
        drv = hostcheck.write(tmp, "driver.c", DRIVER)
        exe = hostcheck.compile(tmp, "retro_dos_host", [src, drv], includes=[tmp], tool="retro_dos_hostcheck")
        feed = "".join(c + "\n" for c, _ in CASES) + "".join(c + "\n" for c, _ in NAMES)
        out = subprocess.run([exe], input=feed.encode("latin-1"), capture_output=True, check=True).stdout
        got = out.decode("latin-1").split("\n")
    fails = []
    for (case, want), line in zip(CASES + NAMES, got):
        if line != want:
            fails.append(f"{case!r}: {line!r}, wanted {want!r}")
    n = len(CASES) + len(NAMES)
    if args.positive_control:
        if fails:
            print(f"retro_dos_hostcheck: positive control FAILED as it must ({len(fails)} of {n}): {fails[0]}")
            return 0
        print("retro_dos_hostcheck: positive control PASSED -- the check cannot see a wrong summary")
        return 1
    for f in fails:
        print("  FAIL " + f)
    print(f"retro_dos_hostcheck: {n - len(fails)}/{n} {'PASS' if not fails else 'FAIL'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
