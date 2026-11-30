#!/usr/bin/env python3
"""Tab completion's shell syntax (kernel/lib/completion.c), on the HOST.

The engine is compiled with the host gcc against a FAKE filesystem held in
memory, so every case names exactly what is on "disk". With `shell_syntax`
set (ring 3: tosh and dash), it must:

  - read the word under the cursor the way the shell will -- through `\\`,
    '...' and "...", ending at a blank or `;&|()<>`, a word after an
    operator other than a redirection being a command again and a word
    after `<`/`>` a file whatever the command;
  - quote what it inserts in the quoting open at the cursor -- `\\ `
    outside quotes, `'\\''` inside single ones, `\\"` inside double ones --
    and close that quote after the one complete candidate.

Without it (the ring-0 rescue shell, which has no quoting) a space-split
word is completed and nothing is quoted, as before.

`--positive-control` takes away the insert's quoting and, separately, the
operators as word ends; each must go RED.
"""

# completion.c's shell-syntax reading and quoting, against a fake in-memory
# filesystem. Host gcc. Carries a --positive-control that must go red.
RUNNER = {"name": "completion_host", "covers": "Tab completion reads and quotes words as the shell splits them (completion.c)",
          "gate": True, "parallel": True}

import argparse
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402

TOOL = "completion_hostcheck"

DRIVER = r"""
#include <stdio.h>
#include <stdlib.h>
#include "string.h"
#include "completion.h"

/* The fake disk: a directory, then its entries ('/' ends a directory). */
static const char *const FS[][8] = {
    { "/", "My Documents/", "it's.txt", "a&b", "plain.txt", "t/", "bin/", 0 },
    { "/My Documents", "a b.txt", 0 },
    { "/t", "~tilde", 0 },
    { "/bin", "cat", "cd", 0 },
};
#define NFS (int)(sizeof FS / sizeof FS[0])
static const char *g_cwd = "/";

static int find_dir(const char *path) {
    for (int i = 0; i < NFS; i++) if (!k_strcmp(FS[i][0], path)) return i;
    return -1;
}
static int is_dir(const char *path) { return find_dir(path) >= 0; }
static void list_dir(const char *path, void (*cb)(const char *, uint32_t, int)) {
    int d = find_dir(path);
    if (d < 0) return;
    for (int i = 1; FS[d][i]; i++) {
        char name[64];
        k_strlcpy(name, FS[d][i], sizeof name);
        size_t n = k_strlen(name);
        int dir = name[n - 1] == '/';
        if (dir) name[n - 1] = 0;
        cb(name, 0, dir);
    }
}
static int resolve(const char *in, char *out, int cap) {
    if (!in) { k_strlcpy(out, g_cwd, (size_t)cap); return 1; }
    if (in[0] == '/') { k_strlcpy(out, in, (size_t)cap); return 1; }
    k_strlcpy(out, g_cwd, (size_t)cap);
    if (k_strcmp(g_cwd, "/")) k_strlcat(out, "/", (size_t)cap);
    k_strlcat(out, in, (size_t)cap);
    return 1;
}
static int path_count(void) { return 1; }
static const char *path_dir(int i) { (void)i; return "/bin"; }
static enum completion_domain domain(struct completion_collector *c, const char *cmd, int arg) {
    (void)c; (void)arg;
    if (!k_strcmp(cmd, "cd")) return COMPLETION_DIRS;
    if (!k_strcmp(cmd, "echo")) return COMPLETION_NONE;
    return COMPLETION_PATHS;
}
static void *alloc(uint32_t n) { return malloc(n); }

static struct completion_env g_env = {
    .path_count = path_count, .path_dir = path_dir, .is_dir = is_dir,
    .list_dir = list_dir, .resolve = resolve, .arg_domain = domain,
    .alloc = alloc, .release = free,
};

/* stdin: "syntax<TAB>cwd<TAB>line" per case; stdout: "count<TAB>insert<TAB>space". */
int main(void) {
    static char buf[1024];
    static struct completion_result r;
    while (fgets(buf, sizeof buf, stdin)) {
        size_t n = k_strlen(buf);
        if (n && buf[n - 1] == '\n') buf[--n] = 0;
        char *cwd = k_strchr(buf, '\t');
        char *line = cwd ? k_strchr(cwd + 1, '\t') : 0;
        if (!line) return 2;
        *cwd++ = 0;
        *line++ = 0;
        g_env.shell_syntax = buf[0] == '1';
        g_cwd = cwd;
        int count = completion_run_env(&g_env, line, (int)k_strlen(line), &r);
        printf("%d\t%s\t%d\n", count, r.insert, r.add_space);
    }
    completion_result_free(&g_env, &r);
    return 0;
}
"""

