// sb16.c -- a Sound Blaster 16 (dos16.h): the DSP at 22xh that plays a
// program's samples through DMA, the CT1745 mixer at 224h/225h, the OPL3
// FM synthesizer at 388h-38Bh and 220h-223h (228h/229h its OPL2 window), and
// the MPU-401 MIDI port at 330h. The environment says where it is, as
// Creative's installer wrote it: BLASTER=A220 I7 D1 H5 P330 T6 (dos16.c) --
// DOSBox's default card.
//
// TIME IS EMULATED: a transfer takes its frames from DMA as pc16_now_ns()
// passes them (sb16_advance), raising its interrupt when a block's last one
// is taken, and pc16.c ends a slice at that moment (sb16_due) so the program
// hears it on time. What was taken is kept decoded in a small ring for
// audio16.c, which renders each frame AFTER the fact: a transfer remembers
// its stretch [start_ns, stop_ns), so a frame rendered a little late plays
// what was playing at its time, not what the program has started since.
//
// THE OPL'S TIMERS ARE THE CARD'S: the chip (media/uopl.h, Nuked-OPL3) only
// sounds; the status port's timer bits come from emulated time here, which
// is what every AdLib detection routine reads.
//
// MIDI GOES TO A SOUNDFONT, not a Roland: General MIDI through media/umidi.h,
// the bank the Music player uses, loaded at the first byte. The MPU-401 is
// a UART only -- its intelligent mode's sequencer is not built, though its
// commands are acknowledged so a driver's detection finds the port.
//
// THE CARD IS THE PROGRAM'S SETTING (d->card), DOSBox's set: the SB16 above; the SB Pro 2 (DSP 3.02,
// the OPL3, 8-bit stereo through mixer 0Eh, the CT1345 mixer, no 16-bit DMA, no MPU-401); the SB 2.0
// (DSP 2.01, an OPL2, mono, no mixer); an AdLib (an OPL2 at 388h alone); or the PC speaker alone. A
// command a card's DSP lacks is taken and ignored, as DOSBox's sblaster.cpp has each card do (its
// check_sb16_only()), and a DSP before 4.xx reads no argument bytes for the SB16's own commands. An
// OPL2's second bank is not there: 38Ah/38Bh float, and its status reads bits 1-2 set, how a program
// tells it from an OPL3.
//
// Not built: MIDI input (the DSP's 30h/31h and the MPU's read nothing), E2h's
// DMA identification, the ASP, recording anything but silence, and the SB Pro's output filter.
#include "dos16.h"
#include "dossnap16.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "media/umidi.h"
#include "media/uopl.h"

#define NS 1000000000ull
#define OPL_T1_NS 80000ull        // timer 1 counts every 80 microseconds
#define OPL_T2_NS 320000ull       // timer 2 every 320

// The CT1745's 5-bit levels, 2 dB a step down from 0 dB (31), as gains out of 4096; 0 is off.
static const uint16_t level_gain[32] = {
    0, 4, 5, 6, 8, 10, 13, 16, 21, 26, 33, 41, 52, 65, 82, 103,
    130, 163, 205, 258, 325, 410, 516, 649, 817, 1029, 1295, 1631, 2053, 2584, 3254, 4096,
};

// The mixer as the machine starts: master, voice, FM and CD at full, DOSBox's levels rather than the
// chip's -14 dB -- there is no SBSET in AUTOEXEC to raise them. A mixer reset (register 0) comes back here.
static void mixer_reset(struct sb16 *b) {
    memset(b->mix, 0, sizeof b->mix);
    for (unsigned r = 0x30; r <= 0x37; r++) b->mix[r] = 0xF8;   // the CD's too, as DOSBox's
    b->mix[0x3C] = 0x1F;                              // line, CD and mic switched to the output
    b->mix[0x3D] = 0x15;
    b->mix[0x3E] = 0x0B;
    for (unsigned r = 0x44; r <= 0x47; r++) b->mix[r] = 0x80;   // treble and bass flat
}

void sb16_init(struct dos16 *d) {
    struct sb16 *b = &d->sb;
    struct uopl *opl = b->opl;
    memset(b, 0, sizeof *b);
    b->opl = opl;
    if (opl) uopl_reset(opl);
    uadpcm_ct_start(&b->ct, 0x80);
    b->rate = 11025;
    b->stop_ns = UINT64_MAX;
    mixer_reset(b);
}

void sb16_free(struct dos16 *d) {
    uopl_free(d->sb.opl);
    d->sb.opl = 0;
    umidi_close(d->sb.midi);
    d->sb.midi = 0;
}

void sb16_gains(const struct dos16 *d, int32_t voice[2], int32_t fm[2], int32_t master[2]) {
    const uint8_t *m = d->sb.mix;
    for (int i = 0; i < 2; i++) {
        master[i] = level_gain[m[0x30 + i] >> 3];
        voice[i] = level_gain[m[0x32 + i] >> 3] * master[i] / 4096;
        fm[i] = level_gain[m[0x34 + i] >> 3] * master[i] / 4096;
    }
}

