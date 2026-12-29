#!/bin/sh
# Launches a downloaded SaunaOS release with the device and display
# configuration the OS actually expects -- the Makefile's `run:` target,
# for somebody who has the download and not the repository. Ships AS a
# release asset, so a first try boots correctly.
#
# IT PICKS THE MEDIUM IT FINDS, in this order, because a release has
# carried different ones over time and an older download must still
# work through the same script:
#
#   1. saunaos-live.iso   -- boots with no disk at all. The filesystem
#                           rides in RAM and is gone at power off.
#   2. saunaos-usb.img     -- a real 512 MB disk image. Boots itself and
#                           KEEPS what you write, which the live ISO
#                           does not; this is the one to dd to a stick.
#   3. toy-os.iso + disk.img -- what releases before v0.3.0 shipped.
#
# Releases before the 2026-10-27 rename named the first two
# toy-os-live.iso and toyos-usb.img; each is looked for under both.
#
# `-boot order=` is never omitted. A disk carrying a partition table has
# 0x55AA at LBA 0, which is all SeaBIOS checks before treating it as
# bootable -- against such an image it jumps into the table and hangs
# with no output at all.
set -e
cd "$(dirname "$0")"

MEM="${MEM:-2048}"

if ! command -v qemu-system-x86_64 >/dev/null 2>&1; then
    echo "error: qemu-system-x86_64 not found -- install QEMU first" >&2
    echo "  Debian/Ubuntu: sudo apt install qemu-system-x86" >&2
    echo "  Fedora:        sudo dnf install qemu-system-x86" >&2
    echo "  Arch:          sudo pacman -S qemu-system-x86" >&2
    echo "  macOS:         brew install qemu" >&2
    exit 1
fi

# A .gz beside a missing image is decompressed once, in place. The USB
# image is shipped that way because it is mostly zeroes.
gunzip_if_needed() {
    if [ ! -f "$1" ] && [ -f "$1.gz" ]; then
        echo "decompressing $1.gz -> $1 ..."
        gunzip -k "$1.gz"
    fi
}

gunzip_if_needed saunaos-usb.img
gunzip_if_needed toyos-usb.img
gunzip_if_needed disk.img

# The first of the names given that exists, or nothing.
first_of() {
    for f in "$@"; do [ -f "$f" ] && { echo "$f"; return 0; }; done
    return 0
}
LIVE=$(first_of saunaos-live.iso toy-os-live.iso)
USB=$(first_of saunaos-usb.img toyos-usb.img)

# KVM when this user may use it: the CPU runs the guest itself, many times
# faster than QEMU's emulation. KVM=0 does without. (-cpu host: without it
# QEMU shows the guest an old, conservative CPU.)
if [ "${KVM:-1}" != 0 ] && [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ACCEL="-enable-kvm -cpu host"
    echo "using KVM (KVM=0 to turn it off)."
else
    ACCEL=""
    echo "not using KVM, so this will be slow: no access to /dev/kvm, or KVM=0."
fi

# VIRTIO DISPLAY, INPUT AND DISK, when this QEMU has them (some
# distributions package the display apart): made for virtual machines, so
# faster than an imitated VGA card, PS/2 port and IDE disk -- and the tablet
# moves the pointer without grabbing the mouse. VIRTIO=0 does without.
# Never for the pre-0.3.0 pair, whose kernel is older than most drivers.
DEVICES=$(qemu-system-x86_64 -device help 2>/dev/null || true)
has() { case "$DEVICES" in *"\"$1\""*) return 0 ;; *) return 1 ;; esac; }
VGA="-vga std"
DISK="if=ide"
DISK_DEV=""
MOUSE="Right Ctrl releases the mouse once grabbed."
if [ "${VIRTIO:-1}" != 0 ] && [ -n "$LIVE$USB" ]; then
    if has virtio-vga; then VGA="-vga virtio"; fi
    if has virtio-keyboard-pci && has virtio-tablet-pci; then
        VGA="$VGA -device virtio-keyboard-pci -device virtio-mouse-pci -device virtio-tablet-pci"
        MOUSE="The mouse is free to leave the window."
    fi
    if has virtio-blk-pci; then
        DISK="if=none,id=vblk"
        DISK_DEV="-device virtio-blk-pci,drive=vblk,disable-legacy=on"
    fi
fi

# -vga is always named, so the mode is not at the mercy of a per-host QEMU
#   default changing underneath it.
# -display sdl,grab-mod=rctrl: native-resolution framebuffer, right
#   Ctrl grabs and releases the mouse. Without virtio, deliberately NO
#   usb-tablet: the PS/2 driver is a relative-mouse driver, and a tablet
#   would switch QEMU's pointer to an absolute one it does not understand.
# -netdev user + e1000: user-mode networking, so `wget` and `ping`
#   work with no host configuration and nothing listening on the LAN.
COMMON="$ACCEL -serial stdio $VGA -display sdl,grab-mod=rctrl -m $MEM \
    -netdev user,id=n0 -device e1000,netdev=n0"

if [ -n "$LIVE" ]; then
    echo "starting SaunaOS from the live ISO -- writes go to RAM and are"
    echo "lost at power off. $MOUSE"
    # shellcheck disable=SC2086
    exec qemu-system-x86_64 -boot order=d -cdrom "$LIVE" $COMMON

elif [ -n "$USB" ]; then
    echo "starting SaunaOS from the USB image -- an ordinary disk, so your"
    echo "changes persist. $MOUSE"
    # shellcheck disable=SC2086
    exec qemu-system-x86_64 -boot order=c \
        -drive file="$USB",format=raw,$DISK,discard=unmap $DISK_DEV $COMMON

elif [ -f toy-os.iso ] && [ -f disk.img ]; then
    # The pre-0.3.0 pair. -cdrom is the primary IDE bus and the disk must
    # be a separate one: ata.c's fixed 0x1F0 ports expect a plain disk
    # there, not the boot CD's ATAPI drive.
    echo "starting toy-os from toy-os.iso + disk.img (pre-0.3.0 layout)."
    echo "Right Ctrl releases the mouse once grabbed."
    # shellcheck disable=SC2086
    exec qemu-system-x86_64 -boot order=d -cdrom toy-os.iso \
        -drive file=disk.img,format=raw,if=ide,discard=unmap $COMMON

else
    echo "error: no SaunaOS medium found next to this script." >&2
    echo "  Expected one of:" >&2
    echo "    saunaos-live.iso            (boots with no disk)" >&2
    echo "    saunaos-usb.img[.gz]         (a real disk; keeps your changes)" >&2
    echo "    (or toy-os-live.iso / toyos-usb.img[.gz] from before the rename)" >&2
    echo "    toy-os.iso + disk.img[.gz]  (releases before v0.3.0)" >&2
    exit 1
fi
