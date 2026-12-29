# telnetd

**a `/bin` program.**

**Category:** Networking

## Synopsis

    telnetd  (run by inetd: inetd -p 23 /bin/telnetd)

## Description

`/bin/telnetd` — a sign-in and a shell on a pty, for whoever connects.

It runs as root and starts `/bin/login -f` with the first person's
account on the pty (`login.md`): while that account has no password the
connection is its shell at once; once it has one, the client is asked
`login:` and `Password:`, and the shell runs as the account. Root's work
then goes through `sudo`, which asks for the password too.

It never accepts anything itself. `inetd` does the listening and hands
each connection its own process with the socket already on fd 0 and
fd 1, so this program starts with a client attached and exits when that
client goes away:

    inetd -p 23 /bin/telnetd

**Why it exists.** Half the open bugs in this project are bare-metal
only — a wireless mouse that will not bind, a power button that needs
two presses, a garbled USB product string — and until this the only way
in was a serial cable and somebody sitting at the machine. This is the
network version of that seat, and it is the reason to have it: the
laptop can be driven from wherever the rest of the work is happening.

**The pty is the point, not a detail.** Handing the socket straight to
`/bin/tosh` would have been twenty lines, and the shell would have had
no controlling terminal: no `Ctrl-C`, no job control, no window size.
`telnetd` allocates a pty and puts the shell on it — the same
arrangement the GUI Terminal uses — so the shell cannot tell a network
session from a local one. `Ctrl-C` interrupts a job, `Ctrl-Z` suspends
it, `jobs`/`fg`/`bg` work, and `less` and `edit` size themselves to
your actual window.

**Ending a session.** `exit` (or Ctrl-D at an empty prompt) ends the
shell, and the session ends with it: `telnetd` hangs up anything the
shell left running and closes the connection, so the client sees it
close. From the client's side, `telnet`'s own escape (Ctrl+], then
`quit`) works as with any server; on a Nordic layout ^] is usually
Ctrl+¨ or Ctrl+5, or pick another with `telnet -e`.

## The protocol, and what is negotiated

`telnetd` offers **ECHO** and **SGA** (suppress go-ahead) and asks for
**NAWS** (window size). ECHO and SGA together are what put a client in
character-at-a-time mode, which is the mode the shell wants: `tosh`
does its own line editing, so a client editing the line locally would
hide every tab completion and every history recall until Enter.

Every other option is **refused** rather than ignored — RFC 854 requires
an answer, and a client that gets none waits forever.

Byte-level translations, all required and all invisible:

- A literal `0xFF` in the shell's output is doubled, or the client
  would read it as the start of a command.
- The NVT's CR LF line end is the pty's: its `ONLCR` (on by default)
  sends a program's `\n` as `\r\n`, which is how Linux's telnetd and
  sshd leave it too. A program that turns `OPOST` off sends bare line
  feeds, and means to.
- Coming the other way, Enter arrives as CR LF or CR NUL and only one
  byte of the pair may reach the shell.

## What it is not

**There is no encryption**, and with no password set no authentication
either: a connection is the person's shell. With a password, it crosses
the network in the clear, as telnet's always has. That is the standing
arrangement for lab gear, which is why console servers and network
switches still speak exactly this protocol, and it is why the service
ships **disabled**:

    service enable telnetd      # and it starts on every boot
    service disable telnetd

Do not enable it on a network you do not own. If you need the machine
reachable across one you do not control, the answer is a tunnel around
it, not a change here — TLS is a different project.

**One shell per connection, and `inetd` caps how many.** `-c` defaults
to four; the ceiling is six, because the socket and connection tables
are eight wide and a listener costs one of each.

**A client that vanishes is noticed.** A pulled cable or a sleeping
laptop closes nothing, so `telnetd` has TCP ask after a minute of
silence (keepalive) and ends the session when a further minute goes by
with no answer. An idle session whose client is still there stays.

**A hangup kills the session's whole process group.** A client that
disappears mid-job leaves nothing running: `telnetd` sends `SIGHUP` and
then `SIGKILL` to the group, which is what a real telnetd does and what
stops an abandoned job holding the machine.

## See also

`inetd`, `tosh`, `tftpd` — the pair to this one, for moving files.
`docs/conventions/INDEX.md` on terminals and process groups.
