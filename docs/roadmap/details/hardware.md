# Roadmap details: Hardware

The long form of the open items in [roadmap.md](../roadmap.md)'s **Hardware**
section, each under a heading that is its item's title. A new item's details go
here too; [roadmap-details.md](../roadmap-details.md) is the index over this folder.

### A zone's fans (`_ACx`/`_ALx`), and a `_HOT` that hibernates -- no machine here has the one, nor S4 for the other

Found 2026-11-28 by the thermal stage (`kernel/acpi/uacpi_thermal.c`). A
zone may list fans by temperature: `_AC0`..`_AC9` trips and `_AL0`..`_AL9`
packages of fan devices, each switched on through its power resources --
Linux's active cooling. None of the ASUS's three zones has one (it has no
fan), so nothing here could be tested, and the zone's `_ACx` is not read.
`_HOT` asks for S4; with no hibernation it is logged once a crossing. Both
need a machine that has them first.

### The brightness keys change the panel's brightness

Found 2026-11-28 by stage 4b: on the ASUS with `acpi=uacpi`, Fn+F5/F6
raise the EC's `_Q0E`/`_Q0F`, which run and end in a `Notify()` on the
display device (ACPI's 0x86/0x87, "brightness down/up"). Nothing in
SaunaOS installs a notify handler, so the screen stays as it was. Linux's
`acpi_video` turns those into key events the desktop answers;
SaunaOS's Quick Settings already sets the panel's brightness, so this is
a handler on the display device (uACPI's `uacpi_install_notify_handler`)
that steps it -- after 4c, beside 4e's lid and AC adapter.

### AHCI/SATA driver

~~**NCQ (queued commands).**~~ DONE 2026-09-23, as a SYNCHRONOUS batch rather than the asynchronous interface this entry said it needed: `blkdev_submit_batch()` hands the device several independent transfers and waits for all of them (Linux's plug shape), and AHCI queues them as READ/WRITE FPDMA QUEUED on up to the drive's tag count, each DMAing straight into its caller's buffer. A failed round is recovered and replayed one command at a time rather than parsed out of the NCQ error log. Its one caller is tfs3's journal commit, whose contiguous journal images also go out as a few large writes now.

**Bigger batches.** Measured the same day: the queue works -- live on the ASUS's Samsung SSD with 32 tags, 0 replays, correct by the `ahci` KTEST that compares a queued batch with single reads -- and buys nothing measurable yet, because tfs3's commits carry about TWO target blocks each (1516 batches of 3035 commands creating 500 small files on QEMU; 135 of 272 under `diskbench` on the ASUS). Small-file creation took 4.5-5.2 s with the batch path and 2.9-5.0 s without; `diskbench` on the ASUS was within its own noise both ways (sequential read alone swings 140-250 MB/s within one build). What would give NCQ something to overlap: commits that carry more (the batched transaction's slot ceiling), readahead for a sequential read, and a directory scan issuing its blocks together. The per-command cost it would hide is ~100 us on QEMU's AHCI, ~75 us of it waiting for the device, against virtio-blk's ~17 us.

~~**AHCI's command wait sleeps, as `ata.c`'s does.**~~ DONE 2026-09-23. `wait_command()` parks a scheduled caller on the port's interrupt (`sleep_command()`), holding `g_ahci_lock` across the sleep. On the ASUS, `diskbench --size 32` under `stalls`: CPU held with interrupts off fell from ~1 s to ~0.17 s a run (`open` 409 -> 26 ms total, max 9.2 -> 0.36 ms; `read` 340 -> 72 ms; `write` 239 -> 72 ms; `unlink` max 9.0 -> 0.48 ms), two runs each side. Found on the way: the halt path tested `g_irq` alone, so the ASUS's MSI controller polled even from the kernel context; it tests "any interrupt" now.

**BUILT** -- `kernel/drivers/ahci.c` and `kernel/drivers/block/block_ahci.c`.
A SATA drive behind a host bus adapter carries the root filesystem, with
DMA transfers and interrupt-driven completion, on
`make run DISK=ahci`. `tools/tests/sweep/ahci_test.py` is the only thing that
exercises it, and `docs/decisions/drivers.md` carries the three design
calls (why one port is driven and every port is reported, why there is
no sector cache, why `noahci` is a precedence word rather than a kill
switch).

What is deliberately NOT built, and what each would actually need:

- **NCQ.** The real reason AHCI outperforms IDE, and it needs an
  ASYNCHRONOUS block interface rather than more AHCI code:
  `struct block_device` has no submit/complete split and every caller
  above it issues one transfer and waits. Adding slot allocation and
  `PxSACT` handling today would keep exactly one command in flight,
  which is what slot 0 already does with none of it.
- **A second drive.** The driver already enumerates and reports every
  port; what it cannot do is register two block devices, because
  `blk_active()` is singular and this OS has no `/dev`. Real mount
  points made two MOUNTS possible, not two disks.
- **A shared sector cache.** `ata_cache.c` is ATA-private on purpose
  (its header says why). Generalising it to hold a `block_device` is
  the shape, and the bar is a measurement rather than symmetry --
  virtio-blk has been uncached and faster than ATA throughout.
- **A fault-injection hook that makes the DRIVE refuse a command.**
  `port_recover()` exists because a fatal error clears `PxCMD.ST` and
  nothing restarts it, so without it one bad sector wedges the disk
  permanently -- and it is the one path in the driver that no test
  reaches. The bounds check refuses a bad LBA before the drive sees
  one, and QEMU produces no media errors. `fault_inject.h` fails a
  transfer from the KERNEL side, which is the opposite direction: what
  is missing is a way to make the DEVICE answer with `PxIS.TFES` set.

- **Hot-plug and surprise removal.** `PxIE` masks the PHY and
  hot-plug bits today, because a handler with nothing to do about the
  event is worse than no handler. It needs the block layer to be able
  to say "this device is gone" to a mounted filesystem, which is the
  same missing piece as surprise removal of a USB stick.
- **Port multipliers.** Detected and reported by signature already
  (`/bin/ahci` names one); speaking to the devices behind it is the
  part that is not built.

### NVMe / modern storage

New milestone, lightly scoped. AHCI (AHCI/SATA driver) covers SATA; NVMe is
PCIe-attached and the actual default storage interface on most real
hardware sold today, so it's the natural step past AHCI rather than an
alternative to it. A first rough breakdown:

- PCIe NVMe controller discovery -- class 0x01, subclass 0x08, similar
  shape to AHCI's own PCI discovery step.
- Admin queue + identify command -- NVMe's equivalent of ATA IDENTIFY,
  but queue-based (a circular submission/completion queue pair) rather
  than a single register-poll command.
- I/O submission/completion queues -- the actual read/write path, one or
  more queue pairs (NVMe is designed for many parallel queues, though a
  first driver only needs one).
- Backend parity with `ata.c`/AHCI (AHCI/SATA driver) -- same
  `ata_read_sector()`/`ata_write_sector()`-shaped contract so `tfs.c`
  doesn't care which backend is active, matching the pattern AHCI itself
  follows.

### ACPI + real power/timer

**Table parsing, poweroff and reset are DONE (2026-08-30).**
`kernel/acpi/` finds the RSDP (multiboot2 tag 14/15, with a BIOS-area
scan as the fallback), walks the RSDT or XSDT, and decodes the FADT, the
DSDT's `_S5_` object and the MADT. `system_poweroff()` now writes the
sleep type this machine's own firmware named, to the port its own FADT
named, which is what makes shutdown work on VirtualBox and real
hardware rather than only on QEMU; `system_reboot()` tries the FADT's
reset register before the 8042 pulse. `/bin/acpi` prints all of it and
`tools/tests/sweep/poweroff_test.py` asserts that the log line naming the parsed
path is the one that ran. The MADT half is `docs/design/smp-design.md`'s
Stage 1, so the processor list exists and nothing is started on it.

What is NOT done here is everything that needs an AML interpreter
(battery, thermal, S3) -- see `docs/decisions.md` on why the `_S5_`
byte scan is the one deliberate exception -- plus HPET, whose table is
now found and whose registration is described below.

**HPET as a clocksource, which is now a small job.** The registry
landed 2026-08-17 (`kernel/include/kernel/clocksource.h`), so adding
HPET is one file plus a `clocksource_register()` call -- a rating of 250
on Linux's scale, sitting between the PIT's 110 and the TSC's 300. What
it is waiting on is discovery: HPET is memory-mapped and its base
address comes from ACPI's HPET table, which is why this sits here rather
than beside the registry. (The alternative, hardcoding the conventional
`0xFED00000`, works on QEMU and essentially every PC chipset and was
deliberately not done -- it is a guess rather than a discovery, and the
machine it fails on is the one that is hardest to debug.) It also needs
its MMIO range mapped uncached, which the PAT work already provides.

**That blocker is GONE as of 2026-08-30.** `kernel/acpi/` walks the
tables and `acpi_find_table("HPET")` answers; `/bin/acpi` lists the
table on any QEMU machine here. What is left is a driver: read the
32 bytes the HPET table carries (base address, the counter's minimum
tick, the block id), map them uncached, work out the period from the
capability register and call `clocksource_register()`. Nothing else in
the tree is in its way.

**Its real value here is REACHABILITY, not resolution.** The TSC
clocksource cannot be exercised under plain QEMU at all: TCG does not
implement `invtsc` (it warns and clears the bit) and KVM withholds it
even under `-cpu host`, so the only way to run that path is
`python3 tools/lib/vm.py --kvm --cpu host,+invtsc`. HPET works under plain
TCG. (The ACPI PM timer now gives plain TCG a free-running clock at
279 ns, which took the urgency out of this.) Adding it would make
sub-microsecond timekeeping testable in the
DEFAULT environment -- CI and `gui_regress.py` included, where KVM is
not a given -- which is worth more than the middle rating suggests. It
would also give the CPU percentages real resolution on any machine
without an invariant TSC, where they currently round sub-tick work to
0% (see the known-issues entry).

**APIC + a clock_event_device, the other half -- DONE, and then one-shot
and tickless (2026-09-24).** The tick is a `clockevent`, on the LAPIC
timer where there is one; with a free-running clocksource (TSC or the
ACPI PM timer, which plain TCG has) it is ONE-SHOT, armed for the next
deadline, and it stops in the idle helper. Measured on a quiet TCG
desktop at `option hz = 1000`: the tick stopped ~95% of the time, ~70
timer interrupts a second, sleeps ending within ~60 us of their
deadline. `docs/decisions.md` has why it is not simply a faster
tick. What is left is listed under this milestone: TSC-deadline mode, a
one-shot PIT for machines without a LAPIC, and nanosecond waits in the
ABI (every wait is still asked for in whole milliseconds).

**Calibrate the TSC and LAPIC timer against the PM timer directly.**
**DONE 2026-11-01.** `clocksource_rate_of()` measures a counter against
the current clock in one window when that clock runs without interrupts
-- 50 ms for the TSC, 10 ms for the LAPIC timer -- pairing each reference
read with a sample on both sides and keeping the narrowest of five
(Linux's `tsc_read_refs()`). The PIT's tick-counting loops remain only
where there is no PM timer. The TSC rate is kept in Hz (`cpu_tsc_hz()`),
so the clock is no longer built from a whole-MHz figure. A KVM boot on a
Broadwell CPU model had calibrated by 0.06 s, against 0.26 s before.
CPUID leaf 15H is still not read; 16H answers where it exists.

**Leave the PIT unprogrammed when nothing needs it.** Once the tick is
on the LAPIC timer and the clock is the TSC or the PM timer -- and
calibration no longer counts PIT ticks -- the PIT's channel 0 is started
at boot only to be masked (`docs/decisions.md`, "the PIT is
masked rather than stopped"). Linux has skipped initialising it since
about 5.3 when `apic_needs_pit()` says so. Here that means `pit_init()`
only on the paths that use it: no LAPIC, `nomsi`, `clocksource=pit`,
`highres=off` where the PIT is the tick. Under QEMU a programmed PIT is
also a host timer firing at its rate whether or not the guest listens,
so `tools/bench/idle_cpu.py` is the before/after. Channel 2 (the PC speaker,
`speaker.c`) is separate and stays.

### Deeper CPU idle than `hlt`: MWAIT C-states from a per-model table, Linux's `intel_idle` -- judged by RAPL's package energy

The idle loop halts, which is C1. On Broadwell the package reaches C6
and deeper only when every core asks for it with `MWAIT` and a C-state
hint. Linux's `intel_idle` carries a per-model table of hints, exit
latencies and target residencies (`bdw_cstates`) and picks the deepest
state whose residency fits the time to the next timer -- which the
tickless idle already knows. No AML is needed, unlike ACPI `_CST`.

TCG does not model `MWAIT`, so this is judged on the laptops. The
instrument is RAPL's package energy counter (`MSR_PKG_ENERGY_STATUS`)
sampled across an idle minute, before and after; the package C-state
residency MSRs say where the time went.

### CPU frequency scaling without HWP: ratios from `MSR_PLATFORM_INFO` into `IA32_PERF_CTL`, `intel_pstate`'s legacy mode

HWP -- the CPU choosing its own frequency -- arrived with Skylake, so
neither Broadwell laptop has it. `intel_pstate` still drives these parts
without ACPI: minimum and maximum non-turbo ratios from
`MSR_PLATFORM_INFO`, turbo from `MSR_TURBO_RATIO_LIMIT`, and a target
ratio written to `IA32_PERF_CTL` from a load estimate each sample. The
ACPI `_PSS` route (`acpi-cpufreq`) is often in SSDTs the firmware loads
dynamically from `_PDC`, which needs AML execution this kernel does not
have. Same instrument as the idle item: RAPL energy under a fixed
workload.

**What it would buy is POWER, not speed -- measured on the ASUS
2026-10-31** with `lscpu`'s frequency block (read-only, `cpufreq.c`).
The firmware leaves `IA32_PERF_CTL` at ratio 20, the Core M-5Y10c's
top turbo for one and two busy cores (base 10, lowest 5), SpeedStep
enabled, turbo available; APERF/MPERF gives 1995-1996 MHz busy, and six
back-to-back `spin_test` runs took 18.7 s each over two minutes, so
sustained single-core load does not throttle. A governor would lower
the ratio when idle, and the idle loop's `hlt` already stops the clock,
so the win is heat and battery at low load -- judged by RAPL, like the
idle item. The other machines are unmeasured: the X99 and IdeaCentre
were down, and the Ryzen is AMD, which `lscpu` does not decode.

### Laptop input

What the two test laptops' own input devices do beyond a plain keyboard
and a pointer. Both items start by establishing what the hardware
actually sends; neither has been.

### Touchpad scrolling and tap-to-click -- the pads act as a plain PS/2 mouse; their native protocol is not established

A laptop touchpad on i8042 answers the standard PS/2 mouse protocol by
default and switches to its native one only when asked. Linux's
`psmouse` probes in turn for Synaptics, Elantech, ALPS and FocalTech
(the last written for ASUS laptops); a Windows Precision Touchpad is
instead an I2C-HID device, which Linux drives with `i2c-hid` +
`hid-multitouch`. Step one is a probe log on each laptop. If either is
I2C-HID, `hid_parse.h` already parses the report descriptor, and the
new work is the I2C controller. Scrolling feeds the wheel path the
mouse already has.

### Laptop Fn keys for brightness and volume -- both settings and their tray flyouts exist; no key reaches them

How the key arrives is per machine. Some send an extended i8042
scancode (Linux maps these to `KEY_BRIGHTNESSUP` and friends in
`atkbd`); many send nothing on the keyboard at all and raise an ACPI
Notify instead -- the ACPI video device's 0x86/0x87 for brightness, or
ASUS's ATK/WMI device for everything -- which needs AML method
execution. Log a keypress on each laptop before designing anything.

### SMP
**`docs/design/smp-design.md` is the full design**, staged so each step ships on
its own -- ACPI tables, then the Local APIC, then application processors
parked, then a real spinlock and one kernel lock, then the scheduler,
then TLB shootdown, then splitting the lock in measured order. It also
carries the measurement of what in the tree is single-core today, and
the honest case AGAINST doing this at all.

**Stage 1 is DONE (2026-08-30)** -- `kernel/acpi/` walks the tables and
the MADT, `QUERY_CPUS` lists the processors, and `/bin/lscpu` counts
them. It landed because SHUTDOWN needed the FADT, not because SMP was
started; nothing runs on the other cores and every entry reports
`online: no`. The prediction that made it look cheap held exactly: no
AML interpreter, four files.

**Stage 3 is DONE (2026-11-19)** -- `kernel/arch/x86_64/smp.c` starts
every core the MADT enables, one at a time, through a trampoline below
1 MiB; each loads its own GDT and TSS from a `struct cpu` that GS.base
points at, replays the BSP's CR0/CR4/EFER/SYSCALL MSRs/PAT/MTRRs, and
parks in `cli; hlt`. `lscpu`, `acpi` and Task Manager count them online;
the scheduler still runs on the BSP alone. Every entry path swaps GS
(`isr.asm`'s ring check, and a paranoid entry for NMI, #DB, #BP, #DF and
#MC). The kernel debugger's roundup moved to stage 5: a parked core runs
nothing for it to stop.

**Stage 4 is DONE (2026-11-19)** -- a ticket spinlock
(`kernel/proc/spinlock.c`), a call IPI that hands a parked core work
(`smp_call()`), `kmutex`'s state under its own spinlock, memory-type
changes replayed on every core, and the big kernel lock taken on every
entry (`kernel/proc/bkl.c`): owned by a core, recursive, its depth
saved and loaded by `switch_to()`. Nothing a person sees changes; the
APs still run no process.

**The finding that still shapes the rest** is the BKL. It is not a
mistake to avoid: it is what makes SMP shippable before the locking
audit is finished, which is exactly the position Linux 2.0 was in and
exactly the position this kernel is in now.

**What threads bought it** (done 2026-08-26): the scheduler entity is
now the right object for a per-CPU run queue to hold, and two runnable
threads of one program is the first real reason to want a second core.
Threads also create the first TLB shootdown hazard, since two cores can
now be in one address space.

### A driver in ring 3

`docs/design/umdf-design.md` is the plan and the authority; this is the short
version of what a reader of the roadmap needs.

**Stage 1 is BUILT (2026-09-20).** `SYS_DEV_MAP_BAR` hands a process one
PCI device's memory BAR, validated against the kernel's own enumeration
-- the caller names an INDEX, never an address, which is the whole
safety of it. Mapped `VMM_MT_UC` (a register file may not be
write-combined) and BORROWED (teardown never hands registers to the
frame allocator). Refused while a ring-0 driver is bound, which is
vfio-pci's unbind-first rule.

**What it buys, stated honestly: crash isolation, not containment.**
This machine has no IOMMU, so a ring-3 driver that can DMA can point a
card at any physical page. Windows UMDF resolves that by forbidding DMA
in user mode; DriverKit and VFIO require an IOMMU. The plan takes
UMDF's answer first, which is why the PARSING moves before the DMA.

**Stage 2 is BUILT (2026-09-20).** `SYS_DEV_CLAIM` / `SYS_DEV_RELEASE`:
the kernel unbinds the ring-0 driver, records the holding process, and
the BAR grant then REQUIRES that claim -- so an unbound device is no
longer a free-for-all either. The claim drops when the process dies and
the device is left UNBOUND, so a supervised driver finds it free when
it restarts; `DEV_RELEASE_REBIND` is how it goes back deliberately.

**THE ONLY GATE IS THE DRIVER'S `remove()`.** There is no uid here, so a
driver CAPABILITY stands in for a privilege check: a device whose driver
cannot let go can never be claimed, and no block driver has one.
`hda` is the first BUILT-IN driver with one; `e1000` and `r8169`
already had one, since a module cannot be unloaded without it. So the
claimable set is the sound card and the NICs, and no storage
controller.
That is not a permission model and is not described as one.

**The payoff was stage 3**, not stage 5: HDA's codec graph is ~250 lines
of ring 0 walking what a card reports about itself -- untrusted input,
the same argument that moved the font rasteriser and the image decoders
out.

**Stages 3-5 are BUILT (2026-09-21), and the IOMMU decision was taken:
TRUSTED, AND SAID SO.** The maintainer's call, on the grounds that VT-d
is Intel's and requiring one would mean the ring-3 path silently not
existing on much of the hardware this OS runs on. `/bin/snddrv` is the
end state -- a process claims the HD Audio controller, routes the
codec, and registers as a `sound_device`, so `soundd`, `aplay` and the
Audio Player play through it with nothing changed above it. What it
buys is crash isolation, not containment, and `docs/design/umdf-design.md`
says so in as many words.

**A split driver is a legitimate end state**, not a half-finished one:
that is what DriverKit's audio drivers are. The split landed at the
BUFFER, not the engine -- `sound.c` owns the ring and the
consumed-chunk zeroing, `snddrv` programs the card to read it and never
writes a sample (a 16-bit card's copy and USB's packets read the ring
through a read-only mapping).

**IT IS THE DEFAULT SINCE 2026-10-07**: the `snddrv` service, with
`Restart=on-failure` as the supervisor a crash needs (a dying holder
leaves the card unbound), `--pci` so a USB DAC stays on the kernel's
driver, and the card registered under the kernel's own name so
`audio_device` and a remembered format survive the move. (The ring-3
USB driver plays 44.1 kHz since 2026-10-14, so `--pci` now waits only on
moving DACs over -- "USB DACs on the ring-3 driver by default".)

**WHAT IS LEFT is deleting the ring-0 copies.** `hda.c` and `ac97.c`
stay as the fallback -- `service stop snddrv` hands the card back to
them -- until the service has run on both laptops for a while; the
kernel's Calculator went the same way once the ring-3 one was the
default. `sound_usb.c` follows once USB DACs run on the ring-3 driver
by default (it plays 44.1 kHz since 2026-10-14).

### USB DACs on the ring-3 driver by default: snddrv's service drops `--pci`

The condition `--pci` was written against -- the ring-3 USB driver
playing 44.1 kHz -- was met 2026-10-14 (`SYS_USB_ISOCH_POST` takes a
length per packet). Dropping it from `/etc/services.d/snddrv` makes a
USB DAC plugged in at boot the ring-3 driver's; it needs a run on the
G6 (UAC1 and UAC2, `.claude/rules/usb-audio.md`) and on a laptop with
both a PCI card and a DAC, since `snddrv` drives ONE card today.

### USB
**BUILT** for xHCI, a HID boot keyboard and a HID boot mouse; see
`docs/conventions/INDEX.md` and `docs/decisions/drivers.md`. What
remains is listed on the roadmap: the legacy-support handoff (hardware
only), mass storage, hubs, and report-descriptor parsing.

**FOUR THINGS THE PLAN BELOW GOT WRONG**, kept because the corrections
are the useful part. (1) Step 4 names `SET_ADDRESS`; there is no such
request on xHCI -- addressing is the *Address Device* command with an
Input Context, and the controller emits the wire request itself, so the
order is Enable Slot, Address Device, *then* GET_DESCRIPTOR. (2) Steps 6
and 7 predate the input core and say to feed `keyboard.c`/`mouse.c`
directly; the real work is registering an `input_source` and calling
`input_report_*`, which made both steps far smaller than estimated --
and, because `/usr/share/kbs` is keyed on evdev now, a USB keyboard needs no
layout table at all. (3) Step 8 conflates the xHCI USB Legacy Support
capability (a controller ownership semaphore) with BIOS/SMM PS/2
emulation (what actually produces ghost keys); they are unrelated and
both are hardware-only. (4) There is no PS/2 "handoff" to order against:
the input core is a multi-source registry by construction, both paths
stay registered, and Linux does the same with `atkbd` and `usbhid`.

The original plan follows.

Needs a USB host controller driver (UHCI/EHCI/xHCI, found the same way the
e1000 NIC already is, via the existing PCI enumeration) before any device
can even be enumerated. Low priority: PS/2 already covers mouse/keyboard
for every target so far, real hardware and QEMU alike. Substantially
bigger than the AHCI item above -- really two projects stacked on each
other (a host controller driver, THEN a USB device stack, THEN a HID class
driver on top of that), and xHCI (QEMU's modern default, and what most
real hardware presents) is a small scheduler in its own right -- command
ring, event ring, doorbell registers, per-device transfer descriptors --
not a simple DMA-and-interrupt device the way AHCI/legacy IDE are. Broken
into steps, each independently testable against QEMU's emulated USB
devices (`-device qemu-xhci -device usb-kbd -device usb-mouse`):

1. Host controller discovery -- find it via PCI (class 0x0C, subclass
   0x03), read the prog-if to identify UHCI/EHCI/xHCI. Test:
   `dmesg`/`lspci`-adjacent output names the right controller type,
   matching what QEMU was launched with.
2. Bring up ONE controller type (xHCI recommended, since it's QEMU's
   default and closest to real hardware; UHCI is dramatically simpler if
   the goal is first proving out the general model) -- reset it, read its
   capability registers, get it to a "running" state. No device-facing
   work yet. Test: controller reports running without hanging; capability
   register values match what's documented for QEMU's emulated
   controller.
3. Root port + device detection -- notice a device plugged into a root
   port, read its connect/enable status and negotiated speed. Test: a
   diagnostic command reports "device detected on port N" when QEMU's
   emulated `usb-kbd`/`usb-mouse` is attached.
4. Control transfers + enumeration -- implement the endpoint-0
   control-transfer pipeline (SETUP/DATA/STATUS, or the equivalent TRB
   sequence for xHCI), issue GET_DESCRIPTOR (device), SET_ADDRESS,
   GET_DESCRIPTOR (configuration), SET_CONFIGURATION. Test: the real
   vendor/product ID and descriptor strings read back match QEMU's
   emulated device identity, printed via `dmesg`.
5. HID boot-protocol interrupt transfers -- schedule a periodic interrupt
   IN transfer on the HID interface's endpoint, receive raw 8-byte
   boot-protocol reports (the fixed, simple report format -- not full HID
   report-descriptor parsing, a much bigger and unnecessary scope for
   "keyboard and mouse work"). Test: a debug command dumps raw report
   bytes when a key is pressed / the mouse is moved in the QEMU window.
6. Keyboard integration -- translate boot-protocol keyboard reports into
   real key events (feeding the existing `keyboard.c` model, or a new
   parallel event queue if that's cleaner). Test: type in a running shell
   using only the emulated USB keyboard and get correct characters,
   including modifier keys (Shift/Ctrl).
7. Mouse integration -- same for the mouse boot protocol (movement deltas
   + button bits), feeding `mouse.c`'s existing state. Test: move/click
   with the emulated USB mouse and see the GUI cursor respond, same as it
   does today via PS/2.
8. Legacy handoff -- disable BIOS/SMM's USB legacy PS/2 emulation (xHCI's
   USB Legacy Support Extended Capability) so the real driver has
   exclusive control. Test: no duplicate/ghost key events after handoff --
   a scripted keystroke sequence's event count matches expected, not
   double.

Stretch, not required for "keyboard and mouse work": hub support (device
behind a hub, not a root port), multiple simultaneous devices, anything
beyond the boot protocol (full HID report-descriptor parsing for
non-standard devices).

### exFAT writes cluster by cluster -- batch bitmap and FAT updates per sector, keep a chain cursor

Found in review (2026-10-22). Every `write_range` or grow of a chained
file re-walks its FAT chain from the start (`chain_last()` resets the
stream's cursor), so a copy into a fragmented file in 64 KiB pieces is
O(n^2) in its clusters. And `bm_put()`, `exf_fat_set()` and `to_chain()`
each write one sector per CLUSTER, synchronously: turning a 1 GiB
contiguous file into a chain is about 32 thousand single-entry FAT
writes, each a USB round trip -- tens of seconds, and flash wear. The
fix: gather bitmap bits and FAT entries per sector and write each sector
once (Linux's exfat dirties a buffer head per sector), and keep the
cursor at the chain's last cluster across calls. Correctness is not at
stake; speed on a stick is.

### A USB gamepad for DOOM -- HID's generic-desktop gamepad and joystick usages, through the input core

Put on the roadmap 2026-10-06 (not scheduled). `hid_parse.h` already walks report descriptors;
a gamepad is its axes and buttons as absolute events, and DOOM maps them
the way `doomgeneric` maps a joystick.

### Root ports driven by the hub driver, through an xHCI virtual root hub -- one port state machine, as Linux's `core/hub.c`

Agreed 2026-10-07 and NOT STARTED. There are two port state machines:
`xhci_port.c` drives the root ports (forced-reset retry, warm reset of
the USB3 companion, the Intel mux, power cycling, software replug,
controller re-init, give-up counts, the trace dump) and `usb_hub.c`
drives external hubs' ports (two reset attempts, no warm reset, USB2
only). Linux has one: the host controller presents a VIRTUAL ROOT HUB
(`xhci_hub_control()` answers GetPortStatus / Set- and ClearPortFeature
from PORTSC) and `core/hub.c` drives every hub's ports alike.

The shape: a per-hub PORT OPS table in `usb_hub.c` (status, set, clear,
attach); external hubs implement it with class requests, the root hub
with `xhci_hub_control()`; `usb_hub.c`'s change -> detach -> debounce ->
attach is shared; **the root port's recovery ladder stays the root
hub's attach op**, because every rung of it was added for a failure
measured on the laptops (`docs/roadmap/bugs.md`). What external hubs gain is the
same vocabulary, and a place for warm reset when USB3 hubs are driven.

**Why it waits**: it changes root-port behaviour, which only real
hardware can judge -- both laptops and the G6 -- and on the ASUS USB is
also the only network link, so a regression there leaves the machine
unreachable until someone is at it. Do it with both laptops up.

### Bluetooth, or a written decision against it -- the Intel cards' Bluetooth half is a USB device, Linux's `btusb`

Put on the roadmap 2026-10-06 (not scheduled). The Wi-Fi item's companion: the same Intel
cards expose Bluetooth over internal USB, which the xHCI driver already
enumerates. HCI over USB is the transport; L2CAP, pairing and a HID
profile on top are the real work, and firmware loading comes first.

### Networking

A large addition, comparable in scope to the filesystem or window manager.
Most of the infrastructure it needs has zero precedent-free work left --
PCI enumeration, a real IRQ-handler registration mechanism, contiguous/
DMA-friendly physical memory, a socket-like fd abstraction + syscalls
(`SYS_SOCKET`/`SYS_SEND`/`SYS_RECV`, currently scaffolding -- always
return -1, "no transport yet"), and a real IRQ-driven DMA transfer example
are all already done (see the commit for build 390/400/410/420/470 and
`docs/decisions.md`). What's left is the actual driver and protocol stack:

Realistic path: pick a simple NIC to target (QEMU's `rtl8139` emulation is
the classic "easy first NIC driver" choice, much simpler than
e1000/virtio-net) -> IRQ registration (mechanism already exists) -> a
minimal Ethernet/ARP/IP/UDP stack before ever touching TCP (TCP's state
machine and retransmission logic only makes sense once packets can
reliably get in and out) -> TCP + the existing socket syscalls. Two
smaller gaps along the way, both confirmed to matter beyond just
networking (not scoped to TCP specifically, even though that's where
they were first identified): there's a kernel-internal tick counter
(`coarse_ticks()`, `kernel/core/timer.c`) but nothing exposes it to ring 3
-- `SYS_GETTIME` is wall-clock/second-resolution only -- so a
millisecond-ish clock needs its own syscall before TCP's timers (or
anything else timing-sensitive in ring 3) can measure elapsed time at
all; and there's still no actual sleep/delay primitive once something
*can* measure time, needed for TCP's retransmission timeouts here and
already hit directly by `kernel/drivers/speaker.c`'s `beep` command,
which busy-waits on the tick counter instead of sleeping for exactly
this reason (see `docs/decisions.md`). The
driver-integration pattern itself is in good shape to build on --
`ata.c`'s probe/init-function/capability-header-through-`kapi.h`
structure, including its working IRQ-driven Bus-Master DMA path, is a
reasonable template, and the existing `*_test.c` diagnostic pattern is a
natural fit for early loopback/ARP verification -- but this is its own
multi-session project with its own milestones, not a single build bump.

### An update server list fetched from GitHub, with `update.server` as the override

Asked for 2026-10-05: System Update should find its servers without each
machine being told an address, while a private build PC (the dev host's
`update_server.py` today) can still be set by hand. The shape is
Windows Update's -- fixed endpoints, a WSUS server set by policy wins --
and apt's or dnf's mirror list (`mirror://`, Fedora's metalink).

- A small list over HTTPS from a fixed raw GitHub URL (the TLS client
  and CA bundle exist): one line per server, its channel (stable, dev)
  and a name System Update shows. Cached on disk, so a machine still
  updates when GitHub cannot be reached.
- `update.server`, when set, WINS over the list -- the private-network
  case, unchanged for the machines that use it today.
- System Update lists the servers to pick from; `update --server` with
  no address prints them.
- Open: a raw GitHub URL is readable without a login only for a public
  repository -- check `eveningworks/saunaos`'s visibility before choosing
  where the list lives.

**Not safe alone beyond the LAN.** Today's check is CRC32 over plain
http, integrity and not authenticity (`docs/design/update-design.md`): a list
that points machines across the internet needs the next item first.

### Signed update snapshots: `--publish` signs, `update` verifies against a key in the image

What makes a mirror list safe in every real updater: mirrors are not
trusted, the build is -- apt's signed Release files, dnf's signed
metadata, Microsoft's signed packages. Here: `update_server.py
--publish` signs a snapshot's manifest with an ed25519 key that stays on
the build host; the image carries the public key; `update` refuses a
manifest whose signature does not verify. The vendored mbedTLS should
cover ed25519, but whether SaunaOS's build enables it is not yet checked.
A choice to make when building: whether a server set by hand
(`update.server`) may stay unsigned on a private network.

### Public builds on a server the list names (GitHub Releases or similar)

Somewhere outside the LAN for the list to name, once snapshots are
signed -- GitHub Releases is the obvious host, and publishing one is a
release, confirmed with the maintainer each time. Until it exists the
list names only private servers, which `update.server` already covers.

### Remote desktop: a JPEG-sent VNC tile re-sent losslessly once the screen is still (TigerVNC's refresh)

A tile sent as JPEG keeps its artefacts until it changes. TigerVNC's
server keeps a "lossy region" and, once nothing has changed for a
moment, sends it again through a lossless encoding. Here: a per-tile
lossy flag in the session, cleared by sending the tile through Tight's
zlib path when the damage has been quiet for ~1 s.

### Remote desktop, stage 4: an RDP server -- X.224/MCS/GCC, bitmap updates and NLA, over stage 3's TLS

MS-RDPBCGR's connection sequence (X.224, MCS with GCC conference
blocks, capability exchange, licensing), fast-path input (scancodes ->
`INPUT_INJECT_SCANCODE`) and bitmap updates (interleaved RLE or planar;
RemoteFX/H.264 out of reach). The Windows client asks for NLA by
default -- CredSSP with NTLMv2 over the TLS channel -- which is its own
piece of work; without it mstsc connects only when told to skip NLA.
xrdp and FreeRDP's server are the scale to compare against.

### IPv6, or a written decision against it -- link-local, neighbour discovery and SLAAC first

The minimum is link-local addressing, neighbour discovery (IPv6's ARP,
over ICMPv6), SLAAC from router advertisements, and a second address
family through UDP, TCP and the resolver's AAAA records. Next to the
IPv4 stack that exists this is moderate, but it touches every socket
path. Whichever way it goes, the reason should be recorded in
`docs/decisions/` so it is not re-argued.

### Wi-Fi, or a written decision against it -- both laptops have an Intel card; the USB NICs stand in for it

The ASUS has an Intel Wireless 7265, the Lenovo a 3160, both unclaimed.
Linux's `iwlwifi` loads a firmware blob and still needs an 802.11 stack
(`mac80211`) for scanning, association and management frames, plus WPA2
in `wpa_supplicant`. Each of those is a project. The USB Ethernet
adapters cover the need today, so the likely entry is a decision against
it, with the reason.

### Sound

**Intel HDA, 2026-09-02.** `kernel/drivers/sound/hda.c` is the third
`struct sound_device`: the controller half (CORB/RIRB, one output
stream over the core's ring, MSI first) and a GENERIC codec walk --
pick the output pin by its default configuration, route it back to a
DAC through the connection lists, unmute what is on the way, EAPD on
every pin that has it -- with no vendor quirk table. Proven on QEMU's
`ich9-intel-hda` + `hda-output` (`tools/tests/sweep/audio_test.py --card hda`,
the same host-side oracle) and on the bare-metal laptop's Conexant
CX20751 (`14f1:510f`): speakers, and the headphone jack switching
both ways through unsolicited responses. The laptop's display-audio
controller (`8086:160c`) is claimed too and its codec answers nothing
useful without the GPU's power well, which is the HDMI item above.
**AND THAT CONTROLLER IS ALSO WHAT THE RING-3 DRIVER WORK TARGETS**
(`docs/design/umdf-design.md` stage 3): measured on the ASUS 2026-09-20,
`00:03.0` is `gcap 0x3001` with codec `8086:2808` and no analog
output, and it is the device the claim test takes precisely BECAUSE
taking it cannot silence the machine. Both cannot own it; decide which
before building either.
`hdadump` on the GRUB line prints the widget graph; `config set
kernel.hda_tone on` plays a kernel-written tone with nothing else in the
loop, which is what found the PCH's NOSNOOP bit (clean sine in, clapping
out) after two refill-path theories had been flashed and withdrawn.

BUILT through the PCM path, 2026-08-29: `kernel/drivers/sound/` holds
the class registry (`sound.c`, one exclusive stream, the shared ring of
`abi/sound_abi.h`) and the AC'97 driver; `/tests/tone` plays A440 and
`tools/tests/sweep/audio_test.py` measures it in a host-side recording. Left: the
WAV player app and a mixer UI (the `volume` setting already gives
System Settings a Sound row). The original breakdown, kept for the
items still open:

- ~~PC speaker beep~~ -- done, see the commit that added it:
  `kernel/drivers/speaker.c`'s `speaker_beep(freq_hz, duration_ms)`
  drives PIT channel 2 + port `0x61`'s gate/data bits, exposed via a
  new `beep` shell command (a fixed 800Hz/200ms tone, "simplest
  possible output" by explicit request, not a freq/duration-adjustable
  command). Blocks for the tone's duration -- no scheduler-aware
  sleep/delay primitive exists yet (same gap as Networking's own
  item), so this busy-waits on `coarse_ticks()` like everything else in
  this codebase that needs to wait a while.
- AC97 or HDA PCI audio device driver -- QEMU emulates AC97
  (`-device AC97`), the simpler of the two to target first; HDA is
  QEMU's more modern default and closer to real hardware.
- A basic mixer/volume syscall surface -- the app-facing API once a real
  device is playing samples.
- A sound-producing test app -- proves the whole path end to end, same
  `*_test.c` diagnostic-app pattern used elsewhere.

**Load the SoundFont off the caller's thread.** `usnd_open()` loads the
bank on whichever thread calls `usnd_play()` -- the Player's UI thread
-- and reads all of it, because a page fault in the mixer is a dropout.
Measured under TCG: GeneralUser GS (31 MB) took 2.8 s cold and 0.4 s
warm to open; the built-in bank opens in 15 ms on the ASUS. Browsing is
already free (`usnd_load_info()` skips the bank); what remains is the
first PLAY freezing the window for that long. The fix is the Player's
worker, or `usnd_play()` itself, doing the open and reporting back --
not mapping the bank, which moves the stall into the audio thread.

**A live MIDI output port in `soundd`.** The shape of Windows'
`midiOut`, the ALSA sequencer and CoreMIDI: a client sends channel
messages and a synth in the daemon renders them. `usnd_synth.h` already
takes channel messages and knows nothing about files, so this is a
second driver of the same calls. It is what a USB MIDI keyboard (the
USB MIDI class driver is its own item) and a Doom whose music leaves
its GPL OPL emulator would need; nothing needs it today, which is why
the file player came first.

### Dither when a 16-bit card narrows the s32 stream -- it rounds today; TPDF dither is what foobar2000 and SoX add

Put on the roadmap 2026-10-06 (not scheduled). AC97, QEMU's HDA and any
16-bit USB alternate round each s32 sample to 16 bits
(`snd_s32_to_s16()`), which adds correlated quantisation error: a fade to
silence ends in a faint buzz rather than hiss. Triangular (TPDF) dither
of +/-1 LSB before the rounding decorrelates it. It belongs where the
narrowing is -- the core's bounce, `snddrv`'s, the USB packet copy --
and needs a cheap per-sample PRNG in each; `krandom` is not that.

### Float WAV (`WAVE_FORMAT_IEEE_FLOAT`), refused by name now that the path is wide enough to carry it

Put on the roadmap 2026-10-06 (not scheduled). `usnd_wav.c` refuses it
with -ENOTSUP. Ring 3 has floating point, so this is a scale and a
clamp into s32 per sample -- the MP3 codec's `clip32()` already does it.

### An Ogg reader, for `.oga` FLAC and for Opus -- the codec table has no container layer

Put on the roadmap 2026-10-06 (not scheduled). Every row in `usnd.c` is
a container and a codec at once. Ogg wraps both FLAC (`.oga`) and
Opus/Vorbis, so the shape is a page reader under the codecs that the
FLAC frame decoder could sit on unchanged -- what libogg is to libFLAC.

### A proper resampler -- usnd interpolates linearly; windowed-sinc or polyphase, as speexdsp, soxr and PipeWire use

Put on the roadmap 2026-10-06 (not scheduled). `usnd.c` converts rates
by linear interpolation over a 16.16 phase (`usnd.h`), which dulls the
top octave and lets images fold back as aliasing. Since a card's rate
follows what plays (2026-10-06) it converts the SECOND stream of a mix
at another rate, every file on a card held at a fixed rate, and clips
and pushed audio whenever the card is not at 48 kHz. A windowed-sinc or polyphase filter (speexdsp's
quality levels, soxr, PipeWire's `resample.quality`) makes that clean;
it belongs in the same place, so every codec and both sinks get it, and
the bypass for an already-matching rate stays.

### UEFI boot

**2026-10-29: SaunaOS BOOTS UNDER UEFI**, through GRUB's EFI build rather
than an own stub. `saunaos.iso` under OVMF reached the desktop with no
change -- stage 2 below no longer reproduces, cause of the old fault not
established -- so what was missing was a loader on the disks:
`install_grub.py` writes `EFI/BOOT/BOOTX64.EFI` into the ESP, and
`/bin/install` and `install --bootloader` write it from
`/install/bootx64.efi`. `make run UEFI=1` and `vm.py --uefi` boot OVMF on
q35 (`tools/build/ovmf.py`); `uefi_boot_test.py` and `install_test.py` (GPT and
MBR) prove it. Under UEFI GRUB's framebuffer is GOP's, so a card with no
driver here gets the monitor's native size through `toy_mode` -- the
reason it was built (the X99's RTX 2070 and its 2560x1440 monitor). The
PIIX IDE under OVMF is a separate bug (`docs/roadmap/bugs.md`).

**MEASURED 2026-08-27, so the starting point is known rather than
assumed.** Booting `saunaos.iso` under OVMF
(`/usr/share/edk2/x64/OVMF_CODE.4m.fd` as pflash) fails in two stages,
and only the first is fixed:

1. `video/video.c:grub_video_set_mode:782:no suitable video mode found`,
   because none of the `grub*.cfg` files loaded a video driver. GRUB's
   i386-pc core image has VBE built in, so a BIOS boot finds an adapter
   by luck; the EFI build reaches `efi_gop` only if something insmods
   it. **Fixed** -- `insmod all_video`. (A `set gfxpayload=auto` added
   with it did nothing -- `multiboot2` overwrites the variable -- and went
   2026-10-27.) That was a real bug on any EFI-booted medium and worth
   fixing on its own.
2. GRUB then **page-faults inside the firmware** and the kernel never
   runs -- no `kernel_main reached` on the serial line. So SaunaOS still
   does not boot under UEFI at all, and stage 1 only removed the error
   that was hiding stage 2.

Do not read "the video fix works" as "UEFI boots". It does not. What
that fix bought is a UEFI attempt that fails somewhere informative
instead of at the first mode set.

The kernel boots as a Multiboot2 image via GRUB, on BIOS/CSM. That's
fine in QEMU and increasingly not fine on real hardware, where CSM is
disappearing from firmware entirely. This milestone is about the same
kernel binary being bootable both ways, not about replacing the existing
path.

Mechanically it's a different prologue for the same kernel: a UEFI stub
that acquires a framebuffer from GOP (instead of reading GRUB's multiboot
tag), gets the memory map from `GetMemoryMap()` (instead of the multiboot
memory map `multiboot.c` parses), calls `ExitBootServices()`, and jumps
into the existing `kernel_main()` with the same information in the same
shape. The interesting design question is where the two paths converge --
ideally at a small struct that says "here's your framebuffer, here's your
memory map", with everything downstream unable to tell which firmware
produced it.

Testable entirely in QEMU with OVMF, which makes this much less scary
than it sounds. See `docs/design/arch-portability.md` for the adjacent question
of what else is x86-64-specific.


## SMP

**Needs:** Scheduler: blocking, priorities, classes (a scheduler that can block), ACPI + real power/timer
(ACPI, to enumerate CPUs and program the APIC).


## virtio, and a real GPU driver

**Why virtio first, and why the GPU is the prize.** One transport layer
(virtqueues + the PCI capability/config negotiation) unlocks every
virtio device at once, which is a better return than any single
hand-written driver. `virtio-gpu` in particular has a proper cursor
plane and a resource/scanout model -- i.e. a hardware cursor that works
where the VMware SVGA one does, but through an interface that is
actually specified rather than reverse-engineered from a vendor header,
and that real hardware drivers resemble far more closely.

Measured 2026-08-13: `-vga virtio` boots this kernel fine at 1280x720
(GRUB sets a VBE mode and we use it), so the device is available to
develop against today with no bring-up risk.

**The GUI in ring 3's cursor requirement landed here (2026-08-17).** Stage
4a listed "the cursor over TWP" as a requirement and measuring it moved
it out: `DISPLAY_CAP_CURSOR` is declared only by `vmsvga`, which
disables it by default because a hardware cursor over a RELATIVE PS/2
mouse makes the pointer jump -- so the capability is unreachable on
every configuration this OS boots, and a protocol path to reach it
would have been worse than useless. It belongs with the two things that
make it work, both of which are on this list: an absolute pointer
(`virtio-input`) and a specified cursor plane (`virtio-gpu`). Until
then the compositor draws a software sprite, which is what every
reachable configuration already does. See `docs/decisions.md`.

**Items, in full.**

- [ ] **A live bug to fix when the hardware path is reachable**: the software cursor resolves four shapes (`enum wm_cursor_kind` -- arrow, horizontal, vertical, diagonal) and the hardware path uploads ONE sprite and ignores the kind, because `draw_cursor_at()` (`apps/wm/wm_render.c`) returns before `resolve_cursor_kind()` is consulted. So on a hw-cursor adapter a resize edge would show a plain arrow. Unnoticed because nothing reaches that path; reproduce with `tools/lib/vm.py --vga vmware` once `vmsvga.c`'s `g_cursor_enabled` is turned on.

- [ ] virtio transport: PCI capability parsing, virtqueue (descriptor table / avail / used rings), notification + ISR handling. Every item below depends only on this.

- [ ] `virtio-gpu`: resource create/attach, set_scanout, transfer + flush, and the CURSOR queue -- a hardware cursor on a specified interface, replacing the vendor-specific vmsvga path as the preferred one where both exist

- [ ] `virtio-blk`: a block device that isn't ATA -- would exercise the VFS's backend seam (already exercised once by TFS3 -- see docs/decisions.md's probe-selected-backends entry) without writing AHCI first


## other emulated hardware worth claiming

Devices QEMU already presents to this machine that nothing drives yet.
Listed with the honest reason each is or isn't attractive.

**Items, in full.**

- [ ] **e1000 ethernet** (`8086:100e`) -- ALREADY on our PCI bus and visible in `lspci` today, sitting unused. Descriptor rings, no firmware blob, thoroughly documented. The single biggest capability jump available, and the prerequisite for anything networked

- [ ] **Cirrus** -- has a hardware cursor and is the simplest register interface of any of them, but measured at only 640x480 here against 1280x720 for the others. Recorded so the option isn't re-investigated from scratch; the resolution cost rules it out


## NVMe / modern storage

**Items, in full.**

- [x] ~~The 4KB-sector question~~ -- the block layer keeps counting 512-byte sectors and a device carries its logical block size (`block.h`); misaligned transfers are refused, sub-block metadata goes through `blkdev_*_partial()`. GPT, TFS3, FAT32 and swap all run on a 4K-sector disk: `block_4k_test.c` over RAM, `tools/tests/sweep/sector4k_test.py` over a QEMU virtio disk with `logical_block_size=4096`. The decision is "LBAs stay 512-byte units" in `docs/decisions/storage.md`
- [ ] FAT32 on a 4K-sector disk does a read-modify-write per 512 bytes, because its walk is one 512-byte sector at a time. Correct, and fine for an ESP; a FAT32 DATA volume there would want the walk in FAT-sector units
- [ ] A 4K-logical SATA/IDE drive is REFUSED by `ata.c` and `ahci.c` (IDENTIFY word 106). Supporting one is dividing LBAs by 8 in the driver, but QEMU cannot present such a drive (IDE and AHCI insist on 512), so it would ship untested
- [ ] NVMe on real hardware -- the ASUS and the Lenovo both boot from SATA, so `kernel/drivers/nvme.c` has only met QEMU's controller (NVMe 1.4, MSI-X, a volatile write cache, Dataset Management). What QEMU does not model and a real drive will: a CAP.TO that means seconds, an MDTS well under 256 KiB, a controller left enabled by firmware, and an MSI-X table in a BAR above 4 GiB (`pci_msix_enable()` refuses that, and the driver falls back to INTx)
- [ ] NVMe error recovery -- a command that times out DISABLES the controller (CC.EN=0), because that is the one thing that stops a late DMA into a buffer already handed back; every namespace is then gone until reboot. Linux sends ABORT first and resets the controller only if that fails too, then re-creates its queues. Worth building once a real drive is seen to time out


## Networking

**Needs:** nothing for the next item -- the stack, both NIC drivers and `ping` are built.

**Items, in full.**

- [x] ~~NIC driver~~ -- the roadmap said "rtl8139 first", which predated anyone measuring what the emulator offers. QEMU's default `pc` machine has always attached an **e1000 with user-mode networking** when no `-net` option is given, so every guest this project ever booted had an unclaimed NIC on the bus; that made it the card a driver can assume. **virtio-net landed in the same change**, because an interface with one implementer gets shaped around that implementer and the previous four registries here all had to be re-cut for exactly that reason -- see `docs/decisions/drivers.md`.

- [x] ~~Ethernet/ARP/IP stack~~ -- `kernel/net/`, in the kernel rather than a ring-3 service: sockets would otherwise become IPC to a daemon and this OS has no IPC that can carry them (no unix sockets, `PIPE_MAX` is 8 kernel-wide, a pipe carries no credentials). Fragments are reassembled and an over-MTU datagram is split (`ipv4_frag.c`, 2026-09-30); routing is two rules per device. `docs/decisions.md` has the full argument including the case against.

- [x] ~~ICMP echo + a `ping` command~~ -- `/bin/ping` and `/bin/ifconfig`. The proof is `tools/tests/sweep/net_test.py`, whose oracles are both on the HOST: SLIRP answers the echoes and shares no code with the guest, and every frame is dumped to a pcap and decoded with the IPv4 and ICMP checksums recomputed there.

- [x] ~~**UDP**~~ -- ports, the pseudo-header checksum, an ephemeral range for unbound senders, and ICMP port unreachable for a datagram nobody wanted. The checksum is the part worth knowing about: it covers a 12-byte pseudo-header that appears in no packet, so a stack that omits it agrees with itself perfectly and is rejected by everything else -- which is why `tools/tests/sweep/net_test.py` recomputes it on the host rather than trusting a round trip.

- [x] ~~DHCP client~~ -- `/bin/dhcp`, a ring-3 program: DISCOVER/OFFER/REQUEST/ACK, applied through `SYS_NET_CONFIG` (the same call `ifconfig` uses, so it holds no privilege a person does not). It needed two things from the layers below: a socket bound to a DEVICE rather than just a port (Linux's `SO_BINDTODEVICE`, because the client broadcasts before any card has an address), and a broadcast path that works from an unaddressed device with 0.0.0.0 as its source. **The proof is a guest booted on 192.168.76.0/24** -- on QEMU's default network a working client and the hardcoded 10.0.2.15 are indistinguishable.

- [x] ~~DNS resolver~~ -- `userland/libs/net/uresolv.c`, shared by `/bin/host` and `/bin/ping`, with the server read from `/etc/resolv.conf` (Unix's path, this repo's `key=value`). The parser is the interesting half: a DNS name can end in a POINTER to an earlier offset, which lets a reply point a name at itself, so every walk carries a jump budget; and every answer is examined rather than the first, because a CNAME answers with the alias record *and* the address record.

- [x] ~~**A blocking receive**~~ -- the wakeup question is answered by having the driver's ISR wake ONE channel for the whole stack and the woken reader run `net_poll()` itself, so protocol code still never runs in interrupt context. `scheduler_block_current_until()` is the new general primitive (Linux's `schedule_timeout()`), and the deadline lives on the SOCKET because a blocking syscall here is re-run rather than resumed. Four clients lost their poll loops. It also exposed a pre-existing bug worth knowing: `fd_desc_alloc()` did not zero the slot, so `nonblock` survived a close and was inherited by the next program's socket -- see `docs/decisions.md`.

- [x] ~~**TCP**~~ -- client side. `kernel/net/tcp.c`: an active open, an in-order byte stream, retransmission with exponential backoff, and an orderly close. `/bin/wget` is the proof, and `tools/tests/sweep/net_test.py`'s tenth phase fetches from python's own `http.server` on the host -- an implementation that will not complete a handshake this OS gets wrong.

  Three things it deliberately does not do, each recorded where it happens: no listen/accept, no out-of-order reassembly (built later, 2026-09-10), and no RTT estimate. The timers ride the blocking receive, which is what a kernel with no softirq and no kernel threads has available -- and the honest gap is that a connection nobody is reading has nobody to wake it.

  It found one design bug worth recording: a closed socket's connection block outlives the socket, because the peer is still owed a FIN. With nothing to reclaim it, four dead connections held the whole pool until reboot -- the seventh KTEST got `-ENOSPC`. An orphan is now released at CLOSED or after a 2 s linger.

- [x] ~~**A passive open: listen and accept**~~ -- `SYS_LISTEN`/`SYS_ACCEPT` and `/bin/httpd`, which serves this machine's own filesystem to a browser on the host. `accept()` returns a NEW socket, a half-open connection is never offered to it, and a full backlog DROPS the SYN rather than answering with a RST (Linux's default: the client's own retransmission succeeds a moment later). It also closed a real weakness found while writing the tests -- a RST was believed without validating its sequence, which is the blind-reset attack RFC 5961 exists for.

- [x] ~~**A connection per child process**~~ DONE 2026-08-29 -- `/bin/inetd`, and the one concurrency this kernel can express without `fork`. NOT the `dup2`-before-the-spawn this entry predicted: with no fork there is no child-side window to redirect in, so the parent would have to point its OWN fd 0/1 at the connection and put them back, and anything it printed in between would go to the client. `struct spawn_msg` gained `stdin_fd` instead, and both it and `stdout_fd` accept a connected SOCKET -- posix_spawn's file_actions in miniature. A handler is now an ordinary filter (`inetd -p 7 /bin/cat` is an echo server, with no networking code in `cat`), and `/bin/httpd -1` serves one connection on fd 0/1 and exits, which is how an inetd service is written.

- [ ] A DEEPER TFTP `windowsize` (RFC 7440) -- TFTP is lock-step: the sender waits for an ACK, and the blocked server process resumes on the next 10 ms scheduler tick, so throughput is set by round trips rather than by the link. `windowsize` lets N blocks fly before an ACK, which is the one lever that attacks that directly. **THE OPTION IS NEGOTIATED ALREADY, and this entry is what is left**: `tools/dev/remote.py` requests `windowsize=3` and the guest's `tftpd.c` agrees to it (`WINDOW_MAX 3`), so three blocks fly per ACK. What remains is the SIZE of that window -- 3 is what the guest's socket can hold in flight, not what the link could carry, so the lever is only partly pulled. Raising it means buffering more datagrams in `tftpd` and handling a window the sender does not fill (a lost block must roll back to the last ACKed one, not stall).

  **Measured 2026-09-14 on the ASUS**: `flash --force` moved ~57 MiB of 240 files in 210 s -- about 280 KB/s, or ~5 ms a block at blksize 1428. That is already six times better than the 32 ms/block this repo's own comment claimed (that figure was 512-byte blocks from before `blksize` was negotiated, and `tools/dev/remote.py` has been corrected), so the case for this is "a flash is 3.5 minutes and could be well under one", not "a flash is unusable". Worth doing when deploys become frequent enough to notice.

  **`blksize` went to 8192 on 2026-09-30**, once IPv4 fragmented. Measured on the ASUS, 8 MiB from `/tmp` (a ramfs): reads 0.66 s at 8192 against 1.92 s at 1428, steady over five runs each and byte-identical; writes a median 0.85 s against 2.09 s, but BIMODAL -- 6 of 13 runs at 8192 took ~2 s longer, one `tftpd` timeout, while 0 of 5 at 1428 did. Nothing in the stack counted a drop during stalled runs (receive queue, reassembly timeout, UDP checksum and socket queue all instrumented and silent), so the lost datagram goes below IP -- the RTL8153's receive side is the suspect, NOT ESTABLISHED. A whole `flash --force` (613 files, ~75 MB) took 148 s.

- [x] ~~Out-of-order reassembly~~ **BUILT 2026-09-10.** A segment past `rcv_nxt` is copied into `rcv` at `rcv_len + (seq - rcv_nxt)` and its range recorded in `ofo[]`; the hole filling only moves the boundary, so no payload is ever copied twice and there is no second buffer to size. The advertised window IS the free space, so a byte the window admits always has an offset -- that equivalence is the whole design. What still will not fit (a sequence past the window, or a `TCP_OFO_MAX`th disjoint range) is dropped and re-acked as before. A FIN arriving over a hole is parked in `fin_seq` rather than acted on, or a lost segment near the end of a fetch would report end-of-stream in front of the data still coming.

  **Proven on the real path, not the LAN.** Six KTESTs in `kernel/net/net_test.c` (`tcp_frame_at()` gives each segment a payload naming its own stream offset, so a byte delivered in the wrong place is a wrong LETTER, not a wrong length), each with a positive control that reddened the right assertion: dropping held ranges, compacting only `rcv_len` on a read, acting on a FIN early, and absorbing a whole overlapped range instead of the part past `rcv_nxt`. End to end, a 10 MB HTTP fetch from `speedtest.tele2.net` over the passed-through RTL8156 held and reassembled three out-of-order segments and matched the host's SHA-256 exactly. **The LAN could not prove it**: a 16 MB fetch from a server on this machine produced ZERO out-of-order segments and zero window drops over three runs, because that path loses nothing.

  **What did NOT change, and the roadmap line that was wrong.** The item claimed "one loss stalls every large fetch today". Measured 2026-09-10 against the pre-change kernel (`git stash`, rebuild, same file, same adapter): the 16 MB fetch COMPLETED in ~69.6 s, against ~70.7 s after -- no stall, and no measurable difference in bytes received. Whatever wedged on 2026-09-09 did not reproduce, and this change should not be credited with fixing it. What it fixes is the class: a path that reorders no longer costs a round trip per hole.

- [ ] An RTT estimate, and Nagle -- the retransmit timeout is a fixed 200 ms floor with exponential backoff, and every write goes out at once.

- [x] ~~Run `dhcp` at boot~~ -- `data/etc/services.d/dhcp`, a `Restart=no` one-shot on every target. The three open questions all had answers already in the tree: init's `Restart=no` IS systemd's `Type=oneshot` and already released the readiness barrier for a service that has had its run; a boot with no server costs nothing on the common path, because SLIRP answers in under a second and a machine with no card finds no device at all; and the client no longer holds anything up either way, since nothing is ordered after it. What the boot-time run DID change is that an address now arrives a moment after the console prompt does rather than before it -- `tools/tests/sweep/net_test.py` waits for it, and so must anything that pings on a freshly booted guest.

- [x] ~~A link-local address when no server answers~~ -- RFC 3927 in `/bin/dhcp`, over `SYS_NET_ARP_PROBE`. The candidate is MAC-derived so it is stable across reboots, three probes go out a second apart with sender 0.0.0.0, and two announcements follow the claim. The mechanism/policy split is the same one the DHCP client already made: the kernel puts one ARP request on the wire and says whether a reply has been cached, and the counts and spacing stay in ring 3.

- [ ] Defend a link-local address -- RFC 3927 asks a host to keep watching for a conflicting ARP after it has taken an address, and either defend it once or give it up. Nothing watches: `arp_input()` learns from a conflicting frame without noticing that it conflicts, and there is no channel to tell ring 3 on. The honest scope is a kernel-side conflict counter plus something for a client to read it with, which is the same missing machinery an ICMP error queue needs.

- [ ] Renew the lease -- `/bin/dhcp` asks once and exits. A lease that expires under a long-running machine leaves it using an address the server has since given away. Renewal at T1 needs a daemon, and a daemon needs a reason to exist beyond one timer.

- [ ] An ICMP error reaching the socket that caused it -- reports are SENT (`icmp_send_error`), and one that arrives is dropped, because a socket has nowhere to put an asynchronous failure. An error queue is the same missing machinery the blocking receive needs, so the two arrive together or not at all.

- [ ] Path MTU Discovery -- RFC 1191: set DF, treat ICMP "fragmentation needed" as the next hop's MTU, cache it per destination, and size TCP's MSS and UDP's fragments from it. NOT built on purpose with fragmentation (2026-09-30), because DF without it is a black hole on any smaller link; `docs/decisions/kernel-network.md`, "IPv4 fragments are reassembled in a bitmap". Needs the ICMP error path above first: an arriving Frag Needed is dropped today.

- [ ] Download over a USB NIC -- **measured 2026-09-30** with `speedtest` (4 streams, RETN Helsinki, 7.5 ms): the ASUS over its RTL8153 downloads 199-233 Mbit/s and uploads 50, where Linux on the dev host, same line, same server, 4 `curl` streams, gets ~810 down and ~53 up. Upload is the LINE's; download is this machine's. What is known: raising `NET_RX_QUEUE` from 64 to 256 took it from 161 to ~230 and the queue's drops from 1753 to 43 a test, so the software receive queue was one limit and is no longer the main one. What is NOT established: which of the remaining suspects is -- the RTL8153's receive buffers were one (4 KiB, one frame each; receive aggregation in 48 KiB took a LAN `wget` from ~30.6 to ~38.4 MB/s on 2026-10-15), then the wake-to-run latency of the reader (a blocked process resumes at the next tick), or per-segment CPU in `tcp_input()` on one core. Measure before choosing: `ifconfig`'s drop counter after a run, and the same test with `-n 1` and `-n 6`.

  **Narrowed the same day: it is the USB adapter's path, not the stack.** The maintainer measured 907 Mbit/s down in QEMU under KVM with virtio-net, and the Lenovo's ONBOARD r8169 (booted without the kernel debugger via `reboot --entry`) did 660-667 Mbit/s with 0 drops, same server, where USB adapters stay near 230. What remains is the RTL8153/RTL8156 receive side in `rtl_usb.c`, or the xHCI completions feeding it.

- [ ] `/etc/hosts`, and a resolver cache -- every lookup goes to the wire, every time. Honest at this scale, and the first thing to revisit if anything ever resolves in a loop.

- [ ] `/bin/netctl`: one tool for the network -- there is no way to ASK `netd` for anything. It has no signal handler, no reload and no per-card lever, so the only way to make it re-lease is `service restart netd`, which re-leases every card; and the one hand tool that exists, `/bin/dhcp`, cannot be a service beside it because only one program may hold the client port (a stale `dhcp` descriptor on both laptops raced it and logged `bind: device or resource busy` on the boot it lost). Naming rules are a file `netd` reads at start and nothing can edit live.

  **`ifconfig` folds into it**, which is the part with a precedent worth copying: Linux replaced `ifconfig` with `ip` because a tool that predates the thing it configures accretes flags rather than structure, and systemd added `networkctl` for the daemon's own state and control -- `netctl` is the second of those, and takes the first's job because this system is small enough not to want both. (The name collides with Arch's retired profile manager, which is unrelated and gone; `networkctl` is the shape being copied.) Note the standing rule that a command with a READ half and a WRITE half moves as one piece or not at all: `ifconfig` both shows addresses and sets them, so it cannot be half-migrated, and its `docs/commands/` page has to go the same day the binary does.

  **SETTLED 2026-10-03: a channel.** netd serves `net/unetctl.h` over uchan (init's `service` shape) and answers "accepted" at once, because one DHCP exchange can block 4-12 s; the kernel gained an admin-down flag for `down`/`up` (`NET_IFC_DOWN`, Linux's IFF_UP). Naming rules are still the file.

  The honest question to settle first was whether `netd` gains a control channel or `netctl` writes config and restarts it. A channel means a socket or a doorbell file plus a protocol; a restart is free and loses every lease. Neither is obviously right at this size, and the answer decides how much of this is a tool at all.

- [ ] An `arp` command -- `arp_cache_at()` exists for the KTESTs and nothing exposes it to ring 3, so a resolution failure is diagnosable only by inference from `ifconfig`'s counters.

- [ ] A routing table -- today `ipv4_route()` is "an address in a device's own subnet goes to it, anything else to that device's gateway". Multi-homing works (`tools/tests/sweep/net_test.py` proves traffic follows the subnet), but a second route to the same subnet, or a metric, has nowhere to live.

- [x] ~~Ring-3-readable millisecond-ish clock~~ -- `SYS_MONOTONIC_NS` (nanoseconds since boot, monotonic) answers this; when this was written the only ring-3 time source was `SYS_GETTIME`, wall-clock and second-resolution. Monotonic time is an INTERFACE and wall clock is not one of its implementations -- see CLAUDE.md.

- [x] ~~Sleep/delay primitive (timeouts, retransmission)~~ -- `SYS_SLEEP` landed 2026-08-18 with init, which had nothing to block on. It was a general kernel gap rather than a networking one, and one caller has NOT been converted: the PC speaker's `beep` still busy-waits on the shared tick counter (`kernel/drivers/speaker.c`), which is a papercut and not a blocker for anything here.


## Sound

**A system-wide sound daemon.** The kernel hands out one exclusive PCM
stream and never mixes, so today exactly one program is audible at a
time -- the Audio Player, or Minesweeper, or `aplay`, and the second one
to ask gets -EBUSY and plays silently. `userland/libs/media/usnd_sink.h` is the
seam a daemon arrives through: a second row in that table, tried before
the device, with the device as the fallback. No app changes, which is
the move `libasound` made when PulseAudio appeared.

**Needs:** connect-by-name IPC (see Runtime + interop). Pipes here are
INHERITED, not connected, so a client the daemon did not spawn has no
way to reach it -- that rendezvous is the missing primitive, and
`PIPE_MAX` being 8 kernel-wide is a number to raise beside it.

**It does NOT need shared memory.** 48 kHz stereo s16 is 192 KB/s; at
2 KiB chunks that is ~94 messages a second per client, comfortably
inside `SYS_WRITE_MAX`, and two copies plus a scheduling hop are
nothing against a 341 ms ring. A shared-memory ring per client is what
PipeWire needs for a 2 ms target, and SaunaOS has no such target.

**Doom's sound was NOT what this file used to say it would be.** The
item read "with Doom doing its own effect mixing in userspace", which
was written before `usnd` existed and describes PrBoom+'s shape. What
landed instead maps Doom's eight channels onto `usnd` voices with a
stereo gain each -- which is what Chocolate Doom actually does, via
SDL_mixer channels and `Mix_SetPanning`, and which needed no second
mixer. The policy was never the backend's anyway: `s_sound.c` does the
attenuation and the channel stealing and hands `I_StartSound` a volume
and a separation.

**A second codec.** `usnd.c`'s table is one row today. MP3 or Vorbis is
a `.c` file and a row: the codec reports its file's native rate and
hands out s16 frames in it, and the library's conversion stage -- which
already resamples 8, 22.05 and 44.1 kHz material -- does the rest. What
a new codec must NOT do is resample; that is the split the table exists
to keep.

### Intel modesetting: external outputs on DDI B-D, a second EDID and hotplug

Runtime mode switching above it landed on 2026-09-02. The staged plan,
each stage a flash the maintainer can look at:

1. **EDID over the eDP AUX channel, read-only.** BUILT 2026-09-03:
   `intel_aux.c` speaks native AUX and I2C-over-AUX on DDI A, the
   display layer parses and logs it (`docs/conventions/INDEX.md`, the
   EDID entry), `lsdisplay` prints it.
2. **Read out what the firmware programmed and compare it with the
   EDID.** BUILT 2026-09-03: `intel_readout.c`, logged as `MATCHES` or
   `DIFFERS FROM`.
3. **Re-program the native mode** through the full sequence (panel
   power down, pipe off, PLL, timings, DDI, pipe on, panel power up,
   backlight) and confirm the panel comes back identical. Only then is
   a DIFFERENT mode a register change rather than a design change.
4. **A smaller mode on the panel**, which needs the panel fitter
   (`PF_CTL`) since an eDP panel shows one native timing; and after
   that HDMI/DP on DDI B-D for an external monitor, which is where EDID
   readout of a second display and hotplug arrive.

**What stages 1 and 2 measured on the laptop (2026-09-03), which is
the input to stage 3:**

- The panel is an AUO B133HAN02.1 (0x212d), 293x165 mm, one detailed timing:
  1920x1080 at 60.00 Hz, 138.53 MHz, h 1920 48 32 160, v 1080 8 14 30,
  -hsync -vsync. Its name is in a 0xFE descriptor, not a 0xFC one.
- The AUX channel: the firmware's control word was `0x4423010e`
  (divider 270, precharge 3), and the CDCLK-derived divider agreed
  (540 MHz / 2000). Every request succeeded first time; no DEFERs seen.
- DPCD: rev 1.1, max link 2.70 Gbps, max 2 lanes, enhanced framing,
  eDP configuration cap 0x0b, training AUX read interval 0 (100 us).
  The trained link is 2.70 Gbps x2, pattern 0 (normal), lane status
  0x77 0x00, align 0x01 -- both lanes clock-recovered, equalised and
  symbol-locked.
- The firmware drives the EDP transcoder from pipe A: `HTOTAL`
  `0x81f077f`, `HSYNC` `0x7cf07af`, `VTOTAL` `0x4550437`, `VSYNC`
  `0x44d043f`, DDI function control `0x82200002` (DP SST, 6 bpc,
  2 lanes), `PORT_CLK_SEL_A` = LCPLL 1350 (0x20000000), `DDI_BUF_CTL_A`
  `0x80000013` (enabled, 2 lanes, DDI_A_4_LANES), `DP_TP_CTL_A`
  `0x80040300` (normal pattern, enhanced framing), `PIPEMISC` `0x50`.
  Link M/N `0x41ac6/0x80000` gives 138530 kHz, equal to the EDID's.
  Data M/N `0x7e49e1f6/0x800000`, TU 64.
- **The panel fitter is ON in pass-through**: `PF_CTL` `0x80800000`
  with a 1920x1080 window at 0,0 -- so stage 4's fitter is a size
  change on an already-enabled block, not an enable.
- The panel power sequencer: `PP_ON_DELAYS` 0, `PP_OFF_DELAYS`
  `0x1f40000`, `PP_DIVISOR` `0x4af06`; `PP_CONTROL` 0x7, status
  `0x80000008`. `LCPLL_CTL` `0x44000000` (540 MHz CDCLK).

**Stage 3 progress (2026-09-03), one mechanism per flash behind
`config set kernel.intel_cycle <word>`:**

- `pipe` -- planes, the EDP transcoder and the DDI function off and
  back on, the link and panel power untouched. The frame counter moves
  again and the lane status still reads 0x77; nothing visible on the
  panel, at most a blink (three runs).
- `link` -- the above plus `DDI_BUF_CTL` and `DP_TP_CTL` down and DP
  link training from scratch. Clock recovery completes on the second
  100 us poll at swing 0 / pre-emphasis 0, equalisation on the first
  400 us poll; the port comes back with the firmware's exact register
  values; a very brief flicker on the panel (three runs). The
  firmware's `DDI_BUF_TRANS` table for port A reads identical to
  i915's Broadwell eDP table (`0xffffff/0x12, 0xebafff/0x20011, ...`).
- `native` -- the whole sequence, and what `set_mode` runs now:
  backlight off, pipe off, port down, panel power off (status
  `0x8000001`, the cycle delay bit set), `PORT_CLK_SEL` none, the cycle
  delay waited out, clock back, panel on (status `0x80000008`), 210 ms,
  link training, the timings and M/N from the EDID, pipe on, T8,
  backlight. The computed registers reproduce the firmware's to the bit
  (`0x81f077f 0x81f077f 0x7cf07af 0x4550437 0x4550437 0x44d043f`, data
  M/N `0x49e1f6/0x800000`, link `0x41ac6/0x80000`). About a second
  dark, then the desktop back intact (the maintainer's eye).
  **The one thing that failed on the way**: AUX answers 30 ms after
  panel-on and training started then fails with lane status 00 and no
  adjust request; waiting the spec's 210 ms T1+T3 fixed it. The DPCD
  0x100..0x10F block and 0x600 read identical before and after the
  power cycle, so the panel's reset does not clear them (they are
  rewritten anyway, as i915 does).

**Stage 4a, the panel fitter (2026-09-03):** the mode list is the
native size plus every ladder entry below it; `set_mode` is a pipe
cycle around `PIPESRC` and the fitter window (`intel_modeset_fit`),
the link and panel power untouched, a blink on the panel.
`system.scaling` = aspect | full | center chooses the window
(`intel_display_fit_window`, KTESTed). Three flashes went to the
fitter appearing inert -- every register read back as written and the
source sat unscaled at the top-left, even its position ignored -- and
the cause was the write order: `PF_WIN_SZ` arms the fitter, so it goes
last (`PF_CTL`, `PF_WIN_POS`, `PF_WIN_SZ`, i915's `ilk_pfit_enable`).
Confirmed by eye at 1600x900 filling the panel. The next day 1366x768
centred came up SKEWED: the window's position and size were each
rounded to even, which left it two pixels narrower than the pipe's
active area, and the hardware rule (i915's
`intel_pch_pfit_check_dst_window`) is `panel = 2 * position + size`
exactly. Fixed in `intel_display_fit_window()` and held by a KTEST
over every ladder mode and policy. Still to do in stage 4:
external outputs on DDI B-D -- deferred on 2026-09-03 because the test
laptop's only external connector is micro-HDMI with no adapter to hand;
the maintainer has a second Broadwell laptop it can be done on later.

**Stage 3, sized from that.** It is DP link training, not just a
register sequence: after `DDI_BUF_CTL` goes down the panel must be
retrained -- native AUX WRITES to DPCD 0x100..0x103 (link rate, lane
count, training pattern), `DP_TP_CTL` patterns 1 then 2 with the
lane status read back at each step and the voltage swing/pre-emphasis
loop (`DDI_BUF_TRANS` entries for eDP on BDW), then the normal pattern.
Around it: the pipe/transcoder disable order from the PRM, `PP_CONTROL`
with the sequencer's own delays honoured by iteration-bounded spins
(this runs inside a syscall on the laptop -- no `coarse_ticks()`), and the
backlight last. Every wait is bounded, every step logs its readback,
and the exit criterion is the readout above reporting `MATCHES` after
the driver's own programming. Only the laptop can show any of it, with
`reboot` over `tools/dev/remote.py` as the recovery.

The QEMU suite can cover none of stages 3-4; what it covers is the
EDID parser, the readout's decoders, and the `resolution` setting's
plumbing when the Intel driver starts listing more than one mode.

### GPU compositing, route 1: every display plane the pipe has, one window each

KWin's and Mutter's GPU compositing stands on Mesa and the kernel's
i915 driver; SaunaOS's Intel driver is display-only (modesetting, the
cursor plane, page flips). The four routes below are what that leaves,
smallest first, and were set out on 2026-10-18 after `gui compositor`
first split a frame by stage on the ASUS (1920x1080, transparency on: a
full frame 29.5 ms, 18.2 ms of it glass; off: 8.3 ms, the wallpaper 3.9
and the present 1.9). This route is the first: a gen8 pipe has a
primary, a sprite and the cursor plane, gen9 three universal planes, so
a few windows can be handed to the display hardware and composited by
it -- no command submission at all. It follows the sprite-plane stage of
`docs/design/scanout-design.md` and generalises it from the maximized window to
the top few. Weeks.

### GPU compositing, route 2: a minimal render path on the Intel 3D engine

Batch buffers and execlists on the render ring, a GGTT/PPGTT mapping per
client buffer, and hand-written 3D state for textured, alpha-blended
quads (and a blur pass) -- the part of Mesa's Intel driver a compositor
needs, done by hand for gen8 (the ASUS's Broadwell) and gen9 (the Kaby
Lake desktop). Many months, and specific to those two generations.

### GPU compositing, route 3: a Mesa port

Mesa with its Intel driver over libdrm: needs the kernel's i915 uAPI
(GEM objects, execbuffer, contexts), threads, a dynamic linker and a far
larger POSIX surface than tolibc has. Likely the longest of the four,
and a port Mesa's pace would keep moving.

### GPU compositing, route 4: virtio-gpu 3D (virgl)

The virtio-gpu 3D commands, rendered by the host's GPU through
virglrenderer. Within reach of the existing virtio-gpu driver, but it
runs only under QEMU, so it speeds up no real machine -- a test bed for
routes 2 and 3 at most.

### Intel blitter acceleration on the BCS ring

A ring buffer or execlist context on the blitter engine and
`XY_SRC_COPY_BLT`/`XY_COLOR_BLT` commands. The display interface
already has the two capability bits and `gfx.c` falls back to its own
loops without them. The compositor blits a frame in a few milliseconds
in software, so this is a measurement first: `gfxbench` on the laptop
before and after is the case for it or against it.

**Measured 2026-09-03 on the laptop** (`gfxbench 20`, 1920x1080, PAT
write-combining), before and after the write-combining split fix
(`docs/decisions.md`):

| | before | after |
|---|---|---|
| full-screen fill | 1.0 ms (7828 MB/s) | 1.0 ms (7813 MB/s) |
| console scroll, one text line | 36.7 ms | 1.8 ms |
| one-row move (a full-screen copy) | 37.2 ms | 1.6 ms |

The 37 ms was the bug, not the CPU: reads from RAM that had been typed
write-combined by accident. With it fixed, a software fill or copy of
the whole screen is about a millisecond and a half against a 16.7 ms
frame, so a blitter would recover at most a tenth of a frame per
present -- and the compositor already copies only the damaged union.
Not worth the ring, the context and the GGTT mapping of every source
buffer at this resolution; revisit if a 4K panel or a measured
compositor frame time says otherwise.

**THE COMPOSITOR FRAME TIME IS MEASURED NOW, AND IT IS 4.5x THE FIGURE
ABOVE.** `gui compositor` reports what a frame cost as of 2026-09-17
(`userland/apps/system/toywm/wm_render.c`), full-screen and damage-limited kept apart.
On the laptop at 1920x1080:

| | average | worst | samples |
|---|---|---|---|
| full-screen composite | **7.3 ms** | 16.3 ms | 29 |
| damage-limited (the clock tick) | 0.66 ms | 0.70 ms | 5 |

Two readings of that, and they pull in opposite directions. **The
revisit condition named above is MET**: 7.3 ms against a 16.7 ms frame
is 44% of the budget, and the worst frame spends all of it -- so the
1.6 ms number this entry was decided on was measuring a raw framebuffer
copy (`gfx_bench_fill`/`_scroll`), not a composite. **But a blitter
cannot recover most of it**: a composite is text, icons and alpha
blending as well as copies, and `XY_SRC_COPY_BLT` accelerates only the
last. What the number actually argues for is the scanout plane, which
removes a window's content from the composite altogether rather than
copying it faster.

**And the cheapest win it found is not GPU work at all.** A full-screen
repaint happens whenever an overlay is up, because `wm_render_frame()`
discards the damage box for the calendar, the context menu and the
confirm dialog (the Start menu was taken off that list when it learned
to declare its own damage, and `wm_render.c` records that this is what
had made the cursor crawl while it was open). So those three overlays
cost 7.3 ms a frame for as long as they are on screen, and the fix is
the same three steps the Start menu already went through -- no ring, no
context, no GGTT mapping.

Method, so the numbers can be reproduced: `gui compositor reset`, click
the tray clock to raise the calendar (which forces a full repaint every
frame), wait, `gui compositor`. The first frame of a session is excluded
from any conclusion -- it measured 675 ms, because it decodes the
wallpaper, the icons and the font.

### Keyboard console echo and LED writes run from a bottom half, not with interrupts off

`keyboard.c`'s `key_event()` runs whole with interrupts off -- that is
what serialises the IRQ drivers (PS/2, virtio-input) with the polled
one (USB HID) over the modifier state, the dead-key composer, the key
streams and the console terminal. Two slow things ride inside it: the
terminal's ECHO, which can scroll a 1080p console, and the Caps Lock
LED, whose i8042 write busy-waits. Deferring them to just after
`irq_restore()` was tried and rejected in review: an IRQ key could then
re-enter `tty_input()` on the same terminal mid-echo, bytes reordered
around a dead key, and PS/2 and virtio gain nothing (their handler is an
interrupt gate). Linux's shape is a bottom half: atkbd sets LEDs from a
workqueue, and the tty layer pushes input from a work item
(`tty_flip_buffer_push()`). **Measure first, on the laptop**: how long
interrupts stay off for one echoed key at 1080p, and whether that shows
as input latency, before building a work-item mechanism this kernel does
not have yet.

### PS/2 LED writes with no 8042 busy-wait per Caps Lock -- probe like Linux's i8042 (retried CTR read, process context)

`i8042.c`'s `kbd_write()` waits for the controller's input buffer with a
bounded loop of status reads, and `key_event()` runs with interrupts off
-- so on a machine whose firmware decodes no 8042 at all, every Caps Lock
spends that whole loop with interrupts off. Two more costs of the same
missing probe: `mouse.c`'s `mouse_init()` runs its full PS/2 handshake
-- every step its own bounded wait, with interrupts off -- on the first
`win_input_poll()`; and a `kbd_write()` that times out leaves the LED
exchange (`g_led_state`) waiting for an ACK that never comes, so the
next stray ACK is taken as its reply.

A first fix (fad8259c, 72f47ac2, reverted) decided absence from one
write timeout and from a single command-byte probe with a time budget,
and was rejected in review: with the PIT as clocksource there is no time
bound with interrupts off; a controller slow at boot became a
permanently absent keyboard; a key byte landing during the probe could
leave the output buffer full and the keyboard dead; and a wedged
controller cost the whole budget inside IRQ1. Linux's i8042 is the shape
to copy: probe from process context, before the IRQs are wired, with a
RETRIED control-register read and the output buffer flushed around it;
register the ports only then; and return the LED exchange to idle when a
write fails. Not measured on a machine without a controller -- none of
the test machines lacks one.


## A transmit the driver refuses is a DROPPED frame

Measured 2026-09-09 on the RTL8156 bring-up: `net_device.transmit()`
returns -ENOSPC when every transmit buffer is still on the wire, and
the stack has no queue behind it, so the frame is simply gone --
`ifconfig` counts it as `tx … dropped`. With four buffers a 2.5 Gb/s
download refused a third of its own ACKs (654 of 2155 transmits for
1 MB), the peer read that as loss and retransmitted 40% of the data,
and a 16 MB fetch wedged. Sixteen buffers took the count to zero for
that load, which is a bigger bucket, not a fix: a burst larger than the
ring drops again, silently except for the counter. What a real stack
does is queue -- Linux's `qdisc` in front of the driver, and the driver
stopping the queue (`netif_stop_queue`) until a completion frees a
slot. The shape for SaunaOS is a small per-device transmit queue in
`net.c` drained on completion, so a refusal is a wait rather than a
loss; `e1000` and `r8169` have the same seam.


## Protecting kernel memory from device DMA

A device reads and writes PHYSICAL addresses. It never walks a page
table, so unmapping a page does not stop a DMA into it and the kernel's
own address space protects nothing — which is why FireWire and
Thunderbolt DMA attacks worked, and why Linux ships `intel_iommu=on` by
default on most distributions and Windows calls its equivalent Kernel
DMA Protection. Ordered cheapest first, and the split worth keeping in
mind is that **the first two DETECT a scribble after the fact; only the
third prevents one.**

- **DMA guard canaries.** A poison word either side of every DMA region,
  checked after the transfer that used it. Cheap, and it is the idiom
  this kernel already uses for kernel stacks (a guard page plus a
  canary), so it adds a mechanism nobody has to learn. What it cannot do
  is stop the write: by the time the canary is wrong the memory is
  already gone. Its value is turning a corruption that surfaces
  somewhere else entirely into a named fault at the moment it happens.

- **A DMA region registry.** Every `pmm_alloc_contiguous(...,
  PMM_ZONE_DMA32)` taken for a device records its owner and range, and
  the allocator refuses an overlap. This catches the ALLOCATOR handing
  the same physical range to two drivers, not a driver programming a
  device with a wrong address — a narrower fault than the canaries, and
  detected before any transfer rather than after. It is the shape
  `meminfo audit` already has for page-tables-against-allocator.

- **An IOMMU (Intel VT-d).** The actual prevention: parse the ACPI DMAR
  table, build per-device page tables, and map only what a driver
  explicitly hands the device, so a DMA outside that mapping raises a
  fault instead of corrupting RAM. The scaffolding is in place —
  `kernel/acpi/` walks tables already and the PCI layer names every
  device — and QEMU emulates one (`-device intel-iommu`), so it is
  testable headlessly rather than being hardware-only. The cost is that
  every driver's buffer has to go through a map/unmap seam, which is the
  DMA API Linux grew for exactly this reason.

**Why this is on the list.** A 16 MB download to disk comes back corrupt
about half the time (`docs/roadmap/bugs.md`), and the search for it spent a
session eliminating suspects one 16 MB fetch at a time. Any of the three
above would have answered "is something scribbling on memory it does not
own?" directly. Note the honest caveat: DMA overlap was suspected and
then RULED OUT for that bug, so this is not its fix — it is the
instrument whose absence made the question expensive to ask.


## ARP entries that age out

From the 2026-10-04 network review, still true on 2026-10-15: `arp.c`
keeps every resolved entry ("NO RESOLVED ENTRY EXPIRES"), so a peer that
changes its MAC under an IP -- a replaced router, a VM moved between
hosts -- is unreachable until the cache is flushed by a reconfiguration.
Linux ages an entry to STALE and revalidates on use (neighbour
reachability); the smallest shape here is an age and one re-ARP before
trusting an entry older than it. The remaining review items that were
not fixed on 2026-10-15 are the four below and three entries in
`docs/roadmap/bugs.md` (NET-05, NET-08, NET-09 in the review's numbering).


## A network timer service

`tcp.c`'s header says it: retransmission and orphan reclaim run from
`tcp_tick()` inside `net_poll()`, which a blocked reader or the idle loop
calls. A busy machine with nobody reading a connection delays both.
Linux runs them from timers in softirq context. Not measured under load.


## A work budget for receive drains

`e1000.c`'s `drain_rx()`, `r8169.c`, `virtio_net_drain()` and
`net_poll()` drain until empty, so a queue refilled as fast as it drains
holds the interrupt or idle path. Linux's NAPI gives each poll a budget
and reschedules. No saturation test has been run.


## `SYS_SEND`/`SYS_RECV` on a stream socket, and `sendto` refused on one

`net_syscalls.c`'s `send_recv` rejects every `SYS_SEND`/`SYS_RECV`,
even on an established TCP socket, while `read`/`write` and stream
`recvfrom` work; and `net_sock_sendto()` falls past the ICMP case into
UDP output for a TCP socket. Dispatch stream calls to the stream helpers
and refuse `sendto` on a stream socket (`-EISCONN`/`-EOPNOTSUPP`).


## `net_register()` refuses an MTU the stack's 1500-byte frame and datagram buffers cannot carry

`net_register()` defaults a zero MTU and accepts anything else, while
`ipv4.c`'s datagram buffer is 1500 bytes and `eth.c`'s frame 1518. No
driver exceeds them today (CDC-ECM clamps to `NET_MTU`), so this is
hardening, not a live overflow.


## The adapter switch on the Realtek USB NICs, as r8152 takes the chip down and up -- a PHY power-down left the 8153 dead

`net_device.set_admin` takes the PHY down on `r8169`, `aq` and `e1000`.
`rtl_usb.c` had one for a day (2026-10-19): it wrote BMCR's power-down
bit from its poll and restarted autonegotiation on the way back, and on
the ASUS's UE300 (RTL8153) the link came back UP at 1000M but no frame
passed -- DHCP unanswered through a `devctl disable`/`enable` rebind,
cured only by a replug. So the chip needs more than its PHY: Linux's
r8152 brings it down with `rtl8153_down()` (RX/TX off, the FIFO
drained, its own power sequence) and back with `rtl8153_up()`, and
FreeBSD's ure(4) re-enables RX/TX on every link-up, which the 8153 chip
file does not do today (the 8156's `link_changed` does). Proving it
needs the adapter in reach of hands: switching it off cuts any remote
session through it, so test it with a detached script that rebinds the
device if no traffic returns (`devctl`) -- and keep a replug ready.

- [x] ~~File Manager virtual folders (Trash, Recent, search, ZIP, folder sizes) still hold 256 entries each (`PANE_FILES`).~~ DONE 2026-11-04 (675c4d3f): the bin, an archive's folder and folder sizes grow to fit, search already did, and Recent lists its store's own bound (`URECENT_MAX`). The entry as written: A real folder lists whole since `uui_fileview` pages `SYS_LISTDIR_AT` into its own array (the File Manager once said "256 items (more)" for a copied Windows folder of 570 files). The virtual folders keep static arrays sized `PANE_FILES` in `fm_trash.c`, `fm_recent.c`, `fm_search.c`, `fm_archive.c` and `fm_sizes.c`; their `list` callbacks are now handed a growing buffer but stop at their own bound. Uncapping each means a growing array in its source (`docs/conventions/INDEX.md`, allocate and grow).


## A disk file's `read` that misses the cache, and its `write`, without the kernel lock: a lock-free handler that sleeps mid-call

What is left after the cached read went lock-free (2026-11-30,
`docs/design/smp-design.md` stage 7): a read the disk cache cannot answer
declines to the kernel lock, as every tfs3 and FAT32 write does. Both
sleep -- a disk wait, a commit wait, an inode lock -- so the caller needs
a real mid-call park without the kernel lock, at depth 0, with the
lock-free park's take-first hand-over the first shape to try, and the
block layer and each driver's submit and completion off the kernel lock
under it (FreeBSD's Giant removal went driver by driver). A write also
stages into the running transaction, allocates, and owes fswatch, image
cache and dirgen notes, each to audit. Still declining for every file,
too: strace and a sandboxed process, and the stall and kstack tables are
written under the kernel lock.


## The disk cache's one lock split -- 39-74% of its takes wait under four cached readers

`block_cache.c`'s spinlock (2026-11-30, `bcache` in `lockstat`) is taken
per 4 KiB page, twice for a hit (the page, then the counters), and moves
an inactive page to the active list on its second use. Under four copies
of `syscall_bench dir /var/tmp reads` on KVM's four vCPUs 39-74% of its
takes waited, the busiest run 30% held; on the ASUS 42-48%, 25-27% held. Linux's page cache looks pages up
in an xarray under RCU and takes no lock for a hit; the smaller step here
is a lock per hash bucket with the counters per core, and the LRU move
batched or skipped for a page already active.


## FAT32 and exFAT answering a cached read lock-free as tfs3 does (`read_range_nowait()`)

Only tfs3 sets `fs_ops.read_range_nowait`; `/boot` and a stick's files
still read through the kernel lock. The rules are the convention's
(`docs/conventions/storage.md`, "A `read_range_nowait()` writes nothing
of its volume"): `blkdev_read_cached()` for every sector, per-core scratch
in place of the mount's sector buffer, no FAT-chain cache filled.


## A lock-free scheduler event switching into a context that holds the kernel lock

An AP's lock-free scheduler event (`scheduler_ap_event_lockless()`,
`docs/design/smp-design.md` stage 7) switches only into a context saved at
kernel-lock depth 0 and declines otherwise, so with spinners shared with
the boot core only about 38% of an AP's events stay lock-free (KVM, four
vCPUs). Built 2026-11-21: switch in anyway, let the run-queue lock go,
then take the kernel lock for the incoming context (`bkl_switch_in()`).
Every AP event then went lock-free, and the KTEST suite panicked 2 runs
in 2 on core 1 during the `kmutex` tests -- `bkl: return to ring 3 still
holding it (depth 1)`, then RIP 0 -- and passed 2 in 2 with it taken
out. What differs: the core waits for the kernel lock on the OUTGOING
context's stack for as long as the holder keeps it, with the incoming
context already RUNNING. Which reader that breaks is not established.
To come back to with the wait widened on purpose and a KTEST that turns
red on it, as the interrupts-in-syscalls audit proved its windows.

**The candidate shape, 2026-11-22**: the lock-free pipe park met the same
wall (it never parked once while it declined, every next context being
at depth 1) and takes the kernel lock FIRST, on its own stack, before
anything is picked or marked, then picks again; the parker is saved at
depth 0 and `bkl_load_depth()` hands the lock on (`bkl_take_for_switch()`).
29760 of 32768 parks then went lock-free, KTEST and the ring-3 suite
clean. An event could do the same; what it must settle first is the
tick's acknowledgement (`ack`), which the event path sends before a
switch that may now wait for the lock.
