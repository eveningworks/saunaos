#!/usr/bin/env python3
"""Serve SaunaOS builds to machines running /bin/update, on three channels.

    python3 tools/dev/update_server.py                  # every channel, 0.0.0.0:8080
    python3 tools/dev/update_server.py --publish        # this build -> `main` (preflight-passed)
    python3 tools/dev/update_server.py --list           # published builds; M = main, R = release
    python3 tools/dev/update_server.py --promote NAME   # point `main` at another one
    python3 tools/dev/update_server.py --promote NAME --to release   # release a main build
    python3 tools/dev/update_server.py --install-service   # run it under systemd --user
    python3 tools/dev/update_server.py --print [--channel stable]
    python3 tools/dev/update_server.py --throttle 300   # 300 KiB/s: watch the progress bar

The PULL half of docs/design/update-design.md: a machine runs `update` (or the
System Update window) and fetches from here; nothing listens on the
machine. `remote.py flash` is the PUSH half and still the tool for a
machine with no network configuration yet.

THREE CHANNELS, DECLARED BY THE SERVER -- A MACHINE NAMES THE SERVER, THEN PICKS ONE
------------------------------------------------------------------------------------
    http://<host>:8080/channels  the list below, and which one is the default
    http://<host>:8080/dev       this checkout's seed/sync, LIVE: every
                                 `make iso` is at once what a machine gets.
                                 Marked `internal`: a released image lists it
                                 only when asked to (update.show_internal)
    http://<host>:8080/main      the published snapshot `current` points at,
                                 under ~/.local/share/saunaos/updates. `/stable`
                                 is the same channel, for the machines whose
                                 address still names it
    http://<host>:8080/release   the snapshot `release` points at: a `main`
                                 build PROMOTED, never rebuilt

`dev` is what a VM wants while a build is being worked on. `main` is what
a machine somebody USES wants: a build only arrives there when it is
published (after preflight, say), and a publish is a COPY, so rebuilding
the checkout never reaches it. `release` is a version that was released:
the same files `main` served, approved -- WSUS's approval, apt's
suite moved between pockets. OSTree's summary file is the shape of
`/channels`: one remote, the refs it carries listed by the remote. `--publish` refuses a build preflight has
not passed on this exact tree (tools/lib/preflight_stamp.py; `--force`
overrides), and `dev` answers 503 while a `make iso` is writing it
(build/.seeding).
apt's published repository and WSUS's approval step are the shape. The
last few snapshots are kept, so `--promote` is also the rollback.

`/channels` is one line per channel, tab-separated, in the server's order:

    # SaunaOS update channels
    default main
    alias stable main
    <id> TAB <title> TAB <flags> TAB <version> TAB <built> TAB <description>

with flags `internal` or `-`, and `-` for the version and date of a
channel with nothing in it yet. A server from before it answers 404, and
a machine then uses its address as one channel, as it always did.

Each channel serves
    GET <channel>/manifest      one line per file:  <crc32> <size> <path> [opts]
                                (<path> URL-quoted: some names have spaces)
    GET <channel>/files/<path>  that file, and ONLY a file the manifest names
    GET <channel>/notes         what changed, newest commit first (below);
                                404 from a build published before it existed
    GET <channel>/source/       the build's SOURCE, beside its binaries: a
                                listing, then GET <channel>/source/<name>
                                for each file (below); 404 on `dev`
    GET <channel>/builds/<commit>/manifest, .../files/<path>
                                ONE BUILD, by its `# commit`, whatever the
                                channel serves now: what `component add`
                                fetches, at the machine's own build
                                (docs/design/software-design.md). `main` and
                                `release` look in every kept snapshot, `dev`
                                answers only for the build it is serving;
                                404 for a build pruned or never published

THE SOURCE IS SERVED FROM THE SAME PLACE AS THE BINARIES
--------------------------------------------------------
GPL-2's section 3 counts source offered "from the same place" as the
binaries as distributing it, and GPL-3's 6(d) asks the distributor to
keep it available -- so each published build carries `source/`: a `git
archive` of its commit (vendored ports included), and the pinned upstream
release tarballs whenever the build carries the shared C++ runtime, the
native toolchain, make or ScummVM (SOURCE_SETS). A tarball is stored ONCE under `<store>/sources/` and hard-linked
into each build, so ten builds with GCC cost one GCC. Debian's source
packages beside its binaries are the shape.

RELEASE NOTES ARE `Release-note:` TRAILERS, collected from `git log`
---------------------------------------------------------------------
A commit that changes something a person can see carries one or more

    Release-note: fixed: Force-quitting System Update could freeze the desktop.

with the kind `new`, `improved` or `fixed`, in the user's words (GitLab's
`Changelog:` trailer is the shape). A change to the OS that nobody SEES
says what it did the same way, with an area:

    Release-note: internal: Sound: The sound path is 32 bits wide, so a 24-bit file reaches a 24-bit card whole.

and an OS commit with no trailer at all is listed by its SUBJECT, its
prefix mapped to an area (`usnd:` is Sound) -- System Update folds these
under one "Under the hood" row below the visible ones. ONLY THE OS
COUNTS: a commit whose files are all docs, tools, tests or repository
housekeeping (nothing under kernel/, userland/, apps/ or data/ that is
not a test) is `<sha> -` whatever it says, and is not shown at all.

The notes file is one line per commit, newest first -- `<sha> <kind>
<text>`, `<sha> internal <Area>: <text>`, or `<sha> -` -- and the CLIENT
cuts it at its own build, as apt-listchanges cuts a changelog at the
installed version. A trailer with any other kind is left out with a
warning, never guessed at.

A commit that went out WITHOUT one gets it as a git note, which changes
no SHA (`git notes` is how Gerrit keeps its review data on commits):

    git notes --ref=release add -m "fixed: <text>" <sha>
    git push origin refs/notes/release

one `<kind>: <text>` per line, read the same way as the trailer.

The `dev` manifest is GENERATED from the staging tree `make iso` seeds on
every request, never kept beside it -- a list maintained by hand is a
pointer somebody forgets to update. The trees and the new-files-only rule
for /etc and /home are `remote.py`'s USERLAND_TREES, imported rather than
copied, so the push and the pull agree about what a machine's own files
are. The kernel is offered twice, the ELF and the gzipped image, and the
client picks by what its GRUB can load. A `stable` snapshot freezes that
manifest and the files it names at publish time.

A STALE STAGING TREE IS REFUSED (503 with the reason), on `dev` per
request and by `--publish` outright: `make all` without `make iso` leaves
seed/sync one build behind, and a client would faithfully install the
previous build and report success. iso_guard's check, and its
SAUNAOS_ALLOW_STALE_ISO bypass.

WHAT IT IS NOT
--------------
Not authenticated. The crc32 in the manifest proves a file arrived
intact, not who built it: anyone who can answer on this port is the
update server. Bind to a LAN you trust.
"""
import argparse
import datetime
import fcntl
import http.server
import json
import re
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import iso_guard          # noqa: E402
import preflight_stamp    # noqa: E402
import snapshot  # noqa: E402
import disk_guest         # noqa: E402
from remote import USERLAND_TREES, is_conffile   # noqa: E402
import fetch_toolchain    # noqa: E402
import fetch_scummvm      # noqa: E402
import components         # noqa: E402

