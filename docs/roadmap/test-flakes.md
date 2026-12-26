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

**A retry marker lets preflight run a step once more** when every
failure is a registered flake: `` `retry: ktest_run: <the check's name>` ``
inside an open entry, the name as `test_history.py` records it without
its " (file:line)" (`tools/runners/flake_retry.py`, which lists them with
`--list`). Add one only for a flake whose rate is measured, and the
marker leaves with the entry when its cause is found.

**The rate is also in the local record**: `tools/lib/test_history.py
<tool>` lists every run of a tool and when it last failed -- ask it
before writing a rate here, and before believing an old one.

- [ ] **`taskbar_menu_test`'s "Floating panel toggles" AND "...and back" FAIL EVERY RUN** (2026-12-26, on 153c12b16 alone too; cause NOT established) -- details in test-flakes-details.md
- [ ] **`desktop_menu_test`'s TWO CHECKS ON NOTEPAD'S FILE MENU FAIL EVERY RUN** (2026-12-25, 2 of 2, on d937e3f1f as well: Notepad has no menu bar now) -- details in test-flakes-details.md
- [ ] **`remote_test.py`: A TELNET SESSION SOMETIMES SAYS NOTHING, 3 RUNS IN 16** (2026-12-23, a different check each time; 0 of 60 bare connections and 50 syncs in a loop; cause NOT established) -- details in test-flakes-details.md
- [ ] **`sdl_stage3_test`'s "SDL_OpenURL accepts an http: URL" FAILED 1 OF 2 RUNS, THE BROWSER'S SPAWN SAYING "no such file"** (2026-12-20) -- details in test-flakes-details.md
- [ ] **`screensaver_test`'s "cube damage on: the debris piles along the bottom" FAILED 1 OF 10 RUNS, BY 9 PIXELS** (2026-12-20) -- details in test-flakes-details.md
- [ ] **`ktest_run` STALLED INSIDE `[tty]`'s "dash runs a background job, foregrounds it, and survives Ctrl-C", 3 TIMES IN ~640 RUNS** (2026-11-19, 2026-11-22, 2026-11-24; cause NOT established) -- details in test-flakes-details.md
- [ ] **`browser_test` FAILED 7 OF 31 `--repeat` RUNS ON 2026-12-11, A DIFFERENT CHECK ALMOST EVERY TIME** -- details in test-flakes-details.md
- [ ] **`w16_gui_test` (14 CHECKS) AND `dos16_window_test` (2) RED IN ONE FULL `gui_regress.py` RUN, THEN GREEN ALONE** (2026-12-13 at 351fb9a65, the JIT's per-selector `desc_gen` and PUSHA/POPA) -- details in test-flakes-details.md
- [ ] **`w16_gui_test`'s "Cancel ends w16, the window gone and no w16 running" FAILED 4 RUNS** -- details in test-flakes-details.md
- [ ] **`w16_gui_test`'s "a box drawn through GetDC shows while the program works without asking for a message" FAILED ONCE IN 306 RECORDED RUNS** (`test_history.py --flaky 30`: 2026-12-12, gating the DOS paging change on top of 84bed11a5, uncommitted) -- details in test-flakes-details.md
- [ ] **`mines_test`'s "...and draws it" FAILED 2 OF 219 RECORDED RUNS** (`test_history.py --tool mines_test`: at 66c66994 on 2026-10-28 and 2aa69a07 on 2026-12-10; 3 re-runs right after the last passed) -- details in test-flakes-details.md
- [ ] **`usb_desktop_test` (9 CHECKS) AND `disc_desktop_test` (2) RED ON `main` AT 7cffac554: THE TRAY'S DRIVE ITEM HIDDEN, ITS FLYOUT NEVER OPENS** (2026-12-17, 1 of 1 run each, the same checks on the File Manager redesign's branch; cause NOT established) -- details in test-flakes-details.md
- [ ] **`crashtest_test`'s "the dialog offers Reopen for a desktop app" FAILS ABOUT 1 RUN IN 6** (`test_history.py --tool crashtest_test`: 10 of the last 60 runs, 2026-11-29 to 2026-12-10, at f2670ad3 through 40d89323 -- including 0cc65acc, a clean tree) -- details in test-flakes-details.md
- [ ] **FOUR GUI CHECKS FAILED ON THE XEON RUNNER ONLY** (start_menu, paint, desktop_menu: 1 full run each; live_wallpaper 2 of 2; 2026-12-02, `--remote xeon`) -- details in test-flakes-details.md
- [ ] **`animation_test`'s "glide pacing: the app's maximized frame is not held back by the glide" FAILS ON A SLOW GUEST** (2026-12-02, the Xeon runner, `gui_regress.py --remote`: a Haswell E5-2690 v3 VM at 2.6 GHz, TCG) -- details in test-flakes-details.md
- [ ] **`w16_gui_test`'s DETAILS-PANEL CHECK FAILED 1 OF 2 FULL RUNS: RETRO LAUNCHER REPORTED NO RECT FOR RUN** (2026-12-08 at 30040297; 385/385 alone after) -- details in test-flakes-details.md
- [ ] **THE `tty` KTEST "dash runs a background job, foregrounds it, and survives Ctrl-C" FAILED 4 OF 1012 FULL `ktest_run`s** -- details in test-flakes-details.md; `retry: ktest_run: dash runs a background job, foregrounds it, and survives Ctrl-C`
- [ ] **`cpu16_hostcheck.py`'s "16-bit through the JIT, real seed 3" FAILS EVERY RUN, 20 OF 3514 CASES** (2026-12-24, not in the gate; cause NOT established) -- details in test-flakes-details.md
- [ ] **`midi_hostcheck.py` DOES NOT BUILD ITS DRIVER** (2026-12-24, every run, not in the gate) -- details in test-flakes-details.md
- [ ] **`screenshot_test`'S SCREEN AND WINDOW CAPTURES FAIL EVERY RUN, 7 CHECKS** (2026-12-24, 3 of 3 runs, 876521a3a among them; cause NOT established) -- details in test-flakes-details.md
- [ ] **`w16_gui_test`: THE GUEST STOPPED ANSWERING AS peek.exe EXITED, 1 RUN OF 2** (2026-12-24; cause NOT established) -- details in test-flakes-details.md
- [ ] **THE `thread` KTEST "a ring-3 program can create, join and share with threads" FAILED 2 FULL `ktest_run`s** (2026-11-30 and 2026-12-03: `expected 0, got 2`, after a PROT_NONE fault not served) -- details in test-flakes-details.md; `retry: ktest_run: a ring-3 program can create, join and share with threads`
- [ ] **`taskmgr_test`'s "...and High again, saved" FAILED 1 OF 3 RUNS** (2026-11-30, while virtio-balloon inflate/deflate was built: its first failure in the local history; the two runs after passed) -- details in test-flakes-details.md
- [ ] **`taskmgr_test`'s "clicking it again REVERSES it" (the PID column's sort) FAILED 2 OF 76 RUNS** -- details in test-flakes-details.md
- [ ] **`taskmgr_test`'s "Paused is chosen" AND `w16_gui_test`'s "...onto the main window below it" EACH FAILED 1 FULL RUN, THEN PASSED ALONE** (2026-11-28; cause NOT established) -- details in test-flakes-details.md
- [ ] **`browser_test`'s "...and Esc closes it" FAILED 1 FULL `gui_regress.py` RUN, THEN PASSED 3 OF 3 ALONE** (2026-11-28 at 5b3035a0, round 4 C's gate: `open 1`). Its first failure in the local history; cause NOT established.
- [ ] **`settings_gallery_test`'s "both font settings are galleries, a card per face" FAILED 1 FULL RUN, THEN PASSED 3 OF 3 ALONE** (2026-11-28 at 5b3035a0: the interface gallery lacked `Liberation Sans`, the monospace one had it) -- details in test-flakes-details.md
- [ ] **THE QEMU MATRIX AT c26d5ba7 FAILED THREE CELLS ONCE EACH, 1 RUN IN 2** (2026-11-22 night, `qemu_matrix.py`) -- details in test-flakes-details.md
- [ ] **`sdl_stage3_test`'s `a scheme nothing opens is refused` FAILED ONCE** (2026-12-08, the full run for hidden files in the File Manager, which reaches no SDL or launch code): sdlmisc exited 0 with no refusal logged; green alone on fresh images 2 of 2 straight after. Cause NOT established.
- [ ] **`gfxdemo_test`'s "the Smooth edges button turns it back on" FAILED 1 FULL `gui_regress.py` RUN** (2026-12-09 at 05240da8b, the build-stamp change, which reaches no drawing code; the first failure in the local history); 3 of 3 alone on fresh guests straight after. Cause NOT established.
- [ ] **`w16_gui_test`'s "Ctrl+C copies the rows shown" FAILED 2 FULL `gui_regress.py` RUNS, 2026-12-02 (dbf4d4ca+) AND 2026-12-09 (0cc6fd4ff, the DOS pointer-lock change, which touches no copy path)** (`copied None`); 385 of 385 alone on a fresh image straight after. Cause NOT established.
- [ ] **`sync_test` COULD NOT REACH ITS GUEST'S QMP (`could not connect to QMP at 127.0.0.1:4450: Connection refused`) IN THE 2026-12-09 FULL RUN AT 0cc6fd4ff** -- details in test-flakes-details.md
- [ ] **`sdl_stage3_test`'s `SDL_OpenURL accepts an http: URL` FAILED ONCE IN 3 RUNS, AND AGAIN 2026-12-09 IN THE FULL RUN AT 0cc6fd4ff (30 of 30 alone straight after)** (2026-11-26, the full run for `login.admin_prompt`) -- details in test-flakes-details.md
- [ ] **KEYS TYPED IN THE SAME MOMENT AS A CLICK ON A FIELD OF A uapp DIALOG WERE LOST** -- details in test-flakes-details.md
- [ ] **`browser_test` FAILS ONE CHECK IN A FULL `gui_regress.py`, A DIFFERENT ONE EACH TIME, AND PASSES ALONE** (2026-12-01, 2026-12-08; cause NOT established; the "secure" check's two were the site record arriving after the loaded state, fixed) -- details in test-flakes-details.md
- [ ] **`sdl_window_test`'s "...and up" FAILED 1 FULL `gui_regress.py` RUN, THEN PASSED ITS RERUN** (2026-12-01 at f1a68661 with Process Monitor stage 3: the key's down and text arrived, its up did not). Its first failure since 2026-11-17; cause NOT established.
- [ ] **`browser_test`'s `its card names the protocol and the certificate chain` FAILED 1 FULL RUN, THEN PASSED ALONE** (2026-12-10 at d3ef23c9: the card never reported; cause NOT established) -- details in test-flakes-details.md
- [ ] **`browser_test` RAN PAST `gui_regress.py`'s PER-TOOL LIMIT ONCE IN 4 FULL RUNS** (2026-11-29, the frame-I/O change, 366 s against 133-230 s; every check after the bookmarks then read no tabs, as the guest was powered off) -- details in test-flakes-details.md
- [ ] **`frameio_test`'s `...and the WM's thread read no config file for it` FAILED 1 FULL `gui_regress.py` RUN IN 3** (2026-11-22 night at a2f67623: `1 read`; the other two runs green) -- details in test-flakes-details.md
- [ ] **`notepad_client_test`'S SECOND-CLOSE PROMPT DID NOT COME WITH THREE BUTTONS WITHIN 6 s, ONCE IN 6 FULL RUNS** (2026-11-18, 94ad0946+, the runs without settle()'s grace) -- details in test-flakes-details.md
- [ ] **`w16_gui_test`'s "OK saves D:'s Type and Label" FAILED IN 3 OF 8 RUNS ON 2026-11-18, THEN PASSED IN 4 IN A ROW** (94ad0946+, without the grace) -- details in test-flakes-details.md
- [ ] **`sdl_stage3_test`'S "SDL_OpenURL ACCEPTS AN http: URL" FAILED 3 TIMES IN 18 RUNS** (2026-11-18 night, 1 in 6 at 844fe308 and 2 in 6 at 013f0990 -- so it predates the widget-map work; 0 in 9 earlier that day) -- details in test-flakes-details.md
- [ ] **`w16_gui_test`'s "Options > Sound lists Windows 3.11's seven events" FAILED 1 FULL RUN, THEN PASSED ALONE** (2026-12-06 at 51bd36eb: the Sound page's table never reported; cause NOT established) -- details in test-flakes-details.md
- [ ] **`archive_gui_test`'s ".tar.gz: opening a member extracts it..." FAILED 1 FULL RUN** (2026-12-09: the member's open never reported; 17/17 alone after; first in 60 days; cause NOT established) -- details in test-flakes-details.md
- [ ] **`w16_gui_test`'s `Open the trace opens it in Log Viewer` FAILED 1 OF 2 RUNS ALONE UNDER `--race-delay 300`** (2026-11-28 at e4f83752 plus this round's fixes, `--only retro_round`: `new windows set()`) -- details in test-flakes-details.md
- [ ] **`uterm_test` dies parsing a layout line: `ValueError: invalid literal for int() with base 10: 'syscall:'`** -- details in test-flakes-details.md
- [ ] **`fbs_test`'s "it is fullscreen and covers the screen" read First-boot setup's window as 0,0 4x28 on 1280x720** -- details in test-flakes-details.md
- [ ] **`uterm_test`'s `s4. PageDown returns the view to the live screen` FAILED ONCE** (2026-12-08 at a64419ec, the full run for the menu-icon warm, which reaches no terminal code) -- details in test-flakes-details.md
- [ ] **`fm_progress_test`'S CANCEL AND RESUME CLICKS DO NOTHING AFTER A PAUSE, IN THE FULL SUITE, NOT ALONE** (red in full runs 2026-10-27..2026-12-07, 14/14 alone; the copy does not stall) -- details in test-flakes-details.md
- [ ] **`desktop_entries_test`'S "NO FRAME WAS SLOW IN 'desktop_entries'" FAILED 3 TIMES IN 46 RUNS** (2026-11-14 at d9369aa9, twice; 2026-11-18 at 844fe308 in a full `gui_regress.py`, then 4 of 4 alone) -- details in test-flakes-details.md
- [ ] **`fm_search_filter_test` FAILS 3 CHECKS ABOUT 1 RUN IN 130** (5 of 665 recorded runs by 2026-11-27, `test_history.py`; seen in full parallel `gui_regress.py` runs, 3 of 3 clean alone after the last) -- details in test-flakes-details.md
- [ ] **`fm_search_filter_test`'s `Type > Pictures leaves dusk.jpg alone in the folder` FAILED ONCE** (2026-12-09 at c13d4716, the CD track's full run, which reaches no File Manager filter code) -- details in test-flakes-details.md
- [ ] **`uterm_test`'s `c21. the new tab is at the RIGHT END, not in the freed hole` FAILED ONCE** (2026-12-09 at c13d4716, the same full run; no terminal code changed) -- details in test-flakes-details.md
- [ ] **`vt_test`'s "a write to tty0 leaves VT2's screen alone" FAILED 2 RUNS IN 13 ON 2026-11-13..14, AND 0 IN 19 ON 2026-11-27.** -- details in test-flakes-details.md
- [ ] **A KTEST RUN ON A `clocksource=pit` BOOT NEVER GIVES A VERDICT.** -- details in test-flakes-details.md
- [ ] **UNDER `vm.py --record` (QEMU icount), A `gui ... --json` REPLY STOPS AFTER 16 BYTES AND ITS PROMPT NEVER COMES** (2026-11-21, 2 of 2 tries) -- details in test-flakes-details.md
- [ ] **KTEST `[sched]` "the machine-wide CPU split advances and lands in the right bucket" FAILED 1 FULL RUN IN ABOUT 8 ON 2026-11-22** (`cputime_test.c:112`, `dk + dp <= wall * cores + 10 ms`: more CPU time billed than the window held) -- details in test-flakes-details.md
- [ ] **`usb_storage_test`'S "AUTOMOUNTD MOUNTS A STICK PRESENT AT BOOT" FAILS ABOUT 1 RUN IN 4-5** (2026-11-22: 1 in 4 at d4ca3433, 1 in 5 with the xHCI scan moved out of probe; 4 boots in 4 of the same two-stick setup by hand mounted it) -- details in test-flakes-details.md
- [ ] **`[win_input]` "SYS_WAIT_READY times out, wakes early, and consumes nothing" FAILED 2 RUNS IN 11 UNDER `PROFILE=debug`, THREE GUESTS AT ONCE** (2026-11-22, `win_input_test.c`:300, the helper no longer running 400 ms after its spawn) -- details in test-flakes-details.md

## Intermittent -- a rate, not a verdict

- [ ] **`w16_gui_test`'s `the toolbar reports its Options button` FAILS ABOUT 1 RUN IN 40, ONLY IN A FULL `gui_regress.py`** (last 2026-12-11 at ad76b27f; cause NOT established) -- details in test-flakes-details.md
- [ ] **`w16_gui_test`'s `Delta > Shorten deletes two titles and DrawMenuBar gives one row back` [MenuWrap] FAILED 3 OF 32 RUNS WITH EIGHT w16 GUESTS SIDE BY SIDE** (2026-12-14, two `--repeat 16 -j 8` runs; 1 of 239 recorded runs before; cause NOT established) -- details in test-flakes-details.md
- [ ] **`paint_test.py`'s `a 48-step drag of a gradient's end lands within a second` FAILED 1 RUN IN 2 at 464c4212** (2026-11-17, `gui_regress.py` with eight other tools) -- details in test-flakes-details.md
- [ ] **`folder_options_test.py`'s double-click speed checks (`at Very fast, presses 450 ms apart are two clicks`, `at Very slow, they are a double click`) FAIL UNDER LOAD SINCE THE CHORD WORK** -- details in test-flakes-details.md
- [ ] **`window_identity_test`'s held press on Calculator's title STARTED NO DRAG, 2 RUNS IN 175** (2026-11-14 at 3d714025, 2026-12-20 at e5041482+; cause not established) -- details in test-flakes-details.md
- [ ] **`usertest_run.py`'s `midi_test` HUNG IN 1 FULL-SUITE RUN IN 2 on 2026-11-04** (no exit code, nothing printed after its banner) -- details in test-flakes-details.md
- [ ] **`audio_test.py --card hda` FAILS A TIMING CHECK NOW AND THEN, A DIFFERENT ONE EACH TIME** (2 in 5 on 2026-11-02, 1 in 2 on 2026-11-17, worse beside other guests; 48/48 alone) -- details in test-flakes-details.md
- [ ] **`software_test` FAILED ONCE: "The server no longer has this machine's build (2a8baa22) -- update first"** -- details in test-flakes-details.md
- [ ] **`bootmgr_test`'s `Save writes it: bootcfg lists novirtio on the entry` and `browser_test`'s `it opens on the start page, loaded` FAILED 1 FULL `gui_regress.py` RUN IN 1** (2026-11-03, at afa9bfb9 with the w16 review fixes, which touch neither) -- details in test-flakes-details.md
- [ ] **`keyboard_layouts_test.py`'s SWITCH BACK TO `us` TOOK OVER 6 s IN 3 FULL-SUITE RUNS IN 9 since 2026-12-02** (`test_history.py`: dbf4d4ca twice, c613d4d9, ce3e4277) -- details in test-flakes-details.md
- [ ] **`network_tray_test.py`'s `...and the tray icon MOVES: several different pictures` FAILED ONCE with three guests in parallel** (2 pictures) -- details in test-flakes-details.md
- [ ] **`browser_test.py`'s sign-in drawing check: 2 full parallel runs in 3 on 2026-10-29** (428c773c and 596f2234; see its entry above).
- [ ] **Two tick-timed KTESTs FAILED TOGETHER ONCE, in a preflight in a Claude Code cloud container** (`a transmit ring that never drains is given up on...`, `a ring-3 process blocks in SYS_WAIT_EVENT...`) -- details in test-flakes-details.md
- [ ] **`w16_gui_test.py`'s `` `w16 --why USER.31` prints IsIconic's section`` FAILED 2 OF 6 RUNS ON 2026-10-21**, alone, after the Clock work (which touched neither `--why` nor the call pages it reads); its output was not kept. Cause NOT established
- [ ] **`tracefollow_test`'s `FOLLOWED: the spawned grandchild's open() is in the ring` FAILED ON THE DEVELOPMENT LAPTOP, 1 PREFLIGHT IN 3 (2026-12-21)** -- details in test-flakes-details.md
- [ ] **`tracefollow_test`'s `the child reaped, the ring still has 0 writer(s) left` FAILED ONCE, IN A PREFLIGHT ON 2026-10-21** -- details in test-flakes-details.md
- [ ] **`duration_test`'s `sleep 0.3` TOOK 3367 ms ONCE, IN A PREFLIGHT ON 2026-10-20** ("exit 0 after 3367 ms" against 300) -- details in test-flakes-details.md
- [ ] **`sleep_test`'s deadline checks FAIL NOW AND THEN under TCG WHERE THE HOST'S IDLE STATES CANNOT BE HELD** (a Claude Code cloud container: no `/dev/cpu_dma_latency`) -- details in test-flakes-details.md
- [ ] **`disks_test.py`'s `Escape stops Disks' own pass, and nothing is reported` FAILS EVERY RUN** (2026-12-06, 3 runs in 3 at dd7abfbe+, KVM) -- details in test-flakes-details.md
- [ ] **`diskmark_test.py`'s six `Choose folder` checks FAIL** (2026-12-18, 1 run at 82ee66ecf and 1 at 6feaffe0a) -- details in test-flakes-details.md
- [ ] **`disks_resize_test.py`'s `the kernel says why it cannot shrink` FAILS: it expects a refusal shrinking no longer makes** (2026-12-18, since eeba558ee) -- details in test-flakes-details.md
- [ ] **`paint_test.py` FAILS ONE CHECK IN ABOUT HALF ITS RUNS ALONE UNDER TCG, A DIFFERENT ONE EACH TIME.** -- details in test-flakes-details.md
- [ ] **THE FULL GUI SUITE FAILS 2-4 TOOLS A RUN AT THE DEFAULT JOBS, A DIFFERENT SET EACH TIME.** -- details in test-flakes-details.md
- [ ] **`title_text_test`'s "two 300-byte tab labels arrive whole" read two tabs with EMPTY labels** (`got [0, 0] bytes`) -- details in test-flakes-details.md
- [ ] **`imgview_test.py`'s `and it decodes the other file` SAW NO `shown dusk.jpg` LINE, 1 IN 1 FULL RUN, though the next check read dusk.jpg's pixels on screen.** -- details in test-flakes-details.md
- [ ] **`cpu16_hostcheck.py`'s x87 oracle REPORTED ZERO INSTRUCTION AND OPERAND POINTERS ONCE IN ~8.4 MILLION CASES** (`DD 07 DF E0`, an FLD m64 that stack-faults, then FNSTSW) -- details in test-flakes-details.md
- [ ] **`recent_gui_test.py` FAILED 1 RUN IN 6 ALONE, three checks at once: `recent:/` showed 2 day captions for 3 rows, Delete left the row count at 2 with the file kept, and Open folder landed nowhere (`dir=None`).** -- details in test-flakes-details.md
- [ ] **tfs3's warm-create KTEST FAILS NOW AND THEN: `(r1 - r0) <= 5u * WARM`.** -- details in test-flakes-details.md
- [ ] **`player_test.py`'s `clicking the left of the volume scale sets it low` REPORTED 100 IN 3 FULL RUNS OF 8.** -- details in test-flakes-details.md
- [ ] **`devmgr_test.py`'s `Enable binds the same driver again, without asking` READS THE NETWORK CARD'S ROW EMPTY, 3 IN 4 FULL RUNS.** -- details in test-flakes-details.md
- [ ] **`doom_data_test.py`'s `F1 on the sheet closes it -- the level was paused under it` SAW THE GAME RUNNING, 1 IN 3 FULL RUNS** (`doom: key sheet closed, the game was running`, and `...and opens DOOM's own help` red after it) -- details in test-flakes-details.md
- [ ] **`glass_test` lost the debug console mid-run: `no JSON in response to 'gui taskbar --json': ''`, opening the Start menu.** -- details in test-flakes-details.md
- [ ] **`settings_test.py`'s `the slider is inside the page, scrolled to if it was not` (`accel y 726 -> 565`) FAILED IN 1 FULL `gui_regress.py` RUN OF 1** -- details in test-flakes-details.md
- [ ] **`start_menu_test.py` DIES LATE WITH `no JSON in response to 'gui menu --json': ''` -- the console answers nothing to every retry** -- details in test-flakes-details.md
- [ ] **`settings_test.py`'s `effects: the button opens the effect's options window` (`windows=['System Settings']`) FAILED 1 IN 7 FULL `gui_regress.py` RUNS** -- details in test-flakes-details.md
- [ ] **`sysupdate_test.py` DOWNLOADS EVERYTHING AND THEN NEVER REPORTS THE INSTALL, 1 run in 4.** -- details in test-flakes-details.md
- [ ] **`midi_test` HUNG ONCE IN `preflight.sh`'s ring-3 suite (`no exit code`), 1 run in 6.** -- details in test-flakes-details.md
- [ ] **`screensaver_test.py`'s `colour=amber draws warm stars` FAILS NOW AND THEN, AND THE STARS IT PHOTOGRAPHS ARE GREY.** -- details in test-flakes-details.md
- [ ] **`screensaver_test.py`'s `cube: reaches the whole screen` (`never went fullscreen`) FAILED 1 RUN IN 2** on 2026-12-16, 8 guests at once; the other cube checks passed in the same run. -- details in test-flakes-details.md
- [ ] **`serial_backpressure_test.py` FAILED 2 RUNS IN 12 on the serial-tty tree, both times late in a long sequence of on-demand tools, and 6 in 6 alone.** -- details in test-flakes-details.md
- [ ] **`tools/tests/gui/mouse_buttons_test.py`'s `5b. the pane descends` AND `tools/tests/gui/volume_test.py`'s `...while the device row below it did not change` FAILED ONCE EACH UNDER THE FULL SUITE.** -- details in test-flakes-details.md
- [ ] **UNDER KASAN, `cwd_test`'s KTEST TIMES OUT (`FAIL: exited`) AND `libc_test` HANGS** (`no exit code`) -- details in test-flakes-details.md
- [ ] **UNDER KASAN, A tfs3 KTEST READS PAST A GLOBAL: `global-out-of-bounds in k_memcmp`** -- details in test-flakes-details.md
- [ ] **`tools/tests/sweep/kdebug_test.py`'s `memory is read in the SELECTED thread's address space` FAILED 1 RUN IN 3, reporting `(init, None)`** -- details in test-flakes-details.md
- [ ] **`tools/tests/gui/screenshot_test.py`'s `...and every pixel outside the cursor matches the screendump` FAILS WHEN ANOTHER GUEST RUNS BESIDE IT.** -- details in test-flakes-details.md
- [ ] **`filemanager_test.py` goes red from `the toolbar's Details button switches each pane in turn` onward, AND THE APP IS FINE BY HAND.** -- details in test-flakes-details.md
- [ ] **`tools/tests/sweep/filemanager_test.py` STALLED ONCE AND HAS NOT REPRODUCED, and the harness fault that made it unreadable is FIXED.** -- details in test-flakes-details.md
- [ ] **THE GATE FAILS SOMEWHERE DIFFERENT EACH RUN UNDER ITS OWN LOAD, AND BOTH OBSERVED FAILURES PASS 3/3 IN ISOLATION.** -- details in test-flakes-details.md
- [ ] **`settings_test.py`'s two Cancel-staging checks are INTERMITTENT** -- details in test-flakes-details.md
- [ ] **A NEW `/tests` OR `/bin` BINARY CAN FAIL TO REACH `disk.img` WITHOUT `make clean-disk`** (2026-09-08, 3 times; whether name, directory size or stamp file is NOT established) -- details in test-flakes-details.md
- [ ] **`menubar_test.py`'s `hovering a submenu parent opens the next level` FAILS UNDER `--vga virtio` AFTER OTHER GUI TOOLS** (2 in 8 on 2026-09-02; never on `-vga std`; cause NOT established) -- details in test-flakes-details.md
- [ ] **`/tests/chan_test`'s `a message WAKES a parked server, well inside its deadline` FAILS INTERMITTENTLY.** -- details in test-flakes-details.md
- [ ] `tools/tests/gate/ktest_run.py` reports the debug console never came up -- 5 boots in 9 when measured 2026-08-18, then 0 in 29 on 2026-08-20 with nothing in between that targeted it; cause never established **Re-measured 2026-10-03 at 3a12d393: 0 in 6.**
- [ ] **`ktest_run.py` FAILED ONCE IN A LONG SESSION, THREE TIMES, WITH NO LOG CAPTURED** (2026-08-20 twice, 2026-08-29; 0 in 8 after) -- capture the log before re-running; details in test-flakes-details.md
- [ ] **`live_boot_test.py`'s FIRST PHASE GETS EMPTY ANSWERS TO ITS FIRST CONSOLE COMMANDS** (`sh df`, `sh ls`; 3 in 3 on 2026-08-27; PRE-EXISTING; cause never established) -- details in test-flakes-details.md
- [ ] `heap-debug`'s use-after-free check fails about 1 run in 15 -- PRE-EXISTING
- [ ] `newsyscalls_test` fails intermittently in CI, and not locally
- [ ] `damage_hunt.py -j 4` loses VM SLOT 0 every run
- [ ] **`ansi_cursor_test.py` AND `virtio_input_test.py` FAIL BESIDE OTHER GUESTS AND PASS ALONE** (1 in 1 beside four VMs, 2 in 2 alone, 2026-08-25) -- details in test-flakes-details.md
- [ ] Injected clicks are LOST under parallel `gui_regress` load, and the failing checks are finally named
- [ ] Other GUI tools may share the calculator's mid-paint flake
- [ ] **`mm/kmalloc failure is reported, not papered over` FAILS INTERMITTENTLY** (2 in 10 on 2026-08-22; another allocation eating the armed failure is plausible and UNPROVEN) -- details in test-flakes-details.md
- [ ] **`net_test.py`'s `[connlog] \`off\` records nothing` FAILS INTERMITTENTLY** (1 in 3 on 2026-09-05; another process's socket in the window would do it; cause NOT established) -- details in test-flakes-details.md

