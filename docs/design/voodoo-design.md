# A 3dfx Voodoo Graphics card for DOS programs

**Status: Built**

A staged plan for the roadmap item "DOS: a 3dfx Voodoo 1 for Glide games
(Tomb Raider's 3Dfx build)". Picked 2026-12-11: the SST-1 chip emulated
in w16's own C, driven by the game's own `glide2x.ovl`, MAME's code as a
behaviour reference only; the design and stage 1 that day. **STAGES 1-3
-- the card on the PCI bus, its memory window, the registers Glide's
start-up reads, its picture, triangles and textures -- ARE BUILT
(2026-12-11): Tomb Raider's 3Dfx build reaches its title and plays its
demo.** Stage 4 (speed on the ASUS) is built too (2026-12-12): 10.9 to
20.4 frames a second there, then 27.7 once a status read stopped
waiting for the drawing and the clear and the filter got cheaper.
Stage 5 has begun (2026-12-12): a snapshot keeps the card, a swap
waiting for the retrace and the writes queued behind it included, and
Descent II's 3Dfx build plays (its opening movie at full speed on the
ASUS, a level ~25 frames a second there once the CPU's waits for the
card passed emulated time), and so does Carmageddon's (no change
needed; its races ~13 frames a second on the ASUS, card-bound on twice
Tomb Raider's pixels a frame). The pixel loop is compiled for each mode
those three games draw most (2026-12-12): on the ASUS Carmageddon's
race 11 -> 18 frames a second, Descent II's level 26 -> 54. Screamer 2's
plays too (2026-12-26), 35 frames a second in a race on the ASUS, and
four demos for the card run there at 16 to 35.
Redguard's plays too (2026-12-26), 21 frames a second in its first level
there. No game of the picked set needed a second TMU or `lfbMode`'s 32-bit
and depth formats, so neither is built.

## The findings that shape the plan

**The fixture is 3dfx's own driver, not a wrapper.** Tomb Raider Gold's
eXo set (`saunaos-other/tombraider`, `TOMB3D/`) ships `glide2x.ovl`, a
DOS/4G DLL with 3dfx's PCI library inside (`pciFindCard`,
`pciMapPhysicalToLinear`, MTRR calls). It scans the bus through ports
CF8h/CFCh itself, maps the card's 16 MB through DPMI 0800h, and from
then on writes the chip's registers. `glide2x_emu.ovl` beside it is the
same file byte for byte.

**That DLL only loads under an extender running at ring 0.** Its Watcom
start-up asks INT 21h 35E9h for a PSP and a flat selector and refuses
anything that is not a writable segment starting `CD 20`; failing that,
it accepts only CPL 0, where it uses DOS/4G's own flat selectors 20h
and 28h. Under a DPMI host DOS/4GW runs at ring 3 and hooks every
vector itself, so the overlay stops at "Run-time library initialization
failure: DLL load aborted." -- before any Glide code. Real DOS with
HIMEM.SYS has no DPMI host and DOS/4GW switches to protected mode
itself; so does DOSBox, which has none either. w16 runs an extender's
own switch at CPL 0 since 2026-12-07 (`dos-design.md`, "The program's
own protected mode as built"), but always answered INT 2Fh 1687h --
Comanche's NovaLogic extender relies on that under HIMEM. Hence a
fourth memory manager, **HIMEM, no DPMI host** (`dos_manager=nodpmi`),
picked 2026-12-11 over a separate DPMI row and over taking DPMI from
HIMEM itself.

**The rasteriser is most of the work whichever shape is picked.**
Glide passthrough (DOSBox-X's option, OpenGlide's and nGlide's idea:
the overlay replaced by a stub that traps each call) saves the PCI bus
and the chip's registers, not the pixels, and misses a game with Glide
linked in. The hardware shape costs little more and runs every DOS
Glide game.

## What real systems do

- **86Box and PCem** emulate the SST-1 (and later chips) at register
  level and run the guest's own Glide; their rasteriser is MAME's
  lineage, with a recompiled pixel pipeline per render state.
- **DOSBox Staging and DOSBox-X** carry MAME's older Voodoo code (GPL
  there); Staging renders on worker threads, DOSBox-X also offers
  Glide passthrough to the host's OpenGL.
