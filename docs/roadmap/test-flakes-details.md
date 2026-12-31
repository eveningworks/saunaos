# test-flakes.md, the long form

Each entry of [test-flakes.md](test-flakes.md) longer than a line, in full, under a heading that is its
title -- the list stays one line an entry (`check_docs.py` caps it), the evidence lives here.
An entry deleted from the list (fixed, or its cause found) takes its block with it.

### UNDER `gui_regress.py --kvm`, `desktop_entries_test` AND `fm_progress_test` FAIL EVERY RUN: THEIR FIXTURES ARE SIZED FOR TCG'S SPEED

**UNDER `gui_regress.py --kvm`, `desktop_entries_test` AND `fm_progress_test` FAIL EVERY RUN: THEIR FIXTURES ARE SIZED FOR TCG'S SPEED** (2026-11-25, 3 runs in 3 at 9640fcea and after, the tree before stage C included; both pass under TCG). `desktop_entries_test` needs its 200-entry reload to read for over its 80 ms threshold, and under KVM no read is logged at all ("reads []"); `fm_progress_test` must pause a copy of 24 videos mid-way and the copy finishes first ("raise COPIES", which the 2026-11-16 fix already doubled). A test acting DURING a job races the host: the fix is a pace the test sets, not a bigger fixture. `--kvm` is the fast way to run the suite, so it reads two reds that are not.

### `w16probe.exe` DOES NOT FINISH ON THE 3.11 REFERENCE VM

**`w16probe.exe` DOES NOT FINISH ON THE 3.11 REFERENCE VM** (2026-11-02): HEAD's probe leaves Windows busy, the hourglass up, its INI unwritten; a probe stopped right after its memory DC exits cleanly. The probe makes windows without `InitApp`, which real 3.1 needs for a message queue -- with `InitApp` added, Windows itself fell back to DOS. Its expected answers for the WinTutor checks come from the pixel comparisons and 3.1's documentation instead.

### IN A CLAUDE CODE CLOUD CONTAINER FIVE CHECKS FAIL THAT THE DEV BOX PASSES

Ubuntu 24.04, no KVM, measured 2026-10-23; none has been red on the dev box, so each is about the container until shown otherwise. Causes NOT established beyond what is said.

- `browser_test.py` stops in its own setup: `openssl x509 -req ... -not_before` exits 1 on OpenSSL 3.0; the option is newer (3.4).
- `fm_bigdir_test.py`: `mkfiles /home/user/big 600` answers nothing over the debug console, 3 of 3; 600 creates outrunning the console's wait is the suspect.
- `usb_test.py`'s NETD phase: no lease for its three cards on `10.0.5.0/24`, 2 of 2.
- `sleep_test`'s deadline checks, 7 in 23 runs: no `/dev/cpu_dma_latency` there, so the host's idle states cannot be held off.
- KTESTs `a transmit ring that never drains is given up on, interrupts off` and `a ring-3 process blocks in SYS_WAIT_EVENT and is woken`, 2 full runs in 7.

### THE `tty` KTEST "dash runs a background job, foregrounds it, and survives Ctrl-C" FAILED TWICE WITH EXIT CODE 8

Code 8 is `jobs` not listing `[1]` after `spin_test 900000 &` gave the prompt back (`userland/tests/dashjobs_test.c`). 2026-12-07 at b43bd8b1, in a preflight, with nothing else red. 2026-12-31 at 7c6ba9d1 under `PROFILE=debug`, 1 run in 57 with three guests at once, in a 256 MiB guest where seven other tests failed for want of memory or time; 9 of 9 debug runs with 1 GiB passed. Cause NOT established; whether the job had already ended or the reply was not read is what the next sighting should show.

**Corrected 2026-12-31 from the saved logs**: two of the "stalls" written here before (2026-11-19, 11-22) were finished runs on a DAMAGED VOLUME, as was one on 2026-11-27: the same nine tests failed in each, and they belong to "A KILLED, HUNG BOOT LEFT `disk.img`..." in `docs/roadmap/bugs-details.md`. One stall is left, 2026-11-24 at 2891ff8f+: no verdict in 120 s, this test's name the last line, not seen since. Not the `dash` left spinning after a full `ktest`: that was libc's `kill()`, fixed 2026-12-16.

