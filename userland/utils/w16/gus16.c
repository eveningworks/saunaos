// gus16.c -- a Gravis Ultrasound beside the Sound Blaster (dos16.h): the GF1's voices playing samples out
// of the card's own megabyte, its volume ramps, two timers and DMA, at 24xh and 34xh. Built from
// Gravis's UltraSound SDK 2.10 (chapter 2, the register map). The environment says where it is, as
// ULTRINIT left it: ULTRASND=240,3,3,5,5 and ULTRADIR (dos16.c) -- DOSBox's place for it, clear of the
// Sound Blaster's.
//
// THE CARD MIXES, THE PROGRAM DOES NOT: 14 to 32 voices, each a position moving through the card's memory
// between two addresses, stepped once a frame. A frame takes 1.62 microseconds a voice, so the card's rate
// FALLS as voices are enabled: 44100 Hz at 14, 19294 at 32, and a program computes its pitches from that.
//
// TIME IS EMULATED, as sb16.c's: every port access first brings the card up to pc16_now_ns()
// (gus16_advance()), and pc16.c ends a slice where the next interrupt falls (gus16_due()), so a voice
// reaching its end is heard of on time. Frames made are kept in a small ring that audio16.c reads ONE
// FRAME LATE, so the two it interpolates between are always both there.
//
// ONE CARD A PROCESS, not a field of struct dos16: a snapshot holds that struct whole, so growing it would
// turn every snapshot already taken stale. d->has_gus says the machine has it.
//
// Not built: the MIDI port's input and interrupts (its output goes nowhere, as with nothing plugged in),
// recording anything but silence, the joystick, and the later boards' mixer and CS4231 codec.
#include "dos16.h"
#include "dosfs16.h"
#include "dossnap16.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define NS 1000000000ull
#define RAM (1u << 20)
#define VOICES 32u
#define VOICE_HZ 617400u          // voices stepped a second, all of them together: 9878400 Hz / 16
#define RING 4096u                // frames kept: 93 ms at the fastest
#define POS_BITS 9                // a position is 20 address bits and 9 of fraction
#define POS_MASK ((RAM << POS_BITS) - 1)

// The voice control register's bits and, but for 04h, the volume ramp's.
#define V_STOPPED 0x01
#define V_STOP    0x02
#define V_16BIT   0x04
#define R_ROLL    0x04            // the ramp control's: the voice interrupts at its end and goes on past it
#define V_LOOP    0x08
#define V_BIDIR   0x10
#define V_IRQ     0x20
#define V_DOWN    0x40
#define V_PENDING 0x80

// The IRQ status port's (2x6h).
#define ST_T1 0x04
#define ST_T2 0x08
#define ST_WAVE 0x20
#define ST_RAMP 0x40
#define ST_DMA 0x80

struct voice {
    uint8_t ctl, rctl;            // registers 0 and 0Dh
    uint8_t rate, vstart, vend, pan;
    uint16_t fc;                  // the step a frame: 6 bits of address and 9 of fraction, from bit 1
    uint16_t vol;                 // 12 bits: 4 of exponent, 8 of mantissa
    uint32_t start, end, pos;     // POS_BITS of fraction
};

// A snapshot's section is this struct as it is: its layout is the file's.
struct gus {
    struct voice v[VOICES];
    uint8_t page, sel, lo;        // 3x2h, 3x3h, and a 16-bit register's low byte waiting for its high one
    uint8_t active;               // voices enabled, 14 to 32
    uint8_t reset;                // register 4Ch: bit 0 runs the card, 1 its output, 2 its interrupts
    uint8_t mix, latch_armed, irq_latch, dma_latch, board_reg, raised;   // 2x0h, 2xBh and 2xFh
    uint32_t dram;                // registers 43h and 44h: port 3x7h's address
    // The timers, an AdLib's at 2x8h and 2x9h but with interrupts (register 45h) and counts of their own.
    uint8_t t_ctl, t_count[2], t_run, t_mask, t_flags, t_irq, t_index;
    uint64_t t_due[2];
    // DMA into the card's memory (41h, 42h) or out of it, or recording (49h): one engine, `rec` whose it is.
    uint8_t dma_ctl, rec_ctl, rec_rate, dma_tc, rec_tc, dma_on, rec;
    uint16_t dma_addr;
    uint32_t dma_at;              // the byte of the card's memory the next transfer moves
    uint32_t dma_hz;              // transfers a second
    uint64_t dma_start, dma_done; // its stretch: from when, and how many since
    // Frames: number `made` is due at start_ns + (made - made0) * active / VOICE_HZ.
    uint64_t made, made0, start_ns;
    int32_t ring[RING][2];
};

