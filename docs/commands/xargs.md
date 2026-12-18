# xargs

**a `/bin` program.**

**Category:** Processes and programs

## Synopsis

    xargs [OPTION]... [COMMAND [INITIAL-ARGUMENT]...]

## Options

- `-0`, `--null` -- items end with NUL, and nothing else is special (`find -print0`).
- `-d`, `--delimiter` DELIM -- items end with the character DELIM; `\n` for newline.
- `-n`, `--max-args` N -- at most N items per command.
- `-L`, `--max-lines` N -- the items of at most N input lines per command.
- `-I`, `--replace` STR -- one command per input line, with STR in the arguments replaced by it.
- `-r`, `--no-run-if-empty` -- run nothing when there is no input.
- `-t`, `--verbose` -- print each command on standard error before running it.
- `-s`, `--max-chars` N -- at most N bytes of arguments per command (default 128 KiB).
- `-P`, `--max-procs` N -- run up to N commands at once (0: as many as there are).
- `-a`, `--arg-file` FILE -- read the items from FILE; standard input is left alone.
- `-h`, `--help` -- the options.

## Description

Runs COMMAND (default `echo`) with the INITIAL-ARGUMENTs and then the items
read from standard input, as many times as it takes to use every item.

    find . -name '*.o' -print0 | xargs -0 rm
    ls | xargs -n 1 echo
    cat list.txt | xargs -I % cp % /tmp/backup/

Items are separated by blanks and newlines; quotes (`''`, `""`) and a
backslash keep a blank inside one. `-0` and `-d` take the input as it is.
A command gets as many items as fit in `-s` bytes, or `-n` of them, or the
items of `-L` lines. Its standard input is `/dev/null`: xargs is still
reading its own.

Exit status: 0; 123 when a command failed; 124 when one exited 255 (xargs
stops); 125 when one was killed; 126 when the command cannot run; 127 when
it is not found.
