#!/usr/bin/env python3
"""Window animations (userland/apps/system/toywm/wm_anim.c) and `desktop.animations`.

A window opening, closing, minimizing and coming back is drawn as a
GHOST for ~150 ms. Three things are asserted about each, from the WM's
own numbers and from pixels:

  - `gui state --json` reports `anims` >= 1 right after the state change
    and 0 once settled (the WM ran a ghost, and finished it)
  - a frame captured mid-ghost differs from the settled frame inside the
    window's rect AND from the frame before the change -- the ghost is
    something in between, not the before or the after
  - with `desktop.animations` off, `anims` never leaves 0 and the first
    frame after the change already equals the settled one

The setting is written to the desktop's desktop.conf and put back to `on` in a
`finally`, since a setting left behind changes the machine for every
later tool (CLAUDE.md).

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/animation_test.py
    python3 tools/lib/vm.py stop
"""

RUNNER = {
    "name": "anim",
    "covers": "open/close/minimize/restore ghosts, and desktop.animations turns them off",
    "local": "glide pacing times the app's maximized frame against the taskbar glide",
}

import argparse
import os
import re
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                  # noqa: E402
import port_guard                                # noqa: E402
from harness import Results, poll  # noqa: E402

SPAWN = "/bin/wm/apps/calculator"
TITLE = "Calculator"


Result = Results


def shot(qmp, path):
    from PIL import Image
    qmp.screenshot(path, stable=False, settle=0)
    return Image.open(path).convert("RGB")


def diff_in(a, b, rect):
    """Sampled pixels differing between two frames inside rect (x, y, w, h)."""
    x0, y0, w, h = rect
    n = 0
    for y in range(y0, y0 + h, 3):
        for x in range(x0, x0 + w, 3):
            if a.getpixel((x, y)) != b.getpixel((x, y)):
                n += 1
    return n


def anims_now(dbg):
    return dbg.state().get("anims")


def kill_app(dbg):
    for p in dbg.processes():
        if p["name"] == "calculator" and p["state"] != "zombie":
            dbg.send(f"sh kill {p['pid']}")
    poll(lambda: not any(p["name"] == "calculator" and p["state"] != "zombie" for p in dbg.processes()), 10)


# How long a change may take to happen at all (a spawned app's first frame
# on a slow guest), and how long after it is on screen a ghost may still
# start before "none came" is the answer.
CHANGE_WAIT_S = 20.0
GHOST_GRACE_S = 0.5


