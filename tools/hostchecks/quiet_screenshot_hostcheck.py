#!/usr/bin/env python3
"""A settled screenshot asks the compositor as well as comparing dumps,
and never keeps a frame the test's last act has not reached yet -- against
a fake guest and a fake clock.

    python3 tools/hostchecks/quiet_screenshot_hostcheck.py
    python3 tools/hostchecks/quiet_screenshot_hostcheck.py --positive-control   # must FAIL

What it holds `QMPSession._settled_dump()` (tools/lib/qmp_test.py) to:
after a `gui sync` with nothing presented since, one dump and no wait; a
click whose frame lands 50 ms later on a screen quiet for seconds is the
frame kept; an act after a sync ends what it promised; a present during
the dump is not kept on the compositor's word; with no console or a lease,
two equal dumps decide; presents that change no pixel settle on the pixels;
a screen that never stops gives up within the budget. And
`gui_debug._READS`: a read ends nothing a sync promised, an act does.

`--positive-control` makes GuestClock.act() a no-op -- a clock that never
hears the test act -- so the frame before the click is kept and the run
must fail.
"""

RUNNER = {
    "covers": "a settled screenshot trusts the compositor's frame clock, never a frame a click has not reached",
    "gate": True,
}

import argparse  # noqa: E402
import os  # noqa: E402
import sys  # noqa: E402
import tempfile  # noqa: E402
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import qmp_test  # noqa: E402
import gui_debug  # noqa: E402

QUIET = 0.15
TRIES = 6
BUDGET = TRIES * QUIET


class FakeTime:
    """qmp_test's `time`, on a clock only sleep() moves."""
    def __init__(self):
        self.now = 100.0

    def monotonic(self):
        return self.now

    def time(self):
        return self.now

    def sleep(self, s):
        self.now += s


class FakeGuest:
    """The compositor's presents, as times; `every` presents forever. A
    dump holds the number of the frame shown, or one constant when the
    presents change no pixel."""
    def __init__(self, clock, presents=(90.0,), every=None, lease=0, present_on_dump=0,
                 same_pixels=False):
        self.clock, self.times, self.every = clock, list(presents), every
        self.lease, self.present_on_dump, self.same = lease, present_on_dump, same_pixels
        self.dumps = []

    def _shown(self):
        t = self.clock.now
        if self.every:
            while self.times[-1] + self.every <= t:
                self.times.append(self.times[-1] + self.every)
        return [p for p in self.times if p <= t]

    def query(self):
        shown = self._shown()
        return {"presents": len(shown), "age_ms": int((self.clock.now - shown[-1]) * 1000),
                "lease": self.lease}

    def screendump(self, path):
        self.dumps.append(self.clock.now)
        with open(path, "w") as f:
            f.write("same" if self.same else str(len(self._shown())))
        if self.present_on_dump:
            self.present_on_dump -= 1
            self.times.append(self.clock.now + 0.001)   # lands while the dump runs
            self.times.sort()
            self.clock.now += 0.002


