#!/usr/bin/env python3
"""The Log Viewer, on a fixture log it is opened at (`logview <file>`).

WHAT IT CHECKS, and what a broken version would still pass:

  - it opens the file and REPORTS its layout and the file's counts -- a
    viewer that read nothing reports `lines 0`;
  - the rows are DRAWN in severity colours: the error row's Level cell
    has the theme's error red and the warning row's the warning amber,
    read from a settled screenshot, and an ordinary row has NEITHER (a
    list that tinted every row, or none, fails one side);
  - the Errors segment shows exactly the fixture's errors, and choosing
    the repeated error reports `seen 2` -- the repeat count, not 1;
  - Only this message keeps the two copies, and Mute hides the `test`
    subsystem's lines -- and writes /home/user/.config/logview.conf, read back with
    `cat`, so a mute that only lived in memory fails; Unmute takes it out;
  - F8 and F7 step between the two errors: the Go menu's accels in
    logview.ui, bound by uapp (desc.on_command) -- a key that bound
    nothing leaves the selection where it was;
  - F1 (Help > Keyboard shortcuts, `std=keys`) opens the toolkit's
    shortcut list in a window of its own, listing logview.ui's accels with
    their menus, Exit's Alt+F4 among them; its keys are DRAWN as caps (ink
    in the Keys column), and typing a filter narrows the rows and the ink
    with them -- a list that drew nothing, or ignored the filter, fails;
    Esc closes it;
  - Help > About (`std=about`) opens "About Log Viewer" with the
    Start-menu entry's Comment= and this build's id, and Copy version
    copies "Log Viewer -- SaunaOS ..." -- read from the toolkit's log.

Geometry and state are the app's own report (`logview: layout ...`,
`logview: follow ... sel ... seen ...`), never re-derived here.
"""

RUNNER = {"covers": "Log Viewer: severity colours, Errors, repeats, Only this, a kept Mute; "
                    "the toolkit's shortcut list and About"}

import os
import tempfile
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
HERE = toolpath.TOOLS
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard  # noqa: E402
from harness import Results, poll  # noqa: E402

APP = "/bin/wm/apps/logview"
TITLE = "Log Viewer"
FIXTURE = "/var/log/logview_fixture.log"
CONF = "/home/user/.config/logview.conf"
KEY_F1, KEY_F7, KEY_F8, KEY_F10 = 0xF79A, 0xF79D, 0xF79E, 0xF793   # api/keyboard.h
ERR_RED = (178, 58, 50)       # utheme_severity(UTHEME_SEV_ERROR)
WARN_AMBER = (160, 92, 0)     # utheme_severity(UTHEME_SEV_WARNING)

# Row 0 an error, row 1 a warning, row 2 ordinary, row 3 the error again,
# row 4 a program line -- in time order, which is the order they show.
LINES = [
    "[kernel] [1.00] <3> test: the disk refused a write",
    "[kernel] [2.00] <4> test: a slow frame",
    "[kernel] [3.00] test: an ordinary line",
    "[kernel] [4.00] <3> test: the disk refused a write",
    "[netd  ] [5.00] netd: eth0 is up",
]

_res = Results()
check = _res.check


def report(dbg, lay):
    for line in dbg.logs("logview:", clear=True):
        m = re.search(r"logview: layout (\S+?)(?: (\d+))? (-?\d+) (-?\d+) (\d+) (\d+)$", line)
        if m:
            lay[m.group(1) + (m.group(2) or "")] = tuple(int(v) for v in m.groups()[2:])
            continue
        m = re.search(r"logview: layout (\S+) (-?\d+)$", line)
        if m:
            lay[m.group(1)] = int(m.group(2))
            continue
        m = re.search(r"logview: follow (\d) timeline (\d) details (\d) mutes (\d+) show (\d) from (\d) "
                      r"only (\d) sel (-?\d+) seen (\d+)", line)
        if m:
            # `only_on`, not `only`: that is the button's layout name.
            for k, v in zip(("follow", "timeline", "details", "mutes", "show", "from", "only_on", "sel", "seen"),
                            m.groups()):
                lay[k] = int(v)
            continue
        m = re.search(r"logview: source (\S+) lines (\d+) shown (\d+)", line)
        if m:
            lay["source"], lay["lines"], lay["shown"] = m.group(1), int(m.group(2)), int(m.group(3))
    return lay


