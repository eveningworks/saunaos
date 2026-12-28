#!/usr/bin/env python3
"""tools/hostchecks/regex_hostcheck.py -- tolibc's regex against glibc's, on the HOST.

WHY THIS EXISTS SEPARATELY FROM /tests/regex_test
-------------------------------------------------
The ring-3 test asserts that `userland/libs/libc/regex.c` agrees with the
expected spans written in `userland/tests/regex_cases.h`. Both halves
of that were written by the same person at the same time, so it cannot
catch the one failure mode that matters most for a spec implementation:
**an expectation that is simply wrong.**

So this compiles the SAME case table twice -- once against the real
`userland/libs/libc/regex.c`, once against the host's glibc `<regex.h>` --
and compares. glibc shares no code, no author and no assumptions with
this engine; where the two agree, the expected value is almost
certainly right. Same idea as `tools/hostchecks/uimg_hostcheck.py` checking the
JPEG decoder against libjpeg.

It also pins the DIVERGENCES. Three are deliberate (below); anything
else appearing here is a bug in one of them, and historically the one
with the bug has not been glibc.

Then random patterns, basic and extended, through both engines for a few
seconds, the groups compared as well (`--fuzz SECONDS`): the table holds
what somebody thought of.

ON DEMAND, and not in the gate: it needs a host gcc and glibc, and
`preflight.sh` must not start requiring either -- the same rule that
keeps Docker and ruff out of it.
"""

RUNNER = {
    "covers": "tolibc's regex against glibc's, case by case",
    "parallel": True,
    "needs": ["host_cc", "needs gcc on PATH"],
}

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402
HERE = toolpath.TOOLS
REPO = os.path.dirname(HERE)

# Where tolibc deliberately differs from glibc. Each entry is a pattern
# from the case table plus WHY -- an unexplained entry here would just
# be a bug with a note on it.
# Keys are the pattern AS IT APPEARS IN THE HEADER SOURCE, i.e. with C
# escaping still on it (`a\\tb`, not `a\tb`) -- that is what the report
# below extracts, and normalising instead would mean re-implementing C
# string escaping to compare two strings.
KNOWN_DIVERGENCES = {
    r"a\\tb":
        "tolibc reads \\t \\n \\r \\f \\v as the control characters they "
        "name; POSIX leaves them undefined and glibc treats \\t as a "
        "literal 't'. GNU grep does what tolibc does, and it is what "
        "anybody typing \\t means.",
    "abc)":
        "tolibc REFUSES an unmatched ')'; glibc accepts it as a literal. "
        "POSIX calls it undefined, and a parser here rejects rather than "
        "guesses.",
    r"(a)\\1":
        "back-references. glibc supports them in ERE as a GNU extension; "
        "an NFA simulation fundamentally cannot, which is the price of "
        "not being able to blow up on (a*)*b. Refused by name.",
}

HARNESS = r'''
#include <regex.h>
#include <stdio.h>
#include <string.h>
#include "regex_cases.h"

int main(void) {
    for (int i = 0; i < RX_CASE_COUNT; i++) {
        const struct rx_case *c = &RX_CASES[i];
        regex_t re;
        int cf = REG_EXTENDED | (c->icase ? REG_ICASE : 0);
        if (regcomp(&re, c->pattern, cf) != 0) { printf("%d ERR\n", i); continue; }
        regmatch_t m[10];
        if (regexec(&re, c->input, 10, m, 0) == 0)
            printf("%d %d %d\n", i, (int)m[0].rm_so, (int)m[0].rm_eo);
        else
            printf("%d NOMATCH\n", i);
        // The same input as a RANGE of a longer string, which must not be
        // looked at outside it. NOTBOL: glibc and BSD differ on `^` there.
        char wide[1024];
        int n = (int)strlen(c->input);
        snprintf(wide, sizeof wide, "ab%scd", c->input);
        m[0].rm_so = 2;
        m[0].rm_eo = 2 + n;
        if (regexec(&re, wide, 10, m, REG_STARTEND | REG_NOTBOL) == 0)
            printf("%d STARTEND %d %d\n", i, (int)m[0].rm_so, (int)m[0].rm_eo);
        else
            printf("%d STARTEND NOMATCH\n", i);
        regfree(&re);
    }
    for (int i = 0; i < RX_BAD_COUNT; i++) {
        regex_t re;
        int ok = regcomp(&re, RX_BAD[i].pattern, REG_EXTENDED) == 0;
        if (ok) regfree(&re);
        printf("BAD%d %s\n", i, ok ? "ACCEPTED" : "rejected");
    }
    return 0;
}
'''


