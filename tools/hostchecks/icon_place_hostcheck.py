#!/usr/bin/env python3
"""Check userland/libs/base/icon_place.c -- where each icon of a
hand-arranged desktop goes -- with the host gcc, against a model of the
rules written here in Python: seeded random desktops and drags, every cell
compared after every step.

What it asserts:

  - a saved cell is kept; the others take the first free ones, down each
    column, in the order given, and one in nobody's order stays off;
  - a cell this screen does not have is SHOWN in the nearest free one, its
    saved cell kept;
  - a drop goes to the nearest free cell inside the screen, and says there is
    a cell to save when it moved -- or was dragged back where it is shown
    while its saved cell is elsewhere, but not when it was only pressed;
  - a set dropped together keeps its formation, none in another's way;
  - no two items share a cell while the screen has room for them all;
  - "col,row" reads back as written, and damage is refused.

    python3 tools/hostchecks/icon_place_hostcheck.py
    python3 tools/hostchecks/icon_place_hostcheck.py --positive-control [home|set|clamp]   # must FAIL

Needs only gcc and the standard library.
"""

# The desktop's placement rules against a model of them. Host-only, gcc alone.
RUNNER = {
    "name": "icon_place_host",
    "covers": "the desktop icons' cells: saved, free, pulled onto a smaller screen, dropped alone and as a set",
    "parallel": True,
}

import argparse
import os
import random
import subprocess
import sys
import tempfile
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402

# One op per line; every op but F and C answers with each item's cell and home.
#   B n cols rows | P i col row | R count items... | D i col row moved
#   S dcol drow count items... | F col row | C text
DRIVER = r"""
#include "base/icon_place.h"
#include <stdio.h>
#include <stdlib.h>
static struct icon_place p;
static int list[4096];
static int items(void) {
    int n = 0;
    if (scanf("%d", &n) != 1 || n > 4096) exit(2);
    for (int k = 0; k < n; k++) if (scanf("%d", &list[k]) != 1) exit(2);
    return n;
}
int main(void) {
    char op, text[64];
    int a, b, c, d, r;
    while (scanf(" %c", &op) == 1) {
        r = 0;
        if (op == 'B') { if (scanf("%d %d %d", &a, &b, &c) != 3) return 2; r = icon_place_begin(&p, a, b, c); }
        else if (op == 'P') { if (scanf("%d %d %d", &a, &b, &c) != 3) return 2; icon_place_put(&p, a, b, c); }
        else if (op == 'R') { a = items(); icon_place_rest(&p, list, a); }
        else if (op == 'D') { if (scanf("%d %d %d %d", &a, &b, &c, &d) != 4) return 2; r = icon_place_drop(&p, a, b, c, d); }
        else if (op == 'S') { if (scanf("%d %d", &a, &b) != 2) return 2; c = items(); icon_place_drop_set(&p, list, c, a, b); }
        else if (op == 'F') {
            struct icon_cell x;
            if (scanf("%d %d", &x.col, &x.row) != 2) return 2;
            icon_cell_format(text, sizeof text, x);
            printf("%s\n", text);
            continue;
        } else if (op == 'C') {
            struct icon_cell x = { -7, -7 };
            if (scanf(" [%63[^]]]", text) != 1) return 2;
            r = icon_cell_parse(text, &x);
            printf("%d %d %d\n", r, x.col, x.row);
            continue;
        }
        printf("%d", r);
        for (int i = 0; i < p.n; i++) printf(" %d %d %d %d", p.at[i].col, p.at[i].row, p.home[i].col, p.home[i].row);
        printf("\n");
    }
    icon_place_free(&p);
    return 0;
}
"""

CONTROLS = {
    "home": [("&& !(moved && p->home[i].col >= 0)", "&& moved >= 0")],
    "set": [("p->at[i] = lifted(p->at[i]);\n        p->home[i] = OFF;", "p->home[i] = p->at[i]; p->at[i] = lifted(p->at[i]);")],
    "clamp": [("clamp(row, p->rows), i);\n    if", "row, i);\n    if")],
}
OFF = (-1, -1)


def build(tmp, poison=None):
    src = hostcheck.stage(tmp, "userland/libs/base/icon_place.c", apply=bool(poison),
                          tool="icon_place_hostcheck", edits=CONTROLS.get(poison, []))
    drv = hostcheck.write(tmp, "driver.c", DRIVER)
    # knum's header alone: the directory it is in has a string.h of the kernel's.
    hostcheck.stage(tmp, "kernel/include/api/knum.h")
    knum = hostcheck.stage(tmp, "kernel/lib/knum.c")
    return hostcheck.compile(tmp, "icon_place_host", [src, drv, knum],
                             includes=[tmp, os.path.join(toolpath.REPO, "userland/libs")],
                             tool="icon_place_hostcheck")


