# DOS design, as built: the window -- machine settings, Retro Launcher, VESA, fullscreen, menus, snapshots, drives, the 3D card

Sections moved verbatim from [dos-design.md](../dos-design.md), which keeps the plan
and an index of every section here; a new "as built" section on this topic goes
at the end of this file, with its line in that index.

## Stage 5 as built (2026-12-04): the machine a program's settings make

w16's half of stage 5; Retro Launcher's DOS panel, which writes these
settings and reads the record, is the other. The keys and the record's
words are `userland/common/w16prefs.h`'s, shared with the launcher.

- **Speed** (`dos_speed`): Auto is stage 4's DOSBox `cycles=auto` with a
  486DX2's speed for real-mode 386 code (`auto_look()`, `pc16.c`), the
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
  speaker only. A Gravis Ultrasound goes BESIDE any of them
  (`dos_sound2`; [machine.md](machine.md), "The Gravis Ultrasound as built").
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
  registers and the OS functions; VCPI; the SB 1.x, SB Pro 1 and Game
  Blaster; the SB Pro's output filter; a MOUNT of a
  disc image or a CD-ROM drive letter (stage 5's roadmap item).

## Retro Launcher's layout as built (2026-12-27): a page per program

The maintainer's B from the mockups, over the grid with a details panel it
had: the games on the left in their categories, the chosen one's page
beside them (Steam's library; Lutris, Heroic and LaunchBox are the same
two halves). It replaces the panel and the two sections the parts below
describe; what they say of settings, helpers and categories holds.

- **One entry per game** (`retrolauncher/mains.c`): a folder is one game
  when a program in it is named like the folder or the name given it, or
  when it was given a name and holds at most a handful. A setup, a sound
  configuration or an extender is never the game while there is anything
  else. **Never merged on a guess**: a wrong merge hides programs, a wrong
  split only lists more -- a big folder of separate programs is a
  heading over them, closed when it is long. The person's word
  is `mains=` in `retrolauncher.conf` (the page's ⋯ menu), a program run
  before outweighs a name that is only like the folder's, and the only one
  with settings somebody chose outweighs both (`w16_prefs_chosen()`: not what
  a DOS window keeps by itself, as fullscreen).
- **The page** (`retrolauncher/page.c`): one container widget in a
  `uui_scrollview`. It is given texts, rows and the launcher's own controls
  and places them; it knows nothing of programs. A band with the picture,
  the name and Run; chips and notices; a line for the settings and one for
  the files. It opens on ONE click
  or Enter; Enter there runs, Esc goes back to the list.
- **One list, a filter in the bar** (All, MS-DOS, Windows 3.x) for the two
  sidebar sections: a folder with both kinds was in both, twice.
- **The simplifying round** (2026-12-27, four mockups, all as drawn): **Home** first
  -- what ran last, then the games; **System tools** folds away what nobody
  plays (`find_system()`: the category System, the samples, Windows' and DOS'
  own directories, the drives) and only while there is something else to show;
  a page's settings and files are one line each, saying what was changed, and
  open in place; a verdict in plain words, the calls behind it in Details; the
  page's menu leaves out what can never apply, where a menu bar greys it; the
  last page is no longer reopened.
- **Settings one click away** (2026-12-27, all three of the mockups): a gear
  beside Run, latched while the line is open; a gear and Run on the picture
  under the pointer (`quick_hit()`: the grid knows cells, so the app keeps the
  pointer's place from `on_motion`); a gear in the bar for the launcher's own
  Options.
- **Add a game** (`retrolauncher/addgame.c`): a folder, a .zip or a CD image,
  chosen or dropped. The program to start is `mains.c`'s answer over the names,
  else the largest that is no setup; nothing is run or read. A .zip is unpacked
  on a thread into a new folder under `~/DOS` named in eight letters, which is
  removed again if it fails or is cancelled. The whole window is one drop
  target (`zone_ops`), stood aside while a sidebar row is dragged.
- **Pictures** (step 2, 2026-12-27; "Automatic pictures" below): a program's
  own screen; its icon, enlarged by whole pixels, until it has run.
- The toolkit gained `uui_tree`'s picture tiles, `uui_grid`'s
  `click_opens`, and an icon in `uui_textbox`.

### Automatic pictures (2026-12-27)

Steam and LaunchBox download cover art and RetroArch looks one up by name;
here a program's picture is one it drew itself, so an unknown game has one
too and nothing leaves the machine. Picked from mockups with real frames:
**1A**, the title screen, over where you left off, new after every run;
**2A**, whole 4:3 tiles, over low ones that cut a quarter off; and every
program, a text one's screen and a Windows one's window too.

- **The choice** (`utils/w16/pic16.c`) is made as the program runs, from a
  look a second at 80x60. **The title** is the first graphics picture that
  stood still for three looks in the first minute, lit over a third of its
  area and scoring 500 or more for light, colour and detail; a later one
  takes its place only at 1.3 times the score, so a game's map does not. Of
  twenty DOS programs run on the host for up to 45 s, seven got a title --
  six title screens and Lode Runner's own demo --, twelve a scene and one
  (Pango, black till then) nothing. The score keeps out Quake's console
  (274); Heretic's (783) was the darkest title. **The scene**, when there is no
  title, is the liveliest look of the five before the last few: a program's
  last picture is its "Quit?". Text counts only until the first graphics.
- **Kept as files** beside the last-run record (`w16prefs.h`'s
  `W16_PIC_*`): `.own.qoi`, `.title.qoi`, `.scene.qoi`, the first that is
  there shown. A title once kept is not looked for again, so later runs do
  no work; a scene is written at every end. A Windows program's scene is its
  window at 1x as last drawn, looked at every two seconds at most.
- **The person's own**: Program > Use this picture in the DOS window; "Keep
  this picture" (a scene) and "Automatic picture" (back) in the menu beside
  Run. A Windows program's own menus are 3.1's to the pixel, so its window
  has no such item.
- **The launcher reads them as QOI alone** (`retrolauncher/pics.c`): a
  sandboxed process that ran a hostile program wrote them. A tile reads its
  own as it is first drawn; the sidebar's are made 6 ms a tick. A DOS screen
  fills its 4:3 tile, as the monitor stretched it; a window stands whole on
  the pale tile. The page's band takes its two colours from the picture.

### Game information (2026-12-27)

LaunchBox, Lutris and Playnite match a game online and store what comes
back; here the whole list is fetched once, when asked, and **a name is
looked up on this machine**. Picked from mockups: the page as it was with
the game's own title screen on top, an About card under it (over a box
cover in the band), and one card on Home to ask.

- **`/bin/gameinfo` is the only program that touches it**
  (`utils/gameinfo/`, `docs/commands/gameinfo.md`). It fetches the
  LaunchBox Games Database (107 MB of .zip, 531 MB of XML), and a forked
  child reads that as it inflates (`uzip_stream()`: never whole in memory
  or on the disk) and keeps the MS-DOS and Windows 3.x games: 8,499 of
  194,287, 7.8 MB. Another child decodes each picture. **Both are
  pledged first**, the first with the .zip alone in view, the second with
  no file at all: XML, JPEG and PNG from a server are hostile input. The
  launcher reads the kept file (`common/gameinfo.h`) and QOI.
- **The server's certificate is checked**, as nothing pins a file that
  changes daily. A machine with no certificates cannot download it; the
  card says why.
- **Which game a program is** (`ginfo_match()`): its name without case,
  punctuation, `(...)` and "the", IV as 4, against each game's names;
  then a part of a name beside a colon or dash; then a name that begins
  or ends with it; then the same but for its spaces. Of several, the same
  system's, then the most rated. 43 of 43 real folders came out right.
  **Only in the category Games and under it**: outside, the likest name
  was a wrong one (Clock, Dos Navigator). **A program whose version
  information says Microsoft made it** (`w16 --check`'s `company`) is only
  a game of Microsoft's of just that name: what comes with Windows is called
  by everyday words, so Clock was "Animated Clock" and Solitaire one of
  Hoyle's. "Find this game..." in the
  page's menu and "Not this game?" say otherwise, kept as `games=` in
  `retrolauncher.conf`.
- **Pictures** are fetched a game at a time: a title screen (one of the
  game being played, where there is none) for a game with no picture of
  its own, the box when its page is opened. That tells the picture server
  which game it is, and the card says so.
- **Not now** is kept (`gameinfo=not-now`); Tools > Download game
  information... brings the card back, Remove game information deletes
  all of it. `gameinfo_from=` names another server, which is how
  `retro_info_test.py` runs without the Internet.

### Favourites and a category's page (2026-12-27)

The redesign's last step, from mockups. KDE's Kickoff opens on favourites
and Steam puts shelves on its Home: **F2**, a Favourites row and page in the
sidebar and a shelf on Home, over the row alone. **K1**, a category's games
under a heading for each sub-category, over cards for the sub-categories or
chips to narrow by: both of those only repeat the sidebar.

- **One grid, in sections.** Home's shelves and a category's groups are
  `uui_grid`'s sections (`uui_grid_set_sections()`), so they scroll as one
  page and one selection and one set of keys cross the headings. The cells
  are `build_cells()`'s own list, not `g_view`: a program may be in Last
  played, in Favourites and in the games. The selection is kept as a program
  and the shelf it was on.
- **Home's two shelves are one row each**, cut to the columns there are and
  cut again as the window widens; Favourites' heading opens all of them. The
  Details view has them over its table, as many as leave it eight rows, and
  no groups: the table has a Folder column.
- **A star is the entry's**: `favourites=` in `retrolauncher.conf` holds
  program paths, and an entry has the star of any program behind it, so
  "Make this the main program" keeps it.
- **The tile a star is clicked on stays under the pointer** (`fav_toggle()`
  moves the scroll by what came in above it).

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
- **The rows shown are the CRTC's**, as DOSBox's S3 derives them: a mode
  set writes its height into the display end and the maximum scan line
  (200 lines shown twice), and `vbe16_snapshot()` reads them back. Screamer
  2's low-resolution build sets 640x480, then the double scan and 401
  lines -- 200 rows on the whole screen, not in its top 40%.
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
- **On a CRT, fullscreen is the program's own screen mode** (2026-12-31).
  `own_screen()` (`dosapp16.c`) says which a VGA card would send for the
  mode's lines, `own_mode_tick()` asks for it once it has stayed 0.7 s, and
  the compositor borrows it (`docs/decisions/gui-compositor.md`, "A game's
  own screen mode is borrowed, and the desktop is not told"). In it the
  picture is the whole screen, whatever the pixels' shape: the glass makes
  it 4:3, as it made VGA's. Until then, and in a mode refused, `fit_view()`
  fits it as on any display.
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
  menu never reaches the DOS mouse. **Program**: Run again, Lock mouse, Use this picture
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
  is paced on a window"); the status bar's `386SX speed, N%`; and `--stats`'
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

## Reduce flicker as built (2026-12-21)

The maintainer's report from the ASUS: Sopwith's plane and hangars blink, "same as Dangerous Dave". It
is not the same. Dave was drawn whole by every retrace and the window's picture was taken between
(63cc006ef); Sopwith erases EVERY object and then draws every object, and at an 8088's speed video
memory is without them for up to 30 ms of every 108 -- longer than a frame, so a monitor would show the
gap too, however the picture is taken. The pick: a setting per program; then "default on in some games
that probably need it", which Auto answers without a list of games.

- **The filter** (`dos16.c`'s `dos16_steady()`, on the CPU thread's retrace pictures, graphics modes
  only): a pixel keeps the value it showed until that has been gone `DOS16_STEADY_HOLD` (3) retraces
  running. Sopwith: 84 of 292 pictures lacked something, then none.
- **Auto** (`dos_steady`, the default) counts, a second at a time, how much of what vanished came back
  unchanged within those retraces, and turns the filter on at 7/8 -- figures and the reasoning in
  `docs/decisions/gui-w16.md`. The finding is kept as the program's own `dos_steady=on`, so its next
  start is steady from the first picture and the menu says so; Off is never overruled.
- **Where**: View > Reduce flicker (Auto, On, Off), Retro Launcher's row under Mouse, and
  `dos16_check run ... --every 1 --steady on|auto`.
- **Known limit**: while the picture scrolls, the scrolling hides the signature (Sopwith in flight scores
  0.2, as DOOM does), so Auto waits for a second with the view still -- and with the mouse still, or a
  pointer the game draws passes for a blink (`mouse_moved`; Space Quest IV, `docs/decisions/gui-w16.md`).
- **Tests**: `samples/dos/blinkbox.asm`, a box gone for 2 retraces of 6 over a line that changes at every
  one (`dos16_hostcheck.py`'s `steady`, with its controls; `dos16_window_test.py`'s `reduce_flicker`).
