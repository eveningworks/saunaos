#!/usr/bin/env python3
"""A DOS game full screen in its own screen mode, and the desktop's back after it.

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/own_mode_test.py

WHAT IT CHECKS
--------------
A program in mode 13h (320x200), with `own_mode=always` -- Retro Launcher's
Options > Display, "Full screen in the game's own mode" -- since QEMU's
monitor says it is digital and Automatic is for a CRT:

  * Alt+Enter: the DEVICE shows 640x400 (a screendump's own size), the
    picture fills it, each swatch at twice its place;
  * another window has not moved and is told nothing of it;
  * leaving full screen, another window coming forward, and the program
    being killed each give the desktop's mode back, and coming forward
    again takes the game's anew;
  * what happens during the game is the desktop's: a window opened over it
    has its usual size, a taskbar made taller fits the maximized window to
    the desktop, a text console and a resolution set from it have their own
    mode, and a maximized game window comes back maximized;
  * the desktop killed with a mode borrowed: the next one has the desktop's,
    and with no next one the console does -- its exit taking no sleeping lock;
  * Automatic changes nothing here, and Never nothing anywhere.

What a broken version would still pass, and what stops it: a compositor
that drew 640x400 in a corner passes any check of the guest's own idea of
its size, so the size is QEMU's scanout; one that moved every window and
back passes a check afterwards, so they are asked for DURING too.

POSITIVE CONTROL: drop wm_screenmode_update()'s `!w->fullscreen` test --
"leaving full screen" goes red; have wm_screen_adopt() call
wm_layout_changed() -- "has not moved" does; drop win_role.c's
screen_return() -- the killed desktop's check does; have its compositor_gone()
call win_server_console_back() itself -- "no sleeping lock" does.
"""

RUNNER = {"covers": "a full-screen DOS game in its own screen mode, and the desktop's mode and windows after it"}

import argparse
import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
from harness import Results, poll               # noqa: E402
from modeset_test import maximize            # noqa: E402
from compositor_death_test import TOYWM_SVC     # noqa: E402
from dos16_window_test import CONF as PROG_CONFS, DAC13, DIR   # noqa: E402

PROG, TITLE = "vgademo.com", "VGADEMO.COM - DOS"
OTHER = "Notepad"
SMALL = (1024, 768)
CONF = "/home/user/.config/win16.conf"
PROG_CONF = PROG_CONFS.format(PROG)   # Alt+Enter is kept there, and would open the next run full screen

