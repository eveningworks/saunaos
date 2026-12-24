#!/usr/bin/env python3
"""Check userland/libs/base/uinflate.c's compressor against Python's zlib, on the HOST.

WHAT IT CHECKS. Hundreds of seeded inputs -- noise, runs, prose, few
symbols, matches at every distance, and counts that need codes past
deflate's 15 bits -- at sizes on both sides of a match's, a block's and
the window's edge, each packed raw, as zlib or as gzip in pieces, at
every level. Python must unpack each to the same bytes, and so must our
own decoder; both run under AddressSanitizer and UBSan. Then:

  * a LIVE stream (udeflate_sync(), remoted's) decodes piece by piece;
  * noise costs a few bytes, never an eighth (stored blocks);
  * this repository's prose comes out near gzip's own size: 5% over
    zlib's level 6, where one fixed code was 27% over.

    python3 tools/hostchecks/deflate_hostcheck.py
    python3 tools/hostchecks/deflate_hostcheck.py --positive-control

The positive control runs twice, once letting a code pass deflate's 15
bits -- the round trips must go red -- and once never picking the dynamic
code -- the size must.
Needs gcc.
"""

RUNNER = {
    "name": "deflate_host",
    "covers": "the compressor against zlib: seeded inputs, every level, the size it reaches",
    "parallel": True,
}

import argparse
import concurrent.futures
import gzip
import os
import random
import shutil
import subprocess
import sys
import tempfile
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
ROOT = toolpath.REPO
from harness import Results  # noqa: E402

CASES = 320
SOURCE = os.path.join(ROOT, "userland/libs/base/uinflate.c")

