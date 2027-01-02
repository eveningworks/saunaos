#ifndef KERNEL_NET_H
#define KERNEL_NET_H

#include <stdint.h>
#include "netdev.h"
#include "net_abi.h"   // the ephemeral range, and the syscall structs

// The protocol stack: Ethernet, ARP, IPv4, ICMP, UDP, TCP. It sits
// ABOVE the net_device class and never touches hardware -- one layer
// per file in kernel/net/, the split Linux makes between net/ and
// drivers/net/.
//
// WHAT THIS DELIBERATELY IS NOT. No IP options on transmit, no Path
// MTU Discovery, no routing table beyond "on my subnet, or via the
// gateway", no IPv6, no multicast beyond broadcast ARP. Each of those
// is a roadmap item, and each would be a file beside these rather than
// a change to them.
//
// ADDRESSES ARE HOST BYTE ORDER EVERYWHERE IN THIS API, and are
// converted at the wire edge by the ntoh/hton helpers below. The trap
// this avoids is the usual one: a uint32_t IP is the same type in both
// orders, so a missed conversion is invisible to the compiler and
// shows up as a packet nobody answers.

// --- byte order -------------------------------------------------------
// x86-64 is little-endian and the wire is big-endian, so these are
// real swaps rather than the no-ops they are on a big-endian host.
static inline uint16_t net_htons(uint16_t v) { return (uint16_t)((v << 8) | (v >> 8)); }
static inline uint16_t net_ntohs(uint16_t v) { return net_htons(v); }
static inline uint32_t net_htonl(uint32_t v) {
    return ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) |
           ((v & 0x00FF0000u) >> 8)  | ((v & 0xFF000000u) >> 24);
}
static inline uint32_t net_ntohl(uint32_t v) { return net_htonl(v); }

#define NET_IPV4(a, b, c, d) \
    (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))

// --- Ethernet (eth.c) -------------------------------------------------

#define ETH_HDR_LEN     14
#define ETH_TYPE_IPV4   0x0800
#define ETH_TYPE_ARP    0x0806

extern const uint8_t ETH_BROADCAST[NET_MAC_LEN];

// One received frame, from net_poll(). Not from an interrupt.
void eth_input(struct net_device *dev, const uint8_t *frame, uint32_t len);

// Build a frame around `payload` and transmit it. The payload is
// copied into a static scratch frame, which is what keeps every layer
// above from needing to reserve header room in its own buffer -- safe
// only because nothing here runs from an interrupt or preempts.
int eth_output(struct net_device *dev, const uint8_t dst_mac[NET_MAC_LEN],
               uint16_t ethertype, const void *payload, uint32_t len);

// --- ARP (arp.c) ------------------------------------------------------

void arp_input(struct net_device *dev, const uint8_t *pkt, uint32_t len);

// Look `ip` up in the cache. Returns 1 with `out_mac` filled, 0 having
// SENT a request -- an unresolved address is not an error, it is the
// first half of a resolution the caller retries -- or -EHOSTUNREACH once
// nobody has answered several. NOT A BOOLEAN. An old entry is used and
// checked at the same time (arp.c).
int arp_resolve(struct net_device *dev, uint32_t ip, uint8_t out_mac[NET_MAC_LEN]);

// Cache contents, for `arp` and the KTESTs. `index` walks every entry,
// the unanswered ones too (`mac` is then zero).
struct arp_entry_view {
    uint32_t ip;
    uint8_t mac[NET_MAC_LEN];
    char dev[NET_NAME_MAX];
    int state;         // QUERY_ARP_*
    int checking;      // known, old, and asked about right now
    uint64_t age_ns;   // since it was confirmed, or since it was last asked for
};
int arp_cache_count(void);
int arp_cache_at(int index, struct arp_entry_view *out);
void arp_cache_flush(void);
// Forget one: 1, or 0 when there was none. The next sender asks again.
int arp_forget(struct net_device *dev, uint32_t ip);
// KTEST: this entry was confirmed, and last asked for, `ns` earlier.
void arp_test_age(struct net_device *dev, uint32_t ip, uint64_t ns);

