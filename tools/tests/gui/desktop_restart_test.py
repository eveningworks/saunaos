#!/usr/bin/env python3
"""tools/tests/gui/desktop_restart_test.py -- apps outlive the desktop.

A fullscreen window alone, then windows each in a state only the compositor
knows -- moved, snapped, maximized, minimized, always on top, a program's
dialogs over its main window -- and one with tabs and a title longer than a
message, which the app has to say again.
Then the desktop goes, four times:

  * Restart desktop, twice in a row: nobody is asked to close;
  * a crash (SIGSEGV): the card says the apps are still open;
  * a second crash within a minute: the apps are NOT brought back a third
    time, and the card says so (one of their windows may be the cause).

After each of the first three: the same PROCESSES, the same windows with the
same place, size, state, snap, saved rect and title, stacked and focused as
before and in the same order on the taskbar; the pixels of a window are the
ones it had; and a key still reaches the focused one. The screensaver and
the desklet host are the desktop's own and must not double.

Controls that must go red: wm_keep_sync() not called loses every place;
wm_keep_restack() not moving the window loses the stack; uapp_reattach()
returning 0 loses the processes.

    python3 tools/tests/gui/desktop_restart_test.py [--instance N] [--in-gui]
"""

RUNNER = {"name": "deskrestart",
          "covers": "apps stay open when the desktop crashes or restarts: same processes, "
                    "places, states, stack, focus and taskbar order",
          "crashes": ["toywm"]}   # killed with SIGSEGV, twice

import argparse
import os
import sys
import tempfile

from PIL import Image, ImageChops

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
import harness                                  # noqa: E402
from harness import Results                     # noqa: E402

SAME = ("title", "x", "y", "w", "h", "state", "snap", "saved", "above",
        "dialog", "modal", "resizable", "client_pid", "labels")


def key_codes():
    """KEY_ARROW_* from the header, so the test cannot drift from it."""
    import re
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../..")
    src = open(os.path.join(root, "kernel/include/api/keyboard.h")).read()
    return {m.group(1): m.group(2) for m in
            re.finditer(r"#define KEY_ARROW_(\w+)\s+(0x[0-9A-Fa-f]+|\d+)", src)}


def toywm(dbg):
    return next((p["pid"] for p in dbg.processes_named("toywm")), None)


def picture(dbg):
    """Every window as the checks compare it, keyed by (pid, title)."""
    wins = [w for w in dbg.windows() if not w.get("desklet")]
    for w in wins:
        w["labels"] = [t["label"] for t in w.get("tabs") or []]
    return {(w["client_pid"], w["title"]): w for w in wins}


def stack(wins):
    return [k for k, _ in sorted(wins.items(), key=lambda kv: kv[1]["stack"])]


def focus(wins):
    return next((k for k, w in wins.items() if w.get("focused")), None)


def buttons(dbg):
    """The taskbar's open windows, left to right."""
    return [b.get("title") for b in dbg.taskbar().get("buttons", [])]


def arrange(dbg, res):
    """The windows, each put in its own state. The names of those wanted."""
    keys = key_codes()

    def spawn(cmd, title):
        dbg.send(f"gui spawn {cmd}")
        w = dbg.wait_window(title, 20)
        dbg.settle()
        return w

    spawn("/tests/manywin", "Many Windows")
    spawn("/tests/tbclient Moved", "Moved")
    w = dbg.window("Moved")
    dbg.drag(w["x"] + 60, w["y"] + 10, w["x"] + 60 + 137, w["y"] + 10 + 91, steps=5)
    spawn("/bin/wm/apps/notepad", "Notepad")
    for ch in "still here":
        dbg.send(f"gui key {ch if ch.isalnum() else hex(ord(ch))}")
    dbg.key(hex(int(keys["LEFT"], 0)), mods="super")
    dbg.settle()
    dbg.key("0x1b")          # Snap Assist offers the other half: not now
    spawn("/bin/wm/apps/calculator", "Calculator")
    dbg.key("0x14", mods="ctrl super")
    spawn("/bin/wm/apps/uterm", "Terminal")
    dbg.key(hex(int(keys["UP"], 0)), mods="super")
    dbg.settle()
    spawn("/tests/tbclient Hidden", "Hidden")
    b = next(b for b in dbg.taskbar()["buttons"] if b.get("title") == "Hidden")
    dbg.click(b["cx"], b["cy"])          # its button, while focused: minimize
    harness.poll(lambda: dbg.window("Hidden")["state"] == "minimized", 5)
    # An SDL program has no main window: an unowned dialog is all there is.
    sdl = spawn("/tests/sdlwin_test wait16", "SDL window test")
    res.check("an SDL window is up", sdl is not None)
    spawn("/tests/titleclient 200 tabs", "\u00c4bc")
    spawn("/tests/winclient", "Ring 3 Client")
    dbg.settle()
    wins = picture(dbg)
    by = {}
    for (_, t), w in wins.items():
        by.setdefault(t.split(" - ")[0].lstrip("*"), w)
    states = {t: w["state"] for (_, t), w in wins.items()}
    res.check("the windows are set up: moved, snapped, maximized, minimized, on top, dialogs",
              any(w["snap"] for w in wins.values()) and "maximized" in states.values()
              and "minimized" in states.values() and any(w["above"] for w in wins.values())
              and sum(bool(w["dialog"]) for w in wins.values()) >= 12
              and any(len(w["labels"]) == 2 for w in wins.values()),
              f"{states}, snap {[w['snap'] for w in wins.values() if w['snap']]}")
    return wins


def crop(qmp, w, tmp, name):
    path = os.path.join(tmp, name + ".png")
    qmp.screenshot(path)
    c = w["content"]
    return Image.open(path).convert("RGB").crop((c["x"], c["y"], c["x"] + c["w"], c["y"] + c["h"]))


