#!/usr/bin/env python3
"""Drive the ring-3 Task Manager: its three pages, the table, and its verbs.

WHAT IS UNDER TEST
------------------
  1. `uui_table` as Task Manager uses it: reflow with the window, SORTING
     (the ORDER, not the sort state -- the widget can record a sort it
     never applies), and the three views over the same rows: Grouped
     (Apps / Background / System), Tree (parents), List. The order comes
     from the app's own `taskmgr: order` line, in SCREEN order -- reading
     it from pixels would mean OCR.
  2. The per-process accounting behind it: a spawned process appears,
     grouped as an app because it has a desktop entry, nested under the
     desktop that started it.
  3. The verbs: Stop/Continue (SIGSTOP/SIGCONT, checked through `ps`, an
     independent view) and Force Quit, which asks in a dialog naming the
     process: Cancel leaves it alive, Force Quit there ends it.
  4. The Performance page lists devices -- the CPU chart with a line and a
     legend entry per online CPU (as many as `lscpu` counts), two of them
     rising past 50% under two spinners -- and shows the Ethernet card's
     connection log; the Services page stops and starts a service,
     checked through `service list`.
  5. The CPU chart GLIDES (uui_chart_set_smooth()): whole-pixel moves
     between samples while it can be seen -- the chart's own `glides`
     count -- none with `desktop.animations` off, none while minimized;
     and View > Update speed: Low gives the chart a 4 s interval, Paused
     freezes the page (two settled frames a second apart are the same
     frame), and the choice is saved and comes back with a reopen.

THE BUG THIS FILE EXISTS FOR FIRST: the table once grew in WIDTH with its
window and by 16 px of height against 300 (a button group measured its
natural height from the origin). So the resize check asserts the table
grew by ROUGHLY WHAT THE WINDOW GREW BY, not merely that it changed.

AND A TRAP ALREADY PAID FOR: a button reports press, motion and release
to its app, and only the release is the click. The first build of the
rail layout sent SIGSTOP four times per click and four init requests per
service click, three of which timed out. The Services check below asserts
ONE `service stop` line per click for that reason.

Geometry comes from the app's own `taskmgr: layout ...` lines; nothing
here derives a row offset except from the reported row height.

Usage (the VM must already be up):

    python3 tools/lib/vm.py --cpus 4 start
    python3 tools/tests/gui/taskmgr_test.py
    python3 tools/lib/vm.py stop
"""

RUNNER = {
    "covers": "the table widget, resize reflow, ending a process, the per-CPU chart, "
              "memory returned to the host",
    # Four vCPUs: the CPU page needs cores for two spinners and idle ones
    # beside; a balloon, for Memory's Returned to host row.
    "vm": ["--cpus", "4", "--balloon"],
}


import argparse
import os
import tempfile
import re
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui          # noqa: E402
from qmp_test import QMPSession             # noqa: E402
import port_guard  # noqa: E402
import harness  # noqa: E402
from harness import Results  # noqa: E402

TASKMGR = "/bin/wm/system/taskmgr"
VICTIM = "/bin/wm/demos/uidemo"   # has a desktop entry, so it is an APP
SERVICE = "ntpd"                  # idle unless system.ntp is on: safe to stop

K_DOWN = "0xf781"
K_UP = "0xf780"
K_BACKSPACE = "0x08"
KEY_F5 = "0xf79b"
KEY_F9 = "0xf79f"



_res = Results()
check = _res.check
checks = _res.rows


def header_ink_x(qmp, path, rect):
    """(leftmost, rightmost) x of non-background ink in `rect`, or None.

    Proves the sort arrow does not sit ON the column title: a
    right-aligned title must SHIFT LEFT when its column becomes sorted.
    Ink extent rather than a count -- the arrow adds pixels either way."""
    from PIL import Image
    qmp.stable_pixels(path)
    im = Image.open(path).convert("RGB")
    x, y, w, h = rect
    px = list(im.crop((x, y, x + w, y + h)).getdata())
    bg = max(set(px), key=px.count)
    xs = [i % w for i, p in enumerate(px) if p != bg]
    return (min(xs), max(xs)) if xs else None


# Merged across calls: DebugConsole.logs() CLEARS what it returns, so a
# key reported once would vanish from a second read. Last value wins.
_layout = {}
_lines = []


def layout(dbg):
    out = _layout
    for line in dbg.logs():
        _lines.append(line)
        m = re.search(r"taskmgr: layout (\w+) (-?\d+) (-?\d+) (\d+) (\d+)$", line)
        if m:
            out[m.group(1)] = tuple(int(v) for v in m.groups()[1:])
        m = re.search(r"taskmgr: layout (\w+)\.(row_h|header_h|item_h|top|count|shown|lines|glides|interval|open) (-?\d+)$", line)
        if m:
            out[f"{m.group(1)}.{m.group(2)}"] = int(m.group(3))
        # The CPU chart's legend: what each entry SHOWS, the reading
        # drawn beside the swatch (uui_chart's describe op).
        m = re.search(r"taskmgr: layout perfchart\.legend_value (\d+) (\d+)%", line)
        if m:
            out[f"cpuval{m.group(1)}"] = int(m.group(2))
        m = re.search(r"taskmgr: layout (\w+)\.(col|slot|legend|button) (\d+) (-?\d+) (-?\d+) (\d+) (\d+)", line)
        if m:
            out[f"{m.group(1)}.{m.group(2)}{m.group(3)}"] = tuple(int(v) for v in m.groups()[3:])
        m = re.search(r"taskmgr: layout (rail|toolbar)\.tip (.*)$", line)
        if m:
            out[f"{m.group(1)}.tip"] = m.group(2)
        # The menus: each open level's rows.
        m = re.search(r"taskmgr: layout menu\.item (\d+) (\d+) (-?\d+) (-?\d+) (\d+) (\d+)", line)
        if m:
            out[f"menu.item{m.group(1)}.{m.group(2)}"] = tuple(int(v) for v in m.groups()[2:])
        m = re.search(r"taskmgr: layout memcomp\.seg (\d+) (-?\d+) (-?\d+) (\d+) (\d+)", line)
        if m:
            out[f"memcomp.seg{m.group(1)}"] = tuple(int(v) for v in m.groups()[1:])
        m = re.search(r"taskmgr: rows (\d+)", line)
        if m:
            out["rows"] = int(m.group(1))
        m = re.search(r"taskmgr: sort col (-?\d+) dir (-?\d+) view (\w+)", line)
        if m:
            out["sort"] = (int(m.group(1)), int(m.group(2)))
            out["viewmode"] = m.group(3)
            # THE ORDER IS THE LINE AFTER THIS ONE (tm_procs.c's
            # report_order()), so a read that ends between them holds the
            # new sort and the OLD order: clicking PID once read as the
            # Name order. Forgotten here, it is only ever the sort's own.
            out.pop("order", None)
        m = re.search(r"taskmgr: order (.*)$", line)
        if m:
            # NEGATIVE ids too: the kind rows (Kernel, Graphics, Shared
            # memory) are rows on screen, and dropping them would shift
            # every row index below them.
            out["order"] = [int(v) for v in m.group(1).split() if re.fullmatch(r"-?\d+", v)]
        m = re.search(r"taskmgr: page (\d+)", line)
        if m:
            out["page"] = int(m.group(1))
        m = re.search(r"taskmgr: services (\d+)", line)
        if m:
            out["svc_count"] = int(m.group(1))
        m = re.search(r"taskmgr: device (\d+) (\w+)", line)
        if m:
            out["device"] = (int(m.group(1)), m.group(2))
        m = re.search(r"taskmgr: stats (.*)$", line)
        if m:
            out["stats"] = m.group(1).split("|")
        m = re.search(r"taskmgr: subtitle (.*)$", line)
        if m:
            out["subtitle"] = m.group(1)
    return out


