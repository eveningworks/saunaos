// bios16.c -- the PC BIOS a DOS program finds (dos16.h): the vector table,
// the BIOS data area, and the services DOS's console and a program use --
// INT 10h's text and graphics over the card in vgacard16.c.
//
// Every vector starts out pointing at its own stub in the BIOS segment,
// `C4 C4 01 nn CF` -- BOP INT nn, then IRET -- so a program can read a vector,
// replace it, and chain to the old one, and the chain still ends in C here
// (NTVDM's shape). The timer's INT 8 and the keyboard's INT 9 are longer guest
// code around their BOPs, so the INT 1Ch and INT 1Bh they issue are the
// program's to hook -- and a V86 monitor's to see trap, as DOS's INT 23h and
// INT 24h are (dos16.h's DOS16_CTRLC_STUB). A service returns its flags into the FLAGS word the INT
// pushed (bios16_ret_flag()), since the stub's IRET restores those.
#include "dos16.h"
#include "dpmi16.h"   // g_w16_trace
#include "dosfs16.h"  // drive A:, a floppy image
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STUB_OFF 0x0100u            // F000:0100 + n*5: vector n's stub
#define CPM_OFF  0x0080u            // F000:0080: the CP/M entry
#define INT08_OFF 0x0700u           // F000:0700: the timer's handler, in guest code (bios16_init())
#define FONT_OFF 0xA000u            // F000:A000: the ROM's 8x16 font, then its 8x14 and 8x8 (vgacard16.c's too)
#define FONT14_OFF 0xB000u
#define FONT8_OFF 0xC000u
#define FUNC_OFF 0xD000u            // F000:D000: INT 10h 1Bh's functionality table
#define ALT_OFF  0xD020u            // F000:D020: 1130h's 9-dot alternate tables, empty -- one 00h
#define DPT_OFF  0xD030u            // F000:D030: INT 1Eh's diskette parameter table, a 1.44 MB drive's
#define CGA_FONT_OFF 0xFA6Eu        // F000:FA6E: the 8x8 font's first 128 characters, at the IBM ROM's address
#define INT10_OFF 0x9000u           // F000:9000: INT 10h's handler, its BOP then the register writes it left
#define CONFIG_OFF 0xE6F5u          // F000:E6F5: INT 15h C0h's configuration table, at the IBM ROM's address
#define INT10_N   0x9064u           // ...their count (0 for every call but a mode set)
#define INT10_TBL 0x9066u           // ...and 3-byte (port, value) entries up to
#define INT10_FONT 0x9FA0u          // the font's (font_regs()), before the 8x16 font itself: never rewritten,
                                    // for another virtual machine may be half-way through them
#define INT10_CAP ((INT10_FONT - INT10_TBL) / 3)
#define BDA(o)   (DOS16_BDA_SEG * 16u + (o))

// Guest memory as the program sees it (dos16_lin()); where it cannot be reached -- a page the call's
// #PF is about to bring in, past the arena -- a scratch buffer, whose bytes the call run again replaces.
static uint8_t *lin(struct dos16 *d, uint32_t a, uint32_t len) {
    static uint8_t scratch[0x10000];
    uint8_t *p = dos16_lin(d, a, len);
    return p ? p : scratch;
}
static uint16_t rd16(struct dos16 *d, uint32_t a) { return dos16_rd16(d, a); }
static void wr16(struct dos16 *d, uint32_t a, uint16_t v) {
    dos16_wr16(d, a, v);
}

// The mouse's stubs calling INT 33h's handler, 9 bytes of pushes into the stub at `stub`: push cs; push the
// return; room for the handler's address, which BOP n fills in; test bp,bp; jz +1; retf (to the handler);
// add sp,8.
#define CALL33(n, stub) \
    0x0E, 0x68, ((stub) + 27) & 0xFF, ((stub) + 27) >> 8, 0x50, 0x50, 0xC4, 0xC4, DOS16_BOP_MOUSE, n, \
    0x85, 0xED, 0x74, 0x01, 0xCB, 0x83, 0xC4, 0x08

// The font's registers for the guest half, 5 writes a list: plane 2 alone, unchained, at A000; then text's own
// back, in colour and in mode 7.
static void font_regs(uint8_t *p) {
    static const uint8_t v[3][5] = { { 0x04, 0x06, 0x02, 0x00, 0x04 }, { 0x03, 0x02, 0x00, 0x10, 0x0E },
                                     { 0x03, 0x02, 0x00, 0x10, 0x0A } };
    static const struct { uint16_t port; uint8_t reg; } at[5] = { { 0x3C4, 2 }, { 0x3C4, 4 }, { 0x3CE, 4 }, { 0x3CE, 5 }, { 0x3CE, 6 } };
    for (unsigned i = 0; i < 15; i++, p += 6) {
        uint16_t port = at[i % 5].port;
        const uint8_t e[6] = { (uint8_t)port, (uint8_t)(port >> 8), at[i % 5].reg,
                               (uint8_t)(port + 1), (uint8_t)(port >> 8), v[i / 5][i % 5] };
        memcpy(p, e, sizeof e);
    }
}

