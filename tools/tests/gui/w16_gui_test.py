#!/usr/bin/env python3
"""w16 running Win16 programs in toywm (docs/design/w16-design.md), checked by pixel.

The programs are the project's own NASM samples (userland/utils/w16/samples/,
built by tools/gen/gen_ne.py), so the test ships with the tree; no Microsoft
file is involved.

1. **gdi.exe draws everything where it put it** (its header lists the
   places): a string-table string, a bitmap resource put with
   SetDIBitsToDevice and through a memory DC with BitBlt -- SRCCOPY the
   same colours, NOTSRCCOPY every one inverted (by palette index, as 3.11 did), and the DIB's rows the
   right way up -- a pen line that stops short of its end point, a brush
   rectangle inside a pen edge, text copied through the global and local
   heaps, a square that appears only once its timer has fired three
   times; and a metafile played at twice its size through MM_ANISOTROPIC
   (PlayMetaFile, lib/uwmf: a NULL-pen rectangle and an ellipse), a PatBlt
   cut by IntersectClipRect inside SaveDC/RestoreDC, and a Polygon.
2. **The window controls**: Maximize's arrow sits a row higher than
   Minimize's, as 3.11 drew them; Alt+Space opens w16's own control menu (a
   popup), X maximizes -- the window takes the work area and the frame
   loses its border, so the caption reaches the top-left pixel -- and
   Alt+Space, Enter restores the size it had.
3. **A fault is told**: fault.exe's click is a general protection fault;
   the Application Error box opens, Enter closes it, the program ends,
   and its crash report's message names the fault and where.
4. **INI files, both ways**: gdi.exe draws a magenta square only when
   GDITEST.INI (written here first, in drive C:'s WINDOWS folder) says
   Square=1, and writes Written=yes to it itself.
5. **A program's own settings** (/home/user/.config/win16/<program>.conf, w16prefs.h):
   scale=2 opens gdi.exe at exactly twice its size, scale=1.5 at exactly
   1.5 times with method=pixels leaving only pure colours across an edge
   and method=smooth blending them, and frame=desktop gives hello.exe
   toywm's frame with the client still the size the program asked for.
6. **Retro Launcher**: the launcher lists the samples, a double click on
   one runs it, and `retrolauncher FILE` runs a program with no launcher window
   (the File Manager's Open for an .exe).
8. **Dialogs and the menu bar** (dialog.exe): Alt+F, C ticks File >
   Checked off (CheckMenuItem; Checked=0 lands in DIALOG.INI), F2 is an
   accelerator for File > Number..., whose dialog starts at 42 and keeps
   what is typed over it (Value=), a right click's MessageBox answers No
   with its mnemonic (Box=7), and Help > About is ShellAbout's box. A second
   GetDC while one is held is another DC, the first keeping its pen (NestedDC=1).
7. **A program's calls** (`retrolauncher --calls FILE`, apps/apps/retrolauncher/calls.c): fault.exe
   lacks exactly USER.200 OpenComm and has one stand-in, IsIconic
   (`w16 --check` says `partly 1` and why), so its window opens on the
   Missing chip with that one row under two module chips (All, USER);
   Partly lists IsIconic; All lists every import `w16 --check` counts;
   a search narrows it to one; Ctrl+C copies the rows shown; hello.exe,
   which lacks nothing, opens on All, and gdi.exe -- nothing missing, one
   stand-in (PlayMetaFile) -- on Partly; and the launcher's details panel
   opens the window for the selected program.
9. **The pointer under a capture** (hello.exe's scrolling edit): an
   I-beam over the text, an arrow over the scroll bar, and dragging the
   thumb onto the text keeps the arrow until the button is let go.
10. **Drives and folders**: drive D: mapped to /home/user/w16d gets hello.exe's
   D:\\HELLO.TXT; nine folders in /home/user/.config/win16.conf make thirteen sidebar rows in two sections (the
   list had room for eight); a folder's right-click Move down is saved.
11. **From the File Manager** (`retrolauncher FILE`, `--details`, the desktop
   entry's actions): hello.exe runs at once, fault.exe (a call missing)
   gets the run card, an MZ file that is not Windows 3.x gets "cannot run
   here", `from_files=ask` cards hello.exe too, `--details` names the
   rows, and the File Manager's right-click on fault.exe lists Show its
   calls under Open, which opens the calls window.
12. **The details panel and Options** (`--show`): in a short window
   fault.exe's Run sits in the pinned footer and its Drive C: row is
   scrolled out; the wheel brings it into view above Run; the Options
   window takes a bigger size, and a smaller one with its page scrolling,
   but has a floor.
13. **Options > Sound**: Windows 3.11's seven events with no WIN.INI on
   drive C:; the first row's Play plays SaunaOS's chime, and nothing once
   the Sounds choice is Off (before OK).
14. **Why?** on a stand-in: IsIconic's cell in fault.exe's calls window
   and its link in the details panel each open "IsIconic - partly there"
   with its section of the calls page, and a working call's About opens
   "<name> - about"; a Missing row's What? opens "<name> - not there yet"
   with its section of the missing calls' page, and so does the panel's
   What? link; `w16 --why` prints a stand-in's section, a missing call's,
   and the made-up card for a missing call with no text or no name.

15. **The coprocessor** (fpu.exe, cpu16_x87.c + win87em16.c): with _fpMath's
   control word, 1/0 and sqrt(-1) each reach the program's handler once,
   as 83h and 81h, and the FWAIT after them runs on; a ninth load is a
   stack overflow, 8Ah; masked, 1/0 calls nothing and BX=8 reports the
   zero divide; sqrt(2) * 1e9 stored by FISTP is 1414213562 exactly.
   UNDER TCG the x87 is QEMU's, which has no stack fault: the test asks
   QEMU (`info kvm`) and expects no 8Ah there, and exactly 8Ah under KVM
   and on bare metal (`--host`).

16. **GDI's curves as 3.11 drew them** (shapes.exe, gdi16.c): Ellipse(150, 10,
   210, 50)'s rows start in exactly as many pixels as real 3.11's did,
   RoundRect's 20 x 16 corners likewise (the midpoint ellipse both), a
   pie's vertical radius steps across a pixel where 3.11's did, and its
   brush reaches the radius with no gap.

17. **Calls that need no window** (wincalls.exe): huge GlobalAlloc and GlobalReAlloc, GetDIBits,
   Get/SetBitmapBits, ExtFloodFill on a 1-bit bitmap, INT 2Fh, EqualRect, AnsiUpperBuff, wvsprintf,
   the Windows and System directories, GlobalLRUNewest, the colour and text-align
   state of a device context, CreatePalette -- each answer written to WINCALLS.INI
   and compared with what Windows 3.11 answers.

18. **The Open dialog on a program's own template** (opendlg.exe): Read Only and Help hidden or
   shown by the flags, and Read Only's box as OK found it handed back in OFN_READONLY.

19. **Retro Launcher's missing calls, trace, INI file and drives** (`retro_round`): `missing=zero` in
   fault.exe's own settings answers OpenComm 0 and its record names the call; the details panel has the
   Missing calls row and its footer says "1 missing call / answered 0 -- which?", whose link scrolls the
   panel to them; the run card's "Run, skipping them" runs it so this once; the split Run button's arrow
   opens its three ways to run above it, Run with trace records the trace and the stop, and the footer's
   Open the trace opens Log Viewer; its INI file is "None yet" until Make one... makes it (and opens
   Notepad), then its first lines; a CD-ROM drive is a sidebar row under Windows 3.x listing the program in its
   subfolder, and w16's trace names its label_d; Options has When a call is missing, and Drives saves a
   drive's Type and Label. No footer control sticks out of the panel or overlaps another.
20. **The screen effect** (`screen_effect`, w16.c + ucrt): gdi.exe at 2x with scanlines in its own
   settings keeps its 3.1 caption pixel for pixel and darkens the second screen line of every 3.1 row
   in its client, where plain the two match; Alt+Space, E opens the Screen effect cascade beside the
   control menu, its last row lights under the pointer at once, the kept effect is drawn again when the
   menus close, O chooses Off -- saved to its own file by hlpbroker -- and the client is plain again,
   and then Custom (its look is no preset) turns that look back on.
21. **MDI** (`mdi`, mdi.exe, mdi16.c): two documents, the last made active (its caption navy, the
   first's white); Ctrl+F6 activates the first; Window > Maximize gives the frame "MDI test - [One]"
   and its bar the document's control-menu box and Restore; Window > Restore takes them away; Run
   Hello's WinExec opens hello.exe's window, a second w16 the compositor started -- with no filesystem
   call on the WM's thread for it (its file's check and the spawn are the spawn thread's).
22. **Program Manager's groups** (`groups`, grp16.c): `w16 --groups` makes none without a PROGMAN.EXE
   on drive C:, then RL1.GRP for the samples' folder, listed once in PROGMAN.INI however often it runs.
23. **Full windows** (`fullwin`, fullwin.exe): FrameRgn's width, an icon's VGA colours and its 16-colour
   picture, the screen read straight after a second window painted, SW_SHOWNORMAL restoring it, a
   journal's last click before its hook's post, and no shadow round the second window; the focus off
   a hidden window's button, a byte-aligned window's MoveWindow where it asked, and a push button's
   corners DefWindowProc's white on a grey child; with check 2, Restore's glyph.
24. **MCI** (`mci`, mci.exe, mci16.c): orbit.avi as an AVIVideo device -- opened by alias, its length
   in frames and ms and through MCI_STATUS, drawn where MCI_PUT said, played with notify to its end,
   sought while stopped (its frame drawn at a new destination); an unknown device's error and text;
   "where window", a binary open of "type!element", MCI_WINDOW's text, one notification for a waited play.
25. **A fullscreen main window** (`fullscreen`, fullscr.exe, the shape of Sierra's games and Setup): a
   captionless WS_POPUP shown maximized fills SaunaOS's screen, its 640 x 480 scaled by the largest
   quarter step that fits and centred on black (its green and yellow corners where that puts them); a
   cursor the module lacks is NULL; no pointer over it, as it answers WM_SETCURSOR; a click lands at its point in the picture;
   SetCursorPos puts the pointer on the picture's point, fit and centring counted; and a dialog over it
   is drawn at the picture's scale, grey from its WM_CTLCOLOR brush (CTLCOLOR_DLG), its static red.
26. **PeekMessage idling** (`peek_idle`, peek.exe): an empty answer after the program's own work costs
   no millisecond (Sierra's SCI peeks once a frame); back to back, a tight poll still gives one up.
27. **A missing runtime DLL** (`missing_dll`, needsvb.exe + rtstub.dll; needdll16.c, the launcher's Add
    file...): with no VBRUN300.DLL on drive C:, w16 opens "Runtime test needs a file" (drawn: its heading
    has ink, Choose file... is the accent and Cancel is not) and Cancel ends it; Choose file... on a file
    that is no DLL says so and copies nothing; on rtstub.dll it copies it to C:\\WINDOWS\\SYSTEM as
    VBRUN300.DLL and the program starts (its message box). In Retro Launcher the same program's panel
    says "Needs VBRUN300.DLL, the Visual Basic 3.0 runtime" with Add file..., and Run is greyed -- by
    the panel's own report and by pixel; Add file... with rtstub.dll takes the row away and Run is the
    accent again. Positive control (mutate.py): make find_need() answer 0 -- the dialog checks redden;
    drop `|| needs` from layout()'s `g_run.disabled` -- the greyed-Run checks redden; drop add_dll()'s
    recheck(p) -- the row-goes checks redden.
28. **Menus from the keyboard** (`menukeys`, menukeys.exe; barmode16.c, DefWindowProc's system keys):
    a journal's Alt, Down, Down, Enter chooses Open from the focused SECOND window's File menu (Windows
    Basics opens Write's so), its procedure seeing the Alt as WM_SYSKEYDOWN first; a hook shaped as the
    Tutorial's, moving on at every HC_GETNEXT, ends on Open and reaches its done mark (two asks an event
    while the menu has the keyboard), Open chosen by Enter, and a copy of the screen holds that menu;
    on the main window a
    real Alt alone lights File (navy), Right lights Edit, Down and Enter choose Copy; Alt+F, Down and
    Enter choose Open.
29. **Byte alignment** (`byte_aligned`, dlgplace.exe): seven windows at the x 3.11 put them -- dialogs
    (class #32770, whose style GetClassWord answers 2808) and popups of CS_BYTEALIGNWINDOW and
    CS_BYTEALIGNCLIENT classes, each edge on the NEAREST multiple of 8, a remainder of 4 going up.
30. **A menu bar that wraps** (`menuwrap`, menuwrap.exe; menubar16.c): a bar wider than its window takes
    a second row, as 3.11 did WinBench's -- the client under both (WM_SIZE's height), no line between
    the rows, "\b&Help" at the last row's right end, a row-2 title's popup dropped under row 2 -- and a
    DrawMenuBar after two titles are deleted gives one row back, the client a row taller.
31. **A busy program's drawing is shown** (`busy_draw`, busydraw.exe; gdi16.c's w16_gdi_busy_flush): a
    black box drawn through GetDC is on the screen while the program then works 8 s without asking for
    a message, as 3.1 drew straight onto the screen (WinBench's disk test labels).
32. **A modeless dialog shown and hidden** (`dialog_hide`, dlghide.exe; dialog16.c, user16.c): read off
    the screen straight after CreateDialog its caption is the active navy, and ShowWindow(SW_HIDE) takes
    its window away -- the Windows Tutorial photographs its Open dialog so and hides it under its tips.
    3.11 answers the same (DLGHIDE.INI, run on the reference VM). Its template's plain OK stays plain
    while the edit has the first focus, and SetFocus on its owner makes it inactive inside the call.
33. **An erase inside an activation** (`syscolor_erase`, syscolor.exe; user16.c's w16_erase_owed): the
    background SetSysColors owes is not erased by it, nor by a SetFocus that activates a window already
    on top, but by one that raises a window -- every window owing one, its paint left owed -- and not by
    a SetFocus back into the window already active. Windows Basics' page 43 photographs Program Manager
    blank so.
34. **A combo box's height** (`combo_height`, cbheight.exe; list16.c): shut at 3.11's h + 4 +
    min(h / 4, 4) for its font's height h, its WS_BORDER taken off.
35. **A list box's rectangle** (`border_rects`, lbrect.exe; list16.c): a pixel bigger on every side than
    asked, as 3.1's list box made itself; an edit and a static keep the template's rectangle. Then which
    caption is lit: a second dialog opened dims the first and the main window, a click on the main
    window dims both dialogs, a click on the first dialog lights it again (dlgwin16.c's on_focus).
36. **Translated is interpreted** (`jit_picture`, gdi.exe; jit16*.c): with every block of its 16-bit code
    translated at its first arrival (`--jit-threshold 1`) gdi.exe's client is the interpreter's
    (`--no-jit`) pixel for pixel, and its `--stats` file shows code ran translated.

Every colour is compared with a tolerance of 0: the client buffer is
32-bit and nothing between it and the screendump blends.
"""

RUNNER = {
    "name": "w16",
    "covers": "Win16 programs: GDI and resources by pixel, window controls, a fault",
    "crashes": ["w16"],   # a faulted program ends in abort() and a crash report (w16.c)
}

import argparse
import re
import shlex
import sys
import time

import os  # noqa: E402
import tempfile
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui          # noqa: E402
from qmp_test import QMPSession                        # noqa: E402
import port_guard  # noqa: E402
import filemanager_test as fm  # noqa: E402
from harness import Results, poll  # noqa: E402

GDI_TITLE = "GDI test (Win16)"
HELLO_TITLE = "Hello (Win16)"
INI = "/home/user/Win16/WINDOWS/GDITEST.INI"
GDI_CONF = "/home/user/.config/win16/usr_share_w16_gdi.exe.conf"
POPUP_TITLE = "Popup test"
FULLSCR_TITLE = "Fullscreen test"
FULLSCR_INI = "/home/user/Win16/WINDOWS/FULLSCR.INI"
HELLO_CONF = "/home/user/.config/win16/usr_share_w16_hello.exe.conf"
LAST = "/home/user/.local/state/win16/usr_share_w16_{}.exe.last"   # what the launcher's "Last run" reads
FAULT_TITLE = "Fault (Win16)"
FRAME, CAPTION = 4, 19     # userland/utils/w16/w16_internal.h's W16_FRAME, W16_CAPTION

RED, GREEN, BLUE, WHITE = (255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 255)
ODD = (200, 100, 50)        # gdi.exe's brush of a colour the 16-colour VGA has not got
YELLOW, CYAN, MAGENTA, BLACK = (255, 255, 0), (0, 255, 255), (255, 0, 255), (0, 0, 0)
# w16 shows 3.11's colours as VGA did (ctl16.c's w16_vga): navy and the face grey shift.
NAVY, FACE = (0, 0, 168), (192, 199, 200)


def shot(qmp, path):
    from PIL import Image
    qmp.screenshot(path)
    with Image.open(path) as im:
        return im.convert("RGB")


# A colour inverted as the display did it: its palette index's complement, not its RGB's (blit16.c).
# Measured on real 3.11 (2026-10-22): Paintbrush's selected tool, a DSTINVERT, turns dark cyan red,
# magenta dark green and dark magenta green. The eight here, shown as VGA showed the dark ones.
INVERSE = {RED: (87, 168, 168), GREEN: (168, 87, 168), BLUE: (168, 168, 87), WHITE: BLACK,
           YELLOW: NAVY, CYAN: (168, 0, 87), MAGENTA: (0, 168, 87), BLACK: WHITE}


def inv(c):
    return INVERSE[c]


def sh(dbg, cmd):
    """A kernel-shell command -- except `write`/`append`, which write their
    line AS THE DESKTOP'S ACCOUNT (DebugConsole.as_user()): every file this
    tool writes is one w16, its brokers or the desktop then rewrites."""
    verb, _, rest = cmd.partition(" ")
    if verb in ("write", "append"):
        path, _, text = rest.partition(" ")
        op = ">" if verb == "write" else ">>"
        return dbg.as_user(f"printf '%s\\n' {shlex.quote(text)} {op} {shlex.quote(path)}") or ""
    return dbg.send(f"sh {cmd}") or ""


def probe(dbg, res):
    """w16probe.exe's answers (userland/utils/w16/samples/w16probe.asm), against Windows 3.1's: the dialog
    base units at VGA, no button down, a 1000-pixel font measuring ten times a 100-pixel one (Clock
    sizes its digits so), and R2_NOT on light grey giving the palette's dark grey (Clock's second hand)."""
    sh(dbg, "mkdir /home/user/Win16")
    sh(dbg, "mkdir /home/user/Win16/WINDOWS")
    sh(dbg, "rm /home/user/Win16/WINDOWS/W16PROBE.INI")
    sh(dbg, "w16 /usr/share/w16/w16probe.exe")
    out = sh(dbg, "cat /home/user/Win16/WINDOWS/W16PROBE.INI")
    got = dict(re.findall(r"(\w+)=([0-9A-F]+)", out))
    res.check("GetDialogBaseUnits answers 3.1's VGA units, 8 by 16", got.get("Base") == "00100008", got)
    res.check("GetAsyncKeyState says the left button is up", got.get("Async") == "0000", got)
    w1000, w100 = int(got.get("Wide1000", "0"), 16), int(got.get("Wide100", "0"), 16)
    res.check("a 1000-pixel font measures ten times a 100-pixel one (not cut at what ugfx can draw)",
              w100 > 0 and 9.5 <= w1000 / w100 <= 10.5, f"{w1000} / {w100}")
    res.check("R2_NOT on light grey is dark grey, as on 3.1's palette, and GetPixel says 0x808080",
              got.get("Not") == "00808080", got)
    res.check("MapVirtualKey: VK_A to scan 1E, scan 1E to VK_A, VK_OEM_1 to ';'",
              (got.get("Map0"), got.get("Map1"), got.get("Map2")) == ("001E", "0041", "003B"), got)
    fam, tt = int(got.get("Families", "0"), 16), int(got.get("TrueType", "0"), 16)
    res.check("EnumFontFamilies calls back once per family, the TrueType ones flagged (Character Map's list)",
              fam > tt > 0, f"{fam} families, {tt} TrueType")
    dash = int(got.get("Dash", "0"), 16)
    res.check("0x97 is an em dash at 100 pixels, as 3.1's ANSI table has it -- not a space's width",
              90 <= dash <= 110, f"{dash} px")
    res.check("SystemParametersInfo: SPI_GETBORDER is 3.1's 3, and 5 after SPI_SETBORDER for the run",
              (got.get("Border"), got.get("Border2")) == ("0003", "0005"), got)
    res.check("SPI_GETICONTITLELOGFONT: MS Sans Serif 8 point at 96 dpi, height -11",
              got.get("Title") == "FFF5", got)
    res.check("SPI_ICONHORIZONTALSPACING with no WIN.INI key is 3.11's 75 (its Desktop dialog's)",
              got.get("Spacing") == "004B", got)
    res.check("VerFindFile: a shared file no disk has goes in C:\\WINDOWS\\SYSTEM (18 bytes with its NUL)",
              (got.get("Ver"), got.get("VerDest")) == ("0000", "0012"), got)
    res.check("RectVisible: a rectangle on the bitmap is visible, one far off it is not",
              got.get("Vis") == "00010000", got)
    res.check("GetDoubleClickTime answers what SetDoubleClickTime(300) set",
              got.get("Dbl") == "012C", got)
    res.check("SwapMouseButton answers the buttons' state before each call: not swapped, then swapped",
              got.get("Swap") == "00000001", got)
    res.check("regions: PtInRegion in and out, OffsetRgn a SIMPLEREGION, GetRgnBox moved by it",
              got.get("Rgn") == "000100000002000F", got)
    res.check("GetSysColor(COLOR_BACKGROUND) is 3.1's light grey (VGA.DRV's OEMBIN), not teal",
              got.get("Desk") == "00C0C0C0", got)
    res.check("SetSysColors changes what GetSysColor answers for the run: COLOR_BTNFACE blue",
              got.get("Sys") == "00FF0000", got)
    res.check("CombineRgn XOR is exact: COMPLEXREGION, the overlap out, the rest in",
              got.get("Xor") == "000300000001", got)
    res.check("CreatePolygonRgn is the triangle, not its bounding box: 2,2 in, 15,15 out",
              got.get("Poly") == "00010000", got)
    res.check("ExcludeClipRect cuts a hole in the middle of the clip: a fill leaves it white",
              got.get("Hole") == "00FFFFFF00000000", got)
    text = dict(re.findall(r"(\w+)=(.*)", out))
    res.check("LZOpenFile finds a bare name in C:\\WINDOWS (OpenFile's search) and gives an LZ handle",
              got.get("LZ") == "0190", got)
    res.check("LZRead and LZSeek see the SZDD file's 10 expanded bytes, not its 24 on disk",
              (got.get("LZRead"), got.get("LZEnd"), text.get("LZText", "").strip()) ==
              ("000A", "0000000A", "Hello, w16"), text)
    res.check("GetExpandedName puts back the letter COMPRESS -r stored: LZPROBE.TX_ -> LZPROBE.TXT",
              text.get("LZName", "").strip().upper() == "C:\\WINDOWS\\LZPROBE.TXT", text)
    res.check("an LBS_EXTENDEDSEL list counts and lists its selection (Control Panel's Fonts)",
              got.get("Multi") == "0000000200010002", got)
    res.check("LB_GETSELCOUNT of a single-selection list is LB_ERR", got.get("Single") == "FFFF", got)
    res.check("an LBS_OWNERDRAWVARIABLE list keeps each item's own height (Fonts' Sample rows)",
              got.get("Var") == "001E001E", got)
    res.check("GetRasterizerCaps: TrueType available and enabled", got.get("Raster") == "0003", got)
    res.check("AddFontResource counts a TrueType file's font, and none in a file that is no font",
              got.get("Font") == "00010000", got)
    res.check("DOS's date and time are Windows' own to set: 2000-01-02 and 13:14 read back, the 30th of "
              "February refused", got.get("Clock") == "0007D00102FF000D0E", got)
    res.check("GetWindowPlacement: its length, shown normally, the window's own rectangle (Control Panel's "
              "exit)", got.get("Place") == "001600010064003C", got)
    res.check("CreateDC(\"DISPLAY\") gives the screen's DC (the Windows Tutorial's first call)",
              got.get("Disp") == "0001", got)
    cp = got.get("Cp", "")
    res.check("TA_UPDATECP: TextOut draws at the current position and moves it on by the text's width",
              len(cp) == 8 and cp[:4] == cp[4:] and cp[:4] != "0000", got)
    res.check("a WS_POPUP naming no border has none: its client is all 100 x 60",
              got.get("Pop") == "0064003C", got)
    res.check("DefWindowProc(WM_ERASEBKGND) with no class brush answers 0, so the program erases",
              got.get("Erase") == "0000", got)
    res.check("no WM_TIMER arrives after KillTimer, though the timer was due",
              got.get("Kill") == "0000", got)
    res.check("GetDIBits' 4-bit table is 3.1's sixteen: 7 dark grey, 15 white",
              got.get("Pal") == "0080808000FFFFFF", got)
    calc = got.get("Calc", "")
    res.check("DT_CALCRECT measures a wrapped line with the space it broke at",
              len(calc) == 8 and calc[:4] == calc[4:], got)
    res.check("ValidateRect takes a rectangle out of the update region: GetUpdateRect then answers what "
              "is left, and nothing once all of it is validated", got.get("Upd") == "00010000001E0064003C0000", got)
    res.check("LoadBitmap(NULL, OBM_REDUCE) with no VGA.DRV gives w16's own Minimize button, VGA.DRV's 19 x 18",
              got.get("Obm") == "00130012", got)
    res.check("WH_JOURNALPLAYBACK is played: its mouse move skipped past once, the pointer where it said",
              got.get("Jrnl") == "0001001E0028", got)
    res.check("DrawText underlines a line's last &-letter only, as 3.1 did: the b of \"&a&b\", not the a",
              got.get("Mark") == "FFFF0000", got)
    res.check("an Arial letter is smoothed by default: some of its pixels grey", int(got.get("Grey", "0"), 16) > 0, got)
    hard_truetype(dbg, res)
    fr = got.get("FileRes", "")
    res.check("GetFileResourceSize and GetFileResource read gdi.exe's bitmap from the file: a "
              "BITMAPINFOHEADER", len(fr) == 12 and int(fr[:8], 16) > 0x28 and fr[8:] == "0028", got)


