#!/usr/bin/env python3
"""Software's Updates page: it finds what changed, shows the install, and installs it.

WHAT IT CHECKS, and what a broken version would still pass:

  - `software --updates` opens on the page, checks by itself and lands on
    "updates available" with the files damaged beforehand -- a page that
    reported a view and counted nothing would fail on the count -- and
    the sidebar's Updates row carries that count as its badge;
  - What's new shows the notes NEWER than the guest's build, counted (a
    cut in the wrong place changes the count) and DRAWN as rows -- more
    text than the one-line "no notes" placeholder, which
    `--positive-control` serves instead;
  - the OS's unseen changes sit behind ONE folded row, shut; clicking it
    opens it, and the rows it opened are drawn under it;
  - Files... opens a dialog whose file list is DRAWN: ink in the table's
    rect, not only rows reported; it closes again;
  - mid-install the card's bar is PART-filled, read from the pixels in its
    reported rect, and in Files... one row is tinted -- the progress the
    page exists to show. The server is throttled so there is a middle to
    see; a bar that jumped from empty to full would fail here;
  - it ends on "installed" and the files are right on disk, read by `sum`
    against the manifest -- an independent reader, not the app;
  - NOTEPAD WAS RUNNING when the update replaced its file: the "Still
    running the old version" section lists it as the one stale program
    (a check of the process table that listed everything, or nothing,
    fails the count), and its Restart closes it and starts it again -- the
    log says so and its window is back -- and the section goes;
  - the desktop and Notepad both replaced while they run: one press of Restart
    all restarts the desktop, and Notepad after it, though Notepad stays open
    across the desktop's restart and is by then init's child. Held still
    meanwhile, so its window comes back late: the compositor answering 1
    (`req_close_pid()`) whatever it found reddens three checks;
  - Verify all files reads every file (update.log says so) and finds them
    as installed, and the Check again after it trusts the stat cache --
    so neither a plain check behind the link nor a flag that stuck passes.

The server is tools/dev/update_server.py's handler in this process, on an
ephemeral loopback port the guest reaches as 10.0.2.2: nothing leaves
this machine.
"""

RUNNER = {"covers": "Software's Updates page: finds, shows and installs a change, by pixel and by sum"}

import http.server
import os
import tempfile
import re
import sys
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
HERE = toolpath.TOOLS
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard                               # noqa: E402
import update_server                            # noqa: E402
from harness import Results, poll  # noqa: E402

APP = "/bin/wm/system/software --updates"
TITLE = "Software"
# Not a library (that would wait for a restart) and not the desktop (one
# that restarted mid-test would find it truncated). Notepad RUNS while it
# is replaced: what the page's stale section is for. A truncate keeps its
# inode; the update's rename over it is what makes it stale.
NOTEPAD = "/bin/wm/apps/notepad"
DAMAGE = ("/bin/hello", "/install/kernel.bin", NOTEPAD)
V_AVAILABLE, V_UPTODATE, V_INSTALLED = 1, 2, 4
NOTES = 2, 2, 1       # visible notes, under-the-hood ones, and not-the-OS commits
                      # the fixture puts above the guest's build



_res = Results()
check = _res.check
checks = _res.rows


def finish():
    return _res.finish("updates_test")


class Fixture(update_server.Manifest):
    """The build's own manifest, with notes cut by the guest's build."""
    plain = False

    def notes(self):
        if self.plain:
            return None
        own = update_server._build_id().split("-")[0]   # git log never says -dirty
        return "\n".join(["# SaunaOS release notes",
                          "aaaaaaa1 new Crash Reports lists past crashes.",
                          "aaaaaaa2 -",
                          "aaaaaab1 internal Sound: The sound path is 32 bits wide.",
                          "aaaaaaa3 fixed Force-quitting Software could freeze the desktop.",
                          "aaaaaab2 internal System: A program that never gives back a "
                          "window buffer gets a warning in the log.",
                          f"{own} -",
                          "aaaaaaa4 new Older than this build, never shown."]) + "\n"


def serve(throttle_kib, plain=False):
    manifest = Fixture(os.path.join(os.path.dirname(HERE), "seed", "sync"))
    manifest.plain = plain
    base = update_server.make_handler({"": manifest}, throttle_kib)

    class Quiet(base):
        # Not printed, but KEPT: the server's side of a stalled fetch.
        def do_GET(self):
            REQS.append((time.time(), "GET", self.path, ""))
            try:
                super().do_GET()
            except Exception as e:
                REQS.append((time.time(), "raised", self.path, repr(e)))
                raise

        def _say(self, status, size=None):
            REQS.append((time.time(), status, self.path, size))

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Quiet)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, manifest


