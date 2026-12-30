#!/usr/bin/env python3
"""A long test run in a COPY of this checkout, so the checkout stays free to edit and build.

    python3 tools/lib/snapshot.py run --kind gate -- bash tools/runners/preflight.sh
    python3 tools/lib/snapshot.py            # what runs in a copy now, and the last gated one

A test reads the live build for minutes, so `tree_lock.py` keeps `make` and
source edits out of the tree it runs in. `gui_regress.py` and `preflight.sh`
therefore start by copying the checkout and running THERE: the lock is the
copy's, and a test build for the ASUS (tools/dev/test_build.py) can be made
beside them. Bazel's sandboxes and Nix's builds are the shape.

**A COPY SHARES ITS BLOCKS** (`cp --reflink=always`: btrfs, XFS), so it takes
about a second and no space until something in it changes. Where the
filesystem cannot, in a linked worktree (its `.git` is a file, so a copy would
share its index) and with SAUNAOS_IN_PLACE=1, the run is in place, as before.

ONE SUITE OR GATE AT A TIME on the machine, whichever copy it is in: they use
the same VM slots (`suite.lock`).

**A GATE THAT PASSED LEAVES ITS COPY**, as `gated`: that build is the one that
was tested, so `update_server.py --publish` publishes from it, and its stamp
goes back to the checkout for `--restamp`. One that FAILED leaves `failed`: its
clean build is what `preflight.sh --skip-clean` goes on from. Every other copy
is deleted at the end, and one whose run was killed at the next start.
"""
import argparse
import contextlib
import ctypes
import fcntl
import json
import os
import shutil
import signal
import subprocess
import sys

import disk_guest
import toolpath
import tree_lock

REPO = toolpath.REPO
IN_COPY = "SAUNAOS_SNAPSHOT"        # set for what runs in a copy: the copy's path
IN_PLACE = "SAUNAOS_IN_PLACE"
STAMP = os.path.join("build", ".preflight-pass")
CLEAN_BUILT = os.path.join("build", ".clean-built")     # preflight.sh, when its clean build is whole
_suite = None                       # the suite's lock, held by an in-place run until it ends
# A guest's sockets and the lock are the original's alone.
LEAVE = (".vm", ".test-lock")
# What a build made, all of it ignored by git: `--skip-clean` takes the last gate's.
BUILT = ("build", "seed", "disk.img", "saunaos.iso")
REFLINK = "--reflink=always"       # a copy that cost its size would take minutes: then in place


def home():
    return os.environ.get("SAUNAOS_SNAP_DIR") or os.path.expanduser("~/.cache/saunaos-snap")


def failed():
    return os.path.join(home(), "failed")


def gated():
    return os.path.join(home(), "gated")


def why_in_place(repo=REPO):
    """Why a run cannot have a copy, or None."""
    if os.environ.get(IN_COPY):
        return "already in a copy"
    if os.environ.get(IN_PLACE):
        return f"{IN_PLACE} is set"
    if not os.path.isdir(os.path.join(repo, ".git")):
        return "this checkout is a linked worktree"
    return None


def copy(dst, repo=REPO, built=None):
    """The checkout at `dst`, its blocks shared -- with `built`'s build in place of its own. None, or why not.
    A disk.img a guest is writing to is left behind: `make iso` makes another."""
    skip = BUILT if built else ("disk.img",) if repo == REPO and disk_guest.running() else ()
    src = [os.path.join(repo, n) for n in os.listdir(repo) if not n.startswith(LEAVE) and n not in skip]
    src += [p for p in (os.path.join(built, n) for n in BUILT) if os.path.exists(p)] if built else []
    os.makedirs(dst)
    r = subprocess.run(["cp", "-a", REFLINK, "-t", dst, "--"] + src, capture_output=True, text=True)
    if r.returncode == 0:
        return None
    shutil.rmtree(dst, ignore_errors=True)
    return (r.stderr.strip().splitlines() or ["cp failed"])[-1]


def sweep():
    """Delete the copies whose run is gone. One a test still holds is left: its starter was killed, it was not."""
    for name in os.listdir(home()):
        kind, _, pid = name.rpartition("-")
        path = os.path.join(home(), name)
        if kind and pid.isdigit() and not os.path.exists(f"/proc/{pid}") and not tree_lock.holders(path):
            shutil.rmtree(path, ignore_errors=True)


