#!/usr/bin/env python3
"""USB: an xHCI controller, and a HID boot keyboard and mouse.

WHY THIS TOOL IS SELF-CONTROLLING, which is the thing worth knowing
before changing it. QEMU activates a keyboard handler the moment
`usb-kbd` is attached and routes host keystrokes to THAT device, so a
guest whose USB driver does not work receives nothing at all -- not from
USB, and not from the PS/2 keyboard either. Measured before any driver
code was written: with `-device qemu-xhci -device usb-kbd` on a build
with no USB support, a typed `touch /marker` left no file; without the
USB devices, the identical sequence left one.

So every keystroke assertion here is already controlled. There is no
scaffolding to add and no `i8042=off` needed: if the driver is dead,
nothing types. That is the same argument the Makefile makes for
`DISK=virtio` removing the IDE controller entirely.

THE LOAD-BEARING CHECK IS THE RING WRAP, not the first keystroke. A
driver that ignores the event ring's cycle bit, or never re-posts a
TRB, works perfectly for exactly one lap of the ring -- 256 TRBs, so
about 128 keystrokes -- and then goes permanently deaf. A test that
types a short marker cannot tell that from a working driver. Phase 2
types well past a full ring and asserts the LAST file as well as the
first.

The oracle throughout is the FILESYSTEM, read back over the serial
console, not the screen: a keystroke that worked leaves bytes on disk,
and the serial console does not care who owns the keyboard.
"""

# Boots its own guests with -device qemu-xhci, so it is in the sweep
# rather than the gate: three phases and two reboots per phase.
RUNNER = {"covers": "xHCI, and a HID keyboard and mouse, its Caps Lock light"}

import argparse
import os
import re
import socket
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import port_guard
import vm as vm_mod
from gui_debug import DebugConsole
from qmp_test import QMPSession
from harness import copy_disk, poll  # noqa: E402

REPO = toolpath.REPO

# Enough files that the endpoint's 256-TRB ring wraps more than twice.
# Each `touch rNN.txt` is 14 keystrokes, so 25 of them is 350 presses
# and 350 releases -- 700 reports against a 256-TRB ring.
WRAP_FILES = 25

# Where the text target's shell starts, and so where a typed name lands: it
# is an ordinary account's, which may not write to /.
TYPED_DIR = "/home/user"

results = []


def check(name, ok, detail=""):
    results.append((name, ok, detail))
    print(f"  {'PASS' if ok else 'FAIL'}  {name}" + (f"   [{detail}]" if detail else ""))
    return ok


class Guest:
    """One booted guest with USB attached, on a copy of disk.img."""

    def __init__(self, instance, usb, kvm=False, extra=()):
        self.instance = instance
        self.usb = usb
        self.kvm = kvm
        self.extra = list(extra)
        t = tempfile.NamedTemporaryFile(suffix=".img", delete=False)
        t.close()
        self.disk = t.name
        copy_disk(os.path.join(REPO, "disk.img"), self.disk)

    def _run(self, *args):
        cmd = [sys.executable, toolpath.tool("vm.py"),
               "--disk", self.disk, "--instance", str(self.instance),
               "--usb", self.usb] + (["--kvm"] if self.kvm else []) + self.extra + list(args)
        return subprocess.run(cmd, capture_output=True, text=True,
                              cwd=REPO).stdout

    def start(self):
        return vm_mod.started_ok(self._run("start"))

    def stop(self):
        self._run("stop")

    def cleanup(self):
        self.stop()
        try:
            os.unlink(self.disk)
        except OSError:
            pass

    def sock(self):
        return ".vm.serial" if not self.instance else f".vm.{self.instance}.serial"

    def console(self):
        return DebugConsole(os.path.join(REPO, self.sock()))

    def qmp(self):
        return QMPSession(port=4445 + self.instance)


# send_key takes a QEMU qcode, and a character that has no qcode is
# SILENTLY DROPPED -- which is how `touch /usb_one.txt` created
# `usbone.txt` and read as a dead driver. Anything not a bare lowercase
# letter or digit is spelled out here, and a shifted character goes
# through combo() rather than pretending a qcode exists for it.
QCODE = {" ": "spc", "/": "slash", ".": "dot", "-": "minus"}
SHIFTED = {"_": "minus", ":": "semicolon", "?": "slash", "~": "grave_accent"}


