#!/usr/bin/env python3
"""tools/tests/sweep/disks_test.py -- Disks (userland/apps/apps/disks/disks.c) on a guest of its own.

The guest boots the ordinary system disk (pinned with `root=ata0p3`) and
a BLANK 256 MiB virtio disk beside it, and Disks is driven through its
whole job on the blank one: a new partition table and partition, mount,
check, unmount, a second partition, a format to FAT32, a delete. Then
the HOST reads the image's GPT itself. Before that, a Check of the
system volume shows its stages while it runs, and Stop ends it.

THE CHANGES QUEUE (base/udiskops.h) and Apply runs them, so each is
believed both ways: NOTHING is on the disk while a step only waits
(lsblk), and it is once Apply has run. Undo and a step's Remove take
steps back with nothing written, removing a create takes the format
that needed it, and a step that fails stops the ones after it -- a
partition mounted behind Disks' back makes its Format fail, and the
Delete queued after it must leave its partition where it is.

Each step is believed from a path that is not the app's own log:
  * the shell's `lsblk` and `df` -- the kernel's block table and mounts;
  * a file written through the mount and read back;
  * the FAT32 format is believed because the partition then MOUNTS as
    fat32 (a format that wrote nothing would still mount as tfs3);
  * the host's own read of the GPT at the end: the partition Disks kept
    across two table rewrites is still there with its name and LBAs,
    and the deleted one is gone. A rewrite that dropped or moved the
    entries it should keep fails here and nowhere else.
And the refusals: on the SYSTEM disk, Format and Mount are disabled and
do nothing, and the Delete key says why without asking.

On demand (ondemand_sweep.py), not in gui_regress: it boots its own
guest with a second disk.

    python3 tools/tests/sweep/disks_test.py [--kvm] [--keep DIR]
"""

# A second, blank disk: Disks partitions, formats, mounts and deletes
# on it, and the host reads the GPT back. Its own guest.
RUNNER = {"covers": "Disks: partition, format, mount, delete"}

import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
HERE = toolpath.TOOLS
REPO = os.path.dirname(HERE)
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from harness import Results, copy_disk          # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
from scroll_test import check_view              # noqa: E402
import install_grub                             # noqa: E402
import port_guard                               # noqa: E402

SECTOR = 512
HOLD_IOPS = 1000      # the system disk's rate while a repair holds / (a cold pass ~2 s)
BLANK_BYTES = 256 * 1024 * 1024
LOG = []


def chk(res, ok, name):
    return res.check(name, ok)


