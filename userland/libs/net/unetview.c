// The desktop's network card, as one view -- see net/unetview.h.
#include "net/unetview.h"
#include "net/unetctl.h"
#include "base/unum.h"
#include "rt/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NETD_RETRY_NS (5ull * 1000000000ull)
// A link that is down for this long after the switch went on is
// renegotiating, not unplugged.
#define NEGOTIATE_NS (20ull * 1000000000ull)
// The same for a card that just appeared (the desktop starting, an adapter
// plugged in), shorter: there, no cable at all is as likely.
#define APPEARED_NS (6ull * 1000000000ull)

// 169.254/16: udhcp's own address when no server answered -- "configured
// itself", not "on a network".
#define IS_LINK_LOCAL(ip) (((ip) & 0xFFFF0000u) == 0xA9FE0000u)

static void phase_put(struct unetview_watch *w, const struct netctl_event *e) {
    int i = 0;
    while (i < w->nphase && strcmp(w->phases[i].dev, e->dev)) i++;
    if (e->phase == NETCTL_PHASE_GONE) {
        if (i < w->nphase) w->phases[i] = w->phases[--w->nphase];
        return;
    }
    if (i == w->nphase) {
        if (w->nphase == w->cap) {
            int cap = w->cap ? w->cap * 2 : 4;
            struct unetview_phase *p = realloc(w->phases, sizeof *p * (size_t)cap);
            if (!p) return;
            w->phases = p;
            w->cap = cap;
        }
        w->nphase++;
        w->phases[i].asked = 0;
    }
    strlcpy(w->phases[i].dev, e->dev, sizeof w->phases[i].dev);
    w->phases[i].phase = e->phase;
    w->phases[i].since_ns = e->since_ns;
    if (e->phase == NETCTL_PHASE_ASKING) w->phases[i].asked = 1;   // kept past a BOUND in the same drain
}

static void netd_sync(struct unetview_watch *w, uint64_t now) {
    if (w->netd_up && now >= w->netd_next) {
        w->netd_next = now + NETD_RETRY_NS;
        if (!uchan_client_server_alive(&w->netd)) {
            uchan_client_close(&w->netd);
            w->netd_up = 0;
        }
    }
    if (!w->netd_up && now >= w->netd_next) {
        w->netd_next = now + NETD_RETRY_NS;
        w->nphase = 0;   // a new netd tells us everything again
        if (uchan_client_open(&w->netd, NETCTL_SERVICE) == 0) {
            struct netctl_msg m;
            memset(&m, 0, sizeof m);
            m.verb = NETCTL_WATCH;
            if (uchan_send(&w->netd, &m, sizeof m) == 0) w->netd_up = 1;
            else uchan_client_close(&w->netd);
        }
    }
    struct netctl_event e;
    while (w->netd_up && uchan_client_recv(&w->netd, &e, sizeof e)) {
        e.dev[sizeof e.dev - 1] = 0;
        phase_put(w, &e);
    }
}

