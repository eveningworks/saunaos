#!/usr/bin/env python3
"""/bin/update end to end: fetch, verify, install live, and stage for boot.

WHAT IT PROVES, each against an INDEPENDENT reader (`sum`, `cat`,
`dmesg`) rather than update's own report:

  1. A fresh copy of disk.img is up to date against its own build.
  2. A damaged binary and a missing document are both found -- the
     second as NEW -- and installed in place: `sum` then agrees with the
     manifest's crc32.
  2b. A folder that ships EMPTY (`# dir` in the manifest) and is missing
     here is made by the next update.
  3. A file the SERVER corrupts in transit is refused, and the machine is
     left exactly as it was: the old file, and no `.upd` behind.
  4. A damaged LIBRARY is not replaced under the running system: it is
     staged, listed in /var/lib/update/pending, and the file on disk is
     unchanged -- until the next boot, whose kernel applies it
     ("update: applied 1 staged file") before init starts.
  4b. A SOFT RESTART puts a staged library in without restarting the
     machine (`reboot --soft`, INITCTL_SOFT_RESTART): the kernel applies
     the list, init starts again -- and QEMU, run with -no-reboot, is
     still running, which a real restart would have ended.
  5. `update --server` persists the address and records it as recent.
 10. CHANNELS, from a server that lists them (GET /channels): an address
     from before the list (".../stable") is split into the server and its
     channel; `--channels` lists them with the internal Dev; a channel
     whose build is OLDER than the machine's is not installed until
     `--go-back` says so, and then `sum` reads the older file; an unknown
     channel is refused.
  7. STALE FILES: a manifest that stops listing a file removes it, once
     a record of the previous manifest exists -- unless it was edited
     here, which keeps it. A stale LIBRARY waits for the boot like a
     changed one ("-/lib/..." in the pending list).
  9. /etc, dpkg's conffile rule: a shipped change to an /etc file the
     machine already has REPLACES it while it is still what the last
     update shipped, and an EDITED one is kept -- the new version lands
     in /var/lib/update/new/<path> instead. One REMOVED here -- a service
     `service disable`d -- is not reinstalled, and `service enable` can
     still bring it back (every descriptor ships in /usr/share/services).
  0. THE FIRST UPDATE of a machine fresh from its image, which has applied
     no manifest but carries a record of its /etc files: one nobody edited
     is replaced, an edited one kept, a service disabled stays so, and
     /etc/os-release is always the build's.
  12. A SERVER THAT GOES SILENT after promising a body fails the run in
     under a minute instead of hanging it.
  11. A HOSTILE PATH: a manifest line whose path holds an encoded newline
     (`/lib/x%0A-<file>`) must not reach the pending list as a second,
     `-` line -- after the boot that applies the set, <file> still exists.
  8. RELEASE NOTES: `update --check` prints the notes NEWER than this
     machine's build and none older -- cut first at the commit the guest
     was compiled from, then, once an install has recorded a manifest
     with a different `# commit`, at the RECORD's commit instead.
  6. THE KERNEL, served as a copy of this build's with one boot message
     changed so the new one can be told from the old: on the stock image,
     whose GRUB has `set timeout=0`, the update is REFUSED whole and
     /boot is untouched; with the timeout raised on the HOST (mtools, as
     fat32_test.py does) it installs, keeps `kernel.old`, and the next
     boot prints the changed message. Skipped without mtools.

**IT NEVER LEAVES THIS MACHINE.** The server is tools/dev/update_server.py's
own handler, run in this process on an ephemeral loopback port and
reached through SLIRP's 10.0.2.2.

    python3 tools/tests/sweep/update_test.py
    python3 tools/tests/sweep/update_test.py --positive-control

THE POSITIVE CONTROL serves the file UNCORRUPTED in check 3 while still
expecting a refusal, so a run where verification is not happening shows
up as a pass that should have been a failure.
"""

# tools/dev/update_server.py's handler in-process on a loopback port: two
# guests (the second is the boot that applies a staged library).
RUNNER = {"covers": "/bin/update: verify, install, stage for boot", "parallel": True}

import argparse
import gzip
import http.server
import os
import re
import shutil
import socket
import sys
import tempfile
import threading
import time
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
HERE = toolpath.TOOLS
ROOT = os.path.dirname(HERE)