LINES = []   # every app line views() has read: it clears the log as it goes
REQS = []    # (time, what, path, size): every request the fixture saw


def stall_evidence(qmp, dbg, t0):
    """A stalled fetch, as each side of the connection tells it: the
    server, QEMU's SLIRP (which the guest cannot fake), and the guest."""
    print("  evidence -- a fetch that never finished:")
    for t, what, path, size in REQS[-8:]:
        print(f"    server {t - t0:7.1f}s  {what} {path} {size}")
    try:
        for ln in qmp.hmp("info usernet").splitlines():
            if "TCP" in ln:
                print(f"    slirp  {ln.strip()}")
    except Exception as e:      # evidence only: never the verdict
        print(f"    slirp  unavailable: {e!r}")
    for cmd in ("sh netlog -n 6", "sh netctl", "sh ps -T"):
        try:
            for ln in (dbg.send(cmd) or "").strip().splitlines()[-24:]:
                print(f"    guest  {ln}")
        except Exception as e:
            print(f"    guest  {cmd}: {e!r}")


def views(dbg, seen):
    for line in dbg.logs("updates:", clear=True) + dbg.logs("software: layout", clear=True):
        LINES.append(line)
        m = re.search(r"updates: view (\d+) changed (\d+)", line)
        if m:
            seen.append((int(m.group(1)), int(m.group(2))))
    return seen


def wait_view(dbg, seen, n, timeout=120):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if len(views(dbg, seen)) >= n:
            return seen[n - 1]
        time.sleep(0.5)
    return None


def text_rows(im, rect):
    """Pixel rows in a rect carrying dark ink -- text, not the page."""
    x, y, w, h = rect
    return sum(1 for yy in range(y, y + h)
               if any(sum(im.getpixel((xx, yy))[:3]) < 300 for xx in range(x, x + w, 2)))


def screen_rect(w, name):
    r = w[name]
    return r["screen"]["x"], r["screen"]["y"], r["w"], r["h"]


def layout_rect(dbg, w, widget, key):
    """Screen rect of a sub-rect `widget` reports (`notes.fold 0 ...`)."""
    want = f"software: layout {widget}.{key} "
    views(dbg, [])
    for line in reversed([ln for ln in LINES if want in ln]):
        p = line.split(want, 1)[1].split()
        if len(p) >= 4:
            ox = w[widget]["screen"]["x"] - w[widget]["x"]
            oy = w[widget]["screen"]["y"] - w[widget]["y"]
            x, y, ww, hh = (int(v) for v in p[:4])
            return ox + x, oy + y, ww, hh
    return None


def layout_value(dbg, widget, key):
    want = f"software: layout {widget}.{key} "
    views(dbg, [])
    for line in reversed([ln for ln in LINES if want in ln]):
        try:
            return int(line.split(want, 1)[1].split()[0])
        except (IndexError, ValueError):
            pass
    return None


def accent_fraction(im, rect):
    """How much of the bar's inner width is filled with the accent."""
    x, y, w, h = rect
    row = y + h // 2
    filled = 0
    for cx in range(x + 1, x + w - 1):
        r, g, b = im.getpixel((cx, row))[:3]
        if b > r + 40 and b > 120:      # the accent blue, not white track or grey border
            filled += 1
    return filled / max(1, w - 2)


def last_compared(dbg):
    """The last run's "compared N files..." line, from the log file update
    writes -- the engine's own account, not the window's."""
    out = dbg.send("sh cat /var/log/update.log") or ""
    return next((ln.strip() for ln in reversed(out.splitlines()) if "compared " in ln), "")


