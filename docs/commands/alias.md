# alias

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Processes and programs

## Synopsis

    alias [NAME=value | NAME]...

## Description

Makes `NAME` stand for `value` when it is the first word of a command:
after `alias ll='ls -l'`, typing `ll /bin` runs `ls -l /bin`. With no
arguments, lists every alias, sorted, as `alias NAME='value'`; with a
bare `NAME`, shows that one (status 1 if there is none).

The rules are POSIX's:

- **Only the command word.** `echo ll` prints `ll`. Words after `;`,
  `|`, `&&` and `||` are command words too, and so is the word after a
  `NAME=value` prefix.
- **A quoted or escaped word is never an alias.** `'ls'` or `\ls` runs
  the real `ls` past an alias of that name.
- **An alias may name itself.** `alias ls='ls -F'` works: inside its own
  value a name is not replaced again, so it cannot recurse.
- **A value ending in a blank** makes the NEXT word an alias candidate
  too: with `alias sudo='sudo '`, `sudo ll` replaces both.
- **It takes effect from the next line.** Aliases are replaced while a
  line is READ, so `alias q=ls; q` on one line does not find `q`, as
  in bash.

Aliases live for the session. Put them in `~/.toshrc` to have them at
every start; its lines run when an interactive tosh starts (not for
`tosh -c`).

## See also

`unalias` to remove one, `help` for the rest of tosh's command line.
