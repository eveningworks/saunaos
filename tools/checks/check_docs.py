#!/usr/bin/env python3
"""tools/checks/check_docs.py -- the documentation rules that rotted before.

WHY THIS EXISTS
---------------
Every documentation convention this repo has abandoned was abandoned for
the same reason: it needed a human to keep a *number* true, and nobody
did. Build numbers indexed a changelog. Milestone numbers needed three
renumberings and a translation table. Target versions predicted releases
nobody had committed to. Each rotted quietly, because a stale pointer
reads exactly like a live one.

The rules that replaced them are in CLAUDE.md ("prefer facts that cannot
go stale"). This checks the handful of them a script can check, so they
do not rot the same way. It is deliberately NARROW: every check below is
for something definitively dead or definitively malformed, never for
style. A guard that false-alarms is a guard people switch off.

WHAT IT DOES NOT CHECK, on purpose
----------------------------------
`Milestone N` references in prose. They are dead numbers, but they
appear throughout `docs/decisions.md` and in source comments as
HISTORICAL references, and `docs/roadmap/details/legend.md` is a legend
for resolving them. Flagging those would be noise, and the noise would
be what makes someone stop running this.

Run it directly, or let `tools/runners/preflight.sh` and CI run it.
"""

import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
REPO = toolpath.REPO

# Files allowed to say "CHANGELOG": the ones that exist to explain that
# there is no changelog. Anything else naming it is a pointer into a
# file that was deleted on 2026-08-18.
CHANGELOG_OK = {
    "CLAUDE.md",
    "tools/build/set_version.sh",
    "tools/checks/check_docs.py",
    ".claude/skills/saunaos-feature-workflow/SKILL.md",
    ".claude/skills/saunaos-feature-workflow/references/delivery-checklist.md",
    ".claude/skills/saunaos-feature-workflow/references/doc-templates.md",
    "docs/decisions.md",
}

TEXT_EXT = {".md", ".c", ".h", ".py", ".sh", ".yml", ".json", ".ld", ".asm"}


def tracked_files():
    out = subprocess.check_output(["git", "ls-files"], cwd=REPO, text=True)
    for rel in out.split("\n"):
        if not rel:
            continue
        if os.path.splitext(rel)[1] in TEXT_EXT:
            yield rel


def read(rel):
    with open(os.path.join(REPO, rel), errors="replace") as f:
        return f.read()


def check_no_changelog_pointers(problems):
    """The four changelog files are gone; pointers into them are dead."""
    for rel in tracked_files():
        if rel in CHANGELOG_OK:
            continue
        for i, line in enumerate(read(rel).split("\n"), 1):
            if "CHANGELOG" in line:
                problems.append(
                    f"{rel}:{i}: names CHANGELOG, which was deleted -- point at "
                    f"the commit instead\n      {line.strip()[:90]}")


def check_roadmap_has_no_versions(problems):
    """Target versions were removed: the maintainer picks at release time."""
    rel = "docs/roadmap/roadmap.md"
    for i, line in enumerate(read(rel).split("\n"), 1):
        if line.startswith("### ") and re.search(r"target v[0-9]", line):
            problems.append(f"{rel}:{i}: milestone heading carries a target "
                            f"version\n      {line.strip()[:90]}")


# `Milestone N` in PROSE is frozen per file (2026-09-03): a reference
# written when the number was current stays as history, resolved by the
# legend in docs/roadmap/details/legend.md, but no file may gain one and
# no new file may start. A ratchet, not a fact: only ever lower it.
MILESTONE_PROSE_BASELINE = {
    "kernel/shell/README.md": 1,
    "data/wm/startup/README.md": 1,
    "kernel/README.md": 1,
    ".claude/skills/saunaos-feature-workflow/references/doc-templates.md": 1,
    ".claude/skills/saunaos-feature-workflow/references/questions-that-worked.md": 2,
    ".claude/skills/saunaos-feature-workflow/references/session-design.md": 13,
    ".claude/skills/saunaos-feature-workflow/references/session-diagnosis.md": 1,
    ".claude/skills/saunaos-feature-workflow/references/session-gui.md": 2,
    ".claude/skills/saunaos-feature-workflow/references/session-testing.md": 1,
    "docs/decisions/build.md": 2,
    "docs/decisions/gui-compositor.md": 18,
    "docs/decisions/gui-desktop.md": 3,
    "docs/decisions/gui-drawing.md": 2,
    "docs/decisions/gui-toolkit.md": 1,
    "docs/decisions/kernel-interfaces.md": 2,
    "docs/decisions/kernel-memory.md": 3,
    "docs/decisions/kernel-processes.md": 3,
    "docs/decisions/kernel-scheduling.md": 5,
    "docs/decisions/shell.md": 4,
    "docs/decisions/storage.md": 9,
    "docs/reference/filesystem-layout.md": 4,
    "docs/design/live-cd-design.md": 1,
    "docs/design/process-isolation.md": 3,
    "docs/roadmap/details/completed.md": 2,
    "docs/roadmap/roadmap-details-done.md": 8,
    "docs/roadmap/roadmap.md": 2,
    "docs/guides/testing.md": 2,
    "docs/design/tfs3-design.md": 10,
    "docs/design/tfs3-spec.md": 1,
    "docs/design/uapp-design.md": 14,
    "docs/design/wm-ring3-design.md": 10,
}
MILESTONE_REF = re.compile(r"Milestone [0-9]+|\bM[0-9]{2}\b")


GENERATED_LIST = re.compile(r"<!-- (HEADLINES|SECTIONS|ENTRIES): generated .*?<!-- END \1 -->", re.S)


def check_milestone_prose_frozen(problems):
    for rel in tracked_files():
        if not rel.endswith(".md"):
            continue
        # A generated list (a file's own headlines, sections or entries) copies its titles: not a new reference.
        text = GENERATED_LIST.sub("", read(rel))
        n = len(MILESTONE_REF.findall(text))
        b = MILESTONE_PROSE_BASELINE.get(rel, 0)
        if n > b:
            problems.append(f"{rel}: {n} `Milestone N` reference(s), frozen at {b} -- "
                            f"name the milestone (docs/roadmap/roadmap.md) instead")