def wait(dbg, lay, ok, timeout=6.0):
    deadline = time.time() + timeout
    report(dbg, lay)
    while not ok(lay) and time.time() < deadline:
        time.sleep(0.15)
        report(dbg, lay)
    return lay


def click(dbg, win, x, y):
    c = win["content"]
    dbg.send("gui click %d %d" % (c["x"] + x, c["y"] + y))
    dbg.settle(0.5)


def near(p, q, tol=40):
    return all(abs(a - b) <= tol for a, b in zip(p, q))


def has_colour(im, box, colour):
    x, y, w, h = box
    for yy in range(y, y + h):
        for xx in range(x, x + w):
            if near(im.getpixel((xx, yy)), colour):
                return True
    return False


def main():
    import argparse
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--tmp", default=tempfile.gettempdir())
    args = ap.parse_args()
    port_guard.resolve_instance(args, "logview_test")

    # FIRST, before this tool holds the serial console vm.py needs. OVER
    # TFTP (`vm.py put`), not DebugConsole.write_lines(): that one
    # types the text through `tosh -c echo`, and a level's `<3>` is an
    # input redirection there -- the file never appeared.
    host = os.path.join(args.tmp, f"logview_fixture_{os.getpid()}.log")
    with open(host, "w") as f:
        f.write("\n".join(LINES) + "\n")
    put = subprocess.run([sys.executable, toolpath.tool("vm.py"), "--instance", str(args.instance),
                          "put", host, FIXTURE], capture_output=True, text=True)
    os.unlink(host)
    if not check("the fixture log reached the guest (vm.py put)", put.returncode == 0,
                 (put.stdout + put.stderr).strip()[-200:]):
        return finish()

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    print("the Log Viewer on a fixture log (base/ulogset.h, ui/uui_loglist.h)")

    dbg.send(f"sh rm {CONF}")

    dbg.logs("logview:", clear=True)
    win = dbg.spawn(f"{APP} {FIXTURE}", TITLE)
    lay = wait(dbg, {}, lambda l: "log.rows_area" in l and l.get("lines") == len(LINES))
    if not check("it opens the file and reports it", win and lay.get("lines") == len(LINES),
                 f"lines={lay.get('lines')} source={lay.get('source')} keys={sorted(lay)[:16]}"):
        return finish(dbg)

    # DRAWN, in severity colours, read from a settled frame.
    from PIL import Image
    shot = os.path.join(args.tmp, f"logview_{os.getpid()}.png")
    qmp.screenshot(shot)
    im = Image.open(shot).convert("RGB")
    c = win["content"]
    rx, ry, rw, rh_area = lay["log.rows_area"]
    row_h = lay.get("log.row_h", 20)
    lx, _, lw, _ = lay["log.col_level"]

    def level_cell(row):
        return (c["x"] + lx, c["y"] + ry + row * row_h + 2, lw, row_h - 4)

    check("the error row's level is drawn in the error red", has_colour(im, level_cell(0), ERR_RED))
    check("the warning row's level is drawn in the warning amber", has_colour(im, level_cell(1), WARN_AMBER))
    check("...and an ordinary row in neither",
          not has_colour(im, level_cell(2), ERR_RED) and not has_colour(im, level_cell(2), WARN_AMBER))

    # Errors only, then the repeat count of the error.
    if "show.slot1" in lay:
        x, y, w, h = lay["show.slot1"]
        click(dbg, win, x + w // 2, y + h // 2)
    lay = wait(dbg, lay, lambda l: l.get("show") == 1 and l.get("shown") == 2)
    check("Errors shows exactly the two errors", lay.get("show") == 1 and lay.get("shown") == 2,
          f"show={lay.get('show')} shown={lay.get('shown')}")
    click(dbg, win, rx + rw // 2, ry + row_h // 2)
    lay = wait(dbg, lay, lambda l: l.get("sel", -1) >= 0)
    check("choosing the error reports it was seen twice", lay.get("seen") == 2,
          f"sel={lay.get('sel')} seen={lay.get('seen')}")

    # Only this message, then back to everything.
    for name, want in (("only", 2), ("around", len(LINES))):
        if name in lay:
            x, y, w, h = lay[name]
            click(dbg, win, x + w // 2, y + h // 2)
        lay = wait(dbg, lay, lambda l, want=want: l.get("shown") == want)
    check("Only this message, then Show the lines around it", lay.get("shown") == len(LINES),
          f"shown={lay.get('shown')} show={lay.get('show')}")

    # Mute the selected line's subsystem, kept in /etc.
    if "mute" in lay:
        x, y, w, h = lay["mute"]
        click(dbg, win, x + w // 2, y + h // 2)
    lay = wait(dbg, lay, lambda l: l.get("mutes") == 1)
    check("Mute hides the test lines", lay.get("mutes") == 1 and lay.get("shown") == 1,
          f"mutes={lay.get('mutes')} shown={lay.get('shown')}")
    conf = dbg.send(f"sh cat {CONF}")
    check("...and is kept in /home/user/.config/logview.conf", "mute=test" in conf, conf.strip()[-120:])
    lay = wait(dbg, lay, lambda l: "unmute" in l)
    if "unmute" in lay:
        x, y, w, h = lay["unmute"]
        click(dbg, win, x + w // 2, y + h // 2)
    lay = wait(dbg, lay, lambda l: l.get("mutes") == 0)
    conf = dbg.send(f"sh cat {CONF}")
    check("Unmute shows them again and forgets it", lay.get("mutes") == 0 and lay.get("shown") == len(LINES)
          and "mute=" not in conf, f"mutes={lay.get('mutes')} shown={lay.get('shown')} conf={conf.strip()[-80:]}")

    # GO > NEXT ERROR IS logview.ui's `accel="F8"`, BOUND BY uapp: the app has
    # no key code of its own. F7 back to the first error (line 0) from
    # wherever the steps above left it, then F8 to the second (line 3) and
    # F7 back -- a key that bound nothing leaves the selection where it was.
    for _ in range(3):
        dbg.key(KEY_F7)
    lay = wait(dbg, lay, lambda l: l.get("sel") == 0)
    first = lay.get("sel")
    dbg.key(KEY_F8)
    lay = wait(dbg, lay, lambda l: l.get("sel") == 3)
    nxt = lay.get("sel")
    dbg.key(KEY_F7)
    lay = wait(dbg, lay, lambda l: l.get("sel") == 0)
    check("F8 and F7, the Go menu's accels, step between the errors", first == 0 and nxt == 3
          and lay.get("sel") == 0, f"F7 x3 -> {first}, F8 -> {nxt}, F7 -> {lay.get('sel')}")

    check_keys(dbg, qmp, args.tmp)
    check_about(dbg)
    return finish(dbg)


KEYS_TITLE = "Log Viewer -- Keyboard shortcuts"


def keys_ink(dbg, qmp, tmp, win):
    """Dark pixels in the Keys column -- its caps' labels and outlines, and
    nothing else: the column's rect is the window's own report."""
    from PIL import Image
    rect = None
    for line in reversed(dbg.logs("keys: layout keys_col ", clear=False)):
        m = re.search(r"keys: layout keys_col (-?\d+) (-?\d+) (\d+) (\d+)", line)
        if m:
            rect = tuple(int(v) for v in m.groups())
            break
    if not rect:
        return -1
    shot = os.path.join(tmp, f"logview_keys_{os.getpid()}.png")
    qmp.screenshot(shot)
    im = Image.open(shot).convert("RGB")
    os.unlink(shot)
    c = win["content"]
    x0, y0, w, h = c["x"] + rect[0], c["y"] + rect[1], rect[2], rect[3]
    return sum(1 for y in range(y0, y0 + h, 2) for x in range(x0, x0 + w, 2) if sum(im.getpixel((x, y))) < 300)


def check_keys(dbg, qmp, tmp):
    # HELP > KEYBOARD SHORTCUTS IS std=keys: uapp builds the list from the
    # accelerators it bound, so the rows are logview.ui's accel= rows.
    dbg.logs("uapp: keys", clear=True)
    dbg.key(KEY_F1)
    win = poll(lambda: dbg.window(KEYS_TITLE), 6.0)
    rows = dbg.logs("uapp: keys row", clear=False)
    want = ['"Save shown lines as..." "File" [Ctrl]+[S]', '"Exit" "File" [Alt]+[F4]',
            '"Next error" "Go" [F8]', '"Keyboard shortcuts" "Help" [F1]', '"Open the menu bar" "Menus" [F10]']
    missing = [w for w in want if not any(w in r for r in rows)]
    if not check("F1 opens the shortcut list in a window of its own, made from logview.ui's accels",
                 win is not None and not missing, f"window={bool(win)} rows={len(rows)} missing={missing}"):
        return
    win = dbg.window_settled(KEYS_TITLE) or win
    ink_all = keys_ink(dbg, qmp, tmp, win)
    # "error" matches Next error and Previous error only.
    dbg.logs("uapp: keys filter", clear=True)
    for ch in "error":
        dbg.key(ch)
    narrowed = poll(lambda: [ln for ln in dbg.logs("uapp: keys filter", clear=False) if '"error": 2 of' in ln], 6.0)
    dbg.settle(0.5)
    ink_two = keys_ink(dbg, qmp, tmp, win)
    check("its keys are drawn as caps, and a typed filter narrows the rows and the ink with them",
          bool(narrowed) and ink_all > 0 and 0 < ink_two < ink_all,
          f"filter={narrowed[-1:] if narrowed else None} ink all={ink_all} filtered={ink_two}")
    dbg.key("0x1B")
    check("Esc closes the shortcut list", dbg.wait_gone(KEYS_TITLE, 5.0))


def check_about(dbg):
    # HELP > ABOUT IS std=about: no key, so through the menu -- F10 opens ≡
    # (the bar starts folded), H opens Help, A commits its About row.
    dbg.logs("uapp: about", clear=True)
    win = open_about(dbg)
    said = dbg.logs("uapp: about \"", clear=False)
    ok = win is not None and said and 'line "What the kernel and the programs have been saying"' in said[-1] \
        and "build " in said[-1]
    if not check("Help > About opens \"About Log Viewer\": the entry's Comment= and this build", ok,
                 f"window={bool(win)} said={said[-1:] if said else None}"):
        return
    dbg.window_settled("About Log Viewer")
    dbg.key(10)   # Enter: Close has the focus and is the default button
    check("Enter closes it -- Close is the default button", dbg.wait_gone("About Log Viewer", 5.0))

    win = open_about(dbg)
    win = dbg.window_settled("About Log Viewer") or win
    copy = None
    for line in reversed(dbg.logs("about: layout copy ", clear=False)):
        m = re.search(r"about: layout copy (-?\d+) (-?\d+) (\d+) (\d+)", line)
        if m:
            copy = tuple(int(v) for v in m.groups())
            break
    if copy:
        click(dbg, win, copy[0] + copy[2] // 2, copy[1] + copy[3] // 2)
    copied = poll(lambda: dbg.logs("uapp: about copied", clear=False), 6.0)
    check("Copy version copies \"Log Viewer -- SaunaOS <version>, build <id>\"",
          bool(copied) and "Log Viewer -- SaunaOS " in copied[-1] and ", build " in copied[-1]
          and copied[-1].endswith("ok"), f"copy button={copy} log={copied[-1:] if copied else None}")
    dbg.key("0x1B")
    check("Esc closes it", dbg.wait_gone("About Log Viewer", 5.0))


def open_about(dbg):
    dbg.key(KEY_F10)
    dbg.key("H")
    dbg.key("A")
    return poll(lambda: dbg.window("About Log Viewer"), 6.0)


def finish(dbg=None):
    if dbg:
        w = dbg.window(TITLE)
        if w:
            dbg.send(f"gui close {w['z']}")
        dbg.send(f"sh rm {FIXTURE}")
    return _res.finish("logview_test")


if __name__ == "__main__":
    sys.exit(main())
