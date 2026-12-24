#!/usr/bin/env python3
"""tools/build/tfs3_writer.py -- host-side TFS3 v1 read/write tool.

The host-side TFS3 tool: gets files onto (or off of)
a TFS3 disk image without booting SaunaOS, and is the reference
implementation the kernel backend (kernel/fs/tfs3.c) is tested
against. Format spec: docs/design/tfs3-design.md (block groups, 128-byte
checksummed inodes, dirent blocks, epoch timestamps, superblock
backups, everything volume-relative).

Commands:
  format <img> [--size N] [--bytes-per-inode N] [--force] [--dry-run]
  info   <img>                     superblock + group summary
  ls     <img> [path]              directory listing (default /)
  read   <img> <src> [dst]         copy a file out (stdout if no dst)
  write  <img> <src> <dst>         copy a host file in
  mkdir  <img> <path>
  delete <img> <path>              refuses non-empty dirs, like the OS
  sync   <img> <seed-dir>          mirror a seed tree (once/ + sync/)
  trim   <img>                     punch holes through free blocks

Write scope is the WHOLE block map -- direct, single, double and triple
indirect, the levels kernel/fs/tfs3.c grows automatically. It stopped at
single-indirect (~4.05 MB) until /install/kernel.bin met that ceiling;
see
docs/decisions.md for why; the seeding path never needs more.

Bit order in bitmaps: bit i of a group's bitmap is byte[i >> 3],
mask (1 << (i & 7)) -- LSB first, and the kernel matches this.

TIMESTAMPS: UTC, plain. The kernel stores UTC epochs since the timezone
left ring 0 (see fs.h's fs_stat_info comment), so a host-written file
and a kernel-written one are the same kind of number. This used to
write calendar.timegm(time.localtime()) to match the kernel's
local-derived epochs, which made every seeded file carry the BUILD
machine's offset -- visible as three hours between a seeded file and one
the kernel created at boot.
"""

import argparse
import calendar
import hashlib
import os
import struct
import sys
import time

SECTOR = 512
BLOCK = 4096
SPB = BLOCK // SECTOR  # sectors per block

MAGIC = b"TFS3"
VERSION = 2          # what `format` writes
VERSION_MIN = 1      # oldest version this tool reads/edits

SB_BLOCK = 8
JOURNAL_HEADER_BLOCK = 9
GDT_BLOCKS = 16                       # fixed -- see the spec's rationale
GDT_CAPACITY = GDT_BLOCKS * BLOCK // 16
BLOCKS_PER_GROUP = 32768               # one 4 KiB bitmap's worth
# The last group may be shorter than that; this is the floor. Must match
# the kernel's T3_MIN_GROUP_BLOCKS -- the two format the same volumes.
MIN_GROUP_BLOCKS = 512

# Two complete geometries, one per format version -- the journal is a
# fixed region between the superblock and the group descriptors, so
# making it bigger moves everything after it. v1 had four slots, which
# cannot hold the five-block transaction a cross-directory directory
# move needs; v2 has 32. Keep in lockstep with kernel/fs/tfs3_internal.h's
# T3_V1_*/T3_V2_* sets -- and note each version's numbers are
# CONSTANTS, which is what lets a reader with an unreadable primary
# superblock still find the backups by trying both.
GEOMETRY = {
    1: dict(jdata=10, jslots=4,  gdt=14, group0=30),
    2: dict(jdata=10, jslots=32, gdt=42, group0=58),
}

# The active geometry, set by set_geometry() before any structure whose
# position depends on it is touched. Mirrors the kernel's globals.
JOURNAL_DATA_BLOCK = GEOMETRY[1]["jdata"]
JOURNAL_SLOTS = GEOMETRY[1]["jslots"]
GDT_BLOCK = GEOMETRY[1]["gdt"]
GROUP0_START = GEOMETRY[1]["group0"]
FS_VERSION = 1


def set_geometry(version):
    global JOURNAL_DATA_BLOCK, JOURNAL_SLOTS, GDT_BLOCK, GROUP0_START, FS_VERSION
    g = GEOMETRY[version]
    JOURNAL_DATA_BLOCK, JOURNAL_SLOTS = g["jdata"], g["jslots"]
    GDT_BLOCK, GROUP0_START = g["gdt"], g["group0"]
    FS_VERSION = version


def journal_cksum_off(version):
    # Four v1 slot entries end exactly where v1 put the header
    # checksum, so v2 moves the slot table to 16 and the checksum to
    # the end of the sector. See tfs3_journal.c's t3_jh_cksum_off().
    return SECTOR - 4 if version >= 2 else 44


def journal_slots_off(version):
    return 16 if version >= 2 else 12
INODE_SIZE = 128
BACKUP_BLOCKS = GDT_BLOCKS + 1         # 16-block GDT snapshot + 1 superblock copy

DEFAULT_BYTES_PER_INODE = 16384

INO_NULL = 0
INO_ROOT = 1

TYPE_FILE = 0
TYPE_DIR = 1
TYPE_SYMLINK = 2

PTRS_PER_BLOCK = BLOCK // 4        # 1024

# THE WHOLE BLOCK MAP: 12 direct, then single, double and triple
# indirect -- the levels kernel/fs/tfs3.c has always grown automatically
# as a file gets bigger.
#
# This tool stopped at SINGLE for a long time, described in its own
# docstring as "a deliberate cap". That was true right up until something
# it staged got big: /install/kernel.bin is ~4.7 MB against a
# single-indirect ceiling of ~4.05 MB, so a live image could not carry
# the payload it installs from. Adding one level would have moved the
# cliff to 4 GiB rather than removed it -- the same mistake with a longer
# fuse -- so all three are here.
#
# THE TRIPLE LEVEL IS UNEXERCISED: it starts past 4 GiB and nothing this
# tool stages is close. It shares one recursive walker with the other
# two, so what is untested is the arithmetic that selects it, not the
# table code underneath.
INDIRECT_SPANS = [PTRS_PER_BLOCK ** d for d in (1, 2, 3)]
MAX_WRITE_BLOCKS = 12 + sum(INDIRECT_SPANS)


