// The full screen a failure gets. See fail_screen.h.
#include "fail_screen.h"
#include "display.h"
#include "font_ttf.h"
#include "idt.h"
#include "kfmt.h"
#include "ksyms.h"
#include "multiboot.h"
#include "paging.h"
#include "reloc.h"

#define BACK 0x171C28u

static struct {
    uint8_t *px;
    uint32_t pitch, w, h, bytes;
    int scale;
    int x, y;                      // the next line's
    int count_y;                   // the countdown's; 0 until fail_screen_done()
    const char *hint;
    const struct font_ttf_variant *font;
} scr;

static void fill(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, uint32_t c) {
    if (x1 > scr.w) x1 = scr.w;
    if (y1 > scr.h) y1 = scr.h;
    for (uint32_t y = y0; y < y1; y++) {
        uint8_t *p = scr.px + (uint64_t)y * scr.pitch + (uint64_t)x0 * scr.bytes;
        for (uint32_t x = x0; x < x1; x++, p += scr.bytes) {
            if (scr.bytes == 4) { *(volatile uint32_t *)p = c; continue; }
            p[0] = (uint8_t)c; p[1] = (uint8_t)(c >> 8); p[2] = (uint8_t)(c >> 16);
        }
    }
}

static uint32_t mix(uint32_t bg, uint32_t fg, uint32_t a) {
    uint32_t out = 0;
    for (int s = 0; s <= 16; s += 8)
        out |= ((((bg >> s) & 0xFF) * (255 - a) + ((fg >> s) & 0xFF) * a) / 255) << s;
    return out;
}

static void glyph(int x, int y, char ch, uint32_t fg, uint32_t bg) {
    const struct font_ttf_variant *f = scr.font;
    int slot = font_ttf_slot((unsigned char)ch);
    if (slot < 0) slot = font_ttf_slot('?');
    const unsigned char *a = f->glyphs + slot * f->w * f->h;
    int s = scr.scale;
    for (int r = 0; r < f->h; r++)
        for (int c = 0; c < f->w; c++, a++)
            if (*a) fill((uint32_t)(x + c * s), (uint32_t)(y + r * s),
                         (uint32_t)(x + (c + 1) * s), (uint32_t)(y + (r + 1) * s), mix(bg, fg, *a));
}

// One paragraph from scr.x, wrapped at spaces to the screen's width.
static void text(const char *s, uint32_t fg, uint32_t bg) {
    int cw = scr.font->w * scr.scale, lh = scr.font->h * scr.scale * 5 / 4;
    int cols = ((int)scr.w - 2 * scr.x) / cw;
    if (cols < 1) return;
    while (*s && scr.y + lh <= (int)scr.h) {
        int n = 0, cut = 0;
        while (s[n] && n < cols) { if (s[n] == ' ') cut = n; n++; }
        if (s[n] && s[n] != ' ' && cut) n = cut;
        for (int i = 0; i < n; i++) glyph(scr.x + i * cw, scr.y, s[i], fg, bg);
        scr.y += lh;
        s += n;
        while (*s == ' ') s++;
    }
}

void fail_screen_line(uint32_t colour, const char *fmt, ...) {
    if (!scr.px) return;
    char line[256];
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    k_vsnprintf(line, sizeof line, fmt, ap);
    __builtin_va_end(ap);
    text(line, colour, BACK);
}

void fail_screen_label(uint32_t colour, const char *label, const char *s) {
    if (!scr.px) return;
    int y = scr.y;
    fail_screen_line(FAIL_TEXT, "%s%s", label, s);
    for (int i = 0; label[i]; i++) glyph(scr.x + i * scr.font->w * scr.scale, y, label[i], colour, BACK);
}

// Its text is on the lines' own columns, so a reader of the screen
// (tools/lib/fail_screen.py) steps through it as through them.
void fail_screen_row(uint32_t bar, int number, const char *label, const char *note) {
    if (!scr.px) return;
    int cw = scr.font->w * scr.scale, gh = scr.font->h * scr.scale, tall = gh * 3 / 2;
    int cols = ((int)scr.w - 2 * scr.x) / cw, y = scr.y + (tall - gh) / 2;
    char line[128];
    k_snprintf(line, sizeof line, "%d  %s%s%s", number, label, note ? "  " : "", note ? note : "");
    uint32_t bg = bar ? bar : BACK;
    fill((uint32_t)(scr.x - cw), (uint32_t)scr.y, (uint32_t)(scr.x + (cols < 84 ? cols + 1 : 84) * cw),
         (uint32_t)(scr.y + tall), bg);
    for (int i = 0; line[i] && i < cols; i++)
        glyph(scr.x + i * cw, y, line[i], i || bar ? FAIL_TEXT : FAIL_DIM, bg);
    scr.y += tall;
}

