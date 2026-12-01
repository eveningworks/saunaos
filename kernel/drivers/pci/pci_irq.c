// Which line a PCI device's INTx pin arrives on, and a driver's handler
// attached to it -- see pci_internal.h.
//
// THE ORDER IS LINUX'S: the firmware's `_PRT` is evaluated by the AML
// interpreter, which comes up in kacpid after the probes have run
// (docs/decisions/kernel-hardware.md, "uACPI comes up in a kernel thread"). So a
// request made before then is QUEUED, the device polls meanwhile, and
// kacpid attaches it once the namespace is up (pci_intx_routing_known()).
// With no interpreter coming -- `acpi=noaml`, no tables, the 8259 -- the
// BIOS's `interrupt_line` answers at once, as before.
//
// EVERY ROUTE IS EVALUATED ONCE, ON KACPID, and cached by device: a probe
// or a ring-3 claim later reads the cache, so no AML runs outside the
// contexts uacpi_glue.c names. And every attach and release runs under
// g_lock, so a release waits out an attach in flight -- a driver's
// ready() therefore never calls back in here.
// driver-none: routing, drives nothing itself
#include "pci_internal.h"
#include "acpi.h"
#include "clocksource.h"
#include "errno.h"
#include "heap.h"
#include "irq.h"
#include "klog.h"
#include "kfmt.h"
#include "scheduler.h"
#include "spinlock.h"

struct intx_req {
    const struct pci_device *dev;
    irq_handler_fn handler;
    pci_intx_ready_fn ready;
    uint8_t line;           // IRQ_NONE until attached
    struct intx_req *next;
};

struct route {
    uint8_t line;           // IRQ_NONE for none
    uint8_t prt;            // from `_PRT`, with the trigger below
    uint8_t level, low;
};

static struct spinlock g_lock;
static struct intx_req *g_reqs;   // every live request, queued or attached
static int g_known;               // pci_intx_routing_known() has run
static struct route *g_routes;    // by pci_device_index(), when the namespace answered
static int g_nroutes;
static char g_known_chan;         // pci_intx_route_wait()'s sleepers

// The BIOS's routing for the 8259: an ISA-range line. On the I/O APIC
// the same input number carries it on every PC chipset QEMU models (the
// GSI handler fans a PIRQ out to both), which is what makes this the
// fallback when `_PRT` has nothing usable.
static uint8_t bios_line(const struct pci_device *dev) {
    uint8_t line = dev->interrupt_line;
    if (line == 0xFF || line == 0 || line >= 16) return IRQ_NONE;
    return line;
}

// Will kacpid answer later? Only while nothing has said it is done, the
// I/O APIC delivers (the 8259 has no use for `_PRT`), and an
// interpreter is coming.
static int routing_deferred(void) {
    return !__atomic_load_n(&g_known, __ATOMIC_ACQUIRE) && irq_on_ioapic() &&
           acpi_uacpi_wanted() && (acpi_get_state()->flags & ACPI_F_TABLES);
}

// kacpid only: evaluates AML, so never under g_lock.
static struct route evaluate(const struct pci_device *dev) {
    struct route r = { bios_line(dev), 0, 0, 0 };
    uint32_t gsi; int level, low;
    int rc = acpi_pci_route(dev->bus, dev->device, (uint8_t)(dev->interrupt_pin - 1),
                            &gsi, &level, &low);
    if (rc == 0 && gsi < IRQ_MAX) {
        r = (struct route){ (uint8_t)gsi, 1, (uint8_t)level, (uint8_t)low };
        klog_printf("pci: %02x:%02x.%u INT%c -> GSI %u by _PRT\n", dev->bus, dev->device,
                    dev->function, 'A' + dev->interrupt_pin - 1, gsi);
    } else if (rc == 0) {
        klog_printf("pci: %02x:%02x.%u: _PRT names GSI %u, beyond the routed range\n",
                    dev->bus, dev->device, dev->function, gsi);
    }
    return r;
}

// The answer once it is known: the cache, else the BIOS's line. The
// trigger of a `_PRT` GSI above 15 is set here, before anyone unmasks;
// one at or below is the MADT's and the ELCR's to say (irq.c).
static uint8_t route(const struct pci_device *dev) {
    int i = pci_device_index(dev);
    if (!irq_on_ioapic() || !g_routes || i < 0 || i >= g_nroutes) return bios_line(dev);
    const struct route *r = &g_routes[i];
    if (r->prt && r->line >= 16) irq_set_trigger(r->line, r->level, r->low);
    return r->line;
}

int pci_intx_route(const struct pci_device *dev, uint8_t *line) {
    *line = IRQ_NONE;
    if (!dev || !dev->interrupt_pin) return 0;
    if (routing_deferred()) return -EAGAIN;
    *line = route(dev);
    return 0;
}

int pci_intx_route_wait(const struct pci_device *dev, uint8_t *line, uint32_t ms) {
    uint64_t deadline = clocksource_now_ns() + (uint64_t)ms * 1000000ull;
    for (;;) {
        scheduler_wait_arm(&g_known_chan);
        int rc = pci_intx_route(dev, line);
        if (rc != -EAGAIN || clocksource_now_ns() >= deadline ||
            !scheduler_block_kernel_until(&g_known_chan, SCHED_WAIT_TIMER, deadline)) {
            scheduler_wait_disarm();
            if (rc == -EAGAIN) rc = pci_intx_route(dev, line);
            return rc;
        }
    }
}

