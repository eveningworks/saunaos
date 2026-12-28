#!/usr/bin/env python3
"""diff and patch on random files, on the HOST: every diff rebuilds the new file and is as short as GNU's
shortest, and every patch does to a file that has moved on what GNU's does.

The tools are scripttools_hostcheck.py's builds, under AddressSanitizer and UBSan; its cases have the options
and the messages. Here, for a few seconds on every core:

  diff   two random texts of few different lines, where many answers are right. Ours must have as few changed
         lines as `diff --minimal`, the same exit status, and -- given to GNU's patch -- make the new text.
  patch  a random change, written by GNU's diff, put into a text that was edited since. The file, the rejects,
         the messages and the status must be GNU's.

  python3 tools/hostchecks/diffpatch_hostcheck.py
  python3 tools/hostchecks/diffpatch_hostcheck.py --seconds 60 --seed 7
  python3 tools/hostchecks/diffpatch_hostcheck.py --positive-control
"""

RUNNER = {"covers": "diff and patch on random files against GNU's", "gate": True}

import argparse
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402
import scripttools_hostcheck as tools_build  # noqa: E402

NAME = "diffpatch_hostcheck"
ROOT = hostcheck.ROOT
ENV = {**tools_build.ENV, "PATH": "/usr/bin:/bin"}
UDIFF, APPLY = "userland/libs/base/udiff.c", "userland/utils/patch/apply.c"

# (what it breaks, file, before, after): each must turn the run red.
CONTROLS = [
    ("udiff: the two searches never look for each other", UDIFF, "x <= f[d]) { *px", "x < f[d]) { *px"),
    ("udiff: a change moves down over any line", UDIFF, "l[by].same == l[by + n].same) by++", "1) by++"),
    ("udiff: the missing newline is not seen", UDIFF, "return open ? NO_NEWLINE : END;", "return END;"),
    ("patch: the fuzz keeps the patch's lines", APPLY, "keep(out, in, done, at + h->above);",
     "keep(out, in, done, at); for (int k = 0; k < h->above; k++) emit(out, h->line[k].s, h->line[k].len, 0);"),
    ("patch: a hunk uses up the unchanged lines after it", APPLY, "        grown += h->bn - h->an;",
     "        keep(out, in, done, at + h->an); done = at + h->an; grown += h->bn - h->an;"),
    ("patch: never looks one line up", APPLY, "if (off && guess - off >= from", "if (off > 1 && guess - off >= from"),
    ("patch: a hunk at the start fits anywhere", APPLY, "if (e.skip < 0) {", "if (0) {"),
]

LINES = ["a", "b", "c", "{", "}", "", "  x", "x  ", "A", "a b", "a  b", "\tq"]
FLAGS = [[], ["-u"], ["-u"], ["-U1"], ["-U0"], ["-w"], ["-b"], ["-i"], ["-B"], ["-uB"], ["-uBb"], ["-uw"], ["-Bw"]]


def edited(r, lines, times, words):
    out = list(lines)
    for _ in range(times):
        i, k = r.randint(0, len(out)), r.random()
        if k < .4:
            out[i:i] = [r.choice(words) for _ in range(r.randint(1, 4))]
        elif k < .8:
            del out[i:i + r.randint(1, 4)]
        else:
            out[i:i + 1] = [r.choice(words)]
    return out


def text(r, lines):
    return "\n".join(lines) + ("\n" if lines and r.random() < .9 else "")


def run(*args):
    p = subprocess.run(args, capture_output=True, env=ENV, stdin=subprocess.DEVNULL, timeout=10)
    return p.returncode, p.stdout.decode(errors="backslashreplace"), p.stderr.decode(errors="replace")


def changed(out):
    return sum(line[:1] in "+-<>" and line[:4] not in ("---", "--- ", "+++ ") for line in out.splitlines() if line)


def read(path):
    with open(path, encoding="utf-8") as fh:
        return fh.read()


def try_diff(r, ours):
    words = LINES[:r.choice([2, 4, 7, 12])]
    old = [r.choice(words) if r.random() < .8 else str(r.randint(0, 30)) for _ in range(r.choice([0, 1, 3, 8, 20, 60]))]
    new = edited(r, old, r.choice([1, 1, 2, 4, 10]), words) if r.random() < .85 else r.choices(words, k=r.randint(0, 40))
    a, b, flags = text(r, old), text(r, new), r.choice(FLAGS)
    hostcheck.write(".", "a", a)
    hostcheck.write(".", "b", b)
    args = [*flags, "--label", "x", "--label", "y", "a", "b"]
    got, want = run(f"{ours}/diff", *args), run("/usr/bin/diff", "-d", *args)
    what = f"diff {' '.join(flags)} {a!r} {b!r}"
    if got[2] or got[0] != want[0]:
        return f"{what}: status {got[0]}, GNU {want[0]}: {got[2][:400]}"
    # With -B two answers as short as each other may hide a different number of blank lines.
    if not re.search("B", "".join(flags)) and changed(got[1]) > changed(want[1]):
        return f"{what}: {changed(got[1])} changed lines, GNU {changed(want[1])}"
    if flags and flags[0] in ("-u", "-U1", "-U0") and got[1]:
        hostcheck.write(".", "p", got[1])
        run("/usr/bin/patch", "-s", "a", "p")
        if read("a") != b:
            return f"{what}: GNU's patch makes {read('a')!r} of it"
    return None


