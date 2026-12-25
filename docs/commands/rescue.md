# rescue

**a shell builtin.**

**Category:** Files and the filesystem

## Synopsis

    rescue [cmd ...]

## Description

The kernel's own copies of everything above, for when `/bin` is missing or damaged: `rescue ls`, `rescue cat`, `rescue stat`, `rescue df`, `rescue rm`, `rescue touch`, `rescue mkdir`, `rescue mv`, `rescue ln`, `rescue truncate`, `rescue sync`, `rescue dmesg [err|warn]`, `rescue fsck`, `rescue perms`, `rescue reboot [previous] [force]`, `rescue poweroff [force]`. `rescue` alone lists them. They can never shadow a real program — plain `rm` always runs `/bin/rm` — so you always know which one ran, the guarantee `sash` gets from spelling its copies `-ls`/`-rm`. They DIAGNOSE; they cannot put `/bin` back, since a shell cannot write an ELF. For that, boot `saunaos-live.iso` or re-seed from the host. `sync` is in the set so a rescue edit actually reaches the disk, and `dmesg` because a machine whose `/bin` will not load is exactly one that cannot run `/bin/dmesg` to find out why, and `fsck` (the root only) because that disk is the one most worth checking -- a stretch of the "what you need to put `/bin` back" rule, made deliberately and on this file's own grounds that the set's job is diagnosis.

**How to get here.** The kernel's shell takes the screen by itself when the
system cannot start: `init` will not run, or the desktop, the login and the
console's shell have each been given up on (about ten seconds). For a system
that does start but is no use, **hold Shift from power-on** (on a UEFI machine
press Esc again and again) and pick `SaunaOS (rescue)` in the boot menu; from a running desktop, Restart has it under
*Restart into*.

**When nothing could be started, there is a menu first**, on the whole
screen: what a quick look found, the first error, and what can be done.
Up and Down then Enter, or the row's number:

    SaunaOS could not finish starting

    Neither the desktop nor the login could be started.
    Found: 234 programs in /bin may not run

    1  Repair the permissions and restart  suggested
    2  Check everything, the disk too
    3  Start the kernel from before the last update, once
    4  Restart
    5  Turn off
    6  Command line

Each row runs the `rescue` command of that meaning and shows it: `perms
repair` (or `fsck repair`, once the check found errors on the disk) then
`reboot`, `check`, `reboot previous`, `reboot`, `poweroff`. A repair
restarts only when nothing it can repair is left. A row that cannot work
is not there: a repair with nothing to repair, a previous kernel there is
none of. When a restart was refused because the disk could not be written,
*Restart anyway* is `reboot force`. *Command line* is the prompt. The boot menu's rescue entry goes
straight to it, and so does a screen with no graphics.

**What to try first is above the prompt**: what a quick look found and the
command that puts it right, then four steps in order. The quick look only
reads -- `init` itself, and the permissions -- and not the disk.

    Found: 227 programs in /bin may not run
      try  rescue perms repair  then  rescue reboot

    If the system does not start, try these in order:
      1  rescue check            look at everything, the disk too
      2  rescue dmesg err        what went wrong
      3  rescue fsck repair      errors on the disk
      4  rescue reboot previous  the kernel before the last update, once

**`rescue check`** looks at all of it, the whole disk included, changes
nothing, and ends with what to type next:

    # rescue check
      init          ok
      permissions   228 wrong
      disk          clean   (2899 files)
      previous      ok   the kernel before the last update can be started
      last start    init: toywm failed to start (/bin/wm/system/toywm)
                    (its log is from 2026-12-24 10:05 UTC)

    Next: rescue perms repair  then  rescue reboot

`last start` is read from `/var/log/saunaos.log`, which a rescue boot does
not write: the first service `init` could not start, or that the start never
finished. Its time is there because a start that failed very early wrote no
log, and the one shown is then an older one's. Damage to the disk comes
first in `Next`; a missing `init` or `/bin` can only be put back from the
live disc.

**`rescue perms`** checks the permissions a boot needs and `rescue perms
repair` puts them right: the system's folders root's and open to enter, every
program under `/bin` runnable, every library in `/lib` readable, a missing
folder such as `/home` made again. It only adds bits, so a change made on
purpose stays. A `/bin` without its `x` bits
starts `init` and nothing after it, `chmod` included; the kernel's shell then takes the screen:

    # rescue perms
      /bin/tosh: mode 0644
    rescue perms: 1 wrong; `rescue perms repair` fixes them

**The way out: `rescue reboot`, `rescue poweroff`, and Ctrl+Alt+Del.**
Each syncs first -- a reset with a `rescue rm` still in the write-back
cache loses it -- and refuses when the sync FAILED (a root read-only
after a disk fault), saying what `rescue reboot force` would lose; with
`force` it goes anyway. Ctrl+Alt+Del at the kernel shell's prompt is the
forced restart: a sync, then a restart whatever it answered, for when
typing is not possible. Linux's emergency shell has busybox `reboot -f`
and SysRq's S-then-B for the same job.

`rescue reboot previous` restarts ONCE into GRUB's previous-kernel entry
-- the one whose boot words carry `kernel=previous`, whatever it is
titled -- through grubenv's `next_entry`, as `reboot --entry` does from
ring 3; GRUB empties it before booting, so the restart after is the
default again. The kernel remounts `/boot` read-write for that one write
and keeps GRUB's other variables (`toy_mode` among them).

`rescue dmesg err` shows only errors and worse (`<3>` and below),
`rescue dmesg warn` warnings too -- Linux's `dmesg --level err+` /
`warn+`: the cause of a boot gone wrong on one screen, not many pages.

**A boot whose `/bin/init` did not start says why** -- `could not spawn
/bin/init (it is 0 bytes)`, or missing, not an ELF, not executable -- and
the kernel shell's text above the prompt says what to do. The boot logo
goes at once; it stood over that text for 30 seconds.
