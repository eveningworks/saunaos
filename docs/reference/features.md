# What SaunaOS does

The long version of [README.md](../../README.md)'s summary: what is built,
how it works, and where the interesting decisions were. Ordered by
layer, from the machine upwards.

**Why this is not in the README.** It grew to a point where a first-time
reader met three screens of feature bullets before reaching `make run`.
The README keeps the pitch and the quick start; this file keeps the
depth. `docs/decisions.md` answers "why this way and not the obvious
way" for anything here, and `docs/roadmap/roadmap.md` says what is not built.

---

**Boot and hardware.** Multiboot2 via GRUB2, BIOS/CSM or UEFI (GRUB's EFI
build at `EFI/BOOT/BOOTX64.EFI` on every boot medium and install, MBR
included; Secure Boot off), with the 32→64-bit long-mode transition done
by hand. Linear RGB framebuffer falling back
to 80×25 VGA text. PS/2 keyboard and mouse sharing the 8042 through one
dispatcher, with keyboard layouts as *data files* generated from Linux's
own XKB data: 25 European layouts (`tools/gen/gen_kbs.py`'s `LAYOUTS`,
Estonian, Latvian, Polish and Romanian among them), four levels
with Shift+AltGr, and dead keys composed in the kernel behind every
keyboard driver, Windows-style. Text is UTF-8 everywhere a person types
or reads it: the GUI decodes every string (a stray Latin-1 byte draws
as its letter), a typed key is a codepoint and reaches a terminal as
its UTF-8, the Terminal's cells and the shell's line editor step by
character, and the kernel console decodes UTF-8 onto its Latin-1 font
(`?` past it). On disk too: FAT32, exFAT and SMB names
cross as UTF-16 both ways. PIT, CMOS RTC, PC speaker, MBR/GPT partition parsing.
The installed `grub.cfg` is edited from inside the OS by `bootcfg`
(grubby's shape, plus a visudo-style `edit`), checked before it is saved
-- unknown boot words, unclosed braces, a missing kernel -- with the old
file kept as `grub.cfg.bak`; `bootcfg try` boots a change ONCE through
GRUB's own `next_entry`, so a bad word costs one power-cycle. The same
model is in a window twice: the Boot Manager (each entry's words as a
checklist, the file as checked text) and System Settings > System > Boot
menu for the default, the timeout and the next restart.
On a display SaunaOS cannot set itself -- a VESA framebuffer, such as an
NVIDIA card on a BIOS boot -- the **screen size GRUB sets is chosen from
System Settings** (Display > Screen, "Restart to try") or `bootcfg
resolution`: the size is booted ONCE, a "Keep this resolution?" countdown
asks, and no answer restarts on the old size; a size the firmware refuses
is remembered and marked "not offered". On a UEFI boot GRUB sets it through
the card's GOP, so the monitor's native size (2560x1440 for an RTX's
monitor) is on offer where the VESA list stopped short.

Four block drivers behind one `block_device` registry the filesystems
never look through: legacy IDE with Bus-Master DMA and a PIO fallback,
**AHCI** off a mapped BAR5 with a per-page PRDT and interrupt-driven
completion, virtio-blk, and a RAM device — which is what a live boot
mounts, with no special case anywhere above it. The **virtio** stack
underneath is PCI
capability walking and 64-bit BAR decoding under a shared modern
transport — `virtio-blk` as the preferred disk (~**10× ATA's write
throughput under KVM**, because a virtqueue is shared memory with one
doorbell where ATA is dense with port I/O and every one of those is a VM
exit), `virtio-rng` feeding the entropy pool, **`virtio-gpu` as a real
display driver** (resource, scanout, transfer-and-flush, its own cursor
queue, and it programs the mode itself so `video=1920x1080` is honoured
rather than left to GRUB), **`virtio-input`**, and **`virtio-balloon`
free page reporting**, which hands memory SaunaOS has freed back to the
host so a VM costs what it is using -- shown as `Returned to host` in Task
Manager and `meminfo` -- with the guest's own memory numbers on the stats
queue for the host's `guest-stats`, and the host's size requests (QMP
`balloon`) met by lending it memory -- given back under pressure, before
anything is killed, when the host allows it (`deflate-on-oom`). One transport, so the
next device is a driver rather than a bring-up project. On real
hardware, **an Intel display driver** for a laptop's Broadwell GPU. It
reads the panel's **EDID** over the DisplayPort AUX channel and
**re-programs the native mode itself** — the pipe cycle, the port clock
and DP link training — rather than inheriting whatever the firmware lit;
smaller modes are placed by the panel fitter under a `system.scaling`
setting, and the resolution can be changed at runtime. It puts the
pointer on the cursor plane, **page-flips across three scanouts** so a
present never waits, and drives the backlight — `system.brightness`,
with a slider in the tray.

An **NVIDIA GTX 900 card driving a CRT** through DisplayPort sets real modes
too, nouveau's way (`docs/design/nvidia-modeset-design.md`): each size at the
rates the monitor's own limits hold, chosen in System Settings' Resolution and
Refresh rate rows, and always the firmware's picture again after a restart.
On such a monitor a full-screen DOS or Windows 3.x game gets **the screen mode
it was made for**, 640x400 at 70 Hz for 320x200, while it is in front.

Keyboards, mice and tablets from PS/2, virtio and USB all feed one
**input core** whose canonical event is evdev-shaped. Its diagnostic
(`kernel.kbdtap`, off by default) is what `kbd` prints as all four
encodings of one keypress — scancode, keycode, character, modifiers —
which is how a key that works on one keyboard and not another stops
being a mystery.

**USB**, because nothing built since roughly Skylake has a PS/2 port and
QEMU is the only reason that has not bitten yet. An **xHCI** driver —
command ring, event ring, doorbells, per-device contexts — with
enumeration on top and a **HID boot-protocol keyboard and mouse** that
register with the same input core, so they need no layout table of their
own. A **composite device binds every boot interface** (a wireless
receiver is a keyboard and a mouse on one plug), **USB2 hubs** work
(route strings, per-port power and reset, TT fields for a low-speed
mouse behind a high-speed hub), and **hot-plug** does too. Interrupt-
driven on an **MSI-X vector** where the controller offers one and on
legacy INTx where it does not, with an always-on polled backup either
way — a BIOS-reported INTx line can be plausible and dead. Two more
device classes ride on it: **USB Ethernet** (CDC ECM by class, plus an
RTL8153 vendor driver, because that adapter's ECM configuration does not
receive), **USB Audio** (UAC1 and UAC2, on an isochronous endpoint)
and **USB sticks** (bulk-only transport, as every stick speaks). A stick
is mounted at `/media/<label>` as it arrives; the tray's USB item opens
itself to show it, with Open and Eject -- a stick with several volumes
is one row with its volumes under it, each with its own Open -- and the
File Manager lists it under Drives with an Eject button of its own.
Pulling one out WITHOUT ejecting loses nothing a finished copy put on
it -- a program's files are on the stick by the time it ends, and about a
second after they were written at the latest -- and the desktop says
plainly when that happened.
`/bin/lsusb` names what is attached, from the ID database and the
device's own string descriptors under `-v`. When a device stopped answering, or a
controller lost its USB 3 ports, the next restart cuts the power for a
moment, because an ordinary one keeps both faults.
Every xHCI controller is driven, each its own bus -- a desktop board
commonly has one in the CPU and one in the chipset, and their ports all
work. xHCI only, deliberately: UHCI and OHCI are a quarter of the code and run
on nothing made this decade. `make run USB=xhci+mouse` reaches it —
attaching a USB keyboard takes the keyboard *away* from PS/2, which is
what makes its test suite self-controlling.

**Networking, and the stack is in the kernel.** A `net_device` class
with five drivers behind it — Intel `e1000`, Realtek RTL8111/8168 and
RTL8101/8102, virtio-net, and two USB adapters — and above them ARP,
IPv4, ICMP, UDP and client-side TCP. A socket is an ordinary file
descriptor: a process opens it, reads and writes it, and a spawn can
hand one to a child, which is what makes `inetd`'s handler an ordinary
filter reading fd 0 and writing fd 1. The receive path is split across
an interrupt, and a blocking receive parks on a channel with a deadline
on the socket rather than a timer per wait. The machine reaches itself at
`localhost` and at its own addresses, with no card or cable needed, and a
port nobody listens on is refused at once. A machine that is not there is
"no route to host" in about three seconds, and what a router says about a
packet reaches the program that sent it.

**Nothing invents an address.** A card comes up unconfigured and
`/bin/netd` runs at boot to give it one: DHCP with real lease *renewal*
rather than a fresh request each time, falling back to link-local when
no server answers. Naming is a file, and an interface is named by what
the card is rather than by where it is plugged in. `ntpd` sets the
clock from a server; `SYS_SETTIME` takes nanoseconds so a sync does not
land a second late.

The programs on top: `ping`, `host`, `wget` (HTTP only — there is no
TLS, and a URL naming `https` is refused by name rather than attempted),
`netctl`, `arp` (who answers for which address), `httpd` serving this machine's own filesystem to a browser,
and `netlog`, which says what this machine has connected to and which
program opened it. **`telnetd` and `tftpd` ship disabled**, because
neither authenticates and there is no privilege model here to
authenticate against; `service enable telnetd` turns one on, and
`tools/dev/remote.py` uses the pair to drive a bare-metal machine — commands,
file transfer, and replacing the kernel on its own boot partition.

**ACPI: the tables, and an interpreter behind a boot word.** The RSDP comes from the
multiboot2 tag (with a BIOS-area scan behind it), the RSDT or XSDT is
walked and every table checksummed, and the FADT and MADT are decoded —
so **the machine powers off through its own firmware's numbers**: the
sleep type from the DSDT's `_S5_` object, the port from its own FADT,
which is what makes shutdown work on VirtualBox and real hardware
instead of only under QEMU, where the old hardcoded `outw(0x604,
0x2000)` was accidentally correct. `reboot` tries the FADT's reset
register before the 8042 pulse. **The screen turns off after 10 idle minutes** (Display > Screen > Turn off the
screen after): an Intel laptop panel powers down, other hardware drops
the backlight, nothing is saved, and any key brings it back in about a
quarter of a second; `display off|on|status` does it from a shell.
**Shutting down shows what is
happening** -- the boot's logo with "Stopping services... netd (7 of 14)",
then "Saving files..." and "Powering off...", in place of the console's
log and prompt; Esc shows the log. **The power button shuts the machine
down** (except on a legacy-boot laptop with an embedded controller, which
needs AML first): the kernel enters ACPI mode at boot, takes PM1's fixed
power-button event on the SCI and sends init `SIGPWR`, and power-off
hands ACPI mode back to firmware that booted without it, so S5 takes the
firmware's own path. Both power ladders have a halt at the
bottom, and each rung logs which one ran — the machine stops either way,
so the log is the only thing that can tell you. The sleep type comes
from a byte scan of `_S5_`: a `Name` holding a `Package` of constants
is data with a fixed grammar, and the scan refuses any shape it does
not recognise rather than guessing. **The firmware's AML can be run**
by uACPI, vendored into the kernel, on by default (`acpi=noaml` turns it off): it
loads the namespace and runs its `_STA`/`_INI` methods, serves the
embedded controller (its address space and its `_Qxx` events: the lid
and brightness keys on the ASUS), takes the power button as its fixed
event, and powers off after the firmware's `_PTS(5)`, the old path kept
as the fallback, and reads the BATTERIES, the AC ADAPTER and the LID --
their charge, energy, design and cycles as kernel facts, re-read on the
firmware's Notify and every 30 s, the machine shutting itself down
cleanly at 3% on battery -- and the THERMAL ZONES: each read on its
Notify and every 5 s, a clean shutdown at its critical trip, and passive
cooling that caps every core's frequency (turbo off) by the ACPI formula
while a zone is over its passive trip; the CPU's own sensors (coretemp)
beside them; every `_PRW` device listed (`acpi --wake`), the buttons and
lid that wake from soft off armed, and the firmware's runtime GPE methods
running (`docs/design/aml-design.md`, stage 4). Task Manager shows a Temperature
device under CPU, a line per sensor with the trips drawn across it, and
the desktop says "Running hot" when passive cooling starts and "The
computer is too hot" near the critical trip -- both on by default, and off
with one switch on System Settings' Power page (`desktop.hot_notices`). `/bin/acpi`
prints the lot, the interpreter's line, and the MADT's processor list
with which cores the kernel started.

**Multi-core.** Every core the firmware enables is brought up at boot
(INIT-SIPI-SIPI), given its own GDT, TSS and stacks reached through
GS.base and `swapgs`, and made to match the boot core's control
registers and memory types; `lscpu`, `acpi` and Task Manager count it
online, and `lscpu` and Task Manager's CPU page (a line per CPU, KDE's
shape) show each core's load -- its graph gliding a pixel at a time
between samples while it can be seen (`desktop.animations`), at the
rate View > Update speed picks (High, Normal, Low or Paused); in a terminal, `top` shows a history line per core above a live process table it can sort, filter, end a process from or renice. Programs run on every core: each picks ready processes from one
run queue with its own LAPIC tick, under one kernel lock, with TLB
shootdowns when a mapping changes. Device interrupts and the kernel's
own work stay on the boot core (`docs/design/smp-design.md`). `smp=park` keeps
the other cores idle; `nosmp` and `maxcpus=N` start fewer. A kernel fault
on any core is a panic with the other cores stopped first, and `cpus`
(`/bin/cpus`, also a debug-console command) reads each core's state.
The calls that need nothing it protects -- `getpid`, `gettid`, the
clocks, and `lseek` within a file -- skip that lock, so cores making them
no longer queue behind one another, and a program reads the time from a read-only clock page every
process shares, with no syscall at all where the TSC is the clock (Linux's
vDSO shape).
`lockstat` shows how contended the kernel lock, the heap, the frame
allocator and the descriptor pool are -- takes, waits, and with `lockstat track on` hold times,
by core and by syscall or interrupt, and the calls answered without the
lock. `trace` records what every core did
-- context switches, wakeups, interrupts, page faults, syscalls, lock
waits -- into per-core rings while armed (`trace start`, or `trace run
PROGRAM` around one program), shows them as text, and dumps them for
`tools/dev/trace_view.py`, which opens them in Perfetto as a track per
core; a panic with the trace armed keeps each core's last events in the
panic record. A debug build (`option lockdep`,
on in `PROFILE=debug`) checks every spinlock and kmutex take against the
order lock classes have been taken in, Linux's lockdep, and reports an
inversion or an interrupt-safety mix once; `lockstat order` lists them.