# (shell_syntax, cwd, line, count, insert, add_space, what it shows)
CASES = [
    (1, "/", "cat My", 1, r"\ Documents/", 0, "a space is escaped; a folder leaves the word open"),
    (1, "/", r"cat My\ Do", 1, "cuments/", 0, "an escaped space is read through"),
    (1, "/", r"cat My\ Documents/a", 1, r"\ b.txt", 1, "inside the folder too"),
    (1, "/", "cat 'My", 1, " Documents/", 0, "inside '...' nothing is escaped"),
    (1, "/", 'cat "My Documents/a', 1, ' b.txt"', 1, 'a complete "..." word is closed'),
    (1, "/", "cat it", 1, r"\'s.txt", 1, "a quote character is escaped"),
    (1, "/", "cat 'it", 1, "'\\''s.txt'", 1, "a ' inside '...' is '\\'' and the quote is closed"),
    (1, "/", 'cat "it', 1, "'s.txt\"", 1, "a ' inside \"...\" needs nothing"),
    (1, "/", "cat a", 1, r"\&b", 1, "an operator character is escaped"),
    (1, "/", "cat My\\", 1, " Documents/", 0, "a `\\` typed last escapes the first byte already"),
    (1, "/t", "cat ", 1, r"\~tilde", 1, "`~` starting a word is escaped"),
    (1, "/", "ls; ca", 1, "t", 1, "a word after `;` is a command"),
    (1, "/", "ls|ca", 1, "t", 1, "after `|` with no blank too"),
    (1, "/", "(ca", 1, "t", 1, "after `(`"),
    (1, "/", "ls && cd M", 1, r"y\ Documents/", 0, "`cd` after `&&` still offers folders"),
    (1, "/", "echo hi > pl", 1, "ain.txt", 1, "after `>` a file, though echo offers nothing"),
    (1, "/", "echo pl", 0, "", 0, "echo offers nothing (the control for the line above)"),
    (1, "/", "echo hi 2>&1 pl", 0, "", 0, "`2>&1` is a redirection, not `&`: still echo's argument"),
    (1, "/", "echo hi >&2; ca", 1, "t", 1, "...and `;` after it starts a command"),
    (0, "/", "cat My", 1, " Documents/", 0, "rescue shell: nothing quoted, as before"),
    (0, "/", "cat 'My", 0, "", 0, "rescue shell: a quote is part of the word"),
]

CONTROLS = [
    ("the insert is not quoted",
     "    if (ok && env->shell_syntax) quote_insert(env, out, &w);",
     "    if (0) quote_insert(env, out, &w);"),
    ("operators do not end a word",
     "        } else if (is_blank(c) || is_op(c)) {",
     "        } else if (is_blank(c)) {"),
]


def build(tmp, control=None):
    hostcheck.stage(tmp, "kernel/include/api/string.h")
    hostcheck.stage(tmp, "kernel/include/api/completion.h")
    lib = hostcheck.stage(tmp, "kernel/lib/string.c", tool=TOOL)
    edits = [(control[1], control[2])] if control else []
    src = hostcheck.stage(tmp, "kernel/lib/completion.c", edits=edits, apply=bool(edits), tool=TOOL)
    drv = hostcheck.write(tmp, "driver.c", DRIVER)
    return hostcheck.compile(tmp, "completion_check", [drv, src, lib], tool=TOOL)


def run(exe, quiet):
    text = "".join(f"{s}\t{cwd}\t{line}\n" for s, cwd, line, *_ in CASES)
    out = subprocess.run([exe], input=text.encode(), capture_output=True, check=True).stdout.decode()
    rows = out.split("\n")
    bad = 0
    for (s, cwd, line, count, ins, space, what), row in zip(CASES, rows):
        got = row.split("\t")
        want = [str(count), ins, str(space)]
        ok = got == want
        bad += not ok
        if not quiet:
            print(f"  {'ok  ' if ok else 'FAIL'} {what}: {line!r}"
                  + ("" if ok else f" -- got {got}, want {want}"))
    if len(rows) < len(CASES):
        bad += 1
    return bad


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--positive-control", action="store_true", help="break two rules; each must go RED")
    args = ap.parse_args()
    if args.positive_control:
        red = []
        for control in CONTROLS:
            with tempfile.TemporaryDirectory() as tmp:
                bad = run(build(tmp, control), True)
            print(f"  {'RED  ' if bad else 'green'} {control[0]}: {bad} case(s) failing")
            red.append(bad > 0)
        ok = all(red)
        print(f"{TOOL}: positive control {'RED as it must be' if ok else 'FAILED to go red'}")
        return 0 if ok else 1
    with tempfile.TemporaryDirectory() as tmp:
        bad = run(build(tmp), False)
    print(f"{TOOL}: {'PASS' if not bad else f'FAIL ({bad})'}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
