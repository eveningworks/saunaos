// PCI interrupt routing through uACPI (docs/design/aml-design.md, stage 4d):
// `_PRT` EVALUATED, a link's `_CRS` with it, after `\_PIC(1)` has told
// the firmware the I/O APIC delivers -- Linux's acpi_bus_init_irq() then
// acpi_pci_irq_lookup(). pci_irq.c asks; kacpid says when it may.
#include <uacpi/uacpi.h>
#include <uacpi/namespace.h>
#include <uacpi/resources.h>
#include <uacpi/status.h>
#include <uacpi/utilities.h>

#include "acpi.h"
#include "cpuinfo.h"   // the KTEST: QEMU or not
#include "errno.h"
#include "irq.h"
#include "klog.h"
#include "kfmt.h"
#include "ktest.h"
#include "pci_internal.h"
#include "uacpi_host.h"

static int g_routable;   // \_PIC told, the namespace may be asked

// --- finding the namespace node for a bus ----------------------------

struct root_find { uint8_t bus; uacpi_namespace_node *node; };

static uacpi_iteration_decision root_match(void *user, uacpi_namespace_node *node,
                                           uacpi_u32 depth) {
    (void)depth;
    struct root_find *f = user;
    uacpi_u64 bbn = 0;
    // No _BBN is bus 0 -- what a one-root machine's firmware leaves out.
    if (uacpi_eval_simple_integer(node, "_BBN", &bbn) != UACPI_STATUS_OK) bbn = 0;
    if ((uint8_t)bbn != f->bus) return UACPI_ITERATION_DECISION_CONTINUE;
    f->node = node;
    return UACPI_ITERATION_DECISION_BREAK;
}

// The host bridge whose base bus is `bus` (PNP0A08 is PCIe's, PNP0A03
// the conventional one, and a PCIe root names both).
static uacpi_namespace_node *root_for(uint8_t bus) {
    static const char *const hids[] = { "PNP0A08", "PNP0A03", UACPI_NULL };
    struct root_find f = { bus, UACPI_NULL };
    uacpi_find_devices_at(uacpi_namespace_root(), hids, root_match, &f);
    return f.node;
}

// The Device under `parent` whose _ADR names dev/fn.
static uacpi_namespace_node *child_by_adr(uacpi_namespace_node *parent, uint8_t dev, uint8_t fn) {
    uacpi_namespace_node *it = UACPI_NULL;
    while (uacpi_namespace_node_next_typed(parent, &it, UACPI_OBJECT_DEVICE_BIT) == UACPI_STATUS_OK) {
        uacpi_u64 adr;
        if (uacpi_eval_simple_integer(it, "_ADR", &adr) == UACPI_STATUS_OK &&
            ((adr >> 16) & 0xFFFF) == dev && (adr & 0xFFFF) == fn)
            return it;
    }
    return UACPI_NULL;
}

// The node that answers for `bus`: its root bridge, or the bridge device
// beneath its parent bus's node. Null when the firmware describes none.
static uacpi_namespace_node *bus_node(uint8_t bus, int depth) {
    if (depth > 8) return UACPI_NULL;
    const struct pci_device *br = pci_bridge_for_bus(bus);
    if (!br) return root_for(bus);
    uacpi_namespace_node *up = bus_node(br->bus, depth + 1);
    return up ? child_by_adr(up, br->device, br->function) : UACPI_NULL;
}

// --- a `_PRT` entry to a GSI -----------------------------------------

struct link_find {
    uint32_t want, seen;
    uint32_t gsi;
    int level, low, found, empty;
};

static void take(struct link_find *f, uint32_t gsi, uint8_t trig, uint8_t pol) {
    f->gsi = gsi;
    f->level = trig == UACPI_TRIGGERING_LEVEL;
    f->low = pol == UACPI_POLARITY_ACTIVE_LOW;
    f->found = 1;
}

// The entry's Source Index picks which interrupt descriptor of the link
// is meant; one with no interrupt in it is a link nobody enabled.
static uacpi_iteration_decision link_res(void *user, uacpi_resource *r) {
    struct link_find *f = user;
    if (r->type != UACPI_RESOURCE_TYPE_IRQ && r->type != UACPI_RESOURCE_TYPE_EXTENDED_IRQ)
        return UACPI_ITERATION_DECISION_CONTINUE;
    if (f->seen++ != f->want) return UACPI_ITERATION_DECISION_CONTINUE;
    if (r->type == UACPI_RESOURCE_TYPE_IRQ) {
        if (r->irq.num_irqs) take(f, r->irq.irqs[0], r->irq.triggering, r->irq.polarity);
    } else if (r->extended_irq.num_irqs) {
        take(f, r->extended_irq.irqs[0], r->extended_irq.triggering, r->extended_irq.polarity);
    }
    f->empty = !f->found;
    return UACPI_ITERATION_DECISION_BREAK;
}

static int link_irq(uacpi_namespace_node *link, uint32_t index,
                    uint32_t *gsi, int *level, int *low) {
    uacpi_resources *res = UACPI_NULL;
    if (uacpi_get_current_resources(link, &res) != UACPI_STATUS_OK) return -EIO;
    struct link_find f = { .want = index };
    uacpi_for_each_resource(res, link_res, &f);
    uacpi_free_resources(res);
    if (!f.found) {
        // Linux would _SRS one of _PRS's choices here; the BIOS's line
        // answers instead, as it did before the interpreter.
        if (f.empty)
            klog_printf("acpi: PCI link %.4s is disabled -- not enabled here\n",
                        uacpi_namespace_node_name(link).text);
        return -ENOENT;
    }
    *gsi = f.gsi; *level = f.level; *low = f.low;
    return 0;
}