# Both engines in one process: ours under names of its own.
OURS = r'''
#include <regex.h>
#define regcomp our_regcomp
#define regexec our_regexec
#define regfree our_regfree
#define regerror our_regerror
#include "REGEX_C"
'''
RUN = r'''
int NAME(const char *p, const char *s, int ere, int icase, int out[20]) {
    regex_t re;
    if (COMP(&re, p, (ere ? REG_EXTENDED : 0) | (icase ? REG_ICASE : 0)) != 0) return -1;
    regmatch_t m[10];
    int hit = EXEC(&re, s, 10, m, 0) == 0;
    for (int i = 0; hit && i < 10; i++) { out[2 * i] = (int)m[i].rm_so; out[2 * i + 1] = (int)m[i].rm_eo; }
    FREE(&re);
    return hit;
}
'''
FUZZ = r'''
#include <locale.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
RUN_GLIBC
int ours(const char *p, const char *s, int ere, int icase, int out[20]);
// Not asked, because glibc's own answer is not to be had: what a repeated
// group holds (it takes minutes over nested ones); what any group holds
// beside a word's edge, or when two branches match the same text (it takes
// now the first, now the second); and `\\B`, which `a*\\B` finds at the
// end of a word.
static int edges(const char *p) { return strstr(p, "\\b") || strstr(p, "\\<") || strstr(p, "\\>"); }
// A group that matched nothing and one never reached are the same to a caller.
static int same(const int *a, const int *b, int groups) {
    if (a[0] != b[0] || a[1] != b[1]) return 0;
    for (int i = 1; i < 10 && groups; i++) {
        if (a[2 * i] == a[2 * i + 1] && b[2 * i] == b[2 * i + 1]) continue;
        if (a[2 * i] != b[2 * i] || a[2 * i + 1] != b[2 * i + 1]) return 0;
    }
    return 1;
}
static const char *const BRE[] = { "a", "b", "_", " ", ".", "a*", ".*", "\\(a\\)", "\\(a*\\)", "\\(a\\|ab\\)", "\\(.*\\)", "\\|", "^", "$",
    "b\\+", "b\\?", "a\\{1,2\\}", "[ab]", "[^a]*", "\\w", "\\W", "\\b", "\\<", "\\>", "*", "+", "?", "|", "(", ")", "{", "[]\\]",
    "[[:upper:]]", "\\s", "\303\244", "[a\303\244-\303\266]", "[^\303\244]", "[[:lower:]]*" };
static const char *const ERE[] = { "a", "b", "_", " ", ".", "a*", ".*", "(a)", "(a*)", "(a|ab)", "(.*)", "|", "^", "$", "b+", "b?", "a{1,2}",
    "[ab]", "[^a]*", "\\w", "\\W", "\\b", "\\<", "\\>", "\\+", "\\(", "\\)", "[]\\]", "[[:upper:]]", "\\s", "\303\244",
    "[a\303\244-\303\266]", "[^\303\244]", "[[:lower:]]*" };
static const char *const TEXT[] = { "a", "a", "b", "b", "A", "_", " ", "]", "\\", "+", "\303\244", "\303\204", "\303\266", "\342\202\254" };
#define ONE_OF(a) a[(unsigned)rand() % (sizeof a / sizeof *a)]
int main(int argc, char **argv) {
    (void)argc;
    setlocale(LC_ALL, "C.UTF-8");
    srand((unsigned)atoi(argv[2]));
    long n = 0, bad = 0;
    time_t end = time(0) + atoi(argv[1]);
    while (time(0) < end && bad < 5) {
        char p[256] = "", s[64] = "";
        int ere = rand() & 1, icase = rand() % 5 == 0, a[20], b[20];
        int branches = 0;
        for (int k = 1 + rand() % 7; k > 0; k--) {
            const char *piece = ere ? ONE_OF(ERE) : ONE_OF(BRE);
            branches |= !strcmp(piece, ere ? "|" : "\\|");
            strcat(p, piece);
        }
        for (int k = rand() % 9; k > 0; k--) strcat(s, ONE_OF(TEXT));
        if (strstr(p, ")*")) continue;
        int x = ours(p, s, ere, icase, a), y = glibc(p, s, ere, icase, b);
        if (x < 0 || y < 0) continue;       // which nonsense is refused is the table's business
        n++;
        if (x == y && (!x || same(a, b, !branches && !edges(p)))) continue;
        bad++;
        printf("FAIL %s /%s/%s on '%s': ours %d", ere ? "ERE" : "BRE", p, icase ? "i" : "", s, x);
        for (int i = 0; x > 0 && i < 6; i++) printf(" %d", a[i]);
        printf(", glibc %d", y);
        for (int i = 0; y > 0 && i < 6; i++) printf(" %d", b[i]);
        printf("\n");
    }
    printf("%ld\n", n);
    return 0;
}
'''


