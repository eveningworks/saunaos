# top

**a `/bin` program.**

**Category:** System information

## Synopsis

    top [-b] [-n N] [-d SECS] [-u USER] [-o KEY] [--tree] [--ascii]

## Options

- `--batch`, `-b` -- print plain frames to standard output instead of
  a screen: no colours, no keys, every process listed. One frame unless
  `-n` asks for more. Without a terminal `top` writes this way anyway.
- `--iterations`, `-n N` -- stop after N frames. On the screen the
  first frame counts too.
- `--delay`, `-d SECS` -- refresh every SECS seconds: a whole number or
  one decimal, 0.1 or more (default 1).
- `--user`, `-u USER` -- show only USER's processes; the `u` key changes
  it.
- `--sort`, `-o KEY` -- the column to sort by: `cpu` (the default),
  `mem`, `time` or `pid`.
- `--tree`, `-t` -- each process under its parent, the branches drawn as
  `ps --tree` draws them; the `t` key toggles it.
- `--ascii`, `-A` -- draw the history lines, the memory bar, the rule
  and the tree in ASCII, for a terminal without those characters.
- `-h`, `--help` -- the options.

## Description

What `ps` prints once, refreshed in place: a title line (how many
processes, how long the machine has been up, how often the view
refreshes, the time), a history line per core and the memory in use,
then a table of the processes sorted by the CPU they used in the last
interval. A strip along the bottom names the keys.

      PID USER      NI STATE   %CPU▼  MEM(K)     TIME  NAME
       23 user       0 run      2.4    32508  0:02.09  toywm
       34 user       0 futex    1.1     8564  0:00.10  uterm

**`%CPU` is a share of ONE core**, as procps' `top` counts it: a process
keeping two cores busy reads 200. The per-core lines above the table are
the machine's share. Task Manager divides by the whole machine instead,
so its numbers for the same process are smaller on a machine with
several cores.

`MEM(K)` is the user memory mapped into the process, as `ps` prints it.
`STATE` is `run`, `ready`, `stop`, `zombie`, or what a blocked process is
waiting for (`futex`, `timer`, `key`, `disk`...). A process's threads
are counted into its row; they never have rows of their own.

## Keys

- Up, Down, PgUp, PgDn, Home, End -- choose a process. The choice
  follows the process when the order changes.
- `P`, `M`, `T`, `N` -- sort by CPU, memory, CPU time or PID: the most
  first, and PID from the lowest. The same key again turns the order
  round, and so does `R`. The sorted column's title is marked ▼ for
  descending and ▲ for ascending.
- `t` -- the tree, on or off.
- `/` -- find: only processes whose name contains the text (any case).
- `u` -- only one user's processes; an empty name shows everyone's.
- Esc -- clear the find and the user.
- `k` -- end the chosen process: `y` asks it to (SIGTERM), `f` forces
  it (SIGKILL). Ending a process another user owns needs `sudo top`.
- `r` -- change the chosen process's priority, its nice value from -20
  to 19 (`chrt` sets the scheduling class).
- `d` -- change how often the view refreshes.
- Space -- refresh now.
- `?` -- the keys, on screen.
- `q`, Ctrl-C -- quit. The terminal is put back as it was found.

## Notes

The view waits for a key or the next refresh, whichever comes first, as
one read with a timeout -- the terminal's `VMIN` and `VTIME`
(`<termios.h>`). It wakes once per refresh and for a key, never more.

The first frame comes after 0.3 seconds rather than at once: a rate is
two readings apart, and before the second there is nothing to show.
