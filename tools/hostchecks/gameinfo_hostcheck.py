#!/usr/bin/env python3
"""Check how gameinfo reads LaunchBox's database and finds a game by its name, on the HOST.

userland/utils/gameinfo/build.c (the XML, as it inflates) and userland/common/gameinfo.c (the kept file, the names) are
compiled with the sanitizers over a small database made here, in the real one's shape. Checked:

  - what is kept: MS-DOS and Windows 3.x games alone, entities read, a year or a whole date, ratings to a hundredth in
    any locale, a description of its own lines, the best of several pictures, no file name that is not one;
  - the same database cut at every place a 4 KB piece may end gives the same file: tags and text straddle pieces;
  - a program's name finds its game: as real folders are named ("Descent II (3Dfx)", "Zork I", "Ski Free"), and a name
    that is nothing's finds nothing; the search orders what it finds;
  - a kept file that is damaged -- cut short, lines missing fields, places past its end -- is refused or read safely.

    python3 tools/hostchecks/gameinfo_hostcheck.py
    python3 tools/hostchecks/gameinfo_hostcheck.py --positive-control    # each control must turn it RED
    python3 tools/hostchecks/gameinfo_hostcheck.py --zip Metadata.zip    # the real one: 43 real folders' names too
"""

RUNNER = {"covers": "gameinfo: LaunchBox's XML read in pieces, the kept file, a game found by its folder's name", "gate": True}

import argparse
import os
import random
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402

ROOT = hostcheck.ROOT
BUILD, COMMON = "userland/utils/gameinfo/build.c", "userland/common/gameinfo.c"
DRIVER = r"""
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "common/gameinfo.h"
#include "utils/gameinfo/build.h"

char *udatadir_home(const char *rel) { char *s; return asprintf(&s, "/none/%s", rel) < 0 ? 0 : s; }

// build ZIP OUT | match FILE | search FILE | read FILE: names on stdin, "D|name" a line.
int main(int argc, char **argv) {
    if (argc == 4 && !strcmp(argv[1], "build")) {
        char err[200] = "";
        int fd = open(argv[3], O_WRONLY | O_CREAT | O_TRUNC, 0644), n = build_games(argv[2], fd, 0, err, sizeof err);
        close(fd);
        printf("%d %s\n", n, err);
        return 0;
    }
    struct ginfo g;
    if (argc != 3 || ginfo_load(&g, argv[2]) != 0) { puts("refused"); return 0; }
    static char line[4096];
    int *at = malloc(sizeof *at * (size_t)(g.ngame + 1));
    if (!strcmp(argv[1], "read"))
        for (int i = 0; i < g.ngame; i++) {
            char *t = ginfo_text(&g, argv[2], &g.game[i]);
            printf("%d %zu\n", g.game[i].id, t ? strlen(t) : 0);
            free(t);
        }
    else while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\n")] = 0;
        int dos = line[0] == 'D';
        if (!strcmp(argv[1], "match")) {
            int k = ginfo_match(&g, line + 2, line[0] == 'M' ? "Microsoft Corporation" : "", dos);
            printf("%d\n", k < 0 ? 0 : g.game[k].id);
        } else {
            int n = ginfo_search(&g, line + 2, dos, at);
            for (int i = 0; i < n; i++) printf("%s%d", i ? " " : "", g.game[at[i]].id);
            puts("");
        }
    }
    free(at);
    ginfo_free(&g);
    return 0;
}
"""

