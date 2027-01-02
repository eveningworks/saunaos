// netd -- the network daemon: what a card is called, and which cards
// get an address.
//
// WHY THIS EXISTS RATHER THAN A BIGGER /bin/dhcp. Two jobs on this
// machine had no owner. Naming was the kernel's, which made a name a
// kernel policy nobody could change without a rebuild. And `dhcp -k`
// then supervised exactly ONE card, so the second card on a two-NIC machine
// held a lease nothing renewed -- its address expiring at whatever hour
// the server chose. Neither is a bug in dhcp; both are the shape of a
// program that is one card's client rather than the machine's.
//
// SO IT IS udev PLUS networkd, cut down. The kernel gives a card a
// bootstrap name from its MAC and validates a rename; the rules live in
// /etc/net.conf and are read HERE, in ring 3, which is the same split
// this project already made for NTP, DHCP and DNS. Linux does exactly
// this and for the same reason -- naming policy in a kernel is policy
// nobody can change.
//
// ONE PROCESS, N CARDS, NO THREADS. udhcp_step() advances one interface
// and returns when it wants to be called again, so the loop sleeps until
// the earliest deadline across every card. That is what a per-card
// /bin/dhcp could not do: a process per card would each need its own
// supervision, and a card with no cable would still be waiting out a
// ten-second carrier wait somebody else was queued behind.
#include <stdint.h>
#include "rt/sys.h"
#include "net_abi.h"
#include "query_abi.h"
#define CMD_FAILS_TO_STDOUT   // `log -u`, not dmesg
#include "base/cmd.h"
#include "base/uconf.h"
#include "net/udhcp.h"
#include "base/uchan.h"
#include "base/upeer.h"
#include "net/unetctl.h"
#include "net/unetlink.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NET_CONF "/etc/net.conf"
#define NO_CABLE_FAST_NS (30ull * 1000000000ull)
#define MAX_CARDS 4          // NET_MAX_DEVS; more would be a kernel change

// The whole of this daemon's per-card state. `known` is what stops a
// card being renamed or re-leased every time round the loop.
struct card {
    char name[NET_ABI_NAME_MAX];   // as the kernel calls it NOW
    uint64_t mac;
    int known;
    // ASKED FOR (`netctl renew`/`up`): lease even though the card holds
    // an address and no lease, which the loop otherwise reads as an
    // address set by hand. Cleared once a lease is bound.
    int forced;
    // The adapter settings last asked of the kernel from the file, so a
    // request it refuses is said once, not every pass.
    struct net_linkcfg link_asked;
    struct udhcp dhcp;
    int seen;                      // present in this pass's device list
    // What watchers were last told (net/unetctl.h's NETCTL_PHASE_*), and
    // since when. Starts UNMANAGED, so a card that is never leased costs
    // no event.
    uint32_t phase;
    uint64_t since_ns;
    // MEDIA SENSE, BY POLLING: what this pass saw, to notice a link that
    // came up and a card that re-registered (its counters start again).
    uint64_t last_rx, last_tx;
    int link_was_up;
};

static struct card g_cards[MAX_CARDS];
static int g_count;

// --- the rules ---------------------------------------------------------
//
// MOST SPECIFIC WINS, and the order is the whole rule: this card, then
// this socket, then this driver. A MAC names one adapter wherever it is
// plugged; a location names whatever is in a slot; a driver names a
// class of card. Anything not matched falls through to the scheme.
//
// The file is re-read on every pass rather than cached. It is under 2 KB
// and the pass is seconds apart, and the alternative is a daemon that
// has to be restarted to pick up an edit -- which is the thing a rules
// file exists to avoid.
// The ways a card can be addressed, most specific first: net/unetlink.h,
// which the adapter settings read in the same order.
#define card_key(d, i, slot, cap) unetlink_card_key((d), (i), (slot))
#define CARD_KEYS UNETLINK_CARD_KEYS

