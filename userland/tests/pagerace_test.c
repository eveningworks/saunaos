// TWO PAGES ALLOCATED AT ONCE ARE TWO FRAMES.
//
// The frame allocator finds a clear bit and then sets it
// (kernel/mm/pmm.c). A syscall that faults a page in -- a read into a
// buffer never touched -- allocates with interrupts on when they are
// allowed inside a call, and a second allocation preempting it between
// the test and the set took the same frame: one physical page mapped
// twice, each owner writing over the other.
//
// So: two threads, each reading its own tagged file into pages of its
// own that have never been touched, then checking every page still
// holds its own tag.
//
// **WHAT A BROKEN VERSION WOULD STILL PASS: every run with interrupts
// off in syscalls** (`syscall_irq=off`), and nearly every one with them
// on. Evidence at the default boot, red there with the gap widened by
// hand (docs/roadmap/roadmap-details.md, "Interruptible syscalls").
//
// AND ONE PAGE UN-SHARED AT ONCE IS COPIED ONCE. After a fork the first
// store into a page copies it; threads storing into one page together, by an
// instruction or through a read(), must neither lose a store to a second copy
// nor be killed for a fault the first one has already answered. A child of
// this test does that (--fork), so a death is a check and not the test's end.
//
// It must be SPAWNED, not `run` -- it runs a thread.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include "rt/sys.h"
#include "base/utest.h"

#define PAGE 4096
#define PAGES 12

struct worker {
    int id;
    char path[40];
    uint8_t *pages;
    unsigned filled, foreign;
};

static struct worker g_w[2];

static uint8_t tag_of(int id) { return (uint8_t)('P' + id); }

static void *work(void *arg) {
    struct worker *w = arg;
    int fd = open(w->path, O_RDONLY);
    if (fd < 0) return 0;
    for (int p = 0; p < PAGES; p++) {
        lseek(fd, 0, SEEK_SET);
        if (read(fd, w->pages + (size_t)p * PAGE, PAGE) == PAGE) w->filled++;
        sys_yield();   // let the other thread's fault-ins interleave
    }
    close(fd);
    for (int p = 0; p < PAGES; p++)
        for (int i = 0; i < PAGE; i++)
            if (w->pages[(size_t)p * PAGE + i] != tag_of(w->id)) { w->foreign++; break; }
    return 0;
}

// --- one page, un-shared by several threads at once -------------------

#define WRITERS 4
// --fork's exit codes: whose store was gone
#define LOST_STORE 4
#define LOST_READ  5
#define READ_FAILED 6   // EFAULT for a page that was there all along
static struct { _Alignas(4096) volatile uint64_t slot[512]; } g_shared;
static volatile int g_over;
static volatile unsigned g_lost;

static void *count_up(void *arg) {
    volatile uint64_t *slot = &g_shared.slot[8 * (intptr_t)arg];
    for (uint64_t mine = 0; !g_over; ) {
        *slot = ++mine;
        for (int i = 0; i < 50; i++) if (*slot != mine) { g_lost = LOST_STORE; return 0; }
    }
    return 0;
}

// The kernel's own store into the page: read() of this program's first bytes.
static void *read_into(void *arg) {
    volatile uint64_t *slot = &g_shared.slot[8 * (intptr_t)arg];
    int fd = open("/tests/pagerace_test", O_RDONLY);
    uint64_t magic = 0;
    if (fd < 0 || read(fd, &magic, sizeof magic) != sizeof magic) { g_lost = 1; return 0; }
    while (!g_over) {
        *slot = 0;
        lseek(fd, 0, SEEK_SET);
        if (read(fd, (void *)slot, sizeof magic) != sizeof magic) { g_lost = READ_FAILED; break; }
        if (*slot != magic) { g_lost = LOST_READ; break; }
    }
    close(fd);
    return 0;
}

static int fork_under_writers(void) {
    pthread_t t[WRITERS];
    for (intptr_t i = 0; i < WRITERS; i++)
        if (pthread_create(&t[i], NULL, i % 2 ? read_into : count_up, (void *)i) != 0) return 1;
    uint64_t end = sys_monotonic_ns() + 2000000000ull;
    int kids[8] = { 0 }, ok = 1;
    for (unsigned n = 0; ok && !g_lost && sys_monotonic_ns() < end; n++) {
        int *k = &kids[n % 8];
        if (*k > 0) sys_waitpid(*k, NULL);
        *k = fork();
        if (*k == 0) { sys_sleep_ms(3); _exit(0); }   // the page stays shared meanwhile
        ok = *k > 0;
    }
    g_over = 1;
    for (int i = 0; i < WRITERS; i++) pthread_join(t[i], NULL);
    for (int i = 0; i < 8; i++) if (kids[i] > 0) sys_waitpid(kids[i], NULL);
    return g_lost ? (int)g_lost : !ok;
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--fork") == 0) return fork_under_writers();
    utest_begin("pagerace_test", "two pages faulted in at once are two frames",
                UTEST_VERDICT_FILE);

    int made = 1;
    for (int i = 0; i < 2; i++) {
        struct worker *w = &g_w[i];
        w->id = i;
        snprintf(w->path, sizeof w->path, "/var/tmp/pagerace.%d", i);
        uint8_t fill[PAGE];
        memset(fill, tag_of(i), sizeof fill);
        int fd = open(w->path, O_WRONLY | O_CREAT | O_TRUNC);
        if (fd < 0 || write(fd, fill, sizeof fill) != PAGE) made = 0;
        if (fd >= 0) close(fd);
        // Never touched from ring 3: each page is faulted in by the read.
        w->pages = mmap(NULL, (size_t)PAGES * PAGE, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (w->pages == MAP_FAILED) { w->pages = 0; made = 0; }
    }
    utest_check(made, "wrote the files and mapped the pages");
    if (!made) return utest_end();

    pthread_t t;
    int started = pthread_create(&t, NULL, work, &g_w[1]) == 0;
    utest_check(started, "started the second thread");
    work(&g_w[0]);
    if (started) pthread_join(t, NULL);
    for (int i = 0; i < 2; i++) unlink(g_w[i].path);

    utest_checkf(g_w[0].filled == PAGES && g_w[1].filled == PAGES,
                 "every page was read into: %u and %u of %d", g_w[0].filled, g_w[1].filled, PAGES);
    utest_checkf(g_w[0].foreign == 0 && g_w[1].foreign == 0,
                 "every page holds its own thread's bytes: %u and %u foreign",
                 g_w[0].foreign, g_w[1].foreign);

    int pid = sys_spawn("/tests/pagerace_test", "--fork", -1), code = -1;
    if (pid <= 0 || sys_waitpid(pid, &code) != pid) code = -1;
    utest_checkf(code == 0, "threads storing into one page while it is forked lose nothing (exit %d%s)",
                 code, code == LOST_STORE ? ", a store was lost" :
                 code == LOST_READ ? ", a read()'s bytes were lost" :
                 code == READ_FAILED ? ", a read() failed" : code == 139 ? ", killed" : "");
    return utest_end();
}
