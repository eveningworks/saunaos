# pmon

**a `/bin` program**

**Category:** System information

## Synopsis

    pmon [-f] [-S [--by-path]] [--tsv] [-o FILE] [-c LIST] [-p WHO] [-n N] [-t SECS] [-s KIB]

## Description

Prints what every process asks the system -- files, processes, settings,
the network and IPC -- one line per call, with its path, its result and
how long it took, until Ctrl-C. Process Monitor's source as text
(`docs/design/procmon-design.md`):

    0.143212  notepad(214)       Stat           /home/user/.config/notepad.conf  NAME NOT FOUND  0.02 ms
    0.150877  notepad(214)       Open           /home/user/Documents/todo.txt  SUCCESS  0.06 ms  fd 4
    0.151002  notepad(214)       Read           /home/user/Documents/todo.txt  SUCCESS  0.01 ms  offset 0, 1844 B
    0.389021  notepad(214)       Exit             SUCCESS  status 0

Each line is: seconds since `pmon` started, the process and its pid, the
operation, the path (`A -> B` for a rename), the result, how long the call
took, and its details. A path is the one the kernel resolved, so a
program's `notes.txt` shows as `/home/user/notes.txt`. A failure is named
the way Process Monitor names it (`NAME NOT FOUND`, `ACCESS DENIED`,
`NAME COLLISION`), anything else by its errno name.

**How it works**: the kernel writes one record per call into a ring this
program created (`SYS_PMON`, `abi/pmon_abi.h`) and `pmon` names them with
`base/upmon.h`. **A ring that fills drops events rather than slowing
anything down**; the count is printed at the end. While a monitor runs,
every call takes the kernel lock (the lock-free fast path steps aside, as
it does under `strace`), so the machine is a little slower.

## Options

- `-c LIST`, `--class LIST` -- only these classes, comma-separated:
  `file`, `process`, `settings`, `network` (or `net`), `ipc`.
- `-p WHO`, `--process WHO` -- only the process with this pid, or with this
  name (`-p notepad`).
- `-f`, `--failed` -- only calls that failed.
- `-n N`, `--count N` -- stop after `N` lines.
- `-t SECS`, `--time SECS` -- stop after `SECS` seconds.
- `-s KIB`, `--size KIB` -- the ring's size in KiB (default 1024).
- `-S`, `--summary` -- count instead of listing: when it stops (Ctrl-C,
  `-t`, SIGTERM), one row per process and operation, most calls first,
  with the failures, the total time and the slowest call -- Process
  Monitor's Count Occurrences, `strace -c`:

          calls failed   total ms    max ms  process(pid)       class     operation      path
            140     20       7.96      0.27  fontd(8)           Settings  Setting get
             48      0       5.93      0.34  toywm(24)          IPC       Shm open

- `--by-path` -- with `--summary`, a row per path as well (Process
  Monitor's File Summary): which file a process keeps opening.
- `--tsv` -- tab-separated lines for a program to read: `event` lines, or
  with `--summary` `row` lines then a closing `pmon` line (events,
  dropped, seconds). `tools/lib/pmon_capture.py` reads it.
- `-o FILE`, `--output FILE` -- write to `FILE` instead of stdout; its
  first line is `#pmon armed` once the ring is running, so a program
  waiting on the file knows when to start what it measures.

## Limits

**One monitor at a time** -- Process Monitor is one; a second is refused
(`another monitor is running`). **An administrator's**: run it as root or
through `sudo` (every process's paths are in it). `pmon`'s own calls are
never shown. A pipe, a terminal and `/dev/null` are not recorded -- only
files, sockets and shared memory among descriptors. The program a spawn
starts and its dynamic loader are named by the spawn; the libraries the
loader maps show as `Load image`.

From the host, `tools/dev/pmon_watch.py --instance N` runs `pmon --summary`
in a running guest for a few seconds and prints the table, and
`tools/tests/gui/callbudget_test.py` holds the idle desktop and Notepad's
start to call budgets with it.

## See also

[`strace`](strace.md) for one program's syscalls with their arguments,
[`trace`](trace.md) for what the kernel itself was doing.
