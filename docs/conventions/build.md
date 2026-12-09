# The build, the userland layout, and releases

The Makefile, how `userland/` is laid out and linked, the driver
registries, versioning and CI.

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

- **`userland/` is split by ROLE, and the build derives things from it
  -- adding a one-file command is a `.c` file; a GUI program or service is a directory with a `component.mk`.** `libs/`
  holds the libraries, headers beside their code: `libs/rt/` (crt0,
  libsys, stack_chk, link.ld), `libs/libc/` (the C library's
  implementation, archived as `libc.a`, its PUBLIC headers -- and ONLY
  those, see below -- in `libs/libc/include/`), `libs/ldso/` (the
  loader) and the toolkit's four, `libs/{base,net,media,ui}/` (below,
  "SHARED RING-3 CODE GOES IN THE LOWEST TOOLKIT LIBRARY"; `tosh` and the saunaos-internal headers that are not
  part of the libc's public surface are libbase's), `apps/` (windowed apps), `services/` (what init or inetd
  starts), `utils/` (command-line programs), `drivers/` (ring-3 drivers:
  the sound plugins), `common/` (code several programs link),
  `tests/` (single-mechanism diagnostics), `third_party/<port>/` (a
  vendored port: `upstream/` is its source, `patches/` our patch files,
  `glue/` OUR side -- `third_party/doom/glue/` holds the DG_* platform
  layer, the sound and music modules and the OPL driver that adapt
  `third_party/doom/upstream/` to this system;
  `tools/checks/check_licenses.py` reads every `upstream/` as a port
  needing its own licence file, `docs/design/tree-design.md` the layout). Glue
  is not under `libs/`,
  whose directories are each archived whole into a library -- Doom's
  objects are GPL and must reach exactly one binary. **The C library and
  the four toolkit libraries are separate**: `libc` (some `/bin`
  programs need only this), then `libbase`, `libnet`, `libmedia` and
  `libui` in that ORDER (the next section), linked toolkit first because
  the toolkit calls the C library and not the other way round. **The first three produce
  objects; the program directories produce one ELF per `.c` (`utils/`,
  `tests/`) or per directory with a `component.mk` (`apps/`, `services/`,
  a command of several files under `utils/`), and the directory also
  says where it seeds** -- `apps/<class>/` to `/bin/wm/<class>/`,
  `services/` and `utils/` to `/bin`, `tests/` to
  `/tests`, which is `docs/reference/filesystem-layout.md`'s distinction stated
  once instead of restated as a Makefile list that could drift from it.
  Only three programs' on-disk names differ from their file names
  (terminal->uterm and gfxdemo->shapes by `INSTALL_AS` in their
  `component.mk`, echo->echo_test by `SEED_NAME_*` in the Makefile). Note `tests/` holds windowed diagnostics too
  (`winclient`, `uiclient`) -- the directories name a DESTINATION.
  **Includes are path-qualified** (`#include "ui/ugfx.h"`) off a single
  `-Iuserland`, so an include line says which layer it reaches into --
  with ONE exception, and it is deliberate: the C library is reached
  with angle brackets off `userland/libs/libc/include/`, because a program written
  elsewhere says `#include <stdio.h>` or it does not compile.
  ELFs build to `build/userland/**`, not into the source tree.
- **mtools DOES NOT READ stdin -- IT OPENS `/dev/tty`, so a CAPTURED
  PROMPT HANGS FOREVER.** Anything here driving `mcopy`/`mmd`/`mformat`/
  `mdir` under `capture_output=True` must also pass
  **`start_new_session=True`**, and a timeout. `tools/build/install_grub.py`
  and `tools/tests/sweep/fat32_test.py` are the two.

  The trap is that the obvious guard is not enough. `capture_output=True`
  sends a child's prompt into a pipe nobody reads, so the natural fix is
  `stdin=subprocess.DEVNULL` -- and mtools sails straight past it,
  because it does not read stdin at all: it opens `/dev/tty` and reads
  the controlling terminal directly. The question disappears into the
  captured stderr and the tool waits forever on a terminal nobody can
  see it waiting on. What that looks like is `make iso` stopping dead
  after the last echoed command, with no output, no error and no
  indication which of a dozen children is responsible -- and
  `make clean-disk` appearing to "fix" it, which sends the next person
  hunting disk corruption that was never there.

  Measured rather than deduced: a hung `mmd` had fd 0 on `/dev/null`,
  fds 1 and 2 on pipes, and **fd 4 on `/dev/tty`**, parked in
  `wait_woken`.

  `start_new_session=True` makes the child a session leader with no
  controlling terminal, so its `open("/dev/tty")` fails with ENXIO, it
  gives up, and its complaint lands in the captured stderr where the
  caller reports it -- an invisible hang becomes a visible error naming
  the real problem. The cost is that such a child no longer receives the
  terminal's Ctrl-C, which is what the timeout is for.

  Two smaller rules fell out of the same hunt. **A timeout nobody waits
  out teaches nothing**: the budget is 60s because the first person to
  hit this killed the build by hand at 18s, and the 180s guard tried
  first would never have shown them anything. And **`fsck.fat` cannot
  check a `<(process substitution)`** -- it seeks, a pipe cannot be
  seeked, and the advice fails with `Seek to 0:Illegal seek`. `dd` the
  partition to a real file first.

- **THE C LIBRARY IS CALLED `tolibc`** (formed like `tosh`: SaunaOS +
  `libc`), it lives in `userland/libs/libc/` with its public headers in
  `userland/libs/libc/include/`, and its archive is `libc.a` -- the NAME is for
  people, the FILENAME is what a linker expects. `userland/libs/libc/README.md`
  is its front page. **Its bar for adding a function is the OPPOSITE of
  everything else here**: `tools/`, Toykit and the kernel toolkit all
  want a second real caller, and tolibc aims to be COMPLETE, because its
  audience is code that has not been written yet. What is absent is
  absent for a stated reason (`fork` -- the process model is
  posix_spawn-shaped; `VMIN`/`VTIME` -- a non-canonical read is
  always VMIN=1; `select`/`poll`, locales and threads -- deliberately
  not pursued), never for lack of a caller.
- **A SHARED LIBRARY TAKES NO NEW `sys_*` CALL FROM THE PROGRAM -- IT
  USES `sys_call()`.** The runtime (`userland/libs/rt/`) is linked into
  every program, and `libc.so` and the other `/lib` libraries find their
  `sys_*` functions in the program that loaded them. A library that starts
  calling one added since a program was built cannot load beside it:
  `ld-toy: undefined symbol`, exit 127 before `main`. e871e149's
  `prctl()` did that, and the optional ScummVM build stopped starting.
  `sys_call(SYS_X, ...)` is in every runtime there has been;
  `tools/checks/check_libc_imports.py` freezes the set a library may
  import.

- **WRITE C LIBRARY NAMES, AND REACH FOR `sys_*` ONLY WHERE THERE IS NO
  EQUIVALENT** (standing instruction, 2026-09-01). `open`/`read`/`write`/
  `close`/`lseek`/`unlink`/`rename`/`mkdir`/`chdir`/`getcwd`/`dup`/
  `dup2`/`pipe`/`getpid` all exist and are what every C programmer
  already knows; `sys_open` and friends are the layer underneath, not
  the interface. `userland/utils/` is written this way throughout, and six
  of its programs now include no SaunaOS header at all.

  **It costs nothing to mix.** `errno` and `sys_errno()` are the SAME
  storage (`userland/libs/rt/sys.c`), so `base/cmd.h`'s `cmd_fail()` reports
  the right reason whichever spelling opened the file, and the `O_*`
  names are aliases of the `SYS_O_*` bits rather than a second numbering.

  **What stays `sys_*`, because nothing in POSIX means it**: everything
  window-, query-, setting-, spawn- and signal-shaped, `sys_stat` (there
  is deliberately no `stat()` -- `<sys/stat.h>` says why), `sys_listdir`
  where a program wants the raw array rather than `<dirent.h>`'s `DIR`,
  and `sys_print`, which `base/cmd.h` uses on purpose because fd 2 is the
  kernel log here.

  **Two traps a mechanical rename walks straight into**, both found by
  the compiler when this conversion was done and neither visible in a
  diff: **`getcwd()` returns a POINTER** where `sys_getcwd()` returned an
  int, so a surviving `< 0` test is always false and the fallback it
  guards never fires; and **POSIX `mkdir()` takes a mode**, so
  `mkdir(path)` fails to compile rather than silently doing something
  else. Convert with `-Wall -Wextra` in the loop and read every warning.

- **THE POSIX HALF IS HEADERS OVER SYSCALLS THAT ALREADY EXIST**, and
  the rule that governs it is `docs/design/libc-design.md`'s: **declare what
  can be honoured, and nothing else.** `<signal.h>`, `<sys/wait.h>`,
  `<termios.h>`, `<fcntl.h>`, `<sys/types.h>`, `<strings.h>` and
  `getopt()` add no syscall -- what they add is a TRANSLATION, and
  `userland/tests/posix_test.c` tests only that, because the calls
  underneath have their own tests and a conversion bug looks exactly
  like them working. **The kernel-facing `struct sigaction` is
  `struct k_sigaction`** and POSIX's is a different structure converted
  at the call, the split glibc makes for the same reason. **A request
  that cannot be honoured is REFUSED, not ignored** -- `VMIN`/`VTIME`
  are left undefined rather than accepted and dropped, which is the same
  reject-rather-than-guess rule `kernel/lib`'s parsers follow. A refusal
  lasts only until the kernel can honour the request: a non-empty
  `sa_mask` was `EINVAL` until the kernel blocked it at delivery
  (2026-12-01), and dash -- which fills it and ignores the error -- ran
  with no signal handler at all meanwhile. And
  **`tcsetattr()` masks `c_lflag` and `c_oflag`** to the bits the line
  discipline implements (`ICANON|ECHO|ISIG|ECHOCTL`; `OPOST|ONLCR|TAB3`),
  so `<termios.h>`'s inert names never reach a flag space a future
  `TTY_*` bit will want.
- **`SYS_WRITE_MAX` IS A THROUGHPUT CONSTANT, NOT JUST A BUFFER SIZE.**
  Its value is in `kernel/include/abi/syscall_abi.h`, which is the only
  place worth reading it from -- it has been raised three times. Every `fs_write*()` call is one complete TFS3
  transaction and `txn_commit()` ends with TWO barriers, while
  `do_write()` commits once for the whole range however large -- so the
  cap decides how many device flushes a megabyte of ring-3 writing
  costs. At its original 1 KiB that was 2048 per MiB against the 2 the
  ring-0 `stress` command pays, which is why a ring-3 write measured
  ~30x slower than the same bytes from the kernel shell. The first raise
  (to 64 KiB) measured 3.4 -> 114.3 MB/s sequential write. **The remaining gap is
  architectural**: Linux does not flush on write at all (page cache,
  writeback on a timer, journal commit every ~5 s), so SaunaOS is making
  a stronger promise and paying for it. **And raising it nearly
  deadlocked pipes** -- `pipe_write()` is all-or-nothing and parks a
  writer that does not fit, which was safe only while 1024 <
  `PIPE_BUF_SIZE`; `pipe_fd_write()` clamps explicitly now. A
  constant three files away was load-bearing for an invariant nothing
  checked.