REPO = toolpath.REPO
# Where GRUB reads the kernel. The updater puts a `kernel` line there
# whatever path it names (upd.c).
KERNEL_TARGET = "/boot/kernel.bin"
STORE = os.path.join(os.environ.get("XDG_DATA_HOME") or os.path.expanduser("~/.local/share"),
                     "saunaos", "updates")
SEEDING = os.path.join(REPO, "build", ".seeding")   # the Makefile's seed step, while it runs
UNIT_NAME = "saunaos-update.service"
UNIT_TEMPLATE = os.path.join(REPO, "tools", "systemd", UNIT_NAME)
VERSION_H = os.path.join(REPO, "kernel", "include", "api", "version.h")
NOTE_KINDS = ("new", "improved", "fixed", "internal")

# What ships: a commit touching none of these (or only tests in them) is
# not the OS's, and the notes leave it out entirely.
OS_DIRS = ("kernel/", "userland/", "data/",
           "apps/")    # the ring-0 shell before kernel/shell/; older commits name it

# A subject's prefix as the area it is listed under, for an OS commit
# that wrote no `internal:` trailer. Unlisted prefixes are used as they
# are, capitalised.
AREAS = {
    "System": "kernel sched mm proc smp acpi irq boot init signals syscall abi kdebug "
              "module modules locale version",
    "Storage": "fs tfs3 fat32 vfs ahci ata nvme block storage mount mkfs fsck",
    "Sound": "sound usnd soundd hda ac97 audio usb-audio usbaudio midi flac mp3 aplay",
    "Network": "net netd tcp udp dhcp ntpd wget httpd tls tftp e1000 r8169 aq rtl_usb dns",
    "USB": "usb xhci",
    "Graphics": "intel display gfx modeset virtio-gpu scanout uimg",
    "Input": "keyboard kbs input win_input mouse touchpad osk",
    "Desktop": "wm tray taskbar desktop start savers icons ui uapp ucrt utext font fonts "
               "cursor cursors compositor keycapture theme",
    "Updates": "update sysupdate",
    "Programs": "libc tolibc ldso dash tosh shell bin lib uargs",
}
AREA_OF = {p: area for area, words in AREAS.items() for p in words.split()}


# Subjects that say a commit is not the OS's, whatever it touched: a
# README edit that swept in a stray file is still a README edit.
NOT_OS = {p.lower() for p in "README docs roadmap tools skill repo chore release review "
          "licenses LICENSE screenshots ci".split()}


def _is_os_change(files, subject=""):
    prefix, sep, _ = subject.partition(":")
    if sep and prefix.strip().lower() in NOT_OS:
        return False
    for f in files:
        if not f.startswith(OS_DIRS):
            continue
        base = f.rsplit("/", 1)[-1]
        if "/tests/" in f or base.endswith("_test.c") or base.startswith("ktest"):
            continue
        return True
    return False


def _fallback(subject):
    """`usnd: widen the path` as ("Sound", "Widen the path")."""
    prefix, sep, rest = subject.partition(":")
    if not sep or not rest.strip() or " " in prefix.strip():
        return "Other", subject.strip()
    p = prefix.strip()
    rest = rest.strip()
    return AREA_OF.get(p.lower(), p[:1].upper() + p[1:]), rest[:1].upper() + rest[1:]
NOTES_COMMITS = 200       # how far back a machine can be and still get "since your build"
NOTES_REF = "refs/notes/release"   # notes added AFTER the commit, one `<kind>: <text>` per line


class Unavailable(Exception):
    """A channel with nothing to serve right now; the text says why."""


