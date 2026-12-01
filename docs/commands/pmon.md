# pmon

**a `/bin` program**

**Category:** System information

## Synopsis

    pmon [-f] [-c LIST] [-p WHO] [-n N] [-t SECS] [-s KIB]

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

## Limits

**One monitor at a time** -- Process Monitor is one; a second is refused
(`another monitor is running`). **An administrator's**: run it as root or
through `sudo` (every process's paths are in it). `pmon`'s own calls are
never shown. A pipe, a terminal and `/dev/null` are not recorded -- only
files, sockets and shared memory among descriptors. The program a spawn
starts and its dynamic loader are named by the spawn; the libraries the
loader maps show as `Load image`.

## See also

[`strace`](strace.md) for one program's syscalls with their arguments,
[`trace`](trace.md) for what the kernel itself was doing.