def type_line(qmp, text, delay=0.045):
    for ch in text:
        if ch in SHIFTED:
            qmp.combo(["shift", SHIFTED[ch]])
        elif ch in QCODE:
            qmp.send_key(QCODE[ch])
        elif ch.isalnum() and ch.islower() or ch.isdigit():
            qmp.send_key(ch)
        else:
            raise ValueError(f"type_line: no qcode for {ch!r} -- add one rather "
                             f"than letting it be dropped silently")
        time.sleep(delay)
    qmp.send_key("ret")
    time.sleep(0.9)


def ls_typed_until(d, names, timeout=15.0):
    """`sh ls` of TYPED_DIR once every name in `names` is listed, or the last listing
    when NO NEW NAME has appeared for `timeout`. Each `touch` is an ELF
    load, which under TCG lands seconds after Enter, and the wrap phase
    types 25 of them ahead of a shell still starting the first: a fixed
    deadline gave up at 13-17 files while the rest were still arriving
    (every keystroke had been decoded -- the driver's report count is
    exact). Waiting on PROGRESS keeps a stalled shell a failure and a
    slow one a pass."""
    deadline = time.monotonic() + timeout
    seen = -1
    while True:
        out = d.send(f"sh ls {TYPED_DIR}") or ""
        have = sum(1 for n in names if n in out)
        if have == len(names):
            return out
        if have > seen:
            seen = have
            deadline = time.monotonic() + timeout
        if time.monotonic() > deadline:
            return out
        time.sleep(0.5)


def phase_keyboard(instance, kvm=False):
    """The controller, the device, and a keystroke that reaches the shell."""
    print("\nphase 1: keyboard")
    g = Guest(instance, "xhci", kvm)
    try:
        # Boot 1 sets the text target, so boot 2 has a shell prompt to
        # type at rather than the desktop.
        if not g.start():
            return check("guest boots with an xHCI controller", False)
        d = g.console()
        d.send("sh config set system.default_target text")
        d.send(f"sh rm {TYPED_DIR}/usb_one.txt")
        time.sleep(0.4)
        g.stop()

        if not g.start():
            return check("guest reboots into the text target", False)
        d = g.console()
        qmp = g.qmp()
        time.sleep(2.0)

        lsdev = d.send("lsdev") or ""
        check("lsdev lists a usb-keyboard input source",
              "usb-keyboard" in lsdev)
        # EITHER WAY OF BEING INTERRUPT-DRIVEN COUNTS, and the point of
        # the check is the third state: `[polled]`, which is what a
        # controller with no usable interrupt falls back to. It reads
        # `[msi N]` on a machine whose LAPIC came up (the default now)
        # and `[irq N]` on one booted with `nomsi` or without an APIC --
        # asserting the line form alone failed the day the xHCI moved to
        # a vector, on a controller that had become MORE
        # interrupt-driven, not less.
        flat = lsdev.replace("\t", " ")
        check("the controller is interrupt-driven, not polled",
              "usb-xhci  [irq" in flat or "usb-xhci  [msi" in flat,
              next((ln.strip() for ln in flat.splitlines()
                    if "usb-xhci" in ln), "no usb-xhci line"))
        check("PS/2 is still registered beside it",
              "ps2-keyboard" in lsdev and "ps2-mouse" in lsdev)

        dump = d.send("usb") or ""
        # The VID:PID and the product string come off the wire, so they
        # are proof a control transfer round-tripped rather than proof
        # the driver can print a constant.
        check("a control transfer round-tripped (real VID:PID)",
              "0627:0001" in dump, dump.count("0627:0001") and "found" or "missing")
        check("the device's own product string was read",
              "QEMU USB Keyboard" in dump)
        # QEMU reports boot format regardless, so this asserts the
        # REQUEST was issued, which is the only observable difference.
        # EITHER protocol: the driver asks for REPORT when it understands
        # the HID descriptor and falls back to SET_PROTOCOL(boot) when it
        # does not (input_usbhid.c), so either request counts.
        log = d.send("sh dmesg") or ""
        check("SET_PROTOCOL was actually issued (report, or boot as the fallback)",
              "if 0: report protocol --" in log or
              ("set-protocol(boot) accepted" in dump and
               " 0 set-protocol(boot)" not in dump))

        # The keystroke itself. Nothing but the USB path can deliver it.
        type_line(qmp, "touch usb_one.txt")
        names = ls_typed_until(d, ["usb_one.txt"])
        check("a keystroke on the USB keyboard reaches the shell",
              "usb_one.txt" in names,
              "" if "usb_one.txt" in names else f"saw {sorted(n for n in names.split() if n.endswith('.txt'))}")

        # The descriptor dump, on a device whose class this build DOES
        # bind -- so the flag is exercised on the ordinary path and not
        # only when something has gone wrong.
        desc = d.send("sh lsusb -D") or ""
        check("lsusb -D dumps the configuration descriptor",
              "Configuration descriptor," in desc and "    0000  09 02" in desc,
              next((ln.strip() for ln in desc.splitlines()
                    if "Configuration descriptor," in ln), "no dump"))
        check("...and decodes the HID interface and its endpoint",
              "class 03 Human Interface Device" in desc and
              "interrupt IN" in desc)

        dump2 = d.send("usb") or ""
        check("reports were decoded, not merely received",
              " 0 report(s) decoded" not in dump2, dump2.split("report(s)")[0][-12:].strip())
        return True
    finally:
        g.cleanup()


