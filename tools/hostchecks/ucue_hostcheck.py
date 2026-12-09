#!/usr/bin/env python3
"""Check base/ucue.c and base/uiso.c's raw images -- a CD's .cue sheet and its 2352-byte sectors.

WHAT IS UNDER TEST. userland/libs/base/ucue.c, which reads a .cue for the disc
image readers (uiso, udrive, w16's CD-ROM drive), and userland/libs/base/uiso.c,
which must see a raw image (MODE1 or MODE2 form 1, 2352-byte sectors) as the ISO
inside it -- compiled with the host gcc under AddressSanitizer and UBSan beside
a small driver.

What it asserts:

  - SHEETS as real programs write them: a game's one BINARY file with a data
    track and audio tracks, INDEX 00 before INDEX 01, PREGAP and POSTGAP, a file
    a track (WAVE, MP3), names in quotes or bare, CRLF line ends, a file named
    in another case than the folder holds it, REM and CATALOG lines skipped --
    every track's number, mode, sector size, file and indexes as parsed
  - REFUSALS: a sheet with no TRACK (ENOEXEC), tracks out of order (dropped),
    a track with no INDEX 01 (dropped), a mode no sheet writes, a track
    starting before the one before it in its file, a refused FILE's tracks
  - ucue_data_file(): a sheet's first data track's file, a non-sheet as itself,
    a sheet whose first data track does not start its file refused
  - uiso: a cooked ISO (xorriso's), the same as raw MODE1 and MODE2 form 1, and
    a .cue naming the raw one all report the ISO's label; a raw image whose
    descriptor is damaged is no image
  - HOSTILE SHEETS: thousands of mutated copies, each parsed and freed, nothing
    read outside them

POSITIVE CONTROL (--positive-control): two edits to a copy of ucue.c -- INDEX
01 read as INDEX 00 (the parse goes wrong) and a quoted name's closing quote
not looked for (the mutations must go red under ASan, or the name come out
wrong) -- and one to uiso.c, the MODE2 data offset taken as MODE1's.

    python3 tools/hostchecks/ucue_hostcheck.py [--positive-control] [--iters N]

Exit status is non-zero on any violation. Needs gcc with ASan/UBSan and xorriso.
"""

# CD sheets and raw images: ucue.c's parse of real and hostile sheets, uiso.c on raw sectors. ~5 s.
RUNNER = {
    "covers": "CD .cue sheets and raw 2352-byte images: parsed, refused, fuzzed",
    "gate": True,
}

import argparse
import os
import random
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402

ROOT = hostcheck.ROOT
SAN = ("-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
       "-fno-sanitize-recover=all")

