// The socket table behind SYS_SOCKET/SYS_BIND/SYS_SENDTO/SYS_RECVFROM.
//
// TWO PROTOCOLS, AND THEY DEMULTIPLEX DIFFERENTLY. UDP is demuxed on a
// PORT, which is what ports are for. ICMP has no ports, so the echo
// IDENTIFIER stands in as one -- the kernel assigns it, remembers it,
// and matches replies against it, which is what lets two `ping`s run at
// once. One table serves both because the difference is one field's
// meaning, not a different object.
//
// AN ICMP SOCKET IS A PING SOCKET, NOT A RAW ONE: the kernel owns the
// header, an app sends and receives payload. That is Linux's
// IPPROTO_ICMP datagram socket, and the reason for it here is that a
// raw socket lets a process emit any ICMP type it likes -- which Linux
// gates behind CAP_NET_RAW and this kernel has no privilege model to
// gate with. A UDP socket is an ordinary one: the app owns the payload
// and the kernel owns only the header it must own.
//
// A SOCKET IS AN INDEX, NOT A POINTER. The fd table stores the index,
// so a stale or forged fd cannot dereference anything -- the same
// reason pipe and pty fds store one.
#include "net.h"
#include "netdev.h"
#include "conn_log.h"
#include "string.h"
#include "errno.h"
#include "heap.h"
#include "scheduler.h"   // the queue's preemption guard
#include "kslots.h"
#include "krandom.h"

#define SOCK_MSG_MAX  SYS_NET_MSG_MAX
// Bytes a socket may hold queued -- Linux's SO_RCVBUF, and the queue's
// ONLY bound: each datagram is charged its payload plus its header, as
// Linux charges an skb's truesize, so a flood of empty ones is bounded
// too. The FIRST datagram into an empty queue is always taken, so one
// maximal datagram fits whatever this says.
#define SOCK_RCVBUF   (64u * 1024u)

// ICMP identifiers start high enough to be recognisable in a packet
// capture and low enough to stay clear of anything a real host uses.
#define SOCK_ID_BASE  0x7001

// One queued datagram: this header and its payload in ONE allocation,
// freed when read or closed.
struct sock_msg {
    struct sock_msg *next;
    uint32_t src;
    uint32_t local;   // ours: the address an answer should come from
    uint16_t port;    // UDP: the sender's. Zero for ICMP.
    uint32_t len;
    uint8_t data[];
};

struct socket {
    uint8_t proto;          // IP_PROTO_ICMP or IP_PROTO_UDP
    uint16_t id;            // ICMP: the echo identifier
    uint16_t seq;           // ICMP: the last sequence actually sent
    int tcp;                // a stream socket's connection block, else -1
    uint64_t deadline_ns;   // a blocked receive's ceiling; 0 = none
    struct tcp_keepalive ka; // a stream's; kept here so it may be set before connect()
    uint32_t local_addr;    // what bind() was given; 0 means any
    uint16_t local_port;    // 0 means unbound
    uint32_t peer_ip;       // UDP: what connect() named, 0 when it has not; ICMP: last asked
    uint16_t peer_port;
    // A network error not told yet: an errno, who reported it, and its
    // ICMP type << 8 | code. ONE, not Linux's queue: the last is what a
    // program acts on.
    int      err;
    uint32_t err_by;
    uint16_t err_what;
    // The destination this socket last made a connection-log record
    // for. ONE SLOT, not a set: it turns a datagram stream into one
    // record per destination, which is what makes a UDP flow look like
    // a connection. A socket alternating between two servers logs each
    // switch, and that is the honest cost of not carrying a table.
    uint32_t logged_ip;
    uint16_t logged_port;
    char dev[NET_NAME_MAX]; // bound device, empty for any
    struct sock_msg *head, *tail;   // oldest first; head NULL means empty
    uint32_t queued;  // bytes charged for the queue, against SOCK_RCVBUF
};

