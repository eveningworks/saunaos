// KTESTs for the TCP stack's passive open, driven through tcp_input() with
// hand-built segments -- no peer, no wire. Then the machine with TWO CARDS
// ON ONE SUBNET, UDP's cases beside TCP's because they share the second card.
#include "net.h"
#include "netdev.h"
#include "ktest.h"
#include "errno.h"
#include "string.h"
#include "scheduler.h"   // the preemption guard: blocks are a shared pool

#define PORT 47123

// Live blocks, not free ones: the table grows on demand (kslots), so
// "allocate until it fails" no longer measures anything.
static int live_blocks(void) { return tcp_blocks_in_use(); }

static int seg_to(uint8_t *out, uint32_t src, uint32_t dst, uint16_t sport,
                  uint16_t dport, uint32_t seq, uint8_t flags) {
    k_memset(out, 0, 20);
    out[0] = (uint8_t)(sport >> 8); out[1] = (uint8_t)sport;
    out[2] = (uint8_t)(dport >> 8); out[3] = (uint8_t)dport;
    for (int i = 0; i < 4; i++) out[4 + i] = (uint8_t)(seq >> (24 - i * 8));
    out[12] = 5 << 4;
    out[13] = flags;
    out[14] = 0x20;                 // window 8192
    uint8_t pseudo[12];
    for (int i = 0; i < 4; i++) {
        pseudo[i] = (uint8_t)(src >> (24 - i * 8));
        pseudo[4 + i] = (uint8_t)(dst >> (24 - i * 8));
    }
    pseudo[8] = 0; pseudo[9] = 6; pseudo[10] = 0; pseudo[11] = 20;
    uint16_t cs = net_htons(net_checksum_two(pseudo, 12, out, 20));
    k_memcpy(out + 16, &cs, 2);
    return 20;
}

static int seg(uint8_t *out, uint32_t src, uint32_t dst, uint16_t sport,
               uint32_t seq, uint8_t flags) {
    return seg_to(out, src, dst, sport, PORT, seq, flags);
}

KTEST("tcp", "a half-open connection that is reset gives its block back") {
    struct net_device *dev = net_default_device();
    if (!dev || !dev->ip || !dev->netmask) KTEST_SKIP("no configured network device");
    // An on-link address nobody has, so the SYN+ACK stops at ARP.
    uint32_t peer = (dev->ip & dev->netmask) | 0x63;
    if (peer == dev->ip) peer ^= 1;

    scheduler_preempt_disable();
    int lis = tcp_open(0, PORT);
    int ok = lis >= 0 && tcp_listen(lis, 2) == 0;
    int before = ok ? live_blocks() : -1;

    uint8_t pkt[20];
    tcp_input(dev, peer, dev->ip, pkt, (uint32_t)seg(pkt, peer, dev->ip, 40000, 1000, 0x02));
    int during = live_blocks();
    // The reset must sit where the next byte was expected: 1000 + the SYN.
    tcp_input(dev, peer, dev->ip, pkt, (uint32_t)seg(pkt, peer, dev->ip, 40000, 1001, 0x04));
    int after = live_blocks();
    if (lis >= 0) tcp_release(lis);
    scheduler_preempt_enable();

    KTEST_ASSERT(ok);
    KTEST_ASSERT_EQ(during, before + 1);   // the SYN took a block
    KTEST_ASSERT_EQ(after, before);        // and the reset gave it back
}

// seg(), with an acknowledgment number.
static int seg_ack(uint8_t *out, uint32_t src, uint32_t dst, uint16_t sport,
                   uint32_t seq, uint32_t ack, uint8_t flags) {
    seg(out, src, dst, sport, seq, flags);
    for (int i = 0; i < 4; i++) out[8 + i] = (uint8_t)(ack >> (24 - i * 8));
    out[16] = out[17] = 0;
    uint8_t pseudo[12];
    for (int i = 0; i < 4; i++) {
        pseudo[i] = (uint8_t)(src >> (24 - i * 8));
        pseudo[4 + i] = (uint8_t)(dst >> (24 - i * 8));
    }
    pseudo[8] = 0; pseudo[9] = 6; pseudo[10] = 0; pseudo[11] = 20;
    uint16_t cs = net_htons(net_checksum_two(pseudo, 12, out, 20));
    k_memcpy(out + 16, &cs, 2);
    return 20;
}

