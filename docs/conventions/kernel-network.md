# The kernel: networking

Network devices, the stack, DHCP/DNS and netd, TCP and UDP, and HTTPS's libraries.

These are the conventions indexed by headline in
`docs/conventions/INDEX.md` but not carried in full there -- the index
holds the rule and this file holds the reasoning and the trap. **The
headline of every entry here also appears in that index**, so a session
can see the warning without loading the body; come here when you are
actually working in this area, or when a headline there tells you
something you did not know. CLAUDE.md itself carries only the
conventions that fire UNANNOUNCED.

Same bar as `docs/decisions.md`: an entry earns its length from the
INVARIANT (what must stay true) and the TRAP (what breaks if you edit
this the obvious way), not from how much history it accumulated.

---

## A USB ETHERNET ADAPTER IS A `net_device`, AND ITS CONFIGURATION IS A CHOICE

`kernel/drivers/net/net_usb_ecm.c` binds CDC Ethernet (ECM) and registers a
`net_device` -- the third implementer of that registry. Five things:

- **BULK IS THE TRANSFER TYPE THAT WAS MISSING.** `xhci.c` had control,
  interrupt and isochronous; `xhci_add_bulk()`/`xhci_bulk_post()` are
  ep_type 2 and 6 through the same `ep_configure()`. **The DRIVER owns
  the buffers**, as with isochronous and unlike interrupt: an Ethernet
  frame is 1514 bytes and the interrupt path's slices are 64.
- **THE CONFIGURATION IS CHOSEN, NOT ASSUMED.** A device may offer
  several, and the useful one need not be first.
  `pick_configuration()` takes index 0 unless a LATER one holds an
  interface some `USB_DRIVER()` table matches and 0 does not, and it is
  BIASED TOWARDS 0 --
  a first configuration that is already driveable is kept -- because the
  cost of being wrong is a device that used to work and stops. (This is
  what used to route a UE300 to its ECM configuration. It routes it to
  the vendor one now; see the next section.)
- **THE MAC ADDRESS IS A STRING.** `iMACAddress` in the ECM functional
  descriptor is an index to a twelve-character hex STRING, and it is the
  only place the address is written down. An adapter whose string will
  not parse is REFUSED: giving the stack an address the hardware does
  not have is worse than having no adapter.
- **SetEthernetPacketFilter IS NOT OPTIONAL IN PRACTICE.** The device
  decides what to pass up, and one never told delivers nothing -- which
  presents as an adapter that transmits perfectly on a dead network.
- **LINK STATE COMES FROM THE DEVICE**, over the control interface's
  interrupt endpoint, and `net_device.link_known` is a THIRD value: a
  card with no way to ask is not a card whose cable is unplugged, so
  `netctl` prints no link line at all rather than guessing "down".

## A VENDOR CONFIGURATION NEEDS A DRIVER THAT NAMES THE DEVICE, AND AN RTL8153 IS FRAMED RATHER THAN RAW

`kernel/drivers/net/rtl_usb.c` drives the Realtek USB parts in their
own configuration, because the UE300's standards-based one does not
receive and neither does Linux's `cdc_ether` there (`docs/roadmap/bugs.md`).
**It is a TRANSPORT CORE plus a chip file per part** -- `rtl8153.c` for
the 8153 "A" steppings, `rtl8156.c` for the 2.5G RTL8156/8156B -- each
a `struct rtl_usb_ops` (init, reset-and-thresholds, advertise, a
link-up hook) chosen by the version register, `r8152.c`'s `rtl_ops`
shape. A version no chip file claims is REFUSED, not driven with a
neighbour's sequence; the RTL8153B is still in that set. Nothing here
is shared with the PCI Realtek driver (`r8169.c`): another transport,
another register map, as Linux and FreeBSD also keep them. Seven
things:

- **CLASS 0xFF DESCRIBES NOTHING, so an id table is the gate.** A
  vendor-specific interface counts as driveable only when a driver's
  `USB_MATCH_ID_IF(vid, pid, 0xFF)` entry names the device.
  Treating class 0xFF as driveable in general would claim the vendor
  configuration of every device that has one, and then write to its
  registers.
- **THE REGISTERS ARE CONTROL TRANSFERS, four bytes at a time behind a
  byte-enable mask.** The chip is on the far side of USB; there is no
  MMIO window. A narrower register is read as the aligned dword it sits
  in and shifted out, and written with a mask naming the bytes to keep
  -- get the shift and the mask out of step and the right value lands in
  the wrong half, which reads back perfectly and does nothing.
- **READ `PLA_IDR` BEFORE WRITING ANYTHING.** The failure mode is a
  device that enumerates, accepts every request and silently does
  nothing, so the register layer is proven against an address known
  independently before any framing code is worth writing. That
  checkpoint is what made this driver work on the first boot.
- **A BULK TRANSFER IS NOT A FRAME.** Transmit prepends an 8-byte
  descriptor; receive returns a 24-byte descriptor per frame, padded to
  8, and the reported length INCLUDES the Ethernet CRC. Several frames
  may be packed into one transfer, so the receive path WALKS
  (`usb_r8153_rx_step`, KTESTed) -- aggregation is switched off here
  anyway, because with it on a bug in the walk and a dead receive path
  look the same.
- **A TRANSFER THAT IS AN EXACT MULTIPLE OF wMaxPacketSize NEEDS A
  ZERO-LENGTH PACKET after it**, or the device waits for the rest of a
  frame it already has. FreeBSD spells this `force_short_xfer`; here it
  is a second, zero-length TRB.
- **THE REFERENCE IS BSD, NOT LINUX.** SaunaOS is MIT, `r8152.c` is
  GPL-2.0, and `ure(4)` is BSD-2-clause. Register addresses and
  descriptor layouts are facts about the device; an init SEQUENCE
  adapted from someone's driver carries their notice, which is in
  `LICENSE`.

## A DRIVER THAT CANNOT READ ITS LINK SAYS UNKNOWN, NEVER DOWN

`net_device.link_known` is three-valued with `link_up`: up, down, and
"cannot say". A driver whose status reads FAIL reports the third --
`link_known = 0` -- because the desktop reads a known-down link as a
pulled cable and stops calling the card connected. The ASUS's r8153
stopped answering its PHY-status reads 54 s into a boot and carried
traffic for hours; reporting that as down showed "Cable unplugged" on a
working connection (`rtl_poll()`, which now also keeps asking, slowly).
A driver that has never been able to ask (the e1000, virtio-net) leaves
it 0 from the start.

