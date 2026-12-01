# Decisions: Kernel: networking

The network stack, TCP, name resolution, TLS and the network daemon.

Part of **[docs/decisions.md](../decisions.md)**, which indexes every
decision in this project and is GENERATED from these files -- run
`tools/gen/gen_decisions_index.py` after adding an entry here, or
`tools/checks/check_docs.py` will fail.

Write the reasoning HERE, in full: an entry that cannot be understood
without opening something else is not finished.

---

## The network stack is in the kernel, and a socket is a ping socket

**Where it runs.** ARP/IPv4/ICMP are ring-0 code reached through the
`SYS_SOCKET` fds that had been scaffolding since long before any driver
existed. That is Linux's and NT's shape. The alternative considered was
a supervised ring-3 `netd` with the kernel owning only a packet
interface -- a shared-memory rx/tx ring, which is exactly what
`sound_device` already does -- and it fits the direction this project
has been moving (the compositor is a process; the kernel contains no
applications). It was declined for one concrete reason and one general
one. Concretely, **sockets would become IPC to a service, and this OS
has no IPC that can carry them**: there are no unix sockets, `PIPE_MAX`
is 8 kernel-wide and a pipe carries no credentials, which is the same
wall `SYS_NOTIFY_READY` hit. Generally, it would strand the fd namespace
that already works -- `SYS_CLOSE` and process-exit cleanup have handled
socket fds for free since the scaffolding landed, because neither ever
looked at file-specific state.

**RE-ARGUED 2026-10-07 in `docs/design/netstack-design.md`**: the channel, the
shared memory and the wakeword this paragraph found missing exist now,
and what is left of the objection is what a socket's fd becomes.

