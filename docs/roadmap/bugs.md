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

- [ ] **`delay_test`'S DISK CHECK FAILS EVERY RUN ON THE X99** (2026-11-23, 6 of 6 at 97f76a90 and on per-core run queues) -- details in bugs-details.md
- [ ] **THE ASUS FLASHES A RED PANIC SCREEN FOR ~200 MS WHILE REBOOTING, THEN RESTARTS -- ITS TEXT IS LOST.** -- details in bugs-details.md
- [ ] **A TREE OF SMALL FILES COPIES TO A QUICK-REMOVAL STICK AT UNDER 1 MB/s: EACH FILE IS 5 SMALL WRITES ON FAT32 AND 10 ON TFS3, ~30 MS EACH.** -- details in bugs-details.md
- [ ] **ON THE ASUS A CONNECT TO THE DEV HOST'S UPDATE SERVER SOMETIMES GETS NO SYN-ACK: `cannot connect ... connection reset by peer`.** -- details in bugs-details.md
- [ ] **SUSTAINED USB-STORAGE I/O STALLS THE WHOLE MACHINE UNDER QEMU (NOT ON THE ASUS).** -- details in bugs-details.md
- [ ] **A USB3 HUB RESETS THE BARE-METAL ASUS, AND EVERY SOFTWARE EXPLANATION IS NOW ELIMINATED.** -- details in bugs-details.md
- [ ] **UNDER `PROFILE=debug` THE FULL KTEST SUITE HUNG IN `[smp]` ON THE KERNEL LOCK WITH NO HOLDER RECORDED** (2026-11-22, 1 run in 1; `ktest smp` alone 7 in 7; cause NOT established) -- details in bugs-details.md

## Intermittent -- a rate, not a verdict
- [ ] **ONE BOOT IN WHICH NO DYNAMIC PROGRAM COULD START: EVERY SYMBOL LOOKUP IN LIBC AND LIBBASE FAILED FROM THE FIRST ONE.** -- details in bugs-details.md
- [ ] **THE ASUS'S R8153 STOPS ANSWERING ITS PHY-STATUS READS WHILE STILL CARRYING TRAFFIC.** -- details in bugs-details.md
- [ ] **ON THE ASUS A DRAGGED WINDOW'S BOTTOM PART MOVES "LIKE JELLY", NOT AT THE SAME PACE AS THE TOP.** -- details in bugs-details.md
- [ ] **aplay WAS STARVED DURING HEAVY DISK I/O, AND soundd PADDED THE HOLE WITH SILENCE -- NOT SEEN SINCE TRIM WAS BATCHED.** -- details in bugs-details.md
- [ ] **THE WINDOW OPEN/CLOSE ANIMATION SHOWS A PARTIAL WINDOW, AND A PARTIAL SHADOW WITH IT, ON REAL 1080p HARDWARE.** -- details in bugs-details.md
- [ ] **`menubar_test.py` FAILS ABOUT ONE CHECK PER RUN ON BARE METAL, NON-DETERMINISTICALLY, AND A CLICK SOMETIMES COMMITS TWICE -- measured 2026-09-17, the first time this tool has been run on hardware at all.** -- details in bugs-details.md
- [ ] ATA writes time out under host I/O pressure -- `dma write failed after 3 attempts (drive stayed busy, command never issued)`; measured 1 run in 3 locally on a clean disk, and it was CI's recurring red build until the filesystem moved to virtio-blk

