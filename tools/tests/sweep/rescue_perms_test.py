#!/usr/bin/env python3
"""Permissions that stop a boot, and the two things that put them right:
`rescue perms repair` in the kernel shell, and `owners` at every boot.

WHAT IT PROVES
--------------
The mode of `/` is on the disk, so a bad chmod outlives a restart:

  1. a healthy system has nothing for `rescue perms` to say;
  2. with every program in /bin at 0644 and `/` at 0700, the next boot
     starts init and no service -- the control for 4 -- and the kernel's
     own shell takes the console by itself, with the keyboard;
  3. `rescue perms` counts them, and `rescue perms repair` puts them right;
  4. the boot after that has its services again;
  5. /bin at 0700 alone is put right by the boot itself (`owners`), and a
     `/` somebody opened further (1777) is left as they made it;
  6. `rescue check` names the damage and the command that repairs it, and
     finds nothing on a healthy system;
  7. the boot menu's rescue entry says the same above its prompt;
  8. on 2, the screen is the menu (kernel/shell/shell_failed_start.c), read
     back word for word: what was found, the repair suggested, the arrow
     keys and the numbers, a check that changes nothing, the prompt last;
     and on another such boot, its disk damaged too, the check suggests
     the disk's repair, and Enter alone repairs both and restarts.

Runs against a COPY of disk.img; eleven boots, about two minutes and a half.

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
from PIL import Image  # noqa: E402
from harness import copy_disk, poll  # noqa: E402
import fail_screen  # noqa: E402
import install_grub  # noqa: E402
import mkpart_test  # noqa: E402
import port_guard  # noqa: E402
import tfs3_writer as t3  # noqa: E402
from qmp_test import QMPSession  # noqa: E402

REPO = os.path.dirname(toolpath.TOOLS)
VM = toolpath.tool("vm.py")


def leak_block(disk):
    """Marks a block of the root in use that nothing uses."""
    base, sectors = mkpart_test.volume_of(disk)
    img = t3.Tfs3Image(disk, writable=True, base_lba=base, sectors=sectors)
    img.alloc_block()
    img.close()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--instance", type=int, default=6)
    ap.add_argument("--shot", metavar="DIR", help="keep a picture of the rescue entry's screen here")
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

    def shot(name):
        os.makedirs(a.shot, exist_ok=True)
        vm("shot", os.path.join(os.path.abspath(a.shot), name))

    def press(*keys):
        q = QMPSession(port=port_guard.instance_qmp(a.instance))
        try:
            for k in keys:
                q.send_key(k)
        finally:
            q.close()
        return True

    def screen(tmp, want, limit=10):
        """The failure screen's lines once `want(lines)` holds, or the last ones seen."""
        seen = [[]]

        def look():
            png = os.path.join(tmp, "menu.png")
            vm("shot", png)
            seen[0] = fail_screen.read(Image.open(png)) or []
            return bool(want(seen[0]))
        poll(look, limit, 0.3)
        return seen[0]

    def waits():
        return vm("exec", "rescue dmesg").count("done, waiting for a key")

    def row_done(key):
        """Runs a row, to its "Press a key"; what the screen of the menu still showed."""
        before = waits()
        press(key)
        poll(lambda: waits() > before, 30, 0.3)
        return screen(tmp, lambda ls: not ls)

    def combo(*keys):
        q = QMPSession(port=port_guard.instance_qmp(a.instance))
        try:
            q.combo(list(keys))
        finally:
            q.close()

    def marked(lines):
        return next((s for s in lines if s.startswith("> ")), "")

    def menu(tmp):
        up = lambda ls: ls and ls[0] == "SaunaOS could not finish starting" and marked(ls)  # noqa: E731
        ls = screen(tmp, up)
        text = "\n".join(ls)
        if a.shot:
            shot("menu.png")
        check("the screen says so, what was found, and the first error",
              "Neither the desktop nor the login could be started." in ls
              and re.search(r"^Found: \d+ programs in /bin may not run$", text, re.M)
              and re.search(r"^First error: init: .* failed to start", text, re.M), text)
        rows = [re.sub(r"^> ", "", s) for s in ls if re.match(r"(> )?\d  ", s)]
        check("...with the repair first, suggested and marked, and the command line last",
              marked(ls) == "> 1  Repair the permissions and restart  suggested" and len(rows) >= 5
              and rows[-1] == f"{len(rows)}  Command line", "\n".join(rows))
        press("down")
        ls = screen(tmp, lambda ls: marked(ls).startswith("> 2"))
        check("Down moves the mark, and only that", marked(ls) == "> 2  Check everything, the disk too"
              and "1  Repair the permissions and restart  suggested" in ls, "\n".join(ls))
        press("up", "up")
        ls = screen(tmp, lambda ls: marked(ls).endswith("Command line"))
        check("Up goes round to the last row", marked(ls) == f"> {len(rows)}  Command line", "\n".join(ls))
        combo("ctrl", "alt", "f2")
        gone = screen(tmp, lambda ls: not ls)
        combo("ctrl", "alt", "f1")
        ls = screen(tmp, up)
        check("another text console takes the screen, and the menu comes back with this one",
              not gone and marked(ls) == f"> {len(rows)}  Command line", "\n".join(gone or ls))
        gone = row_done("2")
        if a.shot:
            shot("menu-check.png")
        check("a number runs its row, on the console", not gone, "\n".join(gone))
        press("spc")
        ls = screen(tmp, up)
        check("...and a key brings the menu back, nothing changed", marked(ls).startswith("> 1  Repair")
              and re.search(r"[1-9]\d+ wrong", vm("exec", "rescue perms")), "\n".join(ls))
        return len(rows)   # the prompt's number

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
            # Nobody touched anything: the screen must not be left taking
            # typing for a shell that cannot run.
            out = poll(lambda: (lambda o: o if "failed-start menu" in o else "")(vm("exec", "rescue dmesg")), 40, 1)
            check("the kernel's shell takes the console by itself, and says what is wrong",
                  "gave the console up" in out and "may not run" in out, out[-600:])
            prompt = menu(tmp)
            err = vm("exec", "rescue dmesg err")
            check("rescue dmesg err names what could not be started",
                  "toywm failed to start" in err and "neither the desktop nor a login" in err, err[-400:])
            check("the last row is the prompt, under the text that says what to type",
                  press(str(prompt)) and bool(poll(lambda: "tips shown" in vm("exec", "rescue dmesg"), 10, 0.5)))
            q = QMPSession(port=port_guard.instance_qmp(a.instance))
            for word in ("rescue", "touch"):
                q.send_text(word)
                q.send_key("spc")
            q.send_key("slash")
            q.send_text("kprobe")
            q.send_key("ret")
            check("...and has the keyboard", bool(poll(lambda: "kprobe" in vm("exec", "rescue ls /"), 15, 1)))
            q.close()
            out = vm("exec", "rescue perms")
            m = re.search(r"rescue perms: (\d+) wrong", out)
            check("rescue perms counts / and everything in /bin, the desktop's folder too",
                  bool(m) and things > 100 and int(m.group(1)) == things + 1 and "/bin/wm/system/toywm" in out,
                  f"{things} in /bin; {out[-200:]}")
            out = vm("exec", "rescue check")
            check("rescue check names the damage and what to type next",
                  re.search(r"init +ok", out) and re.search(rf"permissions +{things + 1} wrong", out)
                  and re.search(r"disk +clean", out) and "Next: rescue perms repair  then  rescue reboot" in out
                  and "neither the desktop nor the login could be started" in out, out)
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
            check("...and the console stayed the login's", "gave the console up" not in vm("exec", "rescue dmesg"))
            check("/ is 0755 again, from the disk", mode("/") == "0755", mode("/"))
            vm("exec", "chmod 700 /bin", "chmod 1777 /", "sync")
            check("/bin is 0700", mode("/bin") == "0700", mode("/bin"))
            vm("stop")

            boot()
            check("the boot itself put /bin right", mode("/bin") == "0755", mode("/bin"))
            check("...and left / as opened further", mode("/") == "1777", mode("/"))
            out = vm("exec", "rescue check")
            check("rescue check finds nothing wrong on it", "nothing wrong was found" in out
                  and "every service was started" in out, out)
            # The menu's own repairs, with nothing typed: the disk's errors
            # too, a block in use by nothing, once its check has found them.
            # The guest ends where the machine would restart.
            vm("exec", "chmod -R a-x /bin", "sync")
            vm("stop")
            leak_block(disk)
            boot()
            poll(lambda: "failed-start menu" in vm("exec", "rescue dmesg"), 40, 1)
            screen(tmp, marked)
            row_done("2")
            press("spc")
            ls = screen(tmp, lambda ls: "the disk and" in marked(ls))
            check("a check that finds errors on the disk makes their repair the suggested row",
                  marked(ls) == "> 1  Repair the disk and restart  suggested" and any(re.match(r"Found: errors on the disk; \d+ programs in /bin may not run", x) for x in ls)
                  and "2  Repair the permissions and restart" in ls, "\n".join(ls))
            if a.shot:
                shot("menu-disk.png")
            row_done("ret")
            press("spc")
            ls = screen(tmp, lambda ls: "permissions" in marked(ls))
            check("...which does not restart with the permissions still wrong, and suggests them",
                  marked(ls).startswith("> 1  Repair the permissions")
                  and re.search(r"disk +clean", vm("exec", "rescue check")), "\n".join(ls))
            press("ret")
            check("Enter on the suggested row repairs and restarts",
                  bool(poll(lambda: "not running" in vm("status"), 30, 1)), vm("status"))
            boot()
            out = poll(lambda: (lambda o: o if "toywm" in o and "netd" in o else "")(vm("exec", "ps")), 20, 1)
            check("...into the desktop", bool(out), vm("exec", "ps"))
            # Nothing the quick look knows: every way in starts, and dies.
            vm("exec", "cp /bin/wm/system/toywm /home/toywm.keep",
               "cp /bin/false /bin/wm/system/toywm", "sync")
            vm("exec", "rescue mv /bin/tosh /bin/tosh.off", "rescue ln /bin/false /bin/tosh", "rescue sync")
            vm("stop", "--hard")
            boot()
            poll(lambda: "failed-start menu" in vm("exec", "rescue dmesg"), 60, 1)
            ls = screen(tmp, marked)
            check("programs that start and then crash: the first error is said, and the check suggested",
                  marked(ls) == "> 1  Check everything, the disk too  suggested" and not any("Found:" in x for x in ls)
                  and any(re.match(r"First error: init: .* is crash-looping", x) for x in ls), "\n".join(ls))
            row_done("ret")
            press("spc")
            ls = screen(tmp, lambda ls: marked(ls).startswith("> 2"))
            check("...and after it, the row below", marked(ls) == "> 2  Restart  suggested", "\n".join(ls))
            vm("exec", "rescue rm /bin/tosh", "rescue mv /bin/tosh.off /bin/tosh", "rescue rm /bin/wm/system/toywm",
               "rescue mv /home/toywm.keep /bin/wm/system/toywm", "rescue sync")
            vm("stop", "--hard")
            boot()
            # What the rescue entry says above its prompt: the kernel log
            # keeps what it told, once with the damage and once without.
            vm("exec", "chmod -R a-x /bin", "sync")
            vm("stop")
            install_grub.add_boot_word(disk, "target=rescue")
            boot()
            out = vm("exec", "dmesg -n 400") + vm("exec", "rescue dmesg")
            check("the rescue entry's text names the damage", "tips shown -- " in out and "may not run" in out, out)
            if a.shot:
                shot("rescue-entry.png")
            vm("exec", "rescue perms repair")
            vm("stop", "--hard")
            boot()
            out = vm("exec", "rescue dmesg")
            check("...and says so when there is none", "tips shown -- the quick check found nothing" in out, out)
            if a.shot:
                shot("rescue-entry-ok.png")
            # The rarer damage, on the same boot: no logd runs in it, so the
            # log is the last start's and can be cut as a hang leaves it.
            vm("exec", "rescue truncate /var/log/saunaos.log 2000", "rescue mv /home /home.gone")
            out = vm("exec", "rescue check")
            check("a start that never finished is said, and a missing folder counted",
                  "did not finish" in out and re.search(r"permissions +1 wrong", out)
                  and "Next: rescue perms repair" in out, out)
            out = vm("exec", "rescue perms repair")
            check("a missing system folder is made again", "/home: missing -- made again" in out, out)
            out = vm("exec", "rescue check")
            check("...and the start that did not finish is still not 'nothing wrong'",
                  "nothing wrong" not in out and re.search(r"permissions +ok", out), out)
            vm("exec", "rescue mv /bin/init /bin/init.off", "rescue sync")
            vm("stop", "--hard")
            boot()
            out = vm("exec", "rescue dmesg")
            check("the rescue entry goes to its prompt with no init too", "tips shown -- /bin/init" in out
                  and "failed-start menu" not in out, out[-400:])
        finally:
            vm("stop")
    print("rescue_perms_test: " + ("PASS" if not fails else f"FAIL ({fails})"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