// One device's entries, for net_unregister() -- see arp.c.
void arp_flush_device(const struct net_device *dev);

// --- the loopback (loopback.c) -----------------------------------------
// The device that carries what this machine sends to itself. Not in
// net_device_at()'s table: it is no card.
struct net_device *net_loopback(void);
int net_addr_is_loopback(uint32_t ip);   // 127.0.0.0/8
int net_addr_is_local(uint32_t ip);      // that, or a card of ours holds it
// Deliver up to `budget` queued frames; how many it did. net_poll()'s.
int net_loopback_poll(int budget);
int net_loopback_pending(void);

// --- IPv4 (ipv4.c) ----------------------------------------------------

#define IP_PROTO_ICMP 1
#define IP_PROTO_TCP  6
#define IP_PROTO_UDP  17

// The IPv4 broadcast address, which routing and ARP both special-case:
// it is delivered to the Ethernet broadcast address with no resolution,
// and it is the only destination a device with NO address of its own
// may send to -- which is exactly the state a DHCP client starts in.
#define IP_BROADCAST 0xFFFFFFFFu

// The largest datagram the 16-bit total length can describe, header
// included. Output fragments anything over the MTU up to this.
#define IP_DATAGRAM_MAX 65535
#define IP_FLAG_MF      0x2000
#define IP_FRAG_MASK    0x1FFF   // the offset, in 8-byte blocks

void ipv4_input(struct net_device *dev, const uint8_t *pkt, uint32_t len);

// One whole, validated datagram to its protocol -- what ipv4_input()
// does with an unfragmented one and reassembly with a completed one.
void ipv4_deliver(struct net_device *dev, const uint8_t *pkt,
                  uint32_t ihl, uint32_t total);

// --- IPv4 reassembly (ipv4_frag.c) -------------------------------------

// One fragment, already checked for checksum and address. `now_ns` is
// a parameter so a KTEST can age a datagram without waiting.
void ipv4_frag_input(struct net_device *dev, const uint8_t *pkt,
                     uint32_t ihl, uint32_t total, uint64_t now_ns);
// Drop what has waited too long, reporting ICMP Time Exceeded where
// fragment zero arrived. From net_poll().
void ipv4_frag_expire(uint64_t now_ns);
// Datagrams in progress, and forgetting them all -- for the KTESTs.
int ipv4_frag_pending(void);
void ipv4_frag_flush(void);
// Forget every datagram `dev` started: a slot keeps the device for its
// timeout report, and the device is going away (net_unregister()).
void ipv4_frag_flush_device(const struct net_device *dev);

// Route, resolve and transmit one datagram. Returns 0, or a negative
// errno -- notably -EAGAIN when the next hop's MAC is not cached yet,
// which is a RETRY rather than a failure (the ARP request is already
// on the wire by then), and -EHOSTUNREACH when nobody answers for it. `src_ip` 0 is the sending card's own address;
// any other is kept as given, and picks the card when `dev` is NULL.
int ipv4_output(struct net_device *dev, uint32_t src_ip, uint32_t dst_ip, uint8_t proto,
                const void *payload, uint32_t len);

// Which device reaches `dst`, and through which next-hop IP. An address
// of our own is reached through the loopback.
struct net_device *ipv4_route(uint32_t dst, uint32_t *out_next_hop);
// The same for a sender whose address is already settled: the card that
// holds `src` if it can reach `dst`, else ipv4_route()'s answer. `src` 0
// is ipv4_route(). NULL for a 127.x source and somebody else's address.
struct net_device *ipv4_route_from(uint32_t src, uint32_t dst, uint32_t *out_next_hop);

// The address a sender that named none has when it writes to `dst` by
// `dev`: the card's own, or on the loopback the one being written to.
uint32_t ipv4_source(const struct net_device *dev, uint32_t dst);

// The one's-complement sum every header here carries.
uint16_t net_checksum(const void *data, uint32_t len);