def check_milestones_are_named(problems):
    """Milestones are titles, not numbers -- that is what stopped the
    renumbering treadmill. A heading that reintroduces a number starts
    it again."""
    for rel in ROADMAP_FILES:
        for i, line in enumerate(read(rel).split("\n"), 1):
            if re.match(r"^#+ (~~)?Milestone \d", line):
                problems.append(f"{rel}:{i}: milestone heading is numbered -- "
                                f"milestones are named\n      {line.strip()[:90]}")


# The roadmap is ONE LINE PER ITEM (restructured 2026-08-18, from 2,939
# lines to ~750). Long enough that the ordering is readable at a glance
# is the entire point of it; the reasoning lives in docs/roadmap/details/.
ROADMAP_ITEM_MAX = 140

# The roadmap's open half (hand-edited) and the done half
# tools/gen/gen_roadmap.py moves ticked items and their long form into.
# The details are one file per roadmap group in docs/roadmap/details/, indexed
# by roadmap-details.md (gen_roadmap.py writes its list).
def details_files():
    d = os.path.join(REPO, "docs", "roadmap", "details")
    return tuple(sorted("docs/roadmap/details/" + f for f in os.listdir(d) if f.endswith(".md")))


ROADMAP_FILES = ("docs/roadmap/roadmap.md", "docs/roadmap/roadmap-details.md", *details_files(),
                 "docs/roadmap/roadmap-done.md", "docs/roadmap/roadmap-details-done.md")


def check_roadmap_items_are_one_line(problems):
    """The roadmap grew to 2,939 lines by accumulating a paragraph per
    item, and nobody could read the build order out of it any more. The
    rule that replaced it -- one line per item, detail in
    docs/roadmap/details/ -- is exactly the kind nobody remembers, so it is
    checked rather than stated: every convention this project has lost
    was one nothing verified."""
    text = read("docs/roadmap/roadmap.md")
    lines = text.split("\n")
    # THE GENERATED "Next up" BLOCK IS EXEMPT. gen_next_up.py copies each
    # marked item and appends its section name, so a hand-written item
    # that fits can still fail here as its own generated copy -- which is
    # a rule punishing the wrong line, in a file the author cannot edit.
    # The cap is about what somebody types; a derived line's length is a
    # consequence of it. Both are still checked at the source item.
    generated = False
    for i, line in enumerate(lines, 1):
        if "BEGIN next-up" in line:
            generated = True
        elif "END next-up" in line:
            generated = False
        if generated:
            continue
        if not re.match(r"^- \[[ x]\]", line):
            continue
        # A continuation line is an indented non-blank directly under an
        # item -- which is how a paragraph gets in.
        nxt = lines[i] if i < len(lines) else ""
        if nxt.startswith("  ") and nxt.strip():
            problems.append(f"docs/roadmap/roadmap.md:{i}: roadmap item wraps onto a "
                            f"second line -- move the detail to "
                            f"its group's file in docs/roadmap/details/\n      {line.strip()[:90]}")
        elif len(line) > ROADMAP_ITEM_MAX:
            problems.append(f"docs/roadmap/roadmap.md:{i}: roadmap item is "
                            f"{len(line)} chars (max {ROADMAP_ITEM_MAX})"
                            f"\n      {line.strip()[:90]}")


# A bugs.md or test-flakes.md entry: a headline, its date and rate, a pointer -- the evidence in its
# -details.md file under its title. Wider than a roadmap item, which carries no date or rate; a
# flake_retry `retry:` marker does not count, since the registry needs it on the line.
BROKEN_ENTRY_MAX = 300
BROKEN_LISTS = ("docs/roadmap/bugs.md", "docs/roadmap/test-flakes.md")


def check_broken_lists_are_one_line(problems):
    """bugs.md grew to 143 KB in 90 entries, the longest 9,197 characters,
    under a rule that said "one line each": a line with no length limit is
    a paragraph. Checking "is this already known broken?" cost a reader the
    whole file. Each entry is capped; its detail lives in the list's
    -details.md file under a heading that is its title, and a line that
    points there must have that heading."""
    for rel in BROKEN_LISTS:
        details = rel.replace(".md", "-details.md")
        heads = {l[4:].strip() for l in read(details).split("\n") if l.startswith("### ")} \
            if os.path.exists(os.path.join(REPO, details)) else set()
        for i, line in enumerate(read(rel).split("\n"), 1):
            if not line.startswith("- ["):
                continue
            n = len(re.sub(r"`retry: [^`]*`", "", line))
            if n > BROKEN_ENTRY_MAX:
                problems.append(f"{rel}:{i}: entry is {n} chars (max {BROKEN_ENTRY_MAX}) -- keep the "
                                f"headline, date and rate; the rest goes in {os.path.basename(details)} "
                                f"under a `### ` heading that is its title\n      {line[:90]}")
            m = re.match(r"- \[.\] (?:~~)?\*\*(.+?)\*\*", line)
            if os.path.basename(details) in line and (not m or m.group(1).strip() not in heads):
                problems.append(f"{rel}:{i}: points at {os.path.basename(details)}, which has no "
                                f"`### ` heading matching its bold title\n      {line[:90]}")


TRACK_STATUS = re.compile(r"^\*\*Status \((\d{4}-\d{2}-\d{2}); ((?:`[a-z0-9_/-]+:`(?:, )?)+)\):\*\* (.+)$")
TRACK_STATUS_MAX = 400


