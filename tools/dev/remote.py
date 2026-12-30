#!/usr/bin/env python3
"""Drive a SaunaOS machine over the network: run commands, move files.

WHY THIS EXISTS
---------------
`tools/lib/vm.py` drives a QEMU guest through its serial debug console. It
cannot reach the BARE-METAL laptop, which has no serial console attached
and is where half the open bugs in `docs/roadmap/bugs.md` live -- a USB mouse
that will not bind, a power button that needs two presses, a garbled
product string. Those need a session to be able to type at that machine
and to put a rebuilt binary on it.

That is what `/bin/telnetd` and `/bin/tftpd` are for, and this is their
host side. It is deliberately ONE tool rather than "use telnet, then use
curl": the two halves are always used together, the telnet negotiation
has to be answered before a command can be sent, and getting either
wrong looks like the guest being broken.

    python3 tools/dev/remote.py --host <machine-ip> exec "lsusb" "dmesg"
    python3 tools/dev/remote.py --host <machine-ip> put build/userland/utils/ls /bin/ls
    python3 tools/dev/remote.py --host <machine-ip> get /tmp/crash.log ./crash.log
    python3 tools/dev/remote.py --host <machine-ip> screenshot shot.png
    python3 tools/dev/remote.py --host <machine-ip> launch --shot s.png /bin/wm/apps/notepad
    python3 tools/dev/remote.py --host <machine-ip> shell     # interactive

WHAT IT IS NOT
--------------
Not a general telnet client. It answers negotiation the minimum amount
needed to get a usable session and strips the protocol back out; it does
not implement terminal emulation, so a full-screen program (`edit`,
`less`) is not usable through `exec`. Use `shell` for those, or better,
do not -- the point of this is text you can assert on.

Not encrypted, and it trusts whatever answers on the port: see
`docs/commands/telnetd.md`. A machine with a password (users D2c) asks
`login:` first; this answers from SAUNAOS_REMOTE_PASSWORD or a
`login <host> <account> <password>` line in local_info.txt, then makes
the session root with `sudo /bin/tosh` (sign_in()).

THE PROMPT IS THE FRAME, and that is the load-bearing decision here.
There is no request/response framing in a shell session, so `exec` finds
the end of a command's output by waiting for the next prompt. A command
that changes the prompt, or one whose own output ends in something that
looks like one, will confuse it -- which is why `exec` sends a marker
`echo` after each command and reads up to THAT instead. A marker the
guest echoes back is a frame the guest cannot accidentally produce.
"""
import argparse
import hashlib
import json
import os
import re
import shlex
import socket
import sys
import tempfile
import time
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import iso_guard  # noqa: E402  -- the staging-freshness check, see do_flash()

# RFC 854.
IAC, DONT, DO, WONT, WILL, SB, SE = 255, 254, 253, 252, 251, 250, 240
OPT_ECHO, OPT_SGA, OPT_NAWS = 1, 3, 31

REPO = toolpath.REPO

DEFAULT_TELNET_PORT = 23
DEFAULT_TFTP_PORT = 69

# Putting a push in place is thousands of files or a multi-megabyte copy, so
# it gets a floor of its own rather than inheriting --timeout.
PLACE_TIMEOUT = 180.0

# TFTP, RFC 1350.
OP_RRQ, OP_WRQ, OP_DATA, OP_ACK, OP_ERROR = 1, 2, 3, 4, 5


class Telnet:
    """Just enough telnet to hold a shell session."""

    def __init__(self, host, port=DEFAULT_TELNET_PORT, timeout=10.0):
        self.s = socket.create_connection((host, port), timeout=timeout)
        self.s.settimeout(timeout)
        self.buf = b""
        self._st = 0
        self._cmd = 0

    def close(self):
        try:
            self.s.close()
        except OSError:
            pass

    def _answer(self, cmd, opt):
        # Refuse everything. This end needs no options at all: it is not
        # a terminal, so ECHO and SGA are the server's business and NAWS
        # would be a lie about a window that does not exist.
        if cmd == DO:
            self.s.sendall(bytes([IAC, WONT, opt]))
        elif cmd == WILL:
            self.s.sendall(bytes([IAC, DONT, opt]))

    def _strip(self, data):
        """Pull the protocol out, returning only the shell's bytes."""
        out = bytearray()
        for b in data:
            if self._st == 0:
                if b == IAC:
                    self._st = 1
                else:
                    out.append(b)
            elif self._st == 1:
                if b == IAC:
                    out.append(IAC)
                    self._st = 0
                elif b == SB:
                    self._st = 3
                elif b in (DO, DONT, WILL, WONT):
                    self._cmd = b
                    self._st = 2
                else:
                    self._st = 0
            elif self._st == 2:
                self._answer(self._cmd, b)
                self._st = 0
            elif self._st == 3:
                if b == IAC:
                    self._st = 4
            elif self._st == 4:
                self._st = 0 if b == SE else 3
        return bytes(out)

    def read_until_line(self, marker, timeout=15.0):
        """Read until a RENDERED LINE is exactly `marker`.

        A rendered line, not a substring, and that is the whole trick.
        The shell echoes what it is sent, so the marker's own command
        line comes back first -- matching the raw bytes would stop at
        that echo, before the command it is supposed to be framing has
        run. Rendered, the echo is the line `/$ echo __done0__` and the
        output is the line `__done0__`; only one of those can be equal.

        Raises on timeout rather than returning what it has: a partial
        answer that looks like a whole one is the failure mode this
        whole tool exists to avoid.
        """
        # ...OR A LINE THAT ENDS WITH IT, because the marker does not
        # always land alone. The shell repaints its input line with
        # carriage returns and ANSI, and after a long reply the prompt
        # and the marker render as ONE line -- `/$__done20__` -- which
        # an equality test misses and then times out on output that is
        # sitting right there. Seen once `gui menu --json` grew past a
        # kilobyte.
        #
        # The ECHO of the marker's own command ends with it too, and
        # matching that would stop before the command being framed has
        # run -- so a line carrying `echo <marker>` is explicitly not
        # the end of the reply. That is the guarantee this function is
        # for, kept.
        def is_end(line):
            return line.endswith(marker) and f"echo {marker}" not in line

        end = time.time() + timeout
        while True:
            lines = render(self.buf.decode("utf-8", "replace"))
            for i, line in enumerate(lines):
                if is_end(line):
                    return lines[:i]
            # THE DEADLINE IS CHECKED, not only a quiet recv: a peer that
            # keeps talking without ever sending the marker never lets
            # recv time out, and this looped forever on one.
            left = end - time.time()
            try:
                if left <= 0:
                    raise socket.timeout
                self.s.settimeout(left)
                chunk = self.s.recv(4096)
            except socket.timeout:
                # NAME THE FIX. A command that simply runs longer than
                # this looks identical to a wedged machine, and the
                # partial output below is then read as the command's
                # RESULT rather than as a truncated capture -- which is
                # how a 25s `kbd` recording was read as "no keypresses".
                raise TimeoutError(
                    f"no {marker!r} line within {timeout}s -- if the command "
                    f"runs longer than that, raise it with --timeout and the "
                    f"output below is TRUNCATED, not the answer; got: "
                    f"{self.buf[-400:]!r}")
            if not chunk:
                raise EOFError(f"connection closed; got: {self.buf[-400:]!r}")
            self.buf += self._strip(chunk)

    def drain_quiet(self, idle=0.3, cap=3.0):
        """Read until the machine has said nothing for `idle` seconds.

        THE MARKER MUST NOT BE TYPED WHILE THE GUEST IS BUSY TALKING.
        The shell echoes every character it receives, so sending the
        framing line straight after a command that is about to print
        two kilobytes makes the guest echo and print at once -- and its
        input ring drops characters under exactly that load. Measured
        on the ASUS with `guictl menu --json`: 2 runs in 3, the third
        losing the marker and timing out on a machine that was working
        perfectly.

        Bounded by `cap` because a command that streams for a long time
        must not hold this forever: the marker is still the authority,
        and sending it into a quiet moment is an optimisation of the
        input path, not a substitute for the framing.
        """
        end = time.time() + cap
        while time.time() < end:
            try:
                self.s.settimeout(idle)
                chunk = self.s.recv(4096)
            except socket.timeout:
                return          # quiet for `idle` -- the moment to type into
            except OSError:
                return
            if not chunk:
                return
            self.buf += self._strip(chunk)

    def send_line(self, line):
        self.s.sendall(line.encode() + b"\r\n")


ANSI_RE = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]|\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)")
# The same alphabet, as a SPLIT: render() has to see the erase sequences
# rather than have them stripped, so it walks tokens instead of a
# scrubbed string. Capturing group, so re.split keeps the separators.
ANSI_TOKEN_RE = re.compile(r"(\x1b\[[0-9;?]*[A-Za-z]|\x1b\][^\x07\x1b]*(?:\x07|\x1b\\))")


def render(text):
    """Replay the byte stream the way a terminal would, into lines.

    CR IS NOT A LINE ENDING HERE, IT IS A SEEK, and treating it as one
    is what made the first version of this unreadable. The shared line
    editor (kernel/lib/klineedit.c) repaints the WHOLE line from column
    0 on every keystroke -- `vga_cursor_move()` is a non-destructive
    seek ring 3 cannot reach, so `\r` plus a rewrite is how it moves the
    cursor. Stripping the CRs concatenates forty partial repaints into
    one line of garbage; honouring them collapses the repaints onto each
    other and leaves the final state, which is what was on the screen.

    AND THE ERASE IS PART OF THAT REPAINT. The editor sends `\r`, then
    `ESC[J`, then the new text -- so a line that got SHORTER leaves the
    old tail behind unless the erase is honoured. Stripping every escape
    sequence, which this did, rendered `/$__done0__` as
    `/$__done0__one0__`: the marker was on the wire, the framing did not
    match it, and `remote.py exec` timed out on output that was sitting
    right there. Only the erases are interpreted; every other sequence
    is still dropped, because colour and cursor-shape changes do not
    move text.
    """
    lines, cur, pos = [], "", 0
    for tok in ANSI_TOKEN_RE.split(text):
        if not tok:
            continue
        if tok.startswith("\x1b"):
            # ESC[J / ESC[0J (to end of display) and ESC[K / ESC[0K (to
            # end of line) both mean "nothing after the cursor on this
            # line". The display-wide forms would also clear the lines
            # BELOW, which a stream being replayed into a list does not
            # have -- there is nothing after the cursor yet.
            if tok in ("\x1b[J", "\x1b[0J", "\x1b[K", "\x1b[0K"):
                cur = cur[:pos]
            continue
        for ch in tok:
            if ch == "\n":
                lines.append(cur)
                cur, pos = "", 0
            elif ch == "\r":
                pos = 0
            elif ch == "\b":
                pos = max(0, pos - 1)
            elif ch == "\x07":
                continue
            else:
                cur = cur[:pos] + ch + cur[pos + 1:]
                pos += 1
    if cur:
        lines.append(cur)
    return lines


