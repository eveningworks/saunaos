"""tools/lib/gui_remote.py -- a second Linux host that runs part of gui_regress.

The GUI suite is throughput-bound: ~170 tools, each its own guest, and
one host's cores are the ceiling. A second x86-64 Linux host with QEMU
(local_info.txt: "THE XEON RUNNER") takes tools off the same queue:

    gui_regress.py --remote xeon         # or SAUNAOS_GUI_REMOTE=xeon in the environment

THE WHOLE EXCHANGE IS ONE SSH SESSION. The host gets a mirror of this
checkout by rsync (`~/saunaos-runner`, build output included: it never
builds) and the run's fresh image, then runs `gui_regress.py --serve`,
which takes one tool per line on stdin and answers each with a result
line on stdout. Local and remote slots pull from ONE longest-first
queue, so the split balances itself; a session per tool would meet
sshd's MaxStartups/MaxSessions, which refuse the tenth-odd parallel one.

OPTIONAL BY CONSTRUCTION: an unreachable, busy or failing host prints one
line and the run goes on locally; a session that dies mid-run hands its
unfinished tools back to the local slots (`run()` answers None). Nothing
the remote host does can fail the gate except a tool's own verdict.

Results come back WHOLE -- the tool's output in the result line -- so the
history rows (test_history.py) and the summary are written HERE, as for a
local tool; only `--logs`' files (.klog, the failure bundles) are pulled
back by rsync at the end.
"""

import json
import os
import queue
import shlex
import subprocess
import sys
import threading
import time

import toolpath

REPO = os.path.dirname(toolpath.TOOLS)
ENV = "SAUNAOS_GUI_REMOTE"

MIRROR = "saunaos-runner"          # the checkout's copy, in the remote home
WORK = "saunaos-runner-work"       # the run's image and logs, beside it
LOCK = ".saunaos-runner.lock"      # one run per remote host, held by flock

# A TRAILING SLASH IS A DIRECTORY, A LEADING ONE THE MIRROR'S ROOT. What a
# guest run never reads: history, the cross toolchain, caches (the QEMU
# matrix's images are sparse, and the copy is not: 420 MiB became 9 GiB),
# the images and logs at the root (the run's image is sent on its own),
# this checkout's test lock, and the private addresses file.
EXCLUDES = ["/.git/", "/toolchain/", "/screenshots/", "/todisk/", "/.trail/",
            "/.claude/", "/.cache/", "/.ruff_cache/", "/.qemu_matrix/", "/.test-lock*",
            "/local_info.txt", "/compile_commands.json",
            "/build/nogpl/", "/build/hostui/", "/build/linux/", "/*.img", "/*.img.gz", "/*.log",
            "/*.ppm", "/.vm*", "__pycache__/"]

READY = "@@READY "
DONE = "@@DONE "
END = "@@END"         # the runner finished: let what runs finish. EOF without it: abort.

# Results the HOST caused before it stops being given tools.
INFRA_LIMIT = 3

SSH_OPTS = ["-o", "BatchMode=yes", "-o", "ConnectTimeout=5",
            "-o", "ServerAliveInterval=15", "-o", "ServerAliveCountMax=4"]


def configured(flag):
    """The host to use: --remote, else $SAUNAOS_GUI_REMOTE; '' and 'none' are off."""
    host = flag if flag is not None else os.environ.get(ENV, "")
    return "" if host in ("", "none") else host


def _say(msg):
    print(f"gui_regress: remote: {msg}", flush=True)


