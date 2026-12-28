# test

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    test EXPRESSION, [ EXPRESSION ]

## Description

Status 0 when *EXPRESSION* holds, 1 when it does not, 2 when it is not
one. **`[` is a command**: it wants a space on both sides, and its `]`.

Files: `-e` there, `-f` a plain file, `-d` a folder, `-s` not empty, `-r`
`-w` `-x` may be read, written, run, `-p` a pipe, `-S` a socket, `-b` `-c` a
device, `-h` a link, `-O` `-G` mine, `-u` `-g` `-k` those mode bits,
`-t` *N* descriptor *N* is a terminal. `A -nt B` and `A -ot B` compare
their dates, `A -ef B` asks whether they are one file.

Text: `A = B`, `A != B`, `A < B`, `A > B` (quote those two), `-n A` not
empty, `-z A` empty. Numbers: `-eq -ne -lt -le -gt -ge`.

Together: `! X`, `X -a Y`, `X -o Y`, `\( X \)` -- though `[ X ] && [ Y ]`
reads better.

    if [ -f "$1" ] && [ "$n" -gt 3 ]; then ...

**Quote a variable that may be empty**: `[ $x = a ]` with an empty `$x` is
`[ = a ]`.

## See also

`tosh` for `if` and `case`, which matches patterns.
