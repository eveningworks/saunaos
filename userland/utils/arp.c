// arp -- who answers for which address on the local networks: the kernel's
// ARP cache (QUERY_ARP), one line per address, and forgetting one.
//
// AN ADDRESS NOBODY ANSWERS FOR IS LISTED TOO: it is the line that explains
// a failed connection, and the reason to have this command.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "rt/sys.h"
#include "base/uargs.h"
#include "net/unetview.h"
#include "net/uresolv.h"

static const char *o_delete;

static const struct uargs_opt OPTS[] = {
    { "delete", 'd', "ADDRESS", "forget one address; the next packet to it asks again", 0, &o_delete },
    { 0 },
};

static const struct uargs_prog PROG = {
    .name = "arp",
    .usage = "[-d ADDRESS]",
    .summary = "List which machine answers for each address on the local networks.",
    .opts = OPTS,
};

// "4 s ago", in the largest whole unit.
static void ago(char *out, size_t cap, uint64_t ms) {
    unsigned long long s = ms / 1000;
    if (!s) snprintf(out, cap, "just now");
    else if (s < 60) snprintf(out, cap, "%llu s ago", s);
    else if (s < 3600) snprintf(out, cap, "%llu min ago", s / 60);
    else snprintf(out, cap, "%llu h ago", s / 3600);
}

static void print_entry(const struct query_arp *e) {
    char ip[16], mac[18] = "-", when[32], state[64];
    unetview_fmt_ip(ip, sizeof ip, e->ip);
    ago(when, sizeof when, e->age_ms);
    if (e->state == QUERY_ARP_KNOWN) {
        snprintf(mac, sizeof mac, "%02x:%02x:%02x:%02x:%02x:%02x",
                 e->mac[0], e->mac[1], e->mac[2], e->mac[3], e->mac[4], e->mac[5]);
        snprintf(state, sizeof state, "confirmed %s%s", when, e->checking ? ", being checked" : "");
    } else if (e->state == QUERY_ARP_ASKING && e->age_ms < 1000) {
        snprintf(state, sizeof state, "no answer yet");
    } else {
        snprintf(state, sizeof state, "no answer, asked %s", when);
    }
    printf("%-15s  %-17s  %-15s  %s\n", ip, mac, e->dev, state);
}

static int forget(const char *text) {
    uint32_t ip;
    if (!uresolv_parse_ip(text, &ip)) return uargs_error(&PROG, "not an address: '%s'", text);
    // On every card that has it: two cards may each know a 192.168.1.1.
    struct query_arp e;
    int forgotten = 0;
    QUERY_FOREACH(QUERY_ARP, e, i) {
        if (e.ip != ip) continue;
        if (sys_net_arp_del(e.dev, ip) == 0) { forgotten++; i--; continue; }
        if (sys_errno() == ENOENT) continue;   // gone by itself meanwhile
        if (sys_errno() == EPERM) fprintf(stderr, "arp: only root may do that -- sudo arp -d %s\n", text);
        else fprintf(stderr, "arp: %s: %s\n", text, strerror(sys_errno()));
        return 1;
    }
    if (forgotten) return 0;
    fprintf(stderr, "arp: %s is not in the table\n", text);
    return 1;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc) return uargs_error(&PROG, "extra operand '%s'", a.argv[0]);
    if (o_delete) return forget(o_delete);

    struct query_arp e;
    int n = 0;
    QUERY_FOREACH(QUERY_ARP, e, i) {
        if (!n++) printf("%-15s  %-17s  %-15s  %s\n", "Address", "Hardware address", "Card", "State");
        print_entry(&e);
    }
    if (!n) puts("no addresses known");
    return 0;
}