The honest cost is that protocol parsing of hostile input runs in ring
0. That is the same call this kernel already made for TrueType fonts,
and it is bounded the same way: every read is length-checked against the
frame, and what the receive path allocates is capped (reassembly's slots
and each socket's byte budget -- see the fragmentation entry below).

**Why a ping socket and not a raw socket.** `AF_INET` + `SOCK_DGRAM` +
`IPPROTO_ICMP` is the whole supported set, and the kernel builds the
ICMP header: an application sends a payload and receives a payload. This
is Linux's ping socket (its `IPPROTO_ICMP` datagram socket), not
`SOCK_RAW`. The reason is not tidiness. A raw socket lets any process
emit any ICMP type it likes -- forged unreachables, redirects -- and
Linux gates that behind `CAP_NET_RAW`. **SaunaOS has no privilege model
at all**, so the only gate available is not offering the primitive; a
raw socket can arrive with the uid that would police it. The identifier
field is the demux key, which is what it is for, and is why two `ping`s
can run at once without reading each other's replies.

**Why the receive path is split across the interrupt.** `net_rx()` does
nothing but copy a frame into a static queue; the protocols run from
`net_poll()`, called from `scheduler_idle()` and from the socket
syscalls. Linux does the same thing (`netif_rx`, then a softirq), for
throughput reasons. Here the reason is correctness: `kmalloc` is not
interrupt-safe, the filesystem is not re-entrant, and `klog` is not
either -- so an ISR that parsed a packet would be reachable from every
one of those. The queue costs a memcpy per frame and buys the driver its
DMA buffer back immediately.

**Why `SYS_RECVFROM` does not block.** A blocking receive needs a wait
channel per socket, which the scheduler supports (`SCHED_CHAN_*` is an
address) but which also needs a wakeup from the receive path -- and the
receive path currently runs from the idle loop, so a process blocked on
a socket would have to not be the thing preventing the idle loop from
running. That is a real design question about where `net_poll()` belongs
once something can wait on it, and it is deferred rather than guessed
at. Returning 0 for "nothing yet" is unambiguous because a datagram
socket has no end-of-stream to confuse it with.

**Why addresses are host byte order across the whole API.** POSIX puts a
big-endian address in `sockaddr_in` and expects every caller to know it.
A `uint32_t` is the same type in either order, so a missed conversion
compiles perfectly and produces a packet nobody answers. Converting only
at the wire edge (`kernel/net/`) leaves exactly one place where the
mistake can be made, and `/bin/ping` never calls `htonl` at all.

## IPv4 fragments are reassembled in a bitmap, four at a time, and DF is never set

**What real systems do.** Linux keys an in-progress datagram on
(source, destination, id, protocol), holds its fragments in an
offset-ordered tree under a per-namespace memory ceiling
(`ipfrag_high_thresh`) and a 30 s timeout (`ipfrag_time`), evicts the
oldest under pressure, sends ICMP Time Exceeded (code 1) when a datagram
with its first fragment times out, and -- since FragmentSmack
(CVE-2018-5391) -- discards the whole datagram on any overlap. It
fragments UDP locally when a datagram exceeds the path MTU, and sets DF
on TCP so Path MTU Discovery can find that MTU. NT and the BSDs have the
same shape with a fixed slot count.

**What SaunaOS does, and where it differs.** The key, the timeout, the
eviction and the overlap rule are Linux's. The storage is not: each
datagram in progress is ONE 64 KiB buffer and a bitmap with a bit per
8-byte block (the unit the offset field counts in), allocated on its
first fragment and freed on completion or timeout, and at most four
exist. RFC 815's hole list and Linux's fragment tree both pay for
memory proportional to what arrived; the bitmap pays the maximum per
datagram and buys "have I got this range" as a bit test and
completeness as a byte count. Four slots bound what an attacker who
sends only first fragments can pin to 256 KiB; the obvious alternative,
a static pool, would cost that on every machine that never sees a
fragment.

**Exact duplicates are ignored, partial overlaps drop the datagram.** A
fragment whose blocks are already all held changes nothing -- the first
copy stands, so there is no ambiguity to exploit. One that partly
overlaps is either corruption or an attack on whoever reads the
datagram differently, and a parser here REJECTS rather than guesses.

**DF is never set, and there is no PMTUD.** Setting DF only pays with
Path MTU Discovery behind it -- without it, a smaller link on the path
turns every full-size packet into an unanswered ICMP Frag Needed and a
silent black hole. TCP does not need fragmentation (its MSS is
MTU-sized), and UDP falls back on routers fragmenting. Revisit when a
path with a smaller MTU (a VPN, PPPoE) shows up in testing.

**The socket queue became a byte budget.** A datagram can be 1 byte or
64 KiB, so four fixed 1472-byte slots per socket became four slots of
kmalloc'd messages under a 64 KiB budget per socket -- Linux's
`SO_RCVBUF`, which counts bytes for the same reason. The first datagram
into an empty queue is always taken, so a maximal one fits whatever the
budget says.

**A burst of fragments exposed two queues that never mattered before.**
A 64 KiB datagram is 45 frames. `e1000.c`'s 32-descriptor receive ring
lost the tail of every such burst from QEMU's SLIRP, and the USB
adapters' 16-slot transmit rings reported full with no completion ever
reaped while `net_tx()` waited. Both are fixed (a 64-descriptor ring;
the transmit op calling `xhci_service()` before it says full), and the
rule they add is in `docs/conventions/kernel.md`.

## UDP's port demux is the kernel's; DHCP and DNS are not

**Where the line falls.** `kernel/net/udp.c` is ports, checksums and
demultiplexing — mechanism that every consumer needs and that only the
place holding the socket table can provide. Everything above it is a
ring-3 program: `/bin/dhcp` runs the lease exchange, `/bin/host` and
`userland/libs/net/uresolv.c` resolve names. That is the same split the
compositor made, and the test for it is whether the decision is a
POLICY: which offer to accept, how long to wait for one, which server to
ask, what to write where. None of those get better for being in ring 0,
and each of them is a state machine talking to whoever answered a
broadcast first — which is not something to run with the whole address
space mapped.

The concrete evidence that the line is in the right place: `/bin/dhcp`
applies its result through `SYS_NET_CONFIG`, the same call `netctl`
uses. There is no privileged path in the DHCP client that a person could
not take by hand, which means the client cannot do anything wrong that
`netctl` could not also do.

**Why bind takes a device.** `SYS_BIND`'s `struct net_msg` carries a
device name, which looks like over-generality until you write a DHCP
client: it must send from 0.0.0.0 to 255.255.255.255 out of a
*particular* interface, before any interface has an address for routing
to work from. Linux has the same thing (`SO_BINDTODEVICE`) and dhclient
is the canonical user. The alternative — picking the first device — is
wrong the moment a machine has two cards, and wrong silently.

**Why a ping socket is still not a raw socket, now that UDP exists.** It
would have been easy to let ICMP sockets carry their own headers once
there was a second protocol to be consistent with. The reason not to is
unchanged and is about this kernel specifically: a raw socket lets any
process emit any ICMP type, Linux gates that behind `CAP_NET_RAW`, and
saunaos has no privilege model to gate with. UDP does not raise the same
question, because a UDP payload is the application's by definition.

**Why the port-unreachable report is sent but not received.** Sending it
is ~20 lines and turns a peer's silent timeout into an immediate answer.
Acting on one that ARRIVES needs somewhere to put it — an error queue on
the socket, which POSIX exposes as an error return on the next call, and
which needs a socket that can fail asynchronously. That is the same
missing machinery a blocking receive needs, so the two arrive together
or not at all. Dropping incoming reports is recorded in `icmp.c` where
it happens rather than left to be discovered.

## `/etc/resolv.conf`: Unix's name, this repo's format

The file that names the DNS server is at the path every Unix uses, and
its contents are `nameserver=10.0.2.3` rather than `nameserver 10.0.2.3`
— this repo's `key=value`, read by the `etc_config` parser that is
compiled into both rings.

The argument for the traditional format is compatibility, and there is
nothing here to be compatible with: no ported resolver reads this file,
and the one that does (`userland/libs/net/uresolv.c`) is ours. The argument
against writing a second parser is the one CLAUDE.md already makes about
config files generally — two `name=value` implementations drift, and the
drift surfaces as the system and `config` disagreeing about what a file
says, which is the shape of bug nobody looks for. A one-field format
would be twenty lines of parser to save a reader one unfamiliar
character.

The path is Unix's because that is where a person will look.

## A blocking receive: one wait channel, and the deadline on the socket

**Where the stack runs while a reader sleeps.** `net_poll()` runs from
`scheduler_idle()`, which is only reached when nothing else is runnable
— so a process blocked in a receive could sleep through a packet that
had already arrived, on any machine with something else to do. Three
options were weighed. Running `net_poll()` from the timer tick is
Linux's softirq, approximately, and bounds latency at 10 ms; the cost is
that ARP replies, echo responses and driver MMIO writes all happen in
interrupt context, which is a much larger claim to keep true. Leaving it
in the idle loop and waking only on delivery is the smallest change and
makes receive latency depend on what else is running, which is exactly
the kind of thing that presents as a flaky network.

What was built is the third: **the driver's ISR wakes, and the woken
reader runs the stack itself.** `net_rx()` already runs in the
interrupt and already does nothing but copy a frame into a queue; it now
also calls `scheduler_wake()`, which is documented as interrupt-safe
because it only flips state and writes an already-saved trapframe. The
woken process re-enters `sys_recvfrom`, which calls `net_poll()` at its
top — so the parsing happens in a process context, and the property the
whole receive path was built around survives.

**One channel for the whole stack, not one per socket.** The waker has
parsed nothing: it holds an Ethernet frame and cannot know which socket
it is for without doing the work that must not happen there. So every
blocked reader is woken and each looks again. With eight sockets that
costs a spurious wake or two, and the alternative is either parsing in
the ISR or a second mechanism to carry "which socket" out of it.

**Why the deadline lives on the socket.** A blocking syscall here is
RE-RUN rather than resumed — `SYS_RETRY` sends the caller back through
libsys's retry loop, and a signal rewinds the instruction so the call
re-enters from the start. A deadline computed from `timeout_ms` on each
entry would therefore restart on every wake, and a socket on a busy
network would never time out at all. Storing an absolute deadline on the
socket also gives the behaviour Linux's `restart_block` provides: an
interrupted wait resumes against the time it had left, not the time it
originally asked for.

**Why a timeout returns 0 rather than -EAGAIN.** POSIX's `SO_RCVTIMEO`
fails the call with EAGAIN. Here a datagram socket has no end-of-stream,
so 0 is unambiguous — and every call site was already written as
`n > 0`, so the divergence costs nothing and removes an errno check from
each of them. The timeout is on the CALL rather than on the socket
because this kernel has no `setsockopt`, and inventing one for a single
option is a worse trade than the divergence; `recvmmsg(2)` takes a
timeout argument for the same reason.

**A general primitive has to be general in both directions.** Widening
`scheduler_wake_timers()` from "sleepers on SCHED_CHAN_TIMER" to "anyone
with a deadline" made a field that had been written by exactly one
caller readable by all of them -- and slots are recycled, so a stale
`wake_at_ns` from a previous tenant became a deadline in the past. Every
blocking wait on the machine then returned instantly, and the whole GUI
suite failed at once. The fix is that every park writes the field, 0
included: an initialiser that sets "the fields this caller needs" is the
same shape as the fd bug below, and both were found the same day.

## A pooled fd description must be zeroed, not partially initialised

`fd_desc_alloc()` set the fields the new descriptor needed and left the
rest as the previous owner had them. `nonblock` therefore survived a
close: a program that set it on a socket handed the flag to whatever
reused the slot, so the NEXT program's blocking receive returned 0
immediately and lost every reply.

It is worth recording because of how it presented rather than what it
was. `host` and `ping` failed **only after something unrelated had
run** — a fresh boot was always fine, and so was any single command.
The failing pair was `udp_test` (whose checks deliberately set
non-blocking) followed by anything that received a datagram, which
reads as "DNS is broken" and sends you into the resolver. Two theories
were wrong before instrumenting: a lost wakeup, and a checksum rejecting
the reply. What settled it was the observation that the frame ARRIVED
(the device counter moved) while the socket never saw it, and that a
fresh boot could not reproduce.

The fix is to zero the whole slot at allocation rather than to clear the
one field, because the bug is the pattern and not the field: any future
per-description flag would inherit exactly the same way, and the next
one might not have a symptom this loud.

## TCP's timers ride the blocking receive

A TCP connection needs a clock: retransmission is the whole difference
between TCP and a datagram with sequence numbers. This kernel has no
softirq, no timer wheel and no kernel threads, so there was no obvious
place to put one.

Three options were weighed. **A periodic tick from the timer IRQ** is
BSD's `tcp_slowtimo`/`tcp_fasttimo` and is correct regardless of what
any process is doing — but retransmitting means building a segment and
handing it to a driver, so the whole stack would run in interrupt
context, which is exactly the property the receive path was designed to
avoid. **A kernel timer process** would put the work in a normal
context, at the cost of adding a scheduled entity that exists only to
tick, in a kernel that has deliberately avoided kernel threads.

What was built is the third: **the process waiting for data is the one
that drives the connection.** A blocked reader parks until
`net_wait_deadline()` — its own timeout, or the earliest retransmit
across all connections, whichever comes first — wakes, runs `tcp_tick()`
inside `net_poll()`, and parks again. It reuses the bounded wait added
for the blocking receive, costs nothing when nothing is outstanding, and
keeps every line of TCP in process context.

**The gap this leaves is real and is stated where it happens: a
connection nobody is reading has nobody to wake it**, so its retransmits
wait for the idle loop. For a client that is survivable — a client is by
definition waiting for its response. It is exactly what a server could
not do, which is the same boundary that made listen/accept a separate
piece of work rather than half of this one.

## A connection block outlives its socket

`close()` on a TCP socket cannot free the connection: the peer is still
owed a FIN, and the FIN is still owed an acknowledgement. So the block
is marked an ORPHAN and the stack keeps driving it after the application
has gone.

Something then has to reclaim it, and "when it reaches CLOSED" is not
enough — a peer that vanished never acknowledges anything. Real stacks
hold the block through TIME_WAIT for two maximum segment lifetimes
(minutes) so a delayed duplicate cannot be mistaken for part of a new
connection. That is the right answer for a host with thousands of
connection blocks and the wrong one here: there are four, and holding
one for two minutes because a peer went away would exhaust the pool long
before it protected anything. The linger is 2 seconds.

It was found the way these things usually are: the seventh TCP KTEST
failed with `-ENOSPC` while the six before it passed, because each had
left a block behind. The tests now complete the close — the fake peer
acknowledges the FIN and sends its own — which is both a better test and
what stopped them leaking.

## The passive open, and why the server is one connection at a time

`listen()`/`accept()` complete the shape: `wget` proved this OS can
reach out, `/bin/httpd` proves something can reach in.

**Accept returns a NEW socket**, as POSIX says, because a listener and a
connection are different objects with different states — and because
the four-tuple demultiplex needs the connection to exist separately
from the port it arrived on. The listener is untouched by a connection
it produces, which is asserted behaviourally in the KTESTs (a second
client connects and is accepted) rather than by reading a state
variable: "it still works" is the property, and the variable is only
evidence for it.

**The server handles one connection at a time**, and that is a real
constraint rather than laziness. A connection's retransmission timers
are driven by the process reading it, so a design where several
connections are open and only one is being read would leave the others'
timers to the idle loop. The alternative this kernel could express is
inetd's: `dup2` the connection onto fds 0 and 1 and spawn a handler,
which works precisely because only 0/1/2 are inherited across
`SYS_SPAWN`. That would make a handler an ordinary filter — `cat` could
be a service — and it is a roadmap item rather than something
listen/accept is missing.

**A full backlog drops the SYN rather than answering with a RST.** That
is Linux's default (`tcp_abort_on_overflow=0`) and the reasoning is
about what a client experiences: a drop lets its own SYN retransmission
succeed a moment later, where a reset turns a momentary burst into a
hard failure. The cost is that a client talking to a permanently
saturated server waits out its connect timeout instead of being told,
which is the trade every stack makes the same way.

**The backlog is not a queue of its own.** A connection whose handshake
finished needs a full connection block regardless, so the listener's
backlog (`listen()`'s argument, clamped to [1, 128] as Linux clamps to
SOMAXCONN) counts blocks that are finished and unaccepted. Adding a separate queue
would mean holding half-open connections more cheaply — which is what
SYN cookies are for, and which matters when somebody is attacking you.

## A connection per child, and why the spawn names fd 0 rather than dup2

`/bin/inetd` accepts on a port and gives each connection its own
process, with the socket on fd 0 and fd 1. It is the one concurrency
this kernel can express without `fork`, and it works because only 0/1/2
cross a spawn.

**The obvious design does not work here, and the roadmap predicted the
wrong one.** Unix inetd `dup2`s the connection onto 0 and 1 *in the
child*, between `fork()` and `exec()`. There is no such window in a
spawn ABI: the process is already running when the call returns. A
parent doing it beforehand would have to point its OWN fd 0 and 1 at the
connection and put them back afterwards, so anything it printed in
between — a log line, a diagnostic — would go to the client instead.
`struct spawn_msg` gained a `stdin_fd` instead, beside the `stdout_fd`
it already had, and both accept a connected socket. That is
`posix_spawn`'s `file_actions` at the size this kernel needs it.

**fd 2 is deliberately not redirected.** It stays the kernel log, so a
handler's diagnostics reach `dmesg` and never reach the client. The
asymmetry is the useful part rather than an omission.

**The point is not concurrency, it is that a handler is an ordinary
filter.** `/bin/cat` copies fd 0 to fd 1 and knows nothing about
sockets, so `inetd -p 7 /bin/cat` is a real echo server. That is what
makes this worth building over teaching `httpd` to spawn copies of
itself: the mechanism has more than one user the day it lands.

**And it closes a real gap, not only a performance one.** A
connection's retransmission timers are driven by the process blocked
reading it, so a server holding several connections and reading one
leaves the rest to the idle loop — the honest limitation the serial
`httpd` was written around. One process per connection means none is
unattended.

**At the child cap, inetd stops accepting rather than refusing.** The
connection waits in the backlog and, past that, the SYN is dropped and
the client's own retransmission covers it — the same trade the backlog
itself already makes, and for the same reason: a refusal turns a
momentary burst into a hard failure. The cap's maximum is arithmetic
rather than policy, since `SOCK_MAX` and `TCP_MAX_CONNS` are 8 apiece
and a listener costs one of each.

**A RST is now validated before it is believed.** It must acknowledge
our SYN in SYN_SENT, and afterwards sit exactly at `rcv_nxt`. The
previous code accepted any reset naming the right ports, which is the
blind-reset attack RFC 5961 exists for — cheap to close, and the reason
it was noticed at all is that a test needed a deterministic way to tear
a connection down and the obvious one worked far too easily.

## The kernel invents no address, and a link-local claim is ring-3 policy

`net_autoconfig()` used to give the first card 10.0.2.15/24 via 10.0.2.2
at boot, QEMU's user-networking defaults, and its own comment called
itself "a placeholder for DHCP, which is where an address is supposed to
come from". It is gone. A card comes up unconfigured and `/bin/dhcp` --
run at boot as init's `dhcp` one-shot -- is the only thing here that
assigns an address.

**Why not keep it as a fallback**, which is the cheaper option and the
one that breaks nothing: because the address it invents is a routable
address belonging to somebody else's network. On QEMU it is right by
construction; on real hardware, or on any segment that is not SLIRP's,
a machine whose DHCP exchange failed would silently claim 10.0.2.15 and
answer ARP for it. Linux's kernel assigns no address at all (bar `ip=`
for an NFS root); Windows assigns none and falls back to APIPA. Neither
invents one that only makes sense on one emulator, and the placeholder
had already outlived the thing it was standing in for.