- **`sys_write()` COMPLETES THE WHOLE BUFFER, because the kernel caps one
  write at `SYS_WRITE_MAX` and a short write loses data SILENTLY.** The cap is an artefact of the bounce buffer the kernel
  copies through, not a promise -- but libsys returned the short count
  and left the remainder unwritten, so every caller that ignored the
  count (which is most of them: a write to a terminal "cannot fail")
  truncated its output at the cap, 1 KB at the time. `/bin/less` is how it surfaced: a
  screenful of ~1.5 KB came out as seventeen lines cut mid-word, with
  the status line -- which sits at the END of the frame it builds --
  never written at all. It looked like a pager bug for two rounds of
  fixing. `/bin/cat` was unaffected only because it streams in
  1024-byte chunks by construction, and its comment says why.
  **Asking for 2000 bytes means 2000 bytes**, the same rule
  `kfmt.h` states for formatting: never silently produce a truncated
  value.
- **AN UNRECOGNISED printf CONVERSION DESYNCHRONISES EVERY ARGUMENT AFTER
  IT, AND `kfmt_cases.h` IS THE TABLE THAT STOPS A FOURTH ONE.**
  `kernel/lib/kfmt.c` is the kernel's formatter AND tolibc's `printf`,
  and its unknown-conversion path emits the letters literally and
  CONSUMES NO ARGUMENT -- so a missing feature corrupts output that has
  nothing to do with it, arbitrarily far away. It has shipped three
  times: `%.3d` ignored on integers (Doom asked its WAD for `STCFN33`
  instead of `STCFN033` and died at startup); `%X` missing entirely
  (`/bin/font` printed a codepoint where a slot number belonged, because
  the `%X` ate nothing and the `%d` after it read the wrong slot); and
  `%p`, `%o`, `%+d`, `% d`, `%#x` and `%hd`, all found by auditing the
  switch after the second one; and `%*d` -- the width taken from an
  argument -- found the way the second one was, by looking at the screen
  and seeing the letters. Three things:
  - **EVERY CONVERSION AND FLAG C DEFINES HAS A CASE, INCLUDING THE ONES
    THAT DO NOTHING HERE** -- `h`/`hh` are accepted and ignored, because
    promotion has already widened the argument; what matters is that
    they are CONSUMED. "Does nothing" and "is not parsed" look identical
    until the argument after them moves.
  - **THE CASES ASSERT CONSUMPTION SEPARATELY FROM RENDERING.** A case
    puts a second `%d` after the conversion under test and pins ITS
    value; one that checks only the first conversion's output passes
    happily while the rest of the line is wrong.
  - **THE TABLE IS RUN FROM BOTH RINGS** -- a KTEST and
    `/tests/kfmt_test` -- the `klineedit_cases.h` pattern, because kfmt
    is compiled twice and its header is one file over two
    implementations, so a kernel include in the shared half silently
    takes `snprintf` away from ring 3.
- **`tolibc` GREW A SECOND PORT'S WORTH OF FUNCTIONS, AND ONE OF THEM
  WAS A BUG.** Doom needed `remove()`, `rename()` (both of which
  `<stdio.h>` had listed as deliberately absent, under the old
  second-real-caller bar), `mkdir()` with a new `<sys/stat.h>`,
  `access()` and `system()`. Three things to know. **`<sys/stat.h>` has
  no `stat()`** -- `struct stat` is mostly fields TFS3 does not have, and
  inventing zeroes would let ported code compile and then branch wrongly
  on `st_mode`. **`access()` can only answer `F_OK`**, since there are no
  permission bits to check. And **`system()` needed `/bin/tosh -c` to
  exist** first. The bug was `kfmt.c` ignoring `printf` precision on
  integer conversions: `"%.3d"` of 33 gave `33`, so Doom asked its WAD
  for a lump that does not exist. That file is compiled into both rings,
  and its own tests asserted the old behaviour -- see
  `docs/decisions.md`. **The same gap on `%s` outlived it**, deliberately
  and for a stated reason (truncating changes a value) that was the wrong
  reading: a precision on `%s` is the CALLER naming a maximum, which is
  the whole `%.*s` idiom, so dropping it renders a different string than
  was asked for. It surfaced as a File Manager rename producing
  `one.txt (1).txt`. Both are now in `kfmt_cases.h`, which is where a
  third one goes.
- **WHEN IMPLEMENTING A SPEC, DISAGREE WITH AN INDEPENDENT
  IMPLEMENTATION ON PURPOSE.** A self-test cannot catch an EXPECTATION
  being wrong, because the same person wrote the code and the
  assertions -- a shared misreading of the spec passes both halves
  happily and looks like coverage. So anything here that implements a
  documented format or grammar is also run against something that
  shares no code with it:

  | tool | ours | the oracle |
  |---|---|---|
  | `tools/hostchecks/regex_hostcheck.py` | `tolibc`'s `<regex.h>` | GLIBC |
  | `tools/tests/sweep/libc_diff.py` | `tolibc`'s printf, strtol and `<math.h>` | GLIBC |
  | `tools/hostchecks/uimg_hostcheck.py` | the JPEG decoder | libjpeg |
  | `tools/tests/sweep/fat32_test.py` | `kernel/fs/fat32.c` | `mtools` + `fsck.fat` |

  **Every difference is then a bug or a documented decision, with no
  third category** -- `regex_hostcheck.py`'s `KNOWN_DIVERGENCES` is that
  rule made mechanical, and an unexplained difference fails.

  **A tolibc MATHS FUNCTION'S ACCURACY IS ITS ROW IN `MATH_BOUNDS`**
  (`libc_diff.py`): the worst ULPs from glibc it may reach, measured,
  and the number `docs/design/libc-design.md` stage 13 publishes. A change that
  needs a looser bound is a change to that documentation, said in the
  commit -- not a test edit. And the oracle is not the truth: where they
  differ by more than glibc's own error, compute the true value (an
  integer root, a `Fraction`) before deciding which is wrong; glibc's
  `cbrt` lost that comparison.

  **The oracle is also where a strong assertion comes from.** "The file
  reads back" is satisfied by a driver whose on-disk format is privately
  wrong, since it is reading its own bytes; "a 185 KiB BINARY extracted
  by mtools is byte-identical to the build artifact" is not. Reach for
  the check the other implementation makes possible, not the one your
  own code makes convenient.

  **The cost, stated:** the oracle is a HOST tool, so these cannot be in
  the gate -- `preflight.sh` must not start requiring `mtools` or
  `dosfstools`, the same rule that keeps Docker out of it. They SKIP
  cleanly when the tool is absent, and a skip is counted apart from a
  pass.
