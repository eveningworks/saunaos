#!/usr/bin/env python3
"""Running programs and scripts from the File Manager, the desktop and
`open` (base/ulaunch.h, ui/uui_runask.h, /bin/wm/system/runask, Terminal's
`-e`). Each act is proved by its EFFECT -- the script touches a marker
file, the Terminal logs the exit status, the mode is read back with
`stat` -- never by the card having closed.

1. **Enter on an executable script asks**: "Run hello.sh?" with its
   first lines, Run in Terminal / Run / Open in Notepad / Always.
2. **Run** runs it with no Terminal window.
3. **Run in Terminal** runs it in a Terminal that stays open with the
   exit status; **Ctrl+D closes** that window.
4. **"Always do this" + Run** writes application/x-shellscript=run to
   /home/user/.config/mimeapps.conf, and the next Enter runs it without asking.
5. **Shift+Enter** runs it in a Terminal without asking.
6. **The context menu's first row is Run in Terminal** for a script --
   it starts a Terminal, where Open would have asked.
7. **A script without an execute bit** gets "Allow running, and run",
   which sets the bit (stat says 0755) and runs it.
8. **An ELF program** is asked about as a program: no Notepad, no
   preview; Esc cancels.
9. **`open` on an app** starts it at once -- no card.
10. **`open` on a script** asks through the runask program's window.
11. **Run in Terminal from that window** opens the Terminal IN FRONT: the
    card exits as it starts it, handing its focus on (base/uactivation.h).
12. **`open FILE` typed in a Terminal** opens Notepad in front of it, with
    the keyboard; the same from the debug console, which has no focus to
    hand on, opens it behind.

POSITIVE CONTROL: wm_activation_grant() returning 0 reddens 11 and 12's
first check alone; granting without wm_may_take_focus() reddens 12's
refusal alone.
"""

RUNNER = {"covers": "Running programs/scripts: the card, Terminal -e, Always, x bit, menu, open"}

import argparse
import sys
import time

import os  # noqa: E402
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import filemanager_test as fm
from gui_debug import DebugConsole, enter_gui          # noqa: E402
from qmp_test import QMPSession                        # noqa: E402
import port_guard  # noqa: E402
from harness import poll, Results  # noqa: E402

DIR = "/home/user/lt"
SCRIPT = f"{DIR}/hello.sh"
ONDESK = "/home/user/Desktop/hello.sh"
NOX = f"{DIR}/nox.sh"
PROG = f"{DIR}/uptime"
MARK = f"{DIR}/ran"
MIME = "/home/user/.config/mimeapps.conf"
SAVED = "/var/tmp/lt-mimeapps.conf"
CALC = "/bin/wm/apps/calculator"
K_CTRL_D = "0x04"
K_ESC = "0x1b"