**Memory hardening.** NX and W^X from each ELF segment's real `p_flags`,
and the kernel's own identity map is W^X too — `.text` is the only
executable range and is read-only, with CR0.WP set so ring 0 honours it.
SMEP and SMAP wherever the CPU reports them, with kernel code reaching
user memory only through copy helpers that go via the kernel's own map,
so **EFLAGS.AC is never set anywhere** and there is no STAC/CLAC window.
Guard pages below user stacks, thread stacks and kernel stacks, stack
canaries random per boot in the kernel and per exec in each program, W^X
everywhere bar a stack a program's ELF asks to run, heap red-zones behind a runtime switch, and **kernel ASLR** —
the kernel relocates itself to a random base at boot and patches ~7,400
of its own absolute references. **Programs move too**: each run gets its own
random stack, heap and mapping addresses, shared libraries and their loader included
(`norandmaps` turns it off). A mapping records whether it OWNS its
frame, so teardown cannot hand back memory somebody else is still using,
and `meminfo audit` checks every live address space against the
allocator. **Running out of memory ends the biggest process**, never
init, a kernel thread or the compositor -- an OOM killer behind a user
reserve that keeps the kernel's last frames its own. **One copy of every
program's and library's code**, however many run: read-only pages of
`/bin`, `/lib` and `/tests` come from a system image cache and are lent
to each process (`meminfo --images` lists them), and the kernel refuses
to write a read-only user page, so no process can change another's code.

**Filesystems.** [TFS3](../design/tfs3-spec.md) is the root: block groups,
128-byte checksummed inodes, hardlinks, atomic rename and truncation,
32-slot journal transactions, ext-style superblock backups, ~590k files
on a 9 GiB volume and volumes up to 16 TiB -- formatted in about a
second whatever the size, ext4-style, since a group nobody has used is
not written until it is, and with bitmaps cached rather than all held
in memory. It scales files to gigabytes through direct and
single/double/triple-indirect pointers, commits its journal with the volume's
lock dropped (a `stat` answers while a save is flushing), batches ATA flushes, TRIMs freed
blocks back to the host -- a deleted file's from a background thread, with the
volume's lock dropped, before they can be reused -- and refuses to touch a disk whose superblock
could not be read rather than destroying a possibly-good filesystem.
exFAT is the third — read-write, Unicode names, contiguous files kept
contiguous, a save leaving the old file or the new one if the power goes,
judged against the host's `fsck.exfat` and an independent
reader — so a stick from another computer mounts whatever its size.
A **CD image** (an `.iso`, ISO 9660 with Joliet's long names, or a raw
image of 2352-byte sectors -- a `.cue`'s `.bin`, told by its sync bytes) mounts
read-only straight from its file -- `mount DISC.iso /some/folder`, or
through `automountd` at `/media/<label>` -- every record bounds-checked,
the image pinned while it is mounted.
FAT32 is the second on-disk backend — read-write, with VFAT long names in any script —
and exists because `/boot` is a FAT volume the machine boots from and
could not read. It is a generic driver: nothing in it knows it holds a
bootloader, and the read-only-by-default policy lives in the mount code,
the same split Linux keeps between `fs/fat/` and an ESP in `fstab`.
ramfs is the fourth, in whole frames of RAM, and is what a diskless boot
gets for a root and what `/tmp` is. A mount table resolves a path to a
backend by longest prefix at a component boundary, so all of them can be
mounted at once. **`/dev`** is a devfs, FreeBSD's shape: the kernel's
device table as a read-only directory -- `null`, `zero`, `full`,
`random`, `urandom`, `tty`, `console`, the virtual terminals,
`stdin`/`stdout`/`stderr`, on a machine that has one `watchdog`, and
with the `fsdeps=1` boot flag `fsdeps` (every path the boot named) --
each a character device to `stat()` and `ls -l`, with its own mode.

**Graphics and GUI.** Real fonts, two ways: eight sizes of JetBrains
Mono baked to bitmaps at build time as the guaranteed fallback, and a
fixed-point TrueType rasterizer that loads a `.ttf` from
`/usr/share/fonts` at runtime — so any size works, and a proportional
face gets genuine per-glyph advances and real kerning -- from the face's
own GPOS or `kern` table, by glyph id, Greek and Cyrillic included. Text
steps by **grapheme cluster**: a letter with its accents, a family emoji,
a flag or a skin-toned hand is one character to draw, select, step over
and delete, everywhere from a text field to the Terminal's cells and the
shell's line editor, and a decomposed accent (a Mac's file names) is drawn
as the face's own accented letter. Small text is
light-hinted -- fitted to the pixel grid vertically only, the way
FreeType's light autohinter and DirectWrite do it -- so 9-14 px text sits
on whole rows instead of smearing across two. A face is a
*family*: bold is a second file, or synthesized by thickening the
regular outlines where a family has none, which is what GDI does.
Because the whole UI is font-*derived*, changing the face or size
reflows everything, live, without restarting anything.

