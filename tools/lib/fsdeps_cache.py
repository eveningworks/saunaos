"""Skip a GUI tool whose inputs are what they were when it last passed.

    python3 tools/runners/gui_regress.py            # skips what is unchanged
    python3 tools/runners/gui_regress.py --full     # runs every tool
    python3 tools/lib/fsdeps_cache.py --why paint   # what would make it run
    python3 tools/lib/fsdeps_cache.py --why paint --last   # what made it run last

THE SHAPE is BuildXL's and Bazel's test cache: a test's result is reused
when its INPUTS hash the same as at its last pass. The inputs are
OBSERVED, not declared (tup's file monitor, BuildXL's sandbox), so they
cannot go stale the way a hand-kept map would:

  * the RUN's: the image recipe, the boot line, QEMU's version and the
    kernel's GLOBAL part -- its link (linker script, flags, the list of
    objects), its assembly objects (the boot path, the entry stubs) and
    every object with no code -- any of these changing reruns everything;
  * the TOOL's kernel objects: every object whose code its guests ran,
    from a QEMU plugin's record of each kernel block translated
    (kcover.py), each hashed by its sections bar debug information, so a
    comment or a moved line changes nothing. krelocs.o and ksyms.o are
    not hashed: the objects and the layout determine them. Coverage that
    cannot be trusted keys the tool on the whole kernel instead;
  * the TOOL's guest inputs: every path the guest named while it ran, from
    boot on (`/dev/fsdeps`, the kernel's `fsdeps=1`; kernel/fs/fsdeps.c),
    hashed from the seed trees the fresh image is built from. A path that
    is missing is an input (a file appearing changes behaviour), and a
    directory's input is its list of names;
  * the TOOL's host inputs: every file under the repository its Python
    processes imported or opened for reading (hostdeps.py's audit hook),
    the tool's own script among them.

THE BUILD STAMPS ARE MASKED before anything is hashed: the commit id,
the full SHA and the build time are compiled into toywm, tosh and others
and written to /etc/os-release (kernel/include/api/version.h,
build_date.h; which values, stamps() reads from the STAGED os-release --
the kernel carries none, its id being a hash of its own objects),
so unmasked every commit would rerun every tool. A `-dirty` id is longer
than a clean one; every stamp is an array of one fixed size
(SAUNAOS_STAMP_ARRAY, version.h), so that moves nothing after it, and
the NUL padding that ends a string holding a stamp is hashed as one NUL
-- so an uncommitted build of a commit's source matches the commit. Only
what really differs differs: the About programs say "plus local
changes". A tool still keeps its last few passing entries (KEEP).

WHAT IT CANNOT SEE, stated plainly: what a NON-Python program the tool
starts reads on the host (a `make`, a shell script), timing (a flaky tool's pass is
reused like any other), the network, and a guest path under a virtual
mount (VIRTUAL below), whose contents the kernel makes -- the kernel's
objects stand for those -- and data one kernel object defines and another
object's code reads, while none of the first object's code runs. A run with --kvm, --race-delay, --repeat, --disk
or --no-fresh neither reads nor writes the cache.

An entry is written only for a PASS, and only when both lists were
complete; a FAIL deletes the tool's entries.
"""

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import kcover  # noqa: E402
import test_history  # noqa: E402

REPO = toolpath.REPO
SEED = os.path.join(REPO, "seed")
# The seed trees the fresh image is written from (tfs3_writer.py sync).
SEED_ROOTS = ("exact", "once", "sync")
# Guest paths whose contents are not on the image: devices, memory file
# systems, mount points, the FAT /boot (the kernel and boot line are in
# the run key).
VIRTUAL = ("/dev", "/tmp", "/run", "/proc", "/net", "/mnt", "/media", "/boot", "/var/tmp")
# What the fresh image and its boot are made from.
RUN_FILES = ("build/grub-disk.cfg", "tools/build/seed_disk.py",
             "tools/build/tfs3_writer.py", "tools/build/install_grub.py",
             "tools/lib/fresh_disk.py", "tools/lib/fsdeps_cache.py", "tools/lib/hostdeps.py",
             "tools/lib/kcover.py", "tools/lib/kcover_plugin.c",
             # Not imported by a tool, yet each starts every guest: QEMU's
             # command line, and the per-tool flags and environment.
             "tools/lib/vm.py", "tools/runners/gui_regress.py")
