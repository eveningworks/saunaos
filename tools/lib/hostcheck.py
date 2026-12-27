"""The build half every `*_hostcheck.py` had written for itself.

A host check compiles SaunaOS source with the HOST's gcc beside a small C
driver, and compares what it computes against a foreign implementation.
Its positive control patches a COPY of the source, never the checked-in
file. Those three steps -- write the driver, stage the sources with the
control's edits, compile -- are the part that did not differ between the
tools; what they compare and how stays in each tool.

    import hostcheck
    drv = hostcheck.write(tmp, "driver.c", DRIVER)
    src = hostcheck.stage(tmp, "userland/libs/base/utween.c",
                          edits=[(CURVE, LINEAR)], apply=args.positive_control,
                          tool="utween_hostcheck")
    exe = hostcheck.compile(tmp, "utween_host", [src, drv], includes=[tmp])

A control's `before` text that is no longer in the source STOPS the run:
a control that silently patched nothing would report a working check as
able to fail when it had never been given the chance.

A TOOL WITH MANY CONTROLS builds once and relinks per control, and runs its
controls side by side (`dos16_hostcheck.py` is the worked example):

    objs = hostcheck.compile_objects(base + "/obj", srcs, flags, includes)
    # per control: the one source it edits compiled again, the rest kept
    exe = hostcheck.link(tmp, "drv", [o for o in objs if not edited(o)] + mine, flags)
    for ok, result, out in hostcheck.run_parallel(one_control, controls): ...
"""
import concurrent.futures
import contextlib
import glob
import io
import multiprocessing
import os
import shutil
import subprocess
import sys

import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
ROOT = toolpath.REPO
STRICT = ("-O2", "-Wall", "-Wextra", "-Werror")


def write(tmp, name, text):
    path = os.path.join(tmp, name)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as fh:
        fh.write(text)
    return path


def stage(tmp, rel, dest=None, edits=(), apply=False, tool="hostcheck"):
    """Copy the repo file `rel` into `tmp` (as `dest`, default its base
    name), applying each (before, after) edit once when `apply`."""
    dst = os.path.join(tmp, dest or os.path.basename(rel))
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if not apply or not edits:
        shutil.copy(os.path.join(ROOT, rel), dst)
        return dst
    with open(os.path.join(ROOT, rel)) as fh:
        body = fh.read()
    for before, after in edits:
        if before not in body:
            sys.exit(f"{tool}: the positive control cannot find {before!r} in {rel} "
                     "-- the code moved, fix the control")
        body = body.replace(before, after, 1)
    with open(dst, "w") as fh:
        fh.write(body)
    return dst


def stale_controls(controls):
    """The (name, repo path, before) positive controls whose `before` is not in the file exactly ONCE, a line
    each: gone, the control breaks nothing; twice, stage() breaks the first, which may not be the copy
    the check runs. A check calls it in its ordinary run: nothing runs every control."""
    out, text = [], {}
    for name, rel, before in controls:
        if rel not in text:
            with open(os.path.join(ROOT, rel)) as fh:
                text[rel] = fh.read()
        n = text[rel].count(before)
        if n != 1:
            out.append(f"the control {name!r} finds its code {n} times in {rel}, not once -- the code moved, fix the control")
    return out


def kappend(tmp):
    """k_append() (kernel/lib/kappend.c) over the host's vsnprintf: (sources to compile, directory to
    -I), with base/uappend.c's growing text."""
    inc = os.path.join(tmp, "kappend_inc")
    write(inc, "kfmt.h", "#include <stdio.h>\n#define k_vsnprintf(o, c, f, a) ((size_t)vsnprintf(o, c, f, a))\n"
                         "#define k_memcpy memcpy\n")
    stage(inc, "kernel/include/api/kappend.h")
    return [stage(tmp, "kernel/lib/kappend.c", dest="kappend_src/kappend.c"),
            stage(tmp, "userland/libs/base/uappend.c", dest="kappend_src/uappend.c")], inc


def compile(tmp, name, sources, flags=STRICT, includes=(), tool="hostcheck", libs=()):
    """gcc the sources into tmp/name, linking `libs` (["m"] for -lm) after them; stops with gcc's
    errors on failure."""
    exe = os.path.join(tmp, name)
    cmd = ["gcc", *flags, *(f"-I{i}" for i in includes), "-o", exe, *sources, *(f"-l{lib}" for lib in libs)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"{tool}: compile of {name} failed:\n{r.stderr}")
    return exe


def jobs():
    """How many workers to run side by side: the host's threads."""
    return os.cpu_count() or 4


def cores():
    """The host's real cores, for work that fills its caches: two sanitized emulators on one core's two
    threads finish later than one after the other."""
    seen = set()
    for cpu in glob.glob("/sys/devices/system/cpu/cpu[0-9]*/topology/thread_siblings_list"):
        with open(cpu) as fh:
            seen.add(fh.read())
    return min(len(seen), jobs()) or jobs()


def object_of(objdir, source):
    """Where compile_objects() puts `source`'s object."""
    return os.path.join(objdir, os.path.splitext(os.path.basename(source))[0] + ".o")


def compile_objects(objdir, sources, flags=STRICT, includes=(), tool="hostcheck"):
    """gcc -c each source into objdir, in parallel; their objects, in the sources' order. Stops with
    gcc's errors on a failure, as compile() does. Sources must have distinct base names."""
    os.makedirs(objdir, exist_ok=True)

    def one(src):
        obj = object_of(objdir, src)
        cmd = ["gcc", *flags, *(f"-I{i}" for i in includes), "-c", "-o", obj, src]
        return obj, subprocess.run(cmd, capture_output=True, text=True)

    with concurrent.futures.ThreadPoolExecutor(jobs()) as pool:
        done = list(pool.map(one, sources))
    for (obj, r), src in zip(done, sources):
        if r.returncode != 0:
            sys.exit(f"{tool}: compile of {os.path.basename(src)} failed:\n{r.stderr}")
    return [obj for obj, _ in done]


def link(tmp, name, objects, flags=STRICT, tool="hostcheck", libs=()):
    """The objects linked into tmp/name with the flags they were compiled with (a sanitizer's runtime
    comes in only so); stops with the linker's errors on failure."""
    exe = os.path.join(tmp, name)
    cmd = ["gcc", *flags, "-o", exe, *objects, *(f"-l{lib}" for lib in libs)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"{tool}: link of {name} failed:\n{r.stderr}")
    return exe


def _call(task):
    fn, item = task
    out = io.StringIO()
    try:
        with contextlib.redirect_stdout(out):
            return True, fn(item), out.getvalue()
    except SystemExit as e:                 # stage()'s moved control, compile()'s errors
        return False, str(e.code if e.code is not None else ""), out.getvalue()
    except Exception as e:                  # noqa: BLE001 -- reported against its item, the rest run on
        return False, f"{type(e).__name__}: {e}", out.getvalue()


def run_parallel(fn, items, workers=None):
    """fn(item) for each item in worker PROCESSES, `workers` (default jobs()) at a time: a list of
    (ok, result, printed) in the items' order -- ok False with the message for one that exited or
    raised, `printed` what it wrote to stdout (stderr is not kept apart). fn and the items must
    pickle (module-level functions); the workers are forked, so they see the caller's state."""
    items = list(items)
    if not items:
        return []
    sys.stdout.flush()                      # or each forked worker prints the caller's buffer again
    sys.stderr.flush()
    ctx = multiprocessing.get_context("fork")
    with ctx.Pool(min(workers or jobs(), len(items))) as pool:
        return pool.map(_call, [(fn, it) for it in items], chunksize=1)
