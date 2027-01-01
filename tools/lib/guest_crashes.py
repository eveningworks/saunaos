#!/usr/bin/env python3
"""The crashes in a guest's kernel log, named by function rather than address.

    python3 tools/lib/guest_crashes.py run.klog            # each crash, symbolized
    python3 tools/lib/guest_crashes.py --selftest

A `RING-3 CRASH: <kind>` (or a kernel `PANIC: <kind>`) line is followed by
its `RIP=` line, and a process's by `crash: report written to
/var/crash/<proc>-<pid>.crash`. The RIP alone is useless a build later --
it moves with every edit -- so it is turned into `function (file:line)`
NOW, against this checkout's build of that program, the way Windows Error
Reporting buckets by module and offset rather than by raw address.

A `kmutex: ... taken from atomic context` line is listed with them: nothing
crashed, but it is a hang waiting for its moment (kmutex.c), and a passing
tool says nothing of it.

A RIP outside the program's own ELF (a shared library's code: toywm links
dynamically) cannot be placed without the guest's memory map, and says so
rather than guessing.

gui_regress.py records each tool's crashes on its history row and names
them in its summary; `test_history.py --crashes` lists them across runs.
"""
import os
import re
import subprocess
import sys

import toolpath

REPO = toolpath.REPO
BUILD = os.path.join(REPO, "build")

_HEAD = re.compile(r"^(RING-3 CRASH|PANIC): (.+?)\s*$")
_RIP = re.compile(r"RIP=(0x[0-9a-fA-F]+)")
_REPORT = re.compile(r"crash: report written to /var/crash/(.+)-(\d+)\.crash")
_NO_REPORT = re.compile(r"crash: no report -- pid (\d+)")
# A death by signal or by the sandbox writes a report with no RING-3 CRASH line.
_SIGNAL = re.compile(r"signal: pid (\d+) terminated by (SIG\w+)")
_SANDBOX = re.compile(r"sandbox: pid (\d+) \(.*\) called (\S+) without .* -- killed")
# No crash, but as little seen in a tool that passes: it hangs the day the holder sleeps.
_ATOMIC = re.compile(r"kmutex: \S+ taken from atomic context .* at 0x([0-9a-fA-F]+)")
_SLIDE = re.compile(r"kernel relocated \+0x([0-9a-fA-F]+)")
_ELVES = None


def parse(text):
    """[{kind, rip, proc, pid}] in log order; proc "kernel" for a panic,
    "?" when no line names the process (no report was written, and the
    fault's own dump does not say whose it was)."""
    lines = text.splitlines()
    out, used = [], set()
    for i, ln in enumerate(lines):
        m = _HEAD.match(ln.strip())
        if not m or "lockup=warn" in ln:   # lockup=warn reports and carries on: no crash
            continue
        c = {"at": i, "kind": m.group(2), "rip": "", "pid": 0,
             "proc": "kernel" if m.group(1) == "PANIC" else "?"}
        for k in range(i + 1, min(i + 40, len(lines))):   # SMP lines can interleave the dump
            nxt = lines[k]
            if _HEAD.match(nxt.strip()):
                break
            r = _RIP.search(nxt)
            if r and not c["rip"]:
                c["rip"] = r.group(1).lower()
            r = _REPORT.search(nxt)
            if r and c["proc"] == "?":
                c["proc"], c["pid"] = r.group(1), int(r.group(2))
                used.add(k)
                break
            r = _NO_REPORT.search(nxt)
            if r and c["proc"] == "?":
                c["pid"] = int(r.group(1))
                break
        out.append(c)
    # A report no fault line claimed: a signal's death or the sandbox's kill.
    for k, ln in enumerate(lines):
        r = _REPORT.search(ln)
        if not r or k in used:
            continue
        pid, kind = int(r.group(2)), "a report with no fault line"
        for back in lines[max(0, k - 20):k]:
            m = _SIGNAL.search(back)
            if m and int(m.group(1)) == pid:
                kind = f"terminated by {m.group(2)}"
            m = _SANDBOX.search(back)
            if m and int(m.group(1)) == pid:
                kind = f"killed by the sandbox ({m.group(2)})"
        out.append({"at": k, "kind": kind, "rip": "", "pid": pid, "proc": r.group(1)})
    slide = 0
    for k, ln in enumerate(lines):
        m = _SLIDE.search(ln)
        if m:
            slide = int(m.group(1), 16)
        m = _ATOMIC.search(ln)
        if m:   # the return address: one back is the call
            out.append({"at": k, "kind": "a sleeping lock taken in atomic context", "pid": 0, "proc": "kernel",
                        "rip": hex(int(m.group(1), 16) - slide - 1)})
    out.sort(key=lambda c: c["at"])
    for c in out:
        del c["at"]
    return out


def _elves():
    """{program name: [ELF paths]} for every program the build made -- a
    LIST, since two programs can share a name (two `video.elf`s)."""
    global _ELVES
    if _ELVES is None:
        _ELVES = {}
        for root, _dirs, files in os.walk(BUILD):
            for f in files:
                if f.endswith(".elf"):
                    _ELVES.setdefault(f[:-4], []).append(os.path.join(root, f))
        kernel = os.path.join(BUILD, "kernel.bin")
        if os.path.exists(kernel):
            _ELVES["kernel"] = [kernel]
    return _ELVES


