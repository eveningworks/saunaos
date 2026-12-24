# tar

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    tar -c [OPTION]... [-f ARCHIVE] FILE...
    tar -x [OPTION]... [-f ARCHIVE] [FILE]...
    tar -t [OPTION]... [-f ARCHIVE] [FILE]...

## Options

- `-c`, `--create` -- make an archive of the FILEs.
- `-x`, `--extract` -- unpack the archive, or the FILEs named.
- `-t`, `--list` -- list the archive, or the FILEs named.
- `-f`, `--file` ARCHIVE -- the archive; `-` or none is stdin or stdout.
- `-z`, `--gzip` -- make it a `.tar.gz`. One that is read is recognised by its bytes.
- `-a`, `--auto-compress` -- `-z` when ARCHIVE ends in `.gz` or `.tgz`.
- `-v`, `--verbose` -- name each file; with `-t`, its mode, owner, size and date too.
- `-C`, `--directory` DIR -- take the files from DIR, or unpack into it. Once, for all the FILEs.
- `--exclude` PATTERN -- leave out names that match; may be repeated.
- `-k`, `--keep-old-files` -- do not replace a file that exists.
- `-O`, `--to-stdout` -- write the files to stdout.
- `--strip-components` N -- drop the first N parts of each name.
- `-h`, `--help` -- the options.

## Description

Keeps files and folders in one file, with their dates and permissions,
and gives them back. The old spelling without a dash works too:

    tar czf notes.tar.gz notes
    tar tvf notes.tar.gz
    tar xf notes.tar.gz -C /tmp
    tar xf src.tgz --strip-components=1 --exclude '*.o'
    wget -O - http://host/src.tar.gz | tar x

A FILE that is a folder takes everything in it, when making, listing and
unpacking alike. A PATTERN is matched against a whole name and against
its end from any `/`; a folder that matches is left out with all it holds.

**Unpacking replaces a file that exists** (`-k` keeps it), and gives each
its date and its mode less the umask. The files belong to whoever
unpacks: the owners in an archive are listed and not applied, and
set-user-ID bits are dropped. A folder that was there already keeps its
own mode and date.

**Names stay inside the folder.** A leading `/` or `../` is dropped when
an archive is made, and a leading `/` when one is unpacked; a member with
`..` in its name is refused. A hard link is made one, or a copy where the
volume has none; a symbolic link, a device or a FIFO is named and
skipped, since SaunaOS has none to make.

The archive is written beside ARCHIVE, as `ARCHIVE.part`, and renamed when
it is whole, so Ctrl+C, a full disk or names that are all mistyped leave
an old ARCHIVE as it was. A device is left out, and said. A `.tar.gz` is held
in memory while it is read, packed: past 512 MB it is refused.

Exit status: 0, or 1 when something was skipped, missing or failed; 2 for
a usage error. See also [`gzip`](gzip.md) and [`zip`](zip.md).
