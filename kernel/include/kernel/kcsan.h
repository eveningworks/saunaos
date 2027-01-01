#ifndef KERNEL_KCSAN_H
#define KERNEL_KCSAN_H

// `make KCSAN=1`: the race detector (kernel/lib/kcsan.c). Nothing without it.
#ifdef SAUNAOS_KCSAN
void kcsan_start(void);                  // once the other cores schedule
void scheduler_kcsan_resched(void);      // the boot core's next trap exit rotates
// For its KTEST: the reports made about one word since this was called.
void kcsan_count_reports_on(const volatile void *p);
unsigned kcsan_counted(void);
#else
static inline void kcsan_start(void) {}
#endif

#endif
