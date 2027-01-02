// The loopback: what this machine sends to itself, 127.0.0.0/8 or any
// address one of its cards holds, handed straight back to the stack.
//
// A net_device like a card's, so TCP, UDP and ping need no second path,
// but NOT IN net.c's TABLE: there is nothing to configure or switch off,
// and every reader of that table (netd, Settings, the tray) means a card.
//
// A FRAME IS QUEUED, NEVER DELIVERED FROM THE SEND. The sender may be half
// way through a connection block or an IPv4 buffer that the answer needs;
// net_poll() delivers, as it does a card's. The queue is not net_rx()'s:
// that one has a single producer, the card's interrupt.
#include "net.h"
#include "netdev.h"
#include "scheduler.h"
#include "syscall_abi.h"   // SYS_RETRY
#include "string.h"
#include "errno.h"
#include "heap.h"

#define LO_NET     NET_IPV4(127, 0, 0, 0)
#define LO_MASK    NET_IPV4(255, 0, 0, 0)
#define LO_ADDR    NET_IPV4(127, 0, 0, 1)

// Linux's netdev_max_backlog, near enough. Reached only when nobody gets
// to run net_poll(): every send on the socket calls runs it.
#define LO_QUEUE_MAX 1024

struct lo_frame {
    struct lo_frame *next;
    uint32_t len;
    uint8_t data[];
};

// Under the preemption guard, both ends.
static struct lo_frame *g_head, *g_tail;
static int g_queued;

static int lo_transmit(struct net_device *dev, const void *frame, uint32_t len) {
    (void)dev;
    scheduler_preempt_disable();
    // Not -ENOSPC: net_tx() waits on that, and this queue cannot drain
    // while it does.
    struct lo_frame *f = g_queued < LO_QUEUE_MAX ? kmalloc(sizeof *f + len) : 0;
    if (f) {
        f->next = 0;
        f->len = len;
        k_memcpy(f->data, frame, len);
        if (g_tail) g_tail->next = f;
        else g_head = f;
        g_tail = f;
        g_queued++;
    }
    scheduler_preempt_enable();
    if (!f) return -ENOMEM;
    // As net_rx() does: a parked reader runs the stack itself.
    scheduler_wake(net_wait_chan(), SYS_RETRY);
    return 0;
}

static struct net_device g_lo = {
    .name = "lo",
    .driver = "loopback",
    .mtu = NET_MTU,
    .ip = LO_ADDR,
    .netmask = LO_MASK,
    .transmit = lo_transmit,
};

struct net_device *net_loopback(void) { return &g_lo; }

int net_addr_is_loopback(uint32_t ip) { return (ip & LO_MASK) == LO_NET; }

int net_addr_is_local(uint32_t ip) {
    return net_addr_is_loopback(ip) || net_device_by_ip(ip) != 0;
}

int net_loopback_pending(void) { return g_queued; }

int net_loopback_poll(int budget) {
    int n = 0;
    for (; n < budget; n++) {
        scheduler_preempt_disable();
        struct lo_frame *f = g_head;
        if (f) {
            g_head = f->next;
            if (!g_head) g_tail = 0;
            g_queued--;
        }
        scheduler_preempt_enable();
        if (!f) break;
        eth_input(&g_lo, f->data, f->len);
        kfree(f);
    }
    return n;
}
