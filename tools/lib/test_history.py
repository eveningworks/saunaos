#!/usr/bin/env python3
"""A local record of every test run: when did this check last fail, or pass?

    python3 tools/lib/test_history.py                      # the last 20 runs
    python3 tools/lib/test_history.py "sched_test.c:114"   # runs that failed it, by commit
    python3 tools/lib/test_history.py --tool ktest_run --last 50
    python3 tools/lib/test_history.py --show <id>          # that run's whole log

preflight.sh, ktest_run.py, gui_regress.py (one row per tool) and every
tool built on harness.Results append a line here as they finish:
commit, dirty or not, verdict, the checks that failed, timings, the
host's kernel and QEMU, and the run's whole log. A failure prints a
`history:` line saying how often that check failed lately and when the
tool last passed.

LOCAL ONLY, NEVER IN THE REPO: ~/.local/share/saunaos/test-history/
(`SAUNAOS_TEST_HISTORY=DIR` moves it, `=off` stops recording).
runs.jsonl is kept for good; logs/ is gzipped and pruned oldest first
past SAUNAOS_TEST_HISTORY_MAX_MB (default 1024).

A check is matched by its NAME, never its line number, which moves
between commits. Recording never fails a run: an error is one line on
stderr.
"""
import argparse
import contextlib
import fcntl
import gzip
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
REPO = toolpath.REPO
PARENT_ENV = "SAUNAOS_TEST_HISTORY_PARENT"
# Set by gui_regress.py in a tool's environment: it records that tool's
# row itself (it has the output), so harness.Results must not as well.
BY_PARENT_ENV = "SAUNAOS_TEST_HISTORY_BY_PARENT"


def history_dir():
    d = os.environ.get("SAUNAOS_TEST_HISTORY", "")
    if d == "off":
        return None
    return d or os.path.expanduser("~/.local/share/saunaos/test-history")


def enabled():
    return history_dir() is not None


def new_id(tool):
    safe = re.sub(r"[^A-Za-z0-9_.-]", "_", tool)[:40]
    # The random tail: gui_regress records many tools in one second from
    # one process, and an id must name one run.
    return f"{time.strftime('%Y%m%d-%H%M%S')}-{safe}-{os.getpid()}-{os.urandom(2).hex()}"


def _run(cmd, cwd=REPO):
    try:
        return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True,
                              timeout=20).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return ""


_HOST = None


def _host():
    global _HOST
    if _HOST is None:
        qemu = _run(["qemu-system-x86_64", "--version"]).splitlines()
        m = re.search(r"version (\S+)", qemu[0]) if qemu else None
        _HOST = {
            "kernel": os.uname().release,
            "qemu": m.group(1) if m else "",
            "cpus": os.cpu_count(),
        }
    h = dict(_HOST)
    try:
        h["load"] = [round(x, 2) for x in os.getloadavg()]
    except OSError:
        pass
    return h


def _tree():
    """The commit, and whether tracked files differ from it."""
    sha = _run(["git", "rev-parse", "--short=8", "HEAD"])
    diff = _run(["git", "diff", "HEAD"])
    return {
        "commit": sha,
        "dirty": bool(diff),
        "diff_hash": hashlib.sha256(diff.encode()).hexdigest()[:12] if diff else "",
        "branch": _run(["git", "rev-parse", "--abbrev-ref", "HEAD"]),
        "checkout": REPO,
        "fs": _run(["stat", "-f", "-c", "%T", REPO]),
    }


def check_name(failure):
    """What a failure is matched by: the text before a trailing
    " (file:line)" or "   detail"."""
    return re.split(r" \(|\s{3}", failure, maxsplit=1)[0].strip()


def load(d=None):
    d = d or history_dir()
    path = os.path.join(d, "runs.jsonl") if d else ""
    rows = []
    if not path or not os.path.exists(path):
        return rows
    with open(path) as f:
        for line in f:
            try:
                rows.append(json.loads(line))
            except ValueError:
                continue
    return rows