def check_track_status_lines(problems):
    """A roadmap section a track is being worked in carries ONE status line
    under its heading -- `**Status (DATE; `prefix:`):** last shipped ... (sha).
    Next: ...` -- so "where does X stand, what's next?" is answered from the
    repo, not from a session's memory. It goes stale silently unless checked:
    a commit whose subject starts with one of the line's prefixes, dated after
    the line, fails here until the line is brought up to that day. Every short
    sha the line names must be a commit."""
    git = lambda *a: subprocess.run(["git", *a], capture_output=True, text=True, cwd=REPO)
    if git("rev-parse", "--is-shallow-repository").stdout.strip() != "false":
        return                                     # a shallow clone (CI) has no history to compare
    newest = {}
    for i, line in enumerate(read("docs/roadmap/roadmap.md").split("\n"), 1):
        if not line.startswith("**Status ("):
            continue
        m = TRACK_STATUS.match(line)
        if not m:
            problems.append(f"docs/roadmap/roadmap.md:{i}: a track's status line is "
                            f"`**Status (YYYY-MM-DD; `prefix:`):** last shipped ... (sha). Next: ...`\n      {line[:90]}")
            continue
        if len(line) > TRACK_STATUS_MAX:
            problems.append(f"docs/roadmap/roadmap.md:{i}: status line is {len(line)} chars "
                            f"(max {TRACK_STATUS_MAX})\n      {line[:90]}")
        for sha in re.findall(r"\(([0-9a-f]{7,12})\)", m.group(3)):
            if git("cat-file", "-e", sha + "^{commit}").returncode != 0:
                problems.append(f"docs/roadmap/roadmap.md:{i}: status line names {sha}, which is no commit")
        for prefix in re.findall(r"`([a-z0-9_/-]+):`", m.group(2)):
            if prefix not in newest:
                r = git("log", "-1", "--format=%cs %h %s", "--grep", f"^{prefix}: ")
                newest[prefix] = r.stdout.strip()
            last = newest[prefix]
            if last and last[:10] > m.group(1):
                problems.append(f"docs/roadmap/roadmap.md:{i}: the `{prefix}:` track shipped after its status "
                                f"line's {m.group(1)} -- bring the line up to date (last shipped, next)"
                                f"\n      {last[:100]}")


def check_roadmap_details_headings_resolve(problems):
    """Every `###` in docs/roadmap/details/ (and roadmap-details-done.md)
    must name something that still exists: a roadmap SECTION, a roadmap
    ITEM (open, or done in roadmap-done.md), or a bugs.md or
    test-flakes.md entry.

    The pairing by TITLE is the whole mechanism -- CLAUDE.md sends a
    reader from an item to its long form by name, so a heading nobody
    can arrive at is detail that is written and never found. It drifts
    silently, because the two files are edited apart: an item gets
    reworded as the work progresses, or ticked and rephrased, and its
    heading keeps the old title. Eight had drifted when this check was
    written -- two of them section renames (`SMP` vs `SMP
    (multi-core)`), the rest items reworded in place.

    Matching is deliberately loose -- case, `~~`, `**`, and a trailing
    `-- DONE ...` are ignored, and a prefix counts -- because the rule
    is "a reader can find it", not "the strings are equal"."""
    import re as _re

    def norm(t):
        t = t.replace("~~", "").replace("**", "")
        t = _re.sub(r"\s+", " ", t).strip().lower()
        return _re.sub(r"\s*--\s*done\b.*$", "", t)

    targets = set()
    for rel in ("docs/roadmap/roadmap.md", "docs/roadmap/roadmap-done.md", "docs/roadmap/bugs.md",
                "docs/roadmap/test-flakes.md"):
        for line in read(rel).split("\n"):
            if line.startswith("## ") or line.startswith("### "):
                targets.add(norm(line.lstrip("# ")))
            m = _re.match(r"^- \[[ x]\] (.+)$", line)
            if m:
                n = norm(m.group(1))
                targets.add(n)
                targets.add(n.split(" -- ")[0].strip())
                # gen_roadmap.item_keys: a struck `~~Title~~ DONE ...` is its title
                s = _re.match(r"^~~(.+?)~~", m.group(1).strip())
                if s:
                    targets.add(norm(s.group(1)))
    targets.discard("")

    for rel in (*details_files(), "docs/roadmap/roadmap-details-done.md",
                "docs/roadmap/bugs-details.md", "docs/roadmap/test-flakes-details.md"):
        for i, line in enumerate(read(rel).split("\n"), 1):
            if not line.startswith("### "):
                continue
            n = norm(line[4:])
            if any(n == t or (len(t) > 25 and (n.startswith(t[:60]) or t.startswith(n[:60])))
                   for t in targets):
                continue
            problems.append(f"{rel}:{i}: heading matches no "
                            f"roadmap section, roadmap item, bugs.md or test-flakes.md entry -- "
                            f"rename it to match, or delete it\n      {line[:90]}")


def check_roadmap_done_sections_paired(problems):
    """roadmap-done.md keeps roadmap.md's `##`/`###` headings, and
    gen_roadmap.py finds a section's done half by its exact title: a
    section renamed in one file and not the other strands its done items
    with no pointer to them. Rename the two together."""
    have = {l.strip() for l in read("docs/roadmap/roadmap.md").split("\n")
            if l.startswith("## ") or l.startswith("### ")}
    for i, line in enumerate(read("docs/roadmap/roadmap-done.md").split("\n"), 1):
        if (line.startswith("## ") or line.startswith("### ")) and line.strip() not in have:
            problems.append(f"docs/roadmap/roadmap-done.md:{i}: section has no heading of "
                            f"the same title in docs/roadmap/roadmap.md -- rename it to "
                            f"match\n      {line[:90]}")


def check_roadmap_split_is_current(problems):
    """roadmap.md lists only what is NOT built: a ticked item, its long
    form, the per-section done counts and the At a glance table are all
    gen_roadmap.py's to move and write. A `- [x]` left in roadmap.md is
    the file growing back into the one nobody could read."""
    gen = toolpath.tool("gen_roadmap.py")
    r = subprocess.run([sys.executable, gen, "--check"],
                       capture_output=True, text=True, cwd=REPO)
    if r.returncode == 1:
        problems.append("docs/roadmap/roadmap.md and its done files are stale (a ticked "
                        "item not moved, or a count) -- run "
                        "tools/gen/gen_roadmap.py --write")
    elif r.returncode != 0:
        problems.append(f"tools/gen/gen_roadmap.py --check failed:\n{r.stderr.strip()[-600:]}")