## THE ADAPTER SWITCH REACHES THE HARDWARE THROUGH `set_admin`

`netctl down|up` and the network card's switch set `admin_down` in the
core; a driver with `net_device.set_admin` is called first and takes the
PHY down or brings it back (Linux's `ndo_stop`/`ndo_open`), so the far
end sees the link go and switching on is a real renegotiation. It runs
from the syscall; a driver that may touch registers only from its poll
queues the request there. Without the op the switch is the flag alone.
**A NEW ONE IS PROVED OFF AND BACK ON, ON THE HARDWARE, FIRST**: the
RTL8153's BMCR power-down left it dead until a replug, so `rtl_usb.c`
has none. `docs/guides/driver-guide.md` has the per-driver detail.

## THERE IS A NETWORK DEVICE CLASS, THE STACK IS IN THE KERNEL, AND THE RECEIVE PATH IS SPLIT ACROSS AN INTERRUPT

`kernel/drivers/net/` is the hardware side and `kernel/net/` is the
protocol side -- Linux's `drivers/net/` vs `net/` split, adapted to this
repo's existing two-layer driver shape (`drivers/ahci.c` +
`drivers/block/block_ahci.c`, so `drivers/virtio/virtio_net.c` +
`drivers/net/net_virtio.c`). The stack never learns what a NIC is; a
driver never learns what a packet means.

- **`struct net_device` IS PLURAL BY CONSTRUCTION, unlike
  `block_device`'s singular active device.** Every entry point takes a
  `struct net_device *` and the L3 configuration is PER DEVICE, so two
  cards on two subnets is the shape it is built for. `ipv4_route()` is
  two rules -- an address inside a device's own subnet goes straight to
  it, anything else goes to that device's gateway -- and the first
  device whose subnet contains the destination wins. The one-card case
  therefore carries a device pointer it could have done without; that is
  the price of not revisiting every signature later, and it was paid
  deliberately.
- **A DRIVER'S INTERRUPT DOES NOTHING BUT COPY.** `net_rx()` is
  interrupt-safe because it only memcpys a frame into a static queue and
  bumps an index; `net_poll()` runs Ethernet/ARP/IP/ICMP from
  `scheduler_idle()` and from the socket syscalls. That is Linux's
  `netif_rx`/NAPI split, and this kernel needs it for a sharper reason
  than Linux does -- `kmalloc` here is not interrupt-safe and the
  filesystem is not re-entrant, so parsing a packet in an ISR is not
  merely rude. `net_poll()` carries a re-entrancy guard for the same
  reason `atac_idle()` does: a ring-3 process is preemptible inside a
  syscall, and two consumers on one head index hand the same frame to
  the stack twice.
- **A DEVICE WITH NO USABLE IRQ LINE SETS `poll` INSTEAD**, drained from
  `net_poll()` -- `input_source.poll`'s shape, and the reason a card the
  chipset routed nowhere still receives.
- **AN UNRESOLVED ADDRESS IS AN ARP CACHE ENTRY, and that is what rate
  limits the requests.** Without it every caller retry emits a fresh
  broadcast: `ping` polling every 10 ms for a second put ONE HUNDRED AND
  FOUR frames on the wire for two pings (measured, which is how it was
  found). Linux calls the same state INCOMPLETE and retransmits about
  once a second. `tools/tests/sweep/net_test.py`'s last phase is the regression
  test.
- **FRAGMENTS ARE REASSEMBLED, AND AN OVER-MTU DATAGRAM IS SPLIT.**
  `ipv4_frag.c` holds at most four datagrams in progress, each a 64 KiB
  buffer and a bitmap of 8-byte blocks, for 30 s; a partial overlap
  drops the whole datagram. DF is never set: there is no Path MTU
  Discovery to make it pay. `docs/decisions.md` has the why.
- **A SOCKET IS A PING SOCKET, NOT A RAW ONE.** `AF_INET` +
  `SOCK_DGRAM` + `IPPROTO_ICMP` is the whole supported set, and THE
  KERNEL OWNS THE ICMP HEADER -- an app sends and receives payload. That
  is Linux's ping-socket shape, and the reason for it here is that a raw
  socket lets a process emit any ICMP type it likes, which Linux gates
  behind `CAP_NET_RAW` and this kernel has no privilege model to gate
  with. The ICMP identifier is the demux key, so two `ping`s can run at
  once without reading each other's replies.
- **`SYS_SENDTO`/`SYS_RECVFROM` TAKE A STRUCT** (`abi/net_abi.h`),
  because the syscall table carries three arguments and these need four
  -- `SYS_MKPART`'s call. **`SYS_RECVFROM` NEVER BLOCKS**: 0 means
  "nothing yet", not end-of-stream, and a caller polls with `SYS_SLEEP`.
  Blocking needs a wait channel per socket, which is a roadmap item.
- **EVERY IPv4 ADDRESS IN THIS API IS HOST BYTE ORDER**, converted only
  at the wire edge -- a deliberate divergence from POSIX's
  `sockaddr_in`. A `uint32_t` IP is the same type in both orders, so a
  missed swap is invisible to the compiler; keeping the conversion in
  one place is what makes it findable.
- **NO DEVICE IS GIVEN AN ADDRESS AT BOOT.** A card comes up
  unconfigured and `/bin/dhcp` -- init's one-shot -- is where an address
  comes from; see the link-local entry below.
- **THE e1000 NEEDED NO FLAG AND THAT IS WHY IT WAS FIRST.** QEMU's
  default `pc` machine attaches an 8086:100E with user networking when
  no `-net`/`-netdev` option is given, so every guest this project has
  ever booted had an unclaimed NIC on the bus. `NET=e1000|virtio|both|
  none` (and `vm.py --net`) names what was already implicit and makes
  the other three expressible. `NET=quiet` is a fifth: a socket netdev
  with no peer, which is a segment where nothing answers -- the only way
  to reach the link-local path, since SLIRP always answers DHCP.

## UDP IS A PORT DEMUX, DHCP AND DNS ARE RING-3 PROGRAMS, AND A NAME IS RESOLVED BY A LIBRARY

The transport layer is `kernel/net/udp.c` and everything built on it is
a `/bin` program. That split is the same one the compositor made: the
kernel owns the mechanism (ports, checksums, demultiplexing) and ring 3
owns the policy (which offer to take, which server to ask, what to do
with the answer).