Fonts come in **two tiers**. The session font is rasterized once by
`/bin/fontd`, a sandboxed ring-3 service, and mapped read-only into every window, so all text matches the
desktop's setting by construction rather than by each app being
careful. An app needing something that font cannot express rasterizes
it *itself*, in ring 3, with the same rasterizer — what every Wayland
client does. A GUI app's text past U+00FF (Greek, Cyrillic, box
drawing) comes from a per-process glyph cache rasterized from the face's
own `.ttf`, then the fallback list's faces in order -- Noto Sans, its
Symbols, Symbols 2 and Math, Noto Sans CJK (Chinese, Japanese and Korean;
an optional component, its Simplified Chinese member by default), DejaVu
Sans Mono (`/etc/fonts/fallback.conf`) -- then an outlined box. Fonts with
CFF outlines (`.otf`) and collections (`.ttc`) are read as well as
TrueType ones. Emoji are drawn in colour from Twemoji's
COLR layers, by SaunaOS's own rasterizer, in every app and in Character
Map; ❤ is a text heart and ❤️ (with U+FE0F) the red one, as Unicode
says -- in the Terminal's cells too. **Super+period** opens the emoji
picker at the text caret, Windows 11's shape: search, category tabs,
Recently used, and Enter or a click types the emoji into the focused
window -- families, flags and keycaps included, and a right-click on a
person or a hand offers its five skin tones. **Super+V** opens the same panel
on its Clipboard tab: the last 25 copies -- text, files, pictures as
thumbnails -- newest first with the program each came from, and the
pinned ones, which outlive a sign-out; type to search, Enter or a click
pastes into the focused window (the Terminal's own Ctrl+Shift+V too), and
each row has Pin and Remove, with Clear all keeping the pins. Character Map has an Emoji page, and typing `:hea` in a text
field offers the emoji whose names hold it. The honest
limits: the kernel console draws only the baked ASCII + Latin-1 set (a
character past it is `?`), and
kerning comes from the legacy `kern` table only, between two atlas
characters.

**Transparency.** The taskbar, Start, every menu (the desktop's and
each app's) and, by choice, windows can be glass: clear, frosted (a live
blur of whatever is behind, Windows 11's Acrylic) or the blurred
wallpaper alone (Mica), each surface at its own opacity, with windows
see-through by title bar, when inactive, always, or while dragged --
each surface choosing its own kind. A client only marks where its glass is; the compositor owns the effect,
as KDE's blur protocol has it. Off by default; Settings > Appearance >
Transparency.

**Widgets on the desktop** -- a Clock, a Note and a System monitor
(processor over the last minute, memory, the disk), KDE's desktop widgets
in shape: right-click the desktop > Add widget, and the widget lands where
you clicked, above the icons and under every window, never on the taskbar
or in Alt+Tab. Nothing moves by accident: right-click the desktop > Edit
widgets (or add one) and every widget shows its strip -- move, resize,
settings, remove, Done -- and a widget that takes no clicks (the clock)
is also dragged by itself; Done or Esc ends it. The strip is out of the way
while a widget is dragged, so it reaches every edge of the screen. Near another widget it
clicks into line -- edges, centres, the same gap, an even margin at the
screen's edges, and, resized, the other's width or height -- with a thin blue
line along what they share; Alt held, it moves freely. A removed widget comes back
with the Undo on its notice, text and all. The Note scrolls by wheel or its
slim scrollbar, which its settings can hide. Each draws in one of three looks, Glass (a frosted card),
On the wallpaper (no card, a shadow under the text) or Light (a light card
in the apps' theme): Settings > Desktop > Widgets chooses for all of them,
and a widget's own settings (from its strip or right-click) may choose
another, beside its own options -- the clock's face, 24-hour time, seconds
and date. The clock shows digits or one of three analog faces: Minimal
(ticks alone), Numerals (1 to 12) or Station (a white dial); the date stands
beside the dial on a wide card, under it on a tall one, and not at all on a
square one. Where they are is kept in `~/.config/desklets.conf`; the Note's text
in `~/.local/share/desklets/`. Each widget is a plugin
(`/lib/desklets/`) that Software can remove and add back. A widget wholly
behind windows uses no processor time to draw, and a clock without seconds
is drawn once a minute. The program that draws them runs only while there is
one -- "Desktop widgets" among Task Manager's background processes.

**The taskbar** sits on any screen edge -- bottom, top, left or right, a
column of icons on a side, or of labelled rows once it is widened (Taskbar
> Width) -- and, with Lock the taskbar off (its right-click menu), its
inner edge drags to make it taller or wider; it can auto-hide or dodge windows,
returning when the pointer reaches its edge (Settings > Desktop >
Taskbar > Position). It lists windows in the order they opened, drag to
reorder, labelled or icon-only, left or centred, floating or not. Windows
of one app combine into one counted button always, only when the strip
is full (the default) or never (Settings > Desktop > Taskbar > Combine
buttons); what still does not fit sits behind an overflow button whose
list raises it. **An app's progress shows on its button** -- a bar where
the running pill sits, amber when paused, red on an error, a sweep while
the size is unknown -- as File Manager's copies, the Web Browser's
downloads and Software's Updates page do, and a count of what finished while the
window was in the background; Windows' taskbar progress and KDE's job
badges. **A window that wants you lights its button**: it flashes amber
three times, then stays amber until the window is focused, and an
auto-hidden taskbar comes out until then -- an app asks
(`uapp_request_attention()`; the Terminal on a bell while you look
elsewhere), and a new window from an app you are not using does not take
the keyboard but opens behind the one you are typing in, its button lit
(focus stealing prevention; a window the desktop launched, or one the
focused app started -- `open FILE` in a Terminal included -- still comes
forward, and an app already open is raised by the same rule). Settings > Desktop > Taskbar >
Attention picks the look (flash then stay, stay lit, keep flashing, off),
its colour (amber, the accent or red) and whether a hidden taskbar comes
out; Appearance > Windows sets focus stealing prevention Off, Normal or
Strict; the Terminal's Bell (Options > Shell and tabs) lights the button,
also flashes the window, or does nothing, and a bell in a tab you are not
looking at puts an amber bell on that tab until you select it. **The wheel
scrolls the window under the pointer**, focused or not, and neither raises
nor focuses it. **A middle-click or Shift+click on a button opens a new window**
of its app (a single-instance app comes forward instead). **A right-click
on a button opens its app's jump list**, KDE's task-manager shape: the
app's Tasks (Notepad, Terminal and the Web Browser's New window, System
Settings' Display, Sound and Network, the File Manager's Recent and
Recycle Bin), the files pinned to the list under Pinned, the five files
it opened last under Recent Files -- a file row's pin button (shown on
hover) pins or unpins it, Delete removes or unpins the highlighted one,
and a file's own right-click offers Open, Open file location, Pin to (or
Unpin from) this list and Remove from this list -- then Pin, the window's controls under More, and Close; a pin
with no window lists the app in place of More, and a grouped button's
ends in Close all N windows, its windows staying the left click's list. A file dragged
onto a button and held there for a moment brings that window forward
to drop into; the strip itself takes no drop. A window's menu and a grouped button's list offer
**Close all N windows**: each is asked as Close asks one, and any that
stay open (Notepad asking to save) are named on a card after a few
seconds, with Show it and Force Quit.

**Show desktop**: Super+D, or the thin strip past the clock, minimizes
every window, and the same again brings them back -- Windows' Win+D.
Super+1..9 act on the taskbar's Nth button as a click does (pins
counted), and holding Super shows the numbers on the buttons.
Super+A opens Quick Settings and Super+N the notifications and calendar,
Windows 11's keys; the same key again closes it.

**Title bars have five looks** besides the theme's own (Settings >
Appearance > Windows, `desktop.titlebar`): Blue, Light and wide, Soft
grey, Dark and Classic, changed on every open window at once.

**A theme can draw the controls too**: Settings > Appearance > Theme >
Classic 95 turns windows, menus, lists, tabs, buttons, sliders, fields and
scroll bars into its grey bevels, in its pixel font, on its teal desktop, over a
28 px taskbar with a labelled Start button and cascading menus; picking another
theme gives your wallpaper, corners, taskbar and font back. A theme is a text file
anyone can write (`docs/design/theme-design.md`), and the Theme Editor changes all
of it: colours, the window frame, sizes, and on its Parts page how each control is
drawn in each state, layer by layer, with one drawn large.

**Start has two layouts** (Settings > Desktop > Start > Layout,
`desktop.start.layout`), in any theme: Panel, or Menu -- Programs, Favourites,
Documents and Settings as menus that open beside each other. Typing in either
one searches.

**The title bar's app icon** opens the window menu (Minimize, Maximize,
Fullscreen, Move, Size, Always on Top, Close); double-click it to close the window,
as on Windows. Double-clicking the rest of the title bar maximizes.