def phase_ring_wrap(instance, kvm=False):
    """Type past a full ring, and assert the LAST keystroke still lands."""
    print(f"\nphase 2: ring wrap ({WRAP_FILES} files, "
          f"~{WRAP_FILES * 14 * 2} reports against a 256-TRB ring)")
    g = Guest(instance, "xhci", kvm)
    try:
        if not g.start():
            return check("guest boots for the wrap test", False)
        d = g.console()
        d.send("sh config set system.default_target text")
        for i in range(WRAP_FILES):
            d.send(f"sh rm {TYPED_DIR}/r{i:02d}.txt")
        time.sleep(0.4)
        g.stop()

        if not g.start():
            return check("guest reboots for the wrap test", False)
        d = g.console()
        qmp = g.qmp()
        time.sleep(2.0)

        # DRAIN THE SERIAL SOCKET AS WE GO, or the guest stops.
        #
        # With the text target every `touch` spawns a process, and the
        # kernel logs the spawn and the exit to COM1. Nothing else here
        # reads that socket, so its buffer fills, the guest's serial
        # write blocks, and the whole kernel stalls mid-run -- USB
        # polling included. It presents EXACTLY like a driver that dies
        # after N keystrokes: the guest recovers the instant anything
        # reads the socket, so a dump taken afterwards looks healthy and
        # reports "0 pending".
        #
        # Measured: without this, 5 of 25 files; with it, all 25. The
        # driver was never the variable.
        for i in range(WRAP_FILES):
            type_line(qmp, f"touch r{i:02d}.txt", delay=0.035)
            if i % 3 == 2:
                d.send("")      # cheap: a bare newline, read to the prompt

        names = ls_typed_until(d, [f"r{i:02d}.txt" for i in range(WRAP_FILES)])
        missing = [i for i in range(WRAP_FILES) if f"r{i:02d}.txt" not in names]
        if missing:
            print("    saw:", sorted(n for n in names.split() if n.startswith("r") and n.endswith(".txt")))
            print("    listing bytes:", len(names))

        # Asserting the FIRST file only would pass with a dead cycle
        # bit, because the ring does not wrap until well into the run.
        check("the first file was created", 0 not in missing)
        check("THE LAST file was created (the ring wrapped and kept working)",
              (WRAP_FILES - 1) not in missing,
              f"r{WRAP_FILES - 1:02d}.txt")
        check("every file in between was created too",
              not missing, f"missing {missing}" if missing else "all present")

        dump = d.send("usb") or ""
        if missing:
            print("    driver state after the stall:")
            for line in dump.splitlines():
                print("     ", line)
        check("the guest is still answering after the wrap", bool(dump.strip()))
        return True
    finally:
        g.cleanup()


