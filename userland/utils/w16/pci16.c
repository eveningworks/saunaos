// pci16.c -- the PCI bus a DOS program finds (docs/design/voodoo-design.md, "The card"): configuration
// mechanism 1 -- CF8h a dword address latch, CFCh-CFFh the addressed register's bytes -- and the PCI
// BIOS's INT 1Ah AH=B1h, both over one table of functions: a host bridge at 00:00.0 (the 440FX's IDs,
// as DOSBox and QEMU give) and the 3D card at 00:0B.0 while one is fitted. Nothing else is on the bus,
// so a scan finds the card where 3dfx's own PCI library looks for it.
//
// A DWORD AT CF8h IS THE LATCH; any narrower access there is not configuration (CF9h is a chipset's
// reset register) and floats, as on a 440FX. The data ports take any width at any of their four
// bytes, which select the register's bytes.
#include "dos16.h"

#define LATCH_ON 0x80000000u
#define CARD_DEV 0x0B                                   // the card's device number on bus 0

// The host bridge's configuration space: Intel 82441FX, a host bridge (class 06h 00h), header type 0.
static uint32_t bridge_read(unsigned reg) {
    switch (reg) {
    case 0x00: return 0x12378086u;
    case 0x04: return 0x02800006u;                      // memory and bus master on; fast back-to-back, medium DEVSEL
    case 0x08: return 0x06000002u;                      // revision 2
    default: return 0;
    }
}

// Bus 0's function `devfn` (device << 3 | function): 1 the bridge, 2 the card, 0 nothing there.
static int fn_at(const struct dos16 *d, unsigned bus, unsigned devfn) {
    if (bus != 0) return 0;
    if (devfn == 0) return 1;
    if (devfn == CARD_DEV << 3 && d->voodoo) return 2;
    return 0;
}

// The dword at `reg` of a function, all ones where nothing answers (a read master-aborts).
static uint32_t cfg_read(struct dos16 *d, unsigned bus, unsigned devfn, unsigned reg) {
    switch (fn_at(d, bus, devfn)) {
    case 1: return bridge_read(reg & 0xFC);
    case 2: return voodoo16_cfg_read(d, reg & 0xFC);
    default: return 0xFFFFFFFFu;
    }
}

static void cfg_write(struct dos16 *d, unsigned bus, unsigned devfn, unsigned reg, uint32_t v, uint32_t mask) {
    if (fn_at(d, bus, devfn) == 2) voodoo16_cfg_write(d, reg & 0xFC, v, mask);
}

int pci16_io(struct dos16 *d, uint16_t port, unsigned size, int out, uint32_t *val) {
    if (port < 0xCF8 || port > 0xCFF) return 0;
    uint32_t width = size >= 4 ? 0xFFFFFFFFu : (1u << 8 * size) - 1;
    if (port == 0xCF8 && size == 4) {
        if (out) d->pci_addr = *val & 0x80FFFFFCu;      // the enable bit, bus, device, function, register
        else *val = d->pci_addr;
        return 1;
    }
    if (port < 0xCFC || !(d->pci_addr & LATCH_ON)) {
        if (!out) *val = 0xFFFFFFFFu & width;
        return 1;
    }
    unsigned bus = d->pci_addr >> 16 & 0xFF, devfn = d->pci_addr >> 8 & 0xFF, reg = d->pci_addr & 0xFC;
    unsigned shift = 8 * (port - 0xCFCu);
    if (out) cfg_write(d, bus, devfn, reg, *val << shift, width << shift);
    else *val = cfg_read(d, bus, devfn, reg) >> shift & width;
    return 1;
}

// --- the PCI BIOS ----------------------------------------------------------------

enum { PCI_OK = 0x00, PCI_BAD_FUNCTION = 0x81, PCI_BAD_VENDOR = 0x83, PCI_NOT_FOUND = 0x86, PCI_BAD_REGISTER = 0x87 };

static int answer(struct dos16 *d, uint8_t ah) {
    struct cpu16 *c = &d->cpu;
    c->r[R_AX].w = (uint16_t)(ah << 8 | (c->r[R_AX].w & 0xFF));
    bios16_ret_flag(d, F_CF, ah != PCI_OK);
    return 0;
}

// The SI'th function (0 the first) whose dword at `reg` is `want` under `mask`: BH bus, BL devfn.
static int find(struct dos16 *d, unsigned reg, uint32_t want, uint32_t mask) {
    struct cpu16 *c = &d->cpu;
    unsigned index = c->r[R_SI].w;
    for (unsigned devfn = 0; devfn < 256; devfn++) {
        if (!fn_at(d, 0, devfn) || (cfg_read(d, 0, devfn, reg) & mask) != want) continue;
        if (index--) continue;
        c->r[R_BX].w = (uint16_t)devfn;                 // bus 0 in BH
        return answer(d, PCI_OK);
    }
    return answer(d, PCI_NOT_FOUND);
}

int pci16_int1a(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t al = (uint8_t)c->r[R_AX].w;
    unsigned bus = c->r[R_BX].w >> 8, devfn = c->r[R_BX].w & 0xFF, reg = c->r[R_DI].w;
    switch (al) {
    case 0x01:                                          // installation check: 2.10, mechanism 1, bus 0 the last
        c->r[R_DX].e = 0x20494350u;                     // "PCI "
        c->r[R_BX].w = 0x0210;
        c->r[R_CX].w &= 0xFF00;
        c->r[R_AX].w = 0x0001;
        bios16_ret_flag(d, F_CF, 0);
        return 0;
    case 0x02:                                          // a device: CX its ID, DX its vendor
        if (c->r[R_DX].w == 0xFFFF) return answer(d, PCI_BAD_VENDOR);
        return find(d, 0x00, (uint32_t)c->r[R_CX].w << 16 | c->r[R_DX].w, 0xFFFFFFFFu);
    case 0x03:                                          // a class: ECX's low 24 bits
        return find(d, 0x08, c->r[R_CX].e << 8, 0xFFFFFF00u);
    case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: {
        unsigned size = al == 0x08 || al == 0x0B ? 1 : al == 0x09 || al == 0x0C ? 2 : 4;
        if (reg > 0xFF || (reg & (size - 1))) return answer(d, PCI_BAD_REGISTER);
        uint32_t width = size == 4 ? 0xFFFFFFFFu : (1u << 8 * size) - 1, shift = 8 * (reg & 3);
        if (al <= 0x0A) {
            uint32_t v = cfg_read(d, bus, devfn, reg) >> shift & width;
            if (size == 4) c->r[R_CX].e = v;
            else if (size == 2) c->r[R_CX].w = (uint16_t)v;
            else c->r[R_CX].w = (uint16_t)((c->r[R_CX].w & 0xFF00) | v);
        } else {
            cfg_write(d, bus, devfn, reg, (c->r[R_CX].e & width) << shift, width << shift);
        }
        return answer(d, PCI_OK);
    }
    default:
        return answer(d, PCI_BAD_FUNCTION);
    }
}