static struct gus *g;
static uint8_t *g_ram;
static int32_t g_gain[4096];      // a volume register's level, out of 1 << 24
static int32_t g_pan[16][2];      // left and right of 4096

static void tables(void) {
    if (g_gain[4095]) return;
    // Exponent and mantissa: (256 + M) << E, so 16 steps of the ramp registers are 6 dB; 0 is silent.
    for (unsigned i = 1; i < 4096; i++) g_gain[i] = (int32_t)(256 + (i & 255)) << (i >> 8);
    // Constant power, 7 the middle: 0 is all left, 15 all right.
    for (int p = 0; p < 16; p++) {
        double a = (p <= 7 ? p / 14.0 : 0.5 + (p - 7) / 16.0) * M_PI / 2;
        g_pan[p][0] = (int32_t)lrint(cos(a) * 4096);
        g_pan[p][1] = (int32_t)lrint(sin(a) * 4096);
    }
}

// Everything register 4Ch's bit 0 clears: the voices silent and stopped, nothing pending.
static void reset_card(void) {
    for (unsigned i = 0; i < VOICES; i++) g->v[i] = (struct voice){ .ctl = V_STOPPED, .rctl = V_STOPPED, .pan = 7 };
    g->active = 14;
    g->t_ctl = g->t_run = g->t_mask = g->t_flags = g->t_irq = 0;
    g->dma_ctl = g->rec_ctl = g->dma_tc = g->rec_tc = g->dma_on = 0;
}

int gus16_install(struct dos16 *d) {
    tables();
    if (!g) {
        g = calloc(1, sizeof *g);
        g_ram = calloc(1, RAM);
        if (!g || !g_ram) {
            gus16_free(d);
            return -1;
        }
    } else {
        memset(g, 0, sizeof *g);
        memset(g_ram, 0, RAM);
    }
    reset_card();
    g->mix = 0x08 | 0x03;                              // ULTRINIT's: the latches driven (bit 1 mutes nothing here)
    g->irq_latch = 2;                                  // IRQ 5 and DMA 3, ULTRASND's
    g->dma_latch = 2;
    d->has_gus = 1;
    return 0;
}

void gus16_free(struct dos16 *d) {
    free(g);
    free(g_ram);
    g = 0;
    g_ram = 0;
    d->has_gus = 0;
}

char gus16_dir[16];

// A letter no drive has: an empty CD drive's (one of `cds`) is still the CD's.
static int is_free(char l, const char *cds) { return !w16_dos_root(l) && !strchr(cds, l); }

void gus16_drive(const char *host, const char *sf2, const char *cds) {
    char at[600];
    struct stat st;
    snprintf(gus16_dir, sizeof gus16_dir, "C:\\ULTRASND");
    if (w16_dos_path("C:\\ULTRASND\\MIDI", at, sizeof at, 0, 0, 0) == 0 && stat(at, &st) == 0 && S_ISDIR(st.st_mode)) return;
    gus16_dir[0] = 0;
    if (gus16_patches(host, sf2) < 0) {
        fprintf(stderr, "w16: no Ultrasound instrument files: no SoundFont, or no room in %s\n", host);
        return;
    }
    char l = 0;
    for (char k = 'Y'; k >= 'D'; k--) {                // there from before a restart that kept the drives
        const char *r = w16_dos_root(k);
        if (r && !strcmp(r, host)) l = k;
    }
    if (!l && is_free('U', cds)) l = 'U';
    for (char k = 'Y'; !l && k >= 'D'; k--) if (is_free(k, cds)) l = k;
    if (l && w16_dos_mount(l, host) == 0) snprintf(gus16_dir, sizeof gus16_dir, "%c:\\ULTRASND", l);
}

