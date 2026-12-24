# gzip

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    gzip [OPTION]... [FILE]...

## Options

- `-c`, `--stdout` -- write to stdout, and keep FILE.
- `-d`, `--decompress` -- unpack, as [`gunzip`](gunzip.md) does.
- `-f`, `--force` -- replace a file that exists, and write to a terminal.
- `-k`, `--keep` -- keep FILE beside the new one.
- `-l`, `--list` -- both sizes of each packed FILE.
- `-t`, `--test` -- check each packed FILE, and write nothing.
- `-v`, `--verbose` -- say what became of each FILE.
- `-1`, `--fast` -- pack fast. `-2` to `-8` lie between, `-6` the default.
- `-9`, `--best` -- pack small.
- `-h`, `--help` -- the options.

## Description

Packs each FILE into `FILE.gz`, which takes its place with the same date,
owner and permissions. With no FILE, or with `-`, it packs stdin to stdout.

    gzip -k notes.txt
    ls -lR / | gzip > list.gz
    gzip -l list.gz

A `FILE.gz` that exists is asked about, or refused with no terminal to ask
on, unless `-f` is given. FILE is removed only once the new file is on the
disk. A folder is refused: `tar czf` packs one.

The result is a common `.gz`, about the size GNU gzip makes. Exit status: 0,
or 1 when a FILE could not be packed; 2 for a usage error.