def check_no_duplicate_roadmap_entries(problems):
    """Two of this repo's own roadmap edits duplicated an entry and one
    deleted three, all silently: nothing tests documentation, and a
    slice-replacement that lands on the wrong boundary looks fine in a
    diff nobody reads closely."""
    for rel in ROADMAP_FILES:
        text = read(rel)
        for kind, pattern in (("heading", r"^#{2,3} .+$"),
                              ("checkbox", r"^\s*- \[[ x]\] \*\*.+$")):
            seen = {}
            for i, line in enumerate(re.findall(pattern, text, re.M), 1):
                seen.setdefault(line.strip(), []).append(i)
            for line, hits in seen.items():
                if len(hits) > 1:
                    problems.append(f"{rel}: duplicated {kind} x{len(hits)}"
                                    f"\n      {line[:90]}")


# Docs big enough that a bulk edit is done with a script rather than by
# hand -- which is where the duplication risk lives.
BULK_EDITED = ("CLAUDE.md", "docs/roadmap/roadmap.md", *details_files(),
               "docs/roadmap/roadmap-done.md", "docs/roadmap/roadmap-details-done.md",
               "docs/decisions.md", "README.md", "kernel/shell/README.md",
               ".claude/skills/saunaos-feature-workflow/SKILL.md")


def check_no_duplicated_sections(problems):
    """A heading appearing twice in one document.

    This exists because it happened: an edit to CLAUDE.md used an end
    anchor that occurred EARLIER in the file than its start anchor, so
    `s[:start] + new + s[end:]` re-appended everything between them --
    2,673 lines, silently, and the file went from 3,094 lines to 5,789
    in a commit whose diff nobody could read at that size. Every heading
    in the second copy was a duplicate and nothing noticed.

    Headings are the cheap signal: a document with the same `##` twice
    is either duplicated or badly organised, and both want fixing."""
    for rel in BULK_EDITED:
        path = os.path.join(REPO, rel)
        if not os.path.exists(path):
            continue
        seen = {}
        for line in read(rel).split("\n"):
            if re.match(r"^#{2,3} \S", line):
                seen[line.strip()] = seen.get(line.strip(), 0) + 1
        for line, n in seen.items():
            if n > 1:
                problems.append(f"{rel}: heading appears {n} times -- a bulk "
                                f"edit may have duplicated a region"
                                f"\n      {line[:90]}")


def check_decisions_index_is_current(problems):
    """docs/decisions.md is generated from docs/decisions/. A stale index
    is the failure the generator exists to prevent -- an entry added to a
    file and never linked is invisible, which is how the hand-maintained
    version quietly stopped being an index."""
    gen = toolpath.tool("gen_decisions_index.py")
    r = subprocess.run([sys.executable, gen, "--check"],
                       capture_output=True, text=True, cwd=REPO)
    if r.returncode != 0:
        problems.append("docs/decisions.md is stale -- run "
                        "tools/gen/gen_decisions_index.py")


def check_keyboard_layout_names(problems):
    """tools/gen/gen_kbs.py's LAYOUTS is the one list of shipped layouts; the
    `Choice.<name>=` lines Settings shows must name exactly those, with
    the same display names. Without this the two drift silently: a
    layout with no line shows its raw XKB name, and a line with no layout
    is dead text. Needs no xkbcli -- LAYOUTS is plain data."""
    import gen_kbs
    import settings_decl
    rel = "data/usr/share/settings/system.conf [keyboard.layout]"
    keys = settings_decl.load("system").get("keyboard.layout", {})
    have = {k[len("Choice."):]: v for k, v in keys.items() if k.startswith("Choice.")}
    if have != gen_kbs.LAYOUTS:
        extra = sorted(set(have) - set(gen_kbs.LAYOUTS))
        missing = sorted(set(gen_kbs.LAYOUTS) - set(have))
        renamed = sorted(k for k in set(have) & set(gen_kbs.LAYOUTS)
                         if have[k] != gen_kbs.LAYOUTS[k])
        problems.append(f"{rel} disagrees with tools/gen/gen_kbs.py's LAYOUTS -- "
                        f"missing {missing}, extra {extra}, renamed {renamed}; "
                        "`python3 tools/gen/gen_kbs.py --choices` prints the lines")


def check_next_up_is_current(problems):
    """docs/roadmap/roadmap.md's "Next up" section is generated from the `**NEXT**`
    markers on the items themselves. A stale section is exactly what the
    generator exists to prevent: urgency claimed in one place and the
    work living in another, drifting the moment an item is reworded or
    ticked."""
    gen = toolpath.tool("gen_next_up.py")
    r = subprocess.run([sys.executable, gen, "--check"],
                       capture_output=True, text=True, cwd=REPO)
    if r.returncode != 0:
        problems.append("docs/roadmap/roadmap.md's Next up section is stale -- run "
                        "tools/gen/gen_next_up.py --write")


# Docs a session follows as CURRENT instructions. Decision entries, the
# roadmap's details and done halves, and design docs are records: "this
# lived in kernel/fs/tfs.c" is true there after the file is gone.
LIVE_DOCS = ("CLAUDE.md", "*/CLAUDE.md", "*/*/CLAUDE.md", ".claude/rules/*.md",
             ".claude/skills/*.md", ".claude/skills/*/*.md", ".claude/skills/*/*/*.md",
             "docs/README.md", "docs/architecture.md", "docs/gui-guidelines.md",
             "docs/conventions/*.md", "docs/guides/*.md", "docs/reference/*.md",
             "docs/tools/*.md", "docs/commands/*.md", "docs/roadmap/roadmap.md",
             "docs/roadmap/bugs.md", "docs/roadmap/test-flakes.md")