## Seen once, cause never established

- [ ] **`uitest_hostcheck.py --positive-control` FAILED 2 OF 2 RUNS on an UNCOVERED case** (2026-12-13) -- details in test-flakes-details.md
- [ ] **`dos16_window_test`'s "Run with HIMEM only runs it again under HIMEM only" FAILED 1 OF 126 RUNS** (2026-12-13, 5d0119329) -- details in test-flakes-details.md
- [ ] **`dos16_window_test`'s SECOND OF TWO BACK-TO-BACK Escs LEFT DRIVES' MENU OPEN, 2 OF 31 RUNS** (2026-12-14 at e1f4d73e, 2026-12-21 at 120bf7be: the greyed check read `Mount None`; the test now waits on each Esc; whether a key is lost is NOT established) -- details in test-flakes-details.md
- [ ] **`dos16_window_test`'s JIT CHECKMARK CHECK FAILED 1 OF 2 RUNS: THE LOG NEVER SAID THE CODE WAS DROPPED** (2026-12-13; 147/147 on a rebuild after; cause NOT established) -- details in test-flakes-details.md
- [ ] **`w16_gui_test`'s "the toolbar reports its Options button" FAILED 1 OF 4 RUNS: `gui resize 1200 380` LEFT RETRO LAUNCHER 666 PX TALL** (2026-12-19 at 6ccccfc96; 3/3 after; cause NOT established) -- details in test-flakes-details.md
- [ ] **`pins_gui_test`'s TWO UNPIN CHECKS FAILED TOGETHER ONCE IN A FULL `gui_regress.py`** (2026-12-04 at f22c9b6c: the menu opened, the pin stayed; 3/3 alone) -- details in test-flakes-details.md
- [ ] **`sleep_test`'s "a 200ms sleep is not wildly long" failed once inside a full `preflight.sh`** (2026-12-01, 6c5ad8d4 plus the `sa_mask` change, which this test does not reach) -- details in test-flakes-details.md
- [ ] **`[fs]`'s "a nowait read answers from the disk cache..." FAILED 1 `ktest_run`** (2026-12-03 at aa225067, docs-only over w16; first 2026-12-02 beside three guests) -- details in test-flakes-details.md; `retry: ktest_run: a nowait read answers from the disk cache, and declines on a miss without the disk`
- [ ] **`[signal]` "tolibc's POSIX headers agree with the syscalls underneath them" failed once inside a full `preflight.sh`** (2026-12-01, 708a22f2) -- details in test-flakes-details.md
- [ ] **`ttylogin_test`'s first `start()` failed once inside a full `preflight.sh`** (2026-12-01, the Process Monitor stage 1 tree) -- details in test-flakes-details.md

