#!/usr/bin/env python3
"""Every vendored port, shipped font, palette and notice file is named in LICENSE.

WHY THIS EXISTS
---------------
`LICENSE` carries an inventory of the third-party material in this
repository. An inventory maintained by somebody remembering is the
shape of every maintenance burden this project has deleted -- and it
had already drifted twice by the time this check was written:

  - `userland/third_party/doom/upstream/` is GPL-2-or-later source, vendored into an
    MIT repository, and LICENSE did not mention it at ALL.
  - LICENSE described "two complete third-party font files". There were
    five. `vera-mono.ttf` and both bold faces were unlisted, and Vera
    is a third license family with its own notice file.

Neither is a licensing violation on its own -- the per-file notices
were all present and correct, which is what the licenses actually
require. What was wrong is that a reader of LICENSE could not learn
that GPL code is in the tree. This makes that a build property.

WHAT IT CHECKS
  1. Every userland/third_party/<port>/upstream/ -- and kernel/third_party/
     <port>/upstream/, a port linked into the kernel -- has a license file.
  2. ...and is named in LICENSE.
  3. Every font under data/fonts/ has a license file beside it.
  4. ...and is named in LICENSE.
  5. Every license file those fonts point at actually exists.
  6. Every Terminal colour scheme (data/usr/share/terminal/*.scheme) is
     named in LICENSE -- as another project's palette, or in the list of
     original ones. A palette is data, not code, which is how three of
     them shipped unrecorded until 2026-10-02: naming EVERY scheme forces
     the question for each new one, where a check for third-party ones
     alone would need to know which those are.
  7. Every notice file under data/licenses/ is named in LICENSE by path,
     and every data/licenses/ path LICENSE names exists.
  8. Every port declares its licence in the Makefile (PORT_LICENSE_<name>; a
     kernel port may not be GPL-only, since NOGPL=1 cannot drop the kernel;
     SPDX ids joined by OR -- what NOGPL=1 decides by), each family it
     names is the one its licence file is written in, a file carrying
     the GPL's preamble is not declared as something else, and a
     GPL-only port names the programs built from it (PORT_PROGRAMS_<name>,
     or NEEDS_PORT = <name> in a GUI program's component.mk).
  9. The Makefile copies each port's licence file onto the image
     (/usr/share/licenses/<port>.txt) by the SAME list of file names
     check 1 accepts -- a name only one of the two knew would pass here
     and ship no notice.
 10. Every FETCHED program we patch (toolchain/patches/<pkg>/: GCC,
     binutils) is named in LICENSE by that directory. Its source is
     not in the tree, so checks 1-2 cannot see it; the patches are
     what the repository carries of it.
 11. No port's source file is GPL-3 inside a port declared as something
     else, unless the Makefile leaves it out (`%/upstream/<file>` in a
     filter-out) and LICENSE names it: DOOM's sha1.c is GnuPG's, and
     compiled in it made a "GPL-2.0-or-later" program GPL-3.

WHAT IT DOES NOT CHECK, and cannot: whether the license NAMED is the
license the code is actually under, beyond its family (check 8). Nothing static can read a
directory and know it is really GPL-2-or-later rather than GPL-3. That
part is a human reading the vendored LICENSE file, and it is why the
entries above quote the version language rather than paraphrasing it.
"""
import argparse
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
HERE = toolpath.TOOLS
REPO = os.path.dirname(HERE)

THIRD_PARTY = os.path.join(REPO, "userland", "third_party")
KERNEL_THIRD_PARTY = os.path.join(REPO, "kernel", "third_party")
TOOLCHAIN_PATCHES = os.path.join(REPO, "toolchain", "patches")
FONTS = os.path.join(REPO, "data", "fonts")
SCHEMES = os.path.join(REPO, "data", "usr", "share", "terminal")
NOTICES = os.path.join(REPO, "data", "licenses")

LICENSE_FILENAMES = ("LICENSE", "LICENSE.txt", "LICENSE.md", "COPYING", "COPYING.txt")

# An SPDX id's family, and words its licence text always contains.
FAMILIES = (
    ("AGPL-", "GNU AFFERO GENERAL PUBLIC LICENSE"),
    ("LGPL-", "GNU LESSER GENERAL PUBLIC LICENSE"),
    ("GPL-", "GNU GENERAL PUBLIC LICENSE"),
    ("Apache-", "Apache License"),
    ("MIT", "Permission is hereby granted"),
    ("BSD-", "Redistribution and use in source and binary forms"),
    ("Zlib", "Permission is granted to anyone to use this software for any purpose"),
)


