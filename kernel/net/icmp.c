// ICMP: echo request answered, echo reply delivered to a socket, error
// reports sent -- "nothing is listening there" when UDP has nobody to
// deliver to, "gave up reassembling" when fragments stall -- and the ones
// that arrive handed to whoever sent the packet they are about.
//
// A REPORT IS A CLAIM BY A STRANGER, and the packet it quotes is the only
// evidence: it must be one WE sent, from the address the report came to,
// and the socket or connection has to match on both ends (a TCP one on
// the sequence number too, RFC 5927).
//
// THE REPLY IS THE REQUEST, EDITED. The identifier, sequence and
// payload all have to come back unchanged for the sender to match the
// reply to what it sent, so building a fresh message would mean
// copying every field anyway -- and forgetting one is a ping that
// times out against a machine that answered.
#include "net.h"
#include "netdev.h"
#include "string.h"
#include "heap.h"
#include "errno.h"

struct icmp_header {
    uint8_t  type;
    uint8_t  code;
    uint16_t checksum;
    uint16_t id;
    uint16_t seq;
} __attribute__((packed));

_Static_assert(sizeof(struct icmp_header) == 8, "ICMP echo header is 8 bytes on the wire");

// An error report's buffer: 8 bytes of ICMP, a header of up to 60 and
// the 8-byte quote.
#define ICMP_ERR_MAX (8 + 60 + 8)

// What a report carries back: the offending IPv4 header plus the first
// 8 bytes after it, which for UDP is the whole header -- so the sender
// can match the report to the socket that sent it. RFC 792's minimum,
// and every stack sends exactly this much.
#define UNREACH_QUOTE 8

static uint8_t g_msg[ICMP_ERR_MAX];

// What a report means to the sender, or 0 for one that is not an error.
static int error_of(uint8_t type, uint8_t code) {
    if (type == ICMP_TIME_EXCEEDED || type == ICMP_PARAM_PROBLEM) return EHOSTUNREACH;
    if (type != ICMP_DEST_UNREACHABLE) return 0;
    switch (code) {
    case 0: case 6: case 9: case 11: return ENETUNREACH;
    case 2: case 3: return ECONNREFUSED;   // the machine is there; the protocol or port is not
    case 4: return 0;                      // "fragmentation needed": DF is never set
    default: return EHOSTUNREACH;          // the host, or a filter on the way
    }
}

static uint16_t be16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t be32(const uint8_t *p) { return ((uint32_t)be16(p) << 16) | be16(p + 2); }

static void error_input(uint32_t src_ip, uint32_t dst_ip, uint8_t type, uint8_t code,
                        const uint8_t *q, uint32_t len) {
    int err = error_of(type, code);
    if (!err || len < 20 || (q[0] >> 4) != 4) return;
    uint32_t ihl = (uint32_t)(q[0] & 0x0F) * 4;
    if (ihl < 20 || len < ihl + UNREACH_QUOTE) return;
    if (be16(q + 6) & IP_FRAG_MASK) return;   // a later fragment: no transport header in it
    if (be32(q + 12) != dst_ip) return;

    const uint8_t *t = q + ihl;
    struct net_unreach u = {
        .proto = q[9], .local_ip = dst_ip, .remote_ip = be32(q + 16),
        .local_port = be16(t), .remote_port = be16(t + 2), .seq = be32(t + 4),
        .err = err, .by = src_ip, .what = (uint16_t)(type << 8 | code),
    };
    if (u.proto == IP_PROTO_TCP) { tcp_unreachable(&u); return; }
    if (u.proto == IP_PROTO_ICMP) {
        if (t[0] != ICMP_ECHO_REQUEST) return;   // never about another report
        u.local_port = be16(t + 4);
        u.remote_port = be16(t + 6);
    }
    net_sock_unreachable(&u);
}

void icmp_input(struct net_device *dev, uint32_t src_ip, uint32_t dst_ip,
                const uint8_t *pkt, uint32_t len) {
    if (len < sizeof(struct icmp_header)) return;
    if (net_checksum(pkt, len) != 0) return;

    struct icmp_header h;
    k_memcpy(&h, pkt, sizeof h);

    if (h.type == ICMP_ECHO_REQUEST) {
        // As large as the request, which reassembly lets reach 64 KiB --
        // so from the heap, and a reply that cannot be allocated is not
        // sent (the sender sees a lost ping, which is what it is).
        uint8_t *msg = kmalloc(len);
        if (!msg) return;
        k_memcpy(msg, pkt, len);
        struct icmp_header *r = (struct icmp_header *)msg;
        r->type = ICMP_ECHO_REPLY;
        r->checksum = 0;
        r->checksum = net_htons(net_checksum(msg, len));
        // From the address that was asked, which on the loopback is not
        // the device's one; a broadcast is answered from the card's.
        ipv4_output(dev, dst_ip == IP_BROADCAST ? 0 : dst_ip, src_ip, IP_PROTO_ICMP, msg, len);
        kfree(msg);
        return;
    }

    if (h.type == ICMP_ECHO_REPLY) net_sock_deliver(IP_PROTO_ICMP, src_ip, pkt, len);
    else error_input(src_ip, dst_ip, h.type, h.code, pkt + sizeof h, len - (uint32_t)sizeof h);
}

void icmp_send_error(struct net_device *dev, uint32_t dst_ip, uint8_t type,
                     uint8_t code, const uint8_t *ip_datagram, uint32_t ip_len) {
    // The report quotes the datagram AS IT ARRIVED -- header included,
    // options and all -- because what the sender matches against is the
    // header it sent, not one rebuilt from its fields.
    uint32_t ihl = (uint32_t)(ip_datagram[0] & 0x0F) * 4;
    if (ihl < 20 || ihl > ip_len) return;

    uint32_t after = ip_len - ihl;
    uint32_t quote = after < UNREACH_QUOTE ? after : UNREACH_QUOTE;
    uint32_t body = ihl + quote;
    if (sizeof(struct icmp_header) + body > sizeof g_msg) return;

    struct icmp_header *h = (struct icmp_header *)g_msg;
    h->type = type;
    h->code = code;
    h->checksum = 0;
    h->id = 0;      // "unused" in RFC 792, and it must be zero
    h->seq = 0;
    k_memcpy(g_msg + sizeof *h, ip_datagram, body);

    uint32_t total = (uint32_t)sizeof *h + body;
    h->checksum = net_htons(net_checksum(g_msg, total));
    uint32_t asked = net_ntohl(*(const uint32_t *)(ip_datagram + 16));   // as icmp_input()
    ipv4_output(dev, asked == IP_BROADCAST ? 0 : asked, dst_ip, IP_PROTO_ICMP, g_msg, total);
}