NAMED_PATH = re.compile(r"`((?:kernel|userland|tools|docs|data|configs)/"
                        r"[\w./-]+\.(?:c|h|py|sh|md|mk|conf|S|asm))`")


def check_named_paths_exist(problems):
    """A file a live doc names in backticks must exist. 94 did not when
    this was written, and some of them carried the doc's whole claim with
    them: a convention still citing the compositor's poison page two
    months after it was deleted. A history or a placeholder on purpose
    waives its line with `<!-- path-ok: <why> -->`."""
    import fnmatch
    tracked = set(subprocess.check_output(["git", "ls-files"], cwd=REPO,
                                          text=True).split("\n"))
    for rel in sorted(tracked):
        if not rel.endswith(".md") or not any(fnmatch.fnmatchcase(rel, g) for g in LIVE_DOCS):
            continue
        for i, line in enumerate(read(rel).split("\n"), 1):
            if "path-ok:" in line:
                continue
            for m in NAMED_PATH.finditer(line):
                path = m.group(1)
                if path not in tracked and not os.path.exists(os.path.join(REPO, path)):
                    problems.append(f"{rel}:{i}: `{path}` does not exist -- point at where "
                                    f"it lives now, or waive a history with "
                                    f"<!-- path-ok: why -->")


def check_conventions_index_is_current(problems):
    """docs/conventions/INDEX.md lists every convention's headline,
    generated from the area files: the hand-kept list had drifted until
    about a third of the headlines were in no index at all."""
    gen = toolpath.tool("gen_conventions_index.py")
    r = subprocess.run([sys.executable, gen, "--check"],
                       capture_output=True, text=True, cwd=REPO)
    if r.returncode != 0:
        problems.append(r.stderr.strip() or "docs/conventions/INDEX.md is stale -- "
                        "run tools/gen/gen_conventions_index.py --write")


def check_design_index_is_current(problems):
    """Every design doc opens with a `**Status: ...**` line, and
    docs/design/README.md groups them by it (gen_design_index.py): a
    doc saying "not implemented" over code the whole desktop runs on is
    what this replaced."""
    gen = toolpath.tool("gen_design_index.py")
    r = subprocess.run([sys.executable, gen, "--check"],
                       capture_output=True, text=True, cwd=REPO)
    if r.returncode != 0:
        problems.append(r.stderr.strip() or "docs/design/README.md is stale -- "
                        "run tools/gen/gen_design_index.py --write")


def check_section_tocs_are_current(problems):
    """Each long skill reference opens with the list of its `## ` sections
    (gen_section_tocs.py): read one section at a time, a 180 KB file without
    one is read whole to find it."""
    gen = toolpath.tool("gen_section_tocs.py")
    r = subprocess.run([sys.executable, gen, "--check"], capture_output=True, text=True, cwd=REPO)
    if r.returncode != 0:
        problems.append(r.stderr.strip() or "a reference's section list is stale -- "
                        "run tools/gen/gen_section_tocs.py --write")


BIG_DOC_BYTES = 150 * 1024
LIST_MARKER = re.compile(r"^<!-- (HEADLINES|SECTIONS|ENTRIES): generated", re.M)


def check_big_docs_have_a_list(problems):
    """A tracked .md over 150 KB opens with a generated list of what is in
    it -- gen_section_tocs.py's, or the conventions' or decisions' own --
    so it is read by `head` and a grep, never whole."""
    tracked = subprocess.check_output(["git", "ls-files", "*.md"], cwd=REPO, text=True)
    for rel in tracked.split("\n"):
        path = os.path.join(REPO, rel)
        if rel and os.path.isfile(path) and os.path.getsize(path) > BIG_DOC_BYTES \
                and not LIST_MARKER.search(read(rel)):
            problems.append(f"{rel}: {os.path.getsize(path) // 1024} KB and no generated list of "
                            f"its sections -- run tools/gen/gen_section_tocs.py --write")


def check_toolkit_index_is_current(problems):
    """docs/reference/toolkit.md is generated from the ring-3 toolkit headers' top
    comments. Stale, it hides exactly the helper a session was about to
    rewrite -- the reason it exists (gen_toolkit_index.py)."""
    gen = toolpath.tool("gen_toolkit_index.py")
    r = subprocess.run([sys.executable, gen, "--check"],
                       capture_output=True, text=True, cwd=REPO)
    if r.returncode != 0:
        problems.append("docs/reference/toolkit.md is stale or a header has no top comment -- "
                        "run tools/gen/gen_toolkit_index.py (" + r.stdout.strip().splitlines()[0] + ")")


def check_internal_doc_links(problems):
    """A relative link from one doc to another that does not exist. The
    roadmap split produced exactly this: a pointer to a `## Details`
    section that had moved to its own file."""
    for rel in tracked_files():
        if not rel.endswith(".md"):
            continue
        base = os.path.dirname(os.path.join(REPO, rel))
        for i, line in enumerate(read(rel).split("\n"), 1):
            for target in re.findall(r"\]\(([^)#:]+\.md)[)#]", line):
                if not os.path.exists(os.path.join(base, target)):
                    problems.append(f"{rel}:{i}: link to a file that does not "
                                    f"exist: {target}")