### THE `thread` KTEST "a ring-3 program can create, join and share with threads" FAILED 3 FULL `ktest_run`s

**THE `thread` KTEST "a ring-3 program can create, join and share with threads" FAILED 3 FULL `ktest_run`s** (2026-11-30 at 4675eb26, in a preflight whose NOGPL build was running beside the guests -- an experiment since reverted: `expected 0, got 2` at `kernel/proc/thread_test.c:42`, with `mm: pid N's fault at 0x9000000000 not served: PROT_NONE` just before; and 2026-12-03 at 8c2d7c6d, the same lines, in an ordinary preflight with nothing beside it, whose tree had passed preflight an hour before as a ring-3-only change). 16 of 16 `ktest thread` runs alone passed, 8 of them with 12 busy loops on the host. Cause NOT established; the second failure makes host load an unlikely one. **A lead from the second transcript**: the test's program died of a ring-3 STACK OVERFLOW -- a thread ran 0x140 bytes past its 64 KiB stack onto the guard page (`RSP=0x9000000ec0`, `RING-3 CRASH: Stack overflow` just after the PROT_NONE line); why its stack runs that deep only sometimes is not known (`retry: ktest_run: a ring-3 program can create, join and share with threads`). **Since 2026-12-06 the three `thread_test` KTESTs share ONE spawn** (`observed_run()`): a crash of it still fails only the exit-code test, and one spawn's exit code was read per `ktest_run` before as well, so the rate stays comparable. **Third, 2026-12-28** in a preflight at 37bdb0ace, no ring-3 crash in its log: the exit code is the number of failed checks, so two of 66 failed, and the report did not say which. It does since (`ktest_note()`, from `/tmp/thread_test.out`): the next sighting names them

### `remote_test.py`: A TELNET SESSION SOMETIMES SAYS NOTHING, 3 RUNS IN 16

2026-12-23, eight runs across 660872c56 and the TFTP, DHCP and download fixes on top of it, which reach no telnet code: `remote: no '__done0__' line within 15.0s`, `got: b''`. Every later telnet command in the same run answered. The test waits for init to call the service `running`, which is before its first connection has been served. Cause NOT established. Eight more runs the same day, with `remote.py`'s root pushes, two red: in one the bare socket of the `exit now` and `exit 3` checks read `b''` for its whole wait, with no `remote.py` in it, and the next connection answered; in the other the plain `sync` of "a sync without --delete deletes nothing" ended nonzero with the files right, its stderr not printed then (it is now), so that one may be something else. In a loop on one guest: 25 syncs each with the old and the new `remote.py` and 60 bare connections, none silent. 2026-12-27: 15,378 sessions on six guests, a third of them closed by RST, and 10 runs of the test, five at a time: none silent. One of those ten was red for another reason, now fixed: `tftpd` acknowledged a file's last block before the file had its name, so the next command could miss it (48 of 450 puts; 0 of 454 since)

### `audio_test.py --card hda` FAILS A TIMING CHECK NOW AND THEN, A DIFFERENT ONE EACH TIME

**`audio_test.py --card hda` FAILED 2 RUNS IN 5 on 2026-11-02, a different check each time** (`...at 1 kHz, so soundd and the resampler ran on top of it` measured 895.3 Hz, during a `make -j16` on the host; then `...and it is A440` and `...every sample came out exactly ONCE` on an idle host), and on 2026-11-17 `...for its whole length` at 1.20 s of tone (1 run in 2; 1.25 s passes), then that and `...each chime came out whole` (387 ms) beside three other sound guests, 48 of 48 alone after (the fourth chime 407 ms), against 0 in 3 at HEAD 4f979f0f run alternately -- the tools/ reorg changed only paths, so the cause is not established and the rate is small-sample.

### `sleep_test`'s deadline checks FAIL NOW AND THEN under TCG WHERE THE HOST'S IDLE STATES CANNOT BE HELD

