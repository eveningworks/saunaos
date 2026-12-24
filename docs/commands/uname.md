# uname

**a `/bin` program.**

**Category:** System information

## Synopsis

    uname [OPTION]...

## Options

- `-a`, `--all` -- everything below, in this order, but `-o`.
- `-s`, `--kernel-name` -- the system's name (the default).
- `-n`, `--nodename` -- this computer's name, as [`hostname`](hostname.md) prints it.
- `-r`, `--kernel-release` -- the kernel's version.
- `-v`, `--kernel-version` -- the kernel's build.
- `-m`, `--machine` -- the kind of processor.
- `-o`, `--operating-system` -- the operating system: the same name as `-s`.
- `-h`, `--help` -- the options.

## Description

Prints the system's name, or the parts asked for.

    $ uname -a
    SaunaOS sauna 0.7.0-dev 0dbc92b3d4d1 x86_64

The build is a hash of the KERNEL's own code: two builds of the system with
the same kernel print the same one. Which commit the whole system was built
from is in `/etc/os-release` and About.