def phase_mouse(instance, kvm=False):
    """The pointer moves, and it moves the right way."""
    print("\nphase 3: mouse")
    g = Guest(instance, "xhci+mouse", kvm)
    try:
        if not g.start():
            return check("guest boots with a usb-mouse", False)
        d = g.console()
        qmp = g.qmp()
        time.sleep(2.5)

        lsdev = d.send("lsdev") or ""
        check("lsdev lists a usb-mouse input source", "usb-mouse" in lsdev)
        dump = d.send("usb") or ""
        check("the mouse enumerated as HID boot mouse (class 3/1/2)",
              "class 3/1/2" in dump)

        def cursor():
            st = d.send("gui state") or ""
            for line in st.splitlines():
                if "cursor" in line:
                    nums = [int(t) for t in line.replace("(", " ").replace(")", " ")
                            .replace(",", " ").split() if t.lstrip("-").isdigit()]
                    if len(nums) >= 2:
                        return nums[0], nums[1]
            return None

        start = cursor()
        if start is None:
            return check("the desktop reports a cursor position", False)

        # QEMU hands pointer events to the USB mouse once our driver has
        # polled that endpoint, so these rel events travel the USB path.
        for _ in range(12):
            qmp.move_rel(10, 8)
            time.sleep(0.05)
        time.sleep(0.6)
        moved = cursor()
        check("the pointer moved", moved is not None and moved != start,
              f"{start} -> {moved}")
        if moved and start:
            # Down in the report must be down on screen. The opposite
            # sign shipped once and a KTEST caught it; this is the same
            # property end to end, through the real device.
            check("a downward report moved the pointer DOWN the screen",
                  moved[1] > start[1], f"y {start[1]} -> {moved[1]}")
            check("a rightward report moved the pointer RIGHT",
                  moved[0] > start[0], f"x {start[0]} -> {moved[0]}")
        return True
    finally:
        g.cleanup()


def input_sources(lsdev_text):
    """Just the `Input sources` section of an lsdev capture.

    The capture carries kernel log lines too, and after an unplug one of
    them IS `input: usb-mouse unregistered` -- so a whole-capture
    substring check reports the source still present at the exact moment
    it was removed. The forbidden-substring-must-be-scoped rule, again.
    """
    lines, taking = [], False
    for ln in (lsdev_text or "").splitlines():
        if ln.startswith("Input sources"):
            taking = True
            continue
        if taking:
            if not ln.startswith(" "):
                break
            lines.append(ln)
    return "\n".join(lines)


def phase_hotplug(instance, kvm=False):
    """A mouse plugged in AFTER boot works, and unplugging it cleans up.

    The port scan used to run exactly once, so this phase is the whole
    hot-plug feature's test: device_add on a RUNNING guest is the only
    headless stand-in for a human plugging a mouse into a laptop.
    """
    print("\nphase 4: hot-plug")
    g = Guest(instance, "xhci", kvm)
    try:
        if not g.start():
            return check("guest boots for the hot-plug test", False)
        d = g.console()
        qmp = g.qmp()
        time.sleep(2.0)

        srcs = input_sources(d.send("lsdev"))
        check("no usb-mouse before the plug (the control)",
              "usb-mouse" not in srcs)

        qmp.device_add("usb-mouse", "hotmouse", bus="xhci.0")
        time.sleep(2.5)          # deferred work runs at idle; generous

        srcs = input_sources(d.send("lsdev"))
        check("a mouse plugged in AFTER boot registers", "usb-mouse" in srcs)
        dump = d.send("usb") or ""
        check("the hot-plugged mouse enumerated (class 3/1/2)",
              "class 3/1/2" in dump)

        # It must WORK, not just enumerate: move the pointer through it.
        d.send("gui")
        time.sleep(2.5)
        def cursor():
            st = d.send("gui state") or ""
            for line in st.splitlines():
                if "cursor" in line:
                    nums = [int(t) for t in line.replace("(", " ").replace(")", " ")
                            .replace(",", " ").split() if t.lstrip("-").isdigit()]
                    if len(nums) >= 2:
                        return nums[0], nums[1]
            return None
        start = cursor()
        for _ in range(10):
            qmp.move_rel(9, 7)
            time.sleep(0.05)
        time.sleep(0.6)
        moved = cursor()
        check("the hot-plugged mouse moves the pointer",
              start is not None and moved is not None and moved != start,
              f"{start} -> {moved}")

        qmp.device_del("hotmouse")
        time.sleep(2.5)
        srcs = input_sources(d.send("lsdev"))
        check("unplugging unregisters the input source",
              "usb-mouse" not in srcs)
        dump = d.send("usb") or ""
        check("the guest is still answering after the unplug", bool(dump.strip()))
        check("the detached device left the table",
              "class 3/1/2" not in dump)
        return True
    finally:
        g.cleanup()