// GROWN ON DEMAND (kslots.h). A closed socket's memory stays valid, so
// net_poll() preempted while delivering to one reads a dead socket, not
// freed memory -- the property the fixed table had for free.
static struct kslots g_socks = KSLOTS_INIT(sizeof(struct socket));
static uint16_t g_next_ephemeral;   // 0 until the first ephemeral_port() picks a start

struct icmp_echo {
    uint8_t type, code;
    uint16_t checksum;
    uint16_t id, seq;
} __attribute__((packed));

static struct socket *sock_at(int sock) {
    return kslots_at(&g_socks, sock);
}

static uint32_t msg_charge(uint32_t len) { return len + (uint32_t)sizeof(struct sock_msg); }

// One datagram onto a socket's queue. Full means the NEW one is
// dropped, never the oldest: a queue that discards what it already
// accepted turns a burst into a silent reorder.
//
// Under the preemption guard, as its reader is: net_poll() pushes while
// a preempted recvfrom() may be half way through a pop, and the list and
// `queued` are shared between them. kmalloc is safe under it: the heap's
// lock is a spinlock taken with interrupts off.
static int queue_push(struct socket *s, uint32_t src, uint16_t port, uint32_t local,
                      const uint8_t *data, uint32_t len) {
    if (len > SOCK_MSG_MAX) return 0;
    scheduler_preempt_disable();
    int full = s->head && s->queued + msg_charge(len) > SOCK_RCVBUF;
    struct sock_msg *m = full ? 0 : kmalloc(sizeof *m + (len ? len : 1));
    if (m) {
        m->next = 0;
        m->src = src;
        m->local = local;
        m->port = port;
        m->len = len;
        if (len) k_memcpy(m->data, data, len);
        if (s->tail) s->tail->next = m;
        else s->head = m;
        s->tail = m;
        s->queued += msg_charge(len);
    }
    scheduler_preempt_enable();
    return m != 0;
}

// The oldest datagram off the queue, copied out and freed: its length,
// which may be 0 -- an empty datagram is one -- or -EAGAIN when empty.
static int queue_pop(struct socket *s, void *buf, uint32_t cap,
                     uint32_t *out_src, uint16_t *out_port, uint32_t *out_local) {
    scheduler_preempt_disable();
    struct sock_msg *m = s->head;
    if (!m) { scheduler_preempt_enable(); return -EAGAIN; }
    uint32_t n = m->len < cap ? m->len : cap;
    if (buf && n) k_memcpy(buf, m->data, n);
    if (out_src) *out_src = m->src;
    if (out_port) *out_port = m->port;
    if (out_local) *out_local = m->local;
    s->head = m->next;
    if (!s->head) s->tail = 0;
    s->queued -= msg_charge(m->len);
    kfree(m);
    scheduler_preempt_enable();
    return (int)n;
}

// The pending network error, told once: an errno, or 0. Guarded as the
// queue is, and for the same reason.
static int take_error(struct socket *s, uint32_t *out_by, uint16_t *out_what) {
    scheduler_preempt_disable();
    int err = s->err;
    if (err && out_by) *out_by = s->err_by;
    if (err && out_what) *out_what = s->err_what;
    s->err = 0;
    scheduler_preempt_enable();
    return err;
}

static void queue_drain(struct socket *s) {
    while (s->head) queue_pop(s, 0, 0, 0, 0, 0);
}

// A port is taken per PROTOCOL: UDP 80 and TCP 80 are different ports,
// as they are everywhere. An ICMP socket has no port at all and is
// skipped rather than compared.
static int port_taken(uint8_t proto, uint16_t port, int except) {
    for (int i = 0; i < kslots_cap(&g_socks); i++) {
        struct socket *s = sock_at(i);
        if (i == except || !s || s->proto != proto) continue;
        if (s->proto == IP_PROTO_ICMP) continue;
        if (s->local_port == port) return 1;
    }
    return 0;
}