class Model:
    """The rules, said another way: cells as a list, a search over distances."""

    def __init__(self, n, cols, rows):
        self.cols, self.rows = cols, rows
        self.at, self.home = [OFF] * n, [OFF] * n

    def taken(self, but):
        return {c for i, c in enumerate(self.at) if i != but}

    def nearest(self, col, row, but):
        busy = self.taken(but)
        free = [(max(abs(c - col), abs(r - row)), r, c) for r in range(self.rows) for c in range(self.cols)
                if (c, r) not in busy]
        if not free:
            return col, row
        _, r, c = min(free)
        return c, r

    def inside(self, col, row):
        return min(max(col, 0), self.cols - 1), min(max(row, 0), self.rows - 1)

    def rest(self, order):
        for i in order:
            if self.at[i] == OFF:
                busy, k = self.taken(i), 0
                while (k // self.rows, k % self.rows) in busy:
                    k += 1
                self.at[i] = (k // self.rows, k % self.rows)
        for i, (c, r) in enumerate(self.at):
            if (c, r) != OFF and (c >= self.cols or r >= self.rows):
                self.at[i] = self.nearest(*self.inside(c, r), i)
                self.home[i] = (c, r)

    def drop(self, i, col, row, moved):
        to = self.nearest(*self.inside(col, row), i)
        if to == self.at[i] and not (moved and self.home[i] != OFF):
            return 0
        self.at[i], self.home[i] = to, OFF
        return 1

    def drop_set(self, items, dcol, drow):
        was = {i: self.at[i] for i in items if self.at[i] != OFF}
        for i in was:
            self.at[i] = self.home[i] = OFF
        for i, (c, r) in was.items():
            self.at[i] = self.nearest(*self.inside(c + dcol, r + drow), i)

    def line(self, r):
        return " ".join([str(r)] + [f"{a[0]} {a[1]} {h[0]} {h[1]}" for a, h in zip(self.at, self.home)])


def scenario(rng):
    """(ops, expected lines, a model after each step)"""
    cols, rows = rng.randint(1, 12), rng.randint(1, 8)
    n = rng.randint(0, min(40, cols * rows + 4))
    m, ops, want = Model(n, cols, rows), [f"B {n} {cols} {rows}"], []
    want.append((m.line(1), False))
    # Saved cells are each their own, as a desktop's are, some off this screen.
    cells = [(c, r) for c in range(cols + 3) for r in range(rows + 3)]
    rng.shuffle(cells)
    for i in range(n):
        if rng.random() < 0.6:
            m.at[i] = cells.pop()
            ops.append(f"P {i} {m.at[i][0]} {m.at[i][1]}")
            want.append((m.line(0), False))
    order = [i for i in range(n) if rng.random() < 0.95]
    rng.shuffle(order)
    m.rest(order)
    ops.append(" ".join(map(str, ["R", len(order)] + order)))
    want.append((m.line(0), True))
    shown = [i for i in range(n) if m.at[i] != OFF]
    for _ in range(12 if shown else 0):
        if rng.random() < 0.6:
            i, moved = rng.choice(shown), rng.randint(0, 1)
            col, row = m.at[i] if rng.random() < 0.3 else (rng.randint(-2, cols + 2), rng.randint(-2, rows + 2))
            r = m.drop(i, col, row, moved)
            ops.append(f"D {i} {col} {row} {moved}")
        else:
            some = rng.sample(shown, rng.randint(1, len(shown)))
            dc, dr, r = rng.randint(-3, 3), rng.randint(-3, 3), 0
            m.drop_set(some, dc, dr)
            ops.append(" ".join(map(str, ["S", dc, dr, len(some)] + some)))
        want.append((m.line(r), True))
    return ops, want, cols * rows


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--positive-control", nargs="?", const="home", choices=sorted(CONTROLS),
                    help="break the source this way first: must FAIL")
    args = ap.parse_args()
    fails = []
    with tempfile.TemporaryDirectory(prefix="icon_place_") as tmp:
        exe = build(tmp, args.positive_control)
        steps = 0
        for seed in range(400):
            ops, want, room = scenario(random.Random(seed))
            out = subprocess.run([exe], input="\n".join(ops) + "\n", capture_output=True, text=True,
                                 check=True).stdout.splitlines()
            if len(out) != len(want):
                fails.append(f"seed {seed}: {len(out)} answers to {len(want)} steps")
                continue
            for op, got, (exp, placed) in zip(ops, out, want):
                steps += 1
                if got != exp:
                    fails.append(f"seed {seed}: after `{op}`\n    got  {got}\n    want {exp}")
                    break
                v = list(map(int, got.split()))[1:]
                at = [tuple(v[k:k + 2]) for k in range(0, len(v), 4) if v[k] >= 0]
                if placed and len(at) <= room and len(set(at)) != len(at):
                    fails.append(f"seed {seed}: after `{op}` two items share a cell: {got}")
                    break
        text = [("3,4", "1 3 4"), ("0,0", "1 0 0"), ("3,4x", "0 -7 -7"), (",4", "0 -7 -7"), ("3,", "0 -7 -7"),
                ("34", "0 -7 -7"), ("-1,2", "0 -7 -7"), ("99999999999,1", "0 -7 -7"), ("10000,1", "0 -7 -7")]
        out = subprocess.run([exe], input="".join(f"C [{t}]\n" for t, _ in text) + "F 12 7\n",
                             capture_output=True, text=True, check=True).stdout.splitlines()
        for (t, exp), got in zip(text, out):
            if got != exp:
                fails.append(f"{t!r} read as {got}, not {exp}")
        # Nothing placed (as with no memory for it): a drop is nobody's.
        empty = subprocess.run([exe], input="B 0 3 3\nD 0 1 1 1\nS 1 1 2 0 1\n", capture_output=True, text=True)
        if empty.returncode or empty.stdout.split() != ["1", "0", "0"]:
            fails.append(f"a drop with nothing placed: exit {empty.returncode}, {empty.stdout!r}")
        if out[-1] != "12,7":
            fails.append(f"12,7 written as {out[-1]!r}")
    for f in fails[:8]:
        print("FAIL " + f)
    print(f"icon_place_hostcheck: {'FAILED, ' + str(len(fails)) if fails else 'OK, 400 desktops, ' + str(steps) + ' steps'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