KTEST("tcp", "an ACK for something our SYN never sent is answered with a reset") {
    struct net_device *dev = net_default_device();
    if (!dev || !dev->ip || !dev->netmask) KTEST_SKIP("no configured network device");
    // An on-link address nobody has, so our segments stop at ARP.
    uint32_t peer = (dev->ip & dev->netmask) | 0x64;
    if (peer == dev->ip) peer ^= 1;

    scheduler_preempt_disable();
    int c = tcp_open(0, PORT);
    int ok = c >= 0 && tcp_connect(c, peer, 40001) == 0;
    uint32_t r0 = tcp_out_rsts();
    uint8_t pkt[20];
    // A bare ACK for an old connection's bytes: what a peer's TIME_WAIT
    // half answers a reused port pair's SYN with. 12345 is our ISN + 1
    // with probability 2^-32.
    tcp_input(dev, peer, dev->ip, pkt, (uint32_t)seg_ack(pkt, peer, dev->ip, 40001, 5000, 12345, 0x10));
    uint32_t r1 = tcp_out_rsts();
    int st1 = tcp_state(c);
    // A SYN with no ACK acknowledges nothing, so it is not answered so.
    tcp_input(dev, peer, dev->ip, pkt, (uint32_t)seg_ack(pkt, peer, dev->ip, 40001, 6000, 0, 0x02));
    uint32_t r2 = tcp_out_rsts();
    if (c >= 0) tcp_release(c);
    scheduler_preempt_enable();

    KTEST_ASSERT(ok);
    KTEST_ASSERT_EQ(r1, r0 + 1);                    // the reset
    KTEST_ASSERT_EQ(st1, TCP_STATE_SYN_SENT);       // and our SYN still waits
    KTEST_ASSERT_EQ(r2, r1);
}

// A handshaken connection from `peer`, taken from a listener: its index, or
// -1. The caller holds the guard and releases both.
static int open_from(struct net_device *dev, uint32_t peer, uint16_t sport, int *lis) {
    uint8_t pkt[20];
    *lis = tcp_open(0, PORT);
    if (*lis < 0 || tcp_listen(*lis, 2) != 0) return -1;
    // The child is the listener's one pending block, found by tcp_accept()
    // once our third leg acks its SYN -- whose number only it knows.
    tcp_input(dev, peer, dev->ip, pkt, (uint32_t)seg(pkt, peer, dev->ip, sport, 1000, 0x02));
    for (int i = 0; i < 64; i++) {
        struct tcp_test_view v;
        if (i == *lis || tcp_state(i) != TCP_STATE_SYN_RCVD) continue;
        uint32_t ip = 0;
        tcp_peer(i, &ip, 0);
        if (ip != peer) continue;
        tcp_test_view(i, &v);
        tcp_input(dev, peer, dev->ip, pkt,
                  (uint32_t)seg_ack(pkt, peer, dev->ip, sport, 1001, v.snd_nxt, 0x10));
        break;
    }
    return tcp_accept(*lis);
}

#define SEC 1000000000ull

