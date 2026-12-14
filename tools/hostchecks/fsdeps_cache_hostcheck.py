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
And one that made a tool rerun EVERY time (2026-12-12, pager_test): a
file the tool rewrote and read back is stored as it is after the run,
not as the run's Hasher saw it before -- with why a tool runs, in
one line (`explain()`) and between two passes (`changed_between()`).

And the kernel keyed per tool by the objects its guests ran (kcover.py):
  - an object's hash leaves out its debug sections and .comment, so a
    line-number-only edit changes nothing, while a .text and a .rela.text
    change are seen;
  - the link map's input sections, a wrapped long name among them, and
    not the discarded ones listed before the memory map;
  - a guest's addresses mapped to objects through each boot's KASLR delta;
  - a tool whose coverage is missing keys on the whole kernel, and one
    with coverage reruns for its own objects only, named by `--why`.

`--positive-control` hashes the gzip files without decompressing, keeps
a stamp array's padding as it is, records every listing, stores with
the run's own Hasher, hashes debug sections and skips relocations, drops
the wrapped map lines and the KASLR delta, and keys a tool without
coverage on no kernel, so every check above but the plainly-different
ones fails.
"""

RUNNER = {
    "covers": "gui_regress's input cache: gzip files by content, stamps masked (a dirty build's too), build-output "
              "listings ignored, a rewritten file stored as it is after the run, why a tool runs, kernel objects "
              "hashed without debug sections, the link map, coverage through the KASLR delta, the whole-kernel "
              "fallback",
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
import kcover  # noqa: E402
import re  # noqa: E402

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


def stored_hash(control, check):
    """A host file the run's Hasher hashed before the tool rewrote it is stored as it is now; and why a
    tool runs, against its newest entry and between its two newest."""
    rel = "build/fsdeps-hostcheck-store.%d" % os.getpid()
    path = os.path.join(REPO, rel)
    real_dir, real_hasher = fsdeps_cache.cache_dir, fsdeps_cache.Hasher
    with tempfile.TemporaryDirectory() as d:
        fsdeps_cache.cache_dir = lambda: d
        try:
            with open(path, "w") as f:
                f.write("the screenshot of the run before")
            run = real_hasher()
            run.host(rel)                                   # the check before the tool runs
            with open(path, "w") as f:
                f.write("the screenshot this run took")
            if control:
                fsdeps_cache.Hasher = lambda: run
            fsdeps_cache.store("t", "k", [], [rel], run, "c1", 1.0, "s")
            fsdeps_cache.Hasher = real_hasher
            e = fsdeps_cache.load("t")
            check("a file the tool rewrote is stored as it is after the run, not as the run first hashed it",
                  bool(e) and not fsdeps_cache.stale_inputs(e[0], "k", real_hasher()))
            with open(path, "w") as f:
                f.write("a third picture")
            why = fsdeps_cache.explain(e, "k", real_hasher())
            check("why a tool runs names its first changed input", why == f"host file {rel}", why)
            fsdeps_cache.store("t", "k", [], [rel], real_hasher(), "c2", 1.0, "s")
            e = fsdeps_cache.load("t")
            diff = fsdeps_cache.changed_between(e[0], e[1]) if len(e) > 1 else []
            check("two passes compared name the input that differed", diff == [f"host file {rel}"], diff)
        finally:
            fsdeps_cache.cache_dir, fsdeps_cache.Hasher = real_dir, real_hasher
            os.unlink(path)


OBJ_SRC = """\
extern int f(int), g(int);
static const char msg[] = "a string in .rodata";
int a(int x) { return f(x) + RET; }
int b(int x) { return g(x) + (int)sizeof msg; }
"""


def section_hashing(control, check):
    """Real objects from gcc -g: a moved line and a changed comment hash the same, .text and .rela.text
    changes do not."""
    real = kcover.SKIP_SECTIONS
    if control:
        kcover.SKIP_SECTIONS = re.compile(r"^\.rela")   # hashes the debug sections, skips relocations
    try:
        with tempfile.TemporaryDirectory() as d:
            def obj(name, src):
                # One source name in a folder each: the name is in .symtab, as a kernel object's is.
                os.makedirs(os.path.join(d, name))
                with open(os.path.join(d, name, "x.c"), "w") as f:
                    f.write(src)
                subprocess.run(["gcc", "-g", "-O2", "-c", "x.c", "-o", "x.o"], cwd=os.path.join(d, name),
                               check=True)
                return os.path.join(d, name, "x.o")
            base = obj("base", "#define RET 1\n" + OBJ_SRC)
            moved = obj("moved", "#define RET 1\n\n\n\n" + OBJ_SRC)          # lines only
            comment = obj("comment", "#define RET 1 /* another */\n" + OBJ_SRC)
            code = obj("code", "#define RET 2\n" + OBJ_SRC)
            with open(base, "rb") as f:
                raw = bytearray(f.read())
            with open(moved, "rb") as f:
                check("(the moved-lines object differs as a file)", f.read() != bytes(raw))
            # .rela.text with one addend changed, every other byte the same
            secs = kcover._sections(bytes(raw))
            rela = [x for x in secs if x[0] == ".rela.text"]
            relocs = os.path.join(d, "relocs.o")
            if rela:
                off = rela[0][3] + 16                     # the first Elf64_Rela's r_addend
                raw[off] ^= 0x10
                with open(relocs, "wb") as f:
                    f.write(raw)
            h = lambda p: kcover.section_hash(p)[0]
            check("an object with its lines moved hashes the same", h(base) == h(moved))
            check("...and with a comment changed", h(base) == h(comment))
            check("a .text change is a change", h(base) != h(code))
            check("a .rela.text change is a change", bool(rela) and h(base) != h(relocs))
            check("an object with code says so", kcover.section_hash(base)[1])
    finally:
        kcover.SKIP_SECTIONS = real


MAP_TEXT = """\
Discarded input sections

 .text          0x0000000000000000       0x40 build/gone.o

