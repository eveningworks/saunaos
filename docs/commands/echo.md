# echo

**a `/bin` program.**

**Category:** Appearance and the console

## Synopsis

    echo [-neE] [text...]

## Options

- `-n` -- no newline at the end.
- `-e` -- read backslash escapes: `\n`, `\t`, `\\`, `\0NNN` octal, `\xHH` hex,
  `\e` escape, and `\c`, which ends the output there.
- `-E` -- do not, which is the default.

## Description

Prints its arguments separated by single spaces.

**A backslash is a backslash unless `-e` says otherwise**, bash's rule, so
`echo C:\new` prints what was typed. dash's `echo` reads them always, and
POSIX allows both: a script that must print the same everywhere uses
`printf`. Only leading options count, `-ne` among them; any other word
is text.

It does not collapse whitespace: `argv` arrives already split, so
`echo  a   b` prints `a b`, which is what every Unix echo does. `tosh`
has it built in, the same code.