// The same sum over two buffers, as if they were concatenated. UDP
// needs it: its checksum covers a 12-byte PSEUDO-HEADER that appears
// nowhere in the packet, and copying the datagram just to prepend it
// would be a memcpy per datagram to avoid one function.
uint16_t net_checksum_two(const void *a, uint32_t a_len,
                          const void *b, uint32_t b_len);

// --- ICMP (icmp.c) ----------------------------------------------------

#define ICMP_ECHO_REPLY       0
#define ICMP_DEST_UNREACHABLE 3
#define ICMP_ECHO_REQUEST     8
#define ICMP_TIME_EXCEEDED    11
#define ICMP_PARAM_PROBLEM    12
#define ICMP_CODE_PORT        3   // with DEST_UNREACHABLE
#define ICMP_CODE_REASSEMBLY  1   // with TIME_EXCEEDED

// `dst_ip` is the address of ours it was sent to, which answers.
void icmp_input(struct net_device *dev, uint32_t src_ip, uint32_t dst_ip,
                const uint8_t *pkt, uint32_t len);

// An error report to `dst_ip` -- port unreachable, reassembly timed
// out. Takes the offending IPv4 datagram (or as much as is held),
// because what it must quote back is that header plus the first 8 bytes
// after it, and only a caller holding the header knows how long it was.
void icmp_send_error(struct net_device *dev, uint32_t dst_ip, uint8_t type,
                     uint8_t code, const uint8_t *ip_datagram, uint32_t ip_len);

// A report that ARRIVED, read: which packet of ours it is about -- ours
// is the `local` end -- and what it says. To tcp_unreachable() or
// net_sock_unreachable(), which find whose packet it was.
struct net_unreach {
    uint8_t  proto;                    // IP_PROTO_*
    uint32_t local_ip, remote_ip;
    uint16_t local_port, remote_port;  // ICMP: the echo's identifier, its sequence
    uint32_t seq;                      // TCP's
    int      err;                      // a positive errno
    uint32_t by;                       // who reported it
    uint16_t what;                     // its ICMP type << 8 | code
};

// --- UDP (udp.c) ------------------------------------------------------

// One datagram's payload: the largest IPv4 datagram, less the IP and
// UDP headers. Anything over the MTU leaves in fragments.
#define NET_UDP_MAX (IP_DATAGRAM_MAX - 20 - 8)

// Returns 1 when a socket took the datagram and 0 when no port
// matched. The CALLER answers the miss, because the port-unreachable
// report has to quote the IPv4 header and this layer never saw it.
int udp_input(struct net_device *dev, uint32_t src_ip, uint32_t dst_ip,
              const uint8_t *pkt, uint32_t len);

// `dev` NULL routes by destination; naming one sends out that card
// regardless, which is what a broadcast from an unaddressed device
// needs -- except to an address of ours, which no card reaches. `src_ip` as ipv4_output()'s. Returns 0, or a negative errno
// (-EAGAIN while ARP resolves).
int udp_output(struct net_device *dev, uint32_t src_ip, uint16_t src_port,
               uint32_t dst_ip, uint16_t dst_port, const void *payload, uint32_t len);

// --- TCP (tcp.c) ------------------------------------------------------
//
// Client side only: an active open, an in-order byte stream, and
// retransmission. See tcp.c for what it deliberately is not.

#define TCP_STATE_CLOSED      0
#define TCP_STATE_SYN_SENT    1
#define TCP_STATE_ESTABLISHED 2
#define TCP_STATE_FIN_WAIT_1  3
#define TCP_STATE_FIN_WAIT_2  4
#define TCP_STATE_CLOSE_WAIT  5
#define TCP_STATE_LAST_ACK    6
#define TCP_STATE_LISTEN      7
#define TCP_STATE_SYN_RCVD    8

