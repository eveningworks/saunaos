# Roadmap details: The GUI

The long form of the open items in [roadmap.md](../roadmap.md)'s **The GUI**
section, each under a heading that is its item's title, and a new item's details
go here too -- except its w16, DOS and Retro Launcher subsections, which are
[gui-retro.md](gui-retro.md). [roadmap-details.md](../roadmap-details.md) is the
index over this folder.

### Desklets idle when nobody can see a change -- the host's work, not each plugin's

Picked by the maintainer 2026-12-20 for a session of its own, with one condition: universal, so a desklet's own code has as little of it as possible. Seen on the ASUS: covered wholly by Task Manager, desklets still use the processor. Measured there at 39be0a8a4 with a Clock, a Note and a System: the host took 0.65 s in about 22 s (3% of a core), toywm 0.18 s; whether they were covered at that moment was not checked, and the code does the same either way. Measure covered and uncovered, before and after, on the ASUS.

**1. No drawing while wholly covered.** Three gaps today: `wm_client_update_suspended()` (`wm_client.c`) says suspended only for a minimized window or a hidden VT, and `win_proto.h` says a window under others is NOT; `uapp.c` drops `WIN_EV_SUSPENDED` for any window but the main one, and the host has only secondary windows; the host never asks. The compositor already works out what is covered (`subtract_occluders()` in `wm_render.c`). So: the compositor sends it to a covered DESKLET, the toolkit delivers it per window, and the HOST keeps a redraw owed instead of drawing, drawn when any part shows again. `tick()` still runs, so System's graph has no gap. No plugin changes. Whether ordinary windows get it too is a wider question: every `on_suspend` user would have to be looked at. `udesklet.h` already claims `set_tick()` stops while the desktop cannot be seen; it does not.

**2. No frame that changes nothing.** The clock ticks every second with its seconds off, only so the minute is not late. Let the host line ticks up with the wall clock (a 60000 ms tick comes ON the minute): the clock then asks for 1000 or 60000, its one changed line. Every plugin gets the rest free: the host compares the finished ARGB frame with the last one and does not present an equal one, which saves the compositor's blur and copy but not the drawing.

**3. Sleep until the next tick.** The host wakes every 250 ms (`TICK_MS`) to look at its clocks. Wake at the earliest `tick_due` instead, or not at all with none; lined-up ticks (2) make the one-second desklets share a wakeup.

**Not in it:** redrawing only the part that changed (the second hand) -- the most to gain while visible, and the easiest to get wrong. Decide after measuring 1-3.

**Tests:** a covered desklet's frame count stands still and moves again once uncovered, with a partly covered one as the control; a clock without seconds draws once a minute and on the minute; the host's wakeups counted with `pmon`.

### A faster GUI suite

Measured 2026-12-08: 173 tools, ~7,100 tool-seconds, ~920 s at 8 guests;
a guest boots to the desktop in ~4 s and idles at 5-8 % of a core, so
the time is in the tools. The input cache (BUILT, `docs/decisions/workflow.md`)
skips what did not change; a change to the kernel, toywm or `libs/ui`
still runs all of them, which is what the other three items are for.

