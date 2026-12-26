#!/usr/bin/env python3
"""telnetd, tftpd and tools/dev/remote.py, end to end against a QEMU guest.

WHAT IT CHECKS
  1. `service disable` removes a descriptor and `service enable` copies
     one back out of /usr/share/services and init starts it -- the only
     test of the available-vs-enabled split anywhere. The disable runs
     FIRST so the check establishes its own precondition: disk.img is
     synced rather than reformatted, so a service left enabled by an
     earlier run would otherwise be what is measured.
  2. A remote command returns the OUTPUT of that command, not an echo of
     the command line. The distinction is the whole framing problem: a
     broken framer returns the echo and looks like it worked.
  3. A file pushed and pulled back is byte-for-byte identical, with
     CONTENT THAT IS NOT UNIFORM -- a run of identical bytes cannot tell
     a working block walk from one that repeats a block.
  4. A file crossing the 512-byte block boundary EXACTLY, which is the
     case that needs a final zero-length DATA packet and the one a
     hand-written TFTP nearly always gets wrong.
  5. A binary pushed over TFTP actually RUNS on the far side. This is
     the property the whole feature exists for and the only check here
     that would notice a transfer that is subtly wrong rather than
     absent.
  6. OPTION NEGOTIATION (RFC 2347/2348/7440) in both directions, and
     the fallback to RFC 1350's defaults when a client asks for nothing.
     **The fallback is the half that breaks silently**: a transfer that
     quietly drops to 512-byte lockstep still succeeds and only looks
     slow, so the round-trip checks alone cannot see it -- which is why
     one check reads the server's own log for the negotiated values.
  7. A LOST DATAGRAM IS RECOVERED inside tftpd's give-up time, wherever
     in a window it falls -- `remote.py flash` used to die on one. And a
     block that arrives EARLY is kept, with no timeout at all.
  8. `exit` ends a telnet session from the client's side -- the server
     closes the connection -- while `exit now` (not a number) does not;
     Ctrl-D at an empty prompt closes it too.
  9. A PUSH TO THE SYSTEM, which tftpd's own account may not make: refused
     in words with no password to become root by; with one, a program lands
     in /bin and runs, and a library WAITS for the restart.
 10. `flash` -- nothing replaced while the machine runs, and the kernel, the
     libraries and the programs all in place after its reboot.

WHY SLIRP IS ENOUGH. TFTP's reply normally comes from a fresh ephemeral
port, which no NAT forwards back -- but the shipped service runs with
`-1` (see docs/commands/tftpd.md), so the reply comes from port 69 and
QEMU's hostfwd maps it. A guest configured the RFC way would need a real
network and is not what ships.

ON DEMAND, not in gui_regress: it boots its own guest, enables services
that ship disabled, and takes about a minute.
"""

# The remote-access pair, which is the only way to work on the
# bare-metal laptop at all. Enables services that ship DISABLED and
# leaves them enabled on disk.img -- run `make clean-disk && make
# iso` after it if that matters.
RUNNER = {"covers": "telnetd, tftpd and tools/dev/remote.py end to end"}

import argparse
import hashlib
import os
import shutil
import socket
import subprocess
import sys
import time


sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import port_guard                      # noqa: E402 -- the serial socket's path
from harness import copy_disk, scratch_dir          # noqa: E402
import remote as rmod                  # noqa: E402 -- WANT_BLKSIZE/WANT_WINDOW

HERE = toolpath.TOOLS
REPO = os.path.dirname(HERE)
VM = toolpath.tool("vm.py")
REMOTE = toolpath.tool("remote.py")

TELNET_PORT = 2323
TFTP_PORT = 6969

# The guest's slot (--instance): its debug console's socket and QMP port are
# port_guard's to name, and both forwarded ports above move by it, vm.py's
# rule for TFTP -- so several copies run side by side.
INSTANCE = 0


class Result:
    def __init__(self):
        self.passes = []
        self.fails = []

    def check(self, what, ok, detail=""):
        (self.passes if ok else self.fails).append(what)
        print(f"  {'ok  ' if ok else 'FAIL'}  {what}"
              + (f"\n          {detail}" if detail and not ok else ""))


# A COPY of disk.img, set by main(): this test enables and disables
# services, which would otherwise outlive it on the real image.
DISK = None


