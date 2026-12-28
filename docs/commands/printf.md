# printf

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    printf FORMAT [ARGUMENT]...

## Description

Prints its arguments by *FORMAT*, C's: `%s` text, `%d` a number, `%x`
hex, `%o` octal, `%u` unsigned, `%c` one character, `%f` `%e` `%g`
decimals, `%%` a percent. A width and a precision fit it to columns:
`%-10s`, `%5.2f`, `%05d`, or `%*d` to take the width from an argument.
`\n`, `\t`, `\\` and `\ooo` are read in the format; `%b` is `%s` with them
read in the argument.

**The format is used again while arguments are left**, so a list needs no
loop:

    printf '%s\n' *.txt              # one per line

A missing argument is empty, or 0. A number may be hex (`0x1f`), octal
(`017`) or a character's code (`"'A"`); anything else is reported, prints
0 and makes the status 1.

## See also

`echo`.
