# w16: running 16-bit Windows programs

**Status: Partly built**

A staged plan for `/bin/w16`, a ring-3 program that loads a Windows 3.x
executable (the NE format), runs its 16-bit code on an emulated CPU, and
implements the Win16 API it calls -- KERNEL, USER, GDI -- on top of
toywm. It answers "can SaunaOS run a Windows 3.11 program, and what is
the smallest honest route there?"

**STAGES 0-2 ARE BUILT (2026-10-18)**: `w16 --info` reads a program and names its imports, the CPU interpreter matches the host's own CPU on random instructions (`tools/hostchecks/cpu16_hostcheck.py`), and `w16 /usr/share/w16/hello.exe` opens a Windows 3.1 window in toywm that paints, moves, resizes and closes. **Since 2026-10-19** it minimizes, maximizes and opens its control menu (click the box, or Alt+Space), all through `WM_SYSCOMMAND` so a program may refuse, and a program that faults or calls something w16 lacks shows 3.1's Application Error box and leaves a crash report naming why (`/usr/share/w16/fault.exe`). **Minesweeper, from the maintainer's own Windows 3.11, is complete** -- it plays, and its menu bar, Best Times, Custom Field, About and Help all work (stage 3 below). **Notepad, too, is complete since that evening** -- it opens, edits, finds, word-wraps, uses the SaunaOS clipboard and saves, through a window tree (child windows), w16's EDIT, LISTBOX and COMBOBOX, KERNEL's file calls on drives C: and Z:, and COMMDLG's Open, Save As and Find in the 3.1 look ("Win16 Notepad" canvas, O1). **Since 2026-10-20** it draws in Windows 3.11's own fonts and COMMDLG's pictures when drive C: has them, programs see drives D: to Y:, the launcher is **Retro Launcher** (`userland/apps/apps/retrolauncher/`) with a folder list of any length, and a program opened from the File Manager gets the run card when calls it uses are missing; **Solitaire and Hearts run since that afternoon** -- Hearts loading its own CARDS.DLL (LoadLibrary, GetProcAddress, the prologues patched to its DGROUP), an MFC program whose WH_CALLWNDPROC hook w16 calls, and both compared pixel for pixel with the reference (below). **Write runs since that evening** -- it edits, formats (the Font dialog, paragraph alignment, the ruler), saves and opens .WRI documents that round-trip with real 3.11, in TrueType faces laid out to 3.11's pixel, with the pictures and OLE objects in a document drawn but not editable (stage 3, below). Chosen that day: the emulated
CPU in ring 3 (W1 below), the Windows 3.1 look all the way (L3 on the
"Win16 windows in toywm" mockup canvas), the code in `userland/utils/w16/`,
and the name **w16** -- not WOW, which is Microsoft's term. "Win16" is
used only as the descriptive name of the API.

## The finding that shapes the whole plan

**The CPU is the easy part; the API is the project.** A Win16 program
is 16-bit protected-mode code: segments, far calls, no paging, no
virtual-8086 mode. An interpreter for that is a few thousand lines, and
speed does not matter -- this software was written for a 25 MHz 386.
What the program CALLS is the size of the work: USER and GDI export
several hundred functions between them, with window classes, messages,
painting, menus, dialogs and the standard controls behind them. Every
route below except emulating a whole PC pays that cost in full, and a
native CPU does not make it smaller.

## What real systems do

- **Windows NT, 32-bit (WOW).** Win16 code ran natively inside NTVDM,
  one shared address space for all 16-bit tasks, with USER and GDI
  thunked onto Win32. **64-bit Windows dropped it**: NTVDM needs
  virtual-8086 mode, which long mode does not have.
- **Wine on Linux.** Runs the 16-bit code natively in LDT segments
  (`modify_ldt`), its 16-bit DLLs thin wrappers over its Win32 ones.
  Linux carries `espfix64` because an `iret` to a 16-bit stack segment
  leaks the upper bits of the kernel stack pointer.
- **otvdm/winevdm on 64-bit Windows.** Wine's 16-bit layer with an
  EMULATED CPU, because the native route is closed there.
- **DOSBox.** Emulates the whole PC; real Windows 3.11 runs inside it.

## The routes, and the case against each

