// logd -- the persistent log, /var/log/saunaos.log.
//
// WHY THIS EXISTS, and it is not a hypothetical. The kernel ring holds a
// few hundred lines. Twice in one day an intermittent fault destroyed
// its own evidence: a driver polling a device that had gone away logged
// a line a second and flushed a laptop's entire boot log, and the boot
// that mattered could not be diagnosed at all. A ring is the wrong place
// to keep something you will want after the fact.
//
// WHAT IT IS NOT. Not journald: there is no index, no binary store and
// no query language. The file is text, one line each, because every
// breakthrough in that investigation came from reading raw log text with
// `grep` -- and a format only one tool can read would have cost exactly
// the post-mortem this exists to make possible. `cat` is a working
// reader when `log` is broken, which is the property worth protecting.
//
// THE TAG COMES FIRST, then whatever the source said, verbatim:
//
//     [kernel] [0.90] usb: port 2: connected, low-speed
//
// Verbatim because reformatting is lossy and the kernel's boot-relative
// stamp is the most reliable clock this machine has early on, before
// anything has set the time. Tag first and fixed-width so `log -u
// kernel` matches at a fixed offset rather than hunting for a substring
// that a MESSAGE might also contain.
//
// ONE FILE PER BOOT. /var/log/saunaos.log is this boot; the completed ones
// are /var/log/boot/<n>.log, numbered by a counter in /var/lib/logd.seq
// that survives the reboot, oldest deleted past `storage.log.keep`. It
// kept a single rotated file until 2026-09-19, which answers "what did
// the LAST boot say" and nothing further back -- no use at all for a
// fault that shows up on one boot in several, which is what the USB NIC
// wedge is.
//
// TWO SOURCES, ONE FILE: the kernel ring (QUERY_KLOG, bytes) and the
// application ring (QUERY_APPLOG, records -- what a service wrote to a
// stdout the spawn pointed at the log). They are drained on the same
// pass and both carry the same boot-relative stamp, so the file reads
// in order even though nothing merges them by timestamp.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <time.h>
#include "rt/sys.h"
#include "base/usetting.h"
#include "base/uchange.h"   // the settings generation, for free
#include "base/utmppath.h"
#include "query_abi.h"
#include "applog.h"

#define LOG_PATH   "/var/log/saunaos.log"
#define BOOT_DIR   "/var/log/boot"
#define SEQ_PATH   "/var/lib/logd.seq"
#define TAG_W      6                  // "kernel", "toywm ", "netd  "
#define POLL_MS    1000

// HOW OFTEN THE BOOT LOG IS FORCED TO DISK, in polls (POLL_MS each).
// Nothing did at all before this, which is a real gap in a log daemon
// -- systemd-journald's SyncIntervalSec is the same idea. ONE, not two,
// because the gap is not a comfort setting: it is the blind window on
// a machine that resets without warning, and every second of it is a
// second of the failure nobody can see.
//
// VERIFIED ON THE MACHINE THAT LOST THEM, and not in QEMU, which
// cannot show it: a guest power-cut (SIGKILL to QEMU) keeps its log
// either way, because the guest's disk is a host file and host writes
// outlive the process. On the bare-metal ASUS, two boots that ended in
// an unclean reset came back 0 bytes with no header before this and
// 44 KiB each after -- and the first thing that log revealed was the
// deterministic reset it had been hiding (docs/roadmap/bugs.md).
#define SYNC_POLLS 1
#define KEEP_DEFAULT 10

// A PLAUSIBILITY FLOOR, not a correctness check: 2020-01-01. A machine
// with a dead CMOS battery reads 1970, 1980 or 2000, and writing one of
// those as the boot's date is worse than writing nothing -- it looks
// like data. Anything above this was set by SOMETHING, which is all
// this can honestly claim.
#define CLOCK_SANE_EPOCH 1577836800LL

// How far into the kernel's byte stream we have persisted. Absolute,
// counted from the first byte ever logged -- NOT a ring position, which
// moves under a reader (api/klog.h). Comparing it against the `first`
// the kernel reports is how a gap becomes visible instead of silent.
static unsigned long long g_seen;

// The application ring is addressed by SEQUENCE, not by byte, so this
// is the last record persisted rather than an offset. Same gap check:
// compare it against the oldest the kernel still holds.
static unsigned long long g_seq;

