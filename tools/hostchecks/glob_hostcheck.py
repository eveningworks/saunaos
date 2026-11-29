#!/usr/bin/env python3
"""tools/hostchecks/glob_hostcheck.py -- tolibc's fnmatch() and glob() against glibc's, on the HOST.

The same case table is compiled twice -- once against
`userland/libs/libc/fnmatch.c` + `glob.c`, once against the host's glibc
-- and the two outputs are compared line by line. glibc shares no code
with ours, so where they agree the answer is almost certainly right
(regex_hostcheck.py's idea).

The glob() half runs in a scratch directory tree built here, so both
builds walk the same names. Both read it through the host's readdir(),
so `.` and `..` appear to both alike.
"""

RUNNER = {
    "name": "glob_host",
    "covers": "tolibc's fnmatch/glob against glibc's, case by case",
    "gate": True,
    "parallel": True,
    "needs": ["host_cc", "needs gcc on PATH"],
}

import argparse
import os
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
REPO = os.path.dirname(toolpath.TOOLS)
LIBC = os.path.join(REPO, "userland", "libs", "libc")

# Where ours deliberately differs, keyed by the case as describe() prints
# it, with the reason. An unexplained entry would be a bug with a note on it.
KNOWN_DIVERGENCES = {
    "fnmatch('??', 'ä', 0)":
        "glibc in a UTF-8 locale also accepts the two BYTES of one character, "
        "so both `?` and `??` match `ä`; ours counts the character once.",
    "glob('.*', 0)":
        "glibc's `.*` includes `.` and `..`; ours matches them only when written, "
        "as bash 5.2's globskipdots and zsh do, so `rm -r .*` cannot reach the parent.",
    "glob('other/.*', 0)":
        "the same rule as `.*`: no `.` or `..` from a pattern.",
}

# (pattern, string, flags) -- flags as C expressions.
FNMATCH = [
    ("*", "abc", "0"), ("*", "", "0"), ("a*", "abc", "0"), ("*c", "abc", "0"),
    ("a*c", "ac", "0"), ("a*c", "abd", "0"), ("*a*a*a*b", "a" * 40, "0"),
    ("*a*a*b", "aaaab", "0"), ("?", "a", "0"), ("?", "", "0"), ("??", "a", "0"),
    ("a?c", "abc", "0"), ("[abc]", "b", "0"), ("[abc]", "d", "0"),
    ("[!abc]", "d", "0"), ("[^abc]", "a", "0"), ("[a-z]", "m", "0"),
    ("[a-z]", "M", "0"), ("[a-z]", "M", "FNM_CASEFOLD"), ("A", "a", "FNM_CASEFOLD"),
    ("[]a]", "]", "0"), ("[!]a]", "]", "0"), ("[a-]", "-", "0"), ("[-a]", "-", "0"),
    ("[[:digit:]]", "7", "0"), ("[[:digit:]]", "x", "0"), ("[[:alpha:][:digit:]]", "q", "0"),
    ("[![:space:]]", " ", "0"), ("[", "[", "0"), ("[a", "[a", "0"), ("a[", "a[", "0"),
    ("\\*", "*", "0"), ("\\*", "a", "0"), ("\\*", "\\*", "FNM_NOESCAPE"),
    ("\\a", "a", "0"), ("[\\]]", "]", "0"), ("a\\", "a\\", "FNM_NOESCAPE"),
    ("*", "a/b", "0"), ("*", "a/b", "FNM_PATHNAME"), ("*/*", "a/b", "FNM_PATHNAME"),
    ("a?b", "a/b", "FNM_PATHNAME"), ("a[/]b", "a/b", "FNM_PATHNAME"), ("a[/]b", "a/b", "0"),
    ("*", ".x", "FNM_PERIOD"), ("*", ".x", "0"), (".*", ".x", "FNM_PERIOD"),
    ("?x", ".x", "FNM_PERIOD"), ("[.]x", ".x", "FNM_PERIOD"), ("a*", "a.x", "FNM_PERIOD"),
    ("*/*", "a/.x", "FNM_PATHNAME|FNM_PERIOD"), ("*/.*", "a/.x", "FNM_PATHNAME|FNM_PERIOD"),
    ("*x", "a/.x", "FNM_PERIOD"), ("*.c", "main.c", "0"), ("*.c", "main.h", "0"),
    ("*.[ch]", "x.h", "0"), ("**", "abc", "0"), ("a**c", "abbbc", "0"),
    ("*b*", "abc", "0"), ("*bc", "abcbc", "0"), ("a*b*c*d", "axbxcxd", "0"),
    ("a*b*c*d", "axbxcx", "0"),
    # UTF-8: a character is a code point.
    ("?", "ä", "0"), ("??", "ä", "0"), ("[ä]", "ä", "0"), ("*ä", "xä", "0"), ("[a-ö]", "ä", "0"),
]

