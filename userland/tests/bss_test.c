// Zeroed static data costs nothing until it is used: the loader leaves its
// whole pages out (kernel/proc/elf.c) and each arrives, zeroed, on its
// first touch (uheap_fault()).
//
// What the kernel's own test (elf_test.c) cannot see is the touch: from
// this program, from the KERNEL writing a system call's answer into a page
// nobody has touched -- it walks the tables and takes no fault -- and from
// a forked child. SPAWNED: it forks.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "rt/sys.h"
#include "base/utest.h"

#define PAGE 4096
#define BIG  (4 * 1024 * 1024)
static unsigned char g_big[BIG];       // most of it never touched below
static unsigned char g_all[64 * PAGE];

static uint64_t my_mem(void) {
    struct proc_info pi;
    int me = sys_getpid();
    for (int slot = 0; sys_proc_info(slot, &pi) == 0; slot++)
        if (pi.pid == me) return pi.mem_bytes;
    return 0;
}

int main(void) {
    utest_begin("bss_test", "zeroed static data arrives on first touch", UTEST_VERDICT_FILE);
    uint64_t mem = my_mem();
    utest_checkf(mem && mem < BIG / 2, "4 MiB of untouched static data is not in memory (%lu KiB are)",
                 (unsigned long)(mem >> 10));

    // The kernel first, into pages in the middle: one write over an edge.
    int p[2];
    char msg[] = "across the edge";
    unsigned char *edge = g_big + 2 * 1024 * 1024 - 7;
    edge += PAGE - ((uintptr_t)edge + 7) % PAGE;   // 7 bytes before a page's end
    int ok = sys_pipe(p) == 0 && sys_write(p[1], msg, sizeof msg) == (int)sizeof msg;
    int64_t got = ok ? sys_read(p[0], edge, sizeof msg) : -1;
    utest_checkf(got == (int64_t)sizeof msg && !memcmp(edge, msg, sizeof msg),
                 "a system call fills two pages nobody had touched (%ld)", (long)got);
    utest_check(edge[-1] == 0 && edge[sizeof msg] == 0, "and the bytes around it are zero");

    int zero = 1;
    for (size_t i = 0; i < sizeof g_all; i++) if (g_all[i]) zero = 0;
    utest_check(zero, "every byte of 64 pages reads as zero");
    for (size_t i = 0; i < sizeof g_all; i++) g_all[i] = (unsigned char)(i * 7 + i / PAGE);
    int kept = 1;
    for (size_t i = 0; i < sizeof g_all; i++) if (g_all[i] != (unsigned char)(i * 7 + i / PAGE)) kept = 0;
    utest_check(kept, "and keeps what is written to it");

    // A child has the touched pages' contents and can touch the rest.
    pid_t pid = fork();
    if (pid == 0) {
        g_big[100] = 1;
        _exit(!memcmp(edge, msg, sizeof msg) && g_big[BIG - 1] == 0 && g_all[9] == 63 ? 0 : 1);
    }
    int code = -1;
    if (pid > 0) sys_waitpid(pid, &code);
    utest_checkf(code == 0, "a forked child reads the same and touches pages of its own (exit %d)", code);
    utest_check(g_big[100] == 0, "which its parent does not see");
    uint64_t now = my_mem();
    utest_checkf(now < mem + 1024 * 1024, "only what was touched was paid for (%lu -> %lu KiB)",
                 (unsigned long)(mem >> 10), (unsigned long)(now >> 10));
    return utest_end();
}
