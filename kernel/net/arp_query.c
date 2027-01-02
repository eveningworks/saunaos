// The ARP cache as queryable facts -- what `/bin/arp` reads. A LIST, the
// same shape as conn_log_query.c.
#include "query.h"
#include "net.h"
#include "string.h"
#include "initcall.h"

_Static_assert(sizeof(((struct query_arp *)0)->dev) == NET_NAME_MAX, "a card's name fits");

static int arp_fill(int index, void *out) {
    struct arp_entry_view v;
    if (!arp_cache_at(index, &v)) return 0;
    struct query_arp *r = out;
    k_memset(r, 0, sizeof *r);
    r->ip = v.ip;
    r->state = (uint64_t)v.state;
    r->checking = (uint64_t)v.checking;
    r->age_ms = v.age_ns / 1000000ull;
    k_memcpy(r->mac, v.mac, sizeof r->mac);
    k_strlcpy(r->dev, v.dev, sizeof r->dev);
    return 1;
}

static const struct query_provider arp_provider = {
    .cls = QUERY_ARP,
    .name = "arp",
    .record_size = sizeof(struct query_arp),
    .flags = QUERY_F_LIST,
    .count = arp_cache_count,
    .fill = arp_fill,
};

static void arp_query_init(void) { query_register(&arp_provider); }
INITCALL(arp_query_init, INIT_QUERY);