void bios16_init(struct dos16 *d) {
    uint8_t *bios = d->mem + DOS16_BIOS_SEG * 16u;    // the ROM, at init: the arena itself
    for (unsigned n = 0; n < 256; n++) {
        uint8_t *s = bios + STUB_OFF + n * 5;
        s[0] = 0xC4; s[1] = 0xC4; s[2] = DOS16_BOP_INT; s[3] = (uint8_t)n; s[4] = 0xCF;
        // The user vectors 60h-67h and F1h-FFh stay 0000:0000, as DOS leaves them: a program finds a
        // free vector as a pair of equal ones (DOS/4GW searches down from BDh), and INT 67h's EMS
        // driver is told absent by its null vector -- ems16_install() points it at its stub when on.
        if ((n >= 0x60 && n <= 0x67) || n >= 0xF1) continue;
        wr16(d, n * 4, (uint16_t)(STUB_OFF + n * 5));
        wr16(d, n * 4 + 2, DOS16_BIOS_SEG);
    }
    // The timer's handler calls INT 1Ch between counting the tick and the EOI, as the IBM BIOS
    // does, so it is guest code around a BOP: a program's 1Ch hook runs with IRQ 0 still in service.
    static const uint8_t int08[] = { 0xC4, 0xC4, DOS16_BOP_INT, 0x08,   // BOP: the tick into 40:6C
                                     0xCD, 0x1C,                        // INT 1Ch
                                     0x50, 0xB0, 0x20, 0xE6, 0x20, 0x58,    // push ax; mov al,20h; out 20h,al; pop ax
                                     0xCF };
    memcpy(bios + INT08_OFF, int08, sizeof int08);
    wr16(d, 0x08 * 4, INT08_OFF);
    // The keyboard's: Ctrl+Break's INT 1Bh issued by the handler's code, as the IBM BIOS's INT 09h does it,
    // when its BOP leaves CF set (the handler's own flags: the interrupted code's are on the stack).
    static const uint8_t int09[] = { 0x50, 0xE4, 0x60,                  // push ax; in al,60h
                                     0xC4, 0xC4, DOS16_BOP_INT, 0x09,   // BOP: the scan code in AL
                                     0xB0, 0x20, 0xE6, 0x20, 0x58,      // mov al,20h; out 20h,al; pop ax
                                     0x73, 0x02,                        // jnc +2
                                     0xCD, 0x1B,                        // INT 1Bh
                                     0xCF };
    _Static_assert(INT08_OFF + 13 <= DOS16_INT09_STUB && DOS16_INT09_STUB + sizeof int09 <= DOS16_MOUSE_STUB,
                   "INT 09h's handler lies between the timer's and the mouse's");
    memcpy(bios + DOS16_INT09_STUB, int09, sizeof int09);
    wr16(d, 0x09 * 4, DOS16_INT09_STUB);
    // INT 10h's: after its BOP, what a mode set does to the card, by the guest's own instructions as a VGA BIOS
    // does it -- the register writes (vga16_mode_writes()), video memory cleared, the font into plane 2 through
    // A000 -- so a V86 monitor sees each. WIN386's display driver keeps a font it saw loaded, and lends a
    // windowed DOS box fewer pages than a mode has, taking one back to lend the next: a host call that needs
    // them all at once never ends.
#define VIDEO(n) 0xC4, 0xC4, DOS16_BOP_VIDEO, n
    static const uint8_t int10[] = {
        0xC4, 0xC4, DOS16_BOP_INT, 0x10,                         // BOP: the service
        0x2E, 0x83, 0x3E, INT10_N & 0xFF, INT10_N >> 8, 0x00,    // cmp word [cs:N], 0
        0x74, 0x44,                                              // je done
        0x50, 0x53, 0x51, 0x52, 0x56, 0x57, 0x55, 0x1E, 0x06,    // push ax bx cx dx si di bp ds es
        0x0E, 0x1F, 0xFC,                                        // push cs; pop ds; cld
        0xBE, INT10_TBL & 0xFF, INT10_TBL >> 8,                  // mov si, TBL
        0x8B, 0x0E, INT10_N & 0xFF, INT10_N >> 8,                // mov cx, [N]
        0xE8, 0x2F, 0x00,                                        // call outs
        VIDEO(0), 0xF3, 0xAB,                                    // BOP: ES:DI, AX, CX; rep stosw
        VIDEO(1), 0xE3, 0x19,                                    // BOP: SI, CX; jcxz pop (no font to load)
        0xE8, 0x20, 0x00,                                        // call outs: plane 2 at A000
        VIDEO(2),                                                // BOP: DS:SI, ES:DI, DX and BX of a glyph's 32 bytes, BP glyphs
        0x89, 0xD1, 0xF3, 0xA4,                                  // next: mov cx, dx; rep movsb
        0x89, 0xD9, 0xF3, 0xAA,                                  // mov cx, bx; rep stosb
        0x4D, 0x75, 0xF5,                                        // dec bp; jnz next
        VIDEO(3), 0xE8, 0x0A, 0x00,                              // BOP: SI, CX; call outs: the mode's own again
        0x07, 0x1F, 0x5D, 0x5F, 0x5E, 0x5A, 0x59, 0x5B, 0x58,    // pop es ds bp di si dx cx bx ax
        0xCF,                                                    // done: iret
        0xAD, 0x92, 0xAC,                                        // outs: lodsw; xchg dx, ax; lodsb
        0xF6, 0xC6, 0x80, 0x75, 0x03,                            // test dh, 80h; jnz rd
        0xEE, 0xEB, 0x04,                                        // out dx, al; jmp cont
        0x80, 0xE6, 0x7F, 0xEC,                                  // rd: and dh, 7Fh; in al, dx
        0xE2, 0xEF, 0xC3,                                        // cont: loop outs; ret
    };
#undef VIDEO
    _Static_assert(sizeof int10 == 0x63 && INT10_OFF + sizeof int10 <= INT10_N, "INT 10h's handler fits before its count");
    _Static_assert(INT10_FONT + 90 <= FONT_OFF, "the font's register lists fit before it");
    memcpy(bios + INT10_OFF, int10, sizeof int10);
    font_regs(bios + INT10_FONT);
    wr16(d, 0x10 * 4, INT10_OFF);
    // The mouse's IRQ 12, guest code too: a program's handler is a far call from it -- a RETF through its
    // address on the stack (dos16.h) -- INT 33h's with the registers the BOP set (BP nonzero: call it), then
    // the PS/2 BIOS's with its four words pushed once the BOP has the packet's third byte. THE 8042 IS READ
    // WITH THE GUEST'S OWN IN: under Windows' enhanced mode VKD traps ports 64h and 60h and hands the VM the
    // mouse's byte its VxD took.
    static const uint8_t int74[] = {
        0x1E, 0x06, 0x50, 0x53, 0x51, 0x52, 0x56, 0x57, 0x55,    // push ds es ax bx cx dx si di bp
        CALL33(0x00, DOS16_MOUSE_STUB),                           // INT 33h's handler?
        0xE4, 0x64, 0x24, 0x21, 0x3C, 0x21, 0x75, 0x18,           // in al,64h; and al,21h; cmp al,21h; jne eoi
        0xE4, 0x60,                                               // in al,60h: the mouse's byte
        0xC4, 0xC4, DOS16_BOP_MOUSE, 0x01,                        // BOP: a packet for the PS/2 BIOS's?
        0x85, 0xED, 0x74, 0x0E,                                   // test bp,bp; jz +14
        0x50, 0x53, 0x51, 0x52,                                   // push ax bx cx dx: status, x, y, 0
        0x0E, 0x68, (DOS16_MOUSE_STUB + 56) & 0xFF, (DOS16_MOUSE_STUB + 56) >> 8,   // push cs; push the RETF's return
        0x56, 0x57, 0xCB,                                         // push si; push di; retf: the handler
        0x83, 0xC4, 0x08,                                         // add sp,8
        0xB0, 0x20, 0xE6, 0xA0, 0xE6, 0x20,                       // eoi: mov al,20h; out A0h,al; out 20h,al
        0x5D, 0x5F, 0x5E, 0x5A, 0x59, 0x5B, 0x58, 0x07, 0x1F,    // pop bp di si dx cx bx ax es ds
        0xCF };
    _Static_assert(DOS16_MOUSE_STUB + sizeof int74 <= DOS16_CTRLC_STUB - 2, "INT 23h's stub lies past IRQ 12's");
    memcpy(bios + DOS16_MOUSE_STUB, int74, sizeof int74);
    wr16(d, 0x74 * 4, DOS16_MOUSE_STUB);
    // WIN386's callout with a windowed DOS box's mouse (mouse16.c's win_callout()), its registers kept.
    static const uint8_t callout[] = {
        0x1E, 0x06, 0x50, 0x53, 0x51, 0x52, 0x56, 0x57, 0x55,    // push ds es ax bx cx dx si di bp
        CALL33(0x02, DOS16_MOUSE_CALLOUT),
        0x5D, 0x5F, 0x5E, 0x5A, 0x59, 0x5B, 0x58, 0x07, 0x1F,    // pop bp di si dx cx bx ax es ds
        0xCB };
    _Static_assert(DOS16_MOUSE_CALLOUT + sizeof callout <= DOS16_MOUSE_SIS, "the callout fits before the startup structure");
    memcpy(bios + DOS16_MOUSE_CALLOUT, callout, sizeof callout);
    // INT 23h and INT 24h as DOS issues them, each returning to the BOP that judges the reply.
    static const uint8_t conc[] = { 0xCD, 0x23, 0xC4, 0xC4, DOS16_BOP_CTRLC }, crit[] = { 0xCD, 0x24, 0xC4, 0xC4, DOS16_BOP_CRIT };
    _Static_assert(DOS16_CTRLC_STUB + 3 <= DOS16_CRIT_STUB - 2, "INT 24h's stub lies past INT 23h's");
    memcpy(bios + DOS16_CTRLC_STUB - 2, conc, sizeof conc);
    memcpy(bios + DOS16_CRIT_STUB - 2, crit, sizeof crit);
    memcpy(bios + FONT_OFF, vga16_font, sizeof vga16_font);
    memcpy(bios + FONT14_OFF, vga16_font14, sizeof vga16_font14);
    memcpy(bios + FONT8_OFF, vga16_font8, sizeof vga16_font8);
    // ...and its first half where the PC's ROM kept it, read there by programs that never ask INT 10h.
    memcpy(bios + CGA_FONT_OFF, vga16_font8, 128 * 8);
    // What the card can do (1Bh): modes 0-6 and 0Dh, 0Eh, 10h-13h (7 and 0Fh, the monochrome ones,
    // are not here), 200/350/400 scan lines, 8 font blocks, the palette and DAC, and the rest.
    static const uint8_t func[16] = { 0x7F, 0x60, 0x0F, 0x00, 0x00, 0x00, 0x00, 0x07, 0x02, 0x08, 0xFF, 0x0E };
    memcpy(bios + FUNC_OFF, func, sizeof func);
    // The diskette parameter table INT 1Eh points at (and 13h 08h answers): the IBM AT's for a 1.44 MB
    // drive -- step rate, head load, motor wait, 512-byte sectors, 18 a track, gap, data length, format
    // gap, fill byte, head settle, motor start.
    static const uint8_t dpt[11] = { 0xAF, 0x02, 0x25, 0x02, 0x12, 0x1B, 0xFF, 0x6C, 0xF6, 0x0F, 0x08 };
    memcpy(bios + DPT_OFF, dpt, sizeof dpt);
    // INT 15h C0h's configuration table: its length, an AT (FCh, submodel 0, revision 0), a second 8259
    // and the real-time clock -- what Windows 3.1's MOUSE.DRV reads before it looks for a PS/2 mouse.
    static const uint8_t config[10] = { 0x08, 0x00, 0xFC, 0x00, 0x00, 0x60 };
    memcpy(bios + CONFIG_OFF, config, sizeof config);
    wr16(d, 0x1E * 4, DPT_OFF);
    wr16(d, 0x1E * 4 + 2, DOS16_BIOS_SEG);
    dosdpmi16_stubs(bios);
    xms16_stub(bios);
    uint8_t *cpm = bios + CPM_OFF;
    cpm[0] = 0xC4; cpm[1] = 0xC4; cpm[2] = DOS16_BOP_CPM;
    bios[0xFFFE] = 0xFC;                           // the model byte: an AT
    memcpy(bios + 0xFFF5, "12/02/26", 8);          // the ROM's date, where programs look for it

    memset(lin(d, BDA(0), 0x100), 0, 0x100);
    // Equipment: an x87, a PS/2 mouse, 80x25 colour, and a floppy drive while A: holds one (dosapp16.c
    // sets bit 0 when one goes in later).
    wr16(d, BDA(0x10), w16_drive_root('A') ? 0x0027 : 0x0026);
    wr16(d, BDA(0x13), 640);                       // conventional memory, KiB
    dos16_wr8(d, BDA(0x49), 3);                    // video mode
    wr16(d, BDA(0x4A), DOS16_COLS);
    wr16(d, BDA(0x4C), DOS16_COLS * DOS16_ROWS * 2);   // page size
    wr16(d, BDA(0x60), 0x0D0E);                    // cursor scan lines 13-14 of 16: VGA's underline
    wr16(d, BDA(0x63), 0x03D4);                    // the CRTC's port
    dos16_wr8(d, BDA(0x84), (uint8_t)(DOS16_ROWS - 1));
    wr16(d, BDA(0x85), 16);                        // character height
    dos16_wr8(d, BDA(0x87), 0x60);                 // EGA/VGA: 256 KiB, active
    dos16_wr8(d, BDA(0x88), 0x09);                 // its switches: a colour display
    dos16_wr8(d, BDA(0x89), 0x11);                 // VGA: 400 lines, palette loading on
    dos16_wr8(d, BDA(0x65), 0x29);                 // mode 3's CGA mode register: text, 80 columns, blink
    // The tick count since midnight, as the BIOS read it from the CMOS clock at boot.
    {
        int h = (pc16_cmos(4) >> 4) * 10 + (pc16_cmos(4) & 15), m = (pc16_cmos(2) >> 4) * 10 + (pc16_cmos(2) & 15),
            sec = (pc16_cmos(0) >> 4) * 10 + (pc16_cmos(0) & 15);
        uint32_t t = (uint32_t)((uint64_t)(h * 3600 + m * 60 + sec) * 1193182u / 65536u);
        wr16(d, BDA(0x6C), (uint16_t)t);
        wr16(d, BDA(0x6E), (uint16_t)(t >> 16));
    }
    kbd16_init(d);
    vbe16_init(d);                                 // the SVGA's memory, at A000 before mode 3 clears it
    vbe16_bios(d);
    vga16_init(d);                                 // mode 3: its registers, DAC, memory, and the BDA's video half
}

