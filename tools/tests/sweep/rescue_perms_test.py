#!/usr/bin/env python3
"""Permissions that stop a boot, and the two things that put them right:
`rescue perms repair` in the kernel shell, and `owners` at every boot.

WHAT IT PROVES
--------------
The mode of `/` is on the disk, so a bad chmod outlives a restart:

  1. a healthy system has nothing for `rescue perms` to say;
  2. with every program in /bin at 0644 and `/` at 0700, the next boot
     starts init and no service -- the control for 4;
  3. `rescue perms` counts them, and `rescue perms repair` puts them right;
  4. the boot after that has its services again;
  5. /bin at 0700 alone is put right by the boot itself (`owners`), and a
     `/` somebody opened further (1777) is left as they made it.

Runs against a COPY of disk.img; four boots, about a minute.

    python3 tools/tests/sweep/rescue_perms_test.py [--instance N]

POSITIVE CONTROL: drop fs_chmod()'s call from shell_rescue.c's perm_one()
-- "nothing is left" and "the services are back" go red; drop the `/bin`
line from data/etc/owners.conf -- 5 does.
"""

RUNNER = {"covers": "rescue perms, the owners rules for / and /bin, and the mode of / kept on the disk"}

import argparse
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from harness import copy_disk, poll  # noqa: E402

REPO = os.path.dirname(toolpath.TOOLS)
VM = toolpath.tool("vm.py")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--instance", type=int, default=6)
    a = ap.parse_args()
    fails = 0

    def vm(*args, timeout=90):
        p = subprocess.run([sys.executable, VM, "--instance", str(a.instance), *args], cwd=REPO,
                           capture_output=True, text=True, timeout=timeout)
        return p.stdout + p.stderr

    def check(what, ok, detail=""):
        nonlocal fails
        fails += not ok
        print(f"  {'ok  ' if ok else 'FAIL'}  {what}" + (f"\n          {detail[-400:]}" if not ok else ""), flush=True)

    def mode(path):
        m = re.search(r"mode:\s+(\d+)", vm("exec", f"stat {path}"))
        return m.group(1) if m else "?"

    with tempfile.TemporaryDirectory(prefix="rescue_perms_") as tmp:
        disk = os.path.join(tmp, "disk.img")
        copy_disk(os.path.join(REPO, "disk.img"), disk)

        def boot():
            out = vm("--disk", disk, "start", timeout=180)
            if "vm: ready" not in out:   # "already in use" holds the word too
                raise SystemExit("rescue_perms_test: the guest did not start:\n" + out)

        try:
            boot()
            out = vm("exec", "rescue perms")
            check("a healthy system has nothing wrong", "as a boot needs them" in out, out)
            # Programs and the folders among them, at every depth.
            things = len(re.findall(r"^/bin", vm("exec", "find /bin"), re.M))
            vm("exec", "chmod 700 /", "chmod -R a-x /bin", "sync")
            vm("stop")

            boot()
            out = vm("exec", "ps")
            check("with no x in /bin no service starts", "toywm" not in out and "netd" not in out, out)
            out = vm("exec", "rescue perms")
            m = re.search(r"rescue perms: (\d+) wrong", out)
            check("rescue perms counts / and everything in /bin, the desktop's folder too",
                  bool(m) and things > 100 and int(m.group(1)) == things + 1 and "/bin/wm/system/toywm" in out,
                  f"{things} in /bin; {out[-200:]}")
            out = vm("exec", "rescue perms repair")
            m = re.search(r"(\d+) wrong, (\d+) repaired$", out, re.M)
            check("repair puts them all right", bool(m) and m.group(1) == m.group(2) != "0", out)
            out = vm("exec", "rescue perms")
            check("nothing is left", "as a boot needs them" in out, out)
            # HARD: with no service there is nobody to answer the power button,
            # and the failed try holds the QMP port in TIME_WAIT for a minute.
            # It also shows that the repair synced what it changed.
            vm("stop", "--hard")

            boot()
            out = poll(lambda: (lambda o: o if "toywm" in o and "netd" in o else "")(vm("exec", "ps")), 20, 1)
            check("the services are back, the desktop among them", bool(out), vm("exec", "ps"))
            check("/ is 0755 again, from the disk", mode("/") == "0755", mode("/"))
            vm("exec", "chmod 700 /bin", "chmod 1777 /", "sync")
            check("/bin is 0700", mode("/bin") == "0700", mode("/bin"))
            vm("stop")

            boot()
            check("the boot itself put /bin right", mode("/bin") == "0755", mode("/bin"))
            check("...and left / as opened further", mode("/") == "1777", mode("/"))
        finally:
            vm("stop")
    print("rescue_perms_test: " + ("PASS" if not fails else f"FAIL ({fails})"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
