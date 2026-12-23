# mv

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    mv <source> <dest>

## Description

Rename or move a file or directory. A `dest` that is an existing
directory takes the source under its own name.

**A file already at `dest` is replaced**: set aside, dropped once the move
has landed, put back if it fails. That is two renames, not one, so for a
moment there is no file by that name. A move the filesystem cannot do as
a rename (another volume) copies, then deletes.