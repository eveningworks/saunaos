#!/usr/bin/env python3
"""tools/tests/manual/race_hunt.py -- look for races in the kernel: two calls
touching the same bytes with nothing held, one of them half-way.

    python3 tools/tests/manual/race_hunt.py                  # build, run, list the line pairs
    python3 tools/tests/manual/race_hunt.py --guests 4       # more mixed load (each: 4 vCPUs, 2 GiB)
    python3 tools/tests/manual/race_hunt.py --only storm     # or ktest, or mix
    python3 tools/tests/manual/race_hunt.py --log FILE --elf ELF   # name the lines in a log from a real machine

WHAT IT RUNS. A copy of this tree, uncommitted edits included, is built with
`make KCSAN=1` (kernel/lib/kcsan.c, Linux's KCSAN) in ~/.cache/saunaos-race-hunt
-- kept, so a second run builds only what changed. On it, all at once:

  ktest   the in-kernel suite
  storm   guests running the ring-3 tests TWELVE AT A TIME, in an order of
          their own each (--seed). One at a time they hardly ever meet: the
          suites alone found 37 pairs on 2027-01-01, and none of the worst.
  mix     a guest doing what no test does at once (MIX): files and a USB stick,
          the network card, sound, windows opening and being
          killed, ps and strace looking on. Each job says how many rounds it
          made: a job at 0 was not part of the load.

A PAIR IS A CANDIDATE, NOT A BUG. Most are a figure read for show (`ps`), or
a flag looked at again under its lock. Before fixing one, MAKE IT FAIL on an
ordinary kernel: hold the gap open with a loop, or aim a load at it -- and
read the machine code, because `x++` and `x &= ~bit` are one instruction
there, which no preemption splits. That cleared 4 of 11 suspects.

WHAT A CLEAN LIST DOES NOT SAY: only code the load reached was looked at, and
QEMU has none of a laptop's USB, sound or graphics. The last line gives how
many lines of code had their turn.

THE POSITIVE CONTROL is kernel/lib/kcsan_test.c, which races on purpose: no
report of it means the kernel was not instrumented, and the run exits 2.

Exit: 0 the list was made (it may be long); 2 the build or the control failed.
"""
import argparse
import collections
import functools
import http.server
import json
import os
import random
import re
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import sanitize_run  # noqa: E402 -- copy_tree()
from usb_storage_test import fat_stick  # noqa: E402

RUNNER = {
    "covers": "races between system calls, by compiler instrumentation (KCSAN=1)",
    "manual": "its pairs are candidates for a person to judge, and it builds a second tree",
}

TREE = os.path.expanduser("~/.cache/saunaos-race-hunt")
CONTROL = "kernel/lib/kcsan_test.c"
BATCH = 12          # tests started together
BATCH_S = 5         # seconds before the next twelve
MIX_S = 45          # seconds the mixed load runs
STICK = "/media/RACE"
# One endless job each. `$n` is the copy's number, {web} the host's own server.
MIX = {
    "files": (3, "mkdir -p /tmp/m$n; cp -r /usr/share/settings /tmp/m$n/a; grep -r Type /tmp/m$n/a;"
                 " mv /tmp/m$n/a /tmp/m$n/b; rm -r /tmp/m$n"),
    "disk":  (2, "mkdir -p /home/user/m$n; cp -r /usr/share/settings /home/user/m$n/a; sync;"
                 " du /home/user/m$n; mv /home/user/m$n/a /home/user/m$n/b; rm -r /home/user/m$n"),
    "stick": (2, f"cp /bin/dash {STICK}/d$n; cat {STICK}/d$n; df; rm {STICK}/d$n"),
    "card":  (2, "wget -O /tmp/w$n {web}/sounds/win.wav; rm /tmp/w$n"),
    "sound": (2, "aplay /usr/share/sounds/click.wav"),
    "look":  (2, "ps --threads; ps --delay; pgrep tosh; lsshm; netctl; lsblk; meminfo; dmesg; uptime"),
    "trace": (1, "strace -f -o /tmp/st ls /bin; rm /tmp/st"),
    "pipes": (2, "cat /usr/share/hwdata/* | head -n 2000 | sort | uniq -c | tail -n 1"),
    "kill":  (2, "sleep 20 & p=$!; kill $p; wait $p"),
    "sets":  (1, "config set volume 20; config set volume 30"),
    "apps":  (2, "for a in notepad calculator hexview charmap files taskmgr; do"
                 " [ -e /bin/wm/apps/$a ] && p=/bin/wm/apps/$a || p=/bin/wm/system/$a;"
                 " $p & q=$!; sleep 2; kill $q; wait $q; done"),
}
SIDE = r"(read|write) (?:(\S+) \((0x[0-9a-f]+)\)|unknown) slot (-?\d+)( irq)?"
REPORT = re.compile(r"KCSAN: " + SIDE + r" \| " + SIDE + r" \| (\d+) bytes( CHANGED)?\n"
                    r"(?:[^\n]*KCSAN:   from (\S+) [^|]*\| from (\S+))?")
