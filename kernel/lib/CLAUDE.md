# kernel/lib/ -- the line editor, and each header's traps

Loaded when working under `kernel/lib/`. Moved from the root CLAUDE.md,
which keeps a one-line rule for each.

## Header traps

What bites a CALLER of these, not only an editor (the root CLAUDE.md
points here):

- **`kfmt.h` is one header but TWO files** -- `kfmt.c` is freestanding
  and shared with ring 3, the kernel sinks live in `kfmt_print.c`; a
  kernel include in the former silently takes `snprintf` from userland.
- **`fixed.h`'s angles are in TURNS**, so `FX_ONE` is a full rotation.
  No floating point in the kernel (`-mno-sse`).
- **`geom.h` is NOT a 3D engine** -- no matrices, faces, depth buffer or
  clipping; the face list is the CALLER's. `geom_rotate3` is yaw, then
  pitch, then roll, a fixed order.
- **`krandom.h` is NOT a CSPRNG**; `krandom_quality()` says how much to
  trust it (the enum is ORDERED BY TRUST). Read
  `kernel/lib/stack_protector.c` before moving the canary randomisation.


## The line editor

**THERE IS ONE LINE EDITOR AND IT IS COMPILED TWICE.**
`kernel/lib/klineedit.c` also builds into `libbase`, so `/bin/tosh`
and the ring-3 GUI Terminal edit with the SAME code as the physical
shell; each front end only paints the result. **Don't add an editing key
to one front end** -- add it to the core's keymap and all three gain it.
Six things to know:

- **THE LINE IS UTF-8 AND THE CURSOR MOVES BY CHARACTER**
  (`docs/design/utf8-design.md`, step 2). `cursor` and `len` are BYTE offsets,
  always on a character boundary: step with `kutf8_prev()`/`kutf8_next()`
  (`api/kutf8.h`), never `+ 1`; a typed key is a codepoint, inserted as
  its UTF-8; a front end's columns are characters (and widths), not
  bytes -- `uline_paint()`, the kernel shell's `kutf8_count()`.

- **THE LINE GROWS, AND THE EDITOR TAKES ITS MEMORY FROM THE FRONT
  END.** On the shared-source path the build strips the C library from
  its include path, so klineedit can name neither `kmalloc` nor
  `malloc`; a `struct kline_mem` is passed in (`kline_init_mem`). NULL
  is supported and costs UNDO.
- **A front end that re-inits per line must `kline_free()` first**, or
  it leaks the previous line's buffer and its whole undo stack, every
  line, forever.
- **A BYTE OFF fd 0 IS DECODED, because what crosses a terminal is
  ANSI** -- Up is `ESC [ A`, and `kline_feed()` turns it back into the
  `KEY_*` the keymap switches on. `api/termkey.h` has the keysym-versus-
  terminal split.
- **The console front end repaints with `\r` and TWO passes**, because
  `vga_cursor_move()` is a non-destructive seek ring 3 cannot reach. A
  line longer than the console is wide repaints wrongly -- the TTY
  layer's problem.
- **History is the FRONT END's** (`userland/libs/base/uhistory.c`), as are Tab
  and Ctrl-R. Tab works in both rings (`kernel/lib/completion.c`);
  Ctrl-R still does nothing in ring 3. **The shared CASE TABLE is what
  checks the second build** (`kernel/include/api/klineedit_cases.h`):
  add a case once, both rings assert it.
