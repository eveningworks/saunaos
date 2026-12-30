---
name: saunaos-feature-workflow
description: >
  Use this skill whenever the user asks for a new feature, fix, or change to
  SaunaOS (their x86-64 hobby OS, repo at ~/CodingProjects/saunaos).
  Triggers on things like "add support for X",
  "can we improve Y", "let's build Z", or any bug report against the OS,
  shell, GUI, or filesystem -- even if the user doesn't say "SaunaOS" by name,
  treat any request touching kernel/, userland/, or the shell/GUI/
  filesystem behavior of this OS as SaunaOS work. This is the end-to-end
  playbook -- research the code first, present real implementation choices
  before writing anything, build and verify in QEMU with a positive control,
  write the docs in the repo's established style, and ship the change to the
  user's checkout. Do not start editing
  kernel/app code for this repo without consulting this skill first.
---

# SaunaOS feature workflow

Each session starts with no memory of the last; following the same
sequence every time is what makes it a continuation rather than a fresh
contractor improvising. `CLAUDE.md` holds the *mechanics* (layout, build,
QMP API) and wins over this file; this file is the *order of operations*.
Re-read `CLAUDE.md` fresh each session -- the workflow has changed under
this skill before.

**THIS FILE IS THE PLAYBOOK ONLY. Lessons live in `references/`; read the
one SECTION you need, never a whole file** (some are 150 KB+ and every
reader pays for them). Each long one opens with its list of sections
(`gen_section_tocs.py`): `head` it, then grep the title:

| File | Read when |
|---|---|
| `references/testing-quickref.md` | step 4 in full: test order, QMP helpers, harness traps |
| `references/session-testing.md` | before writing a test, or believing one |
| `references/session-diagnosis.md` | something is broken and you cannot see why -- start at "The loop, in order" |
| `references/session-gui.md` | Toykit, widgets, the compositor |
| `references/session-design.md` | why something landed the way it did |
| `references/session-history.md` | the dated per-session notes (where the project stood after each big day) |
| `references/questions-that-worked.md` | phrasing step 2's choices and mockups |
| `references/doc-templates.md` | step 5's doc shapes, a comment before/after |
| `references/delivery-checklist.md` | step 6, releases, and steps 5-6 in full |

## The sequence

1. **Research before proposing anything.** A "simple" request usually
   touches more than it looks. Survey with a CHEAP agent (Sonnet/Haiku,
   `Explore`) when it spans more than a couple of files; come back with
   what exists and what a change would touch.

2. **Present a few real choices before writing code** (`AskUserQuestion`;
   standing instruction). Choices come from the research -- real forks
   (data layout, where a setting lives, how far to build this session).
   **Anything visible gets MOCKUPS FIRST** -- a named PNG per option in
   SaunaOS's own palette with real data, sent with SendUserFile before
   asking (`questions-that-worked.md`). Ask whether a GUI addition should be a
   reusable `userland/libs/ui/` widget. Skip only for an unambiguous one-liner.
   Say what Linux/Windows/Wayland do first (CLAUDE.md).

3. **Implement** in the real checkout. **A GUI app also owes the rules
   in `userland/CLAUDE.md`** -- greyed commands, selectable text,
   a restored font -- and `delivery-checklist.md` lists how to prove them. **Comments are an invariant and a
   trap, not an essay**: would the sentence be true had nobody got it
   wrong? does `docs/decisions.md` already say it? naming a real system is
   a clause, justifying it is a decisions entry; >~6 lines on a small
   thing is a smell (`doc-templates.md` has a before/after).

4. **Build and test, scaled to what changed** -- cheapest first:
   `boot_smoke_test.py` -> `make test` / `vm.py exec` (text) -> QMP only
   for pixels, layout, input. Add a test (KTEST beside the code, or a
   tool), and **watch it go red** on a deliberately broken build before
   trusting it. Test against a COPY of `disk.img`; ask the user to close
   their QEMU before `make iso`/`preflight.sh`. Read pixel values, not
   impressions. Full detail and every harness trap:
   `references/testing-quickref.md`.