void sb16_cd_gain(const struct dos16 *d, int32_t cd[2]) {
    const uint8_t *m = d->sb.mix;
    int mixer = d->card == DOS16_CARD_SB16 || d->card == DOS16_CARD_SBPRO2;
    for (int i = 0; i < 2; i++) {  // no mixer (an SB 2.0, an AdLib, none): the drive's own line out, at full
        cd[i] = mixer ? level_gain[m[0x36 + i] >> 3] * level_gain[m[0x30 + i] >> 3] / 4096 : 4096;
        if (d->card == DOS16_CARD_SB16 && !(m[0x3C] & (i ? 0x02 : 0x04))) cd[i] = 0;   // 3Ch: CD left, right off
    }
}

// --- MIDI out ----------------------------------------------------------------------------

// A channel's state as the byte stream sets it, for a snapshot (dos16.h's shadows). Real-time bytes leave
// running status alone; a system message ends it.
static void midi_shadow(struct sb16 *b, uint8_t v) {
    if (v >= 0xF8) return;
    if (v & 0x80) {
        b->midi_st = v < 0xF0 ? v : 0;
        b->midi_nd = 0;
        return;
    }
    if (!b->midi_st) return;
    unsigned kind = b->midi_st & 0xF0u, ch = b->midi_st & 15u;
    unsigned need = kind == 0xC0 || kind == 0xD0 ? 1 : 2;
    b->midi_d[b->midi_nd++] = v;
    if (b->midi_nd < need) return;
    b->midi_nd = 0;
    if (kind == 0xC0) {
        b->midi_prog[ch] = b->midi_d[0];
        b->midi_progset |= (uint16_t)(1u << ch);
    } else if (kind == 0xB0) {
        uint8_t c = b->midi_d[0], val = b->midi_d[1];
        b->midi_cc[ch][c] = val;
        b->midi_ccset[ch][c >> 3] |= (uint8_t)(1u << (c & 7));
        if (c == 98 || c == 99) b->midi_nrpn |= (uint16_t)(1u << ch);
        else if (c == 100 || c == 101) b->midi_nrpn &= (uint16_t)~(1u << ch);
        else if ((c == 6 || c == 38) && !(b->midi_nrpn & (1u << ch)) && b->midi_cc[ch][101] == 0 &&
                 b->midi_cc[ch][100] < 5 && (b->midi_ccset[ch][100 >> 3] & (1u << (100 & 7)))) {
            unsigned p = b->midi_cc[ch][100];
            b->midi_rpn[ch][p][c == 38] = val;
            b->midi_rpnset[ch][p] |= (uint8_t)(1u << (c == 38));
        }
    } else if (kind == 0xE0) {
        b->midi_bend[ch][0] = b->midi_d[0];
        b->midi_bend[ch][1] = b->midi_d[1];
        b->midi_bendset |= (uint16_t)(1u << ch);
    }
}

// A byte for the synthesizer, from the MPU-401 or the DSP. What played before it is rendered first,
// so a note starts within a frame of its byte, as an OPL write does.
static void midi_out(struct dos16 *d, uint8_t v) {
    struct sb16 *b = &d->sb;
    if (b->midi_failed) return;
    audio16_update(d);
    if (!b->midi && !(b->midi = umidi_open(DOS16_AUDIO_RATE, b->midi_sf2))) {
        b->midi_failed = 1;
        fprintf(stderr, "w16: no SoundFont would load, so MIDI plays nothing\n");
        return;
    }
    b->midi_used = 1;
    d->audio.used = 1;
    dos16_used(d, DOS16_USE_MIDI, 0);
    midi_shadow(b, v);
    umidi_byte(b->midi, v);
}

// --- the DSP's output to the program ------------------------------------------------------

static void put(struct sb16 *b, uint8_t v) {
    if (b->out_n == sizeof b->out) return;
    b->out[(b->out_head + b->out_n++) % sizeof b->out] = v;
}

static uint8_t take(struct sb16 *b) {
    if (!b->out_n) return 0xFF;
    uint8_t v = b->out[b->out_head];
    b->out_head = (b->out_head + 1) % sizeof b->out;
    b->out_n--;
    return v;
}

// --- a transfer ------------------------------------------------------------------------------

// Frame `i`'s time: when the transfer's stretch takes it.
static uint64_t frame_ns(const struct sb16 *b, uint64_t i) {
    return b->start_ns + (uint64_t)(((unsigned __int128)(i - b->pos0) * NS + b->xrate - 1) / b->xrate);
}

// A new stretch from `now`: what was taken stays, what comes is timed from here. The one ending is
// kept: a frame rendered after this, of a time before it, still plays it.
static void restretch(struct sb16 *b, uint64_t now) {
    b->prev_start = b->start_ns;
    b->prev_stop = b->stop_ns < now ? b->stop_ns : now;
    b->prev_pos0 = b->pos0;
    b->prev_xrate = b->xrate;
    b->prev_audible = b->made > b->pos0 && !b->silent && !b->record;
    b->start_ns = now;
    b->pos0 = b->made;
    b->stop_ns = UINT64_MAX;
}

static int is_sb16(const struct dos16 *d) { return d->card == DOS16_CARD_SB16; }
static int has_mixer(const struct dos16 *d) { return d->card == DOS16_CARD_SB16 || d->card == DOS16_CARD_SBPRO2; }
static int is_opl2(const struct dos16 *d) { return d->card == DOS16_CARD_SB2 || d->card == DOS16_CARD_ADLIB; }

