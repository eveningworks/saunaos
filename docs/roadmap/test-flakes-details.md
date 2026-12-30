# test-flakes.md, the long form

Each entry of [test-flakes.md](test-flakes.md) longer than a line, in full, under a heading that is its
title -- the list stays one line an entry (`check_docs.py` caps it), the evidence lives here.
An entry deleted from the list (fixed, or its cause found) takes its block with it.

### THE `sched` KTEST "RT runs before every fair process: best priority, then FIFO order" FAILED 1 OF 5 RUNS ON QEMU 8.2

**THE `sched` KTEST "RT runs before every fair process: best priority, then FIFO order" FAILED 1 OF 5 RUNS ON QEMU 8.2.** 2026-12-28 at 37bdb0ace, `qemu_matrix.py`: `picks[1]`, expected 7, got 13. The 20-over-10 pick before it was right, so realtime was allowed to run at that moment; the pick between two FIFO slots of one priority was not the one woken first. 4 of 4 passed on 8.2 straight after, 6.2 and 7.2 passed once each, and no `ktest_run` in the local record failed it. Not a leftover realtime budget: the test before it resets its own. What slot 13 was is NOT known -- the test's fourth slot (the FIFO order wrong), its second (realtime refused by then), or a process outside it. The test prints its four slots and three picks when it fails, which tells these apart.

### FOUR GUI CHECKS FAILED ON THE XEON RUNNER ONLY

**FOUR GUI CHECKS FAILED ON THE XEON RUNNER ONLY: `start_menu_test`'s "a click on the groove pages toward it by one screen", `paint_test`'s "a corner handle scales it", `desktop_menu_test`'s "app popup: the File menu opened as a surface" (1 full run each) AND `live_wallpaper_test`'s "a killed client leaves the picture showing" (2 of 2 there)** (2026-12-02, `gui_regress.py --remote xeon --remote-jobs 12`: scroll 30 -> 14 against one page of rows; the handle dragged to 100,75 landed the box at 93,70). All green on the dev host the same hour; first failures in the local history. Input or redraw under load is the suspected cause, NOT established -- except `live_wallpaper_test`'s, which photographs the moment between the client's death and its restart, and a slow guest restarts it before the photograph lands: the WM reporting what it drew, as `anim_last` does for ghosts, is the likely fix.

### `animation_test`'s "glide pacing: the app's maximized frame is not held back by the glide" FAILS ON A SLOW GUEST

**`animation_test`'s "glide pacing: the app's maximized frame is not held back by the glide" FAILS ON A SLOW GUEST** (2026-12-02, the Xeon runner, `gui_regress.py --remote`: a Haswell E5-2690 v3 VM at 2.6 GHz, TCG): 4 of 5 runs there, alone and with 4-14 guests, against 0 of 3 on the dev host's 4.9 GHz cores. The app's maximized frame took ~300 ms with the taskbar glide against ~180 ms without -- about the glide's whole 150 ms, which is the starvation the check was written for (~180 against ~30 ms on the ASUS before the WM paced the glide). Whether the WM's pacing leaves the app too little of a slow single CPU, or the check's absolute 75 ms bound is wrong for a guest this slow, is NOT established. Six other tools red only there were the tests' waits, fixed with the WM's ghost record (`anims_started`, `anim_last`) and longer bounds.

### THE `tty` KTEST "dash runs a background job, foregrounds it, and survives Ctrl-C" FAILED 4 OF ~2,200 FULL `ktest_run`s

Each at an unrelated commit (`test_history.py`). Three as a STALL, no verdict within the run's limit and the test's name the last line: 2026-11-19 at 9ec7741f, 2026-11-22 at 96dd6494, 2026-11-24 at 2891ff8f+. The kernel side polls with a 12 s budget, so a stall past 120 s is not the test running long. Once, 2026-12-07 at b43bd8b1 (ring 3 only), as `expected 0, got 8` in `kernel/tty/tty_test.c` with `signal: pid N terminated by SIGHUP` just before. 440 clean runs since. Whether the stall and the exit code 8 are one fault is not known; cause NOT established (`retry: ktest_run: dash runs a background job, foregrounds it, and survives Ctrl-C`). Not the `dash` left spinning after a full `ktest`: that was libc's `kill()`, fixed 2026-12-16.