class Remote:
    """One remote host's session: start() it, run() tools on it from any
    thread, finish() it. A dead session answers every run() with None."""

    def __init__(self, host, jobs=0):
        self.host = host
        self.want_jobs = jobs
        self.jobs = 0
        self.proc = None
        self.alive = False
        self._lock = threading.Lock()
        self._send = threading.Lock()
        self._waiting = {}          # id -> [Event, result]
        self._next = 0
        self._lines = queue.Queue()
        self._errs = []
        self.infra = 0
        self.ran = []               # tools that finished here: their logs are fetched

    # ---- setting up ------------------------------------------------------

    def _ssh(self, *cmd, **kw):
        return subprocess.run(["ssh", *SSH_OPTS, self.host, *cmd], capture_output=True,
                              text=True, **kw)

    def _rsync(self, *args):
        r = subprocess.run(["rsync", "-a", "-e", "ssh " + " ".join(SSH_OPTS), *args],
                           capture_output=True, text=True)
        return r.returncode == 0, (r.stderr or r.stdout).strip()

    def _line(self, timeout):
        try:
            return self._lines.get(timeout=timeout)
        except queue.Empty:
            return None

    def start(self, disk, args):
        """Lock the host, mirror the tree, send `disk`, start --serve.
        True when slots are ready; else says why once and returns False."""
        t0 = time.time()
        serve = ["python3", "-u", f"{MIRROR}/tools/runners/gui_regress.py", "--serve",
                 "--disk", f"{WORK}/fresh.img", "--timeout", str(args.timeout),
                 "-j", str(self.want_jobs or 0)]
        if args.logs:
            serve += ["--logs", f"{WORK}/logs"]
        if args.race_delay > 0:
            serve += ["--race-delay", str(args.race_delay)]
        # THE LOCK IS HELD FROM BEFORE THE MIRROR IS WRITTEN UNTIL --serve
        # EXITS: a second run's rsync would otherwise rewrite the tree under
        # this one's guests. `read` takes the go line, then --serve
        # inherits the rest of stdin and the lock's descriptor.
        script = (f"echo @@LOCKED; read go; [ \"$go\" = go ] || exit 0; "
                  f"exec {' '.join(shlex.quote(a) for a in serve)}")
        remote_cmd = (f"flock -n ~/{LOCK} sh -c {shlex.quote(script)} || echo @@BUSY")
        try:
            self.proc = subprocess.Popen(["ssh", *SSH_OPTS, self.host, remote_cmd],
                                         stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                         stderr=subprocess.PIPE, text=True, bufsize=1)
        except OSError as e:
            _say(f"{self.host}: cannot start ssh ({e}) -- running everything locally")
            return False
        threading.Thread(target=self._reader, daemon=True).start()
        self._err_thread = threading.Thread(target=self._drain_err, daemon=True)
        self._err_thread.start()

        first = self._line(20)
        if first != "@@LOCKED":
            if first is None:            # ssh's own complaint, once it has exited
                self._kill()
                self._err_thread.join(2)
            why = ("busy -- another run holds it" if first == "@@BUSY" else
                   "not reachable" + (f" ({self._err_tail()})" if self._err_tail() else ""))
            _say(f"{self.host} {why} -- running everything locally")
            self._kill()
            return False

        mkdir = self._ssh("mkdir", "-p", f"{MIRROR}", f"{WORK}/logs", timeout=30)
        ok, err = (mkdir.returncode == 0, mkdir.stderr.strip())
        if ok:
            ok, err = self._rsync("--delete", *[f"--exclude={e}" for e in EXCLUDES],
                                  f"{REPO}/", f"{self.host}:{MIRROR}/")
        if ok:
            # -S keeps the image sparse there: it is ~9 GB apparent.
            ok, err = self._rsync("-S", disk, f"{self.host}:{WORK}/fresh.img")
        if not ok:
            _say(f"{self.host}: could not copy the build ({err.splitlines()[-1] if err else '?'})"
                 f" -- running everything locally")
            self._kill()
            return False

        self.proc.stdin.write("go\n")
        self.proc.stdin.flush()
        ready, deadline = "", time.time() + 120
        while ready is not None and not ready.startswith(READY) and time.time() < deadline:
            ready = self._line(max(0.1, deadline - time.time()))
        if not ready or not ready.startswith(READY):
            _say(f"{self.host}: --serve did not start ({self._err_tail() or ready or 'no answer'})"
                 f" -- running everything locally")
            self._kill()
            return False
        info = json.loads(ready[len(READY):])
        self.jobs = int(info.get("jobs", 0))
        if not self.jobs:
            _say(f"{self.host}: {info.get('why', 'no room for a guest')} -- running everything locally")
            self._kill()
            return False
        mine = subprocess.run(["qemu-system-x86_64", "--version"], capture_output=True,
                              text=True).stdout.splitlines()[:1]
        if mine and info.get("qemu") != mine[0]:
            _say(f"{self.host} runs {info.get('qemu')!r}, this host {mine[0]!r}: a tool that "
                 f"fails only there may be the QEMU")
        self.alive = True
        _say(f"{self.host}: {self.jobs} slot(s), tree copied in {time.time() - t0:.0f}s")
        return True

    # ---- the session -----------------------------------------------------

    def _reader(self):
        """Every stdout line: results to their waiters, the rest to start()."""
        for line in self.proc.stdout:
            line = line.rstrip("\n")
            if line.startswith(DONE):
                try:
                    res = json.loads(line[len(DONE):])
                except ValueError:
                    continue
                with self._lock:
                    w = self._waiting.pop(res.get("id"), None)
                if w:
                    w[1] = res
                    w[0].set()
            else:
                self._lines.put(line)
        # EOF: the session is gone, and every tool still out on it comes
        # back unanswered so the local slots can take it.
        self._lines.put(None)            # and start() stops waiting at once
        with self._lock:
            self.alive = False
            for w in self._waiting.values():
                w[0].set()
            self._waiting.clear()

    def _drain_err(self):
        """ssh's stderr, kept to its last lines: an undrained pipe fills at
        64 KiB and stalls the remote side mid-run."""
        for line in self.proc.stderr:
            if line.strip():
                self._errs.append(line.strip())
                del self._errs[:-5]

    def _err_tail(self):
        return self._errs[-1] if self._errs else ""

    def run(self, name, script, slot, vm_args, kvm):
        """Run one tool in remote slot `slot`: {rc, secs, summary, out}, or
        None when the session is gone (the tool is the caller's again)."""
        w = [threading.Event(), None]
        with self._lock:
            if not self.alive:
                return None
            self._next += 1
            tid = self._next
            self._waiting[tid] = w
        msg = json.dumps({"id": tid, "name": name, "script": script, "slot": slot,
                          "vm": vm_args, "kvm": kvm})
        try:
            with self._send:
                self.proc.stdin.write(msg + "\n")
                self.proc.stdin.flush()
        except (OSError, ValueError):
            with self._lock:
                self._waiting.pop(tid, None)
                self.alive = False
            return None
        w[0].wait()
        r = w[1]             # None: set by the reader's EOF, the session died
        if r is not None and r.get("infra"):
            # THE HOST'S FAULT, NOT THE TOOL'S (a full /tmp, a refused port):
            # never a FAIL. The tool goes back to a local slot, and a host
            # that keeps doing it is retired for the rest of the run.
            with self._lock:
                self.infra += 1
                retire = self.alive and self.infra >= INFRA_LIMIT
                if retire:
                    self.alive = False
            _say(f"{self.host}: {name} did not run there ({r.get('summary', '?')})"
                 + (" -- the rest run here" if retire else " -- it runs here"))
            return None
        if r is not None:
            with self._lock:
                self.ran.append(name)
        return r

    def finish(self, logs=None, clean=True):
        """End the session; pull the logs of the tools that finished there
        into `logs`. Not `clean` (an interrupted run): --serve stops its
        guests and tools at once instead of finishing them, so the host is
        not left busy for the next run."""
        if not self.proc:
            return
        try:
            if clean:
                self.proc.stdin.write(END + "\n")
            self.proc.stdin.close()
        except (OSError, ValueError):
            pass
        try:
            self.proc.wait(timeout=120 if clean else 20)
        except subprocess.TimeoutExpired:
            self._kill()
        if logs and self.ran:
            # ONLY what finished there: a tool its dead session handed back
            # has its whole log here, and the remote half-log must not win.
            keep = []
            for n in self.ran:
                keep += [f"--include={n}.log", f"--include={n}.klog", f"--include={n}.bundle/***"]
            ok, err = self._rsync(*keep, "--exclude=*", f"{self.host}:{WORK}/logs/",
                                  f"{os.path.abspath(logs)}/")
            if not ok:
                _say(f"{self.host}: could not fetch its logs ({err.splitlines()[-1] if err else '?'})")

    def _kill(self):
        self.alive = False
        if self.proc and self.proc.poll() is None:
            self.proc.kill()
            try:
                self.proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                pass


def serve_loop(handle, jobs_line, abort):
    """The --serve side: `jobs_line` is the READY payload; then each line
    of `sys.stdin` is a tool, run on its own thread by `handle(task) ->
    result`, answered as one DONE line. END then EOF (the runner finished)
    waits for what is running; EOF alone (it was interrupted, or its ssh
    died) calls `abort()`, which does not return."""
    out = sys.__stdout__          # the pipe itself, not a runner's capture of it
    send = threading.Lock()
    print(READY + json.dumps(jobs_line), file=out, flush=True)
    threads = []

    def one(task):
        try:
            res = handle(task)
        except Exception as e:                  # the host's failure, not the tool's
            res = {"rc": 1, "infra": True, "secs": 0.0, "summary": f"--serve: {e!r}", "out": repr(e)}
        res["id"] = task.get("id")
        with send:
            print(DONE + json.dumps(res), file=out, flush=True)

    ended = False
    for line in sys.stdin:
        line = line.strip()
        if line == END:
            ended = True
            continue
        try:
            task = json.loads(line)
        except ValueError:
            continue
        t = threading.Thread(target=one, args=(task,), daemon=True)
        t.start()
        threads.append(t)
    if not ended:
        abort()
    for t in threads:
        t.join()