INCOMPLETE = "!incomplete"
STAMP_MARK = b"\x01stamp\x01"   # a stamp masked
STAMP_BYTES = 256                # version.h's SAUNAOS_STAMP_BYTES: a stamp array's size
VERSION = 3          # 3: per-tool kernel objects; 2: stamps of a fixed size, their padding one NUL
KEEP = 4             # passing entries kept per tool, newest first
GZIP_MAX = 256 << 20 # a gzip file larger than this inflated is hashed as it is (file_hash())
# The generated headers whose string values are masked (gen_version.sh).
STAMP_HEADERS = ("kernel/include/api/version.h", "kernel/include/api/build_date.h")
STAMP_MACROS = ("SAUNAOS_BUILD_ID", "SAUNAOS_SOURCE_URL", "SAUNAOS_BUILD_DATE")
# The image's own record of its build, staged with the binaries (the Makefile's seed step).
OS_RELEASE = "seed/sync/etc/os-release"
KERNEL = "build/kernel.bin"
# Made at the link from the other objects and the layout: what they hold
# changes when any object grows, and says nothing a tool's objects do not.
KERNEL_DERIVED = ("build/krelocs.o", "build/ksyms.o")
# The kernel link's flags, read from the Makefile (running `make` rewrites version.h).
LDFLAGS_RE = re.compile(r"^LDFLAGS\s*=.*$", re.M)


def cache_dir():
    d = test_history.history_dir()
    return os.path.join(d, "fsdeps-cache") if d else None


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def _os_release():
    """The staged os-release's fields, or {} -- written when the image is
    seeded, so it names the build the binaries are, where version.h names
    whatever commit the last `make` (a dry run included) parsed at."""
    try:
        with open(os.path.join(REPO, OS_RELEASE)) as f:
            text = f.read()
    except OSError:
        return {}
    return {k: v.strip().strip('"') for k, _, v in
            (line.partition("=") for line in text.splitlines()) if v}


def stamps():
    """The stamp strings of the build being hashed, longest first, as
    bytes: what masking replaces. READ FROM THE STAGED os-release, not from
    version.h: any `make` rewrites version.h for the commit checked out,
    while the binaries stay the last build's until the next one, and
    masking with the wrong id hashes every binary as changed. version.h
    is the fallback for a tree never staged."""
    out = set()
    osr = _os_release()
    m = re.fullmatch(r"([0-9a-f]{7,40})((?:-dirty)?)", osr.get("BUILD_ID", ""))
    if m:
        bid, dirty = m.groups()
        out.update({bid, bid + dirty})
        if osr.get("SAUNAOS_BUILD_DATE"):
            out.add(osr["SAUNAOS_BUILD_DATE"])
        try:   # the full SHA is in userland's source URL, not the kernel
            sha = subprocess.run(["git", "rev-parse", "--verify", "--quiet", bid + "^{commit}"],
                                 cwd=REPO, capture_output=True, text=True, timeout=20).stdout.strip()
        except (OSError, subprocess.SubprocessError):
            sha = ""
        if re.fullmatch(r"[0-9a-f]{40}", sha):
            out.add(sha)
    else:
        for rel in STAMP_HEADERS:
            try:
                with open(os.path.join(REPO, rel)) as f:
                    text = f.read()
            except OSError:
                continue
            for d in re.finditer(r'#define\s+(\w+)\s+"([^"]*)"', text):
                if d.group(1) in STAMP_MACROS:
                    out.add(d.group(2))
                    full = re.search(r"[0-9a-f]{40}", d.group(2))
                    if full:
                        out.add(full.group(0))
                if d.group(1) == "SAUNAOS_BUILD_ID":
                    out.add(d.group(2).split("-")[0])
    return sorted((s.encode() for s in out if len(s) >= 7), key=len, reverse=True)


