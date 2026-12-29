#ifndef KERNEL_PANIC_H
#define KERNEL_PANIC_H

#include <stdint.h>

// WHAT A KERNEL PANIC DOES AFTER IT HAS REPORTED, shared by every site
// that used to end in `cli; hlt` forever: keep the log in the RAM store
// (panic_store.h), then restart after `panic=<seconds>` -- Linux's
// panic=N, Windows' automatic restart. Default 10; `panic=0` halts
// forever as every panic used to; a negative value restarts at once. A
// key on the PS/2 keyboard restarts early.
//
// Call it with everything REPORTED: whatever is logged after this point
// is not in the record.
//
// `r` is what the screen says ("SaunaOS stopped working", fail_screen.h),
// drawn once the record is safe; NULL when the caller has drawn its own.
struct panic_report {
    const char *why;        // a plain sentence, for anyone
    const char *what;       // the failure's name
    const uint64_t *regs;   // the interrupted frame (isr.asm's), or NULL
    int core;               // the core `regs` is from, when not this one (never 0: core 0 is what asks another)
    uint64_t pc, sp;        // where, `pc` a RETURN address; 0 takes it from `regs`
};
void panic_finish(const struct panic_report *r) __attribute__((noreturn));

// Before the report, where one is printed: interrupts off, and every
// other core stopped (smp_stop_others()) so nothing writes past the
// panic. Only the first core to call it returns; another halts there.
// panic_finish() calls it too, so a site with no report needs nothing.
void panic_begin(void);
// 1 on the core that owns a panic in progress (its NMIs are not a stop).
int panic_owned_here(void);

// `panic=`'s value, parsed: seconds, 0 = halt, < 0 = at once. A value
// that is not a number is REJECTED (returns 0) and the default stands.
#define PANIC_DEFAULT_SECS 10
int panic_parse_secs(const char *value, int *out);

// The reset alone, with no filesystem flush and no USB quiesce: the
// panic path must not touch a subsystem that may be the one that failed.
// system_reboot() ends here too. Defined in power.c.
void power_reset_hardware(void) __attribute__((noreturn));

// A SOFT reset that keeps RAM (power.c says how), for the panic path's
// `panic_reset=warm`, the default. RETURNS when the machine did not
// restart, and the caller then resets hard.
void power_reset_warm(void);

#endif