int bios16_wait(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    c->ip = (uint16_t)(c->ip - 4);                 // back to the BOP: C4 C4 01 nn
    c->flags |= F_IF;
    cpu16_set_fault(c, FAULT_HALT, "waiting");
    return 0;
}

void bios16_ret_flag(struct dos16 *d, uint16_t flag, int on) {
    struct cpu16 *c = &d->cpu;
    if (on) c->flags |= flag;
    else c->flags &= (uint16_t)~flag;
    uint8_t *f = cpu16_ptr(c, c->sreg[S_SS], (uint16_t)(c->r[R_SP].w + 4), 2, 1);
    if (!f) return;
    uint16_t v = (uint16_t)(f[0] | f[1] << 8);
    v = on ? (uint16_t)(v | flag) : (uint16_t)(v & ~flag);
    f[0] = (uint8_t)v;
    f[1] = (uint8_t)(v >> 8);
}

// --- the screen -------------------------------------------------------------

// Text or graphics as the BIOS keeps it: its mode byte at 40:49 (or VESA's mode), which a real BIOS goes
// by -- not the card's registers, which under Windows' enhanced mode are Windows' own while a DOS
// window's mode lives in its virtual machine's BDA.
static int gfx_now(struct dos16 *d) {
    if (d->vbe.mode) return 1;
    uint8_t m = dos16_rd8(d, BDA(0x49));
    return !(m <= 3 || m == 7);
}

// The mode's text geometry, as the BDA has it: 40 or 80 columns, its rows, the page shown.
static unsigned cols(struct dos16 *d) { return dos16_rd8(d, BDA(0x4A)) == 40 ? 40u : DOS16_COLS; }
static unsigned rows(struct dos16 *d) {
    unsigned r = dos16_rd8(d, BDA(0x84)) + 1u;
    return r >= 1 && r <= 60 ? r : DOS16_ROWS;
}
static unsigned page_now(struct dos16 *d) { return dos16_rd8(d, BDA(0x62)) & 7; }
static unsigned page_size(struct dos16 *d) { return rd16(d, BDA(0x4C)); }

static uint8_t *cell_on(struct dos16 *d, unsigned page, unsigned row, unsigned col) {
    return lin(d, DOS16_TEXT_SEG * 16u + ((page * page_size(d) + (row * cols(d) + col) * 2) & 0x7FFF), 2);
}
static uint8_t *cell(struct dos16 *d, unsigned row, unsigned col) { return cell_on(d, page_now(d), row, col); }

static void cursor_get_on(struct dos16 *d, unsigned page, unsigned *row, unsigned *col) {
    *col = dos16_rd8(d, BDA(0x50 + page * 2));
    *row = dos16_rd8(d, BDA(0x51 + page * 2));
    if (*col >= cols(d)) *col = cols(d) - 1;
    if (*row >= rows(d)) *row = rows(d) - 1;
}
static void cursor_get(struct dos16 *d, unsigned *row, unsigned *col) { cursor_get_on(d, page_now(d), row, col); }

// The cursor kept in the BDA and, for the page shown, in the CRTC -- which is where the screen
// (vgacard16.c's snapshot) and a program reading port 3D5h find it.
static void cursor_set_on(struct dos16 *d, unsigned page, unsigned row, unsigned col) {
    dos16_wr8(d, BDA(0x50 + page * 2), (uint8_t)col);
    dos16_wr8(d, BDA(0x51 + page * 2), (uint8_t)row);
    if (page != page_now(d)) return;
    unsigned pos = rd16(d, BDA(0x4E)) / 2 + row * cols(d) + col;
    d->vga.crtc[0x0E] = (uint8_t)(pos >> 8);
    d->vga.crtc[0x0F] = (uint8_t)pos;
}
static void cursor_set(struct dos16 *d, unsigned row, unsigned col) { cursor_set_on(d, page_now(d), row, col); }

void bios16_cursor_get(struct dos16 *d, unsigned *row, unsigned *col) { cursor_get(d, row, col); }
void bios16_cursor_set(struct dos16 *d, unsigned row, unsigned col) { cursor_set(d, row, col); }

// INT 10h 06h/07h: the window from (top, left) to (bottom, right) scrolled up (dir 1) or down (-1)
// by n lines, those uncovered blank in `attr` (a graphics mode's colour); n 0 (or past its height)
// blanks it all.
static void scroll(struct dos16 *d, unsigned top, unsigned left, unsigned bottom, unsigned right, unsigned n,
                   int dir, uint8_t attr) {
    if (gfx_now(d)) { vga16_scroll(d, page_now(d), top, left, bottom, right, n, dir, attr); return; }
    if (right >= cols(d)) right = cols(d) - 1;
    if (bottom >= rows(d)) bottom = rows(d) - 1;
    if (top > bottom || left > right) return;
    unsigned h = bottom - top + 1, w = right - left + 1;
    if (!n || n > h) n = h;
    for (unsigned i = 0; i < h; i++) {
        unsigned row = dir > 0 ? top + i : bottom - i;
        if (i + n < h) memmove(cell(d, row, left), cell(d, dir > 0 ? row + n : row - n, left), w * 2);
        else
            for (unsigned c = 0; c < w; c++) { cell(d, row, left + c)[0] = ' '; cell(d, row, left + c)[1] = attr; }
    }
}

// The IBM BIOS's teletype: BEL, BS, LF and CR act, anything else is drawn -- in text with the
// attribute already in its cell, in a graphics mode in colour `fg` -- and a line fed past the bottom
// scrolls, with the attribute under the cursor (colour 0 in graphics).
static void tty(struct dos16 *d, uint8_t ch, uint8_t fg) {
    unsigned row, col, page = page_now(d);
    int gfx = gfx_now(d);
    cursor_get(d, &row, &col);
    switch (ch) {
    case 7: pc16_beep(d); return;
    case 8: if (col) col--; break;
    case 10: row++; break;
    case 13: col = 0; break;
    default:
        if (gfx) vga16_glyph(d, page, row, col, ch, fg, 0);
        else cell(d, row, col)[0] = ch;
        if (++col == cols(d)) { col = 0; row++; }
    }
    if (row == rows(d)) {
        scroll(d, 0, 0, rows(d) - 1, cols(d) - 1, 1, 1, gfx ? 0 : cell(d, rows(d) - 1, col)[1]);
        row = rows(d) - 1;
    }
    cursor_set(d, row, col);
}

void bios16_tty(struct dos16 *d, uint8_t ch) { tty(d, ch, 0x07); }

void bios16_cls(struct dos16 *d) {
    scroll(d, 0, 0, rows(d) - 1, cols(d) - 1, 0, 1, gfx_now(d) ? 0 : 0x07);
    cursor_set(d, 0, 0);
}

// --- the services -----------------------------------------------------------

int bios16_not_implemented(struct dos16 *d, uint8_t n) {
    char why[64];
    snprintf(why, sizeof why, "INT %02Xh function %02Xh is not implemented", n, d->cpu.r[R_AX].w >> 8);
    cpu16_set_fault(&d->cpu, FAULT_INT, why);
    return -1;
}

// INT 10h 01h: the cursor's scan lines. The VGA BIOS's cursor emulation: a shape a CGA program sets
// in its 8-line cell (an underline at 6-7) becomes the same shape in the 16-line one.
void bios16_cursor_lines(uint8_t *start, uint8_t *end) {
    if (!(*start & 0x20) && *start < 8 && *end < 8 && *start <= *end) {
        if (*end >= 6 && *end - *start <= 1) { *start = 0x0D; *end = 0x0E; }
        else { *start = (uint8_t)(*start * 2); *end = (uint8_t)(*end * 2 + 1); }
    }
}

static void cursor_shape(struct dos16 *d, uint8_t start, uint8_t end) {
    wr16(d, BDA(0x60), (uint16_t)(start << 8 | end));
    bios16_cursor_lines(&start, &end);
    d->vga.crtc[0x0A] = start & 0x3F;
    d->vga.crtc[0x0B] = end & 0x1F;
}

