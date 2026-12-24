# watch

**a `/bin` program.**

**Category:** Processes and programs

## Synopsis

    watch [OPTION]... COMMAND [ARGUMENT]...

## Options

- `-n`, `--interval` SECONDS -- wait SECONDS between runs (default 2; at least 0.1).
- `-d`, `--differences` -- mark what changed since the last run.
- `-t`, `--no-title` -- leave out the two lines at the top.
- `-e`, `--errexit` -- stop when COMMAND fails, and exit as it did.
- `-g`, `--chgexit` -- stop when the output changes.
- `-h`, `--help` -- the options.

## Description

Runs COMMAND again and again and shows what it prints, one screen of it.
`q` or Ctrl-C ends it.

    watch df
    watch -n 0.5 -d 'ps | head'
    watch -g ls /media

COMMAND goes to the shell, so quote a line that has a pipe in it. The time
between runs counts from the start of one to the start of the next. Its
output is a pipe and not the terminal, so it is shown without colours.