LONG = "He said \"run\" & ran.\n\n- one\n- two <three>\n" * 40
GAMES = [  # id, platform, name, fields
    (1, "MS-DOS", "Duke Nukem 3D", dict(ReleaseDate="1996-01-29", ReleaseYear="1996", CommunityRating="4.41860465", CommunityRatingCount="176",
                                        Genres="Shooter", Developer="3D Realms", Publisher="GT", MaxPlayers="4", Overview=LONG)),
    (2, "MS-DOS", "Duke Nukem II", dict(ReleaseYear="1993", CommunityRating="4", CommunityRatingCount="50")),
    (3, "MS-DOS", "Descent", dict(CommunityRatingCount="85")),
    (4, "MS-DOS", "Descent II", dict(CommunityRatingCount="68")),
    (5, "MS-DOS", "Zork I", dict(CommunityRatingCount="37")),
    (6, "Windows 3.X", "SkiFree", dict(CommunityRatingCount="22")),
    (7, "MS-DOS", "Maniac Mansion: Day of the Tentacle", dict(CommunityRatingCount="98")),
    (8, "MS-DOS", "The Secret of Monkey Island", dict(CommunityRatingCount="130")),
    (9, "MS-DOS", "Monkey Island 2: LeChuck's Revenge", dict(CommunityRatingCount="110")),
    (10, "MS-DOS", "SimCity", dict(CommunityRatingCount="90")),
    (11, "Windows 3.X", "SimCity", dict(CommunityRatingCount="10")),
    (12, "MS-DOS", "Command &amp; Conquer", dict(CommunityRatingCount="75")),
    (13, "MS-DOS", "Dr. Riptide", dict(Developer="Pack\tMedia &#66;&#x72;&#xF8;", CommunityRating="5.5", CommunityRatingCount="-3")),
    (14, "Sega Saturn", "Quake", dict(CommunityRatingCount="900")),
    (15, "MS-DOS", "Ultima VII: The Black Gate", dict(CommunityRatingCount="33")),
    (16, "MS-DOS", "Ultima VII: Part Two: Serpent Isle", dict(CommunityRatingCount="20")),
    (17, "MS-DOS", "Rogue", dict(ReleaseYear="1983", CommunityRatingCount="4")),
    (18, "MS-DOS", "Rogue", dict(ReleaseYear="1984", CommunityRatingCount="29")),
    # What comes with Windows, and the likes of it by others.
    (19, "MS-DOS", "Animated Clock", dict(CommunityRatingCount="1", Developer="FLIX")),
    (20, "MS-DOS", "Hoyle: Volume 2: Solitaire", dict(CommunityRatingCount="3", Developer="Sierra On-Line")),
    (21, "Windows 3.X", "Microsoft Solitaire", dict(Developer="Microsoft", Publisher="Microsoft")),
    (22, "Windows 3.X", "Cruel Solitaire", dict(CommunityRatingCount="5", Developer="Ken Sykes", Publisher="Microsoft")),
    (23, "Windows 3.X", "Microsoft Hearts Network", dict(Developer="Microsoft")),
    (24, "MS-DOS", "Minesweeper", dict(CommunityRatingCount="50", Developer="Somebody")),
    (25, "Windows 3.X", "Minesweeper", dict(CommunityRatingCount="3", Publisher="Microsoft Corporation")),
]
ALTS = [(8, "Monkey Island 1"), (8, "Monkey|Island"), (14, "Ranger"), (23, "Hearts"), (99, "Nobody")]
PICTURES = [(1, "Box - Back", "back.jpg", "World"), (1, "Box - Front", "de.jpg", "Germany"), (1, "Box - Front", "us.jpg", "North America"),
            (1, "Box - Front", "world.jpg", "World"), (1, "Screenshot - Gameplay", "play.png", "North America"),
            (1, "Screenshot - Game Title", "title.png", "Japan"), (2, "Screenshot - Gameplay", "duke2.png", ""),
            (2, "Box - Front", "../../up.jpg", ""), (3, "Box - Front", "a b.jpg", ""), (4, "Box - Front", ".hidden", ""),
            (14, "Box - Front", "saturn.jpg", "")]
MATCH = [("D|Duke Nukem 3D", 1), ("D|duke nukem 3d", 1), ("D|Duke Nukem 2", 2), ("D|Descent", 3), ("D|Descent II (3Dfx)", 4), ("D|Zork 1", 5),
         ("D|Zork I", 5), ("D|Ski Free", 6), ("D|Day of the Tentacle", 7), ("D|Monkey Island", 8), ("D|Monkey Island 1", 8),
         ("D|Monkey Island 2", 9), ("D|SimCity", 10), ("W|SimCity", 11), ("D|Command and Conquer", 12), ("D|Dr Riptide", 13),
         ("D|Ultima VII", 15), ("D|Serpent Isle", 16), ("D|Part Two", 16), ("D|Rogue", 18), ("D|Quake", 0), ("D|Norton Utilities", 0), ("D|", 0), ("D|The", 0), ("D|()", 0),
         # M: a Windows program that says it is Microsoft's.
         ("M|Clock", 0), ("W|Clock", 19), ("M|Solitaire", 21), ("M|Microsoft Solitaire", 21), ("W|Solitaire", 20), ("M|Hearts", 23),
         ("M|Minesweeper", 25), ("M|Rogue", 0), ("M|Microsoft", 0), ("M|", 0)]