static int rule_name(const struct etc_config_buf *buf,
                     const struct query_netdev *d, char *out, uint32_t cap) {
    char key[24];
    for (int i = 0; i < CARD_KEYS; i++) {
        const char *k = card_key(d, i, key, sizeof key);
        if (!k || !*k) continue;
        // A `[<key>]` section with a `name`, then the FLAT `<key> =
        // <name>` line the file used before it had sections. Both are
        // read: an /etc written by an earlier build is still somebody's
        // machine, and a rule that silently stopped applying would show
        // up as a card that renamed itself back.
        if (etc_config_buf_get_in(buf, k, "name", out, cap) && out[0]) return 1;
        if (etc_config_buf_get(buf, k, out, cap) && out[0]) return 1;
    }

    // No explicit name: build one from the scheme. `kernel` is the
    // opt-out and is also what an unrecognised scheme falls back to --
    // a name nobody asked for is worse than the one already there.
    char scheme[16], prefix[16];
    if (!etc_config_buf_get(buf, "scheme", scheme, sizeof scheme) || !scheme[0])
        strlcpy(scheme, "mac", sizeof scheme);
    if (!etc_config_buf_get(buf, "prefix", prefix, sizeof prefix) || !prefix[0])
        strlcpy(prefix, "net", sizeof prefix);

    if (!strcmp(scheme, "mac")) {
        unsigned long long m = (unsigned long long)d->mac;
        snprintf(out, cap, "%s-%02llx%02llx%02llx", prefix,
                 (m >> 24) & 0xFF, (m >> 32) & 0xFF, (m >> 40) & 0xFF);
        return 1;
    }
    if (!strcmp(scheme, "location")) {
        // A card whose driver reports no location keeps what it has,
        // rather than being given a name that says nothing.
        if (!d->location[0]) return 0;
        snprintf(out, cap, "%s-%s", prefix, d->location);
        return 1;
    }
    if (!strcmp(scheme, "driver")) {
        snprintf(out, cap, "%s-%s", prefix, d->driver);
        return 1;
    }
    return 0;   // "kernel", or a scheme this does not know
}

// --- the loop ----------------------------------------------------------

static struct card *card_for(uint64_t mac) {
    // MATCHED ON THE MAC, not the name: a card this daemon renamed is
    // the same card under a name that has changed since the last pass,
    // and matching on the name would make it a new one every time.
    for (int i = 0; i < g_count; i++)
        if (g_cards[i].known && g_cards[i].mac == mac) return &g_cards[i];
    // A slot a departed card gave back first (end of each pass), so four
    // adapters plugged one after another do not fill the table for good.
    for (int i = 0; i < g_count; i++)
        if (!g_cards[i].known) { memset(&g_cards[i], 0, sizeof g_cards[i]); return &g_cards[i]; }
    if (g_count >= MAX_CARDS) return 0;
    return &g_cards[g_count++];
}

// Does this card get a lease? Its own `dhcp = yes|no` if it declares
// one, else the file's global `dhcp = all|none`.
//
// A per-card answer needs a per-card SECTION: before sections the card
// WAS the key, so a card could carry exactly one fact -- its name.
// --- the control channel (net/unetctl.h) --------------------------------

static struct uchan_server g_chan;
static int g_chan_open;

// NETCTL_WATCH clients -- the desktop's network item, and anything else
// that wants to see a card start asking. Grown as they come; a pid
// whose ring has gone is dropped by the scan or by a refused send.
static int *g_watch;
static int g_watch_n, g_watch_cap;

static void tell(int pid, const struct card *c, uint32_t phase) {
    struct netctl_event e;
    memset(&e, 0, sizeof e);
    memcpy(e.dev, c->name, sizeof e.dev);
    e.phase = phase;
    e.since_ns = c->since_ns;
    // A FULL INBOX DROPS THE EVENT: the watcher is a compositor that
    // drains once a second, and 64 slots is minutes of card changes.
    uchan_server_send(&g_chan, pid, &e, sizeof e);
}

static void unwatch(int pid) {
    for (int i = 0; i < g_watch_n; i++)
        if (g_watch[i] == pid) g_watch[i--] = g_watch[--g_watch_n];
}

static void watch(int pid) {
    unwatch(pid);   // a watcher that asks again is told everything again, once
    if (g_watch_n == g_watch_cap) {
        int cap = g_watch_cap ? g_watch_cap * 2 : 4;
        int *w = realloc(g_watch, sizeof *w * (size_t)cap);
        if (!w) return;
        g_watch = w;
        g_watch_cap = cap;
    }
    g_watch[g_watch_n++] = pid;
    for (int i = 0; i < g_count; i++)
        if (g_cards[i].known) tell(pid, &g_cards[i], g_cards[i].phase);
}

// SAID THE MOMENT IT CHANGES, before the exchange that follows: an
// exchange blocks this loop for seconds, and "asking" is exactly what a
// watcher wants to know during it.
static void set_phase(struct card *c, uint32_t phase) {
    if (c->phase == phase) return;
    c->phase = phase;
    c->since_ns = sys_monotonic_ns();
    for (int i = 0; i < g_watch_n; i++) tell(g_watch[i], c, phase);
}

static struct card *card_named(const char *name) {
    for (int i = 0; i < g_count; i++)
        if (g_cards[i].known && !strcmp(g_cards[i].name, name)) return &g_cards[i];
    return 0;
}