// INT 10h 10h: the attribute controller's palette and the DAC.
static int palette(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    struct vga16 *v = &d->vga;
    uint8_t al = (uint8_t)c->r[R_AX].w, bl = (uint8_t)c->r[R_BX].w, bh = (uint8_t)(c->r[R_BX].w >> 8);
    uint16_t bx = c->r[R_BX].w, cx = c->r[R_CX].w;
    switch (al) {
    case 0x00: if (bl < 0x10) v->attr[bl] = bh & 0x3F; return 0;
    case 0x01: v->attr[0x11] = bh; return 0;
    case 0x02: case 0x09: {                         // all 16 and the overscan: set, or read
        uint8_t *p = cpu16_ptr(c, c->sreg[S_ES], c->r[R_DX].w, 17, al == 0x02 ? 0 : 1);
        if (!p) return -1;
        for (int i = 0; i < 16; i++) {
            if (al == 0x02) v->attr[i] = p[i] & 0x3F;
            else p[i] = v->attr[i];
        }
        if (al == 0x02) v->attr[0x11] = p[16];
        else p[16] = v->attr[0x11];
        return 0;
    }
    case 0x03:                                      // bit 7 of an attribute: 0 a bright background, 1 blink
        v->attr[0x10] = (uint8_t)((v->attr[0x10] & ~0x08) | (bl & 1) << 3);
        dos16_wr8(d, BDA(0x65), (uint8_t)((dos16_rd8(d, BDA(0x65)) & ~0x20) | (bl & 1) << 5));
        return 0;
    case 0x07: if (bl < 0x15) c->r[R_BX].w = (uint16_t)(v->attr[bl] << 8 | bl); return 0;
    case 0x08: c->r[R_BX].w = (uint16_t)(v->attr[0x11] << 8 | bl); return 0;
    case 0x10: {
        uint8_t m = d->vbe.dac8 ? 0xFF : 0x3F;          // VESA's 4F08h: 8 bits a component
        v->dac[bx & 0xFF][0] = (uint8_t)(c->r[R_DX].w >> 8) & m;
        v->dac[bx & 0xFF][1] = (uint8_t)(cx >> 8) & m;
        v->dac[bx & 0xFF][2] = (uint8_t)cx & m;
        return 0;
    }
    case 0x12: case 0x17: {                         // a block of DAC registers: set, or read
        if (!cx) return 0;
        uint8_t *p = cpu16_ptr(c, c->sreg[S_ES], c->r[R_DX].w, cx * 3u, al == 0x12 ? 0 : 1);
        if (!p) return -1;
        for (unsigned i = 0; i < cx; i++)
            for (int k = 0; k < 3; k++) {
                if (al == 0x12) v->dac[(bx + i) & 0xFF][k] = p[i * 3 + k] & (d->vbe.dac8 ? 0xFF : 0x3F);
                else p[i * 3 + k] = v->dac[(bx + i) & 0xFF][k];
            }
        return 0;
    }
    case 0x13:                                      // the colour select: 4 pages of 64, or 16 of 16
        if (bl == 0) v->attr[0x10] = (uint8_t)((v->attr[0x10] & 0x7F) | (bh & 1) << 7);
        else v->attr[0x14] = v->attr[0x10] & 0x80 ? (bh & 0x0F) : (uint8_t)((bh & 3) << 2);
        return 0;
    case 0x15:
        c->r[R_DX].w = (uint16_t)(v->dac[bl][0] << 8 | (c->r[R_DX].w & 0xFF));
        c->r[R_CX].w = (uint16_t)(v->dac[bl][1] << 8 | v->dac[bl][2]);
        return 0;
    case 0x18: v->pel_mask = bl; return 0;
    case 0x19: c->r[R_BX].w = (uint16_t)((bx & 0xFF00) | v->pel_mask); return 0;
    case 0x1A:
        c->r[R_BX].w = (uint16_t)((v->attr[0x10] & 0x80 ? v->attr[0x14] & 0x0F : v->attr[0x14] >> 2 & 3) << 8 |
                                  v->attr[0x10] >> 7);
        return 0;
    case 0x1B:                                      // to grey: 30% red, 59% green, 11% blue
        for (unsigned i = 0; i < cx; i++) {
            uint8_t *e = v->dac[(bx + i) & 0xFF];
            uint8_t g = (uint8_t)((e[0] * 77 + e[1] * 151 + e[2] * 28 + 128) >> 8);
            e[0] = e[1] = e[2] = g > 63 ? 63 : g;
        }
        return 0;
    default:
        return 0;                                   // the rest (border pulses, video DAC states): nothing to do
    }
}

// INT 10h 11h: the fonts. Text mode's are plane 2's character maps: 00h-04h load a program's or a ROM
// font into map BL, 10h-14h the same and the cells made that high (80x50 with the 8x8), 03h picks the
// maps (the sequencer's register 3). The graphics modes' font is INT 43h's (a program's, or the ROM's
// 8x8, 8x14 or 8x16), and 1130h says where each is.
static int fonts(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t al = (uint8_t)c->r[R_AX].w, bl = (uint8_t)c->r[R_BX].w;
    static const uint16_t rom[3] = { FONT8_OFF, FONT14_OFF, FONT_OFF };
    static const uint8_t rom_h[3] = { 8, 14, 16 };
    switch (al) {
    case 0x00: case 0x10: {                        // ES:BP's CX glyphs of BH lines, from DX, into map BL
        unsigned h = c->r[R_BX].w >> 8, n = c->r[R_CX].w;
        if (!h || h > 32) return 0;
        const uint8_t *src = n ? cpu16_ptr(c, c->sreg[S_ES], c->r[R_BP].w, n * h, 0) : 0;
        if (n && !src) return -1;
        if (n) vga16_font_load(d, bl, src, h, c->r[R_DX].w & 0xFF, n);
        if (al == 0x10) vga16_text_cell_h(d, h);
        return 0;
    }
    case 0x01: case 0x02: case 0x04: case 0x11: case 0x12: case 0x14: {
        static const uint8_t *const font[] = { vga16_font14, vga16_font8, 0, vga16_font };
        unsigned k = (al & 0x0F) - 1u, h = rom_h[(al & 0x0F) == 2 ? 0 : (al & 0x0F) == 1 ? 1 : 2];
        vga16_font_load(d, bl, font[k], h, 0, 256);
        if (al & 0x10) vga16_text_cell_h(d, h);
        return 0;
    }
    case 0x03:
        d->vga.seq[3] = bl;
        return 0;
    case 0x20:
        wr16(d, 0x1F * 4, c->r[R_BP].w);
        wr16(d, 0x1F * 4 + 2, c->sreg[S_ES]);
        return 0;
    case 0x21: case 0x22: case 0x23: case 0x24: {
        unsigned h = al == 0x21 ? c->r[R_CX].w : rom_h[al == 0x23 ? 0 : al == 0x22 ? 1 : 2];
        if (al == 0x21) {
            wr16(d, 0x43 * 4, c->r[R_BP].w);
            wr16(d, 0x43 * 4 + 2, c->sreg[S_ES]);
        } else {
            wr16(d, 0x43 * 4, rom[al == 0x23 ? 0 : al == 0x22 ? 1 : 2]);
            wr16(d, 0x43 * 4 + 2, DOS16_BIOS_SEG);
        }
        if (h == 8 || h == 14 || h == 16) wr16(d, BDA(0x85), (uint16_t)h);
        unsigned lines = vga16_graphics(d) && d->vga.crtc[0x12] == 0xDF ? 480 : d->vga.crtc[0x12] == 0x5D ? 350 : 200;
        unsigned r = bl == 1 ? 14 : bl == 2 ? 25 : bl == 3 ? 43 : bl == 0 ? (c->r[R_DX].w & 0xFF) + 1u : lines / h;
        if (r >= 1 && r <= 60) dos16_wr8(d, BDA(0x84), (uint8_t)(r - 1));
        return 0;
    }
    case 0x30: {
        unsigned which = c->r[R_BX].w >> 8, off = FONT_OFF, seg = DOS16_BIOS_SEG;
        if (which <= 1) {                           // what INT 1Fh and INT 43h point at
            unsigned vec = which ? 0x43 : 0x1F;
            off = rd16(d, vec * 4);
            seg = rd16(d, vec * 4 + 2);
        } else if (which == 2) off = FONT14_OFF;
        else if (which == 3) off = FONT8_OFF;
        else if (which == 4) off = FONT8_OFF + 128 * 8;
        else if (which == 5 || which == 7) off = ALT_OFF;   // the 9-dot alternates: an empty list (its 00h end)
        c->r[R_CX].w = rd16(d, BDA(0x85));
        c->r[R_DX].w = (uint16_t)((c->r[R_DX].w & 0xFF00) | dos16_rd8(d, BDA(0x84)));
        c->sreg[S_ES] = (uint16_t)seg;
        c->r[R_BP].w = (uint16_t)off;
        return 0;
    }
    default:
        return 0;                                   // the rest: none IBM's VGA BIOS has
    }
}

