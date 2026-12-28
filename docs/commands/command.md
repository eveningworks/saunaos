# command

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    command [-p] NAME [ARGUMENT]..., command -v NAME, command -V NAME

## Description

Runs *NAME* past any function of that name, so a function can wrap the
command it is named after:

    ls() { command ls -l "$@"; }

A special builtin's error (`command . missing`) does not end the script.

- `-v` -- print what *NAME* would run: a path, a builtin's or function's
  own name, or an alias. Status 127 and nothing printed when there is
  none, which is how a script asks: `command -v gcc >/dev/null || exit`.
- `-V` -- the same as a sentence.
- `-p` -- accepted; every program here is in one of the fixed folders.

## See also

`type`, `which`.