def vm(*args, timeout=180):
    disk = ["--disk", DISK] if DISK else []
    return subprocess.run([sys.executable, VM, "--instance", str(INSTANCE), *disk, *args], cwd=REPO,
                          capture_output=True, text=True, timeout=timeout)


PASSWORD = "sauna-remote-1"


def remote(*args, timeout=120, password=None):
    env = {k: v for k, v in os.environ.items() if not k.startswith("SAUNAOS_REMOTE_")}
    if password:
        env["SAUNAOS_REMOTE_PASSWORD"] = password
    return subprocess.run(
        [sys.executable, REMOTE, "--host", "127.0.0.1",
         "--telnet-port", str(TELNET_PORT), "--tftp-port", str(TFTP_PORT),
         *args],
        cwd=REPO, capture_output=True, text=True, timeout=timeout, env=env)


def sha(path_or_bytes):
    if isinstance(path_or_bytes, str):
        with open(path_or_bytes, "rb") as f:
            path_or_bytes = f.read()
    return hashlib.sha256(path_or_bytes).hexdigest()


def guest_sha(path):
    for ln in vm("exec", f"sum -a sha256 {path}").stdout.splitlines():
        f = ln.split()
        if len(f) == 2 and len(f[0]) == 64:
            return f[0]
    return None


def check_system_push(r, tmp):
    """9 and 10: /bin, /lib and /boot, which tftpd's account may not write."""
    staged = os.path.join(REPO, "seed", "sync")

    def variant(rel, name):
        """A build file with bytes added past its end: another file by every
        checksum, the same program to a loader."""
        out = os.path.join(tmp, name)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        with open(rel, "rb") as f, open(out, "wb") as g:
            g.write(f.read() + b"remote_test\0")
        return out
    hello = variant(os.path.join(staged, "bin", "hello"), "hello_v")
    was = guest_sha("/bin/hello")
    no = remote("put", hello, "/bin/hello")
    r.check("with no password, a put to /bin is refused and says what to do",
            no.returncode == 1 and "passwd" in no.stderr and guest_sha("/bin/hello") == was,
            repr(no.stderr[-300:]))

    vm("exec", f"dash -c \"printf '{PASSWORD}\\\\n{PASSWORD}\\\\n' | passwd user\"")
    r.check("fixture: the account has a password",
            "user P" in vm("exec", "passwd -S user").stdout)

    put = remote("put", hello, "/bin/hello", password=PASSWORD)
    run = remote("exec", "stat /bin/hello", "/bin/hello", password=PASSWORD)
    r.check("with one, a put replaces a program in /bin, and it runs",
            put.returncode == 0 and guest_sha("/bin/hello") == sha(hello)
            and "ring 3" in run.stdout, repr(put.stderr[-300:]) + repr(run.stdout[-300:]))
    r.check("...root's, not the file server's account's", "root" in run.stdout,
            repr(run.stdout[:400]))
    r.check("...and nothing is left in the holding folder",
            "remote-push" not in vm("exec", "ls /var/tmp").stdout)

    tree = os.path.join(tmp, "sysbin")
    os.makedirs(tree)
    for name in ("remote_a", "remote_b"):
        shutil.copy(hello, os.path.join(tree, name))
    sync = remote("sync", tree, "/bin", password=PASSWORD)
    r.check("a sync to /bin lands every file",
            sync.returncode == 0 and guest_sha("/bin/remote_a") == guest_sha("/bin/remote_b")
            == sha(hello), repr(sync.stdout[-200:]) + repr(sync.stderr[-300:]))

    # THE FLASH. A whole staging tree of its own, small, with a library that
    # every program maps and a kernel that is not the one running.
    st = os.path.join(tmp, "staging")
    for d in ("bin", "tests", "usr/share", "etc", "home", "lib", "install"):
        os.makedirs(os.path.join(st, d))
    libc = variant(os.path.join(staged, "lib", "libc.so"), "staging/lib/libc.so")
    prog = os.path.join(st, "bin", "hello")
    shutil.copy(os.path.join(staged, "bin", "hello"), prog)
    with open(os.path.join(st, "usr/share/remote_test.txt"), "w") as f:
        f.write("flashed\n")
    kernel = variant(os.path.join(REPO, "build", "kernel.bin"), "kernel_v")
    olds = {p: guest_sha(p) for p in ("/lib/libc.so", "/bin/hello", "/boot/kernel.bin")}

    # The build's grub.cfg has no menu, so no way to the previous kernel.
    f = remote("flash", "--no-reboot", "--staging", st, kernel, password=PASSWORD)
    r.check("a flash is refused where GRUB shows no menu, with nothing written",
            f.returncode == 1 and "set timeout=0" in f.stderr
            and guest_sha("/boot/kernel.bin") == olds["/boot/kernel.bin"], repr(f.stderr[-300:]))
    vm("exec", "bootcfg timeout 1")

    f = remote("--timeout", "60", "flash", "--no-reboot", "--staging", st, kernel,
               password=PASSWORD, timeout=600)
    r.check("a flash finishes and says it verified the kernel",
            f.returncode == 0 and "verified" in f.stdout,
            repr(f.stdout[-400:]) + repr(f.stderr[-600:]))
    r.check("...with no library or program replaced under the running system",
            guest_sha("/lib/libc.so") == olds["/lib/libc.so"]
            and guest_sha("/bin/hello") == olds["/bin/hello"])
    r.check("...the new kernel in place and the running one kept beside it",
            guest_sha("/boot/kernel.bin") == sha(kernel)
            and guest_sha("/boot/kernel.old") == olds["/boot/kernel.bin"])
    again = remote("put", hello, "/bin/hello", password=PASSWORD)
    r.check("...and another push is refused until the restart",
            again.returncode == 1 and "waiting for a restart" in again.stderr,
            repr(again.stderr[-300:]))

    up = remote("reboot", "--wait", "240", password=PASSWORD, timeout=400)
    r.check("the machine comes back after the flash", up.returncode == 0,
            repr(up.stdout[-200:]) + repr(up.stderr[-300:]))
    log = remote("exec", "dmesg", password=PASSWORD).stdout
    r.check("...the boot applied the staged files",
            "staged file" in log and "FAILED" not in "".join(
                ln for ln in log.splitlines() if "update: applied" in ln),
            repr([ln for ln in log.splitlines() if "update:" in ln]))
    r.check("...and the library, the program and a new file are the flash's",
            guest_sha("/lib/libc.so") == sha(libc) and guest_sha("/bin/hello") == sha(prog)
            and guest_sha("/usr/share/remote_test.txt") == sha(b"flashed\n"))