SEARCH = [("D|duke", "1 2"), ("D|duke nuk", "1 2"), ("D|ultima serp", "16"), ("D|simcity", "10 11"), ("W|simcity", "11 10"), ("D|island", "8 9"),
          ("D|descent", "3 4"), ("D|zzz", ""), ("D|", "")]
FIELDS = {  # id: fields of the kept line, by place
    1: {1: "D", 2: "Duke Nukem 3D", 4: "1996-01-29", 5: "3D Realms", 6: "GT", 7: "Shooter", 8: "4", 9: "442", 10: "176", 11: "us.jpg", 12: "title.png"},
    2: {4: "1993", 9: "400", 11: "", 12: "duke2.png"}, 3: {11: ""}, 4: {11: ""}, 6: {1: "W"}, 8: {3: "Monkey Island 1|Monkey Island"},
    12: {2: "Command & Conquer"}, 13: {5: "Pack Media Br\u00f8", 9: "0", 10: "0"},
}
# The names real folders have, and LaunchBox's for them, for --zip.
REAL = [("Monkey Island", "The Secret of Monkey Island"), ("Day of the Tentacle", "Maniac Mansion: Day of the Tentacle"),
        ("Serpent Isle", "Ultima VII: Part Two: Serpent Isle: The Silver Seed"), ("Space Quest IV", "Space Quest IV: Roger Wilco and the Time Rippers"),
        ("Redguard (3Dfx)", "The Elder Scrolls Adventures: Redguard"), ("Descent II (3Dfx)", "Descent II"), ("Dark Forces", "Star Wars: Dark Forces"),
        ("Commander Keen 4", "Commander Keen 4: Secret of the Oracle"), ("Warcraft II", "Warcraft II: Tides of Darkness"), ("Zork I", "Zork I"),
        ("Ultima VII", "Ultima VII: The Black Gate"), ("Tomb Raider (3Dfx)", "Tomb Raider"), ("Tetris", "Tetris (1986)"), ("Ski Free", "SkiFree"),
        ("Frogger", "The Official Frogger"), ("X-COM", "X-COM: UFO Defense"), ("Comanche", "Comanche: Maximum Overkill"),
        ("Lighthouse", "Lighthouse: The Dark Being")] + [(n, n) for n in (
            "DOOM", "Heretic", "Duke Nukem 3D", "Quake", "Wolfenstein 3D", "Descent", "Tyrian", "Tyrian 2000", "Jazz Jackrabbit", "Dangerous Dave",
            "Pinball Fantasies", "Tomb Raider Gold", "Paratrooper", "Sopwith", "Alley Cat", "Digger", "Jumpman", "Karateka", "Lode Runner", "Pango",
            "Rogue", "Carmageddon", "Command & Conquer", "Screamer 2", "Minesweeper")]

CONTROLS = [
    ("every system is kept", BUILD, 'strcmp(field(F_PLATFORM), "Windows 3.X")', '!field(F_PLATFORM)[0]'),
    ("text is dropped where a piece ends", BUILD, "add(&b.f[b.want], p, (size_t)(stop - p));", "if (to) add(&b.f[b.want], p, (size_t)(stop - p));"),
    ("a tag is dropped where a piece ends", BUILD, "        if (to) { b.in_tag ^= 1; b.ntag = 0; stop++; }", "        b.ntag = 0;\n        if (to) { b.in_tag ^= 1; stop++; }"),
    ("entities are left as they are", BUILD, "    plain(t);\n", ""),
    ("any file name will do", BUILD, " || !file_ok(field(F_FILE))", ""),
    ("the last picture is taken", BUILD, "rank <= g->rank[which]", "0"),
    ("Roman numbers stay letters", COMMON, "if (in) n = word_done(out, at, n);\n    out[n] = 0;", "out[n] = 0;"),
    ("the system does not count", COMMON, "    if ((x->dos == dos) != (y->dos == dos)) return x->dos == dos;\n    return x", "    return x"),
    ("votes do not count", COMMON, "    return x->votes > y->votes;", "    return 0;"),
    ("one side of a colon is no name", COMMON, "tier = memcmp(e->key, k, (size_t)n) ? -1 : e->part;", "tier = e->part || memcmp(e->key, k, (size_t)n) ? -1 : 0;"),
    ("Microsoft's programs are any game of the name", COMMON, "    if (microsoft(maker)) {", "    if (0) {"),
    ("...or anybody's of just that name", COMMON, "(microsoft(x->developer) || microsoft(x->publisher)) && ", ""),
    ("...and Microsoft counts in a name", COMMON, "memcmp(e->key, MS, (size_t)pre) ? pre : 0;", "memcmp(e->key, MS, (size_t)pre) ? 0 : 0;"),
    ("a line with fields missing is taken", COMMON, "if (!(f[i] = cut(&line, '\\t'))) return 1;", "f[i] = cut(&line, '\\t');"),
]


