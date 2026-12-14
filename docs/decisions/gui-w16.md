# Decisions: GUI: running Windows 3.x programs (w16)

How w16 maps Win16 windows, fonts, DLLs and drawing onto SaunaOS.

Part of **[docs/decisions.md](../decisions.md)**, which indexes every
decision in this project and is GENERATED from these files -- run
`tools/gen/gen_decisions_index.py` after adding an entry here, or
`tools/checks/check_docs.py` will fail.

Write the reasoning HERE, in full: an entry that cannot be understood
without opening something else is not finished.

---

## A Win16 dialog is an owned window w16 paints, its controls w16's own

Chosen 2026-10-19 from the "Minesweeper in w16" mockups, over drawing
it in a toolkit popup as the Application Error box is.

A 3.1 dialog was a top-level window OWNED by the program's: above it,
the owner frozen while it was up, a click elsewhere doing nothing, no
taskbar entry. Wine keeps that shape, and so does w16: a dialog is a
uapp dialog window (`UAPP_WIN_MODAL`, toywm's owned windows) with no
chrome of toywm's (`UAPP_WIN_NO_DECOR`), and w16 paints the dialog frame
and the controls itself, as it paints the program's own frame. A popup
would have been less code, but a press outside it dismisses it -- a
Cancel 3.1 never did -- and it cannot be moved. The owned window is also
the first half of the "several top-level windows per uapp process"
item Notepad and Write need.

THE CONTROLS ARE W16'S, IN C. BUTTON, STATIC and EDIT were USER's own
window classes on Windows; w16 writes them the same way, on the task
thread, telling the program's dialog procedure what happened with
WM_COMMAND. Since 2026-10-19 they are child windows of the window tree
("A Win16 window tree...", below) that paint themselves into the
dialog's buffer, and the main thread only copies that buffer and draws
the frame. 3.1's dialog keyboard (Tab, Enter, Esc, mnemonics) is
IsDialogMessage's, reading the Shift and Alt each queued key message
carries.

OPENING A MENU IS A ROUND TRIP. Windows sends WM_INITMENU and
WM_INITMENUPOPUP before a popup shows, so a program can tick and grey
its items; the program runs on the task thread, so the main thread asks
the task (a w16-internal message GetMessage consumes), the task sends
those, and only then is the popup built from the menu as it now stands.
Opening it straight away would show last time's ticks.

## A Win16 window tree: every HWND in one table, a child painting into its top-level window

Chosen 2026-10-19 from the "Win16 Notepad" canvas (one window tree,
over letting only w16's own controls be children), when Notepad -- an
EDIT filling its main window -- needed a child window at all.

Windows 3.1 had one tree: every window had a parent (or an owner), a
child had no surface of its own but a rectangle of its top-level's, and
a WM_PAINT went to a parent before its children so they drew over what
it erased. Wine keeps that shape with an X or Wayland surface per
top-level window only. So does w16: the main window, a dialog and every
child -- a program's class or w16's BUTTON, EDIT, LISTBOX -- are one
table of `struct w16_wnd` with parents; a top-level window has a
client buffer, and a child's window DC draws into that buffer at the sum
of its ancestors' places, clipped to each one's client area. A built-in
class is a C window procedure in the class table, called by
SendMessage exactly where a program's far pointer would be, so a
program cannot tell a w16 control from its own.

ALL CLIENT PAINTING MOVED TO THE TASK THREAD, controls included. Before,
the main thread drew a dialog's controls from state the task kept; now
it only copies buffers and draws frames. The reason is the next
paragraph: an EDIT's text lives in the program's memory, which the task
may move (LocalReAlloc) while the main thread draws, and the main
thread must never read it.

AN EDIT KEEPS ITS TEXT IN THE PROGRAM'S LOCAL HEAP, as Windows' did.
Notepad asks for it with EM_GETHANDLE, reads a whole file straight into
the block, and hands it back with EM_SETHANDLE; a copy in w16's memory
would not see a byte of that. So the local heap grew two things it
lacked: it GROWS (it sits after the stack, and the segment's limit
rises toward 64 KiB -- Notepad's NE header asks for a 2 KiB heap and
counts on that), and a MOVEABLE handle is a real one, a four-byte entry
the block's offset lives in, so a handle survives its block moving.

A PROGRAM SEES DRIVE C: AND DRIVE Z:, Wine's shape: C: is the Win16
folder (its WINDOWS holds the INI files), Z: is the whole SaunaOS tree.
The sandbox follows: the tree read-only, `/home` and drive C:
writable. Letting a Windows program change system files would buy
nothing a user asks for and is exactly what a hostile one would want;
Wine gives Z: full access because it has no sandbox to keep. A DOS
handle opened for reading and writing is TWO SaunaOS descriptors with a
position w16 keeps, because a SaunaOS descriptor reads or writes, never
both (`fcntl.h`).

## Win16's fonts and pictures come from the user's own Windows files, else SaunaOS's own

Chosen 2026-10-20, from the "Win16 real fonts option" canvas (A + B,
every .FON), after a pixel comparison with a real Windows for Workgroups
3.11 showed text and COMMDLG's folder pictures as the last differences.

Windows 3.x drew in bitmap fonts -- VGASYS.FON's System, VGAFIX.FON's
Fixedsys, SSERIFE.FON's MS Sans Serif -- and its Open dialog's folders
and drives came from a bitmap in COMMDLG.DLL. Wine does what this does:
it uses a Windows folder's own fonts when they are there (through
FreeType, whose `winfnt` driver reads .FON) and draws its own otherwise.

**No Microsoft font or picture is in SaunaOS, not even as code that
reproduces it.** A pixel-for-pixel copy is still a copy of the artwork,
however it is stored or generated. So w16 reads the user's own files
from drive C:'s `WINDOWS\SYSTEM` at run time -- `.FON` through
`lib/winfnt` (checked against FreeType by `tools/hostchecks/winfnt_hostcheck.py`),
COMMDLG.DLL's bitmap 576 through w16's own NE parser -- inside its
sandbox, since both are input from outside. Without them it draws
saunaos's own: Liberation and DejaVu at 3.11's cells (16, 13, 15) and
units (8x16, 7x13), and folders in the same manner (a yellow dither, a
grey foot, a black edge) but of its own shapes. The comparison
measurements behind every other pixel are facts about how 3.11 laid
things out -- sizes, places, rules -- which w16 follows; they are not
artwork.

Each missing font falls back on its own: a drive C: with only
VGASYS.FON still gets the real System font. The `fonts` setting (global
and per program) chooses stand-ins outright.

## The launcher is Retro Launcher: no "Windows" in an app's own name

Chosen 2026-10-20, renaming "Win16 Programs" (7f9a32bb). Its source sat
in `userland/win16/` beside w16's `userland/utils/w16/`, one letter apart and
saying neither what they were. The maintainer's first pick was "Windows
3.x Programs"; it changed after this:

**"Windows" is Microsoft's trademark, and a product NAMED with it is what
Microsoft has acted on** -- it sued Lindows, which became Linspire. Using
the word to DESCRIBE what something runs is ordinary (Wine's own pages
do), so the rule here is: no "Windows" in an app's title, binary, app id
or source folder; "Windows 3.x" in descriptive text only (the Start
menu's Comment=, the run card's "a Windows 3.x program"). "Win16" stays
the API's name in docs and code, as WOW was never used (w16-design.md).
The emulator keeps its name, `w16`, and its settings files keep theirs
(`~/.config/win16.conf`), so the rename moved no setting.

## A Win16 window shows its last complete frame, as a Wayland surface shows its last commit

Chosen 2026-10-20, after resizing Solitaire flashed its cards and showed
the deck under them. w16 has two threads: the program's paints into a
top-level window's buffer, and the main thread composes that buffer into
the toywm window whenever toywm asks for a frame -- every frame of a
resize drag. It read the buffer halfway through a repaint: the felt
erased, a pile's lower cards drawn, the top ones still to come (4 of 12
mid-drag frames in a probe).

The obvious fixes are a lock held over the whole repaint (the main thread
then stalls behind the emulated CPU, and a program that paints outside
WM_PAINT never releases it at a good moment) or double-buffering by
swapping at the end of WM_PAINT (Win16 programs draw through GetDC at any
time, so there is no "end of the paint"). Wayland's answer is the one
that fits: a surface's content changes only on `wl_surface.commit`, which
the client sends when the frame is whole. w16's commit point is where a
Windows program is idle by definition -- it asks for its next message
with no WM_PAINT owed (`w16_gdi_flush()`) -- and then each top-level's
buffer is copied to the frame the main thread draws. A program that is
never idle (a busy queue) commits between messages, at most every 30 ms,
still never while a paint is owed. Measured after: 0 of 12.

## A Win16 program's own DLL is bound by w16's loader, its exports' prologues patched

Chosen 2026-10-20 for Hearts and CARDS.DLL. A DLL could have been
answered in C, as Windows' own modules are; but a program's DLL is the
program's code (Hearts' card drawing), so it is loaded as Windows loaded
one: its segments get selectors, its relocations bind through the same
code as the program's (Windows' modules to one thunk selector each, a
by-name import through w16_names), its LibEntry runs, its local heap is
its own -- a KERNEL local-heap call works on the heap in DS's segment,
swapped in for the call -- and every exported entry flagged for shared
data has its `push ds; pop ax` (or `mov ax, ds`) rewritten to `mov ax,
DGROUP`, which is what Windows' and Wine's loaders do so that a call from
the program arrives with the DLL's data segment rather than the caller's.
A DLL is loaded once and kept until the program ends: FreeLibrary counts,
nothing unloads, because no program w16 runs depends on a library going
away and an unload would have to prove no far pointer into it survives.

## Windows' own DLLs are w16's code; a program's redistributables run as shipped

Chosen by the maintainer 2026-11-15, while WinTune 2.0 (a Visual Basic 3
program) was being brought up. Wine draws the same line: the DLLs that
ship WITH Windows (KERNEL, USER, GDI, COMMDLG, SHELL, MMSYSTEM, TOOLHELP,
VER...) are its own builtin reimplementations, and third-party
redistributables -- VB runtimes, MFC and VC runtimes, VBX and OCX
controls -- run as the vendor's native DLL, installed beside the program
or by `winetricks`. w16 follows it: a module a Windows 3.11 installation
provides is answered in C; a DLL a program brings is loaded as it is
(the entry above).

The case against writing our own VBRUN300.DLL is its size, not its
interface: it exports three entry points (WEP, VARPTR, THUNRTMAIN) yet
holds the whole VB3 runtime -- ~390 KB of p-code interpreter and forms
engine in an undocumented format -- while running Microsoft's costs only
the calls it imports (300, most already answered). Neither is shipped in
SaunaOS or fetched by it: a program carries its runtime, as WinTune does,
and one that assumes it is installed is to ASK for the file (roadmap).

## Win16 calls are documented in their handler's comment

Retro Launcher's calls window lists every Windows call a program imports,
and the maintainer asked for each to say -- at length, on demand -- what
it does and how w16 answers it: an **About** on a call that works, a
**Why?** on a stand-in. That is 285 calls today, and one more with almost
every program w16 learns to run.

**The text lives in the C file, as a fixed comment block above each
handler, and the pages are generated from it.** `// Name(args) -> type`,
`// Windows: ...`, `// w16: ...`, and for a stand-in `Why:`, `Notice:`,
`Whole:`; `tools/gen/gen_w16_calls.py` turns them into
`/usr/share/doc/windows/calls.md` and `stand-ins.md` at seed time, and the
build fails on a call without its block. Wine does exactly this: each
exported function carries a comment block in a set shape and Wine's API
reference is generated from it (`tools/c2man.pl`). The reason is the one
CLAUDE.md gives for preferring facts that cannot go stale: a description
beside the code it describes is read whenever the code is, and changed in
the same diff; a page elsewhere is changed when someone remembers.

