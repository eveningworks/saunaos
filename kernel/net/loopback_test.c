// KTESTs for the loopback and for what it changed in the stack: where our
// own addresses route, what a wire may not claim, and the reset a segment
// for no connection gets. userland/tests/loopback_test.c moves real data.
#include "net.h"
#include "netdev.h"
#include "ktest.h"
#include "errno.h"
#include "string.h"
#include "scheduler.h"   // the queue and the stack's blocks are shared

#define LO NET_IPV4(127, 0, 0, 1)
#define CLOSED_PORT 47129
#define UDP_PORT    47130

static uint8_t g_sent[NET_FRAME_MAX];
static int g_sent_count;

static int capture(struct net_device *dev, const void *frame, uint32_t len) {
    (void)dev;
    k_memcpy(g_sent, frame, len);
    g_sent_count++;
    return 0;
}

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { put16(p, v >> 16); put16(p + 2, v); }
static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

// A segment to CLOSED_PORT with `n` data bytes, through tcp_input(), and how
// many frames answered it. The answer's TCP header is at *out.
static int answer_to(uint32_t seq, uint32_t ack, uint8_t flags, uint32_t n, const uint8_t **out) {
    uint8_t s[40];
    k_memset(s, 0, sizeof s);
    put16(s, 40123);
    put16(s + 2, CLOSED_PORT);
    put32(s + 4, seq);
    put32(s + 8, ack);
    s[12] = 5 << 4;
    s[13] = flags;
    uint8_t pseudo[12];
    put32(pseudo, LO);
    put32(pseudo + 4, LO);
    put16(pseudo + 8, IP_PROTO_TCP);
    put16(pseudo + 10, 20 + n);
    put16(s + 16, net_checksum_two(pseudo, 12, s, 20 + n));

    struct net_device *lo = net_loopback();
    int (*real)(struct net_device *, const void *, uint32_t) = lo->transmit;
    scheduler_preempt_disable();
    lo->transmit = capture;
    g_sent_count = 0;
    tcp_input(lo, LO, LO, s, 20 + n);
    lo->transmit = real;
    scheduler_preempt_enable();
    *out = g_sent + ETH_HDR_LEN + 20;
    return g_sent_count;
}

KTEST("net", "a segment for no connection is reset with its own numbers, and a reset is not") {
    const uint8_t *r;
    int n = answer_to(1000, 0, 0x02, 0, &r);               // SYN
    KTEST_ASSERT_EQ(n, 1);
    KTEST_ASSERT_EQ(r[13], 0x14);                          // RST, ACK
    KTEST_ASSERT_EQ(get32(r + 4), 0);
    KTEST_ASSERT_EQ(get32(r + 8), 1001);                   // the SYN is one number
    KTEST_ASSERT_EQ((r[0] << 8) | r[1], CLOSED_PORT);
    KTEST_ASSERT_EQ((r[2] << 8) | r[3], 40123);

    n = answer_to(0xFFFFFFFEu, 0, 0x01, 5, &r);            // FIN, 5 bytes, over the wrap
    KTEST_ASSERT_EQ(n, 1);
    KTEST_ASSERT_EQ(get32(r + 8), 4);

    n = answer_to(1000, 7777, 0x10, 5, &r);                // ACK with data
    KTEST_ASSERT_EQ(n, 1);
    KTEST_ASSERT_EQ(r[13], 0x04);                          // RST alone
    KTEST_ASSERT_EQ(get32(r + 4), 7777);

    KTEST_ASSERT_EQ(answer_to(1000, 7777, 0x14, 0, &r), 0);
}

KTEST("net", "our own addresses route to the loopback, and 127.x reaches nobody else") {
    struct net_device *lo = net_loopback();
    uint32_t next = 0;
    KTEST_ASSERT(ipv4_route(LO, &next) == lo);
    KTEST_ASSERT_EQ(next, LO);
    KTEST_ASSERT(ipv4_route(NET_IPV4(127, 9, 9, 9), 0) == lo);
    KTEST_ASSERT(ipv4_route_from(LO, NET_IPV4(198, 51, 100, 1), 0) == 0);

    // It is in no list a program reads.
    for (int i = 0; i < net_device_count(); i++) KTEST_ASSERT(net_device_at(i) != lo);
    KTEST_ASSERT(net_device_by_name("lo") == 0);

    struct net_device *dev = net_default_device();
    if (!dev || !dev->netmask) KTEST_SKIP("no configured network device");
    KTEST_ASSERT(ipv4_route(dev->ip, 0) == lo);
    KTEST_ASSERT(ipv4_route_from(dev->ip, dev->ip, 0) == lo);
    KTEST_ASSERT(ipv4_route(dev->ip ^ 1, 0) != lo);
    KTEST_ASSERT_EQ(ipv4_source(lo, dev->ip), dev->ip);
    KTEST_ASSERT_EQ(ipv4_source(lo, NET_IPV4(127, 9, 9, 9)), LO);
}