def hard_truetype(dbg, res):
    """win16.conf's truetype=hard draws TrueType as 3.1 did: w16probe.exe's Arial "O" has no grey pixel."""
    was = sh(dbg, f"cat {WIN16_CONF}")
    sh(dbg, f"append {WIN16_CONF} truetype=hard")
    sh(dbg, "rm /home/user/Win16/WINDOWS/W16PROBE.INI")
    dbg.as_user("w16 /usr/share/w16/w16probe.exe")   # the person's win16.conf: root reads /etc's alone
    got = dict(re.findall(r"(\w+)=([0-9A-F]+)", sh(dbg, "cat /home/user/Win16/WINDOWS/W16PROBE.INI")))
    res.check("truetype=hard: an Arial letter's pixels are each black or white, none grey", got.get("Grey") == "0000", got)
    lines = [ln for ln in was.splitlines() if "=" in ln or ln.startswith("[")] if "No such" not in was else []
    if lines:                                    # the file as it was
        sh(dbg, f"write {WIN16_CONF} {lines[0]}")
        for ln in lines[1:]:
            sh(dbg, f"append {WIN16_CONF} {ln}")
    else:
        sh(dbg, f"rm {WIN16_CONF}")


def gdi_checks(dbg, qmp, res, tmp):
    sh(dbg, "mkdir /home/user/Win16")
    sh(dbg, "mkdir /home/user/Win16/WINDOWS")
    sh(dbg, f"write {INI} [GdiTest]")
    sh(dbg, f"append {INI} Square=1")
    sh(dbg, f"rm {GDI_CONF}")
    win = dbg.spawn("/bin/w16 /usr/share/w16/gdi.exe", GDI_TITLE)
    res.check("gdi.exe opens its window", win is not None, "no window")
    if not win:
        return None
    ox, oy = win["x"] + FRAME, win["y"] + FRAME + CAPTION

    # The timer's square, or 5 s of waiting for it.
    im = None
    end = time.time() + 5
    while time.time() < end:
        im = shot(qmp, f"{tmp}/w16_gdi.png")
        if im.getpixel((ox + 103, oy + 53)) == GREEN:
            break
        time.sleep(0.3)
    px = lambda x, y: im.getpixel((ox + x, oy + y))
    res.check("the timer fired three times: the square is green", px(103, 53) == GREEN,
              f"got {px(103, 53)}")

    # The bitmap: its top half red, green, blue, white in 4-pixel bands,
    # its bottom half yellow, cyan, magenta, black.
    top, bottom = [RED, GREEN, BLUE, WHITE], [YELLOW, CYAN, MAGENTA, BLACK]
    def bitmap_at(x0, invert):
        got = [px(x0 + 4 * i + 1, 31) for i in range(4)] + [px(x0 + 4 * i + 1, 35) for i in range(4)]
        want = [inv(c) if invert else c for c in top + bottom]
        return got == want, f"got {got} want {want}"
    def bitmap_at_y(x0, y_top, y_bottom):
        got = [px(x0 + 4 * i + 1, y_top) for i in range(4)] + [px(x0 + 4 * i + 1, y_bottom) for i in range(4)]
        return got == top + bottom, f"got {got} want {top + bottom}"
    ok, why = bitmap_at(16, False)
    res.check("SetDIBitsToDevice: the bitmap's colours, top row first", ok, why)
    ok, why = bitmap_at(40, False)
    res.check("CreateDIBitmap + memory DC + BitBlt SRCCOPY: the same colours", ok, why)
    ok, why = bitmap_at(64, True)
    res.check("BitBlt NOTSRCCOPY: every colour inverted", ok, why)

    res.check("the red pen line runs x 16..79 and stops short of 80",
              px(16, 50) == RED and px(79, 50) == RED and px(80, 50) == WHITE,
              f"16:{px(16, 50)} 79:{px(79, 50)} 80:{px(80, 50)}")
    res.check("Rectangle: a black edge, a blue fill, nothing past its right edge",
              px(16, 56) == BLACK and px(47, 71) == BLACK and px(30, 64) == BLUE
              and px(48, 64) == WHITE,
              f"edge {px(16, 56)}/{px(47, 71)} fill {px(30, 64)} outside {px(48, 64)}")
    dark = lambda y: sum(1 for x in range(4, 120) if sum(px(x, y + 0)) < 200)
    res.check("the string-table string and the heaps' text are drawn",
              any(dark(y) for y in range(4, 16)) and any(dark(y) for y in range(80, 92)),
              "a text row has no dark pixel")
    res.check("GetPrivateProfileInt read Square=1 from the INI file: the square is magenta",
              px(123, 53) == MAGENTA, f"got {px(123, 53)}")
    # A metafile through MM_ANISOTROPIC at twice its size (PlayMetaFile, lib/uwmf),
    # SaveDC/IntersectClipRect/RestoreDC, and Polygon.
    res.check("PlayMetaFile: the red square at twice its size, a NULL pen leaving its right edge out",
              px(141, 31) == RED and px(178, 68) == RED and px(179, 50) == WHITE,
              f"141,31:{px(141, 31)} 178,68:{px(178, 68)} 179,50:{px(179, 50)}")
    res.check("PlayMetaFile: an ellipse, its middle green and its box's corner not",
              px(200, 50) == GREEN and px(182, 32) == WHITE and px(219, 50) != WHITE,
              f"middle {px(200, 50)} corner {px(182, 32)} right edge {px(219, 50)}")
    res.check("IntersectClipRect: the PatBlt is cut to the clip, inside SaveDC/RestoreDC",
              px(156, 84) == BLUE and px(144, 84) == WHITE and px(156, 96) == WHITE and px(166, 84) == WHITE,
              f"in {px(156, 84)} left {px(144, 84)} below {px(156, 96)} right {px(166, 84)}")
    res.check("Polygon: a blue triangle, its edge black, nothing past its long side",
              px(186, 86) == BLUE and px(180, 92) == BLACK and px(208, 104) == WHITE,
              f"inside {px(186, 86)} edge {px(180, 92)} outside {px(208, 104)}")
    res.check("a (200,100,50) brush at 256 colours: solid, as asked",
              all(px(x, y) == ODD for x in (100, 107, 115) for y in (62, 66, 69)),
              f"100,62:{px(100, 62)} 107,66:{px(107, 66)} 115,69:{px(115, 69)}")
    ok, why = bitmap_at_y(78, 59, 63)
    res.check("a RECORDED metafile played back: a red rectangle with a black edge, and the bitmap blitted into it",
              px(56, 60) == BLACK and px(75, 60) == BLACK and px(60, 60) == RED and px(66, 64) == RED and ok,
              f"edge {px(56, 60)}/{px(75, 60)} fill {px(60, 60)}/{px(66, 64)}; bitmap {why}")
    res.check("the program's caret: a 2-pixel black bar at its SetCaretPos, the white past it untouched",
              px(224, 80) == BLACK and px(225, 87) == BLACK and px(226, 80) == WHITE and px(224, 88) == WHITE,
              f"224,80:{px(224, 80)} 225,87:{px(225, 87)} 226,80:{px(226, 80)} 224,88:{px(224, 88)}")
    ini = sh(dbg, f"cat {INI}")
    res.check("WritePrivateProfileString kept the file's line and added its own",
              "Square=1" in ini and "Written=yes" in ini, f"the file: {ini!r}")
    return win


def window_controls(dbg, qmp, res, win):
    w0, h0 = win["w"], win["h"]
    # Each arrow's apex is the one black pixel in a row with button face either side and face above
    # or below (the frame's corner notch has black over and under): Minimize's is its bottom row,
    # Maximize's its top. On 3.11 they are four rows apart (rows 14 and 10).
    dbg.settle()
    im = shot(qmp, f"{TMP}/w16_caption.png")
    apex = sorted((x, y) for y in range(win["y"], win["y"] + 24)
                  for x in range(win["x"] + w0 - 48, win["x"] + w0 - 1)
                  if im.getpixel((x, y)) == BLACK and im.getpixel((x - 1, y)) == FACE
                  and im.getpixel((x + 1, y)) == FACE
                  and FACE in (im.getpixel((x, y - 1)), im.getpixel((x, y + 1))))
    res.check("Maximize's arrow sits a row higher than Minimize's, as on 3.11",
              len(apex) == 2 and apex[0][1] - apex[1][1] == 4, f"apexes {apex}")
    dbg.key("0x20", mods="alt")
    time.sleep(0.5)
    popups = [w for w in dbg.windows() if w["popup"]]
    res.check("Alt+Space opens w16's control menu", len(popups) == 1, f"popups={len(popups)}")
    dbg.key("x")
    end = time.time() + 5
    cur = win
    while time.time() < end:
        cur = dbg.window(GDI_TITLE)
        if cur and cur["state"] == "maximized" and cur["w"] > w0:
            break
        time.sleep(0.2)
    res.check("X maximizes the window", cur and cur["state"] == "maximized" and cur["w"] > w0,
              f"{cur and cur['state']} {cur and cur['w']}x{cur and cur['h']}")
    dbg.settle()
    im = shot(qmp, f"{TMP}/w16_max.png")
    res.check("maximized, the frame has no border: the caption reaches the top-left pixel",
              im.getpixel((cur["x"] + 2, cur["y"] + 2)) == FACE
              and im.getpixel((cur["x"] + 40, cur["y"] + 4)) == NAVY,
              f"corner {im.getpixel((cur['x'] + 2, cur['y'] + 2))} "
              f"caption {im.getpixel((cur['x'] + 40, cur['y'] + 4))}")
    # Restore's glyph, 3.11's OBM_RESTORE: an arrow up over one down, four rows each.
    bx = cur["x"] + cur["w"] - 18
    rows = [y for y in range(cur["y"], cur["y"] + 18)
            if any(im.getpixel((x, y)) == BLACK for x in range(bx + 3, bx + 15))]
    res.check("...and Restore's arrows are four rows each, two apart, as 3.11's",
              len(rows) == 8 and rows[4] - rows[3] == 3, f"rows {rows}")
    dbg.key("0x20", mods="alt")
    time.sleep(0.5)
    dbg.key("0x0a")
    end = time.time() + 5
    while time.time() < end:
        cur = dbg.window(GDI_TITLE)
        if cur and cur["state"] == "normal" and (cur["w"], cur["h"]) == (w0, h0):
            break
        time.sleep(0.2)
    res.check("Alt+Space, Enter restores the size it had",
              cur and cur["state"] == "normal" and (cur["w"], cur["h"]) == (w0, h0),
              f"{cur and cur['state']} {cur and (cur['w'], cur['h'])} want {(w0, h0)}")
    dbg.close_window(GDI_TITLE)


