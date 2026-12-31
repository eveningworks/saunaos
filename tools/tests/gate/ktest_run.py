#!/usr/bin/env python3
"""Runs the in-kernel test suite and turns it into a process exit code.

Boots saunaos.iso headlessly, drives the `ktest` command over the serial
debug console (COM1 -- see kernel/core/debug_console.c), reads the
report back off the same wire, and exits 0 if every test passed.

Why the serial console rather than the graphical shell: it needs no
display, no QMP, no keyboard emulation and no screenshot -- just a pipe
in and a pipe out. Same reasoning as tools/tests/gate/boot_smoke_test.py, which
this is modelled on, except that one only reads and this one also
writes. The socket, the launch flags and the read loop live in
tools/lib/serial_console.py, shared with tools/tests/sweep/faulttest_run.py.

    python3 tools/tests/gate/ktest_run.py                 # every test
    python3 tools/tests/gate/ktest_run.py --suite fs      # one suite
    python3 tools/tests/gate/ktest_run.py -v              # dump the full log

Exit code 0 = "ktest: PASSED" seen. 1 = a test failed, the report never
appeared within the timeout, or the kernel panicked on the way.

A run that never got a verdict prints WHY as facts -- how long it
waited, how many bytes arrived, whether QEMU is alive, what it last
said. That is not decoration: this harness has a recorded intermittent
(docs/roadmap/bugs.md) whose two symptoms, a bare ConnectionResetError and a
verdict-free timeout, measure nothing and used to look like unrelated
problems.

Note this boots against the REAL disk.img by default, and the tests
write to it (creating and deleting /.ktest_tmp). Pass --disk to point at
a scratch copy if that matters.
"""

RUNNER = {"covers": "the in-kernel test suite"}


import argparse
import os
import re
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from serial_console import DEFAULT_PORT, SerialGuest  # noqa: E402
import test_history  # noqa: E402
from host_latency import shallow_idle  # noqa: E402

# A HANG GUARD, in HOST seconds, kept well clear of what the suite takes:
# under TCG the guest clock lags a loaded host, and the suite grows with
# every KTEST. A guard near a normal run reads a slow PASS as a hang -- it
# did twice (2026-09-11, and 2026-11-25 with a 118 s PASS against 120 s).
# The PASS line prints the suite's own time; keep this a few times that.
DEFAULT_TIMEOUT = 300.0
DEFAULT_MEM = 256

# A KASAN KERNEL IS SLOWER AND BIGGER: its shadow is an eighth of RAM and
# its heap is padded, so at 256 MiB the test volumes of 4 to 64 MiB do not
# fit -- some tests skip, others fail ([blk-gone], [page-report]).
KASAN_TIMEOUT = 1500.0
KASAN_MEM = 1024


def is_kasan_build(iso):
    """Whether the build beside `iso` is a KASAN one (the Makefile's record)."""
    flag = os.path.join(os.path.dirname(os.path.abspath(iso)), "build", ".sanitize-flag")
    try:
        with open(flag) as f:
            return "KASAN=1" in f.read().split()
    except OSError:
        return False


def fail(message, facts):
    """One failure shape: the verdict, then the facts behind it.

    Takes the facts already GATHERED rather than the guest, because
    diagnostics have to be read while the guest is still up -- sampling
    them after teardown reports "QEMU exited with code 0" for every
    failure, which is this harness's own teardown and says nothing
    about the run.
    """
    print(f"ktest_run: FAIL -- {message}")
    _RUN["failures"].append(message)
    for line in facts:
        print(f"              {line}")
    return 1


# What main() learned, for the history record written after it.
_RUN = {"transcript": "", "failures": []}


# A test's start line, "    name ... ". Its result is "ok", "skipped (...)" or "FAILED" -- on the
# same line, or after whatever the test and the kernel's log printed in between.
TEST_LINE = re.compile(r"^ {4}(\S.*?) \.\.\. ")
SUMMARY = re.compile(r"^ktest: FAILED -- \d+ passed, (\d+) failed")


