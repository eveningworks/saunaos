# od

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    od [OPTION]... [FILE]...

## Options

- `-A`, `--address-radix` RADIX -- offsets in RADIX: `o` octal, `d` decimal, `x` hexadecimal, `n` none.
- `-t`, `--format` TYPE -- write each unit as TYPE; may be repeated, each on a line of its own.
- `-j`, `--skip-bytes` N -- leave out the first N bytes.
- `-N`, `--read-bytes` N -- show at most N bytes.
- `-v`, `--output-duplicates` -- show repeated lines, not a `*` for them.
- `-w`, `--width`[=N] -- N bytes a line (16; 32 when N is left out).
- `-a` -- the same as `-t a`.
- `-b` -- the same as `-t o1`.
- `-c` -- the same as `-t c`.
- `-d` -- the same as `-t u2`.
- `-f` -- the same as `-t f4`.
- `-i` -- the same as `-t d4`.
- `-l` -- the same as `-t d8`.
- `-o` -- the same as `-t o2`.
- `-s` -- the same as `-t d2`.
- `-x` -- the same as `-t x2`.
- `-h`, `--help` -- the options.

## Description

Shows the bytes of the FILEs, one after the other, or of standard input, as
numbers or characters. With no TYPE they are octal numbers of two bytes;
for a person `hexdump` is the plainer one. Scripts use `od`
to turn bytes into text:

    od -An -N4 -tu4 /dev/urandom        # a random number
    printf '%s' "$key" | od -An -tx1    # a text in hexadecimal
    od -c notes.txt                     # which bytes are really there

TYPE is a letter, and for a number the unit's size in bytes:

| TYPE | Each unit |
|---|---|
| `a` | a character's name: `nl`, `sp`, `del` |
| `c` | the character, or `\n`, `\0`, or three octal digits |
| `d1` `d2` `d4` `d8` | a signed number |
| `u1` `u2` `u4` `u8` | an unsigned number |
| `o1` `o2` `o4` `o8` | octal |
| `x1` `x2` `x4` `x8` | hexadecimal |
| `f4` `f8` | a floating-point number |

`C`, `S`, `I` and `L` are 1, 2, 4 and 8, and after `f`, `F` is 4 and `D` 8. A
`z` at the end adds the line's text: `-t x1z`.

N is decimal, `0x` hexadecimal, or ends in `b` (512), `k`, `M` or `G` (1024s).
Lines equal to the one before are one `*`. The last line is the length.

## See also

`hexdump`, `sum`, `cat`.
