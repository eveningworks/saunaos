# cd

**a shell builtin.**

**Category:** Files and the filesystem

## Synopsis

    cd [dir | -]

## Description

Changes the current folder. In `tosh`, `cd` alone goes to `$HOME` and `cd -`
back to the last folder, which it prints; `$PWD` and `$OLDPWD` hold the
two. An empty name is refused, so `cd "$dir"` with nothing in it stays
where it is. The kernel shell has no `$HOME`, and `cd` alone goes to `/` there.

`..` and `.` are resolved by the kernel, so they mean the same thing
everywhere.

## See also

`pwd`.
