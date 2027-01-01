#!/usr/bin/env python3
"""The File Manager's Operations panel (ui/uui_transfers.h over fm_jobs.c):
a copy's progress in bytes for the WHOLE operation, Pause and Resume, and
the operations waiting behind it -- asserted from the panel's own report
(`ops.state <row> <state> <got> <total> <rate>`) and from the disk.

The fixture is /pg/src: big/ holding COPIES of first-boot.mpg (tens of
MB, so a copy lasts long enough to pause under TCG), small.txt and
other.txt; the destination /pg/dst starts empty.

1. **F5 on big/ shows one running row whose total is every byte in it**
   -- the counting pass, exact, not one file's size.
2. **It moves**: the bytes done grow, and a rate is measured.
3. **Pause holds it**: the row says paused, and the bytes done do not move
   for over a second -- the control a Pause that only relabelled would fail.
4. **Two more copies wait behind it** (small.txt, other.txt), each a
   waiting row; **Cancel on other.txt's row takes it out**.
5. **Resume goes on** from where it stopped.
   Throughout, the window's TASKBAR BUTTON says the same (fm_job_taskbar()):
   the fraction while it runs, paused at the row's own fraction, and no
   bar once everything ends.
6. **Everything ends**: the panel goes, big/'s copies are whole on disk,
   small.txt was copied after it -- and other.txt, cancelled while it
   waited, was not.
"""

RUNNER = {
    "name": "fmprogress",
    "covers": "Operations panel: a copy's bytes for the whole job, Pause holds it, copies wait in turn, one cancelled while waiting",
}

import argparse
import re
import sys
import time

import os  # noqa: E402
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import ls_long  # noqa: E402 -- /bin/ls -l's columns
import filemanager_test as fm
from gui_debug import enter_gui, DebugConsole          # noqa: E402
from qmp_test import QMPSession                        # noqa: E402
import port_guard  # noqa: E402
from harness import Results  # noqa: E402

ROOT = "/pg"
VIDEO = "/usr/share/videos/first-boot.mpg"
# ~200 MB at a pace THE TEST SETS, so about ten seconds on any host: Pause has
# to land while the copy runs, and a bigger fixture was outrun twice.
COPIES = 24
COPY_BPS = 20_000_000
RUNNING, PAUSED, QUEUED = 0, 4, 5   # enum uui_xfer_state
EV_PAUSE, EV_RESUME = 4, 5          # UUI_XFER_EV_*


def fm_bar(dbg):
    """The File Manager's taskbar button's progress report, or None."""
    tb = dbg.json("gui taskbar --json") or {}
    b = next((b for b in tb.get("buttons", []) if b.get("app_id") == "files"), None)
    return b and b.get("progress")


def wait_bar(dbg, pred, timeout=8.0):
    deadline = time.time() + timeout
    p = fm_bar(dbg)
    while not pred(p) and time.time() < deadline:
        time.sleep(0.2)   # sleep-ok: polling the WM's report for pred
        p = fm_bar(dbg)
    return p


def size_of(dbg, path):
    """`ls -l`'s size column, or None."""
    files = [e for e in ls_long.entries(dbg.send(f"sh ls -l {path}") or "") if e["type"] == "-"]
    return files[0]["size"] if files else None


def setup(dbg):
    dbg.user_dir(ROOT)
    dbg.as_user(f"mkdir {ROOT}/src {ROOT}/src/big {ROOT}/dst")
    for i in range(COPIES):
        dbg.as_user(f"cp {VIDEO} {ROOT}/src/big/v{i}.mpg")
    dbg.write_lines(f"{ROOT}/src/small.txt", ["small but whole"])
    dbg.write_lines(f"{ROOT}/src/other.txt", ["never copied"])


def select(dbg, win, name):
    """Type-ahead to `name` in the active pane, as a person picks a row."""
    dbg.key(fm.K_HOME)
    dbg.type_ahead(name)
    return fm.wait_layout(dbg, win, lambda l: l.selected == name, timeout=6.0)


