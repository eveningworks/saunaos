# Bugs

Defects that are **found but not fixed**: something here behaves
wrongly. Split out of `docs/roadmap/roadmap.md` so that "what is broken" and
"what is not built yet" stop sharing a list -- they are different
questions, they are triaged differently, and a bug carries facts a
roadmap item does not.

**What belongs here:** something misbehaves -- a wrong result, a crash,
lost data, a control that does not respond -- even when only a test has
seen it. **What does not:** a TEST going red with the cause unknown,
which is `docs/roadmap/test-flakes.md` (split out 2026-11-28) until a cause is
found and it is the OS's; and a capability that does not exist yet, a
design limitation, or a refactor someone wants. Those stay in `docs/roadmap/roadmap.md` under "Known limitations
and papercuts". The test is "is something broken?", not "would I like
this to be better?".

**A fixed bug is DELETED from here, not struck through.** That is the
opposite of the roadmap's rule and deliberate: a roadmap shows
progress, so a struck-through line earns its space, while a bug list is
only useful as a list of what is still wrong. `git log` is the record
of what was fixed -- point at the commit that fixed it if it needs
remembering.

**A pointer older than 2026-11-28 that sends a TEST failure here** may
mean `docs/roadmap/test-flakes.md`: 114 entries moved there that day.

**One line each, at most 300 characters** (`check_docs.py` refuses more): a bold
headline, the date and rate, and `-- details in bugs-details.md`. **The repro and
evidence live in [bugs-details.md](bugs-details.md) under a `###` heading that is the
bold title** (older entries point at `docs/roadmap/roadmap-details.md` instead); a
deleted entry takes its block with it, or the heading check fails. Same split the roadmap already uses, for
the same reason -- an index nobody can scan is an index nobody reads.

**Say the RATE for anything intermittent.** "5 boots in 9" is a
measurement; "sometimes" is a shrug, and the difference decides whether
a change made it better. And **say plainly when a cause was never
established** rather than implying one -- a plausible story that fits
the symptoms is not a diagnosis.

**PRE-EXISTING means MEASURED against an earlier commit,** not assumed.
`git stash push -u`, rebuild, and count before blaming your own change;
it has exonerated one this session and convicted another.


- [ ] **IN SPACE QUEST IV THE MOUSE POINTER IS PARTLY MISSING WHILE IT MOVES** (reported by the maintainer 2026-12-27, the Wait and the walk pointers; not reproduced yet, cause NOT established) -- details in bugs-details.md
- [ ] **RESTART ALL CAN LEAVE AN APP ON ITS OLD VERSION: IT IS ASKED TO CLOSE BEFORE ITS WINDOW IS BACK** (2026-12-25, 1 `updates_test` run in 3, under load) -- details in bugs-details.md
- [ ] **A RESTARTED fontd IS NOT NOTICED BY PROGRAMS ALREADY RUNNING, THE COMPOSITOR INCLUDED** (2026-12-25, every time) -- details in bugs-details.md
- [ ] **THE DEBUG CONSOLE'S `spawn` CAN HANG THE MACHINE WHILE PROCESSES QUEUE ON THE ROOT MOUNT'S LOCK** (2026-11-30, once in three such loads, KVM four vCPUs, the lock-free path off) -- details in bugs-details.md
- [ ] **A PROGRAM THAT RUNS A SHELL ON A PTY OF ITS OWN IS KILLED BY SIGHUP WHEN IT CLOSES THE MASTER -- OVER TELNET ONLY.** -- details in bugs-details.md
- [ ] **`delay_test`'S DISK CHECK FAILS EVERY RUN ON THE X99** (2026-11-23, 6 of 6 at 97f76a90 and on per-core run queues) -- details in bugs-details.md
- [ ] **THE DESKTOP SHELL HARDLY EVER COUNTS AS IDLE WHILE A MACHINE'S FILES KEEP CHANGING, SO `gui sync` TIMES OUT** (2026-12-25, the ASUS over `remote.py`, nearly every ask) -- details in bugs-details.md
- [ ] **A LOCKUP ON SEVERAL CORES NAMES THE CORE THAT WAITS, NOT THE ONE THAT IS STUCK** (2026-12-25, 2 of 2) -- details in bugs-details.md
- [ ] **THE ASUS FLASHES A RED PANIC SCREEN FOR ~200 MS WHILE REBOOTING, THEN RESTARTS -- ITS TEXT IS LOST.** -- details in bugs-details.md
- [ ] **A TREE OF SMALL FILES COPIES TO A QUICK-REMOVAL STICK AT UNDER 1 MB/s: EACH FILE IS 5 SMALL WRITES ON FAT32 AND 10 ON TFS3, ~30 MS EACH.** -- details in bugs-details.md
- [ ] **ON THE ASUS A CONNECT TO THE DEV HOST'S UPDATE SERVER SOMETIMES GETS NO SYN-ACK: `cannot connect ... connection reset by peer`.** -- details in bugs-details.md
- [ ] **SUSTAINED USB-STORAGE I/O STALLS THE WHOLE MACHINE UNDER QEMU (NOT ON THE ASUS).** -- details in bugs-details.md
- [ ] **A DEVICE SWITCH MID-STREAM LEAVES THE NEW CARD ALMOST NOTHING TO PLAY.** -- details in bugs-details.md

- [ ] **ON THE PERIODIC TICK PATH, A LONE BUSY PROCESS LOSES ABOUT A TENTH OF THE CPU.** -- details in bugs-details.md


- [ ] **A USB3 HUB RESETS THE BARE-METAL ASUS, AND EVERY SOFTWARE EXPLANATION IS NOW ELIMINATED.** -- details in bugs-details.md

