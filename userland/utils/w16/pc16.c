// pc16.c -- the AT's chips a DOS program drives directly (dos16.h), and the
// clock they run on: the 8259 interrupt controller, the 8254 timer, the 8042
// keyboard controller, port 61h and the PC speaker, the CMOS clock -- and the
// port dispatch to the rest (vgacard16.c, dma16.c, sb16.c).
//
// TIME IS INSTRUCTIONS, DOSBox's "cycles": d->cycles instructions are one
// emulated millisecond, and the PIT's counters run on that clock -- so a
// run is the same every time for the same input, and the window paces the
// milliseconds to the wall clock (dosapp16.c). A machine that halts (HLT,
// or a BIOS service waiting for a key) skips to the next interrupt and
// counts the rest of the millisecond as idle.
//
// INTERRUPTS ARE TAKEN BETWEEN SLICES: a slice runs to the next PIT or Sound
// Blaster event at most, and while an interrupt waits on IF it runs a few
// instructions at a time, so a CLI ... STI section delays it by a handful of
// instructions, as on the chip. A port write that makes one deliverable
// mid-slice (an unmask, an EOI, an edge) ends the slice after its
// instruction (cpu16's `cut`): a brief unmask must not wait a millisecond.
// A PORT READ SEES TIME WITHIN THE SLICE: the clock counts the CPU's steps as they happen, and every port access costs a
// microsecond's steps, the ISA bus's -- DOSBox's IO delay -- or a loop polling
// the OPL's status for its 80-microsecond timer would never see it expire.
#include "dos16.h"
#include "jit16.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define PIT_HZ 1193182ull
#define NS 1000000000ull
#define IRQ_WAIT_STEPS 16        // a slice while an interrupt waits for IF

uint64_t pc16_now_ns(const struct dos16 *d) {
    uint64_t pos = d->pos + (d->in_slice ? d->cpu.steps - d->slice_steps : 0);
    return d->ms * 1000000ull + pos * 1000000ull / d->cycles;
}

int pc16_before(const struct dos16 *d, uint64_t ns) {
    uint64_t pos = d->pos + (d->in_slice ? d->cpu.steps - d->slice_steps : 0), ms = d->ms * 1000000ull;
    return ns > ms && pos * 1000000ull < (ns - ms) * d->cycles;   // floor(a / b) < n is a < n * b
}

uint64_t pc16_ms_left_ns(const struct dos16 *d) {
    if (!d->in_slice) return 0;
    uint64_t pos = d->pos + (d->cpu.steps - d->slice_steps);
    return pos < d->cycles ? (d->cycles - pos) * 1000000ull / d->cycles : 0;
}

// The CPU thread waited `ns` of wall time on a device (the 3D card drawing): as much emulated time
// passes, to this millisecond's end at most, counted as halted -- the pacer reads it as waiting, not
// as a slow CPU, and the clock keeps to the wall clock instead of falling behind for it.
void pc16_stall(struct dos16 *d, uint64_t ns) {
    d->stall_ns += ns;
    if (!d->in_slice) return;
    uint64_t pos = d->pos + (d->cpu.steps - d->slice_steps), steps = ns * d->cycles / 1000000ull;
    if (pos >= d->cycles) return;
    if (steps > d->cycles - pos) steps = d->cycles - pos;
    d->cpu.steps += steps;
    d->stall_steps += steps;
}

// --- the 8259s ------------------------------------------------------------------

static int pic_ack(struct dos16 *d, int peek);

// An interrupt that became deliverable while the CPU runs a slice (a port write raised it, unmasked it
// or ended the one in service) is taken after this instruction, not at the slice's end: a game that
// unmasks IRQ 0 for a few instructions a frame -- Tyrian 2000's vertical-retrace sync -- otherwise
// never gets it (DOSBox ends its CPU slice the same way).
static void pic_check(struct dos16 *d) {
    if (d->in_slice && pic_ack(d, 1) >= 0) d->cpu.cut = 1;
}

void pc16_irq(struct dos16 *d, int irq) {
    if (irq < 8) d->pic.m.irr |= (uint8_t)(1u << irq);
    else d->pic.s.irr |= (uint8_t)(1u << (irq - 8));
    pic_check(d);
}

void pc16_irq_drop(struct dos16 *d, int irq) {
    if (irq < 8) d->pic.m.irr &= (uint8_t)~(1u << irq);
    else d->pic.s.irr &= (uint8_t)~(1u << (irq - 8));
}

static void eoi(struct pc16_8259 *p) {
    for (int i = 0; i < 8; i++)
        if (p->isr & (1u << i)) { p->isr &= (uint8_t)~(1u << i); return; }
}

void pc16_eoi(struct dos16 *d) { eoi(&d->pic.m); }
// Only what is in service: a software INT 7xh, with no slave line in service, must not end the
// master's interrupt that is (the timer's, under an INT 1Ch hook).
void pc16_eoi_slave(struct dos16 *d) {
    if (!d->pic.s.isr) return;
    eoi(&d->pic.s);
    d->pic.m.isr &= (uint8_t)~4;
}

// The line of the chip's interrupt to take now -- the highest priority one raised, unmasked and above
// any in service -- acknowledged unless `peek`; or -1. `irr` is what the chip sees raised.
static int chip_ack(struct pc16_8259 *p, uint8_t irr, int peek) {
    uint8_t want = irr & (uint8_t)~p->imr;
    for (int i = 0; i < 8; i++) {
        if (p->isr & (1u << i)) return -1;          // in service: it and everything below wait for its EOI
        if (!(want & (1u << i))) continue;
        if (!peek) {
            p->irr &= (uint8_t)~(1u << i);
            p->isr |= (uint8_t)(1u << i);
        }
        return i;
    }
    return -1;
}