def click(dbg, qmp, lay, r):
    # NOT SETTLED: a copy is work until it ends, and this test acts while
    # one runs; what each click changes is polled for below.
    dbg.warp_cursor(qmp, lay.ox + r[0] + r[2] // 2, lay.oy + r[1] + r[3] // 2, settle=False)
    time.sleep(0.3)
    qmp.click()


def run(dbg, qmp, res):
    try:
        checks(dbg, qmp, res)
    finally:
        qmp.throttle_disk()


def checks(dbg, qmp, res):
    setup(dbg)
    one = size_of(dbg, VIDEO)
    res.check("the fixture's video has a size", one is not None, "ls -l said nothing")
    if one is None:
        return
    want_total = one * COPIES
    dbg.write_lines(fm.FILES_CONF, ["panes=2", "tree=0", "left_view=details",
                                    "right_view=details", "details_pane=0"])
    win = dbg.spawn(f"{fm.SPAWN_PATH} {ROOT}/src {ROOT}/dst", fm.TITLE)
    res.check("the File Manager opens", win is not None, "no window")
    if not win:
        return
    fm.wait_layout(dbg, win, lambda l: l.dir.get(0) == f"{ROOT}/src" and l.rows.get(0, 0) >= 4)
    time.sleep(0.5)

    # 1.
    res.check("big/ is selected", select(dbg, win, "big") is not None, "type-ahead missed")
    dbg.send("sh config set kernel.drop_caches drop")   # so the copy READS at the disk's pace too
    qmp.throttle_disk(bps=COPY_BPS)
    # NOT SETTLED: the copy is work (uapp_thread_start), and settle() would
    # wait for it to END -- this test has to act while it runs.
    dbg.key(fm.K_F5, settle=False)
    lay = fm.wait_layout(dbg, win, lambda l: 0 in l.ops and l.ops[0][0] == RUNNING
                         and l.ops[0][2] > 0 and l.ops[0][1] > 0, timeout=20.0) or fm.last_layout()
    row = lay.ops.get(0) if lay else None
    res.check("F5 shows a running row whose total is every byte in big/",
              row is not None and row[2] == want_total, f"row={row} want total {want_total}")

    # 2.
    lay2 = fm.wait_layout(dbg, win, lambda l: 0 in l.ops and row and l.ops[0][1] > row[1]
                          and l.ops[0][3] > 0, timeout=10.0) or fm.last_layout()
    row2 = lay2.ops.get(0) if lay2 else None
    res.check("it moves: the bytes done grow, and a rate is measured",
              row2 is not None and row is not None and row2[1] > row[1] and row2[3] > 0,
              f"before={row} after={row2}")
    bar = wait_bar(dbg, lambda p: p is not None and p["state"] == "normal" and 0 < p["permille"] < 1000)
    res.check("...and its taskbar button shows the copy's fraction",
              bar is not None and bar["state"] == "normal" and 0 < bar["permille"] < 1000, f"bar={bar}")

    # 3. The Pause button from a frame that HAS it: under load an idle
    # poll can hand back an older frame.
    lay = fm.wait_layout(dbg, win, lambda l: 0 in l.opsact2 and l.ops.get(0, (None,))[0] == RUNNING,
                         timeout=6.0) or lay2
    act = lay.opsact2.get(0) if lay else None
    if act and act[0] == EV_PAUSE:
        click(dbg, qmp, lay, act[1])
    lay = fm.wait_layout(dbg, win, lambda l: 0 in l.ops and l.ops[0][0] == PAUSED, timeout=6.0) \
        or fm.last_layout()
    paused = lay.ops.get(0) if lay else None
    res.check("Pause: the row says paused",
              paused is not None and paused[0] == PAUSED, f"pause={act} row={paused}")
    # PAUSE HOLDS AT THE NEXT CHUNK: the one being written when it was
    # pressed still lands (64 KiB, ufileop's buffer). Measured from a frame
    # taken after that, the bytes must not move at all.
    time.sleep(0.5)
    settled = fm.layout_now(dbg, win) or fm.last_layout()
    if settled and settled.ops.get(0, (None,))[0] == PAUSED:
        paused = settled.ops[0]
    time.sleep(1.5)
    later = fm.layout_now(dbg, win) or fm.last_layout()
    held = later.ops.get(0) if later else None
    res.check("...and its bytes do not move for over a second",
              paused is not None and held is not None and held[0] == PAUSED and held[1] == paused[1],
              f"at pause={paused} 1.5 s on={held}")
    want_pm = paused[1] * 1000 // paused[2] if paused and paused[2] else None
    bar = wait_bar(dbg, lambda p: p is not None and p["state"] == "paused")
    res.check("...and its taskbar button says paused, at the row's fraction",
              bar is not None and bar["state"] == "paused" and want_pm is not None
              and abs(bar["permille"] - want_pm) <= 1, f"bar={bar}, row's {want_pm}")
    if paused is None or paused[1] >= want_total:
        res.check("(the copy was still under way when paused)", False,
                  "it finished first: lower COPY_BPS")

    # 4. Two more, behind it; the second taken out again.
    for name in ("small.txt", "other.txt"):
        select(dbg, win, name)
        dbg.key(fm.K_F5)
    lay = fm.wait_layout(dbg, win, lambda l: len(l.ops) >= 3 and l.ops.get(1, (0,))[0] == QUEUED
                         and l.ops.get(2, (0,))[0] == QUEUED, timeout=8.0) or fm.last_layout()
    res.check("two more copies wait behind it, each a waiting row",
              lay is not None and len(lay.ops) == 3 and lay.ops[1][0] == QUEUED and lay.ops[2][0] == QUEUED,
              f"rows={lay and lay.ops}")
    r = lay.opsact.get(2) if lay else None
    if r:
        click(dbg, qmp, lay, r)
    lay = fm.wait_layout(dbg, win, lambda l: len(l.ops) == 2, timeout=6.0) or fm.last_layout()
    res.check("Cancel on the last waiting row takes it out",
              lay is not None and len(lay.ops) == 2, f"rows={lay and lay.ops}")

    # 5.
    lay = fm.wait_layout(dbg, win, lambda l: 0 in l.opsact2 and l.ops.get(0, (None,))[0] == PAUSED,
                         timeout=6.0) or lay
    act = lay.opsact2.get(0) if lay else None
    qmp.throttle_disk()   # paused in time: the rest may go as fast as it can
    if act and act[0] == EV_RESUME:
        click(dbg, qmp, lay, act[1])
    # GONE ON is as good as moving: what is left can finish between two
    # polls. A Resume that did nothing leaves both rows, the first paused;
    # step 6 checks the copies are whole.
    def went_on(l):
        if len(l.ops) < 2:
            return True
        return l.ops[0][0] == RUNNING and paused is not None and l.ops[0][1] > paused[1]
    lay = fm.wait_layout(dbg, win, went_on, timeout=10.0) or fm.last_layout()
    res.check("Resume goes on from where it stopped",
              lay is not None and paused is not None and went_on(lay),
              f"resume={act} rows={lay and lay.ops} paused at {paused}")

    # 6.
    done = fm.wait_layout(dbg, win, lambda l: l.cancel == 0, timeout=120.0)
    res.check("everything ends, and the panel goes", done is not None,
              f"last rows={fm.last_layout() and fm.last_layout().ops}")
    bar = wait_bar(dbg, lambda p: p is None)
    res.check("...and the taskbar button's bar with it", bar is None, f"bar={bar}")
    sizes = [size_of(dbg, f"{ROOT}/dst/big/v{i}.mpg") for i in range(COPIES)]
    res.check("big/'s copies are whole on disk", sizes == [one] * COPIES, f"sizes={sizes}")
    small = (dbg.send(f"sh cat {ROOT}/dst/small.txt") or "").strip()
    res.check("small.txt was copied after it", small == "small but whole", repr(small))
    res.check("...and other.txt, cancelled while it waited, was not",
              size_of(dbg, f"{ROOT}/dst/other.txt") is None, "it is there")
    dbg.send(f"sh rm -r {ROOT}")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--logs", default=None)
    args = ap.parse_args()
    port_guard.resolve_instance(args, "fm_progress_test")
    res = Results()
    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    try:
        run(dbg, qmp, res)
    finally:
        dbg.close()
    print(f"\nfm_progress_test: {len(res.passes)} passed, {len(res.fails)} failed")
    for f in res.fails:
        print(f"  FAILED: {f}")
    return 1 if res.fails else 0


if __name__ == "__main__":
    sys.exit(main())