- **THE UDP CHECKSUM COVERS A HEADER THAT IS NOT ON THE WIRE.** The
  pseudo-header -- source, destination, protocol, UDP length -- is
  reconstructed by both ends and appears in no packet. That is the one
  part of UDP easy to get wrong in a way that still works locally: a
  stack that omits it agrees with itself perfectly and is rejected by
  everything else. `tools/tests/sweep/net_test.py` recomputes it on the host for
  exactly that reason, and `net_checksum_two()` exists so the
  pseudo-header need not be memcpy'd in front of every datagram.
- **A ZERO CHECKSUM MEANS "NOT COMPUTED" AND MUST BE ACCEPTED** (legal
  in IPv4, illegal in IPv6; SLIRP sends it). Transmitting zero is never
  done -- a genuine all-ones sum is written as 0xFFFF, because 0 is the
  one value the field cannot carry.
- **A DATAGRAM FOR AN UNBOUND PORT IS ANSWERED WITH ICMP TYPE 3 CODE
  3**, quoting the offending IP header plus 8 bytes so the sender can
  match the report to its socket. Never for a broadcast (every host on
  the segment would answer one datagram) and never for a datagram whose
  checksum failed (the port it names cannot be trusted). Both exclusions
  are tested, because a stack that reported unconditionally would pass
  the positive check alone.
- **BINDING TAKES A DEVICE AS WELL AS A PORT** -- Linux's
  `SO_BINDTODEVICE`, and not decoration: a DHCP client must broadcast
  from 0.0.0.0 out of a NAMED card before any card has an address to
  route by. A socket bound to one device does not hear another's
  traffic, which is what keeps two clients on two cards from answering
  each other's offers.
- **A BROADCAST IS THE ONE THING AN UNADDRESSED DEVICE MAY SEND**, with
  0.0.0.0 as its source and no ARP at all. That is not a special case
  bolted on for DHCP -- it is the literal state a client is in before it
  has a lease, and `ipv4_output()` says so where it happens.
- **AN UNBOUND SENDER IS GIVEN AN EPHEMERAL PORT ON ITS FIRST SEND**,
  from IANA's 49152-65535 (Linux uses 32768-60999; nothing here wants
  the wider range). That is what lets a client never call bind at all,
  and it is why the DNS and DHCP clients are as short as they are.
- **DHCP AND DNS ARE `/bin` PROGRAMS, AND THE RESOLVER IS A LIBRARY.**
  `/bin/dhcp` applies its lease through `SYS_NET_CONFIG` -- the same
  call `netctl` uses, so there is no privileged path a person could
  not take by hand. Resolution is `userland/libs/net/uresolv.c`, shared by
  `/bin/host` and `/bin/ping`, so a name means the same thing in both.
- **`/etc/resolv.conf` HAS UNIX'S NAME AND THIS REPO'S FORMAT**
  (`nameserver=10.0.2.3`, read by the shared `etc_config` parser). One
  config parser, not two: a second one for a single field is the drift
  nobody looks for.
- **A DNS REPLY IS ATTACKER-SHAPED DATA WITH POINTERS IN IT.** A name
  may end in a pointer to an earlier offset, which lets a reply point a
  name at itself; every walk in `uresolv.c` carries a jump budget and
  every read is bounded by the message length. And EVERY answer is
  examined rather than only the first, because a CNAME answers with the
  alias record *and* the address record -- a parser that reads answer 0
  fails on exactly the names most common on the real internet.
- **A RECEIVE BLOCKS, AND ONE CHANNEL SERVES THE WHOLE STACK.** A
  reader parks on `net_wait_chan()`; the waker is `net_rx()`, in a
  driver's INTERRUPT, which has parsed nothing and cannot know whose
  frame it is -- so it wakes everybody and each woken reader runs
  `net_poll()` ITSELF and looks again. That is what keeps protocol code
  out of interrupt context while still bounding receive latency: the
  stack otherwise runs only from `scheduler_idle()`, which is not
  reached while anything else is runnable, so a reader could sleep
  through a packet that had already arrived.
- **EVERY BLOCK SETS ITS DEADLINE, INCLUDING THE UNBOUNDED ONES.**
  `block_common()` writes `wake_at_ns` on every park, 0 for "no
  deadline". That is not tidiness: slots are RECYCLED, so an inherited
  deadline in the past makes `scheduler_wake_timers()` release a process
  the instant it parks, and once that loop stopped filtering on
  `SCHED_CHAN_TIMER` every blocking wait on the machine became a spin.
  It presented as the ENTIRE GUI suite failing at once, which is at
  least an honest symptom -- the same mistake in a rarer path would not
  have been.
- **THE DEADLINE LIVES ON THE SOCKET, NOT IN THE HANDLER.** A blocking
  syscall here is RE-RUN rather than resumed (`SYS_RETRY`, and a signal
  rewinds it), so a deadline recomputed from `timeout_ms` on each entry
  would restart the clock on every wake and a busy network would make a
  bounded wait unbounded. `scheduler_block_current_until()` is the
  general primitive -- Linux's `schedule_timeout()` -- and
  `scheduler_wake_timers()` now acts on ANY blocked process with a
  deadline rather than only on `SCHED_CHAN_TIMER` sleepers.
- **A TIMED-OUT RECEIVE RETURNS 0, NOT -EAGAIN.** POSIX's `SO_RCVTIMEO`
  fails with EAGAIN; here a datagram socket has no end-of-stream for a
  zero to be confused with, and every call site already tests `n > 0`.
  The timeout is on the CALL rather than the socket because this kernel
  has no `setsockopt` and adding one for a single option is worse --
  `recvmmsg(2)` takes a timeout argument for the same reason.
- **A FRESH fd DESCRIPTION CARRIES NOTHING FROM THE LAST ONE.**
  `fd_desc_alloc()` zeroes the slot. It did not, and `nonblock` survived
  a close: a program that set it handed the flag to the NEXT program's
  socket, whose blocking receive returned 0 at once and lost every
  reply. It reproduced only AFTER something unrelated had run -- the
  worst shape a bug can have -- and `/tests/udp_test` now checks the
  exact sequence.
- **THE LEASE IS NOT RENEWED.** A real limitation rather than an
  oversight: renewal at T1 needs a daemon, and a daemon needs a reason
  to exist beyond one timer.

## NOTHING INVENTS AN ADDRESS: A CARD COMES UP UNCONFIGURED, `/bin/netd` RUNS AT BOOT, AND NO SERVER MEANS LINK-LOCAL

`net_autoconfig()` is gone. It gave the first card 10.0.2.15/24 via
10.0.2.2 at boot -- QEMU's user-networking defaults -- and its own
comment called itself a placeholder for DHCP. `docs/decisions.md` has
why it went; the rule is that the kernel assigns nothing and one ring-3
program is where an address comes from, as on Linux.