def check_tools_are_documented(problems):
    """Every tool in tools/ has an entry in docs/tools/<its folder>.md, and
    docs/tools.md's generated folder index is current.

    A tool nobody documented is a tool the next session rewrites from
    scratch, which is the cost tools/ exists to avoid. The reference was
    one 9,600-line docs/tools.md until tools/ was split into folders; each
    folder's entries now live in its own file, so the check asks THAT
    file -- a tool moved to another folder needs its entry moved with it.

    Deliberately a NAME check and nothing more: it says the tool is
    mentioned, not that what is written about it is still true.
    """
    for name, path in sorted(toolpath.all_tools().items()):
        folder = os.path.relpath(os.path.dirname(path), toolpath.TOOLS)
        ref = "docs/tools/" + folder.replace("/", "-") + ".md"
        if not os.path.exists(os.path.join(REPO, ref)):
            problems.append(f"{ref} does not exist -- every tools/ folder has a reference "
                            f"file ({os.path.relpath(path, REPO)})")
        elif name not in read(ref):
            problems.append(f"{os.path.relpath(path, REPO)} is not mentioned in {ref} -- "
                            "add an entry; it is the full reference")
    r = subprocess.run([sys.executable, toolpath.tool("gen_tools_index.py"), "--check"],
                       cwd=REPO, capture_output=True, text=True)
    if r.returncode != 0:
        problems.append((r.stdout or r.stderr).strip() or "gen_tools_index.py --check failed")


# Commands that are real but are not something a person types at a
# prompt, so a page for them would document the wrong thing. Each line
# is a reason, not an apology.
# Programs only an optional build puts in /usr/bin, by the script that
# does: their pages are required whether or not this checkout built them.
OPTIONAL_BUILD_COMMANDS = {
    "scummvm": "tools/build/build_scummvm.sh",       # make scummvm EXTRAS=1
    "sdl2-config": "tools/build/stage_sdk.py",       # with a cross toolchain
}

COMMAND_PAGE_EXEMPT = {
    "init":  "pid 1, spawned by the kernel -- nobody runs it",
    "hello": "the smallest possible ELF, a loader fixture",
    "gui3":  "an alias for `gui`, kept so older notes still resolve",
    "nano":  "an alias for `edit`",
    "gcc":   "the same program as `cc` (docs/commands/cc.md), under GCC's own name",
    "g++":   "the same program as `c++` (docs/commands/c++.md), under GCC's own name",
    "sh":    "the same program as `dash` (docs/commands/dash.md), under POSIX's name",
}


def check_every_driver_is_listed(problems):
    """Every DRIVER_DECLARE has a row in docs/reference/devices.md.

    A hand-written inventory drifts -- LICENSE's did, twice, which is
    why check_licenses.py exists. This is the same guard for the driver
    list: it checks the NAME appears, not that what the page says about
    the driver is true, because nothing static can read a match table
    and know what hardware it means.
    """
    page = read("docs/reference/devices.md")
    if page is None:
        problems.append("docs/reference/devices.md is missing")
        return
    for rel in tracked_files():
        if not rel.startswith("kernel/") or not rel.endswith(".c"):
            continue
        body = read(rel)
        if body is None:
            continue
        for name in re.findall(r'DRIVER_DECLARE\(\s*"([^"]+)"', body):
            if f"`{name}`" not in page:
                problems.append(f"{rel}: driver `{name}` has no row in "
                                f"docs/reference/devices.md")


def shell_commands():
    """Every command a person can type: /bin programs and shell builtins.

    The /bin list comes from the SEED TREE rather than from
    userland/utils/*.c, because the Makefile renames three of them on the
    way in (tests/echo -> echo_test and friends) and the name on disk is
    the name people type. The builtins come from SHELL_BUILTINS, the
    table dispatch() runs, which is the only authority on what it handles.

    THERE ARE TWO SHELLS AND BOTH ARE ASKED. This used to read only
    kernel/shell/shell.c, which was right when the kernel shell was the only one
    with builtins -- but /bin/tosh has its own, and the ones that are
    NOT also kernel builtins were invisible to this check. `jobs` and
    `fg` were the first two, and they are exactly the shape of thing
    that ships undocumented: a builtin whose page nothing demands.
    """
    names = set()
    for d in ("bin", "usr/bin"):
        seed_bin = os.path.join(REPO, "seed", "sync", d)
        if os.path.isdir(seed_bin):
            for n in os.listdir(seed_bin):
                if os.path.isfile(os.path.join(seed_bin, n)):
                    names.add(n)
    # /usr/bin is the NATIVE TOOLCHAIN's (make native-toolchain), which
    # most checkouts never build -- so its programs come from the build
    # scripts' own lists (the compiler's and make's), and their pages are
    # required whether or not this seed tree carries them.
    for script in ("build_native_toolchain.sh", "build_native_make.sh"):
        keep = re.search(r'^KEEP_BIN=\(([^)]*)\)', read(f"tools/build/{script}") or "", re.M)
        names.update(keep.group(1).split() if keep else ())
    # The same for what a build only a toolchain or a fetch makes -- CI's
    # clean clone has neither: each counts while the script that installs
    # it still names its usr/bin path.
    for name, script in OPTIONAL_BUILD_COMMANDS.items():
        if f"usr/bin/{name}" in (read(script) or ""):
            names.add(name)
    # The kernel shell's builtins are one table, SHELL_BUILTINS.
    table = re.search(r'SHELL_BUILTINS\[\] = \{(.*?)\n\};', read("kernel/shell/shell.c"), re.S)
    for m in re.finditer(r'\{ "([a-z0-9_]+)",', table.group(1) if table else ""):
        names.add(m.group(1))
    # tosh's: tosh_builtins[]. `.`, `:` and `[` are on `source`'s and `test`'s pages.
    table = re.search(r'tosh_builtins\[\] = \{(.*?)\n\};', read("userland/libs/base/tosh_builtin.c"), re.S)
    for m in re.finditer(r'\{ "([a-z0-9_]+)",', table.group(1) if table else ""):
        names.add(m.group(1))
    return names


