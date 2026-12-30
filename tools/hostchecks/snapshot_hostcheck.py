#!/usr/bin/env python3
"""A long run happens in a copy: the checkout stays free, and a gate's pass is of its own commit.

    python3 tools/hostchecks/snapshot_hostcheck.py
    python3 tools/hostchecks/snapshot_hostcheck.py --positive-control   # must FAIL

Holds tools/lib/snapshot.py to it on a small git repository of its own: the
command runs in the copy and holds the COPY's test lock; an edit made
meanwhile does not reach it; its exit code comes back and the copy goes; a
second run is refused; a killed run's copy is swept, one still in use is not;
SIGTERM reaches the command; a gate that passed leaves its copy, which is
offered for publishing for that commit alone -- not after another commit; a linked worktree runs in place.

`--positive-control` makes every commit look the same, so the copy of an
older one is offered and the run must fail.
"""

RUNNER = {
    "covers": "a suite or gate runs in a copy of the checkout, and publishes only the commit it passed on",
    "gate": True,
}

import argparse  # noqa: E402
import json  # noqa: E402
import os  # noqa: E402
import shutil  # noqa: E402
import signal  # noqa: E402
import subprocess  # noqa: E402
import sys  # noqa: E402
import tempfile  # noqa: E402
import threading  # noqa: E402

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import snapshot  # noqa: E402
import tree_lock  # noqa: E402

FAILED = []

# What runs "in the copy": it takes the copy's lock as a test does, says it is there, waits to be
# told to go on, and writes what it then sees.
CHILD = """
import fcntl, os, sys
fd = os.open(".test-lock", os.O_RDWR | os.O_CREAT); fcntl.flock(fd, fcntl.LOCK_SH)
out = sys.argv[1]
open(out + ".cwd", "w").write(os.getcwd())
os.mkfifo(out + ".go") if not os.path.exists(out + ".go") else None
open(out + ".up", "w").close()
open(out + ".go").read()
open(out, "w").write(open("file").read())
os.makedirs("build", exist_ok=True); open("build/.preflight-pass", "w").write("{}"); open("build/.clean-built", "w").close()
sys.exit(int(sys.argv[2]))
"""


def check(what, ok, detail=""):
    print(f"  {'PASS' if ok else 'FAIL'}  {what}" + (f"   {detail}" if detail and not ok else ""))
    if not ok:
        FAILED.append(what)


def git(repo, *args):
    subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@t", *args], cwd=repo, check=True, capture_output=True)


def write(path, text):
    with open(path, "w") as fh:
        fh.write(text)


def read(path):
    with open(path) as fh:
        return fh.read()


