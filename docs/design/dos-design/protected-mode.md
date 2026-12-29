# DOS design, as built: protected mode -- stage 4, Borland's RTM, the extenders, stage 6, the raw switch, HIMEM only

Sections moved verbatim from [dos-design.md](../dos-design.md), which keeps the plan
and an index of every section here; a new "as built" section on this topic goes
at the end of this file, with its line in that index.

## Stage 4 as built (2026-12-04): protected mode

Picked 2026-12-04, over stage 5 (Retro Launcher) and stage 6 (the
real-mode JIT): a DPMI host in w16 rather than an emulated 386 protected
mode; the JIT's A000 trap compiled in only while a planar mode is set;
DOSBox's `cycles=auto` plus a `--cycles` switch now; and all of stage 4
at once, DOOM's DOS executable included.

- **What real systems do.** NTVDM's DOSX and dosemu2 are DPMI hosts
  beside the DOS they run: a DOS extender finds one (INT 2Fh 1687h) and
  asks it for selectors, memory and interrupt vectors. DOSBox has no host:
  it emulates the 386 itself -- CR0, the GDT and IDT, paging -- and the
  extender switches the CPU through XMS or VCPI as it would on bare DOS.
  DOS/4GW takes DPMI when there is one. We follow NTVDM: protected mode
  IS cpu16's descriptor table, which has no GDT, IDT or CR0 to switch, so
  the host is the way in -- and the Win386 programs' `dpmi16.c` already
  answers its descriptor and memory calls.
- **The host** (`dosdpmi16.c`). 1687h's entry switches a 16- or 32-bit
  client with CS, DS and SS made selectors of the same memory, ES the
  PSP's and the PSP's environment a selector. Its end -- 4Ch reflected
  to DOS, Ctrl-C, a fault -- frees every selector and block, puts the
  environment's segment back and leaves the CPU in real mode, so a batch
  file runs two DOS/4GW programs in a row. A client a running one
  started NESTS over it (2026-12-10, the application sweep below).
- **Mode switches are frames, never nested CPU loops.** Going down to
  real mode (a reflected interrupt, 0300h-0302h) saves the protected-mode
  context, points the CPU at the real-mode code with a return address in
  the BIOS segment, and lets the run loop go on -- so the timer, keyboard
  and Sound Blaster keep interrupting a long DOS call. The BOP at the
  return address pops the frame. Coming up (a hardware interrupt with a
  protected-mode handler, a real-mode callback) is the same the other
  way, on a 16 KiB locked stack; frames nest as deep as the program's
  calls. The real-mode stack for a switch down is below the latest
  real-mode context a frame holds, else the host's own (1687h's SI asks
  the client for 4 KiB of it).
- **The host's entry points are BOPs in both modes.** cpu16 runs a BOP
  in protected mode only from `bop_cs`, a code selector over the BIOS
  segment: protected mode's default vectors (a stub each), the
  exceptions' defaults, the return addresses, the raw switches.
  Elsewhere C4 C4 is still #UD.
