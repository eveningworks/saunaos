# pkill

**a `/bin` program.**

**Category:** Processes and programs

## Synopsis

    pkill [-SIGNAL] [OPTION]... PATTERN
    pkill [-SIGNAL] [OPTION]... -u USER

## Options

- `--signal` SIGNAL -- send SIGNAL (`TERM`, `KILL`, `9`...) instead of `TERM`; `-SIGNAL` too.
- `-x`, `--exact` -- PATTERN must match the whole name.
- `-i`, `--ignore-case` -- match in any case.
- `-u`, `--user` USER -- only USER's processes.
- `-e`, `--echo` -- say which processes were signalled.
- `-c`, `--count` -- print how many matched.
- `-h`, `--help` -- the options.

## Description

Sends a signal to every process whose name PATTERN matches: an extended
regular expression, found **anywhere** in the name. `pgrep -l` with the same
options shows what it would hit ([`pgrep`](pgrep.md)); look first.

    pgrep -l note
    pkill -e note
    pkill -9 -x spin_test

With neither a PATTERN nor `-u` it is refused rather than matching
everything. Exit status: 0 when a process was signalled, 1 when none was, 2
for a usage error.
