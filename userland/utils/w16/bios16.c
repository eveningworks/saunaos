// bios16.c -- the PC BIOS a DOS program finds (dos16.h): the vector table,
// the BIOS data area, and the services DOS's console and a text program use.
//
// Every vector starts out pointing at its own stub in the BIOS segment,
// `C4 C4 01 nn CF` -- BOP INT nn, then IRET -- so a program can read a vector,
// replace it, and chain to the old one, and the chain still ends in C here
// (NTVDM's shape). The timer's INT 8 alone is longer guest code around its
// BOP, so the INT 1Ch it calls is the program's to hook. A service returns its flags into the FLAGS word the INT
// pushed (bios16_ret_flag()), since the stub's IRET restores those.
#include "dos16.h"

#include <stdio.h>
#include <string.h>

#define STUB_OFF 0x0100u            // F000:0100 + n*5: vector n's stub
#define CPM_OFF  0x0080u            // F000:0080: the CP/M entry
#define INT08_OFF 0x0700u           // F000:0700: the timer's handler, in guest code (bios16_init())
#define FONT_OFF 0xA000u            // F000:A000: the 8x16 font, where INT 10h 1130h points
#define BDA(o)   (DOS16_BDA_SEG * 16u + (o))

static uint8_t *lin(struct dos16 *d, uint32_t a) { return d->mem + a; }
static uint16_t rd16(struct dos16 *d, uint32_t a) { return (uint16_t)(d->mem[a] | d->mem[a + 1] << 8); }
static void wr16(struct dos16 *d, uint32_t a, uint16_t v) {
    d->mem[a] = (uint8_t)v;
    d->mem[a + 1] = (uint8_t)(v >> 8);
}

