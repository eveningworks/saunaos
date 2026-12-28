# getopts

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    getopts OPTIONS NAME [ARGUMENT]...

## Description

Reads the next option from a script's arguments into *NAME*: status 0
while there is one, so it is a loop's condition. In *OPTIONS* a letter
followed by `:` takes a value, which is put in `$OPTARG`. `$OPTIND` is
the argument to look at next.

    while getopts vo: opt; do
        case $opt in
            v) verbose=1 ;;
            o) out=$OPTARG ;;
            *) exit 2 ;;
        esac
    done
    shift $((OPTIND - 1))

`-vo file` and `-ofile` both work, and `--` ends the options. An unknown
one is reported and *NAME* is `?`; with a `:` first in *OPTIONS* it is
not reported, `$OPTARG` is the letter, and a missing value gives `:`.
Set `OPTIND=1` to read another list.

## See also

`shift`, `set`.