def back(dbg, old_pid, want, timeout=60):
    """The new desktop, with `want` windows on it."""
    def up():
        pid = toywm(dbg)
        return pid and pid != old_pid and len(picture(dbg)) >= want
    ok = harness.poll(up, timeout, 0.5)
    dbg.settle()
    return ok


def compare(dbg, res, what, before, order):
    after = picture(dbg)
    gone = sorted(k[1] for k in before if k not in after)
    res.check(f"{what}: every window is back, of the same process", not gone and len(after) == len(before),
              f"missing {gone}, {len(before)} -> {len(after)}")
    diff = [f"{k[1]}.{f}: {before[k].get(f)} -> {after[k].get(f)}" for k in before if k in after
            for f in SAME if before[k].get(f) != after[k].get(f)]
    res.check(f"{what}: ...where and as it was", not diff, "; ".join(diff[:6]))
    res.check(f"{what}: ...stacked as before", stack(after) == stack(before),
              f"{[t for _, t in stack(before)]} -> {[t for _, t in stack(after)]}")
    res.check(f"{what}: ...with the same one focused", focus(after) == focus(before),
              f"{focus(before)} -> {focus(after)}")
    now = buttons(dbg)
    res.check(f"{what}: ...and the taskbar in the same order", bool(order) and now == order, f"{order} -> {now}")


def key_heard(dbg, res, what, key):
    # ANOTHER KEY EACH TIME: winclient logs one it holds once, not again.
    dbg.log_caught_up()
    dbg.logs()
    dbg.key(key)
    heard = harness.poll(lambda: dbg.logs("winclient: keydown", clear=False), 5)
    res.check(f"{what}: a key reaches the focused window", bool(heard), str(heard)[:80])


def fullscreen(dbg, res):
    """A fullscreen client, which may have been drawing into the display's own buffers."""
    dbg.send("gui spawn /tests/fsclient")
    scr = dbg.state()["screen"]          # fullscreen is said before it is drawn: wait for the frame
    w = harness.poll(lambda: next((w for w in picture(dbg).values()
                                   if w["state"] == "fullscreen" and w["w"] == scr["w"]), None), 20)
    if not w:
        res.check("a fullscreen client is up", False)
        return
    dbg.settle()
    pid = toywm(dbg)
    dbg.send("gui leave run desktop")
    back(dbg, pid, 1)
    now = next((n for n in picture(dbg).values() if n["client_pid"] == w["client_pid"]), {})
    same = all(now.get(f) == w.get(f) for f in SAME)
    res.check("a fullscreen window is back, fullscreen, at the screen's size", same,
              str({f: (w.get(f), now.get(f)) for f in SAME if now.get(f) != w.get(f)}))
    dbg.send(f"gui kill {w['client_pid']}")
    harness.poll(lambda: not picture(dbg), 10)


def notice(dbg):
    return (dbg.json("gui state --json") or {}).get("notice") or {}


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "desktop_restart_test")
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    res = Results()
    with DebugConsole(args.sock) as dbg, tempfile.TemporaryDirectory() as tmp:
        dbg.settle()
        fullscreen(dbg, res)
        before = arrange(dbg, res)
        order = buttons(dbg)
        wc = next(w for (_, t), w in before.items() if w.get("focused"))
        shot = crop(qmp, wc, tmp, "before")

        for n in (1, 2):
            what = f"Restart desktop {n}"
            pid = toywm(dbg)
            dbg.logs()
            dbg.send("gui leave run desktop")
            ok = back(dbg, pid, len(before))
            res.check(f"{what}: another desktop is up", bool(ok), f"toywm {pid} -> {toywm(dbg)}")
            asked = [l for l in dbg.logs("leave:", clear=False) if "asking" in l]
            res.check(f"{what}: no app was asked to close",
                      bool(asked) and "asking 0 app(s)" in asked[-1], str(asked[-1:]))
            compare(dbg, res, what, before, order)
        differ = ImageChops.difference(crop(qmp, wc, tmp, "after"), shot).getbbox()
        res.check("its pixels are the ones it had", differ is None, f"differ in {differ} of {shot.size}")
        key_heard(dbg, res, "after Restart desktop", "k")

        before, order = picture(dbg), buttons(dbg)
        pid = toywm(dbg)
        dbg.send(f"sh kill -SEGV {pid}")
        ok = back(dbg, pid, len(before))
        res.check("a crash: another desktop is up", bool(ok), f"toywm {pid} -> {toywm(dbg)}")
        compare(dbg, res, "a crash", before, order)
        key_heard(dbg, res, "after a crash", "j")
        sub = harness.poll(lambda: notice(dbg).get("sub"), 10) or ""
        res.check("the card says the apps are still open", "still open" in sub, sub)
        for prog in ("desklets", "screensaver"):
            res.check(f"at most one {prog} host runs", len(dbg.processes_named(prog)) <= 1)

        pid = toywm(dbg)
        pids = {p for p, _ in before}
        dbg.send(f"sh kill -SEGV {pid}")
        harness.poll(lambda: toywm(dbg) not in (None, pid) and dbg.windows() is not None, 60, 0.5)
        left = harness.poll(lambda: not [w for w in picture(dbg) if w[0] in pids], 15)
        res.check("a second crash within a minute: the apps are not brought back", bool(left),
                  str([t for _, t in picture(dbg)]))
        sub = harness.poll(lambda: notice(dbg).get("sub"), 10) or ""
        res.check("...and the card says they were closed", "were closed" in sub, sub)
    return res.finish("desktop_restart_test")


if __name__ == "__main__":
    sys.exit(main())