// A connection block, or -errno. `local_ip` 0 is any address: a listener
// takes them all, a connect() takes its route's.
int  tcp_open(uint32_t local_ip, uint16_t local_port);
int  tcp_blocks_in_use(void);             // live connection blocks -- for tests
uint32_t tcp_out_rsts(void);              // resets sent (Linux's TcpOutRsts) -- for tests
// RFC 9293's segment acceptability, pure -- exported for the KTESTs.
int  tcp_seg_acceptable(uint32_t seq, uint32_t len, uint32_t rcv_nxt, uint32_t wnd);
void tcp_release(int idx);
int  tcp_state(int idx);
int  tcp_connected(int idx);   // the handshake finished, whatever came after
int  tcp_error(int idx);   // why it ended, -errno, or 0
// An ICMP report about a segment. It ends a handshake; an established
// connection carries on and remembers it, for when its retries run out.
void tcp_unreachable(const struct net_unreach *u);
int  tcp_connect(int idx, uint32_t ip, uint16_t port);   // starts the handshake

// The passive open. tcp_listen() turns a block into a listener; an
// arriving SYN gets a block of its own, and tcp_accept() hands over the
// first one that finished its handshake (or -EAGAIN while none has).
// How many finished-but-unaccepted connections a listener may hold is
// listen()'s backlog, clamped to [1, TCP_BACKLOG_MAX] -- Linux's
// SOMAXCONN default. Past it the next client is dropped, not refused.
#define TCP_BACKLOG_MAX 128

// Disjoint ranges a connection holds ahead of rcv_nxt. A segment that
// would need one more is dropped and re-acked -- legal, the peer still
// has it. Public because a test fills the list to prove that.
#define TCP_OFO_MAX 16

// Keepalive, as the NET_OPT_KEEP* options say it (abi/net_abi.h).
struct tcp_keepalive {
    int on;
    int idle_s, intvl_s, cnt;
};
// Starts, stops or re-times it: the idle time counts from now.
void tcp_set_keepalive(int idx, const struct tcp_keepalive *ka);

// For the KTESTs: what a peer would know, and the keepalive's state --
// and time passing, by bringing its next probe that much nearer.
struct tcp_test_view { uint32_t snd_nxt, rcv_nxt; int ka_armed, ka_probes, linger_long, soft_err; };
void tcp_test_view(int idx, struct tcp_test_view *out);
void tcp_test_age_keepalive(int idx, uint64_t ns);
void tcp_test_age_rto(int idx, uint64_t ns);   // its retransmission, likewise

int  tcp_listen(int idx, int backlog);
int  tcp_accept(int idx);
void tcp_peer(int idx, uint32_t *out_ip, uint16_t *out_port);
// Bytes accepted into the send buffer, or -errno (-EAGAIN when it is
// full). Nothing here blocks; the syscall layer does the waiting.
int  tcp_send(int idx, const void *buf, uint32_t len);
// Bytes taken, 0 at END OF STREAM (the peer sent FIN), or -errno --
// -EAGAIN meaning "nothing yet", which is what a caller waits on.
int  tcp_recv(int idx, void *buf, uint32_t cap);
void tcp_close(int idx);

// Retransmission and anything ARP deferred. Called from net_poll().
void tcp_tick(void);

// The earliest retransmit deadline across all connections, so a blocked
// reader can park until then -- which is what drives TCP's timers in a
// kernel with no softirq. 0 when nothing is outstanding.
uint64_t tcp_next_deadline(void);

// Returns 1 if a connection took the segment, 0 if none matched.
int tcp_input(struct net_device *dev, uint32_t src_ip, uint32_t dst_ip,
              const uint8_t *pkt, uint32_t len);

// --- sockets (socket.c) ----------------------------------------------
//
// The kernel half of SYS_SOCKET/SYS_SENDTO/SYS_RECVFROM. A socket here
// is an index into a small table, not a pointer -- the fd table stores
// the index, so a stale fd cannot dereference anything.

#define NET_AF_INET     2
#define NET_SOCK_DGRAM  2
#define NET_SOCK_STREAM 1

// Ephemeral ports live in abi/net_abi.h: a caller sees the number
// SYS_BIND hands back, so the range is part of the contract.

int net_sock_open(int domain, int type, int protocol);   // >= 0, or -errno
void net_sock_close(int sock);

