# rescue

**a shell builtin.**

**Category:** Files and the filesystem

## Synopsis

    rescue [cmd ...]

## Description

The kernel's own copies of everything above, for when `/bin` is missing or damaged: `rescue ls`, `rescue cat`, `rescue stat`, `rescue df`, `rescue rm`, `rescue touch`, `rescue mkdir`, `rescue mv`, `rescue ln`, `rescue truncate`, `rescue sync`, `rescue dmesg [err|warn]`, `rescue fsck`, `rescue perms`, `rescue reboot [previous] [force]`, `rescue poweroff [force]`. `rescue` alone lists them. They can never shadow a real program — plain `rm` always runs `/bin/rm` — so you always know which one ran, the guarantee `sash` gets from spelling its copies `-ls`/`-rm`. They DIAGNOSE; they cannot put `/bin` back, since a shell cannot write an ELF. For that, boot `saunaos-live.iso` or re-seed from the host. `sync` is in the set so a rescue edit actually reaches the disk, and `dmesg` because a machine whose `/bin` will not load is exactly one that cannot run `/bin/dmesg` to find out why, and `fsck` (the root only) because that disk is the one most worth checking -- a stretch of the "what you need to put `/bin` back" rule, made deliberately and on this file's own grounds that the set's job is diagnosis.

**`rescue perms`** checks the permissions a boot needs and `rescue perms
repair` puts them right: the system's folders root's and open to enter, every
program in `/bin` runnable, every library in `/lib` readable. It only adds
bits, so a change made on purpose stays. A `/bin` without its `x` bits
starts `init` and nothing after it, `chmod` included; boot GRUB's rescue entry:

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
the kernel shell's banner points at `rescue dmesg err`, `rescue reboot`
and `rescue reboot previous`.
