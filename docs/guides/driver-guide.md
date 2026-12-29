# Writing a driver

What to do when you have a piece of hardware and no driver for it. The
rules are scattered across `docs/conventions/INDEX.md` by topic and
`docs/decisions/drivers.md` by rationale; this is the same material
ordered by the task, and it stops where those begin.

**The two worked examples are `kernel/drivers/net/e1000.c`** — PCI,
emulated by QEMU, about 320 lines — **and `kernel/drivers/net/r8169.c`**
— PCI, on real hardware only, MSI-X, no emulator anywhere. Read the
first to see the shape and the second to see what changes when nothing
can test it. `docs/reference/devices.md` lists what already exists.

## 1. Find out what you actually have

    lspci            on the machine: vendor:device, class, BARs, IRQ
    lsusb            the same for USB
    lsdrv            which driver claimed what
    lsdrv -a         ...and what claimed nothing

A device in `lspci` and not in `lsdrv` is the gap. Note the **class and
prog-if** as well as the ID: matching a class drives every card of a
kind, matching an ID drives one.

## 2. Pick the class registry, not a new mechanism

A driver does not invent a way to be reached. It registers with the
class that already exists:

| Class | Header | Registers with |
|---|---|---|
| Network | `kernel/include/kernel/netdev.h` | `net_register()` |
| Block | `kernel/include/kernel/block.h` | `blk_register()` |
| Display | `kernel/include/kernel/display.h` | `display_register()` |
| Input | `kernel/include/kernel/input.h` | `input_register_source()` |
| Sound | `kernel/include/kernel/sound.h` | `sound_register()` |
| Clock | `kernel/include/kernel/clocksource.h` | `clocksource_register()` |

If your device fits none of them you are adding a class, which is a
bigger decision than a driver — see `docs/decisions/drivers.md` on why
a class exists at all.

## 3. Declare yourself, and let the bus call you

Two declarations, both **file-scope data**, never a call inside
`init()`:

```c
DRIVER_DECLARE("r8169", "net", "Realtek RTL8169/8168 PCIe Ethernet");

static const struct pci_match r8169_matches[] = {
    PCI_MATCH_ID(0x10EC, 0x8168),
};
PCI_DRIVER("r8169", r8169_matches, r8169_probe);
```

`tools/checks/check_drivers.py` fails the build on a `.c` under
`kernel/drivers/` with neither a `DRIVER_DECLARE` nor a
`driver-none: <reason>` comment. The reason it is data and not a call:
`e1000`'s declaration once sat after its "no card here" return, so a
build containing the driver listed no driver and no static check could
see it.

`pci_bind()` then calls your `probe()` once per matching device, at
`INIT_BUS`. **A second controller is a second `probe()` call**, not a
silent skip — say so if you only drive one.