def _wait_for(t, words, timeout=10.0):
    """Read until one of `words` (bytes) is in what arrived; which one, or None."""
    end = time.time() + timeout
    while time.time() < end:
        for w in words:
            if w in t.buf:
                return w
        try:
            t.s.settimeout(max(0.1, end - time.time()))
            chunk = t.s.recv(4096)
        except (socket.timeout, OSError):
            break
        if not chunk:
            break
        t.buf += t._strip(chunk)
    return None


def login_for(host):
    """(account, password) for `host`: SAUNAOS_REMOTE_PASSWORD (account
    `user`), else a `login <host> <account> <password>` line in
    local_info.txt -- the untracked file this network's details live in,
    never a tracked one. (None, None) when neither has one."""
    pw = os.environ.get("SAUNAOS_REMOTE_PASSWORD")
    if pw:
        return os.environ.get("SAUNAOS_REMOTE_ACCOUNT", "user"), pw
    info = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "local_info.txt")
    try:
        for line in open(info, encoding="utf-8", errors="replace"):
            f = line.split()
            if len(f) >= 4 and f[0] == "login" and f[1] == host:
                return f[2], f[3]
    except OSError:
        pass
    return None, None


def sign_in(t, host):
    """A machine with a password asks `login:` first (users D2c, telnetd
    starts /bin/login): answer it, then make the session ROOT with `sudo
    /bin/tosh` and the same password -- what every command here assumed of
    the old root telnet. A machine with no password gives a shell at once,
    and this does nothing."""
    # THE PROMPT MAY COME IN A LATER PACKET than the option bytes the
    # settle read caught: wait for it, or for a shell's prompt.
    if _wait_for(t, [b"login:", b"$ ", b"# "], timeout=8.0) != b"login:" and b"login:" not in t.buf:
        return
    account, pw = login_for(host)
    if not pw:
        raise RuntimeError(f"{host} asks for a login: set SAUNAOS_REMOTE_PASSWORD, or put "
                           f"`login {host} <account> <password>` in local_info.txt")
    t.buf = b""
    t.send_line(account)
    if _wait_for(t, [b"Password:"]) is None:
        raise RuntimeError(f"{host}: no Password: prompt after the account")
    t.buf = b""
    t.send_line(pw)
    got = _wait_for(t, [b"Login incorrect", b"$ ", b"# "], timeout=20.0)
    if got in (None, b"Login incorrect"):
        raise RuntimeError(f"{host}: the login was refused")
    t.buf = b""
    t.send_line("sudo /bin/tosh")
    if _wait_for(t, [b"password for"], timeout=10.0) is not None:
        t.buf = b""
        t.send_line(pw)
    time.sleep(1.0)
    t.drain_quiet()


class Session:
    """One shell session, with the marker framing `exec` documents.

    Its own class because `sync` runs dozens of commands and a session
    per command costs a TCP connect and a settle each time -- which is
    most of the wall clock when the commands themselves are `sum`.
    """

    def __init__(self, host, port, timeout):
        self.t = Telnet(host, port, timeout)
        self.timeout = timeout
        self._n = 0
        # Settle: wait for the shell to say something. A prompt is
        # whatever it is -- we never match on it, only on our markers.
        time.sleep(0.4)
        try:
            self.t.s.settimeout(2.0)
            self.t.buf += self.t._strip(self.t.s.recv(4096))
        except (socket.timeout, OSError):
            pass
        sign_in(self.t, host)


    def run(self, cmd, timeout=None):
        """Run one command, returning its output lines."""
        marker = f"__done{self._n}__"
        self._n += 1
        self.t.buf = b""
        self.t.send_line(cmd)
        # ...and only then the frame, once the machine has gone quiet --
        # see drain_quiet(). The marker echo is the frame; `echo` is a
        # /bin program, so this also proves the shell is still running
        # commands rather than sitting in one that never returned.
        self.t.drain_quiet()
        self.t.send_line(f"echo {marker}")
        lines = self.t.read_until_line(marker, timeout or self.timeout)
        # Drop what the shell echoed back at us -- the two command
        # lines we typed, each with a prompt in front of it -- and
        # any blank lines those left at the ends.
        # ONLY a prompt's line: output that merely ENDS with the command's
        # text is output (`user` lists a home of /home/user).
        def echoed(ln, typed):
            head = ln[:-len(typed)] if ln.endswith(typed) else None
            return head is not None and (not head.strip() or head.rstrip().endswith(("$", "#", ">")))
        lines = [ln for ln in lines if not echoed(ln, cmd) and not echoed(ln, f"echo {marker}")]
        while lines and not lines[0].strip():
            lines.pop(0)
        while lines and not lines[-1].strip():
            lines.pop()
        return lines

    def close(self):
        self.t.close()


def do_exec(host, port, commands, timeout):
    rc = 0
    try:
        sess = Session(host, port, timeout)
    except OSError as e:
        print(f"remote: {e}", file=sys.stderr)
        return 1
    try:
        for cmd in commands:
            lines = sess.run(cmd, timeout)
            if len(commands) > 1:
                print(f"--- {cmd} ---")
            print("\n".join(lines))
    except (TimeoutError, EOFError) as e:
        print(f"remote: {e}", file=sys.stderr)
        rc = 1
    finally:
        sess.close()
    return rc


def do_reboot(host, port, entry, list_only, wait, timeout):
    """Restart the machine, optionally into one GRUB entry for ONE boot
    (`reboot --entry` on the machine; GRUB clears the choice before it
    boots anything, so a bad entry costs one reset, not the machine).
    The session dropping IS the success reply -- as flash's reboot."""
    try:
        sess = Session(host, port, timeout)
    except OSError as e:
        print(f"remote: {e}", file=sys.stderr)
        return 1
    try:
        if list_only:
            print("\n".join(sess.run("reboot --entries", timeout)))
            return 0
        cmd = "reboot" if entry is None else f'reboot --entry "{entry}"'
        try:
            lines = sess.run(cmd, 5.0)
        except (TimeoutError, EOFError, OSError):
            lines = None           # the machine went away: it is restarting
        # A reboot under way says so before the session drops -- init's
        # "stopping the services" -- and is not a refusal.
        if lines is not None and not any("init is stopping" in ln for ln in lines):
            # Still here: the program refused (an unknown entry, a /boot
            # it could not write) and said why.
            print("\n".join(lines))
            return 1
    finally:
        sess.close()
    print("remote: rebooting" + ("" if entry is None else f" into {entry!r}"))
    if not wait:
        return 0
    # Bounded: a machine that does not come back is the answer, and a
    # boot that took the one-shot entry may be one without a shell.
    t0 = time.monotonic()
    time.sleep(5)
    while time.monotonic() - t0 < wait:
        try:
            s2 = Session(host, port, 5.0)
            s2.close()
            print(f"remote: back after {time.monotonic() - t0:.0f} s")
            return 0
        except OSError:
            time.sleep(2)
    print(f"remote: not back after {wait:.0f} s", file=sys.stderr)
    return 1


def do_update(host, port, url, reboot, wait, timeout):
    """System Update on the machine, from `url`, then (by default) the
    reboot that finishes it and the wait for the machine to come back --
    the whole "ship it to the laptop" round in one bounded command.

    THE UPDATE'S OUTPUT GOES TO A FILE ON THE MACHINE, never through this
    session: a kernel before the pty-write clamp (pty.c) parks any single
    terminal write over 4 KB for good, and `update` writes its release
    notes in one. A run that stalls anyway is cut off at `timeout` and the
    log's tail says which step it stopped at, instead of the session
    hanging with nothing to show."""
    log = "/var/tmp/remote-update.out"
    try:
        sess = Session(host, port, 15.0)
    except OSError as e:
        print(f"remote: {e}", file=sys.stderr)
        return 1
    stalled = False
    try:
        try:
            # -y: with no terminal to ask on, `update` refuses without it.
            # A machine still on a build before -y existed answers with
            # its usage line, and gets the old form.
            sess.run(f"update -y -vv --from {url} > {log}", timeout)
            if "usage:" in "\n".join(sess.run(f"head -n 2 {log}", 20.0)):
                sess.run(f"update --from {url} > {log}", timeout)
        except (TimeoutError, EOFError) as e:
            print(f"remote: update did not finish within {timeout:.0f} s ({e})", file=sys.stderr)
            stalled = True
    finally:
        sess.close()
    try:
        s2 = Session(host, port, 15.0)
        tail = s2.run(f"tail -n 6 {log}", 20.0)
        s2.close()
    except (OSError, TimeoutError, EOFError) as e:
        print(f"remote: could not read {log}: {e}", file=sys.stderr)
        return 1
    print("\n".join(tail))
    if stalled:
        return 1
    if not any("restart to finish" in ln.lower() for ln in tail):
        # "Updated to X." with nothing about a restart: done, and none needed.
        done = ("up to date", "nothing to", "updated to")
        return 0 if any(w in ln.lower() for ln in tail for w in done) else 1
    if not reboot:
        return 0
    rc = do_reboot(host, port, None, False, wait, timeout)
    if rc:
        return rc
    try:
        s3 = Session(host, port, 15.0)
        banner = s3.run("echo up", 10.0)
        s3.close()
        print("\n".join(ln for ln in banner if "SaunaOS" in ln))
    except (OSError, TimeoutError, EOFError):
        pass
    return 0