// The next free ephemeral port, walking the range once from a START
// PICKED AT RANDOM ONCE PER BOOT, then sequential. Not for secrecy --
// krandom's quality varies at boot and need not be good here -- but so a
// reboot does not reuse the last boot's ports against a peer still
// holding them in TIME_WAIT (RFC 6056's collision; Linux starts at a
// random offset too). Every boot from 49152 did exactly that.
static uint16_t ephemeral_port(uint8_t proto, int except) {
    if (!g_next_ephemeral)
        g_next_ephemeral = (uint16_t)(NET_PORT_EPHEMERAL_LO +
            krandom_u64() % (NET_PORT_EPHEMERAL_HI - NET_PORT_EPHEMERAL_LO + 1));
    for (int tries = 0; tries <= NET_PORT_EPHEMERAL_HI - NET_PORT_EPHEMERAL_LO; tries++) {
        uint16_t port = g_next_ephemeral;
        g_next_ephemeral = (g_next_ephemeral >= NET_PORT_EPHEMERAL_HI)
                           ? NET_PORT_EPHEMERAL_LO : (uint16_t)(g_next_ephemeral + 1);
        if (!port_taken(proto, port, except)) return port;
    }
    return 0;
}

int net_sock_open(int domain, int type, int protocol) {
    if (domain != NET_AF_INET) return -EINVAL;
    if (type == NET_SOCK_DGRAM) {
        if (protocol != IP_PROTO_ICMP && protocol != IP_PROTO_UDP) return -EINVAL;
    } else if (type == NET_SOCK_STREAM) {
        if (protocol != IP_PROTO_TCP) return -EINVAL;
    } else {
        return -EINVAL;
    }

    int i = kslots_alloc(&g_socks);   // zeroed
    if (i < 0) return -ENOMEM;
    struct socket *s = sock_at(i);
    s->proto = (uint8_t)protocol;
    s->id = (uint16_t)(SOCK_ID_BASE + i);
    s->tcp = -1;
    s->ka = (struct tcp_keepalive){ 0, NET_KEEPIDLE_DEFAULT, NET_KEEPINTVL_DEFAULT,
                                    NET_KEEPCNT_DEFAULT };
    return i;
}

void net_sock_close(int sock) {
    struct socket *s = sock_at(sock);
    if (!s) return;
    // A stream is CLOSED, not abandoned: the peer is owed a FIN, and
    // tcp_close() keeps the connection block alive long enough to send
    // it and see it acknowledged.
    if (s->tcp >= 0) tcp_close(s->tcp);
    queue_drain(s);
    k_memset(s, 0, sizeof *s);
    s->tcp = -1;
    kslots_free(&g_socks, sock);
}

int net_sock_is_stream(int sock) {
    struct socket *s = sock_at(sock);
    return s && s->proto == IP_PROTO_TCP;
}

static int connect_udp(struct socket *s, int sock, uint32_t ip, uint16_t port) {
    if (!ip != !port) return -EINVAL;
    if (ip && !s->local_port) {
        s->local_port = ephemeral_port(s->proto, sock);
        if (!s->local_port) return -ENOSPC;
    }
    scheduler_preempt_disable();   // net_poll() matches on both
    s->peer_ip = ip;
    s->peer_port = port;
    s->err = 0;                    // it was about the last peer
    scheduler_preempt_enable();
    return 0;
}

int net_sock_has_peer(int sock) {
    struct socket *s = sock_at(sock);
    return s && s->proto == IP_PROTO_UDP && s->peer_ip;
}