- [ ] **UNDER `PROFILE=debug` THE FULL KTEST SUITE HUNG IN `[smp]` ON THE KERNEL LOCK WITH NO HOLDER RECORDED** (2026-11-22, 1 run in 1; `ktest smp` alone 7 in 7; cause NOT established) -- details in bugs-details.md
## Intermittent -- a rate, not a verdict
- [ ] **A BOOT DOUBLE-FAULTS IN KERNEL CONTEXT JUST AFTER `init` STARTS `firstboot`: A PAGE FAULT ON A FILE MAPPING TAKEN WITH NO PROCESS (pid 0), THEN RIP 0 AND RSP 0.** -- details in bugs-details.md
- [ ] **ONE BOOT IN WHICH NO DYNAMIC PROGRAM COULD START: EVERY SYMBOL LOOKUP IN LIBC AND LIBBASE FAILED FROM THE FIRST ONE.** -- details in bugs-details.md
- [ ] **THE ASUS'S R8153 STOPS ANSWERING ITS PHY-STATUS READS WHILE STILL CARRYING TRAFFIC.** -- details in bugs-details.md
- [ ] **ON THE ASUS A DRAGGED WINDOW'S BOTTOM PART MOVES "LIKE JELLY", NOT AT THE SAME PACE AS THE TOP.** -- details in bugs-details.md
- [ ] **`damage_sweep.py --random 40` NOW AND THEN REPORTS A VIOLATION AT `close Calculator`, AT THE TASKBAR BUTTONS AND INSIDE THE DAMAGE BOX.** -- details in bugs-details.md
- [ ] **aplay WAS STARVED DURING HEAVY DISK I/O, AND soundd PADDED THE HOLE WITH SILENCE -- NOT SEEN SINCE TRIM WAS BATCHED.** -- details in bugs-details.md
- [ ] **THE WINDOW OPEN/CLOSE ANIMATION SHOWS A PARTIAL WINDOW, AND A PARTIAL SHADOW WITH IT, ON REAL 1080p HARDWARE.** -- details in bugs-details.md
  The mechanism is COST, not correctness. `wm_anim_hides()` hides the real window for the animation's `WM_ANIM_MS` (150 ms) and draws a scaled, alpha-ramped ghost in its place. Each ghost frame damages the union of the old and new ghost rects, which for a 1118x814 window is most of the screen, and `gui compositor` on that machine measures a full frame at **39 ms average and 685 ms worst** against 3.4 ms damage-limited. So 150 ms buys about four coarse steps: what the eye gets is not motion but a few still frames of a window at 92% size and partial alpha with the real one hidden behind it -- which reads exactly as "most of it is missing". The shadow follows because the ghost is drawn at the ghost's rect, not the window's.
  **NOT reproducible in QEMU** and never will be by the current suite: 1280x720, faster relative frames, and every GUI tool settles before capturing. **RULED OUT by instrumentation on the machine** (probes still in the tree, unconditional and rate-limited): `free_back()` never hit its fallback and `intel_scanout_live()` never failed to match `DSPSURFLIVE` across a window open and six drags, so the triple-buffer rotation and live detection are correct and are NOT the cause. The `gui present full on` lever also did not stop it, which is what exonerated the buffer-age catch-up union. **PARTLY FIXED 2026-09-19**: `ugfx_blit_scaled_alpha()` did a 64-bit DIVISION per pixel for the source column, with a runtime divisor nothing strength-reduces -- ~910k of them per ghost frame. Bresenham gives the identical floor() from an add and a compare (1.39M mappings checked against the division, 0 mismatches). Measured on the ASUS over four open/close cycles: the ghost frame went **19.6 -> 13.3 ms average and 84.5 -> 35.1 ms worst**, so 150 ms now buys ~11 frames instead of ~7 and the long stalls are gone. **THE PARTIAL WINDOW IS A DAMAGE GAP, NOT A COST PROBLEM, AND THE PHOTOGRAPH IS WHAT SETTLED IT (2026-09-19).** A phone photo of the panel -- the only instrument that works here -- showed the window painted only inside a rect SMALLER than the one `gui windows` reported (`512,153 1118x814`), with exactly the chrome that lives past that edge missing: the title-bar buttons, the scrollbar, the status bar, and the title gradient stopping at the old right edge. The reporter added the two facts that decide it: it PERSISTS, and **a click anywhere fixes it instantly** -- a click damages the window rect. So the pixels were always right in the compositor's model; nothing had told it to paint them.
  `finish()` (`wm_anim.c`) damaged only the GHOST's last rect. The real window is hidden for the whole animation (`wm_anim_hides`), so any geometry the window gained while the ghost was in flight reported damage that no frame could draw, and finish never covered it. It does not heal because the taskbar clock damages the taskbar STRIP, not the screen -- which also corrects this file's earlier claim that the clock forces a full-screen repaint once a second. It does not. Only a full repaint heals it, which is why taking a screenshot appeared to fix it: `wm_screenshot.c` renders a frame and sets `redraw_pending`.
  **FIXED**: finish() also damages the live window's CURRENT rect, and logs when that rect reaches past the ghost's, so the fault says so from a machine that can neither be photographed by a tool nor reproduced in QEMU. **NOT REPRODUCED IN QEMU** and the attempt is recorded as a warning: Notepad opens at 562x403 there against 1118x814 on the ASUS, and neither 1920x1080 via `KCMDLINE` nor matching `system.font.size` reproduced the size, so the trigger is still unidentified -- the fix closes the gap rather than the trigger. A test was written for it and DELETED rather than shipped green, because it could not be made to go red. **The measurement also corrected the entry above**: `gui compositor` reports ZERO full frames during an animation, so the ghost frames were always damage-limited and the "full repaint per frame" reading was wrong. What remains is ~13 ms of scene composite plus the alpha blend under a window-sized damage box; whether that is still visible to the eye is NOT yet confirmed by the reporter


- [ ] **THE `doc`/`less` RE-WRAP HAS NO AUTOMATED CHECK** (the fix verified by eye twice; two checks withdrawn, each blind to the bug) -- details in bugs-details.md
- [ ] **`menubar_test.py` FAILS ABOUT ONE CHECK PER RUN ON BARE METAL, NON-DETERMINISTICALLY, AND A CLICK SOMETIMES COMMITS TWICE -- measured 2026-09-17, the first time this tool has been run on hardware at all.** -- details in bugs-details.md
- [ ] **A SUCCESSFUL DEMAND-PAGING FAULT LEAKS AN ISR DEPTH, AND THE ONE-LINE FIX RESURRECTS A DISK WAIT THAT IS NOT READY.** -- details in bugs-details.md
- [ ] ATA writes time out under host I/O pressure -- `dma write failed after 3 attempts (drive stayed busy, command never issued)`; measured 1 run in 3 locally on a clean disk, and it was CI's recurring red build until the filesystem moved to virtio-blk
- [ ] **THE RING-3 COMPOSITOR PAGE-FAULTS INSIDE ITS OWN FRAMEBUFFER GRANT** (write to a not-present page mid-grant; first on a GitHub runner, reproduced locally 2026-08-23) -- details in bugs-details.md

- [ ] **A DHCP EXCHANGE NOTHING ANSWERS PARKED THE CLIENT FOREVER IN `sys_recvfrom`** (seen at 3 commits; NO LONGER REPRODUCES since SLIRP NAKs the lease, cause never established, 2026-11-29) -- details in bugs-details.md


- [ ] **`ifconfig`'s `at usbN` is the xHCI PORT, and a USB3 device changes port number when it links at a different speed** -- details in bugs-details.md