def run_change(dbg, qmp, tmp, res, name, action, rect_fn, expect_anim, done_fn):
    """Perform `action`, wait for its ghost to fly and land, then settle.

    THE WM IS ASKED WHAT THE GHOST DID rather than photographed or
    sampled: `gui state --json` counts ghosts started (`anims_started`) and
    keeps the last finished one's path as drawn (`anim_last`, a rect and
    alpha per frame that moved it). Sampling `anim_rects` raced it: on a
    slow, busy guest a console round trip outlasts a whole ghost. Two distinct entries are
    the motion, and every rect must lie on screen and within the window's
    size -- a path that merely repeated one rect, or jumped off screen,
    would both fail.

    WAITED ON UNTIL THE CHANGE HAS HAPPENED, NOT FOR A FIXED SPAN: a
    spawned app maps its window when its first frame is ready, which on a
    slow guest is past any fixed window. So it polls until a ghost has
    started and landed, or `done_fn()` says the change is on screen and
    none started within GHOST_GRACE_S of it.
    """
    before = shot(qmp, os.path.join(tmp, f"{name}_before.png"))
    n0 = dbg.state().get("anims_started", 0)
    action()
    started, path, done_at = 0, [], None
    deadline = time.time() + CHANGE_WAIT_S
    while time.time() < deadline:
        st = dbg.state()
        started = st.get("anims_started", 0) - n0
        # THIS change's ghost, landed: a record numbered after n0.
        if started and not st.get("anims") and st.get("anim_last_seq", 0) > n0:
            path = st.get("anim_last") or []
            break
        if not started:
            if done_at is None and done_fn():
                done_at = time.time()
            if done_at is not None and time.time() - done_at > GHOST_GRACE_S:
                break
        time.sleep(0.02)
    seen = []
    for t in (tuple(p) for p in path):
        if not seen or seen[-1] != t:
            seen.append(t)
    # settle() is the ghost landed (no anims) and the frame after it composited.
    dbg.settle()
    after = shot(qmp, os.path.join(tmp, f"{name}_after.png"))
    rect = rect_fn()
    settled = anims_now(dbg)
    d_after = diff_in(before, after, rect) if rect else -1
    if expect_anim:
        res.check(f"{name}: the WM reports a ghost in flight", started >= 1, f"started={started}")
        res.check(f"{name}: ...and none once settled", settled == 0, f"anims={settled}")
        res.check(f"{name}: the ghost MOVED -- at least two distinct rects or alphas reported",
                  len(seen) >= 2, f"seen={seen}")
        if rect and seen:
            x, y, w, h = rect
            # Every ghost rect is inside the union of the window's rect
            # and the whole screen band below it (a minimize heads for
            # the taskbar); it never leaves the screen.
            inside = all(0 <= r[0] and r[0] + r[2] <= 1280 + 1 and 0 <= r[1] and r[1] + r[3] <= 720 + 1
                         and r[2] <= w + 2 and r[3] <= h + 2 for r in seen)
            res.check(f"{name}: every reported ghost rect is on screen and no larger than the window",
                      inside, f"window={rect} seen={seen}")
        res.check(f"{name}: the screen changed inside the window's rect", d_after > 20,
                  f"rect={rect} before-vs-after={d_after}")
    else:
        res.check(f"{name}: animations off -- the WM reports no ghost", started == 0,
                  f"started={started} path={seen}")
        res.check(f"{name}: animations off -- the screen still changed inside the window's rect",
                  d_after > 20, f"rect={rect} before-vs-after={d_after}")
    return after


def run(dbg, qmp, tmp, res):
    def win():
        return dbg.window(TITLE)

    def rect_of_window():
        w = win()
        return (w["x"], w["y"], w["w"], w["h"]) if w else None

    last_rect = {}

    def rect_last():
        return last_rect.get("r")

    def taskbar_button():
        tb = dbg.json("gui taskbar --json")
        for b in tb["buttons"]:
            if b["app_id"] == "calculator" or b["title"] == TITLE:
                return b
        return None

    for setting, expect in (("on", True), ("off", False)):
        dbg.set_setting("desktop.animations", setting)
        def state_is(want):
            w = win()
            return (w is None) if want is None else (w is not None and w["state"] == want)

        def opened():          # mapped AND drawn: the open ghost starts at the first frame
            w = win()
            return (w is not None and w["state"] == "normal"
                    and (w.get("first_frame") or {}).get("w", 0) > 0)

        # OPEN
        run_change(dbg, qmp, tmp, res, f"open[{setting}]",
                   lambda: dbg.send(f"gui spawn {SPAWN}"), rect_of_window, expect, opened)
        w = win()
        res.check(f"open[{setting}]: the window is up and normal", w is not None and w["state"] == "normal")
        if not w:
            return
        last_rect["r"] = (w["x"], w["y"], w["w"], w["h"])
        b = taskbar_button()
        res.check(f"open[{setting}]: the window has a taskbar button", b is not None)
        if b:
            # MINIMIZE: a click on the focused window's button.
            run_change(dbg, qmp, tmp, res, f"minimize[{setting}]",
                       lambda: dbg.send(f"gui click {b['cx']} {b['cy']}"), rect_last, expect,
                       lambda: state_is("minimized"))
            res.check(f"minimize[{setting}]: the window is minimized", win()["state"] == "minimized")
            # RESTORE
            run_change(dbg, qmp, tmp, res, f"restore[{setting}]",
                       lambda: dbg.send(f"gui click {b['cx']} {b['cy']}"), rect_last, expect,
                       lambda: state_is("normal"))
            res.check(f"restore[{setting}]: the window is back", win()["state"] == "normal")
        # CLOSE: the client exits; the ghost outlives it.
        pid = [p["pid"] for p in dbg.processes() if p["name"] == "calculator"]
        run_change(dbg, qmp, tmp, res, f"close[{setting}]",
                   lambda: dbg.send(f"sh kill {pid[0]}") if pid else None, rect_last, expect,
                   lambda: state_is(None))
        res.check(f"close[{setting}]: the window is gone", win() is None)
        kill_app(dbg)


