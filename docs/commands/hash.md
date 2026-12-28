# hash

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    hash [-r] [NAME]...

## Description

Status 1, with a message, when one of the names is not a program. Other
shells remember where programs are and `hash -r` forgets it; tosh looks
each time, so `-r` has nothing to do and is accepted.

## See also

`type`, `which`.
