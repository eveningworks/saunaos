// KTESTs for the network errors a sender is told of: an ICMP report that
// arrives, and an address nobody answers for. Reports go in by
// icmp_input(), built here around a packet the stack did, or did not, send.
//
// EVERY REPORT THAT MUST BE BELIEVED STANDS BESIDE ONES THAT MUST NOT: the
// same bytes with one field of the quoted packet changed.
#include "net.h"
#include "netdev.h"
#include "ktest.h"
#include "errno.h"
#include "query_abi.h"   // QUERY_ARP_*
#include "string.h"
#include "scheduler.h"   // nobody else's net_poll() between the steps

#define ROUTER NET_IPV4(192, 0, 2, 1)   // who reports: TEST-NET-1, nobody's
#define LO     NET_IPV4(127, 0, 0, 1)
#define SEC    1000000000ull

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { put16(p, v >> 16); put16(p + 2, v); }

// A report of `type`/`code`, quoting a packet from `src` to `dst` whose
// first 8 transport bytes are `w0` and `w1`, arriving at `to`.
static void report(struct net_device *dev, uint32_t to, uint8_t type, uint8_t code, uint8_t proto,
                   uint32_t src, uint32_t dst, uint32_t w0, uint32_t w1) {
    uint8_t m[36];
    k_memset(m, 0, sizeof m);
    m[0] = type;
    m[1] = code;
    uint8_t *q = m + 8;
    q[0] = 0x45;
    put16(q + 2, 28);
    q[9] = proto;
    put32(q + 12, src);
    put32(q + 16, dst);
    put32(q + 20, w0);
    put32(q + 24, w1);
    put16(m + 2, net_checksum(m, sizeof m));
    icmp_input(dev, ROUTER, to, m, sizeof m);
}

static uint32_t ports(uint16_t from, uint16_t to) { return (uint32_t)from << 16 | to; }

// A card that swallows what it is given, while a test borrows it.
static int g_swallowed;
static int swallow(struct net_device *dev, const void *frame, uint32_t len) {
    (void)dev; (void)frame; (void)len;
    g_swallowed++;
    return 0;
}

// An on-link address nobody has.
static uint32_t nobody_on(const struct net_device *dev, uint32_t last) {
    uint32_t ip = (dev->ip & dev->netmask) | last;
    return ip == dev->ip ? ip ^ 1 : ip;
}

KTEST("net", "a report ends the handshake it quotes, and no other") {
    struct net_device *dev = net_default_device();
    if (!dev || !dev->ip || !dev->netmask) KTEST_SKIP("no configured network device");
    static const struct { uint8_t type, code; int want; } says[] = {
        { 3, 0, ENETUNREACH }, { 3, 1, EHOSTUNREACH }, { 3, 3, ECONNREFUSED },
        { 3, 13, EHOSTUNREACH }, { 11, 0, EHOSTUNREACH },
        { 3, 4, 0 }, { 5, 1, 0 },        // "fragment it", and a redirect: no error
    };
    enum { N = sizeof says / sizeof says[0] };
    uint32_t peer = nobody_on(dev, 0x66), me = dev->ip;
    int opened = 0, before[N], after[N];

    scheduler_preempt_disable();
    int (*real)(struct net_device *, const void *, uint32_t) = dev->transmit;
    dev->transmit = swallow;
    for (int i = 0; i < N; i++) {
        int c = tcp_open(0, 47200);
        opened += c >= 0 && tcp_connect(c, peer, 80) == 0;
        struct tcp_test_view v;
        tcp_test_view(c, &v);
        uint32_t iss = v.snd_nxt - 1, ends = ports(47200, 80);
        uint8_t t = says[i].type, k = says[i].code;
        report(dev, me, t, k, IP_PROTO_TCP, me, peer, ends, iss + 1);               // not our SYN
        report(dev, me, t, k, IP_PROTO_TCP, me, peer, ports(47201, 80), iss);       // not our port
        report(dev, me, t, k, IP_PROTO_TCP, me, peer, ports(47200, 81), iss);       // nor its
        report(dev, me, t, k, IP_PROTO_TCP, me, peer ^ 2, ends, iss);               // not to it
        report(dev, me, t, k, IP_PROTO_TCP, me ^ 2, peer, ends, iss);               // not from us
        report(dev, me, t, k, IP_PROTO_UDP, me, peer, ends, iss);                   // not TCP
        before[i] = tcp_error(c);
        report(dev, me, t, k, IP_PROTO_TCP, me, peer, ends, iss);
        after[i] = tcp_error(c);
        tcp_release(c);
    }
    arp_forget(dev, peer);
    dev->transmit = real;
    scheduler_preempt_enable();

    KTEST_ASSERT_EQ(opened, N);
    for (int i = 0; i < N; i++) {
        KTEST_ASSERT_EQ(before[i], 0);
        KTEST_ASSERT_EQ(after[i], -says[i].want);
    }
}