class Manifest:
    """The manifest text and the file each served path maps to.

    crc32 is cached per (path, size, mtime), so regenerating on every
    request costs a stat per file after the first."""

    def __init__(self, staging, kernel=True, kernel_elf=None, kernel_media=None):
        self.staging = staging
        self.kernel = kernel
        # Overridable so a test can serve a DIFFERENT kernel; "" leaves
        # the gzipped one out.
        self.kernel_elf = kernel_elf or os.path.join(REPO, "build", "kernel.bin")
        self.kernel_media = (os.path.join(REPO, "build", "kernel.media")
                             if kernel_media is None else kernel_media)
        self._crc = {}
        self._lock = threading.Lock()

    def _crc32(self, full):
        st = os.stat(full)
        key = (full, st.st_size, st.st_mtime_ns)
        crc = self._crc.get(key)
        if crc is None:
            with open(full, "rb") as fh:
                crc = zlib.crc32(fh.read())
            self._crc[key] = crc
        return crc, st.st_size, st.st_mtime

    def _staged(self, trees):
        """(path on the machine, local file, is it a conffile) for every
        staged file of `trees`, USERLAND_TREES rows."""
        for sub, remote, new_only in trees:
            local_dir = os.path.join(self.staging, sub)
            for root, _dirs, names in os.walk(local_dir):
                for name in sorted(names):
                    full = os.path.join(root, name)
                    if os.path.islink(full):
                        continue
                    rel = os.path.relpath(full, local_dir).replace(os.sep, "/")
                    target = f"{remote}/{rel}"
                    yield target, full, is_conffile(target, new_only)

    def conffiles(self):
        """The conffile lines alone, as the record a fresh image carries
        (tools/build/stage_update_record.py): no commit, no date, so it
        changes only when one of the files does."""
        lines = []
        for target, full, conf in self._staged(t for t in USERLAND_TREES if t[2]):
            if conf:
                crc, size, _ = self._crc32(full)
                lines.append(f"{crc} {size} {_quote(target)} new-only")
        return "".join(ln + "\n" for ln in sorted(lines, key=_line_path))

    def build(self):
        """(text, {served path: local file}, newest mtime)"""
        with self._lock:
            lines, files, seen, newest = [], {}, set(), 0.0
            # Each line names the optional component that holds it
            # (docs/design/software-design.md), from the build's OWN definitions,
            # so a published snapshot tags by the build it is.
            owner = components.owner_map(components.load(
                os.path.join(self.staging, components.STAGED_DIR)))
            for target, full, new_only in self._staged(USERLAND_TREES):
                if target in seen:          # a path two rows reach: the first wins
                    continue
                seen.add(target)
                crc, size, mtime = self._crc32(full)
                newest = max(newest, mtime)
                opts = ["new-only"] if new_only else []
                cid = None if new_only else owner(target)
                if cid:
                    opts.append(f"component={cid}")
                opts = (" " + ",".join(opts)) if opts else ""
                lines.append(f"{crc} {size} {_quote(target)}{opts}")
                files[target] = full
            if self.kernel:
                self._add_kernel(lines, files)
            self._add_fbs_marker(lines, files)
            built = datetime.datetime.fromtimestamp(newest).strftime("%Y-%m-%d %H:%M")
            head = ["# SaunaOS update manifest", f"# version {_version()}",
                    f"# built {built}", f"# commit {_build_id()}"]
            head += [f"# dir {_quote(d)}" for d in self._empty_dirs()]
            return "\n".join(head + sorted(lines, key=_line_path)) + "\n", files

    def _empty_dirs(self):
        """The folders the build ships with nothing in them, which no file
        line would make. Not /home: a folder there is the person's own."""
        out = []
        for root, dirs, names in os.walk(self.staging):
            rel = os.path.relpath(root, self.staging).replace(os.sep, "/")
            if rel == ".":
                dirs[:] = [d for d in dirs if d != "home"]
            elif not dirs and not names:
                out.append(f"/{rel}")
        return sorted(out)

    def snapshot(self):
        if os.path.exists(SEEDING) and os.path.realpath(self.staging) == os.path.realpath(
                os.path.join(REPO, "seed", "sync")):
            raise Unavailable("a `make iso` is writing this build right now, or one failed "
                              "part-way -- try again when it has finished")
        why = _stale_reason(self.staging)
        if why:
            raise Unavailable(f"stale build on the server: {why}")
        return self.build()

    def notes(self):
        return release_notes(_build_id())

    def at_build(self, commit):
        """(text, files) when the staging tree IS that build, else None."""
        return self.snapshot() if _same_build(commit, _build_id()) else None

    # A MACHINE THAT IS UPDATED IS ALREADY SET UP: First-boot setup's
    # marker (userland/libs/base/ufbs.h) goes to every updated machine that has
    # none, so an update never shows a machine the new-machine wizard.
    # `if-missing`: written where absent, and never compared or replaced
    # -- a machine's own "finished"/"skipped" line stays. An updater from
    # before the flag reads it as a plain file, which is right for it too:
    # no machine it runs on has a marker yet.
    def _add_fbs_marker(self, lines, files):
        path = os.path.join(REPO, "build", "fbs-done-by-update")
        text = b"updated from an earlier build\n"
        if not os.path.isfile(path) or open(path, "rb").read() != text:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as fh:
                fh.write(text)
        crc, size, _ = self._crc32(path)
        lines.append(f"{crc} {size} /var/lib/fbs/done if-missing")
        files["/var/lib/fbs/done"] = path

    def _add_kernel(self, lines, files):
        elf, media = self.kernel_elf, self.kernel_media
        if not os.path.isfile(elf):
            return
        crc, size, mtime = self._crc32(elf)
        lines.append(f"{crc} {size} {KERNEL_TARGET} kernel,src=/_kernel/kernel.bin")
        files["/_kernel/kernel.bin"] = elf
        # The gzipped image is made by `make iso`, not `make all`: one
        # older than the ELF is the PREVIOUS kernel, so it is left out.
        if media and os.path.isfile(media) and os.stat(media).st_mtime >= mtime:
            crc, size, _ = self._crc32(media)
            lines.append(f"{crc} {size} {KERNEL_TARGET} kernel-gz,src=/_kernel/kernel.media")
            files["/_kernel/kernel.media"] = media


class Published:
    """A published channel: whatever snapshot `<store>/<link>` points at --
    `current` for main (its name from when it was the only one), `release`
    for release.

    Re-read when the link moves, so a --publish or --promote takes effect
    without restarting the service."""

    def __init__(self, store, link="current", empty="nothing published yet: run "
                 "`update_server.py --publish`"):
        self.store = store
        self.link = link
        self.empty = empty
        self._cached = (None, None, None)

    def current(self):
        link = os.path.join(self.store, self.link)
        return os.path.realpath(link) if os.path.islink(link) else None

    def snapshot(self):
        cur = self.current()
        if not cur or not os.path.isfile(os.path.join(cur, "manifest")):
            raise Unavailable(self.empty)
        if self._cached[0] != cur:
            with open(os.path.join(cur, "manifest")) as fh:
                text = fh.read()
            with open(os.path.join(cur, "index.json")) as fh:
                index = json.load(fh)
            files = {key: os.path.join(cur, "files", rel) for key, rel in index.items()}
            self._cached = (cur, text, files)
        return self._cached[1], self._cached[2]

    def source(self):
        """The current build's source/ directory, or None."""
        cur = self.current()
        d = os.path.join(cur or "", "source")
        return d if cur and os.path.isdir(d) else None

    def notes(self):
        cur = self.current()
        try:
            with open(os.path.join(cur or "", "notes")) as fh:
                return fh.read()
        except OSError:
            return None

    def at_build(self, commit):
        """(text, files) of the kept snapshot whose `# commit` is `commit`,
        newest first, or None -- any snapshot, not only the linked one."""
        builds = os.path.join(self.store, "builds")
        names = sorted((n for n in os.listdir(builds) if not n.startswith(".")), reverse=True) \
            if os.path.isdir(builds) else []
        for n in names:
            d = os.path.join(builds, n)
            try:
                with open(os.path.join(d, "manifest")) as fh:
                    head = fh.read(512)
                if not _same_build(commit, _header(head, "commit")):
                    continue
                with open(os.path.join(d, "manifest")) as fh:
                    text = fh.read()
                with open(os.path.join(d, "index.json")) as fh:
                    index = json.load(fh)
            except (OSError, ValueError):
                continue
            return text, {key: os.path.join(d, "files", rel) for key, rel in index.items()}
        return None


