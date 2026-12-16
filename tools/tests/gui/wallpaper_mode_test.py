#!/usr/bin/env python3
"""`desktop.wallpaper.mode`: does fit differ from fill, and is the
picture decoded only when it actually changes?

WHY THIS TOOL SETS A RESOLUTION, AND USES A PICTURE OF ITS OWN
--------------------------------------------------------------
It has to, or it measures nothing. At a matching aspect ratio
UIMG_FIT_CONTAIN and UIMG_FIT_COVER produce the SAME pixels -- so every
check of `wallpaper_mode` would pass whether the setting works or not.
This runs at 1024x768, and the stock pictures come in a 4:3 size too
(base/uwallpaper.h picks it), so fit and fill compare on `wpm_single`,
a copy of aurora's one 16:9 file with no sizes folder: there `fit`
letterboxes and `fill` crops. Check 1 asserts the premise; the 4:3
aurora asserts the other side -- picked, and nothing left to letterbox.

THE SIZE IS PICKED AGAIN AT A NEW RESOLUTION, and only a different
file decodes: aurora at 1024x768 must log its 1024x768.jpg, and the
single-file picture must decode nothing at 800x600.

WHAT IS UNDER TEST
------------------
`desktop_wall_reload()` (userland/apps/system/toywm/desktop_wallpaper.c) re-reads two settings on a
filesystem generation bump and re-fits or reloads the picture.
`uui_image_draw()` derives the drawn size from `fit` every frame and
rescales its own cache, so ONE decoded source serves either mode.

THE PAIR THAT MAKES THIS MEAN SOMETHING. Check 4 asserts a mode change
logs no decode, and on its own that passes just as well if the log line
were broken or the wallpaper never loaded at all. Check 6 changes the
NAME and requires a decode to appear, from the same log, in the same
run. Neither half is evidence without the other.

The round trip (check 5) is the other assertion a weaker version would
miss: `fit` then `fill` must restore the ORIGINAL bytes, which "the
pixels changed" cannot distinguish from "the pixels changed to
something else".

EVERY SETTING IS RESTORED, resolution included -- a tool that leaves one
changed changes the machine for every later tool (CLAUDE.md), and this
one changes the screen size.

Usage (the VM must already be up):

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/wallpaper_mode_test.py
    python3 tools/lib/vm.py stop
"""

RUNNER = {
    "name": "wallpaper",
    "covers": "fit vs fill, at a mode where they differ, and when the picture is decoded",
}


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

# 4:3 against the wallpapers' 16:9, and in display.c's mode list.
TARGET = (1024, 768)
TASKBAR_BAND = 60   # rows at the bottom to keep out of the wallpaper box



_res = Results()
check = _res.check
checks = _res.rows


def setting(dbg, key):
    """One setting's value, read through the kernel shell.

    `gui spawn /bin/config` would repaint the screen, and every check
    here compares captures -- the same reason imgview_test.py uses the
    kernel shell for this.
    """
    out = dbg.send(f"sh config get {key}") or ""
    for line in out.splitlines():
        line = line.strip()
        if line and "=" not in line and ":" not in line and " " not in line:
            return line
    return ""


def set_setting(dbg, key, value):
    dbg.set_setting(key, value)   # applied by the compositor, not a guessed pause


def screen_size(dbg):
    s = dbg.state()["screen"]
    return (s["w"], s["h"])


def set_res(dbg, w, h):
    dbg.send(f"sh config set resolution {w}x{h}")
    time.sleep(1.0)
    dbg.settle()


def decoded(dbg):
    """Did the WM decode a wallpaper since the last logs() call?

    desktop.c logs `desktop: wallpaper <name> WxH (<path>) mode <m> in N
    ticks` only after uimg_load() returns, so the line's presence IS the
    decode.
    """
    return [l.strip() for l in dbg.logs() if "desktop: wallpaper" in l and " in " in l]