**What replaces it is RFC 3927 link-local**, the same answer Windows
reached: a device nobody offers a lease to claims 169.254.x.y/16 with no
gateway. That keeps the property the hardcode was protecting -- a
machine on a segment with no server can still talk to its neighbours --
without asserting anything about a network this OS has not been told
about.

**The split is the one the DHCP client already made.** Choosing an
address, probing it, deciding how many times and how long to wait, and
what to do about a collision are all policy, and policy is `/bin/dhcp`'s.
The kernel supplies exactly the thing ring 3 cannot do for itself:
`SYS_NET_ARP_PROBE` puts one ARP request on the wire and says whether a
reply has been cached for it. It does not block, so the answer is only
ever "not yet" and the caller asks again -- which is what makes the
probe COUNT and the probe SPACING ring 3's, rather than constants
compiled into a kernel that would then own an RFC.

That syscall is almost free because `arp_resolve()` was already the
probe: it broadcasts a request whose sender field is the device's own
address, which is 0.0.0.0 on a device that has none, and that is exactly
RFC 3927's ARP Probe. Applying the address and asking once more sends
the same frame with the new address as its sender, which is exactly the
RFC's ARP Announcement. One mechanism spells both because the difference
between them is which address the device holds at the time.

**What this does NOT do is defend the address.** The RFC asks a host to
keep watching for a conflicting ARP afterwards; `arp_input()` learns
from a conflicting frame without noticing that it conflicts, and there
is no channel to report one on. That is a roadmap item, and it needs the
same missing machinery an ICMP error queue does.