def check_every_command_has_a_page(problems):
    """Every command has a page in docs/commands/, and every page a command.

    THE HALF THAT MATTERS IS THE FIRST ONE. A command that ships with no
    documentation is not discovered by anybody reading the docs -- it is
    discovered by somebody typing `help` and finding a name nothing
    explains. docs/roadmap/roadmap.md has wanted "a check that every builtin
    actually has a page" since the man-pages milestone was written.

    The second half catches the opposite drift: a page for a command
    that has been deleted or renamed, which is worse than no page,
    because it reads as current.

    It needs the SEED TREE to exist (`make iso`), which preflight always
    runs first. Skipped rather than failed when it does not, so a bare
    `check_docs.py` in a fresh checkout still does its other work.
    """
    seed_bin = os.path.join(REPO, "seed", "sync", "bin")
    if not os.path.isdir(seed_bin):
        return
    pages_dir = os.path.join(REPO, "docs", "commands")
    if not os.path.isdir(pages_dir):
        problems.append("docs/commands/ does not exist -- one page per command")
        return
    pages = {os.path.splitext(n)[0] for n in os.listdir(pages_dir)
             if n.endswith(".md")}
    commands = shell_commands()

    for name in sorted(commands - pages):
        if name in COMMAND_PAGE_EXEMPT:
            continue
        problems.append(f"`{name}` has no docs/commands/{name}.md")
    for name in sorted(pages - commands - {"README"}):
        problems.append(f"docs/commands/{name}.md documents nothing that "
                         f"exists -- renamed or deleted?")


def check_commands_index_is_current(problems):
    """docs/commands/README.md's index matches the pages on disk.

    The coverage check above refuses a command with no page; this
    refuses a page nobody can FIND. Both halves are needed -- a page
    that exists and is unlinked is documentation only somebody who
    already knew about it will read.
    """
    gen = toolpath.tool("gen_commands_index.py")
    if not os.path.isfile(gen):
        return
    r = subprocess.run([sys.executable, gen, "--check"],
                        capture_output=True, text=True)
    if r.returncode != 0:
        problems.append((r.stdout or r.stderr).strip() or
                         "docs/commands/README.md is stale -- run "
                         "tools/gen/gen_commands_index.py")


# C string escapes that appear in a usage line. \n is the only one that
# matters in practice (a two-line synopsis), but a literal backslash has
# to be handled or the unescaping corrupts a Windows-ish path example.
def _unescape(text):
    return text.replace('\\n', '\n').replace('\\t', '\t').replace('\\"', '"')


def usage_string(body):
    """The program's usage text, from either form, or None.

    `cmd_usage("...")` directly, or `cmd_usage(NAME)` where NAME is a
    file-scope constant built from one or more adjacent literals:

        static const char *USAGE =
            "mount [-r] ... <mountpoint>\n"
            "       mount     list what is mounted";

    Adjacent literals are concatenated the way C does, so a synopsis
    split over lines compares as the one string a reader sees.
    """
    m = re.search(r'cmd_usage\(\s*"((?:[^"\\]|\\.)*)"', body)
    if m:
        return _unescape(m.group(1))

    m = re.search(r'cmd_usage\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)', body)
    if not m:
        return None
    name = m.group(1)

    # The constant's definition: a #define or a file-scope char pointer
    # or array, followed by one or more adjacent string literals.
    decl = re.search(
        r'(?:#\s*define\s+' + re.escape(name) + r'\b'
        r'|(?:static\s+)?const\s+char\s*\*?\s*' + re.escape(name) +
        r'(?:\s*\[\s*\])?\s*=)'
        r'((?:\s*"(?:[^"\\]|\\.)*")+)', body)
    if not decl:
        return None
    parts = re.findall(r'"((?:[^"\\]|\\.)*)"', decl.group(1))
    return _unescape("".join(parts))


def command_sources():
    """(name, path) of every /bin command's main() source: userland/utils/<name>.c,
    and <name>.c in each program directory under utils/ and services/
    (docs/design/tree-design.md, stage 4). Sorted by name."""
    out = []
    utils = os.path.join(REPO, "userland", "utils")
    for top in (utils, os.path.join(REPO, "userland", "services")):
        if not os.path.isdir(top):
            continue
        for n in os.listdir(top):
            p = os.path.join(top, n)
            if n.endswith(".c") and top == utils and os.path.isfile(p):
                out.append((n[:-2], p))
            elif os.path.isfile(os.path.join(p, n + ".c")):
                out.append((n, os.path.join(p, n + ".c")))
    return sorted(out)


def check_command_synopsis_matches(problems):
    """A page's Synopsis is the program's own cmd_usage() string.

    ONLY WHERE THE PROGRAM DECLARES ONE. Most /bin programs do; the rest
    take no arguments or print their own help, and there is nothing to
    compare against. Checking where it is possible is worth more than a
    rule that applies everywhere and verifies nothing.

    This is the anti-drift half of the folder: the PROSE on a page is
    what only a person can write and no script should police, while the
    SYNTAX is exactly what goes quietly wrong when a flag is added.

    **IT USED TO MATCH ONLY A STRING LITERAL, AND FOUR PROGRAMS ESCAPED
    IT SILENTLY** -- `mount`, `umount`, `grep` and `mkpart` all pass a
    named `USAGE` constant. `mount`'s source argument then grew a whole
    new form (a device name) with nothing comparing the page against the
    program, which is precisely what this check exists to catch. A
    skipped program looked identical to a program with no usage at all,
    so the gap could not be seen from the output either.

    Both forms are resolved now, including a constant built from several
    adjacent literals -- `mount`'s spans two lines, and taking only the
    first would have compared half a synopsis and called it a match.
    """
    pages_dir = os.path.join(REPO, "docs", "commands")
    if not os.path.isdir(pages_dir):
        return
    sources = command_sources()
    if not sources:
        problems.append("no command sources under userland/utils/ or userland/services/ -- "
                        "check_docs.py's command_sources() no longer matches the tree")
        return
    for name, src in sources:
        page = os.path.join(pages_dir, name + ".md")
        if not os.path.isfile(page):
            continue  # the coverage check above already said so
        body = open(src, encoding="utf-8").read()
        usage = usage_string(body)
        if usage is None:
            continue
        # A page carries the usage inside a Markdown code block, which
        # is indented four spaces on EVERY line. Compare against both
        # forms rather than stripping indentation away: keeping it exact
        # means a synopsis whose own alignment drifts is still caught,
        # which matters for the two-line ones.
        indented = "\n".join("    " + ln for ln in usage.split("\n"))
        text = open(page, encoding="utf-8").read()
        if usage not in text and indented not in text:
            problems.append(f"docs/commands/{name}.md does not carry the "
                             f"program's own usage line: {usage!r}")


