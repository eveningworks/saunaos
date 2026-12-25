// The report for a fault before idt_init(). See early_fault.h.
//
// Each part of it is a STEP, and a fault inside one moves on to the next:
// this early anything may be what is broken, and the log line must not be
// lost because the drawing failed. Out of steps, the machine resets.
#include "early_fault.h"
#include "bootstage.h"
#include "fail_screen.h"
#include "idt.h"
#include "kfmt.h"
#include "klog.h"
#include "kversion.h"
#include "multiboot.h"
#include "panic.h"
#include "panic_store.h"
#include "power.h"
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

static void step_screen(void) {
    if (!fail_screen_open("SaunaOS could not start", FAIL_BAND_RED)) return;
    const uint64_t *r = g_regs;
    fail_screen_line(FAIL_TEXT, "The kernel stopped while %s.", g_doing);
    fail_screen_gap();
    if (r[F_VECTOR] == 14)
        fail_screen_line(FAIL_TEXT, "%s at address 0x%lx", idt_exception_name(r[F_VECTOR]), g_cr2);
    else
        fail_screen_line(FAIL_TEXT, "%s", idt_exception_name(r[F_VECTOR]));
    fail_screen_where(r[F_RIP], r[F_RSP], 5);
    fail_screen_gap();
    fail_screen_regs(r);
    fail_screen_line(FAIL_DIM, "%s", kversion_banner());
    fail_screen_gap();
    fail_screen_line(FAIL_TEXT, "%s", panic_store_usable()
         ? "Take a photo of this screen. If the report survives the restart, `crashlog --panics` shows it."
         : "Take a photo of this screen: this report is not kept.");
    fail_screen_done("To keep this screen, add panic=0 to the boot line in GRUB.");
}

static void step_finish(void) { panic_finish(0); }

static void (*const STEPS[])(void) = {
    step_log, step_context, step_store, step_screen, step_finish,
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