- **MAME** (`src/devices/video/voodoo*.cpp`, BSD-3-Clause, Aaron Giles)
  is the reference for the chip's behaviour: the register table, the
  FIFO and the pixel pipeline's order.
- **Windows** ran DOS Glide only in DOS mode; on Windows itself Glide
  games now go through wrappers (nGlide, dgVoodoo2) -- the call shape.
- **Linux** had Glide for Linux over `/dev/3dfx`, the hardware shape
  with a kernel helper mapping the card.

**SaunaOS follows 86Box in shape and writes its own C**, as the rest of
w16's DOS machine is: the SB16, the VGA and the CD-ROM are each
emulated hardware the program's own driver drives, not calls trapped.
MAME's code is read, not copied; the spec (3dfx's "SST-1 Graphics
Engine" r1.61) where MAME is silent.

## The machine

- **The memory manager.** `HIMEM, no DPMI host`: HIMEM's real mode, no
  EMS, and INT 2Fh 1687h unanswered, so a DOS extender switches by
  itself (DOS/4GW, DOS/32A, PMODE/W); a DJGPP program needs its own
  CWSDPMI, as on real DOS.
- **The 3D card setting** (`dos_3d`, Retro Launcher's "3D card" row and
  the DOS window's Machine menu): None by default, or 3dfx Voodoo
  Graphics. A program without the card pays nothing: no PCI device, no
  second device window.

## The card

- **On the PCI bus.** Configuration mechanism 1 (CF8h as a dword
  address latch, CFCh-CFFh its data) and the PCI BIOS (INT 1Ah B101h,
  B102h, B108h-B10Dh), both reading one table of functions
  (`pci16.c`): a host bridge at 00:00.0 (Intel 440FX's IDs, as DOSBox
  and QEMU give) and the card at 00:0B.0 -- vendor 121Ah, device 0001h,
  revision 2, class 000000h (a pre-2.0 device, as 3dfx's reports), BAR0
  16 MB prefetchable memory. `initEnable` is configuration register
  40h, `busSnoop0/1` 44h and 48h.
- **Its 16 MB window** is the arena's top 16 MB, taken once a process
  (`lin16_take_top()`), so BAR0's address is that linear address: a
  raw-switch extender's flat segments reach it, and DPMI 0800h hands it
  back unchanged, as for the VESA frame buffer. 0-4 MB registers
  (chip mask in address bits 10-13), 4-8 MB the linear frame buffer,
  8-16 MB texture memory (write only).
- **`cpu16`'s device windows are two** (`cpu16_set_mmio()` takes a
  slot): the VGA's planes and the card. The callbacks take the access's
  width, so a dword store to a register is one register write, not four
  bytes; the VGA still sees bytes. Translated code leaves its block for
  an access in either window, as for the VGA's alone. An x87 load or
  store in a window goes through a bounce buffer: Glide writes the
  floating-point vertex registers with `FSTP`.
- **The chip** (`voodoo16.c`): an FBI with 2 MB of frame buffer and one
  TMU with 2 MB of texture memory -- the common 4 MB board. A write
  takes effect at once, except behind a `swapbufferCMD` that waits for
  the retrace: then it and every FIFO'd write after it (all but the
  0x200 block's init, video and DAC registers) queue, as the chip's
  memory FIFO holds them (64K entries; full, or an LFB read, does the
  swap at once), and `status` says busy until the swap is done and the
  queue has run. Run at once, Glide's clear for the next frame went
  into the buffer about to be shown: Tomb Raider flashed black, its
  3dfx splash first (found on the ASUS, 2026-12-11). `vRetrace` and
  `status`'s bit 6 count from emulated time at 60 Hz, and the pending
  swaps `status` reports count each swap as it arrives. The DAC answers Glide's detection as
  an ICS5342 does (MAME's values), through `fbiInit2` when `initEnable`
  bit 2 remaps it.
- **Its picture.** `fbiInit0` bit 0 selects the card's output over the
  VGA's (the pass-through cable). While set, the window shows the front
  buffer at `videoDimensions`' size, through the CLUT (identity unless
  the game loads a gamma table) as 5-6-5 colour; the status bar names
  the mode "3dfx 640x480".

## Stages

1. **The card on the bus, its window, its start-up, its picture**
   (BUILT 2026-12-11). The memory manager and the setting; PCI; the
   two-slot window with widths and the x87 bounce; the registers,
   `status`, `vRetrace`, the DAC, `fbiInit0-4`, `videoDimensions`,
   `clutData`; the LFB in 16-bit formats (`lfbMode` 0-2, 15, front or
   back buffer), `fastfillCMD` (clip rectangle, colour and depth),
   `swapbufferCMD`; the picture. Proof: a host-check program that finds
   the card both ways, reads its registers, fills, writes the LFB and
   swaps -- its pixels read back from the window; and Tomb Raider's
   3Dfx build past `grSstQueryHardware`.
2. **Triangles without textures** (BUILT 2026-12-11, `voodoo16_raster.c`).
   `triangleCMD`/`ftriangleCMD` with
   the Voodoo's own setup (12.4 vertices, 12.12 colours, 20.12 Z, the
   gradients the program wrote), Gouraud, depth (Z and W, the
   functions), alpha blending and test, fog (table and alpha), chroma
   key, the 4x4 and 2x2 dithers, the clip rectangle, `fbzColorPath`'s
   colour combine without the TMU. In the pipeline's order as MAME has
   it. Proof: pixel-exact host checks against hand-computed spans
   (`dos16_check voodoo`, `tools/w16/voodoo_cases.c`). Two places it
   departs from MAME on purpose: the colour and Z iterators always
   wrap (fbzColorPath's clamp, bit 28, is the Voodoo 2's -- the SST-1's
   register is 28 bits), and fog's (fog - colour) x blend keeps its
   sign until the end, where MAME clamps it to 0-255 first, so black fog
   darkens nothing.