def _literals(text):
    """C's adjacent string literals at the start of `text`, joined."""
    m = re.match(r'((?:\s*"(?:[^"\\]|\\.)*")+)', text)
    if not m:
        return None
    return _unescape("".join(re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1))))


def uargs_table(body):
    """A program's base/uargs.h table, or None: (name, usage forms, long
    options, short options, command names)."""
    prog = re.search(r'struct\s+uargs_prog\s+\w+\s*=\s*\{(.*?)\n\};', body, re.S)
    if not prog:
        return None
    block = prog.group(1)
    name = re.search(r'\.name\s*=\s*"([^"]+)"', block)
    usage = re.search(r'\.usage\s*=\s*(.*)', block, re.S)
    if name and usage:
        name, usage = name.group(1), _literals(usage.group(1)) or ""
    else:
        # Positional: { "name", "usage" "more usage", ... }
        pos = re.match(r'\s*"([^"]+)"\s*,(.*)', block, re.S)
        if not pos:
            return None
        name, usage = pos.group(1), _literals(pos.group(2))
        if usage is None:
            return None
    longs, shorts, cmds = [], [], []
    opts = re.search(r'struct\s+uargs_opt\s+\w+\[\]\s*=\s*\{(.*?)\n\};', body, re.S)
    if opts:
        for lng, sh in re.findall(r"\{\s*(?:\"([^\"]+)\"|0)\s*,\s*(?:'(.)'|0)\s*,", opts.group(1)):
            if lng:
                longs.append(lng)
            if sh:
                shorts.append(sh)
    table = re.search(r'struct\s+uargs_cmd\s+\w+\[\]\s*=\s*\{(.*?)\n\};', body, re.S)
    if table:
        cmds = re.findall(r'\{\s*"([^"]+)"\s*,', table.group(1))
    return name, usage.split("\n"), longs, shorts, cmds


def check_command_options_documented(problems):
    """A program built on base/uargs.h declares its options and commands
    in a table; its page must carry the usage line(s) and name every one
    of them. The table is what -h/--help prints, so this is the page and
    the help agreeing -- the part a person adding a flag forgets."""
    pages_dir = os.path.join(REPO, "docs", "commands")
    if not os.path.isdir(pages_dir):
        return
    for cmd, src in command_sources():
        page = os.path.join(pages_dir, cmd + ".md")
        if not os.path.isfile(page):
            continue
        t = uargs_table(open(src, encoding="utf-8").read())
        if t is None:
            continue
        name, forms, longs, shorts, cmds = t
        text = open(page, encoding="utf-8").read()
        rel = f"docs/commands/{os.path.basename(page)}"
        for form in forms:
            if f"{name} {form}".rstrip() not in text:
                problems.append(f"{rel} does not carry the usage line {name} {form!r}")
        for lng in longs:
            if f"--{lng}" not in text:
                problems.append(f"{rel} does not mention --{lng}, which {name} accepts")
        for sh in shorts:
            if not re.search(r"(?<![\w-])-" + re.escape(sh) + r"(?![\w])", text):
                problems.append(f"{rel} does not mention -{sh}, which {name} accepts")
        for c in cmds:
            if f"`{c}" not in text and f"`{name} {c}" not in text:
                problems.append(f"{rel} does not name the command `{c}`, which {name} accepts")


def check_w16_calls_documented(problems):
    """Every call w16 answers has its `Name(...)` / `Windows:` / `w16:` block
    above its handler, and a stand-in (task16.c's PARTLY) its `Why:`,
    `Notice:` and `Whole:` too -- the pages Help, Retro Launcher's About and
    Why?, and `w16 --why` show are generated from them
    (tools/gen/gen_w16_calls.py, which says the format)."""
    import gen_w16_calls
    _, _, found = gen_w16_calls.collect()
    problems.extend(f"w16 calls: {p} -- tools/gen/gen_w16_calls.py says the format" for p in found)


def main():
    problems = []
    for check in (check_no_changelog_pointers,
                  check_roadmap_has_no_versions,
                  check_milestone_prose_frozen,
                  check_milestones_are_named,
                  check_no_duplicate_roadmap_entries,
                  check_roadmap_details_headings_resolve,
                  check_roadmap_items_are_one_line,
                  check_roadmap_done_sections_paired,
                  check_roadmap_split_is_current,
                  check_no_duplicated_sections,
                  check_decisions_index_is_current,
                  check_keyboard_layout_names,
                  check_next_up_is_current,
                  check_design_index_is_current,
                  check_section_tocs_are_current,
                  check_big_docs_have_a_list,
                  check_broken_lists_are_one_line,
                  check_track_status_lines,
                  check_conventions_index_is_current,
                  check_named_paths_exist,
                  check_toolkit_index_is_current,
                  check_internal_doc_links,
                  check_tools_are_documented,
                  check_every_driver_is_listed,
                  check_every_command_has_a_page,
                  check_commands_index_is_current,
                  check_command_synopsis_matches,
                  check_command_options_documented,
                  check_w16_calls_documented):
        check(problems)

    if not problems:
        print("check_docs: ok -- no dead changelog pointers, no numbered or "
              "versioned milestones, no duplicated roadmap entries, one line "
              "per roadmap item, the decisions index, Next up and the "
              "toolkit index are current, no broken "
              "doc links, every tool documented, every command has a page "
              "and a link, every driver listed, the keyboard layout names "
              "match gen_kbs.py, every w16 call documented")
        return 0

    print(f"check_docs: {len(problems)} problem(s)\n")
    for p in problems:
        print(f"  {p}")
    print("\nSee CLAUDE.md's \"prefer facts that cannot go stale\" rule.")
    return 1


if __name__ == "__main__":
    sys.exit(main())