void bios16_init(struct dos16 *d) {
    uint8_t *bios = lin(d, DOS16_BIOS_SEG * 16u);
    for (unsigned n = 0; n < 256; n++) {
        uint8_t *s = bios + STUB_OFF + n * 5;
        s[0] = 0xC4; s[1] = 0xC4; s[2] = DOS16_BOP_INT; s[3] = (uint8_t)n; s[4] = 0xCF;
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
    memcpy(bios + FONT_OFF, vga16_font, sizeof vga16_font);
    uint8_t *cpm = bios + CPM_OFF;
    cpm[0] = 0xC4; cpm[1] = 0xC4; cpm[2] = DOS16_BOP_CPM;
    bios[0xFFFE] = 0xFC;                           // the model byte: an AT
    memcpy(bios + 0xFFF5, "12/02/26", 8);          // the ROM's date, where programs look for it

    memset(lin(d, BDA(0)), 0, 0x100);
    wr16(d, BDA(0x10), 0x0022);                    // equipment: an x87, 80x25 colour, no floppy drive
    wr16(d, BDA(0x13), 640);                       // conventional memory, KiB
    d->mem[BDA(0x49)] = 3;                         // video mode
    wr16(d, BDA(0x4A), DOS16_COLS);
    wr16(d, BDA(0x4C), DOS16_COLS * DOS16_ROWS * 2);   // page size
    wr16(d, BDA(0x60), 0x0D0E);                    // cursor scan lines 13-14 of 16: VGA's underline
    wr16(d, BDA(0x63), 0x03D4);                    // the CRTC's port
    d->mem[BDA(0x84)] = DOS16_ROWS - 1;
    wr16(d, BDA(0x85), 16);                        // character height
    d->mem[BDA(0x87)] = 0x60;                      // EGA/VGA: 256 KiB, active
    d->mem[BDA(0x88)] = 0x09;                      // its switches: a colour display
    d->mem[BDA(0x89)] = 0x11;                      // VGA: 400 lines, palette loading on
    d->mem[BDA(0x65)] = 0x29;                      // mode 3's CGA mode register: text, 80 columns, blink
    // The tick count since midnight, as the BIOS read it from the CMOS clock at boot.
    {
        int h = (pc16_cmos(4) >> 4) * 10 + (pc16_cmos(4) & 15), m = (pc16_cmos(2) >> 4) * 10 + (pc16_cmos(2) & 15),
            sec = (pc16_cmos(0) >> 4) * 10 + (pc16_cmos(0) & 15);
        uint32_t t = (uint32_t)((uint64_t)(h * 3600 + m * 60 + sec) * 1193182u / 65536u);
        wr16(d, BDA(0x6C), (uint16_t)t);
        wr16(d, BDA(0x6E), (uint16_t)(t >> 16));
    }
    kbd16_init(d);
    for (unsigned i = 0; i < DOS16_COLS * DOS16_ROWS; i++) {
        d->mem[DOS16_TEXT_SEG * 16u + i * 2] = ' ';
        d->mem[DOS16_TEXT_SEG * 16u + i * 2 + 1] = 0x07;
    }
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

// --- the text screen ------------------------------------------------------

static uint8_t *cell(struct dos16 *d, unsigned row, unsigned col) {
    return lin(d, DOS16_TEXT_SEG * 16u + (row * DOS16_COLS + col) * 2);
}

static void cursor_get(struct dos16 *d, unsigned *row, unsigned *col) {
    *col = d->mem[BDA(0x50)];
    *row = d->mem[BDA(0x51)];
    if (*col >= DOS16_COLS) *col = DOS16_COLS - 1;
    if (*row >= DOS16_ROWS) *row = DOS16_ROWS - 1;
}

static void cursor_set(struct dos16 *d, unsigned row, unsigned col) {
    d->mem[BDA(0x50)] = (uint8_t)col;
    d->mem[BDA(0x51)] = (uint8_t)row;
}

void bios16_cursor_get(struct dos16 *d, unsigned *row, unsigned *col) { cursor_get(d, row, col); }
void bios16_cursor_set(struct dos16 *d, unsigned row, unsigned col) { cursor_set(d, row, col); }

// INT 10h 06h/07h: the window from (top, left) to (bottom, right) scrolled up (dir 1) or down (-1)
// by n lines, those uncovered blank in `attr`; n 0 (or past its height) blanks it all.
static void scroll(struct dos16 *d, unsigned top, unsigned left, unsigned bottom, unsigned right, unsigned n,
                   int dir, uint8_t attr) {
    if (right >= DOS16_COLS) right = DOS16_COLS - 1;
    if (bottom >= DOS16_ROWS) bottom = DOS16_ROWS - 1;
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

static void scroll_up(struct dos16 *d, uint8_t attr) { scroll(d, 0, 0, DOS16_ROWS - 1, DOS16_COLS - 1, 1, 1, attr); }

// The IBM BIOS's teletype: BEL, BS, LF and CR act, anything else is drawn with the attribute already
// in its cell, and a line fed past the bottom scrolls with the attribute under the cursor.
void bios16_tty(struct dos16 *d, uint8_t ch) {
    unsigned row, col;
    cursor_get(d, &row, &col);
    switch (ch) {
    case 7: return;                                 // BEL: the speaker is stage 3's
    case 8: if (col) col--; break;
    case 10: row++; break;
    case 13: col = 0; break;
    default:
        cell(d, row, col)[0] = ch;
        if (++col == DOS16_COLS) { col = 0; row++; }
    }
    if (row == DOS16_ROWS) {
        scroll_up(d, cell(d, DOS16_ROWS - 1, col)[1]);
        row = DOS16_ROWS - 1;
    }
    cursor_set(d, row, col);
}

void bios16_cls(struct dos16 *d) {
    scroll(d, 0, 0, DOS16_ROWS - 1, DOS16_COLS - 1, 0, 1, 0x07);
    cursor_set(d, 0, 0);
}

// --- the services -----------------------------------------------------------

int bios16_not_implemented(struct dos16 *d, uint8_t n) {
    char why[64];
    snprintf(why, sizeof why, "INT %02Xh function %02Xh is not implemented", n, d->cpu.r[R_AX].w >> 8);
    cpu16_set_fault(&d->cpu, FAULT_INT, why);
    return -1;
}

static int int10(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint8_t ah = (uint8_t)(c->r[R_AX].w >> 8), al = (uint8_t)c->r[R_AX].w;
    unsigned row, col;
    switch (ah) {
    case 0x00:                                      // set mode: text mode 3 (and 2, its grey twin) only
        if ((al & 0x7F) != 3 && (al & 0x7F) != 2) return bios16_not_implemented(d, 0x10);
        d->mem[BDA(0x49)] = al & 0x7F;
        if (!(al & 0x80))
            for (unsigned i = 0; i < DOS16_COLS * DOS16_ROWS; i++) { cell(d, 0, i)[0] = ' '; cell(d, 0, i)[1] = 0x07; }
        cursor_set(d, 0, 0);
        return 0;
    case 0x01:                                      // the cursor's scan lines
        wr16(d, BDA(0x60), c->r[R_CX].w);
        return 0;
    case 0x05:                                      // the page shown: one page here, as an MDA had
        return 0;
    case 0x06: case 0x07:
        scroll(d, c->r[R_CX].w >> 8, c->r[R_CX].w & 0xFF, c->r[R_DX].w >> 8, c->r[R_DX].w & 0xFF, al,
               ah == 0x06 ? 1 : -1, (uint8_t)(c->r[R_BX].w >> 8));
        return 0;
    case 0x08:                                      // the character and attribute at the cursor
        cursor_get(d, &row, &col);
        c->r[R_AX].w = (uint16_t)(cell(d, row, col)[1] << 8 | cell(d, row, col)[0]);
        return 0;
    case 0x09: case 0x0A: {                         // AL CX times from the cursor (09h in BL's attribute); it stays put
        cursor_get(d, &row, &col);
        unsigned at = row * DOS16_COLS + col;
        for (unsigned i = 0; i < c->r[R_CX].w && at + i < DOS16_COLS * DOS16_ROWS; i++) {
            cell(d, 0, at + i)[0] = al;
            if (ah == 0x09) cell(d, 0, at + i)[1] = (uint8_t)c->r[R_BX].w;
        }
        return 0;
    }
    case 0x0B:                                      // the CGA's palette: graphics are stage 2's
        return 0;
    case 0x10:                                      // the palette and the DAC: 03h is blinking or bright backgrounds
        if (al == 0x03) d->mem[BDA(0x65)] = (uint8_t)((d->mem[BDA(0x65)] & ~0x20) | ((c->r[R_BX].w & 1) << 5));
        return 0;
    case 0x11:                                      // fonts: 1130h says which, the rest keep the VGA's
        if (al == 0x30) {
            c->r[R_CX].w = 16;
            c->r[R_DX].w = (uint16_t)((c->r[R_DX].w & 0xFF00) | (DOS16_ROWS - 1));
            c->sreg[S_ES] = DOS16_BIOS_SEG;
            c->r[R_BP].w = FONT_OFF;
        }
        return 0;
    case 0x12:
        if ((c->r[R_BX].w & 0xFF) == 0x10) {        // EGA information: colour, 256 KiB, its switches
            c->r[R_BX].w = 0x0003;
            c->r[R_CX].w = 0x0009;
        }
        return 0;
    case 0x13: {                                    // a string: ES:BP, CX characters (AL bit 1: with attributes)
        unsigned r0 = c->r[R_DX].w >> 8, c0 = c->r[R_DX].w & 0xFF, keep_row, keep_col;
        cursor_get(d, &keep_row, &keep_col);
        cursor_set(d, r0 < DOS16_ROWS ? r0 : DOS16_ROWS - 1, c0 < DOS16_COLS ? c0 : DOS16_COLS - 1);
        int attrs = (al & 2) != 0;
        for (unsigned i = 0; i < c->r[R_CX].w; i++) {
            const uint8_t *p = cpu16_ptr(c, c->sreg[S_ES], (uint16_t)(c->r[R_BP].w + i * (attrs ? 2 : 1)), attrs ? 2 : 1, 0);
            if (!p) return -1;
            cursor_get(d, &row, &col);
            if (p[0] >= 32) cell(d, row, col)[1] = attrs ? p[1] : (uint8_t)c->r[R_BX].w;
            bios16_tty(d, p[0]);
        }
        if (!(al & 1)) cursor_set(d, keep_row, keep_col);
        return 0;
    }
    case 0x1A:                                      // the display combination: VGA with a colour display
        if (al == 0x00) {
            c->r[R_AX].w = (uint16_t)((c->r[R_AX].w & 0xFF00) | 0x1A);
            c->r[R_BX].w = 0x0008;
        }
        return 0;
    case 0x02:                                      // set the cursor (page 0 only)
        if (c->r[R_BX].w >> 8) return 0;
        cursor_set(d, (c->r[R_DX].w >> 8) < DOS16_ROWS ? c->r[R_DX].w >> 8 : DOS16_ROWS - 1,
                   (c->r[R_DX].w & 0xFF) < DOS16_COLS ? c->r[R_DX].w & 0xFF : DOS16_COLS - 1);
        return 0;
    case 0x03:                                      // the cursor and its shape
        cursor_get(d, &row, &col);
        c->r[R_DX].w = (uint16_t)(row << 8 | col);
        c->r[R_CX].w = rd16(d, BDA(0x60));
        return 0;
    case 0x0E:
        bios16_tty(d, al);
        return 0;
    case 0x0F:                                      // the mode, columns and page
        c->r[R_AX].w = (uint16_t)(DOS16_COLS << 8 | d->mem[BDA(0x49)]);
        c->r[R_BX].w &= 0x00FF;
        return 0;
    default:
        return bios16_not_implemented(d, 0x10);
    }
}

// The timer's tick (the IBM BIOS's INT 8 less its INT 1Ch and EOI, which the guest half does):
// 40:6C counts to a day's 1800B0h ticks, then 40:70 says midnight passed.
static int int08(struct dos16 *d) {
    uint32_t t = (uint32_t)rd16(d, BDA(0x6C)) | (uint32_t)rd16(d, BDA(0x6E)) << 16;
    if (++t >= 0x1800B0u) {
        t = 0;
        d->mem[BDA(0x70)] = 1;
    }
    wr16(d, BDA(0x6C), (uint16_t)t);
    wr16(d, BDA(0x6E), (uint16_t)(t >> 16));
    return 0;
}

static int int09(struct dos16 *d) { return kbd16_int09(d); }
static int int16(struct dos16 *d) { return kbd16_int16(d); }

// INT 15h, the AT's system services: none of the memory-moving or device ones, which a program
// asks for and copes without -- CF set, AH 86h, the BIOS's "not supported".
static int int15(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    switch (c->r[R_AX].w >> 8) {
    case 0x4F: bios16_ret_flag(d, F_CF, 1); return 0;           // the keyboard intercept: keep the key
    case 0x88: c->r[R_AX].w = 0; bios16_ret_flag(d, F_CF, 0); return 0;   // no extended memory
    default:
        c->r[R_AX].w = (uint16_t)(0x8600 | (c->r[R_AX].w & 0xFF));
        bios16_ret_flag(d, F_CF, 1);
        return 0;
    }
}

// INT 1Ah: the ticks from 40:6C (emulated time, as INT 8 counted them), the date and time from the
// CMOS clock in BCD; setting either is kept from SaunaOS's clock (CF clear, nothing changed).
static int int1a(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    switch (c->r[R_AX].w >> 8) {
    case 0x00:
        c->r[R_CX].w = rd16(d, BDA(0x6E));
        c->r[R_DX].w = rd16(d, BDA(0x6C));
        c->r[R_AX].w = (uint16_t)((c->r[R_AX].w & 0xFF00) | d->mem[BDA(0x70)]);
        d->mem[BDA(0x70)] = 0;
        return 0;
    case 0x01:
        wr16(d, BDA(0x6C), c->r[R_DX].w);
        wr16(d, BDA(0x6E), c->r[R_CX].w);
        d->mem[BDA(0x70)] = 0;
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
    default:
        bios16_ret_flag(d, F_CF, 1);                 // the PCI BIOS and the rest: not here
        return 0;
    }
}

static int int11(struct dos16 *d) { d->cpu.r[R_AX].w = rd16(d, BDA(0x10)); return 0; }
static int int12(struct dos16 *d) { d->cpu.r[R_AX].w = rd16(d, BDA(0x13)); return 0; }
static int int20(struct dos16 *d) { dos16_terminate(d, 0, DOS16_END_NORMAL); return 0; }
static int nothing(struct dos16 *d) { (void)d; return 0; }
// INT 0 that nothing hooked: a divide error stops the program, named (DOS printed "Divide overflow" and
// ended it). Not FAULT_DE, which real mode would deliver through INT 0 again (cpu16_run_for()).
static int int00(struct dos16 *d) {
    cpu16_set_fault(&d->cpu, FAULT_INT, "divide error, and the program did not hook INT 0");
    return -1;
}
// INT 24h, the critical-error handler nobody installed: fail the call.
static int int24(struct dos16 *d) { d->cpu.r[R_AX].w = (uint16_t)((d->cpu.r[R_AX].w & 0xFF00) | 3); return 0; }

// The vectors with a service. The hardware's and the hooks a program is told to chain to (the
// timer tick 1Ch, idle 28h, the multiplexer 2Fh -- nothing installed answers, AL stays 00h --
// and the mouse driver 33h, absent: AX stays 0000h) just return; everything else stops the
// program, naming the call, rather than guessing at an answer.
static int (*const g_vec[256])(struct dos16 *) = {
    [0x00] = int00,
    [0x08] = int08, [0x09] = int09, [0x0A] = nothing, [0x0B] = nothing,
    [0x0C] = nothing, [0x0D] = nothing, [0x0E] = nothing, [0x0F] = nothing,
    [0x10] = int10, [0x11] = int11, [0x12] = int12, [0x15] = int15, [0x16] = int16, [0x1A] = int1a,
    [0x1B] = dos16_int1b, [0x1C] = nothing,
    [0x20] = int20, [0x21] = dos16_int21, [0x23] = nothing, [0x24] = int24,
    [0x28] = nothing, [0x2F] = nothing, [0x33] = nothing,
    [0x70] = nothing, [0x71] = nothing, [0x72] = nothing, [0x73] = nothing,
    [0x74] = nothing, [0x75] = nothing, [0x76] = nothing, [0x77] = nothing,
};

int bios16_int(struct dos16 *d, uint8_t n) {
    if (!g_vec[n]) return bios16_not_implemented(d, n);
    return g_vec[n](d);
}
