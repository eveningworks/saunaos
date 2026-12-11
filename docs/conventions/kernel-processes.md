# The kernel: processes, init, signals and sandboxes

The process tree, spawn/fork/exec, init and services, signals, threads, terminals and sessions, sandboxes and privilege.

These are the conventions indexed by headline in
`docs/conventions/INDEX.md` but not carried in full there -- the index
holds the rule and this file holds the reasoning and the trap. **The
headline of every entry here also appears in that index**, so a session
can see the warning without loading the body; come here when you are
actually working in this area, or when a headline there tells you
something you did not know. CLAUDE.md itself carries only the
conventions that fire UNANNOUNCED.

Same bar as `docs/decisions.md`: an entry earns its length from the
INVARIANT (what must stay true) and the TRAP (what breaks if you edit
this the obvious way), not from how much history it accumulated.

---

- **One process can run another and read its output**: `SYS_PIPE` +
  `SYS_SPAWN` + `SYS_WAITPID`, wrapped by libsys. Two rules to know.
  **The retry sentinel is `SYS_RETRY`, never 0** -- 0 is a real answer
  for `read` (EOF), and using it as "ask again" made a pipe read report
  end-of-file the instant its writer produced something. And **a client
  that spawns must close its own copy of the pipe's write end**, or the
  read never sees EOF even after the child exits, because a live writer
  (itself) still exists.