def _prune(logs, max_bytes):
    files = sorted(os.listdir(logs))           # ids sort by time
    sizes = {n: os.path.getsize(os.path.join(logs, n)) for n in files}
    total = sum(sizes.values())
    for n in files:
        if total <= max_bytes:
            break
        os.unlink(os.path.join(logs, n))
        total -= sizes[n]


BUNDLES_KEEP = 200     # failure_bundle.py's directories: a screenshot each, so by count


def _prune_bundles(bundles):
    if not os.path.isdir(bundles):
        return
    for n in sorted(os.listdir(bundles))[:-BUNDLES_KEEP]:     # names sort by time
        shutil.rmtree(os.path.join(bundles, n), ignore_errors=True)


def _hints(rows, row, out):
    """One line per failed check (at most three): how often it failed in
    this tool's recent runs, and the tool's last pass."""
    tool = row["tool"]
    earlier = [r for r in rows if r.get("tool") == tool and r["id"] != row["id"]]
    recent = earlier[-19:] + [row]
    last_pass = next((r for r in reversed(earlier) if r.get("verdict") == "PASS"), None)
    for f in row.get("failures", [])[:3]:
        name = check_name(f)
        hits = sum(1 for r in recent if any(check_name(x) == name for x in r.get("failures", [])))
        where = (f"last PASS of {tool}: {last_pass.get('commit', '?')}"
                 f"{'+' if last_pass.get('dirty') else ''} {last_pass['time'][:16]}"
                 if last_pass else f"no recorded PASS of {tool}")
        seen = "first time recorded" if hits == 1 else f"{hits} of the last {len(recent)} {tool} runs"
        print(f"history: {name[:70]}: {seen}; {where}", file=out)


def record(tool, verdict, *, rc=None, duration=None, failures=(), summary="",
           log_text=None, log_path=None, argv=None, target="", run_id=None,
           hints=True, timings=None, crashes=(), klog_path=None):
    """Append one run. Returns its id, or None when off or on error. `timings`: where its time went,
    {part: seconds} -- preflight's steps, ktest's suites -- for `--times` to compare runs by.
    `crashes`: the guest's crashes, symbolized when the run ended (guest_crashes.py), for `--crashes`;
    `klog_path`: the guest's kernel log, kept gzipped beside the run's log (`klog` in the row)."""
    d = history_dir()
    if d is None:
        return None
    try:
        os.makedirs(os.path.join(d, "logs"), exist_ok=True)
        run_id = run_id or new_id(tool)
        row = {
            "id": run_id,
            "time": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
            "tool": tool,
            "verdict": verdict,
            "rc": rc,
            "duration_s": round(duration, 1) if duration is not None else None,
            "failures": [str(f) for f in failures],
            "summary": summary,
            "argv": list(argv) if argv is not None else sys.argv[1:],
            "target": target,
            "parent": os.environ.get(PARENT_ENV, ""),
            **_tree(),
            "host": _host(),
            "log": "",
        }
        if crashes:
            row["crashes"] = [{k: c.get(k) for k in ("proc", "kind", "rip", "where", "expected")}
                              for c in crashes]
        if timings:
            row["timings"] = {k: round(v, 1) for k, v in timings.items()}
        if log_path and os.path.exists(log_path):
            with open(log_path, "rb") as f:
                log_text = f.read().decode("utf-8", errors="replace")
        # The failure bundle's directory, from the line failure_bundle.py prints.
        m = re.search(r"^failure bundle: (/\S+) \(", log_text or "", re.M)
        if m:
            row["bundle"] = m.group(1)
        if log_text:
            name = f"{run_id}.log.gz"
            with gzip.open(os.path.join(d, "logs", name), "wt") as f:
                f.write(log_text)
            row["log"] = name
        if klog_path and os.path.exists(klog_path):
            name = f"{run_id}.klog.gz"
            with open(klog_path, "rb") as src, gzip.open(os.path.join(d, "logs", name), "wb") as dst:
                shutil.copyfileobj(src, dst)
            row["klog"] = name
        path = os.path.join(d, "runs.jsonl")
        with open(path, "a") as f:
            fcntl.flock(f, fcntl.LOCK_EX)      # gui_regress records from threads and processes
            f.write(json.dumps(row) + "\n")
        max_mb = int(os.environ.get("SAUNAOS_TEST_HISTORY_MAX_MB", "1024"))
        _prune(os.path.join(d, "logs"), max_mb * 1024 * 1024)
        _prune_bundles(os.path.join(d, "bundles"))
        if hints and row["failures"]:
            _hints(load(d), row, sys.stderr)
        return run_id
    except Exception as e:                      # never fail the run being recorded
        print(f"test_history: could not record {tool}: {e}", file=sys.stderr)
        return None


