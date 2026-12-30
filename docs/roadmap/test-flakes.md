# Test flakes

Tests that go red where nobody knows yet whether the **test or the OS**
is wrong: a check that fails one full run in five and passes alone, a
timing bound a slow host misses, a harness that loses its guest. Split
out of `docs/roadmap/bugs.md` on 2026-11-28 so that list keeps what is actually
broken -- Chromium keeps flaky tests out of its bug tracker for the same
reason (its flakiness dashboard), where Mozilla tags them
`intermittent-failure` in one Bugzilla.

**What belongs here:** the only evidence is an automated test going red
(KTEST, `tools/tests/`, `gui_regress.py`, usertest, the QEMU matrix)
and the cause is not established. **What does not:** a defect a test
happened to find -- a wrong result an app shows, a fault in the kernel,
lost data -- which is `docs/roadmap/bugs.md`'s even if only a test has seen it.

**An entry LEAVES this file when its cause is found**: to `docs/roadmap/bugs.md`
when it is the OS's, deleted (with the fix's commit) when it was the
test's. The rules are `docs/roadmap/bugs.md`'s: one line each of at most 300
characters, the repro in [test-flakes-details.md](test-flakes-details.md) under the same title, the RATE for anything
intermittent, and a cause nobody established said plainly.

**An entry also leaves when it has gone QUIET**: no sighting for four weeks and in at
least 50 recorded runs of its tool, or none since a fault of its shape was fixed, in runs
enough to have shown it at its old rate. That says "not seen", never "fixed" -- and
nothing is lost by it: a check that goes red again prints its earlier failures itself
(the `history:` line), and `git log -S` finds what was written here.

**A retry marker lets preflight run a step once more** when every
failure is a registered flake: `` `retry: ktest_run: <the check's name>` ``
inside an open entry, the name as `test_history.py` records it without
its " (file:line)" (`tools/runners/flake_retry.py`, which lists them with
`--list`). Add one only for a flake whose rate is measured, and the
marker leaves with the entry when its cause is found.

**The rate is also in the local record**: `tools/lib/test_history.py
<tool>` lists every run of a tool and when it last failed -- ask it
before writing a rate here, and before believing an old one.

- [ ] **THE `sched` KTEST "RT runs before every fair process: best priority, then FIFO order" FAILED 1 OF 5 RUNS ON QEMU 8.2** (2026-12-28, the matrix; 6.2 and 7.2 passed; cause NOT established) -- details in test-flakes-details.md
- [ ] **`remote_test.py`: A TELNET SESSION SOMETIMES SAYS NOTHING, 3 RUNS IN 16** (2026-12-23; 2026-12-27: 0 of 10 runs and 0 of 15,378 sessions; cause NOT established) -- details in test-flakes-details.md
- [ ] **FOUR GUI CHECKS FAILED ON THE XEON RUNNER ONLY** (start_menu, paint, desktop_menu: 1 full run each; live_wallpaper 2 of 2; 2026-12-02, `--remote xeon`) -- details in test-flakes-details.md
- [ ] **`animation_test`'s "glide pacing: the app's maximized frame is not held back by the glide" FAILS ON A SLOW GUEST** (2026-12-02, the Xeon runner, `gui_regress.py --remote`: a Haswell E5-2690 v3 VM at 2.6 GHz, TCG) -- details in test-flakes-details.md
- [ ] **THE `tty` KTEST "dash runs a background job, foregrounds it, and survives Ctrl-C" FAILED 4 OF ~2,200 FULL `ktest_run`s** (three as a stall; last 2026-12-07, 440 clean runs since) -- details in test-flakes-details.md; `retry: ktest_run: dash runs a background job, foregrounds it, and survives Ctrl-C`
- [ ] **THE `thread` KTEST "a ring-3 program can create, join and share with threads" FAILED 3 FULL `ktest_run`s** (2026-11-30, 12-03 and 12-28: `expected 0, got 2`) -- details in test-flakes-details.md; `retry: ktest_run: a ring-3 program can create, join and share with threads`
- [ ] **`[win_input]` "SYS_WAIT_READY times out, wakes early, and consumes nothing" FAILED 2 RUNS IN 11 UNDER `PROFILE=debug`, THREE GUESTS AT ONCE** (2026-11-22, `win_input_test.c`:300, the helper no longer running 400 ms after its spawn) -- details in test-flakes-details.md

## Intermittent -- a rate, not a verdict

