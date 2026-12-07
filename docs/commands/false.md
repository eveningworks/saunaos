# false

**a `/bin` program.**

**Category:** Processes and programs

## Synopsis

    false [<anything>...]

## Description

Exits 1 and does nothing else: the command a script uses where it needs
one that always fails -- `until false; do ...; done`, or a stand-in for a
command that should fail.

**Every argument is ignored, `--help` included.** POSIX's `false` takes no
options, and a script may pass it anything, so it has no option table and
no help of its own (as `echo` has none). BSD's `false` does the same; GNU's
prints help only when `--help` is its one argument.

`dash` has `false` built in, so a script it runs never starts this program;
`tosh`, the interactive shell, has no built-in and runs it. `true` is its
opposite.
