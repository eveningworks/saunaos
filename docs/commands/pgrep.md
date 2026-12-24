# pgrep

**a `/bin` program.**

**Category:** Processes and programs

## Synopsis

    pgrep [OPTION]... PATTERN
    pgrep [OPTION]... -u USER

## Options

- `-x`, `--exact` -- PATTERN must match the whole name.
- `-i`, `--ignore-case` -- match in any case.
- `-u`, `--user` USER -- only USER's processes.
- `-l`, `--list-name` -- print each name after its pid.
- `-c`, `--count` -- print how many there are instead.
- `-d`, `--delimiter` STRING -- put STRING between the pids (default: a newline).
- `-h`, `--help` -- the options.

## Description

Prints the pid of every process whose name PATTERN, an extended regular
expression, matches anywhere. [`pkill`](pkill.md) signals the same ones.

    pgrep -l d$
    pgrep -x toywm
    strace -p $(pgrep -x netd)

Exit status: 0 when a process matched, 1 when none did, 2 for a usage error.