static int g_fd = -1;
static unsigned long long g_written;   // bytes in the current file
static unsigned long long g_boot;      // this boot's number
static int g_capped;                   // this boot filled its budget
static int g_dirty;                    // written since the last fsync

// SIGTERM is how init stops a service at shutdown. Dying of it left the
// file at the last once-a-second drain -- on hardware the whole shutdown
// fits inside one poll, so it was all lost. The handler only sets this:
// with no SA_RESTART it also ends the sleep, and the loop drains, says
// so and syncs (journald's last flush on SIGTERM).
static volatile sig_atomic_t g_term;
static void on_term(int sig) { (void)sig; g_term = 1; }

// A tag is padded to TAG_W but may be longer (an application ring tag is
// up to APPLOG_TAG_MAX), so the prefix is sized for the longest.
static void emit(const char *tag, const char *line, unsigned len) {
    if (g_fd < 0 || !len) return;
    char pre[APPLOG_TAG_MAX + 4];
    int n = snprintf(pre, sizeof pre, "[%-*s] ", TAG_W, tag);
    if (n >= (int)sizeof pre) n = (int)sizeof pre - 1;
    if (n > 0) { write(g_fd, pre, (unsigned)n); g_written += (unsigned)n; }
    write(g_fd, line, len);
    write(g_fd, "\n", 1);
    g_written += len + 1;
    g_dirty = 1;
}

// Force what is held to the platter. Cheap when nothing was written,
// which is the common case between polls.
static void log_sync(void) {
    if (g_fd < 0 || !g_dirty) return;
    fsync(g_fd);
    g_dirty = 0;
}

// The cap is read again whenever the settings generation moved (or every
// time, from a kernel that publishes none): lowering it on a machine that
// is filling up takes effect without restarting the daemon.
static unsigned long long cap_bytes(void) {
    static uint32_t seen;
    static unsigned long long cached;
    uint32_t now = uchange_settings();
    if (now && now == seen) return cached;
    int mib = 0;
    if (!usetting_get_int("storage.log.max", &mib)) mib = 8;
    seen = now;
    return cached = (unsigned long long)mib * 1024 * 1024;
}

static int keep_count(void) {
    static uint32_t seen;
    static int cached;
    uint32_t now = uchange_settings();
    if (now && now == seen) return cached;
    int n = 0;
    if (!usetting_get_int("storage.log.keep", &n) || n < 1) n = KEEP_DEFAULT;
    seen = now;
    return cached = n;
}

// ONE FILE PER BOOT, journald's shape: /var/log/boot/<n>.log, numbered by
// a counter that survives the reboot. The pair of files this used to keep
// answered "what did the last boot say" and nothing further back, which is
// the wrong question for a fault that appears on one boot in several.
static void boot_path(char *out, unsigned cap, unsigned long long n) {
    snprintf(out, cap, BOOT_DIR "/%04llu.log", n);
}

static unsigned long long seq_read(void) {
    int fd = open(SEQ_PATH, O_RDONLY);
    if (fd < 0) return 0;
    char buf[24] = {0};
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    return n > 0 ? strtoull(buf, 0, 10) : 0;
}

