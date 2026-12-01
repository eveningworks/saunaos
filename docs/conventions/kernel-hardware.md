# The kernel: drivers, hardware and time

PCI, USB and xHCI, virtio, interrupts and the APICs, input and sound devices, display drivers, clocks and power.

These are the conventions indexed by headline in
`docs/conventions/INDEX.md` but not carried in full there -- the index
holds the rule and this file holds the reasoning and the trap. **The
headline of every entry here also appears in that index**, so a session
can see the warning without loading the body; come here when you are
actually working in this area, or when a headline there tells you
something you did not know. CLAUDE.md itself carries only the
conventions that fire UNANNOUNCED.

Same bar as `docs/decisions.md`: an entry earns its length from the
INVARIANT (what must stay true) and the TRAP (what breaks if you edit
this the obvious way), not from how much history it accumulated.

---

- **Monotonic time is an INTERFACE, and wall clock is not one of its
  implementations.** `kernel/include/kernel/clocksource.h` -- sources register like
  `display_driver`s, best rating wins (PIT 110, TSC 300), and the core
  converts a raw counter with a mult/shift pair so the overflow
  reasoning lives in one audited place. The WALL clock stays out of it:
  "what time is it" jumps when the clock is set and says nothing
  about elapsed time, which is why Linux separates clocksource from RTC
  too. **The TSC needs an INVARIANT TSC** (CPUID 8000_0007H EDX bit 8),
  or its rate changes as the CPU throttles and every duration is
  silently wrong. **Reaching that path is the trap**: plain TCG cannot
  and KVM withholds it even under `-cpu host`, so the ONLY way is
  `python3 tools/lib/vm.py --kvm --cpu host,+invtsc`. `notsc` on the GRUB
  line forces the PIT back, so the coarse path stays reachable -- same
  rule as `nopat`/`ata nodma`.

- **THE WALL CLOCK IS A SOFTWARE CLOCK ANCHORED TO THE CLOCKSOURCE, AND
  THE RTC IS READ ONCE AT BOOT.** `api/ktime.h` holds two numbers -- an
  epoch and the clocksource reading it was taken at -- and every query is
  the difference added to the epoch. Before this, `rtc_read_local()` did
  a CMOS read per call, so the taskbar's once-a-second redraw spun on the
  update-in-progress flag and the clock could only ever move in whole
  seconds. This is Linux's timekeeping in miniature, and it is
  deliberately NOT a `struct clocksource`: a clocksource must be
  monotonic and this one jumps whenever it is set, which is the exact
  distinction `clocksource.h` already refuses to blur.

  **EVERYTHING THE KERNEL HANDS OUT IS UTC.** `ktime`, `SYS_GETTIME`,
  `SYS_SETTIME`, libc's `time()` and every filesystem timestamp are one
  reckoning, so a client may read the clock, add a second and pass it
  back. Converting to a local time is RING 3's, in libc (`tzset()`,
  `localtime()`, `tz_localize()`), reading `/etc/timezones`.

  It was not always: `SYS_GETTIME` answered in local civil time and
  libc's `time()` was a local-derived epoch, which meant the kernel
  carried a 92-city database and two DST rules to convert with. Three
  reckonings that looked alike is what that cost, and `QUERY_CLOCK`
  existed only because nothing else could report UTC.

  **A set STEPS, and write-back to the CMOS is part of it.** `rtc_write()`
  brackets its six register writes with register B's SET bit, which
  freezes the RTC's own update cycle -- without it a write landing
  mid-update is discarded, and the failure is a clock that is right four
  times in five. It reads back the BCD and 12-hour bits rather than
  imposing 24-hour binary, because that setting belongs to whatever else
  boots on the same hardware. A failed CMOS write does NOT fail the set:
  the correction is already live and all that is lost is its surviving a
  reboot, which is logged.

  **AND QEMU RE-SEEDS ITS RTC FROM THE HOST CLOCK ON MACHINE RESET**, so
  no test under emulation can prove the write survived a reboot --
  measured, by watching the guest's own boot-time "rtc: hardware clock
  reads" line come back matching the host to the second.
  `tools/tests/sweep/ntp_test.py` SKIPS that one check and says which case it saw;
  the write itself is proved in-boot by a KTEST reading the hardware back.
  **On real hardware it survives** -- measured on the test laptop
  2026-09-03: after a sync and a reboot the clock was still right with
  `clock.step.count` at 0, so it had come from the CMOS.

- **SETTING THE CLOCK IS `SYS_SETTIME`, AND SPEAKING NTP IS A RING-3
  PROGRAM'S JOB.** The kernel exposes one verb for the clock and knows
  nothing about servers, intervals or protocols -- the same split that
  keeps DHCP in `/bin/dhcp` behind `SYS_NET_CONFIG`. `/bin/ntpd` is SNTP
  (RFC 4330): one server, and a STEP rather than a slew, because
  `ktime`'s epoch-plus-delta has no tick rate to adjust. Anything
  measuring an interval uses `SYS_MONOTONIC_NS`, which a step cannot
  move, so the blast radius of a step is bounded to wall-clock readers.

  **The three settings live in the registry, and the service is started
  always and idle until one of them says otherwise.** `system.ntp` ships
  `off`, so a stock machine sends no packet to anyone; turning it on in
  System Settings needs no service enabled as well, which is
  `systemd-timesyncd`'s shape. Contrast `telnetd`/`tftpd`, which ship
  DISABLED because they have no setting to gate them.

  **`SYS_SETTIME` has no permission check, and that is a gap rather than
  a decision** -- there is one user here and no capability model, so any
  process can move the clock. Linux gates it behind `CAP_SYS_TIME`; this
  is one of the calls that grows a check when multi-user lands.

## EVERY KEY REPORTS SOMETHING, AND THE KEYPAD REPORTS CHARACTERS.

The `KEY_*` set grew one code per caller, which left Insert, the Menu
key, the three locks, Pause, Print Screen and the whole numeric keypad
producing NOTHING -- not an unknown code, nothing, because the layout had
no entry for them and the key was indistinguishable from one nobody
pressed. **An app cannot bind what it never sees.** Found by porting
Doom, which binds F1 through F11 against a kernel that emitted four of
them.

Five things to know:

- **The function row is complete, F1-F12.** Half a row is worse than
  none -- F6 and F9 are quicksave and quickload.
- **The keypad emits the characters on its keycaps**, not new codes: its
  purpose is typing numbers, and an app needing twelve new `KEY_*`
  values to receive a `7` would be the wrong shape. Keypad Enter is the
  same `\n` the main Enter sends.
- **NumLock's off-state is deliberately not modelled.** It needs lock
  STATE this kernel does not keep for Caps Lock either, and the failure
  mode is a keypad that types nothing while the light says otherwise.
- **Pause is six bytes and has no break code** (`E1 1D 45 E1 9D C5`), so
  the PS/2 parser reports its release itself, at once, with no wire byte
  -- every layer above sees a press and a release. The swallow count is
  checked BEFORE the `E1` test: the sequence carries a second `E1`.
- **The fake shifts around Print Screen are dropped.** PS/2 brackets
  PrtSc with `E0 2A` / `E0 AA`; taking them at face value reports a
  Shift nobody pressed, and leaves `shift_pressed` stuck on if the
  release half is missed.

The lock keys report their press and change nothing, which is honest
about there being no lock state here. See `docs/decisions.md`.

## A DMA TARGET MUST NOT BE ON THE STACK, AND THE FAILURE IS A CORRUPTED SAVED REGISTER SOMEWHERE ELSE

A buffer a device writes into is reached by PHYSICAL address and filled
by hardware, on hardware's schedule and at hardware's chosen length. A
stack array as that target is wrong for a reason the size of the array
does not fix: the length is the DEVICE'S to decide, so a device that
returns more than it was asked for writes past the array and into the
frame -- saved registers, the return address, the caller's locals.

**The failure never looks like the bug.** `usb_read_string()` read a
string descriptor into a 256-byte stack buffer and the language-id list
into a 4-byte one. Nothing failed there. What failed was two frames up
and much later: `usb_enumerate_device()` kept its `struct
usb_device_info *d` in RBX across those calls, the overrun rewrote the
saved copy, and the next use of `d` was a general protection fault in
`usb_parse_config_interfaces()` -- a function whose own descriptor walk
is correctly bounded and which was handed a wild pointer by a caller
that looked fine. Read the panic as "who corrupted my caller", not as
"what is wrong here".

**Put it in a static, aligned, sized past the largest request** -- the
shape `g_desc_buf` already had forty lines above, whose comment states
this rule. Static rather than heap because this runs at boot and the
ring-0 frame budget is 1 KiB; and NOT a buffer another live parse is
holding, which is why the string reads got their own rather than
borrowing that one.

**QEMU cannot show you this.** No emulated device over-returns, so the
whole class is invisible to every automated test here, and the only
oracle is real hardware. That is also why it survived so long: the same
code enumerated QEMU devices perfectly for months.

## A BAR'S SIZE IS PROBED ONCE, AT ENUMERATION, AND A DRIVER ASKS `pci_bar_mem_size()`

`pci_init()` sizes every memory BAR with the standard probe (decode
off, write all-ones, read the mask back, restore) and records the
answer in `struct pci_device.bar_size[]`; `pci_bar_mem_size(dev, index)`
is how a driver reads it. **No driver runs the probe itself**: it turns
the device's decode off, so run from a driver it would run under
whoever is already using the device. Enumeration is before interrupts
and before the console reaches a framebuffer, which is what makes the
window safe -- the same reason Linux sizes in `__pci_read_base()` and
hands drivers `pci_resource_len()`.