class _Tee(io.TextIOBase):
    def __init__(self, real, sink):
        self.real, self.sink = real, sink

    def write(self, s):
        self.sink.append(s)
        return self.real.write(s)

    def flush(self):
        self.real.flush()

    def isatty(self):
        return self.real.isatty()

    def fileno(self):
        return self.real.fileno()


@contextlib.contextmanager
def capture():
    """Everything printed inside, also kept: `with capture() as out:`,
    then "".join(out)."""
    sink = []
    old = sys.stdout, sys.stderr
    sys.stdout, sys.stderr = _Tee(old[0], sink), _Tee(old[1], sink)
    try:
        yield sink
    finally:
        sys.stdout, sys.stderr = old


# --- reading ------------------------------------------------------------

def _label(r):
    return f"{r.get('commit') or '?'}{'+' if r.get('dirty') else ''}"


def _line(r):
    fails = r.get("failures", [])
    first = (check_name(fails[0])[:60] + (f" (+{len(fails) - 1} more)" if len(fails) > 1 else "")) if fails else ""
    dur = f"{r['duration_s']:.0f}s" if r.get("duration_s") is not None else "-"
    return (f"{r['time'][:16].replace('T', ' ')}  {r['tool'][:18]:<18} {r['verdict']:<5} "
            f"{_label(r):<10} {dur:>6}  {first}")


def show_matches(rows, pattern):
    pat = pattern.lower()
    hit = [r for r in rows if any(pat in f.lower() for f in r.get("failures", []))
           or pat in r.get("summary", "").lower()]
    if not hit:
        print(f"test_history: no recorded run failed anything matching {pattern!r}")
        return 1
    for tool in sorted({r["tool"] for r in hit}):
        runs = [r for r in rows if r["tool"] == tool]
        mine = [r for r in hit if r["tool"] == tool]
        first, last = mine[0], mine[-1]
        since = runs[runs.index(first):]
        print(f"{tool}: failed it {len(mine)} times, first {first['time'][:16]} at {_label(first)}, "
              f"last {last['time'][:16]} at {_label(last)}; {len(mine)} of {len(since)} runs since the first")
        before = [r for r in runs[:runs.index(first)] if r.get("verdict") == "PASS"]
        if before:
            print(f"  last PASS before it first appeared: {before[-1]['time'][:16]} at {_label(before[-1])}")
        after = [r for r in runs if r["time"] > last["time"] and r.get("verdict") == "PASS"]
        if after:
            print(f"  passed since the last failure: {len(after)} run(s), latest at {_label(after[-1])}")
        by_commit = {}
        for r in since:
            c = by_commit.setdefault(_label(r), [0, 0])
            c[1] += 1
            c[0] += r in mine
        print("  by commit (failed/runs): " + ", ".join(f"{k} {v[0]}/{v[1]}" for k, v in by_commit.items()))
        hosts = sorted({(r["host"].get("kernel", ""), r["host"].get("qemu", "")) for r in since})
        print("  hosts: " + "; ".join(f"kernel {k}, QEMU {q}" for k, q in hosts))
    print()
    for r in hit[-20:]:
        print(_line(r) + f"   [{r['id']}]")
        if r.get("bundle"):
            print(f"      bundle: {r['bundle']}" + ("" if os.path.isdir(r["bundle"]) else " (gone)"))
    return 0