def run(dbg, qmp, res):
    def sh(cmd):
        return dbg.send(f"sh {cmd}") or ""

    def rect(key):
        """`key`'s rect in the LAST card's layout block. A block is logged
        only when it differs from the last one, so a card identical to
        the previous one logs nothing -- the old block is still its
        geometry, and a key absent from it is absent from the card."""
        lines = dbg.logs("runask: layout ", clear=False)
        starts = [i for i, ln in enumerate(lines) if "runask: layout icon " in ln]
        for line in lines[starts[-1] if starts else 0:]:
            if f"runask: layout {key} " in line:
                try:
                    return [int(v) for v in line.split(f"layout {key} ", 1)[1].split()[:4]]
                except ValueError:
                    return None
        return None

    def window(part, timeout=10.0):
        end = time.time() + timeout
        while time.time() < end:
            for w in dbg.windows():
                if part in w.get("title", ""):
                    return w
            time.sleep(0.3)
        return None

    def gone(part, timeout=8.0):
        end = time.time() + timeout
        while time.time() < end:
            if not any(part in w.get("title", "") for w in dbg.windows()):
                return True
            time.sleep(0.3)
        return False

    def marked(timeout=10.0):
        end = time.time() + timeout
        while time.time() < end:
            if "ran" in sh(f"ls {DIR}").split():
                return True
            time.sleep(0.4)
        return False

    def finished(path, timeout=12.0):
        end = time.time() + timeout
        while time.time() < end:
            if any(f"{path} finished, status 0" in ln for ln in dbg.logs("uterm:", clear=False)):
                return True
            time.sleep(0.4)
        return False

    def click(win, r):
        c = win["content"]
        dbg.send(f"gui click {c['x'] + r[0] + r[2] // 2} {c['y'] + r[1] + r[3] // 2}")
        dbg.settle(0.4)

    def fresh():
        """Each step from a clean start: no marker, no Terminal lines, and
        NO CARD LEFT OPEN by a step that failed -- its default button
        would take the next step's Enter and pass it."""
        for w in dbg.windows():
            if w.get("title", "").startswith("Run "):
                dbg.key(K_ESC)
                gone(w["title"])
        # A MENU LEFT OPEN by a step that failed takes the next one's keys.
        if any(w.get("popup") for w in dbg.windows()):
            dbg.key(K_ESC)
            dbg.settle()
        sh(f"rm {MARK}")
        dbg.logs("uterm:", clear=True)

    def card(name):
        """Wait for "Run <name>?" and its buttons' report."""
        w = window(f"Run {name}?")
        end = time.time() + 8
        while w and time.time() < end and not rect("cancel"):
            time.sleep(0.3)
        return w

    def close_terminal():
        """False when there was no Terminal to close."""
        if not window("Terminal", timeout=2.0):
            return False
        dbg.key(K_CTRL_D)
        return gone("Terminal")

    # Fixtures: a script, the same without an execute bit, a program.
    sh(f"rm -r {DIR}")
    sh(f"mkdir {DIR}")
    sh(f"cp {MIME} {SAVED}")
    sh(f"rm {MIME}")
    body = ["#!/bin/dash", "# says hello and leaves a mark", "echo hello from hello.sh", f"touch {MARK}"]
    dbg.write_lines(SCRIPT, body)
    dbg.write_lines(NOX, body)
    sh(f"chmod 755 {SCRIPT}")
    sh(f"chmod 644 {NOX}")
    sh(f"cp /bin/uptime {PROG}")
    sh(f"chmod 755 {PROG}")
    dbg.write_lines(fm.FILES_CONF, ["panes=1", "tree=0", "left_view=details", "details_pane=0"])

    win = dbg.spawn(f"{fm.SPAWN_PATH} {DIR}", fm.TITLE)
    res.check("the File Manager opens", win is not None, "no window")
    if not win:
        return

    def select(name):
        dbg.key(fm.K_HOME)
        for ch in name:
            dbg.key(ch)
        return fm.wait_layout(dbg, win, lambda l: l.selected == name) or fm.layout_now(dbg, win)

    # 1. Enter asks
    fresh()
    select("hello.sh")
    dbg.key(fm.K_ENTER)
    w = card("hello.sh")
    want = ("what", "head", "terminal", "run", "edit", "always", "cancel")
    have = {k: rect(k) for k in want}
    res.check("Enter on an executable script asks, with its first lines and every choice",
              w is not None and all(have.values()), f"card={w is not None} rects={have}")

    # 2. Run
    if w and have["run"]:
        click(w, have["run"])
    ran = marked()
    res.check("Run runs it, with no Terminal", gone("Run hello.sh?") and ran and
              window("Terminal", timeout=1.5) is None, f"marker={ran}")

    # 3. Run in Terminal, held, then Ctrl+D
    fresh()
    dbg.key(fm.K_ENTER)
    w = card("hello.sh")
    t = rect("terminal")
    if w and t:
        click(w, t)
    term = window("Terminal")
    fin = finished(SCRIPT)
    held = term is not None and window("Terminal", timeout=1.0) is not None
    res.check("Run in Terminal runs it and the window stays with the exit status",
              term is not None and fin and marked() and held,
              f"terminal={term is not None} finished={fin} uterm={dbg.logs('uterm:', clear=False)[-3:]}")
    res.check("Ctrl+D closes the finished Terminal", close_terminal(), "still open")

    # 4. Always + Run
    fresh()
    dbg.key(fm.K_ENTER)
    w = card("hello.sh")
    a, r = rect("always"), rect("run")
    if w and a and r:
        click(w, a)
        click(w, r)
    marked()
    conf = sh(f"cat {MIME}").replace(" ", "")
    fresh()
    dbg.key(fm.K_ENTER)
    asked = window("Run hello.sh?", timeout=3.0) is not None
    ran = marked()
    res.check("'Always do this' + Run is kept, and the next Enter runs without asking",
              "application/x-shellscript=run" in conf and not asked and ran,
              f"conf={conf!r} asked={asked} marker={ran}")
    sh(f"rm {MIME}")

    # 5. Shift+Enter
    fresh()
    dbg.key(fm.K_ENTER, mods="shift")
    asked = window("Run hello.sh?", timeout=2.0) is not None
    fin = finished(SCRIPT)
    res.check("Shift+Enter runs it in a Terminal without asking", not asked and fin,
              f"asked={asked} finished={fin}")
    close_terminal()

    # 6. the context menu's first row
    fresh()
    lay = select("hello.sh")
    names = sorted(n.rstrip("/") for n in fm.listing(dbg, DIR))
    # The list has no ".." row: a name's view row is its index.
    view_row = names.index("hello.sh") if "hello.sh" in names else None
    m = None
    if lay and view_row is not None and 0 in lay.pane and 0 in lay.rowy:
        px, py, pw, ph = lay.pane[0]
        mark = fm.ctx_mark(dbg)
        fm.sure_rclick(dbg, qmp, lay.ox + px + pw // 2,
                       lay.oy + lay.rowy[0] + lay.rowh * view_row + lay.rowh // 2)
        rows = fm.ctx_rows(dbg, mark)
        # The first ROW: the strip's four verbs lead every file's menu.
        first = next((r for r in (rows or []) if r not in ("Cut", "Copy", "Rename", "Delete", "-")), None)
        m = fm.ctx_pick(dbg, qmp, win, rows, first) if first == "Run in Terminal" else None
    asked = window("Run hello.sh?", timeout=2.0) is not None
    fin = finished(SCRIPT)
    res.check("a script's context menu starts with Run in Terminal", m is not None and not asked and fin,
              f"menu={m is not None} asked={asked} finished={fin}")
    close_terminal()

    # 7. no execute bit
    fresh()
    select("nox.sh")
    dbg.key(fm.K_ENTER)
    w = card("nox.sh")
    allow, term = rect("allow"), rect("terminal")
    if w and allow:
        click(w, allow)
    fin = finished(NOX)
    mode = sh(f"stat {NOX}")
    res.check("a script without an execute bit is offered 'Allow running, and run', which sets it",
              w is not None and allow and not term and fin and "0755" in mode,
              f"card={w is not None} allow={allow} terminal={term} finished={fin} stat={mode!r}")
    close_terminal()

    # 8. an ELF program
    fresh()
    select("uptime")
    dbg.key(fm.K_ENTER)
    w = card("uptime")
    edit, head, term = rect("edit"), rect("head"), rect("terminal")
    dbg.key(K_ESC)
    res.check("a program is asked about with no Notepad and no preview; Esc cancels",
              w is not None and term and not edit and not head and gone("Run uptime?"),
              f"card={w is not None} terminal={term} edit={edit} head={head}")

    # 9. `open` on an app
    sh(f"open {CALC}")
    calc = window("Calculator")
    asked = window("Run calculator?", timeout=1.0) is not None
    res.check("`open` on an app starts it at once", calc is not None and not asked,
              f"calculator={calc is not None} asked={asked}")
    # Not Alt+F4: a shell's window is left behind the one in front, which
    # would be what closed.
    dbg.close_window("Calculator")

    # 10. A script on the DESKTOP, double-clicked with another window in
    # front: runask's own window, and it takes the keyboard -- the desktop
    # launched it, so focus stealing prevention must not hold it back.
    fresh()
    dbg.close_window(fm.TITLE)
    sh(f"cp {SCRIPT} {ONDESK}")
    sh(f"chmod 755 {ONDESK}")

    def icon():
        return next((i for i in dbg.json("gui icons --json").get("icons", [])
                     if "hello.sh" in (i.get("name") or i.get("label") or "")), None)
    ic = poll(icon, 15)
    res.check("the script is on the desktop", ic is not None, str(dbg.json("gui icons --json"))[:400])
    dbg.open_app("Calculator")
    calc = dbg.window_settled("Calculator")
    if ic and calc:
        dbg.drag(calc["x"] + 60, calc["y"] + 10, 900, 200, steps=6)   # off the icons
        before = dbg.window("Calculator")
        cx = ic.get("cx", ic["x"] + ic.get("w", 64) // 2)
        cy = ic.get("cy", ic["y"] + ic.get("h", 48) // 2)
        res.check("...in sight, with the Calculator in front",
                  bool(before and before.get("focused")) and dbg.probe(cx, cy).get("region") == "desktop",
                  f"calculator={before and before.get('focused')} at={dbg.probe(cx, cy)}")
        dbg.click(cx, cy, settle=False)
        dbg.click(cx, cy)
        w = card("hello.sh")
        front = dbg.window("Run hello.sh?") or {}
        res.check("a double click on it asks, in front and with the keyboard", bool(front.get("focused")),
                  f"card={w is not None} focused={front.get('focused')}")
        dbg.key(K_ESC)
        res.check("...and Esc cancels", w is not None and rect("terminal") and gone("Run hello.sh?") and
                  not marked(2.0), f"card={w is not None}")

        # 11. The card again, and Run in Terminal: runask exits as it starts it.
        dbg.click(cx, cy, settle=False)
        dbg.click(cx, cy)
        w = card("hello.sh")
        term = rect("terminal")
        if w and term:
            click(w, term)
        done = finished(ONDESK)
        t = poll(lambda: next((x for x in dbg.windows() if x.get("app_id") == "terminal" and x.get("focused")), None), 10)
        res.check("Run in Terminal on the card opens the Terminal in front", bool(done and t),
                  f"finished={done} windows={[(x['title'], x.get('focused')) for x in dbg.windows()]}")
        close_terminal()
    dbg.close_window("Calculator")

    # 12. `open FILE`, typed in a Terminal. Plain text: a script's copy is
    # still a script, and opens the card.
    note = "lt-open.txt - Notepad"

    def notepad_front(want):
        poll(lambda: dbg.window(note), 15)
        dbg.settle()
        np = dbg.window(note)
        return np is not None and bool(np.get("focused")) == want, \
            f"windows={[(x['title'], x.get('focused')) for x in dbg.windows()]}"
    dbg.tsh("echo hello > /var/tmp/lt-open.txt; chmod 644 /var/tmp/lt-open.txt")
    dbg.send("gui spawn /bin/wm/apps/uterm")
    dbg.wait_window("Terminal", 15)
    dbg.settle()
    for ch in "open /var/tmp/lt-open.txt":
        dbg.send(f"gui key {ch if ch.isalnum() else hex(ord(ch))}")
    dbg.send("gui key 0x0d")
    ok, why = notepad_front(True)
    res.check("`open FILE` typed in a Terminal opens it in front, with the keyboard", ok, why)
    dbg.close_window(note)
    res.check("...and closes again", dbg.wait_gone(note), str([x["title"] for x in dbg.windows()]))
    dbg.focus_window("Terminal")
    sh("open /var/tmp/lt-open.txt")
    ok, why = notepad_front(False)
    res.check("...and from a shell that has no focus to hand on, behind", ok, why)
    dbg.close_window(note)
    close_terminal()
    sh("rm /var/tmp/lt-open.txt")
    sh(f"rm {ONDESK}")

    sh(f"rm -r {DIR}")
    sh(f"cp {SAVED} {MIME}")
    sh(f"rm {SAVED}")
    sh(f"rm {fm.FILES_CONF}")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--logs", default=None)
    args = ap.parse_args()
    port_guard.resolve_instance(args, "launch_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    try:
        run(dbg, qmp, res)
    finally:
        dbg.close()
    print(f"\nlaunch_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print(f"  FAILED: {f}")
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
