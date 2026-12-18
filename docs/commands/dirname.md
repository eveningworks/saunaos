# dirname

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    dirname [OPTION] NAME...

## Options

- `-z`, `--zero` -- end each answer with NUL, not newline.
- `-h`, `--help` -- the options.

## Description

Prints each NAME without its last component -- the folder it is in:

    dirname /usr/share/doc/top.md            # /usr/share/doc
    dirname top.md                           # .

A name with no slash is `.`, `/` stays `/`, and trailing slashes are not a
component.