from net_test import launch, kill  # noqa: E402
from fat32_test import esp_window, mtools_at, mrun  # noqa: E402
import update_server  # noqa: E402
from harness import Results, copy_disk  # noqa: E402

GATEWAY = "10.0.2.2"
# A message every boot prints, and a same-length twin: a kernel carrying
# the twin is a different kernel that boots identically and says so.
BOOT_MSG = b"SaunaOS: kernel heap initialized"
TWIN_MSG = b"SaunaOS: KERNEL heap initialized"


Check = Results


class Server:
    """update_server's handler, on a port the OS picks, with a switch
    that flips one byte of one file on its way out."""

    def __init__(self):
        self.manifest = update_server.Manifest(os.path.join(ROOT, "seed", "sync"))
        self.tamper = None
        self.hide = set()      # paths the served manifest leaves out
        self.notes = None      # a notes file to serve instead of the build's own
        self.commit = None     # a `# commit` to claim instead of the build's own
        self.replace = {}      # path -> bytes: a "new release" of that file
        self.extra = {}        # QUOTED path -> bytes: lines a hostile server adds
        base = update_server.make_handler({"": self.manifest})
        outer = self

        class Handler(base):
            def log_message(self, *a):
                pass

            def _say(self, *a):
                pass

            def do_GET(self):
                if outer.notes is not None and self.path == "/notes":
                    self._send(200, outer.notes.encode(), "text/plain")
                    return
                if (outer.hide or outer.commit or outer.replace or outer.extra) and self.path == "/manifest":
                    text, _ = outer.manifest.build()
                    keep = [ln for ln in text.splitlines()
                            if len(ln.split(" ")) < 3 or ln.split(" ")[2] not in outer.hide]
                    for path, body in outer.replace.items():
                        keep = [" ".join([str(zlib.crc32(body)), str(len(body))] + f[2:])
                                if len(f) >= 3 and f[2] == path else ln
                                for ln, f in ((ln, ln.split(" ")) for ln in keep)]
                    if outer.commit:
                        keep = [f"# commit {outer.commit}" if ln.startswith("# commit ") else ln
                                for ln in keep]
                    keep += [f"{zlib.crc32(b)} {len(b)} {q}" for q, b in outer.extra.items()]
                    self._send(200, ("\n".join(keep) + "\n").encode(), "text/plain")
                    return
                if self.path.startswith("/files") and self.path[6:] in outer.extra:
                    self._send(200, outer.extra[self.path[6:]], "application/octet-stream")
                    return
                if self.path.startswith("/files") and self.path[6:] in outer.replace:
                    self._send(200, outer.replace[self.path[6:]], "application/octet-stream")
                    return
                if outer.tamper and self.path == "/files" + outer.tamper:
                    _, files = outer.manifest.build()
                    with open(files[outer.tamper], "rb") as fh:
                        body = bytearray(fh.read())
                    body[len(body) // 2] ^= 0x55
                    self._send(200, bytes(body), "application/octet-stream")
                    return
                super().do_GET()

        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.port = self.srv.server_address[1]
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def crc(self, path):
        text, _ = self.manifest.build()
        for line in text.splitlines():
            f = line.split(" ")
            if len(f) >= 3 and f[2] == path:
                return int(f[0])
        return None


class Older:
    """A channel whose build is OLDER than the guest's: version 0.5.0, and
    one file different, so going back has something to install."""

    PATH = "/usr/share/doc/cmd/update.md"
    BODY = b"# update\n\nThe page as 0.5.0 shipped it.\n"

    def __init__(self, inner, tmp):
        self.inner = inner
        self.file = os.path.join(tmp, "older-update.md")
        with open(self.file, "wb") as fh:
            fh.write(self.BODY)

    def snapshot(self):
        text, files = self.inner.snapshot()
        out = []
        for ln in text.splitlines():
            f = ln.split(" ")
            if ln.startswith("# version "):
                ln = "# version 0.5.0"
            elif len(f) >= 3 and f[2] == self.PATH:
                ln = " ".join([str(zlib.crc32(self.BODY)), str(len(self.BODY))] + f[2:])
            out.append(ln)
        files = dict(files)
        files[self.PATH] = self.file
        return "\n".join(out) + "\n", files

    def notes(self):
        return None


def channel_server(manifest, tmp):
    """update_server's three channels, as the service serves them."""
    sources = {"dev": manifest, "main": manifest, "release": Older(manifest, tmp)}
    prefixes = {f"/{k}": v for k, v in sources.items()}
    prefixes["/stable"] = manifest
    base = update_server.make_handler(prefixes, default="main", declared=sources)

    class Handler(base):
        def log_message(self, *a):
            pass

        def _say(self, *a):
            pass

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv


class Stall:
    """Accepts, answers headers promising 100 bytes, then says nothing."""

    def __init__(self):
        self.s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(("127.0.0.1", 0))
        self.s.listen(4)
        self.port = self.s.getsockname()[1]
        self.held = []
        self.done = threading.Event()
        threading.Thread(target=self._run, daemon=True).start()

    def _run(self):
        self.s.settimeout(0.5)
        while not self.done.is_set():
            try:
                conn, _ = self.s.accept()
            except OSError:
                continue
            conn.recv(4096)
            conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n")
            self.held.append(conn)   # open, silent

    def stop(self):
        self.done.set()
        for c in self.held:
            c.close()
        self.s.close()


def channel_checks(c, sh, srv, tmp):
    chs = channel_server(srv.manifest, tmp)
    base = f"http://{GATEWAY}:{chs.server_address[1]}"
    try:
        sh.run(f"update --server {base}/stable")
        out = sh.run("update --channels", timeout=120)
        c.ok("an address naming /stable is split into the server and its channel",
             "* main" in out and re.search(rf"server={re.escape(base)}\s", sh.run("cat /etc/update.conf") + "\n"),
             out.strip()[-300:])
        c.ok("...and the setting names the channel", "main" in sh.run("update --channel"))
        c.ok("--channels lists all three, Dev marked internal (a -dev build)",
             "release" in out and "dev" in out and "[internal]" in out and "[default]" in out,
             out.strip()[-300:])
        before = summed(sh, Older.PATH)
        out = sh.run("update --channel release")
        c.ok("--channel release is taken", "channel is now release" in out, out.strip()[-120:])
        out = sh.run("update -y -vv", timeout=600)
        c.ok("a channel BEHIND the machine is not installed", "older than this machine" in out
             and summed(sh, Older.PATH) == before, out.strip()[-300:])
        out = sh.run("update -y -vv --go-back", timeout=600)
        c.ok("--go-back installs the older build",
             summed(sh, Older.PATH) == (zlib.crc32(Older.BODY), len(Older.BODY)), out.strip()[-300:])
        out = sh.run("update --channel nosuch")
        c.ok("an unknown channel is refused", "no channel nosuch" in out, out.strip()[-120:])
        sh.run("update --channel main")
        out = sh.run("update -y -vv", timeout=600)
        c.ok("back on main, the newer file returns", summed(sh, Older.PATH) == before,
             out.strip()[-300:])
    finally:
        chs.shutdown()


def patched_kernel(tmp):
    with open(os.path.join(ROOT, "build", "kernel.bin"), "rb") as fh:
        data = fh.read()
    if data.count(BOOT_MSG) != 1:
        return None
    out = os.path.join(tmp, "kernel.twin")
    with open(out, "wb") as fh:
        fh.write(data.replace(BOOT_MSG, TWIN_MSG))
    # GZIPPED TOO: an image whose GRUB records gzio (core.modules) takes
    # only the kernel-gz line, and with the ELF alone it compared nothing.
    with open(out + ".gz", "wb") as fh:
        fh.write(gzip.compress(data.replace(BOOT_MSG, TWIN_MSG)))
    return out


def raise_grub_timeout(disk):
    """`set timeout=0` -> 1 in the image's grub.cfg, from the host."""
    start, _ = esp_window(disk)
    at = mtools_at(disk, start)
    r = mrun(["mtype", "-i", at, "::/grub/grub.cfg"])
    if r.returncode or "set timeout=0" not in r.stdout:
        return False
    local = disk + ".grub.cfg"
    with open(local, "w") as fh:
        fh.write(r.stdout.replace("set timeout=0", "set timeout=1"))
    return mrun(["mcopy", "-o", "-i", at, local, "::/grub/grub.cfg"]).returncode == 0


def kernel_checks(c, sh, pidfile, disk, tmp, srv, url):
    twin = patched_kernel(tmp)
    if not c.ok("a twin kernel can be made (one boot message changed)", twin):
        return sh, pidfile
    srv.manifest.kernel_elf, srv.manifest.kernel_media = twin, twin + ".gz"
    before = summed(sh, "/boot/kernel.bin")
    out = sh.run(f"update -y -vv --from {url}", timeout=600)
    c.ok("with no GRUB menu a kernel update is refused whole",
         "cannot update" in out and "nothing" in out.lower(), out.strip()[-200:])
    c.ok("...and /boot/kernel.bin is untouched",
         before is not None and summed(sh, "/boot/kernel.bin") == before)

    sh.run("sync")
    kill(pidfile)
    c.ok("the image's GRUB timeout can be raised from the host", raise_grub_timeout(disk))
    sh, pidfile = launch(disk, tmp, "upd3", "e1000")
    out = sh.run(f"update -y -vv --from {url}", timeout=600)
    c.ok("with a menu the kernel installs", "kernel: installed" in out, out.strip()[-200:])
    c.ok("...keeping the running one as kernel.old", "kernel.old" in sh.run("ls /boot"))
    sh.run("sync")
    kill(pidfile)
    sh, pidfile = launch(disk, tmp, "upd4", "e1000")
    c.ok("the next boot runs the NEW kernel",
         TWIN_MSG.decode() in sh.run("dmesg"))
    out = sh.run(f"update -vv --from {url} --check", timeout=600)
    c.ok("...and is up to date against it", "up to date" in out, out.strip()[-300:])
    return sh, pidfile


def first_update_checks(c, disk_src, tmp, srv, url):
    """THE FIRST UPDATE OF A MACHINE FRESH FROM ITS IMAGE, which has applied
    no manifest: a guest of its own, since any later update -- a check that
    finds nothing to do included -- writes the record this is about."""
    disk = os.path.join(tmp, "first.img")
    copy_disk(disk_src, disk)
    sh, pidfile = launch(disk, tmp, "upd0", "e1000")
    try:
        shells, edited, osr = "/etc/shells", "/etc/environment", "/etc/os-release"
        body = {p: sh.run(f"cat {p}").replace("\r", "").strip().encode() + b"\n# release two\n"
                for p in (shells, edited, osr)}
        sh.run(f"truncate -s 7 {edited}")
        sh.run(f"truncate -s 9 {osr}")
        sh.run("service disable automountd")
        srv.replace = body
        out = sh.run(f"update -y -vv --from {url}", timeout=600)
        got = {p: summed(sh, p) for p in body}
        c.ok("the FIRST update replaces an /etc file nobody edited",
             got[shells] and got[shells][0] == zlib.crc32(body[shells]), f"{got} {out[-300:]}")
        c.ok("...keeps one edited before it", got[edited] and got[edited][1] == 7
             and f"{edited}: changed on this machine -- kept" in out, f"{got} {out[-300:]}")
        c.ok("...leaves a service disabled before it disabled",
             summed(sh, "/etc/services.d/automountd") is None, out[-300:])
        c.ok("...and replaces /etc/os-release whatever it held: it is the build's name",
             got[osr] and got[osr][0] == zlib.crc32(body[osr]), f"{got} {out[-300:]}")
    finally:
        srv.replace = {}
        kill(pidfile)


def summed(sh, path):
    """(crc, size) as the guest's own /bin/sum reads it, or None."""
    for line in sh.run(f"sum {path}").splitlines():
        f = line.split()
        if len(f) == 3 and f[2] == path and f[0].isdigit():
            return int(f[0]), int(f[1])
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__)
    ap.add_argument("--keep", action="store_true", help="leave the guest running")
    ap.add_argument("--positive-control", action="store_true",
                    help="serve check 3's file intact and still expect a refusal")
    args = ap.parse_args()

    disk_src = os.path.join(ROOT, "disk.img")
    if not os.path.exists(disk_src):
        print("update_test: SKIP -- no disk.img; run `make iso` first")
        return 0
    why = update_server._stale_reason(os.path.join(ROOT, "seed", "sync"))
    if why:
        print(f"update_test: FAIL -- the staging tree is stale ({why}); run `make iso`")
        return 1

    c = Check()
    tmp = tempfile.mkdtemp(prefix="update_test.")
    pidfile = None
    srv = Server()
    url = f"http://{GATEWAY}:{srv.port}"
    try:
        first_update_checks(c, disk_src, tmp, srv, url)
        disk = os.path.join(tmp, "update.img")
        copy_disk(disk_src, disk)
        print("update_test: booting")
        sh, pidfile = launch(disk, tmp, "upd", "e1000")

        # 1. a fresh image is its own build
        out = sh.run(f"update -vv --from {url} --check", timeout=600)
        c.ok("a fresh disk.img is up to date against its own build", "up to date" in out,
             out.strip()[-160:])

        # 2. found, then installed in place
        doc = "/usr/share/doc/guide/kernel.md"
        sh.run("truncate -s 100 /bin/hello")
        sh.run(f"rm {doc}")
        out = sh.run(f"update -vv --from {url} --check", timeout=600)
        c.ok("--check lists a damaged binary", "/bin/hello" in out, out.strip()[-200:])
        c.ok("...and a missing file, as new", doc in out and " new" in out, out.strip()[-200:])
        # NO TERMINAL, NO -y: refused, nothing installed -- and the default
        # run shows the summary, not the engine's log lines. The debug
        # console's `sh` runs a program ON the console, a terminal, and has
        # no `>`, so tosh sends stdout to a file to take the terminal away.
        sh.run(f'tosh -c "update --from {url} > /tmp/upd.out"', timeout=600)
        out = sh.run("cat /tmp/upd.out")
        c.ok("with no terminal and no -y, nothing is installed",
             "no terminal to ask -- add -y" in out and (summed(sh, "/bin/hello") or (0, 0))[1] == 100,
             out.strip()[-200:])
        c.ok("...and the default run shows a summary, not the log",
             "Checking for updates... done" in out and "2 files to download" in out
             and "compared " not in out, out.strip()[-300:])
        out = sh.run(f"update -vvv --from {url} --check", timeout=600)
        c.ok("-vvv adds each request and each file found different",
             "GET " in out and "/manifest -> 200" in out and "/bin/hello: here 100 bytes" in out,
             out.strip()[-300:])
        out = sh.run(f"update -y -vv --from {url}", timeout=600)
        c.ok("update installs both in place, no restart", "2 files updated" in out,
             out.strip()[-200:])
        for path in ("/bin/hello", doc):
            got = summed(sh, path)
            c.ok(f"sum agrees with the manifest for {path}",
                 got is not None and got[0] == srv.crc(path), f"sum {got} manifest {srv.crc(path)}")

        # 2b. a folder that ships EMPTY has no file line to bring it
        gone = "/etc/win16"
        head = [ln for ln in update_server.Manifest(os.path.join(ROOT, "seed", "sync"))
                .build()[0].splitlines() if ln.startswith("# dir ")]
        c.ok("the manifest lists the folders that ship empty, none of a home's",
             f"# dir {gone}" in head and not any("/home" in ln for ln in head), head)
        sh.run(f"rm -r {gone}")
        c.ok("the empty folder is gone before the update", "no such" in sh.run(f"ls {gone}").lower())
        sh.run("truncate -s 100 /bin/hello")
        out = sh.run(f"update -y -vv --from {url}", timeout=600)
        c.ok("an update makes a folder that ships empty",
             f"{gone}: folder made" in out and "no such" not in sh.run(f"ls {gone}").lower(),
             out.strip()[-300:])

        # 3. a corrupted transfer changes nothing
        sh.run("truncate -s 100 /bin/hello")
        srv.tamper = None if args.positive_control else "/bin/hello"
        out = sh.run(f"update -y -vv --from {url}", timeout=600)
        srv.tamper = None
        c.ok("a file corrupted in transit is refused",
             "crc32 does not match" in out and "nothing was changed" in out, out.strip()[-200:])
        got = summed(sh, "/bin/hello")
        c.ok("...and the damaged file is left as it was", got is not None and got[1] == 100,
             f"sum {got}")
        c.ok("...with no staged copy behind", "hello.upd" not in sh.run("ls /bin"))

        # 4. a library waits for the boot
        sh.run(f"update -y -vv --from {url}", timeout=600)   # put /bin/hello back first
        sh.run("truncate -s 100 /lib/libhello.so")
        out = sh.run(f"update -y -vv --from {url}", timeout=600)
        c.ok("a library is staged for the next boot, not replaced",
             "staged" in out and "restart" in out, out.strip()[-200:])
        c.ok("...listed in /var/lib/update/pending",
             "/lib/libhello.so" in sh.run("cat /var/lib/update/pending"))
        got = summed(sh, "/lib/libhello.so")
        c.ok("...and the running system's copy is untouched", got is not None and got[1] == 100,
             f"sum {got}")
        sh.run("sync")
        kill(pidfile)
        pidfile = None
        sh, pidfile = launch(disk, tmp, "upd2", "e1000")
        c.ok("the next boot applies it before init",
             "applied 1 staged file at boot" in sh.run("dmesg"))
        got = summed(sh, "/lib/libhello.so")
        c.ok("...and sum agrees with the manifest",
             got is not None and got[0] == srv.crc("/lib/libhello.so"), f"sum {got}")
        c.ok("...and the pending list is gone",
             "no such file" in sh.run("cat /var/lib/update/pending"))

        # 4b. the soft restart: the same staging, then `reboot --soft`
        sh.run("truncate -s 100 /lib/libhello.so")
        out = sh.run(f"update -y -vv --from {url}", timeout=600)
        c.ok("a library is staged again", "staged" in out, out.strip()[-200:])
        out = sh.run("reboot --soft")
        c.ok("reboot --soft is taken by init", "init is stopping everything" in out, out.strip())
        log, deadline = "", time.time() + 120
        while time.time() < deadline:
            # ONLY dmesg'S OWN LINES, which are stamped: the console also gets
            # each kernel line as it is written, and one that arrives before
            # the listing puts the first boot's "startup finished" after it.
            log = "\n".join(ln for ln in sh.run("dmesg", timeout=30).splitlines() if ln.lstrip().startswith("["))
            after = log.split("init: soft restart -- starting init again", 1)
            if len(after) == 2 and "init: startup finished" in after[1]:
                break
        after = log.split("poweroff: soft restart", 1)
        good = (len(after) == 2 and "applied 1 staged file" in after[1]
                and "init: startup finished" in after[1])
        # Which program init is waiting for, and in what state.
        c.ok("the soft restart applies the list and starts init again", good,
             log.strip()[-400:] + ("" if good else "\n" + sh.run("ps", timeout=30)))
        c.ok("...without restarting the machine (QEMU runs with -no-reboot)",
             os.path.exists(pidfile) and os.path.exists(f"/proc/{open(pidfile).read().strip()}"))
        got = summed(sh, "/lib/libhello.so")
        c.ok("...and sum agrees with the manifest",
             got is not None and got[0] == srv.crc("/lib/libhello.so"), f"sum {got}")

        # 7. stale files: removed when unedited, kept when edited, and a
        # library's removal waits for the boot. The record exists by now:
        # every successful run above wrote one.
        c.ok("a successful run records the manifest it applied",
             "/bin/hello" in sh.run("cat /var/lib/update/installed"))
        edited = "/usr/share/doc/guide/kernel.md"
        sh.run(f"truncate -s 64 {edited}")
        srv.hide = {"/bin/hello", edited}
        out = sh.run(f"update -y -vv --from {url}", timeout=600)
        c.ok("a file the manifest stopped listing is removed",
             "/bin/hello: removed" in out and "hello" not in sh.run("ls /bin"),
             out.strip()[-240:])
        c.ok("...but one edited here is kept, and said so",
             "changed on this machine -- kept" in out and summed(sh, edited) is not None,
             out.strip()[-240:])
        srv.hide = {"/lib/libhello.so"}
        out = sh.run(f"update -y -vv --from {url}", timeout=600)
        c.ok("a stale library is staged for the boot, not removed under the system",
             "staged" in out and summed(sh, "/lib/libhello.so") is not None, out.strip()[-200:])
        c.ok("...as a `-` line in the pending list",
             "-/lib/libhello.so" in sh.run("cat /var/lib/update/pending"))
        sh.run("sync")
        kill(pidfile)
        pidfile = None
        sh, pidfile = launch(disk, tmp, "upd3", "e1000")
        c.ok("the next boot removes it", "removed 1" in sh.run("dmesg")
             and summed(sh, "/lib/libhello.so") is None)
        # Serving it again brings it back -- a library, so after a boot.
        srv.hide = set()
        out = sh.run(f"update -y -vv --from {url}", timeout=600)
        if "restart" in out:
            sh.run("sync")
            kill(pidfile)
            pidfile = None
            sh, pidfile = launch(disk, tmp, "upd5", "e1000")
        c.ok("serving them again puts them back",
             all(summed(sh, f) is not None for f in ("/bin/hello", "/lib/libhello.so")),
             out.strip()[-200:])

        # 9. /etc: replaced while unedited, kept (new one aside) once edited
        conf = "/etc/shells"
        release = sh.run(f"cat {conf}").replace("\r", "").strip() + "\n# release two\n"
        srv.replace = {conf: release.encode()}
        out = sh.run(f"update -y -vv --from {url}", timeout=600)
        got = summed(sh, conf)
        c.ok("an unedited /etc file takes the shipped change",
             got is not None and got[0] == zlib.crc32(release.encode()), f"sum {got} {out[-200:]}")
        sh.run(f"truncate -s 7 {conf}")
        srv.replace = {conf: (release + "# release three\n").encode()}
        out = sh.run(f"update -y -vv --from {url}", timeout=600)
        got = summed(sh, conf)
        c.ok("an EDITED one is kept, and said so",
             got is not None and got[1] == 7 and "changed on this machine -- kept" in out,
             f"sum {got} {out[-240:]}")
        aside = summed(sh, "/var/lib/update/new" + conf)
        c.ok("...and the shipped version is put aside, out of /etc",
             aside is not None and aside[0] == zlib.crc32(srv.replace[conf]), f"sum {aside}")
        srv.replace = {}
        svc = "/etc/services.d/automountd"
        dis = sh.run("service disable automountd")
        out = sh.run(f"update -y -vv --from {url}", timeout=600)
        c.ok("a service disabled here stays disabled through an update, and it says so",
             summed(sh, svc) is None and "removed on this machine -- not reinstalled" in out,
             f"{dis.strip()[-80:]} | sum {summed(sh, svc)} | {out[-200:]}")
        en = sh.run("service enable automountd")
        c.ok("...and `service enable` brings a service that shipped on back",
             summed(sh, svc) is not None, f"{en.strip()[-160:]}")

        # 8. release notes, cut at this machine's build
        own = update_server._build_id().split("-")[0]   # git log never says -dirty
        recorded = "fffffff0"
        srv.notes = "\n".join([
            "# SaunaOS release notes",
            "aaaaaaa1 new Crash Reports lists past crashes.",
            "aaaaaaa2 internal System: HOOD-SYSTEM-LINE",
            f"{recorded} fixed RECORDED-BUILD-NOTE",
            "aaaaaaa3 -",
            "aaaaaaa5 internal Sound: HOOD-SOUND-LINE",
            f"{own} -",
            "aaaaaaa4 new OLDER-THAN-THIS-BUILD",
        ]) + "\n"
        sh.run("truncate -s 100 /bin/hello")
        out = sh.run(f"update -vv --from {url} --check", timeout=600)
        c.ok("--check prints What's new with the newer notes",
             "What's new" in out and "Crash Reports lists past crashes" in out
             and "RECORDED-BUILD-NOTE" in out, out.strip()[-300:])
        # UNDER THE HOOD: the `internal` lines, folded under one summary
        # that counts them by area -- printed open, since a terminal
        # cannot fold -- and a `-` (not the OS's) is not mentioned at all.
        c.ok("...with the OS's unseen changes under one summary, by area",
             "Under the hood -- 2 changes you won't see: System 1, Sound 1" in out
             and "HOOD-SYSTEM-LINE" in out and "HOOD-SOUND-LINE" in out, out.strip()[-400:])
        c.ok("...and a change that is not the OS's not even counted",
             "no visible effect" not in out and "aaaaaaa3" not in out, out.strip()[-300:])
        c.ok("...and none at or older than the guest's own build",
             "OLDER-THAN-THIS-BUILD" not in out, out.strip()[-300:])
        srv.commit = recorded
        sh.run(f"update -y -vv --from {url}", timeout=600)
        srv.commit = None
        c.ok("the record carries the manifest's commit",
             f"# commit {recorded}" in sh.run("cat /var/lib/update/installed"))
        sh.run("truncate -s 100 /bin/hello")
        srv.notes = srv.notes.replace(f"{recorded} fixed RECORDED-BUILD-NOTE",
                                      f"{recorded} -")
        out = sh.run(f"update -vv --from {url} --check", timeout=600)
        c.ok("once recorded, the cut is at the RECORD's commit",
             "Crash Reports lists past crashes" in out and "Under the hood -- 1 change you "
             "won't see: System 1" in out and "HOOD-SOUND-LINE" not in out
             and "OLDER-THAN" not in out, out.strip()[-400:])
        sh.run(f"update -y -vv --from {url}", timeout=600)
        srv.notes = None

        # 5. the address
        sh.run(f"update --server {url}")
        c.ok("--server persists the address",
             f"server={url}" in sh.run("cat /etc/update.conf"))
        c.ok("...and records it as recent", f"recent: {url}" in sh.run("update --server"))

        # 10. channels
        channel_checks(c, sh, srv, tmp)
        sh.run(f"update --server {url}")
        sh.run("update --channel default")

        # 11. A HOSTILE PATH: an encoded newline became a second line of the
        # pending list, and a `-` line there deletes any file at boot. The
        # /lib prefix puts the set on the boot's list; the victim is a
        # shipped document, which must survive the reboot.
        victim = "/usr/share/doc/cmd/ls.md"
        srv.extra = {"/lib/x%0A-" + victim: b"hostile"}
        srv.replace = {"/lib/libhello.so": b"a library, so the set waits for the boot"}
        out = sh.run(f"update -y -vv --from {url}", timeout=600)
        srv.extra, srv.replace = {}, {}
        sh.run("sync")
        kill(pidfile)
        pidfile = None
        sh, pidfile = launch(disk, tmp, "upd6", "e1000")
        c.ok("a manifest path holding an encoded newline deletes nothing at boot",
             summed(sh, victim) is not None, out.strip()[-200:])
        out = sh.run(f"update -y -vv --from {url}", timeout=600)   # libhello.so back
        if "restart" in out:
            sh.run("sync")
            kill(pidfile)
            pidfile = None
            sh, pidfile = launch(disk, tmp, "upd7", "e1000")

        # 6. the kernel
        if not shutil.which("mtype") or not shutil.which("mcopy"):
            print("  skip  the kernel checks -- no mtools on the host")
        else:
            sh, pidfile = kernel_checks(c, sh, pidfile, disk, tmp, srv, url)

        # 12. A SERVER THAT STOPS ANSWERING: headers promising a body, then
        # silence. The run must fail, not hang (and hold its window) --
        # LAST, because a hung update holds the console for good.
        stall = Stall()
        t0 = time.time()
        out = sh.run(f"update --from http://{GATEWAY}:{stall.port} --check", timeout=150)
        took = time.time() - t0
        stall.stop()
        c.ok("a server that goes silent mid-reply fails the run within a minute",
             took < 90 and "up to date" not in out, f"{took:.0f} s: {out.strip()[-160:]}")
    finally:
        if pidfile and not args.keep:
            kill(pidfile)
        srv.srv.shutdown()
        if not args.keep:
            shutil.rmtree(tmp, ignore_errors=True)
        else:
            print(f"update_test: guest and files kept in {tmp}")

    bad = c.failed()
    print(f"\nupdate_test: {len(c.rows) - len(bad)}/{len(c.rows)} checks passed")
    if args.positive_control:
        if bad:
            print("update_test: positive control OK -- verification is real")
            return 0
        print("update_test: POSITIVE CONTROL DID NOT FAIL -- a corrupt file would be installed")
        return 1
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