static void restart_lease(struct card *c) {
    uint8_t mac[6];
    for (int b = 0; b < 6; b++) mac[b] = (uint8_t)(c->mac >> (b * 8));
    udhcp_init(&c->dhcp, c->name, mac);   // INIT-REBOOT for the remembered address first
    c->forced = 1;
}

// Every verb is a syscall or two, so it is applied HERE and answered at
// once; the lease it starts is the next pass's (net/unetctl.h).
//
// WATCH is anyone's; a card up, down or renewed is the SEAT's or root's
// (NetworkManager's allow_active) -- a remote shell's account asks sudo.
static int control(int from, const struct netctl_msg *m) {
    if (m->verb == NETCTL_WATCH) { watch(from); return NETCTL_OK; }
    int who = uchan_server_peer_pid(&g_chan, from);   // `from` is the connection
    if (!upeer_root_or_seat(who)) {
        static unsigned refused;   // the first 8 logged: a loop must not flood the log
        if (++refused <= 8)
            printf("netd: refused verb %u from pid %d: not root or the seat%s\n", (unsigned)m->verb, who,
                   refused == 8 ? " (no more of these logged)" : "");
        return NETCTL_DENIED;
    }
    struct card *c = card_named(m->dev);
    if (!c) return NETCTL_NO_SUCH;
    struct query_netdev d;
    int down = 0;
    QUERY_FOREACH(QUERY_NETDEV, d, i)
        if (!strcmp(d.name, c->name)) down = (int)d.admin_down;
    switch (m->verb) {
    case NETCTL_RENEW:
        if (down) return NETCTL_REFUSED;
        printf("netd: %s: renewing, as asked\n", c->name);
        restart_lease(c);
        return NETCTL_OK;
    case NETCTL_DOWN:
        // THE ADDRESS STAYS, unused: the kernel routes nothing through a
        // card that is down (ipv4_route), and a card addressed by hand
        // or with dhcp = no has nobody to give it back on `up`. A leased
        // card asks again on `up`, the remembered address first.
        if (sys_net_admin(c->name, NET_IFC_DOWN) < 0) return NETCTL_REFUSED;
        printf("netd: %s: down, as asked\n", c->name);
        restart_lease(c);
        c->forced = 0;
        return NETCTL_OK;
    case NETCTL_UP:
        if (sys_net_admin(c->name, NET_IFC_UP) < 0) return NETCTL_REFUSED;
        printf("netd: %s: up, as asked\n", c->name);
        restart_lease(c);
        return NETCTL_OK;
    }
    return NETCTL_REFUSED;
}

static void serve_channel(void) {
    if (!g_chan_open) return;
    int gone[8];
    int n = uchan_server_scan(&g_chan, gone, 8);
    for (int i = 0; i < n && i < 8; i++) unwatch(gone[i]);
    int from;
    struct netctl_msg m;
    memset(&m, 0, sizeof m);   // a short message leaves no stack bytes behind
    while ((from = uchan_server_recv(&g_chan, &m, sizeof m)) != 0) {
        m.dev[sizeof m.dev - 1] = '\0';
        struct netctl_msg reply;
        memset(&reply, 0, sizeof reply);
        reply.verb = m.verb;
        reply.result = (uint32_t)control(from, &m);
        memcpy(reply.dev, m.dev, sizeof reply.dev);
        uchan_server_reply(&g_chan, from, &reply, sizeof reply);
    }
}

// THE FILE'S ADAPTER SETTINGS, RECONCILED EVERY PASS: what it names and
// the card does not do is asked for -- at boot, after a driver reload
// (the card comes back on its defaults), and after an edit by hand.
// A change made from netctl or the settings pages is applied AND saved,
// so it already matches and costs nothing here.
static void apply_link(struct card *c, const struct etc_config_buf *conf,
                       const struct query_netdev *d) {
    if (!d->link_caps) return;
    struct net_linkcfg want;
    int bad = 0;
    unetlink_load(conf, d, &want, &bad);
    uint32_t differ = 0;
    if ((want.which & NET_LINK_RATES) && want.rates != d->rates) differ |= NET_LINK_RATES;
    if ((want.which & NET_LINK_EEE) && want.eee != d->eee) differ |= NET_LINK_EEE;
    if ((want.which & NET_LINK_FLOW) && want.flow != d->flow) differ |= NET_LINK_FLOW;
    if ((want.which & NET_LINK_MODERATION) && want.moderation != d->moderation)
        differ |= NET_LINK_MODERATION;
    if (!differ) { memset(&c->link_asked, 0, sizeof c->link_asked); return; }
    want.which = differ;
    if (!memcmp(&want, &c->link_asked, sizeof want)) return;   // refused already
    c->link_asked = want;
    if (bad) printf("netd: %s: %d adapter setting(s) in %s not understood\n", d->name, bad, NET_CONF);
    if (sys_net_link(&want) < 0)
        printf("netd: %s: the driver refused the adapter settings in %s\n", d->name, NET_CONF);
    else
        printf("netd: %s: adapter settings from %s applied\n", d->name, NET_CONF);
}

