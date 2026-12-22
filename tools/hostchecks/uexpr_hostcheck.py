#!/usr/bin/env python3
"""Check userland/libs/base/uexpr.c (Start search's sums) against Python's arithmetic, on the HOST.

uexpr turns what a person typed into Start's search field into the "= 2400" row, and works out the
Calculator's sums, so a wrong answer is shown as a fact. Known cases first -- precedence, a right-grouping
^, unary minus under ^, a percent of the sum so far or of one, the decimals a double holds, and the texts
that must NOT count as a sum (a bare number, a division by zero, a word with a hyphen); the Calculator's
question (a bare number is fine, WHY a sum has no answer, the previous one carried on) -- then thousands of random expressions, each checked against Python evaluating the same
text (the same IEEE operations in the same order), formatted by the rule uexpr_format() documents.

  python3 tools/hostchecks/uexpr_hostcheck.py
  python3 tools/hostchecks/uexpr_hostcheck.py --count 20000
  python3 tools/hostchecks/uexpr_hostcheck.py --positive-control

Exit status is non-zero if any answer disagrees.
"""

# Start search's sums against Python on the same text: the known cases,
# then random expressions. Under a second.
RUNNER = {"name": "uexpr_host", "covers": "uexpr (Start search's sums) against Python", "parallel": True}

import argparse
import os
import random
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402

DRIVER = r"""
#include "base/uexpr.h"
#include <stdio.h>
#include <string.h>

int main(void) {
    char line[4096];
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\n")] = 0;
        double v;
        char out[32];
        // "?<sum>": the Calculator's question, its previous answer 1/3.
        if (line[0] == '?') {
            static const char *const WHY[] = { "ok", "syntax", "divzero", "range", "power" };
            double ans = 1.0 / 3;
            enum uexpr_result r = uexpr_calc(line + 1, &ans, &v);
            if (r == UEXPR_OK) uexpr_format(v, out, sizeof out);
            printf("%s\n", r == UEXPR_OK ? out : WHY[r]);
            continue;
        }
        if (uexpr_eval(line, &v)) { uexpr_format(v, out, sizeof out); printf("%s\n", out); }
        else printf("-\n");
    }
    return 0;
}
"""

# Precedence lost: * and / bind no tighter than + and -, so 1+2*3 is 9.
CONTROL = ("    double v = term(p);\n    for (;;) {", "    double v = unary(p);\n    for (;;) {")

KNOWN = [
    ("1920*1.25", "2400"), ("0.1+0.2", "0.3"), ("2+2=", "4"), (" 2 + 2 = ", "4"),
    ("(3+4)^2/7", "7"), ("-2^2", "-4"), ("2^-1", "0.5"), ("2^3^2", "512"), ("1+2*3", "7"),
    ("7÷2", "3.5"), ("6×7", "42"), ("1/3", "0.3333333333"), ("2/3", "0.6666666667"),
    ("-0*1", "0"), ("((((1+1))))", "2"), ("10^14", "100000000000000"), ("5--3", "8"),
    ("123456789012*10", "1234567890120"), ("1.5^2", "2.25"), (".5+.5", "1"),
    # A lone percent added or taken off is OF THE SUM SO FAR; any other a hundredth.
    ("249-15%", "211.65"), ("200 + 15 %", "230"), ("200*15%", "30"), ("50%*2", "1"), ("100+50%+50%", "225"),
    ("200+10%*2", "200.2"), ("200+(15%)", "200.15"), ("200+-10%", "180"), ("100-50%/2", "99.75"),
    ("2^200%", "4"), ("200+2^200%", "204"), ("84/292*100", "28.7671232877"),
    ("15%", None), ("10%3", None), ("%", None), ("5+%", None), ("@*3", None),
    # The Calculator's question.
    ("?1920", "1920"), ("?15%", "0.15"), ("?-(5)", "-5"), ("?@*3", "1"), ("?1/3*3", "1"), ("?-@", "-0.3333333333"),
    ("?1/0", "divzero"), ("?0^-1", "divzero"), ("?5/(3-3)", "divzero"), ("?10^15", "range"), ("?2^2000", "power"),
    ("?2^0.5", "power"), ("?2+", "syntax"), ("?", "syntax"), ("?(1/0", "divzero"), ("?@@", "syntax"),
    # Not a sum: no operator, an answer it cannot show, or not arithmetic at all.
    ("1920", None), ("(5)", None), ("-5", None), ("+5", None), ("1/0", None), ("10^15", None),
    ("2^0.5", None), ("2^(10^300)", None), ("2^2000", None), ("3d", None), ("a-b", None), ("", None), ("1.2.3", None), ("1e5+1", None),
    ("c++", None), ("2+", None), ("(1+2", None), ("1+2)", None), ("2 3", None), ("2+2==", None),
    ("(" * 100 + "1+1" + ")" * 100, None), ("-" * 100 + "1+1", None), ("1+" + "9" * 20, None),
]