# --- TFTP ---------------------------------------------------------------
#
# OPTIONS ARE NEGOTIATED (RFC 2347), and the two that matter are
# `blksize` (RFC 2348) and `windowsize` (RFC 7440). Lock-step is not
# slow for the reason it looks slow -- the cost is a round trip, not
# bandwidth: a blocked server process resumes on the next 10 ms
# scheduler tick. Measured 2026-09-14, a whole `flash --force` to the
# ASUS moved ~57 MiB of 240 files in 210 s, about 280 KB/s or ~5 ms a
# block at blksize 1428. (An earlier note here said 32 ms a block; that
# was 512-byte blocks before blksize was negotiated, and quoting it
# extrapolates a flash six times longer than it takes.)
#
# `windowsize` IS NEGOTIATED NOW, at 3 -- the guest's tftpd.c caps it
# there (WINDOW_MAX), so three blocks fly per ACK and a round trip buys
# 3 * 1428 bytes instead of 512. This comment said "asks for a window of
# 1, so every block still costs a round trip" long after that stopped
# being true; the measurement above (~280 KB/s) is the CURRENT rate and
# already includes it.
#
# 8192 IS THE GUEST'S CEILING (tftpd.c's BLKSIZE_MAX), and past 1468 a
# block crosses the wire as IPv4 fragments that the guest reassembles.
# A server that answers with less gets less, and one that does not
# answer with an OACK gets the RFC 1350 defaults and everything still
# works -- which is what makes this safe against a stock tftpd, and
# against a guest built before fragmentation (it agrees to 1428).

OP_OACK = 6

BLKSIZE = 512            # RFC 1350's default, and the fallback
WANT_BLKSIZE = 8192      # see above
WANT_WINDOW = 3          # the guest's socket holds 3 datagrams -- see
                         # userland/services/tftpd/tftpd.c's WINDOW_MAX. Asking for
                         # more is answered with 3 anyway (the OACK says
                         # what was agreed), so this is belt and braces.


# A TFTP transfer gives up when nothing has MOVED it for this many
# timeouts -- silence or chatter alike.
STALL_ROUNDS = 6

# A put RESENDS ITS WINDOW after this long without progress, stale ACKs
# or not. It must stay well under tftpd's give-up (RETRIES * TIMEOUT_MS,
# 10 s): waiting out --timeout instead meant a lost block was resent only
# after the server had left, into its request port.
RESEND_S = 2.0


def _tftp_socket(timeout):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(timeout)
    return s


def _tftp_error(pkt):
    code = int.from_bytes(pkt[2:4], "big")
    msg = pkt[4:].split(b"\0")[0].decode("utf-8", "replace")
    return f"tftp error {code}: {msg}"


def _request(op, remote, opts):
    r = bytes([0, op]) + remote.encode() + b"\0octet\0"
    for k, v in opts.items():
        r += k.encode() + b"\0" + str(v).encode() + b"\0"
    return r


def _parse_oack(pkt):
    """The options the SERVER agreed to -- which may be fewer, or
    smaller, than were asked for. Anything it did not name is not in
    force, so the default stands (RFC 2347)."""
    got = {}
    fields = pkt[2:].split(b"\0")
    for i in range(0, len(fields) - 1, 2):
        k = fields[i].decode("utf-8", "replace").lower()
        v = fields[i + 1].decode("utf-8", "replace")
        if k:
            got[k] = v
    return got


def _negotiate(s, host, port, req, timeout):
    """Sends the request and reads the first reply. Returns
    (peer, blksize, window, first_pkt) -- first_pkt is None when the
    server OACKed, and the reply itself when it did not (a server with
    no option support answers the request directly, and that packet is
    data we must not drop)."""
    blksize, window = BLKSIZE, 1
    for _ in range(5):
        s.sendto(req, (host, port))
        try:
            pkt, addr = s.recvfrom(65536)
        except socket.timeout:
            continue
        if pkt[1] == OP_ERROR:
            raise RuntimeError(_tftp_error(pkt))
        if pkt[1] == OP_OACK:
            got = _parse_oack(pkt)
            if "blksize" in got:
                blksize = int(got["blksize"])
            if "windowsize" in got:
                window = int(got["windowsize"])
            return addr, blksize, window, None
        # No OACK: an option-unaware server. Its reply is already the
        # first ACK or the first data block.
        return addr, BLKSIZE, 1, pkt
    raise RuntimeError("no reply to the request")


def do_put(host, port, local, remote, timeout, quiet=False, drop_once=(), early=(),
           stats=None):
    """`drop_once` names blocks whose FIRST send is skipped -- a lost
    datagram on demand, for tools/tests/sweep/remote_test.py's recovery
    checks. `early` names blocks sent ahead of the rest of their window, the
    order fq_codel gives a last block that fits one frame. A `stats` dict
    gets `windows`, how many were sent: more than the file has is a resend."""
    drop_once = set(drop_once)
    # A HAND-NAMED seed/sync FILE DODGES THE FLASH'S OWN GUARD, and
    # sending one reads as the fix not working rather than as the fix
    # not being sent. See iso_guard.check_staged_file().
    iso_guard.assert_staged_file(local)
    with open(local, "rb") as f:
        data = f.read()
    s = _tftp_socket(timeout)
    req = _request(OP_WRQ, remote, {"blksize": WANT_BLKSIZE,
                                    "windowsize": WANT_WINDOW})
    try:
        peer, blksize, window, first = _negotiate(s, host, port, req, timeout)
        if first is not None and not (first[1] == OP_ACK
                                      and int.from_bytes(first[2:4], "big") == 0):
            raise RuntimeError("server did not acknowledge the write request")

        total = (len(data) + blksize - 1) // blksize
        if len(data) % blksize == 0:
            total += 1        # a final short (empty) block ends it
        acked = 0             # blocks the server has confirmed
        quiet_since = time.time()
        sent_bytes = 0
        # PROGRESS BOUNDS THIS, NOT ONLY SILENCE. `tries` counts quiet
        # waits, and any reply resets nothing towards it -- so a server
        # repeating a stale ACK kept the loop resending one window forever.
        stall = time.time() + timeout * STALL_ROUNDS

        while acked < total:
            if time.time() > stall:
                raise RuntimeError(f"no progress past block {acked} in "
                                   f"{timeout * STALL_ROUNDS:.0f}s -- the server "
                                   "answers, but nothing it says moves the transfer")
            # Send one window without waiting -- this is the whole point
            # of RFC 7440. A 16-deep window is 16 blocks per round trip
            # rather than one.
            n = min(window, total - acked)
            if stats is not None:
                stats["windows"] = stats.get("windows", 0) + 1
            for b in sorted(range(acked + 1, acked + 1 + n), key=lambda b: b not in early):
                if b in drop_once:
                    drop_once.discard(b)
                    continue
                payload = data[(b - 1) * blksize: b * blksize]
                s.sendto(bytes([0, OP_DATA]) + (b & 0xFFFF).to_bytes(2, "big")
                         + payload, peer)
            # A STALE ACK MEANS LISTEN AGAIN, NEVER SEND AGAIN. Resending
            # the window on every ACK that moved nothing is RFC 1123's
            # Sorcerer's Apprentice: each resend draws more stale ACKs,
            # each of those another window -- a 3 MB put to a fast machine
            # moved ~330,000 frames for ~2,200. So the resend is paced by
            # the CLOCK, once per RESEND_S, and no reply shortens it.
            before = acked
            heard = False     # a stale ACK is not silence: the stall bounds it
            resend_at = time.time() + min(timeout, RESEND_S)
            while acked == before and time.time() < resend_at:
                s.settimeout(max(0.01, resend_at - time.time()))
                try:
                    pkt, src = s.recvfrom(65536)
                except socket.timeout:
                    break
                if src != peer:
                    continue  # not our TID (RFC 1350): never its verdict
                heard = True
                if pkt[1] == OP_ERROR:
                    raise RuntimeError(_tftp_error(pkt))
                if pkt[1] != OP_ACK:
                    continue
                a = int.from_bytes(pkt[2:4], "big")
                # A PARTIAL ACK IS THE RECOVERY PATH, not an error: it says
                # how far the server got, and the next window starts there.
                if a == (acked + n) & 0xFFFF:
                    acked += n
                elif ((a - acked) & 0xFFFF) <= n:
                    acked += (a - acked) & 0xFFFF
            if acked == before:
                if heard:
                    quiet_since = time.time()
                elif time.time() - quiet_since > timeout * 5:
                    raise RuntimeError(f"no ACK after block {acked}")
                continue
            quiet_since = time.time()
            stall = time.time() + timeout * STALL_ROUNDS
            sent_bytes = min(acked * blksize, len(data))
    finally:
        s.close()
    if not quiet:
        print(f"remote: put {local} -> {remote}, {sent_bytes} bytes")
    return 0