# Names created in the scratch tree; a trailing / makes a directory.
TREE = [
    "a.c", "b.c", "c.h", "README", ".hidden", ".dot.c", "sub/", "sub/x.c", "sub/y.txt",
    "sub/deep/", "sub/deep/z.c", "sub2/", "sub2/x.c", "other/", "other/.secret",
    "sp ace.c", "brack[et].c", "star*.c", "q?.c", "Upper.C",
]

GLOBS = [
    ("*", "0"), ("*.c", "0"), ("*.[ch]", "0"), ("?.c", "0"), ("*/x.c", "0"),
    ("sub*/x.c", "0"), ("*/*.c", "0"), ("*/*/*.c", "0"), ("sub/*", "0"), ("sub/*/", "0"),
    ("*/", "0"), (".*", "0"), ("*.z", "0"), ("*.z", "GLOB_NOCHECK"), ("README", "0"),
    ("missing", "0"), ("missing", "GLOB_NOCHECK"), ("sub", "GLOB_MARK"), ("*", "GLOB_MARK"),
    ("other/*", "0"), ("other/.*", "0"), ("brack\\[et\\].c", "0"), ("brack[[]et].c", "0"),
    ("star\\*.c", "0"), ("star\\*.c", "GLOB_NOESCAPE"), ("q\\?.c", "0"), ("sp*", "0"),
    ("[A-Z]*", "0"), ("sub/deep/*.c", "0"), ("./*.h", "0"), ("sub//x.c", "0"),
    ("nodir/*.c", "0"), ("sub/x.c/*", "0"), ("*/deep", "0"),
]


def harness():
    def cstr(s):
        # Every byte that is not plain ASCII as an octal escape, so the C
        # string holds exactly the case's bytes, UTF-8 included.
        return '"' + "".join(chr(c) if 32 <= c < 127 and c not in (34, 92) else "\\%03o" % c
                             for c in s.encode()) + '"'
    rows = ",\n".join(f"    {{ {cstr(p)}, {cstr(s)}, {f} }}" for p, s, f in FNMATCH)
    grows = ",\n".join(f"    {{ {cstr(p)}, {f} }}" for p, f in GLOBS)
    return r'''
#include <fnmatch.h>
#include <glob.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <locale.h>
struct fc { const char *p, *s; int f; };
static const struct fc FC[] = {
''' + rows + r'''
};
struct gc { const char *p; int f; };
static const struct gc GC[] = {
''' + grows + r'''
};
int main(void) {
    setlocale(LC_ALL, "");  /* glibc counts a UTF-8 sequence as one character only in a UTF-8 locale */
    for (unsigned i = 0; i < sizeof FC / sizeof FC[0]; i++)
        printf("F%u %d\n", i, fnmatch(FC[i].p, FC[i].s, FC[i].f) == 0);
    for (unsigned i = 0; i < sizeof GC / sizeof GC[0]; i++) {
        glob_t g;
        memset(&g, 0, sizeof g);
        int r = glob(GC[i].p, GC[i].f, 0, &g);
        printf("G%u r=%d", i, r);
        for (size_t k = 0; r == 0 && k < g.gl_pathc; k++) printf(" [%s]", g.gl_pathv[k]);
        printf("\n");
        if (r == 0 || (GC[i].f & GLOB_NOCHECK)) globfree(&g);
    }
    /* GLOB_DOOFFS and GLOB_APPEND, together */
    {
        glob_t g;
        memset(&g, 0, sizeof g);
        g.gl_offs = 2;
        int r1 = glob("*.c", GLOB_DOOFFS, 0, &g);
        int r2 = glob("*.h", GLOB_DOOFFS | GLOB_APPEND, 0, &g);
        printf("OFFS r=%d,%d n=%zu null=%d,%d", r1, r2, g.gl_pathc,
               g.gl_pathv[0] == 0, g.gl_pathv[1] == 0);
        for (size_t k = 0; k < g.gl_pathc; k++) printf(" [%s]", g.gl_pathv[g.gl_offs + k]);
        printf(" end=%d\n", g.gl_pathv[g.gl_offs + g.gl_pathc] == 0);
        globfree(&g);
    }
    return 0;
}
'''