def database(path, pad):
    """The .zip; `pad` spaces before the first record move every later byte against the 4 KB pieces."""
    esc = lambda s: s if "&" in s and ";" in s else s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace('"', "&quot;")
    x = ['<?xml version="1.0" standalone="yes"?>\n<!-- a <Game> in a comment -->\n<LaunchBox>\n' + " " * pad]
    for i, platform, name, f in GAMES:
        f = {"Name": name, **f, "Platform": platform, "DatabaseID": str(i), "ESRB": "<!not read>".strip("<>!")}
        x.append("  <Game>\n" + "".join(f"    <{k}>{esc(v)}</{k}>\n" for k, v in f.items()) + "    <Notes />\n  </Game>\n")
    x.append("  <Platform>\n    <Name>MS-DOS</Name>\n  </Platform>\n")
    x += [f"  <GameAlternateName>\n    <AlternateName>{n}</AlternateName>\n    <DatabaseID>{i}</DatabaseID>\n    <Region />\n  </GameAlternateName>\n" for i, n in ALTS]
    x += [f"  <GameImage>\n    <DatabaseID>{i}</DatabaseID>\n    <FileName>{n}</FileName>\n    <Type>{t}</Type>\n    <Region>{r}</Region>\n  </GameImage>\n"
          for i, t, n, r in PICTURES]
    x.append("</LaunchBox>\n")
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("Metadata.xml", "".join(x))


def compile_check(tmp, edits):
    """The driver over the two files, edits a list of (file, old, new), with what they call."""
    kapp, inc = hostcheck.kappend(tmp)
    shim = os.path.join(tmp, "shim")
    for h in ("kcrc", "kutf8"):
        hostcheck.write(shim, h + ".h", f'#include "{ROOT}/kernel/include/api/{h}.h"\n')
    own = [hostcheck.stage(tmp, rel, edits=[(o, n) for f, o, n in edits if f == rel], apply=True, tool="gameinfo_hostcheck") for rel in (BUILD, COMMON)]
    drv = hostcheck.write(tmp, "driver.c", DRIVER) or os.path.join(tmp, "driver.c")
    libs = [os.path.join(ROOT, "userland/libs/base", f) for f in ("uzip.c", "uinflate.c", "upartfile.c")] + [os.path.join(ROOT, "kernel/lib/kcrc.c")]
    exe = os.path.join(tmp, "check")
    cmd = ["gcc", "-O1", "-g", "-D_GNU_SOURCE", "-fsanitize=address,undefined", "-Wall", "-Wno-unused-parameter", "-o", exe, drv, *own, *libs, *kapp,
           "-I" + inc, "-I" + shim, "-I" + os.path.join(ROOT, "userland"), "-I" + os.path.join(ROOT, "userland/libs"),
           "-idirafter", os.path.join(ROOT, "kernel/include/abi")]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        sys.exit("gameinfo_hostcheck: compile failed:\n" + r.stderr)
    return exe


def ask(exe, what, file, lines=()):
    r = subprocess.run([exe, what, file], input="".join(x + "\n" for x in lines), capture_output=True, text=True)
    return r.stdout.split("\n")[:-1] if r.returncode == 0 else [f"exit {r.returncode}: {r.stderr[:300]}"]


