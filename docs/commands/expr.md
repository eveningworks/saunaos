# expr

**a `/bin` program.**

**Category:** Text processing

## Synopsis

    expr EXPRESSION

## Options

- `--help` -- the options. Any other word is part of EXPRESSION, `-5` too.

## Description

Works out EXPRESSION and prints the result. Each number, text and operator is
an argument of its own: `expr 1 + 2`, not `expr 1+2`.

    n=$(expr $n + 1)
    expr "$path" : '.*/\(.*\)'
    expr length "$name"

The operators, from the loosest to the tightest:

| Expression | Result |
|---|---|
| `A \| B` | A, unless it is empty or 0; then B |
| `A & B` | A, unless either is empty or 0; then 0 |
| `A < B`, `<=`, `=`, `!=`, `>=`, `>` | 1 or 0: compared as numbers if both are, else as text |
| `A + B`, `A - B` | |
| `A * B`, `A / B`, `A % B` | whole numbers; `/` drops the fraction |
| `TEXT : PATTERN` | what `\( \)` matched, or how many characters did |
| `match TEXT PATTERN` | the same |
| `substr TEXT FROM LENGTH` | that part of TEXT, counted from 1 |
| `index TEXT CHARS` | where the first of CHARS is in TEXT, 0 for nowhere |
| `length TEXT` | its characters |
| `+ WORD` | WORD as text, even one like `match` or `/` |
| `( EXPRESSION )` | |

PATTERN is a basic regular expression, as `sed`'s, and matches from TEXT's
start. A character is a whole letter: `expr length yö` is 2.

**Exit status**: 0; 1 when the result is empty or 0 (which is no error); 2 for
a wrong EXPRESSION; 3 when a number is too large.

## Traps

**The shell reads `* ( ) < > & |` first**, so each needs a backslash or
quotes: `expr 6 \* 7`.

**In a script of one's own the shell does it better**: `$((n + 1))`,
`${path##*/}`, `${#name}`. No program is started, and an empty variable is no
syntax error.

**A number is 64 bits**, and a result past that is an error, never a wrong one.

## See also

`sed`, `seq`, `tosh`.
