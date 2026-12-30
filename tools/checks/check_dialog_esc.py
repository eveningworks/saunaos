#!/usr/bin/env python3
"""Refuses a dialog window that Esc does not cancel.

    python3 tools/checks/check_dialog_esc.py
    python3 tools/checks/check_dialog_esc.py --list
    python3 tools/checks/check_dialog_esc.py --positive-control

docs/gui-guidelines.md: Esc cancels a dialog. The toolkit does it for a window that names its
`uapp_window_desc.cancel_button` (ui/uapp.h). A dialog is a `struct uapp_window_desc` initialiser in
userland/ with UAPP_WIN_MODAL or a `.default_button`; it must name a cancel button, or have an `.on_key` in
the same file that tests for Esc itself. Waive with `esc-ok: <what Esc does there>` inside the initialiser.

It checks that an answer EXISTS. That Esc really closes the window is dialog_buttons_test.py's.
"""
import argparse
import os
import re
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../.."))
SKIP_DIRS = {"third_party", "build", "tests"}
DESC_RE = re.compile(r"struct\s+uapp_window_desc\s*(?:\w+\s*=\s*|\)\s*)\{")
ESC_RE = re.compile(r"\b0x1[bB]\b|\bkey\s*==\s*27\b|\bcase\s+27\b|'\\x1[bB]'|\bKEY_ESC\b")
CONTROL = "userland/apps/system/settings/set_users.c"


def blank_comments(raw):
    """The text with comments and strings blanked, every offset and line kept."""
    return re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"', lambda m: re.sub(r"[^\n]", " ", m.group()), raw, flags=re.S)


def block(code, at):
    """The end of the {...} whose `{` is just before `at`."""
    depth = 1
    while at < len(code) and depth:
        depth += (code[at] == "{") - (code[at] == "}")
        at += 1
    return at


def tests_esc(code, name):
    m = re.search(r"\b%s\s*\([^;{)]*\)\s*\{" % re.escape(name), code)
    return bool(m and ESC_RE.search(code[m.end():block(code, m.end())]))


def dialogs(rel, raw):
    """(where, how Esc is answered or None) for each dialog in one file."""
    code = blank_comments(raw)
    for m in DESC_RE.finditer(code):
        end = block(code, m.end())
        body = code[m.end():end]
        if "UAPP_WIN_MODAL" not in body and not re.search(r"\.default_button\b", body):
            continue
        key = re.search(r"\.on_key\s*=\s*(\w+)", body)
        how = ("cancel_button" if re.search(r"\.cancel_button\b", body)
               else f"{key.group(1)}()" if key and tests_esc(code, key.group(1))
               else "waived" if "esc-ok:" in raw[m.end():end] else None)
        yield f"{rel}:{code.count(chr(10), 0, m.start()) + 1}", how


def scan():
    found = []
    for top, dirs, files in os.walk(os.path.join(ROOT, "userland")):
        dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS)
        for f in sorted(files):
            if f.endswith((".c", ".cpp", ".h")):
                path = os.path.join(top, f)
                with open(path, encoding="utf-8", errors="replace") as fh:
                    raw = fh.read()
                if "uapp_window_desc" in raw:
                    found += dialogs(os.path.relpath(path, ROOT), raw)
    return found


def positive_control():
    """Take the cancel buttons out of Settings' account dialogs: each must be refused."""
    with open(os.path.join(ROOT, CONTROL), encoding="utf-8") as fh:
        raw = fh.read()
    broken, n = re.subn(r" ?\.cancel_button = &\w+,", "", raw)
    red = [w for w, how in dialogs(CONTROL, broken) if not how]
    if not n or len(red) != n:
        sys.exit(f"check_dialog_esc: POSITIVE CONTROL FAILED -- {n} cancel buttons removed, {len(red)} dialogs refused")
    print(f"check_dialog_esc: positive control ok -- {n} cancel buttons removed, {len(red)} dialogs refused")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--list", action="store_true", help="how each dialog answers Esc")
    ap.add_argument("--positive-control", action="store_true",
                    help="remove the cancel buttons from set_users.c and check that it is refused")
    a = ap.parse_args()
    if a.positive_control:
        return positive_control()
    found = scan()
    if a.list:
        for where, how in found:
            print(f"{where}: {how}")
    bad = [w for w, how in found if not how]
    for w in bad:
        print(f"  {w}: a dialog Esc does not cancel -- name its Cancel (or Close) in `.cancel_button`, "
              "or say in an `esc-ok:` comment what Esc does there")
    if bad or not found:
        print(f"check_dialog_esc: {len(bad)} of {len(found)} dialogs have no answer to Esc")
        return 1
    print(f"check_dialog_esc: ok -- {len(found)} dialogs, each answers Esc")
    return 0


if __name__ == "__main__":
    sys.exit(main())
