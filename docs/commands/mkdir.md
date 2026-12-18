# mkdir

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    mkdir [OPTION]... DIRECTORY...

## Options

- `-p`, `--parents` -- make parent folders as needed; a folder already there is no error.
- `-m`, `--mode` MODE -- give each new DIRECTORY this mode, octal or symbolic, as chmod's.
- `-h`, `--help` -- the options.

## Description

Creates each DIRECTORY. Its parent must exist, unless `-p` makes it:
`mkdir -p /var/tmp/a/b/c` makes every folder missing on the way and
succeeds when they are all there already (POSIX's `-p`). Every
DIRECTORY is attempted even after one fails.

**`-m MODE`** takes chmod's octal or symbolic MODE (`docs/commands/chmod.md`),
starting from `a=rwx` as POSIX says, and sets it exactly -- the umask
does not cut it afterwards: `mkdir -m 700 private`, `mkdir -m 1777 drop`,
`mkdir -m g+s shared`. With `-p` only the last folder gets it, and a
folder already there is left as it is. One difference from GNU: a clause
with no who adds to `a=rwx` itself, so `-m +t` gives 1777 where GNU's
mkdir gives 1755.