KTEST("tcp", "keepalive probes a silent peer, forgets it when heard, and gives up") {
    struct net_device *dev = net_default_device();
    if (!dev || !dev->ip || !dev->netmask) KTEST_SKIP("no configured network device");
    uint32_t peer = (dev->ip & dev->netmask) | 0x65;   // on-link, nobody's
    if (peer == dev->ip) peer ^= 1;

    // Each stage's view, asserted after the guard is down.
    struct tcp_test_view off, armed, early, probed, heard, last;
    int state_last = -1, err_last = 0, err_gone = 0;
    uint8_t pkt[20], buf[4];

    scheduler_preempt_disable();
    int lis, c = open_from(dev, peer, 40002, &lis);
    if (c >= 0) {
        tcp_test_view(c, &off);
        struct tcp_keepalive ka = { .on = 1, .idle_s = 100, .intvl_s = 50, .cnt = 2 };
        tcp_set_keepalive(c, &ka);
        tcp_test_view(c, &armed);
        tcp_test_age_keepalive(c, 90 * SEC);    // 90 of 100 s silent
        tcp_tick();
        tcp_test_view(c, &early);
        tcp_test_age_keepalive(c, 20 * SEC);
        tcp_tick();
        tcp_test_view(c, &probed);
        // The peer's answer to a probe: a bare ACK.
        tcp_input(dev, peer, dev->ip, pkt,
                  (uint32_t)seg_ack(pkt, peer, dev->ip, 40002, 1001, probed.snd_nxt, 0x10));
        tcp_test_view(c, &heard);
        // Silent for good: the idle time, then both probes' intervals.
        for (int i = 0; i < 2; i++) {
            tcp_test_age_keepalive(c, 100 * SEC);
            tcp_tick();
        }
        tcp_test_view(c, &last);
        state_last = tcp_state(c);
        err_last = tcp_recv(c, buf, sizeof buf);
        tcp_test_age_keepalive(c, 100 * SEC);
        tcp_tick();
        err_gone = tcp_recv(c, buf, sizeof buf);
        tcp_release(c);
    }
    if (lis >= 0) tcp_release(lis);
    scheduler_preempt_enable();

    KTEST_ASSERT(c >= 0);
    KTEST_ASSERT_EQ(off.ka_armed, 0);                     // off by default
    KTEST_ASSERT(armed.ka_armed && armed.ka_probes == 0);
    KTEST_ASSERT_EQ(early.ka_probes, 0);                  // not before the idle time
    KTEST_ASSERT_EQ(probed.ka_probes, 1);
    KTEST_ASSERT_EQ((int)(probed.snd_nxt - off.snd_nxt), 0);   // a probe takes no number
    KTEST_ASSERT(heard.ka_armed && heard.ka_probes == 0);
    KTEST_ASSERT_EQ(last.ka_probes, 2);
    KTEST_ASSERT_EQ(state_last, TCP_STATE_ESTABLISHED);   // asked twice, not over yet
    KTEST_ASSERT_EQ(err_last, -EAGAIN);
    KTEST_ASSERT_EQ(err_gone, -ECONNRESET);               // a blocked read ends
}

// --- two cards on one subnet ---------------------------------------------
//
// A second card, registered for the length of one test and always LISTED
// AFTER the real one, so "the first card whose subnet matches" is the wrong
// answer for everything addressed to it. Under the preemption guard
// throughout: netd never sees it.

static uint8_t g_out[NET_FRAME_MAX];   // the last IPv4 packet either card sent
static struct net_device *g_out_dev;
static int g_out_count;

static int keep_transmit(struct net_device *dev, const void *frame, uint32_t len) {
    const uint8_t *f = frame;
    if (len > ETH_HDR_LEN && f[12] == 0x08 && f[13] == 0x00) {
        k_memcpy(g_out, f + ETH_HDR_LEN, len - ETH_HDR_LEN);
        g_out_dev = dev;
        g_out_count++;
    }
    return 0;
}

static uint32_t out_src(void) {
    return (uint32_t)g_out[12] << 24 | (uint32_t)g_out[13] << 16 |
           (uint32_t)g_out[14] << 8 | g_out[15];
}

// Whether the transport checksum agrees with the addresses on the packet:
// one summed over another card's address is dropped by every real peer.
static int out_checksum_ok(void) {
    uint32_t len = (uint32_t)(g_out[2] << 8 | g_out[3]) - 20;
    uint8_t pseudo[12];
    k_memcpy(pseudo, g_out + 12, 8);
    pseudo[8] = 0; pseudo[9] = g_out[9];
    pseudo[10] = (uint8_t)(len >> 8); pseudo[11] = (uint8_t)len;
    return net_checksum_two(pseudo, 12, g_out + 20, len) == 0;
}

static struct net_device g_second = {
    .mac = { 0x02, 0, 0, 0, 0, 0x5E }, .transmit = keep_transmit,
};
static int (*g_first_transmit)(struct net_device *, const void *, uint32_t);

// The peer's hardware address, learned by both cards, so nothing sent to it
// waits on ARP.
static void learn_peer(struct net_device *dev, uint32_t peer) {
    uint8_t p[28] = { 0, 1, 0x08, 0, 6, 4, 0, 2, 0x02, 0, 0, 0, 0, 0x99 };   // a reply
    for (int i = 0; i < 4; i++) {
        p[14 + i] = (uint8_t)(peer >> (24 - i * 8));
        p[24 + i] = (uint8_t)(dev->ip >> (24 - i * 8));
    }
    arp_input(dev, p, sizeof p);
}

