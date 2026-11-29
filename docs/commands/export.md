# export

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Processes and programs

## Synopsis

    export [-p] [NAME=value | NAME]...

## Description

Sets a variable, both for this shell (`$NAME`, `${NAME}`) and for every
program it starts afterwards. With no arguments, or `-p`, lists every
variable, sorted, as `export NAME='value'` -- quoted so a line can be
typed back in.

`NAME=value` is expanded as ONE word: `export DIR=$HOME/My Files` is
still one value with a space in it, not two arguments, as in POSIX's
declaration utilities. `export NAME` alone does nothing, since every
variable is exported already (below).

A name is letters, digits and `_`, not starting with a digit. A bad one
is reported and skipped, and the status is then 1.

## Every variable is exported

tosh's variables ARE its environment. A bare `NAME=value` sets one just
as `export` does, and a program started after it sees it. POSIX keeps
unexported shell variables apart so a script's scratch values stay out
of its children; tosh runs no scripts (`system.shell`, `/bin/dash`,
does), so the second kind would only make `X=1; env` surprising.

`NAME=value cmd` sets it for that one command and puts the old value
back afterwards.

## Examples

    export EDITOR=/bin/edit
    export GREETING='hello there'
    echo $GREETING            # hello there
    LANG=C ls                 # LANG only for this ls

## See also

`unset` to remove one, `env` to see what a program receives, and
`~/.toshrc` (`help`) for exports set at every start.
