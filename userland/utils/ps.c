// `ps` -- what is running, and who started it.
//
// A real ring-3 ELF in /bin driven by SYS_PROC_INFO, like `lscpu` and
// `lspci` beside it, rather than a kernel shell builtin. Two reasons
// that matters here: the same binary answers from the physical shell
// (through PATH) and from the ring-3 Terminal, and it is the shape
// docs/design/init-design.md's stage 5 wants every kernel-shell command to end
// up in -- so building it kernel-side would have been building
// something that has to move again.
//
// **The PPID column is the point.** The process tree gained parent
// links (stage 0) and init gained a pid to adopt orphans to (stage 1),
// and until this there was no way to SEE either from a shell: a ppid
// existed in the ABI with no reader. `--tree` draws it.
//
// Enumeration is by SLOT, and an empty slot is a SUCCESSFUL report of
// pid 0 rather than an error -- so this skips rather than stopping, per
// SYS_PROC_INFO's own ABI comment.
//
// **It cannot see ITSELF when typed at the physical shell**, and that
// is not a bug in the listing: the kernel shell runs a /bin binary
// through the legacy blocking loader, which has no procs[] slot at all,
// so there is nothing in the table to report. Spawned properly (`spawn
// /bin/ps`, or from the ring-3 Terminal) it appears like anything
// else.
#include <stdint.h>
#include "rt/sys.h"
#include <string.h>
#include <stdio.h>
#include "proc_info.h"
#include "sandbox_abi.h"
#include "cred_abi.h"     // CRED_RIGHT_WORDS
#include <unistd.h>
#include <stdlib.h>
#include <sched.h>
#include "base/uargs.h"
#include "base/uusername.h"

static int o_tree, o_threads, o_sched, o_sandbox, o_ascii, o_delay, o_user;


static void put(const char *s) { write(1, s, strlen(s)); }

static const char *state_name(uint32_t s) {
    switch (s) {
        case PROC_STATE_READY:   return "ready";
        case PROC_STATE_RUNNING: return "run";
        case PROC_STATE_BLOCKED: return "block";
        case PROC_STATE_ZOMBIE:  return "zombie";
        case PROC_STATE_STOPPED: return "stopped";
        default:                 return "?";
    }
}

static const char *wait_name(uint32_t w) {
    switch (w) {
        case PROC_WAIT_EVENT: return "event";
        case PROC_WAIT_PIPE:  return "pipe";
        case PROC_WAIT_CHILD: return "child";
        case PROC_WAIT_TIMER: return "timer";
        case PROC_WAIT_KEY:   return "key";
        case PROC_WAIT_TTY:   return "tty";
        case PROC_WAIT_THREAD: return "thread";
        case PROC_WAIT_NET:   return "net";
        case PROC_WAIT_FUTEX: return "futex";
        case PROC_WAIT_SIGNAL: return "signal";
        case PROC_WAIT_LOCK:  return "lock";
        case PROC_WAIT_DISK:  return "disk";
        default:              return "?";
    }
}

// The STATE column: `block(pipe)` rather than a bare `block`.
//
// **INSIDE THE STATE, NOT BESIDE IT.** Linux's `ps` puts this in a
// separate WCHAN column naming the kernel symbol being slept on
// (`ps -o stat,wchan`), which is the right shape when the answer is one
// of hundreds of addresses. Here there are five reasons and every one of
// them is meaningless in any other state, so a seventh column would be
// blank on every runnable row and would cost width an 80-column console
// does not have. One column, one fact.
//
// An unknown reason prints `block(?)` rather than a number: this is a
// ring-3 binary reading an enumeration the kernel owns, and a kernel
// that gained a sixth reason without teaching this one about it should
// say so visibly. The `procinfo` KTESTs are what make that a rare sight.
static void fmt_state(const struct proc_info *p, char *out, int cap) {
    if (p->state != PROC_STATE_BLOCKED || p->wait_reason == PROC_WAIT_NONE) {
        snprintf(out, cap, "%s", state_name(p->state));
        return;
    }
    snprintf(out, cap, "block(%s)", wait_name(p->wait_reason));
}

