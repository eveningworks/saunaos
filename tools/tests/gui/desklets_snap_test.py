"""tools/tests/gui/desklets_snap_test.py -- desklets pulled into line.

A System and a Clock over it, and a Note dragged and resized beside them
with the real pointer (base/usnap.h has the rule, usnap_test its
arithmetic). Asserts, with the button still held:

  * a few pixels off, the Note clicks level with System and as far from it
    as System is from the Clock, and the line along their shared top is ON
    THE SCREEN -- accent between the two, not a few pixels above it;
  * let go, it stays, the line is gone, and the place is in the saved file;
  * it centres on System, and keeps a margin at the screen's right edge and
    over the taskbar, which has no line;
  * away from everything it is where the pointer put it, to the pixel;
  * Alt held, it is free where it had snapped, and has no line;
  * RESIZED, its bottom clicks level with System's and its width to System's
    width, each with its line; with Alt, neither;
  * a click on Resize, a pixel of jitter in it, pulls nothing into line;
  * the taskbar moved to the side the strip is on, the strip goes to the other;
  * a desklet flush with the screen's edge is still suspended under a
    maximized window, its shadow hanging off the screen;
  * A DRAG KEEPS UP: 120 steps in two seconds, paced by the compositor, are on
    the screen for most of them and landed with the last, the host drawing
    nothing for it -- the compositor moves it.

What a broken version would still pass: a rule that snaps but draws nothing
passes everything but the pixels; one that draws lines and snaps nothing
passes nothing here.

    python3 tools/tests/gui/desklets_snap_test.py [--instance N] [--in-gui] [--keep DIR]
"""

RUNNER = {"covers": "desklets: snapping to each other and the screen edges, guide lines, Alt, resize, drag keeps up"}

import argparse
import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui          # noqa: E402
from qmp_test import QMPSession                        # noqa: E402
import port_guard  # noqa: E402
from harness import Results, poll  # noqa: E402
from desklets_test import crop, desklets, px  # noqa: E402


def add(dbg, label, at):
    """Add widget > `label`, its card's corner at `at`. Its window id, or None."""
    before = {d["win"] for d in desklets(dbg)}

    def row():
        dbg.rclick(*at)
        m = dbg.ctxmenu()
        r = next((r for r in m.get("rows", []) if r.get("label") == "Add widget"), None)
        if r and not r.get("disabled"):
            return m, r
        dbg.key(0x1b)   # the types not read yet: asked again
        return None
    got = poll(row, 20.0, step=1.0)
    if not got:
        return None
    dbg.send(f"gui warp {got[0]['x'] + 20} {got[1]['cy']}")
    sub = poll(lambda: (lambda s: s.get("rows") and s)(dbg.ctxmenu().get("sub") or {}), 5.0)
    item = next((r for r in (sub or {}).get("rows", []) if r["label"] == label), None)
    if not item:
        return None
    dbg.click(sub["x"] + 20, item["cy"])
    new = poll(lambda: [d["win"] for d in desklets(dbg) if d["win"] not in before], 10.0)
    dbg.settle()
    return new[0] if new else None