// --- interrupts ---------------------------------------------------------------------------

static uint8_t status(void) {
    uint8_t s = g->t_irq;
    for (unsigned i = 0; i < g->active; i++) {
        if (g->v[i].ctl & V_PENDING) s |= ST_WAVE;
        if (g->v[i].rctl & V_PENDING) s |= ST_RAMP;
    }
    if (g->dma_tc || g->rec_tc) s |= ST_DMA;
    return s;
}

// The card's line to the PIC: raised by an event, and DROPPED once nothing is pending, so a handler that
// took several events in one interrupt gets no empty one after it. Its own request alone: on the Sound
// Blaster's line, one of that card's still waiting stays.
static void irq_line(struct dos16 *d, int event) {
    static const uint8_t line[8] = { 0, 9, 5, 3, 7, 11, 12, 15 };
    int irq = line[g->irq_latch & 7];
    if (!irq || !(g->mix & 0x08)) return;
    if (!status()) {
        if (g->raised && !(irq == SB16_IRQ && (d->sb.irq8 || d->sb.irq16))) pc16_irq_drop(d, irq);
        g->raised = 0;
    } else if (event && (g->reset & 4)) {
        g->raised = 1;
        pc16_irq(d, irq);
    }
}

// --- voices -------------------------------------------------------------------------------

static int32_t sample_at(const struct voice *v, uint32_t a) {
    a &= RAM - 1;
    if (!(v->ctl & V_16BIT)) return (int8_t)g_ram[a] * 256;
    // 16-bit data is addressed in words WITHIN a 256 KiB bank: the top two bits stay where they are.
    a = (a & 0xC0000) | (a & 0x1FFFF) << 1;
    return (int16_t)(g_ram[a] | g_ram[a + 1] << 8);
}

// One frame of a position or a ramp moved: past `lo` or `hi` it loops, turns round or stops there.
// 1 when it met its limit.
static int limit(uint8_t *ctl, int64_t *at, int64_t lo, int64_t hi, int roll) {
    int64_t past = *ctl & V_DOWN ? lo - *at : *at - hi;
    if (past < 0) return 0;
    if (roll) return 1;                                // it goes on, in the same direction
    if (*ctl & V_LOOP) {
        if (hi > lo) past %= hi - lo;
        else past = 0;
        if (*ctl & V_BIDIR) *ctl ^= V_DOWN;
        *at = *ctl & V_DOWN ? hi - past : lo + past;
    } else {
        *at = *ctl & V_DOWN ? lo : hi;
        *ctl |= V_STOPPED;
    }
    return 1;
}

// The frames between a ramp's steps: 1, 8, 64 or 512.
static unsigned ramp_every(const struct voice *v) { return 1u << (v->rate >> 6) * 3; }

// One frame: every voice's sample at its volume, then the voices and ramps moved. 1 when one interrupts.
static int frame(int32_t out[2]) {
    int event = 0;
    int64_t l = 0, r = 0;
    for (unsigned i = 0; i < g->active; i++) {
        struct voice *v = &g->v[i];
        // A stopped voice still holds its sample: a program that leaves its volume up gets the level, as the card.
        if (!v->vol && (v->ctl & v->rctl & V_STOPPED)) continue;
        uint32_t a = v->pos >> POS_BITS;
        int32_t s = sample_at(v, a), f = (int32_t)(v->pos & ((1u << POS_BITS) - 1));
        if (f) s += (sample_at(v, a + 1) - s) * f / (1 << POS_BITS);
        int32_t x = (int32_t)((int64_t)s * g_gain[v->vol] / (1 << 24));
        l += x * (int64_t)g_pan[v->pan][0];
        r += x * (int64_t)g_pan[v->pan][1];
        if (!(v->ctl & (V_STOPPED | V_STOP))) {
            int64_t at = (int64_t)v->pos + (v->ctl & V_DOWN ? -(int64_t)(v->fc >> 1) : (v->fc >> 1));
            if (limit(&v->ctl, &at, v->start, v->end, v->rctl & R_ROLL) && (v->ctl & (V_IRQ | V_PENDING)) == V_IRQ) {
                v->ctl |= V_PENDING;
                event = 1;
            }
            v->pos = (uint32_t)at & POS_MASK;
        }
        if (!(v->rctl & (V_STOPPED | V_STOP)) && g->made % ramp_every(v) == 0) {
            int64_t at = (int64_t)v->vol + (v->rctl & V_DOWN ? -(v->rate & 63) : (v->rate & 63));
            if (limit(&v->rctl, &at, v->vstart << 4, v->vend << 4, 0) && (v->rctl & (V_IRQ | V_PENDING)) == V_IRQ) {
                v->rctl |= V_PENDING;
                event = 1;
            }
            v->vol = (uint16_t)(at < 0 ? 0 : at > 4095 ? 4095 : at);
        }
    }
    out[0] = (int32_t)(l / 4096);
    out[1] = (int32_t)(r / 4096);
    return event;
}