def py_format(v):
    """uexpr_format()'s rule, in Python's floats -- the same operations."""
    neg = v < 0
    v = -v if neg else v
    ip = int(v)
    frac = v - float(ip)
    dec = min(10, max(0, 15 - len(str(ip))))
    scale = 10 ** dec
    fd = int(frac * float(scale) + 0.5)
    if fd >= scale:
        ip, fd = ip + 1, fd - scale
    while dec > 0 and fd % 10 == 0:
        fd, dec = fd // 10, dec - 1
    if not ip and not fd:
        neg = False
    s = ("-" if neg else "") + str(ip)
    return s + "." + str(fd).rjust(dec, "0") if dec else s


def random_expr(rng, depth=0):
    """(text for uexpr, text for Python), an operator at the top -- a lone
    number is not a sum. ^ only as a small whole base to a
    small power, where Python's pow() is exact and cannot differ from
    squaring by a last bit."""
    if depth > 3 or (depth and rng.random() < 0.3):
        r = rng.random()
        if r < 0.15:
            b, e = rng.randint(0, 12), rng.randint(0, 5)
            return f"{b}^{e}", f"({b}.0**{e})"
        n = str(rng.randint(0, 9999))
        if r < 0.55:
            n += "." + str(rng.randint(0, 999)).rjust(rng.randint(1, 3), "0")
        pn = n if "." in n else n + ".0"   # a double, as uexpr's, not Python's exact int
        if rng.random() < 0.1:
            return "-" + n, "(-" + pn + ")"
        return n, pn
    a, pa = random_expr(rng, depth + 1)
    b, pb = random_expr(rng, depth + 1)
    op = rng.choice("+-*/")
    sp = " " if rng.random() < 0.3 else ""
    t, pt = f"{a}{sp}{op}{sp}{b}", f"{pa}{op}{pb}"
    if rng.random() < 0.4:
        t, pt = f"({t})", f"({pt})"
    return t, pt


def python_answer(pt):
    try:
        v = eval(pt, {"__builtins__": {}})   # noqa: S307 -- our own generated arithmetic
    except ZeroDivisionError:
        return None
    v = float(v)
    if not (-1e15 < v < 1e15):
        return None
    return py_format(v)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--count", type=int, default=5000)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--positive-control", action="store_true",
                    help="drop the precedence of * and / in a copy; the check must fail")
    args = ap.parse_args()

    rng = random.Random(args.seed)
    cases = [(t, want) for t, want in KNOWN]
    for _ in range(args.count):
        t, pt = random_expr(rng)
        # A division by zero is uexpr's "no sum" -- but Python divides by
        # a zero only where uexpr does, so the same answer either way.
        cases.append((t, python_answer(pt)))

    with tempfile.TemporaryDirectory() as tmp:
        hostcheck.stage(tmp, "userland/libs/base/uexpr.h", dest="base/uexpr.h")
        src = hostcheck.stage(tmp, "userland/libs/base/uexpr.c", edits=[CONTROL],
                              apply=args.positive_control, tool="uexpr_hostcheck")
        drv = hostcheck.write(tmp, "driver.c", DRIVER)
        exe = hostcheck.compile(tmp, "uexpr_host", [src, drv], includes=[tmp, os.path.dirname(src)],
                                tool="uexpr_hostcheck")
        feed = "".join(t + "\n" for t, _ in cases)
        out = subprocess.run([exe], input=feed, capture_output=True, text=True,
                             check=True).stdout.split("\n")

    bad = 0
    for (t, want), got in zip(cases, out):
        if got != (want if want is not None else "-"):
            bad += 1
            if bad <= 8:
                print(f"MISMATCH {t!r}: uexpr {got!r}, expected {want!r}")
    print(f"uexpr_hostcheck: {len(cases) - bad}/{len(cases)} answers agree "
          f"({len(KNOWN)} known, {args.count} random)")
    if args.positive_control:
        if bad:
            print("uexpr_hostcheck: positive control FAILED the check, as it must")
            return 0
        print("uexpr_hostcheck: positive control PASSED -- the check cannot see lost precedence")
        return 1
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