// The vector of the interrupt to take now, acknowledged unless `peek`; or -1. The slave's request
// reaches the master as IRQ 2, the cascade, and the slave names the vector.
static int pic_ack(struct dos16 *d, int peek) {
    struct pc16_pic *p = &d->pic;
    int cascade = chip_ack(&p->s, p->s.irr, 1) >= 0;
    int i = chip_ack(&p->m, (uint8_t)(p->m.irr | (cascade ? 4 : 0)), peek);
    if (i != 2 || !cascade) return i < 0 ? -1 : p->m.base + i;
    p->m.irr &= (uint8_t)~4;                         // IRQ 2 has no device of its own here
    return p->s.base + chip_ack(&p->s, p->s.irr, peek);
}

static void chip_out(struct pc16_8259 *p, int cmd, uint8_t v) {
    if (cmd) {
        if (v & 0x10) {                              // ICW1: start again; ICW2 (and 3, 4) follow
            p->icw_step = 1;
            p->icw4 = v & 1;
            p->isr = p->irr = p->imr = 0;
            return;
        }
        if (v & 0x08) {                              // OCW3: which register the command port reads
            if (v & 2) p->read_isr = v & 1;
            return;
        }
        if ((v & 0xE0) == 0x20) eoi(p);              // OCW2: non-specific EOI
        else if ((v & 0xE0) == 0x60) p->isr &= (uint8_t)~(1u << (v & 7));   // specific EOI
        return;
    }
    switch (p->icw_step) {
    case 1: p->base = v & 0xF8; p->icw_step = 2; return;
    case 2: p->icw_step = p->icw4 ? 3 : 0; return;
    case 3: p->icw_step = 0; return;
    default: p->imr = v; return;
    }
}

static void pic_out(struct dos16 *d, uint16_t port, uint8_t v) {
    chip_out(port >= 0xA0 ? &d->pic.s : &d->pic.m, !(port & 1), v);
    pic_check(d);
}

static uint8_t pic_in(struct dos16 *d, uint16_t port) {
    struct pc16_8259 *p = port >= 0xA0 ? &d->pic.s : &d->pic.m;
    return port & 1 ? p->imr : p->read_isr ? p->isr : p->irr;
}

// --- the 8254 ---------------------------------------------------------------------

// Clocks counted by emulated `ns` since the count began.
static uint64_t pit_clocks_at(const struct pc16_pit *t, uint64_t ns) {
    // 128 bits: ns times 1.19 MHz passes 2^64 after about four hours of a program left running
    return ns > t->start_ns ? (uint64_t)((unsigned __int128)(ns - t->start_ns) * PIT_HZ / NS) : 0;
}

static uint64_t pit_clocks(const struct dos16 *d, const struct pc16_pit *t) {
    return pit_clocks_at(t, pc16_now_ns(d));
}

// The count as the counter holds it now: mode 3 counts down by two, twice a period.
static uint16_t pit_count(const struct dos16 *d, const struct pc16_pit *t) {
    uint64_t e = pit_clocks(d, t);
    switch (t->mode) {
    case 0: case 1: return (uint16_t)(t->reload - e);
    case 3: return (uint16_t)((t->reload - (2 * e) % t->reload) & ~1u);
    default: return (uint16_t)(t->reload - e % t->reload);
    }
}

// The counter's OUT line: counter 2's reaches port 61h bit 5. Counter 2's gate is port 61h bit 0,
// and with it low, modes 2 and 3 hold OUT high.
static int pit_out_at(const struct dos16 *d, const struct pc16_pit *t, uint64_t ns) {
    if (t == &d->pit[2] && !(d->kbc.port61 & 1) && (t->mode == 2 || t->mode == 3)) return 1;
    uint64_t e = pit_clocks_at(t, ns);
    switch (t->mode) {
    case 0: case 1: return e >= t->reload;
    case 3: return e % t->reload < t->reload / 2 + (t->reload & 1);
    default: return e % t->reload != t->reload - 1;
    }
}

static int pit_out(const struct dos16 *d, const struct pc16_pit *t) { return pit_out_at(d, t, pc16_now_ns(d)); }

// Counter 0's next IRQ 0, in emulated ns: the end of its next period (a one-shot mode fires once).
static uint64_t pit0_due(const struct dos16 *d) {
    const struct pc16_pit *t = &d->pit[0];
    if (t->unloaded || ((t->mode == 0 || t->mode == 1) && t->fired)) return UINT64_MAX;
    unsigned __int128 clocks = (unsigned __int128)(t->fired + 1) * t->reload;
    return t->start_ns + (uint64_t)((clocks * NS + PIT_HZ - 1) / PIT_HZ);
}

static void pit_load(struct dos16 *d, unsigned ch, uint32_t count) {
    struct pc16_pit *t = &d->pit[ch];
    t->reload = count ? count : 0x10000;
    t->start_ns = pc16_now_ns(d);
    t->fired = 0;
    t->unloaded = 0;
}

static void pit_update(struct dos16 *d);