def run(dbg, qmp, res, tmp):
    st = dbg.state()
    sc, sw, sh = st.get("scale", 100), st["screen"]["w"], st["screen"]["h"]
    p = lambda n: px(n, sc)   # noqa: E731
    sx, sy = sw - p(420), p(270)
    sysm, clock, note = (add(dbg, n, at) for n, at in
                         (("System", (sx, sy)), ("Clock", (sx, sy - p(128) - p(44))), ("Note", (sx - p(440), sy + p(30)))))
    if not res.check("a System, a Clock and a Note are added", bool(sysm and clock and note), f"{desklets(dbg)}"):
        return

    res.check("each was a desklet from its first frame, never a window in the middle of the screen",
              not any(d["late"] for d in desklets(dbg)), f"{desklets(dbg)}")

    def get(win):
        return next(d for d in desklets(dbg) if d["win"] == win)

    def card(win=note):
        return get(win)["card"]

    def guides():
        return dbg.json("gui desklets")["guides"]

    def strip_btn(b):
        d = get(note)
        left = d["card"][0] - d["x"] > p(10)
        bx = d["x"] + p(10) if left else d["x"] + d["w"] - p(10) - p(30)
        return bx + p(30) // 2, d["y"] + p(10) + b * (p(30) + p(6)) + p(30) // 2

    def hold(b, dx, dy):
        """The strip's button b pressed and held, the pointer (dx, dy) on."""
        x, y = strip_btn(b)
        dbg.warp_cursor(qmp, x, y)
        qmp.mouse_down()
        if b == 0:
            poll(lambda: dbg.state().get("dragging", -1) >= 0, 5.0)
        dbg.warp_cursor(qmp, x + dx, y + dy)

    def let_go():
        qmp.mouse_up()
        poll(lambda: dbg.state().get("dragging", -1) < 0 and not guides(), 5.0)
        dbg.settle()

    def move_to(x, y):
        c = card()
        hold(0, x - c[0], y - c[1])

    def lands(want, what):
        ok = poll(lambda: card()[:len(want)] == list(want), 5.0)
        return res.check(what, bool(ok), f"wanted {want}: {card()}, guides {guides()}")

    s, c, n = card(sysm), card(clock), card()
    res.check("the Clock is over System, with a gap", c[0] == s[0] and s[1] - c[1] - c[3] > 0, f"{c} {s}")
    gap = s[1] - c[1] - c[3]

    # --- the top edge, and the gap ---
    want = (s[0] - gap - n[2], s[1])
    # FROM ABOVE: a few pixels below, the Note -- a little shorter -- is centred on it.
    move_to(want[0] + p(3), want[1] - p(4))
    lands(want, "a few pixels off, it clicks level with System, its gap the Clock's")
    line = next((g for g in guides() if g[1] == s[1] and g[2] > g[3]), None)
    over = p(10)
    res.check("a line along the top edge joins the two", bool(line) and
              (line[0], line[0] + line[2]) == (want[0] - over, s[0] + s[2] + over), f"{guides()}")
    mid = (s[0] - gap // 2, s[1])

    def pixels(name):
        im = crop(qmp, tmp, name, (mid[0], mid[1] - p(5), mid[0] + 1, mid[1] + 1))
        return im.getpixel((0, p(5))), im.getpixel((0, 0))
    on, above = pixels("line")
    let_go()
    off, _ = pixels("noline")
    res.check("...and it is on the screen, in blue, between them", on != above and on != off and on[2] > on[0] + 40,
              f"on the line {on}, above it {above}, afterwards {off}")
    res.check("let go, it stays and the line goes", card()[:2] == list(want) and not guides(), f"{card()} {guides()}")
    saved = poll(lambda: (lambda t: f"x={want[0]}" in t and t)(dbg.tsh("cat /home/user/.config/desklets.conf") or ""), 5.0)
    res.check("...and the place is saved", bool(saved), dbg.tsh("cat /home/user/.config/desklets.conf"))

    # --- free: nothing within reach on either axis ---
    far = (s[0] - gap - n[2] - p(60), s[1] + p(50))
    move_to(*far)
    lands(far, "away from everything it is where the pointer put it")
    res.check("...with no line", guides() == [], f"{guides()}")
    let_go()

    # --- the centre ---
    cx = s[0] + (s[2] - n[2]) // 2
    move_to(cx - p(4), s[1] + p(50))
    lands((cx,), "it centres on System")
    res.check("...with a line down the middle", any(g[3] > g[2] for g in guides()), f"{guides()}")
    let_go()

    # --- Alt: free where it snapped ---
    off_by = (want[0] + p(3), want[1] - p(4))
    try:
        qmp.key_down("alt")
        alt = True
    except Exception as e:   # a bare-metal machine's console cannot hold a key
        print(f"  SKIP  Alt: {e}")
        alt = False
    if alt:
        move_to(*off_by)
        lands(off_by, "with Alt held it is free")
        res.check("...and has no line", guides() == [], f"{guides()}")
        qmp.key_up("alt")
        lands(want, "Alt let go with the button down, it snaps")
        let_go()
    else:
        move_to(*off_by)
        let_go()

    # --- resize ---
    n = card()
    hold(1, 0, s[1] + s[3] - n[1] - n[3] + p(5))
    ok = poll(lambda: card()[1] + card()[3] == s[1] + s[3], 5.0)
    res.check("resized, its bottom clicks level with System's", bool(ok), f"{card()} beside {s}")
    res.check("...with a line along it", any(g[1] + g[3] == s[1] + s[3] and g[0] < n[0] and g[2] > s[2] for g in guides()),
              f"{guides()}")
    let_go()
    res.check("let go, the size stays and the line goes", card()[1] + card()[3] == s[1] + s[3] and not guides(),
              f"{card()} {guides()}")
    move_to(far[0] - p(60), far[1])   # its right edge free of System's side
    let_go()
    n = card()
    hold(1, s[2] - n[2] - p(4), 0)
    res.check("its width clicks to System's", bool(poll(lambda: card()[2] == s[2], 5.0)), f"{card()} beside {s}")
    res.check("...with a line along both", len([g for g in guides() if g[2] == s[2]]) == 2, f"{guides()}")
    let_go()
    if alt:
        qmp.key_down("alt")
        n = card()
        hold(1, -p(5), 0)
        res.check("with Alt held a resize is free", bool(poll(lambda: card()[2] == n[2] - p(5), 5.0)) and not guides(),
                  f"{n} to {card()}, {guides()}")
        qmp.key_up("alt")
        let_go()

    # --- a click on Resize, the hand not quite still ---
    n = card()
    hold(1, s[2] + p(5) - n[2], 0)   # 5 px wider than System: free, or pulled to it
    poll(lambda: card()[2] != n[2], 5.0)
    qmp.mouse_up()
    dbg.settle()
    if card()[2] == s[2]:            # pulled: so leave it a few pixels off with the keyless way
        hold(1, p(12), 0)
        poll(lambda: card()[2] == s[2] + p(12), 5.0)
        let_go()
    n = card()
    res.check("the Note is left wider than System, by less than a click should close", n[2] != s[2], f"{n} {s}")
    hold(1, -1, 0)
    dbg.settle()
    res.check("a click on Resize that moved a pixel pulls nothing into line",
              abs(card()[2] - n[2]) <= 1 and not guides(), f"{n} to {card()}, {guides()}")
    let_go()

    # --- the margins: the screen's right edge, and the taskbar ---
    # THE CLOCK, BY ITS CARD: held by the Move button beside it, a card near an
    # edge runs ahead of the pointer to reach it (usnap_reach()).
    bar = next((y for y in range(sh // 2, sh) if dbg.probe(sw // 2, y).get("overlay") == "taskbar"), sh)
    res.check("the taskbar is found along the bottom", bar < sh, f"{bar} of {sh}")
    c = card(clock)
    right, low = sw - p(16) - c[2], bar - p(16) - c[3]
    dbg.warp_cursor(qmp, c[0] + p(40), c[1] + p(30))
    qmp.mouse_down()
    poll(lambda: dbg.state().get("dragging", -1) >= 0, 5.0)
    dbg.warp_cursor(qmp, right + p(5) + p(40), low - p(6) + p(30))
    ok = poll(lambda: card(clock)[:2] == [right, low], 5.0)
    res.check("in the corner it keeps the margin, clear of the taskbar", bool(ok),
              f"wanted {(right, low)}: {card(clock)}, guides {guides()}")
    let_go()

    # --- it keeps up ---
    # PACED BY THE COMPOSITOR, as a mouse reports, and NOTHING ASKED OF THE
    # MACHINE WHILE IT RUNS: a console command takes 0.3 s on a real one.
    x, y = strip_btn(0)
    c0, steps, hz, dx, dy = card(), 120, 60, -p(400), p(60)
    count = lambda: max(d["present"] for d in desklets(dbg))   # noqa: E731 -- every desklet's frames
    t0 = time.monotonic()
    p1, f1 = count(), dbg.frame_clock()["presents"]
    asking = (time.monotonic() - t0) / 2
    t0 = time.monotonic()
    dbg.send(f"gui drag {x} {y} {x + dx} {y + dy} {steps} {hz}")
    time.sleep(steps / hz)   # sleep-ok: the drag's own length
    there = poll(lambda: max(abs(card()[0] - c0[0] - dx), abs(card()[1] - c0[1] - dy)) <= p(8), 10.0, step=0.01)
    took = time.monotonic() - t0
    shown, drew, held = dbg.frame_clock()["presents"] - f1, count() - p1, time.monotonic() - t0
    let_go()
    late = took - steps / hz
    # A FRAME A STEP IS KEEPING UP TOO: on a busy host the frames are slow and
    # the steps wait for them, and the card is under the pointer in each. One
    # that fell behind lands frames after the last step.
    res.check("a drag of 120 steps in two seconds keeps up",
              bool(there) and (late < 1.0 + 3 * asking or steps <= shown <= steps + 8),
              f"seen landed {late:.2f} s after its last step, {shown} frames, {asking:.2f} s a question")
    res.check("...a frame on the screen for most of its steps", shown >= steps // 2, f"{shown} frames, {steps} steps")
    # ONLY WHAT THEY DRAW ANYWAY: the Clock and System once a second each, the
    # Note's caret twice, and the press's own. A frame per motion would be 120.
    most = 4 * held + 6
    res.check("...and its host drawing nothing for it", drew <= most < steps, f"{drew} frames in {held:.1f} s")
    print(f"  drag: {shown} frames shown for {steps} steps at {hz} Hz, landed within {late * 1000:.0f} ms "
          f"({asking * 1000:.0f} ms a question), {drew} drawn by the host")
    layout_and_cover(dbg, qmp, res, clock, get, p, sw)


def layout_and_cover(dbg, qmp, res, clock, get, p, sw):
    """The Clock's strip when the taskbar takes its side, and the Clock at
    the screen's very edge under a maximized window."""
    def drag_clock(x, y):
        c = get(clock)["card"]
        dbg.warp_cursor(qmp, c[0] + p(40), c[1] + p(30))
        qmp.mouse_down()
        poll(lambda: dbg.state().get("dragging", -1) >= 0, 5.0)
        dbg.warp_cursor(qmp, max(0, x + p(40)), y + p(30))
        poll(lambda: abs(get(clock)["card"][0] - max(0, x)) <= 1, 5.0)
        qmp.mouse_up()
        poll(lambda: dbg.state().get("dragging", -1) < 0, 5.0)
        dbg.settle()

    def strip_clear():
        d = get(clock)
        left = d["card"][0] - d["x"] > p(10)
        x = d["x"] + p(25) if left else d["x"] + d["w"] - p(25)
        at = [dbg.probe(x, d["y"] + p(10) + b * p(36) + p(15)) for b in range(5)]
        return all((q.get("region"), q.get("overlay")) == ("content", "none") for q in at)

    w = get(clock)["card"][2]
    drag_clock(sw - p(50) - w, p(90))   # room for the strip on its right, and no more
    res.check("the Clock's strip is beside it, at the screen's right", strip_clear(), f"{get(clock)}")
    was = (dbg.tsh("config get desktop.taskbar.position") or "").split()
    was = next((v for v in was if v in ("bottom", "top", "left", "right")), "bottom")
    dbg.send("sh config set desktop.taskbar.position right")
    poll(lambda: dbg.probe(sw - 3, p(300)).get("overlay") == "taskbar", 10.0)
    res.check("the taskbar moved there, the strip makes way for it", bool(poll(strip_clear, 5.0)), f"{get(clock)}")
    dbg.send(f"sh config set desktop.taskbar.position {was}")
    poll(lambda: dbg.probe(sw - 3, p(300)).get("overlay") != "taskbar", 10.0)
    dbg.settle()

    drag_clock(-p(200), p(90))
    res.check("the Clock is at the screen's very edge", get(clock)["card"][0] == 0, f"{get(clock)}")
    dbg.open_app("Notepad")
    np = lambda: next((v for v in dbg.windows() if (v.get("icon") or {}).get("name") == "notepad"), None)   # noqa: E731
    poll(np, 15.0)
    dbg.settle()
    v = np()
    dbg.rclick(v["x"] + v["w"] // 2, v["y"] + p(8))
    row = poll(lambda: dbg.ctxmenu_row("Maximize"), 5.0)
    if row:
        dbg.click(*row)
    up = poll(lambda: np()["state"] == "maximized", 5.0)
    res.check("under a maximized window it is told it is out of sight", bool(up) and
              bool(poll(lambda: get(clock)["suspended"], 5.0)), f"maximized={bool(up)} {get(clock)}")
    dbg.send(f"gui close {np()['z']}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true", help="the VM already shows the desktop")
    ap.add_argument("--keep", metavar="DIR", help="keep the screenshots in DIR")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "desklets_snap_test")

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    res = Results()
    print("desklets_snap_test: checks")
    try:
        if args.keep:
            run(dbg, qmp, res, args.keep)
        else:
            with tempfile.TemporaryDirectory() as tmp:
                run(dbg, qmp, res, tmp)
    finally:
        dbg.close()
        qmp.close()
    print(f"\ndesklets_snap_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print("  FAILED:", f)
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
