#!/usr/bin/env python3
"""tools/runners/gui_regress.py -- run every GUI test tool, each on a fresh VM.

WHAT THIS IS
------------
The GUI test tools (`uidemo_test.py`, `gfxdemo_test.py`,
`notepad_client_test.py`, ...) each drive one app and assert on its log.
The whole suite runs nightly on origin/main (tools/dev/nightly_gui.sh,
CLAUDE.md); by day, `--only NAME` runs the tools a change wrote or touched.
By hand that would mean retyping the same commands, each with its own image
copy and VM lifecycle. This is that sequence, once, with a summary table.

    python3 tools/runners/gui_regress.py                 # all of them, 4 at a time
    python3 tools/runners/gui_regress.py -j1             # one at a time (the old behaviour)
    python3 tools/runners/gui_regress.py -k uidemo -k gfxdemo    # a subset
    python3 tools/runners/gui_regress.py --list
    echo $?                                      # 0 = every tool passed

WHY IT RUNS THEM IN PARALLEL
----------------------------
The tools are independent by construction (see below) and each spends
almost all of its wall clock waiting on an emulated machine, so running
them one after another wasted most of the host. Each concurrent tool
gets a VM SLOT -- `vm.py --instance N`, which derives that VM's
pidfile, serial socket, QMP port and VNC display from N, and which the
tool is pointed at with `--sock`/`--qmp-port`. Nothing is shared, so
the isolation the per-tool image and per-tool VM already provided is
unchanged; only the scheduling is.

Tools are STARTED longest-first (measured costs, `pick_order` below), because
a parallel run cannot finish before its slowest member does and
`forcequit` (71s of genuinely waiting out ping timeouts) previously sat
eleventh of fourteen and finished alone after everything else had
drained. The costs are each tool's MEASURED median from the local run
history; the summary table is printed toolkit first (`FIRST`), then by
name -- only the start order follows cost.

WHY EACH TOOL GETS ITS OWN IMAGE AND ITS OWN VM
-----------------------------------------------
This is the part that is easy to get wrong and expensive to debug.

  * **A fresh disk copy per tool.** Several of these write files
    (Notepad saves, the Terminal's shell creates things). A tool
    inheriting the previous one's filesystem hits "file already exists"
    paths its assertions never anticipated. The copy also keeps the
    real `disk.img` untouched, which matters if the user has their own
    QEMU open -- see CLAUDE.md on the write lock.
  * **A fresh VM per tool.** Each tool enters GUI mode itself and
    expects an empty desktop. Handing one a desktop with three windows
    already open fails in ways that look exactly like real widget bugs
    -- a click lands on the wrong window, and the log line that proves
    it is in a scrollback nobody reads.

`cp --reflink=auto` makes the copies nearly free on btrfs/XFS, and the
image is sparse besides (~3 MB actually allocated against a 9 GB
apparent size), so the per-tool copy costs far less than it looks.

WHAT THIS DOES NOT COVER
------------------------
`tools/tests/manual/damage_sweep.py` is deliberately NOT in tests/gui/: it takes a
different kind of run (`gui damage verify on` makes every frame render
twice, so the whole thing is several times slower) and it has its own
`--positive-control` protocol. Run it separately after touching
anything that draws, damages, focuses or changes window chrome.

Nor does this build anything. Run `make all && make iso` first -- these
tools drive whatever is already on the image.
"""

import argparse
import atexit
import collections
import contextlib
import os
import queue
import re
import shutil
import threading
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
HERE = toolpath.TOOLS
REPO = os.path.dirname(HERE)
import fresh_disk  # noqa: E402
import fsdeps_cache  # noqa: E402
import kcover  # noqa: E402
import hostdeps  # noqa: E402
import gui_remote  # noqa: E402
import install_grub  # noqa: E402
import iso_guard  # noqa: E402
import snapshot  # noqa: E402
from harness import copy_disk  # noqa: E402
from private_tmp import private_tmp  # noqa: E402
import test_history  # noqa: E402
import guest_crashes  # noqa: E402