static uint64_t frame_ns(uint64_t i) {
    return g->start_ns + (uint64_t)(((unsigned __int128)(i - g->made0) * g->active * NS + VOICE_HZ - 1) / VOICE_HZ);
}

// --- timers ----------------------------------------------------------------------------------

static uint64_t t_period(int i) { return (256u - g->t_count[i]) * (i ? 320000ull : 80000ull); }

static int timers_to(uint64_t now) {
    int event = 0;
    for (int i = 0; i < 2; i++) {
        if (!(g->t_run & (1 << i)) || now < g->t_due[i]) continue;
        g->t_due[i] += ((now - g->t_due[i]) / t_period(i) + 1) * t_period(i);
        if (!(g->t_mask & (0x40 >> i))) g->t_flags |= (uint8_t)(0x40 >> i);
        if (g->t_ctl & (ST_T1 << i)) {
            g->t_irq |= (uint8_t)(ST_T1 << i);
            event = 1;
        }
    }
    return event;
}

// --- DMA -------------------------------------------------------------------------------------

static unsigned dma_channel(void) {
    static const uint8_t ch[8] = { 8, 1, 3, 5, 6, 7, 8, 8 };   // 8 none (dma16_left() answers 0 for it)
    unsigned second = g->dma_latch >> 3 & 7;                    // recording's own, unless the two are one
    return ch[g->rec && second && !(g->dma_latch & 0x40) ? second : g->dma_latch & 7];
}

static void dma_begin(uint64_t now, int rec) {
    g->rec = (uint8_t)rec;
    g->dma_on = 1;
    g->dma_start = now;
    g->dma_done = 0;
    if (rec) {
        g->dma_hz = 9878400u / (16u * (g->rec_rate + 2u)) * (g->rec_ctl & 2 ? 2 : 1);
        return;
    }
    g->dma_hz = 650000u / ((g->dma_ctl >> 3 & 3) + 1u);
    uint32_t a = (uint32_t)g->dma_addr << 4;
    g->dma_at = g->dma_ctl & 4 ? (a & 0xC0000) | (a & 0x1FFFF) << 1 : a;   // a word channel's: as sample_at()'s
}

// What the PC's channel has left for the transfer that is on; 0 while it is masked or set the other way.
static uint32_t pc_left(const struct dos16 *d) {
    return dma16_left(d, dma_channel(), g->rec || (g->dma_ctl & 2));
}