**The cost paid for all of this is that the network comes up after the
console does.** The kernel used to have an address before the first
process ran; now a lease lands about a second into the boot. Anything
that pings a freshly booted guest has to wait for it -- `tools/tests/sweep/net_test.py`
polls, and a phase that did not was failing as `no such device`, which
looks nothing like what it is.

## The connection log records flows, and hostnames come from the resolver rather than from DNS in ring 0

Asked for on 2026-09-05 as "log all the outgoing connections -- IP /
hostname and port and time". Three forks, each with an obvious wrong
answer.

**What to log.** The obvious reading is "every outgoing packet", which
is a packet log: on a stack whose ring holds 128 records, one `wget`
buries the DHCP and DNS that preceded it, and CLAUDE.md's rule about a
probe outrunning its log applies to the log itself. Every system that
does this in production records the START of a flow instead --
netfilter's `--ctstate NEW`, bcc's `tcpconnect`, Sysmon's Event 3 -- so
a TCP open is one record and a datagram socket makes one per
destination. The narrowing is a setting (`system.conn_log`: `all`,
`tcp`, `off`) rather than a compile-time choice, because the
interesting cases differ: a person debugging DNS wants the UDP flows
and a person watching a server wants only the TCP opens.

**Where to hook.** `ipv4_output()` is the one place every outbound
datagram passes, and it is the wrong place twice over. It cannot tell a
retransmit from a new connection, so the dedupe would have to be
rebuilt above it; and it is reached from `net_poll()` on behalf of
whichever process is in a syscall, so it would attribute connections to
the wrong program -- which is exactly why an inbound connection is
recorded at `accept()` rather than when its SYN arrives. The socket
layer sees a connection as one object and runs in the caller's context,
so both problems disappear.