# deflate IN OUT raw|zlib|gz|sync LEVEL PIECE; decodes its own output too.
DRIVER = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "base/uinflate.h"
static struct uinflate_scratch sc;
int main(int argc, char **v) {
    if (argc != 6) return 9;
    FILE *f = fopen(v[1], "rb");
    fseek(f, 0, SEEK_END);
    size_t n = (size_t)ftell(f), out = 0, len = 0, i = 0, piece = (size_t)atol(v[5]);
    rewind(f);
    unsigned char *b = malloc(n + 1);
    if (fread(b, 1, n, f) != n) return 9;
    fclose(f);
    int level = atoi(v[4]), rc = 0;
    size_t cap = udeflate_bound(n) + (n / piece + 2) * 256;
    unsigned char *z = malloc(cap), *back = malloc(n + 1);
    int gz = !strcmp(v[3], "gz"), sync = !strcmp(v[3], "sync");
    enum uinflate_wrap w = gz ? UINFLATE_GZIP : !strcmp(v[3], "raw") ? UINFLATE_RAW : sync ? UINFLATE_ZLIB_OPEN : UINFLATE_ZLIB;
    struct udeflate_gz g = { .level = (enum udeflate_level)level };
    struct udeflate_stream s = { 0 };
    if (!gz && !sync) rc = udeflate_level_into(b, n, w, (enum udeflate_level)level, z, udeflate_bound(n), &out);
    else do {
        // Room for exactly what the bound promises: a piece that needs more is a failure.
        size_t k = n - i < piece ? n - i : piece;
        rc = gz ? udeflate_gz_piece(&g, b + i, k, i + k == n, z + out, udeflate_bound(k) + 64, &len)
                : udeflate_sync(&s, b + i, k, z + out, udeflate_bound(k) + 64, &len);
        out += len;
        i += k;
    } while (!rc && i < n);
    if (rc) { printf("packing: %d %s\n", rc, uinflate_error()); return 1; }
    rc = uinflate_into(z, out, w, &sc, back, n, &len);
    if (rc || len != n || memcmp(back, b, n)) { printf("our own decoder: %d %s\n", rc, rc ? uinflate_error() : "other bytes"); return 2; }
    f = fopen(v[2], "wb");
    fwrite(z, 1, out, f);
    fclose(f);
    free(b); free(z); free(back);
    return 0;
}
'''

SABOTAGE = [
    ("    for (; total > (1u << max); total--) {", "    for (; total > (1u << (max + 1)); total--) {"),
    ("        fixed = as_fixed <= as_dynamic;", "        fixed = 1; (void)as_dynamic;"),
]

SIZES = (0, 1, 2, 3, 4, 5, 257, 258, 259, 260, 1000, 32767, 32768, 32769, 65535, 65536, 65537, 131071)


def fibonacci(r):
    """Counts whose best code is 23 bits deep: past deflate's 15."""
    a, b, out = 1, 1, []
    for i in range(24):
        out += [i] * a
        a, b = b, a + b
    r.shuffle(out)
    return bytes(out)


def matches(r, n):
    out = bytearray(r.randbytes(60))
    while len(out) < n:
        if r.random() < 0.6:
            d, k = r.randrange(1, min(len(out), 40000) + 1), r.randrange(3, 300)
            piece = bytes(out[len(out) - d:][:k])
            out += (piece * (k // len(piece) + 1))[:k]
        else:
            out += r.randbytes(r.randrange(1, 20))
    return bytes(out[:n])


def make(seed, prose):
    r = random.Random(seed)
    n = r.choice(SIZES + (r.randrange(300000),) * 6)
    kind = seed % 7
    if kind == 0:
        return r.randbytes(n)
    if kind == 1:
        return bytes([r.randrange(256)]) * n
    if kind == 2:
        at = r.randrange(max(1, len(prose) - n))
        return prose[at:at + n]
    if kind == 3:
        return bytes(r.choices(range(r.choice((2, 3, 20, 60))), k=n))
    if kind == 4:
        return matches(r, n)
    if kind == 5:
        return b"".join(bytes([i]) * (1 << min(i, 14)) for i in range(20))[:n]
    return fibonacci(r)


def unpack(mode, z):
    if mode == "gz":
        return gzip.decompress(z)
    if mode == "sync":
        return zlib.decompressobj().decompress(z)
    return zlib.decompress(z, -15 if mode == "raw" else 15)


def build(tmp, sabotage):
    src = SOURCE
    if sabotage:
        text = open(SOURCE).read()
        old, new = sabotage
        if text.count(old) != 1:
            sys.exit(f"positive control: uinflate.c no longer has the line it breaks: {old.strip()}")
        text = text.replace(old, new)
        src = os.path.join(tmp, "uinflate.c")
        open(src, "w").write(text)
    drv, exe = os.path.join(tmp, "driver.c"), os.path.join(tmp, "deflate")
    open(drv, "w").write(DRIVER)
    r = subprocess.run(["gcc", "-O2", "-g", "-Wall", "-fsanitize=address,undefined", "-fno-sanitize-recover", "-o", exe,
                        drv, src, os.path.join(ROOT, "kernel/lib/kcrc.c"), "-I" + os.path.join(ROOT, "userland/libs"),
                        "-idirafter", os.path.join(ROOT, "kernel/include/api"),
                        "-idirafter", os.path.join(ROOT, "kernel/include/abi")], capture_output=True, text=True)
    if r.returncode:
        sys.exit("build failed:\n" + r.stderr)
    return exe


def run(res, sabotage):
    tmp = tempfile.mkdtemp(prefix="deflate_hostcheck.")
    try:
        exe = build(tmp, sabotage)
        prose = b"".join(open(os.path.join(ROOT, "docs", p), "rb").read()
                         for p in ("decisions/drivers.md", "decisions/build.md", "conventions/shell.md"))

        def pack(name, data, mode, level, piece):
            """(the packed bytes, why not)"""
            src, out = os.path.join(tmp, name), os.path.join(tmp, name + ".z")
            open(src, "wb").write(data)
            r = subprocess.run([exe, src, out, mode, str(level), str(piece)], capture_output=True, text=True)
            z = open(out, "rb").read() if r.returncode == 0 else b""
            os.unlink(src)
            if r.returncode == 0:
                os.unlink(out)
            return z, (r.stdout + r.stderr)[:300] if r.returncode else ""

        def one(seed):
            r = random.Random(seed + 1000000)
            data = make(seed, prose)
            mode = r.choice(("raw", "zlib", "gz", "gz", "sync"))
            level = r.choice((1, 4, 8, 16, 32, 128, 512))
            piece = r.choice((65536, 262144, 5000 if len(data) < 60000 else 40000))
            what = f"seed {seed}: {len(data)} bytes, {mode}, level {level}, pieces of {piece}"
            z, why = pack(f"c{seed}", data, mode, level, piece)
            if why:
                return mode, f"{what}: {why}"
            try:
                return mode, "" if unpack(mode, z) == data else f"{what}: Python unpacks other bytes"
            except Exception as e:      # noqa: BLE001 -- the reader's verdict, whatever it is
                return mode, f"{what}: Python: {e}"

        with concurrent.futures.ThreadPoolExecutor(4) as ex:
            got = list(ex.map(one, range(CASES)))
        for mode in ("raw", "zlib", "gz", "sync"):
            bad = [w for m, w in got if m == mode and w]
            res.check(f"{mode}: Python and our decoder unpack every one of {sum(m == mode for m, _ in got)}",
                      not bad, f"{len(bad)} bad: {bad[0]}" if bad else "")
        z, why = pack("noise", random.Random(5).randbytes(200000), "raw", 32, 65536)
        res.check("noise grows by less than 100 bytes in 200000", not why and len(z) < 200100, why or str(len(z)))
        z, why = pack("prose", prose, "zlib", 32, 65536)
        ref = len(zlib.compress(prose, 6))
        res.check("prose is within 5% of zlib's level 6", not why and len(z) <= ref * 1.05,
                  why or f"{len(z)} against {ref}, from {len(prose)}")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--positive-control", action="store_true", help="break the compressor; the checks must go red")
    args = ap.parse_args()
    res = Results()
    for sabotage in SABOTAGE if args.positive_control else [None]:
        if sabotage:
            print(f"-- broken: {sabotage[1].strip()}")
        run(res, sabotage)
    return res.finish("deflate_hostcheck")


if __name__ == "__main__":
    sys.exit(main())
