# export

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Processes and programs

## Synopsis

    export [-p] [NAME=value | NAME]...

## Description

Passes a variable to every program started from now on, and with a value
sets it too. With no arguments, or `-p`, lists the exported ones, sorted,
as `export NAME='value'` -- quoted so a line can be typed back in.

`NAME=value` is expanded as ONE word: `export DIR=$HOME/My Files` is
still one value with a space in it, not two arguments, as in POSIX's
declaration utilities.

A name is letters, digits and `_`, not starting with a digit. A bad one
is reported and the status is then 1; in a script it ends it.

## Two kinds of variable

`X=1` alone stays in the shell: a script's counters are nobody else's
business. `export X`, before or after, is what lets programs see it, and
a later `X=2` reaches them too. Everything the shell was started with is
exported already.

`NAME=value cmd` passes it to that one command and puts the old value
back afterwards.

## Examples

    export EDITOR=/bin/edit
    export GREETING='hello there'
    echo $GREETING            # hello there
    LANG=C ls                 # LANG only for this ls

## See also

`unset` to remove one, `env` to see what a program receives, and
`~/.toshrc` (`help`) for exports set at every start.