**The calls w16 does NOT answer were added 2026-10-23, in the same
shape, in `userland/utils/w16/missing16.c`** -- a C file with no code, beside
the handlers, so implementing a call moves its block a few lines rather
than across formats (the generator refuses a block left behind for a
call an API table now answers). Rather than all of the roughly 1,680
missing exports Wine's spec names, the blocks cover the 431 that Windows
3.11's own 225 programs and DLLs import, measured over them; any other
missing call gets a card made of what w16 knows (its kind, or that an
export with no name is a DLL's own), so the What? cell never opens on
nothing. Many of the 431 are Windows' internals -- USER's calls into
KERNEL, a driver's into GDI -- which a program never makes; saying so is
the explanation.

**Why not the obvious hand-written page.** The stand-ins page shipped
first as hand-written Markdown (9410a0a8) -- 18 sections, fine at that
size. At 285, a page apart from the code is a second copy of every
handler's behaviour, and nothing but care keeps them equal; checking that
each call HAS a section (as check_docs did) says nothing about whether
the section is still true. The stand-ins moved into the C files in the
same change, so there is one source.

**Why not a field in the API table** (`{ 121, api_SetWindowsHook, "..." }`):
the strings would ship inside `/bin/w16` for every run of every program,
and a table row of prose is unreadable as code. A comment costs the binary
nothing.

**This is a deliberate exception to "a comment's length tracks how
surprising the code is"** (CLAUDE.md). A two-line block on a handler as
plain as `lstrlen` says nothing a programmer needs -- but it is not
written for the programmer: it is the user-facing documentation, kept in
the one place it cannot drift from. A trap the code needs still goes
above the signature as an ordinary comment, which the generator does not
show.

**The words are our own.** `Windows:` describes what Windows 3.1 did in
saunaos's own words, never Microsoft's documentation's text, and `w16:`
is read from the handler, not from what it was meant to do: several
blocks written for this change found behaviour the old one-line comments
did not say (GlobalAlloc refuses a block over 64 KB; InvalidateRect marks
the whole window; dashed pens draw solid; GetKeyState knows only Shift,
Ctrl and Alt).

## A Win16 TrueType face is the user's own .TTF, else a metric twin, laid out by its device tables

Chosen 2026-10-20 from the "Write: TrueType in w16" canvas, built from
screenshots of Write running: T2 over T1 (Liberation always) and over
3.11's bitmap faces at the nearest size (what w16 did before).

A Write document names its faces -- Arial, Times New Roman, Courier
New -- and was laid out in them, so a substitute must have the SAME
ADVANCES or every line breaks somewhere else. Wine and every Linux
desktop answer with the metric twins (Liberation Sans and Serif, made
for exactly this; DejaVu Sans Mono for Courier New's fixed pitch), and
w16 does too when drive C: has no fonts. When it has them, the `fonts`
setting that already takes 3.11's .FON files from C: takes its .TTF files
as well: the outlines are Microsoft's, so the text is the program's own
type, drawn by SaunaOS's ttf.c (3.11's hinter is not reproduced; stems are
softer than the real one's).

**Advances come from the font's DEVICE tables, not its outlines.**
GDI laid out TrueType text by the hinted widths the font stores per size
(hdmx) and a cell per size (VDMX), and never kerned. Scaling the design
advances instead -- what a modern text stack does -- can miss a glyph's
hinted width by a pixel, and the misses add up along a line until a word
wraps differently; with hdmx and VDMX w16's lines matched real 3.11's to
the pixel on the reference VM. A font without the tables falls back to
scaled advances.

**Why not the bitmap faces, as before.** 3.11's .FON files stop at a few
sizes and have no Arial; Write offers a TrueType face at any size, so a
bitmap stand-in turned a document's layout into a guess.

## A Win16 OLE object is kept as its bytes and drawn from its picture, never served

Chosen 2026-10-20 for Write: "Objects drawn, not editable", over running
the object's server (Paintbrush, Sound Recorder) as a second Win16
program.

OLE 1.0 is two programs talking over DDE: the container keeps the
object's bytes and a picture of it, and to edit it starts the server
named in the registration database and hands it the native data. w16
does the container's half only. OLECLI reads the object from the
program's stream in [MS-OLEDS] 2.2's persistent format and KEEPS EVERY
BYTE IT READ, so saving writes the object back unchanged -- a document
opened in w16 and saved goes back into real 3.11 whole, which was
checked byte for byte. It draws from the presentation the object carries
(a metafile, a DIB, a device bitmap), or for Paintbrush, which stores
none, from the BMP that is its native data.

**Why no server.** Editing needs DDE between two w16 tasks, SHELL's
registration database filled from the user's own REG.DAT, and the
server programs themselves -- Paintbrush and Sound Recorder are the
user's copies, untested in w16. That is a stage of its own; drawing is
what makes a document READABLE, and it costs none of that. The
registration database answers as empty, so Insert Object lists nothing
rather than offering a server that cannot start. A picture pasted from
saunaos arrives as a static object, which needs no server in Windows
either.

**Why one shared metafile decoder.** A metafile is how OLE objects and
the clipboard carry pictures, and a hostile document can hold any
bytes; `userland/libs/media/uwmf.c` parses records (bounds-checked, fuzzed by
`uwmf_hostcheck.py`), and w16's PlayMetaFile replays them through its
own GDI calls, so one parser serves anything else that ever reads a
.WMF.

## A Win16 program's x87 is the host's own, an instruction at a time

Chosen 2026-10-20 for Calculator ("Host FPU per op", over a softfloat
and over C doubles). A Windows 3.1 program does its floating point in
x87 instructions -- real ones in the file, with OSFIXUP relocations
Windows used only to turn them into emulator interrupts when there was
no coprocessor -- so w16's CPU needs an 80-bit x87 with a 387's rounding,
transcendentals and exception responses.

**What others do.** Windows 3.1 ran the instructions on the machine's
FPU, or emulated them in WIN87EM. Wine ignores the fixups and lets the
real FPU run them. DOSBox's x86 build runs each guest FPU instruction on
the host's x87 (its `FPU_X86` core); its portable core uses `double`.
QEMU and Bochs carry a softfloat floatx80.

**w16 copies DOSBox's x86 shape.** The program's state lives on the
host's FPU while the CPU runs, and each instruction runs there as
itself: the interpreter's from a stub (`ESC [rax]` on a host buffer for
a memory operand), translated code's inline on the program's memory.
The state is FNSAVEd into an image only when C reads it or the CPU calls
host code, and FRSTORed at the next x87 instruction (`cpu16_x87.c`;
until 2026-12-06 every instruction was FRSTOR, the instruction, FNSAVE,
two thirds of Quake's time -- `docs/design/w16-jit-design.md`, "The x87
in translated code"). SaunaOS and its development host are both x86-64, so the
host's x87 is always there, and being a real one is the whole point: the
results are a 387's to the last bit, which `cpu16_hostcheck.py` holds to
the CPU it runs on. A softfloat is thousands of lines whose FPTAN, FYL2X
and F2XM1 would each need their own approximation to match; `double`
loses the 80-bit format the programs store and print from.

**The host never traps, and that is load-bearing.** An x87 exception
traps at the NEXT waiting instruction, and FNSAVE does not wait, so the
instruction runs with the program's real masks and the hardware itself
gives every unmasked response a 387 gave (no result for a zero divide, a
biased one for an overflow into a register). A state with an unmasked
flag set never meets a waiting instruction on the host (that does trap,
measured): cpu16 raises INT 75h first, and translated code tests ES and
leaves its block before one -- IRQ 13, where a PC's
coprocessor reported -- and w16's INT 75h is 3.11's WIN87EM, far-calling
the handler the C runtime gave `_fpMath` with AL saying which exception,
then running the instruction again.

**The cost** is an FNSAVE/FRSTOR pair at every call from the CPU into
host code while the FPU is in use -- the host's own long double code
runs on the same x87 -- and that w16's x87 is only as good as the host's: under QEMU's TCG it has no stack fault
(`docs/guides/testing.md`, "What the emulator does and does not model").

## A Win16 program's memory is one linear arena, and a 32-bit selector reaches only it

Chosen 2026-11-14 for Lighthouse, a Watcom Win386 program. Until then a
w16 selector was a host pointer and a limit: no selector had a LINEAR
address, so DPMI could not hand out memory by address and a Win386
supervisor -- which turns a 16:16 pointer into a flat one by subtracting
selector bases, and sets a data selector's limit to 4 GiB -- had nothing
to compute with.

**What others do.** Windows 3.1 in enhanced mode gave every selector a
32-bit linear base in one address space, and a flat selector reached all
of it. Wine runs 16-bit code natively in LDT entries over its own process
memory and answers INT 31h itself (krnl386's `int31.c`). otvdm emulates
the CPU, with the guest's memory in the host's address space.

**w16 keeps one reserved arena** (`lin16.c`) and allocates every byte a
selector can reach from it -- NE segments, the global heap, the PSP,
DPMI's blocks -- so a selector's linear base is `0x80000000` plus its
offset in the arena. A descriptor whose base was SET as an address
(DPMI 0007h, SetSelectorBase) reaches the arena modulo 2^32, as a 386's
segment wrapped, and every access is bounded to the arena: a 4 GiB flat
selector still cannot reach w16's own memory, which is the sandbox's
point (`cpu16.h`, "THE PROGRAM IS UNTRUSTED"). The arena is an anonymous
mapping that is reserved, not committed, and NEVER MOVES -- a host
pointer into it stays good -- so its size is fixed (it logs when full).

**Rejected.** A software page table (linear -> host per 64 KiB) would let
memory live anywhere, at a lookup on every access the interpreter makes.
Native LDT segments are route W2, rejected in `docs/design/w16-design.md` for
the kernel surface. Host addresses as linear ones (the whole heap below
4 GiB) would let a flat selector read w16's own data.

## A Win16 popup the size of the screen goes fullscreen, centred on black at the program's scale

A Windows 3.x program sees a 640 x 480 screen (GetSystemMetrics), and a
top-level `WS_POPUP` that size at 0, 0 is how it says "cover the
screen": Paintbrush's View Picture is one. SaunaOS's screen is bigger, so
there was a choice (the "w16 Paintbrush View Picture" canvas, 2026-10-22,
picked by the maintainer): the 640 x 480 at the program's scale, centred,
black round it (V1); scaled up to fill the screen's height (V2); or a
borderless window over the desktop at the program's place (V3).

**What others do.** DOSBox in fullscreen keeps the guest's 4:3 screen
whole with black bars round it, as a game's 4:3 mode shows on a 16:9
panel; Wine reports the host's own screen size to GetSystemMetrics, so a
program's screen-sized popup there is the host's size, which a Win16
program never planned for.

**SaunaOS takes V1.** Every other w16 window is drawn at the program's
scale, so the picture is the size it was in Paintbrush's own window and
pixel-exact; V2's fractional step blurs a pixel-art picture through the
smoothing; V3 is not what 3.1 showed. The popup is a toywm window of its
own on the dialogs' machinery (`w16_popup_new`), asked for fullscreen
with `uapp_window_set_fullscreen()`, and opens resizable (toywm then made
only such a one fullscreen). Any other second top-level window is
an ordinary toywm window, framed as its style says -- since 2026-11-03 one
that is no dialog is framed as the main window is, menu bar and caption
buttons included (`w16_popup_framed()`, docs/design/w16-design.md).

## A Win16 main window that covers the screen goes fullscreen, fitted to the screen at 4:3

Asked for 2026-11-14 for Lighthouse ("fullscreen but correct aspect
ratio"). A Sierra game or setup makes its MAIN window a captionless
`WS_POPUP` shown `SW_SHOWMAXIMIZED` -- on 3.1 the whole 640 x 480 screen.
Under w16 that was a 640 x 480 box in a corner of a 1920 x 1080 desktop.

**What others do.** DOSBox scales a full-screen game to the display
keeping 4:3 (`aspect=true`), black at the sides. Wine runs a maximized
popup as a window the size of its virtual desktop, unscaled. KWin and
Mutter centre a fixed-size client that asks to be fullscreen on black.

**SaunaOS fits it, which View Picture's popup deliberately does not**
(the entry above, V1). There the picture is the user's own pixel art,
and its pixel-exact size was the point; here it is the program's whole
world, and filling the screen is the point. So: the largest QUARTER step
that keeps 4:3 (2.25x on a 1080-line panel, 1.5x on 720), centred on
black, through the program's scaling method (Sharp by default, which
blurs only the seams). The program's scale BECOMES that step while no
dialog has a window of its own, so its dialogs open over the picture at
the picture's scale, placed from its origin (Sierra's Setup); it is put
back on leaving. Two smaller changes made it possible: w16 maximizes a
main window toywm cannot size itself, through WM_GETMINMAXINFO as 3.1's
USER did, and toywm and uapp honour a client's OWN fullscreen request
whatever its flags -- the window menu's toggle stays for resizable
windows. Integer steps only (2x, with wider bars) were not taken: the
user asked for the screen filled.

## Windows 3.11's 16-colour dither, measured rather than looked up

At 16 colours (a program's `colors=16`), 3.11's VGA driver drew a brush
of any colour it had not got as an 8x8 pattern of the colours it had.
w16 reproduces it in `userland/utils/w16/dither16.c`, and the rule there was
FITTED TO MEASUREMENTS, not taken from a document: no description of
the 3.x VGA driver's dither was consulted, so the reference VM is the
only authority it has.

**How it was measured.** Paintbrush's Edit Colors shows the brush it
would paint as a swatch; the reference VM, which runs 3.11 at 16
colours, was driven through it by keyboard (each channel set on its
scroll bar: Home, then Right that many times) and each swatch read as
a pattern by screen x % 8 and y % 8. 14 colours fixed the rule; 9 more,
picked afterwards and not used in the fitting (light-grey neighbours,
near-primaries, a dark blue-violet), matched it on every pixel; and
Paintbrush's whole 28-colour palette, drawn by w16 at 16 colours, is
pixel-identical to the reference's.

**The rule** (`dither16.c`'s top comment has it exactly). In 64ths,
each channel as `(c + 1) >> 2`. A colour with no channel above 128 is
split by its sorted channels between black, a dark primary, a dark
secondary and dark grey -- the tetrahedral split of the dark cube. Any
other colour is split in the whole cube between black, a primary, a
secondary and white, and then black is paired off: with white into dark
grey first, then with the secondary, then with the primary, each pair
becoming that colour at half intensity. The counts fill the standard
8x8 Bayer matrix in the order of the colours' VGA palette indices, the
matrix laid on the SCREEN at an offset of (5, 7); light grey appears
only for (192, 192, 192) itself.

**What it does not cover.** Pens and text take the nearest of the 16 by
RGB distance -- an assumption, not a measurement -- and a DIB's colours
are not mapped yet; both are on the roadmap ("16 colours' pens, text and
DIBs measured").

## Windows 3.x is installed by SaunaOS's own Setup, from Microsoft's SETUP.INF

Chosen 2026-10-24 from the "Install Windows 3.x in w16" canvas (the A step
dialog, folders AND floppy images, Retro Launcher plus `w16 --install`),
before Control Panel: Control Panel looks for its applets in
`C:\WINDOWS\SYSTEM`, and a tree copied by hand had them in `WINDOWS`.

MICROSOFT'S SETUP CANNOT RUN HERE. 3.11's `SETUP.EXE` is a DOS program
that installs the DOS half and then starts Windows to run `WINSETUP.EXE`
inside it; w16 runs Windows programs, not DOS, and has no Windows to
start. DOSBox runs the real thing because it emulates the PC underneath.
Wine is the model instead: `wineboot` builds the fake `C:\windows`
itself, and winetricks installs Microsoft's components by unpacking
their original media and placing each file where Windows would -- so
saunaos reads Microsoft's own instructions, `SETUP.INF`, and does what
they say (`userland/libs/base/uwinsetup.c`).

WHAT IS COPIED IS MEASURED, NOT INFERRED. An INF lists every option for
every machine; which ones Express Setup picks is decided by what it
detected. The rules here -- the DOS lists, the `#section, 0:system`
references, the accessories, VGA's driver and fonts and grabber, the
PS/2 mouse, the code page's and language's files, KBDUS.DLL never --
were written against Express Setup's own `C:\WINDOWS` on the reference
VM, until the plan matched it file for file (256 of 256 copied files, in
the same folder, every byte as libmspack expands it). What Setup MADE
rather than copied -- WIN.COM, REG.DAT, the swap file, the .PIFs -- is not
made: w16 needs none of it. The Program Manager groups were not either
until Program Manager ran (2026-11-03); they are written now as Setup's
DDE made them (`userland/utils/w16/grp16.c`), the launcher's folder list a
group per folder beside them (`C:\WINDOWS` joins it as Windows).

THE DISKS ARE CONTAINERS, NOT NUMBERS. A file is found by its name in
any folder or image given, so a flat folder, a folder per disk, the
floppy images or a mix all install alike; the INF's disk number is only
what a message names. The disks are untrusted: they are read by `w16`
(pledged, writing only drive C:), never by the dialog, which reads
`w16 --install`'s lines. The INI files are kept when drive C: has them,
as Setup's upgrade did; `--replace-ini` makes them afresh.

## A Win16 program starts another through the compositor, as a w16 of its own

Chosen 2026-11-03 when Program Manager ran under w16 and its items had to
start programs ("New w16 process" over one w16 holding several tasks, and
"toywm portal" over giving w16 `proc` or a broker of its own).

Windows 3.1 ran every program in one address space with one USER:
WinExec loaded the module into the same system and the new task shared
the window tree, the atom table and DDE with the old. Windows NT offered
the other shape too: a 16-bit program in a "separate memory space", an
NTVDM of its own. Wine and otvdm keep 3.1's. w16 is built as NT's
second shape from the start -- one program, one process, one window
tree (`docs/design/w16-design.md`) -- so WinExec, ShellExecute and Program
Manager's items start a SECOND w16. What that costs is what crosses
between programs in 3.1: FindWindow of another's window, DDE, a program
started hidden as an agent for others (Hearts' NETDDE.EXE is not started:
nothing could reach it). One w16 holding many tasks would keep all of
that, at the price of the task model, the single queue and the sandbox
being per program; that is a larger change than Program Manager needs.

THE NEW w16 IS NOT SPAWNED BY THE OLD ONE. w16 parses hostile files, so
it pledges without `proc` and locks its unveil list; a child would
inherit that list and could not unveil its own sound ring
(`shm:snd.<pid>`) or another program's drive C:, so it would refuse to
run. Three ways out were weighed. `proc` and an `x` unveil of /bin/w16
with the kernel letting a child unveil on top of an inherited list:
smallest, but `proc` is also signals to every other process, and the
sandbox would have a hole shaped like a feature. A broker process forked
before the sandbox, Chromium's shape: one more process per w16 for a
call most programs never make. A request to the compositor, which may
spawn -- the shape of Flatpak's xdg-desktop-portal: WIN_REQ_LAUNCH, an
argument vector in pieces, answered with the pid. Its policy is an
allow-list of one both ways, in `userland/apps/system/toywm/wm_launch.c`: only a client
the kernel says is /bin/w16 may ask (QUERY_PROCPATH, never what the
client says -- a sandboxed parser of hostile input could otherwise
start programs and learn which paths exist), and only
`/bin/w16 -- <an existing regular file>` is started (`--` so no option,
`--trace` least of all, can be smuggled in). The main thread of w16
asks (`uapp_launch()`), the task waits for the answer, which carries
its launch's number so a late one cannot answer the next.

## Win16 video plays through w16's own MCI, over SaunaOS's video library

Chosen 2026-11-05, for DK's encyclopaedias, whose 42 videos (Indeo 3.2 in
AVI, 15 fps) are opened through MMSYSTEM's Media Control Interface. On
Windows 3.1, MMSYSTEM loaded a driver per device type from SYSTEM.INI's
[mci] -- MCIAVI.DRV for AVIVideo -- and MCIAVI decoded through Video for
Windows' MSVIDEO.DLL and an installable codec (IR32.DLL for Indeo 3).
DK ships all of them. Running them under w16 was the faithful option:
installable drivers, MSVIDEO's codec interface, and a driver task beside
the program -- which w16 does not have (one program per w16) -- and it
would play only for programs that bring Video for Windows.

Wine's answer was taken instead: winmm answers MCI itself with built-in
drivers (mciavi, mciwave). w16's `mci16.c` answers mciSendCommand and
mciSendString with an AVIVideo device over `media/uvid_play.h` -- the
picture from SaunaOS's own decoders, the sound on usnd's streaming voice
and the clock the pictures follow -- drawn on the task thread into the
window MCI_WINDOW names (DK's) or the device's own (a host class, as
MCIAVI's AVIWnd). MCIAVI's conventions are kept because programs depend
on them: the time format starts as frames, MCI_PUT's rectangle is an
origin and an extent, and a stopped seek shows the frame it moved to.

**A video frame is committed at once**, an exception to "a Win16 window
shows its last complete frame": DK polls MCI_STATUS in a loop of its own
and is never idle, so its pictures would never be seen. The commit is
skipped while the program is inside a paint, which keeps the rule's
point -- no half-drawn repaint on screen.

**The pictures are SaunaOS's own decoders'**, so the Video Player plays the
same files: Indeo 3 is the decision "Indeo Video 3: our decoder from the
format, FFmpeg's tables, 4:1:0 kept".

## A Win16 program's drawing on the screen lies over its own popups in an overlay

Chosen 2026-11-08 for the Windows Tutorial, whose Windows Basics lesson
draws its sizing exercise's tip and flashing outline with `GetDC(0)`
over its own Write window. Windows 3.1 had one framebuffer: a screen DC
drew over every window, and the drawing stayed until the window under
it repainted. Under w16 each popup is a toywm window of its own over the
main window's buffer, and the screen DC was the main window's DC, so the
drawing went under the popup and nobody saw it.

**What others do.** X11 under a compositor broke the same way: drawing
on the root with `IncludeInferiors` no longer shows over redirected
windows, and the Composite extension's overlay window, a surface over
every window, is the fix. Wayland gives a client no way to draw on the
screen at all. Wine draws the screen DC onto the host's root, which shows
over its windows only where the host does not composite.

**SaunaOS takes the overlay's shape, per popup** (option 1 of three
offered; the maintainer picked it). A screen-DC call that reaches a popup
is drawn on the main window's buffer with each popup laid on as the
screen shows it, so a ROP or a read sees the screen; what it changed on a
popup goes into that popup's overlay, and the main window's own pixels
are put back. A pixel drawn back to the popup's own value clears it,
which is how a program's save-under or a second XOR takes its drawing
away. The overlay is cleared where the window's background is erased (BeginPaint's erase over the update region); a program that swallows its erase keeps it, as 3.1's screen did. A move, a
size or a hide drops it. Writing into the popups' client buffers instead
was smaller but loses anything drawn on a frame or a caption, which the
Tutorial's tips cross; one overlay for the whole screen would need
toywm to show one program's surface over another's windows, which a
ring-3 client cannot ask for, and would cover other programs' windows
as well.

**Not modelled:** 3.1 copied a moved window's screen bits along with it;
here the overlay is dropped and the program draws again. A frame
repainted on activation does not clear what lies on it.

## A Win16 program hears Alt as 3.1's system keys, and its menus open from DefWindowProc

Chosen 2026-11-15 for the Windows Tutorial, whose Windows Basics lesson
opens Write's File menu by playing Alt and Down arrows through a
`WH_JOURNALPLAYBACK` hook into Write -- a second top-level window of the
Tutorial's own. Until then w16's main thread caught Alt+letter, Alt+Space,
Alt+- and F10 itself and opened the menu, so the program never heard
those keys; a journal's keys went straight to the program as
WM_KEYDOWN, never past the menus; Alt alone did nothing; and a second
window's bar had no keyboard at all.

**What others do.** Windows 3.1 sends a key pressed with Alt held (and
F10, and Alt itself) as WM_SYSKEYDOWN, its character as WM_SYSCHAR, and
DefWindowProc turns Alt+character into `WM_SYSCOMMAND SC_KEYMENU` with
it, and Alt or F10 pressed and released with nothing between into
`SC_KEYMENU 0`; the menu loop then runs on the program's own task,
reading the queue -- which is where a journal's played keys land. A
letter no title has is asked of the window as WM_MENUCHAR, which is how
an MDI frame's Alt+- opens the active document's control menu. Wine's
user32 is the same, DefWindowProc and all (its `iMenuSysKey`, and a held
Alt's repeat cancelling it).

**SaunaOS follows 3.1's path, but keeps the menus on w16's main thread**
(the maintainer's pick, over handing played keys to the main thread as
typed ones, and over moving the menu loop onto the task). Keys reach the
program as WM_SYSKEY*/WM_SYSCHAR (input16.c); DefWindowProc makes
SC_KEYMENU, matches a letter against the bar and asks WM_MENUCHAR
(user16.c); the main thread lights or drops the bar of the window it was
asked for (barmode16.c, ONE bar for the main window and every framed
popup). While the menus have the keyboard, `menu_keys` tells the task to
hand a played key to the main thread rather than the program; the task
sets it itself as it asks for SC_KEYMENU, so the next played key cannot
overtake the ask. A program that takes WM_SYSKEYDOWN first, an
accelerator naming Alt, a dialog's Alt+mnemonic (IsDialogMessage on
WM_SYSCHAR) and a combo box's Alt+Down all behave as on 3.1.

**Alt alone is a physical key.** toywm sends no key event for a
modifier by itself, so w16 hears it from `WIN_EV_KEY_PHYS`. toywm also
takes some Alt combinations (Alt+F4, Alt+Tab) before w16 sees the key,
but their physical presses still arrive; when one came between, w16
sends a held Alt's repeat before the release, which tells DefWindowProc
that Alt was not pressed alone, as the keyboard's own repeat would.

**3.1's menu loop as the program saw it.** Three things a program could
observe of that loop are kept although the loop is w16's main thread's:
a journal's next event is asked for TWICE while the menus have the
keyboard (its peek, then its removal; the Tutorial's hook moves on at
every ask and turns its page only so -- modelled from that hook, roadmap
"count 3.1's HC_GETNEXT asks per event on real 3.11"); an open menu is
on the screen a program reads back (screen_copy() lays it on); and the
title SC_KEYMENU lights is drawn lit at once (`menu_lit`, set by the
task) -- the Tutorial photographs Write straight after.

**Moving the menu loop onto the task** -- WM_MENUSELECT, WM_ENTERIDLE,
MSGF_MENU filter hooks, a played CLICK on a menu -- is its own round:
menu16/menubar16's two threads would become one.

## A Win386 program's 32-bit code is translated in w16 -- not run natively in an LDT segment

Picked 2026-11-15 (`docs/design/w16-jit-design.md`). Lighthouse, a Win386
program, ran ~21 MIPS in the interpreter on the ASUS and wants ~40-50;
nearly all of it was its own 32-bit code, and an interpreter's cost is
decode and dispatch on every instruction.

**What real systems do.** QEMU translates every guest block the first
time it runs (TCG), into one code buffer it flushes whole when full,
with lazy condition codes and patched jumps between blocks. DOSBox's
dynamic cores do the same for the 32-bit games this is about, beside an
interpreter, and drop a page's blocks when a store hits them. LuaJIT
and HotSpot put a hot counter in front of an interpreter. Wine runs
Win16 and Win32s code NATIVELY: an LDT descriptor per segment
(`modify_ldt`), the CPU in compatibility mode, and every call into
Windows a fault or a thunk.

**Why not Wine's way here.** A compatibility-mode segment reaches only
linear addresses below 4 GiB, and in every SaunaOS process that is
PML4[0], the kernel's identity map -- user memory starts at 512 GiB
(`kernel/include/kernel/uaddr.h`). Native execution needs a higher-half kernel first,
then per-process LDTs switched on every context switch and every thunk
and `INT 21h` turned from a #GP into a signal w16 handles: a different
project, and the faster one, kept as the alternative.

**What w16 does: LuaJIT's counter, QEMU's shape, the interpreter as the
reference.**
- A block start is counted when control arrives (~50 arrivals), and
  the block's instructions are re-emitted AS THEMSELVES with their
  operands moved, so the host's flags are the guest's; they stay lazy
  in the host's until something needs `c->flags`.
- Every access is checked BEFORE the instruction does anything, and a
  failed check leaves the block there: the interpreter runs that
  instruction, so a fault is always reported as the interpreter reports
  it. Translated code never faults.
- An instruction the translator lacks is CALLED OUT -- the interpreter
  runs it from inside the block -- unless it can run the program's code
  again (a far call into Windows, an interrupt, the x87's error
  interrupt): a nested run may translate and flush the arena under the
  waiting block, so those end the block instead.
- One arena flushed whole when full (QEMU's `tb_flush`), not reclaimed
  per page: Lighthouse made 2,926 blocks (~1 MiB) and invalidated 14 in
  a minute, no churn to reclaim from.
- W^X by `mprotect` flips, under the `prot_exec` promise, kept only
  while the JIT is on (`docs/decisions/kernel.md`, "W^X for every
  mapping").
- The oracle is the interpreter, which `cpu16_hostcheck.py` holds to
  the CPU: the JIT's cases are compared with it, not with the CPU.

## Translated 16-bit code reads its segments as it runs; translated 32-bit code has them compiled in

Picked 2026-12-04, building `docs/design/w16-jit-design.md`'s stage 3 for
Tyrian (Borland Pascal under RTM) and every Win16 program.

**What real systems do.** QEMU's translated x86 code adds the segment's
base from its CPU state at every access (`env->segs[]`), and takes a
segment load as an ordinary helper the block runs on past; the base is
folded in only where the flags say a segment is flat. DOSBox's dynamic
core assumes flat segments and falls back to its normal core when they
are not. Neither compiles a segment's base into the code.

**Why the two shapes here.** A 32-bit flat block keeps DS and SS for
long stretches, so it was made for them -- keyed on them, their bases
constants, a segment load ending the block -- and that stays: nothing
in Lighthouse's or DOOM's code pays for a load per access. 16-bit code
loads ES, and often DS, every few instructions: a far pointer IS a
segment load (LES, LDS, POP ES), and Borland's and Microsoft's 16-bit
compilers emit one per far access. Compiled in, every one of those would
end the block and key a new one per data segment. So a 16-bit block
reads each access's arena offset and reach from `c->jseg` -- two loads
and a compare -- is keyed on CS alone, and a segment load inside it
refreshes `c->jseg` (`jit16_sreg()` since 2026-12-10; before, the
interpreter's call-out and `jseg_sync()`), the block running on.

- `c->jseg` holds what is true now, not what a block was made for: it is
  refreshed before every 16-bit block and after every call-out, from the
  interpreter's descriptor cache, and invalidated by a descriptor change
  as the fetch window is (`desc_gen`).
- Its reach is cut where the arena ends, and is 0 for anything a
  translated access may not touch (a null selector, a write to code, a
  segment outside the arena): the interpreter takes those, and faults
  as it always did.

## Translated blocks chain in QEMU's shape, and a dropped block is unlinked only by the dispatcher

Picked 2026-12-06 for Quake's frame rate (`docs/design/w16-jit-design.md`,
stage 2). Measured first: of Quake's 600 million block exits in its
timedemo, 85% went to a target known when the block was made and 15%
were indirect (RET, JMP and CALL r/m). Every one went back through the
dispatcher's table lookup and guard.

**What real systems do.** QEMU patches a direct exit (`goto_tb`) to jump
into the next block and keeps a list of the jumps into each block, so
dropping one points them back (`tb_jmp_unlink`). An indirect exit calls
`lookup_and_goto_ptr`, which answers from a direct-mapped per-CPU jump
cache and never translates. DOSBox's dynrec links direct exits and sends
indirect ones to its dispatcher. Box64 sends every exit through one
table indexed by guest address.

**Why this shape.** QEMU's was picked over a jump cache for every exit,
which costs a few ns at each exit and needs no lists, and over DOSBox's,
which leaves Quake's 88 million RETs on the slow path. Box64's table does
not fit: a 32-bit block here is keyed on DS and SS too, and the table
would be the size of the arena. Port I/O became a call-out in the same
change, with the run's count added to `c->steps` first, so a PIT read
sees the time it runs at.

- **A dropped block's incoming jumps are pointed back by the dispatcher,
  before any translated code runs again, never from inside a call-out.**
  Patching flips a code page to writable and not executable for a moment,
  and the block that called out returns onto that page. It is safe to
  wait because a drop reaches translated code only through the
  interpreter or a call-out, and either way the block leaves first (the
  call-out sees the invalidation count change).
- A link joins blocks made for the same CS (and DS and SS for a 32-bit
  block) with the same descriptors, so the guard that let the first block
  run holds for the second. The jump cache's entries are checked on use
  (live, the selectors, `desc_gen`) and need no unlinking.

## A DOS program at full speed is paced on a window of milliseconds, not each one

Picked 2026-12-04, measuring Tyrian on the ASUS for the 16-bit JIT.

**What real systems do.** DOSBox's `cycles=max` adjusts its count about
every quarter of a second from how much of the host CPU the emulation
took over that time, never from one emulated millisecond, and lowers it
quickly when it falls behind. Virtual machines with a programmed timer
(QEMU's TCG with `-icount`'s shift auto) likewise steer on an average.

**What w16 did, and why it failed.** `max_pace()` scaled each next
millisecond's count toward the pace the last single millisecond ran at,
a quarter of the way each time. A game's milliseconds differ in cost by
far more than in count -- Tyrian's wait loop polling the keyboard and
the mouse runs translated at full speed, then a frame drawn through far
calls and interrupts the interpreter takes is several times dearer --
so the count climbed on the cheap milliseconds and the dear ones
overran, and emulated time fell to 55% of the wall clock. The music,
timed by the emulated PIT, dragged; the JIT changed nothing (57%).

**What it does now.** The count is set so the machine's milliseconds --
running, the picture, the sound -- take 90% of real ones on average over
32 of them (a frame or so), and a window that ended 20 ms late and
further behind than it began is cut by a quarter at least (one still
catching up from an earlier window is not cut again). A window the
machine spent mostly halted was waiting, and changes nothing. Tyrian's
demo then keeps real time on the ASUS, interpreted or translated.

**Slow up, quick down (2026-12-09, Jazz Jackrabbit on the ASUS).** The
window first moved the count by half either way. Jazz's intro polls DOS
(INT 21h 4201h) in a loop whose cost grows with the count -- 21 calls an
emulated millisecond at 3,000 instructions, 1,117 at 100,000 -- and a
few milliseconds of each frame ran 20-100 ms. The window after such a
stall halved the count, each cheap one after raised it by half again
(1.5 x 1.5 x 0.5 > 1), and the time lost past `BEHIND_MS` was let go
without any window seeing it: the count climbed to 110,000 while the
clock fell to 52% of real time and the music starved. TCP's shape now:
a window holding a millisecond whose own run took over 4 ms, or one that
let time go, is cut by a quarter at least, and none raises the count by
more than an eighth -- 3,000 to 300,000 in about 1.2 s instead of 0.4.
Jazz's intro then settles near 20,000 and keeps 98-100% of real time.
Rejected for now: charging a DOS call from protected mode the emulated
time a real mode switch took (the maintainer's pick was to make the path
cheaper in the JIT instead, after the pacer).

**A raise is scaled by the share not spent on the bus (2026-12-12,
Descent II on the ASUS).** Every port access costs a microsecond of
steps, the ISA bus's (DOSBox's IO delay), so in a loop polling a port
the count adds instructions that do nothing and cost the host nothing.
Descent II's delay polls PIT channel 2 (OUT 43h, IN 42h, IN 42h); once
its CLI and STI ran translated the loop was cheap, each window raised
the count, and it reached 1.9 million an emulated millisecond -- the
game then sat on its first screen for minutes, and its work after a
delay ran late until the count came down. DOSBox scales its auto
cycles' ratio by the share of cycles not removed as IO delay
(`CPU_IODelayRemoved`); w16 now scales a raise the same way
(`dos16_pace_count()`, `dos16`'s `bus_steps`): a window spent polling
raises nothing, one half on the bus half an eighth. Cuts are unchanged.
Tried and not kept: counting bus steps as halted time (a window more
than half on the bus kept its count, and Descent II's loading, which
polls between reads, then ran on a few thousand instructions a
millisecond); and leaving the CPU's waits for the 3D card out of the
pacer's busy time, stall test and lag -- Descent II's level went from
10 to 26 frames a second at 63% of real time, and Tomb Raider fell
from 28 to 18 frames a second with its render thread drawing slower,
so the card's waits still count.

**A wait for the 3D card passes emulated time, counted halted
(2026-12-12, Descent II on the ASUS).** The waits were the problem
after all, not the pacer's reading of them: a status poll waited for
the whole frame's drawing with the emulated clock frozen, so the
machine either fell behind for the wait or, its waits hidden, ran
behind real time. A Glide status poll was a software loop on the real
card, interrupts on, the clock running. Now `settle()` waits to the end
of the machine's millisecond at most and answers busy if the card still
is, so the program polls again after that millisecond's timers and
interrupts; every wait of the CPU thread for the card (a poll, a
flush, the ring full) passes as much emulated time as it took, to the
millisecond's end (`pc16_stall()`, the bus's IO delay done the same
way), counted halted. The pacer leaves that time out of its busy time
and stall test and aims at the share of the window the CPU ran. Descent
II's level went from 11.6 to ~25 frames a second at 100% of real time
(card-bound, the card drawing ~88% of it); Tomb Raider from 27.3 to
28.2. Rejected: holding a wait past the millisecond and carrying its
time into the next ones, which would hold off the interrupts a program
polling the card still takes (PCI wait states, which do hold them, last
microseconds, not a frame).

**The machine runs 40 ms ahead of the wall clock (`LEAD_MS`).** Its
sound goes to soundd as it is made, and soundd plays silence for a
client that is late, so the only cushion against a stalled millisecond
is how far the machine runs ahead -- held at none before, so every
stall was heard. DOSBox's mixer prebuffer is the same idea. The picture
shows the machine that much before its sound plays.

## The VGA's display start and panning are taken once a frame, and a picture in the retrace shows the frame before

Picked 2026-12-09, from Jazz Jackrabbit's side-to-side flicker on the
ASUS. The picture had been drawn from the CRTC's registers as they stood
whenever the window took it. A smooth-scrolling program writes the start
address during the picture and the panning in the vertical retrace, so a
picture taken between the two paired the new start with the old panning
-- 3 pixels off -- and the next snapped back.

**What a VGA does, and DOSBox.** The CRTC takes the start address as the
vertical retrace begins and the attribute controller's panning as it
ends; DOSBox schedules exactly those two latches. Copied: each register
keeps the value the last boundary found (`vgacard16.c`'s `latched()`),
and the picture reads that. **During the retrace** a monitor shows
nothing new, while the latched start is already the next frame's and the
panning still the last's: a picture taken then is the one shown just
before the retrace began. Without that, one picture in about thirteen
(the window's 10 ms against the VGA's 14.3) was mismatched -- Jazz's
DEMO caption jittered. INT 10h 05h and VBE 4F07h set the start through
the same latch; a mode set, and a program's end, show the registers at
once.

**Not ours to fix: a page shown before it is drawn.** Jazz relocates a
vertically scrolling page and flips to it before its sprites are drawn
again, so its demos show an occasional frame with no Jazz and no DEMO.
Real MS-DOS 6.22 on QEMU (31 MIPS) shows the same frames.

## A Win16 program's window is activated inside its own call, its caption through WM_NCACTIVATE

Chosen 2026-11-16, after a code review of the Windows Basics work. A
Win16 program asks for an activation (SetFocus into another top-level
window, ShowWindow, CreateDialog) and may read the screen in the very
next call -- the Windows Tutorial photographs Write straight after
SetFocus. w16's windows are toywm's, and toywm grants a focus change
later, on its main thread, so w16 had been lighting captions when toywm
answered: too late for the photograph, and racy, since an answer for an
earlier request could dim a window the program had just activated.

**What others do.** Windows 3.1 does it all inside the call. Its
SetFocus walks to the top-level window and, if that is not the active
window, activates it; the activation sends WM_NCACTIVATE(FALSE) to the
window losing it -- which may refuse by answering FALSE -- and
WM_NCACTIVATE(TRUE) to the new one, and DefWindowProc draws the caption
from that (read from 3.11's USER.EXE: SetFocus at 0x381d, the activation
at 0x3514; DefDlgProc passes WM_NCACTIVATE on). When the activation
raises a window over another, the synchronous paint after SetWindowPos
erases every window's owed background before WM_PAINT; an activation
that raises nothing erases nothing (syscolor.exe on 3.11). Wine follows
the same order. Wayland has no client-driven activation at all -- a
compositor decides, and a client hears it later -- which is toywm's
position too.

**SaunaOS keeps 3.1's order in the program's world and lets toywm catch
up.** `w16_activate()` makes the program's active window (`active_top`,
3.1's hwndActive) change inside the call, raises it among the program's
windows, and sends the two WM_NCACTIVATEs, so a program that answers
them itself keeps its caption; DefWindowProc lights or dims any
top-level window from them, the main window's too. toywm is asked to
bring the window forward, and until it reports that window, its other
focus reports are dropped as stale (`w16_activate_reported()`, half a
second at most): a late report would undo the program's activation and
its DefWindowProc's SetFocus would ask toywm back. toywm's own changes
-- a click -- reach the program as W16_WM_ACTIVATE, popups and dialogs
as well as the main window, so a person's click and a program's call
both go through WM_NCACTIVATE.

**Not chosen:** captions set directly from toywm's focus (what w16 did:
a stale answer dims a window the program has just activated, and a
program cannot keep its caption lit); making toywm's focus change
synchronous (the compositor is a separate process, and blocking a
client on it is what Wayland deliberately avoids).

**Left open:** the Tutorial's pages 33-37 photograph Write's Open
dialog lit on 3.11 though the probes say SetFocus on its owner dims it
-- docs/roadmap/bugs.md, and "w16: the Windows Tutorial traced on 3.11 itself"
on the roadmap.

## Windows Help files are read by a library and shown by a sandboxed viewer; WINHELP.EXE is the option, not the way

Chosen 2026-10-21, when a Win16 program's F1 only said that w16 cannot
show Help files. A Windows 3.x program asks for its `.HLP` through
`WinHelp()`, and real Windows answered by running WINHELP.EXE, a separate
program the caller messaged. Wine rewrote it as `winhlp32`; Linux has no
equivalent; Windows itself stopped shipping it after Vista.

The two routes were a native viewer and Microsoft's own WINHELP.EXE under
w16. The second looks exactly right and cannot be the default: the binary
is Microsoft's and this repository ships none, and w16 has no way yet for
one program to find and message another (every program is its own w16).
So the viewer is native: `lib/uhlp` reads the format (the B+ trees,
LZ77 topic blocks, phrase compression, the paragraph format -- written from
the documentation Wine's `winhlp32` and `helpdeco` give, not copied),
`ui/uui_helpview` draws a topic, and `/bin/wm/apps/hlpview` is the
window. WINHELP.EXE is an option for a machine that has it, the Help
setting in Retro Launcher's Options and per program, never a replacement:
w16 runs it as it runs any Windows program and `hlpbroker` starts that
(`WINHELP` lines), the viewer when it is not found.

**WINHELP.EXE is told its topic by a context ID the library invents.** Its
command line takes an ID string (`-iNAME`) and the file keeps only the
HASH of each, and a HELP_CONTEXT number or a keyword reaches a topic by
hash. Running Windows' own Help at a topic therefore needs a string that
hashes where the topic is. The hash is `h = h * 43 + value` per character
over 32 bits, and 43 is odd, so it can be run backwards: `uhlp_id_for_hash()`
meets in the middle -- every four-letter prefix's hash, sorted, against
every four-letter suffix's contribution -- and finds eight lower-case letters
in about 13 ms (`yceoaard` is "Finding Text" in Notepad's help). The string
is never shown; it is the way a number is spoken to a program that only
takes names. The alternative, a WM_WINHELP message from one w16 to another,
needs programs to find each other, which w16 does not have.

Three choices that were not obvious:

**The viewer is a separate process and pledges before the first byte.** A
help file is a compiled binary from anywhere, parsed by code that took a
pointer from the file for every field. Every offset is checked against the
file, nothing is capped, the decompressors size their output from the
stream, and the process gives up everything but reading and the window
(`stdio rpath shm window settings query`) before it opens the file --
OpenBSD's habit for a program that parses hostile input, the rule
`webcontent`, `fontd` and `thumb` already follow.

**Contents is a tree made from the links**, because a help file has no
outline: its contents page is a topic of jumps. Each topic goes under the
first topic that links to it, found breadth first, so it appears once; what
nothing links to is listed last under its own heading.

**Fonts are the toolkit's, scaled, not the file's.** The file names Helv,
Tms Rmn and a size in half-points. The viewer maps the family to Liberation
Sans, Liberation Serif or DejaVu Mono and scales so a 10-point face is as
tall as the interface font -- the look of a SaunaOS app, with Zoom for the
rest -- rather than rasterising 3.11's bitmap fonts, which the w16 programs
do but a viewer of any program's Help should not need.

## A Win16 program's screen effect is saved by hlpbroker, not by widening w16's sandbox

Chosen 2026-11-02, with the control menu's Screen effect cascade, which
saves a choice as the running program's own setting in
`~/.config/win16/<program>.conf`. The sandboxed `w16` may write only `/home`,
drive C:, its state folder and its trace; the obvious fix, unveiling
`~/.config/win16` (or the one file) `rwc`, was found to be an escape across
runs: a program's file also holds `drive_c`, so a `w16` taken over could
set `drive_c=/` for its next run, which unveils drive C: `rwc` -- the
whole tree. Flatpak's answer to "an app saves its settings" is its own
config folder, writable because nothing in it widens the next run; here
the same file holds keys that do.

So the save goes through the broker `w16` already starts before its
sandbox closes (the entry above). The broker's FIRST line, written by a
`w16` still trusted, names the program (`PROGRAM\t<path>`) and is never
taken again; `EFFECT\t<off or a preset's word>` then writes that
program's eight effect keys through `w16_prefs_save_effect()` and nothing
else. A compromised `w16` can change its own program's CRT look. One
broker with two narrow requests rather than a second process: each is a
fixed verb with checked words, and a second pipe and process per program
would buy no further narrowing.

## A Win16 program's FindWindow sees its Help window through hlpbroker's answers

Chosen by the maintainer 2026-11-15, for WinBench 3.1, which opens its
licence with `WinHelp(..., "WINBENCH.HLP>License")` and then loops on
`FindWindow(NULL, "Ziff-Davis Licensing Agreement")` until the window
appears and again until it closes. On Windows and under Wine FindWindow
searches every top-level window on the desktop (Wine through
wineserver); a sandboxed `w16` sees only its own, and Help Viewer is
another process that hlpbroker starts.

So the broker answers back: a second pipe, on its standard output, where
it writes `CLOSED\tN` when Help window N is gone. Every OPEN and WINHELP
line is numbered in the order received, so a late close of a replaced
window cannot read as the newer one closing, and a refused or failed
start is answered at once. FindWindow answers an even handle (no `w16`
window's is) while the last window sent is unanswered, matched by Help's
class MS_WINHELP, the help file's title, or the secondary window's
caption read from the .HLP. The rejected alternative -- answer the window
as present once and gone the next time -- needs no channel, but a
program that relies on the wait would run on while Help is still open.

Two mechanisms it needed: the broker has no `poll()`, so each window it
starts gets a thread blocked in `waitpid` that reports its exit (and is
the child's only reaper; the broker used to leave zombies); and `w16`
reads its end with `O_NONBLOCK`, which pipes now honour -- before
2026-11-15 `fcntl` accepted the flag and a pipe read parked anyway.

## DOS programs run inside w16, with DOS and the BIOS in the host behind BOP stubs

Chosen by the maintainer 2026-12-02, the four open questions of
`docs/design/dos-design.md` answered at once, each the recommended way.
Real systems split here: NTVDM ran DOS and Windows programs in ONE
virtual DOS machine, serviced INT 21h and the BIOS in 32-bit host code,
and reached them through a reserved opcode (the BOP) planted in the
guest's vector table; DOSBox carries its own DOS and shell in the host;
dosemu2 boots a real DOS kernel (FreeDOS) in the guest.

- **One binary.** `w16` learns MZ and `.COM` files (`mz.c`'s
  `mz_is_dos()`: an MZ header naming no NE or PE behind it -- a DOS
  extender's LE or LX is DOS's to start, and so is an NE whose target OS
  is OS/2, as Borland's 16-bit DPMI programs are marked, whose stub starts
  RTM -- or a `.COM` name) and runs them in a window of their own (`dosapp16.c`),
  sharing the CPU, the arena, drives, the scaler, sound, preferences and
  the sandbox. A sibling `/bin/dos16` would have needed w16 split into a
  library first. `lin16_init_at()` gives a DOS run linear 0 at the
  arena's base and keeps the first 1 MiB and the HMA out of the
  allocator.
- **DOS in the host, reached by BOP.** Every vector starts at its own
  stub in F000h, `C4 C4 01 nn CF` (LES with a register operand, which no
  386 runs, then IRET), so a program can read, replace and chain any
  vector and the chain still ends in C; protected mode keeps C4 C4 the
  #UD it was, except from the DPMI host's own code selector (below, "A
  32-bit DOS program runs on a DPMI host in w16"). A service returns its flags into the FLAGS word the INT
  pushed (`bios16_ret_flag()`, DOSBox's CALLBACK_SCF) because the stub's
  IRET restores those. Rejected: FreeDOS in the guest, which needs INT
  13h disks and a boot path the design does not plan.
- **Real mode as the 386 has it.** A segment load fills the register's
  HIDDEN descriptor -- base `sel << 4`, limit FFFFh -- so the
  interpreter's descriptor cache, fetch window and stack run unchanged;
  a word at offset FFFFh faults rather than wraps, and A20 is on.
- **Our own shell** for `.BAT` files and the DOS prompt (stage 1), as
  DOSBox's, not FreeCOM (GPL, and a guest program needing most of INT
  21h first). **Nuked-OPL3 vendored** for FM (stage 3): cycle-exact,
  LGPL-2.1, what DOSBox Staging and ScummVM use; our own OPL would sound
  subtly wrong with no chip to compare against.
- **The window and the font**, from mockups: W2, the screen over a
  status bar, the window staying when the program ends with Run again
  and Close (Windows 3.1's PIF "Close window on exit" unticked; a program
  that prints and exits would otherwise flash). F1, the IBM VGA's own
  8x16 glyphs in 9-dot cells, the ninth repeated for C0h-DFh -- VileR's
  conversion, CC BY-SA 4.0, baked into C by `tools/gen/gen_vgafont.py`
  as JetBrains Mono's bitmaps are (LICENSE says so). Rejected: W1 (the
  screen alone: nowhere to say how it ended), W3 (a toolbar over a
  game), F2 (DejaVu Sans Mono, already shipped, whose box lines break
  between cells).

## A DOS machine's clock is its instruction count, and it says it is DOS 6.22

Chosen by the maintainer 2026-12-03 (DOS stage 1, the recommended way).
Real systems split here: DOSBox runs a fixed number of instructions per
emulated millisecond ("cycles") and schedules the PIC's events by
instruction count, pacing the whole to the wall clock; NTVDM delivers
timer ticks from the host's clock and catches up when it falls behind.

- **Time is instructions** (`pc16.c`): `d->cycles` instructions (3000,
  DOSBox's real-mode default, about a 286) are one millisecond, and the
  PIT, the retrace bit and the refresh toggle count in that time. The
  same keys give the same run, so the host check can assert a timer test
  took 500 emulated milliseconds, idle; a game written for a slow PC
  keeps its pace; and a program that falls behind loses time rather than
  bursting interrupts to catch up (more than 100 ms behind, the window
  lets it go; more than 100 ms ahead, it forgives the lead rather than
  freeze the program to pay it back). The wall clock (NTVDM's) was rejected: no headless run
  repeats, and a 386 game runs at whatever the interpreter reaches.
- **Waiting is halting.** HLT, and a BIOS or DOS service with nothing to
  hand out yet (INT 16h 00h, 21h 01h/0Ah, a read of CON), end the slice
  idle: the service rewinds to its own BOP with IF set, as the BIOS's
  STI; HLT loop would, so the keyboard's IRQ is taken and the call runs
  again. The window then sleeps until the next timer tick or a key -- a
  program at a prompt costs 18 wake-ups a second, not a core.
- **Handles are the PSP's job file table**, DOS's own shape, rather than
  `dosfs16.c`'s numbers handed out directly (what a Windows program
  gets): dup and force-dup must share one file position, and a program
  may grow the table (67h) and read it.
- **The version is 6.22**, where stage 0 said 5.00. MS-DOS 6.22's own
  tools refuse any other version, and they are the reference programs
  stage 1 is measured with; a program written for 5.0 takes 6.22. A
  per-program table (SETVER's shape) is the answer if a program ever
  insists on an older one.

## A DOS program runs under our COMMAND.COM, a guest stub stepping the host's shell

Chosen by the maintainer 2026-12-03 (DOS stage 1b: every program under
`COMMAND /C`, the recommended way; the shell itself was chosen as our own,
DOSBox's, on 2026-12-02). Real systems split two ways here. MS-DOS and
NTVDM run a real COMMAND.COM in the guest -- a DOS program that EXECs
the next -- and NTVDM starts every program through it. DOSBox's shell is
C++ in the host that starts a program by calling DOS's EXEC and then
re-entering its own CPU loop until the program ends, so the emulation
nests inside the shell's call.

- **The shell is the first process, and a program is its child.** A
  program that shells out (EXEC of `COMSPEC`), reads its parent's PSP, or
  expects `COMSPEC` and `SET` to work finds them as on DOS, and `w16
  GAME.BAT` is the same path. The cost is the shell's 1,280 bytes and
  its 1 KiB environment below the program, which `MEM` shows -- as it
  showed COMMAND.COM's resident part. Programs started directly, with
  no parent, were rejected: nothing for a program to return to, and a
  second way for `w16` to start one.
- **The host's shell is reached through a stub, not a nested CPU loop.**
  `w16` runs the machine an emulated millisecond at a time on one thread,
  with keys and pacing between slices; a service that ran a whole child
  program inside itself would hold that loop. So 23 bytes of guest code
  ask the host for a step (a BOP), and when the step has set up a
  program, the stub makes the real `INT 21h 4B00h` itself. The program is
  then the stub's child exactly as it was COMMAND.COM's, its end resumes
  the stub after the INT, and a step that must wait for a key rewinds its
  BOP like any BIOS wait. One line a step keeps a batch loop from holding
  the slice.
- **Its state is the guest's where a program can see it**: the
  environment `SET` writes is the shell's block in guest memory, which a
  child copies, and redirection points the shell's own JFT at a file for
  one command, which a child inherits -- DOS's mechanism, so a program's
  own EXEC with redirected handles works the same way. A pipe is DOS's
  temporary file, its stages run one after another (DOS had no
  concurrency to do otherwise).
- **A DOS prompt is a window of its own** (`w16 --prompt`, the Start
  menu's **DOS Prompt** in Utilities, Retro Launcher's window family for
  its icon): Windows 3.1's MS-DOS Prompt, named without Microsoft's
  product name, since the layer is ours and only reports 6.22.

## A DOS program's mouse is the desktop's pointer, with Ctrl+F10's lock, and its cursor is drawn into the picture

Chosen by the maintainer 2026-12-03, each the recommended option
(`docs/design/dos-design.md`, "The mouse as built").

- **Seamless, not captured on a click.** DOSBox captures the pointer at
  the first click and Ctrl+F10 lets go; that suits a game and fights a
  program used like a desktop one (EDIT, QBasic), where the pointer
  vanishing into the window at every click is in the way. NTVDM in a
  window followed the Windows pointer and never locked, so a game
  turning with the mouse stops at the window's edge. Here the desktop's
  pointer is the DOS mouse over the picture, and Ctrl+F10 -- DOSBox's
  key, kept for people who know it -- takes a pointer lock when a game
  needs endless motion. Focus loss lets go, as DOSBox's capture does.
- **A program may be set to Locked** (picked 2026-12-09 for Day of the
  Tentacle, whose menus steer the cursor by motion while its rooms read
  the position, so the hidden desktop pointer and the game's cursor part
  ways in a menu). Per program, not the global onclick rejected above:
  DOSBox Staging's `mouse_capture` has the same choice for the whole
  emulator. Ctrl+F10's last word is the setting, as Alt+Enter's is
  Opens, so no menu item was added; a Locked program locks as it takes
  the mouse up and, after a focus loss, at a click on the picture that
  the program does not get (Staging's `onclick` swallows it too) --
  locking again on the focus alone would grab the pointer on Alt+Tab.
- **The picture spans the program's ranges** (DOSBox's unlocked
  mapping), not MOUSE.COM's whole virtual screen: a game that narrows x
  to 0-319 would otherwise stop the cursor halfway across the window
  while the hidden desktop pointer went on.
- **The cursor is drawn into the snapshot, not into video memory.**
  MOUSE.COM and DOSBox write it into B800/A000 and save what was under
  it, which is why a DOS program hides the cursor before it draws; a
  program that forgets leaves smears, and one that reads the screen
  back reads the cursor. Drawing it where the window reads the picture
  keeps memory the program's own and costs the faithful smears nothing
  a person wants. The masks still apply in the colour memory holds,
  before the attribute controller, so an inverted cell or an XORed
  arrow looks as MOUSE.COM's did.
- **A program's handlers go at its end.** MOUSE.COM kept a handler
  pointing into a program DOS had freed, and the next movement called
  it; here the owner's end removes them and hides its cursor. A program
  that stays resident (31h) keeps both.

## A DOS graphics mode is shown at 4:3 in one 640x480 picture, and only a planar mode's memory is trapped

Chosen by the maintainer 2026-12-03, with DOS stage 2 (`docs/design/dos-design.md`,
"Stage 2 as built"), each the recommended option.

- **The window: text keeps 720x400; every graphics mode is one 640x480
  picture at 4:3** (G3 of three mockups; an SVGA mode larger than that,
  since VESA, at its own size -- the entry on VESA below). A VGA monitor showed 320x200,
  640x350 and 640x480 at the same 4:3 size, so a DOS game drew its
  circles for pixels 20% taller than wide (320x200) -- in square pixels
  they come out flat. The window resizes only when a program crosses
  between text and graphics. Rejected: G2, every mode, text included, in
  one 720x540 4:3 screen (DOSBox Staging's default) -- text 35% taller
  than the window already picked; G1, the window fitting each mode in
  square pixels (classic DOSBox's `aspect=false`) -- a resize at every
  mode set, and every picture flat. NTVDM, the shape the DOS layer
  follows, never drew graphics in a window at all: a graphics mode
  switched the console to full screen.
- **Chained memory stays plain; a planar mode's window is trapped by one
  range check.** QEMU's `vga.c` maps chain-4 memory as RAM and sends
  only planar access through its data path; DOSBox keeps a handler per
  4 KiB page of the first megabyte and swaps the VGA's on a mode set.
  Here the interpreter's `rd*`/`wr*` compare the arena offset with one
  window, set only while the mode is planar -- one compare per access,
  nothing at all for a Windows program. The page table would be
  general (EMS's page frame could use it) but costs a lookup on every
  access to buy what nothing needs yet. The trap reaches the
  interpreter only: the JIT must learn it before it runs DOS/4GW code
  (stage 4).
- **The picture is read once a frame, not line by line.** DOSBox draws
  each scan line as emulated time reaches it, so a palette change
  mid-frame (copper bars, a status bar in other colours) shows where it
  happened; here the whole frame reads the registers as they stand at
  the snapshot, and such a change shows whole on the next frame. Cheaper,
  and nothing in the timing loop; line by line can follow if a program
  that needs it turns up.

## A 32-bit DOS program runs on a DPMI host in w16, not on an emulated 386's protected mode

Chosen by the maintainer 2026-12-04, with stage 4 of
`docs/design/dos-design.md`. A DOS extender -- DOS/4GW above all, DOOM's
-- gets its program into protected mode one of two ways: it asks a DPMI
host already there (INT 2Fh 1687h, then INT 31h for selectors, memory
and vectors), or it switches the CPU itself (LGDT, LIDT, CR0) through
XMS or VCPI. NTVDM's DOSX and dosemu2 are DPMI hosts; DOSBox emulates the
whole 386 instead -- descriptor tables in guest memory, CR0, paging --
and lets the extender do its own switch.

- **The host, because cpu16 had no GDT to switch to.** w16's protected
  mode is its own descriptor table, filled by the host (`dpmi16.c`
  already answered a Win386 program's descriptor and memory calls);
  there was no CR0, GDT or IDT in guest memory -- until a program's own
  switch got a mode of its own under HIMEM alone, 2026-12-07 ("A DOS
  program's own protected mode is a third CPU mode", below). Emulating them would
  rework every segment load the Win386 path shares, for the extenders
  that switch the CPU themselves -- DOS/32A among them, which take
  DPMI too once real mode looks like V86 mode ("DOS/32A and PMODE/W take
  the DPMI host because real mode looks like EMM386's V86 mode", below).
  DOS/4GW, the extender of most 32-bit DOS games, takes DPMI whenever a
  host answers.
- **Switches are frames in the run loop, never a nested `cpu16_run()`.**
  A real-mode call from protected mode runs on the ordinary time-sliced
  loop with a return address in the BIOS segment, so the PIT, keyboard
  and Sound Blaster interrupt it as they would any code; a nested loop
  would have frozen the machine's devices for the length of every DOS
  call a DOS/4GW program makes through its transfer buffer.
- **BOPs are the host's entry in both modes**, allowed in protected mode
  from one host code selector only (`cpu16.h`'s `bop_cs`) -- the default
  vectors a handler chains to, and every return address the host gives
  out, are real code a program can jump to, as NTVDM's were.
- **The JIT's VGA trap is compiled in only while a planar mode is set**,
  and changing the window flushes all translations (QEMU's shape: memory
  that is I/O takes the slow path). Chosen over a window test in every
  translated access, which every Win386 program would pay for.
- **Speed is DOSBox's `cycles=auto`**: real mode at the fixed 3000 a
  millisecond a game of the 286's years was timed against, a DPMI
  program as fast as the host goes -- it was written for a 386 or
  better and times itself by the PIT -- with `--cycles` until stage 5's
  panel gives each program its own.

## A DOS program's own protected mode is a third CPU mode that reads the program's tables

Chosen by the maintainer 2026-12-07 (scope: unreal mode AND the raw
switch, wider than the recommended unreal-only), the shape decided by
Claude. The entry above still holds for the default machine: under
EMM386's face a DOS extender takes our DPMI host. Under the `himem`
memory manager a program may now switch the CPU itself -- Ultima VII's
Voodoo for unreal mode, DOS/32A and PMODE/W for their raw switch.

- **A third mode, not w16's selectors reworked.** `cpu16` keeps its own
  protected mode -- `desc[]`, RPL 7, entries read live, the host's
  thunks and sentinels -- for Win16 programs and DPMI clients, untouched.
  The program's own protected mode (`gpm`) resolves a selector through
  the program's GDT or LDT in its memory and copies the 8 bytes into the
  register's hidden descriptor, as a 386's descriptor cache does;
  DOSBox's whole-386 shape for this mode alone. Folding the two together
  would have put every Win16 segment load through guest-memory
  descriptors for the sake of a few DOS programs.
- **Filled at the load, kept across switches.** Unreal mode IS the
  hidden descriptor outliving PE: `mov es,bx` in protected mode, clear
  PE, use ES. A cache filled lazily on first use would read the selector
  as a paragraph after the switch; so a load fills it at once, a switch
  first makes every register's current, and real mode's loads write
  only the base.
- **CPL 0 only, at first.** Gates, privilege changes, task switches and
  paging stopped the program, named, instead of being emulated: every
  program met ran at ring 0, and each is a large piece (DOSBox's CPU is
  thousands of lines of them) with no program asking for it yet. Real
  Windows 3.11 asked (2026-12-12, the next entry): rings, call gates
  and V86 mode are emulated now; task switches and paging still stop.
- **INT 0Dh only when the program hooked it.** A 386 raises #GP in real
  mode through vector 0Dh, which unreal-mode managers hook to restore
  their limits. Unhooked, 0Dh is IRQ 5's BIOS stub, whose IRET retries
  the access for ever, so w16 stops with the fault named instead -- a
  hang the 386 would have, traded for a report. Rejected: always stop
  (breaks a program that recovers); always deliver (the hang).
- **The JIT compiles real mode's kept limits in**, flushing only when a
  switch changed one -- an extender switches on every DOS call, so a
  flush per switch would have thrown its translations away constantly.
  The mode itself was interpreted when built and is translated since
  (the next entry).

## Real Windows 3.11 runs on our own CPU grown into a whole 386, beside w16

Chosen by the maintainer 2026-12-12 ("plan, then build stage 1"),
reversing `dos-design.md`'s "Not planned" line for Windows 3.x's own
enhanced mode. w16 stays the way a Windows program runs as a SaunaOS
window (NTVDM's WOW shape); a real Windows runs whole, in a DOS window,
for what w16 cannot run -- a program that wants a VxD or a driver of
its own -- and as a reference machine inside SaunaOS.

- **DOSBox's shape, not 86Box's.** DOSBox runs Windows 3.1 and for
  Workgroups 3.11 in enhanced mode over an emulated DOS, so our INT 21h
  in C stays; booting real MS-DOS (86Box, PCem) would throw away the DOS
  layer for one program. The cost lands in `cpu16`: rings, V86 mode and
  paging, the pieces the previous entry left out.
- **Enhanced mode because there is no other.** The local set is for
  Workgroups 3.11, which has no standard mode (no `KRNL286.EXE`), so
  the cheaper route through DOSX is closed.
- **V86 mode reuses real mode's addressing** (`real` set, `gpm` clear,
  `vm` set) rather than a fourth mode of its own: a paragraph is a
  paragraph either way, and the BOP that reaches DOS from the vector
  table must work in both -- what differs is only where an interrupt,
  a sensitive instruction and port I/O go, which `vm` decides.
- **The JIT stays out of V86 mode and the outer rings** until the speed
  stage: their CLI, STI, PUSHF, POPF, INT n, IRET and port I/O trap by
  IOPL and the I/O bitmap, and a translator that compiled them as real
  mode's would run past the monitor without a sound (the v86mon check's
  "the JIT runs V86 mode" control shows it).

## DOS under paging: the program's buffers through the page tables, DOS's own memory not, and upper memory empty only while a driver looks

Decided 2026-12-12, building stage 2 of Windows 3.11's own enhanced mode
(paging, `DEVICE=`, the real EMM386; `docs/design/dos-design.md`, "Stage
2 as built").

- **Every buffer a DOS call is handed goes through the page tables**
  (`cpu16_linear_ptr()`), a bounce buffer when its pages are not
  physically contiguous -- QEMU's softmmu shape, where a guest access is
  a linear address and only the TLB knows where it lands. Under EMM386
  a file read into the EMS page frame, or a string in a page it mapped,
  is the program's linear address, and reading it physically gives
  another page's bytes; pgmon's "DOS reads buffers by physical address"
  control shows it.
- **DOS's own structures stay physical** (`d->mem`, some 190 places:
  MCBs, PSPs, the environment, the stack frame EXEC and the INT 21h
  return write). Converting them all would buy nothing: they live in
  conventional memory, which EMM386 and WIN386 map to itself, as they
  must for DOS's own code. The day a monitor remaps conventional memory
  under DOS, this is the line to revisit.
- **Upper memory reads as an empty bus only while a driver's INIT runs**
  (`CPU16_MMIO_BUS`), not always as on a real PC. EMM386 write-tests
  C800h-EFFFh to choose its page frame and refused our RAM there as an
  adapter's; but a device window left open puts a compare on every
  load and store of every program, translated ones included, and after
  INIT the driver's page tables decide what those addresses reach. The
  obvious alternative -- a permanent empty bus outside our own EMS --
  costs every `himem` and `nodpmi` game (Tomb Raider among them) for a
  check only a driver's INIT ever makes. Windows' WIN386 scans upper
  memory too, in stage 3: if it must see the bus empty outside a driver,
  that is the time to widen it.

## The JIT trusts the program's own selectors until one is loaded with another descriptor

Chosen by the maintainer 2026-12-07 (both picks the recommended ones); the
bump narrowed to a selector's own change 2026-12-13 (recommended, over
QEMU's keying again).
Translated blocks key on selectors and check them against `desc_gen`,
which w16 bumps whenever it changes one of its own descriptors. The
program's own tables (`gpm`) change by the program's plain stores, which
bump nothing, so one selector value reloaded after its GDT entry was
rewritten would meet a block compiled for the old base.

- **A load bumps `desc_gen` when its selector names another descriptor
  than registers held under it in this generation** (`cpu16.c`'s
  `gpm_hidden()`, from `gpm_load()`, `gpm_null()` and `gpm_set_cs()`;
  `jit16.c`'s `jit16_seg_loaded()`): a table of the selectors seen,
  begun again at each new generation and seeded from the six registers,
  so a selector held since before it is known too. Until 2026-12-13 any
  load that changed the register's own hidden descriptor bumped -- every
  switch of DS between two selectors -- and Windows 3.11's enhanced mode
  bumped 75 million times in 23 emulated seconds, the jump cache hitting
  2.7% of its lookups; now about 1,500, the CR3 loads. A bump costs no
  translation, but every block, the jump cache, `c->jseg` and the fetch
  window check again. The null selector is left out: its register keeps
  the base and limit it had, and nothing trusts them. DOOM bound to
  DOS/32A translated 95% of its instructions under the old rule.
- **Rejected: QEMU's keying** -- a block keyed on CS's base and flags,
  with a flag saying DS, ES and SS are flat and their bases read at run
  time otherwise. Exact, and selector-free, but a second way of keying
  blocks beside w16's own for one mode's sake, touching every cache the
  selectors key (the jump cache, the guard, links, `c->jseg`); weighed
  again 2026-12-13 against the table of selectors seen, which answered
  the same cost inside `gpm_hidden()`.
- **Segment loads, far transfers, INT n, IRET, LGDT and MOV CR0 stay the
  interpreter's**, which reads the program's tables; the blocks between
  them are translated, 32-bit and 16-bit. Rejected for now: inline far
  flow over the program's GDT, as stage 6 did for real mode -- no
  profile has shown extenders transferring far in hot code.
- **Blocks carry a mode** (`jit_mode()`: w16's protected mode, real
  mode, the program's own), since gpm keeps FLAGS as real mode does
  (PUSHF's IOPL and NT) and its selectors are another table's.

## A 16-bit DPMI program's DOS calls run in the host's DOS, translated only where a segment changes hands

Decided 2026-12-04 (Claude, while making Tyrian 2.1 run; the maintainer
picked the goal, not this shape). Borland Pascal 7's and Borland C++'s
16-bit protected-mode programs are loaded by Borland's RTM, which refuses
a DPMI host without the "MS-DOS" extension (INT 2Fh 168Ah) -- Windows'
promise that INT 21h works from protected mode with selectors in the
registers. Windows' DOSX and dosemu2's translator keep that promise by
copying each buffer through a real-mode transfer buffer and running real
mode's INT 21h; HDPMI does the same.

- **No transfer buffer.** DOS here is host C behind BOP stubs, and it
  reaches guest memory through `cpu16_ptr()`, which resolves a selector
  as readily as a segment -- the Win16 path's `file16.c` was already
  answering protected-mode DOS calls that way. So `dosdpmi16.c` runs
  INT 21h in the host directly and translates only what takes or gives
  a segment: vectors (25h/35h are protected mode's), memory (48h-4Ah
  hand out selectors, as 0100h's), the PSP (50h/51h/62h), 2Fh's DTA when
  DOS set it in real mode, and the segments 34h, 52h, 5D06h and 63h
  answer. 00h, 31h and 4Ch go down to real mode, where the PSP's return
  is. Cost: a real-mode hook on INT 21h never sees these calls (NTVDM's
  DOSX had the same). Not translated yet: EXEC and INT
  10h's and 33h's pointer calls; 32-bit clients get none -- their
  extender (DOS/4GW) translates for itself.
- **A not-present descriptor is a CPU state, not a refused call.** RTM
  marks a program's segments not present and loads each from the
  executable in its #NP handler the first time it is touched, as
  Windows' KRNL286 did. cpu16 keeps such a descriptor (`D_ABSENT`, base
  and limit the program's bookkeeping), raises FAULT_NP when it is
  loaded into a segment register or CS, and the exception frame carries
  the selector and the stack pointer the instruction found, so a far
  CALL or RETF runs again cleanly once the handler marks it present.
- **A client that goes resident keeps its protected mode.** RTM ends
  with 31h and serves the program after it through INT 2Fh, switching
  itself up with 0306h's raw switch; its selectors, memory and vectors
  stay until its PSP's block is freed, as HDPMI and Windows' DOS boxes
  keep them.
- **A REP counts each repetition as an instruction**, DOSBox's cycle
  count. Counted as one, a protected-mode program at 100,000
  instructions a millisecond copied its 64,000-byte frame thousands of
  times an emulated millisecond, and Tyrian ran fifty times slower than
  real time.

## DOS/32A and PMODE/W take the DPMI host because real mode looks like EMM386's V86 mode

Chosen by the maintainer 2026-12-06 (`docs/design/dos-design.md`, "The
memory manager as built"). DOS/32A and PMODE/W switch the CPU themselves
in real mode, which w16 cannot run, and ask VCPI or DPMI in V86 mode.
Three ways to run them were offered:

- **Real mode looking like V86 mode -- picked.** NTVDM's shape: DOS in
  V86 mode beside a DPMI host, no VCPI. A scratch build showed both
  extenders' programs running on the existing host with four small
  changes (IOPL fixed at 3, CR0 readable, SMSW's PE, PSP:2 kept), and the
  numbers are the reference VM's under EMM386, not guesses.
- **A VCPI server** (EMM386's shape) -- rejected: a VCPI client runs its
  own GDT, IDT and page tables at ring 0, which needs paging and CR3 in
  cpu16.
- **Emulating the 386's own switch** (DOSBox's shape) -- rejected:
  descriptor tables in guest memory rework every segment load the Win386
  path shares, stage 4's reason against it.
- **A setting, not always on.** The maintainer asked for it per program
  (the recommendation was always on, as NTVDM was): some programs refuse
  V86 mode. It is the memory manager rather than a "CPU mode" row
  (mockup M2 over M1) because EMM386 is what put a real machine in V86
  mode and gave it EMS -- one choice decided both, and "EMS in real
  mode" was a machine nobody had.

## A DOS DPMI client may store through a readable code selector, as DOSBox lets it

Chosen by the maintainer 2026-12-08, from Descent's General MIDI setup.
Descent 1.5's and Descent II's official `HMIMDRV.386` writes two flags
into its own code segment through CS; a 386 raises #GP (the game hangs a
real PC at its first MIDI message), dosemu2 and NTVDM, on a real CPU,
would fault too, and DOSBox, which checks no segment's type, runs it --
which is where DOS games are tested today (eXoDOS ships that very file).

- **DPMI clients only -- picked.** A write through a readable code
  selector of the DPMI host's table goes through; the limit is still
  checked. The decision sits in `mem_slow()` and the C side's pointer
  checks, so the fast path is the 386's.
- **Not the program's own protected mode, nor Win16.** The maintainer
  asked what a Windows 3.11 run inside the DOS box later would meet: it
  would run in the program's own protected mode (its own GDT, paging),
  which keeps the 386's rule, as w16's Windows programs keep 3.1's GP
  fault. DOSBox applies no check anywhere and still runs 3.11, so
  nothing there depends on the fault either way.
- **Rejected: staying a 386** (the CD's 1.0 driver or a community 3-byte
  fix in the game's folder) -- every DOSBox-tested copy of the game
  would stop, and **a per-program setting** -- a switch nobody would
  know to turn on.

## A DOS program's processor is its own setting, a 486 unless it asks for a 386

Chosen by the maintainer 2026-12-09, from Jazz Jackrabbit: its CONFIG.000
(eXoDOS's, saved under DOSBox) holds the processor RTM reported, and our
DPMI host said "386" while the CPU ran the 486's instructions and Win16's
GetWinFlags said 486 -- so the game took the PC for a new one and opened
its Gameplay Options instead of its intro.

- **A per-program setting, its own row (P1) -- picked**, over the
  recommended "486 everywhere, no setting": DOSBox keeps `cputype` beside
  its cycles, and a program that wants a 386 (or saved a 386's config)
  can have one. The default is a 486, DOSBox's own default's class.
- **Rejected: the Speed list deciding it (P2)**, 86Box's shape, a CPU
  model and its clock in one -- slowing a game down would change what it
  detects, and Auto, the default, would have to mean one of the two.
- **A 386 is a 386 in what a program can see** (picked over "identity
  only"): DPMI's processor, EFLAGS' AC, and the 486's instructions
  stopping with their name -- a 486-only program on a 386 setting is told
  why, rather than running on.
- **No CPUID**: the 486s DOS games were tested on mostly lacked it, and
  a Pentium choice would need it plus its family's answers.

## EMS maps by copying a page into the frame, not through a memory window

Chosen 2026-12-04, with stage 5 of `docs/design/dos-design.md`. LIM EMS
shows 16 KiB pages of expanded memory through a 64 KiB page frame
(E000h here); a call to INT 67h changes which page each quarter shows.
EMM386 did it with the 386's paging -- the frame's linear pages pointed
at other physical memory. w16 has no paging, so the frame is either a
window (every access to E000h a call, as the planar VGA's A000h is
through `cpu16`'s mmio window) or plain memory that each map fills.

- **Copy-on-map** (`ems16.c`): mapping a page writes the frame's old
  quarter back to the page it showed, then copies the new page in. The
  frame is the ordinary arena memory at E000:0000, so real mode, a DPMI
  program's selector over the first megabyte and the JIT's translated
  flat stores all reach it with no trap -- the one window `cpu16` has is
  the VGA's, and a second would put E000h on the slow path of every
  translated access a DOS/4GW program makes. A game maps a few pages a
  frame; 32 KiB of copying each is far below what a window would cost.
- **The trap is aliasing**: LIM 4.0 lets one page show in two frame
  quarters, and with copies a write to one is not seen in the other.
  No game is known to rely on it. Anything that reads or writes the
  pages' storage directly (57h's move and exchange, a reallocation)
  first writes the frame back and afterwards reloads what is mapped.
- **Under one budget**: the pages come from the arena with XMS's and
  DPMI's, inside the program's `dos_memory`, and EMS's free count is
  what is left of it -- EMM386's pool came out of the same extended
  memory HIMEM managed.

## A DOS program's sound card is one of DOSBox's set, each answering as that card did

Chosen by the maintainer 2026-12-04, with stage 5. DOSBox offers
`sbtype` sb1, sb2, sbpro1, sbpro2, sb16, gb (Game Blaster) and none, and
an OPL mode on its own; dosemu2 and QEMU model one card each. The
setting here (`dos_sound`) is DOSBox's useful five: an SB16 (DSP 4.05,
OPL3, CT1745, MPU-401), an SB Pro 2 (DSP 3.02, OPL3, 8-bit stereo through
mixer 0Eh, CT1345), an SB 2.0 (DSP 2.01, OPL2, mono), an AdLib (an OPL2
at 388h alone) and the PC speaker alone.

- **Why a choice at all**: games of the early 1990s detect the card by
  its DSP version and FM chip and take a different path for each -- some
  refuse an SB16's DSP 4 or misplay through its SB Pro emulation; the
  fix DOSBox users reach for is `sbtype=sbpro2`.
- **One card model with a type, not five devices**: `sb16.c` keeps its
  DSP, mixer and OPL and asks `d->card` at the few places the cards
  differ -- the version E1h answers, which commands a DSP before 4.xx
  takes and ignores (DOSBox's `check_sb16_only()` list), the mixer's
  registers (a register a card lacks reads 0Ah, as DOSBox answers), the
  OPL2's absent second bank and status bits 1-2, and which ports answer
  at all. The environment's BLASTER follows the card (`dos16_blaster()`).
- **Not taken**: the SB 1.x and SB Pro 1 (dual OPL2) -- no game needs
  them over the SB 2.0 and SB Pro 2; the Game Blaster, an MT-32 and a
  Gravis Ultrasound, which are separate devices, not types of this one.

## VESA's video memory is one shared object mapped twice, and an SVGA mode is shown at its own size

Chosen by the maintainer 2026-12-04, with DOS's VESA modes
(`docs/design/dos-design.md`, "VESA as built"), each the recommended
option over the mockups V1 and V2.

- **The bank window and the linear frame buffer are one memory.** QEMU's
  std-vga maps its 64 KiB bank window over video memory as an alias, and
  DOSBox's page handlers point the bank's pages at it; both make a
  program's stores plain memory. Here video memory is one shared-memory
  object, mapped whole at the top of w16's arena (the frame buffer) and
  64 KiB of it at A0000, remapped with `mmap(MAP_FIXED)` at each bank
  switch: two system calls a switch and a page fault per page touched
  after it, and the interpreter and the JIT see plain memory with no
  check at all. Rejected: copying the bank in and out at a switch -- a
  game drawing sprites across bank edges switches thousands of times a
  frame, 128 KB each -- and `cpu16`'s mmio window, which a planar mode
  already uses: a callback a byte, and a JIT trap on every access. The
  kernel's `mmap` honoured no offset over an shm object until this (it
  mapped page 0 whatever was asked); a window into the middle of an
  object is what POSIX's `mmap` always allowed.
- **The frame buffer's linear address is its physical one.** DPMI 0800h
  answers with the address it was given, as it already did for the first
  megabyte; a program that skips the mapping and uses a flat selector
  reaches it too.
- **An SVGA mode is shown at its own size (V1)**, its pixels square --
  SVGA modes are 4:3 already (1280x1024 5:4) -- shrunk to fit the screen
  with its aspect kept; a VGA mode keeps G3's 640x480 box. QEMU's window
  and classic DOSBox's take the guest mode's size the same way. Rejected:
  V2, G3's box for every mode, which scales 1024x768 down and turns an
  SVGA game's 8x16 text to mush.
- **The protected-mode interface writes the S3's registers**, since a
  program calls its copy from its own code segment, where w16's BOP is
  not taken: CR6Ah and CR69h through port 3D4h, as an S3's BIOS does
  and DOSBox's S3 decodes.

## Code that rewrites its own operands is translated once and reads them as it runs

Chosen by the maintainer 2026-12-06 (`docs/design/w16-jit-design.md`,
"Self-modifying operands"). The Build engine (Duke Nukem 3D) patches
immediates and displacements into its texture loops before every call,
about 16,000 times an emulated second; each patch dropped the loop's
block and the JIT gave the page up. Three answers were offered:

- **DOSBox's dynamic core's -- picked.** A byte a store rewrote is
  recorded; a block made again loads an immediate or displacement there
  from the guest's bytes as it runs, and a store inside such fields
  alone drops nothing. Each loop is translated once. Opcodes, ModRM
  bytes and branch displacements stayed compiled in, rewriting them
  still dropping, as in DOSBox -- until Heretic (below).
- **QEMU's: translate again at every rewrite** -- rejected after
  measuring it (never give a page up, translate a dropped start at its
  next arrival): 21.1 s -> 13.4 s for Duke's 30 emulated seconds, but
  866,000 translations and 4.4 s of `mprotect` and flushes, a cost the
  ASUS pays two to three times over. DOSBox's shape: 5.9 s.
- **QEMU's now, DOSBox's later** -- rejected: the second half would
  have replaced the first.

Two consequences a later change should keep:

- **The give-up is per block start, not per page.** Build's translucent
  spans rewrite a ModRM at every call -- a real drop -- and the page
  rule then gave up the page holding the hot loop too.
- **A per-byte write map (`j->wmap`) decides a store's fate first**:
  without it every kept patch walked the page's ~90 blocks, a third of
  Duke's time. DOSBox keeps the same map, for the same reason.

Decided without asking on 2026-12-08, inside the maintainer's pick of
the JIT's leftovers: **a rewritten opcode, ModRM or branch displacement is
GUARDED -- compared as the block runs -- not left to drop**. Heretic's
column drawer moves a RET through an unrolled loop, two stores a column;
each dropped the loop's block and its starts were given up. Ending a
block before such a byte, the interpreter running that one instruction,
was the other shape; it costs an exit at every guarded instruction on
every pass, where the compare costs one only where the byte differs --
once a column, at the RET.



## Real-mode code is translated at every speed, and a translated run ends where the interpreter's would

Chosen by the maintainer 2026-12-06 (`docs/design/w16-jit-design.md`,
"Stage 6"): DOS's real-mode code is translated whenever the JIT is on,
segment loads and far transfers inline.

- **Every speed, not DOSBox's split.** DOSBox's `core=auto` runs real
  mode on its normal core and switches to the dynamic core only once a
  program enters protected mode: real mode's speed is capped, and it is
  where self-modifying code and timing loops live. Rejected: Auto's
  3000 instructions an emulated millisecond is within the interpreter's
  reach, but the speed list's 486DX2, Pentium and As fast as it goes are
  not, and two paths for one program double what must be tested. QEMU
  translates real mode like any other; so does w16.
- **Segment loads, far transfers, INT n and IRET inline** (the maintainer's
  pick over loads alone): real mode needs no descriptor for any of them,
  and Borland's and Microsoft's real-mode code is made of far calls. A far
  transfer leaves through the jump cache, which looks the new CS:IP up --
  not a direct exit patched to the target, whose link test is for blocks
  of one CS.
- **A run ends on the interpreter's instruction** (QEMU's icount shape,
  decided rather than asked): a block runs only if all of it fits in what
  is left of the run, and leaves after a REP that leaves the rest no room.
  A run that overshot by up to a block's length put each of a DOS
  slice's interrupts a few instructions from the interpreter's, so a
  translated game drifted from the interpreted one and neither could
  check the other. Exact, a whole game's pictures and sound are the
  interpreter's, which is how stage 6 was tested; it cost no measurable
  time in DOOM's, Quake's, Duke's and Heretic's demos. Keep it: a change
  that lets a block run past `c->jit_stop` takes that oracle away.

## A DOS program that refuses EMM386 is offered HIMEM only, never switched to it

Chosen by the maintainer 2026-12-07 (`docs/design/dos-design.md`, "The Run
with HIMEM only offer as built"): when a DOS program looks for EMM386 and
quits, or is stopped switching the CPU itself under V86 mode, its window
offers **Run with HIMEM only**; one click saves that program's
`dos_manager=himem` and runs it again. Nothing changes without the click
-- Windows' Program Compatibility Assistant's shape. Windows 3.1's 386
enhanced mode is offered the same way (2026-12-13), its start-up broadcast
unanswered being the signal; at a DOS prompt the offer starts the prompt
again with its drives and types the refused line again, for that window
only.

- **Not switched automatically.** A program that checks for EMS and then
  quits for another reason -- a missing file, a bad configuration -- would
  have its memory manager changed silently, and the next run could break
  in a new way with nothing on the screen saying why.
- **Not a shipped list of known games** (Windows' compatibility database,
  Proton's and Boxer's per-game settings). Exact for the games on it, and
  nothing for every other one; the signal is the program's own behaviour,
  which every refuser shares.
- **Not HIMEM only by default.** DOS/4GW and EMS games need EMM386, and
  DOS/32A and PMODE/W programs run slower under HIMEM, where their own
  protected mode is interpreted.
- **Judged by the process, not the run's exit code.** Ultima VII's wrapper
  ends 0 after its child quits 1; the offer is raised when the PROCESS that
  opened EMMXXXX0 ends within 5 emulated seconds without calling INT 67h.
  Reading CR0 is no signal: PMODE/W reads it and runs under every manager.
- **Over the picture, not a taller window** (the maintainer's pick over a
  strip that grew the window and over a short reason in the end bar): the
  window keeps its size; the strip covers the last screen's bottom two
  rows, so it has an x to hide it, and a ? for the plain-words reason.

## A DOS window's settings are a menu bar, kept through one allow-listed SET line

Chosen 2026-12-07 (the maintainer's M1 and R1, from PNG mockups over a DOOM
window). **Where the settings are**: DOSBox-X puts every option in a menu
bar; Windows 3.1's DOS box hid them behind the control menu's Settings
dialog, Windows 95's behind a toolbar; Boxer (macOS) in a status-bar
flyout. A menu bar is the one a person finds without being told, and
`uui_menubar` already existed. Its cost is the keyboard: DOSBox-X's
menus take Alt and F10, which DOS games use (Alt to fire in many, F10 in
others) -- so while a program runs the bar here is the MOUSE'S ONLY, and
the keys stay the program's; after the end F10 opens it, as Windows does.

**How a change is kept**: the sandboxed `w16` cannot write its program's
file (the entry above: `drive_c` in the same file would let a taken-over
`w16` widen its next run). The broker had grown a line per setting
(`EFFECT`, `FULLSCREEN`, `HIMEM`); seven more would have been seven more
verbs. Instead one `SET\t<key>\t<word>` line, refused unless the key is
in the broker's own allow-list of the DOS window's keys (`scale`,
`dos_speed`, `dos_sound`, `dos_memory`, `dos_manager`, `dos_fullscreen`,
`dos_fit`, later `dos_lock`) and the word is one the key's table takes
(`w16_prefs_save_word()`). The narrowing is the same -- no path, no
drive, nothing that widens a sandbox is on the list -- and a new window
setting is one bit in the list, not a new verb. `EFFECT` stays its own:
it writes eight keys from one preset word.

**Resizing (R1, not R2's snap to the scale's steps)**: DOSBox Staging
resizes freely with the picture at its aspect and `integer_scaling` for
whole steps; Windows 95's DOS box took only the sizes its fonts gave. Free
resizing with the same fit as full screen means one fit function and the
same `dos_fit` setting for both. A size the person chose is kept across
mode changes (the window used to follow every mode's box, which would
undo their drag at the next mode set); View > Size gives the window back
to the scale.

## A DOS snapshot is the emulator's own save state: the whole machine, exact, kept newest five per program

Chosen 2026-12-07 (the maintainer's C, rolling five, the whole machine and a
shared filmstrip, from PNG mockups over real DOOM frames). **What real
systems do**: DOSBox-X saves states into numbered slots from its menu,
labelled with the program and the time; RetroArch keeps numbered slots with
a picture each, saved and loaded from hotkeys; VirtualBox and Hyper-V list
whole-VM snapshots with a screenshot and a time. Each is the EMULATOR
writing its own machine to a file -- no OS checkpoints a process for this
(Linux's CRIU does, for a different job, and Windows has no equivalent).
SaunaOS follows the emulators: w16 owns every byte of the DOS machine, so
it writes them itself.

**Exact, not "close enough"**: a snapshot restored -- in a new process or
over the running one -- runs on byte for byte as the machine did, picture
and sound (`dos16_hostcheck.py`'s snapshot section proves it on its own
program, and DOOM, Heretic, Quake, Keen 4 and Tyrian were compared locally
the same way). The FM chip is saved whole through `uopl_save()` --
Nuked-OPL3's struct with its pointers, all into itself, written as offsets
-- because replaying its registers silenced every note held at the moment
(Tyrian's music came back a second late and never sample-exact). The MIDI
synth cannot be saved (its voices point into the SoundFont), so it is the
one approximation: each channel's bank, program, controllers and bend are
replayed into a new synth, and a note held at the moment starts again
silent.

**Host pointers never reach the file**: struct dos16 is written whole with
its pointers cleared, a pointer into the arena becomes its offset, and the
heap objects (the DPMI client, XMS, EMS, the shells, the open files) are
written by their own files as sections. The arena's base differs between
processes, so this is what lets a snapshot outlive its run. A struct's size
is checked as it is read: a snapshot from a w16 whose machine is laid out
otherwise is listed as "Older w16" and refused, never misread -- nobody
else runs SaunaOS, so there is no migration.

**What is the snapshot's and what is the window's**: the machine and DOS's
state are the snapshot's; the window's own settings -- the speed, the JIT,
drive C:'s folder, the session's keyboard layout unless KEYB chose one --
stay the window's. An open file is held by its HOST PATH and position and
reopened at restore; one deleted since stays closed, as a file another
program deleted would. So a snapshot is restored in its own program's
window, where drive C: is the same folder.

**The overlay (C), not a menu of pictures (A) or a window of cards (B)**:
it works in full screen, where the menu bar is hidden; the keys are the
DOSBox convention the window already had (Ctrl+F10's lock): Ctrl+F5 takes,
Ctrl+F6 shows -- the Ctrl press itself still reaches the program, as with
Ctrl+F10. The program is PAUSED while the overlay is up, so what is shown
is the moment it will go back from. **Newest five, rolling**: nothing to
choose when taking one (RetroArch's slots make the person pick and
overwrite); the sixth deletes the oldest. Kept in `$XDG_DATA_HOME/win16/
snapshots/<the program's key>/`, the same key as its settings: a save
state is the person's data, as Dolphin keeps its under `~/.local/share`.

## Retro Launcher's categories group folders, each folder in one

Chosen 2026-12-10 (the maintainer's C1, from PNG mockups on the real window
with their own folders). **What real launchers do**: LaunchBox groups its
platforms into "platform categories" the user makes; Steam and Lutris keep
collections (categories) of single games, a game in any number; a file
manager shows the folder tree as it is on disk. SaunaOS follows LaunchBox:
Retro Launcher's unit is already the folder -- its list, its name, the
section it is listed under -- so a category is one more word per folder
(`folderN_cat` in `win16.conf`), each folder in one, and choosing one lists
every folder in it. Rejected: collections of programs (Steam's), which add
a second way to organise beside the folders; and the folders nested as on
disk, which leaves organising to moving files and names rows by their
directory. The sidebar became `uui_tree` (the widget System Settings and
Files use) with a category as an app-owned parent (`UUI_TREE_CLOSED`/
`OPEN`), so a closed one stays closed between runs (`closed=` in
`retrolauncher.conf`) and the tree's 64-node collapse bitmap never limits
it.

**Names**: two programs with the same file name in two folders (one music
disk player, MDP.EXE, in each disk's folder) are shown by their folders'
names; Program > Rename gives any program its own (`launcher_name=` in its
settings file), over both. The maintainer picked both rules.

**Dragging** (picked the same day): a folder into a gap or onto a
category's row, a category between top-level rows as a block -- the
shape of Explorer's navigation pane, where a row's middle is "into" and
its edges "between"; rejected gaps only (a closed category could be
entered only by the gap under it) and dragging program tiles (moving
files on disk is a file operation with questions of its own).

**Sub-categories, to any depth** (picked 2026-12-11). LaunchBox's platform
categories nest inside one another, and the freedesktop menu specification's
`<Menu>`s nest the same way, a menu's path its names joined; Windows' Start
menu folders nest on disk. SaunaOS follows: `folderN_cat` holds a path
(`Games/Shooters`), so a flat name already is a top-level category and
nothing migrates, and '/' is refused in a name as '|' and '#' are. A
category with nothing in it exists only as an empty one the person made,
kept in the launcher's own state rather than in `win16.conf`, which w16 and
the installer share and which knows only folders. The Category and Move to
menus nest as KDE's Copy To/Move To do -- a branch's own entry first, since
a submenu row only opens -- rather than one flat list of paths, which grows
as long as the tree; Move to GREYS the category itself and what is below it
rather than leaving them out (`docs/gui-guidelines.md`: a control that
cannot act is greyed), so the tree reads the same in both menus. The in-app
menu opens five levels; below that a category's descendants are listed flat
by their path.


## A DPMI host stub's BOP runs inside the translated block that reached it

Picked 2026-12-10 for Jazz Jackrabbit's intro (`docs/design/w16-jit-design.md`,
"The DPMI host's stubs inside a block"). Measured first: its 22.4 million
returns to the dispatcher in 20 emulated seconds were all INT 21h 4201h,
Borland's FilePos, reaching the host's stub through RTM's hook, which
chains on by a far JMP.

**What real systems do.** QEMU's user mode ends the translated loop at a
`syscall` (EXCP_SYSCALL), runs `do_syscall()` and comes back in through
its jump cache. DOSBox's callbacks are an opcode its cores stop at, and
the main loop runs the handler. Both leave, and both come back cheaply: a
hash lookup.

**Why this shape.** Leaving here cost far more than coming back does in
either: a dispatcher run, a resync of all six segment registers and the
interpreter's turn for the BOP. So the BOP is stepped where every way
into a stub ends -- the block's jump-cache lookup (`host_stub()`) --
rather than at INT n alone (`jit16_far()`), which RTM's far JMP never
passes. The run's count not yet in `c->steps` is added for the step, so
the BOP sees the instruction clock the interpreter would, and the
translated run still ends on the interpreter's instruction. Anything a
16-bit block could not go on into -- real mode after a reflection, a
32-bit segment, a fault or a wait -- leaves for the dispatcher as before.
Measured: Jazz's dispatcher runs 22.4 M -> 160 k, but only 9.7 -> 9.4 s;
most of the rest came from a selector memo for the far transfers around
those calls (8.5 s in all).

## MS-DOS 4.0's source settles how DOS did a thing; MS-DOS 6.22 itself settles what a program sees

Recommended and taken 2026-12-11, when Microsoft's MIT-licensed
MS-DOS 4.0 source (github.com/microsoft/MS-DOS) was first read here. The
DOS layer had been written from Ralf Brown's interrupt list, DOSBox and
the reference VM's MS-DOS 6.22.

- **The source answers questions about DOS's INTERNALS**, which barely
  moved from 3.3/4.0 to 6.22: the frame DOS's INT 21h entry keeps
  (`DISP.ASM`'s `save_world`, `DOSSYM.INC`'s `user_environ`), which
  calls skip it, CLOCK$'s tick arithmetic (`BIOS/MSCLOCK.ASM`), EXEC,
  find, the FCBs, INT 24h and COMMAND.COM's batch parsing. Its first
  read corrected two guesses: the frame's order is AX BX CX DX (w16
  kept AX CX DX BX), and CLOCK$ truncates both ways with 1193180 Hz.
- **Real MS-DOS 6.22 stays the oracle for BEHAVIOUR** -- it is what
  programs ask for (version 6.22) and what the reference VM runs; 4.0
  has none of 5.0's and 6.x's additions (upper memory blocks and 5802h/
  5803h, DOS in the HMA, 3306h, 4B05h) and its own bugs.
- **Read and cited, not copied**: a comment or a section here names the
  file that settled a question, as DOSBox is named; w16's code stays
  written here, as it was before the source was open. The MIT licence
  would allow more; one way of writing the layer keeps it reviewable.
- **Read when a question comes up**, not swept against the whole layer:
  the clone is kept local-only beside the other fixtures
  (`saunaos-other/msdos-source`), and fetching or updating it reaches
  github.com, reported as testing's network use is.

## The Voodoo's pixel loop is compiled per mode from a table in C, not generated at run time

Picked 2026-12-12, after measuring three ways on recordings of
Carmageddon's race and Tomb Raider replayed headless (`dos16_check
voodoo-replay`, the same picture hashes each way). The roadmap had a
run-time code generator, 86Box's shape (`vid_voodoo_codegen_x86-64.h`),
for a card-bound Carmageddon (~13 frames a second on the ASUS).

- **The gain is in knowing the mode, not in who writes the code.** The
  pixel loop became one inline function of the five mode registers
  (fbzMode, fbzColorPath, alphaMode, fogMode, textureMode) with the
  colour combine, fog and blend inlined into it; instantiated with a
  mode's values as constants, GCC folds the pipeline's switches: 86 -> 54
  cycles a pixel for Carmageddon, 72 -> 48 for Tomb Raider. A generator
  would emit the same code for the same modes -- it buys coverage of
  modes nobody listed, not speed.
- **Not four pixels a pass.** Carmageddon's main mode hand-written with
  SSE (four lanes, the depth and chroma tests as masks) beat its
  compiled scalar loop by ~7%: the texel, palette and fog-table reads
  are per pixel whatever the width. Not worth a SIMD generator, nor a
  hand-written loop per mode.
- **MAME's shape**: MAME's Voodoo lists the modes real games use and
  compiles a rasteriser for each, the rest through its generic one. A
  game's modes are a few, and one or two hold nearly all its pixels
  (Descent II 99%+ in one), so the list grows a line or two per game:
  `voodoo-replay F --generic` prints them ready to paste, and `w16
  --stats` shows the share of pixels that took a compiled loop.
- **Exactness is by construction and checked anyway**: a listed mode's
  loop IS the generic one with constants, picked by an exact match of
  all five registers; `dos16_check voodoo` draws random triangles in
  every listed mode both ways and compares the buffers and counters.

## A DOS virtual machine's DOS state is MS-DOS's swappable data area in DOS's memory, not a C context per VM

Picked 2026-12-14, for a DOS prompt inside Windows 3.11's 386 enhanced mode (Windows for
Workgroups 3.11 running in a DOS window, WIN386 and all). Each virtual machine must keep its own
current PSP, DTA, drive, BREAK and folders; ours kept them in C, so a second VM would have used the
first's -- worse, KRNL386 sets the PSP for each Windows task, so a DOS prompt's next file call could
land in a Windows task's handle table.

- **What MS-DOS and WIN386 do.** MS-DOS keeps that state in its swappable data area (SDA) -- the
  DTA at 0Ch, the PSP at 10h, the drive at 16h, BREAK at 17h -- and its folders in the CDS. WIN386's
  DOSMGR finds the SDA through INT 21h 5D06h and keeps a copy per VM, swapped as VMs switch. DOS
  itself never knows which VM is running. DOSBox's emulated DOS keeps its PSP and DTA in its SDA in
  emulated memory for the same reason, and answers DOSMGR's INT 2Fh 1607h questions with "no
  instance data", as we do.
- **Ours follows it**: the SDA in DOS's memory is the truth. C still works on its own copies, and
  meets the SDA at every host call (`dos16.c`'s `sda_in()`/`sda_out()` around `bop()`): a field the
  guest's copy changed since C last wrote it is taken -- that is what a swap looks like from C --
  then C's values are written back. The CDS's folders the same way while paging is on.
- **Not a C context per VM**, picked by which VM's page tables are loaded: smaller, but it guesses at
  WIN386's private layout, and Windows would never know the state exists. Every C table keyed by a
  PSP (the shell's, the mouse's) could still collide across VMs; none has, and it is not built.
- **The same session's companions, for the same reason -- a real BIOS and DOS keep this in the
  machine:** the BIOS decides text or graphics from its mode byte at 40:49, not the card's registers
  (under WIN386 those are Windows' own while a DOS window's mode lives in its VM); the keyboard
  interrupt reads port 60h and sends its EOI with its own IN and OUT, which VKD and VPICD trap (the
  C-side EOI let only a VM's first key through); a mode set clears video memory through the page
  tables.

## Our EMM386 answers Windows' start-up broadcast with EMS frozen, not a full Global EMM Import

Picked 2026-12-14. Windows 3.11's WIN386 under our EMM386 sent INT 2Fh 1605h, found nothing to take
it out of V86 mode, and quit; Windows ran under HIMEM only.

- **What real memory managers do.** EMM386 and QEMM answer 1605h with a routine WIN386 far-calls
  (AX 0: leave V86 mode, AX 1: back, at Windows' end), and through EMMXXXX0's IOCTL read hand
  WIN386 a Global EMM Import: the page frame, the UMBs and every EMS handle's pages, which WIN386
  then serves to its VMs as EMS. WIN386 asks EMMXXXX0's IOCTL 00h for bit 14 (4402h answered) first,
  and without the import says "Unsupported expanded-memory driver". DOSBox's EMM386 answers with an
  import of the frame and the empty system handle only.
- **Ours is DOSBox's**: the routine (`dosmach16.c`'s `dos16_emm_switch()`) drops our V86 mode's face
  and parks EMS (`ems16_park()`): the frame's pages written back to their handles, INT 67h answering
  80h while Windows has the machine, the frame reloaded at its end. The import names the frame alone,
  so Windows gives its VMs its own EMS. What a program held before WIN waits, untouched, in the arena.
- **Not the full import**: our handles' pages are arena memory C allocates, not pages in a table
  WIN386 could take over; handing them over means moving EMS's storage into the emulated machine's
  extended memory first. Nothing run so far holds EMS across WIN.
- **Not refusing** (the earlier state): Windows is a program people start from a DOS prompt, and the
  default manager is EMM386.