// An established connection to this machine with bytes in flight, its
// retries run out with or without a report: what it ended as. *alive is its
// state just after the report, *kept what it remembered of it.
static int starve(int reported, uint16_t port, int *alive, int *kept, int *forgot) {
    struct net_device *lo = net_loopback();
    while (net_loopback_poll(64)) { }
    int lis = tcp_open(LO, port), c = tcp_open(LO, (uint16_t)(port + 1)), srv = -1, err = 0;
    if (lis >= 0 && c >= 0 && tcp_listen(lis, 2) == 0 && tcp_connect(c, LO, port) == 0) {
        while (net_loopback_poll(64)) { }
        srv = tcp_accept(lis);
        struct tcp_test_view v;
        uint32_t ends = ports((uint16_t)(port + 1), port);
        for (int round = 0; round < 2; round++) {
            tcp_test_view(c, &v);
            uint32_t seq = v.snd_nxt;
            tcp_send(c, "x", 1);
            if (reported) report(lo, LO, 3, 1, IP_PROTO_TCP, LO, LO, ends, seq);
            tcp_test_view(c, &v);
            *alive = tcp_state(c);
            *kept = v.soft_err;
            if (round) break;
            while (net_loopback_poll(64)) { }   // the peer answers: it is forgotten
            tcp_test_view(c, &v);
            *forgot = v.soft_err == 0;
        }
        for (int i = 0; i < 20 && !err; i++) {   // and now nobody does
            tcp_test_age_rto(c, 100 * SEC);
            tcp_tick();
            err = tcp_error(c);
        }
    }
    if (srv >= 0) tcp_release(srv);
    if (c >= 0) tcp_release(c);
    if (lis >= 0) tcp_release(lis);
    while (net_loopback_poll(64)) { }
    return err;
}

KTEST("net", "an open connection outlives a report, and ends as what it said") {
    int alive = -1, kept = -1, forgot = -1, a2 = -1, k2 = -1, f2 = -1;
    scheduler_preempt_disable();
    int told = starve(1, 47210, &alive, &kept, &forgot);
    int silent = starve(0, 47212, &a2, &k2, &f2);
    scheduler_preempt_enable();
    KTEST_ASSERT_EQ(alive, TCP_STATE_ESTABLISHED);
    KTEST_ASSERT_EQ(kept, EHOSTUNREACH);
    KTEST_ASSERT_EQ(forgot, 1);
    KTEST_ASSERT_EQ(told, -EHOSTUNREACH);
    KTEST_ASSERT_EQ(k2, 0);
    KTEST_ASSERT_EQ(silent, -ETIMEDOUT);
}

