// Time, sound, settings, the registry of kernel facts, and who is asking.
#include "shim.h"
#include "caltime.h"
#include "cred_abi.h"
#include "proc_info.h"
#include "query_abi.h"
#include "setting_abi.h"
#include "sound_abi.h"
#include <asm/statfs.h>

struct lx_ts { int64_t sec, nsec; };
#define REALTIME 0
#define MONOTONIC 1

// --- time ---------------------------------------------------------------------------

static uint64_t now_ns(void) {
    struct lx_ts t;
    lx2(__NR_clock_gettime, MONOTONIC, &t);
    return (uint64_t)t.sec * 1000000000ull + (uint64_t)t.nsec;
}

LX_CALL(monotonic_ns) { (void)a1; (void)a2; (void)a3; return (int64_t)now_ns(); }
LX_CALL(ticks) { (void)a1; (void)a2; (void)a3; return (int64_t)(now_ns() / (1000000000ull / USER_HZ)); }

LX_CALL(gettime) {
    (void)a2; (void)a3;
    struct lx_ts t;
    long rc = lx2(__NR_clock_gettime, REALTIME, &t);
    if (rc == 0) cal_epoch_to_rtc((uint64_t)t.sec, (struct rtc_time *)a1);
    return rc;
}

LX_CALL(sleep) {
    (void)a2; (void)a3;
    int ms = (int)a1;
    if (ms < 0 || ms > SYS_SLEEP_MAX_MS) return -EINVAL;
    if (!ms) return lx0(__NR_sched_yield);
    struct lx_ts t = { ms / 1000, (ms % 1000) * 1000000l };
    return lx2(__NR_nanosleep, &t, 0);
}

LX_CALL(getrandom) {
    (void)a3;
    return a2 > SYS_GETRANDOM_MAX ? -EINVAL : lx3(__NR_getrandom, a1, a2, 0);
}

// --- who ------------------------------------------------------------------------------

LX_CALL(getcred) {
    struct cred_info *c = (struct cred_info *)a1;
    lx_zero(c, sizeof *c);
    long rc = lx3(__NR_getresuid, &c->ruid, &c->euid, &c->suid);
    if (rc == 0) rc = lx3(__NR_getresgid, &c->rgid, &c->egid, &c->sgid);
    if (rc < 0) return rc;
    long n = lx2(__NR_getgroups, 0, 0);
    c->ngroups = n > 0 ? (uint32_t)n : 0;
    c->flags = CRED_SEAT | CRED_PERM_ENFORCE;      // at the machine, and held to file modes
    if (!a2 || !a3 || n <= 0) return 0;
    // The first of them that fit: Linux refuses a list too short for all.
    size_t bytes = (size_t)n * sizeof(uint32_t);
    long all = lx6(__NR_mmap, 0, (long)bytes, 3, 0x22, -1, 0);
    if (all < 0 && all > -4096) return all;
    rc = lx2(__NR_getgroups, n, all);
    if (rc > 0) lx_copy((void *)a2, (void *)all, (a3 < (uint64_t)rc ? a3 : (uint64_t)rc) * sizeof(uint32_t));
    lx2(__NR_munmap, all, bytes);
    return rc < 0 ? rc : 0;
}

// SAUNAOS'S PROCESSES ARE THE ONES RUNNING FROM THIS ROOT AS THIS PERSON:
// this program first, then the rest in /proc's order. The clipboard and the
// channels look a peer up here to decide whether to trust it, so leaving the
// others out would read as "that process is gone". No threads, and none of
// what Linux keeps to itself (a wait's reason, delays).

static uint64_t number(const char **p) {
    uint64_t v = 0;
    while (**p == ' ') (*p)++;
    while (**p >= '0' && **p <= '9') v = v * 10 + (uint64_t)(*(*p)++ - '0');
    return v;
}

// /proc/<pid>/<file> into `out`, NUL-terminated: its length, or -errno.
static long proc_file(int pid, const char *file, int link, char *out, size_t cap) {
    char path[64], num[24];
    lx_cat(path, sizeof path, "/proc/", lx_num(pid, num), file);
    long n;
    if (link) n = lx3(__NR_readlink, path, out, cap - 1);
    else {
        long fd = lx3(__NR_open, path, LX_O_RDONLY | LX_O_CLOEXEC, 0);
        if (fd < 0) return fd;
        n = lx3(__NR_read, fd, out, cap - 1);
        lx1(__NR_close, fd);
    }
    if (n >= 0) out[n] = '\0';
    return n;
}

