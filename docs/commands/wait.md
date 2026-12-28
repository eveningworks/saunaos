# wait

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    wait [PID | %JOB]...

## Description

Waits for background jobs: the ones named, or all of them. Its status is
that of the last one named, 0 for all, 127 for one this shell did not
start.

    build a & a=$!
    build b & b=$!
    wait $a && wait $b && echo both

A signal with a `trap` ends the wait at once, with 128 + its number.

## See also

`jobs`, `trap`.