**Where hostnames come from.** The kernel has no resolver and never
sees a name. Two shapes exist in the wild: snoop DNS on the wire (Zeek,
dnstap) or have the resolver report what it looked up (Sysmon's Event
22 feeding its Event 3). Snooping needs a DNS parser in ring 0 over
attacker-shaped data, which is the surface `ttf.c` is bounds-checked
for and the one Windows moved out of the kernel entirely -- and it would
be a SECOND parser, since `uresolv.c` already has one. So
`SYS_NET_RESOLVED` is a report: `uresolv_lookup()` calls it, the kernel
keeps a 16-entry address-to-name cache, and a record picks up whatever
name is there.

The cost is stated rather than hidden: any process can claim any name
for any address, and there is no privilege model here to gate that with.
It is acceptable because the address in a record is never affected --
`netlog` prints a name in brackets after the address, never instead of
it -- so the worst a lie achieves is a wrong label beside a correct
fact. The alternative that would fix it (a resolver daemon owning the
cache, D-Bus-style) is a bigger structure than the log it would serve.

**Not persisted, deliberately.** The ring is memory, so the log dies
with the machine. Writing it to `/var/log` from the socket layer would
mean a filesystem write inside a preemption-guarded `FS_OP` on the
connect path; the shape that works is a ring-3 drainer reading the ring
and appending, which is `journald` reading `/dev/kmsg`, and it is a
roadmap item rather than something smuggled in here.

## An interface name is the card's identity, not the socket it is in

Interface names used to be `net` plus the table index, handed out in
probe order. That broke twice in one afternoon on a two-card machine: a
USB adapter unplugged and replugged registered a second time and was
listed as both `net1` and `net2`, and adding a built-in NIC renamed the
USB one from `net0` to `net1` -- which matters because sockets bind to a
device by NAME (`socket.c` keeps a string, not a pointer), so a reused
name silently moves a bound socket onto different hardware.

**What everyone else does.** Linux's kernel names by probe order too
(`eth0`) and then lets udev rename; systemd's predictable scheme derives
the name from the bus path (`enp3s0`), with `enx<mac>` available as an
alternative. Windows keeps a per-adapter GUID with a friendly name in
the registry. FreeBSD never renames at all -- `re0` is the driver plus a
unit number, and moving the card changes it.