def do_screenshot(a, host, tport, fport, timeout):
    """What the real machine's screen looks like, as a file on this one.

    THE ONLY WAY TO SEE A BARE-METAL SCREEN FROM HERE. `vm.py` drives a
    QEMU guest and can ask QMP for a screendump; the laptop has no such
    channel and nobody is sitting in front of it. So the capture is taken
    BY THE MACHINE -- /bin/screenshot, an ordinary program that asks the
    compositor for pixels -- and fetched over the same TFTP link
    everything else here uses.

    PNG by default, because the point is to open it on THIS machine and
    nothing here decodes QOI. The guest writes it; there is no host-side
    conversion step to go wrong.

    /var/tmp, never /tmp: the latter is a ramfs mount, and TFTP reads the
    file back through the filesystem a moment later -- which works either
    way, but "anything that must survive is on the disk" is the rule and
    a screenshot is worth keeping if the fetch fails.
    """
    fmt = a.format
    if not fmt:
        fmt = "qoi" if a.local.lower().endswith(".qoi") else "png"
    remote = f"/var/tmp/remote-shot.{fmt}"

    cmd = f"screenshot -f {fmt}"
    if a.window:
        cmd += " -w"
    if a.pointer:
        cmd += " -p"
    if a.scanout:
        cmd += " -s"
    if a.region:
        cmd += f" -r {a.region}"
    if a.delay:
        cmd += f" -d {a.delay}"
    cmd += f" {remote}"

    sess = Session(host, tport, timeout)
    try:
        out = sess.run(cmd, timeout)
        sess.run("sync", timeout)
    finally:
        sess.close()
    # The command is SILENT when it succeeds with a named path, so any
    # output at all is the failure -- which is why this reports what it
    # said rather than only that the fetch found nothing.
    for line in out:
        if line.startswith("screenshot:"):
            print(f"remote: {line}", file=sys.stderr)
            return 1

    rc = do_get(host, fport, remote, a.local, timeout)
    if rc == 0:
        print(f"{a.local} ({os.path.getsize(a.local)} bytes)")
    return rc


def _windows(sess, timeout):
    """`guictl windows --json`'s list; [] when it did not parse (a klog
    line through the reply, a desktop between frames)."""
    for line in reversed(sess.run("guictl windows --json", timeout)):
        try:
            return json.loads(line).get("windows", [])
        except ValueError:
            continue
    return []


def do_launch(a, host, tport, fport, timeout):
    """A program started BY THE SIGNED-IN DESKTOP, as its own launch.

    The session here is root (sign_in()), and a program root starts reads
    root's settings and is no part of the person's session. `runuser
    --desktop` hands the command to the desktop instead -- the child is
    the desktop's, with its account, session, seat and environment
    (docs/commands/runuser.md) -- and prints the pid. This waits for a
    window with a presented first frame: the one titled --title, else the
    first one that pid owns. A single-instance app's second copy hands
    over to the window already open and exits, so name its --title.
    """
    cmd = "runuser --desktop " + (f"-u {shlex.quote(a.user)} " if a.user else "")
    cmd += " ".join(shlex.quote(w) for w in a.command)
    sess = Session(host, tport, timeout)
    try:
        out = sess.run(cmd, timeout)
        pid = int(out[-1]) if out and out[-1].strip().isdigit() else 0
        if not pid:
            print("remote: " + ("\n".join(out) or "runuser said nothing"), file=sys.stderr)
            return 1
        print(f"launched pid {pid}")
        win = None
        deadline = time.time() + a.wait
        while time.time() < deadline:
            for w in _windows(sess, timeout):
                mine = w.get("title") == a.title if a.title else w.get("client_pid") == pid
                if mine and w.get("first_frame", {"w": 1}).get("w", 1) > 0:
                    win = w
                    break
            if win:
                break
            time.sleep(0.3)
    finally:
        sess.close()
    if not win:
        want = f'"{a.title}"' if a.title else f"pid {pid}"
        print(f"remote: no window from {want} within {a.wait:g} s", file=sys.stderr)
        return 1
    print(f'window "{win.get("title")}" (pid {win.get("client_pid")})')
    if not a.shot:
        return 0
    shot = argparse.Namespace(local=a.shot, format=None, window=False, pointer=False,
                              scanout=False, region=None, delay=0)
    return do_screenshot(shot, host, tport, fport, timeout)


def do_get(host, port, remote, local, timeout, drop_ack_once=(), stale_ack_once=()):
    """`drop_ack_once` names window-closing blocks whose ACK is not sent
    the first time (the server's timeout resend); `stale_ack_once`, blocks
    after which an ACK for the previous window goes out as well (a stray
    packet) -- tools/tests/sweep/remote_test.py's download checks."""
    drop_ack_once, stale_ack_once = set(drop_ack_once), set(stale_ack_once)
    s = _tftp_socket(timeout)
    req = _request(OP_RRQ, remote, {"blksize": WANT_BLKSIZE,
                                    "windowsize": WANT_WINDOW,
                                    "tsize": 0})
    out = bytearray()
    try:
        peer, blksize, window, first = _negotiate(s, host, port, req, timeout)
        if first is None:
            # An OACK is acknowledged with ACK 0 before any data flows.
            s.sendto(bytes([0, OP_ACK, 0, 0]), peer)
            pending = None
        else:
            pending = first

        expect = 1
        acked = 0
        tries = 0
        last_nudge = 0.0
        stall = time.time() + timeout * STALL_ROUNDS   # see do_put()
        while True:
            if time.time() > stall:
                raise RuntimeError(f"no progress past block {expect - 1} in "
                                   f"{timeout * STALL_ROUNDS:.0f}s -- the server "
                                   "answers, but nothing it sends is the next block")
            if pending is not None:
                pkt, pending = pending, None
            else:
                try:
                    pkt, src = s.recvfrom(65536)
                except socket.timeout:
                    tries += 1
                    if tries > 5:
                        raise RuntimeError(f"no block {expect}")
                    # Tell the server where we got to, so it resumes
                    # there rather than waiting on an ACK we never sent.
                    s.sendto(bytes([0, OP_ACK]) + (acked & 0xFFFF).to_bytes(2, "big"),
                             peer)
                    continue
                if src != peer:
                    continue      # not our TID -- see do_put()
            tries = 0
            if pkt[1] == OP_ERROR:
                raise RuntimeError(_tftp_error(pkt))
            if pkt[1] != OP_DATA:
                continue
            b = int.from_bytes(pkt[2:4], "big")
            if b != (expect & 0xFFFF):
                # A gap or a duplicate: do not advance, but say where we
                # are. A duplicate is the server resending a window whose
                # ACK was lost, and it gives up (tftpd: a few 2 s retries)
                # long before our own timeout would re-ACK. Rate-limited,
                # so a resent window costs one ACK, not one per block.
                now = time.time()
                if now - last_nudge > 0.25:
                    last_nudge = now
                    s.sendto(bytes([0, OP_ACK]) + (acked & 0xFFFF).to_bytes(2, "big"), peer)
                continue
            payload = pkt[4:]
            out += payload
            expect += 1
            stall = time.time() + timeout * STALL_ROUNDS
            final = len(payload) < blksize
            if b in stale_ack_once:
                stale_ack_once.discard(b)
                s.sendto(bytes([0, OP_ACK]) + (acked & 0xFFFF).to_bytes(2, "big"), peer)
            if final or (expect - 1 - acked) >= window:
                acked = expect - 1
                if b in drop_ack_once:      # sent, as far as we know, and lost
                    drop_ack_once.discard(b)
                    continue
                s.sendto(bytes([0, OP_ACK]) + (acked & 0xFFFF).to_bytes(2, "big"),
                         peer)
            if final:
                break
    finally:
        s.close()
    with open(local, "wb") as f:
        f.write(out)
    print(f"remote: get {remote} -> {local}, {len(out)} bytes")
    return 0



# --- sync ---------------------------------------------------------------
#
# WHY NOT JUST PUSH EVERYTHING. `/bin` is ~24 MB across ~90 files, and
# TFTP to the laptop runs about 430 KB/s, so a blind push is a couple of
# minutes every time -- for a change that usually moves three binaries.
# The pieces to do better already exist: `/bin/sum` (with libhash.so)
# can hash the machine's own files, so the host can ask what is already
# right and send only what is not. rsync's idea, minus the rolling
# checksum, which buys nothing for files this size.
#
# CRC32 AND SIZE, NOT SHA-256. This decides whether to re-send a file
# the developer just built, not whether to trust one -- and crc32 is
# what the guest computes fastest. The size is carried alongside because
# crc32 collides readily on adversarial input and essentially never on
# (crc, size) for two builds of the same program. `sum -a sha256` is
# there if a reason to distrust it ever turns up.
#
# ONE SESSION FOR EVERY QUERY, one TFTP transfer per file that differs.
# The `sum` calls are batched because a shell line has a length limit
# and 90 paths do not fit in one.

# THE COMMAND LINE IS 128 BYTES, so the manifest goes over as a FILE.
# `KLINE_MAX` (kernel/include/api/klineedit.h) bounds a shell line, and
# a `sum` with a dozen paths runs past it -- the line is TRUNCATED
# mid-path, so every file after the cut reports "no such file" and looks
# like it needs sending. The first version batched by path COUNT and
# re-sent 51 of 86 files on a second run against a machine that was
# already correct. `sum -c LISTFILE` reads the expected checksums from a
# file instead, which is one command whatever the tree's size.

# /var/tmp, not /tmp: this file's whole job is to still be there on the
# NEXT run, so `sync` can send only what differs, and /tmp on the target
# is a ramfs mount now. /var/tmp is the FHS's "scratch that survives".
SUMS_REMOTE = "/var/tmp/sync.sums"


# --- a push the file server may not make itself ---------------------------
#
# tftpd RUNS AS AN ORDINARY ACCOUNT (User=user), so /bin, /usr, /etc, /lib and
# /boot refuse it. A push there is two steps, as Ansible's `become` copies: the
# files go up to a folder anybody may write, and the ROOT session sign_in()
# made checks them and moves them into place, with a script it runs once.
#
# A FILE RUNNING PROGRAMS PAGE IN BY PATH IS NEVER REPLACED LIVE (a library, a
# font: update_paged_by_path(), kernel/include/abi/update_abi.h). It is staged
# as System Update stages it -- `<path>.upd` and a line in the pending list --
# and the kernel renames it into place at the next boot, before init.
PUSH_DIR = "/var/tmp/remote-push"
PENDING = "/var/lib/update/pending"
REBOOT_REQUIRED = "/var/lib/update/reboot-required"
PAGED_BY_PATH = ("/lib/", "/usr/share/fonts/")

