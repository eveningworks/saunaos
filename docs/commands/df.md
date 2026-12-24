# df

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    df [PATH]...

## Options

- `-h`, `--help` -- the options.

## Description

Size, used, free, use%, and which filesystem backend is mounted plus
whether it persists. `/bin/df`, over `QUERY_FSINFO` -- one record per
mount, so the name and the numbers describe the same instant.

With a PATH, only the filesystem that file or folder is on: `df .` is
how full the disk under you is. Each filesystem is listed once, however
many of the paths are on it.
