#!/usr/bin/env python3
"""Keys and clicks reach the windows in the order they happened (toywm's wm_rawin.c), on the HOST.

WHY. The compositor's frame takes every queued key but ONE button edge, so when a slow frame drained a click
and the typing around it together, the keys overtook the click: a word typed after clicking a field went to
the field the click was leaving. It needs a frame slower than a person, which a test in a guest cannot order
up; here the frames are the test's own.

HOW. The real wm_rawin.c, its kernel calls answered from a script, under wm.c's frame: pump, the pointer's
edge, then the keys while wm_rawin_has_key(). THE CHECKS, on named cases and 20,000 random streams cut into
random frames:
  - keys and button edges come out in exactly the order they went in, none lost;
  - each edge shows the position it happened at;
  - while an edge waits, the pointer shows no position newer than it;
  - the queues empty: a key and an edge never wait for each other.

POSITIVE CONTROL (--positive-control): each edit below, in a COPY of the source, must go red.

  python3 tools/hostchecks/wm_rawin_hostcheck.py [--positive-control]
"""

RUNNER = {"covers": "the compositor hands on keys and clicks in the order they happened", "parallel": True}

import argparse
import os
import subprocess
import sys
import tempfile
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402

TOOL = "wm_rawin_hostcheck"
SRC = "userland/apps/system/toywm/wm_rawin.c"
CONTROLS = [
    ("keys overtake a waiting edge", "    if (!key_is_next()) {", "    if (g_key_tail == g_key_head) {"),
    ("an edge overtakes older keys", "    if (btn_is_next()) {", "    if (g_btn_tail != g_btn_head) {"),
    ("the pointer runs ahead of a waiting edge", "    } else if (g_btn_tail != g_btn_head) {", "    } else if (0) {"),
]

INTERNAL_H = """
#include <stdint.h>
#include "win_proto.h"
void wm_client_route_phys_key(int key, int down, unsigned mods);
void wm_client_handle_event(const struct win_event *ev);
"""
PTRLOCK_H = "void wm_ptrlock_motion(int dx, int dy);\n"
SYS_H = """
#include "win_proto.h"
int sys_poll_event(struct win_event *out);
int sys_win_request(struct win_request_msg *req);
"""

DRIVER = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wm_internal.h"
#include "wm_rawin.h"

#define MAXEV 400
struct in { int kind, v, x, y; };   // 'k' key v, 'b' mask v at x,y, 'm' motion to x,y
static struct in ev[MAXEV];
static int nev, fed, limit;

int sys_poll_event(struct win_event *out) {
    if (fed >= limit) return 0;
    const struct in *e = &ev[fed++];
    memset(out, 0, sizeof *out);
    if (e->kind == 'k') { out->type = WIN_EV_RAW_KEY; out->a = e->v; }
    else { out->type = WIN_EV_RAW_MOUSE; out->a = e->x; out->b = e->y; out->mods = e->v; }
    return 1;
}
int sys_win_request(struct win_request_msg *q) { (void)q; return -1; }
void wm_client_route_phys_key(int k, int d, unsigned m) { (void)k; (void)d; (void)m; }
void wm_client_handle_event(const struct win_event *e) { (void)e; }
void wm_ptrlock_motion(int x, int y) { (void)x; (void)y; }

static const char *why;
static int at;                 // the next event expected out
static uint8_t shown;          // the buttons last shown

static int next_discrete(int i) {
    while (i < nev && ev[i].kind == 'm') i++;
    return i;
}

// One of wm.c's frames.
static int frame(int keys_max) {
    int x, y;
    uint8_t b;
    wm_rawin_pump();
    wm_rawin_mouse(&x, &y, &b);
    if (b != shown) {
        int i = next_discrete(at);
        if (i >= nev || ev[i].kind != 'b' || ev[i].v != b) { why = "a button edge out of order"; return 0; }
        if (ev[i].x != x || ev[i].y != y) { why = "an edge away from where it happened"; return 0; }
        shown = b;
        at = i + 1;
    } else {
        // x is the event's own number: nothing past the next edge still to come may show.
        int i = at;
        while (i < fed && ev[i].kind != 'b') i++;
        if (i < fed && x > ev[i].x) { why = "the pointer ran ahead of a waiting edge"; return 0; }
    }
    for (int n = 0; n < keys_max; n++) {
        int k = wm_rawin_take_key(0, 0);
        if (k == -1) break;
        int i = next_discrete(at);
        if (i >= nev || ev[i].kind != 'k' || ev[i].v != k) { why = "a key out of order"; return 0; }
        at = i + 1;
        if (!wm_rawin_has_key()) break;
    }
    return 1;
}