**Alt+Tab** shows every window as a live thumbnail, most recently
used first, with the previous one picked: Tab and Shift+Tab (or the
arrows) move the pick, releasing Alt switches to it, Esc cancels, and a
click on a thumbnail switches at once. A quick tap swaps to the last
window without drawing the card. Minimized windows come last, and
**Alt+`** walks only the focused app's windows.

**Snapping**: drag a window to the left or right edge for that half, into
a corner for a quarter, or to the top to maximize; a see-through sheet in
the accent shows where it will land. Super+Left/Right take a half,
Super+Up and Super+Down walk a half to its quarters and back, maximize,
restore and minimize. Resting on Maximize opens **Snap layouts** -- six
layouts (halves, half and quarters, quarters, thirds, two thirds) whose
zones are targets (Super+Z by keyboard). After a half, or a zone of a
layout, **Snap Assist** fills the rest with the other windows to pick
from. Dragged off its zone, or restored, a window comes back at its own
size.

**Notifications** come through one service: any program -- a window
or none, `notify` from a shell -- puts up a compact card above the tray
(icon, title, body, link-style actions, a line that runs out with its
time and holds while pointed at), and the card times out into the
history in the **clock's card**: a click on the clock opens the
notifications beside the calendar, and a dot by the time says something
arrived unseen. The card has Clear all, each row's x (a click on a row
opens what it was about), and **Do not disturb** as a capsule -- a click
turns it on, its status says until when, and its chevron offers for 1
hour, for 4 hours or until turned off; while it is on, the clock shows a
bell-slash. Critical ones (a remote desktop request, the windows a Close
all could not close) show under Do Not Disturb and stay until answered.
Crash, screenshot, USB eject and Undo cards are notifications too.
Settings > Desktop > Notifications sets each app to On, History only or
Off.

**Quick Settings**: network, volume and brightness are one tray
button, opening a card of capsule toggles, each saying its state in words
-- the network ("Wired", its address; a click takes the adapter down or
up), the keyboard layout (its name; a click takes the next one), remote
desktop, the screen keyboard, transparency -- with the volume and
brightness sliders under them, and Edit, Screenshot, Settings, Lock and
Power as round buttons at the top. **Edit** (the pencil) turns the card
into a list of every toggle: drag one by its grip into order -- it lifts
and follows the pointer while the others slide out of its way, and
glides into its place when let go (instant with animations off) --
switch one off to hide it (Alt+Up/Down and Space from the keyboard), Reset to
default -- kept per person. A toggle's chevron (and a slider's) opens
that flyout as a page in the same place, under a header with Back. Every
tray card opens at the screen's right edge at one width, so they line up,
and notification cards step aside while one is open. Settings > Desktop >
Tray > Quick Settings off gives each its own icon again. On a laptop
the BATTERY joins the group: its fill is the charge, a
bolt while charging, amber under 15% and red under 5%; the card's header
says "78% · 4 h 53 min left" and opens a Battery page (the charge bar,
power draw, energy, health, the pack); "Battery low" goes up once at 10%.
**The lid**: closing it locks and turns the screen off -- Settings >
Power offers turning the screen off only, shutting
down or nothing -- and opening it turns the screen back on.

**One size for everything**: Settings > Display > Size makes the whole
desktop 100%, 125%, 150%, 175% or 200% -- text, title bars, the
taskbar, icons, menus, gaps and the pointer -- with a sample window over
the slider at the size it would be. A new machine starts at the size that
suits its screen, worked out from its resolution and its width in
millimetres and marked Recommended; once you pick one, yours stays. Open
windows grow with it, and the pointer is redrawn art at every step.
**Text size**, the slider under it, enlarges text alone: 110%, 125% or 150%.
First-boot setup shows it too (Appearance). Notepad and Terminal can have a
text size of their own.

**System Settings** is a searchable sidebar of categories -- Display,
Sound, Network, Appearance, Desktop, Input, Power, Time & Locale,
Storage, Shortcuts, System, About -- with only the open one's pages
listed under it (a click on a category opens its first page; a category
of one page is one row), and the page under a fixed header ("Appearance
> Effects", its description). Settings come as cards, grouped under
section headings where they belong together; on/off is a switch, a few
short names side by side, a number on a short range a slider with its
value, a minimize effect a picture. Changes wait: each changed row wears
a dot, and a floating bar says how many are not applied, with Reset and
Apply; leaving the page asks first.

**Shortcuts** (System Settings > Shortcuts): each action's keys are
keycaps -- click one to press a new combination for it, its x to remove
it, + to add another. A key another action already uses asks first
("Super+E is already used by File Manager.", Cancel or Use it here). A
row that differs from its default shows an undo button that puts that one
back; Restore defaults beside the title puts back every one. A shortcut
left with no key while its default has one is stored as `none`.

**Configuration Editor** (Start > System): every setting and every
kernel fact as one dotted tree -- what `config get` walks -- branches on
the left, the chosen branch's values in a table with where each comes
from (You, Machine, Default or Kernel), and the details under it: label,
description, each layer's value, what it accepts and where a change is
saved. Edit value... (Enter, or a double-click) is checked as `config
set` is, and a refused value keeps the dialog open with what would be
accepted. A person's own value is saved in `~/.config` and Reset to
machine's removes it; a kernel setting edits as System Settings does;
a machine-wide value edits after the administrator prompt; facts are
read-only. Find (Ctrl+F) lists
every name or value holding the text. A right-click on a value or a
branch selects it and opens its menu; a double-click on a branch opens
or closes it, as in every tree on the desktop.

**Process Monitor** (Start > System): what every process asks the
system, live -- Sysinternals' Process Monitor in shape. Each file,
process, settings, network and IPC call is a row with its time,
process, operation, path, result and how long it took; class chips
count each class and pick one, filter pills ("Process is notepad",
"Result is not SUCCESS") narrow the rows, and the selected event's
Properties sit on the right (the call, the process that made it, its
parent and user). A right-click on a cell includes or excludes its
value; Find (Ctrl+F, F3) goes to the next event holding a text; Ctrl+C
copies an event, Edit > Copy shown events every row. Capture (Ctrl+E)
pauses and resumes, Autoscroll keeps the newest in view, and File >
Options sets how much history is kept (32 MiB by default; the oldest
go first). It is an administrator's tool: it asks to run elevated, as
Disks does, and only one monitor runs at a time (`pmon` or this).

**Pinned taskbar apps**: File Manager, Web Browser and Terminal are
pinned to the taskbar out of the box. A pin is its app's icon until the
app runs; then the app's window button stands in its place. Unpinned
windows follow the pins. Right-click a window's button (or an app in
Start) for Pin to taskbar, and a pin's jump list for Unpin from taskbar; drag a pin
to reorder them. The order is kept in `~/.config/start-menu.conf`.

**Start's search** finds apps, settings and their pages, Windows 11's
shape: a Best match, then Apps, then the first few Settings with the
page each is on and a row opening every match in System Settings
(`settings --find`). A sum is answered as the best match -- type
`1920*1.25` for `= 2400`, `249-15%` for `= 211.65`; Enter copies it,
Ctrl+Enter opens Calculator.

**The Calculator** takes a whole sum -- precedence, brackets, `^`, and a
percent of what is before it (249 − 15 % is 211.65) -- and shows it above
its answer, in the locale's digits; a larger window is larger keys. An answer carries on at full precision
(1 ÷ 3, then × 3, is 1). The History panel (Ctrl+H) keeps the last 100
sums, shared by every open Calculator and kept across restarts in
`~/.local/state/calculator/history`; click one to use it again, right-click
to copy it. Ctrl+C copies the answer and Ctrl+V types a sum. An answer from
10¹⁵ up or under 10⁻⁶ is shown with its power of ten. **Scientific** (Ctrl+2,
or the switch; Ctrl+1 is Basic) opens twenty keys beside the same pad:
sin, cos and tan in degrees or radians, ln, log, roots, powers, `n!`, π, e,
EE, rand and Ans, with 2nd for the inverses. The letters are Windows'
Calculator's: `s` `o` `t` `n` `l` `p` `q` `@` `r`. **Programmer** (Ctrl+3)
counts in whole numbers of 64, 32, 16 or 8 bits, signed or not, with C's
precedence and wrapping: AND, OR, XOR, NOT, shifts, rotates, `mod` and Swap
(the bytes the other way round), typed as C writes them (`&` `|` `^` `~` `<`
`>`). The number shows in hex, decimal and octal at once -- click one, or
press F5, F6 or F7, to type in it -- and as its bits, a click on one turning
it. Paste takes C's numbers (`0xFFFFF000UL & ~0xfff`), and a number on show
goes along from one mode to the next.

**Windows reopen where they were**: each app's size and position, and
whether it was maximized or snapped, are kept in `~/.config/windows.conf`,
written when a move, resize, snap or maximize ends and at close. A
window's menu has **Forget Saved Position**; Settings > Appearance >
Windows > Remember window size and position turns it off.

**Move and Size from the keyboard**, from a window's menu or Alt+F7 and
Alt+F8: the arrows move the pointer 8 pixels a press (1 with Ctrl) and
the window or the picked edge follows it, as does the mouse with no
button held; Enter or a click ends it, Esc puts the window back. A
window that reads keys by position (a DOS program, a game) keeps Alt+F7
and Alt+F8 for itself; its window menu still has Move and Size.

**Always on Top**, from a window's menu or Ctrl+Super+T: the window
stays over every other while focus moves as ever, and its taskbar button
carries a pin. A program can ask for it too -- Windows 3.1's Clock does.

**The tray's flyouts are one card**, drawn by one kit: network (the
adapter's state, a switch that takes it down, live traffic, its
address, Copy / Renew / Details), volume (each application, the output
device as a choice, Mute all) and brightness (the panel, its mode,
Scaling). The **on-screen keyboard** floats over the desktop, dragged by
its bar, and docks full width with one button.

**Restart, Shut down and Exit to shell are one Leave page**, KDE's
shape: big buttons over the desktop dimmed and blurred, "Restart into"
any other GRUB entry, and **every app is asked to close first** -- one
still open after a few seconds (Notepad asking whether to save) is
listed, with Cancel back to it or "Shut down anyway". Nothing acts on a
timer.

**Every process says who it is.** The desktop, its apps and the shells
run as `user` (uid 1000, in `wheel`), the services as `root` -- Unix's
uids, read by `getuid()`, `id` and `whoami`, named in `/etc/passwd` and
`/etc/group`, shown by `ps --user` and by Task Manager (a User column
and View > Show: all, my or system processes).

**Administrator rights are asked for, never setuid.** The calls that
change the machine -- partitions, formats, mounts of the system's own
disks, the boot loader, the clock, driver modules -- are root's; the
person at the machine keeps power off, screen off and removable drives
without asking. Everything else goes through `privd`, a root broker
(polkit's and UAC's shape): Disks, the Installer, Software, Boot
Manager and Crash Test restart elevated, Date & Time, Device Manager and
Task Manager ask for one action, and `sudo` runs one command -- after
an Authentication Required dialog the desktop draws and no app can.
A signal reaches only its sender's own processes. **The computer's own
settings are an administrator's**: System Settings marks each with a
shield, and Apply asks once, the prompt listing every change ("Time
zone: Helsinki -> Stockholm"); the Configuration Editor and `config set`
ask the same way. A person's own settings, and the volume, brightness,
screen mode and scale for the person at the machine, never ask.
`/etc` and `/var/lib` are root's alone: the desktop's icon positions, the
themes you make and your saved network shares (`~/.config/mounts.d`,
yours alone) are kept in your own home; a program's volume and a sound
card's format go through `privd` without asking; remote desktop -- its
password in a root-only file -- a network card's saved settings and
Device Manager's Disable ask an administrator, Remote Desktop's page
once per Apply with a row per change (its password replaced, or removed
with Remove beside the field). Only root takes a device off its driver,
and only root or the person at the machine switches a network card on or
off (`sudo netctl` from a remote shell).

**The network's services are not root.** `netd` and `ntpd` each run as
an account of their own, inside a sandbox their service file declares,
holding the one administrator power they need -- the network's
configuration, the clock -- and a saved network share is served by a
process running as the person it belongs to (`ps --user --sandbox` shows
each). A bug in reading what a stranger on the network sends reaches
that service's own folder, not the machine. The remote desktop server
is sandboxed, still as root.

**A password, a login screen and a lock -- when you want them.** With no
password the computer starts straight to the desktop. Set one (Settings >
Users, first-boot setup, or `passwd`; kept by `privd` in `/etc/shadow`,
yescrypt) and it starts at a login screen drawn by a `greeter` account,
`sudo` and the Authentication Required dialog ask for it -- or, if you
choose so on Settings > Users, the dialog asks just Allow, always or for
a few minutes after the password -- Win+L or Start's Lock button locks the
desktop and the screen saver locks it when it ends, and Sign out on the
Leave page goes back to the login screen. The text terminals and telnet
ask too -- `/bin/login` -- whenever no session is on or it is locked
(`docs/design/users-design.md`, stage D2). The login screen switches keyboard
layout from its bottom-left Keyboard button, shows the network -- a
Network button beside Restart opens its state and address -- every
password field has an
eye that shows what was typed and a mark while Caps Lock is on, and signing in or out goes straight from
one screen to the next without the text console flashing between.

**Several people, one at a time.** An administrator adds and removes
the people who use the computer -- Settings > Users' Other accounts, or
`user add` / `user remove` -- each with a full name, an account name made
from it, Standard or Administrator, an optional password and a home of
their own made from `/etc/skel`. The login screen lists everyone
bottom-left with the person who signed in last in the middle, as
Windows 11's does; one session runs at a time (`docs/design/users-design.md`,
stage D3a). Each person keeps their own pointer speed, scrolling,
keyboard layouts, fonts and display scale: signing in applies theirs,
and the login screen and the next person start from the computer's
(stage D3c). The clipboard is the session's too: signing out empties it
and its history (all but the pinned copies, kept in the person's home),
and no other account's program can read it while it is on. A Standard account is asked rather than refused: whatever an
administrator would approve -- a setting with a shield, an admin tool, an
account change -- opens the same dialog with an Administrator drop-down,
and one of them types their own password there, every time; with no
administrator password set, the dialog says so and the change is
refused (stage D3b2b).

**Files have owners, and the kernel checks them.** Each file on the
system volume carries an owner, a group and Unix permission bits, and
every path a program names is checked against them -- owner, group,
other; search on each folder above; the sticky bit on `/tmp`; root reads
anything and runs only what is executable. The desktop owns its home, `/home/user`, where
its look, region and shortcuts live (`~/.config`, over the machine's in
`/etc`, which `config --machine` sets); the accounts, the services, `/bin` and
`/lib` are root's, so changing them takes `sudo` or an elevated tool.
`chown`, `chmod`, `umask` and `stat` show and change them; a USB stick or
a network share belongs to the person at the machine. The checks are
enforced; `fileperm=permissive` makes them LOG what they would refuse
instead (`docs/design/users-design.md`, stage C).

**Four virtual terminals, Ctrl+Alt+F1..F4**: the desktop on F1 and a
text console with a shell of its own on each of F2-F4 -- a `login:`
prompt instead while the login screen is up or the desktop is locked -- started the first
time it is shown and restarted on a cleared screen after `exit`. The
kernel takes the keys ahead of the desktop -- Windows' secure attention
shape -- so a desktop that has stopped answering can still be left, and
Ctrl+Alt+F1 brings it back as it was. Each VT keeps its own screen and
its own history (Shift+PageUp/PageDown).

**Screenshots are an overlay**, GNOME's shape: PrtSc freezes and dims
the screen under a pill -- Region (a crosshair; drag, with the size
beside the pointer, then resize by its handles), Screen, Window (the one
under the pointer), the pointer, copy to the clipboard, a delay -- and
the shutter leaves a card in the corner with the picture and Open / Copy
/ Folder / Save as (the shared chooser; a copy, as .qoi or .png). `/bin/screenshot` does the same
from a shell.

**DOOM fetches its own game data**: with no IWAD its window offers
Freedoom (free, BSD) or id's shareware episode, downloads the one chosen
-- following GitHub's redirect, unpacking Freedoom's zip -- and refuses
anything that does not match its pinned SHA-256; "Use a file..." takes
one you have. A launcher page shows the data's own title picture, Start
and the keys, and **F1 in a level** puts the same key sheet over the
paused game; F1 again is DOOM's own help.

**ScummVM plays classic adventure games** (an optional component, from
`make scummvm`): ScummVM 2026.4.0 on its own SDL backend, over SaunaOS's
SDL. With no game yet, the Start menu's ScummVM offers the four freeware
games -- Beneath a Steel Sky, Flight of the Amazon Queen, Lure of the
Temptress and Drascula with its music -- on the same card DOOM uses,
several at once; each is checked against ScummVM's published SHA-256,
added to ScummVM's list, and ScummVM's own launcher opens. Saves and
settings live under `/home/user` (XDG's folders).

**DOS programs run** in `/bin/w16` too, a window of their own: a
`.COM` or MZ file on the same emulated CPU in real mode, DOS 6.22 and
the BIOS serviced in the host behind stubs a program can hook, and the
text screen drawn in the IBM VGA's own font -- or a program's: fonts it
loads into the VGA's plane 2, 80x50 and 80x28 text, 8-dot cells and
512-character sets (Impulse Tracker's interface). The keyboard (INT 9, INT
16h, the console's line input, Ctrl+C), the timer and interrupt
controller a program can reprogram, files on w16's drives, and a speed
like DOSBox's (`docs/design/dos-design.md`, stages 0 to 5, and the mouse): MS-DOS
6.22's own FIND, FC, SORT, CHOICE, ATTRIB, MEM, TREE, DEBUG and EXPAND run,
FCB calls and all. **Graphics**: a
VGA with CGA's, EGA's and VGA's modes -- 320x200 in 4 or 256 colours,
640x350 and 640x480 in 16, the planes and latches, mode X, the palette
-- so QBasic's SCREEN modes draw; every VGA mode is shown at 4:3 in
a 640x480 picture, as a VGA monitor showed it. **SVGA**: the VESA BIOS
Extensions 2.0 over 8 MB of video memory -- 640x400 to 1280x1024 in 256,
32,768, 65,536 or 16.7 million colours, through the 64 KiB bank or the
linear frame buffer (DPMI maps it), scrolling, page flipping, an 8-bit
DAC and the protected-mode interface -- each shown at its own size, shrunk
to fit the screen. **The mouse**: a
MOUSE.COM-compatible driver and the PS/2 BIOS, the desktop's pointer
being the DOS mouse over the picture and Ctrl+F10 locking it for a game,
kept per program as its Mouse setting (Locked: locked from its start, a click relocks)
(and **Alt+Enter** fullscreen, fitted or in whole steps, kept per program). The window has a
**menu bar** -- Program, View, Drives, Machine, Snapshots, Help -- that changes the running machine's size, screen
effect, speed and full screen at once and its sound card, memory and memory manager for the next
run, each kept per program; while a program runs the bar takes only the mouse, so Alt and F10 stay
the program's. **Drives** changes the CD while the program runs -- another disc image (the file chooser,
or the last five discs), Eject, and **Ctrl+F4** for the next image in the disc's folder (a game's
second CD) -- seen by the program at once, for that run only; the same for **drive A:**, a FAT12 or
FAT16 floppy image the program can WRITE (when the person may write the file), its disk BIOS reading
the image's sectors, Ctrl+F4 changing the floppy first; at a DOS prompt the same menu changes
the **folder drives** -- C:'s folder and every MOUNTed one (Change folder..., Remove, the last five
folders, Mount a folder...), DOSBox-X's Drive menu; Help's **Keys in this window** draws
the window's keys as keycaps (`ui/uui_shortcuts.h`); View > Reduce flicker steadies a game that erases and redraws in view (Sopwith), found out by itself; the status bar gives a graphics mode's frames a second beside the speed, and View > Frame rate (Ctrl+F11) puts the pictures a second, the speed and a 20-second graph over the picture's corner (`ui/uui_fpsmeter.h`). The window **sizes freely** and maximizes, the picture fitted at its shape on black;
a size the person chose stays across mode changes
-- EDIT's menus open with a click; the wheel reaches a program that
asks for CuteMouse's WheelAPI. **Sound**: a Sound Blaster 16 at
220h (`BLASTER=A220 I7 D1 H5 P330 T6`) playing 8- and 16-bit samples and
Creative's ADPCM through DMA, its OPL3 FM synthesizer (also AdLib's at
388h), General MIDI from its MPU-401 at 330h through the system's
SoundFont, the PC speaker and the BIOS's beep, through the sound daemon -- or, per program, a
Sound Blaster Pro 2, a Sound Blaster 2.0, an AdLib or the speaker alone, and beside it a **Gravis Ultrasound** with 1 MB,
its instrument files made from the installed SoundFont (Second Reality, Impulse Tracker and DOOM play on it). **A Tseng ET4000**, per
program (Windows 3.11's WIN.COM by default): the VGA with its megabyte and its 256-colour modes to
1024x768, which Windows 3.11's own Setup's "Super VGA" displays drive. **A 3D card**, per
program: a 3dfx Voodoo Graphics on a PCI bus that a DOS Glide game's own `glide2x.ovl` finds and
starts and draws with -- Gouraud-shaded, depth-buffered, perspective-correct, bilinear-filtered and
mipmapped textures, fog, alpha blending and the chip's dither -- its picture shown in place of the
VGA's: the 3Dfx builds of Tomb Raider, Descent II, Carmageddon, Screamer 2 and Redguard play (`docs/design/voodoo-design.md`). **32-bit
programs**: w16 is a DPMI 0.9 host and has XMS and LIM EMS 4.0 drivers (4 to 64 MB), so DOS/4GW's
protected-mode games run -- DOOM 1.9, Heretic, Duke Nukem 3D, **X-COM: UFO Defense**, **Star Wars: Dark Forces**, **Command & Conquer** and **Tomb Raider** play, and
Quake's DJGPP executable runs its demos; DPMI programs that start
others nest, so DJGPP's GCC builds with RHIDE as its IDE -- at the
machine's full speed with their code translated to x86-64 (`w16 --cycles`
sets the speed), a game's loop waiting for its timer leaving the processor idle. DOS/32A's and PMODE/W's programs run on the same host, as
in Windows' DOS box, because DOS runs as if in EMM386's V86 mode; a
program's **memory manager** can be EMM386, EMM386 NOEMS, HIMEM alone
(real mode, for programs that refuse V86 mode) or HIMEM with no DPMI host (DOS/4GW then switches at
ring 0 by itself, as on real DOS): there a program may switch the CPU itself, with its
own descriptor tables -- **unreal mode**, so **Ultima VII: The Black Gate** plays from its intro
into Trinsic with its music, as **Serpent Isle** does past its ship's landing, and DOS/32A's
and PMODE/W's own raw switch, their code translated as the rest is -- rings 0 to 3, call gates and
V86 mode under a program's own monitor too, and paging. **Windows for Workgroups 3.11 itself** runs in a
DOS window in 386 enhanced mode: `WIN` from your own installed WINDOWS folder on C:, under the default
EMM386 (which hands Windows the machine as a real one does) or HIMEM only, starts WIN386 and reaches Program Manager, driven by the keyboard and the mouse (its own MOUSE.DRV on
a PS/2 mouse at the emulated 8042; the pointer is locked to the window, Ctrl+F10 frees it) -- translated by the JIT
as DOS games are, paging, V86 mode and its ring 3 too. Its **MS-DOS Prompt** runs full screen in a virtual
machine of its own beside Windows, with our COMMAND.COM and every key, as does a DOS program named after
`WIN`, and **Alt+Enter** puts it in a window on the Windows desktop and back, its text kept both ways, and each such box, full screen or in
a window, has a mouse of its own; **Exit
Windows** returns to DOS, and a batch file goes on after `WIN`. Windows at rest leaves the processor idle: KERNEL's idle
call passes its time as a HLT would.
**A `CONFIG.SYS` on C:** loads its `DEVICE=` drivers when the window starts (and `DEVLOAD` at the prompt):
Microsoft's own **EMM386.EXE** runs under the `himem` memory manager, its EMS and V86 mode, **Commander Keen 4**
playing under it, translated (about three times the interpreter's speed). **Comanche: Maximum
Overkill** (its CD version, its disc an .iso given as its CD) flies its demo with sound: its
NovaLogic extender's expand-down stack is checked as a 386 checks one, and its Windows 95
update's `COMANCHE.EXE`, a PE whose DOS stub starts the game, runs that stub as DOS does. **Descent** (1.5,
DOS/4GW) plays with FM or General MIDI music: a DPMI program may store through its own code selector, as
DOSBox let it, which Descent's MIDI driver does. **Jazz Jackrabbit** plays from its intro, demos and
menus into its levels with sound; a DOS program finds a **486** unless its **Processor** setting makes it
a 386, and Borland's 16-bit programs set their palette and read files straight into video memory as on
a PC. A program's code is translated as it runs (the JIT) unless its **Translate code** setting is off --
Retro Launcher's Options and a program's page, or a DOS window's Machine menu, which turns it off at once. **Warcraft II** (its CD version, two discs kept as `.cue` + `.img`) plays its intro off the disc and
its **CD music** in the menus and the game: a DOS program finds **MSCDEX**, reads its disc's sectors and
plays its audio tracks -- in the image, or WAVE, FLAC, MP3 or Ogg files beside its `.cue` -- mixed with the
Sound Blaster by emulated time; a program's page in Retro Launcher has the **Its CD** row, with the disc's label and
audio tracks under it. A program that looks for
EMM386 and quits is offered **Run with HIMEM only**, which is kept for it -- **Windows 3.1**'s standard
mode too, which wants VCPI; typed at a DOS prompt, the offer starts the prompt
again under HIMEM only with its drives and runs the line again. Borland Pascal's and C++'s **16-bit protected-mode
programs** run too, loaded by Borland's RTM -- Tyrian 2.1 and Tyrian 2000 play. Real-mode
games and demos run as on a 386: Commander Keen 4, Wolfenstein 3-D, Pinball Fantasies and **Space Quest IV**
(its CD version, the narrator's speech from the disc) play, DOS's time of day counting emulated time
as a PC's BIOS ticks did, and Second Reality's
self-decrypting loader gets its single-step trap; demoscene music disks play (Future Crew's Journey 1, Pulse's
Ambrozia, System Beeps on the PC speaker). A program runs
under our own COMMAND.COM, so it can start another (EXEC) and shell
out; `.BAT` files run, with IF, GOTO, FOR, CALL, SHIFT, `%VAR%`,
redirection and pipes. **DOS Prompt** (Start, Utilities; `w16 --prompt`)
opens a `C:\>` prompt with COMMAND.COM's built-in commands -- DIR's
`/P /S /O /A`, DOSKEY's history and line editing always on, DOS's F1-F5
template keys -- and a DOS program types with the session's keyboard
layout in code page 437 (`KEYB` changes it), Alt with keypad digits
too; `MOUNT X folder` gives the window's session a drive. A `.BAS` runs
through QBasic from drive C:. Opening a DOS `.EXE`, `.COM` or `.BAT` in
the File Manager runs it. **Retro Launcher** lists DOS and Windows 3.x programs together, or either alone,
**one entry per game** -- its setup and other programs are on its page. It opens on **Home**: what ran last, your
**favourites** (the star beside Run or on a picture, Ctrl+D), then
the games, with DOS' and Windows' own tools folded away. **Add game...**, or a drop on the window, takes a folder, a
`.zip` or a CD image. **Game information**, asked for once on Home, downloads the LaunchBox Games Database's MS-DOS and
Windows 3.x part: year, maker, rating, description, box cover, and a title screen for a game never run; "Not this game?" corrects a wrong one
(`gameinfo` in a terminal). Each program has **a page**: its picture -- its own title screen, or a scene of its last run, kept as it ran --, Run, what its last run used, and its own settings on
one line that names what was changed (speed, named for a machine of the day, sound card,
memory, EMS...), each with a **?** after its name whose click opens a short explanation under it. Open DOS prompt
here is in the menu beside Run. Its folders group into **categories** you make (Folder > Category, or by dragging a folder onto one), a category's page listing its games under each sub-category,
nested to any depth (New sub-category..., Move to, or a category dragged onto another), each collapsible; folders
and categories reorder by drag, and a program can be given a name of its own
(Program > Rename). The samples are in `/usr/share/w16/dos`. **Snapshots** (Ctrl+F5) save the whole machine -- a game exactly where it
was, picture and sound -- and Ctrl+F6 lays the newest five over the paused picture with their times, to
go back to one; kept per program, the oldest giving way.

**Windows 3.1 programs run in a window of their own** (`/bin/w16`, the
shape of otvdm and Wine): an emulated 16-bit CPU in an ordinary ring-3
process, and Windows' KERNEL, USER, GDI, COMMDLG, OLECLI and the rest
written again in C. Minesweeper, Notepad, Solitaire, Hearts, Write,
Calculator, Clock (its Always on Top too), Character Map, the Windows Tutorial (its whole Mouse lesson: demonstrations played back at 3.1's pace, the drag exercise's windows moved as 3.1 moved them; its whole Windows Basics lesson to the last page, a program's second windows and captioned inner windows framed, moved, sized, scrolled, minimized and maximized as 3.1's, and its drawing on the screen shown over them) and Paintbrush (drawing, filling, text with its caret, copy and paste as a bitmap and a metafile, View Picture full screen, .BMP files; at `colors=16`, 3.11's own VGA dither) from the user's own Windows 3.11 run -- none ships -- in 3.11's own fonts
and pictures when drive C: has them, with 3.1's menus, dialogs and
Application Error box. A program's popups and dialogs open where it puts
them on its 640x480 screen -- a dialog where its template says -- and
travel with its window when that is dragged. Write's TrueType text breaks its lines where
3.11's did, to the pixel; its documents round-trip with real 3.11, and
the pictures and OLE objects in them are drawn from their stored
picture. Text copies both ways through SaunaOS's clipboard. A program can
wear the Terminal's CRT screen effect over its client area -- a scanline
per 3.1 row -- set in Retro Launcher or from its control menu's Screen
effect cascade. A program's
floating point runs on a real x87 -- the computer's own, an instruction
at a time -- so Calculator's sines and logarithms are 3.11's to the last
digit, its "Cannot divide by zero." included. Programs built for the
386 run too (32-bit registers in 16-bit code, as MSVC's /G3 made them),
with WinG's pictures, their own sound buffers (waveOut, MS and IMA ADPCM
decoded as Windows' sound mapper did) and CD-ROM drives found through
MSCDEX by their label -- DK's CD-ROM encyclopaedias start and draw their
menus, from a disc copied to a folder named after it or straight from
its `.iso`, mounted as the program starts, and play their videos (MCI's
AVIVideo device, Indeo 3 decoded by SaunaOS, with their sound). Watcom
**Win386** programs run as well -- 32-bit code in flat segments their
16-bit supervisor gets from DPMI, as on 3.1 in enhanced mode: Sierra's
Lighthouse installs from its CD with its own Setup and plays its intro,
full screen at the screen's height with its 4:3 kept. Their hot 32-bit
code is TRANSLATED to the machine's own as it runs (a JIT, the `jit`
setting; the interpreter does the rest and stays the reference): ~53
MIPS on a 2015 laptop's i5, against ~19 interpreted -- and so, since
2026-12-04, is every Win16 program's 16-bit code, and a DOS program's
under Borland's RTM (Tyrian 2.1's demo keeps real time on that laptop), and
since 2026-12-06 a DOS program's real-mode code, instruction for
instruction as the interpreter would run it -- so the faster speed
settings reach Keen, Wolfenstein 3-D and Monkey Island too. **Retro
Launcher** lists the programs found, as pictures or a Details table, with a
search box and an order (Name, Missing calls, Stand-ins, Last run... from a
header click or View > Sort by); one click opens a program's page, and which Windows
calls it uses, which w16 answers only in part and why is a window from there. The page says in
plain words whether it should run, and when the last run went wrong; that
window has Run with trace, Open the trace and Run, skipping missing calls
(answered 0, a choice per program and in Options too); a program's own INI file is
opened in Notepad or made; and a CD-ROM drive is a heading in the
sidebar (`D: DKMMSCIE`), its Type and Label set under Options >
Drives, where a drive can be a folder or a disc image (mounted while the
launcher is open, ejected as it closes); a program can have
a CD of its own (Its CD, As drive) over the drive every program has. **A program's
Help opens in Help Viewer** (`/bin/wm/apps/hlpview`): Windows 3.x
`.HLP` files read by `lib/uhlp` -- text in the file's own fonts, links
and pop-ups, pictures (bitmaps and metafiles), tables, the fixed region at a
topic's top in its own colour, Contents, a keyword Index, full-text Find,
Back, a History list under its button, a help file's own macros (its
Glossary button) and the browse sequence -- with
text you can select and copy, a right-click menu and a zoom. F1 and the Help menu reach it through
`WinHelp()`; with the Help setting at WINHELP.EXE, Windows' own Help runs
under w16 instead, at the same topic. **Windows itself is installed from
its own setup disks** -- a folder of their files, a folder per disk or the
floppy images -- by Retro Launcher's **Tools > Install Windows 3.x from
disks...** (a Disks, Check, Install, Done dialog; the launcher offers it
in a bar while drive C: has none) or `w16 --install DISKS`: each file
expanded from its COMPRESS.EXE `FILE.EX_` (`lib/umsexpand`, floppies read
by `lib/ufatimg`) into the folder Windows' own Express Setup put it in,
which `SETUP.INF` decides, its WIN.INI and SYSTEM.INI given the lines
Setup wrote, Program Manager's groups made as Setup made them, and
`C:\WINDOWS` added to the launcher's folders. **Windows' own Program
Manager runs** (`PROGMAN.EXE`): its groups -- Setup's, and one for each of
Retro Launcher's folders -- as windows inside its own (3.1's MDI: tile,
cascade, the Window menu, one maximized into the menu bar, Ctrl+F6), each
program's icon read out of its file, items dragged between groups, and an
item starting its program in a window of its own, through the desktop.
SysEdit's four files open as MDI windows too. **Windows'
own Control Panel runs** (`CONTROL.EXE`), every applet's icon in it:
Color (the schemes, a preview drawn as 3.11 drew it), Mouse (swapping the
buttons, the double-click speed), Sound (assigning WAVs, Test plays
them), Fonts (each font's sample and size on disk), Keyboard (a held key
repeats at its delay and speed in every Windows program, a USB keyboard's
too), Date/Time (Windows' own clock, while Control Panel runs) and
International (WIN.INI's `[intl]`) work; Printers, Desktop and Ports
open; Drivers lists SYSTEM.INI's and says it cannot load them.
What they change is the Windows programs' own -- WIN.INI and w16's
state, as Wine keeps it -- never SaunaOS's System Settings. In every
Windows program a dialog's control-menu box works as 3.1's did, and the
mouse wheel, which 3.1 never had, scrolls lists, drop-downs and
documents.

**A copy can keep what the file was**: `cp -p` its date, permissions and
owner, `cp -a` a whole folder with its hard links; the File Manager's
copies keep their dates, on FAT32 and exFAT sticks too, and a move to
another disk keeps everything that disk can hold.

**The File Manager** opens in Home, in large icons with thumbnails
(Options: Home, Last folder or System). **The home folder is drawn as a
page**: its title, its folders as tiles saying how much each holds, the
files opened lately, then the files kept in it as the ordinary grid. A
tile is its folder: it is selected, renamed in place, cut, copied, deleted,
dragged and dropped onto as a folder is, with the folder's right-click menu;
arrows and Tab walk tiles, rows and files, and the list half of the switch
(or two panes, or a search, or View > Home folder as a page turned off)
shows the plain listing. Home is first in its Places column, under the one
bar, beneath a **Places** heading, with the **Drives** under it, System's free space and a usage bar
under its name (dev and Temporary stay hidden unless Options > Show system drives). Its **tabs** (Ctrl+T) sit in the title bar and join the bar; each closes with its cross or a middle click, as a browser's. **One bar** across the window holds Back and Forward, the path (from a Home
chip under the home folder, its item count at the right end), a search
button, a grid | list switch and ☰, the menu with every folder command,
view and option in it; Up is Alt+Up or Backspace. **While anything is
selected a floating selection bar** says how many and how big ("2 selected
· 1.2M") and offers Copy, Move to..., Rename and Delete (Restore in
the Recycle Bin, Extract in an archive), its ✕ (or Esc) letting go; View >
Selection bar turns it off, and the path bar counts the selection instead.
**A rectangle drawn with the mouse** selects what it touches, begun on empty
space or, in the details view, on a row beside its name; Ctrl adds. The
details view **groups** by name, date, type or size,
and its **columns** are chosen, moved and resized and kept per pane. A
name clash shows the **two files side by side** -- their pictures, sizes
and dates, with "newer" and "larger" badges -- and answers Replace, Keep
newer, Skip or Keep both, for the rest too if asked. **Rename many**
renames a set to a pattern in one undoable step. **Search** narrows by
type, date and size and can look inside text files, showing the line it
found, and copies, moves and deletes run in an **Operations panel**
with the whole operation's bytes, the rate, the time left, Pause, and
the ones waiting their turn. **A dragged file shows its icon and what a
release does** -- "Move to Pictures", "Copy to Desktop" with Ctrl,
"Cannot drop here" -- over any window and the desktop alike.
**Ctrl+Shift+E** puts the keyboard in the left pane, as in Explorer.
**Hidden files** -- names starting with a dot -- come and go with
**Ctrl+H** or ☰ > View > Show hidden files, and a shown one is drawn faded,
as Explorer ghosts a hidden item; the desktop follows both.

**The Open and Save dialog every app uses is the File Manager in small**:
the same one bar (Back, Forward, the path from a Home chip, search, New
folder when saving or choosing a folder, the grid | list switch), the
places column under it with the Drives and their free space, and the
listing with no ".." row and no dot-files (**Ctrl+H** shows them). Search
narrows the folder as you type, Esc ends it; Backspace or Alt+Up goes up,
F5 lists again; Enter answers, Esc cancels, and the dialog can be resized.

**Programs and scripts run from the File Manager**, KDE's way: a
double-click on an app opens it, and on any other program or `#!`
script asks first -- "Run backup.sh?" with the script's first lines and
Run in Terminal, Run, Open in Notepad or Cancel, and "Always do this".
A file without an execute bit is offered "Allow running, and run". The
Terminal runs it in a tab of its own that stays open with the exit
status (`uterm -e`); Shift+Enter skips the question; the desktop and
`open` ask the same way, and File Manager > Options keeps the choice.

