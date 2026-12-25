#!/usr/bin/env python3
"""Hold every city in /etc/timezones to tzdata, on the HOST.

A city's clock is its row in data/etc/timezones (minutes east, and a summer time rule's name) worked
out by userland/libs/libc/tz_rules.c. Built with the host's gcc and compared with Python's zoneinfo,
which reads this machine's tzdata: each city's offset at the start of the window and every change after
it, to the quarter hour, for nine years ahead; then a wall clock's reading back to UTC (mktime()) every
quarter hour around each change, the hour shown twice both ways.

RED WITH NOTHING CHANGED HERE means tzdata was updated and a government changed its rule: correct the
city's row, or add a rule. A tzdata older than the one the rows were checked against is a SKIP.

  python3 tools/hostchecks/tz_hostcheck.py
  python3 tools/hostchecks/tz_hostcheck.py --positive-control
"""

RUNNER = {"name": "tz_host", "covers": "/etc/timezones and libc's summer time rules against tzdata",
          "parallel": True, "gate": True}

import argparse
import datetime
import os
import re
import subprocess
import sys
import tempfile
import zoneinfo

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402

EXIT_SKIP = 77
TZDATA_AT_LEAST = "2026f"       # what the rows were last checked against
UTC = datetime.timezone.utc
START = int(datetime.datetime(2026, 12, 1, tzinfo=UTC).timestamp())
END = int(datetime.datetime(2036, 1, 1, tzinfo=UTC).timestamp())
QUARTER = 900

# A city tzdata files under another name; the rest are found by their own.
ZONES = {
    "azores": "Atlantic/Azores", "bakerisland": "Etc/GMT+12", "beijing": "Asia/Shanghai",
    "delhi": "Asia/Kolkata", "hanoi": "Asia/Bangkok", "newfoundland": "America/St_Johns", "utc": "UTC",
}

DRIVER = r"""
#include "tz_rules.h"
#include <stdio.h>
#include <stdlib.h>

// "c rule std from to": the offset at `from`, then each change up to `to`.
// "w rule std wall isdst": the UTC moment.
int main(void) {
    char op, rule[32];
    int std;
    long long a, b;
    while (scanf(" %c %31s %d %lld %lld", &op, rule, &std, &a, &b) == 5) {
        int r = tz_rule_named(rule);
        if (op == 'w') { printf("%lld\n", (long long)tz_rule_from_wall(r, std, a, (int)b)); continue; }
        int was = 1 << 30;
        for (long long t = a; t < b; t += 900) {
            int now = tz_rule_offset(r, std, t);
            if (now != was) printf("%lld:%d ", t, now);
            was = now;
        }
        printf("\n");
    }
    return 0;
}
"""

# Summer south of the equator read as the north's: between the two dates.
CONTROL = ("on < off ? t >= on && t < off : t >= on || t < off", "t >= on && t < off")


def tzdata_version():
    for d in zoneinfo.TZPATH:
        try:
            with open(os.path.join(d, "tzdata.zi"), encoding="ascii") as f:
                m = re.match(r"# version (\d{4}[a-z]+)", f.readline())
                return m.group(1) if m else None
        except OSError:
            continue
    return None


def cities():
    by_name = {re.sub("[^a-z]", "", z.rsplit("/", 1)[-1].lower()): z
               for z in sorted(zoneinfo.available_timezones()) if "/" in z and not z.startswith("Etc/")}
    out = []
    with open(os.path.join(toolpath.REPO, "data/etc/timezones"), encoding="utf-8") as f:
        for line in f:
            name, std, rule, _label = line.rstrip("\n").split(",")
            out.append((name, int(std), rule, ZONES.get(name) or by_name.get(name)))
    return out


def offset(zone, t):
    return int(datetime.datetime.fromtimestamp(t, zone).utcoffset().total_seconds()) // 60