// CPU time as seconds with two decimals. Milliseconds would be the
// obvious unit and is the wrong one: cpu_ns is CUMULATIVE over a
// process's whole life, so a long-lived desktop reads in the thousands
// and the column stops being scannable.
static void fmt_cpu(uint64_t ns, char *out, int cap) {
    uint64_t cs = ns / 10000000ull; // centiseconds
    snprintf(out, cap, "%u.%u%u", (unsigned)(cs / 100),
             (unsigned)((cs / 10) % 10), (unsigned)(cs % 10));
}

// The branch drawn in front of a name in --tree. `prefix` is what every
// ANCESTOR contributed -- a vertical guide where that ancestor still has
// siblings below it, blanks where it was the last -- and the caller adds
// this row's own connector. ASCII, not the box-drawing characters this
// would otherwise want: the font draws 101 glyphs (api/font_ttf.h) and
// none of them is a line, so `|` and a backtick is the whole palette.
// pstree -A is the same drawing for the same reason.
static void print_row(const struct proc_info *p, const char *prefix) {
    // Every column goes through %Ns, including the numeric ones: kfmt's
    // numeric width ZERO-pads (`%5u` of 1 is "00001"), which is right
    // for a timestamp and wrong for a table. Formatting the number
    // first and padding it as a STRING is how you get a right-aligned
    // column here.
    char pid[12], ppid[12], pgid[12], state[16], cpu[24], mem[24], sched[24], delay[48],
         line[280];
    snprintf(pid, sizeof pid, "%u", (unsigned)p->pid);
    snprintf(ppid, sizeof ppid, "%u", (unsigned)p->ppid);
    snprintf(pgid, sizeof pgid, "%u", (unsigned)p->pgid);
    fmt_state(p, state, sizeof state);
    fmt_cpu(p->cpu_ns, cpu, sizeof cpu);
    snprintf(mem, sizeof mem, "%u", (unsigned)(p->mem_bytes / 1024));
    sched[0] = '\0';
    // procps' letters: TS for the fair class, FF and RR for realtime.
    if (o_sched) {
        char rt[8], ni[8];
        snprintf(rt, sizeof rt, "%u", (unsigned)p->rt_prio);
        snprintf(ni, sizeof ni, "%d", (int)p->nice);
        snprintf(sched, sizeof sched, " %3s %6s %3s",
                 p->policy == SCHED_FIFO ? "FF" : p->policy == SCHED_RR ? "RR" : "TS",
                 p->policy == SCHED_OTHER ? "-" : rt, ni);
    }
    // Linux getdelays' three: waited on the disk, on a kernel lock, and
    // runnable but not running. Seconds, as CPU(s) is.
    delay[0] = '\0';
    if (o_delay) {
        char d[24], l[24], r[24];
        fmt_cpu(p->delay_disk_ns, d, sizeof d);
        fmt_cpu(p->delay_lock_ns, l, sizeof l);
        fmt_cpu(p->delay_runq_ns, r, sizeof r);
        snprintf(delay, sizeof delay, " %8s %8s %8s", d, l, r);
    }

    // A THREAD IS NAMED IN BRACES, because it has no name of its own:
    // it carries its leader's, so `tosh` twice in a listing would look
    // like two shells rather than one with a thread. `htop` colours
    // them instead, which a text column cannot.
    // procps' USER is the EFFECTIVE user, the one a permission check reads.
    char user[24];
    user[0] = '\0';
    if (o_user) snprintf(user, sizeof user, " %-8s", uusername(p->euid, 9));
    snprintf(line, sizeof line, "%5s%s %5s %5s %-12s %8s %8s%s%s  %s%s%s%s",
             pid, user, ppid, pgid, state, cpu, mem, sched, delay, prefix ? prefix : "",
             p->tgid == p->pid ? "" : "{", p->name,
             p->tgid == p->pid ? "" : "}");
    put(line);
    // LAST, after the name, because it is the one column with no width:
    // OpenBSD's `ps -o pledge` prints the words the same way.
    if (o_sandbox) {
        static const char *const words[] = PROMISE_WORDS;
        put("  ");
        if (p->promises == PROMISE_ALL) {
            put("-");
        } else if (!p->promises) {
            put("(nothing)");
        } else {
            int first = 1;
            for (unsigned i = 0; i < sizeof words / sizeof words[0]; i++) {
                if (!(p->promises & (1u << i))) continue;
                if (!first) put(" ");
                put(words[i]);
                first = 0;
            }
        }
        // ...and a right it holds without being root (a service's Rights=),
        // each as `+word`: what its identity may do past its promises.
        static const char *const rights[] = CRED_RIGHT_WORDS;
        for (unsigned i = 0; i < sizeof rights / sizeof rights[0]; i++)
            if (p->cred_flags & (CRED_RIGHT_FIRST << i)) { put(" +"); put(rights[i]); }
    }
    put("\n");
}

