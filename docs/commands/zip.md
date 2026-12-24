# zip

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    zip [OPTION]... ARCHIVE FILE...

## Options

- `-r`, `--recurse-paths` -- take folders, and everything in them.
- `-j`, `--junk-paths` -- store each file by its name alone, without its folders.
- `-q`, `--quiet` -- do not name each file.
- `-0`, `--store` -- do not compress.
- `-1`, `--fast` -- pack fast. `-2` to `-8` lie between, `-6` the default.
- `-9`, `--best` -- pack small.
- `-h`, `--help` -- the options.

## Description

Puts each FILE into ARCHIVE, with its date and permissions. ARCHIVE gets
`.zip` when its name has no dot.

    zip notes.zip a.txt b.txt
    zip -r photos Pictures

**An ARCHIVE that exists is added to**: a member with the same name is
replaced (`updating:`), a new one added (`adding:`), and the others are
carried over as they are, packed bytes and all. The whole is written beside
the old one and renamed over it, so a failure or Ctrl+C leaves the old
archive as it was.

A file that would come out bigger is stored instead. A leading `/`, `./` or
`../` is dropped from a name; two files that would get one name (`-j`) are
refused. A file, and the archive, must stay under 512 MB and 4 GB.

Exit status: 0, or 1 when a FILE was left out or the archive could not be
written; 2 for a usage error. See also [`unzip`](unzip.md) and
[`tar`](tar.md), which reads and writes pipes.