// INT 10h 1Bh: the state, as a 64-byte table at ES:DI -- the mode, the geometry, the cursors and
// what the card can do (a static table in the BIOS segment, IBM's layout).
static int state_info(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    if ((c->r[R_BX].w) != 0) return 0;
    uint8_t *p = cpu16_ptr(c, c->sreg[S_ES], c->r[R_DI].w, 64, 1);
    if (!p) return -1;
    memset(p, 0, 64);
    p[0] = (uint8_t)FUNC_OFF; p[1] = (uint8_t)(FUNC_OFF >> 8);
    p[2] = (uint8_t)DOS16_BIOS_SEG; p[3] = (uint8_t)(DOS16_BIOS_SEG >> 8);
    p[4] = dos16_rd8(d, BDA(0x49));
    memcpy(p + 5, lin(d, BDA(0x4A), 2), 2);
    memcpy(p + 7, lin(d, BDA(0x4C), 4), 4);
    memcpy(p + 11, lin(d, BDA(0x50), 16), 16);
    memcpy(p + 27, lin(d, BDA(0x60), 2), 2);           // the cursor's lines, the BDA's word as it is
    p[29] = dos16_rd8(d, BDA(0x62));
    memcpy(p + 30, lin(d, BDA(0x63), 2), 2);
    p[32] = dos16_rd8(d, BDA(0x65)); p[33] = dos16_rd8(d, BDA(0x66));
    p[34] = (uint8_t)rows(d);
    memcpy(p + 35, lin(d, BDA(0x85), 2), 2);
    p[37] = 0x08;                                   // the display: VGA, colour
    uint8_t mode = dos16_rd8(d, BDA(0x49));
    unsigned ncol = mode == 0x13 ? 256 : mode == 4 || mode == 5 ? 4 : mode == 6 || mode == 0x11 ? 2 : 16;
    p[39] = (uint8_t)ncol; p[40] = (uint8_t)(ncol >> 8);
    p[41] = mode <= 3 ? 8 : mode == 0x0D ? 8 : mode == 0x0E ? 4 : mode == 0x10 ? 2 : 1;   // pages
    p[42] = d->vga.crtc[0x12] == 0xDF ? 3 : d->vga.crtc[0x12] == 0x5D ? 1 : mode <= 3 ? 2 : 0;   // 480, 350, 400, 200
    p[49] = 0x03;                                   // 256 KiB of video memory
    c->r[R_AX].w = (uint16_t)((c->r[R_AX].w & 0xFF00) | 0x1B);
    return 0;
}

// INT 10h, a function per AH (g_int10 below). The registers as each one reads them.
#define AL ((uint8_t)d->cpu.r[R_AX].w)
#define BL ((uint8_t)d->cpu.r[R_BX].w)
#define BH ((uint8_t)(d->cpu.r[R_BX].w >> 8))

// [off, off+len) of the BIOS segment, where the guest's code reads it: through the page tables when they
// let a store through, else the ROM's own frame (WIN386 may map it read-only) -- the host's own table
// never faults a call.
static uint8_t *rom_at(struct dos16 *d, uint16_t off, uint32_t len) {
    uint8_t *p = 0;
    if (d->cpu.pg) {
        uint8_t was = d->cpu.in_bop;
        d->cpu.in_bop = 0;
        p = cpu16_linear_ptr_rw(&d->cpu, DOS16_BIOS_SEG * 16u + off, len, 1);
        d->cpu.in_bop = was;
    }
    return p ? p : d->mem + DOS16_BIOS_SEG * 16u + off;
}

static void replay_count(struct dos16 *d, uint16_t n) {
    uint8_t *p = rom_at(d, INT10_N, 2);
    p[0] = (uint8_t)n;
    p[1] = (uint8_t)(n >> 8);
}

uint32_t bios16_video_at(struct dos16 *d) {
    uint8_t mode = dos16_rd8(d, BDA(0x49));
    return (mode <= 6 ? DOS16_TEXT_SEG : DOS16_GFX_SEG) * 16u;
}

int bios16_has_screen(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    if (!c->pg || !c->vm) return 1;
    uint32_t a = bios16_video_at(d);
    const uint8_t *p = cpu16_peek_lin(c, a, 1);
    return p ? p == cpu16_phys_ptr(c, a, 1) : cpu16_linear_ptr(c, a, 1) == cpu16_phys_ptr(c, a, 1);
}

// Under paging the guest half clears the memory (bios16_init()); without, vga16_set_mode() at once.
static int guest_clears(struct dos16 *d, uint8_t mode) {
    uint16_t seg, fill;
    return d->cpu.pg && vga16_mode_clears(mode, &seg, &fill);
}

// The guest half's questions (bios16_init()), answered from the virtual machine's own BDA.
int bios16_video(struct dos16 *d, uint8_t step) {
    struct cpu16 *c = &d->cpu;
    uint16_t seg = 0, fill = 0;
    uint8_t mode = dos16_rd8(d, BDA(0x49)), keep = dos16_rd8(d, BDA(0x87)) & 0x80;
    unsigned h = rd16(d, BDA(0x85));
    if (c->fault) return -1;
    if (step == 0) {
        unsigned n = c->pg && !keep ? vga16_mode_clears(mode, &seg, &fill) : 0;
        c->sreg[S_ES] = seg;
        c->r[R_DI].w = 0;
        c->r[R_AX].w = fill;
        c->r[R_CX].w = (uint16_t)n;
    } else if (step == 2) {
        c->r[R_SI].w = h == 8 ? FONT8_OFF : h == 14 ? FONT14_OFF : FONT_OFF;
        c->sreg[S_ES] = DOS16_GFX_SEG;
        c->r[R_DI].w = 0;
        c->r[R_AX].w = 0;
        c->r[R_DX].w = (uint16_t)(h < 32 ? h : 32);
        c->r[R_BX].w = (uint16_t)(32 - c->r[R_DX].w);
        c->r[R_BP].w = 256;
    } else {
        c->r[R_SI].w = (uint16_t)(INT10_FONT + (step == 1 ? 0 : mode == 7 ? 60 : 30));
        c->r[R_CX].w = c->pg && !gfx_now(d) ? 10 : 0;
    }
    return 0;
}

// 00h: bit 7 keeps the memory as it is. On the ET4000 a mode it has not is ignored, as a real BIOS
// ignores it: a chipset driver probes by setting each chipset's mode and reading 0Fh back (VDDSVGA.386
// does). The VGA card stops the program instead, naming the call -- the one sign of a mode w16 lacks.
static int v_set_mode(struct dos16 *d) {
    int clear = !(AL & 0x80);
    if (vga16_set_mode(d, AL & 0x7F, clear && !guest_clears(d, AL & 0x7F)) < 0)
        return d->video == DOS16_VIDEO_ET4000 ? 0 : bios16_not_implemented(d, 0x10);
    if (clear) dos16_wr8(d, BDA(0x87), dos16_rd8(d, BDA(0x87)) & 0x7F);
    dos16_used(d, DOS16_USE_MODE, AL & 0x7F);
    cursor_set(d, 0, 0);
    replay_count(d, (uint16_t)vga16_mode_writes(d, rom_at(d, INT10_TBL, INT10_CAP * 3), INT10_CAP));
    return 0;
}

static int v_shape(struct dos16 *d) {
    cursor_shape(d, (uint8_t)(d->cpu.r[R_CX].w >> 8), (uint8_t)d->cpu.r[R_CX].w);
    return 0;
}

static int v_cursor_set(struct dos16 *d) {         // 02h: on page BH
    unsigned r = d->cpu.r[R_DX].w >> 8, k = d->cpu.r[R_DX].w & 0xFF;
    cursor_set_on(d, BH & 7, r < rows(d) ? r : rows(d) - 1, k < cols(d) ? k : cols(d) - 1);
    return 0;
}

static int v_cursor_get(struct dos16 *d) {         // 03h: the cursor and its shape
    unsigned row, col;
    cursor_get_on(d, BH & 7, &row, &col);
    d->cpu.r[R_DX].w = (uint16_t)(row << 8 | col);
    d->cpu.r[R_CX].w = rd16(d, BDA(0x60));
    return 0;
}

static int v_page(struct dos16 *d) {               // 05h: the page shown, the CRTC's start address
    uint8_t m = dos16_rd8(d, BDA(0x49));
    if ((m >= 4 && m <= 6) || m >= 0x11) return 0;   // one page in these: nothing to show but it
    dos16_wr8(d, BDA(0x62), (uint8_t)(AL & 7));
    unsigned start = (AL & 7u) * page_size(d), row, col;
    wr16(d, BDA(0x4E), (uint16_t)start);
    if (!gfx_now(d)) start /= 2;             // text counts in cells
    vga16_set_start(d, (uint16_t)start);
    cursor_get(d, &row, &col);
    cursor_set(d, row, col);
    return 0;
}

static int v_scroll(struct dos16 *d) {             // 06h up, 07h down
    struct cpu16 *c = &d->cpu;
    scroll(d, c->r[R_CX].w >> 8, c->r[R_CX].w & 0xFF, c->r[R_DX].w >> 8, c->r[R_DX].w & 0xFF, AL,
           (c->r[R_AX].w >> 8) == 0x06 ? 1 : -1, BH);
    return 0;
}

static int v_read_cell(struct dos16 *d) {          // 08h: the character and attribute at the cursor
    unsigned row, col;
    cursor_get_on(d, BH & 7, &row, &col);
    if (gfx_now(d)) d->cpu.r[R_AX].w = 0;   // a graphics mode's: no glyph matching here
    else d->cpu.r[R_AX].w = (uint16_t)(cell_on(d, BH & 7, row, col)[1] << 8 | cell_on(d, BH & 7, row, col)[0]);
    return 0;
}

static int v_write_cells(struct dos16 *d) {        // 09h/0Ah: AL CX times from the cursor (09h in BL's attribute)
    unsigned row, col;
    int gfx = gfx_now(d), attr = (d->cpu.r[R_AX].w >> 8) == 0x09;
    cursor_get_on(d, BH & 7, &row, &col);
    unsigned at = row * cols(d) + col, n = cols(d) * rows(d);
    for (unsigned i = 0; i < d->cpu.r[R_CX].w && at + i < n; i++) {
        unsigned r = (at + i) / cols(d), k = (at + i) % cols(d);
        if (gfx) { vga16_glyph(d, BH & 7, r, k, AL, BL, 0); continue; }
        cell_on(d, BH & 7, r, k)[0] = AL;
        if (attr) cell_on(d, BH & 7, r, k)[1] = BL;
    }
    return 0;
}