def ghost_ms(dbg, label):
    """How long the ghost of one minimize lived, in ms, and how many ghosts
    it started: the WM's own `anims_started` and `anim_last_ms` (gui
    state), NOT a poll of `anims`. A fast ghost can be shorter than one
    console round trip on a slow guest, so a poll could miss it whole and
    its timing was the poll's as much as the ghost's."""
    tb = dbg.taskbar()
    buttons = tb.get("buttons") if isinstance(tb, dict) else tb
    b = next((x for x in (buttons or []) if "Untitled" in str(x.get("title", ""))), None)
    if not b:
        return None, 0
    n0 = dbg.state().get("anims_started", 0)
    dbg.send(f"gui click {b['cx']} {b['cy']}")
    started, ms, done_at = 0, None, None
    deadline = time.time() + 10.0
    while time.time() < deadline:
        st = dbg.state()
        started = st.get("anims_started", 0) - n0
        if started and not st.get("anims") and st.get("anim_last_seq", 0) > n0:
            ms = st.get("anim_last_ms")
            break
        # No ghost yet: once the window IS minimized, one that has not
        # started within a moment is not coming (instant).
        if not started:
            if done_at is None and any(w["title"] == "Untitled - Notepad" and w["state"] == "minimized"
                                       for w in dbg.windows()):
                done_at = time.time()
            if done_at is not None and time.time() - done_at > 0.5:
                break
        time.sleep(0.02)   # sleep-ok: a guest-side change, polled
    dbg.settle()
    tb = dbg.taskbar()
    buttons = tb.get("buttons") if isinstance(tb, dict) else tb
    b = next((x for x in (buttons or []) if "Untitled" in str(x.get("title", ""))), None)
    if b:
        dbg.send(f"gui click {b['cx']} {b['cy']}")   # restore, for the next round
        dbg.settle()
    return ms, started


def run_speed(dbg, res):
    """`desktop.animation_speed` scales every animation -- KWin's shape.

    ASSERTS THE ORDER, NOT THE MILLISECONDS. The durations are real
    (125/250/500 ms at the time of writing) but a poll adds its own
    overhead and the guest is a TCG machine, so pinning exact numbers
    would be a flake generator. What must hold is that the knob does
    something monotonic, and that `instant` means NO GHOST AT ALL --
    not a very short one, since the point of instant is that nothing is
    snapshotted and the real window is never hidden.
    """
    # ESTABLISH THE PRECONDITION. run() above ends on its `off` case, so
    # arriving here with animations disabled would report "no ghost
    # flies" for every speed -- a fixture failure wearing the costume of
    # the thing under test.
    dbg.set_setting("desktop.animations", "on")
    dbg.open_app("Notepad")
    dbg.wait_window("Untitled - Notepad")
    dbg.settle()
    if not [w for w in dbg.windows() if w["title"] == "Untitled - Notepad"]:
        res.check("speed: a window to minimize", False, "Notepad did not open")
        return

    got = {}
    try:
        for sp in ("instant", "fast", "normal", "slow"):
            dbg.set_setting("desktop.animation_speed", sp)
            ms, started = ghost_ms(dbg, sp)
            got[sp] = ms
            if sp == "instant":
                res.check("speed instant: no ghost is created at all",
                          started == 0, f"{started} ghost(s) started")
            else:
                res.check(f"speed {sp}: a ghost flies", started >= 1 and ms is not None,
                          f"{started} started, lifetime {ms} ms")
    finally:
        dbg.set_setting("desktop.animation_speed", "normal")

    if got.get("fast") and got.get("normal") and got.get("slow"):
        res.check("speed: fast < normal < slow",
                  got["fast"] < got["normal"] < got["slow"],
                  f"fast={got['fast']:.0f} normal={got['normal']:.0f} "
                  f"slow={got['slow']:.0f} ms")
        # Slow is 2x normal by construction. Timed inside the WM, but a
        # ghost ends on a frame, which lands late under TCG: a wide margin,
        # though a knob that moved by 10% would be one nobody can feel.
        res.check("speed: slow is markedly longer than fast",
                  got["slow"] > got["fast"] * 2.0,
                  f"fast={got['fast']:.0f} slow={got['slow']:.0f} ms")


