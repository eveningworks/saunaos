# find

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    find [PATH]... [EXPRESSION]

## Options

- `-h`, `--help` -- the help page (only as the first argument; everything else is the EXPRESSION).
- `-h`, `--help` -- the options.

## Description

Walks each PATH (default: the current folder) and acts on every file the
EXPRESSION holds true for -- prints it, unless the expression has an
action of its own.

    find . -name '*.c'
    find /tmp -type f -mtime +7 -delete
    find . -name '*.o' -o -name '*.tmp'
    find . -name .git -prune -o -type f -print
    find . -type f -print0 | xargs -0 wc -l
    find . -name '*.log' -exec gzip {} +

Tests:

- `-name PAT`, `-iname PAT` -- the file's name matches the shell pattern PAT (`-iname`: either case).
- `-path PAT`, `-ipath PAT` -- the whole path matches PAT; `*` matches `/` too.
- `-type f|d|c` -- a file, a folder or a device; letters may be joined with `,`.
- `-empty` -- an empty file, or a folder with nothing in it.
- `-size [+-]N[ckMG]` -- N units in size, rounded up: bytes, KiB, MiB, GiB; without a unit, 512-byte blocks.
- `-mtime [+-]N`, `-mmin [+-]N` -- changed N whole days, or minutes, ago.
- `-newer FILE` -- changed more recently than FILE.
- `-true`, `-false`.

`+N` is more than N, `-N` less than N, `N` exactly N.

Operators, tightest first: `( EXPR )`; `! EXPR` (`-not`); `EXPR -a EXPR`
(`-and`, or nothing between them); `EXPR -o EXPR` (`-or`). An `-o`'s right
side runs only when its left was false.

Actions:

- `-print`, `-print0` -- the path and a newline, or a NUL.
- `-exec CMD ARG... ;` -- run CMD for each file, every `{}` replaced by its path; true when CMD exits 0. Quote the `;` from the shell.
- `-exec CMD ARG... {} +` -- run CMD with as many paths as fit, once at the end of each batch; always true.
- `-delete` -- remove the file or (empty) folder; implies `-depth`.
- `-prune` -- do not walk into this folder.
- `-quit` -- stop at once.

Options, true wherever they stand: `-maxdepth N` and `-mindepth N` (levels
below a PATH, which is level 0) and `-depth` (a folder after its contents).

A folder is read whole before its entries are acted on, as GNU find's fts
does, so `-delete` and `-exec rm` cannot make the walk skip a file. A
symbolic link cannot be told from what it points at here (`lstat()` is
`stat()`), so `-type l` matches nothing and a link to a folder is walked
into. Folders more than 48 levels down are not walked into, and said so.
Exit status: 0, or 1 when anything went wrong.
