# unzip

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    unzip [OPTION]... ARCHIVE [MEMBER]...

## Options

- `-l`, `--list` -- list the archive.
- `-t`, `--test` -- check every member, and write nothing.
- `-d`, `--directory` DIR -- unpack into DIR, made when missing.
- `-o`, `--overwrite` -- replace files without asking.
- `-n`, `--never-overwrite` -- never replace a file.
- `-j`, `--junk-paths` -- make no folders: every file straight into DIR.
- `-p`, `--stdout` -- write the members to stdout.
- `-q`, `--quiet` -- do not name each file.
- `-h`, `--help` -- the options.

## Description

Unpacks ARCHIVE into the current folder, or only the MEMBERs named: whole
names, a folder's name for all that is in it, or patterns -- quoted, so the
shell leaves them alone. `unzip photos` finds `photos.zip`.

    unzip -l photos.zip
    unzip photos.zip '*.jpg' -d Pictures

A file that exists already is asked about: `y` replaces it, `n` keeps it,
`A` replaces it and all after it, `N` keeps all. With no terminal to ask on
it is kept, and said; `-o` and `-n` answer beforehand.

Each file gets its date and, from an archive made on a Unix system, its
mode less the umask. Each is checked against its size and checksum; one
that is damaged, encrypted or packed with another method than deflate is
said, and the rest are unpacked. A name that would leave the folder is
refused.

Exit status: 0, or 1 when a member was missing, refused or damaged; 2 for a
usage error. See also [`zip`](zip.md).
