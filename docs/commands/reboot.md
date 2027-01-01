# reboot

**a `/bin` program.**

**Category:** Developer and diagnostic (`help tests`)

## Synopsis

    reboot [--force] [--soft | --poweroff | --entries | --entry <name|number>]

## Options

- `--force` -- stop the machine AT ONCE, without asking init to stop the
  services first (systemd's `reboot -f`): for an init that is wedged.
- `--soft` -- restart everything ABOVE the kernel: init stops it all as
  for a reboot, the kernel applies an update staged for the boot, and
  init starts again -- the firmware, GRUB and the kernel's own start are
  skipped (systemd's `soft-reboot`). When the update installed a kernel
  or replaces a loaded module (`/var/lib/update/reboot-required`), or
  something would not stop, the machine restarts instead. Not with
  `--force`, `--poweroff` or `--entry`.
- `--poweroff` -- shut down instead.
- `--entries` -- list the GRUB menu, numbered as GRUB numbers it, with the
  default and any pending one-shot choice marked.
- `--entry <name|number>` -- restart into that entry **for one boot**. A
  title is matched exactly; a number is its position in `--entries`.

## Description

`/bin/reboot` — one program for both, with the destructive one not the
default. It does not sync: the kernel flushes on the way down, and a
second place that has to remember is the one that gets forgotten.

## It asks init, which stops the services first

`reboot` sends init a request (`base/uinitctl.h`) and returns; init
stops every service in the **reverse of the order it started them** --
SIGTERM, up to the service's `StopTimeout=` (5 s by default), then
SIGKILL -- sends SIGTERM to every other process, waits up to 2 s,
SIGKILLs what is left, and only then restarts or powers off. Each step
is a line on the console and in the kernel log:

    init: shutting down for reboot
    init: stopping toywm (pid 14)
    init: stopping remoted (pid 11)
    ...
    init: stopping clipboardd (pid 2)
    init: 1 other process, SIGTERM
    init: rebooting

The desktop's Restart and Shut down, Software's Updates page and Boot Manager ask
the same way. When init does not answer, the request stops the machine
directly, as `--force` does. `tools/tests/sweep/shutdown_test.py` checks the order.

## Both are LADDERS, and the log says which rung ran

Neither verb is a single mechanism. `--poweroff` tries the sleep type
this machine's own `_S5_` object named, written to the port its own FADT
named; failing that, QEMU/Bochs's fixed `outw(0x604, 0x2000)`; failing
that, it halts with a message on screen. A plain `reboot` tries the
FADT's reset register, then the 8042 keyboard-controller pulse, then
halts.

**Every rung ends with the machine stopped, so what you can see cannot
tell you which one did it.** Each prints a klog line for exactly that
reason — `acpi: S5 via PM1a 0x604 type 0` versus
`power: falling back to the QEMU/Bochs PM1a_CNT port trick` — and that
is what `tools/tests/sweep/poweroff_test.py` asserts on rather than on the machine
stopping.

This is why shutdown works on VirtualBox and real hardware rather than
only under QEMU: the old implementation wrote the fixed port
unconditionally, and QEMU's own tables happen to agree with it.

## A restart that cuts the power

An ordinary restart leaves the chipset and every USB device powered, and two
USB faults survive it: a device that stopped answering, and a controller whose
USB 3 ports have all gone. When this boot had one of them, the restart uses the
chipset's full reset instead (port 0xCF9, Linux's `reboot=cold`): the power
goes off and on, the screen says so and stays dark for a few seconds longer.
The kernel log names the reason as soon as it is seen:

    usb: a USB device does not answer -- the next restart cuts the power
    usb: the USB 3 ports are not working -- the next restart cuts the power

Every way to restart takes it -- the desktop's Restart, an update's,
`netheal`'s -- but not `--soft`, which resets nothing. `kernel.reboot_mode`
chooses for this boot: `auto` (the default), `normal` (never) or `cold`
(always). A machine whose firmware names another reset register restarts the
ordinary way. A device that is still missing afterwards is worth unplugging and
pushing firmly back in: a poor contact looks the same from here.

## Restarting into one entry, once

`reboot --entry "SaunaOS (no kernel debugger)"` is `grub-reboot` and a
reboot in one command -- the shape of systemd's `systemctl reboot
--boot-loader-entry=` and Windows' `bcdedit /bootsequence`. It writes
`next_entry` into GRUB's environment block (`/boot/grub/grubenv`,
remounting the read-only `/boot` for that one write), and `grub.cfg`'s
stanza makes it the default and **saves it empty before booting
anything**. So an entry that hangs is taken once and the next reset
boots the default -- the reason it is safe on a machine nobody is
sitting at. The desktop's Start menu offers the same as a flyout on
Restart; `tools/dev/remote.py reboot --entry` does it from the dev host.

It refuses, rather than reboot into the default while claiming
otherwise, when this machine's GRUB could not honour the choice: a
`grub.cfg` without the stanza, or a core image `/boot/grub/core.modules`
records without `loadenv`. `install --bootloader confirm` fixes the
second; the first needs the stanza from the repo's `grub.cfg`.

    $ reboot --entries
     0  SaunaOS  (default)
     1  SaunaOS (no kernel debugger)
     2  SaunaOS (previous kernel)
    $ reboot --entry 1
    reboot: next boot: SaunaOS (no kernel debugger)

## When it does nothing but halt

`acpi` is the command that says why, before you try. `poweroff: no`
means no FADT was found, or the DSDT's `_S5_` object was in a shape the
kernel refuses to guess at — the legacy write is then all that is left,
and on a machine that does not answer port 0x604 the result is the halt
screen. `reset: no` is the same story for a plain `reboot`, and is the
normal state on QEMU's default i440fx machine, whose FADT has no reset
register at all; the 8042 pulse handles it.

## What it deliberately does not do

**It does not sync**, per the note above. **It asks nothing**: the
confirmation lives in the desktop's Start menu, not here — a command
typed at a prompt is already an answer to "are you sure?".

## See also

`acpi` for the tables both paths read, `sync` for flushing without
stopping, and `docs/decisions.md`'s "ACPI stops at the tables" for why
the sleep type comes from a byte scan rather than an AML interpreter.
