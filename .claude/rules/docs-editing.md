---
paths:
  - "docs/**"
---

# docs/: what each file is, and the rules for editing it

Moved verbatim from the root CLAUDE.md (2026-10-23); it loads only when a matching file is read or edited.

| File | What it is |
|---|---|
| `docs/guides/testing.md` | running and driving the OS, QMP mechanics, what the emulator does and does not model |
| `docs/tools.md` | the INDEX over `tools/`: the question-to-tool table, how tools/ is laid out, every tool in one line (GENERATED: `gen_tools_index.py`) |
| `docs/tools/<folder>.md` | the full entry for each tool in that `tools/` folder |
| `docs/conventions/` | the conventions by area, each file opening with its generated headline list -- `INDEX.md` names the files |
| `docs/reference/toolkit.md` | every ring-3 toolkit header in one line -- GENERATED, check it before writing a helper or widget |
| `docs/decisions.md` | the INDEX over `docs/decisions/`: why SaunaOS works this way |
| `docs/gui-guidelines.md` | how the GUI looks and behaves -- binding; read before touching anything drawn |
| `docs/guides/gui-app-tutorial.md` | writing a ring-3 GUI app, walked through `userland/apps/demos/counter/counter.c` -- change the two together |
| `docs/guides/driver-guide.md` | writing a driver; `e1000.c` and `r8169.c` are the worked examples |
| `docs/reference/devices.md` | every driver, by registry; `check_docs.py` wants a row per `DRIVER_DECLARE` |
| `docs/reference/filesystem-layout.md` | what lives where on disk; `check_layout.py` enforces it in both directions |
| `docs/reference/boot-flags.md` | every kernel command-line word -- matched by SUBSTRING with no registry, so this table is the only list |
| `docs/reference/settings-and-queries.md` | facts vs settings vs tunables |
| `docs/commands.md` | the INDEX over `docs/commands/` |
| `docs/roadmap/roadmap-done.md` / `docs/roadmap/roadmap-details-done.md` | the roadmap's BUILT half and its long form -- written by `tools/gen/gen_roadmap.py`, never by hand |
| `docs/roadmap/roadmap.md` / `docs/roadmap/roadmap-details.md` | what is not built yet, and its long form |
| `docs/roadmap/bugs.md` / `docs/roadmap/bugs-details.md` | what is broken -- one line an entry, at most 300 characters (checked) -- and each entry's evidence under its title |
| `docs/roadmap/test-flakes.md` / `docs/roadmap/test-flakes-details.md` | tests that go red with the cause not established -- test or OS; an entry moves to `bugs.md` once a cause is the OS's |

**Rules for editing docs/:**

- **A NEW DOC GOES IN THE FOLDER ITS ROLE NAMES** (`docs/README.md`):
  `roadmap/` what is built, broken or flaky; `design/` a staged plan or
  an on-disk spec (`<area>-design.md`); `guides/` how to DO something;
  `reference/` what IS, looked up rather than read through. The top
  level keeps only the indexes over the other folders, `architecture.md`
  and the binding `gui-guidelines.md`. A file keeps its NAME when it
  moves: prose all over the tree names docs bare.
- **A FILE A LIVE DOC NAMES MUST EXIST** (`check_docs.py`): when code
  moves, repoint the docs that name it; a line telling history on
  purpose ("used to be in `x.c`") carries `<!-- path-ok: history -->`.
  Decisions, design docs and the roadmap's details are records, exempt.
- **A DESIGN DOC OPENS WITH ITS STATUS** -- the line under its title is
  `**Status: Planned | Partly built | Built | Superseded**`; change it
  when a stage lands, then `tools/gen/gen_design_index.py --write`
  (`docs/design/README.md` is generated from it).

- **A BIG FILE NEEDS A LIST**: a tracked `.md` over 150 KB opens with a
  generated list of its sections (`tools/gen/gen_section_tocs.py
  --write`), so it is read by `head` + grep, never whole; `check_docs.py`
  fails one without. Past that size, prefer splitting it by topic.

- **A new convention goes in `docs/conventions/<area>.md`, opening with
  its BOLD HEADLINE** (a top-level `- **...**` bullet, or a `## ` section),
  then `tools/gen/gen_conventions_index.py --write` -- the area file's
  headline list (and `INDEX.md`'s count) is generated from those
  headlines, so the headline is the rule as a reader meets it there.
- **A decision entry** goes in its area's file, then
  `tools/gen/gen_decisions_index.py` (the index is GENERATED and
  `check_docs.py` fails when stale; a NEW file joins the script's
  `ORDER`). Entries are SELF-CONTAINED; the bar is "why this way and not
  the obvious way" that a future session would re-litigate.
- **Milestones are NAMED, not numbered**; old numbers resolve through the
  legend at the end of `docs/roadmap/roadmap-details.md`.
- **URGENCY IS MARKED WHERE THE ITEM LIVES**: `**NEXT**` on the item,
  then `tools/gen/gen_next_up.py --write`; never hand-write the "Next up"
  list. `**NEXT**` means "before the unmarked work around it", never
  "this is broken".
- **`docs/roadmap/roadmap.md` IS ORDERED BY WHAT MUST BE BUILT FIRST** -- phases
  1-4 a dependency chain, then tracks that depend on nothing. **EVERY
  ITEM IS ONE LINE**; detail goes to `docs/roadmap/roadmap-details.md` under the
  SAME title.
- **A TRACK BEING WORKED ON CARRIES A STATUS LINE** under its roadmap
  section's heading (after `**Needs:**`): `**Status (YYYY-MM-DD;
  `prefix:`):** last shipped: WHAT (sha). Next: ...`, the prefixes its
  commits' subjects start with. `check_docs.py` fails once a commit with
  one of them is dated after the line, so the commit that ships on a
  track updates its line. Picks and preferences stay in memory; where the
  work stands lives here.
- **`docs/roadmap/roadmap.md` LISTS ONLY WHAT IS NOT BUILT**: tick an item
  (`- [x]`), then `tools/gen/gen_roadmap.py --write`, which moves it to
  `docs/roadmap/roadmap-done.md` and its details block to
  `docs/roadmap/roadmap-details-done.md`, and rewrites the counts. A `- [x]` left
  in `roadmap.md` fails `check_docs.py`.
