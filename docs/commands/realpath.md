# realpath

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    realpath [OPTION]... PATH...

## Options

- `-e`, `--canonicalize-existing` -- every part of the path must exist.
- `-m`, `--canonicalize-missing` -- no part of the path needs to exist.
- `-q`, `--quiet` -- say nothing about a path that does not exist.
- `-h`, `--help` -- the options.

## Description

Prints each PATH in full, from `/`, with no `.` or `..` in it. All but its
last part must exist, unless `-e` or `-m` says otherwise.

    realpath ../notes.txt
    cp log $(realpath .)/log.old

There are no symbolic links here, so there are none to follow. Exit status:
0, or 1 when a path does not exist.