TURNS = re.compile(r"KCSAN: (\d+) accesses held, (\d+) of them while others ran, (\d+) lines of code")
SHARED = ("kernel/lib/string.c", "kernel/lib/heap_core.c")   # their caller is what matters


def summarise(logs, elf):
    """Prints every pair of source lines, once; returns the files named."""
    reports = []
    for path in logs:
        with open(path, errors="replace") as f:
            reports += [m.groups() for m in REPORT.finditer(f.read().replace("\r", ""))]
    pcs = sorted({pc for r in reports for pc in (r[2], r[7]) if pc})
    where = {}
    if pcs:
        # A RETURN address: the byte before it is in the line that was running.
        out = subprocess.run(["addr2line", "-f", "-e", elf] + [hex(int(p, 16) - 1) for p in pcs],
                             capture_output=True, text=True, check=True).stdout.splitlines()
        for i, pc in enumerate(pcs):
            line = out[2 * i + 1].split(" ")[0]
            where[pc] = (out[2 * i], line[line.find("/kernel/") + 1:] if "/kernel/" in line else line)
    pairs = collections.defaultdict(lambda: [0, False])
    for r in reports:
        a_rw, _, a_pc, _, _, b_rw, _, b_pc, _, irq, _, changed, a_from, b_from = r
        side = []
        for rw, pc, frm in ((a_rw, a_pc, a_from), (b_rw, b_pc, b_from)):
            fn, line = where.get(pc, ("?", "unknown (a device, or ring 3)"))
            if line.startswith(SHARED) and frm and not frm.startswith("?"):
                fn = f"{fn} from {frm.split('+')[0]}"
            side.append((rw, fn, line))
        p = pairs[(side[0], side[1], "irq" if irq else "")]
        p[0] += 1
        p[1] = p[1] or bool(changed)
    print(f"\nrace_hunt: {len(reports)} reports, {len(pairs)} pairs of lines  (* = the value changed under it)")
    for (a, b, irq), (n, changed) in sorted(pairs.items(), key=lambda kv: (kv[0][0][2], kv[0][1][2])):
        print(f"  {n:3}{'*' if changed else ' '} {a[0]:5} {a[2]} {a[1]}\n"
              f"       {b[0]:5} {b[2]} {b[1]}{'  (in an interrupt)' if irq else ''}")
    return {s[2].rsplit(":", 1)[0] for k in pairs for s in k[:2]}


def turns(logs):
    best = {}
    for path in logs:
        with open(path, errors="replace") as f:
            for m in TURNS.finditer(f.read()):
                best[path] = m.groups()
    for path, (held, away, lines) in best.items():
        print(f"race_hunt: {os.path.basename(path)}: {lines} lines of code had a turn, "
              f"{held} accesses held, {away} of them while others ran")


def call(cmd, log, timeout):
    with open(log, "a") as f:
        try:
            return subprocess.run(cmd, cwd=TREE, stdout=f, stderr=subprocess.STDOUT, timeout=timeout).returncode
        except subprocess.TimeoutExpired:
            f.write(f"\nrace_hunt: TIMED OUT after {timeout}s\n")
            return None


def copy_disk(name):
    dst = os.path.join(TREE, name)
    subprocess.run(["cp", "--reflink=auto", "--sparse=always", os.path.join(TREE, "disk.img"), dst], check=True)
    return dst