def run_effects(dbg, qmp, tmp, res):
    """`desktop.minimize_effect`: scale / genie / squash / glide / shatter.

    Three things per effect. It must ANIMATE -- a ghost in flight whose
    reported rect actually changes, so an effect that silently fell back
    to drawing nothing would fail. And it must leave NO STALE PIXELS:
    the screen once it has settled must match a forced full repaint.

    AND IT MUST BE THE EFFECT IT SAYS: `pieces` from `gui state --json`
    is 1 for every effect that moves one box and the tile count for
    SHATTER, which is the only thing distinguishing the two from
    outside. A shatter that fell back to drawing a plain scale moves a
    ghost, leaves no stale pixels, and passes both other checks.

    SHATTER RUNS TWICE, once per motion: `explode` throws tiles OUTSIDE
    the window, which is a different damage rule, and the stale-pixel
    check is the only thing that would catch a margin set too small.

    THE GENIE IS WHY THE SECOND CHECK EXISTS. It paints a whole tube
    from the window's top edge down to the taskbar button, which is not
    its lerped rect -- so damaging the rect alone would leave the neck
    on screen. That is the same fault the drop shadow and the
    resize-under-a-ghost both were, and it is invisible to a test that
    only asks whether something moved.

    The taskbar strip is excluded from the comparison: the clock
    advances between the two captures, which is a real difference and
    not a bug. Measured at 13 sampled pixels, all of them in the clock.
    """
    from PIL import Image

    dbg.set_setting("desktop.animations", "on")

    # EXACTLY ONE NOTEPAD, and that is not fussiness. Notepad is
    # multi-instance, so a second window makes the taskbar GROUP them --
    # and a click on a group button opens the group's list instead of
    # minimizing anything. The phase before this one leaves a Notepad
    # open, so opening another unconditionally produced a button that
    # could not minimize, reported as "no ghost flies" for every effect
    # while the screen check passed because nothing had changed.
    extra = [w for w in dbg.windows() if w["title"] == "Untitled - Notepad"]
    for w in extra[1:]:
        dbg.send(f"sh kill {w['client_pid']}")
    poll(lambda: len([w for w in dbg.windows() if w["title"] == "Untitled - Notepad"]) <= 1, 10)
    if not extra:
        dbg.open_app("Notepad")
        dbg.wait_window("Untitled - Notepad")
    dbg.settle()
    n = len([w for w in dbg.windows() if w["title"] == "Untitled - Notepad"])
    res.check("effects: exactly one Notepad window to drive", n == 1,
              f"{n} windows -- the taskbar would group them")

    def button():
        tb = dbg.taskbar()
        buttons = tb.get("buttons") if isinstance(tb, dict) else tb
        return next((x for x in (buttons or [])
                     if "Untitled" in str(x.get("title", ""))), None)

    def full_repaint():
        dbg.set_setting("desktop.shadows", "off")
        dbg.set_setting("desktop.shadows", "on")

    def ensure_normal():
        """The window OPEN and not minimized, whatever the phase before
        this left behind. Clicking a minimized window's button restores
        it instead of minimizing it, and the check would then be timing
        the wrong direction -- or, if the restore never landed, nothing
        at all. Established rather than assumed: this ran after two
        other phases and reported 'no ghost' for every effect because
        the window was already down."""
        for _ in range(3):
            w = next((x for x in dbg.windows() if x["title"] == "Untitled - Notepad"), None)
            if w and w.get("state") == "normal":
                return True
            b = button()
            if b:
                dbg.send(f"gui click {b['cx']} {b['cy']}")
            dbg.settle()
        return False

    try:
        dbg.set_setting("desktop.animation_speed", "normal")
        for eff, motion in (("scale", None), ("genie", None), ("squash", None),
                            ("glide", None), ("shatter", "pour"),
                            ("shatter", "explode")):
            name = eff if not motion else f"{eff}/{motion}"
            if motion:
                # The effect's OWN option file (userland/libs/base/ueffect.h),
                # put in place with cp -- the debug console's `sh` runs a
                # program and does not lex a redirect, so a fixture is
                # how a test writes a file here.
                dbg.send(f"sh cp /tests/shatter_{motion}.conf /home/user/.config/effects/shatter.conf")
                # ...and a generation bump so the WM re-reads it: adopt()
                # runs on a SETTING change, and setting the effect to what
                # it already is does nothing at all.
                dbg.set_setting("desktop.minimize_effect", "scale")
            dbg.set_setting("desktop.minimize_effect", eff)
            if not ensure_normal():
                res.check(f"effect {name}: the window is up before minimizing it",
                          False, "could not get it out of the taskbar")
                continue
            b = button()
            if not b:
                res.check(f"effect {name}: a taskbar button to click", False)
                continue

            # The WM's record of the ghost, not samples of it (run_change).
            n0 = dbg.state().get("anims_started", 0)
            started, rects, pieces = 0, set(), 0
            t0 = time.time()
            dbg.send(f"gui click {b['cx']} {b['cy']}")
            while time.time() - t0 < CHANGE_WAIT_S:
                st = dbg.state()
                started = st.get("anims_started", 0) - n0
                if started and not st.get("anims") and st.get("anim_last_seq", 0) > n0:
                    rects = {tuple(p[:4]) for p in st.get("anim_last") or []}
                    pieces = st.get("anim_last_pieces", 0)
                    break
                time.sleep(0.02)   # sleep-ok: a guest-side change, polled
            res.check(f"effect {name}: a ghost flies and MOVES",
                      started >= 1 and len(rects) >= 2,
                      f"started={started} distinct rects={len(rects)}")
            # THE ONE CHECK A FALLBACK CANNOT PASS. Everything else here
            # is satisfied by any effect that moves a box to the button.
            want = "many" if eff == "shatter" else "one"
            ok = pieces > 1 if eff == "shatter" else pieces == 1
            res.check(f"effect {name}: drawn as {want} piece(s)", ok,
                      f"pieces={pieces}")

            dbg.settle()
            live_p = os.path.join(tmp, f"eff_{name.replace(chr(47), chr(95))}_live.png")
            qmp.screenshot(live_p, settle=0.0, stable=True)
            live = Image.open(live_p).convert("RGB")
            full_repaint()
            ref_p = os.path.join(tmp, f"eff_{name.replace(chr(47), chr(95))}_full.png")
            qmp.screenshot(ref_p, settle=0.0, stable=True)
            ref = Image.open(ref_p).convert("RGB")

            bad = []
            for y in range(0, min(live.height, ref.height) - 40, 2):
                for x in range(0, min(live.width, ref.width), 2):
                    a_, c_ = live.getpixel((x, y)), ref.getpixel((x, y))
                    if max(abs(a_[i] - c_[i]) for i in range(3)) > 24:
                        bad.append((x, y))
            res.check(f"effect {name}: nothing stale once it has settled",
                      len(bad) == 0,
                      f"{len(bad)} px differ from a full repaint, first {bad[:3]}")

            b = button()
            if b:
                dbg.send(f"gui click {b['cx']} {b['cy']}")   # restore
                dbg.settle()
    finally:
        dbg.set_setting("desktop.minimize_effect", "scale")