def runner(name, prefix):
    return (RUN.replace("NAME", name).replace("COMP", f"{prefix}regcomp").replace("EXEC", f"{prefix}regexec")
            .replace("FREE", f"{prefix}regfree"))


def fuzz(workdir, seconds):
    """(patterns both engines took, the lines that differ)."""
    inc = hostcheck.write(workdir, "fuzz/inc/regex.h", open(os.path.join(REPO, "userland/libs/libc/include/regex.h")).read())
    hostcheck.stage(workdir, "kernel/include/api/kutf8.h", dest="fuzz/inc/kutf8.h")
    ours = hostcheck.write(workdir, "fuzz/ours.c", OURS.replace("REGEX_C", os.path.join(REPO, "userland/libs/libc/regex.c")) +
                           runner("ours", "our_"))
    drv = hostcheck.write(workdir, "fuzz/fuzz.c", FUZZ.replace("RUN_GLIBC", "static " + runner("glibc", "").lstrip()))
    flags = ["-std=gnu11", "-O1", "-g", "-w", "-fsanitize=address,undefined"]
    obj = hostcheck.compile_objects(os.path.join(workdir, "o1"), [ours], flags=flags, includes=[os.path.dirname(inc)], tool="regex_hostcheck")
    obj += hostcheck.compile_objects(os.path.join(workdir, "o2"), [drv], flags=flags, tool="regex_hostcheck")
    exe = hostcheck.link(workdir, "fuzzer", obj, flags=flags, tool="regex_hostcheck")
    seed = int(time.time())
    runs = [subprocess.Popen([exe, str(seconds), str(seed + i)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
            for i in range(hostcheck.jobs())]
    n, bad = 0, []
    for r in runs:
        lines = r.communicate()[0].splitlines()
        if r.returncode or not lines or not lines[-1].isdigit():
            bad.append("the fuzzer itself: " + " | ".join(lines[-6:]))
            continue
        n += int(lines[-1])
        bad += lines[:-1]
    return n, bad


def build_and_run(workdir, use_ours):
    """Compile the harness against ours or glibc's regex; return its lines."""
    src = os.path.join(workdir, "h.c")
    with open(src, "w") as f:
        f.write(HARNESS)
    inc = [f"-I{os.path.join(REPO, 'userland', 'tests')}"]
    srcs = [src]
    if use_ours:
        # Our regex.h shadows the system one, and our regex.c provides
        # the symbols -- so the object file's strong definitions win
        # over libc's at link time.
        ourinc = os.path.join(workdir, "inc")
        os.makedirs(ourinc, exist_ok=True)
        shutil.copy(os.path.join(REPO, "userland", "libs", "libc", "include", "regex.h"), ourinc)
        shutil.copy(os.path.join(REPO, "kernel", "include", "api", "kutf8.h"), ourinc)
        inc.insert(0, f"-I{ourinc}")
        srcs.append(os.path.join(REPO, "userland", "libs", "libc", "regex.c"))
    out = os.path.join(workdir, "ours" if use_ours else "glibc")
    r = subprocess.run(["gcc", "-std=gnu11", "-O1", "-w", *inc, "-o", out, *srcs],
                       capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"regex_hostcheck: build failed\n{r.stderr}")
    r = subprocess.run([out], capture_output=True, text=True)
    return r.stdout.splitlines()


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("-v", "--verbose", action="store_true")
    ap.add_argument("--fuzz", type=int, default=3, metavar="SECONDS", help="random patterns through both, 0 for none")
    args = ap.parse_args()

    if not shutil.which("gcc"):
        print("regex_hostcheck: SKIP -- no host gcc")
        return 0

    # The case table is the input; read it for the pattern names so a
    # divergence can be reported by pattern rather than by index.
    cases_h = open(os.path.join(REPO, "userland", "tests", "regex_cases.h")).read()

    with tempfile.TemporaryDirectory(prefix="rxhost.") as wd:
        ours = build_and_run(wd, True)
        glibc = build_and_run(wd, False)
        tried, wrong = fuzz(wd, args.fuzz) if args.fuzz else (0, [])

    if len(ours) != len(glibc):
        sys.exit("regex_hostcheck: the two runs produced different line counts "
                 "-- the harness or the table is broken, not the engine")

    diffs, unexplained = [], []
    for a, b in zip(ours, glibc):
        if a == b:
            continue
        key = a.split()[0]
        # Recover the pattern this line is about, for the report.
        pat = None
        if key.startswith("BAD"):
            idx = int(key[3:])
            body = cases_h.split("RX_BAD[] = {")[1]
            rows = [ln for ln in body.splitlines() if ln.strip().startswith("{")]
            if idx < len(rows):
                pat = rows[idx].split('"')[1]
        else:
            idx = int(key)
            body = cases_h.split("RX_CASES[] = {")[1]
            rows = [ln for ln in body.splitlines() if ln.strip().startswith("{")]
            if idx < len(rows):
                pat = rows[idx].split('"')[1]
        diffs.append((pat, a, b))
        if pat not in KNOWN_DIVERGENCES:
            unexplained.append((pat, a, b))

    print(f"regex_hostcheck: {len(ours)} cases, {len(diffs)} divergence(s) from glibc")
    for pat, a, b in diffs:
        known = pat in KNOWN_DIVERGENCES
        print(f"  {'known ' if known else 'UNKNOWN'}  /{pat}/   ours: {a}   glibc: {b}")
        if known and args.verbose:
            print(f"           {KNOWN_DIVERGENCES[pat]}")

    print(f"regex_hostcheck: {tried} random patterns, {len(wrong)} answered differently")
    for w in wrong:
        print(" ", w)
    if wrong:
        return 1
    if unexplained:
        print(f"\nregex_hostcheck: FAIL -- {len(unexplained)} unexplained divergence(s).")
        print("Either tolibc is wrong, or the difference is deliberate and belongs")
        print("in KNOWN_DIVERGENCES with the reason. Historically it is the former.")
        return 1
    print("regex_hostcheck: PASS -- every difference from glibc is a documented one")
    return 0


if __name__ == "__main__":
    sys.exit(main())
