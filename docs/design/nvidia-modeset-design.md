# Mode setting on an NVIDIA GM20x (the GTX 970)

**Status: Partly built**

All five steps are built: `nvidia_display.c` drives the card and changes its
mode on request. A full-screen game asks through the compositor
(`docs/decisions/gui-compositor.md`, "A game's own screen mode is borrowed").

For the roadmap's "A retro games PC on a CRT": DOS games in their own video
modes on the i7-6700 PC, whose CRT hangs off the GTX 970 through a DisplayPort
to VGA adapter. What the card and the monitor said is in that track's details
(`docs/roadmap/details/gui-retro.md`).

## What others do

- **Linux (nouveau)** sets modes on this chip without NVIDIA's signed
  firmware, which only the 2D and 3D engines need. Its files are MIT and are
  the reference here: `nvkm/engine/disp/gf119.c`, `nv50.c` and `gm200.c` for
  the engine, `dispnv50/head907d.c` for the commands.
- **Windows and Linux without a driver** stay on the firmware's framebuffer
  (Basic Display Adapter, efifb), as SaunaOS does today (`vesafb`).
- SaunaOS follows nouveau's sequence and leaves out what one monitor on one
  output does not need: overlays, cursors, multi-stream, HDMI, link training
  while the link already carries enough.

## How the card changes a mode

