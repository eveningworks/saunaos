# true

**a `/bin` program.**

**Category:** Processes and programs

## Synopsis

    true [<anything>...]

## Description

Exits 0 and does nothing else: the command a script uses where it needs
one that always succeeds -- `while true; do ...; done`, `cmd || true` to
ignore a failure.

**Every argument is ignored, `--help` included.** POSIX's `true` takes no
options, and a script may pass it anything, so it has no option table and
no help of its own (as `echo` has none). BSD's `true` does the same; GNU's
prints help only when `--help` is its one argument.

`dash` has `true` built in, so a script it runs never starts this program;
`tosh`, the interactive shell, has no built-in and runs it. `false` is its
opposite.
