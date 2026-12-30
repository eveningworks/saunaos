#!/usr/bin/env python3
"""A TEST BUILD of the working tree as it is now, on a real machine -- never committed, pushed or published.

    tools/t testbuild                    # build, install on the ASUS, restart it, say what it runs
    tools/t testbuild --back             # put the published build (main) back on it
    tools/t testbuild --host IP          # another machine
    tools/t testbuild --build-only       # `make all iso`, no machine

The build goes over the update server's `dev` channel, which serves this
checkout's staging tree live, so nothing is released: `main` still offers
what was last published, and the Updates page there would go back to it.

It works WHILE THE GUI TESTS OR THE GATE RUN, which use a copy of the
checkout (tools/lib/snapshot.py): the build then takes half the cores at a
low priority, so the tests' timing is left alone, and waits while the gate
is in a step that runs alone (about three minutes at its end).
"""
import argparse
import os
import re
import socket
import subprocess
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402
import snapshot  # noqa: E402
import tree_lock  # noqa: E402

REPO = toolpath.REPO
PORT = 8080


def asus():
    """The ASUS test laptop's address, from local_info.txt (untracked: the repo is public)."""
    try:
        with open(os.path.join(REPO, "local_info.txt"), encoding="utf-8") as fh:
            for ln in fh:
                m = re.search(r"\b\d{1,3}(?:\.\d{1,3}){3}\b", ln) if "asus" in ln.lower() else None
                if m:
                    return m.group()
    except OSError:
        pass
    sys.exit("test_build: local_info.txt names no ASUS address -- give --host")


def my_address(host):
    """This machine's address as `host` sees it. Nothing is sent: a UDP connect only picks the route."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.connect((host, PORT))
        return s.getsockname()[0]


def tests_running():
    """Whether a suite or a gate runs in a copy: the build then goes easy on the machine."""
    home = snapshot.home()
    return os.path.isdir(home) and any(tree_lock.holders(os.path.join(home, n)) for n in os.listdir(home))


def quiet_step():
    """Whether a gate is in a step that must have the machine to itself (preflight.sh's step()): two registered
    flakes of the kernel suite failed in one gate beside three builds (2026-12-30)."""
    home = snapshot.home()
    return os.path.isdir(home) and any(
        os.path.exists(os.path.join(home, n, ".test-lock.d", "quiet")) and tree_lock.holders(os.path.join(home, n))
        for n in os.listdir(home))


def build():
    held = tree_lock.holders()
    if held:
        sys.exit(f"test_build: {tree_lock.describe(held)} is using this checkout itself -- wait for it, or stop it")
    if quiet_step():
        print("test_build: the gate is in a step that needs a quiet machine -- waiting for it to end", flush=True)
        while quiet_step():
            time.sleep(1)
    busy = tests_running()
    cores = os.cpu_count() or 4
    argv = (["nice", "-n", "15"] if busy else []) + ["make", f"-j{max(1, cores // 2) if busy else cores}", "all", "iso"]
    print("test_build: " + " ".join(argv) + (" (tests are running: gently)" if busy else ""), flush=True)
    t0 = time.time()
    log = os.path.join(REPO, "build", "test_build.log")
    os.makedirs(os.path.dirname(log), exist_ok=True)
    with open(log, "w") as fh:
        rc = subprocess.run(argv, cwd=REPO, stdout=fh, stderr=subprocess.STDOUT).returncode
    if rc:
        with open(log, encoding="utf-8", errors="replace") as fh:
            lines = fh.read().splitlines()
        print("\n".join([ln for ln in lines if "error" in ln.lower()][:10] or lines[-10:]))
        sys.exit(f"test_build: the build failed ({log})")
    print(f"test_build: built in {time.time() - t0:.0f} s")


def remote(host, *args, **kw):
    return subprocess.run([sys.executable, os.path.join(REPO, "tools", "dev", "remote.py"), "--host", host, *args],
                          cwd=REPO, **kw)


def running(host):
    r = remote(host, "exec", "grep BUILD_ID /etc/os-release", capture_output=True, text=True)
    m = re.search(r"^BUILD_ID=(\S+)", r.stdout, re.M)
    return m.group(1) if m else None


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--host", help="the machine (default: the ASUS, from local_info.txt)")
    ap.add_argument("--back", action="store_true", help="put the published build back instead of building one")
    ap.add_argument("--build-only", action="store_true", help="build, and touch no machine")
    a = ap.parse_args()
    if a.back and a.build_only:
        ap.error("--back builds nothing")
    if not a.back:
        build()
    if a.build_only:
        return 0
    host = a.host or asus()
    channel = "main" if a.back else "dev"
    if remote(host, "update", "--from", f"http://{my_address(host)}:{PORT}/{channel}").returncode:
        sys.exit(f"test_build: the update did not go through (is saunaos-update.service running on port {PORT}?)")
    now = running(host)
    if not now:
        sys.exit("test_build: updated, but the machine did not say which build it runs")
    what = "the published build" if a.back else "a test build, not published: `tools/t testbuild --back` undoes it"
    print(f"test_build: the machine runs {now} -- {what}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