int net_sock_connect(int sock, uint32_t ip, uint16_t port) {
    struct socket *s = sock_at(sock);
    if (!s) return -EBADF;
    if (s->proto == IP_PROTO_UDP) return connect_udp(s, sock, ip, port);
    if (s->proto != IP_PROTO_TCP) return -EINVAL;
    if (s->tcp >= 0) return -EBUSY;
    if (!ip || !port) return -EINVAL;

    if (!s->local_port) {
        s->local_port = ephemeral_port(s->proto, sock);
        if (!s->local_port) return -ENOSPC;
    }
    int idx = tcp_open(s->local_addr, s->local_port);
    if (idx < 0) return idx;
    int rc = tcp_connect(idx, ip, port);
    if (rc < 0) { tcp_release(idx); return rc; }
    s->tcp = idx;
    if (s->ka.on) tcp_set_keepalive(idx, &s->ka);
    // LOGGED AT THE OPEN, not when the handshake finishes: a SYN that
    // nothing answers is exactly the connection somebody reading this
    // log is looking for.
    conn_log_record(QUERY_CONNLOG_OUT, IP_PROTO_TCP, ip, port, s->local_port);
    return 0;
}

// Where the handshake has got to: 0 established, -EAGAIN still trying,
// or the error that ended it.
int net_sock_connect_state(int sock) {
    struct socket *s = sock_at(sock);
    if (!s) return -EBADF;
    if (s->tcp < 0) return -ENOTCONN;
    if (tcp_connected(s->tcp)) return 0;
    int err = tcp_error(s->tcp);
    return err ? err : -EAGAIN;
}

int net_sock_listen(int sock, int backlog) {
    struct socket *s = sock_at(sock);
    if (!s) return -EBADF;
    if (s->proto != IP_PROTO_TCP) return -EINVAL;
    if (s->tcp >= 0) return -EBUSY;
    // A listener must have been BOUND: a port the kernel picked is one
    // no client could know to connect to.
    if (!s->local_port) return -EINVAL;

    int idx = tcp_open(s->local_addr, s->local_port);
    if (idx < 0) return idx;
    int rc = tcp_listen(idx, backlog);
    if (rc < 0) { tcp_release(idx); return rc; }
    s->tcp = idx;
    return 0;
}

// A finished connection, wrapped in a socket of its own -- which is
// what accept() means and why it returns a NEW descriptor. -EAGAIN
// while none is waiting.
int net_sock_accept(int sock) {
    struct socket *s = sock_at(sock);
    if (!s) return -EBADF;
    if (s->tcp < 0) return -EINVAL;

    int conn = tcp_accept(s->tcp);
    if (conn < 0) return conn;

    int i = kslots_alloc(&g_socks);   // `s` stays valid: objects never move
    if (i >= 0) {
        struct socket *n = sock_at(i);
        n->proto = IP_PROTO_TCP;
        n->id = (uint16_t)(SOCK_ID_BASE + i);
        n->local_addr = s->local_addr;
        n->local_port = s->local_port;
        n->tcp = conn;
        n->ka = s->ka;
        if (n->ka.on) tcp_set_keepalive(conn, &n->ka);

        uint32_t peer_ip = 0;
        uint16_t peer_port = 0;
        tcp_peer(conn, &peer_ip, &peer_port);
        conn_log_record(QUERY_CONNLOG_IN, IP_PROTO_TCP, peer_ip, peer_port,
                        s->local_port);
        return i;
    }
    // No socket to put it in. The connection is handshaken and the peer
    // believes it is open, so it is CLOSED properly rather than
    // dropped -- otherwise the client waits out its own timeout on a
    // connection this machine has silently forgotten.
    tcp_close(conn);
    return -ENOMEM;
}

// Where an option's number lives, and its range -- NULL when this kind of
// socket does not have it.
static int *opt_slot(struct socket *s, int opt, int *lo, int *hi) {
    if (s->proto != IP_PROTO_TCP) return NULL;
    *lo = 1;
    *hi = NET_KEEP_S_MAX;
    switch (opt) {
    case NET_OPT_KEEPALIVE: *lo = 0; *hi = 1; return &s->ka.on;
    case NET_OPT_KEEPIDLE:  return &s->ka.idle_s;
    case NET_OPT_KEEPINTVL: return &s->ka.intvl_s;
    case NET_OPT_KEEPCNT:   *hi = NET_KEEP_CNT_MAX; return &s->ka.cnt;
    }
    return NULL;
}

