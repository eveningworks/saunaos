#!/usr/bin/env python3
"""Check w16's DOS machine headless: real mode, the MZ loader, DOS's calls and the text screen.

WHAT IS UNDER TEST. The DOS half of userland/utils/w16/ (docs/design/dos-design.md,
stage 0): cpu16.c in REAL MODE (segments as paragraphs, the vector table, the
BOP host call), mz.c (the MZ header and .COM images), dos16.c (the MCB chain,
the PSP, the loader, INT 21h), bios16.c (the vectors' stubs, the teletype) and
vga16.c (the text screen as pixels), compiled with the host gcc beside
tools/w16/dos16_check.c, under AddressSanitizer and UBSan.

What it asserts:

  - REAL MODE's unit cases (dos16_check real): a segment is a paragraph, a word
    at offset FFFFh faults rather than wrapping, far transfers, INT through the
    vector table with IF cleared and IRET restoring it, a hooked vector chaining
    on, the BOP, LDS, SP wrapping in its segment, A20 reaching the HMA, a
    divide error through the program's own INT 0, SMSW with PE clear, a time
    slice that ends without a fault -- and protected mode's C4 C4 still
    undefined, never a BOP
  - THE 3D CARD'S DRAWING, pixel by pixel (dos16_check voodoo, tools/w16/voodoo_cases.c):
    voodoo16_raster.c and voodoo16_tmu.c driven by their registers with no DOS machine --
    a triangle's pixels by the pixel-centre rule in either vertex order, the clip rectangle,
    Gouraud and the SST-1's colour wrap, the float registers, depth LESS and its counter,
    alpha blending, the 4x4 dither, fog by alpha and by the table, chroma key, and the TMU:
    point sampling, wrap, bilinear, perspective, the mipmap a gradient picks, the combine,
    the palette, NCC and the TMU's configuration texel; an LFB pixel through the pipeline;
    each compiled mode's span (voodoo16_modes.h) against the generic one on random triangles;
    the report of the modes with none (voodoo16_write_missed())
  - the PARSER: `mz` prints each sample's header as an independent Python
    reading of the same bytes says it should
  - the PROGRAMS, run to their end with the screen read back as text:
    userland/utils/w16/samples/dos/hello.asm (.COM: INT 21h 09h, 30h, 40h, 02h,
    INT 10h's teletype), helloexe.asm (MZ: two relocations -- a data segment
    and a far call -- a stack only minalloc provides, the command tail from the
    PSP, errorlevel 7), tools/w16/dos/memtest.asm (shrink, an oversized ask
    failing with CF and BX, allocate, free, set, get and call a vector, the
    list of lists between IO.SYS's 0070h and the first MCB, as MEM reads it;
    58h's first, best and last fit, as MS-DOS 4.0's ALLOC.ASM places them),
    tools/w16/dos/dosint.asm (the DOS internals Windows 3.11's WIN386 reads: a call
    past 6Ch answering AL=00h, 5F02h refused, DOSMGR's INT 2Fh 1607h callouts, the
    list of lists at 26h, the SFT's two blocks with an entry per open of CON, the
    FCBs' empty block VSHARE walks as Windows exits, the CDS following a CHDIR, the 8042's 20h, 60h and AAh, and loadhi.asm, maxalloc 0,
    loaded at the top of its block), tools/w16/dos/emmwin.asm (our EMM386's answer
    to Windows' start-up broadcast: the switch out of V86 mode and back, EMS
    parked meanwhile, EMMXXXX0's IOCTL and Global EMM Import), dosvm.asm (the
    swappable data area holding the PSP, DTA and drive, and a swap written into
    it taken, as DOSMGR's per virtual machine; COMSPEC's Z:\\COMMAND.COM read
    as a file), a
    program calling a function w16 lacks, which must STOP naming it, and one
    dividing by zero with INT 0 unhooked, which must stop at its DIV
  - INT 24h as MS-DOS 4.0's HardErr raised it (tools/w16/dos/crit.asm, D: a CD
    drive with no disc): AH, AL, DI and the caller's registers at SS:SP; Retry
    runs the call again, Ignore not allowed is Fail, Fail answers the call's
    mapped error (05h an open, 12h a find) and 59h 83, Abort ends a child as
    a critical error (4Dh's 0200h); unhooked, COMMAND.COM's question on the
    console, its R, F and A taken
  - CTRL-C as MS-DOS 4.0's CTRLC.ASM has it (tools/w16/dos/ctrlc.asm): an INT
    23h handler's IRET runs the call again with its registers, CLC; RETF drops
    the flags word left and runs it again, STC; RETF ends the program as Ctrl-C
    (4Dh's 0100h) -- and a program starts with AX = BX the FCBs' drive
    validity (EXEC.ASM), the first program and an EXEC'd child alike
  - a CD-ROM drive takes no writes (tools/w16/dos/cdro.asm, D: MSCDEX's drive
    over a writable folder): 3Dh to write, 3Ch, 5Bh, 6Ch, 41h, 56h, 39h, 3Ah
    and 4301h answer 05h, the FCBs' 16h, 13h and 17h FFh, a read-only open
    still reads, C: still takes a file, and the folder is as it was
  - INT 27h as MS-DOS 4.0's Stay_resident (tools/w16/dos/tsr27.asm): a child
    ends resident (4Dh's 0300h), its block owned by it and DX's bytes rounded
    UP to paragraphs, its hooked INT 60h still answering
  - TRANSLATED CODE STAYS IN ITS BLOCK (jit16_x86.c): tools/w16/dos/devloop.asm, Mode X's planar window
    stored to and loaded from in hot loops -- the same sum interpreted, and translated each access
    called out from inside the block (window_callout()) -- and gpmjit.asm's 32-bit loop, whose CLI and
    STI in the program's own protected mode a block does itself, called out not once
  - THE PICTURE A MONITOR SHOWED (pc16.c's dos16_want_picture()): tools/w16/dos/midframe.asm erases a box
    200 lines into each frame and draws it 64 lines later, Dangerous Dave's sprite's way; --every's
    pictures, taken at the retrace as the window's are, never lack it
  - REDUCE FLICKER (dos16.c's dos16_steady()): samples/dos/blinkbox.asm's box, gone for 2 retraces of
    every 6, is in every picture with it on; Auto finds that program out and leaves alone a busy picture
    with the same blink in it, any blink while the mouse moves (a drawn pointer's own signature) and a slow blink, which still shows with it on; and a line changing at every retrace goes on changing
  - TEXT AT A000 (vgacard16.c's is_text_at_a000()): tools/w16/dos/oddeven.asm, mode 3's cells read
    through odd/even's view at A000 with 07h and 06h in the graphics controller's register 6, as
    WIN386's VDD saves a DOS window's text, and one written there found at B800
  - INT 21h 5Ah as MS-DOS 4.0's $CreateTempFile (tools/w16/dos/tmpfile.asm): a
    '\' added unless the folder ends in one, 8 uppercase hex digits, a handle
    whose name opens; a name taken tries the next, a volume label refused
  - the SCREEN's pixels against the font itself (vgafont16.c, read here): a
    glyph in its colours, the ninth dot repeated for C4h and blank for B3h, a
    blinking character gone in the off phase, the cursor's scan lines
  - the PROMPT's polish (command16.c, conline16.c, kbd16.c, dosfs16.c): DOSKEY's
    keys and history, DOS's template keys in COPY CON, KEYB with a made Finnish
    table (dead keys, AltGr, Caps), DIR's /O /A /S /P and DIRCMD, a second drive's
    own folder, INT 2Eh's line run by the first shell (tools/w16/dos/int2e.asm),
    GOTO and IF as MS-DOS 4.0's TBATCH2.ASM (tools/w16/dos/rules.bat: a label's
    delimiters, :END no :ENDING, ERRORLEVEL a byte, NOT NOT, a==b's case, IF
    EXIST on a folder false and on its NUL true, a missing label), a find's
    patterns (tools/w16/dos/findpat.asm: "*" no extension, a device in any
    folder there is, 03h for a folder that is not),
    Ctrl+Break in a batch, and Alt with keypad digits (132 is 84h; 321 wraps)
  - the VGA (vgacard16.c, stage 2): tools/w16/dos/gfxtest.asm a mode a run --
    13h, 12h planar, mode X, CGA mode 4, 40-column text -- each checking the
    card's data paths itself (the latches, write and read modes, the map mask,
    the DAC's ports, the BIOS's pixels), then `run --probe` reading its picture
    pixel by pixel against the VGA's documented default colours and the BIOS
    font's glyph bytes read here. `run --ppm FILE` writes a graphics picture
    out, to look at.
  - FCBs (fcb16.c) and their neighbours: tools/w16/dos/fcbtest.asm parses names with
    29h, writes and reads a file record by record, at random and in blocks (read
    back through a handle), reopens a copied FCB, finds with normal and extended
    FCBs, renames and deletes by wildcard, and asks TRUENAME, 59h after a find,
    69h and 26h; a handle find's name comes back in capitals
  - DEVICE DRIVERS (dos16.c's dos16_device_load(), command16.c): tools/w16/dos/devtest.asm, a
    character driver, from a CONFIG.SYS's DEVICE= under the himem manager -- its INIT given its
    command line, upper memory an empty bus while INIT write-tests it and RAM again after, its header
    found in the chain by tools/w16/dos/devchain.asm -- and by DEVLOAD at the prompt, a missing one
    named, one whose INIT's output is redirected; tools/w16/dos/bmove.asm, INT 15h 87h's block move
    into an XMS block read back through XMS's own move, and one past memory refused
  - WINDOWS 3.11'S ENHANCED MODE, when the reference VM's disk is here (local only): its C:\\WINDOWS run by
    plain WIN through WIN386 to Program Manager, its picture checked, then its icon double-clicked open
    by MOUSE.DRV's PS/2 mouse, and 300 quick moves landing its arrow where they add up to
  - THE REAL EMM386 (WfW 3.11's), when ~/CodingProjects/saunaos-other's copy is here (local only):
    from CONFIG.SYS under himem, V86 mode as the reference VM read it, emstest through its EMS, and
    Commander Keen 4 played into its world map under it
  - MS-DOS 6.22's OWN TOOLS, when ~/CodingProjects/saunaos-other's reference VM
    is here (local only; skipped with a line otherwise): TREE /F /A draws the
    folder, DEBUG loads, edits and writes a file, EXPAND turns CALC.EX_ into the
    reference's CALC.EXE byte for byte, QBasic's File Open lists and opens a
    .BAS file, and EDIT's File menu opens on a mouse click (and not without one)
  - the MOUSE (mouse16.c, pc16.c's slave PIC): tools/w16/dos/mousetest.asm on a
    timeline of host input -- an INT 33h handler on IRQ 12 hearing a click where
    it was, 03h/05h/0Bh agreeing, the PS/2 BIOS's packets with their sign and
    button bits, the picture spanning a narrowed range, 04h clamped -- and the
    cursor drawn into the snapshot: its text cell inverted, the arrow's pixels in
    mode 13h through its screen and cursor masks; its W tail the WheelAPI (11h,
    a handler's BH, 03h's once, 05h's FFFFh) and double speed (the cursor
    doubled above 13h's threshold only, the mickeys never), its H tail 0Ah's
    hardware cursor as the VGA's, at the mouse, in the BIOS's scan lines; and
    tools/w16/dos/ps2aux.asm, the PS/2 mouse at the 8042's auxiliary port --
    INT 11h's bit and INT 15h C0h's table, its replies through D4h with 64h's
    bit 5, its packets to a program's own IRQ 12 handler, none while A7h has
    the port off
  - SOUND (sb16.c, dma16.c, audio16.c, pc16.c's speaker): the shipped sample
    userland/utils/w16/samples/dos/sbdemo.asm a part a run, its output written
    by `run --wav` and measured here -- the speaker's 1000 Hz, 8-bit DMA's
    441 Hz (a block, then auto-init blocks ended by DAh), 16-bit stereo's
    882 Hz, the OPL3's A440, ADPCM's 4-, 2.6- and 2-bit triangles (each to
    the exact peak Creative's steps make), MIDI's A440 through the MPU-401
    and A220 through the DSP played by toy-gm.sf2's flute (an active-sensing
    byte inside a message, the note ended by running status), two BELs as
    one 896 Hz beep -- by pitch, length and peak (the MIDI part first checks
    the MPU-401's acknowledgements and UART mode's silent reset); its card
    part (DSP 4.05, the mixer, BLASTER, an OPL3 found by its timer, port
    reads taking the bus's microsecond) must end 0 having played nothing; and
    tools/w16/dos/pwmtest.asm, RealSound's way -- counter 2's pulse width in
    mode 0 set from a 16 kHz interrupt -- must come out as its 504 Hz square
  - THE ULTRASOUND (gus16.c, guspat16.c; `run --gus`): tools/w16/dos/gustest.asm a part a run --
    ULTRASND, 24Ah's read-back and the card's megabyte at both ends; an 8-bit loop poked in, at 441 Hz,
    faded by a ramp; a 16-bit one by DMA into the second bank, at 32 voices' slower rate, hard left;
    timer 1's interrupts against the clock, a voice's end and a ramp's through register 8Fh -- a
    snapshot of the tone sounding on sample for sample, and `--gus-files DIR`'s 190 instrument files
    read back: sizes, loops, envelopes that always fall, and six instruments' pitch
  - THE MACHINE A PROGRAM'S SETTINGS MAKE (stage 5; dosmach16.c, ems16.c, sb16.c's card types):
    tools/w16/dos/cardtest.asm on each card (`run --card NAME`) -- BLASTER, the DSP's version, an
    OPL2 or OPL3 by its status bits, the MPU-401, the mixer's 22h and 30h; tools/w16/dos/emstest.asm
    -- EMS found by the vector's EMMXXXX0 and by opening it, a page written, remapped over and mapped
    back, 50h, 57h into a mapped page and out, a name found, 58h, a reallocation, XMS 08h within a
    4 MB cap (`--mem 4`) and less what EMS holds, and EMS off (`--manager noems`) -- with the last-run
    record's lines (`--last`); tools/w16/dos/v86test.asm under each memory manager (`--manager`) --
    PSP:2 kept through 4Ah, SMSW, IOPL through POPF and CR0 as MS-DOS 6.22 gave them on the reference
    VM with EMM386 and with HIMEM alone, and LGDT under EMM386 stopping the program with its advice;
    MOUNT at the prompt, a folder made D: and taken away; a mode set noted
  - THE PROGRAM'S OWN PROTECTED MODE (cpu16.c's gpm), under HIMEM alone, translated and interpreted
    alike: tools/w16/dos/unreal.asm -- Ultima VII's unreal mode: its own GDT, a 4 GiB FS kept across
    real-mode loads in a translated loop, bytes above 1 MB read back through XMS's move, a 2 MB limit,
    a 64 KiB limit's overrun raising INT 0Dh once, whose handler restores the 4 GiB, and an undefined
    opcode raising INT 6 (with no handler it stops the program, named) -- and
    tools/w16/dos/rawpm.asm, a raw switch: its GDT, LDT, IDT and TSS, 32-bit code, a 286 and a 386
    gate, a #GP with its error code, IRQ 0 through its IDT while it HLTs, and back to real mode -- and
    tools/w16/dos/gpmjit.asm, its hot loops translated: a 32-bit and a 16-bit loop through DS reloaded with
    the same selector after the program moved its GDT entry -- straight, after DS held another, and after
    desc_gen moved while DS held it, and DS held across the load that began a generation, away by
    a load the memo answered and back after its entry moved -- a far CALL to a moved code entry and one
    into code rewritten after it was translated (the far site's dropped block), one through an LDT switched
    and then cut short (the far site asks the table loaded now), PUSHFD's
    IOPL 3, single-step traps through its IDT, and a trap after a MOV SS a translated block called out;
    a 32-bit loop switching DS between two segments through the null selector, a block made under the
    null DS entered by the dispatcher (an SMSW ends the one before), a 16-bit loop reloading one selector
    while its entry moves, #NP from a translated load at that MOV, OUT and IN of CMOS's index and data,
    and REP MOVSB over overlapping bytes both ways (the shift, and the fill that repeats a byte)
  - RINGS AND V86 MODE (cpu16.c's cpl and vm), under HIMEM alone, translated and interpreted alike:
    tools/w16/dos/v86mon.asm, a V86 monitor of its own -- ring 3 by IRETD, its #GPs (a ring-0 selector,
    CLI, a port the TSS's I/O bitmap refuses, INT through a DPL 0 gate) on ring 0's stack with ring 3's
    frame, a call gate's two parameters and RETF 8 nulling a ring-0 DS; V86 mode at IOPL 0 with INT 21h,
    CLI, STI, PUSHF, POPF and IRET trapped and emulated, IRQ 0 reflected into the BIOS, every CLI and
    STI of a hot loop counted; INT 10h's mode set making its sequencer writes with the guest's own
    OUTs, each trapped by the bitmap; IOPL 3's INT through a DPL 0 gate; out through a DPL 3 gate
  - PAGING (cpu16.c's pg), under HIMEM alone, translated and interpreted alike: tools/w16/dos/pgmon.asm,
    its own page tables -- #PF for a page not present with CR2 and its error code and the store run
    again, after a CR3 load that must empty the TLB; A from a read and D only from a write; a dword
    across two pages mapped apart; REP MOVSB faulting half-way and going on; code through a page
    mapped onto another frame; then in V86 mode a store into a ring-0 page (#PF 7), DOS's INT 21h
    09h and 3Fh reaching their buffers through the page tables, one across two frames, 3Fh into a page
    not present raising #PF on DOS's own call and run once after the handler maps it, D set by it, a
    child EXEC'd there keeping the monitor's IOPL 3, and page 0 mapped onto a copy -- a virtual
    machine's own, as WIN386 gives each -- its BDA's key and shift states what INT 16h answers
  - TRANSLATED CODE UNDER PAGING, IN V86 MODE AND AT RING 3 (jit16_x86.c's pg_probe(), jit16.c's link()
    and jump cache): tools/w16/dos/pgjit.asm, each step's code run 200 times first so it is translated --
    two pages on one soft-TLB entry, D set by a store after a read left the entry clean, a dword
    across two frames, a block jumping into a page then mapped onto other code (CR3), a 16-bit far
    CALL into one INVLPG remapped and a CR3 load put back (the far site), a near call into one INVLPG
    remapped, code changed through a second page onto its frame; at ring 3 a store into a
    ring-0 page (#PF 7) and CLI above IOPL every time; in V86 mode loads through a mapped page, the
    ring-0 store, and OUTs the I/O bitmap traps counted as the interpreter counts them
  - A TRANSLATED WAIT LOOP'S TIME PASSED IDLE (jit16.c's jit16_spin()): tools/w16/dos/waitloop.asm,
    Tomb Raider's frame limiter's shape waiting 2 s for 36 ticks -- most of it idle, the same emulated
    time interpreted -- and three loops of the shape that must run every pass: one changing memory,
    one carrying a register round, one moving an address register.
  - WINDOWS' KERNEL IDLE CALL PASSED IDLE (cpu16.c's gpm_int()): tools/w16/dos/pmidle.asm, INT 2Fh 1689h for
    ever through a program's own IDT -- 2 s, most of it idle, translated and interpreted -- and 1688h,
    which is no idle call, busy
  - THE DPMI HOST'S STUBS FROM TRANSLATED CODE (jit16.c's host_stub()): tools/w16/dos/pmloop.asm, a 16-bit
    client whose INT 21h hook chains on by a far JMP (Borland's RTM's shape) asking 4201h four thousand
    times through a far CALL, the PIT latched after each, then a selector's base moved four times and
    read through in a hot loop -- the same sums translated and interpreted, the stubs' BOPs run in blocks
  - VESA (vbe16.c): tools/w16/dos/vbetest.asm a case a run -- 4F00h's and 4F01h's
    blocks; 101h's pixels in banks 0, 1 and 4, 4F09h's palette and the BIOS's pixel; 4F06h's
    1024-byte lines with 4F07h's start on line 480; the rows the CRTC shows (111h doubled to 200 as
    Screamer 2 does it, 10Eh's own 200, 105h's 768); the bank by WinFuncPtr's far call; 16, 24 and
    32 bits a pixel; 4F08h's 8-bit DAC; the planar 102h; the linear bit kept -- and
    tools/w16/dos/vbelfb.asm, a DPMI client: the frame buffer mapped by 0800h, and 4F0Ah's
    protected-mode code copied and called for the display start, the bank (a pixel through A000
    read back through the frame buffer) and the palette, each read at the pixel it puts on screen
  - THE TSENG ET4000 (et4k16.c, `--video et4000`): tools/w16/dos/et4ktest.asm a case a run -- detected
    as VDDSVGA.386 detects it (3BFh's bit read back at 3D8h, the attribute controller's 16h, CRTC 33h
    and 37h), an unknown BIOS mode ignored; 38h's pixels through banks 0 and 5 and a read bank apart
    from the write bank; the memory unchained -- write mode 1's latch copy, write mode 0's map mask --
    as SVGA256.DRV's blits use it; one store routine translated with the window closed, then run 2000
    times each way; 33h's display start; 13h drawn from the same memory; 12h's planes a bank at a time, shown from the
    second; the VGA card not taken for one.
    Locally, Windows 3.11 through SVGA256.DRV at 1024x768, a window dragged bank to bank (wfw_svga()),
    and its 16-colour desktop whole after a full-screen DOS box has ended (wfw_screen()).
  - WHAT A CHILD PROGRAM INHERITS (dos16.c): tools/w16/dos/inherit.asm opens plain and with mode 80h, by
    3Dh and 6Ch, a file and a device; 26h's PSP has all the handles, 55h's and EXEC's the plain ones alone.
  - THE MOUSE UNDER WINDOWS 3.11 (mouse16.c): tools/w16/dos/mousewin.asm plays WIN386 -- the instance data
    1605h declares put back puts the mouse back, 1607h's callout moves it and calls the program's handler with
    a move in every event, 1606h ends it, INT 10h's F0h and CCh change nothing. Locally, a mouse per DOS box
    in Windows itself, number for number against Microsoft's MOUSE.COM, and Windows' own arrow under a free
    pointer when a DOS program is on WIN's command line (wfw_mouse()).
  - A MODE SET INTERRUPTED BY ANOTHER BOX'S INT 10h (bios16.c): tools/w16/dos/modenest.asm single-steps one,
    runs mode 13h and 0Fh in the middle as another DOS box would, and what goes out to the ports is the same.
  - THE 3D CARD (voodoo16.c, pci16.c; `--manager nodpmi --3d voodoo`, and again with --3d-thread, the card
    drawing on a thread of its own as in the window): tools/w16/dos/voodoo.asm --
    no DPMI host under `nodpmi`, the PCI BIOS, the card by its IDs, BAR0 through the BIOS and through
    CF8h/CFCh, sized and put back, initEnable gating fbiInit, the DAC's answer, fastfill, the LFB written
    and read in 16 and 32 bits (a byte into a pixel, a dword across two), swaps immediate and two at the
    retrace, a fill behind a waiting swap queued until it is done, frames never waited for held a few ahead of
    the card with the FIFO never full, a float stored by FSTP and a register hot under the JIT -- its text when it leaves the output off, translated and interpreted, its picture
    when it turns it on (the status line's "3dfx 640x480"), a snapshot taken while a swap waits
    and restored (on either thread, and across them) ending as the whole run, a --record-3d
    begun at that snapshot replaying to the whole run's last picture, and "NO CARD" on a machine
    without one
  - HOSTILE FILES: mutated and truncated copies of both samples through the
    parser, the loader and 20000 instructions -- a run either ends, stops or
    keeps running, and never touches memory outside what it was given

POSITIVE CONTROL (--positive-control): in copies of the sources, a real-mode
segment becomes sel << 3 (the unit cases must go red), the loader stops applying
relocations (helloexe's run must go red), a service's result stops reaching the
FLAGS the IRET restores (memtest must go red), the ninth dot is always blank (the
pixels must go red), and the parser stops bounding the relocation table by the
file (the fuzz must go red under ASan) -- and each check after those loses its
mechanism the same way (CONTROLS).

Needs gcc with ASan/UBSan and nasm; mtools for the MS-DOS tools' stage.
libmedia's uadpcm.c, umidi.c and the SoundFont synth are built in too, over
midi_hostcheck.py's rt/sys.h shim.
"""

# w16's DOS machine headless: real mode, MZ/.COM, INT 21h, the screen; ASan/UBSan fuzz.
RUNNER = {
    "name": "dos16_host",
    "covers": "w16's DOS machine: real mode, the MZ loader, INT 21h, the text screen, snapshots restored exactly, fuzzed",
    "parallel": True,
}

import argparse
import concurrent.futures
import functools
import math
import os
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402
import midi_hostcheck  # noqa: E402 -- its rt/sys.h shim

ROOT = hostcheck.ROOT
W311 = os.path.expanduser(os.environ.get("SAUNAOS_W311", "~/CodingProjects/saunaos-other/win311"))
REF_IMG = os.path.join(os.path.dirname(W311), "win311-vm", "win311.img")
W16 = "userland/utils/w16"
SOURCES = ["cpu16.c", "cpu16_x87.c", "jit16.c", "jit16_x86.c", "lin16.c", "mz.c", "dos16.c", "bios16.c",
           "pc16.c", "kbd16.c", "dosfs16.c", "fcb16.c", "vga16.c", "vgacard16.c", "vgafont16.c", "command16.c", "conline16.c", "mouse16.c",
           "dma16.c", "sb16.c", "gus16.c", "guspat16.c", "audio16.c", "dosdpmi16.c", "dpmi16.c", "xms16.c", "ems16.c", "dosmach16.c",
           "vbe16.c", "et4k16.c", "snap16.c", "dossnap16.c", "pic16.c", "cdrom16.c", "pci16.c", "voodoo16.c",
           "voodoo16_raster.c", "voodoo16_tmu.c", "keyscript16.c"]
HEADERS = ["cpu16.h", "jit16.h", "jit16_internal.h", "lin16.h", "mz.h", "dos16.h", "dosfs16.h", "dpmi16.h",
           "snap16.h", "dossnap16.h", "pic16.h", "voodoo16_internal.h", "voodoo16_fetch.h", "voodoo16_modes.h"]
SAMPLES = [f"{W16}/samples/dos/hello.asm", f"{W16}/samples/dos/helloexe.asm", f"{W16}/samples/dos/keys.asm",
           f"{W16}/samples/dos/mousedemo.asm",
           "tools/w16/dos/memtest.asm",
           "tools/w16/dos/keytest.asm", "tools/w16/dos/timertest.asm", "tools/w16/dos/autospd.asm", "tools/w16/dos/filetest.asm",
           "tools/w16/dos/child.asm", "tools/w16/dos/upcase.asm", "tools/w16/dos/exectest.asm",
           "tools/w16/dos/int2e.asm", "tools/w16/dos/gfxtest.asm", "tools/w16/dos/fcbtest.asm",
           "tools/w16/dos/mousetest.asm", f"{W16}/samples/dos/sbdemo.asm", "tools/w16/dos/pwmtest.asm",
           "tools/w16/dos/gustest.asm", "tools/w16/dos/dpmitest.asm", "tools/w16/dos/emstest.asm", "tools/w16/dos/cardtest.asm",
           "tools/w16/dos/vbetest.asm", "tools/w16/dos/vbelfb.asm", "tools/w16/dos/et4ktest.asm", "tools/w16/dos/pmdos.asm",
           "tools/w16/dos/synctest.asm", "tools/w16/dos/necheck.asm", "tools/w16/dos/loadtest.asm",
           "tools/w16/dos/v86test.asm", "tools/w16/dos/unreal.asm", "tools/w16/dos/rawpm.asm",
           "tools/w16/dos/v86mon.asm", "tools/w16/dos/pgmon.asm", "tools/w16/dos/pgjit.asm", "tools/w16/dos/gpmjit.asm", "tools/w16/dos/emmref.asm", "tools/w16/dos/pestub.asm",
           "tools/w16/dos/pestd.asm", "tools/w16/dos/pestmsg.asm", "tools/w16/dos/snaptest.asm",
           "tools/w16/dos/int13test.asm", "tools/w16/dos/cputest.asm", "tools/w16/dos/waitloop.asm",
           "tools/w16/dos/latchtest.asm", "tools/w16/dos/pictest.asm", "tools/w16/dos/cdtest.asm", "tools/w16/dos/pmloop.asm", "tools/w16/dos/pmidle.asm",
           "tools/w16/dos/nestdpmi.asm", "tools/w16/dos/romfont.asm", "tools/w16/dos/fonttest.asm",
           "tools/w16/dos/sshold.asm", "tools/w16/dos/findlist.asm", "tools/w16/dos/ctrlc.asm", "tools/w16/dos/findpat.asm",
           "tools/w16/dos/crit.asm", "tools/w16/dos/tsr27.asm", "tools/w16/dos/cdro.asm",
           "tools/w16/dos/voodoo.asm", "tools/w16/dos/tmpfile.asm", "tools/w16/dos/devloop.asm",
           "tools/w16/dos/bmove.asm", "tools/w16/dos/devtest.asm", "tools/w16/dos/devchain.asm",
           "tools/w16/dos/dosint.asm", "tools/w16/dos/loadhi.asm", "tools/w16/dos/ps2aux.asm",
           "tools/w16/dos/emmwin.asm", "tools/w16/dos/dosvm.asm", "tools/w16/dos/oddeven.asm",
           "tools/w16/dos/mousewin.asm", "tools/w16/dos/modenest.asm", "tools/w16/dos/inherit.asm", "tools/w16/dos/midframe.asm", f"{W16}/samples/dos/blinkbox.asm"]

BLASTER = "BLASTER=A220 I7 D1 H5 P330 T6"           # the first environment's, where the Sound Blaster is
SF2 = os.path.join(ROOT, "data/usr/share/soundfonts/toy-gm.sf2")   # the bank MIDI plays with
# vbe16.c's video memory, a shared-memory object mapped twice: rt/sys.h's calls over POSIX shm.
SHIM_VRAM = r"""
#include <stdio.h>
#include <sys/mman.h>
#define SHM_CREATE 0x1
#define SHM_EXCL   0x2
static inline int sys_getpid(void) { return getpid(); }
static inline int sys_shm_open(const char *name, uint64_t len, int flags) {
    char n[64];
    snprintf(n, sizeof n, "/%s", name);
    int fd = shm_open(n, O_RDWR | O_CREAT | ((flags & SHM_EXCL) ? O_EXCL : 0), 0600);
    if (fd >= 0 && ftruncate(fd, (off_t)len) != 0) { close(fd); return -1; }
    return fd;
}
static inline int sys_stat(const char *path, struct sys_stat *st) {   // base/ufile.c's, for a .cue
    struct stat h;
    if (stat(path, &h)) return -1;
    st->size = (uint64_t)h.st_size;
    return 0;
}
static inline int sys_shm_unlink(const char *name) {
    char n[64];
    snprintf(n, sizeof n, "/%s", name);
    return shm_unlink(n);
}
"""

# usnd.c's codec table names two codecs a CD's music never is: a MIDI file and a video's soundtrack.
USND_STUBS_C = r"""
#include "media/usnd.h"
#include "media/usnd_internal.h"
static int no(const uint8_t *d, size_t n) { (void)d; (void)n; return 0; }
const struct usnd_codec usnd_codec_mid = { .name = "midi", .probe = no };
const struct usnd_codec usnd_codec_vid = { .name = "video", .probe = no };
"""
# The decoders a .cue's music goes through (cdrom16.c), compiled where they are: usnd_ogg.c includes the
# vendored stb_vorbis by its path from there.
CD_MEDIA = ("usnd.c", "usnd_wav.c", "usnd_flac.c", "usnd_mp3.c", "usnd_mp2.c", "usnd_mpsynth.c", "usnd_ogg.c")

# (name, file, before, after, which check must go red)
CONTROLS = [
    ("a folder's names kept past a change to it", "dosfs16.c",
     "|| changes < 0 || l->changes != changes || l->ino != st.st_ino || l->mtime != st.st_mtime) {", ") {", "real"),
    ("a folder read again for every name", "dosfs16.c", "    if (!l || changes < 0 ||", "    if (1 || !l || changes < 0 ||", "real"),
    ("a find-next reads its folder again", "dosfs16.c", "    const struct listing *l = listing_of(f.host);\n",
     "    for (int i = 0; i < FOLDERS; i++) listing_drop(&g_listing[i]);\n    const struct listing *l = listing_of(f.host);\n",
     "findorder"),
    ("an interrupt between SS's load and SP's", "pc16.c", " && !d->halted && ss_loaded(d) ?", " && !d->halted && ss_loaded(d) && 0 ?", "sshold"),
    ("one hold in a row, spent on a look-alike", "pc16.c", "#define SS_HOLD_MAX 8", "#define SS_HOLD_MAX 1", "sshold"),
    ("POP SS holds no interrupt back", "pc16.c", "    if (p[n - 1] == 0x17) return 1;\n", "", "sshold"),
    ("a MOV SS from memory holds no interrupt back", "pc16.c", " && (k == 2 || p[n - k + 1] < 0xC0)) return 1;",
     " && k == 2) return 1;", "sshold"),
    ("a VESA mode's rows whatever the CRTC says", "vbe16.c", "    return rows ? rows : 1;", "    return rows ? d->vbe.h : 1;", "vbeD"),
    ("a VESA mode of 200 lines shown once", "vbe16.c", "(h <= 240 ? h * 2 : h) - 1;", "h - 1;", "vbeT"),
    ("a VESA mode's height without its bit 9", "vbe16.c", " | (end >> 3 & 0x40));", ");", "vbeG"),
    ("an Ultrasound's port 24Ah reads nothing back", "gus16.c", "if (!out) *v = g->t_index; return 1;", "return 1;", "gusD"),
    ("the Ultrasound's rate does not fall with its voices", "gus16.c",
     "        g->active = (uint8_t)n;\n", "        (void)n;\n", "gusL"),
    ("the Ultrasound's 16-bit samples ignore their bank", "gus16.c",
     "    a = (a & 0xC0000) | (a & 0x1FFFF) << 1;\n    return (int16_t)", "    a = a << 1 & (RAM - 2);\n    return (int16_t)", "gusL"),
    ("the Ultrasound's pan does nothing", "gus16.c", "g_pan[v->pan][1]", "g_pan[7][1]", "gusL"),
    ("the Ultrasound's DMA ends with no interrupt", "gus16.c", "    if (!(ctl & 0x20)) return 0;\n", "    return 0;\n", "gusL"),
    ("the Ultrasound's 8-bit samples are unsigned", "gus16.c", "(int8_t)g_ram[a] * 256", "g_ram[a] * 256", "gusP"),
    ("the Ultrasound's volume ramp never moves", "gus16.c", "            v->vol = (uint16_t)(at < 0", "            if (0) v->vol = (uint16_t)(at < 0", "gusP"),
    ("the Ultrasound's timer runs twice as long", "gus16.c", "(i ? 320000ull : 80000ull)", "(i ? 320000ull : 160000ull)", "gusI"),
    ("reading 8Fh leaves the voice's interrupt pending", "gus16.c",
     "        v->ctl &= (uint8_t)~V_PENDING;\n        v->rctl", "        v->rctl", "gusI"),
    ("an Ultrasound interrupt held by the shut latch is lost", "gus16.c",
     "        irq_line(d, status() != 0);                    // as 4Ch's", "        // as 4Ch's", "gusI"),
    ("a snapshot forgets the Ultrasound's memory", "gus16.c", "    snap16_get(r, g_ram, RAM);\n",
     "    snap16_get(r, g_ram, RAM);\n    memset(g_ram, 0, RAM);\n", "gussnap"),
    ("an instrument file's envelope stands still", "guspat16.c", "offset[1] = PEAK - 2;", "offset[1] = PEAK;", "gusfiles"),
    ("a drum cut short sounds for good", "guspat16.c", "w->decay = 60 / left;", "w->decay = 0;", "gusfiles"),
    ("an instrument's root forgets its tuning", "guspat16.c", "key_hz(r->root - cents / 100)", "key_hz(r->root + 1)", "gusfiles"),
    ("the user's own C:\\ULTRASND is passed over", "gus16.c", "S_ISDIR(st.st_mode)) return;", "S_ISDIR(st.st_mode) && 0) return;", "gusfiles"),
    ("a live window's size compiled into the block", "jit16_x86.c", "        if (m->live) {", "        if (0) {", "et4kL"),
    ("the ET4000's unchained reads see chained memory", "et4k16.c",
     "        uint8_t b = v->et.window == W_PLANAR ? vga16_cell_read", "        uint8_t b = 0 ? vga16_cell_read", "et4kM"),
    ("the ET4000's key reads back nothing", "et4k16.c",
     "*out = (uint8_t)((v->et.mode_ctl & ~0x40) | (v->et.herc & 0x02) << 5);", "*out = v->et.mode_ctl;", "et4kD"),
    ("INT 33h's range in an ET4000 mode is 640x200", "mouse16.c",
     "    if (d->video == DOS16_VIDEO_ET4000 && et4k16_mode_size(mode, &ew, &eh)) {", "    if (0) {", "et4kM"),
    ("the ET4000's read bank is its write bank", "et4k16.c", "                                             : vmem(d)[rbank(v) * BANK + o];",
     "                                             : vmem(d)[wbank(v) * BANK + o];", "et4kM"),
    ("CRTC 33h's start bits ignored", "vgacard16.c", "return (uint32_t)(v->et.crtc[3] & 3) << 16 |",
     "return (uint32_t)0 << 16 |", "et4kS"),
    ("a 16-colour mode's writes ignore the ET4000's bank", "vgacard16.c",
     "    uint8_t *far = v->et.bank ? et4k16_plane_cell(d, v->et.bank & 15, off) : 0;", "    uint8_t *far = 0;", "et4kP"),
    ("a 16-colour mode's reads ignore the ET4000's bank", "vgacard16.c",
     "    uint8_t *far = v->et.bank ? et4k16_plane_cell(d, v->et.bank >> 4, off) : 0;", "    uint8_t *far = 0;", "et4kP"),
    ("a 16-colour picture always shown from the first bank", "vgacard16.c",
     "            const uint8_t *far = sc->start >> 16 ? et4k16_plane_cell(d, sc->start >> 16, a) : 0;",
     "            const uint8_t *far = 0;", "et4kP"),
    ("a BIOS mode the ET4000 has not faults", "bios16.c", "        return d->video == DOS16_VIDEO_ET4000 ? 0 : bios16_not_implemented(d, 0x10);",
     "        return bios16_not_implemented(d, 0x10);", "et4kD"),
    ("a dword into the 3D card's window goes as four bytes", "cpu16.c",
     "    if (at - m->lo <= m->len - size) { m->wr(c, at, v, size); return; }",
     "    if (0) { m->wr(c, at, v, size); return; }", "voodoo"),
    ("the x87 stores past a device's window", "cpu16_x87.c",
     "    if (!c->mmio_on || cpu16_mmio_hit(c, p, len) < 0) {", "    if (1) {", "voodoo"),
    ("an x87 operand by its selector's value, not its register", "cpu16_x87.c",
     "        p = cpu16_ptr_sreg(c, seg, off, len, !reads_only(op, reg));",
     "        p = cpu16_ptr32(c, c->sreg[seg], off, len, !reads_only(op, reg));", "voodoo"),
    ("HIMEM with no DPMI host has one", "dosdpmi16.c", "    if (ax == 0x1687 && !d->no_dpmi && !c->vm) {",
     "    if (ax == 0x1687 && !c->vm) {", "voodoo"),
    ("CF8h's latch a byte at a time", "pci16.c", "    if (port == 0xCF8 && size == 4) {",
     "    if (port == 0xCF8 && size == 1) {", "voodoo"),
    ("a snapshot forgets the 3D card's waiting swap", "voodoo16.c", "        v->wait_left = left;\n",
     "        v->wait_left = 0;\n", "voodoosnap"),
    ("a snapshot's waiting swap is lost on the render thread", "voodoo16.c",
     "        if (left) ring_push(d, R_SWAP * 4, 1u | left << 1, 0xFFFFFFFFu, 1);",
     "        if (0) ring_push(d, R_SWAP * 4, 1u | left << 1, 0xFFFFFFFFu, 1);", "voodoosnap"),
    ("a recording begun from a snapshot lacks the card's state", "voodoo16.c",
     "    if (voodoo16_record && !r->err) {", "    if (0) {", "voodooreplay"),
    ("the DAC answers nothing", "voodoo16.c", "    case 0x0B: v->dac_read = 0x79; break;\n", "", "voodoo"),
    ("a swap at the retrace never happens", "voodoo16.c", "        passed -= v->wait_left;\n        v->wait_left = 0;\n        swap_now(v);\n",
     "        passed -= v->wait_left;\n        v->wait_left = 0;\n", "voodoo"),
    ("the writes behind a swap are dropped once it is done", "voodoo16.c",
     "        drain(d);\n    }\n}\n\nvoid voodoo16_tick", "        v->fifo_head = v->fifo_len = 0;\n    }\n}\n\nvoid voodoo16_tick",
     "voodoo"),
    ("a byte into a pixel writes the whole pixel", "voodoo16.c", "        if (n == 2 && half != 0xFFFF) {",
     "        if (0) {", "voodoo"),
    ("an access across two dwords goes as one", "voodoo16.c",
     "    if ((at & 3) + size > 4) {\n        unsigned lo = 4 - (at & 3);\n        win_wr(",
     "    if (0) {\n        unsigned lo = 4 - (at & 3);\n        win_wr(", "voodoo"),
    ("the card's picture is the VGA's", "vgacard16.c", "    if (voodoo16_showing(d)) {", "    if (0) {", "voodoo"),
    ("a write behind a swap at the retrace runs at once", "voodoo16.c", "    if (!v->wait_left || bypasses_fifo(off)) {",
     "    if (!v->wait_left || bypasses_fifo(off) || 1) {", "voodoo"),
    ("a pixel whose centre is on the right edge is drawn", "voodoo16_raster.c",
     "    return i + (f - (float)i > 0.5f);", "    return i + (f - (float)i >= 0.5f);", "vraster"),
    ("the depth test LESS passes everything", "voodoo16_raster.c", "    case 1: return src < dst;",
     "    case 1: return 1;", "vraster"),
    ("the report of missing modes lists the least drawn first", "voodoo16_raster.c",
     "    return x < y ? 1 : x > y ? -1 : 0;", "    return x < y ? -1 : x > y ? 1 : 0;", "vraster"),
    ("the report of missing modes names no fogMode", "voodoo16_raster.c",
     "             m->alphamode, m->fogmode, m->texmode);", "             m->alphamode, 0u * m->fogmode, m->texmode);", "vraster"),
    ("dithering does nothing", "voodoo16_raster.c", "    if (!vbits(fbzmode, 8, 1)) return (uint16_t)",
     "    if (1 || fbzmode) return (uint16_t)", "vraster"),
    ("black fog's product clamped before it is added back (MAME's)", "voodoo16_raster.c",
     "        f.r = f.r * blend >> 8, f.g = f.g * blend >> 8, f.b = f.b * blend >> 8;",
     "        f.r = clamp8(f.r * blend >> 8), f.g = clamp8(f.g * blend >> 8), f.b = clamp8(f.b * blend >> 8);",
     "vraster"),
    ("a texture's S does not wrap", "voodoo16_fetch.h", "        s &= smax;\n        t &= tmax;\n        return texel",
     "        t &= tmax;\n        return texel", "vraster"),
    ("bilinear filtering ignores the fraction", "voodoo16_fetch.h", "    return bilinear(n, sf, tf);",
     "    return bilinear(n, sf & 0, tf & 0);", "vraster"),
    ("a big triangle's helper draws none of its rows", "voodoo16_raster.c",
     "        rows(v, j, j->y0 + 1, 2, &k);", "        rows(v, j, j->y1, 2, &k);", "vraster"),
    ("every LOD starts where the chain does", "voodoo16_tmu.c", "            off += size << bppscale;",
     "            off += 0 * (size << bppscale);", "vraster"),
    ("NCC's I entries add nothing", "voodoo16_tmu.c", "        int32_t r = y + sext9(ii >> 18) + sext9(q >> 18);",
     "        int32_t r = y + sext9(q >> 18);", "vraster"),
    ("perspective divides nothing", "voodoo16_fetch.h", "        double recip = 256.0 / iterw;",
     "        double recip = 256.0 / 4294967296.0;", "vraster"),
    ("a nested DPMI client is refused", "dosdpmi16.c", "if (parent && !parent->resident && !parent->child",
     "if (0 && parent && !parent->resident && !parent->child", "nestdpmi"),
    ("a parent's callback runs as the child it came under", "dosdpmi16.c",
     "    if (back) switch_client(d, p);", "    (void)0;", "nestdpmi"),
    ("a restored chain of clients forgets which is above", "dosdpmi16.c", "        if (below) below->child = p;\n",
     "", "snapnest"),
    ("a find's names out of the folder's order", "dosfs16.c", "    listing_order(l, len);\n",
     "    listing_order(l, len);\n    for (uint32_t i = 0; i < l->n / 2; i++) { uint32_t t = l->order[i]; "
     "l->order[i] = l->order[l->n - 1 - i]; l->order[l->n - 1 - i] = t; }\n",
     "findorder"),
    ("02h and 09h write to the screen whatever handle 1 is", "dos16.c", "    if (sft_of(d, 1) < 0) {",
     "    if (1) {", "filetest"),
    ("a nested client's selectors outlive it", "dosdpmi16.c",
     "    if (parent) memcpy(c->desc, p->table_was, CPU16_MAX_DESC * sizeof *c->desc);", "    if (parent) (void)0;",
     "nestdpmi"),
    ("a nested client's end clears its parent's selectors", "dosdpmi16.c",
     "    if (parent) memcpy(c->desc, p->table_was, CPU16_MAX_DESC * sizeof *c->desc);",
     "    if (parent) memset(c->desc, 0, CPU16_MAX_DESC * sizeof *c->desc);", "nestdpmi"),
    ("71h leaves AX as it was", "dos16.c", "    d->cpu.r[R_AX].w &= 0xFF00;\n    bios16_ret_flag(d, F_CF, 1);\n",
     "    bios16_ret_flag(d, F_CF, 1);\n", "filetest"),
    ("a real-mode buffer stops at its segment's end", "dosfs16.c",
     "if (c->real && off + n > 0x10000u && sel", "if (0 && sel", "filetest"),
    ("5Bh replaces a file that exists", "dosfs16.c", "unsigned act = ext ? c->r[R_DX].w : 0x10,",
     "unsigned act = ext ? c->r[R_DX].w : 0x12,", "filetest"),
    ("6Ch says opened whatever it did", "dosfs16.c", "if (ext) c->r[R_CX].w = !exists ? 2 : how == 2 ? 3 : 1;",
     "if (ext) c->r[R_CX].w = 1;", "filetest"),
    ("68h commits a closed handle", "dos16.c", "return sft_of(d, d->cpu.r[R_BX].w) < 0 ? fail(d, E_HANDLE) : ok(d);",
     "return ok(d);", "filetest"),
    ("1100h loads nothing", "bios16.c", "        if (n) vga16_font_load(d, bl, src, h, c->r[R_DX].w & 0xFF, n);",
     "        (void)src;", "fonts"),
    ("odd/even's text is not at A000", "vgacard16.c", "is_text_at_a000(v) ? 3 : 0", "is_text_at_a000(v) && 0 ? 3 : 0", "oddeven"),
    ("the keyboard's shift states are the physical BDA's", "kbd16.c", "    uint8_t *p = dos16_lin(d, BDA(0), 0x100);",
     "    uint8_t *p = d->mem + BDA(0);", "pgmon"),
    ("the keyboard's buffer is the physical BDA's", "kbd16.c",
     "static uint16_t rd16(struct dos16 *d, uint32_t a) { return dos16_rd16(d, a); }",
     "static uint16_t rd16(struct dos16 *d, uint32_t a) { return (uint16_t)(d->mem[a] | d->mem[a + 1] << 8); }", "pgmon"),
    ("text mode cannot reach plane 2", "vgacard16.c", "    return !(v->seq[4] & 0x08) && (v->seq[4] & 0x04)",
     "    return (v->gc[6] & 1) && !(v->seq[4] & 0x08) && (v->seq[4] & 0x04)", "fonts"),
    ("1112h keeps 16-line cells", "vgacard16.c", "    v->crtc[9] = (uint8_t)((v->crtc[9] & 0xE0) | (h - 1));", "", "fonts"),
    ("1112h loads no font", "bios16.c", "        vga16_font_load(d, bl, font[k], h, 0, 256);",
     "        vga16_font_load(d, bl, font[k], h, 0, 0);", "fonts"),
    ("8-dot cells keep a blank ninth dot", "vga16.c", "int ninth = s->dot8 || (", "int ninth = (", "fonts"),
    ("map A is map B", "vgacard16.c", "memcpy(s->font[1], v->planes[2] + map_off(map_a),",
     "memcpy(s->font[1], v->planes[2] + map_off(map_b + 0 * map_a),", "fonts"),
    ("C:\\NUL.TXT is a file", "dos16.c", "    if (kind >= 0) {                                   // a device: an entry",
     "    if (0) {                                           // a device: an entry", "filetest"),
    ("the ROM's 8x8 font is not at F000:FA6E", "bios16.c", "    memcpy(bios + CGA_FONT_OFF, vga16_font8, 128 * 8);\n", "",
     "romfont"),
    ("56h replaces a file that has the name", "dosfs16.c",
     "if (!stat(ht, &st) && strcasecmp(hf, ht)) return dos_err(c, E_ACCESS);", "(void)st;", "filetest"),
    ("a find reads '/' as part of a name", "dosfs16.c", "for (char *p = s; p && *p; p++) if (*p == '/') *p = '\\\\';",
     "(void)0;", "filetest"),
    ("a segment is sel << 3", "cpu16.c", "((uint32_t)seg << 4)", "((uint32_t)seg << 3)", "real"),
    ("relocations not applied", "dos16.c", "        wr16(d, a, (uint16_t)(rd16(d, a) + load_seg));\n", "        (void)a;\n",
     "helloexe"),
    ("results miss the IRET's FLAGS", "bios16.c", "    uint8_t *f = cpu16_ptr(c, c->sreg[S_SS], (uint16_t)(c->r[R_SP].w + 4), 2, 1);",
     "    uint8_t *f = 0;", "memtest"),
    ("the ninth dot always blank", "vga16.c", "in_cur || (ninth && (bits & 1));",
     "in_cur || (ninth && 0);", "pixels"),
    ("the relocation table unbounded", "mz.c", " || 4u * m->nrelocs > size - m->reloc_off", "", "fuzz"),
    ("INT 9 sends no EOI", "bios16.c", "0xB0, 0x20, 0xE6, 0x20, 0x58,      // mov al,20h; out 20h,al; pop ax",
     "0xB0, 0x20, 0x90, 0x90, 0x58,", "keytest"),
    ("a child's end ends the machine", "dos16.c", "    if (parent == psp || parent < DOS16_FIRST_MCB",
     "    if (1 || parent == psp || parent < DOS16_FIRST_MCB", "exectest"),
    ("a child's end keeps the child's registers", "dos16.c",
     "    load_world(d, ss, sp);\n    sp = (uint16_t)(sp + WORLD_BYTES);", "    sp = (uint16_t)(sp + WORLD_BYTES);", "exectest"),
    ("DOS's entry keeps CX DX BX, not BX CX DX", "dos16.c", "g_world[] = { R_AX, R_BX, R_CX, R_DX,",
     "g_world[] = { R_AX, R_CX, R_DX, R_BX,", "exectest"),
    ("51h saves the caller's registers", "dos16.c", "ah != 0x50 && ah != 0x51 && ah != 0x62", "ah != 0x50 && ah != 0x62",
     "exectest"),
    ("a child's memory is not freed", "dos16.c", "        mouse16_ended(d, psp, parent);\n        free_owned(d, psp);\n",
     "        mouse16_ended(d, psp, parent);\n        (void)free_owned;\n", "exectest"),
    ("EXEC refuses an FCB pointer past its segment's end", "dos16.c",
     "        for (unsigned k = 0; k < 12; k++) {\n            uint32_t a = at(fs, (uint16_t)(fo + k));",
     "        if (!cpu16_ptr(c, fs, fo, 12, 0)) break;\n        for (unsigned k = 0; k < 12; k++) {\n"
     "            uint32_t a = at(fs, (uint16_t)(fo + k));", "exectest"),
    ("a child inherits no handles", "dos16.c", "        to[h] = j && *j != SFT_NONE && !d->sft[*j].no_inherit ? *j : SFT_NONE;",
     "        (void)j;\n        to[h] = h < 3 ? 1 : h == 4 ? 2 : h == 3 ? 0 : SFT_NONE;", "exectest"),
    ("a child inherits a private handle", "dos16.c", "        to[h] = j && *j != SFT_NONE && !d->sft[*j].no_inherit ? *j",
     "        to[h] = j ? *j", "inherit"),
    ("26h's PSP loses the private handles", "dos16.c", "{ copy_psp(d, d->cpu.r[R_DX].w, 0); return 0; }",
     "{ copy_psp(d, d->cpu.r[R_DX].w, 1); return 0; }", "inherit"),
    ("55h's child PSP has the private handles", "dos16.c", "    if (copy_psp(d, seg, 1) < 0) return 0;",
     "    if (copy_psp(d, seg, 0) < 0) return 0;", "inherit"),
    ("a private open of a device is not private", "dos16.c",
     "        keep_from_children(d, sft, mode);\n        c->r[R_AX].w = (uint16_t)h;\n        if (ah == 0x6C) c->r[R_CX].w = 1;               // opened",
     "        c->r[R_AX].w = (uint16_t)h;\n        if (ah == 0x6C) c->r[R_CX].w = 1;               // opened", "inherit"),
    ("6Ch's private bit read from AX", "dos16.c", ": ah == 0x6C ? c->r[R_BX].w : 0;", ": ah == 0x6C ? c->r[R_AX].w : 0;", "inherit"),
    ("the file table does not mark a private open", "dos16.c", "(dev | (f->no_inherit ? 0x1000 : 0))", "dev", "inherit"),
    ("a pipe's reader gets the console", "command16.c",
     "    const char *rin = in[0] ? in : sh->pipe_in[0] ? sh->pipe_in : 0;", "    const char *rin = in[0] ? in : 0;",
     "batch"),
    ("GOTO finds no label", "command16.c", "            if (k == wn && (wn == 8 ||", "            if (0 && (wn == 8 ||", "batch"),
    ("the PIT runs at twice its rate", "pc16.c", "#define PIT_HZ 1193182ull", "#define PIT_HZ 2386364ull", "timertest"),
    ("Auto never looks for 386 code", "pc16.c", "        auto_look(d);", "        if (0) auto_look(d);", "autospd"),
    ("Auto takes a 386 test for 386 code", "pc16.c", "#define AUTO_HITS 16", "#define AUTO_HITS 1", "autospd"),
    ("a child keeps its parent's Auto speed", "dos16.c", "c->pe_ever = d->auto_386 = d->auto_hits = 0;",
     "c->pe_ever = 0;", "autospd"),
    ("DOS's time is the host's clock", "dos16.c", "    uint32_t cs = (uint32_t)((uint64_t)bda_ticks(d)",
     "    if (d) return w16_dos_file(c) ? -1 : 0;\n    uint32_t cs = (uint32_t)((uint64_t)bda_ticks(d)", "timertest"),
    ("fastfill repeats one column's dither", "voodoo16_raster.c", "d[x] = pat[x & 3];", "d[x] = pat[0];", "vraster"),
    ("a mode's compiled span draws with another fbzColorPath", "voodoo16_raster.c",
     "stopx, k, fbz, cp, am, fog, tex, 1);", "stopx, k, fbz, cp ^ 1u << 16, am, fog, tex, 1);", "vraster"),
    ("a blend at full alpha is skipped over a full-bright channel", "voodoo16_raster.c",
     "          (dpix >= 0xF800 || (dpix & 0x7E0) == 0x7E0 || (dpix & 0x1F) == 0x1F))) {", "          0)) {", "vraster"),
    ("the four texels kept are another mipmap level's", "voodoo16_fetch.h",
     "        if (l != n->il) n->s = INT32_MIN;", "        if (0) n->s = INT32_MIN;", "vraster"),
    ("a texture of several levels drawn at one", "voodoo16_fetch.h",
     "        if (!quick || x->lodmin != x->lodmax) lod -=", "        if (!quick) lod -=", "vraster"),
    ("bilinear weighs the columns by v", "voodoo16_fetch.h",
     "__m128i wu = _mm_shuffle_epi32(_mm_cvtsi32_si128((int)(u ",
     "__m128i wu = _mm_shuffle_epi32(_mm_cvtsi32_si128((int)((u * 0 + v) ", "vraster"),
    ("a wait loop runs every pass", "jit16.c", "    if (!same) return 0;\n    if (c->jit) c->jit->st.waits++;",
     "    if (1) return 0;\n    if (c->jit) c->jit->st.waits++;", "waitloop"),
    ("a wait loop's memory is not compared", "jit16.c",
     "    int same = s->at && now == s->at + s->n && !memcmp(val, s->val, s->nop * sizeof *val);",
     "    int same = s->at && now == s->at + s->n;", "waitloop"),
    ("a register carried round a loop is not looked at", "jit16_x86.c",
     "    if (self && x->spin_ok && x->spin.nop && !(x->spin_rd & x->spin_wr) && !(x->spin_addr & x->spin_wr) && !x->b->spin &&",
     "    if (self && x->spin_ok && x->spin.nop && !(x->spin_addr & x->spin_wr) && !x->b->spin &&", "waitloop"),
    ("an address register the loop moves is not looked at", "jit16_x86.c",
     "    if (self && x->spin_ok && x->spin.nop && !(x->spin_rd & x->spin_wr) && !(x->spin_addr & x->spin_wr) && !x->b->spin &&",
     "    if (self && x->spin_ok && x->spin.nop && !(x->spin_rd & x->spin_wr) && !x->b->spin &&", "waitloop"),
    ("a control word raises no IRQ 0", "pc16.c", "        if (was_low && t->mode != 0) pc16_irq(d, 0);\n",
     "        (void)was_low;\n", "synctest"),
    ("the 8042 loads its next byte at once", "pc16.c",
     "    if (d->kbc.obf) d->kbc.ready_ns = pc16_now_ns(d) + (d->kbc.out_aux ? AUX_BYTE_NS : KBC_BYTE_NS);",
     "    (void)0;", "dpmitest"),
    ("a reflected tick returns the flags its handler left", "dosdpmi16.c", "    if (f.kind == K_REFLECT && f.irq) {",
     "    if (0) {", "dpmitest"),
    ("an NE marked for OS/2 is taken for Windows'", "mz.c", "&& at + 0x36 < size && sig[0x36] == 1) return 1;",
     "&& at + 0x36 < size && 0) return 1;", "necheck"),
    ("a PE's own stub is taken for Windows'", "mz.c", "return real_stub(img, size, at);", "return 0 && real_stub(img, size, at);",
     "pestub"),
    ("a PE's stub measured by its header's claim", "mz.c",
     "    uint32_t n = m.load_size < pe_at - m.load_off ? m.load_size : pe_at - m.load_off;",
     "    uint32_t n = m.load_size;", "pestd"),
    ("a PE's linker message unread", "mz.c", "SAYS_WINDOWS[i])) return 0;", "SAYS_WINDOWS[i]) && 0) return 0;",
     "pestmsg"),
    ("an unmasked IRQ waits for the slice's end", "pc16.c", "    if (d->in_slice && pic_ack(d, 1) >= 0) d->cpu.cut = 1;\n",
     "    (void)d;\n", "synctest"),
    ("dup'd handles do not share a position", "dos16.c",
     "    int h = new_handle(d, (uint8_t)sft);\n    if (h < 0) return fail(d, E_TOO_MANY);",
     "    int fh = sft_file(d, sft) ? w16_open_dos(\"TEST.TXT\", 1, 0, 0, 0) : -1;\n"
     "    int h = fh >= 5 ? adopt(d, (unsigned)fh, \"TEST.TXT\") : new_handle(d, (uint8_t)sft);\n"
     "    if (h < 0) return fail(d, E_TOO_MANY);", "filetest"),
    ("a find's bookmark is one letter", "dosfs16.c", "    for (int i = 0; i < 12; i++, a++, after++) {",
     "    for (int i = 0; i < 1; i++, a++, after++) {", "filetest"),
    ("*. matches the whole name", "dosfs16.c", "    if (dots) return glob83(pat, name);",
     "    if (1) return glob83(pat, name);", "filetest"),
    ("3Ah unlinks the folder", "dosfs16.c", "            if (rmdir(host) != 0) return dos_err(c, E_ACCESS);",
     "            if (unlink(host) != 0) return dos_err(c, E_ACCESS);", "filetest"),
    ("a trailing dot stays in the name", "dosfs16.c",
     "        for (size_t k = strlen(tok); k > 1 && tok[k - 1] == '.'; k--) tok[k - 1] = 0;", "", "filetest"),
    ("a trailing space stays in the name", "dosfs16.c",
     "        for (size_t k = strlen(tok); k > 0 && tok[k - 1] == ' '; k--) tok[k - 1] = 0;\n", "", "filetest"),
    ("a pattern's space is a character", "dosfs16.c", "if (pat[i] != '?' && pat[i] != ' ') return 0;",
     "if (pat[i] != '?') return 0;", "filetest"),
    ("54h reads verify on", "dos16.c", "static int f54(struct dos16 *d) { set_al(d, d->verify); return 0; }",
     "static int f54(struct dos16 *d) { set_al(d, 1); return 0; }", "filetest"),
    ("free space in 32 KiB clusters", "dosfs16.c", "        c->r[R_AX].w = 32;", "        c->r[R_AX].w = 64;", "filetest"),
    ("any volume-label bit answers the label", "dosfs16.c", "if ((c->r[R_CX].w & 0xFF) == 0x08 || (root",
     "if (1 || (root", "filetest"),
    ("XMS 04h answers A20 still on", "xms16.c", "    case 0x04: case 0x06: return done(c);",
     "    case 0x04: case 0x06: return err(c, E_A20_ON);", "unreal"),
    ("DOSKEY keeps no history", "conline16.c", "        if (l->doskey) remember(d);", "        if (0) remember(d);", "edit"),
    ("a drive forgets its folder", "dosfs16.c", "    g_cur = k;\n    g_folders_gen++;\n    return 0;",
     "    g_cur = k;\n    g_cds[k][0] = 0;\n    g_folders_gen++;\n    return 0;",
     "dirs"),
    ("the list of lists below IO.SYS", "dos16.c", "    d->cpu.sreg[S_ES] = (uint16_t)(DOS16_DATA_SEG + (DOS16_LOL_OFF - 0x26) / 16);",
     "    d->cpu.sreg[S_ES] = 0x0050;", "memtest"),
    ("Alt+keypad types nothing", "kbd16.c", "            buf_put(d, b[ALT_INPUT]);\n",
     "            (void)buf_put;\n", "edit"),
    ("a dead key never composes", "kbd16.c", "            return k->comp[i].out;", "            return 0;", "keyb"),
    ("INT 2Eh's SET reaches the caller's copy", "command16.c",
     "static uint16_t env_seg(struct dos16 *d) { return rd16(d, at(g_sh ? g_sh->psp : d->psp, 0x2C)); }",
     "static uint16_t env_seg(struct dos16 *d) { return rd16(d, at(d->psp, 0x2C)); }", "shell2e"),
    ("Ctrl+Break never reaches DOS", "dos16.c", "    d->break_pending = 1;\n    return 0;", "    (void)d;\n    return 0;",
     "kbatch"),
    ("a long name moves its own line's date", "command16.c", "room > 0 ? room : 0, size);", "room > 0 ? 12 : 0, size);", "dlong"),
    ("DIR's columns never move for a longer name", "command16.c", "if (w > edge && w <= DIR_EDGE_MAX) edge = w;",
     "(void)w;", "dlong"),
    ("DIR /W's full row wraps", "command16.c", "col + cells < 5 ? cells * 16 : 0", "cells * 16", "many"),
    ("DIR /W's long name moves the next column", "command16.c", "(int)strlen(cellb) / 16 + 1;", "1;", "dlong"),
    ("DIR ignores /O", "command16.c", "    if (op->order[0] && n > 1) {", "    if (0 && op->order[0] && n > 1) {", "dirs"),
    ("the DAC ignores port 3C9h", "vgacard16.c", "            memcpy(v->dac[v->dac_w], v->dac_part, 3);\n",
     "            (void)v->dac_part;\n", "gfx1"),
    ("a read never loads the latches", "vgacard16.c", "    for (int p = 0; p < 4; p++) v->latch[p] = cell[p * stride];\n",
     "    (void)cell, (void)stride;\n", "gfx2"),
    ("a planar picture drops its fourth plane", "vgacard16.c", "spread(v->planes[3][a]) << 3;", "0;", "gfx2"),
    ("mode X ignores the start address", "vgacard16.c",
     "(sc->k == K_256 ? sc->start * 4 : sc->start) + y * sc->off;",
     "(sc->k == K_256 ? sc->start * 4 : 0) + y * sc->off;", "gfxX"),
    ("CGA's odd lines read from the even half", "vgacard16.c", "return TEXT + (y & 1) * 0x2000u + (y >> 1) * 80u + x_byte;",
     "return TEXT + (y >> 1) * 80u + x_byte;", "gfx4"),
    ("a part record keeps the DTA's old bytes", "fcb16.c", "    memset(p + got, 0, *done * rs - (uint32_t)got);\n",
     "    (void)p;\n", "fcbtest"),
    ("29h ignores the keep bits", "fcb16.c", "&wild) && !(mode & 4)) memset(f + F_NAME, ' ', 8);",
     "&wild)) memset(f + F_NAME, ' ', 8);", "fcbtest"),
    ("59h answers no error", "dosfs16.c", "        c->r[R_AX].w = (uint16_t)e;\n        c->r[R_BX].w = !e",
     "        c->r[R_AX].w = 0;\n        c->r[R_BX].w = !e", "fcbtest"),
    ("a find keeps the disk's case", "dosfs16.c", "for (char *q = (char *)p + 30; *q; q++) *q = upper(*q);",
     "(void)upper;", "fcbtest"),
    ("a 40-column mode reads 80 a row", "dos16.c", "col < s->cols && n + 1 < cap; col++) out[n++] = (char)s->cells[(r * s->cols + col) * 2];",
     "col < s->cols && n + 1 < cap; col++) out[n++] = (char)s->cells[(r * 80 + col) * 2];", "gfxT"),
    ("IRQ 12 never reaches the slave PIC", "pc16.c", "    else d->pic.s.irr |= (uint8_t)(1u << (irq - 8));",
     "    else (void)irq;", "mouse"),
    ("the picture spans the virtual screen, not the range", "mouse16.c",
     "    int nx = m->minx + (int)((long)x * (m->maxx - m->minx + 1) / w);", "    int nx = (int)((long)x * 640 / w);",
     "mouse"),
    ("a PS/2 packet's y counts down", "mouse16.c", "    if (pdx || pdy) ps2_queue(d, pdx, -pdy);",
     "    if (pdx || pdy) ps2_queue(d, pdx, pdy);", "mouse"),
    ("the text cursor is never drawn", "mouse16.c", "        w = (uint16_t)((w & sm) ^ cm);", "        (void)sm; (void)cm;",
     "mouse"),
    ("the arrow ignores its screen mask", "mouse16.c", "            col = (keep ? col : 0) ^ (flip ? all : 0);",
     "            col = col ^ (flip ? all : 0);", "mouseG"),
    ("the speaker's square wave is never high", "pc16.c", "    uint64_t h = HIGH_UPTO(c1) - HIGH_UPTO(c0);",
     "    uint64_t h = 0 * (HIGH_UPTO(c1) - HIGH_UPTO(c0));", "sound S"),
    ("DMA ignores the page register", "dma16.c", "    if (ch < 4) return (uint32_t)c->page << 16 | c->addr;",
     "    if (ch < 4) return c->addr;", "sound P"),
    ("a block raises no interrupt", "sb16.c", "    raise_irq(d, b->bits16);\n    if (b->autoinit",
     "    if (b->autoinit", "sound P"),
    ("auto-init ends after one block", "sb16.c", "    if (b->autoinit && !b->exit_auto) {",
     "    if (0 && b->autoinit && !b->exit_auto) {", "sound P"),
    ("16-bit samples read as unsigned", "sb16.c", "v = b->sign ? (int16_t)u : (int)u - 0x8000;",
     "v = (int)u - 0x8000;", "sound W"),
    ("the OPL's timer never expires", "sb16.c", "            b->t_flags |= flag[i];", "            (void)flag;",
     "sound D"),
    ("the OPL chip hears no writes", "sb16.c", "    uopl_write(b->opl, reg, *v);", "    (void)reg;", "sound F"),
    ("ADPCM's steps lack Creative's half", "uadpcm.c", "(int)(2 * d + 1) << (r - 1)", "(int)d << r", "sound C"),
    ("2.6 bits' third code reads the wrong bits", "uadpcm.c", "(unsigned)(in & 3) << 1", "(unsigned)(in & 3)",
     "sound B"),
    ("ADPCM's reference is played as codes", "sb16.c", "            if (b->adpcm_ref) {", "            if (0) {",
     "sound A"),
    ("MIDI forgets its running status", "umidi.c", "    m->have = 0;\n    usynth_message",
     "    m->have = 0;\n    m->status = 0;\n    usynth_message", "sound M"),
    ("a real-time byte breaks a message", "umidi.c", "    if (b >= 0xF8) return;", "    if (b >= 0xF8) b = 0xF8;",
     "sound M"),
    ("the MPU-401's data port is not MIDI", "sb16.c", "else if (b->mpu_uart) midi_out(d, *v);",
     "else if (0) midi_out(d, *v);", "sound M"),
    ("the DSP's UART mode sends nothing", "sb16.c", "    if (b->dsp_uart) {\n        midi_out(d, v);",
     "    if (b->dsp_uart) {\n        (void)v;", "sound I"),
    ("UART mode's reset is acknowledged", "sb16.c", "        if (v == 0xFF) b->mpu_uart = 0;\n        return;",
     "        if (v == 0xFF) b->mpu_uart = 0;\n        else return;", "sound M"),
    ("BEL makes no beep", "bios16.c", "    case 7: pc16_beep(d); return;", "    case 7: return;", "sound E"),
    ("the wheel's notches never reach a handler", "mouse16.c", "    m->events |= EV_WHEEL;", "    (void)EV_WHEEL;",
     "mouseW"),
    ("double speed never doubles", "mouse16.c", "> m->dthresh ? 2 : 1;", "> m->dthresh ? 1 : 1;", "mouseW"),
    ("double speed doubles the mickeys too", "mouse16.c", "moved(d, clamp(m->x + sx, m->minx, m->maxx), "
     "clamp(m->y + sy, m->miny, m->maxy), mdx, mdy, ps2", "moved(d, clamp(m->x + sx, m->minx, m->maxx), "
     "clamp(m->y + sy, m->miny, m->maxy), mdx * k, mdy * k, ps2", "mouseW"),
    ("the hardware cursor is drawn the software way", "mouse16.c", "        if (m->text_hw) {",
     "        if (0) {", "mouseH"),
    ("the speaker's pulse width is read now, not over the frame", "pc16.c",
     "    if (t->mode != 3) {                              // low until the count ends, then high",
     "    if (t->mode != 3) return pit_out(d, t) ? 65536 : 0;\n    if (0) {", "sound pwm"),
    ("port I/O takes no time", "pc16.c", "    c->steps += cost ? cost : 1;", "    (void)cost;", "sound D"),
    ("a port read sees the slice's start", "pc16.c",
     "    uint64_t pos = d->pos + (d->in_slice ? d->cpu.steps - d->slice_steps : 0);", "    uint64_t pos = d->pos;",
     "sound D"),
    ("a 16-bit client's DOS calls are reflected untranslated", "dosdpmi16.c",
     "    if (n == 0x21 && !d->dpmi->bits32) {", "    if (0) {", "pmdos"),
    ("the MS-DOS extension is not offered", "dosdpmi16.c", "        if (name && !memcmp(name, \"MS-DOS\", 7)) {",
     "        if (name && 0) {", "pmdos"),
    ("2Fh hands protected mode the real-mode DTA's segment", "dosdpmi16.c", "        if (w16_dos_dta_real()) {",
     "        if (0) {", "pmdos"),
    ("a find writes a real-mode DTA through a selector", "dosfs16.c", "    if (g_dta_real == c->real) return",
     "    if (1) return", "pmdos"),
    ("a not-present selector loads", "cpu16.c", "    if (d && d->kind == D_ABSENT) {", "    if (0) {", "pmdos"),
    ("#NP is restarted with the pushes and pops done", "dosdpmi16.c", "sp = restart ? c->fault_sp : c->r[R_SP].e",
     "sp = restart ? c->r[R_SP].e : c->r[R_SP].e", "pmdos"),
    ("a resident client's host is torn down", "dos16.c", "    if (how == DOS16_END_RESIDENT) dosdpmi16_resident(d, psp);",
     "    if (0) dosdpmi16_resident(d, psp);", "pmdos"),
    ("freeing a resident client's PSP keeps it", "dos16.c", "    if (!err) dosdpmi16_freed(d, seg);",
     "    (void)dosdpmi16_freed;", "pmdos"),
    ("0400h says a 386 on a 486", "dosdpmi16.c", "(cx & 0xFF00) | (c->cpu386 ? 3 : 4)", "(cx & 0xFF00) | 3", "pmdos"),
    ("INT 10h's buffer calls reflected from protected mode", "dosdpmi16.c", "    if (n == 0x10 && pm_video(d)) {",
     "    if (n == 0x10 && 0 && pm_video(d)) {", "pmdos"),
    ("a read into the planar window found at DS * 16 in protected mode", "dos16.c",
     "(c->real || cpu16_linear_base(c, c->sreg[S_DS], &at) == 0)", "1", "pmdos"),
    ("1687h says a 386 on a 486", "dosdpmi16.c", "(c->r[R_CX].w & 0xFF00) | (c->cpu386 ? 3 : 4)",
     "(c->r[R_CX].w & 0xFF00) | 3", "cpu"),
    ("a 386 keeps AC", "cpu16.c", "if (wd == 2) c->ac = !c->cpu386 && (v >> 18 & 1)",
     "if (wd == 2) c->ac = (v >> 18 & 1)", "cpu"),
    ("PUSHFD drops AC", "cpu16.c", "(wd == 2 ? (uint32_t)c->ac << 18 : 0)", "0", "cpu"),
    ("the JIT's PUSHFD drops AC", "jit16_x86.c", "        if (n == 4) {                                        // PUSHFD",
     "        if (0) {                                        // PUSHFD", "cpu"),
    ("a 386 runs the 486's instructions", "cpu16.c", "if (c->cpu386 && ((op >= 0xC8", "if (0 && ((op >= 0xC8", "cpu"),
    ("the display start and panning drawn as last written", "vgacard16.c",
     "    if (l->epoch == UINT64_MAX || l->epoch < e) return now;", "    if (1) return now;", "latch"),
    ("a picture in the retrace drawn with the new start", "vgacard16.c",
     "return phase >= DOS16_FRAME_NS - DOS16_VRETRACE_NS ? t - ", "return 0 ? t - ", "latch"),
    ("real mode holds IOPL clear, as a 286", "cpu16.c", "c->real || c->gpm ? 0x7FD5 : 0x0FD5", "c->real || c->gpm ? 0x0FD5 : 0x0FD5",
     "dpmitest"),
    ("the user vectors are BIOS stubs", "bios16.c", "if ((n >= 0x60 && n <= 0x67) || n >= 0xF1) continue;",
     "if (n >= 0xF1) continue;", "dpmitest"),
    ("0009h drops expand-down", "dpmi16.c", "    if (!(access & 0x08) && (access & 0x04)) d->flags |= CPU16_DF_DOWN;",
     "    if (0) d->flags |= CPU16_DF_DOWN;", "dpmitest"),
    ("000Bh hides expand-down", "dpmi16.c", "d->flags & CPU16_DF_DOWN ? 0x76 : 0x72", "0x72", "dpmitest"),
    ("LAR hides expand-down", "cpu16.c", "d->flags & CPU16_DF_DOWN ? 0x7600u : 0x7200u", "0x7200u", "dpmitest"),
    ("an expand-down segment reaches below its limit", "cpu16.c",
     "(d->kind == D_DATA || (d->kind == D_CODE && !write)) && cpu16_fits(d, off, size)) {",
     "(d->kind == D_DATA || (d->kind == D_CODE && !write)) && (d->flags & CPU16_DF_DOWN ? 1 : cpu16_fits(d, off, size))) {",
     "dpmitest"),
    ("an XMS move copies nothing", "xms16.c", "        memmove(to, from, len);", "        (void)from;", "dpmitest"),
    ("a reflected interrupt's results are lost", "dosdpmi16.c",
     "        for (int i = 0; i < 8; i++) if (i != R_SP) c->r[i].e = r[i];", "        (void)r;", "dpmitest"),
    ("an IRQ in real mode stays there", "dosdpmi16.c", "    if (!p->pmvec[n].sel) { cpu16_irq_real(c, n); return; }",
     "    if (1) { cpu16_irq_real(c, n); return; }", "dpmitest"),
    ("a routed vector reflects up to itself", "dosdpmi16.c", "        if (ROUTED[k] == n && d->dpmi->route_old[k]) {",
     "        if (0) {", "dpmitest"),
    ("a callback's registers are not given back", "dosdpmi16.c",
     "    regs_from(c, st);\n    c->sreg[S_CS] = g16(st, RS_CS);", "    c->sreg[S_CS] = g16(st, RS_CS);", "dpmitest"),
    ("an exception never reaches the program's handler", "dosdpmi16.c", "    if (!p->exc[k].sel) return -1;",
     "    return -1;", "dpmitest"),
    ("the raw switch down stays in protected mode", "dosdpmi16.c", "    set_mode(c, !to_pm);", "    set_mode(c, 0);",
     "dpmitest"),
    ("no single-step trap", "cpu16.c", "        if (tf && !c->trap_skip && (c->real || c->gpm) && !c->fault && !c->exited) step_trap(c);",
     "        (void)tf;", "loadtest"),
    ("a trap after INT n too", "cpu16.c", "        if (tf && !c->trap_skip && (c->real || c->gpm)", "        if (tf && (c->real || c->gpm)",
     "loadtest"),
    ("SGDT refused in real mode", "cpu16.c", "        if (c->real && (m.reg == 0 || m.reg == 1) && !own) {",
     "        if (0) {", "loadtest"),
    ("SGDT refused to a DPMI client", "cpu16.c", "(user || (!c->real && !own)) && m.reg <= 1", "user && m.reg <= 1", "dpmitest"),
    ("INT 13h stops the program", "bios16.c", " [0x13] = int13,", " [0x14] = int13,", "loadtest"),
    ("a floppy read ignores the head", "bios16.c", "    uint32_t lba = (cyl * g.heads + head) * g.spt + sec - 1;",
     "    uint32_t lba = cyl * g.heads * g.spt + sec - 1;", "int13test"),
    ("a floppy write is taken", "bios16.c", "    if (ah == 0x03 || ah == 0x05) return fd_answer(d, in ? 0x03 : 0x80);",
     "    if (ah == 0x05) return fd_answer(d, in ? 0x03 : 0x80);", "int13test"),
    ("the STI;HLT peek reads before IP 0", "pc16.c",
     "    if (!c->ip || cpu16_room(c, c->sreg[S_CS], c->ip - 1, 0) < 2) return 0;\n", "", "loadtest"),
    ("55h's child PSP not made current", "dos16.c", "    d->psp = seg;\n    return 0;\n}", "    return 0;\n}",
     "loadtest"),
    ("a missing disc raises no INT 24h", "dos16.c", "if (saved && !d->crit_active) return critical(",
     "if (0) return critical(", "crit"),
    ("INT 24h's Retry does not run the call again", "dos16.c",
     "c->ip = reply == 1 ? (uint16_t)(d->crit_ip - 4) : d->crit_ip;", "c->ip = d->crit_ip;", "crit"),
    ("a failed call answers not ready", "dos16.c", "if (last[i][0] == fn) return last[i][1];",
     "if (0 && last[i][0] == fn) return last[i][1];", "crit"),
    ("INT 24h's handler without the caller's registers at SS:SP", "dos16.c",
     "    c->r[R_SP].w = (uint16_t)(c->r[R_SP].w - WORLD_BYTES);\n    c->r[R_AX].w = (uint16_t)((CRIT_ALLOWED",
     "    c->r[R_AX].w = (uint16_t)((CRIT_ALLOWED", "crit"),
    ("INT 24h's Abort ends the program normally", "dos16.c", "dos16_terminate(d, 0, DOS16_END_CRITICAL);",
     "dos16_terminate(d, 0, DOS16_END_NORMAL);", "crit"),
    ("INT 24h unhooked fails without asking", "bios16.c", "    if (!d->crit_asked) {\n        char q[96];",
     "    if (1) { c->r[R_AX].w |= 3; return 0; }\n    if (!d->crit_asked) {\n        char q[96];", "critdir"),
    ("GOTO's label must follow its ':' at once", "command16.c", "for (p++; p < end && cmd_delim(*p); p++) {}",
     "p++;", "rules"),
    ("IF ERRORLEVEL's number not a byte", "command16.c",
     "uint8_t n = 0;\n        while (*a && !cmd_delim(*a)) n = (uint8_t)(n * 10",
     "unsigned n = 0;\n        while (*a && !cmd_delim(*a)) n = (unsigned)(n * 10", "rules"),
    ("IF takes one NOT", "command16.c", "while (if_word(a, \"NOT\"))", "if (if_word(a, \"NOT\"))", "rules"),
    ("IF's strings compared without case", "command16.c", "!strncmp(a, r, ln)", "!strncasecmp(a, r, ln)", "rules"),
    ("IF EXIST finds a folder", "command16.c", "    list_names(&s, 0, &names, &k);\n    free_list(names, k);\n    return k > 0;",
     "    list_names(&s, 1, &names, &k);\n    free_list(names, k);\n    return k > 0;", "rules"),
    ("IF EXIST finds no device", "command16.c", "    if (!strpbrk(last, \"?*\") && w16_dos_device(last)) return 1;\n", "",
     "rules"),
    ("a dotless pattern reaches past the dot", "dosfs16.c", "        if (!dots && strchr(name, '.')) return 0;\n", "",
     "rulesdir"),
    ("a find in no folder says file not found", "dosfs16.c", "dos_err(c, e == E_NOT_READY ? e : E_PATH);",
     "dos_err(c, e);", "rulesdir"),
    ("a find finds no device", "dosfs16.c", "const char *dev = strpbrk(pattern, \"?*\") || (c->r[R_CX].w & 0x08) ? 0 : w16_dos_device(pattern);",
     "const char *dev = 0;", "rulesdir"),
    ("58h's strategy ignored", "dos16.c", "uint8_t method = d->alloc_strategy & 0x3F;",
     "uint8_t method = 0 & d->alloc_strategy;", "memtest"),
    ("last fit splits low", "dos16.c", "if (method > 1 && pick.size > paras) {", "if (0 && pick.size > paras) {",
     "memtest"),
    ("INT 23h's RETF leaves its flags word", "dos16.c", "        c->r[R_SP].w = (uint16_t)(c->r[R_SP].w + 2);\n"
     "        if (c->flags & F_CF) {", "        if (c->flags & F_CF) {", "ctrlc"),
    ("INT 23h's STC; RETF goes on", "dos16.c", "        if (c->flags & F_CF) {\n            dos16_terminate",
     "        if (0) {\n            dos16_terminate", "ctrlc"),
    ("EXEC's child starts with AX 0", "dos16.c", "uint16_t drives = fcb_drives(fcbs[0][0], fcbs[1][0]);",
     "uint16_t drives = 0;", "ctrlc"),
    ("the first program's FCBs left blank", "dos16.c", "    dos16_tail_fcbs(d, psp, words);\n", "", "ctrlc"),
    ("INT 27h has no service", "bios16.c", "    c->r[R_AX].w = 0x3100;\n    return dos16_int21(d);",
     "    return bios16_not_implemented(d, 0x27);", "tsr27"),
    ("full speed raises the count while a port is polled", "pc16.c",
     "    if (want > cyc && steps) want = cyc + (want - cyc) * (steps > bus ? steps - bus : 0) / steps;\n",
     "    (void)steps, (void)bus;\n", "real"),
    ("a card wait passes no emulated time", "pc16.c", "    d->cpu.steps += steps;\n    d->stall_steps",
     "    d->stall_steps", "real"),
    ("a card wait passes time past the millisecond's end", "pc16.c",
     "    if (steps > d->cycles - pos) steps = d->cycles - pos;\n", "", "real"),
    ("CLI and STI called out in the program's own protected mode", "jit16_x86.c",
     "    if (o->op == 0xFA || o->op == 0xFB) return !x->outer;",
     "    if (!x->c->gpm && (o->op == 0xFA || o->op == 0xFB)) return 1;", "gpmcli"),
    ("a device window's access leaves its block", "jit16_x86.c", "    if (ended || x->pend || n > 4",
     "    if (1 || ended || x->pend || n > 4",
     "devloop"),
    ("a translated store to the card takes another register", "jit16_x86.c",
     "        struct loc r = greg(o->reg);\n        op1(e, 2, 0x8B, R9, &r); ", "        struct loc r = greg(o->reg ^ 1);\n        op1(e, 2, 0x8B, R9, &r); ",
     "voodoo"),
    ("a store to the card is the interpreter's", "jit16_x86.c", "    if (o->op == 0x89) {\n        struct loc r", "    if (0) {\n        struct loc r",
     "voodoo"),
    ("the card's frame never ends", "voodoo16.c", "    if (pc16_before(d, v->frame_end)) return; ", "    if (v->frame_end) return; ",
     "voodoo"),
    ("a swap done early is told to the program", "voodoo16.c", "    if (pending < shown) pending = shown;", "    if (shown > 99) pending = shown;",
     "voodoo"),
    ("the program sees no busy card behind a waiting swap", "voodoo16.c", "v->threaded ? wait != 0 : ", "v->threaded ? wait > 99 : ",
     "voodoo"),
    ("a program runs any number of frames ahead of the card", "voodoo16.c",
     "    if (!v->threaded || ahead(v) < HOLD_SWAPS) return 0;", "    if (1) return 0;", "voodoo"),
    ("a hold is counted and not taken", "pc16.c", "        if (d->pos < hold) {", "        if (0) {", "voodoo"),
    ("the ring's fill is told as a FIFO short of room", "voodoo16.c", "size = v->threaded ? RING : FIFO_MAX,", "size = FIFO_MAX,",
     "voodoo"),
    ("no frame is drawn ahead of the retrace", "voodoo16.c", "    if (until > v->swap_due) until = v->swap_due; ",
     "    if (0) until = v->swap_due; ", "voodoo"),
    ("writes with no command behind them leave the render thread asleep", "voodoo16.c",
     "static void kick(struct voodoo16 *v) {\n", "static void kick(struct voodoo16 *v) {\n    if (v->threaded) return;\n", "voodoo"),
    ("5Ah answers an error", "dos16.c", "    if (attr & ~0x27) return fail(d, E_ACCESS);", "    if (attr | 1) return fail(d, 1);",
     "tmpfile"),
    ("5Ah adds no '\\'", "dos16.c", "    if (!sep) *tail++ = '\\\\';\n", "", "tmpfile"),
    ("5Ah tries a taken name again", "dos16.c", "tries < 1000; tries++, t++)", "tries < 1000; tries++)", "tmpfile"),
    ("a picture is taken when asked, not at the retrace", "pc16.c", "    d->pic_due = retrace_start(pc16_now_ns(d));",
     "    (void)retrace_start;\n    d->pic_due = pc16_now_ns(d);", "midframe"),
    ("reduce flicker holds a retrace too few", "dos16.h", "#define DOS16_STEADY_HOLD 3", "#define DOS16_STEADY_HOLD 2", "steady"),
    ("reduce flicker waits for a pixel to settle", "dos16.c", "        k->gone[i] = (uint8_t)g; \\\n",
     "        k->gone[i] = (uint8_t)(g > 1 ? 1 : g); \\\n", "steady"),
    ("reduce flicker's Auto never finds one", "dos16.c", "    return k->found;\n}\n#undef STEADY", "    return k->found = 0;\n}\n#undef STEADY",
     "steady"),
    ("reduce flicker's Auto takes any change for a blink", "dos16.c", "k->back * 8ull >= k->went * 7ull", "1", "steady"),
    ("reduce flicker's Auto judges while the mouse moves", "dos16.c", "    int moved = d->mouse_moved;", "    int moved = 0;", "steady"),
    ("a locked mouse's motion is not told to reduce flicker", "mouse16.c", "    if (dx || dy) d->mouse_moved = 1;\n", "", "steady"),
    ("reduce flicker's Auto counts no returns", "dos16.c", "k->back_pics >= DOS16_STEADY_PICS / 8 && k->back * 8ull >= k->went * 7ull",
     "1", "steady"),
    ("a CD-ROM drive takes a file made", "dosfs16.c", "return !e && creating && w16_drive_is_cd(f[0]) ? E_ACCESS : e;",
     "return e;", "cdro"),
    ("a CD-ROM drive's file opens to write", "dosfs16.c", "    if (writes && w16_dos_writable(dos)) return -E_ACCESS;\n",
     "", "cdro"),
    ("a CD-ROM drive's file deleted", "dosfs16.c",
     "if ((ah == 0x3A || ah == 0x41 || (ah == 0x43 && (c->r[R_AX].w & 0xFF) == 1)) && w16_drive_is_cd(full[0]))",
     "if (0)", "cdro"),
    ("an FCB deletes a CD-ROM drive's file", "fcb16.c", "i < n && !(drv && w16_drive_is_cd(drv)); i++)",
     "i < n && !(drv && 0); i++)", "cdro"),
    ("INT 27h keeps DX's bytes rounded down", "bios16.c", "(uint16_t)((c->r[R_DX].w + 15u) >> 4)",
     "(uint16_t)(c->r[R_DX].w >> 4)", "tsr27"),
    ("the caller's stack kept at EXEC only", "dos16.c",
     "    int saved = c->real && d->psp >= DOS16_FIRST_MCB && d->psp < DOS16_MEM_TOP - 0x10 && ah != 0x4C",
     "    int saved = 0 && d->psp >= DOS16_FIRST_MCB && d->psp < DOS16_MEM_TOP - 0x10 && ah != 0x4C", "loadtest"),
    ("a freed selector popped faults", "cpu16.c", "c->freed_null && s != S_SS", "0 && s != S_SS", "dpmitest"),
    ("a DOS client's store through a code selector faults", "cpu16.c",
     "(d->kind == D_CODE && c->code_writes && !c->real && !c->gpm)",
     "(d->kind == D_CODE && c->code_writes && 0)", "dpmitest"),
    ("a DOS call's buffer through a code selector is refused", "cpu16.c",
     "sel_desc(c, sel);\n    uint8_t *p = d && (d->kind == D_DATA || (d->kind == D_CODE && (!write || writable(c, d)))) && len",
     "sel_desc(c, sel);\n    uint8_t *p = d && (d->kind == D_DATA || (d->kind == D_CODE && (!write || (writable(c, d) && 0)))) && len", "dpmitest"),
    ("the DOS host leaves code selectors read-only", "dosdpmi16.c", "    c->code_writes = 1;", "    c->code_writes = 0;",
     "dpmitest"),
    ("selector 40h is no selector", "cpu16.c", "    if ((sel & 0xFFFC) == 0x40 && c->gdt40) return c->gdt40;\n", "",
     "dpmitest"),
    ("string I/O moves nothing", "cpu16.c", "        string_op(c, &in, op);\n        return;\n    case 0x70:",
     "        ip_add(c, 0);\n        return;\n    case 0x70:", "gfx1"),
    ("EMS maps a page without copying the frame's back", "ems16.c", "    flush(d, p);\n    if (page == 0xFFFF)",
     "    if (page == 0xFFFF)", "ems"),
    ("EMM386's name is not at offset 0Ah", "ems16.c", "'E', 'M', 'M', 'X', 'X', 'X', 'X', '0'",
     "'E', 'M', 'M', 'X', 'X', 'X', 'X', '1'", "ems"),
    ("57h leaves the frame showing the old bytes", "ems16.c", "        else reload(d, p);", "        else (void)reload;",
     "ems"),
    ("57h's exchange writes the frame's stale page back", "ems16.c", "        if (covered) flush(d, p);",
     "        if (covered || 1) flush(d, p);", "ems"),
    ("a restored file reads from its start", "dosfs16.c", "        g_files[i] = (struct dosfile){ rfd, wfd, (off_t)pos, host };",
     "        g_files[i] = (struct dosfile){ rfd, wfd, 0, host };", "snap"),
    ("video memory is not restored", "vbe16.c", "            else snap16_get(r, g_vram.lfb + at, 4096);",
     "            else r->at += 4096;", "snap"),
    ("the OPL3 restarts silent", "dossnap16.c", "    sb16_snap_save(d, w);", "    snap16_tag(w, \"OPL3\");\n    snap16_u32(w, 0);",
     "snap"),
    ("a zero page keeps what was there", "lin16.c",
     "            if (zero) { if (!zero_page(g_lin.base + off + at, n)) memset(g_lin.base + off + at, 0, n); }",
     "            if (zero) { }", "snap"),
    ("a picture asked for before the save is drawn where the saver's window was", "dossnap16.c",
     "    d->pic_to = 0;  ", "    d->pic_to = (struct dos16_screen *)16;  ", "snap"),
    ("a grey console is a title", "pic16.c", "score >= TITLE_SCORE &&", "", "picture"),
    ("a moving picture is a title", "pic16.c", "p->still >= 2 &&", "", "picture"),
    ("the goodbye is the scene", "pic16.c", "    if (p->before.px) return &p->before;\n",
     "    if (p->now.px && p->now.score) return &p->now;\n", "picture"),
    ("the shell is not restored", "command16.c", "        *x = load_shell(r, 0);\n        if (*x) x = &(*x)->next;",
     "        struct dos16_shell *t = load_shell(r, 0);\n        if (t) free_shell(t);\n        (void)x;", "snap"),
    ("a DPMI client's interrupts go nowhere after a restore", "dossnap16.c",
     "    c->intr = snap16_ru32(r) ? dosdpmi16_int : 0;", "    c->intr = (snap16_ru32(r), (cpu16_int_fn)0);", "snapdpmi"),
    ("XMS reports the whole arena, not the cap", "xms16.c",
     "static uint32_t free_kb(const struct dos16 *d) { return dos16_ext_room(d) >> 10; }",
     "static uint32_t free_kb(const struct dos16 *d) { (void)d; return lin16_free_bytes() >> 10; }", "memcap"),
    ("real mode's POPF clears V86's IOPL", "cpu16.c", "if (c->real) return cpu16_real_flags(c, (uint16_t)v);",
     "if (c->real) return (uint16_t)((v & 0x7FD5) | 0x0002);", "v86"),
    ("MOV EAX,CR0 stops the program", "cpu16.c", "                c->r[r].e = 0x00000011;",
     "                cpu16_set_fault(c, FAULT_HLT, \"cr0\");", "v86"),
    ("a real-mode load resets the limit", "cpu16.c", "    slot->base = 0;\n    slot->kind = D_DATA;",
     "    slot->base = 0;\n    slot->limit = 0xFFFF;\n    slot->kind = D_DATA;", "unreal"),
    ("clearing PE leaves the program's descriptors", "cpu16.c", "        c->gpm = 0;\n        c->real = 1;\n",
     "        c->gpm = 0;\n        c->real = 1;\n        for (int s = 0; s < CPU16_SREGS; s++) c->rm[s].limit = 0xFFFF;\n",
     "unreal"),
    ("a changed limit keeps the translations", "cpu16.c",
     "        if (c->jit) jit16_real_limits(c);         // translated real mode compiled the old limits in",
     "        (void)0;", "unreal"),
    ("a translated load reaches the arena's end", "jit16_x86.c", "    if (reach >= x->c->lin_size) {",
     "    if (1) {", "unreal"),
    ("a real-mode #GP is no INT 0Dh", "pc16.c", "c->fault == FAULT_GP && c->fault_limit ? 0x0D : -1;", "-1;", "unreal"),
    ("a real-mode undefined opcode is no INT 6", "pc16.c", "int vec = c->fault == FAULT_UD ? 6 : ", "int vec = ", "unreal"),
    ("an unhooked INT 6 runs the BIOS's stub", "pc16.c", "    if (c->real && vec >= 0 && !bios16_vector_default(d, (uint8_t)vec)) {",
     "    if (c->real && vec >= 0) {", "stop"),
    ("a hardware interrupt skips the program's IDT", "dosdpmi16.c",
     "    if (c->gpm) { cpu16_irq_gpm(c, n); return; }", "    if (c->gpm) return;", "rawpm"),
    ("an exception's error code is not pushed", "cpu16.c",
     "    if (err >= 0) pushw(c, w, (uint32_t)err);", "    (void)err;", "rawpm"),
    ("a 286 gate pushes a 386 frame", "cpu16.c", "    int big = type & 8, w", "    int big = 1, w", "rawpm"),
    ("an interrupt gate leaves IF set", "cpu16.c", "(type & 1) ? 0 : F_IF", "(type & 1) ? 0 : 0", "rawpm"),
    ("LLDT's table is never read", "cpu16.c", "        base = c->ldt.lin;\n        limit = c->ldt.limit;",
     "        base = c->gdtr.base;\n        limit = c->gdtr.limit;", "rawpm"),
    ("IRETD never enters V86 mode", "cpu16.c", "    if (o32 && (fl & 0x20000) && c->cpl == 0) { vm_enter(",
     "    if (0) { vm_enter(", "v86mon"),
    ("an interrupt inward keeps the outer stack", "cpu16.c", "    int inner = !(t[5] & 4) && dpl < c->cpl;",
     "    int inner = 0;", "v86mon"),
    ("V86 mode's INT n ignores IOPL", "cpu16.c", "    if (c->vm && form_n && iopl(c) < 3)",
     "    if (0 && c->vm && form_n && iopl(c) < 3)", "v86mon"),
    ("PUSHF in V86 mode ignores IOPL", "cpu16.c", '        if (c->vm && iopl(c) < 3) { gp0(c, "PUSHF',
     '        if (0) { gp0(c, "PUSHF', "v86mon"),
    ("CLI and STI ignore IOPL", "cpu16.c", "{ return !(c->vm || c->gpm) || c->cpl <= iopl(c); }", "{ return (void)c, 1; }",
     "v86mon"),
    ("the I/O bitmap is never read", "cpu16.c", "    if (!c->vm && !(c->gpm && c->cpl > iopl(c))) return 1;",
     "    return 1;", "v86mon"),
    ("a ring-0 selector loads at ring 3", "cpu16.c",
     "    if (s == S_SS ? rpl != c->cpl || dpl != c->cpl : !(code && (acc & 4)) && dpl < eff) {",
     "    if (s == S_SS ? rpl != c->cpl || dpl != c->cpl : eff > 3) {", "v86mon"),
    ("INT n ignores its gate's DPL", "cpu16.c",          # the present gate's check, not the absent one's above it
     "return -1;\n    if (soft && (e[5] >> 5 & 3u) < c->cpl) {", "return -1;\n    if (0 && soft) {", "v86mon"),
    ("a call gate copies no parameters", "cpu16.c", "        for (unsigned i = params; i-- > 0;) pushw(c, w, arg[i]);",
     "        (void)arg;", "v86mon"),
    ("RETF outward keeps a ring-0 DS", "cpu16.c", "    gpm_set_cs(c, e, cs, ip);\n    gpm_outward(c);\n}",
     "    gpm_set_cs(c, e, cs, ip);\n}", "v86mon"),
    ("IRET outward keeps a ring-0 DS", "cpu16.c", "    if (outward) gpm_outward(c);", "    (void)outward;", "v86mon"),
    ("V86 mode's segment registers outlive it", "cpu16.c",
     "                pushw(c, w, seg[i]);\n                gpm_null(c, segs[i], 0);",
     "                pushw(c, w, seg[i]);", "v86mon"),
    ("an IRQ in V86 mode skips the IDT", "cpu16.c", "    if (c->vm) cpu16_irq_gpm(c, n);\n    else interrupt_real(c, n);",
     "    interrupt_real(c, n);", "v86mon"),
    ("a program ending in V86 mode leaves the CPU there", "dos16.c",
     "owns_linear(d, psp, c->idtr.base)) cpu16_set_real(c, 1);", "owns_linear(d, psp, c->idtr.base)) (void)0;", "v86end"),
    ("V86 mode's CLI and STI are translated", "jit16_x86.c", "    if (x->vm && (op == 0xFA ||",
     "    if (0 && x->vm && (op == 0xFA ||", "v86mon"),
    ("an outer ring's CLI is translated", "jit16_x86.c", "return !x->outer;", "return 1;", "pgjit"),
    ("the TLB probe compares a byte of the page", "jit16_x86.c", "b1(e, 0x3B); tlb_field(e, RCX, 0);",
     "b1(e, 0x3A); tlb_field(e, RCX, 0);", "pgjit"),
    ("a translated store at ring 3 is ring 0's", "jit16_x86.c", "    x->user = c->cpl == 3;", "    x->user = 0;",
     "pgjit"),
    ("a translated store leaves D clear", "jit16_x86.c", ": (write ? CPU16_TLB_SW | CPU16_TLB_D : 0));",
     ": (write ? CPU16_TLB_SW : 0));", "pgjit"),
    ("a translated access crosses a page in one frame", "jit16_x86.c",
     "    if (size > 1) {\n        b1(e, 0x89); b1(e, 0xC1);", "    if (0) {\n        b1(e, 0x89); b1(e, 0xC1);", "pgjit"),
    ("blocks chain across pages under paging", "jit16.c", "    if ((a->mode & JIT_MODE_PG) && (a->cs_d.lin",
     "    if (0 && (a->mode & JIT_MODE_PG) && (a->cs_d.lin", "pgjit"),
    ("a CR3 load keeps the jump cache", "cpu16.c", "    cpu16_desc_changed(c);                         // the fetch window",
     "    c->fetch_gen = c->desc_gen - 1;                         // the fetch window", "pgjit"),
    ("V86 mode's entry forgets the selectors it leaves", "cpu16.c", "    if (c->jit) jit16_seen_regs(c);",
     "    (void)0;", "pgjit"),
    ("c->jseg ignores the mode", "jit16.c", "|| c->jseg_mode != mode) {", "|| 0) {", "pgjit"),
    ("INVLPG keeps the jump cache", "cpu16.c", "            jit16_invlpg(c, lin);                        // and the jump cache's slots for it",
     "            (void)lin;", "pgjit"),
    ("16-bit translated code ignores paging", "jit16_x86.c",
     "    if (x->pg) {                                            // linear under paging",
     "    if (0) {                                            // linear under paging", "pgjit"),
    ("32-bit translated code ignores paging", "jit16_x86.c", "    if (x->pg) pg_probe(x, size, write);", "    (void)0;",
     "pgjit"),
    ("a faulting call-out is not counted", "jit16.c",
     "    if (c->fault || c->exited) { j->st.callout_exit++; return 1; }\n    if (c->cut || c->ip != next",
     "    if (c->fault || c->exited) { j->st.callout_exit++; return 2; }\n    if (c->cut || c->ip != next", "pgjit"),
    ("CONFIG.SYS is never read", "command16.c", "        read_config(d, sh);", "        (void)read_config;", "devcfg"),
    ("every menu block's drivers load", "command16.c", "            take = (m == 6 &&", "            take = 1 || (m == 6 &&",
     "devcfg"),
    ("DEVICEHIGH's options before its = drop it", "command16.c",
     "            while (*p == '/' || !strncasecmp(p, \"SIZE=\", 5)) {", "            while (0) {", "devcfg"),
    ("EMM386 loads beside our own", "command16.c", "        if (driver_is(p, \"EMM386.EXE\") && (d->ems || d->cpu.v86)) {",
     "        if (0) {", "devemm"),
    ("a driver's INIT is never called", "command16.c", "    if (r == R_DEVINIT) c->ip = DEVINIT_ENTRY;",
     "    (void)0;", "devld"),
    ("INIT gets no command line", "dos16.c", "    wr16(d, r + RQ_ARGS, args_off);", "    wr16(d, r + RQ_ARGS, args_off & 0);",
     "devcfg"),
    ("an installed driver is never linked in", "dos16.c", "    wr16(d, nul, 0);\n    wr16(d, nul + 2, seg);",
     "    (void)nul;", "devcfg"),
    ("upper memory holds RAM during INIT", "dos16.c",
     "    if (!d->ems) cpu16_set_mmio(&d->cpu, CPU16_MMIO_BUS, UMA_LO, UMA_LEN);", "", "devcfg"),
    ("upper memory stays an empty bus after INIT", "dos16.c", "    cpu16_set_mmio(&d->cpu, CPU16_MMIO_BUS, 0, 0);",
     "", "devcfg"),
    ("the BIOS refuses its block move", "bios16.c", "    case 0x87: return block_move(d);",
     "    case 0x87: (void)block_move; bios16_ret_flag(d, F_CF, 1); return 0;", "bmove"),
    ("V86 code's FLAGS drop the monitor's IOPL", "cpu16.h",
     "    if (c->vm) return (uint16_t)((f & 0x4FD5) | 0x0002 | (c->flags & 0x3000));", "", "pgmon"),
    ("paging is never on", "cpu16.c", "    c->pg = (uint8_t)on;", "    c->pg = 0;", "pgmon"),
    ("a CR3 load keeps the TLB", "cpu16.c", "            if (n == 3) cpu16_tlb_flush(c);", "            (void)0;", "pgmon"),
    ("a not-present page raises nothing", "cpu16.c", "    if (!(e2 & 1)) return err;", "    if (0) return err;", "pgmon"),
    ("#PF leaves CR2 alone", "cpu16.c", "    c->cr2 = lin;\n}", "}", "pgmon"),
    ("a directory entry's A is never set", "cpu16.c", "    if (!(e1 & 0x20)) pde[0] |= 0x20;", "    if (0) pde[0] |= 0x20;",
     "pgmon"),
    ("a table entry's A and D are never set", "cpu16.c", "    if (!(e2 & 0x20) || (write && !(e2 & 0x40))) pte[0]",
     "    if (0) pte[0]", "pgmon"),
    ("D is set by a read", "cpu16.c", "(write ? 0x40 : 0)", "0x40", "pgmon"),
    ("ring 3 writes a ring-0 page", "cpu16.c", "    if (user ? !(perm & TLB_UR)", "    if (0 ? !(perm & TLB_UR)", "pgmon"),
    ("a bounce buffer is never written back", "cpu16.c", "    if (!b->back || !c->pg) return;", "    return;", "pgmon"),
    ("a host call's absent page raises nothing", "cpu16.c",
     "            if (c->in_bop) pg_fault(c, a, e | (c->vm || c->cpl == 3 ? 4u : 0));", "            (void)0;", "pgmon"),
    ("a host call's store leaves D clear", "cpu16.c",
     "    if (d->flags & CPU16_DF_LIN) return cpu16_linear_ptr_rw(c, d->lin + off, size, write);",
     "    if (d->flags & CPU16_DF_LIN) return cpu16_linear_ptr_rw(c, d->lin + off, size, 0 && write);", "pgmon"),
    ("a mode set leaves nothing to replay", "bios16.c",
     "    d->cpu.flags |= F_CF;                              // the guest half has a mode to set", "", "v86mon"),
    ("a mode's register writes are the last mode set's, whoever asks", "vgacard16.c", "    if (key != of) {",
     "    if (i ? of < 0 : key != of) {", "modenest"),
    ("a call past 6Ch stops the program", "dos16.c", "        if (ah > 0x6C) { c->r[R_AX].w &= 0xFF00; return 0; }",
     "        (void)0;", "dosint"),
    ("INT 1, 3 and 4 left at the BIOS's F000h", "dos16.c", "intret[i] * 4u + 2, DOS16_IO_SEG);",
     "intret[i] * 4u + 2, 0xF000);", "dosint"),
    ("a name past 8.3 not cut to open it", "dosfs16.c", "else if (!cut83(name, cut) ||",
     "else if (1 || !cut83(name, cut) ||", "filetest"),
    ("a pattern past 8.3 not cut", "dosfs16.c", "    if (pn > max && nn <= max) pn = max; ", "    (void)max; ", "filetest"),
    ("a find's long pattern not cut", "dosfs16.c", "if (strlen(last) < sizeof pattern || !cut83(last, pattern))",
     "", "filetest"),
    ("a name past 8.3 created over its cut", "dosfs16.c", "            if (last && creating) snprintf(",
     "            if (last && creating && !cut83(name, cut)) snprintf(", "filetest"),
    ("5Fh succeeds with no redirector", "dos16.c", "static int f5f(struct dos16 *d) { return fail(d, E_FUNC); }",
     "static int f5f(struct dos16 *d) { return ok(d); }", "dosint"),
    ("DOSMGR's callouts unanswered", "dosdpmi16.c",
     "    if (ax == 0x1607 && c->r[R_BX].w == 0x0015 && dos16_dosmgr_callout(d) == 0) return 0;\n", "", "dosint"),
    ("the list of lists away from 26h", "dos16.c", "    d->cpu.r[R_BX].w = 0x26;",
     "    d->cpu.r[R_BX].w = 0x36;\n    d->cpu.sreg[S_ES]--;", "dosint"),
    ("the SFT one block", "dos16.c", "    wr16(d, at(DOS16_DATA_SEG, DOS16_SFT_OFF), DOS16_SFT2_OFF);",
     "    wr16(d, at(DOS16_DATA_SEG, DOS16_SFT_OFF), 0xFFFF);", "dosint"),
    ("the FCBs' block at 1Ah is a full SFT block", "dos16.c",
     "    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x1A), DOS16_FCBS_OFF);",
     "    wr16(d, at(DOS16_DATA_SEG, DOS16_LOL_OFF + 0x1A), DOS16_SFT2_OFF);", "dosint"),
    ("every open of a device shares its entry", "dos16.c", "        int sft = sft_take(d, kind, 0, name);",
     "        int sft = kind == DOS16_SFT_CON ? SFT_CON : SFT_AUX;", "dosint"),
    ("the SFT's mirror never written", "dos16.c", "    if (sft < 0 || sft >= DOS16_FILES) return;\n    uint32_t a",
     "    if (1) return;\n    uint32_t a", "dosint"),
    ("the CDS never written", "dos16.c", "    for (int k = 0; k < 26; k++) {\n        uint8_t *e = dos16_lin(",
     "    for (int k = 0; k < 0; k++) {\n        uint8_t *e = dos16_lin(", "dosint"),
    ("a CHDIR leaves the CDS as it was", "dos16.c",
     "    if (d->cds_gen != w16_dos_folders_gen() && !c->fault) cds_sync(d);", "    (void)0;", "dosint"),
    ("the mouse's byte without 64h's bit 5", "pc16.c", "(d->kbc.obf && d->kbc.out_aux ? 0x20 : 0)", "0",
     "ps2aux"),
    ("A7h holds back none of the mouse's bytes", "pc16.c",
     "return k->an && !(k->cmd_byte & 0x20); }", "return k->an != 0; }", "ps2aux"),
    ("the mouse answers F2h with no ID", "mouse16.c", "    case 0xF2: r[1] = 0x00; n = 2; break;",
     "    case 0xF2: break;", "ps2aux"),
    ("no PS/2 mouse in the equipment word", "bios16.c", "? 0x0027 : 0x0026);", "? 0x0023 : 0x0022);", "ps2aux"),
    ("no INT 15h C0h", "bios16.c", "    case 0xC0:                                                  // ES:BX",
     "    case 0x1C0:                                                 // ES:BX", "ps2aux"),
    ("an unlocked pointer's PS/2 counts are INT 33h's mickeys", "mouse16.c",
     "(ny - m->y) * m->ratio_y / 8, pdx, pdy);", "(ny - m->y) * m->ratio_y / 8, (nx - m->x) * m->ratio_x / 8 + 0 * pdx, "
     "(ny - m->y) * m->ratio_y / 8 + 0 * pdy);", "mouseP"),
    ("the BIOS's IRQ 12 takes no packet from the 8042", "bios16.c",
     "        0xE4, 0x60,                                               // in al,60h: the mouse's byte",
     "        0xB0, 0x00,                                               // in al,60h: the mouse's byte", "mouse"),
    ("the 8042 ignores 20h", "pc16.c", "    case 0x20: answer = k->cmd_byte; break;", "    case 0x20: break;", "dosint"),
    ("a disabled keyboard's 8042 raises IRQ 1", "pc16.c", "        if ((k->cmd_byte & 0x11) == 0x01) pc16_irq(d, 1);",
     "        if (k->cmd_byte & 0x01) pc16_irq(d, 1);", "dosint"),
    ("maxalloc 0 loads low", "dos16.c", "    int high = !m->com && m->maxalloc == 0;", "    int high = 0;", "dosint"),
    ("Windows' start-up broadcast unanswered", "dosdpmi16.c", "    if (ax == 0x1605) dos16_emm_win_start(d);",
     "    if (0) dos16_emm_win_start(d);", "emmwin"),
    ("EMMXXXX0 claims no IOCTL read", "dos16.c", "? 0xC0C0 : 0x80C0;", "? 0x80C0 : 0x80C0;", "emmwin"),
    ("no Global EMM Import", "dos16.c", "? ems16_ioctl_read(d, buf, n) : -1;", "? -1 : -1;", "emmwin"),
    ("EMS answers while Windows has the machine", "ems16.c", "    if (!c->v86) return done(c, E_INTERNAL);",
     "    if (0) return done(c, E_INTERNAL);", "emmwin"),
    ("a process ending switched out leaves V86 mode off", "dos16.c", "    if (d->emm_switch_psp == psp && c->real) {",
     "    if (0) {", "emmwin"),
    ("the switch back reloads no frame", "ems16.c", "    else for (unsigned p = 0; p < NPHYS; p++) reload(d, p);",
     "    else (void)0;", "emmwin"),
    ("the SDA is never read", "dos16.c", "    sda_in(d);\n    if (c->fault) return -1;",
     "    (void)sda_in;\n    if (c->fault) return -1;", "dosvm"),
    ("the SDA's PSP is not taken", "dos16.c", "d->psp = (uint16_t)(s[SDA_PSP] | s[SDA_PSP + 1] << 8);", "(void)0;", "dosvm"),
    ("COMSPEC's file does not open", "dos16.c", "!(mode & 7) && !strcasecmp(name, DOS16_COMSPEC)) {",
     "!(mode & 7) && 0) {", "dosvm"),
    ("COMSPEC's file can be written", "dos16.c", "        if (writing) return fail(d, E_ACCESS);\n", "", "dosvm"),
    ("non-contiguous frames read as contiguous", "cpu16.c", "        else if (p != first + done) contiguous = 0;",
     "        else (void)0;", "pgmon"),
    ("a refused load leaves its answer in the register", "cpu16.c", "    memcpy(c->r, c->fault_r, sizeof c->r);\n",
     "", "pgmon"),
    ("a refused store leaves ADC's carry", "cpu16.c", "        if (c->fault) c->fault_flags = flags;",
     "        if (c->fault) c->fault_flags = flags ^ flags ^ c->flags;", "pgmon"),
    ("a mode set needs all of text memory's pages at once", "bios16.c",
     "    return d->cpu.pg && vga16_mode_clears(mode, &seg, &fill);",
     "    return d->cpu.pg > 1 && vga16_mode_clears(mode, &seg, &fill);", "pgmon"),
    ("opening plane 2 for graphics writes over the font", "vgacard16.c", "    if (p == 1 && !had && was) for",
     "    if (p == 1 && !had && was < 2) for", "fonts"),
    ("the instance data is a copy the driver never reads", "mouse16.c",
     "    memcpy(&d->mouse, p, VM_STATE);\n    return 0;", "    return 0;", "mousewin"),
    ("1605h chains nothing", "mouse16.c", "    if (AX == 0x1605) win_start(d);", "    if (AX == 0x1605) (void)win_start;",
     "mousewin"),
    ("1607h answered without Windows", "mouse16.c", "BX == 0x000C && d->mouse.win)", "BX == 0x000C)", "mousewin"),
    ("a windowed box's click comes without a move", "mouse16.c",
     "    m->events |= EV_MOVE;                             // with every event, as MOUSE.COM's", "", "mousewin"),
    ("a press is taken after the motion that followed it", "mouse16.c",
     "    uint64_t since = m->move_ms;                      // one stretch of time, whatever pieces it comes in",
     "    uint64_t since = m->move_ms;\n    for (int i = 1; i < m->npend; i++) { m->pend_bx[0] += m->pend_bx[i]; "
     "m->pend_by[0] += m->pend_by[i]; m->pend_bx[i] = m->pend_by[i] = 0; }", "mousewin"),
    ("Windows that died is still running for the mouse", "dos16.c", "    mouse16_win_died(d, psp);\n", "", "mousewin"),
    ("the 8042's F4h leaves the BIOS's handler off", "mouse16.c", "        m->ps2_deaf = 0;\n", "", "mousewin"),
    ("EGA.SYS's INT 10h calls stop the program", "bios16.c", "[0xF0 ... 0xF7] = v_absent, ", "", "mousewin"),
    ("REP MOVSB moves SI on before its store can fault", "cpu16.c",
     "            wrw(c, S_ES, di, w, rdw(c, src, si, w));",
     "            uint32_t v = rdw(c, src, si, w);\n            idx_add(c, in, R_SI, step);\n"
     "            wrw(c, S_ES, di, w, v);\n            idx_add(c, in, R_SI, c->fault ? 0 : -step);", "pgmon"),
    ("code is fetched by physical address", "cpu16.c", "    if (c->pg) {                                       // paging: the page IP",
     "    if (0) {                                       // paging: the page IP", "pgmon"),
    ("DOS reads buffers by physical address", "cpu16.c",
     "    if (__builtin_expect(c->pg, 0)) return len ? pg_span(c, lin, len, write, 0, 0, 0) : 0;", "    (void)write;",
     "pgmon"),
    ("a reloaded selector or far transfer keeps its translations", "cpu16.c",
     "        gpm_hidden(c, s, was_sel, &was);\n        if (c->jit)", "        (void)was;\n        (void)was_sel;\n        if (c->jit)",
     "gpmjit"),
    ("the memo answers for a rewritten entry", "jit16.c", "    if (!m->used || m->raw != raw ||", "    if (!m->used ||",
     "gpmjit"),
    ("the cheap clock comparison takes in its border", "pc16.c", "pos * 1000000ull < (ns - ms) * d->cycles", "pos * 1000000ull <= (ns - ms) * d->cycles",
     "real"),
    ("the x87's data selector is CS's", "jit16_x86.c", "            x->owe.seg = (uint8_t)o->seg;\n",
     "            x->owe.seg = S_CS;\n", "gpmjit"),
    ("the memo outlives its generation", "jit16.c", " || m->gen != c->desc_gen) return 0;", ") return 0;", "gpmjit"),
    ("the memo is made after a load that bumped", "jit16.c",
     "    if (!j->seen || !j->seen_live || j->seen_gen != c->desc_gen) return;", "    if (!j->seen) return;", "gpmjit"),
    ("a selector's seen descriptor is never compared", "jit16.c",
     "    if (e->d.kind != JSEEN_MANY && cpu16_same_hidden(&e->d, d)) return 1;", "    return 1;", "gpmjit"),
    ("a new generation's registers are not seen", "jit16.c",
     "        for (int r = 0; r < CPU16_SREGS; r++)\n            (void)seen_same(", "        for (int r = 0; r < 0; r++)\n            (void)seen_same(",
     "gpmjit"),
    ("PUSHFD drops IOPL", "jit16_x86.c", "x->real || x->c->gpm ? 0x7FD5 : 0x0FD5", "x->real ? 0x7FD5 : 0x0FD5",
     "gpmjit"),
    ("a translated MOV SS holds back a later trap", "jit16.c", "        c->trap_skip = 0;                // SS's",
     "                                         // SS's", "gpmjit"),
    ("a 32-bit block runs on past a DS that changed", "jit16.c", "            c->ip = next;\n            return 3;",
     "            c->ip = next;\n            return 0;", "gpmjit"),
    ("a lookup enters past the bases' loads", "jit16.c", "    return b ? b->code + b->reseg : 0;",
     "    return b ? b->code + b->body : 0;", "gpmjit"),
    ("a reloaded selector is skipped in the program's own tables", "jit16_x86.c", "    if (x->b16 && !x->c->gpm) {",
     "    if (x->b16) {", "gpmjit"),
    ("a far transfer's stack work in a block keeps the old SP", "jit16.c",
     "    if (c->jseg_ss_big) c->r[R_SP].e = sp;\n    else c->r[R_SP].w = (uint16_t)sp;\n}",
     "    (void)c;\n    (void)sp;\n}", "gpmjit"),
    ("a far site outlives its generation", "jit16.c", "site->ip == off && site->gen == c->desc_gen &&",
     "site->ip == off &&", "pgjit"),
    ("a far site goes into a dropped block", "jit16.c", "site->ssbig == ssbig && site->drops == j->drops &&",
     "site->ssbig == ssbig &&", "gpmjit"),
    ("a far site outlives an INVLPG", "jit16.c", " && site->invlpgs == j->invlpgs &&", " &&", "pgjit"),
    ("a far site does not read CS's entry", "jit16.c", "    return now == raw;", "    return now == raw || 1;", "gpmjit"),
    ("a far site reads the GDT for an LDT's selector", "jit16.c", "(ldt ? c->ldt.lin : c->gdtr.base) + at",
     "c->gdtr.base + at", "gpmjit"),
    ("a far site reads past its table's limit", "jit16.c",
     "at + 7 > (ldt ? c->ldt.limit : c->gdtr.limit) || cpu16_bounce_live", "cpu16_bounce_live", "gpmjit"),
    ("a far site forgets the offset", "jit16.c", "site->sel == sel && site->ip == off &&", "site->sel == sel &&",
     "gpmjit"),
    ("a far CALL called out of a block pushes no return", "cpu16.c", "    if (op == 0x9A) gpm_call(c, 0, sel, off);",
     "    if (op == 0x9A) gpm_far(c, sel, off);", "gpmjit"),
    ("a refused load in a block goes on", "jit16.c",
     "        if (cpu16_gpm_sreg(c, s, (uint16_t)sel) < 0) { j->st.sreg_declined++; return 2; }",
     "        if (cpu16_gpm_sreg(c, s, (uint16_t)sel) < 0) { j->st.sreg_declined++; }", "gpmjit"),
    ("IN's value is dropped", "cpu16.c", "    if (!out) reg_set(c, R_AX, w, v);\n    return 1;\n}\n\nvoid cpu16_popf",
     "    (void)v;\n    return 1;\n}\n\nvoid cpu16_popf", "gpmjit"),
    ("an overlap copied the wrong way is memmove()'s", "cpu16.c", "(back ? dp < sp : dp > sp)", "(back ? dp > sp : dp < sp)",
     "gpmjit"),
    ("a translated POPF that sets TF runs on", "jit16_x86.c",
     "        leave_if_tf(x, R9, 0);\n        return 1;\n    }\n    if (!pop_slot(x, 0, 0, 2)) return 0;",
     "        return 1;\n    }\n    if (!pop_slot(x, 0, 0, 2)) return 0;", "gpmjit"),
    ("Windows' idle call is not heeded", "cpu16.c", "c->r[R_AX].w == 0x1689 && c->wait_skip",
     "c->r[R_AX].w == 0x1689 && 0", "pmidle"),
    ("any INT 2Fh in protected mode is an idle call", "cpu16.c", "c->r[R_AX].w == 0x1689 && c->wait_skip",
     "c->wait_skip", "pmidle"),
    ("a host stub's BOP is not counted", "jit16.c", "    c->steps += 1 - done;", "    c->steps -= done;", "pmloop"),
    ("a host stub's BOP leaves the block", "jit16.c", "    if (host_stub(c, j, done)) {",
     "    if (0 && host_stub(c, j, done)) {", "pmloop"),
    ("a selector's memo outlives its descriptor", "jit16.c", "m->sel != sel || m->gen != c->desc_gen", "m->sel != sel",
     "pmloop"),
    ("TF runs translated", "jit16.c", "((c->real || c->gpm) && (c->flags & F_TF))", "(c->real && (c->flags & F_TF))",
     "gpmjit"),
    ("4Ah moves PSP:2", "dos16.c", "    return ok(d);                                      // PSP:2 stays",
     "    wr16(d, at(d->psp, 2), (uint16_t)(d->psp + c->r[R_BX].w));\n    return ok(d);   // PSP:2 stays", "v86"),
    ("HIMEM alone is V86 too", "dosmach16.c", "    d->cpu.v86 = mgr != DOS16_HIMEM && mgr != DOS16_NODPMI;",
     "    d->cpu.v86 = 1;", "v86"),
    ("a look for EMM386 never noted", "dos16.c", "        dos16_emm_look(d, DOS16_REFUSED_EMM);\n", "", "refuse"),
    ("Windows' start-up broadcast never a look", "dosmach16.c",
     "        dos16_emm_look(d, DOS16_REFUSED_WIN);\n        return -1;", "        return -1;", "refuse"),
    ("a prompt's refusal keeps no line", "dos16.c", 'd->nhist ? d->hist[d->nhist - 1] : ""', '""', "refuse"),
    ("a prompt's first line not shown as typed", "command16.c",
     '        con(d, line);\n        con(d, "\\r\\n");\n        dos16_hist_add(d, line, strlen(line));\n', "",
     "refuse"),
    ("INT 67h leaves the look standing", "ems16.c",
     "    if (d->psp == d->emm_probe_psp) d->emm_probe_psp = 0;   // it found EMS and uses it: no refusal\n", "", "refuse"),
    ("no time window", "dos16.c", "d->ms - d->emm_probe_ms <= DOS16_REFUSE_MS", "1", "refuse"),
    ("only the first program's end judged", "dos16.c", "    if (d->emm_probe_psp == psp) {",
     "    if (d->emm_probe_psp == psp && parent == psp) {", "refuse"),
    ("the LGDT stop not counted", "cpu16.c",
     "            c->pe_refused = m.reg >= 2;                  // LGDT, LIDT: a switch coming; SGDT, SIDT only look\n", "",
     "refuse"),
    ("HELP never pages", "command16.c", "struct dir_out o = { d, 0, 0, 0, dos16_handle_is_con(d, 1) };",
     "struct dir_out o = { d, 0, 0, 0, 0 };", "help"),
    ("HELP pages into a file", "command16.c", "struct dir_out o = { d, 0, 0, 0, dos16_handle_is_con(d, 1) };",
     "struct dir_out o = { d, 0, 0, 0, 1 };", "help"),
    ("every card's DSP is 4.05", "sb16.c", "        put(b, ver[d->card][0]);\n        put(b, ver[d->card][1]);",
     "        put(b, 4);\n        put(b, 5);\n        (void)ver;", "cards"),
    ("an OPL2 reads as an OPL3", "sb16.c", "return is_opl2(d) ? (uint8_t)(s | 0x06) : s;", "return s;", "cards"),
    ("BLASTER is the SB16's on every card", "dosmach16.c", "    switch (d->card) {\n    case DOS16_CARD_SB16: return SB16_BLASTER;",
     "    switch (0 * d->card) {\n    case DOS16_CARD_SB16: return SB16_BLASTER;", "cards"),
    ("an MPU-401 on every card", "sb16.c", "        if (!is_sb16(d)) return 0;\n        mpu_port", "        mpu_port", "cards"),
    ("MOUNT gives no drive", "dosfs16.c", "        free(g_mount[k]);\n        g_mount[k] = copy;",
     "        free(copy);\n        (void)g_mount;", "mount"),
    ("a mode set is not noted", "bios16.c", "    dos16_used(d, DOS16_USE_MODE, AL & 0x7F);\n", "", "last"),
    ("the SB Pro's master is not the SB16's", "sb16.c",
     "    if (pair) return (uint8_t)((b->mix[pair] & 0xF0) | b->mix[pair + 1] >> 4);", "    (void)pair;",
     "sound D"),
    ("a bank switch maps nothing", "vbe16.c", "map_at(d->mem + WIN, BANK, bank * BANK) < 0", "0", "vbeB"),
    ("the display start drops CR69h", "vbe16.c", "return (uint32_t)d->vbe.start_hi << 16 |", "return (uint32_t)0 << 16 |",
     "vbeS"),
    ("16-bit pixels read as their bytes", "vbe16.c", "    case 16: {\n        uint32_t r = px >> 11",
     "    case 99: {\n        uint32_t r = px >> 11", "vbeH"),
    ("a cooked read keeps the sector's header", "cdrom16.c", "(off_t)(byte + at)) == (ssize_t)n", "(off_t)(byte + at * 0)) == (ssize_t)n",
     "cd"),
    ("a snapshot forgets the music", "cdrom16.c", "        c->playing = c->disc && v[1];",
     "        c->playing = 0 && v[1];", "cd"),
    ("CD audio played at the mixer's rate", "cdrom16.c", "c->phase += CD_RATE;", "c->phase += OUT_RATE;", "cd"),
    ("a PREGAP takes no time", "cdrom16.c", "                lba += u->pregap;\n            }\n            if (add_seg(c, lba, u->file, 0)",
     "            }\n            if (add_seg(c, lba, u->file, 0)", "cd"),
    ("the 8-bit DAC still shows 6 bits", "vgacard16.c", "    if (d->vbe.dac8) return", "    if (0) return", "vbe8"),
    ("0800h refuses the frame buffer", "dosdpmi16.c", "int vram = lfb && phys >= lfb", "int vram = 0 && phys >= lfb",
     "lfbD"),
    ("CR6Ah switches no bank", "vgacard16.c", "else if (v->crtc_i == 0x6A) vbe16_bank(d, val);",
     "else if (v->crtc_i == 0x6A) (void)val;", "lfbD"),
]

# The mouse's timeline (tools/w16/dos/mousetest.asm says what each is for).
MOUSE_SCRIPT = ("100 at 540 300 720 400;130 btn 1;160 btn 0;300 move 10 -5;330 btn 2;360 move -4 3;390 btn 0;"
                "450 at 360 200 720 400")

# name: (end, the screen's rows, the cursor, extra arguments)
EXPECT = {
    "hello": ("ended 0", ["Hello from DOS on SaunaOS!", "This is DOS 6.22!"], (2, 0)),
    "helloexe": ("ended 7", ["Hello from an MZ program!", "A far call through a relocation.", "Tail: one two"], (3, 0)),
    "memtest": ("ended 0", ["MEM OK"], (0, 6)),
    "dosint": ("ended 0", ["DOSINT OK"], (0, 9)),
    "emmwin": ("ended 0", ["EMMWIN OK"], (1, 0)),
    "dosvm": ("ended 0", ["DOSVM OK"], (1, 0)),
    "oddeven": ("ended 0", ["ODDEVEN OK"], (1, 0)),
    "ps2aux": ("ended 0", ["PS2 OK"], (0, 6)),
    "mousewin": ("ended 0", ["MOUSEWIN OK"], (1, 0)),
    "modenest": ("ended 0", ["MODENEST OK"], (1, 0)),
    "inherit": ("ended 0", ["INHERIT OK"], (1, 0)),
    "keytest": ("ended 0", ["Type: hi!", "Got [hi!]", "Key 3B00", "Codes 000C ticks 0012"], (4, 0)),
    "timertest": ("ended 0", ["TIMER OK"], (1, 0)),
    "autospd": ("ended 0", ["AUTO OK"], (1, 0)),
    "sshold": ("ended 0", ["SSHOLD OK"], (1, 0)),
    "synctest": ("ended 0", ["SYNC OK"], (1, 0)),
    "necheck": ("ended 0", ["NE STUB OK"], (1, 0)),
    "pestub": ("ended 0", ["PE STUB OK"], (1, 0)),
    "loadtest": ("ended 0", ["LOAD OK"], (1, 0)),
    "int13test": ("ended 0", ["INT13 OK"], (1, 0)),
    "keys": ("ended 0", ["What is your name? ada", "Hello, ada!", "Press keys; Esc ends.", "Key 2D78 x", "Key 3B00",
                         "Bye."], (6, 0)),
    "filetest": ("ended 0", ["FILES OK"], (1, 0)),
    "fcbtest": ("ended 0", ["FCB OK"], (1, 0)),
    "dpmitest": ("ended 0", ["protected mode", "[]", "DPMI OK"], (3, 0)),
    "pmdos": ("ended 0", ["PMDOS OK"], (1, 0)),
    "nestdpmi": ("ended 0", ["NESTDPMI OK"], (1, 0)),
    "romfont": ("ended 0", ["ROMFONT OK"], (1, 0)),
    "unreal": ("ended 0", ["UNREAL OK"], (1, 0)),
    "rawpm": ("ended 0", ["RAWPM OK"], (1, 0)),
    "v86mon": ("ended 0", ["V86MON: hello from V86 mode", "V86MON: hello again, at IOPL 3", "V86MON OK"], (3, 0)),
    "pgmon": ("ended 0", ["PGMON: hello through a mapped page", "child: V86 env=", "PGMON OK"], (3, 0)),
    "pgjit": ("ended 0", ["PGJIT OK"], (1, 0)),
    "gpmjit": ("ended 0", ["GPMJIT OK"], (1, 0)),
    "waitloop": ("ended 0", ["WAIT OK"], (1, 0)),
    "ctrlc": ("ended 0", ["^C", "^C", "^C", "CTRLC OK"], (4, 0)),
    "crit": ("ended 0", ["CRIT OK"], (1, 0)),
    "tsr27": ("ended 0", ["TSR27 OK"], (1, 0)),
    "bmove": ("ended 0", ["BMOVE OK"], (1, 0)),
    "cdro": ("ended 0", ["CDRO OK"], (1, 0)),
    "tmpfile": ("ended 0", ["TMPF OK"], (1, 0)),
    "voodoo": ("ended 0", ["NO DPMI HOST", "VOODOO OK"], (2, 0)),
    "exectest": ("ended 0", ["child: one env=", "rc 002A then 0000, memory back", "OUT.TXT: child: two env=", "EXEC OK"],
                 (4, 0)),
}

# Under our COMMAND.COM (dos16_check run --shell, a .BAT, or a folder: a prompt there). name: (the
# file or folder, its arguments, the end, the screen's rows that are not blank, in order)
# HELP's lines (command16.c's table): longer than the screen, so paged at the console as DIR /P is.
HELP_LINES = [
    "BREAK    Shows or sets the Ctrl+C check", "CALL     Runs a batch file from another, then goes on",
    "CD       Shows or changes the current folder (also CHDIR)", "CHCP     Shows the code page: 437",
    "CLS      Clears the screen", "COPY     Copies files: COPY A B, COPY A+B C, COPY CON FILE",
    "DATE     Shows or sets the date", "DEL      Deletes files (also ERASE)",
    "DEVLOAD  Loads a device driver, as CONFIG.SYS's DEVICE= does",
    "DIR      Lists files: /W wide, /B bare, /P pages, /S below, /O order, /A attrs",
    "ECHO     Shows a message, or turns command echo ON or OFF", "EXIT     Ends this command interpreter",
    "FOR      Runs a command for each of a set: FOR %V IN (*.TXT) DO TYPE %V",
    "GOTO     Jumps to a :label in a batch file", "HELP     Lists these commands",
    "IF       IF [NOT] ERRORLEVEL n, EXIST file or a==b, then a command",
    "KEYB     Shows or sets the keyboard layout: KEYB FI, KEYB SU, KEYB US", "MD       Makes a folder (also MKDIR)",
    "MOUNT    Makes a SaunaOS folder a drive: MOUNT X FOLDER, MOUNT -U X, MOUNT",
    "PATH     Shows or sets where programs are looked for", "PAUSE    Waits for a key",
    "PROMPT   Sets the prompt: $P folder, $G >, $D date, $T time", "RD       Removes an empty folder (also RMDIR)",
    "REM      A remark in a batch file", "REN      Renames files (also RENAME)",
    "SET      Shows or sets environment variables", "SHIFT    Moves a batch file's %1..%9 down by one",
    "TIME     Shows or sets the time", "TRUENAME Shows a name's full path", "TYPE     Shows a text file",
    "VER      Shows the DOS version", "VOL      Shows a drive's label",
    "Any other name runs a program (.COM, .EXE or .BAT), here or on the PATH."]
PAGE_KEY = "Press any key to continue . . ."

SHELL = {
    "HELP's first page": ("help", ["--keys", "cls\\rhelp\\r", "--ms", "5000"], "running after 5000 ms",
                          ["C:\\>help"] + HELP_LINES[:23] + [PAGE_KEY]),
    "HELP's second page": ("help", ["--keys", "cls\\rhelp\\r{w500}x", "--ms", "5000"], "running after 5000 ms",
                           HELP_LINES[11:23] + [PAGE_KEY] + HELP_LINES[23:] + ["C:\\>"]),
    "HELP into a file, unpaged": ("help", ["--keys", "cls\\rhelp > h.txt\\r", "--ms", "5000"],
                                  "running after 5000 ms", ["C:\\>help > h.txt", "C:\\>"]),
    "under the shell": ("helloexe", ["one two", "--shell"], "ended 7",
                        ["Hello from an MZ program!", "A far call through a relocation.", "Tail: one two"]),
    "CONFIG.SYS's DEVICE=": ("devcfg", ["--manager", "himem"], "ended 0",
                             ["DEVTEST: INIT", "DEVTEST: upper memory is empty", "DEVCHAIN: DEVTEST.SYS ARG1",
                              "DEVCHAIN OK"]),
    "EMM386 beside our own": ("devemm", [], "ended 0",
                              ["EMM386.EXE skipped: choose the HIMEM memory manager for it", "next"]),
    "DEVLOAD": ("devld", [], "ended 0",
                ["Bad or missing NOPE.SYS", "DEVTEST: INIT", "DEVTEST: upper memory holds RAM",
                 "DEVCHAIN: DEVTEST.SYS ARG2 /X", "DEVCHAIN OK", "DEVCHAIN: DEVTEST.SYS", "DEVCHAIN OK"]),
    "batch": ("batch", ["a b"], "ended 0",
              ["start a b", "shifted b", "var [hi there]", "child: x env=hi there", "level 42", "not 43", "exists",
               "equal", "loop xxx", "for a", "for b", "for c", "in sub arg", "back", "LINE ONE", "LINE TWO",
               "LINE ONE", "LINE TWO", "done"]),
    "prompt": ("prompt", ["--keys", "md sub\\rcd sub\\rcopy con a.txt\\rhello\\r^z\\rren a.txt b.txt\\rcopy b.txt c.txt\\r"
                          "dir /b /on\\rdel *.*\\ryprompt $p$g$g\\rcd..\\rrd sub\\rabc^c", "--ms", "12000"],
               "running after 12000 ms",
               ["hello", "^Z", "        1 file(s) copied", "C:\\SUB>ren a.txt b.txt", "C:\\SUB>copy b.txt c.txt",
                "        1 file(s) copied", "C:\\SUB>dir /b /on", "B.TXT", "C.TXT", "C:\\SUB>del *.*",
                "All files in directory will be deleted!", "Are you sure (Y/N)?Y", "C:\\SUB>prompt $p$g$g",
                "C:\\SUB>>cd..", "C:\\>>rd sub", "C:\\>>abc^C", "C:\\>>"]),
    "nested shell": ("prompt", ["--keys", "set x=1\\rcommand /c set\\rcommand\\rset y=2\\rset\\rexit\\rset\\rexit\\r",
                                "--ms", "9000"], "ended 0",
                     ["X=1", "C:\\>command",
                      "SaunaOS DOS, MS-DOS 6.22 compatible",
                      "Type HELP for the commands, EXIT to return to the program.", "C:\\>set y=2", "C:\\>set",
                      "PATH=Z:\\", "COMSPEC=Z:\\COMMAND.COM", BLASTER, "X=1", "Y=2", "C:\\>exit", "C:\\>set",
                      "PATH=Z:\\", "COMSPEC=Z:\\COMMAND.COM", BLASTER, "X=1", "C:\\>exit"]),
    "names as DOS reads them": ("misc", ["--keys", "readme.txt\\rcopy readme.txt/v b.txt\\rtype b.txt\\rdel r*\\r"
                                         "dir /b /on\\r", "--ms", "8000"], "running after 8000 ms",
                                ["SaunaOS DOS, MS-DOS 6.22 compatible",
                                 "Type HELP for the commands, EXIT to close this window.", "C:\\>readme.txt",
                                 "Bad command or file name", "C:\\>copy readme.txt/v b.txt", "        1 file(s) copied",
                                 "C:\\>type b.txt", "hi", "C:\\>del r*", "File not found", "C:\\>dir /b /on", "B.TXT",
                                 "README.TXT", "C:\\>"]),
    "Ctrl-C in a batch": ("kbatch", ["--keys", "^cn x", "--ms", "4000"], "ended 0",
                          ["What is your name? ^C", "Terminate batch job (Y/N)? N", "after keys",
                           "Press any key to continue . . .", "after pause"]),
    "Ctrl-C ends a batch": ("kbatch", ["--keys", "^cy", "--ms", "4000"], "ended 0",
                            ["What is your name? ^C", "Terminate batch job (Y/N)? Y"]),
    "Ctrl+Break in a batch": ("kbatch", ["--keys", "{brk}n x", "--ms", "4000"], "ended 0",
                              ["What is your name? ^C", "Terminate batch job (Y/N)? N", "after keys",
                               "Press any key to continue . . .", "after pause"]),
    "DOSKEY at the prompt": ("edit", ["--keys", "cls\\recho one\\r{f3}\\r{up}{home}{right}{right}{right}{right}{right}{del}{del}{del}"
                                      "two\\rjunk\\eecho three\\r{f7}{f9}2\\r\\recho t{f8}\\rabc{brk}", "--ms", "20000"],
                             "running after 20000 ms",
                         ["C:\\>echo one", "one", "C:\\>echo two", "two", "C:\\>echo three", "three", "C:\\>",
                          "1: cls", "2: echo one", "3: echo two", "4: echo three", "C:\\>", "Line number: 2",
                          "C:\\>echo one", "one", "C:\\>echo three", "three", "C:\\>abc^C", "C:\\>"]),
    "DOS's template keys": ("edit", ["--keys", "cls\\rcopy con a.txt\\rhello world\\r{f1}{f1}{f1}{f2}w{f3}\\r{f4}w{f3}\\r"
                                     "xyz\\e{f3}{f5}{f3}\\r^z\\rtype a.txt\\r", "--ms", "16000"],
                            "running after 16000 ms",
                         ["C:\\>copy con a.txt", "hello world", "hello world", "world", "xyz\\", "world@", "world",
                          "^Z", "        1 file(s) copied", "C:\\>type a.txt", "hello world", "hello world", "world",
                          "world", "C:\\>"]),
    # Alt held over keypad digits types the character they number when it is let go: 132 is 84h, 65 'A',
    # 321 wraps to 'A'; 0 types nothing, and a letter between ends the number unsent.
    "Alt+keypad": ("edit", ["--keys", "cls\\recho {d56}{k79}{k81}{k80}{u56}{d56}{k77}{k76}{u56}{d56}{k81}{k80}{k79}{u56}"
                            "{d56}{k82}{u56}{d56}{k79}{k30}{u56}x\\r", "--ms", "6000"], "running after 6000 ms",
                   ["C:\\>echo <84>AAx", "<84>AAx", "C:\\>"]),
    "KEYB": ("keyb", ["--keys", "cls\\rkeyb\\rkeyb xx\\rkeyb su\\rkeyb\\recho {k39}{k40}{sh}{k40}{k26}{k27}a{k27}o{k27} {ra}{k3}"
                      "{k27}{k27}{k27}x\\rkeyb us\\recho {k39}{k40}\\r", "--ms", "16000"], "running after 16000 ms",
                         ["C:\\>keyb", "Current keyboard code: US  code page: 437", "C:\\>keyb xx",
                          "Invalid keyboard code specified", "C:\\>keyb su", "C:\\>keyb",
                          "Current keyboard code: FI  code page: 437", "C:\\>echo <94><84><8e><86><84><94>\" @\"\"x",
                          "<94><84><8e><86><84><94>\" @\"\"x", "C:\\>keyb us", "C:\\>echo ;'", ";'", "C:\\>"]),
    "DIR sorts": ("dirs", ["--keys", "cls\\rdir /b /o-sn\\rdir /b /s /on\\rdir /b /a:d /on\\r", "--ms", "8000"],
                  "running after 8000 ms",
                  ["C:\\>dir /b /o-sn", "BB.TXT", "A.TXT", "DDRIVE", "SUB", "C:\\>dir /b /s /on", "C:\\A.TXT", "C:\\BB.TXT",
                   "C:\\DDRIVE", "C:\\SUB", "C:\\DDRIVE\\INNER", "C:\\SUB\\C.TXT", "C:\\>dir /b /a:d /on", "DDRIVE", "SUB",
                   "C:\\>"]),
    "DIR's DIRCMD": ("dirs", ["--keys", "cls\\rset dircmd=/b /oen\\rdir\\rdir /-b /w /on\\rdir /on /a-d\\r", "--ms", "8000"],
                     "running after 8000 ms",
                     ["C:\\>set dircmd=/b /oen", "C:\\>dir", "DDRIVE", "SUB", "A.TXT", "BB.TXT", "C:\\>dir /-b /w /on",
                      " Volume in drive C is TESTDISK", " Directory of C:\\",
                      "A.TXT           BB.TXT          [DDRIVE]        [SUB]", "        4 file(s)             13 bytes",
                      "            1,073,709,056 bytes free", "C:\\>dir /on /a-d", "A.TXT", "BB.TXT", "C:\\>"]),
    "DIR's long names": ("dlong", ["--keys", "cls\\rdir /on\\r", "--ms", "6000"], "running after 6000 ms",
                         ["C:\\>dir /on", " Volume in drive C is TESTDISK", " Directory of C:\\",
                          "A        TXT            3 12-13-26   7:34p",
                          "SUB          <DIR>        12-13-26   7:34p",
                          "W16STATS_BEFORE     2,112 12-13-26   7:34p",
                          "W16STATS_DUKE       1,714 12-13-26   7:34p",
                          "WIDE         <DIR>        12-13-26   7:34p",
                          "        5 file(s)          3,829 bytes", "            1,073,709,056 bytes free", "C:\\>"]),
    "DIR's columns move together": ("dlong", ["--keys", "cls\\rdir wide /on\\rdir wide /w /on\\r", "--ms", "8000"],
                                    "running after 8000 ms",
                         ["C:\\>dir wide /on", " Volume in drive C is TESTDISK", " Directory of C:\\WIDE",
                          ".            <DIR>                12-13-26   7:34p",
                          "..           <DIR>                12-13-26   7:34p",
                          "A_FOLDER_NAME <DIR>               12-13-26   7:34p",
                          "A_NAME_AS_LONG_AS_THIS.TXT 12,345 12-13-26   7:34p",
                          "B        TXT            1,234,567 12-13-26   7:34p",
                          "        5 file(s)      1,246,912 bytes", "            1,073,709,056 bytes free",
                          "C:\\>dir wide /w /on", " Volume in drive C is TESTDISK", " Directory of C:\\WIDE",
                          "[.]             [..]            [A_FOLDER_NAME] A_NAME_AS_LONG_AS_THIS.TXT", "B.TXT",
                          "        5 file(s)      1,246,912 bytes", "            1,073,709,056 bytes free", "C:\\>"]),
    # Two listings of six rows each, blank rows not shown: with one after each row the first would be gone.
    "DIR /W's rows are not double-spaced": ("many", ["--keys", "cls\\rdir /w /on f*.*\\rdir /w /on f*.*\\r", "--ms", "8000"],
                         "running after 8000 ms", ["F00.TXT         F01.TXT         F02.TXT         F03.TXT         F04.TXT",
                          "F05.TXT         F06.TXT         F07.TXT         F08.TXT         F09.TXT",
                          "F10.TXT         F11.TXT         F12.TXT         F13.TXT         F14.TXT",
                          "F15.TXT         F16.TXT         F17.TXT         F18.TXT         F19.TXT",
                          "F20.TXT         F21.TXT         F22.TXT         F23.TXT         F24.TXT",
                          "F25.TXT         F26.TXT         F27.TXT         F28.TXT         F29.TXT",
                          "       30 file(s)              0 bytes",
                          "            1,073,709,056 bytes free",
                          "C:\\>dir /w /on f*.*",
                          " Volume in drive C is TESTDISK",
                          " Directory of C:\\",
                          "F00.TXT         F01.TXT         F02.TXT         F03.TXT         F04.TXT",
                          "F05.TXT         F06.TXT         F07.TXT         F08.TXT         F09.TXT",
                          "F10.TXT         F11.TXT         F12.TXT         F13.TXT         F14.TXT",
                          "F15.TXT         F16.TXT         F17.TXT         F18.TXT         F19.TXT",
                          "F20.TXT         F21.TXT         F22.TXT         F23.TXT         F24.TXT",
                          "F25.TXT         F26.TXT         F27.TXT         F28.TXT         F29.TXT",
                          "       30 file(s)              0 bytes",
                          "            1,073,709,056 bytes free",
                          "C:\\>"]),
    "DIR /P": ("many", ["--keys", "dir /b /on /p\\rx", "--ms", "6000"], "running after 6000 ms",
                         ["F09.TXT", "F10.TXT", "F11.TXT", "F12.TXT", "F13.TXT", "F14.TXT", "F15.TXT", "F16.TXT",
                          "F17.TXT", "F18.TXT", "F19.TXT", "F20.TXT", "F21.TXT", "F22.TXT",
                          "Press any key to continue . . .", "(continuing C:\\)", "F23.TXT", "F24.TXT", "F25.TXT",
                          "F26.TXT", "F27.TXT", "F28.TXT", "F29.TXT", "C:\\>"]),
    "each drive's folder": ("dirs", ["--keys", "cls\\rd:\\rcd inner\\rc:\\rcd d:\\rcd sub\\rcd\\rd:\\rcd\\rcd c:\\r",
                                     "--ms", "10000"], "running after 10000 ms",
                         ["C:\\>d:", "D:\\>cd inner", "D:\\INNER>c:", "C:\\>cd d:", "D:\\INNER", "C:\\>cd sub",
                          "C:\\SUB>cd", "C:\\SUB", "C:\\SUB>d:", "D:\\INNER>cd", "D:\\INNER", "D:\\INNER>cd c:",
                          "C:\\SUB", "D:\\INNER>"]),
    # v86mon ends with 4Ch from V86 mode, its monitor still running: v86test after it finds bare real
    # mode, HIMEM's face, not V86 mode's SMSW and trapped POPF under a freed monitor
    "a program ending in its own V86 mode": ("v86end", ["--manager", "himem"], "ended 0",
                                             ["V86MON: hello from V86 mode", "PSP KEPT", "SMSW 0010", "IOPL 0", "CR0 00000010"]),
    "GOTO and IF": ("rules", [], "ended 0",
                    ["goto end", "level 256 wraps", "not not", "case kept", "SUB NUL", "Label not found"]),
    "a find's patterns": ("rulesdir", ["--keys", "cls\\rfindpat *\\rfindpat x*\\rfindpat nul\\rfindpat sub\\\\nul\\r"
                                       "findpat nope\\\\nul\\rfindpat con.txt\\r", "--ms", "10000"], "running after 10000 ms",
                          ["C:\\>findpat *", "NOEXT 20", "end 12", "C:\\>findpat x*", "end 12", "C:\\>findpat nul",
                           "NUL 40", "end 12", "C:\\>findpat sub\\nul", "NUL 40", "end 12", "C:\\>findpat nope\\nul",
                           "end 03", "C:\\>findpat con.txt", "CON 40", "end 12", "C:\\>"]),
    "INT 24h's question": ("critdir", ["--d", "(no disc)", "--keys", "cls\\rcrit x\\r{w300}qr{w300}f{w300}crit x\\r{w300}a",
                                        "--ms", "8000"], "running after 8000 ms",
                           ["C:\\>crit x", "Not ready reading drive D", "Abort, Retry, Fail?r", "Not ready reading drive D",
                            "Abort, Retry, Fail?f", "failed 0005", "C:\\>crit x", "Not ready reading drive D",
                            "Abort, Retry, Fail?a", "C:\\>"]),
    "INT 2Eh": ("shell2e", ["--keys", "cls\\rint2e\\rset\\r", "--ms", "8000"], "running after 8000 ms",
                         ["C:\\>int2e", "child: via2e env=master", "back in the program", "C:\\>set", "PATH=Z:\\",
                          "COMSPEC=Z:\\COMMAND.COM", BLASTER, "GREET=master", "C:\\>"]),
}
ARGS = {
    "helloexe": ["one two"],
    # moved after it has turned the mouse on: a packet each, then one held behind A7h (ps2aux.asm)
    "mousewin": ["--mouse", "600 btn 1;620 move 16 16;700 btn 0;2000 move 10 -5"],
    "ps2aux": ["--mouse", "300 move 10 -5;500 btn 1;900 move 3 3"],
    "ctrlc": ["t: c:", "--keys", "^ca^cb^c"],
    "crit": ["--d", "(no disc)"],                     # D: a CD-ROM drive with no disc in it
    "cdro": ["--cd", "@cdrodir", "--d", "@cdrodir"],  # D: a CD-ROM drive over a writable folder
    # "hi!" (Shift and 1: four codes), Enter, F1: 12 scan codes; the wait after is 18 ticks, idle
    "keytest": ["--keys", "hi!\\r{f1}"],
    "keys": ["--keys", "ada\\rx{f1}\\e"],
    # two grey Downs for its chained IRQ 1 step: typed after the step has hooked the vector
    "dpmitest": ["--keys", "{down}{down}", "--at", "1500"],
    # the program's own protected mode: real mode bare, as HIMEM alone leaves it
    "unreal": ["--manager", "himem"],
    "rawpm": ["--manager", "himem"],
    "v86mon": ["--manager", "himem"],
    "pgmon": ["--manager", "himem"],
    "pgjit": ["--manager", "himem", "--cycles", "1000"],   # a PIT tick about an instruction: its OUTs' count
    "gpmjit": ["--manager", "himem"],
    # the 3D card, its output left off so DOS's screen shows (voodoo_checks() has the picture)
    "voodoo": ["off", "--manager", "nodpmi", "--3d", "voodoo"],
    # drive A:'s image, made by assemble() beside it ("@" names one of its files)
    "int13test": ["--floppy", "@int13img"],
}
# ...and these again with the JIT off: translated and interpreted must agree (sec_interpreted())
INTERPRETED = ("autospd", "sshold", "unreal", "rawpm", "v86mon", "pgmon", "pgjit", "gpmjit", "voodoo", "waitloop")
# name: (emulated ms at least, at most, idle % at least) -- the clock is instructions, so these are exact
# up to the program's own few thousand instructions
TIMING = {
    "keytest": (1100, 1300, 95),
    "timertest": (2530, 2600, 95),
    "waitloop": (2000, 2200, 90),                  # a translated wait loop's 2 s passed idle (jit16_spin())
}


MEDIA = ("uadpcm.c", "umidi.c", "usnd_sf2.c", "usnd_synth.c")
# DOS's names and folders are cut to DOS's sizes on purpose (dosfs16.c), which -O1 warns of.
FLAGS = ["-O1", "-g", "-Wall", "-Wextra", "-Werror", "-Wno-format-truncation", "-fsanitize=address,undefined",
         "-fno-sanitize-recover=all"]


def stage_tree(tmp, control=None):
    """Every source and header in tmp, the control's edit applied: (the sources, the include path)."""
    srcs = [hostcheck.write(tmp, "dos16_check.c", open(os.path.join(ROOT, "tools/w16/dos16_check.c")).read()),
            hostcheck.write(tmp, "voodoo_cases.c", open(os.path.join(ROOT, "tools/w16/voodoo_cases.c")).read())]
    for f in SOURCES:
        edits = [(control[2], control[3])] if control and control[1] == f else []
        srcs.append(hostcheck.stage(tmp, f"{W16}/{f}", edits=edits, apply=bool(edits), tool="dos16_hostcheck"))
    for h in HEADERS:
        edits = [(control[2], control[3])] if control and control[1] == h else []
        hostcheck.stage(tmp, f"{W16}/{h}", edits=edits, apply=bool(edits), tool="dos16_hostcheck")
    hostcheck.stage(tmp, "kernel/include/abi/input_keys.h")
    # The OPL3: libmedia's wrapper, which includes the vendored chip by its path from there. Creative's
    # ADPCM, and MIDI's SoundFont synth, reading its bank through midi_hostcheck's rt/sys.h over POSIX.
    srcs.append(os.path.join(ROOT, "userland/libs/media/uopl.c"))
    # A snapshot's state, deflated, and the CRC the deflater's gzip half shares with the kernel.
    srcs.append(os.path.join(ROOT, "userland/libs/base/uinflate.c"))
    srcs.append(os.path.join(ROOT, "kernel/lib/kcrc.c"))
    hostcheck.stage(tmp, "kernel/include/api/kcrc.h")
    hostcheck.stage(tmp, "kernel/include/abi/kerrno.h")
    for f in MEDIA:
        edits = [(control[2], control[3])] if control and control[1] == f else []
        srcs.append(hostcheck.stage(tmp, f"userland/libs/media/{f}", edits=edits, apply=bool(edits),
                                    tool="dos16_hostcheck"))
    hostcheck.write(tmp, "rt/sys.h", midi_hostcheck.SHIM_SYS_H.replace("#endif", SHIM_VRAM + "#endif"))
    srcs += [os.path.join(ROOT, "userland/libs/media", f) for f in CD_MEDIA]
    srcs += [os.path.join(ROOT, "userland/libs/base", f) for f in ("ucue.c", "ufile.c")]
    srcs.append(hostcheck.write(tmp, "usnd_stubs.c", USND_STUBS_C))
    more, inc = hostcheck.kappend(tmp)
    return srcs + more, [tmp, os.path.join(ROOT, "userland/libs"), inc]


def side_by_side(cmds, **how):
    """Each command run at the same time as the others: their results, in order. For runs that share no file."""
    how = {"capture_output": True, "text": True, "errors": "replace", **how}
    with concurrent.futures.ThreadPoolExecutor(len(cmds)) as pool:
        return list(pool.map(lambda cmd: subprocess.run(cmd, **how), cmds))


def build(tmp, control=None):
    srcs, includes = stage_tree(tmp, control)
    objs = hostcheck.compile_objects(os.path.join(tmp, "obj"), srcs, FLAGS, includes, tool="dos16_hostcheck")
    return hostcheck.link(tmp, "dos16_check", objs, FLAGS, tool="dos16_hostcheck", libs=["m"])


def assemble(tmp):
    out = {}
    for s in SAMPLES:
        name = os.path.splitext(os.path.basename(s))[0]
        exe = name in ("helloexe", "necheck", "pestub", "pestd", "pestmsg")
        folder = os.path.join(tmp, name)               # each its own C:, so filetest's file is its own
        os.makedirs(folder, exist_ok=True)
        path = os.path.join(folder, name + (".exe" if exe else ".com"))
        subprocess.run(["nasm", "-f", "bin", os.path.join(ROOT, s), "-o", path], check=True)
        out[name] = path
    def beside(folder, *names):                    # programs a test runs from its own C:
        for n in names:
            shutil.copy(out[n], os.path.join(tmp, folder))
    beside("exectest", "child")
    beside("pgmon", "child")
    beside("dosint", "loadhi")
    os.makedirs(os.path.join(tmp, "dosvm", "DDRIVE"), exist_ok=True)   # D:, for a drive swapped in
    for folder in ("batch", "prompt", "kbatch"):
        os.makedirs(os.path.join(tmp, folder), exist_ok=True)
    beside("batch", "child", "upcase")
    for b in ("batch.bat", "sub.bat"):
        shutil.copy(os.path.join(ROOT, "tools/w16/dos", b), os.path.join(tmp, "batch"))
    out["batch"] = os.path.join(tmp, "batch", "batch.bat")
    out["prompt"] = os.path.join(tmp, "prompt")
    beside("kbatch", "keys")
    for folder in ("edit", "keyb", "dirs", "dlong", "many", "shell2e", "help"):
        os.makedirs(os.path.join(tmp, folder), exist_ok=True)
        out[folder] = os.path.join(tmp, folder)
    for name, size in (("a.txt", 3), ("bb.txt", 10)):
        with open(os.path.join(tmp, "dirs", name), "wb") as fh:
            fh.write(b"x" * size)
    os.makedirs(os.path.join(tmp, "dirs", "sub"), exist_ok=True)
    with open(os.path.join(tmp, "dirs", "sub", "c.txt"), "wb") as fh:
        fh.write(b"c")
    os.makedirs(os.path.join(tmp, "dirs", "DDRIVE", "inner"), exist_ok=True)
    # DIR: names past 8.3 that fit in front of their sizes, and one that moves the columns
    os.makedirs(os.path.join(tmp, "dlong", "wide", "a_folder_name"))
    os.makedirs(os.path.join(tmp, "dlong", "sub"))
    for name, size in (("a.txt", 3), ("w16stats_before", 2112), ("w16stats_duke", 1714),
                       ("wide/b.txt", 1234567), ("wide/a_name_as_long_as_this.txt", 12345)):
        with open(os.path.join(tmp, "dlong", name), "wb") as fh:
            fh.write(b"x" * size)
    when = time.mktime((2026, 12, 13, 19, 34, 0, 0, 0, -1))
    for at, _, names in os.walk(os.path.join(tmp, "dlong"), topdown=False):
        for p in [os.path.join(at, n) for n in names] + [at]:
            os.utime(p, (when, when))
    for i in range(30):
        open(os.path.join(tmp, "many", f"f{i:02d}.txt"), "wb").close()
    beside("shell2e", "int2e", "child")
    os.makedirs(os.path.join(tmp, "v86end"), exist_ok=True)   # a program ending inside its own V86 monitor
    beside("v86end", "v86mon", "v86test")
    with open(os.path.join(tmp, "v86end", "v86end.bat"), "w") as fh:
        fh.write("@ECHO OFF\r\nV86MON X\r\nV86TEST\r\n")
    out["v86end"] = os.path.join(tmp, "v86end", "v86end.bat")
    # Device drivers: CONFIG.SYS's DEVICE= at the first shell's start, and DEVLOAD at its prompt.
    for folder, bat in (("devcfg", "@ECHO OFF\r\nDEVCHAIN\r\n"),
                        ("devld", "@ECHO OFF\r\nDEVLOAD NOPE.SYS\r\nDEVLOAD DEVTEST.SYS ARG2 /X\r\nDEVCHAIN\r\n"
                                  "DEVLOAD DEVTEST.SYS > NUL\r\nDEVCHAIN\r\n")):
        os.makedirs(os.path.join(tmp, folder), exist_ok=True)
        shutil.copy(out["devtest"], os.path.join(tmp, folder, "DEVTEST.SYS"))
        beside(folder, "devchain")
        with open(os.path.join(tmp, folder, folder + ".bat"), "w", newline="") as fh:
            fh.write(bat)
        out[folder] = os.path.join(tmp, folder, folder + ".bat")
    # MS-DOS 6's menu: [common] and the default's block, not WORK's; HIMEM is the machine's own; DEVICEHIGH
    # with MemMaker's options before its =.
    with open(os.path.join(tmp, "devcfg", "CONFIG.SYS"), "w", newline="") as fh:
        fh.write("[menu]\r\nmenuitem=WORK\r\nmenuitem=GAMES, Games\r\nmenudefault=GAMES,5\r\n"
                 "[common]\r\nDEVICE=C:\\DOS\\HIMEM.SYS\r\n[WORK]\r\nDEVICE=NOPE.SYS\r\n"
                 "[GAMES]\r\nREM a driver, its arguments handed to INIT\r\n"
                 "DEVICEHIGH /L:1,9072 =DEVTEST.SYS ARG1\r\nFILES=30\r\n")
    # EMM386 named while the program's memory manager is our EMM386: said, not loaded.
    os.makedirs(os.path.join(tmp, "devemm"), exist_ok=True)
    shutil.copy(out["devtest"], os.path.join(tmp, "devemm", "EMM386.EXE"))
    with open(os.path.join(tmp, "devemm", "CONFIG.SYS"), "w", newline="") as fh:
        fh.write("DEVICE=C:\\DOS\\EMM386.EXE RAM\r\n")
    with open(os.path.join(tmp, "devemm", "devemm.bat"), "w", newline="") as fh:
        fh.write("@ECHO OFF\r\nECHO next\r\n")
    out["devemm"] = os.path.join(tmp, "devemm", "devemm.bat")
    rules = os.path.join(tmp, "rules")                 # GOTO and IF (rules.bat), a find's patterns (findpat)
    os.makedirs(os.path.join(rules, "SUB"), exist_ok=True)
    shutil.copy(os.path.join(ROOT, "tools/w16/dos/rules.bat"), rules)
    shutil.copy(out["findpat"], rules)
    for n in ("NOEXT", "X.TXT"):
        open(os.path.join(rules, n), "wb").close()
    out["rules"] = os.path.join(rules, "rules.bat")
    out["rulesdir"] = rules
    out["critdir"] = os.path.dirname(out["crit"])
    cdro = os.path.join(tmp, "cdrodisc")               # cdro's CD: a folder the host would let it write
    os.makedirs(os.path.join(cdro, "SUB"), exist_ok=True)
    with open(os.path.join(cdro, "KEEP.TXT"), "wb") as fh:
        fh.write(b"keep")
    out["cdrodir"] = cdro
    with open(os.path.join(tmp, "kbatch", "k.bat"), "wb") as fh:
        fh.write(b"@ECHO OFF\r\nKEYS\r\nECHO after keys\r\nPAUSE\r\nECHO after pause\r\n")
    out["kbatch"] = os.path.join(tmp, "kbatch", "k.bat")
    os.makedirs(os.path.join(tmp, "misc"), exist_ok=True)
    with open(os.path.join(tmp, "misc", "readme.txt"), "wb") as fh:
        fh.write(b"hi\r\n")
    out["misc"] = os.path.join(tmp, "misc")
    big = os.path.join(tmp, "big.exe")                 # minalloc FFFFh: more than conventional memory
    with open(big, "wb") as fh:
        fh.write(struct.pack("<2s13H", b"MZ", 48, 1, 0, 2, 0xFFFF, 0xFFFF, 0, 0x100, 0, 0, 0, 0x1C, 0)
                 + b"\0" * 4 + bytes([0xB8, 0x00, 0x4C, 0xCD, 0x21]) + b"\0" * 11)
    out["big"] = big
    stop = os.path.join(tmp, "stop.com")
    with open(stop, "wb") as fh:
        fh.write(bytes([0xB4, 0x5C, 0xCD, 0x21]))      # mov ah,5Ch; int 21h: record locking, not here
    out["stop"] = stop
    div = os.path.join(tmp, "div.com")
    with open(div, "wb") as fh:
        fh.write(bytes([0xB8, 0x01, 0x00, 0x30, 0xDB, 0xF6, 0xF3]))   # mov ax,1; xor bl,bl; div bl
    out["div"] = div
    undef = os.path.join(tmp, "undef.com")
    with open(undef, "wb") as fh:
        fh.write(bytes([0x90, 0x0F, 0xA6, 0xC0]))      # nop; xbts ax,ax: no processor since the first 386's
    out["undef"] = undef
    # int13test's A:: a 1.44 MB floppy whose boot sector says SAUNAFD and whose last sector LASTSECT.
    img = bytearray(2880 * 512)
    img[0:3] = b"\xEB\x3C\x90"
    img[3:11] = b"SAUNAFD "
    img[11:28] = struct.pack("<HBHBHHBHHH", 512, 1, 1, 2, 224, 2880, 0xF0, 9, 18, 2)
    img[510:512] = b"\x55\xAA"
    img[-512:-504] = b"LASTSECT"
    out["int13img"] = os.path.join(tmp, "int13test", "FLOPPY.IMG")
    with open(out["int13img"], "wb") as fh:
        fh.write(img)
    return out


def expected_info(path):
    """What `mz` should print, read from the bytes here rather than by mz.c."""
    data = open(path, "rb").read()
    if data[:2] != b"MZ":
        return f"dos com\nload {len(data)} bytes at PSP:0100\nentry PSP:0100 stack PSP:fffe\n"
    (last, pages, nrel, hdr, mina, maxa, ss, sp, _, ip, cs, rel) = struct.unpack_from("<12H", data, 2)
    image = min(pages * 512 - ((512 - (last & 0x1FF)) if last & 0x1FF else 0), len(data)) - hdr * 16
    lines = [f"dos exe", f"load {image} bytes from file offset {hdr * 16:#x}",
             f"entry {cs:04x}:{ip:04x} stack {ss:04x}:{sp:04x}", f"alloc min {mina} max {maxa} paragraphs",
             f"relocs {nrel}"]
    for i in range(nrel):
        off, seg = struct.unpack_from("<HH", data, rel + 4 * i)
        lines.append(f"  reloc {seg:04x}:{off:04x}")
    return "\n".join(lines) + "\n"


def font():
    text = open(os.path.join(ROOT, W16, "vgafont16.c")).read()
    body = text[text.index("{") + 1:text.index("};")]
    vals = [int(v, 16) for v in re.findall(r"0x([0-9a-f]{2})", body)]
    assert len(vals) == 4096
    return [vals[i * 16:i * 16 + 16] for i in range(256)]


def font_of(array, h):
    """`array` (vga16_font8, vga16_font14...) from vgafont16.c, h bytes a glyph."""
    text = open(os.path.join(ROOT, W16, "vgafont16.c")).read()
    at = text.index(f"const uint8_t {array}[")
    body = text[text.index("{", at) + 1:text.index("};", at)]
    vals = [int(v, 16) for v in re.findall(r"0x([0-9a-f]{2})", body)]
    assert len(vals) == 256 * h
    return [vals[i * h:i * h + h] for i in range(256)]


# gfxtest.asm, a mode a run: (its tail, what `run` says of the picture, {(x, y): RRGGBB}, the glyph drawn by
# the BIOS -- (its font, height, top line, colour) -- or None). The colours are the VGA's documented defaults:
# the 256-colour DAC's first 16, the EGA table's rgbRGB, the 200-line table's intensity bit, as a program sets
# them; never read from the card's own tables.
GFX = {
    "gfx1": ("1", "gfx VGA 320x200 256", {(0, 0): "aa0000", (10, 10): "ff8200", (5, 0): "5555ff", (11, 10): "000000"},
             ("vga16_font8", 8, 16, "ffff55")),
    "gfx2": ("2", "gfx VGA 640x480 16", {(0, 0): "aa00aa", (1, 0): "000000", (8, 0): "aa00aa", (9, 0): "000000",
                                         (7, 1): "00aaaa", (6, 1): "000000", (0, 2): "55ffff", (7, 2): "55ffff",
                                         (8, 2): "000000", (20, 0): "ffffff"},
             ("vga16_font", 16, 48, "ffff55")),
    "gfxX": ("X", "gfx VGA 320x200 256", {(6, 2): "ffffff", (1, 0): "000000", (6, 3): "000000", (5, 2): "000000"}, None),
    "gfx4": ("4", "gfx CGA 320x200 4", {(0, 0): "aa5500", (1, 0): "aa0000", (2, 0): "00aa00", (3, 0): "0000aa",
                                        (0, 1): "aa5500", (1, 1): "0000aa", (4, 0): "aa0000"}, None),
}


# The display start and panning taken once a frame (tools/w16/dos/latchtest.asm): its tail, and pixel 0-2 of
# line 10 -- the first picture's planes in colours 1-3 shifted by the panning, the second all colour 5.
LATCH = {
    "": ("the start written in the picture still shows the first", ["0000aa", "00aa00", "00aaaa"]),
    "R": ("...and inside the next retrace, the frame a monitor showed last", ["0000aa", "00aa00", "00aaaa"]),
    "W": ("...and the second once that retrace has ended", ["aa00aa", "aa00aa", "aa00aa"]),
    "P": ("the panning written in a retrace still shows 0", ["0000aa", "00aa00", "00aaaa"]),
    "PW": ("...and 2 once that retrace has ended", ["00aa00", "00aaaa", "aa0000"]),
}


# fonttest's tail: (its text line, the pixels on its last row, at y 392-399, that tell the case). The
# row's 'A' at column 0 is checked against the ROM's 8x8 glyph besides, in every case.
FONT_BASE = {(9, 392): "aaaaaa", (9, 393): "000000",                       # 80h: 1100h's stripes
             (21, 392): "000000", (22, 392): "aaaaaa", (25, 392): "aaaaaa"}   # 81h: plane 2's right four dots
FONT = {
    "": ("text 80x50 cell 8", {**FONT_BASE, (26, 392): "000000", (27, 392): "000000"}),
    "8": ("text 80x50 cell 8 dot8", {**FONT_BASE, (26, 392): "aaaaaa"}),   # 8-dot: the ninth repeats the eighth
    "M": ("text 80x50 cell 8", {**FONT_BASE, (27, 392): "ffffff"}),        # map A's solid 'A' at 0Fh
    "G": ("text 80x50 cell 8", {**FONT_BASE, (26, 392): "000000", (27, 392): "000000"}),
}


def font_checks(exe, path):
    fails = []
    a = font_of("vga16_font8", 8)[ord("A")]
    for tail, (line, want) in FONT.items():
        want = dict(want)
        for y in range(8):
            for x in range(8):
                want[(x, 392 + y)] = "aaaaaa" if a[y] >> (7 - x) & 1 else "000000"
        probe = ";".join(f"{x},{y}" for x, y in want)
        out = subprocess.run([exe, "run", path] + ([tail] if tail else []) + ["--probe", probe],
                             capture_output=True, text=True, errors="replace").stdout
        lines = out.splitlines()
        got = {(int(m.group(1)), int(m.group(2))): m.group(3)
               for m in (re.match(r"^pixel (\d+) (\d+) ([0-9a-f]{6})$", ln) for ln in lines) if m}
        bad = [f"({x},{y}) is {got.get((x, y), 'missing')}, not {c}" for (x, y), c in want.items() if got.get((x, y)) != c]
        if "ended 0" not in lines or line not in lines or bad:
            fails.append(("fonts", f"fonttest {tail or '-'}: " + (bad[0] if bad else
                                   f"not {line!r}: " + " / ".join(ln for ln in lines if not ln.startswith("pixel")))))
        else:
            print(f"  ok  fonts {tail or '-'}: {line}, plane 2's glyphs drawn")
    return fails


def latch_checks(exe, path):
    fails = []
    for tail, (what, want) in LATCH.items():
        out = subprocess.run([exe, "run", path] + ([tail] if tail else []) + ["--probe", "0,10;1,10;2,10"],
                             capture_output=True, text=True, errors="replace").stdout
        got = [m.group(1) for m in re.finditer(r"^pixel \d+ 10 ([0-9a-f]{6})$", out, re.M)]
        if "ended 0" not in out.splitlines() or got != want:
            fails.append(("latch", f"latchtest {tail or '(no tail)'}: {what}: pixels {got}, not {want}"))
        else:
            print(f"  ok  latch {tail or '-'}: {what}")
    return fails


# Retro Launcher's picture of a program (userland/utils/w16/pic16.c), over the screens a game goes through
# (tools/w16/dos/pictest.asm): its tail, what is kept, its size, and the colours its pixels may be.
PICTURE = {
    "T": ("its title, not the banner, the black, the logo, the console or the goodbye", "title", (320, 200),
          {(5, 5): {"ffff55"}, (40, 5): {"5555ff"}}),
    "M": ("with no title, a moving scene, not the goodbye", "scene", (320, 200),
          {(5, 5): {"0000aa", "00aa00", "00aaaa", "aa0000", "aa00aa", "aa5500"}}),
    "X": ("a text program's screen, not the empty one it leaves", "scene", (720, 400), {(5, 5): {"ffff55"}}),
}


def picture_checks(exe, path, tmp):
    fails = []
    for tail, (what, kind, (w, h), want) in PICTURE.items():
        ppm = os.path.join(tmp, f"picture{tail}.ppm")
        out = subprocess.run([exe, "run", path, tail, "--ms", "60000", "--picture", ppm],
                             capture_output=True, text=True, errors="replace").stdout
        said = re.search(r"^picture (title|scene) \d+ ms (\d+)x(\d+)$", out, re.M)
        px = read_ppms(ppm)[0][1] if said else b""
        got = {at: px[(at[1] * w + at[0]) * 3:][:3].hex() for at in want}
        if ("ended 0" not in out.splitlines() or not said or said.group(1) != kind or
                (int(said.group(2)), int(said.group(3))) != (w, h) or any(got[at] not in want[at] for at in want)):
            fails.append(("picture", f"pictest {tail}: {what}: {said.group(0) if said else out!r}, pixels {got}"))
        else:
            print(f"  ok  picture {tail}: {what}")
    return fails


def midframe_checks(exe, path, tmp):
    """midframe.asm's box, erased and drawn again mid-frame: in every --every picture once it is up."""
    ppm = os.path.join(tmp, "midframe.ppm")
    out = subprocess.run([exe, "run", path, "--ms", "2600", "--every", "15", "--ppm", ppm],
                         capture_output=True, text=True, errors="replace").stdout
    frames = read_ppms(ppm) if os.path.exists(ppm) else []
    at = (100 * 320 + 160) * 3                       # the box's middle, white (colour 15)
    missing = [i for i, (w, px) in enumerate(frames) if i >= 20 and px[at:at + 3] != b"\xff\xff\xff"]
    if "ended 0" not in out.splitlines() or len(frames) < 150 or missing:
        return [("midframe", f"midframe: {len(frames)} pictures, {len(missing)} of them from the 20th on without the "
                             f"box (first {missing[:4]}) -- a picture taken mid-frame, not at the retrace")]
    print(f"  ok  midframe: {len(frames)} pictures at the retrace, the box erased and drawn mid-frame in every one")
    return []


def steady_checks(exe, path, tmp):
    """blinkbox.asm through Reduce flicker (dos16_steady()), every retrace's picture: how many lack the box,
    how often the restless line changed, and whether Auto found the program blinking what it draws."""
    fails = []

    def run(tail, mode, mouse=""):
        ppm = os.path.join(tmp, "blinkbox.ppm")
        out = subprocess.run([exe, "run", path, *([tail] if tail else []), "--ms", "7000", "--every", "1", "--ppm", ppm,
                              *(["--steady", mode] if mode else []), *(["--mouse", mouse] if mouse else [])],
                             capture_output=True, text=True, errors="replace").stdout
        frames = [px for w, px in read_ppms(ppm) if w == 320] if os.path.exists(ppm) else []
        box, line = (100 * 320 + 160) * 3, (130 * 320 + 160) * 3
        gone = [i for i, px in enumerate(frames) if px[box:box + 3] != b"\xff\xff\xff"]
        moved = sum(a[line:line + 3] != b[line:line + 3] for a, b in zip(frames, frames[1:]))
        return "ended 0" in out.splitlines() and len(frames) > 350, "steady from" in out, gone, moved, len(frames)

    def check(ok, what):
        if ok:
            print(f"  ok  steady: {what}")
        else:
            fails.append(("steady", f"steady: {what} -- NOT so"))

    ran, _, gone, _, n = run("", None)               # the control: the box really is missing
    check(ran and len(gone) > n // 5, f"without it {len(gone)} of {n} pictures lack the box")
    ran, _, gone, moved, n = run("", "on")
    check(ran and not gone, f"on: {len(gone)} of {n} pictures lack the box")
    check(ran and moved > n // 5, f"on: a line that never holds still changed {moved} times")
    ran, found, gone, _, n = run("", "auto")
    check(ran and found and gone and gone[-1] < n // 2, f"auto: found {found}, the box last missing in picture "
                                                        f"{gone[-1] if gone else None} of {n}")
    # The same blink with the mouse never still for a second, by position and locked, then left alone from 3 s.
    for how, step in (("over the window", "at {x} 50 320 200"), ("locked", "move {d} 0")):
        def moves(end):
            return ";".join(f"{ms} " + step.format(x=100 + i % 2 * 9, d=(-9, 9)[i % 2]) for i, ms in enumerate(range(5, end, 100)))
        ran, found, gone, _, n = run("", "auto", moves(7000))
        check(ran and not found and len(gone) > n // 5, f"auto does not judge while the mouse moves ({how}): found {found}")
        ran, found, gone, _, n = run("", "auto", moves(3000))
        check(ran and found, f"...and does once it is still ({how}): found {found}")
    ran, found, gone, _, n = run("s", "auto")
    check(ran and not found and len(gone) > n // 3, f"auto leaves a slow blink alone: found {found}, {len(gone)} of {n} without the box")
    ran, found, gone, _, n = run("b", "auto")
    check(ran and not found and len(gone) > n // 5, f"auto leaves a busy picture alone, a box blinking in it: found {found}")
    ran, _, gone, _, n = run("s", "on")
    check(ran and len(gone) > n // 3, f"on: a slow blink still shows, {len(gone)} of {n} without the box")
    return fails


def gfx_checks(exe, path):
    fails = []
    for key, (tail, mode, want, glyph) in GFX.items():
        want = dict(want)
        if glyph:
            g = font_of(glyph[0], glyph[1])[ord("A")]
            for y in range(glyph[1]):
                for x in range(8):
                    want[(x, glyph[2] + y)] = glyph[3] if g[y] >> (7 - x) & 1 else "000000"
        probe = ";".join(f"{x},{y}" for x, y in want)
        out = subprocess.run([exe, "run", path, tail, "--probe", probe], capture_output=True, text=True,
                             errors="replace")
        lines = out.stdout.splitlines()
        got = {(int(m.group(1)), int(m.group(2))): m.group(3)
               for m in (re.match(r"^pixel (\d+) (\d+) ([0-9a-f]{6})$", ln) for ln in lines) if m}
        bad = [f"({x},{y}) is {got.get((x, y), 'missing')}, not {c}" for (x, y), c in want.items() if got.get((x, y)) != c]
        if out.returncode or "ended 0" not in lines or mode not in lines or bad:
            fails.append((key, f"{key}: mode {tail} ran as " + " / ".join(ln for ln in lines if not ln.startswith("pixel"))
                          + (f"; {len(bad)} pixels wrong: " + "; ".join(bad[:4]) if bad else "")
                          + "".join(out.stderr.splitlines()[-3:])))
        else:
            print(f"  ok  {key}: {mode[4:]}, its checks passed and {len(want)} pixels are as drawn")
    out = subprocess.run([exe, "run", path, "T"], capture_output=True, text=True, errors="replace").stdout.splitlines()
    want = ["ended 0", "cursor 1 7", "row 0 Forty", "row 1 columns"]
    if [ln for ln in out if not ln.startswith(("ms ", "3d "))] != want:
        fails.append(("gfxT", "gfxT: 40-column text ran as " + " / ".join(out) + ", not " + " / ".join(want)))
    else:
        print("  ok  gfxT: 40 columns, the BDA and 0Fh say so, the rows read as printed")
    return fails


# vbetest.asm, a case a run: (its tail, what `run` says of the picture -- None for one that ends in text --
# and {(x, y): RRGGBB}). Each pixel is where the case's bank, line length or display start puts it, in the
# colours its palette or its pixel's bits say; the VGA's default DAC for the rest (13h's, under a packed mode).
VBE = {
    "vbeI": ("I", None, {}),
    "vbeB": ("B", "gfx VESA 640x480 256", {(0, 0): "ff0000", (256, 102): "00ff00", (639, 479): "0000ff",
                                           (10, 10): "ff0000", (1, 0): "000000", (255, 102): "000000"}),
    "vbeS": ("S", "gfx VESA 640x480 256", {(0, 0): "0000aa", (1, 0): "000000", (0, 1): "000000"}),
    "vbeF": ("F", "gfx VESA 640x480 256", {(512, 204): "0000aa", (0, 0): "000000"}),
    "vbeD": ("D", "gfx VESA 640x200 65536", {(0, 199): "ff0000", (0, 198): "000000"}),
    "vbeT": ("T", "gfx VESA 320x200 65536", {(0, 0): "00ff00", (1, 0): "000000"}),
    "vbeG": ("G", "gfx VESA 1024x768 256", {(0, 767): "aa0000", (1, 767): "000000"}),
    "vbeH": ("H", "gfx VESA 640x480 65536", {(0, 0): "ff0000", (1, 0): "00ff00", (2, 0): "0000ff", (3, 0): "000000"}),
    "vbeR": ("R", "gfx VESA 640x480 16777216", {(0, 0): "112233", (1, 0): "000000"}),
    "vbeW": ("W", "gfx VESA 640x480 16777216", {(1, 0): "abcdef", (0, 0): "000000"}),
    "vbe8": ("8", "gfx VESA 640x480 256", {(0, 0): "804020"}),
    "vbeP": ("P", "gfx VESA 800x600 16", {(799, 599): "ffff55", (0, 0): "aa0000", (1, 0): "000000"}),
    "vbeL": ("L", "gfx VESA 640x480 256", {}),
}
# vbelfb.asm, a DPMI client: the frame buffer through 0800h's mapping and the copied protected-mode interface.
VBE_LFB = {
    "lfbD": ("D", "gfx VESA 640x480 16777216", {(10, 0): "654321", (384, 24): "abcdef", (11, 0): "000000"}),
    "lfbP": ("P", "gfx VESA 640x480 256", {(0, 0): "ff0000"}),
}


# et4ktest.asm under --video et4000, a case a run: (its tail, the picture, {(x, y): RRGGBB}) -- each pixel where
# the case's bank, read bank, latch copy, map mask or display start puts it, in the VGA's default colours.
ET4K = {
    "et4kD": ("D", None, {}),
    "et4kM": ("M", "gfx ET4000 1024x768 256", {(0, 0): "aa0000", (564, 324): "00aa00", (0, 128): "5555ff",
                                               (16, 64): "aaaaaa", (0, 11): "0000aa", (3, 11): "aa0000",
                                               (0, 12): "ffffff", (1, 12): "000000", (0, 513): "ffff55",
                                               (3, 513): "ffff55"}),
    "et4kL": ("L", "gfx ET4000 1024x768 256", {}),
    "et4kS": ("S", "gfx ET4000 1024x768 256", {(0, 0): "ffff55", (1, 0): "000000"}),
    "et4kX": ("X", "gfx VGA 320x200 256", {(0, 0): "ff5555", (319, 199): "55ff55"}),
    "et4kP": ("P", "gfx VGA 640x480 16", {(0, 0): "aa0000", (3, 0): "aa0000", (4, 0): "000000", (8, 0): "000000",
                                          (639, 479): "aa0000"}),
}


def et4k_checks(exe, path):
    fails = []
    for key, (tail, mode, want) in ET4K.items():
        probe = ";".join(f"{x},{y}" for x, y in want)
        out = subprocess.run([exe, "run", path, tail, "--video", "et4000"] + (["--probe", probe] if probe else []),
                             capture_output=True, text=True, errors="replace")
        lines = out.stdout.splitlines()
        got = {(int(m.group(1)), int(m.group(2))): m.group(3)
               for m in (re.match(r"^pixel (\d+) (\d+) ([0-9a-f]{6})$", ln) for ln in lines) if m}
        bad = [f"({x},{y}) is {got.get((x, y), 'missing')}, not {c}" for (x, y), c in want.items() if got.get((x, y)) != c]
        if out.returncode or "ended 0" not in lines or (mode and mode not in lines) or bad:
            fails.append((key, f"{key}: case {tail} ran as " + " / ".join(ln for ln in lines if not ln.startswith(("pixel", "row")))
                          + (f"; {len(bad)} pixels wrong: " + "; ".join(bad[:4]) if bad else "")
                          + "".join(out.stderr.splitlines()[-3:])))
        else:
            print(f"  ok  {key}: {mode[4:] if mode else 'detected as VDDSVGA.386 detects it'}, its checks passed"
                  + (f" and {len(want)} pixels are as drawn" if want else ""))
    # The VGA is no ET4000: the key's bit stays clear, and detection stops at its first check.
    out = subprocess.run([exe, "run", path, "D", "--video", "vga"], capture_output=True, text=True, errors="replace")
    if "ended 1" not in out.stdout.splitlines():
        fails.append(("et4kD", "et4kD: the VGA card passed as an ET4000: " + " / ".join(out.stdout.splitlines()[:3])))
    else:
        print("  ok  et4kD: the VGA card is not taken for an ET4000")
    return fails


def vbe_checks(exe, path, lfb_path):
    fails = []
    for key, (tail, mode, want) in [*VBE.items(), *VBE_LFB.items()]:
        if key in VBE_LFB:
            path = lfb_path
        probe = ";".join(f"{x},{y}" for x, y in want)
        out = subprocess.run([exe, "run", path, tail] + (["--probe", probe] if probe else []), capture_output=True,
                             text=True, errors="replace")
        lines = out.stdout.splitlines()
        got = {(int(m.group(1)), int(m.group(2))): m.group(3)
               for m in (re.match(r"^pixel (\d+) (\d+) ([0-9a-f]{6})$", ln) for ln in lines) if m}
        bad = [f"({x},{y}) is {got.get((x, y), 'missing')}, not {c}" for (x, y), c in want.items() if got.get((x, y)) != c]
        if out.returncode or "ended 0" not in lines or (mode and mode not in lines) or bad:
            fails.append((key, f"{key}: case {tail} ran as " + " / ".join(ln for ln in lines if not ln.startswith("pixel"))
                          + (f"; {len(bad)} pixels wrong: " + "; ".join(bad[:4]) if bad else "")
                          + "".join(out.stderr.splitlines()[-3:])))
        else:
            print(f"  ok  {key}: {mode[4:] if mode else 'the blocks'}, its checks passed"
                  + (f" and {len(want)} pixels are as drawn" if want else ""))
    return fails


# voodoo.com's picture with the card's output on: the back buffer it filled green, its red square, the
# LFB's pixels (tools/w16/dos/voodoo.asm).
VOODOO_PIXELS = {(5, 5): "00ff00", (15, 15): "ff0000", (25, 15): "00ff00", (200, 100): "ffff00",
                 (300, 100): "ff0000", (301, 100): "00ff00", (401, 100): "0000ff", (402, 100): "ff0000",
                 (639, 479): "00ff00"}


def voodoo_checks(exe, files, tmp):
    """The card's picture once voodoo.com turns its output on; a machine with no card, with a DPMI host."""
    fails = []
    probe = ";".join(f"{x},{y}" for x, y in VOODOO_PIXELS)
    # On the CPU thread, then on a render thread of its own as the window draws it (--3d-thread): the
    # same steps, the same picture, and with "h" the program held a few frames ahead of the card.
    for extra, how in (([], "drawn on the CPU thread"), (["--3d-thread", "h"], "drawn on its own thread")):
        try:                                           # a render thread never woken hangs: a failure, not a stall
            out = subprocess.run([exe, "run", files["voodoo"], "--manager", "nodpmi", "--3d", "voodoo", "--probe",
                                  probe, "--jit-stats"] + extra, capture_output=True, text=True, errors="replace", timeout=120)
        except subprocess.TimeoutExpired:
            fails.append(("voodoo", f"voodoo {how}: still running after 120 s"))
            continue
        lines = out.stdout.splitlines()
        got = {(int(m.group(1)), int(m.group(2))): m.group(3)
               for m in (re.match(r"^pixel (\d+) (\d+) ([0-9a-f]{6})$", ln) for ln in lines) if m}
        bad = [f"({x},{y}) is {got.get((x, y), 'missing')}, not {c}" for (x, y), c in VOODOO_PIXELS.items()
               if got.get((x, y)) != c]
        stored = int((re.search(r"^jit (\d+) stores to the 3D card done in a block$", out.stdout, re.M) or [0, 0])[1])
        if out.returncode or "ended 0" not in lines or "gfx 3dfx 640x480 65536" not in lines or bad:
            fails.append(("voodoo", f"voodoo {how}: the card's picture ran as " + " / ".join(
                ln for ln in lines if not ln.startswith("pixel")) +
                (f"; {len(bad)} pixels wrong: " + "; ".join(bad[:4]) if bad else "")))
        elif stored < 7000:                            # 8000 in the loop, less those before it is translated
            fails.append(("voodoo", f"voodoo {how}: only {stored} of the loop's stores to the card were done in a block"))
        # One is the last frame's, let go as the run ends.
        elif extra and not re.search(r"^3d ([2-9]|\d\d+) swaps done before their retrace$", out.stdout, re.M):
            fails.append(("voodoo", f"voodoo {how}: no frame was drawn ahead of the retrace"))
        else:
            print(f"  ok  voodoo {how}: every step, 3dfx 640x480, {len(VOODOO_PIXELS)} pixels as drawn, and "
                  f"{stored} stores to the card done in translated code")
    # A snapshot taken while a fill waits behind a swap at the retrace (voodoo16.c's VOOD section):
    # restored, voodoo.com's own check that the fill lands only once the swap is done passes, and the
    # picture is the whole run's -- on either thread, and saved on the render thread, restored on the CPU's.
    base = [exe, "run", files["voodoo"], "--manager", "nodpmi", "--3d", "voodoo"]
    snap = os.path.join(tmp, "voodoo.dsnap")
    # Taken when the program says so, not at a time, which moves with the host's load: with the fill waiting
    # (2), or on the render thread, which does that swap early, with the second of two swaps waiting (1).
    for save_x, back_x, mark, how in (([], [], 2, "on the CPU thread"),
                                      (["--3d-thread"], ["--3d-thread"], 1, "on its own thread"),
                                      (["--3d-thread"], [], 2, "saved on its own thread, restored on the CPU's")):
        try:
            saved = subprocess.run(base + save_x + ["--save-at", f"mark{mark}", snap], capture_output=True,
                                   text=True, errors="replace", timeout=120)
            out = subprocess.run(base + back_x + ["--restore", snap, "--probe", probe], capture_output=True, text=True,
                                 errors="replace", timeout=120)
        except subprocess.TimeoutExpired:
            fails.append(("voodoosnap", f"voodoo snapshot {how}: still running after 120 s"))
            continue
        lines = out.stdout.splitlines()
        got = {(int(m.group(1)), int(m.group(2))): m.group(3)
               for m in (re.match(r"^pixel (\d+) (\d+) ([0-9a-f]{6})$", ln) for ln in lines) if m}
        bad = [f"({x},{y}) is {got.get((x, y), 'missing')}, not {c}" for (x, y), c in VOODOO_PIXELS.items()
               if got.get((x, y)) != c]
        if saved.returncode or out.returncode or "ended 0" not in lines or bad:
            fails.append(("voodoosnap", f"voodoo snapshot {how}: restored it ran as " + " / ".join(
                ln for ln in lines if not ln.startswith("pixel")) + saved.stdout[-300:] +
                (f"; {len(bad)} pixels wrong: " + "; ".join(bad[:4]) if bad else "")))
        else:
            print(f"  ok  voodoo snapshot {how}: taken with a swap waiting, restored, it ends as "
                  "the whole run did")
    # --record-3d begun at that snapshot: the card's state as restored heads the file, so its replay ends
    # on the picture the whole run's recording does (without it, a bare chip draws nothing it can show).
    whole, part = os.path.join(tmp, "voodoo_whole.rec"), os.path.join(tmp, "voodoo_part.rec")
    try:
        subprocess.run(base + ["--record-3d", whole], capture_output=True, timeout=120)
        subprocess.run(base + ["--restore", snap, "--record-3d", part], capture_output=True, timeout=120)
        last = [re.findall(r"(?m)^last picture ([0-9a-f]{16})$", subprocess.run(
            [exe, "voodoo-replay", f], capture_output=True, text=True, errors="replace", timeout=120).stdout)
            for f in (whole, part)]
    except subprocess.TimeoutExpired:
        last = [[], []]
    if not last[0] or last[0] != last[1]:
        fails.append(("voodooreplay", f"voodoo: a recording begun from a snapshot replays to {last[1]}, "
                                      f"the whole run's to {last[0]}"))
    else:
        print("  ok  voodoo: a recording begun from a snapshot replays to the whole run's last picture")
    end, rows, _, _ = run_rows(exe, [files["voodoo"], "--manager", "himem"])
    if end != "ended 2" or rows != ["DPMI HOST", "NO CARD"]:
        fails.append(("voodoo", f"voodoo: with no card under HIMEM: {end}, {rows}"))
    else:
        print("  ok  voodoo: no card fitted -- the PCI BIOS finds none, and HIMEM keeps its DPMI host")
    return fails


# mousetest W's timeline (tools/w16/dos/mousetest.asm says what each is for).
WHEEL_SCRIPT = "200 wheel 2;400 wheel -3;520 wheel 5;600 move 40 0;800 move 40 0"


def mouse_checks(exe, path, mousedemo):
    """mousetest.com's own checks, the text cursor's cell, the arrow's pixels in mode 13h, the WheelAPI
    and double speed, and the hardware text cursor."""
    fails = []
    out = subprocess.run([exe, "run", path, "W", "--mouse", WHEEL_SCRIPT, "--ms", "3000"],
                         capture_output=True, text=True, errors="replace")
    if out.returncode or "ended 0" not in out.stdout or "row 0 MOUSE OK" not in out.stdout:
        fails.append(("mouseW", "mouseW: " + " / ".join(out.stdout.splitlines() + out.stderr.splitlines()[-3:])))
    else:
        print("  ok  mouseW: the WheelAPI (11h, the handler's BH, 03h once, 05h FFFFh), double speed above 13h's "
              "threshold only, mickeys never doubled")
    # CGA's lines 6-7 are the BIOS's 13-14 in a 16-line cell; the cursor is the mouse's, at (6,25).
    out = subprocess.run([exe, "run", path, "H", "--shape", "--ms", "1000"], capture_output=True, text=True,
                         errors="replace")
    want = ["ended 0", "cursor 6 25", "shape 13 14"]
    got = [ln for ln in out.stdout.splitlines() if not ln.startswith(("ms ", "row "))]
    if out.returncode or got != want:
        fails.append(("mouseH", "mouseH: " + " / ".join(got) + ", not " + " / ".join(want)))
    else:
        print("  ok  mouseH: 0Ah's hardware cursor is the VGA's, at the mouse, in the BIOS's lines")
    out = subprocess.run([exe, "run", path, "--mouse", MOUSE_SCRIPT, "--cell", "6,25;6,24", "--ms", "3000"],
                         capture_output=True, text=True, errors="replace")
    lines = out.stdout.splitlines()
    # (200,48) is row 6, column 25: grey on black under the mask becomes black on grey; 24 untouched
    want = ["ended 0", "cell 6 25 20 70", "cell 6 24 20 07", "row 0 MOUSE OK"]
    if out.returncode or [ln for ln in lines if not ln.startswith(("ms ", "cursor "))] != want:
        fails.append(("mouse", "mouse: ran as " + " / ".join(lines + out.stderr.splitlines()[-3:]) +
                      ", not " + " / ".join(want)))
    else:
        print("  ok  mouse: the handler, 03h/05h/0Bh, PS/2 packets, the ranges, and the cursor's cell inverted")
    # The arrow's tip at (100,50) over colour 1: its first row cleared, its second white past the edge,
    # a pixel the masks keep, and one outside it.
    want = {(100, 50): "000000", (101, 51): "ffffff", (100, 51): "000000", (102, 50): "0000aa", (99, 50): "0000aa"}
    out = subprocess.run([exe, "run", path, "G", "--probe", ";".join(f"{x},{y}" for x, y in want)],
                         capture_output=True, text=True, errors="replace")
    got = {(int(m.group(1)), int(m.group(2))): m.group(3)
           for m in (re.match(r"^pixel (\d+) (\d+) ([0-9a-f]{6})$", ln) for ln in out.stdout.splitlines()) if m}
    bad = [f"({x},{y}) is {got.get((x, y), 'missing')}, not {c}" for (x, y), c in want.items() if got.get((x, y)) != c]
    if out.returncode or "ended 0" not in out.stdout or bad:
        first = out.stdout.splitlines()[0] if out.stdout else "no output"
        fails.append(("mouseG", f"mouseG: {first}; " + "; ".join(bad)))
    else:
        print(f"  ok  mouseG: the arrow in mode 13h, {len(want)} pixels through its masks")
    # mousedemo P through the PS/2 BIOS, the pointer unlocked: from the screen's middle (320,100 of the
    # text screen's 640x200) to (420,150) is 100 counts across and 50 down -- a pixel a count, where INT
    # 33h's mickeys (16 for 8 rows) would say 100 down.
    out = subprocess.run([exe, "run", mousedemo, "p", "--mouse", "200 at 320 200 640 400;300 at 420 300 640 400",
                          "--keys", "{w600}\\e"], capture_output=True, text=True, errors="replace")
    want = "row 0 PS/2 motion 100 across, 50 down. Buttons 0."
    if out.returncode or "ended 0" not in out.stdout or want not in out.stdout.splitlines():
        fails.append(("mouseP", "mouseP: " + " / ".join(out.stdout.splitlines()) + f", not {want!r}"))
    else:
        print("  ok  mouseP: an unlocked pointer's PS/2 counts are its motion in pixels, down as across")
    # A hundred moves in one millisecond: the mouse adds them up and reports at its sample rate, every
    # count arriving -- a packet a move filled the 8042's queue and lost the rest.
    burst = ";".join(["200 move 1 1"] * 100)
    out = subprocess.run([exe, "run", mousedemo, "p", "--mouse", burst, "--keys", "{w600}\\e"],
                         capture_output=True, text=True, errors="replace")
    want = "row 0 PS/2 motion 100 across, 100 down. Buttons 0."
    if out.returncode or "ended 0" not in out.stdout or want not in out.stdout.splitlines():
        fails.append(("mouseP", "mouseP: a burst: " + " / ".join(out.stdout.splitlines()) + f", not {want!r}"))
    else:
        print("  ok  mouseP: a hundred moves in a millisecond reach the program whole, at the mouse's sample rate")
    return fails


# sbdemo's parts, each run alone with its sound written out: what it must have played, measured
# from the samples (both channels): the pitch by rising zero crossings over the middle of the sound,
# how long it sounded, and its peak -- or, for "D", that a program only asking the card plays nothing.
SOUND = {
    # part: (Hz, the duration's range in ms, the peak's range)
    "S": (1193182 / 1193, (480, 560), (4000, 10000)),       # PIT counter 2, ~9 timer ticks
    "P": (22050 / 50, (693, 704), (15500, 17200)),          # 4400 + 5 x 2200 bytes at 22050 Hz
    "W": (22050 / 25, (197, 203), (7600, 8400)),            # 8820 words of stereo, +-8000
    "F": (49716 * 0x244 / (1 << 16), (480, 560), (1000, 20000)),   # F-number 244h, block 4
    # ADPCM at 4000 Hz, each a triangle whose peak is exact only when every step is as Creative's:
    "A": (4000 / 16, (495, 505), (4090, 4100)),             # 4 bits: +-4 eight times each way
    "B": (4000 / 24, (493, 503), (3066, 3076)),             # 2.6 bits: +-2 twelve times each way
    "C": (4000 / 4, (495, 505), (12280, 12290)),            # 2 bits: the top step's +-48
    # MIDI through toy-gm.sf2's flute: 9 ticks, then the note off by running status, its release after
    "M": (440.0, (480, 600), (2000, 12000)),                # MPU-401 UART, an active-sensing byte inside
    "I": (220.0, (480, 600), (2000, 12000)),                # the DSP's 38h, then its UART mode
    "E": (1193182 / 1331, (965, 995), (5000, 10000)),       # two BELs: the BIOS's beep, twice 31/64 s
    # pwmtest.com: the speaker's pulse width set at ~16 kHz, 16 periods narrow then 16 wide
    "pwm": (1193182 / 74 / 32, (480, 520), (5000, 10000)),
}


def wav_channels(path):
    with open(path, "rb") as fh:
        b = fh.read()
    n = (len(b) - 44) // 4
    s = struct.unpack(f"<{2 * n}h", b[44:44 + 4 * n])
    return s[0::2], s[1::2]


def measure(ch, rate=48000, thr=300):
    """(Hz, ms sounding, peak) of one channel; None when silent."""
    on = [i for i, v in enumerate(ch) if abs(v) > thr]
    if not on:
        return None
    a, b = on[0], on[-1]
    m0, m1 = a + (b - a) // 10, b - (b - a) // 10
    ups = [i for i in range(max(m0, 1), m1) if ch[i - 1] < 0 <= ch[i]]
    hz = (len(ups) - 1) * rate / (ups[-1] - ups[0]) if len(ups) > 2 else 0.0
    return hz, (b - a) * 1000 / rate, max(abs(v) for v in ch[a:b + 1])


# cardtest's lines on each card (tools/w16/dos/cardtest.asm): BLASTER, the DSP's version, the FM chip
# by its status bits, the MPU-401, the mixer's 22h written and read back and the SB16's own 30h.
CARDS = {
    "sb16": ["BLASTER A220 I7 D1 H5 P330 T6", "DSP 4.05", "FM OPL3", "MPU yes", "MIXER CC C8"],
    "sbpro2": ["BLASTER A220 I7 D1 T4", "DSP 3.02", "FM OPL3", "MPU none", "MIXER CC 0A"],
    "sb2": ["BLASTER A220 I7 D1 T3", "DSP 2.01", "FM OPL2", "MPU none", "MIXER FF FF"],
    "adlib": ["BLASTER none", "DSP none", "FM OPL2", "MPU none", "MIXER FF FF"],
    "speaker": ["BLASTER none", "DSP none", "FM none", "MPU none", "MIXER FF FF"],
}
# emstest under each memory setting: its rows, then the last-run record's lines (XMS 08h's free KB in
# hex, within the cap; EMS's total and free pages; XMS's free again with 8 pages of EMS held).
EMS = {
    "default": ([], ["XMS 4000", "EMS 0400 0400", "XMS 3F80", "EMS OK"], ["exit 0", "used xms 64", "used ems 128"]),
    "4 MB": (["--mem", "4"], ["XMS 1000", "EMS 0100 0100", "XMS 0F80", "EMS OK"],
             ["exit 0", "used xms 64", "used ems 128"]),
    "no EMS": (["--manager", "noems"], ["XMS 4000", "NO EMS"], ["exit 0"]),
}

# v86test under each memory manager: MS-DOS 6.22's answers on the reference VM, EMM386's and HIMEM's; with
# a command tail it then runs LGDT: HIMEM's bare real mode takes it (the program's own protected mode),
# EMM386's V86 mode stops the program with advice, as EMM386 would refuse it.
EMM386_FACE = ["PSP KEPT", "SMSW 0011", "IOPL 3", "CR0 00000011"]
HIMEM_FACE = ["PSP KEPT", "SMSW 0010", "IOPL 0", "CR0 00000010"]
LGDT_STOP = "LGDT: it switches the CPU itself; set its memory manager to HIMEM only"
# The processor (tools/w16/dos/cputest.asm): what told a 486 from a 386, and the 486's instructions.
CPU = {
    "486": ("ended 0", ["DPMI 4 AC 1", "486 OK"]),
    "386": ("stopped unimplemented instruction at ????:013C: BSWAP is a 486 instruction; the program's Processor "
            "is set to 386", ["DPMI 3 AC 0"]),       # ????: the program's segment, where DOS's data ends
}

V86 = {
    "EMM386": ([], EMM386_FACE, "ended 0"),
    "EMM386 NOEMS": (["--manager", "noems"], EMM386_FACE, "ended 0"),
    "HIMEM only": (["--manager", "himem"], HIMEM_FACE, "ended 0"),
    "HIMEM only, LGDT": (["L", "--manager", "himem"], HIMEM_FACE, "ended 0"),
    "EMM386, LGDT": (["L"], EMM386_FACE, LGDT_STOP),
}


# The "Run with HIMEM only" offer (dos16_refused_emm()): emmref.com by its tail, under a manager -- the end, the
# rows, and the last-run record, whose `refused emm386` line is the offer's word. Raised for a process that
# looks for EMM386 and quits at once, the wrapper's child too (the run itself ends 0), and the LGDT stop;
# never for a program that uses EMS, one that ran on past DOS16_REFUSE_MS, or under NOEMS / HIMEM only.
REFUSED = "refused emm386"
REFUSE = {
    "refuses under EMM386": ([], "ended 1", ["REMOVE EMM386"], ["exit 1", REFUSED]),
    "the wrapper's child refuses": (["C"], "ended 0", ["REMOVE EMM386", "WRAPPER"], ["exit 0", REFUSED]),
    "uses EMS": (["E"], "ended 0", ["EMS USED"], ["exit 0"]),
    "quits after 6 s": (["W", "--ms", "9000"], "ended 1", ["LATE"], ["exit 1"]),
    "LGDT under EMM386": (["L"], LGDT_STOP, [], [REFUSED]),
    "NOEMS finds no EMS": (["--manager", "noems"], "ended 0", ["NO EMS"], ["exit 0"]),
    "HIMEM only finds no EMS": (["--manager", "himem"], "ended 0", ["NO EMS"], ["exit 0"]),
    "LGDT under HIMEM only": (["L", "--manager", "himem"], "ended 0", [], ["exit 0"]),
    "Windows' broadcast under EMM386": (["B"], "ended 1", ["CANNOT RUN WINDOWS"], ["exit 1", REFUSED]),
    "Windows' broadcast under HIMEM only": (["B", "--manager", "himem"], "ended 0", ["WINDOWS STARTS"], ["exit 0"]),
}


def run_rows(exe, args, cwd=None):
    out = subprocess.run([exe, "run"] + args, capture_output=True, text=True, errors="replace", cwd=cwd).stdout
    lines = out.splitlines()
    rows = [re.sub(r"^row \d+ ", "", ln).rstrip() for ln in lines if ln.startswith("row ")]
    return (lines[0] if lines else ""), [r for r in rows if r.strip()], [ln[5:] for ln in lines if ln.startswith("last ")], out


def machine_checks(exe, files, tmp):
    """Stage 5's machine: the sound cards, EMS and the memory cap, MOUNT, the last-run lines, the processor."""
    fails = []
    for cpu, (end_want, want) in CPU.items():
        for jit in ([], ["--no-jit"]):
            end, rows, _, out = run_rows(exe, [files["cputest"], "--cpu", cpu] + jit)
            if not re.fullmatch(re.escape(end_want).replace(r"\?\?\?\?", "[0-9A-F]{4}"), end) or rows != want:
                fails.append(("cpu", f"cputest as a {cpu}{' interpreted' if jit else ''}: ran as\n{out}not\n" +
                              "\n".join([end_want] + want)))
            else:
                print(f"  ok  a {cpu}{' interpreted' if jit else ''}: {', '.join(want)}" +
                      ("" if end_want.startswith("ended") else "; BSWAP stops it, named"))
    for card, want in CARDS.items():
        end, rows, _, out = run_rows(exe, [files["cardtest"], "--card", card])
        if end != "ended 0" or rows != want:
            fails.append(("cards", f"cardtest on {card}: ran as\n{out}not\n" + "\n".join(want)))
        else:
            print(f"  ok  {card}: {', '.join(want)}")
    for what, (args, want, last) in EMS.items():
        end, rows, got_last, out = run_rows(exe, [files["emstest"], "--last"] + args)
        key = "memcap" if args[:1] == ["--mem"] else "ems"
        if end != "ended 0" or rows != want or got_last != last:
            fails.append((key, f"emstest ({what}): ran as\n{out}not\n" + "\n".join(want + last)))
        else:
            print(f"  ok  EMS ({what}): {', '.join(want)}; the record says {', '.join(last[1:]) or 'nothing used'}")
    for what, (args, want, end_want) in V86.items():
        end, rows, _, out = run_rows(exe, [files["v86test"]] + args)
        ended = end == end_want if end_want.startswith("ended") else \
            end.startswith("stopped privileged instruction at ") and end.endswith(end_want)
        if not ended or rows != want:
            fails.append(("v86", f"v86test ({what}): ran as\n{out}not\n" + "\n".join([end_want] + want)))
        else:
            print(f"  ok  {what}: {', '.join(want)}" + ("; LGDT stops it with advice" if not end_want.startswith("ended")
                                                       else "; LGDT taken" if args[:1] == ["L"] else ""))
    for what, (args, end_want, want, last) in REFUSE.items():
        end, rows, got_last, out = run_rows(exe, [files["emmref"], "--last"] + args)
        ended = end == end_want if end_want.startswith("ended") else \
            end.startswith("stopped privileged instruction at ") and end.endswith(end_want)
        if not ended or rows != want or got_last != last:
            fails.append(("refuse", f"emmref ({what}): ran as\n{out}not\n" + "\n".join([end_want] + want + last)))
        else:
            print(f"  ok  emmref, {what}: " + ("offered HIMEM only" if REFUSED in last else "no offer"))
    # At a DOS prompt the machine runs on, so the window's offer runs the refusing line again: here the
    # prompt's first line (dos16_boot_shell()), shown after the prompt as typed and kept as the one typed.
    end, rows, _, out = run_rows(exe, [os.path.dirname(files["emmref"]), "EMMREF B", "--last", "--ms", "1000"])
    if not end.startswith("running") or rows[2:4] != ["C:\\>EMMREF B", "CANNOT RUN WINDOWS"] or \
            'refusal 3 1 "EMMREF B"' not in out.splitlines():
        fails.append(("refuse", f"emmref B as a prompt's first line: ran as\n{out}"))
    else:
        print("  ok  emmref B typed at a prompt: Windows' refusal, and its line kept for the offer to run again")
    # MOUNT at the prompt: a folder made drive D:, used, listed, taken away; C: stays.
    folder = os.path.join(tmp, "mount")
    os.makedirs(os.path.join(folder, "other"), exist_ok=True)
    with open(os.path.join(folder, "other", "inside.txt"), "wb") as fh:
        fh.write(b"inside\r\n")
    other = os.path.realpath(os.path.join(folder, "other"))
    end, rows, _, out = run_rows(exe, [folder, "--keys", "cls\\rmount d other\\rd:\\rtype inside.txt\\rvol\\rc:\\r"
                                       "mount -u d\\rd:\\rmount -u c\\r", "--ms", "16000"], cwd=folder)
    said = f"Drive D is mounted as local directory {other}"   # as the screen's 80 columns wrap it
    want = ["C:\\>mount d other"] + [said[i:i + 80].rstrip() for i in range(0, len(said), 80)] + ["C:\\>d:", "D:\\>type inside.txt",
            "inside", "D:\\>vol", " Volume in drive D is OTHER", "D:\\>c:", "C:\\>mount -u d",
            "Drive D has successfully been removed.", "C:\\>d:", "Invalid drive specification", "C:\\>mount -u c",
            "Drive C is the current drive and can't be removed.", "C:\\>"]
    if rows != want:
        fails.append(("mount", f"MOUNT: ran as\n{out}not\n" + "\n".join(want)))
    else:
        print("  ok  MOUNT: a folder made drive D:, typed from, labelled by its name, taken away; C: kept")
    # The last run's video modes, in the order first seen, each once.
    end, rows, last, out = run_rows(exe, [files["gfxtest"], "1", "--last"])
    if last != ["exit 0", "used mode 13"]:
        fails.append(("last", f"gfxtest 1's record: {last}, not exit 0 and mode 13\n{out}"))
    else:
        print("  ok  last run: exit 0, used mode 13")
    return fails


def sound_checks(exe, path, tmp, pwm):
    fails = []
    for part in ("D",) + tuple(SOUND):
        wav = os.path.join(tmp, f"sound-{part}.wav")
        args = [pwm] if part == "pwm" else [path, part]
        out = subprocess.run([exe, "run", *args, "--ms", "4000", "--wav", wav, "--sf2", SF2], capture_output=True,
                             text=True, errors="replace").stdout
        if "ended 0" not in out or (part != "pwm" and "row 0 SOUND OK" not in out):
            fails.append((f"sound {part}", f"sbdemo {part}: did not end with SOUND OK:\n{out}"))
            continue
        if part == "D":
            if "sound unused" not in out:
                fails.append(("sound D", f"sbdemo D: only asking the card made the machine sound:\n{out}"))
            else:
                print("  ok  sound D: DSP 4.05, its test register and copyright, the mixer, BLASTER, an OPL3 "
                      "detected by its timer -- and nothing played")
            continue
        hz, (lo, hi), (plo, phi) = SOUND[part]
        for side, ch in zip("LR", wav_channels(wav)):
            if part == "pwm":                          # the 16 kHz carrier out: an average over its period
                ch = [(ch[i - 2] + ch[i - 1] + ch[i]) // 3 for i in range(2, len(ch))]
            m = measure(ch)
            if not m:
                fails.append((f"sound {part}", f"sbdemo {part}: channel {side} is silent"))
            elif abs(m[0] - hz) > hz * (0.01 if part in "MI" else 0.005) or not lo <= m[1] <= hi or not plo <= m[2] <= phi:
                fails.append((f"sound {part}", f"sbdemo {part}: channel {side} played {m[0]:.2f} Hz for {m[1]:.1f} ms "
                                       f"peaking at {m[2]}, not {hz:.2f} Hz for {lo}-{hi} ms peaking in {plo}-{phi}"))
            elif side == "L":
                print(f"  ok  sound {part}: {m[0]:.2f} Hz (want {hz:.2f}) for {m[1]:.1f} ms, peak {m[2]}")
    return fails


# --- the CD-ROM drive (cdrom16.c): MSCDEX, a .cue's tracks and its music ---------------------------

CD_RATE, CD_HZ = 44100, 441.0                  # track 2's tone: 100 samples a period
T2_SECONDS, T3_SECONDS = 3, 2


def cd_tone(hz, seconds):
    """16-bit stereo PCM at 44.1 kHz, the tone on both sides."""
    n = CD_RATE * seconds
    return b"".join(struct.pack("<hh", v, v) for v in
                    (int(8000 * math.sin(2 * math.pi * hz * i / CD_RATE)) for i in range(n)))


def cd_raw(cooked):
    """An ISO's 2048-byte blocks as MODE1/2352 sectors: sync, header (MSF from 00:02:00), data, zeros."""
    out = bytearray()
    for b in range(len(cooked) // 2048):
        f = b + 150
        bcd = lambda v: (v // 10) << 4 | v % 10   # noqa: E731
        out += b"\x00" + b"\xff" * 10 + b"\x00" + bytes([bcd(f // 4500), bcd(f // 75 % 60), bcd(f % 75), 1])
        out += cooked[b * 2048:(b + 1) * 2048] + b"\x00" * 288
    return bytes(out)


def cd_discs(tmp):
    """The made discs, by name: each a path to open (a .cue or an .iso), and the data track's frames."""
    root = os.path.join(tmp, "cdroot")
    os.makedirs(root, exist_ok=True)
    with open(os.path.join(root, "README.TXT"), "w") as fh:
        fh.write("a made disc\n")
    iso = os.path.join(tmp, "cdtest.iso")
    subprocess.run(["xorriso", "-as", "mkisofs", "-quiet", "-V", "CDTEST", "-o", iso, root], check=True,
                   capture_output=True)
    cooked = open(iso, "rb").read()
    data = cd_raw(cooked)
    frames = len(data) // 2352
    t2, t3 = cd_tone(CD_HZ, T2_SECONDS), cd_tone(CD_HZ * 2, T3_SECONDS)
    discs = {"iso": iso}
    d = os.path.join(tmp, "bin")
    os.makedirs(d)
    with open(os.path.join(d, "CDTEST.BIN"), "wb") as fh:     # one file, the sheet naming it in lower case
        fh.write(data + t2 + t3)
    m = lambda f: f"{f // 4500:02d}:{f // 75 % 60:02d}:{f % 75:02d}"   # noqa: E731
    with open(os.path.join(d, "cdtest.cue"), "w") as fh:
        fh.write(f'FILE "cdtest.bin" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n'
                 f'  TRACK 02 AUDIO\n    PREGAP 00:02:00\n    INDEX 01 {m(frames)}\n'
                 f'  TRACK 03 AUDIO\n    INDEX 01 {m(frames + T2_SECONDS * 75)}\n')
    discs["bin"] = os.path.join(d, "cdtest.cue")
    for kind, ext, enc in (("wave", "wav", []), ("flac", "flac", []), ("ogg", "ogg", ["-c:a", "libvorbis", "-q:a", "6"]),
                           ("mp3", "mp3", ["-c:a", "libmp3lame", "-b:a", "192k"])):
        d = os.path.join(tmp, kind)
        os.makedirs(d)
        with open(os.path.join(d, "data.bin"), "wb") as fh:
            fh.write(data)
        for n, pcm in (("t2", t2), ("t3", t3)):
            raw = os.path.join(d, n + ".pcm")
            with open(raw, "wb") as fh:
                fh.write(pcm)
            subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "s16le", "-ar", str(CD_RATE), "-ac", "2",
                            "-i", raw, *enc, os.path.join(d, f"{n}.{ext}")], check=True)
        typ = "WAVE" if kind in ("wave", "flac", "ogg") else "MP3"
        with open(os.path.join(d, "disc.cue"), "w") as fh:
            fh.write(f'FILE "data.bin" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n'
                     f'FILE "t2.{ext}" {typ}\n  TRACK 02 AUDIO\n    PREGAP 00:02:00\n    INDEX 01 00:00:00\n'
                     f'FILE "t3.{ext}" {typ}\n  TRACK 03 AUDIO\n    INDEX 01 00:00:00\n')
        discs[kind] = os.path.join(d, "disc.cue")
    return discs, frames


def cd_checks(exe, path, tmp):
    """cdtest.com against each made disc: MSCDEX's answers, the sector it reads, and the music it plays."""
    fails = []
    if not shutil.which("xorriso") or not shutil.which("ffmpeg"):
        return [("cd", "the CD checks need xorriso and ffmpeg on the host")]
    discs, frames = cd_discs(tmp)
    rb = lambda lba: f"{(lba + 150) // 4500:02d}:{(lba + 150) // 75 % 60:02d}:{(lba + 150) % 75:02d}"   # noqa: E731
    t2 = frames + 150                                  # after the PREGAP
    head = ["DRIVES 01 D", "VER 0215", "CD D 5AD8 ADAD"]
    toc = [f"TRACKS 01-03 {rb(t2 + (T2_SECONDS + T3_SECONDS) * 75)}", f"T1 {rb(0)} D", f"T2 {rb(t2)} A",
           f"T3 {rb(t2 + T2_SECONDS * 75)} A"]
    tail = ["LABEL CDTEST", "VTOC 01"]
    for name, disc in discs.items():
        args = [path] + ([] if name == "iso" else ["P"]) + ["--cd", disc, "--ms", "6000"]
        wav = os.path.join(tmp, f"cd-{name}.wav")
        _, rows, _, out = run_rows(exe, args + ["--wav", wav])
        end = next((ln for ln in out.splitlines() if ln.startswith(("ended", "stopped"))), "")
        want = head + ([f"TRACKS 01-01 {rb(len(open(disc, 'rb').read()) // 2048)}", f"T1 {rb(0)} D"]
                       if name == "iso" else toc) + tail
        got = [r for r in rows if not r.startswith(("Q ", "BUSY", "PAUSED", "RESUMED", "STOPPED", "CD OK"))]
        if end != "ended 0" or "CD OK" not in rows:
            fails.append(("cd", f"{name}: did not end with CD OK ({end}):\n{out}"))
            continue
        if name == "mp3":                              # an encoder's delay and padding move track 3 and the end
            keep = (0, 1, 2, 4, 5, 7, 8)
            got, want = [got[i] for i in keep if i < len(got)], [want[i] for i in keep]
        if got != want:
            fails.append(("cd", f"{name}: MSCDEX answered\n  " + "\n  ".join(got) + "\nnot\n  " + "\n  ".join(want)))
            continue
        if name == "iso":
            print(f"  ok  cd {name}: an .iso alone is one data track, its label read through READ LONG and 1505h")
            continue
        play = [r for r in rows if r.startswith(("Q ", "BUSY", "PAUSED", "RESUMED", "STOPPED"))]
        if play[0] not in ("Q 02 01 00:00", "Q 02 01 00:01") or play[1:] != ["BUSY 1", "PAUSED 1", "RESUMED 1",
                                                                             "STOPPED 0 0"]:
            fails.append(("cd", f"{name}: the music's state went " + ", ".join(play)))
            continue
        m = measure(wav_channels(wav)[0])
        if not m or abs(m[0] - CD_HZ) > CD_HZ * 0.005 or not 1300 <= m[1] <= 1700:
            fails.append(("cd", f"{name}: played {m and f'{m[0]:.2f} Hz for {m[1]:.0f} ms'}, not {CD_HZ} Hz "
                                "for about 1.5 s"))
            continue
        print(f"  ok  cd {name}: MSCDEX's drive and TOC, the label, track 2 played at {m[0]:.2f} Hz for {m[1]:.0f} ms, "
              f"paused, resumed and stopped")
    # A snapshot taken while the music plays (dossnap16.c's CDRM): restored, it sounds as the run went on.
    snap, a, b = (os.path.join(tmp, f) for f in ("cd.snap", "cd-a.wav", "cd-b.wav"))
    run_rows(exe, [path, "P", "--cd", discs["ogg"], "--ms", "3000", "--save-at", "1200", snap, "--wav", a])
    run_rows(exe, [path, "P", "--cd", discs["ogg"], "--ms", "3000", "--restore", snap, "--wav", b])
    whole, back = (wav_channels(f)[0] if os.path.exists(f) else () for f in (a, b))
    tail = whole[1200 * 48:]
    if not back or not any(back) or list(back[:len(tail)]) != list(tail[:len(back)]):
        fails.append(("cd", f"a snapshot taken at 1200 ms, playing: the restored run's {len(back)} samples are not the "
                            "whole run's from there"))
    else:
        print(f"  ok  cd snapshot: restored mid-track, its {len(back)} samples are the whole run's from 1200 ms")
    return fails


def read_ppms(path):
    data = open(path, "rb").read()
    frames, at = [], 0
    while at < len(data):
        m = re.match(rb"P6\n(\d+) (\d+)\n255\n", data[at:])
        w, h = int(m.group(1)), int(m.group(2))
        at += m.end()
        frames.append((w, data[at:at + w * h * 3]))
        at += w * h * 3
    return frames


def pixel_checks(exe, tmp):
    """The made screen of dos16_check render: row 0 is A (1Fh), C4h (07h), B3h (07h), B (8Eh: blinking
    yellow), DBh (4Eh); the cursor is at row 1, column 0, scan lines 13-14."""
    out = os.path.join(tmp, "screen.ppm")
    if subprocess.run([exe, "render", out]).returncode:
        return ["render: the driver failed"]
    (w, lit), (_, off) = read_ppms(out)
    g = font()

    def px(frame, x, y):
        i = (y * w + x) * 3
        return tuple(frame[i:i + 3])

    fails = []
    white, blue, grey, black, yellow = (255, 255, 255), (0, 0, 170), (170, 170, 170), (0, 0, 0), (255, 255, 85)
    for y in range(16):                    # 'A' in white on blue, dot for dot
        for x in range(8):
            want = white if g[ord("A")][y] >> (7 - x) & 1 else blue
            if px(lit, x, y) != want:
                fails.append(f"pixels: 'A' row {y} dot {x} is {px(lit, x, y)}, not {want}")
                break
    row = next(y for y in range(16) if g[0xC4][y] & 1)       # the line of C4h reaches its 8th dot
    if px(lit, 9 + 8, row) != grey:
        fails.append("pixels: C4h's ninth dot is not repeated from its eighth (box lines would break)")
    rowb = next(y for y in range(16) if g[0xB3][y] & 0x18)
    if px(lit, 18 + 8, rowb) != black:
        fails.append("pixels: B3h's ninth dot is not blank (only C0h-DFh repeat it)")
    by = next(y for y in range(16) if g[ord("B")][y] & 0x40)
    if px(lit, 27 + 1, by) != yellow or px(off, 27 + 1, by) != black:
        fails.append("pixels: the blinking B is not lit then gone")
    if px(lit, 4, 16 + 13) != grey or px(lit, 8, 16 + 14) != grey or px(off, 4, 16 + 13) != black:
        fails.append("pixels: the cursor is not on scan lines 13-14 of its cell, blinking")
    return fails


def screen(exe, path, keys, ms, at=None):
    """A run's rows that are not blank, as text, and its first line."""
    args = [exe, "run", path, "--keys", keys, "--ms", str(ms)] + (["--at", str(at)] if at else [])
    out = subprocess.run(args, capture_output=True, text=True, errors="replace").stdout.splitlines()
    rows = [re.sub(r"^row \d+ ", "", ln).rstrip() for ln in out if ln.startswith("row ")]
    return (out[0] if out else ""), [r for r in rows if r.strip()]


OW = os.path.expanduser(os.environ.get("SAUNAOS_OW", "~/CodingProjects/saunaos-other/openwatcom/ow"))
DOOM_DOS = os.path.expanduser(os.environ.get("SAUNAOS_DOOM_DOS", "~/CodingProjects/saunaos-other/doom-dos/game"))
# Tyrian 2.1, the authors' freeware release, and the tyrian.cfg its own first-run setup wrote (FM music,
# Sound Blaster effects): without one it stops at that setup screen. Tyrian 2000 (game/tyrian2000) takes
# the same file.
TYRIAN = os.path.expanduser(os.environ.get("SAUNAOS_TYRIAN", "~/CodingProjects/saunaos-other/tyrian"))
DOS4GW_HELLO = rb"""#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
    char *p = malloc(1 << 20);
    printf("Hello from DOS/4GW, argc %d, malloc %s\n", argc, p ? "ok" : "failed");
    return 3;
}
"""


DOOM_NEWGAME = ["--keys", "\\e\\r\\r\\r", "--at", "2300"]   # Escape, then New Game, the episode, the skill


def doom_level(exe, path, tmp, fail, label):
    """DOOM at `path` started a new game from the keyboard: a level in the view and the status bar
    below it, its code run translated."""
    ppm = os.path.join(tmp, "doom-game.ppm")
    out = subprocess.run([exe, "run", path, "--ms", "4300", "--ppm", ppm, "--jit-stats"] + DOOM_NEWGAME,
                         capture_output=True, text=True, errors="replace")
    frames = read_ppms(ppm) if os.path.exists(ppm) else []
    stats = re.search(r"^jit (\d+) blocks, (\d+) of (\d+) instructions translated$", out.stdout, re.M)
    if not frames or frames[-1][0] != 320:
        fail("doom", f"{label} drew no game picture:\n  " + "\n  ".join(out.stdout.splitlines()[:6]))
        return
    w, px = frames[-1]

    def at(x, y):
        i = (y * w + x) * 3
        return tuple(px[i:i + 3])
    bar = [at(x, 190) for x in range(0, 320, 8)]
    view = {at(x, y) for x in range(0, 320, 4) for y in range(8, 160, 4)}
    if len(set(bar)) < 4 or len(view) < 24:
        fail("doom", f"{label}'s game picture is not a level and its status bar: {len(view)} colours in the view, "
                     f"{len(set(bar))} along the bar")
    elif not stats or int(stats.group(2)) * 10 < int(stats.group(3)) * 9:
        fail("doom", f"{label}'s code did not run translated: " + (stats.group(0) if stats else "no JIT stats"))
    else:
        print(f"  ok  {label}: a new game from the keyboard, the level drawn ({len(view)} colours), "
              f"{int(stats.group(2)) * 100 // int(stats.group(3))}% of its instructions translated")


def extender_programs(exe, tmp, fail):
    """32-bit programs under the DPMI host, when this machine has them (local only, as the MS-DOS tools
    are): Open Watcom's DOS/4GW run twice from a batch file, and DOOM 1.9's DOS executable -- a new
    game started from the keyboard, the JIT's picture against the interpreter's byte for byte, the
    status bar as DOOM draws a new game's, and its quit to the ENDOOM screen."""
    wcl = os.path.join(OW, "binl64", "wcl386")
    if not os.path.exists(wcl) or not os.path.exists(os.path.join(OW, "binw", "dos4gw.exe")):
        print(f"  --  DOS/4GW: SKIPPED -- no Open Watcom at {OW} (its DOS/4GW stays local)")
    else:
        c = os.path.join(tmp, "dos4gw")
        os.makedirs(c, exist_ok=True)
        with open(os.path.join(c, "hello.c"), "wb") as fh:
            fh.write(DOS4GW_HELLO)
        env = dict(os.environ, WATCOM=OW, INCLUDE=os.path.join(OW, "h"),
                   PATH=os.path.join(OW, "binl64") + os.pathsep + os.environ.get("PATH", ""))
        subprocess.run([wcl, "-q", "-bt=dos", "-l=dos4g", "hello.c"], cwd=c, env=env, check=True,
                       capture_output=True)
        shutil.copy(os.path.join(OW, "binw", "dos4gw.exe"), c)
        with open(os.path.join(c, "twice.bat"), "wb") as fh:
            fh.write(b"@echo off\r\nhello a\r\nhello b c\r\nif errorlevel 3 echo three\r\n")
        out = subprocess.run([exe, "run", os.path.join(c, "twice.bat"), "--ms", "5000"], capture_output=True,
                             text=True, errors="replace")
        rows = [re.sub(r"^row \d+ ", "", ln) for ln in out.stdout.splitlines() if ln.startswith("row ")]
        banner = ["DOS/4GW Protected Mode Run-time  Version 1.97", "Copyright (c) Rational Systems, Inc. 1990-1994"]
        want = banner + ["Hello from DOS/4GW, argc 2, malloc ok"] + banner + ["Hello from DOS/4GW, argc 3, malloc ok",
                                                                            "three"]
        if out.returncode or rows != want:
            fail("dos4gw", "DOS/4GW twice from a batch file ran as\n  " + "\n  ".join(rows + out.stderr.splitlines()[-5:]))
        else:
            print("  ok  DOS/4GW: a 32-bit C program twice from a batch file, the second client after the first's end")

    if not all(os.path.exists(os.path.join(DOOM_DOS, f)) for f in ("DOOM.EXE", "DOOM1.WAD")):
        print(f"  --  DOOM: SKIPPED -- no DOOM.EXE and DOOM1.WAD in {DOOM_DOS} (id's files stay local)")
        return
    d = os.path.join(tmp, "doom")
    os.makedirs(d, exist_ok=True)
    for f in ("DOOM.EXE", "DOOM1.WAD"):
        shutil.copy(os.path.join(DOOM_DOS, f), d)
    newgame = DOOM_NEWGAME
    pics = {}
    ppms = {how: os.path.join(tmp, f"doom-{how}.ppm") for how in ("jit", "no-jit")}
    for (how, ppm), out in zip(ppms.items(), side_by_side(
            [[exe, "run", os.path.join(d, "DOOM.EXE"), "--ms", "3200", "--ppm", ppm] + newgame
             + (["--no-jit"] if how == "no-jit" else []) for how, ppm in ppms.items()])):
        pics[how] = open(ppm, "rb").read() if os.path.exists(ppm) else b""
        if out.returncode or not out.stdout.startswith("running after"):
            fail("doom", f"DOOM ({how}) ran as\n  " + "\n  ".join(out.stdout.splitlines()[:6] + out.stderr.splitlines()[-5:]))
    if pics["jit"] and pics["jit"] != pics["no-jit"]:
        fail("doom", "DOOM's picture through the JIT is not the interpreter's")
    elif pics["jit"]:
        print("  ok  DOOM: the picture as the JIT runs it is the interpreter's, byte for byte, 3.2 s in")

    doom_level(exe, os.path.join(d, "DOOM.EXE"), tmp, fail, "DOOM")

    out = subprocess.run([exe, "run", os.path.join(d, "DOOM.EXE"), "--ms", "8000", "--keys", "{k68}y", "--at", "2600"],
                         capture_output=True, text=True, errors="replace")
    rows = [re.sub(r"^row \d+ ", "", ln) for ln in out.stdout.splitlines() if ln.startswith("row ")]
    if out.returncode or not out.stdout.startswith("ended 0") or len(rows) < 2 or \
            "DOOM: Knee-Deep in the Dead a hellish 3-D game by id Software." not in rows[1]:
        fail("doom", "DOOM's quit (F10, Y) ended as\n  " + "\n  ".join(out.stdout.splitlines()[:4] + out.stderr.splitlines()[-5:]))
    else:
        print("  ok  DOOM: F10 and Y quit to its ENDOOM screen, back in real mode, exit 0")


RAW_HELLO = rb"""#include <stdio.h>
#include <stdlib.h>
int main(void) {
    char *p = malloc(4 << 20);
    printf("Hello from 32 bits, malloc %s\n", p ? "ok" : "failed");
    return 3;
}
"""


def raw_switch_extenders(exe, tmp, fail):
    """The extenders that switch the CPU themselves on a bare machine, when this machine has them (Open
    Watcom's DOS/32A and PMODE/W, local only): under EMM386, which makes real mode V86, both take the
    DPMI host -- a C program's 4 MB malloc, then DOOM rebound to each by its own bind tool (SB.EXE,
    PMWBIND.EXE, run here as DOS programs) playing a new game. Under HIMEM alone DOS/32A switches by
    itself and stops at its LGDT with the advice."""
    wcl = os.path.join(OW, "binl64", "wcl386")
    binw = os.path.join(OW, "binw")
    if not os.path.exists(wcl) or not all(os.path.exists(os.path.join(binw, f)) for f in
                                          ("dos32a.exe", "pmodew.exe", "sb.exe", "pmwbind.exe")):
        print(f"  --  DOS/32A, PMODE/W: SKIPPED -- no Open Watcom at {OW} (its extenders stay local)")
        return
    c = os.path.join(tmp, "raw")
    os.makedirs(c, exist_ok=True)
    with open(os.path.join(c, "hello.c"), "wb") as fh:
        fh.write(RAW_HELLO)
    env = dict(os.environ, WATCOM=OW, INCLUDE=os.path.join(OW, "h"),
               PATH=os.pathsep.join([os.path.join(OW, "binl64"), binw, os.environ.get("PATH", "")]))
    for ext, name in (("dos32a", "DOS/32A"), ("pmodew", "PMODE/W")):
        # not named as the extender: the linker finds its stub, dos32a.exe or pmodew.exe, on the PATH
        subprocess.run([wcl, "-q", "-bt=dos", f"-l={ext}", "hello.c", f"-fe=h{ext}.exe"], cwd=c, env=env, check=True,
                       capture_output=True)
        end, rows, _, out = run_rows(exe, [os.path.join(c, f"h{ext}.exe")])
        if end != "ended 3" or "Hello from 32 bits, malloc ok" not in rows:
            fail("raw", f"{name}'s C program under EMM386 ran as\n{out}")
        else:
            print(f"  ok  {name}: a C program's 4 MB malloc under EMM386, through the DPMI host")
    for ext, name in (("dos32a", "DOS/32A"), ("pmodew", "PMODE/W")):   # bare real mode: their own switch
        end, rows, _, out = run_rows(exe, [os.path.join(c, f"h{ext}.exe"), "--manager", "himem"])
        if end != "ended 3" or "Hello from 32 bits, malloc ok" not in rows:
            fail("raw", f"{name} under HIMEM alone ran as\n{out}")
        else:
            print(f"  ok  {name}: under HIMEM alone it switches the CPU itself, its own GDT and IDT, and runs")

    if not all(os.path.exists(os.path.join(DOOM_DOS, f)) for f in ("DOOM.EXE", "DOOM1.WAD")):
        print(f"  --  DOOM rebound: SKIPPED -- no DOOM.EXE and DOOM1.WAD in {DOOM_DOS}")
        return
    for tool, extra, name in (("sb.exe", ("dos32a.exe",), "DOS/32A"), ("pmwbind.exe", ("pmodew.exe",), "PMODE/W")):
        d = os.path.join(tmp, "doom-" + tool[:2])
        os.makedirs(d, exist_ok=True)
        for f in ("DOOM.EXE", "DOOM1.WAD"):
            shutil.copy(os.path.join(DOOM_DOS, f), d)
        for f in (tool,) + extra:
            shutil.copy(os.path.join(binw, f), os.path.join(d, f.upper()))
        end, rows, _, out = run_rows(exe, [os.path.join(d, tool.upper()), "/R /O DOOM.EXE", "--ms", "30000"], cwd=d)
        doom = [f for f in os.listdir(d) if f.upper() == "DOOM.EXE"]
        if end != "ended 0" or len(doom) != 1:
            fail("raw", f"{tool.upper()} rebinding DOOM.EXE to {name} ran as\n{out}")
            continue
        doom_level(exe, os.path.join(d, doom[0]), tmp, fail, f"DOOM on {name}")


def tyrian(exe, tmp, fail):
    """A 16-bit protected-mode program, when this machine has one (local only): Tyrian 2.1, a Borland
    Pascal program Borland's RTM loads -- the "MS-DOS" extension, DOS from protected mode, its
    segments brought in on demand through #NP, RTM staying resident between its two programs."""
    game = os.path.join(TYRIAN, "game", "tyrian21")
    if not os.path.exists(os.path.join(game, "file0001.exe")) or not os.path.exists(os.path.join(TYRIAN, "tyrian.cfg")):
        print(f"  --  Tyrian: SKIPPED -- no tyrian21 and tyrian.cfg in {TYRIAN} (its files stay local)")
        return
    prog = {}
    for how in ("start", "jit", "no-jit"):             # each run its own copy: they go side by side
        d = os.path.join(tmp, "tyrian-" + how)
        shutil.copytree(game, d)
        for f in os.listdir(d):
            if f.upper() != f:
                os.rename(os.path.join(d, f), os.path.join(d, f.upper()))
        shutil.copy(os.path.join(TYRIAN, "tyrian.cfg"), os.path.join(d, "TYRIAN.CFG"))
        prog[how] = os.path.join(d, "TYRIAN.EXE")
    # 'n' answers December's "Activate Christmas?"; any other month it skips a logo. 16 s in, the demo --
    # its 16-bit protected-mode code through the JIT, and again interpreted: the same picture, byte for byte.
    demo = ["--ms", "16000", "--keys", "n", "--at", "3000", "--ppm"]
    ppms = {how: os.path.join(tmp, f"tyrian-{how}.ppm") for how in ("jit", "no-jit")}
    out, *demos = side_by_side([[exe, "run", prog["start"], "--ms", "2500"],
                                [exe, "run", prog["jit"], *demo, ppms["jit"], "--jit-stats"],
                                [exe, "run", prog["no-jit"], *demo, ppms["no-jit"], "--no-jit"]])
    rows = [re.sub(r"^row \d+ ", "", ln) for ln in out.stdout.splitlines() if ln.startswith("row ")]
    if out.returncode or not out.stdout.startswith("running after") or "Welcome to... >> Tyrian v2.1 <<" not in rows:
        fail("tyrian", "Tyrian's start ran as\n  " + "\n  ".join(out.stdout.splitlines()[:8] + out.stderr.splitlines()[-5:]))
        return
    print("  ok  Tyrian: RTM loads it and its own code runs in protected mode, 2.5 s in")
    pics, stats = {}, None
    for (how, ppm), out in zip(ppms.items(), demos):
        pics[how] = open(ppm, "rb").read() if os.path.exists(ppm) else b""
        if how == "jit":
            stats = re.search(r"^jit (\d+) blocks, (\d+) of (\d+) instructions translated$", out.stdout, re.M)
        if out.returncode or not out.stdout.startswith("running after") or not pics[how]:
            fail("tyrian", f"Tyrian ({how}) drew no game picture:\n  " + "\n  ".join(out.stdout.splitlines()[:6]))
            return
    if pics["jit"] != pics["no-jit"]:
        fail("tyrian", "Tyrian's picture through the JIT is not the interpreter's, 16 s in")
        return
    # Half: what the interpreter keeps is mostly REP's repetitions, each counted, and Borland's far
    # calls and interrupts, which end a block (docs/design/w16-jit-design.md).
    if not stats or int(stats.group(2)) * 2 < int(stats.group(3)):
        fail("tyrian", "Tyrian's 16-bit code did not run translated: " + (stats.group(0) if stats else "no JIT stats"))
        return
    print(f"  ok  Tyrian: the picture as the JIT runs it is the interpreter's, byte for byte, 16 s in, "
          f"{int(stats.group(2)) * 100 // int(stats.group(3))}% of its instructions translated")
    frames = read_ppms(os.path.join(tmp, "tyrian-jit.ppm"))
    if not frames or frames[-1][0] != 320:
        fail("tyrian", "Tyrian drew no game picture")
        return
    w, px = frames[-1]

    def at(x, y):
        i = (y * w + x) * 3
        return tuple(px[i:i + 3])
    view = {at(x, y) for x in range(0, 260, 4) for y in range(8, 180, 4)}
    hud = {at(x, y) for x in range(266, 320, 2) for y in range(0, 200, 4)}
    if len(view) < 24 or len(hud) < 8:
        fail("tyrian", f"Tyrian's picture is not its demo: {len(view)} colours in the view, {len(hud)} in the panel")
    else:
        print(f"  ok  Tyrian: its demo plays 16 s in ({len(view)} colours in the view, the panel drawn)")


def tyrian2000(exe, tmp, fail):
    """Tyrian 2000, when this machine has it (local only): it syncs IRQ 0 to the vertical retrace with a
    count longer than a frame, so only the control word's edge, taken at a brief unmask, moves it past
    its first logo (synctest.asm is the same in the repo)."""
    game = os.path.join(TYRIAN, "game", "tyrian2000")
    if not os.path.exists(os.path.join(game, "tyrian2k.exe")) or not os.path.exists(os.path.join(TYRIAN, "tyrian.cfg")):
        print(f"  --  Tyrian 2000: SKIPPED -- no tyrian2000 and tyrian.cfg in {TYRIAN} (its files stay local)")
        return
    d = os.path.join(tmp, "tyrian2000")
    shutil.copytree(game, d)
    for f in os.listdir(d):
        if f.upper() != f:
            os.rename(os.path.join(d, f), os.path.join(d, f.upper()))
    shutil.copy(os.path.join(TYRIAN, "tyrian.cfg"), os.path.join(d, "TYRIAN.CFG"))
    ppm = os.path.join(tmp, "tyrian2000.ppm")
    out = subprocess.run([exe, "run", os.path.join(d, "TYRIAN2K.EXE"), "--ms", "30000", "--keys", "n", "--at", "3000",
                          "--ppm", ppm], capture_output=True, text=True, errors="replace")
    frames = read_ppms(ppm) if os.path.exists(ppm) else []
    if out.returncode or not out.stdout.startswith("running after") or not frames or frames[-1][0] != 320:
        fail("tyrian", "Tyrian 2000 drew no game picture:\n  " + "\n  ".join(out.stdout.splitlines()[:6]))
        return
    w, px = frames[-1]

    def at(x, y):
        i = (y * w + x) * 3
        return tuple(px[i:i + 3])
    # Its demo, 30 s in: the play area and the panel at the right; the logo it stuck on is black there.
    view = {at(x, y) for x in range(0, 260, 4) for y in range(8, 180, 4)}
    hud = {at(x, y) for x in range(266, 320, 2) for y in range(0, 200, 4)}
    if len(view) < 24 or len(hud) < 8:
        fail("tyrian", f"Tyrian 2000 is not at its demo 30 s in: {len(view)} colours in the view, {len(hud)} in the panel")
    else:
        print(f"  ok  Tyrian 2000: past its logo, its demo plays 30 s in ({len(view)} colours in the view, the panel drawn)")


def tyrian2000_setup(exe, tmp, fail):
    """Tyrian 2000's SETUP.EXE opened by itself, as the window starts it (under our COMMAND /C): an NE
    marked for OS/2, DOS's to run -- its stub starts RTM -- and its menu drawn in 320x200x256 (40 colours
    in the sample when measured; a refused or text-mode run has a handful)."""
    d = os.path.join(tmp, "tyrian2000")
    if not os.path.exists(os.path.join(d, "SETUP.EXE")):
        return                                         # tyrian2000() said it is skipped
    ppm = os.path.join(tmp, "tyrian2000-setup.ppm")
    out = subprocess.run([exe, "run", os.path.join(d, "SETUP.EXE"), "--shell", "--ms", "6000", "--ppm", ppm],
                         capture_output=True, text=True, errors="replace")
    frames = read_ppms(ppm) if os.path.exists(ppm) else []
    seen = len({bytes(frames[-1][1][i:i + 3]) for i in range(0, len(frames[-1][1]), 3 * 97)}) if frames else 0
    if out.returncode or not out.stdout.startswith("running after") or seen < 16:
        fail("tyrian", f"Tyrian 2000's SETUP.EXE drew no menu ({seen} colours):\n  " + "\n  ".join(out.stdout.splitlines()[:6]))
    else:
        print(f"  ok  Tyrian 2000: SETUP.EXE runs by itself, as DOS's, its menu drawn ({seen} colours)")


KEEN4 = os.path.expanduser(os.environ.get("SAUNAOS_KEEN4", "~/CodingProjects/saunaos-other/keen4/game"))


def emm386_real(exe, tmp, fail):
    """Windows for Workgroups 3.11's own EMM386.EXE from CONFIG.SYS under the himem manager, when it is
    here: V86 mode as the reference VM's MS-DOS 6.22 with EMM386 reads it (v86test), its EMS through
    our paging (emstest), and Commander Keen 4 played into its world map under it."""
    emm = os.path.join(W311, "en", "expanded", "EMM386.EXE")
    if not os.path.exists(emm):
        print(f"  --  the real EMM386: SKIPPED -- {emm} is not here (Microsoft's files stay local)")
        return
    d = os.path.join(tmp, "emm386")
    os.makedirs(d, exist_ok=True)
    shutil.copy(emm, d)
    for name in ("v86test", "emstest"):
        subprocess.run(["nasm", "-f", "bin", os.path.join(ROOT, f"tools/w16/dos/{name}.asm"), "-o",
                        os.path.join(d, name.upper() + ".COM")], check=True)
    with open(os.path.join(d, "CONFIG.SYS"), "w", newline="") as fh:
        fh.write("DEVICE=EMM386.EXE\r\n")
    with open(os.path.join(d, "GO.BAT"), "w", newline="") as fh:
        fh.write("@ECHO OFF\r\nV86TEST\r\nEMSTEST\r\n")
    out = subprocess.run([exe, "run", os.path.join(d, "GO.BAT"), "--manager", "himem"], capture_output=True,
                         text=True, errors="replace")
    rows = [re.sub(r"^row \d+ ", "", ln).rstrip() for ln in out.stdout.splitlines() if ln.startswith("row ")]
    want = ["SMSW 0011", "IOPL 3", "CR0 00000011", "EMS OK"]
    if out.returncode or not out.stdout.startswith("ended 0") or any(w not in rows for w in want):
        fail("emm386", "the real EMM386: V86TEST and EMSTEST under it ran as\n  " + "\n  ".join(out.stdout.splitlines()[:12]))
    else:
        print("  ok  the real EMM386: V86 mode as the reference VM's (SMSW 0011, IOPL 3), its EMS through our paging")
    if not os.path.exists(os.path.join(KEEN4, "KEEN4E.EXE")):
        print(f"  --  Keen 4 under the real EMM386: SKIPPED -- {KEEN4} is not here")
        return
    for f in os.listdir(KEEN4):
        shutil.copy(os.path.join(KEEN4, f), d)
    with open(os.path.join(d, "GO.BAT"), "w", newline="") as fh:
        fh.write("@ECHO OFF\r\nKEEN4E\r\n")
    ppm = os.path.join(tmp, "keen4-emm386.ppm")
    out = subprocess.run([exe, "run", os.path.join(d, "GO.BAT"), "--manager", "himem", "--ms", "30000", "--ppm", ppm,
                          "--keys", "{w8000} {w2000}\\r{w2000}\\r{w2000}\\r{w3000}\\r{w3000}{d4d}{w2000}{u4d}"],
                         capture_output=True, text=True, errors="replace")
    frames = read_ppms(ppm) if os.path.exists(ppm) else []
    seen = len({bytes(frames[-1][1][i:i + 3]) for i in range(0, len(frames[-1][1]), 3 * 97)}) if frames else 0
    if out.returncode or not out.stdout.startswith("running after") or "gfx EGA" not in out.stdout or seen < 8:
        fail("emm386", f"Keen 4 under the real EMM386 ({seen} colours):\n  " + "\n  ".join(out.stdout.splitlines()[:6]))
    else:
        print(f"  ok  Keen 4 under the real EMM386: 30 s into its world map, EGA ({seen} colours)")


# Windows 3.11's pointer, at Program Manager: thrown to the bottom-left corner, up and right onto its
# icon in steps its acceleration leaves alone, and a double click.
WFW_MOUSE = ";".join(["4100 move -300 300", "4120 move -300 300"] +
                     [f"{4200 + 20 * i} move 3 -4" for i in range(13)] +
                     ["4560 btn 1", "4610 btn 0", "4710 btn 1", "4760 btn 0"])


def wfw_walk():
    """A hand's worth of motion for wfw_real(): 300 moves of up to 20 counts each way, 2 ms apart, kept
    off the edges -- and where Windows' arrow must end, its acceleration off as the reference VM has it."""
    rnd, x, y, moves = random.Random(3), 320, 240, []
    for i in range(300):
        dx, dy = rnd.randint(-20, 20), rnd.randint(-20, 20)
        dx = -abs(dx) if x > 500 else abs(dx) if x < 140 else dx
        dy = -abs(dy) if y > 380 else abs(dy) if y < 100 else dy
        x, y = x + dx, y + dy
        moves.append(f"{4000 + 2 * i} move {dx} {dy}")
    return ";".join(moves), (x, y)


def wfw_real(exe, tmp, fail):
    """Windows for Workgroups 3.11 in 386 enhanced mode, from the reference VM's own C:\\WINDOWS, when it is
    here: plain WIN (its logo too) through WIN386 -- paging, V86 mode, the VxDs, DOSMGR's look at DOS --
    to Program Manager, minimized as its PROGMAN.INI keeps it: the grey desktop, its icon's blue caption;
    then its MOUSE.DRV's PS/2 mouse, through VKD's ports, double-clicks the icon open."""
    if not os.path.exists(REF_IMG) or not shutil.which("mcopy"):
        print(f"  --  Windows 3.11's enhanced mode: SKIPPED -- {REF_IMG} or mtools is not here (Microsoft's files stay local)")
        return
    d = os.path.join(tmp, "wfw")
    os.makedirs(d, exist_ok=True)
    subprocess.run(["mcopy", "-s", "-n", "-i", REF_IMG + "@@32256", "::/WINDOWS", d], check=True,
                   capture_output=True)
    with open(os.path.join(d, "GO.BAT"), "w", newline="") as fh:
        fh.write("@ECHO OFF\r\nC:\r\nCD \\WINDOWS\r\nWIN\r\n")
    # Under our EMM386 (its start-up broadcast answered with the way out of V86 mode, EMS frozen behind a
    # Global EMM Import of the frame alone), a DOS program in a virtual machine of its own, full screen:
    # its VM's ID past the system VM's 1, and each of three keys echoed, not only the first.
    subprocess.run(["nasm", "-f", "bin", os.path.join(ROOT, "tools/w16/dos/vmecho.asm"), "-o",
                    os.path.join(d, "VMECHO.COM")], check=True)
    with open(os.path.join(d, "VM.BAT"), "w", newline="") as fh:
        fh.write("@ECHO OFF\r\nC:\r\nCD \\WINDOWS\r\nWIN C:\\VMECHO.COM\r\n")
    out = subprocess.run([exe, "run", os.path.join(d, "VM.BAT"), "--mem", "16", "--ms", "7000",
                          "--keys", "{w5000}a{w300}b{w300}c"], capture_output=True, text=True, errors="replace").stdout
    rows = [ln.split(" ", 2)[2].strip() for ln in out.splitlines() if ln.startswith("row ") and ln.count(" ") >= 2]
    vm = re.search(r"VM ([0-9A-F]{4})", out)
    if not out.startswith("running after") or not vm or int(vm.group(1), 16) < 2 or "abc" not in rows:
        fail("wfw", "Windows 3.11 under EMM386: no DOS program in a VM of its own taking every key:\n  " +
             "\n  ".join(out.splitlines()[:8]))
    else:
        print(f"  ok  Windows 3.11 under EMM386: a DOS program full screen in VM {int(vm.group(1), 16)}, every key echoed")
    # The MS-DOS Prompt in a window and back (Alt+Enter twice): VDD saves the screen's text through
    # odd/even's view at A000 into the window, keys typed there reach the VM's own BDA, and the full
    # screen after has both. The window's inside is its text's grey on black -- not black alone, not the
    # 8-pixel stripes of attributes read from the wrong memory.
    with open(os.path.join(d, "PR.BAT"), "w", newline="") as fh:
        fh.write("@ECHO OFF\r\nC:\r\nCD \\WINDOWS\r\nWIN DOSPRMPT.PIF\r\n")
    ppm = os.path.join(tmp, "wfw_prompt.ppm")
    out = subprocess.run([exe, "run", os.path.join(d, "PR.BAT"), "--mem", "16", "--ms", "17500", "--ppm", ppm,
                          "--every", "1000", "--keys", "{w9000}ver\\r{w1000}{alt}\\r{w4000}echo abc /w xyz\\r{w1500}{alt}\\r",
                          "--probe", ";".join(f"{x},{y}" for y in range(0, 400, 2) for x in range(0, 72, 2))],
                         capture_output=True, text=True, errors="replace").stdout
    rows = [ln.split(" ", 2)[2].rstrip() for ln in out.splitlines() if ln.startswith("row ") and ln.count(" ") >= 2]
    frames = read_ppms(ppm) if os.path.exists(ppm) else []
    grey = white = 0
    if frames and frames[-1][0] == 640:
        px = frames[-1][1]
        for y in range(30, 320):
            for x in range(8, 620):
                v = px[(y * 640 + x) * 3:(y * 640 + x) * 3 + 3]
                grey += v == b"\xc3\xc7\xcb"
                white += v == b"\xff\xff\xff"
    # Full screen again its characters must be DRAWN: VDD's way to the font and back once left plane 2 empty.
    lit = len(re.findall(r"^pixel \d+ \d+ (?!000000)", out, re.M))
    if ("SaunaOS DOS, version 6.22" not in rows or "abc /w xyz" not in rows or grey < 3000 or white > 1000
            or lit < 100):
        fail("wfw", f"Windows 3.11's MS-DOS Prompt in a window: its inside {grey} grey, {white} white pixels; "
                    f"full screen again {lit} of 7200 pixels lit; "
                    "back full screen:\n  " + "\n  ".join(rows[-8:] or out.splitlines()[:8]))
    else:
        print("  ok  Windows 3.11's MS-DOS Prompt: its text into a window and back, every key typed there kept")
    # Exit Windows (Alt+F4, Enter) back to DOS, twice under EMM386: the batch file goes on after WIN. VSHARE's
    # exit walks the FCBs' SFT block; a pointer at anything else faulted in ring 0 and WIN386 halted.
    with open(os.path.join(d, "EXIT.BAT"), "w", newline="") as fh:
        fh.write("@ECHO OFF\r\nC:\r\nCD \\WINDOWS\r\nWIN\r\nWIN\r\nECHO BACK IN DOS\r\n")
    out = subprocess.run([exe, "run", os.path.join(d, "EXIT.BAT"), "--mem", "16", "--ms", "30000",
                          "--keys", "{w8000}{alt}{f4}{w1500}\\r{w8000}{alt}{f4}{w1500}\\r"],
                         capture_output=True, text=True, errors="replace").stdout
    if not out.startswith("ended 0") or "row 0 BACK IN DOS" not in out:
        fail("wfw", "Windows 3.11's Exit Windows: not back at the batch file after WIN, twice:\n  " +
             "\n  ".join(out.splitlines()[:8]))
    else:
        print("  ok  Windows 3.11's Exit Windows: back in DOS and on with the batch file, twice")
    ppm = os.path.join(tmp, "wfw.ppm")
    out = subprocess.run([exe, "run", os.path.join(d, "GO.BAT"), "--manager", "himem", "--mem", "16", "--ms", "7000",
                          "--ppm", ppm, "--every", "4000", "--mouse", WFW_MOUSE],
                         capture_output=True, text=True, errors="replace")
    frames = read_ppms(ppm) if os.path.exists(ppm) else []
    if len(frames) < 2 or any(f[0] != 640 or len(f[1]) != 640 * 480 * 3 for f in frames[-2:]):
        fail("wfw", "Windows 3.11 drew no 640x480 pictures:\n  " + "\n  ".join(out.stdout.splitlines()[:8]))
        return
    w, px = frames[-2]
    h = len(px) // (w * 3)
    at = lambda x, y: bytes(px[(y * w + x) * 3:(y * w + x) * 3 + 3])
    desk = sum(1 for i in range(0, len(px), 3) if px[i:i + 3] == b"\xc3\xc7\xcb")
    caption = [at(x, y) for x in range(16, 62) for y in range(444, 470)]
    blue, white = caption.count(b"\x00\x00\xaa"), caption.count(b"\xff\xff\xff")
    if (out.returncode or not out.stdout.startswith("running after") or desk < w * h * 95 // 100 or blue < 800
            or white < 150):
        fail("wfw", f"Windows 3.11 to Program Manager: desktop {desk} of {w * h} pixels, its caption {blue} blue "
                    f"{white} white:\n  " + "\n  ".join(out.stdout.splitlines()[:8]))
        return
    print("  ok  Windows 3.11's enhanced mode: WIN through WIN386 to Program Manager, minimized as PROGMAN.INI says")
    px = frames[-1][1]                                 # the double click's: its window open, the caption blue
    caption = sum(1 for x in range(100, 540) if at(x, 61) == b"\x00\x00\xaa")
    inside = sum(1 for x in range(80, 480) for y in range(110, 280) if at(x, y) == b"\xff\xff\xff")
    if caption < 350 or inside < 50000:
        fail("wfw", f"Windows 3.11's mouse: no Program Manager after a double click on its icon -- caption {caption} "
                    f"of 440 blue, {inside} of 68000 white inside")
    else:
        print("  ok  Windows 3.11's mouse: MOUSE.DRV's PS/2 mouse through VKD double-clicks Program Manager open")
    # A quick hand: its arrow must end where the motion adds up to. Packets a byte-time apart lost bytes
    # inside WIN386, and a packet short of its Y byte took the next one's.
    script, (wx, wy) = wfw_walk()
    walk = os.path.join(tmp, "wfw_walk.ppm")
    subprocess.run([exe, "run", os.path.join(d, "GO.BAT"), "--manager", "himem", "--mem", "16", "--ms", "6000",
                    "--ppm", walk, "--mouse", script], capture_output=True, text=True, errors="replace")
    frames = read_ppms(walk) if os.path.exists(walk) else []
    tip = None
    if frames and frames[-1][0] == 640:
        px = frames[-1][1]
        tip = next(((x, y) for y in range(480) for x in range(640) if not (y > 400 and x < 100)
                    and at(x, y) in (b"\0\0\0", b"\xff\xff\xff")), None)
    if tip != (wx, wy):
        fail("wfw", f"Windows 3.11's mouse: after 300 quick moves its arrow is at {tip}, not ({wx},{wy})")
    else:
        print(f"  ok  Windows 3.11's mouse: 300 moves 2 ms apart put its arrow exactly at ({wx},{wy})")


# Microsoft's MOUSE.COM 8.20 from the same Windows 3.11 disks, and a program that takes our driver's INT 33h away
# first, or MOUSE.COM finds a mouse and does not stay.
MOUSE_COM = os.path.join(W311, "fi", "expanded", "MOUSE.COM")
NO33_COM = bytes.fromhex("33C0 8EC0 26A3CC00 26A3CE00 B8004C CD21")
PIF_386 = 441                                          # _DEFAULT.PIF's "WINDOWS 386 3.0" part


def vm_pif(default, tail, flags, prog=b"VMMOUSE"):
    """_DEFAULT.PIF made to run `prog`.COM with `tail`; its 386 part's `flags` say full screen (8) or a window."""
    pif = bytearray(default)
    for at, size, text in ((0x02, 30, prog.ljust(30)), (0x24, 63, b"C:\\" + prog + b".COM"), (0x65, 64, b""),
                           (0xA5, 64, tail), (PIF_386 + 40, 64, tail)):
        pif[at:at + size] = text.ljust(size, b"\0")
    struct.pack_into("<I", pif, PIF_386 + 16, flags)
    return pif


# Ends after a second and a half: INT 1Ah's ticks, 27 of them.
QUIT_COM = bytes.fromhex("B400 CD1A 89D3 B400 CD1A 29DA 83FA1B 72F5 B8004C CD21")
DESKTOP_311 = bytes.fromhex("c3c7cb")                  # its desktop's grey as the VGA shows it


def wfw_screen(exe, tmp, fail):
    """Windows 3.11's enhanced mode on the ET4000 in 16 colours, a DOS program started full screen and ended: the
    desktop's top rows one colour again. The box's text and font went to the card's first bank, Windows' picture
    is in the second (3CDh, CRTC 33h); on one bank, the font stayed on the desktop."""
    if not os.path.exists(REF_IMG) or not shutil.which("mcopy"):
        print("  --  Windows 3.11's desktop after a full-screen DOS box: SKIPPED -- the reference image or mtools is "
              "not here")
        return
    d = os.path.join(tmp, "wfwscreen")
    os.makedirs(d, exist_ok=True)
    subprocess.run(["mcopy", "-s", "-n", "-i", REF_IMG + "@@32256", "::/WINDOWS", d], check=True, capture_output=True)
    with open(os.path.join(d, "WINDOWS", "_DEFAULT.PIF"), "rb") as fh:
        pif = vm_pif(fh.read(), b"", 0x2100A, b"QUIT")
    for name, data in (("QUIT.COM", QUIT_COM), ("WINDOWS/QUIT.PIF", pif),
                       ("GO.BAT", b"@ECHO OFF\r\nC:\r\nCD \\WINDOWS\r\nWIN QUIT.PIF\r\n")):
        with open(os.path.join(d, name), "wb") as fh:
            fh.write(data)
    subprocess.run([exe, "run", os.path.join(d, "GO.BAT"), "--mem", "16", "--ms", "13000", "--video", "et4000",
                    "--ppm", d + ".ppm"], capture_output=True)
    w, px = read_ppms(d + ".ppm")[-1] if os.path.exists(d + ".ppm") else (0, b"")
    top = [px[i:i + 3] for i in range(0, 640 * 60 * 3, 3)]
    wrong = sum(p != DESKTOP_311 for p in top)
    if w != 640 or wrong:
        fail("wfwscreen", "Windows 3.11's desktop after a full-screen DOS box, on the ET4000: "
             + (f"{wrong} of its top {len(top)} pixels wrong" if w == 640 else f"no desktop, the picture {w} wide"))
    else:
        print("  ok  Windows 3.11's desktop after a full-screen DOS box, on the ET4000: whole again")


def wfw_mouse(exe, tmp, fail):
    """Each DOS box of Windows for Workgroups 3.11's enhanced mode has a mouse of its own: tools/w16/dos/vmmouse.asm
    in boxes full screen, started in a window, and two at once with different ranges, under our driver and under
    Microsoft's MOUSE.COM. Position, buttons, presses and the handler's calls must be the same numbers."""
    if not all(os.path.exists(f) for f in (REF_IMG, MOUSE_COM)) or not shutil.which("mcopy"):
        print("  --  a mouse per DOS box in Windows 3.11: SKIPPED -- the reference image, MOUSE.COM or mtools is not "
              "here (Microsoft's files stay local)")
        return
    c = os.path.join(tmp, "wfwmouse")
    os.makedirs(c, exist_ok=True)
    subprocess.run(["mcopy", "-s", "-n", "-i", REF_IMG + "@@32256", "::/WINDOWS", c], check=True, capture_output=True)
    subprocess.run(["nasm", "-f", "bin", os.path.join(ROOT, "tools/w16/dos/vmmouse.asm"), "-o",
                    os.path.join(c, "VMMOUSE.COM")], check=True)
    shutil.copy(MOUSE_COM, c)
    with open(os.path.join(c, "NO33.COM"), "wb") as fh:
        fh.write(NO33_COM)
    with open(os.path.join(c, "WINDOWS", "_DEFAULT.PIF"), "rb") as fh:
        default = fh.read()
    for name, tail, flags in (("FULLA", b"A", 0x2100A), ("FULLB", b"N", 0x2100A), ("WINDA", b"A", 0x21002), ("GRAPH", b"G", 0x2100A)):
        with open(os.path.join(c, "WINDOWS", name + ".PIF"), "wb") as fh:
            fh.write(vm_pif(default, tail, flags))
    # The second box is the one Windows starts last and shows; Alt+Tab goes to the first, whose mouse stands
    # where it started, with ranges of its own.
    cases = (("full screen", "WIN FULLA.PIF", "", 10000, ""), ("started in a window", "WIN WINDA.PIF", "", 11500,
              "{w9700}{alt}\\r"), ("graphics, to a window and back", "WIN GRAPH.PIF", "", 13500,
              "{w9500}{alt}\\r{w2000}{alt}\\r"), ("the last of two", "WIN", "FULLA.PIF FULLB.PIF", 10000, ""),
             ("the first of two", "WIN", "FULLA.PIF FULLB.PIF", 12000, "{w10000}{alt}\\t"))
    # Slowly: MOUSE.COM's acceleration curve is not our double speed, and neither is at work here.
    # The middle of every text cell below the numbers: the driver's cursor is the one that is lit, and it must
    # be there without another move of the mouse.
    cells = ";".join(f"{x * 9 + 4},{y * 16 + 8}" for y in range(1, 25) for x in range(80))
    arrow = ";".join(f"{x},{y}" for y in range(0, 480, 5) for x in range(0, 640, 5))
    slow = ";".join(f"{8600 + 100 * i} move 2 2" for i in range(8))
    cmds = []
    for i, (_, win, run, ms, keys) in enumerate(cases):
        for who, pre in (("ours", ""), ("ms", "C:\\NO33.COM\r\nC:\\MOUSE.COM /Y\r\n")):
            d = os.path.join(tmp, f"wfwmouse-{i}-{who}")
            subprocess.run(["cp", "-r", "--reflink=auto", c, d], check=True)
            ini = os.path.join(d, "WINDOWS", "WIN.INI")
            with open(ini, "rb") as fh:
                text = re.sub(rb"(?m)^run=[^\r\n]*", b"run=" + run.encode(), fh.read())
            with open(ini, "wb") as fh:
                fh.write(text)
            with open(os.path.join(d, "GO.BAT"), "w", newline="") as fh:
                fh.write(f"@ECHO OFF\r\nC:\r\n{pre}CD \\WINDOWS\r\n{win}\r\n")
            cmds.append([exe, "run", os.path.join(d, "GO.BAT"), "--mem", "16", "--ms", str(ms), "--keys", keys,
                         "--mouse", slow + ";9500 btn 1;9560 btn 0", "--probe", arrow if "GRAPH" in win else cells])
    got = [(re.search(r"^row 0 VM [0-9A-F]{4} (X .*)$", o.stdout, re.M), o.stdout) for o in side_by_side(cmds)]
    seen = {}
    for i, (what, *_) in enumerate(cases):
        (ours, out), (ms, ms_out) = got[2 * i], got[2 * i + 1]
        drawn = [re.findall(r"^pixel (\d+ \d+) (?!000000)", o, re.M) for o in (out, ms_out)]
        if what.startswith("graphics"):
            if not drawn[0] or drawn[0] != drawn[1]:
                fail("wfwmouse", f"a DOS box in Windows 3.11, {what}: our arrow is at {drawn[0]}, MOUSE.COM's at {drawn[1]}")
            else:
                print(f"  ok  a DOS box in Windows 3.11, {what}: its arrow there before the mouse moves, as MOUSE.COM's")
            continue
        if not ours or not ms or ours.group(1).strip() != ms.group(1).strip():
            fail("wfwmouse", f"a DOS box in Windows 3.11, {what}: our mouse says\n  "
                 + (ours.group(1) if ours else " / ".join(out.splitlines()[:6])) + "\nand MOUSE.COM\n  "
                 + (ms.group(1) if ms else " / ".join(ms_out.splitlines()[:6])))
            continue
        if len(drawn[0]) != 1 or drawn[0] != drawn[1]:
            fail("wfwmouse", f"a DOS box in Windows 3.11, {what}: our cursor is drawn at {drawn[0]}, MOUSE.COM's at {drawn[1]}")
            continue
        seen[what] = ours.group(1).strip()
        print(f"  ok  a DOS box in Windows 3.11, {what}: {seen[what]} and its cursor there, as MOUSE.COM's")
    # Windows' own arrow under a free pointer (Ctrl+F10), a DOS program started from WIN's command line: Windows sets
    # its mode before WIN386 gives it the screen, and the arrow was 65 rows below. Two runs apart by the last
    # move alone differ by their two arrows alone, each one's tip its top left pixel.
    dirs, cmds = [os.path.join(tmp, f"wfwmouse-{who}") for who in ("arrow", "arrow2")], []
    for d, last in zip(dirs, ("500 430", "600 350")):
        subprocess.run(["cp", "-r", "--reflink=auto", c, d], check=True)
        with open(os.path.join(d, "GO.BAT"), "w", newline="") as fh:
            fh.write("@ECHO OFF\r\nC:\r\nCD \\WINDOWS\r\nWIN WINDA.PIF\r\n")
        cmds.append([exe, "run", os.path.join(d, "GO.BAT"), "--mem", "16", "--ms", "10500", "--ppm", d + ".ppm",
                     "--mouse", f"9700 at 500 430 640 480;10000 at {last} 640 480"])
    side_by_side(cmds)
    one, two = [read_ppms(d + ".ppm")[-1:] if os.path.exists(d + ".ppm") else [] for d in dirs]
    diff = [(i // 3 % 640, i // 3 // 640) for i in range(0, 640 * 480 * 3, 3) if one[0][1][i:i + 3] != two[0][1][i:i + 3]
            ] if one and two and one[0][0] == two[0][0] == 640 and len(one[0][1]) == len(two[0][1]) == 921600 else []
    tip = (min(x for x, _ in diff), min(y for _, y in diff)) if diff else None
    if tip != (500, 350):
        fail("wfwmouse", f"Windows 3.11 with a DOS program on its command line: its arrow is not under a free pointer -- "
             f"the two arrows' left and top edges are {tip}, not (500, 350)")
    else:
        print("  ok  Windows 3.11 with a DOS program on its command line: its arrow is under a free pointer")
    if len(seen) == len(cases) - 1 and seen["the first of two"] == seen["the last of two"]:
        fail("wfwmouse", "two DOS boxes in Windows 3.11 share one mouse: both say " + seen["the first of two"])


# Windows 3.11 at 1024x768 (wfw_svga()): to the bottom-left corner and onto Program Manager's icon, a double
# click; then up onto its caption and a drag 150 right and 90 down, a step at a time under the acceleration.
WFW_SVGA_MOUSE = ";".join([f"{4100 + 20 * i} move -300 300" for i in range(3)] +
                          [f"{4200 + 20 * i} move 3 -4" for i in range(13)] +
                          ["4560 btn 1", "4610 btn 0", "4710 btn 1", "4760 btn 0"] +
                          [f"{6000 + 10 * i} move 3 -4" for i in range(87)] +
                          [f"{6870 + 10 * i} move 0 -4" for i in range(76)] + ["7830 btn 1"] +
                          [f"{7930 + 10 * i} move 3 0" for i in range(50)] +
                          [f"{8430 + 10 * i} move 0 3" for i in range(30)] + ["8830 btn 0"])


def wfw_svga(exe, tmp, fail):
    """Windows 3.11 set up as its Setup sets "Super VGA (1024x768, 256 colors, small fonts)" -- SVGA256.DRV and
    VDDSVGA.386 -- on the ET4000 (--video et4000): the card found, Program Manager at 1024x768 double-clicked
    open, then its window dragged: SVGA256.DRV copies it from one bank to another through 3CDh's separate
    read and write banks, and fills behind it with chain-4 off (BLTSPECIAL_TSENG) -- the window where it was
    moved to, pixel for pixel, and the desktop where it was."""
    drv = [os.path.join(W311, "en", "expanded", n) for n in ("SVGA256.DRV", "VDDSVGA.386", "VGADIB.3GR")]
    if not os.path.exists(REF_IMG) or not shutil.which("mcopy") or not all(map(os.path.exists, drv)):
        print("  --  Windows 3.11 at 1024x768: SKIPPED -- the reference VM, mtools or the SVGA driver is not here")
        return
    d = os.path.join(tmp, "wfwsvga")
    os.makedirs(d, exist_ok=True)
    subprocess.run(["mcopy", "-s", "-n", "-i", REF_IMG + "@@32256", "::/WINDOWS", d], check=True, capture_output=True)
    for f in drv:
        shutil.copy(f, os.path.join(d, "WINDOWS", "SYSTEM"))
    ini = os.path.join(d, "WINDOWS", "SYSTEM.INI")
    with open(ini, encoding="cp1252", newline="") as fh:
        text = fh.read()
    # What Setup writes for it (SETUP.INF's svga768s). [ \t], not \s: \s would eat the line's end too.
    for old, new in ((r"(?im)^386grabber=[^\r\n]*", "386grabber=vgadib.3gr"),
                     (r"(?im)^display\.drv=vga\.drv[ \t]*(?=\r?$)", "display.drv=svga256.drv"),
                     (r"(?im)^display=\*vddvga[ \t]*(?=\r?$)", "display=vddsvga.386"),
                     (r"(?im)^\[386Enh\][ \t]*(?=\r?$)", "[386Enh]\r\nSysVMIn2ndBank=FALSE")):
        text, n = re.subn(old, new, text, count=1)
        if not n:
            fail("wfwsvga", f"Windows 3.11 at 1024x768: SYSTEM.INI has no line {old}")
            return
    with open(ini, "w", encoding="cp1252", newline="") as fh:
        fh.write(text.rstrip("\r\n") + "\r\n\r\n[svga256.drv]\r\nresolution=3\r\ndpi=96\r\n")
    with open(os.path.join(d, "GO.BAT"), "w", newline="") as fh:
        fh.write("@ECHO OFF\r\nC:\r\nCD \\WINDOWS\r\nWIN\r\n")
    ppm = os.path.join(tmp, "wfwsvga.ppm")
    out = subprocess.run([exe, "run", os.path.join(d, "GO.BAT"), "--video", "et4000", "--manager", "himem", "--mem", "16",
                          "--ms", "9500", "--ppm", ppm, "--every", "5800", "--mouse", WFW_SVGA_MOUSE],
                         capture_output=True, text=True, errors="replace")
    frames = read_ppms(ppm) if os.path.exists(ppm) else []
    if "gfx ET4000 1024x768 256" not in out.stdout.splitlines() or len(frames) < 2 or any(f[0] != 1024 for f in frames[-2:]):
        fail("wfwsvga", "Windows 3.11 drew no 1024x768 pictures on the ET4000:\n  " + "\n  ".join(out.stdout.splitlines()[:8]))
        return
    (_, before), (_, after) = frames[-2], frames[-1]   # open, the pointer still on the icon; dragged
    px = lambda f, x, y: bytes(f[(y * 1024 + x) * 3:(y * 1024 + x) * 3 + 3])
    blue = lambda f, y, x0: sum(1 for x in range(x0, x0 + 450) if px(f, x, y) == b"\x00\x00\xc3")
    if blue(before, 61, 90) < 350:
        fail("wfwsvga", f"Windows 3.11 at 1024x768: no Program Manager after a double click on its icon -- its caption "
                        f"{blue(before, 61, 90)} of 450 blue")
        return
    print("  ok  Windows 3.11 at 1024x768: SVGA256.DRV finds the ET4000, Program Manager double-clicked open")
    # The window 150 right and 90 down, its pixels the ones it had -- but the pointer's, now on its caption.
    moved = sum(1 for y in range(75, 385) for x in range(68, 581) if not (290 <= x < 330 and 55 <= y < 100)
                and px(before, x, y) != px(after, x + 150, y + 90))
    left = sum(1 for x in range(70, 210) for y in range(50, 70) if px(after, x, y) != b"\xc3\xc3\xc3")
    if blue(after, 151, 240) < 350 or moved or left:
        fail("wfwsvga", f"Windows 3.11 at 1024x768: the dragged window -- its caption {blue(after, 151, 240)} of 450 "
                        f"blue at its new place, {moved} pixels unlike the window's, {left} not desktop where it was")
    else:
        print("  ok  Windows 3.11 at 1024x768: Program Manager dragged, copied bank to bank pixel for pixel")


def msdos_tools(exe, tmp, fail):
    """MS-DOS 6.22's TREE, DEBUG, EXPAND, QBasic and EDIT from the reference VM, when it is here."""
    calc_ex_, calc = os.path.join(W311, "en", "install", "CALC.EX_"), os.path.join(W311, "en", "expanded", "CALC.EXE")
    missing = [p for p in (REF_IMG, calc_ex_, calc) if not os.path.exists(p)] or \
        ([] if shutil.which("mcopy") else ["mtools' mcopy"])
    if missing:
        print(f"  --  MS-DOS's own tools: SKIPPED -- {missing[0]} is not here (Microsoft's files stay local)")
        return
    c = os.path.join(tmp, "msdos")
    for sub in ("sub/deeper", "other", "dest"):
        os.makedirs(os.path.join(c, sub), exist_ok=True)
    for name in ("TREE.COM", "DEBUG.EXE", "EXPAND.EXE", "QBASIC.EXE", "EDIT.COM"):
        subprocess.run(["mcopy", "-n", "-i", REF_IMG + "@@32256", "::/DOS/" + name, c], check=True)
    shutil.copy(calc_ex_, c)
    with open(os.path.join(c, "sub", "a.txt"), "wb") as fh:
        fh.write(b"hello debug\r\n")
    with open(os.path.join(c, "prog.bas"), "wb") as fh:
        fh.write(b'PRINT "HI"\r\n')
    open(os.path.join(c, "other", "b.dat"), "wb").close()

    _, rows = screen(exe, c, "cls\\rtree sub /f /a\\r", 3000)
    want = ["C:\\>tree sub /f /a", "Directory PATH listing for Volume TESTDISK", "C:SUB", "|   A.TXT", "|",
            "\\---DEEPER", "C:\\>"]
    rows = [r for r in rows if not r.startswith("Volume Serial Number is ")]
    if rows != want:
        fail("msdos", "TREE drew\n  " + "\n  ".join(rows) + "\nnot\n  " + "\n  ".join(want))
    else:
        print("  ok  TREE /F /A walks the folders (FCB finds for the label, 59h, 69h)")

    _, rows = screen(exe, c, 'cls\\rdebug sub\\\\a.txt\\re 100 "J"\\rrcx\\r5\\rn out.txt\\rw\\rq\\rtype out.txt\\r', 6000)
    if rows[-2:] != ["Jello", "C:\\>"] or "Writing 00005 bytes" not in rows:
        fail("msdos", "DEBUG's load, edit and write ended as\n  " + "\n  ".join(rows))
    else:
        print("  ok  DEBUG loads a file, edits it and writes 5 bytes of it (26h)")

    _, rows = screen(exe, c, "expand calc.ex_ dest\\\\calc.exe\\r", 15000)
    out = [os.path.join(c, "dest", n) for n in os.listdir(os.path.join(c, "dest"))]
    if len(out) != 1 or open(out[0], "rb").read() != open(calc, "rb").read():
        fail("msdos", "EXPAND did not make the reference's CALC.EXE:\n  " + "\n  ".join(rows))
    else:
        print("  ok  EXPAND makes CALC.EXE byte for byte (TRUENAME)")

    qb = os.path.join(c, "QBASIC.EXE")
    _, rows = screen(exe, qb, "\\e{d56}{u56}fo", 5000, at=2500)
    listed = any(re.search(r"PROG\.BAS +<b3>", r) for r in rows)
    _, opened = screen(exe, qb, "\\e{d56}{u56}foprog.bas\\r", 8000, at=2500)
    if not listed or not any("PROG.BAS" in r for r in opened[:2]) or not any('PRINT "HI"' in r for r in opened):
        fail("msdos", "QBasic's File Open did not list and open PROG.BAS:\n  " + "\n  ".join(rows[:12]))
    else:
        print("  ok  QBasic's File Open lists PROG.BAS and opens it (29h, finds in capitals)")

    # EDIT is QBasic's editor: a click on its File menu (column 2 of the top row) must open it, and the
    # same run with the pointer there but no click must not.
    def edit(script):
        out = subprocess.run([exe, "run", qb, "/EDITOR prog.bas", "--mouse", script, "--ms", "5000"],
                             capture_output=True, text=True, errors="replace").stdout
        return any("Open..." in ln for ln in out.splitlines())
    clicked, still = edit("3000 at 22 8 720 400;3100 btn 1;3200 btn 0"), edit("3000 at 22 8 720 400")
    if not clicked or still:
        fail("msdos", f"EDIT's File menu: opened by a click {clicked}, opened with no click {still}")
    else:
        print("  ok  EDIT's File menu opens on a mouse click, and not without one (INT 33h)")

    # `edit` at the prompt: EDIT.COM EXECs QBasic with both FCB pointers FFFF:FFFF.
    _, rows = screen(exe, c, "edit\\r", 6000)
    if not rows or "File  Edit  Search  Options" not in rows[0]:
        fail("msdos", "`edit` at the prompt did not start QBasic's editor:\n  " + "\n  ".join(rows[:4]))
    else:
        print("  ok  `edit` at the prompt: EDIT.COM starts QBasic's editor (EXEC's FCBs at FFFF:FFFF)")


# --- the checks, as SECTIONS: each runs on its own copy of the samples (its own `tmp`), so the normal run
# takes them side by side, and names the keys it can fail under, so a positive control runs only the
# section its key is in -- a section skipped wrongly shows as a control left green, never a false red.

def sec_real(exe, files, tmp, fail):
    r = subprocess.run([exe, "real"], capture_output=True, text=True, errors="replace")
    if r.returncode:
        for ln in (r.stdout + r.stderr).splitlines()[:20]:
            fail("real", ln)
    else:
        print(f"  ok  real mode: {r.stdout.strip()} cases")


def sec_vraster(exe, files, tmp, fail):
    r = subprocess.run([exe, "voodoo"], capture_output=True, text=True, errors="replace")
    if r.returncode:
        for ln in (r.stdout + r.stderr).splitlines()[:20]:
            fail("vraster", ln)
    else:
        print(f"  ok  the 3D card's drawing: {r.stdout.strip()} pixel cases")


def sec_mz(exe, files, tmp, fail):
    for name in ("hello", "helloexe"):
        got = subprocess.run([exe, "mz", files[name]], capture_output=True, text=True, errors="replace").stdout
        if got != expected_info(files[name]):
            fail("mz", f"{name}: mz printed\n{got}not\n{expected_info(files[name])}")
        else:
            print(f"  ok  {name}: the header reads as Python reads it")


def sec_expect(name, exe, files, tmp, fail):
    end, rows, cursor = EXPECT[name]
    args = [exe, "run", files[name]] + [files[a[1:]] if a.startswith("@") else a for a in ARGS.get(name, [])]
    out = subprocess.run(args, capture_output=True, text=True, errors="replace")
    want = [end, f"cursor {cursor[0]} {cursor[1]}"] + [f"row {i} {t}" for i, t in enumerate(rows)]
    got = [ln for ln in out.stdout.splitlines() if not ln.startswith(("ms ", "3d "))]
    timing = re.search(r"^ms (\d+) idle (\d+)%$", out.stdout, re.M)
    if out.returncode or got != want:
        fail(name, f"{name}: ran as\n  " + "\n  ".join(got + out.stderr.splitlines()[-5:]) +
             "\nnot\n  " + "\n  ".join(want))
    elif name in TIMING and not (timing and TIMING[name][0] <= int(timing.group(1)) <= TIMING[name][1]
                                 and int(timing.group(2)) >= TIMING[name][2]):
        fail(name, f"{name}: took {timing.group(0) if timing else '?'}, not {TIMING[name][0]}-"
                   f"{TIMING[name][1]} ms with {TIMING[name][2]}% idle")
    else:
        print(f"  ok  {name}: {end}, the screen reads {rows[-1]!r}" +
              (f", {timing.group(1)} ms {timing.group(2)}% idle" if name in TIMING else ""))


def sec_cdro(exe, files, tmp, fail):
    """cdro's calls refused, and its CD's folder as it was: no file made, deleted, renamed or emptied."""
    sec_expect("cdro", exe, files, tmp, fail)
    d = files["cdrodir"]
    keep_path = os.path.join(d, "KEEP.TXT")
    keep = open(keep_path, "rb").read() if os.path.exists(keep_path) else None
    if sorted(os.listdir(d)) != ["KEEP.TXT", "SUB"] or keep != b"keep" or os.listdir(os.path.join(d, "SUB")):
        fail("cdro", f"cdro: its CD's folder changed: {sorted(os.listdir(d))}, KEEP.TXT {keep!r}")
    else:
        print("  ok  cdro: the CD's folder as it was (KEEP.TXT, SUB)")


def sec_interpreted(exe, files, tmp, fail):
    """The program's own protected mode with the JIT off: what the translated run printed (EXPECT)."""
    for name in INTERPRETED:
        end, rows, cursor = EXPECT[name]
        out = subprocess.run([exe, "run", files[name], "--no-jit"] + ARGS.get(name, []), capture_output=True,
                             text=True, errors="replace").stdout
        got = [ln for ln in out.splitlines() if ln.startswith(("ended", "stopped", "row "))]
        want = [end] + [f"row {i} {t}" for i, t in enumerate(rows)]
        if got != want:
            fail(name, f"{name} interpreted: ran as\n  " + "\n  ".join(got) + "\nnot\n  " + "\n  ".join(want))
        else:
            print(f"  ok  {name} interpreted: {end}, the screen reads {rows[-1]!r}, as translated")


PMLOOP = ["ended 0", "row 0 SUM 011C6C80", "row 2 WIN 00111100"]   # 4000 x 1234h; 256 x each row's word


def sec_pmidle(exe, files, tmp, fail):
    """KERNEL's idle call (INT 2Fh 1689h) from a program's own protected mode passes its time idle, translated and
    interpreted; 1688h, the same loop, keeps the machine busy."""
    got = []
    for run in side_by_side([[exe, "run", files["pmidle"], *tail, "--manager", "himem", "--ms", "2000", how]
                             for tail, how in (([], "--jit-stats"), ([], "--no-jit"), (["8"], "--jit-stats"))],
                            cwd=os.path.dirname(files["pmidle"])):
        m = re.search(r"^ms 2000 idle (\d+)%", run.stdout, re.M)
        got.append(int(m.group(1)) if m and run.stdout.startswith("running after 2000 ms") else None)
    if None in got or got[0] < 90 or got[1] < 90 or got[2] > 5:
        fail("pmidle", f"pmidle: idle {got[0]}% translated and {got[1]}% interpreted (90 at least), "
                       f"{got[2]}% for 1688h (5 at most)")
    else:
        print(f"  ok  pmidle: Windows' idle call passes {got[0]}% of 2 s idle ({got[1]}% interpreted), "
              f"1688h {got[2]}%")


def sec_pmloop(exe, files, tmp, fail):
    """INT 21h through the DPMI host's stub from translated code: the interpreter's sums, the BOPs in blocks."""
    got = {}
    for how in ("jit", "no-jit"):
        out = subprocess.run([exe, "run", files["pmloop"], "--jit-stats" if how == "jit" else "--no-jit"],
                             capture_output=True, text=True, errors="replace", cwd=os.path.dirname(files["pmloop"])).stdout
        got[how] = [ln for ln in out.splitlines() if ln.startswith(("ended", "stopped", "row "))]
        if how == "jit":
            stubs = re.search(r"(\d+) host stubs run in a block", out)
    if got["jit"] != got["no-jit"] or [ln for ln in got["jit"] if not ln.startswith("row 1 ")] != PMLOOP:
        fail("pmloop", "pmloop translated:\n  " + "\n  ".join(got["jit"]) + "\ninterpreted:\n  " +
             "\n  ".join(got["no-jit"]) + "\nnot both\n  " + "\n  ".join(PMLOOP) + " (and one PIT sum)")
    elif not stubs or int(stubs.group(1)) < 1000:
        fail("pmloop", "pmloop's INT 21h left translated code for the host's stub: " +
             (stubs.group(0) if stubs else "no JIT stats"))
    else:
        print(f"  ok  pmloop: INT 21h through a hook to the host's stub, {stubs.group(1)} BOPs run in blocks, "
              f"the PIT and a moved selector read as the interpreter reads them")


def sec_inblock(exe, files, tmp, fail):
    """A device window's accesses and gpm's CLI and STI done inside translated blocks (window_callout(),
    pm_flags_op()): the device's sums as interpreted, the counts from --jit-stats."""
    got, calls = {}, {}
    for how in ("jit", "no-jit"):
        try:
            out = subprocess.run([exe, "run", files["devloop"], "--jit-stats" if how == "jit" else "--no-jit"],
                                 capture_output=True, text=True, errors="replace", timeout=120).stdout
        except subprocess.TimeoutExpired:
            out = "still running after 120 s"
        got[how] = [ln for ln in out.splitlines() if ln.startswith(("ended", "stopped", "row "))]
        if how == "jit":
            calls = {op: int(m.group(1)) if (m := re.search(rf"^jit callout {op} (\d+)$", out, re.M)) else 0
                     for op in ("88", "8a")}
    want = ["ended 0", "row 0 DEVLOOP C4F0"]
    if got["jit"] != want or got["no-jit"] != want:
        fail("devloop", "devloop translated: " + " / ".join(got["jit"]) + "; interpreted: " +
             " / ".join(got["no-jit"]) + "; not " + " / ".join(want))
    elif min(calls.values()) < 3000:
        fail("devloop", f"devloop: the window's stores and loads left their blocks: called out {calls}")
    else:
        print(f"  ok  devloop: Mode X's window stored to and loaded from in hot loops, the interpreter's sum, "
              f"{calls['88']} stores and {calls['8a']} loads called out inside their blocks")
    try:
        out = subprocess.run([exe, "run", files["gpmjit"], "--manager", "himem", "--jit-stats"],
                             capture_output=True, text=True, errors="replace", timeout=120).stdout
    except subprocess.TimeoutExpired:
        out = "still running after 120 s"
    cli = re.findall(r"^jit callout (f[ab]) (\d+)$", out, re.M)
    if "row 0 GPMJIT OK" not in out.splitlines():
        fail("gpmcli", "gpmjit under --jit-stats: " + " / ".join(out.splitlines()[:4]))
    elif cli:
        fail("gpmcli", "gpm's CLI and STI called out of their block: " + ", ".join(f"{o} {n}" for o, n in cli))
    else:
        print("  ok  gpmcli: the program's own protected mode's CLI and STI done inside the block")


def sec_shell(name, exe, files, tmp, fail):
    what, args, end, rows = SHELL[name]
    out = subprocess.run([exe, "run", files[what]] + args, capture_output=True, text=True, errors="replace")
    got = [ln for ln in out.stdout.splitlines() if not ln.startswith(("ms ", "cursor "))]
    got = [got[0] if got else ""] + [re.sub(r"^row \d+ ", "", ln) for ln in got[1:]]
    want = [end] + rows
    if out.returncode or got != want:
        fail(what, f"{name}: ran as\n  " + "\n  ".join(got + out.stderr.splitlines()[-5:]) +
             "\nnot\n  " + "\n  ".join(want))
    else:
        print(f"  ok  {name}: {end}, the screen reads {rows[-1]!r}")


def sec_pestd(name, exe, files, tmp, fail):
    why = {"pestd": "a short stub whose header claims more", "pestmsg": "a stub with a linker's message"}[name]
    out = subprocess.run([exe, "run", files[name]], capture_output=True, text=True, errors="replace")
    if out.returncode == 0 or "not an MZ executable" not in out.stdout + out.stderr:
        fail(name, f"{name}: a PE with {why} ran as a DOS program:\n{out.stdout}")
    else:
        print(f"  ok  {name}: a PE with {why} is not taken for a DOS program")


def sec_big(exe, files, tmp, fail):
    out = subprocess.run([exe, "run", files["big"], "--shell"], capture_output=True, text=True, errors="replace").stdout
    if not re.search(r"^stopped not enough memory for the program$", out, re.M):
        fail("big", f"big: a program that cannot load under the shell did not stop the run, saying why:\n{out}")
    else:
        print("  ok  big: a program too big to load stops the run, saying why, under the shell")


def sec_stop(exe, files, tmp, fail):
    out = subprocess.run([exe, "run", files["stop"]], capture_output=True, text=True, errors="replace").stdout
    if not re.search(r"^stopped unhandled interrupt at [0-9A-F]{4}:0102: INT 21h function 5Ch is not implemented$",
                     out, re.M):
        fail("stop", f"stop: a missing function did not stop the program by name:\n{out}")
    else:
        print("  ok  stop: INT 21h 5Ch stops the program, named, at its CS:IP")
    out = subprocess.run([exe, "run", files["div"]], capture_output=True, text=True, errors="replace").stdout
    if not re.search(r"^stopped unhandled interrupt at [0-9A-F]{4}:0105: divide error, and the program did not hook INT 0$",
                     out, re.M):
        fail("stop", f"div: an unhooked divide error did not stop the program at its DIV:\n{out}")
    else:
        print("  ok  div: an unhooked divide error goes through INT 0 and stops the program at its DIV")
    out = subprocess.run([exe, "run", files["undef"]], capture_output=True, text=True, errors="replace").stdout
    if not re.search(r"^stopped .* at [0-9A-F]{4}:0101: opcode 0F A6 is not implemented$", out, re.M):
        fail("stop", f"undef: an undefined opcode with no INT 6 handler did not stop the program by name:\n{out}")
    else:
        print("  ok  undef: an undefined opcode with no INT 6 handler stops the program, named, at its CS:IP")


def sec_pixels(exe, files, tmp, fail):
    pf = pixel_checks(exe, tmp)
    for f in pf:
        fail("pixels", f)
    if not pf:
        print("  ok  pixels: a glyph dot for dot, the ninth dot, blinking text, the cursor")


def snapshot_checks(exe, files, tmp):
    """A SNAPSHOT TAKEN MID-RUN AND RESTORED RUNS ON EXACTLY AS THE MACHINE DID (userland/utils/w16/
    dossnap16.c). snaptest.com, under our COMMAND.COM as the window runs it, runs whole once; then again in
    a second folder, stopped the millisecond after its snapshot at 1500 ms (its SNAP.OUT half written);
    then a third process restores that snapshot and runs it to the end. The picture after the snapshot
    (VESA video memory and its bank), every millisecond of sound (the speaker and an OPL3 note held across
    it), the printed sums (a file read through a handle reopened at its position, an EMS page, the file
    written) and SNAP.OUT itself must be the whole run's, byte for byte. The same snapshot restored OVER
    the program -- 3000 ms into a run, as the window restores, and just after a later snapshot wrote EMS
    storage the earlier one holds as zero -- must leave all of the machine's memory as a new process's
    restore has it. dpmitest.com is snapshotted in protected mode, its keys typed before, and must end
    as the whole run does; nestdpmi.com with its copy nested over it, and must end NESTDPMI OK."""
    fails = []
    one, two = os.path.join(tmp, "snap1"), os.path.join(tmp, "snap2")
    for d in (one, two):
        os.makedirs(d, exist_ok=True)
        shutil.copy(files["snaptest"], os.path.join(d, "SNAPTEST.COM"))
    snap = os.path.join(tmp, "snaptest.dsnap")
    art = {k: os.path.join(tmp, f"snap-{k}") for k in ("a.ppm", "b.ppm", "a.wav", "b.wav")}

    def run(cwd, *args):
        return subprocess.run([exe, "run", "SNAPTEST.COM", "--shell"] + list(args), capture_output=True, text=True,
                              errors="replace", cwd=cwd).stdout
    whole = run(one, "--ms", "6000", "--ppm", art["a.ppm"], "--every", "250", "--wav", art["a.wav"])
    # Saved while a picture is asked for and its retrace not reached, as the window nearly always is.
    part = run(two, "--ms", "1501", "--save-at", "1500", snap, "--ppm", os.path.join(tmp, "snap-p.ppm"), "--every", "1")
    if "saved" not in part:
        return [("snap", "snaptest's snapshot was not saved:\n" + part)]
    back = run(two, "--ms", "6000", "--restore", snap, "--ppm", art["b.ppm"], "--every", "250", "--wav", art["b.wav"])
    rows = lambda out: [ln for ln in out.splitlines() if ln.startswith(("row ", "ended", "stopped"))]
    a, b = read_ppms(art["a.ppm"]), read_ppms(art["b.ppm"])
    wa, wb = open(art["a.wav"], "rb").read()[44:], open(art["b.wav"], "rb").read()[44:]
    after = wa[1500 * 192:]                            # 48 stereo 16-bit frames a millisecond
    outs = [open(os.path.join(d, "SNAP.OUT"), "rb").read() if os.path.exists(os.path.join(d, "SNAP.OUT")) else b""
            for d in (one, two)]
    # ...and the same snapshot restored OVER the program 3000 ms into a run of its own, as the window
    # restores: video memory made, files open, the arena written past where the snapshot's was. In the
    # snapshot's folder: its open files are host paths.
    art.update({k: os.path.join(tmp, f"snap-{k}") for k in ("c.ppm", "c.wav")})
    over = run(two, "--ms", "6000", "--restore-at", "3000", snap, "--ppm", art["c.ppm"], "--every", "250",
               "--wav", art["c.wav"])
    out3 = open(os.path.join(two, "SNAP.OUT"), "rb").read() if os.path.exists(os.path.join(two, "SNAP.OUT")) else b""
    if not back.startswith("restored at 1500 ms") or not any("SNAP " in r for r in rows(whole)):
        fails.append(("snap", f"snaptest did not restore and end:\n{back}"))
    elif rows(whole) != rows(back):
        fails.append(("snap", "snaptest restored ended otherwise than the whole run:\n" + "\n".join(rows(whole))
                      + "\n--- restored ---\n" + "\n".join(rows(back))))
    elif not b or a[-len(b):] != b:
        same = sum(x == y for x, y in zip(a[-len(b):], b)) if b else 0
        fails.append(("snap", f"snaptest's picture after the snapshot is not the whole run's ({same} of {len(b)} frames)"))
    elif after != wb or not any(wb):
        ms = next((i // 192 for i in range(0, min(len(after), len(wb)), 192) if after[i:i + 192] != wb[i:i + 192]), None)
        fails.append(("snap", f"snaptest's sound after the snapshot is not the whole run's (first at {ms} ms after)"))
    elif outs[0] != outs[1] or not outs[0]:
        fails.append(("snap", "snaptest's SNAP.OUT written across the snapshot is not the whole run's"))
    else:
        print(f"  ok  snapshot: snaptest restored at 1500 ms in a new process runs on as the whole run did -- "
              f"{len(b)} VESA pictures, {len(wb) // 192} ms of speaker and OPL3, its file, EMS and handles")
    # ...and over the program 3000 ms in, just after a snapshot there wrote its EMS page's storage (the
    # quarters this one holds as zero, not yet written at 1500 ms): ALL of the machine's memory must be
    # the snapshot's, when restored and at the end, as a restore in a new process has it.
    other = run(two, "--ms", "6000", "--save-at", "3000", os.path.join(tmp, "snap-later.dsnap"),
                "--restore-at", "3001", snap, "--digest")
    again = run(two, "--ms", "6000", "--restore", snap, "--digest")
    digest = lambda out: [ln for ln in out.splitlines() if "digest " in ln] or ["no digest"]
    if digest(other) != digest(again) or len(digest(again)) != 2 or rows(other) != rows(whole):
        fails.append(("snap", "snaptest restored over its later self ended otherwise than restored alone "
                              f"({digest(other)}, {digest(again)}):\n" + other))
    else:
        print("  ok  snapshot: ...and over a later state of itself, all its memory the same when restored and at the end")
    c, wc = read_ppms(art["c.ppm"]), open(art["c.wav"], "rb").read()[44:]
    if "restored over at 3000 ms, to 1500 ms" not in over or rows(over) != rows(whole):
        fails.append(("snap", "snaptest restored over its own run at 3000 ms ended otherwise:\n" + over))
    elif len(c) < len(b) or c[-len(b):] != b or wc[-len(after):] != after or out3 != outs[0]:
        fails.append(("snap", "snaptest restored over its own run at 3000 ms ran on otherwise than the whole run "
                              "(its pictures, sound or SNAP.OUT)"))
    else:
        print("  ok  snapshot: ...and restored over the same program 3000 ms in, as the window restores")
    dpmi = os.path.join(tmp, "snap-dpmi.dsnap")
    keys = ["--keys", "{down}{down}", "--at", "1500"]
    run_rows(exe, [files["dpmitest"], "--ms", "1701", "--save-at", "1700", dpmi] + keys)
    _, got, _, bout = run_rows(exe, [files["dpmitest"], "--ms", "8000", "--restore", dpmi])
    want = ["protected mode", "[]", "DPMI OK"]
    if not bout.startswith("restored at 1700 ms") or got != want or "ended 0" not in bout:
        fails.append(("snapdpmi", f"dpmitest restored in protected mode at 1700 ms ran as\n{bout}not\n" + "\n".join(want)))
    else:
        print("  ok  snapshot: dpmitest restored in protected mode at 1700 ms ends DPMI OK")
    # nestdpmi's copy waits a second nested over its parent: saved there, the chain of clients restored,
    # and the parent's callback the copy reaches after it must still run as the parent.
    nest = os.path.join(tmp, "snap-nest.dsnap")
    _, _, _, sout = run_rows(exe, [files["nestdpmi"], "--ms", "501", "--save-at", "500", nest])
    _, got, _, nout = run_rows(exe, [files["nestdpmi"], "--ms", "8000", "--restore", nest])
    if "saved" not in sout or not nout.startswith("restored at 500 ms") or got != ["NESTDPMI OK"] \
            or "ended 0" not in nout:
        fails.append(("snapnest", f"nestdpmi saved nested at 500 ms\n{sout}and restored ran as\n{nout}"))
    else:
        print("  ok  snapshot: nestdpmi saved with a client nested over its parent, restored, ends NESTDPMI OK")
    return fails


# gustest's parts (tools/w16/dos/gustest.asm): the lines each ends with, and what it played -- a square at
# half the volume register's scale (F00h is 2^-1), through the middle's constant power (cos 45) or hard left.
GUS = {
    "D": (["ULTRASND=240,3,3,5,5", "ULTRADIR=none", "GUS OK"], None),
    "P": (["GUS OK"], (441.0, (190, 280), (8600, 8780), (8600, 8780))),       # 8-bit, 24576 high
    "L": (["GUS OK"], (440.9, (165, 235), (5950, 6050), None)),               # 16-bit, 12000 high, at 32 voices
    "I": (["IRQ 63 A5"], None),                # voice 3's end, voice 5's ramp's, each once
}
GUS_TONES = ("acpiano", "violin", "flute", "trumpet", "fngrbass", "sawwave")   # whose pitch is measured


def patch_faults(path):
    """What is wrong with one instrument file, read by the SDK's PATCH.H; [] for a good one."""
    with open(path, "rb") as fh:
        b = fh.read()
    name = os.path.basename(path)[:-4]
    if b[:21] != b"GF1PATCH110\0ID#000002" or len(b) < 239:
        return [f"{name}: no patch header"]
    out, at, n = [], 239, b[198]
    if not 1 <= n <= 4 or struct.unpack_from("<I", b, 89)[0] != len(b) - 239 - 96 * n:
        return [f"{name}: {n} samples, {len(b)} bytes, its header says otherwise"]
    for i in range(n):
        size, start, end, rate, lo, hi, root = struct.unpack_from("<IIIHIII", b, at + 8)
        level, mode = b[at + 43:at + 49], b[at + 55]
        wave = struct.unpack_from(f"<{size // 2}h", b, at + 96)
        if not start <= end <= size or not lo < hi or max(map(abs, wave)) < 100:
            out.append(f"{name} {i}: loop {start}-{end} of {size}, {lo}-{hi} mHz, peak {max(map(abs, wave))}")
        # Every step of the envelope down from the last: two alike and DOOM's driver leaves the note sounding.
        if any(x <= y for x, y in zip(level, level[1:])):
            out.append(f"{name} {i}: envelope levels {list(level)} do not fall")
        if mode & 4 and not mode & 0x20 and level[2] > 10:
            out.append(f"{name} {i}: a drum's loop never dies away")
        if name in GUS_TONES and mode & 4:             # the loop's own period against its root's
            loop, want = wave[start // 2:end // 2], rate * 1000 / root
            x = (loop * (6000 // len(loop) + 2))[:6000]
            lags = range(max(2, int(want * 0.8)), int(want * 1.25) + 2)
            fit = {k: sum(x[j] * x[j + k] for j in range(0, 3000)) for k in lags}
            k = max(fit, key=fit.get)
            if abs(k - want) > max(1, want * 0.02):
                out.append(f"{name} {i}: its loop repeats every {k} samples, its root says {want:.1f}")
        at += 96 + size
    return out if at == len(b) else out + [f"{name}: {len(b) - at} bytes past its last sample"]


def gus_checks(exe, files, tmp):
    """The Ultrasound (gus16.c), a snapshot of it playing, and its instrument files (guspat16.c)."""
    fails, path = [], files["gustest"]
    for part, (want, sound) in GUS.items():
        wav = os.path.join(tmp, f"gus-{part}.wav")
        _, rows, _, out = run_rows(exe, [path, part, "--gus", "--ms", "4000", "--wav", wav])
        if "ended 0" not in out.splitlines() or rows != want:
            fails.append((f"gus{part}", f"gustest {part}: ran as\n{out}not\n" + "\n".join(want)))
            continue
        said = "nothing played"
        if sound:
            hz, (lo, hi), *peaks = sound
            for side, ch, peak in zip("LR", wav_channels(wav), peaks):
                m = measure(ch)
                if not peak and not m:
                    continue
                if not peak or not m or abs(m[0] - hz) > 1 or not lo <= m[1] <= hi or not peak[0] <= m[2] <= peak[1]:
                    fails.append((f"gus{part}", f"gustest {part}: channel {side} played {m}, not {hz} Hz for {lo}-{hi} ms "
                                                f"peaking in {peak or 'silence'}"))
                elif side == "L":
                    said = f"{m[0]:.1f} Hz for {m[1]:.0f} ms, peak {m[2]}"
        print(f"  ok  Ultrasound {part}: {', '.join(want)}; {said}")
    end, rows, _, out = run_rows(exe, [path, "D"])
    if end != "ended 1" or rows[0] != "ULTRASND=none":
        fails.append(("gusD", f"gustest without the card found one:\n{out}"))
    # Saved while the tone plays, and gone on with in a new process: the rest of the whole run's sound.
    snap, a, b = (os.path.join(tmp, "gus" + x) for x in (".dsnap", "-a.wav", "-b.wav"))
    run_rows(exe, [path, "P", "--gus", "--ms", "4000", "--save-at", "120", snap, "--wav", a])
    _, _, _, out = run_rows(exe, [path, "P", "--gus", "--ms", "4000", "--restore", snap, "--wav", b])
    whole, rest = (open(x, "rb").read()[44:] if os.path.exists(x) else b"" for x in (a, b))
    if not out.startswith("restored at 120 ms") or len(rest) < 4000 or whole[-len(rest):] != rest or not any(rest):
        fails.append(("gussnap", f"gustest P restored at 120 ms did not sound on as the whole run did:\n{out}"))
    else:
        print("  ok  Ultrasound: a snapshot taken while it plays sounds on, sample for sample")
    # The instrument files: made once, each as the format says, on a drive of their own.
    root = os.path.join(tmp, "gusfiles")
    args = [path, "D", "--gus", "--gus-files", root, "--sf2", SF2]
    _, rows, _, out = run_rows(exe, args)
    midi = os.path.join(root, "ULTRASND", "MIDI")
    pats = sorted(os.listdir(midi)) if os.path.isdir(midi) else []
    bad = [x for p in pats for x in patch_faults(os.path.join(midi, p))]
    size = sum(os.path.getsize(os.path.join(midi, p)) for p in pats)
    biggest = max((os.path.getsize(os.path.join(midi, p)) for p in pats), default=0)
    if rows[1:2] != ["ULTRADIR=U:\\ULTRASND"] or len(pats) != 128 + 61 + 1 or biggest > 40000 or bad:
        fails.append(("gusfiles", f"instrument files: {len(pats)}, the largest {biggest} bytes, {rows[1:2]}\n  " +
                      "\n  ".join(bad[:10])))
    else:
        print(f"  ok  Ultrasound: {len(pats)} instrument files, {size >> 10} KB, the largest {biggest}, on drive U:")
        os.utime(os.path.join(midi, pats[0]), (1, 1))
        run_rows(exe, args)
        if os.path.getmtime(os.path.join(midi, pats[0])) != 1:
            fails.append(("gusfiles", "the instrument files were made again with nothing changed"))
    # The user's own C:\ULTRASND is the one a program is told of.
    own = os.path.join(tmp, "gusown")
    os.makedirs(os.path.join(own, "ultrasnd", "midi"), exist_ok=True)
    _, rows, _, out = run_rows(exe, args + ["--c", own])
    if rows[1:2] != ["ULTRADIR=C:\\ULTRASND"]:
        fails.append(("gusfiles", f"a C:\\ULTRASND of the user's own was passed over:\n{out}"))
    return fails


def find_order_checks(exe, files, tmp):
    """A FIND RETURNS A FOLDER'S NAMES IN ITS OWN ORDER (dosfs16.c), as a FAT directory's slots gave them --
    Turbo Pascal 5.5's INSTALL tells its disk by the first. Files made B, C, A in a folder of their own --
    more until the host's readdir order is not the sorted one (ext4 lists by hash) -- and findlist.com's
    names must be that order, the folder read once for all of them."""
    folder = os.path.join(tmp, "findorder")
    os.makedirs(folder, exist_ok=True)
    shutil.copy(files["findlist"], os.path.join(folder, "FINDLIST.COM"))
    for n in ["B.TXT", "C.TXT", "A.TXT"] + [f"N{k}.TXT" for k in range(20)]:
        open(os.path.join(folder, n), "w").close()
        want = [n.upper() for n in os.listdir(folder)]
        if len(want) >= 4 and want != sorted(want):
            break
    end, rows, _, out = run_rows(exe, [os.path.join(folder, "FINDLIST.COM"), "--listings"])
    if want == sorted(want):
        return [("findorder", f"the host lists the folder sorted ({want}), so the order is not tested")]
    if end != "ended 0" or rows != want:
        return [("findorder", f"findlist's names were\n{out}not, in the folder's order,\n" + "\n".join(want))]
    if "listings 1" not in out.splitlines():
        return [("findorder", f"a find of {len(want)} names did not read the folder once: "
                 + next((ln for ln in out.splitlines() if ln.startswith("listings")), "no count"))]
    print(f"  ok  a find returns the folder's own order, read once: {', '.join(want)}")
    return []


def _listed(checks):                   # a helper's (key, message) list, as a section
    def sec(exe, files, tmp, fail):
        for key, msg in checks(exe, files, tmp):
            fail(key, msg)
    return sec


def sec_fuzz(exe, files, tmp, fail):
    runs = [(name, seed) for name in ("hello", "helloexe") for seed in ("11", "12")]   # 1500 mutations each
    for (name, _), fz in zip(runs, side_by_side([[exe, "fuzz", files[n], "1500", seed] for n, seed in runs])):
        if fz.returncode:
            why = [ln.strip() for ln in fz.stderr.splitlines() if "ERROR:" in ln or "runtime error" in ln]
            fail("fuzz", f"{name}: a mutated file faulted the host: " + (why[0] if why else f"exit {fz.returncode}"))
        else:
            print(f"  ok  {name}: {fz.stdout.strip()}, no fault")


def _tyrian2000_both(exe, files, tmp, fail):     # the setup runs in the game's copy tyrian2000() made
    tyrian2000(exe, tmp, fail)
    tyrian2000_setup(exe, tmp, fail)


MACHINE_KEYS = ("cards", "ems", "memcap", "v86", "refuse", "mount", "last", "cpu")


LONG = ("tyrian", "fuzz", "pmidle", "dos4gw", "emm386", "wfw", "wfwmouse", "wfwscreen", "steady", "snapshot", "interpreted")


def sections(msdos=True):
    """(label, claims(key), fn(exe, files, tmp, fail)) for every check, in the order they print."""
    def is_(*keys):
        return lambda k: k in keys

    def never(k):
        return False
    out = [("real", is_("real"), sec_real), ("vraster", is_("vraster"), sec_vraster), ("mz", is_("mz"), sec_mz)]
    out += [(n, is_(n), sec_cdro if n == "cdro" else functools.partial(sec_expect, n)) for n in EXPECT]
    out += [("interpreted", is_(*INTERPRETED), sec_interpreted)]
    out += [(n, is_(SHELL[n][0]), functools.partial(sec_shell, n)) for n in SHELL]
    out += [(n, is_(n), functools.partial(sec_pestd, n)) for n in ("pestd", "pestmsg")]
    out += [("big", is_("big"), sec_big), ("stop", is_("stop"), sec_stop), ("pmloop", is_("pmloop"), sec_pmloop),
            ("pmidle", is_("pmidle"), sec_pmidle),
            ("inblock", is_("devloop", "gpmcli"), sec_inblock),
            ("mouse", lambda k: k.startswith("mouse"), _listed(lambda e, f, t: mouse_checks(e, f["mousetest"], f["mousedemo"]))),
            ("pixels", is_("pixels"), sec_pixels),
            ("gfx", lambda k: k.startswith("gfx"), _listed(lambda e, f, t: gfx_checks(e, f["gfxtest"]))),
            ("latch", is_("latch"), _listed(lambda e, f, t: latch_checks(e, f["latchtest"]))),
            ("picture", is_("picture"), _listed(lambda e, f, t: picture_checks(e, f["pictest"], t))),
            ("midframe", is_("midframe"), _listed(lambda e, f, t: midframe_checks(e, f["midframe"], t))),
            ("steady", is_("steady"), _listed(lambda e, f, t: steady_checks(e, f["blinkbox"], t))),
            ("fonts", is_("fonts"), _listed(lambda e, f, t: font_checks(e, f["fonttest"]))),
            ("vbe", lambda k: k.startswith(("vbe", "lfb")),
             _listed(lambda e, f, t: vbe_checks(e, f["vbetest"], f["vbelfb"]))),
            ("et4k", lambda k: k.startswith("et4k"), _listed(lambda e, f, t: et4k_checks(e, f["et4ktest"]))),
            ("sound", lambda k: k.startswith("sound"),
             _listed(lambda e, f, t: sound_checks(e, f["sbdemo"], t, f["pwmtest"]))),
            ("gus", lambda k: k.startswith("gus"), _listed(gus_checks)),
            ("machine", is_(*MACHINE_KEYS), _listed(machine_checks)),
            ("snapshot", lambda k: k.startswith("snap"), _listed(snapshot_checks)),
            ("cd", is_("cd"), _listed(lambda e, f, t: cd_checks(e, f["cdtest"], t))),
            ("voodoo pictures", lambda k: k.startswith("voodoo"), _listed(voodoo_checks)),
            ("findorder", is_("findorder"), _listed(find_order_checks))]
    if msdos:                                          # no control breaks only these: the normal run's alone
        out += [("msdos tools", never, lambda e, f, t, fl: msdos_tools(e, t, fl)),
                ("emm386", never, lambda e, f, t, fl: emm386_real(e, t, fl)),
                ("wfw", never, lambda e, f, t, fl: wfw_real(e, t, fl)),
                ("wfwmouse", never, lambda e, f, t, fl: wfw_mouse(e, t, fl)),
                ("wfwscreen", never, lambda e, f, t, fl: wfw_screen(e, t, fl)),
                ("wfwsvga", never, lambda e, f, t, fl: wfw_svga(e, t, fl)),
                ("dos4gw", never, lambda e, f, t, fl: extender_programs(e, t, fl)),
                ("raw switch", never, lambda e, f, t, fl: raw_switch_extenders(e, t, fl)),
                ("tyrian", never, lambda e, f, t, fl: tyrian(e, t, fl)),
                ("tyrian2000", never, _tyrian2000_both)]
    out.append(("fuzz", is_("fuzz"), sec_fuzz))
    return out


def check(exe, files, tmp, msdos=True, only=None):
    """Every section in turn, or with `only` (a control's key) the sections that can fail under it --
    all of them when none claims it. The failures, by key."""
    fails = {}

    def fail(key, msg):
        fails.setdefault(key, []).append(msg)
    secs = sections(msdos)
    if only is not None and not any(claims(only) for _, claims, _ in secs):
        only = None
    for _, claims, fn in secs:
        if only is None or claims(only):
            fn(exe, files, tmp, fail)
    return fails


# --- running it: the sections side by side; the controls side by side, built from shared objects ---

_RUN = {}                              # the forked workers' state: the executable, the objects


def _one_section(i):
    with tempfile.TemporaryDirectory() as tmp:
        files = assemble(tmp)
        fails = {}
        sections()[i][2](_RUN["exe"], files, tmp, lambda key, msg: fails.setdefault(key, []).append(msg))
        return fails


def _one_control(ctl):
    if ctl[1] in HEADERS:                              # a header: everything that includes it, so all of it, again
        with tempfile.TemporaryDirectory() as tmp:
            files = assemble(tmp)
            exe = build(os.path.join(tmp, "b"), control=ctl)
            return ctl[4] in check(exe, files, tmp, msdos=False, only=ctl[4])
    rel = f"{W16}/{ctl[1]}" if ctl[1] in SOURCES else f"userland/libs/media/{ctl[1]}" if ctl[1] in MEDIA else None
    if rel is None:
        sys.exit(f"dos16_hostcheck: the control {ctl[0]!r} edits {ctl[1]}, which this check does not build")
    with tempfile.TemporaryDirectory() as tmp:
        files = assemble(tmp)
        src = hostcheck.stage(os.path.join(tmp, "edit"), rel, edits=[(ctl[2], ctl[3])], apply=True,
                              tool="dos16_hostcheck")
        mine = hostcheck.compile_objects(os.path.join(tmp, "obj"), [src], FLAGS, _RUN["includes"],
                                         tool="dos16_hostcheck")
        objs = [o for o in _RUN["objects"] if os.path.basename(o) != os.path.basename(mine[0])] + mine
        exe = hostcheck.link(tmp, "dos16_check", objs, FLAGS, tool="dos16_hostcheck", libs=["m"])
        return ctl[4] in check(exe, files, tmp, msdos=False, only=ctl[4])


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--positive-control", action="store_true",
                    help="break each check's subject in a copy of the source; each check must go RED")
    ap.add_argument("keys", nargs="*", help="with --positive-control: only the controls of these checks (unreal, stop)")
    args = ap.parse_args()
    controls = [c for c in CONTROLS if not args.keys or c[4] in args.keys]
    if args.keys and (not args.positive_control or not controls):
        ap.error("keys name the checks whose controls --positive-control runs")
    stale = hostcheck.stale_controls([(c[0], f"{W16}/{c[1]}" if c[1] in SOURCES + HEADERS else
                                       f"userland/libs/media/{c[1]}", c[2]) for c in CONTROLS])
    if stale:
        print("\n".join(f"dos16_hostcheck: {s}" for s in stale))
        return 1
    if args.positive_control:
        # A key no section claims runs every section: correct, but the speed-up lost -- said, not silent.
        for ctl in controls:
            if not any(claims(ctl[4]) for _, claims, _ in sections(False)):
                print(f"  note {ctl[0]}: no section claims {ctl[4]!r}, so it runs them all (sections())")
        # Built once into objects; each control compiles the one file it edits again and relinks, then
        # runs only its section, the controls side by side.
        with tempfile.TemporaryDirectory() as base:
            srcs, _RUN["includes"] = stage_tree(base)
            _RUN["objects"] = hostcheck.compile_objects(os.path.join(base, "obj"), srcs, FLAGS, _RUN["includes"],
                                                        tool="dos16_hostcheck")
            results = hostcheck.run_parallel(_one_control, controls, hostcheck.cores())
        red = []
        for ctl, (ok, hit, _) in zip(controls, results):
            if ok:
                print(f"  {'RED  ' if hit else 'green'} {ctl[0]} -> {ctl[4]}")
            else:
                print(f"  ERROR {ctl[0]} (never ran): {hit}")
            red.append(ok and hit)
        print(f"dos16_hostcheck: positive control: {sum(red)} of {len(red)} RED")
        return 0 if all(red) else 1
    with tempfile.TemporaryDirectory() as tmp:
        _RUN["exe"] = build(tmp)
        # The long ones first: the check takes as long as its last section, printed in their own order.
        labels = [s[0] for s in sections()]
        order = sorted(range(len(labels)), key=lambda i: labels[i] not in LONG)
        done = dict(zip(order, hostcheck.run_parallel(_one_section, order, hostcheck.cores())))
        results = [done[i] for i in range(len(labels))]
    fails = {}
    for (label, _, _), (ok, got, printed) in zip(sections(), results):
        sys.stdout.write(printed)
        if not ok:
            got = {label: [f"{label}: the section stopped -- {got}"]}
        for key, msgs in got.items():
            fails.setdefault(key, []).extend(msgs)
    for key in fails:
        for f in fails[key]:
            print("  FAIL " + f)
    print(f"dos16_hostcheck: {'FAILED' if fails else 'PASS'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
