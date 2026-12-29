#!/usr/bin/env python3
"""tools/build/release_sources.py -- where the upstream source of an image's GPL programs is.

    python3 tools/build/release_sources.py [--check] STAGING...

Prints, for every program whose binaries a STAGING tree carries and whose
source is not in this repository, the exact upstream tarball: its address
and its SHA-256 or SHA-512. The seed step appends it to the image's
/usr/share/licenses/SOURCE, and tools/build/release_assets.sh puts it
beside a release's images as SOURCES.txt (GPL-3's section 6(d): another
server may hold the source, with clear directions beside the binaries).
Which programs: update_server.SOURCE_SETS -- the licence notice each
optional build writes into usr/share/licenses -- and GRUB, by install/core.img.

--check, for a release: every address must answer with a file of the
pinned one's size, and GRUB must be the version pinned here; anything
else is a REFUSAL, never a skip.
"""
import concurrent.futures
import os
import re
import subprocess
import sys
import urllib.request

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import fetch_scummvm  # noqa: E402
import fetch_toolchain  # noqa: E402
from update_server import SOURCE_SETS  # noqa: E402

# GRUB comes from the build machine's own package, so its source is that
# package's: Arch's recipe (CachyOS rebuilds it), whose patches touch only
# grub-mkconfig, which no image carries. Another version needs a new pin.
GRUB_VERSION = "2.16"
GRUB = ("grub-2.16.tar.xz", "sha256", "f0db0104927df0b9a48bc41b735c702936190d17eb2d73d3018fa77474a0cabe",
        "https://gitlab.freedesktop.org/api/v4/projects/26558/packages/generic/source-assets/"
        "grub-2.16/grub-2.16.tar.xz", 7938512)
GRUB_RECIPE = "https://gitlab.archlinux.org/archlinux/packaging/packages/grub/-/tree/2-2.16-1"


def refuse(why):
    sys.exit(f"release_sources: REFUSING -- {why}")


def upstream_urls():
    urls = {name: url for name, _pin, url in fetch_scummvm.TARBALLS}
    for name, _algo, _pin, rel in fetch_toolchain.NATIVE + fetch_toolchain.MAKE:
        urls[name] = fetch_toolchain.MIRRORS[0] + rel
    return urls


def host_grub():
    """The version of the GRUB the images were made with ('2.16'), or None."""
    for tool in ("grub-mkimage", "grub2-mkimage"):
        try:
            out = subprocess.run([tool, "--version"], capture_output=True, text=True).stdout
        except OSError:
            continue
        m = re.search(r"\) (?:\d+:)?(\d+\.\d+)", out)
        return m.group(1) if m else None
    return None


def rows_for(stagings):
    """[(name, algo, pin, url, size or None)], each tarball once."""
    urls, rows = upstream_urls(), []
    for notice, pins, dest_dir, _tool in SOURCE_SETS:
        if not any(os.path.exists(os.path.join(s, "usr", "share", "licenses", notice)) for s in stagings):
            continue
        for name, algo, pin in pins:
            if any(r[0] == name for r in rows):
                continue
            local = os.path.join(dest_dir, name)
            size = os.path.getsize(local) if os.path.isfile(local) and \
                fetch_toolchain.digest(local, algo) == pin else None
            rows.append((name, algo, pin, urls[name], size))
    return rows


def problem(row):
    """Why `row`'s address does not serve the pinned file, or None."""
    name, _algo, _pin, url, size = row
    if size is None:
        return f"{name} is not here to compare with (missing, or off its pin)"
    # A plain client name: SourceForge answers fetch_extras' with 403.
    req = urllib.request.Request(url, method="HEAD", headers={"User-Agent": "link-check/1.0"})
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            got = r.headers.get("Content-Length")
    except OSError as e:
        return f"{url} does not answer: {e}"
    return None if got == str(size) else f"{url} serves {got} bytes, the pinned file has {size}"


def main():
    args = sys.argv[1:]
    check = "--check" in args
    stagings = [a for a in args if a != "--check"]
    if not stagings:
        sys.exit(__doc__.strip().splitlines()[2].strip())
    rows = rows_for(stagings)
    grub = any(os.path.exists(os.path.join(s, "install", "core.img")) for s in stagings)
    version = host_grub() if grub else None
    pinned = version == GRUB_VERSION
    if pinned:
        rows.insert(0, GRUB)
    if check:
        if not grub or not pinned:
            refuse(f"the images boot with GRUB {version or '(unknown)'}, and the source pinned here is "
                   f"{GRUB_VERSION}'s (GRUB, tools/build/release_sources.py)")
        with concurrent.futures.ThreadPoolExecutor(8) as ex:
            bad = [p for p in ex.map(problem, rows) if p]
        if bad:
            refuse("\n  ".join(["the source of what the images carry cannot be pointed at:"] + bad))
    if not rows and not grub:
        return
    print("\nSome programs on SaunaOS's images are built from source that is not in its\n"
          "own repository, https://github.com/eveningworks/saunaos. Each one's exact\n"
          "source is the upstream release below, with the changes in\n"
          "toolchain/patches/ and userland/third_party/scummvm/ and the build\n"
          "scripts in tools/build/, all in that repository:")
    for name, algo, pin, url, _size in rows:
        print(f"\n  {name}\n    {url}\n    {algo} {pin}")
        if name == GRUB[0]:
            print(f"    built, unchanged for these images, by the recipe at\n    {GRUB_RECIPE}")
    if grub and not pinned:
        print(f"\n  GRUB {version or ''}\n    the package of the system the image was built on; its source is there")


if __name__ == "__main__":
    main()
