#!/usr/bin/env python3
"""Show desktop and the taskbar's keys: Super+D and the strip past the clock,
Super+1..9, the numbers while Super is held, and Super+A and Super+N.

  * SUPER+D minimizes every window on the taskbar, and Super+D again brings
    back exactly those, with the one that had the focus focused again.
  * A WINDOW SHOWN IN BETWEEN (one opened after it) makes the next Super+D
    show the desktop afresh rather than bring the old set back.
  * THE STRIP is at the panel's right end, clear of the tray, and a click on
    it does what Super+D does.
  * SUPER+1 starts the first pin (File Manager); Super+<its number> on a
    window's button gives that window the focus.
  * HOLDING SUPER numbers the buttons -- drawn, read as the accent's pixels
    on the first one -- and they are gone once Super comes up.
  * SUPER+A opens Quick Settings and SUPER+N the notifications card, each
    closed by its key again; either swaps for the other; with Quick
    Settings ungrouped (desktop.tray.quick off) Super+A opens nothing.

Positive controls (2026-12-15): wm_show_desktop_toggle() never restoring
reddens the three "brings back" checks; taskbar_activate_nth() one button
off reddens both Super+N checks. Super+A opening while ungrouped, and
reopening on its second press, redden the last two (2026-12-16).
"""

RUNNER = {"name": "showdesk",
          "covers": "Show desktop (Super+D, the strip past the clock), Super+1..9 and its numbers, "
                      "Super+A and Super+N"}

import argparse
import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui          # noqa: E402
from qmp_test import QMPSession                        # noqa: E402
import port_guard  # noqa: E402
import harness  # noqa: E402
from harness import Results  # noqa: E402

KEY_SUPER = "0xf795"
KEY_ESC = "0x1b"
NOTEPAD = "/bin/wm/apps/notepad"
CALC = "/bin/wm/apps/calculator"


def listed(dbg):
    """The windows the taskbar lists, by app id, with their state."""
    return {w["app_id"]: w for w in dbg.windows() if not w.get("popup") and not w.get("dialog")}


def minimized(dbg, ids):
    ws = listed(dbg)
    return all(ws.get(i, {}).get("state") == "minimized" for i in ids)


def shown(dbg, ids):
    ws = listed(dbg)
    return all(i in ws and ws[i].get("state") != "minimized" for i in ids)


def focused(dbg):
    return next((w["app_id"] for w in dbg.windows() if w.get("focused")), None)


def super_key(dbg, ch):
    dbg.key(f"0x{ord(ch):x}", mods="super")


def strip_order(tb):
    """Every button, pins counted, in the order Super+N counts them."""
    items = [(p["x"], p["app_id"]) for p in tb.get("pins", []) if p.get("shown") and not p.get("running")]
    items += [(b["x"], b.get("app_id", "")) for b in tb.get("buttons", [])]
    return [a for _, a in sorted(items)]