def take_lock(what):
    """The one-suite-at-a-time lock (keep the file open), or who has it."""
    fh = open(os.path.join(home(), "suite.lock"), "a+")
    try:
        fcntl.flock(fh, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        fh.seek(0)
        return None, fh.read().strip() or "another run"
    fh.seek(0)
    fh.truncate()
    fh.write(f"{what} (pid {os.getpid()})\n")
    fh.flush()
    return fh, None


@contextlib.contextmanager
def gated_lock(how):
    """LOCK_SH while a build is published from the gated copy, LOCK_EX to replace it: each waits for the other."""
    with open(os.path.join(home(), "gated.lock"), "a") as fh:
        fcntl.flock(fh, how)
        yield


def bring_tree(repo):
    """The stamped tree's git objects, from the gated copy's store into the checkout's: --restamp compares
    what changed since with it."""
    with open(os.path.join(gated(), STAMP), encoding="utf-8") as fh:
        tree = json.load(fh).get("tree")
    if tree:
        pack = subprocess.run(["git", "pack-objects", "--stdout", "--revs", "-q"], cwd=gated(), capture_output=True,
                              input=f"{tree}\n^HEAD\n".encode()).stdout
        subprocess.run(["git", "unpack-objects", "-q"], cwd=repo, input=pack, capture_output=True)


def keep_gated(path, repo=REPO):
    """`path` passed the gate: it is what --publish publishes, and the checkout gets the stamp."""
    with gated_lock(fcntl.LOCK_EX):
        shutil.rmtree(gated(), ignore_errors=True)
        os.rename(path, gated())
    shutil.rmtree(failed(), ignore_errors=True)
    stamp = os.path.join(gated(), STAMP)
    if not os.path.exists(stamp):
        return
    back = os.path.join(repo, STAMP)
    os.makedirs(os.path.dirname(back), exist_ok=True)
    shutil.copyfile(stamp, back)
    bring_tree(repo)
    # OLDER THAN ANY BUILD: the checkout's own is not the one tested, so a plain --publish
    # from it is refused, while --restamp (which rebuilds) may read what passed.
    os.utime(back, (1, 1))


def freshen(dst, built, repo):
    """Every source that is not the one `built` was made from, made newer than any object in `dst`. By its
    own time it need not be: the checkout is free while a gate compiles, so an edit can be OLDER than the
    object made from the text before it, and make would go on with that object."""
    out = subprocess.run(["git", "ls-files", "-z", "-co", "--exclude-standard"], cwd=repo, check=True,
                         capture_output=True).stdout
    for name in filter(None, out.decode("utf-8", "surrogateescape").split("\0")):
        def key(root, name=name):
            try:
                st = os.lstat(os.path.join(root, name))
                return st.st_size, st.st_mtime_ns
            except OSError:
                return None
        if key(repo) != key(built) and os.path.isfile(os.path.join(dst, name)):
            os.utime(os.path.join(dst, name))


def place(kind):
    """Where a copy goes. A GATE'S IS ALWAYS THE SAME PATH: the compiler writes the folder into the debug
    information, and the kernel's id hashes its objects, so a new folder each time would make every
    published build a new kernel to the machines that update."""
    return os.path.join(home(), "gate" if kind == "gate" else f"{kind}-{os.getpid()}")


def die_with_parent():
    """In the child: SIGTERM when the starter goes, even by SIGKILL (Linux's PR_SET_PDEATHSIG)."""
    ctypes.CDLL(None).prctl(1, signal.SIGTERM)


def run(kind, argv, repo=REPO, own_slots=False):
    """`argv` in a copy, from its root: its exit code. None when the caller is to run in place, which is
    in a copy already or cannot have one; the suite's lock is then held until this process ends.
    `own_slots`: it was given VM slots of its own, and may run beside another."""
    global _suite
    if os.environ.get(IN_COPY):
        return None
    os.makedirs(home(), exist_ok=True)
    lock, who = (None, None) if own_slots else take_lock(f"{kind}: {' '.join(argv)[:120]}")
    if who:
        print(f"snapshot: REFUSING -- {who} is running, and uses the same VM slots. Wait for it, or stop it.")
        return 1
    _suite = lock
    if why_in_place(repo):
        return None
    sweep()
    path = place(kind)
    if os.path.isdir(path):                      # a killed gate's: its lock is ours now
        if tree_lock.holders(path):
            print(f"snapshot: REFUSING -- {tree_lock.describe(tree_lock.holders(path))} still runs in {path}")
            return 1
        shutil.rmtree(path)
    # The gate after a red one goes on from that one's clean build.
    built = failed() if kind == "gate" and "--skip-clean" in argv and os.path.isdir(failed()) else None
    why = copy(path, repo, built)
    if why:
        print(f"snapshot: no copy ({why}) -- running in place: this checkout is locked until it ends")
        return None
    if built:
        freshen(path, built, repo)
    if "--head" in argv:
        # THE COMMIT ALONE, whatever is being edited here by now: a gate queued behind another run copied a
        # half-made change along and passed on that (2026-12-30).
        for cmd in (["reset", "-q", "--hard", "HEAD"], ["clean", "-qfd"]):
            subprocess.run(["git", *cmd], cwd=path, check=True)
        argv = [a for a in argv if a != "--head"]     # done here: the commit's own script may not know the word
    print(f"snapshot: running in a copy, {path} -- this checkout stays free", flush=True)
    child, asked = None, []

    def forward(sig, _frame):
        # ONCE, and to all of it, as a terminal's Ctrl-C reaches a job: the child has a session of its own, so
        # the terminal's does not reach it too. SIGINT, which every tool here cleans up after; a second
        # request is SIGTERM.
        asked.append(sig)
        if child and child.poll() is None:
            os.killpg(child.pid, signal.SIGINT if len(asked) == 1 else signal.SIGTERM)

    old = {s: signal.signal(s, forward) for s in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP)}
    rc = 1
    try:
        child = subprocess.Popen(argv, cwd=path, env=dict(os.environ, **{IN_COPY: path}), start_new_session=True,
                                 preexec_fn=die_with_parent)
        rc = child.wait()
    finally:
        if rc == 0 and kind == "gate":
            keep_gated(path, repo)
        elif kind == "gate" and os.path.exists(os.path.join(path, CLEAN_BUILT)):
            shutil.rmtree(failed(), ignore_errors=True)
            os.rename(path, failed())
        else:
            shutil.rmtree(path, ignore_errors=True)
        for s, h in old.items():
            signal.signal(s, h)
        _suite = None
        if lock:
            lock.close()
    return rc if rc >= 0 else 128 - rc