DRIVER = r"""
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "base/ucue.h"
#include "base/uiso.h"

static int sheet(const char *path) {
    struct ucue c;
    if (ucue_read(path, &c) < 0) { printf("refused %s\n", errno == ENOEXEC ? "ENOEXEC" : strerror(errno)); return 0; }
    for (int i = 0; i < c.nfiles; i++) {
        const char *b = strrchr(c.files[i].path, '/');
        printf("file %s %d\n", b ? b + 1 : c.files[i].path, c.files[i].type);
    }
    for (int i = 0; i < c.ntracks; i++) {
        const struct ucue_track *t = &c.tracks[i];
        printf("track %d %s %u file %d index %u %u gap %u %u\n", t->number, t->audio ? "audio" : "data", t->sector,
               t->file, t->index0, t->index1, t->pregap, t->postgap);
    }
    printf("audio %d\n", ucue_audio_tracks(&c));
    ucue_free(&c);
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "sheet")) return sheet(argv[2]);
    if (argc == 3 && !strcmp(argv[1], "data")) {
        int r;
        char *out = ucue_data_file(argv[2], &r);
        const char *b = out ? strrchr(out, '/') : 0;
        if (!out) printf("data refused\n");
        else printf("data %d %s\n", r, b ? b + 1 : out);
        free(out);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "iso")) {
        char label[64];
        int r = uiso_is_image(argv[2]);
        printf("iso %d label %s\n", r, uiso_label(argv[2], label, sizeof label) == 0 ? label : "-");
        return 0;
    }
    if (argc == 5 && !strcmp(argv[1], "fuzz")) {   // fuzz SHEET OUT N: N mutations of SHEET, each parsed
        FILE *f = fopen(argv[2], "rb");
        if (!f) return 2;
        static unsigned char base[65536];
        size_t n = fread(base, 1, sizeof base, f);
        fclose(f);
        srand(7);
        int iters = atoi(argv[4]);
        for (int k = 0; k < iters; k++) {
            static unsigned char m[65536];
            size_t len = n;
            memcpy(m, base, n);
            int edits = 1 + rand() % 8;
            for (int e = 0; e < edits; e++) {
                size_t at = len ? (size_t)rand() % len : 0;
                switch (rand() % 4) {
                case 0: m[at] = (unsigned char)rand(); break;
                case 1: m[at] = "\"\r\n :0123456789"[rand() % 15]; break;
                case 2: len = at; break;
                default: if (len < sizeof m - 1) { memmove(m + at + 1, m + at, len - at); m[at] = ' '; len++; } break;
                }
            }
            FILE *o = fopen(argv[3], "wb");
            if (!o) return 2;
            fwrite(m, 1, len, o);
            fclose(o);
            struct ucue c;
            if (ucue_read(argv[3], &c) == 0) {
                for (int i = 0; i < c.ntracks; i++)
                    if (c.tracks[i].file < 0 || c.tracks[i].file >= c.nfiles || c.tracks[i].index0 > c.tracks[i].index1)
                        { printf("bad track %d\n", i); return 3; }
                ucue_free(&c);
            }
            int sheet;
            free(ucue_data_file(argv[3], &sheet));
        }
        printf("fuzz %d\n", iters);
        return 0;
    }
    return 2;
}
"""

# (sheet text, files to make beside it, the driver's lines)
SHEETS = {
    "a game's one file": (
        'REM GENRE Game\r\nCATALOG 0000000000000\r\nFILE "WC2TOD.img" BINARY\r\n  TRACK 01 MODE1/2352\r\n'
        '    INDEX 01 00:00:00\r\n  TRACK 02 AUDIO\r\n    INDEX 00 14:25:17\r\n    INDEX 01 14:27:17\r\n'
        '  TRACK 03 AUDIO\r\n    INDEX 01 18:03:33\r\n',
        ["WC2TOD.img"],
        ["file WC2TOD.img 0", "track 1 data 2352 file 0 index 0 0 gap 0 0",
         "track 2 audio 2352 file 0 index 64892 65042 gap 0 0", "track 3 audio 2352 file 0 index 81258 81258 gap 0 0",
         "audio 2"]),
    "a file a track, bare names, gaps": (
        'FILE data.bin BINARY\n TRACK 1 MODE2/2352\n  INDEX 1 00:00:00\n  POSTGAP 00:02:00\n'
        'FILE "Track 02.wav" WAVE\n TRACK 2 AUDIO\n  PREGAP 00:02:00\n  INDEX 1 00:00:00\n'
        'FILE "track03.MP3" MP3\n TRACK 3 AUDIO\n  INDEX 1 00:00:10\n',
        ["data.bin", "Track 02.wav", "TRACK03.mp3"],
        ["file data.bin 0", "file Track 02.wav 2", "file TRACK03.mp3 2",
         "track 1 data 2352 file 0 index 0 0 gap 0 150", "track 2 audio 2352 file 1 index 0 0 gap 150 0",
         "track 3 audio 2352 file 2 index 10 10 gap 0 0", "audio 2"]),
    "no track": ('FILE "a.bin" BINARY\nREM nothing else\n', ["a.bin"], ["refused ENOEXEC"]),
    "out of order, no INDEX 01, a strange mode": (
        'FILE "a.bin" BINARY\n TRACK 02 AUDIO\n  INDEX 01 00:00:00\n TRACK 01 AUDIO\n  INDEX 01 00:01:00\n'
        ' TRACK 03 AUDIO\n  INDEX 00 00:02:00\n TRACK 04 MODE7/99\n  INDEX 01 00:03:00\n'
        ' TRACK 05 AUDIO\n  INDEX 01 00:04:00\n',
        ["a.bin"],
        ["file a.bin 0", "track 2 audio 2352 file 0 index 0 0 gap 0 0", "track 5 audio 2352 file 0 index 300 300 gap 0 0",
         "audio 2"]),
    "a refused FILE's track, a track going back in its file": (
        'FILE "a.bin" BINARY\n TRACK 01 MODE1/2352\n  INDEX 01 00:00:00\n TRACK 02 AUDIO\n  INDEX 01 00:01:00\n'
        ' TRACK 03 AUDIO\n  INDEX 01 00:00:10\nFILE "music/" WAVE\n TRACK 04 AUDIO\n  INDEX 01 00:00:00\n',
        ["a.bin"],
        ["file a.bin 0", "track 1 data 2352 file 0 index 0 0 gap 0 0", "track 2 audio 2352 file 0 index 75 75 gap 0 0",
         "audio 1"]),
}

