// THE IO WATCH (kernel/iowatch.h): a watched thread's mount-lock takes,
// counted, and the first IOWATCH_LOG_MAX logged with the call and its path.
//
// Everything here is the CURRENT thread's own slot, read and written by
// that thread alone (a reader of proc_info's count sees one aligned word),
// so no lock is taken -- iowatch_note() runs inside a lock-free ramfs read
// with interrupts off as well as under FS_OP().
#include "iowatch.h"
#include "sched_internal.h"
#include "syscall_table.h"
#include "irqflags.h"
#include "klog.h"
#include "kfmt.h"   // klog_printf
#include "vmm.h"
#include "syscall_abi.h"   // SYS_QUERY, SYS_SETTING
#include "setting_abi.h"

// The first few per thread, the sandbox refusal log's limit: enough to
// find every call site at once, and a watched loop cannot flood the ring.
#define IOWATCH_LOG_MAX 8

volatile int g_iowatch_threads;

static struct sched_process *self(void) {
    int i = current_index;
    return i >= 0 && i < g_max_procs ? &procs[i] : 0;
}

void iowatch_slot_reset(int slot) {
    struct sched_process *p = &procs[slot];
    // A watched thread that died is uncounted when its slot is reused; until
    // then the global word stays raised, which costs one more load a call.
    if (p->iowatch_on) __atomic_fetch_sub(&g_iowatch_threads, 1, __ATOMIC_RELAXED);
    p->iowatch_on = p->iowatch_logged = 0;
    p->iowatch_nr = -1;
    p->iowatch_hits = 0;
    p->iowatch_is_path = 0;
    p->iowatch_a0 = 0;
}

int iowatch_set(int mode) {
    struct sched_process *p = self();
    if (!p || mode < 0 || mode > PR_IOWATCH_EVERY) return -1;
    int was = p->iowatch_on != 0, on = mode != 0;
    p->iowatch_on = (uint8_t)mode;
    if (mode == PR_IOWATCH_EVERY) p->iowatch_logged = 0;   // a fresh look: log again
    if (was != on) __atomic_fetch_add(&g_iowatch_threads, on ? 1 : -1, __ATOMIC_RELAXED);
    return 0;
}

void iowatch_call_begin(uint64_t nr, const struct syscall_desc *d, uint64_t a0) {
    struct sched_process *p = self();
    if (!p || !p->iowatch_on) return;
    p->iowatch_nr = (int16_t)nr;
    p->iowatch_is_path = d && d->args[0] == A_PATH;
    p->iowatch_a0 = a0;
}

void iowatch_call_end(void) {
    struct sched_process *p = self();
    if (p && p->iowatch_on) p->iowatch_nr = -1;
}

// A user read for the log only: NOFAULT and within one page, because this
// runs under a parent mount's lock, where faulting in a file-backed page
// would be a filesystem call inside one.
static int user_peek(uint64_t uaddr, void *out, uint64_t n) {
    if (!uaddr || 4096 - (uaddr & 4095) < n) return 0;
    uint64_t f = irq_save();
    int ok = vmm_copy_from_user_nofault(vmm_current_pml4(), out, uaddr, n);
    irq_restore(f);
    return ok;
}

// The path argument, as far as its page goes.
static void path_of(const struct sched_process *p, char *out, unsigned cap) {
    out[0] = '\0';
    if (!p->iowatch_is_path || !p->iowatch_a0) return;
    uint64_t room = 4096 - (p->iowatch_a0 & 4095);
    uint64_t n = room < cap - 1 ? room : cap - 1;
    out[user_peek(p->iowatch_a0, out, n) ? n : 0] = '\0';
}

void iowatch_note(const char *mount_point) {
    if (!iowatch_any()) return;
    struct sched_process *p = self();
    if (!p || !p->iowatch_on) return;
    p->iowatch_hits++;
    int every = p->iowatch_on == PR_IOWATCH_EVERY;
    if (!every && p->iowatch_logged >= IOWATCH_LOG_MAX) return;
    if (p->iowatch_logged < 255) p->iowatch_logged++;
    const struct syscall_desc *d = p->iowatch_nr >= 0 ? syscall_desc_at((uint64_t)p->iowatch_nr) : 0;
    // The path, quoted; else the first argument (an fd, a query kind).
    char path[96], tail[112];
    path_of(p, path, sizeof path);
    uint32_t q[2];   // SYS_QUERY multiplexes: its class says which fact
    struct setting_msg m;   // ...and SYS_SETTING: its op and the setting's name
    if (path[0]) k_snprintf(tail, sizeof tail, " \"%s\"", path);
    else if (p->iowatch_nr == SYS_QUERY && user_peek(p->iowatch_a0, q, sizeof q))
        k_snprintf(tail, sizeof tail, " (class %u)", q[1]);
    else if (p->iowatch_nr == SYS_SETTING && user_peek(p->iowatch_a0, &m, sizeof m))
        k_snprintf(tail, sizeof tail, " (op %u, \"%.40s\")", m.op, m.name);
    else if (d) k_snprintf(tail, sizeof tail, " (%#lx)", (unsigned long)p->iowatch_a0);
    else tail[0] = '\0';
    klog_printf(KLOG_WARN "iowatch: %s (tid %d) took %s's lock in %s%s\n", p->name, p->pid,
                mount_point ? mount_point : "?", d && d->name ? d->name : "a page fault", tail);
    if (!every && p->iowatch_logged == IOWATCH_LOG_MAX)
        klog_printf(KLOG_WARN "iowatch: %s (tid %d): later hits counted, not logged\n", p->name, p->pid);
}
