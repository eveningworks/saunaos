#!/usr/bin/env python3
"""System Update: it finds what changed, shows the install, and installs it.

WHAT IT CHECKS, and what a broken version would still pass:

  - the window opens, checks by itself and lands on "updates available"
    with the TWO files damaged beforehand -- a window that reported a
    view and counted nothing would fail on the count;
  - What's new is the page it opens on, with the notes NEWER than the
    guest's build counted (a cut in the wrong place changes the count)
    and DRAWN -- more text rows than the one-line "no notes" placeholder
    leaves, which `--positive-control` serves instead;
  - the OS's unseen changes sit behind ONE "Under the hood" link (the
    page is a web view, stage 5's N2): clicking the link the page
    reports opens them as a page of their own, drawn, with a Back link
    that returns to the notes. Without the engine (NOGPL) they sit under
    one folded row instead: clicking it opens it, and scrolled to the
    end the row has RISEN with lines of text drawn below it;
  - the Files tab, clicked at the slot the strip reports, shows the list;
  - the file list is DRAWN: ink in the table's rect, not only rows
    reported;
  - mid-install the overall bar is PART-filled, read from the pixels in
    its reported rect, and one row is tinted -- the progress the app
    exists to show. The server is throttled so there is a middle to see;
    a bar that jumped from empty to full would fail here;
  - it ends on "installed" and the files are right on disk, read by
    `sum` against the manifest -- an independent reader, not the app;
  - the bar ends full, and What's new still shows the notes afterwards;
  - NOTEPAD WAS RUNNING when the update replaced its file: a "Restart
    needed" tab comes first with it as the one stale program (a check of
    the process table that listed everything, or nothing, fails the
    count), and its Restart closes it and starts it again -- the log says
    so and its window is back, now current;
  - Verify all files reads every file (update.log says so) and finds them
    as installed, and the Check again after it trusts the stat cache --
    so neither a plain check behind the button nor a flag that stuck passes.

The server is tools/dev/update_server.py's handler in this process, on an
ephemeral loopback port the guest reaches as 10.0.2.2: nothing leaves
this machine.
"""

RUNNER = {"covers": "System Update: finds, shows and installs a change, by pixel and by sum"}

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
from harness import Results  # noqa: E402

APP = "/bin/wm/system/sysupdate"
TITLE = "System Update"
# Not a library (that would wait for a restart) and not the desktop (one
# that restarted mid-test would find it truncated). Notepad RUNS while it
# is replaced: what the Restart needed tab is for. A truncate keeps its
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
    return _res.finish("sysupdate_test")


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
                          "aaaaaaa3 fixed Force-quitting System Update could freeze the desktop.",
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
    for line in dbg.logs("sysupdate:", clear=True):
        LINES.append(line)
        m = re.search(r"sysupdate: view (\d+) changed (\d+)", line)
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


def tab_slot(dbg, w, i):
    """Screen centre of tab `i`, from the strip's own report."""
    want = f"sysupdate: layout tabs.slot {i} "
    views(dbg, [])
    for line in reversed([ln for ln in LINES if want in ln]):
        p = line.split(want, 1)[1].split()
        if len(p) >= 4:
            ox = w["tabs"]["screen"]["x"] - w["tabs"]["x"]
            oy = w["tabs"]["screen"]["y"] - w["tabs"]["y"]
            x, y, ww, hh = (int(v) for v in p[:4])
            return ox + x + ww // 2, oy + y + hh // 2
    return None


def layout_rect(dbg, w, widget, key):
    """Screen rect of a sub-rect `widget` reports (`notes.fold 0 ...`)."""
    want = f"sysupdate: layout {widget}.{key} "
    views(dbg, [])
    for line in reversed([ln for ln in LINES if want in ln]):
        p = line.split(want, 1)[1].split()
        if len(p) >= 4:
            ox = w[widget]["screen"]["x"] - w[widget]["x"]
            oy = w[widget]["screen"]["y"] - w[widget]["y"]
            x, y, ww, hh = (int(v) for v in p[:4])
            return ox + x, oy + y, ww, hh
    return None


def layout_str(dbg, widget, key):
    want = f"sysupdate: layout {widget}.{key} "
    views(dbg, [])
    for line in reversed([ln for ln in LINES if want in ln]):
        return line.split(want, 1)[1].strip()
    return None


def layout_link(dbg, w, widget, href):
    """Screen rect of the link to `href` a web view reports, or None: its
    rects (`notes.link i x y w h`) and addresses (`notes.href.i URL`)."""
    views(dbg, [])
    rects, hrefs = {}, {}
    for ln in LINES:
        m = re.search(rf"sysupdate: layout {widget}\.link (\d+) (-?\d+) (-?\d+) (\d+) (\d+)$", ln)
        if m:
            rects[int(m.group(1))] = tuple(int(v) for v in m.groups()[1:])
        m = re.search(rf"sysupdate: layout {widget}\.href\.(\d+) (\S+)$", ln)
        if m:
            hrefs[int(m.group(1))] = m.group(2)
    for i, u in hrefs.items():
        if u == href and i in rects:
            x, y, ww, hh = rects[i]
            ox = w[widget]["screen"]["x"] - w[widget]["x"]
            oy = w[widget]["screen"]["y"] - w[widget]["y"]
            return ox + x, oy + y, ww, hh
    return None