**Why not `enp3s0` here.** It encodes the SOCKET. The machine this OS is
actually tested on has a USB Ethernet adapter that gets moved between
ports, and under that scheme every move is a new interface with a new
lease file and a broken socket binding. Linux can afford it because
servers do not get rearranged and because udev offers `enx<mac>` for
people who need otherwise; this has two cards and one of them is on a
cable that moves. So the identity is the CARD: the last three bytes of
the MAC, which are the part a vendor assigns per device.

**And the location is less stable than it looks.** On 2026-09-05 the
USB adapter on the test laptop reported `at usb12` on one boot and
`at usb1` on the next without being moved: a USB3 controller gives the
same physical socket two port numbers, one per speed range, and the
adapter had fallen back from SuperSpeed to high-speed. A
location-derived name would have renamed an interface because of a
link-speed renegotiation. That was not the reason the MAC was chosen,
and it is a better one than the reason that was.

**Location did not go away, it stopped being the name.** `dev->location`
carries `pci3.0` or `usb13` and `netctl` prints it as `at pci3.0`, so
a card is still findable physically. Splitting them is the whole point:
one answers "which card is this" and never changes, the other answers
"where is it right now" and changes freely. A single string cannot do
both, which is the mistake `enp3s0` makes.

**Why the kernel does not read /etc/net.conf.** A MAC-derived name is
correct and useless to type. The rules that turn it into `lan` live in a
file, and the file is read by `/bin/netd` in ring 3, which renames
through `SYS_NET_RENAME` -- the kernel validates a name and applies it
and has no opinion about what it should be. That is udev renaming what
the kernel called `eth0`, and it is the same split already made for NTP
(`SYS_SETTIME` plus a ring-3 client), DHCP and DNS. Doing it in the
kernel would also have needed a rename pass at `INIT_CONFIG`, because
cards register at PCI bind long before a filesystem is mounted -- a
moving part that exists only to work around being in the wrong ring.

## A network daemon, rather than a bigger DHCP client

`/bin/dhcp -k` was resident and supervised one card. On a machine with
two it renewed the first and left the second's lease to expire, and its
own comment recorded the assumption that had stopped being true: "no
machine here has ever held two leases at once".

The obvious fix -- make `dhcp -k` supervise every card -- was tried on
paper and is the wrong shape twice over. Its loop SLEEPS between
renewals, so the second card's timer waits behind the first's; and its
carrier wait is ten seconds, so a port with no cable in it stalls every
other card on every pass. Both are correct behaviour for a command
somebody typed and wrong for a daemon, which is the tell that the two
want to be different programs.

**What everyone else does.** Linux splits it three ways: the kernel
names a card, udev renames it from rules, and networkd/NetworkManager/
dhcpcd hold addresses. Windows has NDIS plus a user-mode DHCP Client
service. dhcpcd historically ran a process per interface; systemd-
networkd runs one process for all of them. Nobody puts naming policy in
the kernel.

**Per-card processes were the other candidate here**, and would have
reused `/bin/dhcp` unchanged -- netd spawning `dhcp -k <card>` each. It
was rejected for the sleeping: each child still blocks its own ten
seconds on carrier, and supervising N children to notice cards
appearing and going away is most of a daemon anyway. Inverting the
loop instead -- `udhcp_step()` returns a deadline and never sleeps --
made one process serve N cards in about 150 lines, and made
`/bin/dhcp` a front end over the same library rather than a second
implementation.

**The rules are a file because the alternative was a rebuild.** A
MAC-derived name is correct and useless to type; `lan` is what a person
wants. Compiling that in would mean a kernel change to rename a card,
which is the thing udev exists to avoid. `/etc/net.conf` carries the
scheme, the prefix and per-card overrides, and is re-read on every pass
so an edit needs no restart -- the file is under 2 KB and the pass is
seconds apart, so caching it would buy nothing and cost the property
that makes it a rules file.

**The name is applied once, at discovery.** Re-applying on every pass
would let an edit rename a live interface, and a socket bound by name
(`socket.c` keeps a string) would silently follow to whatever now holds
that name -- the hazard the naming scheme was changed to remove. A
rename takes effect on the next boot, or when the card is replugged.

## A TLS client asks how good the randomness is, and refuses rather than warning

`SYS_GETRANDOM` always answers and deliberately never grades its answer.
`abi/syscall_abi.h` says why: a ring-3 program handed a quality flag
"would mostly use it to decide to carry on anyway". That reasoning holds
for the general case and breaks for exactly one caller -- a private key.

Under an emulator with no virtio-rng the source is TSC jitter, where the
"hardware" being timed is itself software. A TLS key drawn from it is
not secret from anyone who can model the emulator, and the connection
that key protects is theatre.

**So the grade is read from `QUERY_RANDOM`, not from the syscall**, and
nothing about `SYS_GETRANDOM` changed. The two answer different
questions -- "are these bytes usable?" asked per draw by code, versus
"what is this machine's entropy source?" asked once -- and the fact
class already existed for the second. Adding a quality flag to the
syscall would have attached a promise to it that this kernel cannot
keep, for one caller's benefit.

**It REFUSES rather than warning.** A warning printed above a page of
HTML is a warning nobody reads, and the failure mode it guards against
is silent by construction: a weak key produces a handshake that
completes perfectly. `/bin/wget --weak-entropy` is the override, and the
threshold is `>= QUERY_RANDOM_VIRTIO` rather than a list, because the
enum is ordered by trust -- a stronger source added later needs no
change here.