// The transfers due by `now`. 1 when the last of the PC's count went, with the card's interrupt for it on.
static int dma_to(struct dos16 *d, uint64_t now) {
    if (!g->dma_on || now < g->dma_start) return 0;
    unsigned ch = dma_channel(), w = ch < 4 ? 1 : 2;
    uint32_t left = pc_left(d);
    if (!left) {                                       // the PC's side not programmed yet: it moves when it is
        g->dma_start = now;
        g->dma_done = 0;
        return 0;
    }
    uint64_t due = (uint64_t)((unsigned __int128)(now - g->dma_start) * g->dma_hz / NS);
    uint8_t ctl = g->rec ? g->rec_ctl : g->dma_ctl;
    while (g->dma_done < due && left) {
        uint8_t buf[512];
        unsigned n = left < sizeof buf / w ? left : (unsigned)(sizeof buf / w), got;
        if (n > due - g->dma_done) n = (unsigned)(due - g->dma_done);
        if (g->rec) {                                  // silence: 80h, or 0 flipped to twos complement
            memset(buf, ctl & 0x80 ? 0x00 : 0x80, n * w);
            got = dma16_write(d, ch, buf, n);
        } else if (ctl & 2) {
            for (unsigned i = 0; i < n * w; i++) buf[i] = g_ram[(g->dma_at + i) & (RAM - 1)];
            got = dma16_write(d, ch, buf, n);
        } else {
            got = dma16_read(d, ch, buf, n);
            for (unsigned i = 0; i < got * w; i++) {
                // The top bit of each sample turned over: every byte's, or each word's high byte's.
                uint32_t a = g->dma_at + i;
                if ((ctl & 0x80) && (!(ctl & 0x40) || (a & 1))) buf[i] ^= 0x80;
                g_ram[a & (RAM - 1)] = buf[i];
            }
        }
        if (!got) return 0;
        if (!g->rec) g->dma_at = (g->dma_at + got * w) & (RAM - 1);
        g->dma_done += got;
        left -= got;
    }
    if (left) return 0;
    g->dma_on = 0;
    if (g->rec) g->rec_ctl &= (uint8_t)~1;
    else g->dma_ctl &= (uint8_t)~1;
    if (!(ctl & 0x20)) return 0;
    if (g->rec) g->rec_tc = 1;
    else g->dma_tc = 1;
    return 1;
}

// --- time ------------------------------------------------------------------------------------

void gus16_advance(struct dos16 *d, uint64_t now) {
    if (!d->has_gus || !g) return;
    int event = timers_to(now) | dma_to(d, now);
    if (g->reset & 1) {
        while (frame_ns(g->made) <= now) {
            int32_t *o = g->ring[g->made % RING];
            event |= frame(o);
            if (!(g->reset & 2)) o[0] = o[1] = 0;      // the output off: the voices move all the same
            g->made++;
        }
    }
    if (event) irq_line(d, 1);
}

// The frames until a position `gap` short of its limit has gone past it, `step` a time.
static uint64_t steps_to(int64_t gap, uint32_t step) {
    if (gap <= 0) return 1;
    return step ? ((uint64_t)gap + step - 1) / step : UINT64_MAX;
}

uint64_t gus16_due(const struct dos16 *d) {
    uint64_t due = UINT64_MAX;
    if (!d->has_gus || !g) return due;
    for (int i = 0; i < 2; i++)
        if ((g->t_run & (1 << i)) && (g->t_ctl & (ST_T1 << i)) && g->t_due[i] < due) due = g->t_due[i];
    if (g->dma_on) {
        uint32_t left = pc_left(d);
        uint64_t t = g->dma_start + (uint64_t)(((unsigned __int128)(g->dma_done + left) * NS + g->dma_hz - 1) / g->dma_hz);
        if (left && t < due) due = t;
    }
    if (!(g->reset & 1)) return due;
    uint64_t n = UINT64_MAX;                           // frames until the first voice interrupts
    for (unsigned i = 0; i < g->active; i++) {
        const struct voice *v = &g->v[i];
        if ((v->ctl & (V_IRQ | V_STOPPED | V_STOP | V_PENDING)) == V_IRQ) {
            int64_t gap = v->ctl & V_DOWN ? (int64_t)v->pos - v->start : (int64_t)v->end - v->pos;
            uint64_t k = steps_to(gap, v->fc >> 1);
            if (k < n) n = k;
        }
        if ((v->rctl & (V_IRQ | V_STOPPED | V_STOP | V_PENDING)) == V_IRQ) {
            int gap = v->rctl & V_DOWN ? v->vol - (v->vstart << 4) : (v->vend << 4) - v->vol;
            uint64_t k = steps_to(gap, v->rate & 63), every = ramp_every(v), to = (every - g->made % every) % every;
            if (k != UINT64_MAX && to + (k - 1) * every + 1 < n) n = to + (k - 1) * every + 1;
        }
    }
    if (n < 1u << 24) {                                // past six minutes no slice is waiting for it
        uint64_t t = frame_ns(g->made + n - 1);
        if (t < due) due = t;
    }
    return due;
}

