#!/usr/bin/env python3
"""virtio-balloon end to end: free page reporting, and the host reading the guest's stats.

Every other runner boots without a balloon, so the `virtio-balloon`
KTESTs SKIP there and a broken driver stays green. This boots one
(`vm.py --balloon`, the device `make run` attaches) and checks three
things, each from a side the others cannot see:

  - the `virtio-balloon` and `page-report` KTEST suites, with NOTHING
    skipped -- a skip is the hazard this tool exists for;
  - the host's view: QMP `guest-stats` must refresh (its `last-update`
    moves) and carry the GUEST's numbers -- total memory exactly
    `meminfo`'s, free memory close to it, and the tags the kernel has no
    source for (swap, page faults) absent rather than zero;
  - the books: `mem.host.held` (what the host holds now) must drop while
    a process holds memory and come back once it exits.

    python3 tools/tests/sweep/balloon_test.py
    python3 tools/tests/sweep/balloon_test.py --instance 3
"""

# Boots its own guest with a balloon; every other runner's has none.
RUNNER = {"covers": "virtio-balloon: free page reporting and the stats queue"}

import argparse
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import port_guard  # noqa: E402
from gui_debug import DebugConsole  # noqa: E402
from qmp_test import QMPSession  # noqa: E402
import harness  # noqa: E402
from harness import Results  # noqa: E402

REPO = os.path.dirname(toolpath.TOOLS)
DEV = "/machine/peripheral/balloon0"   # vm.py --balloon names it
ABSENT = (1 << 64) - 1                 # QEMU's value for a tag the guest never sent
MIB = 1 << 20


def number(con, key):
    """`config get <key>` as an int, or None."""
    for ln in (con.send(f"sh config get {key}") or "").splitlines():
        if re.fullmatch(r"\d+", ln.strip()):
            return int(ln.strip())
    return None


def wait_for(fn, ok, timeout):
    """fn() until ok(value) or the deadline; the last value either way."""
    seen = {}

    def probe():
        seen["v"] = fn()
        return ok(seen["v"])
    harness.poll(probe, timeout, step=0.5)
    return seen["v"]


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--mem", type=int, default=1024, metavar="MIB")
    args = ap.parse_args()
    if args.instance is None and args.sock is None and args.qmp_port is None:
        args.instance = 0
    port_guard.resolve_instance(args, "balloon_test")
    if args.instance is None:
        raise SystemExit("balloon_test: it launches its own guest -- name it with --instance N")
    vm = [sys.executable, "tools/lib/vm.py", "--instance", str(args.instance),
          "--mem", str(args.mem), "--balloon"]
    r = Results()

    if subprocess.run(vm + ["start"], cwd=REPO).returncode != 0:
        print("balloon_test: FAIL -- could not start a guest")
        return 1
    try:
        con = DebugConsole(args.sock, timeout=60.0)

        # --- the KTESTs, none skipped --------------------------------------
        for suite in ("virtio-balloon", "page-report"):
            out = con.send(f"sh ktest {suite}", timeout=120) or ""
            m = re.search(r"(\d+) passed, (\d+) failed, (\d+) skipped", out)
            r.check(f"ktest {suite}: every check ran and passed",
                    m is not None and int(m.group(1)) > 0 and m.group(2) == "0" and m.group(3) == "0",
                    m.group(0) if m else out.strip()[-200:])

        # --- the host reads the guest's stats -------------------------------
        qmp = QMPSession(port=args.qmp_port)
        qmp._cmd({"execute": "qom-set", "arguments": {
            "path": DEV, "property": "guest-stats-polling-interval", "value": 1}})

        def stats():
            return qmp._cmd({"execute": "qom-get", "arguments": {
                "path": DEV, "property": "guest-stats"}}).get("return", {})

        first = stats().get("last-update", 0)
        s = wait_for(stats, lambda v: v.get("last-update", 0) >= first + 2, 15)
        r.check("guest-stats refreshes while the host polls (last-update moves)",
                s.get("last-update", 0) >= first + 2, f"{first} -> {s.get('last-update')}")
        st = s.get("stats", {})
        total = (number(con, "mem.frame.total") or 0) * (number(con, "mem.frame.bytes") or 0)
        free = (number(con, "mem.frame.free") or 0) * (number(con, "mem.frame.bytes") or 0)
        r.check("stat-total-memory is meminfo's total, exactly",
                total > 0 and st.get("stat-total-memory") == total,
                f"host {st.get('stat-total-memory')} guest {total}")
        r.check("stat-free-memory is the guest's free memory (within 64 MiB)",
                abs(st.get("stat-free-memory", 0) - free) <= 64 * MIB,
                f"host {st.get('stat-free-memory')} guest {free}")
        r.check("stat-available-memory counts at least the free memory",
                st.get("stat-available-memory", 0) >= st.get("stat-free-memory", 1),
                f"avail {st.get('stat-available-memory')} free {st.get('stat-free-memory')}")
        r.check("swap and page-fault counts are absent, not zero (no source here)",
                all(st.get(k) == ABSENT for k in ("stat-swap-in", "stat-major-faults")),
                f"swap-in {st.get('stat-swap-in')} major {st.get('stat-major-faults')}")

        # --- what the host holds follows what the guest uses ---------------
        def host_held(fallback):
            v = number(con, "mem.host.held")   # 0 is an answer; None is a lost read
            return fallback if v is None else v

        held = wait_for(lambda: host_held(0), lambda v: v >= args.mem * MIB // 2, 20)
        r.check("most free memory is with the host once the first walk is done",
                held >= args.mem * MIB // 2, f"held {held // MIB} MiB of {args.mem}")
        con.send("sh spawn /tests/memtest 256")
        low = wait_for(lambda: host_held(held), lambda v: held - v >= 128 * MIB, 60)
        r.check("a process taking 256 MiB takes it back from the host",
                held - low >= 128 * MIB, f"held {held // MIB} -> {low // MIB} MiB")
        back = wait_for(lambda: host_held(0), lambda v: v >= held - 64 * MIB, 60)
        r.check("...and once it exits, the host has it again",
                back >= held - 64 * MIB, f"held {back // MIB} MiB, was {held // MIB}")
    finally:
        subprocess.run(vm + ["stop"], cwd=REPO, capture_output=True)
    print("\n" + r.summary("balloon_test"))
    return 1 if r.failed() else 0


if __name__ == "__main__":
    sys.exit(main())
