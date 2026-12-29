#!/usr/bin/env python3
"""The desktop comes up when the framebuffer is above 4 GiB.

UEFI may hand GRUB a video card's memory anywhere, and no QEMU adapter
puts its own above 4 GiB. So the guest is stopped at the kernel's first
instruction and the framebuffer address in GRUB's Multiboot2 tag is
rewritten to a memory module the firmware's map does not list: mapped,
nobody else's, and a file here, so the PIXELS are read back from it.

Three guests, side by side, each on saunaos.iso and a copy of disk.img (not
the live ISO: GRUB can take minutes to unpack its image under UEFI):

  high     the tag moved to the module: the desktop must be drawn there.
           A kernel that uses the address as a pointer resets at the first
           pixel, before there is an IDT to say so.
  control  the tag rewritten with the address it had: the desktop comes
           up and the module stays empty -- the harness itself is harmless
           and the pixels above are not something else's.
  card     the tag moved into a PCI card's 64-bit memory BAR (ivshmem's),
           which the firmware puts above 4 GiB: that card must be marked
           as the display driver's, or SYS_DEV_CLAIM would hand it out.

Needs KVM, OVMF and gdb; SKIPS (77) without them.

    python3 tools/tests/sweep/high_framebuffer_test.py [--instance N]
"""

RUNNER = {"covers": "a framebuffer above 4 GiB, by its pixels"}

import argparse
import gzip
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
REPO = os.path.dirname(toolpath.TOOLS)

import ovmf  # noqa: E402
from harness import Results, copy_disk  # noqa: E402

TOOL = "high_framebuffer_test"
ISO = os.path.join(REPO, "saunaos.iso")
KERNEL = os.path.join(REPO, "iso/kernel.bin")
MODULE_BYTES = 128 << 20
DESKTOP_UP = b"is the desktop's"
BOOT_LIMIT = 90

# Runs inside gdb. FB_MODE says which address to write back.
GDB_SCRIPT = r"""
import gdb, os, re, struct
gdb.execute('set pagination off')
gdb.execute('set architecture i386:x86-64')
gdb.execute('target remote :' + os.environ['FB_PORT'])
gdb.execute('hbreak *' + os.environ['FB_ENTRY'])
gdb.execute('continue')
inf = gdb.selected_inferior()
rd = lambda a, n: bytes(inf.read_memory(a, n))
info = int(gdb.parse_and_eval('$rbx')) & 0xffffffff
mod = int(re.search(r'addr: (0x[0-9a-f]+)',
                    gdb.execute('monitor info memory-devices', to_string=True) + 'addr: 0x0').group(1), 16)
bar = 0
if os.environ['FB_MODE'] == 'card':
    # Slot 0x10's config space through the port pair. The firmware gave it
    # an address but, having no driver for it, left memory decoding off.
    def cfg(reg, value=None):
        gdb.execute('monitor o/w 0xcf8 %#x' % (0x80000000 | 0x10 << 11 | reg), to_string=True)
        if value is not None:
            return gdb.execute('monitor o/w 0xcfc %#x' % value, to_string=True)
        return int(gdb.execute('monitor i/w 0xcfc', to_string=True).split('=')[1], 16)
    bar = cfg(0x18) & ~0xf | cfg(0x1c) << 32
    cfg(0x04, cfg(0x04) & 0xffff | 2)
end = info + struct.unpack('<I', rd(info, 4))[0]
p = info + 8
while p < end:
    kind, size = struct.unpack('<II', rd(p, 8))
    if kind == 0:
        break
    if kind == 8:
        addr, pitch, w, h = struct.unpack('<QIII', rd(p + 8, 20))
        new = {'high': mod, 'card': bar}.get(os.environ['FB_MODE'], addr)
        inf.write_memory(p + 8, struct.pack('<Q', new))
        print('FB %#x %d %d %d' % (new, pitch, w, h))
    p += (size + 7) & ~7
gdb.execute('delete')
gdb.execute('detach')
"""


def entry_point():
    data = open(KERNEL, "rb").read()
    if data[:2] == b"\x1f\x8b":
        data = gzip.decompress(data)
    return struct.unpack_from("<I" if data[4] == 1 else "<Q", data, 24)[0]