def failed_tests(transcript):
    """Each failed KTEST as "name (file:line)", from the report. A test is named only by its own
    start line: after a result or a suite header the name is forgotten, so a start line another
    core's log split is "?", never the test before it. A failure with no FAIL: line (a kernel-lock
    fault) is named by its FAILED; one nothing names counts against the summary's "N failed"."""
    out, name, at, failing, count = [], None, "", False, None
    for line in transcript.splitlines():
        m = TEST_LINE.match(line)
        if m:
            name, at, failing = m.group(1), "", False
        stripped = line.strip()
        if stripped.startswith("ktest:"):
            m = SUMMARY.match(stripped)
            count = int(m.group(1)) if m else count
            name = None
        elif re.fullmatch(r"\[[\w.-]+\]", stripped):
            name = None
        elif stripped.startswith("FAIL:"):
            failing = True
        elif stripped.startswith("at ") and failing and not at:
            at = stripped[3:]         # after the assertion's own lines ("expected 0, got 2")
        elif stripped.endswith("FAILED"):
            out.append(f"{name or '?'} ({at})" if at else (name or "?"))
            name = None
        elif stripped.endswith(" ok") or stripped == "ok" or re.search(r"(^|\s)skipped( \(.*\))?$", stripped):
            name = None
    if count is not None and count > len(out):
        out += ["?"] * (count - len(out))
    if "KERNEL PANIC" in transcript:
        out.append("KERNEL PANIC")
    return out


# WHERE THE SUITE'S TIME GOES, from the host's side of the serial line: a test's time is from the
# previous test's result to its own -- no kernel change, a pump's resolution. A result is the text
# after `    name ... ` when it is `ok`, `skipped (...)` or `FAIL...`, or such a line on its own after the
# test's kernel log (many end so). `[suite]` headers name the suite; the time since the last
# result is that suite's setup.
class TestClock:
    def __init__(self, scan):
        self.scan, self.suite, self.last, self.name, self.tests = scan, "", None, None, []

    def read(self, text, now):
        if self.last is None:
            self.last = now
        while True:
            nl = text.find("\n", self.scan)
            if nl < 0:
                return
            line = text[self.scan:nl]
            self.scan = nl + 1
            if line.startswith("  [") and line.rstrip().endswith("]"):
                self.suite = line.strip()[1:-1]
                self.tests.append((now - self.last, self.suite, "(before its first test)"))
                self.last, self.name = now, None
                continue
            tail = line.strip()
            if line.startswith("    ") and " ... " in line:
                self.name, tail = (t.strip() for t in line.split(" ... ", 1))
            if self.name and (tail == "ok" or tail.startswith(("skipped", "FAIL"))):
                self.tests.append((now - self.last, self.suite, self.name))
                self.last, self.name = now, None

    def timings(self, floor=1.0):
        """For test_history: every suite's time, and each test that took `floor` seconds or more."""
        out = {}
        for t, suite, name in self.tests:
            out[f"[{suite}]"] = out.get(f"[{suite}]", 0.0) + t
        for t, s, n in self.tests:
            if t >= floor and not n.startswith("("):
                out[f"[{s}] {n}"] = out.get(f"[{s}] {n}", 0.0) + t
        return out

    def report(self, n=12):
        """The slowest tests and suites, as lines."""
        if not self.tests:
            return []
        suites = {}
        for t, suite, _ in self.tests:
            suites[suite] = suites.get(suite, 0.0) + t
        out = [f"ktest_run: where the suite's time went ({sum(t for t, _, _ in self.tests):.0f} s over "
               f"{len(suites)} suites) -- the slowest suites:"]
        out += [f"  {t:6.1f}s  [{s}]" for s, t in sorted(suites.items(), key=lambda kv: -kv[1])[:n]]
        out.append("ktest_run: ...and the slowest tests:")
        out += [f"  {t:6.1f}s  [{s}] {name}" for t, s, name in sorted(self.tests, reverse=True)[:n]]
        return out


