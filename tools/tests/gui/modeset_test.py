#!/usr/bin/env python3
"""A runtime resolution change under a live desktop.

WHAT IS UNDER TEST
------------------
`config set resolution WxH` (kernel/lib/display_config.c) runs
screen_set_mode() (kernel/core/screen.c): the display driver sets the
mode, gfx and the console re-plumb, the compositor's framebuffer grant
is re-mapped, and WIN_EV_SCREEN makes the desktop re-lay out. Every
QEMU adapter can do it (bochs is the default `-vga std`), so this runs
in the ordinary suite.

WHAT IT ASSERTS, AND THE ORACLE
-------------------------------
1. THE DEVICE AGREES. A QMP screendump's own pixel size is QEMU's
   scanout geometry -- measured at the device, not read back from the
   guest -- and it must equal both the requested mode and what
   `gui state` believes. The two disagreeing is exactly the stale
   gfx_width() bug this work replaces.
2. THE DESKTOP STILL DRAWS AND STILL RESPONDS at the new size: the
   Start menu opens and paints (pixels change), a window can be
   maximized and its frame fills the NEW screen, and the far corner --
   outside the old mode entirely -- carries the window's pixels.
3. IT COMES BACK: the original mode is restored the same way, and the
   setting reads back through the hardware (`config get`).
4. A MODE THE DRIVER DOES NOT LIST IS REFUSED, and the screen is
   untouched by the refusal. So is a refresh rate, with its reason, on a
   display that has only one.
5. AN ICON SAVED OFF A SMALLER SCREEN IS PULLED IN, NOT MOVED: one
   dragged to the far-right column is on screen at SMALL (the old
   desktop drew it past the edge -- the ASUS at 800x600, 2026-11-23),
   its line in the person's desktop.conf is unchanged (users D3b2a: the
   cells are the person's, ~/.config/desktop.conf), and back at the boot mode
   it is where it was dragged. The drag is undone at the end.

6. THE SCREEN FLIPS WHERE THREE BUFFERS FIT: `gui fb` counts three and a
   flip per present at the boot mode, one at a TARGET too large for the
   adapter's 16 MiB, and three again after it. With one, every frame is
   copied into the picture being shown, and a refresh in the middle of it
   shows half of each (the Calculator's Basic/Scientific "blink").

The setting is restored at the end, and its /etc value with it: a
stored resolution is applied at the next boot, so a tool that left one
behind would change the machine for every later boot.

Usage (the VM must already be up):

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/modeset_test.py
    python3 tools/lib/vm.py stop
"""

RUNNER = {"covers": "a runtime resolution change: device, desktop and setting agree"}


import argparse
import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui, USER_CONFIG   # noqa: E402
from qmp_test import QMPSession                        # noqa: E402
import port_guard  # noqa: E402
from harness import Results, poll  # noqa: E402

DEFAULT_SOCK = ".vm.serial"
TARGET = (1600, 900)



_res = Results()
check = _res.check
checks = _res.rows


def shot_size(qmp, path):
    from PIL import Image
    qmp.stable_pixels(path)
    return Image.open(path).size


def screen(dbg):
    s = dbg.state()["screen"]
    return (s["w"], s["h"])


def set_res(dbg, w, h):
    reply = (dbg.send(f"sh config set resolution {w}x{h}") or "")
    time.sleep(1.0)
    dbg.settle()
    return reply


