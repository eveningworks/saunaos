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

## As built: where each section is

The dated "as built" sections live in [dos-design/](dos-design/), one file a
topic; code and docs cite them as `docs/design/dos-design.md, "TITLE"`, so
grep this list for the title and open the file it names. A new section goes
at the end of its topic's file, with its line here.

- Stage 0 as built (2026-12-02) -- [dos-design/machine.md](dos-design/machine.md)
- Stage 1 as built (2026-12-03) -- [dos-design/machine.md](dos-design/machine.md)
- Stage 1b as built (2026-12-03) -- [dos-design/machine.md](dos-design/machine.md)
- The prompt's polish as built (2026-12-03) -- [dos-design/machine.md](dos-design/machine.md)
- Stage 2 as built (2026-12-03) -- [dos-design/machine.md](dos-design/machine.md)
- The FCB calls and TRUENAME as built (2026-12-03) -- [dos-design/machine.md](dos-design/machine.md)
- The mouse as built (2026-12-03) -- [dos-design/machine.md](dos-design/machine.md)
- Stage 3 as built (2026-12-04): sound -- [dos-design/machine.md](dos-design/machine.md)
- The Gravis Ultrasound as built (2026-12-26) -- [dos-design/machine.md](dos-design/machine.md)
- Stage 4 as built (2026-12-04): protected mode -- [dos-design/protected-mode.md](dos-design/protected-mode.md)
- Stage 5 as built (2026-12-04): the machine a program's settings make -- [dos-design/window.md](dos-design/window.md)
- Stage 5 as built (2026-12-04): Retro Launcher's DOS programs -- [dos-design/window.md](dos-design/window.md)
- VESA as built (2026-12-04): the SVGA -- [dos-design/window.md](dos-design/window.md)
- Borland's RTM as built (2026-12-04): 16-bit protected-mode programs -- [dos-design/protected-mode.md](dos-design/protected-mode.md)
- The game sweep as built (2026-12-05) -- [dos-design/sweeps.md](dos-design/sweeps.md)
- Fullscreen as built (2026-12-06) -- [dos-design/window.md](dos-design/window.md)
- The memory manager as built (2026-12-06): DOS/32A and PMODE/W -- [dos-design/protected-mode.md](dos-design/protected-mode.md)
- Stage 6 as built (2026-12-06): real-mode code translated -- [dos-design/protected-mode.md](dos-design/protected-mode.md)
- The program's own protected mode as built (2026-12-07): unreal mode and the raw switch -- [dos-design/protected-mode.md](dos-design/protected-mode.md)
- The Run with HIMEM only offer as built (2026-12-07) -- [dos-design/protected-mode.md](dos-design/protected-mode.md)
- The menu bar and free resizing as built (2026-12-07) -- [dos-design/window.md](dos-design/window.md)
- Snapshots as built (2026-12-07) -- [dos-design/window.md](dos-design/window.md)
- The frame-rate readout as built (2026-12-08) -- [dos-design/window.md](dos-design/window.md)
- The Drives menu and the keys sheet as built (2026-12-08) -- [dos-design/window.md](dos-design/window.md)
- The floppy drive A: as built (2026-12-08) -- [dos-design/window.md](dos-design/window.md)
- The processor, and Jazz Jackrabbit, as built (2026-12-09) -- [dos-design/window.md](dos-design/window.md)
- The CD-ROM drive as built (2026-12-09): MSCDEX, .cue sheets and CD audio -- [dos-design/window.md](dos-design/window.md)
- The music disk sweep (2026-12-10) -- [dos-design/sweeps.md](dos-design/sweeps.md)
- The application sweep as built (2026-12-10) -- [dos-design/sweeps.md](dos-design/sweeps.md)
- Retro Launcher's categories as built (2026-12-10) -- [dos-design/window.md](dos-design/window.md)
- Game sweep 3 (2026-12-11) -- [dos-design/sweeps.md](dos-design/sweeps.md)
- The early-80s sweep (2026-12-21) -- [dos-design/sweeps.md](dos-design/sweeps.md)
- Reduce flicker as built (2026-12-21) -- [dos-design/window.md](dos-design/window.md)
- The 3D card, and a machine with no DPMI host (2026-12-11) -- [dos-design/window.md](dos-design/window.md)
- Windows 3.11's own enhanced mode: the plan, and stage 1 as built (2026-12-12) -- [dos-design/win311.md](dos-design/win311.md)
- Stage 2 as built: paging, device drivers and the real EMM386 (2026-12-12) -- [dos-design/win311.md](dos-design/win311.md)
- Stage 3 as built: WIN.COM through WIN386 to Program Manager (2026-12-13) -- [dos-design/win311.md](dos-design/win311.md)
- Windows 3.11's mouse as built (2026-12-13) -- [dos-design/win311.md](dos-design/win311.md)
- Starting Windows 3.11 easily as built (2026-12-13) -- [dos-design/win311.md](dos-design/win311.md)
- Stage 4 as built: the JIT under paging, in V86 mode and the outer rings (2026-12-13) -- [dos-design/win311.md](dos-design/win311.md)
- Windows 3.11's speed as built (2026-12-13) -- [dos-design/win311.md](dos-design/win311.md)
- Windows 3.11's speed, round 2, as built (2026-12-14) -- [dos-design/win311.md](dos-design/win311.md)
- The Tseng ET4000 as built (2026-12-13) -- [dos-design/win311.md](dos-design/win311.md)
- Windows 3.11's DOS prompt as built (2026-12-14) -- [dos-design/win311.md](dos-design/win311.md)
- Windows 3.11's idle call passed idle, as built (2026-12-14) -- [dos-design/win311.md](dos-design/win311.md)
- Windows 3.11's speed, round 4: real work, as built (2026-12-15) -- [dos-design/win311.md](dos-design/win311.md)
- The JIT switch as built (2026-12-12) -- [dos-design/window.md](dos-design/window.md)


## Not planned

- Booting DOS itself (IO.SYS, real-mode drivers from CONFIG.SYS) and
  raw INT 13h disk access: INT 13h answers for no drive. (A device
  driver loaded by `DEVICE=` is built, stage 2 of Windows 3.11's own
  enhanced mode, above; IO.SYS still is not.)
