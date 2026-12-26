# runuser

**a `/bin` program.**

**Category:** System information

## Synopsis

    runuser -u USER COMMAND [ARG]...
    runuser --desktop [-u USER] COMMAND [ARG]...

## Options

- `-u USER`, `--user USER` -- the account to run COMMAND as; with
  `--desktop`, only when the signed-in desktop is USER's.
- `-d`, `--desktop` -- have the signed-in desktop start COMMAND, as its
  own launch, and print its pid.
- `-h`, `--help` -- the usage.

The first operand ends the options: `runuser -u user ls -l` gives `-l`
to `ls`.

## Description

Runs COMMAND as USER, as util-linux's `runuser` does: the account's
uid and primary group from `/etc/passwd`, every group `/etc/group` names
it in, and `HOME`, `USER`, `LOGNAME` and `SHELL` from its passwd line in
place of the caller's. The command keeps the caller's folder and
terminal, and runuser exits with its status.

**Root only, and it asks for nothing** -- the opposite direction from
`sudo` (`sudo.md`), which an account uses to run one command as root
after the person at the machine allows it. Another account gets
`runuser: may only be used by root`. The child has no seat mark
(`abi/cred_abi.h`'s `CRED_SEAT`): it owns files as USER, but the seat's
rights -- power, removable drives -- stay the desktop's.

An unknown USER is refused (`runuser: user X does not exist`), never run
as root. A COMMAND that is not found exits 127; it is looked up on the
caller's `PATH`, and root's has no `/bin/wm`, so an app is named by
its path.

The GUI tests make their fixtures with it, through the debug console's
`as` (`docs/guides/testing.md`), so a file an app changes belongs to the
account the app runs as.

    # runuser -u user touch /tmp/notes.txt
    # runuser -u user sh -c 'id; echo $HOME'

## In the person's desktop: `--desktop`

`runuser -u` gives COMMAND the account and nothing of the person's
SESSION: no login session (sign out does not end it), no seat, root's
environment and terminal -- as Linux's `runuser` leaves a program
outside the user's logind session and without `WAYLAND_DISPLAY`.

`--desktop` has the signed-in DESKTOP start it instead, as
`systemd-run --user --machine=user@` has the person's own service
manager start a program, and as a task Windows runs "only when the user
is logged on" starts in their session. COMMAND becomes the desktop's
child, exactly as a Start-menu launch does: the desktop's account, its
login session and seat, its environment, and the home folder as the
folder it starts in. runuser prints the pid and returns at once; the
program's output goes where the desktop's children's goes, not to this
terminal, and its exit status is not waited for.

It asks through the desktop's diagnostic channel (`guictl.md`'s
`spawn`), which takes one line of up to 1023 bytes (`DIAG_CMD_LEN` in
`abi/diag_abi.h`): a longer COMMAND with its arguments is refused, never cut. COMMAND's path
may hold no blank, quote or backslash (the desktop's `spawn` takes it as
one bare word), and a relative one is made absolute from runuser's
folder before it is sent. Refusals exit 1: `no desktop is running`, `no
one is signed in to the desktop` (the login screen is up), `the desktop
is user's, not aino's` (with `-u`), `the desktop is busy with another
diagnostic -- try again`, `the desktop is not taking commands yet -- try
again` (it has not answered its first command since it started).

    # runuser --desktop /bin/wm/apps/retrolauncher
    412
    # runuser --desktop -u user /bin/wm/apps/notepad /home/user/todo.txt

`tools/dev/remote.py launch` runs it from a telnet session, waits for
the window and can take a screenshot (`docs/tools/dev.md`).