// A one-byte UDP datagram to `dst`, as `dev` would hand it to IPv4.
static void arrive(struct net_device *dev, uint32_t src, uint32_t dst) {
    uint8_t p[29];
    k_memset(p, 0, sizeof p);
    p[0] = 0x45;
    put16(p + 2, sizeof p);
    p[8] = 64;
    p[9] = IP_PROTO_UDP;
    put32(p + 12, src);
    put32(p + 16, dst);
    put16(p + 10, net_checksum(p, 20));
    put16(p + 20, 5000);
    put16(p + 22, UDP_PORT);
    put16(p + 24, 9);               // checksum 0: not computed
    ipv4_input(dev, p, sizeof p);
}

KTEST("net", "a packet off a wire that claims one of our addresses is dropped") {
    struct net_device *dev = net_default_device();
    if (!dev || !dev->netmask) KTEST_SKIP("no configured network device");
    int sock = net_sock_open(NET_AF_INET, NET_SOCK_DGRAM, IP_PROTO_UDP);
    KTEST_ASSERT(sock >= 0);
    int bound = net_sock_bind(sock, 0, UDP_PORT, 0);
    uint32_t src = 0;

    arrive(dev, LO, dev->ip);
    int from_lo = net_sock_recvfrom(sock, 0, 0, &src, 0, 0);
    arrive(dev, dev->ip, dev->ip);
    int from_self = net_sock_recvfrom(sock, 0, 0, &src, 0, 0);
    arrive(dev, dev->ip ^ 1, LO);
    int to_lo = net_sock_recvfrom(sock, 0, 0, &src, 0, 0);
    // The same datagram from a neighbour, and from ourselves by the loopback.
    arrive(dev, dev->ip ^ 1, dev->ip);
    int neighbour = net_sock_recvfrom(sock, 0, 0, &src, 0, 0);
    arrive(net_loopback(), dev->ip, dev->ip);
    int looped = net_sock_recvfrom(sock, 0, 0, &src, 0, 0);
    net_sock_close(sock);

    KTEST_ASSERT_EQ(bound, UDP_PORT);
    KTEST_ASSERT_EQ(from_lo, -EAGAIN);
    KTEST_ASSERT_EQ(from_self, -EAGAIN);
    KTEST_ASSERT_EQ(to_lo, -EAGAIN);
    KTEST_ASSERT_EQ(neighbour, 0);       // delivered: a read into no buffer
    KTEST_ASSERT_EQ(looped, 0);
}

KTEST("net", "a loopback pass stops at its budget and keeps the rest") {
    scheduler_preempt_disable();
    while (net_loopback_poll(64)) { }
    int sock = net_sock_open(NET_AF_INET, NET_SOCK_DGRAM, IP_PROTO_UDP);
    int bound = sock < 0 ? -1 : net_sock_bind(sock, LO, UDP_PORT, 0);
    for (int i = 0; i < 3; i++) net_sock_sendto(sock, 0, LO, UDP_PORT, "x", 1);
    int queued = net_loopback_pending();
    int did = net_loopback_poll(2);
    int left = net_loopback_pending();
    int rest = net_loopback_poll(64);
    if (sock >= 0) net_sock_close(sock);
    scheduler_preempt_enable();

    KTEST_ASSERT_EQ(bound, UDP_PORT);
    KTEST_ASSERT_EQ(queued, 3);
    KTEST_ASSERT_EQ(did, 2);
    KTEST_ASSERT_EQ(left, 1);
    KTEST_ASSERT_EQ(rest, 1);
}

// Two ends of one connection to `port`, by TCP block: the client's, and the
// accepted one in *srv. The caller holds the guard and releases them.
static int tcp_pair(int lis, uint16_t port, uint16_t from, int *srv) {
    int c = tcp_open(0, from);
    *srv = -1;
    if (c < 0 || tcp_connect(c, LO, port) != 0) return c;
    while (net_loopback_poll(64)) { }
    *srv = tcp_accept(lis);
    return c;
}

