#!/usr/bin/env python3
"""A record that preflight passed on THIS tree, and a check against it.

    python3 tools/lib/preflight_stamp.py --write   # preflight.sh, on PASS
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


def write(path=None):
    state = tree_state()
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
    to rebuild from clean (--restamp), so whether the staging was re-seeded does not matter."""
    stamp = read()
    if not stamp:
        return "no preflight has passed on this checkout (build/.preflight-pass)"
    if stamp["tree"] != tree_state():
        return "the tree changed since preflight passed -- run tools/runners/preflight.sh again"
    diff = config_diff(stamp["config"], config_state())
    if diff:
        return f"the build configuration changed since preflight passed: {diff}"
    if not rebuild and os.path.exists(SEEDED) and os.path.getmtime(SEEDED) > os.path.getmtime(STAMP):
        return "the build was re-seeded since preflight passed -- run tools/runners/preflight.sh again"
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--write", action="store_true", help="record a pass for this tree")
    args = ap.parse_args()
    if args.write:
        return write()
    why = why_not()
    print(f"preflight_stamp: {why}" if why else "preflight_stamp: covers this tree and build")
    return 1 if why else 0


if __name__ == "__main__":
    sys.exit(main())
