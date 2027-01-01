// Pseudo-terminals -- see kernel/pty.h for what one is and why there is
// no /dev/ptmx.
//
// This file is a tty DRIVER and nothing else. Everything a person thinks
// of as terminal behaviour -- canonical mode, echo, what Ctrl-C means --
// is ldisc.c's and is shared with the physical console; what is here is
// the plumbing that makes "the other end of an fd" a place bytes can
// come from and go to.
#include "pty.h"
#include "tty_internal.h"
#include "scheduler.h"
#include "syscall_abi.h" // SYS_RETRY -- the value a woken reader gets
#include "string.h"
#include "kslots.h"
#include "signal.h"        // signal_send_group() -- a hangup
#include "signal_abi.h"    // SIGHUP, SIGCONT
#include <stddef.h>

#define PTY_OUT_MAX 4096 // what the terminal has emitted and the master
                         // has not read yet. PIPE_BUF_SIZE, because it
                         // is the same job.

struct pty {
    int masters, slaves; // reference counts per END, as pipe.c has
    struct tty *t;

    // The output ring: bytes the terminal emitted, waiting for the
    // master to read them. A ring rather than the write-through tty0
    // uses, because there IS a second process here and it may be behind.
    char out[PTY_OUT_MAX];
    unsigned out_head, out_tail;
};

// Grown on demand, as pipes are: an fd stores the index, and a pty's
// address -- its output ring is a wait channel -- never moves.
static struct kslots g_ptys = KSLOTS_INIT(sizeof(struct pty));

static struct pty *at(int idx) { return kslots_at(&g_ptys, idx); }

static unsigned out_used(const struct pty *p) {
    return (p->out_head - p->out_tail) % PTY_OUT_MAX;
}

static unsigned out_space(const struct pty *p) {
    return PTY_OUT_MAX - 1 - out_used(p); // one slot reserved: head==tail is empty
}

// **CALLED WITH THE PREEMPTION GUARD UP AND THE KERNEL LOCK HELD**: the
// slave's writer raises it (tty_fd.c), an echo runs under the terminal's
// lock, which raises it too. Two pushes at once lost bytes.
static void out_push(struct pty *p, const char *src, unsigned len) {
    for (unsigned i = 0; i < len; i++) {
        unsigned next = (p->out_head + 1) % PTY_OUT_MAX;
        if (next == p->out_tail) return; // full -- see pty.h on who drops
        p->out[p->out_head] = src[i];
        p->out_head = next;
    }
}

// The tty driver hook. **MAY RUN IN THE KEYBOARD IRQ** -- no, not on a
// pty; but it may run inside tty_input() from a master write, which is
// an ordinary syscall, and the discipline calls it for ECHO from
// wherever input arrived. So it keeps to the same restraint as the
// console's: fill a buffer, wake, and nothing else.
static void pty_output_hook(struct tty *t, const char *buf, unsigned len) {
    struct pty *p = tty_driver_data(t);
    if (!p || !p->t) return;
    out_push(p, buf, len);
    scheduler_wake(&p->out_head, SYS_RETRY);
}

static const struct tty_driver pty_driver = {
    .name = "pty",
    .output = pty_output_hook,
};

int pty_create(void) {
    int i = kslots_alloc(&g_ptys);
    if (i < 0) return -1;
    struct pty *p = kslots_at(&g_ptys, i); // zeroed
    p->masters = 1;   // before `t`, which makes it releasable (maybe_release())
    p->slaves = 1;
    p->t = tty_create(&pty_driver, p);
    if (!p->t) { kslots_free(&g_ptys, i); return -1; }
    // No owner: the first process to READ the slave claims it. See
    // pty.h -- the opener and the reader are different processes.
    return i;
}

struct tty *pty_tty(int idx) {
    struct pty *p = at(idx);
    return p ? p->t : NULL;
}

int pty_valid(int idx) { return at(idx) != NULL; }

int pty_index(const struct tty *t) {
    if (!t) return -1;
    for (int i = 0; i < kslots_cap(&g_ptys); i++) {
        struct pty *p = at(i);
        if (p && p->t == t) return i;
    }
    return -1;
}

int pty_slave_get(int idx) {
    struct pty *p = at(idx);
    if (!p || !p->t || p->masters <= 0) return -1;
    p->slaves++;
    return 0;
}

// The last close of EITHER end wakes the other, which is the rule that
// makes end-of-file arrive rather than being waited for forever: a
// reader parked on an end nobody will ever write to again has to be told
// so, and a wake is the only thing that can tell it. The pty itself
// survives until both counts are zero -- a master must still be able to
// drain what a dead shell already printed.
//
// BY ONE OF THE TWO, when both ends close at once and each sees both counts
// at zero: whoever takes `t`. Released twice, the slot could by then be the
// next terminal's.
static void maybe_release(struct pty *p, int idx) {
    scheduler_preempt_disable();
    struct tty *t = p->masters > 0 || p->slaves > 0 ? NULL : p->t;
    if (t) p->t = NULL;
    scheduler_preempt_enable();
    if (!t) return;
    tty_destroy(t);
    kslots_free(&g_ptys, idx);
}