- [ ] **A TEST PARKS IN `block(child)` WITH NO CHILD IN THE TABLE.** -- details in bugs-details.md

## Seen once, cause never established
- [ ] **A REMOTE SHELL LINE LOST 12 BYTES ON THE ASUS AT `syscall_irq=on`, ONCE.** -- details in bugs-details.md
- [ ] **A KVM GUEST SLOWS DOWN OVER HOURS OF COMPILING: THE SAME LIBSTDC++ TESTS BUILD AT 1.8 s EACH ON A FRESH GUEST AND ~14 s LATE IN A LONG RUN.** -- details in bugs-details.md
- [ ] **`fstorture_test.py`: AFTER A FAT32 POWER CUT A REPLACED FILE READ BACK 0 BYTES, WHICH NO VERSION WAS** (`/mnt/fst/cut-23530604/c12`, seed 235306, cut 4) -- details in bugs-details.md
- [ ] **w16: DK'S TIEDE DID NOT QUIT FROM THE CONTROL MENU, ONCE, ON THE ASUS AT 1615174c** (2026-11-01, boot 864) -- details in bugs-details.md
- [ ] **SYSTEM UPDATE DOES NOT CREATE A DIRECTORY THAT SHIPS EMPTY.** -- details in bugs-details.md
- [ ] **`update` OVER A TELNET SESSION HUNG AFTER FETCHING THE NOTES, IN `block(tty)`, FOR OVER TEN MINUTES.** -- details in bugs-details.md

