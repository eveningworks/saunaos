# Roadmap details: Phase 4 -- the userland runtime

The long form of the open items in [roadmap.md](../roadmap.md)'s **Phase 4 -- the userland runtime**
section, each under a heading that is its item's title. A new item's details go
here too; [roadmap-details.md](../roadmap-details.md) is the index over this folder.

### Runtime + interop

Inter-process IPC (message passing) -- today's ring-3 processes are
isolated from each other with no way to communicate.

A real C library on top of `filetest`'s fd-aware syscalls. **Most of
the runtime this paragraph once listed as missing now exists** -- crt0
with argc/argv/envp off a SysV stack (`userland/libs/rt/crt0.asm`), a typed
syscall layer (`userland/libs/rt/sys.h`), FPU/SSE context-switch
save/restore (eager FXSAVE/FXRSTOR in `scheduler.c`), and malloc/free
(`kernel/lib/heap_core.c` compiled twice over a demand-paged `SYS_SBRK`
that is no longer single-process-only). What is left is the libc
itself, staged in `docs/design/libc-design.md`.

The KERNEL has no TLS (FS.base), which is why
`kernel/lib/stack_protector.c`'s stack-canary guard uses
`-mstack-protector-guard=global` instead of GCC's normal TLS-based
default -- confirmed directly, not theoretical, see
`docs/decisions.md`. Ring 3 has TLS (2026-11-19) and GCC's default guard. **It is NOT a libc prerequisite**, despite having
been listed as one: with no threads, `errno` is a global behind
`__errno_location()`, which is what musl itself does.

A FAT16/FAT32 driver -- real interop with other OSes' tools and USB
drives, distinct from the AHCI/SATA item (that's the controller; this is
the on-disk format).

`g_next_kernel_rsp` reentrancy fixed properly, so a real blocking syscall
doesn't need to spin-poll from ring 3 the way `echotest` does today.
(Partially addressed already -- `isr_in_progress()`/`isr_reset_depth()`,
see `docs/decisions.md`, cover the DMA-wait case Async I/O to the desktop relies on --
this item is the general fix.)

`wintest` (`SYS_WIN_*`) windows made non-modal, sharing scheduler time
with the kernel-space window manager instead of taking the CPU
exclusively. Needs the scheduler to give the kernel-space WM loop and a
scheduled ring-3 process fair turns -- `scheduler_tick()` currently only
resumes kernel-space code when nothing is `READY`, and once any process is
armed, kernel-space code doesn't get scheduled again until every process
exits. Also: mouse input isn't piped to ring 3 at all yet, so `wintest`'s
close button is drawn but not clickable.

### Dynamic linking / shared libraries

New milestone, lightly scoped, deliberately placed after Runtime + interop's
real C library (a shared libc is the main reason to want this at all). A
first rough breakdown:

- A shared-object (`.so`-style) file format -- an ELF variant
  (`ET_DYN`), position-independent, distinct from today's fixed-load-
  address `ET_EXEC` binaries `elf_load()` handles.
- A userspace dynamic linker -- resolves a binary's needed libraries and
  maps them in before jumping to the real entry point; today's
  `elf_run_from_fs()` has no equivalent step at all.
- Shared libc -- the actual payoff: one mapped copy of libc instead of
  every binary statically linking its own.
- Lazy symbol binding (PLT/GOT-style) -- resolve a symbol on first call
  rather than at load time; the standard technique, not required for a
  first working version (eager binding at load time is a valid simpler
  first cut).

### UTF-8 migration

**A CONCRETE CALLER EXISTS NOW: `ps --tree`.** It draws `pstree -A`'s
ASCII (`|--`, a backtick, `|`) because the box-drawing block is
unreachable in the TERMINAL and the kernel console, and the reason is
worth stating precisely rather than as "no Unicode": the console's font
is 191 slots, ASCII and Latin-1, reached through `font_ttf_slot()`
(`api/font_ttf.h`), and the terminal's cell holds one byte. GUI text
draws any character since step 1 (`ui/ugfx_glyph.c`). **The plan is
`docs/design/utf8-design.md`** (2026-10-28): its steps, and the decisions
taken.

