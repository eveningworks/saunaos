# tr

**a `/bin` program.**

**Category:** Text processing

## Synopsis

    tr [OPTION]... SET1 [SET2]

## Options

- `-c`, `--complement` -- use every character NOT in SET1.
- `-C` -- the same as `-c`.
- `-d`, `--delete` -- delete the characters in SET1.
- `-s`, `--squeeze-repeats` -- replace a run of one character of the last SET with one.
- `-t`, `--truncate-set1` -- first cut SET1 to SET2's length.
- `-h`, `--help` -- the options.

## Description

Copies standard input to standard output, translating SET1's characters to
SET2's, deleting them (`-d`) or squeezing runs of them (`-s`).

    tr a-z A-Z
    tr -d '\r' < dos.txt
    tr -s ' '
    tr -c '[:alnum:]' '\n'                # one word per line
    tr '[:lower:]' '[:upper:]'           # äiti -> ÄITI

A SET is characters, `a-z` ranges, escapes (`\n`, `\t`, `\\`, `\NNN` in
octal) and the classes `[:alpha:]` `[:digit:]` `[:alnum:]` `[:lower:]`
`[:upper:]` `[:space:]` `[:blank:]` `[:punct:]` `[:print:]` `[:graph:]`
`[:cntrl:]` `[:xdigit:]`. In SET2, `[c*N]` is `c` N times and `[c*]`
repeats `c` to SET1's length; a short SET2 is padded with its last
character.

Characters are UTF-8 CODE POINTS, not bytes (GNU tr's are bytes): `tr äö
ao` maps two letters. `[:lower:]` and `[:upper:]` pair the Latin, Greek
and Cyrillic letters the keyboard layouts type; the other classes are
ASCII, plus those letters in `[:alpha:]` and `[:alnum:]`. A byte that is
not valid UTF-8 passes through unchanged, and `\NNN` above `\177` names
such a byte.
