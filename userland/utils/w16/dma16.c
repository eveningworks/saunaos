// dma16.c -- the AT's two 8237 DMA controllers (dos16.h): what a Sound
// Blaster's transfers go through. The first moves bytes on channels 0-3
// (ports 00h-0Fh), the second words on 4-7 (C0h-DFh, a register every other
// port); the page registers at 81h-8Fh give each channel its address bits
// 16-23. A program programs them as it would the chips, and reads the
// current address and count back to see where a transfer is -- games time
// their double buffers on it.
//
// THE DEVICE PULLS: nothing moves until a device asks (dma16_read/write),
// and then within the channel's 64 KiB page (128 KiB for a word channel) --
// the address wraps there and never carries into the page, as on the chip.
// Memory past what the machine has reads as FFh and takes no writes.
#include "dos16.h"

#include <string.h>

// The ports of channel `ch`'s page register, by channel.
static const uint8_t page_port[8] = { 0x87, 0x83, 0x81, 0x82, 0x8F, 0x8B, 0x89, 0x8A };

void dma16_init(struct dos16 *d) {
    memset(&d->dma, 0, sizeof d->dma);
    for (unsigned ch = 0; ch < 8; ch++) d->dma.ch[ch].masked = 1;
    d->dma.ch[4].masked = 0;                          // the cascade: the BIOS unmasked it
}

// A channel's linear address now.
static uint32_t lin(const struct pc16_dma_ch *c, unsigned ch) {
    if (ch < 4) return (uint32_t)c->page << 16 | c->addr;
    return (uint32_t)(c->page & 0xFE) << 16 | (uint32_t)c->addr << 1;
}

// One transfer done on `ch`: the address stepped, the count down, and at the terminal count the
// status bit set and either the channel reloaded (auto-init) or masked. 1 while it can go on.
static int step(struct dos16 *d, unsigned ch) {
    struct pc16_dma_ch *c = &d->dma.ch[ch];
    c->addr = (uint16_t)(c->addr + ((c->mode & 0x20) ? -1 : 1));
    if (c->count--) return 1;
    d->dma.status[ch >> 2] |= (uint8_t)(1u << (ch & 3));
    if (c->mode & 0x10) {
        c->addr = c->base_addr;
        c->count = c->base_count;
        return 1;
    }
    c->masked = 1;
    return 0;
}

// Whether `ch` will move data the way asked: unmasked, and its mode's direction (01 writes memory,
// 10 reads it; 00 verify moves nothing to or from it).
static int ready(const struct dos16 *d, unsigned ch, unsigned dir) {
    if (ch >= 8 || ch == 4) return 0;
    const struct pc16_dma_ch *c = &d->dma.ch[ch];
    return !c->masked && ((c->mode >> 2) & 3) == dir;
}

uint32_t dma16_left(const struct dos16 *d, unsigned ch, int write) {
    return ready(d, ch, write ? 1 : 2) ? d->dma.ch[ch].count + 1u : 0;
}

unsigned dma16_read(struct dos16 *d, unsigned ch, uint8_t *buf, unsigned n) {
    unsigned w = ch < 4 ? 1 : 2, done = 0;
    if (!ready(d, ch, 2)) return 0;
    while (done < n) {
        uint32_t a = lin(&d->dma.ch[ch], ch);
        for (unsigned i = 0; i < w; i++) buf[done * w + i] = a + i < DOS16_MEM_SIZE ? d->mem[a + i] : 0xFF;
        done++;
        if (!step(d, ch)) break;
    }
    return done;
}

unsigned dma16_write(struct dos16 *d, unsigned ch, const uint8_t *buf, unsigned n) {
    unsigned w = ch < 4 ? 1 : 2, done = 0;
    if (!ready(d, ch, 1)) return 0;
    while (done < n) {
        uint32_t a = lin(&d->dma.ch[ch], ch);
        for (unsigned i = 0; i < w; i++)
            if (a + i < DOS16_MEM_SIZE) d->mem[a + i] = buf[done * w + i];
        done++;
        if (!step(d, ch)) break;
    }
    return done;
}

