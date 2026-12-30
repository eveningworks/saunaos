#!/usr/bin/env python3
"""tools/lib/gui_debug.py -- talk to SaunaOS's serial debug console, and to
its `gui` command family in particular (see userland/apps/system/toywm/wm_debug.c).

WHY THIS EXISTS
---------------
GUI testing here used to mean QMP for everything: synthesize a mouse
move, click, screenshot, read the picture. Every coordinate in such a
test was derived by hand from a screenshot and then hardcoded --
gui_flow.py still carries MENU_TOP_Y/ITEM_H constants with a comment
recording that they drifted once and had to be re-measured. The kernel
knows all of those numbers exactly, and `gui menu --json` will just say
them.

So the division of labour is now:

    gui_debug.py  -- state and geometry as FACTS ("where is the window",
                     "what is at this point", "what did the click do"),
                     asserted on directly.
    qmp_test.py   -- pixels, and the real PS/2/keyboard input path.

Injected input (`gui click`, `gui drag`, `gui key`) enters at the WM
loop, BELOW the PS/2 driver. It exercises WM and app logic, not the
mouse driver -- keep QMP for that, and for anything whose answer is
genuinely a picture.

USAGE
-----
    import sys; sys.path.insert(0, "tools")
    from gui_debug import DebugConsole

    dbg = DebugConsole("/path/to/serial.sock")
    print(dbg.send("gui windows"))          # raw text
    wins = dbg.json("gui windows --json")   # parsed dict
    calc = dbg.window("Calculator")         # one window by title
    dbg.send("gui click %d %d" % (x, y))
    dbg.settle()                            # polls until queued input drains

    dbg.damage_verify(True)                 # check the damage invariant
    ... exercise whatever you changed ...
    assert dbg.damage_bugs() == []          # the assertion that matters

settle() POLLS the WM's own queue depth rather than sleeping a guessed
interval -- see the SETTLE_S comment below; the fixed sleep it replaced
raced badly enough to make a damage test report a different bug on each
run. Anything reading the wire keeps what it saw (self.log_lines), so a
kernel log line is never lost to an intervening command.

The VM must already be in GUI mode: `gui` is blocked from `sh` on
purpose (it would try to enter GUI mode from inside the console and
never return), so enter it over QMP first -- gui_flow.GuiFlow's
enter_gui() does that.
"""

import json as _json
import os
import re
import atexit
import codecs
import contextlib
import shlex
import socket
import sys
import threading
import time
import weakref

PROMPT = "dbg> "

# settle() POLLS the WM's own injected-event queue (`gui state`'s
# `pending`) rather than sleeping a fixed interval.
#
# It used to sleep 0.25s, reasoning that events drain one per WM frame at
# 100Hz so a click's four need ~40ms and a drag's eleven ~110ms. That
# reasoning has a false premise: the loop is not a 100Hz metronome. A
# drag measured at ~800ms with `gui damage verify on` (which renders
# every frame twice and diffs the whole screen), i.e. ~70ms per event,
# and it will change again with the font size, the window count or the
# display driver. The fixed sleep therefore RACED -- windows moved
# between a test's `gui windows` and the command using those
# coordinates, and the damage exerciser reported a different bug on each
# run of the same script. Anything derived from frame rate is a guess;
# the queue depth is a fact.
#
# The commands remain asynchronous BY DESIGN -- they cannot block,
# because they are dispatched from inside the very loop that drains
# them (see wm_debug.h). Polling from the host side is the way to wait.
SETTLE_S = 0.25       # the fallback wait when polling can't run (an older WM)
# log_caught_up(): the marker's prefix, and how long the log port may lag.
LOG_MARK = "logsync:"
LOG_MARK_TIMEOUT_S = 3.0
SPAWN_TIMEOUT_S = 60.0  # how long spawn() waits for a client's window: the WM decides (`gui wait`), so a
                        # fast start costs nothing, a crash at start fails at once, and only a hang waits it out
SH_TIMEOUT_S = 60.0     # send(): `sh PROGRAM` runs a guest program, which under the parallel suite can take
                        # far past the console's 6 s; the read ends at the prompt, so a pass costs nothing
# The debug console's line buffer (kernel/core/debug_console.c): a longer line is DROPPED.
DBG_LINE_MAX = 128
# The account the desktop and its apps run as (data/etc/services.d/toywm's User=); as_user()'s default.
DESKTOP_ACCOUNT = "user"
# Its XDG_CONFIG_HOME: the person's half of a Scope=user setting's /etc file (base/uconf.h).
USER_CONFIG = f"/home/{DESKTOP_ACCOUNT}/.config"
RETRIES_ON_SPLICED_JSON = 3  # see json() -- a klog line can land mid-object
FIRST_PRESENT_S = 0.4  # grace after a window whose client did not answer `gui sync` -- see spawn()
# The debug console is a tty, so replies carry terminal control sequences
# (`ls` colours its names). Dropped as vm.py's strip_terminal_codes() does.
_CSI = re.compile(r"\x1b\[[0-9;?]*[ -/]*[@-~]")


def _as_desktop_config(command):
    """`sh config ...` run as the desktop's account (`as user config ...`).

    A `Scope=user` setting is the PERSON's (users stage D1b,
    docs/design/users-design.md): read from ~/.config/<file> over /etc/<file>, and
    root -- `sh` -- has no ~/.config, so its `config set` would write the
    machine's default under a value the desktop may already shadow. A test
    means the desktop's setting, as `adb shell settings` means the current
    user's. `sh config --machine ...` stays root's, the machine's layer, and
    so does a machine setting, refused to the person (users D3b): send()
    runs it again as `sh config --machine`."""
    if not command.startswith("sh config ") or command.startswith("sh config --machine"):
        return command
    # `as` hands its line to dash; `sh` split on spaces and nothing else, so
    # each word is quoted to keep a `#`, `*` or `;` in a value literal.
    words = [w for w in command[len("sh config "):].split(" ") if w]
    # -n: a machine setting is refused at once rather than asked for (users
    # D3b) -- a password prompt on the console would wait for nobody; send()
    # then writes it as root.
    out = f"as {DESKTOP_ACCOUNT} config -n " + " ".join(shlex.quote(w) for w in words)
    if len(out.encode()) >= DBG_LINE_MAX:
        raise ValueError(f"{out[:40]!r}...: over the debug console's {DBG_LINE_MAX - 1}-byte line")
    return out


def _first_int(text):
    """The first whole number in a reply (`wc -c`'s count), or None."""
    m = re.search(r"\d+", text or "")
    return int(m.group()) if m else None
OPEN_WAIT_S = 5.0     # open_app(): how long a launched app may take to map
PLAIN_W, PLAIN_H = 575, 400   # plain_notepad()'s content
SETTLE_TIMEOUT_S = 15.0  # give up rather than hang if the queue never empties
PROVIDER_WAIT_S = 30.0  # json(): how long a `gui` provider not yet registered (the WM starting) is waited for
WAIT_POLL_S = 0.05      # how often wait() asks after its ticket
# A command that only READS -- it moves nothing on the screen, so it does
# not end what a `gui sync` promised (qmp_test.GuestClock). Anything else
# counts as acting; a wrong "acts" costs a screenshot 0.15 s, a wrong
# "reads" a screenshot taken before its frame.
_READS = re.compile(
    r"diag start (menu|windows)$|gui shell$|gui (state|windows|widgets|probe|menu|ctxmenu|dialog|tooltip|taskbar|peek|switcher|"
    r"snaplayout|dnd|notify|quick|emoji|icons|calendar|volume|battery|thermal|remote|drives|"
    r"fb|apps|sync|wait|waited)( |$)")
# What the console says of a command that did NOT run (kernel/core/diag.c,
# kernel/core/debug_console.c, wm_debug*.c).
_NOT_RUN = ("queue full", "the command was not run", "another diagnostic is in flight")
COMPOSITOR_STALL_S = 30.0   # a host's slow flush holds the guest's disk, and the WM, for seconds
SYNC_TIMEOUT_S = 3.0  # a client that never answers `gui sync` (not uapp) is waited out, then SETTLE_S


def console_when_up(sock_path, wait_s, timeout=15.0):
    """A DebugConsole on a guest that is still booting, or None after
    `wait_s`. The socket is there from QEMU's launch, so connecting proves
    nothing: the console is up once it ANSWERS."""
    deadline = time.time() + wait_s
    while time.time() < deadline:
        con = None
        try:
            con = DebugConsole(sock_path, timeout=3.0)
            if "is-up" in con.send("sh echo is-up", timeout=5.0):
                con.timeout = timeout
                return con
        except OSError:
            pass
        if con is not None:
            con.close()
        time.sleep(0.5)
    return None


def wait_booted(con, wait_s=60):
    """Until init has started every service, or `wait_s`. The console answers
    long before: a test timing something, or making a file in /tmp (which a
    service mounts over), waits for this first."""
    from harness import poll
    return bool(poll(lambda: "init: startup finished" in (con.send("sh dmesg") or ""), wait_s, step=1.0))


def send_line(sock, sock_path, command):
    """One command and its newline to a debug console's socket.

    A RECORDING GUEST (`vm.py --record`) TAKES 16 BYTES AT ONCE, its UART's
    FIFO, and QEMU loses the rest: a longer command never got its newline.
    So it is sent there in pieces, with time to be read between them."""
    data = (command + "\n").encode()
    if not os.path.exists(str(sock_path).removesuffix(".serial") + ".pid.rr"):
        sock.sendall(data)
        return
    for at in range(0, len(data), 8):
        sock.sendall(data[at:at + 8])
        time.sleep(0.05)   # sleep-ok: the guest says nothing when its FIFO is empty


# The tray's cards: the desktop shell's to lay out, the compositor's to place
# (DebugConsole.card()).
CARD_REPORTS = ("quick", "network", "volume", "brightness", "battery", "layout", "remote", "drives",
                "calendar", "notify")

