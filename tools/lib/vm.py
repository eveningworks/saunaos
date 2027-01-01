#!/usr/bin/env python3
"""Manage a headless SaunaOS VM and talk to it in TEXT.

This exists because driving SaunaOS for verification used to mean: write
a `qemu-system-x86_64 ... -daemonize -pidfile` line by hand, sleep, open
a QMP session, emulate keystrokes one qcode at a time, screenshot, and
read the PNG with your eyes. That works, but it depends on the guest's
keyboard layout (a Swedish layout turns `write_test` into `write?test`),
drops keys under load, and produces a picture rather than an assertion.

With `sh` on the serial debug console (kernel/core/debug_console.c),
shell output comes back as text on a socket, so a check is
`assert "PASSED" in out` instead of a screenshot to squint at.

    python3 tools/lib/vm.py start            # boot and wait until ready
    python3 tools/lib/vm.py exec "ls /bin" "df"
    python3 tools/lib/vm.py shot out.png     # still there when you want pixels
    python3 tools/lib/vm.py status
    python3 tools/lib/vm.py stop

    python3 tools/lib/vm.py run "fsck"       # start, exec, stop -- one shot

Safety: this only ever kills a QEMU whose PID it wrote to its own
pidfile (.vm.pid), so an interactive `make run` window is never at risk
-- the mistake CLAUDE.md warns about with `pkill -f qemu-system-x86_64`.

Several VMs can run at once, each in its own slot:

    python3 tools/lib/vm.py --instance 2 --disk /tmp/b.img start
    python3 tools/lib/vm.py --instance 2 exec "df"

`--instance N` derives the pidfile, serial socket, QMP port and VNC
display from N (see _apply_instance), so slot 2 can never stop slot 0's
VM or connect to its console. Slot 0 is the default and is unchanged.

GUI/rendering work still needs tools/lib/qmp_test.py: a text transcript says
nothing about whether a button is drawn in the right place.
"""

import argparse
import codecs
import os
import re
import socket
import subprocess
import sys
import time
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import install_grub
import ovmf
import iso_guard
import kcover
import port_guard

PIDFILE = ".vm.pid"
SERIAL_SOCK = ".vm.serial"   # COM2: the debug console
LOG_SOCK = ".vm.log"         # COM1: the kernel log alone
KDB_SOCK = ".vm.kdb"         # COM3, with --kdebug: the kernel debugger (kdebug=ttyS2)
QMP_PORT = 4445
VNC_DISPLAY = 5
# The host port `put` reaches the guest's tftpd on, derived per slot like
# everything else. SLIRP is a NAT, so a file only travels INTO a guest
# through a forward -- see cmd_put().
TFTP_PORT = 6969
KDB_NET_PORT = 51000   # + the slot: the host UDP port onto the debugger NIC's 50000
PROMPT = "dbg> "


def _instance_arg(v):
    """`--instance N`, or `auto` to take the lowest free slot."""
    if v == "auto":
        return "auto"
    return int(v)


def _apply_instance(args):
    """Derive every per-VM resource from one slot number.

    Several VMs can run side by side (tools/runners/gui_regress.py runs the GUI
    test tools in parallel, one slot each), and each needs its own
    pidfile, serial socket, QMP port and VNC display. Deriving all four
    from a single `--instance N` keeps them from being mixed up: slot 3
    is always `.vm.3.pid`/`.vm.3.serial`/port 4448/display :8, so a
    failing parallel run can be re-driven by hand with the same numbers.

    Derived rather than allocated, by default, for two reasons: a probe
    has a bind/close race, and a port that differs on every run makes a
    failure harder to reproduce than it needs to be.

    `--instance auto` opts into picking the lowest FREE slot, and
    answers the second objection by PRINTING the number it chose, so a
    failure is replayed with `--instance <that number>`. It does not
    answer the first -- see port_guard.find_free_instance(), which is
    explicitly not a lock -- which is why assert_ports_free() still runs
    at the launch itself. Reach for it when something else may already
    be running (a gui_regress.py in another terminal); leave it alone
    for a plain interactive session.

    Slot 0 keeps the original, unsuffixed names and the original port,
    so every existing caller and every test tool's default still works
    untouched.
    """
    global PIDFILE, SERIAL_SOCK, LOG_SOCK, KDB_SOCK
    n = getattr(args, "instance", 0) or 0
    if n == "auto":
        n = port_guard.find_free_instance()
        if n is None:
            print("vm: no free slot -- 16 guests are already running?", file=sys.stderr)
            raise SystemExit(2)
        print(f"vm: instance {n} (QMP {QMP_PORT + n}) -- re-run with "
              f"--instance {n} to reach this guest")
    n = int(n)
    args.instance = n
    if n:
        PIDFILE = f".vm.{n}.pid"
        SERIAL_SOCK = f".vm.{n}.serial"
        LOG_SOCK = f".vm.{n}.log"
        KDB_SOCK = f".vm.{n}.kdb"
    if getattr(args, "qmp_port", None) is None:
        args.qmp_port = QMP_PORT + n
    if getattr(args, "vnc", None) is None:
        args.vnc = VNC_DISPLAY + n
    if getattr(args, "tftp_port", None) is None:
        args.tftp_port = TFTP_PORT + n
    args.kdb_net_port = KDB_NET_PORT + n


def _running(pid):
    try:
        os.kill(pid, 0)
        return True
    except OSError:
        return False


def _read_pid():
    if not os.path.exists(PIDFILE):
        return None
    try:
        pid = int(open(PIDFILE).read().strip())
    except (ValueError, OSError):
        return None
    if not _running(pid):
        # Stale pidfile from a VM that died or was killed elsewhere.
        # Clearing it here is what stops the next `start` failing with
        # QEMU's "cannot create PID file: Cannot lock pid file".
        os.unlink(PIDFILE)
        return None
    return pid


# The one line every caller uses to decide whether `start` worked.
#
# **`"ready" in output` IS WRONG, AND IT LOOKS RIGHT.** The failure
# message for a slot that is already taken is "vm: already running", and
# "al-ready" CONTAINS "ready" -- so the obvious test passes on the one
# output that means the opposite, and a tool then talks to somebody
# else's guest (or to a serial socket that is not there) for reasons that
# surface much later and point somewhere else. Eight tools here carried
# that test; this exists so there is one place to be right.
#
# Takes the combined stdout+stderr of a `vm.py ... start`, since that is
# what a subprocess caller has.
def _disk_format(path):
    """`qcow2` for a .qcow2 boot disk -- the only kind QEMU can hold a saved
    machine in (`savevm`) -- and raw for everything else."""
    return "qcow2" if path.endswith(".qcow2") else "raw"


def _rpm(args, name):
    """IDENTIFY word 217 of an ahci disk: 1 does not spin, unset does not say."""
    n = getattr(args, name, None)
    return f",rotation_rate={n}" if n is not None else ""


def _disk_cache(args):
    """`--throwaway-disk`: the guest's FLUSH is answered at once instead of
    becoming an fsync here. A dozen guests' fsyncs share this host's one
    journal, and each took ~2 s: the guest's desktop stalled behind it, and
    tests lost clicks. Only a crash of THIS machine could lose the image."""
    return ",cache=unsafe" if getattr(args, "throwaway_disk", False) else ""


def started_ok(output):
    return "vm: ready" in (output or "")


# **THE CONSOLE ANSWERS BEFORE THE MACHINE HAS BOOTED.** It is the
# kernel's, up before init has started a service -- and one of those
# services mounts a ramfs over /tmp, HIDING whatever a tool had already
# written there (w16_install_test lost its disk images to it on every
# run). So "ready" also waits for init's one `startup finished` line
# (systemd's "Startup finished in"), or for the kernel saying there is no
# init to wait for. Read from the log rather than `service list`, whose
# first call makes init write its status file for the rest of the boot.
STARTUP_DONE = ("init: startup finished", "could not spawn /bin/init")


