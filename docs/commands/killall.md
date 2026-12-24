# killall

**a `/bin` program.**

**Category:** Processes and programs

## Synopsis

    killall [-SIGNAL] [OPTION]... NAME...

## Options

- `-s`, `--signal` SIGNAL -- send SIGNAL (`TERM`, `KILL`, `9`...) instead of `TERM`; `-SIGNAL` too.
- `-I`, `--ignore-case` -- names match in any case.
- `-i`, `--interactive` -- ask before each process.
- `-u`, `--user` USER -- only USER's processes.
- `-q`, `--quiet` -- say nothing when no process has the name.
- `-v`, `--verbose` -- say which processes were signalled.
- `-h`, `--help` -- the options.

## Description

Sends a signal to every process called NAME -- the **whole** name, so a
short one never reaches a process you did not mean. [`pkill`](pkill.md)
takes part of a name; [`kill`](kill.md) takes a pid and lists the signals.

    killall notepad
    killall -9 -v spin_test
    killall -i -u user tosh

A path is taken as its last part: `/bin/tosh` is `tosh`. The kernel keeps 23
characters of a name, and a longer NAME is compared as far as that goes.
Threads and the kernel's own (`[vt]`) are never signalled.

Exit status: 0 when each NAME had a process and all were signalled, else 1;
2 for a usage error.
