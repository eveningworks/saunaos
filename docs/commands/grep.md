# grep

**a `/bin` program.**

**Category:** Text processing

## Synopsis

    grep [OPTION]... PATTERN [FILE]...
    grep [OPTION]... -e PATTERN... [FILE]...

## Options

- `-E`, `--extended-regexp` -- PATTERN is an extended regular expression (the default).
- `-F`, `--fixed-strings` -- PATTERN is a plain string, no operators.
- `-G`, `--basic-regexp` -- PATTERN is a basic regular expression.
- `-e`, `--regexp` PATTERN -- match PATTERN; may be repeated, and a line matching any is selected.
- `-i`, `--ignore-case` -- ignore case.
- `-v`, `--invert-match` -- select the lines that do NOT match.
- `-w`, `--word-regexp` -- match whole words only.
- `-c`, `--count` -- print only a count of selected lines per file.
- `-l`, `--files-with-matches` -- print only the names of files with selected lines.
- `-L`, `--files-without-match` -- print only the names of files with none.
- `-o`, `--only-matching` -- print only the matched parts, each on its own line.
- `-q`, `--quiet` -- print nothing; exit 0 at the first selected line.
- `-s`, `--no-messages` -- say nothing about missing or unreadable files.
- `-n`, `--line-number` -- print the line number before each line.
- `-H`, `--with-filename` -- print the file name before each line.
- `-h`, `--no-filename` -- never print file names before lines.
- `-r`, `--recursive` -- search every file in a folder and the folders in it.
- `-R`, `--dereference-recursive` -- the same as `-r`.
- `-a`, `--text` -- search a binary file as if it were text.
- `-I` -- skip binary files.
- `--include` GLOB -- search only files whose name matches GLOB; may be repeated.
- `--exclude` GLOB -- skip files whose name matches GLOB; may be repeated.
- `--exclude-dir` GLOB -- with `-r`, skip folders whose name matches GLOB.
- `--help` -- the options. (`-h` is `--no-filename`, as in GNU grep.)
- `--` -- end of options, so a pattern beginning with `-` can be given
  (or give it with `-e`).

## Description

Prints the lines of each FILE that match PATTERN. With no FILE it reads
standard input -- which is what makes `dmesg | grep usb` work -- or, with
`-r`, searches the current folder; a FILE of `-` is standard input.

    grep -rn TODO src
    grep -rl --include='*.c' kmalloc .
    grep -ow '[0-9]+ KiB' log.txt

With several files, or with `-r` on a folder, each line starts with the
file it came from (`-H` and `-h` decide it either way). Several `-e`
patterns, or one with newlines in it, select a line matching any of them.

**Exit status** is grep's interface in a script: **0** if a line was
selected, **1** if none was, **2** on an error (a bad pattern, a missing
file, a folder without `-r`) -- even when other files matched. With `-q`
a selected line wins: 0, at once.

`-w` keeps a match only with no letter, digit or `_` before or after it,
taking a shorter match where that fits (`x y_z` with `x[a-z ]*` gives `x`).
`-o` prints every non-empty match; with `-n` each gets its line's number.

`--include` and `--exclude` test a file's NAME, not its path, and apply to
the FILEs given as well as the ones `-r` finds; a file is skipped when it
matches an `--exclude`, or when `--include` was given and it matches none.
`-r` skips devices (`/dev/zero` would never end). A symlink cannot be told
from its target here, so `-R` is `-r`.

**A binary file** -- one with a NUL byte -- is searched, but a match in it
is reported on standard error, `grep: FILE: binary file matches`, not
printed. `-c`, `-l`, `-L` and `-q` treat it as any file; `-a` prints its
lines, and `-I` skips it as if nothing matched. A match cannot span a NUL,
and `^` and `$` hold only at the line's own ends, not beside one.

The matching is tolibc's `<regex.h>` (`userland/libs/libc/regex.c`), a Thompson
NFA. It has no input that makes it slow: `(a*)*b` against a long run of `a`
is linear here and is the case that hangs a backtracking engine. A line may
be any length.

## The syntax is ERE, not BRE

**This is a deliberate divergence from POSIX grep.** POSIX grep speaks Basic
Regular Expressions, where `+ ? |` are literal characters and grouping is
spelled `\( \)`. Those rules exist because grep predates the extended syntax
and could not break the scripts already written against it -- compatibility
baggage this OS has no reason to inherit.

So here, `+ ? | ( )` are operators and a backslash makes them literal:

| Pattern | Matches |
|---|---|
| `^fs:` | lines beginning `fs:` |
| `[0-9]+` | one or more digits |
| `(ata\|virtio)` | either word |
| `\.qoi$` | lines ending in `.qoi` |
| `a{2,3}` | two or three `a`s |
| `[[:digit:]]` | a digit, by class name |

`-E` is accepted and changes nothing, so `grep -E` from a script or a habit
works. `-G` asks for BRE and `-F` for a fixed string, as in GNU grep; the last
of the three wins. What still differs: a GNU script relying on BRE's literal
`+` or `?` without `-G`. Back-references (`\1`) are refused in both.

## Traps

**Quote a pattern with `|` in it.** `/bin/tosh` treats an unquoted `|`
as a pipe, so `grep -c (a|b) f` runs `grep -c (a` piped into `b) f`.
Written `grep -c "(a|b)" f` it reaches grep as one argument, as it
would in any shell.

**`grep -v` inverts the match, not the exit status.** A `-v` that prints
lines still exits 0.

**`-h` is not help.** It is `--no-filename`, as in GNU grep; help is
`--help`.

## See also

`find` (`find . -name '*.c' -exec grep -l x {} +`), `cat`, `dmesg`, `less`.
