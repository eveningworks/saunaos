# about

**a `/bin` program.**

**Category:** System information

## Synopsis

    about

## Description

`/bin/about` — the system's build (`/etc/os-release`: version, commit and
build date), the RUNNING KERNEL's version and id, the machine the firmware says
it is (`QUERY_SMBIOS`, left out when the firmware names none), the boot method,
and the filesystem line (which it can print because `QUERY_FSINFO` exists).

**The kernel's id names its code, not a commit**: it is a hash of the kernel's
own objects, the same across commits that leave the kernel alone, which is what
lets an update of apps finish without a full restart. **It warns when the
pieces disagree**: when the running kernel is not the one os-release says the
system shipped with — an update's restart still owed — and when this program is
from another build than the system.

    /$ about
    SaunaOS v0.7.0-dev -- an x86-64 hobby kernel
      system:   0.7.0-dev (2209b52b6)  built 2026-12-16 11:38
      kernel:   0.7.0-dev (4472965cd2f3)
      source:   https://github.com/eveningworks/saunaos/tree/2209b52b6...
      ** the kernel is not this system's -- restart the computer **
    Machine: QEMU Standard PC (i440FX + PIIX, 1996)
    Boot: GRUB/Multiboot2 | C + ASM | Tested on QEMU
    Storage: tfs3, disk-backed (files persist across reboots)

The comparisons are on the IDS, not the version strings: two builds of
`0.7.0-dev` share a version. A kernel too old to carry the provider says so
rather than printing nothing — the absence dates it more precisely than silence
would.

The `source:` line is where this build's source code is: the commit it was
built from, followed by "(plus uncommitted changes)" when the build was made from
changes no commit holds. `/usr/share/licenses/SOURCE` says the same, with the
release's source archive when there is one.

The same information is in the GUI About window, from the same provider, so the
two cannot disagree.