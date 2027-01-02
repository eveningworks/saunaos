# CLAUDE.md

Guidance for Claude sessions working in this repo. **This file is the
always-loaded context, so it holds RULES -- what stops a session doing
the wrong thing before it knows to look anything up.** The reasoning
behind each rule lives one file away in `docs/`; keep the pointer here
to a line. `README.md` and `kernel/shell/README.md` cover the architecture.

## What this is

A hobby x86-64 OS (Multiboot2/GRUB-booted, freestanding C + NASM) with
ring0/ring3 separation, per-process paging, an ELF64 loader, syscalls, a
preemptive scheduler, a ring-3 compositor and window manager, and
disk-backed filesystems (TFS3, plus FAT32 for `/boot`). The OS
itself needs no cross-compiler -- host and target are both x86-64, so
plain system `gcc`/`ld`/`nasm` with freestanding flags build it. The
optional `make toolchain` builds an `x86_64-saunaos-gcc`/`g++` for
programs written against the SDK (`docs/design/cc-design.md`).

## Before you edit

- **Pull first.** This checkout is worked on from more than one session.
- **Read in this order**, stopping when you have what you need: this
  file, then **`docs/conventions/INDEX.md`** -- which area file is which
  -- then **the head of `docs/conventions/<area>.md` for the area you are
  about to touch**: its headlines, generated, then the bodies to grep;
  then `docs/decisions.md` for "why is it like this" (**its INDEX first**),
  then `docs/roadmap/bugs.md` and `roadmap.md` for whether the thing is
  already known broken or planned.
  Anything drawn adds `docs/gui-guidelines.md`, which is binding.
- **Rules that matter only while a file is open live in `.claude/rules/`**
  (docs editing, the Makefile, GDB, the skills' layout, USB audio, the
  design-doc list, the shared toolkit, drawing, the line editor, the
  sandbox, writing a QMP test, a shipped `.ui` file) and load when a matching file is read or edited, as
  `userland/`, `kernel/fs/` and `kernel/lib/` have their own CLAUDE.md.
- **The code wins over a doc that disagrees with it.** Believe the code,
  fix the doc in the same change, and say plainly in your response that
  you did -- a silent fix leaves the next session re-deriving the same
  contradiction. Not a licence to skip the docs: they are right far more
  often than not.

## How the user wants to collaborate

- **Offer a few real choices** before something non-trivial -- a data
  layout tradeoff, how far to build this session vs. just planning it.
  Not for a one-line obvious fix.
- **Keep chat compact and terse.** Don't restate what a diff or a build
  log already shows.
- **"What's next?" (or anything like it) is answered with interactive
  CHOICES** (standing instruction, 2026-11-17): `AskUserQuestion` with
  the real next steps as options, the recommended one first -- not a
  prose list to reply to. **Where a track stands is its section's
  `**Status (DATE; `prefix:`):**` line in `docs/roadmap/roadmap.md`** --
  read it first; a commit with that prefix updates it (checked), and a
  newly picked track gets one.
- **Mock up anything visible before coding it** (standing instruction,
  2026-09-29): one PNG per option, in SaunaOS's own palette and with
  real data, a banner on each naming the option as the question's label
  does, sent with SendUserFile BEFORE the choice is asked and before any
  code (a canvas link did not open for the maintainer, 2026-12-03) --
  for a new app, a redesign, even a marker in a tree.
  **Not for a change that is only TEXT** (a banner, a message): concrete
  examples in the chat are enough (2026-10-06).
  How: `.claude/skills/saunaos-feature-workflow/references/questions-that-worked.md`.
- **Before adding a feature to a GUI app, consider whether it should be
  a reusable `userland/libs/ui/` widget** -- and ask the user either way.
- **Act like an experienced OS/UI designer**: where a real OS has a
  better approach, data structure or API shape, say so.