def flips(dbg, name):
    """How many buffers `gui fb` counts is how many fit, and presents flip or do not with it."""
    w, h = screen(dbg)
    want = 3 if 3 * w * h * 4 <= 16 << 20 else 1
    a = dbg.json("gui fb --json")
    dbg.send("gui present full on")    # each asks for a frame
    dbg.settle()
    dbg.send("gui present full off")
    b = poll(lambda: (lambda f: f if f["presents"] > a["presents"] else None)(dbg.json("gui fb --json")), 10) or a
    shown, flipped = b["presents"] - a["presents"], b["flips"] - a["flips"]
    check(f"{name}: {want} buffer(s) at {w}x{h}, and {'every' if want == 3 else 'no'} present flips",
          b["buffers"] == want and shown > 0 and flipped == (shown if want == 3 else 0),
          f"{b['buffers']} buffers, {flipped} flips in {shown} presents")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)   # --instance N, or the legacy --sock/--qmp-port
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--logs", default=None, help="directory for screenshots")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "modeset_test")

    outdir = args.logs or tempfile.gettempdir()
    os.makedirs(outdir, exist_ok=True)
    shot = lambda n: os.path.abspath(os.path.join(outdir, n))  # noqa: E731

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    print("runtime resolution change (config set resolution -> screen_set_mode)")

    orig = screen(dbg)
    dev0 = shot_size(qmp, shot("mode_before.png"))
    check("the device and the desktop agree on the boot mode", dev0 == orig,
          f"device {dev0} desktop {orig}")
    flips(dbg, "at boot")
    # A boot already at the target (a stored resolution from an earlier,
    # interrupted run) tests the other direction instead of skipping.
    target = TARGET if orig != TARGET else (1280, 720)
    try:
        run(dbg, qmp, shot, orig, target)
        offscreen_icons(dbg, orig)
    finally:
        # RESTORED WHATEVER HAPPENED: the value persists to /etc and is
        # applied at the next boot, so a tool that died mid-way would
        # change the machine for every later tool and every later boot.
        if screen(dbg) != orig:
            set_res(dbg, *orig)
    return report()


ORIG_W = [0]   # the boot mode's width, for fills()' outside-the-old-mode test