def check(edits=(), pads=24):
    """What is wrong, a line each."""
    bad = []
    with tempfile.TemporaryDirectory() as tmp:
        exe = compile_check(tmp, edits)
        db, kept, first = os.path.join(tmp, "m.zip"), os.path.join(tmp, "games"), None
        rnd = random.Random(5)
        for pad in [0] + [rnd.randrange(1, 4096) for _ in range(pads)]:
            database(db, pad)
            r = subprocess.run([exe, "build", db, kept], capture_output=True, text=True)
            data = open(kept, "rb").read()
            if r.returncode or r.stdout.strip() != str(len(GAMES) - 1):
                return bad + [f"building at {pad}: {r.stdout.strip()} {r.stderr[:200]}"]
            first = first or data
            if data != first:
                return bad + [f"moved by {pad} bytes, the kept file is another"]
        head, rest = first.split(b"\n", 1)
        size = int(head.split()[3])
        lines = {int(ln.split("\t")[0]): ln.split("\t") for ln in rest[:size].decode().splitlines()}
        for i, want in FIELDS.items():
            bad += [f"game {i}'s field {k}: {lines.get(i, [''] * 15)[k]!r}, not {v!r}" for k, v in want.items() if lines.get(i, [""] * 15)[k] != v]
        at, n = int(lines[1][13]), int(lines[1][14])
        if rest[size + at:size + at + n].decode() != LONG.strip():
            bad.append(f"the description is not what it was: {rest[size + at:size + at + 60]!r}")
        for what, cases in (("match", MATCH), ("search", SEARCH)):
            got = ask(exe, what, kept, [c for c, _ in cases])
            bad += [f"{what} {c!r}: {g}, not {w}" for (c, w), g in zip(cases, got + ["nothing"] * len(cases)) if g != str(w)]
        # Damaged: nothing may crash, whatever is answered.
        broken = [first[:k] for k in (0, 5, len(head), len(head) + 40, len(first) // 2)] + [
            first.replace(b"\t", b" ", 9), first.replace(b"\t0\t", b"\t-5\t"), first.replace(b"\t%d\t%d\n" % (at, n), b"\t99999999\t%d\n" % n),
            b"gameinfo 1 5 99999999999\nx", b"gameinfo 1 1 3\n1\t\n"]
        for k, data in enumerate(broken):
            with open(kept, "wb") as f:
                f.write(data)
            for what in ("read", "match"):
                got = ask(exe, what, kept, ["D|duke nukem 3d"])
                if got and got[0].startswith("exit"):
                    bad.append(f"damaged file {k}, {what}: {got[0]}")
    return bad


def real(zip_path):
    with tempfile.TemporaryDirectory() as tmp:
        exe, kept = compile_check(tmp, []), os.path.join(tmp, "games")
        print("  kept:", subprocess.run([exe, "build", zip_path, kept], capture_output=True, text=True).stdout.strip(), "games")
        names = {ln.split("\t")[0]: ln.split("\t")[2] for ln in open(kept, encoding="utf-8", errors="replace").read().split("\n") if ln.count("\t") == 14}
        got = ask(exe, "match", kept, ["D|" + n for n, _ in REAL])
    bad = [f"{n}: {names.get(g, 'nothing')}, not {w}" for (n, w), g in zip(REAL, got) if names.get(g) != w]
    print(f"  {len(REAL) - len(bad)} of {len(REAL)} real names")
    return bad


def control(c):
    return check([(c[1], c[2], c[3])], pads=6)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--positive-control", action="store_true", help="break each rule in a copy; every one must go RED")
    ap.add_argument("--zip", help="the real Metadata.zip: 43 real folders' names against it too")
    args = ap.parse_args()
    if args.positive_control:
        red = 0
        for c, (ok, fails, _) in zip(CONTROLS, hostcheck.run_parallel(control, CONTROLS)):
            red += bool(ok and fails)
            print(f"  {'RED  ' if ok and fails else 'green' if ok else 'ERROR'} {c[0]}: {(fails[0] if fails else '') if ok else fails}"[:200])
        print(f"gameinfo_hostcheck: positive control: {red} of {len(CONTROLS)} RED")
        return 0 if red == len(CONTROLS) else 1
    fails = hostcheck.stale_controls([(c[0], c[1], c[2]) for c in CONTROLS]) + check() + (real(args.zip) if args.zip else [])
    for f in fails:
        print("  FAIL", f)
    print(f"gameinfo_hostcheck: {'FAIL' if fails else 'PASS'}, {len(MATCH)} names, {len(SEARCH)} searches, {len(GAMES)} games")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
