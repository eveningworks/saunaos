# exec

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    exec [COMMAND [ARGUMENT]...]

## Description

Becomes *COMMAND*: the program takes this shell's place and pid, and
nothing after it runs.

**With no command its redirections stay**, for the rest of the script:

    exec > build.log 2>&1        # all output from here on
    exec 3< list                 # open a file as descriptor 3
    read first <&3
    exec 3<&-                    # and close it

Descriptors 0 to 9 can be used. A command that is not found ends a
script with status 127; at a prompt the shell stays.

## See also

`tosh` for redirection.