static void pit_out_port(struct dos16 *d, uint16_t port, uint8_t v) {
    if (port == 0x42 || (port == 0x43 && v >> 6 == 2)) {
        audio16_update(d);                           // the speaker's tone changes now
        d->beep_end_ns = 0;                          // and it is the program's, not a BIOS beep
    }
    if (port == 0x43) {
        unsigned ch = v >> 6;
        if (ch == 3) return;                         // read-back: not kept
        struct pc16_pit *t = &d->pit[ch];
        if ((v & 0x30) == 0) {                       // latch the count
            t->latch = pit_count(d, t);
            t->latched = 1;
            t->lo_next = 0;
            return;
        }
        // A control word sets OUT to the new mode's first state, high except mode 0's -- counter 0's OUT
        // going low to high is IRQ 0's edge -- and no period of counter 0 ends until its count comes
        // (only IRQ 0's schedule waits: a count read or OUT in between still runs on the old one). Tyrian 2000
        // reloads mode 3 at each vertical retrace with a count longer than a frame, so the count never
        // runs out and that edge is the only IRQ 0 it gets (DOSBox raises it the same way).
        if (ch == 0) pit_update(d);                  // what was due before this write first
        int was_low = ch == 0 && !t->unloaded && !pit_out(d, t);
        t->access = (v >> 4) & 3;
        t->mode = (v >> 1) & 7;
        if (t->mode > 5) t->mode &= 3;               // 6 and 7 are 2 and 3
        t->unloaded = 1;
        if (was_low && t->mode != 0) pc16_irq(d, 0);
        t->lo_next = t->wlo_next = 0;
        t->latched = 0;
        return;
    }
    unsigned ch = port - 0x40u;
    struct pc16_pit *t = &d->pit[ch];
    if (t->access == 1) pit_load(d, ch, v);
    else if (t->access == 2) pit_load(d, ch, (uint32_t)v << 8);
    else if (!t->wlo_next) { t->wlo = v; t->wlo_next = 1; }
    else { t->wlo_next = 0; pit_load(d, ch, (uint32_t)v << 8 | t->wlo); }
}

static uint8_t pit_in(struct dos16 *d, unsigned ch) {
    struct pc16_pit *t = &d->pit[ch];
    uint16_t v = t->latched ? t->latch : pit_count(d, t);
    if (t->access == 1) { t->latched = 0; return (uint8_t)v; }
    if (t->access == 2) { t->latched = 0; return (uint8_t)(v >> 8); }
    if (!t->lo_next) {
        t->lo_next = 1;
        if (!t->latched) { t->latch = v; t->latched = 1; }   // the word read is one count, not two
        return (uint8_t)v;
    }
    t->lo_next = 0;
    t->latched = 0;
    return (uint8_t)(v >> 8);
}

// The speaker is counter 2's OUT gated by port 61h bit 1, integrated over [t0, t1) exactly (in 1/256
// clocks) where OUT is a function of time alone: mode 3's square wave, so a tone above what 48 kHz
// can hold averages out instead of aliasing, and modes 0 and 1, high from the count's end on -- a
// pulse width a sample, RealSound's way. The other modes are taken at t1.
int32_t pc16_speaker(const struct dos16 *d, uint64_t t0, uint64_t t1) {
    const struct pc16_pit *t = &d->pit[2];
    uint8_t p = d->kbc.port61;
    if (!(p & 2)) return 0;
    int gated = (p & 1) || t->mode == 0 || t->mode == 1;
    if (t1 <= t0 || !gated || (t->mode != 0 && t->mode != 1 && t->mode != 3))
        return pit_out_at(d, t, t1) ? 65536 : 0;
    uint64_t c0 = t0 > t->start_ns ? (uint64_t)((unsigned __int128)(t0 - t->start_ns) * PIT_HZ * 256 / NS) : 0;
    uint64_t c1 = t1 > t->start_ns ? (uint64_t)((unsigned __int128)(t1 - t->start_ns) * PIT_HZ * 256 / NS) : 0;
    if (c1 <= c0) return pit_out_at(d, t, t1) ? 65536 : 0;
    if (t->mode != 3) {                              // low until the count ends, then high
        uint64_t end = (uint64_t)t->reload * 256, from = c0 > end ? c0 : end;
        return c1 > from ? (int32_t)((c1 - from) * 65536 / (c1 - c0)) : 0;
    }
    uint64_t per = (uint64_t)t->reload * 256, high = (uint64_t)(t->reload / 2 + (t->reload & 1)) * 256;
    #define HIGH_UPTO(c) ((c) / per * high + ((c) % per < high ? (c) % per : high))
    uint64_t h = HIGH_UPTO(c1) - HIGH_UPTO(c0);
    #undef HIGH_UPTO
    return (int32_t)(h * 65536 / (c1 - c0));
}

// Raise IRQ 0 for each period of counter 0 that has ended (several when a slice ran long).
static void pit_update(struct dos16 *d) {
    uint64_t now = pc16_now_ns(d);
    while (pit0_due(d) <= now) {
        d->pit[0].fired++;
        pc16_irq(d, 0);
    }
}

// --- the 8042 ---------------------------------------------------------------------

static void kbq_push(struct dos16 *d, uint8_t b, int front) {
    struct pc16_kbc *k = &d->kbc;
    if (k->n == PC16_KBQ) return;                    // the keyboard's own buffer overran: dropped, as it did
    if (front) { k->head = (k->head + PC16_KBQ - 1) % PC16_KBQ; k->q[k->head] = b; }
    else k->q[(k->head + k->n) % PC16_KBQ] = b;
    k->n++;
}

void pc16_key_bytes(struct dos16 *d, const uint8_t *b, unsigned n) {
    for (unsigned i = 0; i < n; i++) kbq_push(d, b[i], 0);
}

int pc16_aux_bytes(struct dos16 *d, const uint8_t *b, unsigned n) {
    struct pc16_kbc *k = &d->kbc;
    if (k->an + n > PC16_AUXQ) return -1;            // nobody reads them: the oldest stay, as the mouse's did
    for (unsigned i = 0; i < n; i++) k->aq[(k->ahead + k->an++) % PC16_AUXQ] = b[i];
    return 0;
}

void pc16_aux_flush(struct dos16 *d) { d->kbc.an = 0; }

// Bytes waiting that may reach the output buffer: the keyboard's unless ADh disabled it (command
// byte bit 4), the mouse's unless A7h disabled the auxiliary port (bit 5).
static int kbd_waiting(const struct pc16_kbc *k) { return k->n && !(k->cmd_byte & 0x10); }
static int aux_waiting(const struct pc16_kbc *k) { return k->an && !(k->cmd_byte & 0x20); }

