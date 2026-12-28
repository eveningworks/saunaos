# source

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    source FILE, . FILE

## Description

Runs the commands of *FILE* in this shell, so what it sets stays --
`. FILE` is POSIX's name for it. A name with no `/` is looked for in
`$PATH`, then here. `return` in it ends it. A file that is not there ends
a script.

`tosh FILE` runs it in a shell of its own instead.

## See also

`eval`, `return`.
