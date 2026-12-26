"""/bin/guictl -- the window manager's diagnostics, asked from ring 3.

WHAT ONLY THIS CAN CHECK. The kernel-side chunking and one-slot refusal
used to have KTESTs of their own; they went with the ring-0 presentation
layer they had to register to reach it. Nothing else runs the PROGRAM, or
exercises the path that made this hard -- a ring-3 caller whose answer
comes from a ring-3 window manager.

THE LOAD-BEARING CHECK IS THE CROSS-PATH ONE. The same subcommand is
asked twice, once through /bin/guictl (ring 3, SYS_WIN_DEBUG, polled)
and once through the serial debug console's own `gui` (ring 0, waits in
place), and the two answers must MATCH. A guictl-only check would pass
just as happily against a program that printed a plausible-looking
answer of its own; the console shares no code with it below the window
server.

The third is WHO MAY ASK. Another account gets the reports and nothing
that acts -- spawn, click, key -- or it could start programs as the
desktop's account, with its seat; the desktop's own account and root
still may. And `runuser --desktop` from root is checked by what the
child IS -- the desktop's account and the desktop's CHILD -- because a
runuser that spawned the program itself would print a pid just the same.

The second is that an unknown subcommand is REPORTED. That distinction
was dead for months -- the kernel cleared the incoming flags before
reading them, so WIN_DEBUG_F_UNKNOWN never arrived and `gui
nosuchthing` printed nothing on the serial console too. A check that
only asserted "known commands answer" would not have noticed.

ON DEMAND: it attaches to a running vm.py guest and needs a desktop up.

    python3 tools/lib/vm.py start
    python3 tools/tests/sweep/guictl_test.py
"""

# ATTACHES to a running guest and needs a desktop up. Its
# load-bearing check compares its answer against the SERIAL
# console's for the same subcommand.
RUNNER = {"covers": "/bin/guictl against the console's `gui`, who may ask it, and "
                     "`runuser --desktop`", "parallel": True, "shared_vm": True}

import argparse
import os
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
REPO = toolpath.REPO

results = []


def check(name, ok, detail=""):
    results.append((name, bool(ok)))
    print(f"  {'ok  ' if ok else 'FAIL'}  {name}" + (f"   -- {detail}" if detail and not ok else ""))


# Lines the kernel writes onto the same console a command's output comes
# back on -- see vm.py's own _NOISE_PREFIXES for why this is needed.
NOISE = re.compile(r"^([a-z][a-z0-9_]*): ")


