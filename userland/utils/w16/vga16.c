// vga16.c -- the VGA's picture as pixels (dos16.h), from a snapshot of the
// card (vgacard16.c): what its attribute controller and character
// generator made of text, and the DAC of a graphics mode's indices.
//
// Text: the glyphs are plane 2's (the snapshot's two character maps), each
// cell as many lines high as the CRTC says -- 25 rows of 16, 28 of 14, 50 of
// 8 in the same 400 lines. A cell is 9 dots wide -- the font's 8, and a ninth
// that repeats the eighth for the line-drawing characters C0h-DFh (the "line
// graphics" bit, on in mode 3) and is blank for the rest -- so box lines join
// and letters keep their gap. An 8-dot mode is 640 dots wide, which a monitor
// spread over the same width: drawn here as 9 too, every ninth dot repeating
// the eighth, so a program's character graphics join. A 40-column mode's dots
// are twice as wide. Attribute bit 7 blinks the character, or is a bright
// background once a program has turned blinking off (INT 10h 1003h, the mode
// control's bit 3); bit 3 picks map A over map B.
#include "dos16.h"

#include <string.h>

void vga16_render_text(const struct dos16_screen *s, unsigned frame, int cursor_on, uint32_t *px) {
    int text_on = !(frame & 16), cols = s->cols == 40 ? 40 : DOS16_COLS, dw = cols == 40 ? 2 : 1, h = s->char_h;
    // The cursor: scan lines start..end of its cell; bit 5 of the start, or a start past the end, hides it.
    int cs = s->cur_start & 0x1F, ce = s->cur_end & 0x1F;
    int show_cursor = cursor_on && !(s->cur_start & 0x20) && cs <= ce && cs < h;
    for (int r = 0; r < s->rows; r++)
        for (int c = 0; c < cols; c++) {
            uint8_t ch = s->cells[(r * cols + c) * 2], at = s->cells[(r * cols + c) * 2 + 1];
            uint32_t fg = s->pal[at & 15], bg = s->pal[s->blink ? at >> 4 & 7 : at >> 4];
            if (s->blink && (at & 0x80) && !text_on) fg = bg;
            const uint8_t *g = s->font[at >> 3 & 1] + ch * 32;
            int ninth = s->dot8 || (s->line_gfx && ch >= 0xC0 && ch <= 0xDF);
            int cur = show_cursor && r == s->row && c == s->col;
            for (int y = 0; y < h; y++) {
                uint32_t *o = px + (r * h + y) * DOS16_PIX_W + c * 9 * dw;
                int in_cur = cur && y >= cs && y <= ce;      // the cursor: every dot, in the cell's colour
                uint8_t bits = in_cur ? 0xFF : g[y];
                uint32_t ink = in_cur ? s->pal[at & 15] : fg;
                for (int x = 0; x < 9; x++) {
                    int on = x < 8 ? bits >> (7 - x) & 1 : in_cur || (ninth && (bits & 1));
                    for (int k = 0; k < dw; k++) o[x * dw + k] = on ? ink : bg;
                }
            }
        }
    // Below the last row (28 rows of 14 leave 8 lines): the border's black.
    if (s->rows * h < DOS16_PIX_H)
        memset(px + s->rows * h * DOS16_PIX_W, 0, (size_t)(DOS16_PIX_H - s->rows * h) * DOS16_PIX_W * sizeof *px);
}

void vga16_render_gfx(const struct dos16_screen *s, uint32_t *px) {
    unsigned n = (unsigned)s->w * s->h;
    if (s->gfx == 2) memcpy(px, s->rgb, n * sizeof *px);    // direct colour: the pixels are the colours
    else for (unsigned i = 0; i < n; i++) px[i] = s->pal[s->idx[i]];
}