There is no register to write a timing into. The driver writes COMMANDS into a
ring in memory (the core channel's push buffer): the head's totals, blanking,
sync, pixel clock and picture size, then UPDATE. The card checks them and stops
three times to ask the driver for the parts it does not do itself (the
supervisor interrupts, `gf119_disp_super()`):

1. the output about to be let go: run the video BIOS's "off 1" script;
2. "off 2", then the pixel clock's PLL, then the video BIOS's "on" script for
   the new clock, the clock divider and the DisplayPort packing (watermark,
   blanking symbols);
3. the last "on" script.

So a mode change needs the channel, an answer to the three stops, the PLL
arithmetic, and an interpreter for the video BIOS's scripts, or proof that the
ones for this output do nothing a kept link needs.

## The steps

Each ends in something seen on the machine, and each may be the last: the
fallback is the Intel graphics.

1. **Read the timing and the monitor.** BUILT 2026-12-30
   (`nvidia_readout.c`, `kernel.nvidia_read`).
2. **Read the rest, still changing nothing on the screen**: the video BIOS
   image, the PLL's present numbers, the core channel's state. BUILT 2026-12-30
   (`kernel.nvidia_read bios`; the findings are below). The image is worked on
   on the development host, never committed (it is NVIDIA's).
3. **The same mode again.** Take the channel over and set 800x600 at 85 Hz
   anew. BUILT 2026-12-30 (`nvidia_mode.c`, `kernel.nvidia_mode same`): 34
   commands taken, the readout the same before and after. Nothing in the timing
   changed, so the card made no stops.
4. **640x400 at 70 Hz**. BUILT 2026-12-30 (`kernel.nvidia_mode 640x400`): all
   three stops answered, 70.09 Hz by the registers and 69.9 measured, and the
   CRT showed the top left of the 800x600 desktop, whose framebuffer it still
   reads. The DisplayPort link was left alone and stayed up.
5. **A display driver**: `set_mode` behind `display.h`, only modes inside the
   monitor's limits, and `vesafb` when anything is not as expected. BUILT
   2026-12-31 (`nvidia_display.c`): the probe reads alone, the monitor is asked
   once the clock runs, and the modes come then. 800x600, 1024x768 and 640x480
   from Settings, and the VGA sizes by `kernel.nvidia_mode`, all seen on the CRT.

## What step 5 found

- **The ring goes round.** The channel is started once and every change after
  goes into the same page, back to its start by a jump: 19 changes in a row.
- **1024x768 at 75 Hz blinks**: every other refresh comes out dark. A phone's
  video shows it, the light changing at exactly half the refresh rate and in no
  other mode. Either sync polarity does it; 70 Hz at that size does not, nor
  75 Hz at 640x480. It is 60.0 kHz of the monitor's 61, so a timing from the
  table keeps 5% below the line limit. The cause is NOT established: the
  adapter, the monitor and the pixel clock (78.75 MHz) are all open.
- **640x480 at 85 Hz came out taller than the glass**; at 60 and 75 it fits. A
  CRT keeps a size setting per mode. 75 Hz is the most picked unasked.
- **The adapter does not always answer in the 2 ms nouveau gives a request.**
  About one read of the monitor in six failed on it; with a longer wait and the
  request repeated, none of 60.
- **The framebuffer is not the picture.** `screenshot --scanout` was right in
  every mode, the blinking one too: only the glass, or a video of it, shows
  what a CRT shows.

## What steps 3 and 4 found

- **The firmware's channel is not stopped first.** It never reports that it has
  (state 5 in `0x610490` bits 16-19); ours is started over it, as nouveau's first
  driver for the family did (Linux 3.5, `nvd0_display.c`). Today's nouveau
  resets the whole display engine and trains the link anew, which this avoids.
- **`plan` and `plan400` are the dry run**: every command and register write
  beside what the card holds now, and nothing sent. It showed the dither
  command's other number on this class (`0x4a0`, not `0x490`) before the card
  could refuse it.
- **A trial arms its restart first**, from a shell on the machine
  (`sleep 22; reboot` in the background), then sets the mode, then reads
  `dmesg` over the network, which a black screen does not stop.

## What step 2 found

On the i7-6700 PC's card (an ASUS Turbo GTX 970), started by UEFI:

- **The clock.** VPLL0 is at `0x614140`: P 21, N 43, M 1, fraction `0x0800`.
  `gt215_pll_calc()` with the BIOS's limits (27 MHz reference, VCO 600-1200 MHz,
  P 1-63) gives the same four numbers for 56.25 MHz. For 25.175 MHz (640x400 at
  70 Hz) it gives P 47, N 43, M 1, `0x0a57`, which is 25.17498 MHz.
- **The output** is the DisplayPort connector on pads 1, link B, routed to SOR 1
  (`0x612488`), link rate 1.62 Gb/s.
- **Its scripts need no interpreter.** Both "off" scripts and the last "on" one
  do nothing here but clear bit 0 of `0x616600` (head). The "on" script copies
  the link's lanes and framing from `0x61c10c` into `0x616600`, loads the
  output's power sequencer (sixteen words at `0x61c040`) and sets bit 5 of VGA
  register CR E8h. The rest of it is for a laptop's built-in panel.
- **The channel is free.** The firmware has stopped it (put and get are 0) and
  the video BIOS does not own the display (`0x6100ac` bit 8 is clear). The
  armed state names its picture `core`, the firmware's own handle, so step 3
  needs an instance block, a hash table and a DMA object of its own.
- **The BIOS image** is read from the ROM chip (`0x300000`): a UEFI start leaves
  no copy in the card's memory.
- **The card has an analog output**, DVI-I (DAC 1), whose scripts are all empty.
  A passive adapter there would leave out DisplayPort altogether; whether the
  firmware lights it has not been tried.

## Rules

- **Never outside the monitor's limits** (`display_edid.max_hkhz` and its
  neighbours): checked in the function that sends the commands, not by its
  callers. A CRT can be harmed.
- **A failed change sends the mode before it again; past that only a restart
  helps**, so a trial of anything new arms one first.
- **On demand, never at boot** (`mode_not_kept` in `display.h`: a resolution
  picked in Settings is not stored), until step 5 has run on the machine for
  days.
- **Every wait is bounded**, and the log says which stop was reached.

## The case against

It is one card of one generation, and the CPU beside it has graphics SaunaOS
half drives already: the Intel way is less new code. It needs the BIOS changed
and the motherboard's VGA port, neither tried. The GTX 970 was picked first
because the picture is there today (2026-12-30).