static void seq_write(unsigned long long v) {
    mkdir("/var/lib", 0755);
    int fd = open(SEQ_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    char buf[24];
    int n = snprintf(buf, sizeof buf, "%llu\n", v);
    if (n > 0) write(fd, buf, (size_t)n);
    // FSYNC, like netheal's counter: a number still in the write-back
    // cache when the machine loses power is a number that never happened,
    // and the next boot would then overwrite the log it was meant to keep.
    fsync(fd);
    close(fd);
}

// A BOOT THAT FILLS ITS SHARE STOPS, rather than evicting the history.
// The alternative -- rotating within the boot, which is what journald
// does -- lets one runaway logger flush every older boot, and that is the
// exact failure the retention exists to survive. The first lines of a
// boot are also where an enumeration fault appears; the tail is the
// cheaper half to lose.
static void budget_check(void) {
    unsigned long long cap = cap_bytes();
    if (!cap || g_capped || g_fd < 0) return;
    unsigned long long budget = cap / (unsigned long long)(keep_count() + 1);
    if (g_written < budget) return;
    char note[128];
    int n = snprintf(note, sizeof note,
                     "logd: boot %llu reached its %llu KiB share of "
                     "storage.log.max -- no further lines are persisted",
                     g_boot, budget / 1024);
    if (n > 0) emit("logd", note, (unsigned)n);
    g_capped = 1;
    close(g_fd);
    g_fd = -1;
}

// THE FIRST LINE OF EVERY BOOT'S FILE: which boot it is, and when it
// started. The NUMBER is the identity and the ORDER -- it comes from a
// counter and cannot lie. The DATE is ADVISORY, because nothing here
// can know whether the clock is right:
//
//   - never set (no RTC battery) -- caught by CLOCK_SANE_EPOCH and
//     written as "clock not set" rather than as 1970.
//   - set but WRONG (dead CMOS, an RTC in local time, a machine off for
//     months) -- undetectable from inside one boot, which is why the
//     counter rather than this is what `log -p N` counts back from.
//     journald splits the same way: a boot ID is the identity and the
//     realtime stamp is a hint, which is why `journalctl --list-boots`
//     can show times that do not sort.
//   - corrected LATER by ntpd -- this is the time at logd's start, so
//     it is pre-correction. Nothing else in the file contradicts it;
//     every other stamp is boot-relative.
//
// `log --list` marks a boot whose date is EARLIER than its
// predecessor's, so a wrong clock is visible instead of quietly
// misleading.
static void write_header(void) {
    char line[96];
    time_t now = time(0);
    int n;
    if ((long long)now < CLOCK_SANE_EPOCH) {
        n = snprintf(line, sizeof line,
                     "logd: boot %llu started -- clock not set", g_boot);
    } else {
        struct tm tm;
        localtime_r(&now, &tm);
        n = snprintf(line, sizeof line,
                     "logd: boot %llu started %04d-%02d-%02d %02d:%02d:%02d",
                     g_boot, tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                     tm.tm_hour, tm.tm_min, tm.tm_sec);
    }
    if (n > 0) emit("logd", line, (unsigned)n);
}

// Split the kernel's byte stream into lines. A read can end mid-line, so
// the tail is held until its newline arrives rather than emitted as a
// short line -- a log that splits messages at arbitrary points is worse
// than one that lags a second.
static char g_line[512];
static unsigned g_line_len;

static void feed(const char *p, unsigned n) {
    for (unsigned i = 0; i < n; i++) {
        if (p[i] == '\n') {
            emit("kernel", g_line, g_line_len);
            g_line_len = 0;
        } else if (g_line_len < sizeof g_line) {
            g_line[g_line_len++] = p[i];
        }
        // A line longer than the buffer is TRUNCATED, not wrapped: the
        // kernel does not emit any, and silently splitting one would
        // invent a second message that was never logged.
    }
}

// One pass over whatever is new. Returns 0 when caught up.
static int drain_klog(void) {
    struct query_klog r;
    if (sys_query_record(QUERY_KLOG, 0, &r, sizeof r) <= 0) return 0;

    if (g_seen < r.first) {
        // BYTES AGED OUT BEFORE WE GOT THEM, and saying so is the whole
        // point of tracking an absolute offset: a gap the reader cannot
        // see is indistinguishable from a quiet machine.
        char note[96];
        int n = snprintf(note, sizeof note,
                         "logd: %llu byte(s) lost before they were persisted",
                         (unsigned long long)(r.first - g_seen));
        if (n > 0) emit("logd", note, (unsigned)n);
        g_seen = r.first;
    }
    if (g_seen >= r.total) return 0;

    unsigned long long off = g_seen - r.first;
    unsigned idx = (unsigned)(off / QUERY_KLOG_DATA);
    unsigned skip = (unsigned)(off % QUERY_KLOG_DATA);
    if (sys_query_record(QUERY_KLOG, idx, &r, sizeof r) <= 0) return 0;
    if (skip >= r.len) return 0;

    feed((const char *)r.data + skip, r.len - skip);
    g_seen += r.len - skip;
    return 1;
}

// The application ring, one record per pass.
//
// A RECORD IS A WRITE, NOT A LINE. Several programs here build one line
// from several writes (`cmd_fail_err()` sends five), so fragments are
// joined until a record says it ended the line -- per TAG, since two
// processes interleave freely and joining by arrival would splice one
// program's line into another's.
#define FRAG_TAGS 4

static struct {
    char tag[16];
    char text[APPLOG_TEXT_MAX * 2];
    unsigned len;
    unsigned long long cs;   // the stamp of the line's FIRST fragment
} g_frag[FRAG_TAGS];

// ONE FILE LINE PER LINE OF TEXT: a single write may carry several, and
// a line after the first would otherwise reach the file with no tag.
static void frag_flush(unsigned i) {
    if (!g_frag[i].len) return;
    char line[sizeof g_frag[0].text + 24];
    for (char *p = g_frag[i].text; *p;) {
        char *nl = strchr(p, '\n');
        unsigned len = nl ? (unsigned)(nl - p) : (unsigned)strlen(p);
        int n = snprintf(line, sizeof line, "[%llu.%02llu] %.*s",
                         g_frag[i].cs / 100, g_frag[i].cs % 100, (int)len, p);
        if (n > 0 && len) emit(g_frag[i].tag, line, (unsigned)n);
        p += len + (nl ? 1 : 0);
    }
    g_frag[i].len = 0;
    g_frag[i].tag[0] = '\0';
}

// The slot for `tag`, evicting the oldest holder if every slot is busy.
// FOUR SLOTS, and a fifth concurrent writer FLUSHES one rather than
// dropping it: a half-line in the file is worse than a late one, but a
// lost line is worse than both.
static unsigned frag_slot(const char *tag) {
    for (unsigned i = 0; i < FRAG_TAGS; i++)
        if (g_frag[i].len && !strcmp(g_frag[i].tag, tag)) return i;
    for (unsigned i = 0; i < FRAG_TAGS; i++)
        if (!g_frag[i].len) { snprintf(g_frag[i].tag, sizeof g_frag[i].tag, "%s", tag); return i; }
    frag_flush(0);
    snprintf(g_frag[0].tag, sizeof g_frag[0].tag, "%s", tag);
    return 0;
}

static int drain_applog(void) {
    struct query_applog a;
    if (sys_query_record(QUERY_APPLOG, 0, &a, sizeof a) <= 0) return 0;

    if (g_seq + 1 < a.oldest) {
        char note[96];
        int n = snprintf(note, sizeof note,
                         "logd: %llu application line(s) lost before "
                         "they were persisted",
                         (unsigned long long)(a.oldest - g_seq - 1));
        if (n > 0) emit("logd", note, (unsigned)n);
        g_seq = a.oldest - 1;
    }
    if (g_seq >= a.total) return 0;

    unsigned idx = (unsigned)(g_seq + 1 - a.oldest);
    if (sys_query_record(QUERY_APPLOG, idx, &a, sizeof a) <= 0) return 0;

    // The stamp is prepended when the line is FLUSHED, from the first
    // fragment's time, because the kernel's own lines carry theirs
    // inside the bytes and the two have to come out looking the same.
    unsigned i = frag_slot(a.tag);
    if (!g_frag[i].len) g_frag[i].cs = a.cs;
    unsigned room = sizeof g_frag[i].text - 1 - g_frag[i].len;
    unsigned take = a.len < room ? a.len : room;
    memcpy(g_frag[i].text + g_frag[i].len, a.text, take);
    g_frag[i].len += take;
    g_frag[i].text[g_frag[i].len] = '\0';
    // A line longer than the buffer is flushed as it stands rather than
    // growing without bound -- the same call feed() makes for the kernel.
    if (a.eol || take < a.len) frag_flush(i);
    g_seq = a.seq;
    return 1;
}

// THE PREVIOUS BOOT'S PANIC GOES AT THE END OF THAT BOOT'S FILE -- the
// tail it lost, since this daemon died with the machine and the kernel's
// last lines never reached the disk. The kernel kept them in its RAM
// store (QUERY_PANIC; kernel/panic_store.h). Only what follows the
// file's last kernel line is appended, so no line is written twice; the
// record is then cleared, which is systemd-pstore's job on Linux. A boot
// that panicked before this daemon started has no file: it gets a number
// and a file of its own.
static void write_kernel_line(int fd, const char *line, unsigned len) {
    char pre[TAG_W + 4];
    int n = snprintf(pre, sizeof pre, "[%-*s] ", TAG_W, "kernel");
    if (n > 0) write(fd, pre, (unsigned)n);
    write(fd, line, len);
    write(fd, "\n", 1);
}

// The previous boot's record, or no text.
static struct { char *text; struct query_panic q; } g_panic;

static void panic_load(void) {
    struct query_panic *q = &g_panic.q;
    if (sys_query_record(QUERY_PANIC, 0, q, sizeof *q) <= 0) return;
    char *text = malloc(q->total + 1);
    if (!text) return;
    unsigned got = 0;
    for (unsigned i = 0; got < q->total; i++) {
        if (sys_query_record(QUERY_PANIC, i, q, sizeof *q) <= 0 || !q->len) break;
        memcpy(text + got, q->data, q->len);
        got += q->len;
    }
    text[got] = 0;
    g_panic.text = text;
}

#define TAIL_MAX (64 * 1024)

// Where in the record the file stops: just past the file's last kernel
// line, or 0 when the file has none or the record begins after it. -1
// when the file is ANOTHER boot's: the one that panicked never got as far
// as this daemon, so the newest file is the boot before it. Its last
// kernel line is then not in the record, though the record goes back to
// its boot's first line or is younger than that line.
static int already_filed(const char *path) {
    const char *text = g_panic.text;
    int fd = open(path, O_RDONLY);
    char *tail = fd >= 0 ? malloc(TAIL_MAX) : 0;
    if (!tail) { if (fd >= 0) close(fd); return 0; }
    off_t end = lseek(fd, 0, SEEK_END);
    lseek(fd, end > TAIL_MAX - 1 ? end - (TAIL_MAX - 1) : 0, SEEK_SET);
    int n = 0, r;
    while (n < TAIL_MAX - 1 && (r = read(fd, tail + n, (size_t)(TAIL_MAX - 1 - n))) > 0) n += r;
    close(fd);
    tail[n] = 0;
    char key[TAG_W + 4];
    snprintf(key, sizeof key, "[%-*s] ", TAG_W, "kernel");
    char *last = 0;
    for (char *p = strstr(tail, key); p; p = strstr(p + 1, key)) last = p;
    char *line = last ? last + strlen(key) : 0;
    char *nl = line ? strchr(line, '\n') : 0;
    int at = 0;
    if (nl) {
        nl[1] = 0;                        // the line, with its newline
        const char *hit = 0;
        for (const char *p = strstr(text, line); p; p = strstr(p + 1, line)) hit = p;
        const char *banner = strstr(text, "SaunaOS kernel "), *first_nl = strchr(text, '\n');
        unsigned long long secs = line[0] == '[' ? strtoull(line + 1, 0, 10) : 0;
        if (hit) at = (int)(hit - text) + (int)strlen(line);
        else if ((banner && first_nl && banner < first_nl) ||
                 secs > g_panic.q.uptime_ns / 1000000000ull) at = -1;
    }
    free(tail);
    return at;
}

static void write_logd_line(int fd, const char *line) {
    char pre[TAG_W + 4];
    int n = snprintf(pre, sizeof pre, "[%-*s] ", TAG_W, "logd");
    if (n > 0) write(fd, pre, (unsigned)n);
    write(fd, line, strlen(line));
    write(fd, "\n", 1);
}

// `own` when `path` is a file of this record's own rather than the dead
// boot's: it gets a header, which `log --list` shows.
static void file_panic(const char *path, unsigned long long boot, unsigned from, int own) {
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND);
    if (fd < 0) return;
    char line[160];
    if (own) {
        snprintf(line, sizeof line, "logd: boot %llu started -- panicked before its log began", boot);
        write_logd_line(fd, line);
    }
    snprintf(line, sizeof line,
             "logd: THIS BOOT PANICKED -- the rest was recovered from the kernel's "
             "RAM store on the next boot (build %s, up %llus)",
             g_panic.q.build, (unsigned long long)(g_panic.q.uptime_ns / 1000000000ull));
    write_logd_line(fd, line);
    const char *p = g_panic.text + from;
    while (*p) {
        const char *nl = strchr(p, '\n');
        unsigned len = nl ? (unsigned)(nl - p) : (unsigned)strlen(p);
        write_kernel_line(fd, p, len);
        p += len + (nl ? 1 : 0);
    }
    fsync(fd);
    close(fd);

    usetting_set("kernel.panic_record", "clear");
    int n = snprintf(line, sizeof line,
                     "logd: boot %llu PANICKED -- its last kernel lines are at the end of %s",
                     boot, path);
    if (n > 0) emit("logd", line, (unsigned)n);
}

