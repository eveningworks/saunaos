# touch

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    touch [OPTION]... FILE...

## Options

- `-c`, `--no-create` -- do not create a file that does not exist.
- `-d`, `--date` STRING -- STRING's moment, not now: what `date -d` reads (`docs/commands/date.md`), in local time unless it names a zone.
- `-r`, `--reference` FILE -- FILE's time, not now.
- `-h`, `--help` -- the options.

## Description

Sets each FILE's modification time to now, and creates an empty file
for a name that does not exist. `touch util.h && make` is how a
Makefile is told a header changed (`docs/commands/make.md`).

    touch -d 2026-12-24 notes.txt
    touch -d "2026-12-24 18:30" notes.txt
    touch -r old.txt new.txt             # the same time as old.txt
    touch -- -odd-name                   # a name that starts with a dash

There is no `-a` or `-m`: a file here has one time to set, the
modification time. A FAT32 stick keeps the time to two seconds. A CD and
a network share cannot be told one: touching a file there fails with
"not supported" rather than pretending.