def _inside(elf, addr):
    """Is `addr` in one of the ELF's PT_LOAD ranges?"""
    try:
        out = subprocess.run(["readelf", "-lW", elf], capture_output=True, text=True).stdout
    except OSError:
        return False
    for ln in out.splitlines():
        f = ln.split()
        if f[:1] == ["LOAD"] and len(f) >= 6:
            start, size = int(f[2], 16), int(f[5], 16)
            if start <= addr < start + size:
                return True
    return False


def symbolize(c):
    """`c` with `where`: "function (file:line)", or why it has none."""
    elves = _elves().get(c["proc"], [])
    hit = [e for e in elves if c["rip"] and _inside(e, int(c["rip"], 16))]
    if c["proc"] == "?":
        where = "an unnamed process (no report line)"
    elif not c["rip"]:
        where = "no RIP in the log"
    elif not elves:
        where = f"no {c['proc']} ELF in build/"
    elif not hit:
        where = f"outside {c['proc']}.elf (a shared library?)"
    elif len(hit) > 1:
        where = f"{c['rip']}, ambiguous: {len(hit)} programs named {c['proc']}"
    else:
        elf = hit[0]
        try:
            got = subprocess.run(["addr2line", "-fip", "-e", elf, c["rip"]],
                                 capture_output=True, text=True).stdout.splitlines()
        except OSError:
            got = []
        first = got[0] if got else ""
        m = re.match(r"(\S+) at (.+):(\d+)", first)
        if m:
            where = f"{m.group(1)} ({_in_tree(m.group(2))}:{m.group(3)})"
        else:
            where = first or "addr2line found nothing"
    return dict(c, where=where)


def _in_tree(path):
    """A source path from the root of the checkout it was BUILT in, which for a run in a copy
    (snapshot.py) is not this one: the signature is the same either way."""
    m = re.search(r"/((?:kernel|userland)/.*)", path)
    return m.group(1) if m else os.path.relpath(path, REPO)


def signature(c):
    """One line that stays the same across builds for the same fault."""
    where = c.get("where") or c["rip"]
    return f"{c['proc']}: {c['kind']}" + ("" if where == "no RIP in the log" else f" in {where}")


def from_log(path, expected=()):
    """The crashes in the klog at `path`, symbolized, each marked expected
    when its process is one the tool crashes on purpose (RUNNER `crashes`)."""
    try:
        with open(path, errors="replace") as f:
            text = f.read()
    except OSError:
        return []
    return [dict(symbolize(c), expected=c["proc"] in expected) for c in parse(text)]


def _selftest():
    log = "\n".join([
        "init: toywm is ready after 51 ms",
        "RING-3 CRASH: General protection fault",
        "  RIP=0x800005BF93  CS=0x23 (ring 3)  error_code=0x0",
        "crash: report written to /var/crash/toywm-24.crash (8825 bytes)",
        "noise",
        "RING-3 CRASH: Page fault",
        "  RIP=0x80000042ce  CS=0x23 (ring 3)  error_code=0x6",
        "RING-3 CRASH: Page fault",
        "PANIC: Double fault",
        "  RIP=0xffffffff80001000",
    ])
    log += "\n" + "\n".join([
        "PANIC: lockup (lockup=warn reports and carries on)",
        "signal: pid 70 terminated by SIGABRT",
        "crash: report written to /var/crash/notepad-70.crash (900 bytes)",
        "sandbox: pid 71 (thumb) called open without the 'rpath' promise -- killed",
        "crash: report written to /var/crash/thumb-71.crash (900 bytes)",
        "SaunaOS: kernel relocated +0x3a400000, running at 0x3a500000 (1 of 1005 candidate bases)",
        "kmutex: 0x3a8dbb60 taken from atomic context (preempt 1, pid 26) at 0x3a5328fd -- it would spin forever",
    ])
    got = parse(log)
    assert [c["proc"] for c in got] == ["toywm", "?", "?", "kernel", "notepad", "thumb", "kernel"], got
    assert got[6]["rip"] == "0x1328fc" and "atomic" in got[6]["kind"], got[6]
    assert got[4]["kind"] == "terminated by SIGABRT" and got[5]["kind"].startswith("killed by the sandbox"), got
    assert got[0]["rip"] == "0x800005bf93" and got[0]["pid"] == 24, got[0]
    assert got[2]["rip"] == "", "a crash's RIP must not be taken from the NEXT crash's dump"
    assert symbolize({"proc": "no-such-prog", "kind": "x", "rip": "0x1"})["where"].startswith("no no-such-prog ELF")
    assert signature({"proc": "a", "kind": "b", "rip": "0x1", "where": "f (x.c:1)"}) == "a: b in f (x.c:1)"
    print("guest_crashes: selftest ok")


def main(argv):
    if argv[1:2] == ["--selftest"]:
        _selftest()
        return 0
    if len(argv) != 2:
        print(__doc__.strip().splitlines()[2], file=sys.stderr)
        return 2
    for c in from_log(argv[1]):
        print(f"{signature(c)}   [rip {c['rip'] or '?'}, pid {c['pid']}]")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
