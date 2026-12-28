# touch

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    touch <file> [file...]

## Description

Sets each file's modification time to now, and creates an empty file
for a name that does not exist. `touch util.h && make` is how a
Makefile is told a header changed (`docs/commands/make.md`).

A FAT32 stick keeps the time to two seconds. A CD and a network share
cannot be told one: touching a file there fails with "not supported"
rather than pretending.