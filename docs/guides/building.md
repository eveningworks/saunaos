# Building and running SaunaOS

Everything between "I have a checkout" and "it is running, and I can test
a change": the tools to install, every way to boot it, the build
options, a release download on real hardware, and what to try when
something goes wrong. The [README](../../README.md) has the three-line
version.

- [Dependencies](#dependencies)
- [Build and run](#build-and-run)
- [Every way to boot it](#every-way-to-boot-it)
- [Configuring the build](#configuring-the-build)
- [Using it](#using-it)
- [Running a release](#running-a-release)
- [Testing a change](#testing-a-change)
- [Troubleshooting](#troubleshooting)

No cross-compiler is needed: host and target are both x86-64, so the
system GCC works with `-ffreestanding` and kernel-appropriate flags.

## Dependencies

A C toolchain, NASM, GRUB's rescue-image tools, and QEMU.

| Distribution | Command |
|---|---|
| **Debian / Ubuntu / Mint** | `sudo apt install build-essential nasm grub-pc-bin grub-efi-amd64-bin grub-common xorriso mtools qemu-system-x86 python3` |
| **Arch / CachyOS / Manjaro** | `sudo pacman -S --needed base-devel nasm grub xorriso mtools qemu-full python` |
| **Fedora / RHEL / Rocky** | `sudo dnf install gcc make binutils nasm grub2-tools grub2-pc-modules grub2-efi-x64-modules xorriso mtools qemu-system-x86 python3` |
| **openSUSE** | `sudo zypper install gcc make binutils nasm grub2 grub2-i386-pc grub2-x86_64-efi xorriso mtools qemu-x86 python3` |
| **Alpine** | `doas apk add build-base nasm grub grub-bios grub-efi xorriso mtools qemu-system-x86_64 python3` |
| **Void** | `sudo xbps-install -S base-devel nasm grub grub-x86_64-efi xorriso mtools qemu python3` |

If your distribution names them differently, this is what each is for:

| Need | Why |
|---|---|
| `gcc`, `binutils`, `make` | Compiles and links the kernel. Any GCC that can target x86-64 works; no cross-compiler required. |
| `nasm` | Assembles the boot, interrupt and context-switch stubs. |
| `grub-mkrescue` + `xorriso` + `mtools` | Builds the bootable ISO. `grub-mkrescue` needs all three, and the BIOS modules package (`grub-pc-bin` on Debian, `grub2-pc-modules` on Fedora, `grub2-i386-pc` on openSUSE) is easy to miss. The same three also make `disk.img` bootable: `grub-mkimage` builds the disk's `core.img` out of that modules package, and `mtools` writes the FAT32 `/boot` with no root and no loop device. |
| GRUB's `x86_64-efi` modules | The UEFI loader on the ISO and the disk (`grub-efi-amd64-bin` on Debian). Without them the build still succeeds, BIOS-only, and says so. |
| `qemu-system-x86_64` | Runs it. |
| `python3` + Pillow | Build-time disk seeding and the test/dev tools. Pillow (`pip install pillow`) is needed for screenshots and by `preflight.sh`, whose `genttf.py --check` imports it. |

Verified firsthand on Arch/CachyOS, and on Ubuntu 24.04 in a Claude Code
cloud session ([development-setup.md](development-setup.md)); the
Debian/Ubuntu list is what CI installs when it runs — on a release tag or
on demand, not on every push. The rest are package-name translations of
the same requirements — corrections welcome.

## Build and run

```bash
git clone https://github.com/eveningworks/saunaos.git
cd saunaos
make run
```

That builds the kernel, seeds a disk image, installs GRUB and the kernel
onto it, and boots **the disk** in QEMU — no CD involved (`make run
BOOT=cd` boots the ISO instead). **init brings the desktop up on its
own**; *Exit to shell* in the Start menu drops to `/bin/tosh`'s `/$` prompt,
and `desktop` typed there brings the desktop back. For a text-only boot, `make iso KCMDLINE="target=text"`
(or `option cmdline` in `build.conf`, below). PageUp/PageDown scrolls the
console history, including the boot log.

```bash
make            # kernel.bin + the userland ELF binaries
make iso        # + saunaos.iso; also seeds disk.img and installs GRUB on it
make run        # build + boot in QEMU with a graphical window
make live-iso   # a Live CD that boots with no disk attached at all
make usb-image  # a compact self-booting image to dd to a USB stick
make debug      # boot frozen (-s -S) for GDB
make test       # boot headless, run the in-kernel test suite
make verify     # the pre-delivery gate: tools/runners/preflight.sh (below)
```

A build prints one short line per step (`  CC      build/kernel/proc/x.o`,
`LD`, `GEN`, `ISO`), with every warning and error in full. **`make V=1`**
(or `VERBOSE=1`) prints every command as it runs, flags and all -- what to
read when a flag or a path is in question (`tools/build/quiet_sh.sh`).

## Every way to boot it

There is **one run target**; everything else is a variable on it, so any
combination works without a target per combination. Each device class
picks its implementation **by name** — `VIRTIO=1` just sets all three at
once, and a per-class value overrides it, so `VIRTIO=1 VGA=std` is legal.
A name rather than a boolean because a boolean cannot express a third
one — and NVMe was the fourth. `make help` lists every axis.

```bash
make run KVM=1          # KVM instead of emulation (needs /dev/kvm)
make run VIRTIO=1       # virtio for every device class: disk, GPU, input
make run DISK=virtio    # ...or one class at a time: virtio-blk, no IDE
make run DISK=ahci      #    a SATA drive behind an ICH9 HBA
make run DISK=nvme      #    an NVMe SSD
make run VGA=virtio     #    the virtio-gpu driver
make run VGA=vmware     #    the adapter with a hardware cursor
make run INPUT=virtio   #    virtio keyboard, mouse and tablet
make run AUDIO=0        # no sound card (the AC97 is on by default, on a probed host backend)
make run AUDIO=hda      # ...or an Intel HD Audio controller with an output codec
make run AUDIO=usb      # ...or a USB audio card, on an xHCI controller
make run AUDIO=both     #    both, so the device picker has something to pick
make run MIC=1          # ...and let the guest record: by default QEMU opens NO host microphone (in.voices=0)
make run KCMDLINE="video=1600x900"   # the screen size, 640x480 to 3840x2160
make run WINDOW=full    # full-screen, pixel-exact, no decorations
make run WINDOW=fit     # a resizable window the guest is SCALED into
make run NOGRAPHIC=1    # serial console only -- use this over SSH
make run MENU=1         # show GRUB's menu instead of booting through
make run MEM=512        # a smaller machine
make run CPUS=4         # four vCPUs, programs on every core
make run USB=xhci+mouse # an xHCI controller with USB HID devices (xhci, xhci+hub, xhci+two)
make run BALLOON=0      # no virtio-balloon: freed memory is not handed back to the host
make run NET=virtio     # virtio-net instead of the e1000 (NET=none for no card)
make run NODISK=1       # no disk attached at all
make run LIVE=1         # the Live CD, no disk attached
```

### What the flags hide

Moved from the root CLAUDE.md (2026-12-01).

**ONE RUN TARGET; every way to boot is a variable on it** -- never add a
target for a combination. Check with `make -n run <FLAGS>`: `KVM=1
VIRTIO=1 AUDIO=0 NOGRAPHIC=1 MENU=1 MEM=512 CPUS=4 BALLOON=0`, `DISK=`/`VGA=`/`INPUT=virtio`,
`WINDOW=full|fit` (sdl cannot scale; `fit` alone helps a bigger guest
mode, and alone blurs the font), `LIVE=1`, `UEFI=1` (OVMF on q35), `BOOT=cd|disk`, `STRIP=0`,
`COMPRESS=0`, `KDEBUG=1|net` (the kernel's GDB stub on localhost:1235;
`net` needs `tools/dev/kdebug_bridge.py` running).

- **`VIRTIO=1` MEANS EVERY DEVICE CLASS** -- disk, GPU and input; a
  per-class value overrides it.
- **`BOOT` IS DERIVED**: the disk, when `disk.img` carries GRUB and the
  kernel.
- **Boot flags bake into the media**: `make iso KCMDLINE="video=1920x1080
  nokaslr"`; every word is in `docs/reference/boot-flags.md`. **`video=` only does
  something on a MODESETTING driver** (the default `VGA=std` is one).
- **The screen size** is `video=WxH`: for one run `make run
  KCMDLINE="video=1600x900"`; for every build `option cmdline =
  video=1600x900` in `build.local.conf` (not `build.conf`, which every
  test boots with); or System Settings > Display > Resolution once it is
  up, which an installed disk keeps.
- **A CFLAGS change is not dependency-tracked** -- `make clean` after one;
  source discovery is recursive, so a new directory needs no Makefile edit.
- **`strace <binary>`** beats temporary `klog_write()` calls (`-e`
  filters, `-c` counts); it is a `/bin` program, so `spawn` it at a `#`
  prompt, where its trace lands in `dmesg`.
- **`pmon -p NAME -f`** shows what a RUNNING program asks the system and
  which calls failed -- the config it never found, the folder it may not
  read -- without restarting it under strace (root, or `sudo`).
- **GDB**: `make debug` (QEMU's stub) or the kernel's own, `make run
  KDEBUG=1`, which works on bare metal (`docs/guides/testing.md`).

## Configuring the build

**`build.conf`**, at the top of the tree, is how this checkout is built:
which drivers are loadable modules, then the build options. Edit it and
run `make iso`; only what a change affects is rebuilt. Some of its lines
(the last one is an example — the shipped file leaves `cmdline` unset):

```ini
e1000 = module            # a driver built as /lib/modules/e1000.ko
option hz       = 1000    # the kernel's tick rate: 100, 250, 300, 500 or 1000
option tick     = idle    # stop the tick when nothing runs (or periodic)
option highres  = yes     # one-shot timer deadlines (no = check them per tick)
option cmdline  = target=text   # boot words baked into the media
```

A value on the command line wins for one build (`make iso HZ=250`), and a
misspelt name or value stops the build rather than being ignored. The
comments in the file list every option. Some also have a **boot flag**
that overrides them for one boot without rebuilding, such as `nohz=off`
and `highres=off` — see [boot-flags.md](../reference/boot-flags.md).

**`make menuconfig`** shows all of it in a text UI: the groups on the
left, each option or driver with its value on the right, and the help
for the selected one below. Space changes a value, Enter edits a number
or text, `/` searches. **`s` saves to `build.local.conf`**, which git
ignores and the build reads on top of `build.conf` -- a change for this
checkout alone, that cannot be committed by accident. **`S`** writes the
changes into `build.conf` itself, after asking, for a change everyone
should build with. Delete `build.local.conf` to build as `build.conf`
says; a build made with it is not published by `update_server.py`.

In the menu, Enter on `cmdline` opens a checklist of every boot word in
[boot-flags.md](../reference/boot-flags.md), with what each does; the Drivers group
shows whether each driver CAN be a module (a driver that calls a kernel
function not exported to modules cannot), and refuses to make one that
cannot.

**Profiles** are named sets of options in `configs/`: `release` (no
serial debug console -- what release media are built with) and `debug`
(every sanitizer and check on, lock-order checking included).
`make iso PROFILE=debug` builds
`build.conf` plus `configs/debug.conf` and does NOT read
`build.local.conf`, so a profile build is committed files alone. In the
menu, the Profiles group loads one into the session, and `w` writes the
session's changes as a new profile. `update_server.py --publish` refuses
any other profile, `build.local.conf` and a baked-in GDB stub; it takes
`release`, but since preflight tests the build WITH the debug console, a
release-profile build is one preflight never ran, and publishing it also
needs `--force`.

### A build with no GPL code

`NOGPL=1` leaves out every program built from a port whose licence is
GPL-only -- DOOM, the Web Browser with its NetSurf engine, and ScummVM
when this checkout built it (`make scummvm`). The rest
of saunaos is MIT, BSD or Apache-licensed and can go into a closed
product with its notices, with four LGPL parts: the Indeo Video 3
codebooks (`userland/third_party/indeo3/`, FFmpeg's tables) and Nuked-OPL3
in `/lib/libmedia.so`, `umsexpand.c` in `/lib/libbase.so`, and Wine's pixel
font, a file. They stay in because a recipient can replace a shared library,
as the LGPL asks; a program linking the SDK's static `libbase.a` or
`libmedia.a` takes that duty on itself. Each port's licence is
declared in the Makefile (`PORT_LICENSE_<name>`), and the build decides
from that, so a dual licence with a permissive option (Mbed TLS) stays
in. The compiler that runs on the machine (`make native-toolchain`,
GPL-3) is never seeded under `NOGPL=1`, even when the checkout has built
it, and an image that had it loses it (`docs/decisions/build.md`).

```sh
make all NOGPL=1                         # build only
make clean && make clean-disk            # an IMAGE starts empty: an earlier
make iso NOGPL=1                         #   build's DOOM would stay on disk.img
```

`tools/runners/preflight.sh` builds `NOGPL=1` on every run and fails if anything
at all was compiled from a GPL-only port, so the option cannot rot.

## Building for Linux

```
make linux    # w16 and fontd as native Linux programs, in build/linux/root/
build/linux/root/bin/saunaos-host --frames /tmp --seconds 5 /bin/w16 /usr/share/w16/hello.exe
```

Headless for now: the window's last frame is `/tmp/window-0.ppm`. A program's
path may be SaunaOS's (`/usr/share/w16/...`) or the host's own
(`/home/you/games/doom/DOOM.EXE`), and DOS takes 64 characters of it.
`docs/design/linux-port-design.md` says how it works.

## Using it

Type `help` at the prompt, then `doc <command>` for the page — those
pages ship ON the machine, so `doc ls` reads the same file as
[commands/ls.md](../commands/ls.md) here. `doc -k <word>` searches names and
summaries, `doc -K <word>` searches every page's text.
[commands.md](../commands.md) is the same reference on the host;
[boot-flags.md](../reference/boot-flags.md) covers what you can pass on the GRUB
command line.

## Running a release

Tagged releases live on
[GitHub Releases](https://github.com/eveningworks/saunaos/releases). Each
ships two media, their source and a launcher:

| Asset | What it is |
|---|---|
| `saunaos-live.iso` | Boots with **no disk at all** — the filesystem rides in RAM as a GRUB module, and what you write to it is gone at power off. The one to try first. |
| `saunaos-usb.img.gz` | A real 512 MB disk image. `gunzip`, `dd` it to a stick, and a machine boots it — and **keeps** what you write, which the live ISO does not. |
| `run_release.sh` | Boots a download in QEMU with the right flags — nothing to clone or build. It picks whichever medium it finds beside it, so it runs an older release's assets as well as a current one. Uses KVM and virtio devices when they are there; `KVM=0` or `VIRTIO=0` before it turns one off. |
| `saunaos-<version>-source.tar.gz` | The source code those images were built from, exactly -- the tag's tree as one archive. A built image names it too, in `/usr/share/licenses/SOURCE` and in About. |
| `SOURCES.txt` | Where the upstream source of the GPL programs on the images is: GRUB, the compiler, GNU make, ScummVM. |
| `SHA256SUMS` | Verify before you `dd`. |

From either medium, `install --disk <name> confirm` writes SaunaOS to an
internal drive and makes it boot. **Both media boot BIOS/CSM and UEFI**
(Secure Boot off), and so does what `install` writes -- GPT or `--mbr`.

**On real hardware.** `dd` overwrites the device you name, completely and
without asking — check it with `lsblk` first, and check the size. Expect
the rough edges of a hobby kernel: it programs the display, USB and ACPI
directly, so it may hang partway through boot on hardware it hasn't
been tested on, and [boot-flags.md](../reference/boot-flags.md) lists the escape hatches
(`nousb`, `noahci`, `nomsi`, `nogpe`, `nokaslr`). It does not flash
firmware, write EFI variables or touch anything outside the disk you
point it at, so the realistic worst case is a disk you told it to erase.
**It is used at your own risk:** SaunaOS comes with no warranty (the MIT
licence's disclaimer applies, as to everything here), and nobody behind
this project takes responsibility for data lost or hardware affected by
running or installing it.

Releases before v0.3.0 shipped `toy-os.iso` plus a gzipped `disk.img`
instead; `run_release.sh` still understands that pair.

## Testing a change

```bash
make verify                             # the gate: runs tools/runners/preflight.sh
python3 tools/runners/gui_regress.py    # every GUI test tool as one table
```

The gate is a clean build and `make iso`, then side by side the `NOGPL=1`
build, the host checks and the gate tests that boot nothing, then the
static checks (`tools/runners/checks.py`), then four guests at once --
the boot smoke test and the ring-3 `/tests` in three shards -- then the
in-kernel suite alone, and a `git status` summary. Its header comment in `tools/runners/preflight.sh` is the list.

Writing a test is a `KTEST()` block in a `*_test.c` next to the code it
exercises. It registers itself through a linker section — no registry,
no Makefile edit:

```c
KTEST("mm", "kzalloc returns zeroed memory") {
    uint8_t *p = kzalloc(256);
    KTEST_ASSERT(p != 0);
    for (int i = 0; i < 256; i++) KTEST_ASSERT_EQ(p[i], 0);
    kfree(p);
}
```

`kernel/include/kernel/fault_inject.h` can fail the next N disk writes,
disk reads or `kmalloc` calls, which is how the error paths are tested
at all.

The tools in `tools/` drive the system headlessly — booting guests,
running the suites, reading pixels and answering "was this already
broken?". The ones worth knowing first:

| Tool | What it's for |
|---|---|
| `vm.py` | Start a headless VM and run shell commands against it, getting **text** back: `vm.py exec "fsck"`. Usually a better check than a screenshot. |
| `boot_smoke_test.py` | Fast "does it still boot cleanly", no GUI. |
| `ktest_run.py`, `usertest_run.py` | The in-kernel suite and the ring-3 `/tests` diagnostics. |
| `gui_regress.py` | Every GUI test tool, each on its own fresh disk image and VM, as one pass/fail table. |
| `gui_debug.py` | Asks the window manager what it is doing — window rects, z-order, hit-testing, damage — instead of measuring a screenshot. |
| `predates.py` | Answers "was this already broken?" by measuring: stashes the tree, rebuilds at HEAD, runs the command, restores, compares. |
| `test_history.py` | When did this check last fail or pass, at which commit, on which host? Every local test run is recorded with its log in `~/.local/share/saunaos/test-history/`, never in the repo. |

[tools.md](../tools.md) is the full reference — every script, why it
exists, and the traps it encodes — and [testing.md](testing.md) covers
driving the OS headlessly. [CLAUDE.md](../../CLAUDE.md) documents the
conventions a change is written under.

## Troubleshooting

| Symptom | Cause and fix |
|---|---|
| `grub-mkrescue not found` | Install GRUB's rescue tools (`grub-common` on Debian, `grub2-tools` on Fedora). The build looks for both `grub-mkrescue` and `grub2-mkrescue`. |
| `grub-mkrescue` fails on *"cannot find `xorriso`"* or mtools | Install `xorriso` **and** `mtools`; it needs both even for a BIOS-only image. |
| ISO builds but QEMU says *"no bootable device"* | The BIOS modules package is missing — `grub-pc-bin` (Debian), `grub2-pc-modules` (Fedora), `grub2-i386-pc` (openSUSE), `grub-bios` (Alpine). |
| No window appears (e.g. over SSH) | `make run NOGRAPHIC=1`. |
| The QEMU window runs off the screen | The window is the guest mode plus a title bar, sharing the screen with your panel, so `video=1920x1080` cannot fit *as a window* on a 1080px screen. Three trades: `WINDOW=full` (pixel-exact, no decorations), a shorter guest mode like `video=1920x1000` (windowed **and** pixel-exact — it need not be a standard mode), or `WINDOW=fit` (scaled into a resizable window, blurred font). Placement is your WM's; `-display sdl` has no position option. |
| The mouse doesn't move in QEMU | Don't add `-device usb-tablet`/`usb-mouse` by hand: QEMU routes pointer motion to a USB device once one is attached, and a PS/2 run then gets none. For the USB HID driver use `make run USB=xhci+mouse`. |
| The pointer jumps, or moves the wrong way, in QEMU running inside another VM (VirtualBox, VMware) | The default mouse is PS/2, which is relative, and QEMU feeds a relative guest by warping the host's cursor -- which the outer VM's mouse integration overrides with its absolute position. `make run INPUT=virtio` adds an absolute tablet beside PS/2 and needs no warping; turning the outer VM's mouse integration off also works. |
| Everything is very slow | `make run KVM=1` runs the CPU natively. That helps compute-bound code only — *ATA* disk I/O is ~1.9× **slower** under KVM, since every port-I/O instruction becomes a VM exit. That is ATA's penalty, not KVM's: `KVM=1 DISK=virtio` measures ~10× ATA's write throughput. |
| Drawing is slow on real hardware but fine in QEMU | Reproduce it with `make run KVM=1`. Plain `make run` **ignores guest memory types entirely**, so a write-combined framebuffer behaves like cached RAM and a whole class of graphics bug is invisible. `gfxbench` reports which mechanisms are live. |
| `disk.img` is 9 GB | It's a *sparse* file — it costs only what is actually written. `make clean-disk` wipes it. |

For breakpoint debugging, `make debug` boots frozen against QEMU's own
GDB stub, and `make run KDEBUG=1` boots with the kernel's OWN stub — the
one that also works on real hardware, over a serial port
(`kdebug=ttySN`):

```bash
gdb build/kernel.bin -ex "target remote localhost:1234"   # make debug
gdb build/kernel.bin -ex "target remote localhost:1235"   # make run KDEBUG=1
```

Both `CFLAGS` and `USERLAND_CFLAGS` carry `-g`, so the kernel and every
userland ELF have real DWARF symbols. [testing.md](testing.md),
"Debugging with GDB", has the rest.