// `dev`/`pin`'s entry in the `_PRT` of `node`. -ENOENT for no `_PRT` or
// no entry; -EIO when the firmware's method failed.
static int lookup(uacpi_namespace_node *node, uint8_t dev, uint8_t pin,
                  uint32_t *gsi, int *level, int *low) {
    uacpi_pci_routing_table *t = UACPI_NULL;
    uacpi_status st = uacpi_get_pci_routing_table(node, &t);
    if (st == UACPI_STATUS_NOT_FOUND) return -ENOENT;
    if (st != UACPI_STATUS_OK) return -EIO;
    int rc = -ENOENT;
    for (uacpi_size i = 0; i < t->num_entries; i++) {
        const uacpi_pci_routing_table_entry *e = &t->entries[i];
        if (((e->address >> 16) & 0xFFFF) != dev || e->pin != pin) continue;
        if (!e->source) {
            *gsi = e->index; *level = 1; *low = 1;   // a bare GSI is PCI's level/low
            rc = 0;
        } else {
            rc = link_irq(e->source, e->index, gsi, level, low);
        }
        break;
    }
    uacpi_free_pci_routing_table(t);
    return rc;
}

int acpi_pci_route(uint8_t bus, uint8_t dev, uint8_t pin,
                   uint32_t *gsi, int *level, int *low) {
    if (!__atomic_load_n(&g_routable, __ATOMIC_ACQUIRE)) return -ENODEV;
    if (pin > 3) return -ENOENT;
    // Up through the bridges, Linux's walk: the bus's own node answers if
    // its `_PRT` has the entry; otherwise the pin is SWIZZLED the way the
    // PCI-to-PCI bridge spec says, (pin + device) mod 4, onto the bridge.
    for (int hops = 0; hops < 8; hops++) {
        uacpi_namespace_node *node = bus_node(bus, 0);
        if (node) {
            int rc = lookup(node, dev, pin, gsi, level, low);
            if (rc != -ENOENT) return rc;
        }
        const struct pci_device *br = pci_bridge_for_bus(bus);
        if (!br) return -ENOENT;
        pin = (uint8_t)((pin + dev) & 3);
        dev = br->device;
        bus = br->bus;
    }
    return -ENOENT;
}

void acpi_uacpi_route_pci(void) {
    if (irq_on_ioapic()) {
        uacpi_status st = uacpi_set_interrupt_model(UACPI_INTERRUPT_MODEL_IOAPIC);
        if (st != UACPI_STATUS_OK) {
            // A `_PRT` would answer for the 8259 now: the BIOS's lines,
            // which is what they are for.
            klog_printf("uacpi: \\_PIC(1) failed: %s -- PCI keeps the BIOS's lines\n",
                        uacpi_status_to_string(st));
            pci_intx_routing_known(0);
            return;
        }
    }
    __atomic_store_n(&g_routable, 1, __ATOMIC_RELEASE);
    pci_intx_routing_known(1);
}

void acpi_uacpi_route_reset(void) {
    __atomic_store_n(&g_routable, 0, __ATOMIC_RELEASE);
}

// --- KTESTs ------------------------------------------------------------


static int under_hypervisor(void) {
    static struct cpu_info ci;   // large for a KTEST frame
    cpu_info_get(&ci);
    return cpu_has_feature(&ci, CPU_WORD_1_ECX, 31);
}

// The PCI host bridge at 00:00.0 says which QEMU chipset this is.
static int host_bridge_is(uint16_t device) {
    for (int i = 0; i < pci_device_count(); i++) {
        const struct pci_device *d = pci_device_at(i);
        if (!d->bus && !d->device && !d->function) return d->vendor_id == 0x8086 && d->device_id == device;
    }
    return 0;
}

KTEST("uacpi_prt", "every PCI pin routes by the evaluated _PRT, as each QEMU chipset routes it") {
    if (!__atomic_load_n(&g_routable, __ATOMIC_ACQUIRE))
        KTEST_SKIP("no namespace routing this boot (acpi=noaml, the 8259, or no interpreter)");
    int q35 = under_hypervisor() && host_bridge_is(0x29C0);
    int piix = under_hypervisor() && host_bridge_is(0x1237);
    int routed = 0, refused = 0;
    for (int i = 0; i < pci_device_count(); i++) {
        const struct pci_device *d = pci_device_at(i);
        if (!d->interrupt_pin) continue;
        uint32_t gsi = 0; int level = 0, low = 0;
        int rc = acpi_pci_route(d->bus, d->device, (uint8_t)(d->interrupt_pin - 1), &gsi, &level, &low);
        if (rc) {
            KTEST_ASSERT(rc == -ENOENT || rc == -EIO);
            refused++;
            continue;
        }
        routed++;
        // q35 in APIC mode routes through its GSI links, 16 and up: a
        // pin below 16 is the PIC-mode table -- \_PIC(1) never told.
        // Otherwise (PIIX, or either on the 8259: `nomsi`) the links read
        // the PIRQ registers the BIOS programmed, and it wrote the same
        // line into config space.
        if (q35 && irq_on_ioapic()) KTEST_ASSERT(gsi >= 16 && gsi < 24);
        else if (q35 || piix) KTEST_ASSERT_EQ(gsi, (uint32_t)d->interrupt_line);
    }
    klog_printf(KLOG_ERR "uacpi_prt: %d pin(s) routed by _PRT, %d refused%s\n", routed, refused,
                q35 ? " (QEMU q35)" : piix ? " (QEMU i440fx)" : "");
    KTEST_ASSERT(routed + refused > 0);
    if (q35 || piix) KTEST_ASSERT_EQ(refused, 0);   // QEMU describes every slot
}
