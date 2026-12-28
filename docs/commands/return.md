# return

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    return [N]

## Description

Leaves a function, or a file being read by `source`, with status *N* --
the last command's when left out. In a script outside both it ends the
script.

## See also

`exit`, `tosh` for functions.