# What `/channels` lists, in this order: (id, title, internal, description).
CHANNELS = (
    ("release", "Release", False, "Released versions only"),
    ("main", "Main", False, "Every gated commit pushed to main"),
    ("dev", "Dev", True, "The latest build, before the gate"),
)
ALIASES = {"stable": "main"}   # the address machines were given before /channels


def _same_build(a, b):
    """Two build ids name one build: one short sha a prefix of the other
    (at least 7 digits), and the same `-dirty` suffix or none."""
    ha, _, sa = (a or "").partition("-")
    hb, _, sb = (b or "").partition("-")
    n = min(len(ha), len(hb))
    return n >= 7 and ha[:n] == hb[:n] and sa == sb


BUILD_ROUTE = re.compile(r"^(.*?)/builds/([0-9a-f]{7,40}(?:-[a-z]+)?)/(manifest|files/.+)$")


def _header(text, key):
    return next((ln[len(key) + 3:] for ln in text.splitlines()
                 if ln.startswith(f"# {key} ")), "")


def channel_list(sources, default):
    """The `/channels` text for {id: source}; a source with nothing to
    serve is still listed, its version and date `-`."""
    lines = ["# SaunaOS update channels", f"default {default}"]
    lines += [f"alias {a} {cid}" for a, cid in ALIASES.items() if cid in sources]
    for cid, title, internal, desc in CHANNELS:
        if cid not in sources:
            continue
        try:
            text, _files = sources[cid].snapshot()
            ver, built = _header(text, "version") or "-", _header(text, "built") or "-"
        except Unavailable:
            ver, built = "-", "-"
        lines.append("\t".join((cid, title, "internal" if internal else "-", ver, built, desc)))
    return "\n".join(lines) + "\n"


def _commit():
    try:
        sha = subprocess.run(["git", "rev-parse", "--short", "HEAD"], cwd=REPO, check=True,
                             capture_output=True, text=True).stdout.strip()
        dirty = subprocess.run(["git", "diff", "--quiet", "HEAD"], cwd=REPO).returncode != 0
        return sha + ("-dirty" if dirty else "")
    except (OSError, subprocess.CalledProcessError):
        return "nogit"


def _build_id():
    """The commit the BUILD came from, as gen_version.sh stamped it --
    not HEAD now, which may be ahead of what `make iso` staged."""
    try:
        with open(VERSION_H) as fh:
            m = re.search(r'#define SAUNAOS_BUILD_ID "([^"]*)"', fh.read())
        if m:
            return m.group(1)
    except OSError:
        pass
    return _commit()


def _uncommitted_reason():
    """Why the build is not exactly HEAD, or None."""
    built = _build_id()
    head = _commit()
    if built.endswith("-dirty"):
        return f"the build is of uncommitted changes ({built})"
    if head.split("-")[0] != built:
        return f"the build is of {built}, but HEAD is {head.split('-')[0]} -- rebuild"
    if head.endswith("-dirty"):
        return "the working tree has changes the build does not include"
    return None


def release_notes(build_id, limit=NOTES_COMMITS):
    """The notes file for a build: its last `limit` commits, newest first."""
    rev = build_id.split("-")[0]
    lines = ["# SaunaOS release notes", f"# commit {build_id}"]
    try:
        out = subprocess.run(
            ["git", "log", f"-n{limit}", "--abbrev=8", f"--notes={NOTES_REF}",
             # THE WHOLE BODY, not %(trailers): git takes trailers only
             # from a message's LAST paragraph, and every commit here ends
             # with a Co-Authored-By paragraph AFTER its Release-note --
             # so the trailer form read nothing, for every commit.
             # The changed files follow each record (--name-only), which is
             # what decides whether a commit is the OS's -- in this ONE
             # call, since /dev serves these per request.
             "--name-only", "--format=%x1d%h%x1f%B%x1f%N%x1e",
             rev],
            cwd=REPO, check=True, capture_output=True, text=True).stdout
    except (OSError, subprocess.CalledProcessError):
        return "\n".join(lines) + "\n"
    for rec in out.split("\x1d"):
        head, _, names = rec.partition("\x1e")
        sha, _, rest = head.strip("\n").partition("\x1f")
        if not sha:
            continue
        body, _, noted = rest.partition("\x1f")
        os_change = _is_os_change([n for n in names.splitlines() if n.strip()],
                                  body.splitlines()[0] if body.strip() else "")
        trailers = [ln for ln in body.splitlines()
                    if ln.lower().startswith("release-note:")]
        said = 0
        visible = 0
        for v in trailers + noted.splitlines():
            v = " ".join(v.split())          # a folded trailer is one line
            if v.lower().startswith("release-note:"):
                v = v[len("release-note:"):].strip()
            if not v:
                continue
            kind, sep, text = v.partition(":")
            kind = kind.strip().lower()
            if not sep or kind not in NOTE_KINDS or not text.strip():
                print(f"update_server: {sha}: Release-note {v!r} is not "
                      f"`<{'|'.join(NOTE_KINDS)}>: <text>` -- left out", file=sys.stderr)
                continue
            if kind == "internal":
                area, sep2, what = text.strip().partition(":")
                if not sep2 or not what.strip() or len(area.strip()) > 20:
                    print(f"update_server: {sha}: Release-note {v!r} is not "
                          f"`internal: <Area>: <text>` -- left out", file=sys.stderr)
                    continue
                if not os_change:
                    continue                 # not the OS's: never listed
                text = f"{area.strip()}: {what.strip()}"
            else:
                visible += 1
            lines.append(f"{sha} {kind} {text.strip()[:300]}")
            said += 1
        if not said and os_change:
            area, what = _fallback(body.splitlines()[0] if body.strip() else "")
            if what:
                lines.append(f"{sha} internal {area}: {what[:300]}")
                said += 1
        if not said:
            lines.append(f"{sha} -")
    return "\n".join(lines) + "\n"


LINKS = {"main": "current", "release": "release"}   # channel -> its link in the store