static int v_cga_palette(struct dos16 *d) {        // 0Bh: the background, or which of the CGA's two sets
    struct vga16 *v = &d->vga;
    int gfx = gfx_now(d);
    uint8_t cga = dos16_rd8(d, BDA(0x66));
    if (BH == 0) {
        cga = (uint8_t)((cga & 0xE0) | (BL & 0x1F));
        uint8_t col = (uint8_t)((BL & 7) | (BL & 8 ? 0x10 : 0));
        if (gfx && dos16_rd8(d, BDA(0x49)) == 6) v->attr[1] = col;   // 640x200: the colour of its 1s, black stays
        else {
            v->attr[0x11] = col;
            if (gfx) v->attr[0] = col;
        }
    } else {
        cga = (uint8_t)((cga & ~0x20) | (BL & 1) << 5);
    }
    dos16_wr8(d, BDA(0x66), (uint8_t)(cga));
    if (gfx && dos16_rd8(d, BDA(0x49)) >= 4 && dos16_rd8(d, BDA(0x49)) <= 5)
        for (int i = 1; i < 4; i++) v->attr[i] = (uint8_t)((cga & 0x20 ? 2 * i + 1 : 2 * i) | (cga & 0x10));
    return 0;
}

static int v_pixel_put(struct dos16 *d) {
    if (gfx_now(d)) vga16_pixel_put(d, BH, d->cpu.r[R_CX].w, d->cpu.r[R_DX].w, AL);
    return 0;
}

static int v_pixel_get(struct dos16 *d) {
    uint8_t px = gfx_now(d) ? vga16_pixel_get(d, BH, d->cpu.r[R_CX].w, d->cpu.r[R_DX].w) : 0;
    d->cpu.r[R_AX].w = (uint16_t)((d->cpu.r[R_AX].w & 0xFF00) | px);
    return 0;
}

static int v_tty(struct dos16 *d) { tty(d, AL, BL); return 0; }

static int v_mode_get(struct dos16 *d) {           // 0Fh: the mode (bit 7: kept its memory), columns and page
    d->cpu.r[R_AX].w = (uint16_t)(cols(d) << 8 | dos16_rd8(d, BDA(0x49)) | (dos16_rd8(d, BDA(0x87)) & 0x80));
    d->cpu.r[R_BX].w = (uint16_t)(page_now(d) << 8 | BL);
    return 0;
}

static int v_alt(struct dos16 *d) {                // 12h: the alternate functions
    struct cpu16 *c = &d->cpu;
    if (BL == 0x10) {                               // EGA information: colour, 256 KiB, its switches
        c->r[R_BX].w = 0x0003;
        c->r[R_CX].w = 0x0009;
    } else if (BL >= 0x30 && BL <= 0x36) {          // scan lines, palette loading, the display: done
        c->r[R_AX].w = (uint16_t)((c->r[R_AX].w & 0xFF00) | 0x12);
    }
    return 0;
}

static int v_string(struct dos16 *d) {             // 13h: ES:BP, CX characters (AL bit 1: with attributes)
    struct cpu16 *c = &d->cpu;
    unsigned r0 = c->r[R_DX].w >> 8, c0 = c->r[R_DX].w & 0xFF, keep_row, keep_col, row, col;
    uint8_t al = AL, bl = BL;
    int gfx = gfx_now(d), attrs = (al & 2) != 0;
    cursor_get(d, &keep_row, &keep_col);
    cursor_set(d, r0 < rows(d) ? r0 : rows(d) - 1, c0 < cols(d) ? c0 : cols(d) - 1);
    for (unsigned i = 0; i < c->r[R_CX].w; i++) {
        const uint8_t *p = cpu16_ptr(c, c->sreg[S_ES], (uint16_t)(c->r[R_BP].w + i * (attrs ? 2 : 1)), attrs ? 2 : 1, 0);
        if (!p) return -1;
        uint8_t at = attrs ? p[1] : bl;
        cursor_get(d, &row, &col);
        if (p[0] >= 32 && !gfx) cell(d, row, col)[1] = at;
        tty(d, p[0], at);
    }
    if (!(al & 1)) cursor_set(d, keep_row, keep_col);
    return 0;
}

static int v_dcc(struct dos16 *d) {                // 1Ah: the display combination, VGA with a colour display
    if (AL == 0x00) {
        d->cpu.r[R_AX].w = (uint16_t)((d->cpu.r[R_AX].w & 0xFF00) | 0x1A);
        d->cpu.r[R_BX].w = 0x0008;
    }
    return 0;
}

// What a VGA without the thing asked about answers: nothing, the registers as they were -- 1Ch's
// state save, a Video7's 6Fh, a Chips & Technologies' 5Fh (Heretic asks after 6Fh), MSHERC's Hercules
// probe EFh, EGA.SYS's FAh and its register calls F0h-F7h (QBasic asks FAh, MOUSE.COM F0h and a card's CCh),
// DESQview's shadow buffer FEh/FFh.
static int v_absent(struct dos16 *d) { (void)d; return 0; }

#undef AL
#undef BL
#undef BH

static int (*const g_int10[256])(struct dos16 *) = {
    [0x00] = v_set_mode, [0x01] = v_shape, [0x02] = v_cursor_set, [0x03] = v_cursor_get, [0x05] = v_page,
    [0x06] = v_scroll, [0x07] = v_scroll, [0x08] = v_read_cell, [0x09] = v_write_cells, [0x0A] = v_write_cells,
    [0x0B] = v_cga_palette, [0x0C] = v_pixel_put, [0x0D] = v_pixel_get, [0x0E] = v_tty, [0x0F] = v_mode_get,
    [0x10] = palette, [0x11] = fonts, [0x12] = v_alt, [0x13] = v_string, [0x1A] = v_dcc, [0x1B] = state_info,
    [0x1C] = v_absent, [0x4F] = vbe16_int10, [0x5F] = v_absent, [0x6F] = v_absent, [0xCC] = v_absent, [0xEF] = v_absent,
    [0xF0 ... 0xF7] = v_absent, [0xFA] = v_absent, [0xFE] = v_absent, [0xFF] = v_absent,
};

// A VIRTUAL MACHINE WITHOUT THE SCREEN (a windowed DOS box) must not reach the card: its registers are
// Windows' own then. The call runs on them and they are put back; a mode set reaches Windows' display
// driver by the guest half's OUTs, which it traps.
static int int10(struct dos16 *d) {
    int (*f)(struct dos16 *) = g_int10[d->cpu.r[R_AX].w >> 8];
    int screen = bios16_has_screen(d);
    if (d->cpu.fault) return -1;
    replay_count(d, 0);                                // nothing for the guest half to replay
    if (!f) return bios16_not_implemented(d, 0x10);
    if (screen) return f(d);
    uint8_t card[offsetof(struct vga16, planes)];
    struct vbe16 vbe = d->vbe;
    memcpy(card, &d->vga, sizeof card);
    d->vga_away = 1;
    int r = f(d);
    d->vga_away = 0;
    memcpy(&d->vga, card, sizeof card);
    d->vbe = vbe;
    return r;
}

// The timer's tick (the IBM BIOS's INT 8 less its INT 1Ch and EOI, which the guest half does):
// 40:6C counts to a day's 1800B0h ticks, then 40:70 says midnight passed.
static int int08(struct dos16 *d) {
    mouse16_tick(d);                                 // first: a page it needs mapped runs the tick again
    if (d->cpu.fault) return -1;
    uint32_t t = (uint32_t)rd16(d, BDA(0x6C)) | (uint32_t)rd16(d, BDA(0x6E)) << 16;
    if (++t >= 0x1800B0u) {
        t = 0;
        dos16_wr8(d, BDA(0x70), 1);
    }
    wr16(d, BDA(0x6C), (uint16_t)t);
    wr16(d, BDA(0x6E), (uint16_t)(t >> 16));
    return 0;
}

static int int09(struct dos16 *d) { return kbd16_int09(d); }
static int int16(struct dos16 *d) { return kbd16_int16(d); }

// 87h, the AT BIOS's block move: CX words from the source descriptor (ES:SI+10h) to the destination's
// (ES:SI+18h) of the caller's GDT, physical bases of 24 bits and the 386's top byte -- how EMM386 puts
// its protected-mode part in extended memory. AH 0 and CF clear; AH 02h for a range outside memory.
static int block_move(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    const uint8_t *g = cpu16_ptr(c, c->sreg[S_ES], c->r[R_SI].w, 0x30, 0);
    uint32_t n = (uint32_t)c->r[R_CX].w * 2;
    uint8_t *src = 0, *dst = 0;
    if (g && n <= 0x10000) {
        uint32_t s = g[0x12] | g[0x13] << 8 | (uint32_t)g[0x14] << 16 | (uint32_t)g[0x17] << 24;
        uint32_t t = g[0x1A] | g[0x1B] << 8 | (uint32_t)g[0x1C] << 16 | (uint32_t)g[0x1F] << 24;
        src = cpu16_phys_ptr(c, s, n);
        dst = cpu16_phys_ptr(c, t, n);
    }
    if (n && (!src || !dst)) {
        c->r[R_AX].w = (uint16_t)(0x0200 | (c->r[R_AX].w & 0xFF));
        bios16_ret_flag(d, F_CF, 1);
        return 0;
    }
    if (n) {
        if (c->jit_lines) cpu16_jit_store(c, dst, n);
        memmove(dst, src, n);
    }
    c->r[R_AX].w &= 0x00FF;
    bios16_ret_flag(d, F_CF, 0);
    return 0;
}