def fault(dbg, res):
    win = dbg.spawn("/bin/w16 /usr/share/w16/fault.exe", FAULT_TITLE)
    res.check("fault.exe opens its window", win is not None, "no window")
    if not win:
        return
    before = set((dbg.send("sh ls /var/crash") or "").split())
    dbg.click(win["x"] + win["w"] // 2, win["y"] + win["h"] // 2)
    end = time.time() + 5
    while time.time() < end and not any(w["popup"] for w in dbg.windows()):
        time.sleep(0.2)
    res.check("a click faults, and the Application Error box opens",
              any(w["popup"] for w in dbg.windows()), "no popup")
    dbg.key("0x0a")
    end = time.time() + 10
    while time.time() < end and dbg.window(FAULT_TITLE):
        time.sleep(0.3)
    res.check("Enter closes the box and the program ends", dbg.window(FAULT_TITLE) is None,
              "the window is still there")
    new = [f for f in (dbg.send("sh ls /var/crash") or "").split()
           if f.startswith("w16-") and f.endswith(".crash") and f not in before]
    out = dbg.send(f"sh crashlog {new[-1]}") if new else ""
    res.check("its crash report's message names the fault and where",
              "fault.exe: general protection fault at 0001:" in (out or ""),
              f"new reports {new}; crashlog said {(out or '')[:200]!r}")
    last = sh(dbg, f"cat {LAST.format('fault')}")
    res.check("its last run is recorded as the stop", "stopped" in last and "general protection" in last,
              f"the file: {last!r}")


def settings(dbg, qmp, res):
    # scale=2 for gdi.exe alone: its window at twice the 1x size it opened
    # at above (240x150 asked; the 3.1 frame is drawn doubled too).
    sh(dbg, f"write {GDI_CONF} scale=2")
    win = dbg.spawn("/bin/w16 /usr/share/w16/gdi.exe", GDI_TITLE)
    res.check("scale=2 in a program's own settings doubles its window",
              win is not None and (win["w"], win["h"]) == (480, 300),
              f"got {win and (win['w'], win['h'])}, want (480, 300)")
    dbg.close_window(GDI_TITLE)
    # 1.5x: the window is exactly 1.5 times the size, and the METHOD is
    # what spreads a pixel: across the magenta square's left edge (client
    # x 120, 1x window x 124, so 186 at 1.5x) Pixels leaves only magenta
    # and white, and Smooth blends them.
    strips = {}
    for method in ("pixels", "smooth"):
        sh(dbg, f"write {GDI_CONF} scale=1.5")
        sh(dbg, f"append {GDI_CONF} method={method}")
        win = dbg.spawn("/bin/w16 /usr/share/w16/gdi.exe", GDI_TITLE)
        if not win:
            res.check(f"scale=1.5 method={method} opens gdi.exe", False, "no window")
            continue
        if method == "pixels":
            res.check("scale=1.5 makes the window exactly 1.5 times its size",
                      (win["w"], win["h"]) == (360, 225), f"got {(win['w'], win['h'])}, want (360, 225)")
        time.sleep(1.5)                          # the timer's square, as above
        im = shot(qmp, f"{TMP}/w16_scale_{method}.png")
        y = win["y"] + (24 + 54) * 3 // 2
        strips[method] = {im.getpixel((win["x"] + x, y)) for x in range(180, 196)}
        dbg.close_window(GDI_TITLE)
    pure = {MAGENTA, WHITE}
    res.check("Pixels spreads a pixel hard: only magenta and white across the edge",
              strips.get("pixels") is not None and strips["pixels"] <= pure and MAGENTA in strips["pixels"],
              f"colours {strips.get('pixels')}")
    res.check("Smooth blends them across the edge",
              strips.get("smooth") is not None and bool(strips["smooth"] - pure),
              f"colours {strips.get('smooth')}")
    sh(dbg, f"rm {GDI_CONF}")
    # frame=desktop for hello.exe: toywm draws a frame (the content sits
    # inside the window), and the client is hello's 400x200 less the 3.1
    # frame it was sized for (2*4 by 2*4 + 19).
    sh(dbg, f"write {HELLO_CONF} frame=desktop")
    win = dbg.spawn("/bin/w16 /usr/share/w16/hello.exe", HELLO_TITLE)
    c = win and win["content"]
    res.check("frame=desktop gives toywm's frame, the client the size the program asked for",
              bool(win) and c["y"] > win["y"] and (c["w"], c["h"]) == (400 - 8, 200 - 27),
              f"window {win and (win['x'], win['y'], win['w'], win['h'])} content {c}")
    dbg.close_window(HELLO_TITLE)
    sh(dbg, f"rm {HELLO_CONF}")


# A look of scanlines alone, in ucrt.h's keys: FLAT, because a curve resamples the rows and the
# line under a row drifts between the two screen lines across the client -- nothing to average.
CASCADE = ("Subtle", "Soft CRT", "Classic CRT", "Curved")   # the presets the control menu lists after Off
SCANLINES = ("effect=on", "crt_scanlines=high", "crt_glow=off", "crt_vignette=off",
             "crt_curve=off", "crt_mask=off")


def screen_effect(dbg, qmp, res):
    """The CRT effect over a program's client area (w16.c's draw_effect): gdi.exe at 2x, drawn
    plain and then with strong scanlines alone. The caption is the control -- the same pixels both times --
    and in the client a scanline closes each 3.1 row, so at 2x the second screen line of every
    row is darker than its first; plain, the two are the same. Then the control menu's Screen
    effect cascade, by keys: Alt+Space, E opens it beside the menu, O is Off -- saved to the
    program's own file by hlpbroker, as the sandboxed w16 may not write it -- and the window is
    plain again."""
    def timer_square(win):
        # The square its timer draws after three ticks (client 100-107, 50-57 in gdi.asm, so 1x window 104-111, 74-81):
        # pure green plain, green-ish under the effect. The last thing gdi.exe draws.
        def seen():
            im = shot(qmp, f"{TMP}/w16_fx_wait.png")
            r, g, b = im.getpixel((win["x"] + 2 * 107, win["y"] + 2 * 77))
            return im if g > 140 and r < 100 and b < 100 else None
        return poll(seen, 8, step=0.5)

    def caption(im, win):
        # The whole caption band, every row: a scanline darkens only some of them.
        return [im.getpixel((win["x"] + x, win["y"] + y)) for y in range(2, 2 * 19)
                for x in range(30, win["w"] - 60, 3)]

    def line_contrast(im, win):
        # Mean luminance of each row's first screen line minus its second, over the middle of
        # the client.
        x0, x1 = win["x"] + win["w"] // 4, win["x"] + 3 * win["w"] // 4
        y0 = win["y"] + 2 * (4 + 19) + 20
        y1 = win["y"] + win["h"] - 40
        first = second = n = 0
        for y in range(y0 - (y0 - win["y"]) % 2, y1 - 1, 2):
            for x in range(x0, x1, 4):
                first += sum(im.getpixel((x, y)))
                second += sum(im.getpixel((x, y + 1)))
                n += 1
        return (first - second) / (3 * n) if n else 0

    # No warp_cursor to park the pointer: a warped real pointer outlives this check, and the
    # next one's injected click then releases where it is (launcher()'s calls button went red).
    sh(dbg, f"write {GDI_CONF} scale=2")
    win = dbg.spawn("/bin/w16 /usr/share/w16/gdi.exe", GDI_TITLE)
    plain = win and timer_square(win)
    if not plain:
        res.check("screen effect: gdi.exe opens at 2x and draws its square", False, f"window {win}")
        dbg.close_window(GDI_TITLE)
        sh(dbg, f"rm {GDI_CONF}")
        return
    dbg.close_window(GDI_TITLE)
    for line in SCANLINES:
        sh(dbg, f"append {GDI_CONF} {line}")
    win = dbg.spawn("/bin/w16 /usr/share/w16/gdi.exe", GDI_TITLE)
    fx = win and timer_square(win)
    if not fx:
        res.check("screen effect: gdi.exe opens with scanlines on", False, f"window {win}")
        dbg.close_window(GDI_TITLE)
        sh(dbg, f"rm {GDI_CONF}")
        return
    res.check("screen effect: the 3.1 caption is drawn as without it", caption(fx, win) == caption(plain, win),
              "caption pixels differ")
    cp, cf = line_contrast(plain, win), line_contrast(fx, win)
    res.check("screen effect: a scanline per 3.1 row -- each row's second line darker, plain not",
              abs(cp) < 1 and cf > 8, f"first-minus-second line: plain {cp:.1f}, scanlines {cf:.1f}")
    # The cascade.
    dbg.key("0x20", mods="alt")
    dbg.settle()
    dbg.key("e")
    opened = poll(lambda: len([w for w in dbg.windows() if w["popup"]]) == 2, 3)
    res.check("Alt+Space, E opens the Screen effect cascade beside the control menu", opened,
              f"popups {len([w for w in dbg.windows() if w['popup']])}")
    # The pointer over its last row lights that row AT ONCE: only the cascade's lit row changes,
    # and w16 once redrew for the top menu's alone, so the light trailed the pointer.
    pops = sorted((w for w in dbg.windows() if w["popup"]), key=lambda w: w["x"])
    if len(pops) == 2:
        c = pops[1]
        n = 1 + len(CASCADE)                     # Off, then the presets
        row = (c["h"] // 2 - 3) // n             # 1x: a border row, the rows, the border, a shadow
        mid = lambda k: c["y"] + 2 * (1 + k * row) + row        # row k's middle, at 2x
        dbg.move(c["x"] + c["w"] // 2, mid(n - 1))
        dbg.settle()
        im = shot(qmp, f"{TMP}/w16_fx_cascade.png")
        lit = [im.getpixel((c["x"] + 8, mid(k))) == NAVY for k in range(n)]   # menu16.c's lit row, at VGA
        res.check("the pointer over the cascade's last row lights it, and only it, at once",
                  lit == [False] * (n - 1) + [True], f"lit rows {lit}")
    # Esc, Esc: the menus close and the window is drawn again with its client unchanged -- the
    # kept result, not the passes run again (w16.c's g_fx_out). It must still be the effect.
    dbg.key("0x1b")
    dbg.key("0x1b")
    dbg.settle()
    kept = line_contrast(shot(qmp, f"{TMP}/w16_fx_kept.png"), win)
    res.check("with the menus closed, the kept effect is drawn: the scanlines are still there",
              kept > 8, f"first-minus-second line {kept:.1f}")
    dbg.key("0x20", mods="alt")
    dbg.settle()
    dbg.key("e")
    poll(lambda: len([w for w in dbg.windows() if w["popup"]]) == 2, 3)
    dbg.key("o")
    saved = poll(lambda: "effect=off" in sh(dbg, f"cat {GDI_CONF}"), 5)
    res.check("O chooses Off, saved to the program's own settings (by hlpbroker)", saved,
              sh(dbg, f"cat {GDI_CONF}").strip().replace("\n", " "))
    again = poll(lambda: abs(line_contrast(shot(qmp, f"{TMP}/w16_fx_off.png"), win)) < 1, 5)
    res.check("...and the window is drawn plain at once", bool(again), "scanlines still there")
    # The look is its own (no preset is scanlines alone), so after Off the cascade offers Custom,
    # and T turns that look back on -- Off is not a one-way trip.
    dbg.key("0x20", mods="alt")
    dbg.settle()
    dbg.key("e")
    poll(lambda: len([w for w in dbg.windows() if w["popup"]]) == 2, 3)
    dbg.key("t")
    on = poll(lambda: "effect=on" in sh(dbg, f"cat {GDI_CONF}"), 5)
    conf = sh(dbg, f"cat {GDI_CONF}")
    res.check("after Off, the cascade's Custom (T) turns the program's own look back on, unchanged",
              bool(on) and "crt_scanlines=high" in conf and "crt_glow=off" in conf,
              conf.strip().replace("\n", " "))
    dbg.close_window(GDI_TITLE)
    sh(dbg, f"rm {GDI_CONF}")


def launcher(dbg, res):
    win = dbg.spawn("/bin/wm/apps/retrolauncher", "Retro Launcher")
    res.check("Retro Launcher opens", win is not None, "no window")
    if not win:
        return
    time.sleep(3)                                 # three programs, checked a few a tick
    # The list is by name now: narrow it to the Hello program (a window of its own), as a person would.
    search = dbg.widgets("Retro Launcher").get("search")
    if search:
        dbg.click(search["screen"]["x"] + 40, search["screen"]["y"] + 10)
        for ch in "hello":
            dbg.send(f"gui key {ch}")
            dbg.settle(0.1)
    grid = dbg.widgets("Retro Launcher").get("programs")
    res.check("its program grid is there", grid is not None, "no 'programs' widget")
    if grid:
        g = grid["screen"]
        before = {w["title"] for w in dbg.windows()}
        x, y = g["x"] + 40, g["y"] + 30
        dbg.click(x, y, settle=False)
        dbg.click(x, y)
        end = time.time() + 10
        new = set()
        while time.time() < end and not any("(Win16)" in t for t in new):
            new = {w["title"] for w in dbg.windows()} - before - {"Retro Launcher"}
            time.sleep(0.3)
        res.check("a double click on a program's tile runs it", any("(Win16)" in t for t in new),
                  f"new windows {new}")
        for t in new:
            dbg.close_window(t)
        # The selected program's "missing calls" button opens its window.
        # Polled: the launcher republishes its widgets when it redraws on
        # getting the focus back from the program just closed.
        btn, end = None, time.time() + 5
        while not btn and time.time() < end:
            btn = dbg.widgets("Retro Launcher").get("calls")
            time.sleep(0.3)
        if btn:
            dbg.click(btn["screen"]["x"] + 10, btn["screen"]["y"] + 8)
        end = time.time() + 10
        cw = None
        while time.time() < end and not cw:
            cw = next((w["title"] for w in dbg.windows() if w["title"].endswith(" - calls")), None)
            time.sleep(0.3)
        res.check("the details panel's button opens the program's calls window", cw is not None,
                  f"button {btn and btn['screen']}, windows {[w['title'] for w in dbg.windows()]}")
        if cw:
            dbg.close_window(cw)
    dbg.close_window("Retro Launcher")
    dbg.send("gui spawn /bin/wm/apps/retrolauncher /usr/share/w16/hello.exe")
    end = time.time() + 10
    while time.time() < end and not dbg.window(HELLO_TITLE):
        time.sleep(0.3)
    res.check("`retrolauncher FILE` runs the program, with no launcher window",
              dbg.window(HELLO_TITLE) is not None and dbg.window("Retro Launcher") is None,
              f"windows {[w['title'] for w in dbg.windows()]}")
    dbg.close_window(HELLO_TITLE)
    last = sh(dbg, f"cat {LAST.format('hello')}")
    res.check("closing it records the run as ended, before the window goes", " ended" in last,
              f"the file: {last!r}")


def capture_cursor(dbg, qmp, res):
    """A scroll bar's drag holds the capture, and under a capture the
    pointer keeps the shape it had -- an arrow from the bar, even over
    the edit's text, where it was an I-beam (Notepad, 2026-10-20)."""
    win = dbg.spawn("/bin/w16 /usr/share/w16/hello.exe", HELLO_TITLE)
    res.check("hello.exe opens, with its scrolling edit", win is not None, "no window")
    if not win:
        return
    ARROW, IBEAM = 0, 4                     # wm_internal.h's WM_CURSOR_NORMAL, WM_CURSOR_TEXT
    ox, oy = win["x"] + FRAME, win["y"] + FRAME + CAPTION
    bar_x, thumb_y = ox + 16 + 200 - 9, oy + 40 + 1 + 17 + 8   # the edit's right edge; under its up arrow
    text = (ox + 60, oy + 70)
    dbg.warp_cursor(qmp, *text)
    dbg.settle()
    res.check("over the edit's text the pointer is the I-beam", dbg.cursor_shape() == IBEAM,
              f"shape {dbg.cursor_shape()}")
    # The wheel, which 3.1 never had: a notch down scrolls the edit under the pointer (WM_VSCROLL),
    # a notch up puts back exactly what was there. The pointer stays put, so its sprite is in all three.
    box = (win["x"], win["y"], win["x"] + win["w"], win["y"] + win["h"])
    before = shot(qmp, f"{TMP}/w16_wheel0.png").crop(box)
    dbg.wheel(-1)
    dbg.settle(0.5)
    down = shot(qmp, f"{TMP}/w16_wheel1.png").crop(box)
    dbg.wheel(1)
    dbg.settle(0.5)
    up = shot(qmp, f"{TMP}/w16_wheel2.png").crop(box)
    res.check("a wheel notch scrolls the edit under the pointer, and one back restores it",
              down.tobytes() != before.tobytes() and up.tobytes() == before.tobytes(),
              f"changed {down.tobytes() != before.tobytes()}, restored {up.tobytes() == before.tobytes()}")
    dbg.warp_cursor(qmp, bar_x, thumb_y)
    dbg.settle()
    res.check("over its scroll bar, the arrow", dbg.cursor_shape() == ARROW, f"shape {dbg.cursor_shape()}")
    qmp.mouse_down()
    dbg.settle()
    for i in range(1, 5):
        dbg.warp_cursor(qmp, bar_x + (text[0] - bar_x) * i // 4, thumb_y + (text[1] - thumb_y) * i // 4)
    dbg.settle()
    held = dbg.cursor_shape()
    qmp.mouse_up()
    dbg.settle()
    res.check("dragging the thumb onto the text keeps the arrow", held == ARROW, f"shape {held}")
    dbg.warp_cursor(qmp, text[0] + 10, text[1])
    dbg.settle()
    res.check("...and once let go, the text's I-beam again", dbg.cursor_shape() == IBEAM,
              f"shape {dbg.cursor_shape()}")
    dbg.close_window(HELLO_TITLE)


WIN16_CONF = "/home/user/.config/win16.conf"


def layout_lines(dbg, prefix, ok, timeout=6.0):
    """The app's layout log lines until `ok` says they are enough."""
    acc, end = [], time.time() + timeout
    while time.time() < end:
        acc += dbg.logs(prefix + ":", clear=True)
        if ok(acc):
            break
        time.sleep(0.2)
    return acc


def layout_int(lines, name):
    got = None
    for ln in lines:
        m = re.search(r": layout " + re.escape(name) + r" (-?\d+)$", ln)
        if m:
            got = int(m.group(1))
    return got


def drives_and_folders(dbg, res):
    """Drive D: reaches its folder; the folder list has no cap; a folder's
    right-click Move down is saved in order."""
    # hello.exe writes D:\HELLO.TXT: with D: mapped, the file lands there.
    sh(dbg, "mkdir /home/user/w16d")
    sh(dbg, f"write {WIN16_CONF} drive_d=/home/user/w16d")
    if dbg.spawn("/bin/w16 /usr/share/w16/hello.exe", HELLO_TITLE):
        dbg.close_window(HELLO_TITLE)
    listing = sh(dbg, "ls /home/user/w16d")
    res.check("drive D: is its folder: hello.exe's D:\\HELLO.TXT lands in /home/user/w16d",
              "hello.txt" in listing.lower(), f"ls: {listing!r}")
    # Nine folders, past the eight there used to be room for.
    sh(dbg, f"write {WIN16_CONF} folders=9")
    sh(dbg, f"append {WIN16_CONF} folder1=/usr/share/w16")
    sh(dbg, f"append {WIN16_CONF} folder2=/home/user/Win16")
    for i in range(3, 10):
        sh(dbg, f"mkdir /home/user/w16f{i}")
        sh(dbg, f"append {WIN16_CONF} folder{i}=/home/user/w16f{i}")
    dbg.logs("retrolauncher:", clear=True)
    win = dbg.spawn("/bin/wm/apps/retrolauncher", "Retro Launcher")
    res.check("Retro Launcher opens on the nine folders", win is not None, "no window")
    if not win:
        return
    lines = layout_lines(dbg, "retrolauncher", lambda a: layout_int(a, "folders.rows") is not None)
    rows = layout_int(lines, "folders.rows")
    # Windows 3.x's heading and All row, the nine folders (none holds a DOS program), MS-DOS's heading and All row.
    res.check("all nine folders are listed: thirteen sidebar rows with the two sections", rows == 13, f"rows {rows}")
    row_h = layout_int(lines, "folders.row_h") or 0
    side = dbg.widgets("Retro Launcher").get("folders")
    if not side or not row_h:
        res.check("the sidebar reports where it is", False, f"{side} row_h {row_h}")
    else:
        # Right-click Samples (row 2, under the Windows 3.x heading and All), then Move down (the menu's
        # sixth row: Change, Rename, Category, a line, Move up, Move down).
        sc = side["screen"]
        dbg.logs("retrolauncher:", clear=True)
        dbg.rclick(sc["x"] + 40, sc["y"] + row_h * 2 + row_h // 2)
        lines = layout_lines(dbg, "retrolauncher", lambda a: any("ctxmenu.item 0 5 " in ln for ln in a))
        item = None
        for ln in lines:
            m = re.search(r"ctxmenu\.item 0 5 (-?\d+) (-?\d+) (\d+) (\d+)$", ln)
            if m:
                item = tuple(int(v) for v in m.groups())
        res.check("a right-click on a folder opens its menu", item is not None, f"{len(lines)} layout lines")
        if item:
            c = dbg.window("Retro Launcher")["content"]
            dbg.click(c["x"] + item[0] + item[2] // 2, c["y"] + item[1] + item[3] // 2)
            dbg.settle()
            conf = sh(dbg, f"cat {WIN16_CONF}")
            res.check("Move down is saved: /home/user/Win16 first, then the samples",
                      "folder1=/home/user/Win16" in conf and "folder2=/usr/share/w16" in conf, f"the file: {conf!r}")
    dbg.close_window("Retro Launcher")
    sh(dbg, f"rm {WIN16_CONF}")


LAUNCHER_BIN = "/bin/wm/apps/retrolauncher"


def wait_title(dbg, title, t=10.0):
    end = time.time() + t
    while time.time() < end:
        if dbg.window(title):
            return True
        time.sleep(0.3)
    return False


def from_file_manager(dbg, qmp, res):
    """What the File Manager's Open does with an .exe (`retrolauncher FILE`), the
    rows it shows about one (`--details`), and its right-click actions."""
    sh(dbg, "write /home/user/notwin.exe MZ this is not a Windows program")
    out = sh(dbg, f"{LAUNCHER_BIN} --details /usr/share/w16/fault.exe")
    res.check("--details: fault.exe runs partly, one call missing", "Runs\tPartly: 1 call missing" in out, repr(out))
    out = sh(dbg, f"{LAUNCHER_BIN} --details /home/user/notwin.exe")
    res.check("--details: an MZ file that is not Windows 3.x is named for what it is",
              "Program\ta DOS program" in out and "Runs\tNo" in out, repr(out))
    # Opened from elsewhere, by the default: ask only when it may not work.
    dbg.send(f"gui spawn {LAUNCHER_BIN} /usr/share/w16/hello.exe")
    res.check("hello.exe, which w16 has every call of, runs at once", wait_title(dbg, HELLO_TITLE),
              f"windows {[w['title'] for w in dbg.windows()]}")
    dbg.close_window(HELLO_TITLE)
    dbg.send(f"gui spawn {LAUNCHER_BIN} /usr/share/w16/fault.exe")
    res.check("fault.exe, which lacks a call, gets the run card first", wait_title(dbg, "Run fault.exe?"),
              f"windows {[w['title'] for w in dbg.windows()]}")
    dbg.close_window("Run fault.exe?")
    dbg.send(f"gui spawn {LAUNCHER_BIN} /home/user/notwin.exe")
    res.check("an MZ file DOS cannot load gets the card that says it cannot run here",
              wait_title(dbg, "notwin.exe cannot run here"),
              f"windows {[w['title'] for w in dbg.windows()]}")
    dbg.close_window("notwin.exe cannot run here")
    sh(dbg, f"write {WIN16_CONF} from_files=ask")
    dbg.send(f"gui spawn {LAUNCHER_BIN} /usr/share/w16/hello.exe")
    res.check("from_files=ask: even hello.exe gets the card", wait_title(dbg, "Run hello.exe?"),
              f"windows {[w['title'] for w in dbg.windows()]}")
    dbg.close_window("Run hello.exe?")
    sh(dbg, f"rm {WIN16_CONF}")
    # The File Manager's right-click menu on an .exe: the launcher's own
    # actions under Open (its desktop entry's [Desktop Action]s).
    if not dbg.write_lines(fm.FILES_CONF, ["panes=1", "tree=0", "left_view=details", "details_pane=0"]):
        res.check("the File Manager's settings are written", False, sh(dbg, f"cat {fm.FILES_CONF}"))
        return
    win = dbg.spawn(f"{fm.SPAWN_PATH} /usr/share/w16", fm.TITLE)
    res.check("the File Manager opens on the samples", win is not None, "no window")
    if not win:
        return
    lay = fm.wait_layout(dbg, win, lambda l: l.rowy.get(0) is not None and l.rowh)
    if not lay:
        res.check("the File Manager reports its rows", False, "no row geometry")
        dbg.close_window(fm.TITLE)
        return
    px, py, pw, _ = lay.pane[0]
    for ch in "fault.exe":
        dbg.key("0x2e" if ch == "." else ch)
    fm.wait_layout(dbg, win, lambda l: l.selected == "fault.exe")
    # Its row from the listing, never a fixed one: a new sample sorting before it moves it down.
    listed = fm.listing(dbg, "/usr/share/w16")
    folders = sum(1 for n in listed if n.endswith("/"))   # they lead; there is no ".."
    names = sorted(n for n in listed if not n.endswith("/"))
    row = folders + names.index("fault.exe") if "fault.exe" in names else 1
    mark = fm.ctx_mark(dbg)
    fm.sure_rclick(dbg, qmp, lay.ox + px + pw // 2, lay.oy + lay.rowy[0] + lay.rowh * row + lay.rowh // 2)
    rows = fm.ctx_rows(dbg, mark) or []
    res.check("its right-click menu has Show its calls and Show in Retro Launcher under Open",
              "Show its calls" in rows and "Show in Retro Launcher" in rows
              and rows.index("Show its calls") == rows.index("Open") + 1, f"rows {rows}")
    if "Show its calls" in rows:
        fm.ctx_pick(dbg, qmp, win, rows, "Show its calls")
        res.check("...and Show its calls opens its calls window", wait_title(dbg, "Fault test - calls"),
                  f"windows {[w['title'] for w in dbg.windows()]}")
        # ANY calls window, not just fault.exe's: a right-click that hit another row opened
        # that program's, and one left open shifts every later window check.
        for w in dbg.windows():
            if w["title"].endswith(" - calls"):
                dbg.close_window(w["title"])
    dbg.close_window(fm.TITLE)
    sh(dbg, f"rm {fm.FILES_CONF}")


def layout_rect(lines, name):
    got = None
    for ln in lines:
        m = re.search(r": layout " + re.escape(name) + r" (-?\d+) (-?\d+) (\d+) (\d+)$", ln)
        if m:
            got = tuple(int(v) for v in m.groups())
    return got


def panel_and_options(dbg, qmp, res):
    """The details panel scrolls above a pinned footer, and the Options
    window resizes, its Drives list growing with it and a card under it."""
    dbg.send(f"gui spawn {LAUNCHER_BIN} --show /usr/share/w16/fault.exe")
    res.check("--show opens Retro Launcher", wait_title(dbg, "Retro Launcher"),
              f"windows {[w['title'] for w in dbg.windows()]}")
    dbg.send("gui resize 1000 380")
    dbg.settle()
    # POLLED ON THE ASSERTION, not read once after a second: the launcher
    # reports no widgets at all until its window thread has laid out the
    # resized window, and at start-up that thread is walking the drives --
    # `widgets []` 17 runs in 46 under the parallel suite.
    dbg.wait_widget("Retro Launcher", "run", 60)   # the WM decides when the map has it
    short = lambda w: w if "run" in w and "drive-c" not in w else None
    w = poll(lambda: short(dbg.widgets("Retro Launcher")), 10) or dbg.widgets("Retro Launcher")
    res.check("a short window: fault.exe's Run is in the footer, its Drive C: row scrolled out of view",
              "run" in w and "drive-c" not in w, f"widgets {sorted(w)}")
    det = w.get("details")
    if det:
        dbg.warp_cursor(qmp, *dbg.widget_center("details", "Retro Launcher"))
        dbg.wheel(-10)
        above = lambda w: (w if w.get("drive-c") and w.get("run") and
                           w["drive-c"]["y"] + w["drive-c"]["h"] <= w["run"]["y"] else None)
        w = poll(lambda: above(dbg.widgets("Retro Launcher")), 5) or dbg.widgets("Retro Launcher")
        dc, run = w.get("drive-c"), w.get("run")
        res.check("the wheel over the panel scrolls Drive C: into view, above the pinned Run",
                  dc is not None and run is not None and dc["y"] + dc["h"] <= run["y"],
                  f"drive-c {dc} run {run}")
    else:
        res.check("the panel reports its scrolling area", False, f"widgets {sorted(w)}")
    # Options, from its toolbar button (the toolbar's tenth slot, after the view buttons), once
    # a resize has made the window wide enough for all of it and repaint.
    dbg.logs("retrolauncher:", clear=True)
    dbg.send("gui resize 1200 380")
    lines = layout_lines(dbg, "retrolauncher", lambda a: layout_rect(a, "toolbar.button 9") is not None)
    b = layout_rect(lines, "toolbar.button 9")
    win = dbg.window("Retro Launcher")
    if not b or not win:
        res.check("the toolbar reports its Options button", False, f"{b} {win}")
        dbg.close_window("Retro Launcher")
        return
    c = win["content"]
    dbg.click(c["x"] + b[0] + b[2] // 2, c["y"] + b[1] + b[3] // 2)
    res.check("Options... opens the Options window", wait_title(dbg, "Retro Launcher Options"),
              f"windows {[x['title'] for x in dbg.windows()]}")
    before = dbg.window("Retro Launcher Options")
    if before:
        dbg.send(f"gui resize {before['content']['w'] + 120} {before['content']['h'] + 80}")
        time.sleep(1.5)
        after = dbg.window("Retro Launcher Options")
        res.check("the Options window takes a bigger size",
                  after and after["content"]["w"] == before["content"]["w"] + 120,
                  f"before {before['content']} after {after and after['content']}")
        dbg.send("gui resize 200 150")
        time.sleep(1.5)
        small = dbg.window("Retro Launcher Options")
        res.check("...and a smaller one, its page scrolling, but not as small as 200x150",
                  small and small["content"]["h"] < before["content"]["h"]
                  and small["content"]["w"] > 200 and small["content"]["h"] > 150,
                  f"opened {before['content']} asked 200x150, got {small and small['content']}")
        dbg.close_window("Retro Launcher Options")
    dbg.close_window("Retro Launcher")


def sound_page(dbg, res):
    """Options > Sound: a row per event (Windows 3.11's seven, with no
    WIN.INI on drive C:), each Play cell playing SaunaOS's sound for it --
    and none once the Sounds choice is Off, before OK."""
    def opt(key):
        for line in reversed(dbg.logs(f"retrolauncher options: layout {key} ", clear=False)):
            try:
                return [int(v) for v in line.split(f"layout {key} ", 1)[1].split()[:4]]
            except ValueError:
                return None
        return None

    dbg.logs("retrolauncher", clear=True)
    dbg.send(f"gui spawn {LAUNCHER_BIN} --show /usr/share/w16/hello.exe")
    if not wait_title(dbg, "Retro Launcher"):
        res.check("Retro Launcher opens for the Sound page", False, "")
        return
    dbg.send("gui resize 1200 600")
    lines = layout_lines(dbg, "retrolauncher", lambda a: layout_rect(a, "toolbar.button 9") is not None)
    b = layout_rect(lines, "toolbar.button 9")
    win = dbg.window("Retro Launcher")
    if not b or not win:
        res.check("the toolbar reports its Options button", False, f"{b} {win}")
        dbg.close_window("Retro Launcher")
        return
    dbg.click(win["content"]["x"] + b[0] + b[2] // 2, win["content"]["y"] + b[1] + b[3] // 2)
    end = time.time() + 8
    while time.time() < end and not opt("pages"):
        time.sleep(0.3)
    ow = dbg.window("Retro Launcher Options")
    pg, rh = opt("pages"), opt("pages.row_h")
    if not ow or not pg or not rh:
        res.check("Options opens, its pages reported", False, f"{ow} {pg} {rh}")
        dbg.close_window("Retro Launcher")
        return
    oc = ow["content"]
    dbg.click(oc["x"] + pg[0] + 30, oc["y"] + pg[1] + 3 * rh[0] + rh[0] // 2)   # Sound: General, Display, Screen effect, Sound
    dbg.settle(0.6)
    shown, play, rowh, head = opt("sound-table.shown"), opt("sound-table.col 4"), opt("sound-table.row_h"), \
        opt("sound-table.header_h")
    res.check("Options > Sound lists Windows 3.11's seven events (drive C: has no WIN.INI)",
              bool(shown) and shown[0] == 7, f"shown {shown}")
    if not (play and rowh and head):
        res.check("the sound table reports its Play column", False, f"{play} {rowh} {head}")
    else:
        y = oc["y"] + play[1] + head[0] + rowh[0] // 2
        dbg.logs("retrolauncher:", clear=True)
        dbg.click(oc["x"] + play[0] + play[2] // 3, y)
        dbg.settle(0.4)
        got = [ln for ln in dbg.logs("retrolauncher:", clear=True) if ": play " in ln]
        res.check("the first row's Play plays SaunaOS's chime for the Default Beep",
                  any(ln.endswith("play 0 /usr/share/sounds/chime.wav") for ln in got), f"{got}")
        off = opt("sounds.slot 2")
        if off:
            dbg.click(oc["x"] + off[0] + off[2] // 2, oc["y"] + off[1] + off[3] // 2)
            dbg.settle(0.4)
            dbg.click(oc["x"] + play[0] + play[2] // 3, y)
            dbg.settle(0.4)
            got = [ln for ln in dbg.logs("retrolauncher:", clear=True) if ": play " in ln]
            res.check("with Sounds Off chosen (not yet OK), Play plays nothing", not got, f"{got}")
        else:
            res.check("the Sounds choice reports its slots", False, "")
    dbg.close_window("Retro Launcher Options")
    dbg.close_window("Retro Launcher")


DLG_TITLE = "Dialog test (Win16)"
DLG_INI = "/home/user/Win16/WINDOWS/DIALOG.INI"


def wait_titles(dbg, pred, t=8.0):
    end = time.time() + t
    while time.time() < end:
        titles = [w["title"] for w in dbg.windows()]
        if pred(titles):
            return titles
        time.sleep(0.3)
    return [w["title"] for w in dbg.windows()]


def key_repeat(dbg, qmp, res):
    """A held key repeats on WIN.INI's KeyboardDelay and KeyboardSpeed, not SaunaOS's: with a second's
    delay and two a second (3 and 0), a physical 1 held 1.75 s is typed at 0, 1.0 and 1.5 s -- Value=111 --
    where QEMU's own PS/2 typematic, which w16 must drop, would type a dozen. A key held through QMP,
    since only a physical press is ever repeated (input16.c)."""
    sh(dbg, "write /home/user/Win16/WINDOWS/WIN.INI [windows]")
    sh(dbg, "append /home/user/Win16/WINDOWS/WIN.INI KeyboardDelay=3")
    sh(dbg, "append /home/user/Win16/WINDOWS/WIN.INI KeyboardSpeed=0")
    dbg.send("gui key 0xF789")                    # F2: the Number dialog, 42 selected
    titles = wait_titles(dbg, lambda t: "Number" in t)
    if "Number" not in titles:
        res.check("the Number dialog opens again for the repeat check", False, f"windows {titles}")
        return
    qmp.key_down("1")
    time.sleep(1.75)
    qmp.key_up("1")
    dbg.settle(0.5)
    dbg.send("gui key 0x0a")
    value, end = None, time.time() + 6
    while value != "111" and time.time() < end:
        m = re.search(r"^Value=(\d+)", sh(dbg, f"cat {DLG_INI}"), re.M)
        value = m.group(1) if m else None
        time.sleep(0.3)
    res.check("a held key repeats on WIN.INI's KeyboardDelay and KeyboardSpeed: Value=111", value == "111",
              f"Value={value}")
    wait_titles(dbg, lambda t: "Number" not in t)
    sh(dbg, "rm /home/user/Win16/WINDOWS/WIN.INI")


def dialog_control_menu(dbg, res, title):
    """A dialog's control-menu box (3.11's Move and Close): a press opens the menu, a press outside
    shuts it, and a double click on the box closes the dialog, as Cancel."""
    win = dbg.window(title)
    if not win:
        res.check("the dialog's control-menu box can be found", False, f"no window {title!r}")
        return
    box = (win["x"] + 12, win["y"] + 10)          # inside the box at the caption's left, at 1x or 2x
    dbg.click(*box)
    popups = [w for w in dbg.windows() if w.get("popup")]
    res.check("a press on a dialog's control-menu box opens its menu", len(popups) == 1,
              f"popups {len(popups)}")
    dbg.click(win["x"] + win["w"] - 20, win["y"] + win["h"] - 10)
    dbg.send(f"gui click {box[0]} {box[1]}")
    dbg.send(f"gui click {box[0]} {box[1]}")
    titles = wait_titles(dbg, lambda t: title not in t)
    res.check("...and a double click on the box closes the dialog", title not in titles, f"windows {titles}")


def ini_has(dbg, line, t=6.0):
    end = time.time() + t
    while time.time() < end:
        if line in sh(dbg, f"cat {DLG_INI}"):
            return True
        time.sleep(0.3)
    return False


def owner_drawn_list(dbg, qmp, res, title):
    """The Number dialog's owner-drawn list (LBS_OWNERDRAWFIXED): dialog.exe measures its rows 20 tall and
    fills them dark grey, the selected (middle) one black -- read down the list's middle as bands."""
    win = title and dbg.window(title)
    if not win:
        res.check("the owner-drawn list can be read", False, f"no window {title!r}")
        return
    im = shot(qmp, f"{TMP}/w16_ownerdraw.png")
    c = win["content"]
    dark = (0x40, 0x40, 0x40)
    # The list's top row: the first with a long run of the fill (anti-aliased text has the odd pixel).
    at = None
    for y in range(c["y"], c["y"] + c["h"]):
        xs = [x for x in range(c["x"], c["x"] + c["w"]) if im.getpixel((x, y)) == dark]
        if len(xs) >= 40:
            at = (xs[0], y)
            break
    if not at:
        res.check("the owner-drawn list's rows are drawn (WM_DRAWITEM)", False, "no dark grey in the dialog")
        return
    x = at[0] + 20
    bands, y = [], at[1]
    while y < c["y"] + c["h"] and len(bands) < 3:
        px, n = im.getpixel((x, y)), 0
        while y < c["y"] + c["h"] and im.getpixel((x, y)) == px:
            n, y = n + 1, y + 1
        bands.append((px, n))
    want = [(dark, 20), ((0, 0, 0), 20), (dark, 20)]
    res.check("an owner-drawn list's rows are the program's: measured 20 tall, the selected one drawn black",
              bands == want, f"bands {bands}")


def caption_line_ends(dbg, qmp, res, title):
    """3.11's dialog caption: the black line under its bar stops inside
    the white edge on each side, so white shows at both ends."""
    win = title and dbg.window(title)
    if not win:
        res.check("the dialog's caption can be measured", False, f"no window {title!r}")
        return
    c = win["content"]
    im = shot(qmp, f"{TMP}/w16_dlg_caption.png")
    # The white edge: the first white pixel in from the left, a few rows down.
    y_mid = c["y"] + 8
    edge = next((x for x in range(c["x"], c["x"] + 12) if im.getpixel((x, y_mid)) == WHITE), None)
    line = None
    right = c["x"] + c["w"] - 1 - (edge - c["x"]) if edge is not None else None
    # The line, found at the RIGHT end: the left one is the control-menu box's.
    if edge is not None:
        line = next((y for y in range(c["y"] + 1, c["y"] + 40) if im.getpixel((right - 1, y)) == BLACK
                     and im.getpixel((right - 1, y - 1)) == NAVY), None)
    ok = line is not None and im.getpixel((edge, line)) == WHITE and im.getpixel((right, line)) == WHITE \
        and im.getpixel((edge + 1, line)) == BLACK and im.getpixel((right - 1, line)) == BLACK
    res.check("the caption's black line stops short of its white edges, white at both ends (3.11's)",
              ok, f"edge x {edge}, line y {line}, ends {line and im.getpixel((edge, line))}/"
                  f"{line and im.getpixel((right, line))}")


def dialogs(dbg, qmp, res):
    sh(dbg, f"rm {DLG_INI}")
    # DlgDirList's folder: two .TXT files and one that does not match, and a folder.
    sh(dbg, "mkdir /home/user/Win16")
    sh(dbg, "mkdir /home/user/Win16/W16DIR")
    sh(dbg, "mkdir /home/user/Win16/W16DIR/SUB")
    for name in ("B.TXT", "A.TXT", "C.DAT"):
        sh(dbg, f"write /home/user/Win16/W16DIR/{name} x")
    win = dbg.spawn("/bin/w16 /usr/share/w16/dialog.exe", DLG_TITLE)
    res.check("dialog.exe opens its window", win is not None, "no window")
    if not win:
        return
    res.check("a second GetDC while one is held is another DC, the first keeps its pen: NestedDC=1",
              ini_has(dbg, "NestedDC=1"), sh(dbg, f"cat {DLG_INI}"))
    dbg.send("gui key f alt")
    titles = wait_titles(dbg, lambda t: "Popup" in t)
    res.check("Alt+F opens the File menu from the bar", "Popup" in titles, f"windows {titles}")
    dbg.send("gui key c")
    res.check("File > Checked unticks itself (CheckMenuItem): Checked=0", ini_has(dbg, "Checked=0"),
              sh(dbg, f"cat {DLG_INI}"))
    dbg.send("gui key 0xF789")                    # F2
    titles = wait_titles(dbg, lambda t: "Number" in t)
    res.check("F2, an accelerator, opens the dialog", "Number" in titles, f"windows {titles}")
    ini = sh(dbg, f"cat {DLG_INI}")
    got = dict(re.findall(r"(\w+)=(.*)", ini))
    rows = [got.get(f"Dir{i}", "").strip() for i in range(5)]
    res.check("DlgDirList: the .TXT files, then [..] and the folder, sorted; the drives after them",
              got.get("DirOK", "").strip() == "1" and rows == ["a.txt", "b.txt", "[..]", "[sub]", "[-c-]"], rows)
    res.check("...the static shows the folder it made current, in lower case: c:\\w16dir",
              got.get("DirPath", "").strip() == "c:\\w16dir", got.get("DirPath"))
    res.check("DlgDirSelect of [sub] answers sub\\ and TRUE", (got.get("DirSel", "").strip(),
              got.get("DirIsDir", "").strip()) == ("sub\\", "1"), (got.get("DirSel"), got.get("DirIsDir")))
    caption_line_ends(dbg, qmp, res, next((t for t in titles if "Number" in t), None))
    owner_drawn_list(dbg, qmp, res, next((t for t in titles if "Number" in t), None))
    for ch in "57":
        dbg.send(f"gui key {ch}")
        dbg.settle(0.1)
    dbg.send("gui key 0x0a")
    res.check("what is typed over 42 is what GetDlgItemInt reads on OK: Value=57", ini_has(dbg, "Value=57"),
              sh(dbg, f"cat {DLG_INI}"))
    titles = wait_titles(dbg, lambda t: "Number" not in t)
    res.check("EndDialog closes it", "Number" not in titles, f"windows {titles}")
    key_repeat(dbg, qmp, res)
    dbg.send("gui key 0xF789")                    # F2: the Number dialog once more, for its control menu
    titles = wait_titles(dbg, lambda t: "Number" in t)
    dialog_control_menu(dbg, res, next((t for t in titles if "Number" in t), "Number"))
    win = dbg.window(DLG_TITLE)
    dbg.rclick(win["x"] + win["w"] // 2, win["y"] + win["h"] - 20)
    titles = wait_titles(dbg, lambda t: t.count(DLG_TITLE) == 2)
    res.check("a right click's MessageBox opens, captioned as the program asked", titles.count(DLG_TITLE) == 2,
              f"windows {titles}")
    dbg.send("gui key n")
    res.check("its No answers by mnemonic: Box=7 (IDNO)", ini_has(dbg, "Box=7"), sh(dbg, f"cat {DLG_INI}"))
    # Control Panel's Mouse swaps the buttons in WIN.INI: a LEFT click is then the program's right one.
    sh(dbg, "write /home/user/Win16/WINDOWS/WIN.INI [windows]")
    sh(dbg, "append /home/user/Win16/WINDOWS/WIN.INI SwapMouseButtons=1")
    try:
        dbg.click(win["x"] + win["w"] // 2, win["y"] + win["h"] - 20)
        titles = wait_titles(dbg, lambda t: t.count(DLG_TITLE) == 2)
        res.check("with WIN.INI's SwapMouseButtons=1 a left click is the program's right one: the box opens",
                  titles.count(DLG_TITLE) == 2, f"windows {titles}")
        if titles.count(DLG_TITLE) == 2:
            dbg.send("gui key n")
            wait_titles(dbg, lambda t: t.count(DLG_TITLE) == 1)
    finally:
        sh(dbg, "rm /home/user/Win16/WINDOWS/WIN.INI")
    always_on_top(dbg, res)
    dbg.send("gui key h alt")
    wait_titles(dbg, lambda t: "Popup" in t)
    dbg.send("gui key a")
    titles = wait_titles(dbg, lambda t: "About Dialog test" in t)
    res.check("Help > About is ShellAbout's box", "About Dialog test" in titles, f"windows {titles}")
    dbg.send("gui key 0x0a")
    titles = wait_titles(dbg, lambda t: "About Dialog test" not in t)
    res.check("...and Enter closes it", "About Dialog test" not in titles, f"windows {titles}")
    dbg.close_window(DLG_TITLE)
    # THE POINTER LANDS ON THE ROW UNDER IT, down to the last one: File >
    # Exit clicked by place, from the popup's own rectangle (the last row
    # ends 2 px above the 2 px shadow). Rows hit-tested in the DESKTOP's
    # font height drifted further each row (2026-10-19, on the ASUS); the
    # desktop font is made larger than w16's for this, or the two match
    # and a drift cannot show, then put back.
    was = (sh(dbg, "config get display.scale").strip().split() or ["auto"])[-1]
    sh(dbg, "config set display.scale 175")
    try:
        drift_check(dbg, res)
    finally:
        sh(dbg, f"config set display.scale {was}")


def always_on_top(dbg, res):
    """The program's own control-menu item (GetSystemMenu + AppendMenu), chosen by its mnemonic, is
    WM_SYSCOMMAND to it; its SetWindowPos(HWND_TOPMOST) is toywm's Always on Top, and NOTOPMOST
    takes it off again -- Clock's menu item."""
    for want in (1, 0):
        win = dbg.window(DLG_TITLE)
        dbg.click(win["x"] + 10, win["y"] + 10)     # the control-menu box, drawn by w16 itself
        dbg.settle(0.5)
        dbg.send("gui key t")
        ok = ini_has(dbg, f"Top={want}")
        end = time.time() + 3
        while (above := (dbg.window(DLG_TITLE) or {}).get("above")) is not bool(want) and time.time() < end:
            time.sleep(0.3)
        res.check(f"the control menu's own Always on Top item reaches the program: Top={want}", ok,
                  sh(dbg, f"cat {DLG_INI}"))
        res.check(f"...and its SetWindowPos({'HWND_TOPMOST' if want else 'HWND_NOTOPMOST'}) "
                  f"{'pins' if want else 'unpins'} the window in toywm", above is bool(want), f"above {above!r}")


# 3.11's VGA driver's dither of (200,100,50), MEASURED on the reference (Paintbrush's Edit Colors swatch):
# by the program's screen y % 8 (rows) and x % 8. A dark grey, B olive, C red, D yellow, as VGA showed them.
DITHER_200_100_50 = ["CDADCDAD", "CACBCACB", "ADACADAC", "CACACACA", "CDADCCAD", "CACBCACB", "ADACADAC", "CACACACA"]
DITHER_COLOURS = {"A": (135, 136, 143), "B": (168, 168, 87), "C": (255, 0, 0), "D": (255, 255, 0)}


def colours16(dbg, qmp, res, tmp):
    """colors=16 for gdi.exe: its (200,100,50) brush is 3.11's VGA dither, pixel for pixel, laid on the
    program's screen (the client at FRAME, FRAME + CAPTION); its pure colours stay solid."""
    sh(dbg, f"write {GDI_CONF} colors=16")
    win = dbg.spawn("/bin/w16 /usr/share/w16/gdi.exe", GDI_TITLE)
    res.check("gdi.exe opens with colors=16", win is not None, "no window")
    if win:
        dbg.settle(0.5)
        im = shot(qmp, f"{tmp}/w16_dither.png")
        ox, oy = win["x"] + FRAME, win["y"] + FRAME + CAPTION
        bad = [(x, y, im.getpixel((ox + x, oy + y)))
               for y in range(62, 70) for x in range(100, 116)
               if im.getpixel((ox + x, oy + y)) != DITHER_COLOURS[DITHER_200_100_50[(y + FRAME + CAPTION) % 8][(x + FRAME) % 8]]]
        res.check("the (200,100,50) brush is 3.11's VGA dither, every pixel where the reference has it",
                  not bad, f"{len(bad)} of 128 differ, first {bad[:4]}")
        px = lambda x, y: im.getpixel((ox + x, oy + y))
        res.check("...and a colour the VGA has stays solid: the red line, the blue rectangle",
                  px(16, 50) == RED and px(79, 50) == RED and px(30, 64) == BLUE,
                  f"line {px(16, 50)}/{px(79, 50)} fill {px(30, 64)}")
        dbg.close_window(GDI_TITLE)
    sh(dbg, f"rm {GDI_CONF}")


def jit_picture(dbg, qmp, res, tmp):
    """gdi.exe's picture with its 16-bit code TRANSLATED (the JIT, every block at its first arrival:
    `--jit-threshold 1`) is the interpreter's (`--no-jit`), pixel for pixel, timer square and all --
    and the first run did run translated code (its `--stats` file says what share)."""
    stats = "/home/user/Win16/jitstats"
    sh(dbg, f"rm {stats}")                          # a file an earlier run left must not answer for this one
    crops = {}
    for how, flags in (("jit", f"--jit-threshold 1 --stats {stats}"), ("no-jit", "--no-jit")):
        win = dbg.spawn(f"/bin/w16 {flags} /usr/share/w16/gdi.exe", GDI_TITLE)
        res.check(f"gdi.exe opens ({how})", win is not None, "no window")
        if not win:
            return
        ox, oy = win["x"] + FRAME, win["y"] + FRAME + CAPTION

        def drawn():
            im = shot(qmp, f"{tmp}/w16_jit_{how}.png")
            return im if im.getpixel((ox + 103, oy + 53)) == GREEN else None
        im = poll(drawn, 8, step=0.3)
        res.check(f"gdi.exe drew its last thing, the timer's square ({how})", im is not None, "not green")
        if not im:
            dbg.close_window(GDI_TITLE)
            return
        crops[how] = im.crop((ox, oy, win["x"] + win["w"] - FRAME, win["y"] + win["h"] - FRAME)).tobytes()
        dbg.close_window(GDI_TITLE)
    res.check("gdi.exe's picture through the JIT is the interpreter's, pixel for pixel",
              crops["jit"] == crops["no-jit"], "the pictures differ")
    text = sh(dbg, f"cat {stats}")
    m = re.search(r"([0-9.]+)% of instructions run translated", text)
    res.check("...and its 16-bit code ran translated", m is not None and float(m.group(1)) > 0,
              text.strip().splitlines()[-1] if text.strip() else "no stats")
    sh(dbg, f"rm {stats}")


def popup_window(dbg, qmp, res, tmp):
    """A second top-level window: popup.exe's WS_POPUP the size of the screen it is told of (640 x 480)
    covers SaunaOS's whole screen, the 640 x 480 centred on black, its origin where its green corner says;
    a click in it is the program's, which destroys it, and the main window stays -- View Picture's shape."""
    win = dbg.spawn("/bin/w16 /usr/share/w16/popup.exe", POPUP_TITLE)
    res.check("popup.exe opens its main window", win is not None, "no window")
    if not win:
        return
    im = shot(qmp, f"{tmp}/w16_popup.png")
    sw, sh = im.size
    full = None
    end = time.time() + 6
    while time.time() < end and not full:
        full = next((w for w in dbg.windows() if w["w"] == sw and w["h"] == sh and w.get("client_pid")), None)
        if not full:
            time.sleep(0.3)
    res.check("a popup the size of the reported screen covers SaunaOS's whole screen", full is not None,
              f"{[(w['title'], w['w'], w['h']) for w in dbg.windows()]}")
    if not full:
        return
    dbg.settle(0.5)
    im = shot(qmp, f"{tmp}/w16_popup.png")
    ox, oy = (sw - 640) // 2, (sh - 480) // 2
    px = im.getpixel
    res.check("...its 640 x 480 centred on black: the green corner at the centred origin, red beyond it",
              px((ox + 5, oy + 5)) == GREEN and px((ox + 30, oy + 5)) == RED and px((sw // 2, sh // 2)) == RED
              and px((ox + 639, oy + 479)) == RED,
              f"origin {px((ox + 5, oy + 5))} beside {px((ox + 30, oy + 5))} middle {px((sw // 2, sh // 2))} "
              f"far corner {px((ox + 639, oy + 479))}")
    res.check("...and black round it, nothing of the desktop showing",
              px((ox - 3, oy + 5)) == BLACK and px((ox + 5, oy - 3)) == BLACK and px((3, 3)) == BLACK
              and px((sw - 3, sh - 3)) == BLACK,
              f"left {px((ox - 3, oy + 5))} above {px((ox + 5, oy - 3))} corners {px((3, 3))}/{px((sw - 3, sh - 3))}")
    dbg.click(sw // 2, sh // 2)
    gone = False
    end = time.time() + 6
    while time.time() < end and not gone:
        gone = not any(w["w"] == sw and w["h"] == sh and w.get("client_pid") for w in dbg.windows())
        if not gone:
            time.sleep(0.3)
    res.check("a click is the program's: it destroys the popup, and the main window stays",
              gone and dbg.window(POPUP_TITLE) is not None, f"{[(w['title'], w['w'], w['h']) for w in dbg.windows()]}")
    dbg.close_window(POPUP_TITLE)


def fullscreen(dbg, qmp, res, tmp):
    """fullscr.exe: a captionless main window shown SW_SHOWMAXIMIZED takes 3.1's whole screen, and
    SaunaOS shows it fullscreen at the largest quarter-step scale that keeps 4:3, centred on black."""
    sh(dbg, f"rm {FULLSCR_INI}")
    win = dbg.spawn("/bin/w16 /usr/share/w16/fullscr.exe", FULLSCR_TITLE)
    res.check("fullscr.exe opens its main window", win is not None, "no window")
    if not win:
        return
    im = shot(qmp, f"{tmp}/w16_fullscr.png")
    sw, shh = im.size
    poll(lambda: (lambda w: w and w["w"] == sw and w["h"] == shh)(dbg.window(FULLSCR_TITLE)), 6)
    win = dbg.window(FULLSCR_TITLE)
    res.check("a captionless window shown maximized covers SaunaOS's whole screen",
              win is not None and win["w"] == sw and win["h"] == shh, f"{win and (win['w'], win['h'])} on {sw}x{shh}")
    dbg.settle(0.5)
    im = shot(qmp, f"{tmp}/w16_fullscr.png")
    q = min(sw * 4 // 640, shh * 4 // 480)
    ox, oy = (sw - (640 * q + 2) // 4) // 2, (shh - (480 * q + 2) // 4) // 2
    at = lambda x, y: (ox + x * q // 4, oy + y * q // 4)       # the picture's (x, y) on the screen
    px = im.getpixel
    res.check(f"...its 640 x 480 at {q / 4}x, centred: green at its (20,20), yellow at (620,460), blue between",
              px(at(20, 20)) == GREEN and px(at(620, 460)) == YELLOW and px(at(320, 240)) == BLUE,
              f"q {q} origin ({ox},{oy}): {px(at(20, 20))} {px(at(620, 460))} {px(at(320, 240))}")
    res.check("...and black round it",
              (ox < 3 or px((ox - 3, shh // 2)) == BLACK) and (oy < 3 or px((sw // 2, oy - 3)) == BLACK)
              and (ox < 3 or px((sw - 3, shh // 2)) == BLACK),
              f"left {px((max(ox - 3, 0), shh // 2))} top {px((sw // 2, max(oy - 3, 0)))} right {px((sw - 3, shh // 2))}")
    res.check("LoadCursor of a cursor the module lacks is NULL, as 3.1 answered",
              poll(lambda: "Cursor=0" in sh(dbg, f"cat {FULLSCR_INI}"), 4), sh(dbg, f"cat {FULLSCR_INI}")[-200:])
    x, y = at(300, 200)
    dbg.warp_cursor(qmp, x, y)
    NONE = 13                               # wm_internal.h's WM_CURSOR_NONE
    res.check("over it no pointer: it answers WM_SETCURSOR with SetCursor(NULL), its class arrow unused",
              poll(lambda: dbg.cursor_shape() == NONE, 4), f"shape {dbg.cursor_shape()}")
    qmp.click()
    poll(lambda: "ClickY" in sh(dbg, f"cat {FULLSCR_INI}"), 6)
    ini = sh(dbg, f"cat {FULLSCR_INI}")
    cx = re.search(r"ClickX=(\d+)", ini)
    cy = re.search(r"ClickY=(\d+)", ini)
    res.check("a click lands at its point in the picture (300,200), to a scaled pixel",
              cx and cy and abs(int(cx.group(1)) - 300) <= 1 and abs(int(cy.group(1)) - 200) <= 1, ini[-200:])
    want = at(500, 100)
    res.check("...and SetCursorPos(500, 100) puts the pointer on the picture's (500,100), its fit and place counted",
              poll(lambda: (lambda c: abs(c[0] - want[0]) <= 2 and abs(c[1] - want[1]) <= 2)(dbg.cursor()), 4),
              f"pointer {dbg.cursor()}, want {want}")
    poll(lambda: dbg.window("Colours") is not None, 6)
    dlg = dbg.window("Colours")
    res.check("its dialog opens", dlg is not None, f"{[w['title'] for w in dbg.windows()]}")
    if dlg:
        dbg.settle(0.5)
        im = shot(qmp, f"{tmp}/w16_fullscr_dlg.png")
        c = dlg["content"]
        grey = im.getpixel((c["x"] + c["w"] * 17 // 20, c["y"] + c["h"] * 3 // 4))   # right of OK, below the static
        reds = sum(1 for xx in range(c["x"], c["x"] + c["w"]) for yy in range(c["y"], c["y"] + c["h"] // 2)
                   if im.getpixel((xx, yy)) == RED)
        res.check("...grey: DefDlgProc erases with the CTLCOLOR_DLG brush its procedure answers",
                  grey == (192, 199, 200), f"{grey}")             # LTGRAY_BRUSH: VGA's light grey, as 3.11 shows it
        res.check("...its static's text red, the colour WM_CTLCOLOR set on the DC", reds > 20, f"{reds} red pixels")
        res.check("...placed over the picture, not from the screen's corner",
                  dlg["x"] >= ox and dlg["y"] >= oy and dlg["x"] + dlg["w"] <= sw - ox + 1, f"{dlg['x']},{dlg['y']} {dlg['w']} wide, picture from {ox},{oy}")
        dbg.key("0x0a")                     # `gui key` takes a character or a code, never a name
        poll(lambda: dbg.window("Colours") is None, 4)
    dbg.key("x")
    if not poll(lambda: dbg.window(FULLSCR_TITLE) is None, 4):
        dbg.close_window(FULLSCR_TITLE)


def peek_idle(dbg, res):
    """peek.exe: PeekMessage's millisecond on an empty queue goes to a tight poll only -- 200 peeks
    each after ~12K instructions of work cost no more than the work (Sierra's SCI peeks once a
    frame), and 200 back to back still take 150 ms or more (an idle poll spares the core)."""
    out = sh(dbg, "w16 /usr/share/w16/peek.exe")
    m = re.search(r"w16: exit (\d+)", out)              # w16 names a non-zero exit code
    code = int(m.group(1)) if m else 0
    res.check("an empty PeekMessage after the program's own work costs it no millisecond", code & 1,
              f"exit {code}: {out[-160:]}")
    res.check("...and back to back, a tight poll still gives up its millisecond", code & 2,
              f"exit {code}")


def groups(dbg, res):
    """`w16 --groups` (grp16.c): with a Program Manager on drive C: -- any file named PROGMAN.EXE will
    do -- each of Retro Launcher's folders becomes a group file, RL1.GRP for the first (the samples),
    listed once in PROGMAN.INI's [Groups] and first in its Order; run again, nothing is listed twice."""
    for f in ("PROGMAN.INI", "RL1.GRP", "RL2.GRP", "PROGMAN.EXE"):
        sh(dbg, f"rm /home/user/Win16/WINDOWS/{f}")
    out = sh(dbg, "w16 --groups")
    res.check("without Program Manager on drive C: no group is made", "no Program Manager" in out, out[-200:])
    sh(dbg, "mkdir /home/user/Win16/WINDOWS")
    sh(dbg, "write /home/user/Win16/WINDOWS/PROGMAN.EXE stand-in")
    out = sh(dbg, "w16 --groups")
    m = re.search(r"group .+ C:\\WINDOWS\\RL1\.GRP (\d+)", out)
    res.check("--groups makes the first folder's group, RL1.GRP, with the samples in it", m is not None and int(m.group(1)) > 5,
              out[-300:])
    ini = sh(dbg, "cat /home/user/Win16/WINDOWS/PROGMAN.INI")
    first = ini.count("=C:\\WINDOWS\\RL1.GRP")
    sh(dbg, "w16 --groups")
    ini2 = sh(dbg, "cat /home/user/Win16/WINDOWS/PROGMAN.INI")
    res.check("PROGMAN.INI lists it once, and once still after a second run",
              first == 1 and ini2.count("=C:\\WINDOWS\\RL1.GRP") == 1 and "Order=" in ini2, ini2[-300:])
    for f in ("PROGMAN.INI", "RL1.GRP", "RL2.GRP", "PROGMAN.EXE"):
        sh(dbg, f"rm /home/user/Win16/WINDOWS/{f}")


MDI_TITLE = "MDI test"


def mdi(dbg, qmp, res, tmp):
    """The Multiple Document Interface (mdi.exe, mdi16.c): two documents made by WM_MDICREATE, the
    second cascaded a caption and a frame down and active (its caption navy, the first's white), its
    vertical scroll bar inside its frame and under its caption;
    Ctrl+F6 (TranslateMDISysAccel) makes the first active; Window > Maximize maximizes it, the frame's
    title becoming "MDI test - [One]" and its bar gaining the document's control-menu box at the left
    and Restore at the right; Window > Restore takes all three away."""
    win = dbg.spawn("/bin/w16 /usr/share/w16/mdi.exe", MDI_TITLE)
    res.check("mdi.exe opens its frame", win is not None, "no window")
    if not win:
        return
    dbg.settle(0.5)
    x0, y0 = win["x"], win["y"]
    top = 4 + 19 + 19                            # the client: under the frame, the caption and the bar
    one = (x0 + 4 + 4 + 70, y0 + top + 4 + 4)    # a pixel of each caption's ground, clear of its title
    two = (x0 + 4 + 22 + 4 + 70, y0 + top + 22 + 4 + 4)

    def captions():
        im = shot(qmp, f"{tmp}/w16_mdi.png")
        return im.getpixel(one), im.getpixel(two), im

    a, b, im = captions()
    res.check("the last document made is the active one: Two's caption navy, One's white",
              b == NAVY and a == WHITE, f"One {a}, Two {b}")
    # Two's scroll bar inside its 4-pixel frame and under its caption, as 3.1 drew it: its left line
    # 17 + 4 - 1 in from Two's right edge, not 17 (over the frame, its arrow over Maximize).
    rect = re.search(r"Two=([0-9A-F]{16})", sh(dbg, "cat /home/user/Win16/WINDOWS/MDITEST.INI") or "")
    if rect:
        l, t, r, b = (int(rect.group(1)[i:i + 4], 16) for i in range(0, 16, 4))
        mid = y0 + (t + b) // 2
        inner, outer, under = im.getpixel((x0 + r - 20, mid)), im.getpixel((x0 + r - 17, mid)), \
            im.getpixel((x0 + r - 12, y0 + t + 4 + 19 + 3))
        res.check("a document's scroll bar lies inside its frame: its left line 20 in from the edge, not 17",
                  inner == BLACK and outer != BLACK, f"at -20 {inner}, at -17 {outer}, rect {l},{t},{r},{b}")
        res.check("...and starts under the caption: its up arrow's face just below it", under == FACE,
                  f"{under}")
    else:
        res.check("mdi.exe wrote Two's window rectangle", False, "no Two= in MDITEST.INI")
    ini = sh(dbg, "cat /home/user/Win16/WINDOWS/MDITEST.INI") or ""
    calc, client = re.search(r"Calc=(\w+)", ini), re.search(r"Client=(\w+)", ini)
    res.check("WM_NCCALCSIZE shrinks a window's rectangle to its client area, as GetClientRect has it",
              calc and client and calc.group(1) == client.group(1) and client.group(1).startswith("00000000"),
              ini[-200:])
    dbg.send("gui key 0xf79c ctrl")              # Ctrl+F6
    dbg.send("gui key 0xf79c up ctrl")
    dbg.settle(0.5)
    a, b, _ = captions()
    res.check("Ctrl+F6 goes to the next document: One's caption navy, on top of Two's", a == NAVY, f"One {a}, Two {b}")
    dbg.key("w", mods="alt")
    dbg.key("m")
    dbg.settle(0.5)
    title = wait_title(dbg, MDI_TITLE + " - [One]", 6.0)
    _, _, im = captions()
    bar = y0 + 4 + 19 + 9
    left, right, mid = im.getpixel((x0 + 4 + 2, bar)), im.getpixel((x0 + win["w"] - 4 - 9, bar)), im.getpixel((x0 + 300, bar))
    res.check("Maximize: the frame's title takes the document's, \"MDI test - [One]\"", title,
              f"{[w['title'] for w in dbg.windows()]}")
    res.check("...and its bar the document's control-menu box at the left and Restore at the right",
              left == FACE and right == FACE and mid == WHITE, f"left {left} right {right} between {mid}")
    dbg.key("w", mods="alt")
    dbg.key("r")
    dbg.settle(0.5)
    back = wait_title(dbg, MDI_TITLE, 6.0)
    _, _, im = captions()
    left, right = im.getpixel((x0 + 4 + 2, bar)), im.getpixel((x0 + win["w"] - 4 - 9, bar))
    res.check("Restore: the title is the frame's own again and the bar's ends are white",
              back and left == WHITE and right == WHITE, f"title back {back}, left {left} right {right}")
    # One's caption held and moved: the outline, every second pixel inverted, is drawn over the
    # documents -- the MDI client clips its children, which the outline must not be (3.1's
    # DefWindowProc drew it so). Inside the two documents, the held frame differs from the one before
    # the press (boxes round the pointer left out); behind them, it would not.
    rects = dict((k, [int(v[i:i + 4], 16) for i in range(0, 16, 4)])
                 for k, v in re.findall(r"(One|Two)=([0-9A-F]{16})", sh(dbg, "cat /home/user/Win16/WINDOWS/MDITEST.INI") or ""))
    cap = (x0 + 4 + 60, y0 + top + 4 + 9)
    dbg.warp_cursor(qmp, *cap)
    dbg.settle(0.5)
    before = shot(qmp, f"{tmp}/w16_mdi_before_move.png")
    qmp.mouse_down()
    dbg.settle()
    for i in range(1, 7):
        dbg.warp_cursor(qmp, cap[0] + 40 * i // 6, cap[1] + 30 * i // 6)
    dbg.settle(0.5)
    held = shot(qmp, f"{tmp}/w16_mdi_outline.png")
    px, py = cap[0] + 40, cap[1] + 30
    qmp.mouse_up()
    dbg.settle(0.5)
    changed = 0
    for l, t, r, b in rects.values():
        for y in range(y0 + t, y0 + b):
            for x in range(x0 + l, x0 + r):
                if any(abs(x - qx) < 40 and abs(y - qy) < 40 for qx, qy in ((px, py), cap)):
                    continue                     # the pointer, where it was and where it is
                if before.getpixel((x, y)) != held.getpixel((x, y)):
                    changed += 1
    res.check("a document's move outline is drawn over the documents, not behind them",
              len(rects) == 2 and changed >= 40, f"{changed} pixels changed inside the documents, rects {rects}")
    # Let go, One is where the pointer took it, exactly: the move measured from the press on its caption
    # (a frame press is where the pointer is, not the last client point). Then sized by its foot, only
    # the foot moves, by the drag -- an edge, not the corner an unset hit code made of it.
    if "One" in rects:
        l, t, r, b = rects["One"]
        l, t, r, b = l + 40, t + 30, r + 40, b + 30
        im = shot(qmp, f"{tmp}/w16_mdi_moved.png")
        mid = y0 + (t + b) // 2
        res.check("a document let go after a move is where the pointer took it, 40 right and 30 down",
                  im.getpixel((x0 + l, mid)) == BLACK and im.getpixel((x0 + r - 1, mid)) == BLACK and
                  im.getpixel((x0 + (l + r) // 2, y0 + t)) == BLACK,
                  f"left {im.getpixel((x0 + l, mid))} right {im.getpixel((x0 + r - 1, mid))} "
                  f"top {im.getpixel((x0 + (l + r) // 2, y0 + t))}")
        foot = (x0 + (l + r) // 2, y0 + b - 2)
        dbg.drag_real(qmp, foot[0], foot[1], foot[0], foot[1] - 20, steps=6)   # up: below it is the frame's edge
        dbg.settle(0.5)
        im = shot(qmp, f"{tmp}/w16_mdi_sized.png")
        mid = y0 + (t + b - 20) // 2
        at = lambda x, y: im.getpixel((x0 + x, y0 + y))
        res.check("sized by its foot, only the foot moves, 20 up: the sides and top stay",   # sampled off the pointer
                  at(l + 30, b - 21) == BLACK and at(l + 30, b - 1) != BLACK and
                  im.getpixel((x0 + r - 1, mid)) == BLACK and im.getpixel((x0 + l, mid)) == BLACK and
                  at((l + r) // 2, t) == BLACK,
                  f"new foot {at(l + 30, b - 21)} old foot {at(l + 30, b - 1)} right "
                  f"{im.getpixel((x0 + r - 1, mid))} left {im.getpixel((x0 + l, mid))} top {at((l + r) // 2, t)}")
    # Run Hello: WinExec starts a second w16 through the compositor (WIN_REQ_LAUNCH), a window of its own.
    dbg.close_window(HELLO_TITLE)
    dbg.settle()
    fs0 = dbg.json("gui frameio").get("fs_calls", -1)   # the io watch: every take of a volume's lock
    dbg.key("w", mods="alt")
    dbg.key("h")
    res.check("WinExec starts hello.exe as a second w16, its window its own", wait_title(dbg, HELLO_TITLE, 10.0),
              f"{[w['title'] for w in dbg.windows()]}")
    # The file's check and the spawn ran on the WM's spawn thread, the answer on a later frame.
    fs1 = dbg.json("gui frameio").get("fs_calls", -1)
    res.check("...with no filesystem call on the WM's thread for it", fs0 >= 0 and fs1 == fs0,
              f"{fs0} -> {fs1} -- `gui frameio trace on` and dmesg name them")
    dbg.close_window(HELLO_TITLE)
    dbg.close_window(MDI_TITLE)


FULLWIN_TITLE = "Full windows test"
FULLWIN_INI = "/home/user/Win16/WINDOWS/FULLWIN.INI"


def fullwin(dbg, qmp, res, tmp):
    """A second top-level window and the screen under it, as the Windows Tutorial's Windows Basics
    uses them (fullwin.exe; each place is in its header): FrameRgn 1 by 1 and 2 by 2; icon colours as
    the VGA showed them, and a group's 16-colour picture over its 8-colour one; the second window
    painted and copied off the screen with no wait between; maximized, hidden and SW_SHOWNORMALed back
    to its rect; a journal hook's last click before what it posts as it unhooks; and no SaunaOS shadow
    round the second window, as 3.1 drew none."""
    sh(dbg, "mkdir /home/user/Win16")
    sh(dbg, "mkdir /home/user/Win16/WINDOWS")
    sh(dbg, f"rm {FULLWIN_INI}")
    win = dbg.spawn("/bin/w16 /usr/share/w16/fullwin.exe", FULLWIN_TITLE)
    res.check("fullwin.exe opens its main window", win is not None, "no window")
    if not win:
        return
    ox, oy = win["x"] + FRAME, win["y"] + FRAME + CAPTION
    ini = poll(lambda: (lambda t: t if "UpFirst=" in t else "")(sh(dbg, f"cat {FULLWIN_INI}")), 10) or ""
    dbg.settle(0.5)
    im = shot(qmp, f"{tmp}/w16_fullwin.png")
    px = lambda x, y: im.getpixel((ox + x, oy + y))
    res.check("FrameRgn 1 by 1 frames the region one pixel wide, 2 by 2 two",
              px(250, 100) == BLACK and px(251, 101) == WHITE and px(301, 101) == BLACK and px(302, 102) == WHITE,
              f"1x1 edge {px(250, 100)} inside {px(251, 101)}; 2x2 {px(301, 101)} inside {px(302, 102)}")
    res.check("an icon's dark magenta and dark grey are VGA's, not grey both, and its clear part clear",
              px(254, 164) == (168, 87, 168) and px(270, 164) == (135, 136, 143) and px(254, 185) == WHITE,
              f"magenta {px(254, 164)} grey {px(270, 164)} clear {px(254, 185)}")
    res.check("a group's 16-colour picture is drawn, not the 8-colour one ahead of it",
              px(304, 164) == (87, 168, 168), f"got {px(304, 164)}")
    res.check("the screen copied straight after the second window painted shows its new square",
              px(253, 13) == GREEN, f"got {px(253, 13)}")
    res.check("maximized, hidden and SW_SHOWNORMALed, the second window has its own rect back",
              "Restored=1" in ini, ini[-200:])
    res.check("a journal's last click comes before what its hook posts as it unhooks", "UpFirst=1" in ini, ini[-200:])
    second = dbg.window("Second")
    res.check("the second window is open", second is not None, f"{[w['title'] for w in dbg.windows()]}")
    if second:
        beside = im.getpixel((second["x"] + second["w"] + 3, second["y"] + 30))
        res.check("...and casts no shadow on the main window, as 3.1 drew none", beside == WHITE, f"beside it {beside}")
    res.check("hiding a window takes the focus off its button", "HiddenFocus=1" in ini, ini[-200:])
    res.check("a byte-aligned window's own MoveWindow goes where it asked, as 3.11's did", "AsAsked=1" in ini,
              ini[-200:])
    corner, edge, ground = px(50, 208), px(51, 208), px(46, 208)   # the grey bar's button, its top-left
    res.check("a push button's cut corners are DefWindowProc's white, not its grey parent's",
              ground == FACE and edge == BLACK and corner == WHITE,
              f"the parent's ground {ground}, the edge {edge}, the corner {corner}")
    if second:
        fullwin_screen_dc(dbg, qmp, res, tmp, second)
    dbg.close_window(FULLWIN_TITLE)


def fullwin_screen_dc(dbg, qmp, res, tmp, second):
    """fullwin.exe's drawing on the screen DC over its second window (screen16.c): a black bar over the
    window's caption and client and on past its foot onto the main window, a strip inverted twice back to
    what it was, and the bar gone from the client once the window repaints; then a drag from that window
    let go over the main window, which hears the release (input16.c's top_under())."""
    ini = poll(lambda: (lambda t: t if "ScreenDrawn=" in t else "")(sh(dbg, f"cat {FULLWIN_INI}")), 10) or ""
    res.check("fullwin.exe drew on the screen", "ScreenDrawn=1" in ini, ini[-200:])
    dbg.settle(0.5)
    im = shot(qmp, f"{tmp}/w16_fullwin_screen.png")
    sx, sy, sh_ = second["x"], second["y"], second["h"]
    px = lambda x, y: im.getpixel((sx + x, sy + y))
    res.check("the screen DC's bar shows over the second window's caption and client",
              px(110, 6) == BLACK and px(110, 50) == BLACK, f"caption {px(110, 6)}, client {px(110, 50)}")
    below = [px(99, sh_ + 10), px(100, sh_ + 10), px(129, sh_ + 10), px(130, sh_ + 10), px(110, 119), px(110, 120)]
    res.check("...and goes on onto the main window below it, in screen coordinates: x 100-129, to y 119",
              below == [WHITE, BLACK, BLACK, WHITE, BLACK, WHITE], f"{below}")
    res.check("...and stops at its edges", px(98, 50) == WHITE and px(132, 50) == WHITE,
              f"left {px(98, 50)}, right {px(132, 50)}")
    res.check("a strip inverted twice on the screen is as it was", px(30, 45) == WHITE and px(45, 45) == WHITE,
              f"{px(30, 45)} {px(45, 45)}")
    dbg.click(sx + 10, sy + 80)
    ini = poll(lambda: (lambda t: t if "Repainted=" in t else "")(sh(dbg, f"cat {FULLWIN_INI}")), 10) or ""
    res.check("a click on the second window repaints it", "Repainted=1" in ini, ini[-200:])
    dbg.settle(0.5)
    im = shot(qmp, f"{tmp}/w16_fullwin_repainted.png")
    res.check("repainted, its client shows no bar, as 3.1's repaint drew over it",
              px(110, 50) == WHITE and im.getpixel((sx + 110, sy + sh_ + 10)) == BLACK,
              f"client {im.getpixel((sx + 110, sy + 50))}, below it {im.getpixel((sx + 110, sy + sh_ + 10))}")
    dbg.drag_real(qmp, sx + 10, sy + 80, sx + 150, sy + sh_ + 30, steps=6)
    ini = poll(lambda: (lambda t: t if "UpOnMain=" in t else "")(sh(dbg, f"cat {FULLWIN_INI}")), 6) or ""
    res.check("a drag from the second window let go over the main window is the main window's WM_LBUTTONUP",
              "UpOnMain=1" in ini, ini[-200:])
    ini = poll(lambda: (lambda t: t if "Grown=" in t else "")(sh(dbg, f"cat {FULLWIN_INI}")), 6) or ""
    dbg.settle(0.5)
    im = shot(qmp, f"{tmp}/w16_fullwin_grown.png")
    second = dbg.window("Second") or second
    sq, strip = im.getpixel((second["x"] + 4 + 8, second["y"] + 4 + 19 + 8)), \
        im.getpixel((second["x"] + 40, second["y"] + second["h"] - 4 - 6))
    res.check("made taller, a window with no CS_VREDRAW repaints only the strip it uncovered: its square "
              "stays green", "Grown=1" in ini and sq == GREEN and strip == WHITE, f"square {sq}, strip {strip}, {ini[-80:]}")
    ini = poll(lambda: (lambda t: t if "Focus=" in t else "")(sh(dbg, f"cat {FULLWIN_INI}")), 6) or ""
    dbg.settle(0.5)
    im = shot(qmp, f"{tmp}/w16_fullwin_focus.png")
    main = dbg.window(FULLWIN_TITLE)
    fx, fy = main["x"] + FRAME, main["y"] + FRAME + CAPTION
    dots = [im.getpixel((fx + x, fy + y)) for x, y in ((341, 250), (342, 250), (341, 251))]
    res.check("DrawFocusRect's dots lie on the screen's checkerboard, not off the rectangle's corner",
              "Focus=1" in ini and dots == [WHITE, BLACK, BLACK], f"{dots}")


MENUKEYS_TITLE = "Menu keys test"
MENUKEYS_INI = "/home/user/Win16/WINDOWS/MENUKEYS.INI"


def menukeys(dbg, qmp, res, tmp):
    """Menus from the keyboard (menukeys.exe, each step in its header): a journal's played keys open
    and choose from the second window's menu, as the Windows Tutorial opens Write's File menu; then real
    keys -- QMP's, so Alt alone is a physical key as on a keyboard -- on the main window's bar."""
    sh(dbg, "mkdir /home/user/Win16")
    sh(dbg, "mkdir /home/user/Win16/WINDOWS")
    sh(dbg, f"rm {MENUKEYS_INI}")
    win = dbg.spawn("/bin/w16 /usr/share/w16/menukeys.exe", MENUKEYS_TITLE)
    res.check("menukeys.exe opens its main window", win is not None, "no window")
    if not win:
        return
    read = lambda key: poll(lambda: (lambda t: t if key in t else "")(sh(dbg, f"cat {MENUKEYS_INI}")), 10) or ""
    ini = read("Played=")
    res.check("a journal's Alt, Down, Down, Enter chooses Open from the focused second window's File menu",
              "Played=2" in ini, ini[-200:])
    res.check("...and the program's own procedure saw the played Alt as WM_SYSKEYDOWN first", "SysKey=1" in ini,
              ini[-200:])
    win = dbg.window(MENUKEYS_TITLE) or win
    lx, ly = win["x"] + FRAME + 270, win["y"] + FRAME + CAPTION + 19 + 140    # the Alt-up copy's place
    im = shot(qmp, f"{tmp}/w16_menukeys_lit.png")
    navy = sum(1 for x in range(lx + 4, lx + 44) for y in range(ly + 24, ly + 41) if im.getpixel((x, y)) == NAVY)
    res.check("a copy of the screen straight after a played Alt alone shows the first title lit, as 3.1 had "
              "drawn it before the program went on", "Lit=1" in ini and navy > 100, f"{navy} navy pixels; {ini[-60:]}")
    ini = read("Ended=")
    res.check("a hook that moves on at every ask, as the Tutorial's, reaches its done mark: two asks an event "
              "while the menu has the keyboard, as 3.1's peek and removal", "Ended=400" in ini, ini[-200:])
    ini = read("Copied=")
    dbg.settle(0.3)
    win = dbg.window(MENUKEYS_TITLE) or win
    cx, cy = win["x"] + FRAME + 270, win["y"] + FRAME + CAPTION + 19 + 10    # the copy's place: below the bar
    im = shot(qmp, f"{tmp}/w16_menukeys_copy.png")
    navy = sum(1 for x in range(cx, cx + 120) for y in range(cy + 45, cy + 120) if im.getpixel((x, y)) == NAVY)
    res.check("a program's copy of the screen holds the open menu, its lit item navy, as 3.1's screen did",
              "Copied=1" in ini and navy > 300, f"{navy} navy pixels below the copy's bar; {ini[-60:]}")
    qmp.send_key("ret")
    ini = read("Chosen=")
    res.check("...and its Downs left Open lit, which Enter chooses (Exit, had every Down landed)", "Chosen=2" in ini,
              ini[-200:])
    win = dbg.window(MENUKEYS_TITLE) or win
    bx, by = win["x"] + FRAME, win["y"] + FRAME + CAPTION      # the bar's top-left
    dbg.click(bx + 330, by + 40)                               # the main client, clear of the second window
    dbg.settle(0.3)
    dbg.warp_cursor(qmp, win["x"] + win["w"] + 40, win["y"] + win["h"] + 40)   # off the bar
    qmp.send_key("alt")
    dbg.settle(0.3)
    im = shot(qmp, f"{tmp}/w16_menukeys_alt.png")
    file_, edit = im.getpixel((bx + 2, by + 2)), im.getpixel((bx + 60, by + 2))
    res.check("a real Alt alone lights the main bar's first title, nothing dropped", file_ == NAVY and edit == WHITE,
              f"File {file_}, Edit {edit}")
    qmp.send_key("right")
    dbg.settle(0.3)
    im = shot(qmp, f"{tmp}/w16_menukeys_right.png")
    file_, edit = im.getpixel((bx + 2, by + 2)), im.getpixel((bx + 60, by + 2))
    res.check("...Right lights the next title", file_ == WHITE and edit == NAVY, f"File {file_}, Edit {edit}")
    qmp.send_key("down")
    dbg.settle(0.3)
    qmp.send_key("ret")
    ini = read("Typed=")
    res.check("...and Down then Enter choose its first item (Edit > Copy)", "Typed=3" in ini, ini[-200:])
    qmp.combo(["alt", "f"])
    dbg.settle(0.3)
    qmp.send_key("down")
    dbg.settle(0.3)
    qmp.send_key("ret")
    ini = poll(lambda: (lambda t: t if "Typed=2" in t else "")(sh(dbg, f"cat {MENUKEYS_INI}")), 10) or ini
    res.check("Alt+F drops File, and Down then Enter choose Open", "Typed=2" in ini, ini[-200:])
    im = shot(qmp, f"{tmp}/w16_menukeys_after.png")
    res.check("...and the bar is lit no more", im.getpixel((bx + 2, by + 2)) == WHITE, f"{im.getpixel((bx + 2, by + 2))}")
    dbg.close_window(MENUKEYS_TITLE)


MENUWRAP_TITLE = "Menu wrap test"
MENUWRAP_INI = "/home/user/Win16/WINDOWS/MENUWRAP.INI"
MENU_ROW = 19                 # w16_internal.h's W16_MENU_H: a bar row, 3.11's 18 and the line


def menuwrap(dbg, qmp, res, tmp):
    """A menu bar wider than its window (menuwrap.exe, each step in its header), wrapped as 3.11 wrapped
    WinBench 3.1's: rows of 19, the bottom line under the last, Help on the last row's right."""
    sh(dbg, "mkdir /home/user/Win16")
    sh(dbg, "mkdir /home/user/Win16/WINDOWS")
    sh(dbg, f"rm {MENUWRAP_INI}")
    win = dbg.spawn("/bin/w16 /usr/share/w16/menuwrap.exe", MENUWRAP_TITLE)
    res.check("menuwrap.exe opens its window", win is not None, "no window")
    if not win:
        return
    read = lambda want: poll(lambda: (lambda t: t if want in t else "")(sh(dbg, f"cat {MENUWRAP_INI}")), 10) or \
        sh(dbg, f"cat {MENUWRAP_INI}")
    two, one = 160 - 2 * FRAME - CAPTION - 2 * MENU_ROW, 160 - 2 * FRAME - CAPTION - MENU_ROW
    ini = read(f"Height={two:03d}")
    res.check(f"the program hears a client under two bar rows (Height={two:03d})", f"Height={two:03d}" in ini, ini[-120:])
    dbg.settle(0.3)
    win = dbg.window(MENUWRAP_TITLE) or win
    bx, by, bw = win["x"] + FRAME, win["y"] + FRAME + CAPTION, win["w"] - 2 * FRAME
    im = shot(qmp, f"{tmp}/w16_menuwrap.png")
    mid = bx + bw // 2
    ink = lambda x0, x1, y0, y1: sum(1 for x in range(x0, x1) for y in range(y0, y1) if im.getpixel((x, y)) == BLACK)
    res.check("the bar's black line is under its second row, none between the rows",
              im.getpixel((mid, by + 2 * MENU_ROW - 1)) == BLACK and im.getpixel((mid, by + MENU_ROW - 1)) == WHITE,
              f"under row 2 {im.getpixel((mid, by + 2 * MENU_ROW - 1))}, under row 1 {im.getpixel((mid, by + MENU_ROW - 1))}")
    row2 = (by + MENU_ROW, by + 2 * MENU_ROW - 1)
    first, middle, right = ink(bx, bx + 50, *row2), ink(bx + 60, bx + bw - 60, *row2), ink(bx + bw - 45, bx + bw, *row2)
    res.check("row 2 holds Delta at its left and Help at its right end, nothing between",
              first > 20 and right > 20 and middle == 0, f"ink left {first}, middle {middle}, right {right}")
    dbg.click(bx + 14, by + MENU_ROW + 9)                    # Delta
    titles = wait_titles(dbg, lambda t: "Popup" in t)
    pop = dbg.window("Popup")
    res.check("a click on Delta drops its menu under row 2", pop is not None and abs(pop["y"] - (by + 2 * MENU_ROW)) <= 2,
              f"popup {pop and (pop['x'], pop['y'])}, row 2's bottom {by + 2 * MENU_ROW}; windows {titles}")
    qmp.send_key("down")
    dbg.settle(0.3)
    qmp.send_key("ret")
    ini = read("Chosen=4")                                  # written last, after DrawMenuBar's WM_SIZE wrote Height=
    res.check(f"Delta > Shorten deletes two titles and DrawMenuBar gives one row back (Chosen=4, Height={one:03d})",
              "Chosen=4" in ini and f"Height={one:03d}" in ini, ini[-120:])
    dbg.settle(0.3)
    im = shot(qmp, f"{tmp}/w16_menuwrap_one.png")
    res.check("...the line under the one row, Help at its right end",
              im.getpixel((mid, by + MENU_ROW - 1)) == BLACK and ink(bx + bw - 45, bx + bw, by, by + MENU_ROW - 1) > 20,
              f"under row 1 {im.getpixel((mid, by + MENU_ROW - 1))}")
    dbg.close_window(MENUWRAP_TITLE)


BUSY_TITLE = "Busy draw test"


def busy_draw(dbg, qmp, res, tmp):
    """busydraw.exe draws a black box through GetDC and then spends 8 s without asking for a message:
    the box must be on the screen during those 8 s, not only once the program asks again."""
    t0 = time.time()
    win = dbg.spawn("/bin/w16 /usr/share/w16/busydraw.exe", BUSY_TITLE)
    res.check("busydraw.exe opens its window", win is not None, "no window")
    if not win:
        return
    cx, cy = win["x"] + FRAME + 70, win["y"] + FRAME + CAPTION + 45      # the box's middle
    seen, at = None, None
    while time.time() - t0 < 6:                   # well inside the program's 8 busy seconds
        im = shot(qmp, f"{tmp}/w16_busy.png")
        seen, at = im.getpixel((cx, cy)), time.time() - t0
        if seen == BLACK:
            break
    res.check("a box drawn through GetDC shows while the program works without asking for a message",
              seen == BLACK, f"{seen} at ({cx},{cy}), {at and round(at, 1)} s after the spawn")
    dbg.close_window(BUSY_TITLE)


DLGHIDE_TITLE = "Dialog hide test"
DLGHIDE_INI = "/home/user/Win16/WINDOWS/DLGHIDE.INI"


def dialog_hide(dbg, qmp, res, tmp):
    """dlghide.exe (its header has each step): CreateDialog's dialog active at once on the screen, then
    hidden by ShowWindow(SW_HIDE) -- its window gone, not left on the screen."""
    sh(dbg, "mkdir /home/user/Win16")
    sh(dbg, "mkdir /home/user/Win16/WINDOWS")
    sh(dbg, f"rm {DLGHIDE_INI}")
    win = dbg.spawn("/bin/w16 /usr/share/w16/dlghide.exe", DLGHIDE_TITLE)
    res.check("dlghide.exe opens its window", win is not None, "no window")
    if not win:
        return
    ini = poll(lambda: (lambda t: t if "Hidden=1" in t else "")(sh(dbg, f"cat {DLGHIDE_INI}")), 10) or \
        sh(dbg, f"cat {DLGHIDE_INI}")
    res.check("a dialog CreateDialog shows is active at once: its caption read off the screen is navy, "
              "straight after and once its messages are taken (3.11's Caption0 and Caption)",
              "Caption0=000080" in ini and "Caption=000080" in ini, ini[-120:])
    res.check("...its template's plain OK stays a plain push button with the edit first focused, straight "
              "after and once its messages are taken (3.11's OkStyleFocus0=0068 and OkStyleFocus=0068)",
              "OkStyleFocus0=0068" in ini and "OkStyleFocus=0068" in ini, ini[-200:])
    res.check("...and SetFocus on its owner makes it inactive inside the call: its caption reads white "
              "(3.11's AfterSetFocus=FFFFFF)", "AfterSetFocus=FFFFFF" in ini, ini[-200:])
    gone = poll(lambda: dbg.window("Hide me") is None, 5)
    res.check("...and ShowWindow(SW_HIDE) takes the dialog's window off the screen", "Hidden=1" in ini and gone,
              f"windows {[w['title'] for w in dbg.windows()]}")
    dbg.close_window(DLGHIDE_TITLE)


SYSCOLOR_TITLE = "SysColor test"
SYSCOLOR_INI = "/home/user/Win16/WINDOWS/SYSCOLOR.INI"


def syscolor_erase(dbg, qmp, res, tmp):
    """syscolor.exe (its header has each step): after SetSysColors a window's square is still drawn, a
    SetFocus that raises a window erases every owed background inside the call, its paint left owed,
    and one that raises nothing erases nothing -- 3.11's answers (Windows Basics' page 43 photographs
    Program Manager so)."""
    sh(dbg, "mkdir /home/user/Win16")
    sh(dbg, "mkdir /home/user/Win16/WINDOWS")
    sh(dbg, f"rm {SYSCOLOR_INI}")
    win = dbg.spawn("/bin/w16 /usr/share/w16/syscolor.exe", SYSCOLOR_TITLE)
    res.check("syscolor.exe opens its window", win is not None, "no window")
    if not win:
        return
    ini = poll(lambda: (lambda t: t if "Done=1" in t else "")(sh(dbg, f"cat {SYSCOLOR_INI}")), 10) or \
        sh(dbg, f"cat {SYSCOLOR_INI}")
    res.check("SetSysColors erases nothing inside the call: the square still reads black (3.11's After=000000)",
              "Before=000000" in ini and "After=000000" in ini, ini[-300:])
    res.check("...nor does a SetFocus that activates a window already on top (3.11's NoRaise=000000), its "
              "caption lit at once (CaptionB=000080)", "NoRaise=000000" in ini and "CaptionB=000080" in ini,
              ini[-300:])
    res.check("...but a SetFocus that raises a window erases every window owing an erase at once, its WM_PAINT "
              "still owed (3.11's Owner, Raised and Lowered=FFFFFF, Pending=1), then drawn back (Painted=000000)",
              all(f"{k}=FFFFFF" in ini for k in ("Owner", "Raised", "Lowered")) and "Pending=1" in ini
              and "Painted=000000" in ini, ini[-300:])
    res.check("...and the focus taken away and given back to the active window activates nothing and "
              "erases nothing (3.11's Refocus=000000)", "Refocus=000000" in ini, ini[-300:])
    dbg.close_window("Third")
    dbg.close_window("Other")
    dbg.close_window(SYSCOLOR_TITLE)


CBHEIGHT_TITLE = "Combo height test"
CBHEIGHT_INI = "/home/user/Win16/WINDOWS/CBHEIGHT.INI"


def combo_height(dbg, qmp, res, tmp):
    """cbheight.exe (its header has each step): a combo box's shut height from its font, 3.11's
    h + 4 + min(h / 4, 4), and no WS_BORDER left on it -- the Windows Tutorial's sundae dialog has a
    WS_BORDER drop-down list in the System font. Only the System font and Helv 8 are compared: w16
    draws every dialog font at 8 points."""
    sh(dbg, "mkdir /home/user/Win16")
    sh(dbg, "mkdir /home/user/Win16/WINDOWS")
    sh(dbg, f"rm {CBHEIGHT_INI}")
    win = dbg.spawn("/bin/w16 /usr/share/w16/cbheight.exe", CBHEIGHT_TITLE)
    res.check("cbheight.exe opens its window", win is not None, "no window")
    if not win:
        return
    ini = poll(lambda: (lambda t: t if "Done=1" in t else "")(sh(dbg, f"cat {CBHEIGHT_INI}")), 10) or \
        sh(dbg, f"cat {CBHEIGHT_INI}")
    want = {"D0H0": "18", "D0H1": "18", "D0H2": "18", "D1H0": "14", "D1H1": "14", "D1H2": "14"}
    got = {k: (re.search(rf"^{k}=(\w+)", ini, re.M) or [None, None])[1] for k in want}
    res.check("a combo box shut is 24 tall in the System font and 20 in Helv 8, a list or an edit, a border "
              "or none (3.11's D0Hn=18, D1Hn=14)", got == want, f"{got}")
    res.check("...and its WS_BORDER is gone from its style (3.11's DnBn=0)",
              not re.search(r"^D\dB\d=1", ini, re.M), ini[-300:])
    dbg.close_window(CBHEIGHT_TITLE)


LBRECT_TITLE = "Border rectangle test"
LBRECT_INI = "/home/user/Win16/WINDOWS/LBRECT.INI"


def border_rects(dbg, qmp, res, tmp):
    """lbrect.exe (its header has each step): a list box is a pixel bigger on every side than it was
    asked, a border or none, from a template or CreateWindow; an edit and a static keep the template's
    rectangle -- 3.11's answers (the Windows Tutorial's Open dialog, Windows Basics pages 33-37)."""
    sh(dbg, "mkdir /home/user/Win16")
    sh(dbg, "mkdir /home/user/Win16/WINDOWS")
    sh(dbg, f"rm {LBRECT_INI}")
    win = dbg.spawn("/bin/w16 /usr/share/w16/lbrect.exe", LBRECT_TITLE)
    res.check("lbrect.exe opens its window", win is not None, "no window")
    if not win:
        return
    ini = poll(lambda: (lambda t: t if "Done=1" in t else "")(sh(dbg, f"cat {LBRECT_INI}")), 10) or \
        sh(dbg, f"cat {LBRECT_INI}")
    def rect(i):
        return tuple((re.search(rf"^{k}{i}=(\w+)", ini, re.M) or [None, None])[1] for k in "XYWH")
    lists = {i: rect(i) for i in (10, 11, 14, 20)}
    want = {10: ("000D", "000C", "006B", "0043"), 11: ("008B", "000C", "006B", "0043"),
            14: ("008B", "0061", "006B", "0043"), 20: ("0009", "0009", "0066", "0052")}
    res.check("a list box is a pixel bigger on every side than asked: a border, none, a scroll bar, by "
              "CreateWindow (3.11's X/Y/W/H for 10, 11, 14, 20)", lists == want, f"{lists}")
    res.check("...an edit and a static keep the template's rectangle (3.11's 12 and 13)",
              rect(12) == ("0107", "000D", "0069", "0041") and rect(13) == ("000E", "0062", "0069", "0041"),
              f"12 {rect(12)} 13 {rect(13)}")

    def lit():
        # Which of the three captions are navy: a third or more of one row through the caption, 8 down
        # from the window's top -- the main window's row lies above the dialogs over its client.
        dbg.settle(0.3)
        im = shot(qmp, f"{tmp}/w16_lbrect.png")
        out = {}
        for t in (LBRECT_TITLE, "Helv 8", "Second"):
            wn = dbg.window(t)
            out[t] = wn is not None and sum(1 for xx in range(wn["x"], wn["x"] + wn["w"])
                                            if im.getpixel((xx, wn["y"] + 8)) == NAVY) * 3 > wn["w"]
        return out
    poll(lambda: dbg.window("Second") is not None, 6)
    got = lit()
    res.check("the second dialog opened is the lit one; the first dialog and the main window are dimmed",
              got == {LBRECT_TITLE: False, "Helv 8": False, "Second": True}, f"{got}")
    mw = dbg.window(LBRECT_TITLE)
    if mw:
        dbg.click(mw["x"] + mw["w"] - 40, mw["y"] + mw["h"] - 40)
    got = lit()
    res.check("...a click on the main window lights its caption and dims both dialogs",
              got == {LBRECT_TITLE: True, "Helv 8": False, "Second": False}, f"{got}")
    dw = dbg.window("Helv 8")
    if dw:
        dbg.click(dw["x"] + dw["w"] - 20, dw["y"] + dw["h"] - 20)
    got = lit()
    res.check("...and a click on the first dialog lights it again: a modeless dialog dimmed is lit by toywm's focus",
              got == {LBRECT_TITLE: False, "Helv 8": True, "Second": False}, f"{got}")
    dbg.close_window("Second")
    dbg.close_window("Helv 8")
    dbg.close_window(LBRECT_TITLE)


OWNACT_TITLE = "Owner"


def ownact(dbg, qmp, res, tmp):
    """Activation among a program's own windows (ownact.exe): a click on the owner makes it the focused
    window, as 3.11 did; the program's ShowWindow(SW_SHOW) on its owned window, already shown, brings
    that one forward with the focus (the Windows Tutorial's Write after each page) -- but not while
    another program has the focus: toywm grants a client its own windows only while it holds it."""
    win = dbg.spawn("/bin/w16 /usr/share/w16/ownact.exe", OWNACT_TITLE)
    res.check("ownact.exe opens its owner", win is not None, "no window")
    if not win:
        return

    def focused():
        return next((w["title"] for w in dbg.windows() if w.get("focused")), None)

    owned = poll(lambda: dbg.window("Owned"), 6)
    res.check("...and its owned window", owned is not None, f"{[w['title'] for w in dbg.windows()]}")
    spot = (win["x"] + 40, win["y"] + 260)
    dbg.click(*spot)
    dbg.settle(0.5)
    res.check("a click on the owner gives it the focus, as 3.11 did", focused() == OWNACT_TITLE, focused())
    dbg.send(f"gui rclick {spot[0]} {spot[1]}")   # 4 s on: ShowWindow(owned, SW_SHOW)
    got = poll(lambda: focused() == "Owned", 8)
    res.check("SW_SHOW on the owned window, shown already, gives it the focus while the program has it",
              got, focused())
    dbg.click(*spot)
    dbg.settle(0.5)
    dbg.send(f"gui rclick {spot[0]} {spot[1]}")
    other = dbg.spawn("/bin/w16 /usr/share/w16/hello.exe", HELLO_TITLE)
    dbg.settle(6.0)                              # past the SW_SHOW, made while Hello has the focus
    res.check("...and takes nothing from another program focused meanwhile",
              other is not None and focused() == HELLO_TITLE, f"{focused()}")
    dbg.close_window(HELLO_TITLE)
    dbg.close_window(OWNACT_TITLE)


MCI_TITLE = "MCI test"
MCI_INI = "/home/user/Win16/WINDOWS/MCI.INI"


def mci(dbg, qmp, res, tmp):
    """The Media Control Interface (mci.exe, mci16.c): SaunaOS's orbit.avi opened as an AVIVideo device
    under an alias, drawn into the program's window where MCI_PUT said, its length in frames (MCIAVI's
    first format), in ms and through mciSendCommand's MCI_STATUS; played from frame 140 with notify --
    MM_MCINOTIFY's MCI_NOTIFY_SUCCESSFUL at its end, stopped -- then sought to frame 75; an unknown
    device's error and its text; "where window", a binary type!element open, MCI_WINDOW's text and one
    notification for a play with both wait and notify."""
    sh(dbg, "mkdir /home/user/Win16")
    sh(dbg, "mkdir /home/user/Win16/WINDOWS")
    sh(dbg, f"rm {MCI_INI}")
    win = dbg.spawn("/bin/w16 /usr/share/w16/mci.exe", MCI_TITLE)
    res.check("mci.exe opens its window", win is not None, "no window")
    if not win:
        return
    ini = poll(lambda: (lambda t: t if "Notifies=" in t else "")(sh(dbg, f"cat {MCI_INI}")), 25) or \
        sh(dbg, f"cat {MCI_INI}")
    want = ("Open=1", "Length=150", "LengthMs=10000", "CmdLength=150")
    res.check("open: device 1; its length 150 frames, 10000 ms, and 150 through MCI_STATUS",
              all(w in ini for w in want), ini[-300:])
    res.check("an unknown device is MCIERR_INVALID_DEVICE_NAME, with its text",
              "Err=263" in ini and "ErrText=The specified device is not open" in ini, ini[-300:])
    res.check("the play's end is MM_MCINOTIFY's MCI_NOTIFY_SUCCESSFUL, and it is stopped",
              "Notify=1" in ini and "Mode=stopped" in ini, ini[-300:])
    res.check("seek to 75 puts it at frame 75", "Position=75" in ini, ini[-300:])
    where = re.search(r"WhereWindow=(-?\d+) (-?\d+) (\d+) (\d+)", ini)
    res.check("where window: the display window's place and its size, 300 by 200",
              where is not None and where.group(3, 4) == ("300", "200"), ini[-400:])
    res.check("MCI_OPEN with a type!element and the element both given opens", "Open2=0" in ini, ini[-400:])
    res.check("MCI_WINDOW's text, at its own offset, is the device's own window's caption", "WinText=Clip" in ini,
              ini[-400:])
    res.check("a play with wait and notify is told once", "Notifies=1" in ini, ini[-400:])
    ox, oy = win["x"] + FRAME, win["y"] + FRAME + CAPTION
    dbg.settle(0.5)
    im = poll(lambda: (lambda i: i if len({i.getpixel((ox + 160 + x, oy + 10 + y)) for x in range(0, 120, 4)
                                           for y in range(0, 68, 4)}) > 12 else None)(shot(qmp, f"{tmp}/w16_mci.png")), 6) \
        or shot(qmp, f"{tmp}/w16_mci.png")
    inside = {im.getpixel((ox + 10 + x, oy + 10 + y)) for x in range(0, 120, 4) for y in range(0, 68, 4)}
    res.check("the frame is drawn where MCI_PUT put it: many colours inside, the window's white beside it",
              len(inside) > 12 and im.getpixel((ox + 140, oy + 40)) == WHITE and im.getpixel((ox + 5, oy + 5)) == WHITE,
              f"{len(inside)} colours inside; beside {im.getpixel((ox + 140, oy + 40))}, above {im.getpixel((ox + 5, oy + 5))}")
    sought = {im.getpixel((ox + 160 + x, oy + 10 + y)) for x in range(0, 120, 4) for y in range(0, 68, 4)}
    res.check("stopped, a seek draws the frame it moved to (at the destination put just before it)",
              len(sought) > 12, f"{len(sought)} colours at 160,10")
    dbg.close_window(MCI_TITLE)


PLACE_TITLE = "Place test"
ALIGN_TITLE = "Byte alignment"
# dlgplace.exe's windows on Windows for Workgroups 3.11, measured 2026-11-16: each one's left edge.
ALIGN_311 = {"101 2808": 248, "105 2808": 32, "106 2808": 40, "W35": 32, "W36": 40, "C402": 399, "C403": 407}


def byte_aligned(dbg, res):
    """dlgplace.exe: every window where 3.11 put it, by its place from the main window at 0,0."""
    win = dbg.spawn("/bin/w16 /usr/share/w16/dlgplace.exe", ALIGN_TITLE)
    res.check("dlgplace.exe opens its main window", win is not None, "no window")
    if not win:
        return
    got = {}

    def all_placed():
        ws = dbg.windows()
        main = next((w for w in ws if w["title"] == ALIGN_TITLE and not w.get("dialog")), None)
        if not main:
            return False
        s = main["content"]["w"] / 600         # w16's scale: the main window is 600 wide
        got.clear()
        for w in ws:
            if w.get("dialog") and w.get("place") and w.get("client_pid") == main.get("client_pid"):
                got[w["title"]] = round(w["place"]["x"] / s)
        return len(got) >= len(ALIGN_311)
    poll(all_placed, 8)
    res.check("each dialog's class style is #32770's, 2808, in its title",
              all(t in got for t in ALIGN_311 if t[0].isdigit()), f"titles {sorted(got)}")
    wrong = {t: (got.get(t), x) for t, x in ALIGN_311.items() if got.get(t) != x}
    res.check("every window's x is 3.11's -- the nearest multiple of 8, a remainder of 4 going up",
              not wrong, f"(w16, 3.11): {wrong}")
    dbg.close_window(ALIGN_TITLE)


def placed_popup(dbg, qmp, res, tmp):
    """place.exe's popup, placed by its program (WIN_REQ_DIALOG_PLACE): opened at its 40,30 from the
    main window's corner and drawn there; a click is the program's GetWindowRect then MoveWindow 10 to
    the right -- DK's encyclopaedia's way of keeping a panel put, which a GetWindowRect answering 0,0
    sent to the corner; the main window dragged carries it along; and dragged by its own caption, the
    program hears where to, so its next GetWindowRect starts from there."""
    win = dbg.spawn("/bin/w16 /usr/share/w16/place.exe", PLACE_TITLE)
    res.check("place.exe opens its main window", win is not None, "no window")
    if not win:
        return

    def pair():
        ws = dbg.windows()
        main = next((w for w in ws if w["title"] == PLACE_TITLE and not w.get("dialog")), None)
        pop = next((w for w in ws if main and w.get("dialog") and w.get("client_pid") == main.get("client_pid")), None)
        return main, pop

    def wait_place(want, t=6.0):
        got = []

        def ready():
            got[:] = pair()
            return got[1] and got[1].get("place") and want(got[1]["place"])
        poll(ready, t)
        return got[0], got[1]

    main, pop = wait_place(lambda p: True)
    res.check("its popup opens as a placed window", pop is not None and pop.get("place") is not None,
              f"{[(w['title'], w.get('dialog'), w.get('place')) for w in dbg.windows()]}")
    if not pop:
        dbg.close_window(PLACE_TITLE)
        return
    s = pop["content"]["w"] / 120          # w16's scale: the popup is 120 wide in the program's pixels
    px = lambda v: round(v * s)
    p = pop["place"]
    rel = (pop["content"]["x"] - main["content"]["x"], pop["content"]["y"] - main["content"]["y"])
    res.check("...at the program's 40,30 from the main window's corner, where toywm put it",
              (p["x"], p["y"]) == (px(40), px(30)) and rel == (p["x"], p["y"]), f"place {p} at {rel}, scale {s}")
    dbg.settle(0.5)
    im = shot(qmp, f"{tmp}/w16_place.png")
    cx, cy = pop["content"]["x"] + pop["content"]["w"] // 2, pop["content"]["y"] + pop["content"]["h"] * 2 // 3
    res.check("...and drawn there: its red client area", im.getpixel((cx, cy)) == RED, f"{im.getpixel((cx, cy))} at {cx},{cy}")

    dbg.click(cx, cy)
    main, pop = wait_place(lambda q: q["x"] == px(50))
    res.check("a click is GetWindowRect then MoveWindow 10 to the right: at 50,30",
              pop and (pop["place"]["x"], pop["place"]["y"]) == (px(50), px(30)), f"place {pop and pop['place']}")

    # Its own caption first: a press in the main window's content -- w16 draws that caption -- raises
    # the main window over its dialogs (toywm's content press, bring_to_front()).
    bx, by = pop["x"] + pop["w"] // 2, pop["y"] + px(6)
    dbg.drag_real(qmp, bx, by, bx + 30, by + 20, steps=6)
    main, pop = wait_place(lambda q: q["x"] != px(50))
    p = pop and pop["place"]
    res.check("dragged by its own caption, it stays attached at the new offset",
              p and abs(p["x"] - (px(50) + 30)) <= 1 and abs(p["y"] - (px(30) + 20)) <= 1, f"place {p}")
    if p:
        want = p["x"] + px(10)
        dbg.click(pop["content"]["x"] + pop["content"]["w"] // 2, pop["content"]["y"] + pop["content"]["h"] * 2 // 3)
        main, pop = wait_place(lambda q: abs(q["x"] - want) <= 1)
        res.check("...and the program heard where to: its next GetWindowRect moves it on from there",
                  pop and abs(pop["place"]["x"] - want) <= 1 and abs(pop["place"]["y"] - p["y"]) <= 1,
                  f"place {pop and pop['place']}, wanted x {want}")

    if main and pop:
        before = (pop["content"]["x"] - main["content"]["x"], pop["content"]["y"] - main["content"]["y"])
        mx, my = main["content"]["x"] + main["content"]["w"] // 2, main["content"]["y"] + px(10)
        dbg.drag_real(qmp, mx, my, mx + 60, my + 40, steps=6)
        main2, pop2 = wait_place(lambda q: True)
        moved = main2 and (main2["content"]["x"] - main["content"]["x"], main2["content"]["y"] - main["content"]["y"])
        rel = pop2 and (pop2["content"]["x"] - main2["content"]["x"], pop2["content"]["y"] - main2["content"]["y"])
        res.check("the main window dragged carries the popup along, at the same offset",
                  moved == (60, 40) and rel == before, f"main moved {moved}, popup at {rel}, was {before}")
    for _ in range(3):                           # the popup and the main window share the title
        if dbg.window(PLACE_TITLE):
            dbg.close_window(PLACE_TITLE)


def drift_check(dbg, res):
    win = dbg.spawn("/bin/w16 /usr/share/w16/dialog.exe", DLG_TITLE)
    if not win:
        res.check("dialog.exe opens again for the menu check", False, "no window")
        return
    dbg.send("gui key f alt")
    wait_titles(dbg, lambda t: "Popup" in t)
    pop = next((w for w in dbg.windows() if w["title"] == "Popup"), None)
    if pop:
        x, y = pop["x"] + 30, pop["y"] + pop["h"] - 4 - 6
        dbg.send(f"gui move {x} {y}")
        dbg.settle(0.3)
        dbg.click(x, y)
    titles = wait_titles(dbg, lambda t: DLG_TITLE not in t)
    res.check("a click on File's last row, Exit, chooses Exit", DLG_TITLE not in titles,
              f"popup {pop and (pop['x'], pop['y'], pop['w'], pop['h'])}, windows {titles}")
    dbg.close_window(DLG_TITLE)


CALLS = "retrolauncher-calls: layout "


def calls_log(dbg):
    """The calls window's report since the last read: its `rows` line and
    the parts it describes, by name."""
    out = {}
    for line in dbg.logs("retrolauncher-calls:", clear=True):
        m = re.search(r"rows (\d+) show (-?\d) first (\S+) (\S+) copied (-?\d+)", line)
        if m:
            out["rows"], out["show"] = int(m.group(1)), int(m.group(2))
            out["first"], out["copied"] = f"{m.group(3)} {m.group(4)}", int(m.group(5))
        m = re.search(CALLS + r"(\w+)\.(\w+) (\d+) (-?\d+) (-?\d+) (\d+) (\d+)$", line)
        if m:
            out[f"{m.group(1)}.{m.group(2)}{m.group(3)}"] = tuple(int(v) for v in m.groups()[3:])
        m = re.search(CALLS + r"(\w+) (-?\d+) (-?\d+) (\d+) (\d+)$", line)
        if m:
            out[m.group(1)] = tuple(int(v) for v in m.groups()[1:])
        m = re.search(CALLS + r"(\w+\.\w+) (-?\d+)$", line)
        if m:
            out[m.group(1)] = int(m.group(2))
    return out


def wait_calls(dbg, pred, t=8.0):
    end, got = time.time() + t, {}
    while time.time() < end:
        got.update(calls_log(dbg))
        if pred(got):
            return got
        time.sleep(0.3)
    return got


WHY_TITLE = "IsIconic - partly there"
MISSING_TITLE = "OpenComm - not there yet"


def why_link(dbg, res):
    """The details panel's "Partly there" list: IsIconic's Why? link opens
    the same window the calls window's Why? does."""
    dbg.logs("retrolauncher", clear=True)
    dbg.send(f"gui spawn {LAUNCHER_BIN} --show /usr/share/w16/fault.exe")
    if not wait_title(dbg, "Retro Launcher"):
        res.check("Retro Launcher opens for the Why? link", False, "")
        return
    layout_lines(dbg, "retrolauncher", lambda a: layout_rect(a, "why 0") is not None)   # drawn once
    dbg.send("gui resize 1200 700")
    dbg.settle()
    time.sleep(1.5)
    lines = dbg.logs("retrolauncher:", clear=True)   # the LAST report is after the resize
    r, win = layout_rect(lines, "why 0"), dbg.window("Retro Launcher")
    if not r or not win:
        res.check("the panel reports IsIconic's Why? link", False, f"{r} {win}")
    else:
        dbg.logs("retrolauncher:", clear=True)
        dbg.click(win["content"]["x"] + r[0] + r[2] // 2, win["content"]["y"] + r[1] + r[3] // 2)
        titles = wait_titles(dbg, lambda t: WHY_TITLE in t)
        why = [ln for ln in dbg.logs("retrolauncher:", clear=True) if ": why " in ln]
        res.check("the panel's Why? beside IsIconic opens its explanation",
                  WHY_TITLE in titles and any(ln.endswith("why USER.31 shown") for ln in why),
                  f"windows {titles} log {why}")
        dbg.close_window(WHY_TITLE)
    # ...and the "Missing:" line's What? beside OpenComm, its explanation too.
    dbg.logs("retrolauncher:", clear=True)
    dbg.send("gui resize 1200 701")              # a fresh frame, so its layout is reported again
    lines = layout_lines(dbg, "retrolauncher", lambda a: layout_rect(a, "what 0") is not None)
    r, win = layout_rect(lines, "what 0"), dbg.window("Retro Launcher")
    if not r or not win:
        res.check("the panel reports OpenComm's What? link", False, f"{r} {win}")
    else:
        dbg.logs("retrolauncher:", clear=True)
        dbg.click(win["content"]["x"] + r[0] + r[2] // 2, win["content"]["y"] + r[1] + r[3] // 2)
        titles = wait_titles(dbg, lambda t: MISSING_TITLE in t)
        why = [ln for ln in dbg.logs("retrolauncher:", clear=True) if ": why " in ln]
        res.check("the panel's What? beside OpenComm opens its explanation",
                  MISSING_TITLE in titles and any(ln.endswith("why USER.200 shown") for ln in why),
                  f"windows {titles} log {why}")
        dbg.close_window(MISSING_TITLE)
    dbg.close_window("Retro Launcher")


def calls(dbg, res):
    dbg.logs("retrolauncher-calls:", clear=True)
    win = dbg.spawn("/bin/wm/apps/retrolauncher --calls /usr/share/w16/fault.exe", "Fault test - calls")
    res.check("`retrolauncher --calls` opens the program's calls window", win is not None,
              f"windows {[w['title'] for w in dbg.windows()]}")
    if not win:
        return
    lay = wait_calls(dbg, lambda l: "rows" in l and "modules.slot1" in l and "show.slot3" in l)
    res.check("fault.exe opens on Missing, its one row USER.200 OpenComm",
              lay.get("rows") == 1 and lay.get("show") == 3 and lay.get("first") == "USER.200 OpenComm",
              f"{ {k: lay.get(k) for k in ('rows', 'show', 'first')} }")
    res.check("two module chips, All and USER", "modules.slot1" in lay and "modules.slot2" not in lay,
              f"slots {[k for k in lay if k.startswith('modules.slot')]}")
    check = sh(dbg, "w16 --check /usr/share/w16/fault.exe")
    imports = int(re.search(r"imports (\d+)", check).group(1))
    res.check("w16 --check names IsIconic a stand-in, and why",
              "partly 1" in check and "call partly USER.31 IsIconic" in check and "\tno for the main window" in check,
              f"{[l for l in check.splitlines() if 'partly' in l]}")
    by = sh(dbg, "w16 --check /usr/share/w16/zbyname.exe")
    named = [ln for ln in by.splitlines() if ln.startswith("call ")]
    res.check("w16 --check LISTS the imports it counts: by name too, each once (it counted them and named none)",
              "imports 3" in by and "has 1" in by and len(named) == 3
              and any(ln.startswith("call missing MYDLL.0 Frobnicate ") for ln in named)
              and any(ln.startswith("call missing KERNEL.0 NoSuchFunction ") for ln in named), f"{by[:300]}")
    cx, cy = win["content"]["x"], win["content"]["y"]

    def chip(i):
        c = lay.get(f"show.slot{i}")
        if c:
            dbg.click(cx + c[0] + c[2] // 2, cy + c[1] + c[3] // 2)
        return c

    chip(2)
    lay.update(wait_calls(dbg, lambda l: l.get("show") == 2))
    res.check("the Partly chip lists the stand-in, USER.31 IsIconic",
              lay.get("show") == 2 and lay.get("rows") == 1 and lay.get("first") == "USER.31 IsIconic",
              f"{ {k: lay.get(k) for k in ('rows', 'show', 'first')} }")
    # Why? on its row: the call's section of the calls page, in a
    # window of its own -- and a Missing row's empty cell opens nothing.
    lay.update(wait_calls(dbg, lambda l: "calls.col6" in l and "calls.row_h" in l and "calls.header_h" in l))
    col, rh, hh = lay.get("calls.col6"), lay.get("calls.row_h"), lay.get("calls.header_h")
    if col and rh and hh:
        dbg.logs("retrolauncher:", clear=True)
        dbg.click(cx + col[0] + col[2] // 3, cy + col[1] + hh + rh // 2)
        titles = wait_titles(dbg, lambda t: WHY_TITLE in t)
        why = [ln for ln in dbg.logs("retrolauncher:", clear=True) if ": why " in ln]
        res.check("Why? on IsIconic's row opens its explanation in a window of its own",
                  WHY_TITLE in titles and any(ln.endswith("why USER.31 shown") for ln in why),
                  f"windows {titles} log {why}")
        dbg.close_window(WHY_TITLE)
    else:
        res.check("the calls table reports its Why? column", False, f"{col} {rh} {hh}")
    chip(0)
    lay.update(wait_calls(dbg, lambda l: l.get("show") == 0))
    res.check("the All chip lists every import w16 --check counts",
              lay.get("show") == 0 and lay.get("rows") == imports, f"rows {lay.get('rows')} of {imports}")
    # About on the first row, a call that works: its section of the calls
    # page, generated from the comment above its handler.
    first = lay.get("first", "")
    if col and rh and hh and first:
        name = first.split()[-1]
        dbg.logs("retrolauncher:", clear=True)
        dbg.click(cx + col[0] + col[2] // 3, cy + col[1] + hh + rh // 2)
        titles = wait_titles(dbg, lambda t: f"{name} - about" in t)
        why = [ln for ln in dbg.logs("retrolauncher:", clear=True) if ": why " in ln]
        res.check(f"About on {first}'s row (it works) opens its description",
                  f"{name} - about" in titles and any(ln.endswith(f"why {first.split()[0]} shown") for ln in why),
                  f"windows {titles} log {why}")
        dbg.close_window(f"{name} - about")
        # A double click on the row itself, anywhere on it, does what the About cell does.
        dbg.logs("retrolauncher:", clear=True)
        dbg.click(cx + col[0] // 4 + 10, cy + col[1] + hh + rh // 2, settle=False)
        dbg.click(cx + col[0] // 4 + 10, cy + col[1] + hh + rh // 2)
        titles = wait_titles(dbg, lambda t: f"{name} - about" in t)
        res.check(f"a double click on {first}'s row opens its About",
                  f"{name} - about" in titles, f"windows {titles}")
        dbg.close_window(f"{name} - about")
    s = lay.get("search")
    if s:
        dbg.click(cx + s[0] + 10, cy + s[1] + s[3] // 2)
    for ch in "Open":
        dbg.send(f"gui key {ch}")
        dbg.settle(0.1)
    lay = wait_calls(dbg, lambda l: l.get("rows") == 1)
    res.check("a search narrows the list to what matches", lay.get("rows") == 1, f"rows {lay.get('rows')}")
    t = lay.get("calls")
    if t:
        dbg.click(cx + t[0] + 40, cy + t[1] + 40)
    dbg.send("gui key 0x03")
    lay = wait_calls(dbg, lambda l: l.get("copied", -1) >= 0)
    res.check("Ctrl+C copies the rows shown", lay.get("copied") == 1, f"copied {lay.get('copied')}")
    # OpenComm's row (Missing): its What? opens its section of the missing
    # calls' page. The table has not moved since its Why? column was read above.
    if col and rh and hh:
        dbg.logs("retrolauncher:", clear=True)
        dbg.click(cx + col[0] + col[2] // 3, cy + col[1] + hh + rh // 2)
        titles = wait_titles(dbg, lambda t: MISSING_TITLE in t)
        why = [ln for ln in dbg.logs("retrolauncher:", clear=True) if ": why " in ln]
        res.check("a Missing row's What? opens what OpenComm is, and why it is not there",
                  MISSING_TITLE in titles and any(ln.endswith("why USER.200 shown") for ln in why),
                  f"windows {titles} log {why}")
        dbg.close_window(MISSING_TITLE)
    out = sh(dbg, "w16 --why USER.31")
    res.check("`w16 --why USER.31` prints IsIconic's section", "IsIconic" in out and "always says no" in out,
              out[-300:])
    out = sh(dbg, "w16 --why USER.200")
    res.check("...and a missing call's: what OpenComm does and why it is not there",
              "opencomm" in out.lower() and "Why it is not there" in out and "serial" in out, out[-300:])
    out = " ".join(sh(dbg, "w16 --why USER.43").split())     # rendered at 80 columns: lines wrap
    res.check("...a missing call with no text written says so (CloseWindow, a Windows call)",
              "closewindow" in out.lower() and "No description is written" in out and "Windows calls" in out, out[-300:])
    out = " ".join(sh(dbg, "w16 --why FAKEDLL.9").split())
    res.check("...and one with no name names what w16 knows: a DLL's own export",
              "knows no name" in out and "FAKEDLL.DLL" in out, out[-300:])
    dbg.close_window("Fault test - calls")

    win = dbg.spawn("/bin/wm/apps/retrolauncher --calls /usr/share/w16/hello.exe", "Hello - calls")
    lay = wait_calls(dbg, lambda l: "rows" in l)
    res.check("a program that lacks nothing, with no stand-ins, opens on All",
              win is not None and lay.get("show") == 0 and lay.get("rows", 0) > 0, f"{lay}")
    dbg.close_window("Hello - calls")
    # gdi.exe lacks nothing but plays a metafile, whose arcs are a stand-in.
    win = dbg.spawn("/bin/wm/apps/retrolauncher --calls /usr/share/w16/gdi.exe", "GDI test - calls")
    lay = wait_calls(dbg, lambda l: "rows" in l)
    res.check("...one with a stand-in opens on Partly, the stand-in its row",
              win is not None and lay.get("show") == 2 and lay.get("first") == "GDI.123 PlayMetaFile", f"{lay}")
    dbg.close_window("GDI test - calls")


TMP = tempfile.gettempdir()


SHAPES_TITLE = "Shapes (Win16)"
# Measured off real 3.11 drawing shapes.exe: each top row's first pixel from the box's left.
ELLIPSE_60x40 = [23, 18, 15, 13, 11, 9, 8, 6, 5, 4, 3, 3, 2, 1, 1, 1, 0, 0, 0, 0]
CORNER_20x16 = [7, 5, 3, 2, 1, 1, 0, 0]


def shapes(dbg, qmp, res, tmp):
    win = dbg.spawn("/bin/w16 /usr/share/w16/shapes.exe", SHAPES_TITLE)
    res.check("shapes.exe opens its window", win is not None, "no window")
    if not win:
        return
    ox, oy = win["x"] + FRAME, win["y"] + FRAME + CAPTION
    dbg.settle()
    im = shot(qmp, f"{tmp}/w16_shapes.png")
    def first_ink(l, r, y):
        xs = [x for x in range(l, r) if im.getpixel((ox + x, oy + y)) != WHITE]
        return xs[0] - l if xs else None
    got = [first_ink(150, 210, 10 + y) for y in range(20)]
    res.check("Ellipse's rows start where 3.11's did", got == ELLIPSE_60x40, f"got {got}")
    got = [first_ink(10, 70, 10 + y) for y in range(8)]
    res.check("RoundRect's corners are 3.11's", got == CORNER_20x16, f"got {got}")
    radius = [next((x for x in range(246, 254) if im.getpixel((ox + x, oy + y)) == BLACK), None) for y in (66, 72, 73, 80)]
    res.check("a pie's radius steps across a pixel where 3.11's did", radius == [250, 250, 249, 249], f"got {radius}")
    filled = [im.getpixel((ox + x, oy + y)) not in (WHITE, BLACK) for x, y in ((249, 70), (248, 80))]
    res.check("the pie's brush reaches its radius", all(filled), f"got {filled}")
    dbg.close_window(SHAPES_TITLE)


CURSOR_TITLE = "Cursors (Win16)"
CLIENT_SHAPE, NO_SHAPE = 14, 13          # wm_internal.h's WM_CURSOR_CLIENT, WM_CURSOR_NONE


def own_cursor(dbg, qmp, res, tmp):
    """cursor.exe's class cursor is its own (cursor.asm's header): an inverting crosshair,
    hotspot (15, 15), a black block 12 up-left of it and a white one 12 down-right, over a
    window black on its left 140 pixels and white on the rest."""
    win = dbg.spawn("/bin/w16 /usr/share/w16/cursor.exe", CURSOR_TITLE)
    res.check("cursor.exe opens its window", win is not None, "no window")
    if not win:
        return
    ox, oy = win["x"] + FRAME, win["y"] + FRAME + CAPTION

    def at(x, y, name):
        dbg.warp_cursor(qmp, ox + x, oy + y)
        dbg.settle()
        c = dbg.state()["cursor"]
        return c.get("shape"), c.get("image"), shot(qmp, f"{tmp}/w16_cursor_{name}.png"), ox + x, oy + y

    im = shot(qmp, f"{tmp}/w16_cursor_drawn.png")    # DrawIcon of cursor 1 at 250,140 of the client
    got = [im.getpixel((ox + 250 + dx, oy + 140 + dy)) for dx, dy in ((3, 3), (21, 15), (21, 21))]
    res.check("DrawIcon draws a cursor: its black block, an inverting arm black over white, the rest left",
              got == [BLACK, BLACK, WHITE], f"got {got}")
    shape, image, im, hx, hy = at(220, 80, "white")
    res.check("over its window the pointer is the program's own cursor", (shape, image) == (CLIENT_SHAPE, 0),
              f"shape {shape} image {image}")
    got = [im.getpixel((hx + dx, hy + dy)) for dx, dy in ((6, 0), (0, -6), (-12, -12), (6, 6))]
    res.check("over white: the inverting arms black, the black block black, the rest white",
              got == [BLACK, BLACK, BLACK, WHITE], f"got {got}")
    shape, image, im, hx, hy = at(60, 80, "black")
    got = [im.getpixel((hx + dx, hy + dy)) for dx, dy in ((6, 0), (0, -6), (12, 12), (6, 6))]
    res.check("over black: the arms inverted to white, the white block white, the rest black",
              got == [WHITE, WHITE, WHITE, BLACK], f"got {got}")
    dbg.click(ox + 220, oy + 80)                 # SetClassWord(GCW_HCURSOR, the square)
    shape, image, im, hx, hy = at(224, 84, "square")
    res.check("SetClassWord(GCW_HCURSOR) gives the class's windows its other cursor from the next move",
              (shape, image) == (CLIENT_SHAPE, 1) and im.getpixel((hx, hy - 10)) == BLACK,
              f"shape {shape} image {image}, top edge {im.getpixel((hx, hy - 10))}")
    dbg.send(f"gui rclick {ox + 224} {oy + 84}")  # SetCursor(NULL)
    dbg.settle()
    shape = dbg.cursor_shape()
    res.check("SetCursor(NULL) takes the pointer away", shape == NO_SHAPE, f"shape {shape}")
    shape, image, _, _, _ = at(230, 90, "back")
    res.check("...and the next move brings the class cursor back", (shape, image) == (CLIENT_SHAPE, 1),
              f"shape {shape} image {image}")
    at(60, 80, "before-key")
    dbg.key("x")                                  # its black block rewritten white, then SetCursor
    dbg.settle()
    c = dbg.state()["cursor"]
    im = shot(qmp, f"{tmp}/w16_cursor_rewritten.png")
    got = im.getpixel((ox + 60 - 12, oy + 80 - 12))
    res.check("a cursor whose bits the program rewrote shows the new bits at its next SetCursor",
              (c.get("shape"), c.get("image")) == (CLIENT_SHAPE, 0) and got == WHITE,
              f"shape {c.get('shape')} image {c.get('image')}, the block {got}")
    dbg.close_window(CURSOR_TITLE)


FPU_INI = "/home/user/Win16/WINDOWS/FPUTEST.INI"


def coprocessor(dbg, qmp, res):
    sh(dbg, f"rm {FPU_INI}")
    sh(dbg, "spawn /bin/w16 /usr/share/w16/fpu.exe")
    end, text = time.time() + 15, ""
    while time.time() < end and "Root=" not in text:
        time.sleep(0.5)
        text = sh(dbg, f"cat {FPU_INI}")
    got = dict(re.findall(r"^(\w+)=(\S*)", text, re.M))
    try:
        where = "KVM" if "enabled" in (qmp.hmp("info kvm") or "") else "TCG"
    except RuntimeError:                         # remote_gui.py: no QEMU in front, a real x87
        where = "hardware"
    want = "8381" if where == "TCG" else "83818A"   # TCG's x87 has no stack fault
    res.check(f"fpu.exe: each exception reaches its handler once ({where}: {want})",
              got.get("Codes") == want and got.get("Calls") == f"{len(want) // 2:04X}", f"the file: {text!r}")
    res.check("fpu.exe: masked, 1/0 calls nothing and BX=8 reports it",
              got.get("Status") == "0004", f"Status={got.get('Status')}")
    res.check("fpu.exe: sqrt(2) * 1e9 through FISTP is 1414213562", got.get("Root") == "544B2FBA",
              f"Root={got.get('Root')}")


CALL_INI = "/home/user/Win16/WINDOWS/WINCALLS.INI"


def calls_answered(dbg, res):
    """wincalls.exe asks for what needs no window and writes each answer to WINCALLS.INI; the
    values are what Windows 3.11 answers (the sample's header lists them)."""
    sh(dbg, "mkdir /home/user/Win16")
    sh(dbg, "mkdir /home/user/Win16/WINDOWS")             # C:\WINDOWS, where OVERRUN.BIN is made
    sh(dbg, f"rm {CALL_INI}")
    sh(dbg, "rm /home/user/Win16/WINDOWS/OVERRUN.BIN")
    sh(dbg, "spawn /bin/w16 /usr/share/w16/wincalls.exe")
    end, text = time.time() + 15, ""
    while time.time() < end and "Pal=" not in text:
        time.sleep(0.5)
        text = sh(dbg, f"cat {CALL_INI}")
    got = dict(re.findall(r"^(\w+)=(.*)$", text, re.M))
    want = {
        "EqualSame": "0001", "EqualDiff": "0000",
        "Upper": "ABC XYZ1", "UpperN": "0007",
        "Wvs": "42|toy|beef|100000|07|   05|to", "WvsN": "001E",
        "WinDir": "C:\\WINDOWS", "SysDir": "C:\\WINDOWS\\SYSTEM",
        "Lru": "0001",
        "BkOld": "00FFFFFF", "Bk": "00123456", "TextOld": "00000000", "Text": "00654321",
        "AlignOld": "0000", "Align": "0006", "Pal": "0001",
        "HugeSize": "00030000", "HugeTile": "005A", "HugeFree": "0000",
        "Free": "01000000", "Temp": "3A43", "Drv0": "0000", "Drv2": "0003",
        "Int2f1686": "0000", "Int2f1600": "0A03", "Rop2": "000D", "Org": "00000000",
        "MoveRet": "0001", "MovePt": "0014000A", "ExtRet": "0001",
        "EnvOff": "0000", "EnvHead": "4150", "KbCp": "01B5", "Msw": "0013",
        "BitsSet": "00000008", "BitsGet": "00000008", "BitsOut": "00F9FF04F9FF0004",
        "DibW": "0004", "DibH": "0002",
        # bottom row first (the bitmap's second), each pixel B G R: red, white, black, blue 0,0,128
        "Dib24": "0000FF" "FFFFFF" "000000" "800000" "000000" "0000FF" "FFFFFF" "800000",
        "ReSame": "0001", "ReSize": "00012000", "ReKept": "0077", "ReTile": "0033", "ReHandle": "0001",
        "ReFree": "0000", "Int2f1680": "1600", "Int2f1684": "0000", "Int2f4300": "4300",
        "FloodRet": "0001", "FloodMono": "F800F800", "OleRelease": "0001",
        "OverW": "0020", "OverR": "0020", "OverB": "005A", "FreedEs": "0000",
    }
    for names, what in ((("EqualSame", "EqualDiff"), "EqualRect tells equal rectangles from different ones"),
                        (("Upper", "UpperN"), "AnsiUpperBuff upcases its count and no more"),
                        (("Wvs", "WvsN"), "wvsprintf: %d %s %x %lu, a precision on a number and a string, and the length"),
                        (("WinDir", "SysDir"), "GetWindowsDirectory and GetSystemDirectory"),
                        (("Lru",), "GlobalLRUNewest answers its handle"),
                        (("BkOld", "Bk", "TextOld", "Text"), "SetBkColor and SetTextColor return the old colour and read back"),
                        (("AlignOld", "Align"), "SetTextAlign returns the old word and GetTextAlign reads it back"),
                        (("Pal",), "CreatePalette answers a handle"),
                        (("HugeSize", "HugeTile", "HugeFree"), "a 192 KB GlobalAlloc is a run of selectors: its size, a byte in its third 64 KB, freed"),
                        (("Free", "Temp"), "GetFreeSpace and GetTempDrive"),
                        (("Drv0", "Drv2"), "GetDriveType: A: is none, C: fixed"),
                        (("Int2f1686", "Int2f1600"), "INT 2Fh answers protected mode and the Windows version"),
                        (("Rop2", "Org"), "GetROP2 and GetBrushOrg of a new DC"),
                        (("MoveRet", "MovePt"), "MoveToEx answers TRUE and the old position in a POINT"),
                        (("ExtRet",), "GetTextExtentPoint answers TRUE"),
                        (("EnvOff", "EnvHead"), "GetDOSEnvironment points at the environment's PATH="),
                        (("KbCp",), "GetKBCodePage answers 437, the US layout's"),
                        (("Msw",), "SMSW answers 0013 (PE MP ET), as 3.11 does"),
                        (("BitsSet", "BitsGet", "BitsOut"), "SetBitmapBits and GetBitmapBits round-trip a bitmap's bytes"),
                        (("DibW", "DibH", "Dib24"), "GetDIBits fills the header and gives 24-bit rows, bottom row first, in true colours"),
                        (("ReSame", "ReSize", "ReKept", "ReTile", "ReHandle", "ReFree"),
                         "GlobalReAlloc that must move a block past 64 KB keeps its handle and its bytes"),
                        (("Int2f1680", "Int2f1684", "Int2f4300"), "INT 2Fh answers the time slice and no VxD, and leaves a call nobody owns"),
                        (("FloodRet", "FloodMono"), "ExtFloodFill on a 1-bit bitmap stops at a border as that bitmap holds it"),
                        (("OleRelease",), "OleRevokeServer calls the server's Release (Paintbrush's Exit waits for it)"),
                        (("OverW", "OverR", "OverB"), "_lwrite and _lread of a buffer running past its block move the full "
                         "count, as 3.1's did (WinBench's disk test)"),
                        (("FreedEs",), "GlobalFree of the block in ES leaves ES 0000, as 3.11's KERNEL did")):
        res.check(f"wincalls.exe: {what}", all(got.get(n) == want[n] for n in names),
                  "; ".join(f"{n}={got.get(n)!r} (want {want[n]!r})" for n in names if got.get(n) != want[n]))
    size = sh(dbg, "stat /home/user/Win16/WINDOWS/OVERRUN.BIN")
    res.check("wincalls.exe: ...and the file holds all 32 bytes", re.search(r"\b32 bytes\b|[Ss]ize:?\s*32\b", size) is not None,
              size[-200:])
    # The size depends on the font, so the two calls are held to each other, and to something.
    res.check("wincalls.exe: GetTextExtentPoint's SIZE is GetTextExtent's answer",
              got.get("Ext") == got.get("ExtPt") and got.get("Ext") not in (None, "00000000"),
              f"Ext={got.get('Ext')} ExtPt={got.get('ExtPt')}")


OPEN_INI ="/home/user/Win16/WINDOWS/OPENDLG.INI"


def open_dialog(dbg, res):
    """opendlg.exe runs GetOpenFileName three times on a template of its own; its hook writes what it saw
    and what came back to OPENDLG.INI (the sample's header says what each key means)."""
    sh(dbg, f"rm {OPEN_INI}")
    sh(dbg, "spawn /bin/w16 /usr/share/w16/opendlg.exe")
    end, text = time.time() + 20, ""
    while time.time() < end and "Ro3=" not in text:
        time.sleep(0.5)
        text = sh(dbg, f"cat {OPEN_INI}")
    got = dict(re.findall(r"^(\w+)=(.*)$", text, re.M))
    want = {"Vis1": "0000", "Ret1": "0000", "Vis2": "0003", "Ret2": "0001", "Ro2": "0001", "Ret3": "0001", "Ro3": "0000"}
    for names, what in ((("Vis1", "Ret1"), "a template's Read Only and Help hidden by OFN_HIDEREADONLY and no OFN_SHOWHELP"),
                        (("Vis2",), "...and shown when the flags ask for them"),
                        (("Ret2", "Ro2"), "Read Only ticked before OK comes back as OFN_READONLY"),
                        (("Ret3", "Ro3"), "Read Only unticked before OK clears OFN_READONLY")):
        res.check(f"opendlg.exe: {what}", all(got.get(n) == want[n] for n in names),
                  "; ".join(f"{n}={got.get(n)!r} (want {want[n]!r})" for n in names if got.get(n) != want[n]))


# --- The Retro Launcher round (2026-11-01): missing calls answered 0 by choice, Run with trace, its INI
# file, a drive's Type and Label, CD-ROM drives in the sidebar ------------------------------------------

FAULT_CONF = "/home/user/.config/win16/usr_share_w16_fault.exe.conf"
FAULT_INI = "/home/user/Win16/WINDOWS/FAULT.INI"
CD_ROOT = "/home/user/W16CD"
OPTIONS_TITLE = "Retro Launcher Options"


def last_of(dbg, name):
    return sh(dbg, f"cat {LAST.format(name)}")


def footer(lines):
    """The newest `layout footer-text L1|L2` the launcher logged, as (l1, l2), or None."""
    got = None
    for ln in lines:
        m = re.search(r": layout footer-text (.*)\|(.*)$", ln)
        if m:
            got = (m.group(1), m.group(2))
    return got


def layout_words(lines, name):
    """The newest `layout NAME ...` line's words after the name, or None."""
    got = None
    for ln in lines:
        m = re.search(r": layout " + re.escape(name) + r" (.*)$", ln)
        if m:
            got = m.group(1)
    return got


def inside(inner, outer, slack=0):
    x, y, w, h = inner
    ox, oy, ow, oh = outer
    return x >= ox - slack and y >= oy - slack and x + w <= ox + ow + slack and y + h <= oy + oh + slack


def overlaps(a, b):
    return a[0] < b[0] + b[2] and b[0] < a[0] + a[2] and a[1] < b[1] + b[3] and b[1] < a[1] + a[3]


def show_launcher(dbg, path, ok):
    """Retro Launcher opened on `path` (--show), and its layout lines until `ok` says they are enough."""
    dbg.logs("retrolauncher", clear=True)
    dbg.send(f"gui spawn {LAUNCHER_BIN} --show {path}")
    if not wait_title(dbg, "Retro Launcher"):
        return None
    return layout_lines(dbg, "retrolauncher", ok, timeout=10.0)


def fault_runs_on(dbg, res, what):
    """fault.exe is up: its right click calls OpenComm, which w16 lacks. Answered 0, it runs on: no
    Application Error box, the window still there. Closed after; True when it ran on."""
    win = poll(lambda: dbg.window(FAULT_TITLE), 10)
    if not win:
        res.check(f"{what}: fault.exe opens", False, f"windows {[w['title'] for w in dbg.windows()]}")
        return False
    dbg.rclick(win["x"] + win["w"] // 2, win["y"] + win["h"] // 2)
    dbg.settle()
    box = poll(lambda: any(w["popup"] for w in dbg.windows()), 3)
    alive = dbg.window(FAULT_TITLE) is not None and not box
    if box:
        # Enter on the Application Error box ends the program.
        dbg.key("0x0a")
        dbg.wait_gone(FAULT_TITLE, 10)
    if dbg.window(FAULT_TITLE):
        dbg.close_window(FAULT_TITLE)
    return alive


def fault_stops(dbg):
    """fault.exe is up: its right click calls OpenComm; the Application Error box, Enter, the end."""
    win = poll(lambda: dbg.window(FAULT_TITLE), 10)
    if not win:
        return False
    dbg.rclick(win["x"] + win["w"] // 2, win["y"] + win["h"] // 2)
    if not poll(lambda: any(w["popup"] for w in dbg.windows()), 6):
        return False
    dbg.key("0x0a")
    return bool(poll(lambda: dbg.window(FAULT_TITLE) is None, 10))


def panel_overflow(res, lines, what):
    """No footer control or link sticks out of the details panel, none overlaps another, and the INI
    file's button sits inside the panel too -- the overflow rule, from the launcher's own layout lines."""
    panel = layout_words(lines, "panel")
    if not panel:
        res.check(f"{what}: the panel reports where it is", False, "no `layout panel` line")
        return
    p = tuple(int(v) for v in panel.split())
    rects = {n: layout_rect(lines, n) for n in ("run", "run-more", "calls", "ini")}
    link = layout_rect(lines, "footer-link")
    if link and link[2]:
        rects["footer-link"] = link
    out = [n for n, r in rects.items() if r and not inside(r, p)]
    res.check(f"{what}: Run, its arrow, the calls button, the INI button and the footer's link all lie "
              "inside the details panel", not out and rects["run"] and rects["run-more"],
              f"panel {p}, outside: {[(n, rects[n]) for n in out]}, rects {rects}")
    names = [n for n in ("run", "run-more", "calls", "footer-link") if rects.get(n)]
    clash = [(a, b) for i, a in enumerate(names) for b in names[i + 1:] if overlaps(rects[a], rects[b])]
    res.check(f"{what}: the footer's controls do not overlap", not clash, f"{clash} {rects}")


def retro_round(dbg, qmp, res):
    for f in (LAST.format("fault"), "/home/user/.local/state/win16/usr_share_w16_fault.exe.trace", FAULT_CONF, FAULT_INI,
              WIN16_CONF):
        sh(dbg, f"rm {f}")

    # 1. The program's own "Missing calls" setting: answered 0, fault.exe runs on, and its record says so.
    sh(dbg, f"write {FAULT_CONF} missing=zero")
    dbg.send("gui spawn /bin/w16 /usr/share/w16/fault.exe")
    ran_on = fault_runs_on(dbg, res, "missing=zero")
    last = last_of(dbg, "fault")
    res.check("missing=zero: OpenComm is answered 0, fault.exe runs on, and its record names the call",
              ran_on and " ended" in last and "zero USER.200 OpenComm" in last, f"ran on {ran_on}, the file {last!r}")

    # 2. The details panel: the Missing calls row, the footer's count and its "which?".
    lines = show_launcher(dbg, "/usr/share/w16/fault.exe", lambda a: footer(a) and layout_rect(a, "panel"))
    foot = footer(lines or [])
    # Its settings are the panel's last rows, below the fold under its calls: scrolled to, as a person would.
    got, pnl, win = None, layout_rect(lines or [], "panel"), dbg.window("Retro Launcher")
    if pnl and win:
        dbg.warp_cursor(qmp, win["content"]["x"] + pnl[0] + pnl[2] // 2, win["content"]["y"] + pnl[1] + pnl[3] // 3)
        dbg.logs("retrolauncher:", clear=True)
        dbg.wheel(-15)
        got = layout_lines(dbg, "retrolauncher", lambda a: layout_rect(a, "missing"), timeout=6.0)
    res.check("the details panel has the program's Missing calls row, scrolled to",
              got is not None and layout_rect(got, "missing") is not None, "no `missing` dropdown")
    res.check("the footer says how many missing calls the last run answered 0, and offers which",
              foot is not None and "1 missing call" in foot[0] and foot[1] == "answered 0 -- which?", f"footer {foot}")
    if lines:
        panel_overflow(res, lines, "after a run that answered 0")
    # A short window, so the panel scrolls: which? brings "Answered 0 last run" to the top.
    # A layout counts only once its panel FITS the short window: a frame drawn before the resize lands
    # logs the tall window's link, below the short one, and the click then hits nothing.
    dbg.logs("retrolauncher:", clear=True)
    dbg.send("gui resize 1000 380")
    win = poll(lambda: (lambda w: w if w and w["content"]["h"] <= 380 else None)(dbg.window("Retro Launcher")), 10)
    fits = lambda a: (lambda p: win and p and p[1] + p[3] <= win["content"]["h"])(layout_rect(a, "panel"))
    lines = layout_lines(dbg, "retrolauncher", lambda a: fits(a) and layout_rect(a, "footer-link")
                         and layout_words(a, "scroll"))
    link = layout_rect(lines, "footer-link")
    if link and link[2] and win and fits(lines):
        win = dbg.window("Retro Launcher") or win   # where it is now, if the WM moved it since
        dbg.logs("retrolauncher:", clear=True)
        dbg.click(win["content"]["x"] + link[0] + link[2] // 2, win["content"]["y"] + link[1] + link[3] // 2)
        lines = layout_lines(dbg, "retrolauncher", lambda a: (layout_words(a, "scroll") or "0 -1").split()[0] != "0")
        sc = [int(v) for v in (layout_words(lines, "scroll") or "0 -1").split()]
        res.check("which? scrolls the panel to the calls answered 0", sc[1] > 0 and sc[0] == sc[1], f"scroll {sc}")
    else:
        res.check("the footer reports its which? link, inside the short window", False,
                  f"link {link}, panel {layout_rect(lines, 'panel')}, window {win and win['content']}")
    dbg.close_window("Retro Launcher")

    # 3. The run card from the File Manager: Run, skipping them -- this once, the setting back to the default.
    sh(dbg, f"rm {FAULT_CONF}")
    sh(dbg, f"rm {LAST.format('fault')}")
    dbg.send(f"gui spawn {LAUNCHER_BIN} /usr/share/w16/fault.exe")
    card = "Run fault.exe?"
    if not wait_title(dbg, card):
        res.check("fault.exe gets the run card", False, f"windows {[w['title'] for w in dbg.windows()]}")
    else:
        w = poll(lambda: (lambda d: d if "run-alt" in d and "run" in d else None)(dbg.widgets(card)), 6) or {}
        cw = dbg.window(card)["content"]
        alt, run = w.get("run-alt"), w.get("run")
        rect = lambda r: (r["x"], r["y"], r["w"], r["h"])
        body = (0, 0, cw["w"], cw["h"])
        res.check("the run card offers Run, skipping them beside Run, inside the card",
                  alt is not None and run is not None and alt["x"] + alt["w"] <= run["x"]
                  and inside(rect(alt), body) and inside(rect(run), body), f"widgets {w}, card {cw}")
        if alt:
            dbg.click(alt["screen"]["x"] + alt["w"] // 2, alt["screen"]["y"] + alt["h"] // 2)
            ran_on = fault_runs_on(dbg, res, "Run, skipping them")
            last = last_of(dbg, "fault")
            res.check("Run, skipping them runs fault.exe with OpenComm answered 0, its own setting untouched",
                      ran_on and "zero USER.200 OpenComm" in last and "missing" not in sh(dbg, f"cat {FAULT_CONF}"),
                      f"ran on {ran_on}, the file {last!r}")
        if dbg.window(card):
            dbg.close_window(card)

    # 4. The split Run button: its menu above it, Run with trace, and Open the trace after the stop.
    sh(dbg, f"rm {LAST.format('fault')}")
    lines = show_launcher(dbg, "/usr/share/w16/fault.exe", lambda a: layout_rect(a, "run-more") and footer(a))
    win = dbg.window("Retro Launcher")
    more, run = layout_rect(lines or [], "run-more"), layout_rect(lines or [], "run")
    res.check("Run is a split button: Run and its arrow side by side, a pixel apart",
              more is not None and run is not None and more[0] == run[0] + run[2] + 1 and more[1] == run[1],
              f"run {run} arrow {more}")
    if more and win:
        c = win["content"]
        dbg.logs("retrolauncher:", clear=True)
        dbg.click(c["x"] + more[0] + more[2] // 2, c["y"] + more[1] + more[3] // 2)
        lines = layout_lines(dbg, "retrolauncher", lambda a: layout_rect(a, "runmenu.item 0 2") is not None)
        items = [layout_rect(lines, f"runmenu.item 0 {i}") for i in range(3)]
        res.check("the arrow opens Run, Run with trace and Run, skipping missing calls, above the button",
                  all(items) and items[2][1] + items[2][3] <= run[1], f"items {items} run {run}")
        if items[1]:
            dbg.click(c["x"] + items[1][0] + items[1][2] // 2, c["y"] + items[1][1] + items[1][3] // 2)
            stopped = fault_stops(dbg)
            last = last_of(dbg, "fault")
            trace = sh(dbg, "cat /home/user/.local/state/win16/usr_share_w16_fault.exe.trace")
            res.check("Run with trace writes the trace and the record names it and the call that stopped it",
                      stopped and "missing USER.200 OpenComm" in last and
                      "trace /home/user/.local/state/win16/usr_share_w16_fault.exe.trace" in last and "USER.200" in trace,
                      f"stopped {stopped}, the record {last!r}, trace {trace[:120]!r}")
            dbg.logs("retrolauncher:", clear=True)
            dbg.send("gui resize 1200 640")
            lines = layout_lines(dbg, "retrolauncher",
                                 lambda a: footer(a) and footer(a)[1] == "Open the trace" and layout_rect(a, "footer-link"))
            foot = footer(lines)
            res.check("after the stop the footer says why, and offers Open the trace",
                      foot is not None and "OpenComm" in foot[0] and foot[0].startswith("Stopped")
                      and foot[1] == "Open the trace", f"footer {foot}")
            panel_overflow(res, lines, "after a stop with a trace")
            link, win = layout_rect(lines, "footer-link"), dbg.window("Retro Launcher")
            if link and link[2] and win:
                # The stop's "closed unexpectedly" card sits over the footer's corner until it times out.
                poll(lambda: not dbg.state().get("notice"), 20)
                before = {w["title"] for w in dbg.windows()}
                dbg.click(win["content"]["x"] + link[0] + link[2] // 2, win["content"]["y"] + link[1] + link[3] // 2)
                # The title asserted, not any new window: one is "Client" until its app names it.
                fresh = lambda: {w["title"] for w in dbg.windows()} - before
                new = poll(lambda: {t for t in fresh() if "Log" in t}, 20) or fresh()
                res.check("Open the trace opens it in Log Viewer", any("Log" in t for t in new), f"new windows {new}")
                for t in new:
                    dbg.close_window(t)
    dbg.close_window("Retro Launcher")

    # 5. Its INI file: None yet and Make one..., which makes it and opens Notepad; then its first lines.
    # The button's rect and the file's words are both `layout ini` lines: wait until the words are the last of them.
    lines = show_launcher(dbg, "/usr/share/w16/fault.exe",
                          lambda a: (layout_words(a, "ini") or "").startswith(("none ", "found ")) and layout_rect(a, "ini"))
    ini, btn, win = layout_words(lines or [], "ini"), layout_rect(lines or [], "ini"), dbg.window("Retro Launcher")
    res.check("its INI file: C:\\WINDOWS\\FAULT.INI, none yet", ini == "none C:\\WINDOWS\\FAULT.INI|None yet", f"{ini!r}")
    if btn and win:
        before = {w["title"] for w in dbg.windows()}
        dbg.click(win["content"]["x"] + btn[0] + btn[2] // 2, win["content"]["y"] + btn[1] + btn[3] // 2)
        # Notepad opens as "untitled" and names the file once it is read:
        # polled on the title asserted, not on any new window.
        opened = lambda: {t for t in {w["title"] for w in dbg.windows()} - before
                          if "FAULT.INI" in t or "Notepad" in t}
        new = poll(opened, 10) or ({w["title"] for w in dbg.windows()} - before)
        made = "FAULT.INI" in sh(dbg, "ls /home/user/Win16/WINDOWS")
        res.check("Make one... makes FAULT.INI in C:\\WINDOWS and opens it in Notepad",
                  made and any("FAULT.INI" in t or "Notepad" in t for t in new), f"made {made}, new windows {new}")
        for t in new:
            dbg.close_window(t)
    dbg.close_window("Retro Launcher")
    sh(dbg, f"write {FAULT_INI} [Fault]")
    sh(dbg, f"append {FAULT_INI} Key=1")
    lines = show_launcher(dbg, "/usr/share/w16/fault.exe", lambda a: (layout_words(a, "ini") or "").startswith("found"))
    ini = layout_words(lines or [], "ini")
    res.check("...and once it is there, its first lines", ini == "found C:\\WINDOWS\\FAULT.INI|2 lines -- [Fault] Key=1",
              f"{ini!r}")
    dbg.close_window("Retro Launcher")

    # 6. A CD-ROM drive: its own row under Windows 3.x in the sidebar, the program in its subfolder listed there.
    sh(dbg, f"mkdir {CD_ROOT}")
    sh(dbg, f"mkdir {CD_ROOT}/APP")
    sh(dbg, f"cp /usr/share/w16/hello.exe {CD_ROOT}/APP/HELLO.EXE")
    sh(dbg, f"write {WIN16_CONF} drive_d={CD_ROOT}")
    sh(dbg, f"append {WIN16_CONF} cd_drives=D")
    sh(dbg, f"append {WIN16_CONF} label_d=DKTEST")
    # Windows 3.x, All Windows programs, Samples, Win16, D: (row 4), then MS-DOS, All DOS programs, DOS samples --
    # once checked: DOS samples waits in neither section until its .EXE is known.
    lines = show_launcher(dbg, "/usr/share/w16/fault.exe", lambda a: layout_int(a, "folders.rows") == 8)
    rows, row_h = layout_int(lines or [], "folders.rows"), layout_int(lines or [], "folders.row_h") or 0
    res.check("a CD-ROM drive gets its own row under Windows 3.x", rows == 8, f"rows {rows}")
    side = dbg.widgets("Retro Launcher").get("folders")
    if side and row_h and rows == 8:
        dbg.logs("retrolauncher:", clear=True)
        dbg.click(side["screen"]["x"] + 40, side["screen"]["y"] + row_h * 4 + row_h // 2)
        got = poll(lambda: [ln for ln in dbg.logs("retrolauncher: folder:", clear=False)], 6) or []
        res.check("...listing the program in its subfolder", any("1 of 1 programs, selected HELLO.EXE" in ln for ln in got),
                  f"log {got}")
    dbg.close_window("Retro Launcher")
    # w16 sees the label set for it.
    sh(dbg, "rm /home/user/w16trace.txt")
    dbg.send("gui spawn /bin/w16 --trace /home/user/w16trace.txt /usr/share/w16/hello.exe")
    if poll(lambda: dbg.window(HELLO_TITLE), 10):
        dbg.close_window(HELLO_TITLE)
    out = sh(dbg, "cat /home/user/w16trace.txt")
    res.check("w16 names drive D: a CD-ROM labelled as label_d says", f"drive D: {CD_ROOT} (CD-ROM), labelled DKTEST" in out,
              f"trace head {out[:300]!r}")

    # 7. Options: General's "When a call is missing"; Drives' Type and Label, saved on OK. The Options
    # window is the launcher's second window: what is in it is in its layout lines, not `gui widgets`.
    sh(dbg, f"write {WIN16_CONF} drive_d={CD_ROOT}")
    lines = show_launcher(dbg, "/usr/share/w16/fault.exe", lambda a: footer(a) is not None) or []
    win = dbg.window("Retro Launcher")
    # REOPENED AT ITS REMEMBERED 1200 x 640, a resize to it lays nothing out again: its first layout
    # is the answer (waiting for a new one failed every run the size was already that).
    if not (win and (win["content"]["w"], win["content"]["h"]) == (1200, 640) and layout_rect(lines, "toolbar.button 9")):
        dbg.send("gui resize 1200 640")
        lines = layout_lines(dbg, "retrolauncher", lambda a: layout_rect(a, "toolbar.button 9") is not None)
    b, win = layout_rect(lines, "toolbar.button 9"), dbg.window("Retro Launcher")
    if not b or not win:
        res.check("the toolbar reports its Options button", False, f"{b} {win}")
        dbg.close_window("Retro Launcher")
        return
    dbg.logs("retrolauncher options", clear=True)
    dbg.click(win["content"]["x"] + b[0] + b[2] // 2, win["content"]["y"] + b[1] + b[3] // 2)
    opt = layout_lines(dbg, "retrolauncher options", lambda a: layout_rect(a, "missing") and layout_rect(a, "pages"))
    res.check("Options > General has When a call is missing",
              layout_rect(opt, "missing") is not None,
              f"{len(opt)} layout lines")
    ow = dbg.window(OPTIONS_TITLE)
    nav, rh = layout_rect(opt, "pages"), layout_int(opt, "pages.row_h")
    if not ow or not nav or not rh:
        res.check("the Options window reports its pages", False, f"{ow} {nav} {rh}")
        dbg.close_window("Retro Launcher")
        return
    oc = ow["content"]
    at = lambda r, fx=0.5: (oc["x"] + r[0] + int(r[2] * fx), oc["y"] + r[1] + r[3] // 2)
    dbg.click(oc["x"] + nav[0] + 20, oc["y"] + nav[1] + rh * 4 + rh // 2)        # Drives, the fifth row (after Sound)
    opt = layout_lines(dbg, "retrolauncher options", lambda a: layout_rect(a, "drive-type") and layout_rect(a, "drive-table"))
    ty, lb, table = layout_rect(opt, "drive-type"), layout_rect(opt, "drive-label"), layout_rect(opt, "drive-table")
    res.check("Options > Drives has the selected drive's Type and Label under the list",
              ty is not None and lb is not None and table is not None and ty[1] > table[1] + table[3],
              f"type {ty} label {lb} table {table}")
    trow, thead = layout_int(opt, "drive-table.row_h"), layout_int(opt, "drive-table.header_h")
    if ty and table and trow and thead:
        dbg.click(oc["x"] + table[0] + 40, oc["y"] + table[1] + thead + trow + trow // 2)   # D:, the second row
        opt = layout_lines(dbg, "retrolauncher options", lambda a: layout_rect(a, "drive-type") is not None)
        ty, lb, ok = layout_rect(opt, "drive-type"), layout_rect(opt, "drive-label"), layout_rect(opt, "ok")
        dbg.click(*at(ty, 0.75))                                                 # CD-ROM
        dbg.click(*at(lb, 0.1))
        for ch in "dk1":
            dbg.key(ch, settle=False)
        dbg.settle()
        if ok:
            dbg.click(*at(ok))
        closed = poll(lambda: dbg.window(OPTIONS_TITLE) is None, 6)
        said = [ln for ln in dbg.logs("retrolauncher options:", clear=False) if ": layout " not in ln]
        now = (dbg.window(OPTIONS_TITLE) or {}).get("content")
        # The file may land after the window goes: polled on what is asserted.
        saved = lambda c: "cd_drives=D" in c and "label_d=DK1" in c
        conf = poll(lambda: (lambda c: c if saved(c) else None)(sh(dbg, f"cat {WIN16_CONF}")), 6) \
            or sh(dbg, f"cat {WIN16_CONF}")
        res.check("OK saves D:'s Type and Label: cd_drives=D, label_d=DK1",
                  "cd_drives=D" in conf and "label_d=DK1" in conf,
                  f"the file {conf!r}; type {ty} label {lb} ok {ok}; closed {closed}, said {said[-6:]}; origin {(oc['x'], oc['y'])} now {now and (now['x'], now['y'])}")
    if dbg.window(OPTIONS_TITLE):
        dbg.close_window(OPTIONS_TITLE)
    dbg.close_window("Retro Launcher")
    for f in (WIN16_CONF, FAULT_INI, FAULT_CONF, "/home/user/w16trace.txt"):
        sh(dbg, f"rm {f}")

NEEDS_TITLE = "Runtime test needs a file"
NEEDS_DLL = "/home/user/Win16/WINDOWS/SYSTEM/VBRUN300.DLL"
CHOOSE_TITLE = "Choose VBRUN300.DLL"


def choose_in_chooser(dbg, path):
    """Types `path` into the open file chooser's name field and presses Enter (hexview_test's way)."""
    def name_rect():
        for ln in reversed(dbg.logs("filedialog: layout name ", clear=False)):
            try:
                return tuple(int(p) for p in ln.split()[-4:])
            except ValueError:
                return None
        return None
    rect, dlg = poll(name_rect, 8, 0.3), dbg.window(CHOOSE_TITLE)
    if not rect or not dlg:
        return False
    dbg.click(dlg["content"]["x"] + rect[0] + rect[2] // 2, dlg["content"]["y"] + rect[1] + rect[3] // 2)
    for ch in path:
        dbg.key(hex(ord(ch)), settle=False)
    dbg.key("0x0a")
    return True


def needdll_widgets(dbg, want="needdll_cancel", t=8.0):
    """The "needs a file" window's controls from its layout log (a secondary window of a client with no
    toplevel reports no widget map), as widgets() gives them: content rect plus `screen`."""
    def look():
        win = dbg.window(NEEDS_TITLE)
        got = {}
        for ln in dbg.logs("needdll: layout ", clear=False):
            parts = ln.split("needdll: layout ", 1)[1].split()
            if len(parts) == 5 and win:
                x, y, w, h = (int(v) for v in parts[1:])
                got[parts[0]] = {"x": x, "y": y, "w": w, "h": h,
                                 "screen": {"x": win["content"]["x"] + x, "y": win["content"]["y"] + y}}
        return got if want in got else None
    return poll(look, t, 0.3) or {}


def centre(w):
    return w["screen"]["x"] + w["w"] // 2, w["screen"]["y"] + w["h"] // 2


def button_px(im, w, frac=10):
    """A button's face, off its label and its rounded corners: a few pixels in from the left, mid-height."""
    return im.getpixel((w["screen"]["x"] + max(4, w["w"] // frac), w["screen"]["y"] + w["h"] // 2))


def missing_dll(dbg, qmp, res):
    """A DLL the program cannot start without: w16 asks for it, the launcher says so before a run."""
    sh(dbg, f"rm {NEEDS_DLL}")
    check = sh(dbg, "w16 --check /usr/share/w16/needsvb.exe")
    res.check("w16 --check names the missing runtime: `needs VBRUN300.DLL Visual Basic 3.0 runtime`",
              "needs VBRUN300.DLL Visual Basic 3.0 runtime" in check,
              f"{[ln for ln in check.splitlines() if not ln.startswith(('icon', '0', 'f'))][:12]}")

    # --- w16's own dialog: Cancel ends it --------------------------------------------------------------
    dbg.logs("w16:", clear=True)
    dbg.logs("needdll:", clear=True)
    dbg.send("gui spawn /bin/w16 /usr/share/w16/needsvb.exe")
    up = wait_title(dbg, NEEDS_TITLE, 15)
    res.check("w16 asks for the file in a window of its own: 'Runtime test needs a file'", up,
              f"windows {[w['title'] for w in dbg.windows()]}")
    if up:
        w = needdll_widgets(dbg)
        im = shot(qmp, os.path.join(TMP, "w16_needdll.png"))
        head, ch, ca = w.get("needdll_head"), w.get("needdll_choose"), w.get("needdll_cancel")
        ink = head and min(sum(im.getpixel((x, y))) for x in range(head["screen"]["x"], head["screen"]["x"] + head["w"])
                           for y in range(head["screen"]["y"], head["screen"]["y"] + head["h"]))
        res.check("...and it is DRAWN: its heading has dark ink, Choose file... a face Cancel has not",
                  head and ch and ca and ink is not None and ink < 200 and button_px(im, ch) != button_px(im, ca),
                  f"head {head} ink {ink} choose {ch and button_px(im, ch)} cancel {ca and button_px(im, ca)}")
        res.check("...and logs what it asked for", any("w16: needs VBRUN300.DLL: asked" in ln for ln in dbg.logs("w16:", clear=False)),
                  f"{dbg.logs('w16:', clear=False)[-4:]}")
        if ca:
            dbg.click(*centre(ca))
        gone = poll(lambda: dbg.window(NEEDS_TITLE) is None and "w16" not in sh(dbg, "ps"), 10, 0.3)
        res.check("Cancel ends w16, the window gone and no w16 running", gone,
                  f"windows {[x['title'] for x in dbg.windows()]}")

    # --- Choose file...: a file that is no DLL is refused, rtstub.dll is copied and the program starts ---
    dbg.logs("w16:", clear=True)
    dbg.logs("needdll:", clear=True)
    dbg.send("gui spawn /bin/w16 /usr/share/w16/needsvb.exe")
    ch = wait_title(dbg, NEEDS_TITLE, 15) and needdll_widgets(dbg, "needdll_choose").get("needdll_choose")
    if ch:
        dbg.click(*centre(ch))
        ok = wait_title(dbg, CHOOSE_TITLE) and choose_in_chooser(dbg, "/usr/share/w16/hello.exe")
        refused = ok and poll(lambda: any("w16: refused /usr/share/w16/hello.exe" in ln
                                          for ln in dbg.logs("w16:", clear=False)), 8, 0.3)
        res.check("Choose file... on a program, not a DLL: refused, said in the dialog, nothing copied",
                  refused and dbg.window(NEEDS_TITLE) is not None and "VBRUN300" not in sh(dbg, "ls /home/user/Win16/WINDOWS/SYSTEM"),
                  f"chooser {ok} log {dbg.logs('w16:', clear=False)[-3:]}")
        poll(lambda: dbg.window(CHOOSE_TITLE) is None, 5, 0.2)
        dbg.click(*centre(ch))
        ok = wait_title(dbg, CHOOSE_TITLE) and choose_in_chooser(dbg, "/usr/share/w16/rtstub.dll")
        started = ok and wait_title(dbg, "Runtime test", 15)
        res.check("Choose file... on rtstub.dll: copied to C:\\WINDOWS\\SYSTEM as VBRUN300.DLL, and the program starts",
                  started and dbg.window(NEEDS_TITLE) is None and "VBRUN300.DLL" in sh(dbg, "ls /home/user/Win16/WINDOWS/SYSTEM"),
                  f"chooser {ok} windows {[x['title'] for x in dbg.windows()]} log {dbg.logs('w16:', clear=False)[-3:]}")
        dbg.close_window("Runtime test")
    else:
        res.check("w16 asks again for the Choose file... run", False, f"windows {[w['title'] for w in dbg.windows()]}")
    poll(lambda: "w16" not in sh(dbg, "ps"), 10, 0.3)

    # --- Retro Launcher: the row, Run greyed, Add file... ------------------------------------------------
    sh(dbg, f"rm {NEEDS_DLL}")
    dbg.logs("retrolauncher:", clear=True)
    dbg.send(f"gui spawn {LAUNCHER_BIN} --show /usr/share/w16/needsvb.exe")
    if not wait_title(dbg, "Retro Launcher"):
        res.check("Retro Launcher opens on needsvb.exe", False, "")
        return
    dbg.send("gui resize 1100 640")
    want = "needs 1 VBRUN300.DLL run greyed|Needs VBRUN300.DLL, the Visual Basic 3.0 runtime. SaunaOS does not include it."
    lines = layout_lines(dbg, "retrolauncher", lambda a: any(want in ln for ln in a), 20)
    res.check("the panel says what it needs, and Run is greyed: " + want.split("|")[1],
              any(want in ln for ln in lines), f"{[ln for ln in lines if 'layout needs' in ln][-2:]}")
    # The map for THIS size: the window reopens at its remembered width, and that map holds add-file
    # too, at a place the 1100-wide frame does not draw it. The window's size changes before the
    # client's new map arrives, so the map's own width is what says which one it is: the status bar
    # spans the window.
    def sized():
        m = dbg.widgets("Retro Launcher")
        return m if "add-file" in m and m.get("status", {}).get("w") == 1100 else None
    w = dbg.wait_widget("Retro Launcher", "add-file") and (poll(sized, 6) or dbg.widgets("Retro Launcher"))
    add, run = (w or {}).get("add-file"), (w or {}).get("run")
    im = shot(qmp, os.path.join(TMP, "w16_launcher_needs.png"))
    accent = add and button_px(im, add)
    res.check("...drawn so: Add file... is the accent, Run is not", add and run and button_px(im, run) != accent,
              f"add {add} {accent} run {run} {run and button_px(im, run)}")
    if add:
        dbg.click(*dbg.widget_center("add-file", "Retro Launcher"))
        ok = wait_title(dbg, CHOOSE_TITLE) and choose_in_chooser(dbg, "/usr/share/w16/rtstub.dll")
        copied = ok and poll(lambda: any("add file /usr/share/w16/rtstub.dll as /home/user/Win16/WINDOWS/SYSTEM/VBRUN300.DLL: copied"
                                         in ln for ln in dbg.logs("retrolauncher:", clear=False)), 8, 0.3)
        res.check("Add file... copies the file chosen into C:\\WINDOWS\\SYSTEM as VBRUN300.DLL", copied,
                  f"chooser {ok} {dbg.logs('retrolauncher: add', clear=False)[-2:]}")
        dbg.send("gui resize 1100 641")          # a fresh frame, so the layout is reported again
        lines = layout_lines(dbg, "retrolauncher", lambda a: any("layout needs 0 - run enabled" in ln for ln in a), 15)
        # The map comes over another wire than the log, after the draw: waited for on what is asserted.
        ready = lambda m: m if "run" in m and "add-file" not in m else None
        w = poll(lambda: ready(dbg.widgets("Retro Launcher")), 6) or dbg.widgets("Retro Launcher")
        res.check("...then the row goes and Run is enabled", any("layout needs 0 - run enabled" in ln for ln in lines)
                  and "add-file" not in w, f"{[ln for ln in lines if 'layout needs' in ln][-2:]} widgets {sorted(w)}")
        im = shot(qmp, os.path.join(TMP, "w16_launcher_ready.png"))
        run = w.get("run")
        res.check("...and Run is drawn in the accent again", run and button_px(im, run) == accent,
                  f"run {run and button_px(im, run)} accent {accent}")
    dbg.close_window("Retro Launcher")
    sh(dbg, f"rm {NEEDS_DLL}")


def main():
    global TMP
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--logs", default=None)
    ap.add_argument("--tmp", default=tempfile.gettempdir(), help="where screendumps go")
    ap.add_argument("--only", default=None, help="run just these checks, comma-separated (shapes,own_cursor)")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "w16_gui_test")
    TMP = args.tmp
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    # The programs' own files' folder, which w16 makes only at a first save;
    # made as the desktop's account, so the app can still write in it.
    dbg.as_user("mkdir -p /home/user/.config/win16")
    checks = [("gdi_checks", None), ("fault", lambda: fault(dbg, res)), ("settings", lambda: settings(dbg, qmp, res)),
              ("screen_effect", lambda: screen_effect(dbg, qmp, res)),
              ("launcher", lambda: launcher(dbg, res)), ("calls", lambda: calls(dbg, res)),
              ("capture_cursor", lambda: capture_cursor(dbg, qmp, res)),
              ("drives_and_folders", lambda: drives_and_folders(dbg, res)),
              ("from_file_manager", lambda: from_file_manager(dbg, qmp, res)),
              ("panel_and_options", lambda: panel_and_options(dbg, qmp, res)), ("sound_page", lambda: sound_page(dbg, res)),
              ("why_link", lambda: why_link(dbg, res)), ("dialogs", lambda: dialogs(dbg, qmp, res)),
              ("coprocessor", lambda: coprocessor(dbg, qmp, res)), ("calls_answered", lambda: calls_answered(dbg, res)),
              ("open_dialog", lambda: open_dialog(dbg, res)), ("probe", lambda: probe(dbg, res)),
              ("shapes", lambda: shapes(dbg, qmp, res, TMP)), ("own_cursor", lambda: own_cursor(dbg, qmp, res, TMP)),
              ("popup_window", lambda: popup_window(dbg, qmp, res, TMP)),
              ("fullscreen", lambda: fullscreen(dbg, qmp, res, TMP)),
              ("peek_idle", lambda: peek_idle(dbg, res)),
              ("mdi", lambda: mdi(dbg, qmp, res, TMP)), ("groups", lambda: groups(dbg, res)),
              ("placed_popup", lambda: placed_popup(dbg, qmp, res, TMP)),
              ("byte_aligned", lambda: byte_aligned(dbg, res)),
              ("fullwin", lambda: fullwin(dbg, qmp, res, TMP)), ("ownact", lambda: ownact(dbg, qmp, res, TMP)),
              ("menukeys", lambda: menukeys(dbg, qmp, res, TMP)),
              ("menuwrap", lambda: menuwrap(dbg, qmp, res, TMP)),
              ("busy_draw", lambda: busy_draw(dbg, qmp, res, TMP)),
              ("dialog_hide", lambda: dialog_hide(dbg, qmp, res, TMP)),
              ("syscolor_erase", lambda: syscolor_erase(dbg, qmp, res, TMP)),
              ("combo_height", lambda: combo_height(dbg, qmp, res, TMP)),
              ("border_rects", lambda: border_rects(dbg, qmp, res, TMP)),
              ("mci", lambda: mci(dbg, qmp, res, TMP)),
              ("colours16", lambda: colours16(dbg, qmp, res, TMP)),
              ("jit_picture", lambda: jit_picture(dbg, qmp, res, TMP)),
              ("retro_round", lambda: retro_round(dbg, qmp, res)),
              ("missing_dll", lambda: missing_dll(dbg, qmp, res))]
    only = set(args.only.split(",")) if args.only else None
    if only and only - {n for n, _ in checks}:
        sys.exit(f"w16_gui_test: no such check: {', '.join(sorted(only - {n for n, _ in checks}))}")
    try:
        for name, fn in checks:
            if only and name not in only:
                continue
            if fn is None:
                win = gdi_checks(dbg, qmp, res, TMP)
                if win:
                    window_controls(dbg, qmp, res, win)
            else:
                fn()
    finally:
        dbg.close()
    print(f"\nw16_gui_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print(f"  FAILED: {f}")
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