def _set_current(store, name, link="current"):
    """Point `link` at builds/<name> ATOMICALLY: a new link beside it,
    renamed over it, so the server never finds no link at all."""
    tmp = os.path.join(store, f".{link}.new")
    if os.path.lexists(tmp):
        os.remove(tmp)
    os.symlink(os.path.join("builds", name), tmp)
    os.replace(tmp, os.path.join(store, link))


def _linked(store):
    """The build names a link points at -- never pruned."""
    out = set()
    for link in LINKS.values():
        p = os.path.join(store, link)
        if os.path.islink(p):
            out.add(os.path.basename(os.path.realpath(p)))
    return out


def _by_key(text):
    """{served key: (crc, size)} from a manifest -- the key a file is
    fetched by, which for a kernel line is its src= and not its path."""
    out = {}
    for ln in text.splitlines():
        if ln.startswith("#") or not ln.strip():
            continue
        parts = ln.split(" ", 3)
        if len(parts) < 3:
            continue
        opts = parts[3] if len(parts) > 3 else ""
        src = next((o[4:] for o in opts.split(",") if o.startswith("src=")), None)
        out[src or urllib.parse.unquote(parts[2])] = (parts[0], parts[1])
    return out


# Which pinned tarball sets a build's binaries came from, by the licence
# notice its staging carries (build_native_toolchain.sh,
# build_native_make.sh and build_scummvm.sh write these beside what they
# build): (notice, [(file, algorithm, pin)], where the fetcher keeps them,
# the fetcher, for the README).
SOURCE_SETS = (
    ("cxx-runtime.txt", [r[:3] for r in fetch_toolchain.CROSS if r[0].startswith("gcc-")],
     fetch_toolchain.DEST_DIR, "tools/fetch/fetch_toolchain.py"),
    ("native-toolchain.txt", [r[:3] for r in fetch_toolchain.NATIVE], fetch_toolchain.DEST_DIR,
     "tools/fetch/fetch_toolchain.py"),
    ("native-make.txt", [r[:3] for r in fetch_toolchain.MAKE], fetch_toolchain.DEST_DIR,
     "tools/fetch/fetch_toolchain.py"),
    ("scummvm-build.txt", [(n, "sha256", pin) for n, pin, _url in fetch_scummvm.TARBALLS],
     fetch_scummvm.DEST_DIR, "tools/fetch/fetch_scummvm.py"),
)


def write_source(staging, store, out):
    """`out`/: this commit as an archive, the pinned upstream tarballs the
    build's binaries came from, and a README naming them. Returns the names."""
    os.makedirs(out, exist_ok=True)
    full = subprocess.run(["git", "rev-parse", "HEAD"], cwd=REPO, check=True,
                          capture_output=True, text=True).stdout.strip()
    tree = f"saunaos-{full[:12]}"
    subprocess.run(["git", "archive", "--format=tar.gz", f"--prefix={tree}/",
                    "-o", os.path.join(out, f"{tree}.tar.gz"), full], cwd=REPO, check=True)
    names = [f"{tree}.tar.gz"]
    lic = os.path.join(staging, "usr", "share", "licenses")
    shared = os.path.join(store, "sources")
    fetcher = {}
    for notice, rows, dest_dir, tool in SOURCE_SETS:
        if not os.path.exists(os.path.join(lic, notice)):
            continue
        for tb, algo, pin in rows:
            fetcher[tb] = tool
            kept = os.path.join(shared, tb)
            if not os.path.isfile(kept):
                local = os.path.join(dest_dir, tb)
                # A build that carries the binaries and cannot offer their
                # source must not publish: that is the obligation itself.
                if not os.path.isfile(local) or fetch_toolchain.digest(local, algo) != pin:
                    sys.exit(f"update_server: REFUSING to publish: the build carries {notice[:-4]} "
                             f"but {tb} is missing or does not match its pin, so its source "
                             f"could not be offered -- fetch it again")
                os.makedirs(shared, exist_ok=True)
                shutil.copy2(local, kept + ".partial")
                os.replace(kept + ".partial", kept)
            if tb not in names:
                os.link(kept, os.path.join(out, tb))
                names.append(tb)
    with open(os.path.join(out, "README"), "w") as fh:
        fh.write(f"The source of SaunaOS build {full}, served beside its binaries.\n\n"
                 f"  {tree}.tar.gz  the repository at that commit: SaunaOS, its vendored\n"
                 f"      ports, toolchain/patches/ and the build scripts\n")
        for tb in names[1:]:
            fh.write(f"  {tb}  the pinned upstream release ({fetcher[tb]})\n")
        fh.write("\nLICENSE, at the top of the archive, says what is under which licence.\n")
    return names


# The one profile a published build may carry (configs/release.conf);
# build.conf alone is the other. A debug profile's KASAN kernel, or a
# checkout's build.local.conf, must never become what machines update to.
PUBLISHABLE_PROFILES = {"release"}


def _local_conf_reason(stamp=None):
    """Why the staged build is not one to publish, or None. The seed step
    writes the profile and overrides it was configured with beside the
    staging (build/seed-overrides)."""
    try:
        with open(stamp or os.path.join(REPO, "build", "seed-overrides")) as fh:
            for line in fh:
                if line.startswith("#") and " overrides: " in line:
                    return "it was built with " + line[1:].strip()
                if line.startswith("# kdebug: "):
                    return "its media bake in the kernel GDB stub (KDEBUG / option kdebug)"
                if line.startswith("# profile: "):
                    name = line.split(": ", 1)[1].strip()
                    if name not in PUBLISHABLE_PROFILES:
                        return f"it was built with PROFILE={name}, which is not published"
    except OSError:
        pass
    return None