def patched(tool, name, a):
    """What patch did to a file of text `a`: status, messages, the file, the rejects."""
    shutil.rmtree(name, ignore_errors=True)
    hostcheck.write(name, "f", a)
    hostcheck.write(name, "p", read("p"))
    os.chdir(name)
    try:
        got = run(tool, "-N", "-p1", "-i", "p")
        return got[0], got[1], *(read(n) if os.path.exists(n) else None for n in ("f", "f.rej")), got[2]
    finally:
        os.chdir("..")


def try_patch(r, ours):
    words = LINES[:r.choice([4, 7, 12])]
    old = [r.choice(words) if r.random() < .5 else str(r.randint(0, 60)) for _ in range(r.choice([1, 3, 8, 20, 60]))]
    a, b = text(r, old), text(r, edited(r, old, r.choice([1, 2, 4]), words))
    hostcheck.write(".", "a", a)
    hostcheck.write(".", "b", b)
    diff = run("/usr/bin/diff", f"-U{r.choice([1, 2, 3, 3, 3])}", "--label", "a/f", "--label", "b/f", "a", "b")[1]
    if not diff or not a or not b:
        return None
    hostcheck.write(".", "p", diff)
    since = a if r.random() < .1 else b if r.random() < .1 else text(r, edited(r, a.splitlines(), r.choice([1, 1, 2, 5]), words))
    got, want = patched(f"{ours}/patch", "ours", since), patched("/usr/bin/patch", "gnu", since)
    # GNU's rejects run the next line into one that has no newline ("-22+22"); ours have diff's note there.
    rejects = got[3] and got[3].replace("\n\\ No newline at end of file\n", "")
    # And it does that to the file itself, when lines are put after a last one that had no newline.
    f, gnu = got[2] or "", want[2] or ""
    if not since.endswith("\n") and len(f) == len(gnu) + 1:
        at = len(os.path.commonprefix([f, gnu]))
        f = f[:at] + f[at + 1:] if f[at] == "\n" else f
    if got[4] or (*got[:2], f, rejects) != (*want[:2], gnu, want[3]):
        return f"patch: {diff!r} on {since!r}:\n    ours {got}\n    GNU  {want}"
    return None


def some(task):
    """Random tries of one kind from one seed until `end`, or a failure anywhere: (how many, failures)."""
    kind, ours, seed, end = task
    stop = os.path.join(ours, "failed")
    r, n, fails, home = random.Random(seed), 0, [], os.getcwd()
    with tempfile.TemporaryDirectory(prefix="diffpatch.") as d:
        os.chdir(d)
        while time.time() < end and not os.path.exists(stop):
            try:
                bad = (try_diff if kind == "diff" else try_patch)(r, ours)
            except subprocess.TimeoutExpired as e:
                bad = f"{e.cmd}: did not end; the files are {[read(f) for f in 'ab']}"
            n += 1
            if bad:
                fails.append(bad)
                open(stop, "w").close()
        os.chdir(home)
    return kind, n, fails


def tries(ours, seconds, seed, jobs, kinds=("diff", "patch")):
    end, n, fails = time.time() + seconds, {"diff": 0, "patch": 0}, []
    tasks = [(kinds[i % len(kinds)], ours, seed * 1000 + i, end) for i in range(max(2, jobs))]
    for ok, result, out in hostcheck.run_parallel(some, tasks):
        if not ok:
            fails.append(out or str(result))
            continue
        n[result[0]] += result[1]
        fails += result[2]
    return n, fails


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--seconds", type=float, default=4)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--positive-control", action="store_true", help="break each rule in a copy; every one must go RED")
    args = ap.parse_args()
    for tool in ("diff", "patch"):
        if not re.search("GNU", run(f"/usr/bin/{tool}", "--version")[1] if os.path.exists(f"/usr/bin/{tool}") else ""):
            print(f"{NAME}: SKIP, no GNU {tool} here to compare with")
            return 0
    if args.positive_control:
        red = 0
        with tempfile.TemporaryDirectory(prefix="diffpatch.") as base:
            built = tools_build.whole(base)
            for control in CONTROLS:
                with tempfile.TemporaryDirectory(prefix="diffpatch.") as tmp:
                    ours, has = tools_build.link_broken(tmp, control, *built)
                    fails = tries(ours, args.seconds, args.seed, hostcheck.jobs(), [t for t in ("diff", "patch") if t in has])[1]
                red += bool(fails)
                print(f"  {'RED  ' if fails else 'green'} {control[0]}: {fails[0] if fails else ''}"[:220])
        print(f"{NAME}: positive control: {red} of {len(CONTROLS)} RED")
        return 0 if red == len(CONTROLS) else 1

    fails = hostcheck.stale_controls([c[:3] for c in CONTROLS])
    with tempfile.TemporaryDirectory(prefix="diffpatch.") as tmp:
        n, wrong = tries(tools_build.build(tmp), args.seconds, args.seed, hostcheck.jobs())
    fails += wrong
    for f in fails:
        print("  FAIL", f)
    print(f"{NAME}: {'FAIL' if fails else 'PASS'}, {n['diff']} random diffs, {n['patch']} random patches")
    return 1 if fails or not all(n.values()) else 0


if __name__ == "__main__":
    sys.exit(main())
