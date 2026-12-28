#!/usr/bin/env python3
"""SaunaOS's programs on Linux: the shim held to SaunaOS's own tests, and
w16 judged by what it draws (docs/design/linux-port-design.md).

WHAT IT RUNS, all natively, no QEMU, side by side, each over a root of
its own, which is a session of its own (linux/shim/path.c):

  - the ring-3 tests the image ships in /tests that ask what a program
    asks (files, threads, shared memory, channels, signals, libc), linked against linux/shim/ instead of
    the kernel. They were written to judge the kernel, so they are the
    contract. EXPECTED names the few checks that read what Linux does not
    report about ANOTHER thread, by their exact words: one of them passing
    is an error too, so the list cannot outlive its reason.
  - w16 under linux/host/'s headless desktop, with fontd: a DOS program's
    text and exit code, mode 13h's first sixteen colours pixel by pixel, a
    Win16 window's title bar and a GDI program's shapes, and that the JIT's
    pages really became executable.
  - linux/etc/settings.d's defaults against the kernel's own sources.

  python3 tools/hostchecks/linux_shim_hostcheck.py
  python3 tools/hostchecks/linux_shim_hostcheck.py --keep DIR       # logs and frames
  python3 tools/hostchecks/linux_shim_hostcheck.py --positive-control

--positive-control builds the shim from a patched COPY, once per control,
and each must turn its own check red -- one of them a syscall row nobody
answers, which must fail the BUILD, naming the call.
"""

# SaunaOS programs over linux/shim/: the /tests suite as the shim's
# conformance test, and w16's frames under the headless host.
RUNNER = {"name": "linux_shim", "covers": "SaunaOS's own ring-3 tests and w16, run natively on Linux over linux/shim/",
          "parallel": True, "gate": True}

import argparse
import concurrent.futures
import os
import pty
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402

ROOT = toolpath.REPO
NAME = "linux_shim_hostcheck"
BUILT = os.path.join("build", "linux")
TIMEOUT = 60          # a loaded gate's; every program here ends in about five seconds
CONTROL_TIMEOUT = 15  # a broken shim may hang its program, and that is red too

TESTS = ["file_test", "thread_test", "shm_test", "signal_test", "libc_test", "stdio_test",
         "append_test", "chan_test", "clipobj_test", "cwd_test", "env_test", "fd_test", "flock_test", "fork_test",
         "fpu_test", "fsposix_test", "fsync_test", "futex_test", "getdents_test", "heaprace_test",
         "libc4_test", "libc5_test", "libc6_test", "pipe_test", "pipefull_test", "random_test", "sleep_test",
         "spacepath_test", "ufileop_test", "waitany_test", "initfini_test"]
# What those start.
HELPERS = ["tests/env_child", "tests/pipedrain", "utils/cat", "utils/echo", "utils/mkdir", "tests/shm_child", "tests/spin_test", "tests/catin", "tests/sigpoke", "tests/crash_test", "tests/exit_test",
           "utils/hello", "utils/true"]
# What a check asks of the KERNEL about another thread or a mapping, which
# this port leaves to Linux's own tools (linux/shim/misc.c's proc_info has no threads).
EXPECTED = {
    "thread_test": ["a waiter on a held mutex is parked on a futex",
                    "a waiter on a held read-write lock is parked on a futex",
                    "a waiter on a held stdio stream is parked on a futex",
                    "a thread's stack is an RW anonymous mapping of its own",
                    "...with one PROT_NONE guard page directly below it"],
    # Its server is started as a second account, which only root may do on Linux.
    "chan_test": ["...and goes to its own account's next, with the ring it had"],
    # Linux takes one argument or variable of 128 KiB at most, whatever the total.
    "env_test": ["an environment filling the budget the arguments leave spawns"],
}
# Either way: it turns on the order the host's filesystem lists a folder in.
MAY = {"ufileop_test": ["a second name is not linked to a copy since replaced"]}
EGA = [(0, 0, 0), (0, 0, 170), (0, 170, 0), (0, 170, 170), (170, 0, 0), (170, 0, 170), (170, 85, 0),
       (170, 170, 170), (85, 85, 85), (85, 85, 255), (85, 255, 85), (85, 255, 255), (255, 85, 85),
       (255, 85, 255), (255, 255, 85), (255, 255, 255)]

