#!/usr/bin/env python3
"""tools/dev/docsearch.py -- is there already a doc about X? Searches every doc's headlines.

    tools/t docs page flip              headlines containing every word
    tools/t docs page flip --body       ...and lines of prose, when no headline has them
    tools/t docs scheduler --all        every hit, not the first 25

A headline is a heading (`#`..`####`), a roadmap item (`- [ ]` / `- [x]`),
or a convention's bold lead (`- **...**` at the start of a line). Those
are what a reader scans for, so a match there is the answer and a match
in a paragraph is only a lead. Every word must appear (case ignored);
whole-word hits rank above parts of words, a title above an entry, open
work above done, and a shorter headline above a longer one.

Searches the tracked Markdown under docs/, every CLAUDE.md and
.claude/rules/ -- not the generated indexes (decisions.md,
conventions/INDEX.md, design/README.md, tools.md), which only repeat the
headlines that are already searched where they live.
"""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402

REPO = toolpath.REPO
GENERATED = {"docs/decisions.md", "docs/conventions/INDEX.md", "docs/design/README.md",
             "docs/tools.md", "docs/reference/toolkit.md", "docs/commands.md"}
LIMIT = 25

# kind -> rank: lower sorts first
KIND = {"title": 0, "heading": 1, "rule": 2, "open": 2, "done": 4, "prose": 5}


def files():
    out = subprocess.check_output(["git", "ls-files", "-z", "*.md"], cwd=REPO,
                                  text=True).split("\0")
    for f in out:
        if not f or f in GENERATED or "/upstream/" in f or "third_party" in f:
            continue
        if f.startswith("docs/") or f.endswith("CLAUDE.md") or f.startswith(".claude/rules/"):
            yield f


def headlines(path):
    """(line number, kind, text) for every headline in a file."""
    fenced = False
    for n, line in enumerate(open(os.path.join(REPO, path), encoding="utf-8",
                                  errors="replace"), 1):
        line = line.rstrip("\n")
        if line.lstrip().startswith("```"):
            fenced = not fenced
            continue
        if fenced:
            continue
        m = re.match(r"^(#{1,4}) (.+)$", line)
        if m:
            yield n, "title" if len(m.group(1)) == 1 else "heading", m.group(2)
            continue
        m = re.match(r"^\s*- \[([ x])\] (.+)$", line)
        if m:
            yield n, "done" if m.group(1) == "x" else "open", m.group(2)
            continue
        m = re.match(r"^- \*\*(.+?)(\*\*|$)", line)
        if m:
            yield n, "rule", m.group(1)


def plain(s):
    return re.sub(r"[`*~\[\]]", "", s)


def score(text, words):
    """None unless every word is in the text; else a sort key."""
    low = plain(text).lower()
    if not all(w in low for w in words):
        return None
    whole = sum(1 for w in words if re.search(r"\b" + re.escape(w) + r"\b", low))
    return (-whole, len(low))


def main(argv):
    if not argv or argv[0] in ("-h", "--help"):
        print(__doc__.split("\n\n", 1)[1].split("\n\nA headline")[0])
        return 0 if argv else 2
    body = "--body" in argv
    limit = None if "--all" in argv else LIMIT
    words = [w.lower() for w in argv if not w.startswith("--")]
    if not words:
        print(__doc__.split("\n\n", 1)[1].split("\n\nA headline")[0])
        return 2
    hits = []
    for f in files():
        for n, kind, text in headlines(f):
            s = score(text, words)
            if s is not None:
                hits.append((KIND[kind], *s, f, n, kind, text))
    if body and not hits:
        for f in files():
            for n, line in enumerate(open(os.path.join(REPO, f), encoding="utf-8",
                                          errors="replace"), 1):
                s = score(line, words)
                if s is not None:
                    hits.append((KIND["prose"], *s, f, n, "prose", line.strip()))
    hits.sort()
    if not hits:
        print(f"docsearch: no headline has all of: {' '.join(words)}"
              + ("" if body else " -- try --body"))
        return 1
    for _, _, _, f, n, kind, text in hits[:limit]:
        print(f"{f}:{n}  [{kind}] {plain(text)[:110]}")
    if limit and len(hits) > limit:
        print(f"... {len(hits) - limit} more (--all)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