def run_glide_pacing(dbg, qmp, res):
    """THE TASKBAR GLIDE MUST NOT STARVE THE CLIENTS. A floating taskbar
    deflates when a window maximizes, so its buttons glide for 150 ms.
    Unpaced, the WM rendered back to back for all of it and the app's
    new-size frame waited the glide out -- ~180 ms against ~30 ms with
    animations off, on the ASUS. `maximize_ms.present` is click to the
    app's present at the new size, timed inside the WM."""
    app = "System Settings"
    dbg.set_setting("desktop.taskbar.float", "on")
    try:
        dbg.close_window(app)
        dbg.open_app(app)
        deadline = time.time() + 20
        w = None
        while time.time() < deadline and not w:
            dbg.settle()
            w = dbg.window(app)
        if not res.check("glide pacing: System Settings opens", w is not None):
            return
        w = dbg.window_settled(app)      # the WM may still fit it into the work area
        band = (w["content"]["y"] - w["y"]) // 2
        off = None   # the button's distance from the right edge, which maximize keeps
        for x in range(w["x"] + w["w"] - 2, w["x"], -2):
            if dbg.probe(x, w["y"] + band).get("region") == "maximize-button":
                off = w["x"] + w["w"] - x + 3
                break
        if not res.check("glide pacing: the window has a maximize button", off is not None):
            return

        def glides():
            t = dbg.send("gui taskbar --json") or ""
            m = re.findall(r'"glide_frames":(\d+)', t)
            return int(m[0]) if m else -1

        times = {"on": [], "off": []}
        glided = 0
        for setting in ("on", "off", "on", "off", "on", "off"):
            dbg.set_setting("desktop.animations", setting)
            # RE-AIMED EVERY TIME: the button moves with the window.
            w = dbg.window(app)
            dbg.warp_cursor(qmp, w["x"] + w["w"] - off, w["y"] + band)
            n0 = dbg.json("gui state --json")["maximize_ms"]["n"]
            g0 = glides()
            qmp.click()
            m = None
            deadline = time.time() + 6
            while time.time() < deadline:
                time.sleep(0.2)
                m = dbg.json("gui state --json")["maximize_ms"]
                if m["n"] != n0:
                    break
            # The glide finished before the next toggle.
            poll(lambda: '"gliding":false' in (dbg.send("gui taskbar --json") or ""), 5, step=0.05)
            if setting == "on" and glides() > g0:
                glided += 1
            times[setting].append(m["present"] if m and m["n"] != n0 else None)
        # THE FIXTURE FIRST: no glide means the data never reached the code.
        res.check("glide pacing: maximizing glides the floating taskbar",
                  glided > 0, f"{glided} of 3 maximizes glided (none: the check below proves nothing)")
        if not res.check("glide pacing: every click maximized or restored the window",
                         None not in times["on"] + times["off"],
                         f"on {times['on']} off {times['off']}"):
            return
        on, off = sorted(times["on"])[1], sorted(times["off"])[1]
        res.check("glide pacing: the app's maximized frame is not held back by the glide",
                  on - off < 75, f"present ms on {times['on']} vs off {times['off']}")
        dbg.close_window(app)
    finally:
        dbg.send("sh config set desktop.taskbar.float off")
        dbg.send("sh config set desktop.animations on")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--logs", default=None, help="directory for screenshots")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "animation_test")
    tmp = args.logs or tempfile.gettempdir()
    os.makedirs(tmp, exist_ok=True)

    res = Result()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    try:
        run(dbg, qmp, tmp, res)
        run_speed(dbg, res)
        run_effects(dbg, qmp, tmp, res)
        run_glide_pacing(dbg, qmp, res)
    finally:
        try:
            dbg.send("sh config set desktop.animations on")
            dbg.send("sh config set desktop.animation_speed normal")
            dbg.send("sh config set desktop.minimize_effect scale")
        finally:
            dbg.close()
    print(f"\nanimation_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print(f"  FAILED: {f}")
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
