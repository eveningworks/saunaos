# set

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    set [-aCefnuvx] [-o NAME] [--] [ARGUMENT]...

## Description

With arguments, replaces `$1`, `$2`... with them. With options, changes
how the shell runs. With neither, lists every variable.

- `-e` -- end the script when a command fails. Not where the failure is
  an answer: in an `if`, before `&&` or `||`, after `!`.
- `-u` -- using a variable that is not set is an error.
- `-x` -- print each command on fd 2 before it runs, after `$PS4`.
- `-f` -- leave `*`, `?` and `[` alone.
- `-C` -- `>` refuses a file that is there; `>|` writes it anyway.
- `-a` -- export every variable set from now on.
- `-n` -- read the commands and run none: checks a script's syntax.
- `-v` -- print the lines as they are read.
- `-o` *NAME* -- one of them by its long name (`errexit`, `nounset`,
  `xtrace`, `noglob`, `noclobber`, `allexport`, `noexec`, `verbose`);
  alone, lists them.

`+` in place of `-` turns one off. `set --` empties the arguments. The
same letters work on the command line: `tosh -eu script`.

## See also

`shift`, `unset`.