static int fill_proc(int pid, struct proc_info *p) {
    char exe[LX_PATH_MAX], stat[1024];
    const char *root = lx_root();
    size_t rn = lx_len(root);
    if (proc_file(pid, "/exe", 1, exe, sizeof exe) < 0 || !lx_starts(exe, root) || exe[rn] != '/') return 0;
    if (proc_file(pid, "/stat", 0, stat, sizeof stat) <= 0) return 0;
    lx_zero(p, sizeof *p);
    size_t base = 0;
    for (size_t i = 0; exe[i]; i++) if (exe[i] == '/') base = i + 1;
    for (int i = 0; i < PROC_NAME_MAX - 1 && exe[base + (size_t)i]; i++) p->name[i] = exe[base + (size_t)i];
    // "pid (name) S ppid pgrp session ...": from the LAST ')', since a name may hold one.
    const char *at = stat;
    for (const char *c = stat; *c; c++) if (*c == ')') at = c + 1;
    while (*at == ' ') at++;
    char st = *at ? *at++ : 'R';
    p->pid = p->tgid = pid;
    p->ppid = (int32_t)number(&at);
    p->pgid = (int32_t)number(&at);
    p->session = (uint32_t)number(&at);
    for (int skip = 7; skip--; ) { while (*at == ' ') at++; while (*at && *at != ' ') at++; }
    p->cpu_ns = (number(&at) + number(&at)) * (1000000000ull / 100);   // clock ticks, 100 a second
    p->state = st == 'R' ? PROC_STATE_RUNNING : st == 'T' || st == 't' ? PROC_STATE_STOPPED
             : st == 'Z' || st == 'X' ? PROC_STATE_ZOMBIE : PROC_STATE_BLOCKED;
    p->ready = 1;
    p->uid = p->euid = (uint32_t)lx0(__NR_getuid);
    p->gid = p->egid = (uint32_t)lx0(__NR_getgid);
    p->cred_flags = CRED_SEAT | CRED_PERM_ENFORCE;
    return 1;
}

LX_CALL(proc_info) {
    (void)a3;
    struct proc_info *p = (struct proc_info *)a2;
    int64_t index = (int64_t)a1, me = lx0(__NR_getpid);
    if (index < 0) return -EINVAL;
    if (index == 0) {
        if (!fill_proc((int)me, p)) return -ESRCH;
        struct lx_ts t;          // its own time is asked for by clock(): to the nanosecond
        lx2(__NR_clock_gettime, 2 /* CLOCK_PROCESS_CPUTIME_ID */, &t);
        p->cpu_ns = (uint64_t)t.sec * 1000000000ull + (uint64_t)t.nsec;
        return 0;
    }
    long fd = lx3(__NR_open, "/proc", LX_O_RDONLY | LX_O_DIRECTORY | LX_O_CLOEXEC, 0);
    if (fd < 0) return fd;
    char buf[4096] __attribute__((aligned(8)));
    long n;
    int found = 0;
    while (!found && (n = lx3(__NR_getdents64, fd, buf, sizeof buf)) > 0)
        for (long at = 0; at < n && !found; ) {
            const struct lx_dirent64 *e = (const struct lx_dirent64 *)(buf + at);
            at += e->reclen;
            const char *d = e->name;
            int pid = (int)number(&d);
            // Another person's /proc/<pid>/exe does not read, so none of theirs is listed.
            if (pid > 0 && !*d && pid != me && fill_proc(pid, p) && !--index) found = 1;
        }
    lx1(__NR_close, fd);
    return found ? 0 : -ESRCH;
}

// --- the sandbox --------------------------------------------------------------------
//
// NOT HELD YET: accepted, so a program that refuses to run unsandboxed runs,
// and nothing is kept out. Landlock is unveil()'s shape and seccomp
// pledge()'s (docs/design/linux-port-design.md).
LX_CALL(pledge) { (void)a1; (void)a2; (void)a3; return 0; }
LX_CALL(unveil) { (void)a1; (void)a2; (void)a3; return 0; }
LX_CALL(set_abort_msg) { (void)a1; (void)a2; (void)a3; return 0; }   // no crash report reads it

LX_CALL(prctl) {
    (void)a3;
    if (a1 == PR_SET_DUMPABLE) return lx2(__NR_prctl, 4, a2 != 0);
    if (a1 == PR_GET_DUMPABLE) return lx1(__NR_prctl, 3) != 0;
    return a1 == PR_SET_IOWATCH ? 0 : -EINVAL;      // the watch is a debugging aid of SaunaOS's kernel
}

// --- settings: SaunaOS's kernel has a registry of its own; here it holds one -------------
//
// The time zone, because libc asks the kernel itself for it (tz.c), and it is
// the host's: /etc/localtime leads to .../America/New_York, and
// /etc/timezones calls that row "newyork".

static int host_zone(char *out, size_t cap) {
    char link[LX_PATH_MAX];
    long n = lx3(__NR_readlink, "/etc/localtime", link, sizeof link - 1);
    if (n <= 0) return 0;
    size_t at = 0, base = 0;
    link[n] = '\0';
    for (size_t i = 0; link[i]; i++) if (link[i] == '/') base = i + 1;
    for (const char *p = link + base; *p && at + 1 < cap; p++)
        if (*p != '_' && *p != '-') out[at++] = *p >= 'A' && *p <= 'Z' ? (char)(*p + 32) : *p;
    out[at] = '\0';
    return at > 0;
}

static int same(const char *a, const char *b) { return lx_starts(a, b) && lx_len(a) == lx_len(b); }