def changes(zone):
    """[(moment, minutes east)]: at START, then each change, found to the second."""
    out, t, step = [(START, offset(zone, START))], START, 6 * 3600
    while t < END:
        nxt = min(t + step, END)
        if offset(zone, nxt) != out[-1][1]:
            lo, hi = t, nxt
            while hi - lo > 1:
                mid = (lo + hi) // 2
                lo, hi = (lo, mid) if offset(zone, mid) != out[-1][1] else (mid, hi)
            if hi < END:
                out.append((hi, offset(zone, hi)))
        t = nxt
    return out


def when(t):
    return datetime.datetime.fromtimestamp(t, UTC).strftime("%Y-%m-%d %H:%MZ")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--positive-control", action="store_true",
                    help="break the southern summer in a copy: the check must FAIL")
    args = ap.parse_args()

    have = tzdata_version()
    if have is None or have < TZDATA_AT_LEAST:
        print(f"tz_hostcheck: SKIPPED -- this host's tzdata is {have or 'missing'}, older than {TZDATA_AT_LEAST}")
        return EXIT_SKIP

    fails, rows, asked, want = [], [], [], []
    with tempfile.TemporaryDirectory() as tmp:
        # The two headers alone: kernel/include/api has a string.h that would hide the host's.
        inc = os.path.join(tmp, "inc")
        for h in ("kernel/include/api/caltime.h", "kernel/include/abi/rtctime.h"):
            hostcheck.stage(inc, h)
        exe = hostcheck.compile(tmp, "tz", [
            hostcheck.write(tmp, "driver.c", DRIVER),
            hostcheck.stage(tmp, "userland/libs/libc/tz_rules.c", edits=[CONTROL], apply=args.positive_control),
            os.path.join(toolpath.REPO, "kernel/lib/caltime.c"),
        ], includes=[inc, os.path.join(toolpath.REPO, "userland/libs/libc")], tool="tz_hostcheck")

        def ask(lines):
            r = subprocess.run([exe], input="\n".join(lines) + "\n", capture_output=True, text=True, check=True)
            return r.stdout.split("\n")[:-1]

        for name, std, rule, zone in cities():
            if not zone:
                fails.append(f"{name}: no tzdata zone by that name -- add it to ZONES")
                continue
            rows.append((name, std, rule, zoneinfo.ZoneInfo(zone)))
        got = ask([f"c {rule} {std} {START} {END}" for _n, std, rule, _z in rows])
        total = 0
        for (name, std, rule, zone), line in zip(rows, got):
            ours = [tuple(map(int, p.split(":"))) for p in line.split()]
            theirs = changes(zone)
            total += len(theirs) - 1
            if ours != theirs:
                a, b = next((x, y) for x, y in zip(ours + [None], theirs + [None]) if x != y)
                say = lambda c: f"UTC{c[1]:+d} min from {when(c[0])}" if c else "no more changes"
                fails.append(f"{name} ({rule}): {say(a)}, tzdata's {zone.key}: {say(b)}")
                continue
            # Two years of changes: the hour skipped and the hour shown twice.
            for t, _off in theirs[1:5]:
                for q in range(-16, 17):
                    wall = t + std * 60 + q * QUARTER
                    naive = datetime.datetime.fromtimestamp(wall, UTC).replace(tzinfo=None)
                    first, second = (int(naive.replace(tzinfo=zone, fold=f).timestamp()) for f in (0, 1))
                    asked.append(f"w {rule} {std} {wall} -1")
                    want.append((name, naive, first))
                    if second > first:                      # shown twice; a skipped hour has them reversed
                        asked.append(f"w {rule} {std} {wall} 0")
                        want.append((name, naive, second))
        for (name, naive, utc), line in zip(want, ask(asked)):
            if int(line) != utc:
                fails.append(f"{name}: {naive} on the wall is {when(int(line))}, tzdata says {when(utc)}")

    for f in fails[:20]:
        print(f"  FAIL  {f}")
    twice = sum(1 for a in asked if a.endswith(" 0"))
    print(f"tz_hostcheck: {'FAIL' if fails else 'PASS'} -- {len(rows)} cities, {total} changes to 2036, "
          f"{len(asked)} wall times ({twice} shown twice), tzdata {have}, {len(fails)} finding(s)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