// The guard is held from here to second_end(). 0 when the table is full.
static int second_begin(struct net_device *dev, uint32_t peer) {
    scheduler_preempt_disable();
    g_second.driver = dev->driver;   // a declared one, or registering warns
    if (!net_register(&g_second)) { scheduler_preempt_enable(); return 0; }
    g_second.ip = (dev->ip & dev->netmask) | 0x5E;
    if (g_second.ip == dev->ip) g_second.ip ^= 1;
    g_second.netmask = dev->netmask;
    g_second.gateway = 0;
    g_first_transmit = dev->transmit;
    dev->transmit = keep_transmit;
    learn_peer(dev, peer);
    learn_peer(&g_second, peer);
    g_out_count = 0;
    g_out_dev = 0;
    return 1;
}

static void second_end(struct net_device *dev) {
    dev->transmit = g_first_transmit;
    net_unregister(&g_second);
    arp_flush_device(dev);   // the made-up peer
    scheduler_preempt_enable();
}

KTEST("tcp", "with two cards on one subnet, each address answers for itself") {
    struct net_device *dev = net_default_device();
    if (!dev || !dev->ip || !dev->netmask) KTEST_SKIP("no configured network device");
    uint32_t peer = (dev->ip & dev->netmask) | 0x65;
    if (!second_begin(dev, peer)) KTEST_SKIP("no room for a second card");
    uint32_t a = dev->ip, b = g_second.ip;

    int lis = tcp_open(0, PORT);
    int ok = lis >= 0 && tcp_listen(lis, 4) == 0;
    int before = live_blocks();
    uint8_t pkt[20];

    tcp_input(&g_second, peer, b, pkt, (uint32_t)seg(pkt, peer, b, 40010, 1000, 0x02));
    struct net_device *dev_b = g_out_dev;
    uint32_t src_b = out_src();
    int sum_b = out_checksum_ok(), sent_b = g_out_count;

    // THE SAME PEER AND PORTS TO THE OTHER ADDRESS is another conversation,
    // not a segment of the first.
    tcp_input(dev, peer, a, pkt, (uint32_t)seg(pkt, peer, a, 40010, 2000, 0x02));
    struct net_device *dev_a = g_out_dev;
    uint32_t src_a = out_src();
    int blocks = live_blocks();

    // A listener on one address does not take the other's.
    int only = tcp_open(a, PORT + 1);
    ok = ok && only >= 0 && tcp_listen(only, 4) == 0;
    int n = seg_to(pkt, peer, b, 40011, PORT + 1, 1000, 0x02);
    int took_b = tcp_input(&g_second, peer, b, pkt, (uint32_t)n);
    n = seg_to(pkt, peer, a, 40011, PORT + 1, 1000, 0x02);
    int took_a = tcp_input(dev, peer, a, pkt, (uint32_t)n);

    // And nothing broadcast opens a connection.
    int had = live_blocks();
    tcp_input(dev, peer, IP_BROADCAST, pkt,
              (uint32_t)seg(pkt, peer, IP_BROADCAST, 40012, 1000, 0x02));
    int bcast = live_blocks() - had;

    if (lis >= 0) tcp_close(lis);
    if (only >= 0) tcp_close(only);
    second_end(dev);

    KTEST_ASSERT(ok);
    KTEST_ASSERT_EQ(sent_b, 1);
    KTEST_ASSERT(dev_b == &g_second);
    KTEST_ASSERT_EQ(src_b, b);
    KTEST_ASSERT(sum_b);
    KTEST_ASSERT(dev_a == dev);
    KTEST_ASSERT_EQ(src_a, a);
    KTEST_ASSERT_EQ(blocks, before + 2);
    KTEST_ASSERT_EQ(took_b, 0);
    KTEST_ASSERT_EQ(took_a, 1);
    KTEST_ASSERT_EQ(bcast, 0);
}