NOT_ROOT = ("the machine's file server may not write there, and this telnet session is "
            "not root.\nremote: Give the account a password on the machine (`passwd`) and "
            "remote.py its login\nremote: (SAUNAOS_REMOTE_PASSWORD, or a `login` line in "
            "local_info.txt).")


def _is_root(sess, timeout):
    return [ln.strip() for ln in sess.run("id -u", timeout)] == ["0"]


def _push_script(files, dirs, removed, at_boot, kernel=None):
    """(the script, the pending list) for `files`, a list of (name in
    PUSH_DIR, path on the machine). `kernel` is (sha256, keep_old): keep_old on
    a rescue boot, where kernel.old is the kernel that works."""
    q = shlex.quote

    def waits(path):
        return at_boot or path.startswith(PAGED_BY_PATH)
    pending = [path for _n, path in files if waits(path)]
    pending += ["-" + path for path in removed if waits(path)]
    out = [
        f"P={PUSH_DIR}",
        'fail() { echo "push-failed: $*"; exit 1; }',
        # THIS mv, not /bin's: a live push may replace that one with a build
        # that needs the libraries still waiting for the restart.
        'cp /bin/mv "$P/mv" || fail "no mv"',
        # A replaced file keeps its mode (/etc/shadow's 0640), except a
        # program, whose mode on the machine may be a stale 0644.
        'place() { [ -d "$2" ] && fail "$2 is a directory"',
        '  case "$2" in ' + "|".join(f"/{d}/*" for d in EXEC_DIRS) + ') ;;',
        '    *) [ -e "$2" ] && chmod --reference="$2" "$P/$1" ;; esac',
        '  "$P/mv" "$P/$1" "$2$3" || fail "$2"; }',
    ]
    out += [f"mkdir -p {q(d)} || fail {q(d)}" for d in dirs]
    out += [f"place {n} {q(path)} .upd" for n, path in files if waits(path)]
    out += [f"place {n} {q(path)} ''" for n, path in files if not waits(path)]
    out += [f"rm -f {q(path)} || fail {q(path)}" for path in removed if not waits(path)]
    out += [f"mkdir -p {os.path.dirname(PENDING)}"] if pending or kernel else []
    if pending:
        out += [f'"$P/mv" "$P/pending" {PENDING} || fail {PENDING}', "sync"]
    if kernel:
        want, keep_old = kernel
        k = f"{BOOT_DIR}/kernel"
        # A failure takes the pending list back: the new userland on the old
        # kernel is the mismatch the reboot exists to avoid.
        out += [f'kfail() {{ rm -f {k}.bin.upd {PENDING if pending else ""}; fail "$*"; }}']
        # Room first; kernel.bin is running and stays.
        out += [] if keep_old else [f"rm -f {k}.old"]
        out += [f'cp "$P/kernel" {k}.bin.upd || kfail "no room for the kernel"',
                f"set -- $(sum -a sha256 {k}.bin.upd)",
                f'[ "$1" = {want} ] || kfail "the kernel did not copy intact"',
                f'rm -f {k}.bin || kfail "{k}.bin"' if keep_old else
                f'"$P/mv" {k}.bin {k}.old || kfail "could not keep the running kernel"',
                f'"$P/mv" {k}.bin.upd {k}.bin || {{ '
                + ("" if keep_old else f'"$P/mv" {k}.old {k}.bin; ')
                + f'kfail "{k}.bin"; }}',
                # A soft restart would keep the old kernel under all this.
                f": > {REBOOT_REQUIRED}"]
    out += ["sync", "echo push-ok"]
    return "\n".join(out) + "\n", "".join(p + "\n" for p in pending)


def _push(sess, host, tftp_port, files, dirs, removed, timeout, at_boot=False,
          kernel=None):
    """Put `files`, (local, path on the machine) pairs, in place as root.
    `kernel` is (local file, sha256, keep_old). Answers how many paths wait
    for the next boot; raises RuntimeError with nothing replaced when an upload
    or its check fails."""
    # The updater refuses to start over a waiting list, and so does this: a
    # second list would replace the first and strand what it staged.
    if any(ln.startswith(("/", "-/")) for ln in sess.run(f"cat {PENDING}", timeout)):
        raise RuntimeError("an update is already waiting for a restart -- restart the "
                           "machine first (`remote.py reboot`)")
    slow = max(timeout, PLACE_TIMEOUT)
    sess.run(f"rm -rf {PUSH_DIR}", slow)
    sess.run(f"mkdir -m 1777 {PUSH_DIR}", timeout)
    try:
        names = [(str(i), path) for i, (_local, path) in enumerate(files)]
        script, pending = _push_script(names, dirs, removed, at_boot,
                                       kernel and kernel[1:])
        up = [(n, local) for (n, _path), (local, _p) in zip(names, files)]
        with tempfile.TemporaryDirectory(prefix="remote_push_") as tmp:
            made = [("run", script)] + ([("pending", pending)] if pending else [])
            for name, text in made:
                with open(os.path.join(tmp, name), "w") as f:
                    f.write(text)
                up.append((name, os.path.join(tmp, name)))
            if kernel:
                up.append(("kernel", kernel[0]))
            sums = ""
            for name, local in up:
                with open(local, "rb") as f:
                    sums += f"{hashlib.sha256(f.read()).hexdigest()}  {PUSH_DIR}/{name}\n"
            with open(os.path.join(tmp, "sums"), "w") as f:
                f.write(sums)
            for i, (name, local) in enumerate(up + [("sums", os.path.join(tmp, "sums"))]):
                do_put(host, tftp_port, local, f"{PUSH_DIR}/{name}", timeout, quiet=True)
                if i < len(files):
                    print(f"remote: sent {files[i][1]}")

        # ROOT'S FROM HERE, AND CHECKED AFTER THAT, not before: any program of
        # the file server's account could write here until now, and root is
        # about to run one of these files and install the rest.
        sess.run(f"chown -R root:root {PUSH_DIR}", slow)
        sess.run(f"chmod 755 {PUSH_DIR}", timeout)
        if _sha256(sess, f"{PUSH_DIR}/sums", timeout) != hashlib.sha256(sums.encode()).hexdigest():
            raise RuntimeError("the checksum list did not arrive intact -- nothing was replaced")
        ok = {ln[:-len(": OK")] for ln in sess.run(f"sum -a sha256 -c {PUSH_DIR}/sums", slow)
              if ln.endswith(": OK")}
        bad = [name for name, _local in up if f"{PUSH_DIR}/{name}" not in ok]
        if bad:
            raise RuntimeError(f"{len(bad)} of {len(up)} files did not arrive intact -- "
                               "nothing was replaced")
        said = sess.run(f"sh {PUSH_DIR}/run", slow)
        if "push-ok" not in [ln.strip() for ln in said]:
            raise RuntimeError("the machine could not put the files in place: "
                               + (" / ".join(ln.strip() for ln in said[-4:]) or "it said nothing"))
        return pending.count("\n")
    finally:
        try:
            sess.run(f"rm -rf {PUSH_DIR}", slow)
        except (TimeoutError, EOFError, OSError):
            pass


def _say_waiting(n):
    if n:
        print(f"remote: {n} file(s) wait for the next restart -- running programs have the "
              "old ones mapped (`remote.py reboot`)")


def do_put_as_root(host, telnet_port, tftp_port, local, remote, timeout):
    """`put`: straight through the file server where its account may write, else
    through the holding folder and a root session."""
    try:
        return do_put(host, tftp_port, local, remote, timeout)
    except RuntimeError as e:
        if not str(e).startswith("tftp error 2"):
            raise
    remote = "/" + remote.lstrip("/")
    sess = Session(host, telnet_port, timeout)
    try:
        if not _is_root(sess, timeout):
            raise RuntimeError(NOT_ROOT)
        waiting = _push(sess, host, tftp_port, [(local, remote)], [], [], timeout)
    finally:
        sess.close()
    print(f"remote: put {local} -> {remote}, {os.path.getsize(local)} bytes, as root")
    _say_waiting(waiting)
    return 0


def _local_manifest(local_dir):
    """(relative path -> (crc32, size)) for everything under `local_dir`."""
    out = {}
    for root, _dirs, files in os.walk(local_dir):
        for name in sorted(files):
            full = os.path.join(root, name)
            if os.path.islink(full):
                continue
            rel = os.path.relpath(full, local_dir)
            data = open(full, "rb").read()
            out[rel.replace(os.sep, "/")] = (zlib.crc32(data), len(data))
    return out


def _remote_mismatches(sess, host, tftp_port, remote_dir, want, timeout,
                       missing_only=False):
    """Which of `want` the machine does NOT already have, byte for byte.

    Asks the machine rather than trusting a local record of what was
    sent: a record is a second source of truth, and the case that
    matters most -- somebody rebuilt and did not deploy -- is exactly
    when it would be wrong.
    """
    base = remote_dir.rstrip("/")
    lines = "".join(f"{crc} {size} {base}/{rel}\n"
                    for rel, (crc, size) in sorted(want.items()))
    tmp = os.path.join(tempfile.gettempdir(), "saunaos_sync.sums")
    with open(tmp, "w") as f:
        f.write(lines)
    if do_put(host, tftp_port, tmp, SUMS_REMOTE, timeout, quiet=True):
        raise RuntimeError("could not send the checksum manifest")

    # EVERY FILE ASKED ABOUT MUST COME BACK WITH A VERDICT. The manifest
    # can still be in flight when `sum -c` runs ("sum: ...: no such file"),
    # and a reply with no result lines once read as "nothing differs" --
    # a sync that sent nothing and said "already up to date".
    for _attempt in range(10):
        bad, seen = [], set()
        for line in sess.run(f"sum -c {SUMS_REMOTE}", timeout):
            # "<path>: OK", "<path>: FAILED", "<path>: FAILED open or read".
            # Its own summary lines start with "sum:" and are not results.
            if line.startswith("sum:") or ": " not in line:
                continue
            path, _, verdict = line.rpartition(": ")
            if not path.startswith(base + "/"):
                continue
            rel = path[len(base) + 1:]
            seen.add(rel)
            if verdict.startswith("OK"):
                continue
            # "FAILED open or read" is ABSENT; a bare "FAILED" is PRESENT AND
            # DIFFERENT. `sum` is the only thing that tells those apart
            # cheaply, and for /etc they mean opposite things -- see
            # do_sync()'s missing_only.
            if is_conffile(path, missing_only) and not verdict.startswith("FAILED open"):
                continue
            bad.append(rel)
        if seen >= set(want):
            return bad
        time.sleep(0.5)
    raise RuntimeError(f"`sum -c {SUMS_REMOTE}` answered for {len(seen)} of "
                       f"{len(want)} files -- the checksum manifest never arrived whole")


