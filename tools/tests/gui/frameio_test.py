#!/usr/bin/env python3
"""The desktop's thread makes no filesystem call: config, icons, the
wallpaper, launches and the desktop folder are the worker's, the frame swaps.

WHAT IS UNDER TEST
------------------
toywm's config pollers re-read their settings whenever /etc or a setting
changes, an app-list reload used to drop the icon cache, and a new
wallpaper was decoded inside the frame -- each read able to wait out the
disk and the root volume's lock (a 2.15 s frame on the ASUS). Now a
change is published to the pollers only after the worker has re-read the
cached config files (wm_watch.c), an app list arrives with its icons
decoded (wm_apps_worker.c), and the wallpaper decodes on the worker while
the old one stays up (desktop.c).

Counted, not timed: `gui frameio` reports the config files the WM's OWN
thread read from disk and the icons icon_get() decoded itself. Each check
first proves the change reached the code (a refresh ran and read files, a
new entry loaded, the new wallpaper is the one shown), so "nothing was read
on the frame" cannot pass because nothing happened.

THE TOUR counts with the kernel's io watch (PR_SET_IOWATCH, `fs_calls`):
every take of a mount's lock by the WM's thread, whatever made it -- a
library's read, a spawn, a page fault. It must stay where it was across an
app launched, dragged and closed, a desktop file come and gone, a setting
flipped and back, and the Start menu.

THE FIRST LOCK, before anything else locks this WM: Super+L's lock screen
and a screensaver's end make no filesystem call either, and the lock
screen's hero clock face was built on the worker, not by the draw, as was
its blurred wallpaper.

Usage (the VM must already be up):

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/frameio_test.py
    python3 tools/lib/vm.py stop
"""

RUNNER = {"name": "frameio", "covers": "no filesystem call on the WM's thread: config, icons, wallpaper, launches, the desktop folder, the first lock"}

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
from gui_flow import START_BTN  # noqa: E402

ENTRY = "/usr/wm/applications/zzframeio.desktop"
PROBE_CONF = "/etc/frameio_probe.conf"

_res = Results()
check = _res.check


def frameio(dbg):
    return dbg.json("gui frameio")