def restamp():
    """--restamp: rebuild, from clean, a committed tree preflight already passed, so the build
    carries the commit's id -- instead of running preflight again for the id alone."""
    if _uncommitted_reason() is None and preflight_stamp.why_not() is None:
        print("update_server: the build is already HEAD's and preflight-passed: nothing to rebuild")
        return
    dirty = subprocess.run(["git", "status", "--porcelain", "--", ".", *preflight_stamp.EXCLUDE], cwd=REPO,
                           capture_output=True, text=True).stdout.strip()
    if dirty:
        sys.exit("update_server: REFUSING to restamp: the working tree has changes HEAD does not -- commit\n"
                 "  them (preflight's pass covers the tree, and a release is a commit)")
    why = preflight_stamp.why_not(rebuild=True)
    if why:
        sys.exit(f"update_server: REFUSING to restamp: {why}")
    prose = preflight_stamp.prose_drift()
    if prose:
        print(f"update_server: restamp: {len(prose)} prose file(s) (docs/, CLAUDE.md) changed since "
              f"preflight passed: {', '.join(prose[:3])}{', ...' if len(prose) > 3 else ''}; "
              "the static checks run again after the rebuild" +
              "".join(f", then {c}" for c in preflight_stamp.checks_for(prose)))
    guest = disk_guest.running()
    if guest:
        sys.exit(f"update_server: REFUSING to restamp: `make iso` re-seeds disk.img, and {guest}")
    # `make clean` takes build/.preflight-pass with it, so every way out but success puts it back
    # with its old mtime -- a pass lost to a failed rebuild would mean running preflight again,
    # and an mtime of now would let a plain --publish ship a half-rebuilt staging tree.
    stamp = preflight_stamp.read()
    with open(preflight_stamp.STAMP, "rb") as fh:
        saved = fh.read()
    saved_mtime = os.stat(preflight_stamp.STAMP).st_mtime
    done = False
    try:
        for target in ("clean", "all", "iso"):
            log = os.path.join(tempfile.gettempdir(), f"restamp_{target}.log")
            print(f"update_server: restamp: make {target}")
            with open(log, "w") as fh:
                if subprocess.run(["make", target], cwd=REPO, stdout=fh, stderr=subprocess.STDOUT).returncode:
                    sys.exit(f"update_server: restamp: make {target} failed (see {log})")
        # After the build, as preflight runs them: check_deps reads the build's .d files.
        if prose and subprocess.run([sys.executable, os.path.join(REPO, "tools", "runners", "checks.py")],
                                    cwd=REPO).returncode:
            sys.exit("update_server: restamp: the static checks failed on the changed docs (above)")
        # A page the image carries (preflight_stamp.CHECKED_DOCS): the gate's checks that read it, again.
        for check in preflight_stamp.checks_for(prose or []):
            print(f"update_server: restamp: {check}, for the changed pages")
            if subprocess.run([sys.executable, os.path.join(REPO, check)], cwd=REPO).returncode:
                sys.exit(f"update_server: restamp: {check} failed on the changed docs (above)")
        diff = preflight_stamp.config_diff(stamp["config"], preflight_stamp.config_state())
        if diff:
            sys.exit(f"update_server: restamp: the rebuild was configured differently from preflight's: {diff}")
        if preflight_stamp.write():
            sys.exit("update_server: restamp: could not write build/.preflight-pass (no git tree hash)")
        done = True
    finally:
        if not done:
            os.makedirs(os.path.dirname(preflight_stamp.STAMP), exist_ok=True)
            with open(preflight_stamp.STAMP, "wb") as fh:
                fh.write(saved)
            os.utime(preflight_stamp.STAMP, (saved_mtime, saved_mtime))
            print("update_server: restamp: kept preflight's pass (build/.preflight-pass); "
                  "fix the cause and run --restamp again", file=sys.stderr)
    print(f"update_server: restamp: rebuilt {_commit()} -- the tree and configuration preflight passed")


