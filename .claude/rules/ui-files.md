---
paths:
  - "userland/**/*.ui"
---
# A shipped `.ui` file

Loaded when a `.ui` file is read or edited.

- **A SHIPPED `.ui` HAS A ROW-FOR-ROW ORACLE ON THE HOST.**
  `tools/hostchecks/uitest/uibuilder_uitest.c` loads several programs'
  real files (`shipped_logview()`, `shipped_diskmark()`, the installers'
  ...) and compares every title, label, accel and code -- so a new menu
  or row turns preflight red there, as Log Viewer's Help menu did
  (2026-12-18). Before editing one: `grep -rn '<name>.ui\|"<name>"'
  tools/hostchecks/uitest/` and change the oracle in the same commit.
- **A `std=` row is the desktop's standard command** (`ui/uui_stdcmd.h`):
  its label and key are the table's -- no `accel=` or `command=` beside
  it -- and its code is a `UUI_CMD_*`, not the app's.
- The language is `data/usr/share/doc/guide/ui-files.md`; the design
  `docs/design/ui-files-design.md`.
