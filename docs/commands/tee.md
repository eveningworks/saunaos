# tee

**a `/bin` program.**

**Category:** Text processing

## Synopsis

    tee [OPTION]... [FILE]...

## Options

- `-a`, `--append` -- add to the FILEs rather than replacing them.
- `-i`, `--ignore-interrupts` -- ignore Ctrl-C (SIGINT).
- `-h`, `--help` -- the options.

## Description

Copies standard input to standard output and to each FILE, as it arrives
-- `make 2>&1 | tee build.log` shows the build while it runs.

    dmesg | tee boot.txt | grep usb

A FILE that cannot be opened or written is reported and dropped; the
others and standard output go on, and the exit status is 1.