def verify_then_check(dbg, seen):
    """Verify all files reads every file; the Check again after it does not
    -- a flag that stuck would make every later check a verify, and a
    button that ran a plain check would pass the first half alone."""
    for name, want_read in (("verify", True), ("check", False)):
        w = dbg.widgets(TITLE)
        r = (layout_rect(dbg, w, "hero", "button 1") if name == "check" else
             (lambda v: v and (v["screen"]["x"], v["screen"]["y"], v["w"], v["h"]))(w.get("verify")))
        if not check(f"the {name} control is there", r is not None and r[2] > 0, f"{r}"):
            return
        n = len(views(dbg, seen))
        dbg.click(r[0] + r[2] // 2, r[1] + r[3] // 2)
        got = wait_view(dbg, seen, n + 1, timeout=180)
        line = last_compared(dbg)
        if want_read:
            check("Verify all files reads every file and finds them as installed",
                  got == (V_UPTODATE, 0) and any("verify started" in ln for ln in LINES)
                  and "every one read: 0 to fetch" in line, f"view {got}: {line!r}")
        else:
            check("...and Check again after it trusts the stat cache again",
                  got == (V_UPTODATE, 0) and "0 to fetch" in line and "every one read" not in line,
                  f"view {got}: {line!r}")


TOYWM = "/bin/wm/system/toywm"


def restart_all(dbg, seen):
    """The desktop AND an app replaced while both run, one press of Restart
    all. The app outlives its desktop (ui/uapp_reattach.c), so it is still the
    old version then -- and init's child, no longer the desktop's: it must be
    restarted after it, by a page that was itself open across the restart.

    NOTEPAD IS HELD STILL (SIGSTOP) until the page has asked for a window that
    is not there: an app that finds its way back later than the page does,
    which a loaded machine made of 1 run in 3."""
    def pid_of(name):
        return next((p["pid"] for p in dbg.processes_named(name)), None)
    dbg.send(f"gui spawn {NOTEPAD}")
    poll(lambda: any("Untitled" in w.get("title", "") for w in dbg.windows()), 20)
    for path in (TOYWM, NOTEPAD):      # a new inode behind the name, as an update's rename
        dbg.send(f"sh cp {path} {path}.new")
        dbg.send(f"sh chmod 755 {path}.new")
        dbg.send(f"sh mv {path}.new {path}")
    old = {n: pid_of(n) for n in ("toywm", "notepad", "software")}
    r = layout_rect(dbg, dbg.widgets(TITLE), "hero", "button 1")
    n = len(views(dbg, seen))
    LINES.extend(dbg.logs("updates:", clear=True))
    mark = len(LINES)
    dbg.click(r[0] + r[2] // 2, r[1] + r[3] // 2)     # Check again: the page looks
    wait_view(dbg, seen, n + 1, timeout=180)
    LINES.extend(dbg.logs("updates:", clear=True))
    if not check("the desktop and Notepad, both replaced, are two rows",
                 any("2 stale programs, 2 rows" in ln for ln in LINES[mark:]), f"{LINES[mark:][-4:]}"):
        return
    dbg.settle()
    r = layout_rect(dbg, dbg.widgets(TITLE), "hero", "button 1")
    mark = len(LINES)
    dbg.send(f"sh kill -STOP {old['notepad']}")
    dbg.click(r[0] + r[2] // 2, r[1] + r[3] // 2, settle=False)     # Restart all

    def said(what):
        LINES.extend(dbg.logs("updates:", clear=True))
        return any(what in ln for ln in LINES[mark:])

    def done():
        return said("started again as pid")
    early = poll(lambda: said("has no window to ask yet"), 40, 0.5)
    dbg.send(f"sh kill -CONT {old['notepad']}")
    check("an app not back on the new desktop yet is not taken as asked", bool(early), f"{LINES[mark:]}")
    ok = poll(done, 60, 0.5)
    got = [ln for ln in LINES[mark:] if "restart" in ln or "started again" in ln]
    now = {n: pid_of(n) for n in old}
    check("Restart all restarts the desktop, then the app that outlived it",
          bool(ok) and any("after the desktop (1 asked)" in ln for ln in got)
          and now["toywm"] not in (None, old["toywm"]) and now["notepad"] != old["notepad"], f"{old} -> {now}: {got}")
    check("...and this window stayed open across it", now["software"] == old["software"], f"{old} -> {now}")
    check("...with nothing left to restart",
          bool(poll(lambda: done() and any("0 stale programs, 0 rows" in ln for ln in LINES[mark:]), 20)),
          f"{LINES[-3:]}")


def main():
    import argparse
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--tmp", default=tempfile.gettempdir())
    ap.add_argument("--positive-control", action="store_true",
                    help="serve NO notes and still expect them drawn")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "updates_test")

    why = update_server._stale_reason(os.path.join(os.path.dirname(HERE), "seed", "sync"))
    if why:
        check("the staging tree matches the build", False, f"{why} -- run `make iso`")
        return finish()

    srv, manifest = serve(throttle_kib=192, plain=args.positive_control)
    try:
        qmp = QMPSession(port=args.qmp_port)
        if not args.in_gui:
            enter_gui(qmp, args.sock)
        dbg = DebugConsole(args.sock)
        print("Software's Updates page (userland/common/upd.c, uui_herocard, uui_notelist)")
        # Its check starts as it opens, and a guest this new may not have
        # its DHCP lease yet.
        check("the guest has an address", dbg.wait_network())
        url = f"http://10.0.2.2:{srv.server_address[1]}"
        dbg.send(f"sh update --server {url}")
        dbg.open_app("Notepad")
        dbg.settle()
        for path in DAMAGE:
            dbg.send(f"sh truncate -s 100 {path}")
        dbg.logs("updates:", clear=True)

        seen, notes = [], []
        t0 = time.time()
        win = dbg.spawn(APP, TITLE)
        first = wait_view(dbg, seen, 1)
        for line in LINES:
            m = re.search(r"notes (\d+) hood (\d+) quiet (\d+) since (\d+)", line)
            if m:
                notes.append(tuple(int(v) for v in m.groups()))
        check("the notes are cut at the guest's own build",
              notes[-1:] == [NOTES + (1,)], f"notes/hood/quiet/since {notes[-1:]}")
        if not check("it checks by itself and finds the damaged files",
                     first == (V_AVAILABLE, len(DAMAGE)), f"view/changed {first}"):
            if first is None:
                stall_evidence(qmp, dbg, t0)
            return finish()

        from PIL import Image
        dbg.settle()
        w = dbg.widgets(TITLE)
        state = next((ln for ln in reversed(dbg.logs("software: state", clear=False)) if "counts" in ln), "")
        check("the sidebar opened at Updates", " cat 4 " in state, state[-80:])
        badge = layout_rect(dbg, w, "cats", "updates")
        check("...whose row is there for the badge", badge is not None, f"{badge}")
        shot = os.path.join(args.tmp, f"updates_{os.getpid()}.png")
        qmp.screenshot(shot)
        im = Image.open(shot).convert("RGB")
        if badge:
            bx, by, bw, bh = badge
            pill = sum(1 for xx in range(bx + bw * 2 // 3, bx + bw, 2)
                       if (lambda p: p[2] > p[0] + 40 and p[2] > 120)(im.getpixel((xx, by + bh // 2))))
            check("...carrying the count as an accent badge", pill > 3, f"{pill} accent px")
        line_h = w["status"]["h"]   # a status bar is one line of text
        # Hidden, with no notes to show: reported as no rect at all.
        notes_rows = text_rows(im, screen_rect(w, "notes")) if "notes" in w else 0
        # More than two lines of text: the placeholder is one.
        check("What's new shows the notes as rows, drawn", notes_rows > 2 * line_h,
              f"{notes_rows} rows of ink, a line is ~{line_h}")

        # UNDER THE HOOD: one folded row, shut; a click opens it.
        fold = layout_rect(dbg, w, "notes", "fold")
        opened = layout_value(dbg, "notes", "open")
        shown = layout_value(dbg, "notes", "shown")
        if check("the unseen changes are behind one row, shut",
                 fold is not None and opened == 0 and shown == NOTES[0], f"row {fold}, open {opened}, shown {shown}"):
            dbg.click(fold[0] + fold[2] // 3, fold[1] + fold[3] // 2)
            dbg.settle()
            opened = layout_value(dbg, "notes", "open")
            shown = layout_value(dbg, "notes", "shown")
            check("...and clicking it opens it", opened == 1 and shown == NOTES[0] + NOTES[1],
                  f"open {opened}, shown {shown}")
            w = dbg.widgets(TITLE)
            fold = layout_rect(dbg, w, "notes", "fold")
            nx, ny, nw, nh = screen_rect(w, "notes")
            qmp.screenshot(shot)
            im = Image.open(shot).convert("RGB")
            band = (nx, fold[1] + fold[3], nw, ny + nh - fold[1] - fold[3]) if fold else None
            ink = text_rows(im, band) if band and band[3] > 0 else 0
            check("...and what it opened is drawn, under the row", ink >= NOTES[1] * line_h // 2,
                  f"{ink} rows of ink below the row")

        def files_dialog(settle=True):
            """Files... opened; its table's rect. Mid-install the app is busy
            until the install ends, so a settle would wait it out: the
            dialog's own log line says it is up instead."""
            r = layout_rect(dbg, dbg.widgets(TITLE), "hero", "button 0")
            if not check("the card has Files...", r is not None, f"{r}"):
                return None
            dbg.logs("updates: files dialog", clear=True)
            dbg.click(r[0] + r[2] // 2, r[1] + r[3] // 2, settle=settle)
            if settle:
                dbg.settle()
            else:
                deadline = time.time() + 10
                while not dbg.logs("updates: files dialog", clear=False) and time.time() < deadline:
                    time.sleep(0.1)  # sleep-ok: polling the log line the dialog writes as it opens
                time.sleep(0.3)  # sleep-ok: the frame after the line, while the install keeps the app busy
            return dbg.widgets(TITLE).get("files")

        t = files_dialog()
        if not check("Files... opens a dialog with the file list", t is not None and t["w"] > 0, f"{t}"):
            return finish()
        qmp.screenshot(shot)
        im = Image.open(shot).convert("RGB")
        tx, ty, tw, th = t["screen"]["x"], t["screen"]["y"], t["w"], t["h"]
        dark = sum(1 for yy in range(ty, ty + th, 2) for xx in range(tx, tx + tw, 2)
                   if sum(im.getpixel((xx, yy))) < 300)
        check("the file list is drawn", dark > 100, f"{dark} dark px (sampled)")
        dbg.logs("updates: dialog", clear=True)
        dbg.key("0x1b")
        closed = dbg.logs("updates: dialog answered", clear=True)
        check("...and Escape closes it", any("answered 6" in ln for ln in closed), f"{closed}")
        main = layout_rect(dbg, dbg.widgets(TITLE), "hero", "button 1")

        dbg.click(main[0] + main[2] // 2, main[1] + main[3] // 2, settle=False)
        time.sleep(4.0)  # sleep-ok: mid-install is the point -- the server is throttled for it
        qmp.screenshot(shot, stable=False)
        im = Image.open(shot).convert("RGB")
        bar = layout_rect(dbg, dbg.widgets(TITLE), "hero", "bar")
        mid = accent_fraction(im, bar) if bar else -1
        check("mid-install the card's bar is part-filled", 0.02 < mid < 0.98, f"{mid:.2f} filled, bar {bar}")
        t = files_dialog(settle=False)
        sel = 0
        if t:
            qmp.screenshot(shot, stable=False)
            im = Image.open(shot).convert("RGB")
            tx, ty, tw, th = t["screen"]["x"], t["screen"]["y"], t["w"], t["h"]
            for yy in range(ty, ty + th):
                r, g, bb = im.getpixel((tx + tw // 2, yy))[:3]
                if (r, g, bb) != (255, 255, 255) and bb > r + 20 and r > 150:
                    sel += 1
            dbg.key("0x1b", settle=False)
        check("...and in Files... the row being fetched is tinted", sel > 4, f"{sel} tinted px rows")

        last = wait_view(dbg, seen, 2, timeout=180)
        if not check("it ends on \"installed\", with no restart needed",
                     last == (V_INSTALLED, len(DAMAGE)), f"view/changed {last}") and last is None:
            stall_evidence(qmp, dbg, t0)
        text, _ = manifest.build()
        want = {ln.split(" ")[2]: int(ln.split(" ")[0]) for ln in text.splitlines()
                if not ln.startswith("#")}
        for path in DAMAGE:
            out = dbg.send(f"sh sum {path}") or ""
            m = re.search(r"(\d+) (\d+) " + re.escape(path), out)
            check(f"sum agrees with the manifest for {path}",
                  m and int(m.group(1)) == want.get(path), f"{out.strip()[-80:]}")
        stale = [ln for ln in LINES if "stale program" in ln]
        check("Notepad, replaced while it ran, is the one program to restart",
              bool(stale) and "1 stale program, 1 row" in stale[-1], f"{stale[-1:]}")
        dbg.settle()
        sw = dbg.widgets(TITLE).get("stale")
        if check("...in the page's stale section", sw is not None and sw["w"] > 0, f"{sw}"):
            s = sw["screen"]
            dbg.logs("updates:", clear=True)
            # The row's own button, at its right end: one row, so the middle.
            dbg.click(s["x"] + sw["w"] - 30, s["y"] + sw["h"] // 2)
            again = None
            deadline = time.time() + 30
            while again is None and time.time() < deadline:
                got = dbg.logs("updates:", clear=True)
                LINES.extend(got)
                again = next((ln for ln in got if "started again as pid" in ln), None)
            check("...and its Restart closes it and starts it again", again is not None, f"{again}")
            back = None
            while back is None and time.time() < deadline:
                back = next((x for x in dbg.windows() if "Untitled" in x.get("title", "")), None)
            check("...whose window is back", back is not None)
            if back:
                dbg.send(f"gui close {back['z']}")
            LINES.extend(dbg.logs("updates:", clear=True))
            check("...and the section goes once nothing is stale",
                  any("0 stale programs, 0 rows" in ln for ln in LINES))
        verify_then_check(dbg, seen)
        restart_all(dbg, seen)
        if win:
            wz = next((x for x in dbg.windows() if x.get("title") == TITLE), None)
            if wz:
                dbg.send(f"gui close {wz['z']}")
    finally:
        srv.shutdown()
    return finish()


if __name__ == "__main__":
    sys.exit(main())
