#!/usr/bin/env python3
"""Call budgets: how many file, settings and IPC calls the idle desktop
and a starting app make, counted by the monitor ring and held to a number.

WHAT IS UNDER TEST
------------------
A loop that polls a file every frame, a cache that stopped caching, a
setting read per draw: none of them is wrong in a way a screenshot shows,
and each was found by hand so far (the io watch's first tour: 880 of 1,239
of the desktop's calls were one config freshness check). The monitor ring
(`pmon --summary`, tools/lib/pmon_capture.py) counts every call by process
and operation; this holds two moments to a budget:

- THE IDLE DESKTOP, 5 s with nothing happening: every process's calls, and
  the compositor's file calls on their own.
- NOTEPAD STARTING, from spawn to its window: its file calls, and how many
  of them failed (a missing config is a lookup; dozens are a search loop).

Each budget is the count measured when it was set (`--measure` prints the
tables) with headroom; a budget that goes red is a question -- did the
change mean to make these calls? -- answered by raising it in the same
commit or by fixing the loop. A check first proves the capture SAW the
moment (calls counted, the window came up), so "within budget" cannot pass
because nothing was counted.

`--positive-control` holds every budget to 0, which must go red.

Usage (the VM must already be up):

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/callbudget_test.py [--measure]
    python3 tools/lib/vm.py stop
"""

RUNNER = {"name": "callbudget", "covers": "the idle desktop's and a starting app's calls held to budgets, counted by the monitor ring"}

import argparse
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui  # noqa: E402
from qmp_test import QMPSession  # noqa: E402
import port_guard  # noqa: E402
from harness import Results  # noqa: E402
from pmon_capture import HARNESS, PmonCapture, PmonError, assert_budget, table, total  # noqa: E402

# Measured 2026-12-01 (TCG, a fresh image, three runs), then given headroom:
# idle 42-47 calls in 5 s once the liveness checks and settings polls read
# the clock page's counters (base/uchange.h; 459-478 before), toywm 4 (a
# recheck after the harness's own processes move the shm namespace), fontd
# 0 (it sleeps until a setting or a diag request); toywm's file calls 0
# (its frame makes none, frameio_test; the worker's refreshes need a
# change to run); Notepad's start 170 file calls, 21-22 failed.
BUDGET = {
    "idle_all": 80,            # every process, 5 s idle
    "idle_wm": 10,             # toywm's calls of every class, 5 s idle
    "idle_fontd": 0,           # fontd's: asleep, nothing to do
    "idle_wm_file": 5,         # toywm's file calls, 5 s idle
    "notepad_file": 230,       # Notepad's file calls, spawn to window
    "notepad_failed": 28,      # ...of which failed
}
IDLE_S = 5

_res = Results()
check = _res.check


def budget(name, args):
    return 0 if args.positive_control else BUDGET[name]


WARM_S, WARM_TRIES = 3, 6


def settle_calls(dbg):
    """Wait until a WARM_S window shows the compositor making no file call.

    THE DESKTOP IS NOT IDLE WHEN IT FIRST SETTLES: its worker loads the
    locale in the seconds after the first frame (measured: ~30 file calls
    in the first 5 s, none in the next two windows). A poll that never
    stops never reaches zero here, so it fails this rather than slipping
    into the budget's headroom."""
    last = None
    for _ in range(WARM_TRIES):
        with PmonCapture(dbg, process="toywm", classes="file") as cap:
            time.sleep(WARM_S)  # sleep-ok: the window IS the measurement
        last = cap
        if total(cap.rows) == 0:
            return True, cap
    return False, last


def idle_check(dbg, args):
    dbg.settle()
    try:
        quiet, warm = settle_calls(dbg)
    except PmonError as e:
        check("the warm-up capture ran", False, str(e))
        return
    check(f"the desktop settles to no compositor file calls within {WARM_S * WARM_TRIES} s", quiet,
          table(warm.rows, 10))
    try:
        with PmonCapture(dbg) as cap:
            time.sleep(IDLE_S)  # sleep-ok: the idle window IS what is counted
    except PmonError as e:
        check("the idle capture ran", False, str(e))
        return
    if args.measure:
        print(table(cap.rows, 40))
    check("the idle capture counted something (the ring was armed)", cap.header.get("events", 0) > 0,
          str(cap.header))
    if args.measure:
        print(f"idle: all {total(cap.rows, exclude=HARNESS)}, toywm {total(cap.rows, process='toywm')}, "
              f"toywm file {total(cap.rows, process='toywm', cls='File')}, fontd {total(cap.rows, process='fontd')}")
        return
    # Without the harness's own sh/cat/kill: the desktop's idle, not the test's polling.
    assert_budget(lambda ok, msg: check(msg, ok), cap, "idle, every process", budget("idle_all", args),
                  exclude=HARNESS)
    assert_budget(lambda ok, msg: check(msg, ok), cap, "idle, toywm's calls",
                  budget("idle_wm", args), process="toywm")
    assert_budget(lambda ok, msg: check(msg, ok), cap, "idle, toywm's file calls",
                  budget("idle_wm_file", args), process="toywm", cls="File")
    assert_budget(lambda ok, msg: check(msg, ok), cap, "idle, fontd's calls",
                  budget("idle_fontd", args), process="fontd")


def notepad_check(dbg, args):
    try:
        with PmonCapture(dbg, process="notepad") as cap:
            got = dbg.spawn("/bin/wm/apps/notepad", "Untitled - Notepad")
            dbg.settle()
    except PmonError as e:
        check("the Notepad capture ran", False, str(e))
        return
    check("Notepad's window came up", bool(got), str(got))
    n = total(cap.rows, cls="File")
    check("Notepad's start was counted (it made file calls)", n > 0, f"{n}")
    if args.measure:
        print(table(cap.rows, 40))
        print(f"notepad: file {n}, failed {total(cap.rows, cls='File', failed=True)}")
    else:
        assert_budget(lambda ok, msg: check(msg, ok), cap, "Notepad's start, file calls",
                      budget("notepad_file", args), cls="File")
        failed = total(cap.rows, cls="File", failed=True)
        check(f"Notepad's start, failed file calls: {failed}, budget {budget('notepad_failed', args)}",
              failed <= budget("notepad_failed", args))
    for p in dbg.processes_named("notepad"):
        dbg.send(f"sh kill {p['pid']}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--measure", action="store_true", help="print the tables and counts, assert no budget")
    ap.add_argument("--positive-control", action="store_true", help="every budget 0: must go red")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "callbudget_test")
    if not args.in_gui:
        enter_gui(QMPSession(port=args.qmp_port), args.sock)
    dbg = DebugConsole(args.sock)
    print("call budgets (the monitor ring's counts)")
    idle_check(dbg, args)
    notepad_check(dbg, args)
    return _res.finish("callbudget_test")


if __name__ == "__main__":
    sys.exit(main())
