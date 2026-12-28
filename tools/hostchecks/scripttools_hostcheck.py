#!/usr/bin/env python3
"""sed, expr, od, grep and tput against GNU's, on the HOST: the same scripts, the same output.

Each tool is built here from userland/utils/ over tolibc's regex, under AddressSanitizer and UBSan. Every
case of userland/tests/scripttools.cases runs with ours on the PATH and again with the host's GNU ones: both
must give the output the file has. /tests/scripttools_test runs the same file on the image, which has no
GNU to ask. Then random sed scripts go through both seds for a few seconds.

  python3 tools/hostchecks/scripttools_hostcheck.py
  python3 tools/hostchecks/scripttools_hostcheck.py -k 'od:'       # the cases whose name has it
  python3 tools/hostchecks/scripttools_hostcheck.py --fuzz 30      # seconds of random sed scripts
  python3 tools/hostchecks/scripttools_hostcheck.py --record       # write GNU's answers into the file
  python3 tools/hostchecks/scripttools_hostcheck.py --keep /tmp/bin   # the tools left there, to run by hand
  python3 tools/hostchecks/scripttools_hostcheck.py --positive-control
"""

RUNNER = {"covers": "sed, expr, od, grep and tput against GNU's", "gate": True}

import argparse
import concurrent.futures
import functools
import os
import random
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402

ROOT = hostcheck.ROOT
NAME = "scripttools_hostcheck"
CASES = os.path.join(ROOT, "userland/tests/scripttools.cases")
UTILS, REGEX = "userland/utils", "userland/libs/libc/regex.c"
TOOLS = {"sed": ["sed/sed.c", "sed/script.c", "sed/run.c"], "expr": ["expr.c"], "od": ["od.c"], "grep": ["grep.c"],
         "tput": ["tput.c"]}
SHARED = ["userland/libs/base/uargs.c", "userland/libs/base/ucatfiles.c", REGEX]
SAN = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
FLAGS = ["-std=gnu11", "-g", "-O1", "-Wall", "-Wextra", "-Wno-vla-parameter", "-D_GNU_SOURCE"]
ENV = {"HOME": "/", "LC_ALL": "C.UTF-8", "ASAN_OPTIONS": "detect_leaks=0"}

# What the tools ask of the kernel, over stdio; and no folder walk, which grep's own test on the image has.
SYS_H = """#pragma once
#include <stdio.h>
#include <stdint.h>
struct rtc_time { int unused; };
static inline void sys_print(const char *s) { fputs(s, stdout); }
static inline void sys_eprint(const char *s) { fflush(stdout); fputs(s, stderr); }
"""
NOWALK = """#include "base/uwalk.h"
int uwalk_begin(struct uwalk *w, const char *root) { (void)w; (void)root; return 0; }
int uwalk_step(struct uwalk *w, uwalk_fn fn, void *ctx) { (void)w; (void)fn; (void)ctx; return 0; }
void uwalk_end(struct uwalk *w) { (void)w; }
"""

# (what it breaks, file, before, after): each must turn a case red.
CONTROLS = [
    ("sed: an empty match right after a match counts", "userland/utils/sed/run.c", "if (so != eo || so != last_end) {", "if (1) {"),
    ("sed: a range by lines never closes", "userland/utils/sed/run.c", "if (g_line >= c->end) c->range", "if (0) c->range"),
    ("sed: D reads a new line", "userland/utils/sed/run.c", "if (then != KEEP_SPACE) {", "if (1) {"),
    ("sed: the missing newline is not owed", "userland/utils/sed/sed.c", "    else o->missing = 1;\n", ""),
    ("sed: -i forgets the mode", "userland/utils/sed/sed.c", "g_st.st_mode & 07777", "0600"),
    ("sed: a bracket ends at the delimiter", "userland/utils/sed/script.c", "        if (c == '[') {", "        if (0) {"),
    ("expr: | works out both sides", "userland/utils/expr.c", "char *r = both(live && no);", "char *r = both(live);"),
    ("expr: a - b - c from the right", "userland/utils/expr.c", "l = arithmetic(l, product(live), op, live);",
     "l = arithmetic(l, op == '-' ? sum(live) : product(live), op, live);"),
    ("od: units are not lined up", "userland/utils/od.c", "spare * (units - k - 1) / units;", "0 * spare;"),
    ("od: a short unit keeps the line before's bytes", "userland/utils/od.c", "if (n < width) memset", "if (0) memset"),
    ("grep: extended without -E", "userland/utils/grep.c", "int bre = !o_E && !o_F;", "int bre = !!o_G;"),
    ("tput: rows from 0", "userland/utils/tput.c", 'printf("%ld", v + 1);', 'printf("%ld", v);'),
    ("regex: `^` is an anchor anywhere in a BRE", REGEX, "(ps->ere || at_start)", "(1 || at_start)"),
    ("regex: a character is a byte", REGEX, "    return kutf8_decode(p, left > 4 ? 4 : (int)left, len);",
     "    (void)left; *len = 1; return (unsigned char)*p;"),
    ("regex: a group left behind by the arm beside it", REGEX, "if (t.pc < 0) { caps[t.slot] = t.old; continue; }",
     "if (t.pc < 0) continue;"),
]