| | Route | For | Against |
|---|---|---|---|
| **W1** | Ring-3 process, emulated CPU, our own KERNEL/USER/GDI (otvdm's shape) | No kernel change; sandboxable; a fault in the program is a fault in a user process | The whole API is ours to write |
| W2 | Native 16-bit segments (Wine's shape) | Speed | A per-process LDT, an espfix, a 16-to-64 call bridge: kernel attack surface for software that does not need the speed; the API work is unchanged |
| W3 | A whole PC emulated in a window (DOSBox's shape) | Runs real Windows 3.11, so the most compatible | One window with Program Manager inside, nothing integrated; a C++ runtime to port DOSBox, or a PC emulator to write; needs Microsoft's disks |

**W1 was chosen.** Its own risk is breadth: the first real program will
call something unimplemented, so an unimplemented import must fail
LOUDLY and by name (below), never as a silent zero.

## How it fits together

```
  a Win16 program (NE .exe, untrusted)
        |  16-bit code, far calls to imported ordinals
  +-----v------------------------------------------------+
  | /bin/w16  (ring 3, pledged)                          |
  |  TASK thread                                         |
  |   ne.c       the NE format                           |
  |   task16.c   loading, the imports, the message queue |
  |   cpu16.c    the interpreter: 8086 to 386 integer,   |
  |              a selector table instead of an LDT      |
  |   cpu16_x87.c  the 387, on the host's own x87        |
  |   lin16.c    the linear arena all of it lives in     |
  |   dpmi16.c   INT 31h: descriptors, linear memory     |
  |   win87em16.c  WIN87EM: _fpMath, the FP exceptions   |
  |   kernel16.c user16.c gdi16.c  the API, in C         |
  |   file16.c   drives C: and Z:, the file calls        |
  |   wnd16.c    the window tree: every HWND, its pixels |
  |   ctl16.c edit16.c list16.c scroll16.c               |
  |              w16's own classes (BUTTON, EDIT...)     |
  |   dialog16.c commdlg16.c  dialogs, the common ones   |
  |   mdi16.c    MDICLIENT, DefFrameProc, the MDI calls  |
  |   shell16.c  ExtractIcon, ShellExecute, WinExec      |
  |   grp16.c    Program Manager's .GRP files, made      |
  |   font16.c   3.11's bitmap fonts, TrueType faces     |
  |   clip16.c   the clipboard, on SaunaOS's (lib/uclip)  |
  |   meta16.c   metafiles, through lib/uwmf             |
  |   ole16.c    OLECLI: objects kept, drawn, not edited |
  |  MAIN thread (uapp)                                  |
  |   needdll16.c "needs a file": a missing DLL, asked   |
  |              for before the program is loaded        |
  |   frame16.c  the 3.1 caption, frame and buttons (L3) |
  |   dlgwin16.c a dialog's frame, its own toywm window  |
  |   w16.c input16.c  input -> messages, pixels shown   |
  +-----|------------------------------------------------+
        |  uapp: a window per top-level HWND, drawn by w16
  +-----v------+        toywm: an UNDECORATED window,
  |   toywm    |  <---  a client-started move/resize   [NEW]
  +------------+
```

- **Selectors, not an LDT.** The interpreter keeps its own table:
  selector -> (host base, limit, code/data, present). A segment load
  checks it, so a bad selector is a #GP the interpreter raises, which
  ends the program with a crash report naming CS:IP -- never a host
  fault.
- **One linear address space** (`lin16.c`, since 2026-11-14). Every byte
  a selector reaches is allocated from one reserved arena, so each
  selector has the 32-bit LINEAR base enhanced mode gave it: linear
  `0x80000000 + n` is the arena's byte n. A descriptor whose base was
  SET as a linear address (DPMI 0007h) reaches the arena modulo 2^32, as
  a 386's segment wrapped, and `mem()` bounds every such access to the
  arena -- a 4 GiB flat selector still cannot touch w16's own memory.
  The arena is reserved, not committed (pages arrive on touch), and
  never moves, so host pointers into it stay good.
- **Imports are thunk selectors.** A FAR_ADDR relocation to
  `USER.41` (CreateWindow) points at a reserved selector whose offset
  names the function; a far call into it leaves the interpreter loop
  and runs the C implementation against the 16-bit stack (Pascal
  convention: arguments pushed left to right, the callee pops).
- **Callbacks re-enter the CPU.** DispatchMessage calls the program's
  window procedure: the C side pushes a far return to a sentinel
  selector and runs the interpreter until it returns there.
- **An unimplemented import ends the program, NAMING it**: `w16: FILE:
  Windows call failed at 1:00bb -- USER.123 (Foo) is not implemented`
  on stderr, exit status 1. The first run of a new program prints the
  next thing on its to-do list.
- **A DLL the program imports that is nowhere is ASKED FOR, before
  anything is loaded** (`w16_missing_dll()`, `needdll16.c`): SaunaOS ships
  no vendor runtime (`docs/decisions/gui-w16.md`, "Windows' own DLLs are w16's
  code; a program's redistributables run as shipped"), so the person
  chooses the file and it is copied into drive C:'s `WINDOWS\SYSTEM`.
  Asked first because a load that failed halfway cannot be undone;
  `--check`'s `needs` line is the same question, for the launcher.
- **Two threads.** The program -- interpreter, message loop, GDI -- runs
  on a TASK thread, so a modal loop inside a window procedure simply
  blocks there; the uapp MAIN thread owns the toywm windows, draws their
  frames, copies the client pixels and turns input into messages for the
  window under the pointer or with the focus. They share the queue and
  the client buffers under one lock, and the task wakes the main thread
  with `uapp_post()`. EVERY CLIENT PIXEL IS PAINTED ON THE TASK THREAD,
  w16's controls included, because an EDIT's text lives in the
  program's memory, which the task may move.
- **One window tree** (`wnd16.c`): the main window, its dialogs and every
  child in one table with parents. A child has no pixels of its own --
  it paints into its top-level window's buffer at its place, clipped to
  its ancestors -- and w16's classes are C window procedures reached by
  SendMessage like a program's. `docs/decisions/gui-w16.md`, "A Win16 window
  tree".
- **Two drives** (`file16.c`): C: is the Win16 folder, Z: the whole
  SaunaOS tree, names matched without case; a program starts in its own
  folder, and the common dialogs browse both.
- **The sandbox** (`userland/utils/w16/w16.c`): the whole tree read-only (drive
  Z:), the person's home (`/home/user`), drive C: and `~/.local/state/win16` read-write, the clipboard,
  the compositor's and fontd's beacons by exact name, and `stdio rpath
  wpath cpath shm window settings query`; `--info` and `--check` keep
  only the file and `stdio rpath`. Settings are read BEFORE the
  sandbox, which is what decides drive C:.
- **Settings** (`userland/common/w16prefs.c`): `~/.config/win16.conf` the
  defaults, `~/.config/win16/<program>.conf` one program's overrides, keyed by
  its path -- the shape of Windows' per-executable compatibility
  settings. Retro Launcher edits both and reads programs
  only through `w16 --check`, so the one parser of hostile files stays
  sandboxed. It keeps each answer in `~/.cache/retrolauncher/checks`,
  current while the file's size and modification time and `/bin/w16`
  are unchanged (the freedesktop thumbnail cache's shape): a start asks
  w16 only about new or changed files, and an old answer places the
  program until the new one arrives. An answer naming DLLs it `needs`
  is never kept. What it does ask goes a batch at a time (`ASK_BATCH`)
  to one `w16 --check FILE...` on a worker thread: w16 starts once and forks a
  child a file, each sandboxed to its own program as a single check is
  (KDE's and Windows' one worker for many files, GNOME's sandbox a
  file). A w16 started per program cost about 20 ms each, nearly all of
  it starting; 297 programs after an update went from 8.8 s on the
  window's thread to 2.0 s off it, on the ASUS.
- **Names and kinds** (`userland/utils/w16/w16_names.c`, generated by
  `tools/gen/gen_w16_ordinals.py` from Wine's `.spec` files): every export
  of KERNEL, USER, GDI and the other DLLs a 3.x program imports, each
  with what it is for (Dialogs, Files, Clipboard...). `w16 --check`
  prints every import with both, and the launcher's calls window
  (`userland/apps/apps/retrolauncher/calls.c`) is that list -- what a program needs next,
  by module or by kind.
- **A stand-in is not a whole call.** A handler that answers without
  doing what Windows did (WinHelp showing nothing, PrintDlg with no printer,
  the SHELL drag calls) is listed in `task16.c`'s `PARTLY` table with
  what it does instead, which `--check` prints as `call partly` and the
  launcher shows as Partly -- so "has every call" never overstates how
  far a program runs. A handler that stops being one leaves the table.
- **Every call is documented where it is answered.** The comment above
  each handler is a fixed block -- the call's signature line, `Windows:`
  (what 3.1 did), `w16:` (what w16 does), and for a stand-in `Why:`,
  `Notice:` and `Whole:` -- which `tools/gen/gen_w16_calls.py` turns into the
  pages in `/usr/share/doc/windows/` (`calls.md`, `stand-ins.md`), as
  Wine's API reference is generated from its comments (c2man). Help reads
  them whole; the launcher's About and Why? and `w16 --why` show one
  section. The calls NOT answered that Windows 3.11's own programs import
  have blocks too, in the code-less `userland/utils/w16/missing16.c`
  (`missing.md`, the launcher's What?). The build, and `check_docs.py`, fail a call without its block:
  `docs/decisions/gui-w16.md`, "Win16 calls are documented in their handler's
  comment".
- **Fonts** (`font16.c`): 3.11's raster faces from drive C:'s .FON files,
  and its TrueType ones -- Arial, Times New Roman, Courier New -- from
  C:'s own .TTF files when the `fonts` setting allows, else from SaunaOS's
  Liberation Sans and Serif (metric twins of Arial and Times New Roman,
  made to be) and DejaVu Sans Mono, which is what Wine and every Linux
  desktop substitute too. A TrueType face is laid out by Windows' OWN
  DEVICE METRICS where the font carries them -- its cell from VDMX, each
  advance from hdmx (ttf.c reads both) -- and GDI never kerned, so a Write
  line breaks where 3.11's did, to the pixel. Chosen 2026-10-20 from the
  "Write: TrueType in w16" canvas over Liberation always (T1) and the
  bitmap fonts as before.
- **The clipboard** (`clip16.c`) is SaunaOS's: text both ways, ANSI and
  "\r\n" one side and UTF-8 and "\n" the other (lib/ucharset's
  Windows-1252), and a picture as CF_BITMAP and CF_DIB. A format SaunaOS
  has no kind for -- Write's own, an object's Native data -- stays inside
  the w16 that put it there, which is the one stand-in. A format promised
  with no data (delayed rendering) is made when the clipboard closes, so
  the rest of SaunaOS can paste it.
- **OLE 1.0** (`ole16.c`): an object is read from the program's OLESTREAM
  in the persistent format of [MS-OLEDS] 2.2 and EVERY BYTE READ IS KEPT,
  so saving writes it back unchanged and a document round-trips through
  w16 and back into real 3.11 whole. It is drawn from its presentation --
  a metafile, a DIB, a device bitmap (VGA's 4 planes) -- or, for a
  Paintbrush object, which saves none, from the BMP its native data is.
  Nothing edits one: there is no server, the registration database is
  empty (Insert Object lists nothing), OleActivate says the server cannot
  start, and a picture pasted in becomes a static object.
- **Metafiles** (`meta16.c` over `userland/libs/media/uwmf.c`): the shared
  decoder checks every record; each becomes the GDI call it recorded,
  MADE THROUGH w16'S OWN EXPORT with its arguments laid below the
  program's stack -- one implementation of each call, mapping and clip
  included. Arcs, pies and chords are not drawn yet.
- **Far pointers are translated at the boundary.** An API taking an
  `LPSTR` gets segment:offset, checked against the selector's limit
  before C reads a byte -- the same bounds discipline as `ttf.h`.

## The look (L3)

The program's window is drawn the way Windows 3.1 drew it: a thick
frame, the navy caption with the control-menu box and the arrow
buttons, the menu bar, grey bevelled controls. toywm draws no chrome
for it. That needs two things toywm lacks today, both with a Wayland
shape to copy:

- **An undecorated window**, the client drawing its own frame --
  `xdg-decoration`'s client-side mode. The taskbar button, Alt+F4 and
  Alt+Tab-style focus still come from toywm.
- **A client-started move and resize** -- `xdg_toplevel.move` /
  `.resize(edges)`: on a press in its caption or frame the client asks
  the WM to take over the drag, so moving a 3.1 window feels like
  moving any other.

### Comparing with real Windows 3.11

**STANDING RULE (2026-10-20): any work on how a Win16 program looks or
runs ends with a SIDE-BY-SIDE** -- the same program in the same state on
the reference (left) and in w16 (right), one labelled image per state,
sent to the maintainer with the differences found, then again after they
are fixed -- w16 running on 3.11's OWN raster fonts (its VGA .FON set in
drive C:'s WINDOWS\SYSTEM), not the stand-ins, so text measures as the
reference's does. The images stay outside the repo, as every reference
shot does.

**The reference is a real Windows for Workgroups 3.11, measured, never
remembered.** It runs in QEMU on MS-DOS 6.22 (640x480 VGA, 16 colours,
no network card, no printer), built from the maintainer's own disks in
the local-only assets folder (`local_info.txt`), which also holds its
driver script (`win311vm.py`: `start`, `key`, `type`, `shot [--to]`,
`floppy`, `stop`, and `move`/`click`/`dclick`/`drag` at 640x480 points)
and a screenshot of every install step. None of it enters this repo; on
another machine copy the whole folder (docs/guides/development-setup.md, "What
you DO copy").

**Rebuilding the reference** from the install disks alone, as it was
rebuilt on 2026-11-07 (about 15 minutes, every step by `win311vm.py`):

1. A 64 MB raw disk; `qemu-system-i386 -M pc -cpu pentium -m 16 -vga std
   -nic none`, booted from MS-DOS 6.22's Disk1: Enter through Setup
   (it partitions, reboots on Disk1, formats), Disk2 and Disk3 when asked.
2. Not eight floppy swaps: with QEMU stopped, `mcopy` every file of the
   eight WfW 3.11 (OEM, English) disk images into `C:\WININST` on the
   image (the partition is at offset 32256: `-i win311.img@@32256`).
3. Boot, `C:\WININST\SETUP`, **Custom** (C): `C:\WINDOWS`; the hardware
   it finds (MS-DOS System, VGA, PS/2 mouse, US) as is; any name (not a
   person's); CLEAR all three optional tasks -- clearing "only the
   components you select" installs ALL of them, the Tutorial included;
   no printer, no network; let it edit CONFIG.SYS and AUTOEXEC.BAT; Skip
   Tutorial; Return to MS-DOS. Keep a copy of the image now.
4. **Aimable pointer**: in `C:\WINDOWS\WIN.INI`'s `[windows]`,
   `MouseSpeed=0`, `MouseThreshold1=0`, `MouseThreshold2=0`. A relative
   step is then 1:1, so homing the pointer to the top-left corner and
   stepping from there lands on a point (`win311vm.py click X Y`).
5. Programs and fonts are read from that image with `mcopy` -- the
   Tutorial (`WINTUTOR.EXE`, `.DAT`), the `.FON` and `.TTF` files of
   `C:\WINDOWS\SYSTEM` -- never copied into this repo.

**How** (both scripts are in the local-only folder, `scripts/compare/`,
because they drive and copy Microsoft programs):

1. **w16's side: `w16vm.py start`** -- a SaunaOS VM on slot 3 from a FRESH
   copy of `disk.img` (after `make iso`; toywm remembers each app's last
   size and place in `~/.config/windows.conf`, so a reused image opens the
   program wherever it was left), the programs under test copied to
   `/home/user/Win16/sol/`, and **3.11's own fonts** -- the VGA `.FON` set
   (VGASYS, VGAFIX, VGAOEM, SSERIFE, SERIFE, COURE, SMALLE, SYMBOLE) AND
   its TrueType `.TTF` files (ARIAL*, COUR*, TIMES*, SYMBOL, WINGDING) --
   to `/home/user/Win16/WINDOWS/SYSTEM`, drive C:'s, where w16 looks. **Without
   the `.TTF`s w16 draws Times New Roman and Arial with Liberation twins**,
   whose advances round differently: the Tutorial's drop-cap "T" moved
   the rest of its line a pixel. `w16 --fonts` lists the `.FON`s it found.
   Then `run EXE TITLE`, `key`, `click`, `drag`, `shot NAME`; `wins`
   prints every window's rectangle. **A caption drag needs REAL pointer
   motion** (`DebugConsole.drag_real()`): a framed popup's move is
   toywm's, asked for after the press arrives, and an injected `gui
   drag` is over before the request is. `step.py NAME ACTION` does one
   action on both machines, shoots both and diffs them; `wb_walk.sh
   [PAGE]` replays Windows Basics from a fresh start to PAGE (`TRACE=` a
   guest path traces w16's side). On a machine without those two,
   `wb_walk.py ref|w16 STEP...` runs the same steps on either side in
   640x480 points -- `try` reaches the sizing exercise, `next`/`prev`
   are the Tutorial's own page buttons, each page setting itself up. The reference's pointer is aimed by
   homing it to the corner first, with WIN.INI's `MouseSpeed=0`.
2. **The reference's side: `win311vm.py start`**, then `type "win
   c:\windows\X.EXE"`, `key ret`, and the same keys; `shot NAME`.
3. **The same data and the same keystrokes on both, one state per
   shot.** Keys, not the mouse: the reference's pointer is relative and
   Windows accelerates it, so a click cannot be aimed. One test file --
   a heading, a blank line, a line longer than the window, punctuation
   -- on both C:s when the program reads one.
4. **Close programs by APP ID between runs, never by title** -- a wrong
   title leaves the old window open and the next run's keys go into it
   (Minesweeper's Esc is its boss key: it minimises).
5. **w16 at 1x** (`scale=1`, the default on a 1280-wide guest): it
   reports a 640x480 screen, as the reference has, so a window is the
   same size on both and a pixel is a pixel.
6. **`w16diff.py REF.png OURS.png --size W,H`** finds the window in both
   (a W x H black outline; or `--ref X,Y --ours X,Y`), prints how many
   pixels differ and where, in 20 x 10 clusters. **The SIZE must match
   first** -- a different size is the first difference. `--map
   X0,Y0,X1,Y1` prints a region of both as one character per pixel (`#`
   black, `.` white, `o` face grey, `+` shadow grey, `N` navy); read them
   row by row against each other. `--sheet OUT.png` writes reference,
   w16 and the difference in red, side by side -- what the maintainer is
   sent.
7. **Name what is not a drawing difference, never "fix" it:** the caret
   (it blinks, so its state at the shot is chance); the mouse pointer
   (the reference's shot has one); the PHASE of a 50% pattern where a
   window sits somewhere else on the two screens -- 3.1's grey text
   (GrayString) and focus dots are aligned to the SCREEN, and w16 lays
   DrawFocusRect's on the program's screen too (2026-11-08), so they
   match where the window is in the same place (the Windows Tutorial's)
   and follow it where toywm put it elsewhere; and a dialog's place,
   while it is toywm's (the roadmap item). Everything else is a
   difference to fix.
8. Fix, re-shoot on a fresh image, diff again until only (7) remains;
   then the GUI test (`w16_gui_test.py`, its expected pixels 3.11's
   too), and send the maintainer the before-and-after sheets.

**Programs and states compared:**

| Program | States | Result | When |
|---|---|---|---|
| Notepad | the window, File/Edit/Search menus, the control menu, Open, Save As, Find, About, a selection | frames, dialogs, scroll bars, menus, fonts matched by region (the round before w16diff.py); Find's caption rows 0 pixels on 2026-10-20 | 2026-10-19 |
| Minesweeper | the board, Game menu, Custom Field, Best Times, the name entry, About | matched by region | 2026-10-19 |
| Solitaire | Options; the board | Options 2152 pixels differed, now none but (7) | 2026-10-20 |
| Hearts | the welcome dialog; a game after OK | the dialog 381 differed, now none but (7); the game by eye (the felt's green fixed) | 2026-10-20 |
| Paintbrush | Options menu, Image Attributes, Brush Shapes, Edit Colors, Save As; the window at start and the Edit menu, w16diff'd at 636x408 | dialogs by eye: the same layout; the window 6229 differed, now 6006 -- the palette's pale colours (dithered at 16 colours there, solid here; with `colors=16` the palette is pixel-identical, 0 of 14694) and the line-width arrow's stretch (13 rows to 11: 3.1 drops 2 and 9, w16 6 and 12); the Edit menu 4366, now 98 (the dither's screen phase); Save As says "16 Color" there ("256 Color" here) | 2026-10-22 |
| Windows Tutorial (WINTUTOR.EXE) | its first page, the whole Mouse lesson (pointing, clicking, double-clicking, the drag demonstration, the drag exercise's seven pieces, the end page), with and without VGA.DRV; Windows Basics' first page (its second then needed a second top-level window with a menu bar and a child window with a caption, which w16 drew only from 2026-11-03; the next row walks on) | the first page none; the lesson pages none but the pointer, the hand's animation frame and TrueType's anti-aliasing (88 pixels of a large letter; 8 with `truetype=hard`); the demonstration's cycle 5.1 s here, 5.7 s there (it was several times faster before its pacing); each exercise step 300-380 pixels, the pointer and a callout's slanted edge (a polygon's edge one pixel off) | 2026-11-03 |
| Windows Tutorial, Windows Basics | its whole lesson, first page to last (47) (`wb_walk.sh`, `wb_walk.py`): Program Manager, the Accessories group opened, Write started, maximized and restored, minimized with Program Manager and restored from its icon, moved to the outline and back, then sized | every page 0 pixels but the drop caps' anti-aliasing and the arrows' polygon edges, after four fixes: a dialog given its owner's saved size by toywm (Write opened 640x480 on every run but the first), the focus left on a hidden popup's button, a push button's corners the parent's grey, a program's MoveWindow byte-aligned. The sizing exercise's "Size the window to the flashing outline" tip is drawn on the screen DC over Write, which w16 did not show; since the overlay (2026-11-08) the tip after a click on the outline is 0 pixels but Write's caption (3.11 keeps it active) and the pointer, and the sizing drag's tip too since a release over another of the program's windows goes to that window, as 3.1's did; the exercise itself (Write sized to the outline) and the pages after it match but for the pointer's shape. Since the keyboard menus (2026-11-15) the Tutorial's played Alt lights Write's File and its Downs drop it on Open..., and every page through 31 matches but for the pointer -- after two HC_GETNEXT asks an event while the menus have the keyboard, open menus in a program's screen reads, and SC_KEYMENU's title lit at once. Pages 38-47 (the sundae dialog, active and inactive windows) match but for the pointer and the drop caps since 2026-11-16 -- after a hidden dialog leaving the screen, SetFocus activating inside the call, an activation's erase of owed backgrounds, SetCursorPos through the fullscreen fit, 3.1's combo box height and list box rectangle, and a plain OK left plain by a dialog's first focus; pages 33-37 photograph the Open dialog dimmed where 3.11 has it lit (docs/roadmap/bugs.md) | 2026-11-07, 2026-11-08, 2026-11-15, 2026-11-16 |

**What to compare** -- each state, each of these:

| Area | Look at |
|---|---|
| The window as it opens | its default size; frame rows and columns; the corner notches; the caption's height, title, control-menu box, minimise/maximise buttons |
| The menu bar and each menu | bar height and its line; item rows, separators, check marks, grey items, accelerators; which item is lit when it drops from the keyboard |
| Scroll bars | arrows (head and stem), the button bevel, the thumb, the trough; a bar with nothing to scroll; where the bar meets the frame and the menu bar |
| Each dialog (Open, Save As, Find, About, the program's own) | outer size (it gives the base units), frame and caption, every control's font and place, list contents and case, combo buttons, drive and folder icons, which item is selected |
| The control menu (Alt+Space) | items, which are grey, which is lit |
| Text | the client's font, its row height and left margin; the caret; a selection's colours |
| The keyboard | Alt+letter, arrows across the bar, Esc from a menu (once, then again), F10, Enter on a grey item |

**3.11 at VGA, measured -- what w16 now follows:**

| Thing | 3.11 |
|---|---|
| Caption | 18 rows and a black line (W16_CAPTION 19) |
| Menu bar | 18 rows and a black line (W16_MENU_H 19); too wide for the window, it wraps -- rows 19 apart, no line between them, the line under the last (WinBench 3.1: Clipping, Disks and Help on a second row) |
| Main frame | black, 2 grey, black: 4; notches 22 from each outer corner, on the caption buttons' edges |
| Dialog frame | DS_MODALFRAME (or WS_DLGFRAME without WS_BORDER): black and 4 of navy all round, a caption the client's width edged white on its top and sides, its black line stopping at the white (Notepad's Find). WS_CAPTION alone: one black line, the caption straight inside it, no white (Hearts) |
| Control-menu box | 18 square; its bar 13 by 3, 2 in, 7 down, a shadow 1 down-right |
| Scroll-bar arrows | head 7 wide, stem 3 by 3, 7 long, centred; grey with a white shadow when there is nothing to scroll, over a white trough with no thumb |
| A top-level window's scroll bars | share their outer edge with the frame's inner line and the menu bar's line -- no second black line |
| Button bevel | white top and left, one deep (two on a push button); shadow two deep, the inner line stopping at the white |
| Push button | its four cut corners WM_CTLCOLOR's brush, and DefWindowProc's (white) when the parent answers nothing -- white corners on the Tutorial's grey button bar; its label centred in the face left of the edge's shadow by GDI's extent -- the overhang of a bold GDI made counts (Hearts' Help); the white two deep along the whole top and left; a disabled default button loses its thick edge; disabled text a 50% dither (GrayString), not grey |
| Check box, radio button | 13 by 13, the label 5 past it at (height - text + 2) / 2; the circle 3.11's stepped one, open (its background shows inside), its dot 7 wide; the focus round the label one wider each side and above, two below |
| Group box | its frame from half a line down, the label's cell 3 rows down, the gap 7 in, the label's cleared box counting the overhang; disabled, its label dithered too |
| Mnemonic underline | a row below the baseline (ascent + 1), a blank row between it and the letters; the letter's width plus the overhang of a bold GDI made |
| Menu bar | titles from the bar's left edge, each 8 in from its box, the box its text plus 16 -- rounded to the nearest 8 in a byte-aligned window (CS_BYTEALIGNCLIENT or CS_BYTEALIGNWINDOW: Program Manager, Notepad, Write), not in another (Minesweeper's Game, 54); a title that would cross the bar's right edge starts the next row unless it is the row's first; MF_HELP or a title starting `\b` (WinBench's Help) and those after it end at the LAST row's right edge |
| List box | whole rows only, the foot moved up (unless LBS_NOINTEGRALHEIGHT); rows of folders or drives 16, the picture's height |
| Combo box | shut, the font's height and 7; its button 17 wide, the arrow with a stem over a bar |
| Colours | navy 0000A8, face grey C0C7C8, shadow grey 87888F; dark green 00A857, teal 57A8A8, maroon A80057, purple A857A8, olive A8A857 -- a channel a step or two off 0x80 drawn as the palette's (Hearts' 0x007F00 felt is solid 00A857); stock and system-colour brushes the same (the VGA palette; ctl16.c's `w16_vga()`); an icon's too, its index chosen from the unshifted colour (icon16.c) |
| Icons | of a group's 32x32 pictures, the one with the most colours up to 16 (`bColorCount`): an 8-colour and a 16-colour one are both 4 bits a pixel (the Windows Tutorial's Calculator, Write, Calendar) |
| Restore | OBM_RESTORE: an arrow up over one down, Maximize's four rows each, two rows between |
| FrameRgn | the region less itself eroded by every offset up to nWidth by nHeight, diagonals too: a 1x1 frame round a slope two across a row is 3 pixels wide (the Tutorial's arrows) |
| Second top-level windows | no shadow (toywm's `WIN_HINT_NO_SHADOW`); CS_BYTEALIGNCLIENT kept to as one is made (the Tutorial's Write asked for at 288 is at 292) but NOT for the program's own MoveWindow (moved back to 288, it is at 288) |
| A hidden window | keeps no focus: hidden with its button focused, the button is not focused when it is shown again (the Tutorial's Continue, reused page after page) |
| Base units | System font 8x16; a template's `FONT 8, "Helv"` 7x13, drawn bold |
| A dialog's first focus | the first tab stop -- for a radio button, the CHECKED one of its group (Solitaire's Options opens on Draw Three); Tab the same |
| Units to pixels | in an OWNED dialog an x from the template's own position, each end truncated; in one owned by nobody (Character Map's main window) an x rounded, as MulDiv does; a y rounded; a width or height rounded (COMMDLG.DLL's templates: Open 264x134 at 36,24 is 462x218; Find 236x62 at 30,73 is 413x101; Character Map's edit at 230 is 403) |
| Font cells | System 16, Helv 8 13, Fixedsys 15 |
| Edit text | a multi-line edit's at the client's left edge; a one-line field's 2 in |
| CW_USEDEFAULT | 632x408 on 640x480 (Notepad, the first window, at 4,0); Paintbrush opened at 0,0 636x408 -- both reach to 636,408 (docs/roadmap/bugs.md) |
| COMMDLG | names and the filter in lower case; "c: label" with a drive icon; the current folder not selected |
| Menus | dropped from the keyboard: the first item lit even when grey; Esc goes back to the bar, a second Esc out |
| Menu items | rows the System font's height + 2 (18) from the row under the border, the label at the row's top 16 in; shortcuts a LEFT-aligned column 8 after the longest label, the border 15 after the longest; a one-pixel light-grey shadow from the second pixel; a grey item or title light grey, lit white with a 50% dither (measured on Paintbrush's and Notepad's, 2026-10-22) |
| Raster operations | on palette indices where the colours are static: an inverted colour is its index's complement (teal and red, light and dark grey), as Paintbrush's selected tool shows |

**Fonts and pictures are the user's own** (the decision "Win16's fonts
and pictures come from the user's own Windows files"): with 3.11's
`.FON` files and COMMDLG.DLL in drive C:'s `WINDOWS\SYSTEM`, Notepad's
text, caption and menu bar diff to ZERO pixels and Find to the caret and
one label's pixel; without them, SaunaOS's stand-ins at 3.11's cells. (Its
dropdown menus did not: measured on 2026-10-22, their rows, grey text,
shortcut column and shadow were w16's guesses, now 3.11's -- the table
above.)

**Still different, known:** a list box's top a row higher in 3.11; a disabled push
button's label a pixel right; the control menu's Move and Size (not
built) and Switch To; a dialog template's x, 3 px left of 3.11's
(Notepad's Page Setup at 17 where the reference has 20; y is exact);
ShellAbout's layout; the other dark colours of
the palette, whose mapping is not yet measured.

## Stages

0. **The format.** `tools/gen/gen_ne.py` builds NE executables from
   NASM-assembled 16-bit segments, so the test corpus needs no foreign
   toolchain and no Microsoft binary; `w16 --info FILE` prints a
   program's segments, imports and resources (the to-do list for a
   target program). The NE parser pledges before the first byte.
1. **The CPU.** `cpu16.c`: the 8086/186/286 integer instruction set
   and protected-mode segment loads against the selector table -- and
   **since 2026-11-01 the 386's**, what a compiler's /G3 put in 16-bit
   segments: 32-bit registers (their high words kept apart, so the API
   side's 16-bit writes keep them), the 66 and 67 prefixes with SIB, FS
   and GS, and the 386's 0F instructions; **since 2026-11-14 32-bit
   SEGMENTS** too -- CS's D bit (32-bit operands, addresses and EIP) and
   SS's B bit (ESP) -- and the 486's BSWAP, XADD and CMPXCHG, for the
   Watcom Win386 programs below. A host
   build runs the test programs; a **foreign check** compares it with
   the real CPU running the same code in a 16-bit LDT segment on the
   Linux host (`modify_ldt`), undefined flags masked -- and again in a
   32-bit one.
2. **A first window.** The toywm additions above; KERNEL's task
   start-up, USER's classes, CreateWindow, the message loop and
   DefWindowProc, GDI's BeginPaint/TextOut; the L3 frame. A NASM
   "hello" opens a 3.1-looking window in toywm that moves, repaints and
   closes.
3. **Standard controls and menus** (BUTTON, EDIT, LISTBOX, STATIC,
   menus from resources), dialogs from resources, then files, INI
   profiles and timers. **Begun 2026-10-19, aimed at Minesweeper, which
   PLAYS**: the NE resource table (`ne.c`, fuzzed), resources and
   LoadString (`res16.c`), the global heap (a selector a block, its
   handle the selector) and the local heap in DGROUP (`mem16.c`), GDI's
   objects -- DCs, bitmaps, pens, brushes -- with every ROP2 and ROP3
   from Windows' truth tables (`gdi16.c`, `blit16.c`), timers posted by
   the main thread's tick, the mouse capture, filtered Get/PeekMessage,
   MSG.pt, MoveWindow, and the PSP's environment a C runtime scans.
   **A display bitmap is 32-bit host pixels** (chosen that day over 3.1's
   device formats): a program treats a device bitmap as opaque, and a
   1-bit one keeps that it is one for the mask conversions. The INI
   calls read and write real files on drive C: (2026-10-19). **Menus and
   dialogs, 2026-10-19 -- Minesweeper complete**: the menu bar from a
   MENU resource (`menubar16.c`, drawn under the caption, its popups
   menu16.c's), TranslateAccelerator, and the dialog manager
   (`dialog16.c`): DialogBox from a DIALOG resource, BUTTON, STATIC and
   EDIT as w16's own classes, 3.1's dialog keyboard, MessageBox and
   ShellAbout; a dialog is an owned, modal toywm window of its own
   (`dlgwin16.c`, uapp's pixel dialog windows) -- `docs/decisions/gui-w16.md`,
   "A Win16 dialog is an owned window w16 paints". KERNEL's constants `__AHSHIFT`, `__AHINCR` and `__WINFLAGS`
   are patched at load. **Notepad,
   2026-10-19**: ONE WINDOW TREE (`wnd16.c`) -- every HWND, a child
   painting into its top-level window's buffer on the task thread --
   with w16's classes as C window procedures (`ctl16.c` BUTTON and
   STATIC, `edit16.c` EDIT with its text in the program's local heap,
   `list16.c` LISTBOX and COMBOBOX, `scroll16.c` a window's scroll
   bars), IsDialogMessage and modeless dialogs, a local heap that grows
   and has real moveable handles (`mem16.c`), KERNEL's and DOS's file
   calls on drives C: and Z: (`file16.c`), and COMMDLG (`commdlg16.c`)
   -- `docs/decisions/gui-w16.md`, "A Win16 window tree". **Fractional
   scales** (1.25x to 3x, `scale16.c`): a program's world is still drawn
   at 1x and scaled once, by the method its settings name -- Sharp,
   Pixels or Smooth. `w16 --trace FILE` logs every call into KERNEL, USER and
   GDI (Wine's `+relay`), which is how a stage-4 program's next stop is
   found. **Sound, 2026-10-20** (`sound16.c`): MMSYSTEM's sndPlaySound
   (a file, an event's alias or a WAV in memory) and waveOutGetNumDevs,
   USER's MessageBeep as the event 3.1 played for it, and SOUND.DRV's
   voices (OpenSound, SetVoiceNote, SetVoiceAccent, StartSound) as square
   waves -- BASIC PLAY's notes, value 37 middle C, at the tempo set. An
   event plays what drive C:'s WIN.INI `[sounds]` names, when the file is
   there (the user's own 3.11 copy, as with fonts), else SaunaOS's chime;
   the `sounds` setting picks 3.11's, SaunaOS's or none. w16 plays through
   `soundd` only (`usnd_set_daemon_only()`: no `device` promise), under
   the program's short title in the Volume panel.
   `tools/tests/sweep/w16_sound_test.py` hears all three on the host.
   **DK's CD-ROM Tietosanakirja TIEDE, 2026-11-01** (a 1995 encyclopaedia,
   the maintainer's own disc, never in the repo) starts and draws its main
   screen and menus: the 386 above; WING (`wing16.c`, an 8-bit DIB whose
   bytes the program writes, pulled into GDI's pixels before GDI looks
   and pushed back after each call); waveOut (`wave16.c`, buffers copied
   and decoded at waveOutWrite -- PCM, and MS and IMA ADPCM through
   `lib/uadpcm` as Windows' ACM mapper took them -- played through
   `soundd`, or into a silent device with none running); MSCDEX and CD
   drives (`cd_drives`), a drive's label (`label_X`, else its folder's name); a huge
   block's selector limits reaching its end, as enhanced mode set them;
   and message boxes BEFORE the main window, which uapp's
   `UAPP_NO_TOPLEVEL` and toywm's unowned dialogs made possible. Its
   popups open where it puts them, kept there as its window moves
   (toywm's placed dialogs, 2026-11-01). **Its videos play through w16's own
   MCI** (2026-11-05, `mci16.c`; the decision "Win16 video plays through
   w16's own MCI"): an AVIVideo device over `media/uvid_play.h`, the
   pictures drawn into the window MCI_WINDOW names and shown at once, the
   sound through `soundd`. DK opens with MCI_OPEN (type AVIVideo, an
   element, wait), sets the time format, seeks, asks MCI_WHERE's source,
   gives MCI_WINDOW its panel, MCI_SETVIDEO a palette handle (ignored: the
   picture is 24-bit), MCI_PUT a destination, plays from and to without
   notify and polls MCI_STATUS's length and position to the end, then
   stops and seeks back. Other MCI devices (waveaudio, sequencer,
   cdaudio) answer MCIERR_DEVICE_NOT_INSTALLED.
   **Write, 2026-10-20**: the mapping modes and DPtoLP/LPtoDP, a DC's own
   clip rectangle (IntersectClipRect, SelectClipRgn), SaveDC and
   RestoreDC, SetTextJustification, Ellipse, Polygon and PolyPolygon,
   underline and strike-out, EnumFonts, GetCharWidth and the TrueType
   faces above; a CS_OWNDC window's DC keeping its state between paints
   (Write selects its font once); a parent's paint repainting the
   children it covered, since w16 painted a window whole (Write's ruler --
   replaced 2026-11-03 by update regions: the children an invalid area
   covers are owed a paint, and EndPaint no longer repaints them all,
   04593b85);
   the SCROLLBAR class; menus changed at run time (InsertMenu,
   ChangeMenu...); ChooseFont from COMMDLG's own template, the TrueType
   mark taken from the user's COMMDLG.DLL; the clipboard, OLECLI and
   PlayMetaFile above. The bugs it found were older ones: DOS's get-folder
   call must answer AX=0100h (Write scans for that 0), OpenFile wrote all
   136 bytes of an OFSTRUCT over a 132-byte buffer (its saved registers),
   and a program tracking Shift and Ctrl itself heard no key for them.
   `w16 --trace` now ends each call with what it answered, and a fault's
   report carries the stack's top words.
4. **Real programs**, the user's own copies (none ship): run each,
   read its unimplemented list (the launcher's calls window), implement,
   repeat. A second top-level window is a popup on the dialogs' machinery
   (its own toywm window); one covering the reported screen goes
   fullscreen, centred on black (Paintbrush's View Picture, 2026-10-22).
   One that is no dialog -- an overlapped window, a popup with a caption
   -- is framed as the main window is since 2026-11-03 (`w16_popup_framed()`):
   frame16.c's frame and buttons, its own menu bar (the class's when
   CreateWindow names none), moved and sized through toywm, minimized to
   an icon and maximized to the screen by w16 as 3.1's USER did; a
   CS_BYTEALIGNCLIENT class's window moved right to put its client on a
   multiple of 8 (the Windows Tutorial's Program Manager, at 308). A blit
   reading the main window sees these windows over it, as a screen DC did
   on 3.1, and toywm stacks an owned window over its owner. Drawing on the
   screen DC (`GetDC(0)`, `CreateDC("DISPLAY")`) lies over them too since
   2026-11-08: what a call changes on a popup goes into an overlay of that
   popup's (`screen16.c`), shown until the popup repaints there, moves,
   is sized or hides. And a mouse event toywm keeps on the window it was
   pressed in, falling outside it, goes to the program's window under the
   point when no capture is taken (`input16.c`'s `top_under()`), as 3.1
   sent each to the window under the pointer. A resize repaints all of a window's client only for a class with CS_HREDRAW (a new width) or CS_VREDRAW (a new height), as 3.1 did; otherwise only the strips it uncovered (`dialog16.c`'s `resize_owed()`). ShowWindow with SW_SHOW, SW_SHOWNORMAL, SW_SHOWMAXIMIZED or SW_RESTORE on a popup already shown, and SetActiveWindow, activate it (`W16_POST_ACTIVATE`, toywm's `WIN_REQ_ACTIVATE_OWN`). SetFocus into another top-level window activates it too, and INSIDE THE CALL, as 3.1's did: `w16_activate()` makes it the program's active window (`active_top`, 3.1's hwndActive), raises it, and sends WM_NCACTIVATE to the window that was and to it, whose DefWindowProc dims and lights the captions -- the main window's too -- and when it RAISES a window over another every window's owed background is erased at once (`w16_erase_owed()`, 3.1's synchronous paint after SetWindowPos; an activation that raises nothing erases nothing, syscolor.exe) before toywm hears; a program reading the screen straight after sees what 3.11 showed. "Another" is judged against `active_top`, so focus given back to the active window activates nothing; toywm's focus changes reach the program as W16_WM_ACTIVATE, and those older than the program's own activation are dropped (`w16_activate_reported()`) -- decisions/gui-w16.md, "A Win16 program's window is activated inside its own call". A placed point (SetCursorPos) goes up by the ceiling, `w16_point_up()`, so it reads back as itself at 1.25x and 2.25x. A child with a
   caption has 3.1's frame, caption and buttons as its non-client area
   since the same day: its scroll bars inside that frame and under the caption (`scroll16.c`'s `bar_box()`); a press there is WM_NCLBUTTONDOWN with the part's
   hit code, which DefWindowProc turns into WM_SYSCOMMAND -- moved and sized
   with an outline, minimized to an icon in its parent, maximized with its
   frame outside the parent's client -- and a maximized popup asks
   WM_GETMINMAXINFO where to go; SW_SHOWNORMAL and SW_RESTORE put a
   maximized or minimized one back. A screen read lays on what each one
   has DRAWN SO FAR, not its last shown frame -- the Tutorial paints its
   Program Manager's group and photographs it with no wait between -- and
   a journal hook's HC_SKIP waits until the program has taken the event it
   played, so a hook that unhooks and posts on its last one has its click
   arrive first. Walked with the Windows Tutorial's Windows Basics to its
   Minimize page (2026-11-05), on through its sizing exercise (2026-11-08) and to its last page (2026-11-16), each page within the pointers, TrueType's
   anti-aliasing, a polygon region's edge a pixel off 3.11's along part of
   the Tutorial's arrows (neither pixel centres nor integer scan lines fit
   both arrows measured), and a disabled push button's label a pixel off
   (`fullwin.exe` checks each fix).
   **Program Manager, 2026-11-03** (Windows 3.1's own shell): MDI
   (`mdi16.c`) -- the MDICLIENT class, DefFrameProc, DefMDIChildProc,
   TranslateMDISysAccel, CalcChildScroll; one document active, the
   Window menu's numbered list (More Windows... past nine), one maximized
   for all with its control-menu box and Restore in the frame's bar
   (menubar16.c's bitmap items) and its title after the frame's, tile,
   cascade and the row of icons, 3.11's 75 pixels apart (SPI_ICONHORIZONTALSPACING's default, from its Desktop dialog) -- and
   WS_CLIPSIBLINGS honoured (wnd16.c and gdi16.c keep what lies over a
   window and put it back), a child's control menu, Alt+-, WM_NCACTIVATE
   for the frame. Icons as 3.1 held them (`icon16.c`): every HICON, a
   LoadIcon one too, a global block -- CURSORICONINFO, AND rows, XOR rows
   in VGA's four planes -- which Program Manager locks, grows and fills
   from its .GRP files (DumpIcon, CopyIcon); a discarded global block
   (`mem16.c`: GlobalReAlloc to 0, GlobalLock NULL), which it loads its
   groups into. SHELL's ExtractIcon family, FindExecutable and
   ShellExecute by WIN.INI's `[extensions]`, and WinExec starting a
   second w16 through the compositor (`shell16.c`, toywm's
   `WIN_REQ_LAUNCH`: `docs/decisions/gui-w16.md`, "A Win16 program starts
   another through the compositor"). `w16 --install` writes Setup's
   groups and `w16 --groups` one per Retro Launcher folder (`grp16.c`,
   3.1's "PMCC" format, the checksum Program Manager checks), each run
   under a lock file, Setup's numbered after the launcher's, and
   PROGMAN.INI's `display.drv` written as Setup wrote it -- without it
   Program Manager converted every icon on its first run, and a group of
   forty programs outgrew its 64 KB block. Exit Windows closes it:
   DefWindowProc answers WM_QUERYENDSESSION TRUE, as Windows' did. Compared
   with real 3.11 (Main, its items and the icon row match to the pixel
   but for MS-DOS Prompt, whose PIF Setup made), and
   `samples/mdi.asm` tested in `tools/tests/gui/w16_gui_test.py`.
   **Calculator, 2026-10-20**: the
   x87 (`cpu16_x87.c`) -- each ESC instruction run ON THE HOST'S x87
   between an FRSTOR and an FNSAVE of the program's state, so results,
   rounding and unmasked-exception responses are a real 387's
   (`docs/decisions/gui-w16.md`, "A Win16 program's x87 is the host's own")
   -- and WIN87EM (`win87em16.c`): `_fpMath`'s thirteen functions as
   3.11's WIN87EM.DLL answers them (read from its code), and an unmasked
   exception raising INT 75h at the next waiting instruction, which
   far-calls the C runtime's handler with AL = 81h-8Bh and runs the
   instruction again; `w16 --trace` logs each. The loader skips OSFIXUP
   relocations (Windows rewrote those instructions only with no
   coprocessor), and `__WINFLAGS` and GetWinFlags both say WF_80x87.
   Calculator's main window is a DIALOG template of its own class
   (SciCalc): such a template with no owner, while no main window
   exists, becomes the main window, its menu the template's, and
   DefDlgProc and IsDialogMessage serve it. GDI gained RoundRect, Arc,
   Pie and Chord, and every shape's inside is now filled with the DC's
   ROP2 mix and its edge drawn once (Calculator presses a button by
   drawing its RoundRect twice in R2_NOTXORPEN). Ellipses and rounded
   corners follow 3.11's own midpoint ellipse, row for row, measured off
   Calculator and `samples/shapes.asm` run on both; both views of
   Calculator then match real 3.11 to the pixel, and seven calculations'
   displays -- sin, pi, log, 100!, log 0, a root, 1000! -- read the same.
   **Lighthouse, 2026-11-14** (Sierra's 1996 adventure, the user's own
   CDs, never in the repo): its Windows 3.1 build is a WATCOM WIN386
   program -- a 16-bit NE supervisor that asks DPMI for 32-bit flat
   segments and runs Sierra's SCI3 interpreter in them, calling Windows
   through its own 16-bit glue. Open Watcom's `shootgal` sample built
   for win386 was the smaller first step. It took the linear arena
   (`lin16.c`) and 32-bit segments in the CPU above; DPMI's descriptor
   and memory calls (`dpmi16.c`, Wine's krnl386 `int31.c` the shape);
   KERNEL's selector calls (AllocSelector, the CS/DS aliases,
   PrestoChangoSelector, Get/SetSelectorBase and Limit) and its
   first-megabyte selectors (`__F000H`'s BIOS date, which Watcom's
   start-up reads to tell a PC from a PC-98); IN and OUT answered as an
   AT's CMOS clock, PIT and VGA status, any other port an empty bus
   (`io16.c`). Sierra's Setup installs it from the CD image: VER's
   version calls, BeginDeferWindowPos, RedrawWindow, GetFileTitle,
   waveOutGetDevCaps, INI files read on any drive (its LANGUAGE.INF
   names the product), and DOS's find state kept IN THE DTA, as DOS kept
   it, so a search inside a search no longer ends the outer one (Setup
   copied one `*.pat` of three). The game then draws its title, follows
   the mouse and plays its intro: waveOutReset now ends a pause, as the
   API's documentation says (the next waveOutWrite starts playing) --
   SCI opens, pauses, resets and writes without a restart, and waited
   on its first sound forever. It runs FULLSCREEN: a captionless main
   window covering the 640 x 480 (Lighthouse's, Setup's backdrop) is fitted
   to SaunaOS's screen at the largest quarter step that keeps 4:3, centred
   on black, its dialogs at the same scale (`docs/decisions.md`); w16
   maximizes a main window toywm cannot size, through WM_GETMINMAXINFO. Its
   own pointer only: LoadCursor of a cursor the module lacks is NULL, as on
   3.1, and SCI answers WM_SETCURSOR with SetCursor(NULL) -- which w16 now
   sends, as 3.1's input did, for each mouse message a program takes from
   its queue outside a capture; DefWindowProc's answer is the class cursor,
   which w16 had applied itself on every move, over SCI's. Setup's menu matches
   3.11's side by side: DefDlgProc erases with the CTLCOLOR_DLG brush the
   dialog answers, and a static draws in the text colour WM_CTLCOLOR set
   (`samples/fullscr.asm` checks all of it). Esc skips a movie: SCI then
   polls its last buffers' WHDR_DONE in a loop that calls nothing, which
   3.1's driver set at interrupt time -- w16 now marks played buffers from
   the CPU's tick (every 64K instructions) as well as at each call, and
   answers DOS's disk reset (INT 21h 0Dh), which it calls next. Its speed is the CPU's: 20 MIPS under KVM
   before the descriptor cache, ~29 after (`tools/bench/cpu16_bench.py`
   on the host: 51 -> 89); ~11 on the ASUS, then ~21 once the scheduler
   stopped halving a lone busy process and `PeekMessage` slept only in a
   tight poll (2026-11-15). A JIT is planned: `docs/design/w16-jit-design.md`. Setup's Program Manager group, a CD change
   for disc 2 and the speed are on the roadmap.

   **A benchmark and a Visual Basic 3 program, 2026-11-15**: a benchmark
   (WinBench 3.1) runs -- INT 1Ah as the BIOS clock (`file16.c`), its disk
   test's `_lwrite` from one byte further into its 0xFE00-byte buffer each
   block done in full as 3.11 did (2026-11-16, `rw()`), ES zeroed by
   GlobalFree when it held the block (measured on 3.11), and its phase
   labels shown while it works for minutes without asking for a message
   (`w16_gdi_busy_flush`),
   `__0000H` and `__0040H` as ONE memory with a live tick at 0040:006C,
   GetProcAddress answering a KERNEL constant as FFFF:value, resource
   lookup through RT_NAMETABLE, WinHelp's `FILE.HLP>window` form, and
   FindWindow finding Help's window through hlpbroker's answers
   (`docs/decisions.md`). `__WINFLAGS` and GetWinFlags say a 486
   (0x0429). A Visual Basic 3 program (WinTune 2.0) starts: resource
   padding past the file's end accepted, the Global* calls answering a
   module's own segments, LocalInit heaps in global blocks, AccessResource
   a real DOS handle. It stops at its Graphics Server, a DLL two programs
   share -- `docs/design/w16-tasks-design.md`. A TrueType face asked by full name
   ("Times New Roman Bold") picks family and style.

## Not planned

- Running DOS programs here: a layer of its own on this CPU, planned in
  `docs/design/dos-design.md` (routed 2026-12-01).
- Shipping any Microsoft file. Programs and fonts are the user's own.
- 32-bit Windows (Win32s, PE): another API, another project. **A Watcom
  Win386 program is not one**: it is an NE whose 16-bit supervisor builds
  32-bit flat segments through DPMI (`dpmi16.c`) and calls the Win16 API
  for its 32-bit code, so it runs on w16 as it ran on 3.1 in enhanced
  mode (stage 4, Lighthouse).
