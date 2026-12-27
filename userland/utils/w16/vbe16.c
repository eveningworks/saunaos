// vbe16.c -- the SVGA past the VGA (dos16.h): the VESA BIOS Extensions 2.0 over 8 MB of video
// memory, the shape of DOSBox's S3 Trio and QEMU's std-vga -- packed modes at 8, 15, 16, 24 and 32
// bits to 1280x1024, VESA's planar 102h (the VGA's 6Ah), a 64 KiB bank at A000 and a linear frame
// buffer, the scan line length and display start that scroll and flip pages, an 8-bit DAC, and the
// protected-mode interface.
//
// VIDEO MEMORY IS ONE SHARED-MEMORY OBJECT MAPPED TWICE INTO THE ARENA: whole at the arena's top, the
// linear frame buffer, and 64 KiB of it at A0000, remapped by a bank switch. So the bank and the
// frame buffer are the same bytes, and a program's stores to either -- interpreted or translated --
// are plain memory; QEMU maps its bank window over video memory the same way. The frame buffer's
// linear address is its physical one too, so DPMI 0800h hands it back as it is.
//
// THE PROTECTED-MODE INTERFACE (4F0Ah) IS CODE A PROGRAM COPIES AND CALLS FROM ITS OWN SEGMENT, so it
// cannot be a BOP -- cpu16.c takes one in protected mode only from the host's own selector. It
// writes the S3's CR6Ah (the bank) and CR69h (the display start's high bits) through port 3D4h, as an
// S3's BIOS does, and the DAC's ports for the palette; real-mode 4F05h and 4F07h set the same
// registers, which vgacard16.c keeps.
#include "dos16.h"
#include "lin16.h"
#include "dossnap16.h"
#include "rt/sys.h"

#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#define WIN   (DOS16_GFX_SEG * 16u)
#define BANK  0x10000u
#define BANKS (DOS16_VRAM / BANK)
#define BDA(o) (DOS16_BDA_SEG * 16u + (o))
#define FONT16_OFF 0xA000u          // bios16.c's ROM 8x16 font, F000:A000

// The BIOS's half, at F000:E000: the mode list and the names 4F00h points at, the real-mode bank
// switch 4F01h's WinFuncPtr names, and the protected-mode interface's table, code and port list.
#define VBE_OFF     0xE000u
#define MODES_OFF   VBE_OFF
#define OEM_OFF     (VBE_OFF + 0x80u)
#define VENDOR_OFF  (VBE_OFF + 0xA0u)
#define PRODUCT_OFF (VBE_OFF + 0xB0u)
#define REV_OFF     (VBE_OFF + 0xC0u)
#define WINFN_OFF   (VBE_OFF + 0xD0u)
#define PM_OFF      (VBE_OFF + 0x100u)

static struct {
    uint8_t *lfb;      // the frame buffer in the arena: all of video memory. NULL: no VESA
    uint32_t lin;      // its linear address (a DOS run's arena starts at linear 0)
    int fd;
    int tried;
    unsigned mapped;   // the bank A0000 shows
} g_vram;

// The modes, in the order 4F00h lists them: VESA 1.2's numbers -- 24 bits at 10Fh, 112h... as the
// standard has them -- and the 32-bit ones later cards added, at 140h on (DOSBox's S3 puts 32 bits at
// the 24-bit numbers; a program reading 4F01h finds either).
static const struct vmode { uint16_t n, w, h; uint8_t bpp; } g_modes[] = {
    { 0x100, 640, 400, 8 },    { 0x101, 640, 480, 8 },    { 0x102, 800, 600, 4 },    { 0x103, 800, 600, 8 },
    { 0x105, 1024, 768, 8 },   { 0x107, 1280, 1024, 8 },  { 0x10D, 320, 200, 15 },   { 0x10E, 320, 200, 16 },
    { 0x10F, 320, 200, 24 },   { 0x110, 640, 480, 15 },   { 0x111, 640, 480, 16 },   { 0x112, 640, 480, 24 },
    { 0x113, 800, 600, 15 },   { 0x114, 800, 600, 16 },   { 0x115, 800, 600, 24 },   { 0x116, 1024, 768, 15 },
    { 0x117, 1024, 768, 16 },  { 0x118, 1024, 768, 24 },  { 0x119, 1280, 1024, 15 }, { 0x11A, 1280, 1024, 16 },
    { 0x11B, 1280, 1024, 24 }, { 0x140, 320, 200, 32 },   { 0x141, 640, 480, 32 },   { 0x142, 800, 600, 32 },
    { 0x143, 1024, 768, 32 },  { 0x144, 1280, 1024, 32 },
};
#define NMODES (sizeof g_modes / sizeof g_modes[0])
_Static_assert(MODES_OFF + 2 * NMODES + 2 <= OEM_OFF, "the mode list fits below the names");

