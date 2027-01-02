// ARP: which MAC address answers for an IP, on Ethernet.
//
// The cache is a fixed table with a round-robin victim rather than an
// LRU, because a table this size on a network this size never reaches
// the point where the difference is measurable -- and an eviction
// policy that cannot be observed is one nobody can debug.
//
// AN ENTRY IS KEYED BY (device, IP), not by IP. Two cards on two
// subnets can each hold an entry for 192.168.1.1 and they are
// different machines; a cache keyed on the address alone silently
// sends one subnet's traffic at the other's gateway.
//
// A RESOLVED ENTRY IS CHECKED ONCE IT IS OLD, AND ONLY WHEN IT IS USED:
// the MAC behind an IP changes (a new router, a VM that moved). The old
// answer stays in use while a unicast request asks that MAC whether it is
// still there, so a check costs a sender nothing; ARP_PROBES unanswered
// and the address is broadcast for again. RFC 4861's STALE and PROBE, as
// Linux and Windows do for IPv4 too.
//
// NOBODY THERE IS AN ANSWER TOO. ARP_ASKS broadcasts a second apart, and
// a second after the last: the entry is FAILED and every sender hears
// EHOSTUNREACH until one more second has passed, so several connections to
// one dead machine all end together. The next sender after that starts
// over. Linux's NUD_FAILED, in the same three seconds.
//
// AN UNRESOLVED ADDRESS IS ALSO AN ENTRY, and that is what rate-limits
// the requests. Without it every caller retry emits a fresh broadcast:
// `ping` polls every 10 ms for a second, so two pings at an address
// nobody answers put ONE HUNDRED AND FOUR frames on the wire (measured,
// which is how this was found). Linux calls the same state INCOMPLETE
// and retransmits about once a second; the shape here is the same and
// the table is one field wider.
#include "net.h"
#include "netdev.h"
#include "clocksource.h"   // the ARP retransmit interval is real time
#include "string.h"
#include "errno.h"
#include "query_abi.h"     // QUERY_ARP_*, the states
#include "scheduler.h"     // the preemption guard around the cache

#define ARP_CACHE_MAX 16
#define ARP_RETRY_NS  (1000ull * 1000ull * 1000ull)   // one request a second
#define ARP_STALE_NS  (30ull * 1000ull * 1000ull * 1000ull)   // RFC 4861's REACHABLE_TIME
#define ARP_PROBES    3                               // ...and MAX_UNICAST_SOLICIT
#define ARP_ASKS      3                               // ...and MAX_MULTICAST_SOLICIT
// A search nobody has pursued for this long starts over: its old requests
// say nothing about now. Longer than TCP's slowest retry (TCP_RTO_MAX_MS),
// which is what pursues one for an open connection.
#define ARP_SEARCH_NS (10ull * 1000ull * 1000ull * 1000ull)

// The packet, for Ethernet/IPv4 only -- the general form carries
// variable-length addresses, and every field below assumes 6 and 4.
struct arp_packet {
    uint16_t htype, ptype;
    uint8_t  hlen, plen;
    uint16_t op;
    uint8_t  sender_mac[NET_MAC_LEN];
    uint32_t sender_ip;       // big-endian, as it sits on the wire
    uint8_t  target_mac[NET_MAC_LEN];
    uint32_t target_ip;
} __attribute__((packed));

_Static_assert(sizeof(struct arp_packet) == 28, "ARP packet is 28 bytes on the wire");

#define ARP_HTYPE_ETHERNET 1
#define ARP_OP_REQUEST     1
#define ARP_OP_REPLY       2

struct arp_entry {
    struct net_device *dev;   // NULL means the slot is free
    uint32_t ip;
    uint8_t mac[NET_MAC_LEN];
    uint8_t state;            // QUERY_ARP_*; `mac` means something when KNOWN
    uint8_t probes;           // requests since it was last confirmed
    uint64_t asked_ns;        // when the last request went out, or it FAILED
    uint64_t confirmed_ns;    // when the peer last said so itself
};

// Read and changed under the preemption guard: a lookup switched out half
// way could copy the MAC of whatever address took its slot meanwhile.
static struct arp_entry g_cache[ARP_CACHE_MAX];
static int g_victim;

