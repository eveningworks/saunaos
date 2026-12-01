# Process Monitor: what every process asked the system, live

**Status: Partly built**

A staged plan for a Sysinternals-Process-Monitor-shaped tool: a live,
filterable list of what each process does to files, processes,
settings, the network and IPC, with the path, the result and how long
it took. Asked for 2026-12-01; the maintainer's picks are under "The
choices".

## The finding that shapes the plan

**Every event the tool needs already passes two places**:

- **`syscall_dispatch()` and `syscall_try_lockless()`**
  (`kernel/proc/syscall.c`) -- the io watch already hooks both
  (`iowatch_call_begin()`/`_end()`), so a third pair costs one load and
  a branch when nothing listens.
- **`resolve_user_path()`** (`kernel/fs/fs_syscalls.c`), which EVERY
  path-taking syscall goes through, spawn and exec included -- so the
  monitor sees the RESOLVED absolute path (`./notes.txt` from a shell
  is `/home/user/notes.txt`), and a call that fails on the sandbox or a
  mode bit still has its path. A call on a descriptor names its file
  through `struct open_file`'s `name`.

And the CLASS of an event is already on its row: the `PROMISE_*` group
(`abi/syscall_rows.h`) says rpath/wpath/cpath (File), proc (Process),
inet (Network), shm (IPC), settings (Settings). A handful of stdio rows
join by what their descriptor IS (a `read` of a file is File, of a
socket Network) or by what they do (`thread_create`, an executable
`mmap` of a file -- an image load).

