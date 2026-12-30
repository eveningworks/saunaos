#!/usr/bin/env python3
"""A one-shot GRUB entry is taken ONCE, and GRUB is what ends it.

`reboot --entry` (userland/libs/base/ubootmenu.h) writes next_entry into GRUB's
environment block; grub.cfg's stanza makes it the default and saves it
EMPTY before booting. Nothing in a KTEST or /tests program can see GRUB,
so this boots a guest, reboots it twice, and asks what came up:

  1. a test entry is added whose command line says `target=text`, so the
     boot it takes is visible from inside (no toywm);
  2. loadenv.mod is DELETED from /boot's module directory first, so the
     pass depends on the CORE IMAGE carrying loadenv -- which is all an
     installed laptop has. Without that, the module directory would
     satisfy GRUB and this would pass for the wrong reason;
  3. `reboot --entry` -> the text boot, with next_entry already empty;
  4. a plain `reboot` -> the default again, graphical.

And the two refusals: an entry that does not exist, and a machine whose
recorded core image has no loadenv (/boot/grub/core.modules).

Runs against a COPY of disk.img.

    python3 tools/tests/sweep/boot_entry_test.py [--instance N]
"""

RUNNER = {"covers": "reboot --entry: one boot, cleared by GRUB"}

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from harness import copy_disk  # noqa: E402

HERE = toolpath.TOOLS
REPO = os.path.dirname(HERE)
VM = toolpath.tool("vm.py")

TEST_TITLE = "SaunaOS (text test)"
TEST_ENTRY = ('menuentry "%s" {\n    multiboot2 /kernel.bin debugcon target=text\n'
              '    boot\n}\n' % TEST_TITLE)


class Result:
    def __init__(self):
        self.fails = 0

    def check(self, what, ok, detail=""):
        print(f"  {'ok  ' if ok else 'FAIL'}  {what}"
              + (f"\n          {detail}" if detail and not ok else ""))
        self.fails += 0 if ok else 1


def vm(inst, *args, timeout=180):
    p = subprocess.run([sys.executable, VM, "--instance", str(inst), *args], cwd=REPO,
                       capture_output=True, text=True, timeout=timeout)
    return p.stdout + p.stderr


BEFORE = "/tmp/before-the-reboot"     # /tmp is a ramfs: no boot inherits it


def reboot(inst, cmd="reboot"):
    """Ask for a reboot, having left a file only THIS boot has."""
    vm(inst, "exec", f"touch {BEFORE}")
    try:
        vm(inst, "exec", cmd, timeout=30)
    except subprocess.TimeoutExpired:
        pass


