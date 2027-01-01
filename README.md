<h1 align="center">SaunaOS</h1>

<p align="center">
  A hobby x86-64 operating system, written from scratch in C and assembly —
  built with Claude.<br>
  Boots via GRUB into a 64-bit kernel with a ring-3 desktop, networking,
  USB, sound and a journaling disk-backed filesystem.
</p>

<p align="center">
  <a href="https://github.com/eveningworks/saunaos/actions/workflows/build.yml">
    <img alt="release build" src="https://github.com/eveningworks/saunaos/actions/workflows/build.yml/badge.svg">
  </a>
  <img alt="Language" src="https://img.shields.io/badge/language-C%20%2B%20NASM-blue">
  <img alt="Target" src="https://img.shields.io/badge/target-x86__64-lightgrey">
  <img alt="License" src="https://img.shields.io/badge/license-MIT-green">
  <a href="https://claude.com/claude-code">
    <img alt="Built with Claude Code" src="https://img.shields.io/badge/built%20with-Claude%20Code-D97757">
  </a>
</p>

> [!NOTE]
> **An experiment in building an operating system with Claude, and in how
> far it can get.** All of
> SaunaOS is written by [Claude Code](https://claude.com/claude-code),
> Anthropic's agentic coding tool, except the third-party code: the ports
> under `userland/third_party/<port>/upstream/` (DOOM, NetSurf and its
> libraries, Mbed TLS, dash, cJSON, SDL 3 and sdl2-compat, FFmpeg's
> Indeo 3 tables, Nuked-OPL3, stb_vorbis, yescrypt), uACPI under
> `kernel/third_party/`, and the programs built from fetched upstream releases
> (GCC, binutils, GNU make, ScummVM): a human makes the
> design calls and decides what ships; Claude does the implementation,
> the testing and the documentation. The conventions it works under are
> in [CLAUDE.md](CLAUDE.md), and the reasoning behind every design choice
> — including the ones that turned out wrong — is in
> [docs/decisions.md](docs/decisions.md).
>
> Nobody has audited it for security, and it is sure to have holes, so
> please don't run it in production, or on a machine with anything on it
> you care about.

<p align="center">
  <img src="screenshots/readme/desktop.png" alt="SaunaOS desktop: the Start menu open over the Image Viewer, the File Manager's Home page, DOOM and a Terminal running about and df" width="98%">
</p>
<p align="center">
  <img src="screenshots/readme/apps.png" alt="SaunaOS apps: Notepad's reading view of a Markdown file, the Audio Player playing, the scientific Calculator with its history, a shaded teapot in Shapes, and the Clock, System and Note widgets on the desktop" width="49%">
  <img src="screenshots/readme/multitasking.png" alt="Four windows in quarters: ScummVM playing Lure of the Temptress, Task Manager's CPU graph with a line per core, Notepad showing Finnish, Greek, Ukrainian, Japanese, Chinese, Korean and emoji, and the Hex Viewer reading an ELF program" width="49%">
</p>
<p align="center">
  <img src="screenshots/readme/retro.png" alt="DOS programs: Retro Launcher's page for DOOM, with Tyrian, Commander Keen 4 and DOOM each running in a window, and a DOS prompt listing its commands" width="49%">
  <img src="screenshots/readme/classic95.png" alt="The Classic 95 theme: grey bevelled windows on a teal desktop, cascading Start menus, the File Manager, Paint, Notepad, Minesweeper and the Calculator" width="49%">
</p>

<p align="center">
  <a href="#highlights">Highlights</a> ·
  <a href="#try-it">Try it</a> ·
  <a href="#status">Status</a> ·
  <a href="#documentation">Documentation</a> ·
  <a href="#license">License</a>
</p>

---

## Highlights

A hobby operating system built one subsystem at a time, with the
reasoning behind each design decision written down — including the ones
that turned out wrong. It boots on real hardware and under QEMU.

- **The machine, by hand** — Multiboot2 and the long-mode switch, per-process
  page tables, NX/W^X, SMEP/SMAP, ASLR for the kernel and for programs, ACPI, and a **tickless**
  one-shot timer.
- **Real processes, on every core** — an ELF64 loader, a preemptive
  scheduler with a run queue per processor core, `init` as pid 1
  supervising services, signals and job control, threads with TLS, and
  **dynamic linking** against `/lib/libc.so`.
- **Its own filesystem** — TFS3, journaled the way ext4's jbd2 is (one
  running transaction every operation shares, and a kernel thread that
  commits it in the background), with `fsck` and
  grow/shrink, beside FAT32 and exFAT, over IDE, AHCI, NVMe, virtio or a
  USB stick; SMB shares and CD images mount too. It **installs itself** to another disk
  and **updates itself** from a build server, where optional parts --
  DOOM, the web engine, the compiler, the demos -- can be removed and
  added back (the Software app, `component`).