def ktest(args, logs, said):
    disk, log = copy_disk("race-ktest.img"), os.path.join(logs, "ktest.log")
    rc = call([sys.executable, "tools/tests/gate/ktest_run.py", "--disk", disk, "--port", str(4600 + args.instance),
               "--mem", "1024", "--timeout", "900", "-v", "--qemu-log", os.path.join(logs, "ktest-qemu.log")]
              + (["--kvm"] if args.kvm else []), log, 1000)
    os.unlink(disk)
    said.append(f"ktest: {'passed' if rc == 0 else 'exit %s' % rc}")


def storm(args, logs, n, names, said):
    """One guest: the tests in a shuffled order, twelve started every five seconds."""
    names = names[:]
    random.Random(args.seed + n).shuffle(names)
    script = os.path.join(logs, f"storm{n}.sh")
    with open(script, "w") as f:
        for i in range(0, len(names), BATCH):
            f.writelines(f"/tests/{t} > /dev/null 2>&1 &\n" for t in names[i:i + BATCH])
            f.write(f"sleep {BATCH_S}\n")
    disk, log = copy_disk(f"race-storm{n}.img"), os.path.join(logs, f"storm{n}-vm.log")
    vm = [sys.executable, "tools/lib/vm.py", "--instance", str(args.instance + n)]
    try:
        if call(vm + ["--disk", disk, "--mem", "2048", "--timeout", "120",
                      "--serial-log", os.path.join(logs, f"storm{n}.log")]
                + (["--kvm"] if args.kvm else []) + ["start"], log, 200) != 0:
            said.append(f"storm {n}: the guest did not start -- {log}")
            return
        call(vm + ["put", script, "/tmp/storm.sh"], log, 60)
        # DETACHED: a test that hangs its terminal up would end the script with it.
        call(vm + ["--timeout", "30", "exec", "spawn /bin/tosh /tmp/storm.sh"], log, 60)
        end = time.monotonic() + (len(names) / BATCH + 2) * BATCH_S
        while time.monotonic() < end:
            time.sleep(5)   # sleep-ok: the load is a stretch of time, nothing is waited for
        said.append(f"storm {n}: {len(names)} tests")
    finally:
        call(vm + ["stop"], log, 60)
        os.unlink(disk)


def mix_script(web):
    """The guest's shell script: every job in MIX, round and round until /tmp/stop."""
    out = ["rm -f /tmp/stop\n"]
    for name, (copies, job) in MIX.items():
        for n in range(copies):
            out.append(f"( n={name}{n}; i=0; while [ ! -e /tmp/stop ]; do\n{job.replace('{web}', web)}\n"
                       f"i=$((i+1)); echo $i > /tmp/rounds.{name}{n}; done ) > /dev/null 2>&1 &\n")
    return "".join(out + ["wait\n"])


def mix(args, logs, said):
    """One guest, every job in MIX at once."""
    class Quiet(http.server.SimpleHTTPRequestHandler):
        def log_message(self, *a):
            pass
    web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(
        Quiet, directory=os.path.join(TREE, "seed", "sync", "usr", "share")))
    threading.Thread(target=web.serve_forever, daemon=True).start()
    script, stick = os.path.join(logs, "mix.sh"), os.path.join(TREE, "race-stick.img")
    with open(script, "w") as f:
        f.write(mix_script(f"http://10.0.2.2:{web.server_address[1]}"))
    fat_stick(stick, "RACE", {})
    disk, log = copy_disk("race-mix.img"), os.path.join(logs, "mix-vm.log")
    vm = [sys.executable, "tools/lib/vm.py", "--instance", str(args.instance)]
    try:
        if call(vm + ["--disk", disk, "--mem", "2048", "--timeout", "120", "--audio", "hda", "--usb-stick", stick,
                      "--serial-log", os.path.join(logs, "mix.log")]
                + (["--kvm"] if args.kvm else []) + ["start"], log, 200) != 0:
            said.append(f"mix: the guest did not start -- {log}")
            return
        call(vm + ["put", script, "/tmp/mix.sh"], log, 60)
        call(vm + ["--timeout", "30", "exec", "spawn /bin/dash /tmp/mix.sh"], log, 60)
        time.sleep(MIX_S)   # sleep-ok: the load is a stretch of time, nothing is waited for
        r = subprocess.run(vm + ["--timeout", "60", "exec", "touch /tmp/stop",
                                 "dash -c 'grep . /tmp/rounds.*'"],
                           cwd=TREE, capture_output=True, text=True)
        with open(log, "a") as f:
            f.write(r.stdout + r.stderr)
        rounds = {k: sum(int(m) for m in re.findall(rf"rounds\.{k}\d:(\d+)", r.stdout)) for k in MIX}
        said.append("mix: rounds " + ", ".join(f"{k} {v}" for k, v in rounds.items()))
        idle = [k for k, v in rounds.items() if not v]
        if idle:
            said.append(f"mix: NEVER CAME ROUND: {', '.join(idle)} -- not part of the load ({log})")
    finally:
        call(vm + ["stop"], log, 60)
        web.shutdown()
        os.unlink(disk)
        os.unlink(stick)