# The words a permissive or public-domain notice always contains.
BURIED = re.compile(r"Permission is hereby granted|Redistribution and use in source"
                    r"|Permission is granted to anyone to use this software"
                    r"|Licensed under the Apache License|placed in the public domain")


# "either version 3 of the License, or any later", however a comment wraps it.
GPL3_FILE = re.compile(r"either[\s*/#]+version[\s*/#]+3[\s*/#]+of[\s*/#]+the[\s*/#]+License")


def family(spdx_id):
    for prefix, marker in FAMILIES:
        if spdx_id.startswith(prefix):
            return prefix, marker
    return None, None


def port_declarations():
    """{port: (licence expression, programs)} as the Makefile declares them."""
    lic, progs = {}, {}
    for line in open(os.path.join(REPO, "Makefile")):
        m = re.match(r"PORT_LICENSE_(\w+)\s*=\s*(.*?)\s*$", line)
        if m:
            lic[m.group(1)] = m.group(2)
        m = re.match(r"PORT_PROGRAMS_(\w+)\s*=\s*(.*?)\s*$", line)
        if m:
            progs[m.group(1)] = m.group(2).split()
    # A program directory declares its port in its component.mk
    # (NEEDS_PORT), which the Makefile's NOGPL_DROPS reads the same way.
    for root, _dirs, files in (w for t in ("apps", "services", "utils")
                               for w in os.walk(os.path.join(REPO, "userland", t))):
        if "component.mk" in files:
            text = open(os.path.join(root, "component.mk")).read()
            for m in re.finditer(r"^NEEDS_PORT\s*=\s*(\S+)", text, re.M):
                rel = os.path.relpath(root, os.path.join(REPO, "userland"))
                progs.setdefault(m.group(1), []).append(os.path.join(rel, os.path.basename(root)))
    return lic, progs