def main():
    global DISK, INSTANCE, TELNET_PORT, TFTP_PORT
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--instance", type=int, default=0, metavar="N", help="the VM slot (default: 0)")
    INSTANCE = ap.parse_args().instance
    TELNET_PORT += INSTANCE
    TFTP_PORT += INSTANCE
    r = Result()
    tmp = scratch_dir("remote_test_")
    DISK = copy_disk(os.path.join(REPO, "disk.img"), os.path.join(tmp, "disk.img"))
    print("remote_test: booting a guest with telnet and tftp forwarded")
    vm("stop")
    # Telnet only: vm.py forwards TFTP_PORT onto 69 for every guest it
    # starts (since 3f1b9700), and QEMU refuses the same rule twice.
    # --reboot: the flash restarts the guest.
    boot = vm("--reboot", "--hostfwd", f"tcp::{TELNET_PORT}-:23", "start", timeout=300)
    if "ready" not in boot.stdout:
        print(f"remote_test: guest did not boot\n{boot.stdout}\n{boot.stderr}")
        return 1

    try:
        # 1. ESTABLISH THE PRECONDITION RATHER THAN INHERIT IT. disk.img
        #    is synced, never reformatted, so a service enabled by an
        #    earlier run is still enabled -- asserting "not enabled out
        #    of the box" against it tests the last person's session, not
        #    this build. Disabling first also makes this the only test of
        #    `service disable`.
        vm("exec", "service disable telnetd", "service disable tftpd")
        vm("exec", "service stop telnetd", "service stop tftpd")
        before = vm("exec", "service").stdout
        # `disabled` is the listing's word for a descriptor that is gone
        # (docs/commands/service.md); init still lists what it knew.
        def state(listing, name):
            for ln in listing.splitlines():
                f = ln.split()
                if len(f) > 1 and f[0] == name:
                    return f[1]
            return None
        r.check("service disable takes the descriptor away",
                state(before, "telnetd") in (None, "disabled")
                and state(before, "tftpd") in (None, "disabled"),
                before[-300:])

        # AN ADMIN STOP OUTRANKS Restart=, so `enable` alone does not
        # bring back something explicitly stopped -- that is init's rule
        # (data/etc/services.d/README.md), and encoding it here is how
        # the next person finds out without losing an hour: the services
        # reported `running` and nothing answered the network.
        vm("exec", "service enable telnetd", "service enable tftpd")
        vm("exec", "service start telnetd", "service start tftpd")
        for _ in range(10):  # `starting` until init has spawned both
            after = vm("exec", "service").stdout
            if state(after, "telnetd") == state(after, "tftpd") == "running":
                break
            time.sleep(1)
        r.check("service enable + start brings telnetd back",
                state(after, "telnetd") == "running", after[-400:])
        r.check("service enable + start brings tftpd back",
                state(after, "tftpd") == "running", after[-400:])

        # 2. Output, not echo. `uptime` is used because its output shares
        #    no words with the command line, so an echoed command line
        #    cannot pass this by accident.
        out = remote("exec", "uptime")
        r.check("a remote command returns its output",
                "up " in out.stdout and "uptime" not in out.stdout,
                repr(out.stdout[:300]) + repr(out.stderr[:200]))

        # 3/4. Round trips. The second size is an exact multiple of the
        #      512-byte block, which is the case that needs a final
        #      zero-length DATA packet to terminate.
        for size in (5000, 4096):
            src = os.path.join(tmp, f"blob{size}.bin")
            back = os.path.join(tmp, f"back{size}.bin")
            # Address-derived, not uniform: a walk that repeats or skips
            # a block reads back the wrong bytes rather than the same
            # ones. (The same rule /tests/memtest follows.)
            data = bytes(((i * 7 + (i >> 8) * 31) & 0xFF) for i in range(size))
            with open(src, "wb") as f:
                f.write(data)
            p = remote("put", src, f"/tmp/rt{size}.bin")
            g = remote("get", f"/tmp/rt{size}.bin", back)
            got = open(back, "rb").read() if os.path.exists(back) else b""
            r.check(f"a {size}-byte file round-trips byte for byte",
                    got == data,
                    f"put={p.stdout.strip()} get={g.stdout.strip()} "
                    f"{len(got)} of {size} bytes")

        # 5b. OVERWRITING AN EXISTING FILE, which is the normal case and
        #     the one the atomic-replace path can break outright.
        #     tftpd lands a transfer on `<path>.tftp-new` and renames it
        #     into place, and fs_rename() REFUSES an existing
        #     destination in all three backends -- so a naive
        #     temp-then-rename fails every push after the first, while
        #     the round-trip checks above only ever write a fresh path
        #     and would stay green through it.
        over = os.path.join(tmp, "over.bin")
        back = os.path.join(tmp, "over_back.bin")
        first = bytes(((i * 11) & 0xFF) for i in range(3000))
        second = bytes(((i * 29 + 7) & 0xFF) for i in range(1500))
        with open(over, "wb") as f:
            f.write(first)
        remote("put", over, "/tmp/rt_over.bin")
        with open(over, "wb") as f:
            f.write(second)
        p = remote("put", over, "/tmp/rt_over.bin")
        if os.path.exists(back):
            os.unlink(back)
        remote("get", "/tmp/rt_over.bin", back)
        got = open(back, "rb").read() if os.path.exists(back) else b""
        # Not just "it is not the first one" -- a failed overwrite that
        # left the file EMPTY would pass that. It must be the second.
        r.check("a file pushed over an existing one becomes the new one",
                got == second,
                f"put={p.stdout.strip()} {len(got)} bytes, "
                f"wanted {len(second)}")

        # ...and the machinery leaves nothing behind. A `.tftp-new` or
        # `.tftp-old` still in the directory means a publish stopped
        # half way, which the check above cannot see.
        listing = vm("exec", "ls /tmp")
        r.check("the replace leaves no .tftp-new or .tftp-old behind",
                ".tftp-" not in listing.stdout,
                listing.stdout.strip()[-300:])

        # ...and a FOLDER of that name is refused, with what is in it: moving
        # the old aside took the folder for the file it was replacing.
        vm("exec", "mkdir -m 777 /tmp/rt_folder")
        remote("put", over, "/tmp/rt_folder/kept.bin")
        p = remote("put", over, "/tmp/rt_folder")
        kept = vm("exec", "ls /tmp/rt_folder", "ls /tmp").stdout
        r.check("a put over a folder is refused, and the folder keeps its files",
                p.returncode != 0 and "is a folder" in p.stderr + p.stdout and "kept.bin" in kept
                and ".tftp-" not in kept, (p.stdout + p.stderr)[-200:] + kept[-200:])

        # 6. OPTION NEGOTIATION (RFC 2347/2348/7440), in BOTH directions
        #    and including the fallback -- which is the half that can
        #    break silently, because a transfer that quietly drops to
        #    512/lockstep still succeeds and only looks slow.
        #
        #    The sizes straddle the negotiated block so the short final
        #    block and the exact-multiple case are both exercised at that
        #    size, not just at 512. Past 1468 each block is fragmented,
        #    so this is also the end-to-end check on reassembly.
        blk = rmod.WANT_BLKSIZE
        for size in (blk * 3, blk * 3 + 17):
            src = os.path.join(tmp, f"opt{size}.bin")
            back = os.path.join(tmp, f"optback{size}.bin")
            data = bytes(((i * 11 + (i >> 7) * 29) & 0xFF) for i in range(size))
            with open(src, "wb") as f:
                f.write(data)
            remote("put", src, f"/tmp/opt{size}.bin")
            remote("get", f"/tmp/opt{size}.bin", back)
            got = open(back, "rb").read() if os.path.exists(back) else b""
            r.check(f"a {size}-byte file round-trips with options on",
                    got == data, f"{len(got)} of {size} bytes")

        # THE SERVER MUST SAY WHAT IT AGREED TO, and the log is where it
        # says it. Without this the checks above pass on a server that
        # ignored every option -- which is exactly what they did before
        # the options existed.
        log = remote("exec", "dmesg").stdout
        r.check("the server negotiated a big block and a window",
                f"blksize {blk}, window 3" in log,
                [l for l in log.splitlines() if "tftpd: wrote" in l][-3:])

        # AND THE FALLBACK, driven by asking for nothing. A client that
        # negotiates no options must still work, because that is every
        # boot ROM and the RFC 1350 default.
        want_b, want_w = rmod.WANT_BLKSIZE, rmod.WANT_WINDOW
        try:
            rmod.WANT_BLKSIZE, rmod.WANT_WINDOW = 512, 1
            src = os.path.join(tmp, "plain.bin")
            back = os.path.join(tmp, "plainback.bin")
            data = bytes(((i * 13) & 0xFF) for i in range(3000))
            with open(src, "wb") as f:
                f.write(data)
            remote("put", src, "/tmp/plain.bin")
            remote("get", "/tmp/plain.bin", back)
            got = open(back, "rb").read() if os.path.exists(back) else b""
            r.check("a client asking for the defaults still round-trips",
                    got == data, f"{len(got)} of 3000 bytes")
        finally:
            rmod.WANT_BLKSIZE, rmod.WANT_WINDOW = want_b, want_w

        # 7. A LOST BLOCK IS RECOVERED, not reported as the server's
        #    verdict. Each put skips one block's FIRST send: the last of a
        #    window (the server holds part of it), the first of one (the
        #    server holds nothing new and can only repeat a stale ACK),
        #    and the final short block. Before the fix every one of these
        #    ended ~25 s later in `tftp error 2: bad path` -- the client's
        #    resend landing on a server that had already given up.
        size = blk * 7 + 100        # eight blocks: windows 1-3, 4-6, 7-8
        data = bytes(((i * 7 + (i >> 9) * 31) & 0xFF) for i in range(size))
        src = os.path.join(tmp, "lossy.bin")
        with open(src, "wb") as f:
            f.write(data)
        for drop, what in ((3, "the last block of a window"),
                           (4, "the first block of a window"),
                           (8, "the final block")):
            back = os.path.join(tmp, f"lossyback{drop}.bin")
            t0 = time.time()
            try:
                rmod.do_put("127.0.0.1", TFTP_PORT, src, f"/tmp/lossy{drop}.bin",
                            15.0, quiet=True, drop_once=(drop,))
                err = ""
            except RuntimeError as e:
                err = str(e)
            took = time.time() - t0
            remote("get", f"/tmp/lossy{drop}.bin", back)
            got = open(back, "rb").read() if os.path.exists(back) else b""
            # Inside tftpd's 10 s give-up, or recovery only worked by luck.
            r.check(f"a put that loses {what} recovers",
                    not err and got == data and took < 10,
                    f"{err or 'no error'}, {len(got)} of {size} bytes, "
                    f"{took:.1f}s")

        # 7a. A BLOCK THAT ARRIVES EARLY IS KEPT. Linux's fq_codel sends a
        #     last block that fits one frame ahead of the fragmented ones
        #     before it; tftpd dropped it and waited out its timeout. The
        #     windows go out as 3 1 2, 5 4 6 and 8 7. The bytes alone pass on
        #     the old server too, two seconds a window later, so the check is
        #     that three windows took three sends.
        back = os.path.join(tmp, "earlyback.bin")
        stats = {}
        rmod.do_put("127.0.0.1", TFTP_PORT, src, "/tmp/early.bin", 15.0,
                    quiet=True, early=(3, 5, 8), stats=stats)
        remote("get", "/tmp/early.bin", back)
        got = open(back, "rb").read() if os.path.exists(back) else b""
        r.check("blocks that arrive ahead of their window's others are kept",
                got == data and stats["windows"] == 3,
                f"{len(got)} of {size} bytes, {stats['windows']} windows sent for 3")

        # 7b. AND A GET WHOSE ACK GOES MISSING OR ARRIVES STALE: the
        #     server must resend the window it holds, not read on. It
        #     once refilled the window on every resend, so the blocks
        #     came back under the same numbers carrying the NEXT three
        #     blocks' bytes, and the copy was short by a window.
        remote("put", src, "/tmp/lossyget.bin")
        for kw, what in (({"drop_ack_once": (3,)}, "loses an ACK"),
                         ({"stale_ack_once": (4,)}, "sees a stale ACK")):
            back = os.path.join(tmp, f"getback{what[:5]}.bin")
            try:
                rmod.do_get("127.0.0.1", TFTP_PORT, "/tmp/lossyget.bin", back, 15.0, **kw)
                err = ""
            except RuntimeError as e:
                err = str(e)
            got = open(back, "rb").read() if os.path.exists(back) else b""
            r.check(f"a get that {what} still returns every byte",
                    not err and got == data, f"{err or 'no error'}, {len(got)} of {size} bytes")

        # 5. THE ONE THAT MATTERS: a binary pushed over the network runs
        #    on the far side.
        hello = os.path.join(REPO, "seed", "sync", "bin", "hello")
        if os.path.exists(hello):
            # Into the account's own folder: tftpd runs as User=user, and
            # /bin refuses it.
            put = remote("put", hello, "/home/user/hello_rt")
            run = remote("exec", "/home/user/hello_rt")
            r.check("a binary pushed over tftp runs on the guest",
                    put.returncode == 0 and "ring 3" in run.stdout,
                    repr(put.stderr[:200]) + repr(run.stdout[:300]))
        else:
            r.check("a binary pushed over tftp runs on the guest", False,
                    "seed/sync/bin/hello missing -- run `make iso` first")

        # 5b. `sync --delete` removes what the local tree no longer has,
        #     in a subdirectory too -- and a plain sync does not.
        tree = os.path.join(tmp, "synct")
        os.makedirs(os.path.join(tree, "sub"))
        for rel in ("a.txt", "sub/c.txt"):
            with open(os.path.join(tree, rel), "w") as f:
                f.write(rel + "\n")
        remote("sync", tree, "/var/tmp/synct")
        stale = os.path.join(tmp, "stale.txt")
        with open(stale, "w") as f:
            f.write("stale\n")
        remote("put", stale, "/var/tmp/synct/stale.txt")
        remote("put", stale, "/var/tmp/synct/sub/old.txt")

        def listing():
            return remote("exec", "ls -R /var/tmp/synct").stdout
        dry = remote("sync", "--delete", "--dry-run", tree, "/var/tmp/synct").stdout
        plain = remote("sync", tree, "/var/tmp/synct")
        kept = listing()
        r.check("sync --delete --dry-run names both stale files",
                "would delete stale.txt" in dry and "would delete sub/old.txt" in dry,
                repr(dry[-300:]))
        r.check("a sync without --delete deletes nothing",
                plain.returncode == 0 and "stale.txt" in kept and "old.txt" in kept,
                repr(kept[-300:]) + repr(plain.stderr[-300:]))
        gone = remote("sync", "--delete", tree, "/var/tmp/synct")
        after = listing()
        r.check("sync --delete removes them and keeps the tree's own files",
                gone.returncode == 0 and "stale.txt" not in after
                and "old.txt" not in after and "a.txt" in after and "c.txt" in after,
                repr(after[-300:]) + repr(gone.stderr[-200:]))
        # 6. THE MACHINE'S OWNER CAN SEE WHO IS ON IT. The tray's
        #    remote-activity item is the only thing that reports a
        #    session while it is happening, and the indicator is the
        #    point: a session that is open with the item hidden is the
        #    failure this feature exists to prevent (krfb's shape --
        #    see userland/apps/system/toywm/remote_popup.h).
        #
        #    The socket is held OPEN across the checks deliberately. A
        #    remote.py `exec` opens and closes in one breath, so asking
        #    afterwards can only ever see a session that has ended --
        #    which is exactly the reading that would pass whether or not
        #    the indicator works.
        from gui_debug import DebugConsole   # noqa: E402

        dbg = DebugConsole(port_guard.instance_sock(INSTANCE))
        try:
            # A CLOSE IS ASYNCHRONOUS: remote.py's last `exec` returns once
            # it has its output, and only then does telnetd see the hangup
            # and end the shell -- the session's close. Asked at once, this
            # read `sessions: 1` from a session that was already ending, 4
            # runs in 4. Bounded, and the check stays exact: hidden AND 0.
            deadline = time.time() + 10.0
            before = dbg.json("gui remote --json")
            while (not before or before.get("sessions") != 0 or before.get("tray_hidden") is not True) \
                    and time.time() < deadline:
                time.sleep(0.5)
                before = dbg.json("gui remote --json")
            r.check("the tray item is hidden with nobody connected",
                    before and before.get("tray_hidden") is True
                    and before.get("sessions") == 0, repr(before)[:200])

            held = socket.create_connection(("127.0.0.1", TELNET_PORT), timeout=10)
            try:
                held.sendall(b"uptime\r\n")
                time.sleep(2.5)          # the tray polls once a second
                held.recv(4096)
                during = dbg.json("gui remote --json")
                r.check("a live session raises the tray indicator",
                        during and during.get("tray_hidden") is False
                        and during.get("sessions") >= 1, repr(during)[:200])
                r.check("it names the peer it came from",
                        during and during.get("peer", "").startswith("10.0.2."),
                        repr(during.get("peer") if during else None))
                rows = (during or {}).get("rows", [])
                r.check("the command that was typed is listed",
                        any(row.startswith("$ uptime") for row in rows),
                        repr(rows)[:300])
                r.check("and the program it started, with its path",
                        any("/bin/uptime" in row for row in rows),
                        repr(rows)[:300])

                # WHILE THE SESSION IS STILL HELD: the item hides itself
                # the moment the session ends, so a click after close() hits
                # nothing -- it only worked while telnetd was slow to notice
                # the hangup.
                #
                # **DRAWN, NOT MERELY REPORTED.** The checks above read
                # the app's own JSON, and this project has shipped three
                # inert scrollbars and an invisible Calculator past
                # exactly that kind of assertion. Clicking the tray item
                # must change PIXELS inside the rect it says the flyout
                # occupies -- with the strip left of the panel sampled
                # as the control, because a check that only looks where
                # it expects a change cannot tell a flyout from a
                # repaint of the whole screen.
                from qmp_test import QMPSession   # noqa: E402
                with QMPSession(port=port_guard.instance_qmp(INSTANCE)) as qmp:
                    geom = during or {}
                    # PIL's crop box: left, top, RIGHT, BOTTOM.
                    gx, gy = geom.get("x", 0), geom.get("y", 0)
                    gw, gh = geom.get("w", 1), geom.get("h", 1)
                    box = (gx, gy, gx + gw, gy + gh)
                    ctrl = (max(0, gx - 40), gy, max(1, gx - 10), gy + gh)
                    before_px = qmp.stable_pixels(os.path.join(tmp, "rb.png"), box)
                    before_ctl = qmp.stable_pixels(os.path.join(tmp, "cb.png"), ctrl)
                    tray = geom.get("tray", {})
                    dbg.click(tray.get("cx", 0), tray.get("cy", 0))
                    time.sleep(1.0)
                    opened = dbg.json("gui remote --json")
                    after_px = qmp.stable_pixels(os.path.join(tmp, "ra.png"), box)
                    after_ctl = qmp.stable_pixels(os.path.join(tmp, "ca.png"), ctrl)
                    r.check("clicking the item opens the flyout",
                            opened and opened.get("open") is True,
                            repr(opened)[:160])
                    r.check("...and it is DRAWN -- the panel's pixels changed",
                            before_px != after_px)
                    r.check("...while the strip beside it did not",
                            before_ctl == after_ctl)
                    dbg.click(tray.get("cx", 0), tray.get("cy", 0))
            finally:
                held.close()

            # A TRANSFER, HERE, because the flyout lists the last ten
            # records: the puts above are long gone behind the commands
            # these checks themselves ran, and asserting against a
            # window that has scrolled past them tests nothing.
            remote("put", os.path.join(REPO, "VERSION"), "/tmp/ver.txt")
            # Two polls' worth: the tray re-evaluates once a second, and
            # a check tighter than that cadence measures the cadence
            # rather than the behaviour. NOT a retry -- sampling again
            # until it passes would hide exactly the bug this caught,
            # where the indicator stayed up with nobody connected.
            time.sleep(2.5)
            after = dbg.json("gui remote --json")
            r.check("the indicator goes away when the session ends",
                    after and after.get("sessions") == 0
                    and after.get("tray_hidden") is True, repr(after)[:200])
            r.check("a transfer is listed too",
                    any("file put" in row for row in (after or {}).get("rows", [])),
                    repr((after or {}).get("rows"))[:300])
        finally:
            dbg.close()

        # 8. `exit` ENDS THE SESSION FROM THE CLIENT'S SIDE: the shell
        #    exits and telnetd closes the socket, which the client sees as
        #    end of file. `exit now` first, as the control: a typo must
        #    leave the session up, so a server that hung up on ANY line
        #    fails here rather than passing the next check.
        sess = socket.create_connection(("127.0.0.1", TELNET_PORT), timeout=10)
        try:
            def drain(secs):
                got, end = b"", time.time() + secs
                sess.settimeout(0.5)
                while time.time() < end:
                    try:
                        chunk = sess.recv(4096)
                    except socket.timeout:
                        continue
                    if not chunk:
                        return got, True        # the server closed it
                    got += chunk
                return got, False
            drain(2.0)                          # the banner and prompt
            sess.sendall(b"exit now\r\n")
            said, closed = drain(3.0)
            r.check("`exit now` is refused and the session stays up",
                    not closed and b"not a number" in said, repr(said[-200:]))
            sess.sendall(b"exit 3\r\n")
            said, closed = drain(10.0)
            r.check("`exit 3` ends the shell and the server closes the connection",
                    closed, repr(said[-200:]))
        finally:
            sess.close()
        # ...and Ctrl-D at an empty prompt, the other way out, which hung
        # the same way until the session ended with its shell.
        sess = socket.create_connection(("127.0.0.1", TELNET_PORT), timeout=10)
        try:
            drain(2.0)
            sess.sendall(b"\x04")
            said, closed = drain(10.0)
            r.check("Ctrl-D at an empty prompt closes the connection too", closed, repr(said[-200:]))
        finally:
            sess.close()

        check_system_push(r, tmp)
    finally:
        vm("stop")
        os.unlink(DISK)

    print(f"\nremote_test: {len(r.passes)} passed, {len(r.fails)} failed")
    return 1 if r.fails else 0


if __name__ == "__main__":
    sys.exit(main())
