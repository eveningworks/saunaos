// media/uopl.c -- media/uopl.h over Nuked-OPL3. The vendored source is
// compiled as part of this file, named by its path from here so every build
// of libmedia (the Makefile's, the host checks') finds it with no flag of its
// own; the port lands in libmedia with the wrapper, and callers use uopl_*().
#include "media/uopl.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../../third_party/nukedopl3/upstream/opl3.c"

struct uopl {
    opl3_chip chip;
    unsigned rate;
};

struct uopl *uopl_new(unsigned rate) {
    struct uopl *o = calloc(1, sizeof *o);
    if (!o) return NULL;
    o->rate = rate;
    OPL3_Reset(&o->chip, rate);
    return o;
}

void uopl_free(struct uopl *o) { free(o); }

void uopl_reset(struct uopl *o) { OPL3_Reset(&o->chip, o->rate); }

void uopl_write(struct uopl *o, unsigned reg, uint8_t v) { OPL3_WriteReg(&o->chip, (uint16_t)(reg & 0x1FF), v); }

void uopl_render(struct uopl *o, int16_t *out, unsigned frames) {
    for (unsigned i = 0; i < frames; i++) OPL3_GenerateResampled(&o->chip, out + 2 * i);
}

// --- the state as bytes -----------------------------------------------------------------------
// Each pointer field of opl3_chip, named: a slot's channel, chip, modulator input and tremolo, a
// channel's two slots, pair, chip and four outputs. Offset + 1 from the chip, 0 for NULL.

#define UOPL_PTRS(X, c)                                                                            \
    for (unsigned i = 0; i < 36; i++) {                                                            \
        X(c->slot[i].channel); X(c->slot[i].chip); X(c->slot[i].mod); X(c->slot[i].trem);          \
    }                                                                                              \
    for (unsigned i = 0; i < 18; i++) {                                                            \
        X(c->channel[i].slotz[0]); X(c->channel[i].slotz[1]); X(c->channel[i].pair);               \
        X(c->channel[i].chip);                                                                     \
        for (unsigned k = 0; k < 4; k++) X(c->channel[i].out[k]);                                  \
    }

size_t uopl_state_size(void) { return sizeof(struct uopl); }

void uopl_save(const struct uopl *o, void *out) {
    struct uopl *t = out;
    memcpy(t, o, sizeof *t);
    const uint8_t *base = (const uint8_t *)&o->chip;
    opl3_chip *c = &t->chip;
#define TO_OFF(f) (f) = (void *)((f) ? (uintptr_t)((const uint8_t *)(f) - base) + 1 : 0)
    UOPL_PTRS(TO_OFF, c)
#undef TO_OFF
}

int uopl_load(struct uopl *o, const void *in, size_t n) {
    if (n != sizeof *o) return -1;
    struct uopl *t = malloc(sizeof *t);
    if (!t) return -1;
    memcpy(t, in, sizeof *t);
    uint8_t *base = (uint8_t *)&o->chip;
    opl3_chip *c = &t->chip;
    int bad = 0;
    // An offset must leave room for the field it names inside the chip: a slot or channel at least a byte.
#define TO_PTR(f) do {                                                                             \
        uintptr_t v = (uintptr_t)(f);                                                               \
        if (v > sizeof(opl3_chip)) bad = 1;                                                         \
        (f) = v && !bad ? (void *)(base + v - 1) : 0;                                               \
    } while (0)
    UOPL_PTRS(TO_PTR, c)
#undef TO_PTR
    if (!bad) memcpy(o, t, sizeof *o);
    free(t);
    return bad ? -1 : 0;
}