- **A desktop outside the kernel** — the window manager and every app run in
  ring 3: a **web browser** (NetSurf, with JavaScript, one sandboxed process
  per tab), a file manager, a tabbed terminal, Notepad, Paint, a scientific
  and programmer's calculator, an image viewer, audio and video players,
  Disks, a task manager, a Process Monitor that shows every call a program
  makes, and System Settings. Widgets, clipboard history, and themes that
  draw every control, **Classic 95** among them. Text is UTF-8 throughout,
  with colour emoji and Chinese, Japanese and Korean.
- **DOS and Windows 3.1 programs** — on an emulated 16- and 32-bit x86 whose
  code is translated to native as it runs, with VGA and SVGA, Sound
  Blaster, OPL3, General MIDI, CD images and a 3dfx Voodoo. **Retro
  Launcher** keeps them as a library with pictures and settings. **DOOM**
  runs natively too.
- **Accounts and permissions** — a login screen, a lock screen and several
  people, each with files and settings of their own. The kernel checks every
  file's owner and mode, the desktop runs as an ordinary account, and a
  system change asks first, in a dialog or through `sudo`.
- **A compiler on the machine** — GCC, binutils and GNU make run on
  SaunaOS itself, against an SDK in `/usr/include` and `/usr/lib`; SDL 2
  and SDL 3 programs open real windows, and **ScummVM** plays classic
  adventure games.
- **Networking** — IPv4, ICMP, UDP and TCP on seven NIC drivers, with DHCP,
  DNS, `wget`, an `httpd` serving the machine's own files, and a VNC
  server for remote desktop.
- **A shell that runs scripts** — functions, loops, `case`, here-documents
  and job control, with `sed`, `grep`, `find`, `diff`, `tar`, `top` and the
  rest of the everyday tools, all written here.
- **USB, display and sound** — xHCI with hubs, report-descriptor HID and
  mass storage (BOT and UAS), an
  Intel driver that programs the panel's mode itself, and AC'97, HD Audio
  and USB Audio mixed by a ring-3 daemon, with MP3 and MIDI decoded here.
- **Its own manual** — `doc ls` on the machine renders the same page this
  repository holds.
- **Tested from the inside** — in-kernel tests with fault injection, ring-3
  diagnostics, and a GUI suite that drives the desktop and asserts on pixels.

**[docs/reference/features.md](docs/reference/features.md) is the long version** — what each
of those actually is, and where the interesting decisions were.

## Try it

