#!/usr/bin/env python3
"""Check userland/libs/base/uexpr.c (Start search's sums) against Python's arithmetic, on the HOST.

uexpr turns what a person typed into Start's search field into the "= 2400" row, and works out the
Calculator's sums, so a wrong answer is shown as a fact. Known cases first -- precedence, a right-grouping
^, unary minus under ^, a percent of the sum so far or of one, the decimals a double holds, and the texts
that must NOT count as a sum (a bare number, a division by zero, a word with a hyphen); the Calculator's
question (a bare number is fine, functions and constants in either angle unit, WHY a sum has no answer,
the previous one carried on) -- then thousands of random expressions, each checked against Python evaluating the same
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
        // "?<sum>": the Calculator's question, its previous answer 1/3; "~" the same in radians.
        if (line[0] == '?' || line[0] == '~') {
            static const char *const WHY[] = { "ok", "syntax", "divzero", "range", "domain" };
            double ans = 1.0 / 3;
            enum uexpr_result r = uexpr_calc(line + 1, &ans, line[0] == '?' ? UEXPR_DEGREES : UEXPR_RADIANS, &v);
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
CONTROL = ("    double v = term(p);\n    double peak", "    double v = unary(p);\n    double peak")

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
    ("?1/0", "divzero"), ("?0^-1", "divzero"), ("?5/(3-3)", "divzero"), ("?10^15", "1E15"), ("?2^2000", "range"),
    ("?2^0.5", "1.4142135624"), ("?2+", "syntax"), ("?", "syntax"), ("?(1/0", "divzero"), ("?@@", "syntax"),
    # Powers that are not whole, and answers past the digits a double holds.
    ("2^0.5", "1.4142135624"), ("8^(1/3)", "2"), ("?(-8)^0.5", "domain"), ("?(-8)^(1/3)", "domain"), ("?0^0.5", "0"),
    ("?0^-0.5", "divzero"), ("?4^-0.5", "0.5"), ("?2^-1030/2^-1030", "1"), ("10^15", "1E15"), ("1/10^11", "1E-11"),
    ("-2/3/10^9", "-6.6666666667E-10"), ("999999999999999+0", "999999999999999"), ("1/10^6", "0.000001"),
    ("9.99999999999/10^7", "1E-6"), ("9.9999999999999*10^20", "1E21"), ("1.5E-3*2", "0.003"), ("1E3+1", "1001"),
    ("1.5E+3*1", "1500"), ("1E", None), ("1E-", None), ("1E400*1", None), ("?1E-400", "0"), ("?1/(10^400)", "range"),
    ("?1E300*1E300/1E300", "range"), ("?6.02E23", "6.02E23"),
    # Only the last bits left: nothing.
    ("0.1+0.2-0.3", "0"), ("1.1-1-0.1", "0"), ("5-(0.3-0.1-0.2)", "5"), ("1E15+1-1E15", "1"),
    ("1E17-1E17+5", "5"), ("1E15-1E15+0.4", "0.4"), ("5-5+1E-16", "1E-16"), ("1E15-999999999999999-0.7", "0.3"),
    # ...but whole numbers a double holds leave no such bits.
    ("3E15+1-3E15", "1"), ("3*10^15+1-3*10^15", "1"), ("2^53-(2^53-1)", "1"), ("9E15-8999999999999999", "1"),
    ("0.3-0.1-0.2+3E15+1-3E15", "1"), ("0E999+1", "1"),
    # A last bit off a whole number is that number.
    ("?(64^(1/3))!", "24"), ("?(-2)^(64^(1/3))", "16"), ("?asin(sqrt(2)^2/2)", "90"), ("?acos(-(sqrt(2)^2)/2)", "180"),
    ("?asin(1.000000001)", "domain"), ("?4.000000001!", "domain"),
    # The Calculator's names, and no launcher's.
    ("?pi", "3.1415926536"), ("?e", "2.7182818285"), ("?sqrt(9)", "3"), ("?sqrt(-1)", "domain"), ("?cbrt(-27)", "-3"),
    ("?abs(3-10)", "7"), ("?ln(e^2)", "2"), ("?ln(0)", "domain"), ("?log(1000)", "3"), ("?log(-1)", "domain"),
    ("?sqrt(3^2+4^2)*sin(30)", "2.5"), ("?sin(180)", "0"), ("?sin(-90)", "-1"), ("?cos(90)", "0"), ("?cos(60)", "0.5"),
    ("?cos(270)", "0"), ("?tan(45)", "1"), ("?tan(-45)", "-1"), ("?tan(90)", "domain"), ("?tan(270)", "domain"), ("?tan(180)", "0"),
    ("?sin(36000030)", "0.5"), ("?asin(0.5)", "30"), ("?acos(0)", "90"), ("?atan(1)", "45"), ("?asin(2)", "domain"),
    ("~sin(pi)", "0"), ("~cos(pi/2)", "0"), ("~tan(pi/2)", "domain"), ("~sin(100*pi)", "0"), ("~sin(1)", "0.8414709848"),
    ("~acos(-1)", "3.1415926536"), ("~sin(1E-9)", "1E-9"), ("~cos(pi)", "-1"),
    ("~sin(1E16)^2+cos(1E16)^2", "1"), ("~abs(tan(1E16))*0", "0"),
    ("?5!", "120"), ("?0!", "1"), ("?3!!", "720"), ("?2^3!", "64"), ("?20!", "2.4329020082E18"), ("?170!", "7.2574156153E306"),
    ("?171!", "range"), ("?2.5!", "domain"), ("?(-3)!", "domain"), ("?-3!", "-6"), ("?200+5!%", "440"),
    ("?-e^2", "-7.3890560989"), ("?sin 30", "syntax"), ("?sin", "syntax"), ("?sin()", "syntax"), ("?foo(1)", "syntax"),
    ("?pie", "syntax"), ("?2pi", "syntax"), ("pi*2", None), ("sin(30)", None), ("5!+1", None), ("e-e", None),
    # Not a sum: no operator, an answer it cannot show, or not arithmetic at all.
    ("1920", None), ("(5)", None), ("-5", None), ("+5", None), ("1/0", None),
    ("2^(10^300)", None), ("2^2000", None), ("3d", None), ("a-b", None), ("", None), ("1.2.3", None), ("1e5+1", None),
    ("c++", None), ("2+", None), ("(1+2", None), ("1+2)", None), ("2 3", None), ("2+2==", None),
    ("(" * 100 + "1+1" + ")" * 100, None), ("-" * 100 + "1+1", None), ("1+" + "9" * 20, None),
]


def py_format(v):
    """uexpr_format()'s rule, in Python's floats -- the same operations."""
    if v and not 1e-6 <= abs(v) < 1e15:
        m, e = f"{v:.10e}".split("e")
        return m.rstrip("0").rstrip(".") + "E" + str(int(e))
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


class Num(float):
    """A double whose sum comes to 0 when only the last bits of its largest part are left, as uexpr's
    does. `peak` is that part, for as long as the + and - go on: a bracket's Num() starts again."""

    peak = None

    def __add__(self, o):
        r = float(self) + float(o)
        peak = max(abs(float(self)) if self.peak is None else self.peak, abs(float(o)), abs(r))
        n = Num(0 if abs(r) < peak * 2.0 ** -51 and abs(r) < abs(float(o)) * 2.0 ** -40 else r)
        n.peak = peak if n else 0.0
        return n

    def __sub__(self, o):
        return self + Num(-float(o))

    def __mul__(self, o):
        return Num(float(self) * float(o))

    def __truediv__(self, o):
        return Num(float(self) / float(o))

    def __neg__(self):
        return Num(-float(self))


