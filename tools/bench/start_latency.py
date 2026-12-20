#!/usr/bin/env python3
"""tools/bench/start_latency.py -- how long the Start menu takes to answer a key, in the guest's own time.

From the moment the compositor's loop TOOK the key to the composed frame that
shows the answer: `gui watch` on the card's rect, whose record stamps each
change with that time (`in_us`). One number for a menu drawn by the compositor
and for one drawn by a client, where a frame's own cost (`gui compositor`)
says nothing of the trip to the client and back. The bar it is held to is in
docs/design/deskshell-design.md.

Three gestures, N of each:
  open     Super released -> Start on the screen
  folder   Right arrow    -> the next folder's apps
  close    Super released -> the desktop where the card was

`first` is the first frame that changed anything in the rect, `settled` the
last one within the gesture: a client that shows an empty card and fills it
in later has a good `first` and a bad `settled`.

TRAPS
  * THE KEY IS HELD, never tapped: `in_us` counts from the LAST event taken,
    and a tap's release is taken before a client has drawn its answer.
  * NOTHING IS ASKED OF THE MACHINE DURING A GESTURE (play()): over a remote
    console each question is a process started on a machine with two cores.
  * A DISPLAY'S OWN REFRESH IS NOT IN IT: the time ends when the frame is
    composed.
  * A CONTROL RUNS FIRST: a key that does nothing must change nothing in the
    rect. Something moving there (a live wallpaper, a desklet) would be timed
    as the answer, and the tool refuses instead.
  * FRAME PACING ADDS A RANDOM WAIT, none to more than a refresh. Compare two
    builds with `gui pacing off`, which leaves the work, and put back the mode
    `gui pacing` named before.
  * TCG's numbers are the emulator's. Quote real hardware, or a DIFFERENCE
    between two builds on one host, with nothing else running.

Usage:
    python3 tools/bench/start_latency.py --host 192.0.2.10   # a real machine, nobody at it
    python3 tools/bench/start_latency.py --instance 3        # a VM that is up
    python3 tools/bench/start_latency.py --host ... --json out.json
    python3 tools/bench/start_latency.py --host ... --drag   # the scrollbar, dragged fast
"""

import argparse
import json
import os
import re
import statistics
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import port_guard  # noqa: E402

KEY_SUPER, KEY_RIGHT = "0xF795", "0xF785"   # kernel/include/api/keyboard.h
QUIET_MS = 300          # before the key: the command that asked for it is over by then
HOLD_MS = 400            # the key's answer is drawn while it is held, and settles well inside this
REFRESH_US = 16667       # 60 Hz
DRAG_STEPS, DRAG_HZ = 60, 240   # a quarter of a second: 15 refreshes


class Refused(Exception):
    pass


def card(dbg):
    """(open, the rect to watch): the card FROM ITS FIRST FOLDER DOWN. The search
    field above it has a caret, whose blink is a change no key asked for."""
    m = dbg.json("gui menu --json")
    top = min(r["y"] for r in m["rows"] if r["kind"] == "category")
    return m["open"], (m["x"], top, m["w"], m["y"] + m["h"] - top)


def changes(dbg, rect, steps):
    """The changes in `rect` that followed an injected event, as [in_us, ...]."""
    wid = dbg.watch(*rect)
    try:
        play(dbg, steps)
    finally:
        rec = dbg.watched(wid, off=True)
    recent = rec["recent"]
    if recent and "in_us" not in recent[0]:
        raise Refused("this build's `gui watch` has no in_us")
    if rec["changes"] > len(recent):
        raise Refused(f"{rec['changes']} changes in one gesture, more than the record holds")
    return [c["in_us"] for c in recent if 0 <= c["in_us"] < HOLD_MS * 1000]


def play(dbg, steps):
    """`steps`, with the machine LEFT ALONE until they are over: a question asked
    meanwhile starts a process there and is answered by the loop being timed.
    Not DebugConsole.input(), which asks from the start."""
    out = dbg.send(f"gui input wait {QUIET_MS}; {steps}")
    m = re.search(r'"ticket":(\d+)', out or "")
    if not m:
        raise Refused(f"the desktop refused the input: {steps}: {out!r}")
    length = QUIET_MS + sum(int(v) for v in re.findall(r"wait (\d+)", steps))
    time.sleep(length / 1000 + 0.05)   # sleep-ok: asking sooner is what must not happen
    deadline = time.time() + 20
    while dbg.json(f"gui waited {m.group(1)}").get("state") != "done":
        if time.time() > deadline:
            raise Refused(f"the input was never delivered: {steps}")
        time.sleep(0.1)                # sleep-ok: between two asks of the ticket


def super_key():
    # Start answers Super's RELEASE, so that is the event waited on.
    # A sequence is over at its last EVENT, so one follows the wait.
    return f"key {KEY_SUPER}; wait 30; keyup {KEY_SUPER}; wait {HOLD_MS}; move 2 2"


def held(key):
    return f"key {key}; wait {HOLD_MS}; keyup {key}"


def measure(dbg, n):
    """Every sample, with the REAL pointer parked off the card: its sprite is in
    the composed frame, and where it rests Start would light a row."""
    if card(dbg)[0]:
        raise Refused("Start is already open: somebody is using this machine")
    # WHERE THE CARD GOES IS ASKED WHILE IT IS UP: the menu reads its list
    # setting as it opens, and closed reports the size of another.
    dbg.input(super_key())
    is_open, rect = card(dbg)
    dbg.input(super_key())
    if not is_open or card(dbg)[0]:
        raise Refused("Super does not open and close Start")
    x, y, w, h = rect
    m = re.search(r"cursor \((\d+),(\d+)\)", dbg.send("gui state"))
    if not m:
        raise Refused("`gui state` does not say where the pointer is")
    if x <= 2 and y <= 2:
        raise Refused("the card covers the corner the pointer is parked in")
    dbg.send("gui warp 2 2")
    try:
        return samples(dbg, rect, n)
    finally:
        dbg.send(f"gui warp {m.group(1)} {m.group(2)}")


