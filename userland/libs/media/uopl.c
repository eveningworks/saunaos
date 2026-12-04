// media/uopl.c -- media/uopl.h over Nuked-OPL3. The vendored source is
// compiled as part of this file, named by its path from here so every build
// of libmedia (the Makefile's, the host checks') finds it with no flag of its
// own; the port lands in libmedia with the wrapper, and callers use uopl_*().
#include "media/uopl.h"

#include <stdlib.h>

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