_STAMPS = None


def mask(data):
    """`data` with this build's stamps masked."""
    global _STAMPS
    if _STAMPS is None:
        _STAMPS = stamps()
    if any(s in data for s in _STAMPS):
        data = _unpad(data, _STAMPS)
        for s in _STAMPS:                # longest first: an id with "-dirty" before the id
            data = data.replace(s, STAMP_MARK)
    return data


def file_hash(path):
    """The file's hash with this build's stamps masked; "-" for none."""
    global _STAMPS
    if _STAMPS is None:
        _STAMPS = stamps()
    try:
        with open(path, "rb") as f:
            data = f.read()
    except OSError:
        return "-"
    if data[:2] == b"\x1f\x8b":
        # A gzip file that HOLDS a stamp (/install/kernel.bin is the kernel gzipped) by what it holds:
        # the stamp is out of masking's sight in the compressed stream, and the header carries the build's
        # time. Any other gzip file keeps its raw bytes, so a fixture re-encoded is a change. Bounded.
        try:
            d = zlib.decompressobj(31)
            inner = d.decompress(data, GZIP_MAX)
            if not d.unconsumed_tail and any(s in inner for s in _STAMPS):
                data = inner
        except zlib.error:
            pass
    return _sha(mask(data))


def _unpad(data, stamps):
    """`data` with the padding after each string holding a stamp cut to one NUL, up to STAMP_BYTES
    past the stamp: the array SAUNAOS_STAMP_ARRAY made ends before that, and a longer id ("-dirty") leaves
    less padding in it. The bound is the stamp's, not the array's start, which the bytes cannot show; a
    clean and a dirty build have the stamp at the same place, so both are cut to the same point."""
    cuts = set()
    for s in stamps:
        at = data.find(s)
        while at >= 0:
            end = data.find(b"\0", at)
            if end >= 0:
                stop = end + 1
                limit = at + STAMP_BYTES
                while stop < limit and stop < len(data) and data[stop] == 0:
                    stop += 1
                if stop > end + 1:
                    cuts.add((end + 1, stop))
            at = data.find(s, at + 1)
    if not cuts:
        return data
    out, pos = [], 0
    for a, b in sorted(cuts):
        if a < pos:
            continue
        out.append(data[pos:a])
        pos = b
    out.append(data[pos:])
    return b"".join(out)