void gus16_sample(const struct dos16 *d, uint64_t t, int32_t *l, int32_t *r) {
    *l = *r = 0;
    if (!d->has_gus || !g || !(g->reset & 1) || !g->made) return;
    // In frames since start_ns, 16 bits of fraction, and one frame back.
    int64_t q = t < g->start_ns ? 0 : (int64_t)((unsigned __int128)(t - g->start_ns) * VOICE_HZ * 65536u / NS / g->active);
    int64_t i = (int64_t)g->made0 + (q >> 16) - 1;
    int32_t f = (int32_t)(q & 0xFFFF);
    int64_t last = (int64_t)g->made - 1;
    if (i < 0) return;
    if (i > last) i = last, f = 0;
    if (last - i >= (int64_t)RING - 1) return;
    const int32_t *a = g->ring[i % RING], *b = i < last ? g->ring[(i + 1) % RING] : a;
    *l = a[0] + (int32_t)((int64_t)(b[0] - a[0]) * f / 65536);
    *r = a[1] + (int32_t)((int64_t)(b[1] - a[1]) * f / 65536);
}

// --- registers ---------------------------------------------------------------------------------

// An address register pair's halves: the high one bits 19-7, the low one bits 6-0 and the fraction, of
// which start and end keep four bits and the position all nine.
static void addr_hi(uint32_t *a, uint16_t v) { *a = (*a & 0xFFFF) | (uint32_t)(v & 0x1FFF) << 16; }
static void addr_lo(uint32_t *a, uint16_t v, uint16_t keep) { *a = (*a & ~0xFFFFu) | (v & keep); }

// Frames are counted from here: before the number of voices, and so the rate, changes, and as the card starts.
static void restretch(uint64_t now) {
    g->start_ns = now;
    g->made0 = g->made;
}

static void ctl_write(uint8_t *ctl, uint8_t v) {
    // Bit 1 stops it. An interrupt not enabled is not pending either; one enabled keeps what it had.
    uint8_t keep = v & V_IRQ ? *ctl & V_PENDING : 0;
    *ctl = (uint8_t)((v & 0x7F) | keep | (v & V_STOP ? V_STOPPED : 0));
}

static void sounded(struct dos16 *d) {
    d->audio.used = 1;
    dos16_used(d, DOS16_USE_GUS, 0);
}

// dispatch-ok: the GF1's register file is fixed, and each case is that register's line or two.
static void reg_write(struct dos16 *d, uint16_t w) {
    struct voice *v = &g->v[g->page & 31];
    uint8_t b = (uint8_t)(w >> 8);                     // an 8-bit register's value is the high port's
    uint64_t now = pc16_now_ns(d);
    switch (g->sel) {
    case 0x00:
        ctl_write(&v->ctl, b);
        if (!(v->ctl & V_STOPPED)) sounded(d);
        break;
    case 0x01: v->fc = w; return;
    case 0x02: addr_hi(&v->start, w); return;
    case 0x03: addr_lo(&v->start, w, 0xFFE0); return;
    case 0x04: addr_hi(&v->end, w); return;
    case 0x05: addr_lo(&v->end, w, 0xFFE0); return;
    case 0x06: v->rate = b; return;
    case 0x07: v->vstart = b; return;
    case 0x08: v->vend = b; return;
    case 0x09: v->vol = w >> 4; return;
    case 0x0A: addr_hi(&v->pos, w); return;
    case 0x0B: addr_lo(&v->pos, w, 0xFFFF); return;
    case 0x0C: v->pan = b & 15; return;
    case 0x0D: ctl_write(&v->rctl, b); break;
    case 0x0E: {
        unsigned n = (b & 63) + 1u;
        n = n < 14 ? 14 : n > VOICES ? VOICES : n;
        if (n != g->active) restretch(now);
        g->active = (uint8_t)n;
        return;
    }
    case 0x41:
        if (!g->rec) g->dma_on = 0;
        g->dma_ctl = b;
        if (b & 1) dma_begin(now, 0);
        return;
    case 0x42: g->dma_addr = w; return;
    case 0x43: g->dram = (g->dram & 0xF0000) | w; return;
    case 0x44: g->dram = (g->dram & 0xFFFF) | (uint32_t)(b & 15) << 16; return;
    case 0x45:
        g->t_ctl = b;
        g->t_irq &= b & (ST_T1 | ST_T2);              // turned off is how a handler takes one
        break;
    case 0x46: g->t_count[0] = b; return;
    case 0x47: g->t_count[1] = b; return;
    case 0x48: g->rec_rate = b; return;
    case 0x49:
        if (g->rec) g->dma_on = 0;
        g->rec_ctl = b;
        if (b & 1) dma_begin(now, 1);
        return;
    case 0x4C:
        if (!(b & 1)) reset_card();
        else if (!(g->reset & 1)) restretch(now);
        g->reset = b & 7;
        irq_line(d, status() != 0);                    // interrupts let through: one waiting is heard now
        return;
    default: return;                                   // 4Bh the joystick's trim, and nothing else
    }
    irq_line(d, 0);
}