def flaky(rows, days, min_runs=2, clean=False):
    """Every check that failed at least once in the last `days` days, with
    its rate over THAT TOOL's runs in the window -- a flake measured, not
    remembered. A run that never got as far as the check still counts as
    a run, so a rate is a floor, and a check that fails every time is
    listed too: it is broken, not flaky, and the rate says which."""
    import time as _t
    cutoff = _t.time() - days * 86400
    def when(r):
        try:
            return _t.mktime(_t.strptime(r.get("time", "")[:19], "%Y-%m-%dT%H:%M:%S"))
        except ValueError:
            return 0
    window = [r for r in rows if when(r) >= cutoff and r.get("verdict") in ("PASS", "FAIL")
              and r.get("tool") != "gui_regress" and not (clean and r.get("dirty"))]
    runs, fails, last, commits = {}, {}, {}, {}
    for r in window:
        runs[r["tool"]] = runs.get(r["tool"], 0) + 1
        for f in set(check_name(x) for x in r.get("failures") or []):
            k = (r["tool"], f)
            fails[k] = fails.get(k, 0) + 1
            last[k] = r.get("time", "")[:16]
            commits.setdefault(k, set()).add(r.get("commit", "?"))
    out = sorted(((fails[k] / runs[k[0]], k) for k in fails if runs[k[0]] >= min_runs), reverse=True)
    if not out:
        print(f"test_history: no check failed in the last {days} day(s)")
        return 0
    print(f"checks that failed in the last {days} day(s), by rate over their tool's runs:")
    for rate, (tool, check) in out:
        n = fails[(tool, check)]
        print(f"  {100 * rate:5.1f}%  {n:3d}/{runs[tool]:<3d} {tool:<24} {check[:70]}"
              f"   last {last[(tool, check)]}, {len(commits[(tool, check)])} commit(s)")
    return 0


def show_log(d, rows, run_id):
    r = next((r for r in rows if r["id"] == run_id or r["id"].startswith(run_id)), None)
    if not r:
        print(f"test_history: no run {run_id!r}")
        return 1
    print(json.dumps({k: v for k, v in r.items() if k != "log"}, indent=1))
    path = os.path.join(d, "logs", r["log"]) if r.get("log") else ""
    if not path or not os.path.exists(path):
        print("(no log kept" + (", pruned" if r.get("log") else "") + ")")
        return 0
    with gzip.open(path, "rt") as f:
        sys.stdout.write(f.read())
    return 0


def crash_report(rows, proc=None, expected=False):
    """`--crashes`: each guest crash signature, newest last -- how often,
    in which tools, first and last seen, and the commits it spans. A
    signature is the process, the fault and the FUNCTION, so it matches
    across builds where the address does not."""
    seen = {}
    for r in rows:
        for c in r.get("crashes") or ():
            if proc and c.get("proc") != proc:
                continue
            if c.get("expected") and not expected:
                continue
            where = c.get("where") or c.get("rip")
            sig = f"{c.get('proc')}: {c.get('kind')}" + ("" if where == "no RIP in the log" else f" in {where}")
            e = seen.setdefault(sig, {"n": 0, "tools": {}, "first": r, "last": r})
            e["n"] += 1
            e["tools"][r["tool"]] = e["tools"].get(r["tool"], 0) + 1
            e["last"] = r
    if not seen:
        print("test_history: no guest crash recorded"
              + (f" for {proc}" if proc else "") + ("" if expected else " (--all-crashes adds the ones caused on purpose)"))
        return 1
    for sig, e in sorted(seen.items(), key=lambda kv: kv[1]["last"]["time"]):
        tools = ", ".join(f"{t} x{n}" for t, n in sorted(e["tools"].items()))
        print(f"{e['n']:4}x  {sig}\n       in {tools}; first {e['first']['time'][:16]} "
              f"({e['first'].get('commit', '?')}), last {e['last']['time'][:16]} "
              f"({e['last'].get('commit', '?')})"
              + (f"; its kernel log: logs/{e['last']['klog']}" if e["last"].get("klog") else ""))
    return 0


