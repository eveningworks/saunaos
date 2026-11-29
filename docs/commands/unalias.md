# unalias

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Processes and programs

## Synopsis

    unalias -a | NAME...

## Description

Removes each named alias, or every one with `-a`. A name that is not an
alias is reported, and the status is then 1; with no arguments at all
the status is 2.

## See also

`alias`.