### THE `thread` KTEST "a ring-3 program can create, join and share with threads" FAILED 3 FULL `ktest_run`s

**THE `thread` KTEST "a ring-3 program can create, join and share with threads" FAILED 3 FULL `ktest_run`s** (2026-11-30 at 4675eb26, in a preflight whose NOGPL build was running beside the guests -- an experiment since reverted: `expected 0, got 2` at `kernel/proc/thread_test.c:42`, with `mm: pid N's fault at 0x9000000000 not served: PROT_NONE` just before; and 2026-12-03 at 8c2d7c6d, the same lines, in an ordinary preflight with nothing beside it, whose tree had passed preflight an hour before as a ring-3-only change). 16 of 16 `ktest thread` runs alone passed, 8 of them with 12 busy loops on the host. Cause NOT established; the second failure makes host load an unlikely one. **A lead from the second transcript**: the test's program died of a ring-3 STACK OVERFLOW -- a thread ran 0x140 bytes past its 64 KiB stack onto the guard page (`RSP=0x9000000ec0`, `RING-3 CRASH: Stack overflow` just after the PROT_NONE line); why its stack runs that deep only sometimes is not known (`retry: ktest_run: a ring-3 program can create, join and share with threads`). **Since 2026-12-06 the three `thread_test` KTESTs share ONE spawn** (`observed_run()`): a crash of it still fails only the exit-code test, and one spawn's exit code was read per `ktest_run` before as well, so the rate stays comparable. **Third, 2026-12-28** in a preflight at 37bdb0ace, no ring-3 crash in its log: the exit code is the number of failed checks, so two of 66 failed, and the report did not say which. It does since (`ktest_note()`, from `/tmp/thread_test.out`): the next sighting names them

### `[win_input]` "SYS_WAIT_READY times out, wakes early, and consumes nothing" FAILED 2 RUNS IN 11 UNDER `PROFILE=debug`, THREE GUESTS AT ONCE

**`[win_input]` "SYS_WAIT_READY times out, wakes early, and consumes nothing" FAILED 2 RUNS IN 11 UNDER `PROFILE=debug`, THREE GUESTS AT ONCE** (2026-11-22, `win_input_test.c`:300, the helper no longer running 400 ms after its spawn); 0 in 2 alone. Its check is time-based by design; load is the suspect, NOT established.

### `audio_test.py --card hda` FAILS A TIMING CHECK NOW AND THEN, A DIFFERENT ONE EACH TIME

**`audio_test.py --card hda` FAILED 2 RUNS IN 5 on 2026-11-02, a different check each time** (`...at 1 kHz, so soundd and the resampler ran on top of it` measured 895.3 Hz, during a `make -j16` on the host; then `...and it is A440` and `...every sample came out exactly ONCE` on an idle host), and on 2026-11-17 `...for its whole length` at 1.20 s of tone (1 run in 2; 1.25 s passes), then that and `...each chime came out whole` (387 ms) beside three other sound guests, 48 of 48 alone after (the fourth chime 407 ms), against 0 in 3 at HEAD 4f979f0f run alternately -- the tools/ reorg changed only paths, so the cause is not established and the rate is small-sample.

### `tracefollow_test`'s `FOLLOWED: the spawned grandchild's open() is in the ring` FAILED ON THE DEVELOPMENT LAPTOP, 1 PREFLIGHT IN 3 (2026-12-21)