// THE LAST MASTER CLOSING IS A HANGUP -- the terminal's far end is gone
// (a telnet client disconnected, a Terminal window closed) -- and it is
// Linux's tty_vhangup(): SIGHUP, then SIGCONT, to the FOREGROUND JOB,
// and every waiter on either queue woken to find the end gone.
//
// **THE JOB, NOT JUST THE SHELL.** A shell runs each job in a group of
// its own, so the shell's owner hanging up its own group (telnetd does)
// never reached a running command: a long `update` printing its notes
// to a disconnected session sat in write() forever.
//
// **AND THE WRITERS, NOT JUST THE READERS.** A program whose output
// filled the ring parks on pty_out_wait_chan(); waking only the slave's
// readers left it parked with nobody ever coming to drain it. Woken, its
// write retries and is discarded (pty_slave_write(), no master).
void pty_close_master(int idx) {
    struct pty *p = at(idx);
    if (!p || p->masters <= 0) return;
    if (--p->masters == 0) {
        int fg = p->t ? tty_fg_pgid(p->t) : 0;
        if (fg > 0) {
            signal_send_group(fg, SIGHUP);
            signal_send_group(fg, SIGCONT);   // a stopped job must wake to die
        }
        // ...AND THE SESSION LEADER, as Linux's hangup signals it: a shell
        // waiting on a job in front is not in that job's group, and would
        // otherwise outlive its window. Once, if it leads that group too
        // -- and never when the leader is who CLOSED the master: one that
        // read its own pty's slave would hang itself up (what O_NOCTTY
        // spares it on Linux).
        int leader = p->t ? tty_session(p->t) : 0;
        if (leader > 0 && leader != scheduler_current_tgid() && scheduler_pgid(leader) != fg) {
            signal_send(leader, SIGHUP);
            signal_send(leader, SIGCONT);
        }
        scheduler_wake(tty_wait_chan(p->t), SYS_RETRY);
        scheduler_wake(pty_out_wait_chan(idx), SYS_RETRY);
    }
    maybe_release(p, idx);
}

void pty_close_slave(int idx) {
    struct pty *p = at(idx);
    if (!p || p->slaves <= 0) return;
    if (--p->slaves == 0) scheduler_wake(pty_out_wait_chan(idx), SYS_RETRY);
    maybe_release(p, idx);
}

int pty_master_open(int idx) { struct pty *p = at(idx); return p ? p->masters > 0 : 0; }
int pty_slave_open(int idx)  { struct pty *p = at(idx); return p ? p->slaves  > 0 : 0; }

// The pty's OUTPUT side, which is a different queue from the terminal's
// input and therefore a different channel. Using the ring's own address
// rather than the pty's: a slave reader parks on tty_wait_chan(), and
// two waiters on one address would wake each other for the wrong reason
// -- scheduler.h's whole point.
const void *pty_out_wait_chan(int idx) {
    struct pty *p = at(idx);
    return p ? &p->out_head : NULL;
}

int64_t pty_master_read(int idx, char *dst, uint32_t len) {
    struct pty *p = at(idx);
    if (!p || !dst) return 0;

    unsigned n = 0;
    while (n < len && p->out_tail != p->out_head) {
        dst[n++] = p->out[p->out_tail];
        p->out_tail = (p->out_tail + 1) % PTY_OUT_MAX;
    }
    if (n) {
        // Space freed: a slave writer parked on a full buffer can go.
        scheduler_wake(pty_out_wait_chan(idx), SYS_RETRY);
        return (int64_t)n;
    }
    // Empty. Which of the two empties is it?
    return p->slaves > 0 ? -1 : 0;
}

int64_t pty_master_write(int idx, const char *src, uint32_t len) {
    struct pty *p = at(idx);
    if (!p || !src) return 0;
    if (p->slaves <= 0) return 0; // nothing left to type at

    // Byte at a time THROUGH THE DISCIPLINE, which is the whole point: a
    // 0x03 written here is recognised as INTR by the same code that
    // recognises it from the physical keyboard, and a newline ends a
    // canonical line here exactly as Enter does there.
    //
    // **STRAIGHT TO THE DISCIPLINE, NOT tty_input()**, as serial_tty.c's
    // receive does: what a master writes is already what a terminal sends
    // -- ANSI, and UTF-8 -- while tty_input() takes a KEY and encodes it.
    // Through there, the byte 0xC4 of `ą` was a key U+00C4 and came out
    // the far side as `Ä`.
    for (uint32_t i = 0; i < len; i++) tty_ldisc_input(p->t, (uint8_t)src[i], 0);
    return (int64_t)len;
}

int64_t pty_slave_write(int idx, const char *src, uint32_t len) {
    struct pty *p = at(idx);
    if (!p || !src) return 0;
    if (p->masters <= 0) return 0; // discarded and reported; see pty.h
    // WHAT FITS GOES, and the short count goes back to the caller, whose
    // libc loops (stdio.c's write_all()); nothing fitting parks it. Never
    // all-or-nothing on the whole length: a write bigger than the buffer
    // could never fit and parked for good (`update` printing its notes in
    // one 20 KB write hung the remote shell).
    //
    // MEASURED AFTER OUTPUT PROCESSING, in the same pass that sends it:
    // ONLCR makes a `\n` two bytes and TAB3 a tab up to eight, and the
    // count returned is of the CALLER's bytes that went.
    if (!len) return 0;
    unsigned went = tty_ldisc_output_some(p->t, src, len, out_space(p));
    if (!went) return -1; // would block -- park and retry
    return (int64_t)went;   // pushed by pty_output_hook(), the master woken
}
