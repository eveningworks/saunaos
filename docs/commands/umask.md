# umask

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    umask [-S] [MASK]

## Description

Shows the permissions a new file does not get, or sets them for this
shell and what it starts. A mask is octal, what is taken away -- with 022
group and others cannot write -- or symbolic, what is left: `u=rwx,g=rx,o=`,
or a change, `g-w,o-rwx`. `-S` shows it that way.

## See also

`chmod`.