def maximize(dbg, win):
    """Maximize by LABEL from the title-bar context menu -- hires_test's
    helper, so nothing here measures the chrome. True when offered."""
    dbg.rclick(win["x"] + win["w"] // 2, win["y"] + 6)
    dbg.settle()
    row = dbg.ctxmenu_row("Maximize")
    if row is None:
        return False
    dbg.click(*row)
    dbg.settle(); time.sleep(1.0)
    return True


def fills(dbg, qmp, shot, name, title, TARGET):
    """The window titled `title` fills TARGET above the taskbar, and the far
    corner shows the CLIENT's pixels rather than the desktop's."""
    from PIL import Image
    m = next((w for w in dbg.windows() if w["title"] == title), None)
    tbh = dbg.state()["taskbar_h"]
    check(f"{name}: the frame fills the NEW screen",
          m is not None and m["w"] == TARGET[0] and m["h"] == TARGET[1] - tbh,
          str({k: m.get(k) for k in ("x", "y", "w", "h")}) if m else "no window")
    qmp.stable_pixels(shot(f"mode_{name}.png"))
    im = Image.open(shot(f"mode_{name}.png")).convert("RGB")
    # FAR RIGHT, mid-height: outside the old mode, so a window wearing new
    # chrome around a stale buffer shows WALLPAPER there. It must match the
    # window's own ground on the same row, a quarter in -- not merely differ
    # from the taskbar, which wallpaper does too.
    if m:
        c = m["content"]
        y = c["y"] + c["h"] // 2
        far = im.getpixel((c["x"] + c["w"] - 20, y))
        ref = im.getpixel((c["x"] + c["w"] // 4, y))
        check(f"{name}: the far right, outside the old mode, carries the client's pixels",
              c["x"] + c["w"] - 20 >= ORIG_W[0] and far == ref, f"far {far} ref {ref} at y {y}")


def run(dbg, qmp, shot, orig, TARGET):
    ORIG_W[0] = orig[0]

    # A window MAXIMIZED BEFORE the change must follow it. The WM resizes
    # it before forwarding WIN_EV_SCREEN, so a client that bounded its
    # buffer by a cached screen size would ack the OLD one here.
    pre = None
    if TARGET[0] > orig[0]:
        dbg.open_app("Notepad")
        dbg.settle(); time.sleep(1.0)
        wins = dbg.windows()
        if check("Notepad opened at the boot mode", bool(wins), str(wins)[:80]):
            pre = wins[-1]["title"]
            check("...and maximized there", maximize(dbg, wins[-1]))

    # --- 1. the change, measured at the device -------------------------
    reply = set_res(dbg, *TARGET)
    dev1 = shot_size(qmp, shot("mode_after.png"))
    now = screen(dbg)
    check(f"the device shows {TARGET[0]}x{TARGET[1]}", dev1 == TARGET, f"device {dev1}")
    check("...and the desktop believes the same", now == TARGET, f"desktop {now}")
    flips(dbg, "after the change")
    stored = (dbg.send("sh config get resolution") or "").strip().splitlines()
    stored = next((ln.strip() for ln in stored if "x" in ln), "")
    check("...and the setting reads back through the hardware",
          stored == f"{TARGET[0]}x{TARGET[1]}", stored or reply.strip()[-80:])
    if pre:
        fills(dbg, qmp, shot, "premax", pre, TARGET)
        dbg.send(f"gui close {len(dbg.windows()) - 1}")
        dbg.settle(); time.sleep(0.5)

    # --- 2. the desktop still draws and responds -----------------------
    tb = dbg.json("gui taskbar --json")["start"]
    before = qmp.stable_pixels(shot("mode_menu_closed.png"))
    dbg.send(f"gui click {tb['cx']} {tb['cy']}")
    dbg.settle(); time.sleep(0.4)
    opened = qmp.stable_pixels(shot("mode_menu_open.png"))
    check("the Start menu opens at the new size",
          dbg.json("gui state --json")["overlays"]["start_menu"] is True)
    check("...and it is PAINTED", opened != before)
    dbg.send(f"gui click {tb['cx']} {tb['cy']}")
    dbg.settle(); time.sleep(0.3)

    dbg.open_app("Notepad")
    dbg.settle(); time.sleep(1.0)
    wins = dbg.windows()   # the newest window is last, as hires_test.py reads it
    if check("Notepad opened at the new size", bool(wins), str(wins)[:80]):
        win = wins[-1]
        # THE APP CLOSED NOTHING YET, BUT IT LAST SAVED MAXIMIZED (the first
        # Notepad, above), and a new window reopens in the state the app
        # last saved -- wm_geometry.c. Either way it must fill the new mode.
        if win.get("state") == "maximized":
            check("the second Notepad opens maximized, as the first was saved", True)
            fills(dbg, qmp, shot, "max", win["title"], TARGET)
        elif check("the title-bar context menu offers Maximize", maximize(dbg, win)):
            fills(dbg, qmp, shot, "max", win["title"], TARGET)
        dbg.send(f"gui close {len(dbg.windows()) - 1}")   # by index, newest last
        dbg.settle(); time.sleep(0.5)

    # --- 3. a refusal leaves the screen alone ---------------------------
    reply = (dbg.send("sh config set resolution 777x555") or "")
    time.sleep(0.5)
    check("an unlisted mode is refused", "exit 1" in reply or "refus" in reply.lower()
          or "invalid" in reply.lower(), reply.strip().replace("\r", " ")[-100:])
    check("...and the screen is untouched", screen(dbg) == TARGET and
          shot_size(qmp, shot("mode_refused.png")) == TARGET)

    # No QEMU adapter has a choice of refresh rate: the row says so, and why.
    # Setting one is the nvidia-display driver's, tried on the CRT itself.
    reply = dbg.send("sh config set refresh_rate 60") or ""
    check("a refresh rate is refused with its reason where the display has one",
          "one refresh rate" in reply, reply.strip().replace("\r", " ")[-100:])

    # --- 4. and back ----------------------------------------------------
    set_res(dbg, *orig)
    dev2 = shot_size(qmp, shot("mode_back.png"))
    check("the boot mode is restored at the device", dev2 == orig, f"device {dev2}")
    check("...and in the desktop", screen(dbg) == orig, str(screen(dbg)))


SMALL = (800, 600)
DESKTOP_CONF = f"{USER_CONFIG}/desktop.conf"   # the icons' cells, the person's (users D3b2a)


def desktop_icons(dbg):
    return {i["name"]: i for i in dbg.desktop()["icons"]}


def conf_line(dbg, key):
    conf = dbg.send(f"sh cat {DESKTOP_CONF}") or ""
    return next((ln.strip() for ln in conf.splitlines() if ln.strip().startswith(key + "=")), None)


def offscreen_icons(dbg, orig):
    # --- 5. an icon past a smaller screen's edge ---------------------------
    name, key = "Notepad", "file:notepad.desktop"
    icons = desktop_icons(dbg)
    if not check(f"the desktop shows {name}", name in icons, str(list(icons))[:120]):
        return
    home = icons[name]
    # THE FILE PUT BACK AFTER, not just the icon: a drag saves a cell, and a
    # Notepad that had none would leave pinned for every later tool.
    reply = (dbg.as_user(f"cp {DESKTOP_CONF} /tmp/modeset_desktop.conf") or "").lower()
    had_conf = "no such" not in reply and "exit 1" not in reply
    far_x = orig[0] - home["w"] // 2 - 4          # the last column at the boot mode
    dbg.drag(home["x"] + home["w"] // 2, home["y"] + home["h"] // 3,
             far_x, home["y"] + home["h"] // 3, steps=16)
    far = poll(lambda: (lambda i: i if i and i["x"] + i["w"] > SMALL[0] else None)(
        desktop_icons(dbg).get(name)), 5) or {}
    saved = conf_line(dbg, key)
    try:
        if not check("dragged to the far-right column, past the small mode's width",
                     far.get("x", 0) + far.get("w", 0) > SMALL[0] and saved,
                     f"{far} conf {saved}"):
            return
        set_res(dbg, *SMALL)
        if not check(f"the desktop is at {SMALL[0]}x{SMALL[1]}", screen(dbg) == SMALL,
                     str(screen(dbg))):
            return
        def fits(i):
            return bool(i) and i["x"] >= 0 and i["x"] + i["w"] <= SMALL[0] \
                and i["y"] + i["h"] <= SMALL[1]
        # The desktop re-reads its cells on its next frame after the change.
        poll(lambda: fits(desktop_icons(dbg).get(name)), 5)
        now = desktop_icons(dbg)
        got = now.get(name) or {}
        check("the icon is pulled onto the smaller screen", fits(got), str(got))
        cells = [(i["x"], i["y"]) for i in now.values()]
        check("...into a cell no other icon has", len(cells) == len(set(cells)), str(cells))
        check("...and its saved cell is kept", conf_line(dbg, key) == saved,
              f"{conf_line(dbg, key)} vs {saved}")
        set_res(dbg, *orig)
        back = poll(lambda: (lambda i: i if i and (i["x"], i["y"]) == (far.get("x"), far.get("y"))
                             else None)(desktop_icons(dbg).get(name)), 5) \
            or desktop_icons(dbg).get(name) or {}
        check("back at the boot mode it is where it was dragged",
              (back.get("x"), back.get("y")) == (far.get("x"), far.get("y")),
              f"{back} vs {far}")
    finally:
        if screen(dbg) != orig:
            set_res(dbg, *orig)
        cur = desktop_icons(dbg).get(name)
        if cur:
            dbg.drag(cur["x"] + cur["w"] // 2, cur["y"] + cur["h"] // 3,
                     home["x"] + home["w"] // 2, home["y"] + home["h"] // 3, steps=16)
            poll(lambda: (desktop_icons(dbg).get(name) or {}).get("x") == home["x"], 5)
        dbg.as_user(f"cp /tmp/modeset_desktop.conf {DESKTOP_CONF}" if had_conf
                    else f"rm {DESKTOP_CONF}")


def report():
    passed = sum(1 for _, ok, _ in checks if ok)
    print(f"\nmodeset_test: {passed} passed, {len(checks) - passed} failed")
    return 0 if passed == len(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