// INT 15h, the AT's system services: the block move, the configuration table, the PS/2 mouse, and
// none of the other device ones, which a program asks for and copes without -- CF set, AH 86h, the
// BIOS's "not supported".
static int int15(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    switch (c->r[R_AX].w >> 8) {
    case 0x4F: bios16_ret_flag(d, F_CF, 1); return 0;           // the keyboard intercept: keep the key
    case 0x87: return block_move(d);
    case 0x88: c->r[R_AX].w = 0; bios16_ret_flag(d, F_CF, 0); return 0;   // no extended memory
    case 0xC0:                                                  // ES:BX the configuration table
        c->sreg[S_ES] = DOS16_BIOS_SEG;
        c->r[R_BX].w = CONFIG_OFF;
        c->r[R_AX].w &= 0x00FF;
        bios16_ret_flag(d, F_CF, 0);
        return 0;
    case 0xC2: return mouse16_int15(d);                         // the PS/2 pointing device
    default:
        c->r[R_AX].w = (uint16_t)(0x8600 | (c->r[R_AX].w & 0xFF));
        bios16_ret_flag(d, F_CF, 1);
        return 0;
    }
}

// INT 1Ah: the ticks from 40:6C (emulated time, as INT 8 counted them), the date and time from the
// CMOS clock in BCD; setting either is kept from SaunaOS's clock (CF clear, nothing changed); the PCI BIOS.
static int int1a(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    switch (c->r[R_AX].w >> 8) {
    case 0x00:
        c->r[R_CX].w = rd16(d, BDA(0x6E));
        c->r[R_DX].w = rd16(d, BDA(0x6C));
        c->r[R_AX].w = (uint16_t)((c->r[R_AX].w & 0xFF00) | dos16_rd8(d, BDA(0x70)));
        dos16_wr8(d, BDA(0x70), 0);
        return 0;
    case 0x01:
        wr16(d, BDA(0x6C), c->r[R_DX].w);
        wr16(d, BDA(0x6E), c->r[R_CX].w);
        dos16_wr8(d, BDA(0x70), 0);
        return 0;
    case 0x02:
        c->r[R_CX].w = (uint16_t)(pc16_cmos(4) << 8 | pc16_cmos(2));
        c->r[R_DX].w = (uint16_t)(pc16_cmos(0) << 8);
        bios16_ret_flag(d, F_CF, 0);
        return 0;
    case 0x04:
        c->r[R_CX].w = (uint16_t)(pc16_cmos(0x32) << 8 | pc16_cmos(9));
        c->r[R_DX].w = (uint16_t)(pc16_cmos(8) << 8 | pc16_cmos(7));
        bios16_ret_flag(d, F_CF, 0);
        return 0;
    case 0x03: case 0x05:
        bios16_ret_flag(d, F_CF, 0);
        return 0;
    case 0xB1:
        return pci16_int1a(d);                       // the PCI BIOS (pci16.c)
    default:
        bios16_ret_flag(d, F_CF, 1);
        return 0;
    }
}

static int int11(struct dos16 *d) { d->cpu.r[R_AX].w = rd16(d, BDA(0x10)); return 0; }
static int int12(struct dos16 *d) { d->cpu.r[R_AX].w = rd16(d, BDA(0x13)); return 0; }
static int int20(struct dos16 *d) { dos16_terminate(d, 0, DOS16_END_NORMAL); return 0; }
// INT 27h, MS-DOS's Stay_resident (PROC.ASM): 31h with code 0, DX's bytes as paragraphs -- DX+15's
// carry kept, as its RCR keeps it -- through INT 21h's entry, so the PSP gets the caller's registers.
static int int27(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    c->r[R_DX].w = (uint16_t)((c->r[R_DX].w + 15u) >> 4);
    c->r[R_AX].w = 0x3100;
    return dos16_int21(d);
}
static int nothing(struct dos16 *d) { (void)d; return 0; }
// The printer's 17h: no port -- the equipment word counts no printer and LPT1's address (0040:0008) is
// 0 -- so it returns at once with every register as it was, as the AT's BIOS did with none fitted.
static int int17(struct dos16 *d) { (void)d; return 0; }
// INT 0 that nothing hooked: a divide error stops the program, named (DOS printed "Divide overflow" and
// ended it). Not FAULT_DE, which real mode would deliver through INT 0 again (cpu16_run_for()).
static int int00(struct dos16 *d) {
    cpu16_set_fault(&d->cpu, FAULT_INT, "divide error, and the program did not hook INT 0");
    return -1;
}
// The slave PIC's lines nobody hooked: the end of the interrupt, to both chips, as the AT BIOS's.
static int irq_slave(struct dos16 *d) { pc16_eoi_slave(d); return 0; }
// INT 23h reached at its default -- a handler chaining on, a DPMI program's routed one included:
// DOS's own ends the program, as Ctrl-C with nothing hooked does (dos16.c's ctrl_c()).
static int int23(struct dos16 *d) { dos16_terminate(d, 0, DOS16_END_CTRL_C); return 0; }
// INT 24h that nobody hooked: COMMAND.COM's question on the console -- "Not ready reading drive D",
// then the answers AH allows -- and the key: A abort (2), R retry (1), I ignore (0), F fail (3), any
// other waited past. The BOP runs again until a key comes (bios16_wait()), the question asked once.
static int int24(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t ah = (uint8_t)(c->r[R_AX].w >> 8);
    if (!d->crit_asked) {
        char q[96];
        snprintf(q, sizeof q, "\r\nNot ready %s drive %c\r\nAbort, %s%s%s", ah & 1 ? "writing" : "reading",
                 'A' + (c->r[R_AX].w & 0xFF), ah & 0x10 ? "Retry, " : "", ah & 0x20 ? "Ignore, " : "",
                 ah & 0x08 ? "Fail?" : "?");
        for (const char *p = q; *p; p++) dos16_con_out(d, (uint8_t)*p);
        d->crit_asked = 1;
    }
    for (;;) {
        int w = kbd16_take_plain(d);
        if (w < 0) return bios16_wait(d);
        char typed = (char)(w & 0xFF), k = typed >= 'a' && typed <= 'z' ? (char)(typed - 32) : typed;
        int reply = k == 'A' ? 2 : k == 'R' && (ah & 0x10) ? 1 : k == 'I' && (ah & 0x20) ? 0 : k == 'F' && (ah & 0x08) ? 3 : -1;
        if (reply < 0) continue;
        dos16_con_out(d, (uint8_t)typed);
        dos16_con_out(d, '\r');
        dos16_con_out(d, '\n');
        d->crit_asked = 0;
        c->r[R_AX].w = (uint16_t)((c->r[R_AX].w & 0xFF00) | reply);
        return 0;
    }
}

// --- INT 13h's drive A: a floppy image's sectors ------------------------------------------------
//
// DOSBox's imgmount -t floppy: the disk BIOS reads the IMAGE FILE in A: (g_w16_floppy_image) --
// copy-protection checks and disk tools read sectors, not files. Reads, verify, the parameters, the
// drive type and the change line; WRITES ARE REFUSED write-protected (03h), as the image is mounted and
// its FAT the kernel's while the window runs. The bytes are the file's, which the kernel's loop device
// writes behind within a second (kernel/fs/loop.c): a sector read just after a DOS write through A:
// may be the older one.

struct fgeo { unsigned cyls, heads, spt; uint8_t type; };   // type: 13h 08h's BL

// The image's geometry: its BPB's, when it gives one that fits the file, else the standard floppy of
// its size. 0 when it is neither.
static int floppy_geo(int fd, off_t size, struct fgeo *g) {
    static const struct { off_t bytes; struct fgeo g; } std[] = {
        { 163840, { 40, 1, 8, 1 } },   { 184320, { 40, 1, 9, 1 } },   { 327680, { 40, 2, 8, 1 } },
        { 368640, { 40, 2, 9, 1 } },   { 737280, { 80, 2, 9, 3 } },   { 1228800, { 80, 2, 15, 2 } },
        { 1474560, { 80, 2, 18, 4 } }, { 1720320, { 80, 2, 21, 4 } }, { 2949120, { 80, 2, 36, 6 } },
    };
    uint8_t b[32];
    if (lseek(fd, 0, SEEK_SET) == 0 && read(fd, b, sizeof b) == (ssize_t)sizeof b) {
        unsigned bps = b[11] | b[12] << 8, spt = b[24] | b[25] << 8, heads = b[26] | b[27] << 8;
        unsigned total = b[19] | b[20] << 8;
        if (bps == 512 && spt >= 1 && spt <= 63 && heads >= 1 && heads <= 2 && total &&
            (off_t)total * 512 <= size && total % (spt * heads) == 0) {
            g->spt = spt;
            g->heads = heads;
            g->cyls = total / (spt * heads);
            g->type = spt >= 36 ? 6 : spt >= 18 ? 4 : spt == 15 ? 2 : g->cyls > 40 ? 3 : 1;
            return 1;
        }
    }
    for (unsigned i = 0; i < sizeof std / sizeof std[0]; i++)
        if (std[i].bytes == size) { *g = std[i].g; return 1; }
    return 0;
}

static uint8_t g_fd_status;   // 13h 01h's: the last operation's

// AH = `st`, CF set unless it is 0, and the BDA's last status (40:41).
static int fd_answer(struct dos16 *d, uint8_t st) {
    struct cpu16 *c = &d->cpu;
    g_fd_status = st;
    dos16_wr8(d, BDA(0x41), (uint8_t)(st));
    c->r[R_AX].w = (uint16_t)(st << 8 | (c->r[R_AX].w & 0xFF));
    bios16_ret_flag(d, F_CF, st != 0);
    return 0;
}