- **THERE IS A PROCESS TREE: `ppid`, reparenting, and `waitpid(-1)`.**
  Stage 0 of `docs/design/init-design.md`. Four things to know. **ppid 0 means
  the KERNEL spawned it** (`scheduler_current_pid()` is 0 in kernel
  context), which is every process started by `spawn`, `gui` or a
  KTEST. **A dying process's children are reparented to 0 rather than
  left naming it**, and that is correctness rather than tidiness: pids
  are reused once they wrap (`SCHED_PID_MAX`), so a stale ppid makes
  the orphan look like a child of whatever process gets that pid next,
  and THAT process's `waitpid(-1)` would hand it somebody else's corpse.
  **`waitpid(-1)`'s two negative answers are different**: -1 means "no
  children at all" and is PERMANENT, while a live-but-not-dead child
  blocks (or answers `SYS_RETRY` under `SYS_WNOHANG`) -- an init that
  conflates them either spins forever or stops reaping. And **wait-any
  needs the CALLER to be a scheduled process**: a context with no slot
  (the kernel context, a KTEST's legacy loader) has no pid, so nothing
  it spawns has a parent. A program under `run` has one.
  `scheduler_reparent()` is the adoption half.

- **THERE IS AN INIT, IT HOLDS PID 1, AND IT CANNOT BE KILLED.**
  `/bin/init` (`userland/services/init/init.c`) is spawned from `kernel_main()`
  before anything else, which is the only reason it is pid 1 -- slots
  are handed out lowest-first, so being FIRST is what makes it so, as
  on Linux. Four things to know. **`kill 1` does not restart the
  desktop**: find the `toywm` pid with `ps` and kill that. **A boot with
  no `/bin/init` is supported and quiet** -- `scheduler_init_pid()`
  stays 0, orphans stay parentless, and everything that treats init
  specially ASKS for the pid rather than testing `pid == 1` (see
  `docs/decisions.md` for the boot that would otherwise have an
  unkillable desktop). **Adoption only covers orphans**, i.e. children
  of a parent that DIED -- a live parent that never waits still leaks
  its zombies, which is why the shell's `spawn` reparents to init
  explicitly and why `gui` and the KTESTs deliberately do not. And
  **init is BLOCKED whenever it is idle**, never spinning; if `ps` ever
  shows it ready, something has regressed to a poll loop.

- **INIT STARTS AND SUPERVISES THE DESKTOP, and the desktop is a
  SERVICE.** `/bin/init` reads `system.default_target` -- `text` or
  `graphical`, persisted in `/etc/saunaos.conf` -- and starts every
  descriptor in `/etc/services.d` whose `Target=` matches.
  **`data/etc/services.d/README.md` is the format and the full
  behaviour** (`Restart=`, the doubling backoff and crash-loop give-up,
  `After=`/`Before=` ordering, exactly when the rescan happens); read it
  before changing anything there. Four things that bite from outside it:
  - **`target=text` on the GRUB line overrides the setting for ONE boot
    and does not write the file** -- the escape hatch for a desktop that
    faults at boot. It shows as a live-vs-stored difference in `config
    diff`, and **`config reload` DISCARDS the override**.
  - **`Restart=on-failure` is the DEFAULT, and a clean exit means stop**
    -- the Start menu's *Exit to shell* returns 0, and under an
    unconditional `always` that menu item silently did nothing.
  - **`gui` at the shell REFUSES when a desktop is already up** and
    names the pid; it is still how you reach one from a `target=text`
    boot.
  - **init is spawned AFTER `debug_console_init()`**, and the ordering
    is load-bearing: spawning first had the desktop doing its startup
    disk I/O while the console came up, and `ktest_run.py` timed out
    waiting for the prompt.

- **A SERVICE CAN SAY IT IS READY, AND `After=` THEN MEANS "USABLE"
  RATHER THAN "SPAWNED".** `SYS_NOTIFY_READY` sets a bit on the calling
  process (`ready` in `abi/proc_info.h`); a descriptor saying
  `Ready=notify` makes init wait for that bit before starting anything
  ordered after it. systemd's `Type=notify` with a different transport
  and the same meaning. Five things to know:
  - **THE KERNEL DOES NOTHING WITH THE BIT.** It stores it and reports
    it through `SYS_PROC_INFO`; init is the only reader, so "what counts
    as ready" stays a userland policy and the scheduler holds no
    service-manager state. Nothing waits on it, wakes on it or schedules
    differently for it -- which is why init POLLS, bounded by having a
    notify service outstanding and by that service's `ReadyTimeout=`.
  - **A SYSCALL RATHER THAN A CHANNEL, because neither usual transport
    ports.** There are no unix sockets, so `sd_notify`'s
    `$NOTIFY_SOCKET` has nothing to be; `PIPE_MAX` is 8 kernel-wide and
    shared with every shell pipeline, so s6's inherited notification fd
    would spend an eighth of the supply on a boot-long channel that
    still could not say who wrote to it. Going through the kernel makes
    the caller's identity the kernel's rather than a claim in a message,
    which is Windows' shape (`SetServiceStatus(SERVICE_RUNNING)`).
  - **THE BARRIER ALWAYS EXPIRES**, and that matters more than the
    barrier: `ReadyTimeout=` (default 5 s) runs out, init says so and
    starts the dependents ANYWAY. systemd waits 90 s and then kills the
    unit; both differ here deliberately, because no key in a descriptor
    may be able to leave this machine with nothing started. Every "it
    can never answer now" case releases the barrier too -- given up on,
    disabled, exited cleanly, a `Restart=no` service past its one run.
  - **WHERE THE CALL GOES IS THE SERVICE'S DECISION AND IS THE WHOLE
    DESIGN.** `toywm` announces at its FIRST COMPOSITED FRAME, not at
    the compositor claim -- the framebuffer grant, the font, the cursor
    theme and fourteen desktop entries all happen in between. `tosh`
    announces at its first prompt, not at `main()`.
  - **CALLING IT UNSUPERVISED IS A NO-OP**, deliberately, so a program
    need not know how it was started to be correct -- `tosh` in a
    terminal window calls it exactly as `tosh` on the console does.
  `data/etc/services.d/README.md` is the full behaviour.

  And **`rm /etc/services.d/<name>` DISABLES a service without stopping
  it** (systemd's `disable`, not `stop`). That is the ONLY way to take
  the desktop out of init's hands without a reboot, and **a test that
  needs to be the only compositor must do it**: `screen_surface_test.py`
  and `compositor_death_test.py` both kill the desktop, and without this
  init restarts it with a ZERO backoff and the new desktop claims the
  role straight back. Both had passed for months on the accidental
  interlock that `gui` blocking the shell provided -- **automating a
  lifecycle removes interlocks somebody depended on**; look for them.

- **A SERVICE IS CONTROLLED OVER A CHANNEL, WITH THE FILE PLUS DOORBELL
  AS THE FALLBACK, AND `/bin/service`
  IS THE LEVER.** `service [list] | status <name> | start <name> | stop
  <name> | reload`. The READ half asks init nothing once the file
  exists -- it reads `/run/init.status`, one line per service, because
  init is the only thing that can say a service is down ON PURPOSE (the
  process table shows an absence, and an absence cannot tell `stopped`
  from `crash-loop` from "never declared"). That file is PUBLISHED ON
  DEMAND -- nothing until a doorbell has arrived, so the first reader
  rings it -- and only on a SETTLED pass, never while a service is in a
  backoff or yet to announce itself. The WRITE half appends `<verb> <name>` to `/run/init.ctl`
  and sends `SIGHUP`, which is runit's `supervise/control` plus SysV's
  `kill -HUP 1`; D-Bus and a FIFO both need transports this system has
  not got. Five things to know:
  - **THE SIGNAL CANNOT BE THE MESSAGE AND THE FILE CANNOT BE THE
    SIGNAL.** A signal carries no payload and a handler may do nothing
    but set a flag; a file written while a service is running is not
    read, because init BLOCKS in `waitpid(-1)` until something dies.
  - **`sys_waitpid()` RETRIES `-EINTR` AND CANNOT BE THE WAIT.** Use
    `sys_waitpid_intr()` for anything whose reason to wake may not be a
    child. The retry is right for a shell and it silently swallowed the
    whole doorbell: init slept on with the flag its handler had just set
    unread, and `service stop` did nothing with no error anywhere.
  - **AN ADMIN STOP IS ITS OWN FLAG AND OUTRANKS `Restart=`,
    `always` INCLUDED** -- a stopped service is SIGTERMed, so it exits
    `128 + SIGTERM`, which every restart policy reads as a failure.
    `stop` (undone by `start` or a reboot) and DELETING the descriptor
    (systemd's `disable`, survives a reboot) stay different requests.
  - **`/tmp` IS NOT `/run`, so init CLEARS BOTH FILES at startup**, and
    before it spawns anything -- `/run` is not emptied at boot here, so
    a request left by a machine that lost power would be obeyed and last
    boot's status read as this boot's. Ordering them ahead of the first
    spawn was ALSO believed to matter because a write during the
    desktop's startup appeared to wedge the compositor; that was wrong --
    the stall was `serial_putc()` waiting on a stalled COM1 consumer (see
    this file's entry on queued log output). The remaining reason to
    publish on demand stands on its own: there is no tmpfs here, so a
    status rewritten every pass is a real disk transaction per pass on an
    idle machine.
  - **A DESCRIPTOR MUST APPEAR WHOLE**: init rescans on ANY filesystem
    change, so a file built line by line in `/etc/services.d` can be
    read half-written -- and a half-written `After=` names a service not
    loaded yet, which init IGNORES correctly and then starts the service
    in the wrong order, looking like an ordering bug. Write it elsewhere
    and `mv` it in.

- **INIT CANNOT BE KILLED BY A SIGNAL IT HAS NOT CAUGHT, and the guard
  is in `do_default_action()` rather than only in `scheduler_kill()`.**
  Linux's `SIGNAL_UNKILLABLE`. `scheduler_kill()` had refused pid 1
  since init existed, and signals then added a SECOND way to terminate a
  process that does not go through it: when the victim is the process
  about to be resumed, the default action takes SYS_EXIT's path
  instead. So `kill 1` killed init -- the desktop was reparented to the
  kernel and orphans stopped being reaped, silently. Two halves worth
  keeping: init still CATCHES what it installs a handler for (which is
  what `service` depends on), and a FAULT in init still kills it,
  because a fault is delivered through `signal_deliver_fault()` and
  never reaches the default action -- Linux's `force_sig()`, same
  reasoning. **When a subsystem gains a second implementation, re-read
  every guard named after the first.**

- **`ps` is a REAL `/bin` PROGRAM, not a builtin** (`userland/utils/ps.c`,
  over `SYS_PROC_INFO`) -- pid, ppid, state, cumulative CPU, memory,
  name, with `--tree`. One thing worth knowing. **kfmt's numeric width
  ZERO-pads** -- `%5u` of 1 is `00001`, so a right-aligned column means
  formatting the number first and padding it with `%5s`.

- **`SYS_WNOHANG` exists, and the bug that produced it is the lesson.**
  `SYS_WAITPID` BLOCKS -- its own first ABI line says so -- and a
  per-frame reap that used it parked the desktop on the first client
  that did not immediately exit, silently and forever. Use
  `sys_waitpid_nohang()` for any "has it finished?" poll, and note it
  has NO retry loop on purpose: `SYS_RETRY` is the answer there ("still
  running"), not a signal to ask again.

## A PER-PROCESS FIELD IS SET AT EVERY PLACE A PROCESS IS MADE -- SPAWN, THREAD AND FORK -- BECAUSE A SLOT IS REUSED

`procs[]` slots are recycled, lowest free first, and a new process
starts with whatever its slot's LAST tenant left in any field nobody
writes. There are three creation sites in `kernel/proc/sched_fork.c` --
the spawn path, thread creation and fork -- and a new field needs a
line in all three (or an explicit reset helper like
`signal_state_reset()`), plus one in `scheduler_test_park()` if a
KTEST fabricates slots.

`prio` is the case that shipped. Nothing set it at creation, so a
program started after a `-10` driver exited ran at `-10` without asking,
and a strict-priority scheduler then let it starve everything below it.
It read like a driver A/B result that made no sense. The class fields
that replaced it (`nice`, `policy`, `rt_prio`, ...) are all written by
one helper, `sched_class_reset()`, at all three sites, and `prio_test`
covers the reuse through a real spawn, since only a real spawn reuses a
slot.

## THE KERNEL STORES NO ENVIRONMENT, AND `SYS_SPAWN` TAKES A STRUCT

`SYS_SPAWN`'s argument is `RDI = &struct spawn_msg`
(`abi/syscall_abi.h`): path, args, env, `stdout_fd`, `stdin_fd`, `pgid`
and `flags`. It outgrew three registers when the environment arrived,
and became a struct rather than a second syscall number so there stays
one spawn with one shape -- which is what has since absorbed the
process group, the flag word and the second stream with no new syscall.
The `reserved`-must-be-zero field this section used to describe is
gone: `pgid` took its place, so the old check became a range check on a
real value.

**The environment is passed EXPLICITLY on every spawn and the kernel
keeps none of it.** That is `execve()`, and libsys's `sys_spawn()` --
which passes `environ` for you -- is `execv()`. Inheritance is a
LIBRARY convention here, exactly as on Unix; see `docs/decisions.md`
for why a kernel that inherited would need a second syscall to express
the one case everybody wants.

Three things follow that are easy to trip over:

- **`environ` lives in `userland/libs/rt/` (libsys), not in tolibc**, because
  crt0 is libsys and argc/argv/envp arrive together. `<stdlib.h>`'s
  `getenv`/`setenv` are the C API over that same pointer.
- **A program started by the ring-0 shell's `run` has NO environment**,
  correctly: its parent is not a ring-3 process and has none to pass.
  Do not "fix" this in the kernel.
- **The blob is `"K=V\0K=V\0\0"`, not a `char **`** -- one validated
  copy instead of a walk through user memory, the same shape `args`
  has. Oversized is refused with `E2BIG`, never truncated.
- **A NULL `env` to `sys_spawn_flags()`/`sys_spawn_group()`/
  `sys_spawn_env()` is an EMPTY environment, not an inherited one** --
  only `sys_spawn()` and `sys_spawn_opts_init()` fill in `environ`.
  The Terminal and `telnetd` both passed 0 and gave every shell no PATH,
  unseen until GCC's driver needed PATH to find `cc1`. Pass `environ`
  unless emptiness is the point.

`init` reads `/etc/environment` at boot (`NAME=value`, the shared /etc
parser; `PATH=/bin:/usr/bin` and `HOME=/` as shipped, and the fallback
when the file is missing), and being pid 1 is what makes that the whole
system's environment -- bar a `User=` service's `HOME`, `USER`, `LOGNAME`
and `SHELL`, which come from its `/etc/passwd` line.

## A SPAWN NAMES THE CHILD'S fd 0 AND fd 1, AND A SOCKET IS ACCEPTED ON BOTH

`struct spawn_msg`'s `stdin_fd`/`stdout_fd` are a pipe end or a
CONNECTED SOCKET this process owns, or -1 to leave what inheritance
gave. Both are installed after `fd_inherit()`, so they win. In ring 3
the entry point is `sys_spawn_opts()` with a `struct sys_spawn_opts` --
the header's own note said the next capability had to go in a struct
rather than a seventh parameter, and this is it; every older
`sys_spawn*()` signature is unchanged and built on top.

**NAMED IN THE SPAWN RATHER THAN `dup2`'d BEFORE IT, because there is
no fork here to redirect inside.** Unix inetd does the `dup2` in the
child between `fork()` and `exec()`; a spawn returns a process that is
already running, so a parent doing it beforehand has to point its own
fd 0/1 at the connection and put them back -- and anything it prints in
between goes to the client. `posix_spawn`'s `file_actions` is the same
answer to the same problem.

**fd 2 is deliberately NOT redirectable this way.** It stays the kernel
log, so a spawned handler's diagnostics reach `dmesg` rather than the
client.

**An fd of the wrong kind is REFUSED (-EBADF), not ignored** -- a child
silently starting with the console on fd 0 is the failure nobody
notices. `spawn_std_desc()` in `kernel/proc/proc_syscalls.c` is the one
place that decides.

`/bin/inetd` is what this exists for: a connection per child process,
which makes a handler an ordinary FILTER (`inetd -p 7 /bin/cat` is an
echo server) and gives every connection its own reader, so no
connection's retransmission timers are left to the idle loop.
`/bin/httpd -1` serves one connection on fd 0/1 and exits.

## A SERVICE'S STDOUT IS A LOG RECORD TAGGED WITH ITS NAME, AND `SPAWN_FD_LOG` IS HOW A SPAWN ASKS FOR IT

`SPAWN_FD_LOG` (-2) in a spawn's `stdout_fd` gives the child a
description with `applog_fd_ops`: everything it writes to fd 1 becomes
one record in the APPLICATION ring (`api/applog.h`), tagged with the
child's own name. `logd` drains that ring alongside the kernel's and
writes both to `/var/log/saunaos.log`, so `log -u netd` is everything
`/bin/netd` printed.

**IT IS A SENTINEL, NOT AN fd.** It is not looked up, holds no resource,
cannot fill and cannot block its writer. A pipe per service would do all
four wrong ways round: `PIPE_MAX` is 8 KERNEL-WIDE, against six services.
Only `stdout_fd` accepts it -- there is nothing to read back from a log.

**THE GUARD IS `!= -1`, NOT `>= 0`.** `-1` is the only value meaning "the
console"; every other negative is a sentinel or a mistake, and an unknown
one is REFUSED (-EBADF). Written as `>= 0`, `sys_spawn()` swallowed the
sentinel silently and the service printed to the console with nothing
logged and nothing refused.

**THE TAG IS THE KERNEL'S**, read from the writer's scheduler slot in
`sys_write()`. A caller-supplied tag would be forgeable, which is the
whole value of `log -u`. It truncates `PROC_NAME_MAX` (24) to
`APPLOG_TAG_MAX` (16).

**A RECORD IS A WRITE, NOT A LINE, AND `eol` IS WHAT MAKES THAT USABLE.**
Plenty of programs build one line from several writes (`cmd_fail_err()`
sends five), so each record says whether its write ENDED a line and
`logd` joins fragments until one did -- per TAG, since two processes
interleave freely and joining by arrival splices one program's line into
another's. Assuming `stdio` buffering made this a non-issue is what
shipped `netd`'s one DHCP failure as five log lines.

**THE RING IS SEPARATE FROM klog ON PURPOSE**: a chatty program must not
be able to evict kernel evidence, which is the failure `logd` exists
because of. It is 64 records -- a BUFFER in front of a one-second poll,
not a history; the history is the file. A reader compares the sequence it
wants against the `oldest` every `QUERY_APPLOG` record reports, so a gap
is visible and `logd` says how many lines it lost.

**ITS `write` OP IS WHAT MAKES IT A LOG** (`applog_fd_ops`,
`kernel/core/log_fd.c`): a description is only as writable as its ops
say, which is why the kind once shipped logging nothing -- it had a
description and no route to a write. `docs/decisions.md` has the rest.

**INIT SPAWNS EVERY SERVICE THIS WAY** unless its descriptor says
`StandardOutput=inherit`, which is systemd's default and its opt-out.
`tosh` is the only descriptor carrying the opt-out; an interactive shell
whose prompt went to a log file would answer nothing.

## A SIGNAL SETS A BIT; THE KERNEL ACTS ON IT WHEN IT IS SAFE TO.

`abi/signal_abi.h` for the numbers, `kernel/include/kernel/signal.h` for the policy,
`docs/design/signals-design.md` for the staged plan, every stage of which is
built. Twelve signals, POSIX's numbers, no realtime signals, no
queuing.

**The one idea: SENDING AND ACTING ARE DIFFERENT MOMENTS.** A signal
can be raised from anywhere -- another process's syscall, a fault, the
keyboard IRQ -- and terminating a process means freeing page tables and
kernel bookkeeping, which calls the heap. Doing that from an interrupt
that landed inside somebody else's `kmalloc` corrupts it. So sending
only ever sets a bit (and wakes the target if it is parked, by REWINDING
its syscall, so it gets somewhere useful), and acting happens **only when
the trap being handled came from RING 3**. That condition is the whole
safety argument: if the CPU was executing ring-3 code, the kernel held
nothing on anybody's behalf. It is where Unix delivers, for the same
reason.

**TWO DELIVERY POINTS, and both are load-bearing** (each was confirmed
by disabling it and watching a different check redden):

- **At syscall entry**, before the handler runs -- so a process's own
  next syscall is a delivery point it always reaches. Without it,
  whether a woken process died of its signal or exited 0 first was a
  race, and the exit path zombies the slot, making the pending bit
  unreachable forever. Linux does the same from the other direction: a
  fatal signal pending means the syscall returns without doing anything.
- **At the end of the trap**, which is what reaches a process that makes
  no syscalls at all -- a spinning loop, interrupted by the timer.

It cannot be at the TOP of `isr_dispatch` for hardware IRQs: an IRQ must
reach its handler to be acknowledged to the PIC, and returning early
from one stops interrupts for the rest of the boot.

**A PENDING BIT MEANS THERE IS SOMETHING TO DELIVER** -- it meant the
stronger "the process must die" until handlers landed, and
`api/scheduler.h` records what each of its three readers turned out to
be. An ignored signal is still DROPPED at arrival rather than queued
(POSIX's rule for `SIG_IGN`), so a set bit is never a no-op; but whether
it terminates the process or calls one of its own functions now needs
the action table.

**AND `pending` IS NOT `deliverable`.** A signal blocked while its own
handler runs is pending and cannot be acted on. Anything deciding
whether to bother must ask `scheduler_signal_deliverable()`; asking
`_pending()` is how a handler's own `SYS_SIGRETURN` got swallowed at the
syscall-entry delivery point and the restorer ran into its `ud2`. See
`docs/decisions.md`.

**`SIGKILL` does not go through any of it** -- it terminates
immediately, from the sender. That is what makes Force Quit trustworthy
against a process wedged in its own loop, and it is why the INTR key
sends `SIGINT` instead: `SIGKILL`'s teardown is not IRQ-safe.

**AND STOP/CONTINUE DELIBERATELY DO NOT GO THROUGH ANY OF IT** --
`SIGSTOP`, `SIGTSTP` and `SIGCONT` are applied AT SEND TIME, by the
sender, and never reach the pending set. The invariant above is why:
suspending is not a kind of dying, so teaching `pending` to mean two
things would cost every reader of it a policy lookup. And it is safe
where a termination is not -- a stop flips one byte of scheduler state,
allocating nothing and freeing nothing, so it is IRQ-safe in the way
`SIGKILL` is not, which is what lets `Ctrl-Z` work from the keyboard
handler.

**What that buys, and what it costs.** A stop reaches a process wedged
inside a kernel path exactly as reliably as a running one, which is more
than `SIGTERM` can say. The cost is the mirror image: a `SIGTERM` to a
STOPPED process does nothing until somebody continues it, because
delivery happens on a return to ring 3 and a suspended process does not
make one. POSIX behaves identically, and `SIGKILL` is the exception here
as there.

**STOPPED IS A FLAG BESIDE THE STATE, NOT A FIFTH `enum sched_state`.**
A process suspended while parked on a pipe has to come back to that
pipe, so a real state would have to remember which state it displaced
and what channel that state was waiting on -- bookkeeping for a
transition nothing here can exercise, because there are no interruptible
syscalls to wake a blocked process into a stop. As a flag it composes
with every state for free: **one line in `find_next_runnable()`** honours
it, a wake still lands and leaves the slot READY-but-stopped, and
`SIGCONT` is one clear. Linux makes it a state (`TASK_STOPPED`) because
it CAN wake an interruptible sleeper to stop it promptly; that is the
decision to revisit when interruptible syscalls land here.

**AND EVERY TEST OF IT THAT READS THE FLAG IS BLIND.** Deleting that one
line in the picker -- so a "stopped" process carries on running -- left
five of six KTESTs green, because they all assert on
`scheduler_test_state()`, which reads the flag the bug does not touch.
The sixth spawns `/tests/spin_test` and asserts its `cpu_ns` does not
advance. **Progress, not bookkeeping**, is the only thing that can see
this class of bug, and the same rule applies to anything else the
scheduler decides.

**"NOT THE RUNNING PROCESS" AND "NOT THE LOADED ADDRESS SPACE" ARE
DIFFERENT QUESTIONS**, and conflating them leaked an entire address
space per signal before it was noticed. `switch_to_kernel()` hands the
CPU back to the kernel context WITHOUT changing CR3, so a victim the
scheduler just switched away from is still what CR3 points at --
and `syscall_process_kill_cleanup()`, which can only ask the second
question, refused the teardown and logged it. Ask the first, then move
CR3 to the kernel's before killing.


**A SIGNAL WAKE REWINDS THE SYSCALL, AND THE ONE INSTRUCTION BEFORE
THE RE-ISSUE IS A WINDOW** (found 2026-09-10, when the I/O APIC
changed interrupt timing enough to land in it about one full suite in
two). A signal that wakes a parked process puts its RIP back on the
`syscall` so the syscall-entry trap can fail the call with `-EINTR`
or restart it. A hardware interrupt arriving before that instruction
executes reaches the OTHER delivery site, where a trap is "finished"
-- and a handler pushed there returns into the syscall, which then
runs as if nothing had happened. `sched_proc.syscall_reissue` records
the window: set by the wake, cleared at the next syscall entry, and
honoured by `SIG_BEFORE_REISSUE` in `push_signal_frame()`, which steps
RIP OVER the pending `syscall` for `-EINTR` and leaves it for
`SA_RESTART`. `signal_test`'s "without it: the interrupted read fails
with EINTR" is the check, and only the full suite reaches the window.

**A SIGNAL FRAME CARRIES THE FPU STATE, ONLY AN INTERRUPTED CALL MAY
FAIL WITH `-EINTR`, AND DELIVERY ASKS THE DISPOSITION AGAIN** (audit
area 6, 2026-11-14; `tests/sigstate_test`). `struct sigframe` ends in an
FXSAVE image: every XMM register is caller-saved, so any C handler may
change them; the handler starts from the clean state and sigreturn
restores the image with MXCSR masked to the CPU's MXCSR_MASK (a reserved
bit would fault the kernel's FXRSTOR). At syscall entry, a call no signal
wake rewound (`SIG_FRESH_SYSCALL`) has never waited and is made again
after the handler whatever `SA_RESTART` says; only the rewound one
(`syscall_reissue` set) takes `-EINTR`. And `signal_deliver_pending()`
drops a signal whose disposition is NOW `SIG_IGN` or an ignoring
`SIG_DFL` -- a SIGCHLD left pending under a block and a handler killed
the process when it was reset to the default. `scheduler_signal_raise()`
tests the target and acts with interrupts off, as a park does.

## A CHILD'S DEATH RAISES SIGCHLD, AND THE NOTIFICATION HAS ONE HOME.

`notify_parent()` in `kernel/proc/sched_exit.c`. Every death goes through
it, and it does two things that look alike and are not: it WAKES a
parent parked in `SYS_WAITPID` on that child's channel, and it SENDS
`SIGCHLD` to the parent whether or not one is parked.

**ONE HELPER BECAUSE THERE ARE TWO DEATHS.** A process leaves through
`scheduler_on_exit()` when it goes under its own power and through
`scheduler_kill()` when somebody else ends it -- and this file has
already paid for treating those as one path: the memory-freeing that
lived only in the exit path leaked every kill for months. So the
notification lives in exactly one function that both call, which is the
only arrangement where a third kind of death cannot silently skip it.
Linux funnels the same way, through `exit_notify()` ->
`do_notify_parent()`.

**IT COSTS NOTHING FOR A PARENT THAT NEVER ASKED.** `signal_send()`
drops a default-ignored signal with no handler installed before it
reaches the pending set, so init, the desktop and every GUI client pay
one call and one compare per child death and are otherwise untouched.
That is exactly why Unix made `SIGCHLD`'s default "ignore": it is what
lets the kernel send one on every exit without every program having to
learn about it first.

**THE TEST IS "IS THERE A HANDLER", NOT "IS IT IGNORED", and the
inverse sat in `signal_send()` unexercised until something sent one.**
The branch read `!scheduler_signal_ignored()`, which drops the signal
for a process that installed a HANDLER and lets one through for a
process that set `SIG_IGN`. `SIGCHLD` is the only signal that can reach
that branch -- stop and continue return above it, everything else
terminates -- and nothing sent a `SIGCHLD`, so the inversion was
invisible. **A branch only one caller can reach, with no caller, is
untested code that reads as tested**; the first check that asked a
handler to run found it in one run.

**EXIT ONLY -- NOT STOP, NOT CONTINUE**, which is a deliberate
difference from POSIX (which sends `SIGCHLD` for those too, absent
`SA_NOCLDSTOP`). A stop is already reported to a waiter that asked for
it, through `SYS_WUNTRACED`'s `SIGNAL_STOP_BASE`, and that waiter is the
only consumer there is. A second, asynchronous route to the same news
would mean raising a pending bit from the keyboard IRQ that delivers
`Ctrl-Z`, for a fact nothing reads. Revisit if something ever needs to
hear about a suspension without asking.

## A HANDLER IS RING-3 CODE, AND THE KERNEL BORROWS ITS STACK TO CALL IT.

`abi/signal_abi.h` for `struct sigaction` and the frame,
`kernel/proc/signal.c` for the build and the restore,
`userland/libs/rt/sigtramp.c` for the two instructions in the middle.
`sys_signal()` in `userland/libs/rt/sys.h` is what a program actually calls.

**THE SHAPE, once:** the kernel pushes a `struct sigframe` onto the
process's own stack (below the 128-byte SysV red zone, aligned so the
handler is entered as if by `call`), points the trapframe at the handler
with the signal in RDI, and puts the RESTORER in as the return address.
The handler returns normally; the restorer issues `SYS_SIGRETURN`; the
kernel copies the frame back over the trapframe. That is x86-64 Linux's
`SA_RESTORER` exactly -- `docs/decisions.md` has why, and why the vDSO
alternative was not taken.

**Four things that bite.**

1. **THE RESTORER MUST NOT TOUCH THE STACK.** The kernel finds the frame
   at `RSP - 8` and nothing else -- no magic scan, no search. That is
   why `sigtramp.c` is `__attribute__((naked))`: a C function is
   entitled to a prologue, and one appearing later (a new line, a build
   without frame-pointer omission) would silently point the kernel at
   the wrong eight bytes.
2. **A SIGNAL IS BLOCKED INSIDE ITS OWN HANDLER, and the mask is the
   only thing that does any blocking.** There is no `sigprocmask`.
   Entering the handler sets the bit and `SYS_SIGRETURN` clears it,
   which is POSIX's default (`SA_NODEFER` turns it off elsewhere) and is
   load-bearing rather than tidy: without it a repeated signal
   re-enters and walks a 4-page user stack into its guard. The blocked
   signal is DEFERRED, not dropped -- it is delivered again the moment
   sigreturn clears the mask.
3. **`SYS_SIGRETURN` DOES NOT RESTORE CS, SS OR PRIVILEGED RFLAGS.** The
   frame lives on the user stack and a program can scribble it, so the
   selectors are reimposed and RFLAGS is masked to the condition codes.
   `scheduler_signal_set_blocked()` forces `SIGKILL` and `SIGSTOP` out
   of any mask for the same reason -- an edited frame must not be able
   to make a process unkillable.
4. **A FAULT WITH NO HANDLER STILL PRINTS THE FULL REPORT.** Catching
   `SIGSEGV` is a deliberate act; every process that has not done it
   crashes exactly as it always did. A fault is delivered
   synchronously, is NOT restartable (returning re-executes the faulting
   instruction), and a fault inside its own handler falls through to the
   teardown -- Linux's `force_sig`, detected by the blocked bit rather
   than a counter. **A stack overflow is the one fault a handler cannot
   catch**: the frame goes on the faulting stack and there is no
   `sigaltstack`.

**AND `SA_RESTART` IS THE ONLY REASON THE WAKE PATH LOOKS ODD.** A
signal wakes a process parked in a syscall by rewinding RIP over the
`syscall`, not by returning `-EINTR` -- so the handler runs BEFORE the
call reports anything, which is the order POSIX describes and the only
order in which a restart can exist. Only the syscall-ENTRY delivery
point may restart; the trap-tail one must not, or a completed syscall
runs twice. The two call sites pass an explicit `at_syscall_entry` for
exactly that reason. See `docs/decisions.md`.

## A PROCESS GROUP IS AN INT, AND SPAWN TAKES IT.

Every live process is in exactly one group; a group is a field compare,
not an object. A child inherits its spawner's unless `SYS_SPAWN`'s
`pgid` says otherwise: `PGID_NEW` leads a new one, a positive value
joins that one, 0 inherits.

**AT CREATION RATHER THAN THROUGH A LATER `setpgid()`, and that is the
point.** `SYS_SPAWN` returns a process that is ALREADY RUNNING, so
between the spawn and any regrouping there is a window where a Ctrl-C
signals the wrong group. POSIX lives with the equivalent window by
having both sides of a `fork()` call `setpgid()`; with no fork there is
no second side, so the window would be unfixable rather than merely
awkward. `posix_spawn`'s `POSIX_SPAWN_SETPGROUP` is the same answer.

**`SYS_SETPGID` still exists for the one case spawn cannot express**: a
process naming its OWN group (`setpgid(0, 0)`), which `/bin/tosh` does
so that a shell started by init does not put init's group in front of
the console -- and for `fork()`, whose two sides both call it (tosh's
subshells). **A group with only an unreaped zombie in it can still be
joined**, as in POSIX: a forked pipeline stage joins after the fork,
and `true | (sleep 30)`'s `true` may be gone by then.

## THE CONSOLE HAS AN OWNER AND A FOREGROUND GROUP, AND THE INTR KEY IS TEMPORARY WHERE IT IS.

`kernel/include/kernel/tty.h`. The owner is the first process to read fd 0; the
foreground group is what `Ctrl-C` interrupts, moved by `SYS_TCSETPGRP`
and settable only by the owner. Setting an owner puts that owner's own
group in front, so the console is never in the state "owned, with
nothing in front" -- in which a Ctrl-C would have nowhere to go.

**INTR HAS TWO OUTCOMES AND BOTH ARE RIGHT.** With a job in the
foreground (a group that is not the owner's own) the discipline signals
the group and the keystroke is DISCARDED, which is what a line
discipline does with INTR. With no job it signals nothing and the byte
goes through, so `Ctrl-C` at a prompt still abandons the line -- the
same `KLINE_CANCEL` both shells have always had.

**THE RECOGNITION USED TO LIVE IN THE KEYBOARD DRIVER AND NO LONGER
DOES.** This section said it "should not", that on Unix it is a line
discipline's job, and that the decision would move when a discipline
existed. It did: `kernel/tty/ldisc.c`. The driver produces keystrokes;
the TERMINAL decides what one MEANS -- which is what lets a Terminal
window have the same `Ctrl-C` as the physical keyboard rather than a
second answer to the same question. See `docs/design/tty-design.md`, and
**this section is now about the console specifically: the state it
describes is per TERMINAL**, reached through `tty_owner()` /
`tty_fg_pgid()` with the console-shaped names kept as one-liners over
tty0.

## A THREAD IS A SLOT WHOSE `tgid` NAMES SOMEBODY ELSE.

`kernel/proc/scheduler.c`, created in `sched_fork.c`. There is no thread object and no second kind
of scheduler entity: `SYS_THREAD_CREATE` takes another `procs[]` slot
and points it at the caller's address space. `tgid != pid` is the whole
definition of "this is a thread" -- Linux's, where `clone(CLONE_VM |
CLONE_FILES | CLONE_SIGHAND)` produces another `task_struct` and the
kernel has no idea it made something people call a thread. Windows NT
made the opposite call (`KTHREAD` inside `EPROCESS`, two objects from
the start); SaunaOS followed Linux because every `procs[]` walk, every
`kill`, every wait channel and every kernel stack already keys on a slot,
and a second entity type would have had to be threaded through all of
them.

**WHAT FOLLOWS THE GROUP, AND WHAT FOLLOWS THE SLOT.** The group owns
the address space, the fd table, the heap, the cwd, the parent link and
the process group. The slot owns the kernel stack, the FP state, the
trapframe, the signal disposition table and the thread pointer. The fd
table needed no change at all: it is keyed by CR3 (`syscall_fd.c`), so
sharing an address space shares the descriptors for free -- which is the
best evidence that keying it that way was right.

**THE PROCESS DIES AS A WHOLE.** `SYS_EXIT` from any thread, a fault in
any thread, and `SYS_KILL` naming any tid all end every thread in the
group -- POSIX's `exit_group`, and not a policy choice: there is one
address space and the teardown destroys it, so a surviving thread would
be resumed into unmapped memory. A tid is therefore not separately
killable and `scheduler_kill()` redirects one to its leader; `tkill(2)`
is the call that would be different, and there is none.

**A THREAD IS NOT A CHILD.** Its `ppid` names its leader so `ps --tree`
can nest it, and every walk over a process's children skips it --
`scheduler_poll_any()`, `reparent_children()`, `scheduler_stop_report_any()`.
`waitpid()` must never hand a process one of its own threads (Linux
spells this `__WNOTHREAD`); `scheduler_thread_poll()` is how a thread is
collected instead.

**WHICH CALLS MEAN THE PROCESS.** `scheduler_current_pid()` is the
THREAD and `scheduler_current_tgid()` is the PROCESS, and they were equal
everywhere until this landed -- so every existing caller kept working and
the ones that meant "which program is this" had to be moved over one at a
time: a window's owner, a terminal's owner, a child's parent,
`getpid()`, `setpgid(0, ...)`, and (2026-10-13, after it cost the Web
Browser's network process its clients) who may open a shared memory
object and who created it. The rule for a new caller is the question
it is really asking -- and a PERMISSION is always the process's. A window belongs to a program, so a second thread of
it must find the same windows rather than a fresh, empty client.

**THE STACK IS RING 3's.** `SYS_THREAD_CREATE` takes an entry point and a
stack top and allocates nothing, which is `clone(2)`'s shape rather than
`pthread_create()`'s. Everything with a malloc in it -- the stack, the
TLS block, the return value, the descriptor -- is `userland/libs/libc/pthread.c`.
Two consequences are worth knowing before writing threaded code: a thread
stack is its own mapping with **one `PROT_NONE` guard page** below it (a
frame bigger than a page can step over it), and a
**detached thread's stack is freed by a LATER `pthread_create()`**, not
at its exit: nothing can free memory a dying thread is still standing
on, so the kernel zeroes its `SYS_SET_TID_ADDRESS` word once it is off
the stack (Linux's `clear_child_tid`), and the next create reaps it.

**SIGNAL DISPOSITIONS ARE PER THREAD HERE**, where POSIX makes them per
process and only the MASK per thread. A new thread inherits a copy of its
creator's table, so `signal(SIGINT, h)` before a `pthread_create()`
behaves as POSIX describes; what differs is a `sigaction()` in one thread
after the fact, which the others do not see. Sharing the table needs an
indirection through the leader on every delivery path, and nothing here
has wanted it yet.

## THE THREAD POINTER IS FS.base, AND THE SCHEDULER RELOADS IT.

`kernel/arch/x86_64/tls.c` writes the MSR; `switch_to()` calls it on
every switch. It has to: `iretq` reloads CS and SS and leaves the hidden
segment bases exactly as they were, so without this every thread would
read the last-scheduled thread's `__thread` storage -- silently, since
the addresses are all valid.

**THE KERNEL OWNS ONE NUMBER AND RING 3 OWNS EVERYTHING BEHIND IT.**
`SYS_SET_TLS` is `arch_prctl(ARCH_SET_FS)` with a name that says what it
does; the layout is `userland/libs/rt/tls.c`'s, built from symbols
`userland/libs/rt/link.ld` exports. That division is glibc's.

**THE LEGACY LOADER HAS A THREAD POINTER TOO.** A process run by
`elf_run.c` has no slot to keep one in, so it goes in the kernel
context's own (`kernel_fs_base`, reloaded by `switch_to_kernel()`) -- the
same two-owners-one-representation shape the heap and the cwd have.
Refusing instead, which it did for one build, kills every ring-3 program
in `crt0`: errno is a `__thread` variable now, so a program with no
thread pointer faults on its first failing call.

## A SPAWNED CHILD IS HELD UNTIL THE SPAWN HAS FINISHED SETTING IT UP

`scheduler_spawn_group()` leaves the child READY, and the syscall that
called it can be preempted, so anything `sys_spawn()` does to the child
AFTER -- `SPAWN_SETSID`'s session and controlling terminal,
`SPAWN_FOREGROUND`'s foreground group -- can land after the child has
already run and asked (`tests/ctty_test`: `getsid()` answered the
parent's session). Such a spawn arms `SPAWN_STOPPED`'s hold and
`scheduler_continue()`s the child once the steps are done. A new
after-the-spawn step joins that `hold`, or is applied in the spawn
itself before the child is marked READY, as the sandbox and the trace
arms are.

## AN EXIT GIVES ITS TABLES UP BEFORE IT FREES THEM, AND SWITCHES WITH INTERRUPTS ALREADY OFF

Three rules for the path that ends a process or thread
(`kernel/proc/sched_exit.c`), each from a window that was reached with
interrupts on inside a syscall (the default since 2026-11-14):

- **`sched_switch_begin()` before `scheduler_preempt_enable()`** where a
  ZOMBIE (or freed) slot switches away. A tick between them rotated the
  slot back to READY (`tests/exitrace_test`).
- **Nothing runs on an address space once its teardown begins.** The
  other threads -- in ring 3, or the exit would have been deferred -- are
  released first, and the group's slots set `pml4_phys` to 0 before the
  tables are freed; `switch_to()` loads the kernel's tables for 0 and
  stops on a slot whose tables are already free
  (`SWITCH INTO A FREED ADDRESS SPACE`; `tests/grouprace_test`).
- **A thread PREEMPTED inside a syscall holds kernel frames** just as one
  parked mid-call does (`preempted_in_kernel`), so a kill or a group exit
  defers its death to the way out rather than orphaning the lock it holds
  (`tests/killrace_test`). Test and act under the guard.

## A SIGNAL CAN BE BLOCKED FROM RING 3 NOW, AND `sigsuspend` IS THE ONE WAIT THAT IS NEVER RESTARTED

`SYS_SIGPROCMASK` and `SYS_SIGSUSPEND` expose the per-process mask the
kernel already kept for handler re-entry. `SIG_BLOCK`/`SIG_UNBLOCK`/
`SIG_SETMASK` are Linux's values; SIGKILL and SIGSTOP are DROPPED from
whatever is asked for rather than refused, in
`scheduler_signal_set_blocked()` -- the one write every path goes
through, because sigreturn restores this mask from a struct on the USER
stack and a program that scribbles its own frame must not become
unkillable.

**The trap is the restart.** Every other blocking call is woken by
rewinding RIP over the `syscall` so it re-runs; `sigsuspend` re-run
re-parks with the same mask and its caller never gets to look at what
the handler set -- a shell's wait loop hangs there, in a
legitimate-looking `block(signal)`, with nothing in the log.
`SCHED_WAIT_SIGNAL` is the exception, and it is carried by the wait
REASON rather than per syscall as Linux's `ERESTARTNOHAND` is.

Three things a session touching this must not undo, each found by a test
rather than by reading (`docs/decisions.md` has the full argument):
the mask is unwound in TWO steps so the handler runs under the suspend
mask while sigreturn restores the pre-suspend one; the unwind must not
fire while the process is still `SCHED_BLOCKED`, because the trap that
parked it runs its own tail afterwards; and the wait channel must not be
the process slot's own address, which `scheduler_wait_chan_pid()`
already owns and a child's exit wakes with `SYS_RETRY`.

## A RESIZE IS A SIGNAL, AND ONLY WHEN THE SIZE ACTUALLY MOVED

`SIGWINCH` is 28, POSIX's number, and its default action is to be
IGNORED -- the second signal here with that default, beside `SIGCHLD`,
and for the same reason: both are raised by the system rather than at
anybody's request, so a program that has never heard of them must not
die of one. `default_terminates()` in `kernel/proc/signal.c` is the one
place that says so.

`tty_set_winsize()` raises it on the terminal's foreground GROUP, as
`SIGTTIN` is raised: a pipeline is resized, not a process.

**AND ONLY WHEN THE ROWS OR COLUMNS ACTUALLY CHANGED.** A terminal
emulator calls `SYS_TCSETWINSZ` on every window event it gets -- the GUI
Terminal calls it from `on_draw`, because that is the first moment the
surface exists and because the FONT can change without the window doing
so. An unconditional signal would interrupt the foreground program's
blocking read once per frame of a drag.

The pairing that makes it cheap: `signal_send()` drops a signal whose
default is to be ignored when the target has installed no handler, so a
window drag wakes only the processes that asked to know.

## A LINE LONGER THAN THE TERMINAL IS WIDE NEEDS ROWS, NOT `\r`

`/bin/tosh`'s `redraw()` counted characters and repainted with `\r`
plus spaces, on the reasoning that a ring-3 process cannot reach
`vga_cursor_move()` and fd 1 carries no cursor control. The first half
is still true. The second stopped being true when the TTY layer landed:
both terminals under this shell run `kernel/lib/ansi.c`, so `ESC[J`,
`ESC[A` and `ESC[G` are as available as the `ESC[2J` Ctrl-L already
sends. It counts SCREEN ROWS now and remembers which one the caret was
left on.

**THE TRAP IS THE AUTOMATIC WRAP.** The two terminals disagree about
where the caret sits after a row has been filled to its last column --
the GUI one wraps LAZILY, on the next character written. So nothing in
that repaint may depend on a wrap happening: rows are ended with an
explicit `\n` and the caret is then placed from a row and column the
shell computed itself.

## A SPAWN CARRIES AN ARGV VECTOR WITH A LENGTH, AND THE STRING FORM IS SPLIT AT THE EDGE

`struct spawn_msg.args` has two forms, told apart by `SPAWN_ARGV`: the
whitespace-separated string every older caller passes, and a vector of
NUL-terminated strings `args_len` bytes long, argv[0] first, carried
as-is. The kernel's own representation is the VECTOR: `spawn_from_fs()`
and `elf_build_argv_on_stack()` take one, and the string form is split
in exactly two places on the way in -- `sys_spawn()` for ring 3 and
`scheduler_spawn_env()`/`elf_run_from_fs()` for kernel callers -- by
`elf_argv_from_string()`. A caller with a real `argv` uses
`sys_spawn_opts.argv` and never joins it into a string.

**THE VECTOR IS SIZED BY A LENGTH, NOT BY `env`'s DOUBLE NUL, and that
is the trap.** An argument may be empty, and the empty string IS the
double-NUL terminator -- the first version used `env`'s shape and
`prog "" x` arrived as `prog`, which is the ambiguity Linux's
`/proc/<pid>/cmdline` is known for. An environment entry is never
empty, so `env` keeps its shape. An empty vector is refused rather than
entering `main()` with `argc == 0`, and a vector whose last byte is not
a NUL is refused rather than closed for the caller.

The stack builder has no per-entry array any more: it measures both
blobs, places the SysV block, and writes each pointer as its string
lands -- so `argc` is bounded by the one stack page, not by a
`-Wframe-larger-than` budget that would have capped a globbing shell.

**AND BOTH SIDES TOLERATE THE OTHER BEING OLDER, because a flash once
left them mismatched.** The kernel reads `args_len` only with the flag
set: a binary built before the field passes a shorter struct, and what
lies past it is its stack. libsys retries a spawn the kernel refused
with `-EINVAL` in the string form, argv[1..] joined by spaces, so a new
userland on an old kernel spawns as it always did and only an argument
holding a space is worse off. On 2026-09-10 the laptop had the new
`tosh` on the old kernel and could not run a single command, which
also took away the shell `remote.py flash` needs to replace the kernel.

## A LIST OF PATHS FOR A SPAWN GOES THROUGH `uargbatch()`: ONE SPAWN'S ARGV AND ENVIRONMENT HOLD `SPAWN_ARGS_MAX` BYTES

A spawn's whole argv AND its environment, every string's NUL included,
fit in `SPAWN_ARGS_MAX` bytes (256 KiB) together or the spawn fails with
`E2BIG` -- thousands of desktop paths, but still not a list of any length. A caller handing a
program a list it did not choose the length of (a Delete over a band, a
batch of thumbnails) passes the fixed head and the items to
`base/uargbatch.h`, which runs the program as many times as the list
needs, each argv within what `environ` leaves of the bound
(counted by `uargbatch()` itself, not rt's `sys_env_bytes()`: build.md,
"A shared library never calls an rt function newer than the programs in
use") -- `xargs` against `ARG_MAX`. The
desktop built one argv for its whole selection until 2026-10-23, so a
selection whose paths ran past the bound was refused whole, logged only
as "could not run /bin/trash".

## THERE IS A `fork()` NOW, IT SHARES COPY-ON-WRITE, AND SPAWN IS STILL THE DOOR

`SYS_FORK` (`scheduler_fork()`, `kernel/proc/sched_fork.c`) duplicates the
calling thread into a new slot: the address space through
`vmm_fork_address_space()` -- every present leaf shared, a writable one
with W cleared and `PAGE_COW` (PTE bit 11) set in BOTH, the frame's
refcount raised -- the WHOLE descriptor table (`fd_clone()`; there is
no `CLOEXEC`), the cwd, the group, the dispositions and the thread
pointer; nothing pending, nothing stopped. The parent gets the child's
pid, the child gets 0 in the same trapframe. `docs/design/fork-design.md` is
the design and the table of what is copied.

**Three traps.** A write fault on a PRESENT page reaches
`vmm_fault_in(pml4, va, err)` and is answered only when `err` says
WRITE and the PTE says COW -- it is never handed to `uheap_fault()`,
whose heap branch would map a zeroed frame over live data. The copy
helpers are the second entry: `copy_user()` in the TO_USER direction
un-shares first, because a `read()` into a shared buffer never faults --
and it REFUSES a page whose leaf has no W bit (`vmm_user_phys_for_write()`),
because the identity-map write would otherwise land in a read-only page,
and a read-only page of `/bin` or `/lib` is ONE frame lent to every
process (5de3f7d3 closed a `read()` that rewrote libc for all of them).
Anything that writes a user page by physical address goes through that
same call.
And **a frame the kernel holds a physical pointer into is copied
EAGERLY, not shared** -- a futex waiter is parked on its word's
physical address and the wakeword is written by one, so a parent that
un-shared such a page would leave its waiters keyed to the child's
frame. `scheduler_fork()` pins every parked `wait_chan` of the group
and the wakeword.

**What is not inherited, and why:** a BORROWED mapping outside an SHM
or FILE region (a window buffer, the framebuffer grant, the glyph
tables -- per-pid capabilities, not memory), the futex wakeword, the
strace arm, windows, the sound stream. A parent with a SWAPPED page is
refused (`-EAGAIN`), and a frame with two owners is never a swap
victim (`vmm_set_swap_entry()`), which is the whole reverse map this
kernel has.

## AN EXEC LOADS BEFORE IT TEARS DOWN, TAKES `struct spawn_msg`, AND KEEPS THE SLOT

`SYS_EXEC` (`scheduler_exec()`) takes the SAME message `SYS_SPAWN` does
-- `path`, `args` with or without `SPAWN_ARGV`, `env` -- and refuses
the fields only a child could take (a stream, a group, any other flag).
The new image is built into a FRESH address space by the same
`build_image()` a spawn uses, so a program that cannot be loaded is
reported to a caller that still exists; only then are the descriptors
re-keyed (`fd_rekey()`), the trace followed (`strace_rekey()`), shared
mappings, the wakeword, windows and the sound stream dropped through
the exit hooks, other threads ended, caught signals reset to default
(ignored ones stay ignored), the trapframe rewritten in place, CR3
switched and the old space destroyed -- the exit path's ordering. A
non-leader thread is refused (`-EPERM`) rather than given POSIX's
pid swap. In ring 3: `execv`/`execve`/`execvp`, and `posix_spawn()`
over `sys_spawn_opts()` for everything that is not a ported shell.

## A SCRIPT RUNS BY NAME, AND `#!` IS THE LOADER'S JOB -- NEVER A SHELL'S

`build_image()` (kernel/proc/sched_fork.c) reads the first line before it
tries the ELF loader, so a `#!` file runs identically from a bare name at
either prompt, from `SYS_SPAWN` and from `execve()`. That is Linux's
position -- `binfmt_script`, not bash -- and the reason to copy it is
that the alternative is per-shell: whichever shell remembered to look
gets scripts, and the other reports "not an ELF" on the same file. It is
also why this landed as one change rather than once per shell, with
`tosh` and `dash` gaining it together.

**The interpreter's argv is `[interp, arg?, script, caller's args]`** --
argv[0] is the interpreter AS WRITTEN, and the script's own path arrives
next, which is how the interpreter learns what to open. So a script sees
its own name in `$0` and its own arguments from `$1`, which
`tools/tests/sweep/dash_test.py`'s `shebang-args` case asserts rather than assumes.

Three limits, all of them Unix's rather than ours. The line is read out
of the first 128 bytes (`SHEBANG_MAX_LINE`; Linux's `BINPRM_BUF_SIZE` is
the same number). **There is ONE optional argument, not a word list** --
`#!/bin/dash -e -x` passes `-e -x` as a single argument on every Unix,
and copying that is cheaper than explaining a local difference. And an
interpreter that is itself a script nests at most `SHEBANG_MAX_DEPTH`
times, which is what stops `#!/x` inside a file named `/x` looping the
kernel.

A malformed line -- no interpreter, or one longer than the buffer -- is
treated as NOT A SCRIPT rather than as its own error, so the ordinary
"not an ELF64 binary" reaches the caller instead of a second message
about a file that may simply have begun with `#!` by accident.

**`run` has it too**, because it spawns. Only the legacy
`elf_run_from_fs()` (kernel/proc/elf_run.c), now a KTEST's alone, never
reaches `build_image()`.

## A TERMINAL BELONGS TO A SESSION, NOT TO ONE PID

`tcsetpgrp()` used to require the caller to BE the terminal's owning pid.
That is stricter than POSIX, which keys it on the SESSION, and the
difference is exactly a nested shell: `/bin/dash` started from
`/bin/tosh` is a different process, so it was refused the terminal and
exited at once with `Cannot set tty process group (operation not
permitted)`. Found on real hardware by typing `dash` into a Terminal
window; it reproduces over `telnetd` too, which is the same shape.

**The rule is now POSIX's, and it is two halves.** The caller must be in
the terminal's session, AND the group it names must be a group in that
session -- being in the right session is not a licence to name somebody
else's group. `kernel/tty/tty.c`'s `tty_set_fg_pgid()` is the one place
that decides.

**A SESSION HAS TO BE CREATED, OR THE RULE MEANS NOTHING.** `sid` is
inherited by every spawn and every fork, so without a creation point
every process would sit in init's one session and any process could move
any terminal's foreground group -- weaker than the owner check it
replaced. The creation point is whatever hands a terminal to a shell:
`SPAWN_SETSID` (abi/syscall_abi.h), passed by `/bin/telnetd` and the GUI
Terminal when they spawn a shell on their pty. A flag rather than a
`setsid()` the child makes, because a spawn ABI has no child-side window
between fork and exec.

Three traps.

**`fork()` must copy `sid` as well as `pgid`.** It copied the group and
not the session at first, which put the child in session 0 and left it
unable to take the terminal its parent owned -- the very thing sessions
were added for, failing in the test written for it.

**Ownership is claimed on the first READ of a pty slave**, not at open
(`kernel/tty/tty_fd.c` says why: the opener is a terminal emulator
and the reader is the shell). The terminal joins the READER's session,
so that is the moment the session is decided.

**AND A `SPAWN_SETSID` CHILD TAKES ITS fd 0 AS ITS CONTROLLING TERMINAL
AT THE SPAWN**, which is the other half. First-read is fine for a shell
that reads before it asks anything, and wrong for one that asks first:
dash calls `tcgetpgrp()` during startup, got `-ENODEV` because nobody
owned the terminal yet, and printed `can't access tty; job control
turned off`. It then wanted `/dev/null` for a background job's stdin --
the fallback a shell uses when job control is off -- which this system
does not have. One cause, two symptoms, and both go away when the
session leader acquires the terminal at the spawn, which is what POSIX
describes anyway.

**`scheduler_setsid()` refuses a process-group leader** -- POSIX's rule,
and it is about one number meaning two things rather than about safety.
`SPAWN_SETSID` therefore goes through `scheduler_make_session_leader()`
instead: a fresh child already leads a group, and that is creation
rather than a transition.

## WHAT CROSSES A tty IS ANSI; WHAT REACHES A WINDOW IS A KEYSYM

A special key travels over a terminal as an escape sequence -- Up is
`ESC [ A` -- because that is what every terminal since the VT100 has
sent and what every program that reads one already parses.
`api/termkey.h` encodes and decodes, in one file so the two cannot
drift, and `termkey_cases.h` is asserted in both rings.

**It used to be the raw byte 0x91-0xA6.** That was cheap and understood
by exactly the programs written for this system. The cost arrived with
the first real port: dash could not use its own libedit, because libedit
expects ANSI and got a private encoding. Every ported shell, pager and
editor would have hit the same wall, each needing a bespoke shim.

**THE SPLIT IS THE ONE REAL SYSTEMS MAKE, and getting it wrong is
subtle.** A GUI client receives `KEY_*` from the compositor, exactly as
an X11 or Wayland client receives a keysym; nobody sends `ESC [ A` to a
window. It is the TERMINAL EMULATOR that turns a keysym into a sequence
for its pty, which is what Konsole does. So `api/keyboard.h`'s codes are
unchanged and every widget still switches on them.

**The encode belongs in `tty_input()`, gated on `bypass`.** That flag
already means "a compositor holds the keyboard", so it is exactly the
line between the two worlds. Encoding in the keyboard DRIVER instead was
tried and was wrong: there is no separate keysym queue, so the sequences
reached the compositor too and every GUI client started seeing escape
bytes -- it presented as Terminal's tabs misbehaving, two failures away
from anything to do with keys.

**A program that reads a terminal must decode.** `kline_feed()` does it
for the three line-editing front ends; `/bin/edit` and the pager
(`base/upager.c`) each hold a `struct termkey_state` and feed bytes
through `termkey_feed()`. A program that forgets simply sees ESC and `[`
as characters, which is what a missing decoder looks like.

**A lone ESC is resolved by the NEXT byte, not a timer.** `ESC [` and
`ESC O` begin a sequence; anything else means the ESC was the Esc key or
a Meta prefix and is handed back. That keeps Alt-<key> working and costs
Alt-[, which is the trade readline makes for the same reason.

## A PROGRAM'S `\n` BECOMES `\r\n` IN THE TTY (ONLCR); A TERMINAL'S LINE FEED ONLY MOVES DOWN

Since 2026-11-11 the line discipline processes OUTPUT for every
terminal -- `OPOST`, `ONLCR` and `TAB3` in `kernel/tty/ldisc.c`, Linux's
n_tty shape -- and both renderers have xterm's semantics: `uvterm.c` and
`vga_putc_console()` move DOWN on LF and keep the column; only CR goes
to column 0. `docs/design/tty-design.md`, "Output processing and the scrolling
region". What bites:

- **ANYTHING THAT WRITES INTO A RENDERER WITHOUT A TTY SENDS `\r\n`
  ITSELF** -- `uvterm_write()` from the Terminal app (its "[shell
  exited]" note does), a test feeding a `struct uvterm`. A bare `\n`
  there is a staircase.
- **THE KERNEL'S OWN WRITERS KEEP THE OLD NEWLINE.** `vga_write()`,
  `vga_putc()`, the ring-0 shell, klog's console echo and a panic reach
  the console through `vga_putc()`, whose `\n` returns the carriage too
  -- Linux's `vt_console_print()` beside `con_write()`. Only tty0's
  driver uses `vga_putc_console()`; route a ring-3 write through
  `tty_output()`, never straight to it (`console_fd_write()` used to).
- **A READER OF A PTY MASTER ALREADY GETS CR LF** -- the Terminal,
  `telnetd`. Translating again doubles the CR.
- **`cfmakeraw()` CLEARS `OPOST`, AS GLIBC'S DOES; `sys_tty_raw()` DOES
  NOT.** A program that calls the first writes `\r\n` itself; the
  in-tree full-screen programs use the second and keep `ONLCR`.
- **A PTY WRITE IS SIZED AFTER PROCESSING, IN ONE PASS.**
  `pty_slave_write()` sends through `tty_ldisc_output_some()` only what
  fits the ring and returns the CALLER's bytes that went; a `\n` is two
  bytes in the ring and a `TAB3` tab up to eight. Measuring in one pass
  and sending in another lets the two disagree.
- **A NEW `oflag` WRITER SETS `have_oflag = TTY_HAVE_OFLAG`** (or starts
  from a `tcgetattr()`), or the kernel keeps the terminal's oflag -- the
  guard against a pre-oflag program's uninitialised padding.
- **THE DISCIPLINE'S COLUMN IS A GUESS ONCE A PROGRAM MOVES THE CURSOR**
  with an escape -- n_tty's blind spot too. It only steers `TAB3`.

## A PROGRAM THAT STARTS A CHILD TO OUTLIVE IT GIVES THE CHILD A SESSION OF ITS OWN

A session leader's exit hangs up its terminal's foreground group
(`tty_session_leader_gone()`, Linux's rule) -- a shell in a Terminal
window or a telnet login going away takes the job in front with it. A
program that starts something meant to keep running and may be that job
starts it with `SPAWN_SETSID` and `PGID_NEW` (`setsid(1)`'s job), as
`/bin/spawn` does. It looks like the child crashing at once: `signal:
pid N terminated by SIGHUP` in `dmesg` is the tell.

**THE SERIAL DEBUG CONSOLE IS THE EXCEPTION, ON PURPOSE.** Every process
the kernel starts leads a session, so each debug-console command is a
session leader -- but the session's shell is the kernel, which hangs the
terminal up itself without a signal (`tty_hangup()`), so a command's
exit sends none: otherwise `open` and `spawn` there killed what they had
just started (`launch_test`, `crashview_test`, `fbs_test` went red). And
**a pty master's closer is never hung up by its own close**: a test
program driving a pty, whose child read the slave first, owns that
session.

## A PID IS NOT A SLOT INDEX

`procs[i].pid` is a slot's pid, chosen in `slot_claim()` -- the one place
-- and cleared by `slot_free()`, the one way a slot becomes free.
**`pid_slot()` is the only pid -> slot lookup** (outside the scheduler,
`scheduler_pid_slot()`/`scheduler_slot_pid()`/`scheduler_proc_info_pid()`);
never `pid - 1`, never `idx + 1`, and never `scheduler_proc_info(pid - 1)`.
Pids cycle from 1 to `SCHED_PID_MAX - 1`, wrapping to `SCHED_PID_RESERVED`
and skipping a pid still in use or still named as a group or session
(Linux's `pid_max`/`RESERVED_PIDS`), so init -- spawned first -- is pid 1
and a pid a program held is not someone else's a moment later. Two
traps. **A per-slot table keeps the owner's pid and checks it** (futex.c's
wakewords), or a reused slot inherits the last tenant's entry. **A test's
"pid nobody has" is `SCHED_PID_MAX`**, which no process can hold; a small
number like 4000 is a real pid on a machine that has run long enough.
**Ring 3 has no compile-time process count**: walk `sys_proc_info()` until
it refuses an index (an empty slot is pid 0 -- skip it), and GROW a
per-process table to what the walk finds (`base/ugrow.h`).
`sys_proc_max()` (`QUERY_PROCLIMITS`, `config get proc.max`) is the
LIMIT, not a size: it grows with RAM, and a table `calloc`'d to it
writes every page of thousands of slots for a few dozen processes.

## A SYSCALL ROW NAMES ITS SANDBOX GROUP, AND A HANDLER ASKS FOR A SECOND BY ARGUMENT

Every row of `abi/syscall_rows.h` ends with one `PROMISE_*`
(`abi/sandbox_abi.h`) -- the macro will not compile without it, and the
KTEST `every row names exactly one sandbox group` rejects 0 or two
bits. Pick the narrowest group that says what the call can REACH: STDIO
only for the caller's own memory, threads, clocks, signals and held
descriptors; a call that can touch another process, the network, a
device or the machine is never STDIO. The dispatcher kills a sandboxed
caller of a group it gave up before the handler runs.

When one number does two things -- `open` reading or writing, `setting`
reading or changing, `kill` of itself or of another, `shm_open` of a
private object or a beacon -- the row names the harmless half and the
handler calls `sandbox_require()` for the other. **It returns 1 when it
ended the process, and the handler must then return at once**: the
trapframe is the next process's, as after `SYS_EXIT`.

A new path-taking syscall gets its rights from `resolve_user_path()`'s
`need` argument (UNVEIL_R/W/C/X); there is no separate check to forget.

## A PROGRAM THAT PARSES UNTRUSTED INPUT ENTERS A SANDBOX BEFORE THE FIRST BYTE

A page engine, a font server, a thumbnailer: `unveil()` the paths it
reads (and the `shm:` beacons it talks to), `unveil(NULL, NULL)` to
lock, then `pledge()` down to what it uses -- before it opens the input,
and REFUSING to run when either fails (`webcontent.c`, `fontd.c`,
`uthumb_sandbox()`). A parent that starts one passes `SPAWN_SANDBOX`
too, so the guarantee is the parent's and not only the child's good
behaviour (`uui_webview.c`). Find what it reads from the kernel log:
the first refusals of each sandbox are logged as `sandbox: pid N
refused path ...` -- a ring-3 library may read settings or locale data
as FILES (libc's locale, a schema setting's `/etc/<app>.conf`).
`ps --sandbox` shows what each process kept.

## A SYSTEM DAEMON RUNS AS ITS OWN ACCOUNT: `User=`, `Rights=` AND `Sandbox=` IN ITS SERVICE FILE, ITS ACCOUNT IN `/etc/sysusers.conf`

A new daemon is not root unless what it does is root's by nature (init,
privd, owners, a login). Declare its account in `data/etc/sysusers.conf`
-- `owners` adds it at boot on every machine, updated ones included,
with its home made as its state directory -- and give its service file
`User=`, the one admin power it needs as `Rights=` (`time`, `net`,
`mount`; `abi/cred_abi.h`) and its promises as `Sandbox=`
(`data/etc/services.d/README.md`). What it writes goes in its home, or
in a file `owners.conf` gives it -- **it cannot CREATE a file in `/etc`**,
so a file it rewrites there is seeded ONCE (`/etc/resolv.conf`). Find a
missing promise in `dmesg` (`sandbox: pid N (name) called X without the
'Y' promise -- killed`), and a missing right as an `EPERM` from an admin
call; `ps --user --sandbox` shows what each kept, a right as `+word`.
Why: `docs/decisions/kernel-processes.md`, "A network daemon runs as its
own account".

## A SANDBOXED APP'S TOOLKIT CAN SPAWN ON ITS BEHALF -- OPEN THE FILE DIALOG WITH `no_mount`

A pledge without `proc` turns a spawn into a SIGSYS kill, and the spawn
need not be the app's own code: the shared file dialog mounts a share
address typed into it by starting `/bin/smbfsd` (`net/unetmount.h`'s
`unetmount_open_address()`). A sandboxed app that opened it plainly
would die on the typed address, not get an error. Open it with
`uui_filedialog_opts.no_mount = 1` (the Hex Viewer does): a typed
address then opens only a share already mounted. Before giving any
toolkit window to a sandboxed app, grep what it reaches for
`sys_spawn` -- the sandbox counts calls, not callers.

## AN UNVEIL ENTRY HOLDS IN ANY CASE: THE PATH IS MATCHED BOTH WAYS, AND BOTH MUST ALLOW

`sandbox.c`'s `check()` compares the path as a string before a
filesystem sees it, and FAT32 and exFAT resolve names without case: a
hiding `/boot/grub` entry missed `/boot/GRUB` and the wider `/boot` one
granted it. So an access needs the exact match AND the ASCII-folded match
to allow it -- folding alone would widen an allow on tfs3, where `/tmp/x`
and `/tmp/X` are two files (`tests/unveilcase_test`). The cost is a name
that differs only by case from a hidden one being refused on a
case-sensitive volume too. Not past ASCII yet: exFAT folds every letter
(`docs/roadmap/roadmap.md`). OpenBSD checks the resolved vnode inside `namei`
and never meets this.

## UNDER `unveil`, A FOLDER THAT IS THERE CAN ANSWER `mkdir` WITH `EACCES` -- ASK `stat` FIRST

A "make every folder on the way" loop that treats only `EEXIST` as fine
works until it runs sandboxed: `w16 --install` unveils drive C: `rwc`
and the rest of the tree `r`, and `mkdir("/home")` -- outside what it
may create in -- answers EACCES, not EEXIST, although `/home` is
plainly there. The install stopped on "permission denied" before
writing a file. A path the program may not create in can still be one
that exists: check `stat()` + `S_ISDIR` before `mkdir`, as
`base/uwinsetup.c`'s `mkdir_p` does, rather than reading the errno.

## A SANDBOXED PROGRAM THAT MUST START ANOTHER ASKS A BROKER STARTED BEFORE THE SANDBOX, AND THE BROKER IS NOT SANDBOXED.

`w16` runs an untrusted Windows program and has no `proc` promise, so a
program's F1 cannot start the Help Viewer from inside it. The wrong fixes
are the two obvious ones. Granting `proc` hands a compromised emulator
every program it can name. Sandboxing a launcher does not work either:
**a child inherits its parent's promises and unveiled paths**
(`abi/sandbox_abi.h`), so a broker that pledged `stdio rpath proc` and
unveiled only the viewer started a viewer that could not open a window --
the viewer's own `unveil("/", "r")` failed and it exited before drawing.

The shape that works (`userland/utils/hlpbroker.c`, OpenBSD's privilege
separation): the sandboxed program starts a tiny helper BEFORE it closes
its own sandbox, keeps the write end of a pipe that is the helper's
standard input, and writes request lines. The helper is NOT sandboxed and
is kept harmless by how little it does -- one fixed program, options it
checks one by one, an absolute path, a bounded line, nothing else is
ever run. The program it starts pledges for itself before reading
anything hostile (`hlpview`'s `hlpview_sandbox()`).

Pass the request as TAB-separated fields on that pipe, not as a
command line: `sys_spawn()` splits at spaces, so a keyword or a path with
one would arrive as two arguments. `sys_spawn_opts()` takes the argv as a
vector and a `stdin_fd`.

## AN ADMIN CALL ANSWERS `-EPERM` TO ANYONE BUT ROOT, AND A PROGRAM GOES TO PRIVD -- `upriv_action()` FOR ONE CALL, `upriv_elevate_self()` FOR AN ADMINISTRATOR TOOL -- NEVER AROUND IT

Since stage B of `docs/design/users-design.md` (2026-11-24) the `PROMISE_ADMIN`
rows need euid 0, checked in the dispatcher (`kernel/proc/privilege.c`);
the seat's few exceptions -- power, screen off, mounts under `/media/`
and `/net/` -- are listed there. The desktop and everything it starts
run as `user`, so a GUI program that calls one of them gets `-EPERM`
the first time it runs anywhere but a root shell.

- **One call** (set the clock, load a module, signal another account's
  process, rewrite grub.cfg): try it, and on `EPERM` ask privd for the
  matching action (`upriv_action()`) -- from a GUI program through
  `uapp_run_then()`, off the frame, since the call waits for a person. Add a privd action when there is
  none -- a NARROW one, validated in privd, never "run this file".
- **A whole tool** whose every page is root's (Disks, the Installer,
  System Update, Boot Manager): `upriv_elevate_self(argv)` as the first
  line of `main()`. The non-elevated copy waits for the elevated one,
  so the pid a launcher knows stays alive.
- **A library helper below an app** (`base/ubootmenu.c`, `ubootcfg.c`,
  `ubootmode.c`) does the routing itself when `geteuid() != 0`, so every
  caller is covered at once.

Never a setuid bit, never a "privileged" flag on a service that runs as
`user`, and never a setting that answers the prompt: the debug
console's `gui prompt allow` is the harness's, held in memory only.

## A PATH SYSCALL ASKS ITS FILE-PERMISSION QUESTION THROUGH `resolve_user_path()`'s `ask`, AND THE KERNEL'S OWN FILE CALLS ARE NEVER ASKED

Users stage C (`kernel/include/kernel/fsperm.h`, `docs/design/users-design.md`). A new syscall
that takes a path names its question where it copies the path in --
`FSP_ASK_SEARCH` for a stat, `_READ`, `_WRITE`, `_EXEC`, `_CREATE`,
`_DELETE`, `_OWN` -- or `FSP_ASK_NONE` and asks for itself once it knows
more (`sys_open()` asks read/write of a file that exists and create of
one that does not; `rename()` also asks delete of a destination it
replaces). A descriptor call asks of `f->file.name` (fchmod, fchown).

**Never put a check in `vfs.c` or a backend.** The VFS is also the
kernel's file API -- the ELF loader, init's files, the panic store --
and a check there refuses the kernel on behalf of whatever process is on
the CPU. And never answer EACCES for a path that is NOT there: the
checks return 0 for a missing path (and `fsperm_may_create()` for one
that already exists), so the operation reports its own ENOENT or EEXIST
-- `mkdir -p` and every startup `mkdir("/home")` depend on it.

**The trap that comes with `/etc`:** a ROOT service that makes a file the
desktop later rewrites leaves it root's, and the desktop's next save is
refused. A write in place keeps the owner (an O_TRUNC open does); a NEW
file or a temp-and-rename save does not -- unless the folder hands it
down: /etc and /var/lib are setgid and group-writable, so a file root
makes there is group `user`, group-writable (`fs_new_attrs()`). A
temp-and-rename over it is still the sticky bit's refusal; the `owners`
pass puts `/etc` back at the next boot (`/etc/owners.conf`).