def random_expr(rng, depth=0):
    """(text for uexpr, text for Python), an operator at the top -- a lone
    number is not a sum. ^ only as a small whole base to a
    small power, where Python's pow() is exact and cannot differ from
    squaring by a last bit."""
    if depth > 3 or (depth and rng.random() < 0.3):
        r = rng.random()
        if r < 0.15:
            b, e = rng.randint(0, 12), rng.randint(0, 5)
            return f"{b}^{e}", f"N({b}.0**{e})"
        n = str(rng.randint(0, 9999))
        if r < 0.55:
            n += "." + str(rng.randint(0, 999)).rjust(rng.randint(1, 3), "0")
        pn = n if "." in n else n + ".0"   # a double, as uexpr's, not Python's exact int
        if rng.random() < 0.1:
            return "-" + n, "(-N(" + pn + "))"
        return n, f"N({pn})"
    a, pa = random_expr(rng, depth + 1)
    b, pb = random_expr(rng, depth + 1)
    op = rng.choice("+-*/")
    sp = " " if rng.random() < 0.3 else ""
    t, pt = f"{a}{sp}{op}{sp}{b}", f"{pa}{op}{pb}"
    if rng.random() < 0.4:
        t, pt = f"({t})", f"N({pt})"
    return t, pt


def python_answer(pt):
    try:
        v = eval(pt, {"__builtins__": {}, "N": Num})   # noqa: S307 -- our own generated arithmetic
    except ZeroDivisionError:
        return None
    v = float(v)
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
                                tool="uexpr_hostcheck", libs=["m"])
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
