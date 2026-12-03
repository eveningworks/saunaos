#!/usr/bin/env python3
"""Is a guest running that `make iso` would pull disk.img out from under?

    python3 tools/lib/disk_guest.py     # 1 and says which, or 0 when none

`make iso` re-seeds disk.img, and a running QEMU holds a write lock on
it: the re-seed fails, or a gate fails minutes later in its boot step,
looking like a boot failure. Two kinds of guest count -- a vm.py guest
(its `.vm.pid` / `.vm.N.pid` pidfile names a live process; vm.py's
instances go to 15, so the pidfiles are globbed, not listed) and ANY
qemu-system process whose command line opens THIS checkout's disk.img,
which is what `make run` starts and no pidfile records. preflight.sh and
`update_server.py --publish --restamp` refuse while one runs.
"""
import glob
import os
import sys

import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
REPO = toolpath.REPO
DISK = os.path.realpath(os.path.join(REPO, "disk.img"))


def _vm_pidfile():
    for path in sorted(glob.glob(os.path.join(REPO, ".vm.pid")) + glob.glob(os.path.join(REPO, ".vm.*.pid"))):
        try:
            with open(path) as fh:
                pid = int(fh.read().strip())
            os.kill(pid, 0)
            return f"a vm.py guest (pid {pid}, {os.path.basename(path)}) -- `python3 tools/lib/vm.py stop` first"
        except (OSError, ValueError):
            continue
    return None


def _opens_disk(args, cwd):
    """Does a QEMU command line name DISK? `-drive file=disk.img,...` is relative to its cwd."""
    for arg in args:
        for part in arg.split(","):
            path = part[5:] if part.startswith("file=") else part
            if os.path.basename(path) == "disk.img" and \
                    os.path.realpath(os.path.join(cwd or "/", path)) == DISK:
                return True
    return False


def _qemu_on_disk():
    for pid in filter(str.isdigit, os.listdir("/proc")):
        try:
            with open(f"/proc/{pid}/cmdline", "rb") as fh:
                args = [a.decode(errors="replace") for a in fh.read().split(b"\0") if a]
            if not args or "qemu-system" not in os.path.basename(args[0]):
                continue
            try:
                cwd = os.readlink(f"/proc/{pid}/cwd")
            except OSError:
                cwd = None
            if _opens_disk(args[1:], cwd):
                return f"a QEMU on this checkout's disk.img (pid {pid}, `make run` or by hand) -- close it first"
        except OSError:
            continue
    return None


def running():
    """A sentence naming the guest that holds disk.img, or None."""
    return _vm_pidfile() or _qemu_on_disk()


def main():
    who = running()
    if who:
        print(f"disk_guest: {who}")
    return 1 if who else 0


if __name__ == "__main__":
    sys.exit(main())
