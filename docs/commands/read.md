# read

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    read [-r] [-p PROMPT] [NAME]...

## Description

Reads one line from fd 0 and cuts it at `$IFS` into the variables, the
last one taking what is left. With no name the whole line goes in
`$REPLY`. Status 1 at the end of the input.

    while read -r name size; do
        echo "$name is $size"
    done < list

A backslash covers the character after it and joins lines; `-r` takes it
as it is, which is nearly always what is wanted. `-p` prints a prompt
when a person is typing.

**`echo x | read v` sets nothing here**: every part of a pipeline runs in
a shell of its own (POSIX). Write `v=$(echo x)`, or `read v < file`.

## See also

`getopts`, `tosh`.