**`sleep_test`'s deadline checks FAIL NOW AND THEN under TCG WHERE THE HOST'S IDLE STATES CANNOT BE HELD** (a Claude Code cloud container: no `/dev/cpu_dma_latency`): `a 16ms sleep ends on its deadline` (median 542 us late), once `a 200ms sleep is not wildly long`. 2026-10-23 in a cloud container: 7 in 23 runs at one change, 3 in 22 at its parent. **On the HP Z1 G8 the cause was the HOST: QEMU wakes from a deep C-state (C3 declares 1048 us), so a long guest sleep came back ~550 us late -- 8 runs in 11 red, 0 in 7 with C2/C3 held off (2026-10-27); `usertest_run.py` and `ktest_run.py` now hold them (`tools/bench/host_latency.py`).** Whether the same explains the cloud container is NOT established; the tool prints `host idle states NOT held` there. **2026-11-26 on the HP Z1 G8: `a 1ms sleep ends on its deadline` red once (median 541 us, worst 8397 us) in the post-commit preflight of ea2d1765, green alone 2 of 2 straight after -- the first sighting of the 1 ms check.** **2026-12-01 on the HP Z1 G8: `a 3ms sleep ends on its deadline` red once (median 606 us, worst 2522 us) inside `init_test.py`, whose run does not hold the host's idle states -- the first sighting of the 3 ms check; the code under change was init's, which the check does not reach.** **2026-12-30 on the HP Z1 G8: `a 16ms sleep ends on its deadline` red once (median 507 us, worst 1079 us) in a preflight at 40491f01; 32 runs since passed.**

### `installer_test.py`'s `a USB stick is mounted under /media in the live session` FAILED 1 RUN IN 10

**`installer_test.py`'s `a USB stick is mounted under /media in the live session` FAILED 1 RUN IN 10** (2026-11-24 at 840f45b6+): the stick was mounted (`fs: fat32 mounted at /media/INSTSTICK on usb0p1` at 0.55 s), yet all 15 `ls /media/INSTSTICK` reads over 30 s came back EMPTY -- neither the listing nor an error -- so the debug console's reply is suspect rather than the mount. Cause NOT established; failure bundle `20261124-132819-installer_test`.

### `desktop_entries_test`'S "NO FRAME WAS SLOW IN 'desktop_entries'" FAILED 4 TIMES IN ~280 RUNS

Two shapes, by the log line each run saved. **Waiting for the CPU**: 2026-11-14 at d9369aa9, twice, frames of 2593 and 3174 ms, 1774 and 2360 ms of them waiting for the CPU. **The phase's own work**: 2026-11-18 at 844fe308, a 100 ms frame, 87 ms in `desktop_entries`; 2026-12-30 beside about a dozen other guests, 80 ms, 45 of them there -- both with no disk, lock or CPU wait. In between 147 runs passed. Cause NOT established; a slow TCG guest is the suspect, and what the phase does in those 45 ms is not reported.

### `w16_gui_test`: ONE OF THREE CHECKS THAT CLICK OR TYPE FAILS IN ABOUT 1 RUN IN 30

By `test_history.py`, in 605 recorded runs to 2026-12-30: "OK saves D:'s Type and Label" 22 (last 2026-12-17), "Open the trace opens it in Log Viewer" 6 (last 2026-12-27, that time a title read too early, fixed), "Delta > Shorten deletes two titles" 6 (last 2026-12-27). In each a click or a key went nowhere: the Options window stayed open under its own OK, no window opened, the menu's Down and Enter chose nothing. Three faults of that shape have been fixed since: a command the debug console dropped unsaid (6993fdef6), a guest stopped behind its host's disk flush (066fb9f69), and keys that overtook a click (1f3a50db2). Whether they were THESE is not shown. The menu check now waits for the lit row before Enter, so a lost Down names itself.

### `dos16_hostcheck.py`'s "voodoo drawn on its own thread" RUNS OUT ITS 5 s ON A BUSY HOST

**`dos16_hostcheck.py`'s "voodoo drawn on its own thread" RUNS OUT ITS 5 s ON A BUSY HOST.** 2026-12-26: voodoo.com with `--3d-thread` ends its 5 emulated seconds still running, 99% idle, one frame and no triangles drawn, its first line alone on the screen. PRE-EXISTING: under the check's ASan build, 3 of 1000 runs on 7846a3cc9 and 1 of 1000 with the far-transfer change, 16 or 40 runs at a time on 16 threads; 0 of 40 alone on either. Red once in the whole check, run beside `cpu16_hostcheck.py`. The CPU's thread waiting for the render thread by emulated time, which passes idle however late the host runs that thread, would explain it; not established. Repro: `dos16_check run voodoo.com --manager nodpmi --3d voodoo --3d-thread`, many side by side.