Three things to know. **A type-1 bridge header has TWO BARs**, and its
0x18 holds bus numbers -- the probe is bounded by header type, or it
renumbers the bus behind a bridge. **A host bridge keeps decoding
throughout** (Linux's `mmio_always_on`): some chipsets hang when it is
switched off. And **0 means "could not size"**, not "zero bytes" -- a
consumer treats it as no bound, which is why the xHCI walk keeps a
64 KiB fallback. The consumers today: `xhci.c` bounds its extended
capability walk by BAR0, `virtio_pci.c` refuses a capability window
past its BAR, and `pci_msi.c` refuses an MSI-X table past its BAR.
`lspci` prints the size after each memory BAR.

## USB IS xHCI ONLY, ITS PORTS WAIT ON PED RATHER THAN PRC, AND EVERY DMA OBJECT IS ITS OWN FRAME

`kernel/drivers/usb/` is the BUS: one host controller driver
(`xhci.c`), the device enumeration on it (`usb_enum.c`), and a USB2 hub
class driver (`usb_hub.c`, part of the topology rather than a device on
it). **Everything that RIDES the bus lives with its class registry** --
`input/input_usbhid.c`, `sound/sound_usb.c`, `net/net_usb_ecm.c` and
`net/rtl_usb.c` (with a chip file per Realtek part beside it) -- and
enumeration reaches each through the
`_bind`/`_unbind` pair `usb.h` declares. See `kernel/README.md` and
`docs/decisions.md`.
UHCI/OHCI/EHCI are found by prog_if, named in the log
and refused: a machine that needs this driver -- one with no PS/2 port,
which is everything since roughly Skylake -- has xHCI and nothing else.

**ENUMERATION RECORDS EVERY INTERFACE, AND HID BINDS EVERY BOOT ONE.**
A wireless receiver is a keyboard interface followed by a mouse
interface on one plug, and a walk that stops at the first HID interface
binds the keyboard and leaves the mouse silently dead -- which is
exactly what shipped first. `usb_parse_config_interfaces()` is exported
and KTESTed against a canned receiver descriptor because QEMU has no
stock composite HID device to test with.

**HOT-PLUG AND HALT RECOVERY ARE DEFERRED WORK, NEVER DONE IN THE EVENT
DRAIN.** A port change event only sets a pending bit; enumeration and
the Reset Endpoint/Set TR Dequeue pair are synchronous command
submissions that would deadlock on the single-consumer guard if run
from inside `xhci_service()`. `xhci_deferred_work()` runs them from the
controller's poll. Two traps already paid for: **the bring-up itself
raises a connect change for a device that was there all along**, so a
deferred attach must skip a port that already has an enumerated device
(acting on it re-resets a working port and kills its endpoints -- the
boot keyboard measurably dropped its first keystrokes); and **a failed
enumeration must disable its slot**, or every retry burns a fresh one.

**THE CONTROLLER'S POLL RUNS BESIDE ITS IRQ, deliberately breaking
virtio_input.c's either/or.** On real hardware the BIOS-reported INTx
line can be plausible and dead (a stale PIRQ value), and a driver that
trusts it has a mouse that is silently, permanently deaf. The poll is
the backup; the single-consumer guards (`xhci_service()`'s and
`usb_hid_service_all()`'s) are what make the double drain safe. The
per-HID sources still leave `poll` NULL when the IRQ is live -- their
decode rides the controller's poll. See `docs/decisions.md`.

**PORTS ARE POWERED BEFORE THEY ARE SCANNED when `HCCPARAMS1.PPC` says
they need it.** On such a controller ports come out of reset UNPOWERED
and CCS never rises, so a connected mouse reads as an empty port with
nothing logged. QEMU reports PPC=0, which is how the branch stayed
unwritten for the driver's whole QEMU life -- it first runs on hardware.

**HUBS ARE USB2 ONLY, AND A CHILD'S SPEED IS NOT ITS ROOT PORT'S.**
`usb_hub.c` rides the same machinery HID does (the status-change pipe
is an ordinary interrupt-IN endpoint whose reports are port bitmaps)
and adds the port state machine: power, reset, the route string, and
the TT fields naming the HIGH-speed hub that does split transactions
for a low/full-speed child. A USB3 hub is refused by name. Endpoint
intervals must come from the DEVICE's speed (`g_slots[].speed`), not
the root port's -- behind a hub the two differ. QEMU's `usb-hub` is
full-speed, so the TT path is spec-correct but hardware-only.

**There is no HCD ops table**, and that is a decision rather than a
deferral: one implementer, no plausible second. `virtio_pci.c` makes the
same call for its transport, under four device drivers. The seam that
does exist is `xhci.h`, a plain header splitting xHCI mechanics from USB
semantics, and it has two real callers on day one.

**A PORT RESET WAITS FOR PED, NOT FOR PRC.** The spec says a completed
reset raises the Port Reset Change bit, and real hardware does. QEMU
performs the whole USB2 reset synchronously inside the register write
and signals it by setting Port Enabled instead, never raising PRC at
all -- so a loop waiting on the change bit spins its entire backstop and
then declares failure for a port that came up perfectly (`port 5 reset
did not complete`, immediately followed by `port 5: connected,
enabled`). Half a second of boot, and a log line that sends the next
session looking in the wrong place. Wait on the outcome.

**PORTSC IS SEVEN RW1C BITS AND ONE WRITE-1-TO-DISABLE BIT**, so the
obvious `portsc |= PR; write(portsc)` disables the port *and* clears
every change bit it happened to read as 1. Every write goes through
`portsc_write()`, which masks both sets off. This is the most commonly
shipped xHCI bug there is.

**ACKNOWLEDGING AN INTERRUPT WRITES BACK ONE BIT, NEVER THE REGISTER.**
`USBSTS.EINT` and `IMAN.IP` are both RW1C, so a read-modify-write either
fails to deassert the shared level-triggered line -- the storm that hung
this guest 3 boots in 3 during virtio-input, and only under KVM -- or
clears a status bit belonging to another device. `xhci_ack_interrupt()`
is the one place either is touched. The publish-first/enable-last
ordering below applies unchanged.

**EVERY DMA OBJECT IS ITS OWN 4 KiB FRAME.** The spec wants 64-byte
alignment on rings and contexts and forbids a ring segment crossing a
64 KiB boundary; `pmm_alloc_contiguous()` promises only 4 KiB alignment.
A 4 KiB-aligned 4 KiB block satisfies the first trivially and cannot
cross the second, so the rule never bites -- at the cost of ~36 KiB of
waste for one keyboard, which is nothing. **Do not pack two objects into
one frame**: the second one's alignment immediately becomes something a
human has to maintain, and both failure modes are silent.

**THE EVENT RING HAS ONE CONSUMER AT A TIME.** The interrupt handler and
any synchronous waiter both drain it, so a re-entrancy guard turns the
second caller into a no-op. Turning the handler away is safe because it
has already acknowledged the line.

**A CONTEXT ENTRY IS 32 OR 64 BYTES** (`HCCPARAMS1.CSZ`) -- QEMU says 32,
much real hardware says 64 -- so nothing indexes a context by a
constant. Reading it wrong reports no error; the controller simply
parses garbage.

**`input_report_rel()` WANTS UP-POSITIVE dy**, which is the PS/2 sense
and the opposite of what HID and evdev both report. `input_usbhid.c` and
`virtio_input.c` each negate on the way in. This was written down
nowhere until a driver got it wrong and a KTEST caught it; `input.h`
states it now.

`USB=none|xhci|xhci+mouse` on `make run`, `--usb` on `tools/lib/vm.py`
(which adds `xhci+hub`: keyboard and mouse behind a `usb-hub`, the
route-string path), and **attaching a `usb-kbd` takes the keyboard away
from PS/2** because QEMU routes keystrokes to it -- which is why the
axis is off by default, and what makes `tools/tests/sweep/usb_test.py`
self-controlling.

## THE xHCI DRIVER IS FOUR FILES, AND WHAT CROSSES THEM IS `xhci_`-PREFIXED

`xhci.c` finds and brings up the controller (discovery, the legacy
handoff, the Intel port mux, rings, init, `lsusb`'s dump);
`xhci_xfer.c` is contexts, the command ring, transfers, endpoints and
the event ring that completes them (Linux's `xhci-ring.c`);
`xhci_port.c` is the root ports -- socket pairing, resets, the recovery
ladder, attach and the deferred work (Linux's `xhci-hub.c`);
`xhci_ring.c` is one TRB ring as a data structure. They share
`kernel/drivers/usb/xhci_internal.h`, which nothing outside the driver
includes. **A function or global that crosses files is named `xhci_*`**
(the controllers are `g_xhcis`): the kernel is one link, and a
generic name like `reset_port` made global is a collision waiting for
the next driver. Root-port behaviour goes in `xhci_port.c`, never back
into `xhci.c` (acedf0e8).

## EVERY xHCI CONTROLLER IS DRIVEN, AND A USB DEVICE IS A `usb_dev_t` -- NEVER A `uint8_t`

A machine may have several controllers (a Ryzen board: one in the CPU,
one in the chipset), and each is a `struct xhci_hc` with its OWN slot
and endpoint tables, completion records and drain guard. **Per-controller
state goes in that struct, never at file scope** -- shared, one
controller's completion satisfies the other's waiter. Inside the driver a
function takes `struct xhci_hc *hc` and a bare `uint8_t slot`, which is
that controller's numbering (and what a Slot Context's TT field wants).

**Above the driver a device is a `usb_dev_t`** (`usb.h`): the
controller's index in the high byte, the slot id in the low --
`usb_device_info.slot`, every class driver's copy, every `xhci_*` call's
first argument, and the ring-3 ABI's `slot` fields. **Stored in a
`uint8_t` it still works on the first controller**, where the two
numberings agree, and names a device on the wrong bus on every other, so
no test on a one-controller guest can see it. Check a change with
`-Wconversion` on the USB files, and run `usb_multi_test.py`. **A
syscall's id is checked whole before it is narrowed** (`usb_claim.c`).
The first controller's devices keep the names they always had;
`USB_NAME_FMT_BUS` in `query_abi.h` is the rule for the rest. See
`docs/decisions.md`.

## THERE IS A LOCAL APIC NOW, AND A DEVICE MAY BE ON A VECTOR INSTEAD OF A LINE

`kernel/arch/x86_64/lapic.c` enables the Local APIC; `pci_msi.c`
programs a device's MSI or MSI-X capability to deliver on one of its
vectors. Every driver that takes interrupts asks for one now -- the
xHCI, Intel HDA, AHCI, AC'97, e1000, virtio-input and virtio-net --
and each falls back to its pin on a machine or a device that has none.
Five things to know:

- **ENABLING THE LAPIC MOVES THE 8259's WIRE, and that is the one way
  to break the machine here.** Before it is enabled the PIC drives the
  CPU's INTR pin directly; after, INTR is the LAPIC's and the PIC
  reaches the CPU only through LINT0. `lapic_init()` programs LINT0 for
  ExtINT and LINT1 for NMI -- "virtual wire mode" -- before it returns.
  Get that wrong and the timer, the keyboard and the disk stop at once,
  which does not look like an APIC bug, it looks like a hang on the
  first tick.
- **MSI-X FIRST, THEN MSI, THEN THE PIN, AND THE FIRST TWO RUNGS ARE
  `pci_msi_request()`.** The order Linux's `pci_alloc_irq_vectors()`
  uses, and not academic: QEMU's `qemu-xhci` offers MSI-X and NO MSI at
  all, so a driver that only knew MSI would silently stay on its line on
  the default machine. The INTx rung is deliberately NOT in the helper,
  because it is the part that genuinely differs -- AHCI stays polled,
  e1000 switches to a poll, AC'97 gives up, the xHCI polls anyway.
- **AN MSI VECTOR IS NOT AN IRQ NUMBER**, and `struct input_source` has
  a separate field for it. Reusing `irq` made every HID device on an MSI
  controller report itself POLLED (`irq == 0` already means that) and
  install a poll thunk it did not need.
- **DISABLING INTx IS NOT OPTIONAL.** A device with MSI enabled must not
  also assert its pin; the bit that stops it is in the command register,
  not the capability, and a device left free to assert a line whose
  handler has moved to a vector is exactly the storm `irq.c` warns
  about, on a line nobody is listening to.
- **`nomsi` KEEPS THE WHOLE THING OFF**, which is the fallback a CPU
  with no APIC takes anyway and therefore has to keep working. The EOI
  goes to the LAPIC for a vector and to the 8259 for a line -- sending
  either to the wrong one retires somebody else's interrupt.

**Testing it is about DELIVERY, not configuration.** Every control
transfer in the xHCI driver polls the event ring, so a controller whose
interrupts go nowhere still enumerates, registers its devices and logs
"running". `tools/tests/sweep/msi_test.py` moves the mouse and requires the
interrupt count and the decoded-report count to rise together, which is
the only thing here an interrupt is load-bearing for. Its second phase
does the same for virtio: decoded input events, and an ICMP round trip
that can only arrive through the receive queue.

**AND WHAT LOOKS LIKE A TRAP HERE IS NOT ONE ON QEMU.** The ISR byte
answers "was it me?" for a shared line, and the spec puts it on the
no-MSI-X path -- so a handler gating on `virtio_isr_read()` under MSI-X
*ought* to drop everything. It does not: QEMU's `virtio_irq()` writes
the ISR before dispatching the vector, and a positive control that
removed `virtio_irq_is_ours()`'s early return changed no count at all.
Ask through `virtio_irq_is_ours()` anyway -- the emulator's incidental
behaviour is not something to build on -- but do not claim the trap has
been demonstrated, because it has not been.

## THE I/O APIC DELIVERS EVERY LINE, THE MADT SAYS WHERE AN ISA IRQ ARRIVES, AND A PCI PIN IS REQUESTED -- ROUTED BY `_PRT` ONCE THE NAMESPACE IS UP

`kernel/arch/x86_64/ioapic.c`, `irq.c`, `kernel/acpi/uacpi_prt.c`,
`kernel/drivers/pci/pci_irq.c`. Once `lapic_init()` has run, `ioapic_init()`
re-routes every line the 8259 was delivering onto the I/O APIC, masks
the 8259 and closes LINT0; from then on a line is a redirection entry,
its EOI goes to the LAPIC, and the machine has 24 inputs instead of 15.
Six things to know.

**A DRIVER ASKS `irq_unmask(line)` AND NEVER LEARNS WHICH CONTROLLER IS
LIVE** -- Linux's `irq_chip` in one call. `pic_clear_mask()` is the
8259's own driver and nothing outside `irq.c` calls it. **A PCI driver
REQUESTS its pin and never computes a line**: `pci_intx_request(dev,
handler, ready)` registers, lets INTx through and unmasks, then calls
`ready(dev, line)`, where the driver arms its own interrupt mask. **It
may answer 0, QUEUED**: the line is the `_PRT` GSI as uACPI evaluates it,
and before `kacpid` has the namespace there is no answer yet, so the
device must work POLLED until `ready` runs -- later, from kacpid, with
interrupts off. Arm the device in `ready`, never after the request
returns; set up anything that needs an interrupt (AHCI's NCQ) lazily,
under the device's own lock. `pci_intx_release()` undoes it, queued or
attached. A caller managing the line itself (dev_claim.c) asks
`pci_intx_route()`, which answers `-EAGAIN` while it is not known.

**AN ISA IRQ NUMBER IS NOT AN I/O APIC INPUT.** The MADT's interrupt
source overrides say where each one arrives: IRQ 0 is GSI 2 on every
PC, and the SCI (IRQ 9) is level-triggered. `ioapic_gsi_for_isa()` is
the only place that translation lives; ignoring it boots on QEMU's
default machine and hangs on the first tick on real hardware. A line
with no override is edge/high unless the chipset's ELCR says the BIOS
routed a level (PCI) source there -- Linux's rule too.

**A PCI INTx PIN IS ROUTED BY THE FIRMWARE'S `_PRT`, EVALUATED BY uACPI,
AFTER `\_PIC(1)`** (`uacpi_prt.c`; until 2026-11-29 a reader of its
shapes, `docs/decisions/drivers.md`). Without `\_PIC(1)` the firmware
answers for the 8259 -- q35 hands the e1000 GSI 11 where APIC mode is
20 -- and the `uacpi_prt` KTEST fails. A link's `_CRS` is evaluated with
it, so i440fx's PIRQ links answer the line the BIOS programmed; a
disabled link (no interrupt in its `_CRS`) is not enabled here (Linux
would `_SRS` one of `_PRS`'s), and the BIOS's `interrupt_line` answers
instead, as it does for `acpi=noaml`, no tables, and the 8259.

**A GSI ABOVE 15 IS LEVEL/LOW UNLESS ITS LINK SAID OTHERWISE**, and it
raises a vector in 64-71 (`irq_vector()`); ISA lines keep 32-47. The
`.rep` in `isr.asm` and `isr_table[]` grew by eight together -- the
vector ranges must not overlap, and that file is where it is decided.

**THE PIT IS IN MODE 2, AND MODE 3 IS THE TRAP.** A square wave (mode
3) has two output transitions per period; through QEMU's I/O APIC that
counted as ~2x the tick rate -- the LAPIC timer calibrated against it
to half its count, so the clock ran twice as fast and every `sched`
test that waits on ticks timed out. The 8259 had counted one edge per
period, which is why nothing noticed for months. A rate generator
(mode 2) is one pulse per period on either controller, and what
Linux's PIT clockevent programs. `timer.c` says so beside the write.

**`noioapic` KEEPS THE PIC PATH ALIVE**, which it has to, since a CPU
with no APIC takes it anyway (`nomsi` turns off both). The bring-up
order is load-bearing: `idt_init()` unmasks the tick, keyboard and
serial on the 8259, `ioapic_init()` migrates whatever is unmasked at
that moment and silences the PIC AFTER the entries are live, so no
tick falls in the gap -- the PIT calibrates the LAPIC timer through
the I/O APIC on every boot, which is the check.

## THE TICK IS A CLOCKEVENT, AND ON A MACHINE WITH A LAPIC IT IS NOT THE PIT

`kernel/include/kernel/clockevent.h` is the device that decides WHEN to interrupt --
Linux's `clock_event_device`, and the other half of the split
`clocksource.h` describes. A clocksource is READ; a clockevent FIRES.
Two implementations: `pit` (rating 100, every machine) and
`lapic-timer` (rating 200, per core), and the higher-rated one takes the
tick at boot. `lsdev` reports which holds it and how many interrupts it
has delivered.

The reason it is a registry rather than an `if`: the PIT delivers ONE
interrupt for the whole machine, so an application processor would have
nothing to preempt it with. A per-core timer is what
`docs/design/smp-design.md`'s stage 3 needs, and the clockevent is the object
each core gets one of. Six things to know:

- **THE TICK BODY LIVES IN `clockevent_tick()`, not in a device's
  handler**, so a second device cannot drift from the first. A device
  registers and calls it; what the tick DOES is not the device's
  business.
- **THE INITIAL-COUNT WRITE IS THE ARMING WRITE, and it must be last.**
  The LAPIC timer starts the instant `LAPIC_REG_TIMER_INIT` is written,
  so an LVT still holding a masked or stale vector delivers the first
  tick somewhere wrong. Same shape as the fitter's size register and
  virtio's `DRIVER_OK`.
- **THE OUTGOING DEVICE IS STOPPED ONLY ONCE ITS REPLACEMENT IS
  RUNNING.** The other order leaves a failed `start()` with no tick at
  all -- and nothing able to deliver one to notice. The cost is a
  microsecond window where both fire, which double-counts at most one
  tick.
- **CALIBRATING THE LAPIC TIMER NEEDS INTERRUPTS ON.** It counts against
  `coarse_ticks()`, which on a tick-driven clocksource advances only from
  the timer interrupt, so calibrating with IF clear waits forever -- the
  deadlock `cpuinfo.h` describes for the TSC. `lapic_ce_start()` reads
  RFLAGS and refuses rather than hanging. This is also why
  `clockevent_init_lapic()` is a separate call from `kernel_main()`
  rather than part of `lapic_init()`.
- **THE PIT IS MASKED, NOT STOPPED.** Channel 0 keeps counting when the
  LAPIC takes over, so anything calibrating against it still can and
  re-taking the tick is one write.
- **TWO RATES, AND THEY ARE DIFFERENT THINGS.** `CONFIG_HZ`
  (build.conf's `option hz`) is how often the tick interrupts a busy
  CPU. `COARSE_HZ` is fixed at 100: the rate `coarse_ticks()` counts at, and
  `SYS_TICKS`' `USER_HZ`. `coarse_ticks()` is DERIVED from the clocksource
  where that runs without interrupts, and counted from the tick only
  where it does not.
- **TESTING IT IS ABOUT DELIVERY, NOT CONFIGURATION** -- the same rule
  the MSI entry above states. A LAPIC timer configured and not
  delivering is a machine that has already stopped, and asking the LVT
  what it holds would pass either way. `lapic_timer_ticks()` counts
  interrupts, the KTEST requires it to RISE, and removing the arming
  write kills the boot outright.

**`nomsi` KEEPS THE TICK ON THE PIT**, along with everything else, and
so does a CPU with no APIC -- both paths verified, and neither logs a
failure, because neither is one.

## THE TICK IS ONE DEADLINE AMONG SEVERAL, AND IT STOPS ONLY IN THE IDLE HELPER

With a LAPIC and a clocksource that runs without the tick (TSC or ACPI
PM), the timer is ONE-SHOT: `clockevent_reprogram()` arms it for the
earliest of a blocked process's `wake_at_ns`, the running slice's end
and the next periodic tick -- Linux's hrtimer mode. In the kernel
context's idle wait the tick drops out of that minimum (NO_HZ_IDLE).
`clockevent_select_mode()` logs which mode it took, and why not the
other; `config get clock.tick.mode` answers it from ring 3.

- **ONLY `scheduler_idle_halt()` STOPS THE TICK.** A bare `hlt` in some
  other wait loop keeps it running, which is the safe default for a loop
  nobody has taught to ask for its wakes. Convert a loop to the helper
  once it is the machine's idle point, not before.
- **IDLE WORK THAT IS DUE AT A TIME MUST ASK FOR A WAKE**, every pass,
  with `clockevent_idle_wake_by()` (or `_at_tick()` for a `coarse_ticks()`
  deadline). Otherwise it waits for an unrelated interrupt, which on a
  quiet machine may be seconds. The ATA cache flush, the tfs3 idle
  commit, the cursor blink, a polled NIC and TCP's orphan timers all do.
  A polled INPUT source is periodic by default (`INPUT_POLL_MS`);
  `poll_on_wake` opts out for a poll that only backs up a trusted MSI.
- **EVERY CONTEXT SWITCH RE-ARMS THE TIMER** (`switch_to()`,
  `switch_to_kernel()`), because the slice and the deadlines just
  changed and a switch never returns into the handler that caused it.
- **A DEADLINE WAKE PREEMPTS AN EQUAL, after a 1 ms granularity**
  (`wake_preempt()`, CFS's wakeup granularity). Without it a precise
  deadline was followed by up to a whole slice of waiting for the CPU --
  a 1 ms sleep overshot by 7 ms under two busy processes, 44 us with it.
  An INTERRUPT-driven wake still preempts only from a better level.
- **THE PM TIMER'S 24-BIT COUNTER WRAPS IN 4.7 s**, so a stopped tick
  still wakes every `clocksource_max_idle_ns()` just to read the clock.

## A VIRTIO DEVICE TAKES MSI-X ONLY, ITS QUEUE VECTORS ARE WRITTEN BY `virtqueue_setup()`, AND ITS ARMING WRITE IS `DRIVER_OK`

`virtio_msix_enable()` claims a vector and points the device's
config-change notifications at MSI-X table entry 0; `virtqueue_setup()`
points each QUEUE at the same entry. Four things follow from that split.

- **THE VECTOR IS WRITTEN IN TWO PLACES, and the queue half has to be in
  `virtqueue_setup()`** because a queue's vector is written while that
  queue is SELECTED, and that function is the only thing that selects
  one. So the enable call goes between `virtio_begin()` and the FIRST
  `virtqueue_setup()`. Later and every queue notifies nothing -- which
  is a device that enumerates perfectly and delivers nothing, not an
  error anybody sees.
- **THE DEVICE ANSWERS BY WRITING BACK.** `0xFFFF`
  (`VIRTIO_MSI_NO_VECTOR`) in either register means it could not take
  the entry, and re-reading is the only way to find out. A queue that
  refuses fails the setup rather than being left silent.
- **PLAIN MSI IS REFUSED, not used as a rung.** A virtqueue names its
  message by MSI-X TABLE ENTRY, which MSI has not got, so a virtio
  device on MSI could signal config changes and nothing else. That is
  why this does not call `pci_msi_request()`. And a half-programmed
  device is put back with `pci_msix_disable()` -- MSI-X outranks the pin
  while it is enabled, so a caller falling back to its line would find
  the line never asserts.
- **THE ARMING WRITE IS `DRIVER_OK`, NOT THE INTx ENABLE.** The "publish
  first, enable last" ordering the INTx path documents still holds, but
  the point of no return MOVES: on a pin it is `virtio_intx_enable()` at
  the very end, on a vector it is `virtio_driver_ok()`. A driver that
  sets its own `present` flag after `virtio_driver_ok()` drops whatever
  arrives in between -- `virtio_net.c` sets it before, for that reason.

**Ask `virtio_irq_is_ours()`, not `virtio_isr_read()`.** The ISR byte
answers "was it me?" for a shared line, and a vector is never shared.
See the LAPIC entry above for what a control measured about the ISR
under MSI-X, which is not what the spec would lead you to expect.

## A USB CLASS DRIVER IS A `USB_DRIVER()` ENTRY, AND IT BINDS ONE INTERFACE

`kernel/include/kernel/usb_driver.h`. The core (`usb_driver.c`) names no
driver: enumeration, a claim and a detach all go through
`usb_bind_drivers()`/`usb_unbind_drivers()`. Four things:

- **A MATCH TABLE, NOT A CHECK IN THE CORE.** `USB_MATCH_IF(class, sub,
  proto)` or `USB_MATCH_ID_IF(vid, pid, class)`, with `USB_ANY`. The
  same table decides which CONFIGURATION is driveable
  (`usb_config_driveable()`), so a driver that matches nothing in
  configuration 0 is what moves a device to its next one. A vendor
  interface (class 0xFF) matches only an entry naming the device's ids.
- **bind TAKES ONE INTERFACE** (an index into `d->ifs`) and returns 1 or
  0; first match in link order wins, and a KTEST looks for two drivers
  matching one interface. **A sibling the function needs** -- CDC-ECM's
  data interface, audio's streaming one -- is taken with
  `usb_interface_claim()` inside bind, so nobody else is offered it.
- **unbind STOPS ITS TRANSFERS BEFORE IT FREES** (`xhci_cancel_endpoint()`):
  the slot is still enabled, on an unplug and on a claim of a device
  that keeps running. A refusal keeps the buffers for good.
- **WHO HOLDS WHAT IS PER INTERFACE**: `ifs[i].driver` (a chip-specific
  name if bind sets one, as rtl_usb does) and `QUERY_USB_IF`; the
  device's `bound`/`driver` are a summary -- the first held interface.

## A DEVICE CANNOT REGISTER BEFORE ITS CORE'S init(), AND NOW IT IS TOLD SO

`net_init()` zeroes the device table, and it used to run AFTER
`usb_init()` -- so a USB Ethernet adapter enumerating first registered
into a table that was then wiped. The machine had one fewer interface
and NOTHING SAID SO: the driver's own log line had already printed.

The order is fixed, and `net_register()` REFUSES with a log line before
`net_init()` has run, because CLAUDE.md's rule is that using a subsystem
before its init is a hard failure -- and a silent one is worse than a
panic. **When adding a bus that can register into a class registry,
check where that registry's init() sits in `kernel_main()`.**

## USB AUDIO IS A SOUND DEVICE ON AN ISOCHRONOUS ENDPOINT, AND THE FORMAT IS NOT NEGOTIATED

`kernel/drivers/sound/sound_usb.c` binds a USB Audio Class **1.0 or 2.0**
playback interface and registers a `struct sound_device` -- the second
implementer of that registry, exactly as its class comment predicted.
Five things to know:

- **UAC1 AND UAC2, and the version changes almost everything.** The two
  share subtype numbers and agree on little else: a UAC2 FORMAT_TYPE
  carries no channel count and NO RATE (`bSubslotSize` and
  `bBitResolution` are the whole descriptor), a feature unit's controls
  are two bits wide rather than one, and the request encoding differs --
  UAC1 puts the direction in the code (`SET_CUR` 0x01, `GET_CUR` 0x81)
  while UAC2 has one `CUR` code and puts it in `bmRequestType`. A UAC1
  request sent to a UAC2 device stalls; nothing prints.
- **The format is REFUSED, never resampled.** `abi/sound_abi.h` fixes
  the stream at 48 kHz stereo s16le; a device advertising anything else
  is left unbound, because resampling belongs in `userland/libs/media/usnd.h`
  where it already exists. The endpoint is driven SYNCHRONOUSLY, off the
  bus's own SOF clock, so there is no drift to correct and no feedback
  endpoint to build.
- **A UAC2 RATE IS SET, NOT READ.** Nothing in a UAC2 descriptor states
  a sample rate: it lives in a Clock Source entity, and `SET_CUR` on
  `CS_SAM_FREQ` IS the negotiation -- which is why `set_clock_rate()`
  runs at BIND and a device that refuses it is not bound. The entity to
  address is the one the streaming interface's input terminal names,
  and it may be a clock SELECTOR, whose current pin is ASKED for rather
  than chosen: on the device this was written against the selector is a
  front-panel mode (a DSP path and a direct path), and picking one at
  bind would silently override what the owner set on the hardware.
- **A REFUSAL NAMES WHAT WAS OFFERED.** `usb_audio_parse()` fills a
  `struct usb_audio_report` on every walk -- the UAC version from
  bcdADC, and every AudioStreaming alternate with its channels, bits,
  rate, endpoint and interval -- and the bind logs all of it before
  declining. "No 48 kHz stereo s16 stream" is not actionable on a
  machine nobody here owns; the version and the alternates are. The
  same bytes are readable with `lsusb -D`.
- **THE ENDPOINT LIVES IN AN ALTERNATE SETTING**, which is why
  `usb_enum.c`'s interface walk cannot see it: an AudioStreaming
  interface's alt 0 carries NO endpoints by design (it is the
  "idle, no bandwidth" setting), so the driver parses the raw
  configuration itself and issues SET_INTERFACE before configuring
  anything.
- **A FEATURE-UNIT REQUEST GOES TO THE AUDIOCONTROL INTERFACE**, never
  to the streaming one -- wIndex is `(unit << 8) | ac_ifnum`. Getting
  that wrong is not a refusal you can see: the device fails the
  transfer, and (before the control path learned to notice) that
  presented as a two-million-poll hang per request with ep0 left
  halted.
- **THE RING IS s16 AND THE WIRE MAY NOT BE.** A device wider than 16
  bits gets each sample shifted into the TOP of its subslot by
  `write_sample()` -- into the bottom is a 256x attenuation, which
  sounds like silence rather than like a bug. One packet therefore has
  THREE sizes that must not be confused: `frames` (the rate's share of
  one service interval), `ring_bytes` (what that costs in the s16 ring)
  and `wire_bytes` (what it costs on the wire).
- **The samples are COPIED into a frame of the driver's own**, unlike
  the AC'97's descriptors which point straight into the core's ring.
  192 divides neither the 64 KiB ring nor its 2 KiB chunks, and an xHCI
  TRB may not cross a 64 KiB boundary -- so a zero-copy packet needs
  chained split TRBs at two kinds of edge. Linux's snd-usb-audio copies
  for the same reason.

## AN ISOCHRONOUS PACKET IS THE RATE'S SHARE OF ONE SERVICE INTERVAL, NOT wMaxPacketSize

Two numbers that are equal on QEMU's `usb-audio` and on very little
else, which is exactly how this shipped wrong and passed every test.

- **wMaxPacketSize is a CEILING, not the amount to send.** A device may
  size its endpoint above the rate -- an asynchronous one does, to leave
  room for a fast frame -- and a driver that sends the maximum every
  interval plays the stream FAST, with nothing reporting an error.
  `sound_usb.c` derives `pkt_bytes` from the rate and the interval and
  uses the endpoint's maximum only to configure the endpoint.
- **AND wMaxPacketSize IS NOT 16 BITS OF SIZE.** On a high-speed
  endpoint bits 11-12 are ADDITIONAL transactions per interval, so the
  raw word taken as a size is a packet up to three times too big handed
  to the controller. Mask to the low 11 bits; `xhci.c` does not program
  Mult, so an endpoint that needs it is refused rather than under-driven.
- **THE INTERVAL IS PER-SPEED.** High and super speed carry an EXPONENT
  of 125 us microframes in bInterval; full and low speed carry a count
  of 1 ms frames. Reading one as the other is off by eight -- a stream
  at the wrong rate, again with nothing to report. `interval_us()` is
  the conversion, and `xhci.c`'s `interval_field()` is its twin for the
  endpoint context.
- **AND ONE INTERRUPT PER MILLISECOND, NOT PER PACKET.** A 125 us
  endpoint completes 8000 packets a second; IOC is set on every
  `group`-th TD so the event rate stays at 1000, which is the shape
  Linux's snd-usb-audio uses its multi-packet URBs for. The completion
  then advances the ring by a whole group.

The worked example, measured on a Sound BlasterX G6: `bInterval 1` at
high speed is 125 us, 48 kHz is 6 frames of that, 24-bit stereo makes
36 bytes on the wire -- against a `wMaxPacketSize` of 294, which is that
endpoint sized for 384 kHz plus a frame of headroom.

## AN ISOCHRONOUS ENDPOINT DOES NOT HALT, AND ITS RING RUNNING DRY IS NORMAL

`xhci_add_isoch_out()` / `xhci_isoch_post()`. Three things that are not
true of the interrupt endpoints beside them:

- **Ring Underrun and Missed Service are NOT errors.** They carry no
  TRB pointer (the endpoint is named by the event itself), and treating
  them as transfer failures resets a stream that merely stuttered --
  turning a glitch into silence. CErr is 0 on the endpoint context for
  the same reason: an isochronous transfer is never retried.
- **SIA, not a Frame ID.** Every TD is posted Start-Isoch-ASAP; the
  alternative is tracking the controller's frame counter and predicting
  an interval ahead, which buys nothing for a continuous stream.
- **The completion callback runs INSIDE the event drain**, so a driver
  may refill and re-post from it and must do nothing else -- posting
  touches only its own transfer ring and a doorbell, never the event
  ring the drain owns.

## INPUT DEVICES REGISTER WITH THE INPUT CORE, and the canonical event is evdev

`kernel/include/kernel/input.h`. A device driver does not touch the
keyboard ring or the pointer state directly -- it calls
`input_report_key()` / `_rel()` / `_abs()` / `_buttons()` / `_wheel()`,
and registers a `struct input_source` (name, capabilities, IRQ if it has
one, `poll()` if it does not). `lsdev` lists them.

**A key is an evdev KEYCODE**, Linux's numbering, not an AT scancode --
so a table lifted from a HID or virtio specification lines up without
adjustment. That is the point: a USB keyboard has no scancodes to speak
of.

**AND IT IS EVDEV ALL THE WAY UP NOW, INCLUDING `/usr/share/kbs`.** The layout
tables used to be keyed on AT set-1 scancodes, which made the sentence
above half true: the canonical event was evdev, but anything that was
not PS/2 had to be translated DOWN into set 1 by the input core to be
understood. That table was hand-kept and pointed the wrong way, and it
duly grew a hole -- `KEY_102ND`, the ISO key that carries `|` on every
Nordic layout, so a pipeline could be typed on PS/2 and not on
`INPUT=virtio`, with nothing noticing.

The shape now is Linux's: **`keyboard_feed_byte()` is the only place in
the kernel an AT scancode exists**, it converts set 1 to a keycode on
the way in, and `keyboard_key_event(keycode, down)` is what every driver
reaches -- `input_report_key()` calls it with no translation at all.
`atkbd` does exactly this and nothing above it sees a scancode either.

Two things follow. **A new keyboard needs no table**: report keycodes
and you are done. And **the one table left is the LEGACY one**, so a
hole in it breaks the old path rather than the new -- which is also
what `input_test.c` checks, by requiring every keycode the active layout
maps to be producible from some PS/2 wire byte.

Three traps. **`INPUT_KEY_*` and `KEY_*` are different vocabularies**
(the wire's numbers versus the key ring's; four of them collided when
this was written). **A pointer's bounds are not the screen** -- ask
`mouse_get_bounds()`, since they are whatever `mouse_set_bounds()` was
last given. And **an absolute device is not scaled by speed or
acceleration**: those turn a relative device's counts into comfortable
motion, while an absolute device is already saying where the pointer IS.

## A KEY IS AN `int`: A CHARACTER IS A CODEPOINT, A `KEY_*` SPECIAL IS IN THE PRIVATE USE AREA

`api/keyboard.h`. What the keyboard delivers -- to the console's queue,
in a `WIN_EV_KEY`, through a `struct keycombo` -- is either a character,
a Unicode codepoint up to U+10FFFF (docs/design/utf8-design.md, step 2), or a
`KEY_*` special at 0xF780-0xF79F or 0xF880-0xF888 (every low byte a C1
control, so a mistaken truncation is inert). **Store it in an `int` or a
`uint32_t`, never a `uint8_t`, a `uint16_t` or a `char`**: a byte
silently turns Home into the character 0x97, sixteen bits cannot hold a
codepoint past the BMP, and a signed `char` makes every accented letter
negative, so a `>= 32` gate drops it. Test with `IS_PRINTABLE_KEY()`
(text: it refuses the C1 controls, the surrogates and the whole BMP
Private Use Area) and `IS_SPECIAL_KEY()` (a special), never a
hand-written range. Below a terminal it is bytes again -- a special is
an ANSI sequence and a character its UTF-8 by then (`api/termkey.h`) --
so `read()` on fd 0 is still a byte stream, and **a byte that is already
terminal output (a pty master's write, a serial line) goes to the
discipline (`tty_ldisc_input()`), never through `tty_input()`**, which
takes a KEY and would encode a UTF-8 byte a second time. Why the specials
moved: docs/decisions/drivers.md, the Nordic-keyboard entry.

**A DEAD KEY TYPES NOTHING UNTIL THE NEXT KEY.** Composition is the
layout's (`keyboard_layout_compose()`), behind every driver, so a test
that presses a dead key and expects a character back on that press is
wrong; one that switches layouts mid-accent loses the accent.

## A COMPOSITOR READS ONE ORDERED STREAM OF EDGES, AND NO RELEASE IS EVER SHED

`api/keyboard.h` (`keyboard_try_get_key()`, `keyboard_try_get_physical()`).
While a compositor is attached every press and release goes there and
nowhere else, so never pair the console's ring with a second queue to
rebuild the order -- that lost releases. A queued press always has room
for its release; overflow refuses the newest press, whole. In the
compositor's queue (`kernel/proc/win_input.c`, one queue in arrival
order) a release -- a key's, a position's, a button's -- is marked and
never evicted; notices coalesce and have slots reserved, so none is ever
refused; `win_input_poll()` reads each source only while input's share
has room, leaves the rest queued, and gives each slot to the key stream
not served last. The streams are emptied on EVERY compositor
role change (`keyboard_events_attach()`), and are touched only with
interrupts off. docs/decisions/gui-compositor.md, "One ordered key stream", has why.

## THE KERNEL KEEPS A ROLLING LOG OF KEY EVENTS, AND `kbd` PRINTS IT

`kernel/include/kernel/keyboard_tap.h`, read from ring 3 through
`QUERY_KBDTAP`, printed by `/bin/kbd`. One record per key event carrying
all four encodings the convention above describes: the PS/2 wire byte,
the evdev keycode, whatever entered the console byte stream, and the
modifiers held when it was processed -- plus a sequence number, a tick
count and the edge.

**They are ONE record because a keyboard bug is one stage disagreeing
with the next.** Reading them separately cannot show that, and from
outside every such disagreement looks identical: the key does nothing,
or the wrong thing. This is the probe that had been hand-written for
each of those hunts.

**IT IS OFF UNLESS SOMEBODY TURNS IT ON, AND THAT IS A PRIVACY DEFAULT
RATHER THAN A PERFORMANCE ONE.** A ring holding the last ~128
keystrokes is a keylogger by any honest description, and this kernel has
no privilege model at all: `SYS_QUERY` checks nothing, so while the tap
is on ANY ring-3 process can read what was typed, including at a prompt.
The recording itself is nearly free (~5 KB of BSS and a bounded copy in
the IRQ1 handler); the default is about what the machine holds, not
about what it costs.

`kernel.kbdtap` is the switch -- an ordinary tunable beside
`kernel.kstack_track`, persisted to `/etc`, off out of the box. **Turning
it off WIPES the ring**, so "off" means there are no keystrokes in kernel
memory rather than merely no new ones; enabling wipes too, so a session
starts clean. The sequence numbers deliberately survive a wipe: they are
a counter, not data, and restarting them would let a reader see a number
it had already seen. `/bin/kbd`'s live mode arms the tap while it runs
and disarms on every way out (Esc, Ctrl-C, SIGTERM, the idle timeout),
which is what keeps the common case one command.

**The cost of the default is real and worth stating**: the question this
was built for -- "what did the key I just pressed do?" -- can only be
answered after the fact if the tap was already on. Left off, every use
begins by reproducing the bug. `dmesg` makes the opposite trade, and can,
because a kernel log line is not a record of what somebody typed.

**Linux keeps no keypress history either, for a different reason.**
evdev allocates its buffer PER OPEN CLIENT (`evdev_open()`), so with
nobody holding `/dev/input/eventN` nothing is stored and `evtest` sees
only what arrives after it starts; the input core retains current key
STATE (`EVIOCGKEY`), not history. Its reason is scale -- a ring per
device per client -- rather than privacy, but the posture that falls out
is the same one, and worth arriving at deliberately.

**KEYBOARD ONLY, deliberately.** Pointer motion arrives hundreds of
times a second and would evict every keypress from a ring this size
before anyone could read it.

Five things to know before touching it.

**The gate is in ONE place, `kbdtap_key()`**, because that is the only
function that creates a record; `kbdtap_produced()` needs no test of its
own, since it can only ever attach to a record that already exists. And
**the in-kernel KTEST is what actually proves the gate**, not the GUI
tool: an earlier version of `/bin/kbd` short-circuited on the switch
before reading the ring, so removing the gate entirely changed nothing
it printed and every check written against it stayed green. `--last`
reads the ring FIRST now and reports a non-empty ring under an "off"
switch as an anomaly, loudly -- which is both better behaviour and what
makes a test of it discriminating.

**The wire byte is PASSED DOWN, not stashed in a static.** `key_event()`
in `keyboard.c` takes it as an argument and `keyboard_key_event()` --
the public, every-driver entry point -- passes 0, which is what makes
"this key did not arrive over PS/2" a fact rather than a hole (0x00 is
not a scancode). A static would be written by whichever driver reported
last, so a virtio keypress landing between an 8042 byte and its decode
would be logged carrying somebody else's scancode: a wrong number in the
one tool whose whole job is being trusted about numbers.

**The modifier switch has ONE exit.** It sets the state, then records,
then queues the event -- so the tap and the key event stream cannot
drift into sampling `current_mods()` at two different instants, and a
Shift press reports Shift held rather than absent.

**The ring stores a PACKED record and the ABI hands out a wide one.**
Every query value is 64 bits (`api/query.h`), so storing the wide form
would put 18 KB of mostly padding in the kernel. The packed form is
private to `keyboard_tap.c` and can change without touching the ABI.

**Reading it is a snapshot of a moving ring, and `seq` is what makes
that safe.** The ring is fed from an interrupt, so a reader walking
`0..count-1` may see a record twice or miss one under a burst. Sequence
numbers are monotonic and never reused, so a repeat is recognisable and
a gap is countable -- which is why `kbd` can say *"12 events lost"*
instead of silently skipping. Draining instead would make the log
readable exactly once and break the second reader.

And two things about the TOOL that are properties of this design rather
than of its implementation. **It never reads a keyboard**, including on
the way out, so it can run inside a Terminal window without stealing a
key from the desktop -- and keys typed during a session still reach the
shell afterwards, as they would during any other command. **Live mode
needs a scheduler slot** and refuses a caller with none by name:
there, `SYS_SLEEP` is refused AND the monotonic clock never advances, so
a poll loop spins against a deadline that cannot arrive and takes the
machine with it.

## VIRTIO INTERRUPTS ARE OPT-IN, a forgotten ISR read hangs the machine, and ENABLING IS THE LAST STEP

`virtio_pci_find()` sets `PCI_CMD_INTX_DISABLE` on every device it
claims. A driver that wants interrupts asks which line it is on
(`virtio_intx_line()`), gets everything ready, and only then enables it
(`virtio_intx_enable()`). Its handler MUST read the ISR
(`virtio_isr_read()`) -- the read is what deasserts a level-triggered
line. Skip it and the PIC re-delivers forever: measured, not feared, by
a positive control that hung the guest rather than merely losing events.

**THE ORDER IS THE HALF THAT IS EASY TO GET WRONG, AND IT HANGS THE SAME
WAY.** Between enabling INTx and finishing whatever the handler depends
on there is a window, and an interrupt arriving inside it finds no owner
willing to read that device's ISR -- which is the forgotten-ISR-read
failure arriving by a different route. `virtio_enable_intx()` used to
enable AND report the line in one call, which forced exactly that
mistake: the line is only known once the device can already interrupt,
so `virtio_input.c` registered its handler, its input source and its
`g_count` entry afterwards. A pointer moving during boot then hung the
machine mid-log-line, every time, under KVM and never under TCG.

So the API is two calls now, and the rule is: **publish first, enable
last.** Anything the handler reads -- the device's own list entry, its
`irq` field, the handler registration itself -- is in place before
`virtio_intx_enable()`, and the PIC unmask comes after that. And a
handler must not gate on a counter that enumeration updates at its own
pace: `input_irq_handler()` scans the whole device array and tests
`present && irq`, both of which are set before the device can assert.

`tools/tests/sweep/virtio_input_test.py` injects pointer motion from the instant
QEMU starts and requires all three devices to finish enumerating. It
only runs that check with `/dev/kvm`, and says so when it skips: the
race does not exist at TCG speed, so a TCG-only run would report a green
check that cannot fail.

Lines are SHARED (three virtio-input functions land on two IRQs on
QEMU's default topology), so `irq.c` runs every handler registered on a
line and each asks its own device whether it was the source. Registering
the same handler twice is a no-op rather than a double call.

Not MSI-X: MSI is a memory write to a Local APIC, and this kernel is
8259-only. See `docs/roadmap/roadmap.md`.

## ONE USB3 SOCKET IS TWO PORT NUMBERS, AND THE CONTROLLER DOES NOT SAY WHICH PAIR

A USB3 socket appears to an xHCI twice: once in its USB2 port range and
once in its USB3 range. Which number a device shows up on depends on
whether its SuperSpeed link trained -- so **the same adapter reports a
different port across reboots**, which read as the adapter having moved
(`netctl` printed one UE300 as `usb3` or `usb14`).

**The Supported Protocol capability gives two RANGES and no pairing.**
Compatible Port Offset and Count say "USB 2.0 is ports 1..11" and "USB
3.0 is 12..15"; nothing in xHCI says port 3 and port 14 are one socket.
The authority is ACPI `_PLD`, which is what Linux matches on
(`match_location()` in `usb/core/port.c`); this kernel's AML layer is a
declaration walk with no interpreter (uACPI, stage 4a, now loads
by default, but nothing asks it for `_PLD` yet), so `_PLD` is out of reach.

So the pairing is Linux's own fallback -- **the Nth port of one range is
the Nth of the other** -- and three things follow:

- **NEITHER RANGE COMES FIRST.** The ASUS declares USB2 at 1..11 and
  USB3 at 12..15; QEMU declares USB3 at 1..4 and USB2 at 5..8. Code that
  assumes an order is right on one machine and silently wrong on the
  other. `xhci_companion_in()` takes both ranges and is symmetric.
- **THE MAP IS LOGGED AT BOOT** (`usb: socket N = usbX + usbY`), because
  a guessed pairing that nobody can see is one nobody can falsify.
- **A device with no companion is the ordinary case**, not an error:
  eleven USB2 ports against four USB3 ones leaves seven USB2-only ports
  (webcams, Bluetooth, card readers).

**WHAT THE PAIRING IS FOR, beyond reporting: a warm reset on the
companion.** When a SuperSpeed device fails to train it falls back to
the USB2 number -- so the USB3 port is EMPTY and "look at the companion"
finds nothing. What the companion is good for is `PORTSC.WPR`, the only
lever that re-runs link training; a USB2 hot reset cannot. That runs
when a USB2 port gives up, and it is an EXPERIMENT rather than a fix:
one observation, no rate (`docs/roadmap/bugs.md`).

## AN INTEL xHCI'S USB2 PORTS MAY BE ROUTED TO AN EHCI, AND SWITCHING THEM IS A SECOND QUIRK

On an Intel PCH the USB2 ports are physically shared between the xHC
and an EHCI companion, and the firmware commonly leaves them on the
EHCI. The xHC then comes up perfectly -- handoff done, MSI taken, full
port count reported -- and sees NOTHING on any port, including the
machine's own internal devices. `lsusb` prints "No USB devices" and the
only clue is an EHCI function in `lspci`.

`intel_port_mux()` in `xhci.c` writes the four PCI config registers
Linux writes in `usb_enable_intel_xhci_ports()`: `USB3PRM` (0xDC) into
`USB3_PSSEN` (0xD8), then `XUSB2PRM` (0xD4) into `XUSB2PR` (0xD0).
Four things to know.

- **IT IS A SEPARATE QUIRK FROM THE HANDOFF, and a machine can need one,
  both or neither.** The handoff decides WHO owns the controller; this
  decides WHICH PORTS it can see. Linux keeps them as two functions in
  `pci-quirks.c` for the same reason.
- **IT GATES ITSELF ON THE MASK, so there is no device-id list.** Each
  routing register has a mask register beside it naming the switchable
  ports, and the write is that mask verbatim. A part without the mux
  reads a zero mask and the write is a no-op -- which also means a
  machine with no EHCI is a usable CONTROL for the change.
- **WRITING THE MASK CANNOT UN-ROUTE A WORKING PORT**, measured rather
  than assumed: on a machine already routed to the xHC, `XUSB2PR` read
  `0x7ff` against a mask of `0x4ff`, took the write, and read back
  `0x7ff`. The bits outside the mask are read-only.
- **SUPERSPEED FIRST, THEN USB2** -- Linux's order. A USB3 port whose SS
  half is not enabled falls back to its USB2 half, so the other order
  can route a port to the xHC at full speed and leave it there.

It runs AFTER the handoff and BEFORE the reset, and logs its
before/after values on every machine even when nothing moves: a no-op
and a controller that silently refused the write look identical
otherwise, and a laptop has no serial console to ask.

## THE BIOS OWNS THE xHCI UNTIL YOU ASK FOR IT, AND THE ASK COMES FIRST.

`legacy_handoff()` (`kernel/drivers/usb/xhci.c`) sets the OS Owned
semaphore in the USB Legacy Support capability, waits for the BIOS Owned
semaphore to clear, forces it clear on timeout rather than refusing to
continue, and then **disables every SMI source in USBLEGCTLSTS and
write-1-clears its status bits**. That last part is the half that
actually protects the driver, and it runs whether or not ownership was
granted. Linux's `quirk_usb_handoff_xhci`, in its shape.

**THE ORDERING IS THE RULE.** The capability walk runs BEFORE
`xhci_reset_controller()`, because the walk is where the capability is found
and the reset is a write to the operational registers. A handoff
performed after the first write is not a handoff — and that is exactly
how this was wrong: the walk used to run after the reset, so the driver
reset a controller whose owner it had not yet discovered.

**WHAT IT LOOKS LIKE WHEN IT IS MISSING is not a driver bug.** One Intel
laptop froze during bring-up mid-log-line, at a different point each
boot, and the point MOVED when unrelated trace logging was added.
Nothing in a driver's own control flow explains a hang that relocates
when you print more; a CPU that has entered SMM and not returned does.

**NONE OF THIS PATH RUNS UNDER QEMU**, which advertises no
legacy-support capability — so `legsup_off` stays 0, `legacy_handoff()`
returns immediately, and every test here exercises the no-BIOS case
only. `usbtrace` on the boot line prints a line per bring-up step, which
is how the machine that does have one was diagnosed.

## THERE IS A SOUND CLASS, ITS STREAM IS EXCLUSIVE, AND THE RING IS SHARED MEMORY.

`kernel/drivers/sound/` -- the registry shape `display_driver` and
`block_device` already have: `sound.c` is the core (the stream, its
policy, the syscalls), `ac97.c` the first `struct sound_device`, and a
later HDA or USB-audio card is a second implementer, not a second
mechanism. Five things to know:

- **One stream, exclusive, and the kernel NEVER mixes.** A second
  `SYS_SND_OPEN` is `-EBUSY`. Every modern OS keeps mixing in
  userspace (PulseAudio/PipeWire, Windows' audio engine); if SaunaOS
  ever wants two apps audible at once, that is a userspace sound
  daemon's job, not a kernel loop.
- **The data plane is a MAPPED RING, not a write() call** --
  `abi/sound_abi.h`: a control page plus 64 KiB of samples at
  `SND_MAP_VADDR`, ALSA's mmap mode in miniature. The kernel publishes
  `hw_pos` on every completion interrupt; the app writes ahead of it;
  steady-state playback costs ZERO syscalls.
- **A CONSUMED CHUNK IS ZEROED BY THE KERNEL before `hw_pos` moves
  past it** -- the one rule that makes the ring abandonable: the
  engine loops forever once started, so a stalled or dead app plays
  SILENCE (zero is silence in signed PCM), never its last second on
  repeat. The `sound` KTEST is the guard; disabling the memset was the
  positive control that proved the whole test stack could go red.
- **The stream follows its owner out** (`sound_process_gone()`, beside
  the fd/window releases) and the frames are the CORE's, mapped
  borrowed -- process teardown walks past them.
- **`volume` is a registered setting** (`kernel/lib/sound_config.c`),
  applied through the device's own attenuators -- a System Settings
  Sound row and `config set volume 40` with no UI code, the same move
  the scroll knobs made.
- **SEVERAL DEVICES MAY BE REGISTERED; exactly one is ACTIVE.** With no
  choice made the FIRST device discovered wins and a later plug does not
  disturb it; `audio_device` (the second registered setting) outranks
  discovery order and is STICKY -- it survives that card being
  unplugged and takes effect again when it returns. `lsdev` marks the
  active one, which is the only way to tell a machine with two working
  cards from one with two cards where the wrong one is selected.
- **A DEVICE CAN GO AWAY UNDER A RUNNING STREAM**, which an AC'97
  cannot: `sound_unregister()` stops the engine and publishes
  `device_gone` in the control page, so an app can tell "somebody
  stopped me" from "the hardware is gone" -- the difference between
  resuming and reopening. The stream then falls back to another
  registered device for the next open, rather than the machine going
  mute.

**Testing it is a HOST-side job**: QEMU's wav audiodev records what
the device played (`vm.py --audio-wav`), and `tools/tests/sweep/audio_test.py`
measures the frequency there. **With two cards, give each its own
recording** (`vm.py --audio both --audio-wav A --audio-wav2 B`): on one
audiodev the file holds their MIX, so "the tone is in the file" cannot
say which device played it, and device selection is untestable. That
pair is what `tools/tests/sweep/usb_audio_test.py` asserts on -- and its positive
control put 4 s in one file and 0 s in the other. **Under TCG the recording arrives as
correct-pitch BURSTS padded with host-side silence** -- the guest
falls behind wall clock, not behind its own sample clock -- so
measure within bursts and total the tone, never trust the file's
timeline. The ac97 KTESTs skip on every boot but audio_test's, which
is why its "0 skipped" assertion is load-bearing (the ahci lesson).

## AN INIT IS DECLARED, NOT CALLED: `INITCALL(fn, LEVEL)` BESIDE THE FUNCTION, AND `kernel_main()` WALKS THE LEVELS

`kernel/include/kernel/initcall.h`. A driver, a class core, a query
provider or an `/etc` reader runs at boot by dropping
`INITCALL(foo_init, INIT_DEVICE);` at file scope beside `foo_init()` --
the `.ktests`/`.drivers` mechanism, Linux's `module_init()` levels.
`kernel_main()` keeps the hand-ordered bring-up (serial, ACPI, PCI, pmm,
GDT/IDT, LAPIC, clocks, the heap, the console) and then calls
`initcalls_run()` once per level, in level order. Five things to know:

- **THE LEVELS ARE THE ORDER; WITHIN A LEVEL IT IS LINK ORDER, WHICH
  NOTHING MAY DEPEND ON.** `INIT_CORE` (a class core owning a table --
  `net_init`), `INIT_BUS` (`pci_bind()`: every PCI driver's probe --
  AHCI, xHCI, the virtio devices, NICs, sound cards), `INIT_SETTLE` (what
  a probe left for after it: USB's first port scans, before the root
  mounts), `INIT_FS`, `INIT_CONFIG` (readers of `/etc`), `INIT_QUERY`
  (providers, before `settings_init()`), `INIT_THREADS` (a driver's kernel
  threads, once init holds pid 1 -- the bind runs before the scheduler, so
  `probe()` cannot start one; virtio-balloon's `[vballoon]`). Link order is
  `find | sort` -- deterministic, and a rename reorders it -- so a real
  dependency gets a level, never a filename.
- **DO NOT ALSO CALL IT.** `tools/checks/check_initcalls.py` fails the build on
  an init that is declared and called by hand (it runs twice, and the
  second run re-zeroes what the first registered) and on one declared at
  a level `kernel_main()` never walks (it never runs). The `initcall`
  KTEST asserts every declared one ran.
- **`BOOT_REQUIRE()` IS STILL WHAT MAKES A WRONG ORDER LOUD.** A level
  says when something runs; the bitmask panics when something is used
  before its init. Both stay.
- **`settings_init()` IS STILL A HAND LIST**, deliberately: its order is
  the order settings appear in `config list` and the Settings sidebar,
  so it is a UI decision rather than a boot one. The roadmap has it.
- **THE GATE FOR A NEW LEVEL IS A DEPENDENCY, not a category.** Six
  levels cover fifty inits because most of them only need "after the
  heap"; add one when something must run between two existing ones,
  and say why on the enum.

## A PCI DRIVER DECLARES A MATCH TABLE AND A `probe()`, AND `pci_bind()` CALLS IT ONCE PER DEVICE

`kernel/include/kernel/pci_driver.h` -- Linux's `pci_driver` + id
table, NT's PnP. A driver no longer walks `pci_device_at()` looking for
itself: it declares what it drives (`PCI_MATCH_CLASS(0x04, 0x03,
PCI_ANY)`, `PCI_MATCH_ID(0x8086, 0x100e)`) and a `probe(dev)`, and
`pci_bind()` -- one initcall at `INIT_BUS` -- walks the devices in
enumeration order and hands each to the FIRST driver in link order
whose table matches. Six things to know:

- **`probe()` RETURNS 0, OR DECLINES WITH `pci_probe_decline(dev,
  "why")`, AND A DECLINED DEVICE IS UNBOUND.** The binding is recorded
  while the probe runs and dropped if it declines: no driver in `lspci`
  or the Device Manager, the reason kept beside the device
  (`QUERY_PCIDEV`'s `declined_by`/`why`) and in the event ring,
  claimable, and offered to a module loaded later -- though not to the
  driver that already said no, on a bulk re-bind. It used to stay
  "bound" to a driver that drove nothing (the Lenovo's EHCI read
  `xhci`). Undo what the probe built first; the bus clears bus
  mastering and nothing else.
- **A SECOND CONTROLLER IS A SECOND `probe()`**, not a silent skip.
  Every driver that keeps one device says so when it is offered
  another (`ahci`, `xhci`, `e1000`, `ac97`, `virtio-blk`, `virtio-net`);
  `hda` and `virtio-input` take several. The old loops took the first
  match and never mentioned the rest.
- **ORDER IS SLOT ORDER NOW, WHERE IT USED TO BE INIT ORDER.** Two NICs
  are enumerated by bus address (their NAMES come from their MACs and
  do not depend on order at all); two sound cards are "first
  discovered" by bus address; `audio_device` and `mount.c`'s explicit
  disk precedence outrank both, which is why neither policy moved.
- **TWO TABLES MATCHING ONE DEVICE IS A FILENAME CHOOSING A DRIVER.**
  The `pci_bind` KTEST fails on any present device two drivers claim;
  a class match that also needs a prog-if check (xHCI is 0x0C/0x03 with
  prog-if 0x30; UHCI/OHCI/EHCI share the class) does the check in
  `probe()` and DECLINES, so a machine with only EHCI still says why
  USB is missing -- in the log and on the device.
- **VIRTIO DRIVERS MATCH THE MODERN ID AND THE TRANSITIONAL ONE**
  (`VIRTIO_PCI_MATCH_MODERN(type)` plus `PCI_MATCH_ID(0x1af4, 0x100x)`),
  and `virtio_pci_attach()` re-checks the type from the subsystem id.
  `virtio_pci_find()` stays for `virtio_test.c`, which wants "the
  spare rng by index" and is not a driver.
- **WHAT IS NOT BOUND HERE, AND WHY.** `ata` is brought up from
  `vfs.c` before any backend is probed; the display drivers are chosen
  by the display registry at `vga_init()`, before the walk; USB class
  drivers bind at enumeration inside the xHCI's probe. Each has its own
  registry, which is the right place for its order.

## A PROCESS CAN TAKE A PCI DEVICE OFF THE KERNEL, THE GATE IS THE DRIVER'S `remove()`, AND A DRIVER CALLBACK RUNS WITH INTERRUPTS ON

`SYS_DEV_CLAIM` / `SYS_DEV_RELEASE` (`kernel/drivers/dev_claim.c`) --
stage 2 of `docs/design/umdf-design.md`. A process claims a PCI device by its
enumeration index; the kernel unbinds the ring-0 driver, records the
holder, and `SYS_DEV_MAP_BAR` then REQUIRES that claim, so an unbound
device is not a free-for-all either. `lspci -k` prints who has what.
**It is crash isolation, not containment** -- there is no IOMMU, and
`paging_map_device()` hands back the identity map for a BAR below 4
GiB, so ring 0 never loses its view. What a claim removes is the
DRIVER, not the access.

**A DRIVER WITH NO `remove()` CAN NEVER BE CLAIMED, and that is the
only gate.** There is no uid here, so a driver CAPABILITY stands in for
a privilege check. What it admits today is `hda` and the two NIC
drivers -- a MODULE needs a `remove()` to be unloadable, so `e1000` and
`r8169` were `PCI_DRIVER_REMOVABLE` already. **NO STORAGE CONTROLLER
HAS ONE**, so the root filesystem cannot be taken, and a KTEST asserts
that directly rather than trusting the list. Ask
`pci_device_removable()`; a caller that probes by releasing unbinds a
live device to find out. Among releasable devices it is first come,
first served, and that is NOT a permission model.

**A DROPPED CLAIM DOES NOT REBIND.** A process that dies holding a
device leaves it unbound, because a supervised driver is restarted and
must find it free. `DEV_RELEASE_REBIND` is the deliberate way back.

**AND A DRIVER CALLBACK RUNS WITH INTERRUPTS ON AND PREEMPTION OFF --
`driver_ctx_enter()` in `pci_bind.c` is what guarantees it.** Every probe was written for
INITCALL context, where IF is set and a driver may sleep, and two
routes now reach one from a SYSCALL, where IF is clear: `sys_modload`
through `pci_rebind()`, and `SYS_DEV_RELEASE` through
`pci_device_rebind()`. `hda_probe()` waits 30 ms for the link; on a
machine whose clocksource is the PIT that is a `coarse_ticks()` loop, and
the machine stops dead at one instruction with no panic and no log.
Preemption stays OFF across the callback, so only the timer is let in.
**A released controller is handed over IN RESET**, so a ring-3 driver's
first job is to bring it up -- and CRST reading back high is the write
being accepted, not the link being ready.

## A CLAIMED DEVICE CANNOT REACH MEMORY UNTIL `SYS_DEV_DMA_ALLOC`, AND THE TEARDOWN CLEARS BUS MASTERING BEFORE IT FREES ANYTHING

Stage 3 of `docs/design/umdf-design.md`. A BAR grant hands over a register
file, and a register file moves no data: a ring-3 driver needs a buffer
whose PHYSICAL address it can give the card. `SYS_DEV_DMA_ALLOC`
(`sys_dev_dma_alloc()` in `kernel/mm/mmap.c`, frames in
`dev_claim.c`) is that buffer -- pinned, contiguous, DMA32,
uncacheable, borrowed, one per device, capped at `DEV_DMA_MAX_BYTES`.

**IT IS ALSO THE CALL THAT RAISES `PCI_COMMAND.BUS_MASTER`**, which is
why it is separate from the BAR grant: a claimed device with only its
registers mapped cannot master the bus at all. Linux spells the pair
`pci_set_master()`/`pci_clear_master()`, and VFIO's close does the
second one.

**THE ORDER IN THE TEARDOWN IS LOAD-BEARING, AND THERE ARE TWO THINGS
TO TAKE DOWN.** Bus mastering comes down first, because a process that
dies holding a claim does not stop its device and a card still writing
into freed frames corrupts whatever is handed out next. **Then the
MAPPING, and only then the frames** -- the frames are borrowed, so no
mapping teardown disposes of them, which means an explicit
`SYS_DEV_RELEASE` would otherwise hand them to the allocator while the
caller still holds a live writable PTE for every one. `meminfo audit`
calls that a DANGLING mapping and it is the one thing that audit treats
as a bug. Both exits go through `dma_release()`, which skips the unmap
only for `dev_claim_space_gone()`, where the address space is already
going.

**THE FRAMES BELONG TO THE CLAIM, NOT TO THE ADDRESS SPACE**, so
`munmap` and process teardown never free them and a grant that fails
after taking them must call `dev_claim_dma_drop()` itself -- otherwise
the caller holds a device with bus mastering on, a buffer it cannot
see, and `-EBUSY` on every retry.

**AND THE KERNEL ZEROES THE BUFFER THROUGH A WB ALIAS OF A UC PAGE, SO
IT `wbinvd`s.** The identity map below 4 GiB is write-back and the
holder maps the same frames uncacheable; a WB line evicted after ring 3
has written a descriptor through the UC alias silently reverts it in
RAM, and the device fetches what the CPU wrote earlier. **TCG IGNORES
PAT, so no test here can see it** -- `paging.c` does the same on every
framebuffer retype, and that is the precedent, not a measurement.

**AND `pci_device_removable()` DOES NOT MEAN "CLAIMABLE".** It is
"a driver is bound AND it can let go", so it answers 0 for an UNBOUND
device, which `dev_claim_take()` accepts happily. Ask
`query_pcidev.claimable` from ring 3 (`lspci -k` prints it), which is
the composed fact; the first caller to reach for the bus predicate
refused a device it could have had.

## THE PCM STREAM IS EXCLUSIVE, SO `soundd` GIVES IT BACK WHEN NOTHING PLAYS

`SUSPEND_IDLE_MS` in `userland/services/soundd/soundd.c` -- PipeWire's
module-suspend-on-idle. The daemon used to hold the machine's one
stream for its whole life, so nothing else could ever open it:
`/tests/tone` and the `sound` KTESTs both wanted `service stop soundd`
first, and that was written into `tools/tests/sweep/audio_test.py`'s setup.

**IT IS `SND_CTL_CLOSE`, NOT `SND_CTL_STOP`.** Stopping halts the
engine and KEEPS the stream, and keeping it is the entire problem.
After a close the control page is UNMAPPED, so nothing may touch it
until the reopen -- which is why the daemon's loop checks that it holds
the stream before reading `hw_pos`.

**THE BEACON STAYS UP THROUGHOUT**, and that is what makes this safe: a
client finds the daemon and writes into its own ring whether or not the
card is held, so the daemon takes it back when it next looks (measured
at ~40 ms). A client arriving while somebody ELSE holds the stream is
not an error -- it is the sharing this exists to allow -- so the daemon
waits rather than failing.

**AND NOT STOPPING THE DAEMON IS NOW THE TEST.** `audio_test.py` waits
for `released the card` instead of stopping soundd, so if this breaks,
its two `0 skipped` assertions go back to skipping and say so.

## A CLAIMED DEVICE'S INTERRUPT BECOMES A WAKEWORD BUMP, AND THE LINE STAYS MASKED UNTIL THE HOLDER ACKS

`SYS_DEV_IRQ_ENABLE` / `SYS_DEV_IRQ_ACK` (`kernel/drivers/dev_claim.c`)
-- stage 4 of `docs/design/umdf-design.md`. The handler stays in ring 0
because it must: it runs in interrupt context. It does two things --
mask the line and bump the holder's WAKEWORD -- and the driver services
the device and asks for the unmask.

**THE WAKE HALF WAS ALREADY BUILT.** `SYS_WAKEWORD` is this kernel's
eventfd and `futex_note_ready()` is already called from the input IRQ
(`kernel/proc/win_input.c`), so waking a process from interrupt context
is a solved problem here -- reach for it rather than inventing a second
wait primitive.

**MASK UNTIL ACKED IS NOT A NICETY.** An INTx line is LEVEL triggered:
unmask it before the device has been quiesced and it re-asserts the
instant the handler returns, and the machine livelocks with no process
ever running to fix it. MSI is edge and needs no mask; the ack counts
either way, so a driver's loop is the same shape.

**THE ACK RETURNS HOW MANY FIRED**, because one wakeword serves every
source a process has and a woken driver cannot otherwise tell its
device from anything else. `0` is a legitimate answer.

**AN `irq_handler_fn` IS HANDED ONLY THE REGISTER FRAME**, never the
line, so one shared stub cannot tell which claimed device fired -- four
slots with a trampoline each, the shape `hda.c` already uses for its
two controllers.

**AND THE INTERRUPT COUNT DOES NOT PROVE THE WAKEUP.** The stub bumps
it whether or not the wake reaches anybody, and a driver with a
deadline finishes either way with the same result. Count WAKEUPS
AGAINST TIMEOUTS to tell them apart -- and note QEMU may never park at
all, so this is a hardware measurement: `lscodec` reads 34/34/0 on the
ASUS and 0/0 in QEMU, both correct.

## A TIMED-OUT DMA COMMAND IS TAKEN BACK BEFORE ITS BUFFER IS REUSED, OR THE DEVICE IS DEAD

A command that did not complete in time is still the DEVICE's: it may yet
read or write the buffers it was given, and the next caller fills the same
bounce buffer, table or status byte. So a timeout is never "log and return
0". The driver takes the command back first -- AHCI stops the port
(COMRESET if the engine will not stop), virtio resets the device
(`virtio_reset()`; there is no per-request abort), xHCI cancels the
endpoint -- and only a command confirmed gone frees its buffers; one that
cannot be taken back marks the device dead (`drive_dead()`, virtio-blk's
`g_dead`, usb-storage's `dma_pinned`). NVMe's `nvme_fail()` was the first.
From audit area 6 (`docs/roadmap/roadmap-details.md`).

## INTEL HDA IS THE THIRD SOUND DEVICE, ITS CODEC IS ROUTED BY A GENERIC WALK, AND THE VOLUME TAPER IS THE USB DRIVER'S

`kernel/drivers/sound/hda.c` -- the laptop's own sound card. Matched by
PCI class, so QEMU's `ich9-intel-hda` (`vm.py --audio hda`, `make run
AUDIO=hda`) and a PCH's controller claim alike. Six things to know:

- **TWO HALVES, AS IN LINUX.** The CONTROLLER (CORB/RIRB command rings,
  a stream descriptor playing a BDL over the core's ring, MSI first) is
  the AC'97 driver's shape with a codec bus in front of it. The CODEC is
  a graph of widgets the driver ROUTES: the output pin is chosen by its
  default configuration (speaker beats line-out beats headphone), walked
  back to a DAC through connection lists, and every amplifier on the way
  is unmuted at its 0 dB step. **There is no vendor quirk table** --
  Linux's Realtek file is 12k lines of them; this is the generic walk
  alone, and EAPD is set on every pin that reports it. When a codec
  needs more, `hdadump` on the GRUB line is the evidence to add one from.
- **EVERY HDA CONTROLLER IS CLAIMED; ONLY A CODEC WITH AN ANALOG OUTPUT
  IS REGISTERED.** A laptop has two -- the PCH's and the GPU's
  display-audio one, whose codec has only digital pins (it needs the
  GPU's power well, which the firmware and now `intel_display.c` hold). The second
  is brought up, found wanting, logged, and put back into reset, so
  `lsdev` never lists a device that plays nothing.
- **ACKNOWLEDGE RIRBSTS IN THE DRAIN, NOT ONLY IN THE HANDLER.** QEMU's
  controller stops fetching from the CORB once RINTCNT responses are
  pending until RINTFL is cleared (real hardware only gates the
  interrupt on it), so a polled command path that never wrote it got
  exactly one answer and then silence -- which read as "no codec".
- **THE COMMAND PATH RUNS WITH INTERRUPTS OFF.** One RIRB, one mailbox,
  two consumers: a thread (init, a volume change, a KTEST) and the
  interrupt handler (a jack event, which itself sends verbs). `hda_cmd()`
  saves flags, sends, drains until its answer, restores -- a codec
  answers within a frame, so the window is short; and a jack event
  drained inside somebody else's window is flagged and handled after.
- **AMPLIFIER CAPABILITIES ARE 6:0 OFFSET, 14:8 STEPS, 22:16 STEP SIZE,
  31 MUTE.** Reading offset and steps the other way round set "0 dB" to
  step 3 of 74, and the tone reached the recording at 4% amplitude --
  found by the host-side oracle, not by any KTEST, since the KTEST
  compared the amplifier against the driver's own arithmetic.
- **THE VOLUME TAPER IS `sound_usb.c`'s: 0..100 LINEAR IN dB ACROSS
  40 dB, 0 IS MUTE.** Linear in amplifier STEPS was the first version,
  and on the laptop's 74-step, 1 dB amplifier that put 40% at -44 dB --
  "nothing at all" from the speakers. The setting has to mean the same
  thing on every card; `ac97.c` still does not follow, and the roadmap
  says so. On a laptop's speakers the audible range starts around 40%.
- **CLEAR NOSNOOP ON AN INTEL CONTROLLER, OR THE DMA PLAYS STALE RAM.**
  A PCH's HDA has a NOSNOOP bit in its DEVC config register (0x78, bit
  11) and firmware leaves it SET: the engine then reads memory without
  snooping the CPU caches and plays whatever has been evicted so far --
  a kernel-written sine came out of the test laptop as "continuous
  clapping", an app's refills as crackle, and QEMU (no cache to be
  stale) showed nothing. `hda.c` clears it, as Linux's `azx_init_pci()`
  does; the alternative, mapping the ring uncached, would have to reach
  the ring's ring-3 mapping too. **`config set kernel.hda_tone on`** is
  the diagnostic that found it: three seconds of a kernel-written tone
  with no app, no zeroing and no interrupts in the loop, so what is
  wrong with it is wrong in DMA, stream or codec alone.
- **HEADPHONES SWITCH THE PINS, NOT THE STREAM.** Plugging in enables
  the jack's pin and disables the speaker's; both routes share the DAC
  and the volume, so nothing else moves. The jack reports through an
  unsolicited response (`GCTL.UNSOL`, `SET_UNSOL_ENABLE` on the pin) and
  the handler re-reads `GET_PIN_SENSE` rather than trusting the event's
  payload, which the spec leaves to the vendor. Confirmed both ways on
  the laptop; QEMU has no jack to test it with.

## THE MACHINE STOPS THROUGH ITS OWN ACPI TABLES, AND EVERY FALLBACK BELOW THAT LOGS A LINE

`kernel/acpi/` finds the RSDP (multiboot2 tag 15, then 14, then a scan
of the EBDA and the BIOS ROM area), walks the RSDT or XSDT, checksums
every table and drops the ones that fail, and decodes the FADT, the
DSDT's `_S5_` object and the MADT. `/bin/acpi` prints all of it;
`QUERY_ACPI`, `QUERY_ACPI_TABLE` and `QUERY_CPUS` are how it reads it.

**`system_poweroff()` and `system_reboot()` are LADDERS, and the rung
that ran is only visible in the log.** Poweroff: the parsed S5 write,
then -- ONLY when the tables named no poweroff path at all --
QEMU/Bochs's fixed `outw(0x604, 0x2000)`, then a halt with a message.
Reboot: the FADT's reset register, then the 8042 pulse, then a halt.
Every rung ends with the machine stopped, so **the observable outcome
cannot tell you which one did it** -- which is why each prints its own
klog line and why `tools/tests/sweep/poweroff_test.py` asserts on `acpi: S5 via`
being present *and* the fallback line being absent. A test that asserts
"the machine stopped" passes with the whole ACPI path deleted.

**THE PORT FALLBACK IS FOR A MACHINE THAT NAMED NOTHING, NOT FOR A
WRITE THAT DID NOT TAKE.** It used to run whenever `acpi_poweroff()`
declined for any reason, including after a real `PM1a_CNT` write. On
QEMU that is harmless because 0x604 IS its FADT's `PM1a_CNT`; on real
hardware it is a live chipset port being written a sleep type the
firmware never named -- guessing at hardware, which nothing else here
is allowed to do. A machine whose own tables named a path and did not
stop is HALTED now.

**TURN THE WAKE SOURCES OFF BEFORE THE SLEEP WRITE -- BOTH KINDS.**
Measured on hardware: a notebook rebooted instead of powering off, and
what fixed it was clearing the **GPE blocks** (`gpe_block_off()`). That
machine's `GPE0_BLK` is 32 bytes -- 128 events, among them its lid, its
embedded controller and USB. The `nogpe` boot flag is the one-boot A/B
that established it; `docs/decisions.md` has the measurement.

**AND THEY STAY MASKED, WHICH COSTS THE POWER BUTTON.** Three versions
were measured on the machine that needed this: disabling everything
powers it off (and it then takes TWO presses to start, because one of
those events IS the power button); restoring every enable makes it
REBOOT; rearming only the bits whose status stays clear ALSO makes it
reboot, with nothing having re-latched. That third result is the
informative one -- **the source that wakes it is not asserting when the
sleep is prepared**, so no single-instant measurement can find it, and
only `_PRW` separates a real wake source from one that will bounce the
machine. `docs/design/aml-design.md` stages that; `docs/roadmap/bugs.md` carries the
two-press cost until it lands.

**The sleep write is TWO writes**, the type first and the enable second,
as `acpi_hw_legacy_sleep()` does -- some chipsets are documented not to
accept one write carrying both.

**AND CLEAR THE WAKE-STATUS BITS TOO.** `PM1_STS` is the
FIRST HALF of the PM1 EVENT block (`PM1a_EVT_BLK`, a different FADT
field from `PM1a_CNT_BLK`) and its bits are write-1-to-clear.
`pm1_clear_status()` writes 0xFFFF to it, and the hardware-reduced path
clears `WAK_STS` in `SLEEP_STATUS_REG` the same way. Skipping it does
not fail visibly: the machine enters S5 with a wake already pending --
the power-button press that asked for the shutdown, among others -- and
comes straight back up, which reads as **"it restarts instead of
shutting down, forever"**. Linux clears it in `acpi_hw_legacy_sleep()`. On the machine above
this alone was NOT sufficient, and it is kept anyway: the spec requires
it and it costs two `outw`s.
**No test here can catch either of these**: a guest has no pending wake event, so
the clear changes nothing in QEMU. What `poweroff_test.py` can assert,
and does, is that the EVENT block was parsed and written.

**AML IS EVALUATED BY uACPI, AND BY NOTHING ELSE.** The `_S5_` byte
scan and the EC `_HID` scan beside it (`acpi_power.c`) read
DECLARATIONS -- a `Name` holding constants is data with a fixed grammar
-- execute nothing, and serve only a boot with no namespace
(`acpi=noaml`); once the namespace is up the sleep types are `\_S5` as
uACPI evaluates it. Anything needing AML *evaluated* -- `_PRT`,
battery, thermal zones, S3, GPE dispatch, the embedded controller --
goes through the vendored uACPI (`kernel/acpi/uacpi_*.c`), never a new
hand-rolled reader: `docs/design/aml-design.md`, stage 4 (`aml.c`'s walk went
in 4d).

**The scan REFUSES rather than guesses**, and a refusal is a supported
outcome: `ACPI_F_S5` stays clear, `/bin/acpi` says `poweroff: no`, and
the ladder falls through. Accepting a shape it does not understand would
mean writing a real sleep request built from whatever bytes followed.

**Three traps if you edit this.** Every FADT field is read at a FIXED
OFFSET into a table whose length varies by revision (116 bytes on
i440fx, 244 on q35), so reads go through `fadt_u32()`/`fadt_gas()`,
which check the length -- a direct struct dereference walks into the
next table and finds plausible numbers. Tables are read through
boot.asm's identity map of the low 4 GiB and an address above that is
REFUSED rather than mapped, because `acpi_init()` runs before there is
anything to map with. And `acpi_find_table()` before `acpi_init()` is a
PANIC (`BOOT_SUB_ACPI`), not a NULL, because "no such table" and "the
walk has not run" are otherwise the same answer and want opposite
responses.

**The MADT is `docs/design/smp-design.md`'s Stage 1** -- the processor list,
which `lscpu` counts (CPUID cannot: it describes the core executing the
instruction); whether each entry is online and scheduling comes from
the later stages. **Testing the
table walk needs two chipsets**: `vm.py --machine q35` is the only way
here to reach an XSDT-capable machine with a real reset register, and
q35 has no legacy IDE, so it implies `--disk-kind ahci`.

## A DRIVER DECLARES ITSELF AS DATA, AND THE CLASS REGISTRY NAMES EACH DEVICE IT BINDS

`api/driver.h`. Two halves, recorded differently, and that split is the
design.

**PRESENCE IS A FILE-SCOPE DECLARATION.**

    DRIVER_DECLARE("ahci", "block", "SATA AHCI host controller");

It emits a `struct driver_decl` into the `.drivers` linker section --
the same mechanism `KTEST()` uses, and Linux's initcalls before it -- so
a driver is in `lsdrv -a` because it is in the IMAGE, not because a call
was reached (a bare `lsdrv` lists only what BOUND something, which is a
different question and the everyday one). It was a call inside `init()` until 2026-09-01, and where
in the probe somebody put that call decided whether the driver appeared:
`e1000_init()` returns at its "no card on this bus" check, so a build
containing the driver listed no driver -- the exact question `lsdrv`
exists to answer. Nothing static could have caught that; making it data
removes the question.

**BINDING IS THE CLASS REGISTRY'S.** A device struct carries a `driver`
field (`block_device`, `net_device`, `input_source`, `sound_device`),
and `blk_register_over()` / `net_register()` / `input_register_source()`
/ `sound_register()` call `driver_bound()` themselves. A driver that
fills the field in cannot then forget to say so -- which four net
drivers were doing TWICE (`dev->driver` plus a `driver_bound()` with the
same literal, two sources of truth for one fact) and eight others once,
unevenly.

Three consequences worth knowing:

- **Record the bind where every device passes.** `blk` does it in
  `table_add()`, not `blk_register_over()`, because a partition arrives
  through `blk_track()` and never registers. A partition leaves `driver`
  NULL and records nothing: its driver is its disk's.
- **Registering is not driving.** Every display driver registers and one
  drives the screen, so display and clocksource bind where the winner is
  chosen, not on the way in. A clocksource that is refused or out-rated
  drives nothing and now says so.
- **Use the name the driver's own struct already has.** Inventing a
  second one puts two rows in `lsdrv` for one driver: `vesa` and
  `vesafb` both appeared before `drv->name` became the single source.

**`tools/checks/check_drivers.py` FAILS THE BUILD** on a `.c` under
`kernel/drivers/` -- or anywhere that calls a class registry -- carrying
neither a `DRIVER_DECLARE` nor a `driver-none: <reason>` comment. It
exists because three drivers were invisible when it was written, one of
them `i8042`: the PS/2 keyboard and mouse, the input path every default
boot uses. `*_test.c` is exempt. Waive with `driver-none:`, the same
shape as `dispatch-ok:` and `widget-ops-ok:`, and the reason is the
mechanism -- "the block class registry, not a driver", not "not a
driver".

**A CLASS REGISTRY REFUSES A DEVICE WHOSE CLAIMS AND OPS DISAGREE.**
`blk_register()` has always refused a `BLK_CAP_FLUSH` with no `flush()`,
and `display_register()` the same; `input_register_source()` and
`sound_register()` now do too -- a source that is neither polled nor on
an interrupt, or a sound device the core cannot start. Each was
previously accepted and then silently did nothing, which reads as dead
hardware.

**BUT A CAPABILITY SET IS A CLAIM ABOUT WHAT A SOURCE REPORTS, NOT ABOUT
WHETHER IT IS WORTH SERVICING, and refusing `caps == 0` broke all USB
input on real hardware.** `xhci.c` registers `usb-xhci` with `caps = 0`
deliberately -- the controller reports no events itself, it exists to be
POLLED, and every HID device's decode rides that one poll. The refusal
shipped because it was verified only on a default QEMU boot, which has
NO xHCI controller, so the path never ran: `vm.py --usb xhci+mouse` is
what exercises it and nothing in the gate does. Two KTESTs in
`input_test.c` hold the line now, in ring 0 on every `make test`.

**The general rule: before adding a refusal, grep for what already
relies on being accepted.** A rule that looks obviously right is exactly
the kind that contradicts a deliberate, documented use somewhere else --
and this one had a comment at the assignment saying why.

## A DRIVER CAN BE A MODULE, `build.conf` SAYS WHICH, AND A MODULE MAY LINK ONLY AGAINST `kernel/core/kexports.c`

`kernel/include/kernel/module.h`, `kernel/core/module.c`,
`docs/design/modules-design.md`. A module is the driver's own `.c` compiled to
a relocatable `.ko` (`-mcmodel=large -fno-pic`, otherwise the kernel's
flags) and linked into the running kernel by the loader: sections laid
out in fresh frames, relocations applied against its own sections and
the export table, text flipped executable, and then the SAME three
tables a built-in driver carries -- `.initcalls`, `.drivers`,
`.pci_drivers` -- run and registered. `PCI_DRIVER`, `DRIVER_DECLARE`
and `INITCALL` are unchanged; a driver does not know which way it was
built. Six things to know.

**`build.conf` at the repo root decides**, `<name> = builtin |
module`, where the name is the source file's basename under
`kernel/drivers/`; unlisted is builtin, an unknown name fails the build
(`tools/build/build_conf.py`). `modules/*.c` are always modules and live
OUTSIDE `kernel/` because every `.c` under it is in the image.

**THE EXPORT TABLE IS THE MODULE ABI, AND IT IS ONE FILE.**
`EXPORT_SYMBOL(fn)` in `kernel/core/kexports.c` drops a name and an
address into `.kexports`; a `.ko`'s undefined symbols resolve there and
nowhere else. An unexported import is refused at LOAD with the symbol
named in the log (`-EINVAL`), and refused at BUILD by
`tools/gen/gen_modalias.py`, which also writes `modules.alias`. Add an
export to its header's group -- not a whole header at once.

**THE IDENTITY MAP'S RAM IS NX, SO MODULE TEXT IS NOT `kmalloc`
MEMORY.** `paging_enforce_wx()` leaves every RAM page writable and NX;
a module's frames come from `pmm_alloc_contiguous(PMM_ZONE_ANY)`, text
first, and `paging_set_kernel_exec()` flips the text pages to RX (its
own split pool, like the guard pages'). Anywhere is fine because of the
large code model: every external reference is an `R_X86_64_64` through
a `movabs`, so the loader handles exactly that and `PC32`/`PLT32` for a
module's own jumps, and refuses anything else BY NAME. Measured on the
Lenovo (8 GiB): `r8169.ko` loads at `0x100eb1000` and drives the card
from there.

**BOOT LOADING IS AT `INIT_CONFIG`, NOT `INIT_BUS`**, because the files
are on the root filesystem and `INIT_FS` runs after the bus. So a
module's driver arrives after `pci_bind()`: the loader calls
`pci_rebind()`, which probes only devices no driver has claimed. The
order is `/etc/modules` (names, one per line), then `modules.alias`
against every unclaimed device. A diskless boot loads nothing and logs
one line.

**A DRIVER WITHOUT `remove()` PINS ITS MODULE, AND SO DOES
`module_get()`.** `pci_driver` gained an optional `remove`
(`PCI_DRIVER_REMOVABLE`); `modunload` calls it for every device the
module's drivers hold, and refuses `-EBUSY` -- before releasing any --
if one driver has none. `e1000` and `r8169` have one, which is what
makes "reload the driver without a reboot" true; `net_unregister()`,
`irq_unregister_handler()` and `pci_msi_release()` are the three
inverses they needed, and `/bin/netd` re-leases a card whose
kernel-side address vanished. Anything ELSE a module registers with no
inverse the loader can see pins the module itself:
`module_get(&any_static_in_this_file)` is `THIS_MODULE` without a
handle, `module_put()` the inverse, and `lsmod` shows the count.

**THE REGISTRIES WALK THE IMAGE'S SECTION AND THEN A LIST OF TABLES**
(`driver_add_table()`, `pci_driver_add_table()`), image first, so a
module never outranks a built-in driver for a device both match. A
panic in module code symbolizes as `<module>+off` (`module_symbolize()`
behind `ksyms_lookup()`); `tools/lib/panic_resolve.py` finishes it with the
`.ko`.

## THE INTEL DISPLAY DRIVER INHERITS THE FIRMWARE'S MODE AT BOOT AND CAN RE-PROGRAM THE NATIVE ONE, AND A BACKLIGHT IS A DISPLAY CAPABILITY

`kernel/drivers/display/intel_display.c` -- the bare-metal laptop's own
GPU (a Broadwell GT1, `8086:161e`), as a `display_driver` registered
between vmsvga and bochs. What Linux's i915 calls fastboot, without the
fallback: the GOP has already lit the panel and pointed a plane at the
framebuffer GRUB reports, and the probe READS that back -- which pipe,
its stride, its surface offset, the GGTT entry behind it -- and claims
only when every fact agrees with `vesafb_get_probe_surface()`. On top
of the inherited scanout it adds what a VESA framebuffer cannot: the
cursor plane, the backlight PWM and the display power well. Seven
things to know.

- **NOTHING THE PROBE WRITES CAN BLACK THE SCREEN.** At boot the plane,
  the pipe, the PLL, the transcoder and the panel power sequencer are
  never touched; a wrong cursor register costs a cursor, a wrong duty a
  dim screen, and a reboot puts the firmware's state back either way.
  A modeset runs only on request -- `set_mode`, or the
  `kernel.intel_cycle` tunable -- and is `intel_modeset.c`'s (see the
  EDID entry below). `DISPLAY_CAP_MODESET` lists the native mode and the
  ladder below it, the smaller ones through the panel fitter under a
  pipe cycle (`docs/conventions/gui-compositor.md`'s scaling entry has the setting
  and the fitter's arming order). **The native mode is the TRANSCODER's
  active size, not the inherited buffer's**: a GOP that scans an 800x600
  buffer through the fitter onto 1920x1080 timing (the ASUS under UEFI)
  still lists 1920x1080, and picking it replaces the scanouts with larger
  RAM ones (gen8, `grows`); the probe itself only reads.
- **ONE `struct intel_gen_ops` PER GENERATION, CHOSEN BY DEVICE ID;
  NO `if (gen == ...)` IN THE DRIVER.** Gen8 (`BDW_IDS`) is the eDP
  panel's: AUX EDID, the panel fitter, the backlight. Gen9 (`KBL_IDS`,
  `intel_gen9.c` + `intel_gen9_modeset.c`) is an HDMI/DVI monitor's:
  GMBUS EDID, scaler modes, real modes through `set_timing`. A slot a
  generation lacks is NULL and its caller refuses. Gen9
  keeps gen8's plane OFFSETS with different FIELDS (format 27:24,
  stride in 64-byte units, tiling 12:10 --
  `intel_display_plane_matches()`), needs a DDB slice before a plane
  can fetch (`intel_gen9_cursor_ddb()`), and scans a linear surface
  only from a 256 KiB-aligned GGTT offset. Widening the table means
  checking every offset AND field against that generation, not adding
  an id.
- **THE PROBE RUNS BEFORE THE TIMER**, like every display probe, so its
  waits are iteration-bounded spins. Nothing in this driver may wait on
  `coarse_ticks()` -- on this laptop that hangs the machine solid.
- **THE CURSOR IMAGE LIVES IN SYSTEM MEMORY BEHIND A GGTT ENTRY THE
  FIRMWARE NEVER MAPPED** (the first slot past the stolen region), with
  the framebuffer PTE's own low bits copied for cache attributes, the
  GTT TLB poked after the write, and every line CLFLUSHed after an
  upload -- the display engine reads memory around the CPU cache, the
  same failure `hda.c`'s NOSNOOP clear exists for. The plane blends
  PREMULTIPLIED alpha, so the compositor's straight sprite is
  premultiplied on upload. `WIN_REQ_FB_CURSOR`'s 64x64 ceiling is
  exactly this plane's mode.
- **`DISPLAY_CAP_BACKLIGHT` IS THE SIXTH CAPABILITY**, with
  `backlight_get`/`backlight_set` in percent and the honesty check
  extended to them. The firmware decides which PWM drives the pin --
  PCH override or the CPU's -- and the driver reads that back and
  writes the duty into whichever it is, never switching modes (Linux
  switches to PCH override; here the reversible choice wins). The
  setting is `system.brightness` (`kernel/lib/display_config.c`), 5..100
  in steps of 5, registered on EVERY machine with an `unavailable()`
  sentence where the capability is absent; its FLOOR IS 5, because a
  persisted 0 comes back as a black screen the user cannot see to fix.
  `get` reads the hardware, so a level set by anything else reports
  truthfully.
- **THE POWER WELL IS REQUESTED BY THE DRIVER**, not merely found on:
  the firmware holds it through `HSW_PWR_WELL_CTL_BIOS`, and the
  display-audio codec behind `8086:160c` enumerates because of it (it
  answers as `8086:2808`, digital pins only).
- **IT IS TESTABLE ONLY ON THE LAPTOP.** No emulator models this GPU and
  the dev machine's card is not Intel. The KTESTs cover the two
  encodings as pure functions and assert the driver DECLINES under
  QEMU; `config set brightness N` followed by `config get` reads the
  PWM back through the hardware and is the check that ran there. A
  blank screen is answered with `reboot` over `tools/dev/remote.py`.

## THE MONITOR'S EDID IS A DISPLAY-LAYER FACT READ ONCE AT PROBE, AND THE INTEL DRIVER READS ITS FIRMWARE TIMINGS BACK BEFORE IT MAY WRITE ANY

`kernel/drivers/display/edid.c` parses the 128-byte base block into a
`struct display_edid` (vendor letters, product, name, size, up to four
detailed timings, the preferred one first); `display_probe()` asks the
claiming driver's optional `read_edid` op for the raw bytes once, parses
them, logs `display: EDID ...` and every timing, and keeps the result
behind `display_edid()`. `QUERY_DISPLAY` carries it to ring 3 with the
mode on screen; `lsdisplay` prints it and About shows the panel's name.
Five things to know.

- **A DRIVER FETCHES BYTES AND NEVER PARSES.** Three sources feed the one
  parser -- the Intel driver's eDP AUX channel, virtio-gpu's `GET_EDID`
  (feature bit 1, negotiated now) and the `-vga std` adapter's EDID at
  offset 0 of its MMIO BAR -- so the QEMU suite exercises the parser and
  the log line on every default boot, and `edid_test.c` pins every
  nibble of the descriptor against a canned panel. A second display
  layer parsing EDID would be the drift this shape exists to prevent.
- **THE PARSER REJECTS RATHER THAN GUESSES.** A wrong header, a bad
  checksum or a short block returns 0 with the output untouched, and
  `display.c` logs the rejection with the header bytes. A guessed native
  timing is what a modeset would program.
- **`read_edid` IS NOT A CAPABILITY BIT.** It is a fact about the
  monitor, not something the layer draws with, so it is a nullable op
  the honesty check does not cover; a driver without one is simply a
  display with no EDID.
- **THE INTEL AUX CHANNEL IS DDI A'S (`0x64010`), ITS DIVIDER AND
  PRECHARGE ARE THE FIRMWARE'S, AND EVERY WAIT IS A BOUNDED SPIN.**
  The GOP already read this EDID over the same channel, so the control
  register's bit-clock divider is read back and used; the value derived
  from the CDCLK is logged beside it as a cross-check and is the
  fallback when the register reads zero (`intel_aux.c`). A wrong divider
  does not fail loudly, it times out on every request. The probe runs
  before the timer, so the engine is polled with iteration caps and
  `cpu_relax()`; a DEFER from the panel is retried a bounded number of
  times. The DPCD (revision, max link rate and lanes, the trained link's
  settings, lane status) is read natively and logged for stage 3; no
  DPCD register is ever written.
- **STAGE 2 IS A READOUT COMPARED AGAINST THE EDID, LOGGED AS `MATCHES`
  OR `DIFFERS FROM`.** `intel_readout.c` decodes the transcoder's
  `HTOTAL/HBLANK/HSYNC/VTOTAL/VBLANK/VSYNC` (the EDP transcoder when its
  function control is enabled and its input names our pipe), the DDI
  function control (port, mode, bpc, lanes, sync polarity), `PORT_CLK_SEL`
  and link M/N into an `edid_timing` and a pixel clock, and says whether
  they are the EDID's preferred timing. The decoders are pure and
  KTESTed; the comparison is the proof the register map is understood
  before stage 3 writes any of it. `docs/roadmap/roadmap-details.md`'s "Intel
  modesetting" carries the stages.
- **STAGE 3 IS BUILT ONE MECHANISM PER FLASH BEHIND A WRITE-ONLY
  TUNABLE, `kernel.intel_cycle`** (`intel_modeset.c`; `config set
  kernel.intel_cycle pipe` or `link`, reading back as `off`, with the
  registry's sentence on any other machine). `pipe` turns the planes,
  the EDP transcoder (its own `TRANSCONF` at 0x7F008 -- pipe A's
  `PIPECONF` is state-only on this panel and takes a write silently)
  and the DDI function off and back on; `link` also drops the DDI
  buffer and retrains the DP link -- DPCD writes for rate and lanes,
  pattern 1 until clock recovery, pattern 2 until equalisation, the
  sink's swing/pre-emphasis requests honoured as an index into the
  FIRMWARE's translation table (never rewritten), then idle and normal.
  Every wait is bounded by count as well as by `clocksource_now_ns()`,
  because this runs inside a syscall. Each step logs its readback and
  the exit criterion is the frame counter moving and the panel's lane
  status reading trained; the panel shows a brief flicker, measured by
  the maintainer's eye. `native` (and `set_mode`) is the whole
  sequence: backlight off, pipe off, port down, `PP_CONTROL` off and
  the sequencer's cycle delay waited on its status bit, `PORT_CLK_SEL`
  off and on, panel on, **then the rest of T1+T3 (210 ms) even though
  AUX answers after 30 ms -- training started early fails with no
  adjust request, and the DPCD block is NOT what the reset clears (it
  survives unchanged)**, link training, the transcoder timings and M/N
  computed from the EDID (they reproduce the firmware's exactly), pipe
  on, T8, backlight on. About a second dark, and the desktop back.

## SOUND IS MIXED BY A SERVICE, AND THE CARD IS STILL EXCLUSIVE

`/bin/soundd` holds the machine's one PCM stream and mixes every client
into it, so two programs can be audible at once. A client is any
program calling `usnd_init()`: the library picks the daemon sink when
the `snd.server` beacon exists and the kernel's stream otherwise, and
**no application code knows which it got** -- that is what
`usnd_sink.h`'s two rows are for.

**A program that opens `SYS_SND_OPEN` DIRECTLY still gets -EBUSY while
the daemon runs.** `/tests/tone` and the `sound` KTESTs both do, on
purpose, so anything driving them needs `service stop soundd` first --
`tools/tests/sweep/audio_test.py` does exactly that and says why.

**Nothing moved into the kernel.** The kernel's contract is unchanged
and it still never mixes; the daemon is an ordinary ring-3 service,
`Restart=on-failure` and `Ready=notify`. It exits 0 on a machine with no
sound card, so such a machine leaves it `exited` rather than
crash-looping.

**A SERVER MUST IGNORE AN `(unlinked)` OBJECT, and `lsshm` is how you
see one.** The kernel releases an object's name when its creator dies,
but the object lives while anyone holds it -- so a server that watches
`QUERY_SHM` without checking `QUERY_SHM_UNLINKED` keeps holding a dead
client, and its own reference is then the only thing keeping that name
in the namespace. It never notices the loss, and refuses to adopt the
live ring a recycled pid creates behind it. That deadlock is what made
an `aplay` play its file and never exit.

## A REMOTE VIEWER'S INPUT IS A DEVICE'S: `SYS_INPUT_INJECT`, ONLY FROM `/bin/remoted`, RELEASED AT EXIT

`kernel/drivers/input/input_inject.c`. A key, a character, a scancode,
a pointer position with its buttons, a wheel notch -- each enters the
input core where a keyboard's or a mouse's would, so nothing above the
kernel can tell a remote keystroke from a local one, and nothing should
try (`docs/decisions/drivers.md` has why it is not the compositor's).

- **Only a process spawned from `/bin/remoted` may call it** (`-EPERM`
  otherwise). A second injector would need the same check widened, not
  a second syscall.
- **A CHARACTER is typed on the ACTIVE layout** (`keyboard_layout_find()`,
  lowest level, then lowest keycode), with Shift and AltGr pressed or let
  go around the key and put back after. Never hand-build a keycode for a
  character in ring 3.
- **Injected buttons are a SEPARATE MASK** (`mouse_inject_buttons()`)
  OR'd with the devices'. A new pointer source that reports a whole mask
  must not write the injected half.
- **Everything injected is tracked and released** -- by
  `INPUT_INJECT_RELEASE` at a session's end and from `scheduler_on_exit()`
  when the injector dies. A new kind of held input joins that tracking.

## A BUTTON OR A KEY IS AN EDGE AND IS QUEUED; A POSITION IS A LEVEL AND IS SAMPLED

Ask which of the two a piece of input is before writing anything that
carries it. Both mistakes are silent.

**What the user DID is an edge**: a button going down, a key going up,
a wheel notch. Queue it, drain it, and never ask "has the state changed
since I last looked" -- a press and its release inside one polling
interval cancel, and the whole click disappears with nothing to see.
`mouse_try_get_button_transition()` and `keyboard_try_get_key()`
are the two queues; both are CONSUMING reads with exactly one reader.

**Where the pointer IS is a level**: sample it, coalesce it, keep the
newest. Ten queued moves are one position and replaying them makes the
pointer crawl behind the hand -- Windows keeps one `WM_MOUSEMOVE` per
queue and X compresses `MotionNotify`.

The trap is that a level path LOOKS like it works: it works for
everything held longer than the interval, which is every press a
developer makes while testing on an idle machine. The thumb buttons are
what exposed it, because a thumb tap is short -- see `docs/decisions.md`,
"A pointer button is an edge, not a level", including why no QEMU guest
reproduces the loss.

## A CONTROL TRANSFER ENDS AT ITS STATUS STAGE, NOT AT A SHORT DATA STAGE

The Data Stage TRB carries ISP, so a device that sends less than was
asked for -- every string read -- posts a SHORT_PACKET event for the Data
TRB before the Status Stage has run. `xhci.c` records that residual in
`data_short` and keeps waiting; the Status Stage's event completes the
transfer (xHCI 4.10.1.1, Linux's `process_ctrl_td`). Taking the data
event as the end let the Status event land on the NEXT control transfer,
which then completed before its data came: every second USB string read
on real hardware, and never in QEMU, which posts both events at once.

## A BULK ENDPOINT WHOSE PROTOCOL STALLS ON PURPOSE IS RECOVERED BY ITS DRIVER, BOTH HALVES

`xhci_deferred_work()` recovers a halted endpoint generically: Reset
Endpoint, a dequeue move, and the posted set rebuilt. That is right for
HID and Ethernet, where a stall is a fault. It is wrong for USB mass
storage's bulk-only transport, where a device STALLS a data phase it will
not complete and then still sends the status -- the driver must clear
the halt and read the CSW, in that order, and the device's side of the
halt (its data toggle) must be cleared too, with
`CLEAR_FEATURE(ENDPOINT_HALT)`, or the next transfer is out of step.

So such a driver calls `xhci_bulk_own_recovery()` on its endpoints after
`xhci_add_bulk()`, and `xhci_bulk_reset()` -- the controller's halt AND
the device's -- itself, from a context that may issue commands (never
the completion callback, which runs inside the event drain).
`kernel/drivers/usb/usb_storage.c` is the one user.
