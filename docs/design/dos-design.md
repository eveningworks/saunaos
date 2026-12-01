# DOS: running DOS programs and games on w16's CPU

**Status: Planned**

A staged plan for DOS programs -- text-mode tools and the games of the
VGA and Sound Blaster years -- on SaunaOS, launched from Retro Launcher
beside the Windows 3.x programs. Asked for and **routed 2026-12-01: our
own DOS layer on w16's emulated CPU**, NTVDM's shape, over the
recommended port of DOSBox Staging (below, "The routes"). This document
is the design to review; nothing here is built, and the questions in
"Still to choose" are the maintainer's.

## The finding that shapes the plan

**A 64-bit kernel cannot run DOS code on the CPU.** Long mode has no
virtual-8086 mode, which is why 64-bit Windows dropped NTVDM and why
dosemu's `vm86()` only ever worked on 32-bit Linux. Real-mode code is
emulated here, as it would have to be on any x86-64 system short of a
hypervisor.

**w16 already has about half of what that needs, and it is the cheaper
half.** Its CPU (`userland/utils/w16/cpu16.c`) runs 8086-to-486 integer
code with 32-bit operands and segments, the x87 on the host FPU, and a
JIT (`jit16*.c`) translates 32-bit flat code; `dpmi16.c` answers part of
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
  Retro Launcher ── spawns ──> w16 (or a sibling binary, "Still to choose")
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
  possible" is a setting. Real-mode 16-bit code is interpreted at first:
  the JIT translates 32-bit flat code only, and growing it to 16-bit is
  a later stage.
- **Display.** Text modes draw from a CP437 VGA font into a 720x400
  picture; graphics modes keep an indexed frame converted through the
  DAC's palette once a frame, then w16's scaler and CRT effect.
- **Input.** `on_phys_key`'s physical codes become set-1 scancodes in
  port 60h's queue and raise IRQ1; the mouse is an INT 33h driver in the
  host.
- **Sound.** The speaker from PIT channel 2 gated by port 61h; the Sound
  Blaster's DSP fed by DMA into the same sink `wave16.c` uses; OPL2/OPL3
  FM from an emulator ("Still to choose").
- **Files and the sandbox.** Drives as w16's preferences give them; a
  program pledges before its first byte and unveils as w16 does.

## Still to choose

Each is the maintainer's; a mockup canvas carries the launcher's.

- **One binary or two**: `w16` learns MZ and `.COM` (NTVDM's one VDM),
  or a sibling `/bin/dos16` sharing the CPU and devices as a library.
- **DOS in the host or in the guest**: INT 21h in C (NTVDM, DOSBox), or
  a FreeDOS kernel booted inside (dosemu2). The host is recommended --
  it is what `file16.c` already is.
- **The shell for `.BAT` files**: a small one of our own (DOSBox's), or
  FreeDOS's FreeCOM (GPL).
- **The FM synthesizer**: Nuked-OPL3 vendored (LGPL-2.1, cycle-exact),
  or our own OPL2/OPL3.
- ~~**The launcher**~~ **Picked 2026-12-01: D2** ("DOS programs in
  Retro Launcher" canvas) -- the sidebar split into WINDOWS 3.X and
  MS-DOS sections, each with its own "All" and folders, the grid showing
  one system's programs, a DOS program's panel carrying its settings
  (speed, sound card, memory, scale, screen effect, drive C:) and "Open
  DOS prompt here". A `.BAS` file is an entry run through QBasic. Not
  picked: D1, one list with both kinds mixed; D3, a game folder as one
  entry with its start program and setup (Boxer's shape).

## Stages

0. **The format and real mode.** An MZ parser with its relocations and a
   `.COM` loader (fuzzed, as `ne.c` is); `w16 --info` for both; real mode
   in `cpu16` with host checks for its addressing, wrap and the IVT; the
   PSP; a NASM-built `hello.com` and `hello.exe` printing through INT 21h
   into a text window.
1. **Text programs.** INT 21h's console, memory (48h/49h/4Ah), EXEC and
   IOCTL; INT 10h's text modes and teletype; INT 16h; the PIC with IRQ0
   and IRQ1, port 60h; `B800` drawn with a CP437 font. Targets: MS-DOS
   6.22's EDIT, QBASIC and MSD.
2. **Graphics.** CGA, EGA and VGA planar modes, mode 13h and unchained
   mode X, the DAC, retrace from the timing. Targets: QBasic's GORILLA
   and NIBBLES, a mode 13h sample.
3. **Sound.** Speaker, Sound Blaster (DSP, DMA, IRQ), OPL. Targets: a
   NASM sample per device, then the games below.
4. **Protected-mode games.** DPMI 0.9 complete -- DOS memory,
   vectors, real-mode calls and the mode switch -- XMS, and the JIT on
   DOS/4GW's flat code. Target: DOOM's shareware DOS executable.
5. **The launcher.** DOS entries in Retro Launcher with their settings
   (speed, sound card, memory, display), last run and run card, from
   the mockups.
6. **Speed.** The JIT grown to 16-bit real-mode code, for the 286 and
   386 games that never left it.

## Testing

- **Host checks**: `cpu16`'s real mode against expected results; the MZ
  parser fuzzed.
- **A NASM sample per stage**, run by a ring-3 test with pixel and
  sound checks, so the corpus needs no foreign toolchain -- w16's
  `samples/` shape.
- **The reference machine**: MS-DOS 6.22 in QEMU, the base of w16's
  Windows 3.11 reference VM, compared side by side as w16's standing
  rule requires. MS-DOS's own programs are the maintainer's, local only;
  anything shipped for tests is NASM-built or freely licensed (FreeDOS).

## Not planned

- Booting DOS itself (IO.SYS, real-mode drivers from CONFIG.SYS) and
  raw INT 13h disk writes.
- Windows 3.x's own enhanced mode started from DOS: w16 runs Windows
  programs directly.