def samples(dbg, rect, n):
    # THE CONTROL: time passing, and an event nothing answers.
    idle = changes(dbg, rect, f"move 2 2; wait {HOLD_MS}; move 2 2")
    if idle:
        raise Refused(f"something moves where the card goes, with no key pressed: {idle} us")
    rows = {"open": [], "folder": [], "close": []}
    try:
        for _ in range(n):
            for name, steps, want in (("open", super_key(), True),
                                      ("folder", held(KEY_RIGHT), True),
                                      ("close", super_key(), False)):
                got = changes(dbg, rect, steps)
                now, rect2 = card(dbg)
                if now != want:
                    raise Refused(f"{name}: Start is {'open' if now else 'closed'}, the picture having "
                                  f"changed {got} us after the key")
                if not got:
                    raise Refused(f"{name}: the picture never changed")
                if name == "open" and rect2 != rect:
                    raise Refused(f"the card opened at {rect2}, not {rect}")
                rows[name].append({"first": min(got), "settled": max(got), "frames": len(got)})
    finally:
        if card(dbg)[0]:
            dbg.input(f"key {KEY_SUPER}; wait 30; keyup {KEY_SUPER}")
    return rows


def drags(dbg, n):
    """A fast drag of the scrollbar's thumb from end to end, n times: how many
    different pictures of the list were composed. The list scrolls by whole
    rows, so `positions` is the most there are; what counts is how many a drag
    quicker than the display can show still got."""
    got = []
    dbg.send("gui warp 2 2")
    dbg.input(super_key())
    try:
        if not card(dbg)[0]:
            raise Refused("Super does not open Start")
        x, y = dbg.menu_row("All Apps")
        dbg.click(x, y)
        for i in range(n):
            m = dbg.menu()
            bar = next((r for r in m["rows"] if r["kind"] == "scrollbar"), None)
            apps = [r for r in m["rows"] if r["kind"] == "app"]
            if not bar:
                raise Refused("All Apps has no scrollbar: too few apps to drag through")
            # The icons' column, clear of the pointer on the bar.
            wid = dbg.watch(apps[0]["x"], apps[0]["y"], apps[0]["w"] // 3, bar["h"])
            mid = bar["thumb_y"] + bar["thumb_h"] // 2
            to = bar["y"] + bar["h"] - 2 if m["scroll"] == 0 else bar["y"] + 2
            dbg.send(f"gui drag {bar['cx']} {mid} {bar['cx']} {to} {DRAG_STEPS} {DRAG_HZ}")
            time.sleep(DRAG_STEPS / DRAG_HZ + 0.4)   # sleep-ok: as play(), nothing is asked meanwhile
            dbg.settle()
            rec = dbg.watched(wid, off=True)
            got.append({"pictures": rec["changes"] - 1, "positions": m["listed"] - len(apps)})
    finally:
        if card(dbg)[0]:
            dbg.input(super_key())
    return got


def report(rows):
    print(f"{'gesture':8} {'n':>3} {'first ms':>18} {'settled ms':>18} {'frames':>7}   over a 60 Hz refresh")
    print(f"{'':8} {'':>3} {'median':>10} {'worst':>7} {'median':>10} {'worst':>7} {'median':>7}")
    for name, rs in rows.items():
        f = [r["first"] for r in rs]
        s = [r["settled"] for r in rs]
        print(f"{name:8} {len(rs):3} {statistics.median(f) / 1000:10.1f} {max(f) / 1000:7.1f} "
              f"{statistics.median(s) / 1000:10.1f} {max(s) / 1000:7.1f} "
              f"{statistics.median([r['frames'] for r in rs]):7.0f}   "
              f"{sum(v > REFRESH_US for v in f)} of {len(f)} first, {sum(v > REFRESH_US for v in s)} settled")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)
    ap.add_argument("--host", help="a real machine's address, over the remote console")
    ap.add_argument("-n", type=int, default=20, help="samples of each gesture (default 20)")
    ap.add_argument("--drag", action="store_true", help="a fast drag of the scrollbar instead: the pictures it showed")
    ap.add_argument("--json", metavar="FILE", help="write every sample there")
    args = ap.parse_args()
    if args.host:
        os.environ["SAUNAOS_REMOTE_HOST"] = args.host
    else:
        port_guard.resolve_instance(args, "start_latency")
    from gui_debug import DebugConsole
    with DebugConsole(args.sock) as dbg:
        try:
            rows = drags(dbg, args.n) if args.drag else measure(dbg, args.n)
        except Refused as e:
            print(f"start_latency: refused -- {e}", file=sys.stderr)
            return 2
    if args.drag:
        p = [r["pictures"] for r in rows]
        print(f"drag: {statistics.median(p):.0f} pictures at the median of {len(p)} ({min(p)} to {max(p)}), "
              f"{rows[0]['positions']} positions in {DRAG_STEPS / DRAG_HZ:.2f} s")
    else:
        report(rows)
    if args.json:
        with open(args.json, "w") as f:
            json.dump(rows, f, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