static struct arp_entry *cache_find(struct net_device *dev, uint32_t ip) {
    for (int i = 0; i < ARP_CACHE_MAX; i++)
        if (g_cache[i].dev == dev && g_cache[i].ip == ip) return &g_cache[i];
    return 0;
}

// A free slot, or the round-robin victim. Never evicts a slot this
// resolution is about to fill.
static struct arp_entry *cache_slot(struct net_device *dev, uint32_t ip) {
    struct arp_entry *e = cache_find(dev, ip);
    if (e) return e;
    for (int i = 0; i < ARP_CACHE_MAX; i++)
        if (!g_cache[i].dev) { e = &g_cache[i]; break; }
    if (!e) {
        e = &g_cache[g_victim];
        g_victim = (g_victim + 1) % ARP_CACHE_MAX;
    }
    k_memset(e, 0, sizeof *e);
    e->dev = dev;
    e->ip = ip;
    e->state = QUERY_ARP_ASKING;
    return e;
}

static void cache_insert(struct net_device *dev, uint32_t ip, const uint8_t *mac) {
    if (!ip) return;
    scheduler_preempt_disable();
    struct arp_entry *e = cache_slot(dev, ip);
    k_memcpy(e->mac, mac, NET_MAC_LEN);
    e->state = QUERY_ARP_KNOWN;
    e->probes = 0;
    e->confirmed_ns = clocksource_now_ns();
    scheduler_preempt_enable();
}

// A peer announcing itself to somebody else (a gratuitous ARP): RFC 826
// updates an address already known and adds none.
static void cache_refresh(struct net_device *dev, uint32_t ip, const uint8_t *mac) {
    scheduler_preempt_disable();
    struct arp_entry *e = cache_find(dev, ip);
    if (e && e->state == QUERY_ARP_KNOWN) cache_insert(dev, ip, mac);
    scheduler_preempt_enable();
}

static void send_packet(struct net_device *dev, uint16_t op, uint32_t target_ip,
                        const uint8_t *target_mac, const uint8_t *dst_mac) {
    struct arp_packet p;
    p.htype = net_htons(ARP_HTYPE_ETHERNET);
    p.ptype = net_htons(ETH_TYPE_IPV4);
    p.hlen = NET_MAC_LEN;
    p.plen = 4;
    p.op = net_htons(op);
    k_memcpy(p.sender_mac, dev->mac, NET_MAC_LEN);
    p.sender_ip = net_htonl(dev->ip);
    k_memcpy(p.target_mac, target_mac, NET_MAC_LEN);
    p.target_ip = net_htonl(target_ip);
    eth_output(dev, dst_mac, ETH_TYPE_ARP, &p, sizeof p);
}

void arp_input(struct net_device *dev, const uint8_t *pkt, uint32_t len) {
    if (len < sizeof(struct arp_packet)) return;
    struct arp_packet p;
    k_memcpy(&p, pkt, sizeof p);   // the payload is not guaranteed aligned

    if (net_ntohs(p.htype) != ARP_HTYPE_ETHERNET) return;
    if (net_ntohs(p.ptype) != ETH_TYPE_IPV4) return;
    if (p.hlen != NET_MAC_LEN || p.plen != 4) return;

    uint32_t sender = net_ntohl(p.sender_ip);
    uint32_t target = net_ntohl(p.target_ip);

    // Learn from anything addressed to us, request or reply alike --
    // a host that asks for our address is one we are about to answer.
    if (sender && target == dev->ip) cache_insert(dev, sender, p.sender_mac);
    else if (sender) cache_refresh(dev, sender, p.sender_mac);

    if (net_ntohs(p.op) == ARP_OP_REQUEST && dev->ip && target == dev->ip)
        send_packet(dev, ARP_OP_REPLY, sender, p.sender_mac, p.sender_mac);
    else if (net_ntohs(p.op) == ARP_OP_REPLY && sender)
        cache_insert(dev, sender, p.sender_mac);
}

