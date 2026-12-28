# cmp

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    cmp [OPTION]... FILE1 [FILE2 [SKIP1 [SKIP2]]]

## Options

- `-s`, `--silent`, `--quiet` -- say nothing: the exit status is the answer.
- `-l`, `--verbose` -- every byte that differs: where, and both values in octal.
- `-b`, `--print-bytes` -- show the bytes as characters too.
- `-i`, `--ignore-initial` N[:M] -- pass over the first N bytes of both, or N of the first and M of the second.
- `-n`, `--bytes` N -- compare at most N bytes.
- `-h`, `--help` -- the options.

## Description

Compares two files byte by byte, and says where they first differ. It works
on any file; `diff` is the one for lines. When they are the same it prints
nothing.

    cmp a.img b.img                     # a.img b.img differ: byte 4097, line 12
    cmp -l a.bin b.bin                  # every byte that differs
    cmp -s old new && echo unchanged    # in a script

Standard input is FILE2 when it is left out, and `-`. SKIP1 and SKIP2 are the
bytes to pass over in each file, as `-i` has them.

N, M and the SKIPs are decimal, `0x` hexadecimal, or end in `b` (512), `k`,
`M` or `G` (1024s). Bytes and lines count from 1, after what was passed over.

**Exit status**: 0 when they are the same, 1 when they differ, 2 on an error.

## See also

`diff`, `hexdump`, `od`, `sum`.