def wait_refresh(dbg, before, timeout=20.0):
    """Until a refresh newer than `before` has been PUBLISHED and the
    worker is idle -- settle() alone says the frame is drawn, not that a
    publish happened."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        dbg.settle()
        f = frameio(dbg)
        if f["refreshes"] > before["refreshes"] and f["pending"] == 0:
            return f
        time.sleep(0.2)   # sleep-ok: a guest-side counter, polled
    return frameio(dbg)


def settings_check(dbg):
    # A warm-up change first: a poller asking for a file the cache has
    # never held reads it once, which is the cold start, not a refresh.
    dbg.send(f"sh write {PROBE_CONF} warm=1")
    wait_refresh(dbg, frameio(dbg))
    dbg.send("sh config set desktop.wallpaper.mode fit")
    wait_refresh(dbg, frameio(dbg))

    # 1. An unrelated /etc write: every config poller re-runs.
    f0 = frameio(dbg)
    dbg.send(f"sh write {PROBE_CONF} probe=2")
    f1 = wait_refresh(dbg, f0)
    check("an /etc write publishes a refresh", f1["refreshes"] > f0["refreshes"],
          f"{f0['refreshes']} -> {f1['refreshes']}")
    check("...which re-read cached files on the worker", f1["refresh_read"] > 0,
          f"{f1['refresh_read']} files, {f1['conf_cached']} cached")
    check("...and the WM's thread read no config file",
          f1["conf_reads"] == f0["conf_reads"], f"{f1['conf_reads'] - f0['conf_reads']} read")

    # 2. A setting the WM itself reads, back to its default.
    f0 = frameio(dbg)
    dbg.send("sh config set desktop.wallpaper.mode fill")
    f1 = wait_refresh(dbg, f0)
    check("a setting change publishes a refresh", f1["refreshes"] > f0["refreshes"])
    check("...and the WM's thread read no config file for it",
          f1["conf_reads"] == f0["conf_reads"], f"{f1['conf_reads'] - f0['conf_reads']} read")
    dbg.send(f"sh rm {PROBE_CONF}")


def desktop_names(dbg):
    return [i["name"] for i in dbg.json("gui icons --json").get("icons", [])]


def wait_for(what, timeout=20.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if what():
            return True
        time.sleep(0.3)   # sleep-ok: a guest-side change, polled
    return what()


def watch_tour_check(dbg):
    """NO filesystem call on the WM's thread across a tour of the desktop:
    the kernel's io watch (PR_SET_IOWATCH) counts every take of a mount's
    lock, whatever made it -- a library call, a page fault, a spawn. Each
    step first proves it happened, so zero cannot mean nothing ran."""
    dbg.settle()
    f0 = frameio(dbg)
    if not check("the io watch is on for the WM's thread", f0.get("fs_calls", -1) >= 0,
                 str(f0.get("fs_calls"))):
        return
    # 1. An app launched, its window dragged, closed: a spawn, a geometry
    #    save at the drag's end and at the close.
    dbg.open_app("Notepad")
    w = dbg.window("Untitled - Notepad") if wait_for(lambda: dbg.window("Untitled - Notepad")) else None
    check("tour: Notepad opened", w is not None)
    if w:
        x, y = w["x"] + 80, w["y"] + 10
        dbg.drag(x, y, x + 90, y + 60, steps=6)
        moved = dbg.window("Untitled - Notepad")
        check("tour: its window dragged", moved is not None and moved["x"] != w["x"],
              f"{w['x']} -> {moved and moved['x']}")
        check("tour: closed", dbg.close_window("Untitled - Notepad"))
    # 2. A file arriving on the desktop: listed (and parsed) on the worker.
    probe = "/home/user/Desktop/zzframeio.txt"
    dbg.as_user(f"printf 'x\\n' > {probe}")
    check("tour: a new desktop file is listed", wait_for(lambda: "zzframeio.txt" in desktop_names(dbg)))
    dbg.send(f"sh rm {probe}")
    check("tour: ...and goes when deleted", wait_for(lambda: "zzframeio.txt" not in desktop_names(dbg)))
    # 3. A setting the desktop reacts to, changed elsewhere and back.
    dbg.send("sh config set desktop.show_trash off")
    check("tour: the Recycle Bin hides with its setting",
          wait_for(lambda: "Recycle Bin" not in desktop_names(dbg)))
    dbg.send("sh config set desktop.show_trash on")
    check("tour: ...and comes back", wait_for(lambda: "Recycle Bin" in desktop_names(dbg)))
    # 4. The Start menu, opened and closed.
    dbg.click(*START_BTN)
    check("tour: the Start menu opened", wait_for(lambda: dbg.menu().get("open")))
    dbg.click(*START_BTN)   # the button toggles; Esc closes nothing (gui-guidelines)
    check("tour: ...and closed", wait_for(lambda: not dbg.menu().get("open")))
    dbg.settle()
    f1 = frameio(dbg)
    check("...and the WM's thread made NO filesystem call through all of it",
          f1["fs_calls"] == f0["fs_calls"],
          f"{f1['fs_calls'] - f0['fs_calls']} call(s) -- `gui frameio trace on` and dmesg's "
          f"`iowatch:` lines name them")


def login_state(dbg):
    try:
        return dbg.json("gui login") or {}
    except (ValueError, OSError):
        return {}


def lock_check(dbg):
    """THE FIRST LOCK reads nothing on the WM's thread. Its account came from
    /etc/passwd and privd on the frame, and its hero-size clock face was
    rasterized there from the .ttf on first use -- the first screen-on's slow
    frame on the ASUS. Both are the worker's now (wm_login_prepare(),
    wm_fonts_prepare()). A face already made would pass by itself, so the
    counters must also show the worker built them and the lock's draw did not."""
    dbg.settle()
    f0 = frameio(dbg)
    if not check("the io watch is on for the WM's thread", f0.get("fs_calls", -1) >= 0, str(f0)):
        return
    check("the sized bold faces were built on the worker", f0.get("fonts_installed", 0) >= 1, str(f0))
    # THE PRECONDITION: the worker's blur exists before the lock. A slow guest
    # can still be making it when the test arrives, and the lock then shows
    # the plain slate until it is in -- as designed, and not what this asks.
    def backdrop_made():
        bd = login_state(dbg).get("backdrop", {})
        return bd.get("made", 0) >= 1 and not bd.get("making")
    if not check("the worker has made the lock's blurred wallpaper", wait_for(backdrop_made),
                 str(login_state(dbg).get("backdrop"))):
        return
    dbg.key("0x6c", mods="super")
    locked = wait_for(lambda: login_state(dbg).get("open") and login_state(dbg).get("mode") == "lock")
    if not check("lock: Super+L shows the lock screen", locked, str(login_state(dbg))[:160]):
        return
    # Its blurred wallpaper was made on the worker before the lock: the draw
    # would otherwise blur the whole screen in the lock's first frame
    # (~50 ms on the ASUS), or show the plain slate until the worker's is in.
    bd = login_state(dbg).get("backdrop", {})
    check("...over a blurred wallpaper the worker made before the lock",
          bd.get("at_open") == "ready" and bd.get("made", 0) >= 1, str(bd))
    dbg.settle()
    f1 = frameio(dbg)
    check("...drawn with no face rasterized by the draw", f1["fonts_inline"] == f0["fonts_inline"],
          f"{f1['fonts_inline'] - f0['fonts_inline']} built inline")
    check("...and no filesystem call on the WM's thread", f1["fs_calls"] == f0["fs_calls"],
          f"{f1['fs_calls'] - f0['fs_calls']} call(s) -- `gui frameio trace on` and dmesg name them")
    dbg.key("0x0a")   # the account has no password here: an empty Enter unlocks
    if not check("lock: ...and an empty Enter unlocks", wait_for(lambda: not login_state(dbg).get("open")),
                 str(login_state(dbg))[:160]):
        return   # every later check would be typing into the lock screen

    # The saver's end asks lock_on_resume() whether the account has a
    # password: answered by the worker when the saver started.
    dbg.send("sh config set desktop.screensaver.idle 10")   # the harness boots with none
    try:
        if not check("saver: configured", wait_for(lambda: (dbg.json("gui idle") or {}).get("minutes", 0) > 0)):
            return
        dbg.send("gui idle start")
        if not check("saver: it starts", wait_for(lambda: (dbg.json("gui idle") or {}).get("pid", 0) > 0)):
            return
        dbg.settle()
        f2 = frameio(dbg)
        dbg.key(ord("a"))
        check("saver: ...and a key ends it", wait_for(lambda: (dbg.json("gui idle") or {}).get("pid", 1) == 0))
        dbg.settle()
        f3 = frameio(dbg)
        check("...with no filesystem call on the WM's thread as it decides whether to lock",
              f3["fs_calls"] == f2["fs_calls"], f"{f3['fs_calls'] - f2['fs_calls']} call(s)")
        check("...and no lock: the account has no password", not login_state(dbg).get("open"),
              str(login_state(dbg))[:160])
    finally:
        dbg.send("sh config set desktop.screensaver.idle 0")


