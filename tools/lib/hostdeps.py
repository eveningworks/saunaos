"""Every repository file a Python process read: a GUI tool's host inputs
(fsdeps_cache.py).

install() is called from the sitecustomize.py gui_regress puts on a
tool's PYTHONPATH, so it runs in the tool AND in every Python it starts
(vm.py, a helper). Each process writes DIR/<pid>.json at exit -- the
files under the repository it imported or opened for reading, relative
to it, a folder it listed as "folder/" -- and collect() unions them. An
audit hook (PEP 578) sees every open(), io.open_code() and os.open() with
the flags it was asked for, and every os.listdir(), os.scandir() and
glob.glob(). A non-Python program the tool starts is not seen.

A process that dies without running atexit writes nothing, and a tool
whose list is missing gets no cache entry: collect() answers None when
the TOOL's own process left no file.
"""

import glob
import json
import os
import sys

ENV = "SAUNAOS_HOSTDEPS_DIR"
REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

# Not inputs: images, sockets and logs a run makes, the VCS, caches.
_SKIP_PARTS = ("/.git/", "/__pycache__/", "/.trail/", "/.claude/")
_SKIP_SUFFIX = (".img", ".iso", ".pid", ".log", ".klog", ".serial", ".sock", ".pyc", ".lock")


def _volatile_listing(rel):
    """A folder whose NAMES change from run to run with nothing a tool reads changed: build/'s top
    (which outputs exist depends on which targets ran) and the scratch homes under build/hostui/root
    (private.<pid>). Every other listing, seed/'s and deeper build/'s included, is an input."""
    rel = rel.rstrip("/")
    return rel == "build" or rel == "build/hostui/root" or rel.startswith("build/hostui/root/")


def _wanted(path):
    if not path.startswith(REPO + "/"):
        return None
    rel = path[len(REPO) + 1:]
    # A top-level dot entry is a run's state, not an input: `.vm.N.*`, the
    # tree lock's holders (`.test-lock.d/`, listed by every tool), `.git`.
    if rel.startswith(".") or any(p in "/" + rel for p in _SKIP_PARTS) or rel.endswith(_SKIP_SUFFIX):
        return None
    return rel


def _from_import_machinery():
    f = sys._getframe(2)
    while f is not None:
        name = f.f_code.co_filename
        if name.endswith("toolpath.py") or "importlib" in name or name.startswith("<frozen"):
            return True
        f = f.f_back
    return False


def install(directory=None):
    """Records this process's reads into `directory` (default: $ENV); a
    no-op when neither is set."""
    directory = directory or os.environ.get(ENV)
    if not directory:
        return
    import atexit
    seen = set()
    dirs = set()

    def hook(event, args):
        if event in ("os.listdir", "os.scandir", "glob.glob") and args:
            # A folder listed is an input too: a file appearing in it
            # changes what the tool sees. Kept as "rel/".
            target = args[0]
            if event == "glob.glob":
                target = os.path.dirname(str(target)) or "."
            if isinstance(target, bytes):
                target = os.fsdecode(target)
            if isinstance(target, str):
                try:
                    rel = _wanted(os.path.abspath(target))
                except Exception:
                    rel = None
                # Where a module is LOOKED FOR is not data the tool reads:
                # the import system lists sys.path folders, toolpath.py
                # walks tools/ to build sys.path.
                # Nor is a listing whose names change from run to run (_volatile_listing()); a file
                # read there is still an input.
                if rel and not _volatile_listing(rel) and not _from_import_machinery():
                    dirs.add(rel.rstrip("/") + "/")
            return
        if event != "open" or not args:
            return
        path, mode, flags = (tuple(args) + (None, None))[:3]
        if isinstance(path, bytes):
            path = os.fsdecode(path)
        if not isinstance(path, str):
            return                       # a descriptor: its path was seen when it opened
        if isinstance(mode, str):
            if any(c in mode for c in "wax+"):
                return
        elif isinstance(flags, int) and flags & (os.O_WRONLY | os.O_RDWR | os.O_CREAT):
            return
        try:
            rel = _wanted(os.path.abspath(path))
        except Exception:
            return
        if rel:
            seen.add(rel)

    sys.addaudithook(hook)

    def dump():
        files = set(seen)
        for m in list(sys.modules.values()):
            f = getattr(m, "__file__", None)
            rel = _wanted(os.path.abspath(f)) if isinstance(f, str) else None
            if rel and os.path.isfile(os.path.join(REPO, rel)):
                files.add(rel)
        if sys.argv and sys.argv[0]:
            rel = _wanted(os.path.abspath(sys.argv[0]))
            if rel:
                files.add(rel)
        files = sorted(f for f in files if os.path.isfile(os.path.join(REPO, f)))
        files += sorted(d for d in dirs if os.path.isdir(os.path.join(REPO, d)))
        try:
            os.makedirs(directory, exist_ok=True)
            with open(os.path.join(directory, f"{os.getpid()}.json"), "w") as fh:
                json.dump({"argv0": sys.argv[0] if sys.argv else "", "files": files}, fh)
        except OSError:
            pass

    atexit.register(dump)


def collect(directory, script_rel):
    """The union of every process's reads, or None when the tool's own
    process (argv[0] == `script_rel`) left no list."""
    files, own = set(), False
    for p in glob.glob(os.path.join(directory, "*.json")):
        try:
            with open(p) as fh:
                doc = json.load(fh)
        except (OSError, ValueError):
            continue
        a0 = doc.get("argv0") or ""
        if a0 and _wanted(os.path.abspath(os.path.join(REPO, a0))) == script_rel:
            own = True
        files.update(doc.get("files", []))
    return sorted(files) if own else None