def sources(tmp):
    """({tool: its sources}, the ones every tool has), with what stands in for the kernel written into tmp."""
    kernel_c, _ = hostcheck.kappend(tmp)
    shared = [os.path.join(ROOT, rel) for rel in SHARED] + kernel_c + [hostcheck.write(tmp, "nowalk.c", NOWALK)]
    return {t: [os.path.join(ROOT, UTILS, rel) for rel in rels] for t, rels in TOOLS.items()}, shared


def compile_some(tmp, srcs, objdir, san, extra=()):
    hostcheck.write(tmp, "inc/rt/sys.h", SYS_H)
    # Copied, not a -I of the folder: the kernel has a string.h of its own there.
    hostcheck.stage(tmp, "kernel/include/api/kutf8.h", dest="inc/kutf8.h")
    hostcheck.stage(tmp, "userland/libs/libc/include/regex.h", dest="inc/regex.h")
    includes = [os.path.join(tmp, "inc"), hostcheck.kappend(tmp)[1], os.path.join(ROOT, "userland/libs"), *extra]
    return dict(zip(srcs, hostcheck.compile_objects(os.path.join(tmp, objdir), srcs, flags=FLAGS + (SAN if san else []),
                                                    includes=includes, tool=NAME)))


def link_all(tmp, tools, shared, objs, san):
    os.makedirs(os.path.join(tmp, "bin"), exist_ok=True)
    for t, srcs in tools.items():
        hostcheck.link(tmp, f"bin/{t}", [objs[s] for s in srcs + shared], flags=FLAGS + (SAN if san else []), tool=NAME)
    return os.path.join(tmp, "bin")


def build(tmp, san=True):
    """The tools into tmp/bin."""
    tools, shared = sources(tmp)
    every = shared + [s for srcs in tools.values() for s in srcs]
    return link_all(tmp, tools, shared, compile_some(tmp, every, "obj", san), san)


def read_cases():
    """[(name, script, status, output)] and the file's head."""
    with open(CASES, encoding="utf-8") as fh:
        head, *parts = re.split(r"^#### (.*)\n", fh.read(), flags=re.M)
    cases = []
    for name, body in zip(parts[::2], parts[1::2]):
        script, rest = (re.split(r"^---- ", body, maxsplit=1, flags=re.M) + [""])[:2]
        status, _, output = rest.partition("\n")
        cases.append((name, script, int(status or -1), output))
    return head, cases


def run(script, path):
    """(status, output, what a sanitizer said) of one script, in an empty folder."""
    with tempfile.TemporaryDirectory(prefix="scripttools.") as d:
        work = os.path.join(d, "w")
        os.mkdir(work)
        hostcheck.write(d, "case.sh", script)
        try:
            r = subprocess.run(["/bin/sh", "../case.sh"], cwd=work, env={**ENV, "PATH": path}, stdin=subprocess.DEVNULL,
                               capture_output=True, timeout=30)
        except subprocess.TimeoutExpired:
            return "timed out", "", ""
        err = r.stderr.decode(errors="replace")
        return r.returncode, r.stdout.decode(errors="backslashreplace"), err if re.search("Sanitizer|runtime error", err) else ""


@functools.lru_cache
def host_grep_is_gnu():
    """Not BusyBox's, nor BSD's."""
    return subprocess.run(["grep", "--version"], capture_output=True, text=True).stdout.startswith("grep (GNU")


def has_oracle(name):
    return not name.startswith("own:") and (not name.startswith("grep:") or host_grep_is_gnu())


def compare(path, cases, who):
    fails = []
    with concurrent.futures.ThreadPoolExecutor(hostcheck.jobs()) as pool:
        for (name, _, status, want), got in zip(cases, pool.map(lambda c: run(c[1], path), cases)):
            if got[2]:
                fails.append(f"{name}: a sanitizer: {got[2][:600]}")
            elif got[:2] != (status, want):
                a, b = got[1].splitlines() + ["(the end)"], want.splitlines() + ["(the end)"]
                at = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), 0)
                fails.append(f"{name}: {who} {got[0]} line {at + 1} {a[at][:80]!r}, the file {status} {b[at][:80]!r}")
    return fails