CP437's byte positions were considered and declined (2026-09-08): they
would draw correctly on the SaunaOS console and produce mojibake
everywhere text leaves the machine -- over telnet, over serial, or
redirected to a file -- and reading `ps` over telnet is how the
bare-metal machine is checked.

SaunaOS WAS Latin-1 end to end, deliberately, and still is outside the
GUI (see `docs/decisions.md`:
one byte per character keeps the console, the font atlas, and the
filesystem's fixed-width path field all trivially indexable, and it was
enough for the six Nordic letters that motivated it). This milestone is
the exit path, for when "enough" stops being true -- a filename in a
language that isn't covered, or a text file from anywhere else.

It's a wide change rather than a deep one, which is exactly why it wants
its own milestone instead of being smuggled into a font change. Ring 3's
side is built (step 1: decode helpers in `base/uutf8.h`, the glyph cache,
the edit cores); what remains is a terminal cell and a console that
advance by codepoint, keyboard layout files that emit codepoints, and a
path field that becomes a byte budget rather than a character count.

The part that needs deciding early, not late: what happens to content
already on disk. A file whose name contains byte 0xE5 (`å` in Latin-1) is
not valid UTF-8, and pretending otherwise produces mojibake rather than
an error. Either the mount path detects and converts, or the version byte
gets bumped and it's a reformat like every other format change here.

### A scripting language

Everything SaunaOS runs today it also compiles: the `/bin` binaries are
built by the same Makefile as the kernel. A scripting language is the
first thing that would let the OS run a program it wasn't built with --
you write the script *on the machine*, in `edit`, and run it.

That makes it a genuine integration test of everything else. A REPL needs
TTY / virtual terminals's line discipline to be pleasant. Reading a script file
needs the file I/O syscalls (they exist). Any non-trivial program needs a
real heap in userspace (Runtime + interop) and will find whatever is wrong
with it. And it's the first program here big enough that
`-mcmodel=large`, the stack size, and the syscall error convention all
start to matter at once.

A small Lisp is the least code by a wide margin -- an interpreter fits in
a few hundred lines, and the reader is the hard part rather than the
parser. A BASIC is more period-appropriate for a hobby OS with a text
console, and its line-numbered structure sidesteps needing a real parser
at all. Either is fine; pick on taste, but pick before starting, because
the two want different internals.

### POSIX compatibility

**Read this as a capstone, not a project.** Most of what "POSIX
compatible" means is already scheduled under other names -- this
milestone exists to name the target, own the handful of items nothing
else covers, and say plainly what is *not* being pursued. Placed last
because almost everything it needs is above it.

**Already owned by other milestones**: a TTY layer with echo control and
raw/cooked (6), `fork`/`exec`/`wait`, COW, argv/envp, a growable stack
and a real `brk` (8), signals including SIGSEGV/SIGCHLD and a userspace
handler trampoline (9), pipes, redirection, job control, globbing and
environment variables (10), an inode layer with hard links, `rename` and
unlink-while-open (11), uid/gid and mode bits (12), `mmap`, a real C
library, kernel threads, time syscalls, an `errno` convention, and the
`g_next_kernel_rsp` reentrancy fix (16), dynamic linking (28), UTF-8
(30). Nothing below duplicates those; if an item here starts growing,
it probably belongs in one of them instead.

**The full staged plan is `docs/design/libc-design.md`** -- what exists today
measured against the tree, what the three remaining syscalls are, and
six stages that each ship on their own. Read it before starting any of
this; it exists because the gap was being re-derived (and got wrong in
the same two directions) every time.

**What this milestone actually owns:**

- **The target itself, decided before any code.** Two coherent answers,
  and they lead to different kernels:
  - *Our own libc over our own syscalls* -- POSIX-*shaped*, ports get
    recompiled against it. Every syscall stays honest to this codebase's
    own design decisions (broken-down time at the ABI boundary, the
    one-active-backend probe-selected VFS, the
    fd table as it is). More work per ported program, no surprises.
  - *Linux x86-64 syscall-ABI emulation*, good enough to run statically
    linked musl binaries unmodified. A complete, real libc arrives for
    free and actual software runs much sooner -- but it binds the
    kernel's semantics to Linux's, including the places this project
    deliberately chose differently, and honest emulation is a long tail
    of syscalls rather than a fixed set. The recommendation on the table
    is the first, with the second kept as a later compatibility *shim*
    rather than the foundation -- but this is a real fork, not a
    formality.