static int floppy13(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t ah = (uint8_t)(c->r[R_AX].w >> 8);
    int in = g_w16_floppy_image[0] != 0;                   // a disk in A:
    if (ah == 0x00) return fd_answer(d, 0);                // reset
    if (ah == 0x01) return fd_answer(d, g_fd_status);      // the last status
    if (ah == 0x15) {                                      // the drive's type: a floppy with a change line
        c->r[R_AX].w = 0x0200;
        bios16_ret_flag(d, F_CF, 0);
        return 0;
    }
    if (ah == 0x16) {                                      // the change line, cleared by asking
        int changed = g_w16_floppy_changed;
        g_w16_floppy_changed = 0;
        return fd_answer(d, changed ? 0x06 : 0);
    }
    if (ah == 0x17 || ah == 0x18) return fd_answer(d, 0);  // the media type for a format: taken
    if (ah == 0x03 || ah == 0x05) return fd_answer(d, in ? 0x03 : 0x80);   // write, format: protected
    struct fgeo g = { 80, 2, 18, 4 };                      // with no disk, the drive's own (1.44 MB)
    int fd = in ? open(g_w16_floppy_image, O_RDONLY) : -1;
    struct stat st;
    int known = fd >= 0 && fstat(fd, &st) == 0 && floppy_geo(fd, st.st_size, &g);
    if (ah == 0x08) {                                      // the parameters
        if (fd >= 0) close(fd);
        c->r[R_BX].w = (uint16_t)((c->r[R_BX].w & 0xFF00) | g.type);
        c->r[R_CX].w = (uint16_t)(((g.cyls - 1) & 0xFF) << 8 | ((g.cyls - 1) >> 2 & 0xC0) | g.spt);
        c->r[R_DX].w = (uint16_t)((g.heads - 1) << 8 | 1);   // one floppy drive
        c->sreg[S_ES] = DOS16_BIOS_SEG;
        c->r[R_DI].w = DPT_OFF;
        c->r[R_AX].w &= 0x00FF;
        return fd_answer(d, 0);
    }
    if (ah != 0x02 && ah != 0x04) {
        if (fd >= 0) close(fd);
        return fd_answer(d, 0x01);                         // a function this drive lacks
    }
    if (!known) {
        if (fd >= 0) close(fd);
        return fd_answer(d, in ? 0x0C : 0x80);             // an unknown medium; no disk: the drive times out
    }
    unsigned n = c->r[R_AX].w & 0xFF, sec = c->r[R_CX].w & 0x3F, head = c->r[R_DX].w >> 8;
    unsigned cyl = (c->r[R_CX].w >> 8) | (c->r[R_CX].w & 0xC0) << 2;
    if (!n || !sec || sec > g.spt || head >= g.heads || cyl >= g.cyls) {
        close(fd);
        return fd_answer(d, 0x04);                         // sector not found
    }
    uint32_t lba = (cyl * g.heads + head) * g.spt + sec - 1;
    if (lba + n > g.cyls * g.heads * g.spt) n = g.cyls * g.heads * g.spt - lba;
    int bad = 0;
    if (ah == 0x02) {
        uint8_t *p = cpu16_ptr(c, c->sreg[S_ES], c->r[R_BX].w, n * 512u, 1);
        bad = !p || lseek(fd, (off_t)lba * 512, SEEK_SET) != (off_t)lba * 512;
        for (unsigned got = 0; !bad && got < n * 512u;) {
            ssize_t r = read(fd, p + got, n * 512u - got);
            if (r <= 0) bad = 1;
            else got += (unsigned)r;
        }
    }
    close(fd);
    if (bad) return fd_answer(d, 0x04);
    c->r[R_AX].w = (uint16_t)n;
    return fd_answer(d, 0);
}

// INT 13h, the disk BIOS. Drive A: is a floppy image's (floppy13()) while the window has one; every other
// drive has nothing behind it -- DOS's drives are host folders (dosfs16.c), with no sectors to read. A
// reset succeeds; anything else is DOSBox's answer for a drive it lacks, AH 01h and CF set (Second
// Reality asks 08h's drive parameters first thing).
static int int13(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    if ((c->r[R_DX].w & 0xFF) == 0 && w16_drive_root('A')) return floppy13(d);
    if ((c->r[R_AX].w >> 8) == 0x00) {
        c->r[R_AX].w &= 0x00FF;
        bios16_ret_flag(d, F_CF, 0);
        return 0;
    }
    c->r[R_AX].w = (uint16_t)(0x0100 | (c->r[R_AX].w & 0xFF));
    bios16_ret_flag(d, F_CF, 1);
    return 0;
}

// The vectors with a service. The hardware's and the hooks a program is told to chain to (the
// timer tick 1Ch, idle 28h, the network 2Ah and the multiplexer 2Fh -- nothing installed answers, AL
// stays 00h) just return; everything else stops the program, naming the call, rather than guessing
// at an answer. INT 33h is the mouse driver (mouse16.c); IRQ 12's 74h is guest code (bios16_init()).
static int (*const g_vec[256])(struct dos16 *) = {
    [0x00] = int00, [0x01] = nothing, [0x03] = nothing,   // the single step and the breakpoint: an IRET
    [0x08] = int08, [0x09] = int09, [0x0A] = nothing, [0x0B] = nothing,
    [0x0C] = nothing, [0x0D] = nothing, [0x0E] = nothing, [0x0F] = nothing,
    [0x10] = int10, [0x11] = int11, [0x12] = int12, [0x13] = int13, [0x15] = int15, [0x16] = int16, [0x17] = int17,
    [0x1A] = int1a,
    [0x1B] = dos16_int1b, [0x1C] = nothing,
    [0x20] = int20, [0x21] = dos16_int21, [0x23] = int23, [0x24] = int24, [0x27] = int27,
    [0x28] = nothing, [0x2A] = nothing, [0x2F] = dosdpmi16_int2f, [0x33] = mouse16_int33, [0x67] = ems16_int67,
    [0x5C] = nothing, [0x68] = nothing,          // NetBIOS and WDEB386 looked for: a BIOS's spare IRET, so absent
    [0x70] = irq_slave, [0x71] = irq_slave, [0x72] = irq_slave, [0x73] = irq_slave,
    [0x74] = irq_slave, [0x75] = irq_slave, [0x76] = irq_slave, [0x77] = irq_slave,
};

int bios16_vector_default(struct dos16 *d, uint8_t n) {
    return rd16(d, n * 4u) == (n == 0x10 ? INT10_OFF : STUB_OFF + n * 5u) && rd16(d, n * 4u + 2) == DOS16_BIOS_SEG;
}

int bios16_int(struct dos16 *d, uint8_t n) {
    // --trace: each call that reaches a default vector, as Windows calls are logged -- not the
    // timer's and idle's, which come hundreds of times a second.
    if (g_w16_trace && n != 0x08 && n != 0x1C && n != 0x28) {
        struct cpu16 *c = &d->cpu;
        // A call that takes a path at DS:DX shows it, as Windows' trace does (kernel16.c).
        static const uint8_t PATH_AT_DSDX[] = { 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x41, 0x43, 0x4B, 0x4E, 0x56, 0x5B, 0x6C };
        char path[80] = "";
        uint16_t at = (c->r[R_AX].w >> 8) == 0x6C ? c->r[R_SI].w : c->r[R_DX].w;
        for (unsigned i = 0; n == 0x21 && i < sizeof PATH_AT_DSDX; i++)
            if (PATH_AT_DSDX[i] == c->r[R_AX].w >> 8 && cpu16_str(c, c->sreg[S_DS], at, path, sizeof path) < 0)
                path[0] = 0;
        fprintf(g_w16_trace, "INT %02Xh AX=%04x BX=%04x CX=%04x DX=%04x DS=%04x ES=%04x%s%s%s\n", n, c->r[R_AX].w,
                c->r[R_BX].w, c->r[R_CX].w, c->r[R_DX].w, c->sreg[S_DS], c->sreg[S_ES], path[0] ? " \"" : "", path,
                path[0] ? "\"" : "");
    }
    if (!g_vec[n]) return bios16_not_implemented(d, n);
    uint8_t ah = (uint8_t)(d->cpu.r[R_AX].w >> 8);
    int r = g_vec[n](d);
    if (n == 0x21 && !r && !d->cpu.fault) bios16_trace_dos(d, ah);   // not one still waiting (FAULT_HALT)
    return r;
}

void bios16_trace_dos(struct dos16 *d, uint8_t ah) {
    if (!g_w16_trace || ah == 0x00 || ah == 0x31 || ah == 0x4B || ah == 0x4C) return;   // it ran or ended one
    struct cpu16 *c = &d->cpu;
    fprintf(g_w16_trace, "  -> AX=%04x BX=%04x CX=%04x DX=%04x%s\n", c->r[R_AX].w, c->r[R_BX].w, c->r[R_CX].w,
            c->r[R_DX].w, c->flags & F_CF ? " CF" : "");
    const uint8_t *f = (ah == 0x4E || ah == 0x4F) && !(c->flags & F_CF) ? w16_dos_dta_ptr(c, 0x2B, 0) : 0;
    if (f)                                             // a find's answer, from the DTA
        fprintf(g_w16_trace, "  found \"%.13s\" attr %02x size %u\n", (const char *)f + 0x1E, f[0x15],
                (unsigned)(f[0x1A] | f[0x1B] << 8 | f[0x1C] << 16 | (unsigned)f[0x1D] << 24));
}
