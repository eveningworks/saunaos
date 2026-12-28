#ifndef LINUX_SHIM_H
#define LINUX_SHIM_H

// The shim: SaunaOS's kernel ABI answered on Linux. One handler per SYS_*
// number, in the kernel's own shape -- three registers in, a value or
// -errno out -- so rt/sys.c and everything above it are the same objects
// both systems run (docs/design/linux-port-design.md).
//
// IT RUNS UNDER THE C LIBRARY, NOT ON IT: a handler may be called before
// %fs is set (SYS_SET_TLS is one), inside malloc() (SYS_SBRK), or between
// fork and exec. So nothing here allocates, touches errno or prints through
// stdio; memory comes from the stack or lx_mmap().
#include <stddef.h>
#include <stdint.h>
#include <asm/unistd.h>
#include "errno.h"
#include "syscall_abi.h"

static inline long lx6(long n, long a, long b, long c, long d, long e, long f) {
    long ret;
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    register long r9 __asm__("r9") = f;
    __asm__ volatile ("syscall" : "=a"(ret)
                      : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                      : "rcx", "r11", "memory");
    return ret;
}
#define LX_ARG(x) ((long)(x))
#define lx0(n) lx6(n, 0, 0, 0, 0, 0, 0)
#define lx1(n, a) lx6(n, LX_ARG(a), 0, 0, 0, 0, 0)
#define lx2(n, a, b) lx6(n, LX_ARG(a), LX_ARG(b), 0, 0, 0, 0)
#define lx3(n, a, b, c) lx6(n, LX_ARG(a), LX_ARG(b), LX_ARG(c), 0, 0, 0)
#define lx4(n, a, b, c, d) lx6(n, LX_ARG(a), LX_ARG(b), LX_ARG(c), LX_ARG(d), 0, 0)
#define lx5(n, a, b, c, d, e) lx6(n, LX_ARG(a), LX_ARG(b), LX_ARG(c), LX_ARG(d), LX_ARG(e), 0)

// Linux's x86-64 numbers for what its headers would define over ours.
#define LX_AT_FDCWD (-100)
#define LX_O_RDONLY 0
#define LX_O_WRONLY 1
#define LX_O_RDWR 2
#define LX_O_CREAT 0100
#define LX_O_EXCL 0200
#define LX_O_NOCTTY 0400
#define LX_O_TRUNC 01000
#define LX_O_APPEND 02000
#define LX_O_NONBLOCK 04000
#define LX_O_DIRECTORY 0200000
#define LX_O_CLOEXEC 02000000
#define LX_SIGCHLD 17

struct lx_dirent64 { uint64_t ino; int64_t off; uint16_t reclen; uint8_t type; char name[]; };

typedef int64_t (*lx_handler)(uint64_t a1, uint64_t a2, uint64_t a3);
#define LX_CALL(name) int64_t lx_##name(uint64_t a1, uint64_t a2, uint64_t a3)

#define LX_PATH_MAX 4096

// path.c -- a SaunaOS path to the host's and back. 0, or -errno.
int lx_path(const char *path, char *out);          // out[LX_PATH_MAX]
int lx_unpath(const char *host, char *out, size_t cap); // its length, or -ERANGE
const char *lx_root(void);                         // the SaunaOS root, no trailing '/'
int lx_runtime_dir(char *out);                     // out[LX_PATH_MAX], made if missing
int lx_env(const char *key, char *out);            // `KEY=`'s value at start-up into out[LX_PATH_MAX]: 1 if set

// shm.c -- the page every program of this session maps: the change
// counters, handed to programs as their clock page. NULL if it cannot be.
struct clock_page *lx_state_page(void);
void lx_shm_moved(void);                          // a shared object came or went
void lx_setting_moved(void);
uint32_t lx_setting_gen(void);

// util.c
size_t lx_len(const char *s);
int lx_cat(char *out, size_t cap, const char *a, const char *b, const char *c); // 0, or -ENAMETOOLONG and what fitted
int lx_starts(const char *s, const char *prefix);
void lx_zero(void *p, size_t n);
void lx_copy(void *d, const void *s, size_t n);
const char *lx_num(int64_t v, char buf[24]);       // decimal, inside `buf`
void lx_say(const char *what, long n);             // one line on stderr, for the porter
void lx_lock(volatile int *l);
void lx_unlock(volatile int *l);
long lx_wait_word(volatile int *word, int seen);   // until it stops being `seen`

// proc.c
int64_t lx_exec_msg(const void *spawn_msg);       // SYS_EXEC: only returns to say why not
// mem.c, for QUERY_SHM
struct query_shm;
int64_t lx_shm_record(unsigned index, struct query_shm *out);

#endif