// The next byte into the output buffer once the last was read and its device's serial line has
// brought it, raising IRQ 1 for the keyboard's, IRQ 12 for the mouse's (as the command byte's bits 0
// and 1 allow) -- the keyboard's first when both wait, as QEMU's 8042 picks.
static void kbc_update(struct dos16 *d) {
    struct pc16_kbc *k = &d->kbc;
    if (k->obf) return;
    if (k->has_reply) {                              // a controller command's answer: no serial line to wait on
        k->out = k->reply;
        k->has_reply = 0;
        k->obf = 1;
        k->out_aux = 0;
        // IRQ 1 as the command byte allows it: not while ADh has the keyboard off -- WIN386's keyboard
        // driver disables it and polls for 20h's answer, and an IRQ 1 for a byte already read stays
        // unanswered, leaving IRQ 1 masked for good (QEMU's 8042 holds it back the same way).
        if ((k->cmd_byte & 0x11) == 0x01) pc16_irq(d, 1);
        return;
    }
    // A device disabled by ADh or A7h keeps its bytes until AEh or A8h enables it.
    uint64_t now = pc16_now_ns(d);
    mouse16_ps2_sample(d, now);                      // the mouse's report, if its sample time has come
    if (now < k->ready_ns) return;
    if (kbd_waiting(k)) {
        k->out = k->q[k->head];
        k->head = (k->head + 1) % PC16_KBQ;
        k->n--;
        k->obf = 1;
        k->out_aux = 0;
        pc16_irq(d, 1);
    } else if (aux_waiting(k)) {
        k->out = k->aq[k->ahead];
        k->ahead = (k->ahead + 1) % PC16_AUXQ;
        k->an--;
        k->obf = 1;
        k->out_aux = 1;
        if (k->cmd_byte & 0x02) pc16_irq(d, 12);
    }
}

// THE NEXT BYTE COMES A WHILE AFTER A READ, not at once: a keyboard sends each byte over its serial
// line. A game's INT 9 that reads port 60h and chains to the BIOS's, which reads it again, must find
// the SAME byte there -- with the next one loaded at once, the BIOS took E0 50's 50 at the E0 and again
// at its own interrupt, and Tyrian's menus moved two rows a key. DOSBox's KEYDELAY, 0.3 ms.
#define KBC_BYTE_NS 300000ull
#define AUX_BYTE_NS 1000000ull                       // a PS/2 mouse's 11 bits at ~11 kHz
uint8_t pc16_kbc_read(struct dos16 *d) {
    if (d->kbc.obf) d->kbc.ready_ns = pc16_now_ns(d) + (d->kbc.out_aux ? AUX_BYTE_NS : KBC_BYTE_NS);
    d->kbc.obf = 0;
    return d->kbc.out;                               // read again, the byte is still there
}

static void kbc_write60(struct dos16 *d, uint8_t v) {
    struct pc16_kbc *k = &d->kbc;
    if (k->cmd) {                                    // the byte a controller command waited for
        uint8_t cmd = k->cmd;
        k->cmd = 0;
        switch (cmd) {
        case 0x60: k->cmd_byte = v; break;           // the command byte (D1h's output port: A20 stays on)
        case 0xD2: kbq_push(d, v, 1); break;         // into the output buffer as if the keyboard sent it
        case 0xD3: if (k->an < PC16_AUXQ) {          // ...as if the mouse did
                       k->ahead = (k->ahead + PC16_AUXQ - 1) % PC16_AUXQ;
                       k->aq[k->ahead] = v;
                       k->an++;
                   }
                   break;
        case 0xD4: mouse16_aux_write(d, v); break;   // to the mouse
        }
        return;
    }
    if (k->kbd_cmd) { k->kbd_cmd = 0; kbq_push(d, 0xFA, 1); return; }   // ED's LEDs, F3's rate: acknowledged
    switch (v) {
    case 0xED: case 0xF3: k->kbd_cmd = v; kbq_push(d, 0xFA, 1); return;
    case 0xEE: kbq_push(d, 0xEE, 1); return;          // echo
    case 0xF2: kbq_push(d, 0xFA, 0); kbq_push(d, 0xAB, 0); kbq_push(d, 0x83, 0); return;   // an MF2's ID
    case 0xFF: kbq_push(d, 0xFA, 0); kbq_push(d, 0xAA, 0); return;   // reset: passed its self-test
    default: kbq_push(d, 0xFA, 1); return;           // F4 enable, F5 disable, F6 defaults...
    }
}

// A command to the controller itself (port 64h), as an AT's 8042 answers it: the answer waits in the
// output buffer ahead of the keyboard's bytes (WIN386's keyboard driver reads the command byte, 20h,
// before it starts). D4h sends the next byte at 60h to the PS/2 mouse (mouse16_aux_write()).
static void kbc_command(struct dos16 *d, uint8_t v) {
    struct pc16_kbc *k = &d->kbc;
    int answer = -1;
    switch (v) {
    case 0x20: answer = k->cmd_byte; break;
    case 0x60: case 0xD1: case 0xD2: case 0xD3: case 0xD4: k->cmd = v; break;
    case 0xA7: k->cmd_byte |= 0x20; break;           // the auxiliary port off and on
    case 0xA8: k->cmd_byte &= (uint8_t)~0x20; break;
    case 0xA9: case 0xAB: answer = 0x00; break;      // the auxiliary and keyboard lines' tests: no fault
    case 0xAA: answer = 0x55; break;                 // the controller's self-test passed
    case 0xAD: k->cmd_byte |= 0x10; break;           // the keyboard off and on
    case 0xAE: k->cmd_byte &= (uint8_t)~0x10; break;
    case 0xC0: answer = 0xBF; break;                 // the input port: not inhibited, colour adapter
    case 0xD0: answer = 0xCF | k->obf << 4; break;   // the output port: A20 on, no reset, clock and data high
    case 0xE0: answer = 0x00; break;                 // the test inputs
    default:
        if (v == 0xFE || (v & 0xF0) == 0xF0) {       // pulse the reset line
            if (!(v & 1)) cpu16_set_fault(&d->cpu, FAULT_INT, "the program reset the machine");
        }
        return;
    }
    if (answer >= 0) {
        k->reply = (uint8_t)answer;
        k->has_reply = 1;
        kbc_update(d);
    }
}

