#!/usr/bin/env python3
"""A build stamp compiled as a string literal, or in an array not of the fixed stamp size.

WHAT IT REFUSES
---------------
An object whose `.d` names one of the generated stamp headers
(kernel/include/api/version.h, build_date.h, build_stamp.h) and holds the
stamp's bytes -- the commit id, the full SHA, the build date or time -- in
a section flagged SHF_MERGE|SHF_STRINGS (`.rodata.str1.1`); or in a data
symbol whose size is not SAUNAOS_STAMP_BYTES (version.h's
SAUNAOS_STAMP_ARRAY): an array sized by its string grows with a "-dirty"
id and moves everything after it, which masking cannot undo either.

WHY
---
GNU ld tail-merges such sections: a shorter string that ends another is
stored inside it. A test's "ff" landed inside the commit id "0cc6fd4ff"
(under the commit before, inside "net-ddeeff"), so a pointer in the
kernel moved with no kernel change, and gui_regress's input cache, which
masks the stamp's bytes but cannot unmove a string, reran every tool
(tools/lib/fsdeps_cache.py; docs/decisions/workflow.md). An array goes to
plain `.rodata`, which is never merged, and SAUNAOS_STAMP_ARRAY (version.h)
gives it one fixed size, so a longer id moves nothing after it --
kernel/core/kversion.c and userland/libs/base/ubuild.h hold the stamps
that way.

WAIVER: `stamp-ok: <why>` in the object's own source file.

    python3 tools/checks/check_stamps.py        # after `make all`; exit 1 naming each object
    python3 tools/checks/check_stamps.py -v     # every object looked at

Needs the build: it reads build/'s .d files and objects (as check_deps.py
does), and skips quietly when there is none.
"""

import argparse
import os
import re
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path

REPO = toolpath.REPO
BUILD = os.path.join(REPO, "build")
HEADERS = ("kernel/include/api/version.h", "kernel/include/api/build_date.h",
           "kernel/include/api/build_stamp.h")
MACROS = ("SAUNAOS_BUILD_ID", "SAUNAOS_SOURCE_URL", "SAUNAOS_BUILD_DATE", "SAUNAOS_BUILD_STAMP")
SHF_MERGE, SHF_STRINGS = 0x10, 0x20
WAIVER = "stamp-ok:"


def stamp_values():
    """The stamps the headers hold now, as bytes: the commit id ("-dirty" off), the full SHA, the
    date and the time. The objects are the last build's, which preflight's `make all` just made."""
    out = set()
    for rel in HEADERS:
        try:
            text = open(os.path.join(REPO, rel), encoding="utf-8").read()
        except OSError:
            continue
        for m in re.finditer(r'#define\s+(\w+)\s+"([^"]*)"', text):
            if m.group(1) not in MACROS:
                continue
            v = m.group(2)
            if m.group(1) == "SAUNAOS_BUILD_ID":
                v = v.split("-")[0]
            elif m.group(1) == "SAUNAOS_SOURCE_URL":
                sha = re.search(r"[0-9a-f]{40}", v)
                v = sha.group(0) if sha else ""
            if len(v) >= 7 and v != "unknown":
                out.add(v.encode())
    return sorted(out, key=len, reverse=True)


def merged_sections(path):
    """(name, bytes) of each SHF_MERGE|SHF_STRINGS section of an ELF64 object; [] if it is not one."""
    try:
        data = open(path, "rb").read()
    except OSError:
        return []
    if data[:4] != b"\x7fELF" or data[4] != 2:
        return []
    shoff, = struct.unpack_from("<Q", data, 0x28)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 0x3A)
    secs = []
    for i in range(shnum):
        name, typ, flags, _addr, off, size = struct.unpack_from("<IIQQQQ", data, shoff + i * shentsize)
        secs.append((name, typ, flags, off, size))
    _, _, _, stroff, _ = secs[shstrndx]
    out = []
    for name, typ, flags, off, size in secs:
        if typ == 1 and flags & SHF_MERGE and flags & SHF_STRINGS:   # PROGBITS
            end = data.index(b"\0", stroff + name)
            out.append((data[stroff + name:end].decode(errors="replace"), data[off:off + size]))
    return out


def _sections(data):
    """(name offset, type, flags, file offset, size, link) of each section of an ELF64 object."""
    shoff, = struct.unpack_from("<Q", data, 0x28)
    shentsize, shnum, _ = struct.unpack_from("<HHH", data, 0x3A)
    out = []
    for i in range(shnum):
        name, typ, flags, _addr, off, size, link = struct.unpack_from("<IIQQQQI", data, shoff + i * shentsize)
        out.append((name, typ, flags, off, size, link))
    return out