def _remote_files(sess, remote_dir, timeout):
    """Every FILE under `remote_dir` on the machine, as relative paths.

    Parsed from `ls -R`: the first directory's names come with no
    header, each later one under a `/path:` line, and a directory's name
    ends in `/`.
    """
    base = remote_dir.rstrip("/")
    cur, out = base, set()
    for line in sess.run(f"ls -R {base}", timeout):
        name = line.strip()
        if not name:
            continue
        if name.startswith("/") and name.endswith(":"):
            cur = name[:-1].rstrip("/")
            continue
        if name.endswith("/"):
            continue
        full = f"{cur}/{name}"
        if full.startswith(base + "/"):
            out.add(full[len(base) + 1:])
    return out


def _tree_diff(sess, host, tftp_port, local_dir, remote_dir, timeout,
               missing_only=False, force=False, delete=False):
    """(want, files to send, folders to make, files to delete) that turn the
    machine's `remote_dir` into `local_dir`, every path absolute there but
    `want`'s, which is _local_manifest()'s."""
    base = remote_dir.rstrip("/")
    want = _local_manifest(local_dir)
    # `force` sends the whole tree, comparing nothing: the comparison
    # runs the MACHINE's `sum`, which a machine in doubt may get wrong.
    todo = sorted(want) if force else \
        _remote_mismatches(sess, host, tftp_port, remote_dir, want, timeout, missing_only)
    # Every folder a file needs, THE ROOT INCLUDED, parents first: a first
    # sync to a path that did not exist once wrote every file into nowhere.
    # And every local folder, files or not: /home/user/Desktop ships empty by
    # design, and the machine still needs it.
    dirs = {base or "/"}
    for r in todo:
        d = os.path.dirname(r)
        while d:
            dirs.add(f"{base}/{d}")
            d = os.path.dirname(d)
    for root, subdirs, _files in os.walk(local_dir):
        for d in subdirs:
            rel = os.path.relpath(os.path.join(root, d), local_dir)
            dirs.add(f"{base}/" + rel.replace(os.sep, "/"))
    extra = sorted(_remote_files(sess, remote_dir, timeout) - set(want)) if delete else []
    return (want, [(os.path.join(local_dir, r.replace("/", os.sep)), f"{base}/{r}") for r in todo],
            sorted(dirs, key=lambda x: (x.count("/"), x)), [f"{base}/{r}" for r in extra])


def _say_diff(want, files, extra, delete):
    kb = sum(os.path.getsize(local) for local, _path in files) / 1024.0
    print(f"remote: {len(want)} file(s), {len(files)} to send ({kb:.0f} KB)"
          + (f", {len(extra)} to delete" if delete else ""))


def do_sync(host, telnet_port, tftp_port, local_dir, remote_dir, timeout,
            dry_run=False, missing_only=False, force=False, delete=False):
    """`missing_only` sends only what the machine does NOT already have.

    `delete` also removes the machine's files that the local tree does
    not have -- rsync's `--delete`, and opt-in for the same reason: a
    tree that is not wholly the build's (/home holds the WADs and games the
    machine downloaded, /etc its configuration) must never be pruned.
    Files only; an emptied directory stays.

    That is dpkg's conffile rule, and it is what /etc needs: a new
    service or setting descriptor has to ARRIVE, while a file the
    machine already has is its CONFIGURATION -- overwriting it would
    throw away whatever was set on that machine.

    A root session puts the files in place itself (_push()); without one
    the file server writes them, where its own account may.
    """
    if not os.path.isdir(local_dir):
        print(f"remote: {local_dir} is not a directory", file=sys.stderr)
        return 1
    try:
        sess = Session(host, telnet_port, timeout)
    except OSError as e:
        print(f"remote: {e}", file=sys.stderr)
        return 1
    waiting = 0
    try:
        want, files, dirs, extra = _tree_diff(sess, host, tftp_port, local_dir, remote_dir,
                                              timeout, missing_only, force, delete)
        _say_diff(want, files, extra, delete)
        if dry_run:
            base = remote_dir.rstrip("/")
            for _local, path in files:
                print(f"  would send {path[len(base) + 1:]}")
            for path in extra:
                print(f"  would delete {path[len(base) + 1:]}")
            return 0
        for path in extra:
            print(f"remote: deleting {path}")
        if _is_root(sess, timeout):
            if files or extra:
                waiting = _push(sess, host, tftp_port, files, dirs, extra, timeout)
                # A person's own folder stays theirs: root made these files.
                home = re.match(r"/home/([^/]+)/", remote_dir.rstrip("/") + "/")
                if home:
                    sess.run(f"chown -R {home.group(1)} {remote_dir}", timeout)
            else:
                for d in dirs:
                    sess.run(f"mkdir -p {d}", timeout)
        else:
            for d in dirs:
                sess.run(f"mkdir {d}", timeout)
            for path in extra:
                sess.run(f"rm {path}", timeout)
            for sent, (local, path) in enumerate(files):
                try:
                    do_put(host, tftp_port, local, path, timeout)
                except RuntimeError as e:
                    print(f"remote: FAILED at {path} after {sent} file(s)", file=sys.stderr)
                    raise RuntimeError(NOT_ROOT if str(e).startswith("tftp error 2")
                                       else str(e)) from e
        print(f"remote: sent {len(files)} file(s)" if files else "remote: already up to date")
        _mark_executable(sess, local_dir, remote_dir, timeout)
        _say_waiting(waiting)
    except (TimeoutError, EOFError, RuntimeError) as e:
        print(f"remote: {e}", file=sys.stderr)
        return 1
    finally:
        sess.close()
    return 0


# Directories whose contents must be executable, as the host seeder
# spells it (tools/build/tfs3_writer.py's EXEC_DIRS). Kept in step by hand
# rather than imported, because that module is about writing an IMAGE
# and this one is about a running machine.
EXEC_DIRS = ("bin", "tests")


def _mark_executable(sess, local_dir, remote_dir, timeout):
    """chmod 755 the build's programs under /bin and /tests on the target.

    **A SYNC CANNOT LEAVE THE MODE TO WHATEVER THE FILE HAS.** A file that
    did NOT change is not re-sent, so it keeps the mode it was written with,
    possibly several defaults ago. That left /bin/cat at 0644 on the laptop
    after a full --force flash, and dash refuses a file with no execute bit
    (EACCES), so the shell could not run a single external command. So every
    file is named, not only the ones just sent.
    """
    # `sync seed/sync /` has bin/ as a subfolder; `sync seed/sync/bin /bin` IS it.
    base = remote_dir.rstrip("/")
    top = base.strip("/").split("/")[0]
    names = []
    for local_d, remote_d in ([(local_dir, base)] if top in EXEC_DIRS else
                              [(os.path.join(local_dir, d), f"{base}/{d}") for d in EXEC_DIRS]):
        if os.path.isdir(local_d):
            names += [f"{remote_d}/{f}" for f in sorted(os.listdir(local_d))
                      if os.path.isfile(os.path.join(local_d, f))]
    # Many to a command: one each was a telnet round trip per program. Short
    # enough for a terminal line (4096 bytes, canonical mode).
    for i in range(0, len(names), 40):
        # Not fatal: a filesystem may store no modes at all.
        sess.run("chmod 755 " + " ".join(names[i:i + 40]), timeout)
    if names:
        print(f"remote: marked {len(names)} file(s) executable")


def _boot_device(sess, timeout):
    """The block device mounted at /boot, and whether it is writable."""
    for ln in sess.run("mount", timeout):
        f = ln.split()
        if len(f) >= 4 and f[1] == "/boot":
            return f[0], f[3]
    return None, None


# Where kernel.bin and grub/ are.
BOOT_DIR = "/boot"


def _grub_timeout_ok(sess, timeout):
    """True if grub.cfg draws a menu -- see do_flash's docstring.

    Asked with `grep` rather than `cat`: the config is a few KB of
    commentary and reading it whole over telnet outruns the session
    timeout, which reads as the machine not answering.

    THE PATTERN IS ONE WORD BECAUSE `tosh` DOES NOT QUOTE -- it splits
    a line on whitespace and hands the pieces over as they are, so
    `'^set timeout='` arrives as two arguments and grep reads the
    second as a filename. Anchoring is done here instead.
    """
    for ln in sess.run(f"grep timeout {BOOT_DIR}/grub/grub.cfg", timeout):
        t = ln.strip()
        if t.startswith("set timeout=") and t != "set timeout=0":
            return True
    return False


def _core_modules(sess, timeout):
    """What the machine's INSTALLED bootloader can do, as a set of GRUB
    module names -- empty when nothing says.

    The record beside the core (/boot/grub/core.modules, base/ubootrefresh.h;
    /etc/grub-core.modules on a machine refreshed before it moved) is the
    only readable account: core.img sits in raw sectors nothing can open
    and is lzma-compressed besides. A machine with neither reads as
    "cannot be shown to have gzio" -- the safe direction, since the
    consequence of being wrong is a dead default menu entry.
    """
    # The FIRST record that exists, in ubootrefresh_record()'s order: a
    # stale /etc stamp must not lend a module the core on /boot lacks.
    for path in ("/boot/grub/core.modules", "/etc/grub-core.modules"):
        mods = set()
        for ln in sess.run(f"cat {path}", timeout):
            t = ln.strip()
            if not t or ":" in t or t.startswith("grub-version="):   # an error line names the path
                continue
            mods.update(t.split())
        if mods:
            return mods
    return set()