- [ ] **`audio_test.py --card hda` FAILS A TIMING CHECK NOW AND THEN, A DIFFERENT ONE EACH TIME** (2 in 5 on 2026-11-02, 1 in 2 on 2026-11-17, worse beside other guests; 48/48 alone) -- details in test-flakes-details.md
- [ ] **`tracefollow_test`'s `FOLLOWED: the spawned grandchild's open() is in the ring` FAILED ON THE DEVELOPMENT LAPTOP, 1 PREFLIGHT IN 3 (2026-12-21)** -- details in test-flakes-details.md
- [ ] **`sleep_test`'s deadline checks FAIL NOW AND THEN under TCG WHERE THE HOST'S IDLE STATES CANNOT BE HELD** (a Claude Code cloud container: no `/dev/cpu_dma_latency`) -- details in test-flakes-details.md
- [ ] **UNDER KASAN, `cwd_test`'s KTEST TIMES OUT (`FAIL: exited`) AND `libc_test` HANGS** (`no exit code`) -- details in test-flakes-details.md
- [ ] **`filemanager_test`'s "a desktop icon dragged into a pane moves the file there" FAILS EVERY RUN, AND THE DRAG WORKS** (2026-12-30, 3 of 3; its eight other reds were stale and are fixed) -- details in test-flakes-details.md
- [ ] **`live_boot_test.py`'s FIRST PHASE GETS EMPTY ANSWERS TO ITS FIRST CONSOLE COMMANDS** (`sh df`, `sh ls`; 3 in 3 on 2026-08-27; PRE-EXISTING; cause never established) -- details in test-flakes-details.md
- [ ] `damage_hunt.py -j 4` loses VM SLOT 0 every run

## Seen once, cause never established



## Every run -- reproducible

- [ ] **UNDER `gui_regress.py --kvm`, `desktop_entries_test` AND `fm_progress_test` FAIL EVERY RUN: THEIR FIXTURES ARE SIZED FOR TCG'S SPEED** (2026-11-25, 3 runs in 3 at 9640fcea and after, the tree before stage C included; both pass under TCG) -- details in test-flakes-details.md
- [ ] **`w16probe.exe` DOES NOT FINISH ON THE 3.11 REFERENCE VM** (2026-11-02) -- details in test-flakes-details.md
- [ ] **`frame_balance.py` FAILS: THE FIRST CYCLE OF EVERY SCENARIO KEEPS FRAMES (62 for fork, 92 for a GUI exit on 2026-12-30), AND EVERY LATER ONE BALANCES TO +0** -- details in test-flakes-details.md
- [ ] **`installer_test.py`'s `a USB stick is mounted under /media in the live session` FAILED 1 RUN IN 10** (2026-11-24 at 840f45b6+) -- details in test-flakes-details.md
- [ ] **IN A CLAUDE CODE CLOUD CONTAINER FIVE CHECKS FAIL THAT THE DEV BOX PASSES** (2026-10-23; `browser_test`, `fm_bigdir_test`, `usb_test`'s leases, `sleep_test`, two tick-timed KTESTs) -- details in test-flakes-details.md
- [ ] **`tools/tests/sweep/install_test.py` fails every check of its `disk` medium, and it LEAKS the guests it starts** -- details in test-flakes-details.md
- [ ] **`multidisk_test`'s "the journal's post-commit KTEST RAN here, and passed" FAILS EVERY RUN** (2026-10-21 and 2026-12-30, the two sweeps there have been) -- details in test-flakes-details.md
- [ ] **`desktop_entries_test`'S "NO FRAME WAS SLOW IN 'desktop_entries'" FAILED 4 TIMES IN ~280 RUNS** (last 2026-12-30, 80 ms with a dozen guests up) -- details in test-flakes-details.md
- [ ] **`w16_gui_test`: ONE OF THREE CHECKS THAT CLICK OR TYPE FAILS IN ABOUT 1 RUN IN 30** (OK saves D:, Open the trace, Delta > Shorten; none since 2026-12-27) -- details in test-flakes-details.md
- [ ] **`dos16_hostcheck.py`'s "voodoo drawn on its own thread" RUNS OUT ITS 5 s ON A BUSY HOST** (2026-12-26: 3 of 1000 runs on 7846a3cc9, 16-40 side by side; 0 of 40 alone; cause NOT established) -- details in test-flakes-details.md
- [ ] **`vnc_test` FAILS ONE OF ITS TWO CLIPBOARD CHECKS EVERY RUN** (2026-12-30, 7 of 7, on 8ed8fbeca too) -- details in test-flakes-details.md
- [ ] **`rename_migrate_test` AND `oom_test` WERE RED ON 2026-12-30 AND HAVE NOT BEEN READ** (1 of 1 and 2 of 2) -- details in test-flakes-details.md