// Give the socket a local port, a local address and optionally ONE
// device (Linux's SO_BINDTODEVICE, which is what a DHCP client needs:
// it must broadcast out of a named card before any card has an
// address). A port of 0 asks the kernel to pick an ephemeral one; a
// NULL or empty `dev` means any. -EBUSY if the port is taken,
// -EADDRNOTAVAIL if no card holds `addr`.
int net_sock_bind(int sock, uint32_t addr, uint16_t port, const char *dev);

// Stream sockets. connect() STARTS the handshake and returns at once;
// net_sock_connect_state() says where it got to, so the waiting is the
// syscall layer's as it is for a receive.
int net_sock_is_stream(int sock);
//
// A UDP socket's connect() names its peer and sends nothing: from then on
// it hears that peer alone, may send without an address, and is told of
// network errors. 0 and 0 undo it.
int net_sock_connect(int sock, uint32_t ip, uint16_t port);
int net_sock_connect_state(int sock);   // 0, -EAGAIN, or the failure
int net_sock_has_peer(int sock);        // a UDP socket that is connected
// An ICMP report about a datagram: kept for the socket's next receive, or
// a connected one's next send, whichever comes first, and told once.
void net_sock_unreachable(const struct net_unreach *u);
int net_sock_listen(int sock, int backlog);   // the socket must be bound first
int net_sock_accept(int sock);          // a NEW socket index, or -EAGAIN
void net_sock_peer(int sock, uint32_t *out_ip, uint16_t *out_port);
// NET_OPT_*: 0 and the value (>= 0), or -errno.
int net_sock_setopt(int sock, int opt, int value);
int net_sock_getopt(int sock, int opt);
int net_sock_stream_send(int sock, const void *buf, uint32_t len);
int net_sock_stream_recv(int sock, void *buf, uint32_t cap);

// `src_ip` names the address of ours it leaves from, for this send alone;
// 0 is the socket's own, else the route's. -EADDRNOTAVAIL if no card holds it.
// `dst_ip` 0 is the connected peer; -EDESTADDRREQ when there is none.
int net_sock_sendto(int sock, uint32_t src_ip, uint32_t dst_ip, uint16_t dst_port,
                    const void *buf, uint32_t len);
// Returns bytes copied, -EAGAIN when nothing is queued, or -errno.
// `out_src`/`out_port` are the sender's; `out_local` is the address of
// ours it wrote to (0 for ICMP). For a network error somebody reported
// (net_sock_unreachable()) they are the reporter and its type << 8 | code. THIS CALL NEVER BLOCKS -- the
// waiting is the syscall layer's, because only it holds the trapframe a
// block needs. See sys_recvfrom().
int net_sock_recvfrom(int sock, void *buf, uint32_t cap,
                      uint32_t *out_src, uint16_t *out_port, uint32_t *out_local);

// The absolute deadline a blocked receive on this socket is working to,
// in clocksource_now_ns() terms; 0 when none is set. It lives on the
// SOCKET rather than in the handler because a blocking syscall is
// RE-RUN when it wakes (SYS_RETRY, and a signal rewinds it too) -- a
// deadline held in a local would restart on every wake, so a receive
// interrupted repeatedly would never time out.
uint64_t net_sock_deadline(int sock);
void net_sock_set_deadline(int sock, uint64_t ns);

// The instant a blocked wait should actually be released: the caller's
// own deadline, or TCP's next retransmit, whichever is SOONER. This is
// what makes "the timers ride the receive" true -- a process waiting
// for data wakes in time to retransmit, does it inside net_poll(), and
// parks again.
uint64_t net_wait_deadline(uint64_t caller_deadline);

// ICMP delivers an echo reply here; returns 1 if a socket wanted it.
int net_sock_deliver(uint8_t proto, uint32_t src_ip, const uint8_t *data, uint32_t len);

// UDP delivers here. Returns 1 if a socket took it, 0 if no port
// matched -- which is what makes the port-unreachable reply possible.
int net_sock_deliver_udp(struct net_device *dev, uint32_t src_ip, uint16_t src_port,
                         uint32_t dst_ip, uint16_t dst_port, const uint8_t *data, uint32_t len);

#endif
