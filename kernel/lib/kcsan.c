// KCSAN's runtime: what GCC's -fsanitize=thread calls for every load and
// store, as Linux's KCSAN uses it -- a RACE detector. An access is held open
// while the rest of the machine runs, and whoever touches the same bytes
// meanwhile is the other half of a race.
//
// THE QUESTION IS NARROWER THAN LINUX'S. The kernel lock keeps one core in
// most of the kernel, so a race needs its holder PREEMPTED between two lines
// (docs/conventions/kernel-scheduling.md, "THE KERNEL LOCK IS NO CRITICAL
// SECTION"). Only an access that could be preempted is held -- interrupts on,
// the guard down -- and while it is, this core gives the kernel lock up as
// soon as another wants it.
//
// **A REPORT IS A CANDIDATE, NOT A BUG**: a figure read for show, or a flag
// looked at again under its lock, is reported as well, and a one-instruction
// `x++` is split here and not in an ordinary kernel. Make it fail before
// fixing it. tools/tests/manual/race_hunt.py runs the workloads and names
// the lines.
//
// NEVER INSTRUMENTED (KCSAN_EXCLUDE in the Makefile): a checked access in
// here would call back into here.
#ifdef SAUNAOS_KCSAN
#include <stddef.h>
#include <stdint.h>
#include "kcsan.h"
#include "percpu.h"
#include "irqflags.h"
#include "barrier.h"
#include "bkl.h"
#include "smp.h"
#include "scheduler.h"
#include "spinlock.h"
#include "klog.h"
#include "kfmt.h"
#include "ksyms.h"
#include "reloc.h"
#include "multiboot.h"

#define SLOTS 8
struct watch {
    volatile uint64_t addr;      // 0: free; 1: being set up
    volatile uint32_t size;
    volatile uint32_t write;
    volatile uint32_t core;
    volatile uint32_t hit_write, hit_core, hit_irq;
    volatile int hit_slot;
    volatile uintptr_t hit_pc;   // the other half, once there is one
    volatile uintptr_t hit_from;
};
static struct watch g_w[SLOTS];
static volatile int g_active, g_on;
// The firmware's usable RAM, and nothing else below its top: a device's
// registers sit in the gaps, and reading one again is an access to it.
#define RAM_RANGES 32
static struct { uint64_t lo, hi; } g_ram[RAM_RANGES];
static int g_nram;
static uint32_t g_seed = 2463534242u;
static volatile int32_t g_skip[32];   // per core: accesses until the next one held
static volatile uint64_t g_held, g_switched;
// EVERY LINE GETS ITS TURN: how often each call site has been held. Sampling
// by time alone spends itself on the scheduler and the copy loops.
#define SITES 65536
#define SITE_TURNS 48
static volatile uint8_t g_site[SITES];
static volatile uint32_t g_nsites;
static inline uint32_t site_of(uintptr_t pc) { return (uint32_t)((pc * 0x9E3779B97F4A7C15ull) >> 48); }

extern char __kimage_start[], _kernel_end[];

static inline uint64_t tsc(void) {
    uint32_t a, d;
    __asm__ volatile ("rdtsc" : "=a"(a), "=d"(d));
    return ((uint64_t)d << 32) | a;
}

static inline int watchable(uint64_t a) {
    if (a >= (uint64_t)(uintptr_t)__kimage_start && a < (uint64_t)(uintptr_t)_kernel_end) return 1;
    if (a < 0x100000) return 0;
    int i = 0;
    while (i < g_nram && !(a >= g_ram[i].lo && a < g_ram[i].hi)) i++;
    if (i == g_nram) return 0;
    uint64_t sp = (uint64_t)(uintptr_t)__builtin_frame_address(0);
    uint64_t d = a > sp ? a - sp : sp - a;
    return d > 64 * 1024;        // not this context's own stack
}

static inline uint64_t peek(uint64_t a, uint32_t n) {
    switch (n) {
    case 1: return *(volatile uint8_t *)(uintptr_t)a;
    case 2: return *(volatile uint16_t *)(uintptr_t)a;
    case 4: return *(volatile uint32_t *)(uintptr_t)a;
    default: return *(volatile uint64_t *)(uintptr_t)a;
    }
}