class Hasher:
    """Hashes guest and host paths, each once per run."""

    def __init__(self):
        self._guest = {}
        self._host = {}
        self._kobj = {}
        self._kmap = False
        self._whole = None

    def kmap(self):
        """build/kernel.map, parsed once (None without one)."""
        if self._kmap is False:
            self._kmap = kcover.load_map()
        return self._kmap

    def kobj(self, rel):
        """(hash, has_code) of a kernel object, its debug sections left out."""
        h = self._kobj.get(rel)
        if h is None:
            h = self._kobj[rel] = kcover.section_hash(os.path.join(REPO, rel), mask)
        return h

    def kernel_whole(self):
        if self._whole is None:
            self._whole = file_hash(os.path.join(REPO, KERNEL))
        return self._whole

    def kernel_global(self):
        """What every tool's kernel shares (the docstring's RUN part); the
        whole kernel's hash without a link map."""
        kmap = self.kmap()
        if kmap is None or not kmap.objects:
            return "whole:" + self.kernel_whole()
        h = hashlib.sha256()
        h.update(f"ld={file_hash(os.path.join(REPO, 'kernel/arch/x86_64/linker.ld'))}\n".encode())
        try:
            with open(os.path.join(REPO, "Makefile")) as f:
                m = LDFLAGS_RE.search(f.read())
            h.update(f"flags={m.group(0) if m else '?'}\n".encode())
        except OSError:
            h.update(b"flags=-\n")
        for rel in kmap.objects:
            h.update(f"o={rel}\n".encode())
            if self.kernel_global_object(rel):
                h.update(f"{rel}={self.kobj(rel)[0]}\n".encode())
        return h.hexdigest()

    def kernel_global_object(self, rel):
        """Is this object in the global part: built from assembly, or no code?"""
        if rel in KERNEL_DERIVED:
            return False
        if rel.startswith("build/") and os.path.exists(os.path.join(REPO, rel[6:-2] + ".asm")):
            return True
        return not self.kobj(rel)[1]

    def kernel_part(self, ran):
        """A tool's kernel input: {"objects": {object: hash}} for the
        objects in `ran` the global part does not cover, or {"whole": hash}
        when `ran` is None (its coverage unusable)."""
        if ran is None or self.kmap() is None:
            return {"whole": self.kernel_whole()}
        return {"objects": {o: self.kobj(o)[0] for o in sorted(ran)
                            if o not in KERNEL_DERIVED and not self.kernel_global_object(o)}}

    def kernel_stale(self, part):
        """Why a stored kernel part does not match this build: [] when it does."""
        if not isinstance(part, dict):
            return ["the kernel (no record of it)"]
        if "whole" in part:
            return [] if part["whole"] == self.kernel_whole() else \
                ["the kernel (no usable coverage when it passed)"]
        return [f"kernel object {o}" for o, h in part.get("objects", {}).items()
                if self.kobj(o)[0] != h]

    def guest(self, path):
        h = self._guest.get(path)
        if h is None:
            parts = []
            for root in SEED_ROOTS:
                p = os.path.join(SEED, root) + path
                if os.path.isdir(p):
                    try:
                        names = sorted(os.listdir(p))
                    except OSError:
                        names = ["?"]
                    parts.append(f"{root}:d:" + "\0".join(names))
                elif os.path.isfile(p):
                    parts.append(f"{root}:f:" + file_hash(p))
            h = _sha("\n".join(parts).encode()) if parts else "-"
            self._guest[path] = h
        return h

    def host(self, rel):
        """A file's masked hash; for `rel` ending in "/" (a folder the tool
        listed) the hash of its sorted names."""
        h = self._host.get(rel)
        if h is None:
            if rel.endswith("/"):
                try:
                    h = _sha("\0".join(sorted(os.listdir(os.path.join(REPO, rel)))).encode())
                except OSError:
                    h = "-"
            else:
                h = file_hash(os.path.join(REPO, rel))
            self._host[rel] = h
        return h


def is_virtual(path):
    return any(path == v or path.startswith(v + "/") for v in VIRTUAL)


def parse_guest(text):
    """/dev/fsdeps' text -> the paths that are inputs, or None for a list
    that cannot be trusted (marked incomplete, or empty)."""
    paths = []
    for line in (text or "").splitlines():
        if line == INCOMPLETE:
            return None
        if line.startswith("/") and not is_virtual(line):
            paths.append(line)
    return paths or None


def run_key(boot_words=(), hasher=None):
    """What every tool shares: a change here reruns them all."""
    h = hashlib.sha256()
    for rel in RUN_FILES:
        h.update(f"{rel}={file_hash(os.path.join(REPO, rel))}\n".encode())
    h.update(f"kernel={(hasher or Hasher()).kernel_global()}\n".encode())
    try:
        qemu = subprocess.run(["qemu-system-x86_64", "--version"], capture_output=True,
                              text=True, timeout=20).stdout.splitlines()[0]
    except (OSError, subprocess.SubprocessError, IndexError):
        qemu = "?"
    h.update(f"qemu={qemu}\nboot={' '.join(boot_words)}\nv={VERSION}\n".encode())
    return h.hexdigest()


def build_id():
    """The build the image is made from ("60435bd0a-dirty"): the staged
    os-release's, else version.h's."""
    bid = _os_release().get("BUILD_ID")
    if bid:
        return bid
    try:
        with open(os.path.join(REPO, "kernel/include/api/version.h")) as f:
            m = re.search(r'#define\s+SAUNAOS_BUILD_ID\s+"([^"]*)"', f.read())
        return m.group(1) if m else "?"
    except OSError:
        return "?"