static void raise_irq(struct dos16 *d, int bits16) {
    if (bits16) d->sb.irq16 = 1;
    else d->sb.irq8 = 1;
    pc16_irq(d, SB16_IRQ);
}

// A block's last unit taken: its interrupt now, and auto-init goes on with the next. 0 when the
// transfer ended with it.
static int block_end(struct dos16 *d) {
    struct sb16 *b = &d->sb;
    raise_irq(d, b->bits16);
    if (b->autoinit && !b->exit_auto) {
        b->left = b->block_len;
        return 1;
    }
    b->on = 0;
    return 0;
}

// ADPCM's frames up to `want`: a byte taken whenever the last one's samples have all played.
static void adpcm_advance(struct dos16 *d, uint64_t now, uint64_t want) {
    struct sb16 *b = &d->sb;
    while (b->made < want) {
        if (b->aq_i == b->aq_n) {
            uint8_t v;
            if (dma16_read(d, b->dma, &v, 1) != 1) {
                b->stalled = 1;
                b->stop_ns = now;
                return;
            }
            if (b->adpcm_ref) {                       // the reference: no sound of its own
                b->adpcm_ref = 0;
                uadpcm_ct_start(&b->ct, v);
            } else {
                b->aq_n = (uint8_t)uadpcm_ct_byte(&b->ct, b->adpcm, v, b->aq);
                b->aq_i = 0;
            }
            if (!--b->left && !block_end(d)) {
                // The last byte's samples still play: they go in now, and the transfer stops after them.
                while (b->aq_i < b->aq_n) {
                    int16_t s = (int16_t)(((int)b->aq[b->aq_i++] - 0x80) * 256);
                    b->ring[b->made % SB16_RING][0] = b->ring[b->made % SB16_RING][1] = s;
                    b->made++;
                }
                b->stop_ns = frame_ns(b, b->made);
                return;
            }
            continue;
        }
        int16_t s = (int16_t)(((int)b->aq[b->aq_i++] - 0x80) * 256);
        b->ring[b->made % SB16_RING][0] = b->ring[b->made % SB16_RING][1] = s;
        b->made++;
    }
}

void sb16_advance(struct dos16 *d, uint64_t now) {
    struct sb16 *b = &d->sb;
    if (!b->on || b->paused || now < b->start_ns) return;
    if (b->stalled) {                                 // asked again: the channel may be ready now
        b->stalled = 0;
        restretch(b, now);
    }
    uint64_t want = b->pos0 + (uint64_t)((unsigned __int128)(now - b->start_ns) * b->xrate / NS) + 1;
    if (b->adpcm) {
        adpcm_advance(d, now, want);
        return;
    }
    unsigned units = b->stereo ? 2u : 1u, w = b->bits16 ? 2u : 1u;
    while (b->made < want) {
        int16_t s[2] = { 0, 0 };
        // A frame is its units, but no more than the block has left (an odd count in stereo).
        unsigned need = b->left < units ? b->left : units;
        if (!b->nodma) {
            // Units taken before a stall are kept, so a frame never comes out half from each side.
            uint8_t *buf = b->pend + b->npend * w;
            unsigned ask = need - b->npend, got;
            if (b->record) {                          // the input is silence: 80h, or 0 when signed
                for (unsigned i = 0; i < ask; i++) {
                    uint16_t z = b->sign ? 0 : (b->bits16 ? 0x8000 : 0x80);
                    buf[i * w] = (uint8_t)z;
                    if (w == 2) buf[i * w + 1] = (uint8_t)(z >> 8);
                }
                got = dma16_write(d, b->dma, buf, ask);
            } else got = dma16_read(d, b->dma, buf, ask);
            b->npend = (uint8_t)(b->npend + got);
            if (b->npend < need) {                    // masked, or ended short: the DSP waits for it
                b->stalled = 1;
                b->stop_ns = now;
                return;
            }
            b->npend = 0;
            if (!b->record && !b->silent)
                for (unsigned i = 0; i < need; i++) {
                    int v;
                    if (b->bits16) {
                        uint16_t u = (uint16_t)(b->pend[2 * i] | b->pend[2 * i + 1] << 8);
                        v = b->sign ? (int16_t)u : (int)u - 0x8000;
                    } else v = b->sign ? (int8_t)b->pend[i] * 256 : ((int)b->pend[i] - 0x80) * 256;
                    s[i] = (int16_t)v;
                }
            if (need == 1) s[1] = s[0];
        }
        b->ring[b->made % SB16_RING][0] = s[0];
        b->ring[b->made % SB16_RING][1] = s[1];
        b->made++;
        if (b->left > need) {
            b->left -= need;
            continue;
        }
        if (!block_end(d)) {
            b->stop_ns = frame_ns(b, b->made);
            return;
        }
    }
}

uint64_t sb16_due(const struct dos16 *d) {
    const struct sb16 *b = &d->sb;
    if (!b->on || b->paused || b->stalled) return UINT64_MAX;
    if (b->adpcm) {                                   // the frame at which the block's last byte is taken
        uint64_t bytes = b->left - b->adpcm_ref, per = b->adpcm == 4 ? 2 : b->adpcm == 3 ? 3 : 4;
        return frame_ns(b, b->made + (uint64_t)(b->aq_n - b->aq_i) + (bytes ? bytes - 1 : 0) * per);
    }
    unsigned units = b->stereo ? 2u : 1u;
    uint64_t frames = (b->left + units - 1) / units;
    return frame_ns(b, b->made + (frames ? frames - 1 : 0));
}