NET_REPLUGS = 8
NET_SETTLED = 4   # one-off allocations land in the first few plugs, up to 27 frames of them


def phase_net_replug(instance, kvm=False):
    """A USB NIC plugged and unplugged over and over gives its memory back.

    QEMU's usb-net offers RNDIS FIRST and CDC-ECM second, so binding at
    all proves the configuration picker passes over RNDIS. The oracle is
    the frame allocator's free count after each unplug: the driver's
    DMA buffers (four frames for ECM) leaked on every detach until they
    were released after Disable Slot, so a leak shows as a staircase.
    """
    print("\nphase 7: USB NIC replug")
    g = Guest(instance, "xhci", kvm)
    try:
        if not g.start():
            return check("guest boots for the NIC replug test", False)
        d = g.console()
        qmp = g.qmp()
        qmp._cmd({"execute": "netdev_add", "arguments": {"type": "user", "id": "un0"}})

        def free_frames():
            m = re.search(r"free:\s+(\d+)", d.send("sh meminfo") or "")
            return int(m.group(1)) if m else None

        frees = []
        ifaces = ""
        for n in range(NET_REPLUGS + 1):
            qmp.device_add("usb-net", "hotnet", bus="xhci.0", netdev="un0")
            time.sleep(3.0)      # deferred work runs at idle; generous
            if n == 0:
                ifaces = d.send("sh lsusb -v") or ""
            qmp.device_del("hotnet")
            time.sleep(3.0)
            frees.append(free_frames())

        log = d.send("sh dmesg") or ""
        binds = log.count("bound as cdc-ecm")
        check("QEMU's usb-net bound as CDC-ECM on every plug (RNDIS passed over)",
              binds == NET_REPLUGS + 1, f"{binds} of {NET_REPLUGS + 1}")
        # A DRIVER BINDS AN INTERFACE: the ECM control interface is
        # offered to cdc-ecm, and its data interface is CLAIMED with it
        # rather than left looking driverless.
        check("the control interface is bound to cdc-ecm",
              re.search(r"Interface 0 +class 02 subclass 06 .*cdc-ecm", ifaces) is not None)
        check("...and its data interface claimed with it",
              re.search(r"class 0a subclass 00 protocol 00 +cdc-ecm \(claimed", ifaces) is not None,
              ifaces[-300:])
        check("every plug was detached again",
              log.count("RNDIS/QEMU USB Network Device\" detached") == NET_REPLUGS + 1)
        # Past the one-off allocations a leak of even one buffer set per
        # replug is a staircase, 4 frames a step.
        ok = None not in frees and frees[NET_SETTLED] - frees[-1] <= 2
        check("replugging the NIC does not leak frames",
              ok, f"free after each unplug: {frees}")
        return True
    finally:
        g.cleanup()


