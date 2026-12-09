#!/usr/bin/env python3
"""gui_regress's input cache hashes what a tool read, not when or where it was made.

    python3 tools/hostchecks/fsdeps_cache_hostcheck.py
    python3 tools/hostchecks/fsdeps_cache_hostcheck.py --positive-control   # must FAIL

Three cases, each one that made the cache rerun every tool with nothing
changed (2026-12-09, docs/decisions/workflow.md):
  - a gzip file holding a stamp (/install/kernel.bin is the kernel
    gzipped) hashes by what it holds: compressed at two different times,
    or holding two different commit ids, it hashes the same; different
    contents hash differently, and a gzip file with no stamp keeps its raw
    bytes, so the same payload re-encoded is a change;
  - the build's stamps are masked: two files that differ only in the
    commit id hash the same; and a clean build's and a "-dirty" build's
    stamps, each in an array of the fixed size (SAUNAOS_STAMP_ARRAY), hash
    the same -- the longer id leaves less padding, which is hashed as one
    NUL -- while a change after the padding, a zeroed object after the
    array growing, or a NUL run after no stamp growing, is still a change;
  - a listing whose names change from run to run (build/'s top, the
    scratch homes under build/hostui/root) is no host input, while one
    elsewhere -- deeper build/, seed/, tools/ -- still is.

`--positive-control` hashes the gzip files without decompressing, keeps
a stamp array's padding as it is, and records every listing, so the gzip, the
dirty-build and the listing checks fail.
"""

RUNNER = {
    "covers": "gui_regress's input cache: gzip files by content, stamps masked (a dirty build's too), build-output "
              "listings ignored",
    "gate": True,
}

import argparse  # noqa: E402
import gzip  # noqa: E402
import zlib  # noqa: E402
import io  # noqa: E402
import json  # noqa: E402
import os  # noqa: E402
import subprocess  # noqa: E402
import sys  # noqa: E402
import tempfile  # noqa: E402
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import fsdeps_cache  # noqa: E402
import hostdeps  # noqa: E402

REPO = toolpath.REPO


def gz(data, mtime):
    buf = io.BytesIO()
    with gzip.GzipFile(fileobj=buf, mode="wb", mtime=mtime) as f:
        f.write(data)
    return buf.getvalue()


SCRATCH = "build/hostui/root/fsdeps-hostcheck.%d" % os.getpid()   # a scratch home, as uitest makes
STABLE = "build/fsdeps-hostcheck.%d" % os.getpid()                 # a deeper build/ folder: an input


