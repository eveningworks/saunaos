// A BENCHMARK, not a test: what a system call, a context switch and a
// read or write of a given size cost. Not in the gate, because a timing
// number varies with the host. tools/bench/sys_bench.py boots a build, runs
// this and collects the rows.
//
//   getpid       SYSCALL in, SYSRET out, a call that does nothing (and
//                takes no kernel lock: an MPSAFE row)
//   monotonic    SYS_MONOTONIC_NS, the clock by syscall
//   clock page   sys_monotonic_ns(), the clock read from the clock page
//                (abi/clock_abi.h) with no syscall -- the syscall again
//                where the TSC is not the clocksource
//   lseek        SYS_LSEEK of a file to a set position (an MPSAFE row:
//                no kernel lock unless the position lock is held)
//   yield        a trip through the scheduler with nobody else to run
//   pipe 1 B     a write then a read of one byte, one process
//   switch       two processes passing a byte back and forth over two
//                pipes: each round trip is two switches and four pipe
//                calls, so `switch` is (round trip - 2 x pipe 1 B) / 2,
//                lmbench's lat_ctx subtraction
//   spawn hello  sys_spawn + waitpid of /bin/hello, which needs only the
//                C library: the floor a program's start costs
//   spawn ls     the same for /bin/ls /, a command linking the toolkit
//                libraries -- the two rows differ by what the loader maps
//                and binds. Each is the MEDIAN of its runs, its output
//                drained through a pipe so the console is not the cost
//   read/write N one call of N bytes against a /tmp (ramfs) file, or a
//                file in `dir`'s folder -- /var/tmp is the disk's; the
//                `copy` column is two ring-3 memcpys of N, the floor
//                for a call that copies through a kernel bounce buffer
//
// Cycles come from RDTSC; under TCG they are the emulator's and mean
// little, so read a KVM run or real hardware. The `machine:` line says
// which this was. Rows go to STDERR, which reaches `dmesg` from a
// spawned program as stdout does not. SPAWN it: the switch row forks, and the legacy `run`
// loader has no scheduler slot to fork from.
//
//     spawn /tests/syscall_bench [CALLS [SIZE...]]   (default 1000000;
//                                     SIZE in bytes, up to 1 MiB)
//     spawn /tests/syscall_bench calls [CALLS]    the first four rows only
//     spawn /tests/syscall_bench starts [RUNS]    only starts of /bin/ls /, a
//                                     line: their median, least and most
//     spawn /tests/syscall_bench dir DIR ...      the scratch file in DIR, not /tmp
//     spawn /tests/syscall_bench [dir DIR] reads ...   no write column: a
//                                     read-only load for several copies
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "rt/sys.h"
#include "syscall_abi.h"

#define say(...) fprintf(stderr, __VA_ARGS__)

// Per process, so several copies at once do not truncate each other's.
static char *g_scratch;
static int g_reads_only;   // `reads`: the size rows time no writes
#define SIZE_MAX_BYTES (1024 * 1024)

