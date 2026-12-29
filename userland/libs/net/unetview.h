#ifndef ULIB_UNETVIEW_H
#define ULIB_UNETVIEW_H

#include <stdint.h>
#include "base/uchan.h"
#include "net_abi.h"
#include "query_abi.h"   // struct query_netdev

#ifdef __cplusplus
extern "C" {
#endif

// "Am I online?" as the desktop shows it: the one wired card that matters,
// read from QUERY_NETDEV, with what netd says it is doing about it -- the
// tray's icon (toywm) and the network card (the desktop shell) read it the
// same way, so the two cannot disagree. NetworkManager's "primary
// connection", by a rule small enough to say: the first card up with an
// address, else the first card at all.
//
// WATCHED, NEVER ASKED: netd can block for seconds in a DHCP exchange, so it
// PUSHES each card's phase (net/unetctl.h's NETCTL_WATCH) into an inbox
// drained by unetview_read(); a netd that is not there is looked for again
// every few seconds.
struct unetview {
    int  have_device;
    int  connected;          // has a routable address on a link not known to be down
    int  link_local;         // 169.254/16 -- an address, but nobody answered
    int  link_known, link_up;
    int  admin_down;         // switched off (`netctl down`)
    char name[NET_ABI_NAME_MAX];
    char ip[20], mask[20], gw[20];
    int  prefix;             // the netmask's length
    char location[16];
    char driver[20];
    char mac[20];
    unsigned long long link_bps;
    unsigned long long rx_rate, tx_rate;   // bytes a second, the last sample (the caller's)
    int  device_count;
    int  cable_out;          // the driver KNOWS the link is down
    int  negotiating;        // ...but the card was switched on, or appeared, moments ago
    int  asking;             // netd is asking for a lease: any address is unconfirmed
    int  connecting;         // negotiating, or asking for under UNETVIEW_CONNECTING_S
    unsigned long long asking_ms;   // for how long
    int  moving;             // connecting, or did within UNETVIEW_MOVING_MS: the icon's animation alone
};

// How long "Connecting..." lasts before an unanswered card says so.
#define UNETVIEW_CONNECTING_S 30
// How long an icon moves at least once a card began to ask. A remembered
// address is confirmed in milliseconds, between two looks of a reader that
// looks once a second: without it a connection made that fast shows nothing.
#define UNETVIEW_MOVING_MS 1500

// The netd watch and what it has said. Zeroed to start.
struct unetview_watch {
    struct uchan_client netd;
    int netd_up;
    uint64_t netd_next;
    struct unetview_phase { char dev[NET_ABI_NAME_MAX]; uint32_t phase; uint64_t since_ns; int asked; } *phases;
    int nphase, cap;
    uint64_t on_until;       // a link still down is negotiating until then
    uint64_t moving_until;
    int was_down, had_device;
};

// Reads the card now into *v (and its raw record into *dev, may be NULL).
// `pin`, if not empty, names a card switched off from here that stays the
// one shown while it is down; it is cleared when that card is up or gone.
void unetview_read(struct unetview_watch *w, struct unetview *v, struct query_netdev *dev,
                   char *pin, unsigned pin_cap);

// The state in a word, then how: "Connected" / "Wired, eth0, 1 Gb/s".
// `down` is the switch as shown (it may be ahead of the card). Returns what
// the header's badge says: UNETVIEW_OK (the accent), _NONE (nothing to
// report) or _WARN.
enum { UNETVIEW_OK, UNETVIEW_NONE, UNETVIEW_WARN };
int unetview_headline(const struct unetview *v, int down, char *title, unsigned tcap, char *sub, unsigned scap);

// "Wired · 10.0.2.15", "Wired · off", "No network".
void unetview_summary(const struct unetview *v, int down, char *out, unsigned cap);
// The tray icon's name: tray-network, -limited or -off.
const char *unetview_icon(const struct unetview *v);

void unetview_fmt_ip(char *out, unsigned cap, unsigned long long ip);
void unetview_fmt_speed(char *out, unsigned cap, unsigned long long bps);   // "2.5 Gb/s", "" for none
void unetview_fmt_rate(char *out, unsigned cap, unsigned long long bytes_per_s);

#ifdef __cplusplus
}
#endif

#endif
