# basename

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    basename NAME [SUFFIX]
    basename OPTION... NAME...

## Options

- `-a`, `--multiple` -- take every operand as a NAME.
- `-s`, `--suffix` SUFFIX -- remove SUFFIX too; implies `-a`.
- `-z`, `--zero` -- end each answer with NUL, not newline.
- `-h`, `--help` -- the options.

## Description

Prints NAME without the folders before it, and without SUFFIX if it ends
with it:

    basename /usr/share/doc/top.md .md       # top
    basename -s .c a.c src/b.c               # a, b

POSIX's rules: trailing slashes are not part of the name, `/` stays `/`,
and a SUFFIX equal to the whole name is not removed.
