// Each run of a program has its own stack, heap, mappings and libraries
// (kernel/mm/uaddr.c) -- seen from ring 3, by starting itself and having
// each child say where things landed.
//
//   aslr_test          the check
//   aslr_test show     a child: one struct where on stdout
//   aslr_test exec     a child that says it, execs itself, and says it again
//
// Booted with `norandmaps` every run must be the SAME instead, which is
// this test's own control: run it both ways (docs/tools/tests-gate.md).
//
// NOT every value different: the heap's gap is one of 8192, so two
// children in eight may well agree. Half of them distinct is what chance
// will not miss, and a fixed address gives one.
//
// DYNAMIC (the Makefile's rule), so that printf is in /lib/libc.so and
// the library's address is the loader's choice. SPAWNED: it has children.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <errno.h>
#include "ldso_api.h"
#include "rt/sys.h"
#include "base/utest.h"

#define SELF "/tests/aslr_test"
#define RUNS 8

enum { STACK, HEAP, MAPPING, LIBRARY, LOADER, KINDS };
static const char *const g_kind[KINDS] = { "stack", "heap", "mapping", "library", "loader" };

extern struct ldso_api __ldso_api;   // libc's, filled in by the loader with its own addresses

struct where { uint64_t at[KINDS]; };

static uint64_t a_mapping(void) {
    void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return 0;
    *(volatile char *)p = 1;    // it is real memory, not only a number
    munmap(p, 4096);
    return (uint64_t)(uintptr_t)p;
}

static int show(void) {
    struct where w;
    w.at[STACK] = (uint64_t)(uintptr_t)&w;
    w.at[HEAP] = (uint64_t)(uintptr_t)sys_sbrk(0);
    w.at[MAPPING] = a_mapping();
    w.at[LIBRARY] = (uint64_t)(uintptr_t)&printf;
    w.at[LOADER] = (uint64_t)(uintptr_t)__ldso_api.dlopen;
    return sys_write(1, &w, sizeof w) == (int)sizeof w ? 0 : 1;
}

// Runs `SELF mode`, reading `n` records. 1 when all of them came.
static int run(const char *mode, struct where *out, int n) {
    int p[2];
    if (sys_pipe(p) != 0) return 0;
    char *const argv[] = { SELF, (char *)mode, 0 };
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.argv = argv;
    o.stdout_fd = p[1];
    int pid = sys_spawn_opts(SELF, &o);
    sys_close(p[1]);
    size_t want = (size_t)n * sizeof *out, got = 0;
    while (pid > 0 && got < want) {
        int64_t r = sys_read(p[0], (char *)out + got, want - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    sys_close(p[0]);
    int code = -1;
    if (pid > 0) sys_waitpid(pid, &code);
    return got == want && code == 0;
}

static int boot_word(const char *word) {
    struct query_cmdline c;
    QUERY_FOREACH(QUERY_CMDLINE, c, i)
        if (strstr(c.part, word)) return 1;
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "show")) return show();
    if (argc > 1 && !strcmp(argv[1], "exec")) {
        if (show()) return 1;
        execv(SELF, (char *const[]){ SELF, "show", 0 });
        return 2;
    }

    utest_begin("aslr_test", "each run of a program has its own addresses", UTEST_VERDICT_FILE);
    int fixed = boot_word("norandmaps");
    utest_notef("the kernel was booted %s norandmaps", fixed ? "WITH" : "without");

    struct where w[RUNS];
    int ok = 1;
    for (int i = 0; i < RUNS; i++) ok = ok && run("show", &w[i], 1);
    utest_checkf(ok, "%d children said where they are", RUNS);
    for (int k = 0; ok && k < KINDS; k++) {
        int distinct = 0;
        for (int i = 0; i < RUNS; i++) {
            int seen = 0;
            for (int j = 0; j < i; j++) seen |= w[j].at[k] == w[i].at[k];
            distinct += !seen;
        }
        utest_checkf(fixed ? distinct == 1 : distinct >= RUNS / 2,
                     "the %s is at %d addresses in %d runs (0x%llx, 0x%llx)", g_kind[k], distinct,
                     RUNS, (unsigned long long)w[0].at[k], (unsigned long long)w[1].at[k]);
    }

    // exec draws again: the same pid, another program's map.
    struct where e[2];
    ok = run("exec", e, 2);
    utest_check(ok, "a child said where it is before and after exec");
    if (ok) utest_checkf((e[0].at[MAPPING] == e[1].at[MAPPING]) == fixed,
                         "exec %s the mappings (0x%llx, 0x%llx)", fixed ? "keeps" : "moves",
                         (unsigned long long)e[0].at[MAPPING], (unsigned long long)e[1].at[MAPPING]);

    // fork does not: the child has its parent's pointers, and its next
    // mapping goes where the parent's would have.
    uint64_t mine = a_mapping();
    pid_t pid = fork();
    if (pid == 0) _exit(a_mapping() == mine ? 0 : 1);
    int code = -1;
    if (pid > 0) sys_waitpid(pid, &code);
    utest_checkf(mine && code == 0, "a forked child keeps its parent's map (child exit %d)", code);

    // The loader is in the mmap arena and in no mapping of this program's.
    void *page = (void *)((uintptr_t)__ldso_api.dlopen & ~(uintptr_t)4095);
    errno = 0;
    void *over = mmap(page, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    utest_checkf(over == MAP_FAILED && errno == EEXIST, "nothing is mapped over the loader (errno %d)", errno);
    void *hint = mmap(page, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    utest_check(hint != MAP_FAILED && hint != page, "nor by a hint");
    return utest_end();
}