- [ ] **`ktrace_test.py` FOUND AN EMPTY `dmesg` AND NO WORKLOAD, ONCE IN 9 RUNS** (2026-11-21, 6e773ae8+, the kernel event trace's branch) -- details in test-flakes-details.md
- [ ] **`atac`'s FLUSH CHECKS FAILED INSIDE FULL `preflight.sh` RUNS** (3 sightings on 2026-09-02, two assertions; 8/8 as `ktest atac`; cause not established) -- details in test-flakes-details.md
- [ ] **`[proctree]`'s "an orphan is adopted by init, and init can reap it" FAILED ONCE IN A FULL `preflight.sh`** (2026-10-01; 0 in 6 at 3a12d393 on 2026-10-03; cause not established) -- details in test-flakes-details.md
- [ ] **`poweroff_test.py` REPORTED 18/20 ONCE, WHICH TWO CHECKS NOT CAPTURED** (first run after the GPE mask change; 3 in 3 after) -- `tee` the whole output; details in test-flakes-details.md

## Every run -- reproducible

- [ ] **`leave_test.py`'s `Notepad with its Options dialog open` AND THE CHECK AFTER IT FAIL** (2026-12-24: 2 runs in 2, 1 of them a clean 6dd1886e3; the test's F10, Right, o are the old menu bar's) -- details in test-flakes-details.md
- [ ] **`disks_test.py`'s `Escape stops Disks' own pass, and nothing is reported` FAILS** (2026-12-24: 9 runs in 9, 2 of them at 7463ad029; the pass ran to its end) -- details in test-flakes-details.md
- [ ] **UNDER `gui_regress.py --kvm`, `frame_pacing_test`'S LONE PRESS COMPOSES NO FRAME IN 1 RUN IN 6** (2026-11-25, 6 runs; 0 in 4 under TCG) -- details in test-flakes-details.md
- [ ] **UNDER `gui_regress.py --kvm`, `desktop_entries_test` AND `fm_progress_test` FAIL EVERY RUN: THEIR FIXTURES ARE SIZED FOR TCG'S SPEED** (2026-11-25, 3 runs in 3 at 9640fcea and after, the tree before stage C included; both pass under TCG) -- details in test-flakes-details.md
- [ ] **`boot_smoke_test.py`'S SHUTDOWN-SCREEN CHECK FAILED ONCE IN 200 RUNS AFTER THE SPLASH'S CLAIM-BEFORE-DRAW FIX** (2026-11-20) -- details in test-flakes-details.md
- [ ] **`w16probe.exe` DOES NOT FINISH ON THE 3.11 REFERENCE VM** (2026-11-02) -- details in test-flakes-details.md
- [ ] **`frame_balance.py` FAILS: the FIRST cycle of every scenario loses ~20 frames (control -21, fork -20, GUI exit -19), and every later cycle balances to +0.** -- details in test-flakes-details.md
- [ ] **`sleep_test`'s ONE-SHOT PRECISION CHECK FAILS ON THE HP Z1 G8 DEV HOST: a 7 or 16 ms sleep ends a median ~500-590 us late** -- details in test-flakes-details.md
- [ ] **`installer_test.py`'s `a USB stick is mounted under /media in the live session` FAILED 1 RUN IN 10** (2026-11-24 at 840f45b6+) -- details in test-flakes-details.md
- [ ] **`browser_test.py` STOPS IN ITS OWN SETUP in a Claude Code cloud container: `openssl x509 -req ... -not_before 20200101000000Z` exits 1** -- details in test-flakes-details.md
- [ ] **`archivegui` FAILS ONE CHECK IN SOME RUNS WITH FOUR GUESTS AT ONCE, a different one each time.** -- details in test-flakes-details.md
- [ ] **`filedialog` (gui_regress) FAILS A DIFFERENT CHECK MOST RUNS on the File Manager redesign branch.** Measured 2026-10-23: 5 runs red of 6 on the branch's first stage (the command bar), 1 of 4 at its base; no check failed twice and none reaches code the branch changed. Cause NOT established.
- [ ] **`fm_bigdir_test.py` FAILS ITS FIRST CHECK in a Claude Code cloud container: `mkfiles /home/user/big 600` answers nothing over the debug console** -- details in test-flakes-details.md
- [ ] **`usb_test.py`'s NETD phase FAILS ITS THREE LEASE CHECKS in a Claude Code cloud container** -- details in test-flakes-details.md
- [ ] **`browser_test.py`'s `an attachment downloads, and the Downloads flyout opens for it` FAILED IN 1 FULL `gui_regress.py` RUN OF 1 at 66c66994 on 2026-10-28** (`events None`, and `...into /home/user/Downloads, byte for byte` with it) -- details in test-flakes-details.md
- [ ] **`damage_sweep.py --positive-control` FAILS ON ITS FIRST RUN AFTER A BOOT** -- details in test-flakes-details.md
- [ ] **`gui click`s INJECTED BACK TO BACK ARE LOST: 81 IN A ROW REACH MINESWEEPER 23-33 TIMES.** -- details in test-flakes-details.md
- [ ] **`vm.py exec` right after `vm.py start` returns NO OUTPUT for its first command.** -- details in test-flakes-details.md
- [ ] **`usb_test.py`'s hub phase fails: the hub, the keyboard and mouse behind it, and a keystroke through it.** **PRE-EXISTING -- measured** 2026-09-28 with `predates.py` against `66620ea8`, which fails the same four checks (exit 1 both sides). Cause not established
- [ ] **`remote_test.py`'s two tray checks (`hidden with nobody connected`, `clicking the item opens the flyout`) failed 5 runs in 7** -- details in test-flakes-details.md
- [ ] **`usertest_run.py` LOSES ONE SPAWNED TEST ABOUT ONE RUN IN TEN: no output, no verdict file, no process in `ps`.** -- details in test-flakes-details.md
- [ ] **`tools/tests/sweep/install_test.py` fails every check of its `disk` medium, and it LEAKS the guests it starts** -- details in test-flakes-details.md
- [ ] **`lockless_rw_test`'s TWO-BLOCK RECORDS CHECK SAW ONE READ FAIL (not torn) IN 1 OF 1 PREFLIGHTS** (2026-12-18; 3 of 3 green alone after) -- details in test-flakes-details.md

## The full parallel `gui_regress` run fails a different tool each time

Measured 2026-08-23 while adding Minesweeper. **`uterm` failed 3 of 5
full-suite runs on that change and 0 of 3 on the commit before it; solo
(`gui_regress.py -k uterm`) it passed 3 of 3 on the same build.** The
same afternoon `font` failed one full run on the change and one on the
commit before, on the same check both times ("the two faces do not have
the same cell"), so the failures are not specific to one tool.

The failing checks are all observation-timing ones -- a shell that did
not come back after Ctrl-D, a font change not yet visible -- which is
the same class as the two entries above about injected clicks being lost
and `uidemo` failing in the parallel suite. **Cause not established, and
the tool it lands on moves run to run.** What is NOT known is whether
the rate genuinely rose with that change or whether three samples of a
load-dependent flake simply landed badly; at these counts the two are
not distinguishable (0 of 3 is what a 40% rate looks like 22% of the
time).

What would settle it: `tools/runners/flake_hunt.py` over the full suite rather
than over a single tool, and a run pinned to fewer jobs (`-j 2`) to see
whether the rate tracks concurrency.

**2026-08-24: two of these had identifiable causes, and both were the
harness.** They do not close this entry -- the tool it lands on still
moves run to run -- but they narrow it, and the shape is worth knowing
before hunting the next one.

- **`font_test` slept 1.2s after each font change** instead of waiting
  for the compositor's own `wm: font changed` line. Three hops
  (a short-lived ring-3 process, the kernel, the client repaint) take a
  load-dependent total, so under load the ESTABLISHING change's line
  landed after the drain that followed it and the next `wait_log()`
  returned the PREVIOUS face's cell -- two different faces comparing
  equal. It failed 3 runs in 5 once an unrelated change made the desktop
  repaint more. Both setters wait on a line that is NEW since their own
  command now, and it passed 6 of 6 after.
- **`uapp_test` polled until the WINDOW existed** and the next check read
  its `resizable` HINT, which arrives over TWP afterwards -- a poll
  weaker than what follows it, which is this repo's own documented flake
  shape. It now polls for the hint.

**2026-08-29: a MECHANISM for this class now exists, and it is NOT
established that it was this one.** `serial_putc()` waited unbounded on
a THRE bit that QEMU's socket chardev stops setting when an attached
peer stops draining, so a guest whose console was attached but idle
stopped dead while its log had nowhere to go -- which is the shape of
every tool here (each holds a `DebugConsole` and then does QMP work).
That is fixed; output is queued now. **Three full-suite runs were clean
afterwards, which at these counts distinguishes nothing** -- 3 clean is
what a 40% rate produces about a fifth of the time. What would settle it
is `flake_hunt.py` over the full suite, which this entry already asked
for.

**2026-11-25: one full parallel run under TCG at 809ba682 was 156 of
157 clean**, and the one red was `frame_pacing_test`'s positive control:
the unpaced drag composed 73 frames a second against a 94/s cap, so the
run could not tell pacing from no pacing (history: 1 run in ~20). The
HOST decided it -- eight TCG guests share the cores -- and the test now
measures the pair again, up to three times, while the unpaced drag stays
under the cap, printing every attempt. `hover_test` sent eight `gui
move`s unsettled, and under KVM they landed in one WM iteration (2
repaints for 8 moves, the bug's number from a working WM); each is
settled now. Neither is the moving failure this entry is about.

Neither was a new defect: both were fixed-sleep assumptions that a
busier machine invalidated. **When a tool in this class fails, read its
waits before suspecting the guest** -- and note that a suite run
alongside anything else (including a second `gui_regress`, which is
refused outright now) is competing for the same cores.

**2026-10-14: eight more, all the harness, found by running the full
suite eight times on fresh images at 16 jobs.** Run 1 (b560eb73) had
four reds -- `notepad`, `osk`, `settings`, `halfframe` -- and every one
was a test reading something before the guest had produced it, or after
a wait sized for an idle host: a layout line read the moment the window
was listed, a widget map read the same way, a sidebar position read
across a reload, page rects read mid-glide, a fixed 0.4 s settle, a
fixed 1.2 s before an `ls`, a control floor over a fixed frame count,
and a fixture drag never retried. `osk_test.py` also stopped the
runner's fresh guest and booted `disk.img`. Runs 4 and 6 were green.
**What was left was intermittent and listed with its rate**: `startmenu`'s
caret (2 in 7) and `settings`' effects button (1 in 7, cause not
established). **The caret was two faults, both found the same day**: the
check sampled at the blink's own period under load (now a 0.375 s grid),
and `uui_caret.c` took the clock's clipped frame for its own repaint and
held the caret on for a whole blink (fixed; `tools/hostchecks/caret_hostcheck.py`).
3 in 136 hunt runs before, 0 in 144 after. The effects button did not
reproduce alone (0 in 48). `DebugConsole.spawn()` now waits for the client's first
present (`first_frame` in `gui windows --json`), so every tool that
spawns gets the stronger wait.

## The on-demand tools: what the first sweep found

`tools/runners/ondemand_sweep.py` exists because ~21 test tools are run by
neither `preflight.sh` nor `gui_regress.py`, so nothing notices when
one rots. Its first full run, on a freshly seeded disk, found nine
passing and eleven failing. The failures still open are listed here so
the next session inherits the triage rather than repeating it; the ones
that have since been fixed are gone from the list, with the commit that
fixed them named. **The counts in this section are a snapshot of that
run, not a current score** -- re-run the sweep before believing any of
it.

**THE 2026-10-01 SWEEP, the current picture.** All 91 tools: 83 in one
run before `/tmp` filled (ENOSPC; the runners give each tool a private
`TMPDIR` now, `tools/lib/private_tmp.py`), the rest re-run on their own.
Red, each with its own entry in this file: `tfs3_v1`, `fat32`,
`virtio_boot` (the PIO tunable), `files` (four checks, plus the View-menu
tick miss), `stdin` (`tosh exited on Ctrl-D`), `remote` (the two tray
checks), `init` (one `Before=` check) and `install` -- which needs `make
live-iso` for its default media (the sweep builds none; `--media disk`
is its own entry below). Skipped on their preconditions: `doom` and
`doom_sound` (no IWAD on the dev host), `live_boot`, `loopback`,
`hires`. Everything else passed, `sanitize` (UBSAN + KASAN) included.

**THE 2026-10-21 SWEEP, at 1f01512b: 89 pass, 30 fail, 6 skip** (`ondemand_sweep.py --logs`, alone on the host, on `disk.img` as `make iso` left it -- NOT a fresh image, so re-run a disk-touching red on one before believing it). Nothing below was fixed in that session:

- **Rot with the cause found.** `sum` (4 checks) and `fat32` (`a 185 KiB binary round-trips byte for byte`, 50376 bytes back) compare the disk's `/bin/hello`, `/bin/echo` and `ls` against the UNSTRIPPED `build/userland/utils/*.elf`, and `make iso` has staged stripped programs since 99c91a48 (`hello`: 195576 bytes built, 44264 staged); the reference should be `seed/sync/bin/<name>`. `midi_host` no longer compiles (`usnd_read`'s second argument changed type); `utext_host` (`utheme_current`) and `ugfx_text` (`uui_control_frame`) no longer link -- each hostcheck's source list is missing a file its code now needs. `install` needs `make live-iso`, as before. `sanitize` hits the sweep's 600 s cap (the same run takes ~11 min under `sanitize_run.py` alone), and **the cap kills the tool but not its guest**: its QEMU was left running for two hours, reparented to init.
- **Already filed, still red:** `disks` (its Check-progress entry), `font` (the `'g'` check), `kdebug` (the selected-thread read), `terminal` (21/23; `a page fills the window` saw 25 of 30 rows), `ansi` (9/10 now, `ESC[0A moved up exactly one row`), `files` (`View->Icons`), and under `sanitize` the KASAN `cwd_test`/`fd_test` and `chan_test` entries.
- **Not filed before, cause NOT established, 1 run in 1 each:** `fs_switch` (9 checks from `fsformat reports success` on), `tfs3_v1` (`truncate works and fsck is clean`), `multidisk` (the fs suite on `/mnt2` failed 1 of 45: `a committed transaction that cannot be applied stops the writes` logged `journal barrier failed` instead), `highmem` (1 of 1075 KTESTs on an 8 GiB guest; the log does not name it), `fileop` (`rm /ft/full` said `no such file or directory` before the non-empty check), `jobs` (`/jobs.txt` never written, and the control saw a stopped `spin_test` still listed), `usb` (`replugging the NIC does not leak frames`: 507698 free pages falling to 507694 over six unplugs; its hub entry is separate), `kdebug` and `kdebug_net` (both `bt` checks stop in `scheduler.c` rather than at the user frame), `browser_host` and `browser_host_js` (four pages `not loaded within 5 s`), `audio_hda` (chime lengths 93, 327, 420, 420, 420 ms against 420), `taskbar` (4 of 35: `combine=always` grouping and the shrinking buttons), `doc` (`doc ls renders the ls page`), `boot_entry` (`GRUB cleared the choice before booting it`, then the next plain reboot takes the text entry again: 3 runs in 3 on 2026-11-23, with the boot-loader record change and without its planting step) and `bootcfg` (`the boot line carries the word now`). The four filesystem tools ran back to back on one `disk.img`, which is the first thing to rule out.

**MOST OF THESE ARE HARNESS ROT, NOT OS BUGS** — and where that was
checked by hand it is said so. The recurring cause is one thing: a
command moved from a kernel builtin to a `/bin` program, and the tool
either still parses the ring-0 output or runs on an image that has no
`/bin` at all (a freshly formatted one).

- **Fixed since:** `tfs3_v1_test.py` (drove `dmesg`/`mv`/`cat` on an
  image it had just formatted, which therefore has no `/bin` -- it uses
  `rescue` now, 3857d83); `ls_test.py` (`no such directory: /tmp`, which
  the kernel creates at mount and a never-booted image has not got -- it
  stages the directory itself now, 9c3f5c0); `stdin_test.py`
  (`FileNotFoundError` -- it ATTACHES to a running guest, and the sweep
  was not starting one, 299583c). The underlying features were fine in
  all three cases. `console_shell_test.py` passes 33 of 33 as well,
  and nobody knows which commit fixed its one check.

- **`virtio_gpu_test.py` was the same shape, and the entry naming its
  failing check was wrong.** What failed was `the desktop is actually
  on screen`, not `the screen KEEPS updating` -- the tool required one
  colour to cover half the screen, which stopped being true of a
  working desktop when wallpapers landed (`aurora`'s dominant colour
  reaches 28%). It measures NON-BLACK coverage now and the driver was
  never at fault; 11 of 11 pass, with the `DISPLAY_CAP_NEEDS_FLUSH`
  positive control still reddening exactly that check (0.1% non-black).
  **The lesson is the mis-transcribed check name**: a triage entry that
  names the wrong assertion sends the next session at the wrong code.

- **`virtio_input_test.py` PASSES now — 16 of 16, measured 3 runs in 3
  on 2026-08-31** (369ce06), including the "a virtio keypress reaches
  the ring-3 desktop (Super opens Start)" check this entry was written
  about. **Nothing targeted it in between and no cause was ever
  established**, so this is a measurement rather than a fix: 3 clean
  runs is what a 1-in-5 flake produces about half the time. It is left
  here, narrowed, rather than deleted, because deleting it would claim a
  fix nobody made.

Reproduce: `make clean-disk && make iso && python3 tools/runners/ondemand_sweep.py --logs DIR`.

- **`ansi_cursor_test.py`** — 5 of 10 checks fail on the physical
  console (blank-column and cursor-up assertions), every run. Measured
  PRE-EXISTING against the pre-dynlink HEAD with `predates.py`
  (2026-08-28, both fail identically), so it is console/ANSI rot or
  harness rot, not the dynamic-userland change; cause not established.

Reproduce: `python3 tools/tests/sweep/ansi_cursor_test.py` (boots its own guest).
- [ ] **`glass_test`'s "frosted: the same edge is spread out" AND "wallpaper: a window beneath does not show through" FAIL EVERY RUN** (2026-12-23, 5 of 5 on the dev laptop, 2 of them at 089eed1e6; Start is not up in the picture; cause NOT established) -- details in test-flakes-details.md
- [ ] **`browser_test`'s "...with its Forward" LOSES THE ALT+RIGHT SENT RIGHT AFTER A RELAUNCH** (2026-12-25: 3 of 9 runs, and 1 of 8 on 7568422b3's browser; once on 2026-12-23; cause NOT established) -- details in test-flakes-details.md
- [ ] **`shadow_test`, `snap_test` AND `icons_test` FAIL EVERY RUN, 7, 1 AND 2 CHECKS** (2026-12-25, 2 of 2 runs, c31416249 among them; two are Notepad's tabs and toolbar under old offsets, the third the desktop's own menu -- likely the tests, NOT established) -- details in test-flakes-details.md
- [ ] **`desktop_drop_test`, `desktop_menu_test`, `desktop_shell_test` AND `deskshell_test` FAIL EVERY RUN, 1, 2, 1 AND 2 CHECKS** (2026-12-25 under KVM, on c5ed910c7 alone too; three are Notepad's old File menu, the rest NOT established) -- details in test-flakes-details.md
- [ ] **`dos16_hostcheck.py`'s "voodoo drawn on its own thread" RUNS OUT ITS 5 s ON A BUSY HOST** (2026-12-26: 3 of 1000 runs on 7846a3cc9, 16-40 side by side; 0 of 40 alone; cause NOT established) -- details in test-flakes-details.md
