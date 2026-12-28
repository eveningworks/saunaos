# break

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    break [N]

## Description

Leaves the loop it is in -- `for`, `while` or `until` -- or, with *N*, that
many of them, from the inside out. More than there are leaves them all.
Outside a loop it does nothing.

    for f in *.log; do
        [ -s "$f" ] && break        # the first that is not empty
    done

## See also

`continue`, and `tosh` for the loops.
