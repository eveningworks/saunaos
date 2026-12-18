---
paths:
  - "kernel/lib/klineedit*"
  - "kernel/include/api/klineedit*"
  - "kernel/shell/**"
  - "userland/libs/base/tosh*"
  - "userland/utils/tosh.c"
  - "userland/apps/apps/terminal/**"
---

# The line editor

Loads only when a matching file is read or edited.

**ONE LINE EDITOR, COMPILED TWICE** (`kernel/lib/klineedit.c`, also in
`libbase`): `/bin/tosh`, the GUI Terminal and the physical shell share
it, so an editing key goes in the core's keymap, never one front end.