int net_sock_setopt(int sock, int opt, int value) {
    struct socket *s = sock_at(sock);
    if (!s) return -EBADF;
    int lo, hi, *slot = opt_slot(s, opt, &lo, &hi);
    if (!slot) return -ENOPROTOOPT;
    if (value < lo || value > hi) return -EINVAL;
    *slot = value;
    if (s->tcp >= 0) tcp_set_keepalive(s->tcp, &s->ka);
    return 0;
}

int net_sock_getopt(int sock, int opt) {
    struct socket *s = sock_at(sock);
    if (!s) return -EBADF;
    int lo, hi, *slot = opt_slot(s, opt, &lo, &hi);
    return slot ? *slot : -ENOPROTOOPT;
}

void net_sock_peer(int sock, uint32_t *out_ip, uint16_t *out_port) {
    struct socket *s = sock_at(sock);
    if (s && s->tcp >= 0) tcp_peer(s->tcp, out_ip, out_port);
}

int net_sock_stream_send(int sock, const void *buf, uint32_t len) {
    struct socket *s = sock_at(sock);
    if (!s) return -EBADF;
    if (s->tcp < 0) return -ENOTCONN;
    return tcp_send(s->tcp, buf, len);
}

int net_sock_stream_recv(int sock, void *buf, uint32_t cap) {
    struct socket *s = sock_at(sock);
    if (!s) return -EBADF;
    if (s->tcp < 0) return -ENOTCONN;
    return tcp_recv(s->tcp, buf, cap);
}

int net_sock_bind(int sock, uint32_t addr, uint16_t port, const char *dev) {
    struct socket *s = sock_at(sock);
    if (!s) return -EBADF;
    // An ICMP socket has no port to bind: its demux key is the
    // identifier, which the kernel assigned when the socket was
    // opened. Refusing is better than accepting and ignoring, which
    // would leave a caller believing it had reserved something. UDP and
    // TCP both bind -- a TCP listener MUST, since a port the kernel
    // picked is one no client could know to connect to.
    if (s->proto != IP_PROTO_UDP && s->proto != IP_PROTO_TCP) return -EINVAL;

    if (dev && dev[0] && !net_device_by_name(dev)) return -ENODEV;
    // An address that is not ours could never be written to, nor honestly
    // sent from (Linux refuses it too, unless ip_nonlocal_bind says not to).
    if (addr && !net_addr_is_local(addr)) return -EADDRNOTAVAIL;

    if (port) {
        if (port_taken(s->proto, port, sock)) return -EBUSY;
    } else {
        port = ephemeral_port(s->proto, sock);
        if (!port) return -ENOSPC;
    }

    s->local_addr = addr;
    s->local_port = port;
    if (dev) k_strlcpy(s->dev, dev, sizeof s->dev);
    else s->dev[0] = 0;
    return port;
}

// A DATAGRAM SOCKET'S FIRST SEND TO A DESTINATION IS A CONNECTION.
// Only ever called after a send actually left: an -EAGAIN is an ARP
// resolution in progress and the caller retries the same request, so
// logging the attempt would record one "connection" per retry.
static void log_flow(struct socket *s, uint8_t proto, uint32_t ip, uint16_t port) {
    if (s->logged_ip == ip && s->logged_port == port) return;
    s->logged_ip = ip;
    s->logged_port = port;
    conn_log_record(QUERY_CONNLOG_OUT, proto, ip, port, s->local_port);
}

