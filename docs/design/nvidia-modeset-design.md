# Mode setting on an NVIDIA GM20x (the GTX 970)

**Status: Partly built**

Step 1 (the readout) is built; the rest is planned.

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
   image, the PLL's present numbers, the core channel's state, whether the
   video BIOS still owns the display (`0x6100ac` bit 8). The image is worked on
   on the development host, never committed (it is NVIDIA's). Done when our
   PLL arithmetic gives the firmware's own numbers for 56.25 MHz, and the
   scripts for this output are listed command by command.
3. **The same mode again.** Take the channel over and set 800x600 at 85 Hz
   anew, all three stops answered. Done when the readout says the same before
   and after, and the picture is steady.
4. **640x400 at 70 Hz**, a test picture, back to the first mode after some
   seconds.
5. **A display driver**: `set_mode` behind `display.h`, only modes inside the
   monitor's limits, and `vesafb` when anything is not as expected.

## Rules

- **Never outside the monitor's limits** (`display_edid.max_hkhz` and its
  neighbours): checked in the function that sends the commands, not by its
  callers. A CRT can be harmed.
- **A failed step 3 or 4 leaves no way back to the firmware's mode but a
  restart**, so the machine restarts by itself after a trial nobody confirmed,
  and no trial is ever remembered across a boot.
- **On demand, never at boot**, until step 5 has run on the machine for days.
- **Every wait is bounded**, and the log says which stop was reached.

## The case against

It is one card of one generation, and the CPU beside it has graphics SaunaOS
half drives already: the Intel way is less new code. It needs the BIOS changed
and the motherboard's VGA port, neither tried. The GTX 970 was picked first
because the picture is there today (2026-12-30).
