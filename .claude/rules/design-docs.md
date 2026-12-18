---
paths:
  - "kernel/**"
  - "userland/**"
---

# Design documents

Moved verbatim from the root CLAUDE.md (2026-10-23); it loads only when a matching file is read or edited.

**Design documents (all in `docs/design/`, listed by status in its generated `README.md`) -- read the one for the area first**; each carries
the finding that decides the scope, several the case AGAINST:
`query-design.md` (BUILT), `errno-design.md`, `libc-design.md` (tolibc,
BUILT -- before libc-shaped work), `tree-design.md` (the source tree by role, manifests, named libraries,
stages 1-5 BUILT -- before moving a directory, adding a component or
placing a module in a library),
`cc-design.md` (an on-OS `cc`,
stages 0 (the SDK), 1 (the host cross toolchain), 2 (C++ cross-built: g++, libstdc++), 3 (GCC on the machine, `make native-toolchain`) and 4 (GNU make on the machine) BUILT, DYNAMIC BY DEFAULT since 2026-11-17, GCC chosen for C++ -- before compiler/SDK/C++ work, and before believing the roadmap's
"out of scope" line covers it), `umdf-design.md` (a driver as a
process, PLANNED -- IOMMU-less DMA buys crash isolation, NOT
containment), `dynlink-design.md`, `signals-design.md` (signals, TTY and
job control are ONE problem), `blocking-design.md` (stages 1-3 BUILT --
before `switch_to()`, `block_common()` or `FS_OP()`),
`fslock-design.md` (stages 0-4a and 5 BUILT, 5d's evidence on the ASUS, KVM and the X99's NVMe -- before tfs3's journal, its scratch state or a
caller sleeping under the fs lock), `smp-design.md` (stages 1-6 BUILT -- the APs started, the ticket lock, call IPI and kernel lock, the TLB shootdown, processes on every core BY DEFAULT 2026-11-20; stage 7, splitting the lock: `lockstat`, a per-core guard and heap/frame spinlocks BUILT 2026-11-21, then MPSAFE syscall rows and the clock page the same day, then the run-queue lock and an AP's lock-free scheduler events, then (2026-11-22) the descriptor tables' locks and a lock-free `lseek`, then a lock-free park and a pipe's `read`/`write`, then a ramfs file's `read`/`write` (trylocked, the mount table in a sequence count), then a per-core bounce buffer for the lock-free calls, then (2026-11-23) a ready list and the wait channels on hashed chain locks, then per-core run queues (2b: a queue per core, idle steal, a balancer, no global scheduler lock), then (2026-11-30) a disk file's cached read with the mount's lock SHARED (`read_range_nowait()`, the disk cache on its own lock), then (2026-12-01) `fs_generation_of` from the directory-attribute cache --
before a module-level buffer anything a syscall reaches uses),
`app-commands-design.md` (one `on_command` for buttons, menus, toolbars and shortcuts, `accel=` binding its key, and a `newapp` generator; stages 1 (`on_command`, bound accels, Log Viewer), 1b (standard commands, `std=`, the toolkit's About and shortcut list), 2 (`tools/dev/newapp.py`) and 3 (`ui/uui_document.h`: a document app's title, Save and "Save changes?"; Notepad, Paint, Theme Editor) BUILT 2026-12-18, then Recent files (`ui/uui_recent.h`, `std=recent`, the system's list by app) the same day -- before `uapp_desc`'s callbacks, accelerators, a new app's skeleton, a document app's saving and closing, or a Recent files menu), `procmon-design.md` (Process Monitor: the monitor ring, `uui_filterbar`, the app; stages 1-3 -- the ring, the filter bar, the app (`userland/apps/system/procmon/`) -- BUILT 2026-12-01 -- before `pmon.c`, `SYS_PMON`, `base/upmon.h`, the app or a new syscall-boundary hook), `lockdep-design.md` (lock-order checking, `option lockdep`: classes, a
learned order graph, irq-safety, BUILT 2026-11-21 -- before a new lock,
a lock inside a struct, or nesting two of one kind),
`modules-design.md`, `aml-design.md` (the ACPI namespace walk, stages
0-2 BUILT, deleted in 4d; stage 4 -- method execution by a vendored uACPI -- 4a BUILT
2026-11-28 (vendored 7.0.0, loaded by `kacpid`, ON BY DEFAULT since 2026-11-29, `acpi=noaml` off), 4b (the
embedded controller) and 4c (the power button and S5 after `_PTS`) BUILT the
same day, 4e's batteries, AC adapter and lid (`uacpi_supply.c`) BUILT the same day, then thermal zones, coretemp, passive cooling and the `_PRW` wake set with the runtime GPEs (`uacpi_thermal.c`, `uacpi_wake.c`, `cputherm.c`), and 4d -- `_PRT` evaluated, INTx attached once the namespace is up (`pci_intx_request()`), `aml.c` and `acpi_prt.c` deleted -- BUILT 2026-11-29 -- before any AML, embedded-controller, battery,
power-off or `kernel/third_party/` work), `update-design.md`, `software-design.md` (optional components + the Software app, stages 1-5 BUILT, and the installer's Software step -- before upd.c component work, `base/ucomponent.h`, the app, or what `base/uinstall.h` copies), `rootfs-design.md`,
`winserver-ring3-design.md` (stages 0-1 BUILT -- before
`kernel/proc/win_*.c`), `kdebug-design.md` (the GDB stub: serial BUILT,
the network BUILT, on QEMU's e1000 and on real r8169s -- the Lenovo,
the desktop),
`sdl-design.md` (SDL3 + sdl2-compat as the platform layer for ported
programs, SaunaOS an SDL private platform; stages 0-4 BUILT 2026-11-17, stage 4 ScummVM (`make scummvm`) --
before `userland/third_party/sdl3/`, SDL's drivers, `uui_datacard`, or a port that
wants SDL), `netstack-design.md` (the network stack in ring 3, PLANNED -- before
socket or `kernel/net/` work), `trace-design.md` (`strace` decoding in
ring 3 and a debugger's stop, stages 1-3 BUILT; the kernel EVENT ring
(`ktrace.h`, `/bin/trace`) BUILT 2026-11-21 -- before `strace.c`,
`ptrace`, `ktrace.c` or a new trace point), `input-policy-design.md` (keymaps in the compositor, the pointer
kept, stages 1 and 3 BUILT -- before `keyboard_layout.c` or `WIN_EV_RAW_KEY`
work), `w16-design.md` (16-bit Windows programs on an emulated CPU, stages 0-3
BUILT, stage 4 -- the user's own programs -- ongoing, with the side-by-side
comparison against real 3.11 -- before NE or `userland/utils/w16/` work), `dos-design.md` (DOS programs and games on w16's CPU, NTVDM's shape, inside w16; its dated "as built" sections are in `docs/design/dos-design/` by topic, each title indexed in `dos-design.md` -- routed 2026-12-01, its choices made 2026-12-02, stage 0 (real mode, MZ/.COM, the PSP, INT 21h basics, the text window) BUILT 2026-12-02, stage 1 (the keyboard, the PIT and PIC on an instruction clock, the JFT and files through `dosfs16.c`) BUILT 2026-12-03, stage 1b (EXEC, our COMMAND.COM in `command16.c`, .BAT files, pipes, `w16 --prompt` and the Start menu's DOS Prompt) BUILT the same day, stage 2 (CGA, EGA and VGA graphics: `vgacard16.c`, planar memory through `cpu16`'s mmio window, the 4:3 picture) BUILT the same day, the FCB calls and TRUENAME (`fcb16.c`) the same day, the mouse (`mouse16.c`: INT 33h, the PS/2 BIOS, a real slave PIC, seamless with Ctrl+F10's lock) the same day, stage 3's sound (`sb16.c`, `dma16.c`, `audio16.c`: an SB16, two 8237s, the PC speaker, Nuked-OPL3 behind `media/uopl.h`) BUILT 2026-12-04, VESA (`vbe16.c`: VBE 2.0, video memory one shm object mapped as the bank and the linear frame buffer) the same day, DOS/32A and PMODE/W through real mode that looks like EMM386's V86 mode (the `dos_manager` setting) 2026-12-06, stage 6 (real-mode code translated) the same day, snapshots (`dossnap16.c`: the whole machine saved and restored exactly, the Ctrl+F6 overlay) 2026-12-07 -- before MZ, real mode in `cpu16`, a DOS interrupt or device, the VGA, the shell, a snapshot, or DOS in Retro Launcher), `linux-port-design.md` (w16, the DOS layer and Retro Launcher on Linux through an `rt/sys.h` shim and a host compositor, PLANNED 2026-12-03, nothing chosen -- before a host build of a SaunaOS program or a second platform under `libui`), `voodoo-design.md` (a 3dfx Voodoo Graphics for DOS Glide games: the SST-1 emulated in w16's own C, the game's glide2x.ovl driving it; stage 1 -- the card on a PCI bus, its 16 MB window as `cpu16`'s second device window, Glide's start-up, the picture, and the `nodpmi` memory manager -- BUILT 2026-12-11, stages 2 and 3 -- triangles (`voodoo16_raster.c`) and the TMU (`voodoo16_tmu.c`), Tomb Raider's title and demo drawn -- the same day, stage 4 (a render thread, a helper for big triangles, `voodoo-replay`) 2026-12-12, the pixel loop compiled per mode (`voodoo16_modes.h`) the same day -- before `voodoo16*.c`, `pci16.c`, `cpu16`'s device windows or a DOS 3D game), `w16-jit-design.md` (translating w16's protected-mode code, and W^X executable memory with `mprotect()` first; stage 0 (`SYS_MPROTECT`, W^X, `prot_exec`) and stage 1 (blocks, lazy flags, call-outs) BUILT, stage 3's 16-bit code (segments read at run time through `c->jseg`) and a block looping on itself BUILT 2026-12-04, stage 2's chaining (patched direct exits, a jump cache for indirect ones, port I/O called out) BUILT 2026-12-06, stage 6's real-mode code (segment loads and far transfers inline, a run ending on the interpreter's instruction) BUILT the same day -- before `jit16*.c`, a JIT, `SYS_MPROTECT` or a `PROT_EXEC` rule), `w16-tasks-design.md` (several Windows programs in one w16, a shared VDM as WOW and Wine run them: per-task vs per-VDM state, the Win16 lock, shared DLL data -- DESIGN ONLY 2026-11-15, the maintainer to choose -- before WinExec, a second program, DDE or a DLL two programs share), `users-design.md` (users and privilege: the uid in the process, a root broker instead of setuid, file owners in the VFS, several people last; stages A (identity), B (the euid gate, seat rights, privd, `sudo`) and C (file owners and modes, checked at the syscall boundary, `/etc/owners.conf`) BUILT 2026-11-24, stage D1 (homes, `Scope=`, the apps' own files and state in `~/.config` and the XDG folders) and D2 (passwords, the login screen, the lock; 2026-11-26 what the administrator prompt asks) BUILT 2026-11-25, D3a (several people: privd's account actions, `user`, Other accounts, the login screen's list) BUILT 2026-11-26, D3b (the machine's settings and files an administrator's) and D3c (the kernel's person's settings applied at sign-in, `fontd` per session) BUILT 2026-11-27 -- before uid, `/etc/passwd`, `PROMISE_ADMIN` gating, a permission check, a login or per-user settings), `browser-design.md` (a NetSurf port, stages 0-6 (JavaScript) and the
sandbox BUILT -- before NetSurf, `uui_webview` or HTTP/1.1 work in
`libhttp`), `usb-storage-design.md` (USB sticks: BOT, UAS, exFAT,
removal, root on a stick; stages 1, 2, 4 and 5 BUILT -- before
`usb_storage.c`, a removable `block_device`, `blk_device_gone()` or
automountd), `clipboard-design.md` (the clipboard past its 64 KiB page: option B1 BUILT 2026-11-28, all three stages -- large copies and drags in objects clipboardd makes -- before `uclip`, `clipboardd` or the drag slot), `gui-unittest-design.md` (the toolkit and apps tested in-process, KTEST-style: stage 1, the host widget harness, BUILT 2026-11-17 (`tools/hostchecks/uitest_hostcheck.py`); stage 2, whole apps headless on the host (`uitest_app.c`), BUILT 2026-11-17 -- before a widget test, an app test, the harness, or a headless app), `uixx-design.md` (the C++ layer over libui, header-only in the SDK, gtkmm's shape; stages 1-3 (value widgets; menus, tabs, timers, message box) BUILT 2026-11-18 -- before `userland/libs/uixx/` or a C++ GUI program), `gui-test-sync-design.md` (GUI tests that wait for state, not time: guest-side
waits, guest-timed input, app idle -- the 2026-11-05 flake measurement and
four stages; 1 and 2 BUILT, stage 3's diagnosis done, the app-busy protocol BUILT 2026-11-18, the frame record (`gui watch`) BUILT 2026-12-01, stage 4 not -- before `gui_debug.py`'s waits, `wm_debug*.c`'s
commands or a new GUI test), `ui-files-design.md` (a window's widgets, menus and Options pages in a `.ui` file read at start, stages 1, 4a
and 5 BUILT and 4b's menus, `menubar`, `segmented` and toolbar controls -- before `uui_builder`, `udecl`, a program's `.ui` file, or a new
widget type for it), `utf8-design.md` (UTF-8 in every string, decoded where text
is drawn or edited; steps 1 (the GUI), 2 (terminal, shell, layouts, console) and 3 (names and text on disk, FAT32 and SMB names) BUILT, four steps -- before `ugfx`'s text
functions, `uui_edit`, `utext`, `klineedit`, `uvterm` cells, keyboard
layouts past Latin-1, or a file name's encoding).