// Stretch (start, pos0, xrate)'s frame at `t`, interpolated, from the frames below `end`.
static void lookup(const struct sb16 *b, uint64_t t, uint64_t start, uint64_t pos0, uint32_t xrate, uint64_t end,
                   int32_t *l, int32_t *r) {
    unsigned __int128 q = (unsigned __int128)(t - start) * xrate * 65536u / NS;
    uint64_t i = pos0 + (uint64_t)(q >> 16);
    int32_t frac = (int32_t)(q & 0xFFFF);
    if (i >= end) { i = end - 1; frac = 0; }
    if (b->made - i > SB16_RING) i = b->made - SB16_RING;
    const int16_t *s0 = b->ring[i % SB16_RING], *s1 = i + 1 < end ? b->ring[(i + 1) % SB16_RING] : s0;
    *l = s0[0] + (int32_t)(((int64_t)(s1[0] - s0[0]) * frac) >> 16);
    *r = s0[1] + (int32_t)(((int64_t)(s1[1] - s0[1]) * frac) >> 16);
}

void sb16_sample(const struct dos16 *d, uint64_t t, int32_t *l, int32_t *r) {
    const struct sb16 *b = &d->sb;
    *l = *r = b->dac;
    if (t < b->start_ns) {                            // before this stretch: the one before it, if it played
        if (b->prev_audible && t >= b->prev_start && t < b->prev_stop && b->pos0 > b->prev_pos0)
            lookup(b, t, b->prev_start, b->prev_pos0, b->prev_xrate, b->pos0, l, r);
        return;
    }
    if (!b->made || b->made <= b->pos0 || b->silent || b->record || t >= b->stop_ns || (b->on && b->paused)) return;
    lookup(b, t, b->start_ns, b->pos0, b->xrate, b->made, l, r);
}

// A transfer of `len` units (bytes, or words for 16 bits) from now.
static void start(struct dos16 *d, int bits16, int stereo, int sign, int autoinit, int record, uint32_t len) {
    struct sb16 *b = &d->sb;
    restretch(b, pc16_now_ns(d));                     // the stretch ending is kept with its own format
    b->on = 1;
    b->paused = b->stalled = b->exit_auto = 0;
    b->npend = 0;
    b->bits16 = (uint8_t)bits16;
    b->stereo = (uint8_t)stereo;
    b->sign = (uint8_t)sign;
    b->autoinit = (uint8_t)autoinit;
    b->record = (uint8_t)record;
    b->silent = b->nodma = 0;
    b->adpcm = b->adpcm_ref = 0;
    b->aq_n = b->aq_i = 0;
    b->dma = bits16 ? SB16_DMA16 : SB16_DMA8;
    b->xrate = b->rate ? b->rate : 1;
    b->left = b->block_len = len ? len : 1;
    d->audio.used = 1;
    if (!record) dos16_used(d, DOS16_USE_SB, 0);
}

// --- the DSP's commands ----------------------------------------------------------------------

// The argument bytes each command takes (DSP 4.xx); anything else takes none.
static const uint8_t dsp_args[256] = {
    [0x04] = 1, [0x0F] = 1, [0x10] = 1, [0x38] = 1, [0x40] = 1, [0xE0] = 1, [0xE2] = 1, [0xE4] = 1, [0xF9] = 1,
    [0x05] = 2, [0x0E] = 2, [0x14] = 2, [0x16] = 2, [0x17] = 2, [0x24] = 2, [0x41] = 2, [0x42] = 2, [0x48] = 2,
    [0x74] = 2, [0x75] = 2, [0x76] = 2, [0x77] = 2, [0x80] = 2,
    [0xB0 ... 0xCF] = 3,
};
// What a DSP before 4.xx takes: no ASP, and no Bxh/Cxh (DOSBox's dsp_cmd_len_sb).
static uint8_t dsp_args_old(uint8_t c) {
    return (c >= 0xB0 && c <= 0xCF) || c == 0x04 || c == 0x05 || c == 0x0E || c == 0x0F || c == 0xF9 ? 0 : dsp_args[c];
}
// The DSP 4.xx commands a lesser card's DSP takes and ignores.
static int sb16_only(uint8_t c) {
    return (c >= 0xB0 && c <= 0xCF) || c == 0x41 || c == 0x42 || c == 0x45 || c == 0x47 || c == 0xD5 || c == 0xD6 ||
           c == 0xD9 || c == 0xF3;
}

static const char copyright[] = "COPYRIGHT (C) CREATIVE TECHNOLOGY LTD, 1992.";