// --- the CMOS clock ---------------------------------------------------------------

static uint8_t bcd(int v) { return (uint8_t)((v / 10) << 4 | (v % 10)); }

uint8_t pc16_cmos(uint8_t reg) {
    time_t t = time(0);
    struct tm tm;
    if (!localtime_r(&t, &tm)) memset(&tm, 0, sizeof tm);
    switch (reg) {
    case 0x00: return bcd(tm.tm_sec);
    case 0x02: return bcd(tm.tm_min);
    case 0x04: return bcd(tm.tm_hour);
    case 0x06: return bcd(tm.tm_wday + 1);
    case 0x07: return bcd(tm.tm_mday);
    case 0x08: return bcd(tm.tm_mon + 1);
    case 0x09: return bcd(tm.tm_year % 100);
    case 0x32: return bcd(19 + tm.tm_year / 100);
    case 0x0A: return 0x26;                       // 32.768 kHz, 1024 Hz; UIP clear
    case 0x0B: return 0x02;                       // 24-hour, BCD, no interrupts
    case 0x0D: return 0x80;                       // the battery is good
    case 0x10: return 0x40;                       // one 1.44 MB floppy
    case 0x14: return 0x0F;                       // a floppy, an FPU, VGA, keyboard
    case 0x15: return 0x80;                       // base memory 0x0280 = 640 KB
    case 0x16: return 0x02;
    case 0x17: case 0x30: return 0x00;            // extended memory 0x3C00 = 15 MB
    case 0x18: case 0x31: return 0x3C;
    default: return 0;
    }
}

// --- ports ------------------------------------------------------------------------

static uint8_t in8(struct dos16 *d, uint16_t port) {
    uint8_t v;
    if (port >= 0x3B4 && port <= 0x3DA && vga16_port_in(d, port, &v)) return v;   // the VGA's (vgacard16.c)
    if (dma16_port(d, port, 0, &v) || sb16_port(d, port, 0, &v) || gus16_port(d, port, 0, &v)) return v;
    switch (port) {
    case 0x20: case 0x21: case 0xA0: case 0xA1: return pic_in(d, port);
    case 0x40: case 0x41: case 0x42: return pit_in(d, port - 0x40u);
    case 0x60: return pc16_kbc_read(d);
    case 0x64:                                       // the system flag; not inhibited; the mouse's byte
        kbc_update(d);
        return (uint8_t)(d->kbc.obf | (d->kbc.obf && d->kbc.out_aux ? 0x20 : 0) | 0x14);
    case 0x61: {
        // Bit 4 toggles with each DRAM refresh (every 15 us; programs time short delays on it),
        // bit 5 is counter 2's OUT.
        uint64_t refresh = pc16_now_ns(d) / 15085;
        return (uint8_t)((d->kbc.port61 & 0x0F) | (refresh & 1) << 4 | pit_out(d, &d->pit[2]) << 5);
    }
    case 0x71: return pc16_cmos(d->cmos_index & 0x7F);
    case 0x3DA: case 0x3BA: {
        // Input status 1: the retrace at 70 Hz from emulated time -- bit 3 for its ~1.1 ms of each
        // 14.3 ms frame, bit 0 (display disabled) during it and each line's blanking.
        uint64_t f = pc16_now_ns(d) % DOS16_FRAME_NS;
        int vr = f >= DOS16_FRAME_NS - DOS16_VRETRACE_NS;
        return (uint8_t)(vr ? 0x09 : (f / 31778u) & 1);
    }
    default: return 0xFF;                            // no device: the bus floats high
    }
}

static void out8(struct dos16 *d, uint16_t port, uint8_t v) {
    if (port >= 0x3B4 && port <= 0x3DA && vga16_port_out(d, port, v)) return;
    if (dma16_port(d, port, 1, &v) || sb16_port(d, port, 1, &v) || gus16_port(d, port, 1, &v)) return;
    switch (port) {
    case 0x20: case 0x21: case 0xA0: case 0xA1: pic_out(d, port, v); return;
    case 0x40: case 0x41: case 0x42: case 0x43: pit_out_port(d, port, v); return;
    case 0x60: kbc_write60(d, v); return;
    case 0x64: kbc_command(d, v); return;
    case 0x61: {                                     // the speaker's gate (bit 0) and data (bit 1)
        audio16_update(d);
        if ((v & 3) != 3) d->beep_end_ns = 0;        // the program turned the speaker: a BIOS beep is over
        if (v & 2) d->audio.used = 1;
        if ((v & 3) == 3) dos16_used(d, DOS16_USE_SPEAKER, 0);
        // A rising gate starts counter 2's count again in modes 1, 2, 3 and 5. In mode 0 a low gate
        // pauses the count: rising, it goes on where it stopped -- or starts, if loaded while low.
        struct pc16_pit *t2 = &d->pit[2];
        uint64_t now = pc16_now_ns(d);
        if (!(v & 1) && (d->kbc.port61 & 1)) t2->gate_low_ns = now;
        if ((v & 1) && !(d->kbc.port61 & 1)) {
            if (t2->mode != 0) t2->start_ns = now;
            else t2->start_ns = t2->start_ns >= t2->gate_low_ns ? now : t2->start_ns + (now - t2->gate_low_ns);
        }
        d->kbc.port61 = v;
        return;
    }
    case 0x70: d->cmos_index = v; return;
    default: return;
    }
}

