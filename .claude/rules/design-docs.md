---
paths:
  - "kernel/**"
  - "userland/**"
---

# Design documents

Loads only when a matching file is read or edited.

**Read the design document for the area before changing it.** Each carries
the finding that decides the scope, several the case AGAINST. They are
all in `docs/design/`; how far each is built is the `**Status:**` line
under its title, gathered in the generated `docs/design/README.md` --
this list says only when to read which.

- `aml-design.md` -- before any AML, embedded-controller, battery, thermal, power-off or `kernel/third_party/` work.
- `app-commands-design.md` -- before `uapp_desc`'s callbacks, accelerators, a new app's skeleton, a document app's saving and closing, or a Recent files menu.
- `blocking-design.md` -- before `switch_to()`, `block_common()` or `FS_OP()`.
- `browser-design.md` -- before NetSurf, `uui_webview` or HTTP/1.1 work in `libhttp`.
- `cc-design.md` -- before compiler, SDK or C++ work, and before believing the roadmap's "out of scope" line covers it.
- `clipboard-design.md` -- before `uclip`, `clipboardd` or the drag slot.
- `deskshell-design.md` -- before moving Start, the tray, the taskbar or the desktop's icons out of toywm, or `start_*.c` and `base/uappreg.c`.
- `desklets-design.md` -- before `wm_desklets.c`, `WIN_REQ_DESKLET`, the desklet host, `ui/udesklet.h` or a desklet plugin.
- `dos-design.md` -- before MZ, real mode in `cpu16`, a DOS interrupt or device, the VGA, the DOS shell, a snapshot, or DOS in Retro Launcher; its as-built sections are in `docs/design/dos-design/` by topic.
- `dynlink-design.md` -- before the dynamic linker or a shared library's loading.
- `errno-design.md` -- before a new error code or a syscall's failure path.
- `filemanager-design.md` -- before the File Manager or the shared directory listing.
- `fork-design.md` -- before `fork()`, `exec()` or copy-on-write.
- `fslock-design.md` -- before tfs3's journal, its scratch state or a caller sleeping under the fs lock.
- `gui-test-sync-design.md` -- before `gui_debug.py`'s waits, `wm_debug*.c`'s commands or a new GUI test.
- `gui-unittest-design.md` -- before a widget test, an app test, the host harness, or a headless app.
- `init-design.md` -- before init, the process tree or the ring-3 shell's start.
- `input-policy-design.md` -- before `keyboard_layout.c` or `WIN_EV_RAW_KEY` work.
- `kdebug-design.md` -- before the GDB stub, serial or network.
- `libc-design.md` -- before libc-shaped work.
- `linux-port-design.md` -- before a host build of a SaunaOS program or a second platform under `libui`.
- `live-cd-design.md` -- before booting from the ISO alone.
- `lockdep-design.md` -- before a new lock, a lock inside a struct, or nesting two of one kind.
- `modules-design.md` -- before a loadable driver module.
- `netstack-design.md` -- before socket or `kernel/net/` work.
- `nvidia-modeset-design.md` -- before `nvidia_readout.c`, `nvidia_mode.c` or setting a mode on an NVIDIA card.
- `pagecache-design.md` -- before the page cache, write-back or `fsync()`.
- `procmon-design.md` -- before `pmon.c`, `SYS_PMON`, `base/upmon.h`, Process Monitor or a new syscall-boundary hook.
- `query-design.md` -- before the query registry or kernel state read without a filesystem.
- `remote-desktop-design.md` -- before the VNC or RDP servers, or `remoted`.
- `rootfs-design.md` -- before the root filesystem's choice of drive or RAM.
- `scanout-design.md` -- before fullscreen or leasing the display to one client.
- `sdl-design.md` -- before `userland/third_party/sdl3/`, SDL's drivers, `uui_datacard`, or a port that wants SDL.
- `signals-design.md` -- before signals, the TTY or job control: they are ONE problem.
- `smp-design.md` -- before a module-level buffer anything a syscall reaches uses, or any lock on the SMP path.
- `software-design.md` -- before upd.c component work, `base/ucomponent.h`, the Software app, or what `base/uinstall.h` copies.
- `swap-design.md` -- before page reclaim or swap.
- `tfs3-design.md` -- before TFS3's layout decisions; the byte-exact format is `tfs3-spec.md`.
- `theme-design.md` -- before a theme file or a colour the desktop draws with.
- `trace-design.md` -- before `strace.c`, `ptrace`, `ktrace.c` or a new trace point.
- `tree-design.md` -- before moving a directory, adding a component or placing a module in a library.
- `tty-design.md` -- before the TTY layer, pseudo-terminals or `Ctrl-C`.
- `uapp-design.md` -- before `uapp`, the ring-3 app model.
- `ui-files-design.md` -- before `uui_builder`, `udecl`, a program's `.ui` file, or a new widget type for it.
- `uixx-design.md` -- before `userland/libs/uixx/` or a C++ GUI program.
- `umdf-design.md` -- before a driver as a process; IOMMU-less DMA buys crash isolation, NOT containment.
- `update-design.md` -- before the update engine, the manifest or the update server.
- `usb-storage-design.md` -- before `usb_storage.c`, a removable `block_device`, `blk_device_gone()` or automountd.
- `users-design.md` -- before uid, `/etc/passwd`, `PROMISE_ADMIN` gating, a permission check, a login or per-user settings.
- `utf8-design.md` -- before `ugfx`'s text functions, `uui_edit`, `utext`, `klineedit`, `uvterm` cells, keyboard layouts past Latin-1, or a file name's encoding.
- `voodoo-design.md` -- before `voodoo16*.c`, `pci16.c`, `cpu16`'s device windows or a DOS 3D game.
- `w16-design.md` -- before NE or `userland/utils/w16/` work.
- `w16-jit-design.md` -- before `jit16*.c`, a JIT, `SYS_MPROTECT` or a `PROT_EXEC` rule.
- `w16-tasks-design.md` -- before WinExec, a second program, DDE or a DLL two programs share.
- `winserver-ring3-design.md` -- before `kernel/proc/win_*.c`.
- `wm-ring3-design.md` -- a record of a finished milestone, not a description of the code: read the code first.
