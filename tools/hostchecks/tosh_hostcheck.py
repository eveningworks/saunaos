#!/usr/bin/env python3
"""tosh against dash, on the HOST: the same scripts, the same output, the same status.

Both shells are built here, tosh under AddressSanitizer and UBSan: userland/libs/base/tosh*.c over a thin
<rt/sys.h> (tools/hostchecks/tosh/), and the vendored dash over the parser tables the image's build
generated. Every case of userland/tests/toshscript.cases runs in both, each in an empty folder of its own;
/tests/toshscript_test runs the same file on the image, where the kernel is ours too. Then a few thousand
damaged scripts go through tosh's reader (`-n`), which must refuse them and not crash.

  python3 tools/hostchecks/tosh_hostcheck.py
  python3 tools/hostchecks/tosh_hostcheck.py -k redirection     # the cases whose name has it
  python3 tools/hostchecks/tosh_hostcheck.py --fuzz 30          # seconds of damaged scripts
  python3 tools/hostchecks/tosh_hostcheck.py --keep /tmp/shells     # both left there, to run by hand
  python3 tools/hostchecks/tosh_hostcheck.py --positive-control
"""

RUNNER = {"covers": "tosh's scripts against dash's, and its reader against damaged ones", "gate": True}

import argparse
import concurrent.futures
import glob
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
SHIM = os.path.join(ROOT, "tools/hostchecks/tosh")
BASE = "userland/libs/base"
CASES = os.path.join(ROOT, "userland/tests/toshscript.cases")
DASH_SRC = os.path.join(ROOT, "userland/third_party/dash/upstream/src")
DASH_GEN = os.path.join(ROOT, "build/dash/gen")
FLAGS = ["-std=gnu11", "-g", "-O1", "-Wall", "-Wextra", "-D_GNU_SOURCE", "-fsanitize=address,undefined",
         "-fno-omit-frame-pointer"]
ENV = {"PATH": "/usr/bin:/bin", "HOME": "/", "LC_ALL": "C.UTF-8", "ASAN_OPTIONS": "detect_leaks=1"}

# (what it breaks, file, before, after): each must turn a case red.
CONTROLS = [
    ("a `:` in IFS gives no empty field", "tosh_expand.c", "if ((have || hard) && !field(", "if (have && !field("),
    ('"$*" joins with nothing', "tosh_expand.c", "if (i && join) { if (sep)", "if (i && join) { if (0)"),
    ("`local` is not put back", "tosh_eval.c", "    if (temp) tosh_locals_pop(sh, mark);\n    return code;", "    return code;"),
    ("`break 2` leaves one loop", "tosh_eval.c", "if (--sh->unwind_n <= 0) sh", "if (1) sh"),
    ("set -e ends a tested command", "tosh_eval.c", "if (code && !tested &&", "if (code &&"),
    ("a here-document keeps its tabs", "tosh_parse.c", "if (h->strip) while", "if (0) while"),
    ("`2>&1 >f` in the wrong order", "tosh_io.c", "redir_set(sh, r, d->fd, sh->io[from]);",
     "redir_set(sh, r, d->fd, r->moved ? r->old[from] : sh->io[from]);"),
    ("a subshell keeps its pipe open", "tosh_proc.c", "    if (n->redirs) tosh_io_apply(sh, sh->io);\n", ""),
    ("an EXIT trap is never run", "tosh.c", "if (*text) tosh_run_text", "if (0) tosh_run_text"),
    ("&& and || bind the wrong way in $(( ))", "tosh_arith.c", '{ "||", O_OROR, 1 }, { "&&", O_ANDAND, 2 }',
     '{ "||", O_OROR, 2 }, { "&&", O_ANDAND, 1 }'),
]

PIECES = [b"$(", b")", b"`", b'"', b"'", b"${", b"}", b"$((", b"))", b"<<E\n", b"\\", b"\n", b";;", b"esac", b"if ",
          b"fi", b"case x in ", b"do ", b"done", b"&", b"|", b"&&", b"(", b"{ ", b" }", b"#", b"%", b":-", b"\\\n",
          b"f() ", b'"$@"', b"!", b"\0", b"\xff", b">&", b"2>"]