class DebugConsole:
    # POINTED AT THE LAPTOP WHEN `SAUNAOS_REMOTE_HOST` NAMES ONE, which
    # `gui_regress.py --host` sets for its children. The remote object is
    # a SUBCLASS (tools/lib/remote_gui.py) that replaces the transport and
    # nothing else, so a tool reaches real hardware without an edit of
    # its own -- and the alternative, a factory call in every tool, was
    # fifty chances to forget one. It says on stderr where it is pointed.
    # Class-level so a subclass that never runs __init__'s log setup --
    # remote_gui.RemoteConsole -- still has them for capture_panic() and
    # events(): one stream, no log thread.
    _log_thread = None
    _log_s = None
    _mark = _prev_mark = _consumed = 0
    _all_log = ()
    _lock = threading.Lock()
    _clock = None   # qmp_test.GuestClock, when the socket names its slot

    def __new__(cls, *args, **kwargs):
        if cls is DebugConsole and os.environ.get("SAUNAOS_REMOTE_HOST"):
            from remote_gui import RemoteConsole
            return super().__new__(RemoteConsole)
        return super().__new__(cls)

    def __init__(self, sock_path, timeout=6.0):
        self.sock_path = sock_path
        self.timeout = timeout
        self._s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self._s.settimeout(timeout)
        self._s.connect(sock_path)
        # Every line the console has emitted, kept because the kernel's
        # own klog shares this wire with command output and a caller
        # asking a question must not destroy an answer to a different
        # one. `wm: DAMAGE BUG` lines were being lost exactly this way:
        # events() filters to the `uidemo:` prefix and dropped them, and
        # settle()'s polling now issues reads of its own that would
        # otherwise consume them. See logs() / damage_bugs().
        self.log_lines = []
        self._stale = False   # a reply timed out; resync before the next
        self._resyncs = 0
        # THE KERNEL LOG MAY BE ON ITS OWN PORT. vm.py gives the guest two
        # serial ports -- COM1 the log (`.vm.N.log`), COM2 this console --
        # so a log line cannot tear a reply. The log still has to reach
        # logs()/events()/damage_bugs(), which ~40 tools read, so a thread
        # reads it into the same buffer. `_all_log` is append-only and
        # `_mark` is where it stood when the latest command was sent:
        # events() returns what arrived since the PREVIOUS command began,
        # which is what it meant when both shared one wire. No log socket
        # (a one-port guest): the log arrives in replies, as it always did.
        self._lock = threading.Lock()
        self._all_log = []
        self._mark = self._prev_mark = self._consumed = 0
        self._marks_seen = set()   # log_caught_up()'s, as the log port delivers them
        self._mark_n = 0
        self._closing = False
        self._log_thread = None
        import port_guard
        lp = port_guard.log_sock_for(sock_path)
        # SPLIT ONLY IF THE LOG PORT ANSWERS, not because its path exists:
        # a `.vm.log` left by a killed guest would otherwise put a one-port
        # guest's console in split mode, and events() would read an empty
        # log for ever while every event sat in the replies.
        first = None
        if lp:
            try:
                first = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                first.settimeout(0.5)
                first.connect(lp)
            except OSError:
                first.close()
                first = None
        if first is not None:
            self._log_s = first
            # A WEAKREF, NOT `self._read_log`: a thread holding the console
            # keeps it alive, so one a caller dropped without close() --
            # `DebugConsole(sock).send(...)`, which several helpers do --
            # was never collected, held COM2 open, and QEMU (one client
            # per socket) gave the NEXT console no replies at all.
            self._log_thread = threading.Thread(
                target=_read_log, args=(weakref.ref(self), lp, first), daemon=True)
            self._log_thread.start()
        self._sync()
        import failure_bundle
        failure_bundle.register_console(self)
        _live.add(self)
        m = re.fullmatch(r"\.vm(?:\.(\d+))?\.serial", os.path.basename(sock_path))
        if m:
            import qmp_test
            self._clock = qmp_test.guest_clock(port_guard.instance_qmp(m.group(1) or 0))
            me = weakref.ref(self)

            def query():
                c = me()
                return c.frame_clock() if c is not None and not c._closing else None
            self._clock.query = query

    def _read_to_prompt(self, timeout=None):
        buf = ""
        # INCREMENTAL: a character split between two reads is two halves,
        # and decoding each alone turns it into two U+FFFD.
        dec = codecs.getincrementaldecoder("utf-8")(errors="replace")
        deadline = time.time() + (timeout or self.timeout)
        while time.time() < deadline and not buf.endswith(PROMPT):
            try:
                buf += dec.decode(self._s.recv(65536))
            except socket.timeout:
                continue   # the deadline decides, not one quiet recv
        return buf

    def _sync(self):
        """Land on a fresh prompt. Anything printed before we connected is
        gone (the socket is nowait), so synchronise rather than assume.

        ON THE MARKER, NOT THE FIRST PROMPT: one newline can be answered
        by TWO prompts just after boot, and stopping at the first left
        the second to answer the first command -- an empty reply, then
        every reply one command late, each still ending on a prompt so
        nothing marked it stale (usb_test lost 20 checks to it)."""
        self._resync()

    def reconnect(self, timeout=90.0):
        """Re-open this console after the GUEST went away.

        A test that proves something PERSISTED has to reboot the
        machine, and the socket dies with it -- every later command on
        this object then fails with `BrokenPipeError`, in whatever check
        happened to be next rather than at the reboot. So the console
        re-attaches to the same socket and waits for a prompt, and the
        object a test is holding keeps working.
        """
        try:
            self._s.close()
        except OSError:
            pass
        deadline = time.time() + timeout
        last = None
        while time.time() < deadline:
            try:
                self._s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                self._s.settimeout(self.timeout)
                self._s.connect(self.sock_path)
                self.log_lines = []
                self._stale = False
                self._sync()
                return True
            except OSError as e:
                last = e
                time.sleep(2)
        print(f"gui_debug: could not re-attach to {self.sock_path}: {last}",
              file=sys.stderr)
        return False

    @contextlib.contextmanager
    def detached(self):
        """Let go of the console socket for the length of a `with`, then
        re-attach. QEMU serves ONE client per serial socket, so a tool
        that also runs `vm.py exec`/`put` (which talk on this same
        socket) must step aside or that call fails with EAGAIN."""
        try:
            self._s.close()
        except OSError:
            pass
        try:
            yield
        finally:
            self.reconnect()

    def tsh(self, line):
        """One /bin/sh (dash) command line, verbatim -- `;`, `&&`, pipes, redirection,
        `$?` and quotes -- through the console's `tsh` verb. `sh` runs one
        command through the kernel shell, which splits on spaces and knows
        none of them. A non-zero exit ends the reply with `[exit N]`."""
        return self.send(f"tsh {line}")

    def as_user(self, line, account=None):
        """tsh()'s line run as `account` -- the desktop's (DESKTOP_ACCOUNT)
        by default -- through the console's `as` verb (/bin/runuser). A
        FIXTURE AN APP CHANGES IS MADE THIS WAY: one made by `sh` or tsh()
        is root's, and under `fileperm=enforce` the app, running as the
        desktop's account, cannot rewrite or delete it in /tmp."""
        return self.send(f"as {account or DESKTOP_ACCOUNT} {line}")

    def send(self, command, timeout=None):
        """Run one debug-console command, return its output as text.
        `timeout` overrides the deadline (failure_bundle.py bounds its
        commands so a wedged guest cannot hold a failing test).

        A COMMAND THAT TIMES OUT LEAVES ITS OUTPUT AND PROMPT IN FLIGHT,
        and reading to "the next prompt" then handed them to the NEXT
        command -- every reply after it shifted by one for the rest of
        the run (measured: `echo C` answered `BBB`). Counting owed
        prompts is not enough, because a guest still booting can drop a
        typed line and never print its prompt at all. So a timeout marks
        the console out of step, and the next command first resyncs on a
        marker nothing else can print (_resync()).
        """
        if self._stale:
            self._resync()
        rewritten = _as_desktop_config(command)
        if rewritten != command:
            out = self._send(rewritten, timeout)
            # THE MACHINE'S SETTING IS ROOT'S (users D3b): the desktop's
            # account is refused it, so the test's write goes to the
            # machine's layer as root, as `config --machine` writes.
            if "is this computer's setting" in out:
                out = self._send("sh config --machine " + command[len("sh config "):], timeout)
            return out
        out = self._send(command, timeout)
        # REFUSED, OR NEVER REACHED A STALLED WM: sent again once there is room.
        # Its queue holds a few dozen events and it takes one a pass, so input
        # sent faster is turned away whole; and a command it did not take in 2 s
        # is dropped, which a WM waiting on a slow disk flush does. A refusal
        # nobody read was a click lost. One it TOOK and answered late has run,
        # so only a question is asked again.
        if command.startswith(("gui ", "diag ")):
            deadline = time.time() + (timeout or COMPOSITOR_STALL_S)
            while time.time() < deadline and (
                    any(why in out for why in _NOT_RUN) or
                    ("did not answer in time" in out and _READS.match(command))):
                time.sleep(0.02)
                out = self._send(command, timeout)
        return out

    def _send(self, command, timeout=None):
        if self._stale:
            self._resync()
        if self._clock is not None and not _READS.match(command):
            self._clock.act()
        with self._lock:
            self._prev_mark, self._mark = self._mark, len(self._all_log)
        send_line(self._s, self.sock_path, command)
        # A GUEST PROGRAM GETS A GENEROUS DEADLINE: `sh devctl` or `sh mkfiles
        # 600` under the parallel suite ran past the console's 6 s, and the
        # check then parsed an EMPTY reply (docs/design/gui-test-sync-design.md,
        # stage 3's diagnosis).
        wait_s = timeout or (SH_TIMEOUT_S if command.startswith(("sh ", "tsh ", "as ")) else self.timeout)
        t0 = time.time()
        buf = self._read_to_prompt(wait_s).replace("\r", "")
        if not command.startswith("readfile"):
            buf = _CSI.sub("", buf)
        if not buf.endswith(PROMPT):
            self._stale = True
            # SAID OUT LOUD: a reply cut short is what the check then fails
            # on, and without this line its log cannot say why.
            print(f"gui_debug: no prompt {time.time() - t0:.0f} s after {command[:60]!r} -- "
                  f"the reply is cut short ({len(buf)} bytes)", flush=True)
        if buf.startswith(command):
            buf = buf[len(command):]
        if buf.endswith(PROMPT):
            buf = buf[: -len(PROMPT)]
        out = buf.strip("\n")
        with self._lock:
            self.log_lines.extend(l for l in out.splitlines() if l.strip())
        return out

    def _resync(self):
        """Discard everything up to the answer to a unique unknown command.

        The console echoes what is typed, so the marker is matched in the
        REPLY (`unknown command: <tag>`), followed by a prompt. What is
        read on the way -- late replies, boot chatter -- goes to
        log_lines, where klog lines are expected to be.
        """
        self._resyncs += 1
        tag = f"__resync_{self._resyncs}__"
        want = f"unknown command: {tag}"
        # The leading newline ends any line the guest is half-way through
        # holding, so the marker arrives as a line of its own.
        self._s.sendall(("\n" + tag + "\n").encode())
        buf = ""
        dec = codecs.getincrementaldecoder("utf-8")(errors="replace")
        deadline = time.time() + 2 * self.timeout
        while time.time() < deadline:
            i = buf.find(want)
            if i >= 0 and buf.find(PROMPT, i) >= 0:
                self._stale = False
                break
            try:
                buf += dec.decode(self._s.recv(65536))
            except socket.timeout:
                break
        self.log_lines.extend(l for l in buf.replace("\r", "").splitlines()
                              if l.strip() and tag not in l)

    def json(self, command):
        """Run a `--json` command and return the parsed object.

        Tolerates the kernel prefixing its own klog lines (`wm: opened
        ...`) by taking the last line that parses -- klog output and
        command output share this wire, and a test asserting on values
        should not break because the kernel logged something.

        A klog line can also land in the MIDDLE of the JSON line rather
        than before it -- the console has no per-writer buffering, so a
        process exiting while this command is printing splices its
        message straight through the object. Nothing can parse that, so
        the command is simply re-asked: the splice is a collision, not a
        property of the answer. Re-asking rather than trying to unpick
        the fragment keeps this from silently "repairing" genuinely
        malformed output."""
        if command == "gui menu --json":
            return self.menu()   # the shell's to answer, not the WM's
        if command == "gui taskbar --json":
            return self.taskbar()   # the buttons are the shell's
        m = re.fullmatch(r"gui (%s) --json" % "|".join(CARD_REPORTS), command)
        if m:
            return self.card(m.group(1))
        return self._json(command)

    def card(self, name):
        """A tray card's report, on the SCREEN, as `gui NAME --json` gave it
        when the compositor drew the cards.

        Two programs know half each (toywm's wm_cards.h): the desktop shell
        lays the card out in its window and answers `diag start cards NAME`
        in screen coordinates; the compositor answers whether it is up, where
        its tray icon is and the facts behind the icon. The compositor's word
        wins where both speak -- what is closed there is gone from the screen.
        The clock's mark is the shell's, from the history toywm tells it of:
        asked again until it says what toywm's unread and Do not disturb do."""
        for _ in range(20):
            t = self._json(f"gui {name} --json")
            try:
                s = self._json(f"diag start cards {name}")
            except ValueError:
                return t   # no shell (the greeter): the compositor's half alone
            mark = 2 if t.get("dnd") else 1 if t.get("unread") else 0
            if s.get("open") == t.get("open") and (name != "notify" or s.get("mark") == mark):
                break   # else one of them is a message behind the other
            time.sleep(0.05)
        s.update(t)
        return s

    def _json(self, command):
        last_error = None
        # THE WM NOT UP YET IS NOT AN ANSWER: a tool that starts while the
        # desktop is (re)starting gets `no provider named gui` from the
        # kernel, and used to fail its first check on it. Waited for, up to
        # PROVIDER_WAIT_S -- a desktop that never comes back still fails.
        text = self.send(command)
        deadline = time.time() + PROVIDER_WAIT_S
        while re.search(r"no provider named `|(gui|diag: \w+) did not answer", text) and time.time() < deadline:
            time.sleep(0.25)
            text = self.send(command)
        for attempt in range(RETRIES_ON_SPLICED_JSON):
            if attempt:
                text = self.send(command)
            for line in reversed([l for l in text.splitlines() if l.strip()]):
                try:
                    return _json.loads(line)
                except ValueError as e:
                    last_error = e
        raise ValueError(f"no JSON in response to {command!r}: {text!r} ({last_error})")

    # -- conveniences over the raw commands ------------------------------

    def append_line(self, path, line, account=DESKTOP_ACCOUNT):
        """Append one line to `path` AS `account` (write_lines()'s reason:
        a root-made file in the person's ~/.config is one the app cannot
        rewrite under `fileperm=enforce`). One write, so it cannot tear."""
        cmd = f"printf '%s\\n' {shlex.quote(line)} >> {shlex.quote(path)}"
        if len(f"as {account} {cmd}".encode()) >= DBG_LINE_MAX:
            raise ValueError(f"append_line: past the debug console's {DBG_LINE_MAX - 1}-byte line")
        return self.as_user(cmd, account)

    def write_lines(self, path, lines, tries=25, account=DESKTOP_ACCOUNT):
        """Replace `path` in the guest with `lines`; True once all landed.

        **WRITTEN AS `account`** -- the desktop's by default, through
        as_user() -- because what a test writes is what an app would
        have saved: a root-made file in /tmp is one the app cannot
        rewrite under `fileperm=enforce`. `account=None` writes as root.

        Each line is ONE `printf '%s\n' 'LINE' >> PATH` through /bin/sh,
        the line single-quoted, so it lands byte for byte (no word
        splitting, no `#` comment, no glob) in a single write. The
        command returns when the writer has exited, so the next line
        cannot overtake it; the size check stays as the proof.
        """
        self.send(f"sh rm {path}")
        for i, line in enumerate(lines):
            cmd = f"printf '%s\\n' {shlex.quote(line)} {'>' if i == 0 else '>>'} {shlex.quote(path)}"
            full = f"as {account} {cmd}" if account else f"tsh {cmd}"
            if len(full.encode()) >= DBG_LINE_MAX:
                raise ValueError(f"write_lines: {len(full.encode())} bytes is past the debug console's "
                                 f"{DBG_LINE_MAX - 1}-byte line; write a longer line with `vm.py put`")
            if account:
                self.as_user(cmd, account)
            else:
                self.tsh(cmd)
            want = [ln.strip() for ln in lines[:i + 1]]
            size = sum(len(ln.encode()) + 1 for ln in lines[:i + 1])
            for _ in range(tries):
                got = [ln.strip() for ln in (self.send(f"sh cat {path}") or "").splitlines()]
                if all(w in got for w in want) and _first_int(self.send(f"sh wc -c {path}")) == size:
                    break
                time.sleep(0.2)
            else:
                return False
        return True

    def wait_network(self, timeout=30.0):
        """True once an interface has an address (`netctl` shows `inet`):
        a test that fetches right after boot otherwise races DHCP, and
        the fetch fails with "no such device" -- no interface to route on."""
        deadline = time.time() + timeout
        while time.time() < deadline:
            if "inet " in (self.send("sh netctl") or ""):
                return True
            time.sleep(0.3)
        return False

    def user_dir(self, path, account=DESKTOP_ACCOUNT):
        """A fresh folder at `path` shaped like a home: owned by `account`
        and mode 4755, so what root makes in it is `account`'s too
        (fs_new_attrs()'s SUIDDIR rule, docs/design/users-design.md). For a
        test's scaffold where the account could not make a folder itself
        (`/`); a file in /tmp is made with as_user() instead."""
        self.send(f"sh rm -r {path}")
        self.send(f"sh mkdir {path}")
        self.send(f"sh chown {account} {path}")
        self.send(f"sh chmod 4755 {path}")

    def events(self, prefix="uidemo:"):
        """Kernel log lines emitted since the last command, as a list.

        TRAP, and it has bitten twice: this filters the output of the ONE
        command it issues. A line printed while some OTHER command was in
        flight is consumed by that command's read and is invisible here
        -- spawn() polls `gui windows --json` while waiting for a window,
        so an app's own startup lines routinely land in one of those. Use
        logs() when you need everything the app said; it reads send()'s
        accumulated buffer instead. uidemo_test.py errored at startup
        roughly one run in six until it switched.

        klog output and command output share this wire, and injected
        input is asynchronous -- so the lines an event produces arrive
        AFTER the command that queued it returns, and land in the next
        read. Sending an empty line collects them. click()/drag()/key()
        below already do this and return the result, which is usually
        what you want; call this directly to sweep up anything else."""
        reply = self.send("")
        if self._log_thread is None:
            return [l for l in reply.splitlines() if l.startswith(prefix)]
        # The log is on its own port: what arrived since the command
        # BEFORE this sweep began -- the click or key that caused it --
        # after a moment for the tail of it to cross the wire.
        # `_consumed` stops two sweeps in a row returning the same lines:
        # both would otherwise start at the previous command's mark.
        # The start is taken BEFORE the catch-up: its `mark` is a command
        # too, and would move the previous command's mark past the click.
        with self._lock:
            start = max(self._prev_mark, self._consumed)
        self.log_caught_up()
        with self._lock:
            new = self._all_log[start:]
            self._consumed = len(self._all_log)
        return [l for l in new if l.startswith(prefix)]

    def log_caught_up(self, timeout=LOG_MARK_TIMEOUT_S):
        """The kernel log's own port has delivered everything logged up to
        now: a `mark` goes into the log and this waits until the log
        reader sees it -- a wait on the wire, not a guessed pause. Without
        a log port there is nothing to wait for; against a kernel with no
        `mark` command it falls back to the old 0.05 s."""
        if self._log_thread is None:
            return True
        self._mark_n += 1
        tag = f"{os.getpid()}.{self._mark_n}"
        reply = self.send(f"mark {LOG_MARK}{tag}") or ""
        if "unknown command" in reply:
            time.sleep(0.05)
            return True
        deadline = time.time() + timeout
        while time.time() < deadline:
            with self._lock:
                if tag in self._marks_seen:
                    self._marks_seen.discard(tag)
                    return True
            time.sleep(0.002)
        return False

    def logs(self, match="", clear=True):
        """Every console line seen so far containing `match`, newest last.

        Unlike events(), this does NOT filter to a prefix and does not
        lose lines to an intervening command -- send() accumulates
        everything into self.log_lines. Sweeps the wire first, so a
        message the kernel emitted since the last command is included.
        """
        self.send("")
        self.log_caught_up()   # the log's own port may be a moment behind
        with self._lock:
            hits = [l for l in self.log_lines if match in l]
            if clear:
                self.log_lines = [l for l in self.log_lines if match not in l]
        return hits

    # A verdict the WM itself declared void: the comparison measured
    # nothing, so the line is a note and not a finding. See
    # wm_render_frame()'s verification block for each one's reasoning --
    # the big one is that a client window's content lives in another
    # process's memory and cannot be held still for three renders.
    VOID_VERDICTS = ("verdict void",)

    def damage_bugs(self, clear=True, include_void=False):
        """`wm: DAMAGE BUG` reports seen so far -- the assertion for any
        test run under `gui damage verify on`.

        Assert this is empty after exercising whatever you changed. The
        WM reports each distinct failure once (see wm_render.c), so a
        long exercise yields one line per distinct bug, not per frame.

        VOID VERDICTS ARE EXCLUDED BY DEFAULT, and that is the whole
        difference between a useful signal and a wall of noise: the WM
        prints a line whenever the two renders differ, then says whether
        the difference means anything. Counting the voided ones as
        failures made damage_sweep.py report 22 violations on a desktop
        with no damage bug in it at all. Pass include_void=True to see
        them -- worth doing when a real one is suspected of hiding among
        them.
        """
        hits = self.logs("DAMAGE BUG", clear=clear)
        if include_void:
            return hits
        return [h for h in hits if not any(v in h for v in self.VOID_VERDICTS)]

    def damage_bugs_void(self, clear=False):
        """The reports the WM declared void, for a caller that wants to
        show them without failing on them."""
        return [h for h in self.logs("DAMAGE BUG", clear=clear)
                if any(v in h for v in self.VOID_VERDICTS)]

    def settle(self, seconds=None, sync=True, title=None):
        """Wait for queued synthetic input to actually drain, then pause
        `seconds` for the frame it caused to finish.

        Polls `gui state`'s `pending` count -- the number of injected
        events the WM has not delivered yet -- instead of sleeping a
        guessed interval. See this module's SETTLE_S comment for why the
        guess was wrong and what it broke.

        Falls back to a plain sleep against an older kernel whose `gui
        state --json` predates the `pending` field, so a mismatched
        checkout degrades to the old behaviour rather than erroring.

        Then `gui sync` (sync()): the clients the input went to have drawn
        it and the frame is composited -- and THEN the grace, for work
        after the frame. `settle(0)` is the frame alone; `sync=False` is
        the old wait, for a positive control. `title` adds that window's
        client to the ones asked. True when the sync answered.
        """
        deadline = time.time() + SETTLE_TIMEOUT_S
        while time.time() < deadline:
            try:
                st = self.state()
                pending = st.get("pending")
                # A window animation in flight is motion the WM itself
                # asked for; a frame compared while one runs is a frame
                # of a ghost. Absent on an older WM, and then ignored.
                anims = st.get("anims", 0)
            except (ValueError, KeyError):
                pending, anims = None, 0
            if pending is None:      # kernel without the field -- old behaviour
                time.sleep(SETTLE_S if seconds is None else seconds)
                return False
            if pending == 0 and anims == 0:
                break
            time.sleep(0.02)
        else:
            raise TimeoutError(
                f"injected input still pending after {SETTLE_TIMEOUT_S}s -- "
                "is the WM loop still running?")
        # DELIVERED IS NOT DRAWN: the input is in the clients' queues, and
        # `gui sync` asks them (abi/win_proto.h, WIN_EV_SYNC) to say when
        # it is handled, its frame is on the screen AND the app is idle --
        # no worker's result still to post, nothing it marked busy
        # (uapp_work_begin()). So no grace follows a sync that answered:
        # the 0.25 s that did cost 29% of the suite's time (2026-11-18).
        # `seconds` waits on top, for a caller that asks; a sync nobody
        # could answer (an older WM, a client that is not uapp) falls
        # back to the old pause.
        answered = self.sync(title=title) if sync else False
        if seconds is None:
            seconds = 0 if answered else SETTLE_S
        if seconds:
            time.sleep(seconds)
        return answered

    def sync(self, timeout=SYNC_TIMEOUT_S, title=None):
        """One `gui sync` round trip: True once the clients holding the
        keyboard and the pointer -- and the window titled `title`, when
        given -- have handled everything sent to them so far and the frame
        it caused is composited; False when one did not answer in
        `timeout` (a client that is not uapp) or the WM predates the
        command."""
        try:
            serial = int(self.json("gui sync" + (f" {title}" if title else "")).get("serial", 0))
        except (ValueError, KeyError, TypeError, AttributeError):
            return False
        if not serial:
            return False
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                sy = self.state().get("sync", {})
                done = int(sy.get("done", 0))
            except (ValueError, KeyError, TypeError, AttributeError):
                return False
            if done == serial:
                if self._clock is not None and "presents" in sy:
                    self._clock.synced_presents = sy["presents"]
                return True
            time.sleep(0.01)
        return False

    # --- waits the WM decides (docs/design/gui-test-sync-design.md) -----------

    def wait(self, what, timeout=SPAWN_TIMEOUT_S):
        """`gui wait <what>`, then ask after its ticket until it is decided.

        THE COMPOSITOR EVALUATES THE CONDITION, every frame and on every
        ask, so the answer is its state rather than a sample this end
        happened to take. Returns the final reply -- `state` is `done`,
        `timeout` or `exited` (a `--pid` that ended first) -- or None when
        the WM has no `gui wait` (an older build): the caller falls back.
        """
        ms = int(timeout * 1000)
        kind, _, rest = what.partition(" ")
        try:
            r = self.json(f"gui wait {kind} --ms {ms} {rest}".rstrip())
        except ValueError:
            return None
        ticket = r.get("ticket", 0)
        # The host's own bound is only a hang guard: the guest's decides.
        deadline = time.time() + timeout + 15
        while r.get("state") == "pending" and time.time() < deadline:
            time.sleep(WAIT_POLL_S)
            try:
                r = self.json(f"gui waited {ticket}")
            except ValueError:
                return None
        return r

    def wait_window(self, title, timeout=SPAWN_TIMEOUT_S, pid=None):
        """The window titled `title` listed AND its first frame presented.
        With `pid`, the wait fails as soon as that process is gone -- but ANY
        window of the title answers it, since a single-instance app's second
        copy hands over to the first (wm_debug_wait.c): a caller opening a
        second window of one title counts them. The window dict, or None."""
        r = self.wait(f"window {'--pid %d ' % pid if pid else ''}{title}", timeout)
        if r is None:
            return self._poll_window(title, timeout)
        return self.window(title) if r.get("state") == "done" else None

    def wait_settings(self, timeout=10.0):
        """True once the compositor has APPLIED every setting set so far
        (`gui wait settings`): it hears the registry's generation move and
        re-reads its config cache on a worker, so a `config set` that has
        returned is not yet a setting the next frame draws with. An older
        WM: the 0.8 s pause this replaces."""
        r = self.wait("settings", timeout)
        if r is None:
            time.sleep(0.8)   # sleep-ok: no `gui wait settings` to ask
            return True
        return r.get("state") == "done"

    def set_setting(self, name, value, timeout=10.0):
        """`config set NAME VALUE` as the desktop's person (send() runs `sh
        config` as them), then waited for: applied by the compositor and a
        frame drawn with it. Not for a setting another process applies --
        display.scale goes through fontd (wait_scale())."""
        self.send(f"sh config set {name} {value}")
        ok = self.wait_settings(timeout)
        self.settle()
        return ok

    def wait_gone(self, title, timeout=10.0):
        """True once no window is titled `title`."""
        r = self.wait(f"gone {title}", timeout)
        if r is None:
            deadline = time.time() + timeout
            while time.time() < deadline and self.window(title):
                time.sleep(0.2)
            return self.window(title) is None
        return r.get("state") == "done"

    def wait_widget(self, title, name, timeout=15.0):
        """The window's client has REPORTED widget `name` with a real rect
        (its widget map, sent from its draw) -- what a test reading
        widgets() right after an open or a page change needs first. The
        widget's entry from widgets(), or None."""
        r = self.wait(f"widget {name} {title}", timeout)
        if r is not None and r.get("state") != "done":
            return None
        if r is None:
            deadline = time.time() + timeout
            while time.time() < deadline and name not in self.widgets(title):
                time.sleep(0.2)
        return self.widgets(title).get(name)

    def _poll_window(self, title, timeout):
        """The old way, for a WM with no `gui wait`: poll the window list."""
        deadline = time.time() + timeout
        while time.time() < deadline:
            win = self.window(title)
            if win is not None:
                while (win.get("client_pid", 0) > 0
                       and win.get("first_frame", {"w": 1})["w"] == 0
                       and time.time() < deadline):
                    time.sleep(0.1)
                    win = self.window(title) or win
                return win
            time.sleep(0.2)
        return None

    def windows(self):
        return self.json("gui windows --json")["windows"]

    def window(self, title):
        """The window whose title matches, or None. Two windows with one
        title give the lowest in z-order -- use windows() directly there."""
        for w in self.windows():
            if w["title"] == title:
                return w
        return None

    def msgbox_button(self, title, label, timeout=10.0):
        """The screen rect {x, y, w, h} of button `label` on the message box
        titled `title` (ui/uui_msgbox.h -- "Save changes to notes.txt?" from
        ui/uui_document.h), or None. A dialog window sends no widget map, so
        the rect is the box's own layout log ("msgbox: layout <label> x y w
        h", content-relative; a label may hold spaces), its LAST line -- the
        box is presented, and so laid out, before the wait returns. The APP
        must have started with `desktop.layout_log` on (a fresh test image
        has it), or the box logs nothing and this answers None."""
        win = self.wait_window(title, timeout)
        if not win:
            return None
        c = win["content"]
        prefix = f"msgbox: layout {label} "
        deadline = time.time() + timeout
        while time.time() < deadline:
            lines = [ln for ln in self.logs(prefix, clear=False) if len(ln.split(prefix, 1)[1].split()) >= 4]
            if lines:
                x, y, w, h = (int(v) for v in lines[-1].split(prefix, 1)[1].split()[:4])
                return {"x": c["x"] + x, "y": c["y"] + y, "w": w, "h": h}
            time.sleep(0.1)   # sleep-ok: polls the guest log for the box's layout, bounded
        return None

    def msgbox_answer(self, title, label, timeout=10.0):
        """Click `label` on the message box titled `title` and wait for the
        box to go. True when it was clicked and went."""
        r = self.msgbox_button(title, label, timeout)
        if not r:
            return False
        self.click(r["x"] + r["w"] // 2, r["y"] + r["h"] // 2)
        return self.wait_gone(title, timeout)

    def caption_button(self, title, kind):
        """The centre of `title`'s "minimize", "maximize" or "close"
        button, asked of the window manager's own hit test: where they sit
        is the theme's (desktop.titlebar), so never a fixed offset."""
        w = self.window(title)
        y = (w["y"] + w["content"]["y"]) // 2
        xs = [x for x in range(w["x"] + w["w"] - 2, max(w["x"], w["x"] + w["w"] - 260), -4)
              if self.probe(x, y).get("region") == f"{kind}-button"]
        if not xs:
            raise LookupError(f"no {kind} button on {title!r}")
        return (xs[0] + xs[-1]) // 2, y

    def close_window(self, title, timeout=5.0):
        """Ask the window titled `title` to close, the way its close button
        does, and wait until it is gone. True when it went, False when there
        was no such window or it is still up (an app may refuse, as
        `on_close` lets it). `gui close` takes a z-order index, which is
        what every caller used to look up by hand."""
        w = self.window(title)
        if not w:
            return False
        self.send(f"gui close {w['z']}")
        return self.wait_gone(title, timeout)

    def focus_window(self, title, timeout=5.0):
        """Give the window titled `title` the keyboard by its taskbar button,
        as a person does. FOR A WINDOW NO DESKTOP LAUNCH OPENED -- a shell's
        -- which focus stealing prevention leaves behind the one in front,
        where a test's keys still go. True once it has the focus."""
        from harness import poll
        def focused():
            return bool((self.window(title) or {}).get("focused"))
        if focused():
            return True
        # Waited for: a window is called "Client" until its program names it.
        b = poll(lambda: next((b for b in self.taskbar()["buttons"] if b.get("title") == title), None), timeout)
        if not b:
            return False
        self.click(b["cx"], b["cy"])
        return bool(poll(focused, timeout))

    def window_settled(self, title, timeout=8.0):
        """window(title) once its rect has stopped changing, or None. A NEW
        window may be moved and asked to shrink right after it opens (the
        WM fits it into the work area, wm_geometry_fit()), so a rect read
        at once can be one the window is about to leave. The fit is made
        as the window is created, its resize queued to the client ahead of
        any sync, so a settle() on the window between two reads covers it
        (and an open animation) -- no fixed gap."""
        deadline = time.time() + timeout
        last = None
        while time.time() < deadline:
            w = self.window(title)
            rect = w and (w["x"], w["y"], w["w"], w["h"])
            if w and rect == last:
                return w
            last = rect
            if w:
                self.settle(title=title)
            else:
                time.sleep(0.05)
        return self.window(title)

    def processes(self):
        """Every process as a dict: pid, ppid, pgid, state, cpu, name.

        Parsed from `/bin/ps`, which is run through the KERNEL's shell
        over this socket -- a different reader from whatever ring-3 shell
        is under test, so a broken one cannot make this agree with it.

        `state` is the column verbatim (`ready`, `run`, `block(pipe)`,
        `stopped`, `zombie`), and `cpu` is seconds as a float. **`cpu` is
        how you tell a suspended process from an idle one**: a label says
        what the kernel thinks, and only a number that stops advancing
        says the scheduler agrees. Two tools hand-rolled this parser in
        one session before it moved here.

        A ZOMBIE IS INCLUDED. Filter it out for "is it still running"
        questions and ask about it separately for "was everything
        reaped" -- mixing the two makes every count ambiguous between
        them.
        """
        out = self.send("sh ps") or ""
        rows = []
        for line in out.splitlines():
            f = line.split()
            # pid and ppid are the first two columns and both numeric;
            # the name is last, because it is the only column that can
            # contain nothing surprising. Anything else on this socket
            # (kernel log lines, the echoed command) fails that shape.
            if len(f) < 7 or not f[0].isdigit() or not f[1].isdigit():
                continue
            try:
                cpu = float(f[4])
            except ValueError:
                continue
            rows.append({"pid": int(f[0]), "ppid": int(f[1]), "pgid": int(f[2]),
                         "state": f[3], "cpu": cpu, "name": f[-1]})
        return rows

    def run_and_wait(self, command, timeout=30.0):
        """`sh spawn` a program with NO WINDOW and wait for it to exit --
        no sync can see one finish (it has no client to ask), so a test
        that only settles reads its output before it is written. True
        once it is gone; False if it did not start or outlived `timeout`."""
        from harness import poll
        m = re.search(r"started as pid (\d+)", self.send(f"sh spawn {command}") or "")
        if not m:
            return False
        pid = int(m.group(1))
        return bool(poll(lambda: not any(p["pid"] == pid and p["state"] != "zombie"
                                         for p in self.processes()), timeout))

    def wait_process_gone(self, name, timeout=15.0):
        """Wait until no process called exactly `name` runs. True when none
        does. A window that closed is not a program that ended: it saves,
        and logs, after its window has gone."""
        from harness import poll
        return bool(poll(lambda: not any(p["name"] == name for p in self.processes_named(name)), timeout))

    def processes_named(self, prefix, include_zombies=False):
        """Every process whose name starts with `prefix`. Zombies are
        excluded by default -- see processes()."""
        return [p for p in self.processes()
                if p["name"].startswith(prefix)
                and (include_zombies or p["state"] != "zombie")]

    def probe(self, x, y):
        return self.json(f"gui probe {x} {y} --json")

    def widgets(self, title=""):
        """The client's named controls, keyed by name.

        Each value carries the CONTENT-relative rect the client reported
        plus `screen`, the same rect where a click goes -- so a caller
        never does the window-origin arithmetic that is the usual source
        of a test clicking 24 pixels off after a window moved.

        The map comes from the CLIENT (abi/win_proto.h, WIN_REQ_WIDGET):
        the compositor cannot see inside a window, so a client that
        reports nothing -- a kernel-space app, one with no NAMED items --
        answers {} rather than failing. `title` picks a window; the
        default is the frontmost.
        """
        j = self.json(f"gui widgets {title} --json".replace("  ", " "))
        return {w["name"]: w for w in j.get("widgets", [])}

    def widget_at(self, x, y):
        """The name of the control at a screen point, or None."""
        return self.probe(x, y).get("widget")

    def widget_center(self, name, title=""):
        """Screen (x, y) to click for a named control.

        Raises rather than returning a plausible-looking (0, 0): a click
        at the origin lands on the window's corner and the test fails
        somewhere else entirely.
        """
        # A client reports its controls with its first frame, a moment after
        # its window is up (crashtest_test, 1 run in 6).
        deadline = time.time() + 5
        while not (w := self.widgets(title).get(name)) and time.time() < deadline:
            self.settle(0.1)
        if not w:
            have = ", ".join(sorted(self.widgets(title))) or "(none reported)"
            raise KeyError(f"no widget named {name!r}; this window has: {have}")
        return w["screen"]["x"] + w["w"] // 2, w["screen"]["y"] + w["h"] // 2

    def menu(self):
        """The Start menu's geometry, rows and apps, on the SCREEN; its open
        submenus as `menu`, with desktop.start.layout=menu.

        Two programs know half each: the desktop shell lays the menu out in
        its own window (`diag start menu`), and the compositor has that window
        somewhere, or would put it there (`gui shell`). `open` is the
        compositor's word: what is closed there is gone from the screen,
        whether or not the shell has heard yet."""
        for _ in range(20):
            s = self.json("gui shell")
            m = self.json("diag start menu")
            up = s["start"] == "up"
            if m["open"] == up or s["start"] == "opening":
                break   # else one of them is a message behind the other
        m["open"] = up
        ox, oy = s["rect"][:2]
        levels = m.get("menu", [])   # the cascading layout's submenus, the first beside the column
        for r in ([m] + m["rows"] + [r["icon"] for r in m["rows"] if "icon" in r] +
                  levels + [r for lv in levels for r in lv["rows"]]):
            for k, o in (("x", ox), ("cx", ox), ("y", oy), ("cy", oy), ("thumb_y", oy)):
                if k in r:
                    r[k] += o
        return m

    def desktop(self):
        """The desktop's icons, on the SCREEN: {"size", "size_word", "drop",
        "icons": [...]}, asked of the desktop shell, which draws them
        (`diag start icons N`, a page at a time: a reply is 16 KB). No
        icons while there is no shell to ask."""
        for _ in range(4):
            out, at = None, 0
            try:
                while at >= 0:
                    page = self.json(f"diag start icons {at}")
                    if out is None:
                        out = page
                    else:
                        out["icons"] += page["icons"]
                    at = page.pop("next")
            except ValueError:
                # A build whose compositor drew them (before 2026-12-24), which
                # a bench is still pointed at: `gui icons` had them.
                was = self.json("gui icons --json")
                return was if "icons" in was else {"up": False, "size": 0, "size_word": "", "drop": "", "icons": []}
            rows = [i["row"] for i in out["icons"]]
            if rows == sorted(set(rows)):
                break   # else the folder was listed again between two pages
        return out

    def _desk(self):
        """`diag start desk`, or {} with no shell."""
        try:
            return self.json("diag start desk")
        except ValueError:
            return {}

    def dialog(self):
        """The question on the screen, {"open", "message", "buttons"}: the
        compositor's own (`gui dialog`), else the desktop's, which is a
        message box of the shell's."""
        d = self.json("gui dialog --json") or {}
        r = {} if d.get("open") else self._desk()
        ask = r.get("ask", "")
        if not ask:
            return d
        buttons = []
        for label in ({"Delete": "Delete", "Empty Recycle Bin": "Empty"}.get(r["ask_title"], "Move"), "Cancel"):
            b = self.msgbox_button(r["ask_title"], label, timeout=5.0)
            if b:
                buttons.append(dict(b, label=label, cx=b["x"] + b["w"] // 2, cy=b["y"] + b["h"] // 2))
        return {"open": True, "message": ask, "buttons": buttons, "body": "", "rows": []}

    def ctxmenu(self):
        """The open right-click menu's geometry and rows, or open=False: the
        compositor's (a window's, the taskbar's, Start's), else the
        desktop's own, which is the shell's.

        Same shape as menu(). Use ctxmenu_row(label) to get a row's
        centre rather than computing one from item_h -- a derived row
        index is exactly what docs/gui-guidelines.md says not to do.
        """
        m = self.json("gui ctxmenu --json")
        levels = [] if m.get("open") else self._desk().get("menu", [])
        if not levels:
            return m
        # ON THE SCREEN, each level a popup of the shell's that the compositor
        # shows with its first frame: a click before that goes under it.
        deadline = time.time() + 5.0
        while time.time() < deadline and sum(bool(w.get("popup")) for w in self.windows()) < len(levels):
            time.sleep(0.05)   # sleep-ok: polls the compositor's own window list
        m = dict(levels[0], open=True)
        for key, lv in zip(("sub", "sub2"), levels[1:]):
            m[key] = lv
        return m

    def ctxmenu_row(self, label):
        """(x, cy) of the context-menu row with this label, or None."""
        m = self.ctxmenu()
        if not m.get("open"):
            return None
        for r in m.get("rows", []):
            if r.get("label") == label:
                # A command-strip button has its own x and width; a row
                # spans the menu. `cx` is absent from an older WM.
                return (r.get("cx", m["x"] + m["w"] // 2), r["cy"])
        return None

    def window_row(self, label):
        """(x, cy) of a WINDOW CONTROL's row (Minimize, Restore, ...) in the
        open menu, or None: at the top of the title bar's menu, or under
        More in a taskbar button's jump list -- which this opens."""
        row = self.ctxmenu_row(label)
        more = None if row else self.ctxmenu_row("More")
        if not more:
            return row
        self.click(*more)
        sub = self.ctxmenu().get("sub") or {}
        for r in sub.get("rows", []):
            if r.get("label") == label:
                return (sub["x"] + sub["w"] // 2, r["cy"])
        return None

    # What the desktop shell's half of `gui taskbar --json` carries (`diag
    # start taskbar`, already on the screen), and its value with no shell.
    TASKBAR_SHELL_KEYS = {"start": None, "buttons": [], "pins": [], "overflow": None, "hover": -1,
                          "armed": False, "dragging": False, "gliding": False, "glide_frames": 0,
                          "numbers": [], "hidden": 0, "listed": 0, "truncated": False,
                          "tray_pressed": -1, "tray": [], "clock": None, "items": []}
    # What both halves say: the shell's must be the compositor's strip as it is
    # NOW, or one of them is a message behind the other.
    TASKBAR_AGREE = ("band", "position", "tray_x", "serial", "pin_ids")
    TASKBAR_CONF = ("buttons_kind", "align_center", "start_center", "theme", "combine")

    def taskbar(self, timeout=3.0):
        """The taskbar's report, on the SCREEN, under the keys `gui taskbar
        --json` carried when the compositor drew the whole strip.

        Two programs know half each (docs/design/deskshell-design.md, "The
        taskbar (stage 4)"): toywm keeps the band, the panel, the settings,
        and the tray's start and the show-desktop strip as the shell sent them
        (`gui taskbar --json`); the desktop shell lays out and draws Start,
        the buttons, the pins, the overflow button and the tray (`diag start
        taskbar`, screen coordinates): `tray_pressed`, the show-desktop
        strip's `hover`, each item's rect (`tray`), the `clock` and what each
        icon shows (`items`). A button's
        `index` and the `hover` are `gui windows` numbers, which toywm's `nth`
        maps from the window's open_seq. Asked again until both describe the
        same strip -- the band, the edge, the tray's start, the settings, the
        window list's serial and the pins' order -- so a setting or a window just changed is
        not read half old; past `timeout` the last pair is merged as it is."""
        deadline = time.time() + timeout
        while True:
            t = self._json("gui taskbar --json")
            s = None
            if t.get("shell"):
                try:
                    s = self._json("diag start taskbar")
                except ValueError:
                    s = None   # the shell is restarting
            if s is None or (s.get("told") and all(s.get(k) == t.get(k) for k in self.TASKBAR_AGREE) and
                             all(s.get("conf", {}).get(k) == t.get(k) for k in self.TASKBAR_CONF)):
                break
            if time.time() >= deadline:
                break
            time.sleep(0.05)
        m = dict(t)
        if "nth" not in t:
            return m   # a build whose compositor drew the whole strip
        nth = {seq: n for seq, n in t["nth"]}
        for k, empty in self.TASKBAR_SHELL_KEYS.items():
            m[k] = s.get(k, empty) if s else (list(empty) if isinstance(empty, list) else empty)
        for b in m["buttons"]:
            b["index"] = nth.get(b.get("seq"), -1)
        if s and s.get("hover_seq"):
            m["hover"] = nth.get(s["hover_seq"], -1)
        if m["overflow"]:
            m["overflow"]["open"] = bool(t.get("overflow_open"))   # the list is toywm's menu
        # The strip's hover is the shell's; whether the desktop shows by it toywm's.
        sd = dict(t.get("show_desktop") or {})
        sd["hover"] = bool(((s or {}).get("show_desktop") or {}).get("hover"))
        m["show_desktop"] = sd
        return m

    def state(self):
        return self.json("gui state --json")

    def frame_clock(self):
        """`gui fb --json` -- presents, age_ms, lease -- or None. UNSEEN by
        events(): the log marks are put back, so a screenshot between an
        action and events() does not eat what the action logged."""
        with self._lock:
            marks = self._prev_mark, self._mark
        try:
            text = self._send("gui fb --json", timeout=2.0)
        except OSError:
            return None
        finally:
            with self._lock:
                self._prev_mark, self._mark = marks
        for line in reversed(text.splitlines()):
            try:
                return _json.loads(line)
            except ValueError:
                continue
        return None

    def desktop_up(self):
        """True once `gui state --json` names a screen -- the WM answers it
        only while it holds the compositor role. (Plain `gui state` is
        text: a tool that looked for "windows" in it waited out its limit.)"""
        try:
            return bool(self.state().get("screen"))
        except (ValueError, AttributeError):
            return False

    def watch(self, x, y, w, h):
        """Arm `gui watch` on a screen rect and return its id: the WM records
        the rect's hash after every composed frame that changes it. Sent
        ONCE through send(), not json(): json() re-asks on a spliced reply,
        and re-asking this arms a second watch. A reply that lost its id
        line turns off whatever it armed (matched by rect) before raising."""
        out = self.send(f"gui watch {x} {y} {w} {h}")
        for line in reversed(out.splitlines()):
            m = re.search(r'\{"id":(\d+),"rect"', line)
            if m:
                return int(m.group(1))
        for line in reversed(self.send("gui watch").splitlines()):
            try:
                for wt in _json.loads(line):
                    if wt["rect"] == [x, y, w, h]:
                        self.send(f"gui watch off {wt['id']}")
                break
            except (ValueError, TypeError, KeyError):
                continue
        raise RuntimeError(f"gui watch {x} {y} {w} {h} armed nothing: {out!r}")

    def watched(self, wid, off=False):
        """The watch's record: `frames` that drew anything since it was
        armed, `hashed` (those that drew into the rect), `changes` -- how
        many different pictures, the one at arming counted -- and `recent`,
        the last few with their frame and time. `off` removes it after
        reading."""
        try:
            return self.json(f"gui watch {wid}")
        finally:
            if off:
                self.send(f"gui watch off {wid}")

    def pictures(self, x, y, w, h, span, want=0):
        """How many DIFFERENT pictures a screen rect showed over `span`
        seconds, as the compositor composed them -- for a test about motion,
        where two host screendumps a sleep apart sample a moving picture at
        the host's pace and miss it under load. With `want`, returns as soon
        as that many were seen; without, it is a stillness check over the
        whole span. Park the pointer outside the rect first: a
        software-drawn sprite is part of the picture."""
        wid = self.watch(x, y, w, h)
        try:
            end = time.time() + span
            rec = self.watched(wid)
            while time.time() < end and not (want and rec["changes"] >= want):
                time.sleep(0.1)  # sleep-ok: stillness is measured over a span; motion returns early
                rec = self.watched(wid)
            return rec["changes"]
        finally:
            self.send(f"gui watch off {wid}")

    def cursor(self):
        """Where the kernel thinks the REAL cursor is, as (x, y).

        The one authoritative answer. QMPSession tracks the cursor
        client-side by accumulating the relative deltas it sent, which is
        all it can do -- there is no absolute-position query in the PS/2
        path -- and that estimate drifts whenever the guest doesn't apply
        a delta in full.
        """
        c = self.state()["cursor"]
        return (c["x"], c["y"])

    # WM_CURSOR_* (userland/apps/system/toywm/wm_internal.h): 0 normal, 1 resize-h,
    # 2 resize-v, 3 diagonal, 4 text, 5 wait, 6 the other diagonal,
    # 7 hand, 8 move, 9 not-allowed, 10 crosshair, 11 grab, 12 grabbing,
    # 13 none (the client draws its own), 14 a client's own image (its id
    # is `gui state`'s cursor.image). DIAG is the \ axis (top-left/
    # bottom-right), DIAG2 the /.
    (CURSOR_NORMAL, CURSOR_H, CURSOR_V, CURSOR_DIAG,
     CURSOR_TEXT, CURSOR_WAIT, CURSOR_DIAG2,
     CURSOR_HAND, CURSOR_MOVE, CURSOR_NOT_ALLOWED, CURSOR_CROSSHAIR,
     CURSOR_GRAB, CURSOR_GRABBING, CURSOR_NONE, CURSOR_CLIENT) = range(15)

    def scene_repaints(self):
        """The WM's SCENE repaint count (`gui state`'s `scene repaints`), or
        -1 when the reply has none. Cursor-only moves do not count -- which
        is what makes it the answer to "did that input repaint anything?"."""
        m = re.search(r"scene repaints: (\d+)", self.send("gui state") or "")
        return int(m.group(1)) if m else -1

    def clock_ticks(self):
        """How many times the tray clock has updated (`gui state`'s `clock
        ticks`) -- each one asks for a frame -- or -1."""
        m = re.search(r"clock ticks: (\d+)", self.send("gui state") or "")
        return int(m.group(1)) if m else -1

    def wait_clock_tick(self, timeout):
        """Poll until the tray clock ticks. Returns the seconds it took, or
        None -- for a test that must act just AFTER a tick, so the next one
        is a second away and cannot stand in for a frame it is timing."""
        t0 = time.time()
        c0 = self.clock_ticks()
        while c0 >= 0:
            if self.clock_ticks() > c0:
                return time.time() - t0
            if time.time() - t0 >= timeout:
                break
            time.sleep(0.01)
        return None

    def wait_scene_repaint(self, after, timeout):
        """Poll until the scene repaint count passes `after`. Returns the
        seconds it took, or None once `timeout` has passed -- BOUNDED, so a
        caller can assert "a frame came at once" against a tight bound."""
        t0 = time.time()
        while True:
            n = self.scene_repaints()
            if n > after:
                return time.time() - t0
            if time.time() - t0 >= timeout:
                return None
            time.sleep(0.01)

    def cursor_shape(self):
        """The shape the compositor would DRAW under the pointer right
        now -- the frame's edge rules and the client's WIN_REQ_CURSOR
        already resolved against each other. The alternative is
        recognising a 15x21 sprite in a screenshot."""
        return self.state()["cursor"].get("shape", 0)

    def warp_cursor(self, qmp, x, y, tries=8, tol=1, settle=True):
        """Move the REAL cursor to (x, y) and confirm it arrived.

        Needed because QMPSession.goto() is open-loop: it sends chunked
        relative deltas and then ASSUMES the cursor is where it aimed.
        Measured, a large jump lands roughly a third of the way -- asking
        for (611, 378) from (640, 150) ended up at (630, 226) -- and
        because the client-side estimate was updated anyway, a second
        goto() then sends a zero delta and never corrects. The failure
        mode is a hover test that reports no hover on a control the
        cursor never reached.
        
        So: aim, ask the kernel where it actually got to, and re-aim at
        the remaining error until it's there. Returns the final position.

        Use this for anything that needs the cursor PARKED (hover states,
        pixel probes). `gui move` cannot do that job -- injected input
        overrides the mouse for one WM iteration only, after which the
        real pointer takes over again and the hover is recomputed away.
        """
        # `gui warp` IF THE GUEST HAS IT: the kernel puts the pointer
        # there and answers with where it landed, so one round trip
        # replaces the aim-measure-correct loop below -- and it is the
        # only way that works on real hardware, where there is no
        # emulator input layer to inject through. The reply is the
        # DRIVER's position, clamped, not an echo of the request.
        reply = self.send(f"gui warp {x} {y}") or ""
        for line in reply.splitlines():
            if "pointer at (" in line:
                got = line.split("pointer at (", 1)[1].split(")", 1)[0]
                try:
                    cx, cy = (int(v) for v in got.split(","))
                except ValueError:
                    break
                # TELL THE EMULATOR WHERE THE POINTER WENT. QMP moves
                # the cursor in RELATIVE deltas from its own estimate,
                # so a warp the kernel performed leaves that estimate
                # stale and the NEXT click_at() aims from the wrong
                # origin -- measured: osk_test's tray click missed and
                # the panel never opened, while the warp itself was
                # perfect. The old aim-and-correct loop kept the two in
                # step by construction; this has to say so.
                try:
                    qmp.pos[0], qmp.pos[1] = cx, cy
                except (AttributeError, TypeError):
                    pass
                # Let the compositor take the raw event -- and the app go
                # idle, which a test acting DURING a long job must not
                # wait for (settle=False; the job is work until it ends).
                if settle:
                    self.settle()
                return (cx, cy)

        # An older guest: aim through the emulator, ask where it got to,
        # re-aim at the remaining error. QMPSession.goto() is open-loop
        # and a large jump lands roughly a third of the way.
        for _ in range(tries):
            qmp.goto(x, y)
            self.settle()
            cx, cy = self.cursor()
            if abs(cx - x) <= tol and abs(cy - y) <= tol:
                return (cx, cy)
            # Correct against the truth, not against the estimate.
            qmp.pos[0], qmp.pos[1] = cx, cy
        return self.cursor()

    def drag_real(self, qmp, x0, y0, x1, y1, steps=4):
        """Press, move, release with the REAL pointer, one confirmed
        warp per step -- the only drag a ring-3 CLIENT actually sees.

        `gui drag` and QMPSession.drag() both fail here, for two
        different reasons, and both fail SILENTLY as "the app ignored
        the drag":

        * `gui drag` queues injected positions the WM consumes one per
          iteration, and between them it reads the real mouse again --
          so the client gets a leave event and no held motion at all.
        * QMPSession.drag() sends its moves faster than the guest draws
          frames under TCG, so the WM sees ONE position change: the
          press and the release land on the same pixel and the client
          is never told anything moved. Measured: a 152px drag showed
          `mx` identical on every frame from press to release.

        A kernel-side app does not notice either problem, because the
        WM calls its on_press every tick with the current position --
        which is why scrollbar_test passes on `gui drag` and a client
        test cannot. Only a CLIENT needs this.

        warp_cursor() is what makes each step land: goto() is open-loop
        and the WM accelerates the delta, so an unconfirmed move ends up
        roughly a third of the way there.
        """
        self.warp_cursor(qmp, x0, y0)
        qmp.mouse_down()
        self.settle()
        for i in range(1, steps + 1):
            self.warp_cursor(qmp, x0 + (x1 - x0) * i // steps,
                             y0 + (y1 - y0) * i // steps)
        qmp.mouse_up()
        self.settle()
        return self.cursor()

    def warp_confirmed(self, qmp, x, y, check, tries=6, settle=0.25):
        """Warp to (x, y) and confirm the APP agrees what is under it.

        warp_cursor() above confirms the cursor's POSITION, which is a
        different claim: it proves the pointer is where you aimed, not
        that where you aimed is what you meant. A list row is one line
        tall, so a y computed from a stale origin, a scrolled view or a
        column header lands on a neighbouring row -- perfectly plausible,
        and the reason the failure reads as "the click did nothing"
        rather than "the click hit the wrong thing".

        `check` is a callable returning truthy when the app REPORTS the
        intended target under the pointer (its hovered row, its hot
        button). Returns True once it does, False if it never did -- and
        a caller that ignores the return value is back to guessing, so
        assert on it.

        Costs one extra layout read per try, which is cheaper than one
        wrong-row failure is to diagnose.
        """
        for _ in range(tries):
            self.warp_cursor(qmp, x, y)
            time.sleep(settle)
            if check():
                return True
        return False

    def hover_frames(self, qmp, tmp, rest_at, hover_at, prefix="hover"):
        """Two SETTLED frames of the same screen: pointer parked away
        from the control, then on it. Returns (rest_png, hover_png).

        THREE THINGS THIS PACKAGES, each of which has cost a run:

        1. **The REAL cursor, warped and confirmed.** `gui move` is one
           WM iteration -- the injected position overrides the mouse for
           the single wm_run() pass that consumes it, and the next pass
           reads the driver again and snaps back. It is exactly right
           for a click (press and release are edges) and useless for
           hover, which has to persist while a capture is taken. A tool
           that hovers with `gui move` photographs the frame AFTER the
           pointer left, and reports a working hover as dead.
        2. **Settled frames.** A capture landing mid-paint fails a
           comparison that has nothing wrong with it -- and with the WM
           in ring 3 the client's repaint is an extra process hop whose
           timing varies with load. See QMPSession.stable_pixels().
        3. **A rest frame with the pointer somewhere real.** The cursor
           sprite is part of the screen, so a "rest" capture taken
           before the pointer moved at all differs from the hover
           capture by the sprite as well as by the wash.

        The CALLER still owns where to sample: park the pointer at one
        end of the control and measure the other, or the sprite's own
        pixels answer the question instead of the hover state. See
        changed_rows() for the band form, and dialog_test.py for the
        two-points form with the neighbouring control as its control.
        """
        import os
        self.warp_cursor(qmp, *rest_at)
        rest = os.path.abspath(os.path.join(tmp, f"{prefix}-rest.png"))
        qmp.stable_pixels(rest)
        self.warp_cursor(qmp, *hover_at)
        hot = os.path.abspath(os.path.join(tmp, f"{prefix}-on.png"))
        qmp.stable_pixels(hot)
        return rest, hot

    def open_app(self, name):
        """Open a desktop app by NAME, and RAISE if there is no such app.

        **THE NAME IS THE DESKTOP ENTRY'S, INCLUDING ITS CASE** --
        "Terminal", not "terminal". `gui open` answers a wrong name with
        `no app named "x". Known apps: ...` and returns normally, so a
        caller that ignored the reply got a desktop with no window and a
        test that failed several checks later on something unrelated.
        That cost a real debugging round; raising with the guest's own
        list of known apps turns it into one line.

        The reply is still returned on success, so existing callers that
        read it are unaffected.
        """
        self.prompt_policy("allow")
        before = self._window_snapshot()
        out = self.send(f"gui open {name}") or ""
        if "no app named" in out:
            known = [ln.strip() for ln in out.splitlines() if ln.strip()]
            raise ValueError(f"gui open {name!r} was refused by the guest: "
                             + " | ".join(known[:12]))
        # AND WAIT FOR THE WINDOW, not just the launch. `gui open` answers
        # once the process is SPAWNED; its window maps some hundreds of ms
        # later, and a tool that opened an app to sit BEHIND its subject
        # (winclient_test) had that app map on top of the subject instead
        # whenever a build ran a little slower. "The list changed" covers
        # a new window and a single-instance app raising its old one; an
        # app already open and focused changes nothing and costs the
        # bound, which is the only price.
        # An unreadable BEFORE would make any answer look like a change,
        # so the wait is skipped rather than ended at once by accident.
        deadline = time.time() + OPEN_WAIT_S
        while before is not None and time.time() < deadline:
            now = self._window_snapshot()
            if now is not None and now != before:
                break
            time.sleep(0.05)
        return out

    def plain_notepad(self):
        """Open a Notepad as an ORDINARY WINDOW -- a title on its title bar,
        a menu bar with File first, half the screen -- and return it. For a
        test that wants any window with a menu, not Notepad's own look:
        that keeps its tabs in the title bar and folds the menus away."""
        from harness import poll
        self.write_lines("/home/user/.config/notepad.conf", ["menubar=on", "tabs=toolbar"])
        title = "Untitled - Notepad"
        had = {w["client_pid"] for w in self.windows()}
        new = lambda: next((w for w in self.windows() if w["title"] == title and w["client_pid"] not in had), None)  # noqa: E731
        self.open_app("Notepad")
        if not poll(new, SPAWN_TIMEOUT_S):
            return None
        self.settle(title=title)
        self.send(f"gui resize {PLAIN_W} {PLAIN_H}")
        poll(lambda: (new() or {"content": {"w": 0}})["content"]["w"] == PLAIN_W, 5.0)
        self.settle(title=title)
        return new()

    def prompt_policy(self, mode):
        """privd's questions: "allow" or "deny" them unseen, or "ask" (show
        the Authentication Required dialog). open_app() and spawn() set
        "allow" first, since an administrator tool opened by a test would
        otherwise wait for a person; a test OF the prompt sets "ask" after
        (base/upriv.h, toywm's wm_priv.h). The reply line, e.g.
        "prompt: allow, agent registered, 2 questions"."""
        return self.send(f"gui prompt {mode}") or ""

    def _window_snapshot(self):
        try:
            w = self.json("gui windows --json")
        except ValueError:
            return None
        return (w.get("focused"),
                frozenset((x.get("client_pid"), x.get("title")) for x in w.get("windows", [])))

    def spawn(self, path, title=None, timeout=SPAWN_TIMEOUT_S):
        """Run a ring-3 binary and (optionally) wait for its window.

        `gui spawn` with no Terminal in the loop -- which is the only way
        to start a client since Milestone 41's stage 0 retired the
        kernel-space Terminal. Every tool used to `gui open Terminal` and
        type `run <name>` at it; that idiom now opens the RING-3 terminal,
        whose window does not exist yet when the keys arrive, so the keys
        went nowhere and the test failed at its first check.

        Returns the window dict once it appears, or None on timeout (with
        `title` None, returns immediately after spawning).
        """
        self.prompt_policy("allow")
        out = self.send(f"gui spawn {path}")
        if title is None:
            return None
        m = re.search(r"as pid (\d+)", out or "")
        # A window in the WM's list is not yet a window with PIXELS: the
        # client still has to draw and present its first frame, and a
        # caller that samples before it reads the desktop through the
        # window's rect and finds no widget map. `gui wait window` waits
        # for that present (`first_frame`) -- and, given the pid, fails at
        # once if the program died at start instead of waiting it out.
        win = self.wait_window(title, timeout, pid=int(m.group(1)) if m else None)
        if win is not None:
            # A sync that answered means the first frame is composited and
            # the app idle; only a client that cannot answer (not uapp)
            # gets the grace. An app's own layout line in the log is a
            # different wire -- wait on THAT (see uterm_test.py).
            if not self.settle(title=win.get("title")):
                time.sleep(FIRST_PRESENT_S)
        return win

    def capture_panic(self, seconds=4.0):
        """Text the guest printed while dying, after something fatal.

        A panicking kernel never returns a prompt, so the ordinary
        command/response cycle cannot complete and every read looks like
        a timeout. What DOES work is sending an empty line and taking
        whatever arrives before the read gives up -- which is exactly
        the panic block.

        Do NOT open a second connection to the serial socket to do this:
        the console already holds it and the new one receives nothing.
        That mistake cost three attempts before this existed.

        Returns the captured text (possibly empty, if nothing panicked).
        Pair it with tools/lib/panic_resolve.py to name the addresses -- or
        just read it, since the kernel bakes a symbol table in now.
        """
        # From the start of the LAST command, not from now: the fatal thing
        # usually happened before this was called, and with the log on its
        # own port the reader thread has already taken it off the wire.
        with self._lock:
            start = self._mark
        time.sleep(seconds)
        prev = self.timeout
        try:
            self.timeout = seconds
            reply = self.send("")
        finally:
            self.timeout = prev
        if self._log_thread is None:
            return reply
        with self._lock:
            logged = self._all_log[start:]
        return "\n".join(logged + ([reply] if reply else []))

    def damage_verify(self, on=True, skew_ms=None):
        """Turn the damage-invariant checker on/off. Pair with
        damage_bugs() after exercising whatever you changed -- see
        docs/gui-guidelines.md's damage-invariant section.

        Costs a second full render plus a full-screen diff per frame, so
        the WM loop slows by roughly an order of magnitude while it's on.
        settle() polls rather than sleeps precisely so that doesn't
        matter to a test's timing.

        `skew_ms` (0..100) takes the check's render that much later, so a
        draw that reads the clock rather than the frame's (wm_frame_ns())
        differs from itself on every animated frame, not by luck. Turning
        the check off clears it.
        """
        if skew_ms is not None:
            said = self.send(f"gui damage verify skew {int(skew_ms)}")
            if f"skew {int(skew_ms)} ms" not in said:
                raise RuntimeError(f"damage verify skew {skew_ms} refused: {said.strip()!r}")
        return self.send(f"gui damage verify {'on' if on else 'off'}")

    def move(self, x, y, settle=True):
        """Move the cursor with nothing held, for hover testing.

        click() moves the cursor too, but also presses and releases, so
        the hover state is gone by the time you can look at it. Verifying
        hover by pixel value is what docs/gui-guidelines.md asks for, and
        it needs the cursor parked with no button down.
        """
        self.send(f"gui move {x} {y}")
        if settle:
            self.settle()
        return []

    def click(self, x, y, settle=True):
        """Click, wait for it to drain, and return the log lines it
        produced -- the assertion a GUI test actually wants."""
        self.send(f"gui click {x} {y}")
        if not settle:
            return []
        self.settle()
        return self.events()

    def rclick(self, x, y, settle=True):
        """Right-click -- what opens a context menu. See ctxmenu()."""
        self.send(f"gui rclick {x} {y}")
        if settle:
            self.settle()
        return []

    def drag(self, x0, y0, x1, y1, settle=True, steps=0):
        """`steps` is how many intermediate positions the WM sees.

        It is NOT a duration: the queue is drained one position per WM
        iteration and the loop spins while input is pending, so 48 steps
        take about as long as the default 8 (~150 ms). Ask for more when
        a hit region could be stepped over; nothing here can make a
        scripted drag LAST, which is why a test about what happens during
        one has to ask the WM for a count rather than watch."""
        self.send(f"gui drag {x0} {y0} {x1} {y1}" + (f" {steps}" if steps else ""))
        if not settle:
            return []
        self.settle()   # waits out every queued position, then syncs
        return self.events()

    def input(self, steps, timeout=30.0):
        """A SEQUENCE the WM times: `gui input STEP; STEP; ...` -- `key C
        [mods]`, `keyup C`, `tap C [mods]`, `wait MS`, `move X Y`,
        `press [B]`, `release [B]`, `click X Y [B]`, `wheel N`. The gaps
        are the GUEST's: a tap sent as two `gui key`s is timed by two
        serial round trips, and under load becomes a hold. Returns once the
        last event is DELIVERED (the WM's ticket), then settles. True when
        it ran; False when the WM refused it or predates the command."""
        out = self.send("gui input " + (steps if isinstance(steps, str) else "; ".join(steps)))
        m = re.search(r'"ticket":(\d+)', out or "")
        if not m:
            return False
        r = {"ticket": int(m.group(1)), "state": "pending"}
        if '"state":"done"' in out:
            r["state"] = "done"
        deadline = time.time() + timeout
        while r.get("state") == "pending" and time.time() < deadline:
            time.sleep(WAIT_POLL_S)
            r = self.json(f"gui waited {r['ticket']}")
        self.settle()
        return r.get("state") == "done"

    def type_ahead(self, name):
        """`name` typed into a focused list as ONE sequence. A key at a time
        is a settle apart, and a list forgets what was typed after a second
        (ui/uui_seek.h): under load "zt.zip" ended as "p" and opened Pictures."""
        return self.input([f"tap {hex(ord(ch))}" for ch in name])

    def tap(self, k, mods="", hold_ms=0):
        """Press and release `k` (with `mods` held) in ONE WM-timed sequence,
        `hold_ms` of guest time apart."""
        m = f" {mods}" if mods else ""
        if not hold_ms:
            return self.input(f"tap {k}{m}")
        return self.input(f"key {k}{m}; wait {hold_ms}; keyup {k}{m}")

    def key(self, k, settle=True, mods=""):
        # `mods` is wm_debug_drive.c's key_parse() word list -- "ctrl", "shift ctrl".
        # It sets the KEY_MOD_* bits the WM delivers ALONGSIDE the key
        # and does not re-encode it, which is what a real keyboard does.
        # `gui key` takes ONE character or a number; the WM refuses a name
        # ("esc", "ret", "f4") in silence, and the test went on unpressed.
        k = str(k)
        # A WHITESPACE OR CONTROL CHARACTER IS LOST ON THE LINE: "\n" ends the
        # command and " " is trimmed, so `gui key` arrives with no key and the
        # WM presses nothing, in silence (logview_test's Enter, 2026-12-18).
        # Its code goes through intact.
        if len(k) == 1 and (ord(k) <= 0x20 or ord(k) == 0x7F):
            raise ValueError(f"gui key cannot carry {k!r} as a character -- pass its code "
                             f"({hex(ord(k))}; Enter is 0x0a, Space 0x20, Esc 0x1b)")
        if len(k) > 1:
            try:
                int(k, 0)
            except ValueError:
                raise ValueError(f"gui key takes a character or a code, not {k!r} "
                                 "(Esc is 0x1b, Enter 0x0a; F-keys are keyboard.h's KEY_F*)") from None
        self.send(f"gui key {k} {mods}".rstrip())
        if not settle:
            return []
        self.settle()
        return self.events()

    def wheel(self, notches, settle=True):
        """Positive scrolls up (reveals older content), matching
        mouse.h's mouse_get_wheel_delta()."""
        self.send(f"gui wheel {notches}")
        if not settle:
            return []
        self.settle()
        return self.events()

    def menu_row(self, label):
        """Centre point of the Start menu row with this label, straight
        from the WM's own geometry -- the thing gui_flow.py's hardcoded
        MENU_TOP_Y/ITEM_H were an approximation of.

        The menu has TWO COLUMNS now, so the row carries its own centre
        x; a caller that takes the menu's own centre lands on the
        category sidebar for half the rows.

        Only the rows the menu currently DRAWS are here -- the folders,
        the system actions, the open folder's apps. For an app in some
        other folder use menu_app_row(), which opens its folder first.
        """
        m = self.menu()
        for row in m["rows"]:
            if row["label"] == label:
                return (row.get("cx", m["x"] + m["w"] // 2), row["cy"])
        raise KeyError(f"no Start menu row named {label!r}")

    def menu_apps(self):
        """Every app the Start menu can show, as {label: folder label}.

        Independent of which folder is open -- `gui menu --json` reports
        this beside the drawn rows exactly so a test can ask "where does
        this app live" without clicking around to find out.
        """
        return {a["label"]: a["cat"] for a in self.menu().get("apps", [])}

    def menu_select_folder(self, label, settle=True):
        """Clicks the category sidebar row with this label."""
        x, y = self.menu_row(label)
        self.click(x, y)
        if settle:
            self.settle()

    def menu_app_row(self, label, settle=True):
        """Centre point of an app's row, OPENING ITS FOLDER first if the
        app is not currently shown.

        Written because the obvious menu_row(app) silently stopped
        finding most apps the day the menu grew folders: a row that is
        not drawn has no geometry, and a KeyError at that point reads as
        "the app is gone" rather than "it is one click away".
        """
        try:
            return self.menu_row(label)
        except KeyError:
            pass
        folder = self.menu_apps().get(label)
        if folder is None:
            raise KeyError(f"no Start menu app named {label!r}")
        self.menu_select_folder(folder, settle=settle)
        return self.menu_row(label)

    def close(self):
        self._closing = True
        self._s.close()
        # AT ONCE, not at the reader's next recv timeout: QEMU serves one
        # client per socket, so a reader left attached for that half
        # second keeps the NEXT console's reader queued -- and the lines
        # logged meanwhile go to the dead one.
        log_s = getattr(self, "_log_s", None)
        if log_s is not None:
            try:
                log_s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            log_s.close()

    def __del__(self):
        # Ends the log thread too; see the weakref note in __init__.
        try:
            self.close()
        except Exception:
            pass

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()



def _read_log(wself, path, first=None):
    """COM1's lines, into the console's log_lines and _all_log, for the
    life of the console -- re-attaching when the guest reboots and the
    socket dies. Holds the console only through `wself`, and only while
    appending, so dropping the console ends this thread."""
    def alive():
        c = wself()
        return c is not None and not c._closing
    while alive():
        if first is not None:   # the constructor's own connection
            s, first = first, None
        else:
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.settimeout(0.5)
                s.connect(path)
            except OSError:
                time.sleep(0.5)
                continue
        c = wself()
        if c is None:
            s.close()
            return
        c._log_s = s   # so close() can end this connection at once
        closing = c._closing
        del c
        if closing:
            s.close()
            return
        part = ""
        dec = codecs.getincrementaldecoder("utf-8")(errors="replace")
        while alive():
            try:
                data = s.recv(65536)
            except socket.timeout:
                continue
            except OSError:
                break
            if not data:
                break
            part += dec.decode(data).replace("\r", "")
            *lines, part = part.split("\n")
            lines = [l for l in lines if l.strip()]
            c = wself()
            if lines and c is not None:
                with c._lock:
                    # A catch-up MARK (log_caught_up()) is noted and
                    # dropped: no test should ever match on one.
                    for l in lines:
                        if LOG_MARK in l:
                            c._marks_seen.add(l.split(LOG_MARK, 1)[1].strip())
                    lines = [l for l in lines if LOG_MARK not in l]
                    c.log_lines.extend(lines)
                    c._all_log.extend(lines)
            del c
        try:
            s.close()
        except OSError:
            pass
        time.sleep(0.5)

def changed_rows(rest_png, hover_png, box, threshold=1.0):
    """Which pixel ROWS inside `box` differ between two frames.

    For a control whose rows have no reported geometry -- a dropdown's
    popup, a listbox -- where "the row under the pointer lit up" has to
    be measured rather than assumed. `box` is a PIL crop box in SCREEN
    coordinates, (x0, y0, x1, y1); rows are compared as the mean
    brightness across it, so a row's text contributes to both frames
    equally and only a background wash moves the number.

    Returns {"rows": [y, ...], "band": (first, last) or None,
             "rest": {y: mean}, "hover": {y: mean}}.

    THE CONTROL IS THE BAND, not the change. "Something got darker"
    passes on a repaint, a scroll, or a whole list highlighting at once;
    what a working hover looks like is ONE band, containing the pointer,
    no taller than a row. Assert that, not merely that `rows` is
    non-empty.
    """
    from PIL import Image
    x0, y0, x1, y1 = box
    a = Image.open(rest_png).convert("RGB")
    b = Image.open(hover_png).convert("RGB")

    def means(im):
        out = {}
        for y in range(y0, min(y1, im.height)):
            px = list(im.crop((x0, y, x1, y + 1)).getdata())
            out[y] = sum(sum(p) for p in px) / (3.0 * len(px))
        return out

    rest, hover = means(a), means(b)
    rows = [y for y in rest if abs(hover[y] - rest[y]) > threshold]
    return {"rows": sorted(rows),
            "band": (min(rows), max(rows)) if rows else None,
            "rest": rest, "hover": hover}


# **AND PUT IT BACK.** This used to set the setting and walk away, which
# costs nothing on a VM whose image is thrown away -- and permanently
# enables it on the BARE-METAL machine, where `gui_regress.py --host`
# runs these same tools. Found 2026-09-19: the laptop had been logging
# every widget of every frame for an unknown number of boots, which
# turned one boot's persistent log into 183 KiB of layout lines (11x its
# neighbours) and left a mangled line in it that read as a subsystem
# named "f". CLAUDE.md's own rule: a test that applies a setting changes
# the machine for every later tool.
#
# Restored only if this process is what turned it ON -- a machine that
# already had it set was told to, and is not ours to change back.
# THE RACE AMPLIFIER (userland/libs/base/urace.h), set for the run when
# gui_regress.py --race-delay asks: every worker's result is held back
# this many ms, so a test racing one fails every time. Before any app
# starts -- each reads it once.
RACE_DELAY_ENV = "SAUNAOS_RACE_DELAY_MS"


# Every console this process still holds, weakly.
_live = weakref.WeakSet()


def _drop_consoles():
    for c in list(_live):
        c.close()


def _at_exit(restore):
    """`restore` run at exit, on a console of its own. THE RUN'S CONSOLES ARE
    CLOSED FIRST: a test ended by an exception still holds its own in the
    traceback, QEMU serves one client per socket, and each restore then
    waited out a minute and restored nothing."""
    atexit.register(restore)
    atexit.unregister(_drop_consoles)
    atexit.register(_drop_consoles)   # the last registered is the first run


def _race_delay(sock):
    ms = os.environ.get(RACE_DELAY_ENV)
    if not ms or not ms.isdigit() or int(ms) <= 0:
        return
    with DebugConsole(sock) as c:
        c.send(f"sh config set desktop.test_race_delay {int(ms)}")
    def _restore():
        try:
            with DebugConsole(sock) as c:
                c.send("sh config unset desktop.test_race_delay")
        except Exception:
            pass
    _at_exit(_restore)


def _enable_layout_log(sock):
    with DebugConsole(sock) as c:
        was_on = "on" in c.send("sh config get desktop.layout_log")
        c.send("sh config set desktop.layout_log on")
    if was_on:
        return
    def _restore():
        try:
            with DebugConsole(sock) as c:
                c.send("sh config set desktop.layout_log off")
        except Exception:
            pass
    _at_exit(_restore)


def _config_value(reply):
    """The value `sh config get NAME` printed: its last word."""
    lines = [l.strip() for l in (reply or "").splitlines() if l.strip()]
    return lines[-1].split()[-1] if lines else ""


def wait_scale(c, pct, timeout=60.0):
    """True once the compositor draws at `pct` -- display.scale reaches it
    through fontd, which re-renders every font first (seconds, under the
    parallel suite), so a `config set` returning says nothing yet."""
    from harness import poll
    return bool(poll(lambda: c.state().get("scale") == int(pct), timeout))


def _hold_setting(c, name, value):
    """Set `name` to `value` for this run; a function that puts it back
    (`config unset`, the declared default), or None when it was already
    `value` by the machine's own choice.

    A MARKER IN /var/tmp SAYS THE VALUE IS A TOOL'S, NOT THE OWNER'S. An
    atexit restore never runs for a run that is killed (a timeout, Ctrl-C
    twice, the host dropping the link), and the next run then found the
    value already set, took it for the owner's and left it -- for good:
    the ASUS sat with its caret not blinking anywhere (2026-11-17). With
    the marker, whichever run next finishes puts it back."""
    marker = f"/var/tmp/gui_debug.{name}"
    m = re.search(r"<<<FILE (-?\d+)", c.send(f"readfile {marker}") or "")
    ours = bool(m and int(m.group(1)) >= 0)
    if _config_value(c.send(f"sh config get {name}")) == value and not ours:
        return None
    if not ours:
        c.write_lines(marker, [f"{name} held by tools/lib/gui_debug.py"])
    c.send(f"sh config set {name} {value}")
    sock = getattr(c, "sock_path", None)
    def _restore():
        try:
            with DebugConsole(sock) as r:
                # A console still held by a tool that died mid-send answers
                # nothing: one wait, not two -- the marker stays, so the
                # next run puts the value back instead.
                if r.send(f"sh config unset {name}"):
                    r.send(f"sh rm {marker}")
        except Exception:
            pass
    return _restore


def _allow_prompts(sock):
    """privd's questions answered Allow for this run (`gui prompt allow`).

    Disks, the Installer, Software, Boot Manager and others start by
    asking privd to run them elevated, and the desktop asks the person --
    a test opening one would wait for a click nobody makes. The debug
    console already has the run of the machine, so answering for it gives
    nothing away; toywm keeps the answer in memory only, never as a setting.
    tools/tests/gui/privd_prompt_test.py sets "ask" to test the prompt."""
    with DebugConsole(sock) as c:
        c.send("gui prompt allow")


def _steady_caret(sock):
    """`desktop.caret_blink` OFF for this run, restored at exit.

    A blinking caret changes a focused field's pixels twice a second, so
    two captures of an unchanged document differ by whichever phase each
    landed in -- clipboard_test's "a paste with nothing on the clipboard
    leaves the document alone" failed exactly that way. Every tool that
    compares frames wants it still; tools/tests/gui/caret_blink_test.py turns it
    back on to test the blink itself."""
    with DebugConsole(sock) as c:
        restore = _hold_setting(c, "desktop.caret_blink", "off")
    if restore:
        _at_exit(restore)


def separate_tray_icons(dbg):
    """`desktop.tray.quick` OFF for this run, restored at exit: network,
    volume, brightness, the layout code and the on-screen keyboard as
    their OWN tray items, each opening its own flyout on a click.

    Quick Settings (userland/apps/system/deskshell/tray.c) groups them behind one button
    by default, and a click there opens Quick Settings, not the flyout a
    tool about that flyout means to test; tools/tests/gui/quick_test.py covers the
    grouped path. Waits until the group is gone from the strip."""
    restore = _hold_setting(dbg, "desktop.tray.quick", "off")
    for _ in range(25):
        q = dbg.json("gui quick --json")
        if not q.get("button") or not q["button"][2]:
            break
        dbg.settle()
    # On bare metal there is no socket: DebugConsole() itself becomes the
    # remote console (SAUNAOS_REMOTE_HOST), so the restore runs there too.
    if restore and (getattr(dbg, "sock_path", None) is not None or os.environ.get("SAUNAOS_REMOTE_HOST")):
        _at_exit(restore)


def wait_for_shell(dbg, timeout=10.0):
    """Wait until the desktop SHELL's taskbar and icons are on screen; True
    when they are, or when there are none to wait for (the sign-in screen).

    They are another process's (deskshell), which starts after the compositor
    answers: on a busy host a tool got in between, and found no clock to click
    or an icon column still being drawn."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        s = dbg.json("gui shell")
        if not isinstance(s, dict) or "bar" not in s or "desk" not in s:
            return True   # a build from before the shell had them
        if s["bar"].get("tray_rects") and s["desk"].get("shown"):
            return True
        if (dbg.json("gui login") or {}).get("greeter"):
            return True
        time.sleep(0.1)
    return False


def wait_for_desktop(sock, timeout=8.0):
    """Block until the ring-3 desktop is answering on the serial console,
    or `timeout` elapses. Returns True if it came up.

    The readiness signal is `gui state` returning a real screen -- the
    WM only answers that once it holds the compositor role -- and then the
    shell's surfaces (wait_for_shell()). This replaces
    the fixed `time.sleep(2..3)` every GUI tool used after typing "gui":
    init starts the desktop at boot (the graphical target), so it is
    almost always already up by the time a tool connects, and a poll
    returns in one round trip instead of waiting out a worst-case guess.

    Opens a short-lived DebugConsole per poll and closes it before
    returning, so it never overlaps the caller's own console (two on one
    serial socket steal each other's replies -- see capture_panic()).
    """
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            with DebugConsole(sock, timeout=1.5) as dbg:
                st = dbg.state()
                if isinstance(st, dict) and st.get("screen"):
                    wait_for_shell(dbg)
                    return True
        except Exception:
            pass
        time.sleep(0.15)
    return False


def pin_wallpaper(dbg, name="aurora", timeout=20.0):
    """Show the picture `name` on the desktop and wait until it is drawn.

    For a tool whose pixel probes were calibrated on one wallpaper's
    colours: a dimming, a shadow or a translucent bar over a near-black
    spot changes nothing measurable, and the default picture (lakeside, a
    night scene) is near-black where such probes sample. Waits on the
    desktop's own `desktop: wallpaper <name> ...` line, so a slow decode
    under a parallel run cannot outrun it. True when the line came."""
    now = dbg.send("sh config get desktop.wallpaper") + dbg.send("sh config get desktop.wallpaper.type")
    if re.search(rf"^{re.escape(name)}\s*$", now, re.M) and re.search(r"^picture\s*$", now, re.M):
        return True   # already showing: the desktop has nothing to log
    dbg.logs("desktop: wallpaper", clear=True)
    dbg.send("sh config set desktop.wallpaper.type picture")
    dbg.send(f"sh config set desktop.wallpaper {name}")
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if any(f"desktop: wallpaper {name} " in l for l in dbg.logs("desktop: wallpaper", clear=False)):
            dbg.settle()
            return True
    return False


def enter_gui(qmp, sock=".vm.serial", timeout=8.0):
    """Enter GUI mode and wait for the desktop to actually be up.

    ASKS FIRST, AND TYPES NOTHING WHEN THE DESKTOP IS ALREADY UP -- which
    it almost always is, since init starts it under the graphical target.
    The keystrokes are not free when they are unnecessary: with no window
    focused they are QUEUED, and the WM delivers them to the first client
    window that opens. The File Manager caught this by being the first
    app here to act on a bare Enter -- it received the "i" and the Enter
    from someone else typing "gui" seconds earlier, treated the Enter as
    "activate the .. row", and opened one directory above where it had
    been told to start. Every other tool was unaffected only because its
    app ignores a stray key.

    Only when the desktop is NOT up does this type "gui" + Enter at the
    shell, then poll readiness via wait_for_desktop() rather than
    sleeping a fixed 2-3s. `sock` must be the SAME serial socket the
    caller's DebugConsole will use (pass args.sock). Returns
    wait_for_desktop()'s result; a caller's own settle()/first assertion
    catches a real failure, so this does not raise on timeout.
    """
    # **TURN THE LAYOUT LOG ON, for every tool at once.** Toykit apps
    # report their widget geometry so a test can drive them by asking
    # rather than by guessing pixels -- and that report is OFF by
    # default (`desktop.layout_log`), because it is written every frame
    # and made `dmesg` unreadable on any machine with a window open.
    #
    # Here rather than in each tool because an app reads the setting
    # ONCE when it starts, so it has to be on before anything is
    # launched -- which is exactly what this function is for. Doing it
    # per tool would mean every new tool rediscovering why its layout
    # poll times out.
    if os.environ.get("SAUNAOS_REMOTE_HOST"):
        # ON HARDWARE THERE IS NOTHING TO TYPE AT. `gui` is a command at
        # the kernel's serial console, and the laptop has no serial
        # console in use -- which is the whole reason `guictl` exists.
        # The desktop is init's under the graphical target, so this asks
        # and reports rather than trying to start one.
        ready = wait_for_desktop(sock, timeout)
        if not ready:
            print("remote: no desktop is answering on "
                  f"{os.environ['SAUNAOS_REMOTE_HOST']} -- is it at a shell prompt, "
                  "or mid-boot?", file=sys.stderr)
    else:
        ready = wait_for_desktop(sock, timeout=1.0)
        if not ready:
            qmp.send_text("gui")
            qmp.send_key("ret")
            ready = wait_for_desktop(sock, timeout)
    try:
        _enable_layout_log(sock)
        _steady_caret(sock)
        _race_delay(sock)
        _allow_prompts(sock)
    except Exception:
        # A tool that cannot reach the console has bigger problems than
        # the layout log, and its own first assertion will say so more
        # usefully than an exception from here would.
        pass
    return ready


if __name__ == "__main__":
    import argparse

    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("socket", help="QEMU serial unix socket (see vm.py's .vm.serial)")
    ap.add_argument("commands", nargs="+", help="debug-console commands, e.g. 'gui windows'")
    args = ap.parse_args()

    with DebugConsole(args.socket) as dbg:
        for c in args.commands:
            if len(args.commands) > 1:
                print(f"--- {c} ---")
            print(dbg.send(c))