def record(ours):
    """Every case's answer again: GNU's, or our own for an `own:` one."""
    head, cases = read_cases()
    out = [head]
    for name, script, _, _ in cases:
        status, text, bad = run(script, "/usr/bin:/bin" if has_oracle(name) else f"{ours}:/usr/bin:/bin")
        if bad:
            sys.exit(bad)
        out.append(f"#### {name}\n{script}---- {status}\n{text}")
        if text and not text.endswith("\n"):
            sys.exit(f"{NAME}: {name}: the output must end in a newline -- add an echo")
    with open(CASES, "w", encoding="utf-8") as fh:
        fh.write("".join(out))
    print(f"{NAME}: {len(cases)} answers written")


# --- random sed scripts --------------------------------------------------------------------------

INPUTS = {"n": "".join(f"{i}\n" for i in range(1, 10)), "o": "x", "e": "", "t": "a\tb\na/b\\c\n[x]{y}(z)\n\naaa bbb\nabcabc\n",
          "w": "foo bar baz\nhello world\n\n  indented line\nfoofoo FOO\nkey=value # comment\nlast line no newline"}
RE = ["a", "o", "foo", "[0-9]", "^", "$", "x*", r"\(o\)*", "^f", "e$", r"\(.\)\(.\)", "[a-c]*", r"b\+", r"\w\w*", r"\bfoo\b",
      r"o\{2\}", "[^ ]*", r"\(foo\|bar\)", r"\<.", "=.*", "[[:space:]]*#.*", r"\/", r"\t", "", ".", " *$",
      r"\(a\|ab\)\(c\|bcd\)*", r"\n", r"\n.*", r"[\/]", "ä", "[^a]"]
TO = ["", "X", "&&", "[&]", r"\n", r"\U&", r"\u&\E-", "-", r"\t", r"a\/b", r"\L\u&"]


def address(r):
    def one():
        return r.choice([str(r.randint(1, 9)), "$", f"/{r.choice(RE)}/", f"{r.randint(1, 3)}~{r.randint(1, 4)}"])
    k = r.random()
    if k < .4:
        return ""
    if k < .7:
        a = one()
    else:
        a = r.choice([one() + "," + one().split("~")[0], one() + f",+{r.randint(0, 3)}", one() + f",~{r.randint(0, 4)}",
                      f"0,/{r.choice(RE)}/"])
    return a + ("!" if r.random() < .15 else "")


def command(r, depth=0):
    a, k = address(r), r.random()
    if k < .35:
        return f"{a}s/{r.choice(RE)}/{r.choice(TO)}/{''.join(r.sample(['g', 'p', str(r.randint(1, 3))], r.choice([0, 0, 1, 1, 2])))}"
    if k < .72:
        return a + r.choice([*"dDgGhHnNpPxz=l", "y/abo/xyz/", "l 7", r"y/ä1/ö\n/"])
    if k < .84:
        return a + r.choice(["a text", "i\\\ntwo\\\nlines", "c chg", "a\\  keep", "i one", r"a t\tb", "r n", "r nosuch", "R w"]) + "\n"
    if k < .93:
        return a + r.choice(["q", "Q", "q3", "Q 4", "t e", "T e", "b e", "be", "t", "b"])
    if depth < 2:
        return a + "{" + ";".join(command(r, depth + 1) for _ in range(r.randint(1, 3))) + "}"
    return a + "p"


def fuzz_one(task):
    """Random scripts from one seed until `end`: (how many ran, failures)."""
    sed, seed, end = task
    r, n, fails = random.Random(seed), 0, []
    with tempfile.TemporaryDirectory(prefix="scripttools.") as d:
        for name, text in INPUTS.items():
            hostcheck.write(d, name, text)
        while time.time() < end and len(fails) < 3:
            script = ";".join(command(r) for _ in range(r.randint(1, 4))) + "\n:e"
            args = [a for a, p in (("-n", .25), ("-s", .08)) if r.random() < p] + ["--", script]
            args += r.sample([*INPUTS, "nosuch"], r.choice([1, 1, 2]))
            got = []
            for exe in ("/usr/bin/sed", sed):
                try:
                    p = subprocess.run([exe, *args], cwd=d, env=ENV, stdin=subprocess.DEVNULL, capture_output=True, timeout=5)
                except subprocess.TimeoutExpired:
                    break
                got.append((p.returncode, p.stdout))
            # GNU turns down a script with 1 (a `//` with nothing before it), and so must ours; what it had
            # printed by then is not the point.
            if len(got) < 2 or (got[0][0] == 1 and got[1][0] == 1):
                continue
            # With -s, GNU's hold space forgets its text at the next file and not that a newline was missing.
            if "-s" in args and got[0][1].rstrip(b"\n") == got[1][1].rstrip(b"\n"):
                continue
            n += 1
            if got[0] != got[1]:
                fails.append(f"sed {args}: GNU {got[0][0]} {got[0][1][:200]}, ours {got[1][0]} {got[1][1][:200]}")
    return n, fails


