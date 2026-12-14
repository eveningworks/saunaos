"""Which kernel objects a guest ran, for the GUI suite's input cache.

fsdeps_cache.py keys each tool on the objects its guests ran.

    python3 tools/lib/kcover.py DIR        # the objects the .kcov files in DIR name

A QEMU TCG plugin (kcover_plugin.c, built on demand into build/kcover.so)
writes every kernel block address QEMU translates, and each boot's KASLR
delta, to DIR/<qemu pid>.kcov. vm.py and qmp_test.launch_qemu_cmd() load
it into every TCG guest they start while SAUNAOS_KCOVER holds its
`-plugin` argument (qemu_args()), so a guest a tool starts itself is
covered too. objects_ran() maps each address, less its boot's delta, to
the object whose input section covers it in build/kernel.map (the
kernel's `ld -Map`).

section_hash() is an object's identity for the cache: every ELF section
but its debug information, comments and notes, so an edit that moves
only line numbers changes nothing, while code, data and the relocations
saying what a call reaches do.

ANSWERS None, never a guess, when the coverage cannot be trusted: no
file, no boot seen, a delta QEMU could not read, or an address inside the
running image that no input section covers. The cache then keys the tool
on the whole kernel. An address outside the image (a module's code,
firmware during a reboot) is not the kernel's and is ignored.
"""

import bisect
import hashlib
import os
import re
import struct
import subprocess
import sys
import threading

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
ENV = "SAUNAOS_KCOVER"
SOURCE = os.path.join(REPO, "tools/lib/kcover_plugin.c")
PLUGIN = os.path.join(REPO, "build/kcover.so")
KERNEL = os.path.join(REPO, "build/kernel.bin")
MAP = os.path.join(REPO, "build/kernel.map")
# Where the kernel may run: from its link base to the top of the low 4 GiB
# boot.asm identity-maps, which bounds every KASLR base (reloc.c).
HI = 1 << 32
# Not hashed: debug information, the compiler's identity, notes.
SKIP_SECTIONS = re.compile(r"^(\.debug|\.rela?\.debug|\.comment$|\.note)")
SHF_EXECINSTR = 0x4
SHT_NOBITS = 8


# ---- ELF64 --------------------------------------------------------------

def _sections(data):
    """[(name, type, flags, offset, size, addr, link, addralign, entsize)] of an ELF64 file's bytes."""
    if data[:4] != b"\x7fELF" or data[4] != 2:
        raise ValueError("not an ELF64 file")
    shoff, = struct.unpack_from("<Q", data, 0x28)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 0x3A)
    raw = []
    for i in range(shnum):
        raw.append(struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * shentsize))
    stroff = raw[shstrndx][4]

    def name(off):
        end = data.index(b"\0", stroff + off)
        return data[stroff + off:end].decode("latin-1")

    return [(name(n), t, fl, off, size, addr, link, al, es)
            for (n, t, fl, addr, off, size, link, _info, al, es) in raw]


def section_hash(path, mask=None):
    """The hash of an object's sections but SKIP_SECTIONS: each kept
    section's name, type, flags, size and alignment, and its bytes, with
    `mask` (bytes -> bytes; fsdeps_cache masks the build stamps) applied
    to the whole. (hash, has_code); ("-", False) for no readable object."""
    try:
        with open(path, "rb") as f:
            data = f.read()
        secs = _sections(data)
    except (OSError, ValueError, struct.error, IndexError):
        return "-", False
    out, code = [], False
    for name, t, fl, off, size, _addr, _link, al, es in secs[1:]:
        if SKIP_SECTIONS.match(name):
            continue
        out.append(f"\0{name}:{t}:{fl:x}:{size}:{al}:{es}\0".encode())
        if t != SHT_NOBITS:
            out.append(data[off:off + size])
        if fl & SHF_EXECINSTR and size and t != SHT_NOBITS:
            code = True
    blob = b"".join(out)
    if mask:
        blob = mask(blob)
    return hashlib.sha256(blob).hexdigest(), code