// A controller's registers, by its own number (0-15): 0-7 a channel's address and count, then
// status/command, request, single mask, mode, flip-flop clear, master clear, mask clear, all masks.
static void reg_out(struct dos16 *d, unsigned ctl, unsigned r, uint8_t v) {
    struct pc16_dma *m = &d->dma;
    unsigned base = ctl * 4;
    if (r < 8) {
        struct pc16_dma_ch *c = &m->ch[base + r / 2];
        uint16_t *cur = r & 1 ? &c->count : &c->addr, *keep = r & 1 ? &c->base_count : &c->base_addr;
        *keep = m->ff[ctl] ? (uint16_t)((*keep & 0x00FF) | v << 8) : (uint16_t)((*keep & 0xFF00) | v);
        *cur = *keep;
        m->ff[ctl] ^= 1;
        return;
    }
    switch (r) {
    case 0x0A: m->ch[base + (v & 3)].masked = (v >> 2) & 1; return;
    case 0x0B: m->ch[base + (v & 3)].mode = v; return;
    case 0x0C: m->ff[ctl] = 0; return;
    case 0x0D:                                        // master clear: every channel masked
        m->ff[ctl] = 0;
        m->status[ctl] = 0;
        for (unsigned i = 0; i < 4; i++) m->ch[base + i].masked = 1;
        return;
    case 0x0E: for (unsigned i = 0; i < 4; i++) m->ch[base + i].masked = 0; return;
    case 0x0F: for (unsigned i = 0; i < 4; i++) m->ch[base + i].masked = (v >> i) & 1; return;
    default: return;                                  // the command register and software requests
    }
}

static uint8_t reg_in(struct dos16 *d, unsigned ctl, unsigned r) {
    struct pc16_dma *m = &d->dma;
    unsigned base = ctl * 4;
    if (r < 8) {
        const struct pc16_dma_ch *c = &m->ch[base + r / 2];
        uint16_t v = r & 1 ? c->count : c->addr;
        uint8_t b = m->ff[ctl] ? (uint8_t)(v >> 8) : (uint8_t)v;
        m->ff[ctl] ^= 1;
        return b;
    }
    if (r == 8) {                                     // status: the terminal counts, cleared by reading
        uint8_t st = m->status[ctl];
        m->status[ctl] = 0;
        return st;
    }
    if (r == 0x0F) {                                  // the masks (the 8237A-5's undocumented read)
        uint8_t v = 0xF0;
        for (unsigned i = 0; i < 4; i++) v |= (uint8_t)(m->ch[base + i].masked << i);
        return v;
    }
    return 0xFF;
}

int dma16_port(struct dos16 *d, uint16_t port, int out, uint8_t *v) {
    int ctl;
    unsigned r;
    if (port <= 0x0F) { ctl = 0; r = port; }
    else if (port >= 0xC0 && port <= 0xDF) {
        if (port & 1) return 0;
        ctl = 1;
        r = (port - 0xC0u) >> 1;
    } else if (port >= 0x81 && port <= 0x8F) {
        for (unsigned ch = 0; ch < 8; ch++)
            if (page_port[ch] == port) {
                if (out) d->dma.ch[ch].page = *v;
                else *v = d->dma.ch[ch].page;
                return 1;
            }
        return 0;
    } else return 0;
    // A program reading where a transfer is, or its terminal count, sees what the card has taken.
    if (!out && r <= 8) {
        sb16_advance(d, pc16_now_ns(d));
        gus16_advance(d, pc16_now_ns(d));
    }
    if (out) reg_out(d, (unsigned)ctl, r, *v);
    else *v = reg_in(d, (unsigned)ctl, r);
    return 1;
}