def tool_key(rkey, vm_args):
    return _sha(f"{rkey}\n{json.dumps(list(vm_args))}".encode())


def _entry_path(name):
    d = cache_dir()
    return os.path.join(d, f"{name}.json") if d else None


def load(name):
    """The tool's passing entries, newest first ([] for none)."""
    p = _entry_path(name)
    try:
        with open(p) as f:
            doc = json.load(f)
    except (OSError, ValueError, TypeError):
        return []
    if not isinstance(doc, dict) or doc.get("version") != VERSION:
        return []
    return [e for e in doc.get("entries", []) if isinstance(e, dict)]


def matching(entries, key, hasher):
    """The first entry whose every input is unchanged, or None."""
    for e in entries:
        if not stale_inputs(e, key, hasher, limit=1):
            return e
    return None


RUN_CHANGED = ("the kernel's link, boot code or data-only objects, the image recipe, "
               "boot line, QEMU or the tool's VM flags changed")


def stale_inputs(entry, key, hasher, limit=None):
    """Why `entry` cannot stand for a run now: a list of reasons, empty
    when every input is unchanged. Stops after `limit` reasons."""
    if entry.get("key") != key:
        return [RUN_CHANGED]
    why = hasher.kernel_stale(entry.get("kernel"))
    if limit and len(why) >= limit:
        return why[:limit]
    for rel, h in entry.get("host", {}).items():
        if hasher.host(rel) != h:
            why.append(f"host file {rel}")
            if limit and len(why) >= limit:
                return why
    for path, h in entry.get("guest", {}).items():
        if hasher.guest(path) != h:
            why.append(f"guest path {path}")
            if limit and len(why) >= limit:
                return why
    return why


def explain(entries, key, hasher):
    """Why a tool runs, in one line: its newest entry's first changed input
    and how many more changed -- what `gui_regress` prints for it (Ninja's
    `-d explain`)."""
    if not entries:
        return "never passed with its inputs recorded"
    why = stale_inputs(entries[0], key, hasher)
    if not why:
        return "an older entry's inputs, not its newest's"   # matching() takes any entry
    return why[0] + (f" (+{len(why) - 1} more)" if len(why) > 1 else "")


def changed_between(new, old):
    """The inputs that differ between two stored entries, from their stored
    hashes alone: what made the newer pass run, once it has passed."""
    if new.get("key") != old.get("key"):
        return [RUN_CHANGED]
    out = []
    a, b = new.get("kernel") or {}, old.get("kernel") or {}
    if "whole" in a or "whole" in b:
        if a != b:
            out.append("the kernel (a pass without usable coverage)")
    else:
        a, b = a.get("objects", {}), b.get("objects", {})
        for o in sorted(set(a) | set(b)):
            if a.get(o) != b.get(o):
                out.append(f"kernel object {o}" + (" (new)" if o not in b else " (gone)" if o not in a else ""))
    for kind, label in (("host", "host file"), ("guest", "guest path")):
        a, b = new.get(kind, {}), old.get(kind, {})
        for p in sorted(set(a) | set(b)):
            if a.get(p) != b.get(p):
                out.append(f"{label} {p}" + (" (new)" if p not in b else " (gone)" if p not in a else ""))
    return out