CONTROLS = {
    "ucue.c": [("            else if (idx == 1) cur->index1 = (uint32_t)at;",
                "            else if (idx == 1) cur->index0 = (uint32_t)at;"),
               ("        for (s++; *s && *s != '\"'; s++)", "        for (s++; *s; s++)")],
    "uiso.c": [("    return mode == 1 ? 16 : 24;", "    return mode * 0 + 16;")],
}

failures = []


def check(name, ok, detail=""):
    print(f"  {'ok  ' if ok else 'FAIL'} {name}" + ("" if ok else f"\n        {detail}"))
    if not ok:
        failures.append(name)


def run(exe, *args):
    r = subprocess.run([exe, *args], capture_output=True, text=True, errors="replace")
    return r.returncode, r.stdout.splitlines(), r.stderr


def raw(cooked, mode):
    out = bytearray()
    for b in range(len(cooked) // 2048):
        f = b + 150
        bcd = lambda v: (v // 10) << 4 | v % 10   # noqa: E731
        head = b"\x00" + b"\xff" * 10 + b"\x00" + bytes([bcd(f // 4500), bcd(f // 75 % 60), bcd(f % 75), mode])
        sub = b"\x00" * 8 if mode == 2 else b""
        body = head + sub + cooked[b * 2048:(b + 1) * 2048]
        out += body + b"\x00" * (2352 - len(body))
    return bytes(out)


def sheets(exe, tmp):
    for name, (text, files, want) in SHEETS.items():
        d = os.path.join(tmp, name.replace(" ", "_").replace(",", ""))
        os.makedirs(d)
        for f in files:
            open(os.path.join(d, f), "wb").close()
        cue = os.path.join(d, "disc.cue")
        with open(cue, "w", newline="") as fh:
            fh.write(text)
        rc, out, err = run(exe, "sheet", cue)
        check(f"sheet: {name}", rc == 0 and out == want, f"got {out} {err.strip()[-300:]}\n        want {want}")


def images(exe, tmp):
    root = os.path.join(tmp, "isoroot")
    os.makedirs(root)
    with open(os.path.join(root, "A.TXT"), "w") as fh:
        fh.write("x\n")
    iso = os.path.join(tmp, "c.iso")
    subprocess.run(["xorriso", "-as", "mkisofs", "-quiet", "-V", "MADEDISC", "-o", iso, root], check=True,
                   capture_output=True)
    cooked = open(iso, "rb").read()
    for mode in (1, 2):
        with open(os.path.join(tmp, f"m{mode}.bin"), "wb") as fh:
            fh.write(raw(cooked, mode))
    with open(os.path.join(tmp, "m1.cue"), "w") as fh:
        fh.write('FILE "M1.BIN" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n'
                 '  TRACK 02 AUDIO\n    INDEX 01 00:10:00\n')
    with open(os.path.join(tmp, "late.cue"), "w") as fh:
        fh.write('FILE "m1.bin" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n'
                 '  TRACK 02 MODE1/2352\n    INDEX 01 00:10:00\n')
    for what, path in (("cooked .iso", iso), ("raw MODE1", f"{tmp}/m1.bin"), ("raw MODE2 form 1", f"{tmp}/m2.bin"),
                       ("its .cue", f"{tmp}/m1.cue")):
        rc, out, _ = run(exe, "iso", path)
        check(f"uiso: {what} is the ISO inside it", out == ["iso 1 label MADEDISC"], f"got {out}")
    rc, out, _ = run(exe, "data", f"{tmp}/m1.cue")
    check("ucue_data_file: a sheet's data file, named in another case", out == ["data 1 m1.bin"], f"got {out}")
    rc, out, _ = run(exe, "data", iso)
    check("ucue_data_file: an .iso is itself", out == ["data 0 c.iso"], f"got {out}")
    rc, out, _ = run(exe, "data", f"{tmp}/late.cue")
    check("ucue_data_file: a data track that does not start its file is refused", out == ["data refused"],
          f"got {out}")
    damaged = bytearray(raw(cooked, 1))
    damaged[16 * 2352 + 16 + 1] = ord("X")
    with open(os.path.join(tmp, "bad.bin"), "wb") as fh:
        fh.write(damaged)
    rc, out, _ = run(exe, "iso", f"{tmp}/bad.bin")
    check("uiso: a raw image with no descriptor is no image", out == ["iso 0 label -"], f"got {out}")


def fuzz(exe, tmp, iters):
    src = os.path.join(tmp, "fuzz.cue")
    with open(src, "w", newline="") as fh:
        fh.write(SHEETS["a game's one file"][0] + SHEETS["a file a track, bare names, gaps"][0])
    rc, out, err = run(exe, "fuzz", src, os.path.join(tmp, "m.cue"), str(iters))
    lines = err.strip().splitlines()
    detail = next((ln for ln in lines if "ERROR" in ln or "runtime error" in ln), lines[-1] if lines else str(out))
    check(f"fuzz: {iters} mutated sheets each parse or refuse", rc == 0 and out == [f"fuzz {iters}"], detail)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--positive-control", action="store_true")
    ap.add_argument("--iters", type=int, default=3000)
    args = ap.parse_args()
    if not shutil.which("xorriso"):
        sys.exit("ucue_hostcheck: needs xorriso")
    with tempfile.TemporaryDirectory(prefix="ucue-") as tmp:
        drv = hostcheck.write(tmp, "ucue_host.c", DRIVER)
        srcs = [drv]
        for f in ("ucue.c", "uiso.c"):
            srcs.append(hostcheck.stage(tmp, f"userland/libs/base/{f}", dest=f"base/{f}", edits=CONTROLS[f],
                                        apply=args.positive_control, tool="ucue_hostcheck"))
        srcs.append(os.path.join(ROOT, "userland/libs/base/ufile.c"))
        os.makedirs(os.path.join(tmp, "rt"), exist_ok=True)
        hostcheck.write(tmp, "rt/sys.h", SHIM_SYS_H)
        hostcheck.stage(tmp, "kernel/include/api/kutf8.h")   # alone: api/'s string.h would hide the host's
        exe = hostcheck.compile(tmp, "ucue_host", srcs, flags=SAN, includes=[tmp, os.path.join(ROOT, "userland/libs")],
                                tool="ucue_hostcheck")
        sheets(exe, tmp)
        images(exe, tmp)
        fuzz(exe, tmp, args.iters)
    if args.positive_control:
        print("\nucue_hostcheck: POSITIVE CONTROL -- %d check(s) went red%s" %
              (len(failures), "" if failures else " -- NONE: the check cannot see the break"))
        return 0 if failures else 1
    print("\nucue_hostcheck: %s" % ("PASS" if not failures else "%d FAILED" % len(failures)))
    return 1 if failures else 0


# base/ufile.c's calls over POSIX.
SHIM_SYS_H = r"""
#ifndef HOST_SYS_H
#define HOST_SYS_H
#include <stdint.h>
#include <stddef.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
struct sys_stat { uint64_t size; };
static inline int sys_stat(const char *p, struct sys_stat *st) {
    struct stat h;
    if (stat(p, &h)) return -1;
    st->size = (uint64_t)h.st_size;
    return 0;
}
static inline int sys_open(const char *p, int f) { (void)f; return open(p, O_RDONLY); }
static inline int64_t sys_read(int fd, void *b, size_t n) { return read(fd, b, n); }
static inline int sys_close(int fd) { return close(fd); }
#endif
"""

if __name__ == "__main__":
    sys.exit(main())