def during(kind, repo, out, rc, then, go=True):
    """snapshot.run() of CHILD, with `then()` called while it runs in its copy; the exit code.
    Without `go` it is left waiting, for `then` to end it."""
    os.mkfifo(out + ".go")
    seen = []

    def middle():
        while not os.path.exists(out + ".up"):
            if done.wait(0.01):
                return
        seen.append(then())
        if go:
            write(out + ".go", "go")

    done = threading.Event()
    t = threading.Thread(target=middle)
    t.start()
    try:
        got = snapshot.run(kind, [sys.executable, "-c", CHILD, out, str(rc)], repo=repo)
    finally:
        done.set()
        t.join()
    return got, seen[0] if seen else None


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--positive-control", action="store_true")
    a = ap.parse_args()
    tmp = tempfile.mkdtemp(prefix="snapcheck.")
    os.environ["SAUNAOS_SNAP_DIR"] = home = os.path.join(tmp, "snaps")
    for name in (snapshot.IN_COPY, snapshot.IN_PLACE):      # the gate runs this in a copy itself
        os.environ.pop(name, None)
    snapshot.REFLINK = "--reflink=auto"                     # /tmp shares no blocks
    if a.positive_control:
        snapshot.head = lambda repo: "same"
    try:
        repo = os.path.join(tmp, "repo")
        os.makedirs(repo)
        git(repo, "init", "-q")
        write(os.path.join(repo, "file"), "one")
        write(os.path.join(repo, ".gitignore"), "build/\n.test-lock*\n")
        git(repo, "add", "-A")
        git(repo, "commit", "-qm", "one")
        f = os.path.join(repo, "file")

        def edit():
            write(f, "edited")
            copies = [os.path.join(home, n) for n in os.listdir(home) if n.startswith("gui-")]
            again = snapshot.run("gui", ["true"], repo=repo)
            return tree_lock.holders(repo), [tree_lock.holders(c) for c in copies], again

        out = os.path.join(tmp, "a")
        rc, (mine, copys, again) = during("gui", repo, out, 3, edit)
        check("the command runs in a copy, from its root", read(out + ".cwd").startswith(home), read(out + ".cwd"))
        check("the checkout's lock is free meanwhile, and the copy's is held", not mine and len(copys) == 1 and bool(copys[0]),
              f"{mine} {copys}")
        check("an edit made meanwhile does not reach it", read(out) == "one", read(out))
        check("a second run is refused", again == 1, f"{again}")
        check("its exit code comes back", rc == 3, f"{rc}")
        check("...and its copy goes", [n for n in os.listdir(home) if n != "suite.lock"] == [], f"{os.listdir(home)}")

        os.makedirs(os.path.join(home, "gui-999999999"))
        check("a killed run's copy is swept at the next start", snapshot.run("gui", ["true"], repo=repo) == 0
              and not os.path.exists(os.path.join(home, "gui-999999999")))
        used = os.path.join(home, "gui-999999998")
        os.makedirs(used)
        holder = subprocess.Popen([sys.executable, "-c", "import fcntl, os\nfd = os.open('.test-lock', os.O_RDWR | os.O_CREAT)\n"
                                   "fcntl.flock(fd, fcntl.LOCK_SH)\nprint('held', flush=True)\ninput()"], cwd=used,
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        holder.stdout.readline()
        snapshot.run("gui", ["true"], repo=repo)
        check("...but not one a test still uses", os.path.isdir(used))
        holder.communicate("\n")

        out = os.path.join(tmp, "t")
        rc, _ = during("gui", repo, out, 0, lambda: os.kill(os.getpid(), signal.SIGTERM), go=False)
        check("SIGTERM reaches the command, as the SIGINT it cleans up after", rc in (1, 128 + signal.SIGINT)
              and not os.path.exists(out), f"{rc}")
        n = os.path.join(tmp, "ints")
        ints = ("import os, signal, sys, time\nseen = []\nsignal.signal(signal.SIGINT, lambda *a: seen.append(1))\n"
                f"os.kill({os.getpid()}, signal.SIGINT)\ntime.sleep(0.5)\nopen({n!r}, 'w').write(str(len(seen)))")
        snapshot.run("gui", [sys.executable, "-c", ints], repo=repo)
        check("...and once", read(n) == "1", read(n))

        write(f, "one")
        out = os.path.join(tmp, "g")
        write(os.path.join(repo, "extra"), "never committed")
        rc, _ = during("gate", repo, out, 0, lambda: None)
        os.remove(os.path.join(repo, "extra"))
        check("a gate's copy is always the same folder", read(out + ".cwd") == os.path.join(home, "gate"), read(out + ".cwd"))
        stamp = os.path.join(repo, snapshot.STAMP)
        check("a gate that passed leaves its copy, and its stamp here", rc == 0 and os.path.isdir(snapshot.gated())
              and os.path.exists(stamp))
        check("...older than any build here, which is not the one tested", os.path.exists(stamp) and os.stat(stamp).st_mtime < 2)
        check("that copy is offered for the commit it passed on", snapshot.gated_for(repo) == snapshot.gated())
        write(f, "two")
        check("...beside an uncommitted edit too, which it has none of", snapshot.gated_for(repo) == snapshot.gated())
        seen = os.path.join(tmp, "seen")
        write(os.path.join(repo, "stray"), "untracked")
        snapshot.run("gui", ["sh", "-c", f"cat file > {seen}; ls >> {seen}; echo \"args:$0\" >> {seen}", "--head"], repo=repo)
        os.remove(os.path.join(repo, "stray"))
        check("--head is the commit alone, not the edit nor a new file", read(seen).startswith("one") and "stray" not in read(seen) and "args:sh" in read(seen)
              and read(f) == "two", read(seen))
        git(repo, "commit", "-qam", "two")
        check("...and not for another commit", snapshot.gated_for(repo) is None)
        out = os.path.join(tmp, "h")
        rc, _ = during("gate", repo, out, 1, lambda: None)
        check("a gate that failed leaves the one before", rc == 1 and snapshot.head(snapshot.gated()) is not None
              and [n for n in os.listdir(home) if n.startswith("gate-")] == [])
        write(os.path.join(snapshot.failed(), "mark"), "")
        snapshot.run("gate", ["sh", "-c", "rm -rf build; exit 1"], repo=repo)
        check("...and one that ended before its clean build was whole leaves the earlier red one",
              os.path.exists(os.path.join(snapshot.failed(), "mark")))

        # An edit made while the red gate compiled: older than the object made from the text before it.
        write(f, "three")
        os.utime(f, (1_000_000_000, 1_000_000_000))
        write(os.path.join(snapshot.failed(), "build", "object"), "")
        os.makedirs(os.path.join(repo, "build"), exist_ok=True)
        write(os.path.join(repo, "build", "whose"), "the checkout's")
        write(os.path.join(snapshot.failed(), "build", "whose"), "the red gate's")
        both = os.path.join(tmp, "both")
        snapshot.run("gate", ["sh", "-c", f"cat file build/whose > {both}; test file -nt build/object && echo ' newer' >> {both}; exit 1", "--skip-clean"], repo=repo)
        check("--skip-clean goes on from the red gate's build, with the checkout's sources",
              read(both).startswith("threethe red gate's"), read(both))
        check("...an edit made while that one compiled among them: newer than its objects", read(both).endswith(" newer\n"),
              read(both))

        tree = os.path.join(tmp, "tree")
        git(repo, "worktree", "add", "-q", "--detach", tree)
        check("a linked worktree runs in place", snapshot.run("gui", ["true"], repo=tree) is None)
        check("...and holds the suite's lock until it ends", snapshot.take_lock("another")[0] is None)
        snapshot._suite = None

        # A gate before the commit: what it passed on is a git tree the checkout has never seen.
        write(f, "four")
        tree_of = ("import json, os, subprocess as s\ns.run(['git', 'add', '-A'], check=True)\n"
                   "t = s.run(['git', 'write-tree'], check=True, capture_output=True, text=True).stdout.strip()\n"
                   "os.makedirs('build', exist_ok=True)\njson.dump({'tree': t}, open('build/.preflight-pass', 'w'))")
        snapshot.run("gate", [sys.executable, "-c", tree_of], repo=repo)
        with open(stamp) as fh:
            passed = json.load(fh)["tree"]
        diff = subprocess.run(["git", "diff-tree", "-r", "--name-only", "HEAD", passed], cwd=repo, capture_output=True, text=True)
        check("the tree a gate passed on can be compared with here, for --restamp", diff.returncode == 0 and diff.stdout == "file\n",
              diff.stderr or diff.stdout)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print(f"snapshot_hostcheck: {'FAILED -- ' + '; '.join(FAILED) if FAILED else 'all checks passed'}")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