static void header(void) {
    // PGID is beside PPID because the two answer different questions
    // that look alike: the parent is who STARTED it, the group is what a
    // signal REACHES. `kill -TERM -<pgid>` and Ctrl-C act on the second,
    // and neither was visible from a shell before.
    //
    // STATE is twelve wide because the longest thing it holds is
    // `block(child)` -- widened rather than truncated, since it is the
    // one column here whose tail is the whole content.
    put(o_user ? "  PID USER      PPID  PGID STATE          CPU(s)   MEM(K)"
               : "  PID  PPID  PGID STATE          CPU(s)   MEM(K)");
    if (o_sched) put(" CLS RTPRIO  NI");
    if (o_delay) put("  DISK(s)  LOCK(s)  RUNQ(s)");
    put("  NAME");
    put(o_sandbox ? "  PLEDGE\n" : "\n");
}

// Reads the whole table once. A snapshot rather than a slot-at-a-time
// walk because --tree has to look at every row before drawing any of
// them, and because a table that changes under a walk would otherwise
// print a child above the parent it names.
static int snapshot(struct proc_info *out, int cap, int with_threads) {
    int n = 0;
    struct proc_info info;
    for (int i = 0; n < cap && sys_proc_info(i, &info) == 0; i++) {
        if (info.pid == 0) continue; // empty slot -- skip, never stop
        // HIDDEN BY DEFAULT, as in every Unix ps: a program's threads
        // are an implementation detail of that program, and a listing
        // that shows six of them where a person expects one process is
        // a worse default than one that needs a flag.
        if (!with_threads && info.tgid != info.pid) continue;
        out[n++] = info;
    }
    return n;
}

// Depth-first, printing every child of `parent` under it. O(n^2) over
// the live processes -- a real tree walk would need a child list the ABI
// does not carry.
// THE LAST CHILD IS DRAWN DIFFERENTLY, which is the whole reason to draw
// branches rather than indent: a corner (a backtick under --ascii)
// closes a subtree, so a reader can see where one ends. Plain indentation cannot express that at all.
// Finding it needs a look ahead, since the ABI carries no child list.
static int last_child(const struct proc_info *procs, int n, int parent, int i) {
    for (int j = i + 1; j < n; j++)
        if (procs[j].ppid == parent) return 0;
    return 1;
}

// `tree`'s lines, as `pstree -U` draws them; --ascii is `pstree -A`'s.
// Both are four columns, so a listing lines up the same either way.
static const char *branch(int last, int guide) {
    if (o_ascii) return guide ? (last ? "    " : "|   ") : (last ? "`-- " : "|-- ");
    return guide ? (last ? "    " : "\u2502   ") : (last ? "\u2514\u2500\u2500 " : "\u251c\u2500\u2500 ");
}

