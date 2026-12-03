# w16, the DOS layer and Retro Launcher on Linux

**Status: Planned**

Asked 2026-12-03: what would it take to run SaunaOS's retro stack -- `w16`
(16-bit Windows programs), the DOS layer inside it, and Retro Launcher --
on CachyOS under KDE Plasma, and how both versions would stay current?
This is the plan, staged; nothing is chosen or built yet (below, "Still to
choose").

## The finding that shapes the plan

**The emulators already run on Linux.** `tools/hostchecks/dos16_hostcheck.py`
compiles `cpu16`, the JIT, `dos16`, the BIOS, the VGA and `dosfs16` with
the host's gcc and runs DOS programs to their end on the development
machine, every preflight. The JIT emits x86-64 and asks for W^X memory
through `mmap`/`mprotect`, which Linux has.

**What does not move is the platform under them**, and it is narrower than
it looks. A program reaches SaunaOS through two contracts only:

- **`rt/sys.h`'s calls** -- files, time, threads, futexes, shared memory,
  spawning, sound, settings. `w16` and Retro Launcher call only
  `sys_ticks`, `sys_pipe` and the `sys_spawn*` family directly; the rest
  they reach through the toolkit (`libbase`, `libmedia`, `libui`).
- **The window protocol** (`abi/win_proto.h`): a channel of requests to
  the compositor (CREATE, PRESENT a frame, a title, popups, dialogs,
  notices) and events back (keys, the pointer, focus, resize).

**And a stand-in for both already exists.** The GUI unit-test harness
(`docs/design/gui-unittest-design.md`, stage 2) runs real SaunaOS apps
on the host from their real sources: `tools/lib/uitest/uitest_sys.c`
answers the `sys_*` calls the toolkit reaches (61 of them on 2026-12-03) on Linux, and
`tools/lib/uitest/uitest_app.c` serves the app's real window channel
in-process. A Linux port is that seam made real: the stubs grown into a
shim that answers everything, and the stand-in compositor grown into one
that puts each frame in a window on the desktop.

## What real systems do

- **SerenityOS's Lagom**: the same tree builds Serenity's libraries and
  tools for Linux and macOS; the Ladybird browser started there. It
  splits at the LIBRARY level -- each library gets a host build.
- **WSL1 and Darling**: translate one kernel's system calls into
  another's, so unmodified binaries run. They split at the SYSCALL level,
  and the long tail is every call's exact semantics.
- **Wine**: reimplements a whole OS's API over Linux, and has run
  16-bit Windows programs for decades; since Wine 11.0 (January 2026)
  its new WoW64 mode runs them in a 64-bit-only install. So a
  pure-64-bit Win16 runner on Linux is not new in itself; what this port
  adds is w16's own shape (the emulated CPU, the Retro Launcher front
  end, the DOS layer beside it) and DOSBox-class DOS in the same window.
- **DOSBox Staging, otvdm**: separate programs per platform, each with
  its own front end.