**The library states the condition and the program names the flag.**
`utls_connect()` says the randomness is too weak and what would fix it;
it does not mention `--weak-entropy`, because `<utls.h>` has three
callers coming and `-k` is already wget's spelling for something else
entirely. A library naming a particular program's flags is a wrong
sentence waiting for the second caller.

## HTTP and TLS are separate libraries, and neither may live in `userland/lib/`

`/lib/libhttp.so` (`<uhttp.h>`) speaks HTTP over a transport;
`/lib/libssl.so` (`<utls.h>`) is that transport when the scheme is
https. The split is visible in the headers: **`<utls.h>` names no engine
and `<uhttp.h>` names no cipher.** Replacing mbedTLS is a backend change
rather than a change to every caller -- not hypothetical tidiness, since
BearSSL was measured against it first and the loser lost on maintenance,
which can change.

**Neither can live in `userland/lib/`, and the reason is a build fact
rather than taste.** That directory is globbed wholesale into
`libuapp.a` and `libuapp.so`, which every program links -- so a TLS call
there would put mbedTLS behind every binary in the system, including
`init` and the window manager. `userland/dynlib/` is where a shared
library's implementation goes, and a program opts in with
`ULIB_SO_<name>`.

The same argument, one layer in, kept `ufile_slurp()` out of
`utls_mbedtls.c`: it lives in `libuapp`, and a crypto library depending
on the widget toolkit is backwards. The anchors are read with `fopen`
and `fread`, which are the C library rather than a hand-rolled loop.

**`MMAP_MAX_REGIONS` had to double for this, and the arithmetic is worth
knowing.** ld-toy carves each `PT_LOAD` into its own `MAP_FIXED` region
and ld gives a `.so` four of them, so the ceiling is mostly a program's
DT_NEEDED list rather than a count of the `mmap()` calls it makes -- a
program calling `mmap()` never can still exhaust it. wget's fourth
library took it past 16, and the loader failed on the LAST one with
"segment map failed", naming the library that ran out rather than the
one that filled it.

## Out-of-order segments live in the receive buffer, not in a queue beside it

Linux holds them in a separate structure -- `tp->out_of_order_queue`, a
list until 4.4 and an rbtree since, one entry per skb -- and every
textbook draws reassembly as a hole list with its own storage. SaunaOS
does not, and the reason is an equivalence the textbook version does not
have available.

The window this stack advertises is exactly the free space in the
receive buffer (`TCP_RCV_BUF - rcv_len`). So the sequence range the peer
is permitted to send, `[rcv_nxt, rcv_nxt + window)`, maps one-to-one
onto the free bytes of `rcv`: a byte the window admits ALWAYS has an
offset waiting for it, `rcv_len + (seq - rcv_nxt)`, and that offset is
never occupied by anything else. Out-of-order data is therefore not
something to store somewhere -- it is already home the moment it is
copied. What is left to remember is which ranges are filled, which is
`ofo[]`: four pairs of sequence numbers, 32 bytes per connection.

That buys three things. **Nothing allocates**, so there is no queue to
size, no per-segment metadata, and no failure mode where reassembly
works until memory is tight. **No payload is ever copied twice** --
`ofo_drain()` raises `rcv_len` and `rcv_nxt` together and deletes a
range; the bytes do not move. And **the window cannot overcommit**: a
stack with a separate queue advertises space it may not be able to keep,
which is why Linux prunes and collapses its queue under pressure. Here
the promise and the storage are the same number.

The cost is real and worth stating. A separate queue can hold a segment
the window would refuse; this cannot, so a peer that runs ahead of the
window loses those bytes and resends them. And the offset identity has
to be maintained by everything that touches the buffer. (It was a
linear buffer compacted by `rcv_len + ofo_span()` on every read; it is
a ring now, where a read advances the head by what it takes and the
offsets stay put.) Moving the in-order part without the held part
delivers the held bytes displaced by however much the reader took, as
WRONG DATA rather than as a short read: the failure is silent, and a
test that only reads everything at once cannot see it.

The bound is `TCP_OFO_MAX` disjoint ranges, not bytes. It was four
against an 8 KiB window; with a 256 KiB one it is sixteen, which does
not cover the worst case (alternating loss across ~180 segments) and is
not meant to: a range past the list is refused and re-acked, which is
the same answer the stack gave to everything out of order before this
existed.

## TCP throughput: window scaling, NewReno, fixed rings, one guard

**The problem.** A connection could never have more than 8 KiB in
flight towards it (the receive buffer) or 4 KiB away from it (the send
buffer), and the sender put one segment on the wire per ACK. Over a
path with any latency that was the ceiling -- about 3 Mbit/s at 20 ms
-- whatever the link, which is what a speed test would have measured.

**What real systems do.** Linux negotiates window scaling (RFC 7323)
by default and autotunes each connection's buffers up to several MiB
(`tcp_rmem`/`tcp_wmem`); its congestion control is CUBIC, with an
initial window of ten segments (RFC 6928) and SACK-based recovery.
Windows autotunes the receive window the same way and has used CUBIC
since Windows 10 1709. Both hold a per-socket lock that the receive
softirq/DPC and the system call contend for.

**What SaunaOS does, and where it deliberately stops short.**

- **Window scaling, as RFC 7323 says** -- offered on every SYN,
  answered only when offered, both shifts or neither. Nothing to
  differ on.