def _sha256(sess, remote, timeout):
    for ln in sess.run(f"sum -a sha256 {remote}", timeout):
        f = ln.split()
        if len(f) == 2 and len(f[0]) == 64:
            return f[0]
    return None


# What `make iso` stages, and where each tree lives on the machine. The
# kernel is only half of a build: a change to a syscall ABI struct moves
# fields under binaries compiled against the old layout, and the failure
# is not a crash -- it is a machine that boots perfectly and cannot be
# given an address. That happened, from this tool, on 2026-09-05.
# /etc IS IN THE LIST AND IS SYNCED NEW-FILES-ONLY (do_sync's
# missing_only), which is dpkg's conffile rule. It has to be here at all
# because a NEW service or setting descriptor otherwise never reaches a
# machine: `flash` replaced the kernel and the binaries, the machine
# came up perfectly, and the feature simply was not there -- which is
# how the `tmpfs` service was found missing on both laptops on
# 2026-09-06, with /tmp still on disk and nothing saying why. And it has
# to be new-files-only because everything else under /etc is that
# machine's CONFIGURATION; sending the staged copy would throw away
# whatever was set on it.
#
# (staged subdirectory, path on the machine, new files only)
# /home is NEW FILES ONLY like /etc: the desktop folder has to EXIST on
# the machine, and what a person put in it is theirs.
# `install` IS A TREE LIKE ANY OTHER, and leaving it out meant a machine
# could never hand on a bootloader newer than the one it was installed
# with: the laptop's /install/core.img was three weeks stale, from before
# `gzio` joined CORE_MODULES, which is also the image `install
# --bootloader` writes.
#
# THE SETTINGS' DECLARATIONS ARE /usr's, not /etc's (/usr/share/settings):
# shipped metadata, so replaced like any /usr file; /etc/settings.d is
# the machine's own and is never sent.
USERLAND_TREES = (("bin", "/bin", False), ("tests", "/tests", False),
                  ("usr", "/usr", False),
                  ("etc", "/etc", True),
                  ("home", "/home", True), ("lib", "/lib", False),
                  ("install", "/install", False))

# ...but for these, the BUILD's own wherever they sit: they say which build
# is installed, so one kept as "the machine's" names a build it no longer runs.
BUILD_OWNED = frozenset({"/etc/os-release"})


def is_conffile(path, new_only):
    """Is `path`, from a USERLAND_TREES row, the machine's own once there?"""
    return new_only and path not in BUILD_OWNED


# What `flash --prune` may delete from: trees that are wholly the
# build's. Not /usr (downloaded WADs), /etc or /home (the machine's own),
# and not /lib, where a running program may have the .so mapped.
PRUNE_TREES = ("/bin", "/tests")


def do_flash(host, telnet_port, tftp_port, local, timeout, reboot,
             kernel_only=False, staging="seed/sync", force=False,
             prune=False):
    """Replace the kernel on the machine's own boot partition.

    THE RESCUE ENTRY IS THE POINT. grub.cfg already offers "SaunaOS
    (previous kernel)" reading /boot/kernel.old, so a kernel that will
    not boot is one menu pick away from one that will -- but only if
    GRUB draws a menu at all, and an installed machine has
    `set timeout=0`. So this refuses to flash until the timeout is
    nonzero, and rotates the RUNNING kernel into kernel.old rather than
    trusting whatever was there.

    NOTHING A RUNNING PROGRAM USES IS REPLACED. Everything is uploaded and
    checked first; then the userland is staged for the kernel to rename into
    place at the next boot, and the new kernel goes in beside the running one
    (_push()). So a flash that stops anywhere leaves the machine it found,
    and this one session can ask about it to the end.

    AND THE USERLAND GOES WITH IT. A kernel is half a build. Flashing
    one alone is fine until an ABI struct changes size, at which point
    the machine boots and every syscall taking that struct reads the
    wrong fields -- which presented as a laptop that came up healthy
    with no network and could not be reached to fix it. So /bin, /lib,
    /tests and /usr are sent from the build staging with it, and
    --kernel-only is the deliberate way to not.

    /etc goes too, but NEW FILES ONLY -- a new service or setting
    descriptor has to arrive, and a file the machine already has is its
    configuration and is not ours to overwrite.

    AND THE STAGING TREE IS CHECKED BEFORE ANY OF IT. `make all` writes
    build/ and stops; seed/sync is populated by the `seed` target that
    `make iso` runs -- so flashing after a bare `make all` sends the
    PREVIOUS build's userland, and the sync cannot save you because it
    faithfully compares the machine against that stale staging and
    correctly reports "already up to date". That is how a laptop came to
    run a /bin/about one build behind its libraries and page-fault in
    __rt_tls_init. Same refusal, same bypass variable, as a stale ISO.
    """
    kernel_current = 0      # set when the machine already has this kernel
    if not kernel_only:
        iso_guard.assert_staging_fresh()
    if local is not None and not os.path.isfile(local):
        print(f"remote: no such file: {local}", file=sys.stderr)
        return 1

    sess = Session(host, telnet_port, timeout)
    try:
        if not _is_root(sess, timeout):
            print(f"remote: {NOT_ROOT}", file=sys.stderr)
            return 1
        dev, opts = _boot_device(sess, timeout)
        if not dev:
            print("remote: nothing is mounted at /boot", file=sys.stderr)
            return 1
        if opts != "rw":
            sess.run("umount /boot", timeout)
            sess.run(f"mount {dev} /boot", timeout)
            dev, opts = _boot_device(sess, timeout)
            if opts != "rw":
                print("remote: /boot will not mount read-write",
                      file=sys.stderr)
                return 1

        if not _grub_timeout_ok(sess, timeout):
            print(f"remote: {BOOT_DIR}/grub/grub.cfg has `set timeout=0`, so "
                  "the rescue entry\nremote: cannot be reached. Fix that "
                  "first -- a bad flash would need a USB stick.",
                  file=sys.stderr)
            return 1

        # **WHICH KERNEL, DECIDED BY WHAT THE MACHINE'S GRUB CAN DO.**
        # The compressed kernel is worth ~1 MB of a 280 KB/s link and
        # boots only where `gzio` is in the core image, which is a
        # property of the machine and not of this checkout -- so it is
        # READ from the machine (`install --bootloader` records it) and
        # never assumed. No stamp means the ELF, which every GRUB reads.
        gzio = "gzio" in _core_modules(sess, timeout)
        if local is None:
            media = os.path.join(REPO, "build", "kernel.media")
            elf = os.path.join(REPO, "build", "kernel.bin")
            local = media if (gzio and os.path.isfile(media)) else elf
            if not os.path.isfile(local):
                print(f"remote: no such file: {local} -- run `make all` "
                      "first", file=sys.stderr)
                return 1
        with open(local, "rb") as fh:
            blob = fh.read()
        want = hashlib.sha256(blob).hexdigest()

        # A GZIPPED KERNEL TO A MACHINE THAT CANNOT UNPACK ONE is not a
        # failed flash -- it is a machine whose default menu entry is
        # dead, recovered only from the rescue entry at its own keyboard.
        # That happened; hence the refusal rather than a warning.
        if blob[:2] == b"\x1f\x8b" and not gzio:
            print(f"remote: {local} is gzipped, and this machine's "
                  "bootloader does not\nremote: record `gzio` "
                  "(/boot/grub/core.modules). GRUB would read it as raw "
                  "bytes:\nremote:   no multiboot header found\n"
                  "remote: Run `install --bootloader confirm` on the "
                  "machine first, or send build/kernel.bin.",
                  file=sys.stderr)
            return 1
        if blob[:2] == b"\x1f\x8b":
            print(f"remote: sending the compressed kernel "
                  f"({len(blob) // 1024} KiB) -- this machine's GRUB "
                  "records gzio")

        if _sha256(sess, f"{BOOT_DIR}/kernel.bin", timeout) == want:
            # **A MATCHING KERNEL SKIPS THE KERNEL WRITE AND NOTHING
            # ELSE.** This used to `return 0` here -- so a flash whose
            # kernel happened to match did not sync the userland, did not
            # reboot, and said "that kernel is already installed", which
            # reads like success. That is a flash that silently changes
            # nothing, and it is how the laptop came to run a /bin/about
            # one build behind its libraries: the kernel was current, so
            # nothing else was even looked at. Measured 2026-09-16 --
            # corrupt /bin/hello on the machine, flash an unchanged
            # kernel, and the corruption survives.
            #
            # An earlier fix made --force alone fall through, which left
            # the ordinary path carrying the bug it was diagnosing.
            kernel_current = 1
            print("remote: that kernel is already installed -- syncing the "
                  "userland anyway")

        # A RESCUE BOOT RUNS kernel.old (GRUB's previous-kernel entry says
        # `kernel=previous`, base/ubootcfg.h): rotating would copy the
        # kernel that failed over the one that works.
        rescue = not kernel_current and any(
            "this boot's words:" in ln and "kernel=previous" in ln.split()
            for ln in sess.run("bootcfg list", timeout))
        if rescue:
            print(f"remote: this boot runs {BOOT_DIR}/kernel.old -- keeping it, "
                  "replacing kernel.bin only")

        files, dirs, gone = [], [], []
        for sub, remote, new_only in () if kernel_only else USERLAND_TREES:
            local_dir = os.path.join(staging, sub)
            if not os.path.isdir(local_dir):
                print(f"remote: no {local_dir} -- run `make iso` first", file=sys.stderr)
                return 1
            prune_it = prune and remote in PRUNE_TREES
            print(f"remote: comparing {remote}")
            want_tree, f, d, extra = _tree_diff(sess, host, tftp_port, local_dir, remote,
                                                timeout, new_only, force and not new_only,
                                                prune_it)
            _say_diff(want_tree, f, extra, prune_it)
            files += f
            dirs += d
            gone += extra
            _mark_executable(sess, local_dir, remote, timeout)

        if files or gone or not kernel_current:
            _push(sess, host, tftp_port, files, dirs, gone, timeout, at_boot=True,
                  kernel=None if kernel_current else (local, want, rescue))
        else:
            for d in dirs:
                sess.run(f"mkdir -p {d}", timeout)
        if _sha256(sess, f"{BOOT_DIR}/kernel.bin", timeout) != want:
            print("remote: FLASH DID NOT VERIFY -- do not restart the machine before "
                  f"retrying;\nremote: {BOOT_DIR}/kernel.old boots from GRUB's \"SaunaOS "
                  "(previous kernel)\"", file=sys.stderr)
            return 1
        print(f"remote: {os.path.basename(local)} ({os.path.getsize(local)} bytes) verified on "
              f"{BOOT_DIR}, {len(files) + len(gone)} userland file(s) staged")
        if kernel_current and not files and not gone:
            print("remote: nothing differed")
        elif not reboot:
            print("remote: all of it takes effect at the next restart (`remote.py reboot`)")
        if not reboot:
            return 0
        print("remote: rebooting")
        try:
            sess.run("reboot", 3.0)
        except (TimeoutError, EOFError, OSError):
            pass          # the machine going away IS the reply
    except (TimeoutError, EOFError) as e:
        print(f"remote: {e}", file=sys.stderr)
        return 1
    finally:
        sess.close()
    return 0


