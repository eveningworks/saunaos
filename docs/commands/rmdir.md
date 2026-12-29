# rmdir

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    rmdir [OPTION]... DIRECTORY...

## Options

- `-p`, `--parents` -- remove each parent too, while it becomes empty: `rmdir -p a/b/c` removes `a/b/c`, `a/b` and `a`.
- `--ignore-fail-on-non-empty` -- say nothing of a folder left because it is not empty.
- `-v`, `--verbose` -- name each folder removed.
- `-h`, `--help` -- the options.

## Description

Removes each DIRECTORY, which must be empty -- `rm -r` is the command that
deletes contents, and keeping the two apart is the point. A file is
refused, and so is a path that ends in `.` or `..`. Every DIRECTORY
is attempted even after one fails; the exit status is then 1.