def selftest():
    with tempfile.TemporaryDirectory() as d:
        os.environ["SAUNAOS_TEST_HISTORY"] = d
        ok = []
        a = record("t", "PASS", rc=0, duration=1, log_text="one", hints=False)
        b = record("t", "FAIL", rc=1, failures=["a check (x.c:1)"], log_text="two", hints=False)
        rows = load(d)
        ok.append(len(rows) == 2 and rows[1]["failures"] == ["a check (x.c:1)"])
        ok.append(check_name("a check (x.c:9)") == check_name("a check   detail") == "a check")
        err = io.StringIO()
        _hints(rows, rows[1], err)
        ok.append("first time recorded" in err.getvalue() and "last PASS of t" in err.getvalue())
        with gzip.open(os.path.join(d, "logs", f"{b}.log.gz"), "rt") as f:
            ok.append(f.read() == "two")
        _prune(os.path.join(d, "logs"), 1)
        ok.append(not os.listdir(os.path.join(d, "logs")))
        with contextlib.redirect_stdout(io.StringIO()):
            ok.append(show_matches(load(d), "x.c:1") == 0 and show_matches(load(d), "nothing") == 1)
        ok.append(a is not None)
        # --crashes: an expected crash is left out unless asked for, and one signature counts twice.
        bad = {"proc": "toywm", "kind": "GPF", "rip": "0x1", "where": "f (x.c:1)", "expected": False}
        record("g", "PASS", rc=0, hints=False, crashes=[bad])
        record("g", "PASS", rc=0, hints=False, crashes=[bad, dict(bad, proc="crashtest", expected=True)])
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            ok.append(crash_report(load(d)) == 0)
        ok.append("2x  toywm: GPF in f (x.c:1)" in out.getvalue() and "crashtest" not in out.getvalue())
        with contextlib.redirect_stdout(io.StringIO()):
            ok.append(crash_report(load(d), proc="nobody") == 1)
        # --times: a part that grew past the median comes first, marked; one that did not, unmarked.
        for t in ({"a": 10, "b": 5}, {"a": 10, "b": 5}, {"a": 10.5, "b": 9}):
            record("p", "PASS", rc=0, duration=20, timings=t, hints=False)
        got = times(load(d), "p")
        ok.append(len(got) >= 3 and got[1].split()[0] == "SLOWER" and got[1].endswith(" b")
                  and "SLOWER" not in got[2])
    print(f"test_history: selftest {'ok' if all(ok) else 'FAILED'} ({sum(ok)}/{len(ok)})")
    return 0 if all(ok) else 1


