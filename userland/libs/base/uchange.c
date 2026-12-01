// The clock page's change counters -- base/uchange.h has the contract.
#include "base/uchange.h"
#include "rt/sys.h"
#include "syscall_abi.h"
#include "setting_abi.h"
#include "clock_abi.h"
#include <string.h>

// THROUGH sys_call(), which every program exports: a new rt wrapper would
// be missing from programs built before it (tools/build/lib_exe_symbols.txt).
static const struct clock_page *page(void) {
    static const struct clock_page *pg;
    static int asked;
    if (!__atomic_load_n(&asked, __ATOMIC_ACQUIRE)) {
        int64_t va = sys_call(SYS_CLOCK_PAGE, 0, 0, 0);
        const struct clock_page *p = va > 0 ? (const struct clock_page *)(uintptr_t)va : 0;
        if (p && (p->magic != CLOCK_PAGE_MAGIC || !(p->features & CLOCK_PAGE_F_COUNTERS))) p = 0;
        pg = p;
        __atomic_store_n(&asked, 1, __ATOMIC_RELEASE);
    }
    return pg;
}

uint32_t uchange_shm(void) {
    const struct clock_page *pg = page();
    return pg ? __atomic_load_n(&pg->shm_gen, __ATOMIC_ACQUIRE) : 0;
}

uint32_t uchange_settings(void) {
    const struct clock_page *pg = page();
    return pg ? __atomic_load_n(&pg->setting_gen, __ATOMIC_ACQUIRE) : 0;
}

int uchange_settings_watch(int on) {
    struct setting_msg m;
    memset(&m, 0, sizeof m);
    m.op = SETTING_OP_WATCH;
    m.index = on ? 1 : 0;
    return sys_call(SYS_SETTING, (uint64_t)(uintptr_t)&m, 0, 0) == 0 ? 0 : -1;
}
