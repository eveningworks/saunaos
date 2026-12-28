#!/usr/bin/env python3
"""Build ONE program, send what differs to a running machine, and start it again.

    tools/t app_push calculator                 # the vm.py guest in slot 0
    tools/t app_push calculator --instance 2
    tools/t app_push calculator --host <asus-ip>   # a real machine, as remote.py reaches it
    tools/t app_push path/to/calculator.ui      # an edited copy of its window file
    tools/t app_push utils/echo                 # a command: sent, nothing to start

The edit-and-look loop without `make iso` and a boot (Yocto's `devtool
deploy-target`, then Android's `am start`). `make` builds the program and
the libraries it links; the program, its .ui files and those libraries are
compared with the machine's by SHA-256, and only what differs goes over,
checked again there before anything is replaced (remote.py's _push()).

THREE ENDINGS, by what the program is:
  - a program with windows: they are asked to close, the process is waited
    OUT, and it is started in the desktop. The wait is the trap -- a
    single-instance program started while its old process lives only raises
    the old window, and the edit looks like it did nothing;
  - one running with no window (a service, the compositor, the desktop
    shell): replaced on the disk, and the old build runs on until a
    restart -- `--restart` does it;
  - a command: replaced, and the next run is the new one.

A LIBRARY IS NEVER REPLACED UNDER RUNNING PROGRAMS (docs/conventions/
storage.md): when one differs, everything waits on the update list and the
machine restarts softly (`reboot --soft`, about a second in a guest), which
closes every program. `--no-restart` leaves that restart to you. The other
programs stay the builds they were, so a changed struct or signature in a
library header still wants `make iso`.

Not sent: the kernel, icons, settings and Start-menu entries.
"""
import argparse
import glob
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import port_guard  # noqa: E402
import remote  # noqa: E402
import strip_staged  # noqa: E402

REPO = toolpath.REPO
USERLAND = os.path.join(REPO, "userland")
LIB_DIR = os.path.join(REPO, "build/lib")
UI_DIR = "/usr/share/ui"   # UUI_BUILDER_DIR, userland/libs/ui/uui_builder.h
# Under /bin/wm and nothing to open by hand: the desktop's own parts, and what
# another program starts with something to show. Savers and wallpapers too.
PARTS = {"toywm", "deskshell", "desklets", "runask", "screentrial", "firstboot", "properties"}
GONE = (OSError, EOFError, TimeoutError)   # what a machine that is restarting raises


def say(text):
    print(f"app_push: {text}", flush=True)


# --- which program, and where it lives ------------------------------------

class Program:
    """One program of the tree. `stem` is its source under userland/ without
    the .c, which names the ELF the Makefile builds; `path` is where its
    `seed` recipe puts that on the machine."""

    def __init__(self, stem, path, ui=()):
        self.stem, self.path, self.ui = stem, path, list(ui)
        self.elf = f"build/userland/{stem}.elf"
        self.name = os.path.basename(path)
        self.opens = (path.startswith("/bin/wm/") and self.name not in PARTS
                      and not path.startswith(("/bin/wm/savers/", "/bin/wm/wallpapers/")))


def renames():
    """The Makefile's SEED_NAME_<stem> = NAME lines."""
    with open(os.path.join(REPO, "Makefile"), encoding="utf-8") as f:
        return dict(re.findall(r"^SEED_NAME_([\w/]+)\s*=\s*(\S+)", f.read(), re.M))


def programs():
    """Every program: the Makefile's USERLAND_PROGRAMS and staging, in Python."""
    named = renames()
    out = []
    for mk in (glob.glob(USERLAND + "/apps/*/*/component.mk") +
               glob.glob(USERLAND + "/apps/*/*/*/component.mk") +
               glob.glob(USERLAND + "/services/*/component.mk") +
               glob.glob(USERLAND + "/utils/*/component.mk")):
        d = os.path.dirname(mk)
        rel, name = os.path.relpath(d, USERLAND), os.path.basename(d)
        with open(mk, encoding="utf-8") as f:
            m = re.search(r"^INSTALL_AS\s*=\s*(\S+)", f.read(), re.M)
        installed = m.group(1) if m else name
        kind, _, below = rel.partition("/")
        folder = f"/bin/wm/{os.path.dirname(below)}" if kind == "apps" else "/bin"
        out.append(Program(f"{rel}/{name}", f"{folder}/{installed}",
                           sorted(glob.glob(d + "/*.ui"))))
    for src in (glob.glob(USERLAND + "/utils/*.c") +
                glob.glob(USERLAND + "/tests/**/*.c", recursive=True)):
        stem = os.path.relpath(src, USERLAND)[:-2]
        folder = "/tests" if stem.startswith("tests/") else "/bin"
        out.append(Program(stem, f"{folder}/{named.get(stem, os.path.basename(stem))}"))
    return sorted(out, key=lambda p: p.stem)


