#!/usr/bin/env python3
"""Check lib/uzip and lib/utar against Python's zipfile, tarfile and gzip, on the HOST.

BOTH DIRECTIONS, against an implementation that shares no code with
userland/libs/ -- the uimg_codec_hostcheck.py rule. An archive writer
checked only by this repo's own reader passes whenever the two share a
mistake (a CRC over the wrong bytes, a tar checksum summed with the
field in, a central directory offset one header off), and such an
archive opens here and nowhere else.

  WRITE: the C writers make .zip (store and every deflate level), .tar
         and .tar.gz of a tree with nested folders, an empty file, a
         binary file, a name over 100 bytes (a ustar prefix) and one
         that only a GNU long-name member can hold; zipfile and tarfile
         must read every member back byte for byte, zipfile's testzip()
         must find no bad CRC, and gzip must inflate the stream whole.
         Modes and dates that no default gives go in and come back out.
  READ:  Python writes .zip (stored and deflated, with folder records),
         .tar in GNU and in PAX format (long names both ways), .tar.gz
         and a lone .gz; the C readers must list every member at its
         size and extract each one byte for byte; a tar on stdin is known
         by its bytes. A gzip file of several members is read as one.
  ADD:   one member of Python's .zip is replaced; the others, one packed
         with a method this does not read and one whose sizes follow its
         data among them, and the archive's comment stay as they were.

    python3 tools/hostchecks/archive_hostcheck.py
    python3 tools/hostchecks/archive_hostcheck.py --positive-control

The positive control breaks the tar header checksum and the zip CRC and
expects both writer families to go red. Needs gcc.
"""

# lib/uzip and lib/utar against Python's zipfile, tarfile and gzip,
# both ways; gcc and the standard library only.
RUNNER = {
    "name": "archive_host",
    "covers": "zip/tar/gzip both ways against Python",
    "parallel": True,
}

import argparse
import gzip
import io
import os
import random
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
ROOT = toolpath.REPO
from harness import Results  # noqa: E402

UMASK = os.umask(0o022)
os.umask(UMASK)

DRIVER = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "base/uzip.h"
#include "base/utar.h"
#include "base/uinflate.h"
#include <fcntl.h>
#include <unistd.h>

