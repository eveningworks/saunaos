---
paths:
  - "kernel/**"
  - "userland/**"
---

# The shared toolkit

Loads only when a matching file is read or edited.

**Check `kernel/lib/` before writing any helper -- a digit loop, a
formatter, a path join, a rasteriser.** Reachable through `kapi.h`, each with
KTESTs: `string.h`, `knum.h`, `kfmt.h`, `kappend.h`, `kpath.h`, `fixed.h`, `geom.h`,
`krandom.h`, `hid_parse.h`, `kgrapheme.h` (UAX #29 clusters -- what a caret
steps over). **In ring 3, check
`docs/reference/toolkit.md` first** -- every `userland/libs/{base,net,media,ui}/`
header in one line, GENERATED from the headers (`gen_toolkit_index.py`;
a new header needs a top comment saying what it is). **It lists headers,
not functions: grep `userland/libs/` for the job as well, the `static`
ones in its .c files too** -- three copies of one corner formula, two in
the toolkit itself, were found on 2026-12-27. **THE RING-3
TOOLKIT IS FOUR LIBRARIES IN AN ORDER, base < net < media < ui, and a
module goes in the LOWEST its needs allow** -- strings, files, settings,
IPC, the shell in `libbase`; DHCP/DNS/SMB in `libnet`; anything calling
an image, sound or font codec in `libmedia`; anything naming a widget or
`uapp` in `libui`. The build fails on an edge pointing right
(`userland/CLAUDE.md`, `docs/conventions/build.md`). What bites:

- **Each `kernel/lib/` header's traps are in `kernel/lib/CLAUDE.md`** --
  read them before CALLING one too: `kfmt.h` is two files, `fixed.h`'s
  angles are TURNS (no floating point in the kernel), `geom.h` is no 3D
  engine, `krandom.h` is no CSPRNG. `ttf.h` parses untrusted input, in
  ring 3 only (`userland/CLAUDE.md`).
- **Draw through `uui_canvas` in ring 3, and `gfx_fill_circle()` in the
  kernel** -- the one shape ring 0 draws; bind another in `gfx.c` when a
  kernel caller needs it. Not `geom_*` directly. `geom.c` compiles TWICE
  from one source, so it may name nothing kernel-only; `geom.h` draws
  through a callback, never into a framebuffer. **Code with no ring-0
  caller lives in a toolkit library** (`userland/libs/base/` for
  `rubberband.c`, `icon_grid.c`), not shared.
- **No `k_strcpy`: `k_strlcpy` with the DESTINATION's size**, never
  guessed -- and in ring 3 `strlcpy`/`strlcat`/`snprintf`, C's unbounded
  ones being refused in our own code
  (`tools/checks/check_unbounded_copy.py`). **Text built in pieces is
  `k_append()`** (`kappend.h`), never a hand-kept `n += snprintf()`:
  `K_TEXT_OVER(&t, array)` for a label or a log line, which stops when
  full and sets `cut`; `uappend_grow(&t)` (`base/uappend.h`, ring 3) for a
  page, a file or a list. The `write_dec`/`write_hex` chains are FROZEN per file by
  `tools/checks/check_chains.py`, a ratchet; new number formatting is
  `vga_printf()`/`klog_printf()`.
- **A formatter that doesn't fit writes NOTHING; a parser REJECTS rather
  than guesses.**
- **SIZE IT TO THE DATA: ALLOCATE AND GROW, NEVER INVENT A CAP**
  (2026-10-19) -- a list or string from the user, disk or network is
  allocated to fit, not a `static x[SOME_MAX]`; mirror a bound only when
  a protocol, ABI or the hardware sets it; the kernel keeps fixed tables
  only where it may not allocate. A cap that must stay LOGS when hit.
  `docs/conventions/kernel-interfaces.md`.
- **SHARED FROM THE START WHEN IT IS GENERIC BY NATURE** -- its job
  names no app's data (a desktop-entry lookup, a find bar, a path
  helper) -- even with one caller; APP-SHAPED logic stays in the app. A
  second caller is a signal, not a gate (it was a gate until
  2026-10-02; `docs/decisions/workflow.md`). **Fix as touched**: a
  change to an app moves that app's generic helpers into the lowest
  toolkit library they fit (`userland/libs/{base,net,media,ui}/`).