# (name, file under linux/shim/, before, after, the checks that must go red)
CONTROLS = [
    ("a shared object nobody holds alive", "mem.c",
     "if (rc == 0) rc = (int)lx2(__NR_flock, fd, LOCK_SH);\n    if (rc == 0) {",
     "if (rc == 0) {", ["shm_test"]),
    ("signal masks in Linux's numbering", "proc.c",
     "return (m & 0xFFFFFFFEull) >> 1;", "return m;", ["signal_test"]),
    ("a JIT page that never turns executable", "mem.c",
     "return lx3(__NR_mprotect, a1, a2, a3);",
     "return a3 & SYS_PROT_EXEC ? -EACCES : lx3(__NR_mprotect, a1, a2, a3);", ["jit"]),
    ("SaunaOS's paths left to the host", "path.c",
     "(g_sealed || is_own(abs))", "g_sealed", ["dos text", "win16"]),
    ("a syscall nobody answers", "answers.h",
     "#define LX_sys_sleep lx_sleep\n", "", ["build"]),
]


def make(targets, *settings):
    r = subprocess.run(["make", f"-j{hostcheck.jobs()}", *targets, *settings], cwd=ROOT, capture_output=True, text=True)
    return r.returncode, r.stdout + r.stderr


class Programs:
    """The ELFs `built` holds, stripped once, and the roots they are run in."""

    def __init__(self, tmp, built, limit=TIMEOUT):
        self.tmp, self.limit = tmp, limit
        self.elf = {}                    # "bin/w16" -> its stripped file
        store = os.path.join(tmp, "elf")
        for sub, into in (("utils", "bin"), ("host", "bin"), ("services", "bin"), ("tests", "tests"), ("own", "tests")):
            for base, _, files in os.walk(os.path.join(ROOT, built, sub)):
                for f in files:
                    if f.endswith(".elf"):
                        self.elf[f"{into}/{f[:-4]}"] = (os.path.join(base, f), os.path.join(store, into, f[:-4]))
        for into in ("bin", "tests"):
            os.makedirs(os.path.join(store, into))
        with concurrent.futures.ThreadPoolExecutor(hostcheck.jobs()) as pool:
            list(pool.map(lambda e: subprocess.run(["strip", "-o", e[1], e[0]], check=True), self.elf.values()))

    def root(self, name, sealed):
        """A root of its own for one check -- which makes it a session of its own (linux/shim/path.c)."""
        own = os.path.join(self.tmp, name.replace(" ", "-"))
        root, runtime = os.path.join(own, "root"), os.path.join(own, "runtime")
        for d in ("bin", "boot", "tests", "home/user", "tmp", "var/tmp", "media"):
            os.makedirs(os.path.join(root, d))
        os.mkdir(runtime, 0o700)
        share = os.path.join(ROOT, BUILT, "root", "usr", "share")
        os.makedirs(os.path.join(root, "usr", "share"))
        for d in os.listdir(share):
            os.symlink(os.path.join(share, d), os.path.join(root, "usr", "share", d))
        shutil.copytree(os.path.join(ROOT, "linux", "etc"), os.path.join(root, "etc"))
        shutil.copy(os.path.join(ROOT, "data", "etc", "timezones"), os.path.join(root, "etc"))
        with open(os.path.join(root, "etc", "shim-mark"), "w") as fh:
            fh.write("shimtst\n")      # linux/tests/shim_test.c's: this /etc, not the host's
        for name_in, (_, stripped) in self.elf.items():
            os.link(stripped, os.path.join(root, name_in))
        with open(os.path.join(root, ".saunaos-root"), "w") as fh:
            fh.write(f"runtime={runtime}\n" + ("sealed=1\n" if sealed else ""))
        return own, root

    def run(self, name, argv, env=(), tty=False, sealed=False):
        """(exit status or None at the time limit, everything it wrote, the check's folder)."""
        own, root = self.root(name, sealed)
        # What init gives a program on SaunaOS.
        full = {"PATH": "/bin:/usr/bin", "HOME": "/" if sealed else os.path.join(root, "home"), **dict(env)}
        ours, theirs = pty.openpty() if tty else os.pipe()
        p = subprocess.Popen([root + argv[0], *(a.replace("@", own) for a in argv[1:])],
                             stdin=theirs if tty else subprocess.DEVNULL, stdout=theirs, stderr=theirs,
                             env=full, cwd=root, process_group=0)
        os.close(theirs)
        out = []

        def drain():
            while True:
                try:
                    chunk = os.read(ours, 65536)
                except OSError:      # a pty whose last writer has gone
                    break
                if not chunk:
                    break
                out.append(chunk)
        t = threading.Thread(target=drain, daemon=True)
        t.start()
        try:
            status = p.wait(self.limit)
        except subprocess.TimeoutExpired:
            os.killpg(p.pid, 9)      # the group this started, and nothing else
            p.wait()
            status = None
        t.join(5)
        text = b"".join(out).decode("utf-8", "replace")
        with open(os.path.join(own, "log"), "w") as fh:
            fh.write(text)
        return status, text, own