def wait_decoded(dbg, what, timeout=10):
    """Every decode logged until one names `what`, or `timeout` passes."""
    seen = []

    def step():
        seen.extend(decoded(dbg))
        return any(what in l for l in seen)
    poll(step, timeout)
    return seen


SINGLE = "wpm_single"
SINGLE_PATH = f"/usr/share/wallpapers/{SINGLE}.jpg"


def wallpaper_box(w, h):
    """The wallpaper's own area. The taskbar is excluded because its
    clock ticks once a second and a box containing it can never settle."""
    return (0, 0, w, h - TASKBAR_BAND)


def taskbar_box(w, h):
    """A band of the taskbar that is chrome and nothing else.

    BOTH ENDS ARE EXCLUDED ON PURPOSE. The clock is at the right and
    ticks once a second, so a box containing it can never settle -- the
    same reason calendar_test.py keeps its panel box clear of it -- and
    the Start button at the left carries a hover and a flash state.
    What is left is the empty middle strip, which the wallpaper must
    not reach.
    """
    return (w // 4, h - TASKBAR_BAND // 2, w // 2, h - TASKBAR_BAND // 4)


def run(dbg, qmp, shot):
    # ESTABLISH the picture and the mode rather than inheriting whatever
    # the last tool left: wallpaper and wallpaper_mode both persist.
    dbg.logs()
    set_setting(dbg, "desktop.wallpaper", "aurora")
    set_setting(dbg, "desktop.wallpaper.mode", "fill")
    # ITS DECODE, not a pause: a slow guest photographed the old picture for
    # "fill" and the new one for "fit". The fresh image's default is another
    # picture, so the line comes; a hand run already on aurora waits it out.
    wait_decoded(dbg, "aurora", timeout=30)

    # --- 1. the premise: at 16:9 the two modes are INDISTINGUISHABLE --
    # Asserted, not assumed. If a future wallpaper or default mode makes
    # these differ, this tool's reason for changing the resolution is
    # gone and the next reader should be told so here.
    w, h = screen_size(dbg)
    same_fill = qmp.stable_pixels(shot("wpm_16x9_fill.png"), box=wallpaper_box(w, h))
    set_setting(dbg, "desktop.wallpaper.mode", "fit")
    same_fit = qmp.stable_pixels(shot("wpm_16x9_fit.png"), box=wallpaper_box(w, h))
    check("at the boot mode fit and fill are pixel-identical (why this tool sets a mode)",
          same_fill == same_fit, f"{w}x{h}")
    set_setting(dbg, "desktop.wallpaper.mode", "fill")

    # --- a new resolution picks the picture's size for it -------------
    dbg.logs()
    set_res(dbg, *TARGET)
    now = screen_size(dbg)
    if not check(f"the screen is {TARGET[0]}x{TARGET[1]}", now == TARGET, f"{now}"):
        return
    w, h = now
    wbox, tbox = wallpaper_box(w, h), taskbar_box(w, h)
    want = f"/usr/share/wallpapers/aurora/{w}x{h}.jpg"
    got = wait_decoded(dbg, want)
    check(f"at {w}x{h} aurora decodes its {w}x{h} size", any(want in l for l in got),
          "; ".join(got)[:110] or "no decode logged")
    four3_fill = qmp.stable_pixels(shot("wpm_4x3_fill.png"), box=wbox)
    set_setting(dbg, "desktop.wallpaper.mode", "fit")
    four3_fit = qmp.stable_pixels(shot("wpm_4x3_fit.png"), box=wbox)
    check("...drawn for the screen's shape, so fit has nothing to letterbox",
          four3_fit == four3_fill)

    # --- the real measurement, on a picture with no size for 4:3 -------
    set_setting(dbg, "desktop.wallpaper.mode", "fill")
    dbg.send(f"sh cp /usr/share/wallpapers/aurora.jpg {SINGLE_PATH}")
    dbg.logs()
    set_setting(dbg, "desktop.wallpaper", SINGLE)
    got = wait_decoded(dbg, SINGLE_PATH)
    if not check("a picture with no sizes folder decodes its one file",
                 any(SINGLE_PATH in l for l in got), "; ".join(got)[:110] or "no decode logged"):
        return
    fill = qmp.stable_pixels(shot("wpm_fill.png"), box=wbox)
    fill_tb = qmp.stable_pixels(shot("wpm_fill_tb.png"), box=tbox)

    # --- 2/3. fit differs from fill, and only in the wallpaper --------
    dbg.logs()   # clear, so `decoded()` sees only this change
    set_setting(dbg, "desktop.wallpaper.mode", "fit")
    time.sleep(1.2)
    dec_mode = decoded(dbg)
    fit = qmp.stable_pixels(shot("wpm_fit.png"), box=wbox)
    fit_tb = qmp.stable_pixels(shot("wpm_fit_tb.png"), box=tbox)
    check("fit renders differently from fill", fit != fill)
    check("...and the taskbar is untouched (the control)", fit_tb == fill_tb)

    # --- 4. a MODE change does not decode -----------------------------
    check("a mode change decodes nothing -- the same source serves both fits",
          not dec_mode, "; ".join(dec_mode)[:110])

    # --- 5. and it is reversible, byte for byte -----------------------
    set_setting(dbg, "desktop.wallpaper.mode", "fill")
    back = qmp.stable_pixels(shot("wpm_back.png"), box=wbox)
    check("fit -> fill restores the original pixels exactly", back == fill)

    # --- a new resolution, one file: nothing to decode -----------------
    # Paired with the aurora check above, which must see a decode from
    # the same kind of change.
    dbg.logs()
    set_res(dbg, 800, 600)
    redec = wait_decoded(dbg, SINGLE, timeout=3)
    check("a picture with one file is not decoded again at a new resolution",
          screen_size(dbg) == (800, 600) and not redec,
          f"{screen_size(dbg)}; " + "; ".join(redec)[:100])

    # --- 6. a NAME change DOES decode ---------------------------------
    # Without this, check 4 passes for a broken log line or an absent
    # wallpaper just as happily as for the behaviour it means to assert.
    dbg.logs()
    set_setting(dbg, "desktop.wallpaper", "dusk")
    time.sleep(1.2)
    dec_name = decoded(dbg)
    check("a NAME change DOES decode -- so check 4 is about the mode, not the log",
          bool(dec_name), "; ".join(dec_name)[:110] or "no decode logged")
    other = qmp.stable_pixels(shot("wpm_dusk.png"), box=wbox)
    check("...and the other wallpaper is a different picture", other != back)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--logs", default=None, help="directory for screenshots")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "wallpaper_mode_test")

    outdir = args.logs or tempfile.gettempdir()
    os.makedirs(outdir, exist_ok=True)
    shot = lambda n: os.path.abspath(os.path.join(outdir, n))  # noqa: E731

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    print("wallpaper_mode (fit vs fill, and when the picture is decoded)")

    orig_res = screen_size(dbg)
    orig_name = setting(dbg, "desktop.wallpaper")
    orig_mode = setting(dbg, "desktop.wallpaper.mode")
    try:
        run(dbg, qmp, shot)
    finally:
        # RESTORED WHATEVER HAPPENED -- all three persist to /etc, and
        # the resolution changes the screen every later tool sees.
        # Off wpm_single BEFORE it goes, to the stock default when the
        # original could not be read -- never a name with no file.
        set_setting(dbg, "desktop.wallpaper", orig_name if orig_name and orig_name != SINGLE else "lakeside")
        dbg.send(f"sh rm {SINGLE_PATH}")
        if orig_mode:
            set_setting(dbg, "desktop.wallpaper.mode", orig_mode)
        if screen_size(dbg) != orig_res:
            set_res(dbg, *orig_res)
    return report()


def report():
    passed = sum(1 for _, ok, _ in checks if ok)
    print(f"\nwallpaper_mode_test: {passed} passed, {len(checks) - passed} failed")
    return 0 if passed == len(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
