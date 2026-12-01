// ACPI mode at boot, the SCI, and the one event it carries here: the
// FIXED power button (PM1's PWRBTN_STS). A press sends SIGPWR to init,
// which shuts the machine down in order -- logind's
// `HandlePowerKey=poweroff`, reached without an input layer between.
// With the AML interpreter, uACPI's fixed event takes the button once the
// namespace is up (uacpi_power.c); this handler keeps the LINE.
//
// THE OTHER EVENTS ARE MASKED, NOT IGNORED. The SCI is a level-triggered
// line: a status bit set behind a set enable holds it asserted, and a
// handler that does not clear it is an interrupt storm. Every GPE needs
// AML (`_Lxx`/`_Exx`, the embedded controller's `_Qxx`) to service, and
// only uACPI runs one (unless `acpi=noaml`; it enables the embedded
// controller's alone, uacpi_ec.c), so every GPE starts masked -- what
// Linux's acpi_hw_disable_all_gpes() does before it enables the ones it
// has handlers for -- and PM1_EN carries PWRBTN_EN alone.
//
// A CONTROL-METHOD button (FADT PWR_BUTTON set: a PNP0C0C device that
// raises a GPE and `Notify`s) is AML too, and is logged, not armed.
//
// AND A MACHINE WITH AN EMBEDDED CONTROLLER WHOSE FIRMWARE BOOTED IN
// LEGACY MODE STAYS THERE. Its EC reports through a GPE whose `_Qxx`
// nobody here can run, and MEASURED on the ASUS UX305FA: a session spent
// in ACPI mode needs two presses to start the machine again, even with
// S5 written the legacy way, where legacy mode throughout needs one
// (docs/decisions.md). Linux runs the EC's methods, and so does this
// kernel's AML interpreter (uacpi_ec.c, docs/design/aml-design.md stage 4b), which
// lifts the exception; with `acpi=noaml` such a machine keeps the firmware
// in charge and has no power button.
#include "acpi.h"
#include "acpi_internal.h"
#include "io.h"
#include "irq.h"
#include "klog.h"
#include "kfmt.h"
#include "signal.h"       // signal_send() -- safe from an interrupt for SIGPWR
#include "signal_abi.h"
#include "scheduler.h"    // scheduler_init_pid()
#include "uacpi_host.h"   // uacpi_host_sci_dispatch()

// PM1 status/enable bits (ACPI 6.4 tables 4.11 and 4.12). The status
// half is write-1-to-clear.
#define PM1_PWRBTN (1u << 8)

// The block is [STS][EN], each half PM1_EVT_LEN/2 bytes; both registers
// are 16 bits at the start of their half.
static uint16_t pm1_half(const struct acpi_state *s) {
    return s->pm1_evt_len >= 4 ? (uint16_t)(s->pm1_evt_len / 2) : 2;
}

static uint16_t pm1_sts(const struct acpi_state *s) {
    uint16_t v = inw((uint16_t)s->pm1a_evt);
    if (s->pm1b_evt) v |= inw((uint16_t)s->pm1b_evt);
    return v;
}

static void pm1_ack(const struct acpi_state *s, uint16_t bits) {
    outw((uint16_t)s->pm1a_evt, bits);
    if (s->pm1b_evt) outw((uint16_t)s->pm1b_evt, bits);
}

static void pm1_enable(const struct acpi_state *s, uint16_t bits) {
    outw((uint16_t)(s->pm1a_evt + pm1_half(s)), bits);
    if (s->pm1b_evt) outw((uint16_t)(s->pm1b_evt + pm1_half(s)), bits);
}

void acpi_power_button_pressed(const char *via) {
    struct acpi_state *s = acpi_state_mut();
    s->pwrbtn_presses++;
    int init = scheduler_init_pid();
    klog_printf("acpi: power button pressed (%s) -- SIGPWR to init (pid %d)\n", via, init);
    if (init <= 0 || !signal_send(init, SIGPWR))
        klog_write("acpi: no init to tell -- the press is dropped\n");
}

static volatile int g_press_noted;   // by uACPI's handler, under g_sci_lock

void acpi_power_button_note(void) {
    __atomic_store_n(&g_press_noted, 1, __ATOMIC_RELEASE);
}

// Set once uACPI's fixed-event handler owns the button (uacpi_power.c).
static volatile int g_button_uacpi;

void acpi_sci_button_to_uacpi(int to_uacpi) {
    struct acpi_state *s = acpi_state_mut();
    __atomic_store_n(&g_button_uacpi, to_uacpi, __ATOMIC_RELEASE);
    if (to_uacpi) __atomic_or_fetch(&s->flags, ACPI_F_PWRBTN_UACPI, __ATOMIC_RELEASE);
    else __atomic_and_fetch(&s->flags, ~(uint32_t)ACPI_F_PWRBTN_UACPI, __ATOMIC_RELEASE);
}

int acpi_sci_button_is_uacpi(void) {
    return __atomic_load_n(&g_button_uacpi, __ATOMIC_ACQUIRE);
}

int acpi_sci_button_enabled(void) {
    const struct acpi_state *s = acpi_get_state();
    if (!s->pm1a_evt) return 0;
    return (inw((uint16_t)(s->pm1a_evt + pm1_half(s))) & PM1_PWRBTN) != 0;
}