def times(rows, tool, last=10, grew=1.2, floor=2.0, show=15):
    """The latest run of `tool` that has timings, part by part against the median of up to `last`
    earlier ones: lines, the parts that GREW (by `grew` times and `floor` seconds at least) first."""
    have = [r for r in rows if r["tool"] == tool and r.get("timings")]
    if not have:
        return [f"times: no {tool} run with timings recorded yet"]
    # Like with like: passing runs given the same arguments (a --kvm or --suite run is another
    # baseline), the last `last` of them before this one.
    now = have[-1]
    before = [r for r in have[:-1] if r.get("argv") == now.get("argv") and r.get("verdict") == "PASS"][-last:]
    out = [f"times: {tool} {now['time'][:16]} at {now.get('commit', '?')}"
           f"{'+' if now.get('dirty') else ''} against the median of {len(before)} earlier run(s)"]
    if not before:
        return out + [f"  {v:7.1f}s  {k}" for k, v in sorted(now["timings"].items(), key=lambda kv: -kv[1])]
    rowsout = []
    for k, v in now["timings"].items():
        past = sorted(r["timings"][k] for r in before if k in r["timings"])
        med = past[len(past) // 2] if past else None
        # A part the earlier runs lack was under their recording floor (ktest keeps a test of a second
        # or more) or new: worth a mark once it is `floor` seconds.
        slow = v >= med * grew and v - med >= floor if med is not None else v >= floor
        rowsout.append((slow, v - (med or 0), k, v, med))
    # What grew, then the largest parts -- not every part a suite of a thousand tests has.
    slower = sorted((r for r in rowsout if r[0]), key=lambda t: -t[1])
    rest = sorted((r for r in rowsout if not r[0]), key=lambda t: -t[3])[:max(0, show - len(slower))]
    for slow, _, k, v, med in slower + rest:
        was = f"{med:7.1f}s" if med is not None else "  none "
        out.append(f"  {'SLOWER' if slow else '      '} {v:7.1f}s  was {was}  {k}")
    total = [r["duration_s"] for r in before if r.get("duration_s")]
    if total and now.get("duration_s"):
        out.append(f"  total {now['duration_s']:.0f}s, median {sorted(total)[len(total) // 2]:.0f}s")
    return out


def main():
    if len(sys.argv) > 1 and sys.argv[1] == "record":
        ap = argparse.ArgumentParser(prog="test_history.py record",
                                     description="Append one run (for shell callers).")
        ap.add_argument("--tool", required=True)
        ap.add_argument("--rc", type=int, required=True, help="0 is PASS, 77 SKIP, anything else FAIL")
        ap.add_argument("--id")
        ap.add_argument("--duration", type=float)
        ap.add_argument("--failure", action="append", default=[])
        ap.add_argument("--summary", default="")
        ap.add_argument("--log", help="a file holding the run's output")
        ap.add_argument("--argv", default="", help="the run's own arguments")
        ap.add_argument("--timing", action="append", default=[], metavar="SECONDS=PART",
                        help="where the run's time went, one part each")
        a = ap.parse_args(sys.argv[2:])
        verdict = "PASS" if a.rc == 0 else "SKIP" if a.rc == 77 else "FAIL"
        record(a.tool, verdict, rc=a.rc, duration=a.duration, failures=a.failure,
               summary=a.summary, log_path=a.log, argv=a.argv.split(), run_id=a.id,
               timings={p.split("=", 1)[1]: float(p.split("=", 1)[0]) for p in a.timing})
        return 0
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0],
                                 epilog="`record --help` for the shell form of recording.")
    ap.add_argument("pattern", nargs="?", help="a failed check's text, or part of it")
    ap.add_argument("--tool", help="only this tool's runs")
    ap.add_argument("--last", type=int, metavar="N",
                    help="how many runs to list (default 20), or with --times to compare against (default 10)")
    ap.add_argument("--show", metavar="ID", help="print one run's record and log")
    ap.add_argument("--json", action="store_true", help="the matching records, one JSON object a line")
    ap.add_argument("--times", metavar="TOOL",
                    help="the last run of TOOL, part by part, against the median of the --last N before it "
                         "(default 10): what grew comes first, marked SLOWER")
    ap.add_argument("--selftest", action="store_true", help="check this module against a scratch store")
    ap.add_argument("--flaky", type=float, nargs="?", const=7, metavar="DAYS",
                    help="every check that failed in the last DAYS days (default 7), by its rate")
    ap.add_argument("--crashes", nargs="?", const="", metavar="PROC",
                    help="every guest crash signature seen (gui_regress records them), "
                         "or only PROC's")
    ap.add_argument("--all-crashes", action="store_true",
                    help="with --crashes: also the crashes a tool causes on purpose (RUNNER `crashes`)")
    ap.add_argument("--clean", action="store_true",
                    help="with --flaky: only runs of a committed tree -- not a test being written "
                         "or a positive control's break")
    a = ap.parse_args()
    if a.selftest:
        return selftest()
    d = history_dir()
    if d is None:
        print("test_history: off (SAUNAOS_TEST_HISTORY=off)")
        return 1
    rows = load(d)
    if a.times:
        print("\n".join(times(rows, a.times, last=a.last or 10)))
        return 0
    if a.tool:
        rows = [r for r in rows if r["tool"] == a.tool]
    if a.crashes is not None:
        return crash_report(rows, proc=a.crashes or None, expected=a.all_crashes)
    if a.show:
        return show_log(d, rows, a.show)
    if a.json:
        for r in rows[-(a.last or 20):]:
            print(json.dumps(r))
        return 0
    if a.flaky is not None:
        return flaky(rows, a.flaky, clean=a.clean)
    if a.pattern:
        return show_matches(rows, a.pattern)
    if not rows:
        print(f"test_history: nothing recorded yet in {d}")
        return 0
    for r in rows[-(a.last or 20):]:
        print(_line(r))
    return 0


if __name__ == "__main__":
    sys.exit(main())