// 8Fh: a voice that interrupted, one a read, its flags CLEARED by the read; E0h when there is none.
static uint8_t irq_source(struct dos16 *d) {
    for (unsigned i = 0; i < g->active; i++) {
        struct voice *v = &g->v[i];
        if (!((v->ctl | v->rctl) & V_PENDING)) continue;
        uint8_t s = (uint8_t)(i | 0x20 | (v->ctl & V_PENDING ? 0 : 0x80) | (v->rctl & V_PENDING ? 0 : 0x40));
        v->ctl &= (uint8_t)~V_PENDING;
        v->rctl &= (uint8_t)~V_PENDING;
        irq_line(d, 0);
        return s;
    }
    return 0xE0;
}

// A register's value, an 8-bit one's in the high byte; `take` for the high port, whose read is what
// clears an interrupt (a word read is both ports).
// dispatch-ok: as reg_write().
static uint16_t reg_read(struct dos16 *d, int take) {
    const struct voice *v = &g->v[g->page & 31];
    uint8_t b;
    switch (g->sel) {
    case 0x80: b = v->ctl; break;
    case 0x81: return v->fc;
    case 0x82: return v->start >> 16 & 0x1FFF;
    case 0x83: return (uint16_t)v->start;
    case 0x84: return v->end >> 16 & 0x1FFF;
    case 0x85: return (uint16_t)v->end;
    case 0x86: b = v->rate; break;
    case 0x87: b = v->vstart; break;
    case 0x88: b = v->vend; break;
    case 0x89: return (uint16_t)(v->vol << 4);
    case 0x8A: return v->pos >> 16 & 0x1FFF;
    case 0x8B: return (uint16_t)v->pos;
    case 0x8C: b = v->pan; break;
    case 0x8D: b = v->rctl; break;
    case 0x8E: b = (uint8_t)(0xC0 | (g->active - 1)); break;
    case 0x8F: b = take ? irq_source(d) : 0; break;
    case 0x41:
        b = (uint8_t)((g->dma_ctl & ~0x40) | (g->dma_tc ? 0x40 : 0));
        if (take) g->dma_tc = 0, irq_line(d, 0);
        break;
    case 0x45: b = g->t_ctl; break;
    case 0x49:
        b = (uint8_t)((g->rec_ctl & ~0x40) | (g->rec_tc ? 0x40 : 0));
        if (take) g->rec_tc = 0, irq_line(d, 0);
        break;
    case 0x4C: b = g->reset; break;
    default: return 0;
    }
    return (uint16_t)(b << 8);
}

// The timers' data port, with index 4 chosen at 2x8h: an AdLib's bits.
static void timer_data(struct dos16 *d, uint8_t v) {
    if (g->t_index != 4) return;
    if (v & 0x80) {
        g->t_flags = 0;
        return;
    }
    for (int i = 0; i < 2; i++)
        if ((v & (1 << i)) && !(g->t_run & (1 << i))) g->t_due[i] = pc16_now_ns(d) + t_period(i);
    g->t_run = v & 3;
    g->t_mask = v & 0x60;
}

