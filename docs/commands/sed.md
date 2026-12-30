# sed

**a `/bin` program.**

**Category:** Text processing

## Synopsis

    sed [OPTION]... SCRIPT [FILE]...
    sed [OPTION]... -e SCRIPT... [FILE]...

## Options

- `-n`, `--quiet`, `--silent` -- print only what the script prints.
- `-e`, `--expression` SCRIPT -- add SCRIPT to the commands; may be repeated.
- `-f`, `--file` FILE -- add the commands in FILE; may be repeated.
- `-E`, `--regexp-extended` -- patterns are extended regular expressions.
- `-r` -- the same as `-E`.
- `-i`, `--in-place`[=SUFFIX] -- change each FILE itself; with a SUFFIX (`-i.bak`) keep the old one as FILE and SUFFIX.
- `-s`, `--separate` -- count lines, and find the last one, in each FILE by itself.
- `-z`, `--null-data` -- lines end with NUL, not newline.
- `-l`, `--line-length` N -- fold the `l` command's lines at N columns (default 70; 0 or 1: never).
- `-u`, `--unbuffered` -- write each line out as it is done.
- `--version` -- say which `sed` this is; scripts tell GNU's options from BSD's by it.
- `-h`, `--help` -- the options.

## Description

Reads each line of each FILE, or of standard input, does what SCRIPT says to
it, and prints it.

    sed 's/old/new/g' notes.txt
    sed -n '10,20p' /var/log/saunaos.log
    sed -i.bak '/^#/d' my.conf
    sed '/^$/d; s/[[:space:]]*$//' page.txt

A command is an **address**, or two for a range, and a letter; `!` before the
letter takes the lines the address does not. Commands are separated by `;` or
a newline, and `{ }` groups them.

| Address | Lines |
|---|---|
| `5` | line 5 |
| `$` | the last line |
| `/PATTERN/` | those that match; `/PATTERN/I` whatever the case |
| `2,5` | from 2 to 5 |
| `/A/,/B/` | from one that matches A to the next that matches B |
| `0,/B/` | from the start to the first that matches B, the first line too |
| `5,+2` | line 5 and two more |
| `5,~4` | from 5 to the next multiple of 4 |
| `1~2` | 1, 3, 5, ... |

| Command | Does |
|---|---|
| `s/PATTERN/TEXT/FLAGS` | replaces the first match with TEXT |
| `y/abc/xyz/` | each `a` becomes `x`, `b` `y`, `c` `z` |
| `d`, `D` | deletes the line; `D` only its first line, and starts again |
| `p`, `P` | prints the line; `P` only its first line |
| `a TEXT`, `i TEXT`, `c TEXT` | writes TEXT after, before, or instead of the line |
| `n`, `N` | goes on to the next line; `N` adds it to this one |
| `h`, `H`, `g`, `G`, `x` | the hold space: copy to it, add to it, copy back, add back, swap |
| `r FILE`, `R FILE` | writes FILE after the line; `R` one line of it each time |
| `w FILE`, `W FILE` | writes the line to FILE; `W` only its first line |
| `b LABEL`, `t LABEL`, `T LABEL` | goes to `:LABEL`, or the end: always; if an `s` replaced something; if none did |
| `q N`, `Q N` | stops, with exit status N; `Q` without printing the line |
| `=`, `F`, `l` | prints the line's number, the file's name, the line with every byte visible |
| `z` | empties the line |

In TEXT, `&` is the whole match and `\1` to `\9` its groups. `\U` and `\L`
turn what follows to capitals or small letters up to `\E`, `\u` and `\l` one
character. FLAGS are `g` (every match), a number (from that match on), `p`
(print the line if something was replaced), `I` (whatever the case), `M`
(`^` and `$` at every line of the text), and `w FILE`.

**The delimiter of `s` may be any character**: `s|/usr/bin|/bin|`. Within
brackets it needs no backslash.

**PATTERN is a basic regular expression**, as `grep`'s: `\( \)`, `\{ \}`,
`\|`, `\+` and `\?` are the operators. With `-E` they are written without the
backslash. The empty pattern, `//`, is the last one used. `\n`, `\t`,
`\x1b`, `\o33` and `\d27` name a character anywhere.

**A character is a whole letter**: `s/./x/g` makes `yö` `xx`.

**`-i` writes a new file and puts it in the old one's place** when it is
whole, so a full disk leaves the old file. It keeps the file's mode, and its
owner where it may. On exFAT and a network share, where a rename cannot replace a file,
the new text is written into the old one. A `*` in SUFFIX is the file's name: `-i'old/*'`.

**Exit status**: 0; 1 for a wrong script; 2 when a FILE could not be read (the
others still are) and for a wrong option; 4 when writing failed; or what `q`
gave.

## Traps

**A back-reference in a pattern** (`/\(.\)\1/`, a doubled letter) is refused.
In TEXT it works. The matcher has no input that makes it slow, and this is
what it gives up for that.

**`e` and `s///e`**, GNU's way to run a program from a script, are refused.

**`-i` takes its SUFFIX from the same word**: `-ie` keeps a copy ending in
`e`. Write `-i -e`.

**`$` in double quotes is the shell's.** Quote a script with `'`.

## See also

`grep`, `tr`, `cut`, `expr`.