def store(name, key, guest_paths, host_files, hasher, commit, secs, summary, kernel_ran=None):
    """Adds the tool's entry for a PASS whose inputs were recorded, keeping
    the newest KEEP. False when either list is missing. `kernel_ran`: the
    kernel objects its guests ran (kcover.objects_ran()), None for the
    whole kernel."""
    p = _entry_path(name)
    if not p or guest_paths is None or host_files is None:
        return False
    os.makedirs(os.path.dirname(p), exist_ok=True)
    # Host files hashed AFTER the run, not from the run's Hasher: it hashed some before the tool ran,
    # so a file the tool rewrote and read back (pager_test's screenshots) was stored as it had been,
    # and the tool ran again every time.
    fresh = Hasher()
    entry = {
        "key": key, "commit": commit,
        "when": time.strftime("%Y-%m-%dT%H:%M:%S"), "secs": round(secs, 1),
        "summary": summary,
        "kernel": hasher.kernel_part(kernel_ran),
        "guest": {g: hasher.guest(g) for g in sorted(set(guest_paths))},
        "host": {h: fresh.host(h) for h in sorted(set(host_files))},
    }
    same = lambda e: (e.get("key"), e.get("kernel"), e.get("guest"), e.get("host")) == \
        (entry["key"], entry["kernel"], entry["guest"], entry["host"])
    entries = [entry] + [e for e in load(name) if not same(e)]
    tmp = p + f".{os.getpid()}.tmp"
    with open(tmp, "w") as f:
        json.dump({"version": VERSION, "tool": name, "entries": entries[:KEEP]}, f)
    os.replace(tmp, p)
    return True


def forget(name):
    p = _entry_path(name)
    if p:
        try:
            os.unlink(p)
        except OSError:
            pass


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--why", metavar="NAME", action="append",
                    help="what would make this tool run (its first changed inputs)")
    ap.add_argument("--last", action="store_true",
                    help="with --why: what differed between the tool's two newest passes -- why it last ran")
    ap.add_argument("--list", action="store_true", help="every cached tool and when it passed")
    ap.add_argument("--clear", action="store_true", help="forget every entry")
    args = ap.parse_args()
    d = cache_dir()
    if not d:
        print("fsdeps_cache: the test history is off (SAUNAOS_TEST_HISTORY=off)")
        return 2
    if args.clear:
        n = 0
        for f in os.listdir(d) if os.path.isdir(d) else []:
            if f.endswith(".json"):
                os.unlink(os.path.join(d, f))
                n += 1
        print(f"fsdeps_cache: forgot {n} entries")
        return 0
    if args.list:
        for f in sorted(os.listdir(d)) if os.path.isdir(d) else []:
            if f.endswith(".json"):
                for e in load(f[:-5]):
                    k = e.get("kernel") or {}
                    kern = "the whole kernel" if "whole" in k else f"{len(k.get('objects', {}))} kernel objects"
                    print(f"  {f[:-5]:<14} {e.get('when', '?')}  {str(e.get('commit', '?'))[:15]:<15} "
                          f"{len(e.get('guest', {}))} guest, {len(e.get('host', {}))} host inputs, {kern}")
        return 0
    if args.why and args.last:
        for name in args.why:
            entries = load(name)
            if len(entries) < 2:
                print(f"{name}: {len(entries)} pass kept -- nothing to compare (a FAIL forgets them)")
                continue
            new, old = entries[0], entries[1]
            diff = changed_between(new, old)
            print(f"{name}: passed {new['when']} at {new['commit']}; against {old['when']} at {old['commit']}, "
                  f"{len(diff)} input(s) differed:\n  " + "\n  ".join(diff[:20])
                  + (f"\n  ... {len(diff) - 20} more" if len(diff) > 20 else ""))
        return 0
    if args.why:
        # The tool key needs the tool's VM flags: gui_regress owns them.
        sys.path.insert(0, os.path.join(toolpath.TOOLS, "runners"))
        import gui_regress
        hasher = Hasher()
        rkey = run_key(gui_regress.CACHE_BOOT_WORDS, hasher)
        for name in args.why:
            key = tool_key(rkey, gui_regress.EXTRA_VM_ARGS.get(name, []))
            entries = load(name)
            hit = matching(entries, key, hasher)
            if hit:
                print(f"{name}: cached -- would be skipped (passed {hit['when']} at {hit['commit']})")
            elif not entries:
                print(f"{name}: would run -- never passed with its inputs recorded")
            else:
                print(f"{name}: would run -- against its newest entry ({entries[0]['when']}):\n  "
                      + "\n  ".join(stale_inputs(entries[0], key, hasher, limit=10)))
        return 0
    ap.print_help()
    return 0


if __name__ == "__main__":
    sys.exit(main())
