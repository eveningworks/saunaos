# Roadmap details: Backlog

The long form of the open items in [roadmap.md](../roadmap.md)'s **Backlog**
section, each under a heading that is its item's title. A new item's details go
here too; [roadmap-details.md](../roadmap-details.md) is the index over this folder.

### Backlog

VFS: multiple filesystem backends mounted at once, not just one chosen at
boot. **DONE 2026-08-25** -- see "Real mount points" above; the original
backlog note follows. The VFS layer supports exactly one active backend today -- a real
mount-point scheme (`/` on one backend, `/data` on another, say) is the
natural next step if a second filesystem ever actually shows up and needs
to coexist with the first, rather than replace it; deferred until then
since it's meaningfully more code (cross-mount path resolution, boundary
conflicts) for a capability nothing needs yet.

Virtio drivers (disk/net) -- QEMU's paravirtualized devices, as a modern
addition alongside the legacy ATA/e1000 paths already used.

A benchmarking harness -- so a future change that regresses boot time or a
hot path (e.g. `gfx_present()`) gets caught instead of just "feeling"
slower.

Multi-architecture support (e.g. RISC-V 64 alongside x86_64) -- assessed,
not started: roughly a tenth of the codebase is architecture-specific and
it's already well-insulated behind `kapi.h`, but boot/interrupts/paging/
port-I/O are a real per-arch project. Full breakdown, proposed
`kernel/arch/<arch>/` layout, and a phased plan in
`docs/design/arch-portability.md`.

Stretch: port a small classic game (e.g. Doom) -- **DONE 2026-08-23.**
`/bin/wm/apps/doom`, an ordinary ring-3 `uapp` client at 640x400
(doomgeneric's own 2x scale of Doom's 320x200), measured at ~34 fps
against Doom's own 35Hz target under TCG. `userland/third_party/doom/upstream/` is
doomgeneric byte for byte; `userland/third_party/doom/glue/` is the backend.

**WHAT IT ACTUALLY NEEDED, measured rather than assumed.** Three things
were built for it in advance and only one was required:

- **Key releases: REQUIRED.** `DG_GetKey()` asks for an edge, and Doom's
  stock controls put fire on Ctrl, run on Shift and strafe on Alt --
  three of five are modifiers, which produced no client-visible event at
  all until they became keys.
- **The 1 MiB image ceiling: NOT required.** 0.72 MiB after
  `--gc-sections`. The 770 KB measured while planning was the sum of the
  object files' sections, and the linker drops what nothing reaches.
- **The growable stack: NOT required.** Disabling `grow_stack()` and
  running 1,750 frames at ~34 fps produced no fault; Doom fits in the
  original four pages. This entry previously flagged the fixed stack as
  the risk and said it was "untested whether Doom's actual stack depth
  would exceed it". It does not.

**And the bug it found, which is why porting somebody else's program is
worth doing at all**: `kfmt.c` parsed `printf` precision and ignored it
for integers, so `"STCFN%.3d"` of 33 gave `STCFN33` and the game died on
a lump that does not exist. That formatter is compiled into both rings
and had tests; the tests encoded the bug. See `docs/decisions.md`.

**What is deliberately not there:** sound (`i_sound.c` resolves to
silence on its own -- an audio driver EXISTS now, and wiring Doom to
the PCM ring is its own roadmap item under Sound), mouse look (Doom aims with
relative motion and a windowed client gets position, which would need a
pointer grab TWS does not have), and resizing.

**What a port still has to decide or build:**

- **The WAD.** Doom will not run without an IWAD. The shareware
  `doom1.wad` is ~4 MB; Freedoom Phase 1 is BSD-licensed, a 23 MB zip
  holding a 28 MB `freedoom1.wad`. Where it lives (in the repo, fetched
  at build time, or supplied by the user) is a licensing question as
  much as a size one. **Settled:** fetched at build time only with
  `EXTRAS=1`, or by DOOM's own game-data card at the user's request,
  pinned by SHA-256 (`docs/decisions.md`).
- **The backend**, `DG_Init`/`DG_DrawFrame`/`DG_SleepMs`/`DG_GetTicksMs`/
  `DG_GetKey` over `uapp`, plus a palette-to-RGB conversion and an
  integer scale from 320x200.
- **Vendoring**, in `userland/third_party/doom/upstream/` beside `userland/third_party/cjson/upstream/`
  and linked per-binary through `EXTRA_OBJS_`, so nothing else in the
  tree can depend on third-party code. doomgeneric is GPL-2 in an MIT
  repo -- an aggregation, which is fine, and worth saying out loud in
  `LICENSE` rather than leaving to be inferred.
- **Frame rate under TCG**, which nothing here can predict and only a
  running port can measure. Every automated test in this repo runs TCG
  (see CLAUDE.md), so this is exactly the class of question a green
  suite says nothing about.

**Explicitly NOT required, despite sounding related:**
- Dynamic linking / shared libc (Dynamic linking / shared libraries) -- Doom can ship as one
  statically-linked ELF, same as every userland binary today.
- A real audio device (Sound's AC97/HDA item) -- a first port
  can ship silent, or use the already-done PC speaker `beep` for
  simple cues; digital sound is optional, not a blocker.
- `wintest` non-modal support (Runtime + interop) -- Doom can run in
  exclusive/fullscreen mode the same way `gui` mode already takes over
  the screen; not needing to coexist with other windows for a first
  version.

---

Deliberately left out as out of scope for SaunaOS: an own bootloader (GRUB
is fine here), a SELF-HOSTED C compiler, and additional CPU architectures
beyond the RISC-V backlog item above (SaunaOS is x86-64-first by design,
per the project description). [brutal-org/brutal](https://github.com/brutal-org/brutal)'s
own roadmap has all three as goals -- not goals here.

**Self-hosted is the operative word in the middle one**, and it is not
the same as having a compiler. `roadmap.md`'s "Programming on the
machine" plans a `cc` that compiles ordinary programs ON SaunaOS, and
this file's section of the same name has the detail; what stays out of
scope is SaunaOS rebuilding its own kernel and userland, which needs GCC
and Make -- and `nasm`, the Python under `tools/` and the ISO tools --
rather than a compiler port. `docs/design/cc-design.md` opens with
that distinction because it is the one a reader of this paragraph would
otherwise get wrong.

---