// Who called the checked function: k_memcpy() alone names nothing. The frame
// pointer is followed once, and only inside this context's own stack -- at a
// system call's first function it is still the program's.
static inline uintptr_t from_of(uint64_t *fp) {
    uint64_t sp = (uint64_t)(uintptr_t)__builtin_frame_address(0), a = fp[0];
    if (a <= sp || a - sp > 16384 || (a & 7)) return 0;
    return (uintptr_t)((uint64_t *)(uintptr_t)a)[1];
}

// --- reports ---------------------------------------------------------
static volatile uint64_t g_ask_addr;      // kcsan_test.c's word, and its reports
static volatile unsigned g_ask_hits;
void kcsan_count_reports_on(const volatile void *p) { g_ask_hits = 0; g_ask_addr = (uint64_t)(uintptr_t)p; }
unsigned kcsan_counted(void) { return g_ask_hits; }

#define PAIRS 2048
static struct { uintptr_t a, b; } g_seen[PAIRS];
static unsigned g_nseen;

static void name_of(uintptr_t pc, char *out, size_t cap) {
    uint32_t off = 0;
    const char *s = ksyms_lookup(pc, &off);
    k_snprintf(out, cap, "%s+0x%x (0x%lx)", s ? s : "?", off,
               (unsigned long)(pc - kernel_reloc_delta()));
}

// With the guard up, so nothing it touches can be held in turn.
static void report(uintptr_t pc, uintptr_t from, const struct watch *w, int slot, int changed) {
    uint64_t f = irq_save();
    uintptr_t b = w->hit_pc;
    unsigned i;
    for (i = 0; i < g_nseen; i++)
        if (g_seen[i].a == pc && g_seen[i].b == b) break;
    int fresh = i == g_nseen && g_nseen < PAIRS;
    if (fresh) { g_seen[g_nseen].a = pc; g_seen[g_nseen++].b = b; }
    irq_restore(f);
    if (!fresh) return;
    char an[96], bn[96];
    name_of(pc, an, sizeof an);
    if (b) name_of(b, bn, sizeof bn);
    else k_snprintf(bn, sizeof bn, "unknown");
    klog_printf(KLOG_WARN "KCSAN: %s %s slot %d | %s %s slot %d%s | %u bytes%s\n",
                w->write ? "write" : "read", an, slot,
                !b ? "write" : w->hit_write ? "write" : "read", bn, b ? w->hit_slot : -9,
                w->hit_irq ? " irq" : "", (unsigned)w->size, changed ? " CHANGED" : "");
    name_of(from, an, sizeof an);
    name_of(w->hit_from, bn, sizeof bn);
    klog_printf(KLOG_WARN "KCSAN:   from %s | from %s\n", an, b ? bn : "?");
}

