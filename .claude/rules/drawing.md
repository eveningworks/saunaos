---
paths:
  - "userland/**"
  - "kernel/drivers/gfx.c"
  - "kernel/drivers/display/**"
  - "kernel/drivers/splash.c"
  - "kernel/drivers/vga.c"
---

# Anything drawn

Moved verbatim from the root CLAUDE.md (2026-12-01); it loads only when a matching file is read or edited.

**Follows `docs/gui-guidelines.md`, which is binding; the rules that
bite most are in `userland/CLAUDE.md`** (a new scrolling view is TESTED
for scrolling, among them). The one that bites outside it:
`gfx_draw_string()` does not clip -- `gfx_draw_string_clipped()` in any
fixed box. **A widget's own logic is tested ON THE HOST**
(`tools/hostchecks/uitest/`, in every preflight), its GUI tool keeping one
end-to-end check (`docs/conventions/gui-testing.md`).