def publish(staging, store, keep, force=False, rebuild=False):
    if rebuild:
        restamp()
    why = _stale_reason(staging)
    if why:
        sys.exit(f"update_server: REFUSING to publish a stale build: {why}\n"
                 "  run `make iso` first")
    # A RELEASE IS A COMMIT. The snapshot's `# commit` and its notes come
    # from the id stamped into the BUILD, so a build of uncommitted work
    # (`-dirty`) or of an earlier HEAD would ship notes that miss the
    # change being published -- cargo publish's dirty-tree refusal.
    why = _uncommitted_reason()
    if why and not force:
        sys.exit(f"update_server: REFUSING to publish: {why}\n"
                 "  The order is: commit, then tools/runners/preflight.sh, then --publish. When\n"
                 "  preflight passed on this same tree before the commit (or the commit after it\n"
                 "  changed only docs/ or CLAUDE.md files), --publish --restamp rebuilds with the commit's id instead.\n"
                 "  (--force publishes anyway)")
    if why:
        print(f"update_server: publishing a build that is not a commit ({why})")
    # A RELEASE IS BUILT AS build.conf SAYS: build.local.conf (what `make
    # menuconfig` saves) is one checkout's experiment, and build_conf.py
    # names its overrides in the conf.mk the build was configured from.
    why = _local_conf_reason()
    if why and not force:
        sys.exit(f"update_server: REFUSING to publish: {why}\n"
                 "  rebuild from build.conf (no build.local.conf) or PROFILE=release, or use\n"
                 "  make menuconfig's S to make a change the default  (--force publishes anyway)")
    if why:
        print(f"update_server: publishing a build with local overrides ({why})")
    # A RELEASE IS A TESTED BUILD. preflight stamps the tree it passed on.
    why = preflight_stamp.why_not()
    if why and not force:
        sys.exit(f"update_server: REFUSING to publish: {why}\n"
                 "  (--force publishes anyway)")
    if why:
        print(f"update_server: publishing WITHOUT a preflight pass ({why})")
    text, files = Manifest(staging).build()
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    name = f"{stamp}-{_commit()}"
    builds = os.path.join(store, "builds")
    os.makedirs(builds, exist_ok=True)
    part = os.path.join(builds, f".{name}.partial")
    shutil.rmtree(part, ignore_errors=True)
    # ONE COPY OF EACH FILE THAT DID NOT CHANGE: a file the main build
    # before this one shipped with the same crc and size is HARD-LINKED
    # from it, so a snapshot costs what changed, not the whole system.
    prev, prev_index = {}, {}
    cur = Published(store).current()
    if cur:
        try:
            with open(os.path.join(cur, "manifest")) as fh:
                prev = _by_key(fh.read())
            with open(os.path.join(cur, "index.json")) as fh:
                prev_index = json.load(fh)
        except (OSError, ValueError):
            prev, prev_index = {}, {}
    mine = _by_key(text)
    index, linked = {}, 0
    for key, local in files.items():
        rel = key.lstrip("/")
        dst = os.path.join(part, "files", rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        old = os.path.join(cur, "files", prev_index[key]) if cur and key in prev_index else None
        if old and key in mine and prev.get(key) == mine[key] and os.path.isfile(old):
            os.link(old, dst)
            linked += 1
        else:
            shutil.copy2(local, dst)
        index[key] = rel
    with open(os.path.join(part, "manifest"), "w") as fh:
        fh.write(text)
    with open(os.path.join(part, "notes"), "w") as fh:
        fh.write(release_notes(_build_id()))
    with open(os.path.join(part, "index.json"), "w") as fh:
        json.dump(index, fh)
    sources = write_source(staging, store, os.path.join(part, "source"))
    os.rename(part, os.path.join(builds, name))    # complete, or not there at all
    _set_current(store, name)
    size = sum(os.path.getsize(p) for p in files.values())
    print(f"published {name}: {len(files)} files, {size // (1024 * 1024)} MiB -> main "
          f"({linked} unchanged, linked to the build before)")
    print(f"  source: {', '.join(sources)}")
    names = sorted(n for n in os.listdir(builds) if not n.startswith("."))
    keep_always = _linked(store)
    for old in names[:-keep] if keep > 0 else []:
        if old != name and old not in keep_always:
            shutil.rmtree(os.path.join(builds, old))
            print(f"pruned {old}")
    return 0


def list_builds(store):
    builds = os.path.join(store, "builds")
    cur = Published(store).current()
    rel = Published(store, "release").current()
    names = sorted(n for n in os.listdir(builds) if not n.startswith(".")) \
        if os.path.isdir(builds) else []
    if not names:
        print(f"nothing published in {store}")
    for n in names:
        path = os.path.join(builds, n)
        info = ""
        try:
            with open(os.path.join(path, "manifest")) as fh:
                hdr = [ln[2:] for ln in fh.read(512).splitlines() if ln.startswith("# ")]
            info = ", ".join(h for h in hdr if h.startswith(("version", "built")))
        except OSError:
            pass
        real = os.path.realpath(path)
        mark = ("M" if cur == real else " ") + ("R" if rel == real else " ")
        print(f"{mark} {n}   {info}")
    return 0


def promote(store, name, to="main"):
    if not os.path.isfile(os.path.join(store, "builds", name, "manifest")):
        sys.exit(f"update_server: no published build called {name} (see --list)")
    _set_current(store, name, LINKS[to])
    print(f"{to} -> {name}")
    return 0


def install_service(args):
    """Fill in the tracked unit template and enable it for this user."""
    with open(UNIT_TEMPLATE) as fh:
        unit = fh.read()
    extra = f" --port {args.port} --bind {args.bind}"
    if args.store != STORE:
        extra += f" --store {args.store}"
    unit = unit.replace("@PYTHON@", sys.executable).replace("@REPO@", REPO) \
               .replace("@ARGS@", extra)
    dest_dir = os.path.expanduser("~/.config/systemd/user")
    os.makedirs(dest_dir, exist_ok=True)
    dest = os.path.join(dest_dir, UNIT_NAME)
    with open(dest, "w") as fh:
        fh.write(unit)
    print(f"wrote {dest}")
    for cmd in (["systemctl", "--user", "daemon-reload"],
                ["systemctl", "--user", "enable", "--now", UNIT_NAME],
                ["systemctl", "--user", "restart", UNIT_NAME]):
        subprocess.run(cmd, check=True)
    print(f"running: `systemctl --user status {UNIT_NAME}`, "
          f"`journalctl --user -u {UNIT_NAME}` for the access log")
    return 0


# A manifest line is space-separated and some names have spaces in them
# (`group.System.Startup target`), so a path is written URL-quoted --
# which is also the form the client puts in its request.
def _quote(path):
    return urllib.parse.quote(path, safe="/")


def _line_path(line):
    return line.split(" ", 3)[2]


def _version():
    try:
        with open(os.path.join(REPO, "VERSION")) as fh:
            return fh.read().strip()
    except OSError:
        return "unknown"


def _stale_reason(staging):
    if os.environ.get(iso_guard.BYPASS_ENV):
        return None
    return iso_guard.check_staging_fresh(staging=staging)


def make_handler(channels, throttle_kib=0, default=None, declared=None):
    """`channels` maps a URL prefix ("/dev", "/stable", or "" for a lone
    source at the root) to anything with snapshot() -> (text, files)."""
    prefixes = sorted(channels, key=len, reverse=True)

    class Handler(http.server.BaseHTTPRequestHandler):
        server_version = "saunaos-update/2"

        def log_message(self, fmt, *args):      # the access log is ours, below
            pass

        def _say(self, status, size=None):
            sz = f"  {size} B" if size is not None else ""
            print(f"{self.client_address[0]:<15} GET {self.path:<40} {status}{sz}",
                  flush=True)

        def _send(self, status, body, ctype="text/plain"):
            self.send_response(status)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(body)
            self._say(status, len(body))

        def _index(self):
            lines = ["SaunaOS update server. Channels:"]
            for p in prefixes:
                try:
                    text, files = channels[p].snapshot()
                    ver = next((ln[2:] for ln in text.splitlines()
                                if ln.startswith("# built")), "")
                    lines.append(f"  {p or '/'}  {len(files)} files, {ver}")
                except Unavailable as e:
                    lines.append(f"  {p or '/'}  unavailable: {e}")
            self._send(200, ("\n".join(lines) + "\n").encode())

        def _source(self, channel, name):
            d = getattr(channel, "source", lambda: None)()
            if not d:
                self._send(404, b"no source here -- a published channel (main, release) "
                                b"serves its build's source\n")
                return
            listing = sorted(os.listdir(d))
            if name == "":
                body = "".join(f"{n}  {os.path.getsize(os.path.join(d, n))}\n" for n in listing)
                self._send(200, body.encode())
                return
            name = urllib.parse.unquote(name)
            if name not in listing:     # a name from the listing, never a path
                self._send(404, b"not in this build's source\n")
                return
            self._file(os.path.join(d, name))

        def _file(self, local):
            size = os.path.getsize(local)
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(size))
            self.send_header("Connection", "close")
            self.end_headers()
            step = 16384 if throttle_kib else 65536
            with open(local, "rb") as fh:
                while True:
                    chunk = fh.read(step)
                    if not chunk:
                        break
                    self.wfile.write(chunk)
                    if throttle_kib:
                        time.sleep(len(chunk) / (throttle_kib * 1024.0))
            self._say(200, size)

        def _build(self, prefix, commit, rest):
            at = getattr(channels[prefix], "at_build", None)
            try:
                got = at(commit) if at else None
            except Unavailable as e:
                self._send(503, f"{e}\n".encode())
                return
            if not got:
                self._send(404, f"build {commit} is not on this server -- update first\n".encode())
                return
            text, files = got
            if rest == "manifest":
                self._send(200, text.encode())
                return
            local = files.get(urllib.parse.unquote(rest[len("files"):]))
            if not local:
                self._send(404, b"not in that build's manifest\n")
                return
            self._file(local)

        def do_GET(self):
            if self.path == "/channels" and declared:
                self._send(200, channel_list(declared, default).encode())
                return
            m = BUILD_ROUTE.match(self.path)
            if m and m.group(1) in channels:
                self._build(m.group(1), m.group(2), m.group(3))
                return
            src = next((p for p in prefixes if self.path.startswith(p + "/source/")), None)
            if src is not None:
                self._source(channels[src], self.path[len(src + "/source/"):])
                return
            prefix = next((p for p in prefixes if self.path in (p + "/manifest", p + "/notes")
                           or self.path.startswith(p + "/files/")), None)
            if prefix is None:
                if self.path in ("/", ""):
                    self._index()
                else:
                    self._send(404, ("not found -- the server address names a channel: "
                                     + " or ".join(p + "/" for p in prefixes if p)
                                     + "\n").encode())
                return
            try:
                text, files = channels[prefix].snapshot()
            except Unavailable as e:
                print(f"update_server: {prefix or '/'} unavailable: {e}", flush=True)
                self._send(503, f"{e}\n".encode())
                return
            rest = self.path[len(prefix):]
            if rest == "/manifest":
                self._send(200, text.encode())
                return
            if rest == "/notes":
                notes = getattr(channels[prefix], "notes", lambda: None)()
                if notes is None:
                    self._send(404, b"no release notes for this build\n")
                else:
                    self._send(200, notes.encode())
                return
            local = files.get(urllib.parse.unquote(rest[len("/files"):]))
            if not local:
                self._send(404, b"not in the manifest\n")
                return
            self._file(local)

    return Handler


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--staging", default=os.path.join(REPO, "seed", "sync"),
                    help="the dev channel's tree (default: this checkout's seed/sync)")
    ap.add_argument("--store", default=STORE, help=f"published builds (default {STORE})")
    ap.add_argument("--bind", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--no-kernel", action="store_true",
                    help="leave the kernel out of the dev manifest")
    ap.add_argument("--print", action="store_true", help="print a manifest and exit")
    ap.add_argument("--channel", choices=("dev", "main", "stable", "release"), default="dev",
                    help="which one --print shows")
    ap.add_argument("--default", choices=("dev", "main", "release"), default="main",
                    help="the channel /channels names as the default (default main)")
    ap.add_argument("--publish", action="store_true",
                    help="snapshot the current build and make it `main`")
    ap.add_argument("--force", action="store_true",
                    help="with --publish: publish a build preflight has not passed")
    ap.add_argument("--restamp", action="store_true",
                    help="with --publish: rebuild from clean so the build carries HEAD's id, when "
                         "preflight passed on this same tree and configuration before the commit")
    ap.add_argument("--keep", type=int, default=5, metavar="N",
                    help="published builds to keep (default 5)")
    ap.add_argument("--list", action="store_true", help="list published builds")
    ap.add_argument("--promote", metavar="NAME", help="point `main` at a published build")
    ap.add_argument("--to", choices=("main", "release"), default="main",
                    help="with --promote: which channel (release: a version was released)")
    ap.add_argument("--install-service", action="store_true",
                    help=f"install and start {UNIT_NAME} under systemd --user")
    ap.add_argument("--throttle", type=int, default=0, metavar="KIB",
                    help="send at most KIB KiB/s per file -- to watch progress on a fast link")
    args = ap.parse_args()

    if args.install_service:
        return install_service(args)
    if args.list:
        return list_builds(args.store)
    if args.promote:
        return promote(args.store, args.promote, args.to)
    if not os.path.isdir(args.staging):
        sys.exit(f"update_server: no {args.staging} -- run `make iso` first")
    if args.restamp and not args.publish:
        ap.error("--restamp goes with --publish")
    if args.publish:
        # THE BUILD THE GATE TESTED is in the copy it ran in (tools/lib/snapshot.py), when that was of
        # this commit: published from there, by its own publisher, under the same refusals.
        passed = None if args.force else snapshot.gated_for(REPO)
        if passed:
            print(f"update_server: publishing the build the gate passed, {passed}", flush=True)
            argv = [sys.executable, os.path.join(passed, "tools", "dev", "update_server.py"), "--publish",
                    "--store", os.path.abspath(args.store), "--keep", str(args.keep)]
            with snapshot.gated_lock(fcntl.LOCK_SH):      # a gate that passes now waits to replace it
                if snapshot.gated_for(REPO) != passed:
                    sys.exit("update_server: the gated copy was replaced just now -- run this again")
                return subprocess.run(argv, cwd=passed, env=dict(os.environ, **{snapshot.IN_COPY: passed})).returncode
        return publish(args.staging, args.store, args.keep, args.force, args.restamp)

    sources = {
        "dev": Manifest(args.staging, kernel=not args.no_kernel),
        "main": Published(args.store),
        "release": Published(args.store, "release", "nothing released yet: run "
                             "`update_server.py --promote NAME --to release`"),
    }
    if args.print:
        cid = ALIASES.get(args.channel, args.channel)
        try:
            sys.stdout.write(sources[cid].snapshot()[0])
        except Unavailable as e:
            sys.exit(f"update_server: {args.channel}: {e}")
        return 0
    for name, src in sources.items():
        try:
            text, files = src.snapshot()
            print(f"{name}: {len(files)} files")
        except Unavailable as e:
            print(f"{name}: unavailable for now -- {e}")
    prefixes = {f"/{cid}": src for cid, src in sources.items()}
    prefixes.update({f"/{a}": sources[cid] for a, cid in ALIASES.items()})
    srv = http.server.ThreadingHTTPServer(
        (args.bind, args.port),
        make_handler(prefixes, args.throttle, default=args.default, declared=sources))
    print(f"serving http://{args.bind}:{args.port}/channels: dev, main (also /stable) and "
          f"release, default {args.default}  (a QEMU guest reaches this host as 10.0.2.2)",
          flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
