#!/usr/bin/env python3
"""Refuse a string call that can write past its destination: strcpy() and kin, and `n += snprintf()`.

strcpy(), strcat(), sprintf(), vsprintf(), stpcpy() and gets() write until
the SOURCE ends, and so does scanf()'s `%s` or `%[` with no width. When the
source is longer than the destination they overwrite whatever follows it.
A call that is safe today, because something above it checked the length, is
one edit away from not being.

`n += snprintf(buf + n, cap - n, ...)` is the same write one step later.
snprintf() returns the length it WANTED: a piece cut off puts `n` past
`cap`, `cap - n` wraps to a huge size, and the next piece lands outside.
/bin/httpd sent a client memory past its page that way, for a folder of long
names (2026-12-24).

THE RULE, in kernel/ and userland/ outside third_party/: name the
DESTINATION's size.

    strcpy(d, s)          strlcpy(d, s, sizeof d)       (k_strlcpy in the kernel)
    strcat(d, s)          strlcat(d, s, sizeof d)       (k_strlcat)
    sprintf(d, ...)       snprintf(d, sizeof d, ...)    (k_snprintf), or asprintf()
    sscanf(s, "%s", d)    sscanf(s, "%15s", d)          (one less than sizeof d)
    n += snprintf(d + n, ...)    k_append(&t, ...)      (kappend.h; base/uappend.h's grows)

`sizeof d` is the pointer's size when `d` is a parameter or came from
malloc(): pass the capacity along. A copy of a whole string is strdup().

libc still DEFINES the C ones, for ported programs; a definition or a
prototype is not a call. `int w = snprintf(d + n, cap - n, ...)` followed by
a test of `w` is not refused. strncpy()/strncat() are not refused: they have a
bound, whatever else is wrong with them.

THE WAIVER, on the line or in the comment line above it:
`unbounded-ok: <why>`. A test of the function itself is the usual reason.

It reads the source with comments and strings blanked. A call made through
a pointer or built by a macro's token pasting is not seen.

  python3 tools/checks/check_unbounded_copy.py
  python3 tools/checks/check_unbounded_copy.py --list               # the waived calls
  python3 tools/checks/check_unbounded_copy.py --positive-control   # each refused shape, and each allowed one
Exit status 1 on any unwaived call.
"""
import argparse
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from check_font_state import strip  # noqa: E402

ROOT = toolpath.REPO
TREES = ("kernel", "userland")
SKIP_DIRS = {"third_party"}
EXTS = (".c", ".h", ".cpp", ".hpp", ".cc", ".inc")
WAIVER = "unbounded-ok:"
INSTEAD = {
    "strcpy": "strlcpy(dst, src, size of dst)", "stpcpy": "strlcpy(dst, src, size of dst)",
    "strcat": "strlcat(dst, src, size of dst)", "sprintf": "snprintf(dst, size of dst, ...)",
    "vsprintf": "vsnprintf(dst, size of dst, ...)", "gets": "fgets(dst, size of dst, stdin)",
}
# Not a member's name (`ops->gets(`), and k_strcpy() counts: it was deleted on purpose.
CALL_RE = re.compile(r"(?<![\w.>])(?:k_|__builtin_)?(%s)\s*\(" % "|".join(INSTEAD))
SUM_RE = re.compile(r"\+=\s*(?:\(\s*[a-z_][\w ]*\)\s*)?(?:k_|__builtin_)?v?snprintf\s*\(")
SCANF_RE = re.compile(r"(?<![\w.>])(v?[fs]?scanf)\s*\(")
DECL_RE = re.compile(r"^\s*(?:(?:extern|static|inline)\s+)*(?:int|char)\s*\**\s*$")
STRING_RE = re.compile(r'"(?:[^"\\\n]|\\.)*"')
BARE_RE = re.compile(r"%(?:hh|h|ll|l)?[s\[]")


def span_end(code, i):
    """The index past the `)` that closes the `(` just before `i`."""
    depth = 1
    while i < len(code) and depth:
        depth += (code[i] == "(") - (code[i] == ")")
        i += 1
    return i


