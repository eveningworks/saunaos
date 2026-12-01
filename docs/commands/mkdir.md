# mkdir

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    mkdir [OPTION]... DIRECTORY...

## Options

- `-p`, `--parents` -- make parent folders as needed; a folder already there is no error.
- `-h`, `--help` -- the options.

## Description

Creates each DIRECTORY. Its parent must exist, unless `-p` makes it:
`mkdir -p /var/tmp/a/b/c` makes every folder missing on the way and
succeeds when they are all there already (POSIX's `-p`). Every
DIRECTORY is attempted even after one fails.