**Neither existing ring fits as is.** The kernel event ring
(`kernel/proc/ktrace.c`) is system-wide but fixed 48-byte records with
raw pointer arguments, read by query after the fact. The strace ring
(`kernel/proc/strace.c`) has copied paths and streams live over shm and
a wakeword, but belongs to one tracer's spawned tree and STALLS the
tracee when full (trace-design's choice 2A) -- system-wide, that would
stall every process behind the viewer.

## What real systems do

- **Windows, Procmon**: a file-system minifilter (`PROCMON24.SYS`) for
  file I/O below the syscall, `CmRegisterCallback` for the registry,
  `PsSetCreateProcessNotifyRoutine`/`LoadImageNotifyRoutine` for
  processes and images, ETW for the network; the driver queues events
  to the user-mode viewer and DROPS when it cannot keep up. The viewer
  filters in user mode ("Drop filtered events" moves the filter down).
  It excludes itself and its own driver's traffic by default.
- **Linux**: no one tool. `fanotify` reports file access system-wide
  (with an overflow event when its queue fills); `audit` records
  syscalls by rule; eBPF's `opensnoop`/`execsnoop` and `sysdig` hook
  the syscall tracepoints -- the shape closest to this plan.

**SaunaOS follows the syscall-tracepoint shape** (sysdig's), not the
minifilter: what a PROCESS asked, at the boundary, which is the
question Procmon is used to answer ("why does this app not find its
config?"). Kernel-internal I/O (the page cache, a journal commit) is
the kernel event ring's question, not this one's.

## The choices (picked 2026-12-01)

1. **The window: P2** -- class chips with counts, removable filter
   pills, the event table, a Properties pane on the RIGHT (Event,
   Process; a user stack later). Mockups: P1 classic, P2, P3 tree and
   activity strip. Rejected: P1 (Properties as a dialog), P3 (most to
   build).
2. **The source: a new monitor ring.** One claimer at a time (a
   device's shape); the kernel writes records into an shm object the
   monitor created and granted; a full ring DROPS the event and counts
   it, never stalls a process. Rejected: widening the strace ring
   (stalls, no durations, every noise call), extending ktrace (not
   live).
3. **Classes in the first build: all four** -- File, Process, Settings,
   Network + IPC.
4. **The filter pills are a toolkit widget, `uui_filterbar`** -- generic
   by nature (Task Manager, a log viewer and a search could use it).

## The ring (`abi/pmon_abi.h`)

- **ONE RING, ONE LOCK**, not per-core: a monitor wants one order, and
  the cost is paid only while one listens. ktrace went per-core because
  it must cost nothing on every switch; this does not.
- **Variable-length records that never straddle a page** -- the kernel
  writes through `shm_frame()` one page at a time, as strace does; a
  record that would cross a page boundary is preceded by a PAD to the
  page's end. A path is copied whole up to what fits in a page beside
  the header, and a cut path is FLAGGED (the app shows the cut).
- **A record**: sequence number, TSC-derived time, tgid, tid, class,
  syscall number, result, duration, two numeric details (bytes, an
  offset, a pid, an fd) and up to two strings (path, second path or
  name).
- **The claimer's own events are not recorded** (Procmon's default
  exclusion): its reads would otherwise feed the ring forever.
- **Drops are counted in the header**, and the header's `head`/`tail`
  are the kernel's and the monitor's, as in strace's ring.
- **Disarmed**: one load of a global and a predicted branch on each
  syscall.

## The stages

### Stage 1 -- the ring and every class's records -- BUILT 2026-12-01

`SYS_PMON` (start with a ring and a class mask, stop), the hooks in
both dispatch paths, the path notes from `resolve_user_path()`, the
descriptor's name at a call's end, process exit from the exit path,
image loads from the loader and an executable file `mmap`, settings'
names and shm names from their handlers. A `pmon` command dumps the
ring as text -- the test lever, and the tool for a text console. A
KTEST for the ring's wrap, pad and drop; a `/tests` program asserting a
known call sequence arrives in order with its paths and results.

**As built** (`kernel/proc/pmon.c`, `abi/pmon_abi.h`, `base/upmon.h`,
`/bin/pmon`): which calls are recorded is a table built at the start
from the rows' promise groups, plus `g_rules` for the stdio rows that
act on a descriptor (a `read` of a file is File, of a socket Network, of
a pipe or terminal nothing), the queries left out and each call's
details. **While a monitor runs, no call takes the lock-free path**
(`syscall_try_lockless()` declines, as under strace), so every hook is
in `syscall_dispatch()` under the kernel lock and may read a descriptor
and allocate the per-thread note buffer. `SYS_PMON` is an ADMIN row,
like Procmon. A spawn's own two images (the program and `ld-toy.so`) are
named by the spawn, which runs in the SPAWNER; the libraries the loader
maps show as `Load image` from the child's executable `mmap`.
`pmon_test` (KTEST, 4) and `/tests/pmon_test` were each seen red on a
mutant: no pad (three KTESTs), no path note (the order check, 0 of 9).

**Measured** (KVM, i7-11700, `--cpu host,+invtsc`, `syscall_bench
300000 64 4096`, two runs each, one boot): disarmed, getpid 56 ns,
lseek 92, a 64-byte `/tmp` read 450, a 4 KiB write 680-834. With a
monitor armed for File: getpid 113 (the lock-free path steps aside),
lseek 230, the read 930-960, the write 1060-1090. Capturing roughly
doubles a call; disarmed it is two loads of `g_pmon_armed` per call,
not measured apart from the run-to-run spread.

**Then, the same day (maintainer's pick): counts and budgets.** `pmon
--summary` (`--by-path`, `--tsv`, `-o`) counts by process and operation
-- Procmon's Count Occurrences; `tools/dev/pmon_watch.py` prints that
table from a running guest, the diagnosis loop's first look at "slow",
"never idle" or "too many requests"; and `callbudget_test.py` holds the
idle desktop (every process; toywm's file calls) and Notepad's start to
budgets measured when they were set. Its first run found idle polling in
fontd, toywm and smbfsd (the roadmap's papercuts).

### Stage 2 -- `uui_filterbar` -- BUILT 2026-12-01

`ui/uui_filterbar.h`: pills "Field is value" with a
remove button, "+ Add" opening a small field/relation/value editor; the
app supplies the fields. Host widget test (`uitest_hostcheck.py`'s
`filterbar` case).

### Stage 3 -- the app -- BUILT 2026-12-01

`userland/apps/system/procmon/`: P2's window, capture / autoscroll /
clear, class chips (`uui_chips`) with live counts, the filter bar, the
table (`uui_table`, rows kept in a growing buffer the app caps by
bytes, oldest dropped), the Properties pane, the status panes.

**As built** (the maintainer's picks of the day): the ring is drained by
a 100 ms TIMER on the main thread, not on the wakeword -- with a monitor
armed the machine is never quiet (toywm alone makes calls several times a
second), so a wakeword would wake it as often, and a reader thread would
add a locked hand-off for nothing; paused, the tick slows to 500 ms. The
STORE (`pm_store.c`) copies each record whole into 1 MiB chunks and
frees the oldest chunk past the history size, which File > Options sets
(32 MiB by default, `~/.config/procmon.conf` -- `/etc`'s when elevated);
events are numbered, and the VIEW (`pm_view.c`) is a sorted list of
event numbers, so the selection follows its event through trims and
filters. The Properties pane is `uui_props`, whose values were grown to
heap strings for it (a long path is shown whole, wrapped). The extras
picked: a cell's right-click Include / Exclude, Copy (Ctrl+C) and Copy
shown events, Find (Ctrl+F, F3), the column chooser on the header
(Thread, Class and Detail hidden by default). WHO A PID WAS moved into
`base/upmon.h` (`upmon_procs`, shared with `/bin/pmon`) and learns a
fork's child and an exec's new program as well as a spawn: a shell that
execs its last command is that program, not "sh". It elevates itself
(`upriv_elevate_self()`), as Disks does: `SYS_PMON` is an admin row.

The window is laid out in C, not in `procmon.ui` (which holds the menus
and the Options page): the chips and the pills wrap, so each is sized
with `*_height_for()` at the width it gets, the pills beside the chips
while they have a third of the width. Tested on the host
(`procmon_app`, the case playing the kernel through `uitest_pmon_put()`)
and on the guest (`procmon_test.py`). The "uapp hands Ctrl+A/C/V to the
app before an overlay" gap noted after stage 2 did not reproduce: a
control code is not a shortcut (`uui_key_is_shortcut()`), so the filter
editor's overlay gets it first -- `procmon_test.py` copies and pastes in
its field on the guest's clipboard. What did bite was the FIND field,
which is outside the focus ring: its keys also reached the focused
widget, so the app clears the ring's focus while Find has the keys.

A process the kernel started (the debug console's `as`) shows as `?`:
no syscall spawned it, so the ring never named it, and it is gone before
it is asked.

### Later

A user stack per event (the frame-pointer walk the crash reports
already do), filters pushed down to the kernel ("drop filtered"),
saving a capture to a file and opening it again, boot-time logging,
text selection in the Properties pane (`uui_props` copies only through
its section's Copy link today).

## The case against

- **It is strace with more steps.** Partly: the records are the same
  idea. What strace cannot do is the whole system at once without
  stalling it, and it shows a syscall number where a person wants
  "Stat ... NAME NOT FOUND".
- **The overhead while capturing.** Every monitored call takes one
  spinlock and copies a path. Measured before it ships, against
  `sys_bench.py`, armed and disarmed.
