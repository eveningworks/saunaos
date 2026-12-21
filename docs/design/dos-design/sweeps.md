# DOS design, as built: the sweeps -- games, music disks, applications

Sections moved verbatim from [dos-design.md](../dos-design.md), which keeps the plan
and an index of every section here; a new "as built" section on this topic goes
at the end of this file, with its line in that index.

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

## The early-80s sweep (2026-12-21)

Twelve titles of 1980-86, each driven headless to playing (`dos16_check
run ... --cycles 300 --keys --ppm`), eXoDOS's DOS versions (a booter has
no DOS under it and does not run -- roadmap): Alley Cat, Digger, Frogger,
Jumpman, Karateka, Lode Runner, Pango, Paratrooper, Rogue, Sopwith,
Tetris (AcademySoft's) and Zork I. CGA's four colours, 40-column text and
the PC speaker throughout; local-only fixtures, as the sweeps before.
Not yet run on the ASUS.

- **Zork I: a buffer across a segment's end.** Infocom's 1987
  interpreter loads its story in 7E00h-byte reads, one of them at
  0C26:FC00. `w16_file_rw()` gave a real-mode buffer the rule made for
  Windows 3.1's protected mode -- the bytes past the 64K dropped, the
  whole count returned -- so 31 KB of the story were missing and the
  first command that needed them ended in "Fatal error: Undefined
  operation". DOS moves DS:DX to paragraph + offset 0-15 before a read
  or a write (4.0's `Align_Buffer`, `HANDLE.ASM`), so the transfer runs
  straight on. A short count is no answer: the interpreter calls that
  "Preload read failed".
- **The other eleven: nothing.** Four looked stuck at a prompt and were
  not: the script's key came before the prompt was up (Paratrooper's
  title takes ~10 s to draw at 300 cycles; Alley Cat's title eats a
  key). Take a frame a second (`--every`) before blaming the keyboard,
  and `{until}` a pixel of the prompt.
- **Their speed is an 8088's**: `dos_speed=8088` (300) in the program's
  preferences, or `--cycles 300`.