def _wait_startup(timeout, log_file=None):
    """'' once init says startup finished, else a note for the ready line.
    `log_file`: read the kernel log there instead -- under --record the UART
    runs at its baud rate, and `dmesg -n 1000` outlasts the 5 s reply."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        if log_file:
            try:
                with open(log_file, errors="replace") as f:
                    out = f.read()
            except OSError:
                out = ""
        else:
            try:
                out = _exec_one("sh dmesg -n 1000", timeout=5.0) or ""
            except OSError:
                out = ""
        if any(m in out for m in STARTUP_DONE):
            return ""
        time.sleep(0.5)
    print(f"vm: WARNING -- init did not say `startup finished` within {timeout:g}s; "
          "services may still be starting (an image older than that line?)", file=sys.stderr)
    return " -- init still starting"


# RECORD AND REPLAY (QEMU's icount record/replay, docs/replay.txt): a run
# recorded with `--record FILE` replays instruction for instruction with
# `--replay FILE` -- the same interrupts at the same instructions, the same
# disk reads, the same input -- so an intermittent failure caught once can
# be watched again, under the GDB stub, as often as needed.
#
# QEMU REFUSES MORE THAN ONE CPU, and every block device must go through a
# blkreplay filter, which is why the refusals below are checked before the
# command is built. The recording keeps its own reflinked copy of the disk
# (FILE.disk.img) and the flags it ran with (FILE.json): a replay against
# an image that changed since -- a rebuild -- diverges at the first read.
RR_KEYS = ("iso", "boot", "mem", "machine", "net", "vga", "balloon", "balloon_oom", "virtio_input",
           "hostfwd", "cpu", "pci_fill", "usb", "reboot", "kdebug", "kdebug_net", "acpi_table")


def _rr_prepare(args):
    """None, or (mode, rrfile) with args adjusted; exits on a refusal."""
    import json
    rec, rep = getattr(args, "record", None), getattr(args, "replay", None)
    if not rec and not rep:
        return None
    if rec and rep:
        sys.exit("vm.py: --record OR --replay, not both")
    path = os.path.abspath(rec or rep)
    if rep:
        try:
            with open(path + ".json") as f:
                saved = json.load(f)
        except OSError:
            sys.exit(f"vm.py: {path}.json not found -- replay needs the recording's flags")
        for k in RR_KEYS:
            if k in saved:
                setattr(args, k, saved[k])
        args.disk = path + ".disk.img"
        if not os.path.exists(args.disk):
            sys.exit(f"vm.py: {args.disk} not found -- the recording's disk")
    refuse = [
        ((getattr(args, "cpus", 0) or 1) > 1, "--cpus above 1 (QEMU replays one CPU only)"),
        (args.kvm, "--kvm (record/replay is TCG with -icount)"),
        (getattr(args, "disk_kind", "ide") != "ide", "--disk-kind other than ide"),
        (getattr(args, "virtio_disk", None) or getattr(args, "extra_disk", None)
         or getattr(args, "usb_stick", None), "a second disk"),
        (getattr(args, "usb_host", None), "--usb-host"),
        ((getattr(args, "audio", None) or "none") != "none" or getattr(args, "audio_wav", None),
         "sound (QEMU does not replay audio)"),
        (args.uefi, "--uefi (its flash is a block device without blkreplay)"),
        (getattr(args, "loadvm", None), "--loadvm"),
    ]
    bad = [why for cond, why in refuse if cond]
    if bad:
        sys.exit("vm.py: record/replay cannot run with " + "; ".join(bad))
    if rec:
        # Before anything is written, so a refusal leaves no recording behind.
        if install_grub.boot_medium(args.disk, args.boot, uefi=args.uefi) != "disk":
            sys.exit("vm.py: record/replay boots the disk (the ISO is a second block device)")
        os.makedirs(os.path.dirname(path), exist_ok=True)
        from harness import copy_disk
        copy_disk(args.disk, path + ".disk.img")
        args.disk = path + ".disk.img"
        with open(path + ".json", "w") as f:
            json.dump({k: getattr(args, k, None) for k in RR_KEYS}, f, indent=1)
    return ("record" if rec else "replay", path)


def cmd_start(args):
    if _read_pid():
        print("vm: already running (vm.py stop first, or vm.py exec ...)")
        return 0
    for stale in (SERIAL_SOCK, LOG_SOCK, PIDFILE):
        if os.path.exists(stale):
            os.unlink(stale)
    rr = _rr_prepare(args)

    # WHICH MEDIUM. The kernel is on disk.img now (tools/build/install_grub.py),
    # so the disk boots itself and the ISO is for the images that have no
    # disk -- live, or a release download. Derived rather than fixed
    # because an image built before the boot partition existed has no
    # GRUB on it and must keep working; `--boot` overrides.
    medium = install_grub.boot_medium(args.disk, args.boot, uefi=args.uefi)
    if rr and medium != "disk":
        sys.exit("vm.py: record/replay boots the disk (the ISO is a second block device)")

    # A stale image boots and PASSES, silently testing the previous
    # build -- see tools/lib/iso_guard.py. Checked here because vm.py and
    # qmp_test.py's launch_qemu_cmd() are the two places anything in
    # this repo starts a guest.
    if args.iso == "saunaos.iso":
        iso_guard.assert_iso_fresh(medium=medium)

    # And a COPY of disk.img taken before the last seed, which runs the
    # new kernel against the OLD /bin binaries. A warning, not a refusal:
    # a copy is often deliberately old (a staged fixture, a kept
    # reproduction). See iso_guard.check_disk_fresh().
    iso_guard.warn_if_disk_stale(args.disk)

    # Likewise a guest already holding this slot's ports -- see
    # tools/lib/port_guard.py for why that has to be refused HERE rather
    # than surfacing later as somebody else's broken socket.
    port_guard.assert_ports_free(args.qmp_port, args.vnc)

    cmd = [
        "qemu-system-x86_64",
        # `order=c` boots the disk's own GRUB; `order=d` boots the ISO
        # and leaves the disk as data. Never NO order: SeaBIOS tries the
        # hard disk first whenever it looks bootable, and a partition
        # table is all it looks for -- it then jumps into 446 bytes of
        # table as if they were boot code and hangs with no serial output
        # at all, which reads as a kernel that died before its first
        # print rather than as one that never ran.
        *install_grub.qemu_boot_args(medium, args.iso),
        "-m", str(getattr(args, "mem", 0) or 2048),
        "-smp", str(getattr(args, "cpus", 0) or 1),
    ]
    # UEFI: OVMF instead of SeaBIOS, booting the ESP's EFI/BOOT/BOOTX64.EFI
    # (or the ISO's EFI image) -- the path a machine with CSM off takes.
    # On q35 unless asked: OVMF's own default chipset, and PIIX IDE DMA
    # never completes under OVMF (docs/roadmap/bugs.md).
    if args.uefi:
        args.machine = args.machine or "q35"
        fw = ovmf.qemu_args(f".vm.{args.instance}.ovmf_vars.fd")
        if not fw:
            sys.exit(f"vm.py: {ovmf.NOT_FOUND}")
        cmd += fw
    # THE CHIPSET. Default (i440fx) unless asked, because that is what
    # every existing test was written against. `--machine q35` is the
    # only way to reach an ACPI 2.0 machine here: i440fx presents a
    # revision-0 RSDP with an RSDT and no reset register, q35 presents a
    # revision-2 RSDP with an XSDT and a real one, so the two exercise
    # different halves of kernel/acpi/. q35 has NO legacy IDE, so it
    # implies --disk-kind ahci rather than silently booting no disk.
    if getattr(args, "machine", None):
        cmd += ["-machine", args.machine]
        if args.machine.startswith("q35"):
            args.disk_kind = "ahci"
    # THE BOOT DISK, and which controller it hangs off. `--disk-kind
    # ahci` is the only way anything here reaches kernel/drivers/ahci.c,
    # the same reason --vga virtio and --virtio-input exist; the
    # Makefile's DISK= axis is its interactive twin.
    # discard=unmap turns the guest's TRIM into a hole punch in the
    # backing file -- see kernel/drivers/ata.c's ata_trim().
    # werror=report,rerror=report: a host write that fails -- a full /tmp
    # under the image -- reaches the guest as an I/O error it logs. QEMU's
    # default (werror=enospc) PAUSES the guest instead, silently, and a
    # paused guest fails GUI checks as if the code were broken (a window
    # that never opens, a frame "waiting for the CPU"; 2026-11-14).
    if getattr(args, "disk_kind", "ide") == "ahci":
        cmd += ["-device", "ich9-ahci,id=ahci",
                "-drive", f"file={args.disk},format={_disk_format(args.disk)},if=none,id=sata0,discard=unmap,werror=report,rerror=report{_disk_cache(args)}",
                "-device", "ide-hd,drive=sata0,bus=ahci.0" + _rpm(args, "disk_rpm")]
    elif getattr(args, "disk_kind", "ide") == "nvme":
        cmd += ["-drive", f"file={args.disk},format={_disk_format(args.disk)},if=none,id=nvm0,discard=unmap,werror=report,rerror=report{_disk_cache(args)}",
                "-device", "nvme,serial=saunaos-nvme0,drive=nvm0"]
    elif rr:
        # snapshot=on: the recording's image is never written, so every
        # replay starts from the bytes the recording did. bus/unit named:
        # placed by QEMU alone, the drive is not where the ATA probe looks.
        cmd += ["-drive", f"file={args.disk},format={_disk_format(args.disk)},if=none,id=hd0,snapshot=on",
                "-drive", "driver=blkreplay,if=none,image=hd0,id=hd0rr",
                "-device", "ide-hd,drive=hd0rr,bus=ide.0,unit=0"]
    else:
        cmd += ["-drive", f"file={args.disk},format={_disk_format(args.disk)},if=ide,discard=unmap,werror=report,rerror=report{_disk_cache(args)}"]
    if args.kvm:
        # Matches `make run KVM=1`'s flags, so what this measures is what
        # that target actually does. Off by default because /dev/kvm
        # isn't guaranteed to be readable (CI runners typically have no
        # nested virt at all) and every existing caller expects TCG.
        #
        # Not interchangeable with the default for timing work: KVM runs
        # guest instructions natively but turns every port-I/O access
        # into a hardware VM exit, so `inb`/`outb`-heavy paths can come
        # out SLOWER here. Say which mode a number came from.
        #
        # `--cpu` still applies here, and there is one case that NEEDS
        # it: QEMU withholds `invtsc` (CPUID 8000_0007H EDX bit 8, the
        # invariant-TSC bit) even under `-cpu host`, because a guest
        # that has seen it cannot be live-migrated. So the kernel's TSC
        # clocksource is unreachable until you ask:
        #
        #     python3 tools/lib/vm.py --kvm --cpu host,+invtsc start
        #
        # Plain TCG cannot reach it at all -- `-cpu max,+invtsc` warns
        # "TCG doesn't support requested feature" and clears the bit --
        # so that command line is the ONLY way to exercise TSC-backed
        # timekeeping in this environment. See docs/reference/boot-flags.md's
        # `notsc`, which reaches the other path from the other side.
        cmd += ["-enable-kvm", "-cpu", args.cpu or "host"]
    elif args.cpu:
        # An explicit QEMU CPU model, for testing code whose behaviour
        # DEPENDS on which CPU is presented. The default (`qemu64`)
        # reports as AuthenticAMD and populates neither CPUID leaf 4 nor
        # 8000001DH, so anything reading cache topology takes the AMD
        # 80000005H/6H fallback there and the leaf-4 path never runs.
        # `--cpu max` or `--cpu Skylake-Client` exercises the other side.
        cmd += ["-cpu", args.cpu]
    # The GUI suite's kernel coverage when SAUNAOS_KCOVER asks for it
    # (tools/lib/kcover.py). Untried under record/replay, so not loaded
    # there: such a tool keys on the whole kernel.
    if not rr:
        cmd += kcover.qemu_args(args.kvm)
    # An optional SECOND disk on virtio, off by default so every existing
    # invocation is byte-for-byte unchanged. `if=none` plus an explicit
    # -device rather than `if=virtio`, so disable-legacy can be chosen:
    # bare `if=virtio` on pc-i440fx yields a TRANSITIONAL device
    # (1af4:1001), which the driver does handle, but the modern form is
    # what the transport is written against.
    #
    # --extra-disk is the same second disk on a controller of choice, for
    # a test that must reach one driver's path specifically (bigdisk_test
    # runs its >2 TiB disk through all three). --virtio-disk is its
    # virtio spelling, kept for the tools that already use it.
    extra = getattr(args, "extra_disk", None) or getattr(args, "virtio_disk", None)
    kind = getattr(args, "extra_disk_kind", "virtio") if getattr(args, "extra_disk", None) else "virtio"
    if extra and kind == "virtio":
        # discard=unmap for parity with the Makefile's DISK=virtio line.
        # Without it QEMU advertises max_discard_sectors as ZERO, the
        # driver correctly reports that it cannot discard, and the whole
        # TRIM path is silently untestable through this tool.
        cmd += ["-drive", f"file={extra},format=raw,if=none,id=vblk,discard=unmap,werror=report,rerror=report",
                "-device", "virtio-blk-pci,drive=vblk,disable-legacy=on"]
    elif extra and kind == "ahci":
        cmd += ["-device", "ich9-ahci,id=ahcix",
                "-drive", f"file={extra},format=raw,if=none,id=satax,discard=unmap,werror=report,rerror=report",
                "-device", "ide-hd,drive=satax,bus=ahcix.0" + _rpm(args, "extra_disk_rpm")]
    elif extra and kind == "nvme":
        cmd += ["-drive", f"file={extra},format=raw,if=none,id=nvmx,discard=unmap,werror=report,rerror=report",
                "-device", "nvme,serial=saunaos-nvmex,drive=nvmx"]
    # virtio input devices, off by default so every existing test keeps
    # the PS/2 pair it was written against. With this the guest gets a
    # keyboard, a relative mouse and an absolute tablet on the virtio
    # transport -- which is the only way to reach
    # kernel/drivers/virtio/virtio_input.c at all, the same reason
    # --vga virtio exists for the GPU.
    # A virtio-balloon with free page reporting, which `make run` attaches
    # by default; opt-in here so existing tests keep their machine.
    if getattr(args, "balloon", False) or getattr(args, "balloon_oom", False):
        oom = ",deflate-on-oom=on" if getattr(args, "balloon_oom", False) else ""
        cmd += ["-device", f"virtio-balloon-pci,id=balloon0,free-page-reporting=on{oom}"]
    # N inert PCI devices (pci-testdev: no driver here wants one) behind
    # PCI-to-PCI bridges, 31 a bridge -- slot 0 is left alone -- so a
    # guest sees more devices than its default handful. What a device
    # table sized to the scan is tested against.
    fill = getattr(args, "pci_fill", 0) or 0
    for b in range((fill + 30) // 31):
        cmd += ["-device", f"pci-bridge,id=fillbr{b},chassis_nr={b + 1}"]
    for i in range(fill):
        cmd += ["-device", f"pci-testdev,bus=fillbr{i // 31},addr={i % 31 + 1:#x}"]
    # Extra ACPI tables appended to QEMU's own: a fixture SSDT (a fake
    # battery, AC adapter and lid -- tools/tests/fixtures/acpi/).
    for t in getattr(args, "acpi_table", None) or []:
        cmd += ["-acpitable", f"file={t}"]
    if getattr(args, "virtio_input", False):
        cmd += ["-device", "virtio-keyboard-pci",
                "-device", "virtio-mouse-pci",
                "-device", "virtio-tablet-pci"]
    # An xHCI controller plus USB HID devices, off by default for the
    # same reason --virtio-input is: every existing test was written
    # against the PS/2 pair. `--usb xhci` attaches a keyboard, which
    # does NOT disturb pointer routing; `--usb xhci+mouse` adds a
    # pointer, and QEMU activates a pointer handler lazily on the first
    # poll -- so from the moment kernel/drivers/usb/ polls that
    # endpoint, QMP `rel` events drive the USB mouse instead of the PS/2
    # one. That is exactly what a mouse test wants and exactly why this
    # is not on by default (see docs/guides/testing.md).
    #
    # Devices are given ids so a test can aim `input-send-event` at one
    # by name rather than relying on which handler QEMU picked.
    usb = getattr(args, "usb", "none") or "none"
    # A USB audio device needs a controller whether or not a HID one was
    # asked for -- deriving it here rather than making the caller pass
    # two flags that must agree, which is a rule nothing could enforce.
    # Sound hardware is attached when a recording is asked for, or when
    # --audio names a card explicitly. Left implicit, a guest with no
    # --audio-wav gets no card at all -- which is what every existing
    # test was written against, and what player_test.py's whole premise
    # is (an Audio Player on a machine with NO sound device).
    audio = getattr(args, "audio", None)
    if audio is None:
        audio = "ac97" if getattr(args, "audio_wav", None) else "none"
    wants_usb_audio = audio in ("usb", "both")
    host_devs = getattr(args, "usb_host", None) or []
    sticks = getattr(args, "usb_stick", None) or []
    if usb != "none" or wants_usb_audio or host_devs or sticks:
        # xhci+wide: QEMU numbers the USB3 ports first, so with fifteen of
        # each the USB2 ports are 16..30 and the keyboard on QEMU's port
        # 5 lands on the guest's port 20 -- past a cap of 16, which hid
        # every SuperSpeed port of a Kaby Lake desktop.
        wide = usb == "xhci+wide"
        cmd += ["-device", "qemu-xhci,id=xhci" + (",p2=15,p3=15" if wide else "")]
        if wide:
            cmd += ["-device", "usb-kbd,id=usbkbd,bus=xhci.0,port=5"]
        elif usb == "xhci+crowd":
            # MORE DEVICES THAN THE OLD FIXED TABLES HELD (eight): a hub
            # full of keyboards plus a mouse and a tablet on root ports --
            # eleven devices, and more HID ones than the HID table's six.
            cmd += ["-device", "usb-hub,id=usbhub,port=1,bus=xhci.0"]
            cmd += [a for k in range(1, 9)
                    for a in ("-device", f"usb-kbd,id=usbkbd{k},bus=xhci.0,port=1.{k}")]
            cmd += ["-device", "usb-mouse,id=usbmouse,bus=xhci.0",
                    "-device", "usb-tablet,id=usbtablet,bus=xhci.0"]
        elif usb == "xhci+two":
            # TWO CONTROLLERS, as a desktop board has (one in the CPU, one
            # in the chipset): a mouse on the first, and a hub with the
            # keyboard behind it on the SECOND -- so every keystroke that
            # lands proves the second controller is driven, its hub
            # included, and the first still runs beside it.
            cmd += ["-device", "usb-mouse,id=usbmouse,bus=xhci.0",
                    "-device", "qemu-xhci,id=xhci2",
                    "-device", "usb-hub,id=usbhub2,port=1,bus=xhci2.0",
                    "-device", "usb-kbd,id=usbkbd,bus=xhci2.0,port=1.1"]
        elif usb == "xhci+hub":
            # The keyboard AND mouse both sit BEHIND a usb-hub (QEMU's
            # is a USB 1.1 full-speed hub), which is the only headless
            # way to exercise route strings and the hub class driver.
            cmd += ["-device", "usb-hub,id=usbhub,port=1,bus=xhci.0",
                    "-device", "usb-kbd,id=usbkbd,bus=xhci.0,port=1.1",
                    "-device", "usb-mouse,id=usbmouse,bus=xhci.0,port=1.2"]
        elif usb != "none":
            cmd += ["-device", "usb-kbd,id=usbkbd,bus=xhci.0"]
            if usb == "xhci+mouse":
                cmd += ["-device", "usb-mouse,id=usbmouse,bus=xhci.0"]

    # A REAL device off the host's bus. The only way to exercise a
    # driver against hardware nobody can emulate -- QEMU's usb-audio is
    # UAC1 at one format, so every UAC2 path here is unreachable
    # without this. Two things it needs that nothing else does: write
    # access to /dev/bus/usb/BBB/DDD (root:root 0664 by default, so
    # `sudo chmod o+rw` on the node, which a replug resets), and the
    # host's own driver to let go -- QEMU detaches it through libusb,
    # and the device stops working on the host until the guest exits.
    for i, spec in enumerate(host_devs):
        # An optional @PORT pins which root port it lands on, and that is
        # a DIAGNOSTIC rather than a preference: qemu-xhci's ports 1-4 are
        # USB 3 and 5-8 are USB 2, so `@5` runs a SuperSpeed device at
        # high speed instead -- which is how "is this a SuperSpeed
        # problem?" gets answered in one boot.
        spec, _, port = spec.partition("@")
        if ":" not in spec and "-" in spec:
            # BUS-PORT, the host's own address (`lsusb -t`, or the sysfs
            # name `4-1`): two devices sharing a VID:PID -- two sticks of
            # one model -- cannot be told apart any other way.
            hbus, _, hport = spec.partition("-")
            dev = f"usb-host,id=usbhost{i},bus=xhci.0,hostbus={hbus},hostport={hport}"
        else:
            vid, _, pid = spec.partition(":")
            if not pid:
                raise SystemExit(f"vm: --usb-host wants VID:PID or BUS-PORT[@PORT], got {spec!r}")
            dev = (f"usb-host,id=usbhost{i},bus=xhci.0,"
                   f"vendorid=0x{vid},productid=0x{pid}")
        if port:
            dev += f",port={port}"
        cmd += ["-device", dev]

    # An emulated USB STICK per image: QEMU's usb-storage, bulk-only, the
    # transport every real stick speaks. `ustick<N>` is its QMP id, so a
    # test can pull it (device_del) and plug it back (device_add).
    # `,4k` gives it 4096-byte logical blocks, as some USB disks have.
    for i, spec in enumerate(sticks):
        spec, four_k = (spec[:-3], True) if spec.endswith(",4k") else (spec, False)
        path, _, port = spec.partition("@")
        cmd += ["-drive", f"file={path},format=raw,if=none,id=ustickdrv{i}",
                "-device", f"usb-storage,id=ustick{i},drive=ustickdrv{i},bus=xhci.0"
                + (f",port={port}" if port else "")
                + (",logical_block_size=4096,physical_block_size=4096" if four_k else "")]

    # A sound card whose output QEMU RECORDS to a host wav file -- the
    # oracle tools/tests/sweep/audio_test.py and tools/tests/sweep/usb_audio_test.py measure a
    # played tone in. Off by default: attaching audio hardware changes
    # the PCI layout under every existing test for a device none of
    # them drive.
    #
    # WHICH CARD is a separate axis from the recording, because the
    # interesting question for USB audio is which device the guest chose
    # -- and `both` is the only way to ask it, since a machine with one
    # card cannot get that wrong.
    if audio != "none":
        # `none` is a real backend: it clocks the device without writing
        # anything, which is what a test that only cares that the guest
        # SEES a card wants. A wav path swaps it for the recorder.
        cmd += ["-audiodev", (f"wav,id=snd0,path={args.audio_wav}"
                              if getattr(args, "audio_wav", None)
                              else "none,id=snd0")]
        # A SECOND recording, and it is what makes device selection
        # testable at all: with both cards on one audiodev the wav holds
        # their MIX, so "the tone is in the file" cannot say which
        # device played it. One file each turns that into an assertion.
        usb_dev = "usb-audio,id=usbaud,bus=xhci.0,audiodev=snd0"
        if audio == "both" and getattr(args, "audio_wav2", None):
            cmd += ["-audiodev", f"wav,id=snd1,path={args.audio_wav2}"]
            usb_dev = "usb-audio,id=usbaud,bus=xhci.0,audiodev=snd1"
        if audio in ("ac97", "both"):
            cmd += ["-device", "AC97,audiodev=snd0"]
        # Intel HD Audio: the controller plus QEMU's output-only codec.
        # ich9 rather than ich6 because it is the shape of a PCH's, and
        # both carry MSI, which is the path the driver takes first.
        if audio == "hda":
            cmd += ["-device", "ich9-intel-hda,id=hda",
                    "-device", "hda-output,bus=hda.0,audiodev=snd0"]
        if audio in ("usb", "both"):
            cmd += ["-device", usb_dev]
    # WHICH NIC, and why the default is spelled out rather than left
    # implicit. QEMU's default pc machine already attaches an e1000 with
    # user-mode networking when no -net/-netdev option is given -- every
    # guest this harness has ever launched had one -- so `e1000` here is
    # what was already happening, named. `virtio` swaps it for
    # virtio-net-pci, which is the ONLY way to reach
    # kernel/drivers/virtio/virtio_net.c; `both` attaches one of each,
    # the multi-NIC shape nothing else here boots; `none` gives the
    # guest no card at all, which is what makes "no device" a testable
    # state rather than an assumption.
    net = getattr(args, "net", "e1000") or "e1000"
    # A HOST PORT ONTO A GUEST PORT, which is the only way anything can
    # start a conversation WITH the guest: SLIRP is a NAT, so outbound
    # works with no configuration and inbound needs this. Required by
    # anything testing a server in the guest, and by the ICMP
    # port-unreachable check, which needs a datagram to ARRIVE.
    # QEMU spells it `hostfwd=SPEC`; the flag takes the SPEC alone so a
    # caller writes what the QEMU documentation calls it.
    rules = list(getattr(args, "hostfwd", None) or [])
    # **AND ALWAYS THE TFTP ONE**, so `vm.py put` works against any guest
    # this launched rather than only against one somebody remembered to
    # forward a port for. It is inert until something connects: SLIRP
    # binds the host port and forwards nothing otherwise. Derived from
    # the slot, so parallel guests do not collide (see _apply_instance).
    tftp = getattr(args, "tftp_port", None) or TFTP_PORT
    rules.append(f"udp::{tftp}-:69")
    fwd = "".join(",hostfwd=" + f for f in rules)
    if net == "none":
        cmd += ["-nic", "none"]
    else:
        if net in ("e1000", "both"):
            cmd += ["-netdev", f"user,id=n0{fwd}", "-device", "e1000,netdev=n0"]
        if net in ("virtio", "both"):
            cmd += ["-netdev", "user,id=n1",
                    "-device", "virtio-net-pci,netdev=n1,disable-legacy=on"]
    # THE DEBUGGER'S OWN CARD, after every other NIC so it enumerates
    # last -- `kdebug=net` takes the last e1000 it finds, and the OS's
    # driver keeps the first. Its own SLIRP, so its hostfwd collides
    # with nothing.
    if getattr(args, "kdebug_net", False):
        cmd += ["-netdev", f"user,id=kdbn,hostfwd=udp:127.0.0.1:{args.kdb_net_port}-:50000",
                "-device", "e1000,netdev=kdbn"]
    cmd += [
        # A VNC head rather than -display none: input routing needs a
        # display head to exist even when nothing connects to it (see
        # qmp_test.py's docstring), and `vm.py shot` uses QMP.
        # `--vga vmware` is not cosmetic: vmsvga is the only driver that
        # declares DISPLAY_CAP_CURSOR and the only one that can
        # modeset, so the hardware-cursor and modesetting paths are
        # UNREACHABLE under the default `std` adapter. Same rule as
        # `--cpu` above and `ata nodma` -- a fallback nothing can reach
        # is a guess.
        "-vga", args.vga, "-vnc", f":{args.vnc}",
        # Two unix sockets, both nowait so the guest boots at once
        # rather than waiting for a client -- see the chardevs below.
        "-qmp", f"tcp:127.0.0.1:{args.qmp_port},server,nowait",
        "-daemonize", "-pidfile", PIDFILE,
    ]
    # TWO PORTS: COM1 carries the kernel log alone (LOG_SOCK), COM2 the
    # debug console (SERIAL_SOCK, the name every tool already connects
    # to). Split because a log line landing between two chunks of a
    # command's reply tore it (docs/decisions.md, "The kernel log and the
    # debug console are two serial ports"); gui_debug.DebugConsole reads
    # both, so its logs()/events() still see the log. A one-port QEMU
    # line still works -- the kernel then keeps both on COM1.
    #
    # --serial-log: the LOG chardev's `logfile=` copies everything the
    # kernel logs -- the only record of a boot that dies before anything
    # connects. Nothing reading LOG_SOCK costs nothing: QEMU drops a
    # socket chardev's output while no client is attached. THE COPY CAN
    # DOUBLE A LETTER ("browserr:", a few in 300 KB of a chatty run); the
    # socket, which the tools read, is the one to believe.
    log = getattr(args, "serial_log", None)
    if rr and rr[0] == "replay":
        # A REPLAYED WRITE EMITS WHAT THE RECORDED ONE DELIVERED, so the
        # backends may differ (QEMU's replay docs) and files are what a
        # comparison wants: FILE.replay.com1.log against FILE.com1.log.
        cmd += ["-chardev", f"file,id=ser0,path={rr[1]}.replay.com1.log", "-serial", "chardev:ser0",
                "-chardev", f"file,id=ser1,path={rr[1]}.replay.com2.log", "-serial", "chardev:ser1"]
        if getattr(args, "kdebug", False):
            cmd += ["-serial", "null"]
    elif rr and not os.environ.get("SAUNAOS_RR_NO_RELAY"):     # replay_test's positive control
        # ...and a socket nobody reads delivers NOTHING, so a recording of an
        # unread log replays as an empty one. The relay reads COM1 from the
        # first byte (wait=on holds the boot until it connects), keeps it in
        # FILE.com1.log and serves LOG_SOCK to tools as QEMU would.
        rr_src = LOG_SOCK + ".rr"
        if os.path.exists(rr_src):
            os.unlink(rr_src)
        subprocess.Popen([sys.executable, os.path.abspath(__file__), "_rr-relay", rr_src, LOG_SOCK,
                          rr[1] + ".com1.log"] + ([os.path.abspath(log)] if log else []),
                         start_new_session=True, stdin=subprocess.DEVNULL,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        cmd += ["-chardev", f"socket,id=ser0,path={rr_src},server=on,wait=on",
                "-serial", "chardev:ser0",
                "-chardev", f"socket,id=ser1,path={SERIAL_SOCK},server=on,wait=off",
                "-serial", "chardev:ser1"]
    else:
        cmd += ["-chardev", f"socket,id=ser0,path={LOG_SOCK},server=on,wait=off"
                            + (f",logfile={os.path.abspath(log)}" if log else ""),
                "-serial", "chardev:ser0",
                "-chardev", f"socket,id=ser1,path={SERIAL_SOCK},server=on,wait=off",
                "-serial", "chardev:ser1"]
    # A THIRD PORT for the kernel debugger, which must be the third
    # -serial to be COM3. It does nothing unless the image's GRUB line
    # carries `kdebug=ttyS2` (tools/tests/sweep/kdebug_test.py adds it to a copy).
    if getattr(args, "kdebug", False) and not (rr and rr[0] == "replay"):
        cmd += ["-chardev", f"socket,id=ser2,path={KDB_SOCK},server=on,wait=off",
                "-serial", "chardev:ser2"]
    # `-no-reboot` BY DEFAULT, so a guest that triple-faults stops
    # instead of looping through the same boot forever while a test
    # waits out its timeout. `--reboot` is the opt-out, for the one kind
    # of test that has to reboot deliberately: proving something
    # PERSISTED is not provable any other way, and with -no-reboot the
    # reboot ends QEMU and the tool's next command fails as a dead
    # socket somewhere unrelated.
    if not getattr(args, "reboot", False):
        cmd.append("-no-reboot")
    # A SAVED MACHINE instead of a boot (`vm.py savevm`): the QEMU line
    # must match the one that saved it device for device, so this is only
    # ever the same flags plus this one. The disk must be the .qcow2 the
    # snapshot is inside.
    if getattr(args, "loadvm", None):
        cmd += ["-loadvm", args.loadvm]
    if rr:
        mode, path = rr
        cmd += ["-icount", f"shift=auto,rr={mode},rrfile={path}"]
        for nd in ("n0", "n1", "kdbn"):
            if f"id={nd}" in " ".join(cmd):
                cmd += ["-object", f"filter-replay,id=rr{nd},netdev={nd}"]
        if mode == "replay" and getattr(args, "replay_gdb", None):
            cmd += ["-gdb", f"tcp:127.0.0.1:{args.replay_gdb}", "-S"]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        print("vm: QEMU failed to start:\n" + (r.stderr or r.stdout).strip())
        return 1
    if rr:
        with open(PIDFILE + ".rr", "w") as f:      # cmd_stop: end it without a power-down
            f.write(rr[0])
    elif os.path.exists(PIDFILE + ".rr"):
        os.unlink(PIDFILE + ".rr")
    if rr and rr[0] == "replay":
        # Live input is ignored: the console answers only what the recording
        # typed, so there is no readiness to wait for. QEMU exits at its end.
        gdb = (f"; the GDB stub waits on localhost:{args.replay_gdb}"
               if getattr(args, "replay_gdb", None) else "")
        print(f"vm: replaying {rr[1]} (pid {_read_pid()}){gdb}; the logs come out of "
              f"{LOG_SOCK} and {SERIAL_SOCK} as they did")
        return 0

    deadline = time.time() + args.timeout
    while time.time() < deadline:
        try:
            out = _exec_one("", timeout=2.0)  # bare newline -> prompt
            if out is not None:
                note = _wait_startup(args.timeout, rr[1] + ".com1.log"
                                     if rr and os.path.exists(rr[1] + ".com1.log") else None)
                print(f"vm: ready (pid {_read_pid()}){note}")
                return 0
        except OSError:
            pass
        time.sleep(0.3)
    # TWO FAILURES THAT USED TO PRINT ONE LINE. With -no-reboot a guest
    # that resets (triple fault, panic) takes QEMU with it; one still
    # running is hung. The first is a crash to look for in the serial log.
    if _read_pid() is None:
        print("vm: QEMU EXITED before the debug console answered -- the guest "
              "reset or powered off (-no-reboot); --serial-log PATH keeps its output")
        return 1
    print(f"vm: started but never reached the debug console within {args.timeout}s")
    return 1



def cmd_rr_relay(args):
    """`vm.py --record`'s COM1 reader: QEMU's socket -> a file (and
    --serial-log's), and a server at the tools' usual LOG_SOCK path that
    hands every client what arrives. Exits when QEMU closes the socket."""
    import select
    deadline = time.time() + 60
    src = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    while True:
        try:
            src.connect(args.src)
            break
        except OSError:
            if time.time() > deadline:
                return 1
            time.sleep(0.02)
    if os.path.exists(args.serve):
        os.unlink(args.serve)
    lst = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    lst.bind(args.serve)
    lst.listen(4)
    outs = [open(p, "ab") for p in [args.log] + args.extra]
    clients = []
    try:
        while True:
            r, _, _ = select.select([src, lst] + clients, [], [])
            if lst in r:
                clients.append(lst.accept()[0])
            for c in [c for c in r if c in clients]:
                try:
                    if not c.recv(4096):
                        raise OSError
                except OSError:
                    clients.remove(c)
                    c.close()
            if src in r:
                data = src.recv(65536)
                if not data:
                    return 0
                for f in outs:
                    f.write(data)
                    f.flush()
                for c in list(clients):
                    try:
                        c.sendall(data)
                    except OSError:
                        clients.remove(c)
    finally:
        for f in outs:
            f.close()
        try:
            os.unlink(args.serve)
        except OSError:
            pass

FRAME_HEAD_RE = __import__("re").compile(r"<<<FILE (-?\d+)\n")


def parse_framed(text):
    """The file inside a `readfile` reply, or None.

    `readfile <path>` (the debug console's, not a shell command) prints
    a file as one frame -- `<<<FILE n`, exactly n bytes, `>>>END` --
    with preemption off and the kernel log held off the wire, so nothing
    can land inside it. `sh cat` cannot promise that: its output crosses
    the wire in chunks, and a log line between two of them tore verdict
    lines in half. Taken BY LENGTH, and the end marker must follow, so a
    file that itself contains `>>>END` still reads exactly. None means no
    frame (an older image), no such file (n = -1), or a frame that did
    not survive the wire; the caller decides what that means.
    """
    t = text.replace("\r", "")
    m = FRAME_HEAD_RE.search(t)
    if not m:
        return None
    n = int(m.group(1))
    if n < 0:
        return None
    # n counts BYTES; the reply is text. Measured in UTF-8 so a file
    # holding non-ASCII text still matches its own length.
    rest = t[m.end():].encode("utf-8")
    body = rest[:n]
    if len(body) != n or not rest.startswith(b"\n>>>END", n):
        return None
    return body.decode("utf-8", errors="replace")


# A TERMINAL'S CONTROL SEQUENCES, which a reply now carries: the debug
# console is a real tty, so `ls` colours its names there as on any
# terminal. A harness is a program reading that terminal as text, so it
# drops them -- CSI sequences, which is all this OS emits. gui_debug.py's
# DebugConsole does the same. `readfile` is exempt: its frame is exact
# bytes, measured by length.
_CSI = re.compile(r"\x1b\[[0-9;?]*[ -/]*[@-~]")


def strip_terminal_codes(text):
    return _CSI.sub("", text)


def _exec_one(command, timeout=15.0, keep_escapes=False):
    """Sends one command, returns its output text (without the prompt).

    Returns None if the console didn't answer in time -- the caller
    decides whether that's "still booting" or a real failure.
    """
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
        s.settimeout(timeout)
        s.connect(SERIAL_SOCK)
        # A bare newline first: whatever the guest printed before this
        # connection is gone, so synchronise on a fresh prompt instead of
        # trying to match the boot banner.
        s.sendall(b"\n")
        buf = ""
        # INCREMENTAL, because the serial console delivers a byte or two
        # per recv(): decoding each chunk alone split every multi-byte
        # character and replaced its bytes one by one, so a readfile of
        # UTF-8 text came back mangled and its frame never matched.
        dec = codecs.getincrementaldecoder("utf-8")(errors="replace")
        deadline = time.time() + timeout
        while time.time() < deadline and not buf.endswith(PROMPT):
            try:
                buf += dec.decode(s.recv(65536))
            except socket.timeout:
                return None
        if not buf.endswith(PROMPT):
            return None
        if command == "":
            return ""

        from gui_debug import send_line   # here: every other command does without it
        send_line(s, SERIAL_SOCK, command)
        buf = ""
        dec = codecs.getincrementaldecoder("utf-8")(errors="replace")
        deadline = time.time() + timeout
        while time.time() < deadline and not buf.endswith(PROMPT):
            try:
                buf += dec.decode(s.recv(65536))
            except socket.timeout:
                break
        # Strip the echoed command line and the trailing prompt.
        text = buf.replace("\r", "")
        if not keep_escapes and not command.startswith("readfile"):
            text = strip_terminal_codes(text)
        if text.startswith(command):
            text = text[len(command):]
        if text.endswith(PROMPT):
            text = text[: -len(PROMPT)]
        return text.strip("\n")


def cmd_exec(args):
    if not _read_pid():
        print("vm: not running (vm.py start first)")
        return 1
    failed = 0
    for command in args.commands:
        out = _exec_one(f"sh {command}" if not args.raw else command, timeout=args.timeout,
                        keep_escapes=args.escapes)
        if out is None:
            print(f"--- {command} ---\nvm: no response within {args.timeout}s")
            failed = 1
            continue
        if len(args.commands) > 1 or args.label:
            print(f"--- {command} ---")
        print(out)
    return failed


# Lines the KERNEL writes onto the same serial channel a command's
# output comes back on. They appear around every command regardless of
# what it did, so anything deciding "is there output yet" has to drop
# them first -- see cmd_spawn()'s polling loop for what happens
# otherwise.
_NOISE_PREFIXES = (
    "elf_run:", "syscall:", "sh ", "cat:", "vm:",
)


def _strip_kernel_noise(text):
    if not text:
        return ""
    keep = []
    for line in text.splitlines():
        stripped = line.strip()
        if not stripped:
            continue
        if any(stripped.startswith(p) for p in _NOISE_PREFIXES):
            continue
        keep.append(line)
    return "\n".join(keep)


def _ensure_tftpd(timeout):
    """Start the guest's tftpd if it is not already up, and say so.

    It is NOT a service in the default image (`/etc/services.d` has no
    inetd or tftpd -- the bare-metal laptop enables them, a QEMU guest
    does not), so `put` has to start it. Spawned rather than enabled: a
    service would persist into the next boot and change what every other
    tool is testing, and this one exists for the length of a transfer.
    """
    out = _exec_one("sh ps", timeout=timeout) or ""
    if "tftpd" in out:
        return True
    _exec_one("sh spawn /bin/tftpd", timeout=timeout)
    for _ in range(20):
        time.sleep(0.25)
        out = _exec_one("sh ps", timeout=timeout) or ""
        if "tftpd" in out:
            return True
    return False


def cmd_put(args):
    """Copy a host file INTO the running guest, over TFTP.

    THE GAP THIS FILLS: remote.py drives the bare-metal machine with
    put/get/sync and vm.py had no file transfer at all, so planting a
    file in a VM meant seeding a disk image from the host and rebooting
    -- fine for a fixture decided before boot, useless for anything a
    test wants to put there mid-run. It cost the ld-toy.so ABI check its
    automated test (docs/roadmap/roadmap-details.md).

    The transfer is remote.py's, not a second copy of it: do_put() is
    the same TFTP client, already carrying the blksize/windowsize
    negotiation and the retry behaviour that took a session to get
    right. What differs is only how the guest is reached -- a hostfwd
    onto 127.0.0.1 instead of the laptop's address.
    """
    if not _read_pid():
        print("vm: not running (vm.py start first)")
        return 1
    import remote

    if not _ensure_tftpd(args.timeout):
        print("vm: could not start tftpd in the guest -- is networking up? "
              "(`vm.py exec netctl`)", file=sys.stderr)
        return 1

    dst = args.dst or ("/tmp/" + os.path.basename(args.src))
    rc = remote.do_put("127.0.0.1", args.tftp_port, args.src, dst,
                       args.timeout)
    if rc:
        print(f"vm: put failed -- was this guest started by THIS vm.py? "
              f"(the forward is on host port {args.tftp_port})", file=sys.stderr)
    return rc


def cmd_get(args):
    """Copy a guest file OUT to the host -- put's other half, over the
    same TFTP forward and remote.py's do_get(): a binary a test made in
    the guest (a `trace dump`) cannot cross the text console intact."""
    if not _read_pid():
        print("vm: not running (vm.py start first)")
        return 1
    import remote

    if not _ensure_tftpd(args.timeout):
        print("vm: could not start tftpd in the guest -- is networking up? "
              "(`vm.py exec netctl`)", file=sys.stderr)
        return 1
    dst = args.dst or os.path.basename(args.src)
    rc = remote.do_get("127.0.0.1", args.tftp_port, args.src, dst, args.timeout)
    if rc:
        print(f"vm: get failed -- was this guest started by THIS vm.py? "
              f"(the forward is on host port {args.tftp_port})", file=sys.stderr)
    return rc


def cmd_spawn(args):
    """`spawn` a program and read the file it writes its output to.

    THE DANCE THIS REPLACES, which was hand-rolled four times in one
    session: `exec "spawn /tests/x"`, sleep for a guessed number of
    seconds, then `exec "cat /tmp/x.out"`. Three commands, one of which
    is a magic number.

    Why the file at all: a SPAWNED program's console output arrives
    while this harness is between commands, where it is dropped -- so
    every spawned test here writes its verdict to /tmp and the harness
    reads that instead. Waiting on the ARTIFACT rather than on a sleep
    is this repo's own rule (see CLAUDE.md), and it is what makes this
    reliable rather than merely shorter: it polls until the file
    appears and stops growing.

    Why spawn rather than run: `run` waits for the program and returns
    its stdout, so a spawned program is the form for one that must
    outlive the command and be judged from a file it writes.
    """
    if not _read_pid():
        print("vm: not running (vm.py start first)")
        return 1

    out_path = args.out or ("/tmp/" + os.path.basename(args.path) + ".out")
    # Remove any leftover first: a stale file from a previous run is
    # indistinguishable from a fresh one, and would be reported as this
    # run's result.
    _exec_one(f"sh rm {out_path}", timeout=args.timeout)

    cmd = f"spawn {args.path}" + (f" {args.args}" if args.args else "")
    started = _exec_one(f"sh {cmd}", timeout=args.timeout) or ""
    if "started as pid" not in started:
        print(f"vm: spawn failed\n{started}")
        return 1

    # Poll for the artifact, then for it to STOP GROWING -- a report
    # written in pieces would otherwise be read half-finished, which is
    # the same settled-frame problem screendumps have.
    #
    # THE KERNEL TALKS ON THE SAME CHANNEL, and that is not cosmetic:
    # every `cat` prints "elf_run: calling process_run_ring3()" whether
    # or not the file exists, so an unfiltered comparison sees stable
    # output immediately and reports the noise as the result. The first
    # version of this did exactly that and returned three kernel lines
    # for a benchmark that had not finished running.
    deadline = time.time() + args.wait
    last = None
    stable = 0
    while time.time() < deadline:
        time.sleep(0.5)
        raw = _exec_one(f"sh cat {out_path}", timeout=args.timeout)
        body = _strip_kernel_noise(raw)
        if not body:
            continue
        if body == last:
            stable += 1
            if stable >= 2:
                print(body)
                return 0
        else:
            stable = 0
            last = body
    if last is not None:
        print(last)
        print(f"vm: WARNING -- {out_path} was still changing after {args.wait}s")
        return 0
    print(f"vm: {out_path} never appeared within {args.wait}s -- "
          f"does {args.path} write one? (see tools/tests/gate/usertest_run.py's TESTS table)")
    return 1


def cmd_shot(args):
    if not _read_pid():
        print("vm: not running (vm.py start first)")
        return 1
    from qmp_test import QMPSession
    QMPSession(port=args.qmp_port).screenshot(args.path)
    print(args.path)
    return 0


def cmd_savevm(args):
    """Save the running guest -- RAM, devices, disk -- under `name`, inside
    its .qcow2 boot disk. The guest pauses for the save and runs on."""
    from qmp_test import QMPSession
    if not _read_pid():
        print("vm: not running")
        return 1
    with QMPSession(port=args.qmp_port) as q:
        out = q.hmp(f"savevm {args.name}")
    if out.strip():
        print(f"vm: savevm said: {out.strip()}")
        return 1
    print(f"vm: saved {args.name}")
    return 0


def cmd_status(args):
    pid = _read_pid()
    print(f"vm: running (pid {pid})" if pid else "vm: not running")
    return 0


def _acpi_powerdown(port, pid, timeout=8.0):
    """Ask the GUEST to shut down, and wait for it to actually go.

    SIGTERM to QEMU is a POWER CUT from the guest's side -- it is never
    told, so anything mid-write is simply lost. That is not a filesystem
    bug but it does leave debris: tfs3's allocation bitmap is written
    UNJOURNALED and set-before-use (`flush_alloc_state()`), so a crash
    between marking a block allocated and committing the transaction
    that references it leaks the block, deliberately, to guarantee it is
    never double-allocated. `fsck` then reports it and the three fs
    KTESTs that assert `leaked == 0` go red -- which is how every
    `preflight.sh` came to fail a suite the gate had dirtied itself.

    Returns 1 if the guest powered itself down, 0 to fall back.
    """
    try:
        from qmp_test import QMPSession
        q = QMPSession(port=port)
        try:
            q._cmd({"execute": "system_powerdown"})
        finally:
            q.close()
    except Exception:                       # noqa: BLE001
        return 0                            # no QMP, or it refused -- fall back
    deadline = time.time() + timeout
    while time.time() < deadline:
        if not _running(pid):
            return 1
        time.sleep(0.1)
    return 0


def cmd_stop(args):
    pid = _read_pid()
    if not pid:
        print("vm: not running")
        return 0
    # Clean first, kill second. A guest that ignores ACPI, or one wedged
    # badly enough not to act on it, still gets SIGTERM -- stopping the
    # VM must never itself be able to hang.
    # A RECORDING ENDS WITH A SIGNAL, never a power-down: QMP's
    # system_powerdown is not a recorded event, so its replay would wait
    # at the press for ever.
    recorded = os.path.exists(PIDFILE + ".rr")
    graceful = (_acpi_powerdown(args.qmp_port, pid)
                if not getattr(args, "hard", False) and not recorded else 0)
    if not graceful:
        os.kill(pid, 15)
    for _ in range(50):
        if not _running(pid):
            break
        time.sleep(0.1)
    for f in (PIDFILE, SERIAL_SOCK, LOG_SOCK, PIDFILE + ".rr"):
        if os.path.exists(f):
            os.unlink(f)
    print("vm: stopped" + ("" if graceful else " (SIGTERM)"))
    return 0


def _uptime_s(timeout):
    """The guest's uptime in seconds, or None. The kernel shell says
    "up 2 min 30.5 sec" and /bin/uptime "up 1:02:03", so both are read."""
    out = _exec_one("sh uptime", timeout=timeout) or ""
    m = re.search(r"up\s+(?:(\d+)d\s+)?(\d+):(\d+):(\d+)", out)
    if m:
        d, h, mi, s = (int(g or 0) for g in m.groups())
        return ((d * 24 + h) * 60 + mi) * 60 + s
    unit = {"d": 86400, "day": 86400, "days": 86400, "h": 3600, "hr": 3600, "hour": 3600,
            "hours": 3600, "min": 60, "mins": 60, "sec": 1, "secs": 1, "s": 1}
    # A FRACTION IS PART OF THE NUMBER: the kernel says "up 38.3 sec",
    # and a bare \d+ read that as "3 sec".
    parts = re.findall(r"(\d+(?:\.\d+)?)\s*([a-z]+)", out.split("up", 1)[-1]) if "up" in out else []
    known = [(float(n), unit[u]) for n, u in parts if u in unit]
    return sum(n * k for n, k in known) if known else None


def cmd_reboot(args):
    """Reboot the guest and wait until the NEW boot answers.

    "The console answers" is not enough -- the old boot answers too, for
    the moment before the reset lands -- so this waits for a boot that
    STARTED after the request: host time minus the guest's uptime. Not
    "uptime went backwards": a guest rebooted a few seconds after it came
    up answers again only once its new uptime has passed the old one, and
    that wait failed about half the time (tools/tests/gui/idle_io_test.py). A guest
    started without --reboot has -no-reboot on its QEMU line and would
    simply exit, so that is refused up front.
    """
    pid = _read_pid()
    if not pid:
        print("vm: not running (vm.py start first)")
        return 1
    try:
        with open(f"/proc/{pid}/cmdline", "rb") as fh:
            if b"-no-reboot" in fh.read().split(b"\0"):
                print("vm: this guest was started without --reboot, so a reboot would end "
                      "QEMU -- `vm.py stop`, then `vm.py --reboot start`")
                return 1
    except OSError:
        pass
    before = _uptime_s(args.timeout)
    sent = time.time()
    # Sent without waiting for an answer: the old boot never gives one.
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
        s.settimeout(args.timeout)
        s.connect(SERIAL_SOCK)
        s.sendall(b"\n")
        buf, deadline = "", time.time() + args.timeout
        while time.time() < deadline and not buf.endswith(PROMPT):
            buf += s.recv(65536).decode("utf-8", errors="replace")
        s.sendall(b"sh reboot\n")
        time.sleep(0.5)
    deadline = time.time() + args.timeout
    while time.time() < deadline:
        time.sleep(0.5)
        try:
            now = _uptime_s(3.0)
        except OSError:
            continue
        # The new boot began after `sent`; the old one began `before`
        # seconds before it. A second of slack covers the console's
        # rounding and the time a query takes.
        if now is not None and (before is None or time.time() - now > sent - 1.0):
            note = _wait_startup(args.timeout)
            print(f"vm: rebooted and ready (up {now}s){note}")
            return 0
    print(f"vm: the guest did not come back within {args.timeout}s")
    return 1


def cmd_run(args):
    rc = cmd_start(args)
    if rc:
        return rc
    try:
        return cmd_exec(args)
    finally:
        cmd_stop(args)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                  formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iso", default="saunaos.iso")
    ap.add_argument("--disk", default="disk.img")
    ap.add_argument("--throwaway-disk", action="store_true",
                    help="--disk is a copy nobody keeps: the guest's flushes are not "
                         "waited for on this host's disk")
    ap.add_argument("--boot", choices=("auto", "disk", "cd"), default="auto",
                    help="which medium to boot: the disk's own GRUB, the ISO, "
                         "or (default) whichever the image supports")
    ap.add_argument("--uefi", action="store_true",
                    help="boot through OVMF (UEFI) rather than SeaBIOS -- the "
                         "disk's EFI/BOOT/BOOTX64.EFI, as on a machine with CSM off")
    ap.add_argument("--instance", type=_instance_arg, default=0, metavar="N",
                    help="run as VM slot N: pidfile .vm.N.pid, socket .vm.N.serial, "
                         f"QMP port {QMP_PORT}+N, VNC :{VNC_DISPLAY}+N. Slot 0 (the "
                         "default) keeps the original unsuffixed names. Lets several "
                         "VMs run side by side -- see tools/runners/gui_regress.py -j.")
    ap.add_argument("--qmp-port", type=int, default=None,
                    help=f"override the QMP port (default: {QMP_PORT} + --instance)")
    ap.add_argument("--vnc", type=int, default=None,
                    help=f"override the VNC display (default: {VNC_DISPLAY} + --instance)")
    ap.add_argument("--mem", type=int, default=0, metavar="MIB",
                    help="guest RAM in MiB (default 2048). Smaller makes "
                          "memory exhaustion reachable -- see tools/tests/sweep/mem_stress.py")
    ap.add_argument("--cpus", type=int, default=0, metavar="N",
                    help="vCPUs (default 1); the kernel runs processes on all of them (smp=run, the default)")
    ap.add_argument("--timeout", type=float, default=30.0)
    ap.add_argument("--machine", default=None, metavar="TYPE",
                    help="QEMU machine type (e.g. q35). q35 implies --disk-kind ahci; "
                         "it is the ACPI 2.0 / XSDT / reset-register machine.")
    ap.add_argument("--disk-kind", choices=("ide", "ahci", "nvme"), default="ide",
                    help="which controller --disk hangs off; ahci is an ICH9 HBA "
                         "(kernel/drivers/ahci.c), nvme an NVMe SSD (kernel/drivers/nvme.c)")
    ap.add_argument("--virtio-disk", default=None,
                    help="attach PATH as a virtio-blk disk. Off by default; with it "
                         "the guest gets a second disk on virtio-blk-pci, which is "
                         "what exercises the virtio transport and virtqueue.")
    ap.add_argument("--extra-disk", default=None, metavar="PATH",
                    help="attach PATH as a second disk, on --extra-disk-kind")
    ap.add_argument("--extra-disk-kind", choices=("virtio", "ahci", "nvme"), default="virtio",
                    help="the controller --extra-disk hangs off (default virtio)")
    for opt in ("--disk-rpm", "--extra-disk-rpm"):
        ap.add_argument(opt, type=int, default=None, metavar="N",
                        help="what an ahci " + opt[2:-4] + " says it is: 1 an SSD, 7200 a hard disk (default: it does not say)")
    ap.add_argument("--audio-wav", default=None, metavar="PATH",
                    help="attach an AC97 whose output records to this host wav")
    ap.add_argument("--hostfwd", action="append", metavar="SPEC",
                    help="a QEMU hostfwd rule, e.g. tcp::8080-:80 -- repeatable. "
                         "The only way to reach a server INSIDE the guest, since "
                         "SLIRP is a NAT")
    ap.add_argument("--net", choices=("e1000", "virtio", "both", "none"), default="e1000",
                    help="which NIC to attach. e1000 is what QEMU already did "
                         "implicitly; virtio reaches the virtio-net driver; both "
                         "is the multi-NIC case; none means no card at all")
    ap.add_argument("--balloon", action="store_true",
                    help="attach virtio-balloon with free page reporting, as make run does")
    ap.add_argument("--balloon-oom", action="store_true",
                    help="the same balloon with deflate-on-oom=on: memory pressure takes "
                         "lent memory back before the OOM killer runs")
    ap.add_argument("--acpi-table", action="append", default=[], metavar="AML",
                    help="append a compiled ACPI table (an SSDT) to QEMU's own -- the "
                         "fake battery and lid of tools/tests/fixtures/acpi/")
    ap.add_argument("--virtio-input", action="store_true",
                    help="attach virtio keyboard/mouse/tablet devices. Off by "
                         "default; with it the guest has BOTH these and the PS/2 "
                         "pair, which is what exercises the input core's "
                         "multiple-source path.")
    ap.add_argument("--loadvm", metavar="NAME",
                    help="start: resume the machine `vm.py savevm NAME` saved in the "
                         ".qcow2 --disk, instead of booting")
    ap.add_argument("--reboot", action="store_true",
                    help="let the guest reboot instead of QEMU exiting "
                         "(-no-reboot is the default; see the launch)")
    ap.add_argument("--usb-stick", action="append", default=[], metavar="IMAGE[@PORT][,4k]",
                    help="attach an emulated USB stick (QEMU usb-storage, bulk-only) "
                         "backed by IMAGE, on an xHCI controller added if needed; "
                         "repeatable. QMP ids are ustick0, ustick1, ...")
    ap.add_argument("--pci-fill", type=int, default=0, metavar="N",
                    help="attach N inert PCI devices (pci-testdev) behind "
                         "PCI-to-PCI bridges, for a guest with more devices "
                         "than the default machine's handful")
    ap.add_argument("--usb", choices=("none", "xhci", "xhci+mouse", "xhci+hub", "xhci+wide",
                                      "xhci+crowd", "xhci+two"),
                    default="none",
                    help="attach an xHCI controller and USB HID devices. Off by "
                         "default; `xhci` adds a usb-kbd, `xhci+mouse` adds a "
                         "usb-mouse too, `xhci+hub` puts a keyboard AND mouse "
                         "behind a usb-hub (the route-string path), `xhci+wide` "
                         "a 30-port controller with the keyboard on a port "
                         "above 16 (a 200-series Intel PCH has 22), `xhci+crowd` "
                         "eleven devices (a hub of eight keyboards, a mouse, a "
                         "tablet), `xhci+two` a second controller with a hub and "
                         "the keyboard on it and a mouse on the first. A named "
                         "value rather than a boolean because the mouse changes "
                         "QMP pointer routing once the guest driver polls it.")
    ap.add_argument("--usb-host", action="append", metavar="VID:PID",
                    help="pass a REAL USB device through to the guest, by id "
                         "(e.g. 041e:3256). Adds an xHCI controller if --usb "
                         "did not. Needs write access to the device's "
                         "/dev/bus/usb node, and TAKES THE DEVICE AWAY from "
                         "the host for the life of the guest. Repeatable.")
    ap.add_argument("--audio-wav2", default=None, metavar="PATH",
                    help="with --audio both, record the USB device to its OWN "
                         "file (--audio-wav then holds the AC97's). Without "
                         "it both cards share one recording, which cannot say "
                         "which of them played.")
    ap.add_argument("--audio", choices=("ac97", "hda", "usb", "both", "none"),
                    default=None,
                    help="which sound card to attach; also what --audio-wav "
                         "records from. Defaults to `ac97` WITH --audio-wav "
                         "and `none` without it, so a guest that asked for "
                         "neither keeps the no-sound-hardware machine every "
                         "existing test was written against. `usb` "
                         "attaches QEMU's usb-audio (adding an xHCI "
                         "controller if --usb did not), `both` attaches one "
                         "of each, which is the only way to test WHICH device "
                         "the guest picked. Ignored without --audio-wav.")
    ap.add_argument("--vga", default="std",
                    help="QEMU -vga adapter (std, vmware, ...). All three of std, "
                         "vmware and virtio have a modesetting driver now (std "
                         "through kernel/drivers/display/bochs.c), so `video=` in "
                         "the ISO's KCMDLINE works on any of them; `vmware` is the "
                         "only one offering a HARDWARE cursor, so that path is "
                         "unreachable under the default `std`.")
    ap.add_argument("--kdebug", action="store_true",
                    help="attach COM3 as the unix socket .vm[.N].kdb, for the kernel's "
                         "GDB stub; the image needs `kdebug=ttyS2` on its GRUB line. "
                         "`gdb build/kernel.bin -ex 'target remote .vm.kdb'`")
    ap.add_argument("--kdebug-net", action="store_true",
                    help="attach a SECOND e1000 for the kernel debugger's network transport, "
                         "on its own SLIRP, with host udp 127.0.0.1:51000+N forwarded to its "
                         "port 50000; the image needs `kdebug=net,ip=10.0.2.15,key=...`")
    ap.add_argument("--serial-log", default=None, metavar="PATH",
                    help="also copy everything the guest writes to its serial port "
                         "into PATH, from the first byte -- the record of a boot "
                         "that dies before anything connects")
    ap.add_argument("--cpu", default=None,
                     help="QEMU -cpu model (e.g. max, Skylake-Client). The default "
                          "qemu64 reports as AMD and has no CPUID leaf 4, so this is "
                          "how you exercise CPU-model-dependent paths. Ignored with --kvm.")
    ap.add_argument("--record", metavar="FILE", default=None,
                    help="record the run for an exact replay (QEMU icount record/replay): one CPU, "
                         "an IDE disk, no sound; keeps FILE, FILE.json and FILE.disk.img")
    ap.add_argument("--replay", metavar="FILE", default=None,
                    help="replay a --record run instruction for instruction, with its flags and disk")
    ap.add_argument("--replay-gdb", metavar="PORT", type=int, default=None,
                    help="with --replay: start stopped, QEMU's GDB stub on localhost:PORT")
    ap.add_argument("--kvm", action="store_true",
                    help="use KVM acceleration (like `make run KVM=1`) instead of TCG "
                         "emulation; needs /dev/kvm. Timing numbers from the two modes "
                         "are not comparable -- see cmd_start().")
    sub = ap.add_subparsers(dest="cmd", required=True)

    sub.add_parser("start").set_defaults(func=cmd_start)
    p_stop = sub.add_parser("stop")
    p_stop.add_argument("--hard", action="store_true",
                        help="SIGTERM straight away, no ACPI shutdown -- for a wedged guest")
    p_stop.set_defaults(func=cmd_stop)
    sub.add_parser("status").set_defaults(func=cmd_status)
    p_relay = sub.add_parser("_rr-relay")          # --record's COM1 reader; not for hand use
    p_relay.add_argument("src")
    p_relay.add_argument("serve")
    p_relay.add_argument("log")
    p_relay.add_argument("extra", nargs="*")
    p_relay.set_defaults(func=cmd_rr_relay)
    p_save = sub.add_parser("savevm", help="save the running machine inside its .qcow2 disk "
                                           "(start --loadvm NAME brings it back)")
    p_save.add_argument("name")
    p_save.set_defaults(func=cmd_savevm)
    sub.add_parser("reboot", help="reboot the guest and wait for the new boot "
                                  "(needs a guest started with --reboot)"
                   ).set_defaults(func=cmd_reboot)

    p_exec = sub.add_parser("exec", help="run shell command(s) and print their output")
    p_exec.add_argument("commands", nargs="+")
    p_exec.add_argument("--raw", action="store_true",
                        help="send to the debug console directly instead of wrapping in `sh`")
    p_exec.add_argument("--label", action="store_true", help="always print a --- command --- header")
    p_exec.add_argument("--escapes", action="store_true",
                        help="keep terminal control sequences (stripped by default)")
    p_exec.set_defaults(func=cmd_exec)

    p_put = sub.add_parser("put", help="copy a host file INTO the running guest")
    p_put.add_argument("src", help="the host file to send")
    p_put.add_argument("dst", nargs="?", default=None,
                        help="where it lands in the guest (default: /tmp/<name>)")
    p_put.set_defaults(func=cmd_put)

    p_get = sub.add_parser("get", help="copy a guest file OUT to the host")
    p_get.add_argument("src", help="the guest file")
    p_get.add_argument("dst", nargs="?", default=None,
                       help="where it lands on the host (default: its name, here)")
    p_get.set_defaults(func=cmd_get)

    p_spawn = sub.add_parser("spawn",
                              help="spawn a program and print the file it writes")
    p_spawn.add_argument("path", help="guest path, e.g. /tests/env_test")
    p_spawn.add_argument("args", nargs="?", default=None, help="arguments, as one string")
    p_spawn.add_argument("--out", default=None,
                          help="the file it writes (default /tmp/<name>.out)")
    p_spawn.add_argument("--wait", type=float, default=30.0,
                          help="seconds to wait for the artifact to settle")
    p_spawn.set_defaults(func=cmd_spawn)

    p_shot = sub.add_parser("shot", help="screendump to a .png")
    p_shot.add_argument("path")
    p_shot.set_defaults(func=cmd_shot)

    p_run = sub.add_parser("run", help="start, run command(s), stop")
    p_run.add_argument("commands", nargs="+")
    p_run.add_argument("--raw", action="store_true")
    p_run.add_argument("--label", action="store_true")
    # cmd_run hands its args to cmd_exec, so it needs every exec flag.
    p_run.add_argument("--escapes", action="store_true")
    p_run.set_defaults(func=cmd_run)

    args = ap.parse_args()
    # The flag SAYS the image is a copy, it makes none: without --disk the guest booted, and wrote, the real disk.img.
    if args.throwaway_disk and os.path.realpath(args.disk) == os.path.join(toolpath.REPO, "disk.img"):
        ap.error("--throwaway-disk makes no copy: give --disk a copy of disk.img "
                 "(cp --reflink=auto --sparse=always disk.img COPY)")
    _apply_instance(args)
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
