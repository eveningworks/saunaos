# tail

**a `/bin` program.**

**Category:** Text processing

## Synopsis

    tail [OPTION]... [FILE]...

## Options

- `-n`, `--lines` N -- print the last N lines (10 when not given);
  `-n +N` prints from line N to the end.
- `-c`, `--bytes` N -- print the last N bytes.
- `-f`, `--follow` -- keep printing what is added, until Ctrl-C.
- `-h`, `--help` -- the options.

## Description

Prints the last ten lines of each FILE, or of stdin with no file (`-`
also means stdin). `-40` is the old spelling of `-n 40`.

**It reads its input once, front to back**, keeping the last lines in a
ring as they go by, so a pipe works exactly as a file does. The cost is
reading the whole of a large file to print its end. A count over
100000 lines is refused rather than allocated for.

**`-f` asks each file for more four times a second.** Several files can
be followed at once, and the name is printed again when the output
moves from one to another. A file that got shorter was started over, so
it is read from its beginning, with `file truncated` on stderr. It
follows the open file, as GNU tail's `-f` does: a log that is renamed
and replaced by a new one of the same name is not picked up. Standard
input is not followed. `log -f` and `dmesg -w` follow the system's own
logs.

Given several files, each is introduced by `==> name <==`, as in GNU
tail.