**`tracefollow_test`'s `FOLLOWED: the spawned grandchild's open() is in the ring` FAILED ON THE DEVELOPMENT LAPTOP, 1 PREFLIGHT IN 3 (2026-12-21)**, at 7d167df7b on a Ryzen 9 5900HX (CachyOS, QEMU 11.2.0, the performance profile); the next two preflights there passed, and none on the dev host has failed it. The other ten checks passed in the same run: the ring numbered 0..27 with no gap, so nothing was dropped -- the spawned grandchild's `open()` (pid 8641, `nth_ret()`'s spawn return) was never written. The FORKED child, which joins the trace through `strace_fork(parent_pml4, child_pml4)`, was traced; the spawned one joins through `strace_claim()`, which names the parent by `vmm_current_pml4()` (CR3) inside the parent's own spawn. Checked and NOT the cause: the loader does not switch CR3 while it builds the image, and CR3 comes back after a disk wait. Cause NOT established.

### `sleep_test`'s deadline checks FAIL NOW AND THEN under TCG WHERE THE HOST'S IDLE STATES CANNOT BE HELD

**`sleep_test`'s deadline checks FAIL NOW AND THEN under TCG WHERE THE HOST'S IDLE STATES CANNOT BE HELD** (a Claude Code cloud container: no `/dev/cpu_dma_latency`): `a 16ms sleep ends on its deadline` (median 542 us late), once `a 200ms sleep is not wildly long`. 2026-10-23 in a cloud container: 7 in 23 runs at one change, 3 in 22 at its parent. **On the HP Z1 G8 the cause was the HOST: QEMU wakes from a deep C-state (C3 declares 1048 us), so a long guest sleep came back ~550 us late -- 8 runs in 11 red, 0 in 7 with C2/C3 held off (2026-10-27); `usertest_run.py` and `ktest_run.py` now hold them (`tools/bench/host_latency.py`).** Whether the same explains the cloud container is NOT established; the tool prints `host idle states NOT held` there. **2026-11-26 on the HP Z1 G8: `a 1ms sleep ends on its deadline` red once (median 541 us, worst 8397 us) in the post-commit preflight of ea2d1765, green alone 2 of 2 straight after -- the first sighting of the 1 ms check.** **2026-12-01 on the HP Z1 G8: `a 3ms sleep ends on its deadline` red once (median 606 us, worst 2522 us) inside `init_test.py`, whose run does not hold the host's idle states -- the first sighting of the 3 ms check; the code under change was init's, which the check does not reach.**

### UNDER KASAN, `cwd_test`'s KTEST TIMES OUT (`FAIL: exited`) AND `libc_test` HANGS

**UNDER KASAN, `cwd_test`'s KTEST TIMES OUT (`FAIL: exited`) AND `libc_test` HANGS** (`no exit code`), while the plain build passes both. Measured 2026-10-02 by `predates.py` running `tools/tests/sweep/sanitize_run.py --kasan` at b834bb56 and on the tree after it: both failures on both sides, so PRE-EXISTING. KASAN slows everything several-fold, so a timeout tuned for the plain build is the obvious suspect for `cwd_test`; a real hang is not ruled out for `libc_test`. Cause NOT established **2026-10-21 at 1f01512b (`sanitize_run.py`, UBSAN + KASAN): `cwd_test` again, and `fd_test`'s `dup, dup2 and inheritance, in a real process` the same way (`FAIL: exited`, `kernel/proc/fd_test.c:33`); `libc_test` passed; 0 sanitizer sites reported.** **2026-11-29 (`PROFILE=debug`, four full `ktest_run` guests at once): `cwd_test` 4 of 4; alone it passed in 4.0 s of its 6 s.**

### `filemanager_test`'s "a desktop icon dragged into a pane moves the file there" FAILS EVERY RUN, AND THE DRAG WORKS

2026-12-30, `tools/tests/sweep/filemanager_test.py`, 3 of 3 runs, 172 other checks passing: the row dragged OUT lands on the desktop, and its icon dragged back into the right pane leaves the file on the desktop. The same drag by a script of its own, one window and a file made with `touch`, moved the file 2 of 2 ("Moved dragme.txt to dst"). What differs in the tool is the window, just dragged to the left edge and back, and the icon, dropped there a moment before; which of them matters is NOT established. Next: a screenshot taken while the button is still down.

### `live_boot_test.py`'s FIRST PHASE GETS EMPTY ANSWERS TO ITS FIRST CONSOLE COMMANDS

`tools/tests/sweep/live_boot_test.py`'s first phase fails its console-driven checks -- `sh df` and `sh ls` come back EMPTY while a later, slower `sh run libc_test` in the same session succeeds, so it is the harness's first commands after boot, not the mount. Measured 2026-08-27: **3 runs in 3** failing the same 4 checks, and 1 run in 1 failing them at HEAD (8babbd8) with the day's work stashed, against 1 run that passed all 7 earlier the same day. PRE-EXISTING. Cause never established; the second phase (the mount policy, added the same day) reads the serial log instead of driving the console and passed 3 in 3 alongside every one of these failures

### UNDER `gui_regress.py --kvm`, `desktop_entries_test` AND `fm_progress_test` FAIL EVERY RUN: THEIR FIXTURES ARE SIZED FOR TCG'S SPEED

**UNDER `gui_regress.py --kvm`, `desktop_entries_test` AND `fm_progress_test` FAIL EVERY RUN: THEIR FIXTURES ARE SIZED FOR TCG'S SPEED** (2026-11-25, 3 runs in 3 at 9640fcea and after, the tree before stage C included; both pass under TCG). `desktop_entries_test` needs its 200-entry reload to read for over its 80 ms threshold, and under KVM no read is logged at all ("reads []"); `fm_progress_test` must pause a copy of 24 videos mid-way and the copy finishes first ("raise COPIES", which the 2026-11-16 fix already doubled). A test acting DURING a job races the host: the fix is a pace the test sets, not a bigger fixture. `--kvm` is the fast way to run the suite, so it reads two reds that are not.

### `w16probe.exe` DOES NOT FINISH ON THE 3.11 REFERENCE VM

**`w16probe.exe` DOES NOT FINISH ON THE 3.11 REFERENCE VM** (2026-11-02): HEAD's probe leaves Windows busy, the hourglass up, its INI unwritten; a probe stopped right after its memory DC exits cleanly. The probe makes windows without `InitApp`, which real 3.1 needs for a message queue -- with `InitApp` added, Windows itself fell back to DOS. Its expected answers for the WinTutor checks come from the pixel comparisons and 3.1's documentation instead.

### `frame_balance.py` FAILS: THE FIRST CYCLE OF EVERY SCENARIO KEEPS FRAMES (62 for fork, 92 for a GUI exit on 2026-12-30), AND EVERY LATER ONE BALANCES TO +0

2026-11-02, when the tool first entered the sweep: control -21, fork -20, GUI exit -19, and -4, -36, -19 at 4f979f0f. 2026-12-30: the control scenario moved the count by +101, the first fork cycle kept 62 frames and the first GUI exit 92; cycles 2 and 3 of each, and all three GUI kills, balanced to 0. A leak would cost every cycle, so this looks like memory allocated once (caches, the heap's growth) that the tool should discount. NOT established.

### `installer_test.py`'s `a USB stick is mounted under /media in the live session` FAILED 1 RUN IN 10

**`installer_test.py`'s `a USB stick is mounted under /media in the live session` FAILED 1 RUN IN 10** (2026-11-24 at 840f45b6+): the stick was mounted (`fs: fat32 mounted at /media/INSTSTICK on usb0p1` at 0.55 s), yet all 15 `ls /media/INSTSTICK` reads over 30 s came back EMPTY -- neither the listing nor an error -- so the debug console's reply is suspect rather than the mount. Cause NOT established; failure bundle `20261124-132819-installer_test`.

### IN A CLAUDE CODE CLOUD CONTAINER FIVE CHECKS FAIL THAT THE DEV BOX PASSES

Ubuntu 24.04, no KVM, measured 2026-10-23; none has been red on the dev box, so each is about the container until shown otherwise. Causes NOT established beyond what is said.

- `browser_test.py` stops in its own setup: `openssl x509 -req ... -not_before` exits 1 on OpenSSL 3.0; the option is newer (3.4).
- `fm_bigdir_test.py`: `mkfiles /home/user/big 600` answers nothing over the debug console, 3 of 3; 600 creates outrunning the console's wait is the suspect.
- `usb_test.py`'s NETD phase: no lease for its three cards on `10.0.5.0/24`, 2 of 2.
- `sleep_test`'s deadline checks, 7 in 23 runs: no `/dev/cpu_dma_latency` there, so the host's idle states cannot be held off.
- KTESTs `a transmit ring that never drains is given up on, interrupts off` and `a ring-3 process blocks in SYS_WAIT_EVENT and is woken`, 2 full runs in 7.

### `tools/tests/sweep/install_test.py` fails every check of its `disk` medium, and it LEAKS the guests it starts

**`tools/tests/sweep/install_test.py` fails every check of its `disk` medium, and it LEAKS the guests it starts** -- measured 2026-09-01, 4 runs in 4 on the working tree and 2 in 2 at HEAD (214d29e) via `predates.py`, so PRE-EXISTING. The first failing check is `the blank target is a disk the system did not boot from`, which is an `lsblk` assertion made BEFORE the installer runs -- so nothing the install writes is implicated. The same guest reproduced BY HAND (`vm.py --disk <blank target> --virtio-disk <copy of disk.img>`) prints exactly what that check wants: `ata0 512.0M disk` and `virtio0p3 ... ROOT yes`. So the tool is not seeing its own guest. **Separately and certainly**: it leaves its QEMU running after a run, and the next run then dies on `Failed to get "write" lock ... system.img`, which contaminated two `predates.py` measurements before it was noticed -- `ps -eo pid,args | grep saunaos-install-test` and kill by PID between runs. Cause of the first failure NOT established; the leak is. The GPT write path itself is covered by `kernel/drivers/partition_test.c`'s KTESTs and by `tools/tests/sweep/partition_test.py` (24 checks, MBR written and read back), both green

### `remote_test.py`: A TELNET SESSION SOMETIMES SAYS NOTHING, 3 RUNS IN 16

2026-12-23, eight runs across 660872c56 and the TFTP, DHCP and download fixes on top of it, which reach no telnet code: `remote: no '__done0__' line within 15.0s`, `got: b''`. Every later telnet command in the same run answered. The test waits for init to call the service `running`, which is before its first connection has been served. Cause NOT established. Eight more runs the same day, with `remote.py`'s root pushes, two red: in one the bare socket of the `exit now` and `exit 3` checks read `b''` for its whole wait, with no `remote.py` in it, and the next connection answered; in the other the plain `sync` of "a sync without --delete deletes nothing" ended nonzero with the files right, its stderr not printed then (it is now), so that one may be something else. In a loop on one guest: 25 syncs each with the old and the new `remote.py` and 60 bare connections, none silent. 2026-12-27: 15,378 sessions on six guests, a third of them closed by RST, and 10 runs of the test, five at a time: none silent. One of those ten was red for another reason, now fixed: `tftpd` acknowledged a file's last block before the file had its name, so the next command could miss it (48 of 450 puts; 0 of 454 since)

### `dos16_hostcheck.py`'s "voodoo drawn on its own thread" RUNS OUT ITS 5 s ON A BUSY HOST

**`dos16_hostcheck.py`'s "voodoo drawn on its own thread" RUNS OUT ITS 5 s ON A BUSY HOST.** 2026-12-26: voodoo.com with `--3d-thread` ends its 5 emulated seconds still running, 99% idle, one frame and no triangles drawn, its first line alone on the screen. PRE-EXISTING: under the check's ASan build, 3 of 1000 runs on 7846a3cc9 and 1 of 1000 with the far-transfer change, 16 or 40 runs at a time on 16 threads; 0 of 40 alone on either. Red once in the whole check, run beside `cpu16_hostcheck.py`. The CPU's thread waiting for the render thread by emulated time, which passes idle however late the host runs that thread, would explain it; not established. Repro: `dos16_check run voodoo.com --manager nodpmi --3d voodoo --3d-thread`, many side by side.

### `w16_gui_test`: ONE OF THREE CHECKS THAT CLICK OR TYPE FAILS IN ABOUT 1 RUN IN 30

By `test_history.py`, in 605 recorded runs to 2026-12-30: "OK saves D:'s Type and Label" 22 (last 2026-12-17), "Open the trace opens it in Log Viewer" 6 (last 2026-12-27, that time a title read too early, fixed), "Delta > Shorten deletes two titles" 6 (last 2026-12-27). In each a click or a key went nowhere: the Options window stayed open under its own OK, no window opened, the menu's Down and Enter chose nothing. Three faults of that shape have been fixed since: a command the debug console dropped unsaid (6993fdef6), a guest stopped behind its host's disk flush (066fb9f69), and keys that overtook a click (1f3a50db2). Whether they were THESE is not shown. The menu check now waits for the lit row before Enter, so a lost Down names itself.

### `desktop_entries_test`'S "NO FRAME WAS SLOW IN 'desktop_entries'" FAILED 4 TIMES IN ~280 RUNS

2026-11-14 at d9369aa9, twice, and 2026-11-18 at 844fe308: one 100 ms frame, 87 ms of it in the WM's `desktop_entries` phase, with no disk, lock or CPU wait. 2026-12-30 beside about a dozen other guests: 80 ms, 45 of them in that phase, the same three waits at 0 and no filesystem call. In between 147 runs passed. Cause NOT established; the frame's own work under a slow TCG guest is the suspect, and what the phase does in those 45 ms is not reported.

### `multidisk_test`'s "the journal's post-commit KTEST RAN here, and passed" FAILS EVERY RUN

`tools/tests/sweep/multidisk_test.py` boots with a second TFS3 volume, the one guest where the `[fs]` KTEST "a committed transaction that cannot be applied stops the writes" does not skip. It logs `tfs3: journal barrier failed -- transaction abandoned, targets untouched`: the failure landed on the barrier BEFORE the commit point, where the test arms `fault_fail_block_flushes(1, 1)` for the one after it. So the flush it counts to is no longer the second of that commit -- another flush came first, or the first barrier is skipped -- and which is NOT established. 2026-12-30: 41 passed, 7 failed in the `fs` suite there, against none on one disk; the other six have not been read, and may follow from the volume the first left in another state than it expects. The path itself is therefore untested today.

### `vnc_test` FAILS ONE OF ITS TWO CLIPBOARD CHECKS EVERY RUN

2026-12-30, seven runs, 62 of 63 checks each: "pasted in the Terminal, it is UTF-8 on this machine" 5 times, "a viewer's copy reaches the other viewer, as Latin-1" twice; three of the runs on 8ed8fbeca, so not that day's change. In the first the shell's history ends in a line `V`: Ctrl+Shift+V sent as separate key events arrived as a typed V, so nothing was pasted. In the second the other viewer heard nothing for 10 s. Whether a person's paste over remote desktop fails the same way has NOT been tried.

### `rename_migrate_test` AND `oom_test` WERE RED ON 2026-12-30 AND HAVE NOT BEEN READ

In the first on-demand sweep since October, beside other guests, so a red here may be load.

- `rename_migrate_test`: "the kernel moved all three, the log's rotation too": `toyos.log.1` was still there under its old name.
- `oom_test`: a different line missing each time (`oom: out of memory`, then the victim's `holding`).