def wallpaper_check(dbg):
    first = frameio(dbg)["wallpaper"]
    other = "dusk" if first != "dusk" else "slate"
    dbg.send("gui watchdog 60")   # under a JPEG decode under TCG (~180 ms)
    dbg.logs(clear=True)
    dbg.send(f"sh config set desktop.wallpaper {other}")
    deadline = time.time() + 30
    while time.time() < deadline and frameio(dbg)["wallpaper"] != other:
        time.sleep(0.3)   # sleep-ok: the decode is a guest job, polled
    shown = frameio(dbg)["wallpaper"]
    check(f"the new wallpaper ({other}) is the one shown", shown == other, f"shown {shown!r}")
    lines = dbg.logs()
    took = [ln.strip() for ln in lines if f"desktop: wallpaper {other}" in ln]
    check("...decoded (the log names it)", bool(took), "; ".join(took)[:200])
    slow = [ln.strip() for ln in lines if "SLOW FRAME" in ln and "'wallpaper'" in ln]
    check("...and no frame was slow in 'wallpaper'", not slow, "; ".join(slow)[:300])
    dbg.send(f"sh config set desktop.wallpaper {first}")
    deadline = time.time() + 30
    while time.time() < deadline and frameio(dbg)["wallpaper"] != first:
        time.sleep(0.3)   # sleep-ok: as above
    dbg.send("gui watchdog 150")


def icons_check(dbg):
    def has(name):
        return any(name in ln for ln in dbg.send("gui apps").splitlines())

    name = "ZZ Frame IO probe"
    dbg.settle()
    f0 = frameio(dbg)
    dbg.send(f"sh write {ENTRY} Name={name}")
    dbg.send(f"sh append {ENTRY} Exec=/bin/wm/system/about")
    dbg.send(f"sh append {ENTRY} Icon=about")
    deadline = time.time() + 20
    while time.time() < deadline and not has(name):
        time.sleep(0.3)   # sleep-ok: the reload is debounced on the guest
    check("a new entry loads", has(name))
    dbg.settle()   # the install damages the whole desktop: every icon is drawn again
    f1 = frameio(dbg)
    check("...and the redrawn desktop decoded no icon on the WM's thread",
          f1["icon_decodes"] == f0["icon_decodes"], f"{f1['icon_decodes'] - f0['icon_decodes']} decoded")
    dbg.send(f"sh rm {ENTRY}")
    deadline = time.time() + 20
    while time.time() < deadline and has(name):
        time.sleep(0.3)   # sleep-ok: as above


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "frameio_test")
    if not args.in_gui:
        enter_gui(QMPSession(port=args.qmp_port), args.sock)
    dbg = DebugConsole(args.sock)
    print("frame I/O (config refresh, icons, wallpaper off the WM's thread)")
    f = frameio(dbg)
    if not check("`gui frameio` answers", "conf_reads" in f, str(f)[:200]):
        return _res.finish("frameio_test")
    lock_check(dbg)
    settings_check(dbg)
    icons_check(dbg)
    wallpaper_check(dbg)
    watch_tour_check(dbg)
    return _res.finish("frameio_test")


if __name__ == "__main__":
    sys.exit(main())