def fnv1a(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


def local_epoch() -> int:
    # UTC -- see the module docstring's TIMESTAMPS note. The name is
    # kept because every caller spells it, and what it means is stated
    # in one place rather than in each of them.
    return calendar.timegm(time.gmtime())


def align4(n: int) -> int:
    return (n + 3) & ~3


# ---- on-disk structures -------------------------------------------------

def pack_superblock(total_blocks, bpg, ipg, gc, flags=0, version=None):
    version = VERSION if version is None else version
    body = struct.pack("<4sBBHIIIII", MAGIC, version, flags, 0,
                       total_blocks, bpg, ipg, gc, GEOMETRY[version]["group0"])
    if version >= 2:
        # The version's own layout, written down: validated on read,
        # never believed on its own (the constants are the authority).
        body += struct.pack("<III4x", GEOMETRY[version]["jdata"],
                            GEOMETRY[version]["jslots"], GEOMETRY[version]["gdt"])
    else:
        body += b"\x00" * 16
    assert len(body) == 44
    return body + struct.pack("<I", fnv1a(body))


def parse_superblock(sec: bytes):
    """Validate a superblock sector and, on success, switch the module's
    geometry to its version."""
    body = sec[:44]
    (magic, ver, flags, _res, total_blocks, bpg, ipg, gc,
     group0) = struct.unpack("<4sBBHIIIII", body[:28])
    cksum = struct.unpack("<I", sec[44:48])[0]
    if magic != MAGIC or not (VERSION_MIN <= ver <= VERSION):
        if magic == MAGIC and ver == 3 and fnv1a(body) == cksum:
            # The kernel's lazy, volume-sized format (kernel/fs/tfs3_internal.h).
            # Refused BY NAME: read as "not TFS3" it would be reformatted.
            raise SystemExit("tfs3_writer: a v3 volume (formatted by a SaunaOS kernel) -- "
                             "this tool reads and writes v1/v2; `make clean-disk` reseeds a v2 image")
        return None
    if fnv1a(body) != cksum:
        return None
    if group0 != GEOMETRY[ver]["group0"] or bpg != BLOCKS_PER_GROUP:
        return None
    if ver >= 2:
        jdata, jslots, gdt = struct.unpack("<III", body[28:40])
        if (jdata, jslots, gdt) != (GEOMETRY[ver]["jdata"], GEOMETRY[ver]["jslots"],
                                    GEOMETRY[ver]["gdt"]):
            return None
    set_geometry(ver)
    return dict(flags=flags, total_blocks=total_blocks, bpg=bpg,
                ipg=ipg, gc=gc, version=ver)


def pack_journal_header_empty(version=None):
    version = VERSION if version is None else version
    ck = journal_cksum_off(version)
    body = struct.pack("<4sBBHI", b"JRN3", 0, 0, 0, 0) + b"\x00" * (ck - 12)
    assert len(body) == ck
    return body + struct.pack("<I", fnv1a(body))


def pack_gdt_entry(free_blocks, free_inodes):
    body = struct.pack("<III", free_blocks, free_inodes, 0)
    return body + struct.pack("<I", fnv1a(body))


def pack_inode(typ, links, size, created, modified, ptrs, mode=None, modified_ns=0, uid=0, gid=0):
    """ptrs: list of 15 u32s (12 direct + single + double + triple).

    `mode` is the permission bits, at offset 92 -- inside the range the
    checksum has always covered and which every earlier version wrote as
    zero. That is what makes it an extension rather than a format
    revision: an older kernel still validates the checksum because it
    already folds 92..127 in, and reads mode 0, which it answers with
    its own default. See kernel/fs/tfs3_internal.h's `struct t3_inode`.

    None means "the default for the type", which is what the kernel
    would have supplied anyway -- written out explicitly so a stored
    mode always means what it says.
    """
    assert len(ptrs) == 15
    if mode is None:
        mode = 0o644 if typ == TYPE_FILE else 0o755
    head = struct.pack("<BBHQQQ", typ, 0, links, size, created, modified)
    assert len(head) == 28
    body = head + struct.pack("<15I", *ptrs)          # bytes 0..87
    # bytes 92..127: mode, two zero bytes, `modified`'s nanoseconds at 96
    # (the same extension, for the same reason), and zeros.
    # The owner and group at 100 and 104 (users stage C) -- zero, root,
    # is what an older writer left, so an older image stays root's.
    tail = struct.pack("<HHIII", mode, 0, modified_ns, uid, gid) + b"\x00" * 20
    cksum = fnv1a(body + tail)
    return body + struct.pack("<I", cksum) + tail


# **WHAT MAKES A SEEDED FILE EXECUTABLE.** There is no chmod yet, so a
# program's exec bit can only come from here -- and without it `test -x
# /bin/ls` answers no, which is worse than having no mode at all: a
# wrong answer rather than an absent one. The two directories that hold
# programs are named explicitly rather than guessed from content,
# because "does this look like an ELF" is a question the seeder should
# not be asking. /usr/bin and /usr/libexec are the native compiler's
# (`make native-toolchain`): dash looks a command up by its exec bit.
EXEC_DIRS = ("/bin", "/tests", "/usr/bin", "/usr/libexec")


def mode_for(path, is_dir):
    if is_dir:
        return 0o755
    d = path.rsplit("/", 1)[0] or "/"
    for e in EXEC_DIRS:
        if d == e or d.startswith(e + "/"):
            return 0o755
    return 0o644


def parse_inode(raw: bytes):
    assert len(raw) == INODE_SIZE
    typ, _res, links = struct.unpack("<BBH", raw[0:4])
    size, created, modified = struct.unpack("<QQQ", raw[4:28])
    ptrs = list(struct.unpack("<15I", raw[28:88]))
    cksum = struct.unpack("<I", raw[88:92])[0]
    mode = struct.unpack("<H", raw[92:94])[0]
    modified_ns = struct.unpack("<I", raw[96:100])[0]
    uid, gid = struct.unpack("<II", raw[100:108])
    if fnv1a(raw[0:88] + raw[92:128]) != cksum:
        return None
    return dict(type=typ, links=links, size=size, created=created,
                modified=modified, ptrs=ptrs, mode=mode,
                modified_ns=modified_ns if modified_ns < 1_000_000_000 else 0,
                uid=uid, gid=gid)


# ---- owners (users stage C) ---------------------------------------------
#
# /etc/owners.conf, read the way /bin/owners reads it
# (userland/services/owners/owners.c): the most specific rule for a path
# wins, `self` the path, `below` what is under it, `tree` both. A NEW
# inode takes its owner from it; a rewritten one keeps its own. Set by
# `sync` from the seed tree's own etc/, so the image and the boot-time
# pass agree.
_OWNER_RULES = []


def _ids(path, field_name):
    out = {}
    try:
        with open(path, encoding="utf-8") as f:
            for line in f:
                parts = line.rstrip("\n").split(":")
                if len(parts) >= 3 and parts[2].isdigit():
                    out[parts[0]] = int(parts[2])
    except OSError:
        pass
    return out


def load_owner_policy(etc_dir):
    """Read etc_dir/owners.conf with etc_dir/passwd and group; quiet when absent."""
    global _OWNER_RULES
    conf = os.path.join(etc_dir, "owners.conf")
    if not os.path.exists(conf):
        _OWNER_RULES = []
        return
    # The account databases are seeded ONCE (users D3a: the machine adds
    # accounts), so they sit in the seed tree's once/etc beside this sync/etc.
    once = os.path.join(os.path.dirname(os.path.dirname(etc_dir)), "once", "etc")
    users = {**_ids(os.path.join(once, "passwd"), "uid"), **_ids(os.path.join(etc_dir, "passwd"), "uid")}
    groups = {**_ids(os.path.join(once, "group"), "gid"), **_ids(os.path.join(etc_dir, "group"), "gid")}
    # ...and the system's accounts /bin/owners adds at boot (sysusers.conf),
    # each with a group of its own name and id, where passwd does not say.
    try:
        with open(os.path.join(etc_dir, "sysusers.conf"), encoding="utf-8") as f:
            for line in f:
                w = line.split("#", 1)[0].split()
                if len(w) >= 2 and w[1].isdigit():
                    users.setdefault(w[0], int(w[1]))
                    groups.setdefault(w[0], int(w[1]))
    except OSError:
        pass

    def num(word, table, lineno):
        if word in table:
            return table[word]
        if word.isdigit():
            return int(word)
        raise SystemExit(f"{conf}:{lineno}: no account or group '{word}'")

    rules = []
    with open(conf, encoding="utf-8") as f:
        for lineno, line in enumerate(f, 1):
            w = line.split("#", 1)[0].split()
            if not w:
                continue
            if len(w) not in (5, 6) or not w[0].startswith("/") or w[4] not in ("self", "below", "tree") \
                    or (len(w) == 6 and w[5] != "once"):
                raise SystemExit(f"{conf}:{lineno}: not PATH OWNER GROUP MODE SCOPE [once]")
            path = w[0].rstrip("/") or "/"
            # `-` keeps; `+BITS` adds BITS to folders only (owners.c's rule).
            mode = None if w[3] == "-" else ("+", int(w[3][1:], 8)) if w[3].startswith("+") else int(w[3], 8)
            rules.append((path, num(w[1], users, lineno), num(w[2], groups, lineno), mode,
                          w[4] in ("self", "tree"), w[4] in ("below", "tree")))
    _OWNER_RULES = rules


def owner_for(path, is_dir=False):
    """(uid, gid, mode or None) for a new inode at `path`; root's when no rule says."""
    best, best_key = None, None
    for rule in _OWNER_RULES:
        rpath, _uid, _gid, _mode, self_, below = rule
        exact = self_ and path == rpath
        under = below and path != rpath and (rpath == "/" or path.startswith(rpath + "/"))
        if not exact and not under:
            continue
        key = (len(rpath), exact)
        if best_key is None or key > best_key:
            best, best_key = rule, key
    if best is None:
        return 0, 0, None
    mode = best[3]
    if isinstance(mode, tuple):
        mode = (0o755 | mode[1]) if is_dir else None
    return best[1], best[2], mode


# ---- the image ----------------------------------------------------------

class Tfs3Image:
    # THE VOLUME SEAM, and it is the host-side twin of the kernel's.
    # kernel/fs/tfs3.c addresses everything relative to
    # {base_lba, sector_count} and reaches the disk only through
    # vol_read()/vol_write(); this class does the same through
    # read_bytes()/write_bytes(). That is what lets one image hold a
    # partition table AND a filesystem inside a partition, with neither
    # half knowing about the other.
    #
    # base_lba=0 with no explicit size is the flat whole-image volume
    # every existing caller gets, unchanged.
    def __init__(self, path, writable=False, base_lba=0, sectors=0):
        self.path = path
        self.f = open(path, "r+b" if writable else "rb")
        self.f.seek(0, os.SEEK_END)
        image_size = self.f.tell()
        self.base = base_lba * SECTOR
        if self.base >= image_size:
            raise SystemExit(f"{path}: volume starts at LBA {base_lba}, past the "
                             f"end of a {image_size // SECTOR}-sector image")
        # file_size is the VOLUME's size from here down -- every
        # geometry calculation in this file already derives from it, so
        # nothing else needs to learn about partitions.
        self.file_size = sectors * SECTOR if sectors else image_size - self.base
        sb = parse_superblock(self.read_bytes(SB_BLOCK * BLOCK, SECTOR))
        if sb is None:
            sb = self._try_backups()
        if sb is None:
            raise SystemExit(f"{path}: not a TFS3 image (superblock and "
                             f"backups all invalid) -- refusing to touch it")
        self.sb = sb
        if writable and self._replay_journal():
            self.sb = parse_superblock(self.read_bytes(SB_BLOCK * BLOCK, SECTOR)) or sb
        self.itb = self.sb["ipg"] * INODE_SIZE // BLOCK  # inode-table blocks per group

    def _replay_journal(self):
        """Finish the transaction a killed guest left committed, and clear it --
        t3_replay_journal()'s job (kernel/fs/tfs3_journal.c), with its checks.
        Written over instead, it is replayed at the NEXT boot, putting old
        inode tables and pointer blocks back over what was written here.
        1 when one was replayed."""
        ver = self.sb["version"]
        ck, slots = journal_cksum_off(ver), journal_slots_off(ver)
        hdr = self.read_bytes(JOURNAL_HEADER_BLOCK * BLOCK, SECTOR)
        if hdr[:4] != b"JRN3" or fnv1a(hdr[:ck]) != struct.unpack_from("<I", hdr, ck)[0] or not hdr[4]:
            return 0
        images = []
        for i in range(hdr[5] if hdr[5] <= JOURNAL_SLOTS else 0):
            target, want = struct.unpack_from("<II", hdr, slots + i * 8)
            img = self.read_block(JOURNAL_DATA_BLOCK + i)
            whole = fnv1a(img) == want and (GDT_BLOCK <= target < self.sb["total_blocks"] or
                                            (target == SB_BLOCK and parse_superblock(img[:SECTOR]) is not None))
            if not whole:          # torn: no transaction, as the kernel discards it
                images = []
                break
            images.append((target, img))
        for target, img in images:
            self.write_block(target, img)
        self.f.flush()
        empty = bytearray(pack_journal_header_empty(ver))
        empty[8:12] = hdr[8:12]    # its sequence number goes on from there
        struct.pack_into("<I", empty, ck, fnv1a(bytes(empty[:ck])))
        self.write_bytes(JOURNAL_HEADER_BLOCK * BLOCK, bytes(empty))
        if images:
            print(f"note: {self.path}: finished a transaction of {len(images)} block(s) a killed guest left", file=sys.stderr)
        return bool(images)

    def _try_backups(self):
        # Which version wrote the disk is exactly what the unreadable
        # primary would have said, so try every version's backup
        # positions -- there are only two, both constants.
        total_blocks = self.file_size // BLOCK
        for ver in range(VERSION, VERSION_MIN - 1, -1):
            group0 = GEOMETRY[ver]["group0"]
            if total_blocks <= group0:
                continue
            gc = (total_blocks - group0 + BLOCKS_PER_GROUP - 1) // BLOCKS_PER_GROUP
            for g in backup_groups(gc):
                gbase = group0 + g * BLOCKS_PER_GROUP
                span = min(total_blocks - gbase, BLOCKS_PER_GROUP)
                blk = gbase + span - 1
                sb = parse_superblock(self.read_bytes(blk * BLOCK, SECTOR))
                if sb is not None and sb["version"] == ver:
                    print(f"note: primary superblock invalid -- using the "
                          f"backup in group {g}", file=sys.stderr)
                    return sb
        return None

    def close(self):
        self.f.close()

    # The ONLY two places the volume base is applied. Every other
    # method goes through these, exactly as tfs3.c's do -- adding an
    # offset anywhere else would be a second place for it to be wrong.
    def read_bytes(self, off, n):
        self.f.seek(self.base + off)
        data = self.f.read(n)
        return data + b"\x00" * (n - len(data))

    def write_bytes(self, off, data):
        self.f.seek(self.base + off)
        self.f.write(data)

    def read_block(self, blk):
        return self.read_bytes(blk * BLOCK, BLOCK)

    def write_block(self, blk, data):
        assert len(data) == BLOCK
        self.write_bytes(blk * BLOCK, data)

    # -- groups --

    def group_base(self, g):
        return GROUP0_START + g * BLOCKS_PER_GROUP

    def inode_table_block(self, g):
        return self.group_base(g) + 2  # block bitmap, inode bitmap, then table

    def data_start(self, g):
        return self.inode_table_block(g) + self.itb

    def group_span(self, g):
        """Blocks group g actually has -- short for a partial last group."""
        base = GROUP0_START + g * BLOCKS_PER_GROUP
        rest = self.sb["total_blocks"] - base
        return min(rest, BLOCKS_PER_GROUP) if rest > 0 else 0

    def group_backup_block(self, g):
        """Where g's superblock/GDT backup lives: its LAST real block."""
        span = self.group_span(g)
        return GROUP0_START + g * BLOCKS_PER_GROUP + span - 1 if span else 0

    def is_backup_group(self, g):
        return g in backup_groups(self.sb["gc"])

    # -- inodes --

    def inode_pos(self, ino):
        g = ino // self.sb["ipg"]
        idx = ino % self.sb["ipg"]
        return self.inode_table_block(g) * BLOCK + idx * INODE_SIZE

    def read_inode(self, ino):
        raw = self.read_bytes(self.inode_pos(ino), INODE_SIZE)
        node = parse_inode(raw)
        if node is None:
            raise SystemExit(f"inode {ino}: checksum mismatch -- refusing to guess")
        return node

    def write_inode(self, ino, packed):
        self.write_bytes(self.inode_pos(ino), packed)

    # -- bitmaps --

    def _bit(self, bitmap_block, i, val=None):
        off = bitmap_block * BLOCK + (i >> 3)
        byte = self.read_bytes(off, 1)[0]
        mask = 1 << (i & 7)
        if val is None:
            return 1 if (byte & mask) else 0
        byte = (byte | mask) if val else (byte & ~mask)
        self.write_bytes(off, bytes([byte]))
        return val

    def block_bit(self, blk, val=None):
        g = (blk - GROUP0_START) // BLOCKS_PER_GROUP
        i = (blk - GROUP0_START) % BLOCKS_PER_GROUP
        return self._bit(self.group_base(g), i, val)

    def inode_bit(self, ino, val=None):
        g = ino // self.sb["ipg"]
        i = ino % self.sb["ipg"]
        return self._bit(self.group_base(g) + 1, i, val)

    # -- group descriptors (free-count caches) --

    def read_gdt_entry(self, g):
        raw = self.read_bytes(GDT_BLOCK * BLOCK + g * 16, 16)
        fb, fi, _res, cksum = struct.unpack("<IIII", raw)
        return fb, fi

    def bump_gdt(self, g, dblocks=0, dinodes=0):
        fb, fi = self.read_gdt_entry(g)
        self.write_bytes(GDT_BLOCK * BLOCK + g * 16,
                         pack_gdt_entry(fb + dblocks, fi + dinodes))

    # -- allocation (first-fit with a preferred group) --

    def alloc_block(self, prefer_group=0):
        gc = self.sb["gc"]
        order = list(range(prefer_group, gc)) + list(range(0, prefer_group))
        for g in order:
            start = self.data_start(g) - self.group_base(g)
            # The group's REAL extent: the last group may be partial.
            span = self.group_span(g)
            end = span - (BACKUP_BLOCKS if self.is_backup_group(g) else 0)
            bitmap = self.read_block(self.group_base(g))
            for i in range(start, end):
                if not (bitmap[i >> 3] >> (i & 7)) & 1:
                    blk = self.group_base(g) + i
                    self.block_bit(blk, 1)
                    self.bump_gdt(g, dblocks=-1)
                    return blk
        raise SystemExit("image is out of free blocks")

    def alloc_blocks(self, n, prefer_group=0):
        """n blocks, the ones n alloc_block() calls would pick (first fit,
        the preferred group first) -- but each group's bitmap read and
        written ONCE and its free count bumped once: alloc_block() per
        block rescans the bitmap from its start, which made a 600 MB file
        quadratic."""
        out = []
        gc = self.sb["gc"]
        order = list(range(prefer_group, gc)) + list(range(0, prefer_group))
        for g in order:
            if len(out) == n:
                break
            base = self.group_base(g)
            start = self.data_start(g) - base
            span = self.group_span(g)
            end = span - (BACKUP_BLOCKS if self.is_backup_group(g) else 0)
            bitmap = bytearray(self.read_block(base))
            took = 0
            i = start
            while i < end and len(out) < n:
                if not i & 7 and i + 8 <= end and bitmap[i >> 3] == 0xFF:
                    i += 8                                # a full byte: nothing free in it
                    continue
                if not (bitmap[i >> 3] >> (i & 7)) & 1:
                    bitmap[i >> 3] |= 1 << (i & 7)
                    out.append(base + i)
                    took += 1
                i += 1
            if took:
                self.write_block(base, bytes(bitmap))
                self.bump_gdt(g, dblocks=-took)
        if len(out) < n:
            raise SystemExit("image is out of free blocks")
        return out

    def alloc_inode(self, prefer_group=0):
        gc = self.sb["gc"]
        ipg = self.sb["ipg"]
        order = list(range(prefer_group, gc)) + list(range(0, prefer_group))
        for g in order:
            bitmap = self.read_block(self.group_base(g) + 1)
            for i in range(ipg):
                if not (bitmap[i >> 3] >> (i & 7)) & 1:
                    ino = g * ipg + i
                    self.inode_bit(ino, 1)
                    self.bump_gdt(g, dinodes=-1)
                    return ino
        raise SystemExit("image is out of free inodes")

    def free_block(self, blk):
        g = (blk - GROUP0_START) // BLOCKS_PER_GROUP
        self.block_bit(blk, 0)
        self.bump_gdt(g, dblocks=1)

    def free_inode(self, ino):
        self.inode_bit(ino, 0)
        self.bump_gdt(ino // self.sb["ipg"], dinodes=1)

    # -- file block maps (the whole map: direct + all three indirects) --

    def file_blocks(self, node, holes=False):
        """Every data block number of a file/dir, in order. With `holes`, a
        hole -- a zero pointer at any level -- is a 0 in the list (it reads
        as zeros); without, a sparse file is refused, since the write paths
        that call this cannot handle one."""
        nblocks = (node["size"] + BLOCK - 1) // BLOCK
        out = []
        for i in range(min(nblocks, 12)):
            out.append(node["ptrs"][i])
        # ptrs[12] is single-indirect, [13] double, [14] triple -- one
        # more table level each, the layout kernel/fs/tfs3.c reads.
        left = nblocks - 12
        for slot, span in enumerate(INDIRECT_SPANS, start=12):
            if left <= 0:
                break
            top = node["ptrs"][slot]
            take = min(left, span)
            if top == 0 and holes:
                out.extend([0] * take)
                left -= take
                continue
            if top == 0:
                raise SystemExit(f"file needs indirect block {slot} and has none")
            out.extend(self.walk_table(top, slot - 11, take, holes))
            left -= take
        if not holes and any(p == 0 for p in out):
            raise SystemExit("sparse files are outside this tool's write scope")
        return out

    def walk_table(self, blk, depth, count, holes=False):
        """The first `count` data blocks under an indirect table `depth`
        levels deep -- depth 1 being a table of data blocks."""
        table = self.read_block(blk)
        if depth == 1:
            return [struct.unpack_from("<I", table, i * 4)[0] for i in range(count)]
        span = PTRS_PER_BLOCK ** (depth - 1)
        out, i = [], 0
        while count > 0:
            nxt = struct.unpack_from("<I", table, i * 4)[0]
            take = min(count, span)
            if nxt == 0 and holes:
                out.extend([0] * take)
            elif nxt == 0:
                raise SystemExit("an indirect table has a hole")
            else:
                out.extend(self.walk_table(nxt, depth - 1, take, holes))
            count -= take
            i += 1
        return out

    def read_file_data(self, ino):
        node = self.read_inode(ino)
        blocks = self.file_blocks(node, holes=True)
        data = bytearray()
        i = 0
        while i < len(blocks):                            # each run of consecutive blocks (or of holes) at once
            j = i + 1
            while j < len(blocks) and (blocks[j] == blocks[j - 1] + 1 if blocks[i] else not blocks[j]):
                j += 1
            data += self.read_bytes(blocks[i] * BLOCK, (j - i) * BLOCK) if blocks[i] else bytes((j - i) * BLOCK)
            i = j
        return bytes(data[:node["size"]])

    # -- directories --

    def dirents(self, ino):
        """Yield (name, ino) for every live entry, including . and .."""
        node = self.read_inode(ino)
        if node["type"] != TYPE_DIR:
            raise SystemExit(f"inode {ino} is not a directory")
        for blk in self.file_blocks(node):
            raw = self.read_block(blk)
            off = 0
            while off < BLOCK:
                e_ino, rec_len, name_len = struct.unpack_from("<IHB", raw, off)
                if rec_len < 8 or off + rec_len > BLOCK:
                    break  # corrupt chain -- stop rather than loop
                if e_ino != 0 and name_len:
                    name = raw[off + 7:off + 7 + name_len].decode("latin-1")
                    yield name, e_ino
                off += rec_len

    def lookup(self, path):
        """Resolve an absolute path to an inode number, or None."""
        ino = INO_ROOT
        for comp in [c for c in path.split("/") if c]:
            found = None
            for name, e_ino in self.dirents(ino):
                if name == comp:
                    found = e_ino
                    break
            if found is None:
                return None
            ino = found
        return ino

    def dir_insert(self, dir_ino, name, child_ino):
        """Insert a dirent, growing the directory by a block if needed."""
        need = align4(7 + len(name))
        node = self.read_inode(dir_ino)
        blocks = self.file_blocks(node)
        for blk in blocks:
            raw = bytearray(self.read_block(blk))
            off = 0
            while off < BLOCK:
                e_ino, rec_len, name_len = struct.unpack_from("<IHB", raw, off)
                if rec_len < 8 or off + rec_len > BLOCK:
                    break
                used = align4(7 + name_len) if e_ino != 0 else 0
                if rec_len - used >= need:
                    # Split this entry's slack.
                    if e_ino != 0:
                        struct.pack_into("<IHB", raw, off, e_ino, used, name_len)
                        new_off = off + used
                        new_len = rec_len - used
                    else:
                        new_off = off
                        new_len = rec_len
                    struct.pack_into("<IHB", raw, new_off, child_ino, new_len, len(name))
                    raw[new_off + 7:new_off + 7 + len(name)] = name.encode("latin-1")
                    self.write_block(blk, bytes(raw))
                    return
                off += rec_len
        # No room -- append a fresh block to the directory.
        if len(blocks) >= 12:
            raise SystemExit("directory grew past 12 direct blocks -- outside this tool's write scope")
        g = (self.group_base(0) if dir_ino == 0 else 0)
        newblk = self.alloc_block(prefer_group=(blocks[0] - GROUP0_START) // BLOCKS_PER_GROUP if blocks else 0)
        raw = bytearray(BLOCK)
        struct.pack_into("<IHB", raw, 0, child_ino, BLOCK, len(name))
        raw[7:7 + len(name)] = name.encode("latin-1")
        self.write_block(newblk, bytes(raw))
        node["ptrs"][len(blocks)] = newblk
        node["size"] += BLOCK
        self.write_inode(dir_ino, pack_inode(TYPE_DIR, node["links"], node["size"],
                                             node["created"], local_epoch(), node["ptrs"],
                                             node["mode"] or None, 0, node["uid"], node["gid"]))
        _ = g

    def dir_remove(self, dir_ino, name):
        node = self.read_inode(dir_ino)
        for blk in self.file_blocks(node):
            raw = bytearray(self.read_block(blk))
            off = 0
            prev_off = None
            while off < BLOCK:
                e_ino, rec_len, name_len = struct.unpack_from("<IHB", raw, off)
                if rec_len < 8 or off + rec_len > BLOCK:
                    break
                if e_ino != 0 and raw[off + 7:off + 7 + name_len].decode("latin-1") == name:
                    if prev_off is not None:
                        # Fold into the previous entry's rec_len.
                        p_ino, p_len, p_nl = struct.unpack_from("<IHB", raw, prev_off)
                        struct.pack_into("<IHB", raw, prev_off, p_ino, p_len + rec_len, p_nl)
                    else:
                        struct.pack_into("<IHB", raw, off, 0, rec_len, 0)
                    self.write_block(blk, bytes(raw))
                    return True
                prev_off = off
                off += rec_len
        return False


def backup_groups(gc):
    if gc <= 0:
        return []
    if gc == 1:
        return [0]
    if gc == 2:
        return [1]
    return [1, gc - 1]


# ---- format --------------------------------------------------------------

def cmd_format(args):
    # The volume base, in bytes. Everything below is VOLUME-relative
    # from here on -- the same seam Tfs3Image applies, repeated here
    # because format() writes the raw file directly rather than through
    # the class (it is building the thing the class reads).
    at = getattr(args, "at_lba", 0) * SECTOR
    vol_sectors = getattr(args, "sectors", 0)

    size = args.size
    exists = os.path.exists(args.disk)
    if at and not exists:
        raise SystemExit("--at-lba formats a volume INSIDE an existing image "
                         "-- create and partition the image first")
    if exists:
        # The VOLUME's size, not the image's: a filesystem in a
        # partition that thinks it owns the whole disk will happily
        # allocate blocks past its own end.
        size = vol_sectors * SECTOR if vol_sectors else os.path.getsize(args.disk) - at
        with open(args.disk, "rb") as f:
            f.seek(at + SB_BLOCK * BLOCK)
            sec = f.read(SECTOR)
        old = parse_superblock(sec + b"\x00" * (SECTOR - len(sec))) if sec else None
        if old and not args.force:
            raise SystemExit(f"{args.disk}: already a valid TFS3 v{old['version']} "
                             "image -- pass --force to reformat it")

    # parse_superblock() above may have switched the module to some
    # other image's geometry. A fresh filesystem is the newest version
    # unless --fs-version says otherwise -- which exists so the OLDER
    # layout stays reachable: the kernel still mounts v1, and a format
    # nothing can produce is a code path nothing can test. Same rule as
    # `ata nodma` making the PIO fallback reachable on purpose.
    fs_version = getattr(args, "fs_version", VERSION)
    if fs_version not in GEOMETRY:
        raise SystemExit(f"unknown format version {fs_version} "
                         f"(known: {sorted(GEOMETRY)})")
    set_geometry(fs_version)

    total_blocks = size // BLOCK
    # CEILING, matching the kernel: the last group may be PARTIAL, which
    # is ext2/3/4's rule and what makes a filesystem smaller than one
    # 128 MiB group possible. The floor is a group's metadata plus room
    # for a root directory, not a whole group.
    gc = (total_blocks - GROUP0_START + BLOCKS_PER_GROUP - 1) // BLOCKS_PER_GROUP
    if total_blocks <= GROUP0_START + MIN_GROUP_BLOCKS:
        raise SystemExit(f"image too small: need more than "
                         f"{(GROUP0_START + MIN_GROUP_BLOCKS) * BLOCK} bytes "
                         f"(one group's metadata plus a root directory)")
    if gc > GDT_CAPACITY:
        gc = GDT_CAPACITY  # 512 GiB -- unreachable under LBA28, but honest
    ipg = min(BLOCKS_PER_GROUP, BLOCK * BLOCKS_PER_GROUP // args.bytes_per_inode)
    ipg = (ipg // (BLOCK // INODE_SIZE)) * (BLOCK // INODE_SIZE)  # whole table blocks
    itb = ipg * INODE_SIZE // BLOCK

    if args.dry_run:
        print(f"would format {args.disk}: {total_blocks} blocks, {gc} groups, "
              f"{ipg} inodes/group ({itb} table blocks), backups in groups "
              f"{backup_groups(gc)}")
        return

    if not exists:
        with open(args.disk, "wb") as f:
            f.truncate(size)

    now = local_epoch()
    with open(args.disk, "r+b") as f:
        # Same rule WITHIN this format: an older TFS3 version's backup
        # superblocks sit at positions this version's layout never
        # writes, so leaving them means a future reader whose primary
        # is damaged can mount a corpse with the wrong geometry.
        for ver, geo in GEOMETRY.items():
            if ver == fs_version or total_blocks <= geo["group0"]:
                continue
            old_gc = (total_blocks - geo["group0"] + BLOCKS_PER_GROUP - 1) // BLOCKS_PER_GROUP
            for g in backup_groups(old_gc):
                gbase = geo["group0"] + g * BLOCKS_PER_GROUP
                span = min(total_blocks - gbase, BLOCKS_PER_GROUP)
                f.seek(at + (gbase + span - 1) * BLOCK)
                f.write(b"\x00" * SECTOR)
        def wblk(blk, data):
            f.seek(at + blk * BLOCK)
            f.write(data)

        sb = pack_superblock(total_blocks, BLOCKS_PER_GROUP, ipg, gc,
                             version=fs_version)
        wblk(SB_BLOCK, sb + b"\x00" * (BLOCK - len(sb)))
        jh = pack_journal_header_empty(fs_version)
        wblk(JOURNAL_HEADER_BLOCK, jh + b"\x00" * (BLOCK - len(jh)))
        for i in range(JOURNAL_SLOTS):
            wblk(JOURNAL_DATA_BLOCK + i, b"\x00" * BLOCK)

        # Root directory: inode 1 in group 0, one dirent block.
        root_block = GROUP0_START + 2 + itb  # first data block of group 0
        gdt = bytearray()
        for g in range(gc):
            meta = 2 + itb
            gbase = GROUP0_START + g * BLOCKS_PER_GROUP
            span = min(total_blocks - gbase, BLOCKS_PER_GROUP)
            free_b = span - meta
            free_i = ipg
            if g in backup_groups(gc):
                free_b -= BACKUP_BLOCKS
            if g == 0:
                free_b -= 1        # root dirent block
                free_i -= 2        # ino 0 (null) + ino 1 (root)
            gdt += pack_gdt_entry(free_b, free_i)
        gdt += b"\x00" * (GDT_BLOCKS * BLOCK - len(gdt))
        for i in range(GDT_BLOCKS):
            wblk(GDT_BLOCK + i, bytes(gdt[i * BLOCK:(i + 1) * BLOCK]))

        # Inode tables must read as zeros (a zero inode fails its
        # checksum on purpose; stale valid inodes from a previous
        # format must not survive). Writing ~73 MB of literal zeros
        # (71 groups x 256 blocks on 9 GiB) would cost exactly that
        # much host disk on a sparse image, so: a freshly truncated
        # image already reads as zeros -- skip; an existing image
        # gets holes punched instead, which is byte-equivalent and
        # keeps the image sparse. The kernel's own format
        # (fsformat) still writes zeros -- it has no hole-punch, and
        # its ~3 s cost is accepted there.
        punch = None
        if exists:
            import ctypes
            libc = ctypes.CDLL(None, use_errno=True)
            fd = f.fileno()
            # VOLUME-relative, like wblk() -- `at` is added here and
            # nowhere else. Getting this wrong is not a subtle bug: on a
            # volume inside a partition, a flat punch lands on top of
            # the superblock this format just wrote, and the result is
            # a "successfully formatted" image with nothing in it.
            def punch(off, length):
                rc = libc.fallocate(fd, 0x03,  # PUNCH_HOLE | KEEP_SIZE
                                    ctypes.c_long(at + off), ctypes.c_long(length))
                if rc != 0:  # fall back to literal zeros
                    f.seek(at + off)
                    f.write(b"\x00" * length)

        for g in range(gc):
            base = GROUP0_START + g * BLOCKS_PER_GROUP
            span = min(total_blocks - base, BLOCKS_PER_GROUP)
            bbm = bytearray(BLOCK)
            def setbit(bm, i):
                bm[i >> 3] |= 1 << (i & 7)
            for i in range(2 + itb):
                setbit(bbm, i)
            if g in backup_groups(gc):
                for i in range(span - BACKUP_BLOCKS, span):
                    setbit(bbm, i)
            # Past the volume's end in a short last group: in use, as the
            # kernel's t3_bbm_default() has it -- fsck wants them set.
            for i in range(span, BLOCKS_PER_GROUP):
                setbit(bbm, i)
            ibm = bytearray(BLOCK)
            if g == 0:
                setbit(bbm, 2 + itb)  # root dirent block
                setbit(ibm, INO_NULL)
                setbit(ibm, INO_ROOT)
            wblk(base, bytes(bbm))
            wblk(base + 1, bytes(ibm))
            if punch:
                punch((base + 2) * BLOCK, itb * BLOCK)
            # fresh image: region is already zeros, write nothing

        # Root inode + its dirent block (. and .. both point at root).
        ptrs = [0] * 15
        ptrs[0] = root_block
        root = pack_inode(TYPE_DIR, 2, BLOCK, now, now, ptrs)
        f.seek(at + (GROUP0_START + 2) * BLOCK + INO_ROOT * INODE_SIZE)
        f.write(root)
        raw = bytearray(BLOCK)
        struct.pack_into("<IHB", raw, 0, INO_ROOT, 12, 1)
        raw[7:8] = b"."
        struct.pack_into("<IHB", raw, 12, INO_ROOT, BLOCK - 12, 2)
        raw[19:21] = b".."
        wblk(root_block, bytes(raw))

        # Backup regions: GDT snapshot + superblock copy, byte-identical.
        for g in backup_groups(gc):
            gbase = GROUP0_START + g * BLOCKS_PER_GROUP
            tail = gbase + min(total_blocks - gbase, BLOCKS_PER_GROUP) - 1
            for i in range(GDT_BLOCKS):
                wblk(tail - GDT_BLOCKS + i, bytes(gdt[i * BLOCK:(i + 1) * BLOCK]))
            wblk(tail, sb + b"\x00" * (BLOCK - len(sb)))

    print(f"formatted {args.disk} as TFS3 v{fs_version}: {total_blocks} blocks, {gc} groups, "
          f"{ipg} inodes/group, backups in groups {backup_groups(gc)}")


# ---- path plumbing shared by write/mkdir/sync ----------------------------
#
# INSIDE THIS FILE A NAME IS A str WHOSE CHARACTERS ARE THE DISK'S BYTES
# (decoded as Latin-1, the one codec that maps every byte to itself).
# A HOST name arrives as Python's fs-decoded str and must cross through
# its BYTES: encoding 'Käse' straight to Latin-1 wrote E4 where the host
# had C3 A4 -- a Latin-1 name on an image the OS reads as UTF-8 -- and a
# host name with a stray byte could not be written at all.

def disk_path(host):
    """A host path (fs-decoded str) in this file's byte-per-char form."""
    return os.fsencode(host).decode("latin-1")


def host_path(disk):
    """The inverse, for printing a disk name on the host."""
    return os.fsdecode(disk.encode("latin-1"))


def split_parent(path):
    path = "/" + "/".join(c for c in path.split("/") if c)
    if path == "/":
        raise SystemExit("refusing to operate on /")
    parent, _, name = path.rpartition("/")
    if len(name.encode("latin-1")) > 255:
        raise SystemExit(f"name too long: {name}")
    return (parent or "/"), name


def build_table(img, blocks, depth, pg):
    """Write an indirect table tree `depth` levels deep over `blocks` and
    return its top block -- the mirror of Tfs3Image.walk_table()."""
    top = img.alloc_block(prefer_group=pg)
    buf = bytearray(BLOCK)
    if depth == 1:
        for i, blk in enumerate(blocks):
            struct.pack_into("<I", buf, i * 4, blk)
    else:
        span = PTRS_PER_BLOCK ** (depth - 1)
        for i in range(0, len(blocks), span):
            child = build_table(img, blocks[i:i + span], depth - 1, pg)
            struct.pack_into("<I", buf, (i // span) * 4, child)
    img.write_block(top, bytes(buf))
    return top


def write_file(img, data, dst):
    parent_path, name = split_parent(dst)
    parent = img.lookup(parent_path)
    if parent is None or img.read_inode(parent)["type"] != TYPE_DIR:
        raise SystemExit(f"no such directory: {parent_path}")
    existing = img.lookup(dst)
    if existing is not None:
        delete_path(img, dst)  # replace = delete + rewrite (refuses dirs)

    nblocks = (len(data) + BLOCK - 1) // BLOCK
    if nblocks > MAX_WRITE_BLOCKS:
        raise SystemExit(f"{dst}: {len(data)} bytes needs {nblocks} blocks, over "
                         f"what TFS3's block map can address ({MAX_WRITE_BLOCKS})")
    pg = parent // img.sb["ipg"]
    ino = img.alloc_inode(prefer_group=pg)
    blocks = img.alloc_blocks(nblocks, prefer_group=pg)
    i = 0
    while i < nblocks:                                    # each run of consecutive blocks in one write
        j = i + 1
        while j < nblocks and blocks[j] == blocks[j - 1] + 1:
            j += 1
        chunk = data[i * BLOCK:j * BLOCK]
        img.write_bytes(blocks[i] * BLOCK, chunk + b"\x00" * ((j - i) * BLOCK - len(chunk)))
        i = j
    ptrs = [0] * 15
    for i in range(min(nblocks, 12)):
        ptrs[i] = blocks[i]
    rest = blocks[12:]
    for slot, span in enumerate(INDIRECT_SPANS, start=12):
        if not rest:
            break
        ptrs[slot] = build_table(img, rest[:span], slot - 11, pg)
        rest = rest[span:]
    now = local_epoch()
    uid, gid, mode = owner_for(dst)
    img.write_inode(ino, pack_inode(TYPE_FILE, 1, len(data), now, now, ptrs,
                                    mode if mode is not None else mode_for(dst, False),
                                    uid=uid, gid=gid))
    img.dir_insert(parent, name, ino)
    return ino


def mkdir_path(img, path):
    parent_path, name = split_parent(path)
    parent = img.lookup(parent_path)
    if parent is None:
        raise SystemExit(f"no such directory: {parent_path}")
    if img.lookup(path) is not None:
        return img.lookup(path)  # mkdir -p behavior for sync's benefit
    pg = parent // img.sb["ipg"]
    ino = img.alloc_inode(prefer_group=pg)
    blk = img.alloc_block(prefer_group=pg)
    raw = bytearray(BLOCK)
    struct.pack_into("<IHB", raw, 0, ino, 12, 1)
    raw[7:8] = b"."
    struct.pack_into("<IHB", raw, 12, parent, BLOCK - 12, 2)
    raw[19:21] = b".."
    img.write_block(blk, bytes(raw))
    now = local_epoch()
    ptrs = [0] * 15
    ptrs[0] = blk
    uid, gid, mode = owner_for(path, True)
    img.write_inode(ino, pack_inode(TYPE_DIR, 2, BLOCK, now, now, ptrs, mode, uid=uid, gid=gid))
    img.dir_insert(parent, name, ino)
    # Parent gains a link (the child's ..).
    p = img.read_inode(parent)
    img.write_inode(parent, pack_inode(TYPE_DIR, p["links"] + 1, p["size"],
                                       p["created"], p["modified"], p["ptrs"],
                                       p["mode"] or None, p["modified_ns"], p["uid"], p["gid"]))
    return ino


def link_path(img, ino, dst):
    """A second name for file inode `ino` -- link(2): a dirent and one
    more link, the data shared. Replaces whatever `dst` named."""
    parent_path, name = split_parent(dst)
    parent = img.lookup(parent_path)
    if parent is None or img.read_inode(parent)["type"] != TYPE_DIR:
        raise SystemExit(f"no such directory: {parent_path}")
    node = img.read_inode(ino)
    if node is None or node["type"] != TYPE_FILE:
        raise SystemExit(f"{dst}: a hard link names a file, and inode {ino} is not one")
    existing = img.lookup(dst)
    if existing == ino:
        return
    if existing is not None:
        delete_path(img, dst)
        node = img.read_inode(ino)
    img.write_inode(ino, pack_inode(TYPE_FILE, node["links"] + 1, node["size"],
                                    node["created"], node["modified"], node["ptrs"],
                                    node["mode"] or None, node["modified_ns"], node["uid"], node["gid"]))
    img.dir_insert(parent, name, ino)


def free_tree_level(img, table_blk, depth):
    """Free an indirect TABLE and everything under it -- depth 0 meaning
    its entries are data blocks. The kernel's free_tree_level()
    (kernel/fs/tfs3.c), mirrored: a table block is not in file_blocks(),
    so freeing only the data leaks one block per table."""
    raw = img.read_block(table_blk)
    for i in range(PTRS_PER_BLOCK):
        e = struct.unpack_from("<I", raw, i * 4)[0]
        if not e:
            continue
        if depth == 0:
            img.free_block(e)
        else:
            free_tree_level(img, e, depth - 1)
    img.free_block(table_blk)


def delete_path(img, path):
    parent_path, name = split_parent(path)
    ino = img.lookup(path)
    if ino is None:
        raise SystemExit(f"no such path: {path}")
    node = img.read_inode(ino)
    parent = img.lookup(parent_path)
    if node["type"] == TYPE_DIR:
        live = [n for n, _ in img.dirents(ino) if n not in (".", "..")]
        if live:
            raise SystemExit(f"{path}: directory not empty (same refusal as the OS)")
    if not img.dir_remove(parent, name):
        raise SystemExit(f"{path}: dirent vanished mid-delete?")
    # ONE NAME OF A HARD-LINKED FILE: the inode and its blocks stay with
    # the other names, one link fewer -- the kernel's unlink.
    if node["type"] == TYPE_FILE and node["links"] > 1:
        img.write_inode(ino, pack_inode(TYPE_FILE, node["links"] - 1, node["size"],
                                        node["created"], node["modified"], node["ptrs"],
                                        node["mode"] or None, node["modified_ns"], node["uid"], node["gid"]))
        return
    # Walk the POINTERS rather than file_blocks(), which reports data
    # blocks only: the single-indirect table was freed by hand here and
    # the double- and triple-indirect trees were not freed at all, so
    # every rewrite of a file over ~4.05 MB leaked its tables.
    for i in range(12):
        if node["ptrs"][i]:
            img.free_block(node["ptrs"][i])
    for slot, depth in ((12, 0), (13, 1), (14, 2)):
        if node["ptrs"][slot]:
            free_tree_level(img, node["ptrs"][slot], depth)
    # Kill the inode: zero it (fails checksum by design) and free the bit.
    img.write_inode(ino, b"\x00" * INODE_SIZE)
    img.free_inode(ino)
    if node["type"] == TYPE_DIR:
        p = img.read_inode(parent)
        img.write_inode(parent, pack_inode(TYPE_DIR, p["links"] - 1, p["size"],
                                           p["created"], p["modified"], p["ptrs"],
                                           p["mode"] or None, p["modified_ns"], p["uid"], p["gid"]))


# ---- commands -------------------------------------------------------------

def cmd_info(args):
    img = Tfs3Image(args.disk, base_lba=getattr(args, "at_lba", 0), sectors=getattr(args, "sectors", 0))
    sb = img.sb
    print(f"TFS3 v{sb['version']}: {sb['total_blocks']} blocks, {sb['gc']} groups, "
          f"{sb['ipg']} inodes/group, flags={sb['flags']}")
    free_b = free_i = 0
    for g in range(sb["gc"]):
        fb, fi = img.read_gdt_entry(g)
        free_b += fb
        free_i += fi
    print(f"free: {free_b} blocks ({free_b * BLOCK // 1024} KB), {free_i} inodes")
    img.close()


def cmd_ls(args):
    img = Tfs3Image(args.disk, base_lba=getattr(args, "at_lba", 0), sectors=getattr(args, "sectors", 0))
    ino = img.lookup(disk_path(args.path or "/"))
    if ino is None:
        raise SystemExit(f"no such path: {args.path}")
    for name, e_ino in sorted(img.dirents(ino)):
        node = img.read_inode(e_ino)
        kind = "d" if node["type"] == TYPE_DIR else "-"
        print(f"{kind} {node['size']:>10} ino={e_ino:<6} {host_path(name)}")
    img.close()


def cmd_read(args):
    img = Tfs3Image(args.disk, base_lba=getattr(args, "at_lba", 0), sectors=getattr(args, "sectors", 0))
    ino = img.lookup(disk_path(args.src))
    if ino is None:
        raise SystemExit(f"no such file: {args.src}")
    data = img.read_file_data(ino)
    if args.dst:
        with open(args.dst, "wb") as f:
            f.write(data)
        print(f"read {len(data)} bytes -> {args.dst}")
    else:
        sys.stdout.buffer.write(data)
    img.close()


def cmd_write(args):
    with open(args.src, "rb") as f:
        data = f.read()
    img = Tfs3Image(args.disk, writable=True, base_lba=getattr(args, "at_lba", 0), sectors=getattr(args, "sectors", 0))
    ino = write_file(img, data, disk_path(args.dst))
    print(f"wrote {len(data)} bytes -> {args.dst} (ino {ino})")
    img.close()


def cmd_mkdir(args):
    img = Tfs3Image(args.disk, writable=True, base_lba=getattr(args, "at_lba", 0), sectors=getattr(args, "sectors", 0))
    ino = mkdir_path(img, disk_path(args.path))
    print(f"mkdir {args.path} (ino {ino})")
    img.close()


def cmd_delete(args):
    img = Tfs3Image(args.disk, writable=True, base_lba=getattr(args, "at_lba", 0), sectors=getattr(args, "sectors", 0))
    delete_path(img, disk_path(args.path))
    print(f"deleted {args.path}")
    img.close()


def cmd_sync(args):
    """Mirror a seed tree: <seed>/once/ copied only if missing,
    <seed>/sync/ content-hash-synced -- same convention as
    the convention the seed tree has always used: `once/` is a first-run
    default a running system may then edit, `sync/` is build output that
    should always match."""
    img = Tfs3Image(args.disk, writable=True, base_lba=getattr(args, "at_lba", 0), sectors=getattr(args, "sectors", 0))
    wrote = skipped = linked = 0
    # HARD LINKS IN THE SEED TREE ARE HARD LINKS ON THE IMAGE: the first
    # name of a host inode met is written (or kept) as usual, and every
    # later name becomes a link to the inode it landed in. Keyed by the
    # host's (st_dev, st_ino), so it is the staging tree that says which
    # names are one file (`cc` and `gcc`), never a guess from content.
    first = {}
    # Pruning FIRST, so a name the tree dropped no longer holds a link
    # when its partner is compared below (else an unchanged gcc whose cc
    # went away would be rewritten as a copy of itself).
    pruned = prune_exact(img, args.seed_dir)
    load_owner_policy(os.path.join(args.seed_dir, "sync", "etc"))
    for mode in ("once", "sync"):
        root = os.path.join(args.seed_dir, mode)
        if not os.path.isdir(root):
            continue
        for dirpath, dirnames, filenames in os.walk(root):
            rel = os.path.relpath(dirpath, root)
            for d in sorted(dirnames):
                target = disk_path("/" + os.path.normpath(os.path.join(rel, d)).lstrip("./"))
                mkdir_path(img, target)
            for fn in sorted(filenames):
                target = disk_path("/" + os.path.normpath(os.path.join(rel, fn)).lstrip("./"))
                st = os.lstat(os.path.join(dirpath, fn))
                key = (st.st_dev, st.st_ino) if st.st_nlink > 1 else None
                existing = img.lookup(target)
                if key in first:
                    if existing == first[key]:
                        skipped += 1
                    elif mode == "once" and existing is not None:
                        skipped += 1
                    else:
                        link_path(img, first[key], target)
                        linked += 1
                    continue
                with open(os.path.join(dirpath, fn), "rb") as f:
                    data = f.read()
                if existing is not None:
                    if mode == "once":
                        skipped += 1
                        continue
                    on_disk = img.read_file_data(existing)
                    # Unchanged, and not still sharing an inode with a
                    # name the tree no longer links it to.
                    if (hashlib.sha256(on_disk).digest() == hashlib.sha256(data).digest()
                            and (key or img.read_inode(existing)["links"] == 1)):
                        skipped += 1
                        if key:
                            first[key] = existing
                        continue
                ino = write_file(img, data, target)
                if key:
                    first[key] = ino
                wrote += 1
    print(f"sync: {wrote} written, {skipped} unchanged/kept"
          + (f", {linked} linked" if linked else "") + (f", {pruned} pruned" if pruned else ""))
    img.close()


def prune_exact(img, seed_dir):
    """Delete what `<seed>/exact` names that sync/ no longer holds.

    sync is additive -- a file removed from the tree stays on an image
    forever -- which is right for most of it (a running system writes
    there too) and wrong for a tree the BUILD owns outright, where a stale
    file is a lie: an SDK header the tree deleted still #includes fine. Each
    line of `exact` (written by the Makefile's seed step) is an image
    directory mirrored exactly, the deletions staying inside it -- or one
    FILE, deleted when sync/ no longer holds it (the shared C++ runtime in
    /lib, whose other files a running system owns).
    """
    listing = os.path.join(seed_dir, "exact")
    if not os.path.isfile(listing):
        return 0
    with open(listing) as f:
        roots = [ln.strip() for ln in f if ln.strip() and not ln.startswith("#")]
    sync_root = os.path.join(seed_dir, "sync")
    pruned = 0

    def walk(path):
        nonlocal pruned
        ino = img.lookup(path)
        if ino is None or img.read_inode(ino)["type"] != TYPE_DIR:
            return
        for name, child in list(img.dirents(ino)):
            if name in (".", ".."):
                continue
            sub = path.rstrip("/") + "/" + name
            want = os.path.join(sync_root, host_path(sub).lstrip("/"))
            is_dir = img.read_inode(child)["type"] == TYPE_DIR
            if is_dir:
                walk(sub)
            if not (os.path.isdir(want) if is_dir else os.path.isfile(want)):
                delete_path(img, sub)
                pruned += 1

    for root in roots:
        if not root.startswith("/") or root.rstrip("/") in ("", "/"):
            raise SystemExit(f"sync: {listing}: {root!r} is not a path below /")
        path = disk_path(root)
        ino = img.lookup(path)
        if ino is not None and img.read_inode(ino)["type"] != TYPE_DIR:
            if not os.path.isfile(os.path.join(sync_root, host_path(path).lstrip("/"))):
                delete_path(img, path)
                pruned += 1
            continue
        walk(path)
    return pruned


def cmd_trim(args):
    """Punch holes through every free block -- same job (and same
    safety argument) as the seed step: a free block holds nothing, so
    handing it back to the host costs nothing and keeps the image
    sparse.

    **THE OFFSET IS THE FILE'S, AND THE BITMAP'S IS THE VOLUME'S.**
    Every other read and write here goes through Tfs3Image, which adds
    `base_lba * 512`; this one calls fallocate() on the raw fd and has
    to add it itself. It did not, so on a PARTITIONED image every punch
    landed one partition-start early -- 1 MiB, 256 blocks -- on blocks
    that were in use.

    It destroyed `/usr/wm/applications`, `/etc/services.d` and
    `/usr/wm/startup` in every live image built after disk.img became
    partitioned: the live CD booted with a full /bin and a desktop with
    NO APPS, because the .desktop entries the Start menu is built from
    had been punched to zeros. Reported from real hardware; no test here
    saw it, because the only live check that reads a directory reads
    `/bin/wm/apps`, which lives far enough from a free run to survive.

    Hence the bounds guard below. A punch is destructive and silent --
    it cannot fail loudly the way a bad write can -- so the range is
    checked against the volume rather than trusted.
    """
    import ctypes
    FALLOC_FL_KEEP_SIZE = 0x01
    FALLOC_FL_PUNCH_HOLE = 0x02
    img = Tfs3Image(args.disk, base_lba=getattr(args, "at_lba", 0), sectors=getattr(args, "sectors", 0))
    libc = ctypes.CDLL(None, use_errno=True)
    fd = os.open(args.disk, os.O_RDWR)
    punched = 0
    try:
        for g in range(img.sb["gc"]):
            base = img.group_base(g)
            bitmap = img.read_block(base)
            # THE LAST GROUP MAY BE PARTIAL, and its bitmap still has a
            # bit per slot of a FULL group -- the ones past the volume's
            # end read as free. Walking to BLOCKS_PER_GROUP therefore
            # asked to punch blocks that do not exist; with the offset
            # bug above it did so INSIDE the file, which is how a
            # trim-past-the-end became a corrupt-the-beginning.
            # group_span() is what every other geometry calculation here
            # already uses.
            end = img.group_span(g)
            run_start = None
            for i in range(end + 1):
                free = (i < end and not (bitmap[i >> 3] >> (i & 7)) & 1)
                if free and run_start is None:
                    run_start = i
                elif not free and run_start is not None:
                    off = img.base + (base + run_start) * BLOCK
                    length = (i - run_start) * BLOCK
                    if off < img.base or off + length > img.base + img.file_size:
                        raise SystemExit(
                            f"trim: refusing to punch {length} bytes at {off} -- "
                            f"outside the volume [{img.base}, {img.base + img.file_size}). "
                            f"That is a bug in this tool, not a bad image.")
                    rc = libc.fallocate(fd, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE,
                                        ctypes.c_long(off), ctypes.c_long(length))
                    if rc != 0:
                        raise SystemExit(f"fallocate failed, errno {ctypes.get_errno()}")
                    punched += i - run_start
                    run_start = None
    finally:
        os.close(fd)
        img.close()
    print(f"trim: punched {punched} free blocks ({punched * BLOCK // 1024} KB)")


def cmd_corrupt(args):
    """Inject KNOWN damage so the kernel's fsck (and its backup/journal
    recovery) can be tested against inconsistencies whose exact shape
    is known in advance -- the same reasoning as the writer's
    corrupt command: the kernel deliberately avoids producing these,
    so without this fsck could only ever be proven to report 'clean'.
    """
    img = Tfs3Image(args.disk, writable=True, base_lba=getattr(args, "at_lba", 0), sectors=getattr(args, "sectors", 0))
    did = []

    if args.leak:
        n = args.leak
        g = 0
        start = img.data_start(g) - img.group_base(g)
        bitmap = bytearray(img.read_block(img.group_base(g)))
        leaked = 0
        for i in range(start, BLOCKS_PER_GROUP):
            if leaked >= n:
                break
            if not (bitmap[i >> 3] >> (i & 7)) & 1:
                bitmap[i >> 3] |= 1 << (i & 7)
                leaked += 1
        img.write_block(img.group_base(g), bytes(bitmap))
        did.append(f"leaked {leaked} blocks (allocated, referenced by nothing)")

    if args.free_referenced:
        # Clear the bitmap bits of blocks a real file owns.
        target = args.free_referenced_path or _largest_file(img)
        ino = img.lookup(target)
        if ino is None:
            raise SystemExit(f"no such file to damage: {target}")
        blocks = img.file_blocks(img.read_inode(ino))[:args.free_referenced]
        for blk in blocks:
            img.block_bit(blk, 0)
        did.append(f"freed {len(blocks)} blocks still referenced by {target}")

    if args.bad_link_count:
        ino = img.lookup(args.bad_link_count)
        if ino is None:
            raise SystemExit(f"no such path: {args.bad_link_count}")
        raw = bytearray(img.read_bytes(img.inode_pos(ino), INODE_SIZE))
        links = struct.unpack_from("<H", raw, 2)[0]
        struct.pack_into("<H", raw, 2, links + 3)
        body = bytes(raw[0:88]) + bytes(raw[92:128])
        struct.pack_into("<I", raw, 88, fnv1a(body))
        img.write_bytes(img.inode_pos(ino), bytes(raw))
        did.append(f"link count of {args.bad_link_count}: {links} -> {links + 3}")

    if args.smash_superblock:
        img.write_bytes(SB_BLOCK * BLOCK, b"\x00" * SECTOR)
        did.append("primary superblock zeroed (backups intact)")

    if args.stage_journal:
        ino = img.lookup(args.stage_journal)
        if ino is None:
            raise SystemExit(f"no such path: {args.stage_journal}")
        # A committed transaction whose one image is the inode-table
        # block with the target's `modified` set to a marker epoch --
        # replay applies it, so `stat` shows 1970-01-15 00:00:45
        # (epoch 1209645) exactly when (and only when) replay ran.
        pos = img.inode_pos(ino)
        blk = pos // BLOCK
        img_block = bytearray(img.read_block(blk))
        off = pos % BLOCK
        struct.pack_into("<Q", img_block, off + 20, 1209645)
        body = bytes(img_block[off:off + 88]) + bytes(img_block[off + 92:off + 128])
        struct.pack_into("<I", img_block, off + 88, fnv1a(body))
        img.write_block(JOURNAL_DATA_BLOCK, bytes(img_block))
        hdr = bytearray(SECTOR)
        hdr[0:4] = b"JRN3"
        hdr[4] = 1  # committed
        hdr[5] = 1  # one block
        struct.pack_into("<I", hdr, 8, 424242)
        slots = journal_slots_off(FS_VERSION)
        ck = journal_cksum_off(FS_VERSION)
        struct.pack_into("<II", hdr, slots, blk,
                         fnv1a(bytes(img_block)) if not args.stage_journal_torn
                         else (fnv1a(bytes(img_block)) ^ 0xDEADBEEF))
        struct.pack_into("<I", hdr, ck, fnv1a(bytes(hdr[:ck])))
        img.write_bytes(JOURNAL_HEADER_BLOCK * BLOCK, bytes(hdr))
        did.append(("staged a TORN committed transaction (replay must discard it)"
                    if args.stage_journal_torn else
                    f"staged a committed transaction: {args.stage_journal}'s mtime -> epoch 1209645 on replay"))

    img.close()
    if not did:
        raise SystemExit("corrupt: pass at least one damage flag (see --help)")
    for d in did:
        print(f"corrupt: {d}")


def _largest_file(img, dir_ino=INO_ROOT, prefix=""):
    best, best_size = None, -1
    for name, ino in img.dirents(dir_ino):
        if name in (".", ".."):
            continue
        node = img.read_inode(ino)
        path = f"{prefix}/{name}"
        if node["type"] == TYPE_DIR:
            sub = _largest_file(img, ino, path)
            if sub:
                sn = img.read_inode(img.lookup(sub))
                if sn["size"] > best_size:
                    best, best_size = sub, sn["size"]
        elif node["size"] > best_size:
            best, best_size = path, node["size"]
    return best


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("format")
    p.add_argument("disk")
    p.add_argument("--size", type=int, default=0, help="create the image at this size")
    p.add_argument("--bytes-per-inode", type=int, default=DEFAULT_BYTES_PER_INODE)
    p.add_argument("--force", action="store_true")
    p.add_argument("--dry-run", action="store_true")
    p.add_argument("--at-lba", type=int, default=0, metavar="N",
                   help="format a volume starting at this sector of an existing "
                        "image, rather than the whole image -- i.e. inside a "
                        "partition. Pair with --sectors.")
    p.add_argument("--sectors", type=int, default=0, metavar="N",
                   help="the volume's size in sectors (default: to the end of "
                        "the image). REQUIRED with --at-lba when anything "
                        "follows the partition, such as GPT's backup header.")
    p.add_argument("--fs-version", type=int, default=VERSION, metavar="N",
                   help="on-disk format version to write (1 = the four-slot "
                        "journal, 2 = the 32-slot one, default). v1 exists so "
                        "the kernel's still-supported older layout stays "
                        "testable -- see tools/tests/sweep/tfs3_v1_test.py")
    p.set_defaults(fn=cmd_format)

    # Every subcommand takes --at-lba/--sectors, because a volume in a
    # partition has to be reachable by all of them, not only by format:
    # `sync` is how the seed tree gets in, and `ls`/`info` are how a
    # human checks it landed.
    def vol_opts(p):
        p.add_argument("--at-lba", type=int, default=0, metavar="N",
                       help="the volume starts at this sector of the image")
        p.add_argument("--sectors", type=int, default=0, metavar="N",
                       help="the volume's size in sectors")
        return p

    p = vol_opts(sub.add_parser("info")); p.add_argument("disk"); p.set_defaults(fn=cmd_info)
    p = vol_opts(sub.add_parser("ls")); p.add_argument("disk"); p.add_argument("path", nargs="?", default="/"); p.set_defaults(fn=cmd_ls)
    p = vol_opts(sub.add_parser("read")); p.add_argument("disk"); p.add_argument("src"); p.add_argument("dst", nargs="?"); p.set_defaults(fn=cmd_read)
    p = vol_opts(sub.add_parser("write")); p.add_argument("disk"); p.add_argument("src"); p.add_argument("dst"); p.set_defaults(fn=cmd_write)
    p = vol_opts(sub.add_parser("mkdir")); p.add_argument("disk"); p.add_argument("path"); p.set_defaults(fn=cmd_mkdir)
    p = vol_opts(sub.add_parser("delete")); p.add_argument("disk"); p.add_argument("path"); p.set_defaults(fn=cmd_delete)
    p = vol_opts(sub.add_parser("sync")); p.add_argument("disk"); p.add_argument("seed_dir"); p.set_defaults(fn=cmd_sync)
    p = vol_opts(sub.add_parser("trim")); p.add_argument("disk"); p.set_defaults(fn=cmd_trim)

    p = vol_opts(sub.add_parser("corrupt"))
    p.add_argument("disk")
    p.add_argument("--leak", type=int, default=0, metavar="N")
    p.add_argument("--free-referenced", type=int, default=0, metavar="N")
    p.add_argument("--free-referenced-path", default=None)
    p.add_argument("--bad-link-count", default=None, metavar="PATH")
    p.add_argument("--smash-superblock", action="store_true")
    p.add_argument("--stage-journal", default=None, metavar="PATH")
    p.add_argument("--stage-journal-torn", action="store_true")
    p.set_defaults(fn=cmd_corrupt)

    args = ap.parse_args()
    args.fn(args)


if __name__ == "__main__":
    main()