def build_tosh(tmp, control=None):
    kernel_c, inc = hostcheck.kappend(tmp)
    src = []
    for path in sorted(glob.glob(os.path.join(ROOT, BASE, "tosh*.[ch]"))):
        name = os.path.basename(path)
        edits = [(control[2], control[3])] if control and control[1] == name else ()
        out = hostcheck.stage(tmp, f"{BASE}/{name}", dest=f"inc/base/{name}", edits=edits, apply=bool(edits),
                              tool="tosh_hostcheck")
        if name.endswith(".c"):
            src.append(out)
    for name in ("ugrow.h", "uappend.h", "upath.h", "uecho.h"):
        hostcheck.stage(tmp, f"{BASE}/{name}", dest=f"inc/base/{name}")
    hostcheck.stage(tmp, "kernel/include/api/knum.h", dest="inc/knum.h")
    src.append(os.path.join(ROOT, BASE, "uecho.c"))
    objs = hostcheck.compile_objects(os.path.join(tmp, "obj"), src + kernel_c + [os.path.join(SHIM, "host_main.c")],
                                     flags=FLAGS, includes=[SHIM, os.path.join(tmp, "inc"), inc], tool="tosh_hostcheck")
    return hostcheck.link(tmp, "tosh", objs, flags=FLAGS, tool="tosh_hostcheck")


def build_dash(tmp):
    if not os.path.exists(os.path.join(DASH_GEN, ".stamp")):     # a clean checkout: the image's build makes it
        subprocess.run(["make", "-s", "build/dash/gen/.stamp"], cwd=ROOT, check=True)
    hosts_own = {"mkinit.c", "mknodes.c", "mksyntax.c", "mksignames.c", "histedit.c"}
    src = [f for pat in (DASH_SRC, DASH_SRC + "/bltin", DASH_GEN) for f in sorted(glob.glob(pat + "/*.c"))
           if os.path.basename(f) not in hosts_own]
    # `fc` is histedit.c's, and wants a line editor.
    src.append(hostcheck.write(tmp, "nohist.c", "int histcmd(int argc, char **argv) { return 1; }\n"))
    flags = ["-std=gnu11", "-O1", "-w", "-D_GNU_SOURCE", "-DBSD=1", "-DSHELL", "-include", os.path.join(SHIM, "dash_config.h")]
    objs = hostcheck.compile_objects(os.path.join(tmp, "dash_obj"), src, flags=flags, includes=[DASH_SRC, DASH_GEN],
                                     tool="tosh_hostcheck")
    return hostcheck.link(tmp, "dash", objs, flags=flags, tool="tosh_hostcheck")


def read_cases():
    with open(CASES) as fh:
        parts = re.split(r"^#### (.*)\n", fh.read(), flags=re.M)[1:]
    return list(zip(parts[::2], parts[1::2]))


def run(shell, body):
    """(status, output, what a sanitizer said) of one script, in an empty folder."""
    with tempfile.TemporaryDirectory(prefix="tosh.") as d:
        work = os.path.join(d, "w")
        os.mkdir(work)
        hostcheck.write(d, "case.sh", body)
        try:
            r = subprocess.run([shell, "../case.sh", "one", "two  words", "three"], cwd=work, env=ENV,
                               stdin=subprocess.DEVNULL, capture_output=True, timeout=30)
        except subprocess.TimeoutExpired:
            return "timed out", "", ""
        err = r.stderr.decode(errors="replace")
        bad = err if re.search(r"Sanitizer|runtime error", err) else ""
        return r.returncode, r.stdout.decode(errors="replace").replace(d, "DIR"), bad


