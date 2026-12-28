# mv

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    mv [OPTION]... SOURCE DEST
    mv [OPTION]... SOURCE... FOLDER

## Options

- `-i`, `--interactive` -- ask before replacing a file.
- `-n`, `--no-clobber` -- never replace a file; the source stays.
- `-v`, `--verbose` -- print each file as it is moved.
- `-h`, `--help` -- the options.

## Description

Rename or move a file or directory. A DEST that is an existing
directory takes the source under its own name, and with several sources
it must be one. Of `-i` and `-n` the last one given wins; `-i` with no
terminal to ask on replaces nothing and says so.

Two sources with one name (`mv a/x b/x dir`) are never put over each
other: the first is moved, the second refused. A folder is never put
over a file.

**A file already at DEST is replaced**: set aside, dropped once the move
has landed, put back if it fails. That is two renames, not one, so for a
moment there is no file by that name. A move the filesystem cannot do as
a rename (another volume) copies, then deletes; the copy keeps the date,
permissions and owner as far as that volume can hold them, and two names
of one file stay one (`cp.md`, `-a`).