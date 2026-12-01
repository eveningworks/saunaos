#!/usr/bin/env python3
"""What is the guest busy doing? Every process's file, process, settings,
network and IPC calls over a few seconds, counted -- the top talkers
first, with failures and time spent (Procmon's Count Occurrences on the
monitor ring, docs/design/procmon-design.md).

The first look at "this app is slow", "the desktop never idles", "who keeps
reading that file", "something polls the network": run it, do the thing,
read the table.

    python3 tools/dev/pmon_watch.py --instance 0                 # 10 s, everyone
    python3 tools/dev/pmon_watch.py --instance 0 -p notepad --by-path -s 20
    python3 tools/dev/pmon_watch.py --instance 0 -c file -f      # failures only

The VM must be up with its debug console (vm.py start, or a GUI test's
guest). It runs /bin/pmon as root in the guest; one monitor at a time, so
Process Monitor or another pmon must not be running.
"""

import argparse
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole  # noqa: E402
import port_guard  # noqa: E402
from pmon_capture import PmonCapture, PmonError, table  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--instance", type=int, default=0, help="vm.py slot (default 0)")
    ap.add_argument("-s", "--secs", type=float, default=10.0, help="how long to watch (default 10)")
    ap.add_argument("-p", "--process", help="only this process (name or pid)")
    ap.add_argument("-c", "--classes", help="pmon's class list: file,process,settings,network,ipc")
    ap.add_argument("-f", "--failed", action="store_true", help="only calls that failed")
    ap.add_argument("--by-path", action="store_true", help="a row per path too (Procmon's File Summary)")
    ap.add_argument("--top", type=int, default=25, help="rows to print (default 25)")
    a = ap.parse_args()

    dbg = DebugConsole(port_guard.instance_sock(a.instance))
    try:
        with PmonCapture(dbg, process=a.process, classes=a.classes, by_path=a.by_path,
                         failed=a.failed, limit_s=int(a.secs) + 60) as cap:
            time.sleep(a.secs)  # sleep-ok: the watch window IS the measurement
    except PmonError as e:
        print(f"pmon_watch: {e}", file=sys.stderr)
        return 1
    h = cap.header
    print(f"pmon_watch: {h.get('events', 0)} events in {h.get('seconds', 0):.1f} s, "
          f"{h.get('dropped', 0)} dropped" + (" -- COUNTS ARE LOW, grow pmon's ring" if h.get("dropped") else ""))
    print(table(cap.rows, a.top))
    return 0


if __name__ == "__main__":
    sys.exit(main())