// A SHARED line, so a call with no PWRBTN_STS is somebody else's -- and
// with uACPI loaded, what is left is passed to its SCI handler, held in
// uacpi_glue.c: uACPI enables the global lock's fixed event at load, and
// a GBL_STS nobody clears holds this level-triggered line asserted. Its
// handler acts only on events uACPI itself enabled: PWRBTN once its
// fixed event owns the button, and until then never, because this acks
// it first.
static void sci_irq(uint64_t *regs) {
    (void)regs;
    struct acpi_state *s = acpi_state_mut();
    if (!__atomic_load_n(&g_button_uacpi, __ATOMIC_ACQUIRE) && (pm1_sts(s) & PM1_PWRBTN)) {
        pm1_ack(s, PM1_PWRBTN);
        acpi_power_button_pressed("the SCI");
    }
    uacpi_host_sci_dispatch();
    if (__atomic_exchange_n(&g_press_noted, 0, __ATOMIC_ACQ_REL))
        acpi_power_button_pressed("uACPI's fixed event");
}

// Set when the interpreter lifted the exception above: ACPI mode was entered
// on the promise that uacpi_ec.c would serve the embedded controller.
static int g_for_ec;

void acpi_sci_ec_unserved(const char *why) {
    struct acpi_state *s = acpi_state_mut();
    if (!g_for_ec) return;
    g_for_ec = 0;
    // Quiet first -- no fixed event, no GPE -- then back to the firmware.
    // The line is left unmasked: it may be shared, and with SCI_EN down
    // nothing raises it.
    pm1_enable(s, 0);
    pm1_ack(s, 0xFFFF);
    acpi_gpe_block_off(s->gpe0_blk, s->gpe0_len);
    acpi_gpe_block_off(s->gpe1_blk, s->gpe1_len);
    if (!acpi_leave_mode_line(s, 0)) {
        klog_printf("acpi: %s, and ACPI mode could not be handed back -- the embedded "
                    "controller's events are unserved this boot\n", why);
        return;
    }
    if (s->sci_int < IRQ_MAX) irq_unregister_handler((uint8_t)s->sci_int, sci_irq);
    acpi_sci_button_to_uacpi(0);   // no button left for either handler to own
    s->flags &= ~(uint32_t)ACPI_F_PWRBTN;
    s->flags |= ACPI_F_EC_LEGACY;
    klog_printf("acpi: %s -- back in legacy mode for the embedded controller, no power button\n", why);
}

void acpi_sci_rearm(void) {
    struct acpi_state *s = acpi_state_mut();
    if (!(s->flags & ACPI_F_PWRBTN)) return;
    pm1_ack(s, PM1_PWRBTN);
    pm1_enable(s, PM1_PWRBTN);
}

// An EC by its own table (ECDT) or its device's _HID in the AML -- read
// by byte scan, since this question is asked only without the namespace.
static int has_ec(void) {
    return acpi_find_table("ECDT") != 0 || acpi_tables_declare_ec();
}

void acpi_sci_init(void) {
    struct acpi_state *s = acpi_state_mut();
    if (!(s->flags & ACPI_F_FADT) || (s->flags & ACPI_F_HW_REDUCED) || !s->pm1a_evt) return;
    if (acpi_mode_word("legacy")) {
        klog_write("acpi: staying in legacy mode (acpimode=legacy) -- no power button\n");
        return;
    }
    if ((s->flags & ACPI_F_FW_LEGACY) && !acpi_uacpi_wanted() && has_ec() &&
        !acpi_mode_word("boot")) {
        klog_write("acpi: legacy-mode firmware with an embedded controller and acpi=noaml -- "
                   "staying in legacy mode, no power button (acpimode=boot overrides)\n");
        s->flags |= ACPI_F_EC_LEGACY;
        return;
    }
    if (s->flags & ACPI_F_PWRBTN_CM) {
        klog_write("acpi: the power button is a control-method device -- needs AML, not armed\n");
        return;
    }
    if (s->sci_int >= IRQ_MAX) {
        klog_printf("acpi: SCI on GSI %u, past the lines this kernel routes -- no power button\n",
                    (unsigned)s->sci_int);
        return;
    }

    if (!acpi_enter_mode(s)) {
        klog_write("acpi: could not enter ACPI mode -- no power button\n");
        return;
    }

    // Quiet first, then armed, then routed: nothing may be pending
    // behind an enable when the line opens.
    acpi_gpe_block_off(s->gpe0_blk, s->gpe0_len);
    acpi_gpe_block_off(s->gpe1_blk, s->gpe1_len);
    pm1_enable(s, 0);
    pm1_ack(s, 0xFFFF);
    pm1_enable(s, PM1_PWRBTN);

    uint8_t line = (uint8_t)s->sci_int;
    // ACPI 6.4 5.2.9: a GSI is level, active low; an ISA line takes its
    // MADT override (or the ELCR) inside irq_unmask().
    if (line >= 16) irq_set_trigger(line, 1, 1);
    irq_register_handler(line, sci_irq);
    int rc = irq_unmask(line);
    if (rc) {
        irq_unregister_handler(line, sci_irq);
        pm1_enable(s, 0);
        klog_printf("acpi: SCI line %u could not be routed (%d) -- no power button\n",
                    (unsigned)line, rc);
        return;
    }
    s->flags |= ACPI_F_PWRBTN;
    g_for_ec = (s->flags & ACPI_F_FW_LEGACY) && has_ec() && !acpi_mode_word("boot");
    klog_printf("acpi: ACPI mode on, power button armed on SCI %u%s\n", (unsigned)line,
                (s->flags & ACPI_F_FW_LEGACY) ? " (firmware handed over in legacy mode)" : "");
}