def find(raw):
    """(line number, what is wrong, waived) for each unbounded call in `raw`."""
    code, lines, out = strip(raw), raw.split("\n"), []

    def add(pos, what):
        n = code.count("\n", 0, pos)
        above = lines[n - 1].strip() if n else ""
        waived = WAIVER in lines[n] or (above.startswith(("//", "/*", "*")) and WAIVER in above)
        out.append((n + 1, what, waived))

    for m in CALL_RE.finditer(code):
        if not DECL_RE.match(code[code.rfind("\n", 0, m.start()) + 1:m.start()]):
            add(m.start(), f"{m.group(1)}() does not know its destination's size: {INSTEAD[m.group(1)]}")
    for m in SUM_RE.finditer(code):
        add(m.start(), "`+= snprintf()` adds the length it WANTED, past the buffer once a piece is cut: "
                       "k_append() (kappend.h, or base/uappend.h for a text that grows)")
    for m in SCANF_RE.finditer(code):
        fmt = "".join(s[1:-1] for s in STRING_RE.findall(raw[m.start():span_end(code, m.end())]))
        if BARE_RE.search(fmt.replace("%%", "")):
            add(m.start(), f"{m.group(1)}() with a %s or %[ that has no width: \"%15s\" for a char[16]")
    return sorted(out)


def scan():
    bad, waived, files = [], [], 0
    for tree in TREES:
        for top, dirs, names in os.walk(os.path.join(ROOT, tree)):
            dirs[:] = [d for d in dirs if d not in SKIP_DIRS]
            for name in sorted(names):
                if not name.endswith(EXTS):
                    continue
                path = os.path.join(top, name)
                with open(path, encoding="utf-8", errors="replace") as fh:
                    raw = fh.read()
                files += 1
                if not CALL_RE.search(raw) and "scanf" not in raw and not SUM_RE.search(raw):
                    continue
                for line, what, ok in find(raw):
                    (waived if ok else bad).append(f"{os.path.relpath(path, ROOT)}:{line}: {what}")
    return bad, waived, files


REFUSED = [
    "strcpy(d, s);", "if (x) strcat(d, s);", "p += sprintf(p, \"%d\", 1);", "    int n = vsprintf(d, f, ap);",
    "k_strcpy(d, s);", "strcpy (d, s);", "gets(d);", "sscanf(s, \"%s\", d);", "sscanf(s, \"%d %[^;]\", &n, d);",
    "fscanf(f, \"%d\"\n    \" %ls\", &n, d);", "// strcpy-ish\nstrcpy(d, s);",
    "strcpy(a, b);   // unbounded-ok: this one\nstrcpy(d, s);",
    "n += snprintf(b + n, sizeof b - n, \"%d\", 1);", "*len += (size_t)snprintf(*o + *len, c, \"x\");",
    "at +=\n    (unsigned long)k_snprintf(at, end - at, \"x\");", "n += vsnprintf(b + n, c - n, f, ap);",
    "#define ADD(...) n += (size_t)snprintf(b + n, cap - n, __VA_ARGS__)",
]
ALLOWED = [
    "strlcpy(d, s, sizeof d);", "snprintf(d, sizeof d, \"%s\", s);", "// strcpy(d, s);", "puts(\"strcpy(d, s)\");",
    "char *strcpy(char *dst, const char *src);", "int sprintf(char *out, const char *fmt, ...) {",
    "sscanf(s, \"%15s %*s %3[ab] %%s %2c\", d, e, f);", "src->gets(d);", "my_strcpy(d, s);",
    "int w = snprintf(b + n, cap - n, \"x\");\nif (w < 0 || (size_t)w >= cap - n) return 0;\nn += (size_t)w;",
    "k_append(&t, \"%s\", s);", "// n += snprintf(b + n, c - n, f);",
    "// unbounded-ok: the test's subject\nstrcpy(d, s);", "strcpy(d, s);   // unbounded-ok: the test's subject",
]


def positive_control():
    wrong = [f"NOT refused: {t!r}" for t in REFUSED if not any(not ok for _, _, ok in find(t))]
    wrong += [f"refused: {t!r}" for t in ALLOWED if any(not ok for _, _, ok in find(t))]
    if wrong:
        print("check_unbounded_copy: POSITIVE CONTROL FAILED\n  " + "\n  ".join(wrong))
        return 1
    print(f"check_unbounded_copy: positive control ok -- {len(REFUSED)} unbounded shapes refused, "
          f"{len(ALLOWED)} others left alone")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--list", action="store_true", help="print the waived calls")
    ap.add_argument("--positive-control", action="store_true",
                    help="check that each unbounded shape is refused and each bounded one is not")
    a = ap.parse_args()
    if a.positive_control:
        return positive_control()
    bad, waived, files = scan()
    if a.list:
        print("\n".join(waived))
    if bad:
        print(f"check_unbounded_copy: {len(bad)} call(s) can write past their destination "
              f"(waive with `{WAIVER} <why>`)\n")
        print("\n".join("  " + b for b in bad))
        return 1
    print(f"check_unbounded_copy: ok -- none in {files} files, {len(waived)} waived")
    return 0


if __name__ == "__main__":
    sys.exit(main())