**Without building anything:** download `saunaos-live.iso` from
[Releases](https://github.com/eveningworks/saunaos/releases) and boot it
in QEMU — `run_release.sh`, beside it, does that for you — or write
`saunaos-usb.img.gz` to a USB stick for real hardware. It boots BIOS/CSM
or UEFI, with Secure Boot off.

> [!WARNING]
> **Running it is at your own risk, in a VM or on real hardware.** SaunaOS is a
> hobby experiment and comes with no warranty: if running or installing it
> breaks something, that is on you, not on this project. Read
> [On real hardware](docs/guides/building.md#running-a-release) first.

**From source** (on Debian/Ubuntu; [other distributions](docs/guides/building.md#dependencies)):

```bash
sudo apt install build-essential nasm grub-pc-bin grub-efi-amd64-bin grub-common xorriso mtools qemu-system-x86 python3
git clone https://github.com/eveningworks/saunaos.git && cd saunaos
make run
```

The desktop comes up on its own. *Exit to shell* in the Start menu drops
to a prompt; `help` lists the commands and `doc <command>` reads a page.

Useful additions to `make run`, combined as you like:

- `KVM=1` — much faster, where `/dev/kvm` exists
- `AUDIO=0` — no sound card; sound is on by default, through PulseAudio,
  PipeWire or ALSA, whichever answers
- `EXTRAS=1` — downloads the optional, differently-licensed extras into
  the image after showing each licence: the Doom shareware data
  (`doom`), Mozilla's CA roots for HTTPS (`ca-bundle`), a soundfont
  (`soundfont`) and a film (`video`). Name the ones you want instead,
  `EXTRAS=doom,soundfont`; a licence you answer *no* leaves that one out,
  and `LICENSE=agree` skips the questions
- `KCMDLINE="video=1600x900"` — the screen size
- `INPUT=virtio` — keeps the pointer in step when QEMU itself runs inside
  another VM (VirtualBox, VMware)

**[docs/guides/building.md](docs/guides/building.md)** has the rest — every `make run`
flag, `build.conf`, real hardware, testing a change and troubleshooting.

## Status

A hobby project under active development, not production software. The
current version is in [VERSION](VERSION); tagged builds are on
[Releases](https://github.com/eveningworks/saunaos/releases).

**Works today:** real hardware and QEMU boot, BIOS or UEFI; every
processor core; the shell; five filesystems (TFS3, FAT32, exFAT,
ramfs, and ISO 9660 for CD images), SMB shares, partitions with
resize, and an installer; the ring-3 desktop and its
apps; DOS and Windows 3.1 programs; user accounts with a login screen and
enforced file permissions; processes with pipes, signals, threads, job control, `mmap` and
dynamic linking; per-process sandboxes for the programs that parse
untrusted input; loadable kernel modules; pseudo-terminals; USB with
hubs, hot-plug, HID, mass storage, Ethernet and audio; sound on three device classes,
including DOOM with music; an Intel display driver with backlight
control; ACPI shutdown; and networking good enough for the web browser
and `wget` to fetch real pages over HTTPS and for `httpd` to serve the
machine's own files.

**Known gaps:**

- **No Secure Boot** — UEFI boots through an unsigned GRUB, so it must be off.
- **Many system calls still take one kernel lock** — programs run on every core, and the clocks, pipes, ramfs and reads of cached files run in parallel, but disk writes, reads that miss the cache and most other calls run one at a time.
- **Hardening that is missing** — no Meltdown or Spectre mitigations, and a program's own code is still at the same address on every run (its stack, heap, mappings, libraries and loader move, as the kernel does).
- **One session at a time** — several accounts, but no switching between people who are both signed in.
- Swap that pages nothing out yet.

[docs/roadmap/roadmap.md](docs/roadmap/roadmap.md) tracks all of it, and
[docs/roadmap/bugs.md](docs/roadmap/bugs.md) what is broken right now.

## Documentation

Everything under [docs/](docs/) is written as the work happens,
including the decisions that turned out wrong.

| Document | Contents |
|---|---|
| [docs/guides/building.md](docs/guides/building.md) | Dependencies, every way to boot it, build options, releases on real hardware, testing a change, troubleshooting. |
| [docs/reference/features.md](docs/reference/features.md) | What is built, layer by layer, and where the interesting decisions were. |
| [docs/architecture.md](docs/architecture.md) | Which directory holds what, and why the boundaries are where they are. |
| [docs/decisions.md](docs/decisions.md) | "Why is this built this way?", indexed by topic. **Start here when something looks odd.** |
| [docs/roadmap/roadmap.md](docs/roadmap/roadmap.md) · [docs/roadmap/bugs.md](docs/roadmap/bugs.md) | What is not built yet, and what is broken — kept apart, because they are different questions. |
| [docs/commands.md](docs/commands.md) | The command index; each page also ships on the machine. |
| [docs/guides/testing.md](docs/guides/testing.md) · [docs/tools.md](docs/tools.md) | Driving the OS headlessly, and every script in `tools/`. |
| [CLAUDE.md](CLAUDE.md) | The conventions every change is written under. |

Reference material for one subsystem lives beside it —
[driver-guide](docs/guides/driver-guide.md) and [devices](docs/reference/devices.md) for
drivers, [gui-guidelines](docs/gui-guidelines.md) for the desktop,
[tfs3-spec](docs/design/tfs3-spec.md) for the filesystem's byte layout,
[boot-flags](docs/reference/boot-flags.md) for the GRUB command line, and a design
document per staged subsystem.

## License

MIT — see [LICENSE](LICENSE), which carries the full inventory of
third-party material. In short:

- **`userland/third_party/doom/upstream/` is GPL-2-or-later** (doomgeneric). It builds
  into one binary that nothing else links, so it is an aggregation and
  the rest of the repository stays MIT. Its one GPL-3 file, `sha1.c`, is
  not compiled -- `glue/sha1.c` is ours. The Doom IWAD is **not** in this
  repository — `tools/fetch/fetch_wad.py` obtains one, under id Software's own
  terms.
- **`userland/third_party/netsurf/upstream/` is GPL-2.0-only** (NetSurf), under the
  same arrangement: it links only into `/bin/webcontent`, the page engine
  every web view runs as a separate process, and `/tests/nsmonkey`. The
  browser and the apps that show pages talk to that process over shared
  memory and stay MIT. The libraries NetSurf is built from (libcss,
  libdom, libhubbub, expat and the rest beside it) are MIT, under their
  own copyrights.
- `userland/third_party/mbedtls/upstream/` (Mbed TLS) is taken under the Apache-2.0
  side of its dual licence, and builds into `/lib/libssl.so` -- except
  in DOOM and the two NetSurf programs, which take its GPL-2.0-or-later
  option.
- `userland/third_party/dash/upstream/` is BSD-3-Clause and builds into `/bin/dash`;
  its one GPL file, `mksignames.c`, is not compiled --
  `tools/gen/gen_signames.py` generates that table instead.
- `userland/third_party/cjson/upstream/`, `stbvorbis/upstream/` and, in the
  kernel, `kernel/third_party/uacpi/upstream/` are MIT, under their own
  copyrights; `userland/third_party/yescrypt/upstream/` is BSD-2-Clause.
- `userland/third_party/sdl3/upstream/` and `sdl2compat/upstream/` are
  under the zlib License and build into `/lib/libSDL3.so.0` and
  `/lib/libSDL2-2.0.so.0`, with two parts of SDL 3 under notices of their
  own; `userland/third_party/indeo3/upstream/` is
  FFmpeg's Indeo 3 tables and `nukedopl3/upstream/` an OPL3 emulator, both
  LGPL-2.1-or-later, compiled into `/lib/libmedia.so`.
- **Some of SaunaOS's own files are adapted from other projects**, and
  LICENSE carries each one's notice ("Adapted code"): network drivers from
  the BSDs, display calculations from Intel's i915 (MIT), the Voodoo from
  MAME (BSD-3-Clause), the maths from fdlibm and musl. The JPEG and MPEG-1
  codecs are based in part on the work of the Independent JPEG Group, and
  `userland/libs/base/umsexpand.c`, in part libmspack's, is LGPL-2.1.
- **GCC, binutils and GNU make (GPL-3) and ScummVM (GPL-3) are not in
  this repository**: `make native-toolchain` and `make scummvm`, each
  with `EXTRAS=1`, download pinned upstream releases after showing their
  licences. An image made after `make toolchain` carries GCC's shared C++
  runtime, under its Runtime Library Exception. An image that carries any
  of them says so in `/usr/share/licenses`,
  an update server publishing one serves their source beside it, and a
  release says where it is (`SOURCES.txt`), GRUB's too.
- The runtime-loadable fonts in `data/fonts/` are under the Bitstream
  Vera and SIL Open Font licenses, the Twemoji emoji artwork under
  CC BY 4.0, and the baked JetBrains Mono glyphs
  in `kernel/drivers/font_ttf.c` under the SIL Open Font License 1.1.
- The bundled `pci.ids` and `usb.ids` databases in `data/` are taken
  under the BSD-3-Clause side of their dual licence; the pixel font of the
  Classic 95 theme is Wine's (LGPL-2.1-or-later), the DOS window's VGA font
  is CC BY-SA 4.0, and three Terminal
  colour schemes carry other projects' palettes (Solarized, Tango,
  Konsole).

`tools/checks/check_licenses.py` fails the build if a vendored port or a shipped
font is missing from that inventory.