def run(dbg, qmp, tmp, res):
    dbg.spawn(NOTEPAD, title="Untitled - Notepad")
    dbg.spawn(CALC, title="Calculator")
    dbg.settle()
    apps = ["notepad", "calculator"]
    before = focused(dbg)

    # --- Super+D, and again ---------------------------------------------
    super_key(dbg, "d")
    res.check("Super+D minimizes every window on the taskbar",
              harness.poll(lambda: minimized(dbg, apps), 5), f"{listed(dbg)}")
    res.check("...and the taskbar says the desktop is showing",
              dbg.taskbar().get("show_desktop", {}).get("active") is True, f"{dbg.taskbar().get('show_desktop')}")
    super_key(dbg, "d")
    res.check("Super+D again brings back exactly those",
              harness.poll(lambda: shown(dbg, apps), 5), f"{listed(dbg)}")
    res.check("...with the one that had the focus focused again", focused(dbg) == before,
              f"{focused(dbg)} vs {before}")

    # --- a window shown in between ----------------------------------------
    super_key(dbg, "d")
    harness.poll(lambda: minimized(dbg, apps), 5)
    dbg.spawn(CALC, title="Calculator")   # a second Calculator: on screen now
    # The first answers a wait for the title, so the second is waited for by count.
    harness.poll(lambda: sum(w["app_id"] == "calculator" and w["state"] != "minimized" and w["first_frame"]["w"] > 0
                             for w in dbg.windows()) == 1, 15)
    dbg.settle()
    super_key(dbg, "d")
    ws = [w for w in dbg.windows() if w["app_id"] in apps]
    res.check("a window shown in between makes Super+D show the desktop afresh",
              ws and all(w["state"] == "minimized" for w in ws), f"{[(w['app_id'], w['state']) for w in ws]}")

    # --- the strip ----------------------------------------------------------
    tb = dbg.taskbar()
    sd = tb.get("show_desktop") or {}
    panel = tb.get("panel", {})
    res.check("the strip is at the panel's right end, clear of the tray",
              sd and sd["x"] + sd["w"] == panel.get("x", 0) + panel.get("w", 0)
              and tb.get("tray_x", 1 << 30) < sd["x"], f"strip {sd}, panel {panel}, tray_x {tb.get('tray_x')}")
    if sd:
        # What the last gesture took down was the one window shown in
        # between: the click brings back that one, as Super+D would.
        def up():
            return [w for w in dbg.windows() if w["app_id"] in apps and w["state"] != "minimized"]
        dbg.click(sd["cx"], sd["cy"])
        back = harness.poll(lambda: up() or None, 5) or []
        res.check("a click on it brings back what the last gesture took down, as Super+D does",
                  [w["app_id"] for w in back] == ["calculator"], f"{[(w['app_id'], w['state']) for w in back]}")
        dbg.click(sd["cx"], sd["cy"])
        res.check("...and a second click shows the desktop",
                  harness.poll(lambda: not up(), 5), f"{[(w['app_id'], w['state']) for w in up()]}")

    # --- Super+N ------------------------------------------------------------
    order = strip_order(dbg.taskbar())
    if "notepad" in order:
        super_key(dbg, str(order.index("notepad") + 1))
        res.check("Super+N gives the Nth button's window the focus",
                  harness.poll(lambda: focused(dbg) == "notepad", 5), f"order {order}, focused {focused(dbg)}")
    else:
        res.check("Super+N gives the Nth button's window the focus", False, f"no notepad in {order}")
    first = order[0] if order else None
    super_key(dbg, "1")
    res.check(f"Super+1 starts the first pin ({first})",
              first == "files" and harness.poll(lambda: "files" in listed(dbg), 15),
              f"order {order}, windows {list(listed(dbg))}")

    # --- the numbers while Super is held -------------------------------------
    dbg.key(KEY_SUPER)
    nums = harness.poll(lambda: dbg.taskbar().get("numbers") or None, 5)
    shot = os.path.join(tmp, "numbers.png")
    qmp.screenshot(shot)
    # THE STRIP'S OWN ACCENT, from the focused button's underline: the
    # taskbar's palette is not the windows' (lighter on the dark strip).
    ok_px, seen = False, None
    tb = dbg.taskbar()
    lit = next((b for b in tb.get("buttons", []) if b.get("app_id") == focused(dbg)), None)
    if nums and lit:
        from PIL import Image
        im = Image.open(shot).convert("RGB")
        ref = im.getpixel((lit["x"] + lit["w"] // 2, tb["btn_y"] + tb["btn_h"] - 2))
        n = nums[0]
        seen = (im.getpixel((n["x"] + 2, n["y"] + n["h"] // 2)), ref)
        ok_px = all(abs(seen[0][c] - ref[c]) <= 12 for c in range(3)) and ref != im.getpixel((2, tb["btn_y"]))
    res.check("holding Super numbers the buttons, from 1",
              bool(nums) and [n["n"] for n in nums][:2] == [1, 2], f"{nums}")
    res.check("...drawn in the accent", ok_px, f"badge vs underline {seen}, {nums[:1] if nums else None}")
    dbg.key(KEY_SUPER, mods="up")
    res.check("...and gone once Super comes up", not dbg.taskbar().get("numbers"),
              f"{dbg.taskbar().get('numbers')}")
    if dbg.menu().get("open"):   # an unused Super's release opens Start, as on Windows
        dbg.key(KEY_ESC)

    # --- Super+A and Super+N -------------------------------------------------
    def up():
        o = dbg.state()["overlays"]
        return {n for n in ("quick", "calendar") if o.get(n)}

    super_key(dbg, "a")
    res.check("Super+A opens Quick Settings", harness.poll(lambda: up() == {"quick"}, 5), f"{up()}")
    super_key(dbg, "n")
    res.check("Super+N swaps it for the notifications card", harness.poll(lambda: up() == {"calendar"}, 5),
              f"{up()}")
    super_key(dbg, "n")
    res.check("...and Super+N again closes it", harness.poll(lambda: not up(), 5), f"{up()}")
    super_key(dbg, "a")
    super_key(dbg, "a")
    res.check("Super+A twice leaves Quick Settings closed", harness.poll(lambda: not up(), 5), f"{up()}")
    dbg.send("sh config set desktop.tray.quick off")
    dbg.settle()
    super_key(dbg, "a")
    dbg.settle()
    res.check("with Quick Settings ungrouped, Super+A opens nothing", not up(), f"{up()}")
    dbg.send("sh config set desktop.tray.quick on")   # the default, as gui_regress's fresh image has it
    dbg.settle()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--tmp", default=None)
    args = ap.parse_args()
    port_guard.resolve_instance(args, "showdesk_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    tmp = args.tmp or tempfile.mkdtemp(prefix="showdesk-")
    try:
        run(dbg, qmp, tmp, res)
    finally:
        dbg.close()
    print(f"\nshowdesk_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print(f"  FAILED: {f}")
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