### ON THE XEON RUNNER FOUR GUI CHECKS FAIL THAT THE DEV HOST PASSES

2026-12-02, `gui_regress.py --remote xeon`: a Haswell E5-2690 v3 VM at 2.6 GHz, TCG, against the dev host's 4.9 GHz cores. The runner has not been used since that day.

- `animation_test`'s "glide pacing: the app's maximized frame is not held back by the glide": 11 failures there, alone and with 4-14 guests; on the dev host twice, both 2026-11-14 under load. The app's maximized frame took ~300 ms with the taskbar glide against ~180 ms without -- about the glide's whole 150 ms, the starvation the check was written for. Whether the WM's pacing leaves the app too little of a slow CPU, or the check's 75 ms bound is wrong for one, is NOT established. Repro, from the mirror `gui_remote.py` keeps there after any `--remote` run: `ssh xeon 'cd saunaos-runner && python3 tools/runners/gui_regress.py --remote none -k anim --disk ../saunaos-runner-work/fresh.img -j 1'`. Next: a trace of the glide's frames against the app's run time on that guest.
- `start_menu_test`'s "a click on the groove pages toward it by one screen", once: scroll 30 -> 14 against one page of rows. 0 in 125 on the dev host since.
- `paint_test`'s "a corner handle scales it", once: the handle dragged to 100,75 landed the box at 93,70.
- `desktop_menu_test`'s "app popup: the File menu opened as a surface", once. Its eleven failures on the dev host on 2026-12-25 and 12-26 were Notepad's redesign, fixed in 9bb5308cc.

For the last three, input or redraw under load is suspected, NOT established.

### `live_wallpaper_test`'S "a killed client leaves the picture showing" PHOTOGRAPHS A MOMENT THE GUEST CAN MISS

The check photographs the desktop between the client's death and its restart, and a slow guest restarts it before the photograph lands. Six failures on the Xeon runner on 2026-12-02, and three on the dev host (2026-10-24, twice 2026-11-14), so it is not the Xeon's alone; 69 runs since passed. The likely fix is the test's: the WM reporting what it drew, as `anim_last` does for ghosts.

### THE `sched` KTEST "RT runs before every fair process: best priority, then FIFO order" FAILED 1 OF 5 RUNS ON QEMU 8.2

**THE `sched` KTEST "RT runs before every fair process: best priority, then FIFO order" FAILED 1 OF 5 RUNS ON QEMU 8.2.** 2026-12-28 at 37bdb0ace, `qemu_matrix.py`: `picks[1]`, expected 7, got 13. The 20-over-10 pick before it was right, so realtime was allowed to run at that moment; the pick between two FIFO slots of one priority was not the one woken first. 4 of 4 passed on 8.2 straight after, 6.2 and 7.2 passed once each, and no `ktest_run` in the local record failed it. Not a leftover realtime budget: the test before it resets its own. What slot 13 was is NOT known -- the test's fourth slot (the FIFO order wrong), its second (realtime refused by then), or a process outside it. The test prints its four slots and three picks when it fails, which tells these apart.

### `tracefollow_test`'s `FOLLOWED: the spawned grandchild's open() is in the ring` FAILED ON THE DEVELOPMENT LAPTOP, 1 PREFLIGHT IN 3 (2026-12-21)

**`tracefollow_test`'s `FOLLOWED: the spawned grandchild's open() is in the ring` FAILED ON THE DEVELOPMENT LAPTOP, 1 PREFLIGHT IN 3 (2026-12-21)**, at 7d167df7b on a Ryzen 9 5900HX (CachyOS, QEMU 11.2.0, the performance profile); the next two preflights there passed, and none on the dev host has failed it. The other ten checks passed in the same run: the ring numbered 0..27 with no gap, so nothing was dropped -- the spawned grandchild's `open()` (pid 8641, `nth_ret()`'s spawn return) was never written. The FORKED child, which joins the trace through `strace_fork(parent_pml4, child_pml4)`, was traced; the spawned one joins through `strace_claim()`, which names the parent by `vmm_current_pml4()` (CR3) inside the parent's own spawn. Checked and NOT the cause: the loader does not switch CR3 while it builds the image, and CR3 comes back after a disk wait. Cause NOT established.