def layout_value(dbg, widget, key):
    want = f"sysupdate: layout {widget}.{key} "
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
        b = dbg.widgets(TITLE).get(name)
        if not check(f"the {name} button is there", b is not None and b["w"] > 0, f"{b}"):
            return
        n = len(views(dbg, seen))
        dbg.click(b["screen"]["x"] + b["w"] // 2, b["screen"]["y"] + b["h"] // 2)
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


def main():
    import argparse
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--tmp", default=tempfile.gettempdir())
    ap.add_argument("--positive-control", action="store_true",
                    help="serve NO notes and still expect them drawn")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "sysupdate_test")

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
        print("System Update (userland/common/upd.c, uui_progress)")
        # Its check starts as it opens, and a guest this new may not have
        # its DHCP lease yet.
        check("the guest has an address", dbg.wait_network())
        url = f"http://10.0.2.2:{srv.server_address[1]}"
        dbg.send(f"sh update --server {url}")
        dbg.open_app("Notepad")
        dbg.settle()
        for path in DAMAGE:
            dbg.send(f"sh truncate -s 100 {path}")
        dbg.logs("sysupdate:", clear=True)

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
        if not check("it checks by itself and finds the two damaged files",
                     first == (V_AVAILABLE, len(DAMAGE)), f"view/changed {first}"):
            if first is None:
                stall_evidence(qmp, dbg, t0)
            return finish()

        from PIL import Image
        dbg.settle()
        w = dbg.widgets(TITLE)
        shot = os.path.join(args.tmp, f"sysupdate_{os.getpid()}.png")
        qmp.screenshot(shot)
        im = Image.open(shot).convert("RGB")
        notes_rows = text_rows(im, screen_rect(w, "notes"))
        line_h = w["tabs"]["h"]
        # More than two lines of text: the placeholder is one.
        check("What's new opens first, and the notes are drawn",
              notes_rows > 2 * line_h, f"{notes_rows} rows of ink, a line is ~{line_h}")

        # UNDER THE HOOD. On the web view (stage 5's N2) a link to a
        # second page; without the engine, uui_markdown's folded row.
        hood = layout_link(dbg, w, "notes", "app:notes/hood")
        nx, ny, nw, nh = screen_rect(w, "notes")
        if hood is not None and hood[1] + hood[3] > ny + nh:
            # Below the pane's edge: scrolled into view, then asked again.
            dbg.warp_cursor(qmp, nx + nw // 2, ny + nh // 2)
            dbg.wheel(-10)
            for _ in range(20):
                time.sleep(0.2)
                hood = layout_link(dbg, w, "notes", "app:notes/hood")
                if hood and hood[1] + hood[3] <= ny + nh:
                    break
        if hood is not None or layout_value(dbg, "notes", "folds_open") is None:
            if check("the unseen changes are behind one link", hood is not None, f"link {hood}"):
                dbg.click(hood[0] + hood[2] // 2, hood[1] + hood[3] // 2)
                url = None
                for _ in range(30):
                    url = layout_str(dbg, "notes", "url")
                    if url == "app:notes/hood":
                        break
                    time.sleep(0.2)
                dbg.settle()
                qmp.screenshot(shot)
                im = Image.open(shot).convert("RGB")
                rows = text_rows(im, screen_rect(w, "notes"))
                back = layout_link(dbg, w, "notes", "app:notes/main")
                check("...which opens them as a page of their own, drawn, with a way back",
                      url == "app:notes/hood" and rows > 2 * line_h and back is not None,
                      f"url {url}, {rows} rows of ink, back {back}")
                if back:
                    dbg.click(back[0] + back[2] // 2, back[1] + back[3] // 2)
                    for _ in range(30):
                        if (layout_str(dbg, "notes", "url") or "").startswith("app:notes/") and \
                                layout_link(dbg, w, "notes", "app:notes/hood"):
                            break
                        time.sleep(0.2)
                    check("...and Back returns to the notes",
                          layout_link(dbg, w, "notes", "app:notes/hood") is not None,
                          f"url {layout_str(dbg, 'notes', 'url')}")
        else:
            fold = layout_rect(dbg, w, "notes", "fold 0")
            opened = layout_value(dbg, "notes", "folds_open")
            if check("the unseen changes are behind one row, shut",
                     fold is not None and opened == 0, f"row {fold}, folds_open {opened}"):
                dbg.click(fold[0] + fold[2] // 3, fold[1] + fold[3] // 2)
                dbg.settle()
                opened = layout_value(dbg, "notes", "folds_open")
                check("...and clicking it opens it", opened == 1, f"folds_open {opened}")
                # WHAT IT OPENED IS DRAWN: scrolled to the end, the row rises
                # (the document is taller than the pane only because it opened)
                # and the band below it carries lines of text. The pane is
                # short, so what opens starts below its edge until scrolled.
                nx, ny, nw, nh = screen_rect(w, "notes")
                dbg.warp_cursor(qmp, nx + nw // 2, ny + nh // 2)
                dbg.wheel(-10)
                dbg.settle()
                moved = layout_rect(dbg, w, "notes", "fold 0")
                qmp.screenshot(shot)
                im = Image.open(shot).convert("RGB")
                band = ((nx, moved[1] + moved[3], nw - 16, ny + nh - moved[1] - moved[3])
                        if moved else None)
                ink = text_rows(im, band) if band and band[3] > 0 else 0
                check("...and what it opened is drawn, under the row",
                      moved is not None and moved[1] < fold[1] and ink > 2 * line_h,
                      f"row {fold} -> {moved}; {ink} rows of ink below it")
        slot = tab_slot(dbg, w, 1)
        if not check("the strip reports the Files tab", slot is not None):
            return finish()
        dbg.click(*slot)
        dbg.settle()
        w = dbg.widgets(TITLE)
        qmp.screenshot(shot)
        im = Image.open(shot).convert("RGB")
        t = w["files"]["screen"]
        tx, ty, tw, th = t["x"], t["y"], w["files"]["w"], w["files"]["h"]
        dark = sum(1 for yy in range(ty, ty + th, 2) for xx in range(tx, tx + tw, 2)
                   if sum(im.getpixel((xx, yy))) < 300)
        check("the file list is drawn", dark > 100, f"{dark} dark px (sampled)")

        x, y = dbg.widget_center("main", TITLE)
        dbg.click(x, y, settle=False)
        time.sleep(4.0)
        qmp.screenshot(shot, stable=False)
        im = Image.open(shot).convert("RGB")
        b = w["bar"]
        bar = (b["screen"]["x"], b["screen"]["y"], b["w"], b["h"])
        mid = accent_fraction(im, bar)
        check("mid-install the bar is part-filled", 0.02 < mid < 0.98, f"{mid:.2f} filled")
        sel = 0
        for yy in range(ty, ty + th):
            r, g, bb = im.getpixel((tx + tw // 2, yy))[:3]
            if (r, g, bb) != (255, 255, 255) and bb > r + 20 and r > 150:
                sel += 1
        check("...and the row being fetched is tinted", sel > 4, f"{sel} tinted px rows")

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
        dbg.settle()
        qmp.screenshot(shot)
        im = Image.open(shot).convert("RGB")
        end = accent_fraction(im, bar)
        check("the bar ends full", end > 0.98, f"{end:.2f} filled")
        stale = [ln for ln in LINES if "stale program" in ln]
        check("Notepad, replaced while it ran, is the one program to restart",
              bool(stale) and "1 stale program, 1 row" in stale[-1], f"{stale[-1:]}")
        sw = dbg.widgets(TITLE).get("stale")
        if check("...on a Restart needed tab, opened first", sw is not None and sw["w"] > 0,
                 f"{sw}"):
            s = sw["screen"]
            dbg.logs("sysupdate:", clear=True)
            # The row's own button, at its right end: one row, so the middle.
            dbg.click(s["x"] + sw["w"] - 30, s["y"] + sw["h"] // 2)
            again = None
            deadline = time.time() + 30
            while again is None and time.time() < deadline:
                got = dbg.logs("sysupdate:", clear=True)
                LINES.extend(got)   # the strip's slots move with the tab: tab_slot() reads them
                again = next((ln for ln in got if "started again as pid" in ln), None)
            check("...and its Restart closes it and starts it again", again is not None,
                  f"{again}")
            back = None
            while back is None and time.time() < deadline:
                back = next((x for x in dbg.windows() if "Untitled" in x.get("title", "")), None)
            check("...whose window is back", back is not None)
            # Out of the way of the notes the next check reads.
            if back:
                dbg.send(f"gui close {back['z']}")
            LINES.extend(dbg.logs("sysupdate:", clear=True))
            # Nothing stale now: the tab has gone, and What's new is first again.
            check("...and the Restart needed tab goes once nothing is stale",
                  any("0 stale programs, 0 rows" in ln for ln in LINES))
        slot = tab_slot(dbg, w, 0)
        if slot:
            dbg.click(*slot)
            dbg.settle()
            qmp.screenshot(shot)
            im = Image.open(shot).convert("RGB")
            after = text_rows(im, screen_rect(dbg.widgets(TITLE), "notes"))
            check("...and What's new still shows the notes", after > 2 * line_h,
                  f"{after} rows of ink")
        verify_then_check(dbg, seen)
        if win:
            wz = next((x for x in dbg.windows() if x.get("title") == TITLE), None)
            if wz:
                dbg.send(f"gui close {wz['z']}")
    finally:
        srv.shutdown()
    return finish()


if __name__ == "__main__":
    sys.exit(main())