int gus16_port(struct dos16 *d, uint16_t port, int out, uint8_t *v) {
    if (!d->has_gus || !g) return 0;
    int hi = port >= GUS16_PORT + 0x100;
    unsigned r = port - GUS16_PORT - (hi ? 0x100u : 0u);
    if (port < GUS16_PORT || r > (hi ? 7u : 15u)) return 0;
    // The sound up to here is made with the card as it was; the memory's own port changes only what plays next.
    if (out && hi && r != 7) audio16_update(d);
    gus16_advance(d, pc16_now_ns(d));
    if (!out) *v = 0xFF;
    if (hi) {
        switch (r) {
        case 0: if (!out) *v = 0x02; return 1;         // the MIDI UART: always ready to send, nothing come
        case 2: if (out) g->page = *v & 31; else *v = g->page; return 1;
        case 3: if (out) g->sel = *v; else *v = g->sel; return 1;
        case 4: if (out) g->lo = *v; else *v = (uint8_t)reg_read(d, 0); return 1;
        case 5: if (out) reg_write(d, (uint16_t)(*v << 8 | g->lo)); else *v = (uint8_t)(reg_read(d, 1) >> 8); return 1;
        case 7: if (out) g_ram[g->dram] = *v; else *v = g_ram[g->dram]; return 1;
        default: return 1;
        }
    }
    switch (r) {
    case 0x0:
        if (!out) return 1;
        g->mix = *v;
        g->latch_armed = 1;
        irq_line(d, status() != 0);                    // as 4Ch's: one waiting is heard once it is let through
        return 1;
    case 0x6: if (!out) *v = status(); return 1;
    case 0x8:
        if (out) g->t_index = *v;
        else *v = (uint8_t)(g->t_flags | (g->t_flags ? 0x80 : 0));
        return 1;
    case 0x9: if (out) timer_data(d, *v); return 1;
    case 0xA: if (!out) *v = g->t_index; return 1;     // 2x8h read back: how DOOM looks for the card (the SDK is silent)
    case 0xB:                                          // the latches, only as the write after 2x0h's
        if (out && g->latch_armed && g->board_reg == 0) {
            if (g->mix & 0x40) g->irq_latch = *v;
            else g->dma_latch = *v;
        }
        if (out) g->latch_armed = 0;
        return 1;
    case 0xF: if (out) g->board_reg = *v; else *v = 0; return 1;
    default: return 1;
    }
}

// --- snapshots (dossnap16.c) -------------------------------------------------------------------

void gus16_snap_save(struct dos16 *d, struct snap16_w *w) {
    if (!d->has_gus || !g) return;                     // no section at all: a file without the card is as it was
    snap16_tag(w, "GUS1");
    snap16_u32(w, sizeof *g);
    snap16_put(w, g, sizeof *g);
    snap16_put(w, g_ram, RAM);
}

// d->has_gus is the snapshot's by now: the card is made or taken away to match it.
int gus16_snap_load(struct dos16 *d, struct snap16_r *r) {
    if (!d->has_gus) {
        gus16_free(d);
        return 0;
    }
    if (gus16_install(d) < 0) { snap16_bad(r, "no memory for the Ultrasound"); return -1; }
    if (snap16_rtag(r, "GUS1") < 0 || snap16_rsize(r, sizeof *g, "the Ultrasound") < 0) return -1;
    snap16_get(r, g, sizeof *g);
    snap16_get(r, g_ram, RAM);
    // A damaged file's fields index nothing: the voices are 14 to 32, the rest is masked where it is used.
    if (g->active < 14 || g->active > VOICES || g->dram >= RAM || (g->dma_on && !g->dma_hz))
        snap16_bad(r, "the snapshot's Ultrasound is damaged");
    for (unsigned i = 0; i < VOICES; i++) {
        g->v[i].vol &= 4095;
        g->v[i].pan &= 15;
        g->v[i].pos &= POS_MASK;
    }
    return r->err ? -1 : 0;
}