def test_names():
    """The ring-3 tests usertest_run.py runs, from its own shard plan."""
    plan = os.path.join(TREE, "race-plan.json")
    subprocess.run([sys.executable, "tools/tests/gate/usertest_run.py", "--write-plan", "1", plan],
                   cwd=TREE, check=True, stdout=subprocess.DEVNULL)
    with open(plan) as f:
        return [t for shard in json.load(f)["shards"] for t in shard]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--only", choices=("ktest", "storm", "mix"), help="run only this part")
    ap.add_argument("--guests", type=int, default=3, help="storm guests side by side (default 3)")
    ap.add_argument("--seed", type=int, default=int(time.time()) % 100000, help="the storms' order (default: the clock)")
    ap.add_argument("--instance", type=int, default=40, help="the first VM slot (default 40)")
    ap.add_argument("--tcg", dest="kvm", action="store_false", help="without KVM: slower, and other timings")
    ap.add_argument("--log", action="append", help="no build and no guest: read this kernel log (repeatable)")
    ap.add_argument("--elf", help="with --log: the build/kernel.pass2.elf of the kernel that wrote it")
    args = ap.parse_args()
    if args.log:
        summarise(args.log, args.elf or os.path.join(TREE, "build", "kernel.pass2.elf"))
        turns(args.log)
        return 0
    if args.kvm and not os.access("/dev/kvm", os.R_OK | os.W_OK):
        print("race_hunt: no /dev/kvm here -- running under TCG")
        args.kvm = False

    logs = os.path.join(TREE, "race-logs")
    os.makedirs(logs, exist_ok=True)
    for old in os.listdir(logs):
        os.unlink(os.path.join(logs, old))
    sanitize_run.copy_tree(TREE)
    print(f"race_hunt: building with KCSAN=1 in {TREE} (two minutes the first time) ...", flush=True)
    if call(["make", f"-j{os.cpu_count() or 4}", "KCSAN=1", "iso"], os.path.join(logs, "build.log"), 1800) != 0:
        print(f"race_hunt: BUILD FAILED -- {os.path.join(logs, 'build.log')}")
        return 2

    said, work = [], []
    if args.only in (None, "ktest"):
        work.append(threading.Thread(target=ktest, args=(args, logs, said)))
    if args.only in (None, "mix"):
        work.append(threading.Thread(target=mix, args=(args, logs, said)))
    if args.only in (None, "storm"):
        names = test_names()
        work += [threading.Thread(target=storm, args=(args, logs, n + 1, names, said)) for n in range(args.guests)]
    print(f"race_hunt: running, --seed {args.seed} ...", flush=True)
    for t in work:
        t.start()
    for t in work:
        t.join()
    for line in sorted(said):
        print(f"race_hunt: {line}")
    kernel_logs = [os.path.join(logs, f) for f in sorted(os.listdir(logs)) if re.fullmatch(r"(ktest|mix|storm\d+)\.log", f)]
    files = summarise(kernel_logs, os.path.join(TREE, "build", "kernel.pass2.elf"))
    turns(kernel_logs)
    print(f"race_hunt: logs in {logs}")
    if args.only in (None, "ktest") and CONTROL not in files:
        print(f"race_hunt: POSITIVE CONTROL FAILED -- no report from {CONTROL}: nothing above means anything")
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