def build_and_run(workdir, tree, use_ours):
    src = os.path.join(workdir, "h.c")
    with open(src, "w") as f:
        f.write(harness())
    inc, srcs = [], [src]
    if use_ours:
        # Our headers shadow glibc's, and our objects' strong symbols win
        # over libc's at link time.
        ourinc = os.path.join(workdir, "inc")
        os.makedirs(ourinc, exist_ok=True)
        for h in ("fnmatch.h", "glob.h"):
            shutil.copy(os.path.join(LIBC, "include", h), ourinc)
        inc.append(f"-I{ourinc}")
        srcs += [os.path.join(LIBC, "fnmatch.c"), os.path.join(LIBC, "glob.c")]
    out = os.path.join(workdir, "ours" if use_ours else "glibc")
    r = subprocess.run(["gcc", "-std=gnu11", "-O1", "-Wall", "-Wno-unused", *inc, "-o", out, *srcs],
                       capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"glob_hostcheck: build failed\n{r.stderr}")
    r = subprocess.run([out], capture_output=True, cwd=tree,
                       env={"LC_ALL": "C.UTF-8", "PATH": os.environ.get("PATH", "")})
    if r.returncode != 0:
        sys.exit(f"glob_hostcheck: the {'ours' if use_ours else 'glibc'} run crashed ({r.returncode})")
    return r.stdout.decode("utf-8", "replace").splitlines()


def describe(key):
    kind, idx = key[0], key[1:]
    if kind == "F" and idx.isdigit():
        p, s, f = FNMATCH[int(idx)]
        return f"fnmatch({p!r}, {s!r}, {f})"
    if kind == "G" and idx.isdigit():
        p, f = GLOBS[int(idx)]
        return f"glob({p!r}, {f})"
    return key


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("-v", "--verbose", action="store_true", help="print every case")
    args = ap.parse_args()
    if not shutil.which("gcc"):
        print("glob_hostcheck: SKIP -- no host gcc")
        return 0

    with tempfile.TemporaryDirectory(prefix="globhost.") as wd:
        tree = os.path.join(wd, "tree")
        os.makedirs(tree)
        for name in TREE:
            path = os.path.join(tree, name)
            if name.endswith("/"):
                os.makedirs(path, exist_ok=True)
            else:
                open(path, "w").close()
        ours = build_and_run(wd, tree, True)
        glibc = build_and_run(wd, tree, False)

    if len(ours) != len(glibc):
        sys.exit("glob_hostcheck: the two runs printed different line counts -- the harness is broken")
    unexplained = 0
    for a, b in zip(ours, glibc):
        key = a.split()[0]
        if args.verbose:
            print(f"  {describe(key)}: {a.split(None, 1)[1] if ' ' in a else ''}")
        if a == b:
            continue
        known = describe(key) in KNOWN_DIVERGENCES
        unexplained += not known
        print(f"  {'known ' if known else 'UNKNOWN'}  {describe(key)}\n      ours:  {a}\n      glibc: {b}")
    print(f"glob_hostcheck: {len(ours)} cases")
    if unexplained:
        print(f"glob_hostcheck: FAIL -- {unexplained} unexplained divergence(s) from glibc")
        return 1
    print("glob_hostcheck: PASS -- agrees with glibc")
    return 0


if __name__ == "__main__":
    sys.exit(main())
