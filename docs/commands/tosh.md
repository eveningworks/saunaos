# tosh

**a `/bin` program.**

**Category:** Shell scripts

## Synopsis

    tosh [-eux...] [FILE [ARGUMENT...]]
    tosh [-eux...] -c COMMANDS [NAME [ARGUMENT...]]
    tosh -s [ARGUMENT...]

## Options

- `-c` -- run *COMMANDS* and exit. *NAME* and what follows are `$0`, `$1`...
  One plain word takes them as its arguments: `tosh -c ls /bin`.
- `-s` -- read the commands from standard input.
- `-e`, `-u`, `-x`, `-f`, `-n`, `-v`, `-a`, `-C` -- `set`'s options.
- `-i`, `-l` -- accepted; a shell on a terminal is interactive.
- `-h`, `--help` -- show the usage.

## Description

The SaunaOS shell: the prompt in the Terminal, and what runs a script.
`help` at its prompt has the everyday part on one screen; this page is
the language, which is POSIX's `sh` with `local`. A script written for
`dash` or `sh` runs the same here.

A file with no `#!` line runs in tosh, and so does one that starts
`#!/bin/tosh`. **`#!/bin/sh` is `dash`** (`dash.md`). A script must be
executable to run by name; `tosh FILE` needs only to read it.

## Variables

`X=1` sets one for this shell; `export X` also passes it to the programs
started from then on; `X=1 cmd` sets it for that command alone. No spaces
around the `=`.

- `$X`, `${X}` -- its value. **`"$X"` in quotes is one word whatever it
  holds**; bare, it is cut at spaces and `*` in it matches files.
- `${X:-text}` *text* when X is empty or not set, `${X:=text}` sets it too,
  `${X:?message}` ends the script, `${X:+text}` *text* when it is set. Without
  the `:`, only not being set counts.
- `${#X}` -- its length in characters.
- `${X%pattern}` `${X%%pattern}` -- without the shortest, or longest, match at
  the end; `#` and `##` at the start: `${f##*/}` is a path's last part.
- `$1`... `${10}` the arguments, `$#` how many, `"$@"` all of them each its own
  word, `$0` the script. `shift` and `set --` change them.
- `$?` the last status, `$$` this shell, `$!` the last background job, `$-`
  the options, `$LINENO`, `$PPID`, `$PWD`.

`$(cmd)` is what *cmd* prints, less its last newlines (`` `cmd` `` too), and
`$((expr))` whole-number arithmetic with C's operators: `$((n * 2 + 1))`.

## Commands

    if [ -f "$1" ]; then cat "$1"; elif ...; then ...; else echo none; fi
    for f in *.c; do echo "$f"; done
    while read -r line; do echo "$line"; done < file
    until ping -c 1 host; do sleep 1; done
    case $x in *.c|*.h) echo source ;; *) echo other ;; esac
    { a; b; } > file            # together, in this shell
    (cd /tmp; ls)               # in a copy: the folder stays

A condition is any command; status 0 is true. `a && b`, `a || b`, `! a`,
`a | b`, `a &` and `a; b` join them. A pipeline's status is its last
command's, and each of its parts runs in a shell of its own.

A function is a command of your own, with `$1`... its arguments:

    backup() {
        local to=/home/user/backup
        cp -a "$1" "$to" || return 1
    }

## Redirection

`<` `>` `>>` with a file, `2>` for errors, `2>&1` to send them where the
output goes, `>|` past `set -C`, `<>` both ways, `n>&-` closes. Any
descriptor 0 to 9. After a loop or a `{ }` it holds for all of it.

    cat <<END                   # the lines up to END, with $X expanded
    Dear $name
    END

`<<'END'` expands nothing, `<<-END` drops leading tabs. `/dev/stdin`,
`/dev/stdout`, `/dev/stderr` and `/dev/fd/N` are the command's own.

## Errors

An unknown command is 127, one that will not run 126, a syntax error 2, one
killed by a signal 128 and its number. **A script goes on after a failure**
unless `set -e` says not to. A syntax error, a failed `${X:?}`, a read-only
variable or a misused special builtin ends it. Functions may call
themselves some two thousand deep.

## At a prompt

An unfinished command -- an open quote, an `if` with no `fi` -- asks for the
rest with `> `; Ctrl-C drops it. `~/.toshrc` runs at the start. Aliases,
history, Tab and job control: `help`.

## Where it differs from dash

Like bash: `echo` reads escapes only with `-e`, a failed `cd` is 1 and `cd ""`
fails, and `$OPTARG` is unset for an option with no value. Not in either: arrays, `[[`,
`function`, `<<<` are bash's own.

## See also

`dash`, `test`, `read`, `printf`, `set`, `trap`.