KTEST("net", "a connected UDP socket is told of an error once, an unconnected one never") {
    struct net_device *dev = net_default_device();
    if (!dev || !dev->ip || !dev->netmask) KTEST_SKIP("no configured network device");
    uint32_t peer = nobody_on(dev, 0x67), me = dev->ip, by = 0;
    uint16_t what = 0;
    uint8_t b[4];

    scheduler_preempt_disable();
    int s = net_sock_open(NET_AF_INET, NET_SOCK_DGRAM, IP_PROTO_UDP);
    int u = net_sock_open(NET_AF_INET, NET_SOCK_DGRAM, IP_PROTO_UDP);
    int ok = net_sock_bind(s, 0, 47220, 0) == 47220 && net_sock_bind(u, 0, 47221, 0) == 47221 &&
             net_sock_connect(s, peer, 9) == 0;
    report(dev, me, 3, 3, IP_PROTO_UDP, me, peer, ports(47221, 9), 8);       // the unconnected one's
    report(dev, me, 3, 3, IP_PROTO_UDP, me, peer, ports(47220, 10), 8);      // another port of its peer's
    int un = net_sock_recvfrom(u, b, sizeof b, 0, 0, 0);
    int other = net_sock_recvfrom(s, b, sizeof b, 0, 0, 0);
    report(dev, me, 3, 3, IP_PROTO_UDP, me, peer, ports(47220, 9), 8);
    int first = net_sock_recvfrom(s, b, sizeof b, &by, &what, 0);
    int second = net_sock_recvfrom(s, b, sizeof b, 0, 0, 0);
    // A sender that never receives hears it from its next send, which does
    // not go; the one after does.
    report(dev, me, 3, 1, IP_PROTO_UDP, me, peer, ports(47220, 9), 8);
    int (*real)(struct net_device *, const void *, uint32_t) = dev->transmit;
    dev->transmit = swallow;
    arp_forget(dev, peer);
    g_swallowed = 0;
    int send1 = net_sock_sendto(s, 0, 0, 0, "x", 1);
    int gone = g_swallowed;
    int send2 = net_sock_sendto(s, 0, 0, 0, "x", 1);      // as far as ARP
    arp_forget(dev, peer);
    dev->transmit = real;
    // Undone, it has no peer to send to.
    int undo = net_sock_connect(s, 0, 0);
    int nowhere = net_sock_sendto(s, 0, 0, 0, "x", 1);
    net_sock_close(s);
    net_sock_close(u);
    scheduler_preempt_enable();

    KTEST_ASSERT(ok);
    KTEST_ASSERT_EQ(un, -EAGAIN);
    KTEST_ASSERT_EQ(other, -EAGAIN);
    KTEST_ASSERT_EQ(first, -ECONNREFUSED);
    KTEST_ASSERT_EQ(by, ROUTER);
    KTEST_ASSERT_EQ(what, 0x0303);
    KTEST_ASSERT_EQ(second, -EAGAIN);
    KTEST_ASSERT_EQ(send1, -EHOSTUNREACH);
    KTEST_ASSERT_EQ(gone, 0);
    KTEST_ASSERT_EQ(send2, -EAGAIN);
    KTEST_ASSERT_EQ(undo, 0);
    KTEST_ASSERT_EQ(nowhere, -EDESTADDRREQ);
}

KTEST("net", "a connected UDP socket hears its peer alone") {
    static const uint8_t data[2] = { 'h', 'i' };
    uint8_t b[4];
    scheduler_preempt_disable();
    int s = net_sock_open(NET_AF_INET, NET_SOCK_DGRAM, IP_PROTO_UDP);
    int ok = net_sock_bind(s, 0, 47230, 0) == 47230 && net_sock_connect(s, ROUTER, 53) == 0;
    int stranger = net_sock_deliver_udp(0, ROUTER ^ 3, 53, LO, 47230, data, 2);
    int wrong_port = net_sock_deliver_udp(0, ROUTER, 54, LO, 47230, data, 2);
    int peer = net_sock_deliver_udp(0, ROUTER, 53, LO, 47230, data, 2);
    int got = net_sock_recvfrom(s, b, sizeof b, 0, 0, 0);
    int more = net_sock_recvfrom(s, b, sizeof b, 0, 0, 0);
    net_sock_close(s);
    scheduler_preempt_enable();
    KTEST_ASSERT(ok);
    KTEST_ASSERT_EQ(stranger, 0);
    KTEST_ASSERT_EQ(wrong_port, 0);
    KTEST_ASSERT_EQ(peer, 1);
    KTEST_ASSERT_EQ(got, 2);
    KTEST_ASSERT_EQ(more, -EAGAIN);
}

