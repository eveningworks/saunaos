# cp

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    cp [OPTION]... SOURCE DEST
    cp [OPTION]... SOURCE... FOLDER

## Options

- `-r`, `-R`, `--recursive` -- copy folders and everything in them.
- `-p`, `--preserve` -- keep the date, permissions and owner.
- `-a`, `--archive` -- a whole folder as it is: `-r`, `-p` and hard links.
- `-i`, `--interactive` -- ask before replacing a file.
- `-n`, `--no-clobber` -- never replace a file.
- `-v`, `--verbose` -- print each file as it is copied.
- `-h`, `--help` -- the options.

## Description

Copy a file, or a whole tree with `-r`. If DEST is an existing
directory the source is copied *into* it under its own name, which is
what `cp notes.txt /docs` has meant since the 1970s; otherwise DEST is
the new file's name. With several sources the last word must be a folder
that exists.

**Of `-i` and `-n` the last one given wins**, as in coreutils. `-i` asks
on the terminal, and with none to ask on it replaces nothing and says
so. A folder copied onto a folder merges with it, and each file inside
is asked about on its own.

There is no kernel call behind this. Copying is a read loop and a write
loop, and it lives here rather than in the kernel for the same reason
`/bin/ls` does — see `docs/decisions/shell.md`. The loop is
`base/ufileop.h`, which the File Manager calls too (on a worker thread),
so there is exactly one implementation of what copying means.

Six refusals, each deliberate:

- **A directory without `-r`** is refused, not silently skipped.
  `-r` is how you say a tree was meant.
- **Copying a directory into itself** (`cp -r /docs /docs/backup`) is
  refused before it starts, rather than discovered when the disk fills --
  however it is spelled: `cd /docs; cp -r . backup`, or on a stick another
  case of the name.
- **Source and destination being the same file** is refused.
- **Two sources with one name** (`cp a/x b/x dir`): the first is copied
  and the second refused, rather than put over it.
- **A folder onto a file** of that name is refused.
- **A short write** — a full disk — aborts with the reason rather than
  leaving a truncated file that looks copied.

A file already at DEST is replaced, but set aside rather than
truncated first: if the copy fails, the old file is put back.

`-r` walks breadth-first over a queue of directories grown to fit the
tree, and reads each directory whole before copying it
(`base/ulistdir.h`), so neither a folder count, a big directory nor a
long name cuts a copy short.

## What a copy keeps: `-p` and `-a`

Without them, nothing but the contents: the copy belongs to whoever made
it, with a new file's permissions and the date of the copy.

`cp -p notes.txt backup.txt` keeps the modification date, the permissions
and the owner. `cp -a photos /media/STICK` does it for a whole folder, the
folders' own dates too, and a file with two names (`ln.md`) arrives as one
file with two names where `-rp` makes two files. A folder that is already
at DEST takes its source's date and permissions as well.

**What cannot be kept is left out without a message**, as GNU `cp` does:

- **The owner**, unless you are root: only root gives a file away, so the
  copy is yours. A set-id bit is dropped with it.
- **Permissions and owner on FAT32 and exFAT**, which store neither. The
  date is kept -- to two seconds on FAT32, which has no finer.
- **The date on a network share**, which cannot be told one.
- **Hard links** on a disk without them (a stick, `/tmp`): each name is a
  file.

A copy of a file others may not read is closed to them from the start,
not only once it is done.

The File Manager's Copy keeps the date and nothing else, as Windows
Explorer's and KDE's Dolphin's do; its Move, like `mv`, keeps everything.
