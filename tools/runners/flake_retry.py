#!/usr/bin/env python3
"""May a failed gate step run once more? Only when every failure is a flake test-flakes.md registers.

    python3 tools/runners/flake_retry.py --tool ktest_run --parent ID   # 0: retry it, 1: it failed
    python3 tools/runners/flake_retry.py --list                         # the registered flakes
    python3 tools/runners/flake_retry.py --selftest

THE REGISTRY IS docs/roadmap/test-flakes.md: an open entry opts in with a
marker naming the step and the check, exactly as the step records it --

    `retry: ktest_run: dash runs a background job, foregrounds it, and survives Ctrl-C`

-- so an entry that leaves the file (its cause found) stops being retried
with it, and there is no second list to drift. The failures are the ones
the step's own run recorded in tools/lib/test_history.py under preflight's
run id (`--parent`), matched by name without the " (file:line)".

REFUSED, so the step fails as before: a failure with no name (a panic, a
lost guest, a harness error), any failure not registered, or no recorded
run. Bazel's --flaky_test_attempts is the shape, scoped down: a test
retries only once somebody has written down that it flakes, so a NEW
regression never hides behind a retry. The failed run stays in the
history, which is what counts the flake's rate.
"""
import argparse
import os
import re
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import test_history  # noqa: E402
import ktest_run  # noqa: E402 -- the names a run records, for the selftest's transcripts

REGISTRY = os.path.join(toolpath.REPO, "docs", "roadmap", "test-flakes.md")
MARKER = re.compile(r"`retry: ([\w.-]+): ([^`]+)`")


def registered(path=REGISTRY):
    """{(tool, check name)} from the open entries' retry markers."""
    out = set()
    try:
        with open(path) as fh:
            for line in fh:
                if line.startswith("- [ ]"):
                    out.update((t, n.strip()) for t, n in MARKER.findall(line))
    except OSError:
        pass
    return out


def verdict(tool, parent, rows, flakes):
    """(retry?, the lines saying why) for the last run of `tool` under `parent`."""
    runs = [r for r in rows if r.get("tool") == tool and r.get("parent") == parent]
    if not runs:
        return False, [f"flake_retry: no recorded {tool} run under {parent}: not retrying"]
    run = runs[-1]
    fails = run.get("failures") or []
    if run.get("verdict") != "FAIL" or not fails:
        return False, [f"flake_retry: {tool}'s failure names no check: not retrying"]
    names = [test_history.check_name(f) for f in fails]
    stray = [n for n in names if (tool, n) not in flakes]
    if stray:
        return False, [f"flake_retry: not a registered flake, so no retry: {n or '(no name)'}" for n in stray]
    return True, [f"flake_retry: FLAKE -- {n} (registered in docs/roadmap/test-flakes.md)" for n in names]


_FLAKE = ("    a thread test ... mm: pid 7's fault at 0x9000000000 not served: PROT_NONE\n\n"
          "    FAIL: rc == 0\n      expected 0, got 2\n      at kernel/proc/thread_test.c:42\n    FAILED\n")
TRANSCRIPTS = [
    # the registered flake, alone
    ("  [thread]\n" + _FLAKE + "ktest: FAILED -- 9 passed, 1 failed, 0 skipped, 10 run in 3.0s\n", True),
    # beside a kernel-lock fault, which prints FAILED but no FAIL: line
    ("  [smp]\n    a bkl test ... \n    (1 kernel-lock fault(s) during this test)\n    FAILED\n  [thread]\n"
     + _FLAKE + "ktest: FAILED -- 8 passed, 2 failed, 0 skipped, 10 run in 3.0s\n", False),
    # another core's log split the failing test's start line: never the passing test above it
    ("  [thread]\n    a thread test ... ok\n    another [cpu1] klog\ntest ... \n    FAIL: x\n"
     "      at y.c:1\n    FAILED\nktest: FAILED -- 1 passed, 1 failed, 0 skipped, 2 run in 1.0s\n", False),
    # a failure the summary counts and no line names
    ("  [thread]\n" + _FLAKE + "ktest: FAILED -- 8 passed, 2 failed, 0 skipped, 10 run in 3.0s\n", False),
]


def selftest():
    ok = []
    with tempfile.TemporaryDirectory() as tmp:
        reg = os.path.join(tmp, "flakes.md")
        with open(reg, "w") as fh:
            fh.write("- [ ] **A** flakes (`retry: ktest_run: a thread test`)\n"
                     "- [x] ~~fixed~~ `retry: ktest_run: a fixed test`\n"
                     "prose `retry: ktest_run: not an entry`\n")
        flakes = registered(reg)
        ok.append(flakes == {("ktest_run", "a thread test")})
        row = lambda fails, parent="P", v="FAIL": {"tool": "ktest_run", "parent": parent, "verdict": v,
                                                   "failures": fails}
        ok.append(verdict("ktest_run", "P", [row(["a thread test (x.c:42)"])], flakes)[0])
        ok.append(not verdict("ktest_run", "P", [row(["a thread test (x.c:42)", "another (y.c:1)"])], flakes)[0])
        ok.append(not verdict("ktest_run", "P", [row([""])], flakes)[0])
        ok.append(not verdict("ktest_run", "P", [row(["KERNEL PANIC"])], flakes)[0])
        ok.append(not verdict("ktest_run", "P", [row(["a fixed test (x.c:1)"])], flakes)[0])
        ok.append(not verdict("ktest_run", "Q", [row(["a thread test (x.c:42)"])], flakes)[0])
        ok.append(not verdict("ktest_run", "P", [], flakes)[0])
        # The LAST run under the parent decides, not an earlier one.
        ok.append(not verdict("ktest_run", "P", [row(["a thread test"]), row(["another"])], flakes)[0])
        # From a transcript, through ktest_run's own naming: only the registered flake alone retries.
        for transcript, want in TRANSCRIPTS:
            ok.append(verdict("ktest_run", "P", [row(ktest_run.failed_tests(transcript))], flakes)[0] == want)
    print(f"flake_retry: selftest {'PASS' if all(ok) else 'FAIL'} ({sum(ok)}/{len(ok)})")
    return 0 if all(ok) else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--tool", help="the step's tool name, as test_history records it (ktest_run)")
    ap.add_argument("--parent", help="the run id the step ran under (preflight's)")
    ap.add_argument("--list", action="store_true", help="print the registered flakes")
    ap.add_argument("--selftest", action="store_true", help="check this tool against a scratch registry")
    a = ap.parse_args()
    if a.selftest:
        return selftest()
    if a.list:
        for tool, name in sorted(registered()):
            print(f"{tool}\t{name}")
        return 0
    if not a.tool or not a.parent:
        ap.error("--tool and --parent, or --list, or --selftest")
    retry, why = verdict(a.tool, a.parent, test_history.load(), registered())
    print("\n".join(why))
    return 0 if retry else 1


if __name__ == "__main__":
    sys.exit(main())
