# gunzip

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    gunzip [OPTION]... [FILE]...

## Options

- `-c`, `--stdout` -- write to stdout, and keep FILE.
- `-f`, `--force` -- replace a file that exists.
- `-k`, `--keep` -- keep FILE beside the new one.
- `-l`, `--list` -- both sizes of each FILE.
- `-t`, `--test` -- check each FILE, and write nothing.
- `-v`, `--verbose` -- say what became of each FILE.
- `-h`, `--help` -- the options.

## Description

Turns each `FILE.gz` back into `FILE`, which takes its place, and
`FILE.tgz` into `FILE.tar`. With no FILE, or with `-`, it unpacks stdin to
stdout.

    gunzip notes.txt.gz
    gunzip -c list.gz | less

What comes out is checked against the length and checksum in the file: a
damaged one is said, kept, and nothing is left of what it began. Several
packed files in one (`cat a.gz b.gz`) are read as one. The packed file is
held in memory while it is read.

Exit status: 0, or 1 when a FILE could not be unpacked; 2 for a usage
error. It is [`gzip`](gzip.md) `-d`.
