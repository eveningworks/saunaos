// mz.c -- the DOS executable formats (mz.h). Every header field is checked
// against the file before it is used; a relocation's SITE is the loader's to
// check (dos16.c), since it names memory, not the file.
#include "mz.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#define MZ_LOAD_MAX 0xA0000u   // conventional memory: no load module can be larger

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static int is_mz(const uint8_t *img, uint32_t size) {
    return size >= 2 && ((img[0] == 'M' && img[1] == 'Z') || (img[0] == 'Z' && img[1] == 'M'));
}

int mz_parse(const uint8_t *img, uint32_t size, struct mz_image *m) {
    memset(m, 0, sizeof *m);
    if (size < 0x1C) return MZ_E_SHORT;
    if (!is_mz(img, size)) return MZ_E_NOT_MZ;
    uint32_t last = rd16(img + 2) & 0x1FF, pages = rd16(img + 4);
    uint32_t hdr = (uint32_t)rd16(img + 8) * 16;
    if (hdr < 0x1C || hdr > size) return MZ_E_HEADER;
    // The image the header claims: whole 512-byte pages, the last one partly used. DOS loads what
    // the file holds of it, so a file shorter than its header says loads short rather than failing.
    uint32_t image = pages * 512 - (last ? 512 - last : 0);
    if (pages == 0 || image <= hdr) return MZ_E_EMPTY;
    if (image > size) image = size;
    m->load_off = hdr;
    m->load_size = image - hdr;
    if (m->load_size == 0) return MZ_E_EMPTY;
    if (m->load_size > MZ_LOAD_MAX) return MZ_E_TOO_BIG;
    m->nrelocs = rd16(img + 6);
    m->reloc_off = rd16(img + 0x18);
    if (m->nrelocs && (m->reloc_off > size || 4u * m->nrelocs > size - m->reloc_off)) return MZ_E_RELOC;
    m->minalloc = rd16(img + 0x0A);
    m->maxalloc = rd16(img + 0x0C);
    m->ss = rd16(img + 0x0E);
    m->sp = rd16(img + 0x10);
    m->ip = rd16(img + 0x14);
    m->cs = rd16(img + 0x16);
    return 0;
}

int mz_com(uint32_t size, struct mz_image *m) {
    memset(m, 0, sizeof *m);
    if (size == 0) return MZ_E_EMPTY;
    if (size > MZ_COM_MAX) return MZ_E_TOO_BIG;
    m->com = 1;
    m->load_size = size;
    m->ip = 0x100;
    m->sp = 0xFFFE;
    return 0;
}

int mz_open(const uint8_t *img, uint32_t size, struct mz_image *m) {
    return is_mz(img, size) ? mz_parse(img, size, m) : mz_com(size, m);
}

void mz_reloc(const struct mz_image *m, const uint8_t *img, unsigned i, uint16_t *off, uint16_t *seg) {
    const uint8_t *p = img + m->reloc_off + 4u * i;
    *off = rd16(p);
    *seg = rd16(p + 2);
}

// A PE's DOS stub that is a program of its own -- Comanche's Windows 95 update starts C1.EXE from it,
// an HX-style stub loads the PE under DOS -- rather than a linker's "cannot be run in DOS mode": a
// load module of a real program's size, with no such message in it. DOS runs every stub; w16 runs
// these as DOS programs and leaves the rest refused, so a Win32 program is never a broken DOS one.
#define MZ_REAL_STUB 512
static int holds(const uint8_t *p, uint32_t n, const char *text) {
    size_t t = strlen(text);
    for (uint32_t i = 0; i + t <= n; i++)
        if (!memcmp(p + i, text, t)) return 1;
    return 0;
}

// The stub is measured to the new header: a linker's MZ header often claims more (MSVC's 1104 bytes).
static int real_stub(const uint8_t *img, uint32_t size, uint32_t pe_at) {
    static const char *const SAYS_WINDOWS[] = { "run in DOS mode", "run under Win32", "requires Microsoft Windows" };
    struct mz_image m;
    if (mz_parse(img, size, &m) || pe_at <= m.load_off) return 0;
    uint32_t n = m.load_size < pe_at - m.load_off ? m.load_size : pe_at - m.load_off;
    if (n < MZ_REAL_STUB) return 0;
    for (unsigned i = 0; i < sizeof SAYS_WINDOWS / sizeof SAYS_WINDOWS[0]; i++)
        if (holds(img + m.load_off, n, SAYS_WINDOWS[i])) return 0;
    return 1;
}

int mz_is_dos(const uint8_t *img, uint32_t size, const char *path) {
    if (is_mz(img, size)) {
        // A new-format header named at 3Ch makes it Windows' or a 32-bit Windows program, whatever its
        // relocation offset says (some NE linkers write one below 40h); an old DOS program's 3Ch is code
        // or relocations, and names one of those signatures only by accident. LE and LX are a DOS
        // extender's -- DOS/4GW's, DOS/32A's -- whose MZ stub starts the extender: DOS runs the stub.
        // A PE is DOS's only when its stub is a real program (real_stub()).
        if (size < 0x40) return 1;
        uint32_t at = rd16(img + 0x3C) | (uint32_t)rd16(img + 0x3E) << 16;
        if (at == 0 || at > size - 2) return 1;
        // An NE whose target OS (byte 36h) is OS/2 is no Windows program: Borland Pascal's and C++'s
        // 16-bit DPMI programs (Tyrian's SETUP.EXE) are marked so, and DOS runs their stub, which starts
        // RTM. Windows' own say 2 (4 Windows/386's, 0 before 3.0), so only OS/2's is DOS's.
        const uint8_t *sig = img + at;
        if (sig[0] == 'N' && sig[1] == 'E' && at + 0x36 < size && sig[0x36] == 1) return 1;
        if (sig[0] == 'P' && sig[1] == 'E') return real_stub(img, size, at);
        return !(sig[0] == 'N' && sig[1] == 'E');
    }
    const char *dot = path ? strrchr(path, '.') : 0;
    return dot && !strcasecmp(dot, ".com");
}

const char *mz_strerror(int err) {
    switch (err) {
    case MZ_E_SHORT:   return "the file is shorter than an MZ header";
    case MZ_E_NOT_MZ:  return "not an MZ executable";
    case MZ_E_HEADER:  return "the MZ header's size is wrong";
    case MZ_E_RELOC:   return "the relocation table lies outside the file";
    case MZ_E_EMPTY:   return "the program has nothing to load";
    case MZ_E_TOO_BIG: return "the program is larger than DOS can load";
    default:           return "unknown error";
    }
}

void mz_print_info(const struct mz_image *m, const uint8_t *img) {
    if (m->com) {
        printf("dos com\nload %u bytes at PSP:0100\nentry PSP:%04x stack PSP:%04x\n", (unsigned)m->load_size,
               m->ip, m->sp);
        return;
    }
    printf("dos exe\nload %u bytes from file offset %#x\n", (unsigned)m->load_size, (unsigned)m->load_off);
    printf("entry %04x:%04x stack %04x:%04x\n", m->cs, m->ip, m->ss, m->sp);
    printf("alloc min %u max %u paragraphs\n", m->minalloc, m->maxalloc);
    printf("relocs %u\n", m->nrelocs);
    for (unsigned i = 0; i < m->nrelocs; i++) {
        uint16_t off, seg;
        mz_reloc(m, img, i, &off, &seg);
        printf("  reloc %04x:%04x\n", seg, off);
    }
}