def read_ppm(path):
    """(w, h, pixel(x, y)) of a frame the host wrote, or None."""
    if not os.path.exists(path):
        return None
    with open(path, "rb") as fh:
        magic, size, _ = fh.readline(), fh.readline().split(), fh.readline()
        px = fh.read()
    if magic != b"P6\n":
        return None
    w, h = int(size[0]), int(size[1])
    return w, h, lambda x, y: tuple(px[(y * w + x) * 3:(y * w + x) * 3 + 3])


def conformance(s, test):
    status, out, _ = s.run(test, [f"/tests/{test}"], sealed=True, tty=test == "stdio_test")
    if status is None:
        return [f"{test}: still running after {s.limit} s"]
    failed = [re.split(r"FAIL ", line, maxsplit=1)[1].strip() for line in out.splitlines() if ": FAIL " in line]
    known = EXPECTED.get(test, [])
    bad = [f"{test}: {f}" for f in failed if not any(f.startswith(k) for k in known + MAY.get(test, []))]
    bad += [f"{test}: {k!r} passes now -- take it off EXPECTED" for k in known if not any(f.startswith(k) for f in failed)]
    if status != len(failed):       # each test exits with its count, so one that died says so here
        bad.append(f"{test}: exit status {status} beside {len(failed)} failed checks")
    return bad


def shown(s, name, program, seconds, look, env=(), extra=()):
    """w16 on `program` under the host: what `look(log, frame)` finds wrong."""
    status, out, own = s.run(name, ["/bin/saunaos-host", "--frames", "@", "--seconds", str(seconds),
                                    "/bin/w16", *extra, program], env=env)
    if status is None:
        return [f"{name}: still running after {s.limit} s"]
    return [f"{name}: {w}" for w in look(out, read_ppm(os.path.join(own, "window-0.ppm")))]


def own_test(s):
    """linux/tests/shim_test.c, over an unsealed root, and traced: a long path must not hurt the tracer."""
    link = os.path.realpath("/etc/localtime")
    city = re.sub("[_-]", "", os.path.basename(link)).lower()
    with open(os.path.join(ROOT, "data", "etc", "timezones")) as fh:
        zones = dict(row.split(",")[:2] for row in fh if "," in row and not row.startswith("#"))
    env = [("SAUNAOS_TRACE", "1")] + ([("SHIM_ZONE_MINUTES", zones[city])] if city in zones else [])
    status, out, _ = s.run("shim_test", ["/tests/shim_test"], env=env)
    if status is None:
        return [f"shim_test: still running after {s.limit} s"]
    bad = [ln.split("FAIL ", 1)[1] for ln in out.splitlines() if "shim_test: FAIL" in ln]
    return [f"shim_test: {b}" for b in bad] or ([f"shim_test: exit status {status}"] if status else [])


