# which

**a `/bin` program.**

**Category:** Processes and programs

## Synopsis

    which [OPTION]... COMMAND...

## Options

- `-a`, `--all` -- print every match on the search list, not only the first.
- `-s`, `--silent` -- print nothing; only the exit status says.
- `-h`, `--help` -- the options.

## Description

Prints the path of the program each COMMAND runs:

    which ls            # /bin/ls

It asks the shell's own lookup (`base/upath.h`, the search list `/bin`,
`/usr/bin`, `/tests`), so the answer is the file the shell would start. A
shell builtin such as `cd` is not a file and is not found. Exit status: 0
when every COMMAND was found, 1 when one was not.