// --- the access ------------------------------------------------------
static void hold(uint64_t a, uint32_t n, int write, uintptr_t pc, uintptr_t from) {
    uint64_t f = irq_save();
    int me = (int)spin_cpu_index_raw(), slot = this_cpu_read(sched_cur), s;
    g_seed ^= g_seed << 13; g_seed ^= g_seed >> 17; g_seed ^= g_seed << 5;
    g_skip[me & 31] = (int32_t)(4000 + g_seed % 40000);
    for (s = 0; s < SLOTS; s++) {
        uint64_t none = 0;
        if (__atomic_compare_exchange_n(&g_w[s].addr, &none, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
            break;
    }
    if (s == SLOTS) { irq_restore(f); return; }
    struct watch *w = &g_w[s];
    w->size = n; w->write = (uint32_t)write; w->core = (uint32_t)me;
    w->hit_pc = 0; w->hit_irq = 0;
    uint64_t before = peek(a, n);
    __atomic_store_n(&w->addr, a, __ATOMIC_RELEASE);
    __atomic_fetch_add(&g_active, 1, __ATOMIC_ACQ_REL);
    uint64_t held = ++g_held;
    uint32_t h = site_of(pc);
    if (!g_site[h]) g_nsites++;
    if (g_site[h] < 255) g_site[h]++;
    irq_restore(f);

    uint64_t t0 = tsc(), last = t0;
    int kicked = 0;
    while (last - t0 < 120000) {           // ~40 us of this context's own time
        cpu_relax();
        uint64_t t = tsc();
        if (t - last > 60000) { g_switched++; break; }   // it was away: others ran
        last = t;
        if (!kicked && bkl_contended()) {
            kicked = 1;
            f = irq_save();
            if (spin_cpu_index_raw() == 0) scheduler_kcsan_resched();
            smp_resched_self();
            irq_restore(f);
        }
    }

    scheduler_preempt_disable();
    int changed = peek(a, n) != before;
    __atomic_fetch_sub(&g_active, 1, __ATOMIC_ACQ_REL);
    if ((w->hit_pc || changed) && a == g_ask_addr) g_ask_hits++;
    if (w->hit_pc || changed) report(pc, from, w, slot, changed);
    __atomic_store_n(&w->addr, 0, __ATOMIC_RELEASE);
    if (held % 32768 == 0)
        klog_printf("KCSAN: %lu accesses held, %lu of them while others ran, %u lines of code\n",
                    (unsigned long)held, (unsigned long)g_switched, (unsigned)g_nsites);
    scheduler_preempt_enable();
}

static inline __attribute__((always_inline)) void access(uint64_t a, uint32_t n, int write, int plain, uintptr_t pc) {
    uint64_t *fp = __builtin_frame_address(0);
    if (!g_on) return;
    if (g_active) {
        for (int s = 0; s < SLOTS; s++) {
            struct watch *w = &g_w[s];
            uint64_t wa = w->addr;
            if (wa < 2 || a + n <= wa || wa + w->size <= a || !(write || w->write) || w->hit_pc) continue;
            uint64_t f = irq_save();
            if (w->addr != wa) { irq_restore(f); continue; }   // let go since, and perhaps held anew
            w->hit_write = (uint32_t)write;
            w->hit_core = spin_cpu_index_raw();
            w->hit_slot = this_cpu_read(sched_cur);
            w->hit_irq = this_cpu_read(isr_depth) > 1;
            w->hit_from = from_of(fp);
            __atomic_store_n(&w->hit_pc, pc, __ATOMIC_RELEASE);
            irq_restore(f);
        }
    }
    if (!plain || n > 8) return;
    int due = --g_skip[spin_cpu_index_raw() & 31] <= 0;
    if (!due && (g_site[site_of(pc)] >= SITE_TURNS || (g_skip[spin_cpu_index_raw() & 31] & 7))) return;
    uint64_t fl;
    __asm__ volatile ("pushfq; popq %0" : "=r"(fl));
    if (!(fl & 0x200) || this_cpu_read(preempt_depth) || !this_cpu_read(bkl_depth)) return;
    if (!watchable(a)) return;
    hold(a, n, write, pc, from_of(fp));
}

#define PC ((uintptr_t)__builtin_return_address(0))
#define RW(n) \
    void __tsan_read##n(void *p) { access((uint64_t)(uintptr_t)p, n, 0, 1, PC); } \
    void __tsan_write##n(void *p) { access((uint64_t)(uintptr_t)p, n, 1, 1, PC); } \
    void __tsan_unaligned_read##n(void *p) { access((uint64_t)(uintptr_t)p, n, 0, 1, PC); } \
    void __tsan_unaligned_write##n(void *p) { access((uint64_t)(uintptr_t)p, n, 1, 1, PC); } \
    void __tsan_volatile_read##n(void *p) { access((uint64_t)(uintptr_t)p, n, 0, 1, PC); } \
    void __tsan_volatile_write##n(void *p) { access((uint64_t)(uintptr_t)p, n, 1, 1, PC); } \
    void __tsan_unaligned_volatile_read##n(void *p) { access((uint64_t)(uintptr_t)p, n, 0, 1, PC); } \
    void __tsan_unaligned_volatile_write##n(void *p) { access((uint64_t)(uintptr_t)p, n, 1, 1, PC); }
#pragma GCC diagnostic ignored "-Wbuiltin-declaration-mismatch"
#pragma GCC diagnostic ignored "-Wmissing-prototypes"
RW(1) RW(2) RW(4) RW(8) RW(16)
void __tsan_read_range(void *p, size_t n) { access((uint64_t)(uintptr_t)p, (uint32_t)n, 0, n <= 8, PC); }
void __tsan_write_range(void *p, size_t n) { access((uint64_t)(uintptr_t)p, (uint32_t)n, 1, n <= 8, PC); }
void __tsan_func_entry(void *p) { (void)p; }
void __tsan_func_exit(void *p) { (void)p; }
void __tsan_init(void) {}
void __tsan_vptr_update(void **a, void *b) { (void)a; (void)b; }

// __atomic_*: marked accesses. Done as asked, seen by a held one, never held.
#define AT(bits, T) \
    T __tsan_atomic##bits##_load(const volatile T *p, int mo) \
    { (void)mo; access((uint64_t)(uintptr_t)p, sizeof(T), 0, 0, PC); return __atomic_load_n(p, __ATOMIC_SEQ_CST); } \
    void __tsan_atomic##bits##_store(volatile T *p, T v, int mo) \
    { access((uint64_t)(uintptr_t)p, sizeof(T), 1, 0, PC); \
      if (mo == __ATOMIC_SEQ_CST) __atomic_store_n(p, v, __ATOMIC_SEQ_CST); else __atomic_store_n(p, v, __ATOMIC_RELEASE); } \
    T __tsan_atomic##bits##_exchange(volatile T *p, T v, int mo) \
    { (void)mo; access((uint64_t)(uintptr_t)p, sizeof(T), 1, 0, PC); return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); } \
    OP(bits, T, add) OP(bits, T, sub) OP(bits, T, and) OP(bits, T, or) OP(bits, T, xor) OP(bits, T, nand) \
    int __tsan_atomic##bits##_compare_exchange_strong(volatile T *p, T *e, T v, int mo, int fmo) \
    { (void)mo; (void)fmo; access((uint64_t)(uintptr_t)p, sizeof(T), 1, 0, PC); \
      return __atomic_compare_exchange_n(p, e, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); } \
    int __tsan_atomic##bits##_compare_exchange_weak(volatile T *p, T *e, T v, int mo, int fmo) \
    { (void)mo; (void)fmo; access((uint64_t)(uintptr_t)p, sizeof(T), 1, 0, PC); \
      return __atomic_compare_exchange_n(p, e, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); } \
    T __tsan_atomic##bits##_compare_exchange_val(volatile T *p, T e, T v, int mo, int fmo) \
    { (void)mo; (void)fmo; access((uint64_t)(uintptr_t)p, sizeof(T), 1, 0, PC); \
      __atomic_compare_exchange_n(p, &e, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); return e; }
#define OP(bits, T, op) \
    T __tsan_atomic##bits##_fetch_##op(volatile T *p, T v, int mo) \
    { (void)mo; access((uint64_t)(uintptr_t)p, sizeof(T), 1, 0, PC); return __atomic_fetch_##op(p, v, __ATOMIC_SEQ_CST); }
AT(8, uint8_t) AT(16, uint16_t) AT(32, uint32_t) AT(64, uint64_t)
void __tsan_atomic_thread_fence(int mo) { (void)mo; __atomic_thread_fence(__ATOMIC_SEQ_CST); }
void __tsan_atomic_signal_fence(int mo) { (void)mo; __atomic_signal_fence(__ATOMIC_SEQ_CST); }

static void add_ram(const struct multiboot_mmap_region *r) {
    if (r->type != 1 || g_nram == RAM_RANGES) return;   // past it: fewer accesses held, no harm
    g_ram[g_nram].lo = r->base;
    g_ram[g_nram++].hi = r->base + r->length;
}

void kcsan_start(void) {
    multiboot_mmap_foreach(add_ram);
    klog_printf("KCSAN: on -- this kernel looks for races, and is slow (%d ranges of RAM)\n", g_nram);
    g_on = 1;
}
#endif
