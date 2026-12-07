#!/usr/bin/env python3
"""A record that preflight passed on THIS tree, and a check against it.

    T=$(python3 tools/lib/preflight_stamp.py --tree)   # preflight.sh, at its start
    python3 tools/lib/preflight_stamp.py --write --tree "$T"   # ...and on PASS
    python3 tools/lib/preflight_stamp.py           # does the stamp cover this tree?

WHY. `update_server.py --publish` releases a build to the machines that
track `stable`, and "publish after the tests" was only a habit. The
stamp makes it a check: preflight writes it on PASS, and --publish
refuses a build it does not cover (`--force` overrides, and says so) --
Fedora's Bodhi and apt staging repositories gate promotion on a test
result the same way.

WHAT "THIS TREE" MEANS. The git TREE hash of every tracked and untracked,
non-ignored file, built in a scratch index -- so an edit, a new file or
a checkout all change it, and nothing about the real index or stash is
touched. `.claude/` and `.mcp.json` are left out: session tooling, not
build input, and they change on their own. And the staging tree must not
have been re-seeded since (`build/.seeded` no newer than the stamp),
since the same sources can be rebuilt with a different configuration.

AND "THIS CONFIGURATION". The stamp also keeps what the build was
configured from: build/conf.mk (build.conf with its profile or local
overrides), build/seed-overrides, and every BUILD knob set in the
environment or in MAKEFLAGS' variable part (`make verify HZ=100`) --
build_knobs() reads which from the Makefile, leaving out what only
`make run` reads and V/VERBOSE. That is what lets
`update_server.py --publish --restamp` rebuild a COMMITTED tree preflight
already passed -- only the build's commit id differs -- without running
preflight again: it refuses unless tree and configuration both match,
and rebuilds from clean, so nothing built by hand since can slip in.

AND PROSE. A tree that differs from the stamp's ONLY under docs/ (and in
CLAUDE.md files) -- the
docs sweep committed after the gate -- is accepted by --restamp too:
it rebuilds from clean anyway, then re-runs the static checks, which
read the docs' shapes. Not the docs the build or a gate test reads as
data (GATE_DOCS): those change the image or what a test ran on, so they
need the whole gate -- unless every gate check that reads them is named
in CHECKED_DOCS, which --restamp then runs too (docs/commands/: seconds,
not a second preflight). CI's path filters (`paths-ignore: docs/**`) are the shape.
"""
import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile

import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
REPO = toolpath.REPO
STAMP = os.path.join(REPO, "build", ".preflight-pass")
SEEDED = os.path.join(REPO, "build", ".seeded")
CONF_MK = os.path.join(REPO, "build", "conf.mk")
QUIET = {"V", "VERBOSE"}   # how much make prints, nothing it builds
OVERRIDES = os.path.join(REPO, "build", "seed-overrides")
EXCLUDE = (":!.claude", ":!.mcp.json")
# What a change cannot reach the build or the tests through: docs/, and
# every CLAUDE.md (the docs sweep edits both)...
PROSE = ("docs/",)
PROSE_NAMES = ("CLAUDE.md",)
# ...EXCEPT these, which the build or a gate test reads as DATA: boot-flags.md is
# compiled (gen_bootwords.py -> bootwords.h; menuconfig.py), drivers.md is
# archive_hostcheck's content. A NEW INPUT UNDER docs/ JOINS THIS LIST, or
# CHECKED_DOCS, or a change to it publishes untested.
GATE_DOCS = ("docs/reference/boot-flags.md", "docs/decisions/drivers.md")
# Data a restamp may still take, with the gate checks that read it run again on the
# rebuild (after the static checks): docs/commands/ is copied into the image
# (/usr/share/doc/cmd), which no preflight test reads, and rendered by umd_hostcheck;
# check_docs, a static check, holds its usage strings to the code. A NEW READER IN
# THE GATE JOINS ITS LIST.
CHECKED_DOCS = {"docs/commands/": ("tools/hostchecks/umd_hostcheck.py",)}