def wait_back(inst, want, *cmds, deadline=240):
    """What `cmds` say once the NEXT boot answers with `want` among it, bounded.
    The boot going down answers too, for the seconds its services take to stop."""
    t0 = time.monotonic()
    while time.monotonic() - t0 < deadline:
        try:
            old = vm(inst, "exec", f"ls {BEFORE}", timeout=20)
            out = vm(inst, "exec", *cmds, timeout=20) if "no such file" in old else ""
        except subprocess.TimeoutExpired:
            continue
        if want in out:
            return out
        time.sleep(1)
    return ""


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--instance", type=int, default=0)
    a = ap.parse_args()
    inst = a.instance
    r = Result()
    tmp = tempfile.mkdtemp(prefix="boot_entry_test_")
    disk = os.path.join(tmp, "disk.img")
    copy_disk(os.path.join(REPO, "disk.img"), disk)
    try:
        print("boot_entry_test: booting a guest that may reboot")
        out = vm(inst, "--disk", disk, "--reboot", "start", timeout=300)
        if "vm: ready" not in out:   # "already running" holds "ready"
            print(f"boot_entry_test: guest did not boot\n{out}")
            return 1

        dev = ""
        for ln in vm(inst, "exec", "mount").splitlines():
            if ln.split()[1:2] == ["/boot"]:
                dev = ln.split()[0]
        r.check("/boot is mounted, read-only as shipped", bool(dev) and " ro" in
                vm(inst, "exec", "mount"), vm(inst, "exec", "mount"))

        cfg = vm(inst, "exec", "cat /boot/grub/grub.cfg").split("\n", 1)[1]
        r.check("the shipped grub.cfg carries the one-shot stanza", "save_env next_entry" in cfg)
        local = os.path.join(tmp, "grub.cfg")
        with open(local, "w") as f:
            f.write(cfg.rstrip("\n") + "\n" + TEST_ENTRY)
        vm(inst, "put", local, "/tmp/grub.cfg")
        vm(inst, "exec", "umount /boot", f"mount {dev} /boot",
           "rm /boot/grub/i386-pc/loadenv.mod",
           "cp /tmp/grub.cfg /boot/grub/grub.cfg",
           "umount /boot", f"mount -r {dev} /boot")
        gone = vm(inst, "exec", "ls /boot/grub/i386-pc/loadenv.mod")
        r.check("loadenv.mod is gone, so only the core image can supply it",
                "no such file" in gone, gone.strip()[-200:])

        entries = vm(inst, "exec", "reboot --entries")
        r.check("reboot --entries lists the test entry", TEST_TITLE in entries, entries)
        bad = vm(inst, "exec", 'reboot --entry "no such entry"')
        r.check("an unknown entry is refused, and the machine stays up",
                "no boot entry" in bad, bad.strip()[-200:])

        # A core recorded WITHOUT loadenv must be refused by name: GRUB
        # would ignore the choice and boot the default, silently.
        # Copied in from the host: the debug console's shell has no
        # redirection, and an `echo >` that silently wrote nothing let
        # the next line REBOOT the guest in an earlier draft.
        # The record lives beside the core on /boot, mounted read-only:
        # umount and mount again around the write (`mount`'s rule).
        stamp = os.path.join(tmp, "core.modules")
        with open(stamp, "w") as f:
            f.write("biosdisk part_gpt fat normal multiboot2\n")
        vm(inst, "put", stamp, "/tmp/core.modules")
        vm(inst, "exec", "cp /boot/grub/core.modules /tmp/core.modules.keep",
           "umount /boot", f"mount {dev} /boot", "cp /tmp/core.modules /boot/grub/core.modules",
           "umount /boot", f"mount -r {dev} /boot")
        planted = vm(inst, "exec", "cat /boot/grub/core.modules")
        if "multiboot2" not in planted:
            r.check("the no-loadenv stamp was planted", False, planted.strip()[-200:])
            return 1
        nol = vm(inst, "exec", "reboot --entry 1")
        r.check("a core image recorded without loadenv is refused",
                "loadenv" in nol and "cannot choose" in nol, nol.strip()[-200:])
        if "next boot" in nol:
            return 1      # it rebooted: nothing after this would measure anything
        vm(inst, "exec", "umount /boot", f"mount {dev} /boot",
           "cp /tmp/core.modules.keep /boot/grub/core.modules", "umount /boot", f"mount -r {dev} /boot")

        env = ("ps", "cat /boot/grub/grubenv")
        reboot(inst, f'reboot --entry "{TEST_TITLE}"')
        out = wait_back(inst, "next_entry", *env)
        r.check("the machine came back after the one-shot reboot", bool(out))
        r.check("it booted the chosen entry (target=text: no toywm)",
                bool(out) and "toywm" not in out, out[-400:])
        r.check("GRUB cleared the choice before booting it",
                "next_entry=\n" in out.replace("\r", ""), out[-300:])

        reboot(inst)
        out = wait_back(inst, "toywm", *env)
        r.check("the next plain reboot takes the default again (toywm up)",
                "toywm" in out, out[-400:])
    finally:
        vm(inst, "stop")
        shutil.rmtree(tmp, ignore_errors=True)

    print(f"boot_entry_test: {'PASS' if not r.fails else f'{r.fails} FAILED'}")
    return 1 if r.fails else 0


if __name__ == "__main__":
    sys.exit(main())