- [x] ~~**SSE, and FPU state across a context switch.**~~ DONE, and it
  was the item most worth doing early: every real libc's
  `memcpy`/`strlen` uses SSE2 unconditionally on x86-64, so without it
  the first stock-compiled binary faults or silently corrupts another
  process's registers. `fpu_init()` clears CR0.EM and sets CR4.OSFXSR
  (`kernel/arch/x86_64/fpu.c`), `USERLAND_CFLAGS` carries no
  `-mno-sse`, and `scheduler.c` FXSAVEs/FXRSTORs EAGERLY on every switch
  -- eagerly because CVE-2018-3665 is what lazy FP restore costs, and
  Linux deleted its lazy path in 4.14. Both halves are tested:
  `/tests/fpu_test` proves FP works at all, `/tests/fpu_race` proves two
  preempted processes do not share the register file.
- **`time_t`.** Timestamps are broken-down local `struct rtc_time` with
  no stored UTC offset, on purpose (`docs/decisions.md`), which is
  exactly the field needed to convert an existing one. The conversion
  exists since TFS3: an inode layer (`tz_rtc_to_epoch()`/`tz_epoch_to_rtc()`,
  tz.c), `fs_stat()` reports epochs on both backends, and TFS3 stores
  them natively with inode room reserved -- what this item still owns
  is the STORED UTC offset and true-UTC semantics.