- **Fixed rings, not autotuning**: 256 KiB receive, 64 KiB send, per
  connection, halved until the heap (whose runs are physically
  contiguous) can supply them. Autotuning is a feedback loop on the
  measured RTT, and this stack has no RTT estimate; 256 KiB covers
  ~100 Mbit/s at 20 ms, which is past what the drivers here have been
  measured to move.
- **NewReno (RFC 5681 + 6582), not CUBIC.** CUBIC's advantage is
  regrowing a very large window quickly after a loss on a long fat
  path; it needs a clock-driven cubic function and an RTT estimate,
  and it matters above the window sizes these rings allow. NewReno is
  the RFC baseline every stack must interoperate with and is a few
  dozen lines. Without SACK, recovery fixes one hole per round trip
  (the partial-ACK rule); a burst loss costs several RTTs, not a
  timeout.
- **A timeout goes back to `snd_una`** (go-back-N): with no SACK there
  is no telling which later segments arrived, and resending only the
  first one left the rest to their own timeouts.
- **One guard over every entry point, not a socket lock.** One core, so
  the only concurrency is the scheduler; the preemption guard is the
  whole lock and cannot deadlock. A sleeping mutex would add waits
  where there are none. The cost: a send filling a large window runs
  with preemption off for as many segments as the window admits.

**A blocking stream write came with it.** A full send ring used to
return `EAGAIN` to a blocking descriptor, which a program had to spin
on; it parks now until an ACK arrives, which is POSIX's blocking write
and what an upload loop needs.

## The TCP receive buffer is guarded by disabling preemption, not by a lock

`tcp_recv()` compacts the receive buffer with a memmove; `tcp_input()`
writes arriving segments into the same buffer. (Since window scaling the
buffer is a ring and the read advances a head instead of moving bytes;
the race below is the same, between the copy-out and the advance.) Both run in SYSCALL
context, and a ring-3 process is preemptible inside a syscall — so a
reader can be stopped between copying bytes out and shifting the rest
down, and `net_poll()` (reached from `scheduler_idle()` and from a dozen
syscalls) can run `tcp_input()` into that buffer before it resumes. The
reader then shifts a segment that was never there when it measured.

The obvious answer is a lock per connection. It is the wrong one HERE
for the same reason `vfs.c` reached for the same guard: this kernel is
single-core, so the only concurrency is the scheduler, and a mutex would
have to be a sleeping one (a spinlock cannot be held by a process that
can be descheduled). A sleeping lock introduces a wait where the
existing code has none, needs a wakeup path, and can be held by a
process that then blocks — turning a data race into a lifetime problem.
Turning preemption off for the few hundred instructions of a memmove
costs nothing and cannot deadlock.

**BOTH ends need it, and that is not belt-and-braces.** Guarding only
the reader stops the reader being interrupted, but a writer preempted
midway through placing a segment leaves the same torn state for a reader
that starts afterwards. Either side alone is a half-closed race.

**What this buys and what it does not.** It makes the buffer's
manipulation atomic with respect to the scheduler, which is the whole
hazard on one core. It is NOT a lock and will not survive SMP:
`docs/design/smp-design.md`'s big-kernel-lock stage is where this becomes a
real lock, and the guard is one of the places that has to be revisited
then. It is also not the filesystem's guard — `FS_OP()` protects the
backend's module-level scratch across a whole call; this protects one
connection's buffer across one manipulation.

The cost of NOT having it, measured: a 16 MB download came back with the
right length and the wrong bytes in 5 runs of 14, the damage being one
MSS-sized window holding the stream's own data from a few hundred bytes
earlier. Nothing reported anything — no error, no short read, no log
line. Zero in 12 with the guard.

## A card can be switched off, and netd answers on a channel

`netctl down|up|renew` (2026-10-03) needed two things that did not
exist: a way to switch a card off, and a way to ASK netd anything.

**Switched off is a kernel flag, Linux's IFF_UP.** `admin_down` on the
device, set from ring 3 through `SYS_NET_CONFIG`'s `NET_IFC_DOWN`/`UP`
flags; down, `net_tx()` refuses with `-ENETDOWN` and `net_rx()` drops
before counting, and no route -- default, on-link, gateway or
broadcast -- goes through it (`ipv4_route()`). It is separate from
`link_up` for Linux's reason: one is somebody's decision, the other a
fact about a cable. A netd-only "stop leasing" was the alternative and
was rejected because the card would keep answering on its old address.
`NET_IFC_CLEAR` came with it -- the zero-is-left-alone rule had made
clearing an address impossible. **`down` KEEPS the address**, unused, as
Linux keeps it on an `ip link set down` card: it first cleared it, and a
card addressed by hand or with `dhcp = no` then came back up with
nothing, because nobody leases it (review, 2026-10-04). The router
skipping a down card is what clearing was standing in for.

**netd answers on a uchan channel, "accepted" at once.** The shape is
init's `service` channel (`base/uinitctl.h`) and systemd's
`networkctl` asking networkd. A DHCP exchange blocks netd's one loop for
4-12 s, so a reply carrying the OUTCOME would hold every caller that
long; netd replies when it has the request and acts on its next pass,
and `netctl` (or the tray card's once-a-second read) watches the card
for the result. Restarting netd with new config was the other option
and loses every card's lease. The lease FILE survives `down`, so `up`
asks for the same address first (INIT-REBOOT).

**`netctl` replaced `ifconfig` in the same change.** A command with a
read half and a write half moves as one piece, so `ifconfig`'s listing
became `netctl status` and its address-setting `netctl address`, and its
page went the same day.