int pc16_io(struct cpu16 *c, uint16_t port, unsigned size, int out, uint32_t *val) {
    struct dos16 *d = c->user;
    uint32_t v = 0;
    // The bus's time: a microsecond a read, three quarters of one a write (DOSBox's IO delay). Counted
    // as steps, so the slice's budget and the clock both see it.
    uint32_t cost = out ? d->cycles * 3 / 4000 : d->cycles / 1000;
    c->steps += cost ? cost : 1;
    d->bus_steps += cost ? cost : 1;
    if (pci16_io(d, port, size, out, val)) return 0;  // the PCI bus: its dword latch is not four bytes
    for (unsigned i = 0; i < size; i++) {             // a word or dword is its bytes at port, port+1...
        if (out) out8(d, (uint16_t)(port + i), (uint8_t)(*val >> (8 * i)));
        else v |= (uint32_t)in8(d, (uint16_t)(port + i)) << (8 * i);
    }
    if (!out) *val = v;
    return c->fault ? -1 : 0;
}

void pc16_init(struct dos16 *d) {
    d->cycles = DOS16_CYCLES_DEFAULT;
    d->kbc.cmd_byte = 0x47;                          // the BIOS's: translate, system flag, both IRQs on
    d->pic.m.base = 0x08;
    d->pic.m.imr = 0xB8;                             // what the AT's BIOS left: timer, keyboard, cascade, FDC open
    d->pic.s.base = 0x70;
    d->pic.s.imr = 0xEF;                             // and the PS/2 mouse's IRQ 12, as a loaded driver leaves it
    for (unsigned ch = 0; ch < 3; ch++) {
        d->pit[ch] = (struct pc16_pit){ .reload = 0x10000, .mode = 3, .access = 3 };
    }
    d->pit[1].reload = 18;                           // the refresh counter
    d->pit[2].reload = 1331;                         // the BIOS's beep, 896 Hz
    d->cpu.io = pc16_io;
    dma16_init(d);
    sb16_init(d);
}

void pc16_beep(struct dos16 *d) {
    uint64_t now = pc16_now_ns(d), end = d->beep_end_ns > now ? d->beep_end_ns : now;
    out8(d, 0x43, 0xB6);                             // counter 2, both bytes, mode 3
    out8(d, 0x42, 0x33);
    out8(d, 0x42, 0x05);
    out8(d, 0x61, (uint8_t)(d->kbc.port61 | 3));
    d->beep_end_ns = end + 31 * NS / 64;
}

// The beep's end, when it is due: the speaker off, as the BIOS's own loop would have turned it.
static void beep_update(struct dos16 *d) {
    if (d->beep_end_ns && pc16_now_ns(d) >= d->beep_end_ns) out8(d, 0x61, (uint8_t)(d->kbc.port61 & ~3));
}

static uint64_t next_due(const struct dos16 *d) {
    uint64_t due = pit0_due(d), sb = sb16_due(d), gus = gus16_due(d);
    if (sb < due) due = sb;
    if (gus < due) due = gus;
    if (d->beep_end_ns && d->beep_end_ns < due) due = d->beep_end_ns;
    if (!d->kbc.obf && (kbd_waiting(&d->kbc) || aux_waiting(&d->kbc)) && d->kbc.ready_ns < due)
        due = d->kbc.ready_ns;                       // the keyboard's or the mouse's next byte
    uint64_t report = mouse16_ps2_due(d);            // the mouse's next report
    if (report < due) due = report;
    return due;
}

// The next vertical retrace's start at or after `ns`: where port 3DAh's bit 3 rises.
static uint64_t retrace_start(uint64_t ns) {
    uint64_t f = ns % DOS16_FRAME_NS, at = DOS16_FRAME_NS - DOS16_VRETRACE_NS;
    return ns - f + at + (f > at ? DOS16_FRAME_NS : 0);
}

void dos16_want_picture(struct dos16 *d, struct dos16_screen *s) {
    if (d->pic_to) return;
    d->pic_to = s;
    d->pic_due = retrace_start(pc16_now_ns(d));
}

int dos16_picture_taken(struct dos16 *d) {
    int r = d->pic_ready;
    d->pic_ready = 0;
    return r;
}

// The asked picture, once emulated time has reached its retrace: between slices, where the CPU's
// state and video memory are whole. A due more than a frame ahead is a clock that went back (a
// snapshot restored): taken now rather than after the time it already ran.
static void picture_due(struct dos16 *d) {
    uint64_t now = pc16_now_ns(d);
    if (!d->pic_to || (now < d->pic_due && d->pic_due - now <= DOS16_FRAME_NS)) return;
    dos16_snapshot(d, d->pic_to);
    d->pic_to = 0;
    d->pic_ready = 1;
}

uint64_t dos16_next_event_ms(const struct dos16 *d) {
    uint64_t due = next_due(d);
    uint64_t ms = due == UINT64_MAX ? UINT64_MAX : due / 1000000ull;
    if (d->rep_len && d->rep_next_ms < ms) ms = d->rep_next_ms;   // a held key's next repeat
    return ms;
}

// --- the run loop -----------------------------------------------------------------

// The instruction count, from this millisecond's start, by which emulated time reaches `ns`;
// d->cycles when that is past it.
static uint32_t pos_at(const struct dos16 *d, uint64_t ns) {
    uint64_t base = d->ms * 1000000ull;
    if (ns <= base) return d->pos;
    uint64_t p = ((ns - base) * d->cycles + 999999) / 1000000ull;
    return p > d->cycles ? d->cycles : (uint32_t)p;
}