// Under g_lock: the handler on the line, the pin let through, the line
// open -- then the driver arms its own device. A driver's handler meets
// a device that may still be polled; each copes with an interrupt it
// did not ask for, as a shared line already requires.
static void attach(struct intx_req *r, uint8_t line) {
    irq_register_handler(line, r->handler);
    pci_command_update(r->dev, 0, PCI_CMD_INTX_DISABLE);
    irq_unmask(line);
    r->line = line;
    if (r->ready) r->ready(r->dev, line);
}

int pci_intx_request(const struct pci_device *dev, irq_handler_fn handler,
                     pci_intx_ready_fn ready) {
    if (!dev || !handler || !dev->interrupt_pin) return -ENODEV;
    struct intx_req *r = kmalloc(sizeof *r);
    if (!r) return -ENOMEM;
    *r = (struct intx_req){ .dev = dev, .handler = handler, .ready = ready, .line = IRQ_NONE };

    spin_lock(&g_lock);
    int rc = 0;
    if (!routing_deferred()) {
        uint8_t line = route(dev);
        if (line == IRQ_NONE) rc = -ENODEV;
        else { attach(r, line); rc = 1; }
    }
    if (rc >= 0) { r->next = g_reqs; g_reqs = r; }
    spin_unlock(&g_lock);

    if (rc < 0) kfree(r);
    else if (rc == 0)
        klog_printf("pci: %02x:%02x.%u INT%c waits for the namespace's _PRT -- polled until then\n",
                    dev->bus, dev->device, dev->function, 'A' + dev->interrupt_pin - 1);
    return rc;
}

void pci_intx_release(const struct pci_device *dev, irq_handler_fn handler) {
    spin_lock(&g_lock);
    struct intx_req **pp = &g_reqs, *r = 0;
    for (; *pp; pp = &(*pp)->next)
        if ((*pp)->dev == dev && (*pp)->handler == handler) { r = *pp; break; }
    if (r) {
        *pp = r->next;
        uint8_t line = r->line;
        if (line != IRQ_NONE) {
            pci_command_update(dev, PCI_CMD_INTX_DISABLE, 0);
            // One handler may serve several devices on a line (two HDA
            // controllers, AHCI HBAs, xHCIs): it stays while another uses it.
            int same = 0;
            for (const struct intx_req *o = g_reqs; o; o = o->next)
                same |= o->line == line && o->handler == handler;
            if (!same) irq_unregister_handler(line, handler);
            // A line anything else still listens on -- another driver, a
            // ring-3 claim, the SCI -- stays open.
            if (!irq_has_handlers(line)) irq_mask(line);
        }
    }
    spin_unlock(&g_lock);
    if (r) kfree(r);
}

uint8_t pci_intx_line(const struct pci_device *dev, irq_handler_fn handler) {
    uint8_t line = IRQ_NONE;
    spin_lock(&g_lock);
    for (const struct intx_req *r = g_reqs; r; r = r->next)
        if (r->dev == dev && r->handler == handler) { line = r->line; break; }
    spin_unlock(&g_lock);
    return line;
}

void pci_intx_routing_known(int namespace_up) {
    if (__atomic_load_n(&g_known, __ATOMIC_ACQUIRE)) return;

    // Every pin's route, evaluated here once (AML, unlocked).
    struct route *routes = 0;
    int n = pci_device_count();
    if (namespace_up && irq_on_ioapic() && n > 0) {
        routes = kmalloc(sizeof *routes * (unsigned)n);
        if (!routes) klog_write("pci: no memory for the _PRT routes -- the BIOS's lines\n");
        for (int i = 0; routes && i < n; i++) {
            const struct pci_device *d = pci_device_at(i);
            routes[i] = d->interrupt_pin ? evaluate(d) : (struct route){ IRQ_NONE, 0, 0, 0 };
        }
    }

    spin_lock(&g_lock);
    g_routes = routes;
    g_nroutes = routes ? n : 0;
    __atomic_store_n(&g_known, 1, __ATOMIC_RELEASE);
    // Every queued request (line still IRQ_NONE) attached, or dropped.
    for (struct intx_req **pp = &g_reqs; *pp; ) {
        struct intx_req *r = *pp;
        if (r->line != IRQ_NONE) { pp = &r->next; continue; }
        uint8_t line = route(r->dev);
        if (line != IRQ_NONE) { attach(r, line); pp = &r->next; continue; }
        // The driver went on polled and is not told: one that cannot
        // work so (ac97, hda) will not interrupt. Said loudly.
        klog_printf(KLOG_WARN "pci: %02x:%02x.%u: no usable INTx line after all -- it stays polled\n",
                    r->dev->bus, r->dev->device, r->dev->function);
        *pp = r->next;
        kfree(r);
    }
    spin_unlock(&g_lock);
    scheduler_wake(&g_known_chan, 0);
}