3. **Textures** (BUILT 2026-12-11, `voodoo16_tmu.c`). The TMU: every texture format (8-bit, 16-bit, NCC
   tables, the palette), mipmaps and LOD from the W gradients,
   perspective correction, point and bilinear filtering, clamp and
   wrap, the texture combine. Proof: host checks, then Tomb Raider's
   title and a level drawn -- its ring of items over the title picture,
   then Demo Mode's levels, the same picture its software-rendered
   build (`TOMBRAID/`) draws, down to an item edge-on under Lara's eye.
   A combine that passes the texel through (Tomb Raider's: other
   zeroed, local added) skips the arithmetic, MAME's identity case --
   a third of the whole run's time.
4. **Speed on the ASUS** (BUILT 2026-12-12: Tomb Raider's 3D from
   10.9 to 20.4 frames a second there). Measured first: `w16 --stats`
   gained a `3d card:` line (frames, triangles, pixels a second, the
   drawing's time), and `dos16_check --record-3d` with `voodoo-replay`
   a deterministic benchmark whose hash of every frame proves a change
   left every pixel as it was. Then, in order of what they bought:
   - **The picture taken only when it can have changed** (a
     generation the card moves on a swap, a draw into the front buffer
     or a video register): taking and comparing 640x480 every 10 ms had
     been a quarter of the run.
   - **A render thread** (the window's; `dos16_check --3d-thread`):
     every FIFO'd write through a lock-free ring, a swap at the retrace
     parked on the retraces the CPU thread's clock counts, `status`
     settled to "done, or parked behind a swap" -- Glide's counted poll
     loops ran out while a thread woke; since the next step, only a read
     that polls -- and anything else read, an
     init or video write, or the ring full waiting for the chip (a
     parked swap let go). Drawn on the CPU thread, a frame froze the
     emulated clock for as long as it took and the game took that for
     its frame time: 10.9 to 17.4.
   - **A cheaper pixel**: the fetch and combine inline in the pixel
     loop (`voodoo16_fetch.h`), the bilinear lerp two channels a
     multiply, the dither a table, the small helpers inlined -- 94 to
     75 cycles a pixel on the dev host, the same hash.
   - **A big triangle's rows on two threads** (24 rows and more; the
     odd rows to a helper, which never share a pixel with the even
     ones, so each pixel sees its triangles in order): 75 to 46 cycles
     a pixel on the dev host, 17.4 to 20.4 on the ASUS. Its counters
     its own: written each pixel beside the other thread's, they shared
     a cache line and the split bought nothing.
   - **A status read answers the chip as it is, unless it is a poll**
     (2026-12-12): Glide reads `status` for FIFO room about 1,500 times
     a frame, and each read had settled -- waited for the render thread
     to finish all it held -- so the game's next frame started only
     once this one was drawn. Only a read with no write since the last
     (a poll loop, which Glide's counted ones are) settles now. Measured
     first with `--stats`' new lines (the CPU's waits for the card, its
     thread parked or idle, frames by retraces and by drawing time):
     80 s of the title and Demo Mode on the ASUS, 23.9 to 27.1 frames a
     second, frames two retraces long 68% to 82%, four and longer 213
     to 25, the render thread's idle time a third of what it was.
   - **The clear a row's pattern, the filter SSE2** (2026-12-12): fastfill
     worked the dither out per pixel through `dither()` with a bounds
     test each; it now works out a row's four columns once and copies
     them. The bilinear filter's three byte-lane lerps became one SSE2
     pass with each channel a 16-bit lane, truncated per stage as
     before. A Tomb Raider replay (`voodoo-replay`, the same hash) 9.18
     to 8.12 s on the dev host; on the ASUS 27.3 to 27.7 frames a
     second, frames two retraces long 84% to 85%. A divide two at a time
     before a run of pixels was slower (9.25 s): the core overlaps the
     divides already.
   Not taken: sixteen span copies specialised on four flags (slower --
   the copies stopped the fetch being inlined); rows dealt among two or
   three helpers (slower than one on the dev host, 55 and 49 cycles a
   pixel against 46: each triangle waits for the slowest thread); and
   drawing on past a swap at the retrace into the old front buffer, the
   frame on screen shown from a copy until the retrace (a triple-buffered
   card's look): 22.0 against 21.2 frames a second on the ASUS, inside
   one run's spread of the next, so not worth leaving the chip's order
   for -- then, with drawing the limit; taken in another form 2026-12-26
   (Screamer 2 below).
5. **Snapshots and the rest.** The card's state in a snapshot -- BUILT
   2026-12-12: `voodoo16.c`'s `VOOD` section holds the chip's
   registers and tables, its frame buffer and texture memory, and a swap
   still waiting for the retrace with the writes behind it, saved as
   they are rather than done early (the render thread is waited for
   until it is idle or parked at that swap; restored, the swap goes
   back into the ring with the retraces it had left). A second TMU
   (Voodoo boards with 2 MB per TMU), `lfbMode`'s 32-bit and depth
   formats, and the remaining Glide games -- picked 2026-12-12: Descent
   II, Carmageddon, Screamer 2 and Redguard, each pulling in what it
   needs.
   - **Descent II** (2026-12-12, eXo's set, the 3Dfx patch release 6,
     `d2_3dfx.exe` with Tomb Raider's `glide2x.ovl`, byte for byte):
     needed no new chip feature -- the title, the movies, a level, sound,
     save and restore and a snapshot of the card run headless with
     `--manager nodpmi --3d voodoo` and 32 MB (16 MB runs out loading a
     level). Its movies write each 16-bit pixel into the LFB, which made
     three costs show that Tomb Raider never met: each store left its
     translated block (now called out from inside it, `w16-jit-design.md`);
     the render thread, asleep on an empty ring, was woken by a lock and
     a signal for every write and slept again after (now only by a
     command -- a triangle, a fast fill, a swap, a NOP -- every 256th
     write, each millisecond and before the CPU waits on it: 86Box's
     FIFO thread wakes the same way); and `ring_w` shared a cache line
     with the `ring_done` the render thread stores after each write. A
     PIT delay loop's CLI and STI left their blocks too, and once it ran
     cheaply full speed's pacing raised the count to millions on it
     (`docs/decisions/gui-w16.md`). ASUS: the opening movie 100% speed,
     ~95 pictures a second; a level ~10 frames a second, the CPU held to
     ~5 MIPS there by the pacer. Then a status poll that would wait
     waits to the end of the machine's millisecond at most, and the CPU
     thread's waits for the card pass as much emulated time, counted
     halted (`pc16_stall()`, `docs/decisions/gui-w16.md`): the level
     11.6 -> ~25 frames a second at 100% of real time, the card drawing
     ~88% of it (card-bound), and Tomb Raider 27.3 -> 28.2. The
     briefing movie before a level measured ~68% on both builds -- the
     measuring script's open `{until}`, which rendered the whole picture
     every millisecond the movie wrote it; it looks every 10 ms since,
     and the movie runs at 100%, ~93 pictures a second.
   - **Carmageddon** (2026-12-12, eXo's Max Pack, `Voodo2C.exe` with
     the same `glide2x.ovl`): needed nothing -- the logos, the intro
     movie, the menus, a race with sound, save and load run headless as
     Descent II does, with its CD. The game polls key state once a
     frame, so a key script's typed key (30 ms) is missed: it holds them
     (`{d28}{w150}{u28}`). It picks its intro movie by the clock, so a
     script that times its keys falls out of step on another machine;
     one that waits on the screen's pixels (`{until}`) does not. ASUS: the
     intro and menus at 100%, the movie ~20 pictures a second; a race
     ~13 frames a second at 100% of real time, the card drawing ~78% of
     the wall clock (card-bound): a race frame is ~630k pixels against
     Tomb Raider's ~300k, ~88 cycles a pixel headless. A `--record-3d`
     begun from a snapshot first writes the card's state as restored
     (`VOODOO16_REC_STATE`, read back by `voodoo16_replay_state()`), so a
     race is benchmarked without recording the 3 minutes before it.
   - **The span compiled for each mode a game draws most** (2026-12-12,
     MAME's shape; `voodoo16_modes.h`, `docs/decisions/gui-w16.md`): the
     pixel loop is one inline function of the five mode registers
     (`span_impl()`), instantiated once per listed mode with them as
     constants -- GCC folds every switch of the pipeline -- and once
     generic; a triangle picks its span by an exact match of all five.
     Replayed on the dev host, the same hashes: Carmageddon's race 86 ->
     54 cycles a pixel, Tomb Raider 72 -> 48, Descent II's level 102 ->
     65; the table covers 99.9%, 98.8% and 99.9% of their pixels. ASUS,
     same scripts: Carmageddon's race 11.1 -> 18.2 frames a second,
     Descent II's level 25.7 -> 53.7, Tomb Raider 28.3 -> 29.1 (its own
     limit is 30) with the card drawing 77% -> 52% of the wall clock.
     `voodoo-replay F --generic` lists a recording's modes by pixels,
     each a line for the table; `w16 --stats` says what share of the
     pixels drew compiled. Measured on the way: a span loop four pixels
     a pass (SSE, masks for the tests) beat the compiled scalar one by
     only ~7% on Carmageddon's main mode -- the per-pixel texel and
     table reads are the cost, not the arithmetic -- and an earlier
     attempt that fixed only the pipeline's on/off switches gained
     nothing, because the colour combine, fog and blend were not inlined
     into the loop and so could not fold.
   - **Screamer 2** (2026-12-26, eXo's set, `S2_3DFX.EXE` with the same
     `glide2x.ovl`): needed no new chip feature -- the intro, the menus,
     a race, the pause menu and its CD player run headless with
     `--manager nodpmi --3d voodoo --mem 32`, C: holding `S2\` and the CD
     in D:. Its keys are held, as Carmageddon's. A colour-keyed texture's
     edge shows a fringe of the key's colour, as the bilinear filter
     mixes it on the chip. On the ASUS the intro's race drew 7.8 frames a
     second, and three things held it, found in this order:
     1. None of its modes was compiled: six lines in `voodoo16_modes.h`,
        99% of a race's pixels, 70.6 -> 38.6 cycles a pixel on the dev
        host, the replays' hashes the same. 9.3 frames a second.
     2. The CPU waited 44% of the time while the card was idle more than
        half of it. It polls the chip ~47 times a frame, each a wait for a
        few triangles, and `settle()` looked again after a 20 us
        `nanosleep()`, which SaunaOS rounds up to a millisecond. The
        render thread wakes it now as it goes idle or parks
        (`cv_settled`): 1.02 ms a wait -> 0.07. 15.6 frames a second.
     3. Glide streams its textures, ~75,000 stores a frame, each handed to
        the interpreter: 41% of the CPU thread. A translated MOV into the
        card's window is one call now (`jit16_card_store()`,
        `w16-jit-design.md`). 21.3 frames a second.
     4. The texel fetch was a call from each compiled span, its texture
        mode not folded: inlined, and the bilinear filter's lerps one
        multiply each, 39.7 -> 35.5 cycles a pixel on the dev host, the
        replay's hash the same.
     A race ran at 29.3 there then, at 100% of real time, 91% of its frames
     exactly two retraces long and the card's thread parked 8 ms of each.
     5. The render thread does a swap up to one retrace early and draws on
        (`swapbuffer()`), as a triple-buffered card would. 31.9 frames a
        second. No third buffer and no copy: the window takes its picture
        at a retrace only, so an early swap shows no sooner, and `mu` keeps
        one from landing while the picture is copied.
     6. `status` no longer waits for the drawing at Glide's idle checks: it
        tells the program of a chip that draws in no time, busy only while
        a swap waits for its retrace (`shown_wait()`). Reading pixels or
        any other register back still waits. 35.1 frames a second.
     An i7-6700 runs the race at 50.0, which looks like the game's own
     ceiling: its card's thread is idle 11 ms of each frame. Tomb Raider
     keeps its 30 on the ASUS, 449 of 450 frames two retraces long (398
     before). What is left on the ASUS is the drawing, 21 ms of 28.
   - **Redguard** (2026-12-26, eXo's set, `RGFX.EXE` with the same
     `glide2x.ovl`): needed no new chip feature -- the title, the opening
     film, five of its maps, the book menu, saving and loading run headless
     with `--manager nodpmi --3d voodoo --mem 64`, C: holding `RED3DFX\`
     and the CD in D:. Two things it needed were DOS's, not the card's: a
     name past 8.3 cut to it, and INT 1, 3 and 4 in segment 0070h
     (`dos-design/machine.md`). The pink haze is the game's own fog: the
     sky's is a ramp of c86464, the world's its `FXART\FOG.INI`. Ten of
     its modes are compiled: 88 to 100% of the pixels of eight recordings,
     a third off the cycles a pixel (78 -> 52.5 in the first level), the
     replays' hashes the same. On the ASUS, at 100% speed: 21.4
     frames a second in the ship level and 18.3 in a palace scene, 12.9 and
     9.9 before the translator's code got cheaper (`w16-jit-design.md`,
     "Less code for the same instructions"); the card draws two thirds of
     the time in the ship level and a third in the palace.
     TRAP, found by making it faster: at about one start in eight the game
     died in its first film ("INT 10h has no handler"), one in twenty
     before. Glide loads a field of a vertex the game never set, so its
     value is whatever the stack held; while Glide polled `status` for FIFO
     room, every interrupt came in that one loop, and what the extender's
     handler left at that depth read as a signalling NaN with the exception
     unmasked. So the ring holds eight FIFOs' worth and `status` always
     shows room, and what keeps a program near the card is
     `voodoo16_hold()`: two swaps ahead, it gets a tenth of each
     millisecond, wherever in its code it is. `voodoo.asm`'s frames never
     waited for check both; 404 starts at as many CPU speeds since,
     none ended this way, and Tomb Raider keeps its 29.5.
     Its keys: a film's chapter ends at each Esc, F12 is its console
     (`load N` is map N), Enter is lost while a page turns, and an Esc
     while a level loads opens the menu behind a black picture, which a
     second Esc closes.
   - **Four demos** (2026-12-26: Shortcut, Fucktory, Trip, Dimension;
     DOS/4GW and Glide, under `nodpmi`): none of their modes was compiled,
     and each draws 73 to 90% of its pixels in one or two. On the dev host,
     the replays' hashes the same: 136 -> 84 cycles a pixel, 69 -> 41,
     81 -> 50 and 87 -> 50. Two things besides the table:
     1. A blend by source alpha at full alpha is the colour itself, so a
        compiled span skips it (Shortcut 91 -> 84). TRAP: dither
        subtraction takes a full-bright channel of the pixel below past
        0xFF, which adds one: those still blend. The first version missed
        that, and `dos16_check voodoo` goes red on it.
     2. On the CPU's side SAHF is translated and the x87 stays live across
        the card's window (`w16-jit-design.md`).
     3. A span keeps what a pixel's fetch worked out for the next one
        (`struct voodoo16_near`): the mipmap level's size and place, and the
        four texels, the same as the pixel before's for 31 to 76% of the
        pixels; no log2 for a texture of one level; the dither's row found
        once. 11 to 22% off the drawing on the dev host. The generic span
        keeps nothing, so `dos16_check voodoo` compares the two.
     Frames a second on the ASUS, 28 s from each one's start; the last two
     columns are one session's, old and new in turn, and runs of one build
     hours apart differ by up to 3:
     | | before | modes and blend | with the CPU's side | that again | with 3 |
     |---|---|---|---|---|---|
     | Shortcut | 12.9 | 18.3 | 19.9 | 18.5 | 20.5 |
     | Fucktory | 24.5 | 30.5 | 33.1 | 29.9 | 34.6 |
     | Trip | 11.1 | 15.9 | 16.3 | 15.9 | 16.2 |
     | Dimension | 11.5 | 27.0 | 26.6 | 23.3 | 32.7 |
     Then the CPU's side, and Trip's three missing modes (99% of its pixels
     compiled, 95 before). Second by second, Shortcut waits for the card in
     its first 15 s (drawing 94% of the time, 24 to 26 frames a second) and
     for the emulated CPU after 20 s (5 million instructions a frame, ~14);
     Trip waits for the CPU, a good part of it polling the card. Constants
     and floats stored into the card's registers no longer go through the
     interpreter, and a MOVSD is done in its block (`w16-jit-design.md`).
     On the ASUS, old and new in turn, twice, within 2%: Shortcut 19.1 ->
     22.6 frames a second, its frames of more than four retraces 68 -> 3;
     Trip 15.9 -> 16.9.
     A game's missing modes are in its `.3dmodes` file after it ends
     (`docs/commands/w16.md`).

## The speed budget

Tomb Raider draws 640x480, a frame of ~300k pixels with overdraw near
two, bilinear-filtered and perspective-correct, at the 30 frames a
second the PlayStation version ran -- ~18 million textured pixels a
second. A straightforward C pixel loop costs 40-80 host cycles a
filtered pixel; the ASUS's Broadwell at ~2.2 GHz is 30-55 million a
second on one core, the CPU emulation already taking most of another.
So the game is playable on one thread with little margin, and the
second thread (stage 4) is the plan rather than a maybe. Measure first:
`w16 --stats` gains the card's pixels and triangles a second.

**Measured on the dev host (i7-11700) once stage 3 drew:** headless,
`dos16_check run` takes 28 s for 70 emulated seconds of Tomb Raider (20
of FMV, then the title and Demo Mode), and in perf the drawing --
`triangle()`'s inlined span loop, the texel fetch, the dither, the
texel reads -- is about 60% of it.

**Measured on the ASUS the same day** (`w16 --stats`, 300 s from the
intro's FMVs through the title and Demo Mode, in a window): 297.5 s
emulated, 99% of the wall clock, 17.6% of it idle, 15.5 pictures a
second over the whole run. So the game keeps real time on one thread;
what stage 4 still has to measure is the frame rate in 3D alone, which
this average mixes with the 15-frame FMVs.

**Stage 4's measurements on the ASUS** (2026-12-12, 120 s of the title
and Demo Mode, `w16 --stats` read twice and subtracted): drawing on the
CPU thread, 10.9 frames a second, drawing 45% of the wall clock and the
picture-taking 24%; with the render thread, 17.4; with the cheaper pixel
and the split, 20.4, the drawing ~29 ms a frame. Tomb Raider swaps at
the retrace, so a frame over 33 ms waits for a third: the next step to
30 is a frame under that, every frame.

## What it does not do

- No Voodoo 2, Banshee or Voodoo 3: Glide 2's DOS games target the
  Voodoo Graphics, and later chips change the register map and add the
  command FIFO.
- No SLI, no TV out, no MTRRs (`pciSetMTRR` finds no free one and Glide
  carries on).
- No Glide passthrough: the program's own overlay always drives the
  chip.