def session(guest, wire=True):
    s = object.__new__(qmp_test.QMPSession)
    s._clock = qmp_test.GuestClock()
    s._clock.acted = 0.0   # long ago: only act() may make it fresh
    if wire:
        s._clock.query = guest.query

    def cmd(obj):
        assert obj["execute"] == "screendump", obj
        guest.screendump(obj["arguments"]["filename"])
    s._cmd = cmd
    return s


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--positive-control", action="store_true")
    args = ap.parse_args()
    if args.positive_control:
        qmp_test.GuestClock.act = lambda self: None

    clock = FakeTime()
    qmp_test.time = clock
    ppm = os.path.join(tempfile.mkdtemp(prefix="quiet_shot."), "x.ppm")
    fails = []

    def check(name, ok, detail=""):
        print(("  PASS  " if ok else "  FAIL  ") + name + ("" if ok else f"   {detail}"))
        if not ok:
            fails.append(name)

    def kept():
        with open(ppm) as f:
            return f.read()

    # After a sync, nothing presented since: one dump, no wait.
    g = FakeGuest(clock, presents=(99.99,))
    s = session(g)
    s._clock.synced_presents = 1
    t0 = clock.now
    ok = s._settled_dump(ppm, TRIES, QUIET)
    check("a frame a sync promised: one dump at once", ok and g.dumps == [t0], f"ok {ok} dumps {g.dumps}")

    # A click, its frame 50 ms away, on a screen quiet for 10 s.
    clock.now = 200.0
    g = FakeGuest(clock, presents=(190.0, 200.05))
    s = session(g)
    s._clock.act()
    ok = s._settled_dump(ppm, TRIES, QUIET)
    check("a click's frame, landing after the call, is the frame kept",
          ok and kept() == "2" and g.dumps[-1] >= 200.05 + QUIET, f"ok {ok} kept {kept()} dumps {g.dumps}")

    # A sync, then an act: the sync no longer speaks for the screen.
    clock.now = 300.0
    g = FakeGuest(clock, presents=(299.0, 300.02))
    s = session(g)
    s._clock.synced_presents = 1
    s._clock.act()
    ok = s._settled_dump(ppm, TRIES, QUIET)
    check("an act after the sync ends what it promised",
          ok and kept() == "2", f"ok {ok} kept {kept()} dumps {g.dumps}")

    # A present during the dump: not kept on the compositor's word.
    clock.now = 400.0
    g = FakeGuest(clock, presents=(390.0,), present_on_dump=1)
    s = session(g)
    ok = s._settled_dump(ppm, TRIES, QUIET)
    check("a present that tore the dump dumps again", ok and len(g.dumps) >= 2 and kept() == "2",
          f"ok {ok} kept {kept()} dumps {g.dumps}")

    # No compositor's word: two equal dumps the quiet time apart decide.
    for name, guest, wire in (("a lease", FakeGuest(clock, presents=(1.0,), lease=7), True),
                              ("no console on the guest", FakeGuest(clock, presents=(1.0,)), False)):
        s = session(guest, wire)
        ok = s._settled_dump(ppm, TRIES, QUIET)
        d = guest.dumps
        check(f"{name}: two equal dumps decide", ok and len(d) == 2 and d[1] - d[0] >= QUIET - 0.001,
              f"ok {ok} dumps {d}")

    # Presents that change no pixel: the pixels settle it, at the old cost.
    t0 = clock.now
    g = FakeGuest(clock, presents=(clock.now,), every=0.03, same_pixels=True)
    s = session(g)
    ok = s._settled_dump(ppm, TRIES, QUIET)
    check("presents that change no pixel settle on the pixels, in about the quiet time",
          ok and clock.now - t0 <= QUIET + 0.05, f"ok {ok} took {clock.now - t0:.3f}")

    # A screen that never stops: the budget, no more.
    t0 = clock.now
    g = FakeGuest(clock, presents=(clock.now,), every=0.05)
    s = session(g)
    ok = s._settled_dump(ppm, TRIES, QUIET)
    check("a screen that never stops gives up within the budget",
          ok is False and clock.now - t0 <= BUDGET + QUIET, f"ok {ok} took {clock.now - t0:.3f}")

    # Which console commands only read.
    reads = ["gui state --json", "gui fb --json", "gui sync", "gui sync Notepad", "gui windows --json",
             "gui widgets Notepad --json", "gui waited 3"]
    acts = ["gui click 10 10", "gui key 0x1b", "sh devctl", "gui open Notepad", "gui stateful",
            "gui input key a", "readfile /etc/x"]
    wrong = [c for c in reads if not gui_debug._READS.match(c)] + [c for c in acts if gui_debug._READS.match(c)]
    check("a read is a read and an act an act", not wrong, f"misread {wrong}")

    print(f"quiet_screenshot_hostcheck: {'FAILED' if fails else 'all clear'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
