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

## Reproducible

- [ ] **`delay_test`'S DISK CHECK FAILS EVERY RUN ON THE X99** (2026-11-23, 6 of 6 at 97f76a90 and on per-core run queues) -- details in bugs-details.md
- [ ] **A TREE OF SMALL FILES COPIES TO A QUICK-REMOVAL STICK AT UNDER 1 MB/s: EACH FILE IS 5 SMALL WRITES ON FAT32 AND 10 ON TFS3, ~30 MS EACH.** -- details in bugs-details.md
- [ ] **SUSTAINED USB-STORAGE I/O STALLS THE WHOLE MACHINE UNDER QEMU (NOT ON THE ASUS).** -- details in bugs-details.md
- [ ] **A USB3 HUB RESETS THE BARE-METAL ASUS, AND EVERY SOFTWARE EXPLANATION IS NOW ELIMINATED.** -- details in bugs-details.md
- [ ] **w16: THE WINDOWS TUTORIAL'S PAGES 33-37 SHOW WRITE'S OPEN DIALOG WITH A DIMMED CAPTION; 3.11 SHOWS IT LIT** (since the review round after 215423d6, measured 2026-11-16 with `wb_walk.py`: ~10,000 pixels a page, every one the dialog's caption and frame) -- details in bugs-details.md
- [ ] **UNDER OVMF ON i440fx, THE PIIX IDE DISK'S FIRST DMA READ NEVER COMPLETES** -- details in bugs-details.md
- [ ] **ON THE KABY LAKE DESKTOP NO DEVICE HAS LINKED SUPERSPEED YET.** -- details in bugs-details.md
- [ ] **A `stat` ON `/` WAITS 1-3 ms ON AVERAGE BESIDE A STREAM OF CREATES -- THE CREATE'S OWN HOLD. UNDER A `diskbench` WRITE LOAD THE 120-240 ms COMMIT STALL (fslock 5c-2) AND THE ~5 ms TAILS (by 2026-11-11) ARE GONE.** -- details in bugs-details.md
- [ ] **DELETING A LARGE FILE STILL STOPS THE MACHINE ~0.008 ms PER MiB.** -- details in bugs-details.md
- [ ] **ON THE ASUS A DRAGGED WINDOW'S BOTTOM PART MOVES "LIKE JELLY", NOT AT THE SAME PACE AS THE TOP.** -- details in bugs-details.md
- [ ] **A KVM GUEST SLOWS DOWN OVER HOURS OF COMPILING: THE SAME LIBSTDC++ TESTS BUILD AT 1.8 s EACH ON A FRESH GUEST AND ~14 s LATE IN A LONG RUN.** -- details in bugs-details.md

## Intermittent -- a rate, not a verdict

- [ ] **AFTER A REBOOT THE ASUS'S UE300 SOMETIMES CANNOT BE ADDRESSED, AND THE MACHINE COMES UP WITHOUT A NETWORK** (2 episodes in 51 boots, last 2026-12-27; a replug or power-off clears it; cause NOT established) -- details in bugs-details.md
- [ ] **KEYBOARDS, MICE AND WEBCAMS SOMETIMES DO NOT ANSWER AT BOOT, ON BOTH LAPTOPS** (Lenovo 2 to 5 boots in 10 on 2026-09-06; not measured since three USB fixes) -- details in bugs-details.md
- [ ] **THE LENOVO'S RTL8156B LOSES ITS SUPERSPEED LINK (SS.INACTIVE) WITH THE ADAPTER PLUGGED IN -- UNDER LINUX TOO** (2026-09-27 to 10-03; a warm reset now brings it back; cause NOT established) -- details in bugs-details.md
- [ ] **ON THE ASUS A CONNECT TO THE DEV HOST'S UPDATE SERVER SOMETIMES GETS NO SYN-ACK: `cannot connect ... connection reset by peer`.** -- details in bugs-details.md
- [ ] **THE ASUS FLASHED A RED PANIC SCREEN WHILE REBOOTING -- NOT SEEN SINCE 2026-10-16, AND ITS TEXT WOULD BE KEPT NOW.** (0 in 46 deliberate restarts on 2026-12-30; cause NOT established) -- details in bugs-details.md
- [ ] **aplay WAS STARVED DURING HEAVY DISK I/O, AND soundd PADDED THE HOLE WITH SILENCE -- NOT SEEN SINCE TRIM WAS BATCHED.** -- details in bugs-details.md
- [ ] **`menubar_test.py` FAILS ABOUT ONE CHECK PER RUN ON BARE METAL, NON-DETERMINISTICALLY, AND A CLICK SOMETIMES COMMITS TWICE -- measured 2026-09-17, the first time this tool has been run on hardware at all.** -- details in bugs-details.md
- [ ] **A KERNEL LINE FROM ANOTHER CORE CAN LAND INSIDE A PROGRAM'S LOG LINE** (4 of 371 `uterm_test` runs by 2026-12-08, 0 in 124 since; the klog ring has no cross-core lock) -- details in bugs-details.md
- [ ] **A KILLED, HUNG BOOT LEFT `disk.img` WITH AN INODE WHOSE CHECKSUM FAILS AND 110 LEAKED BLOCKS** (3 `ktest_run`s, 2026-11-19 to 11-27; 0 in 936 since; a likely cause fixed 2026-12-24) -- details in bugs-details.md

## Seen once, cause never established

- [ ] **ONE BOOT IN WHICH NO DYNAMIC PROGRAM COULD START: EVERY SYMBOL LOOKUP IN LIBC AND LIBBASE FAILED FROM THE FIRST ONE.** -- details in bugs-details.md
- [ ] **THE ASUS'S R8153 STOPS ANSWERING ITS PHY-STATUS READS WHILE STILL CARRYING TRAFFIC.** -- details in bugs-details.md
- [ ] **THE LENOVO'S RTL8156B HALTED ITS BULK OUT ENDPOINT FIVE TIMES IN 10 MS UNDER SUSTAINED TRANSMIT** (2026-09-30, `speedtest -s` at 2.5 Gb/s, kernel 7c492c58) -- details in bugs-details.md
- [ ] **THE ASUS'S UE300 WENT SILENT WITH ITS LINK STILL UP: an address, `ifconfig` healthy, and not one packet through.** -- details in bugs-details.md
- [ ] **A REMOTE SHELL LINE LOST 12 BYTES ON THE ASUS AT `syscall_irq=on`, ONCE.** -- details in bugs-details.md
- [ ] **w16: DK'S TIEDE DID NOT QUIT FROM THE CONTROL MENU, ONCE, ON THE ASUS AT 1615174c** (2026-11-01, boot 864) -- details in bugs-details.md
- [ ] **`update` OVER A TELNET SESSION HUNG AFTER FETCHING THE NOTES, IN `block(tty)`, FOR OVER TEN MINUTES.** -- details in bugs-details.md
- [ ] **A DESKTOP CUBE CAPTURE SHOWED THE SAVER'S OWN "Cube" TASKBAR BUTTON** -- details in bugs-details.md
- [ ] **SHAPES' SPINNING TEAPOT TORE IN THE README'S `apps.png` (0e41efb6): the handle, the body's right edge and the spout jump sideways at the same heights, two frames of the spin in one picture.** -- details in bugs-details.md
- [ ] **TASK MANAGER READ `(Not Responding)` WHILE DRAWING AND ANSWERING CLICKS** (bare-metal laptop, 2026-09-02, once; NOT reproduced; the WM's log line had rolled out of the klog ring) -- details in bugs-details.md
- [ ] `stress 200` failed with "couldn't create test file" on the first command after a boot that had just replayed a journal transaction, then the identical command passed moments later -- virtio-blk, KVM
- [ ] **A GUI CLIENT READ A SESSION-FONT GLYPH CELL AS ENTIRELY BLANK ONCE** after many face and size switches (not reproduced; a refused `font_face_build()` plausible, NOT established) -- details in bugs-details.md
- [ ] One `etc_config_set()` write failed on a graphical boot, and did not reproduce