KTEST("net", "a socket bound to an address sends from it and hears only it") {
    struct net_device *dev = net_default_device();
    if (!dev || !dev->ip || !dev->netmask) KTEST_SKIP("no configured network device");
    uint32_t peer = (dev->ip & dev->netmask) | 0x65;
    if (!second_begin(dev, peer)) KTEST_SKIP("no room for a second card");
    uint32_t a = dev->ip, b = g_second.ip;
    uint8_t buf[8] = "answer";

    int s = net_sock_open(NET_AF_INET, NET_SOCK_DGRAM, IP_PROTO_UDP);
    int bound = net_sock_bind(s, b, 7801, 0);
    int sent = net_sock_sendto(s, 0, peer, 9, buf, sizeof buf);
    struct net_device *via = g_out_dev;
    uint32_t src = out_src();
    int sum = out_checksum_ok();
    int other = net_sock_deliver_udp(dev, peer, 9, a, 7801, buf, sizeof buf);
    int bcast = net_sock_deliver_udp(dev, peer, 9, IP_BROADCAST, 7801, buf, sizeof buf);
    int own = net_sock_deliver_udp(&g_second, peer, 9, b, 7801, buf, sizeof buf);

    // A socket on any address is told which one was written to.
    int any = net_sock_open(NET_AF_INET, NET_SOCK_DGRAM, IP_PROTO_UDP);
    net_sock_bind(any, 0, 7802, 0);
    uint32_t at_b = 0, at_bcast = 0;
    net_sock_deliver_udp(&g_second, peer, 9, b, 7802, buf, sizeof buf);
    net_sock_deliver_udp(&g_second, peer, 9, IP_BROADCAST, 7802, buf, sizeof buf);
    net_sock_recvfrom(any, buf, sizeof buf, 0, 0, &at_b);
    net_sock_recvfrom(any, buf, sizeof buf, 0, 0, &at_bcast);
    int foreign = net_sock_bind(any, peer, 7803, 0);
    // And may answer from it, one send at a time.
    int as_b = net_sock_sendto(any, b, peer, 9, buf, sizeof buf);
    struct net_device *as_b_via = g_out_dev;
    uint32_t as_b_src = out_src();
    int as_peer = net_sock_sendto(any, peer, peer, 9, buf, sizeof buf);

    // The card with the address wins while it can reach the peer; past its
    // subnet this one has no gateway, and the ordinary route is taken.
    struct net_device *near = ipv4_route_from(b, peer, 0);
    struct net_device *plain = ipv4_route_from(0, peer, 0);
    struct net_device *far = ipv4_route_from(b, NET_IPV4(8, 8, 8, 8), 0);
    struct net_device *far_plain = ipv4_route(NET_IPV4(8, 8, 8, 8), 0);
    g_second.admin_down = 1;
    struct net_device *off = ipv4_route_from(b, peer, 0);
    // Out of the other card, and still from the address it is bound to.
    net_sock_sendto(s, 0, peer, 9, buf, sizeof buf);
    struct net_device *detour = g_out_dev;
    uint32_t detour_src = out_src();
    int detour_sum = out_checksum_ok();
    g_second.admin_down = 0;

    net_sock_close(s);
    net_sock_close(any);
    second_end(dev);

    KTEST_ASSERT_EQ(bound, 7801);
    KTEST_ASSERT_EQ(sent, (int)sizeof buf);
    KTEST_ASSERT(via == &g_second);
    KTEST_ASSERT_EQ(src, b);
    KTEST_ASSERT(sum);
    KTEST_ASSERT_EQ(other, 0);
    KTEST_ASSERT_EQ(bcast, 0);
    KTEST_ASSERT_EQ(own, 1);
    KTEST_ASSERT_EQ(at_b, b);
    KTEST_ASSERT_EQ(at_bcast, b);
    KTEST_ASSERT_EQ(foreign, -EADDRNOTAVAIL);
    KTEST_ASSERT_EQ(as_b, (int)sizeof buf);
    KTEST_ASSERT(as_b_via == &g_second);
    KTEST_ASSERT_EQ(as_b_src, b);
    KTEST_ASSERT_EQ(as_peer, -EADDRNOTAVAIL);
    KTEST_ASSERT(near == &g_second);
    KTEST_ASSERT(plain == dev);
    KTEST_ASSERT(far == far_plain);
    KTEST_ASSERT(off == dev);
    KTEST_ASSERT(detour == dev);
    KTEST_ASSERT_EQ(detour_src, b);
    KTEST_ASSERT(detour_sum);
}
