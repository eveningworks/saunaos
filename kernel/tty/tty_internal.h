#ifndef KERNEL_TTY_INTERNAL_H
#define KERNEL_TTY_INTERNAL_H

// `struct tty`'s layout, shared by the two files that make up this
// subsystem and by nothing else.
//
// The `userland/apps/system/toywm/` pattern (see docs/decisions.md): tty.c owns the
// object, its registry and who owns a terminal; ldisc.c owns what
// happens to a byte on its way in and out. That is two concerns, not
// two components -- there is no boundary between them worth a public
// header, so the state is shared through this file of internals rather
// than through accessors nobody outside would call.

#include "tty.h"
#include "spinlock.h"

#define TTY_CANON_MAX 4096 // a line being assembled: Linux's N_TTY line.
                           // Past it the rest of the line is discarded
                           // -- ldisc.c.
#define TTY_INQ_MAX   (TTY_CANON_MAX + 512) // readable keys queued: a
                           // whole line plus the keyboard ring's slack,
                           // which is how far behind a reader may fall
                           // before keystrokes are dropped. 4 bytes a
                           // slot, in the heap (struct tty is a kslots
                           // object, never on a stack).

// **A COMPLETE LINE MUST FIT IN THE QUEUE IT IS DELIVERED INTO**, or
// the discipline's promise not to truncate is broken one layer further
// down: a full canonical line plus its newline would be queued, the
// ring would fill, and the tail would be dropped with nobody the wiser.
// A ring holds one fewer than its slot count (head == tail means
// empty), hence the -1.
_Static_assert(TTY_INQ_MAX - 1 >= TTY_CANON_MAX + 1,
               "a full canonical line plus its newline must fit in the input queue");

struct tty {
    int used;
    int index;
    // WHAT IS TYPED AND HOW IT IS READ CHANGE TOGETHER: `tio`, `bypass`,
    // the queue, the pending line and `eof_pending` are written under this,
    // and a byte is taken whole -- mode looked at, stored, echoed. The
    // kernel lock is not enough: its holder can be preempted between any two
    // lines. **NO SIGNAL IS SENT WITH IT HELD** (a walk over every process);
    // a wake is fine. Irqsave, because the keyboard IRQ types at tty0.
    struct spinlock lock;
    const struct tty_driver *drv;
    void *drv_data;

    struct tty_termios tio;
    // POSIX's MIN and TIME (abi/tty_abi.h's tty_termios2): 1 and 0, the
    // blocking raw read, unless SYS_TCSETATTR2 said otherwise.
    uint8_t vmin, vtime;
    struct tty_winsize ws; // only consulted when the driver has no winsize hook

    // The process that claimed it, kept for reporting (QUERY_TTYS) and
    // for tty_check_background_read()'s fallback.
    int owner_pid;
    // **THE SESSION THIS TERMINAL BELONGS TO, and what permission is
    // keyed on.** Any process in it may move the foreground group; the
    // owning PID may not, on its own, because a shell's children are
    // different processes and must be able to take job control (see
    // tty_set_fg_pgid()).
    int sid;
    // `sid` names who may take job control here, and nothing more: the
    // terminal is NOT that session's controlling one (tty_claim_by_read()).
    uint8_t no_ctty;
    int fg_pgid;

    // See tty.h's tty_set_bypass(): a compositor holding the keyboard
    // mutes the discipline, which is KDSKBMODE/K_OFF on a Linux VT.
    int bypass;

    // The READABLE queue. Each slot is (mods << TTY_MODS_SHIFT) | key --
    // a byte below the bypass, a whole key (a codepoint or a KEY_*) above
    // it -- which is what the keyboard ring has always carried; tty.h
    // says why a byte stream is carrying modifiers at all.
    //
    // Read without the lock only to ask whether there is anything in it
    // (tty_readable()).
    volatile uint32_t inq[TTY_INQ_MAX];
    volatile unsigned in_head, in_tail;

    // The line being typed in canonical mode. Not readable until it is
    // finished, which is what ICANON means.
    char     canon[TTY_CANON_MAX];
    unsigned canon_len;

    // VEOF arrived on an EMPTY line: the next read that finds nothing
    // queued reports end of input instead of parking, and clears this.
    //
    // A FLAG RATHER THAN A BYTE IN THE QUEUE, because end of input is
    // not a character -- a reader must see it as a zero-length read, and
    // anything queued would arrive as data. It is consumed by one read,
    // so a second Ctrl-D is needed to end input twice, exactly as on a
    // real terminal.
    int eof_pending;

    // THE SESSION GENERATION, bumped by tty_hangup(). A descriptor
    // records the generation it was opened in, so one outliving its
    // session is recognised as hung up rather than handed the next
    // session's input.
    unsigned gen;
    // The session is the KERNEL's (the serial debug console), which has
    // no process of its own -- so the owner is the command it started,
    // and Ctrl-C must reach that owner's group rather than being held
    // back as it is for a shell reading its own terminal (ldisc.c).
    int kernel_session;

    // The column the OUTPUT has reached, as the discipline counts it from
    // what it sent -- what TAB3 expands against. Linux's n_tty keeps the
    // same counter with the same blind spot: a program that moves the
    // cursor with an escape sequence has moved it somewhere this does not
    // know about, so a tab after one is measured from a guess.
    unsigned column;
};

// ldisc.c's entry points, called by tty.c.
void tty_ldisc_input(struct tty *t, uint8_t byte, uint8_t mods);   // takes the lock
// The two below, and tty_enqueue(), are called with `lock` held.
void tty_ldisc_discard_line(struct tty *t);
void tty_ldisc_release_line(struct tty *t);   // the partial line, made readable
// OUTPUT, through OPOST/ONLCR/TAB3, to the driver. Every byte a program
// writes and everything echoed goes this way, so the translation is done
// once for every terminal.
void tty_ldisc_output(struct tty *t, const char *buf, unsigned len);
// The same, sending only what fits in `room` bytes once processed; returns
// how many of `buf`'s bytes went. A pty writes into its ring with it.
unsigned tty_ldisc_output_some(struct tty *t, const char *buf, unsigned len,
                               unsigned room);

// tty.c's, called by ldisc.c.
// A KEY, not a byte: a bypassed terminal queues KEY_* specials (16 bits).
// A key takes the low 24 bits of a queue slot (a codepoint is at most
// 0x10FFFF), the modifiers the top 8.
#define TTY_MODS_SHIFT 24
#define TTY_KEY_MASK   0xFFFFFFu
void tty_enqueue(struct tty *t, uint32_t key, uint8_t mods);
void tty_enqueue_wake(struct tty *t);

#endif // KERNEL_TTY_INTERNAL_H