# THE FLOOR UNDER EVERY wait_log(), and wait_layout()'s default: each
# returns the moment its answer arrives, so the bound costs nothing on
# success -- and the per-call 1-4 s
# bounds failed on a slow, busy guest (a 2.6 GHz host with 14 guests) with
# the line still on its way. A check that something does NOT happen uses
# log_has() after its own pause instead.
LOG_WAIT_S = 15.0


def wait_layout(dbg, ok, timeout=LOG_WAIT_S):
    deadline = time.time() + timeout
    while True:
        lay = layout(dbg)
        if ok(lay) or time.time() >= deadline:
            return lay
        time.sleep(0.05)


def wait_log(dbg, needle, timeout=LOG_WAIT_S):
    """True once a line containing `needle` has been seen since the last
    call to mark(). Keeps every line in _lines, so layout() loses nothing."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        layout(dbg)
        if any(needle in l for l in _lines):
            return True
        time.sleep(0.05)
    return False


def meminfo_kinds(dbg):
    """meminfo's "used" and its four kinds, in bytes, and the raw text."""
    mi = dbg.send("sh meminfo") or ""
    mult = {"K": 1 << 10, "M": 1 << 20, "G": 1 << 30}

    def size(t):
        return float(t[:-1]) * mult[t[-1]] if t[-1] in mult else float(t)
    m = re.search(r"used:\s+\d+\s+([\d.]+[KMG]?)", mi)
    if not m:
        return None, None, mi
    kinds = {k: size(v) for k, v in re.findall(r"^\s+(apps|shared|graphics|kernel):\s+(\S+)",
                                                mi, re.M)}
    return size(m.group(1)), kinds, mi


def mark():
    _lines.clear()


def log_has(dbg, needle):
    """Whether a line containing `needle` has come since mark(), NOW --
    for a check that something did not happen."""
    layout(dbg)
    return any(needle in l for l in _lines)


def window(dbg, title="Task Manager"):
    wins = [w for w in dbg.json("gui windows --json")["windows"] if w["title"] == title]
    return wins[-1] if wins else None


def proc_state(dbg, pid):
    for line in (dbg.send("sh ps") or "").splitlines():
        f = line.split()
        if f and f[0] == str(pid):
            return f[3]
    return None


def service_state(dbg, name):
    for line in (dbg.send("sh service --all") or "").splitlines():
        f = line.split()
        if f and f[0] == name:
            return f[1]
    return None


def lscpu_cores(dbg):
    """`lscpu`'s per-CPU load lines, {index: percent} -- an independent
    count of the online cores, and the command's own output checked."""
    return {int(i): int(p) for i, p in
            re.findall(r"^\s+CPU (\d+)\s+(\d+)%", dbg.send("sh lscpu") or "", re.M)}