- **The unglamorous syscall surface**, most of which has since been
  built: `dup`/`dup2`, `pipe`, path `stat`, `getpid` (via
  `SYS_PROC_INFO`), a monotonic clock and a per-process `chdir`/`getcwd`
  all exist now. **THREE ARE STILL ABSENT, and stdio needs all three**:
  `lseek` (there is no seek at all -- file I/O is
  open-then-sequential-read), `fstat` on an open fd (only paths can be
  stat'd), and `O_APPEND` (`SYS_O_*` is WRITE/CREAT/TRUNC only).
  `isatty` is a field of `fstat`, not a call of its own.
  **All three landed** (Stage 0 of `docs/design/libc-design.md`), with
  `/tests/seek_test` as the proof and `docs/decisions.md` recording what
  giving an fd's position a meaning for WRITES changed underneath.
- [x] ~~**`crt0`.**~~ DONE -- `userland/libs/rt/crt0.asm` is shared, and a
  program is a `main()` over `userland/libs/rt/sys.h`'s typed wrappers. What
  it still hands `main()` is an envp of exactly NULL: there is no
  environment, and `SYS_SPAWN` has nowhere to put one.
- **Proof.** Build and run a program nobody working on this repo wrote.
  A test that only exercises code written to pass it proves nothing
  here -- this is the same lesson as the Nordic-character gates
  (`docs/decisions.md`), where six matching call sites were fixed and a
  seventh, worded differently, was found only by typing at the real
  keyboard.

**Deliberately not pursued, and worth writing down so it stays
decided**: formal conformance or certification (a paid process against a
test suite -- irrelevant to a hobby OS), locales, pthreads,
`select`/`poll`, terminal `ioctl` beyond what TTY / virtual terminals needs, and
shared file `mmap`. "Enough POSIX to build and run real ported C
programs" is the goal; conformance is not.


## A compiled index of `/usr/share/settings`, so a new process does not parse every declaration -- GSettings' `gschemas.compiled`

Every process that lists the declared settings reads every file in
`/usr/share/settings` and `/etc/settings.d` and indexes it by section
(`userland/libs/base/usetting_decl.c`) to learn which sections carry
`Type=`. Since 2026-12-16 that is a file per namespace rather than one
per setting, and a long-running process keeps the index, rebuilding a
file's only when its generation moves; a SHORT one -- `config`, run once
per command -- still parses them every time. `config set` and a leaf `config get` no
longer list at all (a qualified name is looked up, 2026-10-19), but a
branch, a bare name, `config list` and System Settings' first page still
do. GSettings' answer is one compiled file every process maps
(`glib-compile-schemas` rebuilds it when the schema directory changes);
the Windows registry and macOS's `cfprefsd` keep the parsed state in one
long-lived owner instead. The SaunaOS shape would be the former: an index
file regenerated when either directory's generation moves, read with one
open. `tests/settingcost_test` holds today's ceilings.


## A library folder named for one run: `LD_LIBRARY_PATH` in `ld-toy.so`

Asked for 2026-12-28, beside `app_push.py`, which has to restart the
machine softly when a library changed: a file in `/lib` is never replaced
under running programs (`docs/conventions/storage.md`). With a folder of
its own for one run, only the program under test maps the new library.

**What real systems do.** glibc and musl read `LD_LIBRARY_PATH`, a colon
list searched before the system folders, and ignore it for a privileged
program (`AT_SECURE`); `meson devenv` sets it to run an app against an
uninstalled build. `DT_RUNPATH` writes the folder into the program
instead. Windows looks in the program's own folder first, which is also
how DLL planting works.

**What it touches here.** `load_object()` (`userland/libs/ldso/ldso.c`)
puts `/lib/` before every bare name; a name with a `/` is taken as given.
The search goes there, so `dlopen()` gets it too, and the environment has
to be read before the first library is loaded.

- **Elevation has to drop the variable.** There are no setuid programs, so
  no `AT_SECURE`: `sudo`, privd's spawn and `runuser` are where it would
  cross into root.
- **A fresh folder for each push.** A mapping names a path, not an inode,
  so a library replaced in the development folder is the same trap as one
  in `/lib`.
- **Its pages are private.** `imgcache_path_ok()` shares only `/bin`,
  `/lib` and `/tests`; do not widen it to a folder a user writes.
- **A sandboxed program** has to unveil the folder before it can
  `dlopen()` from it.

Then `app_push.py` could offer it in place of the restart.


## `timezones`, `locales`, `sysusers.conf` into `/usr/share`, `/etc` keeping overrides -- Linux's zoneinfo, i18n, sysusers.d

Put on the roadmap 2026-12-16, beside the settings declarations' move
(c4afee64b). Three files the OS ships are DATA rather than this
machine's configuration, yet sit in `/etc`: `/etc/timezones` (the city
list, read by the kernel's clock and Settings), `/etc/locales` (the
regional format rows libc's `locale.c` reads) and `/etc/sysusers.conf`
(the system accounts `/bin/owners` adds at boot). In `/etc` an update
replaces each only while it is unedited (dpkg's conffile rule) and
`remote.py flash` never does. Linux keeps the first two as
`/usr/share/zoneinfo` and `/usr/share/i18n/locales`, and systemd's
sysusers reads `/usr/lib/sysusers.d` with `/etc/sysusers.d` overriding
by file name. The SaunaOS version: each moves under `/usr/share`, its
readers look in `/etc` first for a machine's own copy or additions. Check
the kernel's reader of `/etc/timezones` (ring 0 reads it, so the path is
in `kernel/`), libc's `LOCALES_DB`, `owners`, the sandboxes that unveil
them (`webcontent` unveils `/etc/locales`) and `filesystem-layout.md`.


## Runtime + interop

**Items, in full.**

- [ ] **A real C library.** **The staged plan is `docs/design/libc-design.md`** -- read it before starting any of this, because the gap was being re-derived from scratch every time and got wrong in the same two directions (under-counting stdio, over-counting floating point). The target is DECIDED there: our own POSIX-shaped libc, compiled against, with "a third-party C program builds and runs" as the bar. Already done and not to be re-planned: crt0 (`userland/libs/rt/crt0.asm`), the typed syscall layer (`userland/libs/rt/sys.h` -- a libc sits ON this, not instead of it), `malloc`/`free` (`kernel/lib/heap_core.c` compiled twice; `realloc` absent, and `free()` cannot return memory until `mmap` exists), `string.h`/`mem*`, `snprintf` (kfmt's formatter), **`errno`** (`abi/errno.h` + `sys_errno()` + `sys_strerror()`), and **ring-3 floating point** including context-switch save/restore. What remains, in dependency order: three syscalls (`lseek`, `fstat` on an fd, `O_APPEND`); an include root so `<stdio.h>` resolves; buffered `stdio` (the whole project -- unbuffered `printf` is one syscall per call, which is worse than the `put()`-shaped code it replaces); `strtol`/`qsort`/`realloc`/`ctype`/`assert`/`setjmp`/`dirent` and the `atexit`/`exit` split (ONE line in `crt0.asm`); `%f` via a conversion hook in kfmt rather than a second formatter; `time_t` and the calendar math; and an environment, which `SYS_SPAWN` has nowhere to put today.


## Dynamic linking / shared libraries

**Needs:** Runtime + interop (an allocator and a real ELF runtime) and
Demand paging & shared memory (mapping a library into an existing address space).


## UTF-8 migration

**Items, in full.**

- [ ] Audit every `char`-sized assumption first -- this codebase has been bitten by exactly that before (see `docs/decisions.md` on the signed-char gates), and the audit is the milestone's real work


## A scripting language

**Needs:** Runtime + interop -- a scripting language with no allocator is an
exercise in avoiding one.


## POSIX compatibility

**Needs:** `fork()`/`exec()`-style process model, 10 and 24. POSIX is mostly a promise about
those three.

Mostly a *capstone* over Fuzzing & property-based testing-16 rather than new ground -- see
its Details entry for what each of those already covers and what's left
that nothing else owns.


## `/bin`'s output moves from `sys_print` to stdio

**Deferred deliberately on 2026-09-01, with the analysis done.** The
work is small and the risk is not, so it wants its own change rather
than riding on another.

`sys_print(s)` is `strlen` plus `write(1, s, n)` (`userland/libs/rt/sys.c`).
`fputs(s, stdout)` is the same thing under the name every C programmer
knows, which is what CLAUDE.md's "write C library names" rule asks for.

**The size of it**, measured rather than guessed: 212 `sys_print` calls
across 34 programs in `userland/utils/` -- 106 passing a string literal,
97 passing a variable -- plus 283 `snprintf` calls across 44 programs,
most of them formatting into a buffer that is then printed. That second
pattern is the interesting one:

    char line[96];
    snprintf(line, sizeof line, "  inode:    %llu\n", n);
    sys_print(line);

collapses into one `printf()` **and deletes the scratch buffer**, which
is a frame-size win as well as a readability one -- `/bin/wget` is
already over the 2 KiB ring-3 budget.

**WHY IT IS NOT A BLIND SWEEP.** tolibc's stdout is line-buffered on a
terminal and FULLY buffered otherwise (`userland/libs/libc/stdio.c`'s
`decide_buffering`). Four consequences, and the last two are why this
waits:

- On a terminal: identical, since every one of these lines ends in
  `\n`.
- Through a pipe: output batches and flushes at `exit()`. That is MORE
  correct, not less -- coreutils behaves exactly this way -- and it
  turns hundreds of syscalls into a handful.
- **A fault before `exit()` loses buffered output.** With `sys_print`
  it is already on the wire. That matters most for the message printed
  just before something goes wrong, which is the one worth having.
- **Ordering against fd 2 changes.** fd 2 is the kernel log for a
  process with no terminal, so such a program's stdout can appear after
  kernel lines written during it. Several test tools read both.

**The shape to build**, when it is built: convert ordinary output, keep
`base/cmd.h`'s `cmd_fail`/`cmd_usage` on the raw unbuffered write with a
stated reason beside the stream reason already there, and leave
`userland/apps`, `wm` and `fm` alone -- their 25 calls are diagnostics
from processes with no terminal on stdout, so stdio's tty detection
picks full buffering and the readability payoff is not there.

**How to verify it**, and this is the part that makes it a change of its
own: every tool that parses the serial console has to be re-run, not
just the build. `preflight.sh`, then `gui_regress.py`, then the
console-driven half of `ondemand_sweep.py` (`ls`, `grep`, `stdin`,
`jobs`, `ctrlc`, `console`) -- an ordering change shows up there and
nowhere else.
