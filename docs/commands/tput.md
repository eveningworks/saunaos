# tput

**a `/bin` program.**

**Category:** Shell scripts

## Synopsis

    tput [OPTION]... CAPABILITY [PARAMETER]...

## Options

- `-T`, `--term` NAME -- ask about NAME: `dumb` has nothing, any other is this terminal.
- `-S`, `--stdin` -- read the capabilities from standard input, one a line.
- `-h`, `--help` -- the options.

## Description

Writes the sequence that does CAPABILITY on this terminal, or the number it
is, so that a script need not know the sequences:

    tput setaf 2; echo done; tput sgr0
    w=$(tput cols)
    bold=$(tput bold) plain=$(tput sgr0)

| Capability | Does |
|---|---|
| `setaf N`, `setab N` | the text's colour, and the one behind it: 0-7 black, red, green, yellow, blue, magenta, cyan, white; 8-15 the bright ones |
| `bold`, `rev`, `smso`, `rmso` | bright text; the colours swapped; and back |
| `op`, `sgr0` | the plain colours; everything plain |
| `cup ROW COLUMN`, `home` | the cursor there, counted from 0; to the top left |
| `cuu N`, `cud N`, `cuf N`, `cub N` | up, down, right, left by N |
| `sc`, `rc`, `civis`, `cnorm` | keep the cursor's place, go back to it; hide it, show it |
| `clear`, `el`, `el1`, `ed` | clear the screen; to the line's end; to its start; to the screen's end |
| `smcup`, `rmcup` | a screen of the program's own, and back |
| `csr TOP BOTTOM`, `il N`, `dl N`, `indn N`, `rin N` | a scrolling region; lines in, out; scrolled up, down |
| `init`, `reset` | the terminal as it starts |
| `cols`, `lines`, `colors` | the window's size, and 16 |

termcap's older names (`me`, `md`, `AF`, `ce`) are understood too.

**There is one terminal here**, the console and the Terminal alike, so there
is no terminfo database and `$TERM` need not be set. With `TERM=dumb` nothing
is offered but `cols` and `lines`, which is how to ask a script for no colours.

**Exit status**: 0; 1 when this terminal lacks it -- it has no underline
(`smul`), no blinking and not 256 colours -- and then nothing is written; 2
for wrong use; 4 when there is no such capability.

## See also

`tty`, `less`, `tosh`.