static const struct vmode *mode_of(uint16_t n) {
    for (unsigned i = 0; i < NMODES; i++)
        if (g_modes[i].n == n) return &g_modes[i];
    return 0;
}

static unsigned bytes_pp(unsigned bpp) { return bpp == 15 ? 2u : (bpp + 7u) / 8u; }
static uint32_t pitch_of(const struct vmode *m) { return m->bpp == 4 ? m->w / 8u : m->w * bytes_pp(m->bpp); }

// --- video memory ----------------------------------------------------------------

// `len` bytes of the object from `off` at `at`, in place of whatever was there. A failure puts
// plain memory back, so the machine reads zeros there rather than faulting w16 itself.
static int map_at(uint8_t *at, uint32_t len, uint32_t off) {
    munmap(at, len);
    if (mmap(at, len, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, g_vram.fd, off) == at) return 0;
    mmap(at, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    return -1;
}

// The shared object for video memory: its descriptor (the name gone at once), or -1.
static int vram_object(void) {
    char name[32];
    snprintf(name, sizeof name, "w16vram.%d", sys_getpid());
    int fd = sys_shm_open(name, DOS16_VRAM, SHM_CREATE | SHM_EXCL);
    if (fd >= 0) sys_shm_unlink(name);                   // the descriptor keeps it: the name was only the way in
    return fd;
}

// VIDEO MEMORY IS MADE AT THE FIRST VESA CALL, not at power-on -- but on the ET4000, whose memory it is,
// as the machine is set (dos16_set_machine()): its 8 MB are the kernel's frames from the moment the
// object exists, and a text program or the prompt on the VGA never asks. A0000's bytes go into
// bank 0 first, so a VGA picture already there stays. Once per process; 1 when it is there. The
// arena's top is taken only once the object exists: a machine with no shared memory keeps it.
static int vram_ready(struct dos16 *d) {
    if (g_vram.lfb || g_vram.tried) return g_vram.lfb != 0;
    g_vram.tried = 1;
    int fd = vram_object();
    uint8_t *top = fd >= 0 ? lin16_take_top(DOS16_VRAM, DOS16_VRAM) : 0;
    const char *why = fd < 0 ? "no shared memory" : !top ? "no room in the arena" : 0;
    g_vram.fd = fd;
    if (!why && map_at(top, DOS16_VRAM, 0) < 0) why = "it would not map";
    if (!why) {
        memcpy(top, d->mem + WIN, BANK);
        if (map_at(d->mem + WIN, BANK, 0) < 0) {
            why = "its window would not map";
            mmap(top, DOS16_VRAM, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        }
    }
    if (why) {
        fprintf(stderr, "w16: no video memory for the VESA modes (%s)\n", why);
        if (fd >= 0) sys_close(fd);
        return 0;
    }
    g_vram.lfb = top;
    g_vram.lin = (uint32_t)(top - d->mem);
    g_vram.mapped = 0;
    return 1;
}

int vbe16_init(struct dos16 *d) {
    memset(&d->vbe, 0, sizeof d->vbe);
    vbe16_bank(d, 0);                                    // a machine after one that switched banks
    return 0;
}

uint32_t vbe16_lfb(void) { return g_vram.lfb ? g_vram.lin : 0; }

uint8_t *vbe16_vram(struct dos16 *d) { return vram_ready(d) ? g_vram.lfb : 0; }

void vbe16_bank(struct dos16 *d, uint8_t bank) {
    bank &= BANKS - 1;
    d->vbe.bank = bank;
    if (d->vga_away) return;
    if (!g_vram.lfb || g_vram.mapped == bank) return;
    if (map_at(d->mem + WIN, BANK, bank * BANK) < 0) {   // A000 is plain memory now: the next switch tries again
        fprintf(stderr, "w16: video memory's bank %u would not map\n", bank);
        g_vram.mapped = ~0u;
        return;
    }
    g_vram.mapped = bank;
}

void vbe16_reset(struct dos16 *d) {
    d->vbe.mode = 0;
    d->vbe.bpp = 0;
    d->vbe.w = d->vbe.h = 0;
    d->vbe.pitch = 0;
    d->vbe.lfb = 0;
    d->vbe.dac8 = 0;                                     // a mode set gives the DAC its 6 bits back
    d->vbe.start_hi = 0;
    vbe16_bank(d, 0);
}

int vbe16_packed(const struct dos16 *d) { return d->vbe.mode && d->vbe.bpp >= 8; }

// --- the BIOS's half -------------------------------------------------------------

static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) { wr16(p, (uint16_t)v); wr16(p + 2, (uint16_t)(v >> 16)); }

// The protected-mode interface as 4F0Ah hands it out: four offsets from the table's start (set the
// window, set the display start, set the palette, the ports used), then 32-bit code a program calls
// near, then the ports and an empty memory list. Assembled from:
//   win:   push eax / push edx / mov ah,dl / mov al,6Ah / mov dx,3D4h / out dx,ax / pop edx / pop eax / ret
//   start: push eax / push edx / push edx / mov dx,3D4h / mov al,0Dh / mov ah,cl / out dx,ax
//          mov al,0Ch / mov ah,ch / out dx,ax / pop eax / mov ah,al / mov al,69h / out dx,ax
//          pop edx / pop eax / ret                        (DX:CX: the start in dwords)
//   pal:   push eax ecx edx edi / jecxz .done / mov al,dl / mov dx,3C8h / out dx,al / inc edx
//   .next: mov al,[es:edi+2] / out dx,al / mov al,[es:edi+1] / out dx,al / mov al,[es:edi] / out dx,al
//          add edi,4 / loop .next / .done: pop edi edx ecx eax / ret
static const uint8_t g_pm_code[] = {
    0x50, 0x52, 0x88, 0xd4, 0xb0, 0x6a, 0x66, 0xba, 0xd4, 0x03, 0x66, 0xef, 0x5a, 0x58, 0xc3,
    0x50, 0x52, 0x52, 0x66, 0xba, 0xd4, 0x03, 0xb0, 0x0d, 0x88, 0xcc, 0x66, 0xef, 0xb0, 0x0c, 0x88, 0xec,
    0x66, 0xef, 0x58, 0x88, 0xc4, 0xb0, 0x69, 0x66, 0xef, 0x5a, 0x58, 0xc3,
    0x50, 0x51, 0x52, 0x57, 0xe3, 0x1b, 0x88, 0xd0, 0x66, 0xba, 0xc8, 0x03, 0xee, 0x42, 0x26, 0x8a, 0x47, 0x02,
    0xee, 0x26, 0x8a, 0x47, 0x01, 0xee, 0x26, 0x8a, 0x07, 0xee, 0x83, 0xc7, 0x04, 0xe2, 0xed, 0x5f, 0x5a, 0x59,
    0x58, 0xc3,
};
enum { PM_WIN = 8, PM_START = PM_WIN + 0x0F, PM_PAL = PM_WIN + 0x2C, PM_PORTS = PM_WIN + sizeof g_pm_code,
       PM_LEN = PM_PORTS + 5 * 2 + 2 };

void vbe16_bios(struct dos16 *d) {
    uint8_t *b = d->mem + DOS16_BIOS_SEG * 16u;
    for (unsigned i = 0; i < NMODES; i++) wr16(b + MODES_OFF + 2 * i, g_modes[i].n);
    wr16(b + MODES_OFF + 2 * NMODES, 0xFFFF);
    memcpy(b + OEM_OFF, "SaunaOS SVGA", 13);
    memcpy(b + VENDOR_OFF, "SaunaOS", 8);
    memcpy(b + PRODUCT_OFF, "w16 SVGA", 9);
    memcpy(b + REV_OFF, "1.0", 4);
    // WinFuncPtr: BH 0 sets window BL to DX, 1 reads it, as INT 10h 4F05h -- AX kept.
    static const uint8_t winfn[] = { 0x50, 0xB8, 0x05, 0x4F, 0xCD, 0x10, 0x58, 0xCB };   // push ax; ...; pop ax; retf
    memcpy(b + WINFN_OFF, winfn, sizeof winfn);
    uint8_t *pm = b + PM_OFF;
    wr16(pm, PM_WIN);
    wr16(pm + 2, PM_START);
    wr16(pm + 4, PM_PAL);
    wr16(pm + 6, PM_PORTS);
    memcpy(pm + PM_WIN, g_pm_code, sizeof g_pm_code);
    static const uint16_t ports[] = { 0x3D4, 0x3D5, 0x3C8, 0x3C9, 0xFFFF, 0xFFFF };
    for (unsigned i = 0; i < 6; i++) wr16(pm + PM_PORTS + 2 * i, ports[i]);
}

// --- INT 10h AH=4Fh --------------------------------------------------------------

#define AX (d->cpu.r[R_AX].w)
#define BX (d->cpu.r[R_BX].w)
#define CX (d->cpu.r[R_CX].w)
#define DX (d->cpu.r[R_DX].w)
#define BL ((uint8_t)BX)
#define BH ((uint8_t)(BX >> 8))

static int ok(struct dos16 *d) { AX = 0x004F; return 0; }
static int failed(struct dos16 *d) { AX = 0x014F; return 0; }
static int wrong_mode(struct dos16 *d) { AX = 0x034F; return 0; }   // not in the mode on screen

static uint8_t *es_di(struct dos16 *d, unsigned len) {
    return cpu16_ptr(&d->cpu, d->cpu.sreg[S_ES], d->cpu.r[R_DI].w, len, 1);
}

static int info(struct dos16 *d) {                      // 00h: the controller
    uint8_t *p = es_di(d, 4);
    int v2 = p && !memcmp(p, "VBE2", 4);
    if (!(p = es_di(d, v2 ? 512 : 256))) return failed(d);
    memset(p, 0, v2 ? 512 : 256);
    memcpy(p, "VESA", 4);
    wr16(p + 0x04, 0x0200);
    wr16(p + 0x06, OEM_OFF);
    wr16(p + 0x08, DOS16_BIOS_SEG);
    wr32(p + 0x0A, 1);                                  // the DAC switches to 8 bits
    wr16(p + 0x0E, MODES_OFF);
    wr16(p + 0x10, DOS16_BIOS_SEG);
    wr16(p + 0x12, (uint16_t)(DOS16_VRAM / BANK));
    if (v2) {
        wr16(p + 0x14, 0x0100);
        static const uint16_t at[] = { VENDOR_OFF, PRODUCT_OFF, REV_OFF };
        for (int i = 0; i < 3; i++) {
            wr16(p + 0x16 + 4 * i, at[i]);
            wr16(p + 0x18 + 4 * i, DOS16_BIOS_SEG);
        }
    }
    return ok(d);
}

static int mode_info(struct dos16 *d) {                 // 01h: a mode, CX
    const struct vmode *m = mode_of(CX & 0x1FF);
    uint8_t *p = m ? es_di(d, 256) : 0;
    if (!p) return failed(d);
    memset(p, 0, 256);
    int packed = m->bpp >= 8, direct = m->bpp > 8;
    uint32_t pitch = pitch_of(m), frame = pitch * m->h, pages = packed ? DOS16_VRAM / frame : 1;
    // Supported, the optional fields, the BIOS's TTY (not in direct colour), colour, graphics, and
    // a linear frame buffer for the packed modes.
    wr16(p + 0x00, (uint16_t)(0x1B | (direct ? 0 : 0x04) | (packed ? 0x80 : 0)));
    p[0x02] = 0x07;                                     // window A: there, readable, writable
    wr16(p + 0x04, 64);                                 // granularity and size, KiB
    wr16(p + 0x06, 64);
    wr16(p + 0x08, DOS16_GFX_SEG);
    wr16(p + 0x0C, WINFN_OFF);
    wr16(p + 0x0E, DOS16_BIOS_SEG);
    wr16(p + 0x10, (uint16_t)pitch);
    wr16(p + 0x12, m->w);
    wr16(p + 0x14, m->h);
    p[0x16] = 8;
    p[0x17] = 16;
    p[0x18] = packed ? 1 : 4;
    p[0x19] = m->bpp;
    p[0x1A] = 1;
    p[0x1B] = !packed ? 3 : direct ? 6 : 4;             // planar, direct colour, packed pixel
    p[0x1D] = (uint8_t)(pages - 1 > 255 ? 255 : pages - 1);
    p[0x1E] = 1;
    if (direct) {                                       // red, green, blue, reserved: size and position
        static const uint8_t f15[8] = { 5, 10, 5, 5, 5, 0, 1, 15 }, f16[8] = { 5, 11, 6, 5, 5, 0, 0, 0 },
                             f24[8] = { 8, 16, 8, 8, 8, 0, 0, 0 }, f32[8] = { 8, 16, 8, 8, 8, 0, 8, 24 };
        memcpy(p + 0x1F, m->bpp == 15 ? f15 : m->bpp == 16 ? f16 : m->bpp == 24 ? f24 : f32, 8);
    }
    if (packed) wr32(p + 0x28, vbe16_lfb());
    return ok(d);
}

static void bda_text(struct dos16 *d, unsigned w, unsigned h) {   // the BIOS's TTY in an SVGA mode: 8x16 cells
    d->mem[BDA(0x4A)] = (uint8_t)(w / 8);
    d->mem[BDA(0x4B)] = 0;
    d->mem[BDA(0x84)] = (uint8_t)(h / 16 - 1);
    d->mem[BDA(0x85)] = 16;
    d->mem[BDA(0x86)] = 0;
    wr16(d->mem + 0x43 * 4, FONT16_OFF);
    wr16(d->mem + 0x43 * 4 + 2, DOS16_BIOS_SEG);
}

// The CRTC's display end and maximum scan line for a packed mode's height, as the S3's BIOS sets them:
// a mode of 200 lines shows each twice, the rest once.
static void crtc_height(struct dos16 *d, unsigned h) {
    uint8_t *r = d->vga.crtc;
    unsigned end = (h <= 240 ? h * 2 : h) - 1;
    r[0x12] = (uint8_t)end;
    r[0x07] = (uint8_t)((r[0x07] & ~0x42) | (end >> 7 & 0x02) | (end >> 3 & 0x40));
    r[0x09] = (uint8_t)((r[0x09] & ~0x9F) | (h <= 240));
}

// THE ROWS SHOWN ARE THE CRTC'S, NOT THE MODE'S: Screamer 2's low-resolution build sets 640x480 and then
// the double scan and 401 lines, for 200 rows on the whole screen.
static unsigned rows_shown(const struct dos16 *d) {
    const uint8_t *r = d->vga.crtc;
    unsigned end = r[0x12] | (r[0x07] & 0x02) << 7 | (r[0x07] & 0x40) << 3;
    unsigned rows = (end + 1) / (((r[0x09] & 0x1F) + 1u) * (r[0x09] & 0x80 ? 2u : 1u));
    return rows ? rows : 1;
}

static int set_mode(struct dos16 *d) {                  // 02h: BX's mode; bit 14 linear, bit 15 keep memory
    uint16_t n = BX & 0x1FF;
    int clear = !(BX & 0x8000), linear = (BX & 0x4000) != 0;
    if (n < 0x100) {
        if (vga16_set_mode(d, (uint8_t)n, clear) < 0) return failed(d);
        dos16_used(d, DOS16_USE_MODE, n);
        bios16_cursor_set(d, 0, 0);
        return ok(d);
    }
    const struct vmode *m = mode_of(n);
    if (!m || (linear && m->bpp < 8) || !g_vram.lfb || d->vga_away) return failed(d);
    // 102h is the VGA's own planar 6Ah. A packed mode starts from 13h's registers -- 256 colours,
    // chained, its DAC -- and its pixels are video memory from the display start.
    if (vga16_set_mode(d, m->bpp < 8 ? 0x6A : 0x13, clear) < 0) return failed(d);
    d->vbe.mode = m->n;
    d->vbe.w = m->w;
    d->vbe.h = m->h;
    d->vbe.bpp = m->bpp;
    d->vbe.lfb = (uint8_t)linear;
    d->vbe.pitch = pitch_of(m);
    if (m->bpp >= 8) {
        if (clear) memset(g_vram.lfb, 0, DOS16_VRAM);
        bda_text(d, m->w, m->h);
        crtc_height(d, m->h);
    }
    dos16_used(d, DOS16_USE_MODE, m->n);
    mouse16_mode(d);
    bios16_cursor_set(d, 0, 0);
    return ok(d);
}

static int cur_mode(struct dos16 *d) {                  // 03h
    BX = d->vbe.mode ? (uint16_t)(d->vbe.mode | (d->vbe.lfb ? 0x4000 : 0)) : d->mem[BDA(0x49)];
    return ok(d);
}

static int window(struct dos16 *d) {                    // 05h: BH 0 set window BL to DX, 1 read it
    if (BL != 0) return failed(d);                      // window A alone
    if (BH == 1) { DX = d->vbe.bank; return ok(d); }
    if (BH != 0 || DX >= BANKS) return failed(d);
    vbe16_bank(d, (uint8_t)DX);
    return ok(d);
}

// The display start in dwords, as CR69h, 0Ch and 0Dh hold it.
static uint32_t start_of(const struct dos16 *d) {
    return (uint32_t)d->vbe.start_hi << 16 | (uint32_t)d->vga.crtc[0x0C] << 8 | d->vga.crtc[0x0D];
}

static void scan_answer(struct dos16 *d) {
    unsigned bpp = bytes_pp(d->vbe.bpp);
    uint32_t lines = DOS16_VRAM / d->vbe.pitch;
    BX = (uint16_t)d->vbe.pitch;
    CX = (uint16_t)(d->vbe.pitch / bpp);
    DX = (uint16_t)(lines > 0xFFFF ? 0xFFFF : lines);
}

static int scan_line(struct dos16 *d) {                 // 06h: BL 0 set in pixels, 1 read, 2 set in bytes, 3 the most
    if (!vbe16_packed(d)) return wrong_mode(d);
    unsigned bpp = bytes_pp(d->vbe.bpp);
    uint32_t want;
    switch (BL) {
    case 0: want = (uint32_t)CX * bpp; break;
    case 2: want = CX; break;
    case 1: scan_answer(d); return ok(d);
    case 3: {
        uint32_t most = DOS16_VRAM / d->vbe.h;
        most = most > 0xFFFF ? 0xFFFF & ~7u : most & ~7u;
        BX = (uint16_t)most;
        CX = (uint16_t)(most / bpp);
        return ok(d);
    }
    default: return failed(d);
    }
    // In whole pixels and 8-byte units (the CRTC's offset counts those), never short of the mode's width.
    want = (want + 7) & ~7u;
    while (want % bpp) want += 8;
    if (want < d->vbe.w * bpp || want > 0xFFFF || (uint64_t)want * d->vbe.h > DOS16_VRAM) return failed(d);
    d->vbe.pitch = want;
    scan_answer(d);
    return ok(d);
}

static int display_start(struct dos16 *d) {             // 07h: BL 0/80h set (CX pixel, DX line), 1 read
    if (!vbe16_packed(d)) return wrong_mode(d);
    unsigned bpp = bytes_pp(d->vbe.bpp);
    if (BL == 0x01) {
        uint32_t at = start_of(d) * 4;
        BX = 0;
        CX = (uint16_t)(at % d->vbe.pitch / bpp);
        DX = (uint16_t)(at / d->vbe.pitch);
        return ok(d);
    }
    if (BL != 0x00 && BL != 0x80) return failed(d);     // 80h waits for the retrace: the picture is read whole anyway
    uint64_t at = (uint64_t)DX * d->vbe.pitch + (uint64_t)CX * bpp;
    if (at + (uint64_t)d->vbe.pitch * d->vbe.h > DOS16_VRAM) return failed(d);
    uint32_t dw = (uint32_t)(at / 4);
    vga16_set_start(d, (uint16_t)dw);
    d->vbe.start_hi = (uint8_t)(dw >> 16 & 0x1F);
    return ok(d);
}

static int dac_width(struct dos16 *d) {                 // 08h: BL 0 set BH's bits (6 or 8), 1 read
    if (BL == 0) d->vbe.dac8 = BH >= 8;
    else if (BL != 1) return failed(d);
    BX = (uint16_t)((d->vbe.dac8 ? 8 : 6) << 8 | BL);
    return ok(d);
}

static int palette(struct dos16 *d) {                   // 09h: BL 0/80h set, 1 read; CX entries from DX at ES:DI
    if (BL != 0 && BL != 0x80 && BL != 1) return failed(d);
    if ((uint32_t)DX + CX > 256) return failed(d);
    uint8_t *p = es_di(d, CX * 4u);
    if (!p && CX) return failed(d);
    uint8_t mask = d->vbe.dac8 ? 0xFF : 0x3F;
    for (unsigned i = 0; i < CX; i++) {
        uint8_t *rgb = d->vga.dac[DX + i];
        if (BL == 1) { p[4 * i] = rgb[2]; p[4 * i + 1] = rgb[1]; p[4 * i + 2] = rgb[0]; p[4 * i + 3] = 0; }
        else { rgb[0] = p[4 * i + 2] & mask; rgb[1] = p[4 * i + 1] & mask; rgb[2] = p[4 * i] & mask; }
    }
    return ok(d);
}

static int pm_interface(struct dos16 *d) {              // 0Ah: ES:DI the table, CX its length
    if (BL != 0) return failed(d);
    d->cpu.sreg[S_ES] = DOS16_BIOS_SEG;
    d->cpu.r[R_DI].w = PM_OFF;
    CX = PM_LEN;
    return ok(d);
}

int vbe16_int10(struct dos16 *d) {
    if (!vram_ready(d)) return 0;                       // no VESA: AL stays as it was, as a VGA BIOS leaves it
    switch ((uint8_t)AX) {
    case 0x00: return info(d);
    case 0x01: return mode_info(d);
    case 0x02: return set_mode(d);
    case 0x03: return cur_mode(d);
    case 0x05: return window(d);
    case 0x06: return scan_line(d);
    case 0x07: return display_start(d);
    case 0x08: return dac_width(d);
    case 0x09: return palette(d);
    case 0x0A: return pm_interface(d);
    default: return failed(d);                          // 04h's state save among them
    }
}

#undef AX
#undef BX
#undef CX
#undef DX
#undef BL
#undef BH

// --- the picture -----------------------------------------------------------------

static inline const uint8_t *vram_at(uint32_t at) { return g_vram.lfb + (at & (DOS16_VRAM - 1)); }

static inline uint32_t to_rgb(uint32_t px, unsigned bpp) {
    switch (bpp) {
    case 15: {
        uint32_t r = px >> 10 & 31, g = px >> 5 & 31, b = px & 31;
        return (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
    }
    case 16: {
        uint32_t r = px >> 11 & 31, g = px >> 5 & 63, b = px & 31;
        return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
    }
    default: return px & 0xFFFFFF;
    }
}

uint32_t vbe16_raw_get(const struct dos16 *d, unsigned x, unsigned y) {
    const struct vbe16 *v = &d->vbe;
    if (!vbe16_packed(d) || x >= v->w || y >= rows_shown(d)) return 0;
    unsigned bpp = bytes_pp(v->bpp);
    uint32_t at = start_of(d) * 4 + y * v->pitch + x * bpp, px = 0;
    for (unsigned i = 0; i < bpp; i++) px |= (uint32_t)*vram_at(at + i) << (8 * i);
    return px;
}

void vbe16_snapshot(const struct dos16 *d, struct dos16_screen *s) {
    const struct vbe16 *v = &d->vbe;
    unsigned w = v->w, h = rows_shown(d), bpp = bytes_pp(v->bpp);
    if ((uint64_t)w * h > DOS16_GFX_MAX) h = DOS16_GFX_MAX / w;
    s->w = (uint16_t)w;
    s->h = (uint16_t)h;
    memcpy(s->card, "VESA", 5);
    s->colours = v->bpp == 8 ? 256 : v->bpp == 15 ? 32768 : v->bpp == 16 ? 65536 : 1u << 24;
    s->gfx = v->bpp == 8 ? 1 : 2;
    uint32_t start = start_of(d) * 4;
    for (unsigned y = 0; y < h; y++) {
        uint32_t at = start + y * v->pitch;
        // A line that wraps past video memory's end (a start near it) goes byte by byte, as the CRTC's counter wraps.
        int whole = (at & (DOS16_VRAM - 1)) + w * bpp <= DOS16_VRAM;
        const uint8_t *row = vram_at(at);
        if (bpp == 1) {
            uint8_t *o = s->idx + y * w;
            if (whole) memcpy(o, row, w);
            else for (unsigned x = 0; x < w; x++) o[x] = *vram_at(at + x);
            continue;
        }
        uint32_t *o = s->rgb + y * w;
        for (unsigned x = 0; x < w; x++) {
            const uint8_t *p = whole ? row + x * bpp : 0;
            uint32_t px = 0;
            for (unsigned i = 0; i < bpp; i++) px |= (uint32_t)(p ? p[i] : *vram_at(at + x * bpp + i)) << (8 * i);
            o[x] = to_rgb(px, v->bpp);
        }
    }
}

// The BIOS's pixels (INT 10h 0Ch/0Dh, its TTY) in a 256-colour VESA mode; the direct-colour modes have none.
void vbe16_pixel_put(struct dos16 *d, unsigned x, unsigned y, uint8_t colour) {
    const struct vbe16 *v = &d->vbe;
    if (v->bpp != 8 || x >= v->w || y >= v->h) return;
    g_vram.lfb[(start_of(d) * 4 + y * v->pitch + x) & (DOS16_VRAM - 1)] = colour;
}

uint8_t vbe16_pixel_get(const struct dos16 *d, unsigned x, unsigned y) {
    const struct vbe16 *v = &d->vbe;
    if (v->bpp != 8 || x >= v->w || y >= v->h) return 0;
    return *vram_at(start_of(d) * 4 + y * v->pitch + x);
}

// --- snapshots (dossnap16.h) ------------------------------------------------------------------
// VIDEO MEMORY IS ITS OWN SECTION: it is the arena's top extent, mapped from a shared object, and in a
// process that has none yet it is made at the same place -- the restored extent list already holds it.

uint32_t vbe16_snap_skip(uint32_t *len) {
    *len = DOS16_VRAM;
    return g_vram.lfb ? g_vram.lin : 0;
}

void vbe16_snap_save(struct dos16 *d, struct snap16_w *w) {
    (void)d;
    snap16_tag(w, "VRAM");
    snap16_u32(w, g_vram.lfb ? g_vram.lin : 0);
    if (!g_vram.lfb) return;
    static const uint8_t zero[4096];
    for (uint32_t at = 0; at < DOS16_VRAM; at += sizeof zero) {
        uint8_t z = (uint8_t)!memcmp(g_vram.lfb + at, zero, sizeof zero);
        snap16_put(w, &z, 1);
        if (!z) snap16_put(w, g_vram.lfb + at, sizeof zero);
    }
}

int vbe16_snap_load(struct dos16 *d, struct snap16_r *r) {
    if (snap16_rtag(r, "VRAM") < 0) return -1;
    uint32_t lin = snap16_ru32(r);
    if (r->err) return -1;
    if (!lin) {
        // None then, but this process made it since: its place is taken again, its window back on bank 0.
        if (g_vram.lfb && lin16_take_at(g_vram.lin, DOS16_VRAM) < 0) {
            snap16_bad(r, "video memory is where the snapshot keeps other memory");
            return -1;
        }
    } else {
        if (lin >= d->cpu.lin_size || d->cpu.lin_size - lin < DOS16_VRAM || (g_vram.lfb && lin != g_vram.lin)) {
            snap16_bad(r, "the snapshot's video memory is not where this machine's is");
            return -1;
        }
        if (!g_vram.lfb) {                                // the restored list already holds its extent
            int fd = vram_object();
            g_vram.fd = fd;                               // map_at() maps from it
            if (fd < 0 || map_at(d->mem + lin, DOS16_VRAM, 0) < 0) {
                if (fd >= 0) sys_close(fd);
                snap16_bad(r, fd < 0 ? "no video memory (no shared memory)" : "no video memory (it would not map)");
                return -1;
            }
            g_vram.lfb = d->mem + lin;
            g_vram.lin = lin;
            g_vram.tried = 1;
        }
        for (uint32_t at = 0; at < DOS16_VRAM && !r->err; at += 4096) {
            uint8_t z = 0;
            snap16_get(r, &z, 1);
            if (z) memset(g_vram.lfb + at, 0, 4096);
            else snap16_get(r, g_vram.lfb + at, 4096);
        }
    }
    if (g_vram.lfb) {
        g_vram.mapped = ~0u;                              // whatever A000 showed, the snapshot's bank now
        vbe16_bank(d, d->vbe.bank);
    }
    // A snapshot from before a mode set its height in the CRTC holds 13h's registers, which show 200 rows.
    if (vbe16_packed(d) && d->vga.crtc[0x09] == 0x41 && d->vga.crtc[0x12] == 0x8F) crtc_height(d, d->vbe.h);
    return r->err ? -1 : 0;
}
