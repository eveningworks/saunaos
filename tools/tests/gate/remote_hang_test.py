#!/usr/bin/env python3
"""tools/dev/remote.py cannot hang: every wait is bounded, against fakes that misbehave.

A `remote.py flash` once blocked for 25 minutes after its session died,
and was killed with the Lenovo half-flashed. These are the ways its code
could wait without end, each driven by a fake peer on localhost -- no
guest, no network, a few seconds:

  - a TFTP server that answers every window with a STALE ACK: `put`
    must give up rather than resend the window forever;
  - a TFTP server that resends the same DATA block forever: `get` must
    give up the same way;
  - a TFTP server that LOSES the ACK ending a window and resends the
    window, as tftpd does, faster than the client's own timeout: `get`
    must re-ACK on the duplicate and finish, or the server gives up;
  - a telnet peer that talks without end and never sends the marker:
    `read_until_line` must still honour its timeout;
  - a machine that vouches for none of a push's files: nothing of it may
    be run there.

--against PATH runs the same checks against another copy of remote.py
(`git show <rev>:tools/dev/remote.py > /tmp/old.py`): the pre-fix one must
fail them, or they are not testing the fix.

    python3 tools/tests/gate/remote_hang_test.py [--against /tmp/old_remote.py]
"""

# quiet: its fakes resend every 0.3 s against a 0.5 s timeout -- not beside a build.
RUNNER = {"covers": "a remote.py wait with no end, against fakes that misbehave", "quiet": True}


import argparse
import importlib.util
import os
import socket
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
TOOLS = toolpath.TOOLS
LIMIT = 20.0   # seconds a bounded call may take here; the fakes use a 1s timeout