int fail_screen_y(int y) {
    if (y >= 0) scr.y = y;
    return scr.y;
}

void fail_screen_show(void) {
    if (scr.px) display_flush(0, 0, (int)scr.w, (int)scr.h);
}

void fail_screen_gap(void) { if (scr.px) scr.y += scr.font->h * scr.scale / 2; }

static int screen_open(void) {
    struct display_surface s = { 0 };
    if (display_active()) {
        display_get_surface(&s);
    } else {
        struct framebuffer_info fb;
        if (!multiboot_get_framebuffer(&fb) || fb.type != 1) return 0;
        s.addr = fb.addr; s.pitch = fb.pitch; s.width = fb.width; s.height = fb.height; s.bpp = fb.bpp;
    }
    if (!s.addr || (s.bpp != 32 && s.bpp != 24)) return 0;
    uint8_t *px = (uint8_t *)(uintptr_t)paging_map_framebuffer(s.addr, (uint64_t)s.pitch * s.height);
    if (!px) return 0;
    scr.pitch = s.pitch; scr.w = s.width; scr.h = s.height; scr.bytes = s.bpp / 8u;
    scr.scale = scr.h >= 2000 ? 2 : 1;
    scr.px = px;
    return 1;
}

static void name_of(char *out, uint32_t cap, uint64_t addr) {
    uint32_t off = 0;
    const char *nm = ksyms_lookup(addr, &off);
    if (nm) k_snprintf(out, cap, "%s+0x%x", nm, off);
    else    k_snprintf(out, cap, "0x%lx", addr);
}

int fail_screen_open(const char *title, uint32_t band) {
    scr.count_y = 0;
    if (!screen_open()) { scr.px = 0; return 0; }
    uint32_t h = scr.h / (uint32_t)scr.scale;
    scr.x = (int)scr.w / 20;
    fill(0, 0, scr.w, scr.h, BACK);
    scr.font = &font_ttf_variants[FONT_SIZE_24];
    int tall = scr.font->h * scr.scale * 2;
    fill(0, 0, scr.w, (uint32_t)tall, band);
    scr.y = (tall - scr.font->h * scr.scale) / 2;
    text(title, FAIL_TEXT, band);
    scr.font = &font_ttf_variants[h >= 1000 ? FONT_SIZE_18 : h >= 700 ? FONT_SIZE_16 : FONT_SIZE_12];
    scr.y = tall;
    fail_screen_gap();
    return 1;
}

void fail_screen_where(uint64_t pc, uint64_t sp, int max) {
    char nm[96];
    name_of(nm, sizeof nm, pc);
    fail_screen_line(FAIL_TEXT, "in %s", nm);
    uint64_t at[8];
    int n = idt_stack_candidates(sp, at, 8);
    for (int i = 0, shown = 0; i < n && shown < max; i++) {
        if (at[i] - 1 == pc) continue;   // the return address named above
        name_of(nm, sizeof nm, at[i] - 1);   // the call, which may end its function
        fail_screen_line(FAIL_DIM, "   %s %s", shown++ ? "     " : "from ", nm);
    }
}

void fail_screen_regs(const uint64_t *r) {
    // isr.asm's frame: r[14] is RAX, down to r[0] = R15; r[16] the error
    // code, r[17] RIP, r[20] RSP.
    fail_screen_line(FAIL_DIM, "RIP %lx  link-time %lx  error %lx", r[17], r[17] - kernel_reloc_delta(), r[16]);
    fail_screen_line(FAIL_DIM, "RAX %016lx  RBX %016lx", r[14], r[13]);
    fail_screen_line(FAIL_DIM, "RCX %016lx  RDX %016lx", r[12], r[11]);
    fail_screen_line(FAIL_DIM, "RSI %016lx  RDI %016lx", r[10], r[9]);
    fail_screen_line(FAIL_DIM, "RBP %016lx  RSP %016lx", r[8], r[20]);
}

void fail_screen_done(const char *hint) {
    if (!scr.px) return;
    scr.hint = hint;
    scr.count_y = scr.y;
    fail_screen_show();
}

int fail_screen_countdown(int secs_left) {
    if (!scr.count_y) return 0;
    int lh = scr.font->h * scr.scale * 5 / 4;
    fill(0, (uint32_t)scr.count_y, scr.w, (uint32_t)(scr.count_y + lh), BACK);
    scr.y = scr.count_y;
    if (secs_left > 0)  fail_screen_line(FAIL_TEXT, "Restarting in %d s. %s", secs_left, scr.hint);
    else if (secs_left) fail_screen_line(FAIL_TEXT, "Restarting.");
    else fail_screen_line(FAIL_TEXT, "Stopped here (panic=0). Switch the computer off and on to restart.");
    display_flush(0, scr.count_y, (int)scr.w, (int)scr.h - scr.count_y);
    return 1;
}