def orphan(s):
    """A desktop killed outright: the program it showed must close by itself."""
    own, root = s.root("orphan", False)
    log = open(os.path.join(own, "log"), "w")
    env = {"PATH": "/bin", "HOME": os.path.join(root, "home")}
    p = subprocess.Popen([root + "/bin/saunaos-host", "/bin/w16", "/usr/share/w16/hello.exe"], stdin=subprocess.DEVNULL,
                         stdout=log, stderr=log, env=env, cwd=root, process_group=0)

    def running(name):
        """pids running `name` from this root."""
        found = []
        for pid in filter(str.isdigit, os.listdir("/proc")):
            try:
                if os.readlink(f"/proc/{pid}/exe") == os.path.realpath(root) + "/bin/" + name:
                    found.append(int(pid))
            except OSError:
                pass
        return found

    def wait(cond):
        end = time.monotonic() + s.limit
        while time.monotonic() < end and not cond():
            time.sleep(0.05)  # sleep-ok: a poll of /proc, which nothing announces
        return cond()
    try:
        if not wait(lambda: running("w16") and "from fontd" in open(log.name).read()):
            return ["orphan: w16 never started"]
        for pid in running("saunaos-host"):
            if pid != p.pid:                 # the one that serves; p only watches it
                os.kill(pid, signal.SIGKILL)
        return [] if wait(lambda: not running("w16")) else ["orphan: w16 runs on after its desktop died"]
    finally:
        try:
            os.killpg(p.pid, signal.SIGKILL)  # the group this started, and nothing else
        except ProcessLookupError:
            pass
        p.wait()
        log.close()


def look_dos(out, f):
    if "HELLO.COM ended, exit code 0" not in out:
        return ["HELLO.COM did not run to its end"]
    if not f:
        return ["no frame"]
    text = sum(f[2](x, y) == (170, 170, 170) for x in range(240) for y in range(23, 40))
    return [] if text > 300 and f[2](400, 300) == (0, 0, 0) else [f"its first line is not on the screen ({text} text pixels)"]


def look_vga(_out, f):
    if not f:
        return ["no frame"]
    got = [f[2](c * 40 + 20, 37) for c in range(16)]
    return [] if got == EGA else [f"mode 13h's first sixteen colours are {got}"]


def look_win16(_out, f):
    if not f:
        return ["no frame"]
    return [] if f[2](60, 10) == (0, 0, 168) and f[2](300, 100) == (255, 255, 255) else ["no Windows 3.1 title bar over a white window"]


def look_gdi(_out, f):
    if not f:
        return ["no frame"]
    return [] if f[2](160, 70) == (255, 0, 0) and f[2](203, 72) == (0, 255, 0) else ["the red box and green disc are not there"]


def look_jit(out, _f):
    return [] if re.search(r"mprotect\(\d+, \d+, 5\) = 0", out) else ["no page of compiled code became executable"]


def checks(s):
    """name -> a call answering what is wrong, for everything run from `s`."""
    dos, win = "/usr/share/w16/dos/", "/usr/share/w16/"
    out = {t: (lambda t=t: conformance(s, t)) for t in TESTS}
    out["shim_test"] = lambda: own_test(s)
    out["orphan"] = lambda: orphan(s)
    out["dos text"] = lambda: shown(s, "dos text", dos + "hello.com", 4, look_dos)
    out["vga"] = lambda: shown(s, "vga", dos + "vgademo.com", 4, look_vga)
    out["win16"] = lambda: shown(s, "win16", win + "hello.exe", 4, look_win16)
    out["gdi"] = lambda: shown(s, "gdi", win + "gdi.exe", 4, look_gdi)
    out["jit"] = lambda: shown(s, "jit", dos + "ticks.com", 4, look_jit, env=[("SAUNAOS_TRACE", "1")])
    return out


def settings_match():
    """The Linux root's defaults for the kernel's settings, against the kernel's sources."""
    def text(rel):
        with open(os.path.join(ROOT, rel)) as fh:
            return fh.read()
    declared = dict(re.findall(r"^\[(.+?)\]\n(?:.+\n)*?Default=(.+)$", text("linux/etc/settings.d/system.conf"), re.M))
    font = text("kernel/lib/font_config.c")
    want = {"font.face": re.search(r'#define FACE_DEFAULT "(.+?)"', font)[1],
            "font.mono": re.search(r'#define MONO_DEFAULT "(.+?)"', font)[1]}
    return [f"settings: {k} defaults to {declared.get(k)!r} here and {v!r} in the kernel"
            for k, v in want.items() if declared.get(k) != v]


def timed(call):
    t = time.monotonic()
    bad = call()
    return bad, time.monotonic() - t


def side_by_side(calls):
    """[(name, result)] of a dict of calls, a thread each: every one mostly waits on its programs."""
    done = {}
    threads = [threading.Thread(target=lambda n=n, c=c: done.__setitem__(n, c())) for n, c in calls.items()]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    for n in calls:
        if n not in done:
            sys.exit(f"{NAME}: the check {n!r} itself failed")
    return [(n, done[n]) for n in calls]


