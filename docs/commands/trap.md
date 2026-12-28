# trap

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    trap [ACTION SIGNAL...], trap - SIGNAL...

## Description

Runs *ACTION* when *SIGNAL* arrives, or when the shell ends for the
signal `EXIT` (0), however it ends:

    tmp=$(mktemp)
    trap 'rm -f "$tmp"' EXIT

An empty *ACTION* ignores the signal, here and in what is started; `-`
puts it back. Signals have their usual names (`INT`, `TERM`, `HUP`) or
numbers. With nothing, lists what is set.

It runs between commands: a program in front is waited for first, but
`wait` ends at once. A subshell starts with none of them. `KILL` cannot
be caught.

## See also

`kill`, `wait`.