def tree_state():
    """The tree hash of the working tree as it is now, or None without git."""
    with tempfile.TemporaryDirectory() as tmp:
        env = dict(os.environ, GIT_INDEX_FILE=os.path.join(tmp, "index"))
        try:
            subprocess.run(["git", "read-tree", "HEAD"], cwd=REPO, env=env, check=True,
                           capture_output=True)
            # An exclude git ALREADY ignores must not be named: `git add`
            # refuses a pathspec that names an ignored file, and the stamp
            # silently went unwritten once .mcp.json was in info/exclude.
            excl = [e for e in EXCLUDE
                    if subprocess.run(["git", "check-ignore", "-q", e[2:]], cwd=REPO,
                                      capture_output=True).returncode != 0]
            subprocess.run(["git", "add", "-A", "--", ".", *excl], cwd=REPO, env=env,
                           check=True, capture_output=True)
            return subprocess.run(["git", "write-tree"], cwd=REPO, env=env, check=True,
                                  capture_output=True, text=True).stdout.strip()
        except (OSError, subprocess.CalledProcessError):
            return None


def changed_paths(old_tree, new_tree):
    """Every path that differs between two tree hashes, or None (git could not say)."""
    try:
        out = subprocess.run(["git", "diff-tree", "-r", "--name-only", old_tree, new_tree], cwd=REPO,
                             check=True, capture_output=True, text=True).stdout
    except (OSError, subprocess.CalledProcessError):
        return None
    return [p for p in out.splitlines() if p]


def is_prose(path):
    if path.startswith(GATE_DOCS):
        return False
    return os.path.basename(path) in PROSE_NAMES or path.startswith(PROSE)


def checks_for(paths):
    """The gate checks --restamp runs again for these changed paths (CHECKED_DOCS), each once."""
    out = []
    for prefix, checks in CHECKED_DOCS.items():
        if any(p.startswith(prefix) for p in paths):
            out += [c for c in checks if c not in out]
    return out


def prose_drift():
    """The paths by which this tree differs from the stamp's, when every one is prose and
    at least one differs; else None."""
    stamp = read()
    now = tree_state()
    if not stamp or not now or stamp["tree"] == now:
        return None
    paths = changed_paths(stamp["tree"], now)
    return paths if paths and all(is_prose(p) for p in paths) else None


def _read(path):
    try:
        with open(path) as fh:
            return fh.read()
    except OSError:
        return None


# Where the Makefile's `make run` section starts: a knob read only below it changes how a guest
# BOOTS (MEM, CPUS, WINDOW, UEFI, LIVE...), never what is built.
RUN_SECTION = "# --- ONE QEMU RUN RECIPE"
MAKE_OWN = {"CURDIR", "MAKE", "MAKECMDGOALS", "MAKEFLAGS", "MAKELEVEL", "SHELL"}


def build_knobs(makefile=None, conf=None):
    """The names a build reads from the environment: referenced above the run section and either
    never assigned (NOGPL, MENU -- `ifeq ($(NOGPL),1)`) or only `?=`-assigned (HZ), plus conf.mk's
    `?=` names. A plain `=` or `:=` overrides the environment, so it is no knob."""
    text = _read(makefile or os.path.join(REPO, "Makefile")) or ""
    build = text.split(RUN_SECTION, 1)[0]
    refs = set(re.findall(r"\$[({]([A-Z][A-Z0-9_]*)[)}]", build))
    refs |= set(re.findall(r"^\s*ifn?def\s+([A-Z][A-Z0-9_]*)", build, re.M))
    ops = {}
    for name, op in re.findall(r"^\s*(?:export\s+|override\s+)?([A-Z][A-Z0-9_]*)\s*(\?=|::?=|\+=|=)", text, re.M):
        ops.setdefault(name, set()).add(op)
    names = {n for n in refs if ops.get(n, {"?="}) == {"?="}}
    names |= set(re.findall(r"^([A-Z][A-Z0-9_]*)\s*\?=", _read(conf or CONF_MK) or "", re.M))
    return names - QUIET - MAKE_OWN


def _makeflags_vars(flags):
    """`make verify HZ=100` hands HZ=100 to preflight's makes in MAKEFLAGS, after " -- "."""
    if " -- " not in flags:
        return {}
    out = {}
    for word in flags.split(" -- ", 1)[1].split():
        name, eq, value = word.partition("=")
        if eq and re.fullmatch(r"[A-Z][A-Z0-9_]*", name):
            out[name] = value
    return out