// dispatch-ok: Creative's DSP command set is fixed, and each case is that command's few lines.
static void command(struct dos16 *d) {
    struct sb16 *b = &d->sb;
    const uint8_t *a = b->args;
    uint8_t c = b->cmd;
    uint32_t len = (uint32_t)(a[0] | a[1] << 8) + 1u;
    if (!is_sb16(d) && sb16_only(c)) return;
    if (c >= 0xB0 && c <= 0xCF) {                     // DSP 4's own: Bxh 16 bits, Cxh 8; bit 3 records, 2 auto-inits
        start(d, c < 0xC0, a[0] & 0x20, a[0] & 0x10, c & 4, c & 8, (uint32_t)(a[1] | a[2] << 8) + 1u);
        return;
    }
    switch (c) {
    case 0x10:                                        // direct DAC
        b->dac = (int16_t)(((int)a[0] - 0x80) * 256);
        d->audio.used = 1;
        dos16_used(d, DOS16_USE_SB, 0);
        return;
    case 0x14: case 0x91: case 0x24: case 0x99: case 0x1C: case 0x90: case 0x2C: case 0x98: {
        // 8-bit mono, single or auto-init, out or in; the auto-init and high-speed ones run 48h's block
        int autoinit = c == 0x1C || c == 0x90 || c == 0x2C || c == 0x98;
        int record = c == 0x24 || c == 0x99 || c == 0x2C || c == 0x98;
        uint32_t n = (c == 0x14 || c == 0x24) ? len : (uint32_t)b->block + 1u;
        // Mixer 0Eh's stereo bit makes these the SB Pro's stereo: the rate set is both channels'.
        int stereo = has_mixer(d) && (b->mix[0x0E] & 2) && !record;
        start(d, 0, stereo, 0, autoinit, record, n);
        if (stereo) b->xrate = b->rate / 2 ? b->rate / 2 : 1;
        return;
    }
    case 0x16: case 0x17: case 0x74: case 0x75: case 0x76: case 0x77: case 0x1F: case 0x7D: case 0x7F: {
        // ADPCM, 2 bits (16h), 4 (74h) or 2.6 (76h); the odd ones and the auto-init ones (1Fh, 7Dh,
        // 7Fh) start "with reference"
        int autoinit = c == 0x1F || c == 0x7D || c == 0x7F;
        start(d, 0, 0, 0, autoinit, 0, autoinit ? (uint32_t)b->block + 1u : len);
        b->adpcm = (c == 0x16 || c == 0x17 || c == 0x1F) ? 2 : (c == 0x74 || c == 0x75 || c == 0x7D) ? 4 : 3;
        b->adpcm_ref = (c & 1) != 0;
        return;
    }
    case 0x30: case 0x31: return;                     // MIDI in: nothing ever arrives
    case 0x34: case 0x35: case 0x36: case 0x37: b->dsp_uart = 1; return;   // 22Ch is MIDI till a reset
    case 0x38: midi_out(d, a[0]); return;
    case 0x80:                                        // silence for `len` samples, then the interrupt
        start(d, 0, 0, 0, 0, 0, len);
        b->silent = b->nodma = 1;
        return;
    case 0x20: put(b, 0x80); return;                  // direct ADC: the input is silent
    case 0x40: b->time_const = a[0]; b->rate = 1000000u / (256u - a[0]); return;
    case 0x41: case 0x42: b->rate = (uint32_t)(a[0] << 8 | a[1]); return;   // high byte first
    case 0x48: b->block = (uint16_t)(a[0] | a[1] << 8); return;
    case 0x45: case 0x47: b->exit_auto = 0; return;   // continue auto-init
    case 0xD9: case 0xDA: b->exit_auto = 1; return;   // end auto-init after this block
    case 0xD0: case 0xD5:                             // pause
        if (b->on && !b->paused) {
            sb16_advance(d, pc16_now_ns(d));
            b->paused = 1;
            b->stop_ns = pc16_now_ns(d);
        }
        return;
    case 0xD4: case 0xD6:                             // continue
        if (b->on && b->paused) {
            b->paused = 0;
            restretch(b, pc16_now_ns(d));
        }
        return;
    case 0xD1: b->speaker = 1; return;                // the SB16 plays regardless; only D8h reports it
    case 0xD3: b->speaker = 0; return;
    case 0xD8: put(b, b->speaker ? 0xFF : 0x00); return;
    case 0xE0: put(b, (uint8_t)~a[0]); return;        // identification: the byte inverted
    case 0xE1: {                                      // the version: 4.05, 3.02 or 2.01
        static const uint8_t ver[DOS16_CARD_SPEAKER + 1][2] = { [DOS16_CARD_SB16] = { 4, 5 }, [DOS16_CARD_SBPRO2] = { 3, 2 },
                                          [DOS16_CARD_SB2] = { 2, 1 } };
        put(b, ver[d->card][0]);
        put(b, ver[d->card][1]);
        return;
    }
    case 0xE3: for (const char *p = copyright; ; p++) { put(b, (uint8_t)*p); if (!*p) break; } return;
    case 0xE4: b->test = a[0]; return;
    case 0xE8: put(b, b->test); return;
    case 0xF2: raise_irq(d, 0); return;
    case 0xF3: raise_irq(d, 1); return;
    case 0xF8: put(b, 0); return;
    default: return;
    }
}

static void dsp_write(struct dos16 *d, uint8_t v) {
    struct sb16 *b = &d->sb;
    if (b->dsp_uart) {
        midi_out(d, v);
        return;
    }
    if (b->need) {
        b->args[b->nargs++] = v;
        if (--b->need) return;
        command(d);
        return;
    }
    b->cmd = v;
    b->nargs = 0;
    b->need = is_sb16(d) ? dsp_args[v] : dsp_args_old(v);
    if (!b->need) command(d);
}

