# cut

**a `/bin` program.**

**Category:** Text processing

## Synopsis

    cut -b LIST [OPTION]... [FILE]...
    cut -c LIST [OPTION]... [FILE]...
    cut -f LIST [OPTION]... [FILE]...

## Options

- `-b`, `--bytes` LIST -- select these bytes.
- `-c`, `--characters` LIST -- select these characters (UTF-8 characters, not bytes).
- `-f`, `--fields` LIST -- select these fields; a line with no delimiter is printed whole.
- `-d`, `--delimiter` DELIM -- fields are separated by DELIM, one character (default TAB).
- `-s`, `--only-delimited` -- with `-f`, leave out lines that have no delimiter.
- `--complement` -- select everything LIST does not.
- `--output-delimiter` STRING -- join the selected parts with STRING.
- `-z`, `--zero-terminated` -- lines end with NUL, not newline.
- `-h`, `--help` -- the options.

## Description

Writes the selected parts of each line of each FILE, or of standard input.
LIST is ranges separated by commas, each `N`, `N-M`, `N-` or `-M`, counted
from 1:

    cut -d : -f 1,6 /etc/passwd
    cut -c -8 names.txt
    cut -f 2- --output-delimiter=' ' table.tsv

`-c` counts UTF-8 CHARACTERS, as POSIX asks (GNU cut's `-c` is `-b`):
`cut -c 1-3` of `äiti` is `äit`. `-d` may likewise be one UTF-8 character.