def clean(text, keep):
    out = []
    for line in text.splitlines():
        if line.startswith(("sh ", "--- ")):
            continue
        m = NOISE.match(line)
        if m and m.group(1) != keep:
            continue
        out.append(line.rstrip())
    return [l for l in out if l]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--instance", default=None)
    args = ap.parse_args()

    def vm(*words):
        argv = [sys.executable, toolpath.tool("vm.py")]
        if args.instance:
            argv += ["--instance", str(args.instance)]
        r = subprocess.run(argv + list(words), cwd=REPO, capture_output=True, text=True)
        return r.stdout + r.stderr

    def run(cmd, raw=False):
        return vm("exec", *(["--raw"] if raw else []), cmd)

    print("guictl_test: the WM's diagnostics from ring 3")

    # `vm.py start` returns when the debug CONSOLE answers, which is
    # before init has the desktop up -- so wait for a compositor, bounded,
    # rather than failing five checks on "no window manager is running".
    deadline = time.time() + 60
    while time.time() < deadline and "no window manager" in run("guictl compositor"):
        time.sleep(1.0)

    out = run("guictl state")
    check("state answers with the screen and the cursor",
          "screen " in out and "cursor (" in out, out[:120])

    out = run("guictl compositor")
    check("compositor names a pid", re.search(r"compositor: pid \d+", out), out[:120])

    out = run("guictl taskbar")
    check("taskbar reports geometry", "start" in out and "x=" in out, out[:120])

    # A reply longer than one DIAG_CHUNK (1024), so the chunk loop runs.
    out = run("guictl help")
    check("a multi-chunk reply reassembles",
          "gui subcommands" in out and "compositor" in out and len(out) > 1200,
          f"{len(out)} bytes")

    out = run("guictl nosuchthing")
    check("an unknown subcommand is reported, not silent",
          "unknown command" in out and "exit 1" in out, out[:160])

    out = run("guictl")
    check("no arguments prints the usage", "usage: guictl" in out, out[:120])

    # --- the cross-path check ------------------------------------------
    # `gui` is a DEBUG CONSOLE command, not a shell one, so it needs
    # --raw; `guictl` is an ordinary program and goes through `sh`.
    mine = clean(run("guictl compositor"), "compositor")
    theirs = clean(run("gui compositor", raw=True), "compositor")
    check("ring 3 and the serial console give the SAME answer",
          mine and mine == theirs, f"guictl={mine} console={theirs}")

    # --- who may ask -----------------------------------------------------
    # `as` is the debug console's (runuser -u), so --raw. `greeter` is an
    # account that is neither root nor the signed-in desktop's.
    out = run("as greeter guictl spawn /bin/true", raw=True)
    check("another account is refused what ACTS on the desktop",
          "acts on this desktop" in out and "spawned" not in out, out[:160])
    out = run("as greeter guictl state", raw=True)
    check("...and still gets the reports", "screen " in out, out[:120])
    out = run("as user guictl spawn /bin/true", raw=True)
    check("the desktop's own account may", "spawned" in out, out[:160])

    # --- runuser --desktop ---------------------------------------------------
    comp = re.search(r"compositor: pid (\d+)", run("guictl compositor"))
    out = run("runuser --desktop sleep 30")
    pid = re.search(r"^(\d+)$", out, re.M)
    check("runuser --desktop prints the pid", pid, out[:160])
    if pid and comp:
        row = re.search(rf"^\s*{pid.group(1)}\s+(\S+)\s+(\d+)\s", run("ps -u"), re.M)
        check("...of a child OF THE DESKTOP, as its account",
              row and row.group(1) == "user" and row.group(2) == comp.group(1),
              f"ps row {row.groups() if row else None}, compositor {comp.group(1)}")
        run(f"kill {pid.group(1)}")
    # A launch line of several long paths, whole: the program makes a file of each, the last one too.
    # Past DIAG_CMD_LEN it is refused, not cut. From a script: the console's own line is shorter.
    def script(line):
        with tempfile.NamedTemporaryFile("w", suffix=".sh") as f:
            f.write(line + "\n")
            f.flush()
            vm("put", f.name, "/tmp/gd.sh")
        return run("sh /tmp/gd.sh")

    files = [f"/tmp/gd-{'p' * 40}-{i}" for i in range(7)]
    out = script("runuser --desktop touch " + " ".join(files))
    check("runuser --desktop takes a line of 350 bytes", re.search(r"^\d+$", out, re.M), out[-160:])
    made, deadline = "", time.time() + 20
    while time.time() < deadline and files[-1][5:] not in made:
        made = run("ls /tmp")
    check("...and the program gets all of it", all(f[5:] in made for f in files), made[-160:])
    script("rm " + " ".join(files))
    out = script("runuser --desktop touch /tmp/gd-" + "p" * 1020)
    check("a line past the limit is refused", "longer than the desktop takes" in out, out[-160:])
    run("rm /tmp/gd.sh")
    out = run("runuser --desktop -u greeter true")
    check("-u another account is refused, naming whose desktop it is",
          "the desktop is user's, not greeter's" in out, out[:160])
    out = run("as user runuser --desktop true", raw=True)
    check("runuser --desktop is root's alone", "may only be used by root" in out, out[:160])

    passed = sum(1 for _, ok in results if ok)
    print(f"guictl_test: {passed}/{len(results)} checks passed")
    return 0 if passed == len(results) else 1


if __name__ == "__main__":
    sys.exit(main())