5. **Write the docs in the existing style.** No changelog: the COMMIT
   MESSAGE is problem, then change, then every file with a note, plus a
   `Release-note:` trailer for anything a person can see or do. A new
   command needs its `docs/commands/` page in the same change. Roadmap
   items are one line (detail in its group's `docs/roadmap/details/` file, same title);
   urgency is `**NEXT**` + `gen_next_up.py`; a shipped item is ticked,
   then `gen_roadmap.py --write` moves it to `roadmap-done.md`. A `docs/decisions.md` entry
   only for a "why this way" a future session would re-litigate. **When
   everything is shipped, SWEEP THE DOCS for what went stale** (roadmap,
   features, conventions, design/spec, tools; CLAUDE.md's rule) and
   commit that as `docs:`. Full text: `delivery-checklist.md`, "Steps 5
   and 6 in full".

6. **Ship.** **A visible change goes on the ASUS first** (2026-12-30):
   `tools/t testbuild`, a screenshot, and the maintainer's word, before
   anything below; each tweak is another test build. **Then review** (`/code-review` on the uncommitted change,
   standing instruction 2026-11-24): check each finding against the code,
   fix the real ones ONCE, and do not review the fixes again. Under ~150
   changed lines of code, review inline instead (one read of the diff;
   2026-12-10).
   **Commit locally FIRST, then gate** (2026-12-03): commit with plain
   `git`, run `tools/runners/preflight.sh` (and the GUI tools the change
   wrote or touched, `gui_regress.py --only NAME`; the whole suite runs
   nightly, CLAUDE.md) on the commit -- a red gate is
   fixed with `git commit --amend`, nothing is pushed yet -- then push
   verified work to `main` without asking (tags, releases, force-pushes
   and history rewrites are confirmed first), and `update_server.py
   --publish` so the Updates page offers it. The build then carries the
   commit's id; a preflight that passed BEFORE the commit (or before a
   docs-only commit after it) is published with `--publish --restamp`,
   never by running preflight again. In the hand-over: every file
   added/edited, a **"try it yourself"** guide (flags, what to type, what
   to expect, or "nothing to see"), external hosts contacted, and the
   stack drawn if a layer boundary moved. Reusable tooling goes in
   `tools/` in its role's folder, with a `docs/tools/<folder>.md` entry;
   a test in its runner's folder (`docs/tools.md`, the layout).

## Delegating to agents (2026-10-05, after one night burned a session limit twice)

- **Default: do the work yourself.** Delegate only a big multi-file build,
  a genuinely parallel independent track, or broad research on a cheap
  model -- never a focused fix whose files you have already read (a cold
  agent re-pays CLAUDE.md and the reading). When the main session has
  grown very long, suggest a fresh session instead of offloading.
- **Fresh agent, short brief** -- branch, SHA, the exact list, where to
  test, which slots. Never keep resuming a large agent: it re-reads its
  whole history every round.
- **Parallel only for independent tracks**, each in its own worktree; an
  agent never checks out anything in another worktree (scratch trees go
  under the scratchpad via `git worktree add`).
- **Cheap models for research, search and test runs**; Opus for hard code.
  **Delegate through `.claude/agents/`**, which fix the model and carry
  their own rules: `saunaos-search` (Haiku: behaviour -> file:line),
  `saunaos-tests` (Sonnet: named tests, failing logs in full),
  `saunaos-docsweep` (Sonnet: the docs sweep as proposed edits),
  `saunaos-build` (Opus: one multi-file track; isolation `worktree`).
- **A helper costs ~33k tokens to START with a short tool list, ~55k with
  every tool** (measured 2026-10-28; Haiku ~$0.004, Sonnet ~$0.08, Opus
  ~$0.17) -- worth it for work bigger than that, never for two greps. A
  whole `saunaos-search` lookup measured 49k tokens in 6 calls, so most
  of it is the start; one known file is cheaper read inline.
- **Briefs do not say "read the skill" or "read session-testing.md"** --
  give CLAUDE.md plus the one reference section that matters.
- **A review finding is a claim, not an instruction** (step 6): check it against the
  code before applying it, and say plainly when one is wrong.
- **Two strikes:** if a fix round introduces a new regression, stop
  patching -- write the design down in a few lines and ask (or decide
  once, overnight) before another round. **Check a premise in the code
  before directing an agent on it.**
- Merge once a track is green and covers what was asked; minor findings go
  on the roadmap, not into another round.

## Verification habits this project rewards

- **A green test proves nothing until you have seen it go red** --
  break the thing, see the RIGHT assertion fail, restore.
- **Assert round trips, not appearances** -- check bytes through an
  independent path, compare a state against itself after a cycle.
- **Pick an assertion the failure mode cannot pass** -- ask what a
  broken version would still pass.
- **When something fails twice, stop reasoning and go look** (a
  screenshot, a `dmesg` line).
- **Suspect your own test before the code, but verify either way.**
- **A mechanism that explains the symptoms is not the mechanism that
  caused them** -- prefer the discriminating experiment.
- **A new scrolling view gets scrolled, with more rows than fit** --
  wheel, thumb, trough, drag (`tools/tests/gui/scroll_test.py`; a mirrored bar hid
  in three widgets).
- **Every drag is TIMED, not only checked where it ends** -- a thumb, a
  column border, a slider, with many steps, counting what the app did per
  motion (`on_widget` hears each one; Retro Launcher reread files 372
  times in two seconds of a thumb drag, 35841f007). On the ASUS too.

## When the request is small

A one-line fix or copy edit needs no question round, no decisions entry,
and a short commit message. Use the ceremony the change deserves.