static int send_icmp(struct socket *s, uint32_t src_ip, uint32_t dst_ip, const void *buf, uint32_t len) {
    // THE SEQUENCE ADVANCES ONLY WHEN A PACKET REALLY LEAVES. A send
    // that comes back -EAGAIN is an ARP resolution in progress, and the
    // caller retries the SAME request -- counting those would make the
    // numbers a record of attempts rather than of packets, so a capture
    // shows a ping starting at 4 and every seq skipping unpredictably.
    uint16_t seq = (uint16_t)(s->seq + 1);

    uint32_t total = (uint32_t)sizeof(struct icmp_echo) + len;
    uint8_t *out = kmalloc(total);
    if (!out) return -ENOMEM;
    struct icmp_echo *h = (struct icmp_echo *)out;
    h->type = ICMP_ECHO_REQUEST;
    h->code = 0;
    h->checksum = 0;
    h->id = net_htons(s->id);
    h->seq = net_htons(seq);
    if (len) k_memcpy(out + sizeof *h, buf, len);
    h->checksum = net_htons(net_checksum(out, total));

    take_error(s, 0, 0);   // about an earlier echo; the next receive is this one's
    s->peer_ip = dst_ip;   // before it leaves: a report may be back before this is
    int rc = ipv4_output(0, src_ip, dst_ip, IP_PROTO_ICMP, out, total);
    kfree(out);
    if (rc < 0) return rc;
    s->seq = seq;
    log_flow(s, IP_PROTO_ICMP, dst_ip, 0);
    return (int)len;
}

int net_sock_sendto(int sock, uint32_t src_ip, uint32_t dst_ip, uint16_t dst_port,
                    const void *buf, uint32_t len) {
    struct socket *s = sock_at(sock);
    if (!s) return -EBADF;
    if (len > SOCK_MSG_MAX) return -EINVAL;
    if (!dst_ip && s->proto == IP_PROTO_UDP) {
        if (!s->peer_ip) return -EDESTADDRREQ;
        dst_ip = s->peer_ip;
        dst_port = s->peer_port;
    }
    if (!dst_ip) return -EINVAL;
    // bind()'s rule, or a program could send as somebody else.
    if (src_ip && !net_addr_is_local(src_ip)) return -EADDRNOTAVAIL;

    if (s->proto == IP_PROTO_ICMP) return send_icmp(s, src_ip, dst_ip, buf, len);

    if (!dst_port) return -EINVAL;
    int err = take_error(s, 0, 0);   // about an earlier one; this one is not sent
    if (err) return -err;
    // An unbound sender gets a port here rather than at open time, so a
    // client never has to call bind at all -- which is what keeps the
    // DHCP and DNS clients short. A server binds explicitly because it
    // needs a port somebody else already knows.
    if (!s->local_port) {
        s->local_port = ephemeral_port(s->proto, sock);
        if (!s->local_port) return -ENOSPC;
    }

    // A socket bound to a device that has GONE fails: a NULL here would
    // mean "route it anywhere", and the datagram would leave through
    // another card while receives still filter on the old name.
    struct net_device *dev = s->dev[0] ? net_device_by_name(s->dev) : 0;
    if (s->dev[0] && !dev) return -ENODEV;
    int rc = udp_output(dev, src_ip ? src_ip : s->local_addr, s->local_port, dst_ip, dst_port, buf, len);
    if (rc < 0) return rc;
    log_flow(s, IP_PROTO_UDP, dst_ip, dst_port);
    return (int)len;
}

int net_sock_recvfrom(int sock, void *buf, uint32_t cap,
                      uint32_t *out_src, uint16_t *out_port, uint32_t *out_local) {
    struct socket *s = sock_at(sock);
    if (!s) return -EBADF;
    int err = take_error(s, out_src, out_port);   // before the data, as Linux does
    if (err) return -err;
    return queue_pop(s, buf, cap, out_src, out_port, out_local);   // never blocks
}

