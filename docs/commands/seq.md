# seq

**a `/bin` program.**

**Category:** Text processing

## Synopsis

    seq [OPTION]... LAST
    seq [OPTION]... FIRST LAST
    seq [OPTION]... FIRST INCREMENT LAST

## Options

- `-s`, `--separator` STRING -- put STRING between the numbers (default: a newline).
- `-w`, `--equal-width` -- pad with leading zeros to one width.
- `-f`, `--format` FORMAT -- print each number with a printf floating-point FORMAT (`%g`, `%.2f`...).
- `-h`, `--help` -- the options.

## Description

Prints the numbers from FIRST (default 1) to LAST, INCREMENT (default 1)
apart.

    seq 5
    seq 0 .25 1
    seq -w 8 10                  # 08 09 10
    seq -s , 3                   # 1,2,3
    seq -f 'img%03g.png' 3
    seq 10 -2 1

Whole numbers are counted exactly; a sequence with a fraction anywhere is
printed with as many decimals as FIRST or INCREMENT has, each value
computed as FIRST + i × INCREMENT, so `seq 0 .1 1` ends at 1. A negative
number is an operand, not an option: `seq -5 -1 -10`.
