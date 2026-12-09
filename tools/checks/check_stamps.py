#!/usr/bin/env python3
"""A build stamp compiled as a string literal, where the linker merges other strings into it.

WHAT IT REFUSES
---------------
An object whose `.d` names one of the generated stamp headers
(kernel/include/api/version.h, build_date.h, build_stamp.h) and holds the
stamp's bytes -- the commit id, the full SHA, the build date or time -- in
a section flagged SHF_MERGE|SHF_STRINGS (`.rodata.str1.1`).

WHY
---
GNU ld tail-merges such sections: a shorter string that ends another is
stored inside it. A test's "ff" landed inside the commit id "0cc6fd4ff"
(under the commit before, inside "net-ddeeff"), so a pointer in the
kernel moved with no kernel change, and gui_regress's input cache, which
masks the stamp's bytes but cannot unmove a string, reran every tool
(tools/lib/fsdeps_cache.py; docs/decisions/workflow.md). A
`const char x[] = SAUNAOS_BUILD_ID;` array goes to plain `.rodata`, which
is never merged -- kernel/core/kversion.c and userland/libs/base/ubuild.h
hold the stamps that way, as Linux's init/version.c holds linux_banner[].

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
                       f"the linker may merge another string into; keep it in an array (kversion.c, ubuild.h)")
    for b in bad:
        print(b)
    if bad:
        print(f"check_stamps: {len(bad)} of {n} stamped objects hold a stamp in a merged string section")
        return 1
    print(f"check_stamps: ok -- {n} objects include a stamp header, none holds it where strings merge")
    return 0


if __name__ == "__main__":
    sys.exit(main())