static int wants_dhcp(const struct etc_config_buf *buf,
                      const struct query_netdev *d, const char *global) {
    char key[24], v[8];
    for (int i = 0; i < CARD_KEYS; i++) {
        const char *k = card_key(d, i, key, sizeof key);
        if (!k || !*k) continue;
        if (!etc_config_buf_get_in(buf, k, "dhcp", v, sizeof v) || !v[0]) continue;
        return strcmp(v, "no") != 0 && strcmp(v, "none") != 0 && strcmp(v, "0") != 0;
    }
    return strcmp(global, "all") == 0;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    udhcp_log_to_kernel(1);
    setvbuf(stdout, NULL, _IOLBF, 0);   // the application log is a pipe: a line at a time

    // Re-read every pass, so the last pass's document is freed first.
    struct etc_config_buf conf = {0};

    // THE CHANNEL, if it can be had. Without it netd still leases every
    // card; only `netctl renew|down|up` has nobody to ask.
    if (uchan_server_open(&g_chan, NETCTL_SERVICE) == 0) g_chan_open = 1;
    else printf("netd: no control channel -- netctl cannot reach this daemon\n");

    for (;;) {
        serve_channel();
        etc_config_buf_free(&conf);
        int have_conf = uconf_load(NET_CONF, &conf);

        char want_dhcp[8] = "all";
        if (have_conf) etc_config_buf_get(&conf, "dhcp", want_dhcp, sizeof want_dhcp);
        if (!want_dhcp[0]) strlcpy(want_dhcp, "all", sizeof want_dhcp);

        uint64_t next = sys_monotonic_ns() + 10ull * 1000000000ull;

        for (int i = 0; i < g_count; i++) g_cards[i].seen = 0;
        int listed = 0;
        struct query_netdev d;
        for (unsigned i = 0; ; i++) {
            if (sys_query_record(QUERY_NETDEV, i, &d, sizeof d) < (int)sizeof d) break;
            listed = 1;

            struct card *c = card_for(d.mac);
            if (!c) continue;
            // BACK UNDER THE KERNEL'S NAME: only this daemon renames, so
            // a known card whose name differs was unplugged and returned
            // quicker than a pass -- registered afresh, under the name the
            // kernel gives every new card. It is rediscovered: its rule
            // applies again and its lease starts over under that name.
            if (c->known && strcmp(c->name, d.name) != 0) {
                printf("netd: %s came back as %s\n", c->name, d.name);
                memset(c, 0, sizeof *c);
            }
            c->seen = 1;

            if (!c->known) {
                c->mac = d.mac;
                c->known = 1;
                strncpy(c->name, d.name, sizeof c->name - 1);

                char chosen[NET_ABI_NAME_MAX];
                if (have_conf && rule_name(&conf, &d, chosen, sizeof chosen) &&
                    strcmp(chosen, d.name) != 0) {
                    if (sys_net_rename(d.name, chosen) == 0) {
                        printf("netd: %s is now %s\n", d.name, chosen);
                        strncpy(c->name, chosen, sizeof c->name - 1);
                    } else {
                        // Refused: taken, or a shape a lease filename
                        // could not survive. Said out loud, because a
                        // rule that silently does nothing is worse than
                        // one that does not exist.
                        printf("netd: cannot name %s as %s\n", d.name, chosen);
                    }
                }

                uint8_t mac[6];
                for (int b = 0; b < 6; b++) mac[b] = (uint8_t)(d.mac >> (b * 8));
                udhcp_init(&c->dhcp, c->name, mac);
                // ONLY netd KNOWS A LEASE FROM AN ADDRESS SET BY HAND, and
                // one that was restarted has forgotten: unresumed, the lease
                // would run out unrenewed with its address still in use.
                if (d.ip && wants_dhcp(&conf, &d, want_dhcp))
                    printf("netd: %s: %s\n", c->name,
                           udhcp_resume(&c->dhcp, &d, sys_monotonic_ns())
                               ? "renewing the lease it holds"
                               : "its address was set by hand, or is link-local");
            }

            if (have_conf) apply_link(c, &conf, &d);

            // A LINK THAT CAME UP ASKS NOW. Windows and dhclient restart
            // DHCP on the link-up event; ring 3 has no such event, so the
            // edge is seen from here -- a link that was down and is not,
            // or counters that went BACKWARDS, which only a card replugged
            // and registered afresh does. Without it a card that had been
            // failing sat out a backoff of up to a minute with its cable
            // back in.
            {
                int up_now = !(d.link_known && !d.link_up);
                int replugged = d.rx_packets < c->last_rx || d.tx_packets < c->last_tx;
                if ((replugged || (up_now && !c->link_was_up)) && !d.admin_down)
                    udhcp_ask_now(&c->dhcp, sys_monotonic_ns());
                c->link_was_up = up_now;
                c->last_rx = d.rx_packets;
                c->last_tx = d.tx_packets;
            }

            if (!wants_dhcp(&conf, &d, want_dhcp)) { set_phase(c, NETCTL_PHASE_UNMANAGED); continue; }
            if (d.admin_down) { set_phase(c, NETCTL_PHASE_OFF); continue; }   // switched off on purpose

            // A card holding a lease whose kernel-side address is gone
            // is a card that LEFT AND CAME BACK -- its driver was
            // unloaded and reloaded -- and the lease is for a device
            // that no longer exists. Start it over.
            if (!d.ip && c->dhcp.state == UDHCP_BOUND) {
                uint8_t mac[6];
                for (int b = 0; b < 6; b++) mac[b] = (uint8_t)(d.mac >> (b * 8));
                udhcp_init(&c->dhcp, c->name, mac);
            }

            // CARRIER IS POLLED, NEVER WAITED ON. udhcp's own wait is
            // ten seconds, which is right for a command and would here
            // stall every other card behind a port with no cable in it.
            // A driver that cannot report carrier is not "down".
            if (d.link_known && !d.link_up) {
                udhcp_expire(&c->dhcp, sys_monotonic_ns());
                set_phase(c, NETCTL_PHASE_NO_CABLE);
                // A LINK THAT JUST WENT IS LOOKED AT EVERY SECOND for a
                // while: a card switched on renegotiates for seconds, and
                // its lease should not then wait out a ten-second pass.
                uint64_t now_ns = sys_monotonic_ns();
                if (now_ns - c->since_ns < NO_CABLE_FAST_NS && now_ns + 1000000000ull < next)
                    next = now_ns + 1000000000ull;
                continue;
            }
            // 169.254/16 IS NOT "BY HAND": it is udhcp's own fallback when
            // nobody answered, and asking stops there only if it is
            // mistaken for one -- a card up before its DHCP server stayed
            // self-assigned until somebody pressed Renew.
            int link_local = ((uint32_t)d.ip & 0xFFFF0000u) == 0xA9FE0000u;
            if (d.ip && !link_local && c->dhcp.state == UDHCP_INIT && !c->dhcp.lease.seconds &&
                !c->forced) {
                set_phase(c, NETCTL_PHASE_UNMANAGED);
                continue;   // addressed by hand: leave it alone
            }

            if (c->dhcp.state != UDHCP_BOUND) set_phase(c, NETCTL_PHASE_ASKING);
            uint64_t due = udhcp_step(&c->dhcp, sys_monotonic_ns());
            set_phase(c, c->dhcp.state == UDHCP_BOUND ? NETCTL_PHASE_BOUND : NETCTL_PHASE_ASKING);
            if (c->dhcp.state == UDHCP_BOUND) c->forced = 0;
            if (due < next) next = due;
        }

        // A card no longer listed has gone: its record is given back for
        // the next one. Its lease is on disk, so a return loses nothing.
        // An empty listing is a failed query, not every card leaving.
        for (int i = 0; listed && i < g_count; i++)
            if (g_cards[i].known && !g_cards[i].seen) {
                printf("netd: %s is gone\n", g_cards[i].name);
                set_phase(&g_cards[i], NETCTL_PHASE_GONE);
                g_cards[i].known = 0;
            }

        // Never longer than ten seconds even with nothing due, because a
        // card appearing or a cable going in is not an event this can
        // wait on -- there is no hot-plug notification to ring 3.
        uint64_t now = sys_monotonic_ns();
        uint64_t ms = next > now ? (next - now) / 1000000ull : 0;
        if (ms > 10000) ms = 10000;
        if (g_chan_open) uchan_server_wait(&g_chan, (int)(ms ? ms : 100));
        else sys_sleep_ms((int)(ms ? ms : 100));
    }
    return 0;
}