// Whose packet was it? A UDP socket hears of it only when CONNECTED: one
// that serves many peers would have its next receive fail over a client
// that left (Linux's rule, and BSD's; Windows tells it, and its servers
// have to ignore that). A ping socket's peer is whoever it asked last.
static int sent_by(const struct socket *s, const struct net_unreach *u) {
    if (s->proto != u->proto) return 0;
    if (s->proto == IP_PROTO_ICMP)
        return s->id == u->local_port && s->peer_ip == u->remote_ip &&
               // `seq` moves once the send returns, which may be after this.
               (uint16_t)(u->remote_port - s->seq) <= 1;
    return s->proto == IP_PROTO_UDP && s->peer_ip == u->remote_ip &&
           s->peer_port == u->remote_port && s->local_port == u->local_port &&
           (!s->local_addr || s->local_addr == u->local_ip);
}

void net_sock_unreachable(const struct net_unreach *u) {
    if (!u->remote_ip) return;   // what an unconnected socket's peer is
    scheduler_preempt_disable();
    for (int i = 0; i < kslots_cap(&g_socks); i++) {
        struct socket *s = sock_at(i);
        if (!s || !sent_by(s, u)) continue;
        s->err = u->err;
        s->err_by = u->by;
        s->err_what = u->what;
        break;
    }
    scheduler_preempt_enable();
}

uint64_t net_wait_deadline(uint64_t caller_deadline) {
    uint64_t tcp = tcp_next_deadline();
    if (!tcp) return caller_deadline;
    if (!caller_deadline) return tcp;
    return tcp < caller_deadline ? tcp : caller_deadline;
}

uint64_t net_sock_deadline(int sock) {
    struct socket *s = sock_at(sock);
    return s ? s->deadline_ns : 0;
}

void net_sock_set_deadline(int sock, uint64_t ns) {
    struct socket *s = sock_at(sock);
    if (s) s->deadline_ns = ns;
}

int net_sock_deliver(uint8_t proto, uint32_t src_ip, const uint8_t *data, uint32_t len) {
    if (proto != IP_PROTO_ICMP || len < sizeof(struct icmp_echo)) return 0;

    struct icmp_echo h;
    k_memcpy(&h, data, sizeof h);
    uint16_t id = net_ntohs(h.id);

    for (int i = 0; i < kslots_cap(&g_socks); i++) {
        struct socket *s = sock_at(i);
        if (!s || s->proto != IP_PROTO_ICMP || s->id != id) continue;
        queue_push(s, src_ip, 0, 0, data + sizeof h, len - (uint32_t)sizeof h);
        return 1;
    }
    return 0;
}

int net_sock_deliver_udp(struct net_device *dev, uint32_t src_ip, uint16_t src_port,
                         uint32_t dst_ip, uint16_t dst_port, const uint8_t *data, uint32_t len) {
    for (int i = 0; i < kslots_cap(&g_socks); i++) {
        struct socket *s = sock_at(i);
        if (!s || s->proto != IP_PROTO_UDP) continue;
        if (s->local_port != dst_port) continue;
        // Bound to one address, it hears that address alone -- not the
        // segment's broadcasts either, as on Linux.
        if (s->local_addr && s->local_addr != dst_ip) continue;
        // Connected, it hears its peer alone.
        if (s->peer_ip && (s->peer_ip != src_ip || s->peer_port != src_port)) continue;
        // A socket bound to one card does not hear another's traffic --
        // which is the point of binding to a device, and what keeps two
        // DHCP clients on two cards from answering each other's offers.
        if (s->dev[0] && dev && k_strcmp(s->dev, dev->name) != 0) continue;
        // A broadcast is answered from the card it came in on.
        uint32_t local = dst_ip == IP_BROADCAST ? (dev ? dev->ip : 0) : dst_ip;
        queue_push(s, src_ip, src_port, local, data, len);
        return 1;
    }
    return 0;   // no listener: the caller sends a port-unreachable report
}