def fuzz(sed, seconds, seed):
    end = time.time() + seconds
    n, fails = 0, []
    for ok, result, out in hostcheck.run_parallel(fuzz_one, [(sed, seed + i, end) for i in range(hostcheck.jobs())]):
        n += result[0] if ok else 0
        fails += result[1] if ok else [out or str(result)]
    return n, fails


def control_red(task):
    """One rule broken in a copy: that file alone compiled again, the tools that have it linked again."""
    control, tools, shared, objs = task
    path = os.path.join(ROOT, control[1])
    with tempfile.TemporaryDirectory(prefix="scripttools.") as tmp:
        broken = hostcheck.stage(tmp, control[1], dest=f"src/{control[1]}", edits=[control[2:4]], apply=True, tool=NAME)
        mine = compile_some(tmp, [broken], "obj", True, extra=[os.path.dirname(path)])
        has = {t: srcs for t, srcs in tools.items() if path in srcs + shared}
        ours = link_all(tmp, has, shared, {**objs, path: mine[broken]}, True)
        return compare(f"{ours}:/usr/bin:/bin", [c for c in read_cases()[1] if re.sub("^own: ", "", c[0]).split(":")[0] in has], "ours")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-k", metavar="SUBSTR", default="", help="only the cases whose name has it")
    ap.add_argument("--fuzz", type=float, default=3, metavar="SECONDS")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--record", action="store_true", help="write GNU's answers into the case file")
    ap.add_argument("--keep", metavar="DIR", help="leave the tools there, to run by hand")
    ap.add_argument("--positive-control", action="store_true", help="break each rule in a copy; every one must go RED")
    args = ap.parse_args()
    if args.positive_control:
        red = 0
        with tempfile.TemporaryDirectory(prefix="scripttools.") as base:
            tools, shared = sources(base)
            objs = compile_some(base, shared + [s for srcs in tools.values() for s in srcs], "obj", True)
            whole = compare(f"{link_all(base, tools, shared, objs, True)}:/usr/bin:/bin", read_cases()[1], "ours")
            if whole:       # a case red already would make every control look red
                sys.exit(f"{NAME}: fix this before asking what the cases can see:\n  " + "\n  ".join(whole))
            done = hostcheck.run_parallel(control_red, [(c, tools, shared, objs) for c in CONTROLS], workers=4)
        for c, (ok, fails, _) in zip(CONTROLS, done):
            red += bool(ok and fails)
            print(f"  {'RED  ' if ok and fails else 'green' if ok else 'ERROR'} {c[0]}: "
                  f"{(fails[0] if fails else '') if ok else fails}"[:220])
        print(f"{NAME}: positive control: {red} of {len(CONTROLS)} RED")
        return 0 if red == len(CONTROLS) else 1

    version = subprocess.run(["sed", "--version"], capture_output=True, text=True).stdout
    gnu = "GNU" in version
    fails = hostcheck.stale_controls([c[:3] for c in CONTROLS])
    with tempfile.TemporaryDirectory(prefix="scripttools.") as tmp:
        if args.keep:
            tmp = args.keep
            os.makedirs(tmp, exist_ok=True)
        ours = build(tmp)
        if args.record:
            if not gnu:
                sys.exit(f"{NAME}: the host's sed is not GNU's: nothing to record")
            record(ours)
            return 0
        cases = [c for c in read_cases()[1] if args.k in c[0]]
        fails += compare(f"{ours}:/usr/bin:/bin", cases, "ours")
        n = 0
        if gnu:
            fails += compare("/usr/bin:/bin", [c for c in cases if has_oracle(c[0])], "GNU")
            if args.fuzz:
                with tempfile.TemporaryDirectory(prefix="scripttools.") as plain:   # ten times the scripts a second
                    n, wrong = fuzz(os.path.join(build(plain, san=False), "sed"), args.fuzz, args.seed * 1000)
                    fails += wrong
        else:
            print(f"{NAME}: no GNU sed here, so the answers are the file's alone")
    for f in fails:
        print("  FAIL", f)
    print(f"{NAME}: {'FAIL' if fails else 'PASS'}, {len(cases)} cases, {n} random sed scripts")
    return 1 if fails or not cases else 0


if __name__ == "__main__":
    sys.exit(main())