def odd_sized(path, stamps, want):
    """(symbol, size, stamp) for each data symbol of an ELF64 object that holds a stamp at a size other
    than `want`."""
    try:
        data = open(path, "rb").read()
    except OSError:
        return []
    if data[:4] != b"\x7fELF" or data[4] != 2:
        return []
    secs = _sections(data)
    out = []
    for _, typ, _, off, size, link in secs:
        if typ != 2:                                                  # SHT_SYMTAB
            continue
        stroff = secs[link][3]
        for k in range(size // 24):
            name, info, _other, shndx, value, ssize = struct.unpack_from("<IBBHQQ", data, off + k * 24)
            if info & 0xF != 1 or not 0 < shndx < len(secs):          # STT_OBJECT in a real section
                continue
            soff, ssz = secs[shndx][3], secs[shndx][4]
            if secs[shndx][1] != 1 or value + ssize > ssz:            # PROGBITS
                continue
            body = data[soff + value:soff + value + ssize]
            hit = next((s for s in stamps if s in body), None)
            if hit and ssize != want:
                end = data.index(b"\0", stroff + name)
                out.append((data[stroff + name:end].decode(errors="replace"), ssize, hit.decode()))
    return out


def stamp_bytes():
    """SAUNAOS_STAMP_BYTES as version.h defines it, or None."""
    try:
        text = open(os.path.join(REPO, HEADERS[0]), encoding="utf-8").read()
    except OSError:
        return None
    m = re.search(r"#define\s+SAUNAOS_STAMP_BYTES\s+(\d+)", text)
    return int(m.group(1)) if m else None


def stamped_objects():
    """(object, its source) for every object whose .d names a stamp header."""
    for root, dirs, files in os.walk(BUILD):
        for f in files:
            if not f.endswith(".d"):
                continue
            d = os.path.join(root, f)
            try:
                deps = open(d, encoding="utf-8", errors="replace").read()
            except OSError:
                continue
            # By file name: a program built against a copy (the SDK's sysroot) names the copy. Another
            # project's version.h matches too, and can hold none of these bytes.
            if not any(re.search(r"(^|[\s/])" + re.escape(os.path.basename(h)) + r"(\s|$)", deps) for h in HEADERS):
                continue
            obj = d[:-2] + ".o"
            head = deps.split(":", 1)[1].split() if ":" in deps else []
            src = next((s for s in head if s.endswith((".c", ".cc", ".cpp", ".S"))), "")
            if os.path.exists(obj):
                yield obj, src


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("-v", action="store_true", help="name every object looked at")
    args = ap.parse_args()
    stamps = stamp_values()
    if not os.path.isdir(BUILD) or not stamps:
        print("check_stamps: no build or no stamps -- nothing to check")
        return 0
    want = stamp_bytes()
    bad, n = [], 0
    for obj, src in stamped_objects():
        n += 1
        srcpath = os.path.join(REPO, src)
        try:
            waived = WAIVER in open(srcpath, encoding="utf-8", errors="replace").read()
        except OSError:
            waived = False
        hits = [(sec, s.decode()) for sec, body in merged_sections(obj) for s in stamps if s in body]
        if args.v:
            print(f"  {os.path.relpath(obj, REPO)}: {'waived' if waived else hits or 'ok'}")
        if hits and not waived:
            sec, s = hits[0]
            bad.append(f"{src or os.path.relpath(obj, REPO)}: {sec} holds the stamp '{s}' -- a string literal "
                       f"the linker may merge another string into; declare it with SAUNAOS_STAMP_ARRAY (version.h)")
        for sym, size, s in (odd_sized(obj, stamps, want) if want and not waived else []):
            bad.append(f"{src or os.path.relpath(obj, REPO)}: {sym} holds the stamp '{s}' in {size} bytes, not "
                       f"SAUNAOS_STAMP_BYTES' {want} -- an array sized by its string moves what follows it when "
                       f"the id grows (\"-dirty\"); declare it with SAUNAOS_STAMP_ARRAY")
    for b in bad:
        print(b)
    if bad:
        print(f"check_stamps: {len(bad)} stamps in a merged string section or an array not of the fixed size, "
              f"in {n} stamped objects")
        return 1
    print(f"check_stamps: ok -- {n} objects include a stamp header, none holds it where strings merge or in an "
          f"array not of the fixed size")
    return 0


if __name__ == "__main__":
    sys.exit(main())