def check_cpu_page(dbg, qmp, win, tmp):
    """The CPU page: one chart, a line per online CPU, a legend entry
    each in its own colour -- and with two spinners started AFTER the
    page is open, two cores' readings rise past 50% while the rest stay
    under it. The readings are what the legend DRAWS (its describe op);
    the colours are read off the screen."""
    cores = lscpu_cores(dbg)
    check("lscpu prints a load line per online CPU", len(cores) >= 1, f"{cores}")
    n = len(cores)
    lay = wait_layout(dbg, lambda l: l.get("device", (-1,))[0] == 0
                      and l.get("perfchart.lines") == n and f"perfchart.legend{n - 1}" in l)
    check("the CPU page draws a line per online CPU",
          lay.get("device") == (0, "CPU") and lay.get("perfchart.lines") == n,
          f"device={lay.get('device')} lines={lay.get('perfchart.lines')} lscpu={n}")
    rects = [lay.get(f"perfchart.legend{k}") for k in range(n)]
    if not check("...with a legend entry for each", all(rects), f"{rects}"):
        return
    chart = lay.get("perfchart", (0, 0, 0, 0))
    inside = all(chart[0] <= r[0] and r[0] + r[2] <= chart[0] + chart[2]
                 and chart[1] <= r[1] and r[1] + r[3] <= chart[1] + chart[3] for r in rects)
    apart = all(not (a[0] < b[0] + b[2] and b[0] < a[0] + a[2] and a[1] < b[1] + b[3]
                     and b[1] < a[1] + a[3]) for i, a in enumerate(rects) for b in rects[i + 1:])
    check("...inside the chart, none overlapping", inside and apart, f"chart={chart} rects={rects}")

    if n < 3:
        check("the guest has at least three CPUs for the two-spinner check (RUNNER vm --cpus 4)",
              False, f"{n} online")
        return
    from PIL import Image
    cx, cy = win["content"]["x"], win["content"]["y"]
    shot = os.path.join(tmp, "taskmgr_cpu_lines.png")
    qmp.stable_pixels(shot)
    im = Image.open(shot).convert("RGB")
    # The swatch is the cell's first square, centred on the row.
    sw = [im.getpixel((cx + r[0] + 2, cy + r[1] + r[3] // 2)) for r in rects]
    ground = im.getpixel((cx + rects[0][0], cy + rects[0][1]))   # above the centred swatch
    check("each legend swatch has its own colour, none the ground",
          len(set(sw)) == n and ground not in sw, f"swatches={sw} ground={ground}")

    # KILLED BEFORE THIS RETURNS: left to run (600 rounds is minutes) they
    # hold two vCPUs and two table rows through every section after it.
    spinners = []
    for _ in range(2):
        m = re.search(r"as pid (\d+)", dbg.send("gui spawn /tests/spin_test 600") or "")
        if m:
            spinners.append(int(m.group(1)))
    try:
        check_spinners(dbg, qmp, n, tmp)
    finally:
        for pid in spinners:
            dbg.send(f"sh kill {pid}")
    def running():
        return [p for p in spinners if proc_state(dbg, p) not in (None, "exited", "zombie")]
    harness.poll(lambda: not running(), 5.0)
    left = running()
    check("...and both spinners are gone after it", len(spinners) == 2 and not left,
          f"spawned {spinners}, still running {left}")


def check_spinners(dbg, qmp, n, tmp):
    def busy(lay):
        vals = sorted((lay.get(f"cpuval{k}", 0) for k in range(n)), reverse=True)
        return vals[0] > 50 and vals[1] > 50 and all(v < 50 for v in vals[2:])
    lay = wait_layout(dbg, busy, timeout=12.0)
    vals = [lay.get(f"cpuval{k}") for k in range(n)]
    check("two spinners: two CPUs read over 50%, the others under it", busy(lay), f"{vals}")
    if busy(lay):
        # The deliverable picture: the page with both spinners on it.
        qmp.stable_pixels(os.path.join(tmp, "taskmgr_cpu_spinners.png"))
        print(f"  screenshot: {os.path.join(tmp, 'taskmgr_cpu_spinners.png')}")


def choose_speed(dbg, cx, cy, row):
    """View > Update speed > row (0 High, 1 Normal, 2 Low, 3 Paused)."""
    return choose_view(dbg, cx, cy, 1, row)


# The bar's items by page (tm_procs.c's and tm_services.c's BAR), as the
# toolbar's layout lines number them; the last is always the menu button.
STOP, CLOSE, KILL, DETAILS, PROCS_MENU = 3, 4, 5, 7, 8
SVC_START, SVC_STOP = 1, 2
PERF_MENU = 5


def button(i):
    return _layout[f"toolbar.button{i}"]


def choose_view(dbg, cx, cy, sub, row):
    """The menu button > View > the submenu at row `sub` (1 Update speed, 2
    Show) > `row`, by the menus' own reported rects: the button's popup is
    level 0 (File, View), View's rows level 1, their choices level 2."""
    lay = wait_layout(dbg, lambda l: f"toolbar.button{PERF_MENU}" in l)
    at = lay.get(f"toolbar.button{PERF_MENU if lay.get('page') == 1 else PROCS_MENU}")
    for key in ("menu.item0.1", f"menu.item1.{sub}", f"menu.item2.{row}"):
        if not at:
            return False
        _layout.pop(key, None)
        dbg.send("gui click %d %d" % (cx + at[0] + at[2] // 2, cy + at[1] + at[3] // 2))
        dbg.settle()
        at = wait_layout(dbg, lambda l: key in l).get(key)
    if not at:
        return False
    dbg.send("gui click %d %d" % (cx + at[0] + at[2] // 2, cy + at[1] + at[3] // 2))
    dbg.settle()
    return True


def glides_seen(dbg, seconds):
    """Every `perfchart.glides N` the app reported over `seconds`."""
    mark()
    deadline = time.time() + seconds
    while time.time() < deadline:
        layout(dbg)
        time.sleep(0.1)   # sleep-ok: the reports over a stretch of time ARE the measurement
    return [int(m.group(1)) for l in _lines
            for m in [re.search(r"taskmgr: layout perfchart\.glides (-?\d+)$", l)] if m]


def check_glide(dbg, qmp, win, tmp):
    """The CPU chart glides while it can be seen, and not otherwise; the
    update speed sets its interval, and Paused freezes it."""
    cx, cy = win["content"]["x"], win["content"]["y"]
    seen = glides_seen(dbg, 2.0)
    check("the CPU chart glides: whole-pixel moves between samples (its `glides`)",
          seen and max(seen) >= 1, f"glides reported {seen}")
    # The deliverable pair: two raw frames 100 ms apart.
    for i in range(2):
        qmp.screenshot(os.path.join(tmp, f"taskmgr_glide_{i}.png"), stable=False, settle=0.1)
    print(f"  frames: {os.path.join(tmp, 'taskmgr_glide_0.png')} and _1.png, 100 ms apart")

    # --- desktop.animations off: stepped, as before -------------------------
    mark()
    dbg.send("sh config set desktop.animations off")
    check("desktop.animations off reaches it (WIN_EV_SETTING)", wait_log(dbg, "taskmgr: animations off"))
    seen = glides_seen(dbg, 2.0)
    check("...and the chart no longer glides", not any(g > 0 for g in seen), f"glides reported {seen}")
    mark()
    dbg.send("sh config set desktop.animations on")
    check("back on, it glides again", wait_log(dbg, "taskmgr: glide on"))

    # --- minimized: no glide; restored: again --------------------------------
    tb = dbg.taskbar()
    buttons = tb.get("buttons", []) if isinstance(tb, dict) else []
    b = next((x for x in buttons if x.get("title") == "Task Manager"), None)
    if check("Task Manager has a taskbar button", b is not None):
        mark()
        dbg.send(f"gui click {b['cx']} {b['cy']}")
        dbg.settle()
        check("minimized, the window is told (WIN_EV_SUSPENDED) and stops gliding",
              wait_log(dbg, "suspended 1") and wait_log(dbg, "taskmgr: glide off"))
        mark()
        dbg.send(f"gui click {b['cx']} {b['cy']}")
        dbg.settle()
        check("...restored, it glides again",
              wait_log(dbg, "suspended 0") and wait_log(dbg, "taskmgr: glide on"))

    # --- View > Update speed -------------------------------------------------
    mark()
    ok = choose_speed(dbg, cx, cy, 2)
    lay = wait_layout(dbg, lambda l: l.get("perfchart.interval") == 4000)
    check("View > Update speed > Low: the chart's interval is 4 s",
          ok and wait_log(dbg, "taskmgr: update speed low, interval 4000 ms")
          and lay.get("perfchart.interval") == 4000, f"interval={lay.get('perfchart.interval')}")
    check("...saved in /home/user/.config/taskmgr.conf", "update_speed=low" in (dbg.send("sh cat /home/user/.config/taskmgr.conf") or ""))

    mark()
    ok = choose_speed(dbg, cx, cy, 3)
    check("Paused is chosen", ok and wait_log(dbg, "taskmgr: update speed paused"))
    chart = _layout.get("perfchart")
    if chart:
        box = (cx + chart[0], cy + chart[1], cx + chart[0] + chart[2], cy + chart[1] + chart[3])
        time.sleep(0.6)   # sleep-ok: the frozen state is what is compared
        a = qmp.stable_pixels(os.path.join(tmp, "taskmgr_paused_a.png"), box)
        time.sleep(1.2)   # sleep-ok: two samples at High would land in this
        b2 = qmp.stable_pixels(os.path.join(tmp, "taskmgr_paused_b.png"), box)
        check("...and the chart stands still: two frames 1.2 s apart are the same", a == b2)
    mark()
    dbg.key(KEY_F5)
    check("Refresh now (F5) samples once while Paused", wait_log(dbg, "taskmgr: refreshed"))
    # A tooltip comes up on a tick, and a Paused app ticks once a minute.
    rail, rh = _layout["rail"], _layout["rail.row_h"]
    _layout.pop("rail.tip", None)
    dbg.warp_cursor(qmp, cx + rail[0] + rail[2] // 2, cy + rail[1] + rh // 2)
    lay = wait_layout(dbg, lambda l: l.get("rail.tip") == "Processes")
    check("...and the rail's tooltip still comes up", lay.get("rail.tip") == "Processes", f"tip={lay.get('rail.tip')}")
    # The bar's own Update speed switch.
    mark()
    slot = _layout.get("speed.slot2")
    if check("the bar holds an Update speed switch", slot):
        dbg.send("gui click %d %d" % (cx + slot[0] + slot[2] // 2, cy + slot[1] + slot[3] // 2))
        dbg.settle()
        check("...and Low in it is the menu's Low", wait_log(dbg, "taskmgr: update speed low, interval 4000 ms"))
    # Normal last: the reopen below must bring it back (a persisted view
    # state is visited and restored -- docs/conventions/INDEX.md).
    mark()
    ok = choose_speed(dbg, cx, cy, 1)
    check("Normal is chosen", ok and wait_log(dbg, "taskmgr: update speed normal, interval 1000 ms"))


def finish():
    passed = sum(1 for _, ok, _ in checks if ok)
    failed = len(checks) - passed
    print(f"\ntaskmgr_test: {passed} passed, {failed} failed")
    return 1 if failed else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)   # --instance N, or the legacy --sock/--qmp-port
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--tmp", default=tempfile.gettempdir())
    args = ap.parse_args()
    port_guard.resolve_instance(args, "taskmgr_test")

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    print("task manager (pages, uui_table groups/tree, the verbs)")

    victim_pid = None
    for tok in (dbg.send(f"gui spawn {VICTIM}") or "").replace("\n", " ").split():
        if tok.isdigit():
            victim_pid = int(tok)
    dbg.settle()
    desktop_pid = next((int(line.split()[0]) for line in (dbg.send("sh ps") or "").splitlines()
                        if line.split()[-1:] == ["toywm"]), None)

    dbg.spawn(TASKMGR, "Task Manager")
    lay = wait_layout(dbg, lambda l: "table" in l and "table.row_h" in l and "order" in l)

    win = window(dbg)
    if not check("Task Manager opened, on its Processes page",
                 win is not None and lay.get("page") == 0, f"page={lay.get('page')}"):
        return finish()
    check("it is a ring-3 client", win["client_pid"] > 0, f"pid {win['client_pid']}")
    if not check("it reported its layout", "table" in lay and "view" in lay and "viewmode" in lay):
        return finish()
    cx, cy = win["content"]["x"], win["content"]["y"]

    def click(rect_or_xy):
        x, y = rect_or_xy
        dbg.send("gui click %d %d" % (cx + x, cy + y))
        dbg.settle()

    def centre(r):
        return (r[0] + r[2] // 2, r[1] + r[3] // 2)

    def row_y(view_index):
        """The middle of a row, scrolled into view first: the list is longer
        than the window. The wheel goes where the REAL pointer is."""
        tx, ty, tw, th = _layout["table"]
        rh, first = _layout["table.row_h"], ty + _layout["table.header_h"]
        page = (ty + th - first) // rh
        for _ in range(20):
            layout(dbg)
            top = _layout.get("table.top", 0)
            if top <= view_index < top + page:
                break
            dbg.warp_cursor(qmp, cx + tx + tw // 2, cy + first + rh)
            dbg.wheel(1 if view_index < top else -1)
            wait_layout(dbg, lambda l: l.get("table.top", 0) != top, timeout=2.0)
        return first + rh * (view_index - _layout.get("table.top", 0)) + rh // 2

    check("it lists more than one process", lay.get("rows", 0) >= 2, f"{lay.get('rows')} rows")

    # --- the Grouped view (the default) --------------------------------
    order = wait_layout(dbg, lambda l: victim_pid in l.get("order", [])).get("order", [])
    check("the spawned process is listed", victim_pid in order, f"order={order}")
    check("Grouped: an app sorts ABOVE init (Apps first, System last)",
          victim_pid in order and 1 in order and order.index(victim_pid) < order.index(1),
          f"order={order}")

    # --- List view, and sorting ------------------------------------------
    def set_view(i, name):
        click(centre(_layout[f"view.slot{i}"]))
        return wait_layout(dbg, lambda l: l.get("viewmode") == name and "order" in l)

    lay = set_view(2, "List")
    check("the List view is selected", lay.get("viewmode") == "List", f"view={lay.get('viewmode')}")
    hdr_y = _layout["table"][1] + _layout["table.header_h"] // 2
    pid_col = _layout.get("table.col1")
    name_col = _layout.get("table.col0")
    if not check("it reports each column's rect", pid_col and name_col):
        return finish()

    check("it starts sorted by Name ascending", lay.get("sort") == (0, 1), f"sort={lay.get('sort')}")
    click((pid_col[0] + pid_col[2] // 2, hdr_y))
    lay = wait_layout(dbg, lambda l: l.get("sort") == (1, 1) and "order" in l)
    asc = lay.get("order", [])
    # The kind rows (negative ids) trail in EITHER direction; the
    # processes before them are what the sort orders.
    procs = [p for p in asc if p > 0]
    tail = asc[len(procs):]
    check("clicking PID sorts by it, ascending", lay.get("sort") == (1, 1) and procs == sorted(procs)
          and asc[:len(procs)] == procs, f"sort={lay.get('sort')} order={asc}")
    click((pid_col[0] + pid_col[2] // 2, hdr_y))
    lay = wait_layout(dbg, lambda l: l.get("sort") == (1, -1) and "order" in l)
    desc = lay.get("order", [])
    check("clicking it again REVERSES it", lay.get("sort") == (1, -1)
          and desc == sorted(procs, reverse=True) + tail,
          f"sort={lay.get('sort')} order={desc}")

    # The arrow must not sit ON the right-aligned PID title: measured
    # unsorted (sort moved to Name), then sorted.
    click((name_col[0] + name_col[2] // 2, hdr_y))
    lay = wait_layout(dbg, lambda l: l.get("sort") == (0, 1))
    check("a DIFFERENT column starts ascending", lay.get("sort") == (0, 1), f"sort={lay.get('sort')}")
    ty = _layout["table"][1]
    rect = (cx + pid_col[0] + 3, cy + ty + 2, pid_col[2] - 6, _layout["table.header_h"] - 5)
    unsorted_ink = header_ink_x(qmp, f"{args.tmp}/tm_hdr_unsorted.png", rect)
    click((pid_col[0] + pid_col[2] // 2, hdr_y))
    lay = wait_layout(dbg, lambda l: l.get("sort") == (1, 1))
    sorted_ink = header_ink_x(qmp, f"{args.tmp}/tm_hdr_sorted.png", rect)
    check("the sort arrow does not overlap the column title",
          unsorted_ink and sorted_ink and sorted_ink[0] < unsorted_ink[0],
          f"title ink {unsorted_ink} unsorted, {sorted_ink} sorted")

    # --- the Tree view, and folding ----------------------------------------
    lay = set_view(1, "Tree")
    order = wait_layout(dbg, lambda l: l.get("viewmode") == "Tree" and "order" in l).get("order", [])
    check("Tree: init is the first row", order[:1] == [1], f"order={order}")
    if desktop_pid and desktop_pid in order and victim_pid in order:
        check("Tree: the spawned app is under the desktop that started it",
              order.index(desktop_pid) < order.index(victim_pid), f"order={order}")
        # Fold the desktop: its row's expander is one indent in (init is
        # depth 0, the desktop depth 1); an indent is the font's height.
        indent = round(_layout["table.row_h"] * 4 / 7)   # tm_row_h()'s own share
        d = order.index(desktop_pid)
        mark()
        click((_layout["table.col0"][0] + 4 + indent + indent // 2, row_y(d)))
        folded = wait_layout(dbg, lambda l: victim_pid not in l.get("order", [victim_pid]))
        check("clicking the desktop's expander folds its children away",
              wait_log(dbg, f"toggled pid {desktop_pid}")
              and victim_pid not in folded.get("order", []),
              f"order={folded.get('order')}")
        # THE SELECTION MOVES TO THE PARENT when its row folds away: select
        # the child in List view, then go back to Tree.
        set_view(2, "List")
        lo = wait_layout(dbg, lambda l: victim_pid in l.get("order", []))
        mark()
        click((_layout["table"][0] + 60, row_y(lo["order"].index(victim_pid))))
        wait_log(dbg, f"selected pid {victim_pid}")
        mark()
        set_view(1, "Tree")
        check("folding a selected child away moves the selection to its parent",
              wait_log(dbg, f"selection moved to pid {desktop_pid}"))
        order = wait_layout(dbg, lambda l: l.get("viewmode") == "Tree").get("order", order)
        d = order.index(desktop_pid)
        click((_layout["table.col0"][0] + 4 + indent + indent // 2, row_y(d)))
        opened = wait_layout(dbg, lambda l: victim_pid in l.get("order", []))
        check("...and clicking it again brings them back", victim_pid in opened.get("order", []),
              f"order={opened.get('order')}")

    # --- the filter ----------------------------------------------------------
    lay = set_view(2, "List")
    click(centre(_layout["search"]))
    for ch in "uidemo":
        dbg.key(ch)
    lay = wait_layout(dbg, lambda l: l.get("order") == [victim_pid])
    check("typing in the filter leaves only the matching process",
          lay.get("order") == [victim_pid], f"order={lay.get('order')}")
    for _ in range(6):
        dbg.key(K_BACKSPACE)
    lay = wait_layout(dbg, lambda l: len(l.get("order", [])) >= 2)
    check("...and clearing it brings every process back", len(lay.get("order", [])) >= 2,
          f"order={lay.get('order')}")

    # --- resize: the table follows in BOTH axes -----------------------------
    win = window(dbg)
    before = _layout["table"]
    grip = (win["x"] + win["w"] - 1 + 4, win["y"] + win["h"] - 1 + 4)
    # As far as the screen allows: a window that opens wide has less room.
    scr = dbg.state()["screen"]
    grow_x = max(40, min(120, scr["w"] - (win["x"] + win["w"]) - 8))
    # What is left above the taskbar: a window opened tall (the menu bar
    # took a row) has little, and a drag past the work area is clamped.
    grow_y = max(16, min(160, scr["h"] - (win["y"] + win["h"]) - 60))
    dbg.send("gui drag %d %d %d %d" % (grip[0], grip[1], grip[0] + grow_x, grip[1] + grow_y))
    dbg.settle()
    after = wait_layout(dbg, lambda l: l["table"][2] - before[2] >= grow_x * 0.6
                        and l["table"][3] - before[3] >= grow_y * 0.6)["table"]
    check("the table WIDENS with the window", after[2] - before[2] >= grow_x * 0.6,
          f"+{after[2] - before[2]}px of ~{grow_x}")
    check("the table GROWS TALLER with the window", after[3] - before[3] >= grow_y * 0.6,
          f"+{after[3] - before[3]}px of ~{grow_y}")
    win = window(dbg)
    cx, cy = win["content"]["x"], win["content"]["y"]

    # --- selecting the victim: by its place in the reported order -----------
    lay = wait_layout(dbg, lambda l: victim_pid in l.get("order", []))
    order = lay.get("order", [])
    mark()
    if victim_pid in order:
        click((_layout["table"][0] + 60, row_y(order.index(victim_pid))))
    if not check("clicking its row selects it",
                 wait_log(dbg, f"selected pid {victim_pid}"), f"order={order}"):
        return finish()

    # The keyboard reaches the table: an arrow moves off the row, and a
    # letter seeks back by NAME (the seek column is Name, not PID).
    at_end = order.index(victim_pid) == len(order) - 1
    mark()
    dbg.key(K_UP if at_end else K_DOWN)
    check("an arrow key reaches the table", wait_log(dbg, "selected pid "))
    mark()
    dbg.key("u")
    check("typing a letter seeks by NAME",
          wait_log(dbg, f"selected pid {victim_pid}"), "`u` did not select uidemo")

    # --- Stop and Continue ---------------------------------------------------
    stop = _layout.get(f"toolbar.button{STOP}")
    if check("it reported its buttons", stop and f"toolbar.button{KILL}" in _layout):
        mark()
        click(centre(stop))
        wait_log(dbg, f"stopped pid {victim_pid}")
        time.sleep(0.5)
        layout(dbg)
        check("Stop stops it (ps says so)", proc_state(dbg, victim_pid) == "stopped",
              f"ps state {proc_state(dbg, victim_pid)}")
        check("...with ONE signal per click",
              sum(1 for l in _lines if f"stopped pid {victim_pid}" in l) == 1,
              f"{sum(1 for l in _lines if f'stopped pid {victim_pid}' in l)} lines")
        click(centre(stop))
        wait_log(dbg, f"continued pid {victim_pid}")
        check("the same button now continues it", proc_state(dbg, victim_pid) not in (None, "stopped"),
              f"ps state {proc_state(dbg, victim_pid)}")

        # --- Force Quit: asked about, by name -----------------------------
        #
        # The box logs its layout once: a second one that is the same logs
        # nothing, so both buttons are read from the first -- and nothing may
        # read (and so clear) the log between the click and that.
        rects = {}

        def ask(label):
            dbg.send("gui click %d %d" % (cx + button(KILL)[0] + 20, cy + button(KILL)[1] + 14))
            dbg.settle()
            for b in ("Cancel", "Force Quit"):
                rects[b] = rects.get(b) or dbg.msgbox_button("Force Quit", b)
            r = rects[label]
            if not r or not dbg.wait_window("Force Quit", 10.0):
                return False
            dbg.click(r["x"] + r["w"] // 2, r["y"] + r["h"] // 2)
            return dbg.wait_gone("Force Quit", 10.0)
        check("Force Quit opens a dialog, and Cancel closes it", ask("Cancel"))
        check("...with the process left alone", wait_log(dbg, f"kept pid {victim_pid}")
              and proc_state(dbg, victim_pid) is not None, f"ps state {proc_state(dbg, victim_pid)}")
        check("Force Quit in the dialog answers it", ask("Force Quit"))
        check("...ends the process", harness.poll(lambda: proc_state(dbg, victim_pid) is None, 5.0),
              f"ps state {proc_state(dbg, victim_pid)}")
        check("...and says so in the log", wait_log(dbg, f"killed pid {victim_pid}"))

    # --- the context menu's "Go to service" -----------------------------
    #
    # It once only switched pages, leaving the user to find the service.
    # netd is a service; its row is found by pid in the reported order,
    # and the menu's LAST row is chosen by keyboard (Up from none wraps
    # to it), so no menu geometry is derived here.
    netd = next((int(l.split()[0]) for l in (dbg.send("sh ps") or "").splitlines()
                 if l.split()[-1:] == ["netd"]), None)
    # An order WITHOUT the process just force-quit: the one before it
    # lists the victim, and every row after it is one off.
    lay = wait_layout(dbg, lambda l: netd in l.get("order", [])
                      and victim_pid not in l.get("order", []))
    if netd in lay.get("order", []) and lay.get("viewmode") == "List":
        mark()
        y = row_y(lay["order"].index(netd))
        dbg.send("gui rclick %d %d" % (cx + _layout["table"][0] + 60, cy + y))
        dbg.settle()
        # The menu is the APP's popup, opened on the release: a client
        # round trip after the WM goes quiet, so settle() alone is early
        # and the key lands on the table instead.
        time.sleep(0.8)
        dbg.key(K_UP)
        dbg.key("0x0a")
        lay = wait_layout(dbg, lambda l: l.get("page") == 2, timeout=3.0)
        check("'Go to service' opens Services WITH that service selected",
              lay.get("page") == 2 and wait_log(dbg, "service selected netd"),
              f"page={lay.get('page')} netd={netd} row={lay['order'].index(netd)} "
              f"log: {[l.split('] ')[-1] for l in _lines if 'taskmgr:' in l and 'layout' not in l][-6:]}")
        rail = _layout.get("rail")
        rh = _layout.get("rail.row_h")
        if rail and rh:   # back to Processes, where the next section starts
            click((rail[0] + rail[2] // 2, rail[1] + rh // 2))
            wait_layout(dbg, lambda l: l.get("page") == 0)
    else:
        check("netd is listed, to go to its service", False, f"netd={netd}")

    # --- memory that adds up -------------------------------------------------
    # The text oracle first: meminfo's four kinds must sum to its "used".
    used, kinds, mi = meminfo_kinds(dbg)
    check("meminfo lists four kinds of memory in use", kinds and len(kinds) == 4, mi[-300:])
    if used and kinds and len(kinds) == 4:
        # Kernel is the remainder, so "they sum to used" would hold by
        # construction. These can fail: each names memory a broken count
        # would misplace.
        scr = dbg.state()["screen"]
        driver = re.search(r"Driver:\s+(\S+)", dbg.send("sh lsdisplay") or "")
        if driver and driver.group(1) == "bochs":
            # bochs holds no RAM of its own: Graphics is the console's
            # back buffer, to the page.
            back = (scr["w"] * scr["h"] * 4 + 4095) // 4096 * 4096
            check("Graphics is exactly the console's back buffer (bochs)",
                  abs(kinds["graphics"] - back) < 64 << 10,
                  f"graphics {kinds['graphics']:.0f} back buffer {back}")
        tm = window(dbg)
        if tm:
            bufs = 2 * tm["content"]["w"] * tm["content"]["h"] * 4
            check("Shared holds at least Task Manager's own two window buffers",
                  kinds["shared"] >= bufs * 0.98, f"shared {kinds['shared']:.0f} buffers {bufs}")
        check("...with the apps and the kernel both non-zero",
              kinds["apps"] > 0 and kinds["kernel"] > 0, str(kinds))

    # The kind rows: listed, selectable, and beyond every verb.
    lay = set_view(2, "List")
    order = wait_layout(dbg, lambda l: -1 in l.get("order", [])).get("order", [])
    check("Processes lists Kernel, Graphics and Shared memory as rows",
          all(k in order for k in (-1, -2, -3)), f"order={order}")
    if -1 in order and f"toolbar.button{KILL}" in _layout:
        mark()
        click((_layout["table"][0] + 60, row_y(order.index(-1))))
        check("the Kernel row can be selected", wait_log(dbg, "selected pid -1"))
        mark()
        click(centre(button(KILL)))
        dbg.settle(1.0)
        check("Force Quit is greyed for a kind row: nothing asked",
              window(dbg, "Force Quit") is None and not log_has(dbg, "asking to kill"))

    # --- the details pane's toggle: the bar's button, and F9 -----------------
    def details_w():
        return _layout["table"][2]
    wide = details_w()
    mark()
    click(centre(button(DETAILS)))
    lay = wait_layout(dbg, lambda l: l["table"][2] > wide)
    check("the Details button hides the pane, and the table takes its room", lay["table"][2] > wide,
          f"{wide} -> {lay['table'][2]}")
    check("...saved", "details=off" in (dbg.send("sh cat /home/user/.config/taskmgr.conf") or ""))
    dbg.key(KEY_F9)
    dbg.settle()
    lay = wait_layout(dbg, lambda l: l["table"][2] == wide)
    check("F9 brings it back", lay["table"][2] == wide, f"{lay['table'][2]}, was {wide}")

    # --- View > Show: whose processes ------------------------------------------
    #
    # The desktop runs as `user` and init as root (docs/design/users-design.md),
    # so Mine (Task Manager's own user, the desktop's) keeps the desktop
    # and Task Manager and drops init and the kind rows; System the
    # reverse. A filter that read no uid would show both or neither.
    tm_pid = win["client_pid"]

    def set_show(row, word):
        # The FIRST order after the show line: one already in flight when
        # the click landed is the old filter's.
        mark()
        if not choose_view(dbg, cx, cy, 2, row):
            return None
        deadline = time.time() + 4.0
        while time.time() < deadline:
            layout(dbg)
            at = next((k for k, l in enumerate(_lines) if f"taskmgr: show {word}" in l), None)
            after = [] if at is None else [l for l in _lines[at:] if "taskmgr: order " in l]
            if after:
                return [int(v) for v in after[0].split("taskmgr: order ", 1)[1].split()
                        if re.fullmatch(r"-?\d+", v)]
            time.sleep(0.05)   # sleep-ok: the poll interval of a wait on the order line
        return []

    try:
        mine = set_show(1, "mine")
        check("View > Show > My processes: the desktop and Task Manager itself",
              mine is not None and desktop_pid in mine and tm_pid in mine, f"order={mine}")
        check("...and not init (root) or the kind rows",
              mine is not None and 1 not in mine and -1 not in mine, f"order={mine}")
        saved = dbg.send("sh cat /home/user/.config/taskmgr.conf") or ""
        check("...saved", "show=mine" in saved, saved.strip())
        system = set_show(2, "system")
        check("View > Show > System processes: init and the kind rows, not the desktop's",
              system is not None and 1 in system and -1 in system and desktop_pid not in system
              and tm_pid not in system, f"order={system}")
        every = set_show(0, "all")
        check("View > Show > All processes: both again",
              every is not None and 1 in every and desktop_pid in every, f"order={every}")
    finally:
        # A failed step left Show filtered for every later Task Manager on
        # this image: put All back whatever happened.
        if "show=all" not in (dbg.send("sh cat /home/user/.config/taskmgr.conf") or ""):
            choose_view(dbg, cx, cy, 2, 0)

    # --- Performance -------------------------------------------------------
    rail = _layout.get("rail")
    rh = _layout.get("rail.row_h")
    if check("it reported its navigation rail", rail and rh):
        # The rail is icons only: a page's name is its tooltip, on the REAL
        # pointer's hover.
        dbg.warp_cursor(qmp, cx + rail[0] + rail[2] // 2, cy + rail[1] + 2 * rh + rh // 2)
        lay = wait_layout(dbg, lambda l: l.get("rail.tip") == "Services")
        check("resting on the rail names the page", lay.get("rail.tip") == "Services", f"tip={lay.get('rail.tip')}")
        click((rail[0] + rail[2] // 2, rail[1] + rh + rh // 2))
        lay = wait_layout(dbg, lambda l: l.get("page") == 1 and "devices" in l)
        check("the rail opens Performance", lay.get("page") == 1, f"page={lay.get('page')}")
        check_cpu_page(dbg, qmp, win, args.tmp)
        check_glide(dbg, qmp, window(dbg) or win, args.tmp)
        n = lay.get("devices.count", 0)
        check("it lists CPU, Memory, Disk and at least one network card", n >= 4, f"{n} devices")
        if n >= 4:
            dv, ih = _layout["devices"], _layout["devices.item_h"]
            # Memory: the composition bar, held against meminfo's numbers.
            click((dv[0] + dv[2] // 2, dv[1] + ih + ih // 2))
            lay = wait_layout(dbg, lambda l: l.get("device", (0,))[0] == 1 and "memcomp.seg3" in l)
            segs = [lay.get(f"memcomp.seg{i}") for i in range(4)]
            if check("Memory shows a four-part composition bar", all(segs) and "memcomp" in lay,
                     f"segs={segs}"):
                bar = lay["memcomp"]
                widths = [sg[2] for sg in segs]
                check("...whose parts fill the bar edge to edge",
                      segs[0][0] == bar[0] + 1 and segs[3][0] + segs[3][2] == bar[0] + bar[2] - 1,
                      f"bar={bar} segs={segs}")
                # Read again NOW: the numbers drift while the test runs.
                _, kinds, _ = meminfo_kinds(dbg)
                if kinds and len(kinds) == 4:
                    vals = [kinds[k] for k in ("apps", "shared", "graphics", "kernel")]
                    inner = bar[2] - 2
                    want = [inner * v / sum(vals) for v in vals]
                    check("...in meminfo's proportions (each part within 4 px)",
                          all(abs(w - x) <= 4 for w, x in zip(widths, want)),
                          f"widths={widths} want={[round(x) for x in want]}")
            # Free page reporting is on (RUNNER vm --balloon), so Memory
            # says how much of Available the host holds.
            lay = wait_layout(dbg, lambda l: "Returned to host" in l.get("stats", []))
            stats = lay.get("stats", [])
            check("Memory shows Returned to host, after Available",
                  "Available" in stats and "Returned to host" in stats
                  and stats.index("Returned to host") == stats.index("Available") + 1,
                  f"stats={stats}")
            # Disk: bytes AND operations, and who is doing it (base/uprocio.h).
            click((dv[0] + dv[2] // 2, dv[1] + 2 * ih + ih // 2))
            lay = wait_layout(dbg, lambda l: l.get("device", (0,))[0] == 2
                              and "perfops" in l and "topdisk" in l)
            ops, top = lay.get("perfops", (0, 0, 0, 0)), lay.get("topdisk", (0, 0, 0, 0))
            check("Disk shows an Operations chart beside Bytes, and its top users",
                  lay.get("device") == (2, "Disk") and ops[2] > 0 and top[2] > 0 and top[3] > 0,
                  f"device={lay.get('device')} perfops={ops} topdisk={top}")
            click((dv[0] + dv[2] // 2, dv[1] + 3 * ih + ih // 2))
            lay = wait_layout(dbg, lambda l: l.get("device", (0,))[0] == 3 and "connlog" in l)
            check("selecting the card shows Ethernet and its connection log",
                  lay.get("device") == (3, "Ethernet") and "connlog" in lay,
                  f"device={lay.get('device')}")

            # The host asks for a quarter of the guest (QMP balloon): the
            # lent memory leaves the total, as Linux counts it, and gets a
            # row. A quarter, so the GUI guest keeps room and nothing is
            # ended -- checked, or every later check runs on a changed machine.
            size = qmp._cmd({"execute": "query-balloon"}).get("return", {}).get("actual", 0)

            def config_num(key):
                out = dbg.send(f"sh config get {key}") or ""
                return next((int(t) for t in out.split() if t.isdigit()), None)

            def lent():
                return config_num("mem.host.lent")
            kills = config_num("mem.oom.kills")
            qmp._cmd({"execute": "balloon", "arguments": {"value": size - size // 4}})
            check("the host's request for a quarter of the guest is met",
                  harness.poll(lambda: lent() == size // 4, 60), f"lent={lent()}")
            click((dv[0] + dv[2] // 2, dv[1] + ih + ih // 2))
            lay = wait_layout(dbg, lambda l: "Lent to host" in l.get("stats", []))
            sub = lay.get("subtitle", "")
            m = re.match(r"([\d.]+) (KiB|MiB|GiB) usable", sub)
            usable = float(m.group(1)) * {"KiB": 1 << 10, "MiB": 1 << 20, "GiB": 1 << 30}[m.group(2)] \
                if m else size
            check("lent to the host: a Lent to host row, and the usable total drops by it",
                  "Lent to host" in lay.get("stats", []) and "lent to the host" in sub
                  and usable <= size * 0.8,
                  f"stats={lay.get('stats')} subtitle={sub!r} guest {size >> 20} MiB")
            qmp._cmd({"execute": "balloon", "arguments": {"value": size}})
            check("...and the host gives it all back, having ended nothing",
                  harness.poll(lambda: lent() == 0, 60) and config_num("mem.oom.kills") == kills,
                  f"lent={lent()} kills {kills} -> {config_num('mem.oom.kills')}")

        # --- Services -----------------------------------------------------
        click((rail[0] + rail[2] // 2, rail[1] + 2 * rh + rh // 2))
        lay = wait_layout(dbg, lambda l: l.get("page") == 2 and "svctable" in l
                          and "svctable.row_h" in l)
        check("the rail opens Services, listing init's services",
              lay.get("page") == 2 and lay.get("svc_count", 0) >= 5, f"{lay.get('svc_count')} services")
        names = sorted(line.split()[0] for line in (dbg.send("sh service --all") or "").splitlines()
                       if line and not line.startswith("#") and len(line.split()) > 2)
        if SERVICE in names and service_state(dbg, SERVICE) == "running":
            st = _layout["svctable"]
            y = st[1] + _layout["svctable.header_h"] + _layout["svctable.row_h"] * names.index(SERVICE) \
                + _layout["svctable.row_h"] // 2
            mark()
            click((st[0] + 40, y))
            check(f"clicking {SERVICE}'s row selects it", wait_log(dbg, f"service selected {SERVICE}"))
            mark()
            click(centre(button(SVC_STOP)))
            deadline = time.time() + 5.0
            while service_state(dbg, SERVICE) != "stopped" and time.time() < deadline:
                time.sleep(0.2)
            check("Stop stops the service (`service list` says so)",
                  service_state(dbg, SERVICE) == "stopped", service_state(dbg, SERVICE))
            wait_log(dbg, f"service stop {SERVICE}")
            time.sleep(0.5)   # a duplicate would follow within the same click
            layout(dbg)
            check("...with ONE request per click",
                  sum(1 for l in _lines if f"service stop {SERVICE}" in l) == 1,
                  "; ".join(l for l in _lines if "service stop" in l))
            # Task Manager's own view must have caught up, or Start is
            # still greyed out and the click is rightly ignored.
            wait_log(dbg, f"service {SERVICE} state stopped")
            click(centre(button(SVC_START)))
            deadline = time.time() + 5.0
            while service_state(dbg, SERVICE) != "running" and time.time() < deadline:
                time.sleep(0.2)
            ok = service_state(dbg, SERVICE) == "running"
            why = "" if ok else " | " + " ; ".join(
                l.strip() for l in (dbg.send("sh dmesg") or "").splitlines()
                if "taskmgr: service" in l)[-600:]
            check("Start brings it back", ok, f"{service_state(dbg, SERVICE)}{why} | "
                  f"clicked svc_start at {button(SVC_START)}")
        else:
            check(f"{SERVICE} is listed and running, to stop and start", False, f"{names}")

    # --- COLUMNS: chosen from the header's menu, dragged, remembered --------
    #
    # The menu is driven by the KEYBOARD (Down, Enter): its rows are not in
    # the layout log, and a menu the keys cannot drive is a bug of its own.
    # The drag uses the REAL pointer (DebugConsole.drag_real): a client
    # never sees `gui drag`'s injected motion. The result is read back from
    # /home/user/.config/taskmgr.conf, the app's own saved layout (uui_table.h), and
    # after the restart below from the table's geometry.
    def conf():
        return dbg.send("sh cat /home/user/.config/taskmgr.conf") or ""

    rail = _layout.get("rail")
    rh = _layout.get("rail.row_h")
    if rail and rh:
        click((rail[0] + rail[2] // 2, rail[1] + rh // 2))
    # Columns by DECLARED index (tm_procs.c's COLUMNS): User is 3, so CPU
    # is 4 and Read and Write 7 and 8.
    lay = wait_layout(dbg, lambda l: l.get("page") == 0 and "table.col8" in l)
    if check("back on Processes, with the Read and Write columns",
             "table.col8" in lay and lay["table.col7"][2] > 0 and lay["table.col8"][2] > 0,
             f"col7={lay.get('table.col7')} col8={lay.get('table.col8')}"):
        t, hh = lay["table"], lay["table.header_h"]
        head_y = t[1] + hh // 2
        pid = lay["table.col1"]
        dbg.rclick(cx + pid[0] + pid[2] // 2, cy + head_y)
        dbg.settle()
        dbg.key(K_DOWN)
        dbg.key("0x0a")
        dbg.settle()
        c = conf()
        check("the header's menu hides PID (Down skips the locked Name), and it is saved",
              "-pid" in c and "name," in c, c.strip())
        cpu, wr = lay["table.col4"], lay["table.col8"]
        dbg.drag_real(qmp, cx + cpu[0] + cpu[2] // 2, cy + head_y,
                      cx + wr[0] + wr[2] + 10, cy + head_y, steps=8)
        c = conf()
        order = [w.lstrip("-") for w in c.strip().split("=", 1)[-1].split(",")]
        check("dragging CPU past Write moves it there, and it is saved",
              "cpu" in order and "write" in order and order.index("cpu") == order.index("write") + 1,
              c.strip())
        check("...and the drag did not sort by CPU",
              _layout.get("sort", (0, 0))[0] != 4, f"sort={_layout.get('sort')}")

    # --- NARROW: the Name column keeps its room ----------------------------
    #
    # The details pane steps aside when the table would squeeze Name. A
    # DRAG cannot test it: the window will not shrink below its natural
    # width. A REMEMBERED size can go below it -- the laptop reopened
    # Task Manager at a size saved before this layout, under a larger
    # face, and Name came out zero pixels wide -- so the size is seeded
    # the same way (/home/user/.config/windows.conf, keyed by its path) and the app is
    # opened again into it.
    tm = window(dbg)
    if tm:
        dbg.send(f"sh kill {tm['client_pid']}")
        deadline = time.time() + 5.0
        while window(dbg) and time.time() < deadline:
            time.sleep(0.1)
    # WRITTEN, not appended, and after a pause: the desktop records the
    # closing window's own geometry, and a line appended before that
    # write loses to it.
    time.sleep(1.0)
    dbg.write_lines("/home/user/.config/windows.conf", ["/bin/wm/system/taskmgr=40,60,600,420"])
    time.sleep(0.5)
    _layout.clear()
    dbg.spawn(TASKMGR, "Task Manager")
    narrow = wait_layout(dbg, lambda l: "table.col0" in l and "table.row_h" in l
                         and f"toolbar.button{PROCS_MENU}" in l
                         and l["table.col0"][2] >= 4 * l["table.row_h"], timeout=5.0)
    w = window(dbg)
    name_w = narrow.get("table.col0", (0, 0, 0, 0))[2]
    bk = [narrow.get(f"toolbar.button{i}", (0, 0, 0, 0)) for i in (KILL, PROCS_MENU)]
    check("a remembered 600 px size: Name keeps its room",
          w is not None and name_w >= 4 * narrow.get("table.row_h", 99),
          f"window {w and w['w']} px, Name {name_w} px")
    # ...and the bar is all there: the filter gives way, nothing folds.
    check("...and Force Quit and the menu button are in the bar, inside the window",
          w is not None and all(b[2] > 0 and b[0] + b[2] <= w["content"]["w"] for b in bk),
          f"{bk} of {w and w['content']['w']}")
    check("...and its update speed: Normal, chosen before it closed",
          wait_log(dbg, "taskmgr: update speed normal, interval 1000 ms"))
    # High again, as every later run expects.
    if w:
        mark()
        ok = choose_speed(dbg, w["content"]["x"], w["content"]["y"], 0)
        check("...and High again, saved",
              ok and wait_log(dbg, "taskmgr: update speed high")
              and "update_speed=high" in (dbg.send("sh cat /home/user/.config/taskmgr.conf") or ""))
    # The columns chosen above came back with it: PID still hidden, CPU
    # still after Write.
    pid, cpu, wr = (narrow.get(f"table.col{i}", (0, 0, 0, 0)) for i in (1, 4, 8))
    check("a reopened Task Manager keeps its columns: PID hidden, CPU after Write",
          pid[2] == 0 and cpu[2] > 0 and cpu[0] >= wr[0] + wr[2],
          f"pid={pid} cpu={cpu} write={wr}")

    # --- it survived its own operation -----------------------------------
    check("Task Manager is still running", window(dbg) is not None)
    check("the desktop is still alive", dbg.json("gui state --json") is not None)
    return finish()


if __name__ == "__main__":
    sys.exit(main())