Memory Configuration

Linker script and memory map

LOAD build/kernel/arch/x86_64/boot.o
LOAD build/a.o
LOAD build/b.o
                0x0000000000100000                . = 0x100000
.text           0x0000000000101000      0x300
 *(.text)
 .text          0x0000000000101000      0x100 build/kernel/arch/x86_64/boot.o
                0x0000000000101000                _start
 .text          0x0000000000101100      0x100 build/a.o
 *fill*         0x0000000000101200       0x10
 .text.unlikely
                0x0000000000101210       0xf0 build/b.o
.debug_info     0x0000000000000000     0x1000
 .debug_info    0x0000000000000000      0x800 build/a.o
"""


def map_and_coverage(control, check):
    real_rest = kcover._IN_REST
    if control:
        kcover._IN_REST = re.compile(r"(?!)")        # a wrapped name's address line read as nothing
    try:
        m = kcover.parse_map(MAP_TEXT)
    finally:
        kcover._IN_REST = real_rest
    got = [(hex(a), hex(b), o) for a, b, o in m.ranges]
    want = [("0x101000", "0x101100", "build/kernel/arch/x86_64/boot.o"), ("0x101100", "0x101200", "build/a.o"),
            ("0x101210", "0x101300", "build/b.o")]
    check("the map's input sections, a wrapped name's too, and not the discarded or debug ones", got == want, got)
    check("the map's LOAD lines are its objects", m.objects == ["build/a.o", "build/b.o",
                                                                "build/kernel/arch/x86_64/boot.o"], m.objects)

    m = kcover.parse_map(MAP_TEXT)
    # Before the delta the image runs at its link address; after it, at link + delta.
    # 0x40000000 is outside the image (a module, firmware): ignored.
    kcov = "V1\nB\n101010\n101120\nD 2000000\n2101220\n40000000\n"
    if control:
        kcov = "\n".join(l for l in kcov.split("\n") if not l.startswith("D ")) + "\n"
    ran, why = kcover.objects_ran([kcov], m)
    check("addresses map to objects through the boot's KASLR delta",
          ran == {"build/kernel/arch/x86_64/boot.o", "build/a.o", "build/b.o"}, (ran, why))
    ran, why = kcover.objects_ran(["V1\nB\nD 2000000\n2101205\n"], m)
    check("an address in the image but in no input section makes the coverage unusable", ran is None, ran)
    ran, why = kcover.objects_ran([], m)
    check("no coverage file is unusable coverage", ran is None and why == "no coverage file", (ran, why))


def kernel_fallback(control, check):
    """Stored entries against a kernel whose objects are faked: a tool without coverage keys on the
    whole kernel; one with coverage reruns for its own objects only."""
    objs = {"build/a.o": "A1", "build/b.o": "B1"}
    kernel = ["K1"]
    H = fsdeps_cache.Hasher
    saved = (H.kobj, H.kernel_whole, H.kmap, H.kernel_global_object, H.kernel_part, fsdeps_cache.cache_dir)
    H.kobj = lambda self, rel: (objs[rel], True)
    H.kernel_whole = lambda self: kernel[0]
    H.kmap = lambda self: True
    H.kernel_global_object = lambda self, rel: False
    if control:
        real_part = saved[4]
        H.kernel_part = lambda self, ran: real_part(self, ran if ran is not None else set())
    with tempfile.TemporaryDirectory() as d:
        fsdeps_cache.cache_dir = lambda: d
        try:
            ran, why = kcover.objects_ran(kcover.read_dir(os.path.join(d, "none")), kcover.parse_map(MAP_TEXT))
            fsdeps_cache.store("nocov", "k", [], [], H(), "c1", 1.0, "s", kernel_ran=ran)
            fsdeps_cache.store("cov", "k", [], [], H(), "c1", 1.0, "s", kernel_ran={"build/a.o"})
            nocov, cov = fsdeps_cache.load("nocov"), fsdeps_cache.load("cov")
            check("a tool whose coverage file is missing records the whole kernel",
                  nocov and "whole" in nocov[0].get("kernel", {}), nocov and nocov[0].get("kernel"))
            objs["build/b.o"] = "B2"                    # an object neither tool ran
            kernel[0] = "K2"
            check("...and reruns when the kernel changes anywhere",
                  bool(fsdeps_cache.stale_inputs(nocov[0], "k", H())))
            check("a tool with coverage does not rerun for an object it never ran",
                  not fsdeps_cache.stale_inputs(cov[0], "k", H()))
            objs["build/a.o"] = "A2"
            why = fsdeps_cache.stale_inputs(cov[0], "k", H())
            check("...and reruns for one it ran, named", why == ["kernel object build/a.o"], why)
            fsdeps_cache.store("cov", "k", [], [], H(), "c2", 1.0, "s", kernel_ran={"build/a.o"})
            e = fsdeps_cache.load("cov")
            diff = fsdeps_cache.changed_between(e[0], e[1]) if len(e) > 1 else []
            check("two passes compared name the kernel object that differed",
                  diff == ["kernel object build/a.o"], diff)
        finally:
            (H.kobj, H.kernel_whole, H.kmap, H.kernel_global_object, H.kernel_part,
             fsdeps_cache.cache_dir) = saved


CHECKS = [0]


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--positive-control", action="store_true")
    a = ap.parse_args()
    fails = []

    def check(what, ok, detail=""):
        CHECKS[0] += 1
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

    stored_hash(a.positive_control, check)
    section_hashing(a.positive_control, check)
    map_and_coverage(a.positive_control, check)
    kernel_fallback(a.positive_control, check)

    got = listings(a.positive_control)
    check("build/'s top and a scratch home under build/hostui/root are no host input",
          "build/" not in got and SCRATCH + "/" not in got, sorted(got))
    check("a deeper build/ folder and tools/ still are", STABLE + "/" in got and "tools/" in got, sorted(got))

    if fails:
        print(f"fsdeps_cache_hostcheck: FAILED -- {len(fails)} check(s)")
        return 1
    print(f"fsdeps_cache_hostcheck: ok -- {CHECKS[0]} checks")
    return 0


if __name__ == "__main__":
    sys.exit(main())
