# Shipping a verified change

> **Verification, as of 2026-08-14:** `tools/runners/preflight.sh` runs the
> full gate -- build, iso, `check_layout.py`, `boot_smoke_test.py` and
> the in-kernel test suite (`tools/tests/gate/ktest_run.py`; 81 tests at time of
> writing -- don't assert on the count, it grows), and `make verify`
> is the same gate without the `git status`
> summary. For checking behaviour while iterating, `python3 tools/lib/vm.py
> exec "<shell command>"` returns the command's output as text and is
> usually a better check than a screenshot -- screenshots are still
> required as proof for GUI work.
>
> **For a GUI change, `make verify` is NOT sufficient on its own.** Also
> run, against a `--disk` copy:
> ```
> python3 tools/runners/gui_regress.py             # every GUI test tool, ~82 checks, ~2 min
> python3 tools/tests/manual/damage_sweep.py            # damage invariant, exit != 0 on violation
> python3 tools/tests/gui/dialog_test.py             # confirm dialog, by pixel value
> ```
> `gui_regress.py` is the one to reach for first -- it runs
> `uidemo_test`, `uiclient_test`, `winclient_test`, `gfxdemo_test`,
> `calculator_client_test`, `notepad_client_test` and `uterm_test`, each
> against its own fresh disk copy and its own VM (both matter: several
> write files, and all of them expect an empty desktop). `-k NAME` for a
> subset, `--logs DIR` to keep full output. `damage_sweep.py` stays
> separate because it is much slower under `gui damage verify on` and
> has its own `--positive-control` protocol.
> `damage_sweep.py --random 60 --seed N` finds what the fixed sequence
> doesn't -- three of the five damage bugs it caught came from the random
> walk. And check `du disk.img` (not `ls -l`): 9 GiB apparent is normal,
> but allocated should be ~3 MiB; the matching writer tool's trim
> (`tools/build/tfs3_writer.py trim disk.img` for a fresh-built image --
> TFS3 is the default format since 2026-08-14 -- `tfs2_writer.py` for
> an old TFS2 one) reclaims it if not. After touching `kernel/fs/`,
> also run `python3 tools/tests/sweep/fs_switch_test.py`.


Everything below assumes you've already built and tested the change
(step 3-4 of the main workflow) and it's clean. This is the mechanical
part: getting it into git history correctly.

**Versioning here is semver + a `-dev` suffix (`VERSION`, repo root),
not a per-change build number** -- this replaced an earlier
`BUILD_NUMBER`/`tools/bump_build.sh <fix|feature|major>` scheme (see
`docs/decisions.md`'s versioning entry for the full history and why).
If you see `BUILD_NUMBER` or `tools/bump_build.sh` referenced anywhere <!-- path-ok: removed -->
including in this skill's older text, that's stale -- `VERSION` and
`tools/build/set_version.sh` are current. Re-check `CLAUDE.md` if in doubt;
conventions here have changed before without every doc catching up
immediately.

## 1. Most changes: no version bump at all

**THERE IS NO CHANGELOG -- it was closed on 2026-08-15 and DELETED on
2026-08-18 (see CLAUDE.md). Do not let older text anywhere in this file
talk you into looking for one.** The
default path for a routine change is now: a commit message that lists
every changed file with a one-line note, a comment beside the code for
any mechanism or trap, a `docs/decisions.md` entry (self-contained, not
a pointer) for a why-this-way question, and `docs/roadmap/roadmap.md` for
anything still broken. `VERSION` stays exactly where it is. The four
changelog files stay in the tree, frozen, because ~800 references
across the repo point into them. There's no per-change ceremony to run here anymore; that
was the entire point of the switch away from the build-number scheme.

Only touch `VERSION` when actually starting a new dev round or cutting
a real release (rare, and usually an explicit decision, not something
a routine feature/fix triggers on its own):
```
tools/build/set_version.sh 0.2.0-dev   # starts a new dev round -- rewrites VERSION only
tools/build/set_version.sh 0.2.0       # cuts a release -- rewrites VERSION AND stamps
                                  # CHANGELOG.md's [Unreleased] as "## [0.2.0] - <date>",
                                  # opening a fresh empty [Unreleased] above it
```
Rebuild after either (`make all && make iso`) so `version.h` picks up
the change, and re-run the boot smoke test.

## 1b. At a release: run the QEMU matrix

`python3 tools/runners/qemu_matrix.py` -- the suite against QEMU 6.2, 7.2 and
8.2 in Docker, ~15s per version once the images are cached. Run it
BEFORE cutting the tag, alongside `preflight.sh`.

Beside it, `python3 tools/tests/sweep/native_corpus_test.py --kvm
--full` -- the machine's own GCC against the cross compiler over the
whole corpus (`docs/design/cc-design.md`, stage 5). It runs for hours, so start
it the evening before; a new disagreement is a report, as the matrix's.

Why at a release specifically: the ISOs you are about to publish will
be booted by people on whatever QEMU their distro ships, which is
routinely years behind the developer's. A defect that depends on the
host -- and there has been at least one, a virtio-blk poll budget that
was invisible on 11.1 and fired every time on 8.2.2 -- ships silently
otherwise.

**A failure here is a CONVERSATION, not a blocker.** An older QEMU
disagreeing may be an emulator quirk rather than a bug in this OS.
Bring the user: which versions differ, what the failure is, and whether
it reproduces on the current QEMU. They decide whether it is worth
fixing before the release, worth filing in `docs/roadmap/bugs.md`, or worth
noting in the release notes as a known limitation. Do not delay a
release on it by yourself, and do not quietly ignore it either.

GitHub CI also runs on a release tag (and only then, plus on demand),
so the clean-checkout build is covered without you doing anything.

## 2. List what changed

Standing project instruction: compact list of every file added or
edited, in your final response to the user. `git status --short` in
the sandbox clone is the fastest way to get the exact list right
before you start delivering -- don't reconstruct it from memory.

**A pass quoted in the hand-over comes from a run AFTER the last
edit.** `iso_guard.py` catches a stale ISO, but nothing catches a
one-line fix made after the gate went green: re-run what it touches,
or say which result predates it.

## 3. Commit, tag and publish

- **Commit:** the files are already on the real checkout --
  `git add <the file list from step 2>` then commit with plain `git`
  (identity is already configured as `SaunaOS <noreply@saunaos.local>`,
  confirmed via `git config user.name`/`user.email`, so no `-c
  user.name=...` flags needed).

  **THE SHAPE, since 2026-08-24: problem, then change, then files.**
  Imperative subject under ~72 chars prefixed with the area; one or two
  short paragraphs on what was wrong and what caused it; a bullet per
  change; the file list; then what was verified and what was NOT
  established. No capitalised lede sentences, no forensics -- the
  reasoning belongs in `docs/decisions.md`, a comment, or
  `docs/conventions/`, and a commit repeating them is a third copy.
  Write it to a file and use `-F`, rather than fighting a heredoc:
  ```
  git commit -F <scratch>/msg.txt
  ```
  ```
  settings: show timezone display names, fix list hover and type-ahead

  The dropdown listed raw database tokens because /etc/timezones
  carries no display column. Hover never worked because
  uui_router_motion() walked one level of nested containers while
  press and wheel recurse.

  - /etc/timezones gains an optional fourth field, the display name.
  - uui_router_motion() recurses like press and wheel.

  Files:
    kernel/lib/tz.c            display column, parser, seed table
    userland/libs/ui/uui_route.c    recursive motion delivery
    docs/commands/<name>.md    REQUIRED for a new command -- the gate
                               fails the build without it

  Verified: preflight clean, gui_regress all clear, three positive
  controls each reddened the intended checks.
  NOT established: <anything measured and left alone>

  Release-note: improved: Time zones are listed by their names.
  Co-Authored-By: ...
  ```
  **The `Release-note:` trailer is what System Update's What's new
  shows** (`docs/conventions/build.md`): one per change a person can SEE
  or DO, kind `new`/`improved`/`fixed`, a sentence in the user's words.
  A change to the OS nobody sees gets `Release-note: internal: <Area>:
  <plain words>` instead, shown folded under "Under the hood"; a doc,
  tool or test commit gets nothing and is not shown at all.
- **Tag, if cutting a release:** `git tag -a v<version> <commit> -m
  "..."` directly.
- **To the update server's `stable` channel: COMMIT, THEN PREFLIGHT,
  THEN `update_server.py --publish`.** The snapshot's release notes come
  from the commit id baked into the BUILD, so a preflight run on
  uncommitted work builds `<parent>-dirty` and its notes miss the change
  being shipped. `--publish` refuses that build (and one whose id is not
  HEAD) and says this order; `--force` is the override, not the habit.
  **When preflight already passed on the same tree before the commit,
  `--publish --restamp`** rebuilds from clean with the commit's id and
  publishes -- it refuses unless the tree and the build configuration
  match what preflight stamped; a tree that differs only in prose
  (`docs/` and `CLAUDE.md` files: the docs sweep) is accepted, the static checks re-run --
  and for a `docs/commands/` page, `umd_hostcheck.py` too (`preflight_stamp.py`'s
  `CHECKED_DOCS`); sweep those pages BEFORE the gate anyway. `boot-flags.md` and
  `drivers.md` still need a second preflight. A red gate on an unpushed commit is
  fixed with `git commit --amend`.
- **Publish:** `git push origin main` (`--tags` if a tag was cut) and
  `gh release create`/`gh release upload` both work directly from the
  session -- confirmed by actually doing both (ordinary pushes, and
  cutting the `v0.1.0` release end-to-end, including a same-day
  follow-up `gh release upload` to fix a missing asset). **Pushing
  ordinary commits needs no confirmation** -- the user's standing
  grant (2026-08-14) is push-to-main-without-asking for clear-cut,
  tested changes. Tags and `gh release` publishing still get
  confirmed first.
- **Release assets, if cutting one:** `make clean-disk && make live-iso
  usb-image PROFILE=release` (`configs/release.conf`: no serial debug
  console -- an unauthenticated root shell -- and so no `/tests` in the
  live image, `LIVE_TESTS` following it; no build.local.conf; no
  session-local test data), push the tag, then
  `sh tools/build/release_assets.sh <version>`. It REFUSES unless the tree is
  clean (untracked files included), `v<version>` is HEAD and on origin at
  the same commit, and both images were built from that commit; then it
  writes `build/release/<version>/`: `saunaos-live.iso`,
  `saunaos-usb.img.gz`, the pinned upstream tarballs of any GPL-3
  program the images carry (compiler, make, ScummVM -- `release_sources.py`,
  refused when one is missing), `saunaos-<version>-source.tar.gz` (the tag's
  `git archive`, the source these images were built from, fixed to them
  whatever later happens to the history), `run_release.sh` and
  `SHA256SUMS` over all of them. `gh release create v<version>
  build/release/<version>/* --title ... --notes ...` attaches them.
  (This step used to name `saunaos.iso` and `disk.img.gz`, which no
  release since v0.3.0 has shipped.)

## Direct local checkout, but as a background job (worktree-isolated)

Confirmed directly across four separate changes in one session
(2026-08-12, the tray feature, its bug fix, NX/W^X, and
`shell_flow.py`): a *background* Claude Code session runs against the
user's real local checkout, but the harness enforces its own isolation
on top, which changes the mechanics above:

- **File edits are rejected against the shared checkout** until the
  session calls `EnterWorktree` -- do this before the first `Write`/
  `Edit` of the change, not after hitting the rejection. It creates a
  fresh worktree on a new branch (`.claude/worktrees/<name>`,
  `worktree-<name>`) and switches the session into it; all normal file
  tools then work against that branch's copy.
- **Build/test/commit happens in the worktree, on its own branch** --
  same `preflight.sh`/`make test`/QMP-testing steps as any other change,
  just
  running from the worktree's path. Commit there with plain `git`
  (same identity, same per-file-body-line message shape as above).
- **Publishing is a fast-forward push of that branch onto `main`, not
  a plain `git push origin main`** -- the worktree's branch isn't
  `main`, so there's nothing to literally push `main` from. Instead:
  `git push -u origin worktree-<name>` (ships the work somewhere
  durable immediately, in case the worktree gets discarded before
  merging), then -- once the user confirms they want it merged --
  `git push origin worktree-<name>:main` (a real fast-forward, no
  merge commit, works as long as `origin/main` hasn't moved since the
  branch was cut; `git fetch origin main && git merge-base
  --is-ancestor origin/main HEAD` confirms that first). Clean up after:
  `git push origin --delete worktree-<name>`.
- **Merging to `main` needs no fresh ask anymore** (standing grant,
  2026-08-14): `git push origin HEAD:main` directly for a clear-cut,
  tested change -- a whole multi-stage feature shipped that way, one
  fast-forward per stage, and the user's only correction was in the
  MORE-pushing direction. Pushing the `worktree-<name>` branch first
  is still worth it for anything long-running (durability if the
  worktree is discarded), but delete it (`git push origin --delete
  worktree-<name>`) once its commits are on `main` -- a merged
  leftover branch shows up as a confusing "Compare & pull request"
  banner on GitHub. Tags/releases/force-pushes still get confirmed.
- **Leaving the worktree:** `ExitWorktree` with `action: "remove"` once
  the branch is safely on `origin/main` (pass `discard_changes: true`
  if it complains about the branch having commits -- that's expected,
  they're already merged upstream, not lost) returns the session to
  the original checkout directory. Follow with `git pull origin main`
  there so the shared checkout actually reflects what just shipped --
  merging on GitHub doesn't update a different local directory on its
  own.

## The recurring stop-hook warning

An automated stop-hook may warn about "unpushed commits" after nearly
every turn. It means what it says -- real unpushed work on the real
checkout -- so surface it rather than explaining it away.

## Ring-3 apps (added after the Milestone 41 work)

SaunaOS now runs real apps as ring-3 processes, and a change touching
them has its own checks:

- Which side is this? `kernel/shell/` is kernel-space (compiled into
  kernel.bin, draws via `gfx_*`, gets WM callbacks). `userland/` is a
  separate process (draws via `ugfx_*` into its own buffer, gets
  `win_event` messages, links `crt0.asm` + `sys.c`). Calculator,
  Notepad and Terminal exist on BOTH sides deliberately, so name which
  one you changed.
- **Never hand-roll a `syscall` stub** in a new userland program --
  `userland/libs/rt/sys.h` has a typed wrapper per syscall. `sys_call()` is the
  raw hatch and is only for the `/tests` diagnostics that poke the ABI
  on purpose.
- A file needed by both sides is COMPILED TWICE via
  `build/userland/shared/`, never copied -- different code models mean
  the objects can't be shared, but the source can. Only freestanding
  files qualify.
- Run the client tests for whatever you touched: `winclient_test.py`
  (protocol), `uiclient_test.py` (text), `calculator_client_test.py`
  (widgets + commit-on-release), `notepad_client_test.py` (text widget
  + file round trip), `uterm_test.py` (spawn + pipes). Plus
  `uidemo_test.py` and `damage_sweep.py` for anything kernel-side that
  draws.
- **A new or redesigned app is checked for OVERFLOW** before it ships
  (maintainer, 2026-10-18): every control placed on a bar, card or row
  lies wholly inside it -- compare `gui widgets` rects against their
  container and look at a screenshot of each bar on the real machine's
  font. Disk Mark's dropdowns stuck out of its toolbar with every test
  green (`docs/conventions/gui-compositor.md`, "A control placed on a bar").
- **A new or redesigned GUI app is checked for these, by hand, before it
  ships** (maintainer, 2026-10-21; each one cost a bug in Help Viewer):
  every command that CANNOT act is greyed through `item_flags` (Back with
  no history, Save with nothing changed, Copy with nothing selected, a
  zoom at its limit -- `check_control_states.py` only proves the callback
  exists); every body of text on screen can be SELECTED and COPIED (drag,
  Ctrl+A, Ctrl+C, a right-click menu), with the text cursor over it and
  the hand over links; any font a function selects is put back
  (`check_font_state.py` proves that one). Drive the zoom, the selection
  and the menu on the guest and send the maintainer the screenshot.
  And every TEXT FIELD, in a window or drawn by the compositor: the text
  cursor over it (`DebugConsole.cursor_shape()` after `warp_cursor()`,
  4), a caret that BLINKS (two settled frames half a blink apart differ),
  and Enter in it answering the dialog through its named default button
  (`uapp_window_desc.default_button`; an overlay fills `text_at`) --
  maintainer, 2026-11-25, after the login screen shipped without all
  three (`docs/conventions/gui-toolkit.md`, "A text field owes...").
- **LOOK AT WHAT YOU DREW, ENLARGED, BEFORE THE HAND-OVER** (maintainer,
  2026-11-26, after the login screen's keyboard button and menu shipped
  with every test green): crop each new or changed control from a
  screenshot of the real thing, scale it 2-3x, and look at it next to
  what is beside it. The four that got past the tests: an icon or arrow
  too close to an edge (a capsule's rounded end curves in, so it needs
  its radius of room, not a fixed pad); text on a different line from
  its neighbour (centre both on one line); a component lifted from
  another context that does not match its new surroundings (the desktop's
  light flyout on the dark login screen); and the pointer over a control
  inside another (the text cursor over a field's eye button). A mockup
  approved is not the build approved -- compare the two. Measure what can
  be measured (text tops, gaps, `cursor_shape()`) and add it to the test;
  the rest is a look, every time.
- Adding a syscall means: the number and its contract in
  `abi/syscall_abi.h`, a handler, a typed wrapper in `sys.h`/`sys.c`,
  a `strace.c` table entry, and a KTEST. Missing the strace entry is
  the one people forget.

## Before you commit: close what is still running

- **List the session's shells and kill the ones the finished work no
  longer needs.** `ps aux | grep "[z]sh -c source"`; `preflight.sh`
  prints any `until`/`while` poll among them with its elapsed time.
  Minutes is a live run, hours is a leak.
- **THE LEAK HAS A SECOND SHAPE, AND IT IS A QUOTING BUG -- IN ANY
  POSIX SHELL, NOT A zsh QUIRK.** A backtick inside DOUBLE quotes is
  command substitution in bash and zsh alike, so a grep pattern written
  as `"^## <backtick>sum<backtick>"` RUNS `sum`, which reads stdin and
  blocks forever, holding the shell open with no output and no error.
  One sat for 63 minutes on 2026-09-05 and surfaced only because the
  maintainer asked; the Python heredoc chained before it had already
  succeeded, so the edit had landed and nothing looked wrong.
  SINGLE-QUOTE any pattern containing a backtick, and treat "a command
  I chained after a heredoc never returned" as a quoting question
  before a hang.
- **The first shape**: a waiter polling for an artifact that will
  never appear -- a superseded run's log, a job that finished writing
  nothing. `until [ -s out.log ]` cannot tell "not yet" from "never", so
  it spins until the session ends and nothing mentions it again. Five
  did exactly that in one session; they surfaced because the maintainer
  asked what was running, not because anything reported them.
- **Prefer not writing one at all.** A backgrounded command's own
  completion notification is already the signal, so a waiter beside it
  adds nothing but a way to leak. When a wait genuinely is needed, ask
  what makes its condition true and whether that can still happen.
- Also confirm no QEMU of yours is left: `ps aux | grep qemu-system`,
  and kill only the PID your own launch wrote to its `-pidfile` -- never
  by pattern, which cannot tell your headless launch from the
  maintainer's `make run` window.

## Flashing the bare-metal laptop (2026-09-05)

The maintainer's standing request is that every delivery reaches the
laptop. The procedure was not written down anywhere; here it is.
Address in `local_info.txt` (untracked, never commit it).

**`/boot` IS MOUNTED READ-ONLY, so the first attempt fails with
`input/output error` and that is correct, not a broken FAT32 driver.**
It is the ESP, `mount.c` mounts it `ro` on purpose, and a reboot puts
it back that way -- so leave it `ro` when you are done.

    remote.py --host $H exec "umount /boot"
    remote.py --host $H exec "mount ahci0p2 /boot"        # rw
    remote.py --host $H exec "cp /boot/kernel.bin /boot/kernel.old"
    remote.py --host $H put build/kernel.bin /boot/kernel.new
    remote.py --host $H get /boot/kernel.new /tmp/back && cmp build/kernel.bin /tmp/back
    remote.py --host $H exec "cp /boot/kernel.new /boot/kernel.bin"
    remote.py --host $H sync seed/sync/bin /bin      # ~43s, 90 files
    remote.py --host $H sync seed/sync/lib /lib
    remote.py --host $H sync seed/sync/tests /tests
    remote.py --host $H exec "sync" ; remote.py --host $H exec "reboot"

Four things that make it safe rather than fast:

- **STAGE, VERIFY, THEN SWAP.** Writing straight to `kernel.bin` means
  a truncated transfer leaves the machine unbootable, which is the one
  thing the maintainer asked never to do. `kernel.new` costs 5 MB of
  63 and the swap is atomic enough at this scale.
- **VERIFY BY PULLING IT BACK AND `cmp`, NEVER BY `sum`** -- the
  laptop's crc32 is wrong on large files (`docs/roadmap/bugs.md`).
- **REFRESH `kernel.old` FIRST**, from the kernel that is currently
  BOOTING, so the fallback is known-good rather than whatever a
  previous session left.
- **`remote.py` needs `--timeout` above the command's own duration**,
  and `cp` of a 5 MB file on FAT32 wants ~90s. The default 15s returns
  a truncated capture that reads like the command's answer.

**Every /bin binary changes when `userland/libs/rt/sys.c` does**, since
`rt/sys.o` is statically linked into each one -- so a one-line syscall
wrapper is a full `/bin` sync, not a single `put`.

**`about` is the check that the flash landed**: it prints the kernel's
and the userland's commit separately and says `** kernel and userland
are from different builds **` when they disagree. Syncing `/bin` and
forgetting the kernel (or the reverse) is the easy mistake, and that
line is what catches it.

**`ktest` and `rescue` are NOT reachable over `remote.py`** -- telnet
lands at the ring-3 `$` prompt and both are kernel-shell things, so
in-kernel suites stay a QEMU or physical-console job. What hardware
uniquely proves is the DRIVER-facing half: on a real r8153 the
connection log showed the boot DHCP, the inbound telnet connections
`remote.py` itself was making, and an outgoing ICMP flow.

## Steps 5 and 6 in full (moved from SKILL.md, 2026-10-05)

The long form of the playbook's docs and ship steps; SKILL.md keeps the
short version.

5. **Write the docs, in the existing style, not a new one.** THERE IS
   NO CHANGELOG -- it was deleted on 2026-08-18 (see CLAUDE.md). What
   changed goes in the COMMIT MESSAGE, file by file, and `git log` is
   the chronological record.

   **THE MESSAGE IS PROBLEM, THEN CHANGE, THEN FILES** (2026-08-24, at
   the maintainer's request): imperative subject under ~72 chars with
   the area as a prefix (`settings:`, `wm:`), a short paragraph on what
   was wrong and what caused it, a bullet per change, then every file
   with a one-line note -- plus what was verified and what was NOT
   established. **No capitalised lede sentences and no war stories**:
   the bodies had grown into forty-line essays repeating what
   `docs/decisions.md` and the code comments already said. Read a
   commit from after that date rather than an older one, since the
   earlier bodies are deliberately not rewritten; CLAUDE.md and
   `docs/decisions.md`'s versioning entry carry the worked example. Add a `docs/decisions.md` entry only when the change answers
   a "why does SaunaOS work this way" question a future session would
   plausibly hit again -- most changes don't need one.

   **A NEW COMMAND NEEDS ITS PAGE IN `docs/commands/` IN THE SAME
   CHANGE.** Every `/bin` program and every shell builtin has one, and
   `tools/checks/check_docs.py` fails the build without it -- so this is not a
   thing to remember, it is a thing the gate will tell you. What the
   gate cannot tell you is the part worth having: a page should say what
   the command is FOR, what it deliberately does NOT do, and the trap in
   it. Written a week later by somebody reconstructing that, it is worth
   much less. Where the program declares a `cmd_usage()` string the page
   must carry it verbatim; the prose is unchecked on purpose.

   Update
   `docs/roadmap/roadmap.md` (checkbox list, `- [ ]`/`- [x]`) if this session
   only planned something rather than building it, ticking it once it
   actually ships and running `tools/gen/gen_roadmap.py --write`, which
   moves it to `docs/roadmap/roadmap-done.md`; update `docs/reference/features.md`'s description of that area
   instead if it actually got built (README.md is a front page: its Highlights
   change only for a headline-level capability). See `references/doc-templates.md` for the
   exact shapes and real excerpts to copy the tone from -- don't
   freehand these from scratch, and double-check the template still
   matches the live files (see the note at the top of this skill about
   conventions changing).

   **THEN, WHEN EVERYTHING IS SHIPPED, SWEEP THE DOCS** (standing
   instruction, 2026-10-20). The maintainer had to ask for it after the
   8 TB / tfs3 v3 work: three code commits had left the roadmap listing
   a fixed item as open, no convention for the new traps, a design doc
   contradicted by the code, and `tools.md` promising lockstep with a
   format the tool did not read. Grep `docs/` and the CLAUDE.md files
   for the area's words (the feature, the struct, the command, the
   limit that changed) and check each hit: roadmap (done, and newly
   found limits) and `roadmap-details.md`, `features.md`, conventions
   (+ INDEX), design/spec docs, `tools.md`, `commands/`. Commit as one
   `docs:` commit and name in the hand-over any doc the code contradicted.


6. **Ship it -- usually without a version bump.** Most changes are a
   commit under the current `-dev` version, not a release.
   - List every file you added or edited in your response to the user --
     standing instruction, keep it compact. `git status --short` is
     the list.
   - **END WITH A SHORT "TRY IT YOURSELF" GUIDE** (standing instruction,
     2026-08-22, asked for twice -- once for the change, then again to
     make it permanent). A few lines saying how to reach the change on a
     real boot: the `make run` flags if it needs particular ones, which
     app or command, what to type, what should happen. Say plainly when
     a feature is NOT reachable from the default boot -- several are not
     (`Ctrl-C` needs a `text` target; the ATA/PIO control only greys out
     under `DISK=virtio`), and a guide that assumes the default sends
     the reader looking for something that cannot be there. CLAUDE.md
     carries the full version.
   - **Urgent follow-on work is marked `**NEXT**` on the roadmap item
     itself**, then `tools/gen/gen_next_up.py --write`. Never hand-write a
     priority list at the top of the roadmap.
   - Rebuild (`make all && make iso`) and re-run the boot smoke test one
     more time against the final state (`tools/runners/preflight.sh` again is
     the fastest way to do this), so what you deliver is what you
     actually verified.
   - Never write PII into any file; if a change seems to need it, ask
     first or anonymize and say so.
   - Any genuinely reusable tooling from this session belongs in
     `tools/`, not left as scratch -- see CLAUDE.md's `## tools/`
     section for the bar, and give a new tool its entry in
     `docs/tools/<folder>.md` (`tools/checks/check_docs.py` enforces it,
     and `tools/gen/gen_tools_index.py` regenerates the index) and a row
     in `docs/tools.md`'s question-to-tool table if it answers a new
     question.
   - **AND A NEW TEST GOES IN ITS RUNNER'S FOLDER, with a `RUNNER =
     {"covers": ...}` header** -- `tools/tests/gate|gui|sweep/`,
     `hostchecks/`, or `tests/manual/` with a `manual` reason. The folder
     IS the runner (`tools/lib/runner_meta.py`); `check_runners.py`
     refuses a test anywhere else. Before the folders, five tools were
     found outside every runner in one audit, one of them red.
   - **No git tag for a routine change.** Tags (`v<version>`) only
     happen when actually cutting a release via
     `tools/build/set_version.sh <version>` -- that's a separate judgment
     call (does this feel milestone-worthy enough to want a pinned,
     downloadable version), not something to do by default per change.
     If the user does want to cut a release as part of this change, see
     `references/delivery-checklist.md` for the full mechanics.

   - `git add` the changed/added files and commit with plain `git`
     (identity is already configured, see CLAUDE.md). The commit
     message body lists each changed/added file with a one-line note,
     subject line a short summary -- see
     `references/delivery-checklist.md` for the exact shape.
   - **Push policy (user's standing grant, 2026-08-14, reaffirmed in
     session): push ordinary commits to `origin/main` WITHOUT asking**
     when the change is clear-cut -- built, tested, in scope of what
     was asked. From a worktree-isolated background session that means
     `git push origin HEAD:main` (a fast-forward), since the worktree's
     branch isn't `main`. What still gets confirmed first: tags,
     GitHub releases, force-pushes, history rewrites, and anything the
     user framed as tentative.