- **`/bin/netd` IS WHAT RUNS AT BOOT**, `data/etc/services.d/netd`, no
  `Target=` (the network is not the desktop's). It replaced a `dhcp`
  service that supervised exactly ONE card, so the second card on a
  two-NIC machine held a lease nothing renewed and lost its address at
  whatever hour the server chose. netd holds one per card, and also
  applies the naming rules in `/etc/net.conf` -- see `docs/commands/netd.md`.
- **`/bin/dhcp` IS STILL THE COMMAND**, over the same client
  (`userland/libs/net/udhcp.c`), and is how a card is leased by hand. Running
  it while netd is up means two clients on one port and the second fails
  to bind, which is the honest answer rather than a race.
- **A BARE `dhcp` TAKES EVERY CARD WITHOUT AN ADDRESS**, which is
  dhclient's rule when no interface is named, and says so about the ones
  it leaves alone. Naming a device takes it whatever state it is in,
  which is how a card is re-leased by hand -- and the only spelling that
  can be, now that a boot has already addressed it.
- **NOTHING ANSWERING IS NOT A FAILURE: RFC 3927 LINK-LOCAL.**
  169.254.x.y/16, no gateway, the candidate derived from the MAC so it
  is stable across reboots. Three ARP probes a second apart, up to ten
  candidates, then two announcements. Windows calls this APIPA and
  reaches for it in the same place.
- **`SYS_NET_ARP_PROBE` IS THE WHOLE KERNEL HALF, AND IT DOES NOT
  BLOCK.** `arp_resolve()` was already the probe: it broadcasts a
  request whose sender is the device's own address, which is 0.0.0.0 on
  an unconfigured device -- exactly an ARP Probe -- and asking again
  after the address is applied sends the same frame with the new address
  as its sender, which is exactly an ARP Announcement. The syscall sends
  one request and says whether a reply is cached YET, so the probe count
  and spacing stay in ring 3 rather than compiling an RFC into the
  kernel.
- **THE ADDRESS NOW ARRIVES AFTER THE CONSOLE PROMPT DOES**, about a
  second into the boot. Anything that pings a freshly booted guest has
  to WAIT for it: `tools/tests/sweep/net_test.py`'s `launch()` polls, and the phases
  that did not were failing as `no such device`, which looks nothing
  like what it is.
- **A LINK-LOCAL ADDRESS IS CLAIMED AND NEVER DEFENDED.** The RFC asks a
  host to keep watching for a conflicting ARP afterwards; `arp_input()`
  learns from a conflicting frame without noticing that it conflicts,
  and there is no channel to report one on. Roadmap.

## TCP IS CLIENT-SIDE, REASSEMBLES IN THE RECEIVE BUFFER, AND ITS TIMERS RIDE THE BLOCKING RECEIVE

`kernel/net/tcp.c`. An active open, a byte stream, retransmission, and
an orderly close — what a client needs and no more.

- **A PASSIVE OPEN EXISTS, AND ACCEPT RETURNS A NEW SOCKET.** `listen()`
  needs a BOUND socket -- a port the kernel picked is one no client
  could know to connect to. An arriving SYN gets a connection block of
  its own and is answered with SYN+ACK; the listener is untouched and
  goes on listening. **A half-open connection is never offered to
  `accept()`**: until the third leg arrives it is a connection the
  client has not confirmed.
- **THE FOUR-TUPLE IS MATCHED FIRST AND THE LISTENER ONLY IF NOTHING
  DID.** A listener and every connection it produced share a local port,
  so a lookup that checked the listener first would hand it every
  segment of every live connection. That ordering IS the demultiplexing
  rule.
- **A FULL BACKLOG DROPS THE SYN.** Silence, not a RST: the client's own
  SYN retransmission brings it back when a slot frees, so a momentary
  burst succeeds slightly later instead of failing (Linux's default).
  The backlog is not a separate queue -- a finished connection needs a
  whole block anyway, so the listener's backlog (`listen()`'s argument,
  clamped to `TCP_BACKLOG_MAX`, Linux's SOMAXCONN) counts unaccepted ones.
- **A RST IS VALIDATED BEFORE IT IS BELIEVED.** In SYN_SENT it must
  acknowledge our SYN; afterwards its sequence must be exactly where the
  next byte was expected. Accepting any reset that names the right ports
  is the blind-reset attack RFC 5961 exists for, and the check is two
  comparisons.
- **THE TIMERS RIDE THE BLOCKING RECEIVE.** There is no softirq and no
  kernel thread, so nothing services a connection on its own. A blocked
  reader parks until `net_wait_deadline()` — its own timeout, or TCP's
  next retransmit, whichever is sooner — wakes, runs `tcp_tick()` inside
  `net_poll()`, and parks again. **The honest gap: a connection nobody
  is reading has nobody to wake it**, so its retransmits wait for the
  idle loop. Survivable for a client, and exactly what a server could
  not do.
- **AN OUT-OF-ORDER SEGMENT IS HELD IN `rcv` ITSELF, AT THE OFFSET ITS
  SEQUENCE NUMBER GIVES IT.** The window advertised is the ring's free
  space (`rcv_cap - rcv_len`), so the sequence range the peer may
  send maps ONE-TO-ONE onto the free bytes — a byte the window admits
  always has somewhere to sit, and there is no second queue to size.
  `ofo[]` names the filled ranges and nothing else is stored;
  `ofo_drain()` only moves the boundary between "in order" and "held",
  never payload. **A held range's offset from `rcv_head` is `rcv_len +
  (start - rcv_nxt)`, and BOTH a read and an absorb keep it true** -- a
  read advances `rcv_head` by exactly what it drops from `rcv_len`. Any
  change that moves one without the other delivers the held bytes
  shifted: wrong data, not a wrong length.
- **`rcv` IS A HEAP RING, AND ITS WINDOW IS SCALED WHEN BOTH SYNs SAY
  SO** (RFC 7323). 256 KiB, halved until the heap supplies it, a power
  of two so an offset wraps with a mask. The advertised window rounds
  DOWN to the shift's unit -- it may under-promise, never over -- and a
  SYN's own window is never scaled. No option from the peer means
  neither side shifts, and the window stops at 65535.
- **WHAT WILL NOT FIT IS STILL DROPPED AND RE-ACKED** — a sequence past
  the window, or a `TCP_OFO_MAX`th disjoint range. The acknowledgement
  names `rcv_nxt` either way, which is the only thing this stack can say
  to ask for a hole: there is no SACK, so the peer needs a retransmit
  timeout or three duplicate ACKs to notice.
- **A FIN OVER A HOLE IS REMEMBERED, NOT ACTED ON.** It occupies the
  sequence after the segment's last byte, so `fin_seq`/`fin_seen` park
  it until the stream reaches it. Ending the stream when the FIN arrives
  would report end-of-file in front of data still on its way — a
  truncated download that reads as a short file rather than an error.
- **EVERY TCP ENTRY POINT RUNS UNDER THE PREEMPTION GUARD** --
  `tcp_send`/`recv`/`close`/`connect` from a syscall, `tcp_input`/`tick`
  from another process's `net_poll()`. They share the rings and the
  connection blocks, and `tcp_tick()` FREES an orphan's rings and zeroes
  its block: interleaved with a half-finished call that is a
  use-after-free, not a torn count. It was first found as torn DATA --
  5 corrupt runs in 14 on a 16 MB fetch when only the receive copy was
  guarded -- and then as a divide-by-zero panic, 1 run in 10, when a
  zeroed block's `cwnd` reached congestion avoidance. The public
  functions are thin wrappers over `*_locked()` bodies; a new entry
  point is a new wrapper. Nothing under it may sleep.
- **SEQUENCE COMPARISON IS MODULAR.** `seq_lt()` is a signed difference,
  never a plain `<`: the space wraps, and getting this wrong works
  perfectly until a connection crosses 2^32.
- **A FIN GOES AFTER THE DATA, NEVER BEFORE.** `maybe_send_fin()` waits
  until everything queued is in flight; a FIN sent early ends the stream
  at the wrong place.
- **THE CONNECTION BLOCK OUTLIVES THE SOCKET, AND SOMETHING MUST
  RECLAIM IT.** `close()` still owes the peer a FIN, so the block is
  marked an ORPHAN and released when it reaches CLOSED **or when its
  linger expires** (2 s, not the minutes a real TIME_WAIT takes — there
  are four blocks, and holding one for two minutes because a peer went
  away would exhaust the pool). Without the linger, four dead
  connections hold the pool until reboot; that is how it was found, with
  the seventh KTEST getting -ENOSPC.
- **A RST ANSWERING A SYN IS `ECONNREFUSED`, ANYTHING LATER IS
  `ECONNRESET`.** One says try a different port, the other says try
  again, and a caller acts on them differently — which is the whole
  reason `errno.h` gained both.
- **A CONNECTED STREAM IS A STREAM: `read()` and `write()` work on it**,
  as POSIX guarantees, so code written against descriptors can be handed
  a socket. A `write()` takes what fits in the send ring and, when the
  ring is FULL, parks until an ACK arrives -- POSIX's blocking write;
  `O_NONBLOCK` gets `EAGAIN` instead.
- **THE SENDER IS BOUND BY min(peer window, cwnd)** (RFC 5681): ten
  segments to start, slow start then congestion avoidance, fast
  retransmit on the third duplicate ACK with NewReno's partial-ACK
  resend, and a timeout collapses cwnd to one segment and goes back to
  `snd_una`. A send ring bigger than 4 KiB without this would put a
  whole window on a path that cannot carry it. A DATAGRAM socket still refuses both, because a read that
  cannot say who sent it is not a datagram interface.
- **NO NAGLE, NO DELAYED ACK, NO SACK, NO TIMESTAMPS, AND NO RTT
  ESTIMATE** — a fixed 200 ms floor with exponential backoff. Window
  scaling and congestion control are what is built: without the first
  no window exceeds 64 KiB, and without the second a big window is a
  flood.

## A MACHINE IS REACHABLE OVER THE NETWORK NOW, AND BOTH SERVICES SHIP DISABLED

`/bin/telnetd` (a shell on a pty, run per connection by `inetd`) and
`/bin/tftpd` (RFC 1350 file transfer, both directions) exist so the
BARE-METAL machine can be worked on -- half of `docs/roadmap/bugs.md` is
hardware-only and needed somebody sitting at it. `tools/dev/remote.py` is the
host side. Six things:

- **THE PTY IS THE POINT.** Handing a socket straight to `/bin/tosh`
  works and gives the shell no controlling terminal -- no Ctrl-C, no job
  control, no window size. `telnetd` allocates one and puts the shell on
  it, the same arrangement `userland/apps/apps/terminal/terminal.c` uses, so the
  shell cannot tell a network session from a local one.
- **THE NVT'S CR LF IS THE PTY'S `ONLCR`.** `telnetd` translated a bare
  `\n` itself until the tty grew `oflag` (2026-11-11); now it only
  doubles `0xFF`, and translating again would send `\r\r\n`.
- **THE LINE EDITOR REPAINTS FROM COLUMN 0 ON EVERY KEYSTROKE**, so a
  client that STRIPS carriage returns concatenates forty partial
  repaints into one line of garbage. `\r` is a SEEK and has to be
  replayed as one; `tools/dev/remote.py` does.
- **A SERVICE CAN SHIP TURNED OFF**, which is what
  `/usr/share/services` is: descriptors init never reads, copied into
  `/etc/services.d` by `service enable`. systemd's `/lib` vs `/etc`
  split. Both of these ship there, because each hands the network a
  machine with no users and no passwords.
- **`Exec=` TAKES NO ARGUMENTS; `Args=` DOES.** The descriptor format
  had no way to say them until `inetd -p 23 /bin/telnetd` needed one.
- **TFTP'S REPLY COMES FROM A NEW PORT, AND A STATEFUL FIREWALL EATS
  IT.** That is what `nf_conntrack_tftp` exists for. Measured here: the
  ACKs left the guest and never arrived, and `curl` failed identically.
  `tftpd -1` answers from the request port instead, one transfer at a
  time, and is what the shipped descriptor uses.

## A SEND WINDOW MAY NOT EXCEED THE RECEIVER'S SOCKET QUEUE, OR IT IS SLOWER THAN NO WINDOW

`kernel/net/socket.c` holds `SOCK_RCVBUF` bytes per socket (each
datagram charged its payload and its header), and IPv4 reassembles
`FRAG_SLOTS` fragmented datagrams at once. Anything a sender puts on the
wire beyond that is discarded AT THE DOOR: not lost in the network, not
congestion, just dropped because there is nowhere to put it.

So a protocol window is bounded by the receiver's buffer, and a window
chosen for throughput rather than derived from that buffer makes things
worse. Measured while adding RFC 7440 windowing to `tftpd`: a window of
16 took **611 seconds** for 1 MiB against **21** for plain lock-step,
because every round trip delivered three blocks and retransmitted
thirteen. The symptom is not "a bit slow" -- it is an order of magnitude
backwards, and it looks like a network fault rather than a tuning
mistake.

**Derive the window, or name the constant it depends on.**
`userland/services/tftpd/tftpd.c`'s `WINDOW_MAX` is 3 with a comment naming
`SOCK_RCVBUF` and `FRAG_SLOTS`, because a socket's depth is not something
ring 3 can ask for. If that ever becomes queryable, the constant should be replaced by
the query rather than raised to match.

**And the same bound applies to anything else that sends a burst** --
a future NFS, a TCP window, a bulk USB pipe feeding a socket. The
question to ask before sending N of anything is what happens to N+1.

## A DATAGRAM MAY BE 64 KiB, AND EVERY ONE OF ITS FRAGMENTS MUST ARRIVE

`SYS_NET_MSG_MAX` is 65507 -- the largest IPv4 datagram less its IP and
UDP headers -- and anything past one MTU travels as fragments. **One
lost fragment loses the whole datagram**, and a 64 KiB one is a burst of
45 frames, so every queue on the path has to take that burst:

- **A DRIVER WITH A TRANSMIT RING REAPS ITS COMPLETIONS BEFORE IT SAYS
  `-ENOSPC`.** `net_tx()` waits a few milliseconds on a full ring, and
  on the USB adapters nothing frees a slot during that wait unless the
  transmit op calls `xhci_service()` itself -- a 65507-byte ping from
  the ASUS failed with `no space left` until `rtl_usb.c` did.
- **A RECEIVE RING SMALLER THAN THE BURST DROPS THE TAIL, SILENTLY.**
  `e1000.c` had 32 descriptors and QEMU's SLIRP writes a whole reply at
  once, so pings over ~46000 bytes got no answer with nothing counted
  as dropped. It has 64 now. `net.c`'s `NET_RX_QUEUE` behind it is 256:
  at 64, four scaled TCP windows arriving at once overflowed it 1753
  times in one ten-second speedtest on the ASUS (43 at 256).

Bigger is still not free: a sender choosing a size weighs fewer round
trips against a whole datagram per lost frame. That is why `tftpd`
clamps `blksize` to 8192 rather than 65464, and **clamps and says so in
the reply** -- RFC 2348's OACK names the value actually chosen, which is
what lets a client find out it did not get what it asked for.

## A LEASE IS RENEWED, NOT RE-ASKED, AND A SINGLE SLEEP IS SILENTLY CAPPED

Two rules from one bug, and the second is not about networking at all.

**A RENEWAL AND AN ACQUISITION ARE DIFFERENT MESSAGES.** RFC 2131's
table (4.3.6): RENEWING and REBINDING carry the address in `ciaddr` and
send NEITHER a server-id NOR a requested-IP option, while SELECTING
sends both and leaves `ciaddr` zero. Renewing by calling the
acquisition path sends "I have no address, give me one" -- and a server
that cannot reuse an outstanding lease answers with a DIFFERENT one.
That moved the bare-metal laptop's address `.104 -> .105 -> .106` in
one afternoon, with no reboot. Where it goes matters too: RENEWING is
UNICAST to the leasing server, REBINDING broadcasts.

**T1 AND T2 ARE THE SERVER'S TO STATE** (options 58 and 59, which a
client has to ask for in its parameter list). 1/2 and 7/8 are the
DEFAULTS for when it does not, not the rule.

**MEASURE EVERY DEADLINE FROM THE ACK, NEVER FROM THE LAST ATTEMPT** --
a retry that also pushes expiry back never expires, which is how a
machine keeps an address the server has given away. And **derive the
state from the clock rather than carrying it in a flag**: the first
version tracked `rebinding` through its branches and could not reach
it, because a flat 60-second retry sleep steps over T2. Its own
positive control caught that.

**ONLY EXPIRY SURRENDERS AN ADDRESS.** A failed renewal is a reason to
ask again sooner, not to fall back to link-local -- doing that threw
away a lease with 22 hours left on it.

**AND `SYS_SLEEP_MAX_MS` IS ONE HOUR, ENFORCED SILENTLY.** A longer
`sys_sleep_ms()` returns EARLY rather than failing, so a caller that
needs a real deadline must loop against `sys_monotonic_ns()` rather
than trust one call. This is the root of the bug above: T1 of a
24-hour lease became an hour, and nothing said so.

## A NETWORK CLIENT WAITS FOR CARRIER, AND A CONFIG FILE IS READ WHOLE AT ITS SIZE AND FREED

Two rules from one change, and both bit within an hour of each other.

**Ask nothing on a dead wire.** `/bin/dhcp` polls `QUERY_NETDEV`'s
`link_up` before its DISCOVER, because init starts it ~1.5 s into the
boot and a USB Ethernet PHY does not report link until 4-6 s. Before
that the wait was ACCIDENTAL -- `sendto()` on a down link returns
`EAGAIN`, and the retry loop spent the DISCOVER's own four-second budget
on it -- so the attempt expired at ~5.45 s and the boot lease was a coin
flip. `systemd-networkd`'s `ConfigureWithoutCarrier` defaults to no for
the same reason.

**A driver that cannot report carrier is not "down".** `link_known` 0
means the question cannot be asked, and waiting for an answer that will
never come turns a working card into a timeout. Proceed.

**AND A CONFIG FILE IS READ WHOLE, OR NOT AT ALL.** A `name=value`
document is loaded at its own size (`etc_config_load()`, ring 3's
`uconf_load()`) up to `ETC_CONFIG_FILE_MAX`, a 1 MiB sanity bound; a
file past it is REFUSED and logged once, never read short. It was a
4 KiB array until 2026-10-29, and a long comment on a service
descriptor read SHORT then: init reported `<name> has no Exec=, will
not start it`, which reads as a broken service rather than a long file.

**A LOADED DOCUMENT IS FREED ON EVERY PATH** -- `etc_config_buf_free()`,
safe after a failed load and twice. A load never frees what the buffer
held, so a buffer reused in a loop or a static reloaded later is freed
BEFORE the next load (init's `read_file()`, `wm_geometry.c`'s
`geom_load()`). A rewrite buffer is sized by `etc_config_buf_set_room()`
or made by `etc_config_buf_set_alloc()`, never a guessed constant.

**A REWRITE OF A FILE THAT EXISTS BUT CANNOT BE READ WHOLE REFUSES.**
Only a MISSING (or empty) file starts from an empty document; anything
else would replace the file with the one key being set.

**`tools/checks/check_config_size.py` fails the build** on a shipped
`data/etc/**` file over the bound, so this is a build error with the
size in it rather than a boot-time message about a missing key. It
cannot see files written at RUNTIME; those are refused rather than
truncated, which fails safely but only in the moment.

**Reasoning belongs in the man page; the descriptor is configuration.**

## A CONNECTION IS LOGGED WHERE IT IS OPENED, AND THE NAME COMES FROM THE RESOLVER

`kernel/net/conn_log.c`, read through `QUERY_CONNLOG` by `/bin/netlog`.
128 records in a ring, each carrying the time (UTC and monotonic), the
direction, the protocol, the remote address and port, the local port,
and the pid and name of the process that asked.

**A CONNECTION, NOT A PACKET.** Every real system that logs this makes
the same choice, because a packet log fills faster than anybody reads
it: netfilter's `-m conntrack --ctstate NEW -j LOG`, bcc's `tcpconnect`
hooking `tcp_v4_connect`, and Windows' WFP audit 5156 / Sysmon Event 3
all record the START of a flow. So a TCP open is one record however
many segments follow it, and a UDP or ICMP socket makes one the first
time it sends to a given destination — conntrack's flow.

**THE HOOKS ARE AT THE SOCKET LAYER, NOT AT `ipv4_output()`,** and both
halves of that matter. A retransmit, an ARP retry and datagram number
two are the same connection, and only the socket layer sees them as
one. And `ipv4_output()` is also reached from `net_poll()` on behalf of
whichever process happened to be in a syscall, so a record made there
would name the wrong program — which is why an INBOUND connection is
recorded at `accept()` and not when its SYN arrives.

The per-socket memo that turns a datagram stream into one record is ONE
SLOT (`logged_ip`/`logged_port`), so a socket alternating between two
servers logs each switch. That is the cost of not carrying a table, and
it is stated rather than hidden.

**A GAP IN `seq` IS THE ONLY THING THAT CAN SAY RECORDS WERE LOST.**
The ring overwrites; a reader that only counted would see a full ring
and a quiet network as the same picture.

**AND THE KERNEL NEVER PARSES DNS.** `SYS_NET_RESOLVED` is a resolver
REPORTING what it looked up — `uresolv_lookup()` calls it, so every
name-using program here feeds it — and the kernel keeps a 16-entry
`address → name` cache that a record consults. That is Sysmon's
correlation (its Event 22 gives Event 3 its name) rather than Zeek's
wire snooping, and the reason to prefer it is `ttf.c`'s: a DNS reply is
attacker-shaped data, and there is a parser for it in ring 3 already.
The honest cost is that any process may claim any name for any address,
which there is no privilege model here to gate; the ADDRESS in a record
is unaffected, which is why `netlog` prints the name in brackets after
it and never instead of it.

**What is recorded is `system.conn_log`** — `all` (the default), `tcp`,
or `off` — held as live state and read from `/etc` once at boot, because
it is consulted on every connection and `etc_config_get()` re-reads a
whole file per key.

## A NETWORK INTERFACE IS NAMED BY THE CARD, NOT BY THE SOCKET -- AND RENAMING IS RING 3's

The kernel gives a card ONE name and it is made from the last three
bytes of its MAC: `net-718ebf`. Those three bytes are the part the
vendor assigns per device (the first three name the vendor), so the
name is an identity the card carries with it. Move a USB adapter to a
different port and it is still `net-718ebf`.

**WHERE IT IS PLUGGED IN IS A SEPARATE FIELD** -- `dev->location`,
`"pci3.0"` or `"usb13"`, filled by the driver and printed by `netctl`
as `at pci3.0`. It is never part of the name, because it changes when
somebody moves the card and a name that changes is not an identity.

This is where systemd's predictable names were deliberately NOT
followed. `enp3s0` encodes the socket, so the same adapter in another
port is a different interface -- which is the problem here rather than
the solution, since the machine this OS is tested on has a USB adapter
that gets moved. Linux can afford it because udev also offers `enx<mac>`
and because nothing on a server moves; this has two cards and one of
them is on a cable.

**NOTHING DERIVES A NAME FROM AN INDEX.** It used to be `net` plus the
table index, and both halves of that were hazards rather than
untidiness. Sockets bind to a device by NAME (`socket.c` stores a
string, not a pointer), so a name handed to the next card once the first
went away would silently move a bound socket onto other hardware. And a
replugged adapter came back as a different interface, which is how one
card came to be listed twice.

**A FRIENDLIER NAME IS POLICY AND POLICY IS RING 3's.** `SYS_NET_RENAME`
validates and applies; it has no opinion about what the name should be.
`/bin/netd` reads the rules in `/etc/net.conf` and calls it -- which is
udev renaming what the kernel called `eth0`, and the same split this
project already made for NTP, DHCP and DNS.

**A NAME REACHES A FILENAME AND A SOCKET BINDING.** It ends up in
`/var/lib/netd/dhcp-<name>.lease` and in a socket's device field, so a space, an
`=`, a `/`, an empty name, one over `NET_NAME_MAX` and one another
device already holds are all refused by `net_rename()` rather than by
whichever of those noticed first.

## A NETWORK DEVICE CAN BE REMOVED NOW, AND REMOVAL HAS TO UNDO THREE THINGS

`net_unregister()` exists, and `net` was the last class registry without
one -- `sound_unregister()` and `input_unregister_source()` had had one
since USB hot-plug landed. Until it did, `usb_r8153_unbind()` set a flag
and left the interface listed, with a comment saying netdev.h gave it
nothing to call; an adapter unplugged and plugged back in registered a
SECOND time and `netctl` showed one card twice.

Three things hold a `struct net_device *` and all three must be dealt
with, in this order, before the table forgets it:

  * **frames already in the receive queue** -- marked zero-length and
    skipped by `net_poll()`, rather than parsed against a card that is
    gone. Safe against a concurrent interrupt because the producer only
    ever moves `tail` and these slots are already published;
  * **the ARP cache** (`arp_flush_device()`) -- and this one is not
    tidiness. The driver's struct is static and can be registered
    again, so a stale entry would be MATCHED by the same adapter
    replugged onto a DIFFERENT network, and its first frame sent to a
    MAC that is not there;
  * **`lsdrv`** -- `driver_unbound()`, the inverse `driver_bound()`
    never had. Without it the driver still names hardware that is gone,
    which is how `r8153  net  net1 net2` was reported.

The device's own address and link state are cleared too: a card that
comes back must not come back holding a lease on a network it may no
longer be attached to. The STORAGE is never freed -- it is static
driver state -- which is exactly what lets the same struct register
again when the hardware returns.

## THERE IS A NETWORK DAEMON, IT OWNS NAMING AND ADDRESSES, AND ITS RULES ARE A FILE

`/bin/netd`, started by init from `/etc/services.d/netd`. It replaced
the `dhcp` service outright.

**IT EXISTS BECAUSE TWO JOBS HAD NO OWNER.** Naming was the kernel's,
which made an interface name a kernel policy nobody could change without
a rebuild. And `dhcp -k` supervised exactly ONE card -- its own comment
said "no machine here has ever held two leases at once", which stopped
being true the day the laptop gained a second NIC -- so the second
card's lease was renewed by nothing and its address expired at whatever
hour the server chose.

**THE RULES ARE `/etc/net.conf`, READ IN RING 3.** `scheme` (mac |
location | driver | kernel) and `prefix` build a name for a card the
file does not name; a SECTION keyed by MAC, by location or by driver
describes one explicitly, most specific first, and carries that card's
`name` and its own `dhcp`. It was a flat line per card until config
files gained sections (`docs/decisions/storage.md`), which capped a card
at exactly one fact; the flat form is still read. The kernel only validates and
applies through `SYS_NET_RENAME` and has no opinion about what a name
should be -- udev renaming what Linux called `eth0`, and the same split
already made for NTP, DHCP and DNS.

**ONE PROCESS, N CARDS, NO THREADS.** `udhcp_step()` advances one
interface and returns when it wants to be called again, so the loop
sleeps until the earliest deadline across every card. A process per card
would need its own supervision each, and a card with no cable would
still hold a ten-second carrier wait somebody was queued behind.

**IT POLLS CARRIER RATHER THAN WAITING ON IT.** `/bin/dhcp` waits ten
seconds for the wire, which is right for a command typed at a prompt and
wrong here for exactly that reason. netd does not step a card whose
driver reports the link down; a driver that cannot report carrier is not
"down" and is stepped normally.

**AND THE CLIENT IS A LIBRARY, NOT A SECOND COPY.**
`userland/libs/net/udhcp.c` serves both netd and `/bin/dhcp`, the same
one-implementation-two-front-ends shape as `klineedit`, `geom` and
`ansi`. Running both at once means two clients on one port and the
second fails to bind, which is the honest answer rather than a race.

## HTTPS IS TWO LIBRARIES, AND NEITHER MAY LIVE IN `userland/libs/`

`/lib/libhttp.so` (`<uhttp.h>`) is the HTTP client; `/lib/libssl.so`
(`<utls.h>`, mbedTLS) is the TLS transport under it when the scheme is
https. A program opts in with `ULIB_SO_<name>` in the Makefile, or a
program with a `component.mk` (GUI app, service, multi-file command)
with `ULIBS =` there.

- **A `userland/libs/` DIRECTORY IS GLOBBED INTO ITS LIBRARY, WHICH
  NEARLY EVERY PROGRAM LINKS.** Putting either there would put mbedTLS
  behind every program that loads it, `init` included. A shared library's
  implementation goes in `userland/dynlib/`; the mbedTLS-specific half
  goes in `userland/third_party/mbedtls/glue/`, on the far side of the
  directory boundary from the vendored tree.
- **`<utls.h>` NAMES NO ENGINE AND `<uhttp.h>` NAMES NO CIPHER.**
  Swapping the TLS implementation is a backend change rather than a
  change to every caller. BearSSL was measured against mbedTLS before
  this was written, and lost on maintenance rather than fit -- which can
  change.
- **THE CERTIFICATE IS VERIFIED BY DEFAULT, AND AN EMPTY TRUST STORE IS
  A DIFFERENT ANSWER FROM A FAILED ONE.** `/etc/ssl/certs` is empty on a
  default build, so `https://` refuses by name; `make iso EXTRAS=1`
  stages Mozilla's bundle. "No trust anchors" and "not signed by a
  trusted CA" send you to different places and are worded differently on
  purpose.
- **A TLS FETCH REFUSES ON WEAK RANDOMNESS.** The grade comes from
  `QUERY_RANDOM`, not from `SYS_GETRANDOM`, which deliberately does not
  report one. Under QEMU without virtio-rng the source is TSC jitter and
  every https fetch refuses until `--weak-entropy`. See
  `docs/decisions.md`.
- **A URL WITH NO SCHEME IS TRIED AS https FIRST, AND FALLS BACK ONLY ON
  A REFUSED CONNECTION.** `wget example.com` upgrades the way a browser
  does with a typed address; GNU wget and curl both default to
  plaintext. The fallback fires ONLY when port 443 does not answer --
  never on a certificate or handshake failure, and never on the entropy
  refusal, because falling back there converts "this server's identity
  is wrong" into "let us use plaintext instead". It is ANNOUNCED, since
  a downgrade nobody asked for should not be silent. An explicit port
  cancels the guess unless it is 443, which is also Chrome's rule.
- **A STREAM READ RETURNS AT MOST `SYS_NET_STREAM_READ_MAX` BYTES**
  whatever buffer it is handed, so a 16 KiB TLS record arrives over a
  dozen reads and the blank line ending HTTP headers can straddle any
  two of them. `uhttp.c` carries a three-byte tail across reads for
  exactly that.
- **A `.so` COSTS FOUR `MMAP_MAX_REGIONS` SLOTS**, one per `PT_LOAD`, so
  that ceiling is mostly a program's DT_NEEDED list rather than a count
  of its `mmap()` calls. Exhausting it fails in the loader on the LAST
  library, naming the one that ran out rather than the one that filled
  it.

## A CARD CAN BE SWITCHED OFF (`admin_down`), AND NETD IS ASKED OVER ITS CHANNEL

- **`admin_down` is a decision, `link_up` a fact** -- Linux's IFF_UP
  beside carrier. Only `SYS_NET_CONFIG`'s `NET_IFC_DOWN`/`UP` set it,
  never a driver. Down, `net_tx()` returns `-ENETDOWN`, `net_rx()` drops
  WITHOUT counting, and `ipv4_route()` skips the card. A new path
  that picks a device must skip it too.
- **Ask netd through `net/unetctl.h`** (`netctl` does), never by
  restarting it: a restart loses every card's lease. The reply is
  "accepted"; the outcome is read off the card.
