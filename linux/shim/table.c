// The dispatch: a syscall's number to the function that answers it, from the
// kernel's own rows (abi/syscall_rows.h) through answers.h.
#include "shim.h"
#include "handlers.h"
#include "answers.h"
#include "syscall_meta.h"

#define LX_NEVER ((lx_handler)0)
#define LX_LATER ((lx_handler)1)

struct row { const char *name; lx_handler fn; uint8_t arg[3]; };

#define SYSCALL_ROW(nr, name, fn, a0, a1, a2, ret, promise) [nr] = { name, LX_##fn, { a0, a1, a2 } },
static const struct row ROWS[] = {
#include "syscall_rows.h"
};
#undef SYSCALL_ROW
#define ROW_COUNT (sizeof ROWS / sizeof ROWS[0])

// SAUNAOS_TRACE=1 writes every call to stderr with its result, a path as the
// program gave it: `strace` in SaunaOS's own terms.
static int tracing(void) {
    static int on = -1;
    if (on < 0) {
        char v[LX_PATH_MAX];
        on = lx_env("SAUNAOS_TRACE=", v) && v[0] == '1';
    }
    return on;
}

static void trace(const struct row *r, const uint64_t a[3], int64_t ret) {
    char line[400], num[24];
    const size_t most = sizeof line - 32;      // a long path is cut; the result always fits
    lx_cat(line, most, "trace: ", r->name, "(");
    for (int i = 0; i < 3 && r->arg[i] != A_END; i++) {
        size_t n = lx_len(line);
        const char *v = r->arg[i] == A_PATH && a[i] ? (const char *)a[i] : lx_num((int64_t)a[i], num);
        lx_cat(line + n, most - n, i ? ", " : "", v, 0);
    }
    size_t n = lx_len(line);
    lx_cat(line + n, sizeof line - n, ") = ", lx_num(ret, num), "\n");
    lx3(__NR_write, 2, line, lx_len(line));
}

static int64_t answer(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3) {
    lx_handler fn = ROWS[num].fn;
    if (fn == LX_LATER) {     // for whoever ports the next program
        static uint8_t said[ROW_COUNT];
        if (!__atomic_exchange_n(&said[num], 1, __ATOMIC_RELAXED)) lx_say(ROWS[num].name, (long)num);
        return -ENOSYS;
    }
    return fn == LX_NEVER ? -ENOSYS : fn(a1, a2, a3);
}

int64_t lx_dispatch(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3) {
    if (num >= ROW_COUNT || !ROWS[num].name) return -ENOSYS;
    if (!tracing()) return answer(num, a1, a2, a3);
    const uint64_t a[3] = { a1, a2, a3 };
    int64_t r = answer(num, a1, a2, a3);
    trace(&ROWS[num], a, r);
    return r;
}