def load(path):
    spec = importlib.util.spec_from_file_location("remote_under_test", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def bounded(fn):
    """(finished, raised) for fn() run with a LIMIT: a hang is (False, None)."""
    box = {}

    def go():
        try:
            fn()
            box["raised"] = None
        except BaseException as e:   # noqa: BLE001 -- the result under test
            box["raised"] = e
    t = threading.Thread(target=go, daemon=True)
    t.start()
    t.join(LIMIT)
    return (not t.is_alive()), box.get("raised")


def udp_server(behave):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    s.settimeout(0.2)

    def loop():
        end = time.time() + LIMIT + 5
        while time.time() < end:
            try:
                pkt, addr = s.recvfrom(65536)
            except socket.timeout:
                continue
            behave(s, pkt, addr)
    threading.Thread(target=loop, daemon=True).start()
    return s.getsockname()[1]


def stale_acks(s, pkt, addr):
    # Every WRQ and every DATA gets "ACK 0": answered, never moved.
    s.sendto(bytes([0, 4, 0, 0]), addr)


def same_block(s, pkt, addr):
    # Every RRQ and every ACK gets DATA block 1 again, full-sized so it
    # never reads as the last one.
    s.sendto(bytes([0, 3, 0, 1]) + b"x" * 512, addr)


def lost_ack_server():
    """Two blocks. The first ACK of block 1 is 'lost': block 1 is resent
    every 0.3 s -- inside the client's 0.5 s timeout, so only a re-ACK on
    the duplicate moves it -- and after five, the server gives up."""
    state = {"acks": 0, "moved": False}
    one = bytes([0, 3, 0, 1]) + b"a" * 512
    two = bytes([0, 3, 0, 2]) + b"b" * 100

    def resend(s, addr):
        for _ in range(5):
            time.sleep(0.3)
            if state["moved"]:
                return
            s.sendto(one, addr)
        if not state["moved"]:
            s.sendto(bytes([0, 5, 0, 0]) + b"gave up\0", addr)

    def behave(s, pkt, addr):
        if pkt[1] == 1:                                    # RRQ: options ignored
            s.sendto(one, addr)
            threading.Thread(target=resend, args=(s, addr), daemon=True).start()
        elif pkt[1] == 4 and pkt[2:4] == b"\0\1":
            state["acks"] += 1
            if state["acks"] > 1 and not state["moved"]:
                state["moved"] = True
                s.sendto(two, addr)
    return udp_server(behave), b"a" * 512 + b"b" * 100


def double_ack_server():
    """Every DATA block is ACKed TWICE -- what a fast machine's ACKs look
    like when a window crosses its retransmission. A client that resends
    on the stale second copy snowballs (RFC 1123's Sorcerer's Apprentice);
    one that listens again sends each block about once."""
    seen = {"data": 0}

    def behave(s, pkt, addr):
        if pkt[1] == 2:                                    # WRQ: options ignored
            s.sendto(bytes([0, 4, 0, 0]), addr)
        elif pkt[1] == 3:
            seen["data"] += 1
            ack = bytes([0, 4]) + pkt[2:4]
            s.sendto(ack, addr)
            s.sendto(ack, addr)
    return udp_server(behave), seen


def chatty_telnet():
    srv = socket.socket()
    srv.bind(("127.0.0.1", 0))
    srv.listen(1)

    def serve():
        c, _ = srv.accept()
        end = time.time() + LIMIT + 5
        try:
            while time.time() < end:
                c.sendall(b"still talking\r\n")
                time.sleep(0.02)
        except OSError:
            pass
    threading.Thread(target=serve, daemon=True).start()
    return srv.getsockname()[1]


def gave_up(err):
    """The bounded give-up, and nothing else: a NameError or TypeError in
    the code under test ends the call too, and must not pass for this."""
    return isinstance(err, RuntimeError) and "no progress" in str(err)


class FakeSession:
    def __init__(self):
        self.ran = []

    def run(self, cmd, timeout=None):
        self.ran.append(cmd)
        return []


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--against", default=toolpath.tool("remote.py"),
                    help="the remote.py to test (default: this checkout's)")
    args = ap.parse_args()
    r = load(args.against)
    fails = []

    ran = []

    def check(name, ok, detail=""):
        ran.append(name)
        print(f"  {'PASS' if ok else 'FAIL'}  {name}" + ("" if ok else f"\n        {detail}"))
        if not ok:
            fails.append(name)

    with tempfile.TemporaryDirectory() as tmp:
        src = os.path.join(tmp, "payload")
        with open(src, "wb") as f:
            f.write(os.urandom(4000))

        port = udp_server(stale_acks)
        done, err = bounded(lambda: r.do_put("127.0.0.1", port, src, "/x", 0.5, quiet=True))
        check("put gives up on a server that only repeats a stale ACK",
              done and gave_up(err), "still running" if not done else f"ended with {err!r}")

        port, seen = double_ack_server()
        blocks = (4000 + 511) // 512
        done, err = bounded(lambda: r.do_put("127.0.0.1", port, src, "/x", 0.5, quiet=True))
        check("put sends each block about once when every ACK arrives twice",
              done and err is None and seen["data"] <= 2 * blocks,
              f"{seen['data']} DATA packets for {blocks} blocks, ended with {err!r}")

        port = udp_server(same_block)
        done, err = bounded(lambda: r.do_get("127.0.0.1", port, "/x", os.path.join(tmp, "out"), 0.5))
        check("get gives up on a server that resends one block forever",
              done and gave_up(err), "still running" if not done else f"ended with {err!r}")

        port, want = lost_ack_server()
        out = os.path.join(tmp, "out2")
        done, err = bounded(lambda: r.do_get("127.0.0.1", port, "/x", out, 0.5))
        got = open(out, "rb").read() if done and err is None and os.path.exists(out) else b""
        check("get re-ACKs a resent window, so a lost ACK does not end it",
              got == want, "still running" if not done else f"{err!r}, {len(got)} bytes")

        port = chatty_telnet()
        t = r.Telnet("127.0.0.1", port, 1.0)
        done, err = bounded(lambda: t.read_until_line("__done0__", 1.0))
        t.close()
        check("a telnet peer that never stops talking still times out",
              done and isinstance(err, TimeoutError),
              "still running" if not done else f"ended with {err!r}")

        # A push whose upload did not arrive intact replaces nothing: the fake
        # machine says OK to every command and vouches for no file.
        class Machine(FakeSession):
            def run(self, cmd, timeout=None):
                self.ran.append(cmd)
                return [f"{'0' * 64}  x"] if cmd.startswith("sum -a") else []
        fake = Machine()
        real_put = r.do_put
        r.do_put = lambda *a, **k: 0
        try:
            r._push(fake, "127.0.0.1", 1, [(src, "/bin/x")], ["/bin"], [], 1.0)
            err = None
        except Exception as e:   # noqa: BLE001 -- the result under test
            err = e
        finally:
            r.do_put = real_put
        check("a push that did not arrive intact runs nothing on the machine",
              isinstance(err, RuntimeError) and "nothing was replaced" in str(err)
              and not any(c.startswith("sh ") for c in fake.ran), f"{err!r}, ran {fake.ran}")

    print(f"\nremote_hang_test: {len(ran) - len(fails)} passed, {len(fails)} failed")
    # Daemon threads may still be spinning inside a hung call: leave hard.
    sys.stdout.flush()
    os._exit(1 if fails else 0)


if __name__ == "__main__":
    main()
