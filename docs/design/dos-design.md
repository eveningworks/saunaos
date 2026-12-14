# DOS: running DOS programs and games on w16's CPU

**Status: Partly built**

A staged plan for DOS programs -- text-mode tools and the games of the
VGA and Sound Blaster years -- on SaunaOS, launched from Retro Launcher
beside the Windows 3.x programs. Asked for and **routed 2026-12-01: our
own DOS layer on w16's emulated CPU**, NTVDM's shape, over the
recommended port of DOSBox Staging (below, "The routes"). The questions
once in "Still to choose" were answered 2026-12-02 (below, "Chosen");
**stage 0 is BUILT** (2026-12-02): `w16 HELLO.COM` runs a .COM or MZ
program in a window of its own; **stage 1 -- text programs: the
keyboard, the timer, files and the speed -- is BUILT** (2026-12-03),
picked that day (below, "Stage 1 as built"); **stage 1b -- EXEC, our
COMMAND.COM, .BAT files, redirection and pipes, and a DOS Prompt in the
Start menu -- is BUILT** the same day (below, "Stage 1b as built"),
and so is **the prompt's polish** -- DIR's switches, one folder a drive
for the machine, the template keys and DOSKEY's, INT 2Eh, KEYB and
Ctrl+Break (below, "The prompt's polish as built"). **Stage 2 --
CGA, EGA and VGA graphics -- is BUILT** the same day (below, "Stage 2
as built"): MS-DOS 6.22's QBasic draws in every SCREEN mode. **The
mouse** -- INT 33h, the PS/2 BIOS, seamless with Ctrl+F10's lock -- is
built the same day (below, "The mouse as built"). **Stage 3 -- sound --
and stage 4 -- protected mode: a DPMI host, XMS, the JIT on DOS/4GW code
-- are BUILT** (2026-12-04; below, "Stage 3 as built" and "Stage 4 as
built"): DOOM 1.9's DOS executable plays. **Stage 5's w16 half** -- the
machine each program's settings make: its speed, sound card, memory and
EMS, MOUNT, the last run's record, .BAS files -- is BUILT the same day
(below, "Stage 5 as built"). **DOS/32A and PMODE/W** run on the DPMI host
since 2026-12-06, real mode looking like EMM386's V86 mode as a program's
memory manager chooses (below, "The memory manager as built"). **A real
Windows 3.11 in enhanced mode** is planned in four stages since
2026-12-12, stage 1 -- rings and V86 mode -- and stage 2 -- paging,
CONFIG.SYS's `DEVICE=` and the real EMM386 -- built, and stage 3 --
WIN.COM through WIN386 to Program Manager -- built 2026-12-13, and stage
4 -- the JIT under paging, in V86 mode and the outer rings -- the same day
(below, "Windows 3.11's own enhanced mode", "Stage 3 as built" and "Stage
4 as built: the JIT under paging").

## The finding that shapes the plan

**A 64-bit kernel cannot run DOS code on the CPU.** Long mode has no
virtual-8086 mode, which is why 64-bit Windows dropped NTVDM and why
dosemu's `vm86()` only ever worked on 32-bit Linux. Real-mode code is
emulated here, as it would have to be on any x86-64 system short of a
hypervisor.

**w16 already has about half of what that needs, and it is the cheaper
half.** Its CPU (`userland/utils/w16/cpu16.c`) runs 8086-to-486 integer
code with 32-bit operands and segments, the x87 on the host FPU, and a
JIT (`jit16*.c`) translates protected-mode code (and since 2026-12-06 real mode's); `dpmi16.c` answers part of
DPMI 0.9; `file16.c` serves INT 21h's file, directory and date calls
over drives C: to Z:; `io16.c` emulates the PIT's counters, CMOS and the
retrace bit; w16 has a window, a sharp scaler, a CRT effect and sound
through usnd.

**What it lacks is the hardware, and the hardware is the long tail.** A
Windows program asks USER and GDI for everything; a DOS game writes the
machine directly -- the VGA's registers and planes, the PIT's rate, its
own handler on INT 8 and INT 9 chained to the old one, the Sound
Blaster's DSP and a DMA channel. Today:

- every segment load is a protected-mode selector lookup (`desc_of()`);
  there is no real mode, no `seg << 4`;
- `INT n` goes only to a host callback: there is no interrupt vector
  table in guest memory, so nothing can hook or chain a vector, and
  `IF` gates nothing because no hardware interrupt is ever delivered;
- `B800:0000` and `A000:0000` are scratch blocks nobody displays;
- port 60h, the PIC, the DSP, DMA and the OPL are absent; port 61h's
  speaker bits are dropped;
- the loader reads NE only; an MZ file is recognised and refused.

So the work is a real-mode CPU, an interrupt model, and devices -- each
measured program by program against a reference machine, as w16 is.

## What real systems do

- **NTVDM** (Windows NT, 32-bit): DOS code ran in V86 mode; INT 21h and
  the BIOS were serviced by the host in 32-bit code, reached through a
  reserved opcode (the BOP) planted in the guest's vector table so a
  program that hooked a vector and chained on still reached the host;
  devices were Virtual Device Drivers. WOW, the Win16 layer, ran INSIDE
  the same VDM.
- **dosemu / dosemu2** (Linux): `vm86()` on 32-bit kernels; on x86-64,
  KVM or a simulated CPU with a JIT. It boots a real DOS kernel in the
  guest (FreeDOS, or fdpp) rather than emulating INT 21h.
- **DOSBox** (everywhere): a whole PC -- CPU cores including a dynamic
  recompiler, VGA, SB16, OPL, GUS -- with its own built-in DOS and shell
  in the host. Most DOS gaming today runs on it or a fork.
- **Boxer** (macOS) wraps DOSBox per game: a "gamebox" holds the game's
  drive C:, its configuration and which program starts it.

**SaunaOS follows NTVDM's SHAPE**: DOS and the BIOS serviced in C on the
host, reached through vector-table stubs so hooking and chaining work;
devices as modules beside the CPU. It differs in the order: NT built
WOW on top of the VDM, and here DOS is added beneath a Windows layer
that already exists.

## The routes, and the case against each

1. **Port DOSBox Staging** over the SDL3/sdl2-compat layer
   (`docs/design/sdl-design.md` named DOSBox as the port after ScummVM),
   an optional GPL component. Most compatible on day one. **Not taken**
   (2026-12-01): the maintainer chose to build it.
2. **Our own DOS layer on w16's CPU** -- **taken.** Shares the CPU, the
   JIT, DPMI, drives, the scaler, the sound path and the launcher with
   w16, and is measured the same way. The cost is the compatibility
   long tail, paid program by program.
3. **A hypervisor** (VT-x, dosemu2's KVM shape): DOS's real-mode code
   native, devices emulated in ring 3. Fastest, a step towards virtual
   machines generally, by far the largest, and nothing without VT-x.
   Declined.

## How it fits together

```
  Retro Launcher ── spawns ──> w16 (one binary: mz.c's mz_is_dos() picks the DOS window)
                                │
     ┌──────────────────────────┴──────────────────────────────┐
     │ cpu16 + jit16   + REAL MODE: a mode flag, seg<<4,       │
     │                   64 KiB wrap, the IVT at 0000:0000     │
     │ interrupts      a PIC: IRQ0 (PIT), IRQ1 (keyboard),     │
     │                   IRQ5/7 (SB), delivered between slices │
     │ host services   reached by BOP stubs in F000:xxxx:      │
     │   dos   INT 20h/21h/2Fh, the PSP, memory, EXEC, .BAT     │
     │   bios  INT 10h, 11h, 12h, 15h, 16h, 1Ah                 │
     │   mouse INT 33h                                         │
     │   dpmi  INT 31h, dpmi16.c grown to 0.9 + real-mode calls │
     │ devices vga (CRTC, sequencer, GC, attribute, DAC,       │
     │           planes) · kbd 60h/64h · pit · speaker ·        │
     │           sb (DSP + DMA) · opl · game port 201h          │
     │ memory  the first 1 MiB + HMA at guest linear 0 of the  │
     │           arena; XMS, EMS                               │
     └─────────────────────────────────────────────────────────┘
        window + scale16 + CRT  ·  usnd  ·  drives C:..Z: (file16.c)
```

- **Memory.** w16's arena (`lin16.c`) is one mapping that never moves.
  A DOS program sees linear 0 as the start of conventional memory, so a
  DOS run places guest linear 0 at the arena's base: a real-mode address
  is an arena offset, and a DOS extender's flat 4 GiB segments are
  descriptors of base 0 over the same arena -- which is what lets the
  JIT's bounds proofs carry over to DOS/4GW code unchanged.
- **Interrupts.** The vector table lives in guest memory, so a program
  can read, replace and chain any vector. Each default vector points at
  a stub in the BIOS segment holding a trap opcode the CPU hands to the
  host (NTVDM's BOP). Hardware interrupts are raised by the devices and
  delivered when IF is set, at instruction-slice boundaries -- the
  existing 65536-instruction tick is far too coarse for a game's 140 Hz
  timer, so slices are sized from the PIT.
- **Speed.** A per-program instructions-per-millisecond budget (DOSBox's
  "cycles") keeps a game written for a 386 playable; "as fast as
  possible" is a setting. The JIT translates protected-mode code (16-bit
  since 2026-12-04) and real-mode code (stage 6, 2026-12-06).
- **Display.** Text modes draw from a CP437 VGA font into a 720x400
  picture; graphics modes keep an indexed frame converted through the
  DAC's palette once a frame, then w16's scaler and CRT effect.
- **Input.** `on_phys_key`'s physical codes become set-1 scancodes in
  port 60h's queue and raise IRQ1; the mouse is an INT 33h driver in the
  host.
- **Sound.** The speaker from PIT channel 2 gated by port 61h; the Sound
  Blaster's DSP fed by DMA into the same sink `wave16.c` uses; OPL2/OPL3
  FM from Nuked-OPL3, vendored ("Chosen").
- **Files and the sandbox.** Drives as w16's preferences give them; a
  program pledges before its first byte and unveils as w16 does.

## Chosen

Answered by the maintainer 2026-12-02, each the recommended way; the
reasons are `docs/decisions/gui-w16.md`, "DOS programs run inside w16,
with DOS and the BIOS in the host behind BOP stubs".

- **One binary**: `w16` learns MZ and `.COM` (NTVDM's one VDM); the DOS
  code lives in files of its own (`mz.c`, `dos16.c`, `bios16.c`,
  `vga16.c`, `dosapp16.c`), not a sibling `/bin/dos16`.
- **DOS in the host**: INT 21h in C, reached by BOP stubs in the vector
  table, not a FreeDOS kernel in the guest.
- **The shell**: a small one of our own (DOSBox's), not FreeCOM.
- **The FM synthesizer**: Nuked-OPL3 vendored (LGPL-2.1).
- **The launcher**: D2 (picked 2026-12-01) from the "DOS programs in
  Retro Launcher" canvas -- the sidebar split into WINDOWS 3.X and
  MS-DOS sections, each with its own "All" and folders, the grid showing
  one system's programs, a DOS program's panel carrying its settings
  (speed, sound card, memory, scale, screen effect, drive C:) and "Open
  DOS prompt here". A `.BAS` file is an entry run through QBasic. Not
  picked: D1, one list with both kinds mixed; D3, a game folder as one
  entry with its start program and setup (Boxer's shape).
- **The window**: W2 from the "DOS text window in w16" canvas -- the
  screen over a status bar ("Running" / "Ended, exit code N" / "Stopped:
  why, at CS:IP"), Run again and Close once the program has ended. Not
  picked: W1, the screen alone; W3, a toolbar above it. The bar is
  about the status bar's own height (B1, 2026-12-03): the two buttons are
  compact so it never grows -- reserving full-height buttons made it
  half again as tall for the whole run. Not picked: B2, a thin bar that
  grows when the program ends.
- **Graphics in the window**: G3 from the "DOS window in graphics
  modes" mockups (2026-12-03) -- text keeps its 720x400, every graphics
  mode is drawn in one 640x480 picture at 4:3, as a VGA monitor showed
  320x200 and 640x350 alike, and the window resizes only between text
  and graphics. Not picked: G2, one 720x540 4:3 screen for every mode,
  text included (DOSBox Staging's default: text 35% taller than the
  window already liked); G1, the window fitting each mode in square
  pixels (classic DOSBox: a resize at every mode set, pictures 17% flat).
- **The text font**: F1, the IBM VGA's 8x16 glyphs in 9-dot cells
  (VileR's conversion, CC BY-SA 4.0, `userland/utils/w16/vgafont16.c`
  from `tools/gen/gen_vgafont.py`). Not picked: F2, DejaVu Sans Mono.

## Stage 0 as built (2026-12-02)

- **Real mode in `cpu16`** (`cpu16_set_real()`): a segment load fills
  the register's hidden descriptor (base `sel << 4`, limit FFFFh), so
  `mem()`, the fetch window and the stack run unchanged; INT n pushes
  FLAGS, CS, IP and clears IF and TF, from the vector at 0000:n*4; a
  word at offset FFFFh faults; A20 is on (FFFF:0010 is the HMA);
  `cpu16_run_for()` runs a slice that ends without a fault. The JIT is
  not used for DOS.
- **Memory**: the IVT, the BDA at 0040h, the first MCB at 0100h (01B0h
  since Windows 3.11's stage 3 put the SFT and the CDS below it), 640
  KiB to A000h, B800h's text page, the BIOS segment's stubs at F000h:
  `C4 C4 01 nn CF` per vector (BOP INT nn, IRET) and the CP/M entry
  that a PSP's `CALL F01D:FEF0` reaches through INT 30h's far jump.
- **The loader** (`mz.c`, `dos16.c`): a .COM (at most FEFEh bytes, so
  the stack's first word is its own) takes the largest block, an
  MZ file its load module plus minalloc to maxalloc; the environment
  (PATH, COMSPEC and the program's full name), a DOS 5 PSP, the
  relocations applied with every site bounded to the program's block,
  and DOS 5's starting registers -- AX and BX FFh in a byte whose FCB
  names a drive DOS lacks (EXEC.ASM), for the first program from its
  tail's first two words as COMMAND.COM parses them.
- **INT 21h**: 00h, 02h, 06h (output; input answers "no key"), 09h,
  19h, 25h, 30h (5.00), 33h, 35h, 40h (handles 0-2 are the console, 3
  and 4 -- AUX and PRN -- take the bytes and drop them, any other is
  error 6: no file can be open yet), 48h, 49h, 4Ah over the MCB chain
  (a chain the program overwrote fails with error 7), 4Ch, 4Dh, 50h,
  51h, 62h. **The BIOS**: INT 10h 00h (modes 2 and 3), 02h, 03h, 0Eh,
  0Fh; 11h; 12h; the hardware vectors, 1Ch, 28h, 2Fh and 33h just
  return. A divide error is INT 0 with IP at the DIV, so a runtime that
  hooked it reports it; unhooked, it stops the program. SMSW reads PE
  clear. Anything else STOPS the program, naming the call and the
  program's own INT (`not implemented at 0F00:0102`).
- **The screen**: `vga16.c` draws B800h's 80x25 cells at 720x400 from
  the VGA font, the ninth dot repeated for C0h-DFh, blinking attributes
  at the VGA's 70 Hz rate (the cursor too, until stage 1b); the window shows it through
  w16's scaler. No keyboard yet, no speed budget: a program runs flat
  out until it ends (roadmap).
- **Tests**: `tools/hostchecks/dos16_hostcheck.py` (real mode's cases,
  the samples run headless with the screen read back as text, the
  screen's pixels against the font, a fuzz of the parser, loader and
  interpreter under ASan) and `tools/tests/gui/dos16_window_test.py`
  (the window's screen dot for dot, Run again, Close). Samples:
  `userland/utils/w16/samples/dos/hello.asm` and `helloexe.asm`, assembled
  into `/usr/share/w16/dos`.

## Stage 1 as built (2026-12-03)

Picked 2026-12-03: the input, the time and files this session, EXEC and
the shell next; the clock is DOSBox's cycles, not NTVDM's wall clock.

- **The clock is instructions** (`pc16.c`): `d->cycles` instructions
  (3000, DOSBox's real-mode default) are one emulated millisecond, and
  the PIT counts in that time, so a run is the same every time for the
  same keys -- what lets the host check assert "500 ms, 99% idle". The
  window paces the milliseconds to the wall clock and starts it again from
  now when the machine is more than 100 ms behind or ahead (a lead is a
  wrong clock, or input run early, never paid back as a freeze). DOSBox's shape; NTVDM ticks from the host
  clock and catches up, which a test cannot repeat (decisions,
  "A DOS machine's clock is its instruction count").
- **Interrupts between slices**: a slice runs to the next PIT event at
  most; an interrupt waiting on IF gets slices of 16 instructions; a port
  write that makes one deliverable mid-slice (an unmask, an EOI, the PIT's
  control-word edge) ends the slice after its instruction (`cpu16`'s
  `cut`), so a brief unmask gets it; STI;HLT is honoured (the HLT runs
  first). `HLT` -- and a BIOS service with
  nothing to give yet, which rewinds to its BOP with IF set -- ends the
  slice HALTED (`FAULT_HALT`, `cpu16_run_for()` answering 1); the machine
  then skips to its next event and counts the time as idle, and the
  window sleeps until the next tick or a key. HLT with IF clear stops the
  program, named.
- **The chips** (`pc16.c`): the 8259 (ICW1-4, OCW2's EOIs, OCW3, the
  mask; the slave keeps a mask and raises nothing), the 8254's three
  counters (modes 0-5, latches, low/high access, counter 2's OUT in port
  61h with the refresh toggle in bit 4), the 8042 (60h/64h, a keyboard's
  replies to ED/F2/F3/FF, reset through 64h stops the program; since
  2026-12-13 a PS/2 mouse on its auxiliary port too), the CMOS
  clock (`io16.c` shares it) and the VGA's retrace bit from emulated time.
- **The keyboard** (`kbd16.c`): keys by position from the compositor
  become set-1 scan codes (evdev's 1-88 ARE them; the grey keys E0-
  prefixed, Pause its six bytes), with typematic repeat made from emulated
  time (500 ms, 10.9 a second, or INT 16h 0305h's). The 8042 loads the
  next byte a byte-time after a read (`KBC_BYTE_NS`, DOSBox's KEYDELAY), as a keyboard's
  serial line brings it: a game's INT 9 that reads port 60h and chains
  to the BIOS's must leave the BIOS the same byte, or E0 50's 50 is
  taken twice and a grey arrow moves a menu two rows (Tyrian's SETUP
  did). INT 9 keeps 40:17,
  40:18 and 40:96 and the 16-key buffer at 40:1E with the IBM BIOS's
  words, the US layout's characters; INT 16h 00h-03h, 05h, 09h-12h. The
  timer's INT 8 is guest code around a BOP, so a 1Ch hook runs before the
  EOI, as on the IBM BIOS; INT 1Ah's ticks are 40:6C's.
- **DOS's console** (`dos16.c`): 01h, 06h, 07h, 08h, 0Ah (echo, BS, Esc,
  ^X for a control character), 0Bh, 0Ch; a read of CON is a cooked line
  with CR LF; Ctrl+C prints ^C and runs INT 23h -- unhooked it ends the
  program; a hook returns to a BOP that judges it as MS-DOS 4.0's
  CNTCHAND did: IRET runs the call again with the handler's registers,
  RETF drops the flags word left and runs it again with CF clear, or
  with CF set ends the program as Ctrl-C.
- **Handles are the PSP's JFT** (`dos16.c`): a handle's byte is a system
  file table entry -- 0 AUX, 1 CON, 2 PRN, from 3 a file of
  `dosfs16.c`'s -- so dup (45h), force-dup (46h) and 67h's bigger table
  share one position as DOS's did. **`dosfs16.c` is `file16.c`'s DOS
  half**, split out so both machines and the host check use it: the
  drives, paths, the handle table, find, and the date.
- **The rest of INT 21h a text tool asks**: 0Dh, 34h (InDOS), 37h, 38h and
  65h (the United States, code page 437), 52h (the list of lists: the
  MCB chain, NUL -> CON -> CLOCK$), 58h (first, best and last fit, as
  MS-DOS 4.0's `ALLOC.ASM` places a block), 63h, 66h, and dosfs16's 0Eh,
  19h, 1Ah, 2Ah, 2Bh, 2Fh, 36h, 39h-3Bh, 41h, 43h, 47h, 4Eh/4Fh, 56h, 57h,
  59h. **The version is 6.22** (stage 0 said 5.00): MS-DOS 6.22's own
  tools refuse anything else, and a program for 5.0 takes 6.22. INT 10h
  gained 01h, 05h, 06h/07h, 08h-0Bh, 10h, 1130h, 12h, 13h and 1Ah; INT
  15h answers "not supported" but 88h and 4Fh.
- **The time of day (2Ch, 2Dh) is the BIOS's tick count at 40:6C**, as
  MS-DOS's CLOCK$ and DOSBox keep it -- MS-DOS 4.0's `MSCLOCK.ASM`
  arithmetic, truncating both ways: emulated time, with hundredths,
  read at boot from the CMOS clock and counted by INT 8 -- never the
  host's clock, which a headless run outruns and a paused window passes
  (`dos16_clock()`; the shell's TIME uses it too). The date (2Ah, 2Bh)
  is still the host's, as Windows' own clock is.
- **Measured against MS-DOS 6.22's own programs** (from the reference
  VM, local only): FIND, FC, SORT (typed lines, ^Z), CHOICE (errorlevel),
  ATTRIB and MEM run to their end. MORE takes only standard input, which
  is the shell's. TREE, DEBUG, EXPAND and QBasic's File Open came with
  the FCB calls (below).
- **Tests**: `tools/hostchecks/dos16_hostcheck.py` types by scan code
  into `keys.com` (a sample) and `tools/w16/dos/`'s `keytest`, `timertest`
  and `filetest`, asserting the screens, the milliseconds and the idle
  share; `tools/tests/gui/dos16_window_test.py` types into `keys.com`
  through QEMU's keyboard.

## Stage 1b as built (2026-12-03)

Picked 2026-12-03: every program runs under our COMMAND.COM, as `/C`
would run it (NTVDM's and real DOS's shape: the shell is the first
process); all of 1b in one session; a **DOS Prompt** entry in the Start
menu's Utilities, Retro Launcher's window family for its icon (I1 of the
mockups; I2, Terminal's tile, and System's folder not picked).

- **EXEC** (`dos16.c`, 4Bh 00h, 01h and 03h): the child gets a copy of
  the parent's environment (or the block it names) with its own name
  behind it, a PSP whose parent is the caller's, the first 20 handles
  shared (one file position, as DOS shared them), and the FCBs and tail
  the parameter block points at. The parent's SS:SP goes into its PSP
  (2Eh) and the INT 21h's return address into the child's (0Ah, INT 22h),
  so a child's end -- 4Ch, 00h, INT 20h, 31h or INT 27h, or Ctrl+C with
  INT 23h unhooked -- closes its files, frees its blocks, puts 22h-24h back, pops
  the parent's registers and INT frame and resumes it with CF clear: every
  INT 21h from real mode writes its caller's AX BX CX DX SI DI BP DS ES
  below SS:SP, as MS-DOS's entry pushed them (MS-DOS 4.0's `user_environ`;
  33h, 50h, 51h, 62h and 64h, which a TSR may call inside another call,
  keep none; DOSBox does the same around EXEC), so a parent gets back what
  it went in with, DS too -- RBIL's
  "all registers but CS:IP may be destroyed" is not what DOS did, and
  Pinball Fantasies reads its DS straight after EXEC. 4Dh answers once. The first
  program's end is still the machine's. The DTA a parent had comes back
  from its PSP (44h, in DOS's reserved bytes). A missing `COMMAND.COM`
  anywhere is ours (DOSBox's `Z:\COMMAND.COM`); a `.BAT` given to EXEC is
  refused (error 11) rather than run as code.
- **The shell is the host's, reached through a stub** (`command16.c`):
  23 bytes of guest code at PSP:0100 loop on BOP 03h -- start, step,
  after a program -- and issue the real `INT 21h 4B00h` themselves with
  the DS:DX and ES:BX a step left. A program the shell runs is therefore
  the stub's child exactly as it was COMMAND.COM's, and the CPU thread
  never nests a run loop inside a service (DOSBox's shell re-enters its
  CPU loop; NTVDM ran a real COMMAND.COM). A step reads or runs ONE line,
  so a `GOTO` loop still lets the timer and the keyboard in. A key or a
  line to wait for rewinds the BOP (`bios16_wait()`), as the BIOS's waits
  do. The shell shrinks itself to 1,280 bytes and keeps its environment
  in a 1 KiB block (`/E:n`), which SET rewrites in guest memory; each
  shell's host state is kept by its PSP, so `COMMAND` from a program, or
  from the prompt, is a second one.
- **The language**: the built-ins in `docs/commands/w16.md`; `.BAT`
  files with `%0`-`%9`, `%NAME%`, `%%`, `@`, `ECHO ON/OFF`, `IF`,
  `GOTO`, `FOR` (one at a time, wildcards expanded), `CALL` (a batch that
  runs another without it is replaced, as DOS chained them), `SHIFT`,
  `PAUSE`, and "Terminate batch job (Y/N)?" after a program ended by
  Ctrl+C. `GOTO` and `IF` follow MS-DOS 4.0's `TBATCH2.ASM`: a label's
  first 8 characters without case, delimiters around its `:`, nothing
  past a blank (`:END` is no `:ENDING`); `ERRORLEVEL n` a byte, true at n
  or more; `NOT` toggling; `a==b` with its case; and `IF EXIST` a find
  with hidden and system, so a folder is not found but `FOLDER\NUL` is.
  Redirection points the shell's own JFT at a file for the length
  of one command, which a program inherits; a pipe is DOS's temporary
  file (`%PIPE000.$$$` and on in `TEMP` or `C:\`), so the stages run one after the
  other. A typed name runs only as `.COM`, `.EXE` or `.BAT` (`README.TXT`
  is "Bad command or file name", never code), and a wildcard matches the
  FCB way: name and extension each (`A*` is A-names with no extension,
  `*.*` everything). `DIR` sorts by name and lists the 8.3 columns, a
  longer name whole; its free space is 36h's.
- **The window**: `w16 PROG` boots the shell with the program as its
  command (`dos16_boot_shell()`), its exit code the program's; a `.BAT`
  the same. A program that cannot load (too big, not there, no DOS
  program) stops the run with the reason, as before the shell.
  `w16 --prompt [FOLDER]` (the Start menu's entry: drive C:) is a prompt
  whose window closes at EXIT and whose title names the program running
  (`HELLO - DOS Prompt`, from its MCB).
- **The cursor blinks at the VGA's own rate**: 8 frames on and 8 off at
  70 Hz, about 114 ms a phase, as MS-DOS on a real VGA and DOSBox show
  it. The maintainer's pick 2026-12-07, back from the desktop caret's
  calmer 500 ms (2026-12-03, 440bbed7). It never stops while the window
  has the focus, as a DOS program may wait at its prompt for as long as it
  likes -- a deliberate exception to "an idle screen sits still"
  (`docs/gui-guidelines.md`) -- and is solid while another window has it
  or `desktop.caret_blink` is off.
  Blinking text keeps the VGA's 32 frames.
- **Tests**: `tools/hostchecks/dos16_hostcheck.py` runs
  `tools/w16/dos/exectest.asm` (EXEC, 4Dh once, the child's memory freed,
  standard output redirected into a child, a missing program's error 2)
  and `batch.bat` (every construct above, a pipe through `upcase.asm`)
  under the shell, a prompt session (MD, CD, COPY CON, REN, COPY, DIR /B,
  DEL *.* asked, PROMPT, RD, Ctrl+C at the prompt), a nested shell's
  environment, and Ctrl+C in a batch's program; positive controls break
  the parent's resume, the freeing, the inherited handles, the pipe and
  GOTO. `tools/tests/gui/dos16_window_test.py` types at a DOS prompt.

## The prompt's polish as built (2026-12-03)

Picked 2026-12-03, all the recommended options: DOS's template keys in
every line a program types plus DOSKEY's keys always on at the prompt;
the session's keyboard layout with a `KEYB` to change it; and all of
DIR's switches, the drive table, INT 2Eh and Ctrl+Break in one round.

- **One current folder a drive, the machine's** (`dosfs16.c`'s
  `g_cds`): DOS kept them in its current directory structure, shared by
  every process, so a program's 3Bh or 0Eh holds at the prompt after
  it -- not NT's per-process folders. 3Bh changes the folder of the
  drive its path names without changing drives (`w16_dos_cd()`); a
  Windows program's `w16_dos_chdir()` changes both, as its dialogs
  expect. 47h answers DL's drive. The shell keeps no table of its own.
- **DIR** takes 6.22's `/W /B /P /S /L /A /O` and `DIRCMD`, `/-X`
  undoing one. Without `/O` the names come in the disk's order, which
  tfs3's linear directories keep as FAT's did. Attributes are 43h's: a
  folder 10h, a file 20h, none hidden, system or read-only. `/P` keeps
  the listing and pages it a screen less two lines at a time, naming
  the folder it is in at "(continuing ...)".
- **The line editor** is `conline16.c`, one for INT 21h 0Ah, a read of
  CON and the prompt. The template is the line typed last -- 0Ah's own
  buffer when the caller left a line ending in CR there, as DOS read it.
  DOSKEY's keys are on only for the prompt, as DOSKEY served
  COMMAND.COM alone (INT 2Fh 4810h); the history is the machine's
  (DOSKEY's was one TSR's), as many lines as NT's console kept,
  insert the default (NT's; DOSKEY's was overtype) with a taller cursor
  for overtype. A line whose cursor moves is redrawn whole from where it
  starts, the start moved up when the teletype scrolled. Not SaunaOS's
  own line editor (`klineedit`): that one is UTF-8 and has no template.
- **INT 2Eh** is the first shell's: 45 bytes of stub at PSP:0117 keep
  the caller's registers, take DS:SI's line and step it with BOPs as the
  shell's own stub does, issuing the EXEC itself. The line runs in a
  shell of its own whose block is the first shell's, so `SET` changes the
  master environment and a program it runs inherits that, while the
  handles and the PSP are the caller's. A program that calls it must
  have memory free for what it runs, as on DOS.
- **Ctrl+Break**: the keyboard sends E0 46 for Pause with Ctrl held (it
  tracks Ctrl itself, before INT 9 has seen it); INT 9 empties the
  buffer to a 0000h, sets 40:71's bit and calls INT 1Bh, whose default
  -- DOS's -- marks a break that DOS's next check reads as Ctrl-C: the
  console calls, or with `BREAK ON` any call but the three that end a
  program. Ctrl+Scroll Lock does the same, as on an 84-key board.
- **KEYB** (`keyb16.c`): the layout is read through the kernel's own
  translator compiled into libbase, then flattened into what INT 9
  reads -- per scan code and level a CP437 byte (`base/ucharset.h`), the
  dead keys and what each composes, a key the layout leaves alone typing
  the US one. AltGr is the right Alt or Ctrl+Alt; Ctrl with a letter key
  uses the layout's letter. A dead key whose accent 437 lacks (acute,
  diaeresis) types a nearby ASCII mark alone, as KEYB with code page 437
  had to. The window loads the session's layout and takes a new one on a
  settings change unless `KEYB` chose one; the CPU thread loads it,
  because the translator is the process's.
- **Tests**: `tools/hostchecks/dos16_hostcheck.py` -- DOSKEY's keys and
  history, the template keys in `COPY CON`, KEYB with a made Finnish
  table (the host check's own `keyb16_load()`), DIR's orders, attributes,
  `/S`, `/P` and `DIRCMD`, two drives' folders, INT 2Eh
  (`tools/w16/dos/int2e.asm`) and Ctrl+Break in a batch, each with a
  positive control.

## Stage 2 as built (2026-12-03)

Picked 2026-12-03, each the recommended option: all of stage 2 in one
round; planar memory through one range check; the picture read once a
frame; and the window's G3 (above, "Chosen").

- **The card** is `vgacard16.c`: the sequencer, graphics controller,
  CRTC (its lock on registers 0-7 kept), attribute controller with its
  3C0h flip-flop (reset by reading 3DAh) and the DAC's read and write
  indices, behind ports 3B4h-3DAh (`pc16.c` hands them over). The
  modes are IBM's VGA BIOS parameter tables: 0-6 (0, 2 and 5 as their
  colour twins), 0Dh, 0Eh, 10h, 11h, 12h and 13h; 7 and 0Fh, the
  monochrome ones, stop the program by name. A mode set loads the DAC
  the BIOS loads for its kind: the 200-line table (bit 4 intensity) for
  the CGA modes and 0Dh/0Eh, the EGA's rgbRGB for text and the 350- and
  480-line modes, the VGA's 256 for 13h.
- **Chained modes are plain memory, planar ones are trapped** --
  QEMU's split. Text and CGA at B800 and mode 13h at A000 are arena
  bytes the program writes at the interpreter's full speed. While a
  mode is planar (graphics, chain-4 off, odd/even off, A000's map),
  A000-AFFF is the CPU's mmio window (`cpu16.h`'s `mmio[]`, the VGA's
  slot; a 3D card has the other): `rd*`/`wr*` in `cpu16.c` test the open
  ranges and send the bytes through the latches,
  write modes 0-3, the rotate and logical function, the bit mask and
  the map mask, or read modes 0 and 1. Turning chain-4 off copies the
  picture into the planes (byte a is plane a & 3, offset a >> 2,
  DOSBox's layout) and back on copies it out. **Only the interpreter's
  accesses see the window**: the C side's pointers and the JIT's stores
  reach the arena, so stage 4's JIT on DOS/4GW code must trap A000 too
  before a planar game runs translated.
- **The picture is read once a frame, from the registers as they
  stand** -- but the start address and the panning as the CRTC took them
  (since 2026-12-09: the start at the vertical retrace's start, the
  panning at its end, `vgacard16.c`'s `latched()`): the size from the
  CRTC's display end, maximum scan line and double scan; each line from
  the offset, the start address (page flipping, scrolling) and the line
  compare (a split screen); the
  colours through the attribute controller -- colour plane enable,
  P5/P4 and the colour select -- and the DAC with the pel mask. So
  320x240 mode X, a split screen and palette fades are drawn as set up;
  a change in the middle of a frame shows whole on the next. The
  snapshot carries an index a pixel and the 256-colour palette; the
  window converts and scales (`w16_scaler_show_to()`: each axis its own
  scale, Sharp's seam blend on 2.4x).
- **Text through the palette too**: an attribute's colour is the
  attribute controller's register, then the DAC -- a program's fade in
  text mode works -- and bit 7 blinks or, after 1003h or a cleared
  mode-control bit 3, is a bright background. 40-column modes draw each
  dot twice as wide. **The cursor is the CRTC's**: the BIOS writes
  0Eh/0Fh (where) and 0Ah/0Bh (its lines) whenever it moves or reshapes
  it, so a program hiding it through port 3D5h hides it; INT 10h 01h
  translates a CGA program's 8-line shape (the VGA BIOS's emulation).
- **INT 10h's graphics**: pixels (0Ch/0Dh, bit 7 XORs) in every mode,
  pages (05h moves the start address), the teletype, 09h/0Ah and the
  scroll in graphics modes in the BIOS's font for the mode's lines --
  8x8, 8x14 or 8x16, all from the VGA's ROM (`vgafont16.c`, baked by
  `gen_vgafont.py`), drawn from whatever INT 43h points at (1Fh's for
  the CGA modes' upper half) so a program's own font is used; 0Bh's CGA
  palettes; 10h's attribute palette, DAC registers and blocks, colour
  select and grey sum; 11h's 20h-24h and 30h; 12h's 30h-36h; and 1Bh's
  state table. 08h in a graphics mode answers 0 (no glyph matching).
  A pixel's bit 7 XORs except in the 256-colour modes, whose colours
  use all eight bits; 05h does nothing in the modes with one page.
  A DOS read (3Fh) into a planar mode's window goes through the card.
  The probes a VGA without them answers by leaving the registers alone
  return at once: VESA's 4Fh (until VESA was built, below), a Video7's 6Fh, MSHERC's EFh, EGA.SYS's
  FAh, DESQview's FEh/FFh -- and INT 2Ah, the network, joins the
  vectors that just return. QBasic asks for three of them.
- **The window** (G3): text 720x400, graphics one 640x480 picture (an
  SVGA mode larger than that, since VESA, at its own size); a
  mode set between them resizes it (`uapp_resize()`) -- until the person
  sizes the window (2026-12-07, below), when it keeps their size -- and the status
  bar names the mode: "VGA 320x200, 256 colours", "EGA 640x350, 16
  colours", "CGA 320x200, 4 colours", "Text 40x25".
- **A switch on w16's command line stays a switch**: an argument
  starting with `/` becomes a DOS path only when that file exists, or
  when it is a file to make in a folder that exists -- so
  `w16 QBASIC.EXE /RUN GAME.BAS` passes QBasic its `/RUN`, and
  `w16 EDIT.COM /home/user/new.txt` still gets a DOS name.
- **Tests**: `tools/hostchecks/dos16_hostcheck.py` runs
  `tools/w16/dos/gfxtest.asm` a mode a run -- 13h (the DAC's ports, the
  BIOS's pixels, a glyph from the 8x8 font), 12h (write modes 1, 2 and
  set/reset, read mode 1, the map mask, XOR with the latches, the
  attribute palette, the 8x16 font), mode X (the trap with `REP STOSW`,
  read map select, the start address), CGA mode 4 (the interleave, both
  0Bh calls) and 40-column text -- each checking itself and then
  probed pixel by pixel against the VGA's documented defaults; five
  positive controls. `tools/tests/gui/dos16_window_test.py` runs
  `vgademo.com` in the window: the 4:3 picture, the palette grid at its
  4:3 places, mode 12h's bars, and back to text. MS-DOS 6.22's QBasic
  (`SCREEN 13, 12, 9, 7, 1, 2`, then text) was run by hand, its copy
  being the maintainer's own.

## The FCB calls and TRUENAME as built (2026-12-03)

Picked 2026-12-03, both the recommended option: an open FCB's file is
an entry of the system file table, as DOS's; and the tests are our own
program plus MS-DOS's tools when the reference VM is here.

- **The calls** (`fcb16.c`): 0Fh-17h, 21h-24h, 27h, 28h and 29h, an
  extended FCB (FFh, the attributes) wherever a normal one goes. A
  record is read or written at (block x 128 + record) x size, a part
  record zero-filled (AL 3), 27h/28h in blocks with the random record
  moved past them, 28h with no records cutting or growing the file;
  results are in AL, never CF, as DOS's.
- **An open FCB names an entry in its byte 18h** (DOS 3's place for it;
  DOSBox keeps a handle there too). The entry is owned by the PSP that
  opened it and closed at that program's end, as programs drop FCBs
  unclosed. The FCB is the program's memory, so the byte counts only
  when the entry was opened under the FCB's drive and name; otherwise
  the file is opened again by name -- a copied FCB still reads.
- **A search lives in the search FCB's reserved bytes** -- a tag, the
  folder's index in `dosfs16.c`'s list, the next entry, the attributes
  and whether the folder is a root -- as a handle find's lives in its
  DTA. A find answers only names that fit 8.3, in capitals, folders only
  when an extended FCB asks, no `.` or `..` in a root, and the volume
  label alone for attribute 08h. 13h and 17h gather their matches
  before deleting or renaming any, or the walk by index skips the entry
  after each one changed.
- **29h** follows DOS's parse: blanks skipped, one leading separator
  with AL bit 0, a drive, `*` filling a field with `?`, characters past
  eight passed over, `.` and `..` as names, and bits 1-3 keeping the
  drive, name or extension the string does not give. A letter that is no
  drive answers FFh.
- **Their neighbours**: 26h (DEBUG's new PSP: the running one copied,
  its own handle table, the running program its parent, DOSBox's
  choice); 60h TRUENAME (`w16_dos_truename()`: capitals, `.` and `..`
  out, `*` spelt as `?`s, nothing need exist), which the shell's
  `TRUENAME` command now uses too; 69h, the serial number (the drive's
  folder hashed, so it stays put) beside the label and `FAT16`; and 59h
  answering the last error with its class -- TREE asks it when a find
  runs out and stopped at its first folder while 59h said "none". **A
  handle find's names come back in capitals** (4Eh/4Fh, for Windows
  programs too), as a FAT directory holds them: QBasic lists `*.*` and
  matches `*.BAS` itself, case and all, so a lower-case file was never
  listed. A pattern without a dot has a blank extension, as MS-DOS 4.0's
  GETPATH leaves it (`*` finds only names with none); a device's name is
  found, attribute 40h, in any folder there is (`DEVNAME`); a folder that
  is not there is 03h.
- **Tests**: `tools/w16/dos/fcbtest.asm` in `dos16_hostcheck.py`, with
  four positive controls; and, when `~/CodingProjects/saunaos-other`'s
  reference VM is here, MS-DOS 6.22's TREE `/F /A`, a DEBUG session that
  loads, edits and writes a file, EXPAND making Windows 3.11's CALC.EXE
  byte for byte, and QBasic's File Open listing and opening a `.BAS`.

## The mouse as built (2026-12-03)

Picked 2026-12-03, each the recommended option, over stage 3's sound,
the speed setting and the JIT's A000 trap.

- **What real systems do.** MS MOUSE.COM is a TSR on INT 33h and IRQ 12
  (or a serial port's IRQ 4) that draws its own cursor into video memory
  and calls a program's handler from the interrupt. DOSBox has the same
  driver in the host, its handler run from an IRQ 12 stub, the cursor
  drawn into emulated memory, and the pointer captured on a click
  (Ctrl+F10 releases; Staging adds a "seamless" mode). NTVDM in a window
  followed the Windows pointer and drew no DOS cursor at all.
- **Seamless, with Ctrl+F10's lock** (`dosapp16.c`). Over the picture the
  desktop's pointer IS the DOS mouse: the picture spans the program's
  ranges (DOSBox's mapping, so a game's narrowed 0-319 is still reached
  edge to edge), and mickeys are made from the moves. Once a program
  resets the driver the desktop's pointer is hidden over the picture,
  so only the DOS cursor shows -- or none, for a program drawing its
  own. Ctrl+F10 takes a pointer lock (`uapp_lock_pointer()`, new to the
  toolkit's main window) for a game that steers by motion -- the status
  bar says "Mouse locked · Ctrl+F10 releases it" -- and again lets go,
  as do losing the focus and the program's end; letting go puts the
  desktop's pointer where the DOS mouse is, and so does a program's own
  04h while the pointer is over the picture, so a game recentring it each
  frame reads motion from there. Rejected: a lock on the first click
  (DOSBox's default), awkward for EDIT; seamless alone (NTVDM), where
  a game turning with the mouse stops at the window's edge. Added
  2026-12-09: a program set to **Locked** (`dos_lock`, Retro Launcher's
  Mouse row; Ctrl+F10's last word while it runs writes it) locks as it
  takes the mouse up, and after a focus loss at a click on the picture
  the program never sees -- the first click's lock, per program.
- **The cursor is drawn into the picture, never into video memory**
  (`mouse16_snapshot()`): the driver keeps the show count, 0Ah's text
  masks and 09h's graphics masks, and the snapshot applies them -- a
  text cell through its screen and cursor masks, 16x16 pixels in the
  colour memory holds, before the attribute controller, as MOUSE.COM
  drew them (`vga16_raw_get()`). 0Ah's hardware cursor is the VGA's own
  cursor moved to the mouse's cell in the scan lines asked for, through
  INT 10h 01h's CGA stretching (`bios16_cursor_lines()`) -- one cursor
  on the screen, as MOUSE.COM and DOSBox program the CRTC; the program's
  own is hidden while it shows, but its CRTC registers are not touched. A program reading the screen back never
  finds the cursor in it. Rejected: drawing into B800/A000 with what was
  under it saved (MOUSE.COM's, DOSBox's), faithful down to the smears a
  program that forgot to hide it left; the desktop's pointer only
  (NTVDM's), which loses a program's own shapes.
- **The driver** (`mouse16.c`): INT 33h 00h-24h and 26h -- reset, show
  and hide, position and buttons, press and release counts, ranges, the
  cursors, mickeys, 0Ch's handler and 14h's swap, 18h's handlers for a
  Shift/Ctrl/Alt combination, the state saved and restored, sensitivity,
  1Fh/20h, version 8.05 on a PS/2 mouse; and CuteMouse's WheelAPI (11h
  answers 574Dh with a wheel and turns it on; 03h's BH, 05h/06h with
  BX FFFFh and a handler's event bit 80h with BH carry the notches, +
  toward the user; 00h turns it off, 21h keeps it), so a program that
  never asked hears no wheel -- the window's wheel over the picture, or
  anywhere while locked, is that wheel. **13h's double speed doubles
  only the locked pointer's motion** (`mouse16_move()`), above the
  threshold in mickeys a second (13h's, 64 by default; 1Ah's third
  number is kept for 1Bh only, as DOSBox keeps it), as MOUSE.COM doubles the cursor's motion and not the
  mickeys; unlocked, the desktop's pointer is already accelerated and
  must stay where the DOS cursor is. Positions are MOUSE.COM's
  virtual screen's, 640 across, given to a program in its granularity
  (a text cell's, a doubled pixel's). A call it does not know is left
  alone, as MOUSE.COM's, with a line in the log. INT 15h C2h is the PS/2
  BIOS: enable, reset, rate, resolution, type, status and scaling, and
  a handler hearing three-byte packets (status, x, y, with y counting
  up). **A program's handlers are removed at its end**, and its cursor
  hidden: they point into memory DOS has just freed.
- **IRQ 12 is a real slave 8259** (`pc16.c`): the AT's second
  controller, cascaded into the master's IRQ 2, base 70h, IRQ 12 open as
  a loaded driver leaves it. Its handler (74h) is guest code in the BIOS
  segment around a BOP that says whether to call INT 33h's handler and
  with what, then the PS/2 BIOS's with its four words pushed, then the
  EOI to both chips; the other slave lines' default handlers send the
  pair of EOIs too. Since 2026-12-13 the PS/2 packets come from a mouse
  at the 8042 (below, "Windows 3.11's mouse as built"), and the handler
  reads them from port 60h a byte an interrupt.
- **Tests**: `tools/w16/dos/mousetest.asm` in `dos16_hostcheck.py`, on a
  timeline of host input (`run --mouse`) -- its W tail the wheel and
  double speed, its H tail the hardware cursor -- with positive controls;
  MS-DOS 6.22's EDIT opening its File menu on a click (local only); and
  `dos16_window_test.py`'s mouse case through QEMU's PS/2 mouse, with the
  sample `mousedemo.com`.

## Stage 3 as built (2026-12-04): sound

Picked 2026-12-04, each the recommended option, over the speed setting,
the JIT's A000 trap and the mouse's leftovers: all of stage 3 at once, an
SB16, sound rendered by emulated time, tests of our own plus the
reference VM.

- **What real systems do.** NTVDM emulated only the speaker; a Sound
  Blaster under Windows NT was VDMSound, a third-party add-on. DOSBox
  emulates an SB16 by default (DSP 4.05, OPL3 through Nuked-OPL3 in
  Staging, `BLASTER=A220 I7 D1 H5 P330 T6`), its devices rendering up to the
  emulated present for its mixer; dosemu2 an SB16 too. QEMU has `sb16`
  and an OPL2 `adlib`. We follow DOSBox's shape, in the host.
- **An SB16** (`sb16.c`): the DSP at 22xh -- reset, version 4.05,
  identification, the test register, the copyright string, direct DAC,
  8-bit single, auto-init and high-speed DMA, DSP 4's Bxh/Cxh in 8 and
  16 bits, mono and stereo, signed and unsigned, pause and continue,
  exiting auto-init, 80h's silence, F2h/F3h; recording delivers
  silence. Creative's ADPCM -- 4, 2.6 and 2 bits, single and auto-init,
  "with reference" (the odd commands and the auto-init ones) -- decoded
  a byte at a time by `media/uadpcm.h`'s `uadpcm_ct_byte()`, whose steps
  are DOSBox's measured tables as a formula (FFmpeg's `adpcm_sbpro`
  leaves out their half step). The CT1745 mixer with the SB Pro's registers mapped onto
  it; master, voice and FM levels apply. IRQ 7 and DMA 1 and 5 are fixed
  (mixer 80h/81h read them, writes are ignored), and the environment
  says so (`dos16.c`'s first environment). The machine starts at full
  volume, as DOSBox does, not the chip's -14 dB: there is no SBSET in
  AUTOEXEC to raise it, and a mixer reset returns there.
- **Two 8237s** (`dma16.c`): channels 0-3 in bytes, 4-7 in words, page
  registers, auto-init, the terminal-count status bits, and the current
  address and count readable -- games time their double buffers on it.
  The device pulls: nothing moves until the card takes it.
- **The OPL3 is Nuked-OPL3** (`userland/third_party/nukedopl3`, LGPL),
  compiled into libmedia only behind `media/uopl.h`, so w16 links it
  from `/lib/libmedia.so` -- Indeo 3's arrangement. At 388h-38Bh and
  220h-223h (228h/229h the OPL2 window). Its timers and status port are
  the card's, on emulated time: every AdLib detection routine reads them.
- **MIDI goes to a SoundFont** (`media/umidi.h`, a live port over the
  Music player's synth and bank): an MPU-401 at 330h in UART mode, its
  no interrupt (drivers poll; on the SB16 it shares IRQ 7, where a
  DMA handler would take it for a block's end), and the DSP's 38h and 34h-37h
  UART mode. Each byte renders the sound up to it first, as an OPL write
  does, and the synth is mixed at the card's master level. The
  MPU-401's intelligent mode acknowledges its commands (ACh's version
  1.5, ADh's revision) but its sequencer is not built; UART mode's FFh
  leaves without an acknowledgement, as Roland's does. What real systems
  do: DOSBox emulates both modes and sends the bytes to FluidSynth or an
  MT-32 emulation; NTVDM passed UART bytes to Windows' MIDI mapper; we
  play General MIDI only, through the bank the system already has.
- **The PC speaker** (`pc16.c`): counter 2's OUT gated by port 61h, the
  gate restarting the count, OUT held high with the gate low in modes 2
  and 3. Integrated over each 48 kHz frame, so a tone above what the rate
  holds averages out, and RealSound-style pulse-width sound comes out as
  its level; then a DC blocker, so a speaker left pushed out is silent.
  BEL (the BIOS's teletype, so DOS's console too) is the AT BIOS's beep,
  counter 2 at 533h (896 Hz) for 31/64 of a second, a second BEL
  lengthening it; the program runs on meanwhile rather than waiting in
  the BIOS, and its own write to port 61h ends the beep.
- **Rendered by emulated time** (`audio16.c`): each emulated millisecond
  is 48 frames, caught up to the present before every write that changes
  a source, so a change lands within a frame. The Sound Blaster takes
  its frames from DMA as time passes and raises its interrupt when a
  block ends, and `pc16.c` ends a slice at that moment (`sb16_due()`). A
  transfer remembers its stretch of time, so a frame rendered just late
  still plays what was playing then.
- **Time within a slice, and the bus's time.** A port read now sees the
  CPU's steps as they happen, not the slice's start, and every port
  access costs a microsecond's steps (three quarters for a write) --
  DOSBox's IO delay, an ISA bus's cycle. Without the first, a loop
  polling the OPL's status never sees its 80-microsecond timer expire.
- **The window pushes to the sound daemon** (`dosapp16.c`): 10 ms at a
  time, at the wall clock's pace, never padded. usnd's mixer moves a
  pushed source into soundd's client ring as it arrives, so an empty
  push queue is the normal state: a first build topped it up with
  silence whenever it looked low and put gaps in the first half second
  and a third of a second of latency after it. A chunk is dropped only
  when the queue is past 120 ms. A program that never touches a sound
  device opens no stream.
- **Against the reference VM** (`tools/tests/manual/dos_sound_ref.py`,
  local only): `sbdemo.com` on MS-DOS 6.22 with QEMU's `sb16`, `adlib`
  and speaker agrees on the DSP's answers, the mixer's IRQ and DMA, AdLib
  detection, the speaker's 1000 Hz, 16-bit stereo's 882 Hz and the FM's
  440 Hz. Where it differs, QEMU departs from the hardware: its port
  reads take no bus time (1000 reads of 388h finish in under a
  millisecond), its 8237 leaves channel 1's terminal count out of the
  status register after a block (Intel's datasheet: bits 0-3 latch at
  terminal count), and it plays a 16-bit stereo block of N words for N
  frames -- twice as long; Linux's `sb16_main.c` and DOSBox both count
  the length in words across both channels, as we do.
- **Not built**: the MPU-401's intelligent mode and MIDI input, E2h's
  DMA identification (Creative's own diagnostics use it; its only source
  is DOSBox's reverse-engineered table, GPL-2.0+, so left out), the ASP,
  recording anything but silence, older cards (the stage 5 panel's
  "sound card": an SB Pro or SB 2.0 by the DSP version it reports), an
  MT-32, and a Gravis Ultrasound.
- **Tests**: `sbdemo.com` (`userland/utils/w16/samples/dos/`, shipped)
  in `dos16_hostcheck.py`, a part a run, its output written with `run
  --wav` and measured -- pitch, length, peak: ADPCM's triangles to the
  exact peak each step makes, MIDI through `toy-gm.sf2`'s flute (an
  active-sensing byte inside a message, the note ended by running
  status), two BELs as one beep -- and
  `tools/w16/dos/pwmtest.asm`'s pulse-width speaker, with positive
  controls; and `audio_test.py`'s DOS phase, the same program in w16's
  window through soundd and QEMU's AC97, recorded on the host.

## Stage 4 as built (2026-12-04): protected mode

Picked 2026-12-04, over stage 5 (Retro Launcher) and stage 6 (the
real-mode JIT): a DPMI host in w16 rather than an emulated 386 protected
mode; the JIT's A000 trap compiled in only while a planar mode is set;
DOSBox's `cycles=auto` plus a `--cycles` switch now; and all of stage 4
at once, DOOM's DOS executable included.

- **What real systems do.** NTVDM's DOSX and dosemu2 are DPMI hosts
  beside the DOS they run: a DOS extender finds one (INT 2Fh 1687h) and
  asks it for selectors, memory and interrupt vectors. DOSBox has no host:
  it emulates the 386 itself -- CR0, the GDT and IDT, paging -- and the
  extender switches the CPU through XMS or VCPI as it would on bare DOS.
  DOS/4GW takes DPMI when there is one. We follow NTVDM: protected mode
  IS cpu16's descriptor table, which has no GDT, IDT or CR0 to switch, so
  the host is the way in -- and the Win386 programs' `dpmi16.c` already
  answers its descriptor and memory calls.
- **The host** (`dosdpmi16.c`). 1687h's entry switches a 16- or 32-bit
  client with CS, DS and SS made selectors of the same memory, ES the
  PSP's and the PSP's environment a selector. Its end -- 4Ch reflected
  to DOS, Ctrl-C, a fault -- frees every selector and block, puts the
  environment's segment back and leaves the CPU in real mode, so a batch
  file runs two DOS/4GW programs in a row. A client a running one
  started NESTS over it (2026-12-10, the application sweep below).
- **Mode switches are frames, never nested CPU loops.** Going down to
  real mode (a reflected interrupt, 0300h-0302h) saves the protected-mode
  context, points the CPU at the real-mode code with a return address in
  the BIOS segment, and lets the run loop go on -- so the timer, keyboard
  and Sound Blaster keep interrupting a long DOS call. The BOP at the
  return address pops the frame. Coming up (a hardware interrupt with a
  protected-mode handler, a real-mode callback) is the same the other
  way, on a 16 KiB locked stack; frames nest as deep as the program's
  calls. The real-mode stack for a switch down is below the latest
  real-mode context a frame holds, else the host's own (1687h's SI asks
  the client for 4 KiB of it).
- **The host's entry points are BOPs in both modes.** cpu16 runs a BOP
  in protected mode only from `bop_cs`, a code selector over the BIOS
  segment: protected mode's default vectors (a stub each), the
  exceptions' defaults, the return addresses, the raw switches.
  Elsewhere C4 C4 is still #UD.
- **Interrupts.** INT n in protected mode goes to the program's handler
  (0205h) or the host's default, which answers INT 31h and 2Fh's 1686h
  and reflects anything else to real mode's vector -- the frame pushed
  either way, as a handler chaining to the default expects. A hardware
  interrupt goes to a protected-mode handler in either mode, else real
  mode's vector. INT 1Ch, 23h and 24h, which real mode itself raises
  (the BIOS's timer calls 1Ch), are routed up when hooked, and a handler
  chaining down reaches the vector as it was before the route -- not the
  route again, which looped. A routed 23h or 24h answers in its
  registers and flags, as a reflected call does, and INT 23h's default,
  reached by a handler chaining on, ends the program as DOS's does.
- **INT 31h**: descriptors (0000h-000Ch, from `dpmi16.c`, with 0002h's
  one selector a segment), DOS memory (0100h-0102h, a selector each 64
  KiB), real- and protected-mode vectors, exception handlers for 00h,
  06h, 0Bh (since RTM), 0Ch and 0Dh (the faults the interpreter raises; DPMI 0.9's frame
  on the locked stack, the handler's RETF resuming where the frame
  says), 0300h-0306h (simulated interrupts, far and IRET calls with
  stack words copied, 32 callbacks, raw switches, no state to save),
  0400h, linear memory (0500h-0503h, the arena's, freed at the end),
  locking and the page size, 0800h for the first megabyte and the HMA
  (linear is physical there), 0900h-0902h on the FLAGS the INT 31h will
  restore. `--trace` logs every call, and every DOS and BIOS call too.
- **What the CPU and DOS needed.** Real mode keeps IOPL and NT in FLAGS,
  as a 386's does: DOS/4GW tells a 286 by those bits and refuses one.
  The user vectors 60h-67h and F1h-FFh are null, as DOS leaves them:
  DOS/4GW looks for a free vector as two equal ones, and with a stub
  each it searched forever. An INT through a null vector stops the
  program by name rather than running the vector table as code. An LE or LX executable is DOS's to run (its
  MZ stub starts the extender), and INT 21h FFh -- where extenders ask
  if they are resident -- answers AL 00h. dpmi16.c's ES:EDI is 32 bits
  for a 32-bit client though the call comes through the host's 16-bit
  stub: cut to 16, DOOM read its free memory as 0.
- **XMS 3.0** (`xms16.c`): blocks from the linear arena (a locked one's
  address is where it is, as 0501h's), moves to and from real-mode
  memory, locks, resizes, the 32-bit 88h-8Fh; A20 always on, the HMA
  the first asker's, no UMBs.
- **The JIT** (the `jit` setting and `--no-jit` as for Win386)
  translates the client's protected-mode code -- 32-bit flat code, and
  since 2026-12-04 16-bit code too (`docs/design/w16-jit-design.md`,
  stage 3) -- and since stage 6 (2026-12-06) real mode's, starting with
  the program rather than at the switch. While a planar mode is set, a
  translated access checks the VGA window and leaves the block for the
  interpreter, whose rd/wr go through the latches; opening or closing
  the window flushes the translations (`cpu16_set_mmio()`). DOOM runs
  94% of its instructions translated, eight times the interpreter's
  speed.
- **Speed** (`--cycles auto|max|N`): auto runs real mode at 3000
  instructions an emulated millisecond and a DPMI program as fast as the
  host goes; max does that always; N fixes it. The host check, with no
  wall clock, runs max at 100000. **Running as fast as the machine goes**
  (`dosapp16.c`'s `max_pace()`, reworked 2026-12-04): the count is set so
  the machine's milliseconds -- running, the picture, the sound -- take
  90% of real ones ON AVERAGE OVER 32 OF THEM, up by an eighth at most
  a window (the raise scaled by the share not spent on the bus) and
  down by half at most, a window that ended 20 ms late and further
  behind than it began cut by a quarter at least; a wait for the 3D
  card passes its own emulated time, counted halted, and is left out
  (`docs/decisions/gui-w16.md`). It had scaled toward each millisecond's own pace, a quarter
  of the way each time, and a game's milliseconds differ by far more
  than their count does -- Tyrian's wait loop runs translated at full
  speed, its frames go through far calls and interrupts the interpreter
  takes -- so the count climbed on the cheap ones and the dear ones
  overran: emulated time fell to 55% of real time on the ASUS, the music
  dragging, the JIT or not. Over a window it keeps real time in the demo,
  the interpreter alone included.
- **Tests**: `tools/w16/dos/dpmitest.asm` in `dos16_hostcheck.py` -- the
  386's FLAGS, free vectors, XMS's copy and lock, the switch, a
  descriptor, reflection and its results, 0300h, IRQ 0 in protected
  mode, INT 1Ch routed up and chained down, IRQ 0 coming up while a
  0301h call waits in real mode, a callback, a divide error caught and
  stepped over, DOS and linear memory, the interrupt flag, the raw
  switches -- with a positive control each; `cpu16_hostcheck.py`'s
  translated loop through open and closed device windows; and,
  local only, Open Watcom's DOS/4GW twice from a batch file and DOOM: a
  new game from the keyboard, the JIT's picture against the
  interpreter's byte for byte, its quit to ENDOOM.
- **Not built**: VCPI (an extender that switches the CPU itself runs
  under HIMEM alone since 2026-12-07: "The program's own protected mode
  as built" below); EMS; DPMI 1.0's functions; a physical mapping past the
  first megabyte (a VESA linear frame buffer); several DPMI programs at
  once; 000Dh's specific descriptors.

## Stage 5 as built (2026-12-04): the machine a program's settings make

w16's half of stage 5; Retro Launcher's DOS panel, which writes these
settings and reads the record, is the other. The keys and the record's
words are `userland/common/w16prefs.h`'s, shared with the launcher.

- **Speed** (`dos_speed`): Auto is stage 4's DOSBox `cycles=auto`, the
  machines of the day a fixed count each (`w16_dos_speed_cycles[]`), As
  fast as it goes `max`; `w16 --cycles` still overrides it.
- **The sound card** (`dos_sound`, `sb16.c`; the reasons are
  `docs/decisions/gui-w16.md`, "A DOS program's sound card is one of
  DOSBox's set"): an SB16 as stage 3 built it; an SB Pro 2 (DSP 3.02, the
  OPL3, 8-bit stereo through mixer 0Eh, the CT1345's registers, no 16-bit
  DMA or MPU-401, `BLASTER=A220 I7 D1 T4`); an SB 2.0 (DSP 2.01, an OPL2,
  no mixer, `A220 I7 D1 T3`); an AdLib (an OPL2 at 388h, no BLASTER); the
  speaker alone. A DSP before 4.xx takes the SB16's own commands as
  DOSBox's does -- no argument bytes, nothing done; an OPL2's second bank
  is absent and its status reads bits 1-2 set. What real systems do:
  DOSBox's `sbtype` and `oplmode`, which this follows; NTVDM had the
  speaker only.
- **Memory** (`dos_memory`, `dosmach16.c`): XMS, DPMI's linear blocks
  and EMS draw from one budget of the arena, at most the setting's
  megabytes together; XMS 08h/88h, DPMI 0500h and EMS 42h report what is
  left of it. The DPMI host's own locked stack is not counted.
- **EMS** (`dos_manager=emm386`, the default; `ems16.c`): LIM 4.0 at INT 67h, the
  frame at E000h, found by the EMMXXXX0 name at offset 0Ah of the
  vector's segment (a device header at F000:0000) and by opening
  EMMXXXX0 as a device; the 3.2 functions and 4Fh-54h, 57h-59h and 5Ah.
  Mapping copies pages in and out of the frame (`docs/decisions/gui-w16.md`,
  "EMS maps by copying a page into the frame"). Off, there is no driver:
  INT 67h's vector stays null. VCPI (DEh) answers "not supported", so an
  extender takes DPMI.
- **MOUNT** at the prompt (`command16.c`, `dosfs16.c`): `MOUNT X FOLDER`
  (C-Y, a SaunaOS folder), `MOUNT -U X`, `MOUNT` to list, in DOSBox's
  words; for the window's machine until it starts again. A mounted drive
  is labelled by its folder's name.
- **The last run** (`dos16_last_lines()`, written by `dosapp16.c` through
  w16.c's record): `exit N`, then a `used` line for each video mode set,
  the speaker, the Sound Blaster's DSP playing, the OPL, MIDI and the
  mouse, in the order first seen, and the most DPMI, XMS and EMS held, in
  KB. Written at each end and when the window is closed mid-run; the DOS
  Prompt's own runs keep none.
- **.BAS files**: `w16 FILE.BAS` runs `QBASIC.EXE /RUN FILE.BAS` from the
  file's folder, QBASIC.EXE found there or in drive C:'s DOS, QBASIC or
  root folder; the window, settings and record are the .BAS's. `w16
  --check` says `dos a QBasic program` and, without QBASIC.EXE, `needs
  QBASIC.EXE ...`; for a DOS program it adds `extender DOS/4GW` (or
  DOS/32A, PMODE/W, DJGPP) from its first 64 KiB.
- **The window** honours the program's screen effect over its picture,
  a scanline per mode line (`fx16.c`, shared with the Windows client
  area), with the pointer mapped through a curve; its scale and Scaled
  by were already the program's.
- **Tests**: `dos16_hostcheck.py` -- `tools/w16/dos/cardtest.asm` on each
  card (BLASTER, the DSP's version, OPL2 against OPL3, the MPU-401, the
  mixer), `emstest.asm` (both detections, map and remap through the
  frame, 50h, 57h in and out, names, 58h, a reallocation, XMS 08h within
  a 4 MB cap and less what EMS holds, EMS off), MOUNT through the shell,
  and the record's lines -- each with a positive control.
- **Not built**: EMS's 55h/56h (map and jump or call), alternate map
  registers and the OS functions; VCPI; the SB 1.x, SB Pro 1, Game
  Blaster and Gravis Ultrasound; the SB Pro's output filter; a MOUNT of a
  disc image or a CD-ROM drive letter (stage 5's roadmap item).

## Stage 5 as built (2026-12-04): Retro Launcher's DOS programs

The launcher's half (`userland/apps/apps/retrolauncher/`, `dos.c` for the
words), D2 as picked, with these choices made on the way:

- **One folder list, two sections.** The sidebar's Windows 3.x and
  MS-DOS sections each have an All row and the folders and CD-ROM drives
  that hold their programs; a folder holding neither is under Windows
  3.x. Picked over a `system=` tag per folder, which asks once more per
  folder. **A DOS program in Windows' own directory -- one holding
  `WIN.COM` or `KRNL386.EXE` -- is Windows' helper and is not offered**
  (unless `--show` names it): C:\WINDOWS's EMM386, SMARTDRV and WININIT.
  The first build listed a mixed folder under both, and on the ASUS
  MS-DOS showed little but Windows 3.11's own tools (picked 2026-12-04, as
  Windows and Boxer never offered them either). That rule first took ANY
  DOS program beside a Windows program for its helper, and hid Warcraft
  II's game behind the 11 KB Win16 stub of its map editor; narrowed to
  Windows' own directory 2026-12-10 (the maintainer's pick), so a Windows
  CD's DOS installer is listed again, as any DOS folder's SETUP is.
  **`WIN.COM` itself is offered** once `w16 --check` names it Windows
  (2026-12-13, "Starting Windows 3.11 easily as built").
  A `.COM`, `.BAT` or `.BAS` is DOS by its name, an `.EXE` once
  `w16 --check` has said `dos`, so the sidebar follows the checks as they
  land. The DOS samples (`/usr/share/w16/dos`) are a default folder.
- **The panel**: what it is (its extender from `--check`'s `extender`
  line), what its last run used (the record's `used` lines in words:
  each graphics mode, the mouse, the sound, each memory's peak), why it
  stopped, then Speed, Sound card, Memory, Memory manager, and the three
  display rows and Drive C: a Windows program has; Run and Open DOS prompt
  here in the footer. Speed is named for a machine (S1); a cycles count
  is `w16 --cycles`' alone.
- **Options > MS-DOS** sets the defaults, as segments: a `.ui` choice is
  always segmented, so the mockup's dropdowns became short labels, as
  Scale's eight are.
- **Icons by kind** (L1): the DOS Prompt's window for a program,
  QBasic's blue screen for a `.BAS`, a sheet with a prompt for a `.BAT`
  (`tools/gen/icon_art.py`'s `dosbasic` and `dosbatch`).

Tests: `tools/hostchecks/retro_dos_hostcheck.py` (the words, in every
preflight) and `tools/tests/gui/retro_dos_test.py` (the sections, the
list, the icon, a setting, Run and the prompt end to end).

## VESA as built (2026-12-04): the SVGA

Picked 2026-12-04 over stage 6 (the real-mode JIT), the raw-switch
extenders and a pass on the ASUS, each choice the recommended one: VBE 2.0
with the linear frame buffer and DPMI's mapping of it, all of it in one
session; the window V1; DOSBox's set of modes; video memory mapped, not
copied. What the others do: QEMU's std-vga is Bochs's VBE 2.0, its frame
buffer a PCI BAR and its 64 KiB bank window an alias over video memory;
DOSBox emulates an S3 Trio64 with VBE 2.0, its frame buffer at
E0000000h, its page handlers pointing the bank at video memory; NTVDM had
no VBE, and SVGA games did not run under it.

- **`vbe16.c`**: INT 10h AH=4Fh's 00h-03h and 05h-0Ah -- the controller
  block (a "VBE2" caller gets 2.0's names), each mode's block, a mode set
  (bit 14 the linear buffer, bit 15 the memory kept), the current mode,
  the bank, the scan line length (in pixels or bytes, whole pixels and
  8-byte units), the display start, the DAC's width and the palette, and
  the protected-mode interface. 04h's state save is refused, as are the
  1.x calls past 0Ah.
- **The modes, DOSBox's S3 set**: 100h, 101h, 103h, 105h and 107h (640x400
  to 1280x1024 in 256 colours), 10Dh-11Bh (15, 16 and 24
  bits, 320x200 to 1280x1024), 32 bits at 140h-144h (DOSBox's S3 puts 32
  bits at the 24-bit numbers; VESA 1.2 says 24, and a program reading
  4F01h finds either), and the planar 102h -- the VGA's own 800x600
  16-colour mode, which the BIOS also sets as INT 10h 6Ah.
- **Video memory is one shared-memory object, 8 MB, made at the first
  INT 10h AH=4Fh (a text program never pays for it) and mapped twice into
  the arena**: whole at the arena's top as the linear frame buffer, and 64 KiB
  of it at A0000 for the bank CR6Ah names, remapped by `mmap(MAP_FIXED)` at
  a bank switch. The bank and the buffer are the same bytes, plain memory
  to the interpreter and the JIT alike. Its linear address is its physical
  address too, so DPMI 0800h hands it back unchanged, and a flat-real-mode
  program reaches it as well. The kernel learned to honour `mmap`'s offset
  over an shm object for this; it had mapped page 0 whatever the offset.
  Rejected: copying a bank in and out at each switch (a program switching
  thousands of times a frame copies 128 KB each time) and cpu16's mmio
  window (a callback a byte, and a JIT trap on every access).
- **The protected-mode interface is S3-shaped code**: a program copies
  4F0Ah's table into its own segment and calls it there, where w16's BOP
  is not taken (`cpu16.c` takes one in protected mode only from the
  host's selector). So its three routines write the S3's CR6Ah (the bank)
  and CR69h (the display start's bits 16-20, in dwords) through port
  3D4h, and the DAC's ports for the palette, as an S3's own BIOS does;
  real-mode 4F05h and 4F07h set the same registers, and the picture reads
  them.
- **The BIOS in a 256-colour VESA mode**: its pixels (0Ch/0Dh) and its
  TTY in 8x16 cells (the BDA's columns and rows set to the mode), as a
  VBE BIOS has them; the direct-colour modes have none. The mouse's ranges
  are the mode's resolution, as CuteMouse takes a VESA mode, and its
  cursor in direct colour flips to white.
- **The window (V1)**: a mode larger than G3's 640x480 box is shown at
  its own size, its pixels square (SVGA modes are 4:3 already, 1280x1024
  5:4), shrunk to fit the screen with its aspect kept; a VGA mode keeps
  G3's box. The status bar says "VESA 800x600, 256 colours", "VESA
  1024x768, 65,536 colours", "... 16.7 million colours". **toywm keeps a
  window its client grows inside the work area**, Mutter's
  `constrain_fully_onscreen`: a window that was all on screen is moved up
  and left just enough, so a DOS window grown from text to 1024x768 keeps
  its status bar above the taskbar (not the person's own drag, nor a
  maximized, snapped or fullscreen window).
- **The snapshot copies only the picture's pixels**
  (`dos16_screen_copy()`): it is sized for 1280x1024 in direct colour, 5 MB
  a text screen no longer drags about between the threads.
- **Retro Launcher** names the VESA modes a program used, and a program
  that used one sums up as "VESA".

Tests: `tools/w16/dos/vbetest.asm` a case a run and `tools/w16/dos/vbelfb.asm`, a
DPMI client calling the copied protected-mode code
(`tools/hostchecks/dos16_hostcheck.py`, with six controls), and
`tools/tests/gui/dos16_window_test.py`'s VESA case (the shipped
`samples/dos/vbedemo.asm`: 800x600 at its own size, 1024x768 shrunk to
fit and moved above the taskbar). Not built: VBE 3.0's refresh rates and
stereo, the 16-colour 104h and 106h, 4F06h and 4F07h in the planar 102h, a hardware cursor, VBE/AF; and DPMI
1.0's 0801h unmapping changes nothing.

## Borland's RTM as built (2026-12-04): 16-bit protected-mode programs

Picked 2026-12-04, over stage 6, the raw-switch extenders and an ASUS
pass: make Tyrian 2.1 run (the authors' freeware release, kept local
like DOOM). Its `TYRIAN.EXE` is a 4 KB launcher for `FILE0001.EXE`, a
Borland Pascal 7 protected-mode program: an NE file whose stub loads
Borland's RTM (`RTM.EXE`, with `DPMI16BI.OVL` as its own DPMI host for a
machine with none). RTM takes ours, as a 16-bit client.

- **What real systems do.** Windows 3.x's DPMI host offers the "MS-DOS"
  extension (INT 2Fh 168Ah) and with it INT 21h from protected mode,
  each buffer copied through a real-mode transfer buffer; dosemu2's
  translator and HDPMI do the same. RTM refuses a host without it ("no
  DOS extensions in the DPMI server") unless Windows' enhanced mode
  answers 1600h. We offer the extension but translate in the host's DOS
  (`docs/decisions/gui-w16.md`, "A 16-bit DPMI program's DOS calls...").
- **DOS from protected mode** (`dosdpmi16.c`'s `pm_int21()`, 16-bit
  clients only): INT 21h runs in the host as it is, since `cpu16_ptr()`
  reads a selector as readily as a segment; vectors, memory, the PSP,
  2Fh's DTA set in real mode, and the segments 34h, 52h, 5D06h and 63h
  answer are translated; 00h, 31h and 4Ch go down to real mode; EXEC,
  26h and 55h are refused. The extension's entry point answers no
  function (Windows' 0100h, the LDT's own selector, is not offered).
  DOS gained 5D06h (the swappable data area: its critical-error and
  InDOS flags) and 5D0Ah, which RTM asks for.
- **The DTA in either mode** (`dosfs16.c`): a find or an FCB call run in
  protected mode writes the DTA DOS set in real mode through its linear
  address, and the other way round; an EXEC from 0300h saves a protected-
  mode DTA as the real-mode segment:offset it is. 49h and 4Ah take any
  selector of a paragraph (the PSP's, the environment's), as DOSX did.
  Ctrl+Break seen at a console call goes down to real mode for INT 23h;
  at a call with a pointer it waits for the next.
- **Segments on demand**: a descriptor 000Ch or 0009h marks not present
  is kept (`cpu16.h`'s `D_ABSENT`), loading it into a segment register
  or CS is #NP (exception 0Bh) with the selector as the error code, and
  the frame's SP is the one the instruction found, so the far CALL or
  RETF that touched it runs again once RTM's handler has loaded the
  segment and marked it present.
- **A resident client**: RTM ends with 31h from protected mode and stays
  to load the program through INT 2Fh, switching itself up with 0306h.
  Its selectors, memory and vectors stay; freeing its PSP's block (49h)
  ends it, and until then a second client is refused.
- **REP is one step a repetition**, as DOSBox counts cycles: counted as
  one, Tyrian's frame copy made it run fifty times slower than real time.
- **Speed**: measured on the ASUS 2026-12-04, the demo did not keep
  pace -- the emulated clock at 55% of real time, the music dragging --
  for the pacing's sake more than the interpreter's (stage 4's "Speed").
  With the windowed pacing it keeps real time, and the JIT, translating
  its 16-bit code since the same day, runs ~340,000 instructions an
  emulated millisecond in it against the interpreter's ~30,000. It polls
  the keyboard (INT 21h 0Bh) and the mouse (INT 33h 03h) ~300 times an
  emulated millisecond while it waits: INT 33h's calls without a pointer
  are answered in protected mode while nothing hooked real mode's
  vector (`pm_mouse()`), where each was two mode switches.
- **Tyrian 2000** syncs IRQ 0 to the vertical retrace: once a frame it
  masks IRQ 0, waits for a retrace to start, reloads counter 0 in mode 3
  with 4300h -- a little longer than a 70 Hz frame, so the count never
  runs out -- and unmasks it for a few instructions. Its only IRQ 0 is the
  8254's: the control word sets OUT high, and OUT was low, the period's
  second half (DOSBox raises IRQ 0 there too). Taking it needs the
  interrupt the moment the unmask makes it deliverable, so a port write
  that does (an unmask, an EOI, an edge) ends the CPU's slice after its
  instruction (`cpu16`'s `cut`; DOSBox ends its slice the same way). Without
  either, the game stayed on its logo for ever. `tools/w16/dos/synctest.asm`
  is the same pattern in the repo.
- **An NE marked for OS/2 is DOS's** (`mz_is_dos()`): Borland Pascal's
  and C++'s 16-bit DPMI programs are NE files with target OS 1, their MZ
  stub starting RTM -- Tyrian's `SETUP.EXE`, `SHIPEDIT.EXE` and
  `FILE0001.EXE`. Taken for Windows programs they went to the Windows
  loader when opened by themselves, and Retro Launcher listed their
  folder under Windows 3.x with the game's own DOS launcher hidden as a
  helper. Windows' NE files say 2 (0 before 3.0). `tools/w16/dos/necheck.asm`
  is such a file in the repo.
- **A PE whose stub is a program is DOS's** (2026-12-07, picked):
  Comanche's Windows 95 update makes `COMANCHE.EXE` a PE whose 2 KB stub
  starts `C1.EXE` under DOS. MS-DOS runs any PE's stub; w16 runs only a
  stub of a real program's size (512 bytes or more, `MZ_REAL_STUB`,
  measured to the PE header -- MSVC's MZ header claims 1104) with
  no "cannot be run in DOS mode" / "run under Win32" / "requires
  Microsoft Windows" in it, and leaves a linker's stub refused -- so a
  Windows 95 program in a game folder (Warcraft II's editors) is never a
  DOS tile that only prints that line. `pestub.asm`, `pestd.asm` (a
  short stub whose header claims more) and `pestmsg.asm` (a linker's
  message).
- **Tests**: `tools/w16/dos/pmdos.asm` in `dos16_hostcheck.py` -- the copy
  of itself that goes resident, the second client refused and then
  allowed, the extension, the PSP, both DTAs, a file made, found, read
  into a 48h block, 25h/35h, 34h and 5D06h, and #NP on a data load, a
  far CALL and a RETF -- with a positive control each; LAR and LSL
  answer for a not-present selector (P clear), as a 386 does; and, local only,
  Tyrian: RTM loading it, and its demo drawn 16 s in; Tyrian 2000 past
  its logo to its demo, 30 s in.
- **Not built**: INT 10h's calls and INT 33h's pointer calls and EXEC
  from protected mode; translation for 32-bit clients; Windows' LDT
  alias.

## The game sweep as built (2026-12-05)

Six games after Tyrian, each brought to playing with sound in turn and
driven headless first (`dos16_check run ... --keys --every --ppm --wav`,
`{wMS}` waits between keys): Commander Keen 4, Wolfenstein 3-D, Duke
Nukem 3D 1.3d, Heretic 1.2, Quake 1.06 (shareware) and Second Reality
(freeware), local-only fixtures like DOOM's. What each needed:

- **Keen 4 and Quake: nothing.** Quake's DJGPP executable takes our DPMI
  host instead of its CWSDPMI and finds VESA 2.0 and the SB16 itself.
- **Wolfenstein 3-D: string I/O.** `REP OUTSB`/`INSB` (and the word forms)
  run through `string_op()` like the other string instructions, each
  repetition a port access; the palette loads are `REP OUTSB` to 3C9h.
- **Duke Nukem 3D: GDT selector 40h**, and **CS's D bit kept with the
  fetch window**. DOS/4GW 1.97 (DOOM's is older) loads selector 40h for
  the BIOS data area, which Windows', NTVDM's and dosemu2's hosts give
  their clients: `cpu16`'s `gdt40`, a data descriptor at linear 400h, set
  while a DOS client runs. And under its SETUP's launch an IRQ 7 taken in
  translated 32-bit code entered the 16-bit handler with the 32-bit
  operand size: a far jump had set `cs32` for the new segment without
  marking the fetch window stale, so a CS written straight back to the
  window's selector skipped the rebuild (`set_cs32()`).
- **Heretic: a freed selector popped loads null.** DOS/4GW 1.97's INT
  31h wrapper pops the ES it pushed after the client's 0101h freed that
  selector. dosemu2 zeroes the live registers holding a selector it
  frees; a not-present fault instead (dosemu2's descriptor) still ended
  DOS/4GW. `cpu16`'s `freed_null`, DS/ES/FS/GS only, DOS clients only --
  and any free LDT entry, not only one the client freed, so a wild
  selector fails later, at its first use, rather than at its load.
  And INT 10h 5Fh (a Chips & Technologies probe) answers as absent.
- **Descent: a DPMI client's store through its code selector goes
  through.** Descent 1.5's own `HMIMDRV.386` (also Descent II's) has a
  "reset all controllers" filter in its MPU-401 driver that keeps two flags
  in the driver's code segment, reached by `push cs / pop es / mov
  es:[...]`. A 386 raises #GP and the game ends at its first MIDI message
  (it hangs real PCs); DOSBox checks no segment type, so it worked there.
  `cpu16`'s `code_writes`, set by the DOS host: a write through a readable
  code selector of `desc` goes through, decided in `mem_slow()` so the fast
  path keeps the 386's rule. Not in real mode or the program's own
  protected mode, and never for Win16 programs. The SB16/OPL setup ran
  as is.
- **Second Reality: real mode's single-step trap, SGDT, INT 13h, 55h, and
  SS:SP kept at every INT 21h.** Its loader points INT 1 and 3 at itself,
  sets TF from an INT 3 handler and decrypts the next instruction from
  each trap: INT 1 follows an instruction that STARTED with TF set (in
  real mode), but not INT n, INT3 or INTO (Intel's rule; trapping there
  handed the BIOS stub to the decryptor) nor a MOV or POP to SS; the
  BIOS's own INT 1 and INT 3 are an IRET. SGDT/SIDT store a 386's reset tables (its V86
  test); INT 13h answers for no drive (AH 01h, CF -- DOSBox's); 55h makes
  the child PSP and makes it current (RBIL); and every INT 21h from real
  mode keeps its caller's SS:SP in the current PSP, as DOS's entry did,
  so the end of a child the loader made itself returns on the stack of
  the loader's last call.
- **`w16 FILE ARGS`**: everything after FILE is the program's own
  (`first_operand_ends_options`) -- `-nocdaudio` was read as w16's `-o`.
- **Tests**: `tools/w16/dos/loadtest.asm` (the trap's count across an
  INT 21h and a POPF clearing TF, SGDT, INT 13h, 55h and the return on
  the parent's stack, the timer taken at IP 0 of a segment, a control
  each), `dpmitest.asm`'s selector 40h and
  freed-selector steps, `gfxtest.asm`'s DAC by `REP OUTSB`/`INSB`, and
  `cpu16_check`'s cs32 case -- all with positive controls.
- **On the ASUS (2026-12-05)**: Duke's demo at 95% of real time, 18.6
  pictures a second; Heretic's at 100%, 27.6; Keen 4 at 100%, 80% idle;
  Quake keeps real time but draws about 6 pictures a second -- 36 in
  its timedemo since the x87 runs on the live host FPU and in translated
  code, 47 since translated blocks chain (both 2026-12-06,
  `docs/design/w16-jit-design.md`). Duke's 30 emulated seconds take 5.9 s
  on the dev host instead of 21.1 since the operands its Build engine
  rewrites are read as translated blocks run (2026-12-06, the same
  document's "Self-modifying operands"); on the ASUS its demo changes
  60.5 pictures a second instead of 18.6.

## Fullscreen as built (2026-12-06)

The maintainer's picks: Alt+Enter and the window menu, both fit and whole
steps as a per-program choice, kept per program, a hint and a mouse lock.

- **Alt+Enter** toggles it (Windows 3.1's and 95's DOS box, DOSBox), kept
  from the program -- neither the press nor the release of its Enter
  reaches the machine. Windows kept "Display usage: Full screen" in the
  program's PIF; here it is `dos_fullscreen`, written through hlpbroker as
  the screen effect is (the sandbox keeps w16 from its own settings).
- **The window menu** offered Fullscreen only for resizable windows, and
  the DOS window's size is its picture's. Rather than offering it for
  every fixed window (Calculator's would be a white page), a fixed window
  says it can: `WIN_HINT_FULLSCREEN` (`UAPP_FULLSCREEN`). `WIN_EV_RESIZE`
  now carries `WIN_RESIZE_FULLSCREEN` beside `_MAXIMIZED`, Wayland's
  configure state, so uapp knows a fullscreen the menu made and takes the
  screen's size; leaving it, a fixed window goes back to its `on_size`
  and hears it through `on_resize`. Since the window resizes (2026-12-07,
  below) it needs none of that: a resizable window's menu offers
  Fullscreen, and `UAPP_FULLSCREEN` stays for a fixed one that wants it.
- **The fit** (`full_fit()`, `fit_view()` since the window resizes): the window's own box -- text's 720x400,
  VGA's 4:3 640x480, an SVGA mode's own size -- as large as the screen
  takes; `dos_fit=whole` makes the mode's LINES a whole number of the
  screen's each, the width at the same shape: with 4:3 kept, 320x200 can
  never be whole both ways (DOSBox Staging's `integer_scaling =
  vertical`). The scaler's method (sharp-bilinear by default) draws it;
  the screen effect runs over the fitted picture.
- **The hint** is libui's toast pill, near the top so a game's status
  panel stays clear, for three seconds; with the pointer locked it names
  Ctrl+F10 too. **A program that uses the mouse** is locked on entering
  (or when it first takes the mouse up), the lock given back on leaving
  and taken again when the window gets the focus back.
- **A program that ends** while fullscreen comes back to its window, where
  Run again and Close are; that leaving is not written to its settings.
- **Not done**: the display lease (`UAPP_SCANOUT`) -- the screen effect
  reads its output back, which write-combining memory makes slow; a
  fullscreen without the effect could take it.
- **Tests**: `dos16_window_test.py`'s step 13 -- Alt+Enter through QEMU's
  keyboard (vgademo.com still in mode 13h, its swatches at the fitted
  4:3, black beside), the setting kept and cleared, the window menu in
  and out, `dos_fit=whole` opening fullscreen in whole steps, the hint
  drawn and gone; red with the hint not set and the fit ignored.

## The memory manager as built (2026-12-06): DOS/32A and PMODE/W

Picked 2026-12-06, over Duke 3D's frame rate, stage 6 and the x87 parks:
the extenders that switch the CPU themselves on a bare machine, through
real mode that looks like EMM386's V86 mode -- a per-program setting, the
panel's Expanded memory row becoming **Memory manager** (mockup M2).

- **What real systems do.** DOS/32A and PMODE/W switch the CPU
  themselves when the machine is in real mode (raw, or through XMS); in
  V86 mode, which EMM386 and Windows put DOS in, they cannot, and take
  VCPI or DPMI instead. NTVDM ran DOS in V86 mode with a DPMI host and no
  VCPI, so both ran on its DPMI host; DOSBox emulates the 386's own
  switch. We follow NTVDM: our DPMI host is already there, and cpu16 has
  no GDT or CR0 to switch (stage 4's decision).
- **How they tell.** Found by running both under `dos16_check`'s
  `--trace` and an instruction trace: DOS/32A clears IOPL with POPF and
  reads it back (it stays 3 in V86 mode); PMODE/W, having found DPMI,
  reads CR0 with `MOV EAX,CR0`, which EMM386 answers for V86 code and w16
  stopped on. On the reference VM, MS-DOS 6.22 with `EMM386.EXE RAM`
  gives SMSW 0011, IOPL 3 through POPF and CR0 00000011; with HIMEM
  alone 0010, IOPL clearable and 00000010. `cpu16`'s `v86` gives
  exactly those (`cpu16_real_flags()` for every write of real mode's
  FLAGS -- POPF, IRET, a program's start, the DPMI host's real-mode
  calls). VCPI still answers "not supported".
- **PSP:2 stays through 4Ah.** DOS/32A shrinks its block and then reads
  PSP:2 for the top of memory; w16 rewrote PSP:2 on every 4Ah of the
  program's own block, so DOS/32A saw only its shrunk block and stopped,
  "not enough DOS memory". MS-DOS 6.22 keeps it (9FC0 before and after
  a shrink, on the reference VM), and now so does w16.
- **The setting** (`dos_manager`, `dosmach16.c`): `emm386` -- EMS at INT
  67h and V86 mode, the default; `noems` -- V86 mode without EMS
  (EMM386's NOEMS); `himem` -- real mode, no EMS, as with HIMEM.SYS
  alone. It replaces `dos_ems`, which said only whether EMS was there,
  because loading EMM386 is what put a real machine in V86 mode: one
  row, as a CONFIG.SYS decided both. Under `himem` DOS/32A switches by
  itself -- it stopped at its LGDT until the program's own protected mode
  was built (below); under `emm386` and `noems` a program's LGDT or MOV
  CR0 stops it, saying to set the memory manager to HIMEM only. `himem`
  is for programs that refuse V86 mode ("remove EMM386"). PMODE/W runs under all three: it reads CR0 in real mode
  too, as a 386 allows, then takes the DPMI host it found.
- **Tests**: `tools/w16/dos/v86test.asm` under each manager in
  `dos16_hostcheck.py` -- PSP:2 kept, SMSW, IOPL and CR0 against the
  reference VM's numbers, LGDT's stop (now under EMM386) -- red with POPF
  clearing V86's IOPL, CR0 unreadable, 4Ah moving PSP:2, or HIMEM being
  V86 too; and, local only, Open Watcom's DOS/32A and PMODE/W running a
  C program's 4 MB malloc, DOS/32A under HIMEM stopping at its LGDT (since
  2026-12-07 both run there by their own switch), and
  DOOM rebound to each by DOS/32A's SB.EXE and PMWBIND.EXE -- both run as
  DOS programs here -- playing a new game. Heretic and Duke 3D rebound
  the same way played their demos by hand.
- **Not built**: VCPI. The raw switch itself was built 2026-12-07 in
  DOSBox's shape, descriptor tables in guest memory (below).

## Stage 6 as built (2026-12-06): real-mode code translated

Picked 2026-12-06 over a second game sweep, the DPMI gaps and the JIT's
leftovers: the JIT translates real mode, segment loads and far transfers
inline, at every speed (QEMU's shape; DOSBox's `core=auto` interprets real
mode, rejected). What was built and measured is
`docs/design/w16-jit-design.md`'s "Stage 6"; for DOS itself:

- **The JIT starts with the program** (`dos16_run_ms()`), so a program
  that never switches to protected mode has one; `--no-jit` and the `jit`
  setting still turn it off.
- **A program's image loaded over translated code drops it** (`dos16.c`,
  EXEC and the overlay load): the next program often loads at the same
  paragraph, and its PSP's INT 20h is code too.
- **A translated run is the interpreter's, instruction for instruction**,
  so the speed list's 486DX2, Pentium and As fast as it goes reach real-mode
  programs at last: Keen 4 at the Pentium setting runs at 11.5 times the
  interpreter's speed on the dev host, Monkey Island 8.7, Second Reality
  6.7, Wolfenstein 3-D 6. On the ASUS, Monkey Island at the Pentium
  setting kept 33% of real time interpreted and keeps all of it
  translated, using under a quarter of the machine.
- **A hardware interrupt reflected down to real mode gives the code it
  stopped its own FLAGS back** (`dosdpmi16.c`'s `rm_return()`): it had
  returned real mode's arithmetic flags, as a software INT answers, and a
  handler chaining to the host's default had its CF land in the
  interrupted code. `dpmitest`'s "irq flags" step.

## The program's own protected mode as built (2026-12-07): unreal mode and the raw switch

Picked 2026-12-07 over VCPI alone, Duke 3D's JIT leftovers and a second
game sweep, and wider than the recommended "unreal only": the program's
own protected mode in full -- its GDT, LDT and IDT, 32-bit code,
exceptions and interrupts through its IDT -- so Ultima VII's unreal mode
and the extenders' raw switch both run under the `himem` memory manager.

- **What real systems do.** Unreal mode is a 386 behaviour: a real-mode
  segment load writes only the base of the register's hidden descriptor,
  so a 4 GiB limit loaded in protected mode survives PE being cleared.
  Origin's Voodoo memory manager (Ultima VII) and Comanche run in it, and
  refuse EMM386, since V86 mode cannot set PE; NTVDM, all V86, never ran
  them. DOSBox runs them because its CPU is a whole 386 reading the
  program's tables. We follow DOSBox in shape, at one privilege level.
- **A third CPU mode, `gpm`** (`cpu16.h`): `real` 0, the program's
  selectors read from ITS tables in its memory, never w16's `desc`. Each
  segment load reads the 8 bytes into the register's hidden descriptor
  (`rm[s]`) AT THE LOAD, and a mode switch makes every register's
  descriptor current first and then keeps it -- a lazy fill would read a
  paragraph as a selector after `mov es,bx` / clear PE, unreal mode's very
  sequence. Real mode's loads now keep the limit too (`rm_fill()`);
  `cpu16_set_real()` (the DPMI host's switches) puts FFFFh back.
- **CPL 0 only** (until 2026-12-12: rings, call gates and V86 mode are
  now emulated, below, "Windows 3.11's own enhanced mode"). A call or
  task gate, IRET with NT, an IRET into V86 mode and paging (CR0.PG)
  stopped the program with a named reason (`FAULT_W16`, never delivered
  as an exception); a task switch still does (paging since stage 2,
  below, "Stage 2 as built").
- **Expand-down segments** (2026-12-07, Comanche's NovaLogic extender
  makes its stack one through DPMI's 0009h): `CPU16_DF_DOWN` on a linear
  descriptor, from the program's own tables or DPMI's 0009h/000Ch, and
  the full 386 check -- valid offsets ABOVE the limit, to FFFFh or with
  the B bit FFFFFFFFh (`cpu16_fits()`), the interpreter, the string
  runs, the DOS calls' buffers and 32-bit translated code alike;
  16-bit translated code leaves such an access to the interpreter.
  000Bh and LAR report the E bit. A real-mode load drops it, as it drops
  the D bit.
  Every program met so far runs everything at ring 0. CR2, CR3 and the
  debug registers are stored and read back; LTR marks its TSS busy and
  does nothing else.
- **Exceptions and interrupts** (`cpu16_gpm_exception()`,
  `cpu16_irq_gpm()`): #DE, #UD, #NP, #SS and #GP restart their instruction
  through the program's IDT with the 386's error code; a vector with no
  gate is #GP naming the IDT entry, and a fault the IDT cannot take ends
  the program where a 386 would shut down. IRQs reach its IDT from
  `pc16.c`'s loop; HLT idles as in real mode.
- **INT 0Dh in real mode, if hooked.** A real-mode #GP (a limit overrun)
  is INT 0Dh as on a 386 when the program has pointed that vector away
  from the BIOS's IRQ 5 stub -- unreal mode's managers make the 4 GiB
  limits again there and return to the access; unhooked, the stub's IRET
  would retry it for ever, so the program stops on the fault as before.
- **The JIT** translates the program's own protected mode as it does
  w16's (2026-12-07, `docs/design/w16-jit-design.md`, "The program's own
  protected mode"): blocks keyed on selectors and `desc_gen`, which a
  load that changes a hidden descriptor bumps. Real mode is translated with each register's kept limit
  COMPILED IN to inline loads (64 KiB, the arena's rest, or none
  translated for a limit between); `jit16_real_limits()` drops the blocks
  only when leaving protected mode changed a limit, so an extender's
  switch on every DOS call costs no flush.
- **Speed's auto** goes to "as fast as it goes" once a program has set PE
  itself (`pe_ever`), as for a DPMI client.
- **Ultima VII** (eXoDOS's copy, local only in `saunaos-other/ultima7`)
  then needed DOS, not the CPU: INT 21h 3Ah removed nothing (it unlinked
  the folder), so a new game never rebuilt GAMEDAT; a find resumed by
  position, so deleting each file it found skipped every other one (it
  now resumes after the name it last gave); `U7IFIX*.` matched nothing
  (patterns with a dot match name and extension apart, as DOS's FCB
  fields do); `LINKDEP1.` is `LINKDEP1`; 2Eh/54h, the verify flag; XMS
  04h answers done, A20 staying on; and 36h's 32 KiB clusters were 8000h,
  negative to a signed multiply. From the intro through character
  creation into Trinsic, with its music, headless at 9 times real
  time on the dev host. DOOM bound to DOS/32A runs its demo under
  HIMEM alone at 6.4 times real time on the dev host (0.71 interpreted).
- **Tests**: `tools/w16/dos/unreal.asm`, `rawpm.asm` and `gpmjit.asm` in
  `dos16_hostcheck.py`, translated and interpreted, with a positive
  control each for the kept limit, the flush, the compiled reach, INT
  0Dh, the IDT's IRQ, the error code, the 286 frame, IF and the LDT,
  and for the translated mode a moved DS entry (32- and 16-bit), a moved
  code entry, PUSHFD's IOPL, single-step traps and a trap after a called-out
  MOV SS;
  `filetest` for the DOS calls; v86test's LGDT taken under HIMEM and
  refused under EMM386; Open Watcom's DOS/32A and PMODE/W under HIMEM
  alone (local only). `tools/tests/manual/dos_ref.py` runs them on the
  reference VM: it agrees but for unreal's INT 0Dh step, where QEMU's
  TCG checks no segment limit and raises no #GP.
- **Not built**: VCPI; privilege levels, gates and paging; translated
  segment loads and far transfers in the program's own protected mode.

## The Run with HIMEM only offer as built (2026-12-07)

Picked 2026-12-07: DETECT AND OFFER. A program that refuses EMM386
(Ultima VII, Serpent Isle, Comanche) quit with its own message under the
default memory manager, and the window said only "Ended, exit code 0".

- **What real systems do.** Windows' Program Compatibility Assistant
  watches a program fail in a known way and, after it exits, offers to
  run it again with the setting that helps; nothing changes unless the
  person says so. KDE puts such an offer in a KMessageWidget strip inside
  the window. NTVDM and DOSBox offer nothing. We follow the Assistant's
  shape in KDE's strip (`uui_infobar`); `docs/decisions/gui-w16.md` has
  the options turned down.
- **The signals** (`dos16_refused_emm()`): a process opens EMMXXXX0
  (INT 21h 3D00h), never calls INT 67h itself, and that same process ends
  normally (4Ch, not Ctrl+C) within `DOS16_REFUSE_MS` (5 emulated seconds)
  of its first open, whatever its exit code; or the program's LGDT, LIDT or
  MOV to CR0 was stopped under V86
  mode (cpu16's `pe_refused`), which also covers `noems`, where there is
  no EMMXXXX0 to open. It is judged by the PROCESS (its PSP, in
  `dos16_terminate()`), not the run: Ultima VII's `ULTIMA7.COM` ends 0
  after its `MAINMENU.EXE` quits 1. Reading CR0 or SMSW is no signal:
  PMODE/W reads CR0 and then runs on the DPMI host under every manager.
  Under `himem` neither can happen. **Windows' start-up broadcast**
  (INT 2Fh 1605h) for STANDARD mode (DX bit 0) sent in our EMM386's V86
  mode is a look too, of its own why: standard mode wants VCPI, which we
  lack. Enhanced mode's is answered since 2026-12-14 ("Windows 3.11's DOS
  prompt as built", below); before, WIN386.EXE printed "Cannot run Windows
  while the currently installed protected-mode software is running" and
  quit 255. `dos16_refused_emm()` answers the why (`DOS16_REFUSED_EMM`,
  `_PE`, `_WIN`).
- **The strip** (`dosapp16.c`): over the last screen's bottom two text
  rows while the program is ended, so the window keeps its size -- "It
  looked for EMM386 and quit. It may need HIMEM only." (for the LGDT
  stop, "It switches the processor itself and needs HIMEM only."), **Run
  with HIMEM only**, a **?** that opens "About HIMEM only" in plain words
  (a `uui_msgbox` with the same action) and an **x** that hides it until
  the next end. The action saves the program's `dos_manager=himem`
  through hlpbroker (the sandbox keeps w16 from its settings: a `HIMEM`
  line, since 2026-12-07 `SET dos_manager himem`) and runs it again at once; the bar then says "Running · HIMEM
  only from now on". `uui_infobar` gained the close and help buttons
  (`closable`, `help`; clicks 3 and 4) for it. Windows' refusal -- standard
  mode's since 2026-12-14, enhanced mode's broadcast being answered --
  reads "Windows' standard mode needs HIMEM only." (it wants VCPI, which
  our EMM386 lacks)
- **At a DOS prompt** (2026-12-13, picked over a restart that waits for
  you to type, and a message alone): the machine runs on after a
  refusal, so the thread hands each one over as it comes
  (`d->refusals`), with DOSKEY's newest line then (`d->refused_line`: the
  one typed, `WIN` or `WIN311` for a batch). The strip shows over the
  running prompt until the next line is typed (`d->typed`). Its action
  starts a new prompt under HIMEM only for this window -- not kept for
  later prompts, the bar saying "HIMEM only in this window" -- with
  MOUNT's drives and every drive's current folder as they were
  (`w16_dos_restart()`), and types the line again: `dos16_boot_shell()`'s
  prompt takes a first line, run as COMMAND /K would but shown after the
  prompt as if typed and kept in the history -- through the shell, not
  the keyboard, so no layout can change a `\`. A reboot after editing
  CONFIG.SYS, done for you.
- **The record**: the last-run file's `refused emm386` line
  (`dos16_last_lines()`), which Retro Launcher's panel shows under "What
  it used at its last run" as "Looked for EMM386 and quit -- may need
  HIMEM only" in the warning colour; the tile is unchanged.
- **Sample**: `noemm.com` (`samples/dos/noemm.asm`), which refuses as
  Ultima VII does and runs under HIMEM only; `noemm w` refuses as WIN386
  does, by the broadcast.
- **Tests**: `tools/w16/dos/emmref.asm` in `dos16_hostcheck.py` --
  offered for the refusal, a wrapper's child (the run ends 0) and the
  LGDT stop; not for a program that uses EMS, one that quits after 6
  seconds, or under NOEMS and HIMEM only; a positive control each for the
  open noted, INT 67h, the time window, the process and the LGDT stop.
  `emmref B` sends Windows' broadcast: refused under EMM386, not under
  HIMEM only, and at a prompt (`dos16_check run FOLDER "EMMREF B"`, the
  first line) its line kept for the offer; a positive control for the
  broadcast's look, the line kept and the first line shown. Locally,
  `wfw_real()` runs the real WIN under EMM386 and reads the refusal.
  `dos16_window_test.py`'s step 14 drives the strip in the window, and
  `himem_prompt` the prompt's: away at the next line, the new prompt's
  screen dot for dot, MOUNT's D: still there.
- **Not built**: Retro Launcher marking the tile (mockup L2, turned down
  for now); a hover state for the strip's ? and x.

## The menu bar and free resizing as built (2026-12-07)

The maintainer's picks, from PNG mockups over a real DOOM window: **M1**, a
menu bar (DOSBox-X's shape; rejected M2, items in Windows 3.1's control menu,
and M3, Boxer's status-bar flyout), and **R1**, any size with the picture
fitted (rejected R2, snapping to the scale's steps). Real systems:
Windows 3.1's DOS box had the control menu's Settings and Windows 95's a
toolbar with a font-size list -- its window took only the sizes a font
gave; DOSBox-X has a menu bar of every option; DOSBox Staging's window
resizes freely with the picture at its aspect, `integer_scaling` for whole
steps. SaunaOS follows DOSBox-X for where the settings are and Staging for
the resize.

- **The bar** is `uui_menubar` (a static tree, `item_flags` for the ticks
  and the greyed rows), a routed widget so a click that opens or shuts a
  menu never reaches the DOS mouse. **Program**: Run again, Lock mouse
  (Ctrl+F10), Close. **View**: Size (Like the desktop, 100%-300%), Screen
  effect (Off, the presets, and Custom only while the program has a look of
  its own, as w16.c's control menu does), Full screen (Alt+Enter), Full
  screen picture (Fit the screen, Whole steps). **Machine**: Speed (the
  launcher's names, applied between two emulated milliseconds), then "At
  the next run": Sound card, Memory, Memory manager -- the machine is made
  at a start, so these wait -- and Run again with these. **Help**: the
  window's keys. A submenu row shows its value before the arrow ("Speed
  Auto"): `uui_menubar` draws a submenu's `accel` now.
- **The mouse only, while a program runs**: Alt and F10 are the game's,
  as every key is. Once it has ended F10 opens the bar too. While a menu
  the mouse opened is up, the keys are the menu's, and a key whose press
  the menu took sends the program no release.
- **Run again while it runs** asks first (anything unsaved is lost), then
  stops the CPU thread and starts a fresh machine. An end the old thread
  posted carries its run number, so it cannot be taken for the new run's.
- **Kept per program** through hlpbroker, which now takes one `SET` line
  for a key and its word, for the keys a DOS window owns alone (`scale`,
  `dos_speed`, `dos_sound`, `dos_memory`, `dos_manager`, `dos_fullscreen`,
  `dos_fit`) -- one line shape instead of one per key; `FULLSCREEN` and
  `HIMEM` went. A DOS prompt's changes are its run's alone.
- **Free resizing**: the window is `UAPP_RESIZABLE` (its floor a 320x200
  picture under the bar's titles); `fit_view()` fits the box's shape --
  text's 720:400, VGA's 4:3, an SVGA mode's own -- into the room below the
  bar on black, `dos_fit=whole` honoured; at exactly the box's size the
  box is drawn as its scale asks. Until the person sizes it (a drag or
  Maximize: any proposal after the first timer tick other than the size
  it asked for) the window follows each mode's box; from then a mode keeps
  their size, and a Restore back to its own size gives it up again. THE
  DESKTOP'S REMEMBERED SIZE IS NOT THE PERSON'S: the WM proposes it at
  create, before the first tick, and it may be the last run's mode box --
  the window answers with its own size (a smaller one, the work area's
  fit, is taken); the scale is what a program keeps between runs. View > Size sets the scale and gives the window back to it,
  a maximized one restored first. 800x600 no longer fits whole on a
  720-line screen once the bar takes its row: it is shrunk, as any SVGA
  mode larger than the room.
- **Tests**: `dos16_window_test.py`'s last case and keys.com's F10 and
  Alt+X, each shown red by one broken build; `tools/hostchecks/uitest/menuvalue_uitest.c`
  for the submenu's value, with its control.

## Snapshots as built (2026-12-07)

The maintainer's picks, from PNG mockups over real DOOM frames: **C**, the
snapshots laid over the paused picture (rejected A, a menu of pictures, and
B, a window of cards); the **newest five, rolling**, per program; the
**whole machine** at once; the filmstrip a **shared widget**. Why this
shape: `docs/decisions/gui-w16.md`, "A DOS snapshot is the emulator's own
save state".

- **The engine** is `dossnap16.c` over `snap16.c`'s byte stream (which
  depends on nothing of w16's, so `lin16.c` and `dosfs16.c` -- shared with
  the Windows side -- bring nothing else with them). `dos16_save()`, between
  two milliseconds: struct dos16 whole with its pointers cleared; the CPU's
  hidden descriptors' bases as arena offsets and each segment register's
  cached descriptor as which one it is; the interrupt hook (a DPMI client's
  or none); the strings and lists; the descriptor table's used entries;
  then a section a subsystem: EMS (its frame copied back to its pages
  first), XMS, the DPMI client, the shells (batch files, FOR, the pipeline,
  INT 2Eh's), the drives and open files, the OPL3 (`uopl_save()`), the
  arena's extent list, video memory, and the arena's bytes -- DOS's
  megabyte and each used extent, a zero page a byte. `dos16_restore()`
  makes a fresh machine and reads them back in that order: the extent list
  before video memory (the top extent, made at the same place in a process
  that has none) and before the bytes. A damaged or foreign file leaves a
  stopped machine saying why, never half of one.
- **The file**: a header, a 320x240 thumbnail (an SVGA mode's own shape),
  the state deflated (`udeflate`, fast). DOOM's is about 2 MB, Keen 4's
  half a megabyte. `$XDG_DATA_HOME/win16/snapshots/<key>/<ms>.dsnap`.
- **The window** (`dosapp16.c`, `dossnapui16.c`): Ctrl+F5 or Snapshots >
  Take snapshot asks the CPU thread, which saves between milliseconds --
  with every key and button the machine was told is down let go in the
  saved machine and pressed again in the running one (Ctrl+F5's Ctrl
  reached the program before the F5, and a restored DOOM fired on) -- and
  hands the bytes to a worker that renders the thumbnail, writes and prunes
  -- the game does not wait for the disk -- and a toast says "Snapshot
  taken". Ctrl+F6 or Snapshots > Show snapshots pauses the thread and lays
  the overlay over the picture: the chosen one large with its time ("Today
  18:34", "7 minutes ago": `base/udate.h`), Go back to this moment (Enter),
  Delete (Del, asked first), Back to the program (Esc), and the five in
  `uui_thumbstrip` (captions and a 4:3 cell are new in it). Going back stops
  the thread, restores the machine, puts the window's own settings back over
  it and starts the thread again; a toast says "Back to Today 18:34".
  The thread's clock starts from the machine's own millisecond count, so
  a restored machine runs at once rather than waiting out its snapshot's
  age; one found ahead of the wall clock is re-based, as one behind is.
  Snapshots open after the program has ended too, to go back into it.
- **Tests**: `dos16_hostcheck.py`'s snapshot section -- `tools/w16/dos/snaptest.asm`
  (a file read and one written through handles, an EMS page, a VESA bank, the
  speaker and an OPL3 note across the snapshot) restored in a new process,
  over itself mid-run and over a later state of itself, compared with the whole run frame for
  frame, millisecond for millisecond and by a hash of the whole arena;
  `dpmitest` restored in protected mode -- with six controls, each red;
  `dos16_window_test.py`'s case 16 in the window, red with the restore
  skipped, and its case 17 -- the sample `ticks.com` restored 8 s in and
  read counting on with no input, red with the clock started at the wall
  clock, and its shift flags clear though Ctrl was held before the F5 (and
  still held in the running program after the take), red with the take's
  let-go removed; `tools/hostchecks/uitest/thumbstrip_caption_uitest.c` for the
  widget. `dos16_check run ... --save-at MS FILE`, `--restore FILE`,
  `--restore-at MS FILE` and `--digest` drive it by hand.

## The frame-rate readout as built (2026-12-08)

The maintainer's pick from PNG mockups over a DOOM window: **F3**, MSI Afterburner's / RivaTuner's on-screen
display -- the figure, a line, and a graph -- over the picture's top-left corner (rejected F1, the figure
alone as Steam's counter, and F2, a field in the status bar, gone in full screen). Switched by View >
Frame rate and **Ctrl+F11**, the window's key as Ctrl+F10 is (works in full screen too); kept for EVERY
program, not per program (`dos_fps` in win16.conf, written through hlpbroker's `DEFAULT`, which takes
that one key). A reusable toolkit piece, `ui/uui_fpsmeter.h`, which the SDL ports can use later.

- **What it counts**: a picture the program CHANGED, counted on the CPU thread where `--stats` counts
  it, under the window's lock -- not repaints of the window. The figure is the last two half seconds'
  pictures; the line under it is the emulated speed against the wall clock over the last half second and
  the slowest frame; the graph is 20 s of half-second samples, scaled to its highest.
- **Costs nothing off**: the window ticks it only while shown (twice a second, for a program that stops
  drawing to read 0).
- **Tests**: `dos16_window_test.py`'s `frame_rate` -- Ctrl+F11 draws it (corner pixels in no DOS colour,
  a far corner unchanged), `dos_fps=on` kept, typing raises the reported figure and idling brings it back
  to 0, Ctrl+F11 again takes it away (red with the readout undrawn); `fpsmeter_uitest.c` for the counting.

## The Drives menu and the keys sheet as built (2026-12-08)

The maintainer's picks, from PNG mockups over a real DOS prompt: **D1**, a Drives menu of its own with a
row a drive (rejected D2, discs under Machine, and D3, drive chips in the status bar), and **K1**, the
window's keys as keycaps grouped under headings (rejected K2, a plain table, and K3, an overlay over the
picture). Real systems: VirtualBox's Devices > Optical Drives (an image, Remove disk, the recent ones);
DOSBox-X's Drive menu (a row a letter, each with Change and Eject) and DOSBox's Ctrl+F4, which swaps to a
drive's next mounted image; GtkShortcutsWindow and Windows 11's shortcut sheets for the keys. SaunaOS
follows VirtualBox and DOSBox-X for the menu and DOSBox for the key, with one difference: the "next" disc
is the next image in the same FOLDER, by name, not a list given at mount -- a game's discs sit together
(WAR2_1.ISO, WAR2_2.ISO), and the folder is the list nobody has to write.

- **The menu**: the CD drive's row (`D:  DISC_ONE`, "CD" before its arrow, at `cd_letter`; with no `cd=`
  an empty drive is still offered) opens Change disc image... (`uui_filedialog`, its "Disc images" row
  probing each file with `uiso_is_image()`, starting in the disc's folder), Eject (greyed with none), and
  Recent -- a greyed heading and the last five images any DOS window used, the one in the drive ticked,
  newest first in w16's state folder (`recent-discs`; five is the menu's room). The floppy's row
  beside it, the same (below). Swap to the next disc, Ctrl+F4, greyed with no disc or no other image beside it -- and then
  Ctrl+F4 is the program's own key (Turbo Pascal's Evaluate), the window taking it only when it swaps. A
  folder the settings put at the CD's letter with no `cd=` is the program's drive: `D:  Folder`, greyed,
  never replaced.
- **Live, for this run**: a worker mounts the image (`uapp_run_then()`; the row reads "Changing the
  disc..." and greys meanwhile), then the CPU THREAD swaps `g_w16_prefs.drive[]`, `.label[]` and
  `cd_drives` between two milliseconds, as it serves a snapshot -- the thread reads those strings, so the
  window never writes them while it runs -- and the drive's current folder goes back to its root. A file
  the program had open on the old disc may fail later, as with a real disc swap. **Not kept in `cd=`**:
  hlpbroker's `SET` refuses drives and paths on purpose, so a taken-over w16 cannot rewrite where its
  drives point; `cd=` (Retro Launcher's panel) stays the disc the program starts with.
- **Mounting from inside the sandbox goes through hlpbroker.** Found by trying it (2026-12-08): from the
  sandboxed window `udrive_mount_image_wait()` failed twice over -- the client's liveness check reopens
  automountd's beacon BY NAME, which the unveil list does not hold (ENOSYS), and with that unveiled,
  automountd refused the asker (EPERM): it mounts an image for an UNSANDBOXED process only, since a
  mount made with its reach would let a sandboxed one read a file it cannot see. Opening the channel
  before the sandbox closes cannot help: the refusal is per request. So the window writes `DISC <path>`
  to hlpbroker, started before the sandbox closed and unsandboxed; it asks for a file that is a disc image
  to be mounted read-only -- what the File Manager offers the same person -- and the window reads where the
  image went from the mount table, waiting at most 20 s, or at once for hlpbroker's own refusal (`DISC` and
  the errno on its answers). **NEVER UNMOUNTED by the window**: another window may have picked up the same
  mount, and unmounting on a swap raced the CPU thread's last reads of the old disc; an image stays
  mounted as one the File Manager mounted does, and `eject` takes it away.
- **Only an image OLDER than the window** (the maintainer's pick, 2026-12-08). automountd's refusal of
  sandboxed askers is about reach, which w16 does not gain (it reads all of `/` already); what hlpbroker
  adds is the kernel's ISO 9660 reader parsing an image a TAKEN-OVER w16 wrote, with nobody choosing it.
  So hlpbroker refuses (EPERM) a file whose `created` -- which `utime()` cannot set -- or `modified` is
  not older than its own start. A real ISO is old; a crafted one is new. It still lets through a program
  that rewrites an OLD file and sets its time back; the full answer is a chooser outside the sandbox
  (Flatpak's portal shape), on the roadmap. Rejected: keeping it as built (the File Manager's reach), and
  waiting for the portal before shipping disc changes.
- **Eject**: the letter stays a CD-ROM drive (MSCDEX still lists it) whose root is `W16_NO_DISC`
  (`dosfs16.h`): a program's call on it raises INT 24h as MS-DOS 4.0's HardErr did (`dos16.c`'s
  `critical()`: AH 1Ch, a directory read with Retry and Fail allowed; DI 02h, not ready) -- unhooked,
  COMMAND.COM's `Not ready reading drive D` / `Abort, Retry, Fail?` on the console, so Drives > Change
  disc, then R, goes on with the new disc; F answers the call's error as DOS's table maps it (05h an
  open, 12h a find, 59h 83), A ends the program as a critical error. The shell's own DIR, TYPE, VOL and
  a change to the drive say `Not ready reading drive D` without the question. An empty A: is still no
  drive at all, so it never asks.
- **The keys sheet** is `uui_shortcuts` (`ui/uui_shortcuts.h`): a table of groups of {keys, text},
  measured from the font, the caps in the control and outline colours, selectable by row (drag, Ctrl+A,
  Ctrl+C, a right-click Copy and Select All; a row is the unit -- part of a key's name is no use alone),
  shown by `uui_shortcuts_open()` in a modal window of its own with the note under a rule and Close, the
  default button.
- **The sample discs**: `disc1.iso` and `disc2.iso` in `/usr/share/w16/dos/`, assembled by nasm from
  `samples/dos/discimg.inc` (a `;dos: iso` source), each a README.TXT saying which disc it is -- no host
  ISO tool needed to build the image, and something to try the menu on.
- **Tests**: `dos16_window_test.py`'s `drives_keys` -- the DOS prompt with `cd=disc1.iso`: `type
  d:\readme.txt` reads disc one, Drives lists D: and an empty A:, Ctrl+F4 swaps to disc two and the same
  command reads it, Eject leaves "Not ready reading drive D", the Recent file, and the keys sheet's caps
  drawn with the window's menu bar unchanged and Enter closing it -- red with the CPU thread's swap
  skipped and with the caps undrawn; an image written after the window started, picked from Recent,
  refused at once -- red with the rule off; `tools/hostchecks/uitest/shortcuts_uitest.c` for the widget's
  layout, colours, measures and selection, with its control.


## The floppy drive A: as built (2026-12-08)

Picks (all Recommended): the kernel's FAT driver learns FAT12/16 (a whole in-memory FAT, the fixed
root as a pseudo cluster, a backend named `fat`); an image file reaches it through a LOOP DEVICE
(`kernel/fs/loop.c`); floppies are read-write; INT 13h reads the image's sectors; Ctrl+F4 changes the
floppy first. Then two re-picks once the code showed the plan's premises false: FAT cannot drop its
lock around a read as iso9660 does, so the loop device holds the image in MEMORY and writes behind
(Linux's buffered loop); and a DOS window's sandbox is locked before any floppy is chosen, so its
floppies mount in a folder of its own, `/media/w16-<pid>/`, unveiled read-write before the lock
(`docs/decisions/storage.md` has all three arguments).

- **The menu**: `A:  DISK_ONE` (its label: the root's volume entry, else the boot sector's;
  `ufatimg_label()`), "Floppy" beside its arrow, `A:  Empty` before one goes in; Change floppy
  image... ("Floppy images", told by `ufatimg_is_image()`), Eject, Recent (`recent-floppies`). One
  `struct drv` per drive in `dosapp16.c` -- the CD's and the floppy's -- and the few functions that
  differ by kind switch on it.
- **The mount**: `FLOPPY` and the path to `hlpbroker`, by the CD's rules (an image newer than the
  broker refused), which asks automountd to mount it at `/media/w16-<pid>/<n>`
  (`UDRIVE_MOUNT_IMAGE_AT`), WRITABLE when the asking user may write the file -- automountd is root,
  so it checks the asker's user against the file's owner and mode. The broker unmounts every one when
  the window ends (its pipe closes), which lands their last writes in the files and removes the folder.
  The `floppy` setting is the start floppy, mounted the same way before the window opens.
- **The machine**: drive A: is `g_w16_floppy` (a mount point, `W16_NO_DISC` once ejected, "" before
  any floppy: no A:), swapped by the CPU thread between milliseconds as the CD is. A: is removable to
  IOCTL 4408h (one answer for DOS and Windows programs, `w16_dos_fixed()`) and to `GetDriveType`; the
  BIOS's equipment word gains its floppy bit when one goes in; INT 1Eh points at a 1.44 MB drive's
  parameter table. **INT 13h for DL=0** (`bios16.c`'s `floppy13()`): reset, status, 02h read from the
  IMAGE FILE by cylinder, head and sector, 04h verify, 08h's parameters (the BPB's geometry, else the
  standard floppy of its size), 15h's type, 16h's change line; 03h and 05h refused write-protected.
  The file is the loop device's, written behind, so a sector just written through DOS's FAT may read
  older for up to a quarter of a second.
- **Tests**: `fat_small_test.c` (KTESTs on a built 1.44 MB FAT12 and a FAT16 volume, chains decoded
  from the image's own bytes), `loopmount_test` (a floppy mounted, written, unmounted and judged by
  `ufatimg`), `dos16_hostcheck`'s `int13test` with two controls, and `dos16_window_test`'s
  `drives_floppy` (read, COPY to A:, Ctrl+F4, the folder gone at close and the copy in the file --
  red with the folder unveiled read-only).

## The processor, and Jazz Jackrabbit, as built (2026-12-09)

Game sweep 2's Jazz Jackrabbit (Borland Pascal under RTM, mode X) needed
three things; real MS-DOS 6.22 on QEMU (the 3.11 reference VM's disk, a
copy, `-icount shift=5` -- at TCG's full speed Turbo Pascal's CRT ends
with Runtime error 200) was the oracle for each picture.

- **The processor is a setting** (`dos_cpu`, the maintainer's P1 from the
  mockups: a Processor row under Speed in Retro Launcher's DOS panel, and
  `[386 | 486]` on Options > MS-DOS; DOSBox's `cputype` beside its cycles,
  not 86Box's model-and-speed in one). A 486 by default: DPMI's 0400h and
  2Fh 1687h say 4 (they said 3 in all three places, `dpmi16.c`'s too,
  though GetWinFlags said 486), and EFLAGS' AC bit holds through
  PUSHFD/POPFD in the interpreter and the JIT (`cpu16`'s `ac`, never
  checked: CR0.AM is clear). A 386 says 3, keeps AC clear and stops at
  BSWAP, CMPXCHG, XADD and INVLPG with the instruction named, as a real
  386 raises #UD. No CPUID either way. Jazz saves RTM's view of the
  processor (System's `Test8086`, from 0400h's CL and GetWinFlags'
  `WF_CPU486`) in CONFIG.000 and opens Gameplay Options when it differs;
  eXoDOS's copy was saved under DOSBox's 486.
- **INT 10h's buffer calls from 16-bit protected mode** (10h's palette,
  13h's string) are answered there while nothing hooked real mode's
  vector, as DOSX translated them (`pm_video()`, beside `pm_mouse()`):
  reflected, ES was real mode's stack segment and 1012h loaded the DAC
  from it -- Jazz's menu in noise.
- **A file read into the planar window from protected mode reaches the
  planes.** Jazz reads its sprites with INT 21h 3Fh straight into A000h,
  a plane at a time; `file_call()`'s copy through the card took the
  address as DS * 16, true in real mode only, so every sprite stayed in
  the arena behind the window and drew black.
- **Not in the DOS window's Machine menu** (decided, not asked: the
  mockups showed only the panel row), though Sound card, Memory and Memory
  manager are there; hlpbroker's `SET` list would need `dos_cpu` too. A
  snapshot restores the processor it was taken with, as it restores its
  sound card, and the CPU struct's new fields made every earlier snapshot
  unreadable.
- **Smoothness, from the maintainer's play-test on the ASUS** (same day):
  the scroll's start and panning taken once a frame and a picture in the
  retrace showing the frame before (`docs/decisions/gui-w16.md`, "The
  VGA's display start and panning are taken once a frame"); max speed's
  pacing slow up and quick down, and the machine run 40 ms ahead of the
  wall clock for its sound (the same file's "A DOS program at full speed
  is paced on a window"); the status bar's `Speed N%`; and `--stats`'
  pacing and run-time lines, which found the intro's 20-100 ms
  milliseconds. Jazz's occasional demo frame with no sprites is its own:
  real MS-DOS on QEMU shows it too.
- **Tests**: `tools/w16/dos/cputest.asm` as a 486 and a 386, translated
  and interpreted (1687h's processor, AC asked 100 times so the JIT
  translates the probe, the 486's instructions or the named stop);
  `pmdos.asm`'s 0400h, 1012h/1017h with ES a selector and a read into a
  mode X plane; `latchtest.asm` (the start written in the picture,
  inside the next retrace and after it; the panning in a retrace and
  after it); `dos16_window_test`'s status-bar speed; a control for each.

## The CD-ROM drive as built (2026-12-09): MSCDEX, .cue sheets and CD audio

Sweep 2's last game, Warcraft II (DOS/4GW, two discs kept as `.cue` +
`.img`, MODE1/2352 data and 15-16 audio tracks in one file), needed the
drive as a real one is driven, not only its files.

- **What real systems do.** Linux's isofs and Windows' cdfs read cooked
  2048-byte images only; a `.cue`/`.bin` needs bchunk's conversion or a
  virtual SCSI drive whose daemon parses the sheet (CDemu, WinCDEmu,
  Daemon Tools). DOSBox's IMGMOUNT parses the sheet and serves sectors and
  music itself, the music by the host's clock. NTVDM had MSCDEX's calls
  for a real drive and no image at all.
- **The data track** (the maintainer's pick, the recommended one): the
  KERNEL's iso9660 tells a raw image by its first sector's sync bytes and
  mode -- and no descriptor where a cooked one has it -- and reads every
  logical block through the 2352-byte stride (user data at 16 for MODE1,
  24 for MODE2 form 1). The `.cue` is RING 3's: `base/ucue.h` parses it,
  `ucue_data_file()` turns a sheet into its data track's file for
  `uiso`, `udrive` (automountd), hlpbroker's age check and the File
  Manager's Open. Rejected: the kernel parsing the sheet (ring-0 text on
  untrusted input, which Linux avoids) and w16 reading the image itself
  (DOSBox's shape: a second ISO reader, and the File Manager gets nothing).
  `docs/decisions/storage.md` keeps the why ("A raw CD image is told by
  its sync bytes in the kernel").
- **MSCDEX 2.21 on the DOS side** (`cdrom16.c`, INT 2Fh 15xxh from
  `dosdpmi16_int2f()`): 1500h-150Dh -- the drives, the device header
  (MSCD001, in DOS's data at `DOS16_MSCD_OFF`), the PVD's copyright,
  abstract and bibliography names, 1505h's volume descriptors, 1508h's
  sector reads -- and 1510h's device requests: IOCTL input (the header,
  the head, the audio channels, status, sector size, volume size, media
  changed, the disc's and each track's addresses, the Q channel, the
  audio status), IOCTL output (eject, lock, reset, the channels, close),
  READ LONG cooked or raw, SEEK, PLAY AUDIO, STOP AUDIO (a pause, then a
  stop) and RESUME. A control block is taken at the size its code needs,
  not the transfer's length: Warcraft II's disc-information request is
  shorter than the block. 150Fh and a driver called through the header's
  own entry points are not built (the roadmap). A DPMI client reaches
  1510h through 0300h, as on DOS/4GW.
- **The disc is laid out as segments** -- runs of disc sectors, each a
  stretch of one file from a frame on, or silence for a `PREGAP` no file
  holds; a track is where its INDEX 01 lands. In one BINARY file the
  frames before a track's INDEX 00 take the previous track's sector size
  (cdrdao's rule). An `.iso` or a raw image alone is one data track; a
  folder one with no sectors to read raw and no music.
- **A CD-ROM drive takes no writes** (2026-12-11, the maintainer's pick
  after Tomb Raider): create, open to write, delete, rename, a folder
  made or removed, attributes set -- 3Ch/3Dh/5Bh/6Ch, 41h, 56h, 39h/3Ah,
  4301h, the FCBs' 16h/13h/17h and the prompt's DEL, RD, MD, COPY, REN
  and `>` -- answer access denied (05h), as MSCDEX's redirector and
  DOSBox's CD drive (`cdromDrive`) do, WHATEVER BACKS IT: an image
  mounts read-only anyway, a `cd=` folder would not, and Tomb Raider
  takes a drive that lets it create a file for a hard disk. One
  predicate the program provides, `w16_drive_is_cd()` (the app's
  `cd_drives`; the host check's `--cd`), asked in `dosfs16.c` where a
  path is resolved for creating and where a file opens to write, and at
  the delete, rename and FCB calls; an empty drive's NOT READY comes
  first. `tools/w16/dos/cdro.asm`, with four controls.
- **CD audio** (the maintainer's "all, OGG included"): BINARY and
  MOTOROLA tracks read raw; WAVE, FLAC, MP3 and Ogg Vorbis through
  `media/usnd.h`, set to 44.1 kHz and seeked by sample -- Ogg is
  `usnd_ogg.c` over a vendored stb_vorbis (`userland/third_party/stbvorbis/`).
  The music is mixed into `audio16.c`'s frames by EMULATED time like the
  Sound Blaster's, 44.1 kHz into 48 by linear interpolation, at the
  CT1745's CD level (registers 36h/37h, reset to full as DOSBox's are)
  times the master on an SB16 or SB Pro 2, at full on a card with no
  mixer; IOCTL output 3's channel volumes first. A snapshot keeps where
  the music is (`CDRM`); the disc is the window's, as its drives are.
- **Retro Launcher** (the maintainer's C2 from the mockups): the DOS panel
  takes the Windows panel's Its CD and As drive rows, and under Its CD a
  dim line of what the disc holds -- its label and a sheet's audio
  tracks, `WARCRAFT2 · 16 audio tracks`. The Drives menu and the
  choosers list a `.cue` (small as it is) and not the data file beside it
  of the same name; Ctrl+F4 steps from sheet to sheet. The last-run
  record says `used cd`, the panel "CD audio".
- **Warcraft II** (eXoDOS, local only): from `WC2TOD.cue` its intro plays
  off D:, the menu, the campaign screen's music (track 7) and the first
  mission's (tracks 2-6) -- the output correlating 0.99999 with the
  image's own samples at the game's chosen volume.
- **Tests**: `tools/w16/dos/cdtest.asm` against made discs in
  `dos16_hostcheck` -- an `.iso`, one BINARY file with a PREGAP, and a
  file a track as WAVE, FLAC, Ogg and MP3: MSCDEX's answers, the label
  through READ LONG and 1505h, the music's pitch (441 Hz), pause, resume,
  stop, and a snapshot restored mid-track sample for sample, with four
  controls; `tools/hostchecks/ucue_hostcheck.py` (sheets as written and
  refused, raw MODE1/MODE2 to `uiso`, 3,000 mutated sheets under ASan);
  the `iso9660` KTEST's raw images; `dos16_window_test`'s `cd_music`
  (cdplay.com with the sample music CD). The samples: `cdplay.com` and
  `musicdisc.cue` (`musicdisc.iso`, a WAVE tone and the first-boot MP3).

## The music disk sweep (2026-12-10)

Six of Pouët's best-rated DOS music disks, one per sound path, driven
headless (`dos16_check run ... --keys --wav --ppm`) and timed on the
ASUS with `w16 --stats`, local-only fixtures like the games': Future
Crew's Journey 1 and Chaotic Mind (Scream Tracker 3 modules on the
SB16, 640x480 in 16 colours), Pulse's Ambrozia (MIDAS 0.7, XM modules,
VESA 640x480 with a linear frame buffer), Five Musicians' Progression
(mode X 360x480), Sanxion's AdLib music disk #2 (the OPL) and Shiru's
System Beeps (the PC speaker, text mode). All six play as they are --
nothing in w16 needed changing for them:

- **MIDAS's setup** offers the SB16 it found through BLASTER as the
  default; Enter through its six questions plays. **System Beeps**
  plays a short jingle, then waits for Enter.
- **On the ASUS**: Journey 1, Chaotic Mind, Sanxion and Progression all
  at 100% of real time (MDP 43% idle, Sanxion 85%, Progression 13% --
  protected mode, 25 MIPS). Ambrozia and System Beeps wait for keys at
  their first screen, which remote input cannot give a DOS window.
- **Found on the way**: Jazz Jackrabbit's HELPME showed every help file
  and wrote its prompt over the menu -- find-first answered the volume
  label for ANY attribute with 08h in it; MS-DOS 3+ answers it alone
  only for 08h exactly (`dosfs16.c`, filetest's case).

## The application sweep as built (2026-12-10)

Six DOS applications, local-only fixtures from their free releases
(`~/CodingProjects/saunaos-other/dosapps/`), each driven headless through a real task
(`dos16_check run ... --keys --probe --ppm --wav`): DJGPP's GCC 10.3 with
RHIDE 1.5, Turbo Pascal 5.5, Microsoft Word 5.5, Dos Navigator OSP 6.40
(Borland Pascal 7's RTM) and Impulse Tracker 2.14. GrafX2's DOS 96.5% was
not found on its project's hosts, so not run. What each needed:

- **DPMI clients nest** (the maintainer's pick, Windows' DOS box and NTVDM's
  shape): gcc runs cc1, as and ld, each a DPMI client of its own, and RHIDE
  runs gcc -- three deep. A client started by a running one is pushed over
  it in `dosdpmi16.c`: its own vectors, exception handlers, callbacks,
  memory and frames, the descriptor table shared and put back at its end
  from the copy taken at its mode switch, which frees exactly its
  selectors; the parent's 1Ch/23h/24h routes come off the vectors while it
  runs and go back after. The same program switching twice, and any switch
  while a resident client (RTM) holds the host, are still refused; a nested
  client ending with 31h ends as with 4Ch. A callback slot is one client's
  in the whole chain, and a parent's callback reached while the child runs
  (a mouse handler) runs AS THE PARENT: its vectors, routes, host selector
  and 0040h are current until the callback returns, then the child's again
  (the sweep's leftovers, below). Not picked: a separate table per
  client -- no real host hides the parent's selectors.
- **DOS calls** (`dos16.c`, `dosfs16.c`): 71h and 73h (Windows 95's long
  names and FAT32) answer AX 7100h/7300h with carry, as MS-DOS 7 without
  them did; 5Bh creates only a new file and 6Ch opens, replaces or creates
  as DX says; 5Ah makes a unique file as MS-DOS 4.0's `$CreateTempFile`
  did -- a `\` added unless the folder ends in one, the clock's CX:DX as
  8 hex digits, the next number while a name is taken (DOS/4GW
  Professional's swap file, Descent II's software build); 68h and 6Ah commit a handle; 1Bh and 1Ch give 36h's disk and a
  media byte (F8h, in DOS's data); 64h (OS/2's "am I in a DOS box",
  CX 636Ch) changes nothing, as plain DOS. A path at DS:DX takes `/` as
  `\`. A successful find answers AX 0 and a folder's size 0. A name whose
  base is a device -- `C:NUL`, `\TMP\NUL.TXT`, COM1-4, LPT1-3, CLOCK$ --
  opens the device, as DOS found its devices before any directory (the TP
  installer's `C:nul` made a host file the next copy then choked on).
- **A find resumes even after the program rewrote the name**: Borland
  Pascal's Dos unit turns the DTA's ASCIIZ name into a Pascal string in
  place, and resuming after that name looped on `.` forever (Dos
  Navigator). Byte 16 now keeps a sum of the name written: a find resumes
  after the name if it still matches (as written, or as BP's string), else
  from the list position, as DOS itself resumed from the reserved bytes.
- **The BIOS**: the 8x8 font's first 128 glyphs at F000:FA6E, the IBM ROM's
  address -- Borland's Graph unit draws its digits and punctuation from
  there (BGIDEMO's numbers were blank); INT 17h returns at once with no
  port, as the AT's BIOS did (Word asks the printer's status at start).
- **Text mode's fonts are plane 2's** (the maintainer's pick, the VGA's and
  DOSBox's shape): a text mode set loads the ROM font into map 0; INT 10h
  1100h-1104h load a program's or a ROM font into a map, 1110h-1114h also
  make the cells that high (1112h: 80x50 in the same 400 lines), 1103h picks
  maps A and B; a program reaching plane 2 itself (map mask 04h, odd/even
  off, A000 mapped -- Impulse Tracker) writes through the planar window.
  The picture follows the CRTC's cell height and the sequencer's 8-dot
  cells, which repeat every cell's eighth dot into the ninth so character
  graphics join in the same 720x400 box; attribute bit 3 picks map A.
  `fonttest.asm` covers 80x50, both ways of loading and the 512-character
  maps.
- **On the ASUS** (bcbeb94fe, the apps under `/home/user/DOS` with
  `drive_c` set to it): a batch file building hello.c with gcc ran
  gcc, cc1, as and ld to the program's "exit code 7" in 8.47 s (10.9
  MIPS); RHIDE, Turbo Pascal's IDE and BGI demo, Word, Dos Navigator and
  Impulse Tracker each drew its first screen as headless, at 99-100% of
  real time. A batch named like the program it runs (GCC.BAT calling
  gcc from its own folder) runs itself forever, as on DOS -- the folder
  is searched before PATH, a .BAT after .COM and .EXE.
- **The leftovers, done the same evening**: a find returns a folder's
  names in ITS OWN order (the host's readdir: a FAT image's slots, TFS3's
  entries, btrfs's creation order), "." and ".." first, as DOS read a FAT
  directory -- TP 5.5's INSTALL tells its disk from the first name, and
  sorted it found BGI.ARC (disk 2) and unpacked before it had copied
  UNPACK.COM. It resumes after the name it last gave where that still
  stands, else at the place it left (the name deleted). INT 21h 01h's echo,
  02h, 06h and 09h now write to standard output, as on DOS 2+: INSTALL
  quietens UNPACK with handle 1 on NUL, and its lines had been drawn over
  the dialog. A parent's callback runs as the parent (above), and a
  snapshot saves the whole chain of clients, each nested one with its copy
  of the table, and which of them is current.

## Retro Launcher's categories as built (2026-12-10)

The sidebar groups folders into categories the user makes (the maintainer's
C1; why, `docs/decisions/gui-w16.md`). Each folder is in one category or
none; in each section a category's row stands where its first folder would,
its folders under it in the list's order, and choosing it lists every
folder in it. **Folder > Category** (and a folder's right-click menu) puts a
folder in No category, an existing one or a New category...; Rename on a
category's row renames it; Move up and Move down step within the category.
A category closes with its arrow or Left and stays closed between runs. A
program whose file name another folder's program shares is shown by its
folder's name, and **Program > Rename...** gives any program its own.
**Dragging** (picked 2026-12-10, Explorer's navigation pane): a folder's
row dragged into a gap goes there -- among a category's folders is in it,
among the top-level rows in none -- or, dropped onto a category's row (a
closed one stays closed), into it at its end; a category's row moves its
folders as one block, between top-level rows only. The gap under an open
category's last folder is in that category (the gap carries no depth, as
Explorer's pointer position gives it): a folder goes top-level after it
with the category closed. uui_tree gained
`uui_tree_set_row_drop()` for the onto-a-row half: a row's edges are a
gap, its middle the row. `retro_category_test.py` covers all of it.

**Sub-categories** (2026-12-11, why in `docs/decisions/gui-w16.md`):
`folderN_cat` holds a PATH, `Games/Shooters`; a flat name is a top-level
category, so nothing migrates. The model is `retrolauncher/cats.c`: a table
of every category in order of first appearance (folder order, then the
empty ones), each after its parent, a row's id `CAT_ID0` + its index there
-- rebuilt with the sidebar, and a chosen category held across a rebuild
by its path. A category exists while a folder is in or below it, or as an
EMPTY one New sub-category... made, kept as `empty=` in
`retrolauncher.conf` until something is in or under it; it shows as a
closed row after its parent's last child, in each section its parent is
in. A folder's row is at its path's depth, a category's at its parent's
+ 1; under a category its folders and sub-categories come in order of
first appearance. Choosing one lists every folder in it or below it;
`closed=` keys by the full path, and closing a parent hides everything
below it. Rename renames the last segment and re-prefixes every folder,
empty and closed entry below; Move to (Top level, every category, itself
and its descendants greyed) and a category dropped ONTO another re-prefix
the subtree and put its folders at the end of the target's block. A gap
is depth-aware: under a row deeper than the one below the gap it is the
end of that row's category (the innermost open one), otherwise just
before the lower row in its category -- so a category may go inside
another through a gap as well, never into itself or below itself. The
Category and Move to menus are nested submenus, KDE's Copy To/Move To
shape (a branch's own entry first, then a line, then its children); the
in-app menu opens five levels, so where none is left a category's
descendants are listed flat by their path from there.

## Game sweep 3 (2026-12-11)

Six games picked for their engines' spread, cheapest first, each
driven headless to playing (`dos16_check run ... --keys --every --ppm
--wav`), then run on the ASUS: Pinball Fantasies (real mode, VGA
register tricks), Space Quest IV (Sierra SCI), X-COM, Dark Forces
(DOS/4GW), Command & Conquer (VESA) and Tomb Raider Gold (CD).
Local-only fixtures from eXoDOS, as sweeps 1 and 2.

- **Pinball Fantasies: a parent's registers after EXEC.** Each table
  (`TABLE1.PRG`) EXECs its sound driver (`SB16.SDR`), which stays
  resident (31h), then opens its music through DS as it stood before the
  EXEC -- which a child's end had left as the driver's, so "Can't find
  TABLE1.MOD". A child's end now pops the registers DOS's entry kept
  (EXEC, above). The menu's 640x240 16-colour mode, the tables' 320x350
  scrolling playfield and dot-matrix display, the flippers (Shift, Alt,
  Ctrl), the spring (Down arrow) and the SB16 music needed nothing.
- **Space Quest IV (the CD version, SCI1.1): DOS's time of day.** Its
  scripts time their waits by 2Ch, called hundreds of times a minute
  while the Wait cursor showed -- which answered the host's clock to the
  whole second, so headless the title sat still
  and the first street kept the Wait cursor for a minute. 2Ch now counts
  the BIOS's ticks (above). The narrator's speech streams from
  `D:\RESOURCE.AUD` through AUDBLAST.DRV's SB16 DMA, ADL.DRV plays the
  music, the icon bar and walking take the mouse (INT 33h's 0Ch
  handler; the arrow keys move the pointer, as SCI1.1 does), and F5/F7
  save and restore. Headless, D:'s files come from `--d` (the disc's
  files extracted); `--cd` alone gives MSCDEX, not a folder. On the
  ASUS (8a7fd9faa, `drive_c` the game's folder, `cd=` its .iso), left
  alone it plays its attract intro at 99-100% of real time, 86% idle
  (30 MIPS over its own time).
- **X-COM: UFO Defense (DOS/4GW, the eXoDOS copy's `RUNXCOM.BAT`):
  INT 27h.** The batch starts `SOUND\SNDSTART.EXE`, which leaves the
  game's INT 66h sound driver resident through INT 27h -- unhandled, so
  the window stopped at the batch's first program. INT 27h is now MS-DOS
  4.0's `Stay_resident`: 31h with code 0 and DX's bytes rounded up to
  paragraphs, through INT 21h's entry (`bios16.c`). The intro, Geoscape
  (a base placed on the globe, an interception, a landed UFO reached by
  the Skyranger), the hand-over through the batch's XcomUtil steps to
  `TACTICAL.EXE`, a turn each side, and a battlescape save loaded from a
  fresh Geoscape needed nothing else; its effects and music come through
  the driver's DPMI 0300h calls. The menus play no music: Geoscape opens
  no music bank until the globe.
- **Star Wars: Dark Forces (DOS/4GW, the CD version 1.0): nothing.**
  The intro and crawl, iMUSE's music and effects through SB16.WDR and
  FM4.MDR, the agent menu, a briefing, Secret Base (walking, the
  blaster, Imperial officers), the agent kept in `DARKPILO.CFG` across
  runs and the quit to DOS needed no change. It must start in its own
  folder (`C:\DARK`, as eXoDOS mounts it): the game finds that folder
  with a 4Eh on `C:` and, from the root, finds none and reads
  everything -- `IMUSE.INI`, which there sets no card, included -- from
  the CD's `D:\DARK`. Its pointer is its own, moved by 0Bh's mickeys,
  so it drifts from the desktop's in Seamless; its Mouse setting is
  Locked. On the ASUS (d5d7cbdc0, `drive_c` the game's folder, `cd=`
  its .cue) the intro and crawl run at 100% of real time, 12% idle (105
  MIPS, 92% translated).
- **Command & Conquer (DOS/4GW, the GDI disc, 1.22): nothing.** The
  Westwood and Virgin logos, the intro and the side chosen (VQA video
  with sound), the GDI briefing and landing movies, the first mission
  (a box drawn round a squad, a move order, the hovercraft's
  reinforcements, a unit's tooltip) and a save from Options loaded from
  a fresh title menu needed no change. It asks for its disc by D:'s
  LABEL (4Eh with attribute 08h on `D:*.*`, wanting `GDI`), which the
  app gives as the disc's mount folder's name; `dos16_check --d DIR`
  now labels D: by DIR's name the same way (it was `TESTDISK` for
  every drive), so headless the disc's files go in a folder called
  `GDI`. Its pointer is the driver's, so Seamless suits it. On the
  ASUS (`drive_c` the game's folder, `cd=` CD-1's .iso) the logos,
  intro and menu run at 100% of real time, 12% idle (180 MIPS, 98%
  translated).
- **Tomb Raider Gold (DOS/4GW, `TOMBRAID\TOMB.EXE`): nothing.** The
  Eidos and Core logos and the intro movies in VESA 640x480 at 15 bits,
  the title's passport ring, its 3D demo, a new game (the Peru movie,
  then the Caves: walking, a jump, the pistols), a save from the
  inventory's passport and its load from a fresh title needed no change;
  the title's theme is the disc's track 2, played through MSCDEX. It
  finds its disc by `D:\DATA\TITLE.PHD`, then CREATES a file there and
  takes a drive that lets it for a hard disk ("Please insert the
  TombRaider CD"): an image mounts read-only, but a `cd=` folder did
  not, so w16's CD-ROM drive now refuses every write (above). In a level the
  game reads the keys' state once a frame, so a script holds a key
  (`{dN}{w200}{uN}`) rather than typing it. On the ASUS (`drive_c` the
  game's folder, `cd=` its .cue) the movies and title run at 100% of
  real time, and so does its 3D demo: 70 s of it took 59.5 s to run (30
  pictures a second, ~350 MIPS, 98% translated).

## The 3D card, and a machine with no DPMI host (2026-12-11)

A 3dfx Voodoo Graphics on a PCI bus, for DOS Glide games, is its own
plan: `docs/design/voodoo-design.md`, stage 1 built the same day. What
it added to the machine here:

- **A fourth memory manager, `nodpmi`** ("HIMEM, no DPMI host"): HIMEM's
  real mode with INT 2Fh 1687h unanswered, as real DOS had no DPMI host,
  so DOS/4GW switches by itself at ring 0 -- the only way 3dfx's
  `glide2x.ovl`, a DOS/4G DLL, loads (its Watcom start-up refuses a
  ring-3 extender). Comanche's NovaLogic extender wants the host under
  HIMEM, so `himem` keeps it.
- **A PCI bus** (`pci16.c`): mechanism 1 at CF8h-CFFh and INT 1Ah's
  B1h, a 440FX host bridge, and the card when `dos_3d=voodoo`.
- **`cpu16`'s second device window**, the card's 16 MB, and the
  windows' callbacks given each access's width.
- **The x87's memory operand through its register's descriptor**
  (`cpu16_ptr_sreg()`): it had been made again from the selector's
  value, which in unreal mode is a 64 KiB paragraph -- so an FSTP past
  64 KiB through an unreal FS stopped the program -- and in a raw-switch
  program's protected mode its GDT entry as it is now, not as loaded.

## Windows 3.11's own enhanced mode: the plan, and stage 1 as built (2026-12-12)

Asked 2026-12-12: run a real Windows 3.11 from the DOS layer, keeping
w16 as the way Windows programs run as SaunaOS windows. Picked: the
plan below and stage 1 this session -- once in "Not planned" below.

- **What real systems do.** DOSBox and DOSBox-X run Windows 3.1 and for
  Workgroups 3.11 in 386 enhanced mode over their own INT 21h, as ours
  is: their CPU is a whole 386 -- rings, paging, V86 mode, the TSS --
  and an emulated DOS is enough for WIN386's DOSMGR. 86Box and PCem
  emulate the PC and boot real MS-DOS. NTVDM never ran Windows 3.x: it
  ran Win16 programs through WOW, w16's shape. We follow DOSBox: Windows
  in a DOS window, beside w16, as DOSBox-X users run both.
- **Enhanced mode, not standard.** The local install set is Windows for
  Workgroups 3.11, which has no `KRNL286.EXE` and no standard mode, so
  the cheap route through DOSX -- which the raw switch nearly covers --
  is closed; it is `WIN386.EXE`, a ring-0 V86 monitor with paging.
- **The stages.** (1) Rings and V86 mode: CPL 0 to 3, call gates, the
  TSS's stacks, RETF and IRET outward, V86 mode with its IOPL-sensitive
  instructions and I/O bitmap -- built, below. (2) Built (below, "Stage 2
  as built"): paging in the
  interpreter -- a soft TLB, #PF and CR2, INVLPG, the JIT off while PG
  is set -- with DOS's buffers reached through the page tables, and
  CONFIG.SYS's `DEVICE=` for drivers: the real `EMM386.EXE` running a
  DOS game is the milestone, since EMM386 always pages and is a device
  driver. (3) Built (below, "Stage 3 as built"): `WIN.COM` to
  `WIN386.EXE` to Program Manager -- the DOS internals DOSMGR reads
  (its INT 2Fh 1607h callouts, the list of lists, the SFT, the CDS), the
  C side through the page tables, the VGA's registers as trapped OUTs. (4) Built (below, "Stage 4
  as built: the JIT under paging"): the JIT under paging (QEMU's softmmu TLB) and in V86 mode and
  the outer rings.
- **Windows stays the person's own.** The repo ships nothing of it;
  tests that need it are local only, as the reference VM's are.

Stage 1 as built:

- **V86 mode is real mode's addressing with the program's IDT behind
  it** (`cpu16.h`'s `vm`): `real` stays set while it lasts, so a
  segment is a paragraph and the BOP still reaches DOS, but `gpm`'s
  tables answer every interrupt. IRETD at CPL 0 with VM set enters it,
  popping ESP, SS, ES, DS, FS and GS; any interrupt, exception or IRQ
  leaves it for ring 0 on the TSS's stack, GS, FS, DS and ES pushed
  before the 386's frame and made null. CLI, STI, PUSHF, POPF, INT n and
  IRET are #GP(0) below IOPL 3, port I/O as the TSS's I/O bitmap says;
  INT n at IOPL 3 goes through its gate, whose DPL must be 3. The
  system instructions are #GP(0); SMSW, SGDT and SIDT answer. Not
  `v86`, which is real mode dressed as EMM386's V86 mode for the DPMI
  host's clients. DPMI (INT 2Fh 1687h) is not offered under a
  program's own monitor.
- **What DOS and the BIOS raise themselves is guest code now** -- INT
  23h (Ctrl-C), INT 24h (a critical error) and Ctrl+Break's INT 1Bh,
  issued by stubs in the BIOS segment rather than pushed by the host --
  so a monitor below IOPL 3 sees the INT trap and reflects it, as it
  would DOS's own; the IBM BIOS's INT 09h issued INT 1Bh the same way.
- **A program that ends inside its own monitor** (INT 21h 4Ch reflected
  from V86 mode, Ctrl-C) takes the CPU back to real mode with it, when
  its IDT lies in memory it owned: the next interrupt would otherwise go
  through freed memory. A resident monitor keeps the machine as it is.
- **Rings in the program's own protected mode** (`cpl`, CS's RPL): a
  segment load checks DPL against CPL and RPL, SS at exactly CPL; far
  JMP and CALL check the code segment's DPL, and a call gate's -- a CALL
  inward takes the TSS's stack, copies the gate's parameters and saves
  the caller's SS:ESP; RETF and IRET outward pop it back and make null
  any data segment register more privileged than the new CPL; POPF and
  IRET keep IOPL above CPL 0 and IF above IOPL; CLI and STI are #GP(0)
  above IOPL; INT n checks its gate's DPL; ARPL, LAR, LSL, VERR and
  VERW see privilege. LTR caches its TSS for the stacks and the I/O
  bitmap. A task switch still stops the program, named (paging is stage
  2's, below); a
  fault while changing stacks is a new stop, "double fault" (FAULT_DF),
  where a 386 raises #TS or #DF.
- **The JIT stays out** of V86 mode and the outer rings
  (`jit_interp_only()`, gone with stage 4 below): their sensitive instructions trap by IOPL,
  which no translator here compiles in. Ring 0 is translated as before.
- **Tests**: `tools/w16/dos/v86mon.asm`, a V86 monitor of our own, in
  `dos16_hostcheck.py` under `--manager himem`, translated and then
  interpreted -- ring 3 entered by IRETD and left through a DPL 3 gate,
  its #GPs (a ring-0 selector, CLI, port E0h, INT through a DPL 0 gate)
  caught on ring 0's stack with ring 3's frame, a call gate with two
  parameters and RETF 8 nulling the ring-0 DS; then V86 mode at IOPL 0,
  where INT 21h, CLI, STI, PUSHF, POPF and IRET trap and are emulated,
  IRQ 0 is reflected into the BIOS's INT 08h, and every CLI and STI in a
  loop of thousands is counted; then IOPL 3, INT 21h through its DPL 0
  gate reflected by its error code, and out through a DPL 3 gate; and
  the same program ending with 4Ch from V86 mode, `v86test` after it
  finding bare real mode. 15 positive controls, each RED.

## Stage 2 as built: paging, device drivers and the real EMM386 (2026-12-12)

Picked 2026-12-12 (all three recommended): QEMU's softmmu shape for paging,
CONFIG.SYS plus a DEVLOAD command for drivers, and the whole way to the
milestone in one session.

- **What real systems do.** QEMU's softmmu keeps a small TLB (256 entries
  a mode) of host addresses per page and splits an access crossing a page
  in its slow path; Bochs is the same shape; DOSBox keeps a table for all
  of the 4 GiB's pages (about 16 MB) and reads a crossing access a byte at
  a time. MS-DOS's SYSINIT loads `DEVICE=` drivers at boot; FreeDOS's
  DEVLOAD loads one from the prompt; vanilla DOSBox reads no CONFIG.SYS.
  We follow QEMU and SYSINIT, with DEVLOAD beside it.
- **Paging** (`cpu16.c`, "paging"; `cpu16.h`'s `pg`). CR0.PG (with PE),
  CR3, CR2, INVLPG on a 486; a two-level walk setting A, and D on a write;
  U/S and R/W, CR0.WP as a 486's; #PF with the 386's error code, an
  instruction restarted after it -- REP string instructions stop with SI,
  DI and CX at the faulting element. A direct-mapped soft TLB of 256
  entries keeps physical frames, no host pointer, so a snapshot holds it
  as it is. `mem()` translates on its fast path when `pg` is set; the
  fetch window shrinks to the page IP is in and moves with it; REP MOVS's
  bulk copy runs only over physically contiguous pages.
- **The C side goes through the page tables too**: `cpu16_linear_ptr()`
  -- the CPU's own table reads, every DOS call's buffer through
  `cpu16_ptr*()` -- translates at ring 0's privilege and raises nothing.
  Pages that are not physically contiguous come back as a BOUNCE BUFFER
  (a pool of eight), written back when the instruction ends -- the BOP
  that ran DOS's call is the instruction. DOS's OWN structures -- MCBs,
  PSPs, the environment, the program's stack frame -- were still reached
  physically through `d->mem` here, on the belief that EMM386 and WIN386
  map conventional memory to itself; EMM386 does, WIN386 does not, and
  stage 3 sends them through the page tables too (below).
- **The JIT stays out while paging is on** (`jit_interp_only()`, until stage 4 below):
  translated code reaches the arena by linear address. Under EMM386
  every DOS program runs in V86 mode, interpreted, until stage 4.
- **Device drivers** (`dos16.c`'s `dos16_device_load()` and
  `dos16_device_done()`, `command16.c`): the image at offset 0 of the
  largest free block, owned by DOS and named for the file; INIT's 26-byte
  request (MS-DOS 4's DEVSYM.INC) with the block's end as the memory it
  may use and the text after `DEVICE=` (CR LF ended) as its command
  line; the shell's stub calls the strategy and interrupt entries far,
  ES:BX the request, then BOP 06; the block is cut to the break address
  and its headers linked in after NUL, or freed when INIT refused. The
  first shell reads `C:\CONFIG.SYS`'s `DEVICE=` and `DEVICEHIGH=` (loaded
  low: there are no UMBs to place it in; MemMaker's `/L:` options before
  its `=`) before its program -- of an MS-DOS 6 menu, the lines outside
  any block, `[common]`'s and the default choice's -- leaving out
  `HIMEM.SYS`, which the machine has built in, and `EMM386.EXE` while the
  program's memory manager is our own EMM386 (said in a line), since a
  CONFIG.SYS copied from a real DOS names both;
  `DEVLOAD driver args` does the same at the prompt. A character device
  in the chain opens by name, answering IOCTL as NUL does -- EMMXXXX0,
  how a program finds EMS.
- **What the real EMM386 needed besides**: INT 15h 87h, the AT BIOS's
  block move, which copies its protected-mode part into extended memory;
  FLAGS written by DOS itself (EXEC's start, a child's end) keeping a
  monitor's IOPL in V86 mode, or every INT and IRET of a program EMM386
  starts traps, and EMM386 takes the IRET for an invalid opcode; and
  UPPER MEMORY AS AN EMPTY BUS -- C800h-EFFFh reading FFh and keeping no
  store -- while a driver's INIT runs (a third device window,
  `CPU16_MMIO_BUS`), since EMM386 write-tests it for its page frame and
  took our RAM there for an adapter's. Only during INIT: an open window
  costs every access a check, and after INIT EMM386's page tables decide
  what those addresses reach. Not under our own EMS, whose frame is there.
- **Milestone**: Windows for Workgroups 3.11's `EMM386.EXE` 4.48 from
  CONFIG.SYS under the `himem` manager -- `v86test` reads what the
  reference VM's MS-DOS 6.22 with EMM386 read (SMSW 0011, IOPL 3, CR0
  00000011), `emstest` passes through its EMS (its 58h step now accepts
  EMM386's conventional pages beside the frame), and Commander Keen 4
  plays into its world map under it.
- **Not yet**: a driver's character device read or written (only IOCTL
  answers), VCPI clients under the real EMM386 (DOS/4GW), DOS=UMB and
  LOADHIGH into its upper memory, a page fault in the CPU's own table
  reads (they read as absent). (The dirty bit for the C side's stores:
  stage 3, below.)
- **Tests**: `tools/w16/dos/pgmon.asm` under `--manager himem`,
  translated and interpreted -- #PF with CR2 and its error code and the
  store run again, a CR3 load emptying the TLB, A and D, a dword across
  two frames, REP MOVSB restarted half-way, code through a remapped page,
  in V86 mode a store into a ring-0 page, DOS's 09h and 3Fh through the
  page tables, a child EXEC'd there; `devtest.asm`/`devchain.asm` from
  CONFIG.SYS and DEVLOAD; `bmove.asm`; the real EMM386 and Keen 4 in a
  local-only section of `dos16_hostcheck.py`. Each with positive
  controls, all RED.

## Stage 3 as built: WIN.COM through WIN386 to Program Manager (2026-12-13)

Picked 2026-12-13 (all recommended): to Program Manager headless, the
network's probes answered as a PC with none, the person's own installed
WINDOWS folder on C:; then, from what the first runs showed, a real SFT
in DOS's memory, the CDS below the first MCB, INT 10h's mode set as the
guest's own OUTs, and a page the host call meets absent as that call's
#PF, the call run again (QEMU's and a real CPU's shape; DOSBox runs the
guest's handler nested inside its C instead).

- **What real systems do.** DOSBox and DOSBox-X run Windows 3.1 and for
  Workgroups 3.11 over an emulated DOS, with the answers to DOSMGR's
  INT 2Fh 1607h callouts kept here (dosbox-staging's `dos_misc.cpp`) and
  a fake SFT; real MS-DOS 5 and 6 answer those callouts themselves, keep
  the list of lists at 26h of their data segment and a real SFT and
  CDS, and load a program whose MZ header asks for no more memory
  (maxalloc 0) at the top of its block (MS-DOS 4.0's EXEC.ASM,
  `exec_load_high`). WfW 3.11's install is enhanced mode only.
- **What WIN386 needed, found in that order by running it** (the
  `dos16_check` tracing used to find each is not kept): INT 68h's
  WDEB386 probe and INT 5Ch's NetBIOS answered as a BIOS's spare IRET;
  INT 21h past 6Ch answering AL=00h (DISP.ASM's BADCALL: Novell's DCh)
  and 5Fh "invalid function"; the 8042's controller commands (pc16.c's
  `kbc_command()`: 20h and 60h, the command byte, AAh, ABh, ADh, AEh,
  A7h, A8h, C0h, D0h -- WIN386's keyboard driver polls for 20h's answer,
  and with ADh's keyboard off the answer raises no IRQ 1, as QEMU's 8042
  holds it back: an IRQ 1 for a byte already read went unanswered and left
  IRQ 1 masked for good, no key reaching Windows);
  DOSMGR's callouts (`dos16_dosmgr_callout()`); the list of lists at 26h
  of the segment 52h names (`DOS16_LOL_OFF`), as WIN386 computes it from
  ES alone; an SFT of MS-DOS's shape -- DOSMGR opens CON five times and
  scans memory for the new entries to learn their size, and a VxD walks
  the chain expecting at least two blocks; the CDS (without it,
  "Insufficient memory or address space"); and the display driver's copy
  of the VGA's registers, which it keeps by trapping their ports.
- **The SFT** (dos16.h's `sft`): a JFT byte names an entry of the table,
  0 AUX, 1 CON and 2 PRN for good, then one per open -- a device opened
  by name takes its own, as each open of MS-DOS's did -- no longer the
  host file's handle less 2. The first FILES=30 are mirrored in DOS's
  memory as MS-DOS's two blocks (5, then 25; `sft_mirror()`): count,
  mode, device word, device header, the FCB-style name, the owner. The
  files stay dosfs16.c's, so size, position and clusters read 0, and an
  open past the 30th has no mirror.
- **The CDS**: LASTDRIVE (Z:) entries of 58h bytes below the first MCB,
  each drive's folder, 4000h ("physical") when the drive is there, the
  backslash at 2; rewritten whenever dosfs16.c's counter of folder
  changes moves (`w16_dos_folders_gen()`), before and after each DOS
  call -- a CHDIR's shows at once. DOS's data now ends at 1AFFh: the
  first MCB moved from 0100h to 01B0h, 2.75 KiB less conventional memory,
  as MS-DOS with FILES=30 and LASTDRIVE=Z costs.
- **The C side through the page tables, and #PF on the host call.**
  WIN386 maps a VM's first megabyte to frames of its choosing (the System
  VM's 3000h at E0000h) and pages it in on demand, so DOS's and the BIOS's
  own reads and writes -- MCBs, PSPs, the environment, an EXEC's image,
  the BDA, the vector table -- go through `dos16_lin()` (dos16.h), which
  under paging walks the tables as a store (setting D: WIN386's pager
  dropped a page the host had written but not dirtied, and paged its old
  bytes back in). A page absent while a BOP runs (`cpu16.h`'s `in_bop`)
  raises #PF with CR2, the user bit as V86 code's; the BOP's registers go
  back as it found them and the program's handler maps the page, then the
  call runs again from the start (`cpu16_linear_ptr()`). So a call must
  change nothing it cannot repeat before its last page is in: EXEC,
  the environment and a device driver's load ask `cpu16_touch()` first and
  free what they took when it says no. The window's thread still reads
  the BDA and the MCB's name physically: the page tables are the CPU
  thread's alone.
- **Maxalloc 0 loads high** (`load()`): the largest block, the image at
  its top as the header's page count sizes it. KRNL386.EXE hands the
  paragraphs between its PSP and its image to the DPMI host for its data
  (264h bytes, which WIN386 clears) -- loaded low, they were its own stack.
- **INT 10h's mode set as the guest's OUTs** (bios16.c's `int10` stub,
  `vga16_mode_writes()`): the host sets the mode, then INT 10h's guest half
  replays every register write -- the sequencer in reset, the misc output,
  the CRTC unlocked, 3DAh read for the attribute flip-flop, the
  attribute controller, the graphics controller, the DAC -- with its own
  IN and OUT, as a VGA BIOS ROM makes them. With no monitor they rewrite
  what is there; under WIN386 the display driver's traps see them, and
  plain WIN (its logo in mode 12h first) starts.
- **Running it**: the program's memory manager HIMEM alone (`--manager
  himem`; under our EMM386 WIN.COM finds V86 mode with no VCPI), 16 MB,
  the installed WINDOWS folder on C:, `WIN` at the prompt. Everything under
  WIN386 runs interpreted (stage 4 is the JIT there).
- **Not yet**: a DOS prompt inside Windows -- built full screen 2026-12-14
  ("Windows 3.11's DOS prompt as built", below); the SFT's size, position
  and clusters; SETUP from the floppies.
- **Tests**: `tools/w16/dos/dosint.asm` (BADCALL, 5F02h, the callouts, the
  list of lists at 26h, the SFT's blocks and an entry per CON, the CDS
  after a CHDIR, the 8042, `loadhi.asm` loaded high); `pgmon.asm`'s V86
  part reading into a page not present and clean -- one #PF on DOS's call,
  the read done once, D set; `v86mon.asm` counting INT 10h's six sequencer
  writes through its I/O bitmap; and, local only, the reference VM's own
  C:\WINDOWS run by plain WIN to Program Manager, its picture checked
  (`dos16_hostcheck.py`'s `wfw_real()`). Each mechanism with a positive
  control, all RED.

## Windows 3.11's mouse as built (2026-12-13)

Picked 2026-12-13 (recommended): a PS/2 mouse at the 8042, QEMU's shape,
over teaching our INT 33h driver about Windows.

- **What real systems do.** QEMU's `ps2.c` mouse and 86Box's sit on the
  8042's auxiliary port: commands through D4h, each answered FAh, replies
  and three-byte packets in port 60h with 64h's bit 5, IRQ 12 when the
  command byte's bit 1 allows. SeaBIOS's INT 15h C2h drives that same
  mouse with D4h commands, and its IRQ 12 handler gathers the packet from
  port 60h before it calls the program's handler. A BIOS that found a PS/2
  mouse sets bit 2 of the equipment word.
- **What MOUSE.DRV needed** (WfW 3.11's, Microsoft Mouse 8.20): INT 15h
  C0h's configuration table naming an AT (FCh, FAh or F8h), DOS 3 or later,
  and INT 11h's bit 2 -- without either it gives up before a single C2h
  call, which is why the first reading took the 8042 for the gap. Then
  it resets and enables the mouse through INT 15h C2h, its handler a
  stub it copies into DOS memory. Under WIN386 a VxD takes IRQ 12 and
  reads 64h and 60h itself in ring 0, then reflects the interrupt into the
  VM, where VKD traps those ports and hands the VM the byte it took.
- **The mouse** (`mouse16_aux_write()`): reset (FAh AAh 00h), ID 00h,
  status, rate, resolution, scaling, enable and disable, defaults, read
  data; stream mode only (remote and wrap modes are acknowledged and
  ignored), a command it does not know FEh. Its bytes queue in the 8042
  (`pc16_aux_bytes()`), a packet whole or not at all; the keyboard's byte
  goes first when both wait, as QEMU's 8042 picks; A7h holds the mouse's
  back. INT 15h C2h sets the same mouse, so a program may mix the two.
- **The mouse reports at its sample rate** (`mouse16_ps2_sample()`),
  as a real one does: motion adds up and goes as one packet per sample
  period (INT 15h C202h's 10-200 a second -- Windows asks 40 -- or F3h's),
  at most 255 an axis with the rest carried, its bytes a millisecond
  apart (a mouse's 11 bits at ~11 kHz); a button's change goes in a packet
  of its own at once, so a click inside one sample is not lost. The first
  build sent a packet per motion a third of a millisecond a byte: under
  interpreted WIN386 a byte came before the VM had read the last, bytes
  went in threes from a packet's Y byte, and a packet took the next
  one's Y -- the arrow jumped up and down only.
- **The BIOS's IRQ 12 reads the 8042 with the guest's own IN** (bios16.c's
  `int74`): 64h for bits 0 and 5, then 60h, and the BOP is handed the
  byte. Read in the host, it bypassed VKD's traps: the VxD had already
  taken the byte from the 8042, and the VM never saw it. The same
  reason as INT 10h's mode set replayed as the guest's OUTs.
- **The pointer is locked for a program driving the PS/2 mouse itself**
  (`dosapp16.c`'s `lock_wanted()`, picked 2026-12-13 over packets too
  small to accelerate and seamless 1:1 only): Windows accelerates its
  packets (at 3.1's default speed anything over 2 counts doubles), so its
  arrow leaves a seamless pointer -- VirtualBox and QEMU capture a plain
  PS/2 mouse the same way, absolute pointing needing a guest driver
  (DOSBox-X ships one for Windows). Once INT 15h C2h or D4h F4h turns it
  on the window locks as the Locked setting does, over the picture with
  the focus; Ctrl+F10 frees it, a click on the picture locks it again,
  and nothing is kept as the program's Mouse setting. Unlocked, an at
  position's PS/2 counts are its motion in the virtual screen's pixels,
  starting from the screen's middle after a mode set where Windows puts
  its arrow -- not INT 33h's mickeys, whose 16 for 8 rows doubled every
  move down.
- **Tests**: `tools/w16/dos/ps2aux.asm` (INT 11h's bit, C0h's table, the
  replies through D4h with 64h's bit 5, the packets to a program's own IRQ
  12 handler, none while A7h has the port off); `mousetest.asm`'s PS/2
  BIOS packets, now through the 8042; and, local only, `wfw_real()`
  double-clicking Program Manager's icon open and 300 quick moves putting
  its arrow exactly where they add up to. Each mechanism with a
  positive control, all RED.

## Starting Windows 3.11 easily as built (2026-12-13)

Starting WfW 3.11 took a batch file, a per-program settings file and MOUNT: Retro Launcher hid `WIN.COM`
as one of Windows' own helpers, and the DOS window had no way to change C:'s folder but typing. Three
fixes, picked from PNG mockups: the Run with HIMEM only offer for WIN.COM (5d0119329), and the two below.
Real systems: DOSBox front ends (D-Fend Reloaded, eXo's Windows 3.x packs) list Windows itself as one more
DOS entry with its own settings; DOSBox-X's Drive menu has a row a letter, each with mount, unmount and
rescan. SaunaOS follows both, smaller.

- **WIN.COM under MS-DOS, as Windows** (the maintainer's A, over WIN.COM first in the Windows 3.x list and
  a bar over that list). `w16 --check` answers a WIN.COM beside `SYSTEM\USER.EXE`
  (`w16_is_windows_com()`, `common/w16prefs.c`) with `dos Windows itself, in a DOS window`, a
  `description` -- "Windows for Workgroups" when `WFWSYS.CFG` is there, the version from USER.EXE's
  `VS_FIXEDFILEINFO` (`w16_ne_product_version()`) -- and PROGMAN.EXE's icon. Retro Launcher offers a DOS
  program w16 named so (`prog.windows`), keeps its title whole (`w16_short_title()` drops a leading
  "Windows"), and still hides the folder's other DOS programs; the folder is then under both sections.
  A fake WIN.COM (no SYSTEM\USER.EXE) stays a helper.
- **Its defaults filled in, changeable** (picked over the person setting them):
  `w16_prefs_program_defaults()` sits between the defaults and the program's own file in
  `w16_prefs_load()` -- drive C: the folder above WINDOWS, so WIN.COM is C:\WINDOWS\WIN.COM, and HIMEM
  only -- so w16 and the launcher's panel ("Default (HIMEM only)") agree, and the program's file still wins.
- **The folder drives in Drives** (the maintainer's C, DOSBox-X's shape, over one C: row and one item): a
  row for C: and each other folder drive but the CD's letter, each with Change folder..., Remove and Recent
  (`recent-folders`), then Mount a folder... at the first free letter. **At a DOS prompt between programs
  only** and **for this window only** (picked): Windows must not lose C: under it, and Retro Launcher's
  Drive C is what is kept. The drives are the CPU thread's (`dosfs16.c`): it publishes C:-Y: under the
  window's lock when `w16_dos_folders_gen()` moves (`fold_publish()`), a change is asked of it and made
  between milliseconds by `w16_dos_mount()` (`fold_apply()`), and the main thread reads only the copy --
  as disc changes are made (`disc_apply()`).

## Stage 4 as built: the JIT under paging, in V86 mode and the outer rings (2026-12-13)

Picked 2026-12-13 (all recommended): all three -- paging, then ring 3,
then V86 mode, each measured -- QEMU's inline TLB, and a boot, a
workload and the ASUS as the measure. Counted first, on a scratch build
booting WfW to Program Manager: 79% of its instructions are WIN386's
32-bit ring 0 (88% at the fastest speed), 20% (11%) the 16-bit ring 3 of
KRNL386, USER, GDI and the programs, under 1% V86 mode -- and every DOS
program under the real EMM386 is V86 mode.

- **What real systems do.** QEMU's softmmu compiles a probe of a small
  TLB into every guest access -- index, compare the page and its
  permission, add -- and calls a helper on a miss; it chains two
  translation blocks directly only within one guest page, and empties its
  jump cache on a TLB flush. DOSBox's dynamic core keeps a host pointer
  for each of the 4 GiB's pages; Bochs interprets. We follow QEMU, over
  the soft TLB the interpreter already keeps (stage 2).
- **The probe** (`jit16_x86.c`'s `pg_probe()`), after a segment check
  makes the linear address: the entry for its page compared, its
  permission bits tested -- user ones for CPL 3, D for a store -- and its
  frame put in, then the arena's bounds, a device's window and the code
  lines on the physical address, as before. A miss calls
  `cpu16_tlb_fill()`, which walks as the interpreter walks (A and D set)
  and probes again; one that faults leaves before the instruction, for
  the interpreter to raise #PF. An access crossing into the next page is
  the interpreter's. A 16-bit block's segments are linear under paging
  (`jit16.c`'s `jseg_of()`), a 32-bit block's base too (`seg_setup()`).
- **Blocks under paging**: keyed on their code's physical address as
  before, the mode in the key now naming the CPL and paging
  (`jit_mode()`); a direct exit is chained only within its linear page
  (`link()`); a TLB flush or INVLPG is a `cpu16_desc_changed()`, so the
  jump cache and the fetch window look again. The fetch window is one
  page under paging, and a jump to another page left it behind: the
  dispatcher found no code there, and the interpreter ran every block a
  jump reached on another page (`cpu16_code_at()` moves it now).
- **V86 mode is real mode** translated -- segment loads and far
  transfers inline -- but for what IOPL guards: CLI, STI, PUSHF, POPF,
  IRET and INT n (and INT3, through the IDT) go to the interpreter,
  called out or ending the block. **An outer ring** is the program's own
  protected mode as at ring 0, its CLI and STI the interpreter's; segment
  loads and far transfers were called out there already.
- **A call-out that faults counts its instruction** (`jit16_callout()`):
  `run()` counts a faulting instruction, and the call-out had said "not
  run". Harmless while faults from call-outs were rare; in V86 mode
  every OUT the I/O bitmap traps -- each VGA write under WIN386 -- left
  the translated run a step behind, and WfW's memory after 25 s differed
  from the interpreter's from its 388th millisecond.
- **Measured** on the dev host at the fastest speed (`dos16_check
  --cycles max`, a fixed 100 million instructions an emulated second):
  WfW from `WIN` through Program Manager to 23 emulated seconds, 2.30
  billion instructions, 42.0 s interpreted and 23.9 s translated (1.75
  times; 55% of them translated -- the 16-bit ring 3 still leaves its
  blocks at every segment load, roadmap); Keen 4 under the real EMM386
  for 30 s, 68.5 s to 24.0 s (2.9 times, 95.5% translated). Exact: `WIN
  PBRUSH` for 25 s, the clock pinned so that runs repeat, ends with the
  same memory and picture translated and interpreted, as before this
  stage. On the ASUS at the fastest speed (`w16 --cycles max --stats`, 60
  s each): Keen 4 under the real EMM386 12.4 to 23.4 million instructions
  a second; WfW 5.0 to 7.1 -- 12.6 to 18.1 over its own time, the rest
  the window's picture of its 640x480 screen, half the wall clock.
- **Auto speed is Windows' fastest** (`cpu16.c`'s `gpm_outer_stack()`):
  protected-mode code at an outer ring sets `pe_ever`, as a switch does --
  the EXEC that loaded KRNL386 from V86 mode had cleared it, WIN386 never
  switches again, and Windows ran at a 286's 3000 instructions an emulated
  millisecond. A real-mode game EXEC'd under EMM386 keeps the 286's pace.
  `wfw_real()`'s mouse scripts start at 4 s instead of 20: Program Manager
  is up by 2.
- **Tests**: `tools/w16/dos/pgjit.asm` in `dos16_hostcheck.py`, translated
  and interpreted: every step's code run 200 times first, then two pages
  on one TLB entry, D set by a store after a read left the entry clean, a
  dword across two frames, a jump into a page then mapped onto other code
  (CR3) and a call into one INVLPG remapped, code changed through a second
  page; at ring 3 a store into a ring-0 page and CLI above IOPL; in V86
  mode loads through a mapped page, the ring-0 store, and OUTs the bitmap
  traps timed by the PIT the same interpreted and translated. Twelve
  positive controls, all RED; `v86mon`'s V86 CLI and STI loop for the
  V86 rule.
- **Not yet** (roadmap): V86 mode's CLI, STI, PUSHF and POPF at IOPL 3
  are called out. PUSHA, POPA and the jump cache emptied at every segment
  load to another selector were answered the same day (below, "Windows
  3.11's speed as built").

## Windows 3.11's speed as built (2026-12-13)

Picked 2026-12-13 (all recommended): the three levers stage 4 left --
`desc_gen` per selector, PUSHA and POPA, the window's picture -- each
measured on the dev host and the ASUS. A profile of WfW's first 23
emulated seconds at the fastest speed (`dos16_check --cycles max`, 23.8 s)
put 16% of the host's time in translated code, ~29% in the dispatcher --
the jump cache hit 2.7% of its lookups, `desc_gen` bumped 75 million
times -- and ~40% in the interpreter's stack accesses for call-outs:
PUSHAD and POPAD, 21 million each, all in WIN386's 32-bit ring 0.

- **What real systems do.** QEMU keys a translation block on CS's base,
  EIP and its flags, never on a selector, so a segment load invalidates
  nothing; its jump cache is indexed so that one page's entries lie
  together and INVLPG clears that page's (and the one before). We keep
  the selector keys (`docs/decisions/gui-w16.md`, "The JIT trusts the
  program's own selectors until one is loaded with another descriptor")
  and narrow what bumps them; the jump cache under paging follows QEMU.
- **`desc_gen` per selector** (`jit16.c`'s `jit16_seg_loaded()`): a load
  in the program's own protected mode bumps only when its selector names
  another descriptor than the registers held under it in this
  generation, from a table of the selectors seen, seeded from the six
  registers when a generation begins. 75 million bumps became about
  1,500 (CR3 loads); the null selector is left out, since its register
  keeps whatever base and limit it had. **INVLPG** clears its page's run
  of the jump cache (`jit16_invlpg()`), and **entering and leaving V86
  mode** bumps nothing, `c->jseg` being kept per mode as the blocks and
  the jump cache are. Indirect jumps found their block 76 million times
  in 95 instead of 5.
- **PUSHA and POPA translated** (`jit16_x86.c`), 16- and 32-bit: one
  checked slot for all eight registers, so a stack that cannot hold them
  leaves the block before any is written, for the interpreter's #SS.
- **The window's snapshot of a planar mode** (`vgacard16.c`'s
  `planar_rows()`): a byte of each plane at a time, eight pixels, where
  each pixel had been read plane by plane -- 1.47 ms to 0.20 ms a 640x480
  frame on the dev host, taken by the CPU thread every frame. A split
  screen or a panned one keeps the pixel-by-pixel path.
- **Measured** on the dev host, `dos16_check --cycles max`, WfW to 23
  emulated seconds: 23.8 s to 19.0 s (per-selector `desc_gen`, INVLPG, V86)
  to 14.7 s (PUSHAD and POPAD). Exact: with the clock pinned, the
  translated run's memory and picture are the interpreter's. On the ASUS
  (`w16 --cycles max --stats`, WfW for 60 s, 3d354c766 against 81adbaaaf):
  7.1 to 24.2 million instructions a second over the wall clock, 17.9 to
  30.2 over the program's own time; the picture from 50% of the CPU
  thread's wall clock (30.0 s) to 9% (5.1 s); indirect jumps into a
  translated block 1.6 million to 66 million.
- **Tests**: `gpmjit.asm` -- DS back to a selector whose entry moved while
  DS held another, and DS reloaded with a moved entry it has held since
  before a new generation; `pgjit.asm` -- one value as ring 3's SS and a
  V86 paragraph in turn, each read through in a hot loop, no TLB flush
  between, and ring 0's DS carried through that trip: a CR3 load while
  it holds a selector, a hot loop, the entry moved, V86 mode and back, the
  selector loaded again (the selectors V86 mode's entry leaves are
  recorded, `jit16_seen_regs()`); `cpu16_check.c` -- POPA from eight pushed immediates, besides
  PUSHA then POPA. Each with a positive control, RED; one more breaks
  the planar snapshot's fourth plane (`gfx2`).

## The Tseng ET4000 as built (2026-12-13)

Asked 2026-12-13: Windows 3.11 at 1024x768. Its Setup's "Super VGA"
displays are SVGA256.DRV with VDDSVGA.386, a CHIPSET driver (ATI,
Cirrus, Oak, Trident, Tseng, Video 7, Western Digital -- no VESA), so a
VESA BIOS alone gives Windows nothing past 640x480. Picked (all
recommended, from PNG mockups): a **Tseng ET4000** (over a Cirrus 542x,
an 8514/A, a third-party VESA driver), as **a setting** -- Machine > Video
card and Retro Launcher's Video card row, first among the hardware,
"VGA + VESA BIOS" (the default) or "Tseng ET4000" -- WIN.COM's own
default the ET4000 beside HIMEM only; scope the 256-colour modes to the
milestone, Program Manager at 1024x768.

- **What real systems do.** DOSBox (`machine=svga_et4000`, `svga_s3`...),
  86Box (a video card per machine) and QEMU (`-vga`) all make the card a
  choice; none puts a chipset under every program, since a program that
  probes chipsets (UniVBE, some SVGA games) then takes the chipset's banks
  over VESA's. We follow them; the ET4000 keeps our VESA BIOS, as later
  ET4000 BIOSes and Tseng's TLIVESA did.
- **The card** (`et4k16.c`): 3BFh and 3D8h (the key; 3D8h's bit 6 reads
  back 3BFh's bit 1, VDDSVGA.386's test), 3CDh's write and read banks,
  CRTC 30h-3Fh (33h the display start's bits 16-17, 35h and 3Fh overflow
  bits, 37h a megabyte), the sequencer's 06h-07h, the attribute
  controller's 16h. Nothing waits on the key, as in DOSBox.
- **Its memory is the VESA BIOS's video memory** (`vbe16.c`), its first
  megabyte, linear; the four planes are that memory interleaved (plane p,
  offset o = byte o * 4 + p, the chip's layout). So chained and unchained
  256-colour memory are one picture -- line y at the start * 4 + y * the
  offset * 8 either way -- and 13h and mode X on this card are drawn from
  it too; the 16-colour and text modes keep the VGA's planes.
- **A000, three ways**: chained with one bank, plain memory (the bank
  mapped at A0000, full speed); chained with a read bank apart from the
  write bank, or unchained, the CPU's mmio window, each byte through
  `et4k16_mmio_rd()`/`_wr()` -- unchained through the VGA's latch logic
  (`vga16_cell_read()`/`_write()`), the 64 KiB bank then of plane offsets.
  SVGA256.DRV switches between them on every blit, so the slot is **live**
  (`cpu16.h`): translated code reads the window's size as it runs instead
  of compiling it in, and opening or closing it flushes nothing. A
  Program Manager drag: 86,016 reads and writes across banks, 139,267
  unchained fills.
- **The BIOS**: modes 2Eh, 30h and 38h from 13h's registers with the
  ET4000's CRTC values (horizontal counts in 4-pixel characters, 3Fh's
  overflow for 1024); a mode set resets the banks and overflow bits, and
  its replayed OUTs carry them, for WIN386's VDD to trap. **On the ET4000
  a mode it has not is ignored** (`bios16.c`), as a real BIOS ignores it
  -- VDDSVGA.386 probes chipsets by setting each one's mode and reading
  0Fh back; the VGA card still stops the program naming the call, the one
  sign of a mode w16 lacks. **CRTC 33h's start bits are latched** with
  0Ch and 0Dh (`vga16_start_hi()`), so a flip across 256 KiB shows whole.
  INT 33h's ranges are the mode's own pixels, as for a VESA mode.
- **The trap: `SysVMIn2ndBank=FALSE`**, which Setup writes for these
  modes. Without it VDDSVGA.386 puts the system VM's screen in the second
  256 KiB (CRTC 33h's bit 0 ORed in by its trap) while SVGA256.DRV draws
  in the first: the desktop shown 256 lines up, and the driver's latch
  test, run in bank 1, writes `LatchCapable=No`.
- **Tests**: `et4ktest.asm` (`dos16_hostcheck.py`'s `et4k` cases, under
  `--video et4000`) -- detection, an unknown mode ignored, 38h's banks, a
  read bank apart, write mode 1's latch copy and write mode 0's map mask
  unchained, one store routine translated with the window closed then run
  both ways, 33h's start, 13h; the VGA card not taken for one; six
  positive controls RED. Locally, `wfw_svga()`: the reference VM's
  Windows set up as Setup sets 1024x768 small fonts, Program Manager
  double-clicked open, its window dragged 150 right and 90 down and found
  there pixel for pixel (RED with reads through the write bank).
- **Measured on the ASUS** (`w16 --stats`, its own Windows copied and set
  up for 1024x768, 90 s at Program Manager): 100% speed, 26.9 million
  instructions a second over the wall clock, the longest millisecond
  14.9 ms -- against 24.2 at 640x480 before.

## Windows 3.11's DOS prompt as built (2026-12-14)

Picked 2026-12-14 (all recommended): the per-VM DOS state in DOS's memory, our EMM386 answering
Windows' start-up broadcast with EMS frozen, and all of it in one change. Found by running `WIN
C:\PROGRAM.COM` and `WIN DOSPRMPT.PIF` headless on the reference VM's WINDOWS folder: a DOS program
already ran full screen in VM 2, and four things stood in the way.

- **What real systems do.** WIN386 creates a V86 virtual machine per DOS program; its VxDs
  virtualise the hardware the VM touches (VKD the 8042, VPICD the PIC, VDD the VGA) by trapping
  ports and pages, and its DOSMGR keeps a copy per VM of MS-DOS's swappable data area (the SDA,
  found through INT 21h 5D06h). WINOLDAP opens the program's file in the system VM before starting
  it, the MS-DOS Prompt's being COMSPEC. A memory manager in V86 mode answers INT 2Fh 1605h with a
  routine that leaves it, and hands WIN386 its EMS through EMMXXXX0's IOCTL read (the Global EMM
  Import). DOSBox keeps its PSP and DTA in its SDA, and its EMM386 imports the frame alone.
- **The keyboard** (`bios16.c`'s INT 09h stub): the BIOS's handler reads port 60h and sends the EOI
  with the guest's own IN and OUT, as the timer's and the mouse's already did. From C, VPICD never saw
  the VM's EOI and reflected no second IRQ 1: a VM got its first key only.
- **The SDA as the truth** (`dos16.c`, "the swappable data area"): the DTA at 0Ch, the PSP at 10h,
  the drive at 16h, BREAK at 17h, at MS-DOS's offsets in the 20h bytes 5D06h hands out. C keeps its
  copies and meets the SDA at every host call (`bop()`): `sda_in()` takes a field whose guest copy
  changed since `sda_out()` wrote it -- DOSMGR's swap -- and `sda_out()` writes C's back; the CDS's
  folders likewise while paging is on, against what `cds_sync()` last wrote. A DTA set in protected
  mode stays C's alone (the SDA holds a segment). A TSR swapping the SDA itself (PRINT's way) is
  honoured too. `docs/decisions/gui-w16.md` has why not a C context per VM.
- **COMSPEC's file** (`DOS16_SFT_SHELL`): `Z:\COMMAND.COM` opened to be read, when no folder holds
  one, is the shell stub's bytes (`command16_image()`), with a position, a seek and IOCTL 00h's drive
  Z:; writing it, or opening it to write, is refused. EXEC already ran the shell from any
  `COMMAND.COM`.
- **1605h** (`dosmach16.c`): enhanced mode's broadcast in our V86 mode gets DS:SI F000:0890, a BOP and
  RETF (`DOS16_BOP_EMM`): AX 0 drops V86 mode's face (cpu16's `v86`) and parks EMS (`ems16_park()`:
  the frame written back, INT 67h answering 80h), AX 1 brings both back, CF on a call that changes
  nothing. EMMXXXX0's IOCTL 00h has bit 14, and 4402h answers 00h (an ID), 01h (the import, built at
  F000:1000: version 1, the 64 16-KiB frames of the first megabyte with E000h's four of type 03h, no
  UMBs, the system handle alone) and 02h (EMS 4.0), as DOSBox's. Without bit 14 WIN386 never asks,
  and says "Unsupported expanded-memory driver".
- **The BIOS's mode** (`bios16.c`'s `gfx_now()`): INT 10h decides text or graphics from 40:49 (or
  VESA's mode), as a real BIOS does; the card's registers are Windows' own while a DOS window's
  mode lives in its VM -- the teletype drew a windowed prompt's text over the desktop. A mode set
  clears video memory through the page tables (`vga16_set_mode()`), else a VM's own screen stayed
  00h, black on black.
- **The window** (built the same day, after this section's first version): Alt+Enter has VDD save the
  screen's text through odd/even's view at A000 -- the graphics controller's register 6 at 07h, A000's
  64 KiB with odd/even still on, read through VDD's own linear alias of A000 -- and restore it the same
  way going back. `vgacard16.c` opens that window over the text at B800 (`is_text_at_a000()`, `planar`
  3; past its 32 KiB an open bus); without it VDD copied the arena's stale bytes and the window painted
  black, or white 8-pixel stripes. Typing there lost every other key until `kbd16.c` kept the BIOS's
  buffer and shift states in the VM's own BDA, through the page tables, as `bios16.c` already did.
- **Exit Windows** (2026-12-14): WfW's VSHARE.386 clears its marks in every SFT entry as Windows ends,
  the FCBs' block from the list of lists' 1Ah included. Ours pointed at 0000:FFFF, so it walked
  whatever lay past it as entries until it read beyond the HMA, a page fault in ring 0 that WIN386
  ends with a fatal exit -- its loader then spins in real mode. 1Ah now points at an empty block
  (`DOS16_FCBS_OFF`; our FCBs are C's, `fcb16.c`), as MS-DOS's FCBS= gives one.
- **Not yet**: a VM's own mouse (INT 33h's state is the machine's), a
  full Global EMM Import, and C tables keyed by a PSP (the shell's, the mouse's) told apart by VM.
- **Tests**: `tools/w16/dos/emmwin.asm` (standard mode unanswered; the switch out and back, EMS's 80h
  between and the frame restored after the program wrote over it, the second switch out refused;
  EMMXXXX0's bit 14 and the import's version and frame types; HIMEM finds no switch),
  `dosvm.asm` (the SDA holding what 62h, 2Fh and 19h answer, a PSP, DTA and drive written into it
  taken, and Z:\COMMAND.COM read, sought, refused writing), each mechanism with a positive control,
  all RED; `oddeven.asm` (mode 3's cells read at A000 with 07h and 06h, one written there found at
  B800) and `pgmon.asm`'s last step (page 0 mapped onto a copy: the key and shift states INT 16h
  answers are the copy's); and, local only, `wfw_real()` runs `vmecho.asm` under the default EMM386 --
  its VM's ID 2 and three keys echoed (HEAD's stub let one through) -- and the MS-DOS Prompt into a
  window and back, the window's text grey on black and every key typed there kept.

## The JIT switch as built (2026-12-12)

Asked 2026-12-12: turn the JIT on and off from the DOS window and Retro
Launcher. The `jit` setting existed, every program's and each program's
own, with no control but `--no-jit`. Picked from PNG mockups: **A**,
"Translate code (JIT)" -- rejected B, DOSBox-X's "CPU core: Translated /
Interpreted" -- in the DOS window and Retro Launcher, not a Windows
program's control menu.

- **What real systems do.** DOSBox-X's CPU > CPU core switches the core
  while a game runs; DOSBox Staging reads `core=` at the start alone. We
  follow DOSBox-X where the sandbox lets us.
- **Machine > Translate code (JIT)**, a check under Speed: off at once --
  the CPU thread frees the translator between two emulated milliseconds
  (`IN_JIT`, `jit16_free()`) and the program goes on interpreted; on at
  once only in a window that started with it, since w16 keeps the
  sandbox's `prot_exec` only then (`g_w16_jit_exec`) and no later pledge
  gets it back -- else the row says *When reopened*. Kept as the
  program's `jit` (a DOS prompt's for its run alone, as its other
  settings).
- **Retro Launcher**: a **Translate code** row in the details panel --
  under Processor for a DOS program, last for a Windows one, the same key
  -- and Options > General's "Translate programs' code as it runs (JIT)".
- **Tests**: `dos16_window_test.py`'s `jit_switch` -- the checkmark by
  pixels, off live with the CPU thread's "code dropped", on live again,
  each kept as `jit=`; a window started with it off waits for reopening.
  `retro_dos_test.py` sets the panel's row and reads `jit=off` back.

## Not planned

- Booting DOS itself (IO.SYS, real-mode drivers from CONFIG.SYS) and
  raw INT 13h disk access: INT 13h answers for no drive. (A device
  driver loaded by `DEVICE=` is built, stage 2 of Windows 3.11's own
  enhanced mode, above; IO.SYS still is not.)
