# mktemp

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    mktemp [OPTION]... [TEMPLATE]

## Options

- `-d`, `--directory` -- make a folder, not a file.
- `-p`, `--tmpdir` DIR -- make it in DIR.
- `-u`, `--dry-run` -- only print a free name; another program may take it first.
- `-q`, `--quiet` -- say nothing when it fails.
- `-h`, `--help` -- the options.

## Description

**Makes** a new, empty file with a name nobody has, and prints the name. Only
you can open it (0600; a folder is 0700).

    f=$(mktemp)
    d=$(mktemp -d)
    mktemp build.XXXXXX

TEMPLATE ends in `XXXXXX`, which is replaced, and is a file in the current
folder unless `-p` names another. Without one the file is `tmp.XXXXXX` in
`$TMPDIR`, or in `/tmp`, which is emptied at every restart. Nothing removes
it for you before that.
