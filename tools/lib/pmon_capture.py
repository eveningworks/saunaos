"""Capture what processes ask the system, from a running guest: `/bin/pmon
--summary` run through the debug console, its table read back.

The monitor ring (docs/design/procmon-design.md) counts every file,
process, settings, network and IPC call; this turns a stretch of it into
rows a test can hold to a BUDGET ("opening Notepad makes at most N file
calls") or a person can read (tools/dev/pmon_watch.py). Procmon's Count
Occurrences, strace -c, sysdig's topfiles -- one row per process and
operation (and path, with by_path).

    with PmonCapture(dbg, process="notepad", classes="file") as cap:
        dbg.spawn("/bin/wm/apps/notepad", "Untitled - Notepad")
    rows = cap.rows                      # dicts, most calls first
    total(rows, op="Stat")

THE CAPTURE IS ARMED BEFORE THE BLOCK RUNS: __enter__ waits for pmon's
header line in its output file, which it writes only once the kernel has
the ring -- a block that starts sooner would go uncounted, and a budget
check would pass on nothing. A ring that DROPPED events undercounts, so
`dropped` is part of the answer and assert_budget() refuses it.
"""

import re

from harness import poll

OUT = "/tmp/pmon_capture.tsv"
FIELDS = ("count", "failed", "total_us", "max_us", "process", "pid", "class", "op", "path")


class PmonError(RuntimeError):
    pass


def _unescape(field):
    """pmon's --tsv escapes a tab, a newline and a backslash in a field."""
    return re.sub(r"\\([tn\\])", lambda m: {"t": "\t", "n": "\n", "\\": "\\"}[m.group(1)], field)


def parse(text):
    """pmon's --tsv output -> (header dict, rows). A row is a dict of FIELDS."""
    header, rows = {}, []
    for line in (text or "").splitlines():
        cols = line.rstrip("\r").split("\t")
        if cols[0] == "pmon" and len(cols) >= 4:
            header = {"events": int(cols[1]), "dropped": int(cols[2]), "seconds": float(cols[3])}
        elif cols[0] == "row" and len(cols) >= 1 + len(FIELDS):
            r = dict(zip(FIELDS, (_unescape(c) for c in cols[1:1 + len(FIELDS)])))
            for k in ("count", "failed", "total_us", "max_us", "pid"):
                r[k] = int(r[k])
            rows.append(r)
    return header, rows


# The harness's own work in the guest while a capture runs: the debug
# console's `tsh` (a dash) polling for the armed line, its `cat`, the `kill`.
HARNESS = ("sh", "dash", "cat", "kill", "rm")


def total(rows, process=None, op=None, cls=None, path_prefix=None, failed=False, exclude=()):
    """The calls (or failures) among `rows` that match every filter given;
    `exclude` names processes left out (HARNESS for an idle count)."""
    n = 0
    for r in rows:
        if process and r["process"] != process:
            continue
        if r["process"] in exclude:
            continue
        if op and r["op"] != op:
            continue
        if cls and r["class"].lower() != cls.lower():
            continue
        if path_prefix and not r["path"].startswith(path_prefix):
            continue
        n += r["failed"] if failed else r["count"]
    return n


def table(rows, top=20):
    """The rows as a person reads them, most calls first."""
    out = ["%7s %6s %10s %9s  %-18s %-9s %-14s %s" % ("calls", "failed", "total ms", "max ms",
                                                    "process(pid)", "class", "operation", "path")]
    for r in rows[:top]:
        out.append("%7d %6d %10.2f %9.2f  %-18s %-9s %-14s %s" % (
            r["count"], r["failed"], r["total_us"] / 1000.0, r["max_us"] / 1000.0,
            "%s(%d)" % (r["process"], r["pid"]), r["class"], r["op"], r["path"]))
    if len(rows) > top:
        out.append("... %d more rows" % (len(rows) - top))
    return "\n".join(out)


class PmonCapture:
    """pmon --summary over the block. `process`: a name or pid to keep;
    `classes`: pmon's -c list; `by_path`: a row per path as well;
    `limit_s`: pmon's own -t, so a test that dies mid-block leaves no
    monitor running for the next one."""

    def __init__(self, dbg, process=None, classes=None, by_path=False, failed=False,
                 limit_s=120, out=OUT):
        self.dbg, self.out, self.limit_s = dbg, out, limit_s
        args = ["/bin/pmon", "--summary", "--tsv", "-o", out, "-t", str(limit_s)]
        if process:
            args += ["-p", str(process)]
        if classes:
            args += ["-c", classes]
        if by_path:
            args.append("--by-path")
        if failed:
            args.append("-f")
        self.command = " ".join(args)
        self.pid = None
        self.header, self.rows = {}, []

    def _text(self):
        return self.dbg.tsh(f"cat {self.out} 2>/dev/null") or ""

    def __enter__(self):
        self.dbg.tsh(f"rm -f {self.out}")
        reply = self.dbg.send(f"sh spawn {self.command}") or ""
        m = re.search(r"started as pid (\d+)", reply)
        if not m:
            raise PmonError(f"pmon did not start: {reply.strip()!r}")
        self.pid = int(m.group(1))
        if not poll(lambda: "#pmon armed" in self._text(), 10):
            # Ended, or it would arm late and hold the only monitor for limit_s.
            self.dbg.send(f"sh kill -9 {self.pid}")
            raise PmonError("pmon never armed its ring (another monitor running? not root?): "
                            + self._text().strip()[:200])
        return self

    def __exit__(self, exc_type, exc, tb):
        self.dbg.send(f"sh kill -15 {self.pid}")
        done = poll(lambda: re.search(r"^pmon\t", self._text(), re.M), 15)
        self.header, self.rows = parse(self._text())
        if not done and exc_type is None:
            raise PmonError("pmon did not write its summary after SIGTERM")
        return False

    @property
    def dropped(self):
        return self.header.get("dropped", 0)


def assert_budget(check, cap, label, budget, **filters):
    """check(ok, message) that the calls matching `filters` stay within
    `budget` -- and that nothing was dropped, which would undercount."""
    n = total(cap.rows, **filters)
    check(cap.dropped == 0, f"{label}: the ring dropped nothing ({cap.dropped})")
    check(n <= budget, f"{label}: {n} call(s), budget {budget}")
    return n