def run_self(kind, path_options=(), own_slots=False):
    """This very command again, in a copy; does not return when there is one. An option in `path_options`
    names a path, which means the caller's folder and not the copy's."""
    args = sys.argv[1:]
    for i, a in enumerate(args):
        name, eq, value = a.partition("=")
        if name in path_options and eq:
            args[i] = f"{name}={os.path.abspath(value)}"
        elif i and args[i - 1] in path_options:
            args[i] = os.path.abspath(a)
    rc = run(kind, [sys.executable, os.path.relpath(os.path.abspath(sys.argv[0]), REPO)] + args, own_slots=own_slots)
    if rc is not None:
        sys.exit(rc)


def head(repo):
    r = subprocess.run(["git", "rev-parse", "HEAD"], cwd=repo, capture_output=True, text=True)
    return r.stdout.strip() if r.returncode == 0 else None


def gated_for(repo=REPO):
    """The gated copy when it is of the commit `repo` is on, else None. What is uncommitted HERE does not matter,
    the copy has none of it; what was uncommitted THERE does, and its own --publish refuses that."""
    if why_in_place(repo) or not os.path.exists(os.path.join(gated(), STAMP)):
        return None
    return gated() if head(repo) and head(repo) == head(gated()) else None


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd")
    r = sub.add_parser("run", help="run a command in a copy, or here when there can be none")
    r.add_argument("--kind", default="run")
    r.add_argument("argv", nargs=argparse.REMAINDER)
    a = ap.parse_args()
    if a.cmd == "run":
        argv = a.argv[1:] if a.argv[:1] == ["--"] else a.argv
        rc = run(a.kind, argv)
        if rc is not None:
            return rc
        # IN PLACE, as this very process: what kills it kills the run, and the suite's lock goes along.
        if _suite:
            os.set_inheritable(_suite.fileno(), True)
        os.environ[IN_PLACE] = "1"
        os.execvp(argv[0], argv)
    names = sorted(os.listdir(home())) if os.path.isdir(home()) else []
    for n in names:
        p = os.path.join(home(), n)
        if os.path.isdir(p):
            print(f"  {n:<18} {(head(p) or '?')[:9]}  {tree_lock.describe(tree_lock.holders(p)) or 'idle'}")
    if not any(os.path.isdir(os.path.join(home(), n)) for n in names):
        print("  no copies")
    return 0


if __name__ == "__main__":
    sys.exit(main())