// 226h: a 1 then a 0 resets the DSP -- a transfer ends, and AAh is ready to read.
static void dsp_reset(struct dos16 *d, uint8_t v) {
    struct sb16 *b = &d->sb;
    v &= 1;
    if (b->reset && !v) {
        if (b->on) {
            b->on = 0;
            b->stop_ns = pc16_now_ns(d);
        }
        b->need = 0;
        b->irq8 = b->irq16 = 0;
        b->out_n = 0;
        b->npend = 0;
        b->speaker = 0;
        b->dac = 0;
        b->dsp_uart = 0;
        b->adpcm = 0;
        uadpcm_ct_start(&b->ct, 0x80);               // silence, for a transfer with no reference (DOSBox: 0)
        put(b, 0xAA);
    }
    b->reset = v;
}

// --- the mixer -------------------------------------------------------------------------------

// The SB Pro's registers a program may still use, as their SB16 pairs (left, then right): each
// holds a 4-bit level a nibble, the left in the high one.
static int pro_pair(uint8_t r) {
    switch (r) {
    case 0x04: return 0x32;                           // voice
    case 0x22: return 0x30;                           // master
    case 0x26: return 0x34;                           // FM
    case 0x28: return 0x36;                           // CD
    case 0x2E: return 0x38;                           // line
    default: return 0;
    }
}

// The SB Pro 2's CT1345 has only these; the rest of the SB16's are not there.
static int ct1345_reg(uint8_t r) {
    return r == 0x00 || r == 0x04 || r == 0x0A || r == 0x0C || r == 0x0E || r == 0x22 || r == 0x26 || r == 0x28 ||
           r == 0x2E || (r >= 0x80 && r <= 0x82);
}

static void mixer_write(const struct dos16 *d, struct sb16 *b, uint8_t v) {
    uint8_t r = b->mix_i;
    if (d->card == DOS16_CARD_SBPRO2 && !ct1345_reg(r)) return;
    if (r == 0x00) { mixer_reset(b); return; }
    if (r == 0x80 || r == 0x81 || r == 0x82) return;  // the IRQ and DMA are BLASTER's, and 82h only reads
    int pair = pro_pair(r);
    if (pair) {
        b->mix[pair] = (uint8_t)((v & 0xF0) | 0x08);
        b->mix[pair + 1] = (uint8_t)((v & 0x0F) << 4 | 0x08);
        return;
    }
    if (r == 0x0A) { b->mix[0x3A] = (uint8_t)((v & 7) << 5); return; }   // mic
    b->mix[r] = v;
}

// A register a card's mixer lacks reads 0Ah, as DOSBox answers one.
static uint8_t mixer_read(const struct dos16 *d, const struct sb16 *b) {
    uint8_t r = b->mix_i;
    if (d->card == DOS16_CARD_SBPRO2 && !ct1345_reg(r)) return 0x0A;
    switch (r) {
    case 0x00: return 0x00;
    case 0x80: return SB16_IRQ == 5 ? 0x02 : SB16_IRQ == 7 ? 0x04 : SB16_IRQ == 10 ? 0x08 : 0x01;
    case 0x81: return (uint8_t)(1u << SB16_DMA8 | (is_sb16(d) ? 1u << SB16_DMA16 : 0));
    case 0x82: return (uint8_t)((is_sb16(d) ? 0x20 : 0) | b->irq8 | b->irq16 << 1);   // 20h: an SB16's revision bits
    case 0x0E: return (uint8_t)(0x11 | (b->mix[0x0E] & 0x22));   // stereo (bit 1) and the filter (bit 5)
    case 0x0A: return (uint8_t)((b->mix[0x3A] >> 5) & (is_sb16(d) ? 7 : 6));
    default: break;
    }
    int pair = pro_pair(r);
    if (pair) return (uint8_t)((b->mix[pair] & 0xF0) | b->mix[pair + 1] >> 4);
    return b->mix[r];
}

// --- the OPL3 --------------------------------------------------------------------------------

static uint8_t opl_status(struct dos16 *d) {
    struct sb16 *b = &d->sb;
    uint64_t now = pc16_now_ns(d);
    static const uint8_t flag[2] = { 0x40, 0x20 }, mask[2] = { 0x40, 0x20 };
    static const uint64_t tick[2] = { OPL_T1_NS, OPL_T2_NS };
    for (int i = 0; i < 2; i++)
        if ((b->t_ctl & (1u << i)) && !(b->t_ctl & mask[i]) && now >= b->t_start[i] + (256u - b->t_count[i]) * tick[i])
            b->t_flags |= flag[i];
    uint8_t s = b->t_flags ? (uint8_t)(b->t_flags | 0x80) : 0;
    return is_opl2(d) ? (uint8_t)(s | 0x06) : s;      // bits 1-2: set on an OPL2, clear on an OPL3
}