// The program's next instruction is HLT just after STI: the 8086 takes no interrupt between them
// (STI's shadow), so the HLT runs first and the interrupt then wakes it rather than coming too early.
// A PEEK, NEVER A FAULT: at IP 0 (a far jump to a segment's start) there is no byte before it, and a
// read at FFFF would stop the program for an interrupt that merely arrived then.
static int sti_hlt(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    if (!c->ip || cpu16_room(c, c->sreg[S_CS], c->ip - 1, 0) < 2) return 0;
    const uint8_t *p = cpu16_ptr32(c, c->sreg[S_CS], c->ip - 1, 2, 0);
    return p && p[0] == 0xFB && p[1] == 0xF4;
}

// The instruction before this one loaded SS, by its bytes: MOV SS, or POP SS. The CPU takes no interrupt
// before the next, which loads SP -- one between them runs on the new segment at the old stack's offset
// (Redguard's extender's, past a small segment's limit). Asked of the bytes and not kept by the CPU
// because a slice ends there in translated code too. Bytes that only look like one -- another
// instruction's, or a MOV SS a few back -- hold it as well, so a real load right after them must still
// hold and a loop beside such bytes must not for ever: SS_HOLD_MAX instructions in a row.
#define SS_HOLD_MAX 8
static int ss_loaded(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint32_t n = c->ip < 7 ? c->ip : 7;                // 8Eh, ModRM, SIB and a 32-bit offset
    const uint8_t *p = cpu16_peek_sreg(c, S_CS, c->ip - n, n);
    if (!p) return 0;
    if (p[n - 1] == 0x17) return 1;
    for (uint32_t k = 2; k <= n; k++)
        if (p[n - k] == 0x8E && (p[n - k + 1] & 0x38) == 0x10 && (k == 2 || p[n - k + 1] < 0xC0)) return 1;
    return 0;
}

// Auto in real mode: whether the program IS 386 code, from the instruction about to run at each
// millisecond's end -- a sample of where its time goes, the same translated or interpreted. A game of the
// 286's years has none, every second; Second Reality 28 to 81 in a thousand, and stutters at a 386SX's
// speed. A "is this a 386?" test is too few to be met AUTO_HITS times. One found stays found: a change of
// speed in a program's quiet part and back would be heard and seen.
#define AUTO_HITS 16
static void auto_look(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    if (!(d->ms & 1023)) d->auto_hits = 0;             // before the rest: a halted program's too
    if (d->speed != DOS16_SPEED_AUTO || d->auto_386 || d->halted || dos16_max_speed(d)) return;
    // A PEEK, NEVER A FAULT, as sti_hlt()'s: nothing at a segment's last bytes.
    if (cpu16_room(c, c->sreg[S_CS], c->ip, 0) < 4) return;
    const uint8_t *p = cpu16_ptr32(c, c->sreg[S_CS], c->ip, 4, 0);
    for (int k = 0; p && k < 4; k++) {
        if (p[k] == 0x66) {                            // the operand-size prefix, after others or first
            if (++d->auto_hits >= AUTO_HITS) d->auto_386 = 1;
            return;
        }
        if (p[k] != 0x67 && p[k] != 0x26 && p[k] != 0x2E && p[k] != 0x36 && p[k] != 0x3E && p[k] != 0x64 &&
            p[k] != 0x65 && p[k] != 0xF2 && p[k] != 0xF3) return;
    }
}

// Auto is DOSBox's: real mode at the default count, protected mode as fast as it goes -- a DPMI client's,
// or the program's own switch (unreal mode's Ultima VII included, which runs in real mode after it).
int dos16_max_speed(const struct dos16 *d) {
    return d->speed == DOS16_SPEED_MAX || (d->speed == DOS16_SPEED_AUTO && (d->dpmi || d->cpu.pe_ever));
}

uint32_t dos16_pace_count(uint32_t cyc, uint64_t busy_ns, uint64_t target_ns, uint64_t steps, uint64_t bus, int late) {
    uint64_t want = (uint64_t)cyc * target_ns / (busy_ns < 10000 ? 10000 : busy_ns);
    if (late && want > cyc * 3ull / 4) want = cyc * 3ull / 4;
    if (want > cyc * 9ull / 8) want = cyc * 9ull / 8;
    if (want > cyc && steps) want = cyc + (want - cyc) * (steps > bus ? steps - bus : 0) / steps;
    if (want < cyc / 2) want = cyc / 2;
    if (want < DOS16_CYCLES_DEFAULT) want = DOS16_CYCLES_DEFAULT;
    if (want > DOS16_CYCLES_MAX) want = DOS16_CYCLES_MAX;
    return (uint32_t)want;
}

// A fault the program takes itself, 0; -1 when it ends the program. A DPMI client's handler; in the
// program's own protected mode or V86 mode, its IDT's; in real mode a #GP past a segment's limit -- as unreal mode
// meets one after something reset its limits -- is INT 0Dh as on a 386, and an undefined opcode INT 6
// (WIN.COM's XBTS, which tells an early 386 from a later one), if the program hooked that vector.
// Unhooked, the BIOS stub's IRET would run the instruction again for ever: the stop names the fault
// instead -- and so it does when a hooked one returns to the same instruction GP_RETRIES times running
// (a sound card's IRQ 5 handler, which cannot mend a limit).
#define GP_RETRIES 64
static int cpu_exception(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    if (c->gpm || c->vm) return cpu16_gpm_exception(c);
    int vec = c->fault == FAULT_UD ? 6 : c->fault == FAULT_GP && c->fault_limit ? 0x0D : -1;
    if (c->real && vec >= 0 && !bios16_vector_default(d, (uint8_t)vec)) {
        if (d->gp_cs == c->fault_cs && d->gp_ip == c->fault_ip) {
            if (++d->gp_repeats >= GP_RETRIES) return -1;
        } else {
            d->gp_cs = c->fault_cs;
            d->gp_ip = c->fault_ip;
            d->gp_repeats = 0;
        }
        c->fault = FAULT_NONE;
        c->fault_why[0] = 0;
        cpu16_fault_undo(c);
        c->ip = c->fault_ip;
        c->r[R_SP].e = c->fault_sp;
        cpu16_irq_real(c, (uint8_t)vec);
        return c->fault ? -1 : 0;
    }
    return dosdpmi16_exception(d);
}