def build_control(base, i):
    """Control `i`'s shim built into a directory of its own: (that directory, make's status, its log)."""
    _name, file, before, after, expect = CONTROLS[i]
    tmp = os.path.join(base, f"control{i}")
    shim = os.path.join(tmp, "shim")
    shutil.copytree(os.path.join(ROOT, "linux", "shim"), shim)
    hostcheck.stage(tmp, f"linux/shim/{file}", dest=f"shim/{file}", edits=[(before, after)], apply=True, tool=NAME)
    out = os.path.join(tmp, "out")
    progs = ["utils/w16/w16", "services/fontd/fontd", "host/saunaos-host"]
    if expect[0] in TESTS:
        progs = ["tests/" + expect[0], *HELPERS]
    return (tmp, *make([f"{out}/{p}.elf" for p in progs], f"LINUX_SHIM_DIR={shim}", f"LINUX_B={out}"))


def judge_control(i, tmp, rc, log):
    """Whether control `i` turned its checks red, and with what."""
    expect = CONTROLS[i][4]
    if rc:
        named = "LX_sys_sleep" in log
        return expect == ["build"] and named, "the build stops, naming LX_sys_sleep" if named else log[-300:]
    if expect == ["build"]:
        return False, "it built"
    s = Programs(os.path.join(tmp, "run"), os.path.join(tmp, "out"), CONTROL_TIMEOUT)
    results = side_by_side({n: c for n, c in checks(s).items() if n in expect})
    return all(bad for _, bad in results), "; ".join(b[0] if b else f"{n} still passes" for n, b in results)


def main():
    # A runner that starts this with `&` leaves Ctrl-C IGNORED, which every
    # program below would inherit; one that is caught is the default after an exec.
    signal.signal(signal.SIGINT, signal.default_int_handler)
    signal.signal(signal.SIGQUIT, signal.SIG_DFL)
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--keep", metavar="DIR", help="leave the logs and frames in DIR (made; must not exist)")
    ap.add_argument("--positive-control", action="store_true", help="break the shim in a copy, five ways; each must go RED")
    ap.add_argument("--programs", action="store_true", help="print the test programs linux/linux.mk builds, and exit")
    args = ap.parse_args()
    if args.programs:
        print(*("tests/" + t for t in TESTS), *HELPERS)
        return 0

    rc, log = make(["linux", "linux-tests"])
    if rc:
        print(log[-3000:])
        print(f"{NAME}: FAIL, make linux")
        return 1
    if args.positive_control:
        with tempfile.TemporaryDirectory(prefix="linuxshim.") as base:
            # Built one after another (they share build/userland/), then judged together.
            built = [build_control(base, i) for i in range(len(CONTROLS))]
            results = [r for _, r in side_by_side({i: (lambda i=i, b=b: judge_control(i, *b)) for i, b in enumerate(built)})]
        for (ok, said), c in zip(results, CONTROLS):
            print(f"  {'RED  ' if ok else 'green'} {c[0]}: {said}"[:220])
        red = sum(ok for ok, _ in results)
        print(f"{NAME}: positive control: {red} of {len(CONTROLS)} RED")
        return 0 if red == len(CONTROLS) else 1

    fails = hostcheck.stale_controls([(c[0], f"linux/shim/{c[1]}", c[2]) for c in CONTROLS]) + settings_match()
    with tempfile.TemporaryDirectory(prefix="linuxshim.") as tmp:
        s = Programs(tmp, BUILT)
        took = side_by_side({n: (lambda c=c: timed(c)) for n, c in checks(s).items()})
        results = [(n, r[0]) for n, r in took]
        slow = max(took, key=lambda r: r[1][1])
        if args.keep:
            shutil.copytree(tmp, args.keep, symlinks=True)
    for name, bad in results:
        print(f"  {'FAIL' if bad else 'ok  '} {name}")
        fails += bad
    for f in fails:
        print("  FAIL", f)
    print(f"{NAME}: {'FAIL' if fails else 'PASS'}, {len(results)} programs and tests run natively (the slowest, {slow[0]}, {slow[1][1]:.1f} s)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
