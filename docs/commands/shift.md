# shift

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    shift [N]

## Description

Drops `$1` and moves the rest down, or drops the first *N*. More than
there are ends a script.

    while [ $# -gt 0 ]; do
        echo "$1"
        shift
    done

## See also

`set`, `getopts`.
