# unset

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Processes and programs

## Synopsis

    unset [-v] NAME...

## Description

Removes each variable from this shell and from what it starts
afterwards; `$NAME` is then empty. A name that was not set is not an
error (POSIX). `-v` is accepted and changes nothing. `-f` is refused,
since tosh has no functions.

Status 0, or 1 when a name was not valid (letters, digits and `_`, not
starting with a digit).

## See also

`export`, which sets one.
