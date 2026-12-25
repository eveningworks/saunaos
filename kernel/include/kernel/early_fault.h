#ifndef KERNEL_EARLY_FAULT_H
#define KERNEL_EARLY_FAULT_H

#include <stdint.h>

// A FAULT BEFORE idt_init(). Without a table loaded the CPU can only
// reset: a blank screen, then GRUB again, and nothing to report. So the
// first C the kernel runs loads one whose handlers need nothing set up --
// no console, no allocator, no TSS -- and which report to the log, the
// panic store and the framebuffer GRUB left (Linux's early_idt_handlers
// and earlyprintk). idt_init() replaces it.

// Loads the early table. Twice, because KASLR moves the image: from
// kernel_relocate_boot(), and again from kernel_main() in the copy.
// Needs gdt_percpu_early() first.
void idt_early_init(void);

// Names what the boot is about to do, for the report ("while <doing>").
// `earlycrash=<key>` on the boot line faults here on purpose.
void early_fault_point(const char *key, const char *doing);

// panic_finish()'s countdown, on the early screen. 0 when there is none.
int early_fault_countdown(int secs_left);

#endif