def main():
    started = time.time()
    # The clockevent suite times deadlines; host_latency.py says why.
    with test_history.capture() as printed, shallow_idle("ktest_run"):
        rc = run()
    t = _RUN["transcript"]
    test_history.record(
        "ktest_run", "PASS" if rc == 0 else "FAIL", rc=rc,
        duration=time.time() - started,
        failures=failed_tests(t) + _RUN["failures"],
        summary=next((l for l in t.splitlines() if l.startswith(("ktest: PASSED", "ktest: FAILED"))), ""),
        timings=_RUN.get("timings"),
        log_text="".join(printed) + ("\n--- the whole transcript ---\n" + t if t else ""))
    return rc


def run():
    ap = argparse.ArgumentParser(description=__doc__,
                                  formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iso", default="saunaos.iso")
    ap.add_argument("--disk", default="disk.img")
    ap.add_argument("--suite", default="", help="run only this suite (e.g. fs, mm, lib)")
    ap.add_argument("--timeout", type=float, default=None,
                    help="seconds allowed for the boot, and again for the "
                         "suite from the moment it is sent (a hang guard, "
                         f"not a budget for both; default {DEFAULT_TIMEOUT:.0f}, "
                         f"{KASAN_TIMEOUT:.0f} for a KASAN build)")
    ap.add_argument("--virtio-disk", default=None,
                    help="also attach PATH as a virtio-blk disk. With the `virtioblk` "
                         "boot flag baked into the ISO, the filesystem then lives on "
                         "virtio while the [ata] KTESTs keep the IDE drive.")
    ap.add_argument("--ahci-disk", default=None,
                    help="also attach PATH (a copy of disk.img) on an AHCI controller; the "
                         "filesystem then lives on SATA, which is checked, while the [ata] "
                         "KTESTs keep the IDE drive.")
    ap.add_argument("--port", type=int, default=DEFAULT_PORT,
                    help="COM1's TCP port on the host")
    ap.add_argument("--mem", type=int, default=None, metavar="MIB",
                    help=f"guest RAM in MiB (default {DEFAULT_MEM}, {KASAN_MEM} for a "
                         "KASAN build). 8192 is what makes the mm suite's above-4-GiB check run rather than skip.")
    ap.add_argument("--cpus", type=int, default=4, metavar="N",
                    help="vCPUs (default 4): the [smp] KTESTs start the others and "
                         "the suite runs with them scheduling, which one vCPU would leave untested.")
    ap.add_argument("--kvm", action="store_true",
                    help="boot under KVM: the gate runs TCG, and an smp=run image's "
                         "races need cores at speed (docs/design/smp-design.md, \"Testing\")")
    ap.add_argument("--qemu-log", default="ktest_qemu.log")
    ap.add_argument("-v", "--verbose", action="store_true", help="print the whole serial transcript")
    args = ap.parse_args()

    if not os.path.exists(args.iso):
        print(f"ktest_run: {args.iso} not found -- build it first (make iso)")
        return 1
    kasan = is_kasan_build(args.iso)
    if args.mem is None:
        args.mem = KASAN_MEM if kasan else DEFAULT_MEM
    if args.timeout is None:
        args.timeout = KASAN_TIMEOUT if kasan else DEFAULT_TIMEOUT

    guest = SerialGuest(args.iso, args.disk, port=args.port,
                        qemu_log=args.qemu_log, virtio_disk=args.virtio_disk,
                        memory=args.mem, ahci_disk=args.ahci_disk, cpus=args.cpus,
                        kvm=args.kvm)
    verdict = None
    timeout_facts = []
    clock = TestClock(0)
    try:
        guest.start()
        deadline = time.time() + args.timeout

        # QEMU is waiting for this connection before it boots anything
        # (see serial_console.py's launch flags), so connecting is step
        # one and the transcript starts at the very first byte.
        if not guest.connect(deadline):
            return fail("QEMU's serial socket never accepted a connection", guest.diagnostics())

        if not guest.wait_for("debug console ready", deadline):
            return fail("the serial debug console never came up", guest.diagnostics())

        # FREE THE COMPOSITOR ROLE BEFORE THE SUITE. It is one global,
        # and on a graphical boot the ring-3 desktop holds it -- so the
        # winshare KTESTs refuse to take it (win_role_test.c) and the
        # gate would lose that coverage. `service stop` rather than
        # deleting the descriptor: init keeps `admin_stopped` in memory
        # and the request file is in /tmp, so nothing survives to the
        # next boot.
        #
        # THE WAIT IS THE TRAP: the debug console is up before init has
        # read /etc/services.d, and a stop sent then is answered
        # `supervises no service called toywm` while the desktop starts
        # anyway. A boot with no desktop never prints the line, and the
        # bounded wait falls through with the role already free.
        # THE ROOT IS WHERE IT WAS ASKED TO BE, or the run says nothing
        # about that driver -- CI's first virtio attempt passed for weeks
        # with virtio-blk never coming up at all.
        if args.ahci_disk:
            guest.wait_for("mounted at / on", deadline)
        if args.ahci_disk and "mounted at / on ahci0" not in guest.transcript:
            return fail("--ahci-disk was given but the root is not on ahci0",
                        [l for l in guest.transcript.splitlines() if "mounted at /" in l][:3])

        guest.wait_for("toywm is ready", min(deadline, time.time() + 20))
        guest.send("sh service stop toywm")
        guest.wait_for("toywm stopped", min(deadline, time.time() + 10))

        # AND QUIESCE THE DISK. logd persists every kernel-log line to
        # /var/log/saunaos.log once a second, and the suite logs hundreds
        # (~48 KB over one run, measured 2026-09-11), so its appends land
        # between a test's two disk-usage reads, dirty sectors between
        # a test's two flushes, and share TFS3's deferred transaction
        # with a test that fails on purpose. Measured on fresh seeds:
        # 4 red runs in 6 with logd up, 0 in 6 with it stopped. Same
        # mechanism as the desktop stop above, and just as forgotten by
        # the next boot.
        guest.send("sh service stop logd")
        guest.wait_for("logd stopped", min(deadline, time.time() + 10))

        # THE OTHER WRITER IS THE DHCP ONE-SHOT, which writes
        # /etc/resolv.conf when the lease lands a few seconds into the
        # boot -- inside the fs suite when `--suite fs` starts it at
        # once (a truncate test's usage moved by one block, 2026-09-11),
        # after it when the full suite reaches those tests. The lease
        # line follows the write. A boot with no network never prints
        # it, and the bounded wait falls through with nothing pending.
        guest.wait_for("dhcp: lease", min(deadline, time.time() + 15))

        # AND START FROM A CLEAN VOLUME. Under `storage.sync = batched`
        # a guest killed with an inode update still deferred leaks the
        # blocks past it -- the documented crash cost, `fsck` reclaims
        # -- and every harness here kills its guest: the smoke test
        # boots this same image just before `make test` in preflight,
        # and left 2 leaked blocks 3 boots in 3 when killed where it
        # stops. The suite's first fsck asserts clean, so the
        # precondition is established here and REPORTED rather than
        # inherited: a count is printed whenever anything was reclaimed.
        mark = len(guest.transcript)
        guest.send("sh fsck repair")
        fsck_deadline = min(deadline, time.time() + 20)
        while time.time() < fsck_deadline and guest.sock is not None:
            guest.pump()
            tail = guest.transcript[mark:]
            # The count is a separate write after the label, so wait for
            # the line's closing "KB)" rather than for the label alone.
            if "fsck: clean." in tail:
                break
            if "blocks reclaimed:" in tail and "KB)" in tail.split("blocks reclaimed:", 1)[1]:
                break
        reclaimed = next((l.strip() for l in guest.transcript[mark:].splitlines()
                          if "blocks reclaimed:" in l), "")
        if reclaimed and not reclaimed.endswith(" 0 (0 KB)"):
            print(f"ktest_run: fsck before the suite -- {reclaimed} "
                  "(left by a previous boot that was killed)")

        if not guest.send(f"ktest {args.suite}".strip()):
            return fail("could not send the ktest command", guest.diagnostics())

        # THE SUITE GETS ITS OWN BUDGET, from the moment it is sent. One
        # deadline from QEMU start covered the boot, the desktop wait,
        # the `service stop` AND the suite -- and once the suite reached
        # ~40s the verdict landed at second 61 on a slow boot and a
        # PASSED transcript was reported as "no verdict" (2 runs in 2,
        # 2026-09-10). A hang guard is sized against the thing it guards.
        deadline = time.time() + args.timeout
        clock.scan = len(guest.transcript)

        while time.time() < deadline and guest.sock is not None:
            guest.pump()
            clock.read(guest.transcript, time.time())
            if "ktest: PASSED" in guest.transcript:
                verdict = True
                break
            if "ktest: FAILED" in guest.transcript or "KERNEL PANIC" in guest.transcript:
                verdict = False
                break

        # Drain whatever is still in flight before killing QEMU. The
        # verdict substring arrives mid-line -- the counts that follow it
        # ("14 passed, 0 failed, ...") are still on the wire -- so
        # breaking out and terminating immediately truncates the summary
        # this script then tries to print.
        guest.drain(1.0)

        # Sampled here, with the guest still alive -- see fail().
        if verdict is None:
            timeout_facts = guest.diagnostics()
    finally:
        guest.stop()

    transcript = guest.transcript
    _RUN["transcript"] = transcript
    _RUN["timings"] = clock.timings()
    if args.verbose:
        # THE WHOLE TRANSCRIPT, boot messages included -- which is what
        # this flag has always claimed and did not do.
        #
        # It used to apply the same filter as the failure report below,
        # so every line the KERNEL printed before the test suite ran --
        # `pci:`, `block:`, `tfs3: mounted`, every driver's bring-up --
        # was silently dropped. That cost real time: a CI run was
        # diagnosed as "virtio-blk never came up on the runner" purely
        # because grepping this output for `block: virtio-blk active`
        # found nothing, and the same grep found nothing locally on a
        # run where virtio demonstrably WAS carrying the filesystem.
        # A verbose flag that filters is worse than no verbose flag.
        print(transcript)
    elif verdict is not True:
        # On failure the interesting part is the per-test lines, which
        # are the whole point of having a report rather than a bare code.
        for line in transcript.splitlines():
            if line.startswith(("ktest:", "  [", "    ")) or "FAIL" in line or "PANIC" in line:
                print(line)

    if verdict is True:
        # A suite that SKIPPED the tests this tool went out of its way to
        # enable is not a pass, it is a silent loss of coverage -- the
        # exact shape this whole change exists to stop.
        if "a compositor holds the role" in transcript:
            return fail("the compositor role was never freed, so the winshare "
                        "KTESTs skipped -- `service stop toywm` did not take "
                        "effect before the suite ran",
                        [l for l in transcript.splitlines()
                         if "compositor holds the role" in l or "toywm" in l][:6])

        summary = next((l for l in transcript.splitlines() if l.startswith("ktest: PASSED")), "")
        print(f"ktest_run: PASS -- {summary.replace('ktest: PASSED -- ', '')}")
        print("\n".join(clock.report()))
        return 0
    if verdict is False:
        print("\n".join(clock.report()))
        print("ktest_run: FAIL -- see the report above")
        return 1
    return fail(f"no verdict within {args.timeout:.0f}s", timeout_facts)


if __name__ == "__main__":
    sys.exit(main())