def phase_netd(instance, kvm=False):
    """netd follows USB NICs that come and go: a named card gets its name
    back after a replug, and a fifth distinct card is still leased.

    Each card is QEMU's usb-net on its OWN user-mode network (10.0.5.0/24),
    so its lease cannot be confused with the e1000's 10.0.2.x. Two faults
    this catches: a renamed card replugged came back under the kernel's
    own name while netd went on leasing the old one, and netd's table of
    four cards filled with ones long unplugged and refused every newcomer.
    """
    print("\nphase 8: netd and USB NICs that come and go")
    g = Guest(instance, "xhci", kvm)
    conf = None
    try:
        if not g.start():
            return check("guest boots for the netd test", False)
        # BEFORE the console is opened: `vm.py put` drives the guest's
        # serial console itself, and a second connection is refused.
        t = tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False)
        t.write("52:54:00:aa:00:01 = lab0\n")
        t.close()
        conf = t.name
        g._run("put", conf, "/etc/net.conf")
        d = g.console()
        qmp = g.qmp()
        qmp._cmd({"execute": "netdev_add", "arguments": {
            "type": "user", "id": "un0", "net": "10.0.5.0/24"}})
        if not check("the naming rule reached the guest",
                     "lab0" in (d.send("sh cat /etc/net.conf") or "")):
            return False

        def leased(name_or_mac, timeout=40.0):
            """The card's netctl block once it holds a 10.0.5.x address."""
            end = time.time() + timeout
            while time.time() < end:
                out = d.send("sh netctl") or ""
                blocks = re.split(r"\n(?=\S)", out)
                for b in blocks:
                    if name_or_mac in b and "inet 10.0.5." in b:
                        return b
                time.sleep(2.0)
            return None

        def plug(mac):
            qmp.device_add("usb-net", "hotnet", bus="xhci.0", netdev="un0", mac=mac)

        def unplug():
            qmp.device_del("hotnet")
            time.sleep(3.0)

        plug("52:54:00:aa:00:01")
        b = leased("lab0")
        check("a card a rule names comes up under that name, leased", b is not None,
              (d.send("sh netctl") or "")[-400:] if b is None else "")
        unplug()
        # Back at once -- quicker than netd's pass, so it never sees the
        # card gone and has to recognise the kernel's name for it.
        plug("52:54:00:aa:00:01")
        b = leased("lab0")
        check("replugged, it gets its name back and a lease", b is not None,
              (d.send("sh netctl") or "")[-300:] if b is None else "")
        unplug()

        got = 0
        for n in range(2, 7):
            mac = f"52:54:00:aa:00:0{n}"
            plug(mac)
            if leased(mac):
                got += 1
            unplug()
        check("five more cards in turn are each leased (netd's table recycles)",
              got == 5, f"{got} of 5")
        return True
    finally:
        if conf:
            try:
                os.unlink(conf)
            except OSError:
                pass
        g.cleanup()


def phase_hub(instance, kvm=False):
    """A keyboard and mouse BEHIND A HUB both work -- the route-string path.

    QEMU's usb-hub is a USB 1.1 full-speed hub, so this exercises hub
    enumeration, per-port power/reset and route strings; what it cannot
    reach is the TT path (low/full behind a HIGH-speed hub), which only
    real hardware presents.
    """
    print("\nphase 5: hub")
    g = Guest(instance, "xhci+hub", kvm)
    try:
        if not g.start():
            return check("guest boots with a hub topology", False)
        d = g.console()
        d.send("sh config set system.default_target text")
        d.send("sh rm /hub_one.txt")
        time.sleep(0.4)
        g.stop()

        if not g.start():
            return check("guest reboots into the text target", False)
        d = g.console()
        qmp = g.qmp()
        time.sleep(2.5)

        dump = d.send("usb") or ""
        check("the hub enumerated (class 9)", "class 9/" in dump)
        check("the keyboard behind the hub enumerated (class 3/1/1)",
              "class 3/1/1" in dump)
        check("the mouse behind the hub enumerated (class 3/1/2)",
              "class 3/1/2" in dump)
        lsdev = d.send("lsdev") or ""
        check("both hub children registered as input sources",
              "usb-keyboard" in lsdev and "usb-mouse" in lsdev)

        # A keystroke THROUGH the hub: only the routed path can deliver
        # it, since QEMU gives the usb-kbd the keyboard the moment it is
        # attached (the tool's self-controlling property, unchanged).
        type_line(qmp, "touch hub_one.txt")
        names = ls_typed_until(d, ["hub_one.txt"])
        check("a keystroke through the hub reaches the shell",
              "hub_one.txt" in names)
        return True
    finally:
        g.cleanup()