- **In ring 3 the toolkit is reachable under the C names -- don't
  hand-roll a `my_strlen` or a digit loop there either.**
  `#include <string.h>` for `strlen`/`strcmp`/`strlcpy`/`mem*`/the
  `ctype` handful, `#include <stdio.h>` for `snprintf`. **They are
  ANGLE-BRACKET includes off `userland/libs/libc/include/`**, which is on the
  ring-3 path AHEAD of `kernel/include/api` -- both directories hold a
  `string.h` and an app asking for `<string.h>` means the C library's.
  The toolkit's own is `<kstring.h>`. These are
  NOT a second implementation: they are the same `k_*` code, compiled a
  second time into `libc`, so a ring-3 `strlen` and the kernel's
  `k_strlen` cannot diverge. Reach for `knum.h`'s `k_utoa`/`k_htoa`
  directly when you need a fixed-width number -- kfmt's printf has
  zero-pad widths for numbers and `%Ns`/`%-Ns` column padding for
  STRINGS (a value longer than its field pushes the column rather than
  being truncated), and a `*` width taken from an argument.
  **`<ctype.h>`, `<assert.h>`, `<setjmp.h>`, `<dirent.h>`, `<unistd.h>`
  and `<errno.h>` exist too**, with `strtol`/`qsort`/`bsearch`/`realloc`
  in `<stdlib.h>`. Two things to know: **`qsort` IS NOT STABLE** and
  must not replace `uui_table`'s or `dirsort`'s insertion sorts, which
  are stable on purpose; and **`<unistd.h>` OMITS what this OS does not
  have** (`fork`, `exec`, `select`) rather than stubbing it, so a port
  that needs one gets a link error saying so.
  **`<time.h>` exists**, and **`time()` is UTC** -- the same reckoning
  as a file's `st.modified`, because the kernel hands out nothing else.
  `localtime()` is a real conversion: `userland/libs/libc/tz.c` reads
  `/etc/timezones` and applies the city's offset and its DST rule,
  `tzset()` re-reads the selection, and `tz_localize()` does the same
  for the broken-down time `SYS_GETTIME` returns. That is glibc's shape.
  `clock()` is absent (a process cannot learn its own pid). The calendar
  arithmetic is `api/caltime.h`, compiled into both rings.
  **`printf`, `FILE` and the stream layer exist** (`#include <stdio.h>`)
  -- buffered, with `stderr` unbuffered and a terminal line buffered.
  The trap that comes with that: **output not yet flushed is LOST if a
  program leaves without going through `exit()`**, which `sys_exit()`
  does. `"r+"`, `"w+"` and `"a+"` are update streams over one
  read-write descriptor (`SYS_O_RDWR`), and turn direction by themselves.
  **`malloc`/`free`/`calloc` DO exist** (`#include <stdlib.h>`), and
  they are not a second allocator: they are `kernel/lib/heap_core.c` --
  the kernel's own free list -- compiled a second time with `SYS_SBRK`
  behind it instead of the frame allocator (`api/heap_os.h`). A region
  of 128 KiB or more is its own `mmap` and goes back to the kernel when
  wholly free (glibc's mmap threshold); smaller ones come from sbrk,
  whose break never moves down, so **a freed small block stays this
  process's**. A fresh region's pages arrive on touch. What still does
  **`%f`/`%e`/`%g` work in ring 3 and NOT in the kernel**, which is a
  linked split rather than a flag: `kfmt.c` calls `k_fmt_float()` and
  each build links one implementation, so a `%f` in a KERNEL format
  string emits literally instead of printing a wrong number. `<math.h>`
  carries the exact functions only -- no `sin`/`exp`/`pow`, which are a
  link error by design. What does NOT exist, on purpose: a locale,
  threads, TLS. (`errno`
  DOES -- `sys_errno()`/`sys_strerror()` over `abi/errno.h`; the C
  spelling is what is still missing. See `docs/design/libc-design.md`.)
  Three traps, all of which fail quietly: a header named `string.h`
  including `"string.h"` finds ITSELF (hence the `<>`), an archive
  member cannot be named `string.o` twice (hence `cmem.c`), and
  `USERLAND_CFLAGS`'s `-fno-tree-loop-distribute-patterns` is what stops
  a real `memcpy` recursing into itself through `k_memcpy` -- it LINKS
  and blows the stack at runtime.
- **EVERY RING-3 PROGRAM CARRIES A TLS BLOCK, AND `crt0` INSTALLS IT
  BEFORE `main()`.** `userland/libs/rt/link.ld` places `.tdata`/`.tbss` and
  exports the three numbers that describe them; `userland/libs/rt/tls.c`
  lays a block out and points `%fs` at its END, which is the x86-64
  psABI's variant II -- a `__thread` variable lives at a NEGATIVE offset
  from the thread pointer. `USERLAND_CFLAGS` carries
  `-ftls-model=local-exec` so an access is a fixed `%fs:offset` and
  nothing else. **A shared object may NOT use local-exec**: one with
  `__thread` data compiles without it (the Makefile's `TLS_DL_CFLAGS`),
  and `/lib/ld-toy.so` lays out every module's block, installs the first
  thread's TLS itself, and gives `pthread_create()` its areas
  (`ldso_api.h`'s `tls_alloc`). In a dynamic program, `rt/tls.c` then
  leaves `%fs` alone. A library that `dlopen()` loads must use
  global-dynamic; initial-exec is refused by name.
  **Two traps, both paid for.** The block must be
  `align_up(memsz, the SEGMENT's alignment)` -- rounding to anything
  else silently shifts every variable under the offsets that read it.
  And **a linker symbol's address is data, which GCC does not believe**:
  the address of a declared object cannot be null, so a loop bounded by
  one is compiled bottom-tested and a size of 0 counts to 2^64 -- a
  page fault in every ring-3 program, once. The geometry is DATA now
  (three QUADs `link.ld` writes into `.rodata`, read as an ordinary
  struct), which retired the old `linker_value()` asm-laundering AND
  was forced anyway by `-fpie`: RIP-relative addressing cannot name an
  *ABS* symbol whose "address" is a value like 16. Keep it data; do
  not reintroduce value-carrying symbols.
- **RING-3 CODE HAS A FRAME BUDGET, and a link-time bound on the
  image.** `USERLAND_CFLAGS` carries `-Wframe-larger-than=2048` and
  `userland/libs/rt/link.ld` `ASSERT`s that the image stays below
  `UADDR_HEAP_BASE`. **A big local array in ring 3 is the thing to look
  for** -- the worst found was 20,608 bytes, when the stack was 16 KiB
  with a one-page guard. The stack grows anywhere in 8 MiB now, over a
  1 MiB guard, so such a frame is no longer fatal; the warning still
  names a function spending the stack.
- **READING A WHOLE FILE IS `base/ufile.h`, AND THE PART IT EXISTS FOR IS
  THE LOOP.** `ufile_slurp(path, cap, &buf, &len)` returns a fresh
  allocation the caller frees, `ufile_read_head(path, buf, cap)` reads a
  header for a caller deciding WHAT a file is. Three places had written
  the same twenty lines -- `/bin/install`, `media/uimg.c`, `ui/ugfx.c` --
  and the part that is invisible in all three is that **`sys_read()` may
  return SHORT**, so the read is a loop; a single call that happens to
  fill the whole file on the shipped filesystem is a latent bug on any
  other one. Two things to know. **It reports an OUTCOME, not an
  errno**, because EMPTY and TOO_BIG are both `EINVAL` and "the file is
  larger than this decoder will read" is not the same sentence as "the
  file is empty" -- uimg's wording reaches a person in the Image Viewer.
  And **it REFUSES an oversized file rather than reading a prefix**, the
  same rule as `fs_read_into()` in the kernel: a truncated JPEG decodes,
  to a grey-tailed picture that reads as a decoder bug.
- **A COST CEILING IS COUNTED, NEVER TIMED.** A test that guards
  against something getting expensive asserts a COUNT -- syscalls from
  `strace -c`, files opened, bytes read -- because a time wobbles with
  whatever else the machine does: a time ceiling either flakes or is set
  so loose it catches nothing. Set it several times today's count and
  far below the bad one, and say both in the check's line
  (`tests/settingcost_test`). A `/tests` program that spawns and waits
  is registered SPAWNED (exit code `None`) in `tools/tests/gate/usertest_run.py`
  (a choice from when `run`'s loader could not `waitpid`; `run` can now).
- **A SELF-CHECKING `/tests` PROGRAM REPORTS THROUGH `userland/libs/base/utest.h`,
  AND ITS EPILOGUE IS ONE LINE IN ONE SHAPE.** `utest_begin(name, title,
  flags)`, `utest_check(ok, what)` (or `_check_detail` / `_checkf` for a
  formatted one), `utest_notef()` for a measurement that is not a check,
  `utest_skip()` for a fixture the image was built without, and
  `utest_end()` as the return value. Every line carries the test's name,
  because a spawned test's output lands in the kernel log between
  everything else the machine says and the runner scopes its FAIL search
  to lines that name the test. Five things to know. **It writes with
  `sys_write()`, never through stdio** -- a test of the stream layer must
  not report through the thing under test, or a broken `fputs` takes the
  FAIL line with it. **`UTEST_VERDICT_FILE` replaces the hand-rolled
  `/tmp/<name>.out`** every spawned test used to carry, and STREAMS
  rather than buffering, so a test that dies part-way leaves the lines it
  reached -- which the 2-4 KiB buffers it replaced could not. **Zero
  checks is a FAILURE**, so an emptied table cannot read as green.
  **`tools/tests/gate/usertest_run.py`'s table states its expected strings only
  where a test DEVIATES** from that epilogue; `None` means the default,
  which is what took it from a string per test to a handful of
  exceptions. And **where a test's own `check()` takes its arguments in
  the other order, it keeps a three-line adapter** rather than having a
  hundred call sites transposed by hand: a transposed pair compiles and
  INVERTS the check, which is the failure a green suite hides.
- **Every ring-3 program is just a `main()`.** `userland/libs/rt/crt0.asm`
  provides `_start` (reads argc/argv off the stack per SysV, calls
  `main`, passes its return to `sys_exit`) and `userland/libs/rt/sys.c` is
  libsys -- one typed wrapper per syscall. **Never hand-roll an
  `syscall` stub in a new program**; that duplication across twenty
  files is exactly what libsys replaced. **A program names no other
  objects either** -- the toolkit libraries are on every link line
  (`.so`s under `--as-needed` for a dynamic program, `.a`s with
  `--gc-sections` for a static one), so each binary gets exactly what
  it references. Adding a GUI app is a directory
  `userland/apps/<class>/<name>/` (its `<name>.c` and a `component.mk`)
  with no Makefile edit. Three things this depends on, all easy to break:
  `userland/libs/rt/link.ld` must match `.text.*` (function-sections put
  every function in its own section, and a script matching only `.text`
  links an empty program that faults at its entry point); the archives
  must come LAST on the link line; and each archive rule **deletes the
  archive before rebuilding it**, because `ar rcs` never removes a
  member whose source file is gone, so a deleted or renamed `.c` leaves
  its object inside forever and the build quietly links the deleted
  file's code until the two versions differ. `sys_call()` is the raw
  escape hatch, for the `/tests` diagnostics that poke the raw ABI on
  purpose. Two things before touching `crt0.asm`: the entry ABI is the
  STANDARD SysV stack layout (argc at `(%rsp)`), and `%rsp` must be
  **16-aligned before `call main`** -- a `sub rsp, 8` there looks like
  it restores the old convention and instead faults every SSE-using
  binary while leaving plain ones working, see `docs/decisions.md`.
- **WHAT GOES ON THE MEDIA IS `$(KERNEL_MEDIA)`, NOT `$(KERNEL)`.**
  With `option compress = yes` (the default) it is the kernel GZIPPED,
  and **GRUB decompresses it** -- by CONTENT, so the file keeps the name
  `kernel.bin` on the media and nothing in SaunaOS inflates anything.
  1.74 MB -> 745 KB, which is ~6 s -> ~2.7 s of every `remote.py flash`.

  **THE DISK NEEDS `gzio` IN ITS CORE IMAGE** (`tools/build/install_grub.py`'s
  `CORE_MODULES`), and without it a compressed kernel fails SILENTLY --
  measured: no serial output at all, which reads like a dead machine
  rather than a missing GRUB module. The ISO is unaffected because
  `grub-mkrescue` ships the full module set.

  **It is a SEPARATE FILE, not `$(KERNEL)` gzipped in place**, because
  `panic_resolve.py`, `make debug` and the whole DWARF story want the
  ELF -- and because `remote.py flash` verifies by hashing the local
  file against the machine's, so the two have to be the same bytes.
  `flash` defaults to the media copy for that reason, falling back to
  the ELF when it has not been built.

- **`build.conf` IS THE KERNEL CONFIG: WHICH DRIVERS ARE MODULES AND
  HOW THE BUILD IS TUNED.** `option <name> = <value>` lines sit beside
  the `<driver> = builtin|module` ones -- FreeBSD's `conf/GENERIC` and
  Linux's `.config` both keep the two together, because "what is in this
  kernel" and "how is it built" are one question asked twice.

  **AN UNKNOWN OPTION IS A BUILD FAILURE**, naming the real ones. A
  misspelt `strp = no` quietly doing nothing is exactly as invisible as
  a misspelt driver, and worse in consequence: the file is what somebody
  will believe about the build.

  **THE INCLUDE IS AT THE TOP OF THE MAKEFILE AND THE POSITION IS
  LOAD-BEARING.** Every setting it carries is a `?=` default further
  down (`KCMDLINE`, `GRUB_TIMEOUT`, `STRIP`, `COMPRESS`), and `?=` takes
  the FIRST value it sees -- so an include placed after them silently
  does nothing. That happened, and the symptom was `grub_timeout = 5`
  in the file producing `set timeout=0` in the built config with no
  error anywhere. Two consequences: the block sits above every default
  it can set, and `.DEFAULT_GOAL := all` is pinned beside it, because
  the first TARGET in a makefile is what a bare `make` builds and that
  block carries one.

  **THE DEBUG BUILDS ARE OPTIONS TOO** (`ubsan`, `kasan`,
  `debug_preempt`, `lockdep`, `debugcon`), written out at their defaults, so the
  file says how this checkout builds. **A BOOL OPTION ARRIVES AS `0`,
  NOT EMPTY**, so a variable it can set is tested with `$(filter
  1,$(X))`, never `$(if $(X),...)`, which reads `0` as on. The list
  itself is `tools/build/build_conf.py`'s `OPTIONS` table; name no
  options here.

  **`build.local.conf` IS READ ON TOP, AND IS UNTRACKED**: what `make
  menuconfig` saves, Linux's `.config` beside a committed `defconfig`,
  so an experiment cannot be committed by accident. `preflight.sh` names
  its overrides and `update_server.py --publish` refuses a build made
  with one. Its include is `conf.mk`, regenerated on EVERY make and
  moved only when it changed: the local file can be DELETED, and a
  vanished prerequisite never remakes anything. **So conf.mk says only
  what the LAST make read**: the publish refusal and preflight read
  `build/seed-overrides`, which the seed step writes with the tree it
  stages.

  **A PROFILE (`PROFILE=release`, `configs/<name>.conf`) is read INSTEAD
  of the local file**, FreeBSD's KERNCONF shape: a profile build is
  committed files alone, and publish's profile check passes build.conf
  alone or `release` -- a debug profile's KASAN kernel never becomes
  main. A release-profile staging is still not the one preflight tested
  (preflight needs the debug console), so the preflight stamp refuses it
  without `--force`; that is the stamp working, not a bug.
  `NOGPL` is a bool option too, so it is tested `$(filter 1,...)` like
  `EXTRAS`.

  **It is a generated file, not a `$(shell)`**: `$(shell)` collapses
  newlines to spaces, which would split `KCMDLINE ?= video=1920x1080
  nokaslr` into two assignments. Unlike the `.d` files it has a real
  rule, so it never reaches the built-in one this file warns about.

  **A COMMAND-LINE VARIABLE STILL WINS.** The emitted assignments are
  `?=`, and make ranks a command-line variable above any makefile
  assignment -- so the file is the checkout's default and `make STRIP=0`
  is one build. **And the media targets depend on it**: `seed`, `iso`,
  `usb-image` and `live-iso` each list `$(BUILD)/conf.mk`, or a changed
  option leaves an already-built `grub-disk.cfg` alone and does nothing.

  `option extras = yes` is the one that reaches the NETWORK, and this
  file is tracked -- committing it makes every clone's build download.

- **`STRIP=0` AND `COMPRESS=0` ARE THE TWO ESCAPE HATCHES, AND BOTH
  NEED A STAMP TO WORK AT ALL.** `make STRIP=0 all` keeps the kernel's
  debug information in `build/kernel.bin`; `make COMPRESS=0 live-iso`
  ships the live image plain. Both default to on.

  **A FLAG IS NOT A HEADER, AND THE `.d` FILES ONLY TRACK HEADERS.**
  Without `build/.strip-flag` and `build/.compress-flag`, `make STRIP=0`
  after an ordinary build relinks NOTHING -- make sees `kernel.bin` up
  to date and the flag silently does not apply, which is the same class
  of trap this file already records for a `CFLAGS` change. Each stamp is
  rewritten only when its value changed, so a repeat build with the same
  flags relinks nothing.

  **The choice is made in the SHELL, not with `ifeq`.** A recipe's `if`
  is evaluated when the recipe runs, so it cannot be caught out by when
  the variable arrived -- the hazard the `make run` axes document at
  length.

- **`UBSAN=1` INSTRUMENTS BOTH RINGS, AND ITS STAMP IS A PREREQUISITE
  OF EVERY COMPILE RULE.** `-fsanitize=undefined` goes into `CFLAGS` and
  `USERLAND_CFLAGS` (so every variable derived from them), and a failed
  check calls `kernel/lib/ubsan.c`, which is compiled into the kernel
  and into libc. Three things to keep true:

  - **A new compile rule lists `$(BUILD)/.sanitize-flag`** (one stamp
    for `UBSAN` and `KASAN`), or toggling either leaves that rule's
    objects built the other way -- a mixed build that links and says
    nothing.
  - **Code that runs where no handler can be called goes in
    `UBSAN_EXCLUDE`**: crt0/`userland/libs/rt/` and `ld-toy` (linked without
    libc), the relocation walk, the kdebug stub, and the runtime itself.
    It is matched against `$<`, so a rule whose flags are a parse-time
    `:=` (`userland/dynlib/`) cannot be excluded that way.
  - **A shift of a value that can be negative is a MULTIPLY**
    (`v * FX_ONE`, `err * 2`). C leaves `-1 << n` undefined; GCC
    defines it, but UBSAN reports it and the planned on-machine `cc`
    need not honour it. The result is the same for every value that
    fits; one that does not now reports instead of wrapping silently.

  **Run it with `tools/tests/sweep/sanitize_run.py`, not a hand-typed `make UBSAN=1
  iso`**, which re-seeds your `disk.img`: the tool builds a copy of the
  tree in scratch and reads all three places a report can land.

- **`DEBUG_PREEMPT=1` IS A KERNEL-ONLY CHECK, AND SHARES THE SANITIZERS'
  STAMP.** It defines `SAUNAOS_DEBUG_PREEMPT` for the kernel's compile
  rules (`DEBUG_PREEMPT_DEFS` in `CFLAGS`), and `$(BUILD)/.sanitize-flag`
  records it beside `UBSAN` and `KASAN`, so toggling it rebuilds every
  object. `make iso DEBUG_PREEMPT=1` re-seeds `disk.img` with a debug
  kernel: build the ordinary one again before anything is published.
  What it reports is `docs/conventions/INDEX.md`'s per-core rule.
  **`LOCKDEP=1` (`option lockdep`) is the same shape** --
  `SAUNAOS_LOCKDEP` through `LOCKDEP_DEFS`, the same stamp, the kernel
  only -- and what it reports is read with `lockstat order`.

- **`KASAN=1` IS THE KERNEL'S ADDRESS SANITIZER, AND FOUR THINGS KEEP ITS
  SHADOW TRUE.** GCC's `-fsanitize=kernel-address` checks every kernel
  load and store against a shadow byte per 8 bytes (`api/kasan.h`); the
  shadow is only as right as the code that writes it:

  - **An allocator poisons what it takes back and unpoisons what it
    hands out** -- `heap_core.c` (redzones, a quarantine) and `pmm.c`
    (free frames) do. A new allocator of kernel memory does the same
    through `kasan_poison()`/`kasan_unpoison()`, which are no-ops
    without KASAN, and is itself in `KASAN_EXCLUDE` if it writes
    metadata inside memory it has poisoned.
  - **A stack that is REUSED is unpoisoned first** (`kstack_arm()`), and
    **a resume that abandons frames calls `kasan_unpoison_stack_below()`**:
    only a RETURN clears a frame's redzones, so a killed process's
    frames, or a longjmp-style resume, leave poison that the next deep
    call reports as a stack overflow.
  - **Code that reads memory it does not own ON PURPOSE is
    `__attribute__((no_sanitize_address))`** (`idt_log_stack_scan()`
    reads every stack word, redzones included), and **a test that
    corrupts memory on purpose brackets it with
    `kasan_suppress_begin()`/`_end()`**.
  - **A new top-level page-table walker skips `KASAN_PML4_INDEX`** as it
    skips slot 0: the shadow is shared by every address space, and
    `vmm_destroy_address_space()` freeing it would free the kernel's.

- **THE KERNEL'S DEBUG INFO IS SPLIT OUT, AND `--add-gnu-debuglink` IS
  WHAT KEEPS EVERY TOOL WORKING.** `build/kernel.bin` is stripped and
  `build/kernel.debug` holds the DWARF; the link between them is a
  section in the stripped file naming the other by BASENAME, so the two
  must stay in the same directory. Do that and `addr2line`, `gdb` (and
  therefore `make debug`) and `tools/lib/panic_resolve.py` all resolve
  exactly as before, with no argument and no change -- move or rename
  `kernel.debug` and every one of them silently degrades to `??:0`.

  **Why: 4.3 MB of a 6.1 MB kernel was debug information in sections no
  `PT_LOAD` segment covers**, so GRUB never read a byte of it. It cost
  only FILE size -- which is what TFTP copies on every `remote.py flash`
  (~22 s of one, at the measured 280 KB/s) and what the FAT32 `/boot`
  has to hold. The installed kernel is 1.7 MB now and the running one is
  byte-identical.

  **The in-kernel symbol table is NOT debug information.** `.ksyms`
  (`tools/gen/gen_syms.py`) survives stripping, which is why a panic still
  prints function names on a machine that has never seen
  `kernel.debug`. The two answer different questions: `.ksyms` gives a
  name in the guest, the DWARF gives a name AND a source line here.

  **It runs last in the link rule**, after `genrelocs.py` and
  `gen_syms.py` have read `kernel.pass2.elf` -- both need the full
  symbol table, so stripping earlier breaks the build rather than the
  debugger.

- **`kernel/arch/x86_64/linker.ld` decides kernel memory PERMISSIONS, not just placement.**
  Four PT_LOAD segments (R / R+X / R / RW) and four boundary symbols --
  `__kimage_start`, `__ktext_start`, `__ktext_end`, `__kdata_start` --
  which `paging_enforce_wx()` reads at boot to rewrite the identity map:
  `.text` read-only and the only executable range, the rest of the image
  read-only and NX, everything else writable and NX, plus CR0.WP. Two
  things follow. **A new output section must be placed explicitly and
  assigned to a segment** -- with PHDRS declared, an orphan's
  permissions are wherever `ld` decided to put it, and the failure is
  silent in the direction that matters (a section landing in the R+X
  band becomes executable). **The `ALIGN(4096)`s between the bands are
  load-bearing**: W^X is enforced per 4KiB page, so two sections sharing
  a page get one permission and the more permissive one always wins.
- **CI RUNS THE KERNEL SUITE TWICE, on ATA and on virtio-blk, and the
  second one earns its place.** It found a driver bug that reproduced
  NOWHERE locally: the runner's older QEMU and its CPU make the kernel
  pick a different clocksource, under which `virtqueue_poll()` spent a
  ~12 ms budget rather than the 5 s it appeared to offer and then let
  late completions desync the used ring. **A second CONFIGURATION is
  worth more than a second run of the first.** Two things follow for
  anyone iterating on a CI failure: `.github/workflows/build.yml`
  carries `workflow_dispatch: {}`, so `gh workflow run build.yml` runs
  the pipeline with NO commit; and the runner image is public, so its
  exact toolchain reproduces locally in a container rather than
  round-tripping at ~90 s an attempt.
- **A graphics card is a `display_driver`, not a special case.**
  `kernel/include/kernel/display.h` defines the interface (required
  probe/get_surface; optional flush, cursor, accel, modeset, each behind
  a capability bit) and `kernel/drivers/display/` holds the registry plus
  the drivers -- `vesafb` (GRUB's framebuffer, registers last, always
  claims), `bochs` (the Bochs DISPI register window, i.e. QEMU's
  ordinary `-vga std`; it DECLINES unless it can set a bigger mode than
  GRUB negotiated, so vesafb keeps the simple case), `vmsvga` and
  virtio-gpu. Adding a card is one file and one
  `display_register()` line; `gfx.c` is a rasteriser that never learns
  which card it's on. `display_probe()` REFUSES a driver whose
  capability bits and function pointers disagree, because a card that
  needs a flush and doesn't get one shows a frozen screen while memory
  holds the right pixels -- a hard bug to read, and one this project has
  already paid for twice.
- **`kernel/` directories are subsystems, not filing cabinets** --
  `arch/x86_64/` (anything a different CPU would need rewritten),
  `core/` (bring-up and whole-machine concerns), `mm/`, `proc/`, `fs/`,
  `drivers/` (one piece of hardware each), `lib/` (services with no
  hardware of their own). `kernel/README.md` has the "does it belong
  here?" test per directory. Three lines worth holding: nothing outside
  `arch/` should contain `inb`/`outb`, inline assembly or a
  control-register access; a filesystem backend goes in `fs/`, not
  `drivers/` -- the block device is the driver, the filesystem on top
  of it isn't; and **inside `drivers/` a driver goes with the CLASS
  REGISTRY it plugs into, not the bus it sits on**, so a USB Ethernet
  adapter is in `net/` and a USB DAC in `sound/`, leaving `usb/` as the
  controller, enumeration and hub. That is Linux's arrangement
  (`drivers/net/usb/`, `sound/usb/`) and the opposite of FreeBSD's
  (`sys/dev/usb/net/`); `docs/decisions.md` has why.
- **`kernel/include/api/version.h` is GENERATED, not hand-edited** --
  `tools/build/gen_version.sh` regenerates it from `VERSION` (repo root) as
  the first step of `make all`/`make iso`. Never edit `version.h`
  directly. It defines three macros: `SAUNAOS_VERSION` (the bare string),
  `SAUNAOS_BUILD_ID` (the short commit plus `-dirty` when the tree did not
  match it) and **`SAUNAOS_VERSION_FULL`, which is what anything
  human-facing should display** -- `0.3.0-dev (2034bb1)` on a dev build
  and a bare `0.3.0` on a release, always. A dirty RELEASE build is a
  loud stderr warning from `gen_version.sh` instead of a display string:
  the person who needs to know is the one running the build, and "dirty"
  means nothing to someone reading an About window. **Never add a build
  TIMESTAMP to it**: the script is deliberately idempotent (it rewrites
  `version.h` only when the content changed) because `kapi.h` includes
  it, and a value that differs every build turns every build into a full
  rebuild. See `docs/decisions.md`.
  **The build DATE lives in its own generated header for exactly that
  reason** -- `kernel/include/api/build_date.h` (`SAUNAOS_BUILD_DATE`),
  also written by `gen_version.sh`, at DAY granularity, and included by
  ONE file (`userland/apps/system/toywm/desktop.c`, the desktop's watermark). So it
  rebuilds one object at most once a day instead of the tree every
  build. Include it only where it is displayed; pulling it into a widely
  included header recreates the problem it is shaped to avoid. Both
  generated headers are gitignored.
- **A VENDORED PORT DECLARES ITS LICENCE IN THE MAKEFILE, AND A
  GPL-ONLY ONE THE PROGRAMS BUILT FROM IT.** `PORT_LICENSE_<name>` (SPDX
  ids joined by OR) and `PORT_PROGRAMS_<name>` sit in the Makefile's
  NOGPL block -- a GUI program names its port as `NEEDS_PORT` in its
  `component.mk` instead -- because the vendored trees are upstream's files (plus
  our patches, below), never a place to keep our own.
  `NOGPL=1` drops the programs of every port whose alternatives are all
  GPL or AGPL; LGPL and a dual licence with a permissive option stay.
  The programs are DECLARED rather than read off `EXTRA_OBJS_<name>`,
  because `all:` expands its prerequisites as it is read, above those
  definitions, where a derived list is empty. Three things hold it
  true. `check_licenses.py` refuses a port with no declaration, and an
  id its licence file is not written in. The same check refuses a
  GPL-only port with no programs named. And preflight builds `NOGPL=1`
  into `build/nogpl` (deleted after, since `check_deps.py` walks every
  directory under `build/`) and fails if any object came from a GPL-only port,
  which is what catches a program left off the list. An image needs
  `make clean && make clean-disk` first: staging and `disk.img` only ever
  add, so an earlier build's DOOM would stay.
- **A PROGRAM FROM A GPL-ONLY PORT GOES IN A GPL OPTIONAL COMPONENT, OR
  THE BUILD FAILS.** The optional components (`data/components/`,
  `docs/design/software-design.md`) are what a machine may remove and what the
  "Show GPL-licensed apps" switch hides, and the seed step checks them
  against what it staged (`tools/build/stage_components.py`, the same
  rules as `check_optional_components.py`): a program in
  `PORT_PROGRAMS_<port>` of a GPL-only port must lie in a component
  whose `License=` is GPL, one that only `NEEDS_PORT` it in one that is
  GPL or needs one -- so a new GPL program fails `make iso` until a
  component holds it, and the switch cannot miss one. A file belongs to
  the LONGEST covering `Paths=` entry (`/tests/nsmonkey`, the engine's,
  inside Demos and tests' `/tests/`); a new demo or `/tests` program
  joins Demos and tests by its directory, with no edit. The definitions
  and icons stay in the base, so a removed component is still listed.
- **A SHARED LIBRARY THAT CALLS ITS OWN EXPORTED API IS LINKED
  `-Bsymbolic` WHEN ANOTHER LIBRARY MAY EXPORT THE SAME NAMES.** An
  exported function's call from inside its own library goes through the
  PLT, and ld-toy -- like every ELF loader -- resolves it in the global
  search order first, where an earlier library defining the same name
  wins. sdl2-compat exports SDL's names with SDL2's meanings, so SDL3's
  `SDL_VideoInit` ran sdl2-compat's `SDL_InitSubSystem`, read its 0 as
  failure and failed with NO error set: the symptom points nowhere near
  the cause. `-Bsymbolic` binds the library's calls to itself at link
  time; `readelf -d` shows `FLAGS SYMBOLIC`. Remember a recipe change
  does not relink (`.claude/rules/makefile.md`): delete the `.so` first.
  `docs/decisions/build.md`, the SDL entry.
- **A VENDORED PORT IS NEVER EDITED IN PLACE: OUR CHANGE TO IT IS A
  PATCH FILE.** `tools/fetch/netsurf_vendor.py` deletes and recopies every
  port directory it owns, so an edit under `userland/third_party/<port>/upstream/` is
  lost silently at the next re-vendor. A change is
  `userland/third_party/<port>/patches/NNNN-name.patch`: first line one
  sentence (the port's README lists it), then a `-p1` diff against the
  port's root. The tool resets each checkout to its pin and applies the
  patches in name order BEFORE the host build, so `browser_hostcheck.py`'s
  oracle runs the same patched source the copy carries; a patch that no
  longer applies stops the re-vendor. A GPL file's hunk says "Changed for
  SaunaOS, <date>" (GPL-2.0 2(a)). A link-time `--wrap` hook stays the
  answer where a whole function is replaced from outside; a patch is for
  a change INSIDE one (`html_redraw_box()` calls itself, which no wrap
  reaches). A hand-vendored port (dash, mbedTLS, cJSON, DOOM) takes the
  same directory the day it first needs a change. **A KERNEL port follows
  it too** (`kernel/third_party/<port>/upstream/`, uACPI first,
  `tools/fetch/uacpi_vendor.py`): its configuration lives in `glue/`
  beside it, its callbacks in the subsystem that owns them
  (`kernel/acpi/uacpi_*.c`), its flags in the Makefile's `UACPI_FLAGS`,
  and its own test suite stays out of the kernel build -- the recursive
  source discovery would compile it otherwise. **The FETCHED toolchain
  follows the same rule from `toolchain/patches/<pkg>/`** (GCC,
  binutils; `tools/build/build_toolchain.sh` applies them to a fresh
  unpack every build, so there is no tree to edit in place), with one
  trap of its own: `bfd/config.bfd`'s case labels are turned into C by
  `bfd/targmatch.sed`, so a label continued onto a second line compiles
  to garbage (`targmatch.h`: "'x86_64' undeclared").
- **Versioning is semver + a `-dev` suffix, not a per-change build
  number.** `VERSION` only changes via `tools/build/set_version.sh <version>`:
  `0.2.0-dev` starts a new dev round, `0.2.0` (no `-dev`) cuts a
  release. Git tags (`v<version>`) and GitHub Releases happen at real
  releases only, cut by hand after `set_version.sh` -- see
  `docs/decisions.md` for the full mechanics and commands.
- **A GitHub Release's notes follow ONE shape, and it is terse.**
  `docs/guides/release-notes-template.md` is the worked example -- copy its
  shape rather than re-deriving it. **Install first**, then one `##` per
  area that changed (Windowing / Filesystem / Memory protection /
  Process model / Testing / Structure), flat bullets under each, and
  nothing else. Deliberately NOT in them: commit counts, milestone
  numbers, a pointer to a changelog (there isn't one), or promotional
  framing -- state what exists.
  **And the accuracy rule that caused this:** a release note is the one
  document written from memory rather than from the code, and v0.2.0
  shipped with a title that was not yet true of the tag. So **check
  every claim against the TAG** -- `git ls-tree -r v<x> --name-only` and
  `git show v<x>:<file>` answer it in seconds -- and say plainly what is
  still in progress.
- **A COMMIT THAT CHANGES SOMETHING A PERSON CAN SEE OR DO CARRIES A
  `Release-note:` TRAILER** -- `Release-note: fixed: Force-quitting
  System Update could freeze the desktop.`, the kind one of `new`,
  `improved`, `fixed`, the text one sentence in the USER's words (what
  they notice, not which function changed). It is what System Update's
  What's new and `update --check` show, first. **A change TO THE OS that
  nobody sees carries `Release-note: internal: <Area>: <plain words>`**
  (`internal: Sound: The sound path is 32 bits wide.`); it is folded under
  "Under the hood" below the visible ones, and an OS commit without
  either is listed there by its SUBJECT, so a subject is written to be
  read. A commit that is not the OS's -- docs, README, roadmap, tools,
  tests, repository housekeeping -- is not shown or counted at all,
  whatever it carries (`update_server.py` decides by its files and its
  prefix). Several lines for several changes; any other kind is dropped with a warning by
  `update_server.py`, never guessed at. It goes at the END of the
  message, before `Co-Authored-By:`, and is read as a LINE wherever it
  is -- not as a git trailer: git takes trailers only from the last
  paragraph, commits here put a blank line before `Co-Authored-By:`, and
  reading `%(trailers)` found no note in any commit until 2026-10-04.
  **A commit already pushed
  without one gets a GIT NOTE, never a rewrite**: `git notes
  --ref=release add -m "fixed: <text>" <sha>`, then `git push origin
  refs/notes/release` -- one `<kind>: <text>` per line, read like the
  trailer, and no SHA changes.
- **NO `Claude-Session:` LINE IN A COMMIT MESSAGE OR A PR BODY** (the
  maintainer, 2026-11-07) -- `Co-Authored-By: Claude ...` stays, the
  session link goes, even when Claude Code's own attribution reminder
  asks for it: this repository is public and the link names a private
  session. A cloud session adds it by default, so strip it there too.
  **Commits already pushed with one are left as they are**: 464 from
  2026-08-21 to 2026-11-06 carry it, and taking it out would rewrite
  ~2000 SHAs, three release tags and the ~200 SHA references in `docs/`
  for a link only the maintainer's own account can open. Only the
  2026-11-07 batch was rewritten, before anything referred to it.

## THE TARGET CPU IS NAMED IN THE MAKEFILE, NEVER LEFT TO THE HOST COMPILER'S DEFAULT

`TARGET_ARCH` (`-march=x86-64 -mtune=generic`) is in `CFLAGS` and
`USERLAND_CFLAGS`, and every other target flag set derives from one of
them. A distribution may build its GCC for a higher default: Ubuntu
26.04's (GitHub's `ubuntu-latest` from 2026-11) defaults to
`-march=x86-64-v3`, and a kernel built with it ran a BMI2 `shrx` in
`arch_has_rdseed()` before the IDT was loaded -- a silent triple fault
on QEMU's default CPU and on any machine before Haswell, with an empty
serial log. Linux pins its target in `arch/x86/Makefile` the same way.
A new set of target flags derives from `CFLAGS` or `USERLAND_CFLAGS`,
or names `$(TARGET_ARCH)` itself. Host tools (`HOSTCC`) keep the
host's default: they run here. Changing it is a CFLAGS change: `make
clean` after.

## A `.d` FILE MUST NEVER BE REMAKEABLE, OR make BUILDS THE WRONG FILE AND STILL EXITS 0

make tries to rebuild every makefile it includes, and the `-include
$(shell find $(BUILD) -name '*.d')` line at the bottom of the Makefile
includes a couple of hundred of them. A `.d` has no rule of its own, so
the search falls through to make's BUILT-IN `%: %.o` link rule, which
wants `build/userland/dash/gen/builtins.d.o`, which reaches the dash
generated-source rule -- and that rule's recipe is EMPTY on purpose (the
stamp is what writes those files), so make believes it can produce any
`.c` in that directory. The chain looks buildable and dies in the
compiler:

    cc1: fatal error: build/dash/gen/builtins.d.c: No such file

**It exits 0.** The target you asked for is still made; what failed was
a target you never asked for, so the build reports success while leaving
whatever it skipped stale -- three times in one session, each one a
kernel that tested as though the change had not been made. `%.d: ;` --
an empty rule, meaning "already up to date" -- stops the search.

Positive control, measured: remove that line, `touch
build/dash/gen/.stamp` so the generated sources look out of date, and
`make all` prints five `fatal error` lines and exits 0. With the line,
zero.

## A GUI PROGRAM IS A DIRECTORY WITH A `component.mk`, AND THE MANIFEST SAYS ONLY WHAT THE DIRECTORY CANNOT

`userland/apps/<class>/<name>/` installs as `/bin/wm/<class>/<name>`, and
a service `userland/services/<name>/` or a command of several files
`userland/utils/<name>/` as `/bin/<name>`, the same way (a one-file
command stays `userland/utils/<name>.c`):
the class directory is the destination, `<name>.c` holds `main()`, and
**every `.c` in the directory is linked in** -- a second translation
unit is a file, not a Makefile line. The `component.mk` beside them sets
at most four things, with `=`: `EXTRA` (objects from outside the
directory, as stems under `userland/`), `ULIBS` (shared libraries
beyond libc and the toolkit's four), `INSTALL_AS` (an on-disk name that is not
`<name>`), `NEEDS_PORT` (the vendored port it is useless without, which
`NOGPL=1` decides by). A one-file program's manifest is a comment.

The Makefile loads each manifest with the four reset and copies them
into the per-program keys the link and seed rules always read
(`EXTRA_OBJS_<name>`, `ULIB_SO_<name>`, `SEED_NAME_<stem>`) through
`$(value)`, so they stay deferred. **The keys are by bare name**: two
programs called `video` coexist only while neither has parts, and
`utils/screenshot.c` links the Screenshot app's settings code because
both are `screenshot`. `tools/checks/check_components.py` refuses a
directory with no manifest (it would silently not be built), a
manifest line outside the four, an `EXTRA` reaching into another
program, and a name clash that would overwrite. Shared code between
programs is never one program's part: a toolkit library
(`userland/libs/<name>/`, the next section), or `userland/common/`
(`w16prefs`, `upd`) -- not `userland/shared/`, which
is the BUILD directory of `kernel/lib/`'s ring-3 copies.

## SHARED RING-3 CODE GOES IN THE LOWEST TOOLKIT LIBRARY ITS NEEDS ALLOW: base < net < media < ui

The toolkit is FOUR libraries, `userland/libs/{base,net,media,ui}/`,
each `/lib/lib<name>.so` and an archive for the static programs, **in an
ORDER: a library may use the ones to its left and never one to its
right** (`docs/design/tree-design.md`, "Named libraries", has the assignment
and why four):

| Library | Holds | Include as |
|---|---|---|
| `libbase` | strings, UTF-8, paths, files, archives, settings, processes, crash, IPC, logging (`ulog`), the shell, `kernel/lib/`'s ring-3 copies | `"base/ufile.h"` |
| `libnet` | DHCP, DNS, SMB mounts, site data | `"net/uresolv.h"` |
| `libmedia` | image, sound and video codecs, fonts, and what needs them (`icon_cache`, `uclip`, `uthumb`) | `"media/uimg.h"` |
| `libui` | the toolkit, its widgets, `uapp`, and what draws (`unotify`, `ulivewall`) | `"ui/uui_button.h"` |

**A new module goes in the LOWEST library its needs allow**: a helper
that calls `uimg_load` is libmedia's even when it is not a codec; one
that names a widget is libui's. **The order is ENFORCED, and a right-
pointing edge is a build failure**: the link of each `.so` runs
`tools/build/check_lib_layers.py` (an undefined symbol no library to
its left defines deletes the library and names the module it is in),
and `tools/checks/check_components.py` refuses an `#include` of a
library to the right -- the half the link cannot see, a header that
only borrows a struct. The fix is to move the caller up or the callee
down, never a waiver.

**A program names none of them.** Its link line lists all four under
`--as-needed`, so its `DT_NEEDED` says what it uses -- `ls` needs
libbase and libc, `netd` adds libnet, a GUI app all four -- and nobody
keeps a list. `readelf -d` is the answer. **The trap that cost a link:**
a library a program reaches only THROUGH another (libbase under a netd
that calls only libnet) gets no archive members extracted for its own
undefined symbols, so `libc_nonshared.a` (pthread) is linked WHOLE into
every dynamic program -- as it effectively was while libuapp.so was
everyone's `DT_NEEDED`.

## A SHARED LIBRARY NEVER CALLS AN rt FUNCTION NEWER THAN THE PROGRAMS IN USE

rt (libsys: the `sys_*` wrappers, `environ`, errno, the canary) and
`libc_nonshared.a` are linked INTO each program, not shared, so a
library's call into them is resolved from the executable. A program
built before a function existed does not have it, and a library calling
it then fails to load in that program -- under `RTLD_NOW` the whole
`dlopen` fails. ScummVM, built separately from the tree, aborted with
"Failed loading SDL3 library" when libbase began calling the new
`sys_env_bytes()` (2026-11-18); nothing in the gate saw it, because the
gate relinks every program. The work a library needs goes in the
library. `tools/build/lib_exe_symbols.txt` lists the executable-side
symbols the checked libraries may use, and `check_lib_layers.py
--exe-surface` fails the build on one not listed; add a line only for a
symbol every program in use already exports.

## A SHARED LIBRARY IS `userland/dynlib/` PLUS ONE MAKEFILE LINE, AND A PROGRAM OPTS IN

`/lib/libc.so` is special (every `/bin` and GUI program links it, and it
is built from libc.a's sources a second time with `-fpic`). **Every
other shared library is an ordinary one**, and the pattern is now
established rather than improvised:

1. The implementation goes in **`userland/dynlib/`**. That directory is
   compiled `-fpic` by a target-specific variable, which is what the
   linker requires: `-fpie` objects may not enter a shared object.
2. The public header goes in **`userland/libs/libc/include/`**, so callers write
   `#include <uhash.h>` and nothing has to be added to any include path.
   It is not the C library's directory in spirit -- it is the directory
   every userland program can already reach, which is the point.
3. The `.so` gets a rule beside `libhello.so`'s and is added to
   **`DYNLIBS`**, which is what puts it in `/lib` on the disk: the
   `seed` target copies `$(DYNLIBS)` wholesale, so nothing else needs
   editing to install it.
4. A program that wants it declares **`ULIB_SO_<program>`** in the
   Makefile (a program with a `component.mk` -- a GUI app, service or multi-file command: `ULIBS =` there), the
   shared-object twin of `EXTRA_OBJS_<program>`. The generic `/bin` and
   GUI link rules pick it up through `$(call ulibso,$$*)`.

**Link with `--hash-style=sysv` and `-z max-page-size=4096`.** The
loader's symbol lookup is sysv-hash only, and it maps segments
file-backed -- a 2 MiB-aligned `.so`'s offsets are not page-congruent
under 4 KiB pages, and `ld-toy` refuses such a file by name.

**A library may have its own `DT_NEEDED`.** `libhash.so` links
`$(LIBC_SO)` for `memcpy`/`strcmp`, and `ld-toy` walks the needed table
breadth-first, so a library's own entries are loaded without the program
knowing. Confirm it with `readelf -d` on the built object rather than
from the link line -- that is what says whether the record is actually
there.

**A `/tests` ELF that checks a shared library must be DYNAMIC**, which
means its own link rule (`hash_test.elf` has one, as `dyn_test.elf` and
`dynlibc_test.elf` do) and a row in
`tools/tests/gate/usertest_run.py`'s table (`run` loads a dynamic binary now, so
it needs no exit-code workaround). A static test of a `.so`
proves the algorithms and nothing about the library.

**The toolkit libraries are built the way `libc.so` is rather than
this way**: the same sources as their archives, compiled a second time
with `-fpic` into `build/userland-pic/`, because the archives are still
what init, reboot and `/tests` link. Each carries its WHOLE library --
no `--gc-sections` on a shared object -- which is fine because a `.so`
is demand-paged from the `/lib` image cache and a program pays only for
the pages it touches. A widget's data (`uui_menubar_ops`, a theme
struct) is reached through the GOT, so `-z nocopyreloc` on the link
line is load-bearing, not tidiness. A `userland/dynlib/` library that
uses the toolkit links only the toolkit libraries it may (libhttp:
libnet and libbase) and is checked by `check_lib_layers.py` the same
way.

**Do NOT also leave the sources in `userland/libs/`.** Those directories
are globbed wholesale into their libraries, so a copy there would be
linked into every caller's library and the dynlib `.so` would never be
reached -- with nothing failing, because both copies work.

## A FLASH REPLACES THE KERNEL, NEVER THE BOOTLOADER -- AND `install --bootloader` IS HOW A MACHINE GAINS ONE

`core.img` is written at INSTALL time and nothing else ever rewrote it,
so an installed machine has exactly the bootloader capabilities it was
installed with. The bare-metal laptop predated `gzio` joining
`install_grub.py`'s `CORE_MODULES`, and the first compressed kernel
flashed to it was read as raw bytes -- `no multiboot header found`, the
default menu entry dead until the rescue entry was picked by hand.

So **`flash` sends `build/kernel.bin` unless the machine can be SHOWN to
unpack a compressed one**, which is the rule a Linux kernel package
follows (and why Linux ships a self-decompressing bzImage rather than
asking the bootloader). The proof is a record kept beside the core:
whatever writes GRUB writes `/boot/grub/core.modules` (its modules and
GRUB's version; `base/ubootrefresh.h`), and `flash` reads it back. No
record means the ELF. A gzipped image named explicitly is REFUSED where the stamp
does not back it -- the failure is not a failed flash but a machine
whose default entry is dead.

`install --bootloader` rewrites this machine's own bootloader and
nothing else -- no table, no format, no file. **The running disk is the
only target**, because each staged core image has its prefix baked in
(`(hd0,gpt2)` against `(hd0,msdos1)`) and `QUERY_PARTTABLE` can only
answer for this machine's disk; and **the core image is read back before
the boot sector is written**, so a bad write leaves the bootloader that
is already there. `/install` is in `flash`'s synced trees for this
reason: a machine cannot hand on a bootloader newer than its own. An
update brings the newer one to `/install` and stops there: `update` and
System Update OFFER the refresh when the staged record differs from the
disk's, and never write it unasked (`docs/decisions/build.md`).

## `gfxpayload` IS SET AFTER THE `multiboot2` LINE, OR IT IS IGNORED

GRUB's `multiboot2` command overwrites `gfxpayload` from the kernel's
framebuffer request tag -- `1280x720x32,1280x720,auto` from `boot.asm`
(`loader/multiboot.c`, `set_console`). A `set gfxpayload=` at the top of
grub.cfg, or anywhere before that line, never reaches the mode switch,
and nothing says so: the boot just comes up at the tag's size. A size of
our own goes on the line AFTER `multiboot2`, which is where each entry's
`toy_mode_now` line sits (`docs/commands/bootcfg.md`, "The screen size
GRUB sets"). The 2026-08-27 UEFI fix's `set gfxpayload=auto` was dead
for exactly this reason. A copied or new entry needs that line too;
`ubootcfg_add_video()` adds it to any `multiboot2` entry that lacks it.

**AND GRUB'S VBE `auto` IS 640x480 WHENEVER THE MONITOR'S EDID CANNOT BE
READ THROUGH THE VESA BIOS** -- an RTX 2070 on DisplayPort could not. So a
VESA framebuffer at 640x480 says nothing about the card's ability; ask it
for a size by name (`bootcfg resolution`) before concluding anything.

## THE BARE-METAL KERNEL IS REPLACED WITH `remote.py flash`, AND THE RESCUE ENTRY NEEDS A GRUB TIMEOUT

`/boot` on an installed machine is FAT32 and mounts READ-ONLY
(`kernel/fs/mount.c`'s `mount_boot_auto`), so putting a new kernel on
one is `umount /boot`, `mount <dev> /boot`, write, `sync`. That is four
commands with one irreversible step in the middle, and doing it by hand
is how a machine ends up unbootable.

    python3 tools/dev/remote.py --host <ip> --timeout 60 flash build/kernel.bin

**THE ORDER IS WHAT MAKES IT SURVIVABLE, and the tool refuses rather
than working around a missing step.** `grub.cfg` already carries a
"SaunaOS (previous kernel)" entry reading `/boot/kernel.old` -- but an
installed machine has `set timeout=0`, which draws NO MENU, so that
entry cannot be reached and a bad kernel needs a USB stick. So the
flash checks the timeout FIRST and stops if it is zero; then copies the
RUNNING kernel over `kernel.old`, so the rescue entry is known-good
rather than whatever was there; then writes the new one; then reads a
sha256 back OFF THE PARTITION before anything reboots.

**AND A KERNEL IS HALF A BUILD, SO THE USERLAND GOES WITH IT.** Flashing
a kernel alone is harmless right up until an ABI struct changes SIZE, at
which point every binary on the machine compiled against the old layout
reads the wrong fields -- and the failure is not a crash. On 2026-09-05
`NET_ABI_NAME_MAX` went from 8 to 16, which moved `net_ifconfig.ip` from
offset 8 to 16; the laptop booted perfectly, `/bin/dhcp` could no longer
configure an interface, and the machine was unreachable BECAUSE it had
no address. So `flash` syncs /bin, /lib, /tests and /usr from
`seed/sync` first, and `--kernel-only` is the deliberate way to skip
that. The sync goes first because a failure there costs nothing.

One thing it will not do: it does not EDIT `grub.cfg` for you -- a
flash silently rewriting the bootloader config is a worse surprise than
a refusal.

**THE SYNC TRUSTS THE MACHINE'S `sum`, AND `--force` IS FOR WHEN IT
SHOULD NOT.** `remote.py sync` and `flash` ask the machine to checksum
its own tree and send only what differs. The laptop's `sum` is wrong
(`docs/roadmap/bugs.md`), and on 2026-09-10 that passed stale application
binaries as identical while the kernel and the toolkit library changed under
them -- File Manager and Notepad then jumped through a garbage function
pointer (`rip: 0xc` in `/var/crash`) and every service looped. `flash
--force` (and `sync --force`) sends every file, comparing nothing; use
it after any change to a struct a program embeds, or whenever the
machine's checksums are in doubt. What neither can do is run without a
shell on the machine: the trees are created with `mkdir` through the
session, so a machine whose shell cannot spawn needs the kernel shell
(`target=rescue` on the GRUB line) or a `put` per file.

**It DOES reboot, and that is the default now.** The reboot happens only
after the kernel has verified, so a verify failure still leaves the
machine up, which was the original argument for making it opt-in. What
that argument missed is the state it leaves behind on SUCCESS: a
verified kernel that has not been booted means the machine is running
the OLD one against the NEW `/lib`, which is the mismatch that makes
`telnetd` accept a connection and close it. Opt out with `--no-reboot`.

**`tosh` DOES NOT QUOTE**, which is a trap for anything driving a
machine this way: it splits a line on whitespace and passes the pieces
through, so `grep '^set timeout=' file` arrives as two arguments and
grep reads the second as a filename. Anchor on the host side instead.



## dash's LINE EDITING IS A libedit SHIM, NOT A SECOND EDITOR

`userland/third_party/dash/glue/histedit_shim.c` exports the names dash's
`histedit.c` calls -- `el_init`/`el_gets`/`el_set`/`el_source`/`el_end`
and `history_init`/`history`/`history_end` -- and answers them with
`kernel/lib/klineedit.c`, the editor `tosh`, the GUI Terminal and the
physical console already share. **That is the whole reason the port gets
editing at all**: writing a second editor, or vendoring real libedit,
would break the one rule CLAUDE.md states about this area.

Four things to know before touching it.

**The vendored port stays byte for byte.** What changed is
`userland/third_party/dash/glue/config.h`, which no longer defines `SMALL` --
one line, and it turns on `histedit.c` (dash's `fc`) as well as the
editor. Defining it again takes all of it away silently.

**Editing is OPT-IN, because upstream makes it so.** `Eflag` starts
clear and dash builds an `EditLine` only once `set -o emacs` or
`set -o vi` sets it. Both land on the same editor here -- there is one --
so `el_set(EL_EDITOR, ...)` is accepted and ignored rather than refused.

**RAW MODE IS WHAT MAKES AN EDITOR POSSIBLE, and it belongs around the
READ.** `el_gets()` puts fd 0 in raw mode and restores the shell's
termios before it returns, so the command dash then runs gets an
ordinary canonical, echoing terminal -- the same reasoning behind
`/bin/tosh`'s `g_tio_saved`. Under ICANON the discipline holds every
keystroke until Enter, so an arrow key arrives as a byte in the middle
of a finished line and nothing can act on it. **A test that sends a key
must therefore wait for the PROMPT first**, or it fires into the window
where the terminal is canonical: the discipline echoes it and holds it,
and the editor only sees it once it goes raw (`tty_set_termios()` hands
a half-typed line over rather than dropping it, as N_TTY does -- it
dropped it until 2026-10-01, which ate a shell's type-ahead). That cost
an afternoon and is why `/tests/dashedit_test` waits rather than sleeps.

**An editing key that seems missing belongs in klineedit's keymap.** All
three front ends gain it there at once. Adding one to this shim would be
the second keymap the rule exists to prevent -- Tab is the current gap,
and the answer is to route `kernel/lib/completion.c` in, not to write
completion here.

## RING 3 IS BUILT `-ffreestanding`, SO `string.h` MAPS `memcpy()` TO THE BUILTIN -- AND A WIPE IS `explicit_bzero()`

`-ffreestanding` implies `-fno-builtin`: the compiler may not assume
`memcpy` is the C library's, so it never inlines one, however small and
constant. A fixed-size `memcpy()` used to move bytes in or out of a
vector or a packed word -- the portable way to type-pun -- was a call
into tolibc per use. **Since 2026-11-02 ring 3's `string.h` makes
`memcpy`, `memmove`, `memset` and `memcmp` function-like macros over
`__builtin_*`**, so a constant-size one is inlined and a variable-size one
still calls the real symbol (`libc/cmem.c`, whose definitions put the
names in parentheses for that reason). Writing `__builtin_memcpy()` by
hand is no longer needed, and harmless where it is. Measured on the
ASUS: no change to cjson, glyph, PNG or GIF benchmarks -- the macros
remove a trap rather than buy speed (the JPEG decoder's first SSE2 cut
was barely faster than scalar on the ASUS because of it). **THE OTHER
HALF: a `memset()` over a buffer dead after it may now be deleted**, as C
allows -- wiping a password or a key is `explicit_bzero()`, and the
SMB, VNC and sign-in wipes were moved onto it with this change. And
**time ring-3 code with the tree's flags**: `ucrt.c`'s first vectorised version used `memcpy()` for
its loads, measured 3x faster in a plain host build and 2x SLOWER on
the ASUS (`tools/hostchecks/ucrt_hostcheck.py --bench` compiles freestanding for
this reason).

## A C OR POSIX FUNCTION IN tolibc IS A REAL SYMBOL, NEVER A `static inline` IN ITS HEADER, AND EVERY SDK HEADER IS C++-CLEAN

The section above is true of the TREE's compiler line, not of every
compiler that reads tolibc's headers. `x86_64-saunaos-gcc` and `g++` are
HOSTED: they know `strlen`, `strcmp`, `strchr`, `strcpy`, `snprintf`,
`vsnprintf` and the rest as builtins and emit calls to those names by
themselves -- libstdc++'s `<string>` calls `__builtin_strlen()`, its
number formatting `__builtin_vsnprintf()` -- and a `static inline` in a
header the calling file never included answers none of them. So since
2026-11-08 (`docs/design/cc-design.md`, stage 2) every such function is out of
line in libc (`string.c`'s forwarders, `stdio.c`'s `snprintf`), and a
new one goes there too.

**AND A CONFIGURE SCRIPT ASKS THE SAME QUESTION BY LINKING.** autoconf's
`AC_CHECK_FUNCS(getcwd)` declares `char getcwd();`, calls it, and links:
a `static inline` in `<unistd.h>` answers "no", and the package then
compiles its OWN `getcwd()` over the header's -- which is how GCC's and
binutils' libiberty failed to build here (`docs/design/cc-design.md`, stage 3).
So since then EVERY standard name is out of line -- `<unistd.h>`'s POSIX
layer in `libc/unistd.c`, the signal-set operations, `strerror`,
`strlcpy`, `difftime`, `wait` -- and a `static inline` is kept only for a
name no standard has (`set_nonblock`, `strerrorname_np`).

**AND EVERY PUBLIC HEADER COMPILES AS C++**: its declarations inside
`extern "C"`, its `#include`s OUTSIDE that block (a C header pulled in
from inside it may be libstdc++'s wrapper, whose templates cannot have C
linkage), no C-only keyword at file scope (`abi/` spells
`_Static_assert` through a C++ fallback at the top), and no C++ keyword
as a parameter name (`mkstemp(char *template)` was one). GCC 16 no
longer wraps system headers in `extern "C"` for a target that does not
ask. `tools/tests/sweep/cross_gxx_test.py` compiles every SDK header as
C++ on its own, against the cross compiler.

**THE SAME GOES FOR THE TOOLKIT AND THE KERNEL HEADERS IT REACHES**
(since 2026-11-18): every `userland/libs/{base,net,media,ui}/` header that
declares a function, and every `kernel/include/api` one the SDK ships,
carries the block. **A header with no `extern "C"` COMPILES as C++ without
a word** -- the program then fails to LINK, every call mangled -- so
`tools/hostchecks/cxx_headers_hostcheck.py`, in every preflight, checks
LINKAGE (gcc's `-aux-info` lists each declaration by line; every
non-static one must sit inside the block) as well as compiling each header
as C++ with the host g++. A protocol header asserting its message size
uses `_Static_assert` through the fallback in `base/uchan_page.h`.

## THE MACHINE'S `cc`, `as`, `ld` AND `ar` ARE STATIC: A tolibc CHANGE REACHES THEM ONLY BY `make native-toolchain`

Every program `build_native_toolchain.sh` builds links `libc.a` in, so
it carries the libc of the day it was built -- and `make iso` never
rebuilds it; it copies `toolchain/native/` as it finds it. A libc fix is
therefore NOT on the machine's compiler until `make native-toolchain`
runs again: its stamp covers the SDK's static libraries, so after a
libc change that run rebuilds (about 6.5 minutes) and otherwise returns
at once. **Run it after any change to tolibc that the toolchain could
touch, before testing anything compiled ON the machine.** It bit once
as a fix that looked broken: `F_GETFL` reported the write mode in the
new libc, and `ar` on the machine still refused every archive, because
`/usr/bin/ar` was linked against the old one (a3777c34). A test that
compiles on the machine and fails right after a libc fix should check
this first: `ls -l toolchain/native/usr/bin/ar` older than
`build/sysroot/usr/lib/libc.a` is the stale case.

## A LINK WITH `link.ld` OR `link-dyn.ld` PASSES `--eh-frame-hdr`, OR ITS PT_GNU_EH_FRAME POINTS AT ADDRESS 0

Both scripts declare a `PT_GNU_EH_FRAME` (for `dl_iterate_phdr()` and an
unwinder that reads it), and with explicit `PHDRS` ld writes every
declared header whether or not a section landed in it: without
`--eh-frame-hdr` there is no `.eh_frame_hdr`, and the header is empty
at address 0, which a reader that trusts it then parses. Every link line
in the Makefile, `sdk_test.py`'s and `x86_64-saunaos-gcc`'s specs pass
it. The same scripts KEEP whatever `.eh_frame` the objects carry and
end it with the zero-length entry libgcc's unwinder walks to.
**libgcc FINDS the tables through `dl_iterate_phdr()` and each object's
`PT_GNU_EH_FRAME`** (since 2026-11-17, `toolchain/patches/gcc/0002`):
nothing registers them, so a shared library a throw crosses needs its
own header too -- `libc.so` is linked `--eh-frame-hdr` for that. **The
tree's C compiles WITHOUT tables, libc and `rt/tls.o` WITH them** (the
Makefile, by `USERLAND_CFLAGS`): a C++ exception crosses libc's frames
out of a callback, so a function that calls one back stays in libc or
brings its tables with it; and `tls.o`'s, which crt0 always reaches, is
what keeps a DYNAMIC program's `PT_GNU_EH_FRAME` from being the empty
one at address 0.

## A BOOTABLE IMAGE SEEDED FOR DEVELOPMENT OR TESTING PASSES `--fbs-done`

First-boot setup (`docs/commands/fbs.md`) shows its full-screen wizard
on any graphical boot whose root has no `/var/lib/fbs/done`. A test
image without it boots to the wizard, not the desktop: every GUI check
after that clicks on the wizard, and the failure reads like a broken
desktop. So `tools/build/seed_disk.py --fbs-done` writes the marker -- `make
iso` (`disk.img`), the USB image, `fresh_disk.py` and `partition_test.py`
pass it -- and **a new tool that seeds a bootable image from the seed
tree passes it too**. The live image deliberately does not, and
`install` drops the marker from its target: those are the machines setup
exists for. The marker is not in the seed tree because the live image is
made from the same tree.

## A FIXTURE AN APP CHANGES IS MADE AS THE DESKTOP'S ACCOUNT

The debug console's `sh` and `tsh` run as ROOT, and the desktop's apps as
`user`. A file root makes in `/tmp` (1777) or in a folder of its own is
one the app may read but, under `fileperm=enforce`, not rewrite, rename
or delete -- the test then fails on the fixture, or passes only while
permissions are permissive. So a fixture the app CHANGES is made by the
account that will change it, as Android's `run-as` and `runuser -u` do
it, never chowned afterwards (a chown can put a file where the account
could not have made it, and hide a real refusal):

- `DebugConsole.as_user(line)` -- one `/bin/sh` line through the console's
  `as <account> <line>` (`/bin/runuser`), the desktop's account by default;
- `write_lines()` writes as the desktop's account unless given
  `account=None` -- which a file in a root-kept tree needs
  (`/etc/fonts`, `/etc/ssl`; `/etc/owners.conf` says which);
- `user_dir(path)` for a scaffold folder at `/`, where `user` may make
  nothing: made by root, then the account's with mode 4755, so what root
  puts in it is the account's too -- the home's own rule;
- a program a person would start (`open`, an app) is started as the
  account too: `sh open` records Recent as root.

A test that types into the Terminal works where `user` may write -- its
home or `/tmp`, never `/`.

## A TEST WAITS ON WHAT IT ASSERTS, NEVER A GUESSED INTERVAL -- AND A TEST TOOL MAY NOT GAIN A FIXED SLEEP

A sleep before a look is a bet that the machine is as fast as it was
when the number was picked, and under load it loses one run in a few:
the commonest flake in `docs/roadmap/bugs.md`. The waits that do not guess:
`DebugConsole.settle()` -- the input delivered, then `gui sync` until
the clients it reached have drawn it and the frame is composited
(`docs/guides/testing.md`); `wait_window`/`wait_widget`/`wait_gone`, which the
WM itself decides (never a host-clock `window()` loop), and `gui input`
for a tap or a hold whose gap must be the guest's; `harness.poll(fn, timeout)` on the very condition
the test then asserts, for work an app does after its frame;
`tools/dev/wait_for.sh` on a pid or a file. `tools/checks/check_test_sleeps.py`
freezes the `time.sleep(` calls already in `tools/tests/*/*_test.py` (a ratchet,
2026-10-29) and refuses a new one; a sleep that IS the test -- real time
passing, a rate measured -- says so with `# sleep-ok: <why>`.

**`settle()` waits for the app to be IDLE and no longer adds a pause**
(2026-11-18), so a test that leaned on a pause now races. The shapes that
did, each closed by a helper:

- **A check of guest state AFTER AN ACTION waits for it**:
  `Results.check_eventually(name, probe, ok)` (Qt's `QTRY_VERIFY`) or
  `harness.poll()` on the very condition asserted. A poll on something
  WEAKER -- any new window, when the assertion is about its title; a
  layout that already had the field -- returns early.
- **Two wires have no order**: a line in the kernel log (the app's layout
  log) says nothing about the WM's widget map. `settle()` before reading
  one after the other -- the sync answer follows the map on the app's
  channel.
- **A program with no window** finishes unseen by any sync:
  `dbg.run_and_wait(command)` waits for it to exit.
- **Work in another process** (fontd re-rendering for a scale): wait for
  its result where it shows (`wait_scale()`).

An app's own background work is the toolkit's to count, not the test's:
a one-shot job's thread starts with `uapp_thread_start()`, not
`pthread_create()`; otherwise `uapp_work_begin()`, the wait cursor,
`uapp_set_idle_check()` (`docs/guides/testing.md`). `gui_regress.py --race-delay
300` finds what is still uncounted: a racing test fails every run.
**A long job is work until it ends**, so a test that acts WHILE one runs
(Pause during a copy) passes `settle=False` to `key()`, `click()` and
`warp_cursor()` and polls what it then asserts; a job waiting on the
person (paused, asking) lets its count go (`fm_jobs.c`'s
`waiting_for_user()`).

## A TEST'S HOST-SIDE SCRATCH FILES GO UNDER `tempfile.gettempdir()`, NEVER A LITERAL `/tmp`

`gui_regress.py` gives every guest a private `TMPDIR` (`private_tmp.py`),
and `--repeat` runs several copies of ONE tool at once. A tool that
writes its screendumps to a literal `/tmp` shares each file name with its
twin: one copy reads the other's half-written PPM ("OSError: image file
is truncated") or a file the other already deleted
(`FileNotFoundError`). A `--tmp`/`--logs` default, a module-level `TMP`,
a fixed name joined to a directory -- all `tempfile.gettempdir()`, which
honours `TMPDIR`. A GUEST path (`/tmp/zip-open` inside SaunaOS) is not
this rule's business. Fixed in two rounds (c1645b79 for fifteen tools,
the rest with the widget map's commit).

## A TEST'S FOLDER IS ITS RUNNER, AND A TOOL IS NAMED BY BASENAME, NEVER BY A PATH BUILT FROM ITS FOLDER

`tools/` is split by role (`docs/tools.md`, "How tools/ is laid out").
A test goes in its runner's folder -- `tests/gate/`, `tests/gui/`,
`tests/sweep/`, `hostchecks/`, or `tests/manual/` with a `manual` reason
-- and says the rest in a `RUNNER = {"covers": ...}` literal
(`tools/lib/runner_meta.py` has the keys). No runner keeps a list, so
there is nothing to forget to add it to; `check_runners.py` refuses a
test outside those folders or without a header.

Every script in a folder starts by putting `tools/lib` on `sys.path` and
importing `toolpath`, which puts every tools/ folder there too -- so
**a basename must be unique across tools/, and never a Python
standard-library module's name** (`toolpath` refuses to load otherwise --
`tools/dev/bisect.py` replaced `bisect` and broke `import tempfile`), and **another tool is reached by `toolpath.tool("vm.py")`**, <!-- path-ok: history -->
never `os.path.join(HERE, "vm.py")` or `dirname(dirname(__file__))`,
whose depth changes with the folder. A path in a doc or a message is the
full `tools/<folder>/<name>`; `tools/t which NAME` prints it.

## A CHECK RUNS AS FAST AS IT CAN -- THERE'S ALWAYS A TRICK -- AND REPORTS PRECISELY

**A slow check is made fast, not waited on** (standing instruction,
2026-12-06). `dos16_hostcheck --positive-control` rebuilt the whole machine
under ASan and ran the whole suite for each of its controls, one after
another, to read one sample's result: hours. The same proof took minutes
after the hostchecks' speed-up (429f7d393, which has the measurements). The
tricks, in the order they paid:

- **Do only the work whose result is read.** A control runs only the
  section its key names (`dos16_hostcheck.py`'s `sections()`); a key no
  section claims runs everything. Skipping can only leave a control green,
  never make a false red, so a wrong skip is loud.
- **Build once, rebuild only what changed.** `hostcheck.compile_objects()`
  compiles every source once; a control compiles the one file it edits
  and `hostcheck.link()`s -- not a full ASan build per control.
- **Side by side, one per core.** `hostcheck.run_parallel()` runs items in
  forked worker processes, each with its own temp directory and its own
  copy of whatever it writes (a sample folder, a fixture), its printing
  kept and shown in order. Two steps that share a directory stay one item
  (Tyrian 2000 and its setup).
- **Cheap setup per worker over shared mutable state**: assembling the
  samples again is 0.13 s; a race between two workers is not.

**And measured where it is spent, every run**: preflight prints a line per
step and `ktest_run.py` its slowest suites and tests, both kept in
`test_history.py`, whose `--times TOOL` marks what grew against the median
of the runs before -- a check that got slower says so the day it does.

**And precise**: a speed change is shown with the times before and after,
gives the SAME results as before (compare the `ok` lines), and a control
run reports N of M red and names every one that is not, with why -- the
"green" controls that speed-up turned up were stale text the serial run
had never reached, not checks that could not fail.

## FILES THAT MUST NOT BE PUBLISHED GO IN `todisk/`, AND ONLY THE DISK IMAGE TAKES THEM

Nothing under `data/` or `seed/` may hold a file that must not be
published, because both are (and `seed/sync/` is what the live ISO and
the USB image are made from). `todisk/` is the home -- **ignored by git
as a whole folder**, so no `git add -A` can take a file from it -- and
`tools/build/todisk.py` (the only tracked part) copies it over a disk image's
TFS3 volume as the guest's root, as written: `todisk/a/b/c.txt` is
`/a/b/c.txt`. The tool makes no folder of its own and knows nothing of
what it copies.

`make iso TODISK=1` (or `TODISK=<folder>`) seeds `disk.img` and then
runs it; `make run TODISK=1` gets it through `run`'s `iso` step. **It is
`disk.img` only**: `make run LIVE=1 TODISK=1` is an error, and
`live-iso` and `usb-image` never call it -- a published medium must not
carry those files. It never deletes (a file taken out of the folder
stays on the image until `make clean-disk`), skips a file whose bytes
already match, finds the volume the way every host tool does
(`mkpart_test.volume_of()`), and refuses an image a running
`qemu-system` has open -- a host write under QEMU corrupts the
filesystem; copy the image and boot the copy (`tools/lib/vm.py --disk`).
`tools/tests/gate/todisk_test.py` is its check, in `preflight.sh`.

## A BUILD STAMP IS A FIXED-SIZE ARRAY, NEVER A STRING LITERAL

The commit id, the full SHA and the build date or time are compiled in as
`SAUNAOS_STAMP_ARRAY(x, SAUNAOS_BUILD_ID);` (`version.h`: a
`static const char x[SAUNAOS_STAMP_BYTES]`, the value asserted to fit) --
the kernel's in
`kernel/core/kversion.c` (others call `kversion_full()`), ring 3's from
`base/ubuild.h` -- never as a literal or a concatenation
(`"SaunaOS " SAUNAOS_VERSION_FULL`). A literal goes to a section GNU ld
tail-merges, so another string ending the same way is stored inside it
and moves with every commit id: the binary changes with nothing changed,
and gui_regress's input cache reran every tool for a ktest's `"ff"`
inside `"0cc6fd4ff"` (`docs/decisions/workflow.md`). An array is plain
`.rodata`, never merged. And of ONE FIXED SIZE: an array sized by its
string grows 6 bytes with a `-dirty` id and moves everything after it, so
a build made with anything uncommitted missed every cached GUI tool.
`tools/checks/check_stamps.py` refuses a stamp in a merged section or in a
data symbol of any other size (`stamp-ok:` in the source waives it), and a
port that
bakes in `__DATE__`/`__TIME__` compiles with `SOURCE_DATE_EPOCH` set to
the time of the last commit to that port's own folder, as sdl2-compat's
rule does -- never HEAD's, which every commit moves.