int dos16_parse_speed(const char *s, uint8_t *speed, uint32_t *cycles) {
    if (!strcmp(s, "auto")) { *speed = DOS16_SPEED_AUTO; return 0; }
    if (!strcmp(s, "max")) { *speed = DOS16_SPEED_MAX; return 0; }
    char *end;
    unsigned long v = strtoul(s, &end, 10);
    if (!*s || *end || v < DOS16_CYCLES_MIN || v > DOS16_CYCLES_MAX) return -1;
    *speed = DOS16_SPEED_FIXED;
    *cycles = (uint32_t)v;
    return 0;
}

int dos16_no_wait_skip;

enum dos16_state dos16_run_ms(struct dos16 *d, uint32_t *idle) {
    struct cpu16 *c = &d->cpu;
    uint32_t still = 0;
    uint64_t stall0 = d->stall_steps;
    if (d->state != DOS16_RUNNING) return d->state;
    // The millisecond's instruction count, set only here, between milliseconds: pc16_now_ns() counts
    // this one's instructions at its rate.
    if (d->speed == DOS16_SPEED_FIXED) d->cycles = d->speed_cycles;
    else if (!dos16_max_speed(d)) d->cycles = d->auto_386 ? DOS16_CYCLES_386CODE : DOS16_CYCLES_DEFAULT;
    else if (d->cycles < DOS16_CYCLES_MIN || d->cycles > DOS16_CYCLES_MAX) d->cycles = DOS16_CYCLES_DEFAULT;
    kbd16_tick(d);
    uint32_t hold = 0;                               // the start of it passes with nothing run, but interrupts come
    if (d->voodoo) {
        voodoo16_tick(d);                            // a swap that waited for a retrace
        hold = voodoo16_hold(d);
        still += hold - (uint32_t)(d->stall_steps - stall0);
    }
    // Real-mode code is translated too (stage 6), so the JIT starts with the program, not with a DPMI
    // client's switch.
    if (!c->jit && !d->no_jit && jit16_init(c, d->jit_threshold) < 0) {
        fprintf(stderr, "w16: no memory for the JIT -- the program runs interpreted\n");
        d->no_jit = 1;                               // asked once, not every millisecond
    }
    d->pos = 0;
    int held = 0;                                    // instructions an interrupt has waited after an SS load
    while (d->pos < d->cycles) {
        picture_due(d);
        pit_update(d);
        sb16_advance(d, pc16_now_ns(d));             // a block that ended raises its interrupt now
        gus16_advance(d, pc16_now_ns(d));
        beep_update(d);
        kbc_update(d);
        int ready = pic_ack(d, 1) >= 0;
        held = ready && (c->flags & F_IF) && held < SS_HOLD_MAX && !d->halted && ss_loaded(d) ? held + 1 : 0;
        if (ready && (c->flags & F_IF) && !held && !(sti_hlt(d) && !d->halted)) {
            dosdpmi16_irq(d, (uint8_t)pic_ack(d, 0));   // real mode's vector, or a DPMI program's handler
            d->halted = 0;
            if (c->fault) break;
        }
        uint32_t next = pos_at(d, next_due(d));
        // A slice ends at the asked picture's retrace too, but it is no event: dos16_next_event_ms(), which
        // a window sleeps to, leaves it out -- an idle machine's memory holds still until its next event.
        if (d->pic_to && pos_at(d, d->pic_due) < next) next = pos_at(d, d->pic_due);
        if (next <= d->pos) next = d->pos + 1;
        if (d->pos < hold) {
            d->pos = next < hold ? next : hold;
            held = 0;                                // nothing ran
            continue;
        }
        if (d->halted) {
            if (!(c->flags & F_IF)) {
                cpu16_set_fault(c, FAULT_INT, "HLT with interrupts off: the machine would stop for good");
                break;
            }
            still += next - d->pos;
            d->pos = next;
            continue;
        }
        uint32_t n = next - d->pos;
        if (ready && n > IRQ_WAIT_STEPS) n = IRQ_WAIT_STEPS;
        if (held) n = 1;
        uint64_t before = c->steps;
        d->slice_steps = before;
        d->in_slice = 1;
        c->cut = 0;                                    // a slice that ended anyway took it already
        c->waiting = 0;                                // ...and a wait a nested run found
        int r = cpu16_run_for(c, n);
        d->in_slice = 0;
        d->pos += (uint32_t)(c->steps - before);
        if (r < 0 && cpu_exception(d) == 0) r = 0;    // the program's own handler takes it
        if (r < 0 || c->exited) break;
        if (c->waiting) {                              // a wait loop changed nothing: idle to the next event,
            c->waiting = 0;                            // the soonest anything outside it can change its memory
            if (next > d->pos) still += next - d->pos, d->pos = next;
        }
        if (r == 1) d->halted = 1;
        else if (c->steps == before) d->pos++;        // nothing ran, and nothing faulted: time still moves
    }
    if (c->fault) dos16_stopped(d);
    else if (c->exited && d->state == DOS16_RUNNING) d->state = DOS16_ENDED;   // a shell may have stopped it
    else {
        audio16_end_ms(d);
        d->ms++;
        auto_look(d);
    }
    if (d->state != DOS16_RUNNING) {
        dos16_release(d);
        d->pic_to = 0;                               // no retrace comes: the caller takes its picture now
    }
    if (idle) *idle = still + (uint32_t)(d->stall_steps - stall0);
    return d->state;
}