def config_state(environ=None):
    """What the build is configured from: {"files": a hash of conf.mk and seed-overrides,
    "env": {knob: value} for each build knob the environment or MAKEFLAGS sets}."""
    environ = os.environ if environ is None else environ
    knobs = build_knobs()
    given = dict(environ)
    given.update(_makeflags_vars(environ.get("MAKEFLAGS", "")))
    env = {n: given[n] for n in sorted(knobs) if n in given}
    h = hashlib.sha256()
    for path in (CONF_MK, OVERRIDES):
        h.update(f"{os.path.basename(path)}\0{_read(path)}\0".encode())
    return {"files": h.hexdigest()[:16], "env": env}


def write(path=None, tree=None):
    """`tree`: the tree the gate STARTED on. tools/ and docs/ stay editable under a running
    test (tree_lock.py), so the tree at the end may hold edits the gate never ran -- and the
    stamp says what was tested, so a tree that moved is refused at publish."""
    state = tree or tree_state()
    if not state:
        return 1
    path = path or STAMP
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as fh:
        json.dump({"tree": state, "config": config_state()}, fh)
        fh.write("\n")
    return 0


def read():
    """The stamp as written, or None (none, or the older bare tree hash)."""
    try:
        with open(STAMP) as fh:
            s = json.load(fh)
        return s if isinstance(s, dict) and "tree" in s and "config" in s else None
    except (OSError, ValueError):
        return None


def config_diff(was, now):
    """In words, how configuration `now` differs from `was`; "" when it does not."""
    out = [f"{k}={now['env'].get(k, '(unset)')} (preflight had {was['env'].get(k, '(unset)')})"
           for k in sorted(set(was["env"]) | set(now["env"])) if was["env"].get(k) != now["env"].get(k)]
    if was["files"] != now["files"]:
        out.append("build/conf.mk or build/seed-overrides (build.conf, a profile or build.local.conf)")
    return ", ".join(out)


def why_not(rebuild=False):
    """None when the stamp covers this tree and this build, else the reason. `rebuild`: about
    to rebuild from clean (--restamp), so whether the staging was re-seeded does not matter,
    and prose may have changed (prose_drift(); the caller re-runs the static checks)."""
    stamp = read()
    if not stamp:
        return "no preflight has passed on this checkout (build/.preflight-pass)"
    now = tree_state()
    if stamp["tree"] != now:
        paths = changed_paths(stamp["tree"], now) if now else None
        if rebuild and paths and all(is_prose(p) for p in paths):
            pass   # restamp() re-runs the static checks for these
        elif now and paths is None:
            # A stamp of an uncommitted tree is referenced by nothing, and gc prunes it.
            return ("the tree changed since preflight passed, and git no longer has the tree it "
                    "passed on to compare -- run tools/runners/preflight.sh again")
        else:
            named = [p for p in (paths or []) if not is_prose(p)]
            which = f" ({', '.join(named[:3])}{', ...' if len(named) > 3 else ''})" if named else ""
            return (f"the tree changed since preflight passed{which} -- run tools/runners/preflight.sh "
                    "again (only docs/ outside GATE_DOCS and CLAUDE.md files may change before --restamp)")
    diff = config_diff(stamp["config"], config_state())
    if diff:
        return f"the build configuration changed since preflight passed: {diff}"
    if not rebuild and os.path.exists(SEEDED) and os.path.getmtime(SEEDED) > os.path.getmtime(STAMP):
        return "the build was re-seeded since preflight passed -- run tools/runners/preflight.sh again"
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--write", action="store_true", help="record a pass for this tree")
    ap.add_argument("--tree", nargs="?", const="", default=None, metavar="HASH",
                    help="alone: print this tree's hash; with --write: record HASH, the tree the gate started on")
    args = ap.parse_args()
    if args.write:
        if args.tree == "":
            # preflight.sh passes what --tree printed at its start; empty means git failed then,
            # and the tree now may hold edits the gate never ran: record no pass at all.
            print("preflight_stamp: no start tree given -- no pass recorded", file=sys.stderr)
            return 1
        return write(tree=args.tree)
    if args.tree:
        ap.error("--tree HASH goes with --write; --tree alone prints this tree's hash")
    if args.tree is not None:
        state = tree_state()
        if not state:
            return 1
        print(state)
        return 0
    why = why_not()
    print(f"preflight_stamp: {why}" if why else "preflight_stamp: covers this tree and build")
    return 1 if why else 0


if __name__ == "__main__":
    sys.exit(main())