static int resolve_locked(struct net_device *dev, uint32_t ip, uint8_t out_mac[NET_MAC_LEN]) {
    static const uint8_t unknown[NET_MAC_LEN] = { 0, 0, 0, 0, 0, 0 };
    struct arp_entry *e = cache_find(dev, ip);
    uint64_t now = clocksource_now_ns();
    int waiting = e && now - e->asked_ns < ARP_RETRY_NS;   // one is already in flight

    if (e && e->state == QUERY_ARP_KNOWN) {
        int stale = now - e->confirmed_ns >= ARP_STALE_NS;
        if (!stale || waiting || e->probes < ARP_PROBES) {
            k_memcpy(out_mac, e->mac, NET_MAC_LEN);
            if (stale && !waiting) {
                e->probes++;
                e->asked_ns = now;
                send_packet(dev, ARP_OP_REQUEST, ip, unknown, e->mac);
            }
            return 1;
        }
        e->state = QUERY_ARP_ASKING;   // not there: ask everybody, below
        e->probes = 0;
    }
    if (waiting) return e->state == QUERY_ARP_FAILED ? -EHOSTUNREACH : 0;
    if (e && e->state == QUERY_ARP_ASKING && e->probes >= ARP_ASKS &&
        now - e->asked_ns < ARP_SEARCH_NS) {
        e->state = QUERY_ARP_FAILED;
        e->asked_ns = now;
        return -EHOSTUNREACH;
    }

    // OUR OWN ADDRESS IS ANNOUNCED, NOT LOOKED FOR (sys_net_arp_probe()):
    // no answer is the good one, and no entry waits for it.
    if (ip == dev->ip) {
        send_packet(dev, ARP_OP_REQUEST, ip, unknown, ETH_BROADCAST);
        return 0;
    }

    e = cache_slot(dev, ip);
    if (e->state == QUERY_ARP_FAILED || now - e->asked_ns >= ARP_SEARCH_NS) e->probes = 0;
    e->state = QUERY_ARP_ASKING;
    e->probes++;
    e->asked_ns = now;
    send_packet(dev, ARP_OP_REQUEST, ip, unknown, ETH_BROADCAST);
    return 0;
}

int arp_resolve(struct net_device *dev, uint32_t ip, uint8_t out_mac[NET_MAC_LEN]) {
    if (!dev || !ip) return 0;
    scheduler_preempt_disable();
    int r = resolve_locked(dev, ip, out_mac);
    scheduler_preempt_enable();
    return r;
}

int arp_cache_count(void) {
    int n = 0;
    for (int i = 0; i < ARP_CACHE_MAX; i++) if (g_cache[i].dev) n++;
    return n;
}

int arp_cache_at(int index, struct arp_entry_view *out) {
    if (!out || index < 0) return 0;
    int n = 0, found = 0;
    uint64_t now = clocksource_now_ns();
    scheduler_preempt_disable();
    for (int i = 0; i < ARP_CACHE_MAX && !found; i++) {
        const struct arp_entry *e = &g_cache[i];
        if (!e->dev || n++ != index) continue;
        int known = e->state == QUERY_ARP_KNOWN;
        out->ip = e->ip;
        if (known) k_memcpy(out->mac, e->mac, NET_MAC_LEN);
        else k_memset(out->mac, 0, NET_MAC_LEN);
        k_strlcpy(out->dev, e->dev->name, sizeof out->dev);
        out->state = e->state;
        out->checking = known && e->probes > 0;
        out->age_ns = now - (known ? e->confirmed_ns : e->asked_ns);
        found = 1;
    }
    scheduler_preempt_enable();
    return found;
}

int arp_forget(struct net_device *dev, uint32_t ip) {
    scheduler_preempt_disable();
    struct arp_entry *e = cache_find(dev, ip);
    if (e) k_memset(e, 0, sizeof *e);
    scheduler_preempt_enable();
    return e != 0;
}

void arp_test_age(struct net_device *dev, uint32_t ip, uint64_t ns) {
    struct arp_entry *e = cache_find(dev, ip);
    if (!e) return;
    e->confirmed_ns -= ns;
    e->asked_ns -= ns;
}

void arp_cache_flush(void) {
    k_memset(g_cache, 0, sizeof g_cache);
    g_victim = 0;
}

// One device's entries only -- what net_unregister() calls when a card
// is unplugged. Leaving them would be worse than untidy: the driver's
// struct is static and can be registered again, so a stale entry would
// be MATCHED by the same adapter replugged onto a different network,
// and its first frame sent to a MAC that is not there any more.
void arp_flush_device(const struct net_device *dev) {
    if (!dev) return;
    for (int i = 0; i < ARP_CACHE_MAX; i++)
        if (g_cache[i].dev == dev) g_cache[i].dev = 0;
}
