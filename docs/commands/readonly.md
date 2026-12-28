# readonly

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    readonly [-p] [NAME[=VALUE]]...

## Description

Makes a variable one that cannot change or be unset for as long as the
shell lives. Trying ends a script. With no name, lists them.

## See also

`export`, `local`.