int main(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_term;   // no SA_RESTART: the poll's sleep must end
    sigaction(SIGTERM, &sa, 0);

    if (!cap_bytes()) {
        // 0 means the maintainer asked for no logging. Exiting cleanly
        // is the honest answer -- init reports a one-shot that returned
        // 0 as `done`, and a daemon that stayed up doing nothing would
        // read as working.
        sys_eprint("logd: storage.log.max is 0 -- logging disabled\n");
        return 0;
    }

    // THE PREVIOUS BOOT'S FILE FIRST: this boot's log belongs beside the
    // last one, not on top of it. The file still at LOG_PATH is whatever
    // the boot before this one wrote, so it is filed under ITS number.
    mkdir("/var/log", 0755);
    mkdir(BOOT_DIR, 0755);
    unsigned long long last = seq_read();
    char path[64];

    // A LOG WITH NO COUNTER (logd.seq lost) is still a boot somebody may
    // be trying to read: filed as boot 1, never opened O_TRUNC.
    struct stat st;
    if (!last && stat(LOG_PATH, &st) == 0) last = 1;
    if (last) {
        boot_path(path, sizeof path, last);
        rename(LOG_PATH, path);
    }
    panic_load();
    int from = 0, own = 0;
    if (g_panic.text) {
        from = last ? already_filed(path) : -1;
        own = from < 0;
        if (own) { last++; from = 0; }
    }
    g_boot = last + 1;
    seq_write(g_boot);

    // PRUNE DOWNWARDS, a few past the boundary, so LOWERING storage.log.keep
    // takes effect instead of stranding the files above the new limit
    // forever -- there is no directory walk here on purpose, since the
    // numbering already says which file is which.
    int keep = keep_count();
    for (int i = 0; i < 8; i++) {
        unsigned long long drop = (unsigned long long)keep + (unsigned long long)i;
        if (last <= drop) break;
        boot_path(path, sizeof path, last - drop);
        unlink(path);
    }

    g_fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_TRUNC);
    if (g_fd < 0) { sys_eprint("logd: cannot open " LOG_PATH "\n"); return 1; }
    write_header();
    if (g_panic.text) {
        boot_path(path, sizeof path, last);   // the prune loop reused it
        file_panic(path, last, (unsigned)from, own);
        free(g_panic.text);
    }
    // THE HEADER GOES DOWN AT ONCE. A boot that dies before the first
    // periodic sync should still be identifiable rather than filed as
    // "(no header)", which is what both lost boots looked like.
    log_sync();

    // FROM THE OLDEST BYTE STILL RETAINED, not from now: everything the
    // kernel logged before this daemon started is exactly the part
    // worth keeping, and it is still in the ring at this point.
    struct query_klog r;
    if (sys_query_record(QUERY_KLOG, 0, &r, sizeof r) > 0) g_seen = r.first;
    struct query_applog a;
    if (sys_query_record(QUERY_APPLOG, 0, &a, sizeof a) > 0) g_seq = a.oldest - 1;

    unsigned polls = 0;
    for (;;) {
        while (drain_klog()) { }
        while (drain_applog()) { }
        // A program that never terminated its last line would otherwise
        // hold it forever. Once the ring is drained there is nothing
        // more coming this second, so write what is held.
        for (unsigned i = 0; i < FRAG_TAGS; i++) frag_flush(i);
        budget_check();
        if (g_term) {
            // THE LAST LINE OF A CLEAN SHUTDOWN, so a file that ends
            // without it ended in a cut or a hang. What is logged after
            // this (the services init stops later, its final kill, the
            // power-off) only the serial console sees.
            static const char bye[] = "logd: stopping (SIGTERM) -- this boot's log ends here";
            emit("logd", bye, sizeof bye - 1);
            log_sync();
            return 0;
        }
        if (++polls >= SYNC_POLLS) { log_sync(); polls = 0; }
        sys_sleep_ms(POLL_MS);
    }
}