**SaunaOS would split between Lagom and WSL1**: at its own ABI --
`rt/sys.h` and the window protocol -- which is small, versioned in
`kernel/include/abi/`, and already exercised on the host every
preflight. Programs are recompiled for Linux (Lagom's way), but against
an unchanged SaunaOS API (WSL1's way), so app code never asks which OS
it is on.

## The routes

1. **The ABI shim** -- `rt/sys.h` answered on Linux, a host compositor
   speaking `win_proto.h` into SDL3 windows. Every SaunaOS program built
   for it, not only these three. **Recommended.** Cost: the shim's long
   tail (every call a program might make), paid as programs need it --
   an unanswered call fails to LINK, naming itself.
2. **A second `libui` backend** -- `uapp` and `ugfx` drawing straight to
   SDL3 or Wayland, no protocol in between. Fewer moving parts per app,
   but it forks the toolkit's bottom layer: every change to `uapp` would
   need making twice, which is exactly the drift this asks to avoid.
3. **Native Qt/KDE front ends** over the emulators as a library. Breeze
   looks, KDE's file dialogs and notifications; but w16 draws Windows
   3.1's GDI and controls through `ugfx`, so its half is a rewrite
   (measured 2026-12-03: 23 of its 73 files, about 25,000 of 55,000
   lines, touch the toolkit), and every new SaunaOS feature would be
   built twice. Retro Launcher alone (about 4,000 lines then) would be a
   modest rewrite, but then it is two programs.

## How it fits together (route 1)

```
  KDE Plasma (Wayland)
     │  SDL3 windows, input, audio (the system's SDL3, not the vendored port)
  ┌──┴──────────────────────────────────────────────┐
  │ saunaos-host  -- the host compositor            │  ← NEW: uitest_app.c grown up
  │   serves win_proto.h: CREATE, PRESENT -> a      │
  │   window's texture; POPUP/DIALOG/NOTICE -> a    │
  │   window of their own; keys and pointer back    │
  ├─────────────────────────────────────────────────┤
  │ the shim  -- rt/sys.h on Linux                  │  ← NEW: uitest_sys.c grown up
  │   files (a SaunaOS root under ~/.local/share),  │
  │   futex, threads, shm (memfd), spawn, sound,    │
  │   settings (~/.config), unveil -> Landlock      │
  ├─────────────────────────────────────────────────┤
  │ libbase · libmedia · libui · tolibc  (UNCHANGED)│
  ├─────────────────────────────────────────────────┤
  │ w16 (+ DOS) · Retro Launcher · fontd (UNCHANGED)│
  └─────────────────────────────────────────────────┘
```

- **One process per program, as on SaunaOS.** Retro Launcher spawns
  `w16` through `sys_spawn`, which the shim answers with `posix_spawn` of
  the Linux build. Each program finds the host compositor through a
  socket in `$XDG_RUNTIME_DIR` -- started on first use, the way a D-Bus
  service is.
- **Fonts**: `ugfx` draws from the session atlas `fontd` publishes in
  shared memory; `fontd` itself runs on the shim unchanged, with the
  repo's fonts installed beside it.
- **Files**: a program sees SaunaOS's paths (`/usr/share/w16`, its
  drives), mapped by the shim onto a root under `~/.local/share/saunaos`
  plus the user's home. `unveil` maps onto Landlock, whose model is close
  to it; `pledge` has no cheap Linux twin (seccomp-bpf is the nearest)
  and is a no-op at first.
- **Sound**: `usnd`'s device calls (`sys_snd_*`) onto SDL3's audio, which
  is PipeWire on CachyOS.
- **Looks**: SaunaOS's own theme inside each window, as a GTK program
  looks like itself on KDE. Plasma draws the title bar (server-side
  decorations), so a window has KDE's frame around SaunaOS's content.

## Keeping both versions current

**There is one version.** The Linux build is another target of the same
commits, held by the same gate:

1. **App code never tests which OS it is on.** Every difference lives in
   the shim and the host compositor; a `#ifdef` on the platform in a
   program or the toolkit is refused by a static check, as
   `check_lib_layers.py` refuses an edge pointing the wrong way.
2. **Preflight builds the Linux target and smoke-tests it** -- host gcc,
   seconds, as the host checks are now: `w16` runs a DOS and a Win16
   sample headless (SDL's offscreen video driver) and Retro Launcher
   opens its grid; a frame is compared. A change that breaks Linux fails
   the gate a change that breaks SaunaOS fails.
3. **Drift announces itself.** A new `sys_*` call without a shim answer
   fails the Linux LINK; a new compositor request without a host answer
   takes the refusal path `uapp` already has for each request, so the
   program degrades rather than breaks.
4. **Releases come from the same tags**: an AUR `-git` package tracks
   `main`, a versioned one builds from each SaunaOS release tag.

The standing cost is small: each new kind of compositor request wants a
host answer, or lives with its refusal.

## Stages

- **Stage 0: the shim.** `uitest_sys.c`'s stubs moved into a real
  `rt/sys.h` for Linux that answers every call the three programs reach
  (files over a mapped root, threads, futexes, memfd shared memory,
  spawn, settings); `w16` links and runs a DOS and a Win16 sample with a
  headless compositor. Already true of the core; this makes it true of
  the whole program.
- **Stage 1: the host compositor.** One SDL3 window per `uapp` window,
  PRESENT as a texture, keys by position and the pointer back, resize,
  focus; popups, dialogs and notices as windows of their own; the
  clipboard to Wayland's. `w16` playable on KDE.
- **Stage 2: the rest of a desktop.** `fontd` on the shim, sound through
  SDL3, Retro Launcher spawning `w16`, `.desktop` entries for both,
  settings under `~/.config/saunaos`.
- **Stage 3: kept current.** The Linux build and its smoke test in
  preflight, the platform-`#ifdef` check, the AUR packages.

## Still to choose

- **The route**: the ABI shim (recommended), a second `libui` backend,
  or native Qt front ends.
- **The C library**: tolibc built for Linux over the shim (programs see
  exactly SaunaOS's libc; the shim is their only syscall layer), or glibc
  with tolibc's differing structs overridden as `uitest_sys.c` does
  (`opendir`/`readdir`) -- less to build, a trap per struct.
- **Windows of their own**: SDL3 (simpler, also macOS and Windows later)
  or Wayland directly (fractional scaling and the clipboard exact on
  Plasma, Linux only).
- **What else rides along**: the shim runs any SaunaOS program, so the
  Text Editor or Image Viewer could follow for free -- or the port
  stays the retro stack's.

## Not planned

- A Breeze look for SaunaOS's widgets: the programs keep their own theme.
- Running SaunaOS binaries unmodified (WSL1's shape): the programs are
  rebuilt for Linux from the same sources.
- Claiming `.exe` files in KDE's file associations, which Wine owns on
  most desktops: Retro Launcher opens them, and an explicit "Open with".