// Port `off` (0-3) of the OPL's window: the address and data of each bank.
static void opl_port(struct dos16 *d, unsigned off, int out, uint8_t *v) {
    struct sb16 *b = &d->sb;
    if (!out) {
        *v = off & 1 ? 0xFF : opl_status(d);
        return;
    }
    if (!(off & 1)) {
        b->opl_reg = (uint16_t)((off & 2 ? 0x100 : 0) | *v);
        return;
    }
    uint16_t reg = b->opl_reg;
    if (reg == 0x02 || reg == 0x03) b->t_count[reg - 2] = *v;
    else if (reg == 0x04) {                           // the timers' control: bit 7 clears their flags
        if (*v & 0x80) b->t_flags = 0;
        else {
            uint64_t now = pc16_now_ns(d);
            for (int i = 0; i < 2; i++)
                if ((*v & (1u << i)) && !(b->t_ctl & (1u << i))) b->t_start[i] = now;
            b->t_ctl = *v;
        }
        return;
    }
    audio16_update(d);                                // what played before this write
    if (!b->opl && !(b->opl = uopl_new(DOS16_AUDIO_RATE))) return;
    if ((reg & 0xFF) >= 0x20 || reg == 0x105 || reg == 0x104 || reg == 0x08) {
        b->opl_used = 1;                              // a voice or the chip's mode: worth rendering
        d->audio.used = 1;
        dos16_used(d, DOS16_USE_FM, 0);
    }
    uopl_write(b->opl, reg, *v);
}

// --- the MPU-401 -----------------------------------------------------------------------------

// A byte for the program at 330h. NO INTERRUPT: drivers poll for an acknowledgement, and on the SB16
// the MPU-401 shares IRQ 7 -- a game's DMA handler would take one as a block's end. MIDI input, an
// interrupt's other reason, never comes.
static void mpu_put(struct dos16 *d, uint8_t v) {
    struct sb16 *b = &d->sb;
    if (b->mpu_n == sizeof b->mpu_q) return;
    b->mpu_q[(b->mpu_head + b->mpu_n++) % sizeof b->mpu_q] = v;
}

// 331h: a command. In UART mode only FFh is one, and it leaves UART mode without an acknowledgement
// -- why drivers send FFh twice. Otherwise each is acknowledged (FEh), and ACh and ADh answer after.
static void mpu_command(struct dos16 *d, uint8_t v) {
    struct sb16 *b = &d->sb;
    if (b->mpu_uart) {
        if (v == 0xFF) b->mpu_uart = 0;
        return;
    }
    if (v == 0xFF) b->mpu_n = 0;                      // a reset: what was waiting is gone
    mpu_put(d, 0xFE);
    switch (v) {
    case 0x3F: b->mpu_uart = 1; break;
    case 0xAC: mpu_put(d, 0x15); break;               // version 1.5
    case 0xAD: mpu_put(d, 0x01); break;               // revision 1
    case 0xFF: break;
    default: {
        static uint8_t said;
        if (!said) {
            said = 1;
            fprintf(stderr, "w16: MPU-401 command %02Xh: its intelligent mode is not built, only UART\n", v);
        }
        break;
    }
    }
}

static void mpu_port(struct dos16 *d, unsigned off, int out, uint8_t *v) {
    struct sb16 *b = &d->sb;
    if (out) {
        if (off) mpu_command(d, *v);
        else if (b->mpu_uart) midi_out(d, *v);       // intelligent mode's data would be its commands' bytes
        return;
    }
    if (off) {                                        // bit 7 clear: a byte to read; bit 6 clear: ready
        *v = b->mpu_n ? 0x3F : 0xBF;
        return;
    }
    if (!b->mpu_n) {
        *v = 0xFF;
        return;
    }
    *v = b->mpu_q[b->mpu_head];
    b->mpu_head = (uint8_t)((b->mpu_head + 1) % sizeof b->mpu_q);
    b->mpu_n--;
}

// --- the ports -------------------------------------------------------------------------------

// Which ports answer is the card's: the OPL at 388h (an OPL2's first bank only), the Sound Blasters'
// 22xh (the OPL there an OPL3's at 220h-223h, every one's at 228h/229h), the MPU-401 an SB16's alone.
int sb16_port(struct dos16 *d, uint16_t port, int out, uint8_t *v) {
    struct sb16 *b = &d->sb;
    if (d->card == DOS16_CARD_SPEAKER) return 0;
    if (port >= 0x388 && port <= 0x38B) {
        if (is_opl2(d) && port >= 0x38A) return 0;
        opl_port(d, port - 0x388u, out, v);
        return 1;
    }
    if (port == SB16_MPU || port == SB16_MPU + 1) {
        if (!is_sb16(d)) return 0;
        mpu_port(d, port - SB16_MPU, out, v);
        return 1;
    }
    if (port < 0x220 || port > 0x22F || d->card == DOS16_CARD_ADLIB) return 0;
    unsigned off = port - 0x220u;
    if (off == 8 || off == 9 || (off <= 3 && !is_opl2(d))) {
        opl_port(d, off & 3, out, v);
        return 1;
    }
    if (off <= 3 || ((off == 4 || off == 5) && !has_mixer(d))) return 0;   // the SB 2.0: no stereo FM, no mixer
    if (off == 0xF && !is_sb16(d)) return 0;          // 22Fh: the 16-bit interrupt's acknowledgement
    if (out) {
        switch (off) {
        case 0x4: b->mix_i = *v; break;
        case 0x5: audio16_update(d); mixer_write(d, b, *v); break;
        case 0x6: audio16_update(d); dsp_reset(d, *v); break;
        case 0xC: audio16_update(d); dsp_write(d, *v); break;
        default: break;
        }
        return 1;
    }
    switch (off) {
    case 0x4: *v = b->mix_i; break;
    case 0x5: *v = mixer_read(d, b); break;
    case 0xA: *v = take(b); break;
    case 0xC: *v = b->reset ? 0xFF : (++b->busy & 8) ? 0xFF : 0x7F; break;   // bit 7: busy, now and then
    case 0xE:                                         // data waiting (bit 7); reading it acknowledges 8 bits
        b->irq8 = 0;
        *v = b->out_n ? 0xFF : 0x7F;
        break;
    case 0xF: b->irq16 = 0; *v = 0xFF; break;
    default: *v = 0xFF; break;
    }
    return 1;
}