- **Say what real systems do, before proposing a design** -- Linux and
  Windows; for the desktop, Wayland and a compositor that implements it
  (KWin, Mutter, wlroots), or X11 where the history explains the shape.
  Then say whether SaunaOS follows or deliberately differs, and why
  (which system for which area: `questions-that-worked.md`, "Which real
  system to compare"). It has changed decisions here, not decorated
  them. **Copy the SHAPE, not the size**, and **check
  the claim before leaning on it** -- a wrong premise argued confidently
  is worse than no comparison at all.

## Conventions worth knowing before editing

The ones below are in full because they fire UNANNOUNCED -- a session
trips them before it knows to look anything up. Everything else is
indexed by headline in the next section.

### Boundaries

- **`kapi.h` is the one header the ring-0 shell (`kernel/shell/`)
  includes** for kernel capabilities (console, keyboard, mouse,
  timer/RTC, filesystem, graphics). Never `#include` a driver header from
  `kernel/shell/`, never call `inb`/`outb` from shell code. A missing capability belongs behind a new function in
  `kernel/core` or `kernel/drivers`, exposed through `kapi.h`.
- **`userland/third_party/<port>/upstream/` (and `kernel/third_party/`'s)
  is never edited in place** -- the vendoring tool deletes and recopies
  it; a change to a port is a patch in `<port>/patches/`
  (`docs/conventions/build.md`).
- **`kernel/include/` is split by audience and the build enforces it** --
  `api/` (what `kernel/shell/` may use), `abi/` (the kernel<->userland contract
  `userland/` shares), `kernel/` (internal, NOT on `kernel/shell/`'s include
  path, so reaching for one is a compile error). See
  `kernel/include/README.md`, including where a new header starts life.

### The shared toolkit

**Before adding ANY helper, look for one that does its job** (standing
instruction, 2026-12-27) -- `kernel/lib/` (through `kapi.h`) and, in
ring 3, `docs/reference/toolkit.md`, then a grep of `userland/libs/`
for the JOB (corner, clock, shrink, atomic), private `static` functions
too: one of those is made public, not copied. Ask it again of every new
function in the diff before the commit. A ring-3 module goes in the
LOWEST of base < net < media < ui its needs allow.
**What several places share is changed in ONE place** (standing
instruction, 2026-12-30): a size, a limit, a timing, a colour, a format or
a policy two callers must agree on is one named constant or function in
the layer below them, never a copy in each; where a person or a theme may
want it different, a setting or a theme metric stands on top of that one
default. Make it so when the second user appears, and when changing such
a value means editing several files, unify it first and change it after.
The model: `utheme_control_h()`. The rest -- what each
`kernel/lib/` header hides, `k_strlcpy`, allocate and grow, shared from
the start -- is `.claude/rules/toolkit.md`, loaded with `kernel/` and
`userland/` files.

### Widgets, drawing and the line editor

Loaded with the files they are about: `userland/CLAUDE.md` (`ops->hit`
is a boolean, ops tables are the contract, layouts overflow rather than
shrink -- `tools/checks/check_widget_ops.py` enforces the first),
`.claude/rules/drawing.md`
(`docs/gui-guidelines.md` is binding; `gfx_draw_string()` and ring 3's
`ugfx_draw_string()` do not
clip) and `.claude/rules/line-editor.md` (ONE line editor, compiled
twice -- an editing key goes in the core's keymap).

### The filesystem

- **Each mount has one sleeping lock, and its holder may sleep in a disk
  wait. Never take it, or any kmutex, with the preemption guard raised or
  with interrupts off and no scheduler slot** -- that spins forever
  behind a sleeping holder. Lock order: parent mount before child. A
  quiet disk across several calls is `fs_exclusive_begin()`, never the
  preemption guard. A cached read takes it SHARED, with interrupts off,
  and writes nothing of the volume's (`kernel/fs/CLAUDE.md`).
- **There is no `fs_read()`**: `fs_read_into(path, buf, cap)`, which
  refuses an oversized file, or `fs_read_range()` -- which answers 0 for
  an ERROR as for EOF and may come back short, so check what it returned
  (an unchecked one cached a page of zeros for a whole boot, a7d276b7).

### The sandbox

- **A sandboxed process's missing file is usually its unveil list**:
  `sandbox: pid N refused path X` in `dmesg` (the first 8 per sandbox).
  Ring 3 reads locale and settings data as FILES too, so a sandbox that
  reads settings unveils `/usr/share/settings`, `/etc/settings.d` and
  the setting's `File=`.
  A syscall from a group it gave up kills it (SIGSYS, a crash report
  naming the call). `ps --sandbox` shows what each process kept.
- Pledging before hostile input, and whose `shm_unlink` it is:
  `.claude/rules/sandbox.md`, loaded with `kernel/` and `userland/` files.

### The static checks that fail the build

All run as one preflight step (`tools/runners/checks.py`), and
`docs/tools/checks.md` says what each looks for. Each waives with a
NAMED comment, and the reason is the mechanism, not the waiver. What
they refuse: a widget ops slot left NULL that another needs, or a
filled one nobody can reach (`widget-ops-ok:`, `key-routing-ok:`); a
`.c` under `kernel/drivers/` without a FILE-SCOPE `DRIVER_DECLARE`
(`driver-none:`); a dispatch chain that should be a table
(`dispatch-ok:`); `ugfx_set_font()` without putting the old font back
(`font-ok:`); a BYTE of a UTF-8 string measured as a character -- step
with `ugfx_text_decode()` (`text-loop-ok:`); a menu bar or toolbar with
no `item_flags` (`flags-ok:`); a dialog Esc does not cancel
(`esc-ok:`); a new `time.sleep(` in a test -- wait on
what you assert (`sleep-ok:`); a build stamp as a string literal or
an array sized by its string -- `SAUNAOS_STAMP_ARRAY` (`version.h`), or
the linker merges strings into it and a `-dirty` id moves what follows
(`stamp-ok:`); `strcpy()`, `strcat()`, `sprintf()` or a `%s` with no width
in a `scanf()` -- `strlcpy()`, `strlcat()`, `snprintf()` with the
DESTINATION's size -- and `n += snprintf(buf + n, ...)`, which is
`k_append()` (`unbounded-ok:`); and, with no waiver, a staged file with
no tracked source or a program directory without its `component.mk`.

### Files, comments and history

- **Split a file once it has grown genuinely harder to work with** --
  more than one concern, or slow to find things in -- not preemptively,
  and never against a line count quoted in a doc (`wc -l`; generated
  files like `kernel/drivers/font_ttf.c` excluded). Follow
  `userland/apps/system/toywm/`: split by concern, share state through an
  `_internal.h`, record why in a top-of-file comment.
- **Prefer facts that cannot go stale. Do not cite a number that some
  other file has to keep true.** Safe to point at, all by TITLE: a named
  file or symbol, a `docs/decisions.md` section, a `docs/roadmap/roadmap.md`
  milestone, a rule here or in the feature-workflow skill. **For the
  PRESENT point at a title; for the PAST point at a COMMIT** -- a short
  SHA with what it did ("the poison-page fix (978ebf7)").
- **A comment's length tracks how SURPRISING and DANGEROUS the code is**,
  not its history; two things earn length, **the invariant** and **the
  trap**. Would the sentence be true had nobody got it wrong first? Does
  `docs/decisions.md` already say it? Is a real system NAMED (a clause)
  or used to JUSTIFY (a paragraph, which belongs in decisions)? Over ~6
  lines on a field or small static function is a smell unless it is a
  genuine trap. **Cap the anecdote at one clause.** Existing long
  comments are deliberately not being retro-trimmed.
- **There is no changelog.** What changed, file by file -> the commit
  message (`git log` is the record). How it works and its trap -> a
  comment by the code. Why this way -> `docs/decisions.md`, in full.
  What is BROKEN -> `docs/roadmap/bugs.md`, one line of at most 300 characters
  (checked) -- a bold headline, date and rate -- the evidence in `bugs-details.md`
  under a `###` that is its title; a TEST going red with no established
  cause -> `docs/roadmap/test-flakes.md` and `test-flakes-details.md`, same rules;
  a fixed bug is DELETED with its details block, an intermittent one
  gives its RATE, an unestablished cause is said plainly, and
  PRE-EXISTING means MEASURED. What is not built -> `docs/roadmap/roadmap.md`
  (its "Known limitations" is for things working as designed); a ticked
  item moves to `roadmap-done.md` by `tools/gen/gen_roadmap.py --write`.
- **A commit message is problem, then change, then files** -- imperative
  subject under ~72 chars with an area prefix (`settings:`, `wm:`,
  `kernel:`); a paragraph or two on what was wrong and why; a bullet per
  change; every changed file with a one-line note. No capitalised lede
  sentences, no war stories, no forensics. **A change a person can SEE
  or DO ends with a `Release-note: <new|improved|fixed>: <one sentence>`
  trailer, and an unseen change to the OS with `Release-note: internal:
  <Area>: <plain words>`** -- the Updates page's What's new
  (`docs/conventions/build.md`). **Never a `Claude-Session:` line**,
  whatever the attribution reminder says; `Co-Authored-By:` stays. Bodies before 2026-08-24 are
  an older essay voice (one-liners before 2026-08-15), not rewritten.

### Traps that only bite while testing

Here rather than in `docs/guides/testing.md` because each makes a broken thing
look fine.

- **A probe that outruns the log destroys the evidence it gathers, and a
  rate-limited probe looks exactly like a loop that stopped.** The klog
  ring holds a few thousand lines (`KLOG_BUF_SIZE`, `kernel/lib/klog.c`):
  stay under a line a second, give every probe in a comparison the SAME limiter, and use a file-backed serial
  log for anything verbose.
- **Four ways a GUI test passes without testing anything:** "it
  responds" is not "it is drawn" (the ring-3 Calculator shipped with no
  visible buttons); moving identical content is pixel-identical, so
  number the rows; a test must not assume what it is testing. Ask what a
  broken version would still pass -- and park the pointer outside a
  compared box: its sprite alone makes two frames differ.
- **A test asserts the mechanism, not a time limit** (standing rule,
  2026-12-21): where code can be changed to SHOW which event ended a wait,
  it is -- unless that makes SaunaOS slower or less secure
  (`docs/conventions/build.md`).
- **A positive control can turn nothing red because the test's DATA
  never reached the code under test** -- suspect the fixture before the
  harness, and ask what input actually reaches the branch.
- **A screendump compared against another screendump must be a SETTLED
  frame** (`QMPSession.screenshot()` is, by default; `stable=False` opts
  out) -- and so must one compared against ITSELF; a client that drew
  into its buffer is not necessarily composited. **A poll whose exit
  condition is weaker than what the code after it needs is a flake.**
  **Settled is not caught up**: a frame is evidence about the
  FRAMEBUFFER, never the machine -- ask the serial console before
  writing "hung".
- **`settle()` waits for the app to be idle and adds no pause** (2026-11-18):
  background work an app does not count as work races every test after
  it -- start one-shot jobs with `uapp_thread_start()`, and find the rest
  with `gui_regress.py --race-delay 300`, which makes a racing test fail
  every run. A test acting DURING a long job passes `settle=False`.
  `docs/conventions/build.md`, "A test waits on what it asserts".
- **Verify GUI changes by reading pixel values** (`tools/lib/pixel_probe.py`),
  and always sample a control that should NOT have changed.
- **A hover state needs `DebugConsole.hover_frames()`, never `gui
  move`** -- an injected position lasts ONE `wm_run()` iteration. Assert
  the BAND, not the change; selection outranks hover. **The same goes for
  the WHEEL and a TOOLTIP**: they go where the REAL pointer is, so park it
  with `warp_cursor(qmp, x, y)` (`scroll_test.check_view(warp=True)`).
- **Nothing rebuilds or edits the tree under a running test, and that is
  ENFORCED** (`tools/lib/tree_lock.py`): a test holds a shared lock until it
  exits, `make` refuses while it is held, and a PreToolUse hook
  (`.claude/settings.json`, tracked) denies a source edit (the Edit
  tool or a shell write: `sed -i`, `>`, `tee`), a `make` or a
  tree-moving `git`. Docs, `tools/` and `.claude/` stay editable. **The
  GUI suite and the gate run in a COPY of the checkout** (2026-12-30,
  `tools/lib/snapshot.py`; `--in-place` for the old way), so this one is
  free meanwhile: edit, `make`, and put a TEST BUILD on the ASUS with
  `tools/t testbuild` (`--back` undoes it; nothing is committed, pushed
  or published). **Gate with `preflight.sh --head`** once anything is
  being edited again: the copy is made when the gate STARTS, and a queued
  one took a half-made change along. A tool run by hand still locks it. A NEW
  tool that boots QEMU without `iso_guard` or `harness.Results` calls
  `tree_lock.hold()` itself.
- **A new tool that seeds a bootable image passes `seed_disk.py
  --fbs-done`**, or First-boot setup's full-screen wizard covers the
  desktop and every GUI check after it fails (`docs/commands/fbs.md`).
- **`seed/sync/` keeps what you delete from `data/`**: `make clean`
  (staging) THEN `make clean-disk` (the image). **NEVER hand-write into
  `seed/sync/`** -- gitignored build staging that `make clean` deletes;
  the source is `data/` (Start-menu entries in `data/wm/applications/`,
  icons via `tools/gen/gen_icons.py` -> `data/icons/`). Confirm `git status`
  shows a new data file.

## Conventions indexed in `docs/conventions/INDEX.md`

**Everything above fires UNANNOUNCED; the other conventions -- several
hundred -- are filed by area, `docs/conventions/INDEX.md` naming the
files** (`kernel-*.md` and `gui-*.md` by topic, `storage.md`, `shell.md`,
`build.md`), each opening with its own headline list. Skim the area's
list before editing it, then read the bodies that matter. **A new convention goes in its area file under a bold headline,
then `tools/gen/gen_conventions_index.py --write`** -- the index is
generated.

## This checkout, and the repo it pushes to

**The repo is `eveningworks/saunaos`**, an ORGANIZATION since 2026-08-16
(a personal repo has no read-only collaborator role; `docs/decisions.md`).
The maintainer's account was renamed and the old handle scrubbed by a
history rewrite: the remote is `git@github.com:eveningworks/saunaos.git`,
nothing in the tree should name a personal account (`grep -rn` before
believing a doc), and **run `tools/dev/backup_repo.sh` before any change to
the repo's identity or history.**

- Git identity (`SaunaOS` / `noreply@saunaos.local`) is PER-REPOSITORY; a
  clone does not carry it and `preflight.sh` refuses without one. **It
  is the privacy convention, not a default to override** -- never let a
  commit carry the maintainer's real name or email. **A Claude Code
  CLOUD session commits as `Claude <noreply@anthropic.com>` instead**,
  which its signing key makes Verified on GitHub (2026-10-23,
  `docs/decisions/build.md`). Commands: `docs/guides/development-setup.md`.
- **A Claude Code cloud session is not the CachyOS box**: Ubuntu 24.04,
  nothing installed, its own global identity, no KVM, pushes to its
  `claude/...` branch, no `gh`. Setup: `docs/guides/development-setup.md`.
- Push ordinary verified work to `main` without asking; **confirm tags,
  Releases, force-pushes and history rewrites first** -- one-way.

## Building

**`docs/guides/testing.md` is the full testing reference; `docs/tools.md`
covers every script.**

```
make all    # kernel.bin + userland ELFs -- reaches NO boot medium
make iso    # + saunaos.iso; seeds disk.img and installs GRUB + kernel on
            # it -- run before ANY headless test
make test   # boot headless, run the in-kernel suite
make verify # the pre-delivery gate (= tools/runners/preflight.sh)
make run    # QEMU with an SDL window (the user's machine)
make live-iso / usb-image / debug
```

**One run target; every way to boot is a variable on it** -- never add a
target for a combination; check with `make -n run <FLAGS>`. The
variables and what each hides (`VIRTIO=1`, a derived `BOOT`,
`KCMDLINE`, an untracked CFLAGS change, `strace`, GDB) are
`docs/guides/building.md`, "Every way to boot it".

- **Editing the Makefile** -- definitions are DEFERRED (`=`, `$(if ...)`),
  but **a rule's PREREQUISITE list expands when the rule is READ**, so a
  variable defined further down is empty there: `.claude/rules/makefile.md`,
  which loads with `Makefile`.
- **`EXTRAS=1` (or names, `EXTRAS=doom`) is the only thing that makes a
  build reach the network, and an EXTRAS image is not yours to
  publish.** It fetches differently-licensed material after showing its
  licence (`LICENSE=agree` for CI; a *no* leaves that one out; no
  terminal = refused).
- **`make all` without `make iso` leaves the whole suite testing the
  PREVIOUS build**, as a clean PASS; `tools/lib/iso_guard.py` refuses that.
- **Every automated test runs TCG, so a green suite says nothing about
  SPEED-dependent bugs or guest memory types** (TCG ignores PAT); both
  have shipped. Try `tools/lib/vm.py --kvm` before calling a hardware-only
  report untestable; `tools/tests/manual/kvm_soak.py` is the standing check.
- **Test against a COPY of `disk.img` if the user might have QEMU open**
  (`cp --reflink=auto --sparse=always`), and **a copy goes stale the
  moment you rebuild** -- it then boots an earlier build. **A copy is not
  enough for `make iso`** (`tools/t testbuild` too), which re-seeds
  the real image: check `ps aux | grep qemu-system` and ASK the user to
  close theirs first (standing request). The gate seeds its own copy's.
- **Before believing any GUI test failure, re-run it on a fresh image**
  -- `gui_regress.py` builds one by default now (`fresh_disk.py`); a tool
  run by hand, or `predates.py`, still boots `disk.img` (`make clean-disk
  && make iso`): `make iso` syncs rather than reformats, and apps write. Still red: rebuild `HEAD` to
  prove it isn't yours. **A test that applies a setting changes the
  machine for every later tool** (`settings_test`'s pointer speed made
  unrelated hover tools fail).
- **Read the ABI comment of any call you swap in** -- the ring-3 GUI
  port swapped a non-blocking `scheduler_poll()` for `sys_waitpid()`,
  whose first line said **BLOCKS**.
- **A mechanism that explains the symptoms is not the mechanism that
  caused them** -- do the cheap disproving check, and prefer a
  discriminating experiment over a plausible story.
- **Two or three failed fixes mean the model of the bug is wrong** --
  revert each failed attempt before the next (never stack them), and
  after the third STOP and bring it to the user with what was ruled
  out. The ordered loop: `session-diagnosis.md`, "The loop, in order".

## Testing in QEMU headlessly, via QMP

**Writing or extending a QMP/GUI test**: `.claude/rules/qmp-testing.md`,
loaded with `tools/` files (vm.py before QMP, `qmp_test.py`,
`gui_debug.py`'s `settle()`). What bites while only RUNNING one:

- **Never `pkill -f qemu-system-x86_64`** -- it cannot tell your guest
  from the user's window. Kill only the PID your launch wrote to
  `-pidfile`.
- **Two guests on one QMP port do not fail as a port clash** -- they
  surface MINUTES later as a `BrokenPipeError` in some other tool
  (`tools/lib/port_guard.py` refuses at launch). **Every tool takes
  `--instance N`** (the QMP port and both serial sockets -- the debug console's `.vm.N.serial` on COM2, the kernel log's `.vm.N.log` on COM1 -- from one number); `auto`
  belongs only to what LAUNCHES a guest; name a slot whenever anything
  else may run (`gui_regress.py` holds `0..DEFAULT_JOBS-1`). Concurrency
  is fine for an answer, not for judging the suite.
- **Don't add a wait loop for work already in the background** -- its
  completion notification is the signal. **If a wait is genuinely
  needed, wait on a PID or an artifact, bounded** (`tools/dev/wait_for.sh
  <pid>`, `--file PATH`). **Never match a process by NAME**: the
  waiter's own command line contains it, so it can never exit (`[f]oo`
  does not save it).
- **Screenshots are a testing tool, not a deliverable** -- a scratch
  directory, never `screenshots/`; show one only when seeing it is the
  answer.

## tools/

**`docs/tools.md` is the index** -- its top is a question-to-tool table
(is it MINE, when did this check last fail, which commit broke it, can
my test SEE the break, is it safe to push), `docs/tools/<folder>.md`
the full reference, and **`tools/t` the front door** (`tools/t which
vm`, `tools/t test fm`). **Ask `test_history.py` FIRST when a check goes
red** -- the local record of every run; a failed test's guest state is
already saved on its `failure bundle:` line. Add a tool (not a one-off
script) when it fixes a rederive-from-scratch cost.

**What the user says, and what it means** -- ask if a request is
ambiguous between the matrix and GitHub:

| Phrasing | Means |
|---|---|
| "run the matrix" / "check the old QEMUs" | `tools/runners/qemu_matrix.py` -- LOCAL, Docker, a minute or two per version. Answers "does this depend on the host's QEMU?" |
| "run CI" / "kick off Actions" | `gh workflow run build.yml`. REMOTE, ~90s. Answers "does it build from a clean clone on someone else's machine?" |
| "run preflight" / "verify" / "run the tests" | `bash tools/runners/preflight.sh` -- the ordinary per-change gate |

- **`qemu_matrix.py` runs at a release and when the user asks** (standing
  instruction). **OFFER it** when a change plausibly depends on the
  host's QEMU or CPU -- a driver, a poll loop, a timeout, a clocksource,
  DMA. A finding is a REPORT, not a blocker.
- **GitHub CI runs on a release tag and on demand only** (2026-08-19).
- **The GUI suite runs at night, not per change** (2026-12-14):
  `tools/dev/nightly_gui.sh`, a systemd user timer at 03:00, runs
  `gui_regress.py` on `origin/main` in a worktree of its own -- cached on
  weeknights (a kernel change reruns only the tools that RAN a changed
  kernel object, `tools/lib/kcover.py`), `--full` on Sundays.
  **A session starts with `tools/dev/nightly_gui.sh --status`**; a red
  night is the first job -- bisect the red tool alone over the night's
  commits (`bisect_build.py`), fix it. By day preflight gates a push,
  and a tool written or changed for the work runs by itself
  (`gui_regress.py --only NAME --logs DIR`), never the whole suite.
  **It skips a tool whose observed inputs are unchanged since it passed**
  (`CACHED` in the table; each tool that runs is listed with its first
  changed input; `tools/lib/fsdeps_cache.py --why NAME [--last]`):
  `--full` for a release or when the question is the suite itself.
- **A slow check is made fast, not waited on -- there's always a trick**
  (standing instruction, 2026-12-06): only the work whose result is read,
  build once and relink, side by side (`hostcheck.run_parallel()`); and
  report it precisely -- times before and after, the same results, N of M
  red with every exception named (`docs/conventions/build.md`). What grew
  since earlier runs: `test_history.py --times preflight` (or `ktest_run`).
- **`damage_sweep.py`/`damage_hunt.py` are in NO runner** -- run them by
  hand after touching anything that draws or damages
  (`docs/tools/tests-manual.md`). **A clean result proves nothing until
  `--positive-control` has shown it can fail** -- true of every positive
  control here.

## docs/

**What each file in `docs/` is, and the rules for editing it** are in
`.claude/rules/docs-editing.md`, which loads with any `docs/` file.
**Design documents (`docs/design/`): read the one for the area
first** -- the list is `.claude/rules/design-docs.md`, loaded with
`kernel/` and `userland/` files.

- **A new command needs its `docs/commands/` page in the same change** --
  the build refuses otherwise, and a declared `cmd_usage()` string must
  appear on it verbatim (exemptions: `check_docs.py`'s
  `COMMAND_PAGE_EXEMPT`). **It takes its arguments through
  `base/uargs.h`'s table**, which gives it `-h`/`--help`; the page must
  name every option and command in the table.

## Two skills live IN this repo

`.claude/skills/saunaos-feature-workflow/` -- the end-to-end playbook
(research first, offer real choices, build and test with proof, write
the docs, ship). `.claude/skills/network-egress-disclosure/` -- what to
disclose when testing reached a host outside this machine.

Both are tracked here rather than in `~/.claude/skills/` so they have
history, diff review and a backup. **The user-level `trail` skill is for
search only in this repo** (`trail ask`, `trail grep`): no `trail note`,
no `.trail/` commits (the maintainer's choice, 2026-12-10). **Update
them in the repo**, or the
two copies drift and the untracked one silently wins.

## Delivering changes

The files are already on the real checkout: commit with plain `git`,
and push verified work. **Commit locally, then gate, then push and
PUBLISH** (2026-12-03): preflight on the commit builds with its id, so
`update_server.py --publish` takes it as it is (from the copy the gate
ran in); a red gate is an
`--amend` before anything is pushed, **and the gate after it is
`preflight.sh --skip-clean`** (standing instruction, 2026-12-19): the
first run's clean build stands and the fix rebuilds what it touched --
a clean one again only when the fix changed a CFLAGS or the Makefile's
flags, which are not dependency-tracked. A pass from before the commit --
or before a docs-only commit after it -- is published with `--publish
--restamp`, not a second preflight.

- **THE MAINTAINER TRIES IT ON THE ASUS FIRST** (standing instruction,
  2026-12-30): a change a person can SEE or DO goes there as a test build
  (`tools/t testbuild`, ~40 s) as soon as it works, BEFORE the review, the
  GUI tools and the gate -- say what to look at, send a screenshot of it
  there, and wait for their word, ASKED WITH `AskUserQuestion` ("good to
  go?": go / change something / not yet; 2027-01-02). Each round of "a bit bigger" is another
  test build; the gate runs once, on what they approved. Nothing is
  pushed or published until then. The ASUS off: say so, and go on.
- **End every delivery with a short "try it yourself" guide** (standing
  instruction) whenever a change alters something a person can SEE or DO:
  the `make run` flags, the app or command, what to TYPE and what to
  EXPECT -- "`spin_test 900000`, then Ctrl-C -> job stops, `^C`, prompt
  back", not "Ctrl-C now works". **Say when it is NOT reachable from the
  default boot** (`Ctrl-C` needs a `text` target; `hires` work needs
  `KCMDLINE="video=1920x1080"`). Nothing to see: say so in a line.
- **Every change gets one code review before its gate** (standing
  instruction, 2026-11-24): `/code-review` on the uncommitted change,
  each finding checked against the code, the real ones fixed ONCE --
  never a second review of the fixes (that loop never converged,
  2026-10-04). Not for a docs-only change. **A change under ~150 changed
  lines of code is reviewed INLINE** (2026-12-10, to save tokens): read
  its whole diff once, looking for the same bugs, and say what was found
  -- a review subagent costs ~50k tokens before it reads a line.
- **List every file added or edited** in the final response, compactly
  (standing instruction).
- **When the work is done, sweep the docs before the hand-over**
  (standing instruction, 2026-10-20): grep `docs/` and the CLAUDE.md
  files for what the change made stale -- a roadmap item now done or
  newly found (`roadmap-details.md` too), `docs/reference/features.md`, a
  convention for a new trap (+ its INDEX headline), a design or spec
  doc, `docs/tools.md`, any doc the code now CONTRADICTS -- and commit
  the fixes as a `docs:` commit. `check_docs.py` checks shapes, not
  truth; a multi-commit change leaves docs behind unless swept. **SWEEP
  `docs/commands/` before the gate** (2026-12-07): its pages are copied
  into the image, so a page changed after the pass is published by
  `--restamp` only after the page checks run again on the rebuild.
- **If testing left this machine, report every external host it reached
  -- in the chat, not in the commit** (standing instruction, 2026-09-07):
  end with `External hosts contacted during testing:` -- each host, its
  resolved ADDRESSES, the protocol, what did it -- or `none (SLIRP and
  localhost only)`. **SLIRP's 10.0.2.3 is a FORWARDER, not a resolver**:
  a lookup through it leaves the machine. Prefer a server on loopback.
  Full rule: `.claude/skills/network-egress-disclosure/`.
- **When a change moves a layer boundary, draw the stack** (standing
  instruction) -- ASCII, the changed part marked, plus the directory
  tree when files moved -- **ONCE, as it ends up**, in the hand-over.
  Boundary moves: a new subsystem directory; a new registry or
  implementation of one; a header changing audience; a call site moving
  between rings or between kernel and driver; anything changing what may
  include what -- not a bug fix, a new widget or a doc edit. **Show BOTH
  axes** when they differ: what it sits ON and what it plugs into
  (virtio: one transport stack; virtio-blk into `block_device`,
  virtio-gpu into `display_driver`).
- **Never write personal information into any file** -- ask first, or
  anonymise and say so plainly. **The repo is public: this network's
  addresses, MACs and hostnames live in `local_info.txt`** (untracked);
  a tracked file says `<asus-ip>`, `<lenovo-ip>`, `<machine-ip>`.
- **Reusable tooling goes in `tools/`, in the folder its role names**,
  with its entry in `docs/tools/<folder>.md` -- and **a test's folder is
  its runner** (`tests/gate|gui|sweep|manual/`, `hostchecks/`), with a
  `RUNNER = {"covers": ...}` header saying the rest
  (`tools/lib/runner_meta.py`); `check_runners.py` refuses one outside a
  runner's folder or without the header. Layout: `docs/tools.md`.
- **At every commit, sweep the background shells** (standing
  instruction, 2026-08-30): list what is still running and close what
  the work no longer needs (`ps aux | grep "[z]sh -c source"`;
  `preflight.sh` prints long polls -- minutes is normal, hours is the
  leak). Kill by PID.