def _symbols(data, secs):
    """{name: value} of an ELF64 file's .symtab."""
    out = {}
    for name, t, _fl, off, size, _addr, link, _al, es in secs:
        if t != 2 or not es:          # SHT_SYMTAB
            continue
        stroff = secs[link][3]
        for i in range(size // es):
            st_name, _info, _other, _shndx, value, _sz = struct.unpack_from("<IBBHQQ", data, off + i * es)
            if st_name:
                end = data.index(b"\0", stroff + st_name)
                out[data[stroff + st_name:end].decode("latin-1")] = value
    return out


def boot_points(kernel=KERNEL):
    """(entry, ret): the kernel's entry point, where a boot begins, and the
    address after boot.asm's `call kernel_relocate_boot`, where RAX holds
    the boot's KASLR delta. None when either cannot be found."""
    try:
        with open(kernel, "rb") as f:
            data = f.read()
        secs = _sections(data)
        entry, = struct.unpack_from("<Q", data, 0x18)
        syms = _symbols(data, secs)
        lms, target = syms["long_mode_start"], syms["kernel_relocate_boot"]
    except (OSError, ValueError, KeyError, struct.error, IndexError):
        return None
    for _n, t, _fl, off, size, addr, _l, _a, _e in secs:
        if t != SHT_NOBITS and addr and addr <= lms < addr + size:
            at = off + lms - addr
            for i in range(min(256, addr + size - lms - 5)):   # the call's E8 rel32
                if data[at + i] == 0xE8:
                    rel, = struct.unpack_from("<i", data, at + i + 1)
                    if lms + i + 5 + rel == target:
                        return entry, lms + i + 5
    return None


# ---- the link map -------------------------------------------------------

class KernelMap:
    """build/kernel.map's input sections: which object each address is in."""

    def __init__(self, ranges, objects):
        self.ranges = sorted(ranges)            # (start, end, object)
        self.starts = [r[0] for r in self.ranges]
        self.objects = sorted(objects)          # every object linked, as `LOAD` names it
        self.lo = self.ranges[0][0] if self.ranges else 0
        self.hi = max((r[1] for r in self.ranges), default=0)

    def lookup(self, addr):
        i = bisect.bisect_right(self.starts, addr) - 1
        if i >= 0 and addr < self.ranges[i][1]:
            return self.ranges[i][2]
        return None


_IN = re.compile(r"^ (\S+)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*\.o)\s*$")
_IN_NAME = re.compile(r"^ (\S+)\s*$")
_IN_REST = re.compile(r"^\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*\.o)\s*$")


def parse_map(text):
    """A GNU ld map's text -> KernelMap. Input sections only, from the
    memory map on (the discarded ones are listed before it); a name too
    long for its column wraps its address onto the next line."""
    ranges, objects = [], set()
    lines = text.splitlines()
    try:
        first = next(i for i, l in enumerate(lines) if l.startswith("Linker script and memory map"))
    except StopIteration:
        return None
    pending = None
    for line in lines[first:]:
        if line.startswith("LOAD "):
            obj = line[5:].strip()
            if obj.endswith(".o"):
                objects.add(obj)
            continue
        m = _IN.match(line)
        if m:
            name, addr, size, obj = m.group(1), int(m.group(2), 16), int(m.group(3), 16), m.group(4)
        elif pending and _IN_REST.match(line):
            m = _IN_REST.match(line)
            name, addr, size, obj = pending, int(m.group(1), 16), int(m.group(2), 16), m.group(3)
        else:
            m = _IN_NAME.match(line)
            pending = m.group(1) if m and not m.group(1).startswith("*") else None
            continue
        pending = None
        if size and addr and not name.startswith("*") and not SKIP_SECTIONS.match(name):
            ranges.append((addr, addr + size, obj.strip()))
    return KernelMap(ranges, objects)


def load_map(path=MAP):
    try:
        with open(path) as f:
            return parse_map(f.read())
    except OSError:
        return None


# ---- what a guest ran ---------------------------------------------------

def objects_ran(texts, kmap):
    """The .kcov files' texts -> (set of objects, None), or (None, why)."""
    if kmap is None or not kmap.ranges:
        return None, "no kernel map (build/kernel.map)"
    if not texts:
        return None, "no coverage file"
    ran, boots = set(), 0
    for text in texts:
        lines = text.split("\n")
        if lines and lines[-1]:
            lines = lines[:-1]              # a guest killed mid-line: the last is partial
        if not lines or lines[0] != "V1":
            return None, "a coverage file of an unknown version"
        delta, booted = 0, False
        for line in lines[1:]:
            if not line:
                continue
            if line == "B":
                delta, booted = 0, True
                boots += 1
                continue
            if line.startswith("D "):
                try:
                    delta = int(line[2:], 16)
                except ValueError:
                    return None, "QEMU could not read a boot's KASLR delta"
                continue
            try:
                pc = int(line, 16)
            except ValueError:
                return None, f"an unreadable line {line[:30]!r}"
            if not booted:
                continue
            link = pc - delta
            obj = kmap.lookup(link)
            if obj:
                ran.add(obj)
            elif kmap.lo <= link < kmap.hi:
                return None, f"address {pc:#x} (link {link:#x}) is in no input section"
            elif kmap.lo <= pc < kmap.hi:
                # The copy left at the link address once the image moved: reserved, never
                # handed out (reloc.c), so code running there is not a module's -- unexplained.
                return None, f"address {pc:#x} runs the image's old copy"
    if not boots:
        return None, "no boot seen"
    return ran, None


def read_dir(d):
    """The texts of DIR's .kcov files ([] for none)."""
    out = []
    try:
        names = sorted(n for n in os.listdir(d) if n.endswith(".kcov"))
    except OSError:
        return out
    for n in names:
        try:
            with open(os.path.join(d, n), errors="replace") as f:
                out.append(f.read())
        except OSError:
            pass
    return out


# ---- the plugin ---------------------------------------------------------

def build():
    """build/kcover.so, built when missing or older than its source:
    (path, None), or (None, why)."""
    try:
        if os.path.getmtime(PLUGIN) >= os.path.getmtime(SOURCE):
            return PLUGIN, None
    except OSError:
        pass
    try:
        cflags = subprocess.run(["pkg-config", "--cflags", "glib-2.0"], capture_output=True,
                                text=True, timeout=30).stdout.split()
    except (OSError, subprocess.SubprocessError):
        return None, "pkg-config glib-2.0 failed"
    tmp = f"{PLUGIN}.{os.getpid()}.{threading.get_ident()}.tmp"
    try:
        r = subprocess.run(["gcc", "-shared", "-fPIC", "-O2", "-Wall", "-Werror"] + cflags
                           + ["-o", tmp, SOURCE], capture_output=True, text=True, timeout=120)
    except (OSError, subprocess.SubprocessError) as e:
        return None, f"gcc failed: {e}"
    if r.returncode != 0:
        try:
            os.unlink(tmp)
        except OSError:
            pass
        return None, "gcc failed: " + (r.stderr.strip().splitlines() or ["?"])[0]
    os.replace(tmp, PLUGIN)
    return PLUGIN, None


def plugin_spec(out_dir, kmap=None, kernel=KERNEL):
    """The `-plugin` argument writing into `out_dir`: (spec, None) or (None, why)."""
    kmap = kmap or load_map()
    if kmap is None or not kmap.ranges:
        return None, "no kernel map (build/kernel.map; `make` writes it)"
    points = boot_points(kernel)
    if not points:
        return None, "no entry point or kernel_relocate_boot call in build/kernel.bin"
    so, why = build()
    if not so:
        return None, why
    return (f"{so},out={os.path.abspath(out_dir)},lo={kmap.lo:#x},hi={HI:#x},"
            f"start={points[0]:#x},ret={points[1]:#x}"), None


def qemu_args(kvm=False):
    """What vm.py and launch_qemu_cmd() add to a guest's command line:
    the plugin when SAUNAOS_KCOVER names it, and never under KVM, which
    translates nothing."""
    spec = os.environ.get(ENV)
    return ["-plugin", spec] if spec and not kvm else []


def main():
    if len(sys.argv) != 2:
        print(next(l.strip() for l in __doc__.splitlines() if "kcover.py DIR" in l))
        return 2
    ran, why = objects_ran(read_dir(sys.argv[1]), load_map())
    if ran is None:
        print(f"kcover: unusable -- {why}")
        return 1
    print("\n".join(sorted(ran)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
