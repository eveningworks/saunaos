// vga16.c -- the VGA's text mode as pixels (dos16.h): what the card's
// attribute controller and character generator made of B800 in mode 3.
// Each cell is 9 dots wide: the font's 8, and a ninth that repeats the
// eighth for the line-drawing characters C0h-DFh (the "line graphics"
// bit, on in mode 3) and is blank for the rest -- so box lines join and
// letters keep their gap. Attribute bit 7 blinks the character (the
// default; it is not a bright background until a program asks).
#include "dos16.h"

static const uint32_t g_pal[16] = {
    0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
    0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF,
};

void vga16_render_text(const struct dos16_screen *s, unsigned frame, uint32_t *px) {
    int text_on = !(frame & 16), cursor_on = !(frame & 8);
    // The cursor: scan lines start..end of its cell; bit 5 of the start, or a start past the end, hides it.
    int cs = s->cur_start & 0x1F, ce = s->cur_end & 0x1F;
    int show_cursor = cursor_on && !(s->cur_start & 0x20) && cs <= ce && cs < 16;
    for (int r = 0; r < DOS16_ROWS; r++)
        for (int c = 0; c < DOS16_COLS; c++) {
            uint8_t ch = s->cells[(r * DOS16_COLS + c) * 2], at = s->cells[(r * DOS16_COLS + c) * 2 + 1];
            uint32_t fg = g_pal[at & 15], bg = g_pal[at >> 4 & 7];
            if ((at & 0x80) && !text_on) fg = bg;
            const uint8_t *g = vga16_font + ch * 16;
            int ninth = ch >= 0xC0 && ch <= 0xDF;
            int cur = show_cursor && r == s->row && c == s->col;
            for (int y = 0; y < 16; y++) {
                uint32_t *o = px + (r * 16 + y) * DOS16_PIX_W + c * 9;
                int in_cur = cur && y >= cs && y <= ce;      // the cursor: every dot, in the cell's colour
                uint8_t bits = in_cur ? 0xFF : g[y];
                uint32_t ink = in_cur ? g_pal[at & 15] : fg;
                for (int x = 0; x < 8; x++) o[x] = bits >> (7 - x) & 1 ? ink : bg;
                o[8] = in_cur || (ninth && (bits & 1)) ? ink : bg;
            }
        }
}
