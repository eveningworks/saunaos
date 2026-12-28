# diff

**a `/bin` program.**

**Category:** Text processing

## Synopsis

    diff [OPTION]... OLD NEW

## Options

- `-u`, `--unified`[=N] -- the unified form, with 3 lines of context, or N: what `patch` reads.
- `-U` N -- the unified form, with N lines of context.
- `-r`, `--recursive` -- compare the folders in the folders too.
- `-N`, `--new-file` -- take a file that is missing for an empty one.
- `-x`, `--exclude` GLOB -- in folders, pass over the names that match GLOB; may be repeated.
- `-q`, `--brief` -- say only which files differ.
- `-s`, `--report-identical-files` -- say which files are the same, too.
- `-b`, `--ignore-space-change` -- ignore how many blanks there are, and those at a line's end.
- `-w`, `--ignore-all-space` -- ignore blanks altogether.
- `-B`, `--ignore-blank-lines` -- ignore blank lines put in or taken out.
- `-i`, `--ignore-case` -- take capitals and small letters for the same.
- `-a`, `--text` -- compare binary files as if they were text.
- `-p`, `--show-c-function` -- name the function each change is in; the unified form.
- `--label` TEXT -- in the unified form, TEXT for a file's name and time; twice for both.
- `--color`[=WHEN] -- `never`, `always`, or `auto` (the default: colour on a terminal).
- `-h`, `--help` -- the options.

## Description

Shows the lines that differ between two files, or between the files two
folders have by the same name. Of a file and a folder, the folder's file of
that name is meant; `-` is standard input.

    diff old.conf new.conf              # what changed
    diff -u main.c.orig main.c          # the same, with the lines around it
    diff -ruN old/ new/ > my.patch      # two folders, for patch
    diff -rq photos/ /media/usb/photos  # only the names

In the plain form each change starts with where it is in the two files and
what it is: `3d2` (line 3 was taken out), `10c9` (line 10 became line 9),
`18a18` (a line was added after 18). `<` marks OLD's lines and `>` NEW's.

In the unified form a line that was taken out starts with `-`, one that was
put in with `+`, and the lines around them with a blank. `@@ -7,3 +7,4 @@`
is 3 lines of OLD from line 7, and the 4 of NEW they became.

On a terminal, what was taken out is red and what was put in green; into a
file or a pipe the text is plain.

A file with a NUL byte is binary: it is only said that two such files differ.
Devices in a folder are not read.

**Exit status**: 0 when they are the same, 1 when they differ, 2 on an error.

## Traps

**The order matters**: OLD first. Swapped, the patch undoes the change.

**`-p` alone gives the unified form.** GNU's gives an older one, which this
`diff` and `patch` do not have (`-c`, `-e`).

**Several answers can be right.** Among equal lines -- a brace added among
braces -- another `diff` may name another of them. Either makes OLD into NEW.

## See also

`patch`, `cmp`, `sort`, `uniq`.