class Guest:
    def __init__(self, tmp, mode, port):
        self.mode, self.port = mode, port
        self.dir = os.path.join(tmp, mode)
        os.mkdir(self.dir)
        self.log = os.path.join(self.dir, "serial.log")
        self.module = os.path.join(self.dir, "module")
        with open(self.module, "wb") as f:
            f.truncate(MODULE_BYTES)
        disk = os.path.join(self.dir, "disk.img")
        copy_disk(os.path.join(REPO, "disk.img"), disk)
        self.qemu = subprocess.Popen(
            ["qemu-system-x86_64", "-enable-kvm", "-cpu", "host", "-smp", "2",
             "-machine", "q35", "-m", "6G,slots=2,maxmem=12G",
             "-object", f"memory-backend-file,id=m,size={MODULE_BYTES},mem-path={self.module},share=on",
             "-device", "ivshmem-plain,memdev=m,addr=0x10" if mode == "card" else "pc-dimm,memdev=m",
             "-vga", "none", "-device", "ramfb",     # no driver here: vesafb on GOP's
             "-drive", f"file={disk},format=raw,if=none,id=d", "-device", "virtio-blk-pci,drive=d",
             "-cdrom", ISO, "-boot", "d", "-net", "none", "-display", "none", "-monitor", "none",
             "-no-reboot", "-serial", f"file:{self.log}", "-gdb", f"tcp:127.0.0.1:{port}",
             *ovmf.qemu_args(os.path.join(self.dir, "vars.fd"))],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        script = os.path.join(self.dir, "fb.py")
        with open(script, "w") as f:
            f.write(GDB_SCRIPT)
        env = dict(os.environ, FB_MODE=mode, FB_PORT=str(port), FB_ENTRY=hex(entry_point()))
        # QEMU opens its gdb port before it runs the guest, but not at once.
        # /proc/net/tcp rather than a connect(): the stub takes one client.
        want, end = f":{port:04X} 00000000:0000 0A", time.monotonic() + 20
        while want not in open("/proc/net/tcp").read() and time.monotonic() < end:
            time.sleep(0.02)  # sleep-ok: the poll's own interval
        self.gdb = subprocess.Popen(["gdb", "-nx", "-batch", "-x", script], env=env,
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

    def finish(self):
        """(what gdb wrote, did the desktop come up, did the guest reset)"""
        try:
            said = self.gdb.communicate(timeout=BOOT_LIMIT)[0]
        except subprocess.TimeoutExpired:
            self.gdb.kill()
            said = self.gdb.communicate()[0]
        up, end = False, time.monotonic() + BOOT_LIMIT
        while time.monotonic() < end and not up and self.qemu.poll() is None:
            up = os.path.exists(self.log) and DESKTOP_UP in open(self.log, "rb").read()
            time.sleep(0.25)  # sleep-ok: the poll's own interval
        reset = self.qemu.poll() is not None      # -no-reboot: a reset ends QEMU
        return said, up, reset

    def colours(self, pitch, w, h):
        """Distinct pixels in the module, once two reads agree on them."""
        last = None
        for _ in range(40):
            with open(self.module, "rb") as f:
                data = f.read(pitch * h)
            if data == last:
                break
            last = data
            time.sleep(0.5)  # sleep-ok: two reads apart are the check
        return len({data[y * pitch + x * 4:y * pitch + x * 4 + 3]
                    for y in range(0, h, 2) for x in range(0, w, 2)})

    def stop(self):
        for p in (self.gdb, self.qemu):
            if p.poll() is None:
                p.kill()
            p.wait()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--instance", type=int, default=0)
    inst = ap.parse_args().instance
    r = Results()
    for ok, why in ((ovmf.firmware(), ovmf.NOT_FOUND), (shutil.which("gdb"), "no gdb"),
                    (os.access("/dev/kvm", os.W_OK), "no KVM"),
                    (os.path.exists(ISO) and os.path.exists(KERNEL), "no saunaos.iso -- run `make iso`")):
        if not ok:
            r.skip("a framebuffer above 4 GiB", why)
            return r.finish(TOOL)

    tmp = tempfile.mkdtemp(prefix=f"{TOOL}_")
    guests = []
    try:
        for i, mode in enumerate(("high", "control", "card")):
            guests.append(Guest(tmp, mode, 4700 + inst * 3 + i))
        for g in guests:
            said, up, reset = g.finish()
            m = re.search(r"^FB (0x[0-9a-f]+) (\d+) (\d+) (\d+)", said, re.M)
            if not r.check(f"{g.mode}: the framebuffer tag was rewritten", m is not None, "" if m else said[-300:]):
                continue
            addr, pitch, w, h = int(m[1], 16), int(m[2]), int(m[3]), int(m[4])
            r.check(f"{g.mode}: the address is {'below' if g.mode == 'control' else 'above'} 4 GiB",
                    (addr >= 1 << 32) == (g.mode != "control"), hex(addr))
            tail = open(g.log, "rb").read()[-300:].decode("latin-1") if os.path.exists(g.log) else ""
            r.check(f"{g.mode}: the machine does not reset", not reset, tail if reset else "")
            r.check(f"{g.mode}: the desktop comes up", up, "" if up else tail)
            n = g.colours(pitch, w, h)
            if g.mode == "card":
                log = open(g.log, "rb").read().decode("latin-1")
                r.check("card: the card is marked as the display driver's",
                        "1af4:1110 is vesafb's" in log,
                        "\n".join(l for l in log.splitlines() if "display:" in l)[:400])
            if g.mode != "control":
                r.check(f"{g.mode}: the desktop is drawn there", n > 500, f"{n} colours")
            else:
                r.check("control: nothing is drawn there", n == 1, f"{n} colours")
        return r.finish(TOOL)
    finally:
        for g in guests:
            g.stop()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
