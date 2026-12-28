# hexdump

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    hexdump [OPTION]... [FILE]...

## Options

- `-n`, `--length` N -- show at most N bytes.
- `-s`, `--skip` N -- leave out the first N bytes.
- `-v`, `--no-squeezing` -- show repeated lines, not a `*` for them.
- `-C`, `--canonical` -- the form it always has; taken for BSD's sake.
- `-h`, `--help` -- the options.

## Description

Shows the bytes of the FILEs, one after the other, or of standard input: the
offset, 16 bytes in hexadecimal, and the same bytes as text with a `.` for
what does not print.

    $ hexdump -n 32 /bin/ls
    00000000  7f 45 4c 46 02 01 01 00  00 00 00 00 00 00 00 00  |.ELF............|
    00000010  02 00 3e 00 01 00 00 00  00 40 00 00 80 00 00 00  |..>......@......|
    00000020

N is decimal, `0x` hexadecimal, or ends in `b` (512), `k`, `M` or `G` (1024s). Lines equal to
the one before are one `*`. The last line is the length.

This is `hexdump -C` elsewhere; BSD's default of 16-bit words is not offered.
