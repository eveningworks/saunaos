# Roadmap details: The GUI -- w16, DOS and Retro Launcher

The long form of the open items in [roadmap.md](../roadmap.md)'s **The GUI**
section, its four retro subsections: *Running 16-bit Windows programs (w16)*,
*Running DOS programs (the DOS layer)*, *w16, DOS and Retro Launcher on Linux* and
*A retro games PC on a CRT*.
Each block is under a heading that is its item's title, and a new item's details
in those subsections go here too; the rest of the GUI is [gui.md](gui.md), and
[roadmap-details.md](../roadmap-details.md) is the index over this folder.

### DOS: the Voodoo's pixels generated at run time for a mode the compiled table lacks (86Box's shape) -- a game no recording has listed

The pixel loop is compiled in C for each mode the swept games draw most
(`voodoo16_modes.h`, 2026-12-12, `docs/design/voodoo-design.md`): with the
five mode registers constants it costs a third or more less than the
generic loop (Carmageddon's race 86 -> 54 cycles a pixel on the dev host,
Tomb Raider 72 -> 48; on the ASUS Carmageddon's race 11 -> 18 frames a
second, Descent II's level 26 -> 54), and the table covers ~99% of each
game's pixels. A
game not yet recorded draws through the generic loop until its modes are
added -- a line each, from `dos16_check voodoo-replay F --generic`.

**What run-time generation would add, and what it would not.** 86Box
emits x86 for each mode a game sets (`vid_voodoo_codegen_x86-64.h`), so
every mode is covered with no list. Where the table hits, the code would
be what GCC already made: no faster. Wider SIMD is not the lever either:
a loop four pixels a pass (SSE, the depth and chroma tests as masks) beat
the compiled scalar loop by ~7% on Carmageddon's main mode, the texel and
fog-table reads -- scalar per pixel -- being the cost. So this pays only if
games keep arriving whose modes nobody has recorded; until then, a table
line per game is the cheaper way.

### DOS: a load from the 3D card's window done in the block, as a store is -- most of what Screamer 2 still hands the interpreter

8Bh is 53 of the 64 million call-outs of 70 s on the ASUS, its race and
menus. `jit16_card_store()` is the shape: the window's `rd` called with the
arena offset. A status read may settle and cut the run, which the exit
already covers. It saves CPU time; on the ASUS the drawing is the limit.


## Running 16-bit Windows programs (w16)

The whole plan, the routes and the case against each are in `docs/design/w16-design.md`; these entries carry only what the one-line items cannot.

- [ ] **w16: Help Viewer's rest.** BUILT 2026-10-21 (History list, 2026-10-21: a popup under the History button, newest first, session only): `lib/uhlp` reads WinHelp 3.0/3.1 files (every .HLP of Windows 3.11 opens, every link resolves, ASan/UBSan clean; `tools/hostchecks/uhlp_hostcheck.py` checks it against written files and a fuzz of mutated ones), `ui/uui_helpview` draws a topic, `/bin/wm/apps/hlpview` is the A2 viewer (Contents as the links' tree, keyword Index, full-text Find, Back/Forward, browse sequence, pop-ups, zoom, copy), and `WinHelp()` opens it through `/bin/hlpbroker`. Picked 2026-10-21: everything, the setting in Retro Launcher's Options + per program, and WINHELP.EXE as an option. Windows' own WINHELP.EXE also runs under w16 now (thirty-six more calls) and is the Help setting's other choice. Macros built 2026-10-21 (`lib/uhlpmac`: jumps, pop-ups, commands, marks, `IfThen`, buttons under the contents list; the Glossary button of 28 of Windows 3.11's 41 files); not built: `Annotate`, `Print`, `SetContents`, secondary windows, menus a file adds (each says so in the log); `ExecProgram` is refused on purpose. Built 2026-10-21 from the side-by-side with WINHELP.EXE (under w16 and on the real 3.11 VM): WMF pictures (`ui/uwmf_draw`, MSMAIL.HLP's Expand/Collapse strip; sized from HIMETRIC at 96 dpi), the non-scrolling region found by record address (it was never found) and drawn in the file's main-window colour (RASPHONE.HLP's grey), window names and captions from the right offsets, a hanging header row's border from its first line, the topic's top margin, plain hidden hotspots, and a damaged last |TOPIC block kept up to the damage (the Finnish PACKAGER.HLP opened nowhere before). Still to build: bookmarks, annotations. Not built on purpose: 3.1 "new font" tables -- no 3.11 file, English or Finnish, has one to check a reader against.

- [x] ~~**Stage 1: the 16-bit CPU interpreter.** The foreign check needs the host kernel's `modify_ldt` (`CONFIG_MODIFY_LDT_SYSCALL`); a host without it skips the check and says so, it does not pass.~~ DONE 2026-10-18: about 600k random instructions match the host CPU, undefined flags masked; x87 is not emulated (a fault that says so).
- [x] ~~**Stage 2: toywm's undecorated windows and client-started move/resize.** A new layer boundary: the client, not the WM, draws the frame of such a window, and asks the WM to run the drag. The taskbar button, focus and Alt+F4 stay the WM's.~~ DONE 2026-10-18 -- `docs/decisions/gui-compositor.md`, "A client may draw its own frame and ask the compositor to run its drags".
- [x] ~~**w16: a fault or an unimplemented call as a crash report.**~~ DONE 2026-10-19: the Windows 3.1 Application Error box in the program's window, then `abort()` with `set_abort_message()` naming the call or the fault, CS:IP and the registers as the fault found them -- `docs/decisions/kernel-debugging.md`, "A program's last words are an address, read at the crash". `/usr/share/w16/fault.exe` faults on a click and calls ExitWindows on a right click.
- [x] ~~**w16: INI files on drive C:, and the Win16 Programs launcher with per-program settings.**~~ DONE 2026-10-19: the profile calls read and write real INI files below `drive_c` (`/home/user/Win16`; a bare name is in its `WINDOWS`, as 3.1 put it). `/etc/win16.conf` holds the defaults -- scale, frame, the version GetVersion answers, what a fault does, trace, drive C: and the folders the launcher looks in -- and `/etc/win16/<program>.conf` the first six for one program, keyed by its path, as Windows' compatibility settings are keyed by the executable. The launcher (`/bin/wm/apps/win16`) learns each program's description, icon and how much of what it imports `w16` has from `w16 --check`, so it parses no program itself, and shows the last run from `/var/lib/win16/<program>.last`.
- [x] ~~**w16: a program's missing calls in a window of their own, with names and kinds for every Win16 DLL.**~~ DONE 2026-10-19: `win16 --calls FILE` (the details panel's Missing calls... button) lists module, ordinal, function and kind with a chip per module (`ui/uui_chips.h`), a search, Copy, Save as text and Show all imports -- Dependency Walker's shape. The name table covers COMMDLG, SHELL, KEYBOARD, SOUND, SYSTEM, TOOLHELP, MMSYSTEM, DDEML, OLECLI, OLESVR, LZEXPAND, VER and WIN87EM beside KERNEL, USER and GDI, and KERNEL's constants; each export's kind comes from the generator's `KIND_RULES`. `uui_table` sorts any number of rows now (it stopped at 256, and Write imports 262).
- [x] ~~**w16: the menu bar from the MENU resource, accelerators, dialogs from DIALOG resources, MessageBox.**~~ DONE 2026-10-19: Minesweeper's Game and Help menus, Best Times, Custom Field and About all work; `/usr/share/w16/dialog.exe` is the committed sample `w16_gui_test.py` drives. The choices that day: a dialog is an owned window (not a toolkit popup), ShellAbout in 3.1's layout with SaunaOS where 3.1 named itself, and WinHelp saying it cannot show a .HLP file.
- [ ] **w16: the main window's paint 3.11 still has pending at a program's first GetMessage.** SkiFree 1.0 (the author's 16-bit build, local only) shows, paints and then blocks in GetMessage; any message at all lets its PeekMessage loop run the first frame, which is the start screen (logo, skier, signs). On real 3.11 that screen appears with no input; under w16 the slope stays white until a click or key. Measured 2026-11-01 on the reference VM with patched copies that drop one class of message before dispatch: dropping mouse (0x2xx) or key/timer (0x1xx) messages still draws it, dropping WM_PAINT or every message for the main window leaves it white, and never showing the status child still draws it -- so 3.11 has a WM_PAINT for the main window queued after its UpdateWindow, and w16 does not. What invalidates it there is NOT established (the program calls no InvalidateRect on that path; the Enter key's release is ruled out -- held down, the screen still drew).
- [ ] **w16: CreateFont with no face name, 14 high and 6 wide, gets the System font.** Watzee (Open Watcom's sample, built locally) asks CreateFontIndirect for lfHeight 9/10 of the system font's height and lfWidth 2/5 of its widest character, FW_NORMAL or FW_BOLD, no face name; on the reference VM (2026-11-01) its score-table labels come out in a smaller, narrower face than the BONUS and TOTAL rows' System font, and under w16 every label is System. Which face 3.11's mapper chose (MS Sans Serif's 8 point is the guess) is NOT measured -- GetTextFace on the reference is the experiment -- and a change to the mapper reaches every program, so it wants the comparison run over the others too.
- [x] **w16: a dialog placed where its template says.** DONE 2026-11-01: a popup at CreateWindow's x, y, a dialog at its template's (Wine's DIALOG_CreateIndirect: the template's x, y its CLIENT AREA's from the owner's client corner, DS_ABSALIGN from the screen's, then moved wholly onto the screen), a MoveWindow passed on; toywm keeps a placed dialog at its offset from the owner (`WIN_REQ_DIALOG_PLACE`), and a drag of it comes back as WM_MOVE. w16's own boxes (MessageBox, the common dialogs) stay centred. Before: 3.1 put a dialog at its template's x and y, in dialog units from the owner's client corner (Minesweeper's Best Times just under its counters); toywm opens an owned window centred on its owner, or on the screen when it does not fit, and has no request a client could move it with.
- [ ] **w16: a dialog template's x lands 3 px left of 3.11's.** Notepad's Page Setup (template 10,10 dialog units, 8 point: base units 7 x 13) measured 2026-11-01 against the reference VM: its frame's top-left at 20,34 from Notepad's window corner there, 17,34 under w16. y is (10 x 13 / 8 = 16) + the menu's and caption's rows - the dialog's frame and caption, to the pixel; x has 10 x 7 / 4 = 17.5 where 3.11 behaves as 20.5. Which base unit or rounding 3.11's x used is NOT established -- a second template with another x would tell.
- [x] ~~**w16: the other standard controls.** BUTTON's check box, radio button and group box styles, LISTBOX and COMBOBOX; a dialog naming one stops the program today with "a dialog control of class ... is not supported yet". Notepad's Find and Write's dialogs need them.~~ DONE: all of them are in `ctl16.c` and `list16.c` (Notepad's and Write's dialogs use them), and owner-drawn lists and combo boxes since 2026-10-21 (Character Map's font list) -- dialog.exe's Number dialog has one `w16_gui_test.py` reads by pixel.
- [ ] **w16: TrueType text hinted and drawn bilevel, as 3.1 drew it.** Side by side with the reference VM (Character Map, 2026-10-21) w16's TrueType text has grey edges where 3.1 drew solid pixels from hinted outlines. Its WEIGHT is not the gap -- measured with the cells both sides draw, w16 has about 1.0-1.2x 3.11's ink (a first measurement that said "lighter" counted a row of boxes w16 did not draw). Neither cheap fix works: a coverage threshold breaks strokes without the hints (Symbol's capitals lose parts), and darkening adds ink 3.11 does not have. The route is the TrueType bytecode interpreter -- FreeType's runs the fonts' own instructions -- then whole pixels from the hinted outline.
- [x] ~~**w16: Windows-1252's 0x80-0x9F drawn.**~~ DONE 2026-10-21: SaunaOS's shared glyph slots stop at ASCII and 0xA0-0xFF, so those bytes drew as spaces. A ring-3 `struct ugfx_font` may now carry its own cells for 0x7F-0x9F (`c1_glyphs`), and w16 fills them from the font it holds: a 3.11 .FON's own glyphs, a TrueType face through 3.1's ANSI table (Windows-1252 before the euro, Z-caron and z-caron, read off 3.11's Character Map), and the face's box where the table has no character. The shared slot ABI is unchanged, so only Windows programs gain them; a SaunaOS app showing curly quotes would still need the slots widened.
- [ ] **w16: the sound driver's voices played.** OpenSound, SetVoiceNote and StartSound answer as if the notes played; SaunaOS's sound could play them as square waves, as the PC speaker did.
- [x] ~~**w16: fractional scales (1.25x to 3x) with a choice of Sharp, Pixels or Smooth.**~~ DONE 2026-10-19 from the "Win16 fractional scale" canvas: the scale steps 1, 1.25, 1.5, 1.75, 2, 2.5 and 3 (`scale16.c`, kept in quarters so a size and a pointer convert exactly both ways); `method` -- per program and in Options -- says how a pixel spreads between whole steps: Sharp (sharp-bilinear, the default), Pixels (nearest) or Smooth (bilinear), the three DOSBox and RetroArch offer; Auto is the step nearest the screen's width over 1280, so the ASUS's 1920 screen gets 1.5x.
- [x] **w16's fixed tables grown on demand.** DONE 2026-10-28. The message queue is a ring grown when full (`w16_queue_room()`), timers and remembered resources grow, and GDI objects live in blocks of 256 that never move, since a `struct w16_gdiobj *` is held across a new object -- bounded by the handle space, `W16_GDI_BASE` + 4 * slot in a 16-bit word, which logs when it runs out. The window table and the menus were born grown, and the window classes, the atoms and the local heap's blocks and handles grow since Notepad (2026-10-19).
- [x] ~~**w16: KERNEL's constants answered from the spec's values.**~~ DONE 2026-10-19 for `__AHSHIFT`, `__AHINCR` and `__WINFLAGS`; the selector ones (`__0040H` and the rest) need real-mode memory w16 does not map. They are equates, not calls: a program imports one to have the loader patch its value in.
- [x] ~~**w16: the launcher's Run with trace.**~~ DONE 2026-11-01: the details panel's split Run button runs a program with a trace, and after a stop its footer's Open the trace opens the file in Log Viewer.
- [x] ~~**w16: Move and Size on the control menu.**~~ DONE 2026-12-14: toywm moves and sizes any window from the keyboard (`wm_kbdmove.c`: its window menu's Move and Size, Alt+F7 and Alt+F8 -- the ordinary drag with the button held for it, the arrows moving the pointer 8 px, Enter or a click to end, Esc to undo), which a self-framed client asks for with `WIN_REQ_MOVE_START`'s `WIN_KBD_MOVE` / `WIN_KBD_SIZE`; w16's main window and dialogs ask it, and a child (an MDI document, a group) runs 3.1's own outline loop in `user16.c`. `kbdmove_test.py`.
- [ ] **Several top-level windows per uapp process.** (Owned dialogs done 2026-10-19: `uapp_window_desc` gained `on_draw`, pointer hooks and `UAPP_WIN_NO_DECOR`, which is what w16's dialogs are.) `uapp_window_open()` opens only widget dialogs owned by the main window, one level deep, with no pixel `on_draw`; a Win16 program may create any number of top-level windows and owned popups.
- [ ] **w16: Lighthouse playable.** Sierra's 1996 adventure (the user's CDs, local only) installs with its own Setup and plays its intro since 2026-11-14 (`docs/design/w16-design.md`, stage 4). **2026-11-15: the JIT (`docs/design/w16-jit-design.md`, stage 1) runs it 53 MIPS on the ASUS (19 interpreted), its recommended machine's range; whether its rooms play well there is the open part.** What is left was measured, not guessed: the interpreter ran 20 MIPS under KVM on the dev host (`--trace`'s every-16M-instructions line gives the rate), ~29 after the descriptor cache. **On the ASUS, 2026-11-15** (a timing build: wall time, and time inside each module's calls): ~11 MIPS, ~90% of it the program's own code; the scheduler then gave a lone busy process half the CPU, `PeekMessage` slept 1 ms per empty answer and the CPU's small copies were calls -- all three fixed the same day, and it runs ~21 MIPS. The rest is the interpreter: `docs/design/w16-jit-design.md`. SCI decodes its Robot and VMD videos and its pictures in its own 32-bit code, so scene changes take seconds. It runs fullscreen, fitted at 4:3 (`docs/decisions.md`). The intro is drawn interlaced (alternate rows black) -- most likely SCI32's own "black-lined" video, which ScummVM offers as an option; NOT established against the real thing. Disc 2 needs a CD change (its own item). Test with `../saunaos-other/scripts/lhvm.py` (slot 6, both images staged in seconds now that `tfs3_writer` writes a file in one pass): `start`, `game`, `qclick X Y` (the REAL pointer: the debug console's injected click is gone after one event, and the game follows the pointer), `shot NAME`.
- [x] ~~**`mprotect()` and W^X for anonymous memory, with a `prot_exec` pledge promise.**~~ DONE 2026-11-15: `SYS_MPROTECT` (anonymous memory only; regions split as `munmap` does and fold back when a run of one protection rejoins), PROT_WRITE with PROT_EXEC refused with -EACCES by `SYS_MMAP`, `SYS_MPROTECT` and the ELF loader (a W+X segment; none of the 3,786 ELFs the build stages has one), and the `prot_exec` promise for executable memory a program could have written -- anonymous, or a file outside `/bin`, `/lib` and `/tests` (`docs/decisions/kernel-memory.md`, "W^X for every mapping, and executable memory a program wrote needs `prot_exec`"). `PROT_NONE` followed on 2026-11-19 (`docs/decisions/kernel-memory.md`, "`PROT_NONE` keeps the data, costs nothing until made accessible, and the arena is 64 TiB"). KTESTs in `kernel/mm/mprotect_test.c`, ring 3 in `mmap_test.c` and `sandbox_test.c`. Found 2026-11-15: `SYS_MMAP` (2026-08-28, after the W^X work above) takes `PROT_WRITE | PROT_EXEC` together on an anonymous mapping and the fault path maps the page writable AND executable, so W^X does not hold for anonymous memory -- in any process, sandboxed ones included; there is no `mprotect()` and no promise covering exec. The plan: `SYS_MPROTECT` on anonymous regions (split as `munmap` does, rewrite W/NX, flush), W|X refused by both calls (-EACCES, OpenBSD's), a promise for `PROT_EXEC` on anonymous memory, KTESTs (W|X refused, RW->RX runs, RX->write faults, a pledged process without the promise refused). Check first that nothing maps W|X today (the dynamic loader maps file segments R+X).
- [x] ~~**w16: a JIT for 32-bit code.**~~ DONE 2026-11-15, stage 1 of `docs/design/w16-jit-design.md`: blocks of a Win386 program's 32-bit flat code re-emitted as x86-64 with lazy flags, every access checked before it acts, what the translator lacks called out to the interpreter from inside the block, stores into translated code dropping it by 64-byte line; one arena flushed when full, W^X by `mprotect` under `prot_exec`. The `jit` setting, `--no-jit`, `--jit-threshold`, `--stats`. Lighthouse 19.3 -> 53.3 MIPS over its own time on the ASUS (61 -> 159 under KVM on the dev host); `cpu16_hostcheck.py` runs the 32-bit cases and sequences of them through it against the interpreter.
- [x] ~~**w16: the JIT's blocks chained.**~~ DONE 2026-12-06, stage 2 of `docs/design/w16-jit-design.md`, in QEMU's shape: a direct exit's JMP patched to the next block's body (each block keeps the exits linked into it, pointed back by the dispatcher when it is dropped -- never from inside a call-out), an indirect one (RET, JMP and CALL r/m) through a 4096-entry jump cache looked up from the block, the budget checked at every exit; port I/O called out with the run's count added to `c->steps` first. Quake's timedemo 14.3 s -> 9.5 s on the dev host, the dispatcher's runs ~600 million -> 7.1 million. Its smallest case, a block branching back to its own start, BUILT 2026-12-04. Measured 2026-11-15: blocks average ~5.3 instructions and the ASUS ran 680 million of them in 75 s of Lighthouse, a table lookup and a guard check between every two.
- [ ] **w16: an installer's Program Manager groups as Retro Launcher entries.** Picked 2026-11-14: w16 answers PROGMAN's DDE commands (`[CreateGroup(...)]`, `[AddItem(cmd,title,icon)]`) by adding the programs to Retro Launcher's list, as Wine's Program Manager DDE server turned them into menu entries. Sierra's Setup now shows a "DdeConnect returned 400A" box per item and goes on.


## Running DOS programs (the DOS layer)

The plan and what each stage built are in `docs/design/dos-design.md`; these entries carry only what the one-line items cannot.

- [ ] **DOS: the video BIOS's and line editor's BDA fields are the physical BDA's, not the running VM's.** Found 2026-12-14 with the windowed prompt's lost keys (`kbd16.c`, fixed). `conline16.c` (the cursor shape at 40:60, the rows at 40:84), `vbe16.c` (a VESA mode's 40:4A-40:86, 4F03h's 40:49) and `vgacard16.c`'s `vga16_text_cell_h()` and graphics-text paths read or write `d->mem` at the BDA, where the convention (`docs/conventions/gui-desktop.md`, page tables) says `dos16_rd8()`/`dos16_wr8()`. Harmless outside WIN386; inside it they read another VM's fields. The screen snapshot's own reads may stay physical only if they run where the page tables are not the CPU thread's -- check each.
- [x] **Windows 3.11's own enhanced mode: a DOS prompt in a window -- Alt+Enter opens it, and it paints black.** Found 2026-12-14 (the full-screen prompt built that day: `docs/design/dos-design.md`, "Windows 3.11's DOS prompt as built"). Repro, local only: `dos16_check run` a batch with `C:`, `CD \WINDOWS`, `WIN DOSPRMPT.PIF` on the reference VM's WINDOWS folder, `--mem 16 --ms 18000 --keys '{w9000}ver\r{w1000}{alt}\r{w4000}dir /w\r'`, `--ppm F --every 2000`: the "MS-DOS Prompt" window has its frame, its scroll bars and a cursor that moves, and black inside; nothing typed after appears; Alt+Enter back to full screen shows only what was written after it. RULED OUT: the attributes (a VM's screen was cleared to 00h by the mode set's physical write -- fixed, it goes through the page tables); DOS's text drawn over Windows' desktop (the BIOS took graphics from the card's registers -- fixed, 40:49); VDD reading text through planes 0 and 1 (a trace of the planar window shows it reads only plane 2 while saving -- it takes B8000 directly; the plane copy written for it was reverted). NOT KNOWN: what WINOLDAP's grabber (VGA.3GR) gets from VDD for the window. The next experiment: dump the VM's B8000 through its own page tables while it is windowed, and VDD's view of its mode (the trapped CRTC and GC writes), to see whether the text ever reaches the copy the grabber paints from. Our INT 10h's cursor is written straight into the card's CRTC (`bios16.c`'s `cursor_set_on()`), which VDD does not trap either. **Built 2026-12-14.** The ruled-out "takes B8000 directly" was wrong: VDD saves the text with the graphics controller's register 6 at 07h -- A000's 64 KiB, odd/even still on -- and reads it through its own linear alias of A000 (4A0000h), which the plane trace never saw because our VGA had no window there; it copied the arena's stale bytes (00 00 00 FF: black, and white 8-pixel stripes once anything was drawn). Found by watching the frame VDD maps at the VM's B800 for writes (a REP MOVSD from 4A0000h) and logging the VGA's register writes before it. Fixed in `vgacard16.c` (`is_text_at_a000()`, the window's `planar` 3). Typing in the window then lost every other key: `kbd16.c` kept the BIOS's buffer and shift states in the physical BDA, not the VM's; it goes through the page tables now. Tests: `tools/w16/dos/oddeven.asm`, `pgmon.asm`'s last step, and locally `wfw_real()`'s prompt into a window and back.
- [x] **Windows 3.11's own enhanced mode, stage 2: paging and CONFIG.SYS's DEVICE= -- the real EMM386.EXE running a DOS game.** BUILT 2026-12-12: `docs/design/dos-design.md`, "Stage 2 as built". Why the three go together (found 2026-12-12, planning stage 1): EMM386 turns paging on whatever its switches, to map UMBs and the EMS frame, and it is a device driver loaded by `DEVICE=`, which our DOS has never read. Paging in `cpu16`'s interpreter is a soft TLB in front of the arena (#PF with CR2, INVLPG, CR3 reloads; the JIT off while CR0.PG is set until stage 4). The trap is the C side: DOS's calls reach guest buffers as `seg << 4` in the arena (`cpu16_ptr*()`), so under paging a file read into the EMS frame would land in the wrong place -- every such pointer must go through the page tables, a buffer crossing pages that are not adjacent bounced or taken page by page. `DEVICE=`: the INIT request packet, the device header chain (EMMXXXX0 is how programs find EMS), the driver's resident size. Fixture: `EMM386.EXE` from the local Workgroups 3.11 and MS-DOS 6.22 sets (local only), checked against the reference VM. The plan: `docs/design/dos-design.md`, "Windows 3.11's own enhanced mode".

- [ ] **The DOS Sound Blaster lacks the MPU-401's intelligent mode, MIDI input, E2h's DMA identification and the ASP; recording gives silence.** Left from the leftovers batch (2026-12-04, `userland/utils/w16/sb16.c`): the MPU-401 acknowledges intelligent mode's commands (and answers ACh/ADh) but has no sequencer -- tracks, conductor, timer -- which some pre-General-MIDI games drive (DOSBox's `mpu401=intelligent`); nothing reads MIDI in (the DSP's 30h/31h, the MPU's input); E2h is left out because its only source is DOSBox's reverse-engineered increment table, GPL-2.0+, which the maintainer chose not to take into w16 (2026-12-04); the ASP (0Fh, F9h); and recording writes silence through DMA. No MT-32: MIDI plays General MIDI through the SoundFont.

- [ ] **DOS snapshots survive a w16 update: named fields with versions, QEMU's VMState shape (picked 2026-12-07).** Today (`userland/utils/w16/dossnap16.c`) a snapshot holds each struct as raw bytes checked only by its size, so a field added anywhere in the CPU or a device makes every older snapshot "Older w16" -- and `dos16.h` and `cpu16.h` changed 23 and 19 times in the week before snapshots shipped. Real systems: QEMU's VM snapshots and live migration survive upgrades because each device describes its state as a `VMStateDescription` -- named fields, a `version_id` and `minimum_version_id`, optional subsections -- while DOSBox-X and RetroArch tie save states to the emulator's version and warn they may not load after an update. Picked: QEMU's shape, roadmapped rather than built at once. Each struct a snapshot holds (struct dos16 and the structs inside it, cpu16 and its descriptors, the private ones: the DPMI client, XMS, EMS, a shell, a batch file) gets ONE table of `{name, offset, size}` built by a macro next to it, and a section version; the file writes a field as its name, length and bytes; a load matches by name, a field the file lacks keeps the fresh machine's power-on value, one it has that this w16 no longer has is skipped, an integer whose width changed is widened or narrowed, and only a section whose version is past what this w16 reads (a change of MEANING: a field's units, a mode's encoding) refuses the snapshot. A build check (beside `tools/checks/`) fails when a struct gains a field its table does not list -- comparing the table's covered bytes with the struct's, padding allowed -- so the convention "A DOS machine's new state goes in its snapshot" (`docs/conventions/gui-desktop.md`) is enforced, not remembered. The pointer handling, sections and order stay as they are; the OPL3's bytes stay opaque, versioned by `uopl_state_size()`. Test: a snapshot written by the commit before a field is added restores on the commit after (the host check builds both, as `bisect_build` does), plus the existing snapshot section.

- [ ] **DOS has no drive C: of its own: a DOS C: setting with stage 5's panel, and DOSBox's MOUNT at the prompt.** Today DOS programs and the DOS Prompt share Windows programs' drive C: (`drive_c`, `/home/user/Win16`); `w16 --prompt FOLDER` starts in FOLDER but shows it on the drive that holds it (Z:, or D:-Y: when one maps it), and a per-program `.conf` can override `drive_c`. Picked 2026-12-04: wait for stage 5 -- a DOS drive C: setting there, the default when unset still Windows' C: -- and with it DOSBox's `MOUNT X folder` / `MOUNT -u X` at the prompt, for that window's session (no arguments: list the drives). Real systems: DOSBox mounts C: per configuration (`mount c` in `[autoexec]`), Boxer gives each game bundle its own C:, NTVDM used the real C: with a PIF's start folder.

- [x] ~~**The JIT for 16-bit protected-mode code: Tyrian lags and its music crackles on the ASUS.**~~ DONE 2026-12-04, stage 3 of `docs/design/w16-jit-design.md`: every protected-mode code segment is translated -- Win16 programs' and Borland RTM programs' 16-bit code (16-bit operands and ModRM, addresses and IP wrapping at 64 KiB, SP not ESP), its blocks reading each segment's base and reach from `c->jseg` at run time so a called-out LES or POP ES does not end them, keyed on CS alone; a block that branches back to its own start loops inside itself up to the step budget. Measured on the ASUS (`w16 --stats`, Tyrian's demo through a batch file that sets the DOS date to November, since December's question waits for a key): the emulated clock was at 55% of real time and the picture changed 12.9 times a second; after, 88% and 20.7 over the whole 90 s, and exactly real time from 30 s on. THE CAUSE WAS MOSTLY THE PACING, NOT THE INTERPRETER: max speed scaled each emulated millisecond's count toward that millisecond's own cost, which in a game differs by far more than its count (a wait loop vs a frame drawn through far calls), so emulated time fell behind with the JIT or without; it now paces on a 32 ms window (`dosapp16.c`'s `max_pace()`), and the interpreter alone keeps real time in the demo too. What the JIT adds is headroom: ~340,000 instructions an emulated millisecond against ~30,000. Also: INT 33h's calls without a pointer answered in protected mode (Tyrian polls the mouse ~300 times an emulated millisecond; each had been two mode switches), and `--stats` for DOS programs. Tests: `cpu16_hostcheck.py`'s `16 jit` and `16 jit seq` (instruction counts compared too) with six controls, Tyrian's picture through the JIT against the interpreter's in `dos16_hostcheck.py`, gdi.exe's in `w16_gui_test.py`'s `jit_picture`.

- [x] **Unreal mode: a program's own switch to protected mode and back, keeping 4 GiB segment limits in real mode -- Ultima VII and Comanche.** Asked for 2026-12-06. UNREAL (flat or big real) MODE is a 386 trick: switch to protected mode (LGDT, CR0.PE), load DS/ES/FS/GS from descriptors with a 4 GiB limit, clear CR0.PE without reloading them, and real-mode code then reaches all memory through 32-bit offsets (67h), DOS and the BIOS still called directly -- a segment load in real mode rewrites only the hidden base, never the limit. Origin's Voodoo memory manager (Ultima VII: The Black Gate, Serpent Isle) and Comanche: Maximum Overkill run so; they refuse EMM386, since V86 mode cannot set CR0.PE, which is the `HIMEM only: real mode` memory manager here. What it takes: (1) under `dos_manager=himem`, a program's own LGDT, MOV CR0 and far jump honoured -- a minimal protected mode of the program's GDT entries, not the DPMI host's -- where `cpu16` now stops at the LGDT (the line above); (2) real mode KEEPING each segment register's cached limit across loads, as a 386 does, where `cpu16.c`'s `rm_fill()` resets it to FFFFh; (3) the JIT reading that limit: `jit16_x86.c`'s `real_sreg()` writes a constant 64 KiB reach, and `jseg_fill()` would take it from the cache; (4) A20 on, which it is. DOSBox models the hidden cache this way and runs both games. Ultima VII is the fixture to bring (it needs its own sound setup and a HIMEM-only machine); test against the reference VM booted HIMEM-only. **Built 2026-12-07**: `docs/design/dos-design.md`, "The program's own protected mode as built" -- the whole of it, raw switch included, at CPL 0; Ultima VII plays.
- [x] **The JIT does not translate a DOS program's own protected mode: DOOM under DOS/32A's raw switch, ~0.65 of real time.** Found 2026-12-07 building the raw switch. `jit16_run()` refuses `c->gpm`. The protected-mode translator keys a block on its selectors and `desc_gen`, and compiles 32-bit blocks' segments in, which holds for w16's own table because w16 bumps `desc_gen` whenever it changes a descriptor; the program's own tables change by the program's stores, and its loads of one selector value after rewriting the GDT entry would meet a stale block. The likely shape: bump `desc_gen` when a load reads a descriptor different from the register's last one (`gpm_load()`), and measure whether an extender that reloads segments in its hot loops then retranslates too often -- QEMU keys its blocks on the hidden descriptors' flags (CS base and D bit) instead. Measure with `dos16_check run DOOM.exe --manager himem --jit-stats` in a folder with DOOM rebound by DOS/32A's `SB.EXE /R /O DOOM.EXE`. **Built 2026-12-07** in that shape: `docs/design/w16-jit-design.md`, "The program's own protected mode" -- DOOM's 30 emulated s 42.1 -> 4.7 s on the dev host, 95% translated.

- [ ] **w16's JIT does not chain a direct far CALL or JMP in 16-bit protected mode: each goes through jit16_far_to() and the jump cache.** Measured 2026-12-10 on Jazz Jackrabbit's intro (20 emulated s, dev host, 8.5 s): 22 million far CALLs with an immediate selector (9A), each a call into `jit16_far_to()` and a jump-cache lookup where a near direct exit is a patched JMP; an estimated 3% of the time. QEMU chains across a CS change with `goto_tb` when the target is known; here an exit would carry its target's CS, `link()` would check that CS's descriptor against the target block's, and the block would load CS and its `c->jseg` entry inline (both fixed while `desc_gen` stands). The rest of Jazz's far transfers (RETF, CALL and JMP FAR [m]: 111 million) are indirect and already take the jump cache. Larger shares left in the same profile: the jump cache's lookups (~11%) and INT n's delivery, the stub's BOP and its IRET through the interpreter (~15%). `docs/design/w16-jit-design.md`, "The DPMI host's stubs inside a block".

- [x] **WfW's segment loads: ~14% of the host's time in real work (WinTach), each entry read, checked and parsed.** Measured 2026-12-15 with `tools/bench/wfw_bench.py` after Windows' own far transfers went into the block: 66 million loads in the run, 61 million of them a selector other than the one the register held, so a same-selector skip buys nothing. Each is `jit16_sreg()` -> `gpm_load_q()`: the entry read through the TLB, the 386's checks, `gpm_parse()`, the selectors-seen bookkeeping (`seen_same()`, a cache miss into a 16K-entry table) and `jseg_fill()`. QEMU does the same work per load (`helper_load_seg()`); what is left is its constant cost -- a memo by the entry's eight bytes would skip the parse and the reach, not the read. `docs/design/w16-jit-design.md`, "Windows' own far transfers in a block". BUILT 2026-12-15 as a memo by the entry's eight bytes and the generation, which skips the parse, the reach and the selectors seen: 8.51 s to 6.87 s (`w16-jit-design.md`, "The program's own tables' loads by memo").
- [x] **WfW's jump-cache lookups: ~8% of the host's time in real work (WinTach), one after every far transfer.** Measured 2026-12-15 (`wfw_bench.py --perf`): `jc_get()` after each of the 84 million far transfers and every indirect near exit, mostly the load of the slot and of the block behind it missing the cache. The direct far CALL and JMP (55 million of them) are "w16's JIT does not chain a direct far CALL or JMP in 16-bit protected mode"; WfW's would also need CS's entry checked again at each transfer, as `cpu16_gpm_cs_to()` does. BUILT 2026-12-15 as THE FAR SITE: a 16-bit block's far CALL, JMP or RETF keeps the block it went on into, with what `jc_get()` checks it by, and the CS load and the block come back from one call; 99% of the 83 million go on through their site, `jc_get()` 9.5% to 3.0%, 6.89 s to 6.53 s (`w16-jit-design.md`, "The block after a far transfer by its site").
- [x] **WfW's far transfers read and check CS's entry in C at every one: ~20% of the host's time in real work (WinTach).** Measured 2026-12-15 (`wfw_bench.py --perf`) after the far site: `jit16_gpm_far_to()` -> `cpu16_gpm_cs_to()` -> `gpm_entry()` (the GDT or LDT entry through the TLB) -> `gpm_set_cs()` -> `gpm_take()` -> `jit16_gpm_hit()`, then `jseg_sync()` -- about 5% each for the entry read, the call, the checks, the memo and the sync, none a single cache miss. QEMU reads the descriptor at every transfer too (`helper_lcall_protected()`), through its softmmu TLB inline. The shape would be the read and the checks emitted in the block, the memo's slot compared against the entry's eight bytes there, with the C path for a miss -- a new trap: the table's host pointer under paging. BUILT 2026-12-26 in C, not emitted: the far site keeps the entry's bytes and what loading them made of CS, and one call reads, compares and goes on; 6.47 s to 5.51 s (`w16-jit-design.md`, "A far transfer whole from its site").

### Retro Launcher: a CD-ROM drive's walk off the window's thread -- a whole disc's tree, and a quadratic dedup

Found by the code review of 2026-11-01: `find_programs()` walks every
CD-ROM drive's whole tree on the window's thread at start, after a
folder change, on Options' OK and on F5, and `drive_entry()` compares
each .exe found against every program already listed. DK's disc (a few
hundred files) is quick; a full disc of thousands of files and hundreds
of programs is not measured. The shape: the walk where `w16 --check`
already runs, in the background, and the listed paths in a hash.

### w16: the Windows Tutorial traced on 3.11 itself -- what lights its photographed Open dialog (pages 33-37, docs/roadmap/bugs.md)

**Repro:** `wb_walk.py w16 start` and 32 `next` (saunaos-other/scripts/compare), then `shot`:
page 33's Open dialog is a photograph whose caption is white; the same walk on the
reference (`wb_walk.py ref ...`) shows it navy, and a click on it reaches the
Tutorial's "Click the Continue button" tip, so it is the photograph there too.

**What is established (2026-11-16).** w16's trace of the turn: CreateDialog
(template 100, parent `tutclient` 2003, owner `tutor` 2001), a posted
WM_USER to 2001, whose handler photographs Write, calls UpdateWindow(2003),
**SetFocus(2001)**, hides Write, then UpdateWindow(2017) and photographs
the dialog. 3.11's USER.EXE: SetFocus (internal 0x381d) activates the
top-level window through 0x3514, which sends WM_NCACTIVATE(FALSE) to the
dialog; DefDlgProc (USER.308) hands WM_NCACTIVATE to DefWindowProc. Six
probes on the reference VM read the dialog's caption white after
SetFocus(owner), the last a replica: a captionless WS_POPUP main window, a
child client as the dialog's parent, the Tutorial's template style and
font, Write's stand-in shown and hidden, the photograph routine's calls
in order from a posted WM_USER. The Tutorial's dialog procedure returns 0
for WM_NCACTIVATE, its CBT hook (0037:167d) allows HCBT_ACTIVATE and
HCBT_SETFOCUS, and no journal hook is in at the time.

**So the Tutorial runs a different path on 3.11** than w16's trace records
-- which photograph is taken when, or what precedes it -- and no probe
shows it. The next step is a trace on 3.11 itself: a copy of WINTUTOR.EXE
patched to log its photograph routine's steps (WritePrivateProfileString
spliced in), run on the reference VM.


## w16: the VB3 runtime's missing calls

WinTune 2.0 (Windows Magazine, 1995) is a Visual Basic 3 program. Its
VBRUN300.DLL imports 300 calls; on 2026-11-15 w16 lacked 19 (WaitMessage,
GetClassLong, GetMenuString, EndMenu, GetTabbedTextExtent, Get/
SetKeyboardState, GetUpdateRgn, CreateIcon, RemoveMenu, DestroyCursor,
GetCurrentPDB, FreeModule, GetCodeHandle, CreatePenIndirect, CopyMetaFile,
EnumMetaFile, PlayMetaFileRecord and CreateBrushIndirect, since written)
and its DLLs and VBX controls ~15 more (seven TOOLHELP calls,
ChooseColor, SetParent, ShowOwnedPopups, SetMenuItemBitmaps...). Before
those it stopped at start-up: its last resource runs 217 bytes past the end
of WT20.EXE (padding, accepted since), and VBRUN300 grows the program's own
DGROUP, makes local heaps in global blocks and reads the program's p-code
through AccessResource (all answered since). **It now stops at its Graphics
Server**: WTGRAPH.VBX's GSWDLL.DLL starts GSW.EXE with WinExec and then
looks in its own data segment for GSW.EXE's registration -- Windows 3.1
kept ONE copy of a DLL's data for every program using it, and each w16
program has its own. Two programs sharing one DLL instance is a design
question (several tasks in one w16), not a missing call.


## w16: count 3.1's HC_GETNEXT asks per event on real 3.11

**Modelled 2026-11-15 as two asks an event while the menus have the
keyboard** (input16.c's w16_journal_play(): 3.1's menu loop peeked, then
removed; the second answer plays, and a wait is asked again first) --
read off the Tutorial's hook and both of its outcomes on 3.11, not
counted there. Found on Windows Basics' page 30 ("When you open a menu, you
see a list of commands"). The Tutorial's journal hook (WINTUTOR.EXE
segment 19 at 0x3aa) moves to its next table entry on EVERY HC_GETNEXT,
not on HC_SKIP -- the docs say a hook should answer the same event until
it is skipped, and this one does not. Its table after Alt down and up is
Down, Down, Down-up, Down, Down (350 ms first), Down, and it unhooks at
the HC_SKIP after the seventh ask. w16 asks once per event, so every
Down lands and File's popup ends on Exit; 3.11's ends on Open..., so 3.1
asked more than once per event while its menu loop ran. Playing the
FIRST of every two asks fits (Down drops on New, the release, the Down
after the 350 ms wait reaches Open). The same model explains the page
lag found next: asked once, the hook ends at its seventh ask and posts
WM_USER+1, which turns no page; asked twice, it plays a Down up past its
table, marks itself done and posts the WM_USER that re-runs the page
script -- the page turns with the menu open, as on 3.11. To measure: a program of ours on real 3.11 counting the
asks per HC_SKIP with a menu open -- which needs "w16: the NASM samples
start on real 3.11" first.

- [x] ~~**A kernel fault on an AP is reported like one on the boot core.**~~ DONE 2026-11-20. `isr_dispatch()` sends a ring-0 exception on any core straight to `isr_dispatch_body()`'s report with no kernel lock, and `panic_begin()` stops every other core by NMI before the first line (`smp_stop_others()`, `CPU_STOPPED`); the panic store keeps the record. A core retaking its own spinlock panics on any core too. Proven by `panic_store_test.py --kind ap-gp-fault --cpus 3`, with and without `--boot-word smp=park`: before it, a parked core halted with no report, and a scheduling one reported while core 0 logged on through the countdown.
- [x] ~~**A `cpus` debug command.**~~ DONE 2026-11-20. `QUERY_CPUSTATE` (`kernel/arch/x86_64/smp_query.c`) is a record per known core -- state, the pid it runs, its kernel-lock depth and whether it holds the lock, its last tick's age, address and ring, the vector that wedged it, stray NMIs, and its calls and shootdowns with one pending flagged; the boot core's tick is its last clock event. `/bin/cpus [-v]` prints it (`docs/commands/cpus.md`), and the debug console's own `cpus` prints the same fill from the kernel for a guest where no program can start. KTESTs in `smp_query_test.c`.
- [x] ~~**A preemption-safety check on per-core reads (Linux's CONFIG_DEBUG_PREEMPT).**~~ DONE 2026-11-20. `make DEBUG_PREEMPT=1` makes `this_cpu()` and `spin_cpu_index()` log each call site that reads with interrupts on, the guard down, a process running and the APs scheduling (`kernel/proc/preempt_debug.c`); `this_cpu_raw()`/`spin_cpu_index_raw()` are the unchecked reads. Its first boot (KTEST on 4 cores) named nine sites. Fixed: `tlb_load_cr3()` recorded the space on the core it had left (a shootdown could then miss the core really running it), `sched_on_other_core()` could call a sibling on the core the caller had just left "not on another core" (the free-in-place case), and the wake path and `sched_kick_core()` compared against one core and flagged another. The two in `isr_dispatch()` are right on either core and read raw. After: no report in KTEST or the ring-3 suite (137/137) on a 4-core guest.
- [ ] **exec frees its other threads in place with no mid-call check.** `scheduler_exec()` waits only for siblings on other cores (`group_wait_off_cores()`), then `group_release_threads()` frees the rest where they stand -- a thread parked mid-call, or one holding an open-file description for a read (4d3f32c7's case), loses its frame: the hold leaks and the description never closes (a socket never sends its FIN). Older than tonight, found by the 2026-11-20 night's code review; not measured. `slot_free()` now logs "freed holding N open-file description(s)" when it happens. Linux's `de_thread()` kills the others and waits for them to leave; here that needs a death that ends a thread without ending the group, which SIGKILL to a thread does not do today.
- [ ] **A thread with a live syscall frame is mid-call to exit and kill (an in-call depth), not per resource.** Since `block_common()` switches inside the call (blocking stage 3) even a park at a call's entry keeps C frames, so anything a call takes before it parks leaks when the thread is freed in place. 4d3f32c7 counts open-file holds (`fd_holds`); the review's point (2026-11-20) is that the next per-call reference -- a path, a buffer, a mount -- would leak the same way. Linux never frees a task in place. An in-call depth set at entry and cleared on the way out, read by `group_parked()`, would cover them all and exec too; it makes every exit with a blocked sibling a deferred one, which wants measuring first.

- [x] ~~**SMP review minor findings.**~~ DONE 2026-11-20. (1) `mmap_fault_in()`'s and `uheap_fault()`'s "not served" line is one function, `mm_fault_unserved()`, at most a line a second with a count of what it held back; (2) `mmap_fault_try()` hands back the reason for each 0 it answers (out of memory, a shared object with no such page, an FS_OP, a file gone or unread, a region changed) instead of a global read after the unlock; (3) `acpi` says `(smp=park)` only when the command line has it, and otherwise that the kernel could not start the other cores scheduling; (4) `bkl_enter()` stores the slot it ran from its own struct (`bkl_slot`), resolved to a pid only by a lockup report or `cpus`; (5) `this_cpu_read()`/`this_cpu_write()` in `percpu.h`, which `SCHED_HERE_GET/SET`, `spin_cpu_index()` and `this_cpu_raw()` use. KTESTs in `mm_test.c` for (1) and (2), each red with its fix taken out; (3) was checked by hand on a default and an `smp=park` boot -- no QEMU setup parks a core under `smp=run`, so its third case has no test.

- [x] ~~**The ATA fault-injection KTESTs leak a failed write into the NEXT test.**~~ DONE 2026-11-21 -- there was no leak. `[atac]`'s injected failure recovers and passes; the later `atac: FLUSH FAILED` was a REAL cache flush that outran its bound. A flush from a caller that cannot park (the kernel context -- the failing run's was `service stop logd` from the debug console) got -1 from `sleep_dma_irq()` at once, and the poll after it had only `wait_not_busy()`'s 1 s pre-command bound, while a guest flush is a host `fdatasync` on a zstd-compressed btrfs `disk.img` (no `+C`, whatever `ata.c` claimed). tfs3 then stops `/` on the failed flush, as it should. Reproduced on the first `ktest_run.py --suite fs` run with a host `dd ... conv=fsync` loop on the same volume (`ata: cache flush FAILED after 101 ticks (still busy, status 0xc0, slept)`); with `FLUSH_WAIT_TICKS` (15 s, one deadline whether it slept or polled; libata's flush bound) 6 of 6 stressed runs passed, two of them with flushes of 104 and 116 ticks that the old bound would have failed. `ata: cache flush took N ticks` now names a slow one. The other two kernel-suite reds of those 20 preflights were not this (a spin lockup and a poll-for-exit check).

### CRT: the i7-6700's own graphics (Skylake) in the Intel driver, with 640x400 at 70 Hz as a first test picture

The maintainer's idea, 2026-12-30: an old 15" CRT (1024x768 at most) on the
i7-6700 PC (MSI B150M Mortar, GTX 970), for DOS games. A CRT shows any mode
within its limits natively, where a flat panel scales; MAME's Switchres does
the same for arcade games.

**The monitor** (its EDID, read 2026-12-30): a Compaq S510, 28x21 cm, 50-120 Hz,
30-61 kHz lines, 80 MHz at most; it prefers 800x600 at 85 Hz. All of the modes
in the table below fit, 1024x768 at 75 Hz (60.0 kHz, 78.75 MHz) with little to
spare.

**Which output.** The first was tried 2026-12-30, the others not yet:

- **GTX 970**, through the maintainer's active DP-to-VGA adapter: a steady
  800x600 at 85 Hz, the firmware's choice. SaunaOS cannot set a mode on an
  NVIDIA card (`vesafb`), and neither did GRUB there: a trial of 1024x768 came
  up at 800x600, "boot loader set no mode" (the BIOS runs with CSM on; its
  WHQL mode is untried).
- **The motherboard's VGA port**: MSI lists VGA, HDMI and DVI-D for the board
  (the Arctic version has no VGA). The way to try first: no adapter, and
  DisplayPort has no lower limit on the pixel clock. The BIOS has to start on
  the integrated graphics.
- **HDMI through an active HDMI-to-VGA adapter**: `intel_gen9_modeset.c` sets
  HDMI modes already, on the Kaby Lake desktop. But 640x400 at 70 Hz is
  25.175 MHz, just above HDMI's lowest clock (25 MHz), and an adapter may
  refuse it.

`intel_gen9.c` claims Kaby Lake's PCI ids alone; Skylake's display engine is
the same generation, to be checked against i915 before its ids are added.

### CRT: mode changes on the motherboard's VGA port -- probably DisplayPort to a converter chip, where gen9 only sets HDMI and DVI

That the port is DisplayPort inside is an inference (the CPU's generation has
no analog output): the driver's readout of the DDIs says what it is, and is
the first thing to read on the PC. `intel_gen9_modeset.c` refuses a pipe that
is not HDMI or DVI. Gen8's eDP modeset (`intel_modeset.c`, `intel_aux.c`) has
the AUX channel, the link's M/N values and the training to start from. If the
link can stay up, a new mode is the transcoder's timing and M/N alone.
"Intel modesetting: external outputs on DDI B-D" in the Hardware section is
the general form of this.

### CRT: mode changes on the GTX 970 (GM204) through its core display channel, nouveau's way -- instead of the two above, or after them

Picked 2026-12-30 as the way to try first; the steps are
`docs/design/nvidia-modeset-design.md`.

nouveau sets modes on a GM20x without NVIDIA's signed firmware, which only its
2D and 3D engines need. Its files are MIT, so they may be adapted. The video
BIOS is no shortcut: Linux's uvesafb found that many NVIDIA ones ignore the
refresh rate asked for.

Read on the card (`nvidia_readout.c`, 2026-12-30): head 0 drives SOR 1 as
DisplayPort, two lanes at 1.62 Gb/s, into a VGA adapter on AUX 1. That link
carries about 108 MHz of 24-bit pixels, more than the monitor takes, so a mode
change may leave the link alone and set only the head's timing and clock. Not
proven. What it needs: the core channel (a push buffer in memory), its
supervisor interrupts, the pixel clock's PLL, and the video BIOS's output
scripts. The AUX pins are powered down by the firmware and have to be switched
on around a request.

### CRT: the standard VGA and VESA timings at 70-75 Hz, offered only inside the limits the monitor reports

`edid.c`'s table has 60 Hz timings alone, which flicker on a CRT. To add:
640x350, 640x400 and 720x400 at 70 Hz (VGA's own), and 640x480, 800x600 and
1024x768 at 70-75 Hz (VESA DMT). An old monitor can be harmed by a signal past
its limits: a timing is offered only within the EDID's range limits, or, for a
monitor that reports none, from a list the person chose.

### CRT: a full-screen DOS or Windows 3.x game shown in its own video mode, a new mode followed once it has settled

| The game's mode | The CRT's |
|---|---|
| 320x200 | 640x400 at 70 Hz, each line twice, as a VGA card sent it |
| text | 720x400 at 70 Hz |
| 640x350 | 640x350 at 70 Hz |
| 320x240, 640x480, Windows 3.x, most 3dfx games | 640x480 at 60 Hz |
| 800x600, 1024x768 | the same, at 70-75 Hz where the monitor can |

A CRT goes black for a moment at each change, and some games go from text to
an intro to the game within seconds, so a mode is followed once it has stayed.
The desktop's own size comes back when the game ends or leaves full screen.

### CRT: the emulated VGA's retrace follows the monitor's, so each of a game's pictures is shown exactly once

The DOS machine's retrace comes from emulated time at 70 Hz and the screen has
a rate of its own, so a scrolling game now and then shows a picture twice or
drops one. With both at 70 Hz the machine's clock can follow the display's
blank. The sound's clock has to follow along, or the two drift apart.

### Retro Launcher full screen: big pictures, all of it from the keyboard, a pointer only once a mouse moves -- mockups first

SteamOS' shape: arrows choose, Enter plays, Esc goes back, and a game that
ends returns to the list. Readable at 1024x768 on a 15" CRT. Part of the
installed system, not a version of its own. A gamepad is "A USB gamepad for
DOOM" in the Hardware section.

### A "SaunaOS Retro" boot entry: signs in and opens Retro Launcher full screen, with ways to the desktop and to turn off

A second entry in the boot menu on the same installation, beside the ordinary
one. The compositor runs as ever, with no taskbar over the launcher; "Go to
desktop" is there without a restart.