// --- snapshots (dossnap16.h) ------------------------------------------------------------------
// The OPL3 as bytes, exactly as it was (uopl_save()); a new MIDI synth told each channel's bank, program,
// controllers, registered parameters and bend.

void sb16_snap_save(struct dos16 *d, struct snap16_w *w) {
    snap16_tag(w, "OPL3");
    snap16_u32(w, d->sb.opl ? (uint32_t)uopl_state_size() : 0);
    if (!d->sb.opl) return;
    uint8_t *buf = malloc(uopl_state_size());
    if (!buf) { snap16_fail(w, "no memory for the snapshot"); return; }
    uopl_save(d->sb.opl, buf);
    snap16_put(w, buf, uopl_state_size());
    free(buf);
}

int sb16_snap_load(struct dos16 *d, struct snap16_r *r) {
    if (snap16_rtag(r, "OPL3") < 0) return -1;
    uint32_t n = snap16_ru32(r);
    if (r->err || !n) return r->err ? -1 : 0;
    if (n != uopl_state_size() || n > r->n - r->at) { snap16_bad(r, "it was made by a different version of w16 (the OPL3)"); return -1; }
    if (!(d->sb.opl = uopl_new(DOS16_AUDIO_RATE)) || uopl_load(d->sb.opl, r->p + r->at, n) < 0) {
        snap16_bad(r, "the snapshot's OPL3 would not load");
        return -1;
    }
    r->at += n;
    return 0;
}

static void cc_out(struct sb16 *b, unsigned ch, unsigned c, uint8_t v) {
    umidi_byte(b->midi, (uint8_t)(0xB0 | ch));
    umidi_byte(b->midi, (uint8_t)c);
    umidi_byte(b->midi, v);
}

void sb16_snap_rebuild(struct dos16 *d) {
    struct sb16 *b = &d->sb;
    if (b->midi_used && !b->midi_failed && (b->midi = umidi_open(DOS16_AUDIO_RATE, b->midi_sf2))) {
        for (unsigned ch = 0; ch < 16; ch++) {
            for (unsigned pass = 0; pass < 2; pass++) {       // the bank, the program, then the rest
                for (unsigned c = 0; c < 120; c++) {          // 120-127 are commands, not settings
                    int bank = c == 0 || c == 32;
                    // Data Entry and the parameter numbers are below, in the order that means them.
                    int param = c == 6 || c == 38 || (c >= 98 && c <= 101);
                    if (param || bank != !pass || !(b->midi_ccset[ch][c >> 3] & (1u << (c & 7)))) continue;
                    cc_out(b, ch, c, b->midi_cc[ch][c]);
                }
                if (pass == 0 && (b->midi_progset & (1u << ch))) {
                    umidi_byte(b->midi, (uint8_t)(0xC0 | ch));
                    umidi_byte(b->midi, b->midi_prog[ch]);
                }
            }
            for (unsigned p = 0; p < 5; p++) {                // each registered parameter: chosen, then set
                if (!b->midi_rpnset[ch][p]) continue;
                cc_out(b, ch, 101, 0);
                cc_out(b, ch, 100, (uint8_t)p);
                if (b->midi_rpnset[ch][p] & 1) cc_out(b, ch, 6, b->midi_rpn[ch][p][0]);
                if (b->midi_rpnset[ch][p] & 2) cc_out(b, ch, 38, b->midi_rpn[ch][p][1]);
            }
            // The parameter the program had chosen last, chosen again: its next Data Entry means it.
            const uint8_t *sel = b->midi_nrpn & (1u << ch) ? (const uint8_t[]){ 99, 98 } : (const uint8_t[]){ 101, 100 };
            for (unsigned k = 0; k < 2; k++)
                if (b->midi_ccset[ch][sel[k] >> 3] & (1u << (sel[k] & 7))) cc_out(b, ch, sel[k], b->midi_cc[ch][sel[k]]);
            if (b->midi_bendset & (1u << ch)) {
                umidi_byte(b->midi, (uint8_t)(0xE0 | ch));
                umidi_byte(b->midi, b->midi_bend[ch][0]);
                umidi_byte(b->midi, b->midi_bend[ch][1]);
            }
        }
        // The stream's own place: a byte of a message was waiting when the snapshot was taken.
        if (b->midi_st) {
            umidi_byte(b->midi, b->midi_st);
            for (unsigned i = 0; i < b->midi_nd; i++) umidi_byte(b->midi, b->midi_d[i]);
        }
    }
}