KTEST("net", "a ping hears of its last echo, not of an older one or another's") {
    struct net_device *lo = net_loopback();
    uint8_t b[8];
    uint32_t by = 0;
    uint16_t what = 0;
    scheduler_preempt_disable();
    while (net_loopback_poll(64)) { }
    int s = net_sock_open(NET_AF_INET, NET_SOCK_DGRAM, IP_PROTO_ICMP);
    for (int i = 0; i < 3; i++) net_sock_sendto(s, 0, LO, 0, "ping", 4);   // sequence 1, 2, 3
    while (net_loopback_poll(64)) { }
    int replies = 0;
    while (net_sock_recvfrom(s, b, sizeof b, 0, 0, 0) == 4) replies++;
    uint32_t echo = 8u << 24, id = (uint32_t)(0x7001 + s) << 16;   // socket.c's SOCK_ID_BASE
    report(lo, LO, 11, 0, IP_PROTO_ICMP, LO, LO, echo, id | 1);
    report(lo, LO, 11, 0, IP_PROTO_ICMP, LO, LO, echo, (id + 0x10000) | 3);
    report(lo, LO, 11, 0, IP_PROTO_ICMP, LO, LO, 3u << 24, id | 3);   // about a report
    int old = net_sock_recvfrom(s, b, sizeof b, 0, 0, 0);
    report(lo, LO, 11, 0, IP_PROTO_ICMP, LO, LO, echo, id | 3);
    int now = net_sock_recvfrom(s, b, sizeof b, &by, &what, 0);
    // One that came after its echo was given up on is not the next echo's.
    report(lo, LO, 11, 0, IP_PROTO_ICMP, LO, LO, echo, id | 3);
    net_sock_sendto(s, 0, LO, 0, "ping", 4);
    while (net_loopback_poll(64)) { }
    int next = net_sock_recvfrom(s, b, sizeof b, 0, 0, 0);
    net_sock_close(s);
    scheduler_preempt_enable();
    KTEST_ASSERT_EQ(replies, 3);
    KTEST_ASSERT_EQ(old, -EAGAIN);
    KTEST_ASSERT_EQ(now, -EHOSTUNREACH);
    KTEST_ASSERT_EQ(by, ROUTER);
    KTEST_ASSERT_EQ(what, 11 << 8);
    KTEST_ASSERT_EQ(next, 4);
}

// The entry for `ip`, or state -1.
static struct arp_entry_view entry_of(uint32_t ip) {
    struct arp_entry_view v;
    for (int i = 0; arp_cache_at(i, &v); i++)
        if (v.ip == ip) return v;
    v.state = -1;
    return v;
}

KTEST("net", "three unanswered ARP requests are an answer, for every sender, for a second") {
    struct net_device *dev = net_default_device();
    if (!dev || !dev->ip || !dev->netmask) KTEST_SKIP("no configured network device");
    uint32_t ip = nobody_on(dev, 0x68);
    uint8_t mac[NET_MAC_LEN];
    int asked[3], failed[2], over, sent, c_err;

    scheduler_preempt_disable();
    int (*real)(struct net_device *, const void *, uint32_t) = dev->transmit;
    dev->transmit = swallow;
    arp_forget(dev, ip);
    int c = tcp_open(0, 47240);
    g_swallowed = 0;
    int rc = tcp_connect(c, ip, 80);           // its SYN is the first to ask
    for (int i = 0; i < 3; i++) {
        asked[i] = arp_resolve(dev, ip, mac);  // within the second: no more frames
        arp_test_age(dev, ip, SEC + SEC / 10);
        if (i < 2) arp_resolve(dev, ip, mac);
    }
    sent = g_swallowed;
    failed[0] = arp_resolve(dev, ip, mac);
    failed[1] = arp_resolve(dev, ip, mac);     // a second sender hears it too
    int state = entry_of(ip).state;
    tcp_test_age_rto(c, SEC);
    tcp_tick();
    c_err = tcp_error(c);                      // and so does the connection
    arp_test_age(dev, ip, SEC + SEC / 10);
    over = arp_resolve(dev, ip, mac);          // a second later, a new search
    int restarted = entry_of(ip).state;
    g_swallowed = 0;
    arp_resolve(dev, dev->ip, mac);            // an announcement: sent, and not waited for
    int told = g_swallowed, own = entry_of(dev->ip).state;
    int had = arp_forget(dev, ip), again = arp_forget(dev, ip);
    int left = entry_of(ip).state;
    tcp_release(c);
    dev->transmit = real;
    scheduler_preempt_enable();

    KTEST_ASSERT_EQ(rc, 0);
    for (int i = 0; i < 3; i++) KTEST_ASSERT_EQ(asked[i], 0);
    KTEST_ASSERT_EQ(sent, 3);
    KTEST_ASSERT_EQ(failed[0], -EHOSTUNREACH);
    KTEST_ASSERT_EQ(failed[1], -EHOSTUNREACH);
    KTEST_ASSERT_EQ(state, QUERY_ARP_FAILED);
    KTEST_ASSERT_EQ(c_err, -EHOSTUNREACH);
    KTEST_ASSERT_EQ(over, 0);
    KTEST_ASSERT_EQ(restarted, QUERY_ARP_ASKING);
    KTEST_ASSERT_EQ(told, 1);
    KTEST_ASSERT_EQ(own, -1);
    KTEST_ASSERT_EQ(had, 1);
    KTEST_ASSERT_EQ(again, 0);
    KTEST_ASSERT_EQ(left, -1);
}