**A CD image opens as a CD drive**, Windows 8's way: double-clicking an
`.iso` or a `.cue` in the File Manager (or "Mount as a CD drive" in its menu, or
Mount in the details pane, which names the disc's label) mounts it
read-only at `/media/<label>` and goes there. The drive is a row under
This computer -- "CD", with an Eject button -- and in the tray's drives
flyout with Open and Eject; its details say which file it came from.
A floppy's FAT image (`.img`, `.ima`) mounts the same way, "Mount as a
floppy drive" -- writable when its file is -- through a loop device
(`mount disk1.img /media/x` does it by hand); another `.img` still opens
in Hex Viewer.

**Notepad** is a tabbed editor in Windows 11 Notepad's shape: a tab per
file in the title bar (or in a row under the toolbar, an option) and one
row of commands, the menus behind its ≡. The page has room around its
lines, a line-number gutter, the caret's line tinted and its language
coloured -- C, Markdown, Python, shell, JSON and settings files, each a
definition file in `/usr/share/syntax`, so another is a file and not code. Find opens out to
Replace and Replace all, with match case. Markdown files get Edit, Split
(the text beside a live preview that scrolls with it) and Read, and
buttons for headings, bold, italic, strikethrough, links, lists and code
that type the marks and take them off again. The page's text can be
selected and copied as it is shown, without the marks. Ctrl+Tab and
Ctrl+Shift+Tab walk the tabs, as in the Terminal, the File Manager and the
Browser, and in all four a tab is dragged along its strip into another
place. Ctrl+= and Ctrl+- zoom.
Undo and redo are there as in every text field on the desktop, from one
edit history in the toolkit. Undoing
back to what was saved makes a document clean again. A double click
selects a word and a triple click the line, here and in every text
field (the whole field there), Ctrl+Backspace and Ctrl+Delete delete a
word, and Ctrl+Left and Ctrl+Right move by one, with Shift selecting. View > Invisible characters shows what
draws nothing -- dots for spaces, arrows for tabs, a mark at each line's
end, and a label for a hidden character (ZWSP, NBSP, a selector's VS16,
a control's ESC) -- and names the character at the caret in the status
bar: its code point, its Unicode name and its UTF-8 bytes. Its **Options**
window (Edit > Options...) keeps tab width and
spaces-for-Tab, keep-the-indent, shown invisible characters, the text size, where
the tabs are, the line spacing, the colours, the bars, the preview's mode and side, reopening the last tabs, opening in
a tab or a window, line endings for new files, trimming and a final
newline on save, and how many recent files File > Recent keeps, across
runs. **Disk Mark**
draws the run as it happens -- four meter cards and GNOME Disks' graph
of throughput over the run, its phases marked -- benchmarks any
writable disk volume, or a folder chosen with Choose folder... (a
network share's included, the last three kept), at 16 MiB to 1 GiB or
a custom size (refusing one the volume cannot hold, and estimating the
time from the last run),
can be stopped, and keeps every run in a history compared with the one
before.

**Disks** shows every drive -- model, size, partition table, and whether it
is an SSD, a hard disk or a USB stick, by its icon and in words -- and a
map of its partitions and free space, GNOME Disks' shape. On any disk
but the system's it makes a partition in free space (a new GPT on a
blank disk), formats one tfs3 or FAT32, mounts and unmounts it under
`/mnt`, grows a tfs3 or FAT32 partition into the free space after it
and shrinks either to what its files need -- a Resize dialog with
the partition's end dragged on a small map, its filesystem following
it, as `part resize` does from a shell. tfs3 journals every move, so an
interrupted resize leaves it clean at the old size or the new; FAT32
has no journal, and both Disks and `part` warn that a resize cut short
while its data moves loses the volume -- and deletes any
that is not in use -- the others keep their numbers and names, as `part
delete` keeps them. Those changes QUEUE, GParted's way: each goes on a
pending list under the map, the map and facts show the disk as the list
will leave it, Undo (Ctrl+Z) or a step's Remove takes one back, and
Apply confirms the whole list and runs it in order, stopping at the
first step that fails. A mounted partition's facts say it must be
unmounted before it can be changed, with an Unmount beside the note, and
a greyed toolbar button's tooltip gives its reason. Any mounted volume
can be checked, and repaired when the check finds a problem, at once. A format or a
check shows its stages as it runs. Every volume is titled by its label
and says what it holds -- NTFS, exFAT, ext4, Btrfs and a dozen more,
mounted or not, recognised by signature as `lsblk -f` does.

**Software's Updates page** finishes an update that replaced a library with a
SOFT RESTART -- every program restarts, the machine does not (`reboot
--soft`; systemd's soft-reboot) -- and restarts the machine only for a new
kernel or a loaded driver. A program installed while it ran is listed
under **Restart needed**, each with its own Restart: an app closes (asked,
as its X button asks) and opens again, the desktop restarts on its own with
your apps still open,
and changed services restart with the programs. A check reads only the
files whose size, time or inode moved since it last read them -- about a
second instead of 18 under QEMU -- and **Verify all files** (`update
--verify`) reads every one, to find and repair a damaged file.

**Software** adds and removes the system's OPTIONAL COMPONENTS --
DOOM, the Web page engine (NetSurf) and the Web Browser, the compiler
and GNU make when the build carries them, Windows 3.x support, the
Chinese, Japanese and Korean fonts, the demos and `/tests` -- Windows' Optional features and ChromeOS's DLC in shape:
each is a named set of the build's own files (`data/components/`), its
licence on a badge, its size summed by the build. Store cards by
default, a list with a details pane as a view; Install and Remove QUEUE,
the footer names each change, and Apply runs them in order, as Disks'
do -- every install in one download, and "Restart to finish" when a
library in the set waits for the boot. A removed component stays removed through every update -- the
machine keeps a difference list, `/var/lib/update/components`, and
`update` leaves those files alone -- and Install fetches it back AT THE
MACHINE'S OWN BUILD, from the channel the machine was updated from,
never the channel's newest; a server that pruned that build says
"update first, then add it".
Needs= is followed both ways (the Browser goes with the engine, the
engine comes with the Browser), and with the engine removed Help shows
its pages as Markdown. **Show GPL-licensed apps**
(`software.show_gpl`, also System Settings > System > Updates) hides
GPL-licensed components' apps from the Start menu and the desktop
without removing them. `component list`, `remove` and `add` are the
same engine at a shell. **Installing chooses them too**: the Install
SaunaOS window's Software step is a checklist of the components, ticked
as the session has them, with the copy's size under it, and `install
--without demos` (or `--only-system`) is the same choice -- what is left
out is not copied, and the new machine's state says so, so its updates
keep it out.

**Character Map** finds any character the installed fonts can draw --
by name ("arrow" finds the arrows as it is typed), by `U+2192`, or by
pasting the character itself -- in a grid by Unicode block, with its
name, code point, UTF-8 bytes and which fonts have it, and a line of
text to build up and copy. Its **Fonts** page shows each family at a
ladder of sizes with its files, coverage and licence, and sets it for
the interface or for terminals. The names are Unicode's own, shipped
for exactly the characters the fonts map.

**One bar** in every app with a menu bar -- Log Viewer, Image Viewer,
Hex Viewer, Disks, Device Manager, Boot Manager, Disk Mark, Configuration
Editor, Paint, both players, Crash Reports and Theme Editor: the menus
fold behind the ≡ at the right end of the command bar, as File, Edit and
View submenus, and **Ctrl+M** (or ≡ > Show the menu bar) shows the menu
bar again -- remembered for each app (`ui/uui_onebar.h`). Device Manager's
commands (Refresh, Disable or Enable device, Export report) are on that
bar, as in Windows.

**One way in for every command**: in every app with a menu, a row's
shortcut is the key itself -- the menu, the toolbar, ≡, the right-click
menu and the key all run the same command, greyed together -- and
**Help > Keyboard shortcuts** (F1) lists exactly the keys that work,
with a filter; **Help > About** names the app and the build, with Copy
version. The Terminal's grid has a **right-click menu** (Copy, Paste,
Select All, Find, Options), Ctrl+Shift+Home and End scroll to the top
and bottom, and its Ctrl keys stay the program's.

**Hex Viewer** shows any file's bytes -- offsets, hex in groups of eight
and the text beside them, 16 or 32 to a row -- and a disk image of
gigabytes scrolls, since the file is read a page at a time and never
held. A **structure map** on the left says what the bytes ARE, recognised
by their own signature: an ELF program's headers, segments, interpreter,
notes and named sections, a DOOM WAD's lumps, a font's tables, a disk's
MBR or GPT partitions, a FAT boot sector, a QOI or BMP header; each
region's bytes are tinted in its colour, a click selects them, and the
node under the cursor follows it. A **data inspector** on the right reads
the bytes at the cursor as binary, integers of each width, floats and a
UTF-8 character in either byte order, offers the value as an offset to
go to, and copies or saves the selection. Find takes hex bytes or text,
Go to takes `0x`, decimal or `+`/`-` relative offsets, and the selection
copies as hex, as text or as a C array. It is read-only and runs in a
sandbox: it reads anything, and writes only in the person's home.

**Images are decoded in ring 3, and the kernel never sees one.** JPEG
(baseline and progressive), PNG, QOI, BMP (every Windows and OS/2
header, RLE and bit masks) and GIF sit behind a codec table keyed on
magic bytes, so a format is a row and a file rather than a branch. An
animated GIF plays in Image Viewer at its own frame delays, composited
onto one canvas a frame at a time; `/usr/share/pictures` has samples of
each. All fixed
point, since there is no floating point in either ring. Files it cannot
handle — arithmetic-coded, 12-bit, CMYK, a 16-bit PNG — are refused *by
name*, which is a different answer from "corrupt" and reads as one.
That is the opposite of the call made for fonts, which are parsed in
ring 0 because the console needs glyphs before any process exists;
nothing in ring 0 needs a picture. What proves it works is libjpeg
itself: the same source file is compiled on the host and compared
against libjpeg over a couple of hundred images, and a GUI tool checks
the framebuffer against libjpeg's decode of the wallpaper pixel for
pixel.

Double-buffered rendering with damage-region clipping, and a compositor
whose damage invariant is enforced by a verification mode that
re-renders each frame unrestricted and reports any pixel that changed
without being declared. A *client's* content is another process's
memory with no buffer-release handshake to hold it still, so those
pixels are masked out rather than judged — the difference between a
check that finds real bugs and one that reports twenty-two imaginary
ones. Apps declare a layout rather than coordinates, and a page too big
for its window scrolls. A program's windows can be a **`.ui` file**
read when it starts -- one node per line, GtkBuilder's model in a
Blueprint-like syntax -- so a window is changed by editing
`/usr/share/ui/<program>.ui` and reopening it, with no rebuild; a
mistake opens a window naming the file and line (nine programs'
windows, seven more's menus; the language is a Help page, *Window
files*). An **Options window** is one too: each row names the setting it
edits by its key in the program's settings file, which says its type and
range, and the window draws its pages as System Settings draws its own:
titled cards of named rows with switches (Notepad, the File Manager, the
Terminal, Screenshot, Process Monitor and Retro Launcher).

**Sound.** An AC'97, an Intel HD Audio and a USB Audio Class driver
behind a `sound_device` registry, and a PCM
stream that is a **mapped ring** rather than a `write()` call — a control
page plus 64 KiB of samples at a fixed address, the app writing ahead of
the hardware and the kernel publishing the play position on each
completion interrupt. Steady state costs **zero syscalls**, and the
buffer is physically contiguous so the card's descriptors point straight
into it. A consumed chunk is **zeroed before the position passes it**,
which is the one rule that makes underruns free: zero is silence in
signed PCM, so a stalled or killed app degrades to quiet instead of
looping its last third of a second. The kernel stops there — it never
mixes, exactly as ALSA's dmix, PulseAudio and Windows' audio engine
never do it in kernel space. **A USB card is the second implementer of
that registry**, on an isochronous OUT endpoint the xHCI driver grew
for it — its formats are its alternate settings and its rates its
clock's (or each UAC1 alternate's), 44.1 kHz paced as 44/45-frame
packets, the deepest sample width it offers is taken unless chosen, the samples are copied into the
driver's own packet frame because 192 bytes per USB frame divides
neither the ring nor its chunks, and unplugging it mid-playback
publishes `device_gone` so an app can tell that from being stopped.
Which card plays is the first one discovered until somebody chooses in
the tray's volume flyout, and that choice persists. **Each card has an output format** -- by default its rate
follows what plays (a 44.1 kHz FLAC takes the card to 44.1 kHz, untouched;
a second program at another rate is resampled to it), or a fixed rate,
and a width -- set in System Settings' Sound > Output, a sound device's
page in Device Manager, or `sndfmt`. Above the line,
`userland/libs/media/usnd.h` is a
codec table — WAV, **FLAC** (every depth to 32 bits, exact seeking) and
**MP3** — and the whole path from a codec to the card is **32 bits
wide**, so a 24-bit file reaches a 24-bit DAC whole and only a 16-bit
card rounds it, in its own driver. The rate, channel and width
conversion happening once in the library and never in a codec — a
sixteen-voice mixer with stereo gains, and a sink interface whose second
row is **`soundd`**: a supervised service that owns the card and mixes
every program into it, so two can be audible at once. Its callers: an **Audio Player**, `/bin/aplay`, Minesweeper's
effects, and **DOOM** — whose sound effects are WAD lumps decoded into
voices, and whose **music is OPL synthesis**, Chocolate Doom's own
emulated Yamaha chip driven by the WAD's GENMIDI instrument bank. All of
it is judged on the host: QEMU records what the *device* emitted and the
tests measure that, so a 44.1 kHz file played at the wrong pitch, a dead
DMA engine and a broken zeroing each fail a different check.

**Video** is a second codec table over the same sound path,
`userland/libs/media/uvid.h`: MPEG-1 with MP2 in `.mpg`, and Motion JPEG
or **Indeo Video 3** -- the codec of 1990s CD-ROMs, decoded by SaunaOS's
own code to FFmpeg's every sample -- with PCM in AVI. Every decoder is
written here and runs in ring 3, each picture shown when the SOUND says
its time has come, so a slow frame is dropped rather than drifting. Its
callers: the **Video Player** (a playlist, a floating bar of controls),
`/bin/vplay`, a video as a live wallpaper, and Windows programs through
w16's MCI.

**Userland.** Every ring-3 program is just a `main()`: crt0 provides
`_start` over the standard SysV stack layout, and libsys gives one typed
wrapper per syscall. The shared kernel toolkit is compiled a second time
under the C names, so a ring-3 `strlen` and the kernel's `k_strlen`
cannot diverge — and the same rule gives ring 3 the kernel's own
allocator as `malloc`/`free`, its line editor, and its ANSI parser — so
both shells agree about what Ctrl-A does, and the console and a Terminal
window agree about what `ESC[4;12H` means. `/bin/tosh`, the shell every
boot reaches, runs pipelines, `;`/`&&`/`||` lists and `( ... )`
subshells with job control, redirects each command's output, input and
errors (`2>`, `2>&1`), and runs `sh` scripts as dash does: `if`, `for`,
`while` and `case`, functions with `local`, `${x:-y}` and `${x%.c}`,
`$((1+2))`, here-documents, `test`, `printf`, `read`, `getopts`, `set -eu`
and `trap`. An unfinished command asks for its next line, and `~/.toshrc`
is read at start. What a pipeline is made of is
SaunaOS's own C, with GNU's everyday flags: `sort`, `uniq`, `cut`, `tr`,
`tee`, `seq`, `head`, `tail` (`-f`), `wc` and `grep` (`-r`, `-o`, `-w`,
`--include`), `sed` (every POSIX command, `-i`, `-E`), `expr`, `od`, `diff` and `patch` (plain and unified, whole folders, git's
patches) for text, `find` (tests,
`-o`, `-exec ... +`, `-delete`), `xargs`, `du`, `basename`, `dirname`,
`rmdir`, `which`, `file`, `hexdump`, `cmp`, `realpath` and `mktemp` for files,
`tar`, `gzip`, `gunzip`, `zip` and `unzip` for archives, with dates and
permissions kept, through pipes too,
`killall`, `pkill`, `pgrep`, `nohup` and `watch` for programs, `desktop` to
start the desktop from the console, `uname`,
`hostname`, `cal` and `tput`, `cp` and `mv` with several sources and
`-i`, `-n` and `-v`, `less` with `/` find, `date` for the clock -- `cut -c`, `tr`,
`sed` and `grep` count UTF-8 characters, not bytes. Adding a program is a
`.c` file with no Makefile edit. Beside that sits **tolibc**
([docs/design/libc-design.md](../design/libc-design.md)) — stdio, math, time,
dirent, setjmp and scanf — which is the one part of this tree that aims
to be COMPLETE rather than minimal, because its audience is code that
has not been written yet. It is also a **shared library**: the same
sources build `/lib/libc.so` (a second `-fpic` compile, the
compiled-twice pattern one axis over), the toolkit builds
the toolkit's four (`libbase`, `libnet`, `libmedia`, `libui`) beside it,
`/lib/ld-toy.so` loads what each needs into every
`/bin` and GUI program -- thread-local data in a library included, a
`dlopen()`ed one's too -- and it stays *ours* on purpose — porting
musl was sized and declined, because musl is Linux-only by
construction and the port is really a Linux-syscall-compat project
(see `docs/decisions.md`). **The machine carries its own SDK**:
`/usr/include` holds the C library's, the toolkit's and SDL's headers and
`/usr/lib` the static archives, runtime objects, linker scripts and SDL's
pkg-config files --
the same tree the host's cross compiler uses as its sysroot, mirrored
exactly so a stale header cannot linger (`docs/design/cc-design.md`, stage 0).
**A cross compiler that knows SaunaOS**: `make toolchain EXTRAS=1` builds
GCC 16.2 and binutils 2.47 as `x86_64-saunaos-gcc` on the host, whose
defaults are this OS's ABI and link line, so `x86_64-saunaos-gcc hello.c
-o hello` gives a program that runs on the machine (stage 1) -- DYNAMIC
by default against `/lib/libc.so`, as `/bin`'s programs are, `-static`
for the other kind -- and an SDL3 or SDL2 port builds with `pkg-config
sdl3` or `sdl2-config`, as on Linux.
**And C++**: `x86_64-saunaos-g++` with a shared libstdc++ (`/lib/libstdc++.so.6`,
`-static-libstdc++` for a self-contained program) -- exceptions
(found through `dl_iterate_phdr()`, so a throw crosses `libc.so`),
the standard containers, iostream and `std::thread` on POSIX threads --
and the toolkit callable from C++ (every SDK header carries `extern
"C"`; a C++ program opens a `uapp` window with a lambda for `on_draw`),
with a C++ layer over it in `uixx/app.hpp` -- a window class whose
widgets are members, a lambda per button, an `on_change` per checkbox,
switch, text field, dropdown, slider and list, a menu bar whose shown
shortcuts are its bindings, tabbed pages, timers, a message box that
answers a lambda, a `ui::Widget` subclass for your own drawing
(`docs/design/uixx-design.md`) --
over a runtime that runs constructors and destructors in glibc's order,
for C's `__attribute__((constructor))` too, in static and dynamic
programs alike (stage 2) -- and `<cmath>` whole and `import std`, because
tolibc's `<math.h>` is all of C99: every function in `double`, `float`
and real 80-bit `long double`, plus `<fenv.h>`, each one's accuracy
MEASURED in ULPs against glibc (within 1 for nearly every elementary
function; `fma`, `fmod`, `remquo` and the rounding family exact) and
`sin(1e22)` right to the last bit (`docs/design/libc-design.md`, stage 13).
**And the compiler ON the machine**: `make native-toolchain` builds the
same GCC and binutils to run on SaunaOS, and an image made after it has
`cc`, `c++`, `as`, `ld` and the rest in `/usr/bin` -- `cc hello.c -o
hello && ./hello` and its C++ twin, compiled, assembled and linked on
the machine, with output matching the host's build line for line
(`docs/design/cc-design.md`, stage 3) -- and GNU make in `/usr/bin` beside it,
so a Makefile builds there too: header dependencies, `touch` then
`make` rebuilding only what changed, `make clean`, `make -j2` through
the job server and `make -O` grouping each job's output (fcntl record
locks), with every step running the same commands the host's make does
-- and a header edited within the same second as its object is still
newer, file times on the system disk and in `/tmp` being finer than a
second (stage 4). `ar` makes static libraries there too. And it was
put to GCC's own tests (stage 5): the whole `gcc.c-torture/execute`
suite and libstdc++'s run tests, 5,154 cases compiled on the machine,
every object byte-identical to the cross compiler's, each of the 39
failures named -- and 18 of them fixed since, in the OS rather than the
compiler (a stack that grows for any frame, merging mmaps, a stdio
overrun, `/dev/null` and `/dev/urandom`, an exact `strtold`). Opt-in: a default image carries no compiler, and
a `NOGPL=1` one never does. `/bin/sh` is dash, in every image.

**Syscalls.** One table maps each number to its handler, and the handlers
live with the subsystem that owns them — the shape Linux and NT both
settled on. The same row carries what `strace` prints, so tracing and
dispatch cannot disagree about which syscalls exist.

**Introspection.** Kernel state reaches ring 3 through one self-describing
registry rather than a `/proc` filesystem: a subsystem registers a
provider for a fact, and a command formats it — `ps`, `df`, `lsblk`,
`lspci`, `lsusb`, `lscpu`, `lsdrv`, `lsdisplay`, `lsshm`, `acpi`,
`meminfo`, `pmap`, `kstack`, `tty`, `kbd`, `netctl`, `netlog`,
`crashlog`, `service`. Answering *"what did the
machine actually do?"* is treated as a first-class job, distinct from a
test asserting it did the right thing: `strace` decodes a syscall per
line, `pmon` prints every process's file, process, settings, network
and IPC calls with path, result and duration as they happen (Process
Monitor's source), `meminfo audit` compares every live address space against the
allocator, `tty` names who is holding the keyboard, and `kbd` prints a
keypress at every stage at once — PS/2 scancode, evdev keycode, the
character the layout produced, and the modifiers held — which is how a
key that works on one keyboard and not another stops being a mystery.
The log behind that last one is **off by default** and wipes when
switched off, because there is no privilege model here and a buffer of
recent keystrokes is not something to keep without being asked.


**A kernel that cannot start says so.** A crash before the ordinary fault
handlers are up -- while the kernel relocates itself, sets up memory or
looks for the graphics card -- shows "SaunaOS could not start" with what
it was doing, the fault, the function and the registers, for a phone
photo, then restarts; the next boot files the report as a boot of its own
(`crashlog --panics`). `earlycrash=` on the GRUB line provokes one. A
panic later on, over a running desktop, fills the screen the same way
("SaunaOS stopped working"), whichever of the kernel's checks raised it:
a fault, a kernel stack overflow, stack corruption, a lockup, a lock
taken twice or a subsystem used too early.

**A system that cannot finish starting offers what to do.** With neither
the desktop nor the login up, "SaunaOS could not finish starting" fills
the screen in amber: what a quick look found, the first error, and a menu
worked with the arrow keys or the numbers -- the suggested repair, a full
check, the kernel from before the last update, restart, turn off, and the
command line last. A repair looks again before it restarts
(`docs/commands/rescue.md`).

**A hung machine restarts by itself and says why.** Linux's three lockup
checks: a SOFT lockup (the kernel holding the CPU with preemption off for
20 s), a HARD one (no interrupt taken for 10 s, seen from an NMI the CPU's
cycle counter raises; when core 0 is only waiting for another core's lock,
the report is about that core) and a HUNG TASK (a process parked on a lock
or a disk for two minutes). The first two panic by default, so the report
-- the stuck code's function and a stack scan -- lands in the panic store,
and the panic restarts WARM (bus mastering off, a soft reset through
0xCF9) so that RAM, and the record, survive the reset on machines whose
firmware asks for a hard one. Behind them, Intel's
TCO watchdog (ICH9 to the 9-series PCH) resets a machine nothing feeds:
init writes `/dev/watchdog` every two seconds, Linux's device contract,
and the next boot says when the last reset was the watchdog's. `lockup=`,
`hung_task=`, `watchdog=` and `panic_reset=` on the GRUB line;
`kernel.crash soft-lockup|hard-lockup|call-lockup|hung-task` under `faultinject`
provokes each. And `screenshot --scanout` copies what the panel is
actually showing rather than a freshly rendered frame, so a fault in what
reached the screen is caught instead of repaired by the capture.
