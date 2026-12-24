# cp

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    cp [OPTION]... SOURCE DEST
    cp [OPTION]... SOURCE... FOLDER

## Options

- `-r`, `-R`, `--recursive` -- copy folders and everything in them.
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
  refused before it starts, rather than discovered when the disk fills.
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

Nothing is preserved but the contents: the copy belongs to whoever made
it, with a new file's permissions and the date of the copy.
[`tar`](tar.md) keeps dates and permissions.
