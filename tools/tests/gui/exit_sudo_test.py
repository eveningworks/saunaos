#!/usr/bin/env python3
"""tools/tests/gui/exit_sudo_test.py -- consent with no desktop to ask, and an account's first password.

    python3 tools/lib/vm.py start
    python3 tools/tests/gui/exit_sudo_test.py

WHAT IT CHECKS (docs/design/users-design.md, D2a; `user` has no password)
--------------
  * A FIRST password asked for by a program of the desktop opens the
    Authentication Required prompt: Cancel leaves the account without
    one, Allow sets it.
  * After Exit to shell, chosen on the Leave page, `sudo` typed at the
    console asks y/N and a y runs the command as root.
  * `desktop`, typed there, brings the desktop back as the signed-in
    account; from a process without the seat it is refused.
  * After that, with the desktop only STOPPED -- nobody chose
    to leave -- the same y is refused: a program that killed the desktop
    could type it too.

What a broken version would still pass: a privd that took every y passes
the first half, so the second must refuse; one that took none passes the
second, so the first must make a file root owns; keys that never reached
the console pass "refused", so sudo must have been seen running.

POSITIVE CONTROL: make privd's UPRIV_T_LEAVING branch keep g_desktop --
"a y at the console" goes red. Set g_desktop to 0 in gone() when the agent
goes -- "...is refused" goes red. Make handle_passwd() skip the first
password's question -- "a program setting the first password" goes red.
"""

RUNNER = {
    "covers": "sudo's y/N after Exit to shell and not after a killed desktop; `desktop` back; the prompt for a first password",
}

import argparse
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from shell_flow import ShellFlow                # noqa: E402
import port_guard                               # noqa: E402
from harness import Results, poll               # noqa: E402

SCRIPT, OUT = "/tmp/exit_sudo_pw.sh", "/tmp/exit_sudo_pw.out"
YES, NO = "/exitsudo-yes", "/exitsudo-no"

_res = Results()
check = _res.check


def procs(dbg, name):
    ps = dbg.send("sh ps") or ""
    return [ln for ln in ps.splitlines() if ln.split() and ln.split()[-1] == name]


def listing(dbg, path):
    out = dbg.send(f"sh ls -l {path}") or ""
    return out if "root" in out else ""


def status(dbg):
    out = dbg.send("sh passwd -S user") or ""
    return "P" if "user P" in out else "NP" if "user NP" in out else out


def dialog(dbg):
    try:
        return dbg.dialog() or {}
    except ValueError:
        return {}