def phase_wide(instance, kvm=False):
    """A controller with more than 16 ports, the keyboard on port 20.

    A Kaby Lake desktop's xHCI has 22 ports with its SuperSpeed half at
    17..22, and XHCI_MAX_PORTS was 16: nothing above it was ever scanned,
    so a USB 3 device there could never be seen. QEMU numbers the USB3
    ports first, so `--usb xhci+wide` (fifteen of each) puts its USB2
    ports at 16..30 and the keyboard on 20.
    """
    import re
    print("\nphase 6: a port above 16")
    g = Guest(instance, "xhci+wide", kvm)
    try:
        if not g.start():
            return check("guest boots with a 30-port xHCI", False)
        d = g.console()
        log = ""
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline and "bound as usb-keyboard" not in log:
            time.sleep(0.5)
            log = d.send("sh dmesg") or ""
        m = re.search(r"usb: port (\d+): connected", log)
        check("the keyboard is seen on a port above 16",
              bool(m) and int(m.group(1)) > 16, m.group(0) if m else "no port connected")
        check("...and bound", "bound as usb-keyboard" in log)
        check("no port was left undriven", "are ignored" not in log)
        return True
    finally:
        g.cleanup()


class LedWatch:
    """The lock lights as QEMU has them: its VNC server tells a client that
    asks for the LED-state pseudo-encoding (-261) each time a keyboard is
    sent new ones. The DEVICE's own state, so nothing the driver says about
    itself is taken for it. Caps Lock is bit 2."""

    def __init__(self, port):
        self.s = socket.create_connection(("127.0.0.1", port), timeout=10)
        self._take(12)
        self.s.sendall(b"RFB 003.008\n")
        self._take(self._take(1)[0])
        self.s.sendall(b"\x01")                      # security: none
        assert self._take(4) == b"\0\0\0\0", "the VNC server refused"
        self.s.sendall(b"\x01")                      # shared
        head = self._take(24)
        self._take(struct.unpack(">I", head[20:])[0])
        self.s.sendall(struct.pack(">BxHi", 2, 1, -261))

    def _take(self, n):
        b = b""
        while len(b) < n:
            got = self.s.recv(n - len(b))
            if not got:
                raise EOFError("the VNC server closed")
            b += got
        return b

    def wait(self, caps, timeout=10.0):
        """The next state whose Caps bit is `caps`, or None."""
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            self.s.settimeout(max(0.05, end - time.monotonic()))
            try:
                # No frame is ever asked for, so an update is one LED rectangle.
                kind, _, n, _, _, _, _, enc = struct.unpack(">BBHHHHHi", self._take(16))
                led = self._take(1)[0]
            except socket.timeout:
                return None
            assert (kind, n, enc) == (0, 1, -261), (kind, n, enc)
            if bool(led & 4) == caps:
                return led
        return None


def phase_lights(instance, kvm=False):
    """A USB keyboard's Caps Lock light follows the key, and a keyboard
    plugged in while it is on is lit too.

    NO PS/2 CONTROLLER in this guest (i8042=off): QEMU keeps one set of
    lights for every keyboard, so the PS/2 driver's own would pass for
    these.
    """
    print("\nphase 10: the Caps Lock light")
    g = Guest(instance, "xhci", kvm, extra=["--machine", "pc,i8042=off"])
    try:
        if not g.start():
            return check("guest boots with a USB keyboard and no PS/2", False)
        d, qmp = g.console(), g.qmp()
        leds = LedWatch(5900 + vm_mod.VNC_DISPLAY + g.instance)

        def locks():
            return ((d.send("sh config get input.locks") or "").split() or ["?"])[0]

        check("Caps Lock starts off", locks() == "0", locks())
        qmp.send_key("caps_lock")
        on = leds.wait(True)
        check("Caps Lock lights the USB keyboard", on is not None, f"lights {on}")
        check("...and the kernel reports it on", locks() == "4", locks())
        qmp.send_key("caps_lock")
        off = leds.wait(False)
        check("pressed again, the light goes out", off is not None, f"lights {off}")
        check("...and the kernel reports it off", locks() == "0", locks())

        # A KEYBOARD PLUGGED IN WHILE IT IS ON. QEMU's one set of lights
        # cannot show this (the first keyboard has lit them already), so the
        # driver's line per keyboard is read: what it sent, and no refusal.
        qmp.send_key("caps_lock")
        check("on again", leds.wait(True) is not None)
        qmp.device_add("usb-kbd", "kbd2", bus="xhci.0")
        def lights():
            return re.findall(r"usb-keyboard .*lights (\S+.*?)\s*$", d.send("usb") or "", re.M)
        poll(lambda: lights() == ["0x4", "0x4"] or None, 15, 0.3)
        check("a keyboard plugged in while Caps Lock is on is lit too", lights() == ["0x4", "0x4"], str(lights()))
        log = d.send("sh dmesg") or ""
        check("no keyboard refused its lights, and no lock was taken in the wrong context",
              "refused its lock lights" not in log and "atomic context" not in log,
              next((ln for ln in log.splitlines() if "refused its" in ln or "atomic context" in ln), ""))
        return True
    finally:
        g.cleanup()