- **The fifteen slowest tools** -- w16, sdlwindow, saver, hoversweep,
  browser, shotopts, uterm, sysupdch, paint, placesmenu, glass, anim,
  settings, dos16_window, crashview: ~31 % of tool time. Start from a
  `gui_regress.py --sleep-profile` run, replace fixed waits with waits on
  what is asserted. The slowest one is also the run's floor.
  **Profiled 2026-12-19** (today's slowest fifteen, `-k` each): 791 of
  1,680 s asleep on the main thread, nearly all of it polling on real
  guest work; the guessed waits found went (see the status line). Left
  are three that wait on GUEST time with nothing to ask: hover_sweep's
  0.7 s past the tooltip delay per app (~27 s), the screensaver's 1.5 s
  for debris to land, w16's `settle(6.0)` past a program's 4 s timer.
  Each needs the guest to say so (a tooltip-armed flag in `gui state`).
- **A quick tier** -- ~25 tools chosen to cover the toolkit, the WM and the
  main apps, run on every change; the full suite at a release and
  overnight. A RUNNER header key (`tier`) rather than a list kept apart.
- **An overlap report** -- per tool, which apps it starts and which widget
  ops it reaches (the cache's guest lists already say the first), so a
  merge or a drop is argued from a measurement.

### Desktop visual polish

- [x] **A display scale for the whole desktop.** BUILT 2026-10-29 from the "SaunaOS display scale" canvas (M1, S2): `display.scale` (Display > Screen, 100/125/150/175/200 as steps, a live `uui_scalesample` and the step recommended from EDID's size, or the width alone without one -- recalibrated the same day to the maintainer's 125% on both the ASUS and the X99; First-boot setup's Appearance page starts at it). fontd rasterizes at text size x scale and publishes the scale in its beacon; ring 3 multiplies a fixed pixel through `ugfx_px()` (radii, gaps, pads, the focus ring, the taskbar's height, resize bands, popup margins, desktop icons); the cursor takes its exact in-between set (`arrow@1.25x.qoi` .. `@1.75x`, the same day), else the nearest whole one; open windows grow by new/old, as Windows' WM_DPICHANGED suggests. **Strokes stay 1 px** -- the window frame and a control's border -- as Windows 11's window border does: the frame's 1 px is spelled `x + 1` / `w - 2` through the WM and the content-size protocol. Open: icon art above 64 px; window sizes remembered in pixels.

- [x] **A thin-at-rest scrollbar that costs no column.** DONE 2026-10-10 for the Terminal, the maintainer's ask the same day: at rest the 3 px thumb sits inside the margin, the grid takes the column back, and under the pointer the bar widens over the last column. Lists keep the reserved strip -- their rows run to the edge with no margin to hide a resting thumb in (`docs/decisions/gui-toolkit.md`, "Every scrollbar is one shared state in a reserved strip").

~~Basic image support~~ -- done: a BASELINE JPEG decoder in RING 3
(`userland/libs/media/uimg_jpeg.c`, behind `uimg.h`'s codec table), with
`/bin/imginfo` to inspect a file, `uui_image` to put one in a layout,
and Image Viewer to look at one. The kernel contains no image parser at
all and gained no syscall -- see `docs/decisions.md` on why this differs
from the font parser, which IS in ring 0. Arithmetic-coded, lossless,
12-bit and CMYK files are refused BY NAME (`-ENOTSUP`, with a sentence)
rather than half-decoded into a plausible wrong picture. Progressive was
in that list until 2026-09-16; see its own entry below.

What it is checked against, since a decoder tested against itself is
worthless: libjpeg, in three places. `tools/hostchecks/uimg_hostcheck.py` compiles
the same `.c` with the host gcc and compares ~180 generated images pixel
by pixel (worst channel difference 3, which is the level two conforming
IDCTs are allowed to differ by); `/tests/uimg_test` runs nine committed
vectors in ring 3, including the three refusals; `tools/tests/gui/imgview_test.py`
compares the FRAMEBUFFER against libjpeg's decode of the same file. The
host harness earned its place immediately -- it showed the first
version's chroma upsampling was visibly wrong (replication needed a
tolerance of 70; libjpeg's triangle filter brought it to 3).

Measured cost, since it decides whether a wallpaper is affordable: 97 ms
to decode 1280x720 under TCG, once, at desktop start.

~~Progressive JPEG~~ -- done 2026-09-16. SOF2 is decoded end to end:
DC-first and DC-refinement scans, AC-first and AC-refinement with
end-of-band runs, spectral selection and successive approximation, then
one dequantise-and-IDCT pass once every scan is in. That last part is
why it needed a COEFFICIENT BUFFER and could not be bolted onto the
sequential path -- a block's coefficients arrive across many scans and
nothing can be transformed until the last one. The arrangement is
libjpeg's and stb_image's.

Non-interleaved scans came with it and are the reason the change is
smaller than it sounds: every progressive AC scan names one component
and walks that component's own block grid (`ceil(dw/8)`, not the
MCU-padded width), and once that geometry existed the baseline
multi-scan files that used to be refused by name worked too.

Checked the same way as the sequential path: `tools/hostchecks/uimg_hostcheck.py`
now generates every image progressively as well, 137 of them, and
compares against libjpeg at the same tolerance of 3. It carries a
`--positive-control` that removes the successive-approximation
correction bit -- the one place a coefficient is adjusted rather than
assigned, and the bug that would leave a plausible, slightly wrong
picture. It reddens every judged progressive check and no baseline one.
The smooth-gradient images are excluded from that verdict on purpose:
they quantise to almost no nonzero AC coefficients, so the sabotaged
line is never reached and five of them decode identically without it.

~~EXIF orientation~~ -- done 2026-09-16. Tag 0x0112 out of the APP1
segment, applied AS THE PIXELS ARE WRITTEN rather than by rotating a
finished image (a second full-size buffer for a 16-megapixel photo is
64 MB nobody has to ask for). `uimg_info` reports the size as it will be
SHOWN, since the stored size is not a fact about the picture. libjpeg
deliberately does not do this and GdkPixbuf makes it a separate call;
every actual viewer applies it, and so does a browser, so this one does
too. All eight orientations are checked against Pillow's own
`ImageOps.exif_transpose`; seven of the eight go red if the tag is
ignored, the eighth being the no-op.

~~A JPEG encoder~~ -- done 2026-09-16, `userland/libs/media/uimg_jpeg_enc.c`,
filling the codec table's `encode` slot so `uimg_save("x.jpg", ...)`
works. Deliberately the plain textbook encoder: baseline sequential,
4:2:0, the Annex K quantisation and Huffman tables, the IJG's integer
forward DCT. No optimised tables, no progressive output, and no quality
knob -- `uimg_encode()` takes a format and no options, and one integer
does not justify inventing an options struct.

How it is checked is the part worth copying. Two comparisons, because
they fail differently: our decode of the file against LIBJPEG's decode
of the same bytes, at the decoder sweep's tolerance of 3 (two
independent decoders reading one bitstream must agree to a rounding
step); and how much the file LOST against how much libjpeg loses
encoding the same image at the same quality. The second is a comparison
rather than a threshold on purpose -- 4:2:0 at q85 moves a 3-pixel
checkerboard by 180 levels and that is the format working as designed,
so any absolute bar loose enough to pass it would pass real damage too.
Measured: within 0.17 mean levels of libjpeg across every pattern, and
file sizes within 5%.

~~Image Viewer decodes on a worker thread~~ -- done 2026-09-16. A
1280x720 JPEG takes 280 ms here and the window used to take no input and
repaint nothing for all of it. One decode at a time, and a request that
arrives during one is REMEMBERED rather than started beside it: arrowing
down a folder fires a request per row, and running them concurrently
would be N decoders competing for one CPU to produce N-1 pictures nobody
asked to see.

The measurement that shaped it: of ~9.9 ms on the host, the colour and
upsample pass is 54% and the IDCT 40%, so micro-optimising the decoder
could never have fixed this -- only moving it off the loop could. What
the decoder did gain is a flat-block IDCT shortcut (an all-AC-zero block
is one constant, which most blocks in a photograph are), worth
9.1-9.9 ms -> 6.6-7.3 and 340 ms -> 280 in the guest. It is BIT-IDENTICAL,
not an approximation, checked by decoding the whole sweep with and
without it and requiring byte-for-byte equality.

Proving the window keeps painting took three attempts and the first two
are the lesson. The layout log is DEDUPLICATED per frame, and a
mid-decode frame has exactly the rects of the one before it -- so "no
layout line between the two log lines" was green against working code.
Catching the "decoding..." status text in a screenshot is a race against
a 200 ms window whose flakes would be blamed on the app. What works is a
count the APP kept: it reports how many frames it painted while the
decode was in flight, and a synchronous decode paints none by
construction. The positive control for it found a real bug in the
fallback path -- `g_active` was published only after the thread started,
so a failed `pthread_create` decoded the image and then dropped it.

~~Real wallpaper images~~ -- done: `/usr/share/wallpapers` holds one
JPEG per background and two REGISTERED SETTINGS choose between them --
`desktop.wallpaper` (a filename stem, or `none`) and
`desktop.wallpaper.mode` (`fill`/`fit`). So `config set
desktop.wallpaper dusk` works from any shell, System Settings gets a row
with no edit to it, and Image Viewer's Desktop menu goes through the
same registry rather than writing a private key. The desktop notices
through the generation counter it already polls for `.desktop` files.
See `docs/decisions.md` for why the value is a NAME rather than a path,
and for the two GUI tools that had to start turning the wallpaper off.

~~Desktop icons are a letter in a tile~~ -- done: real artwork, in QOI
(the second codec, chosen for its ALPHA channel and its lossless edges
-- see `docs/decisions.md`), composited over the wallpaper at three draw
sites: the desktop grid, the Start menu rows and the taskbar buttons. A
`.desktop` entry's `Icon=` is a NAME resolved under `/usr/share/icons`,
a one-character value is still the old letter tile, and Crash Test ships
with no icon file on purpose so the fallback runs on every boot. The
artwork is drawn by `tools/gen/gen_icons.py` and ENCODED BY PILLOW, so
nothing in this repo writes the format its own decoder reads.

Two limits, stated rather than left to be discovered: one 64x64 master
is box-filtered to every size (freedesktop keeps per-size art because a
reduction loses the silhouette -- if a 20px menu icon ever looks mushy,
that is the fix and it changes only the lookup), and there is one icon
set, so the theme mechanism cursors have is not here yet.

~~Desktop icon repositioning/dragging~~ -- done, see the commit that added it: each icon now has real per-icon {col, row} state
(`apps/wm/desktop.c`'s `icon_col`/`icon_row`), draggable via a reusable
icon-grid + drag-session widget (`apps/ui/ui_icon_grid.h`) built with a
future file manager's icon view (Desktop productivity apps) as a second caller in
mind, not desktop-only. Positions persist across reboot in
`/etc/desktop.conf`, keyed by app name.

Per-icon desktop context menus -- BUILT 2026-09-10 for what has an
identity: a file icon (an entry of `/home/desktop`) offers Open, Cut,
Copy, Delete, a launcher offers Open. Rename and Properties followed on
2026-10-01 with the menu redesign: Cut, Copy, Rename and Delete are a
command strip, Rename edits the caption in place (a launcher's `Name=`),
and Properties starts the Properties app with the path.

More compositor work beyond `gfx_present()`'s dirty-pixel blit and the
cursor-sprite save/restore path -- partially done now, see
the commit that added it: `apps/wm/wm_render.c` computes a
SCENE-level damage region each frame (comparing each window's last-
rendered rect/visibility to its current one, plus explicit reports from
`bring_to_front()`/`close_window()`/desktop icon drag/keyboard input to
the focused window) and clips the whole repaint pass to it via a new
`gfx_set_clip_rect()` (`kernel/drivers/gfx.c`) -- a window move, resize,
open, close, minimize, restore, or z-order change no longer touches the
full screen. Redrawing everything within the damaged region, back-to-
front, is what makes this correct for overlapping windows without
needing separate "what got exposed" tracking -- confirmed directly via
QMP (dragged one window off another, the revealed area repainted
correctly with no stale pixels; see
`screenshots/2026-08-12/compositor-exposure-after-drag.png`). Two real
bugs found and fixed during that testing, not just inspection -- see
`docs/decisions.md`: the taskbar strip wasn't included in a window's
own damage (a stale taskbar button survived a close until the next
unrelated full repaint), and a thin sliver of a desktop icon's
selection-highlight (which draws 4px above the icon's own y) was left
behind mid-drag by a damage strip anchored exactly at that y with no
margin.

Phase 3 (skipping a window's draw call entirely, not just its pixel
writes, when it doesn't intersect the damage region) is done now too --
see the commit that added it: `wm_render_frame()`
(`apps/wm/wm_render.c`) tests each visible window's rect against the
frame's damage box and skips `draw_window_chrome()`/`on_draw()`/
`draw_resize_grip()` entirely for one that doesn't overlap, rather than
calling them and letting `gfx_put_pixel()` clip their writes away.
Doing this precisely enough to matter surfaced one real latent bug in
Phase 1+2's own damage reporting -- `bring_to_front()` (`apps/wm/wm.c`)
was only damaging the newly-promoted window's rect, not the
previously-frontmost window's, even though that window's titlebar tint
(focused blue vs. unfocused gray) changes too. Harmless before Phase 3
(that window's chrome still got called, just clipped away outside the
old damage box, and its tint pixels happened to be inside it anyway in
every case tested), it became a real visible bug the moment the call
itself started getting skipped -- fixed by damaging the
previously-frontmost window's rect too. Verified via QMP: opened two
non-overlapping windows, swapped focus between them via taskbar clicks
and confirmed both titlebar tints update correctly every time; dragged,
minimized, and closed windows and confirmed no stale pixels or missed
redraws anywhere -- screenshots in
`screenshots/2026-08-12/compositor-phase3-*.png`.

Still open: menu/taskbar-content-click/dialog redraws still fall back
to a full-screen repaint (no damage reported for those yet) -- a
natural next step, not attempted this round.

**A Quick Settings flyout.** The centred taskbar style was chosen from a
mockup that drew the network and volume icons as one hover target
opening one panel, as Windows 11's Quick Settings does. What shipped
keeps one target and one flyout per tray item in every style, because
there is no combined panel for the group to open -- `volume_popup.c`,
`network_popup.c` and `brightness_popup.c` are separate overlays. The
work is a panel that hosts their controls (the sliders already live in
`tray_slider_popup.c`) plus a tray item that stands for several; the
styles themselves need nothing.

### Cursor themes as one file per shape holding every scale -- Xcursor's and Windows `.cur`'s shape

Put on the roadmap 2026-12-16, after the settings declarations became a
file per namespace (c4afee64b), as the next pile of small files. A theme
under `data/cursors/<theme>/` is a descriptor per shape plus a QOI image
per scale (1x, 1.25x, 1.5x, 1.75x, 2x, 3x) -- seven files a shape, 91 a
theme, 546 for the six shipped (2026-12-16), each under a 4 KiB block.
Xcursor stores ONE file per shape with every size inside (the loader
picks the nearest), and a Windows `.cur`/`.ani` likewise holds several
sizes; neither has a file per size. The SaunaOS shape would be the
descriptor's keys and the scales' images in one file per shape (or one
per theme, if nothing ever loads a single shape alone). Touches
`tools/gen/gen_cursors.py`, the reader the WM and Settings' gallery share
(`toywm/cursor_theme.c`, `base/ucursor`), `check_layout.py`'s staged
source, and a theme loading in a handful of opens instead of 91.

### Virtual desktops -- Windows 11's Task View, KDE's; a window belongs to one, the taskbar shows the current one's

Put on the roadmap 2026-10-06 (not scheduled). Each window carries a desktop number (or "all"),
a switch hides one set and shows another, and the taskbar lists only the
current desktop's windows, which is Windows 11's default. Ctrl+Super+
Left/Right is Windows' binding. Alt+Tab should then
answer "this desktop" first.

### Night light: a warm tint on a schedule -- KDE's Night Color; the Intel pipe's gamma table, the compositor elsewhere

Put on the roadmap 2026-10-06 (not scheduled). On the Intel driver, the pipe's gamma table
costs nothing per frame; on virtio-gpu and a bare framebuffer the
compositor multiplies the final frame, which is a per-pixel cost to
measure first. A colour temperature, a schedule (fixed times, or sunset
from the timezone's city), and a tray toggle.

### Focus stealing prevention for a raise -- `WIN_REQ_ACTIVATE` and `_OWN` still bring a background app's window forward

Put on the roadmap 2026-12-19 with the attention work. `wm_focus_admit()` decides only for a NEW window; a background process raising one it already has goes straight through `raise_window_at()`. Windows refuses `SetForegroundWindow` by the same rule as a new window; the same check would apply, with a single-instance app's second launch (which holds a token) still allowed.

### A bell in a background Terminal tab marks the tab -- Konsole's bell icon; today only an unfocused window's button lights

Put on the roadmap 2026-12-19. `uvterm` sets `bell_rang` per session, and the Terminal asks for attention only while its window is unfocused; Konsole shows a bell on a background tab, which `uui_tabs` has no mark for yet.

### The genie and squash minimize effects toward a taskbar on the top or a side -- they fall back to scale there

Put on the roadmap 2026-12-19 with the edge track. `ugfx_blit_genie()` pours a window DOWN into a button below it, and squash collapses onto the strip's top edge; with the strip elsewhere both would fold into one row short of the button, so `effect_for_edge()` (`wm_anim.c`) picks scale instead. KWin's Magic Lamp bends toward any edge: the genie's band would run along the strip's axis.
### More desklets: a weather and a calendar desklet

Put on the roadmap 2026-12-19 with the first three desklets (`docs/design/desklets-design.md`). A weather desklet needs a forecast source reached over the network, which no part of SaunaOS fetches yet; a calendar desklet is the tray calendar's month (calendar_popup.c) as a plugin. Also: `desklets_test.py` finds the strip's buttons from the host's geometry at the screen's scale, because a desklet reports no widget map (`WIN_REQ_WIDGET`) -- a map would let it ask.

### A Network desklet -- each card's traffic over the last minute, its address and link

Put on the roadmap 2026-12-19 at the maintainer's request. The tray's network flyout and Task Manager's network page already read the counters it graphs.

### The System desklet's processor graph per core -- a setting, as Task Manager's Logical processors

Put on the roadmap 2026-12-19 at the maintainer's request. QUERY_CORELOAD already answers per core (sysmon.c sums them); a `cores=total|each` choice row in sysmon.desklet, each core a small graph in a grid as `top`'s strip.

### A Disk usage desklet -- how full each mounted volume is, not only the root

Put on the roadmap 2026-12-19 at the maintainer's request. QUERY_FSINFO lists every mount (`df`'s source); the System desklet shows `/` alone.

### A Disk activity desklet -- reads and writes per second, each disk

Put on the roadmap 2026-12-19 at the maintainer's request. Needs per-device byte counters read without waking a disk -- check what Task Manager's disk page queries before adding one.

### Tabs in the Note desklet -- several notes in one card

Put on the roadmap 2026-12-19 at the maintainer's request. Each tab its own `note-<k>.txt` in the desklet's folder; the tabs along the card's top, drawn by the plugin (the toolkit's tab strip is a window's).

### The Note desklet's text menu -- Cut, Copy, Paste, Select all on a right-click over the text

Put on the roadmap 2026-12-19 at the maintainer's request. The toolkit's shared edit menu (ui/uui_editmenu.h) is what every text field offers; over the text the Note would open it, and the desklet's own menu (Settings, Edit widgets, Add widget, Remove) stays on the card's margin -- or the two merge, the edit rows first.

### The Note desklet's colours -- a sticky-note yellow and others, its own ground beside the looks

Put on the roadmap 2026-12-19 at the maintainer's request (the first mockups' option B drew one). A `colour=` choice row in note.desklet -- yellow, green, pink, blue, or the look's -- the plugin asking the host for a ground of its own (an ABI field), with dark ink on it in every look.

### The wheel scrolls the window under the pointer, focused or not -- Windows 10's and KDE's rule

Put on the roadmap 2026-12-19. toywm sends the wheel to the focused window (wm.c's key loop), the older Windows rule; Windows 10 ("Scroll inactive windows when I hover over them", on by default) and KDE send it to the window under the pointer. Desklets already take the wheel under the pointer (`wm_desklets_wheel()`), because a widget on the desktop is rarely focused.

### Accessibility

Put on the roadmap 2026-10-06 (not scheduled). Nothing here was planned before. What exists
already: a huge pointer size, a switch for the WM's animations, and a
focus ring that Tab moves. What is missing is below, each in the shape
both Windows and KDE ship.

- **Magnifier**: the compositor scales a region of the final frame
  around the pointer or the focused control (KWin's Zoom), so no app
  takes part.
- **High contrast**: a palette on the theme object, checked against
  WCAG's 7:1, which Theme switching makes possible.
- **Filter keys**: sticky modifiers, a slow-key delay and a bounce-key
  window, in the input core so a PS/2, USB and virtio keyboard all get
  them (X11's AccessX is the same three).

### A layout engine for the GUI

Every widget position in `apps/` is arithmetic somebody worked out by
hand. That's why windows can't be resized: the numbers are baked into
each app's draw function, so there's nothing to recompute. It's also
why `docs/decisions.md` has an entry about `gfx_draw_string()` not
clipping, and a follow-up about the same bug one axis over -- both are
what happens when a widget's size is a constant rather than something
derived from its content.

Placed before the apps that would use it (Desktop productivity apps's file manager,
control panel and image viewer) for the obvious reason: writing three
more apps' worth of hand-computed rectangles first, then converting
them, is strictly more work than having the engine first.

Scope is a box model, not a browser. Stack children in a direction with
spacing and padding, let a child grow into leftover space, propagate
minimum and preferred sizes up from the leaves. The piece that makes it
real is teaching `apps/ui/` widgets to *report* a preferred size instead
of being handed a rectangle -- today the caller decides and the widget
obeys, which is precisely the coupling that prevents resizing.

Two decisions worth making deliberately rather than by accident. **A
window's minimum size should fall out of its content's minimum**, not be
a guessed constant, or resizing just moves the clipping bugs somewhere
new. And **immediate-mode versus retained**: the WM already redraws from
scratch each frame, so recomputing layout each frame is the option that
matches how everything else here works -- worth confirming that's still
true when the time comes rather than assuming.

Convert Calculator first. Its grid is pure arithmetic today, it's
`multi_instance` so two windows can be compared side by side, and if the
engine can't express a uniform button grid it can't express anything.

**The WM's `desktop.c` and `uopen.c` onto `lib/uappentry`** (2026-10-02).
Four programs read `/usr/wm/applications`: the WM's `desktop.c`, `uopen.c`
(Exec= by stem, Handles=), Task Manager and Crash Reports. The last two
moved to `lib/uappentry` (read one entry, walk them, find by `Exec=`, on
`uconf`) when it was written; the WM's loader and `uopen.c` move when each
is next touched (CLAUDE.md, "fix as touched"). `uopen.c` needs `Handles=`,
which the struct does not carry yet -- add the field then, not before.

### Runtime font loading & text metrics

**Most of this shipped on 2026-08-20** -- `userland/libs/media/ttf.c` parses and
rasterizes a TrueType face in fixed point, `kernel/drivers/font_face.c`
is the `/usr/share/fonts` registry, `fontface`/`fontsize` switch face and
size (any size, not just a baked one), and text is MEASURED through
`gfx_char_advance()`/`ugfx_char_advance()` rather than multiplied.
`docs/decisions/drivers.md` and `docs/decisions.md` carry the
reasoning; what follows is only what is still missing, and why each piece
is where it is.

**The atlas ceiling was the one that limited the feature, and it was not
a font problem.** A runtime atlas rasterizes exactly the set
`tools/gen/genttf.py` bakes -- ASCII 32-126 plus Latin-1 0xA0-0xFF -- so
DejaVu Sans Mono's other ~3,000 glyphs are not in it. That set is
deliberate and is the same one everywhere, which is what makes an atlas a
drop-in for a baked variant. **Ring 3 is past it** (UTF-8 step 1,
2026-10-28): `ui/ugfx_glyph.c` rasterizes any other character on first
use from the face's own `.ttf`. The kernel console still draws the baked
set -- the UTF-8 migration's step 4.

**Weights are blocked by there being one active face.** `font_face.c`
holds one selected face and one atlas per size of it, so `-Bold.ttf` can
be *chosen* as its own face but cannot be drawn BESIDE the regular one --
no bold window title, no emphasised label. That is the same gap as
"multiple faces live at once, selected per widget", and weight is its
first real caller: a `uui_label` that could ask for bold would justify
the API, where "an app might want a different font" never quite did.

**Hinting: BUILT 2026-11-16.** A light, vertical-only autohinter
(`media/ttf_hint.c`), FreeType's latin autohinter in light mode cut down;
why this shape and not the font's own instructions, and why sRGB and
grayscale: docs/decisions/gui-drawing.md, "Small text: our own light autohinter,
blended in sRGB, grayscale only". `tools/dev/font_compare.py` draws it
beside FreeType's.

**Kerning** (`kern`/`GPOS`) matters now that the interface face IS
proportional by default (`liberation-sans`, 2026-09-14): `AV` and `To`
sit visibly wrong without it, and every measurement chokepoint applies
it. This entry said "nothing on the desktop uses a proportional face by
default" for as long as that was true and one commit longer.

**Moving the parse out of ring 0** is the security item, and it is not a
font task. A `.ttf` is untrusted input being parsed in the kernel -- the
surface Windows spent a decade of GDI CVEs on before Windows 10 moved it
to `fontdrvhost` -- and `ttf.c` is bounds-checked throughout because of
it. Actually moving it needs a way to hand a rasterized atlas from a
ring-3 process to the compositor and the console.

**THAT BLOCKER IS GONE (2026-09-09).** This entry said the atlas needed
"shared memory this OS does not have"; the window-server migration built
it. An atlas becomes a named shm object the font process creates and
grants (`SYS_SHM_OPEN` / `SYS_SHM_GRANT`), which is the shape
`/bin/soundd` and `/bin/clipboardd` already use for a large buffer one
process produces and others read. What is still owed is the CONSOLE's
copy: ring 0 draws text before any ring-3 process exists, so the baked
tables stay as the boot font whatever happens to the session font.

**Composite 2x2 transforms** are skipped: a component glyph is placed by
its offset and drawn at natural size. Every accent in both shipped faces
is a pure translation, so nothing renders wrong today, and this is
recorded so that a face which DOES scale a component is a known
limitation rather than a mystery.

**Complex-script shaping** -- bidirectional text, ligature substitution,
combining marks -- stays out. It needs UTF-8 first, and pretending
otherwise would put a dependency here on something far below it.

Two bounds that are decisions rather than gaps, stated so they are not
mistaken for bugs. The atlas cache holds 8 entries / 4 MiB and REFUSES a
build past either, keeping the current size drawing rather than evicting
an atlas a client still has mapped. And the cell is measured with
`genttf.py`'s tightening formula so a runtime face at 14px matches the
baked 14px to within a pixel -- layout everywhere is font-derived, so
disagreeing would reflow every window the moment a face was selected. The
cost is the slight accent and descender clipping every fixed-cell
terminal font accepts.

### Desktop productivity apps

~~File manager app -- needs a proper filesystem API surface first~~ --
done 2026-08-23, and **the precondition this entry named had already been
met without anyone updating it**: `SYS_LISTDIR`, `SYS_FSTAT`,
`SYS_MKDIR`, `SYS_RENAME`, `SYS_UNLINK`, `SYS_CHDIR` and `SYS_LSEEK` all
shipped in the meantime, so the "fixed ad hoc calls" this warned about
were already gone. `docs/design/filemanager-design.md` is the full writeup: it
is a two-pane COMMANDER rather than an Explorer, because copy and move
between two visible directories need neither the clipboard nor
drag-and-drop, and this system has neither.

**The folder tree following the active pane was built and REVERTED**
(2026-08-30), and the reason is the design, not the code. Following
means expanding every ancestor of wherever the pane is; the existing
tree also lets you COLLAPSE a branch by hand and expects it to stay
collapsed. Those two are in direct conflict the moment you collapse a
branch you are standing in -- and the tree's own tests assert the
collapse half, so the follow turned two passing checks red.

KDE's Folders panel resolves it by moving the SELECTION up to the
branch you collapsed rather than undoing the collapse, and that rule is
the missing piece. The reverted attempt otherwise settled four
questions worth keeping: follow always (Dolphin's behaviour; Explorer
hides the same thing behind "Expand to open folder", off by default),
auto-expanded ancestors STAY open, the node and open-path arrays grow on
demand rather than at fixed caps of 96/24, and the tree expands to the
restored directory at startup rather than sitting collapsed at `/`
contradicting the pane before the window is touched.

Nothing is left of this entry: the icon view landed 2026-08-28 as
`UUI_FILEVIEW_ICONS` (a mode of `uui_fileview`, not a new widget),
reusing `api/icon_grid.h` for cell geometry and giving
`api/rubberband.h` the second caller it was shaped for -- the sweep's
selection is applied straight onto the marks the multi-selection work
had already put in the widget.

~~That filesystem API surface also needs seek~~ -- `SYS_LSEEK` exists,
and Doom (which needed it to read a WAD's lump directory) runs on it.

Desktop calendar: DONE 2026-08-24. A popup panel above the taskbar,
opened by clicking the tray clock, showing a month grid with today in
the accent, `<`/`>` paging and a title that snaps back to today
(`userland/apps/system/toywm/calendar_popup.c`). Days are not clickable -- there are no
events to select one for. The week's first column is the locale's
(`locale.week.start`, else the region's). Redesigned 2026-10-01 from
mockups: a clock card (time, long date, zone) on top, the neighbouring
months' days greyed to fill six rows, ISO week numbers where the locale
shows them, and a "Date & time settings..." link.

The plan here said "a reusable `widget_calendar` piece the same way
`widget_scrollback`/`widget_button` are", and that was stale twice over
by the time it was built: that widget set (`apps/ui/`) was deleted when
the desktop moved to ring 3, and the window manager hosts no `uui`
router at all -- it draws with `ugfx` like `start_menu.c` beside it. So
the grid is drawn by the popup, and a `uui_calendar` widget waits for a
second real caller. See `docs/decisions.md`.

Control panel window with pluggable "applets" (Windows-style) -- first
applet: display settings (font size + color theme), since both already
exist as the `fontsize`/`color` shell commands, so the applet is mostly a
GUI wrapper around logic that's already implemented and tested.

### Hex Viewer step 2: editing -- an undo log, overwrite and insert, and a decision about writing in place

The grid already owns a cursor, a selection and two columns, so typing
hex digits or text is a widget change; what is missing is the DATA side.
HxD and Okteta keep edits as a piece table over the unchanged file and
write on Save; insert or delete in the middle of a large file then means
rewriting everything after it, so Save needs either a temporary copy and
a rename, or a write-in-place path for overwrite-only edits. Decide that,
add the undo log (`uui_undo`'s shape, but for byte ranges), and widen the
sandbox's write unveil to the file being edited -- today it is the person's home
only.

### Hex Viewer: a raw disk or partition view -- needs a privileged raw block read; ring 3 has none

What HxD's "Open disk" does. There is no ring-3 path to a block device's
sectors: the partition calls (`SYS_MKPART`, `SYS_PARTEDIT`) take a
table's DESCRIPTION, deliberately never a raw sector (abi/syscall_abi.h
says why), and no call reads one. It needs a read-only raw block read
behind `PROMISE_ADMIN` (or a device a sandbox can unveil), after which the
viewer reads through a sector source in `urange`'s place and the MBR, GPT
and FAT decoders already describe what it shows.

### Paint: BUILT through text, layers, shapes, brush kinds, paste, selection and gradients

Put on the roadmap 2026-09-28; layout P3 and the whole v1 scope chosen
2026-10-14. **Stage 1 is built**: the window (`apps/apps/paint/paint.c`), the
tools (`apps/apps/paint/paint_tools.c`) over `media/upixel.h` and `media/upixundo.h`,
the two new widgets `ui/uui_paintcanvas.h` and `ui/uui_swatches.h`, a
vertical `uui_toolbar` for the rail, opening JPEG/GIF/BMP/QOI/PNG and
saving PNG/JPEG/QOI, Rotate and Flip, and "Edit in Paint" in the File
Manager. Left to build, in order:

- **Built since stage 1** (2026-10-14): New picture with size cards,
  Image > Resize and Canvas size (one dialog, two tabs, an anchor), the
  canvas's edge handles, the text tool with its floating font bar
  (`ui/uui_fontpick.h`), and Open/Save listing each format. The open text
  box edits like a field (`ui/uui_edit.h` over `ui/utextflow.h`), moves
  by its frame and wraps at a width set by a side handle.
- **Layers are built** (2026-10-14): the panel's Layers tab
  (`ui/uui_layerlist.h`) -- new, duplicate, delete, merge down, flatten,
  move, rename, hide, opacity, drag to reorder, all in one history --
  and `.ora` (`media/uora.h`) keeps them; PNG/JPEG/QOI save flat.
- **Text layers are built** (2026-10-14): a let-go box is a layer that
  keeps its words, face and colours, re-opened by the Text tool; a brush
  on it asks to make it pixels; `.ora` keeps the words.
- **Shapes are built** (2026-10-14, S2): line, curve, rectangle,
  rounded rectangle, ellipse, polygon, triangle, arrow and star on a
  floating bar with outline, fill, width and Smooth; editable by handles
  until let go.
- **Brush kinds are built** (2026-10-15, B1): the panel's row of
  Round, Square, Soft, Spray and Highlighter, each with its own size;
  Hardness for the soft brush and the eraser, Density for the spray,
  which keeps spraying while held still; the highlighter multiplies.
  Soft strokes are painted from one coverage buffer per stroke
  (`media/upixel.h`), so a stroke never darkens itself. On an EMPTY layer
  the highlighter has nothing to darken and lays its colour at half
  strength -- layer blend modes (a Multiply layer, `.ora`'s
  `composite-op`) are what would let it darken the layers below.
- **Selection is built** (2026-10-15, L1): the Select tool (M) and its
  bar -- Rectangle, Lasso, Magic wand with a tolerance; New / Add (Shift)
  / Subtract (Alt); marching ants and a light wash; every tool paints
  inside it; a drag inside moves it; Cut, Copy, Delete, Crop, Invert,
  Select all, Deselect, on a right-click too. The mask is
  `media/upixel.h`'s. Changing a selection is not an undo step.
- **Gradients are built** (2026-10-15, G1 and G2): the Gradient tool (G)
  with Linear, Reflected, Radial, Diamond and Conical, Colour or
  Transparency, Dithered, its ends draggable until let go; and the
  bucket's Solid | Gradient, filling the region a click would. The
  renderer is `media/upixel.h`'s, rendered once a frame however many
  motions arrive.
- **Polish is built** (2026-10-15): the brush's outline as the pointer
  (the system pointer hidden through `WIN_CURSOR_NONE`); an ellipse
  selection; selection changes in the history; the status bar's tool,
  size and selection panes.
- **Next**: a selection's own handles, to scale what is selected in
  place; an animated (marching) edge.
- **Stage 3, what is left**: a selection's own handles, to scale it in
  place.
- **Not v1**: zoom past the wheel's steps by a typed value; layer
  blend modes.

### Clock: timer, stopwatch, alarms through `soundd`, and a world clock over the timezone city list

Put on the roadmap 2026-09-28 (not scheduled). Windows' Clock and KDE's
KClock. An alarm must fire with the app closed, so alarms belong to a
small service (or init's timer), with the app only editing them.

### Solitaire (Klondike) beside Mines, its card art generated by a tool in `tools/`

Put on the roadmap 2026-09-28 (not scheduled). Drag-and-drop between
piles on `uui_canvas`, and card faces generated the way the icons are
(`tools/gen/gen_icons.py`), so there is no artwork licence to track.

### Disk Usage: a treemap of where the space went -- Filelight, WinDirStat; needs a treemap widget

Put on the roadmap 2026-09-28 (not scheduled). A scan of one mount, then
nested rectangles sized by bytes (WinDirStat's treemap; Filelight draws
rings instead), with the largest directories named and a click to
descend. The per-directory change counters (`SYS_FS_GENERATION_OF`) let
it rescan only what changed. The treemap is a `userland/libs/ui/` widget
with a second plausible caller in Task Manager's memory view.

### Syntax highlighting in Notepad -- KSyntaxHighlighting's shape: definitions as DATA files, C and Markdown first

Put on the roadmap 2026-10-06 (not scheduled). Kate reads a language from an XML definition
(contexts, keywords, regular expressions) rather than code per language;
a much smaller data format of the same shape keeps a new language a file,
not a rebuild. Needs a styled run per span from `utext`, which the
Markdown preview may already have shaped.

### GUI clipboard + drag-and-drop

The clipboard half is BUILT, and it landed differently from the sketch
this section opened with -- worth stating, because the sketch is what a
reader would otherwise plan the rest against.

**It holds FILES, not text, and the SERVER holds it.** The sketch said a
kernel-space buffer of plain text pasted by whichever widget has focus.
What the File Manager actually needed first was a set of PATHS, and the
buffer lives in the window server so a copy survives its source being
Force Quit -- which is the whole reason X11's selection-owner model is
considered a mistake and why Wayland's `wl_data_device` has the
compositor hold the data. `WIN_REQ_CLIP_SET`/`_GET`, `media/uclip.h`, and
`WIN_EV_CLIPBOARD` to say it changed. Text is still unbuilt and is a
second FORMAT on the same buffer, not a second buffer.

**Ctrl+C/X/V are the APP's keys, not the WM's.** Ctrl+C is INTR in a
terminal, so a compositor that grabbed it would break the shell; every
desktop leaves these to the focused client for the same reason.

What remains, and what each needs:

- **Text on the clipboard**, and paste into Notepad/Terminal. Typed
  formats first (`text` vs `files`), since a paste has to know what it
  is getting.
- **Drag-and-drop within one window** -- BUILT 2026-09-10 as a router
  session (`docs/conventions/INDEX.md`, `docs/decisions.md`): a row
  press past a threshold is a drag, empty space is still the band, a
  target highlights in the accent, move by default and copy with Ctrl.
  `filemanager_test.py` drives it with a confirmed row aim and a
  waypoint drag, and reads the drop through the shell's listing.
- **Drag-and-drop BETWEEN windows** -- BUILT 2026-09-10: `wm_dnd.c`
  carries the payload state, offers `WIN_EV_DRAG_OVER/LEAVE/DROP` to the
  window under the held pointer, and the desktop is a source and a
  target. The payload rides a DRAG SLOT beside the clipboard in the
  same page (`docs/decisions.md`), not the clipboard itself.
- **A clipboard history ring**, once there is more than one format. Built 2026-12-17 as clipboard history (Super+V; Taskbar and desktop shell).

### A Clipboard page in Settings: clipboard history on or off, and the list with Pin and Clear -- Windows' Settings > System > Clipboard

Put on the roadmap 2026-12-17, with clipboard history built. Windows' history is OFF until turned on there; KDE's Klipper is on. SaunaOS's is on, and nothing turns it off yet. The page would set a `clipboard.history` setting clipboardd reads (its sandbox-free session, so `/etc/settings.d` and the account's own), and list the entries with `ui/uui_cliplist.h`, the widget Super+V's panel draws them with.

### A copy marked not for the history -- Windows' ExcludeClipboardContentFromMonitorProcessing, KDE's x-kde-passwordManagerHint

Put on the roadmap 2026-12-17. A masked field never copies, so no password typed into SaunaOS is kept; a program that copies a secret on purpose (a password generator, a key) has no way to say "do not keep this". A flag on the page's commit, read by clipboardd's history, is the shape both systems have.
### The GUI in ring 3

**The goal**: apps as ring-3 processes talking a windowing protocol,
the way a real OS does it, instead of kernel-space C compiled straight
into `kernel.bin`.

**Three shapes were weighed. All three give ring-3 APPS** -- that is not
what separates them. The only real difference is whether the window
manager ITSELF also runs in ring 3:

- **A -- WM stays in the kernel.** Smallest change by far: the WM keeps
  calling `gfx.c`, `fs` and the keyboard driver directly, window
  syscalls get added, apps move out one at a time, every step ships.
  But ~5,000 lines of WM stay ring-0 forever (a WM bug is a panic, not
  a crashed app), and because the boundary is a pile of syscalls,
  moving the WM out later means rewriting every call site. A one-way
  door.
- **B -- WM moves to ring 3 now.** Real isolation, and what Linux does.
  But the WM currently *is* a kernel program: in ring 3 every one of
  those direct calls becomes a syscall or an IPC round trip, and it
  needs IPC, a userland C library, and a userland `gfx.c` + font before
  anything boots to a desktop again. A big-bang migration with nothing
  runnable in the middle -- the wrong shape for this project.
- **C -- build A, with B's boundary. CHOSEN.** The modularity actually
  wanted here comes from the PROTOCOL, not from the privilege level. If
  the WM and its clients only ever talk through a defined message
  protocol over a shared buffer -- never by calling into each other --
  the modules are already clean and swappable whether the server sits
  in ring 0 or ring 3. Every increment ships like A's; moving the
  server to ring 3 later becomes "swap the transport, port the gfx
  library" rather than a redesign. The extra up-front cost is one
  struct of function pointers, which is the same pattern
  `kernel/include/kernel/display.h`'s `display_driver` and the VFS
  backend probe already use here -- an applied pattern, not a new one.

**Step zero, and why it blocked everything**: `scheduler_tick()` used
to restore the kernel context only on a tick that found nothing
`SCHED_READY`, so a ready ring-3 process starved kernel code -- and
`wm_run()` is kernel code -- until every process exited. Done; see
the commit that added it and `scheduler.c`'s `ROT_KERNEL`
comment.

**What the current syscall surface is missing**, beyond that:

- **No mouse syscall at all.** The numbers stop at `SYS_CPU_INFO` (22);
  ring 3 can poll a key and nothing else. No event routing to a focused
  window either.
- ~~**No blocking wait**~~ -- done. A client parks in `SYS_WAIT_EVENT`
  and uses no timeslices at all. `SYS_READ_KEY` stays non-blocking (its
  contract is published and `echo.c` depends on it); new code should
  use the event API instead.
- ~~**One window per process at a fixed vaddr**~~ -- GONE. It survived
  as `SYS_WIN_CREATE`/`SYS_WIN_PRESENT` with one caller, its own test,
  and with the kernel compositing that window itself -- a title bar, a
  close button and a per-pixel blit through `gfx_*` from inside a
  syscall. Deleted 2026-09-08, the last GUI drawing in ring 0; the
  numbers are retired rather than reused. Clients use `SYS_WIN_REQUEST`.
- **4-process table, one 4KB stack page, no growth, no IPC, no
  `fork`/`exec`.**
- **Drawing lived in the kernel** -- half addressed. `userland/libs/ui/ugfx.c`
  now gives a client rectangles and real anti-aliased text, with the
  font mapped read-only from the kernel's own tables (`WIN_REQ_FONT`)
  rather than duplicated. What is still ring-0-only is `apps/ui/`'s
  WIDGET set, which is what a real app like Calculator is actually
  built from -- see the widget-port item above.

**ELF loader hardening belongs here**, not to a security milestone:
`elf_load()` is never told the file's size (`elf_run_from_fs()` has it
from `fs_read()` and discards it), so `p_offset + p_filesz` is
unbounded and `load_segment()` will copy out of identity-mapped
physical memory past the buffer into a page it then maps into
userland. `p_vaddr` is unrange-checked too, so a segment can claim the
stack or heap vaddr the runner maps afterwards. `PT_INTERP` is silently
ignored, and frames already mapped leak when a later segment fails.
There are no KTESTs for the loader at all. All of that is tolerable
while every ELF is one this build produced; it stops being tolerable
the moment loading ring-3 apps is the ordinary path.


## The GUI in ring 3

Run the desktop the way a real OS does: apps as ring-3 processes talking
a windowing protocol, not kernel-space C compiled into `kernel.bin`.
Chosen shape is **"kernel compositor, userspace-server-ready protocol"**
-- see the Details entry for the three options weighed and why this one.

**The apps half is done. The WM itself is not, and
`docs/design/wm-ring3-design.md` is the staged plan for finishing it** --
written 2026-08-16, five stages, each shipping on its own. Read it
before starting any item below; it costs the four kernel capabilities
that are actually missing and records what already exists (more than
this list implies -- a ring-3 process can already map the framebuffer,
and `vmm_map_user_page()` already takes an explicit address space).

**The consequence that is easy to miss:** all 20 GUI test tools drive
the WM through `apps/wm/wm_debug.c`'s `gui` commands, over the KERNEL's
serial console. A ring-3 WM cannot answer those, so the 280 checks that
are the only proof the desktop works have to move with it. The design
doc makes that its own stage, deliberately before the WM moves.
**Stage 3 did it (2026-08-16):** those commands now travel as TWP
messages over `struct win_transport`, and the whole suite passes with no
tool edited -- so the tooling has already crossed the boundary the WM
still has to.

**Stage 4's requirements are written (2026-08-17)** -- R1-R9 in the
design doc, measured from `apps/wm/`'s own call surface rather than
estimated, plus a 4a-4d sub-staging sketch and two forks settled in
`docs/decisions.md` (the WM owns the back buffer; the kernel restores
the text console when the WM dies). **There is a second easy-to-miss
consequence, and it is R5:** `debug_console_poll()` -- the drain for
that same serial wire -- is called from `wm_run()`'s loop, so while the
desktop is up the WM is what keeps the kernel's console answering at
all. Move it to ring 3 without giving ring 0 its own drain point and
every one of the 280 checks stops arriving.

**Stage 4a has started (2026-08-17): R4 and R5 are built.**
`SYS_FS_GENERATION` gives ring 3 the filesystem's change counter
(`userland/tests/fsgen_test.c`, 8 checks), and `scheduler_idle()`
(`api/scheduler.h`) makes the kernel the owner of its own idle work, so
the WM leaving ring 3 deletes a call rather than the console. Unifying
the four hand-rolled idle loops also fixed a live bug: the poll is not
re-entrant, and `dbg_dispatch()`'s `arg` points into `line_buf`, so a
serial command typed during a long `sh` overwrote the running one's
arguments.

**R1 landed the same day, so 4a is complete except R3.** The registered
compositor can be granted a writable, write-combining mapping of the
real framebuffer (`WIN_REQ_FB_MAP`) and publish a damage rect
(`WIN_REQ_FB_PRESENT`), owned by `kernel/proc/win_surface.c` and
revoked wherever the compositor role is cleared. R3 (the hardware
cursor and mouse bounds over TWP) is deliberately deferred to 4b: the
ring-0 WM calls `gfx_hw_cursor_*` directly and cannot exercise a
protocol cursor request, so building it now would add a path whose only
caller is a test.

      **This is now the ONLY thing between here and a 4K desktop**
      (2026-08-18). The address space was sized for one in the same
      change that made the heap lazy: `WIN_BUFFER_STRIDE` is 64 MiB, so
      a 3840x2160x4 buffer (31.6 MiB) has a slot, and the compositor
      region and framebuffer moved up to clear it. What is left is this
      item plus raising `WIN_CLIENT_MAX_W/H` -- and raising the caps
      FIRST would be worse than not raising them, since it turns a hard
      limit into an intermittent silent refusal: 31.6 MiB is 8192
      contiguous frames.

**Items, in full.**

- [x] ~~The kernel context is a scheduler participant, so `wm_run()` keeps drawing while a ring-3 process runs~~ -- done, see the commit that added it. Step zero: nothing else here works until this does.

- [x] ~~A blocking wait, so a GUI client doesn't spin-poll its whole timeslice~~ -- done, see the commit that added it. Blocking syscalls DESCHEDULE rather than wait in place; the naive version hangs after one event and the reason is now in `docs/decisions.md`.

- [x] ~~An event message format, and delivery to a ring-3 process~~ -- done: `abi/win_proto.h`'s `struct win_event` plus per-process queues and `SYS_POLL_EVENT`/`SYS_WAIT_EVENT`.

- [x] ~~Event SOURCES: route real keyboard and mouse input to the client that owns the focused window~~ -- done. The WM decides WHO an event belongs to (focus, hit-testing, z-order, all unchanged); the protocol decides what it says.

- [x] ~~Client windows in the WM's own window list, with real chrome, focus, z-order and a taskbar button~~ -- done, see the git history. `SYS_WIN_REQUEST` carries typed messages; `win_server.c` owns the memory half and `wm_client.c` the presentation half.

- [x] ~~**An app model for clients (`uapp`)**~~ -- done, stages 0 through 4; see `docs/design/uapp-design.md` for the design and what each stage actually landed, and the git history. The toolkit is **Toykit** (`userland/libs/ui/`), the protocol **TWP** and the server **TWS**. A ring-3 GUI app is now one `.c` file in `userland/apps/` with no Makefile edit: a `struct uapp_desc` and callbacks, all of them optional with a library default. Window behaviour became a property of the WINDOW rather than of a kernel-side `struct gui_app`, which is what unblocked `WIN_EV_RESIZE` -- defined since the protocol was written and never sent until stage 3. All six ring-3 GUI apps run on it and all are resizable, none containing any resize code. The acceptance test held: stage 3 changed zero lines in the clients that didn't opt in.

- [x] ~~**Growable client buffers.** `win_server.c` allocates a window's pixels with `pmm_alloc_contiguous()` and maps the whole thing up front, so a window's size is capped twice over -- by `WIN_CLIENT_MAX_W/H` and by `WIN_BUFFER_STRIDE`, the per-window slot in the client's address space. `WIN_BUFFER_STRIDE` is 64 MiB, enough for a 4K window; `WIN_CLIENT_MAX_W/H` was raised to 1920x1080 alongside the `bochs` modesetting driver, which is enough for a full-screen client at every mode below 4K and makes the WM's own screen-bounds clamp the effective limit instead. **THE CONTIGUITY HALF IS DONE (2026-09-08)** -- a window's frames are a nameless shm object and every mapping on both sides was already page-granular. This entry used to say that dropping contiguity "needs a way to map scattered frames into a contiguous KERNEL virtual range", and that was wrong: the only thing wanting a linear kernel pointer was `win_server_ops`'s `window_created(..., uint32_t *buf, ...)`, the ring-0 presentation layer that nothing has registered since the WM became a process. The argument survives it -- 2025 contiguous frames was a lot to ask a fragmented allocator for, and the refusal was silent and indistinguishable from a client declining. What is still owed is the rest: the buffer is mapped UP FRONT rather than on demand, and `WIN_BUFFER_STRIDE`'s 64 MiB per-window slot still caps a window below 4K. Related to Demand paging & shared memory's demand paging, and the natural time to do that half is alongside it.~~ DONE 2026-09-08: a buffer is a nameless-then-named shm object the CLIENT creates (stages 5a/5b), nothing is contiguous, and the per-window address stride is gone with the carved regions. What is left of the cap is `WIN_CLIENT_MAX_W/H`, now checked by `uapp_resize()` where the allocation is.

- [x] ~~Multiple windows per process: the protocol already carries window ids and `win_server.c` already tracks WIN_CLIENT_MAX per client, but `userland/tests/winclient.c` only ever opens one, so the path is untested with more.~~ DONE 2026-09-09: the popup surface is the second window of a process (`WIN_REQ_POPUP`), `uapp` keeps a table of `WIN_CLIENT_MAX` (8) surfaces indexed by slot, and `popup_test.py` opens two at once. The compositor never enforced the constant; it grows its list on demand.

- [x] ~~Move the transport from one-message-per-syscall to a shared-memory ring the client maps once. The message formats are already designed for it (no pointers, fixed layout) -- this is the step that makes the syscall count stop scaling with event rate.~~ DONE 2026-09-09 (stage 6b, `base/uwmchan.h`): every client REQUEST rides a per-client shm ring; EVENTS still come through the kernel's queue because input is the kernel's (`docs/design/winserver-ring3-design.md`, Out of scope).

- [x] ~~Force-close an unresponsive client~~ -- done. Not a timeout but a PING: `WIN_EV_PING`/`WIN_REQ_PONG` (xdg_shell's shape), answered inside Toykit's loop so no app contains ping code and an app stuck in its own callback correctly fails to answer. That distinction is the substance -- a client that REFUSES to close and one that is WEDGED are the same observation to a timer. Force Quit kills the PROCESS (`scheduler_kill()`), since dropping the window alone leaves a process drawing into an unmapped buffer. Covered by `tools/tests/gui/forcequit_test.py` (15 checks), which tests `winclient` (declines, keeps answering) against `hangclient` (stops pumping).

- [x] ~~Client-side window resize~~ -- done, as a configure/ack handshake rather than a size the server imposes: `WIN_EV_RESIZE` proposes, the client reallocates and acks. Landed in uapp stage 3 and touched ZERO lines in the clients that had not opted in, which was the acceptance test. Covered by `tools/tests/gui/uapp_test.py`.

- [x] ~~**Empty ring 0 of applications first**~~ -- done 2026-08-16 (design doc's stage 0). Notepad, Calculator and Terminal DELETED from the kernel now that the ring-3 versions ship and launch from the Start menu; About and UI Demo ported to `userland/apps/`; the checkbox, dropdown, listbox and text view deleted from `apps/ui/`. The design doc's claim that `apps/ui/` ends with no callers was WRONG and is corrected there: seven files in `apps/wm/` include it, so the rest of it retires with the WM in stage 4. **Task Manager and Control Panel deliberately did NOT move**: each needs a syscall ring 3 does not have (a process list, and `etc_config`), and stage 0 is defined as the stage that adds no kernel capability -- so they move in stage 4 with the syscalls they need, not before. Proven by `gui_regress.py` 13/13 with `uidemo_test.py`'s 28 checks now driving the RING-3 widgets.

- [ ] **Restore the About window's storage line.** The kernel-side About printed the filesystem backend and whether it persists (`fs_backend_name()`/`fs_is_persistent()`). This entry used to say the ring-3 port CANNOT, for want of a syscall; that stopped being true on 2026-08-20, when `QUERY_FSINFO` was added so `df` could stop being a builtin, and `sys_query_record(QUERY_FSINFO, 0, ...)` is all it needs. What is actually left is a LAYOUT change: the window's size callback derives from the widest line, so a new line means widening the window and re-checking that callback -- worth doing deliberately rather than as a side effect. `about.c`'s own top comment says the same. `df` reports both facts meanwhile.

- [ ] **Kernel command-line switches for the protections, not just `nokaslr`.** `multiboot_cmdline()` exists and kernel ASLR is its only user; `nowx`, `nonx`, `nosmap`/`nosmep` and a heap-debug switch would join it. The argument is not convenience, it is TESTING: proving a W^X or SMAP KTEST can go red currently means editing the kernel and rebuilding (see CLAUDE.md's positive-control note, and the session that read 132/132 green off a stale ISO), and a boot flag turns that into a launch argument the suite can run both ways. Two rules it has to follow, or it makes things worse: a disabled protection must be reported loudly (`dmesg` and `about`, as `nokaslr` already does with its note), and the affected KTESTs must SKIP with a reason rather than fail -- otherwise booting with `nowx` reddens six checks and the next session "fixes" the tests. Asked for 2026-08-16.

- [x] ~~**A Live-CD boot: run from the ISO with no disk.**~~ -- done 2026-08-16, all three stages in one pass. The ISO carries a TFS3 image as a GRUB module, a block-device layer sits between the filesystems and the disk, and a RAM device mounts the module. Two GRUB entries: the default prefers a disk and falls back to the image, `SaunaOS (live)` forces the image. Proven by `tools/tests/sweep/live_boot_test.py`, which boots with NO -drive and asserts a shipped binary runs -- "it booted" proves nothing here, since the kernel degrades to an empty RAM filesystem and still reaches a shell. The ASLR blocker was real and is fixed. Costs: the ISO is ~162 MiB because TFS3's minimum volume is one 128 MiB block group. See docs/design/live-cd-design.md's "What actually shipped".

- [ ] **Let TFS3 blocks-per-group vary for small volumes.** `bpg` is already a superblock field; both the kernel (`T3_BPG`) and `tfs3_writer.py` range-check it to exactly 32768, so the smallest TFS3 volume is 128 MiB. That is what makes the live image -- and therefore the ISO -- an order of magnitude bigger than the data in it. Touches a tested filesystem's geometry validation, so it wants its own pass with `fs_switch_test.py` and `tfs3_v1_test.py`.
- [x] **toywm's fixed tables of user data, grown on demand.** DONE 2026-10-23. The convention is `docs/conventions/INDEX.md`'s "Size it to the data". The desktop-entry registry was converted 2026-10-19; then the desktop's per-icon tables (grown together by `items_reserve()`, its folder listed by `ulistdir()`), the interned program identities (`wm_client.c`), and Close all's batch with the card that names what stayed (`close_batch.c`, `crash_notice.c`) -- and with them the rubber band's selection bitset (`base/rubberband.c`, shared with the File Manager) and the Leave page's batch. The desktop's Delete and thumbnail runs go through `base/uargbatch.h`, since a selection's paths outgrow one spawn's argv.

- [x] **Fixed tables grown on demand: ttys/ptys, shm, modules, config files, tosh's jobs, seven apps' lists, three finds.** DONE 2026-10-23, under "Size it to the data" (`docs/conventions/INDEX.md`). Kernel: the tty and pty tables (`TTY_MAX` 9 and `PTY_MAX` 8, kernel-wide, so the eighth Terminal tab on the machine got no shell), shm's objects and mappings (288 and 640, where every window buffer is one object and two mappings) and the module table (8) are `kslots` now; the config-file registry (24, most of them taken by the kernel's own) and its descriptor scan (16) grow, keeping a grown table's old array as kslots does. Ring 3: the Terminal's tabs (8) and tosh's jobs (8); Image Viewer (64), Video (200), the Audio Player (128) and Crash Reports (64) list a whole folder; Help sizes its pages (256), categories (32) and folders (16) to the manual; the WM's `wm_fs` asks `sys_stat()` instead of finding a path in its parent's first 64 entries; Notepad's Find (2048 marks), the Terminal's find (512 hits) and the File Manager's search (one `SYS_LISTDIR` batch) and folder tree (96 rows, 24 open folders) grow. `tools/tests/sweep/many_files_test.py` fills each past its old cap; the KTESTs for the kernel tables sit with their code.

- [x] **The fixed tables still left.** DONE 2026-10-28, under "Size it to the data". Grown now (`base/ugrow.h` unless said): Notepad's documents and its session file; soundd's clients and its namespace snapshot (the roster stays at the ABI's `SND_ROSTER_MAX` and logs past it); the tray's items; the taskbar's buttons, the windows behind its overflow button, Close all's list and the glide cache; a context menu's rows, sized before any submenu pointer is handed out; init's services, start order, edge matrix and status file, with `service` and Task Manager reading that file at its size; ld.so's objects, in blocks that never move because a `dlopen()` handle is a pointer into them; Log Viewer's sources (its 4000 LINES stay, a retention window over a ring, and the dropped count is logged); webnet's and the browser's downloads; the File Manager's operations and the undo journal's steps (`JOB_MAX`, `UFU_STEPS`); w16's queue, timers, resources and GDI objects (blocks bounded by the 16-bit handle space); Task Manager's desktop entries, bulk rename, update channels, the Terminal's shells and schemes, Character Map's families, the disk scan's disks and RAM volumes, smbfsd's shares, the `.ora` reader's layers, the browser's http hosts and sign-ins. Mirrored rather than chosen: the keyboard layout list (the setting value bounds it; the kernel's count of 8 is gone), fontd's face name (a setting value), a crash report's file name (a listing's 64), a disk's partitions (the kernel's `PART_MAX_ENTRIES`). Kernel, kept and now said: a config descriptor's `Path=` past `CONFIG_PATH_MAX` is logged. Tests past each old cap: `notepad_client_test.py` (17 tabs), `init_test.py` (70 services), `dyn_test` (30 objects), `ufileundo_test` (70 steps), `ora_hostcheck.py` (70 layers). Bounds that are NOT caps and stay: hardware (AHCI drives, NVMe namespaces, USB slots), rings (the crash, connection and remote logs), evicting caches (ARP, fragments, thumbnails; icons until 2026-12-08, when the cache grew), and the IRQ handler table, which interrupt context reads.

- [ ] **The ring-3 tables kept for now.** Each is reported when hit, and each needs more than a grown array. GRUB's entries (`UBOOTMENU_MAX` 16) and Boot Manager's rows and problems: `struct ubootcfg` is a VALUE type -- its text, line table and entries are copied whole (`g_cfg = g_disk`, `bootcfg`'s scratch) -- so growing the entries alone would alias them; it wants an owned type with a copy function, and its text and line limits with it. It reports "more than 16 entries -- the rest cannot be chosen here". Places and pins (`UPINS_MAX` 24, `UPINS_DEV_MAX` 32, `UUI_PLACES_MAX` 48): one change across `base/upins.c`, the `uui_places` widget's own row array and three File Manager files; a full list answers `-ENOSPC`. Paint's layers (`PAINT_LAYERS_MAX` 32): every undo step holds two stacks BY VALUE, so a grown stack needs shared, counted ones; Paint says "A picture holds at most 32 layers", and an `.ora` with more is refused by name. Remote desktop's trusted viewers (`UREMOTE_TRUSTED_MAX` 16): the list is one config value and `struct uremote_conf` is copied by value; a full list refuses the add.

- [x] ~~**Paths sized to fit in Notepad, Paint, Image Viewer, Music Player and Video Player -- fixed tables round 4, A2.** Track A (2026-11-26) made the shell, `ls`, `base/upath.h`, the desktop, Task Manager and the File Manager with its widgets size every path to fit (`upath_join()`, `getcwd(NULL, 0)`). These five keep a 256-byte path of their own (`notepad.c` "path too long for this editor", Paint's, `imgview`'s, `player`'s and `video`'s open/save buffers -- about 45 sites): a file deeper than that is REFUSED, never cut, so it is loud rather than wrong. Same shape as A: heap strings, the recent-files and playlist entries included.~~ DONE 2026-11-27: every path in the five is a heap string (`upath_join()`, `upath_dirname()`, `upath_set()`), Notepad's Recent list and session lines and the Video Player's seek-preview request included, and "path too long for this editor" is gone. What stays sized is a NAME, at the listing's `ULIST_NAME_MAX` -- which the Music and Video Players' rows had at 64, so a file with a longer name was listed and then could not be opened. `deeppath_gui_test` opens a 350-byte path in each and saves back from Notepad and Paint.

- [x] ~~**App lists that stop without saying so -- fixed tables round 4, B.** Found by the 2026-11-26 sweep (memory: fixed-tables-round-4). A rename box is a `uui_textbox` of `UUI_TEXTBOX_MAX` 128 (`uui_fileview.c`, `desktop.c`, `fm_modal.c`, the file dialog): a longer name is CUT and Enter renames to the cut name. The browser's sidebar shows the first `NS_MARKS_MAX` 256 bookmarks/history (`ns_marks.h`). The Recycle Bin: `utrash.c`'s `LIMIT_ITEMS` 512 fills BEFORE sorting, so the wrong items expire and `trash restore` says "not found"; `trash.c` lists 256, Settings' `set_trash.c` 8 bins; and an item's `bin`/`orig` are `UTRASH_PATH` 256, so a deeper file cannot be binned at all (`trash: ...: path too long`, found by `deeppath_gui_test`). The taskbar's group popup stops at `TB_GROUP_ROWS` 12 with no "and N more" (`wm_taskbar.c`). Settings' `MAX_CHOICES` 128 and First-boot setup's `CHOICES_MAX` 96 (`usetting_choices()` stops silently). Remote sessions 8 (`remote_log.c`, `remote_popup.c` `LIVE_MAX`, `set_remote.c` `SESS_MAX`); the volume flyout's 6 outputs; `WIN_CLIENT_MAX` 8 dialogs and popups per process (`uapp_surface.c`, `uapp_window.c`); init's `SVC_EXEC_MAX`/`SVC_ARGS_MAX` 64 (`Args=` cut silently); privd's `pw_dir` 256 (`accounts.c`). Also: `base/uappentry.h`'s `exec[96]` (an `Exec=` past it is cut) and `uconf.c`'s 200-byte line, which cuts a desktop icon's position key past ~190 bytes. Left by track A at boundaries these own (2026-11-26): `UPINS_PATH` 256 (pins, Quick access), `URECENT_PATH` 256, `base/uarchive`'s `out[512]` extract target and utar's buffers, `struct uopen_decision`'s `exec[256]`, and `URENAME_NAME` 64 (rename-many).~~ DONE 2026-11-26 (9c9952bc2 the bin, rename boxes, pins, recents, archives; d7d9b4425 entries, uopen, init, choices, sessions, browser, windows per process; 658d1837f menus scroll, the taskbar lists every window). Left as they are: `UPINS_MAX` 24 (it answers -ENOSPC, and `uui_places`' 48 rows hold the pins and the mounts), `URECENT_MAX` 100 (a policy: the oldest go), a display copy of a Name= past 255 bytes in Task Manager. The kernel's own 8 remote sessions and ramfs's 47-byte names went to C. The "200-byte line" in `uconf.c` was wrong: those two buffers are log lines, and a 245-byte key round-trips (`listcaps_test`).

- [x] ~~**IPC and kernel caps -- fixed tables round 4, C.** Found by round B (2026-11-26): `REMOTE_SESSIONS_MAX` 8 (`kernel/lib/remote_log.c`) -- ring 3 lists every session now, the kernel keeps 8; and `RAMFS_NAME_MAX` 48 (`kernel/fs/ramfs.c`), so a name in `/tmp` stops at 47 bytes where a disk takes 255 (a test fixture with a long name goes on the disk). A uchan server's `ring[64]` (`uchan.h`, "sized to the process table", which grows now) and `UBULK_PEERS` 64 (`ubulk.h`): the 65th client of toywm, privd, netd or init is never served and nothing logs it. `TCP_BACKLOG` 2 (`kernel/include/kernel/net.h`), not taken from `listen()`. `SOCK_QUEUE` 4 datagrams (`kernel/net/socket.c`; bytes are already bounded by `SOCK_RCVBUF`). `UNVEIL_MAX` 16 (`abi/sandbox_abi.h`): past it `media/uthumb.c` falls back to `unveil("/", "r")`, WIDENING the sandbox, though the entries are already kmalloc'd. `MOUNT_POINT_MAX` 64 (`abi/mount_abi.h`, a stale FS_PATH_MAX comment; `mount_syscalls.c` cuts silently). Tab completion's 48 candidates and 64-byte names and folder (`api/completion.h`, shared with tosh). `setting.c`'s `CHOICE_FILE_MAX` 8192. The tty's `TTY_CANON_MAX` 256 (`kernel/tty/tty_internal.h`): a canonical line longer than that is DROPPED whole -- Linux's is 4096 -- found by `deeppath_test`, whose long command line was lost when typed before tosh's editor had the terminal back. And `QUERY_PROCPATH_MAX` 252 (`abi/query_abi.h`): a process spawned from a deeper path reports "" to Task Manager and `uself`. And `KPATH_MAX_DEPTH` 64 (`api/kpath.h`): `k_path_resolve()`, which every path syscall goes through, refuses a path more than 64 folders deep, so nothing can open one however short its bytes (found by the track A review; `upath_resolve()` shares it). DONE 2026-11-27: `k_path_resolve()` normalizes in place with no segment stack, so depth is bounded by bytes alone (`KPATH_MAX_DEPTH` gone); the tty's canonical line is 4096 (N_TTY's); a ramfs name is kmalloc'd to fit up to `FS_NAME_MAX`, charged to the mount's budget; `setting.c` reads a choice file into a buffer sized to it; the kernel's remote sessions are a `kslots` table; a datagram socket's queue is a list bounded by `SOCK_RCVBUF` bytes alone (header charged, as Linux's truesize); `listen()`'s backlog reaches the listener, clamped to [1, 128] (SOMAXCONN); the unveil list grows (`SYS_UNVEIL` is -ENOMEM, never -E2BIG) and `uthumb_sandbox()` names every folder, its `unveil("/")` fallback removed; `struct mount_request`'s `point` is a string pointer copied in by the kernel, refused past `FS_PATH_MAX` (-ENAMETOOLONG), never cut; a uchan server's rings and a ubulk server's peers are `UGROW()` arrays (chan_test: 70 clients); completion's candidates are allocated through the env's heap hooks (`alloc`/`release`), so names, folders and the count have no bound of their own. Kept: `QUERY_PROCPATH_MAX` 252 -- an ABI bound set by the 256-byte query record, and the query layer's only longer shape is a list of slices (`QUERY_USBDESC`), not cheap to retrofit onto a per-process lookup; `FS_CHECK_POINT_MAX` 64 in `struct fs_check_result` (an answer field, left empty rather than cut, `fsck` then names the path asked); tftpd's `WINDOW_MAX` 3 (the measured value; a receiver now holds `SOCK_RCVBUF` bytes and four reassemblies, and raising it wants the measurement again). Found and not fixed: `struct query_fsinfo`'s `point[64]` (the same record bound), which `df`, `mount` and the drive code read, so a mount deeper than 63 bytes is listed cut.

- [x] ~~**The clipboard past one 64 KiB page, data handed over as Wayland does -- fixed tables round 4, D.** `uclip_page.h`'s `CLIP_BYTES` 64 KiB and `CLIP_MAX` 64 files live in one fixed shm page; the desktop ignores `uclip_add()`'s answer (`desktop.c`'s `add_selection()` copies 64 and reports all). Wayland's `wl_data_offer` hands the data over a file descriptor with no cap and X11's INCR does it in chunks; the design is `docs/design/clipboard-design.md` (2026-11-27): the system keeps holding the data, a small payload stays in the page and a large one goes in an object clipboardd makes, in three stages; its open questions are the maintainer's.~~ DONE 2026-11-28, option B1 with every recommended answer (94dbc5862 a refused add refuses the whole set and the desktop says so, CLIP_MAX gone; d83ae8c53 a copy past the page goes in a `clipboard/<n>` object clipboardd makes over `clipboard/ctl`, a paste maps it, `uclip_free()` at every caller, the kernel's shm names take '/' as a namespace and its 32 MiB object cap went; aee3d0d07 the drag slot the same way; 700dc128e the review's fixes: an object not yet named is kept, one per process, until its process asks again or its channel closes, a copy asks once with a wait scaled to its size, and the compositor waits 250 ms). The ownership stayed Windows' (the system holds the copy), not Wayland's: what this needed from Wayland was the missing cap. remoted's VNC keeps `RD_CLIP_MAX` 256 KiB, TigerVNC's MaxCutText, since the Extended Clipboard must advertise a size. Tests: `clipobj_test` (usertest), `clipboard_test` check 5 (pci.ids byte-exact).
- [x] ~~**A clipboard per session, not per machine: clipboardd per login, as fontd.**~~ DONE 2026-11-28. clipboardd runs as the session's account (`greeter` on the login screen) and init restarts it at each sign-in and sign-out; as it stops it clears the page's magic, wipes the payload, unlinks its objects and deletes the account's pictures. The page and its objects are created `SHM_USER` (a new shm mode: the creator's euid and root may open), so another account's process -- a telnet login -- gets EPERM and no clipboard; clipboardd also refuses that account's request for an object. Pictures moved from the shared `/tmp/clipboard` to `/tmp/clipboard-<uid>`, 0700, which clipboardd and each copier refuse when another account owns the name. uclip maps the next page when the one it holds loses its magic, so root's remoted does not keep the last person's clipboard. `lsshm` gained an OPEN column. Test: `clipacct_test` (usertest_run).

- [ ] **A clipboard per session when several sessions run at once: a page name per session.** One session holds the seat at a time today (users-design, "ONE SESSION AT A TIME"), so the page keeps the one name `clipboard` and `SHM_USER` keeps other accounts out. Concurrent sessions (a second seat, an RDP-style session) need a page per session -- Windows' `\Sessions\N\BaseNamedObjects` -- which every client and the sandboxes' `unveil("shm:clipboard")` would have to follow; two sessions of ONE account would also share a page until then.

- [x] **The kernel's resource tables, grown to a ceiling sized from RAM.** DONE 2026-10-28. Each grows on demand to a ceiling computed from RAM at first use and logs ONE line when it is reached (`kernel/include/kernel/klimit.h`; docs/decisions/kernel-memory.md, "Kernel limits are sized from RAM, not settings or rlimits"): open-file descriptions and each process's descriptor table (which now grows by doubling from 64), ramfs nodes (bounded by the mount's byte budget alone), the compositor's path watches (kslots; the event queue folds watches past 16 into one overflow notice), userfs shares, and strace's traces, arms and traced address spaces (bounded by the ring memory they pin). The mmap region list keeps its fixed 1024 and now logs it -- see "mmap regions in a tree". No setting and no rlimit, by choice.

- [x] ~~**Config files read at their own size, past 4 KiB.**~~ DONE 2026-10-29. `struct etc_config_buf`'s `data` is a pointer the LOAD allocates at the file's size, through a `struct etc_config_mem` the buffer remembers (`etc_config_kmem` in the kernel, `uconf_mem` in ring 3, since the shared parser can name neither allocator), and `etc_config_buf_free()` releases it; every call site in both rings frees on every return path. `ETC_CONFIG_BUF_MAX` and `ETC_CONFIG_MAX` are gone: `ETC_CONFIG_FILE_MAX` (1 MiB) is a sanity bound, over which a load is REFUSED and logged once, and a rewrite of a file that exists but cannot be read whole now refuses rather than replacing it with one key (it used to start from an empty document). A rewrite is sized by `etc_config_buf_set_room()`, or made by `etc_config_buf_set_alloc()`, whose NULL is a refusal and whose empty buffer is an emptied file. The kernel's 8-slot load cache and ring 3's `uconf.c` cache (a table that grows with the files it holds, since 2026-11-14) keep each document at its own size under a 256 KiB total-bytes cap that evicts least-recently-used and logs the first time it is hit; the three kernel globals (`klog_config.c`, `mouse_config.c`, `storage_config.c`) were statics only for the frame budget and are locals now. `check_config_size.py` checks the shipped files against the bound. KTESTs and `etc_config_test` read 3, 5 and 64 KiB files whole, grow one with a set, refuse one past the bound, log the cap once and check the heap over N loads.

- [ ] **mmap regions in a tree, so the fixed 1024 can move.** `MMAP_MAX_REGIONS` is deliberately NOT sized from RAM: `region_of()` on every fault, `overlap_of()` on every `mmap()` and `arena_pick()`'s hops scan the list linearly, so a bigger ceiling buys slower faults. Linux keeps regions in a maple tree (an rbtree before 6.1) and `vm.max_map_count` at a fixed 65530. A sorted structure here would make a RAM-sized (or simply larger) ceiling cheap; `mmap_test` would then need to learn the ceiling rather than include the constant.

- [ ] **`sysconf(_SC_OPEN_MAX)`, now that libc's stream table grows (2026-11-08).** The stream table half is DONE: `userland/libs/libc/stdio.c`'s pool grows in blocks that never move (GCC's link needed a dozen streams; `docs/design/libc-design.md`, stage 14). `sysconf(_SC_OPEN_MAX)` still answers EINVAL: the per-process ceiling is RAM-sized now and real, but nothing in the ABI states it, and the choice of ABI (a query fact, or `getrlimit(RLIMIT_NOFILE)` read-only) was left to the maintainer, who ruled out a new rlimit as a LIMIT.

- [ ] **Raw input to the compositor.** The WM is the thing that decides focus, so it cannot receive input through the focus-routed event queue it is itself responsible for filling. Needs the raw keyboard/mouse stream exposed, running alongside today's routing until the WM actually moves.

- [ ] **A ring-3 allocator, and four smaller syscalls.** The WM's state is `kmalloc`'d and ring 3 has no `malloc` (Runtime + interop); plus `etc_config_*` for settings, a MONOTONIC tick (`sys_gettime` is RTC wall-clock, wrong for animation), and `scheduler_kill`/ `scheduler_poll` for force-quit and reaping.

- [ ] An abstract transport behind that protocol, so the server side can move to ring 3 later without rewriting every call site -- the same "one struct of function pointers" pattern `display_driver` and the VFS backend probe already use here

- [ ] A bigger process table (4 slots) -- now genuinely binding: a ring-3 terminal plus the program it spawned is already two, so two terminals running commands exhausts it.

- [ ] `tosh` improvements once the kernel supports them: pipelines (`a | b` -- the pipe primitive exists, the parsing doesn't), redirection, and Ctrl-C (see Signals & process control, whose requirements this migration is what makes achievable).

- [x] ~~A GROWABLE user stack~~ DONE 2026-08-23. Raised from 1 page to 4 after the ring-3 Notepad page-faulted opening its file dialog; the real answer was always a page-fault handler that maps another page when the faulting address is just below the stack, not a bigger constant, and that is what it is now.

- [x] ~~A userland drawing runtime, so a client can render more than flat colour~~ -- done: `userland/libs/ui/ugfx.c` (rects, anti-aliased text, metrics), with the desktop's font mapped READ-ONLY via `WIN_REQ_FONT` rather than copied into each binary. See the git history; `userland/tests/uiclient.c` is the app-shaped client built on it.

- [x] ~~Port the `apps/ui/` widgets Calculator needs to userland~~ -- done: `userland/libs/ui/uui.c` (`ui_primitives` + `ui_button` + `ui_button_group`). Statically linked per client for now, not a shared library -- see the note below on when that should change.

- [x] ~~Migrate one real app (Calculator) to `userland/`~~ -- done, see the git history. `apps/calc_engine.c` was SHARED (compiled twice, once per code model) rather than copied, so there was only ever one arithmetic implementation; it is `userland/apps/apps/calculator/` and ring 3's alone since 2026-10-07.

- [x] ~~Migrate Notepad to `userland/`~~ -- done, see the git history. Its file dialog is drawn by the APP, not the window server, which is what GTK/Qt do; the WM's own picker was a modal and was not portable (deleted 2026-09-14).

- [x] ~~Port the remaining `apps/ui/` widgets~~ -- done (`userland/libs/ui/uwidgets.c`): scrollbar, text field, checkbox, radio list, listbox, dropdown, focus ring.

- [x] ~~Migrate Terminal to `userland/`~~ -- done, and it needed new kernel machinery rather than a port: see the pipes/spawn entry in the git history. Its shell (`userland/libs/base/tosh.c`) runs in ring 3 too rather than proxying the kernel's.

- [x] ~~Geometry primitives, so a client can draw more than rectangles and text~~ -- done: `kernel/lib/geom.c` + `fixed.c` (lines, polylines, ellipses, circles, filled ellipses, rotation, both aliased and anti-aliased), wrapped as `gfx_draw_*()` in the kernel and as the `uui_canvas` widget in ring 3. Shared source compiled twice, the same pattern as `calc_engine.c`. `userland/apps/demos/gfxdemo/gfxdemo.c` ("Shapes") is the ring-3 demo; `tools/tests/gui/gfxdemo_test.py` and `kernel/lib/geom_test.c` test it.

- [x] ~~A not-responding timeout and a way to force-quit a client that ignores `WIN_EV_CLOSE`~~ -- done, see the git history. Built on a real liveness ping (`WIN_EV_PING`/`WIN_REQ_PONG`, i.e. xdg_shell's) rather than a close timeout, because a client that DECLINES and one that is WEDGED are the same observation to a timer. Force Quit terminates the process (`scheduler_kill()`), and the WM reaps the pids it launched, which is what makes it repeatable. What is still NOT built: any indication that an app is hung outside a close attempt -- the ping is only sent when the WM asks a window to close, so that is the only time the title-bar mark can appear.

- [x] ~~**`WIN_REQ_POPUP` -- a popup SURFACE, so a menu can leave its window.**~~ DONE 2026-09-09. Built as designed here, with one correction to the design: the widget is NOT handed the screen rect. A client never learns its screen position, so the COMPOSITOR resolves the positioner (anchor in the parent's content coordinates, gravity, flip/slide/clamp against the work area) and replies with where the popup landed in those same coordinates; the widget keeps its rects where they were and only its DRAWING moves onto the popup's surface. The z-order/damage/input cost predicted turned out small because a popup is a row in `windows[]` rather than a window kind outside it. `docs/decisions.md` ("A popup is a surface of its client") has the six calls; `tools/tests/gui/popup_test.py` is the check. What it was originally: **`WIN_REQ_POPUP` -- a popup SURFACE, so a menu can leave its window.** The caller now exists: `userland/libs/ui/uui_menubar.c` resolves its placement (flip / slide / clamp) against a bounds rectangle the app hands it, and today that rectangle is the client's own content area, because a TWP client can draw nowhere else. On Windows a popped-up menu is a real `HWND` of the `#32768` class in SCREEN coordinates, constrained against the monitor work area; on KDE it is a `Qt::Popup`, which under Wayland is an `xdg_popup` with a positioner the compositor resolves. Neither is bounded by its parent window. The shape here: a TWP message creating a child surface anchored to a parent rect, composited above the parent by TWS, owning an input grab, and destroyed on click-out or on the client's say-so. The widget then takes the screen rect instead of the window's and changes nothing else -- the placement maths is already the right maths. What that buys: a full menu on a window too small to hold one, which is the only case where the current behaviour is visibly not a desktop's. What it costs: z-order, damage and input routing in `wm_client.c` for a window kind that is not in the window list.
- [ ] `uui_dropdown`'s list and `uui_toolbar`'s tooltip onto popup surfaces. Both still draw in-window: the dropdown through `dd_ops_draw_overlay`, the tooltip through `tb_draw_tip` -- which flips against `s->w`/`s->h`, the surface's own size, and is the second copy of flip/clamp in the toolkit. `ui/uui_popup.h` is the seam; the menubar's `open_level()`/`draw_level_at()` pair is the pattern (rects stay in window coordinates, the draw subtracts the origin, every path that closes goes through one function). The dropdown is the more valuable of the two -- a six-row list at the bottom of a short window is clipped today.

- [ ] Fill a POLYGON, not just an ellipse. `geom_fill_ellipse()` is a scanline fill of one specific shape; the general version is an edge-list/active-edge-table scanline fill taking arbitrary points, which is what a filled triangle (and therefore any real 2D drawing) needs. Deliberately not built yet -- there is one caller's worth of demand (Shapes' vertex dots), and the bar here is a second real caller.

- [ ] Clipping RECTANGLES as a first-class concept in `ugfx`, rather than each widget wrapping the plot callback itself. `uui_canvas` clips because it owns its callback; a text widget drawing into a scrolled viewport would want the same thing and would currently have to reimplement it. The right shape is probably a clip rect on `struct ugfx_surface` that every draw call honours -- but see `docs/gui-guidelines.md` on `gfx_draw_string()` not clipping, which is the kernel-side version of the same unfinished decision.

- [ ] An animation/timer event, so a client does not have to poll. Shapes spins by looping and calling `sys_yield()`, because there is no "wake me in 16ms" event -- which means it burns its timeslice whenever it is open, and its frame rate is whatever the scheduler happens to give it. A `WIN_EV_TIMER` delivered on a client-requested interval is the fix, and it is a prerequisite for anything animated that should also be well-behaved.

- [x] ~~The toolkit as a real shared library rather than static per client~~ DONE 2026-09-04 -- `/lib/libuapp.so`; the measurement that decided it is in `docs/decisions.md` ("The toolkit is a shared library"). What follows is the note as it stood. Right now `ugfx.o` + `uui.o` are linked per binary, which is fine at two clients and wasteful at ten. The font already set the precedent for the answer (share one copy, no drift) -- but sharing CODE needs the dynamic-linking work in Dynamic linking / shared libraries, which is why this is a note and not a task yet.


## A layout engine for the GUI

*Before the apps that would use it. Every widget position in `apps/` is
hand-computed arithmetic today, which is why no window can be resized.*

**Items worth their own note.**

- [x] ~~**A FOCUS INDICATOR for every widget that takes keys.**~~ DONE
  2026-08-27. **The item's own list of six was wrong in both
  directions**, which is the part worth recording. It named
  `uui_button`, which has no `key` op at all and was therefore never a
  tab stop that could go invisible; and it omitted `uui_listbox` and
  `uui_fileview`, which do take keys and drew nothing -- the listbox
  having declined an indicator in a comment, on the argument that its
  selection is already visible. That argument is exactly what the item
  rejects: a selected row looks identical whether or not the list is
  the control answering the arrows, so two lists side by side say
  nothing about which one is listening. The real set was seven:
  `uui_slider`, `uui_spinbox`, `uui_table`, `uui_tree`, `uui_sidebar`,
  `uui_listbox` and `uui_fileview` (which forwards to the table it
  composes).

  What landed is one helper, `uui_focus_ring()` in `uui_primitives.c`,
  drawing a 1px ring in the theme's **accent** -- the role `utheme.h`
  has named `selection / highlight / focus / checkmark` since it was
  written and which nothing had used for focus. The four that already
  drew one were converted to it, so the three geometries and one
  hover-derived tint they used between them became one answer. The
  CALLER passes the rect, because only the widget knows its own shape:
  a list rings the focused ROW and falls back to the box when the
  selection is scrolled off, and a slider rings its thumb. Proved by
  `/tests/focusring_test`, whose load-bearing checks are the row ones
  -- a ring round the whole box and a ring on the selected row both put
  accent pixels on the surface, and only the height tells them apart.

  Two things this did NOT do. `uui_button` still takes no keys, so it
  is still not a tab stop; and no app puts a table, tree or sidebar in
  a focus ring yet, which is its own item ("System Settings' focus ring
  is the PAGE's controls").
- [x] ~~**Type-ahead in `uui_table`.**~~ DONE 2026-08-27. The column a
  letter matches is DECLARED, `uui_table_set_seek_col()` --
  GtkTreeView's `search-column`, because column 0 is the name in a file
  listing and the PID in Task Manager, and Win32's always-column-0 rule
  has no way to say so. It defaults to 0 rather than to off: a table
  searching an unhelpful column says so the first time anyone types,
  while one that ignores letters fails silently. The search itself came
  out of `uui_listbox` into `userland/libs/ui/uui_seek.c` and both widgets
  call it, so there is one implementation rather than the two the item
  as written would have produced. The part that was not thirty lines
  moving over unchanged: a table's rows are PULLED and its app indices
  are not the order on screen, so the seek walks VIEW positions and
  converts back -- the same rule `uui_table_key()`'s arrows already
  followed. And the widget was only half of it: Task Manager declared
  neither `uapp_desc.focus` nor `on_key`, so no key had ever reached
  its table -- arrows included -- and the whole GUI suite passed because
  every check there drives by mouse. It forwards from `on_key` now, as
  the File Manager does.


## Runtime font loading & text metrics

**Needs:** Runtime + interop -- loading a font at runtime means allocating
for it.

*After the layout engine, which is the thing that actually needs to ask
"how wide is this string?" -- and needs a true answer, not a monospace
guess.*

**Items, in full.**

- [ ] Note the boundary: complex-script shaping (bidi, ligatures, combining marks) needs UTF-8 migration's UTF-8 work first; this milestone stops at metrics and kerning for single-byte text


## Desktop visual polish

**Items, in full.**

- [x] ~~**A cheaper `ucrt`: glow and the curve's warp cost DOOM fullscreen its 35 fps.**~~ DONE 2026-10-03. Before: the ASUS UX305FA (a low-power Core M, 1920x1080) spent 15.7 / 28.5 / 28.4 ms a frame on Subtle / Classic / Curved in DOOM's 640x480 window, holding 45 / 29 / 29 fps against 70 with the effect off. After: 2.7 / 8.4 / 8.5 ms, 70 / 58 / 57 fps. Host, 640x480: Classic 6.02 -> 1.99 ms. How: the warp's map holds a source index and two 4-bit weights, so a pixel is one lookup and a bilinear in 16-bit SSE2 lanes; the glow's blur runs two pixels at a time in 16-bit lanes with SSE2's multiply-high for the divide, on a half image padded to even sizes; the glow's strength is applied once per half pixel; the compose reads the caller's picture and writes the surface directly, two pixels a step. Output is within 1 per channel of the scalar passes (`tools/hostchecks/ucrt_hostcheck.py`, against an integer model).

- [ ] **The CRT effect fullscreen at 1080p.** 2026-11-02, measured per pass on the ASUS with `/tests/ucrt_bench` (1440x1080 into a malloc'd buffer, so not the scanout): Classic was glow 11.3 + compose 14.7 + warp 27.9 = 54.0 ms, against a plain copy of 2.0 -- COMPUTE-bound, not cache-bound, the CPU at its 1995 MHz turbo; the warp rebuilt its bilinear weight vectors per pixel (~45 dependent instructions) and the compose spread the glow and gain to lanes in scalar loops per row. Now a 256-entry weight table, two pixels a step, the glow and gain expanded inside the vector loop, an unclamped middle span in the row blur and a vector 2x2 average, all BYTE-IDENTICAL to before (`ucrt_hostcheck.py --against`): Subtle 26.5 -> 18.2 ms, Classic 54.0 -> 31.9, Curved 55.3 -> 37.0. What is left is the warp's per-pixel gather (13 ms; an SSSE3 `pmaddubsw` lerp behind ugfx_pix's dispatch is the next lever) and the glow's four box passes (10 ms). The entry as written: Measured 2026-10-03 on the ASUS, DOOM fullscreen (a 1440x1080 picture): Subtle 26.3 ms a frame (31 fps), Classic 54.9 (16.7 fps), Curved 55.9 (16.4), against 70 fps with it off. The host does 1440x1080 Classic in 10.9 ms, in proportion to its 2.0 ms at 640x480, so the effect has no pathological case -- the ASUS needs about 2x more. NOT ESTABLISHED why the ASUS scales worse than the host; the likely reason is that the buffers at that size (the scaled picture, the warp's map and composed copy, the surface: several MB each) outgrow its cache, which a band-at-a-time version would test. The levers, all fewer passes over memory: fold the glow's 2x2 average into the app's own scale (DOOM's picture is nearest-scaled from 320x200, so it could build the half image from the source), compose and warp a band of rows at a time while it is cached, or run the warp only where the curve moves a pixel.

- [x] ~~**Frame-time percentiles in `gui compositor`.**~~ DONE 2026-10-18: each bucket keeps its last 1024 frame times; `gui compositor` prints p50/p90/p99 and counts the frames past ONE 60 Hz REFRESH (16.7 ms) -- toywm does not know the mode's own rate, so that is the stand-in for a missed vblank, and the label says so. ASUS, a dragged window: p50 1.76 ms, p99 2.64, none over. The entry as written: `userland/apps/system/toywm/wm_prof.c` reports each stage's mean, which hides the one long frame a person feels during a drag. Keep a ring of recent frame times and report p50/p99/max and the frames that missed their vblank (on a page-flipping driver), as Mutter's frame clock and KWin's debug output do. Stage means stay; the percentiles say whether a mean is worth chasing.

- [x] ~~**The desktop stage's overdraw under windows.**~~ DONE 2026-10-18. Counted first, as this entry asked: during a drag of Notepad over File Manager the visible desktop was more than 4 rects in 121 of 184 frames, so the bounding-box fallback drew 126 M wallpaper pixels for 3.1 M visible (40x). Now the wallpaper is drawn rect by rect with no cap, and the icons once, each skipped when its cell misses the clip (the icon pass had cost 542 us a frame drawing icons nowhere near the damage); `gui compositor` reports the desktop's passes and pixels, and `icons` is a stage of its own. ASUS, damage-limited: desktop 1.52 -> 0.015 ms, icons 0.10 ms, the dragged frame 3.32 -> 1.83 ms; `damage_sweep.py --random 30` clean, its positive control (one wallpaper rect) red. The entry as written: after the window-body fill (26e177f7) the desktop is the largest stage of a dragged opaque frame on the ASUS: 1.54 of 3.26 ms damage-limited, 2.2 ms full. `draw_desktop_visible()` in `userland/apps/system/toywm/wm_render.c` already subtracts opaque windows from the damage box, but when what is left is more than `DESKTOP_PASS_MAX` (4) rects it draws their BOUNDING BOX instead -- which puts the wallpaper copy back under the windows -- and every pass draws every icon. NOT ESTABLISHED that the fallback fires during a drag: count passes and fallbacks in `gui compositor` first (Notepad dragged over File Manager is the measured scene), and fix only if they do -- the wallpaper per rect with icons clipped once, or a larger cap. Same family as the desktop fill (4acc2a5f) and the body fill.

- [x] ~~Full dirty-rect compositor~~ DONE 2026-12-10 -- measured: 0 full-screen frames in 1606 over a 200-step `damage_sweep.py --random` (`gui frames`). Every repaint is limited to a damage region; a window outside it is skipped, a window is drawn only inside its visible region, every overlay reports its own rect, and a client's present damages only what changed (`docs/decisions.md`, "A window is drawn only where it can be seen"). What is still wrong is damage that is MISSED rather than too wide -- the taskbar's glide after a close (`bugs.md`, the `damage_sweep.py --random` entry).

- [x] ~~Taskbar notification area (tray)~~ -- done, see the commit that added it: a dynamic `tray_register()`/ `tray_set_text()`/`tray_unregister()` API (`apps/wm/wm.h`), with the taskbar clock as its first item (`apps/wm/wm_tray.c`). No other GUI app registers a tray item yet -- the API is there for one to use next time a feature calls for it (an async job's progress, a background download, etc).

- [x] ~~**A tween/easing helper, once a second real caller exists.** Nothing in the tree interpolates anything over time: the Start menu's click flash and the tray clock are both "is the deadline reached?" checks, not motion. `kernel/include/api/fixed.h` already has what one needs (Q16.16, `fx_mul`/`fx_div`, `fx_sin` for ease-in/out), so this is small when it is wanted. Deliberately NOT built yet: the obvious consumers -- a cursor walking a path and an animated window drag -- turn out to be the same caller ("walk a point from A to B over N ms"), which fails this repo's second-real-caller bar. Build it when a genuinely different consumer turns up: a WM animation, or The GUI in ring 3's `WIN_EV_TIMER`. **Pace it by `coarse_ticks()`, not by frame count** -- `wm_run()` is a free-running loop paced only by `hlt` (`apps/wm/wm.c:592`), so it wakes on any interrupt and runs much slower under `gui damage verify on`; a frame-paced animation would silently change speed between an ordinary boot and a test run.~~ DONE 2026-09-18 -- `userland/libs/base/utween.c` (Q16.16 cubic ease-out, clock passed in, checked by `tools/hostchecks/utween_hostcheck.py`); the second caller was smooth scrolling (`ui/uui_scrollanim.h`), which paces by `sys_monotonic_ns()` as this entry asked. The WM's window effects are its next caller.


## Desktop productivity apps

**Needs:** Runtime + interop (allocator, file I/O), A layout engine for the GUI (layout) and
Runtime font loading & text metrics (fonts). This is the leaf the three of them exist for.

- [ ] **w16: popup menus at a point.** `TrackPopupMenu` is a stand-in (2026-10-21): only a menu bar's popups are drawn. A popup at a point needs the grab, the keyboard and a commit that posts WM_COMMAND to the window; `msgbox16.c`'s grabbing popup is the shape to build it on. Programs' right-click menus (and WINHELP's) never appear until then.

- [ ] **GUI: selectable, copyable text in the read-only widgets.** Rule since 2026-10-21 (`docs/conventions/INDEX.md`): text a person reads can be selected and copied. `uui_helpview` does it (reading order by line, a press that may become a drag, the widget's own `context_menu`); `uui_markdown` (Help, the docs viewer, the About pages), `uui_label` and the details panes do not. The helpview selection is the shape to lift into a shared piece once a second widget needs it.


## The toolkit repaints only INVALIDATED widgets, and a present's damage comes from that, not a frame diff

`uapp` repaints a client's whole buffer every frame and keeps no record of
what changed, so the present's damage rects (`struct win_damage`) are found
by comparing the new buffer against the last presented one row by row
(`uregion_diff()`). That is correct by construction, but it costs a pass over
the buffer per present on top of the full repaint itself.

What Qt (`QWidget::update(rect)`) and GTK (`gtk_widget_queue_draw_area()`)
do instead: a widget INVALIDATES the area it needs redrawn, the next frame
repaints only the invalid region, and the damage handed to the compositor
(`wl_surface.damage_buffer`, DXGI `Present1`'s dirty rects) is that region --
a by-product of repainting less rather than a second thing to keep true.
Declaring damage without that would be an unchecked claim: one missed call
leaves stale pixels with nothing failing.

So the shape is: `uui_widget` ops gain an invalidate path (the caret, a
hovered row, a text edit), the router repaints only invalid widgets, and the
frame diff stays behind as a DEBUG verifier the way the WM's damage verifier
checks the compositor. The trigger is a measurement, not this entry: after
the compositor's visible-region change is on the laptop, time a typed key in
a large Notepad from repaint to present; if the client side dominates, this
is next.


## `Terminal=true` on a `.desktop` entry

Every `.desktop` entry today is a GUI program: `Exec=` names a binary
that opens its own window. A genuinely terminal-shaped program -- `edit`,
`tosh`, `less` -- has no way to appear in the Start menu, because
launching it would spawn a process with no window and stdout going to a
console nobody can see.

freedesktop's answer is a `Terminal=` key: `false` (the default) means
"GUI program, launch it directly", `true` means "this is a terminal
program -- run it inside a terminal emulator". SaunaOS has the emulator
already (`/bin/wm/apps/terminal` runs `/bin/tosh` on a pty), so the work
is the key, the parse, and having the desktop spawn the Terminal with a
command to run instead of the shell.

**This is NOT how a GUI app's diagnostics should be shown.** The question
came up as "should DOOM open a terminal to show its startup text?", and
the answer is no -- no desktop does that, and it would put a window in
front of the user on every launch to show `Z_Init:` lines nobody asked
for. DOOM's output goes to the console like any other program's and is
readable after `Exit to shell`. `Terminal=` is for programs whose
INTERFACE is a terminal, which is a different thing.


## `uapp_relayout()`: invalidate the layout and flush ONE pass before the next paint, as `uapp_redraw()` already does for painting

`uapp` runs `uui_layout_run()` on exactly three events: the window
opening, a resize, and a font change. An app that MUTATES its own layout
tree gets nothing -- swapping which widget a container holds, or changing
a `uui_layout.count`, leaves every affected widget with the zero geometry
it was born with. `uui_meter_draw()` and friends return early on a
zero-sized box, so the page simply does not appear.

**It has bitten twice.** System Settings re-runs the layout by hand in
`apply_split()`. Task Manager's Overview tab drew nothing at all the
first time it was built, for the same reason, and now carries the same
manual call. A workaround being copied between apps is the signal.

**The fix is NOT to relayout every frame.** `natural_size()` measures
text, which measures glyphs, and a terminal repainting at speed would
pay that on every paint. Every comparable toolkit invalidates and
flushes once instead: Qt's `updateGeometry()`, GTK's
`gtk_widget_queue_resize()` against the frame clock, Cocoa's
`setNeedsLayout` plus `layoutIfNeeded`, and the browser's layout flush
before paint.

Toykit already has this shape for painting -- `uapp_redraw()` sets
`a->dirty` and one place clears it, and `uapp.h` describes the
coalescing as the point. The layout twin is a second flag, an
`uapp_relayout()` beside `uapp_redraw()`, and one `uui_layout_run()` in
the paint path guarded by it. Both existing manual calls then go away.

**The test that would have caught the original bug**: swap a container's
child, paint, and assert the new child reports a non-zero rect through
its `bounds` op.


## An active overlay owns the CURSOR in the toolkit, so Notepad's per-app I-beam gate can go

The symptom: with Notepad's *Unsaved changes* modal up, the pointer over
the document behind it is still the text caret. A dialog that cannot be
clicked past must not leave the I-beam of the thing it is covering.

**IT BELONGS IN THE TOOLKIT, NOT IN THE COMPOSITOR, and the reason is
where a modal lives.** `uui_dialog` is drawn INSIDE the app's own window
-- a TWP client draws into its own buffer and nothing else, so there is
no such thing as a dialog window the compositor could see. The WM
therefore cannot know a client has a modal up; all it gets is a
`WIN_REQ_CURSOR` naming a shape. Only the client's own widget tree knows,
which is why this is `uui_route.c` and `uapp.c` and not `userland/apps/system/toywm/`.
X11 gets this for free because a cursor is a per-WINDOW attribute and a
modal is a window; Wayland pushes it to the client for the same reason
saunaos has to.

Three axes make a modal modal, and only two are wired: the CLICK (the
scrim answers `hit`, fixed 2026-09-14) and the KEY (`dlg_key` returns 1
for everything). The CURSOR is the third. `uui_router_cursor()` walks
straight through an active overlay to the widgets behind it, so a text
field nobody can reach still answers the I-beam.

The shape of the fix, from the attempt that was withdrawn (see
`docs/decisions.md`, kept and marked WITHDRAWN): stop the cursor
walk at an active overlay rather than falling through, and have `uapp`
keep what the app ASKED for separate from what the compositor was TOLD,
re-resolving the two every frame. **Per frame rather than per motion**
is load-bearing -- an app may name its cursor once and never again, and
a modal opening moves no pointer. `WIN_CURSOR_WAIT` must stay exempt: it
is an override rather than a property of what the pointer is over, so an
app that goes busy behind its own dialog can still say so.

**THAT ATTEMPT CRASH-LOOPED `toywm` ON THE BARE-METAL LAPTOP** and is
the entry in `docs/roadmap/bugs.md` -- read it first. It never misbehaved in
QEMU across seven GUI suites, and the open question is whether the
change caused the fault at all or merely perturbed a pre-existing
overflow in `render_scene` into firing.

Until it lands, Notepad gates its own I-beam on `uui_dialog_is_open()`
in `on_motion`, plus a `uapp_set_cursor()` where the dialog opens
(Alt+F4 and the X move no pointer, so a motion-only gate would leave the
caret until the mouse happened to move). **DELETE THAT WORKAROUND when
this lands** -- a per-app gate that outlives the general fix is how the
next app to draw its own region gets it wrong again. The Terminal is NOT
a second caller waiting on this: its I-beam is already gone before any
modal appears, which is its own entry in `docs/roadmap/bugs.md`.

`tools/tests/gui/notepad_client_test.py` asserts the BEHAVIOUR rather than the
mechanism -- the arrow over the modal, the I-beam back after Cancel --
so those two checks go green either way and are what should be run
against the next attempt.


## An automated check that ld-toy.so REFUSES an ABI mismatch

The refusal is real and was verified end to end, but BY HAND, and this
project's own rule is that a check nobody runs is a check that does not
exist. What was done once, and what the tool should do:

1. build normally, then copy a small dynamic binary (`hello` is ideal --
   it links libc and does nothing else)
2. find `__toy_abi_required` with `nm`, convert its vaddr to a file
   offset through the program headers, and patch the version dword to
   something the system does not provide
3. write it into a COPY of `disk.img` with `tools/build/tfs3_writer.py write
   <img> <file> /bin/hello_bad --at-lba 135168 --sectors 18739167`
   (there is no way to put a file into a running guest -- see the
   `vm.py` item)
4. boot that copy and run both: the patched one must exit 127 with
   `ld-toy: built for userland ABI N, this system provides M`, and the
   unpatched one must still run

Measured 2026-09-16: patched exits 127 with exactly that line, unpatched
prints its greeting. The second half is the part that matters -- a
refusal that also refuses good binaries is not a check, it is an outage.


## Close-all follow-ups: dialogs-first in close_batch, deferred close order, refusal logging, sweep skips

Left from the review of the Close-all / close-while-asking work
(2026-10-05), none of them a regression:

- **Dialogs first in `close_batch`.** End Task (`wm_end_task()`) asks a
  window's modal dialogs before their owner, so the owner is not refused
  for a dialog on its way out. Close all and the Leave page ask the
  listed (owner) windows only; they should ask each one's dialogs first
  the same way.
- **Deferred close order.** A close the event queue cannot take is
  parked (`WM_PEND_CLOSE`) and flushed by `wm_client_flush_pending()` in
  `windows[]` order -- owner before its dialog. Flush dialogs first, or
  hold an owner's close while its dialog's is still pending.
- **Refusal logging.** uapp logs `close refused -- a question is open`
  only for its own default refusal; an app's `on_close` refusal logs
  nothing. Log both, distinguishably (`devmgr_test` keys on the first).
- **Sweep skip reporting.** `gui_regress.py`'s "all clear" names a
  skipped tool with the literal "nothing judged" rather than the tool's
  own SKIP reason; `ondemand_sweep.py` should count a `DIRTIES_IMAGE`
  tool that exited 77 as having dirtied the image.


## Fullscreen savers draw on the display's own buffers (`UAPP_SCANOUT`), skipping the compositor's copy

A fullscreen client that never reads its surface back may set
`UAPP_SCANOUT` and be lent the display's buffers (`docs/design/scanout-design.md`),
so the compositor stops copying its window every frame. Desktop cube only
writes -- it restores its backdrop from its own copy -- so it qualifies;
the other savers probably do too, but each must be checked, since one that
blends reads the destination. The lease needs a cursor
plane today; a saver hides the pointer anyway, which is worth checking
against the lease policy before assuming it applies. Measure first:
`guictl compositor` on the ASUS at 1920x1080 with Desktop cube up, then
with the flag.


## A saver can animate out on wake -- asked to end with a deadline instead of killed, so Desktop cube can unfold

`wm_idle.c`'s `stop_saver()` sends SIGKILL on purpose: a saver that could
refuse would be a way to lose the machine, and Windows and XScreenSaver
both kill theirs. macOS fades out. The shape that keeps the guarantee is
ASK, THEN KILL: a close event the saver may answer with a short animation,
and a kill after a fixed deadline (around 300 ms) whatever it does -- the
same pattern as the Leave page's refusal handling, with no way to refuse.
Input during the animation must still reach nothing behind it.

### Artwork visual styles

Scope C of the theming choice (2026-10-12; the maintainer: "B for now, but
add C to roadmap after done"). Colour themes (`docs/design/theme-design.md`) set
every role and a few frame styles drawn in code; a VISUAL STYLE would draw
the widgets and the window frame from the theme's own artwork --
nine-slice images per part and state, KDE's Aurorae (SVG window
decorations) and Windows' `.msstyles`. Every widget's draw path gains an
image path beside its colour path, the preview (`uui_themepreview`) learns
to draw from parts, and a theme file names a directory of them. The cost
Windows guards against by signing styles is real here too: a broken
artwork set is the part of a theme that breaks drawing rather than
colours, so a missing or bad part must fall back to the code-drawn look.

### Audit every app for square controls -- the rounded look of Paint's New picture dialog is the default

Asked for 2026-10-14. Paint's New picture dialog is the reference:
every control's corners follow the Corners setting
(`uui_control_radius()`), a spinbox is ONE rounded frame with a
frameless field inside, dialog buttons and the focus ring are rounded
(`uui_stroke_round_rect()`, which the focus ring now uses everywhere).
The audit walks each app and the toolkit for a control frame drawn with
`ugfx_draw_rect` or a hard-coded radius -- the dialog box's own 8 px,
swatch cells, colour wells, table and list selections -- and moves it
onto the shared frame. Screenshot each app at the default Corners and at
Large, and read the corner pixels rather than judging by eye.

**The theme sets the DEFAULT, and an app may still choose square.**
The radius a widget draws with comes from the theme and the Corners
setting unless the APP set one on that widget -- the shape colours
already have (`UUI_COLOR_UNSET` = the theme's). So each control gains a
corner field whose unset value means "the theme's", and an app that
wants a sharp-cornered control sets it to 0 and keeps it whatever the
theme says. A theme with square corners makes every UNSET control
square; it never rounds what an app made square on purpose.


## Inflate straight into the output, libdeflate's shape -- a 1080p PNG is 142 ms on the ASUS (2026-11-02), Paeth and the byte sink left

Measured 2026-11-02 after 5377c7b0 took a 1920x1080 PNG from 371 to 142 ms
on the ASUS (bulk checksums, a loop per filter, a straight 8-bit path).
On the host with the tree's flags (25.8 ms) what is left is about a third
Paeth unfiltering, which is serial per pixel (libpng does it with SSSE3
across one pixel's bytes), and about two fifths inflate: `sink_byte()`
writes every byte to the 32 KiB window and the chunk buffer, and the
Huffman decode reads a bit at a time (puff.c's shape). `uinflate_into()`
already knows the whole output buffer, so it can decode into it and use
it as the window -- libdeflate's design -- with a table-driven decode.
Exactness is easy to hold: old and new must produce identical bytes, and
corrupt streams must still be refused (archive_hostcheck.py,
uimg_codec_hostcheck.py, the 305-file PNG corpus).


## Firefox: what a port needs

Surveyed 2026-12-01, against the code rather than the docs. The C++
side is not the obstacle any more: GCC with libstdc++ shared, `dlopen`
with TLS in libraries (`userland/libs/ldso/ldso.c`), pthreads on
futexes, `fork`/`exec`/`posix_spawn`, shared-memory objects, SMP and
more than 4 GiB. What stands in the way is three projects, each large
on its own:

1. **Rust.** Mandatory for Firefox. A tier-3 target, a `libc` crate
   binding and a `std` port (threads, files, net, time) -- what Redox
   and Haiku each did.
2. **The POSIX depth a large port assumes**, all listed under Runtime +
   interop. The one that blocks the most is `poll()`: `sys/select.h`
   says the kernel cannot wait on several descriptors at once, and
   NSPR's `PR_Poll`, Necko's socket thread and the IPC layer's libevent
   loop are all built on it. Next is AF_UNIX `socketpair()` with
   `SCM_RIGHTS`: the parent and content processes talk over a socket
   pair and send each other shared-memory descriptors. Firefox's
   single-process mode is test-only, so this is not optional.
   mozjemalloc wants `madvise` and `MAP_FIXED` over a reservation;
   SpiderMonkey's WebAssembly traps out-of-bounds access in a SIGSEGV
   handler that rewrites the faulting context.
3. **A front end.** Firefox's widget layer has GTK, Cocoa, Windows,
   Android, UIKit and headless backends. Porting GTK3 means glib, cairo,
   pango, fontconfig and a Wayland or X11 GDK backend; a native
   `widget/saunaos` over the toolkit is smaller and is what an OS that
   is not Linux-shaped does. Software WebRender (SWGL) is what Firefox
   already runs on an unsupported GPU, so no GL is needed.

**What real systems do.** FreeBSD and OpenBSD run Firefox because they
are near-Linux: POSIX, X11/Wayland and GTK already there. The hobby
systems mostly took another road: Haiku ported WebKit, SerenityOS wrote
LibWeb (now Ladybird), Redox runs NetSurf. SaunaOS follows NetSurf for
now (`docs/design/browser-design.md`); this section records what the
other road costs, so it is chosen with the size known.

**Order.** The kernel and libc items first -- `poll()` and AF_UNIX pay
for themselves in every other port. Then the Rust target, proven with
small programs. Then SpiderMonkey's shell with the JIT off, the cheapest
check of the C++ and libc coverage. Then headless Firefox loading a
page, then the widget backend. Firefox is cross-built on the host;
building it on SaunaOS is not a goal.
