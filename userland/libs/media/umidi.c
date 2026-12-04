// umidi.c -- a live MIDI out port over usnd_synth (media/umidi.h).
#include "media/umidi.h"

#include <stdlib.h>
#include "media/usnd_sf2.h"
#include "media/usnd_synth.h"

#define SYSEX_KEEP 12           // a reset's bytes; a longer message is only skipped

struct umidi {
    struct sf2_bank *bank;
    struct usynth *syn;
    uint8_t status;             // the running status: a channel message's, 0 none
    uint8_t data[2], have, need;
    uint8_t skip;               // a system common message's data bytes still to skip
    uint8_t in_sysex;
    uint8_t sysex[SYSEX_KEEP];
    size_t sysex_n;
};

int umidi_sysex_is_reset(const uint8_t *p, size_t n) {
    if (n >= 4 && p[0] == 0x7E && p[2] == 0x09 && (p[3] == 0x01 || p[3] == 0x03)) return 1;
    if (n >= 7 && p[0] == 0x41 && p[2] == 0x42 && p[3] == 0x12 &&
        p[4] == 0x40 && p[5] == 0x00 && p[6] == 0x7F) return 1;
    if (n >= 6 && p[0] == 0x43 && (p[1] & 0xF0) == 0x10 && p[2] == 0x4C &&
        p[3] == 0 && p[4] == 0 && p[5] == 0x7E) return 1;
    return 0;
}

struct umidi *umidi_open(uint32_t rate, const char *sf2) {
    struct umidi *m = calloc(1, sizeof *m);
    if (!m) return 0;
    if (sf2_get_default(sf2, &m->bank) != 0 || !(m->syn = usynth_new(m->bank, rate))) {
        umidi_close(m);
        return 0;
    }
    return m;
}

void umidi_close(struct umidi *m) {
    if (!m) return;
    usynth_free(m->syn);
    sf2_put(m->bank);
    free(m);
}

void umidi_reset(struct umidi *m) {
    usynth_reset(m->syn);
    m->status = m->have = m->need = m->skip = m->in_sysex = 0;
}

static void end_sysex(struct umidi *m) {
    if (m->in_sysex && m->sysex_n <= SYSEX_KEEP && umidi_sysex_is_reset(m->sysex, m->sysex_n)) usynth_reset(m->syn);
    m->in_sysex = 0;
}

void umidi_byte(struct umidi *m, uint8_t b) {
    if (b >= 0xF8) return;                           // real time: clock, start, active sensing...
    if (b & 0x80) {
        end_sysex(m);                                // any status ends a SysEx, F7h or not
        m->have = 0;
        if (b < 0xF0) {
            m->status = b;
            m->need = (b & 0xF0) == 0xC0 || (b & 0xF0) == 0xD0 ? 1 : 2;
            return;
        }
        m->status = 0;                               // a system message cancels running status
        m->skip = 0;
        if (b == 0xF0) {
            m->in_sysex = 1;
            m->sysex_n = 0;
        } else if (b == 0xF1 || b == 0xF3) m->skip = 1;
        else if (b == 0xF2) m->skip = 2;
        return;
    }
    if (m->in_sysex) {
        if (m->sysex_n < SYSEX_KEEP) m->sysex[m->sysex_n] = b;
        if (m->sysex_n <= SYSEX_KEEP) m->sysex_n++;
        return;
    }
    if (m->skip) { m->skip--; return; }
    if (!m->status) return;                          // data with no status to run: dropped, as a module does
    m->data[m->have++] = b;
    if (m->have < m->need) return;
    m->have = 0;
    usynth_message(m->syn, m->status, m->data[0], m->need == 2 ? m->data[1] : 0);
}

void umidi_render(struct umidi *m, int32_t *out, long frames) { usynth_render(m->syn, out, frames); }