def find(arg, progs):
    """The one program `arg` names: its name on the machine, its source's
    name, or enough of the source's path (`utils/echo`) to be the only one."""
    want = re.sub(r"(^\.?/|^userland/|\.c$|/$)", "", arg)
    hits = [p for p in progs
            if want in (p.name, os.path.basename(p.stem), p.stem, os.path.dirname(p.stem))
            or p.stem.endswith("/" + want) or os.path.dirname(p.stem).endswith("/" + want)]
    if not hits:
        sys.exit(f"app_push: no program is called {arg}")
    if len(hits) > 1:
        sys.exit(f"app_push: {arg} is {len(hits)} programs -- say which: "
                 + ", ".join(p.stem for p in hits))
    return hits[0]


# --- the build's side -----------------------------------------------------

def build(prog):
    """`make` the program: its ELF pulls in the libraries it links. The test
    lock is make's to refuse."""
    t0 = time.monotonic()
    r = subprocess.run(["make", f"-j{os.cpu_count() or 4}", prog.elf], cwd=REPO,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    # What the compiler said, without the line per file.
    said = [ln for ln in r.stdout.splitlines() if not re.match(r"  [A-Z]+\s+build/", ln)]
    if r.returncode or "warning:" in r.stdout:
        print("\n".join(said), file=sys.stderr)
    if r.returncode:
        sys.exit("app_push: the build failed -- nothing was sent")
    say(f"built {prog.elf} in {time.monotonic() - t0:.1f} s")


def libraries(elf):
    """The /lib files a run of `elf` maps: its loader, and DT_NEEDED walked
    through the libraries themselves."""
    def dynamic(path):
        out = subprocess.run(["readelf", "-dlW", path], capture_output=True, text=True,
                             check=True).stdout
        return (re.findall(r"\(NEEDED\).*\[(.+?)\]", out) +
                [os.path.basename(p) for p in re.findall(r"interpreter: (/lib/\S+?)\]", out)])
    seen, todo = [], dynamic(elf)
    while todo:
        name = todo.pop(0)
        path = os.path.join(LIB_DIR, name)
        if name not in seen and os.path.isfile(path):
            seen.append(name)
            todo += dynamic(path)
    return seen


def digest(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def built_files(prog, ui, tmp):
    """[(local file, path on the machine, every digest that counts as the
    same)]. The program and libraries go WITHOUT debug information, as the
    image has them; a machine from a STRIP=0 build has them with it, which is
    not a difference."""
    out = []
    pairs = [(os.path.join(REPO, prog.elf), prog.path)]
    if prog.name == "dash":        # /bin/sh is a hard link to it, which a rename parts
        pairs.append((pairs[0][0], "/bin/sh"))
    pairs += [(os.path.join(LIB_DIR, n), f"/lib/{n}") for n in libraries(pairs[0][0])]
    for i, (built, path) in enumerate(pairs):
        copy = os.path.join(tmp, str(i))
        shutil.copyfile(built, copy)
        _p, rc, err = strip_staged.strip(copy)
        if rc:
            sys.exit(f"app_push: {built}: {err}")
        out.append((copy, path, {digest(copy), digest(built)}))
    out += [(u, f"{UI_DIR}/{os.path.basename(u)}", {digest(u)}) for u in ui]
    return out


# --- the machine's side ---------------------------------------------------

class Shell:
    """remote.Session's run(), over a DebugConsole -- the serial console of a
    guest, or the telnet session it becomes for a real machine."""

    def __init__(self, dbg):
        self.dbg = dbg

    def run(self, cmd, timeout=None):
        return (self.dbg.send(f"sh {cmd}", timeout) or "").splitlines()


def differing(shell, files, timeout):
    return [(local, path) for local, path, same in files
            if remote._sha256(shell, path, timeout) not in same]


def desktop(dbg):
    """"desktop", "greeter" (the login screen is the same compositor and
    answers as one) or None. Asked once: DebugConsole's JSON questions wait
    half a minute for a compositor a text boot never has."""
    m = re.search(r'"greeter":(true|false)', dbg.send("gui login") or "")
    return m and ("greeter" if m.group(1) == "true" else "desktop")


def running(dbg, prog):
    return {p["pid"] for p in dbg.processes_named(prog.name) if p["name"] == prog.name}


def windows_of(dbg, pids):
    return [w for w in dbg.windows() if w.get("client_pid") in pids]


def close_all(dbg, prog, pids, timeout):
    """Ask every window of `pids` to close, as its close button does, and wait
    until the PROCESSES are gone. By pid, not title: two Calculators share
    one. None, or why it did not end (an app may refuse, or ask first)."""
    # Highest z first: a close does not renumber the windows below it.
    for w in sorted(windows_of(dbg, pids), key=lambda w: -w["z"]):
        dbg.send(f"gui close {w['z']}")
    deadline = time.monotonic() + timeout
    while running(dbg, prog) & pids:
        if time.monotonic() > deadline:
            return ("a window did not close (did it ask something?)" if windows_of(dbg, pids)
                    else "its windows closed and the process runs on")
        time.sleep(0.2)
    return None


def soft_restart(dbg, shell, waiting, had_desktop, timeout):
    """`reboot --soft`, and wait until the machine HAS the staged files. The
    kernel takes the update list away and renames them into place between the
    old programs and the new, so the list gone and their digests right are the
    evidence: an old desktop cannot answer for the new one. True, or False
    having said so."""
    t0 = time.monotonic()
    try:
        dbg.send("sh reboot --soft", 5.0)
    except GONE:
        pass
    while time.monotonic() - t0 < timeout:
        try:
            if ("no such file" in (dbg.send(f"sh cat {remote.PENDING}") or "")
                    and not differing(shell, waiting, 15.0)
                    and (not had_desktop or desktop(dbg))):
                say(f"restarted in {time.monotonic() - t0:.1f} s")
                return True
        except GONE:
            if not dbg.reconnect(max(1.0, timeout - (time.monotonic() - t0))):
                break
        time.sleep(0.3)
    say(f"the machine did not come back with the new files within {timeout:.0f} s -- "
        "`dmesg` there says what the restart did")
    return False


def builder_lines(dbg, ui):
    """The kernel log's `uui_builder:` lines about this program's window
    files, stamps and all. From `dmesg`, not DebugConsole.logs(): a guest's
    log port has one reader, and it may be somebody else."""
    names = [os.path.basename(u) for u in ui]
    if not names:
        return []
    log = dbg.tsh("dmesg | grep uui_builder: | tail -n 30") or ""
    return [ln.strip() for ln in log.splitlines()
            if "uui_builder:" in ln and any(n in ln for n in names)]


def start(dbg, prog, ui, timeout):
    """Start it in the desktop and wait for a drawn window; the exit code."""
    before = set(builder_lines(dbg, ui))

    def said():
        return [ln[ln.index("uui_builder:"):] for ln in builder_lines(dbg, ui)
                if ln not in before]

    m = re.search(r"as pid (\d+)", dbg.send(f"gui spawn {prog.path}") or "")
    if not m:
        say(f"{prog.path} did not start")
        return 1
    pid = int(m.group(1))
    # THE VERDICT IS THE WINDOW, not the builder's load line: a file that
    # parses is logged as built before the program's lookups run, and a
    # name or type it lacks opens the builder's error window instead
    # (uui_builder_run_error(), app id `uierror`, which logs the error).
    deadline = time.monotonic() + timeout
    while True:
        wins = [w for w in windows_of(dbg, {pid}) if w.get("first_frame", {"w": 1})["w"] > 0]
        if wins:
            break
        ended = not any(p["pid"] == pid for p in dbg.processes())
        if ended or time.monotonic() > deadline:
            for ln in said():
                print(ln)
            say(f"pid {pid} " + ("ended without a window -- `dmesg` there says if it crashed"
                                 if ended else f"opened no window in {timeout:.0f} s"))
            return 1
        time.sleep(0.2)
    lines = said()
    for ln in lines:
        print(ln)
    if ui and not lines:
        say(f"it opened a window without reading {os.path.basename(ui[0])}")
        return 1
    say(f'"{wins[0]["title"]}" is up, pid {pid}')
    return 1 if wins[0].get("app_id") == "uierror" else 0


def push(dbg, tftp, prog, ui, args):
    host, port = tftp
    shell = Shell(dbg)
    if not remote._is_root(shell, args.timeout):
        say(remote.NOT_ROOT)
        return 1
    screen = desktop(dbg)
    old = running(dbg, prog)
    with tempfile.TemporaryDirectory(prefix="app_push_") as tmp:
        files = built_files(prog, ui, tmp)
        send = differing(shell, files, args.timeout)
        libs = [path for _l, path in send if path.startswith("/lib/")]
        if not send:
            # Started again all the same: a copy that refused to close last
            # time still runs the build before it.
            say("the machine already has this build")
        if args.restart and not send:
            send = [files[0][:2]]      # staged again: its landing shows the restart happened
        if send:
            remote._push(shell, host, port, send,
                         sorted({os.path.dirname(path) for _l, path in send}), [],
                         args.timeout, at_boot=args.restart or bool(libs))
            for local, path in send:
                say(f"{path}, {os.path.getsize(local)} bytes")
        if args.restart or libs:
            why = f"{', '.join(libs)} changed, and running programs have it mapped" if libs \
                else "--restart"
            if not args.restart and (args.no_restart or args.no_start):
                say(f"waiting for the next restart ({why}): `reboot --soft` there")
                return 0
            say(f"restarting everything above the kernel: {why}")
            sent = {path for _l, path in send}
            if not soft_restart(dbg, shell, [f for f in files if f[1] in sent], screen,
                                max(args.timeout, 120.0)):
                return 1
            if libs:
                say("the other programs are their old builds -- `make iso` if a library "
                    "header's struct or signature changed")
            old = set()
            screen = desktop(dbg)

    if not prog.opens:
        if old:
            say(f"pid {', '.join(map(str, sorted(old)))} runs on, on the build it started "
                "from (--restart restarts everything above the kernel)")
        return 0
    if args.no_start:
        return 0
    if screen != "desktop":
        say("nobody is signed in, so it was not started" if screen else
            "no desktop is running, so it was not started")
        return 0
    why = close_all(dbg, prog, old, args.timeout) if old else None
    if why:
        say(f"{why} -- not started again")
        return 1
    return start(dbg, prog, ui, args.timeout)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("program", help="its name (calculator), enough of its source's path "
                    "(utils/echo), or a .ui file's path")
    where = ap.add_mutually_exclusive_group()
    where.add_argument("--instance", type=int, default=0, metavar="N",
                       help="the vm.py slot the guest runs in (default 0)")
    where.add_argument("--host", help="a real machine, reached and signed in to as remote.py does")
    ap.add_argument("--no-build", action="store_true", help="send what build/ has")
    ap.add_argument("--no-start", action="store_true", help="send, and leave a running copy alone "
                    "(a library that changed then waits, as with --no-restart)")
    how = ap.add_mutually_exclusive_group()
    how.add_argument("--restart", action="store_true",
                     help="restart softly even when no library changed (a service, the compositor)")
    how.add_argument("--no-restart", action="store_true",
                     help="a library that changed waits for a restart you make")
    ap.add_argument("--timeout", type=float, default=20.0)
    args = ap.parse_args()

    progs = programs()
    if args.program.endswith(".ui"):
        if not os.path.isfile(args.program):
            sys.exit(f"app_push: no file {args.program}")
        base = os.path.basename(args.program)
        owner = [p for p in progs if any(os.path.basename(u) == base for u in p.ui)]
        if not owner:
            sys.exit(f"app_push: no program has a {base} beside its source")
        prog = owner[0]
        ui = [os.path.abspath(args.program) if os.path.basename(u) == base else u for u in prog.ui]
    else:
        prog = find(args.program, progs)
        ui = prog.ui
    if not args.no_build:
        build(prog)
    elif not os.path.isfile(os.path.join(REPO, prog.elf)):
        sys.exit(f"app_push: {prog.elf} is not built")

    # DebugConsole hands out the telnet console when this names a machine.
    if args.host:
        os.environ["SAUNAOS_REMOTE_HOST"] = args.host
        tftp = (args.host, remote.DEFAULT_TFTP_PORT)
    else:
        os.environ.pop("SAUNAOS_REMOTE_HOST", None)
        import vm
        os.chdir(REPO)                               # vm.py's sockets are relative
        slot = argparse.Namespace(instance=args.instance)
        vm._apply_instance(slot)
        if not vm._read_pid():
            sys.exit(f"app_push: no guest in slot {args.instance} (`tools/t vm start`; a `make "
                     "run` window has no port to push through)")
        if not vm._ensure_tftpd(args.timeout):
            sys.exit("app_push: could not start tftpd in the guest -- is networking up?")
        tftp = ("127.0.0.1", slot.tftp_port)
    from gui_debug import DebugConsole
    try:
        dbg = DebugConsole(os.path.join(REPO, port_guard.instance_sock(args.instance)))
        return push(dbg, tftp, prog, ui, args)
    except (*GONE, RuntimeError, ValueError) as e:   # ValueError: no JSON came back
        say(str(e) or type(e).__name__)
        return 1


if __name__ == "__main__":
    sys.exit(main())