## Seen once, cause never established
- [ ] **A REMOTE SHELL LINE LOST 12 BYTES ON THE ASUS AT `syscall_irq=on`, ONCE.** -- details in bugs-details.md
- [ ] **A KVM GUEST SLOWS DOWN OVER HOURS OF COMPILING: THE SAME LIBSTDC++ TESTS BUILD AT 1.8 s EACH ON A FRESH GUEST AND ~14 s LATE IN A LONG RUN.** -- details in bugs-details.md
- [ ] **`fstorture_test.py`: AFTER A FAT32 POWER CUT A REPLACED FILE READ BACK 0 BYTES, WHICH NO VERSION WAS** (`/mnt/fst/cut-23530604/c12`, seed 235306, cut 4) -- details in bugs-details.md
- [ ] **w16: DK'S TIEDE DID NOT QUIT FROM THE CONTROL MENU, ONCE, ON THE ASUS AT 1615174c** (2026-11-01, boot 864) -- details in bugs-details.md
- [ ] **`update` OVER A TELNET SESSION HUNG AFTER FETCHING THE NOTES, IN `block(tty)`, FOR OVER TEN MINUTES.** -- details in bugs-details.md
- [ ] **A DESKTOP CUBE CAPTURE SHOWED THE SAVER'S OWN "Cube" TASKBAR BUTTON** -- details in bugs-details.md
- [ ] **SHAPES' SPINNING TEAPOT TORE IN THE README'S `apps.png` (0e41efb6): the handle, the body's right edge and the spout jump sideways at the same heights, two frames of the spin in one picture.** -- details in bugs-details.md
- [ ] **THE ASUS'S UE300 WENT SILENT WITH ITS LINK STILL UP: an address, `ifconfig` healthy, and not one packet through.** -- details in bugs-details.md
- [ ] **TASK MANAGER READ `(Not Responding)` WHILE DRAWING AND ANSWERING CLICKS** (bare-metal laptop, 2026-09-02, once; NOT reproduced; the WM's log line had rolled out of the klog ring) -- details in bugs-details.md
- [ ] `stress 200` failed with "couldn't create test file" on the first command after a boot that had just replayed a journal transaction, then the identical command passed moments later -- virtio-blk, KVM
- [ ] **A GUI CLIENT READ A SESSION-FONT GLYPH CELL AS ENTIRELY BLANK ONCE** after many face and size switches (not reproduced; a refused `font_face_build()` plausible, NOT established) -- details in bugs-details.md
- [ ] One `etc_config_set()` write failed on a graphical boot, and did not reproduce
- [ ] **THE ASUS DID NOT COME BACK FROM A FLASH-REBOOT, and ten minutes later it was not on the network at all.** -- details in bugs-details.md
- [ ] **A KILLED, HUNG BOOT LEFT `disk.img` WITH AN INODE WHOSE CHECKSUM FAILS AND 110 LEAKED BLOCKS** (2026-11-22; again 2026-11-27 -- 3 of 721 recorded `ktest_run` runs show the same 9 failures) -- details in bugs-details.md

## Reproducible

- [ ] **`dos16_hostcheck.py --positive-control`: "c->jseg ignores the mode" STAYS GREEN** (every run, PRE-EXISTING: measured 2026-12-14 on 4cb044227 and 2026-12-27 on 8f280d6fc) -- details in bugs-details.md
- [ ] **w16: THE WINDOWS TUTORIAL'S PAGES 33-37 SHOW WRITE'S OPEN DIALOG WITH A DIMMED CAPTION; 3.11 SHOWS IT LIT** (since the review round after 215423d6, measured 2026-11-16 with `wb_walk.py`: ~10,000 pixels a page, every one the dialog's caption and frame) -- details in bugs-details.md
- [ ] **UNDER OVMF ON i440fx, THE PIIX IDE DISK'S FIRST DMA READ NEVER COMPLETES** -- details in bugs-details.md
- [ ] **w16: A PROGRAM'S CW_USEDEFAULT WINDOW OPENS 632x408, AND REAL 3.11 OPENED PAINTBRUSH AT 0,0 636x408.** -- details in bugs-details.md
- [ ] **w16: A DROPPED COMBO BOX IN THE OPEN DIALOG MISHANDLES KEYS -- Enter does not close the file-type list, and the drive list's Down did not move once.** -- details in bugs-details.md
- [ ] **THE RTL8156B's SUPERSPEED LINK ON THE YOGA FLAPS INTERMITTENTLY -- UNDER LINUX TOO.** -- details in bugs-details.md
- [ ] **ON THE KABY LAKE DESKTOP NO DEVICE HAS LINKED SUPERSPEED YET.** -- details in bugs-details.md
- [ ] **THE LENOVO'S RTL8156B HALTED ITS BULK OUT ENDPOINT FIVE TIMES IN 10 MS UNDER SUSTAINED TRANSMIT** (2026-09-30, `speedtest -s` at 2.5 Gb/s, kernel 7c492c58) -- details in bugs-details.md
- [ ] **THE LENOVO'S RTL8156B DROPS OFF THE BUS: ITS SUPERSPEED LINK FAILS INTO SS.INACTIVE, WITH THE ADAPTER STILL PLUGGED IN.** -- details in bugs-details.md
- [ ] **A `stat` ON `/` WAITS 1-3 ms ON AVERAGE BESIDE A STREAM OF CREATES -- THE CREATE'S OWN HOLD. UNDER A `diskbench` WRITE LOAD THE 120-240 ms COMMIT STALL (fslock 5c-2) AND THE ~5 ms TAILS (by 2026-11-11) ARE GONE.** -- details in bugs-details.md
- [ ] **DELETING A LARGE FILE STILL STOPS THE MACHINE ~0.008 ms PER MiB.** -- details in bugs-details.md
- [ ] **A SUPERSPEED DEVICE CAN LAND ON THE USB2 COMPANION PORT AT FULL-SPEED AND NEVER BE ADDRESSED, AND THIS IS A DIFFERENT SIGNATURE FROM THE ENTRY BELOW.** -- details in bugs-details.md
- [ ] **THE COMMAND RING STALLS AFTER ONE SUCCESSFUL COMMAND -- CAUSE FOUND AND FIXED, RATE NOT RE-MEASURED.** -- details in bugs-details.md
- [ ] **THE RATE IS 1 BOOT IN 50, AND EVERY OCCURRENCE FOLLOWED A FLASH REBOOT (2026-09-20).** -- details in bugs-details.md
- [ ] **USB ENUMERATION IS INTERMITTENT ON BOTH TEST MACHINES** (the ASUS and the Lenovo, 2026-09-05: two chipsets, one failure, so likely SaunaOS's bug) -- details in bugs-details.md
- [ ] **A WEDGED USB DEVICE: WHAT THE SOFTWARE REPLUG CAN AND CANNOT DO.** -- details in bugs-details.md
- [ ] **A device on the laptop's internal port 5 never enumerates** -- details in bugs-details.md
- [ ] **A USB wireless mouse intermittently does not bind on the laptop** (every measurement below is the ASUS; the Lenovo lost its keyboard AND mouse the same way on 2026-09-05, so read this as a fault with two witnesses rather than one machine's) -- details in bugs-details.md
