---
paths:
  - "tools/**"
---

# Writing a QMP or GUI test

Loads only when a matching file is read or edited.

**Is it a GUI change at all?** If not, `tools/lib/vm.py` is faster and gives
text. Cheapest first: `boot_smoke_test.py` -> `make test`/`vm.py exec` ->
QMP. `docs/guides/testing.md` has the `QMPSession`/`GuiFlow` API and its gotchas.

- **Use `tools/lib/qmp_test.py`, don't rederive it**; extend the module.
- **Prefer `tools/lib/gui_debug.py` to pixels** for anything not about
  rendering; call `DebugConsole.settle()`, never a fixed sleep.