static void print_tree(struct proc_info *procs, int n, int parent, int depth,
                       const char *prefix) {
    char self[128], next[128];   // 8 levels of a 3-byte line and 3 spaces, and the branch
    for (int i = 0; i < n; i++) {
        if (procs[i].ppid != parent) continue;
        int last = last_child(procs, n, parent, i);

        // A ROOT HAS NO CONNECTOR. Drawing one would put a branch in
        // front of init with nothing above it to branch from.
        if (depth == 0) {
            print_row(&procs[i], "");
            k_snprintf(next, sizeof next, "%s", "");
        } else {
            k_snprintf(self, sizeof self, "%s%s", prefix, branch(last, 0));
            print_row(&procs[i], self);
            // What this row contributes to its OWN children's prefix: a
            // guide while it still has siblings coming, blanks once it
            // is the last -- otherwise a vertical line runs down the
            // page past a subtree that has already closed.
            k_snprintf(next, sizeof next, "%s%s", prefix, branch(last, 1));
        }

        // A process cannot be its own parent (scheduler_reparent()
        // refuses it), so this cannot recurse forever -- but bound the
        // depth anyway rather than trusting a value that crossed the
        // syscall boundary. The prefix is bounded with it: 8 levels of
        // a guide (6 bytes in UTF-8) fit `next` with room to spare.
        if (depth < 8) print_tree(procs, n, procs[i].pid, depth + 1, next);
    }
}

static const struct uargs_opt OPTS[] = {
    { "tree",    't', 0, "show the parent/child structure", &o_tree, 0, 0 },
    { "ascii",   'A', 0, "draw --tree's lines in ASCII, as pstree -A does", &o_ascii, 0, 0 },
    { "threads", 'T', 0, "include threads as rows of their own", &o_threads, 0, 0 },
    { "sched",   'c', 0, "add the scheduling class, realtime priority and nice", &o_sched, 0, 0 },
    { "sandbox", 's', 0, "add a sandboxed process's promises, and +RIGHT for each right it holds; - for no sandbox", &o_sandbox, 0, 0 },
    { "delay",   'd', 0, "add the time waited on the disk, on kernel locks and for the CPU", &o_delay, 0, 0 },
    { "user",    'u', 0, "add the user each process runs as", &o_user, 0, 0 },
    { 0 }
};

static const struct uargs_prog PROG = {
    .name = "ps",
    .usage = "[--tree] [--ascii] [--threads] [--sched] [--sandbox] [--delay] [--user]",
    .summary = "What is running, and who started it.",
    .opts = OPTS,
};

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc) return uargs_error(&PROG, "unexpected argument '%s'", a.argv[0]);
    int tree = o_tree, threads = o_threads;

    int cap = sys_proc_max();
    struct proc_info *procs = cap > 0 ? malloc((size_t)cap * sizeof *procs) : NULL;
    if (!procs) { put("ps: cannot size the process table\n"); return 1; }
    // --delay counts per THREAD, and a process row is the sum of its
    // threads unless they have rows of their own -- getdelays -t's sum.
    int n = snapshot(procs, cap, threads || o_delay);
    if (o_delay && !threads) {
        for (int i = 0; i < n; i++) {
            if (procs[i].tgid != procs[i].pid) continue;
            for (int j = 0; j < n; j++) {
                if (j == i || procs[j].tgid != procs[i].pid) continue;
                procs[i].delay_disk_ns += procs[j].delay_disk_ns;
                procs[i].delay_lock_ns += procs[j].delay_lock_ns;
                procs[i].delay_runq_ns += procs[j].delay_runq_ns;
            }
        }
        int kept = 0;   // a second pass: the sums above read every row
        for (int i = 0; i < n; i++)
            if (procs[i].tgid == procs[i].pid) procs[kept++] = procs[i];
        n = kept;
    }

    header();
    if (!tree) {
        for (int i = 0; i < n; i++) print_row(&procs[i], "");
        return 0;
    }

    // Roots first (ppid 0 -- "the kernel spawned it"), then everything
    // reachable below them. Anything left over is printed flat rather
    // than dropped: a row whose parent is not in the table would
    // otherwise vanish, which is the one failure mode a process listing
    // must not have.
    print_tree(procs, n, 0, 0, "");
    for (int i = 0; i < n; i++) {
        if (procs[i].ppid == 0) continue;
        int seen = 0;
        for (int j = 0; j < n; j++) if (procs[j].pid == procs[i].ppid) seen = 1;
        if (!seen) print_row(&procs[i], "");
    }
    return 0;
}