_res = Results()
check = _res.check


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--logs", default=None, help="directory for screenshots")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "own_mode_test")
    tmp = args.logs or tempfile.mkdtemp()
    os.makedirs(tmp, exist_ok=True)
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    path = os.path.join(tmp, "own_mode.png")

    def shot(stable=True):
        from PIL import Image
        qmp.screenshot(path, stable=stable)
        with Image.open(path) as im:
            return im.convert("RGB")

    def device():
        return shot(stable=False).size

    def rect(title):
        w = dbg.window(title)
        return tuple(w[k] for k in ("x", "y", "w", "h")) if w else None

    def state(title):
        w = dbg.window(title)
        return w.get("state") if w else None

    def setting(word):
        dbg.as_user(f"printf 'own_mode={word}\\n' > {CONF}")

    def start():
        dbg.as_user(f"rm -f {PROG_CONF}")
        win = dbg.spawn(f"/bin/w16 {DIR}/{PROG}", TITLE)
        dbg.settle()
        return win is not None

    def desktop_pid():
        ps = dbg.send("sh ps") or ""
        return next((ln.split()[0] for ln in ps.splitlines() if ln.split() and ln.split()[-1] == "toywm"), None)

    dbg.as_user("mkdir -p $HOME/.config")
    kept = dbg.as_user(f"cat {CONF}") or ""
    print("a game's own screen mode (own_mode, WIN_REQ_SCREEN_MODE)")
    try:
        desk = device()
        setting("always")
        dbg.open_app(OTHER)
        dbg.wait_window(OTHER)
        dbg.settle()
        other = next(w["title"] for w in dbg.windows() if OTHER in w["title"])
        # MAXIMIZED: a desktop laid out anew for 640x400 resizes it, where one
        # left at its first place would have been let stand.
        maximize(dbg, dbg.window(other))
        at = rect(other)
        if not check("a DOS program in mode 13h opens beside Notepad", start() and at is not None, str(at)):
            return _res.finish("own_mode_test")

        def full(on):
            qmp.combo(["alt", "ret"])
            return poll(lambda: (state(TITLE) == "fullscreen") == on, 10)

        full(True)
        got = poll(lambda: device() == (640, 400), 15)
        check("full screen, the device shows the game's 640x400", got, f"device {device()}, desktop {desk}")
        dbg.warp_cursor(qmp, 2, 2)

        def wrong():
            im = shot()
            return [i for i, want in DAC13.items()
                    if "%02x%02x%02x" % im.getpixel((((i % 16) * 20 + 10) * 2, ((i // 16) * 12 + 6) * 2)) != want]
        poll(lambda: not wrong(), 10)
        bad = wrong()
        check("...filled by its picture, every line twice", not bad, f"swatches {bad[:6]} of {len(DAC13)}")
        check("...and the other window has not moved", rect(other) == at, f"{rect(other)} was {at}")

        full(False)
        back = poll(lambda: device() == desk, 15)
        check("leaving full screen gives the desktop's mode back", back, f"device {device()}")
        check("...with the other window where it was", rect(other) == at, f"{rect(other)} was {at}")

        full(True)
        poll(lambda: device() == (640, 400), 15)
        qmp.combo(["alt", "tab"])
        back = poll(lambda: device() == desk, 15)
        check("another window coming forward gives it back, the game still full screen",
              back and state(TITLE) == "fullscreen", f"device {device()}, {state(TITLE)}")
        qmp.combo(["alt", "tab"])
        check("...and the game coming forward again takes its own", poll(lambda: device() == (640, 400), 15),
              f"device {device()}")

        # WHAT ELSE HAPPENS MEANWHILE is laid out for the desktop, not for 640x400.
        dbg.spawn("/bin/wm/apps/calculator", "Calculator")
        poll(lambda: device() == desk, 15)
        dbg.window_settled("Calculator")
        over = rect("Calculator")
        dbg.close_window("Calculator")
        poll(lambda: state(TITLE) == "fullscreen" and device() == (640, 400), 15)
        full(False)
        poll(lambda: device() == desk, 15)
        dbg.spawn("/bin/wm/apps/calculator", "Calculator")
        dbg.window_settled("Calculator")
        plain = rect("Calculator")
        dbg.close_window("Calculator")
        check("a window opened over the game has the size it has on the desktop",
              over is not None and plain is not None and over[2:] == plain[2:], f"{over}, on the desktop {plain}")

        full(True)
        poll(lambda: device() == (640, 400), 15)
        tall = (dbg.send("sh config get desktop.taskbar.height") or "48").split()[0]
        dbg.send("sh config set desktop.taskbar.height 72")
        dbg.settle()
        full(False)
        poll(lambda: device() == desk, 15)
        want = (0, 0, desk[0], desk[1] - 72)
        check("a taskbar changed during the game: the maximized window fits the desktop after it",
              poll(lambda: rect(other) == want, 10), f"{rect(other)}, not {want}")
        dbg.send(f"sh config set desktop.taskbar.height {tall}")
        poll(lambda: rect(other) == at, 10)

        maximize(dbg, dbg.window(TITLE))
        big = poll(lambda: rect(TITLE) if state(TITLE) == "maximized" else None, 10)
        full(True)
        poll(lambda: device() == (640, 400), 15)
        full(False)
        poll(lambda: device() == desk, 15)
        dbg.settle()
        check("a maximized game window comes back maximized to the desktop", big and rect(TITLE) == big,
              f"{rect(TITLE)} was {big}")

        full(True)
        poll(lambda: device() == (640, 400), 15)
        qmp.combo(["ctrl", "alt", "f2"])
        check("a text console over the game has the desktop's mode", poll(lambda: device() == desk, 15),
              f"device {device()}")
        qmp.combo(["ctrl", "alt", "f1"])
        check("...and the game its own again behind it", poll(lambda: device() == (640, 400), 15), f"device {device()}")

        dbg.send(f"sh config set resolution {SMALL[0]}x{SMALL[1]}")
        full(False)
        dbg.settle()
        check("a resolution set during the game is the desktop's after it", poll(lambda: device() == SMALL, 15),
              f"device {device()}, not {SMALL}")
        dbg.send(f"sh config set resolution {desk[0]}x{desk[1]}")
        poll(lambda: device() == desk and rect(other) == at, 15)
        full(True)
        poll(lambda: device() == (640, 400), 15)

        pid = dbg.window(TITLE)["client_pid"]
        dbg.send(f"sh kill -9 {pid}")
        check("the game killed: the desktop's mode is back", poll(lambda: device() == desk, 15), f"device {device()}")
        check("...with the other window where it was", rect(other) == at, f"{rect(other)} was {at}")

        start()
        full(True)
        poll(lambda: device() == (640, 400), 15)
        wm = desktop_pid()
        dbg.send(f"sh kill -9 {wm}")
        check("the desktop killed with the mode borrowed: the next one has the desktop's",
              wm is not None and poll(lambda: device() == desk, 30), f"device {device()}, pid {wm}")
        poll(lambda: dbg.windows() is not None, 30)
        w = poll(lambda: dbg.window(TITLE), 15)
        if w:
            dbg.send(f"sh kill -9 {w['client_pid']}")

        for word in ("auto", "never"):
            setting(word)
            start()
            full(True)
            dbg.settle()
            # The mode is asked for once the program's has stayed 0.7 s: what says it never will be is the log.
            stays = not poll(lambda: device() != desk, 3)
            check(f"own_mode={word}: a digital monitor keeps the desktop's mode, the picture scaled",
                  stays and state(TITLE) == "fullscreen", f"device {device()}, {state(TITLE)}")
            dbg.send(f"sh kill -9 {dbg.window(TITLE)['client_pid']}")
            poll(lambda: dbg.window(TITLE) is None, 10)
        dbg.close_window(other)

        # LAST: nothing starts the desktop again after this.
        setting("always")
        start()
        full(True)
        poll(lambda: device() == (640, 400), 15)
        heard = []

        def said(what):
            heard.extend(dbg.logs())
            return any(what in ln for ln in heard)
        dbg.send(f"sh rm {TOYWM_SVC}")
        poll(lambda: said("will not restart it"), 15)
        dbg.send(f"sh kill {desktop_pid()}")
        back = poll(lambda: said("console restored"), 15)
        check("the desktop gone for good with the mode borrowed: the console is back, in the desktop's mode",
              back and device() == desk, f"device {device()}, console back {bool(back)}")
        atomic = [ln for ln in (dbg.send("sh dmesg") or "").splitlines() if "taken from atomic context" in ln]
        check("...and no desktop's exit took a sleeping lock", not atomic, atomic[0] if atomic else "no such line")
    finally:
        lines = "\\n".join(ln.strip() for ln in kept.splitlines() if "=" in ln and " " not in ln.strip())
        dbg.as_user(f"printf '{lines}\\n' > {CONF}" if lines else f"rm -f {CONF}")
        dbg.as_user(f"rm -f {PROG_CONF}")
    return _res.finish("own_mode_test")


if __name__ == "__main__":
    sys.exit(main())