def phase_asked(instance, kvm=False):
    """Three claimed devices asked for their descriptors at once.

    /tests/usbctl_test has a thread per device; one is never handed
    another's answer, and none is given up on. The stall that broke this on
    the ASUS is too short to hit in QEMU, so this guards the plumbing.
    """
    print("\nphase 9: several devices asked at once")
    g = Guest(instance, "xhci+crowd", kvm)
    try:
        if not g.start():
            return check("guest boots with a crowd of USB devices", False)
        out = g.console().send("sh run /tests/usbctl_test --hid", timeout=120) or ""
        check("each device's answers are its own, and none is given up on",
              "usbctl_test: all checks passed" in out, out[-300:])
        return True
    finally:
        g.cleanup()


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--instance", default="auto")
    ap.add_argument("--phase", choices=("all", "keyboard", "wrap", "mouse",
                                        "hotplug", "hub", "wide", "netreplug", "netd", "asked", "lights"),
                    default="all")
    # The INTx storm class this driver's acknowledge path guards against
    # is INVISIBLE under TCG -- virtio-input's version of it hung 3 boots
    # in 3 under KVM and 0 in 3 without. A green TCG run says nothing
    # about it, so this is not optional before believing the driver.
    ap.add_argument("--kvm", action="store_true",
                    help="run with KVM; required to exercise the interrupt "
                         "timing this driver's ack path guards against")
    args = ap.parse_args()

    if args.instance == "auto":
        n = port_guard.find_free_instance()
        if n is None:
            print("usb_test: no free VM slot")
            return 2
        args.instance = n
        print(f"usb_test: slot {args.instance} (QMP {4445 + args.instance})")
    inst = int(args.instance)

    if not os.path.exists(os.path.join(REPO, "disk.img")):
        print("usb_test: no disk.img -- run `make iso` first")
        return 2

    if args.phase in ("all", "keyboard"):
        phase_keyboard(inst, args.kvm)
    if args.phase in ("all", "wrap"):
        phase_ring_wrap(inst, args.kvm)
    if args.phase in ("all", "mouse"):
        phase_mouse(inst, args.kvm)
    if args.phase in ("all", "hotplug"):
        phase_hotplug(inst, args.kvm)
    if args.phase in ("all", "hub"):
        phase_hub(inst, args.kvm)
    if args.phase in ("all", "wide"):
        phase_wide(inst, args.kvm)
    if args.phase in ("all", "netreplug"):
        phase_net_replug(inst, args.kvm)
    if args.phase in ("all", "netd"):
        phase_netd(inst, args.kvm)
    if args.phase in ("all", "asked"):
        phase_asked(inst, args.kvm)
    if args.phase in ("all", "lights"):
        phase_lights(inst, args.kvm)

    failed = [n for n, ok, _ in results if not ok]
    print(f"\nusb_test: {len(results) - len(failed)}/{len(results)} checks passed")
    if failed:
        print("usb_test: FAILED")
        for n in failed:
            print(f"  - {n}")
        return 1
    print("usb_test: PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