void unetview_fmt_ip(char *out, unsigned cap, unsigned long long ip) {
    if (!ip) { strlcpy(out, "none", cap); return; }
    snprintf(out, cap, "%llu.%llu.%llu.%llu", (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
}

// Gb/s to one decimal, because 2.5 Gb/s is not 2 -- /bin/netctl's split.
void unetview_fmt_speed(char *out, unsigned cap, unsigned long long b) {
    if (!b) { out[0] = 0; return; }
    if (b >= 1000000000ull && b % 1000000000ull) {
        snprintf(out, cap, "%llu.%llu Gb/s", b / 1000000000ull, b % 1000000000ull / 100000000ull);
        unum_localize(out, (unsigned long)cap, 0);
    } else if (b >= 1000000000ull) snprintf(out, cap, "%llu Gb/s", b / 1000000000ull);
    else snprintf(out, cap, "%llu Mb/s", b / 1000000ull);
}

void unetview_fmt_rate(char *out, unsigned cap, unsigned long long bps) {
    if (bps >= 1000000ull) {
        snprintf(out, cap, "%llu.%llu MB/s", bps / 1000000ull, bps % 1000000ull / 100000ull);
        unum_localize(out, (unsigned long)cap, 0);
    } else if (bps >= 1000ull) {
        snprintf(out, cap, "%llu.%llu KB/s", bps / 1000ull, bps % 1000ull / 100ull);
        unum_localize(out, (unsigned long)cap, 0);
    } else snprintf(out, cap, "%llu B/s", bps);
}

// THE FIRST CARD THAT IS UP WITH AN ADDRESS, else the first device at all --
// unless the switch put a card down, which stays the one shown while it is.
static void read_devices(struct unetview *v, struct query_netdev *out, char *pin, unsigned pin_cap) {
    struct query_netdev d, best, pinned;
    int have_best = 0, have_pin = 0, count = 0;
    memset(v, 0, sizeof *v);
    memset(&best, 0, sizeof best);
    QUERY_FOREACH(QUERY_NETDEV, d, i) {
        int live = d.ip && !d.admin_down && !(d.link_known && !d.link_up);
        if (count == 0 || (!have_best && live)) { best = d; have_best = live; }
        if (pin && pin[0] && !strcmp(d.name, pin) && d.admin_down) { pinned = d; have_pin = 1; }
        count++;
    }
    if (have_pin) best = pinned;
    else if (pin && pin_cap) pin[0] = 0;   // back up, or gone: the view follows traffic again
    v->device_count = count;
    if (out) *out = best;
    if (!count) return;

    v->have_device = 1;
    v->link_known = best.link_known != 0;
    v->link_up = best.link_up != 0;
    v->link_bps = best.link_bps;
    v->admin_down = best.admin_down != 0;
    v->link_local = best.ip && IS_LINK_LOCAL((unsigned)best.ip);
    // CONNECTED MEANS AN ADDRESS ON A LINK NOT KNOWN TO BE DOWN: a card keeps
    // its address with the cable out, and link_known is 0 on QEMU's e1000.
    v->cable_out = v->link_known && !v->link_up;
    v->connected = best.ip != 0 && !v->link_local && !v->cable_out;
    strlcpy(v->name, best.name, sizeof v->name);
    strlcpy(v->driver, best.driver, sizeof v->driver);
    strlcpy(v->location, best.location, sizeof v->location);
    unetview_fmt_ip(v->ip, sizeof v->ip, best.ip);
    unetview_fmt_ip(v->mask, sizeof v->mask, best.netmask);
    unetview_fmt_ip(v->gw, sizeof v->gw, best.gateway);
    unsigned long long m = best.netmask;
    for (int b = 0; b < 32; b++) v->prefix += (int)((m >> b) & 1);
    unsigned long long mac = best.mac;
    snprintf(v->mac, sizeof v->mac, "%02llx:%02llx:%02llx:%02llx:%02llx:%02llx", mac & 0xFF, (mac >> 8) & 0xFF,
             (mac >> 16) & 0xFF, (mac >> 24) & 0xFF, (mac >> 32) & 0xFF, (mac >> 40) & 0xFF);
}

// AN ADDRESS netd IS STILL ASKING ABOUT IS NOT A CONNECTION: after a switch-on
// the card holds its old address while the server is asked again.
static void fill_phase(struct unetview_watch *w, struct unetview *v, uint64_t now) {
    if (!v->have_device || v->admin_down) { w->moving_until = 0; return; }
    v->negotiating = v->cable_out && now < w->on_until;
    v->connecting = v->negotiating;
    if (v->cable_out) { v->moving = v->connecting; return; }
    for (int i = 0; i < w->nphase; i++) {
        if (strcmp(w->phases[i].dev, v->name)) continue;
        if (w->phases[i].asked) {
            w->phases[i].asked = 0;
            w->moving_until = now + UNETVIEW_MOVING_MS * 1000000ull;
        }
        if (w->phases[i].phase != NETCTL_PHASE_ASKING) continue;
        v->asking = 1;
        v->connected = 0;
        v->asking_ms = now > w->phases[i].since_ns ? (now - w->phases[i].since_ns) / 1000000ull : 0;
        v->connecting = v->asking_ms < UNETVIEW_CONNECTING_S * 1000ull;
    }
    v->moving = v->connecting || now < w->moving_until;
}

void unetview_read(struct unetview_watch *w, struct unetview *v, struct query_netdev *dev, char *pin,
                   unsigned pin_cap) {
    read_devices(v, dev, pin, pin_cap);
    uint64_t now = sys_monotonic_ns();
    netd_sync(w, now);
    if (w->was_down && v->have_device && !v->admin_down) w->on_until = now + NEGOTIATE_NS;
    else if (!w->had_device && v->have_device) w->on_until = now + APPEARED_NS;
    w->had_device = v->have_device;
    w->was_down = v->have_device && v->admin_down;
    fill_phase(w, v, now);
}

int unetview_headline(const struct unetview *v, int down, char *title, unsigned tcap, char *sub, unsigned scap) {
    char speed[24];
    unetview_fmt_speed(speed, sizeof speed, v->link_bps);
    if (!v->have_device) {
        strlcpy(title, "No network device", tcap);
        strlcpy(sub, "Nothing to connect with", scap);
        return UNETVIEW_NONE;
    }
    if (down) {
        strlcpy(title, "Switched off", tcap);
        snprintf(sub, scap, "Wired, %s", v->name);
        return UNETVIEW_NONE;
    }
    if (v->connected) {
        strlcpy(title, "Connected", tcap);
        snprintf(sub, scap, "Wired, %s%s%s", v->name, speed[0] ? ", " : "", speed);
        return UNETVIEW_OK;
    }
    if (v->negotiating) {
        strlcpy(title, "Connecting...", tcap);
        snprintf(sub, scap, "Waiting for the link, %s", v->name);
        return UNETVIEW_OK;
    }
    if (v->connecting) {
        strlcpy(title, "Connecting...", tcap);
        snprintf(sub, scap, "Asking for an address, %s%s%s", v->name, speed[0] ? ", " : "", speed);
        return UNETVIEW_OK;
    }
    if (v->cable_out) {
        strlcpy(title, "Cable unplugged", tcap);
        snprintf(sub, scap, "Wired, %s", v->name);
        return UNETVIEW_WARN;
    }
    strlcpy(title, "No address", tcap);
    snprintf(sub, scap, "%s, %s%s%s", v->asking ? "Nobody answered" : "Waiting for one", v->name,
             speed[0] ? ", " : "", speed);
    return UNETVIEW_WARN;
}

void unetview_summary(const struct unetview *v, int down, char *out, unsigned cap) {
    if (!v->have_device) { strlcpy(out, "No network", cap); return; }
    if (down) { strlcpy(out, "Wired \xc2\xb7 off", cap); return; }
    snprintf(out, cap, "Wired \xc2\xb7 %s", v->connected ? v->ip : "not connected");
}

const char *unetview_icon(const struct unetview *v) {
    if (!v->have_device || v->admin_down) return "tray-network-off";
    if (v->connected) return "tray-network";
    return "tray-network-limited";
}