static int list_zip(void *c, const struct uzip_entry *e) {
    (void)c; printf("%lu\t%o\t%lld\t%s\n", e->size, e->mode, (long long)e->mtime, e->name); return 0;
}
static int list_tar(void *c, const struct utar_entry *e) {
    (void)c; printf("%llu\t%o\t%lld\t%s\n", e->size, e->mode, (long long)e->mtime, e->name); return 0;
}
static int drop(void *c, const char *name) { return !strcmp(name, c); }
static int gz_put(void *c, const uint8_t *d, size_t n) { return fwrite(d, 1, n, c) != n; }
int main(int argc, char **argv) {
    char err[256] = "";
    int rc = 0;
    if (argc >= 5 && !strcmp(argv[1], "zip")) {           // zip OUT LEVEL (f|d) NAME SRC ...
        struct uzip_writer w;
        if ((rc = uzip_create_begin(&w, argv[2], err, sizeof err))) goto out;
        int level = atoi(argv[3]);
        for (int i = 4; i + 2 < argc + 1 && i < argc; i += 3) {
            if (argv[i][0] == 'd') rc = uzip_add_dir(&w, argv[i + 1], argv[i + 2], err, sizeof err);
            else rc = uzip_add_file(&w, argv[i + 1], argv[i + 2], level, 0, 0, err, sizeof err);
            if (rc) { uzip_create_abort(&w); goto out; }
        }
        rc = uzip_create_end(&w, err, sizeof err);
    } else if (argc >= 5 && !strcmp(argv[1], "tar")) {    // tar OUT GZ LEVEL (f|d) NAME SRC ...
        struct utar_writer w;
        if ((rc = utar_create_begin(&w, argv[2], atoi(argv[3]), atoi(argv[4]), err, sizeof err))) goto out;
        for (int i = 5; i < argc; i += 3) {
            if (argv[i][0] == 'd') rc = utar_add_dir(&w, argv[i + 1], argv[i + 2], err, sizeof err);
            else rc = utar_add_file(&w, argv[i + 1], argv[i + 2], 0, 0, err, sizeof err);
            if (rc) { utar_create_abort(&w); goto out; }
        }
        rc = utar_create_end(&w, err, sizeof err);
    } else if (argc == 3 && !strcmp(argv[1], "lzip")) {
        rc = uzip_list(argv[2], list_zip, 0, err, sizeof err);
    } else if (argc == 3 && !strcmp(argv[1], "ltar")) {
        rc = utar_list(argv[2], 0, list_tar, 0, err, sizeof err);
    } else if (argc == 2 && !strcmp(argv[1], "ltarpipe")) {      // stdin, whatever it is
        struct utar_opts o = { .from_fd = 1, .fd = 0 };
        rc = utar_list("stdin", &o, list_tar, 0, err, sizeof err);
    } else if (argc == 5 && !strcmp(argv[1], "addzip")) {        // addzip ZIP NAME SRC: put NAME in, replacing it
        struct uzip_writer w;
        if ((rc = uzip_create_begin(&w, argv[2], err, sizeof err))) goto out;
        rc = uzip_copy_from(&w, argv[2], drop, argv[3], err, sizeof err);
        if (!rc) rc = uzip_add_file(&w, argv[3], argv[4], 32, 0, 0, err, sizeof err);
        if (rc) { uzip_create_abort(&w); goto out; }
        rc = uzip_create_end(&w, err, sizeof err);
    } else if (argc == 4 && !strcmp(argv[1], "gunzip")) {        // gunzip IN OUT
        static unsigned char b[1 << 22];
        static struct uinflate_scratch sc;
        FILE *f = fopen(argv[2], "rb"), *t = fopen(argv[3], "wb");
        size_t n = fread(b, 1, sizeof b, f);
        rc = uinflate(b, n, UINFLATE_GZIP, &sc, gz_put, t, 0);
        if (rc) snprintf(err, sizeof err, "%s", uinflate_error());
        fclose(f);
        fclose(t);
    } else if (argc == 5 && !strcmp(argv[1], "xzip")) {
        rc = uzip_extract(argv[2], argv[3], argv[4], 0, 0, err, sizeof err);
    } else if (argc == 5 && !strcmp(argv[1], "xtar")) {
        rc = utar_extract(argv[2], argv[3], argv[4], 0, 0, err, sizeof err);
    } else {
        fprintf(stderr, "usage\n");
        return 2;
    }
out:
    if (rc) { fprintf(stderr, "rc %d: %s\n", rc, err); return 1; }
    return 0;
}
'''

SABOTAGE = [
    ("userland/libs/base/utar.c", "    oct(h + 148, 7, sum);", "    oct(h + 148, 7, sum + 1);"),
    ("userland/libs/base/uzip.c", "    e->crc = KCRC32_FINAL(kcrc32_update(KCRC32_INIT, raw, n));",
     "    e->crc = kcrc32_update(KCRC32_INIT, raw, n);"),
]


def build(tmp, sabotage):
    shim = os.path.join(tmp, "shim")
    os.makedirs(shim, exist_ok=True)
    with open(os.path.join(shim, "kcrc.h"), "w") as f:
        f.write('#include "%s"\n' % os.path.join(ROOT, "kernel", "include", "api", "kcrc.h"))
    srcs = {p: os.path.join(ROOT, p) for p in
            ("userland/libs/base/uzip.c", "userland/libs/base/utar.c", "userland/libs/base/uinflate.c",
             "userland/libs/base/upartfile.c")}
    if sabotage:
        for path, old, new in SABOTAGE:
            text = open(os.path.join(ROOT, path)).read()
            if text.count(old) != 1:
                sys.exit(f"positive control: {path} no longer has the line it breaks")
            broken = os.path.join(tmp, os.path.basename(path))
            with open(broken, "w") as f:
                f.write(text.replace(old, new))
            srcs[path] = broken
    drv = os.path.join(tmp, "driver.c")
    with open(drv, "w") as f:
        f.write(DRIVER)
    exe = os.path.join(tmp, "arc")
    cmd = ["gcc", "-O1", "-D_GNU_SOURCE", "-fsanitize=address,undefined", "-Wall", "-Wno-unused-parameter", "-o", exe, drv, *srcs.values(),
           os.path.join(ROOT, "kernel", "lib", "kcrc.c"),
           "-I" + shim, "-I" + os.path.join(ROOT, "userland"), "-I" + os.path.join(ROOT, "userland", "libs"),
           "-idirafter", os.path.join(ROOT, "kernel", "include", "abi")]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        sys.exit("build failed:\n" + r.stderr)
    return exe


def make_tree(base):
    """The members every WRITE check archives: name -> bytes (None = folder)."""
    rnd = random.Random(1234)
    long_prefixed = "deep/" + "p" * 60 + "/" + "q" * 70 + ".txt"        # > 100, splits at a '/'
    long_gnu = "n" * 180 + ".bin"                                          # one component > 100
    files = {
        "docs/": None,
        "docs/notes.txt": ("SaunaOS archive check\n" * 400).encode(),
        "docs/empty.txt": b"",
        "random.bin": bytes(rnd.getrandbits(8) for _ in range(70000)),
        # Real prose, where the levels can differ at all: the random file
        # is stored at every level and the repeated one is trivial.
        "docs/drivers.md": open(os.path.join(ROOT, "docs", "decisions", "drivers.md"), "rb").read(),
        "deep/": None,
        "deep/" + "p" * 60 + "/": None,
        long_prefixed: b"prefix + name\n",
        long_gnu: bytes(range(256)) * 9,
    }
    for name, data in files.items():
        if data is None:
            os.makedirs(os.path.join(base, name), exist_ok=True)
        else:
            path = os.path.join(base, name)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)
    # Modes and dates that no default gives, folders last: a file made in one moves its date.
    for i, name in enumerate(sorted(files, reverse=True)):
        path = os.path.join(base, name)
        os.chmod(path, 0o750 if files[name] is None else (0o755, 0o640, 0o600)[i % 3])
        os.utime(path, (STAMP + 86400 * i,) * 2)
    return files


STAMP = 1700000001   # odd: a DOS date alone would lose the second


def meta(base, name):
    st = os.stat(os.path.join(base, name))
    return st.st_mode & 0o777, int(st.st_mtime)


def args_for(files, base):
    out = []
    for name, data in files.items():
        out += ["d" if data is None else "f", name, os.path.join(base, name)]
    return out


def run(exe, *a):
    return subprocess.run([exe, *map(str, a)], capture_output=True, text=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--positive-control", action="store_true",
                    help="break the tar checksum and the zip CRC; the writers must go red")
    args = ap.parse_args()
    res = Results()
    tmp = tempfile.mkdtemp(prefix="archive_hostcheck.")
    try:
        exe = build(tmp, args.positive_control)
        tree = os.path.join(tmp, "tree")
        files = make_tree(tree)
        wanted = {n: d for n, d in files.items() if d is not None}

        # --- WRITE: ours, read by Python ---------------------------------
        sizes = {}
        for level in (0, 4, 32, 512):
            out = os.path.join(tmp, f"w{level}.zip")
            r = run(exe, "zip", out, level, *args_for(files, tree))
            ok = r.returncode == 0
            detail = r.stderr.strip()
            if ok:
                try:
                    with zipfile.ZipFile(out) as z:
                        bad = z.testzip()
                        got = {i.filename: z.read(i) for i in z.infolist() if not i.is_dir()}
                        dirs = {i.filename for i in z.infolist() if i.is_dir()}
                        modes = {i.filename: i.external_attr >> 16 & 0o777 for i in z.infolist()}
                    ok = (bad is None and got == wanted and {"docs/", "deep/"} <= dirs and
                          modes == {n: meta(tree, n)[0] for n in files})
                    detail = f"testzip {bad!r}, {len(got)} files, dirs {sorted(dirs)}"
                    sizes[level] = os.path.getsize(out)
                except Exception as e:      # noqa: BLE001 -- the reader's verdict, whatever it is
                    ok, detail = False, f"zipfile: {e}"
            res.check(f"zipfile reads our .zip at level {level} byte for byte, modes too", ok, detail)
        if len(sizes) == 4:
            res.check("...and the levels differ: store > fast > normal >= best",
                      sizes[0] > sizes[4] > sizes[32] >= sizes[512], f"{sizes}")

        for gz, ext in ((0, "tar"), (1, "tar.gz")):
            out = os.path.join(tmp, f"w.{ext}")
            r = run(exe, "tar", out, gz, 32, *args_for(files, tree))
            ok = r.returncode == 0
            detail = r.stderr.strip()
            if ok:
                try:
                    if gz:
                        gzip.decompress(open(out, "rb").read())   # the stream whole, CRC and size
                    with tarfile.open(out) as t:
                        got = {m.name: t.extractfile(m).read() for m in t.getmembers() if m.isfile()}
                        dirs = {m.name for m in t.getmembers() if m.isdir()}
                        metas = {m.name: (m.mode, int(m.mtime)) for m in t.getmembers()}
                    ok = (got == wanted and {"docs", "deep"} <= dirs and
                          metas == {n.rstrip("/"): meta(tree, n) for n in files})
                    detail = f"{len(got)} files, missing {sorted(set(wanted) - set(got))[:2]}"
                except Exception as e:      # noqa: BLE001
                    ok, detail = False, f"tarfile/gzip: {e}"
            res.check(f"tarfile reads our .{ext} byte for byte, long names, modes and dates too", ok, detail)

        # --- READ: Python's, read by ours --------------------------------
        fixtures = {}
        zp = os.path.join(tmp, "py.zip")
        with zipfile.ZipFile(zp, "w") as z:
            z.writestr("folder/", b"")
            z.writestr(zipfile.ZipInfo("folder/stored.txt"), b"stored member\n" * 50)
            z.writestr("folder/deflated.bin", wanted["random.bin"], compress_type=zipfile.ZIP_DEFLATED)
        fixtures["zip"] = (zp, {"folder/stored.txt": b"stored member\n" * 50,
                                "folder/deflated.bin": wanted["random.bin"]})
        for fmt, label in ((tarfile.GNU_FORMAT, "gnu"), (tarfile.PAX_FORMAT, "pax")):
            for comp in ("", "gz"):
                path = os.path.join(tmp, f"py-{label}.tar" + (".gz" if comp else ""))
                with tarfile.open(path, "w:" + comp, format=fmt) as t:
                    for name, data in wanted.items():
                        info = tarfile.TarInfo(name)
                        info.size = len(data)
                        t.addfile(info, io.BytesIO(data))
                fixtures[f"{label} tar{'.gz' if comp else ''}"] = (path, wanted)
        gp = os.path.join(tmp, "notes.txt.gz")
        with open(gp, "wb") as f:
            f.write(gzip.compress(wanted["docs/notes.txt"]))
        fixtures["lone .gz"] = (gp, {"notes.txt": wanted["docs/notes.txt"]})

        for label, (path, members) in fixtures.items():
            lister = "lzip" if label == "zip" else "ltar"
            r = run(exe, lister, path)
            listed = {}
            for line in r.stdout.splitlines():
                size, _, _, name = line.split("\t", 3)
                if not name.endswith("/"):
                    listed[name] = int(size)
            want_sizes = {n: len(d) for n, d in members.items()}
            res.check(f"our reader lists Python's {label}: every member at its size",
                      r.returncode == 0 and listed == want_sizes,
                      r.stderr.strip() or f"missing {sorted(set(want_sizes) - set(listed))[:2]}")
            bad = []
            for name, data in members.items():
                out = os.path.join(tmp, "x.out")
                x = run(exe, "xzip" if label == "zip" else "xtar", path, name, out)
                if x.returncode or open(out, "rb").read() != data:
                    bad.append(name if not x.returncode else f"{name}: {x.stderr.strip()}")
            res.check("...and extracts each byte for byte", not bad, f"{bad[:2]}")

        # --- modes and dates back in ---------------------------------------
        for label, make, lister in (("zip", ("zip", 32), "lzip"), ("tar.gz", ("tar", 1, 32), "ltar")):
            out = os.path.join(tmp, "meta." + label)
            r = run(exe, make[0], out, *make[1:], *args_for(files, tree))
            r = run(exe, lister, out)
            got = {}
            for line in r.stdout.splitlines():
                _, mode, mtime, name = line.split("\t", 3)
                got[name] = (int(mode, 8), int(mtime))
            res.check(f"our reader gives a .{label}'s modes and dates, to the second",
                      got == {n: meta(tree, n) for n in files}, str(sorted(got.items()))[:200])
            victim = "docs/notes.txt"
            x = os.path.join(tmp, "x.meta")
            run(exe, "xzip" if label == "zip" else "xtar", out, victim, x)
            st = os.stat(x)
            res.check("...and an extracted file has both",
                      (st.st_mode & 0o777, int(st.st_mtime)) == (meta(tree, victim)[0] & ~UMASK, meta(tree, victim)[1]),
                      f"{st.st_mode & 0o777:o} {st.st_mtime}")

        # --- pipes: a tar known by its bytes, not its name ------------------
        for name, path in (("a tar", "py-gnu.tar"), ("a .tar.gz", "py-pax.tar.gz")):
            with open(os.path.join(tmp, path), "rb") as f:
                r = subprocess.run([exe, "ltarpipe"], stdin=f, capture_output=True, text=True)
            names = {ln.split("\t", 3)[3] for ln in r.stdout.splitlines()}
            res.check(f"{name} on stdin is listed", r.returncode == 0 and names == set(wanted), r.stderr.strip())

        # --- a zip added to: the rest carried over, whatever it is ----------
        az = os.path.join(tmp, "add.zip")
        with zipfile.ZipFile(az, "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("keep.txt", b"kept\n" * 100)
            z.writestr("lzma.txt", b"a method we do not read\n" * 50, compress_type=zipfile.ZIP_LZMA)
            z.writestr("old.txt", b"old\n")
            with z.open(zipfile.ZipInfo("streamed.txt"), "w", force_zip64=False) as f:
                f.write(b"streamed\n")
            z.comment = b"the archive's own comment"
        with open(az, "rb") as f:                        # a member whose sizes follow it (bit 3)
            buf = io.BytesIO()
            class NoSeek(io.RawIOBase):
                def writable(self): return True
                def write(self, b): return buf.write(b)
            with zipfile.ZipFile(NoSeek(), "w", zipfile.ZIP_DEFLATED) as z:
                z.writestr("bit3.txt", b"sizes after the data\n" * 30)
                z.writestr("old.txt", b"old\n")
        b3 = os.path.join(tmp, "bit3.zip")
        open(b3, "wb").write(buf.getvalue())
        new = os.path.join(tree, "docs/notes.txt")
        for path, keep in ((az, {"keep.txt": b"kept\n" * 100, "lzma.txt": b"a method we do not read\n" * 50,
                                 "streamed.txt": b"streamed\n"}),
                           (b3, {"bit3.txt": b"sizes after the data\n" * 30})):
            r = run(exe, "addzip", path, "old.txt", new)
            detail = r.stderr.strip()
            ok = r.returncode == 0
            if ok:
                with zipfile.ZipFile(path) as z:
                    got = {n: z.read(n) for n in z.namelist()}
                    ok = (z.testzip() is None and len(z.namelist()) == len(got) and
                          got == {**keep, "old.txt": wanted["docs/notes.txt"]} and
                          z.comment == (b"the archive's own comment" if path == az else b""))
                    detail = str({n: len(d) for n, d in got.items()})
            res.check(f"{os.path.basename(path)}: one member replaced, the others and the comment kept", ok, detail)

        # --- a directory past 4 MiB, which a tree of long names makes --------
        big = os.path.join(tmp, "big.zip")
        with zipfile.ZipFile(big, "w") as z:
            for i in range(52000):
                z.writestr(zipfile.ZipInfo("a/tree/of/names/as/long/as/they/come/%05d.txt" % i), b"")
        r = run(exe, "lzip", big)
        res.check("a .zip of 52000 members is listed whole", r.returncode == 0 and r.stdout.count("\n") == 52000,
                  r.stderr.strip() or str(r.stdout.count("\n")))

        # --- a gzip file of many members, and what may follow one ------------
        many = os.path.join(tmp, "many.gz")
        parts = [b"one\n", b"", wanted["docs/drivers.md"], wanted["random.bin"]]
        whole = b"".join(gzip.compress(p) for p in parts)
        for what, tail, good in (("", b"", True), (" then zeroes", bytes(512), True), (" then rubbish", b"rubbish", False)):
            open(many, "wb").write(whole + tail)
            x = os.path.join(tmp, "many.out")
            r = run(exe, "gunzip", many, x)
            same = open(x, "rb").read() == b"".join(parts)
            res.check(f"four gzip members in one file{what} " + ("are read as one" if good else "is refused"),
                      (r.returncode == 0 and same) if good else r.returncode != 0, r.stderr.strip()[:120])

        # A damaged tar is refused, not walked into garbage.
        broken = os.path.join(tmp, "broken.tar")
        data = bytearray(open(fixtures["gnu tar"][0], "rb").read())
        data[148] ^= 0x01   # the first header's checksum
        open(broken, "wb").write(bytes(data))
        r = run(exe, "ltar", broken)
        res.check("a tar whose header checksum is wrong is refused", r.returncode != 0,
                  r.stderr.strip())
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return res.finish("archive_hostcheck")


if __name__ == "__main__":
    sys.exit(main())