def listings(control):
    """The folders a child Python recorded after listing build/, a scratch home, a deeper build/
    folder and tools/ (the two build/ folders made here, so a clean clone has them)."""
    for p in (SCRATCH, STABLE):
        os.makedirs(os.path.join(REPO, p), exist_ok=True)
    with tempfile.TemporaryDirectory() as d:
        code = ("import sys; sys.path.insert(0, %r); import hostdeps\n" % os.path.join(REPO, "tools/lib")
                + ("hostdeps._volatile_listing = lambda rel: False\n" if control else "")
                + "hostdeps.install(%r)\nimport os\n" % d
                + "".join("os.listdir(%r)\n" % os.path.join(REPO, p) for p in ("build", SCRATCH, STABLE, "tools")))
        try:
            subprocess.run([sys.executable, "-c", code], cwd=REPO, check=True)
        finally:
            for p in (SCRATCH, STABLE):
                os.rmdir(os.path.join(REPO, p))
        got = set()
        for f in os.listdir(d):
            with open(os.path.join(d, f)) as fh:
                doc = json.load(fh)
            got.update(p for p in (doc if isinstance(doc, list) else doc.get("files", doc.get("paths", [])))
                       if p.endswith("/"))
        return got


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--positive-control", action="store_true")
    a = ap.parse_args()
    fails = []

    def check(what, ok, detail=""):
        print(f"  {'ok  ' if ok else 'FAIL'}  {what}" + (f"  ({detail})" if detail and not ok else ""))
        if not ok:
            fails.append(what)

    # Stamps as the build has them, with two fake ids for the masking case.
    fsdeps_cache._STAMPS = [b"0123456ff", b"0123456aa"]
    with tempfile.TemporaryDirectory() as d:
        def put(name, data):
            p = os.path.join(d, name)
            with open(p, "wb") as f:
                f.write(data)
            return p
        body = b"\x7fELF kernel " * 400 + b"SaunaOS (0123456ff) built"
        if a.positive_control:
            real = zlib.decompressobj
            zlib.decompressobj = lambda *a: (_ for _ in ()).throw(zlib.error("control"))
        h1 = fsdeps_cache.file_hash(put("a.gz", gz(body, 1_000_000)))
        h2 = fsdeps_cache.file_hash(put("b.gz", gz(body, 2_000_000)))
        h3 = fsdeps_cache.file_hash(put("c.gz", gz(body + b"!", 1_000_000)))
        h4 = fsdeps_cache.file_hash(put("d.gz", gz(body.replace(b"0123456ff", b"0123456aa"), 1_000_000)))
        plain = b"a fixture with no stamp " * 200
        r1 = fsdeps_cache.file_hash(put("e.gz", gzip.compress(plain, compresslevel=9, mtime=0)))
        r2 = fsdeps_cache.file_hash(put("f.gz", gzip.compress(plain, compresslevel=1, mtime=0)))
        if a.positive_control:
            zlib.decompressobj = real
        check("a stamped file gzipped at two times hashes the same", h1 == h2)
        check("...and gzipped holding two different commit ids hashes the same", h1 == h4)
        check("different contents gzipped hash differently", h1 != h3)
        check("a gzip file with no stamp, re-encoded, is a change", r1 != r2)
        m1 = fsdeps_cache.file_hash(put("m1", b"head SaunaOS (0123456ff) tail"))
        m2 = fsdeps_cache.file_hash(put("m2", b"head SaunaOS (0123456aa) tail"))
        check("two files differing only in the commit id hash the same", m1 == m2)

        # A clean and a dirty build: the banner in a fixed-size array, other data after it.
        def build(bid, stamp, after=b"\x55next object"):
            banner = b"SaunaOS 0.7.0-dev (" + bid + b") built " + stamp
            n = fsdeps_cache.STAMP_BYTES
            return b"code " * 50 + banner + b"\0" * (n - len(banner)) + after + b"\0" * 8
        unpad = fsdeps_cache._unpad
        try:
            if a.positive_control:
                fsdeps_cache._unpad = lambda data, stamps: data
            fsdeps_cache._STAMPS = [b"0123456ff", b"2026-12-09 18:00:01"]
            c1 = fsdeps_cache.file_hash(put("clean", build(b"0123456ff", b"2026-12-09 18:00:01")))
            c3 = fsdeps_cache.file_hash(put("changed", build(b"0123456ff", b"2026-12-09 18:00:01",
                                                             b"\x56next object")))
            # A zeroed object after the array, grown past STAMP_BYTES from the stamp: a change.
            c4 = fsdeps_cache.file_hash(put("zeros", build(b"0123456ff", b"2026-12-09 18:00:01",
                                                           b"\0" * 64 + b"\x55next object")))
            fsdeps_cache._STAMPS = [b"0123456aa-dirty", b"0123456aa", b"2026-12-09 19:30:45"]
            c2 = fsdeps_cache.file_hash(put("dirty", build(b"0123456aa-dirty", b"2026-12-09 19:30:45")))
        finally:
            fsdeps_cache._unpad = unpad
            fsdeps_cache._STAMPS = None
        check("a clean and a dirty build's fixed-size stamp arrays hash the same", c1 == c2)
        check("...and a change after the padding is still a change", c1 != c3)
        check("...and a zeroed object after the array, grown past the stamp's reach, is still a change",
              c1 != c4)
        z1 = fsdeps_cache.file_hash(put("z1", b"no stamp here" + b"\0" * 10 + b"x"))
        z2 = fsdeps_cache.file_hash(put("z2", b"no stamp here" + b"\0" * 12 + b"x"))
        check("a NUL run after no stamp keeps its length", z1 != z2)

    got = listings(a.positive_control)
    check("build/'s top and a scratch home under build/hostui/root are no host input",
          "build/" not in got and SCRATCH + "/" not in got, sorted(got))
    check("a deeper build/ folder and tools/ still are", STABLE + "/" in got and "tools/" in got, sorted(got))

    if fails:
        print(f"fsdeps_cache_hostcheck: FAILED -- {len(fails)} check(s)")
        return 1
    print("fsdeps_cache_hostcheck: ok -- 11 checks")
    return 0


if __name__ == "__main__":
    sys.exit(main())