static int run(int seed) {          // each frame drains up to a random count of what is left
    wm_rawin_init(100000, 100000);  // the pointer starts at 50000: x is numbered from there
    at = fed = limit = 0;
    shown = 0;
    srand((unsigned)seed);
    int idle = 0;
    while (idle < 200) {
        // Never more waiting than the queues hold: what has gone in and not come out.
        int waiting = 0;
        for (int i = at; i < fed; i++) waiting += ev[i].kind != 'm';
        limit = waiting > 24 ? fed : fed + rand() % 32;
        if (limit > nev) limit = nev;
        if (!frame(1 + rand() % 8)) return 0;
        idle = fed == nev && !wm_rawin_pending() ? 200 : fed == nev ? idle + 1 : 0;
    }
    if (next_discrete(at) != nev || wm_rawin_pending()) { why = "input that never came out"; return 0; }
    return 1;
}

static void add(int kind, int v) {
    ev[nev] = (struct in){ kind, v, 50001 + nev, 7 };
    nev++;
}

static int bad;
static void check(const char *name, int ok) {
    printf("  %s  %s%s%s\n", ok ? "PASS" : "FAIL", name, ok ? "" : "   ", ok ? "" : why);
    bad += !ok;
}

static int one(const char *s) {     // P press, R release, m motion, a letter a key -- all in one frame
    nev = 0;
    int b = 0;
    for (; *s; s++) {
        if (*s == 'P') add('b', b = 1);
        else if (*s == 'R') add('b', b = 0);
        else if (*s == 'm') add('m', b);
        else add('k', *s);
    }
    wm_rawin_init(100000, 100000);
    at = fed = shown = 0;
    limit = nev;
    for (int i = 0; i < 50; i++) if (!frame(32)) return 0;
    if (next_discrete(at) != nev || wm_rawin_pending()) { why = "input that never came out"; return 0; }
    return 1;
}

int main(void) {
    check("a click, then a word: the word after the release", one("mPRabcdefgh"));
    check("a word, then a click: the word before the press", one("abcdefghmPR"));
    check("a word, a click and a word", one("abcmPRmxyz"));
    check("a key pressed in the middle of a drag", one("PmmxmmR"));
    check("a double click, then a key", one("PRPRa"));
    int ok = 1, seed;
    for (seed = 1; ok && seed <= 20000; seed++) {
        srand((unsigned)seed * 7919u);
        nev = 0;
        int b = 0, n = 20 + rand() % 200;
        while (nev < n) {
            int r = rand() % 10;
            if (r < 4) add('k', 'a' + rand() % 26);
            else if (r < 7) add('b', b ^= 1 << rand() % 3);
            else add('m', b);
        }
        ok = run(seed);
    }
    check("20000 random streams in random frames", ok);
    return bad != 0;
}
"""


def run(edits=()):
    with tempfile.TemporaryDirectory(prefix="rawin.") as tmp:
        hostcheck.write(tmp, "wm_internal.h", INTERNAL_H)
        hostcheck.write(tmp, "wm_ptrlock.h", PTRLOCK_H)
        hostcheck.write(tmp, "rt/sys.h", SYS_H)
        hostcheck.stage(tmp, "userland/apps/system/toywm/wm_rawin.h")
        src = hostcheck.stage(tmp, SRC, edits=edits, apply=bool(edits), tool=TOOL)
        drv = hostcheck.write(tmp, "driver.c", DRIVER)
        # api/ last: its string.h would hide the host's.
        exe = hostcheck.compile(tmp, "rawin", [drv, src], tool=TOOL, includes=[tmp, "kernel/include/abi"],
                                flags=[*hostcheck.STRICT, "-Wno-unused-function", "-idirafter", "kernel/include/api"])
        r = subprocess.run([exe], capture_output=True, text=True, timeout=120)
        return r.returncode, r.stdout


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    ap.add_argument("--positive-control", action="store_true")
    args = ap.parse_args()
    os.chdir(toolpath.REPO)
    if args.positive_control:
        green = 0
        for name, before, after in CONTROLS:
            rc, out = run([(before, after)])
            first = next((ln.strip() for ln in out.splitlines() if "FAIL" in ln), "nothing went red")
            print(f"  {'RED  ' if rc else 'GREEN'}  {name}: {first}")
            green += rc == 0
        print(f"{TOOL}: positive control {'FAILED to go red' if green else 'RED as it must be'}")
        return 1 if green else 0
    stale = hostcheck.stale_controls([(n, SRC, b) for n, b, _ in CONTROLS])
    for ln in stale:
        print(f"  FAIL  {ln}")
    rc, out = run()
    print(out, end="")
    print(f"{TOOL}: {'FAIL' if rc or stale else 'PASS'}")
    return 1 if rc or stale else 0


if __name__ == "__main__":
    sys.exit(main())