def physical_cores():
    """Cores (not SMT threads) among the CPUs this process may run on."""
    cpus = os.sched_getaffinity(0)
    cores = set()
    for cpu in cpus:
        topo = f"/sys/devices/system/cpu/cpu{cpu}/topology"
        try:
            with open(f"{topo}/physical_package_id") as f:
                pkg = f.read().strip()
            with open(f"{topo}/core_id") as f:
                cores.add((pkg, f.read().strip()))
        except OSError:
            return max(1, len(cpus) // 2)
    return len(cores)


# How many tools run at once by default: ONE GUEST PER PHYSICAL CORE,
# capped at 16. `-j1` restores the original serial behaviour exactly.
#
# WHETHER THE SMT SIBLING HELPS DEPENDS ON THE HOST'S ALL-CORE CLOCK.
# Measured 2026-10-09 on the first 8-core/16-thread host (fe39489f):
# 8 jobs 825s, 12 jobs 625-644s, 16 jobs 554-594s, all green -- the suite
# waits in settles and polls, so a waiting guest leaves its thread to
# another. On its replacement (an i7-11700, 2026-10-24, 4dbec864) 16 jobs
# took 653s with 15 tools red, every one a window or the desktop not up
# within its wait; the same 15 passed at 8, and a full run at 8 took 979s
# with 3 red (fmprogress, doomdata, w16). `-j 16` is still the faster run
# on a host where it is green.
#
# THE FLOOR IS THE SLOWEST TOOL: ~5,950 tool-seconds over 16 jobs is
# ~370s, and screensaver_test alone is ~260s, so past 16 the run cannot
# get much shorter -- the cap is where measuring stopped, not a guess.
# A new tool that waits on a fixed sleep rather than on what the app
# says is what turns more jobs into flakes; the measured costs order the
# longest first so the tail is short.
DEFAULT_JOBS = min(16, max(2, physical_cores()))

import runner_meta  # noqa: E402

# EVERY tools/tests/gui/ tool, from its own RUNNER header (lib/runner_meta.py):
# a tool is in this suite by being in that folder, and says what it covers
# and any guest flags it needs (`vm`) itself.
_ENTRIES = runner_meta.entries("tests/gui")

# Reported first: the widget toolkit, so a toolkit regression reads before
# the apps built on it start failing for what looks like their own reasons.
# Everything else is reported by name.
FIRST = ("uidemo", "uiclient", "winclient", "gfxdemo")
_ENTRIES.sort(key=lambda e: (FIRST.index(e.name) if e.name in FIRST else len(FIRST), e.name))
TOOLS = [(e.name, e.script, e.covers) for e in _ENTRIES]
EXTRA_VM_ARGS = {e.name: e.vm for e in _ENTRIES if e.vm}
# Never sent to --remote: a timing or performance bound tuned to this host
# (the RUNNER header's `local` says which).
LOCAL_ONLY = {e.name for e in _ENTRIES if e.local}
# The processes a tool crashes on purpose (its RUNNER `crashes`).
CRASHERS = {e.name: e.crashes for e in _ENTRIES if e.crashes}
# Every guest crash this run saw, by tool -- for the summary.
CRASHES = {}
_KLOGS = []


def _klog_dir():
    """This run's directory for guests' kernel logs when --logs keeps none:
    one directory, removed as a whole at exit, so an aborted run leaves one
    behind rather than a file per tool."""
    if not _KLOGS:
        _KLOGS.append(tempfile.mkdtemp(prefix="gui_regress_klogs."))
        atexit.register(shutil.rmtree, _KLOGS[0], True)
    return _KLOGS[0]


def _measured_costs(rows=None):
    """Each tool's median duration over its last ten PASSING runs, from the
    local run history (test_history.py) -- measured, never hand-kept. Used
    ONLY for the start order (pick_order), so a stale or missing number
    costs scheduling and never a result."""
    by = {}
    for r in rows if rows is not None else test_history.load():
        if r.get("verdict") == "PASS" and r.get("duration_s"):
            by.setdefault(r.get("tool"), []).append(r["duration_s"])
    out = {}
    for e in _ENTRIES:
        d = by.get(os.path.splitext(e.script)[0], [])[-10:]
        if d:
            out[e.name] = sorted(d)[len(d) // 2]
    return out


# A tool never measured here is assumed SLOW rather than fast: started
# early, a quick tool finishes early, while a slow one assumed quick
# becomes the straggler everything else waits behind.
COST_UNKNOWN_S = 90
COST_S = _measured_costs()


def pick_order(picked):
    """Longest job first -- the standard fix for a parallel makespan.

    Order matters here for one reason: with `-j4`, the run cannot finish
    before its slowest tool does, so a slow tool that STARTS late adds
    its whole duration to the tail. `forcequit` (71s) sat eleventh of
    fourteen in dependency order and finished alone, well after the
    other thirteen had drained -- 339s of tool-time took 116s of wall
    clock when the theoretical floor was ~85s.

    This is LPT scheduling (Graham 1969), which is within 4/3 of optimal
    and costs one sort. Deliberately applied to the START order ONLY:
    the summary table is still printed toolkit first (`FIRST`), so a
    toolkit regression still reads before the apps built on it.

    Ties keep the summary's order (`sorted` is stable), so the ordering is
    deterministic for one run history.
    """
    return sorted(picked, key=lambda t: -COST_S.get(t[0], COST_UNKNOWN_S))


def run_one(name, script, disk_src, timeout, keep_logs, slot, kvm=False):
    """Run one tool in VM slot `slot` and record its history row:
    (status, seconds, summary)."""
    r = run_tool(name, script, disk_src, timeout, keep_logs, slot, kvm)
    if r["rc"] is None:
        return ("SKIP", 0.0, r["summary"])
    crashes = r.get("crashes") or []
    # The kernel log goes into the history beside the row when it holds a
    # crash: the register dump and the lines before it, not only the signature.
    _record_tool(script, r["rc"], r["secs"], r["summary"], r["out"], f"slot {slot}", crashes,
                 klog=r.get("klog") if crashes else None)
    if r.get("klog") and crashes:
        try:
            os.unlink(r["klog"])
        except OSError:
            pass
    if crashes:
        CRASHES[name] = (status_of(r["rc"]), crashes)
    status = status_of(r["rc"])
    if CACHE and status == "PASS":
        guest, host, kran, kwhy = r.get("deps", (None, None, None, "not recorded"))
        if kwhy:
            print(f"gui_regress: {name}: no usable kernel coverage ({kwhy}) -- "
                  f"its entry keys on the whole kernel")
        if not fsdeps_cache.store(name, fsdeps_cache.tool_key(CACHE["key"], EXTRA_VM_ARGS.get(name, [])),
                                  guest, host, CACHE["hasher"], CACHE["commit"], r["secs"],
                                  r["summary"], kernel_ran=kran):
            print(f"gui_regress: {name} passed with its inputs unrecorded "
                  f"(guest list {'ok' if guest else 'missing'}, host list "
                  f"{'ok' if host else 'missing'}) -- it will run next time too")
    elif CACHE and status == "FAIL":
        fsdeps_cache.forget(name)
    return (status, r["secs"], r["summary"])


def run_tool(name, script, disk_src, timeout, keep_logs, slot, kvm=False, where=""):
    """Run one tool against its own image, in VM slot `slot`, recording
    NOTHING: {rc, secs, summary, out}, rc None for a tool that is not
    there. The caller records -- here, or the runner a --serve answers.

    Everything that could collide between two concurrently running
    tools is derived from `slot`: vm.py's pidfile/serial socket/QMP
    port/VNC display (`--instance`), the `--sock`/`--qmp-port` the
    tool itself connects with, and the disk copy: named by tool alone, two
    checkouts running one tool at once tested each other's build.

    Note the `stop` below is also slot-scoped -- it used to be a bare
    `vm.py stop`, which under parallelism would have killed a sibling's
    VM rather than a leftover of its own.
    """
    tool = toolpath.tool(script)
    if not os.path.exists(tool):
        return {"rc": None, "secs": 0.0, "summary": f"no such tool: {script}", "out": ""}

    img = os.path.join(tempfile.gettempdir(), f"gui_regress_{slot}_{name}.img")
    vm = toolpath.tool("vm.py")
    inst = ["--instance", str(slot)]

    subprocess.run([sys.executable, vm] + inst + ["stop"], cwd=REPO,
                   capture_output=True)
    # --reflink=auto: a copy-on-write clone where the filesystem
    # supports it, a plain copy where it doesn't. Never --reflink=always,
    # which fails outright on ext4. --sparse=always because disk.img is
    # ~4 MB of data in a 9 GB sparse file, and the destination is
    # usually /tmp on a tmpfs -- filling the holes in would cost 9 GB of
    # RAM per tool (`cp` defaults to --sparse=auto and gets this right
    # already; stating it means a future edit cannot quietly lose it,
    # which is exactly how damage_hunt.py's shutil.copyfile did).
    copy_disk(disk_src, img, cwd=REPO)

    # KVM is a per-run choice, passed straight to vm.py. Opt-in, never
    # the default -- see launch_qemu_cmd()'s comment on why a gate
    # quietly switched to KVM stops covering the emulated path.
    kvm_args = ["--kvm"] if kvm else []
    # THE GUEST'S WHOLE KERNEL LOG beside the tool's (`<name>.klog`), from
    # its first line: the klog ring wraps, and a refusal a tool never
    # asserted on (an `fsperm:` line, a writer nobody routed) is only seen
    # by grepping every guest's log after the run.
    # ALWAYS captured, --logs or not: its crashes are read after the run
    # (guest_crashes.py), and a crash inside a PASSING tool is otherwise
    # seen by nobody -- init restarts the compositor and every check passes.
    klog = (os.path.abspath(os.path.join(keep_logs, f"{name}.klog")) if keep_logs
            else os.path.join(_klog_dir(), f"{name}.klog"))
    kvm_args += ["--serial-log", klog]

    started = time.time()
    # (guest paths, host files, kernel objects ran, why those are None) for the input cache
    deps = (None, None, None, "not recorded")
    deps_dir = None
    boot_env = None
    if CACHE:
        # Each guest's kernel coverage, the tool's own guests included (kcover.py).
        deps_dir = tempfile.mkdtemp(prefix=f"gui_regress_deps_{name}.")
        kcov_dir = os.path.join(deps_dir, "kcov")
        os.makedirs(kcov_dir)
        spec, kwhy = kcover.plugin_spec(kcov_dir, CACHE["hasher"].kmap()) if not kvm else (None, "--kvm")
        boot_env = dict(os.environ, **({kcover.ENV: spec} if spec else {}))
    try:
        # CHECK vm.py's exit code. It used to be ignored, so a guest
        # that never started -- a refused port, a stale ISO, a QEMU
        # that died -- showed up only as the TOOL failing with
        # "could not connect to QMP", which says nothing about why and
        # points at the tool rather than at the launch. Eighteen tools
        # reported that at once before this existed, and the actual
        # reason was one line on vm.py's stderr that nobody read.
        boot = subprocess.run([sys.executable, vm] + inst + kvm_args +
                              EXTRA_VM_ARGS.get(name, []) +
                              ["--disk", img, "--throwaway-disk", "start"],
                              cwd=REPO, capture_output=True, text=True,
                              timeout=120, env=boot_env)
        if boot.returncode != 0:
            why = (boot.stderr or boot.stdout or "").strip().splitlines()
            return {"rc": 1, "secs": time.time() - started, "out": boot.stderr or boot.stdout or "",
                    "summary": "the guest never started: "
                    + (why[0] if why else f"vm.py exited {boot.returncode}")}
        # -u, because the partial output below is the whole diagnosis
        # and without it there is none. A captured child's stdout is a
        # pipe, so Python block-buffers it: a tool killed by the guard
        # has flushed nothing, and the timeout branch reports "NO
        # output at all" for a tool that had printed thirty checks.
        # A PRIVATE TMPDIR, removed after: tools leave disk copies and
        # screenshots under tempfile, and /tmp is a tmpfs (private_tmp.py).
        child = _child_env(boot_env)
        if CACHE:
            child[hostdeps.ENV] = deps_dir
        if keep_logs:
            # The guest's state at the tool's first failed check, beside
            # its log (tools/lib/failure_bundle.py); else in the history.
            child["SAUNAOS_BUNDLE_DIR"] = os.path.abspath(
                os.path.join(keep_logs, f"{name}.bundle"))
        with private_tmp(name, child) as env:
            r = subprocess.run([sys.executable, "-u", tool,
                                "--instance", str(slot)],
                               cwd=REPO, capture_output=True, text=True,
                               timeout=timeout, env=env)
        out = r.stdout + r.stderr
        rc = r.returncode
        if deps_dir and rc == 0:
            guest = _guest_inputs(vm, inst, deps_dir)
            kran, kwhy = (kcover.objects_ran(kcover.read_dir(kcov_dir), CACHE["hasher"].kmap())
                          if spec else (None, kwhy))
            deps = (guest, hostdeps.collect(deps_dir, os.path.relpath(tool, REPO)), kran, kwhy)
    except subprocess.TimeoutExpired as e:
        # KEEP WHAT IT MANAGED TO SAY. A timed-out tool used to report
        # the bare word TIMEOUT, so a run that hit the guard showed zero
        # checks and no hint of WHERE -- indistinguishable from a tool
        # that crashed on line one, and the reason a `files` that merely
        # grew past the guard read as a hang. The partial output names
        # the last check that passed, which is the whole diagnosis.
        partial = ""
        for chunk in (e.stdout, e.stderr):
            if not chunk:
                continue
            partial += chunk if isinstance(chunk, str) else chunk.decode(
                "utf-8", errors="replace")
        tail = partial.strip().splitlines()[-25:]
        out = (f"TIMEOUT after {timeout}s -- raise --timeout if the tool "
               f"merely grew; the last checks it printed were:\n"
               + "\n".join(tail) if tail else f"TIMEOUT after {timeout}s "
               f"with NO output at all (it hung before its first check)")
        rc = 124
    finally:
        subprocess.run([sys.executable, vm] + inst + ["stop"], cwd=REPO,
                       capture_output=True)
        # The per-tool image has served its purpose once the VM is
        # stopped. Left behind, a full run leaves thirteen of them in
        # /tmp -- sparse, so cheap on disk, but that is RAM on a tmpfs
        # and they are stale the moment `make iso` reseeds disk.img.
        try:
            os.unlink(img)
        except OSError:
            pass
        if deps_dir:
            shutil.rmtree(deps_dir, ignore_errors=True)
        crashes = guest_crashes.from_log(klog, CRASHERS.get(name, CRASHERS.get(name.rsplit(".", 1)[0], ())))
        uneven = uneven_rows(klog)
        # A log with a crash in it is kept for the history row (run_one); one
        # without is not wanted.
        if not keep_logs and not crashes:
            try:
                os.unlink(klog)
            except OSError:
                pass

    if rc != 0:
        uneven = []           # its own failure is the news
    if uneven:
        rc = 1
        out += "".join(f"  FAIL  {ln}\n" for ln in uneven)

    if keep_logs:
        # The slot goes in the LOG, not only on the console. An
        # intermittent failure is diagnosed after the fact from these
        # files, and "which slot was it on" is the first question asked
        # of one -- it was unanswerable once already, which is how a
        # slot correlation ended up recorded in docs/roadmap/roadmap.md on no
        # evidence and had to be withdrawn.
        with open(os.path.join(keep_logs, f"{name}.log"), "w") as f:
            f.write(f"# tool={name} slot={slot}{where} qmp={4445 + slot} "
                    f"serial={'.vm.serial' if slot == 0 else f'.vm.{slot}.serial'}\n")
            f.write(out)

    # The tools all print a "<name>: N passed, M failed" summary line;
    # pull it out for the table, but fall back to the last line rather
    # than to nothing if a tool died before printing one.
    summary = ""
    for line in out.splitlines():
        if "passed," in line and "failed" in line:
            summary = line.strip()
    if not summary:
        tail = [l for l in out.splitlines() if l.strip()]
        summary = tail[-1].strip() if tail else "(no output)"

    if rc == EXIT_SKIP:
        summary = "nothing judged -- " + summary
    if uneven:
        summary = f"{uneven[0]} ({len(uneven)} uneven rows; every check passed)"
    return {"rc": rc, "secs": time.time() - started, "summary": summary, "out": out,
            "deps": deps, "crashes": crashes, "klog": None if keep_logs else klog}


def uneven_rows(klog):
    """The rows whose controls differ in height, each once, as the toolkit's layout log named them
    (userland/libs/ui/uapp_log.c). docs/gui-guidelines.md: controls side by side are one height."""
    try:
        with open(klog, encoding="utf-8", errors="replace") as f:
            return sorted({m.group(1) for m in map(re.compile(r"uapp: (uneven row in .*\S)").search, f) if m})
    except OSError:
        return []


def _guest_inputs(vm, inst, deps_dir):
    """The paths the guest named since boot (/dev/fsdeps), or None when
    they could not be read whole."""
    dest = os.path.join(deps_dir, "guest.txt")
    try:
        got = subprocess.run([sys.executable, vm] + inst + ["get", "/dev/fsdeps", dest],
                             cwd=REPO, capture_output=True, text=True, timeout=60)
        if got.returncode != 0:
            return None
        with open(dest, errors="replace") as f:
            return fsdeps_cache.parse_guest(f.read())
    except (OSError, subprocess.SubprocessError):
        return None


# --sleep-profile DIR: every tool's sleeps timed by call site
# (tools/lib/sleep_profile.py records them and ranks them).
SLEEP_PROFILE = None
# The directory holding the sitecustomize.py a tool's Pythons load:
# --sleep-profile's recorder and the cache's host-input recorder.
HOOK_DIR = None
# The input cache (tools/lib/fsdeps_cache.py) when this run reads and
# writes it: {"key", "hasher", "commit"}. None otherwise.
CACHE = None
# Added to the fresh image's boot line for a cached run.
CACHE_BOOT_WORDS = ("fsdeps=1",)


def _child_env(base=None):
    """A tool's environment: this run records its row (test_history.py)."""
    env = dict(base if base is not None else os.environ)
    env[test_history.BY_PARENT_ENV] = "1"
    if HOOK_DIR:
        env["PYTHONPATH"] = os.pathsep.join(p for p in (HOOK_DIR, env.get("PYTHONPATH")) if p)
    return env


def report_crashes():
    """The guests' crashes, after the table: the unexpected ones first,
    because a crash inside a tool that PASSED is reported nowhere else."""
    rows = [(n, st, c) for n, (st, cs) in sorted(CRASHES.items()) for c in cs]
    if not rows:
        return
    odd = [r for r in rows if not r[2]["expected"]]
    print(f"\ngui_regress: guest crashes -- {len(odd)} unexpected, "
          f"{len(rows) - len(odd)} on purpose (RUNNER `crashes`)")
    for name, st, c in sorted(rows, key=lambda r: r[2]["expected"]):
        tag = "on purpose" if c["expected"] else st
        print(f"  {name:<12} ({tag})  {guest_crashes.signature(c)}")
    print("  (test_history.py --crashes: when each was seen before)")


def _record_tool(script, rc, secs, summary, out, target, crashes=(), klog=None):
    """One history row per tool, under its script's name -- the name
    harness.Results records it by when run by hand."""
    fails = [ln.strip()[4:].strip() for ln in out.splitlines() if ln.lstrip().startswith("FAIL  ")]
    if rc == 124:
        fails.append("TIMEOUT")
    elif rc not in (0, EXIT_SKIP) and not fails:
        fails.append(summary[:200])
    test_history.record(os.path.splitext(script)[0], status_of(rc), rc=rc, duration=secs,
                        failures=fails, summary=summary, log_text=out, argv=[],
                        target=target, hints=False, crashes=crashes, klog_path=klog)


# automake's SKIP convention, which tools/lib/harness.py's finish() follows:
# a run that judged NOTHING (every check skipped) is neither a pass nor
# a fail, and is counted on its own line.
EXIT_SKIP = 77


def status_of(rc):
    return "PASS" if rc == 0 else "SKIP" if rc == EXIT_SKIP else "FAIL"


def report_skips(results):
    skipped = [r[0] for r in results if r[1] == "SKIP"]
    if skipped:
        print(f"\ngui_regress: {len(skipped)} tool(s) skipped, judging nothing: "
              f"{', '.join(skipped)}")


def all_clear(results, where=""):
    """Never a bare "all clear" while anything skipped: the skips are named."""
    skipped = [r for r in results if r[1] == "SKIP"]
    line = "gui_regress: all clear" + where
    if skipped:
        line += f", {len(skipped)} skipped: " + ", ".join(
            f"{r[0]} ({r[3].split(' -- ')[0]})" for r in skipped)
    return line


def run_remote_suite(picked, args):
    """The whole suite against one bare-metal machine, SERIALLY.

    There is one laptop: no slots, no parallelism, and nothing to copy.
    That also means this can never be a gate -- it is a spot-check tier
    like `qemu_matrix.py`, run when a change is hardware-shaped or
    before a release.

    ASK THE MACHINE FIRST, and say which one did not answer: the Lenovo
    is not always switched on (local_info.txt), and silence from it is a
    machine that is off rather than fifty broken tools.
    """
    import remote_gui

    host = args.host
    if not remote_gui.machine_is_up(host):
        print(f"gui_regress: {host} is not answering on telnet -- is it "
              f"powered on and booted? (local_info.txt lists the machines)")
        return 2
    con = remote_gui.RemoteConsole(host=host, quiet=True)
    try:
        if not remote_gui.desktop_is_up(con):
            print(f"gui_regress: {host} answers, but no desktop is running "
                  f"-- `guictl state` says nothing. It may be at a shell "
                  f"prompt or mid-boot.")
            return 2
    finally:
        # THE SESSION, not just this object: inetd serves four at a time
        # and the parent holding one leaves the children three. The
        # check above is the only thing this process does itself.
        remote_gui.close_session()

    print(f"gui_regress: {len(picked)} tool(s) against {host} (bare metal), "
          f"one at a time\n")
    results = []
    for name, script, what in picked:
        print(f"=== {name}: {what}  [{host}]")
        status, secs, summary = run_one_remote(name, script, host,
                                               args.timeout, args.logs)
        print(f"    {status}  ({secs:.0f}s)  {summary}\n", end="\n")
        results.append((name, status, secs, summary))
    _RAN.append(results)

    print("gui_regress: summary")
    for name, status, secs, summary in results:
        print(f"  {status:<5} {name:<12} {secs:5.0f}s  {summary}")

    report_skips(results)
    na = [r[0] for r in results if r[1] == "N/A"]
    if na:
        print(f"\ngui_regress: {len(na)} tool(s) cannot run on hardware: "
              f"{', '.join(na)}")
    failed = [r[0] for r in results if r[1] == "FAIL"]
    if failed:
        print(f"\ngui_regress: FAILED on {host} -- {', '.join(failed)}")
        if not args.logs:
            print("  re-run with --logs DIR to keep each tool's full output")
        return 1
    print("\n" + all_clear(results, f" on {host}"))
    return 0


def run_one_remote(name, script, host, timeout, keep_logs):
    """Run one tool against the BARE-METAL machine.

    No guest to launch, no disk to copy, no slot: there is ONE machine
    and it is already running. `SAUNAOS_REMOTE_HOST` is what redirects the
    tool -- see tools/lib/remote_gui.py for why that lands in the two
    constructors rather than in a flag each tool has to grow.

    A tool that asks for something hardware cannot do raises
    `RemoteUnsupported`, and that is reported as **N/A with the reason**
    rather than as a failure: "this check needs an emulator" and "the
    desktop is broken" are different answers, and a run that conflates
    them teaches a reader to ignore red.
    """
    tool = toolpath.tool(script)
    if not os.path.exists(tool):
        return ("SKIP", 0.0, f"no such tool: {script}")

    env = _child_env()
    env["SAUNAOS_REMOTE_HOST"] = host
    started = time.time()
    try:
        with private_tmp(name, env) as env:
            r = subprocess.run([sys.executable, "-u", tool],
                               cwd=REPO, capture_output=True, text=True,
                               timeout=timeout, env=env)
        out = r.stdout + r.stderr
        rc = r.returncode
    except subprocess.TimeoutExpired as e:
        partial = ""
        for chunk in (e.stdout, e.stderr):
            if not chunk:
                continue
            partial += chunk if isinstance(chunk, str) else chunk.decode(
                "utf-8", errors="replace")
        tail = partial.strip().splitlines()[-25:]
        out = (f"TIMEOUT after {timeout}s on {host}; last output:\n"
               + "\n".join(tail)) if tail else f"TIMEOUT after {timeout}s with no output"
        rc = 124

    if keep_logs:
        with open(os.path.join(keep_logs, f"{name}.log"), "w") as f:
            f.write(f"# tool={name} host={host} (bare metal)\n")
            f.write(out)

    unsupported = [ln.strip() for ln in out.splitlines()
                   if "RemoteUnsupported" in ln]
    summary = ""
    for line in out.splitlines():
        if "passed," in line and "failed" in line:
            summary = line.strip()
    if not summary:
        tail = [ln for ln in out.splitlines() if ln.strip()]
        summary = tail[-1].strip() if tail else "(no output)"
    if rc != 0 and unsupported and not summary.startswith(name):
        return ("N/A", time.time() - started, unsupported[-1][:160])
    if rc == EXIT_SKIP:
        summary = "nothing judged -- " + summary
    _record_tool(script, rc, time.time() - started, summary, out, host)
    return (status_of(rc), time.time() - started, summary)


def serve(args):
    """--serve: this host is another runner's --remote (tools/lib/gui_remote.py).
    Its tools arrive on stdin and its results leave on stdout, so nothing
    else here may print to stdout once the READY line is out."""
    import signal
    import socket
    # THE TASK CHANNEL IS STDIN, AND EVERY CHILD WOULD INHERIT IT: a tool or
    # its helper that reads stdin would swallow task lines, and their runs
    # would never answer. The loop keeps a private copy; fd 0 is /dev/null.
    sys.stdin = os.fdopen(os.dup(0), "r")
    devnull = os.open(os.devnull, os.O_RDONLY)
    os.dup2(devnull, 0)
    os.close(devnull)

    disk = os.path.abspath(args.disk)
    logs = os.path.abspath(args.logs) if args.logs else None
    if logs:
        shutil.rmtree(logs, ignore_errors=True)       # the last run's, already fetched
        os.makedirs(logs)
    busy = set()                                      # slots with a guest, for abort()

    def abort():
        for slot in list(busy):
            subprocess.run([sys.executable, toolpath.tool("vm.py"), "--instance", str(slot),
                            "stop"], cwd=REPO, capture_output=True)
        os.killpg(0, signal.SIGKILL)                  # the tools, and this process

    ready = {"qemu": "", "jobs": 0}
    if shutil.which("qemu-system-x86_64") is None or not os.path.exists(disk):
        ready["why"] = f"no {disk}" if shutil.which("qemu-system-x86_64") else "no QEMU"
        gui_remote.serve_loop(None, ready, abort)
        return 2
    q = subprocess.run(["qemu-system-x86_64", "--version"], capture_output=True, text=True)
    ready["qemu"] = q.stdout.splitlines()[0] if q.stdout else ""
    # THE MEDIA WERE CHECKED BY THE RUNNER THAT COPIED THEM, and rsync -a
    # kept their mtimes: the token, not a second walk of the tree.
    os.environ.update(iso_guard.mirror_env(medium=install_grub.boot_medium(disk, None, uefi=False)))
    jobs = args.jobs if args.jobs > 0 else DEFAULT_JOBS
    with contextlib.redirect_stdout(sys.stderr):      # space_guard's message is not a result
        ready["jobs"] = space_guard(jobs, tempfile.gettempdir())
    where = f" host={socket.gethostname()}"

    def handle(task):
        name, slot = task["name"], task["slot"]
        if task.get("vm"):
            EXTRA_VM_ARGS[name] = task["vm"]
        busy.add(slot)
        try:
            r = run_tool(name, task["script"], disk, args.timeout, logs, slot,
                         task.get("kvm", False), where)
        finally:
            busy.discard(slot)
        if r["summary"].startswith("the guest never started"):
            r["infra"] = True        # a launch this host refused: the runner's own slot retries it
        return r

    gui_remote.serve_loop(handle, ready, abort)
    return 0


def acquire_run_lock():
    """Refuse a SECOND concurrent suite run. Returns (handle, holder).

    Every tool here takes a VM SLOT, and the slots start at 0 for every
    run -- so two suites started at once fight over the same pidfiles,
    serial sockets and QMP ports. It does not fail as a port clash:
    `port_guard` refuses some of the second run's launches, and the rest
    surface MINUTES later as `BrokenPipeError` or a screenshot that was
    never written, in whichever tool happened to be mid-command. Seven
    tools "failed" that way in one run here, none of them at fault.

    An flock, so a run killed with -9 leaves nothing to clean up: the
    lock dies with the process that held it. The pid in the file is for
    the message only.
    """
    import fcntl
    path = os.path.join(REPO, "build", ".gui_regress.lock")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    fh = open(path, "a+")
    try:
        fcntl.flock(fh, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        fh.seek(0)
        holder = fh.read().strip() or "unknown pid"
        fh.close()
        return None, holder
    fh.seek(0)
    fh.truncate()
    fh.write(f"{os.getpid()}\n")
    fh.flush()
    return fh, None


# The results of a run that ran tools, for its history row.
_RAN = []


# What one running guest's image costs where the copies go: the sparse
# copy plus what a tool writes, measured at 130-300 MiB a guest on
# 2026-11-14, with room on top.
GUEST_IMAGE_MIB = 512


def space_guard(jobs, where):
    """Jobs that fit in `where`'s free space, or 0 to refuse.

    THE COPIES LIVE IN /tmp, USUALLY RAM-BACKED, AND A FULL ONE DOES NOT
    FAIL AS A FULL DISK: a guest whose image cannot grow is paused or gets
    I/O errors mid-test, and the suite reports GUI bugs that are not there
    (2026-11-14: apps whose windows never opened, in two runs). So the run
    shrinks to what fits, saying so, or refuses."""
    free_mib = shutil.disk_usage(where).free // (1024 * 1024)
    fits = int(free_mib // GUEST_IMAGE_MIB)
    if fits >= jobs:
        return jobs
    if fits < 1:
        print(f"gui_regress: {where} has {free_mib} MiB free -- not enough for one guest's "
              f"image ({GUEST_IMAGE_MIB} MiB). Free some space first.")
        return 0
    print(f"gui_regress: {where} has {free_mib} MiB free, room for {fits} guest(s) at "
          f"{GUEST_IMAGE_MIB} MiB each -- running {fits} at a time instead of {jobs}.")
    return fits


def main():
    run_id = test_history.new_id("gui_regress")
    os.environ[test_history.PARENT_ENV] = run_id     # each tool's row names this run
    started = time.time()
    with test_history.capture() as printed:
        rc = run()
    if _RAN:
        failed = [f"{r[0]}: {r[3]}" for r in _RAN[-1] if r[1] == "FAIL"]
        os.environ.pop(test_history.PARENT_ENV)
        test_history.record("gui_regress", "PASS" if rc == 0 else "FAIL", rc=rc,
                            duration=time.time() - started, failures=failed,
                            summary=f"{len(_RAN[-1])} tools, {len(failed)} failed",
                            log_text="".join(printed), run_id=run_id, hints=False)
    return rc


def run():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-k", "--only", action="append", metavar="NAME",
                    help="run only these tools (repeatable); matches on the short name")
    ap.add_argument("--disk", default=None,
                    help="image to copy for each run (default: a FRESH image of this "
                         "build, made by tools/lib/fresh_disk.py -- not disk.img)")
    ap.add_argument("--in-place", action="store_true",
                    help="run in this checkout, locking it until the run ends, instead of in a copy "
                         "(tools/lib/snapshot.py)")
    ap.add_argument("--no-fresh", action="store_true",
                    help="copy disk.img as it is instead of a fresh image: what a "
                         "test or `make run` left on it reaches every tool")
    ap.add_argument("--timeout", type=int, default=600,
                    help="per-tool timeout in seconds (default: 600). This is a "
                         "HANG GUARD, not a budget: it wants a wide margin over "
                         "the slowest real tool, which is `files` at ~5min (it "
                         "drives real file operations through spawned children "
                         "and waits on each). At 360 it began failing HEALTHY "
                         "runs as that tool grew -- and a timed-out tool prints "
                         "NOTHING, so the symptom was zero checks and no clue "
                         "which one hung, the worst possible failure for a "
                         "guard. Re-check the margin whenever `files` grows. "
                         "It was 180 while the ceiling was "
                         "~41s; a guard with no margin fails healthy runs, which "
                         "is worse than no guard.")
    ap.add_argument("--logs", metavar="DIR",
                    help="write each tool's full output to DIR/<name>.log, and its "
                         "guest's whole kernel log to DIR/<name>.klog")
    ap.add_argument("--host", metavar="IP",
                    help="run against the BARE-METAL machine at this address "
                         "instead of QEMU guests (serial, one machine; see "
                         "tools/lib/remote_gui.py). local_info.txt has the addresses")
    ap.add_argument("--list", action="store_true", help="list the tools and exit")
    ap.add_argument("--race-delay", type=int, default=0, metavar="MS",
                    help="the race amplifier: every app's background results held back MS ms "
                         "(desktop.test_race_delay), so a test racing one fails every time")
    ap.add_argument("--repeat", type=int, default=1, metavar="N",
                    help="run each picked tool N times, each on its own guest -- a flake's "
                         "rate, measured (test_history.py --flaky)")
    ap.add_argument("--sleep-profile", metavar="DIR", default=None,
                    help="time every tool's time.sleep() calls by call site into DIR; "
                         "tools/lib/sleep_profile.py DIR ranks them")
    ap.add_argument("--kvm", action="store_true",
                    help="run the guests under KVM instead of TCG -- much "
                         "faster, and deliberately NOT the default: every "
                         "automated test here runs TCG, and the difference is "
                         "load-bearing (see tools/tests/manual/kvm_soak.py). Use it to "
                         "iterate, not to judge a release.")
    ap.add_argument("-j", "--jobs", type=int, default=DEFAULT_JOBS, metavar="N",
                    help=f"run N tools concurrently, each in its own VM slot "
                         f"(default: {DEFAULT_JOBS}). -j1 is the old serial "
                         f"behaviour, one VM at a time in slot 0.")
    ap.add_argument("--remote", metavar="HOST", default=None,
                    help=f"also run tools on this second Linux host (an ssh destination with "
                         f"QEMU; tools/lib/gui_remote.py), both hosts taking from one queue. "
                         f"Default: ${gui_remote.ENV}; 'none' turns it off. An unreachable or "
                         f"busy host leaves the run local")
    ap.add_argument("--remote-jobs", type=int, default=0, metavar="N",
                    help="guests at once on --remote (default: what -j defaults to "
                         "there, fewer if its /tmp is short)")
    ap.add_argument("--serve", action="store_true", help=argparse.SUPPRESS)
    ap.add_argument("--full", action="store_true",
                    help="run every picked tool, even one whose inputs are unchanged since "
                         "it last passed (tools/lib/fsdeps_cache.py); still records them")
    ap.add_argument("--first-slot", type=int, default=0, metavar="N",
                    help="lease VM slots from N upwards instead of 0 -- for a run "
                         "beside another checkout's tests, whose slots start at 0 "
                         "(the run lock is per checkout, the ports are not)")
    args = ap.parse_args()
    if not (args.list or args.host):
        # IN A COPY of the checkout, which so stays free to edit and build (tools/lib/snapshot.py).
        if args.in_place:
            os.environ[snapshot.IN_PLACE] = "1"
        snapshot.run_self("gui", ("--disk", "--logs", "--sleep-profile"), own_slots=args.first_slot > 0)

    if args.list:
        for name, script, what in TOOLS:
            print(f"  {name:<12} {script:<28} {what}")
        return 0

    picked = [t for t in TOOLS
              if not args.only or any(k in t[0] for k in args.only)]
    if not picked:
        print(f"gui_regress: nothing matched {args.only}")
        return 2
    # --repeat N: each tool N times, as tasks of their own ("name.2"), so
    # a flake is MEASURED as a rate (test_history.py --flaky reads them).
    if args.repeat > 1:
        rep = []
        for name, script, what in picked:
            for i in range(1, args.repeat + 1):
                rep.append((f"{name}.{i}", script, what))
                if name in EXTRA_VM_ARGS:
                    EXTRA_VM_ARGS[f"{name}.{i}"] = EXTRA_VM_ARGS[name]
                if name in COST_S:
                    COST_S[f"{name}.{i}"] = COST_S[name]
        picked = rep

    if args.logs:
        os.makedirs(args.logs, exist_ok=True)
    if args.race_delay > 0:
        os.environ["SAUNAOS_RACE_DELAY_MS"] = str(args.race_delay)
    # THE INPUT CACHE (tools/lib/fsdeps_cache.py) only for a plain run on
    # a fresh image: guest paths are hashed from the seed trees that image
    # is built from, and each flag below changes what a pass means.
    use_cache = not (args.disk or args.no_fresh or args.kvm or args.race_delay > 0
                     or args.repeat > 1 or args.sleep_profile or args.host or args.serve
                     or not fsdeps_cache.cache_dir())
    hook_lines = []
    if args.sleep_profile:
        global SLEEP_PROFILE
        SLEEP_PROFILE = os.path.abspath(args.sleep_profile)
        os.makedirs(SLEEP_PROFILE, exist_ok=True)
        hook_lines.append(f"import sleep_profile\nsleep_profile.install({SLEEP_PROFILE!r})\n")
    if use_cache:
        hook_lines.append("import hostdeps\nhostdeps.install()\n")
    if hook_lines:
        global HOOK_DIR
        HOOK_DIR = tempfile.mkdtemp(prefix="gui_regress_hook.")
        atexit.register(shutil.rmtree, HOOK_DIR, True)
        with open(os.path.join(HOOK_DIR, "sitecustomize.py"), "w") as f:
            f.write(f"import sys\nsys.path.insert(0, {os.path.join(HERE, 'lib')!r})\n"
                    + "".join(hook_lines))
    import tree_lock
    tree_lock.hold()   # the fresh disk and every tool read this build

    if args.serve:
        return serve(args)
    if args.host:
        return run_remote_suite(picked, args)

    # A FRESH IMAGE BY DEFAULT. `make iso` syncs disk.img rather than
    # reformatting it, so remembered window positions, a changed setting
    # or a stray launcher left by an earlier test or a `make run` reach
    # every copy -- four tools failed that way on 2026-09-30, and
    # predates.py agreed they were pre-existing because it boots the same
    # image. Twenty seconds buys a fixture that is the build and nothing
    # else (tools/lib/fresh_disk.py).
    if use_cache:
        global CACHE
        hasher = fsdeps_cache.Hasher()
        CACHE = {"key": fsdeps_cache.run_key(CACHE_BOOT_WORDS, hasher),
                 "hasher": hasher, "commit": fsdeps_cache.build_id()}
        so, why = kcover.build()      # once, before the tools' threads look for it
        if not so:
            print(f"gui_regress: no kernel coverage this run ({why}) -- "
                  f"every tool's entry keys on the whole kernel")
        if not args.full and not _cached(picked, False)[0]:
            # Nothing to boot: no image and no VM slots -- but the build is
            # still checked, or `make all` without `make iso` would match
            # the seed trees of the PREVIOUS build and pass on them.
            iso_guard.checked_env(medium="disk")
            return _run_pool(picked, args, None, None, 0, None)

    fresh_dir = None
    if args.disk is None and not args.no_fresh:
        fresh_dir = tempfile.mkdtemp(prefix="gui_regress_fresh.")
        atexit.register(shutil.rmtree, fresh_dir, True)   # every return path, not just the last
        disk = os.path.join(fresh_dir, "fresh.img")
        print("gui_regress: making a fresh image of this build (tools/lib/fresh_disk.py)")
        fresh_disk.make_fresh(disk)
        if CACHE:
            for word in CACHE_BOOT_WORDS:
                ok, why = install_grub.add_boot_word(disk, word)
                if not ok:
                    print(f"gui_regress: no input cache this run -- {why}")
                    CACHE = None
                    break
    else:
        disk = args.disk or "disk.img"
        disk = disk if os.path.isabs(disk) else os.path.join(REPO, disk)
        if not os.path.exists(disk):
            print(f"gui_regress: no {disk} -- run `make iso` first")
            return 2
        found = fresh_disk.drift(disk)
        if found:
            print("gui_regress: " + "\ngui_regress: ".join(fresh_disk.describe(disk, found)) + "\n")

    if shutil.which("qemu-system-x86_64") is None:
        print("gui_regress: qemu-system-x86_64 not on PATH")
        return 2

    # THE MEDIA CHECKED ONCE for the run, not at every guest's start: the
    # check walks the source tree (~5 s of CPU), and 150 starts paid it 150
    # times. A stale image still refuses here (iso_guard.checked_env()).
    os.environ.update(iso_guard.checked_env(
        medium=install_grub.boot_medium(disk, None, uefi=False)))

    lock, holder = acquire_run_lock()
    if lock is None:
        print(f"gui_regress: another run is already going (pid {holder}).\n"
              f"gui_regress: two suites share VM slot 0 upwards and would "
              f"kill each other's guests -- wait for it, or `kill {holder}`.")
        return 2

    jobs = max(1, min(args.jobs, len(picked)))
    jobs = space_guard(jobs, tempfile.gettempdir())
    if not jobs:
        return 2

    remote = None
    host = gui_remote.configured(args.remote)
    if host and SLEEP_PROFILE:
        print("gui_regress: --sleep-profile times this host's tools only -- not using " + host)
    elif host:
        remote = gui_remote.Remote(host, args.remote_jobs)
        if not remote.start(disk, args):
            remote = None
    clean = False
    try:
        rc = _run_pool(picked, args, disk, fresh_dir, jobs, remote)
        clean = True
        return rc
    finally:
        if remote:
            remote.finish(args.logs, clean)


def _cached(picked, full):
    """(tools to run, {name: entry} of those whose inputs are unchanged
    since they last passed, {name: why} of those that run) -- everything
    runs without the cache or with --full."""
    if not CACHE or full:
        return picked, {}, {}
    run, hits, why = [], {}, {}
    for t in picked:
        key = fsdeps_cache.tool_key(CACHE["key"], EXTRA_VM_ARGS.get(t[0], []))
        entries = fsdeps_cache.load(t[0])
        hit = fsdeps_cache.matching(entries, key, CACHE["hasher"])
        if hit:
            hits[t[0]] = hit
        else:
            run.append(t)
            why[t[0]] = fsdeps_cache.explain(entries, key, CACHE["hasher"])
    return run, hits, why


def _print_why(why):
    """Why each tool runs, grouped by its first changed input."""
    groups = {}
    for name, reason in sorted(why.items()):
        first, _, more = reason.partition(" (+")
        groups.setdefault(first, []).append(name + (f" (+{more}" if more else ""))
    print("gui_regress: why each runs (its first changed input; fsdeps_cache.py --why NAME --last after):")
    for first, names in sorted(groups.items(), key=lambda g: (-len(g[1]), g[0])):
        print(f"  {first}: {', '.join(names)}")


def _run_pool(picked, args, disk, fresh_dir, jobs, remote):
    rjobs = remote.jobs if remote else 0
    to_run, hits, why = _cached(picked, args.full)
    print(f"gui_regress: {len(to_run)} tool(s), each on its own copy of "
          f"{'a fresh image' if fresh_dir or not disk else os.path.basename(disk)}, {jobs} at a time"
          + (f" here and {rjobs} on {remote.host}" if rjobs else "")
          + (f"; {len(hits)} unchanged since they passed (--full runs them)" if hits else ""))
    if why:
        _print_why(why)
    print()

    # Each concurrent tool gets a VM slot, and the slot is what keeps
    # two of them from sharing a pidfile, a serial socket or a QMP port
    # (see vm.py's _apply_instance and run_one above).
    #
    # ONE WORKER THREAD PER SLOT, which runs its tools one after another,
    # so a slot is held for exactly as long as its VM exists. A slot once
    # derived from the tool's position in the list looked equivalent and
    # was not: with `-j4` and seven tools, task 4 also mapped to slot 0
    # while task 0 still ran there, and its `vm.py --instance 0 stop`
    # killed that VM -- the first tool died on a broken pipe, the fifth on
    # a screenshot never written, and neither pointed at the scheduling.
    #
    # ONE QUEUE, LONGEST FIRST (pick_order), TAKEN FROM BOTH ENDS: this
    # host's slots take from the long end and --remote's from the short
    # end, skipping LOCAL_ONLY tools -- the standard split for a fast and
    # a slow machine, since a long tool started on the slower host became
    # the run's tail (paint, 266 s there). A tool a dead session hands
    # back goes to the FRONT, for this host, and this host's workers wait
    # while any remote tool is still out, since one may yet come back.
    tasks = collections.deque(pick_order(to_run))
    cv = threading.Condition()
    out = queue.Queue()
    inflight = [0]                    # tools out on the remote host
    # Ctrl-C reaches only the main thread: without this, every worker
    # would go on taking tools from the queue.
    stopping = threading.Event()

    def is_local_only(name):
        return name in LOCAL_ONLY or name.rsplit(".", 1)[0] in LOCAL_ONLY

    def local_worker(slot):
        while True:
            with cv:
                while not tasks and inflight[0] and not stopping.is_set():
                    cv.wait()
                if not tasks or stopping.is_set():
                    return
                name, script, what = tasks.popleft()
            status, secs, summary = run_one(name, script, disk, args.timeout,
                                            args.logs, slot, args.kvm)
            out.put((name, what, f"slot {slot}", status, secs, summary))

    def remote_worker(slot):
        while True:
            with cv:
                t = next((t for t in reversed(tasks) if not is_local_only(t[0])), None)
                if t is None or stopping.is_set() or not remote.alive:
                    return
                tasks.remove(t)
                inflight[0] += 1
            name, script, what = t
            r = remote.run(name, script, slot, EXTRA_VM_ARGS.get(name, []), args.kvm)
            with cv:
                inflight[0] -= 1
                if r is None and not stopping.is_set():
                    tasks.appendleft(t)
                cv.notify_all()
            if r is None:
                if not remote.alive:
                    return
                continue
            where = f"{remote.host} {slot}"
            if r["rc"] is None:
                out.put((name, what, where, "SKIP", 0.0, r["summary"]))
                continue
            crashes = r.get("crashes") or []   # symbolized THERE, against that host's build of this commit
            _record_tool(script, r["rc"], r["secs"], r["summary"], r["out"], f"{remote.host} slot {slot}",
                         crashes)
            if crashes:
                CRASHES[name] = (status_of(r["rc"]), crashes)
            if CACHE and status_of(r["rc"]) == "FAIL":
                fsdeps_cache.forget(name)     # a remote pass records nothing: no input lists there
            out.put((name, what, where, status_of(r["rc"]), r["secs"], r["summary"]))

    workers = [threading.Thread(target=local_worker, args=(args.first_slot + s,), daemon=True)
               for s in range(jobs)]
    workers += [threading.Thread(target=remote_worker, args=(s,), daemon=True) for s in range(rjobs)]
    for w in workers:
        w.start()

    done = {}
    ran_on = {}
    for name, e in hits.items():
        done[name] = ("CACHED", 0.0, f"inputs unchanged since it passed at {e.get('commit', '?')}, "
                                     f"{e.get('when', '?')}: {e.get('summary', '')}")
        if args.logs:
            with open(os.path.join(args.logs, f"{name}.log"), "w") as f:
                f.write(f"# tool={name} NOT RUN: {done[name][2]}\n"
                        f"# tools/lib/fsdeps_cache.py --why {name}; --full runs it\n")
    try:
        # Printed the moment each tool finishes; the summary table below is
        # rebuilt in the original (dependency) order regardless.
        while len(done) < len(picked):
            try:
                name, what, slot, status, secs, summary = out.get(timeout=0.5)
            except queue.Empty:
                if not any(w.is_alive() for w in workers) and out.empty():
                    break
                continue
            print(f"=== {name}: {what}  [{slot}]\n"
                  f"    {status}  ({secs:.0f}s)  {summary}\n", end="\n")
            done[name] = (status, secs, summary)
            ran_on[name] = slot.split()[0] if rjobs and not slot.startswith("slot ") else ""
    except KeyboardInterrupt:
        with cv:
            stopping.set()
            cv.notify_all()
        raise

    results = [(name, *done[name]) for name, _s, _w in picked if name in done]
    _RAN.append(results)

    print("gui_regress: summary")
    for name, status, secs, summary in results:
        on = f"[{ran_on[name]}] " if ran_on.get(name) else ""
        print(f"  {status:<6} {name:<12} {secs:5.0f}s  {on}{summary}")

    report_skips(results)
    report_crashes()
    if args.repeat > 1:
        print("\ngui_regress: per tool, of %d runs each:" % args.repeat)
        tally = {}
        for name, status, _secs, _summary in results:
            base = name.rsplit(".", 1)[0]
            tally.setdefault(base, [0, 0])[status == "FAIL"] += 1
        for base, (ok, bad) in sorted(tally.items()):
            print(f"  {base:<14} {ok} passed, {bad} failed")
    if hits:
        print(f"\ngui_regress: {len(hits)} tool(s) not run, their inputs unchanged since "
              f"they passed (tools/lib/fsdeps_cache.py --why NAME; --full runs them)")
    failed = [r[0] for r in results if r[1] == "FAIL"]
    if failed:
        print(f"\ngui_regress: FAILED -- {', '.join(failed)}")
        if not args.logs:
            print("  re-run with --logs DIR to keep each tool's full output")
        return 1
    print("\n" + all_clear(results))
    return 0


if __name__ == "__main__":
    sys.exit(main())