def check_declaration(name, d, expr, programs, root="userland/third_party"):
    """Problems with one port's PORT_LICENSE_ line, as strings."""
    if expr is None:
        return [f"{root}/{name}/upstream/ declares no licence -- add PORT_LICENSE_{name} "
                f"to the Makefile's NOGPL=1 block"]
    words = expr.split()
    ids = words[0::2]
    if not ids or any(w != "OR" for w in words[1::2]) or len(words) % 2 == 0:
        return [f"PORT_LICENSE_{name} = {expr!r}: only SPDX ids joined by OR are understood"]
    text = ""
    for f in LICENSE_FILENAMES:
        if os.path.exists(os.path.join(d, f)):
            text += open(os.path.join(d, f), errors="replace").read()
    problems = []
    for i in ids:
        prefix, marker = family(i)
        if prefix is None:
            problems.append(f"PORT_LICENSE_{name}: {i} is not a family this check knows")
        elif marker not in text:
            problems.append(f"PORT_LICENSE_{name} says {i}, but its licence file has no "
                            f"\"{marker}\"")
    gpl_text = "GNU GENERAL PUBLIC LICENSE" in text or "GNU AFFERO" in text
    if gpl_text and not any(i.startswith(("GPL-", "AGPL-")) for i in ids):
        problems.append(f"{root}/{name}/upstream/'s licence file is the GPL, and "
                        f"PORT_LICENSE_{name} does not say so -- NOGPL=1 would ship it")
    gpl_only = all(i.startswith(("GPL-", "AGPL-")) for i in ids)
    if gpl_only and root == "kernel/third_party":
        problems.append(f"{root}/{name}/upstream/ is GPL-only and is linked into the kernel, "
                        f"which NOGPL=1 cannot leave out")
    elif gpl_only and not programs:
        problems.append(f"userland/third_party/{name}/upstream/ is GPL-only and no program "
                        f"names it (PORT_PROGRAMS_{name}, or NEEDS_PORT in a component.mk) -- NOGPL=1 cannot leave its programs out")
    for prog in programs:
        if not os.path.exists(os.path.join(REPO, "userland", prog + ".c")):
            problems.append(f"PORT_PROGRAMS_{name} names {prog}, and there is no "
                            f"userland/{prog}.c")
    return problems


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__)
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args()

    lic_path = os.path.join(REPO, "LICENSE")
    if not os.path.exists(lic_path):
        print("check_licenses: no LICENSE at the repository root")
        return 1
    lic = open(lic_path).read()

    problems, checked = [], 0
    decl_lic, decl_progs = port_declarations()

    # --- the notices the image carries (check 9) ----------------------
    mk = open(os.path.join(REPO, "Makefile")).read()
    m = re.search(r"addprefix userland/third_party/\$\(p\)/upstream/,([^)]*)\)", mk)
    seeded = tuple(m.group(1).split()) if m else ()
    if seeded != LICENSE_FILENAMES:
        problems.append(f"the Makefile seeds port licences named {seeded or 'nothing'}, "
                        f"and this check accepts {LICENSE_FILENAMES} -- they must be one list")
    m = re.search(r"addprefix kernel/third_party/\$\(p\)/upstream/,([^)]*)\)", mk)
    kseeded = tuple(m.group(1).split()) if m else ()
    if os.path.isdir(KERNEL_THIRD_PARTY) and kseeded != LICENSE_FILENAMES:
        problems.append(f"the Makefile seeds kernel port licences named {kseeded or 'nothing'}, "
                        f"and this check accepts {LICENSE_FILENAMES} -- they must be one list")

    # --- vendored ports ------------------------------------------------
    if os.path.isdir(THIRD_PARTY):
        for name in sorted(os.listdir(THIRD_PARTY)):
            d = os.path.join(THIRD_PARTY, name, "upstream")
            if not os.path.isdir(d):
                continue
            checked += 1
            problems += check_declaration(name, d, decl_lic.get(name),
                                          decl_progs.get(name, []))
            if not any(os.path.exists(os.path.join(d, f)) for f in LICENSE_FILENAMES):
                problems.append(f"userland/third_party/{name}/upstream/ has no license file -- a "
                                f"vendored port must keep the terms it arrived under")
            # Named by PATH, not by bare directory name: "doom" appears
            # in prose all over the file, and matching that would make
            # the check pass on a mention rather than on an entry.
            if f"userland/third_party/{name}/upstream/" not in lic:
                problems.append(f"userland/third_party/{name}/upstream/ is vendored but is not named "
                                f"in LICENSE -- a reader cannot learn what it is under")
            elif args.verbose:
                print(f"  ok    userland/third_party/{name}/upstream/")

    # --- vendored KERNEL ports: checks 1, 2 and 8 ------------------------
    if os.path.isdir(KERNEL_THIRD_PARTY):
        for name in sorted(os.listdir(KERNEL_THIRD_PARTY)):
            d = os.path.join(KERNEL_THIRD_PARTY, name, "upstream")
            if not os.path.isdir(d):
                continue
            checked += 1
            rel = f"kernel/third_party/{name}/upstream/"
            problems += check_declaration(name, d, decl_lic.get(name), [], root="kernel/third_party")
            if not any(os.path.exists(os.path.join(d, f)) for f in LICENSE_FILENAMES):
                problems.append(f"{rel} has no license file -- a vendored port must keep the "
                                f"terms it arrived under")
            if rel not in lic:
                problems.append(f"{rel} is vendored but is not named in LICENSE -- a reader "
                                f"cannot learn what it is under")
            elif args.verbose:
                print(f"  ok    {rel}")

    # --- a licence buried inside a GPL-only port -------------------------
    # A GPL port can carry code under ANOTHER licence in its own tree --
    # NetSurf ships Duktape (MIT) in content/handlers/javascript/duktape/
    # and its COPYING never mentions it. Such a file's notice is owed as
    # well, so its DIRECTORY must be named in LICENSE. Generated output
    # that disclaims copyright (nsgenbind's) owes nothing.
    for name in sorted(decl_lic):
        expr = decl_lic.get(name) or ""
        if not all(t.startswith(("GPL-", "AGPL-")) for t in expr.split() if t != "OR"):
            continue
        d = os.path.join(THIRD_PARTY, name, "upstream")
        for root, _dirs, files in os.walk(d):
            for f in files:
                if f in LICENSE_FILENAMES:
                    continue
                path = os.path.join(root, f)
                try:
                    head = open(path, errors="replace").read(16384)
                except OSError:
                    continue
                if not BURIED.search(head) or "makes no copyright claim" in head:
                    continue
                checked += 1
                rel = os.path.relpath(root, REPO) + "/"
                if rel not in lic:
                    problems.append(f"{os.path.relpath(path, REPO)} is under a licence of its "
                                    f"own inside the {expr} port {name} -- name {rel} in LICENSE "
                                    f"with its notice")
                elif args.verbose:
                    print(f"  ok    {os.path.relpath(path, REPO)}")

    # --- a GPL-3 file inside a port that is not (check 11) ----------------
    for top in (THIRD_PARTY, KERNEL_THIRD_PARTY):
        for name in sorted(decl_lic):
            d = os.path.join(top, name, "upstream")
            if "GPL-3" in decl_lic[name] or not os.path.isdir(d):
                continue
            for root, _dirs, files in os.walk(d):
                for f in files:
                    if not f.endswith((".c", ".h", ".inc", ".cpp", ".S", ".y", ".l")):
                        continue
                    path = os.path.join(root, f)
                    if not GPL3_FILE.search(open(path, errors="replace").read(16384)):
                        continue
                    checked += 1
                    rel = os.path.relpath(path, d)
                    if f"%/upstream/{rel}" not in mk or f not in lic:
                        problems.append(f"{os.path.relpath(path, REPO)} is GPL-3 inside the "
                                        f"{decl_lic[name]} port {name} -- filter %/upstream/{rel} out "
                                        f"of its sources in the Makefile and name it in LICENSE")
                    elif args.verbose:
                        print(f"  ok    {os.path.relpath(path, REPO)} (not compiled)")

    # --- fonts ---------------------------------------------------------
    # data/fonts/ and its fallback/ (the faces /etc/fonts/fallback.conf
    # orders) and strikes/ (a pixel font's other sizes), each font and each notice file named in LICENSE by its path.
    for sub in ("", "fallback", "strikes"):
        folder = os.path.join(FONTS, sub)
        if not os.path.isdir(folder):
            continue
        rel = "data/fonts/" + (sub + "/" if sub else "")
        for name in sorted(os.listdir(folder)):
            if not name.lower().endswith((".ttf", ".otf")):
                continue
            checked += 1
            if name not in lic:
                problems.append(f"{rel}{name} ships but is not named in "
                                f"LICENSE's \"Third-party font\" section")
            elif args.verbose:
                print(f"  ok    {rel}{name}")
        # Every notice file the section points at must be real.
        for name in sorted(os.listdir(folder)):
            if name.startswith("LICENSE"):
                checked += 1
                if f"{rel}{name}" not in lic:
                    problems.append(f"{rel}{name} exists but LICENSE never "
                                    f"points at it")
    for line in lic.splitlines():
        for token in line.split():
            token = token.strip(".,;:")
            if token.startswith("data/fonts/") and "LICENSE" in token:
                if not os.path.exists(os.path.join(REPO, token)):
                    problems.append(f"LICENSE points at {token}, which does not exist")

    # --- Terminal colour schemes ------------------------------------------
    if os.path.isdir(SCHEMES):
        for name in sorted(os.listdir(SCHEMES)):
            if not name.endswith(".scheme"):
                continue
            checked += 1
            if name not in lic:
                problems.append(f"data/usr/share/terminal/{name} ships but LICENSE does not "
                                f"say whose palette it is -- name it under \"Third-party "
                                f"data\", or in the list of original schemes")
            elif args.verbose:
                print(f"  ok    data/usr/share/terminal/{name}")

    # --- fetched programs we patch (check 10) ----------------------------
    if os.path.isdir(TOOLCHAIN_PATCHES):
        for name in sorted(os.listdir(TOOLCHAIN_PATCHES)):
            if not os.path.isdir(os.path.join(TOOLCHAIN_PATCHES, name)):
                continue
            checked += 1
            if f"toolchain/patches/{name}/" not in lic:
                problems.append(f"toolchain/patches/{name}/ patches a fetched program that "
                                f"LICENSE never names -- add it under \"FETCHED, not vendored\"")
            elif args.verbose:
                print(f"  ok    toolchain/patches/{name}/")

    # --- notice files shipped for generated data -------------------------
    if os.path.isdir(NOTICES):
        for name in sorted(os.listdir(NOTICES)):
            checked += 1
            if f"data/licenses/{name}" not in lic:
                problems.append(f"data/licenses/{name} exists but LICENSE never points at it")
            elif args.verbose:
                print(f"  ok    data/licenses/{name}")
    for line in lic.splitlines():
        for token in line.split():
            token = token.strip(".,;:()")
            if token.startswith("data/licenses/") and not os.path.exists(os.path.join(REPO, token)):
                problems.append(f"LICENSE points at {token}, which does not exist")

    if problems:
        print(f"check_licenses: {len(problems)} problem(s)\n")
        for p in problems:
            print(f"  {p}")
        print("\nLICENSE carries the inventory of third-party material. Add the entry "
              "there\nrather than deleting the check -- see its \"Everything else\" "
              "section.")
        return 1

    print(f"check_licenses: ok -- {checked} vendored port(s), fetched toolchain "
          f"package(s), font(s), palette(s) and notice file(s), all named in LICENSE")
    return 0


if __name__ == "__main__":
    sys.exit(main())
