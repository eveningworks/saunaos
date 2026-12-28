# ulimit

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    ulimit [-aHS] [-cdfnstv [LIMIT]]

## Description

Shows a limit on what this shell starts, or sets it. `-a` shows them all.
**`-d`, the memory a program may take in KiB, is the one this system
enforces**; the others (`-c` core file, `-f` file size, `-n` open files,
`-s` stack, `-t` time, `-v` address space) read `unlimited`, and setting
one is refused rather than accepted and ignored. `-H` and `-S` choose the
hard or the soft limit.

## See also

`meminfo`.
