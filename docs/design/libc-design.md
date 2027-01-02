# tolibc -- a real C library for SaunaOS

**Status: Built**

A staged plan, in the shape `docs/design/init-design.md` and
`docs/design/signals-design.md` used. It answers the question
`docs/roadmap/roadmap.md` has carried since Phase 4 was written -- **what is
actually missing between what ring 3 has today and a libc a stranger's
C program can be compiled against?**

**Status: BUILT.** All six stages below are done, and cJSON -- a
program nobody working on this repo wrote -- parses and re-serialises
JSON on SaunaOS. What remains is named at the end of this file.

**It is also a SHARED library now** (2026-08-28,
`docs/design/dynlink-design.md`): the same sources build `/lib/libc.so` in a
second `-fpic` compile, and every `/bin` and GUI program links it
through `/lib/ld-toy.so`. `pthread.c` stays static
(`libc_nonshared.a`, glibc's shape) because its `__thread` state is
TLS a library here may not carry. **And it stays tolibc**: replacing
it with musl was sized and declined -- musl is Linux-only by
construction, and the port is really a Linux-syscall-compat project
(`fork`/`execve`, `futex`, `*at`, `ioctl`, `stat`) that would also
cost the compiled-both-rings design. `docs/decisions.md`'s "tolibc
stays" entry is the full account, including what IS taken from musl
(individual implementations, with attribution) and the one goal that
would reopen the question.

**It is called `tolibc`**, formed the way `tosh` was (SaunaOS + `sh`;
SaunaOS + `libc`). It sits beside Toykit, and `userland/libs/libc/README.md`
is its own front page. The archive stays `libc.a`, because a linker
expects that name and a ported build system saying `-lc` should not have
to know what this one is called.

**AND THE BAR FOR WHAT GOES IN IS DIFFERENT FROM THE REST OF THIS
PROJECT.** `tools/`, Toykit and the kernel toolkit all require a second
REAL caller before a function is added. tolibc aims to be COMPLETE
instead: if C specifies it, or POSIX specifies one that ported code
reaches for constantly, it belongs here even when nothing in SaunaOS
calls it yet. The difference is the audience -- those serve code written
here, and this serves code that has not been written yet, for which the
alternative to a function is a link error in somebody else's source file
with no explanation attached. What is still absent is absent for a
REASON (see the end of this file), not for lack of a caller.

**The target is decided: our own POSIX-shaped libc, compiled against.**
Not Linux syscall-ABI emulation. `docs/roadmap/roadmap-details.md`'s "A real C
library" entry lays out both and recommends this one; the decision here
is only that the recommendation is taken, and that "port-capable" is the
bar -- a third-party C program should compile and run, not merely a
program written to pass a test.

## Why this is not "write stdio"

Half a libc already exists and nobody has written it down in one place,
so every session re-derives the gap and gets it wrong in the same two
directions: it under-counts stdio (which is the whole project) and
over-counts floating point (which is finished). The measurement below is
the useful part of this document; the staging follows from it.

## What exists today, measured

Checked against the tree before this plan was written, not assumed. Two
of these changed it.

- **`crt0` is real and shared.** `userland/libs/rt/crt0.asm` -- `_start`,
  argc/argv/envp off a SysV stack, `main()`, exit with its return value.
  The per-binary `_start` copies `docs/roadmap/roadmap-details.md` still
  describes are gone.
- **The syscall layer is real and typed.** `userland/libs/rt/sys.h`, ~60
  wrappers, one definition per call. **A libc sits ON this, not instead
  of it** -- the same relationship musl has to its `__syscall`.
- **`errno` EXISTS.** `abi/errno.h`, `sys_errno()`, `sys_strerror()`,
  and every wrapper whose failure value is `-1` sets it. What is missing
  is only the C spelling: `errno` as an lvalue macro.
  **TLS was not a prerequisite for it, and is now what it uses.** With
  no threads, musl's own `errno` is `*__errno_location()` over a global,
  and that is what shipped. Threads (2026-08-26) made the global wrong
  rather than merely unfashionable, so it is `__thread` now and
  `__errno_location()` returns this thread's.
- **`string.h` and `mem*` are done**, as the C names over the shared
  `k_*` toolkit -- one implementation, not two (`userland/libs/libc/include/string.h`).
- **`snprintf`/`vsnprintf` are done**, as kfmt's formatter. The
  conversion set was then kfmt's: `%d %u %x %s %c %%`, zero-pad width,
  `l/ll/z` (it is C's whole list now -- "printf, scanf and strtod agree
  with glibc" below).
- **`malloc`/`calloc`/`free`/`realloc` are done**, as
  `kernel/lib/heap_core.c` compiled twice over `SYS_SBRK`, with a
  size-class slab in front for requests up to 1 KiB
  (`userland/libs/libc/malloc.c`; `docs/decisions/kernel-memory.md`, "The heap keeps
  its free blocks in size classes"). `free()`
  still does not return memory to the kernel: `mmap`/`munmap` exist now
  (they landed with dynamic linking), so the barrier is no longer their
  absence but that the allocator is a single `sbrk` arena and would have
  to learn to serve large blocks from their own mappings.
- **RING-3 FLOATING POINT IS FINISHED, and this is the measurement that
  most changes the plan.** CR0.EM is cleared and CR4.OSFXSR set
  (`kernel/arch/x86_64/fpu.c`), `USERLAND_CFLAGS` carries no
  `-mno-sse`, and the scheduler FXSAVEs/FXRSTORs eagerly on every switch
  (`scheduler.c`, three call sites) -- deliberately eager, because
  CVE-2018-3665 killed the lazy trick. Both halves are tested:
  `/tests/fpu_test` proves FP works, `/tests/fpu_race` proves two
  preempted processes do not share the register file.
  `docs/roadmap/roadmap-details.md` said "nothing FXSAVEs anything anywhere"
  until this plan was written; that bullet is corrected in the same
  change.
- **The fd table is real**: `open`/`read`/`write`/`close`/`dup`/`dup2`/
  `pipe`, `chdir`/`getcwd` per process, path `stat`. So most of that
  entry's "unglamorous syscall surface" list is already built.
- **THREE SYSCALLS ARE GENUINELY ABSENT, and stdio needs all three**:
  `lseek` (there is no seek at all -- file I/O is open-then-sequential),
  `fstat` on an open fd (only paths can be stat'd), and `O_APPEND`
  (`SYS_O_*` is WRITE/CREAT/TRUNC only).
- **There is no environment.** `crt0.asm` hands `main()` an envp of
  exactly `NULL`, and `SYS_SPAWN` has nowhere to put one.
- **There is no `qsort`** -- `userland/libs/ui/uui_table.c` hand-rolls a sort
  and says so in a comment, which makes it the second real caller the
  toolkit's bar asks for.

## What real systems do

- **musl** is the structure to copy: one static archive, no
  configuration, no porting layer between libc and the kernel, and a
  thin typed syscall layer underneath that the libc is built on rather
  than around. SaunaOS already has that split; it just stops halfway up.
- **newlib** interposes a `libgloss` stub layer (`_read`, `_write`,
  `_sbrk`) so one libc serves many targets. SaunaOS has exactly one
  target and should NOT pay for that indirection -- `userland/libs/rt/` is
  already the stub layer, and adding a second would be two of them.
- **picolibc** is the most directly relevant precedent, because its
  reason to exist is **tiered `printf`**: an integer-only formatter and
  a float-capable one, chosen at link time, so an embedded image does
  not carry float conversion it never calls. That is precisely the
  position `kfmt` is in -- shared with a kernel built `-mno-sse`.
- **PDCLib** is the minimal teaching libc; worth reading for what it
  leaves out, not for its structure.

**Where SaunaOS should differ from all of them: the formatter stays
SHARED.** Every one of those projects has its own private `printf`. Here
the formatter is `kernel/lib/kfmt.c`, compiled into ring 0 and ring 3
from one source, and the whole toolkit convention exists to stop a
second copy appearing. Stage 4 below is how float gets in without
breaking that.

## The shape

```
              a ported C program
                     |
                #include <stdio.h>          <- userland/libs/libc/include/  [Stage 1]
                     |
   +-----------------+------------------+
   |     libc.a (userland/libs/libc/)        |   <- Stages 2-5
   |  stdio  stdlib  ctype  time  ...   |
   +-----------------+------------------+
                     |
        kfmt (shared, ONE formatter)  ------ sink form [Stage 2]
                     |                        float hook [Stage 4]
                     |
          libsys (userland/libs/rt/sys.h)        <- exists; unchanged
                     |
                  syscalls              <- lseek/fstat/O_APPEND [Stage 0]
```

## What this is NOT

Stated so it stays decided, and consistent with
`docs/roadmap/roadmap-details.md`'s existing list: no conformance or
certification, no locales, no `wchar`, no `select`/`poll`, and no
shared-file `mmap`.

**`pthread.h` WAS ON THIS LIST AND ITS REASON EXPIRED**, the same way
`signal.h`'s did below: there were no threads to build it on. There are
now, so `<pthread.h>` exists -- create/join/detach/self/exit, attributes,
mutexes, condition variables and `pthread_once` -- and, since C++'s
thread layer needed them (`docs/design/cc-design.md` stage 2, 2026-11-08),
thread-specific data keys, recursive and error-checking mutexes,
rwlocks, `pthread_cond_timedwait` and deferred cancellation. What it
deliberately does NOT have is listed in the header itself and is about
the kernel underneath rather than about the library: cancellation
honoured only at `pthread_testcancel()` and the two condition waits, no
asynchronous cancellation, and no barriers. A detached thread's stack is
freed by the next `pthread_create()` once the kernel has zeroed its
`SYS_SET_TID_ADDRESS` word (2026-11-19). Every lock parks on the futex (d9369aa9, ee5f2078): the
mutex, stdio and malloc locks on a `rt/ulock.h` word, three-state and woken
one at a time; a condition variable's, a rwlock's and pthread_once's
waiters on a word of their own, woken together.

**`signal.h` WAS ON THIS LIST AND ITS REASON EXPIRED.** It said "that is
`docs/design/signals-design.md`'s, and a libc that ships a `signal()` which
cannot deliver anything is worse than one that does not declare it" --
correct when written, and signals were built afterwards. The condition
was "cannot deliver", not "signals are out of scope", so the header
followed the capability the moment there was one (Stage 9 below). The
reasoning is worth keeping precisely because it is the rule that let the
exclusion be lifted without re-litigating anything: **declare what can
be honoured, and nothing else.** The two things Stage 8 refused under
it have both been lifted the same way since: `sigprocmask()` once
`SYS_SIGPROCMASK` existed, and a non-empty `sa_mask` once the kernel
blocked it at delivery (`struct k_sigaction`'s `mask`, 2026-12-01).

## Staging

### Stage 0 -- the three missing syscalls -- DONE

`SYS_LSEEK`, `SYS_FSTAT` and `SYS_O_APPEND`, with `/tests/seek_test` as
the proof. `isatty` is a FLAG of `fstat` (`SYS_STAT_TTY`) rather than a
call of its own -- a syscall returning one bit is a syscall the next
question makes redundant -- and `SYS_STAT_SEEKABLE` answers the other
half stdio needs.

**What it changed underneath, and this is the part to know: a write to a
file fd used to APPEND unconditionally**, ignoring the position the read
path maintained. That is not a thing `lseek` can be added to -- a
position one half of the interface ignores is not a position. So the
position is now shared by reads and writes, as in POSIX, and
`SYS_O_APPEND` is how a caller asks for the old behaviour. Nothing that
opens with `SYS_O_TRUNC` (almost everything here) changed at all:
position 0 of an emptied file is its end. The one real caller that DID
rely on the old silence is the shell's `>>`, which now says
`SYS_O_APPEND` -- and that is what finally makes `>` and `>>` different
operations rather than the same one with a truncate in front.

**And it fixed a bug found on the way.** `SYS_OPEN` tested a file's
existence by `fs_read()`-ing the whole thing, which cost a full read per
open and -- worse -- reported `-ENOENT` for any file too large for the
staging buffer, since `fs_read()` returns NULL for "cannot load this
whole" exactly as it does for "not there". A libc that opens real files
walks into that immediately. It asks `fs_exists()` now.

### Stage 1 -- an include root -- DONE

`userland/libs/libc/include/` holds the C library's PUBLIC headers and is on the
ring-3 `-I`, so `<stdio.h>`, `<string.h>` and `<stdlib.h>` resolve.
`userland/libs/base/` keeps the saunaos-internal ones (`cmd.h`, `tosh.h`,
`human.h`, `dirsort.h`, `tunable.h`, `uhistory.h`) and the
implementation. The split is by AUDIENCE, the same call
`kernel/include/api|abi|kernel` already made, because the alternative --
putting `userland/libs/base/` itself on the angle-bracket path -- makes the
libc's public surface "whatever happens to be in that directory".

**TWO THINGS COLLIDED, and both are worth knowing before touching the
include path again.**

`kernel/include/api/string.h` already owns the name `<string.h>`. The
C library's has to WIN that -- an app asking for `<string.h>` means the
C library's -- so `userland/libs/libc/include` goes ahead of `kernel/include/api`.
That leaves the libc header with no way to name the toolkit's: both
`<string.h>` and `"string.h"` come back to itself, where the include
guard turns the reference into a silent no-op and every `k_*`
disappears. `kernel/include/api/kstring.h` exists purely to give the
toolkit a second name, and does nothing else.

And **the shared sources had to have the libc taken back OFF their
path.** `kernel/lib/klineedit.c`, `kfmt.c` and `heap_core.c` are
compiled into both rings and all three include `"string.h"`. With
`-Iuserland/libs/libc/include` in front, that one source line resolves to the C
library's header in the ring-3 pass and the toolkit's in the kernel
pass -- the same line meaning two different files depending on which
pass compiled it. Demonstrated with `gcc -M`, not assumed. The
shared-source rule strips the flag (`SHARED_CFLAGS`), which turns
"freestanding, toolkit only" from a comment asking nicely into something
the build enforces.

### Stage 2 -- stdio -- DONE

`FILE`, `stdin`/`stdout`/`stderr`, `fopen`/`fclose`/`fread`/`fwrite`/
`fgets`/`fputs`/`fputc`/`getc`/`ungetc`/`fseek`/`ftell`/`rewind`/
`fflush`/`setvbuf`/`feof`/`ferror`/`fileno`, and the `printf` family
over them (`userland/libs/libc/stdio.c`). Buffering is the standard policy:
unbuffered `stderr` (a `printf()` to it still one `write()`), line-buffered on a terminal or a log, fully buffered
otherwise, which it is being `fstat`'s `SYS_STAT_TTY` and `SYS_STAT_LOG`, asked
once per stream on first use.

**A FILE WAS A READER OR A WRITER, NEVER BOTH**, until stage 14: the
kernel's open file had a single mode, so `fopen` refused `"r+"`, `"w+"`
and `"a+"` rather than opening something weaker. Since then a
description can be both (`SYS_O_RDWR`), and an update stream is one
buffer with a direction -- see stage 14.

**`printf` is built on `k_vcbprintf`, kfmt's SINK form**, added in the
same change. The formatter already funnelled every byte through one
`put()`, so a sink was a small change to shared code rather than a
second formatter: `struct out` gained a callback and `k_vsnprintf`
became one of two entry points onto the same `vformat()`. That keeps ONE
formatter in the tree and gives `printf` no maximum line length -- the
alternative, formatting into a fixed scratch buffer (what `vga_printf`
does), caps everything a program can print at a number this file would
have had to invent.

**`exit`/`atexit` landed here rather than in Stage 3**, because
buffering means output written is not output emitted, and the thing that
guarantees a program's last `printf` arrives is `exit()` flushing. That
is the one-line change in `crt0.asm` the plan predicted. `abort()`
deliberately does NOT flush: it means the state is not to be trusted,
and committing a half-written file is worse than losing it.

Three traps, all now in comments beside the code. **`ungetc` is a
one-byte pushback, never a backward seek** -- a pipe and a terminal have
no position, and those are exactly what a parser looks ahead on.
**`ftell` on a read stream is the fd's position MINUS what is unread in
the buffer**, which is invisibly correct for the first `BUFSIZ` bytes of
any file and wrong after. And **`SYS_WRITE` silently caps at
`SYS_WRITE_MAX` and returns the capped count**, so every write loops -- a
single call drops the tail of anything longer with no error to notice.

The cost, stated plainly: `crt0` now references `exit`, so every ring-3
program links the flush path whether or not it prints.
`-ffunction-sections` plus `--gc-sections` keeps that to the flush path
rather than the whole of stdio.

### Stage 3 -- the rest of the freestanding half -- DONE

`strtol`/`strtoul`/`atoi`/`atol` (and the `long long` family --
`strtoll`/`strtoull`/`atoll`/`llabs`, added later, since C requires
them and their absence was a LINK error for any caller), `realloc`,
`qsort`/`bsearch`, `abs`/`labs`, `rand`/`srand`, `<ctype.h>`, `<assert.h>`, `<setjmp.h>`,
`<dirent.h>`, `<unistd.h>`, and `errno` as an lvalue.
(`exit`/`atexit`/`abort` moved to Stage 2 -- `exit()` has to flush, so
stdio could not ship without them.)

**Four things this stage settled that the plan had wrong or had not
seen.**

**`qsort` has no caller here, and the plan said it did.** Both sorts in
this tree are deliberately STABLE with the reasoning written down --
`uui_table` keeps a previous column's order within ties, `dirsort`
tie-breaks by name -- and `qsort` is not stable, so replacing either
would be a regression. `uui_table.c`'s "there is no qsort in this
toolkit" was a statement of fact, not a wish. It is in the C library
because C has one; that is a different bar from the toolkit's
second-real-caller rule, and the difference is the point of choosing
port-capable.

**`struct dirent` had to be renamed.** POSIX's `<dirent.h>` declares its
own with `d_name`, and two structs cannot share a tag in one
translation unit. The syscall ABI's entry is `struct sys_dirent` now,
which every other ABI struct's naming (`struct sys_stat`) already
implied.

**`errno.h` collided the way `string.h` did**, and the fix is the same:
`abi/kerrno.h` is a forwarding header giving the kernel's list a name
the C library has not taken. **The pattern is now general and stated in
both shims** -- when the C library takes a name a kernel header already
uses, the KERNEL header gets a k-prefixed alias. Only those two collide;
`api/` and `abi/` also own `fs.h`, `heap.h`, `timer.h`, `pipe.h` and
`query.h`, none of which the C library wants.

**`realloc` forced one addition to the shared allocator, then a
second.** `kmalloc_size()` (`api/heap.h`), because realloc has to copy
min(old, new) bytes and only the allocator knows the first -- copying
`new` from a shorter block walks off the end of the last block in a
region and into an unmapped page. Then `krealloc()` (2026-10-13), which
resizes in place where the block's neighbour allows, because copying on
every grow made a buffer grown a little at a time quadratic.

**`<unistd.h>` omits rather than stubs.** No `select`, no `poll` (and,
until 2026-09-11, no `fork` or `exec` -- both exist now, see
`docs/design/fork-design.md`). A `fork()` that always failed would be worse than a link
error: the link error says "this program needs something this OS does
not have", which is exactly true and exactly what a porter needs to
read. `SYS_SPAWN` is `posix_spawn`-shaped on purpose
(`docs/design/init-design.md`), and a header pretending otherwise is how that
decision would get quietly reversed.

`<ctype.h>` wraps the four predicates the toolkit has and defines the
other eight itself, rather than growing `api/string.h` with eight
functions no kernel code calls. ASCII only, permanently: the locales
(`setlocale()` over `/etc/locales`, and POSIX 2008's `newlocale()` /
`uselocale()` for one thread since 2026-11-11) choose dates and number
marks, never character classes.

### Stage 4 -- floating point in the formatter -- DONE

`%f %e %g` (and `%F %E %G`), `strtod`/`atof`, and the algebraic half of
`<math.h>`.

**The shape predicted here was right, but the mechanism is a LINKED
SPLIT rather than a runtime hook.** `kfmt.c` calls `k_fmt_float()`
unconditionally and each build links exactly one implementation:
`kernel/lib/kfmt_nofloat.c` returns 0, `userland/libs/libc/printf_float.c`
formats. That is the same one-header-two-files split `kfmt_print.c`
already uses for the sinks, so the module gained no new pattern -- and
it is better than the function pointer originally sketched here, which
would have needed something to register it before the first `printf`.

The kernel's returning 0 falls through to the formatter's
emit-it-literally path, so `%f` in a kernel format string appears in the
output AS `%f`. That is the right failure: visible, consumes no
argument, and cannot desynchronise the rest of the line. A KTEST asserts
it, because a ring-3 test cannot -- there, `%f` works.

**A precision had to be added to the shared parser.** `.N` is parsed for
every conversion and honoured only by the float ones -- the same shape
`-` already had (parsed, then ignored on a number). Not laziness: C's
precision on `%s` TRUNCATES, and truncating a string is the one thing
these formatters are not allowed to do.

**The accuracy limit this stage shipped with is gone.** Digits came
from repeated scaling by ten, so the last place was not guaranteed and
`strtod(printf("%.17g"))` did not round trip; both conversions are exact
since 2026-11-10 -- "printf, scanf and strtod agree with glibc" below.
`printf_float.c` being the whole surface to replace is what made that a
one-file change on the printf side.

`<math.h>` carries only what is EXACT: `sqrt` (one SSE instruction,
correctly rounded by the hardware), `fabs`, `floor`, `ceil`, `trunc`,
`round`, `fmod`, `copysign`, `ldexp`, `frexp`, and the classification
macros -- all written against the IEEE bits, because
`(double)(long long)x` is undefined once `|x|` passes `LLONG_MAX` and
that is not hypothetical for `floor(1e300)`. **The transcendentals were
deliberately absent** at this stage, and arrived in stage 7; all of
C99's `<math.h>`, measured function by function, is stage 13.

Not to be confused with `kernel/include/api/fixed.h`, which is the KERNEL's
Q16.16 maths and exists precisely because ring 0 has no floating point.
Its angles are in turns. The two never meet.

### Stage 5 -- time -- DONE

`time_t`, `struct tm`, `gmtime`/`localtime` (+ `_r`), `mktime`,
`strftime`, `asctime`/`ctime`, `difftime`.

**THE CALENDAR ARITHMETIC WAS EXTRACTED, NOT REIMPLEMENTED.** It lived
inside `kernel/lib/tz.c`, which also owns the `/etc/timezones` database,
the DST rules and the persisted city choice -- so it reaches for `fs.h`,
`klog.h` and `etc_config.h` and cannot be compiled into ring 3. It is
`kernel/lib/caltime.c` now: freestanding, shared into `libc.a`, and
`tz.c` calls it. The alternative was a second copy of Hinnant's
`days_from_civil` in userland, which is the duplication the whole
shared-source rule exists to prevent.

**`time()` IS UTC AND `localtime()` IS A REAL CONVERSION** -- since
2026-09-11, when the timezone left the kernel. `userland/libs/libc/tz.c`
reads `/etc/timezones`, applies the selected city's offset and its DST
rule, and `tzset()` re-reads the selection. `timegm()` is the UTC
counterpart of `mktime()`, and `tz_localize()` does the same for the
broken-down time `SYS_GETTIME` returns. That is glibc's arrangement:
the kernel knows UTC, the C library owns the zone database.

Until then `gmtime()` and `localtime()` WERE the same function and
`time()` was not UTC -- the kernel converted at the syscall boundary, so
the filesystem's epochs were local-derived and a libc that returned true
UTC would have put a silent skew between two numbers that look
comparable. This section predicted the fix would be system-wide rather
than a libc patch, and that when it landed these two would become
genuinely different. Both held.

**`clock()` IS ABSENT**, and the reason is a missing capability rather
than a decision about time: C says it reports PROCESSOR time, the kernel
does track per-process `cpu_ns`, and a process has no way to learn its
own pid -- `SYS_PROC_INFO` is indexed by table slot. A `clock()` over
wall time would answer a different question in the same units. Same
choice `<unistd.h>` makes about `fork()` and `<math.h>` about `sin()`:
absent rather than quietly wrong.

**Where the leap rules actually live, because it is not where you would
look.** `cal_is_leap()` has no caller on the `<time.h>` path at all --
the 100/400 rules are encoded inside the era arithmetic of
`cal_days_from_civil()`. Breaking `cal_is_leap()` reddens a KERNEL
KTEST (its only callers are `tz.c`'s DST rules) and changes nothing in
ring 3; dropping the `- yoe/100` term reddens five ring-3 checks. Both
were measured, and the division is correct -- but a session hunting a
calendar bug should know which function to look in.

### Stage 6 -- proof -- DONE

**cJSON 1.7.19 parses and re-serialises JSON on SaunaOS**, compiled from
upstream's source byte for byte (`userland/third_party/cjson/upstream/`, commit
`fb16e5cf3587`, MIT). `userland/tests/cjson_test.c` is the harness and
is ours; the 3,200 lines it links against are not.

**IT DID NOT BUILD ON THE FIRST TRY, WHICH IS THE ENTIRE VALUE OF THE
STAGE.** Every other test in `userland/tests/` was written by somebody
who knew what this library supported, so none of them could find a gap:
they were written around one. cJSON was written years before this OS
existed and asks for whatever C says exists. It found exactly two
things, and 3,200 lines compiled clean apart from them:

- **`sprintf`**, which `<stdio.h>` had called deliberately absent
  because it cannot be given a bound. Same reversal `<string.h>` made
  for `strncpy` and for the same reason: while the library served only
  SaunaOS's own code, refusing a footgun cost nothing; for a
  port-capable one, omitting a function C requires produces a link error
  in somebody else's source file rather than a helpful message. It is
  built on the sink form, so no intermediate buffer caps it.
- **`sscanf`**, which had simply never been needed. It is NOT built on
  kfmt: the output formatter is shared with the kernel because the
  kernel formats constantly, but nothing in ring 0 has ever PARSED a
  format string, so there is no second caller to share with.
  `userland/libs/libc/scanf.c` is the C library's alone. `scanf`/`fscanf`
  stay absent -- no caller, and `sscanf` plus `fgets` is the safe
  combination anyway.
- and **`%i`** in the formatter, C's printf alias for `%d`, which no
  code written here had ever used.

**THE ASSERTION IS A ROUND TRIP AND THE VALUES ARE CHECKED, not the
shape.** A broken `strtod` that read 3.25 as 3.0 still produces a
perfectly valid JSON document, so "it parsed" and "it printed" measure
nothing. Deleting the fractional part of `strtod` reddens exactly the
five value checks and nothing else -- which is also the proof that the
harness exercises the C LIBRARY rather than cJSON's internals.

**What this does NOT prove.** cJSON is integer- and string-heavy, uses
no environment, opens no files, and spawns nothing. So the port says
nothing about `getenv` (which cannot work -- see the open questions),
about `<dirent.h>` or `<time.h>`, or about a program that expects
`fork`. It is one real program, not a compatibility claim.

## Stage 8 -- the second port, and the bug it found

**DOOM.** ~36,000 lines against cJSON's ~3,000, and the difference is
not size but SHAPE: cJSON is integer- and string-heavy, opens no files
and spawns nothing, which Stage 6 said out loud. Doom reads a 4 MB file
with `fopen`/`fseek`/`fread`, allocates a zone heap, uses floating
point, and formats strings it then uses as KEYS. That last one is what
made it valuable.

**Five functions were missing, and all five belong in a C library:**

- **`remove()` and `rename()`**, which `<stdio.h>` had listed as
  DELIBERATELY ABSENT on the grounds that they are `sys_unlink()` and
  `sys_rename()` under another name. True, and the wrong bar -- the
  audience is code not yet written, and code not yet written calls
  `remove()`. Doom's savegame handling was the first real caller.
- **`mkdir()`**, and with it `<sys/stat.h>`. The header deliberately
  does NOT provide `stat()`: `struct stat` is mostly fields TFS3 does
  not have, and inventing zeroes for them would let ported code compile
  and then take wrong branches on `st_mode`.
- **`access()`**, where only `F_OK` can mean anything -- there are no
  permission bits to check, so `R_OK`/`W_OK`/`X_OK` are accepted and
  answered as "yes, if it exists".
- **`system()`**, which needed `/bin/tosh -c` to exist first. Before
  that flag this could only have reported "no command processor", which
  POSIX does define an answer for and which would have been honest but
  out of date -- SaunaOS has a shell, a spawn and a wait.

**AND THE ONE THAT WAS NOT A GAP BUT A BUG.** Doom died at startup with
`W_GetNumForName: STCFN33 not found!`. The lump is `STCFN033`;
`hu_stuff.c` builds the name with `"STCFN%.3d"`; and `kfmt.c` parsed
precision and then IGNORED IT for integer conversions. The header said
so and justified it by pointing at `%s`, where precision truncates and
truncating a value is the one thing these formatters may not do. Right
about `%s`, wrong to generalise: **precision on an integer only ever
ADDS digits**, and the version that dropped them was the one producing a
wrong string.

Two corners came with the fix, neither obvious: the `'0'` flag is
IGNORED when a precision is given (`%08.3d` of 42 is `"     042"`), and
the two paddings COUNT DIFFERENT THINGS -- the flag pads the whole field
including the sign, a precision pads the digits excluding it. The first
attempt conflated them and put one zero too few in front of every
negative number.

**This is the argument for building somebody else's program, stated as
plainly as it can be**: `kfmt.c` had tests, the tests passed, and the
tests asserted the bug. A test written by someone who knows what the
library does cannot find what the library gets wrong. `kfmt.c` is
compiled into both rings, so the kernel's own formatter carried it too.

## Stage 7 -- completeness, after the port

The port passed with two functions missing, which raised a policy
question rather than a technical one: does tolibc omit what nothing has
asked for, or does it aim to be complete? **Complete** -- see the note
at the top of this file. What that decision added:

- **`scanf`/`fscanf`/`vfscanf`**, over the same scanner `sscanf` uses.
  A string and a stream differ only in where the next character comes
  from, so `struct src` is two function pointers and everything else is
  shared -- the alternative is two copies of the conversion table.
  **The stream side needed DEEPER PUSHBACK**: deciding that `0x` does
  not begin a number means putting several characters back, and C
  guarantees only one. `FILE` carries eight now, which is a permitted
  extension and cheaper than the private input buffer a scanner would
  otherwise need in front of the stream's own.
- **`clock()`, and `SYS_GETPID` under it.** It was absent because C
  says PROCESSOR time and a process could not find its own row --
  `SYS_PROC_INFO` is indexed by table slot. That is a missing
  capability rather than a design decision, so the capability was added:
  three edits, and `clock()` reports real `cpu_ns`.
- **The transcendentals** -- `sin`, `cos`, `tan`, the inverse trig,
  `exp`, `log`, `pow`, the hyperbolics, `hypot`, `cbrt`, `modf`
  (`userland/libs/libc/math_trig.c`), and NOT the x87's `fsin` -- it
  reduces against a 66-bit pi that Intel documents as lossy for large
  arguments. (Stage 13 replaced this set with fdlibm's, measured in
  ULPs, and the long double functions there DO use the x87's accurate
  instructions -- `f2xm1`, `fyl2x`, `fpatan` -- because the type is the
  x87's.)

**THE ARGUMENT REDUCTION IS WHERE THE ACCURACY LIVES, and the test
found it.** `sin(1e6)` was wrong in the tenth digit with a two-term
pi/2, because multiplying the quadrant count by a plain rounded pi/2
rounds the product and the error scales with the count. The fix is
fdlibm's: split pi/2 into three doubles whose first has its low 33 bits
ZERO, so `n * PIO2_1` is exact for `|n| < 2^20`. Full accuracy held
to |x| ~ 1.6e6 and degraded past it. Stage 13 took the next step it
names here, Payne-Hanek reduction, for every argument.

**AND THE TEST WAS WRONG TWICE BEFORE IT WAS RIGHT**, which is the more
transferable lesson. `cosh(x)^2 - sinh(x)^2 == 1` reported errors up to
3e-8 against a `cosh` and `sinh` that were individually correct to
1e-15: for large x both are about `e^x/2`, so the subtraction cancels
almost every digit and the check measures the subtraction. Rewriting it
as `(cosh-sinh)(cosh+sinh)` cancels just as badly. The well-conditioned
form is `cosh + sinh == exp`, which adds instead of subtracting and pins
both against a third function. **An identity is only a test where it is
well conditioned** -- otherwise it measures floating point, not the
library.

Every expected value in `libm_test.c` was generated by the host's
Python, not by running SaunaOS and writing down what it said.

## Stage 8 -- the environment

`getenv`/`setenv`/`unsetenv`/`putenv`/`clearenv`, `environ`, and a
child that inherits.

**THE FORK THIS FILE RECORDED WAS A FALSE ONE.** It asked whether a
child should inherit the parent's environment automatically or be handed
one explicitly. Unix does not choose: `execve()` is the primitive and
takes `envp` EXPLICITLY, the kernel stores and inherits nothing, and
`execv()` -- no `e` -- is the C LIBRARY function that passes the global
`environ` for you. Inheritance is a library convention over an explicit
ABI. `posix_spawn` is the same shape; Windows is the outlier, where
`CreateProcess` takes an environment and NULL means "inherit".

SaunaOS copies the Unix split exactly, because its process model was
already `posix_spawn`-shaped:

- **`SYS_SPAWN` carries the environment explicitly** and the kernel
  keeps none of it. It outgrew three argument registers doing so, and
  became a `struct spawn_msg` rather than a second syscall number --
  the shape `SYS_SETTING` and `SYS_WIN_REQUEST` already use. One spawn,
  one shape.
- **`environ` lives in libsys**, not tolibc, because crt0 is libsys and
  argc/argv/envp arrive together -- the startup vector is one thing and
  one layer owns it. That is also what let `sys_spawn()` pass `environ`
  automatically, so tosh, init and the WM inherit with no change at all.
- **`sys_spawn()` is `execv` and `sys_spawn_env()` is `execve`.**
- **init seeds `PATH=/bin:/usr/bin` and `HOME=/`**, and being pid 1 is what makes
  that the whole system's environment. Deliberately small: two things
  that are TRUE here, rather than a list copied from a Unix that has
  daemons and terminals to describe. `TERM` is absent because any value
  would be a lie a program then acts on.

**The environment blob is a single string, not a `char **`.** `"K=V\0K=V\0\0"`,
so the kernel copies one validated run of bytes instead of walking a
pointer array in user memory and validating each entry -- the same
reasoning that already makes `args` one string. Oversized is REFUSED
(`E2BIG`), never truncated: a child missing half its variables is worse
than a child that failed to start.

**A PROGRAM STARTED BY THE RING-0 SHELL'S `run` HAS NO ENVIRONMENT, and
that is correct rather than a gap.** Inheritance is a library
convention, so a process gets one only if its parent had one to pass --
and the kernel shell is not a ring-3 process. It disappears when the
shell does.

**Where the ownership bug would have been.** The array crt0 hands over
points into the INITIAL STACK, which the C library did not allocate and
must never free. The first `setenv` moves the whole thing to the heap
and sets a flag; without that distinction the second `setenv` frees
stack addresses. glibc carries the same flag for the same reason. The
test catches it in the CHILD rather than the parent, because only an
inherited environment has entries to lose.

## Stage 9 -- the POSIX half, over capabilities that arrived later

The library's ISO C surface was close to complete and its POSIX surface
was almost empty -- not because those functions were hard, but because
`tolibc` was written before the kernel had signals, ptys, termios,
process groups or a waitpid that could report a stop. **The library
lagged the kernel, and the effect was that a program ported from Linux
failed at `#include <signal.h>` rather than at a missing feature.**

**Everything here sits on a syscall that already existed.** No new
syscall was added. What is new is the TRANSLATION -- POSIX's structures
converted to the kernel's, a wait status decoded by macro instead of by
hand -- and that translation is what
`userland/tests/posix_test.c` tests. It deliberately does not re-test
the syscalls; they have their own tests, and a bug in a conversion
looks exactly like the call underneath working, which it is.

- **`<signal.h>`.** `signal()`, `sigaction()`, `raise()`, `kill()`,
  `strsignal()`, `sig_atomic_t`, and the five `sigset_t` operations.
  **`sigprocmask()` is absent and a non-empty `sa_mask` is REFUSED with
  `EINVAL`** -- there is no syscall to block a signal outside its own
  handler, and a call that returned success having quietly not done it
  would leave a caller believing a critical section is protected. That
  is this file's own rule ("declare what can be honoured") applied
  inside a function rather than to a header, and it is the same instinct
  as `kernel/lib`'s parsers rejecting rather than guessing. (Both lifted
  since, as the capability arrived -- see above.)
- **The kernel's `struct sigaction` became `struct k_sigaction`.**
  POSIX's has different field names and carries `sa_mask`; the two
  cannot be one structure. **glibc makes this exact split** and calls
  its kernel-facing one `struct kernel_sigaction`. The rename touched
  twelve files and nothing else, and `SIG_IS_HANDLER` had to stop
  comparing against `SIG_IGN` -- `<signal.h>` redefines the sentinels as
  function POINTERS, as C requires, and a pointer on the right of that
  comparison is a constraint violation. It compares against the literal
  1 now, which is `SIG_IGN`'s value on the line above it.
- **`<sys/wait.h>`.** The macros are the point. `SYS_WAITPID` already
  reported all three outcomes, encoded as three disjoint ranges (a plain
  code, `SIGNAL_EXIT_BASE + sig`, `SIGNAL_STOP_BASE + sig`), and every
  caller decoded that by hand against those constants -- a rule copied
  into each program rather than stated once. **The encoding is not
  Linux's bit-packing and does not need to be**: portable code never
  looks, which is exactly why POSIX specifies the macros and not the
  layout. `WIFCONTINUED` is absent because nothing can report it --
  `SIGCONT` acts at send time and never enters the pending set, so there
  is no moment at which a waiter could observe it.
- **`waitpid()`'s options PICK AN ENTRY POINT** rather than being passed
  through: all four combinations already existed as separate functions
  with separate blocking contracts. The one real translation is
  `SYS_RETRY` becoming a return of 0, since POSIX's `WNOHANG` contract
  is that nothing to report is 0 and a pass-through would read as an
  error to every caller.
- **`<termios.h>`.** A separate `struct termios` rather than a typedef,
  because `t.c_lflag &= ~(ICANON | ECHO)` is the universal idiom and it
  cannot compile against a struct whose field is called `lflag`.
  `tcgetsid()` asks the kernel (`SYS_TCGETSID`); `open("/dev/tty")` --
  and `fopen()`'s -- is `SYS_OPEN_CTTY`, the controlling terminal, so
  pledge's `tty` promise covers it, and `ctermid()` names it. Every other
  device is the kernel's, a row of its device table that `sys_open()`
  asks and devfs lists at `/dev` (`kernel/include/kernel/devnodes.h`);
  `stat()` says `S_IFCHR` for one.
  `c_oflag` is real since 2026-11-11 -- `OPOST`, `ONLCR` and `TAB3`
  (with `TABDLY`/`TAB0`/`XTABS`) round-trip through the terminal, and
  `cfmakeraw()` clears `OPOST` as glibc's does. `c_iflag`/`c_cflag` are
  declared and ignored -- and that is honest rather than sloppy: **there
  is no flow control here to disable and no character size to choose**,
  so ignoring them is not ignoring a request the terminal could have
  honoured. **`VMIN`/`VTIME` travel through `SYS_TCGETATTR2`/
  `SYS_TCSETATTR2`** (`abi/tty_abi.h`'s `tty_termios2`, Linux's termios2
  shape): MIN 0 is a poll or a read timed by TIME, MIN 1 the blocking
  default, and a MIN above 1 reads as 1. Until the kernel could time a
  read (2026-12-17) they were left undefined, so a polling read was a
  compile error rather than a program that hung. `tcsetattr()` MASKS
  `c_lflag` to the bits the line discipline implements (`ICANON`, `ECHO`, `ISIG`, `ECHOCTL`), so this
  header's inert names cannot be stored in a flag space a future
  `TTY_*` bit will want.
- **`<fcntl.h>`.** The names map onto `SYS_O_*`; `O_RDONLY` is 0, which
  is why the kernel never needed a name for it. `open()` takes and
  discards the variadic mode argument, so `open(p, O_CREAT|O_WRONLY, 0644)`
  compiles unchanged against a filesystem with no permission bits.
  **`fcntl()` itself is absent**: its two common uses have named calls
  that cannot be got wrong (`dup2`, `set_nonblock`) and the rest rests
  on machinery this kernel does not have.
- **`getopt()`, and it earns its place by ending a real inconsistency.**
  Every `/bin` program parsed its own arguments, and they disagreed --
  some accepted `-la`, some only `-l -a`. **POSIX behaviour, not
  glibc's**: parsing STOPS at the first operand rather than permuting
  `argv`, which is what BSD does unconditionally and what
  `POSIXLY_CORRECT` selects on Linux. `ls foo -l` meaning different
  things on different systems is the cost of the convenient version.
- **`<sys/types.h>`, `<strings.h>`.** Type names in one place, guarded
  so `<unistd.h>`'s existing `ssize_t`/`off_t` keep working whichever
  header arrives first; `strncasecmp`, `bzero`, `bcopy`, and GNU's
  `strcasestr` (declared in `<string.h>`, as glibc and musl do; added
  for w16's font matching). `strcasecmp` is
  NOT duplicated -- `<string.h>` already has it over `kernel/lib`'s
  `k_strcasecmp`, and a second implementation is what the shared-source
  rule exists to prevent.
- **`<unistd.h>` gained** `getpid`, `pipe`, `setpgid`/`getpgid`/`getpgrp`,
  `tcgetpgrp`/`tcsetpgrp` (POSIX puts those here, not in `<termios.h>`),
  `sleep`/`usleep`, `_exit` and `set_nonblock`. `fork()`, `execv`/
  `execve`/`execvp`, `getppid` and `<spawn.h>`'s `posix_spawn` arrived
  on 2026-09-11 (`docs/design/fork-design.md`); spawn is still what a program
  written for SaunaOS should use.

**WHAT THE TEST FOUND, and it is the usual shape.** Its first termios
check asserted that a terminal starts in `TTY_LFLAG_DEFAULT` -- true of
a terminal at creation, and false for anything a shell spawned, because
every shell here turns `ICANON` and `ECHO` off at startup. It failed
against a correct build. What replaced it tests the conversion in BOTH
directions (set the bits on, read back, clear them, read back), which is
strictly more than the original asserted: a `tcsetattr` that masked
everything to zero would have passed the clearing half alone.

## Stage 10 -- what the NetSurf port needed (2026-10-12)

The third port (`docs/design/browser-design.md`, stage 0) compiled 588 units
against tolibc's headers and reported what was missing, which is the
bar this file set: complete where the capability exists, absent where
it does not. **Three of the gaps were gaps in C itself, found only now**:

- **`EXIT_SUCCESS`/`EXIT_FAILURE` were not defined**, nor C's `EDOM` and
  `EILSEQ`. The last two are the C library's own codes, never returned
  by the kernel, so they live in `<errno.h>` rather than `abi/errno.h`
  (with `EAFNOSUPPORT`, which `inet_pton()` raises).
- **`gettimeofday()` had been declared since the dash port and never
  defined** -- dash only included `<sys/time.h>`, and nothing linked a
  call to it until NetSurf's scheduler did.
- **`strtof()` and the float forms of the exact maths** (`floorf`,
  `ceilf`, `sqrtf` and the rest). `sqrtf` cannot go through the header's
  inline `sqrt()`: in `math.c`, GCC follows `sqrtsd` with a call to an
  out-of-line `sqrt()` to set `errno` for a negative argument. It uses
  `sqrtss`. **That out-of-line `sqrt()` did not exist until stage 12**:
  every caller that cannot prove its argument non-negative needs it.

What was added, each POSIX: `<iconv.h>` (`iconv.c` -- UTF-8, ASCII,
Latin-1, Windows-1252, UTF-16 and UTF-32; anything else refused at
`iconv_open()`, where a caller can still choose a fallback),
`inet_pton()`/`inet_ntop()` (`inet.c`, RFC 5952's canonical IPv6),
`realpath()` (`realpath.c`, over `k_path_resolve()`), `scandir()` and
`alphasort()`, `clock_gettime()`/`clock_getres()`/`nanosleep()` with
`_POSIX_TIMERS` and `_POSIX_MONOTONIC_CLOCK`, `strncasecmp()` reachable
from `<string.h>`, `isascii()`/`toascii()`, and the TYPE headers
`<sys/socket.h>`, `<netinet/in.h>` and `<sys/select.h>`.

**`CLOCK_REALTIME` IS THE KERNEL'S UTC TO THE NANOSECOND**
(`QUERY_CLOCK`'s `utc_ns`, `api/ktime.h`'s software clock), not
`SYS_GETTIME`'s whole seconds. The first version took the seconds, and
it showed at once: NetSurf's scheduler times 10 ms callbacks on
`gettimeofday()`, so every step of a page load waited up to a second.

**STILL ABSENT, each for a reason**: `socket()` and `select()` (the
headers carry their types only -- SaunaOS's sockets are its own calls,
and nothing can wait on several descriptors); `pread()`/`pwrite()`
(the kernel has no positioned read, and an `lseek`-based one races
between threads); the `*at()` family and `dirfd()` (the kernel resolves
paths, not directory handles); and `uname()`, whose `nodename` is the
`system.hostname` setting, which tolibc cannot read without the ring-3
settings layer it sits beneath. NetSurf has a portable path past each,
chosen in `userland/third_party/netsurf/glue/saunaos_config.h`.

`userland/tests/libc6_test.c` checks every addition, with expected
values from the host's Python; two mutations (the IPv6 tie rule, the
UTF-8 overlong check) turned it red on the named check, and the second
needed a test added first -- `C0 80` is refused by the lead-byte table,
so only a three-byte overlong reaches the minimum check.

## Stage 11 -- `pledge()` and `unveil()` (2026-10-16)

OpenBSD's two calls, with OpenBSD's strings, over `SYS_PLEDGE` and
`SYS_UNVEIL` (`abi/sandbox_abi.h`; `userland/libs/libc/pledge.c`). Not
POSIX and not glibc's: Linux has no `pledge`, and a ported program that
calls one under `#ifdef __OpenBSD__` will not find it here unless that
test is widened. The promise words are `PROMISE_WORDS`, one list the
kernel's log, `ps --sandbox` and this parser all read; `"exec"` is
accepted as OpenBSD's name for what `proc` covers here. **Two
deliberate differences**: an unknown word is EINVAL rather than
ignored (a typo would otherwise give nothing up), and a non-NULL
`execpromises` is EINVAL, because SaunaOS keeps ONE set that survives
exec as it is -- a second set would have nowhere to live.
`userland/tests/sandbox_test.c` covers both calls through these
wrappers.

## Stage 12 -- what Duktape needed (2026-10-16)

The browser's JavaScript engine (`docs/design/browser-design.md`, stage 6) is
the first caller of two things:

- **The out-of-line `sqrt()` GCC calls** for a negative argument, to
  set `errno` (`Math.sqrt` cannot prove its argument). It writes `EDOM`
  and returns a NaN, as glibc's does; it is the one function in
  `<math.h>` that sets `errno`. (It was defined under an asm label while
  the header's `sqrt` was an inline; since stage 13 it is an ordinary
  extern, and freestanding C reaches `sqrtsd` through a macro.)
- **`<endian.h>`**: glibc's and the BSDs' byte-order macros
  (`BYTE_ORDER`, `__BYTE_ORDER`) and conversions (`htobe32`, `le64toh`,
  ...), which POSIX 2024 adopted. Duktape's platform header includes it
  on every Unix; it takes its byte order from GCC's own predefines.

And one below the C library: `clock_gettime(CLOCK_REALTIME)` -- which
Duktape's `Date` reads through `gettimeofday()` -- killed a sandboxed
process holding only `stdio`, as the clock is a query record. The
kernel now asks `query` by record class (`docs/decisions.md`,
the sandbox entry).

## Stage 13 -- C99's `<math.h>` whole, for C++ (2026-11-08)

libstdc++ turns on `<cmath>`'s C99 half -- `std::round`, `std::cbrt`,
`std::hypot`, `std::lround`, `std::tgamma`, the `float` and `long double`
overloads -- only if its configure finds EVERY C99 `<math.h>` function in
all three types (`_GLIBCXX_USE_C99_MATH_FUNCS`; GCC 16's
`acinclude.m4`, "ISO C99 function support for C++11 in <math.h>"), and
the C++ module `import std` exports the names unconditionally, so it did
not build without them (`docs/design/cc-design.md`, stage 2). So this stage is
the whole of C99's `<math.h>` and `<fenv.h>`, in the shape the header
comment describes, with the choices in `docs/decisions/build.md`,
"tolibc's long double maths is the x87's, and its four special
functions are double precision":

- **double**: fdlibm's algorithms and coefficients (the set glibc and
  musl descend from), replacing the Taylor series and the Cody-Waite
  reduction of stage 7. **The argument reduction is Payne-Hanek for
  every |x| > pi/4** (`math_pio2.c`, 2/pi to 16,896 bits from
  `tools/gen/gen_libm_tables.py`), so `sin(1e22)` and the double nearest
  a multiple of pi/2 are right to the last bit where stage 7 stopped
  being right at 1.6e6.
- **float**: the double function rounded once.
- **long double**: the x87's `f2xm1`/`fyl2x`/`fyl2xp1`/`fpatan`/`fsqrt`/
  `frndint` with the arguments prepared exactly, and our own reduction
  and polynomials for `sinl`/`cosl`/`tanl`; `erfl`, `erfcl`, `lgammal`
  and `tgammal` are double precision.
- **exact everywhere**: `fmod`/`remainder`/`remquo` by integer long
  division of the mantissas (`math_rem.c`), `fma` by 128-bit products in
  a 256-bit accumulator, rounded once in the current mode (`math_fma.c`),
  and the rounding, exponent and neighbour functions on the bits.
- **`<fenv.h>`** acts on MXCSR and the x87 control and status words
  together, glibc's values and `fenv_t` layout.
- `math_errhandling` is `MATH_ERREXCEPT` (musl's): errors raise the
  floating-point exception and do not set `errno`; `signgam`,
  `lgamma_r` and the `M_*` constants are there too.

**WHAT IT MEASURES**, against the host's glibc 2.44 by
`tools/tests/sweep/libc_diff.py --only math` -- about 370,000 cases over
229 checks (every function in each type, the rounding-sensitive ones in
all four modes), the worst error in ULPs of each, which is the bound it
fails above (`MATH_BOUNDS`):

| Function | double | float | long double |
|---|---|---|---|
| `sin` `cos` `atan` `atan2` `acos` `exp` `exp2` `log` `log2` `log10` `asinh` `acosh` `hypot` | 1 | 1 | 1 |
| `tan` `asin` `atanh` `tanh` `expm1` `log1p` | 1 (`tanh` 2) | 1 | 2 |
| `sinh` `cosh` | 2, 1 | 1 | 3 |
| `pow` | 1 | 1 | 2 |
| `cbrt` | 2 -- glibc's error: the true root is ours | 1 | 1 |
| `erf` `erfc` | 1, 2 | 1 | 1,468 and 3,792 (double precision) |
| `lgamma` `tgamma` | 2, 6 | 1 | 4,471 and 27,030 (double precision) |
| the rest: rounding, `fmod`/`remainder`/`remquo`, `fma`, `frexp`/`ldexp`/`scalbn`/`ilogb`/`logb`, `nextafter`/`nexttoward`, `fdim`/`fmax`/`fmin`, `copysign`, `sqrt`, `nan` | 0 | 0 | 0 |

An ulp from glibc is the true error plus glibc's own, which is under an
ulp for its double functions and zero for its float ones (CORE-MATH,
correctly rounded). Most float results equal glibc's to the bit. `lgamma`
is measured AWAY from its zeros on the negative axis, where its relative
error has no bound in fdlibm, musl or here. The control is `--break sin`
(a kernel coefficient off in its fifth digit: 4 ulp near pi/4, RED) and
`--break fma` (a tie rounded away from even: 1 ulp at exact ties only,
RED against a bound of 0).

**What it found on the way**: stage 4's `ldexp()` returned ZERO for any
result exponent at or below -1023 -- it multiplied by `2^-1023` built
as the bit pattern `0`, so `ldexp(0x1p1000, -2000)`, a perfectly normal
`2^-1000`, came back 0. It is musl's three-multiplication `scalbn()` now.
And `cbrt(-27)` is -3 here, where glibc's is `-0x1.8000000000001p+1`.

**On the machine**, `userland/tests/libm_test.c` checks a table of the
results that depend on the guest's CPU -- every long double
transcendental runs the x87's own instructions, so an emulator that
computes `fyl2x` through a host double would show it there -- and that
`fesetround()` reaches both units and survives a context switch.

**Size**, measured 2026-11-08: the maths is 56 KB of text across 13
objects, so `/lib/libc.so` grew by about 60 KB of text (157 KB to
217 KB, shared by every dynamic program); a static program links only
the functions it calls.

**Still absent, and each is an omission of the ordinary kind**:
`<complex.h>` (libstdc++ then uses its own `std::complex` code rather
than C99's `cexp` and friends), `<tgmath.h>`, the Bessel functions
(`j0`, `y1`, ... -- XSI, not C99), GNU's `sincos`/`exp10`, and C23's
additions.

## Stage 14 -- what GCC on the machine needed (2026-11-08)

`docs/design/cc-design.md` stage 3 built GCC and binutils FOR SaunaOS -- about
two million lines of C and C++ that nobody here wrote, configured by
autoconf, which asks the C library what it has by compiling and linking
against it. That was the best oracle this library has had; what it
found, each with a check:

- **Every POSIX name was `static inline` in its header**, so a
  configure's link test (`char getcwd(); ... getcwd();`) found NONE of
  `<unistd.h>` -- and then libiberty compiled its own `getcwd()`,
  `dup2()`, `strerror()` over the header's. They are all real symbols
  now (`libc/unistd.c`, the signal sets in `signal.c`, `strerror` and
  `strlcpy` in `string.c`); `docs/conventions/build.md` has the rule.
- **A read-write descriptor.** BFD writes every object and program it
  makes through `fopen("w+b")`, and libiberty's temporary files through
  `open(O_RDWR | O_CREAT | O_EXCL)` -- which also meant `mkstemp()`
  had never worked. The kernel's `SYS_O_RDWR` is the descriptor;
  `O_RDWR` is that bit now, and `O_ACCMODE` exists.
- **Update streams.** `"r+"`, `"w+"`, `"a+"` (and `fdopen`'s), as one
  buffer with a direction: F_READ and F_WRITE say what a stream may do,
  F_LASTW what its buffer holds. A turn to reading flushes; a turn to
  writing seeks the descriptor back over the read-ahead and pushback --
  so a caller that skipped the fflush or fseek C requires still gets its
  bytes where it meant them. `tmpfile()` works on top, its file removed
  at `fclose()` (a path-keyed descriptor cannot outlive its unlink).
  `fread()` copies a block at a time, and reads a large one straight
  into the caller's memory, as `fwrite()` already did.
- **The stream table GROWS.** It was `FOPEN_MAX` (8) slots, and a link
  keeps a dozen files open -- every object, every archive, the output.
  The pool is blocks that never move (a `FILE *` is the caller's), the
  first one static, so `fflush(NULL)` walks it without a lock.
- **`posix_spawn()`'s file actions and attributes**, which it refused.
  libiberty starts every child of `gcc` through them. With none, it is
  still one `SYS_SPAWN`; with any, it is `fork()`, the actions in order,
  and the exec -- whose failure comes back over a close-on-exec pipe as
  posix_spawn's own error, moved above every descriptor an action names
  so an action cannot close it.
- **putenv()'s strings were freed.** Replacing a `putenv()` entry freed
  the caller's string -- GCC hands it obstack memory, and every compile
  printed three heap-corruption refusals. Lent entries are listed and
  never freed.
- **And the smaller names**: `mktemp()`, `pathconf()`/`fpathconf()`,
  `getpagesize()`, `asprintf()`/`vasprintf()`, `getrusage()` (the
  caller's own time; `RUSAGE_CHILDREN` refused for the reason `wait4()`
  refuses its rusage), `truncate()`/`ftruncate()` and `fchmod()` (the
  descriptor forms are new syscalls), `<sys/un.h>`, `AF_UNIX`'s name
  (the family itself is refused at `socket()`), BSD sockets over the
  native calls -- `socket`, `connect`, `bind`, `listen`, `accept`,
  `send`/`recv`, `sendto`/`recvfrom`, IPv4 only -- `BYTE_ORDER` in
  `<sys/param.h>`, and glibc's `_STDIO_H`, which `gmp.h` tests before it
  declares its FILE functions.
- **Declared and refusing, and why**: `utime()` answered `ENOTSUP`,
  because no filesystem here could be told a time; binutils calls it
  unconditionally for `-p`, and a build that cannot compile is the
  worse failure. Stage 15 gave it the backend operation.

What GCC wanted and did NOT get, configured away instead (each named in
`tools/build/build_native_toolchain.sh`): `alarm()` (fixincludes, which
is not needed), `getaddrinfo()` (libcody's network mapper), and a host
that takes `-fno-PIE` at a base above 4 GiB.

## Stage 15 -- what GNU make needed (2026-11-09)

`docs/design/cc-design.md` stage 4 cross-built GNU make 4.4.1, unpatched. A far
smaller oracle than GCC, but a different one: make is a program that
RUNS programs, reads the user database for `~`, and decides everything
from file times. What it found, each with a check in
`/tests/posixhdr_test` (the last block) unless named:

- **`<pwd.h>`** -- `getpwnam()`, `getpwuid()` and their `_r` forms, over
  the real `/etc/passwd` since users stage A (2026-11-24, with `<grp.h>`
  and `getgrouplist()` over `/etc/group`, `docs/design/users-design.md`). A name
  or uid not in it finds nothing, errno untouched -- POSIX's "no such
  entry"; a database answering every name would expand `~bob` to a home
  nobody has. **`getlogin()`** is NULL with ENXIO: there is no login to name.
- **`confstr(_CS_PATH)`**, which make (and execvp(), when PATH is unset)
  searches; it is `<paths.h>`'s `_PATH_DEFPATH`, `/bin:/usr/bin`, the PATH
  init sets -- and execvp()'s and posix_spawnp()'s own fallback, which
  was `/bin` alone, is the same constant now. `<paths.h>` is new, with
  `_PATH_BSHELL`.
- **`<ar.h>`** -- the archive format, a header only, for make's
  `lib.a(member.o)` targets.
- **File locks NAMED and REFUSED** at first: `struct flock` and
  `F_GETLK`/`F_SETLK`/`F_SETLKW` answered -1 with ENOLCK, never a silent
  success, and make's `--output-sync` warned and ran unsynchronised.
  They are POSIX record locks now (`SYS_FCNTL_LOCK`, 2026-11-09):
  `posixhdr_test` checks one process's, `flock_test` two processes'.
- **`struct stat` has `st_atim`/`st_mtim`/`st_ctim`** (timespecs, with
  the old names as macros, Linux's shape) since 2026-11-09: GNU make's
  configure looks for `st_mtim.tv_nsec`. An SDK ABI change -- libstdc++
  was rebuilt against it, and a program compiled against the older
  header must be recompiled. `utimensat()`/`futimens()` set the
  nanoseconds (`SYS_UTIMENS`/`SYS_FUTIMENS`).
- **`utime()` and `utimes()` set the modification time** (`SYS_UTIME`,
  TFS3 and ramfs; ENOTSUP elsewhere) -- `touch util.h && make` is how a
  Makefile is told a header changed, and `/bin/touch` did not update an
  existing file. KTESTs in `fs_test.c` and `ramfs_test.c`, both seen red
  with the backend stamping "now" whatever it was told.
- **Not filled, and why**: `_POSIX_VERSION` stays undefined -- it would
  claim all of POSIX.1-2008 -- so make is built `-DPOSIX`, the switch its
  own `makeint.h` names. No `mkfifo()` (make's job server uses a pipe),
  no `pselect()` (it uses its SIGCHLD-closes-a-dup trick, which needs a
  pipe read a signal interrupts -- it does), no `getloadavg()` (`-l`).

Beside the library: `/bin/sh` (dash -- a hard link of it since 2026-11-09 -- which make runs a recipe
with shell syntax under) and `rm -f`, which a `clean` rule means and
`/bin/rm` did not take.

## Stage 16 -- what SDL needed (2026-11-17)

SDL 3 (`docs/design/sdl-design.md`) is the first port that ADDED nothing to
tolibc: 162 of its 167 units compiled on the first try, and the link
of `libSDL3.so.0` named no C-library function as missing. What it
found instead were four things tolibc has on purpose or not yet, each
routed around in SDL's glue rather than faked here:

- **No `pthread_sigmask()`**, because the signal mask belongs to the
  PROCESS. A version that set the process's mask would have let SDL
  block SIGINT and SIGTERM for the whole program from its first
  thread; SDL is patched to skip the per-thread mask instead.
- **No `<semaphore.h>`**: SDL's generic semaphore, over a mutex and a
  condition variable, is compiled in place of its pthread one.
- **No `tm_gmtoff` in `struct tm`** (POSIX.1-2024). Adding it grows the
  struct, and the cross toolchain's prebuilt libstdc++ would hand
  `localtime_r()` a buffer of the old size; SDL's time module takes
  `tz_offset_seconds()` instead.
- **`sigaction` has no `sa_sigaction`**, so SDL is told so
  (`HAVE_SA_SIGACTION` unset) and uses `sa_handler`.

`tm_gmtoff`, `<semaphore.h>` and per-thread masks are on the roadmap, under SDL.

## printf, scanf and strtod agree with glibc (2026-11-10)

A corpus building one C program against glibc on the host and against
tolibc on the machine found the gaps: `%td` printed literally, `%.0f` of
2.5 printing `3`, no `%a`, `%Lf` printed literally WITHOUT consuming its
argument (iostream's `long double` output calls `%.*Lg`), `%n` printed,
`sscanf` with a scanset returning 0, and `%.17g` / `strtod` wrong in the
last digit. All of it fixed together, judged by
`tools/hostchecks/libc_fmt_hostcheck.py`: ~2.2 million comparisons
against glibc -- every flag/width/precision combination over edge values
in double and long double, the integer modifiers, strtod/strtof edge
strings, scansets, and a seeded random sample including the exact
midpoints between adjacent doubles and floats. Red before: 1,129,399 of
2,218,472 disagreed. Green after.

**What printf does now.** C's whole conversion list bar the wide ones and
`'`: `t`, `j` (64-bit, as `z`), `L` (a long double on the float
conversions, `ll` on the integer ones -- glibc's reading), `%n` at every
length modifier (the count the whole output WOULD have, past a
truncation, as the return value does), and `%a`/`%A` in glibc's exact
layout: a double as `0x1.<13 hex>p<exp>`, subnormal `0x0.<13>p-1022`, a
long double from its explicit integer bit (`1.0L` is `0x8p-3`), a
precision rounding to even on the dropped bits.

**THE DECIMAL DIGITS ARE EXACT** (`userland/libs/libc/printf_float.c`). A
finite value is m * 2^e with m < 2^64, so its decimal expansion is
finite: the integer part is m shifted left by e in base 10^9, the
fraction a binary numerator over 2^F that yields 19 digits per multiply
by 10^19. No tables, nothing allocated; both arrays are sized from the
exponent on the stack -- under ~150 bytes for any double, ~2.2 KiB for
a long double at its extremes. Rounding is decided on the EXACT tail
against one half, a tie to even -- glibc's default rounding mode. It is
the textbook exact method (Steele & White's, Dragon4's family) without
Dragon4's shortest-digits search, which printf never needs: it is told
how many digits to print. Ryu or Grisu would be faster and need tables
of powers whose size is the thing this library avoids.

**The conversion runs twice**, once to plan and once to write: rounding
can carry through every digit (`%.2f` of 9.995 is `10.00`, a digit
longer) and the field's padding needs the length before the first byte,
while the digits can be too many to hold (`%.5000Lf`). So the float side
now PADS ITS OWN FIELD through a callback (`k_fmt_float()`'s new shape in
`api/kfmt.h`), where kfmt.c used to pad a 512-byte buffer -- which also
silently truncated any longer result.

**One divergence is deliberate**: `%#g` whose rounding carries into a
new power of ten in the exponent form. glibc prints `%#.2g` of 99.5 as
`1.e+02`, dropping the zeros `#` exists to keep; C says `1.0e+02`
(`#` keeps %g's trailing zeros, and the exponent form's precision is
P-1), and so does tolibc. The host check counts that shape apart.

**strtod/strtof are correctly rounded** (`userland/libs/libc/strtod.c`,
moved out of `stdlib.c`). A first guess from the leading 19 digits, then
EXACT comparison -- big integers, no floating point -- of the text
against the midpoint between the guess and its neighbour, stepping until
the text lies between two midpoints; ties to even. Only the first 800
significant digits are held, and that is exact rather than an
approximation: a midpoint between doubles has at most 768 significant
digits, so the rest can only mark the text "a little more". strtof rounds from the
text directly, never via a double -- `strtof("1.00000005960464477539062501")`
is 1.0000001, where the double route gives 1. The earlier mismatches
were STRTOD's: glibc's `printf` of tolibc's result showed the wrong
double. ERANGE follows glibc: overflow, or an inexact result that is
tiny after rounding (x86's tininess rule), so `strtof("1.17549435e-38")`
-- FLT_MIN, reached by rounding up -- is not an underflow. `nan(N)` puts
N in the payload and `-nan` keeps its sign, as glibc does. Hex floats
round their bits directly, sticky bit and all.

**scanf**: scansets (`%[a-z]`, `%[^=]`, `]` first, ranges, a width), `%n`
at every length modifier, `%Lf` into a long double (it stored a double
into one), `%f` through strtof, and hex-float text (`0x1.8p1`) accepted
as a number's shape.

**`strtold` is correctly rounded to x87's 64 bits** (2026-11-11), by the
same comparison at 80 bits: a pattern is a `u128`, `5^-q` is computed
once per parse, and the big integers -- 11,600 digits held, ~15 KiB --
come from `malloc`, so a parse with no memory is ENOMEM and no
conversion, never a less exact answer. Until then it was strtod
widened, and `LDBL_MAX/100` overflowed to ERANGE (`std::stold` threw).
`libc_fmt_hostcheck.py` compares it with glibc, exact midpoints
included.

**Not done**: the rounding mode is not consulted: glibc's printf
honours `fesetround()`, tolibc's always rounds to nearest.

## Open questions

- ~~**The environment.**~~ BUILT -- see Stage 8 above.
- **What `free()` still does not do.** The process footprint only
  grows. `mmap`/`munmap` exist now, so this is no longer waiting on
  them -- what is missing is for the allocator to serve a large block
  from its own mapping and unmap it on free, which is the standard
  answer (glibc's `M_MMAP_THRESHOLD`) and a real change to
  `heap_core.c`. Fine for everything here, a surprise to ported code
  that allocates in phases; the header says so.
- **`setvbuf()` only sets the MODE.** It ignores `size` and REFUSES a
  caller-supplied buffer, so a program cannot resize a stream's buffer
  at all -- `stdio_test` asserts the refusal, so it is deliberate rather
  than an oversight, but it is a real gap against this library's own
  completeness bar. It is also what stopped `/tests/stdio_bench`
  measuring through stdio: it has to batch into its own buffer and call
  `sys_write()`, because a stdio sweep would have measured one size six
  times. Honouring a caller's buffer needs `F_OWNBUF` to become
  three-valued (static, malloc'd, borrowed) so `fclose` knows whether to
  free it.
- ~~**Whether `libc` and `libuapp` stay separate archives.**~~ DECIDED:
  SEPARATE. A `/bin` program links `libc`; a GUI app links `libc` plus
  the Toykit. It matches the split-by-role convention the build already
  derives things from, and it keeps the libc's audience "any C program"
  rather than "SaunaOS apps" -- which is the whole point of the
  port-capable target. Cheap to do while the libc is new, awkward after.

## printf's conversion coverage, audited (2026-08-24)

`%X` was missing, and the way it was found is the reason this section
exists: `/bin/font` printed `U+%04X slot %d` and got a codepoint where
the slot number belonged. An unrecognised conversion in `kfmt.c` prints
its letters literally and **consumes no argument**, so a gap does not
produce a wrong value -- it shifts every later argument in the call, and
the symptom appears somewhere unrelated. That is the same failure the
`%.3d` precision gap produced when Doom asked its WAD for `STCFN33`.

A FIFTH turned up the same way the second did -- by looking at a screen
and seeing the letters. `edit`'s line-number gutter writes `"%*d "`,
because the column width comes from the file's line count and cannot be
a literal; `*` was unsupported, so the gutter printed `%*d` down the
left margin and ate the width as if it were the value. Both `%*d` and
`%.*s` work now, including C's rules that a negative `*` width means
left-justify and a negative `*` precision means no precision at all.

Reading the switch after fixing `%X` found four more of the same class,
none of them yet in anyone's way: `%p`, `%o`, the `+`, space and `#`
flags, and the `h`/`hh` length modifiers. All are implemented now, with
`h`/`hh` accepted and ignored (promotion has already widened the
argument) but **consumed**, which is the half that matters.

`%n`, `%a`/`%A`, `t`/`j` and `L` arrived on 2026-11-10 -- "printf, scanf
and strtod agree with glibc" below. `%n` had been left out as a security
footgun; a ported program that uses it gets a desynchronised argument
list instead, which is worse. What is still absent: the `'` flag (a
locale's grouping, and there is no locale) and the wide conversions.
Floating point lives behind `k_fmt_float()` because `va_arg(ap, double)`
alone emits SSE in a kernel built `-mno-sse`.

**The guard is `kernel/include/api/kfmt_cases.h`** -- a table of
(format, argument, expected output) cases run as a KTEST and as
`/tests/kfmt_test`, so both compilations of the formatter assert the
same thing. It is exhaustive over conversions and flags rather than a
selection of interesting ones, precisely because "does nothing" and "is
not parsed" are indistinguishable from the output of the conversion
itself -- only the argument AFTER it moves. Every case for a conversion
that could be missing therefore pins a following `%d` as well.

## BUFSIZ, measured (2026-09-16)

`BUFSIZ` is 16384. It was 1024, chosen when `SYS_WRITE_MAX` was also
1024 -- so a larger buffer could only have produced more short writes,
and the constant was a constraint rather than a choice. `SYS_WRITE_MAX`
is 262144 now and that reasoning is gone, which is what prompted
measuring it.

`/tests/stdio_bench` sweeps the buffer size over 64-byte writes, on
ramfs (per-syscall overhead alone) and on the disk (what a user feels).

**THE FIRST ANSWER WAS WRONG, AND THE WAY IT WAS WRONG IS THE POINT.**
Measured under QEMU/KVM, the curve looked flat above 4096: 1024 -> 4096
read as +4% and nothing above it gained anything, so 4096 was chosen
and shipped. On the bare-metal ASUS the same sweep says 1024 -> 4096 is
**6.3x**, with another 2.15x above that. An emulated disk does not model
a journalled write to a real AHCI controller, so the cost the constant
exists to amortise was simply absent. This is CLAUDE.md's rule about
TCG saying nothing about speed, arriving as a wrong constant rather than
as a missed bug -- **do not tune this under emulation.**

Bare metal, 64-byte records, 4 MB x 4 rounds per size, two runs
agreeing within a few percent:

| bufsz | disk KB/s | vs 4096 | per doubling | RAM/proc |
|---:|---:|---:|---:|---:|
| 1024 | 5,441 | 0.16x | | 2 KB |
| 4096 | 33,844 | 1.00x | | 8 KB |
| 8192 | 53,610 | 1.58x | +58% | 16 KB |
| **16384** | **72,797** | **2.15x** | +36% | **32 KB** |
| 32768 | 97,428 | 2.88x | +34% | 64 KB |
| 65536 | 103,896 | 3.07x | +7% | 128 KB |
| 262144 | 128,641 | 3.80x | +24%, 4x the RAM | 512 KB |

ramfs is nearly flat across the whole range (+40% end to end), so the
disk is what this constant is for.

**Why 16384 and not the knee.** The knee is 32768 -- past it, doubling
the memory buys 7% -- and 16384 was chosen on a memory argument that the
measurement then WEAKENED, which is worth recording rather than hiding.

The argument was that the cost is resident rather than reserved:
`elf_load()` allocates and zeroes a frame for every page up to
`p_memsz`, so `.bss` is committed at spawn. That is true, and it is only
true for a STATICALLY linked program (and since 2027-01-01 not for one
either: the loader leaves untouched `.bss` out). Diffing `ps` on the laptop across
the change:

| process | linkage | 4096 | 16384 |
|---|---|---:|---:|
| init | static | 92 KB | 116 KB |
| tosh, netd, ntpd, soundd, logd, clipboardd, fontd, inetd, telnetd | dynamic | unchanged | unchanged |

**Only `init` grew.** Everything linking `/lib/libc.so` -- which is
every `/bin` program and every GUI app -- showed no change at all,
because the buffers are in the library's `.bss` and arrive a page at a
time as they are written. `ps` reports `vmm_user_bytes()`, a walk of the
process's actual mappings, so this is what is mapped and not an
estimate.

So the honest position is that 32768 would probably also have been
affordable, and 16384 is the conservative end of a range rather than a
boundary. It is where it is because the throughput gain above it (+34%,
then +7%) did not look worth revisiting the question for; if a future
change makes stdio hotter, 32768 is the measured next stop.

**What real systems do, and why SaunaOS does not.** glibc's `BUFSIZ` is
8192 and musl's and FreeBSD's are 1024 -- but glibc and FreeBSD both
ignore it in practice and size the real buffer from `st_blksize`, the
filesystem's preferred block, keeping the constant as a fallback. That
is the better design and it is not available here: `struct sys_stat` has
no `blksize` field, so it would be an ABI change. It would also be worth
more here than there, since ramfs and TFS3 want different answers --
ramfs gains almost nothing from a big buffer and pays the same resident
cost for it.

**Two things the numbers do not support.** A measurement taken seconds
after boot read 2.2x slower than the same configuration on a settled
machine, so let the machine idle first. And CPU time under KVM came out
at exactly half of wall in every row, which is not a real figure -- the
bare-metal CPU column is the usable one.

**Fixtures in `stdio_test.c` are sized from `BUFSIZ`, not from
literals.** Three of them meant "larger than the buffer" and said 1280,
3000 and 2048 -- all written against the old 1024, and all of which
would silently stop crossing a boundary once it moved. A test whose
point is a boundary has to derive its size from the thing that moves.