- **Interrupts.** INT n in protected mode goes to the program's handler
  (0205h) or the host's default, which answers INT 31h and 2Fh's 1686h
  and reflects anything else to real mode's vector -- the frame pushed
  either way, as a handler chaining to the default expects. A hardware
  interrupt goes to a protected-mode handler in either mode, else real
  mode's vector. INT 1Ch, 23h and 24h, which real mode itself raises
  (the BIOS's timer calls 1Ch), are routed up when hooked, and a handler
  chaining down reaches the vector as it was before the route -- not the
  route again, which looped. A routed 23h or 24h answers in its
  registers and flags, as a reflected call does, and INT 23h's default,
  reached by a handler chaining on, ends the program as DOS's does.
- **INT 31h**: descriptors (0000h-000Ch, from `dpmi16.c`, with 0002h's
  one selector a segment), DOS memory (0100h-0102h, a selector each 64
  KiB), real- and protected-mode vectors, exception handlers for 00h,
  06h, 0Bh (since RTM), 0Ch and 0Dh (the faults the interpreter raises; DPMI 0.9's frame
  on the locked stack, the handler's RETF resuming where the frame
  says), 0300h-0306h (simulated interrupts, far and IRET calls with
  stack words copied, 32 callbacks, raw switches, no state to save),
  0400h, linear memory (0500h-0503h, the arena's, freed at the end),
  locking and the page size, 0800h for the first megabyte and the HMA
  (linear is physical there), 0900h-0902h on the FLAGS the INT 31h will
  restore. `--trace` logs every call, and every DOS and BIOS call too.
- **What the CPU and DOS needed.** Real mode keeps IOPL and NT in FLAGS,
  as a 386's does: DOS/4GW tells a 286 by those bits and refuses one.
  The user vectors 60h-67h and F1h-FFh are null, as DOS leaves them:
  DOS/4GW looks for a free vector as two equal ones, and with a stub
  each it searched forever. An INT through a null vector stops the
  program by name rather than running the vector table as code. An LE or LX executable is DOS's to run (its
  MZ stub starts the extender), and INT 21h FFh -- where extenders ask
  if they are resident -- answers AL 00h. dpmi16.c's ES:EDI is 32 bits
  for a 32-bit client though the call comes through the host's 16-bit
  stub: cut to 16, DOOM read its free memory as 0.
- **XMS 3.0** (`xms16.c`): blocks from the linear arena (a locked one's
  address is where it is, as 0501h's), moves to and from real-mode
  memory, locks, resizes, the 32-bit 88h-8Fh; A20 always on, the HMA
  the first asker's, no UMBs.
- **The JIT** (the `jit` setting and `--no-jit` as for Win386)
  translates the client's protected-mode code -- 32-bit flat code, and
  since 2026-12-04 16-bit code too (`docs/design/w16-jit-design.md`,
  stage 3) -- and since stage 6 (2026-12-06) real mode's, starting with
  the program rather than at the switch. While a planar mode is set, a
  translated access checks the VGA window and leaves the block for the
  interpreter, whose rd/wr go through the latches; opening or closing
  the window flushes the translations (`cpu16_set_mmio()`). DOOM runs
  94% of its instructions translated, eight times the interpreter's
  speed.
- **Speed** (`--cycles auto|max|N`): auto runs real mode at 3000
  instructions an emulated millisecond and a DPMI program as fast as the
  host goes; max does that always; N fixes it. The host check, with no
  wall clock, runs max at 100000. **Running as fast as the machine goes**
  (`dosapp16.c`'s `max_pace()`, reworked 2026-12-04): the count is set so
  the machine's milliseconds -- running, the picture, the sound -- take
  90% of real ones ON AVERAGE OVER 32 OF THEM, up by an eighth at most
  a window (the raise scaled by the share not spent on the bus) and
  down by half at most, a window that ended 20 ms late and further
  behind than it began cut by a quarter at least; a wait for the 3D
  card passes its own emulated time, counted halted, and is left out
  (`docs/decisions/gui-w16.md`). It had scaled toward each millisecond's own pace, a quarter
  of the way each time, and a game's milliseconds differ by far more
  than their count does -- Tyrian's wait loop runs translated at full
  speed, its frames go through far calls and interrupts the interpreter
  takes -- so the count climbed on the cheap ones and the dear ones
  overran: emulated time fell to 55% of real time on the ASUS, the music
  dragging, the JIT or not. Over a window it keeps real time in the demo,
  the interpreter alone included.
- **Tests**: `tools/w16/dos/dpmitest.asm` in `dos16_hostcheck.py` -- the
  386's FLAGS, free vectors, XMS's copy and lock, the switch, a
  descriptor, reflection and its results, 0300h, IRQ 0 in protected
  mode, INT 1Ch routed up and chained down, IRQ 0 coming up while a
  0301h call waits in real mode, a callback, a divide error caught and
  stepped over, DOS and linear memory, the interrupt flag, the raw
  switches -- with a positive control each; `cpu16_hostcheck.py`'s
  translated loop through open and closed device windows; and,
  local only, Open Watcom's DOS/4GW twice from a batch file and DOOM: a
  new game from the keyboard, the JIT's picture against the
  interpreter's byte for byte, its quit to ENDOOM.
- **Not built**: VCPI (an extender that switches the CPU itself runs
  under HIMEM alone since 2026-12-07: "The program's own protected mode
  as built" below); EMS; DPMI 1.0's functions; a physical mapping past the
  first megabyte (a VESA linear frame buffer); several DPMI programs at
  once; 000Dh's specific descriptors.

## Borland's RTM as built (2026-12-04): 16-bit protected-mode programs

Picked 2026-12-04, over stage 6, the raw-switch extenders and an ASUS
pass: make Tyrian 2.1 run (the authors' freeware release, kept local
like DOOM). Its `TYRIAN.EXE` is a 4 KB launcher for `FILE0001.EXE`, a
Borland Pascal 7 protected-mode program: an NE file whose stub loads
Borland's RTM (`RTM.EXE`, with `DPMI16BI.OVL` as its own DPMI host for a
machine with none). RTM takes ours, as a 16-bit client.

- **What real systems do.** Windows 3.x's DPMI host offers the "MS-DOS"
  extension (INT 2Fh 168Ah) and with it INT 21h from protected mode,
  each buffer copied through a real-mode transfer buffer; dosemu2's
  translator and HDPMI do the same. RTM refuses a host without it ("no
  DOS extensions in the DPMI server") unless Windows' enhanced mode
  answers 1600h. We offer the extension but translate in the host's DOS
  (`docs/decisions/gui-w16.md`, "A 16-bit DPMI program's DOS calls...").
- **DOS from protected mode** (`dosdpmi16.c`'s `pm_int21()`, 16-bit
  clients only): INT 21h runs in the host as it is, since `cpu16_ptr()`
  reads a selector as readily as a segment; vectors, memory, the PSP,
  2Fh's DTA set in real mode, and the segments 34h, 52h, 5D06h and 63h
  answer are translated; 00h, 31h and 4Ch go down to real mode; EXEC,
  26h and 55h are refused. The extension's entry point answers no
  function (Windows' 0100h, the LDT's own selector, is not offered).
  DOS gained 5D06h (the swappable data area: its critical-error and
  InDOS flags) and 5D0Ah, which RTM asks for.
- **The DTA in either mode** (`dosfs16.c`): a find or an FCB call run in
  protected mode writes the DTA DOS set in real mode through its linear
  address, and the other way round; an EXEC from 0300h saves a protected-
  mode DTA as the real-mode segment:offset it is. 49h and 4Ah take any
  selector of a paragraph (the PSP's, the environment's), as DOSX did.
  Ctrl+Break seen at a console call goes down to real mode for INT 23h;
  at a call with a pointer it waits for the next.
- **Segments on demand**: a descriptor 000Ch or 0009h marks not present
  is kept (`cpu16.h`'s `D_ABSENT`), loading it into a segment register
  or CS is #NP (exception 0Bh) with the selector as the error code, and
  the frame's SP is the one the instruction found, so the far CALL or
  RETF that touched it runs again once RTM's handler has loaded the
  segment and marked it present.
- **A resident client**: RTM ends with 31h from protected mode and stays
  to load the program through INT 2Fh, switching itself up with 0306h.
  Its selectors, memory and vectors stay; freeing its PSP's block (49h)
  ends it, and until then a second client is refused.
- **REP is one step a repetition**, as DOSBox counts cycles: counted as
  one, Tyrian's frame copy made it run fifty times slower than real time.
- **Speed**: measured on the ASUS 2026-12-04, the demo did not keep
  pace -- the emulated clock at 55% of real time, the music dragging --
  for the pacing's sake more than the interpreter's (stage 4's "Speed").
  With the windowed pacing it keeps real time, and the JIT, translating
  its 16-bit code since the same day, runs ~340,000 instructions an
  emulated millisecond in it against the interpreter's ~30,000. It polls
  the keyboard (INT 21h 0Bh) and the mouse (INT 33h 03h) ~300 times an
  emulated millisecond while it waits: INT 33h's calls without a pointer
  are answered in protected mode while nothing hooked real mode's
  vector (`pm_mouse()`), where each was two mode switches.
- **Tyrian 2000** syncs IRQ 0 to the vertical retrace: once a frame it
  masks IRQ 0, waits for a retrace to start, reloads counter 0 in mode 3
  with 4300h -- a little longer than a 70 Hz frame, so the count never
  runs out -- and unmasks it for a few instructions. Its only IRQ 0 is the
  8254's: the control word sets OUT high, and OUT was low, the period's
  second half (DOSBox raises IRQ 0 there too). Taking it needs the
  interrupt the moment the unmask makes it deliverable, so a port write
  that does (an unmask, an EOI, an edge) ends the CPU's slice after its
  instruction (`cpu16`'s `cut`; DOSBox ends its slice the same way). Without
  either, the game stayed on its logo for ever. `tools/w16/dos/synctest.asm`
  is the same pattern in the repo.
- **An NE marked for OS/2 is DOS's** (`mz_is_dos()`): Borland Pascal's
  and C++'s 16-bit DPMI programs are NE files with target OS 1, their MZ
  stub starting RTM -- Tyrian's `SETUP.EXE`, `SHIPEDIT.EXE` and
  `FILE0001.EXE`. Taken for Windows programs they went to the Windows
  loader when opened by themselves, and Retro Launcher listed their
  folder under Windows 3.x with the game's own DOS launcher hidden as a
  helper. Windows' NE files say 2 (0 before 3.0). `tools/w16/dos/necheck.asm`
  is such a file in the repo.
- **A PE whose stub is a program is DOS's** (2026-12-07, picked):
  Comanche's Windows 95 update makes `COMANCHE.EXE` a PE whose 2 KB stub
  starts `C1.EXE` under DOS. MS-DOS runs any PE's stub; w16 runs only a
  stub of a real program's size (512 bytes or more, `MZ_REAL_STUB`,
  measured to the PE header -- MSVC's MZ header claims 1104) with
  no "cannot be run in DOS mode" / "run under Win32" / "requires
  Microsoft Windows" in it, and leaves a linker's stub refused -- so a
  Windows 95 program in a game folder (Warcraft II's editors) is never a
  DOS tile that only prints that line. `pestub.asm`, `pestd.asm` (a
  short stub whose header claims more) and `pestmsg.asm` (a linker's
  message).
- **Tests**: `tools/w16/dos/pmdos.asm` in `dos16_hostcheck.py` -- the copy
  of itself that goes resident, the second client refused and then
  allowed, the extension, the PSP, both DTAs, a file made, found, read
  into a 48h block, 25h/35h, 34h and 5D06h, and #NP on a data load, a
  far CALL and a RETF -- with a positive control each; LAR and LSL
  answer for a not-present selector (P clear), as a 386 does; and, local only,
  Tyrian: RTM loading it, and its demo drawn 16 s in; Tyrian 2000 past
  its logo to its demo, 30 s in.
- **Not built**: INT 10h's calls and INT 33h's pointer calls and EXEC
  from protected mode; translation for 32-bit clients; Windows' LDT
  alias.

## The memory manager as built (2026-12-06): DOS/32A and PMODE/W

Picked 2026-12-06, over Duke 3D's frame rate, stage 6 and the x87 parks:
the extenders that switch the CPU themselves on a bare machine, through
real mode that looks like EMM386's V86 mode -- a per-program setting, the
panel's Expanded memory row becoming **Memory manager** (mockup M2).

- **What real systems do.** DOS/32A and PMODE/W switch the CPU
  themselves when the machine is in real mode (raw, or through XMS); in
  V86 mode, which EMM386 and Windows put DOS in, they cannot, and take
  VCPI or DPMI instead. NTVDM ran DOS in V86 mode with a DPMI host and no
  VCPI, so both ran on its DPMI host; DOSBox emulates the 386's own
  switch. We follow NTVDM: our DPMI host is already there, and cpu16 has
  no GDT or CR0 to switch (stage 4's decision).
- **How they tell.** Found by running both under `dos16_check`'s
  `--trace` and an instruction trace: DOS/32A clears IOPL with POPF and
  reads it back (it stays 3 in V86 mode); PMODE/W, having found DPMI,
  reads CR0 with `MOV EAX,CR0`, which EMM386 answers for V86 code and w16
  stopped on. On the reference VM, MS-DOS 6.22 with `EMM386.EXE RAM`
  gives SMSW 0011, IOPL 3 through POPF and CR0 00000011; with HIMEM
  alone 0010, IOPL clearable and 00000010. `cpu16`'s `v86` gives
  exactly those (`cpu16_real_flags()` for every write of real mode's
  FLAGS -- POPF, IRET, a program's start, the DPMI host's real-mode
  calls). VCPI still answers "not supported".
- **PSP:2 stays through 4Ah.** DOS/32A shrinks its block and then reads
  PSP:2 for the top of memory; w16 rewrote PSP:2 on every 4Ah of the
  program's own block, so DOS/32A saw only its shrunk block and stopped,
  "not enough DOS memory". MS-DOS 6.22 keeps it (9FC0 before and after
  a shrink, on the reference VM), and now so does w16.
- **The setting** (`dos_manager`, `dosmach16.c`): `emm386` -- EMS at INT
  67h and V86 mode, the default; `noems` -- V86 mode without EMS
  (EMM386's NOEMS); `himem` -- real mode, no EMS, as with HIMEM.SYS
  alone. It replaces `dos_ems`, which said only whether EMS was there,
  because loading EMM386 is what put a real machine in V86 mode: one
  row, as a CONFIG.SYS decided both. Under `himem` DOS/32A switches by
  itself -- it stopped at its LGDT until the program's own protected mode
  was built (below); under `emm386` and `noems` a program's LGDT or MOV
  CR0 stops it, saying to set the memory manager to HIMEM only. `himem`
  is for programs that refuse V86 mode ("remove EMM386"). PMODE/W runs under all three: it reads CR0 in real mode
  too, as a 386 allows, then takes the DPMI host it found.
- **Tests**: `tools/w16/dos/v86test.asm` under each manager in
  `dos16_hostcheck.py` -- PSP:2 kept, SMSW, IOPL and CR0 against the
  reference VM's numbers, LGDT's stop (now under EMM386) -- red with POPF
  clearing V86's IOPL, CR0 unreadable, 4Ah moving PSP:2, or HIMEM being
  V86 too; and, local only, Open Watcom's DOS/32A and PMODE/W running a
  C program's 4 MB malloc, DOS/32A under HIMEM stopping at its LGDT (since
  2026-12-07 both run there by their own switch), and
  DOOM rebound to each by DOS/32A's SB.EXE and PMWBIND.EXE -- both run as
  DOS programs here -- playing a new game. Heretic and Duke 3D rebound
  the same way played their demos by hand.
- **Not built**: VCPI. The raw switch itself was built 2026-12-07 in
  DOSBox's shape, descriptor tables in guest memory (below).

## Stage 6 as built (2026-12-06): real-mode code translated

Picked 2026-12-06 over a second game sweep, the DPMI gaps and the JIT's
leftovers: the JIT translates real mode, segment loads and far transfers
inline, at every speed (QEMU's shape; DOSBox's `core=auto` interprets real
mode, rejected). What was built and measured is
`docs/design/w16-jit-design.md`'s "Stage 6"; for DOS itself:

- **The JIT starts with the program** (`dos16_run_ms()`), so a program
  that never switches to protected mode has one; `--no-jit` and the `jit`
  setting still turn it off.
- **A program's image loaded over translated code drops it** (`dos16.c`,
  EXEC and the overlay load): the next program often loads at the same
  paragraph, and its PSP's INT 20h is code too.
- **A translated run is the interpreter's, instruction for instruction**,
  so the speed list's 486DX2, Pentium and As fast as it goes reach real-mode
  programs at last: Keen 4 at the Pentium setting runs at 11.5 times the
  interpreter's speed on the dev host, Monkey Island 8.7, Second Reality
  6.7, Wolfenstein 3-D 6. On the ASUS, Monkey Island at the Pentium
  setting kept 33% of real time interpreted and keeps all of it
  translated, using under a quarter of the machine.
- **A hardware interrupt reflected down to real mode gives the code it
  stopped its own FLAGS back** (`dosdpmi16.c`'s `rm_return()`): it had
  returned real mode's arithmetic flags, as a software INT answers, and a
  handler chaining to the host's default had its CF land in the
  interrupted code. `dpmitest`'s "irq flags" step.

## The program's own protected mode as built (2026-12-07): unreal mode and the raw switch

Picked 2026-12-07 over VCPI alone, Duke 3D's JIT leftovers and a second
game sweep, and wider than the recommended "unreal only": the program's
own protected mode in full -- its GDT, LDT and IDT, 32-bit code,
exceptions and interrupts through its IDT -- so Ultima VII's unreal mode
and the extenders' raw switch both run under the `himem` memory manager.

- **What real systems do.** Unreal mode is a 386 behaviour: a real-mode
  segment load writes only the base of the register's hidden descriptor,
  so a 4 GiB limit loaded in protected mode survives PE being cleared.
  Origin's Voodoo memory manager (Ultima VII) and Comanche run in it, and
  refuse EMM386, since V86 mode cannot set PE; NTVDM, all V86, never ran
  them. DOSBox runs them because its CPU is a whole 386 reading the
  program's tables. We follow DOSBox in shape, at one privilege level.
- **A third CPU mode, `gpm`** (`cpu16.h`): `real` 0, the program's
  selectors read from ITS tables in its memory, never w16's `desc`. Each
  segment load reads the 8 bytes into the register's hidden descriptor
  (`rm[s]`) AT THE LOAD, and a mode switch makes every register's
  descriptor current first and then keeps it -- a lazy fill would read a
  paragraph as a selector after `mov es,bx` / clear PE, unreal mode's very
  sequence. Real mode's loads now keep the limit too (`rm_fill()`);
  `cpu16_set_real()` (the DPMI host's switches) puts FFFFh back.
- **CPL 0 only** (until 2026-12-12: rings, call gates and V86 mode are
  now emulated, below, "Windows 3.11's own enhanced mode"). A call or
  task gate, IRET with NT, an IRET into V86 mode and paging (CR0.PG)
  stopped the program with a named reason (`FAULT_W16`, never delivered
  as an exception); a task switch still does (paging since stage 2,
  below, "Stage 2 as built").
- **Expand-down segments** (2026-12-07, Comanche's NovaLogic extender
  makes its stack one through DPMI's 0009h): `CPU16_DF_DOWN` on a linear
  descriptor, from the program's own tables or DPMI's 0009h/000Ch, and
  the full 386 check -- valid offsets ABOVE the limit, to FFFFh or with
  the B bit FFFFFFFFh (`cpu16_fits()`), the interpreter, the string
  runs, the DOS calls' buffers and 32-bit translated code alike;
  16-bit translated code leaves such an access to the interpreter.
  000Bh and LAR report the E bit. A real-mode load drops it, as it drops
  the D bit.
  Every program met so far runs everything at ring 0. CR2, CR3 and the
  debug registers are stored and read back; LTR marks its TSS busy and
  does nothing else.
- **Exceptions and interrupts** (`cpu16_gpm_exception()`,
  `cpu16_irq_gpm()`): #DE, #UD, #NP, #SS and #GP restart their instruction
  through the program's IDT with the 386's error code; a vector with no
  gate is #GP naming the IDT entry, and a fault the IDT cannot take ends
  the program where a 386 would shut down. IRQs reach its IDT from
  `pc16.c`'s loop; HLT idles as in real mode.
- **INT 0Dh in real mode, if hooked.** A real-mode #GP (a limit overrun)
  is INT 0Dh as on a 386 when the program has pointed that vector away
  from the BIOS's IRQ 5 stub -- unreal mode's managers make the 4 GiB
  limits again there and return to the access; unhooked, the stub's IRET
  would retry it for ever, so the program stops on the fault as before.
  An undefined opcode is INT 6 the same way (WIN.COM's XBTS).
- **The JIT** translates the program's own protected mode as it does
  w16's (2026-12-07, `docs/design/w16-jit-design.md`, "The program's own
  protected mode"): blocks keyed on selectors and `desc_gen`, which a
  load that changes a hidden descriptor bumps. Real mode is translated with each register's kept limit
  COMPILED IN to inline loads (64 KiB, the arena's rest, or none
  translated for a limit between); `jit16_real_limits()` drops the blocks
  only when leaving protected mode changed a limit, so an extender's
  switch on every DOS call costs no flush.
- **Speed's auto** goes to "as fast as it goes" once a program has set PE
  itself (`pe_ever`), as for a DPMI client.
- **Ultima VII** (eXoDOS's copy, local only in `saunaos-other/ultima7`)
  then needed DOS, not the CPU: INT 21h 3Ah removed nothing (it unlinked
  the folder), so a new game never rebuilt GAMEDAT; a find resumed by
  position, so deleting each file it found skipped every other one (it
  now resumes after the name it last gave); `U7IFIX*.` matched nothing
  (patterns with a dot match name and extension apart, as DOS's FCB
  fields do); `LINKDEP1.` is `LINKDEP1`; 2Eh/54h, the verify flag; XMS
  04h answers done, A20 staying on; and 36h's 32 KiB clusters were 8000h,
  negative to a signed multiply. From the intro through character
  creation into Trinsic, with its music, headless at 9 times real
  time on the dev host. DOOM bound to DOS/32A runs its demo under
  HIMEM alone at 6.4 times real time on the dev host (0.71 interpreted).
- **Tests**: `tools/w16/dos/unreal.asm`, `rawpm.asm` and `gpmjit.asm` in
  `dos16_hostcheck.py`, translated and interpreted, with a positive
  control each for the kept limit, the flush, the compiled reach, INT
  0Dh, the IDT's IRQ, the error code, the 286 frame, IF and the LDT,
  and for the translated mode a moved DS entry (32- and 16-bit), a moved
  code entry, PUSHFD's IOPL, single-step traps and a trap after a called-out
  MOV SS;
  `filetest` for the DOS calls; v86test's LGDT taken under HIMEM and
  refused under EMM386; Open Watcom's DOS/32A and PMODE/W under HIMEM
  alone (local only). `tools/tests/manual/dos_ref.py` runs them on the
  reference VM: it agrees but for unreal's INT 0Dh step, where QEMU's
  TCG checks no segment limit and raises no #GP.
- **Not built**: VCPI; privilege levels, gates and paging; translated
  segment loads and far transfers in the program's own protected mode.

## The Run with HIMEM only offer as built (2026-12-07)

Picked 2026-12-07: DETECT AND OFFER. A program that refuses EMM386
(Ultima VII, Serpent Isle, Comanche) quit with its own message under the
default memory manager, and the window said only "Ended, exit code 0".

- **What real systems do.** Windows' Program Compatibility Assistant
  watches a program fail in a known way and, after it exits, offers to
  run it again with the setting that helps; nothing changes unless the
  person says so. KDE puts such an offer in a KMessageWidget strip inside
  the window. NTVDM and DOSBox offer nothing. We follow the Assistant's
  shape in KDE's strip (`uui_infobar`); `docs/decisions/gui-w16.md` has
  the options turned down.
- **The signals** (`dos16_refused_emm()`): a process opens EMMXXXX0
  (INT 21h 3D00h), never calls INT 67h itself, and that same process ends
  normally (4Ch, not Ctrl+C) within `DOS16_REFUSE_MS` (5 emulated seconds)
  of its first open, whatever its exit code; or the program's LGDT, LIDT or
  MOV to CR0 was stopped under V86
  mode (cpu16's `pe_refused`), which also covers `noems`, where there is
  no EMMXXXX0 to open. It is judged by the PROCESS (its PSP, in
  `dos16_terminate()`), not the run: Ultima VII's `ULTIMA7.COM` ends 0
  after its `MAINMENU.EXE` quits 1. Reading CR0 or SMSW is no signal:
  PMODE/W reads CR0 and then runs on the DPMI host under every manager.
  Under `himem` neither can happen. **Windows' start-up broadcast**
  (INT 2Fh 1605h) for STANDARD mode (DX bit 0) sent in our EMM386's V86
  mode is a look too, of its own why: standard mode wants VCPI, which we
  lack. Enhanced mode's is answered since 2026-12-14 ("Windows 3.11's DOS
  prompt as built", below); before, WIN386.EXE printed "Cannot run Windows
  while the currently installed protected-mode software is running" and
  quit 255. `dos16_refused_emm()` answers the why (`DOS16_REFUSED_EMM`,
  `_PE`, `_WIN`).
- **The strip** (`dosapp16.c`): over the last screen's bottom two text
  rows while the program is ended, so the window keeps its size -- "It
  looked for EMM386 and quit. It may need HIMEM only." (for the LGDT
  stop, "It switches the processor itself and needs HIMEM only."), **Run
  with HIMEM only**, a **?** that opens "About HIMEM only" in plain words
  (a `uui_msgbox` with the same action) and an **x** that hides it until
  the next end. The action saves the program's `dos_manager=himem`
  through hlpbroker (the sandbox keeps w16 from its settings: a `HIMEM`
  line, since 2026-12-07 `SET dos_manager himem`) and runs it again at once; the bar then says "Running · HIMEM
  only from now on". `uui_infobar` gained the close and help buttons
  (`closable`, `help`; clicks 3 and 4) for it. Windows' refusal -- standard
  mode's since 2026-12-14, enhanced mode's broadcast being answered --
  reads "Windows' standard mode needs HIMEM only." (it wants VCPI, which
  our EMM386 lacks)
- **At a DOS prompt** (2026-12-13, picked over a restart that waits for
  you to type, and a message alone): the machine runs on after a
  refusal, so the thread hands each one over as it comes
  (`d->refusals`), with DOSKEY's newest line then (`d->refused_line`: the
  one typed, `WIN` or `WIN311` for a batch). The strip shows over the
  running prompt until the next line is typed (`d->typed`). Its action
  starts a new prompt under HIMEM only for this window -- not kept for
  later prompts, the bar saying "HIMEM only in this window" -- with
  MOUNT's drives and every drive's current folder as they were
  (`w16_dos_restart()`), and types the line again: `dos16_boot_shell()`'s
  prompt takes a first line, run as COMMAND /K would but shown after the
  prompt as if typed and kept in the history -- through the shell, not
  the keyboard, so no layout can change a `\`. A reboot after editing
  CONFIG.SYS, done for you.
- **The record**: the last-run file's `refused emm386` line
  (`dos16_last_lines()`), which Retro Launcher's panel shows under "What
  it used at its last run" as "Looked for EMM386 and quit -- may need
  HIMEM only" in the warning colour; the tile is unchanged.
- **Sample**: `noemm.com` (`samples/dos/noemm.asm`), which refuses as
  Ultima VII does and runs under HIMEM only; `noemm w` refuses as WIN386
  does, by the broadcast.
- **Tests**: `tools/w16/dos/emmref.asm` in `dos16_hostcheck.py` --
  offered for the refusal, a wrapper's child (the run ends 0) and the
  LGDT stop; not for a program that uses EMS, one that quits after 6
  seconds, or under NOEMS and HIMEM only; a positive control each for the
  open noted, INT 67h, the time window, the process and the LGDT stop.
  `emmref B` sends Windows' broadcast: refused under EMM386, not under
  HIMEM only, and at a prompt (`dos16_check run FOLDER "EMMREF B"`, the
  first line) its line kept for the offer; a positive control for the
  broadcast's look, the line kept and the first line shown. Locally,
  `wfw_real()` runs the real WIN under EMM386 and reads the refusal.
  `dos16_window_test.py`'s step 14 drives the strip in the window, and
  `himem_prompt` the prompt's: away at the next line, the new prompt's
  screen dot for dot, MOUNT's D: still there.
- **Not built**: Retro Launcher marking the tile (mockup L2, turned down
  for now); a hover state for the strip's ? and x.