def do_shell(host, port, timeout):
    """A raw interactive session, for a human. Ctrl-] quits."""
    import termios
    import tty
    import select

    t = Telnet(host, port, timeout)
    fd = sys.stdin.fileno()
    saved = termios.tcgetattr(fd)
    print("remote: connected; Ctrl-] to quit")
    try:
        tty.setraw(fd)
        while True:
            r, _, _ = select.select([fd, t.s], [], [], 0.2)
            if fd in r:
                b = os.read(fd, 1024)
                if b"\x1d" in b:            # Ctrl-]
                    break
                t.s.sendall(b.replace(b"\n", b"\r\n"))
            if t.s in r:
                chunk = t.s.recv(4096)
                if not chunk:
                    break
                os.write(1, t._strip(chunk))
    finally:
        termios.tcsetattr(fd, termios.TCSADRAIN, saved)
        t.close()
        print("\nremote: closed")
    return 0


def main():
    # LINE-BUFFERED, so a flash redirected to a file records how far it
    # got: block-buffered, a killed run lost every progress line and kept
    # only stderr -- which is how a hang's location went unrecorded.
    sys.stdout.reconfigure(line_buffering=True)
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--host", required=True, help="the SaunaOS machine")
    ap.add_argument("--telnet-port", type=int, default=DEFAULT_TELNET_PORT)
    ap.add_argument("--tftp-port", type=int, default=DEFAULT_TFTP_PORT)
    ap.add_argument("--timeout", type=float, default=15.0)
    sub = ap.add_subparsers(dest="cmd", required=True)

    e = sub.add_parser("exec", help="run commands and print their output")
    e.add_argument("commands", nargs="+")

    p = sub.add_parser("put", help="copy a local file onto the machine")
    p.add_argument("local")
    p.add_argument("remote")

    g = sub.add_parser("get", help="copy a file off the machine")
    g.add_argument("remote")
    g.add_argument("local")

    y = sub.add_parser("sync", help="copy a directory tree, skipping what "
                                    "already matches")
    y.add_argument("local")
    y.add_argument("remote")
    y.add_argument("--dry-run", action="store_true",
                   help="say what would be sent, send nothing")
    y.add_argument("--new-only", action="store_true",
                   help="send only files the machine does NOT have, never "
                        "overwrite one it does -- what /etc needs")
    y.add_argument("--force", action="store_true",
                   help="send EVERY file, comparing nothing -- the machine's "
                        "`sum` is what the comparison trusts")
    y.add_argument("--delete", action="store_true",
                   help="also delete the machine's files the local tree "
                        "lacks (rsync --delete); see them first with "
                        "--dry-run. Never on a tree the machine adds to")

    f = sub.add_parser("flash", help="replace the kernel on the machine's "
                                     "own boot partition")
    # OMITTED, THE MACHINE DECIDES: build/kernel.media where its own
    # /boot/grub/core.modules records `gzio`, and build/kernel.bin where
    # it does not. A flash must not depend on a capability the INSTALLED
    # bootloader may not have -- it replaces the kernel alone, never the
    # bootloader, and the laptop's GRUB predated that module and read the
    # gzip bytes raw: `no multiboot header found`, default entry dead.
    # Name a file to override; a gzipped one is still refused where the
    # stamp does not back it.
    f.add_argument("kernel", nargs="?", default=None)
    # Rebooting is the default: a flash that nothing boots has changed
    # nothing yet. `--reboot` is still accepted, and says nothing new.
    f.add_argument("--no-reboot", dest="reboot", action="store_false",
                   help="stage everything and leave the restart to somebody "
                        "else; the machine runs what it ran until then")
    f.add_argument("--reboot", dest="reboot", action="store_true",
                   help="(default; kept so an old command line still works)")
    f.set_defaults(reboot=True)
    f.add_argument("--kernel-only", action="store_true",
                   help="do NOT send /bin, /lib, /tests and /usr. An "
                        "ABI change then leaves the machine unreachable")
    f.add_argument("--staging", default="seed/sync",
                   help="what `make iso` staged (default: seed/sync)")
    f.add_argument("--force", action="store_true",
                   help="sync every file, comparing nothing (see sync --force)")
    f.add_argument("--prune", action="store_true",
                   help="delete what the build no longer has from /bin and "
                        "/tests -- the trees that are wholly the build's")

    sc = sub.add_parser("screenshot", help="capture the machine's screen")
    sc.add_argument("local", nargs="?", default="screenshot.png",
                    help="where to write it (default screenshot.png)")
    sc.add_argument("--window", action="store_true",
                    help="the topmost window rather than the whole screen")
    sc.add_argument("--pointer", action="store_true",
                    help="include the mouse pointer")
    sc.add_argument("--scanout", action="store_true",
                    help="what the display shows, with no fresh frame rendered first "
                         "(a capture otherwise repaints, and heals a present fault)")
    sc.add_argument("--region", metavar="X,Y,W,H", help="a rectangle")
    sc.add_argument("--delay", type=int, default=0, metavar="SECONDS",
                    help="wait before capturing")
    sc.add_argument("--format", choices=("png", "qoi"), default=None,
                    help="default: from the filename's extension")

    la = sub.add_parser("launch", help="start a program in the signed-in desktop, "
                        "as its own launch, and wait for its window")
    la.add_argument("command", nargs=argparse.REMAINDER,
                    help="the program and its arguments, looked up on the machine's PATH")
    la.add_argument("--user", help="only if the desktop is this account's")
    la.add_argument("--title", help="the window to wait for (else the first the pid "
                    "owns; name it for a single-instance app)")
    la.add_argument("--wait", type=float, default=20.0, metavar="SECONDS",
                    help="how long the window may take (default 20)")
    la.add_argument("--shot", metavar="FILE", help="then capture the screen to FILE")

    sub.add_parser("shell", help="an interactive session (Ctrl-] quits)")

    rb = sub.add_parser("reboot", help="restart the machine, optionally into "
                        "one GRUB entry for one boot")
    rb.add_argument("--entry", help="a GRUB entry's title or number "
                    "(`--list` shows them); the next boot only")
    rb.add_argument("--list", action="store_true", help="list the boot entries")
    rb.add_argument("--wait", type=float, default=0, metavar="SECONDS",
                    help="wait up to this long for telnet to answer again")
    up = sub.add_parser("update", help="System Update from a server, reboot, wait "
                        "until it answers -- bounded, its output kept in a file")
    up.add_argument("--from", dest="url", required=True,
                    help="the update server, e.g. http://<dev-host-ip>:8080/dev "
                    "(local_info.txt has the address)")
    up.add_argument("--no-reboot", action="store_true", help="stage only; do not restart")
    up.add_argument("--wait", type=float, default=240, metavar="SECONDS",
                    help="how long the reboot may take to answer again (default 240)")

    a = ap.parse_args()
    try:
        if a.cmd == "exec":
            return do_exec(a.host, a.telnet_port, a.commands, a.timeout)
        if a.cmd == "put":
            return do_put_as_root(a.host, a.telnet_port, a.tftp_port, a.local, a.remote,
                                  a.timeout)
        if a.cmd == "get":
            return do_get(a.host, a.tftp_port, a.remote, a.local, a.timeout)
        if a.cmd == "sync":
            return do_sync(a.host, a.telnet_port, a.tftp_port,
                           a.local, a.remote, a.timeout, a.dry_run,
                           a.new_only, force=a.force, delete=a.delete)
        if a.cmd == "flash":
            return do_flash(a.host, a.telnet_port, a.tftp_port,
                            a.kernel, a.timeout, a.reboot,
                            a.kernel_only, a.staging, force=a.force,
                            prune=a.prune)
        if a.cmd == "screenshot":
            return do_screenshot(a, a.host, a.telnet_port, a.tftp_port, a.timeout)
        if a.cmd == "launch":
            if not a.command:
                ap.error("launch: name the program")
            return do_launch(a, a.host, a.telnet_port, a.tftp_port, a.timeout)
        if a.cmd == "shell":
            return do_shell(a.host, a.telnet_port, a.timeout)
        if a.cmd == "reboot":
            return do_reboot(a.host, a.telnet_port, a.entry, a.list, a.wait, a.timeout)
        if a.cmd == "update":
            return do_update(a.host, a.telnet_port, a.url, not a.no_reboot, a.wait,
                             a.timeout if a.timeout > 15.0 else 480.0)
    except (OSError, EOFError, RuntimeError) as ex:
        print(f"remote: {ex}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
