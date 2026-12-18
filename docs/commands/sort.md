# sort

**a `/bin` program.**

**Category:** Text processing

## Synopsis

    sort [OPTION]... [FILE]...

## Options

- `-n`, `--numeric-sort` -- compare by the number a key starts with (`-3 < 2.5 < 10`); text that is no number counts as 0.
- `-h`, `--human-numeric-sort` -- compare numbers with a unit: `512 < 2K < 1M < 1G`.
- `-f`, `--ignore-case` -- fold lower case to upper case (ASCII).
- `-b`, `--ignore-leading-blanks` -- skip blanks at the start of each key.
- `-r`, `--reverse` -- reverse the order.
- `-k`, `--key` KEYDEF -- sort by a key, `F[.C][OPTS][,F[.C][OPTS]]`; may be given more than once, and the keys compare in the order given.
- `-t`, `--field-separator` SEP -- fields are separated by SEP (one character; `\t` for a tab), not by blanks.
- `-u`, `--unique` -- print only the first of lines whose keys compare equal.
- `-s`, `--stable` -- keep lines whose keys are equal in input order, instead of breaking the tie on the whole line.
- `-c`, `--check` -- only check that the input is sorted; report the first line out of order and exit 1.
- `-o`, `--output` FILE -- write to FILE, which may be one of the inputs (`sort -o list list`).
- `-z`, `--zero-terminated` -- lines end with NUL, not newline.
- `-h`, `--help` -- the options.

## Description

Writes the lines of each FILE, or of standard input, in order. With no
FILE, or when FILE is `-`, reads standard input.

    sort names.txt
    du -d 1 /usr | sort -n
    sort -t : -k3,3n /etc/passwd        # by user id
    sort -k2,2 -k1,1n scores.txt        # by the second field, then the first as a number

A KEYDEF names a start field F and character C, and an optional end: the
line's end when absent; a field's end when C is 0 or absent. Fields are
counted from 1 and split at `-t`'s character, or without `-t` at each
change from blank to non-blank -- so a field starts with its leading
blanks, which `-b` skips. OPTS are any of `b f h n r`; a key that names
any of them uses only its own, not the global ones.

Lines compare in BYTE order, as GNU sort does with `LC_ALL=C`: UTF-8 sorts
by code point, so `Ä` comes after `Z`. Equal keys are broken by the whole
line unless `-s` or `-u` is given.

The whole input is held in memory and merge-sorted, so the sort is stable
and a sorted input costs one pass. Exit status: 0; 1 when `-c` finds
disorder; 2 on an error.