static inline uint64_t tsc(void) {
    uint32_t lo, hi;
    __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

static void cpuid(uint32_t leaf, uint32_t r[4]) {
    __asm__ volatile ("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(0));
}

// The CPU's brand string and the hypervisor's signature, so a pasted
// result says what it was measured on.
static void print_machine(void) {
    uint32_t r[4];
    char brand[49] = "unknown CPU";
    cpuid(0x80000000u, r);
    if (r[0] >= 0x80000004u) {
        for (uint32_t i = 0; i < 3; i++) {
            cpuid(0x80000002u + i, r);
            memcpy(brand + 16 * i, r, 16);
        }
        brand[48] = '\0';
    }
    const char *b = brand;
    while (*b == ' ') b++;
    char hv[13] = "none";
    cpuid(1, r);
    if (r[2] & (1u << 31)) {
        cpuid(0x40000000u, r);
        memcpy(hv, &r[1], 4);
        memcpy(hv + 4, &r[2], 4);
        memcpy(hv + 8, &r[3], 4);
        hv[12] = '\0';
    }
    say("syscall_bench: machine: %s; hypervisor %s\n", b, hv);
}

static uint8_t *g_buf, *g_copy;
static int g_rfd, g_wfd, g_sfd, g_pa[2], g_pb[2];
static size_t g_size;

static void do_getpid(long n) {
    for (long i = 0; i < n; i++) {
        uint64_t r = SYS_GETPID;
        __asm__ volatile ("syscall" : "+a"(r) :: "rcx", "r11", "memory");
    }
}
static void do_monotonic(long n) { for (long i = 0; i < n; i++) (void)sys_monotonic_ns_syscall(); }
static void do_clock_page(long n) { for (long i = 0; i < n; i++) (void)sys_monotonic_ns(); }
static void do_lseek(long n) {
    for (long i = 0; i < n; i++) sys_lseek(g_sfd, (long long)(i & 4095), SYS_SEEK_SET);
}
static void do_yield(long n) { for (long i = 0; i < n; i++) sys_yield(); }
static void do_pipe1(long n) {
    for (long i = 0; i < n; i++) {
        sys_write(g_pa[1], g_buf, 1);
        sys_read(g_pa[0], g_buf, 1);
    }
}
static void do_pingpong(long n) {
    for (long i = 0; i < n; i++) {
        sys_write(g_pa[1], g_buf, 1);
        sys_read(g_pb[0], g_buf, 1);
    }
}
static void do_read(long n) {
    for (long i = 0; i < n; i++) {
        sys_lseek(g_rfd, 0, SYS_SEEK_SET);
        sys_read(g_rfd, g_buf, g_size);
    }
}
static void do_write(long n) {
    for (long i = 0; i < n; i++) {
        sys_lseek(g_wfd, 0, SYS_SEEK_SET);
        sys_write(g_wfd, g_buf, g_size);
    }
}
static void do_copy(long n) {
    for (long i = 0; i < n; i++) {
        memcpy(g_copy, g_buf, g_size);
        memcpy(g_buf, g_copy, g_size);
    }
}

struct cost { double ns, cycles; };

static struct cost measure(void (*loop)(long), long n) {
    loop(n / 10 ? n / 10 : 1);   // warm: the first calls pay for cold caches and TLB
    uint64_t t0 = sys_monotonic_ns(), c0 = tsc();
    loop(n);
    uint64_t c1 = tsc(), t1 = sys_monotonic_ns();
    return (struct cost){ (double)(t1 - t0) / (double)n, (double)(c1 - c0) / (double)n };
}

static void row(const char *name, struct cost c) {
    say("syscall_bench: %-12s %10.1f ns %10.0f cycles\n", name, c.ns, c.cycles);
}

// The child of the switch row: echo every byte back until the parent
// closes its end.
static void echo_child(void) {
    sys_close(g_pa[1]);
    sys_close(g_pb[0]);
    uint8_t b;
    while (sys_read(g_pa[0], &b, 1) == 1) sys_write(g_pb[1], &b, 1);
    sys_exit(0);
}

static int switch_rows(long n, struct cost pipe1) {
    if (sys_pipe(g_pb) < 0) { say("syscall_bench: pipe failed\n"); return 1; }
    int pid = sys_fork();
    if (pid < 0) { say("syscall_bench: fork failed -- SPAWN this, not run\n"); return 1; }
    if (pid == 0) echo_child();
    sys_close(g_pb[1]);
    struct cost rt = measure(do_pingpong, n);
    sys_close(g_pa[1]);
    sys_waitpid(pid, NULL);
    row("round trip", rt);
    row("switch", (struct cost){ (rt.ns - 2 * pipe1.ns) / 2, (rt.cycles - 2 * pipe1.cycles) / 2 });
    return 0;
}

static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}

// One start of `path`: spawn with stdout on a pipe, read it to EOF, reap.
static int spawn_once(const char *path, const char *args) {
    int p[2];
    if (sys_pipe(p) < 0) return -1;
    int pid = sys_spawn(path, args, p[1]);
    sys_close(p[1]);
    if (pid < 0) { sys_close(p[0]); return -1; }
    while (sys_read(p[0], g_buf, 4096) > 0) {}
    sys_close(p[0]);
    sys_waitpid(pid, NULL);
    return 0;
}

static int spawn_row(const char *name, const char *path, const char *args, long reps) {
    uint64_t *ns = malloc(sizeof *ns * (size_t)reps), *cy = malloc(sizeof *cy * (size_t)reps);
    if (!ns || !cy) { say("syscall_bench: out of memory\n"); return 1; }
    for (long i = 0; i < reps / 10 + 1; i++)       // warm: the image cache and the page cache
        if (spawn_once(path, args) < 0) { say("syscall_bench: cannot spawn %s\n", path); return 1; }
    for (long i = 0; i < reps; i++) {
        uint64_t t0 = sys_monotonic_ns(), c0 = tsc();
        spawn_once(path, args);
        cy[i] = tsc() - c0;
        ns[i] = sys_monotonic_ns() - t0;
    }
    qsort(ns, (size_t)reps, sizeof *ns, cmp_u64);
    qsort(cy, (size_t)reps, sizeof *cy, cmp_u64);
    row(name, (struct cost){ (double)ns[reps / 2], (double)cy[reps / 2] });
    free(ns);
    free(cy);
    return 0;
}

static void size_rows(const size_t *sizes, unsigned count) {
    say("syscall_bench: %-12s %10s %10s %10s %10s\n", "size", "read ns", "write ns", "copy ns",
           "read GB/s");
    for (unsigned k = 0; k < count; k++) {
        g_size = sizes[k];
        // ~64 MiB a row, so a 64-byte call and a 1 MiB one both outlast the clock's grain.
        long reps = (long)((64u << 20) / g_size);
        if (reps > 100000) reps = 100000;
        struct cost r = measure(do_read, reps), c = measure(do_copy, reps);
        struct cost w = g_reads_only ? (struct cost){ 0, 0 } : measure(do_write, reps);
        char label[16];
        snprintf(label, sizeof label, "%zu", g_size);
        say("syscall_bench: %-12s %10.0f %10.0f %10.0f %10.2f\n", label, r.ns, w.ns, c.ns,
               r.ns > 0 ? (double)g_size / r.ns : 0);
    }
}

// `starts [RUNS]`: one quick reading, to take again and again -- a start's
// cost moves with the machine's state, which one long run averages away.
static int starts_only(int runs) {
    uint64_t ns[1000];
    if (runs < 1 || runs > 1000) runs = 20;
    g_buf = malloc(4096);
    if (!g_buf || spawn_once("/bin/ls", "/") < 0) return 1;
    for (int i = 0; i < runs; i++) {
        uint64_t t0 = sys_monotonic_ns();
        spawn_once("/bin/ls", "/");
        ns[i] = sys_monotonic_ns() - t0;
    }
    qsort(ns, (size_t)runs, sizeof *ns, cmp_u64);
    say("syscall_bench: starts of ls: median %.0f us, least %.0f, most %.0f (%d runs)\n",
        (double)ns[runs / 2] / 1000, (double)ns[0] / 1000, (double)ns[runs - 1] / 1000, runs);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "starts") == 0) return starts_only(argc > 2 ? atoi(argv[2]) : 20);
    // `calls [N]`: the four call rows alone, for several copies at once --
    // what a lock-free getpid buys shows only when the cores contend.
    int calls_only = argc > 1 && strcmp(argv[1], "calls") == 0;
    if (calls_only) { argc--; argv++; }
    const char *dir = "/tmp";
    if (argc > 2 && strcmp(argv[1], "dir") == 0) { dir = argv[2]; argc -= 2; argv += 2; }
    if (argc > 1 && strcmp(argv[1], "reads") == 0) { g_reads_only = 1; argc--; argv++; }
    long n = argc > 1 ? atol(argv[1]) : 1000000;
    if (n < 1000) n = 1000;
    print_machine();
    g_buf = malloc(SIZE_MAX_BYTES);
    g_copy = malloc(SIZE_MAX_BYTES);
    if (!g_buf || !g_copy) { say("syscall_bench: out of memory\n"); return 1; }
    memset(g_buf, 0x5A, SIZE_MAX_BYTES);
    memset(g_copy, 0, SIZE_MAX_BYTES);
    say("syscall_bench: %ld calls a row\n", n);

    row("getpid", measure(do_getpid, n));
    row("monotonic", measure(do_monotonic, n));
    // sys_monotonic_ns(): from the clock page when the TSC is the source.
    row("clock page", measure(do_clock_page, n));
    size_t cap = strlen(dir) + 40;
    g_scratch = malloc(cap);
    if (!g_scratch) { say("syscall_bench: out of memory\n"); return 1; }
    snprintf(g_scratch, cap, "%s/syscall_bench.%d.dat", dir, (int)sys_getpid());
    say("syscall_bench: scratch file %s\n", g_scratch);
    // Skipped, not fatal, where /tmp cannot be written: the rows above
    // are what a contention run of `calls` is for.
    g_sfd = sys_open(g_scratch, SYS_O_WRITE | SYS_O_CREAT | SYS_O_TRUNC);
    if (g_sfd >= 0) {
        row("lseek", measure(do_lseek, n));
        sys_close(g_sfd);
    } else {
        say("syscall_bench: lseek skipped -- cannot create %s\n", g_scratch);
    }
    if (calls_only) { sys_unlink(g_scratch); return 0; }
    row("yield", measure(do_yield, n / 10));
    if (sys_pipe(g_pa) < 0) { say("syscall_bench: pipe failed\n"); return 1; }
    struct cost pipe1 = measure(do_pipe1, n / 10);
    row("pipe 1 B", pipe1);
    int rc = switch_rows(n / 10, pipe1);
    long spawns = n / 5000 < 20 ? 20 : n / 5000;
    rc |= spawn_row("spawn hello", "/bin/hello", NULL, spawns);
    rc |= spawn_row("spawn ls", "/bin/ls", "/", spawns);

    g_wfd = sys_open(g_scratch, SYS_O_WRITE | SYS_O_CREAT | SYS_O_TRUNC);
    if (g_wfd < 0) { say("syscall_bench: cannot create %s\n", g_scratch); return 1; }
    g_size = SIZE_MAX_BYTES;
    sys_write(g_wfd, g_buf, g_size);
    g_rfd = sys_open(g_scratch, 0);
    if (g_rfd < 0) { say("syscall_bench: cannot open %s\n", g_scratch); return 1; }
    static const size_t SIZES[] = { 64, 4096, 65536, 262144, SIZE_MAX_BYTES };
    size_t picked[16];
    unsigned count = 0;
    for (int i = 2; i < argc && count < sizeof picked / sizeof picked[0]; i++) {
        long v = atol(argv[i]);
        if (v > 0 && v <= SIZE_MAX_BYTES) picked[count++] = (size_t)v;
    }
    if (count) size_rows(picked, count);
    else size_rows(SIZES, sizeof SIZES / sizeof SIZES[0]);
    sys_close(g_rfd);
    sys_close(g_wfd);
    sys_unlink(g_scratch);
    say("syscall_bench: done\n");
    return rc;
}
