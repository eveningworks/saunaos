# du

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    du [OPTION]... [FILE]...

## Options

- `-s`, `--summarize` -- one line for each FILE, its total.
- `-h`, `--human-readable` -- sizes in K, M and G.
- `-a`, `--all` -- a line for files too, not only folders.
- `-c`, `--total` -- end with the total of every FILE.
- `-d`, `--max-depth` N -- lines only for folders N or fewer levels below a FILE.
- `-b`, `--bytes` -- sizes in bytes.
- `-k` -- sizes in KiB, rounded up (the default).
- `-h`, `--help` -- the options.

## Description

Prints how much each FILE (default: the current folder) and every folder
in it holds, a folder's contents included -- each folder's line after its
contents'.

    du -sh /home/user/*
    du -d 1 /usr | sort -n

Sizes are the files' LENGTHS -- what GNU du calls `--apparent-size` --
because this system's filesystems report no blocks in use (`st_blocks` is
derived from the length). The last of `-h`, `-b` and `-k` wins.
