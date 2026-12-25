// The report for a fault before idt_init(). See early_fault.h.
//
// Each part of it is a STEP, and a fault inside one moves on to the next:
// this early anything may be what is broken, and the log line must not be
// lost because the drawing failed. Out of steps, the machine resets.
#include "early_fault.h"
#include "bootstage.h"
#include "display.h"
#include "font_ttf.h"
#include "idt.h"
#include "kappend.h"
#include "kfmt.h"
#include "klog.h"
#include "ksyms.h"
#include "kversion.h"
#include "multiboot.h"
#include "paging.h"
#include "panic.h"
#include "panic_store.h"
#include "power.h"
#include "reloc.h"
#include "serial.h"
#include "string.h"

// The frame's words, as isr.asm lays them out.
enum { F_RAX = 14, F_VECTOR = 15, F_ERROR, F_RIP, F_CS, F_FLAGS, F_RSP };

static const char *g_doing = "starting the kernel";
static int g_serial_up;
static uint64_t *g_regs;      // the FIRST fault's
static uint64_t g_cr2;

void early_fault_point(const char *key, const char *doing) {
    g_doing = doing;
    g_serial_up = k_strcmp(key, "reloc") && k_strcmp(key, "copied");   // kernel_main() starts with serial_init()
    char v[16];
    if (multiboot_cmdline_value("earlycrash=", v, sizeof v) && !k_strcmp(v, key))
        *(volatile uint32_t *)(uintptr_t)0x7FFFFFF000ULL = 1;   // PML4[0]'s last page: never mapped
}

// ---- the screen -------------------------------------------------------
//
// Straight onto the framebuffer: gfx.c wants an allocator, and may be
// what faulted.

#define COL_BACK  0x171C28u
#define COL_BAND  0xA3262Eu
#define COL_TEXT  0xFFFFFFu
#define COL_DIM   0xB4BCCCu

