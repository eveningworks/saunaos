// media/uopl.h -- an OPL3 FM synthesizer (Yamaha's YMF262, the AdLib's
// OPL2 as its subset): register writes in, stereo 16-bit samples out at a
// rate the caller names. The chip is Nuked-OPL3 (userland/third_party/
// nukedopl3, LGPL-2.1-or-later), compiled into libmedia ONLY, so a program
// that plays FM links it from /lib/libmedia.so and can be relinked against a
// modified copy.
//
// THE CHIP ONLY: its address latch, status port and timers belong to the
// card it sits on, whose clock the caller keeps (w16's DOS machine runs on
// emulated time, so the timers are its: userland/utils/w16/sb16.c).
#ifndef UOPL_H
#define UOPL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct uopl;

// A chip at its power-on state, producing `rate` frames a second. NULL when out of memory.
struct uopl *uopl_new(unsigned rate);
void uopl_free(struct uopl *o);
// Every register cleared, as the chip's reset pin leaves it.
void uopl_reset(struct uopl *o);
// Register `reg` of the two banks (0x000-0x0FF the first, 0x100-0x1FF the second) set to `v`.
void uopl_write(struct uopl *o, unsigned reg, uint8_t v);
// The next `frames` frames, left then right, into `out`.
void uopl_render(struct uopl *o, int16_t *out, unsigned frames);

// THE CHIP'S WHOLE STATE AS BYTES -- every envelope, phase and timer, so a note sounding goes on
// sounding -- for a program's snapshot (w16's DOS machine). Its pointers, all into the chip itself, are
// written as offsets, so the bytes load into another chip in another process. uopl_load(): 0, or -1
// for bytes not from this build's chip (the size, or an offset past it), the chip then unchanged.
size_t uopl_state_size(void);
void uopl_save(const struct uopl *o, void *out);
int uopl_load(struct uopl *o, const void *in, size_t n);

#ifdef __cplusplus
}
#endif

#endif