KTEST("net", "a connect answered and closed at once is a connect") {
    scheduler_preempt_disable();
    while (net_loopback_poll(64)) { }
    int lis = net_sock_open(NET_AF_INET, NET_SOCK_STREAM, IP_PROTO_TCP);
    int cli = net_sock_open(NET_AF_INET, NET_SOCK_STREAM, IP_PROTO_TCP);
    int ok = net_sock_bind(lis, LO, CLOSED_PORT, 0) == CLOSED_PORT &&
             net_sock_listen(lis, 2) == 0 && net_sock_connect(cli, LO, CLOSED_PORT) == 0;
    int early = net_sock_connect_state(cli);
    while (net_loopback_poll(64)) { }
    int srv = net_sock_accept(lis);
    int sent = net_sock_stream_send(srv, "hi", 2);
    net_sock_close(srv);
    while (net_loopback_poll(64)) { }
    // Only now does the client look.
    int state = net_sock_connect_state(cli);
    char buf[4];
    int got = net_sock_stream_recv(cli, buf, sizeof buf);
    int end = net_sock_stream_recv(cli, buf, sizeof buf);
    net_sock_close(cli);
    net_sock_close(lis);
    while (net_loopback_poll(64)) { }
    scheduler_preempt_enable();

    KTEST_ASSERT(ok);
    KTEST_ASSERT_EQ(early, -EAGAIN);
    KTEST_ASSERT_EQ(sent, 2);
    KTEST_ASSERT_EQ(state, 0);
    KTEST_ASSERT_EQ(got, 2);
    KTEST_ASSERT_EQ(end, 0);
}

#define PAIRS 18   // two more than may linger long (tcp.c's TCP_LINGER_DATA_MAX)

KTEST("net", "sixteen closed connections may wait long for a slow reader, and no more") {
    static uint8_t block[16384];
    int cli[PAIRS], srv[PAIRS], opened = 0, waiting = 0, refilled = 0;
    scheduler_preempt_disable();
    while (net_loopback_poll(64)) { }
    int lis = tcp_open(0, CLOSED_PORT);
    int ok = lis >= 0 && tcp_listen(lis, 4) == 0;
    for (int i = 0; ok && i < PAIRS; i++) {
        cli[i] = tcp_pair(lis, CLOSED_PORT, (uint16_t)(41000 + i), &srv[i]);
        if (cli[i] < 0 || srv[i] < 0) { if (cli[i] >= 0) tcp_release(cli[i]); break; }
        opened++;
        // Until the client's buffer and then ours are full.
        while (tcp_send(srv[i], block, sizeof block) > 0)
            while (net_loopback_poll(64)) { }
        tcp_close(srv[i]);
    }
    struct tcp_test_view v;
    for (int i = 0; i < opened; i++) {
        tcp_test_view(srv[i], &v);
        waiting += v.linger_long;
    }
    // One reader catches up: its sender goes back to the short wait.
    if (opened == PAIRS) {
        for (int n = 1; n > 0; ) {
            n = tcp_recv(cli[0], block, sizeof block);
            while (net_loopback_poll(64)) { }
        }
        tcp_test_view(srv[0], &v);
        refilled = v.linger_long;
    }
    for (int i = 0; i < opened; i++) { tcp_release(cli[i]); tcp_release(srv[i]); }
    if (lis >= 0) tcp_release(lis);
    while (net_loopback_poll(64)) { }
    scheduler_preempt_enable();

    KTEST_ASSERT(ok);
    KTEST_ASSERT_EQ(opened, PAIRS);
    KTEST_ASSERT_EQ(waiting, 16);
    KTEST_ASSERT_EQ(refilled, 0);
}

KTEST("net", "a socket bound to a card reaches this machine, and never as 127.x from the card") {
    struct net_device *dev = net_default_device();
    if (!dev || !dev->netmask) KTEST_SKIP("no configured network device");
    int in = net_sock_open(NET_AF_INET, NET_SOCK_DGRAM, IP_PROTO_UDP);
    int out = net_sock_open(NET_AF_INET, NET_SOCK_DGRAM, IP_PROTO_UDP);
    int ok = net_sock_bind(in, 0, UDP_PORT, 0) == UDP_PORT &&
             net_sock_bind(out, 0, UDP_PORT + 1, dev->name) == UDP_PORT + 1;
    int to_lo = net_sock_sendto(out, 0, LO, UDP_PORT, "x", 1);
    while (net_loopback_poll(64)) { }
    int got_lo = net_sock_recvfrom(in, 0, 0, 0, 0, 0);
    int to_own = net_sock_sendto(out, 0, dev->ip, UDP_PORT, "x", 1);
    while (net_loopback_poll(64)) { }
    int got_own = net_sock_recvfrom(in, 0, 0, 0, 0, 0);
    int as_lo = net_sock_sendto(out, LO, dev->ip ^ 1, UDP_PORT, "x", 1);
    net_sock_close(in);
    net_sock_close(out);

    KTEST_ASSERT(ok);
    KTEST_ASSERT_EQ(to_lo, 1);
    KTEST_ASSERT_EQ(got_lo, 0);      // delivered: a read into no buffer
    KTEST_ASSERT_EQ(to_own, 1);
    KTEST_ASSERT_EQ(got_own, 0);
    KTEST_ASSERT_EQ(as_lo, -ENODEV);
}
