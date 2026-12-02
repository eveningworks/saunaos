// bios16.c -- the PC BIOS a DOS program finds (dos16.h): the vector table,
// the BIOS data area, and the services DOS's console and a text program use.
//
// Every vector starts out pointing at its own stub in the BIOS segment,
// `C4 C4 01 nn CF` -- BOP INT nn, then IRET -- so a program can read a vector,
// replace it, and chain to the old one, and the chain still ends in C here
// (NTVDM's shape). A service returns its flags into the FLAGS word the INT
// pushed (bios16_ret_flag()), since the stub's IRET restores those.
#include "dos16.h"

#include <stdio.h>
#include <string.h>

#define STUB_OFF 0x0100u            // F000:0100 + n*5: vector n's stub
#define CPM_OFF  0x0080u            // F000:0080: the CP/M entry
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
    for (unsigned i = 0; i < DOS16_COLS * DOS16_ROWS; i++) {
        d->mem[DOS16_TEXT_SEG * 16u + i * 2] = ' ';
        d->mem[DOS16_TEXT_SEG * 16u + i * 2 + 1] = 0x07;
    }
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

// The screen one line up, the new bottom line blank in `attr` (INT 10h 06h's shape for the whole screen).
static void scroll_up(struct dos16 *d, uint8_t attr) {
    memmove(cell(d, 0, 0), cell(d, 1, 0), (DOS16_ROWS - 1) * DOS16_COLS * 2);
    for (unsigned c = 0; c < DOS16_COLS; c++) {
        cell(d, DOS16_ROWS - 1, c)[0] = ' ';
        cell(d, DOS16_ROWS - 1, c)[1] = attr;
    }
}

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

// --- the services -----------------------------------------------------------

static int not_implemented(struct dos16 *d, uint8_t n) {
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
        if ((al & 0x7F) != 3 && (al & 0x7F) != 2) return not_implemented(d, 0x10);
        d->mem[BDA(0x49)] = al & 0x7F;
        if (!(al & 0x80))
            for (unsigned i = 0; i < DOS16_COLS * DOS16_ROWS; i++) { cell(d, 0, i)[0] = ' '; cell(d, 0, i)[1] = 0x07; }
        cursor_set(d, 0, 0);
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
        return not_implemented(d, 0x10);
    }
}

static int int11(struct dos16 *d) { d->cpu.r[R_AX].w = rd16(d, BDA(0x10)); return 0; }
static int int12(struct dos16 *d) { d->cpu.r[R_AX].w = rd16(d, BDA(0x13)); return 0; }
static int int20(struct dos16 *d) { dos16_exit(d, 0); return 0; }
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
    [0x08] = nothing, [0x09] = nothing, [0x0A] = nothing, [0x0B] = nothing,
    [0x0C] = nothing, [0x0D] = nothing, [0x0E] = nothing, [0x0F] = nothing,
    [0x10] = int10, [0x11] = int11, [0x12] = int12,
    [0x1B] = nothing, [0x1C] = nothing,
    [0x20] = int20, [0x21] = dos16_int21, [0x23] = nothing, [0x24] = int24,
    [0x28] = nothing, [0x2F] = nothing, [0x33] = nothing,
    [0x70] = nothing, [0x71] = nothing, [0x72] = nothing, [0x73] = nothing,
    [0x74] = nothing, [0x75] = nothing, [0x76] = nothing, [0x77] = nothing,
};

int bios16_int(struct dos16 *d, uint8_t n) {
    if (!g_vec[n]) return not_implemented(d, n);
    return g_vec[n](d);
}
