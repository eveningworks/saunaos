#!/usr/bin/env python3
"""tools/fetch/fetch_extras.py -- the optional, differently-licensed material.

WHY THIS EXISTS
---------------
Almost everything SaunaOS ships is ours or is generated here, which is
what keeps `LICENSE` short and a release asset unambiguous. A few things
are neither: the Doom shareware IWAD is the standing example, and it is
deliberately NOT in the repository (see tools/fetch/fetch_wad.py).

**FETCHING IS NOT DISTRIBUTING, AND THAT IS THE WHOLE POINT.** A script
that downloads a file onto YOUR machine makes you the recipient; nothing
third-party enters this repository or its history. What collapses that
distinction is publishing a BUILT ARTIFACT: an ISO carrying a fetched
WAD, uploaded as a release asset, is you distributing that WAD. So this
never runs as part of an ordinary build, and every image built with it
carries a manifest saying what is inside -- see `stamp_manifest()`.

This is a REGISTRY, not a script per item. The tenth extra should be a
row in EXTRAS below, the same shape `display_driver` and `block_device`
already use, because a target per item multiplies exactly as fast as a
recipe per item does.

USAGE
    make iso EXTRAS=1                 # fetch what is missing, then build
    make iso EXTRAS=1 LICENSE=agree   # ...without being asked
    python3 tools/fetch/fetch_extras.py --list
    python3 tools/fetch/fetch_extras.py --only doom
    make toolchain EXTRAS=1           # the host-only rows: by name only
    make native-toolchain EXTRAS=1

ACCEPTANCE
----------
Each item names a licence that is NOT this repository's. You are asked
once, on a terminal; the answer is recorded in `.extras-accepted` at the
repo root (gitignored) keyed by item name AND a hash of the licence
summary, so a NEW extra -- or a changed licence -- asks again. Accepting
one thing must not silently accept the next thing somebody adds.

**A NON-TTY IS REFUSED, NEVER PROMPTED.** `make` under CI, or with its
output captured, has nothing to answer with, and a prompt there hangs
forever -- which is the mtools trap CLAUDE.md already records, arriving
from a different direction. Without an acceptance on file such a build
stops and says which flag to pass.
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
import urllib.request

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
HERE = toolpath.TOOLS
REPO = os.path.dirname(HERE)

# The record of what has been agreed to. At the REPO ROOT rather than
# under build/, because `make clean` wipes build/ and preflight.sh starts
# with one -- an acceptance that has to be given again after every clean
# build is an acceptance nobody reads.
ACCEPTED = os.path.join(REPO, ".extras-accepted")


class Extra:
    """One fetchable thing, and everything a person needs to decide."""

    def __init__(self, name, what, licence, summary, source, dest, fetch,
                 in_image=True):
        self.name = name          # what --only takes
        self.what = what          # one line: what it is for
        self.licence = licence    # the licence's NAME
        self.summary = summary    # what it permits, in plain words
        self.source = source      # where it comes from
        self.dest = dest          # repo-relative path, or a tuple of them
        self.fetch = fetch        # argv to run
        # False: a HOST-side input that no image carries. It is fetched
        # only when asked for by name (--only), never by `make iso
        # EXTRAS=1`'s sweep, and never named in the image's manifest.
        self.in_image = in_image

    def dests(self):
        return self.dest if isinstance(self.dest, tuple) else (self.dest,)

    def present(self):
        return all(os.path.exists(os.path.join(REPO, d)) for d in self.dests())

    def key(self):
        # Keyed on the licence TEXT, so changing what someone agreed to
        # invalidates the agreement rather than inheriting it.
        h = hashlib.sha256((self.licence + "\n" + self.summary).encode())
        return f"{self.name}:{h.hexdigest()[:16]}"


EXTRAS = [
    Extra(
        name="doom",
        what="The Doom shareware IWAD -- the levels, sprites and sounds "
             "/bin/wm/apps/doom plays. Without it the app opens and says so.",
        licence="id Software shareware licence (not an OSI licence)",
        summary=(
            "id permits redistributing the UNMODIFIED shareware package, "
            "non-commercially, at no charge beyond media cost. It is a "
            "1990s bespoke licence, not MIT/BSD/GPL. The Doom ENGINE in "
            "userland/third_party/doom/upstream/ is GPL-2-or-later and is already in "
            "this repository; the WAD is data and is not GPL. Fetching a "
            "copy for yourself is not redistribution -- publishing an "
            "image containing it is."
        ),
        source="https://raw.githubusercontent.com/Akbar30Bill/DOOM_wads/ "
               "(a third party's copy; see tools/fetch/fetch_wad.py)",
        dest="data/doom/doom1.wad",
        fetch=[sys.executable, toolpath.tool("fetch_wad.py")],
    ),
    Extra(
        name="ca-bundle",
        what="Mozilla's CA root certificates -- the trust anchors that let "
             "`wget https://` verify a public server. Without them the trust "
             "store is empty and https refuses by name.",
        licence="MPL-2.0 (Mozilla Public License 2.0)",
        summary=(
            "MPL-2.0 is FILE-SCOPED copyleft: it reaches the covered file "
            "and nothing that merely reads it, and section 3.3 permits "
            "distributing it inside a larger work under other terms. So it "
            "sits beside MIT code without affecting any of it -- far weaker "
            "than the Doom engine's GPL, and it is DATA rather than linked "
            "code, so there is no linking question at all. The obligation "
            "is to keep the notice and offer the file's source, which the "
            "file itself is. curl ships the same conversion and is MIT."
        ),
        source="https://curl.se/ca/cacert.pem -- curl's PEM conversion of "
               "Mozilla's certdata.txt (see tools/fetch/fetch_ca_bundle.py for "
               "why not certdata.txt directly)",
        dest="data/etc/ssl/certs/mozilla-roots.pem",
        fetch=[sys.executable, toolpath.tool("fetch_ca_bundle.py")],
    ),
    Extra(
        name="soundfont",
        what="GeneralUser GS, a ~31 MB General MIDI SoundFont of recorded "
             "instruments. MIDI files play through it instead of the small "
             "built-in bank (toy-gm.sf2), which stays as the fallback.",
        licence="GeneralUser GS License v2.0 (bespoke, permissive; not an OSI licence)",
        summary=(
            "Use without restriction, private or commercial, including in "
            "software projects, modified or not. The author cannot vouch for "
            "the origin of every sample (none from commercial packages, no "
            "complaint since 2000) and asks that a WEBSITE not hotlink his "
            "downloads. It is DATA read by our synth, not linked code, so "
            "there is no licence interaction with this repository. The "
            "licence text is fetched with it and seeded beside it."
        ),
        source="https://github.com/mrbumpy409/GeneralUser-GS -- the author's "
               "repository (see tools/fetch/fetch_soundfont.py)",
        dest="data/soundfonts/GeneralUser-GS.sf2",
        fetch=[sys.executable, toolpath.tool("fetch_soundfont.py")],
    ),
    Extra(
        name="video",
        what="Big Buck Bunny, the Blender Foundation's short film -- its first "
             "three minutes as MPEG-1, for the Video Player to play something "
             "made by people rather than generated here.",
        licence="Creative Commons Attribution 3.0 (CC BY 3.0)",
        summary=(
            "Copy, share and adapt for any purpose, commercial included, "
            "provided the Blender Foundation is credited. The film is "
            "transcoded on your machine (adapting it, which CC BY allows) "
            "and the credit is seeded beside it. It is DATA played by our "
            "decoder, so there is no licence interaction with this "
            "repository. The download is pinned by SHA-256."
        ),
        source="https://download.blender.org/peach/bigbuckbunny_movies/ -- the "
               "Foundation's own 640x360 release (see tools/fetch/fetch_video.py)",
        dest="data/videos-extra/big-buck-bunny.mpg",
        fetch=[sys.executable, toolpath.tool("fetch_video.py")],
    ),
    Extra(
        name="toolchain",
        what="The GCC 16.2.0 and binutils 2.47 source tarballs (~136 MB) that "
             "`make toolchain` builds the x86_64-saunaos cross compiler from, "
             "on THIS machine. Nothing from them goes into an image unless "
             "`make native-toolchain` is run too (the native-toolchain row).",
        licence="GPL-3.0-or-later; libgcc under the GCC Runtime Library Exception 3.1",
        summary=(
            "GCC and binutils are free software under the GNU GPL, version 3 "
            "or later: use, study, change and share them, and anyone you give "
            "a BUILT copy to must be offered its source -- here the pinned "
            "tarballs plus toolchain/patches/. They are separate programs run "
            "on the host, so they do not reach SaunaOS's own MIT code. libgcc, "
            "which the compiler links into every program it builds, carries "
            "the GCC Runtime Library Exception: a program you compile is "
            "yours to license as you like. Both tarballs are pinned by "
            "SHA-256."
        ),
        source="https://ftp.gnu.org/gnu/ (gcc/gcc-16.2.0, binutils) -- see "
               "tools/fetch/fetch_toolchain.py",
        dest=("toolchain/tarballs/gcc-16.2.0.tar.xz",
              "toolchain/tarballs/binutils-2.47.tar.xz"),
        fetch=[sys.executable, toolpath.tool("fetch_toolchain.py")],
        in_image=False,
    ),
    Extra(
        name="native-toolchain",
        what="The GMP 6.3.0, MPFR 4.2.2 and MPC 1.3.1 source tarballs (~4 MB) "
             "that `make native-toolchain` builds, with GCC and binutils, into "
             "a compiler that RUNS ON SaunaOS. Once built, an image made by "
             "this checkout carries that compiler in /usr.",
        licence="LGPL-3.0-or-later (GMP: or GPL-2.0-or-later); the compiler they "
                "join is GPL-3.0-or-later",
        summary=(
            "GMP, MPFR and MPC are the arbitrary-precision arithmetic GCC "
            "folds constants with, linked statically into cc1 and cc1plus. "
            "They are LGPL: use them freely, and whoever receives a built "
            "copy must be able to get the source and relink -- satisfied "
            "by the pinned tarballs, which this fetch keeps. The compiler "
            "itself is GCC and binutils (GPL-3, the `toolchain` row), and "
            "an image carrying it distributes that GPL code: the image "
            "then holds the licences in /usr/share/licenses, and must not "
            "be published without offering the tarballs and "
            "toolchain/patches/. Programs it compiles are their author's "
            "(the GCC Runtime Library Exception). Pinned by the SHA-512s "
            "gcc-16.2.0's own contrib/prerequisites.sha512 lists."
        ),
        source="https://ftp.gnu.org/gnu/ (gmp, mpfr, mpc) -- see "
               "tools/fetch/fetch_toolchain.py --set native",
        dest=("toolchain/tarballs/gmp-6.3.0.tar.bz2",
              "toolchain/tarballs/mpfr-4.2.2.tar.bz2",
              "toolchain/tarballs/mpc-1.3.1.tar.gz"),
        fetch=[sys.executable, toolpath.tool("fetch_toolchain.py"), "--set", "native"],
        in_image=False,
    ),
    Extra(
        name="native-make",
        what="The GNU make 4.4.1 source tarball (~2 MB) that `make "
             "native-toolchain` builds, beside the compiler, into a `make` "
             "that RUNS ON SaunaOS. Once built, an image made by this "
             "checkout carries it in /usr/bin.",
        licence="GPL-3.0-or-later",
        summary=(
            "GNU make is free software under the GNU GPL, version 3 or "
            "later: use, study, change and share it, and anyone you give "
            "a BUILT copy to must be offered its source -- here the "
            "pinned tarball and tools/build/build_native_make.sh (make "
            "is not patched). It is a separate program that runs other "
            "programs, so it reaches neither SaunaOS's own MIT code nor "
            "what it builds. An image carrying it holds the licence in "
            "/usr/share/licenses. Pinned by SHA-256, from a download "
            "whose GNU signature verified."
        ),
        source="https://ftp.gnu.org/gnu/make/ -- see "
               "tools/fetch/fetch_toolchain.py --set make",
        dest="toolchain/tarballs/make-4.4.1.tar.gz",
        fetch=[sys.executable, toolpath.tool("fetch_toolchain.py"), "--set", "make"],
        in_image=False,
    ),
    Extra(
        name="scummvm",
        what="The ScummVM 2026.4.0 source tarball (~213 MiB) and zlib 1.3.1, "
             "libogg 1.3.6, libvorbis 1.3.7, libpng 1.6.59 and FreeType 2.15.0 "
             "(~6 MiB) that `make scummvm` "
             "cross-builds into the ScummVM optional component. Once built, "
             "an image made by this checkout carries it in /usr.",
        licence="GPL-3.0-or-later (ScummVM); Zlib (zlib); BSD-3-Clause (libogg, libvorbis); "
                "libpng-2.0 (libpng); FTL (FreeType); OFL-1.1 (the Liberation fonts in its fonts.dat)",
        summary=(
            "ScummVM is free software under the GNU GPL, version 3 or later: "
            "use, study, change and share it, and anyone you give a BUILT "
            "copy to must be offered its source -- here the pinned tarball, "
            "userland/third_party/scummvm/patches/ and "
            "tools/build/build_scummvm.sh. zlib, libogg, libvorbis, libpng and "
            "FreeType are permissive libraries linked into it, and its theme's "
            "Liberation fonts are under the SIL Open Font Licence. An image carrying it holds "
            "the licences in /usr/share/licenses and must not be published "
            "without offering that source. The games it plays are separate "
            "downloads with their own freeware licences, fetched on the "
            "machine. Pinned by SHA-256."
        ),
        source="https://downloads.scummvm.org/, https://zlib.net/fossils/, "
               "https://downloads.xiph.org/, https://downloads.sourceforge.net/, "
               "https://download.savannah.gnu.org/ -- see tools/fetch/fetch_scummvm.py",
        dest=("toolchain/tarballs/scummvm-2026.4.0.tar.xz",
              "toolchain/tarballs/zlib-1.3.1.tar.gz",
              "toolchain/tarballs/libogg-1.3.6.tar.xz",
              "toolchain/tarballs/libvorbis-1.3.7.tar.xz",
              "toolchain/tarballs/libpng-1.6.59.tar.xz",
              "toolchain/tarballs/freetype-2.15.0.tar.xz"),
        fetch=[sys.executable, toolpath.tool("fetch_scummvm.py")],
        in_image=False,
    ),
]


# EVERY FETCH HERE NAMES ITSELF. Python's default User-Agent
# ("Python-urllib/3.x") is refused outright by Cloudflare-fronted hosts:
# download.blender.org answered it 403 and a named agent 206 (2026-10-10).
# The fetchers import this rather than calling urllib.request.urlopen().
USER_AGENT = "saunaos-fetch (+https://github.com/eveningworks/saunaos)"


def urlopen(url, timeout, context=None):
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    return urllib.request.urlopen(req, timeout=timeout, context=context)


def load_accepted():
    try:
        with open(ACCEPTED) as f:
            return set(json.load(f).get("accepted", []))
    except (OSError, ValueError):
        return set()


def save_accepted(keys):
    with open(ACCEPTED, "w") as f:
        json.dump({
            "_comment": "Written by tools/fetch/fetch_extras.py. Gitignored. "
                        "Each entry is an item name plus a hash of the "
                        "licence you agreed to, so a changed licence asks "
                        "again. Delete this file to be asked afresh.",
            "accepted": sorted(keys),
        }, f, indent=2)
        f.write("\n")


def show(e):
    print(f"\n  {e.name} -- {e.what}")
    print(f"    Licence: {e.licence}")
    for line in _wrap(e.summary, 68):
        print(f"      {line}")
    print(f"    Source:  {e.source}")
    print(f"    Lands:   {', '.join(e.dests())}")


def _wrap(text, width):
    out, line = [], ""
    for word in text.split():
        if len(line) + len(word) + 1 > width:
            out.append(line)
            line = word
        else:
            line = (line + " " + word).strip()
    if line:
        out.append(line)
    return out


# True: fetch it. False: the person said no, so it is LEFT OUT and the build
# goes on. None: nobody could be asked (no terminal, no LICENSE=agree) -- a
# refusal, which fails the build rather than ship an image quietly short.
def agreed(e, accepted, auto):
    if e.key() in accepted:
        return True
    show(e)
    if auto:
        print("    -> accepted by LICENSE=agree")
        return True
    if not sys.stdin.isatty():
        # Flush first: the licence above went to stdout and this goes to
        # stderr, and a captured build otherwise shows the refusal before
        # the thing being refused.
        sys.stdout.flush()
        print(f"\nfetch_extras: refusing to fetch '{e.name}' without an "
              f"answer.\n  This build has no terminal to ask on. Pass "
              f"LICENSE=agree if you accept\n  the licence above, or run "
              f"`python3 tools/fetch/fetch_extras.py --only {e.name}`\n  once on "
              f"a terminal to record it.", file=sys.stderr)
        return None
    try:
        reply = input("\n    Accept this licence and fetch it? [y/N] ")
    except (EOFError, KeyboardInterrupt):
        print()
        return False
    return reply.strip().lower() in ("y", "yes")


def stamp_manifest(fetched):
    """Say, INSIDE the image, what non-ours material it carries.

    An image built with extras is one you must not publish casually, and
    the only durable place to record that is the image itself -- a note
    in a shell's scrollback is gone by the time anybody uploads anything.
    """
    d = os.path.join(REPO, "data", "usr", "share", "licenses")
    os.makedirs(d, exist_ok=True)
    path = os.path.join(d, "extras.txt")
    if not fetched:
        if os.path.exists(path):
            os.remove(path)
        return
    with open(path, "w") as f:
        f.write("Material in this image that is NOT covered by SaunaOS's\n"
                "own licence. Fetched by tools/fetch/fetch_extras.py, which is\n"
                "off by default -- this image was built with EXTRAS=1.\n\n"
                "Publishing this image distributes what is listed here.\n\n")
        for e in fetched:
            f.write(f"{e.name}: {e.what}\n")
            f.write(f"  Licence: {e.licence}\n")
            for line in _wrap(e.summary, 66):
                f.write(f"    {line}\n")
            f.write(f"  Source: {e.source}\n\n")
    print(f"fetch_extras: wrote {os.path.relpath(path, REPO)} -- this image "
          f"carries third-party material")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__)
    ap.add_argument("--list", action="store_true",
                    help="show every extra and whether it is present")
    ap.add_argument("--only", metavar="NAME", action="append",
                    help="just this one; give it again for more")
    ap.add_argument("--agree", action="store_true",
                    help="accept every licence without asking (what "
                         "LICENSE=agree passes)")
    args = ap.parse_args()

    auto = args.agree or os.environ.get("SAUNAOS_LICENSE", "") == "agree"
    known = {e.name for e in EXTRAS}
    unknown = [n for n in (args.only or []) if n not in known]
    if unknown:
        print(f"fetch_extras: no extra named {', '.join(repr(n) for n in unknown)} -- "
              f"try --list", file=sys.stderr)
        return 2
    chosen = [e for e in EXTRAS
              if (e.name in args.only if args.only else e.in_image)]

    if args.list:
        for e in EXTRAS:
            print(f"  {'present' if e.present() else 'absent '}  {e.name:10s} "
                  f"{e.licence}")
            print(f"                       -> {', '.join(e.dests())}")
        return 0

    accepted = load_accepted()
    fetched, refused, declined = [], [], []
    for e in chosen:
        if e.present():
            print(f"fetch_extras: {e.name} is already at {', '.join(e.dests())}")
            fetched.append(e)
            continue
        answer = agreed(e, accepted, auto)
        if answer is None:
            refused.append(e)
            continue
        if not answer:
            declined.append(e)
            continue
        accepted.add(e.key())
        save_accepted(accepted)
        print(f"fetch_extras: fetching {e.name}...")
        r = subprocess.run(e.fetch, cwd=REPO)
        if r.returncode != 0 or not e.present():
            # LOUD, because a silently missing extra ships an image that
            # is quietly wrong -- the failure the cursor themes had.
            print(f"fetch_extras: FAILED to fetch {e.name}", file=sys.stderr)
            return 1
        fetched.append(e)

    # The manifest says what an IMAGE carries; a host-only fetch (the
    # toolchain, by --only) leaves it exactly as it was.
    if any(e.in_image for e in chosen):
        stamp_manifest([e for e in fetched if e.in_image])
    if declined:
        print(f"fetch_extras: left out, its licence declined: "
              f"{', '.join(e.name for e in declined)}")
    if refused:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