def first_password(dbg, button):
    """A desktop program sets the first password; `button` answers. Its last words."""
    dbg.send(f"as user rm -f {OUT}")
    dbg.send(f"gui spawn /bin/dash {SCRIPT}")
    info = poll(lambda: (lambda d: d if "set a password for user" in d.get("message", "") else None)(dialog(dbg)),
                20, 0.2) or {}
    check(f"a program setting the first password opens the prompt ({button})", bool(info), str(info)[:200])
    check("...and nothing is set while it waits", status(dbg) == "NP", status(dbg))
    b = next((b for b in info.get("buttons", []) if b.get("label") == button), None)
    if b:
        dbg.click(b["x"] + b["w"] // 2, b["y"] + b["h"] // 2)
    return poll(lambda: (lambda t: t if "passwd: " in t else None)(dbg.send(f"sh cat {OUT}") or ""), 20, 0.3) or ""


def sudo_at_console(dbg, flow, path):
    """`sudo touch PATH` and y, typed at the console. Whether sudo ran."""
    flow.type_command(f"sudo touch {path}")
    flow.session.send_key("ret")
    ran = poll(lambda: procs(dbg, "sudo"), 20, 0.2)
    # It reads its line cooked, so a y typed before its question is kept.
    flow.type_command("y")
    flow.session.send_key("ret")
    poll(lambda: not procs(dbg, "sudo"), 20, 0.2)
    return bool(ran)


def desktop_back(dbg):
    dbg.send("sh service start toywm")
    up = poll(lambda: procs(dbg, "deskshell"), 60, 0.5)
    if up:
        dbg.settle()
    return bool(up)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--tmp", default=None)
    args = ap.parse_args()
    port_guard.resolve_instance(args, "exit_sudo_test")
    flow = ShellFlow(qmp_port=args.qmp_port)   # its session is the one QMP takes
    if not args.in_gui:
        enter_gui(flow.session, args.sock)
    dbg = DebugConsole(args.sock)
    dbg.settle()
    layout = (dbg.send("sh config get system.keyboard.layout") or "").strip()
    dbg.send("sh keyboard us")   # shell_flow names keys by their US label
    dbg.send(f"sh rm -f {YES} {NO}")
    if status(dbg) != "NP":
        check("the account starts without a password", False, status(dbg))
        return _res.finish("exit_sudo_test")
    try:
        # --- a first password -----------------------------------------------
        dbg.prompt_policy("ask")
        dbg.write_lines(SCRIPT, [f"printf 'pw-exit1\\npw-exit1\\n' | passwd > {OUT} 2>&1"])
        said = first_password(dbg, "Cancel")
        check("Cancel: passwd says it was not allowed, and there is no password",
              "not allowed" in said and status(dbg) == "NP", f"{said.strip()[-80:]} / {status(dbg)}")
        said = first_password(dbg, "Allow")
        check("Allow: the password is set", "password changed" in said and status(dbg) == "P",
              f"{said.strip()[-80:]} / {status(dbg)}")
        dbg.send("sh passwd -d user")
        dbg.send("sh config set --machine login.autologin user")
        check("...and removed again", status(dbg) == "NP", status(dbg))

        # --- Exit to shell, chosen --------------------------------------------
        dbg.send("gui leave show exit")
        j = dbg.json("gui leave --json") or {}
        ex = next((c for c in j.get("controls", []) if c.get("name") == "exit"), None)
        check("the Leave page offers Exit to shell", ex is not None, str(j)[:160])
        if not ex:
            return _res.finish("exit_sudo_test")
        dbg.click(ex["x"] + ex["w"] // 2, ex["y"] + ex["h"] // 2, settle=False)
        gone = poll(lambda: not procs(dbg, "toywm"), 60, 0.5)
        check("Exit to shell ends the desktop", bool(gone))
        ran = sudo_at_console(dbg, flow, YES)
        made = poll(lambda: listing(dbg, YES), 10, 0.3) or ""
        check("after Exit to shell a y at the console runs sudo's command as root", ran and bool(made),
              f"sudo ran: {ran}; {made.strip()[-90:]}")

        # --- `desktop`, typed there -----------------------------------------------
        out = dbg.send("sh runuser -u user desktop") or ""
        check("`desktop` is refused away from the seat",
              "at the computer itself" in out and not procs(dbg, "toywm"), out.strip()[-90:])
        flow.type_command("desktop")
        flow.session.send_key("ret")
        up = poll(lambda: [ln for ln in (dbg.send("sh ps --user") or "").splitlines()
                           if ln.split() and "toywm" in ln and "user" in ln], 60, 0.5)
        check("`desktop` typed at the console brings the desktop back, as the account", bool(up), str(up)[:120])
        dbg.settle()
        out = dbg.send("sh desktop") or ""
        check("...and says so when it is running already", "running already" in out, out.strip()[-90:])

        # --- the desktop only gone ----------------------------------------------
        dbg.send("sh service stop toywm")
        gone = poll(lambda: not procs(dbg, "toywm"), 60, 0.5)
        check("service stop ends it, with nobody having chosen to leave", bool(gone))
        ran = sudo_at_console(dbg, flow, NO)
        time.sleep(1)  # sleep-ok: nothing marks a file that must NOT appear; sudo has already exited
        out = dbg.send(f"sh ls -l {NO}") or ""
        check("...and there the same y is refused", ran and "root" not in out,
              f"sudo ran: {ran}; {out.strip()[-90:]}")
    finally:
        dbg.send(f"sh rm -f {YES} {NO} {SCRIPT} {OUT}")
        dbg.send("sh passwd -d user")
        dbg.send("sh config set --machine login.autologin user")
        if layout:
            dbg.send(f"sh keyboard {layout}")
        back = bool(procs(dbg, "deskshell")) or desktop_back(dbg)
    check("the desktop is back", back)
    return _res.finish("exit_sudo_test")


if __name__ == "__main__":
    sys.exit(main())