class Layout:
    """The last frame's self-reported rects; a frame starts at `menu`."""

    def __init__(self, lines, content):
        self.r, self.state = {}, None
        self.cx, self.cy = content["x"], content["y"]
        last = max([i for i, ln in enumerate(lines) if "disks: layout menu " in ln] or [-1])
        for line in lines[max(last, 0):]:
            if "disks: layout " not in line:
                continue
            parts = line.split("disks: layout ", 1)[1].split()
            try:
                nums = [int(p) for p in parts[1:]]
            except ValueError:
                continue
            if parts[0] == "state":
                self.state = dict(zip(("drive", "seg", "segs", "part"), nums))
            elif len(nums) == 5:
                self.r[f"{parts[0]} {nums[0]}"] = tuple(nums[1:])
            elif len(nums) == 4:
                self.r[parts[0]] = tuple(nums)
            elif len(nums) == 1:
                self.r[parts[0]] = nums[0]

    def centre(self, key):
        x, y, w, h = self.r[key]
        return (self.cx + x + w // 2, self.cy + y + h // 2)


def poll(dbg):
    LOG.extend(dbg.logs("disks:", clear=True))
    return LOG


def wait(dbg, content, want, timeout=20.0):
    deadline = time.time() + timeout
    while True:
        lay = Layout(poll(dbg), content)
        if (lay.state and want(lay)) or time.time() > deadline:
            return lay
        time.sleep(0.3)


def said(text, since):
    return any(text in ln for ln in LOG[since:])


def sh(dbg, cmd):
    return dbg.send(f"sh {cmd}")


def gpt_entries(img):
    """(first, last, name) of each used GPT entry, read by the host."""
    with open(img, "rb") as f:
        f.seek(SECTOR)
        h = f.read(SECTOR)
        if h[:8] != b"EFI PART":
            return None
        entries_lba, = struct.unpack_from("<Q", h, 72)
        count, size = struct.unpack_from("<II", h, 80)
        f.seek(entries_lba * SECTOR)
        raw = f.read(count * size)
    out = []
    for i in range(count):
        e = raw[i * size:(i + 1) * size]
        if e[:16] == bytes(16):
            continue
        first, last = struct.unpack_from("<QQ", e, 32)
        name = e[56:128].decode("utf-16-le").split("\0")[0]
        out.append((first, last, name))
    return out


def run(dbg, qmp, res, blank, shots=None):
    dbg.send("gui spawn /bin/wm/apps/disks")
    win = None
    for _ in range(50):
        win = dbg.window("Disks")
        if win:
            break
        time.sleep(0.3)
    if not chk(res, win is not None, "the window opens"):
        return
    c = win["content"]
    lay = wait(dbg, c, lambda lay: lay.state["segs"] > 0)
    chk(res, said("disks: 2 drives", 0), "it lists both drives")

    def press(key):
        dbg.click(*lay.centre(key))
        dbg.settle()

    def toolbar(index):
        press(f"toolbar.button {index}")

    TB_REFRESH, TB_FORMAT, TB_CHECK, TB_MOUNT, TB_DELETE = 0, 3, 4, 5, 7   # 6 is Resize (disks_resize_test.py)
    TB_UNDO, TB_APPLY = 9, 10

    def apply_all(n):
        """Apply, its confirm answered; True when all `n` steps were done."""
        nonlocal lay
        mark = len(LOG)
        toolbar(TB_APPLY)
        lay = wait(dbg, c, lambda lay: said("ask Apply", mark) and "dialog.button 0" in lay.r)
        press("dialog.button 0")             # Apply
        lay = wait(dbg, c, lambda lay: said(" done in ", mark), timeout=60)
        return said(f"apply {n} of {n} done", mark)

    def pending_row(i):
        """The centre of step i's Remove button in the pending list."""
        x, y, w, h = lay.r["pending"]
        hh, rh = lay.r["pending.header_h"], lay.r["pending.row_h"]
        cx, _, cw, _ = lay.r["pending.col 3"]
        return (lay.cx + cx + 3 * cw // 8, lay.cy + y + hh + rh * i + rh // 2)

    # 1. The system disk refuses. Its toolbar buttons are DISABLED, so a
    # click must do nothing at all; the Delete key reaches the app, which
    # must say why instead of asking.
    chk(res, lay.r.get("map.count") == 3, f"the system disk's map has its three partitions ({lay.r.get('map.count')})")
    press("map.seg 2")
    lay = wait(dbg, c, lambda lay: lay.state["seg"] == 2)
    mark = len(LOG)
    toolbar(TB_FORMAT)
    toolbar(TB_MOUNT)
    lay = wait(dbg, c, lambda lay: True)
    chk(res, "dialog.button 0" not in lay.r and not said("mkfs", mark) and not said("Mounted", mark)
        and not said("Unmounted", mark), "on the system disk, Format and Mount do nothing")
    dbg.key("0xF788")                        # Delete
    lay = wait(dbg, c, lambda lay: True)
    chk(res, said("cannot be changed while it runs", mark) and "dialog.button 0" not in lay.r,
        "and Delete says why, without asking")

    # 1b. Check the system volume. Alone that takes a fifth of a second
    # here -- too short to race a key against -- so a REPAIR of / (fsck
    # -r, which nothing can stop) holds the volume first, and Disks' pass
    # queues behind it. Its dialog must show WHILE a pass runs on the
    # volume, and Escape -- the dialog's Stop -- must end Disks' own pass
    # when it begins, with nothing reported: the stop a fast click asks
    # before the pass has started, which Disks keeps asking every tick.
    # Escape goes every 50 ms from the click; before the dialog it does
    # nothing.
    #
    # THE HOLD'S LENGTH IS SET BY THE HOST, NOT THE GUEST'S SPEED: the
    # disk cache is emptied and QEMU throttles the system disk, so the
    # repair reads its metadata at HOLD_IOPS (~2 s). The repair runs as
    # ROOT through `tsh` -- the desktop's account may not repair / (a
    # `gui spawn` of it was refused at once, so nothing held anything) --
    # detached from the console and immune to the hang-up `tsh` ends
    # with. THE HOST SEES IT START: QEMU's read count on the system disk
    # climbs once the pass is reading, where anything asked of the guest
    # (`ps` included) is read from the held volume and answers after it.
    def throttle(iops):
        qmp._cmd({"execute": "block_set_io_throttle", "arguments": {
            "device": "ide0-hd0", "bps": 0, "bps_rd": 0, "bps_wr": 0,
            "iops": iops, "iops_rd": 0, "iops_wr": 0}})

    def disk_reads():
        for b in qmp._cmd({"execute": "query-blockstats"}).get("return", []):
            if b.get("device") == "ide0-hd0":
                return b["stats"]["rd_operations"]
        return 0

    def hold_volume():
        throttle(HOLD_IOPS)
        sh(dbg, "config set kernel.drop_caches drop")
        base = disk_reads()
        dbg.send("tsh (trap '' HUP; fsck -r /) </dev/null >/dev/null 2>&1 &")
        deadline = time.time() + 20
        while time.time() < deadline:
            if disk_reads() - base >= HOLD_IOPS // 10:   # a tenth of a second into it
                return True
        return False

    def click_check():
        # No settle(): Disks answers it only once the hold is over.
        dbg.click(*lay.centre(f"toolbar.button {TB_CHECK}"), settle=False)

    def release_volume():
        throttle(0)

    held = hold_volume()
    try:
        mark = len(LOG)
        click_check()
        deadline = time.time() + 20
        while time.time() < deadline and not said("stop asked", mark) and not said("problems", mark):
            dbg.key("0x1b", settle=False)        # Escape
            poll(dbg)
            time.sleep(0.05)
        chk(res, held and said("check progress shown", mark), "Check on / shows its progress while a pass runs")
        lay = wait(dbg, c, lambda lay: said("check / stopped", mark) or said("problems", mark), timeout=60)
    finally:
        release_volume()   # never the rest of the run at HOLD_IOPS
    if not chk(res, said("check / stop asked", mark) and said("check / stopped", mark) and not said("problems", mark),
               "Escape stops Disks' own pass, and nothing is reported"):
        print("    disks said:", [ln for ln in LOG[mark:] if "layout" not in ln])
    lay = wait(dbg, c, lambda lay: "dialog.button 0" not in lay.r)
    chk(res, "dialog.button 0" not in lay.r, "...and the dialog is gone")
    held = hold_volume()
    try:
        mark = len(LOG)
        click_check()
        lay = wait(dbg, c, lambda lay: said("ask Check", mark), timeout=60)
    finally:
        release_volume()
    chk(res, held and said("check progress shown", mark) and said("check / read-only ->", mark),
        "a second Check shows its progress and runs to its result")
    dbg.settle()                             # a frame of the RESULT, not the progress
    lay = wait(dbg, c, lambda lay: "dialog.button 0" in lay.r)
    press("dialog.button 0")                 # OK, or Close
    lay = wait(dbg, c, lambda lay: "dialog.button 0" not in lay.r)
    chk(res, "dialog.button 0" not in lay.r, "...and its answer closes it")

    # 2. The blank disk: one free segment and the form.
    x, y, w, h = lay.r["drives.first_cell"]
    dbg.click(lay.cx + x + w // 2, lay.cy + y + h + h // 2)
    lay = wait(dbg, c, lambda lay: lay.state["drive"] == 1 and "size" in lay.r)
    if not chk(res, "size" in lay.r and lay.r.get("map.count") == 1, "the blank disk is one free segment, with the form"):
        print("    state", lay.state, "map.count", lay.r.get("map.count"), "said:",
              [ln for ln in LOG[-12:] if "layout" not in ln])
        return

    def create(mb, name, fs_slot):
        nonlocal lay
        press("size.number")                 # the number, not its MiB/GiB switch
        dbg.key("0x01")                      # select all
        for ch in f"{mb}m":                  # `m`: these digits are MiB
            dbg.key(ord(ch), settle=False)
        press("name")
        for ch in name:
            dbg.key(ord(ch), settle=False)
        press(f"fs.slot {fs_slot}")
        press("create")
        lay = wait(dbg, c, lambda lay: "pending" in lay.r)

    # 2b. The pending list scrolls (userland/CLAUDE.md rule 10): four
    # partitions and their formats are eight steps, twice its rows. The
    # pointer rests on the rows, where the wheel goes, clear of the bar.
    for i in range(4):
        press(f"map.seg {i}")
        lay = wait(dbg, c, lambda lay: lay.state["seg"] == i and "size" in lay.r)
        create(20, f"s{i}", 0)
    lay = wait(dbg, c, lambda lay: lay.r.get("pending.shown") == 8)
    if chk(res, lay.r.get("pending.shown") == 8, "eight steps queued, twice the list's rows"):
        hh = lay.r["pending.header_h"]
        check_view(dbg, qmp, res, "/tmp", "Disks pending list", "Disks", "pending",
                   lambda sx, sy, w, h: (sx + 40, sy + 6), lambda sx, sy, w, h: (sx + w // 3, sy + h // 2),
                   keys=False, top_inset=hh, warp=True)
    lay = wait(dbg, c, lambda lay: True)
    press("clearall")
    lay = wait(dbg, c, lambda lay: "pending" not in lay.r)
    press("map.seg 0")
    lay = wait(dbg, c, lambda lay: lay.state["seg"] == 0 and "size" in lay.r)

    # 3. A 100 MiB tfs3 partition named "data": two steps, nothing written
    # until Apply. First the same pair taken back by its create's Remove.
    mark = len(LOG)
    create(100, "data", 0)
    lay = wait(dbg, c, lambda lay: said("queued Format", mark))
    chk(res, said("queued Create", mark) and said("queued Format", mark) and lay.state["part"] == 1,
        "Create queues the partition and its format, and the map shows it")
    out = sh(dbg, "lsblk")
    chk(res, "virtio0p1" not in out, "...with nothing on the disk yet (lsblk)")
    mark = len(LOG)
    dbg.click(*pending_row(0))
    dbg.settle()
    lay = wait(dbg, c, lambda lay: said("removed step 1", mark))
    chk(res, said("removed step 1 Create", mark) and said("(+1)", mark) and "pending" not in lay.r,
        "Remove on the create takes the format that needed it, and the list goes")
    press("map.seg 0")
    lay = wait(dbg, c, lambda lay: lay.state["seg"] == 0 and "size" in lay.r)
    create(100, "data", 0)
    lay = wait(dbg, c, lambda lay: lay.r.get("map.count", 0) >= 1 and "pending" in lay.r)
    chk(res, apply_all(2), "Apply runs both steps")
    lay = wait(dbg, c, lambda lay: "dialog.button 0" not in lay.r and "pending" not in lay.r)
    out = sh(dbg, "lsblk")
    chk(res, "virtio0p1" in out and "100.0M" in out, "the kernel names virtio0p1, 100 MiB (lsblk)")
    chk(res, "pending" not in lay.r, "and the pending list is empty again")

    # 4. Mount it, write through it, check it, unmount it.
    toolbar(TB_MOUNT)
    out = sh(dbg, "df")
    chk(res, "/mnt/virtio0p1" in out and "tfs3" in out, "Mount attaches it at /mnt/virtio0p1 as tfs3 (df)")
    sh(dbg, "write /mnt/virtio0p1/hello.txt disks-was-here")
    out = sh(dbg, "cat /mnt/virtio0p1/hello.txt")
    chk(res, "disks-was-here" in out, "a file written through the mount reads back")

    # 4b. Mounted, it says so: a Note with its own Unmount, and a greyed
    # button's tooltip with the reason under its name. The REAL pointer
    # rests on Format -- a tooltip waits for a pointer that stays.
    lay = wait(dbg, c, lambda lay: "noteunmount" in lay.r)
    chk(res, "noteunmount" in lay.r, "the mounted partition's facts carry a Note with Unmount")
    mark = len(LOG)
    dbg.warp_cursor(qmp, *lay.centre(f"toolbar.button {TB_FORMAT}"))
    lay = wait(dbg, c, lambda lay: said("toolbar.tipnote", mark), timeout=10)
    chk(res, said("toolbar.tip Format the partition", mark) and said("toolbar.tipnote Unmount it first", mark),
        "the greyed Format keeps its tooltip, with why under it: Unmount it first")
    dbg.warp_cursor(qmp, *lay.centre("drives"))
    lay = wait(dbg, c, lambda lay: True)

    mark = len(LOG)
    toolbar(TB_CHECK)
    lay = wait(dbg, c, lambda lay: said("check /mnt/virtio0p1 read-only ->", mark))
    lay = wait(dbg, c, lambda lay: "dialog.button 0" in lay.r)
    chk(res, said("check /mnt/virtio0p1 read-only -> 0 problems", mark), "Check finds no problems")
    press("dialog.button 0")
    lay = wait(dbg, c, lambda lay: "dialog.button 0" not in lay.r and "noteunmount" in lay.r)
    press("noteunmount")                     # the Note's own Unmount
    out = sh(dbg, "df")
    chk(res, "/mnt/virtio0p1" not in out, "the Note's Unmount detaches it (df)")
    lay = wait(dbg, c, lambda lay: "noteunmount" not in lay.r)
    chk(res, "noteunmount" not in lay.r, "and the Note goes with the mount")
    out = sh(dbg, "ls /mnt")
    chk(res, "virtio0p1" not in out, "and the mount point Disks made is gone")

    # 4c. A DAMAGED VOLUME, checked and repaired. The host wipes the main
    # superblock while nothing has it mounted, and the guest's cache is
    # emptied, so the mount reads the image and comes from the backup --
    # which a check once called clean. (tfs3_writer.py's `corrupt` cannot
    # write a volume the kernel formatted.)
    sh(dbg, "sync")
    sh(dbg, "config set kernel.drop_caches drop")
    first, last, _ = gpt_entries(blank)[0]
    with open(blank, "r+b") as f:
        for lba in range(first, last, 8):
            f.seek(lba * SECTOR)
            if f.read(4) == b"TFS3":
                f.seek(lba * SECTOR)
                f.write(bytes(SECTOR))
                break
        else:
            chk(res, False, "the volume's main superblock is found")
    press("map.seg 0")
    toolbar(TB_MOUNT)
    lay = wait(dbg, c, lambda lay: "noteunmount" in lay.r)
    mark = len(LOG)
    toolbar(TB_CHECK)
    lay = wait(dbg, c, lambda lay: said("ask Check found problems", mark) and "dialog.button 1" in lay.r)
    chk(res, said("ask Check found problems", mark) and "dialog.button 1" in lay.r,
        "Check of a damaged volume finds problems and offers Repair")
    if shots:
        qmp.screenshot(os.path.join(shots, "found.png"))
    mark = len(LOG)
    press("dialog.button 0")                 # Repair
    lay = wait(dbg, c, lambda lay: said(" repair -> ", mark) and "dialog.button 0" in lay.r)
    if shots:
        qmp.screenshot(os.path.join(shots, "repaired.png"))
    chk(res, said(" repair -> ", mark) and said(", 0 left", mark) and not said("ask Check found problems", mark),
        "Repair says that nothing is left, and does not call its own repairs problems")
    chk(res, "dialog.button 0" in lay.r and "dialog.button 1" not in lay.r, "...and offers no second Repair")
    press("dialog.button 0")
    lay = wait(dbg, c, lambda lay: "dialog.button 0" not in lay.r and "noteunmount" in lay.r)
    out = sh(dbg, "fsck /mnt/virtio0p1")
    chk(res, "fsck: clean." in out, "fsck agrees")
    press("noteunmount")
    lay = wait(dbg, c, lambda lay: "noteunmount" not in lay.r)

    # 5. A second partition in what is left, FAT32.
    press("map.seg 1")
    lay = wait(dbg, c, lambda lay: lay.state["seg"] == 1 and "size" in lay.r)
    create(64, "spare", 1)
    chk(res, apply_all(2), "Apply runs the second partition's two steps")
    lay = wait(dbg, c, lambda lay: "dialog.button 0" not in lay.r)
    out = sh(dbg, "lsblk")
    chk(res, "virtio0p1" in out and "virtio0p2" in out, "a second partition, the first kept (lsblk)")

    # 6. Format the first as FAT32, and believe it by mounting it.
    press("map.seg 0")
    lay = wait(dbg, c, lambda lay: lay.state["seg"] == 0)
    toolbar(TB_FORMAT)
    lay = wait(dbg, c, lambda lay: "dialog.button 1" in lay.r)
    press("dialog.button 1")                 # Format as FAT32
    lay = wait(dbg, c, lambda lay: "dialog.button 0" not in lay.r and "pending" in lay.r)
    chk(res, apply_all(1), "Apply runs the format")
    lay = wait(dbg, c, lambda lay: "dialog.button 0" not in lay.r)
    toolbar(TB_MOUNT)
    out = sh(dbg, "df")
    chk(res, "fat32" in out and "/mnt/virtio0p1" in out, "Format as FAT32 took: it mounts as fat32 (df)")
    toolbar(TB_MOUNT)

    # 7. A step that fails stops the rest: Format the first, Delete the
    # second, then mount the first behind Disks' back. The format must
    # fail, the delete must not run, and nothing is formatted.
    press("map.seg 0")
    lay = wait(dbg, c, lambda lay: lay.state["seg"] == 0)
    toolbar(TB_FORMAT)
    lay = wait(dbg, c, lambda lay: "dialog.button 0" in lay.r)
    press("dialog.button 0")                 # Format as tfs3
    press("map.seg 1")
    lay = wait(dbg, c, lambda lay: lay.state["seg"] == 1)
    toolbar(TB_DELETE)
    lay = wait(dbg, c, lambda lay: lay.r.get("pending.shown") == 2)
    sh(dbg, "mkdir /mnt/behind")
    sh(dbg, "mount virtio0p1 /mnt/behind")
    mark = len(LOG)
    chk(res, not apply_all(2) and said("apply step 1 -> -", mark) and not said("apply step 2", mark)
        and said("apply 0 of 2 done", mark), "the format fails on the mounted partition, and the delete is not run")
    lay = wait(dbg, c, lambda lay: said("ask Step 1 of 2 failed", mark))
    chk(res, said("ask Step 1 of 2 failed", mark), "a dialog says which step failed")
    press("dialog.button 0")                 # Close
    out = sh(dbg, "df")
    chk(res, "fat32" in out and "/mnt/behind" in out, "the first is still FAT32: nothing was formatted (df)")
    out = sh(dbg, "lsblk")
    chk(res, "virtio0p2" in out, "and the second is still there (lsblk)")
    sh(dbg, "umount /mnt/behind")
    toolbar(TB_REFRESH)
    lay = wait(dbg, c, lambda lay: True)

    # 8. Delete the second, once Undo has taken a first try back.
    press("map.seg 1")
    lay = wait(dbg, c, lambda lay: lay.state["seg"] == 1)
    if lay.r.get("pending.shown"):
        press("clearall")
        lay = wait(dbg, c, lambda lay: "pending" not in lay.r)
    mark = len(LOG)
    toolbar(TB_DELETE)
    lay = wait(dbg, c, lambda lay: "pending" in lay.r)
    toolbar(TB_UNDO)
    lay = wait(dbg, c, lambda lay: "pending" not in lay.r)
    if not chk(res, said("undo Delete", mark) and "pending" not in lay.r and "virtio0p2" in sh(dbg, "lsblk"),
               "Undo takes the queued Delete back, and nothing was deleted (lsblk)"):
        print("    disks said:", [ln for ln in LOG[-200:] if "layout" not in ln or "layout state" in ln][-40:],
              sorted(k for k in lay.r if k.startswith("toolbar")), lay.r.get("pending.shown"))
    press("map.seg 1")
    lay = wait(dbg, c, lambda lay: lay.state["seg"] == 1)
    toolbar(TB_DELETE)
    lay = wait(dbg, c, lambda lay: "pending" in lay.r)
    chk(res, apply_all(1), "Apply runs the delete")
    lay = wait(dbg, c, lambda lay: "dialog.button 0" not in lay.r)
    out = sh(dbg, "lsblk")
    chk(res, "virtio0p2" not in out and "virtio0p1" in out, "Delete removes the second and keeps the first (lsblk)")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--instance", type=int, default=None)
    ap.add_argument("--kvm", action="store_true")
    ap.add_argument("--keep", metavar="DIR", help="keep the images here")
    args = ap.parse_args()
    if args.instance is None:
        args.instance = port_guard.find_free_instance()
    tmp = args.keep or tempfile.mkdtemp(prefix="disks-")
    os.makedirs(tmp, exist_ok=True)
    try:
        return run_in(args, tmp)
    finally:
        # Two disk images a run: 43 left behind filled /tmp (8.3 GB).
        if not args.keep:
            shutil.rmtree(tmp, ignore_errors=True)


def run_in(args, tmp):
    root = os.path.join(tmp, "root.img")
    blank = os.path.join(tmp, "blank.img")
    copy_disk("disk.img", root, cwd=REPO)
    res = Results()
    ok, why = install_grub.add_boot_word(root, "root=ata0p3")
    if not chk(res, ok, f"the system disk is pinned as the root {why}"):
        return 1
    with open(blank, "wb") as f:
        f.truncate(BLANK_BYTES)

    def vm(*argv):
        r = subprocess.run([sys.executable, toolpath.tool("vm.py"), "--instance", str(args.instance),
                            "--disk", root, "--extra-disk", blank, "--extra-disk-kind", "virtio",
                            *(["--kvm"] if args.kvm else []), *argv],
                           cwd=REPO, capture_output=True, text=True, check=False, timeout=300)
        return r.stdout + r.stderr

    vm("stop")
    if not chk(res, "ready" in vm("start"), "the guest came up"):
        return 1
    print("disks_test: checks")
    try:
        qmp = QMPSession(port=port_guard.instance_qmp(args.instance))
        sock = port_guard.instance_sock(args.instance)
        enter_gui(qmp, sock)
        dbg = DebugConsole(sock)
        try:
            run(dbg, qmp, res, blank, args.keep and tmp)
        finally:
            dbg.close()
    finally:
        vm("stop")

    parts = gpt_entries(blank)
    chk(res, parts is not None, "the host reads a GPT on the once-blank disk")
    if parts is not None:
        chk(res, len(parts) == 1 and parts[0][2] == "data" and parts[0][0] == 2048 and parts[0][1] == 2048 + 204800 - 1,
            f"one entry is left -- 'data', LBA 2048, 100 MiB -- kept across two rewrites ({parts})")
    print(f"\ndisks_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print("  FAILED:", f)
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