static struct {
    uint8_t *px;
    uint32_t pitch, w, h, bytes;
    int scale;
    int x, y;                      // the next line's
    int count_y;                   // the countdown's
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

__attribute__((format(printf, 2, 3)))
static void textf(uint32_t fg, const char *fmt, ...) {
    char line[200];
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    k_vsnprintf(line, sizeof line, fmt, ap);
    __builtin_va_end(ap);
    text(line, fg, COL_BACK);
}

static void gap(void) { scr.y += scr.font->h * scr.scale / 2; }

static const struct font_ttf_variant *font(int size) { return &font_ttf_variants[size]; }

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

static void step_screen(void) {
    if (!screen_open()) return;
    uint32_t h = scr.h / (uint32_t)scr.scale;
    int body = h >= 1000 ? FONT_SIZE_18 : h >= 700 ? FONT_SIZE_16 : FONT_SIZE_12;
    scr.x = (int)scr.w / 20;

    fill(0, 0, scr.w, scr.h, COL_BACK);
    scr.font = font(FONT_SIZE_24);
    int band = scr.font->h * scr.scale * 2;
    fill(0, 0, scr.w, (uint32_t)band, COL_BAND);
    scr.y = (band - scr.font->h * scr.scale) / 2;
    text("SaunaOS could not start", COL_TEXT, COL_BAND);

    scr.font = font(body);
    scr.y = band;
    gap();
    textf(COL_TEXT, "The kernel stopped while %s.", g_doing);
    gap();
    const uint64_t *r = g_regs;
    char nm[96];
    name_of(nm, sizeof nm, r[F_RIP]);
    if (r[F_VECTOR] == 14)
        textf(COL_TEXT, "%s at address 0x%lx", idt_exception_name(r[F_VECTOR]), g_cr2);
    else
        textf(COL_TEXT, "%s", idt_exception_name(r[F_VECTOR]));
    textf(COL_TEXT, "in %s", nm);
    uint64_t at[5];
    int n = idt_stack_candidates(r[F_RSP], at, 5);
    for (int i = 0; i < n; i++) {
        name_of(nm, sizeof nm, at[i]);
        textf(COL_DIM, "   %s %s", i ? "     " : "from ", nm);
    }
    gap();
    textf(COL_DIM, "RIP %lx  link-time %lx  error %lx", r[F_RIP], r[F_RIP] - kernel_reloc_delta(), r[F_ERROR]);
    static const char *const names[] = { "RAX", "RBX", "RCX", "RDX", "RSI", "RDI", "RBP", "R8" };
    for (int i = 0; i < 8; i += 2)
        textf(COL_DIM, "%s %016lx  %s %016lx", names[i], r[F_RAX - i], names[i + 1], r[F_RAX - i - 1]);
    textf(COL_DIM, "%s", kversion_banner());
    gap();
    text(panic_store_usable()
         ? "Take a photo of this screen. If the report survives the restart, `crashlog --panics` shows it."
         : "Take a photo of this screen: this report is not kept.", COL_TEXT, COL_BACK);
    scr.count_y = scr.y;
    display_flush(0, 0, (int)scr.w, (int)scr.h);
}

int early_fault_countdown(int secs_left) {
    if (!scr.count_y) return 0;
    int lh = scr.font->h * scr.scale * 5 / 4;
    fill(0, (uint32_t)scr.count_y, scr.w, (uint32_t)(scr.count_y + lh), COL_BACK);
    scr.y = scr.count_y;
    if (secs_left > 0)
        textf(COL_TEXT, "Restarting in %d s. To keep this screen, add panic=0 to the boot line in GRUB.", secs_left);
    else
        textf(COL_TEXT, secs_left ? "Restarting." : "Stopped here (panic=0). Switch the computer off and on to restart.");
    display_flush(0, scr.count_y, (int)scr.w, (int)scr.h - scr.count_y);
    return 1;
}

// ---- the report -------------------------------------------------------

static void step_log(void) {
    if (!g_serial_up) {
        serial_init();
        klog_write(kversion_banner());
        klog_write("\n");
    }
    const uint64_t *r = g_regs;
    klog_printf(KLOG_CRIT "PANIC: %s before the fault handlers were up, while %s\n",
                idt_exception_name(r[F_VECTOR]), g_doing);
    klog_printf(KLOG_CRIT "  RIP=0x%lx error_code=0x%lx CR2=0x%lx\n", r[F_RIP], r[F_ERROR], g_cr2);
    klog_printf(KLOG_CRIT "  RAX=%lx RBX=%lx RCX=%lx RDX=%lx\n", r[14], r[13], r[12], r[11]);
    klog_printf(KLOG_CRIT "  RSI=%lx RDI=%lx RBP=%lx RSP=%lx\n", r[10], r[9], r[8], r[F_RSP]);
}

static void step_context(void) { idt_report_frame(g_regs); }

// pmm_init() finds the store; before it, nobody has.
static void step_store(void) {
    if (!boot_subsystem_is_up(BOOT_SUB_PMM) && !panic_store_usable()) panic_store_probe();
}

static void (*const STEPS[])(void) = {
    step_log, step_context, step_store, step_screen, panic_finish,
};
#define STEP_COUNT ((int)(sizeof STEPS / sizeof STEPS[0]))

void early_fault(uint64_t *regs) {
    static volatile int step;
    if (regs[F_VECTOR] == 2) return;   // an NMI says nothing about this boot
    if (!g_regs) {
        g_regs = regs;
        klog_set_console_echo(0);   // the console may be what broke
        __asm__ volatile ("mov %%cr2, %0" : "=r"(g_cr2));
    } else if (step > 1) {
        klog_printf(KLOG_CRIT "  (report step %d faulted too: vector %lu at 0x%lx)\n",
                    step, regs[F_VECTOR], regs[F_RIP]);
    }
    while (step < STEP_COUNT) {
        int s = step;
        step = s + 1;
        STEPS[s]();
    }
    power_reset_hardware();
}
