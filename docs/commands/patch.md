# patch

**a `/bin` program.**

**Category:** Text processing

## Synopsis

    patch [OPTION]... [FILE [PATCH]]

## Options

- `-p`, `--strip` N -- leave out the first N folders of each name: 1 for git's `a/` and `b/`.
- `-i`, `--input` FILE -- read the patch from FILE, not standard input.
- `-d`, `--directory` DIR -- go to DIR first.
- `-R`, `--reverse` -- take the changes out again.
- `--dry-run` -- say what would happen, and change nothing.
- `-b`, `--backup` -- keep each file as it was, as `FILE.orig`.
- `--no-backup-if-mismatch` -- without `-b`, keep no `FILE.orig` when a hunk did not fit exactly.
- `-F`, `--fuzz` N -- at most N unchanged lines at a hunk's ends may differ (2).
- `-N`, `--forward` -- pass over a patch that is in already (what it does anyway).
- `-f`, `--force` -- do not look whether the patch is in already.
- `-E`, `--remove-empty-files` -- remove a file the patch leaves empty.
- `-s`, `--quiet`, `--silent` -- say only what went wrong.
- `-u`, `--unified` -- the patch is in the unified form (always so).
- `-h`, `--help` -- the options.

## Description

Makes the changes that `diff -u` or git has written down, in FILE or in the
files the patch names.

    cd project
    patch -p1 --dry-run < ../fix.patch    # would it go in?
    patch -p1 < ../fix.patch              # put it in
    patch -R -p1 < ../fix.patch           # and out again
    patch notes.txt notes.patch           # one file, whatever the patch calls it

**`-p1` is what most patches want.** Git and `diff -ru old new` write a folder
before each name (`a/src/main.c`), and `-p1` leaves it out. Without `-p` only
the last part of the name counts: `main.c`, in this folder.

A patch is made of **hunks**, each a few lines of the file with its change.
When the file has moved on since, each hunk is looked for near its place, and
then again without its outermost lines (the *fuzz*); what was found where is
said. One that fits nowhere is saved in `FILE.rej`, and the rest still go in.
A file that did not match exactly is kept as `FILE.orig`.

New files are made, with their folders; files the patch empties are removed,
with folders that leaves empty. Git's renames, copies and modes are followed.
What a mail has around the patch is passed over.

**Nothing is half done.** The whole patch is read before the first file is
changed, so a broken one changes nothing, and each file is written anew beside
the old one and then put in its place.

**It never stops to ask.** A patch that is in already is passed over and said,
and so is a file that cannot be found.

**A name that leads out of the folder is not followed**: one that starts with
`/`, or has `..` in it.

**Exit status**: 0 when all of it went in, 1 when some did not, 2 on an error.

## Traps

**`can't find file to patch`** is nearly always the `-p`. Look at the names it
shows: with `a/src/main.c`, use `-p1` from the folder that has `src`.

**Only the unified form is read.** A diff made without `-u` names no lines
around its changes; make it again with `diff -u`.

**A binary file or a symbolic link in a git patch is passed over**; it is said,
and the status is 1.

**With `-d DIR`, `-i FILE` is looked for in DIR.** `patch -d DIR < FILE` is not.

## See also

`diff`, `cmp`, `sed`.
