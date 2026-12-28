# eval

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    eval [TEXT]...

## Description

Joins its arguments with spaces and runs the result as commands in this
shell, so what they hold is expanded a second time:

    name=HOME
    eval "echo \$$name"      # what $HOME holds

Its status is the last command's, 0 when there was none. A syntax error
in *TEXT* ends a script. **Text from outside -- a file, a person -- is a
program once `eval` has it**: quote it with `printf`, or do not use it.

## See also

`source`.
