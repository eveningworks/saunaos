#!/usr/bin/env python3
"""tools/dev/app_push.py puts this build's program on a running guest, and that is what runs.

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/app_push_test.py

The build is left alone: each check makes the GUEST's copy differ (a byte
on the end of an ELF, which it does not read) and pushes with `--no-build`,
so the right answer is the digest this build has.

  * a program with a window is replaced, its old process ended and ONE new
    one started -- a push that only started another would leave two;
  * a broken window file fails, naming the line; a push of the tree's own
    repairs it;
  * a window that asks before it closes (Notepad, unsaved) is left: exit 1;
  * a service is replaced on the disk and keeps running, until a push with
    `--restart`, though by then nothing differs;
  * a changed library WAITS (`--no-restart`: /lib still has the old file,
    the update list names it), and a push that may restart puts it in
    place, the compositor a new process, the program up again.

POSITIVE CONTROL: `why = None` in place of push()'s close_all() call -- the
"one new process" check goes red (seen 2026-12-28).
"""
RUNNER = {
    "name": "apppush",
    "covers": "app_push.py: an app replaced and restarted, a library staged and the machine restarted softly",
}

import argparse
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import app_push  # noqa: E402
import port_guard  # noqa: E402
from gui_debug import DebugConsole, enter_gui  # noqa: E402
from harness import Results  # noqa: E402
from qmp_test import QMPSession  # noqa: E402

REPO = toolpath.REPO
CALC = "/bin/wm/apps/calculator"
LIB = "/lib/libui.so"
PENDING = "/var/lib/update/pending"


def staged(path):
    return app_push.digest(os.path.join(REPO, "seed/sync" + path))


def run(dbg, res, instance):
    def push(*args):
        # QEMU serves one client a serial socket, and the tool is another.
        with dbg.detached():
            r = subprocess.run([sys.executable, os.path.join(REPO, "tools/dev/app_push.py"),
                                "--instance", str(instance), "--no-build", *args],
                               capture_output=True, text=True)
        return r.returncode, r.stdout + r.stderr

    def on_guest(path):
        return app_push.remote._sha256(app_push.Shell(dbg), path, 20.0)

    def damage(path):
        """A new file renamed over it, as an update replaces one."""
        # In steps: the console refuses a line over its length.
        dbg.tsh(f"cp {path} /var/tmp/d && echo x >> /var/tmp/d")
        dbg.tsh(f"chmod 755 /var/tmp/d && mv /var/tmp/d {path}")
        return on_guest(path) not in (None, staged(path))

    def pids(name):
        return {p["pid"] for p in dbg.processes_named(name) if p["name"] == name}

    check = res.check
    rc, out = push("calculator")
    first = pids("calculator")
    check("an unchanged program is not sent, and is started",
          rc == 0 and "already has this build" in out and len(first) == 1, out)

    differs = damage(CALC)
    rc, out = push("calculator")
    second = pids("calculator")
    check("a program that differs is replaced", rc == 0 and differs and on_guest(CALC) == staged(CALC), out)
    check("...and one new process runs it, the old one gone",
          len(second) == 1 and not second & first, f"{first} -> {second}")

    src = os.path.join(REPO, "userland/apps/apps/calculator/calculator.ui")
    with tempfile.TemporaryDirectory() as tmp, open(src, encoding="utf-8") as f:
        bad = os.path.join(tmp, "calculator.ui")
        with open(bad, "w", encoding="utf-8") as g:
            g.write(f.read().replace("custom #display", "custom #displayed", 1))
        rc, out = push(bad)
    check("a window file lacking a name the program needs fails, saying which",
          rc == 1 and "the app needs #display" in out, out)
    rc, out = push("calculator")
    check("...and the tree's own file repairs it", rc == 0 and '"Calculator" is up' in out, out)

    push("notepad")
    old = pids("notepad")
    dbg.settle()
    dbg.send("gui key x")
    dbg.settle()
    rc, out = push("notepad", "--timeout", "4")
    check("a window that asks before it closes is left running, exit 1",
          rc == 1 and "did not close" in out and pids("notepad") == old != set(), out)

    old, differs = pids("fontd"), damage("/bin/fontd")
    rc, out = push("fontd")
    check("a service is replaced on the disk and runs on, said so",
          rc == 0 and differs and on_guest("/bin/fontd") == staged("/bin/fontd")
          and pids("fontd") == old != set() and "runs on" in out, out)
    rc, out = push("fontd", "--restart")
    check("...until --restart, asked for once nothing differs any more",
          rc == 0 and "already has this build" in out and pids("fontd") and not pids("fontd") & old, out)

    wm, differs = pids("toywm"), damage(LIB)
    was = on_guest(LIB)
    rc, out = push("calculator", "--no-restart")
    check("a library that differs waits on the update list, /lib untouched",
          rc == 0 and differs and on_guest(LIB) == was and LIB in dbg.send(f"sh cat {PENDING}"), out)
    # As a machine that has not been pushed to: a second list is refused.
    dbg.send(f"sh rm {PENDING} {LIB}.upd")
    rc, out = push("calculator")
    check("...and with a restart it is in place, under a new compositor",
          rc == 0 and on_guest(LIB) == staged(LIB) and pids("toywm") and not pids("toywm") & wm, out)
    check("...the program started again", '"Calculator" is up' in out and len(pids("calculator")) == 1, out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    args = ap.parse_args()
    port_guard.resolve_instance(args, "app_push_test")
    res = Results()
    if not args.in_gui:
        enter_gui(QMPSession(port=args.qmp_port), args.sock)
    dbg = DebugConsole(args.sock)
    try:
        run(dbg, res, args.qmp_port - port_guard.QMP_BASE)
    finally:
        dbg.close()
    return res.finish("app_push_test")


if __name__ == "__main__":
    sys.exit(main())