LX_CALL(setting) {
    (void)a2; (void)a3;
    struct setting_msg *m = (struct setting_msg *)a1;
    int64_t rc = -ENOENT;
    switch (m->op) {
    case SETTING_OP_COUNT:
    case SETTING_OP_FILE_COUNT:
    case SETTING_OP_PERSON_COUNT: m->count = 0; rc = 0; break;
    case SETTING_OP_TOUCH: lx_setting_moved(); rc = 0; break;
    // WATCH is refused, below: it asks the kernel to wake a word when a setting
    // moves, and nobody here would. A caller told no polls the counter instead.
    case SETTING_OP_RELOAD:
    case SETTING_OP_REVERT: rc = 0; break;
    case SETTING_OP_GET:
        if (same(m->name, "system.timezone") && host_zone(m->value, sizeof m->value)) {
            m->type = SETTING_ABI_TYPE_STRING;
            rc = 0;
        }
        break;
    default: break;
    }
    m->generation = lx_setting_gen();
    return rc;
}

// --- facts ------------------------------------------------------------------------------
//
// SYS_QUERY's classes. A class of SaunaOS's hardware or kernel has no records
// here, which every reader takes as "none on this machine"; any other class
// nobody answers is said once on stderr, because a caller's silence about it
// can be a clock that never moves.

static int64_t clock_record(struct query_clock *c) {
    struct lx_ts t;
    lx_zero(c, sizeof *c);
    lx2(__NR_clock_gettime, REALTIME, &t);
    c->utc = (uint64_t)t.sec;
    c->utc_ns = (uint64_t)t.sec * 1000000000ull + (uint64_t)t.nsec;
    c->monotonic_ns = now_ns();
    lx_cat(c->source, sizeof c->source, "linux", 0, 0);
    return (int64_t)sizeof *c;
}

// The one mount a program is shown: the disk its files are on.
static int64_t fs_record(struct query_fsinfo *f) {
    struct statfs st;
    lx_zero(f, sizeof *f);
    long rc = lx2(__NR_statfs, lx_root(), &st);
    if (rc < 0) return rc;
    f->total_bytes = (uint64_t)st.f_blocks * (uint64_t)st.f_bsize;
    f->used_bytes = f->total_bytes - (uint64_t)st.f_bavail * (uint64_t)st.f_bsize;
    f->flags = QUERY_FS_MOUNTED | QUERY_FS_PERSISTENT | QUERY_FS_ROOT;
    lx_cat(f->name, sizeof f->name, "linux", 0, 0);
    lx_cat(f->point, sizeof f->point, "/", 0, 0);
    return (int64_t)sizeof *f;
}

static int64_t record(unsigned cls, unsigned index, void *out) {
    switch (cls) {
    case QUERY_CLOCK:  return index ? 0 : clock_record(out);
    case QUERY_FSINFO: return index ? 0 : fs_record(out);
    case QUERY_SHM:    return lx_shm_record(index, out);
    case QUERY_PROVIDERS: case QUERY_BLKDEV: case QUERY_CPUS: case QUERY_DEVEVENT: case QUERY_DRIVER:
    case QUERY_MODULE: case QUERY_NETDEV: case QUERY_PARTITION: case QUERY_PARTTABLE: case QUERY_PCIDEV:
    case QUERY_POWER_SUPPLY: case QUERY_POWER: case QUERY_SOUND: case QUERY_USB: case QUERY_USBDESC:
    case QUERY_DISPLAY: case QUERY_FIRMWARE: case QUERY_CMDLINE: case QUERY_APPLOG: case QUERY_KLOG: case QUERY_REMOTESESS:
        return 0;
    default: break;
    }
    static uint8_t said[256];
    if (cls < sizeof said && !__atomic_exchange_n(&said[cls], 1, __ATOMIC_RELAXED))
        lx_say("no answer for query class", (long)cls);
    return -ENOENT;
}

LX_CALL(query) {
    (void)a2; (void)a3;
    struct query_msg *m = (struct query_msg *)a1;
    if (m->op != QUERY_OP_RECORD) return -ENOENT;     // the field registry is the kernel's own
    union { struct query_clock c; struct query_fsinfo f; struct query_shm s; } r;
    int64_t n = record(m->cls, m->index, &r);
    if (n < 0) return n;
    if (n > (int64_t)m->len) n = m->len;
    if (n > 0) lx_copy((void *)(uintptr_t)m->buf, &r, (size_t)n);
    m->returned = (uint32_t)n;
    return 0;
}

// --- what this machine has none of, for now -------------------------------------------------

LX_CALL(snd_open) { (void)a1; (void)a2; (void)a3; return -ENODEV; }   // stage 2: SDL3's audio
LX_CALL(snd_ctl)  { (void)a1; (void)a2; (void)a3; return -ENODEV; }
LX_CALL(open_ctty) { (void)a1; (void)a2; (void)a3; return lx3(__NR_open, "/dev/tty", LX_O_RDWR, 0); }
LX_CALL(notify_ready) { (void)a1; (void)a2; (void)a3; return 0; }      // init's question, and there is no init
// The kernel's own window calls (a console font, a leased frame): the caller
// takes the compositor's instead.
LX_CALL(win_request) { (void)a1; (void)a2; (void)a3; return -ENOSYS; }