**`probe()` runs with the preemption guard raised** (`pci_bind.c`'s
`driver_ctx_enter()`), and may be reached from a module load as well as
the boot. So it takes no kmutex and does not enumerate what hangs off
the device: bring the controller up and leave the rest to an
`INIT_SETTLE` initcall and the driver's idle work, as xHCI leaves its
port scan (`scan_pending`, `xhci_first_scans()`) -- Linux's PCI probe
leaves its ports to the hub thread likewise. A driver that needs a
kernel thread starts it from an `INIT_THREADS` initcall, after init took
pid 1 (`virtio_balloon.c`'s `[vballoon]`): the bind runs before the
scheduler exists.

**`probe()` returns 0 when it drives the device, and DECLINES with
`return pci_probe_decline(dev, "why");`** -- not its model, no medium, a
resource it could not get, a second controller it does not drive.
Linux's `dev_err_probe()`: the reason is logged under your name, kept
beside the device and in the device-event ring, and the device stays
UNBOUND -- `lspci` and the Device Manager say "no driver" and show the
reason, a process may claim it, a module loaded later is offered it.
**Undo what the probe set up before declining**: an interrupt you
registered, memory you allocated. The bus turns bus mastering off and
nothing more -- and in a module, a handler left registered outlives the
unload (`r8169_decline()` routes every late failure through `remove()`).

**The same file can be built as a MODULE** -- `<name> = module` in
`build.conf`, where the name is your file's basename -- with no
change to the declarations: the loader runs and registers the same
three tables. Two things then matter. Every kernel function you call
must be an `EXPORT_SYMBOL` in `kernel/core/kexports.c` (the build
names any that is not), and a driver that should be UNLOADABLE
declares a `remove()` through `PCI_DRIVER_REMOVABLE` -- mask
interrupts first, then unregister from the class, then free what
`probe()` allocated, then reset your statics so a re-probe starts from
nothing. Without one, the module is pinned while the device is bound.

## 4. Reach the hardware

**Which BAR.** `pci_bar_mem_addr(dev, n)` — *not* `pci_bar_addr()`,
which takes a raw dword, cannot see the neighbouring slot and therefore
cannot decode a 64-bit BAR. Sizes come from `pci_bar_mem_size()`,
probed once at enumeration; never size a BAR yourself, because probing
turns the device's decode off underneath whoever is using it.

**Turn decode on.** `pci_command_update(dev, PCI_CMD_MEMORY |
PCI_CMD_BUS_MASTER, 0)`. Bus mastering is required before any DMA moves
real data, and a device will happily report success without it.

**MMIO below 4 GiB is identity-mapped**, so the BAR address is a
pointer. Reads and writes go through `volatile` accessors.

## 5. DMA

- **Rings and buffers come from `pmm_alloc_contiguous(n, PMM_ZONE_DMA32)`.**
  A device that takes a 32-bit address cannot reach `PMM_ZONE_ANY`.
- **A DMA TARGET MUST NEVER BE ON THE STACK.** The failure is not a
  crash at the DMA — it is a corrupted saved register somewhere else
  entirely. This cost a general protection fault in an unrelated
  function once (`usb_enum.c`, 275cc88); the buffer is a static now.
- **Publish the buffer address before the ownership bit**, with
  `kbarrier()` between. x86-64 will not reorder those stores, but GCC
  will.

## 6. Interrupts, in this order

```c
static void my_intx_ready(const struct pci_device *pci, uint8_t line) {
    g_my.irq = line;
    reg_write16(REG_IMR, g_imr);   /* the device's own mask: only now may it fire */
}

uint8_t vector = pci_msi_request(dev, my_irq);   /* MSI-X, then MSI */
if (vector) { enable interrupts in the device; }
else {
    g_dev.poll = my_poll;                         /* until the pin is live, if ever */
    pci_intx_request(dev, my_irq, my_intx_ready); /* 1 now, 0 queued, <0 none */
}
```

**THE PIN MAY COME LATER.** Its line is the firmware's `_PRT` as the AML
interpreter evaluates it, and the interpreter comes up after the probes,
so `pci_intx_request()` may QUEUE the request and call `my_intx_ready()`
from `kacpid` a fraction of a second later -- with interrupts off, so
it must not sleep. The device works polled until then. Never compute a
line yourself; `pci_intx_release()` is the remove()'s half.

**A shared INTx handler must return early when the device's status
register reads zero** — the line is level-triggered and shared, and a
handler that acknowledges somebody else's interrupt breaks them.

**The commit point matters.** Every field your handler reads must be
set before the flag that lets it run, because the first interrupt can
arrive during `probe()`:

```c
    /* ... everything the handler touches, set up ... */
    g_present = 1;                  /* the commit point */
    reg_write16(REG_IMR, mask);     /* only now may it fire */
```

**Only ask for interrupts you will act on.** A transmit-complete
interrupt whose handler does nothing is an interrupt per packet.

## 7. Bounded waits

**Never spin without a bound, and prefer a deadline where one can be
trusted.** `clocksource_deadline_capable()` is the question — the TSC
is free-running, the PIT's counter is incremented by the timer
interrupt and stands still with interrupts off. In a `probe()` at
`INIT_BUS`, a **poll count with `cpu_relax()`** is the honest choice:

```c
for (int i = 0; i < POLL_LIMIT; i++) {
    if (!(reg_read8(REG_CR) & CR_RESET)) return 1;
    cpu_relax();                    /* `pause`: on KVM this is required */
}
```

A poll count is not a timeout. `XHCI_POLL_BACKSTOP`'s ceiling expired
before real devices answered on a slow laptop, and every failure
reported the ceiling rather than a device saying no — which reads as a
device fault and is not one.

## 7b. A network card's adapter settings

A NIC whose hardware has knobs a person may want -- the rates it
offers, Energy Efficient Ethernet, pause frames, interrupt moderation --
offers them through `struct net_device` rather than through a command
of its own: set `link_caps` (the `NET_LINK_*` it can change),
`rates_supported`, `link` (what the hardware does NOW -- the core keeps
it as the card's defaults at `net_register()`) and `set_link`. The core
validates and merges a request (`net_link.c`), so `set_link` gets every
value, already in range, and applies them all or returns an errno
having applied none. `netctl link`, System Settings > Adapters and
Device Manager then show exactly the rows `link_caps` names, and netd
reapplies the saved ones at boot -- no ring-3 change for a new driver.
`aq.c` offers all four through its firmware; `e1000.c` offers
moderation alone (its ITR register), which is also what lets
`tools/tests/gui/netadapter_test.py` drive the whole path under QEMU. Report
`eee_active` when the link says EEE was negotiated; the request alone
does not decide it.

**The adapter switch** (`netctl down|up`, the network flyout's switch)
reaches the hardware through `set_admin(dev, on)`: off powers the PHY
down so the far end sees the link go, on powers it back and restarts
autonegotiation -- Linux's `ndo_stop`/`ndo_open`. It runs from the
syscall before `admin_down` changes; a driver that may touch its
registers only from its poll (a USB NIC's control transfers) queues it
there and returns 0. Leave it NULL and the switch is the core's flag
alone: frames refused, the link up. `r8169.c` and `e1000.c` write the
MII control register, `aq.c` asks its firmware for link shutdown.
**PROVE THE WAY BACK ON THE HARDWARE BEFORE SHIPPING ONE**: `rtl_usb.c`
powered the RTL8153's PHY down through BMCR and the chip then passed no
frames after power-up -- through a full rebind, until a replug -- so it
has no `set_admin` until the whole chip is taken down and brought up, from
ure(4) or a datasheet -- never Linux's r8152, which is GPL-2.0.

## 8. Make the untestable half testable

**QEMU emulates almost nothing you will want to drive.** The split that
works: put the pure rules — descriptor field layouts, length
arithmetic, protocol framing — in functions that touch no register, in
a header of their own, and KTEST them. Everything else needs the card.

`kernel/include/kernel/r8169.h` is three functions and
`r8169_test.c` is ten KTESTs over them. That is where the silent bugs
were: a received length used as reported delivers four bytes of Ethernet
FCS as payload, and a transmit ring with no end marker sends the engine
off the end of it. Both look like a working driver until they don't.

**A green test proves nothing until you have seen it red.** Break the
thing it covers, confirm it fails on the *right* assertion, restore.
And ask what a broken version would still pass — one of those ten
KTESTs passed against deliberately broken code until the fixture was
reordered.

## 9. Bringing it up on real hardware

**Give yourself a way back.** Two things, and they are a pair:

- **A rescue boot word.** `nor8169`, `nousb`, `noahci` — matched as a
  whole word, checked at the top of `probe()`. This keeps the *new*
  kernel while skipping your driver, which is the more useful half when
  the question is whether your driver is the problem. Add a row to
  `docs/reference/boot-flags.md`.
- **A reachable fallback kernel.** `grub.cfg` has a "previous kernel"
  entry, and an installed machine has `set timeout=0`, which draws no
  menu and makes it unreachable. Fix that *before* the first flash.

**Flash with `tools/dev/remote.py flash`**, which syncs the userland with
the kernel. A kernel alone is half a build: an ABI struct that changes
size moves fields under every binary compiled against the old one, and
the machine then boots perfectly and cannot be given an address.

**Print what the chip says it is.** `r8169` logs its XID and which
interrupt it took; that one line is most of the diagnosis when a
different revision turns up.

**Do not trust the interrupt to cover every frame.** A ring driver that
receives only from its handler loses the frame whose interrupt beat its
descriptor writeback: the handler finds the ring empty, and the frame
waits for whatever arrives next — under TFTP, the sender's 2 s timeout.
It shows as a transfer that is right but occasionally seconds slow, on
one chip revision and not another. `r8169`'s `r8169_rx_sweep()` is the
remedy: a `poll_ms` sweep that drains the ring with interrupts masked
(`irqflags.h`). A read-only sweep that only LOGS a frame found waiting
is how to prove it before fixing it.

## 10. Before you commit

- `tools/checks/check_drivers.py`, `check_dispatch.py`, `check_docs.py` —
  all run by `tools/runners/preflight.sh`.
- A row in `docs/reference/devices.md`; the build fails without one.
- A `docs/reference/boot-flags.md` row if you added a boot word.
- `docs/decisions/drivers.md` if you did something the next person
  would otherwise re-litigate.

## What this does not cover

USB devices bind through `USB_DRIVER()` (`kernel/include/kernel/usb_driver.h`),
PCI_DRIVER()'s shape per INTERFACE — see `rtl_usb.c`'s and
`net_usb_ecm.c`'s, and `docs/conventions/INDEX.md`'s USB entries.
virtio devices sit on a shared transport and register with their class
separately; `net_virtio.c` is forty lines because `virtio_net.c` does
the work. Neither changes anything above about DMA, interrupts or
testing.
