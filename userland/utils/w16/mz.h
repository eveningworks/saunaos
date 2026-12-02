// mz.h -- a DOS program's file: the MZ executable header and its
// relocations, or a .COM image (mz.c). The file is UNTRUSTED: every field is
// checked against the size before it is believed, as ne.c's are.
#ifndef W16_MZ_H
#define W16_MZ_H

#include <stdint.h>

#define MZ_COM_MAX 0xFEFEu     // a .COM image, its PSP and the stack's first word share one 64 KiB segment

enum {
    MZ_E_SHORT = -1,     // shorter than the header
    MZ_E_NOT_MZ = -2,    // no MZ (or ZM) signature
    MZ_E_HEADER = -3,    // the header's own size is past the file or smaller than the fixed part
    MZ_E_RELOC = -4,     // the relocation table lies outside the file
    MZ_E_EMPTY = -5,     // nothing to load
    MZ_E_TOO_BIG = -6,   // a .COM image past MZ_COM_MAX, or a load module past conventional memory
};

struct mz_image {
    int com;                 // 1: a .COM image (no header), loaded whole at PSP:0100
    uint32_t load_off;       // the load module's first byte in the file
    uint32_t load_size;      // its length, clamped to the file as DOS clamps it
    uint16_t nrelocs, minalloc, maxalloc;   // the last two in paragraphs past the load module
    uint32_t reloc_off;
    uint16_t ss, sp, cs, ip;  // relative to the load segment (a .COM: PSP-relative, cs = 0, ip 0x100)
};

// An MZ executable with no new-format header behind it. 0, or MZ_E_*.
int mz_parse(const uint8_t *img, uint32_t size, struct mz_image *m);
// A .COM image: the whole file. 0, or MZ_E_*.
int mz_com(uint32_t size, struct mz_image *m);
// Either: an MZ file by its signature (MZ or ZM), anything else as a .COM image, as DOS's EXEC decides.
int mz_open(const uint8_t *img, uint32_t size, struct mz_image *m);
// Relocation i (< nrelocs): the word at load segment + seg : off gets the load segment added.
void mz_reloc(const struct mz_image *m, const uint8_t *img, unsigned i, uint16_t *off, uint16_t *seg);
// Whether `img` is a DOS program w16 should run as one: an MZ file whose header names no NE, PE or
// LE behind it, or a file named *.COM with no MZ signature (DOS's EXEC goes by the signature; the
// name gate keeps a document from being run as code).
int mz_is_dos(const uint8_t *img, uint32_t size, const char *path);
const char *mz_strerror(int err);
void mz_print_info(const struct mz_image *m, const uint8_t *img);

#endif