def compare(tosh, dash, cases):
    fails = []
    with concurrent.futures.ThreadPoolExecutor(hostcheck.jobs()) as pool:
        ours = pool.map(lambda c: run(tosh, c[1]), cases)
        theirs = pool.map(lambda c: run(dash, c[1]), cases)
        for (name, _), a, b in zip(cases, ours, theirs):
            if a[2]:
                fails.append(f"{name}: a sanitizer: {a[2][:600]}")
            elif a[:2] != b[:2]:
                la, lb = a[1].splitlines() + ["(the end)"], b[1].splitlines() + ["(the end)"]
                at = next((i for i, (x, y) in enumerate(zip(la, lb)) if x != y), 0)
                fails.append(f"{name}: tosh {a[0]} {la[at][:80]!r}, dash {b[0]} {lb[at][:80]!r}")
    return fails


def damaged(rng, cases):
    b = bytearray(rng.choice(cases)[1].encode())
    for _ in range(rng.randint(1, 6)):
        kind, i = rng.random(), rng.randrange(len(b) + 1)
        if kind < 0.45:
            b[i:i] = rng.choice(PIECES)
        elif kind < 0.75:
            del b[i:i + rng.randint(1, 8)]
        elif kind < 0.9:
            j = rng.randrange(len(b) + 1)
            b[i:i] = b[j:j + rng.randint(1, 30)]
        else:
            del b[i:]
    return bytes(b)


def fuzz(tosh, cases, seconds):
    """(how many, failures): damaged scripts read and never run."""
    end = time.time() + seconds

    def worker(seed):
        rng, n = random.Random(seed), 0
        while time.time() < end:
            text = damaged(rng, cases)
            r = subprocess.run([tosh, "-n"], input=text, env=ENV, capture_output=True, timeout=30)
            n += 1
            if r.returncode < 0 or re.search(rb"Sanitizer|runtime error", r.stderr):
                return n, f"seed {seed}: {text!r}\n{r.stderr.decode(errors='replace')[:1200]}"
        return n, None

    with concurrent.futures.ThreadPoolExecutor(hostcheck.jobs()) as pool:
        done = list(pool.map(worker, range(hostcheck.jobs())))
    return sum(n for n, _ in done), [f for _, f in done if f]


def control_red(control):
    with tempfile.TemporaryDirectory(prefix="tosh.") as tmp:
        return compare(build_tosh(tmp, control), build_dash(tmp), read_cases())


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-k", metavar="SUBSTR", default="", help="only the cases whose name has it")
    ap.add_argument("--fuzz", type=float, default=2, metavar="SECONDS")
    ap.add_argument("--keep", metavar="DIR", help="leave both shells there, to run by hand")
    ap.add_argument("--positive-control", action="store_true", help="break each rule in a copy; every one must go RED")
    args = ap.parse_args()
    if args.positive_control:
        red = 0
        for c, (ok, fails, _) in zip(CONTROLS, hostcheck.run_parallel(control_red, CONTROLS, workers=4)):
            red += bool(ok and fails)
            print(f"  {'RED  ' if ok and fails else 'green' if ok else 'ERROR'} {c[0]}: "
                  f"{(fails[0] if fails else '') if ok else fails}"[:220])
        print(f"tosh_hostcheck: positive control: {red} of {len(CONTROLS)} RED")
        return 0 if red == len(CONTROLS) else 1
    cases = [c for c in read_cases() if args.k in c[0]]
    fails = hostcheck.stale_controls([(c[0], f"{BASE}/{c[1]}", c[2]) for c in CONTROLS])
    with tempfile.TemporaryDirectory(prefix="tosh.") as tmp:
        if args.keep:
            tmp = args.keep
            os.makedirs(tmp, exist_ok=True)
        tosh, dash = build_tosh(tmp), build_dash(tmp)
        fails += compare(tosh, dash, cases)
        n, crashed = fuzz(tosh, cases, args.fuzz)
        fails += crashed
    for f in fails:
        print("  FAIL", f)
    print(f"tosh_hostcheck: {'FAIL' if fails else 'PASS'}, {len(cases)} scripts, {n} damaged ones")
    return 1 if fails or not cases else 0


if __name__ == "__main__":
    sys.exit(main())