- [ ] **A DESKTOP CUBE CAPTURE SHOWED THE SAVER'S OWN "Cube" TASKBAR BUTTON** -- details in bugs-details.md
- [ ] **SHAPES' SPINNING TEAPOT TORE IN THE README'S `apps.png` (0e41efb6): the handle, the body's right edge and the spout jump sideways at the same heights, two frames of the spin in one picture.** -- details in bugs-details.md
- [ ] **THE ASUS'S UE300 WENT SILENT WITH ITS LINK STILL UP: an address, `ifconfig` healthy, and not one packet through.** -- details in bugs-details.md
- [ ] **TASK MANAGER READ `(Not Responding)` WHILE DRAWING AND ANSWERING CLICKS** (bare-metal laptop, 2026-09-02, once; NOT reproduced; the WM's log line had rolled out of the klog ring) -- details in bugs-details.md


- [ ] `stress 200` failed with "couldn't create test file" on the first command after a boot that had just replayed a journal transaction, then the identical command passed moments later -- virtio-blk, KVM

- [ ] **A GUI CLIENT READ A SESSION-FONT GLYPH CELL AS ENTIRELY BLANK ONCE** after many face and size switches (not reproduced; a refused `font_face_build()` plausible, NOT established) -- details in bugs-details.md

- [ ] The desktop died once at 1.15 s while a `/bin` program ran through the legacy loader -- cause unestablished. Since 2026-11-09 no `/bin` program runs through the legacy loader (`run` spawns), so the suspected interaction can no longer arise outside one KTEST; the cause is still unestablished.
- [ ] One `etc_config_set()` write failed on a graphical boot, and did not reproduce

- [ ] **A `telnetd` CHILD OUTLIVES ITS CONNECTION, AND EACH ONE COSTS A QUARTER OF THE MACHINE'S TELNET CAPACITY.** -- details in bugs-details.md

- [ ] **THE ASUS DID NOT COME BACK FROM A FLASH-REBOOT, and ten minutes later it was not on the network at all.** -- details in bugs-details.md

- [ ] **A KILLED, HUNG BOOT LEFT `disk.img` WITH AN INODE WHOSE CHECKSUM FAILS AND 110 LEAKED BLOCKS** (2026-11-22; again 2026-11-27 -- 3 of 721 recorded `ktest_run` runs show the same 9 failures) -- details in bugs-details.md

## Reproducible

- [ ] **A STACKED SEGMENTED ROW IN AN OPTIONS PAGE RUNS PAST ITS CARD'S RIGHT PADDING** (every time, seen 2026-12-19 on the Terminal's Bell with three long labels: 15 px past the inner edge) -- details in bugs-details.md
- [ ] **`w16_hostcheck.py` DOES NOT COMPILE: `w16_internal.h` now reaches `dosfs16.h`, `dpmi16.h` and `ui/ugfx.h`, which it does not stage** (every run, measured 2026-12-15 at bd485d38f; no gate runs it) -- details in bugs-details.md
- [ ] **`dos16_hostcheck.py --positive-control`: "c->jseg ignores the mode" STAYS GREEN** (every run, PRE-EXISTING: measured 2026-12-14 on 4cb044227 and 2026-12-27 on 8f280d6fc) -- details in bugs-details.md
- [ ] **`w16`'S DOS: WINDOWS 3.11 STOPS AT "opcode 0F A6" WITH PROCESSOR 386 AND HIMEM ALONE** (every run, PRE-EXISTING: measured 2026-12-27 on 5ff635156; under EMM386, the default, it runs) -- details in bugs-details.md
- [ ] **A DOS WINDOW THAT OPENS UNDER THE POINTER LEAVES A POINTER-SIZED PATCH OF ITS OLD PIXELS WHERE THE POINTER WAS** -- details in bugs-details.md
- [ ] **THE "CLOSED UNEXPECTEDLY" CARD CALLS A WINDOWS 3.x PROGRAM "DOS Prompt"** (every run, measured 2026-12-27: fault.exe's crash reads "DOS Prompt closed unexpectedly") -- details in bugs-details.md
- [ ] **w16: THE WINDOWS TUTORIAL'S PAGES 33-37 SHOW WRITE'S OPEN DIALOG WITH A DIMMED CAPTION; 3.11 SHOWS IT LIT** (since the review round after 215423d6, measured 2026-11-16 with `wb_walk.py`: ~10,000 pixels a page, every one the dialog's caption and frame) -- details in bugs-details.md
- [ ] **UNDER OVMF ON i440fx, THE PIIX IDE DISK'S FIRST DMA READ NEVER COMPLETES** -- details in bugs-details.md
- [ ] **`usb_test.py`'s `replugging the NIC does not leak frames` FAILS: free frames drop by 2 on the first unplug and 2 on the third, then hold** (`[507478, 507476, 507476, 507474, 507474, 507474]` -- 4 against the check's allowance of 2) -- details in bugs-details.md
- [ ] **A FRESH BOOT SOMETIMES STARTS TWO COMPOSITORS: the second revokes the first's framebuffer and the first page-faults on it** (`win_surface: revoked the framebuffer from pid 19`, then `RING-3 CRASH: Page fault` in toywm and a crash report) -- details in bugs-details.md
- [ ] **w16: A PROGRAM'S CW_USEDEFAULT WINDOW OPENS 632x408, AND REAL 3.11 OPENED PAINTBRUSH AT 0,0 636x408.** -- details in bugs-details.md
- [ ] **w16: A DROPPED COMBO BOX IN THE OPEN DIALOG MISHANDLES KEYS -- Enter does not close the file-type list, and the drive list's Down did not move once.** -- details in bugs-details.md
- [ ] **WITH NO SOUND DAEMON, A FILE'S FIRST ~50 ms IS CUT: A 20 ms BURST, A 20 ms GAP, THEN THE REST.** -- details in bugs-details.md
- [ ] **`remote.py` CANNOT SEND ONE PARTICULAR FILE TO THE ASUS: /bin/ata AT 189072 BYTES, EVERY TIME.** -- details in bugs-details.md
- [ ] **THE RTL8156B's SUPERSPEED LINK ON THE YOGA FLAPS INTERMITTENTLY -- UNDER LINUX TOO.** -- details in bugs-details.md
- [ ] **ON THE KABY LAKE DESKTOP NO DEVICE HAS LINKED SUPERSPEED YET.** -- details in bugs-details.md
- [ ] **A LINE TYPED AT THE CONSOLE IS LOST -- THE FIRST AFTER THE CONSOLE CHANGES HANDS, AND THE ONE AFTER A COMMAND THAT WAS NOT FOUND.** -- details in bugs-details.md
- [ ] **`SYS_DEV_CLAIM` HANDS OUT A DEVICE THAT A DRIVER USES WITHOUT A PCI BINDING -- the IDE controller under `ata`, the boot VGA under the display driver.** -- details in bugs-details.md
- [ ] **`speedtest --url` STREAMS FAIL OR HANG AGAINST A LAN SERVER -- ON THE BUILD BEFORE RECEIVE AGGREGATION TOO.** -- details in bugs-details.md
- [ ] **THE LENOVO'S RTL8156B HALTED ITS BULK OUT ENDPOINT FIVE TIMES IN 10 MS UNDER SUSTAINED TRANSMIT** (2026-09-30, `speedtest -s` at 2.5 Gb/s, kernel 7c492c58) -- details in bugs-details.md
- [ ] **THE LENOVO'S RTL8156B DROPS OFF THE BUS: ITS SUPERSPEED LINK FAILS INTO SS.INACTIVE, WITH THE ADAPTER STILL PLUGGED IN.** -- details in bugs-details.md
- [ ] **THE STACK'S TRANSMIT BUFFERS ARE SHARED, AND THE IDLE PATH SENDS TOO.** -- details in bugs-details.md
- [ ] **A SOCKET'S LOCAL ADDRESS IS RECORDED AND NEVER USED.** -- details in bugs-details.md
- [ ] **TWO NICs ON ONE SUBNET: REPLIES LEAVE THROUGH THE FIRST MATCHING DEVICE, STAMPED WITH ITS ADDRESS.** -- details in bugs-details.md
- [ ] **A `stat` ON `/` WAITS 1-3 ms ON AVERAGE BESIDE A STREAM OF CREATES -- THE CREATE'S OWN HOLD. UNDER A `diskbench` WRITE LOAD THE 120-240 ms COMMIT STALL (fslock 5c-2) AND THE ~5 ms TAILS (by 2026-11-11) ARE GONE.** -- details in bugs-details.md
- [ ] **DELETING A LARGE FILE STILL STOPS THE MACHINE ~0.008 ms PER MiB.** -- details in bugs-details.md
- [ ] **A SHELL LEFT BY A CLOSED TERMINAL SPINS AT 100% OF A CPU, AND THE POSIX FIX DID NOT CURE IT.** -- details in bugs-details.md
- [ ] **THE MODAL-CURSOR CHANGE CRASH-LOOPS `toywm` ON THE BARE-METAL LAPTOP, AND THE MECHANISM IS NOT ESTABLISHED.** -- details in bugs-details.md
- [x] **~~`remote.py flash` LEAVES A STALE USERLAND BEHIND~~ -- FIXED 2026-09-16, AND THE FIRST TWO DIAGNOSES HERE WERE BOTH WRONG.** -- details in bugs-details.md
- [ ] **(the original, wrong, entry) `remote.py flash` WITHOUT `--force` CAN LEAVE A STALE BINARY BEHIND, AND IT PRESENTS AS A RANDOM RING-3 PANIC.** -- details in bugs-details.md
- [ ] **`sum` ON THE BARE-METAL LAPTOP DISAGREES WITH ZLIB'S CRC32 ON A 5 MB FILE** (the bytes proven identical; 2026-09-02, FAT32 and TFS3; cause NOT established) -- details in bugs-details.md
- [ ] **`damage_sweep.py` REPORTS ONE VIOLATION ON `start-menu dismiss`** (the Start button after the menu closes; PRE-EXISTING, measured 2026-09-02 and 2026-09-05; its positive control still goes red) -- details in bugs-details.md
- [x] **A VANISHED USB NETWORK ADAPTER WAS POLLED FOREVER, AND IT DESTROYED THE EVIDENCE FOR THE BUG ABOVE** -- details in bugs-details.md

- [ ] **A SUPERSPEED DEVICE CAN LAND ON THE USB2 COMPANION PORT AT FULL-SPEED AND NEVER BE ADDRESSED, AND THIS IS A DIFFERENT SIGNATURE FROM THE ENTRY BELOW.** -- details in bugs-details.md
- [ ] **IT HAPPENED A SECOND TIME, 2026-09-16, and the symptom was a PAGE FAULT rather than a loader refusal.** -- details in bugs-details.md
- [ ] **ONE UNEXPLAINED STALE `/bin/about` SURVIVED A KERNEL-CHANGING FLASH, AFTER the early-return fix.** -- details in bugs-details.md
- [ ] **THE COMMAND RING STALLS AFTER ONE SUCCESSFUL COMMAND -- CAUSE FOUND AND FIXED, RATE NOT RE-MEASURED.** -- details in bugs-details.md
- [ ] **THE RATE IS 1 BOOT IN 50, AND EVERY OCCURRENCE FOLLOWED A FLASH REBOOT (2026-09-20).** -- details in bugs-details.md
  **WHAT THE 49 GOOD BOOTS HAVE THAT THE BAD ONE DOES NOT: the adapter on its SUPERSPEED port.** Every working boot reads `port 14: connected, super-speed, enabled (portsc 0x1203)` at 0.42 s, before the scan has reached port 1. On 0099 port 14 never reports a connection at all; the device appears on port 3 at 1.12 s at full-speed and fails `Address Device` three times (`cmd 0xb -> 0x4`). So the fault begins UPSTREAM of the USB2 chirp -- SuperSpeed training failed, the device fell back to USB2, and the fallback also came up two tiers low. Any theory that starts at the USB2 reset is starting one step late.
  **ALL THREE ATTEMPTS FIT IN 220 ms** (`+0`, `+120000 us`, `+220736 us` in 0099's own trace). Linux gives a failing port seconds. Whether more patience would help is untested, and it is the cheapest untried change.
  **THE CORRELATION: 1 failure in the 6 boots preceded by a `remote.py flash`, 0 in the other 43.** One event, so weak by itself -- but 2026-09-17 and 2026-09-19 above also followed a flash reboot, which makes it four for four, and there is a mechanism: a flash reboots the machine while the UE300 is carrying the TFTP transfer that just wrote the kernel.
  **A HYPOTHESIS TESTED AND REFUTED, recorded so nobody re-runs it.** `xhci_power_ports()` returns at `if (!hc->ppc) return;` before its `clocksource_delay_ms(100)`, so the settle its own comment calls "the USB2 attach debounce, before the scan reads CCS" never runs on either the ASUS (PPC=0) or QEMU (PPC=0). That looked like the cause -- resetting inside the connect bounce is the documented way to lose the high-speed chirp, and a lost chirp is exactly "full-speed instead of high-speed". It is NOT the cause: with `kernel.usb.attach_delay` set to 0, ten software replugs of the webcam came up high-speed 10 times out of 10, and the failing port's device had arrived as a CONNECT EVENT, which takes the debounce anyway. The PPC gap is real and is a separate (minor) spec violation; it is not this. **The experiment also had a fixture flaw worth knowing before repeating it**: the mux cycle leaves the connection present for ~200 ms before the re-attach, so a `0 ms` debounce there never resets a FRESH connection -- it does not reproduce the boot scan's timing.
  **THE UNTRIED LEVER, AND IT IS ON THE WAY OUT RATHER THAN THE WAY IN (landed 2026-09-20).** Every recovery this driver has -- port reset, warm reset of the companion, mux cycle, controller re-init -- runs while coming UP, and this entry records each failing to rescue a device that came up wrong. None of them address how the device got there: `system_reboot()` synced the filesystem and reset the CPU with the xHC still running and its links up, so a device was cut off mid-transfer and never saw the link go down. `usb_shutdown()` now halts and resets the controller from both power paths, which is what Linux's PCI `->shutdown()` hook does (`xhci_shutdown()`). HALT AND RESET rather than halt alone: halting stops SOFs and a device merely suspends, while HCRST returns the root ports to Disconnected so the link partner re-trains from scratch. **VERIFIED ONLY THAT IT IS SAFE**: a QEMU guest with a USB keyboard and mouse reboots and re-enumerates both, and the waits are deadline-bounded (a wait that could not end would leave the machine unable to reboot, which is strictly worse than the bug). **MEASURED AFTERWARDS: 0 OCCURRENCES IN 25 TRANSFER-THEN-REBOOT CYCLES, AND THAT SETTLES NOTHING.** `tools/bench/boot_rate.py --transfer` (added for this) TFTPs a file immediately before each reboot, which is the shape every recorded occurrence came from. At the measured rate of 1 in 50 the EXPECTED count in 25 boots is 0.5 -- so a clean run is exactly what an unchanged machine looks like, and the result is consistent with "fixed" and with "unchanged" alike. It is written down as such because a clean run of the wrong size reads like evidence to whoever finds it next. What it DOES bound: by the rule of three, 0 in 25 puts a 95% upper limit of roughly 12% on the rate in that population, which rules out the fault being COMMON there and says nothing about whether it is gone. Distinguishing the two needs a sample this machine cannot produce in one session. Its log line is NOT in the persistent log -- it is emitted after the last `fs_sync()`, so only serial has it.
  **2026-11-03: A RUN OF FOUR, AFTER A SYSTEM UPDATE REBOOT, WITH `usb_shutdown()` IN PLACE -- AND THE FIRMWARE SAW IT TOO.** Measured from `/var/log/boot/0836..0886`: 2 episodes in 51 boots -- 0836 (one boot, cleared by netheal's first reboot) and 0882-0885. 0881 was healthy and ended in `remote.py update`'s reboot, so the trigger was again a reboot while the UE300 carried the session and the update's HTTP fetch -- the first one that was not a flash. 0882 and 0883: port 14 `arrived ENABLED (portsc 0x1203)` at SuperSpeed and `Address Device` failed `usb transaction error` (`cmd 0xb -> 0x4`, ~3 ms after Enable Slot) on all three attempts, then again after the automatic controller re-init; netheal rebooted twice. 0884: port 14 never connected, the adapter came up HIGH-speed on companion port 3, `Address Device` failed `vendor-defined`, the command ring timed out and the whole controller was given up (keyboard and mouse lost with it). 0885: the adapter did not appear on any port; a Leave-page Restart then gave 0886, healthy (`0x1203`, bound, DHCP). Whether the maintainer also replugged is NOT recorded. **What is new**: (1) `usb_shutdown()`'s halt-and-reset on the way out did not prevent it, so that lever is now measured NOT to be the fix; (2) it SURVIVED three software reboots, each with one or two HCRSTs, which qualifies "rolled afresh on each enumeration" above; (3) **the firmware took ~40 s longer to reach the boot**: logd came up 60, 58 and 27 s after 0881, 0882 and 0883 ended, against 11-30 s for every healthy reboot in the window -- the long ASUS logo the maintainer saw. The BIOS's own USB stack waiting on the same adapter is an independent witness that the DEVICE was unresponsive, not only SaunaOS's driver; the kernel was unchanged across 0881->0882 (`git diff aeb9aec6 de6f7367 -- kernel/` is empty). Cause still NOT established. **2026-11-26, boots 1144-1146 at c9a1832f: again after a Leave-page Restart.** Ports 3-5 `enumeration failed`, `address device (slot 2) failed: vendor-defined`, then `controller 0 given up on (19 timeout(s))`; netheal rebooted at ~50 s twice and gave up on 1146 (`still no address after 2 reboot(s)`); a power-off cleared it. Its reboots landed in a just-signed-in session, which read as the sign-in restarting the machine. **2026-12-14, boots 1361-1363 at 85598eee5: again after `remote.py update`'s reboot.** Each boot: port 14 `arrived ENABLED (portsc 0x1203) -- reset skipped`, `address device` failed `usb transaction error` three times, `enumeration GAVE UP` four times, `4 failed episodes -- abandoning it`; netheal rebooted twice and gave up on 1363. Each boot began ~58 s after the previous log ended (the long firmware wait again). A power-off and power-on by the maintainer cleared it, with no replug, as a power-off cleared 1144-1146.

- [ ] **USB ENUMERATION IS INTERMITTENT ON BOTH TEST MACHINES** (the ASUS and the Lenovo, 2026-09-05: two chipsets, one failure, so likely SaunaOS's bug) -- details in bugs-details.md
- [ ] **A WEDGED USB DEVICE: WHAT THE SOFTWARE REPLUG CAN AND CANNOT DO.** -- details in bugs-details.md
  **MECHANICALLY THE RECOVERY WORKED AND IT MADE NO DIFFERENCE.** `portsc 0x6e1` decodes as CCS=1, PED=0, PLS=7 (Polling), PP=1, port speed 1 (full) -- so the cycle did take the port away and give it back, exactly as it did for the webcam, and the device re-attached. It re-attached **still at full speed** (`port 3: connected, full-speed, enabled (portsc 0x603)`) and failed `address device` identically three more times before giving up again. The loop guard held: the second episode ended at `port 3: already replugged this episode` rather than cycling forever.
  **SO THE MUX CYCLE IS NOT EQUIVALENT TO A REPLUG FOR THIS FAULT**, and the entry's own mechanism explains why: the wedge is in the DEVICE's link state, a replug cures it by dropping VBUS, and neither a warm reset, nor a mux re-route, nor (on this controller, PPC=0) any software VBUS switch drops it. A healthy device re-attaching was never evidence for this case and is now measured not to be.
  **ONE CLAIM IN THIS ENTRY IS QUALIFIED BY THE SAME PAIR OF LOGS.** "A warm reboot never drops VBUS, so a device that is wedged stays wedged into the next boot" is the stated reason a reboot is the trigger -- but the reboot after this occurrence CLEARED it: the very next boot has `port 3: connected, **high-speed**, enabled (portsc 0xe03)`, `2357:0601 TP-Link`, r8153 bound, DHCP `<asus-ip>`. Two tiers up from the failing boot, on the same port, with nothing else changed that is recorded. So the wedge does NOT reliably survive a reboot, and whether the maintainer also replugged is now ESTABLISHED: **only a reboot, no replug** (maintainer, 2026-09-19). So the premise "a warm reboot never drops VBUS, so a device that is wedged stays wedged into the next boot" is true electrically and WRONG as a predictor -- a plain warm reboot cleared it, and 2026-09-17's occurrence ended the same way. **That reframes the fault.** It is not a device latched until VBUS drops; if it were, the reboot would not have worked. It is an INTERMITTENT failure of the speed negotiation, rolled afresh on each enumeration, and the reason every in-boot lever fails is narrower than "the device is wedged": once a port has come up full-speed, nothing this driver does re-runs the negotiation from a clean controller state. A port reset does not, a companion warm reset does not, and the mux cycle -- measured -- does not either, because the device re-attaches into the same controller state. **THE UNTRIED LEVER IS THE ONE A REBOOT ACTUALLY PULLS: a full xHCI CONTROLLER reset and re-enumeration.** That is the only difference between every failed recovery and the thing that works. `xhci.c` already has the path -- halt, reset, re-init, re-enumerate -- because it runs at boot; nothing calls it after a port gives up. It takes every other USB device down for a moment, so it belongs at the END of the recovery chain, gated on the cheaper levers having failed. **TRIED 2026-09-19, AND IT HANGS THE MACHINE -- reverted, not shipped.** Implemented as `usb_controller_reinit()`: detach every port, `xhci_reset_controller()`, re-program CONFIG and the rings (the register half of `setup_rings()` split out as `xhci_program_rings()`, re-pointing the EXISTING frames -- re-allocating would leak a set per attempt), set RS, re-arm the interrupter, `xhci_power_ports()`, `xhci_scan_ports()`. Wired as the third lever behind a `software_replug()` that returns 0, and exposed as `kernel.usb.hcreset` so the mechanism could be checked on a healthy machine the way the mux cycle was. **AND 2026-10-03 WENT THE OTHER WAY**: after `update` and `remote.py reboot` the ASUS came back with neither the USB mouse nor the UE300 (so off the network), a second warm reboot by the maintainer did not cure it, and a power-button cold boot of the SAME build did -- so a warm reboot clears the wedge sometimes and not always, and a cold boot cleared it every time it has been tried. The kernel diff across that update touched no USB, PCI or timing code (the klog ring's size, one log line, signal names)
  **Measured in QEMU with `--usb xhci+mouse`, two devices attached.** The detach half works: `usb-keyboard unregistered` / `usb-mouse unregistered`, both `detached`. Then the machine never came back -- the serial console stopped answering and was still dead after TEN MINUTES, so it is a hang and not merely the slow re-scan it first looked like. Neither device re-enumerated.
  **The first place to look is the CONTEXT, not the sequence.** This path runs at boot from driver init and was called here from a `config set` syscall, and it contains busy-waits on `coarse_ticks()` -- `xhci_power_ports()` spins 100 ms that way, and the enumeration waits below it do the same. A tick counter that only advances on a timer interrupt is an infinite loop anywhere that interrupt cannot land, and `xhci_scan_ports()` additionally walks every port with retries and control-transfer timeouts. The existing `kernel.usb.replug` knob waits from the same context and works, so the difference is not simply "syscalls cannot wait" -- what is NOT established is which of the two (context or the full re-scan) hangs it. **Find that before re-attempting**, and note the shape of the risk: wired into the give-up chain this would hang the machine on exactly the boot where the NIC wedges, leaving `netheal` unable to reboot it -- strictly worse than the bug. **RE-ATTEMPTED 2026-09-19 ON TOP OF THE CLOCKSOURCE FIX, AND THE TWO CANDIDATES ARE NOW SEPARATED.** The hang WAS `xhci_power_ports()`'s tick spin: with every driver delay moved onto `clocksource_delay_ms()` (6e62320f) the same re-init no longer hangs the console -- it answered `lsusb` throughout, where before it was dead for ten minutes. That candidate is eliminated and fixed permanently, for every driver, not just this path.
  **WHAT REMAINS IS THE POST-RESET BRING-UP, and it is NOT the re-scan being merely slow.** Captured raw off the serial line with `tools/dev/serial_capture.py`, the sequence stops dead after the teardown:
  `usb: RE-INITIALISING THE CONTROLLER`, `QEMU USB Keyboard detached`, `QEMU USB Mouse detached` -- and then nothing, ever. **No** `controller re-init FAILED at the reset`, **no** `controller will not restart`, **no** `controller re-initialised and re-scanned`, and **zero further bytes of serial output in 150 seconds**. So `xhci_reset_controller()` and the restart both reported success -- the controller came out of HCRST and cleared HCH -- and the machine then went silent inside what follows, with no device re-enumerating.
  That localises it to the re-program between the restart and the scan: CONFIG, the DCBAA slots, `xhci_program_rings()` (DCBAAP/CRCR/ERSTSZ/ERDP/ERSTBA re-pointed at the EXISTING frames), the interrupter re-arm, then `xhci_scan_ports()`. Something there leaves the controller running but unable to complete a command, and the first enumeration then blocks in a syscall with the console behind it. **FOUND AND FIXED, and the stage markers found it in ONE run.** With a line between each stage the silence resolved immediately: every stage passed -- detached, reset done, config + dcbaa, rings programmed, running, interrupter armed, ports powered -- and the scan then walked ports 1-4 (empty, `portsc 0x202a0`, CCS=0) and STOPPED on port 5, `portsc 0x20ee1` = CCS=1, PED=0, PLS=7 (Polling), high-speed. The first port that HAD a device.
  **The cause was already written in this driver, by an earlier session.** `xhci_internal.h`'s `diag_reset_pending` comment says it outright: a tunable is written from a SYSCALL, which runs with INTERRUPTS OFF, and enumeration is synchronous control transfers -- so `kernel.usb.reset` and `kernel.usb.replug` both DEFER their work to `xhci_deferred_work()` rather than doing it inline, and the comment even records that doing it inline "froze a laptop the first time it was tried". The re-init called `attach_root_port()` directly from the tunable's apply and blocked on events that could not be delivered. It is the same mistake, one lever later.
  **Deferred, it works.** Measured in QEMU with a keyboard and a mouse: the controller is torn down, reset, re-programmed and re-scanned, and BOTH devices re-enumerate and re-bind (`port 5 ... bound as usb-keyboard`, `port 6 ... bound as usb-mouse`), with the machine healthy afterwards -- `lsusb` shows 2, uptime keeps climbing, `usb_test` 31/31. The once-per-boot guard answers `already done or pending` on a second attempt and changes nothing. **Shipped as `kernel.usb.hcreset` ONLY**, not wired into the give-up chain: the mechanism is verified, the POLICY is not -- a full controller reset takes the keyboard down with it, and it would fire for any port that gives up rather than for the NIC alone. **STILL NOT ESTABLISHED, and it is the same gap the mux cycle fell through: whether this rescues a WEDGED device.** Only the next occurrence answers that. **The speed remains the tell**: full-speed = wedged, high-speed = fine, on the same USB2 port. **What is left to try**, given PPC=0 rules out the power cycle: nothing in software on this controller has been shown to move a wedged device, so the next lever is not another reset but either (a) measuring whether the Lenovo's controller has PPC=1, where the real power cycle is reachable, or (b) accepting it and making the failure LOUD and self-healing at a higher level -- the machine is unreachable precisely when nobody can look at it **TWO REAL BUGS WERE FOUND IN THE RECOVERY BY TESTING IT, and the first version REMOVED the webcam instead of rescuing it -- twice.** (1) The cycle acknowledges CSC, which is the only edge the driver watches, so a device that re-attached was never looked at again: `portsc 0x6e1` (CCS set, link Polling) with nothing pending. The attach is queued explicitly now. (2) That queued attach was then discarded, because the attach arm skips a port that still holds a slot -- "a port that already has an enumerated device is not a plug" -- and the detach event for our own cycle arrived 10 ms LATER. The teardown happens in the recovery now, where the driver knows the device went away because it took the port off it. Both are the same lesson: **a re-attach the driver CAUSED is not a connect event, and cannot be left to the path that handles one.**

- [ ] **A general protection fault in `usb_parse_config_interfaces` panicked the ASUS at boot, ~3 boots in 5 (2026-09-01)** -- details in bugs-details.md

- [ ] **A device on the laptop's internal port 5 never enumerates** -- details in bugs-details.md


- [ ] **A USB wireless mouse intermittently does not bind on the laptop** (every measurement below is the ASUS; the Lenovo lost its keyboard AND mouse the same way on 2026-09-05, so read this as a fault with two witnesses rather than one machine's) -- details in bugs-details.md

  **A CASCADE WAS INFERRED AND IS NOW DOUBTED -- read this before building on it.** Three bad boots in ten showed every port after port 4 running late and failing, and that was written up as one stumble poisoning the rest. A second ten boots, after the command-matching fix below, shows port 5 RECOVERING on its retry while port 4 had already given up -- so a stumble does not necessarily take the rest with it. And the "lateness" has a duller explanation: a port that burns two 1000 ms timeouts pushes every port after it two seconds later, so the timing shift is a CONSEQUENCE of the timeouts rather than evidence of a causal chain. A timing correlation was read as causation.

  **WHAT IS ACTUALLY CONSISTENT ACROSS EVERY FAILURE MEASURED: `configuration 0 unreadable` after a control transfer timed out** -- the device does not answer GET_DESCRIPTOR(CONFIG) within a second. Not a command failure, not a speed mismatch, not an addressing failure. The retry (which now really re-resets) rescues some of them: on the boot of 2026-09-06 port 5 timed out, retried and enumerated, while port 4 timed out on BOTH attempts and gave up. **Two attempts is sometimes not enough, and whether three would help is a cheap measurable experiment nobody has run.**

  **LINUX HAS THIS QUIRK, AND THE DEVICE CLASS MATCHES (2026-09-06).** `USB_QUIRK_DELAY_INIT` is "device needs a pause during initialization, after we get the device descriptor", and a follow-up patch puts `msleep(100)` BETWEEN THE FIRST AND SECOND GET CONFIGURATION REQUESTS -- added for the Logitech HD Pro C920 and C930e, which are WEBCAMS. `read_configuration()` here issues exactly those two requests back to back with no pause, and every device this OS repeatedly loses at `configuration N unreadable` is a webcam too: a Bison 5986:0670 on the Lenovo, a SuYin 064e:9700 on the ASUS -- the latter being the same device as the "internal port 5 never enumerates" entry, which nobody had connected to this one. Same request, same class, same symptom, from a kernel that has fought it for years.

  SaunaOS pauses on the RETRY rather than from a quirk table: the first attempt stays fast and a device that has already failed is asked again slowly, which gets the quirk's benefit with none of its cost on a healthy boot and no device-id list to maintain.

  **THE MEASUREMENT, AND WHY IT IS NOT YET A RESULT.** Ten boots per build on the Lenovo: 5/10 bad with the reset fix, 4/10 with command matching added, 2/10 with patience added. **At n=10 that last step is not significant** (4/10 to 2/10 is comfortably inside noise) and it should not be quoted as a fix. What IS suggestive is WHICH failures went: bad boots losing exactly ONE device numbered 3, 3 and then 0, while every remaining bad boot loses three or four ports together. That is consistent with TWO faults -- a slow device that only needed more time, which patience addresses, and a separate multi-port failure that it does not touch and that still shows the ports 4/5/6/8 shape. Thirty boots per build would settle whether the first is real.   **THE COMMAND-COMPLETION MATCHING BUG IS REAL AND IS FIXED, AND IT IS NOT ESTABLISHED AS THIS BUG'S CAUSE.** xhci_service()'s CMD_COMPLETION arm overwrote the waiter's expected TRB and set `done` unconditionally, so any command completion satisfied whatever command was waiting -- with that event's completion code and slot id. Since cmd_submit() leaves a timed-out command ON THE RING with no Command Abort, a late completion could hand the next port's command the wrong slot, which is a real way for one port to break another and matches the historical `address device (slot N) failed` signature. It is fixed (matched on its TRB, as Transfer Events already were, with unmatched ones counted and logged). **But the ten boots after the fix logged ZERO stale completions and ZERO command timeouts, so the mechanism never fired in them and cannot be credited with anything.** The rate went 5/10 to 4/10, which at n=10 is no change.

  This also explains what the earlier theories did not: why a replug always works (one enumeration, on an idle machine, with nothing before it to poison it), why the fault is correlated within a boot but not total, and why QEMU never shows it (no device ever stumbles there). **Next: make a failed enumeration prove it cleans up** -- log the slot, command-ring and endpoint state after one, and see what differs from a clean start.

  **MEASURE THIS ON THE LENOVO, NOT THE ASUS, and the reason is structural.** The ASUS's only network is the USB adapter, so when this bug fires there it takes away the very instrument used to observe it -- the machine is healthy and unreachable, and recovering it needs somebody physically present to reconnect the adapter (three times in one session on 2026-09-06, at roughly 2 boots in 4). The Lenovo has an ONBOARD PCIe NIC (r8169), so USB can fail completely and its log is still readable over the network. Both machines show the fault, so there is no reason to pay the ASUS's cost for it. **AND THE FIRST CORRELATION ANYONE HAS FOR IT, from the maintainer watching the machine: the firmware splash stays up LONGER on the boots where USB is lost.** That is a pre-OS difference, so whatever goes wrong is at least partly decided before SaunaOS runs -- which makes the BIOS-to-OS xHCI handoff the first thing to look at (`docs/conventions/kernel-hardware.md`, "THE BIOS OWNS THE xHCI UNTIL YOU ASK FOR IT"): a firmware that spent longer on its own USB phase may hand over a controller in a state the handoff does not expect. NOT established -- it is an eyeball correlation over a handful of boots, and the obvious next step is to time the handoff and log the ownership semaphore's state on every boot, so the correlation becomes a number that can be compared

- [ ] **A PROCESS SPAWNED FROM THE RING-0 DEBUG CONSOLE LEAKS AN UNREAPABLE ZOMBIE** (its ppid is 0 under the legacy loader; parenting it to init would break `strace`) -- details in bugs-details.md
- [ ] `tools/tests/sweep/terminal_probe.py`: leaving the alternate screen does not take the pager's status bar with it -- measured PRE-EXISTING against d5400cb, where the same probe scored 20/23 against 22/23 after the tabs rewrite

*(Was empty. Every entry that was here on 2026-08-20 is fixed, was already
fixed, or turned out not to be a defect -- see `git log`. The two above
were found on 2026-08-24 by an unrelated change and measured against
HEAD before being written down. The intermittents are still open, and
the sections above this one are where anything new should go first.)*

## The desktop occasionally never paints its first frame

Seen twice on 2026-08-23 while the icon work was in flight: after boot,
`toywm` is alive and answering `gui state`, its own log shows the
wallpaper decoded and the first frame timed, and the screen still shows
the ring-0 console the machine booted with. Injected `gui move` events
were consumed without the cursor moving.

**Rate: 2 boots out of roughly 8 that afternoon; 0 out of 4 on the same
build immediately afterwards, and not once since across full
`gui_regress` runs.** Cause NOT established. It was originally attributed
to the icon draw path, and that was wrong -- the "isolation" runs that
appeared to clear each suspect were simply boots where it did not
happen, which is what an intermittent does to a bisection.

What would settle it: `tools/runners/flake_hunt.py`-style repeated boots
sampling the framebuffer, since every symptom above is visible from the
host.

## `errno_test` and `focusring_test` fail intermittently -- FIXED 2026-09-14

**BOTH HALVES ARE FIXED, and each was a different fault.**
`focusring_test` was the HARNESS: a spawned test's verdict was collected
after a fixed 3-second sleep, so a slower boot reported a passing test
as truncated. It polls the verdict now, with a deadline that is a hang
guard rather than a budget.

`errno_test` was the KERNEL. There are two tables -- the
descriptors of each process and the open-file DESCRIPTIONS of the
whole system -- and `open()` needs one of each, but `sys_open()`
answered EMFILE whichever ran out. A caller that exhausted the shared
table was told its OWN was full; the test believed it and required the
next `dup()` to fail, which it will not, since `dup()` takes only a
descriptor and shares the description it copies. `sys_open()` answers
ENFILE for the shared table now, as `sys_pipe()` already did, and the
test fills its table with `dup()` so nothing else on the machine can
reach it.

Kept as a record of the SHAPE rather than deleted: measured 2 of 3 boots
at commit 64f098e9, 2 of 4 with the storage work, 3 of 6 on 2026-09-14
-- always the same two tests, which is what said it was environmental
rather than a flake, and what eventually named both causes. Delete this
entry once it has stayed green for a while.

## `remote.py flash` can finish without rebooting, and say nothing about it


  about it** — seen once on the ASUS (2026-09-15), with the previous
  flash to the same machine an hour earlier rebooting normally. The
  kernel was written and verified over TFTP; none of `_verify_offline`'s
  three outcome messages was printed, and the tool exited 0. The machine
  was then left running the OLD kernel with the NEW `/lib`, which is the
  state that file's own comments describe as the one to avoid: apps
  stopped launching, and only a manual reboot recovered it. Cause not
  established -- the capture was through `tail -6` and the decisive
  lines may have been what it cut, so the first thing to do is reproduce
  with the full output kept.

Reproduce: `python3 tools/dev/remote.py --host <ip> flash --force 2>&1 |
tee flash.log`, twice in a row, and compare. The tell is the absence of
either `rebooting ...` or `PRESS THE POWER BUTTON`; `remote.py exec
uptime` then shows the machine did not restart.
