// WHAT IS TYPED COMES OUT IN ORDER WHILE THE READER CHANGES THE MODE.
//
// A shell leaves canonical mode for its prompt and goes back to it around
// each command, and the next command may be typed just then. The kernel
// looks at the mode and then puts the byte in the pending line or in the
// queue; a mode change landing between the two left the byte behind until
// the NEXT change let it out -- `fg` typed at dash arrived as `g`, and the
// `f` at the prompt after it (2027-01-01). One landing while a finished
// line was being copied out delivered the line twice.
//
// So: one thread types a known sequence at a pty's master while another
// flips the slave between raw and canonical, reading what has come. Every
// byte must arrive, in order; and the echo, which shares the output ring
// with what the slave's side writes, must be whole as well.
//
// **WHAT A BROKEN VERSION WOULD STILL PASS: many runs on an idle host, and
// most under KVM** -- the writer has to be preempted at the wrong moment.
// Without the lock it failed 1 run in 3 alone, 8 of 8 with eight guests
// side by side, 1 of 8 under KVM. Never with one core or `syscall_irq=off`.
// It must be SPAWNED, not `run`: it has a thread.
#include <pthread.h>
#include <string.h>
#include "rt/sys.h"
#include "base/utest.h"
#include "tty_abi.h"

#define TOTAL   (1u << 20)   // bytes typed
#define CHUNK   128u
#define LINE    251u
#define BEHIND  2048u        // typed and not yet read: under the queue's size, or bytes are dropped
#define MARK    '.'          // what the slave's side writes among the echoes

static int g_master = -1, g_slave = -1;
static volatile unsigned g_read, g_marks, g_stop, g_stopped;
static unsigned g_wrong, g_first_wrong, g_flips;
static char g_want, g_got;

// Lines of a prime length, so a letter is not tied to a place in its line.
// A line's end is the widest moment there is: the whole line is copied out.
static char typed(unsigned i) { return i % LINE == LINE - 1 ? '\n' : (char)('a' + i % 26); }

static void set_mode(int canonical) {
    struct tty_termios tio;
    if (sys_tcgetattr(g_slave, &tio) < 0) return;
    if (canonical) tio.lflag |= TTY_ICANON;
    else tio.lflag &= ~(uint32_t)TTY_ICANON;
    tio.oflag &= (uint16_t)~TTY_OPOST;   // the echo byte for byte
    sys_tcsetattr(g_slave, &tio);
}

// The shell's half. Raw makes everything typed readable, so a byte that is
// late is one the mode change left behind.
static void *reader(void *arg) {
    (void)arg;
    char buf[512];
    while (!__atomic_load_n(&g_stop, __ATOMIC_ACQUIRE)) {
        set_mode(0);
        int n;
        while ((n = (int)sys_read(g_slave, buf, sizeof buf)) > 0) {
            for (int i = 0; i < n; i++) {
                unsigned at = g_read + (unsigned)i;
                if (buf[i] == typed(at)) continue;
                if (!g_wrong++) { g_first_wrong = at; g_want = typed(at); g_got = buf[i]; }
            }
            __atomic_store_n(&g_read, g_read + (unsigned)n, __ATOMIC_RELEASE);
        }
        set_mode(1);
        g_flips++;
        char mark = MARK;
        if (sys_write(g_slave, &mark, 1) == 1) __atomic_add_fetch(&g_marks, 1, __ATOMIC_ACQ_REL);
    }
    __atomic_store_n(&g_stopped, 1, __ATOMIC_RELEASE);
    return 0;
}

static unsigned g_echoed, g_echo_wrong, g_marks_seen;

static void take_echo(void) {
    char buf[1024];
    int n;
    while ((n = (int)sys_read(g_master, buf, sizeof buf)) > 0)
        for (int i = 0; i < n; i++) {
            if (buf[i] == MARK) { g_marks_seen++; continue; }
            if (buf[i] != typed(g_echoed)) g_echo_wrong++;
            g_echoed++;
        }
}

int main(void) {
    utest_begin("ttyorder_test", "typed bytes keep their order across a change of mode",
                UTEST_VERDICT_FILE);
    if (sys_openpty(&g_master, &g_slave) < 0) {
        utest_check(0, "a pty opens");
        return utest_end();
    }
    sys_set_nonblock(g_master, 1);
    sys_set_nonblock(g_slave, 1);
    set_mode(1);   // before a byte is typed: the echo of the first line counts too

    pthread_t t;
    if (pthread_create(&t, NULL, reader, NULL)) {
        utest_check(0, "the reader starts");
        return utest_end();
    }

    unsigned sent = 0, idle = 0;
    while (sent < TOTAL && idle < 500) {
        unsigned seen = __atomic_load_n(&g_read, __ATOMIC_ACQUIRE);
        if ((int)(sent - seen) > (int)BEHIND) { sys_sleep_ms(10); idle++; take_echo(); continue; }
        idle = 0;
        char buf[CHUNK];
        for (unsigned i = 0; i < CHUNK; i++) buf[i] = typed(sent + i);
        if (sys_write(g_master, buf, CHUNK) != (long)CHUNK) break;
        sent += CHUNK;
        take_echo();
    }
    // The reader goes on flipping, so what a change left behind comes out
    // too, late: the count is then right and the order is not.
    // The echo is taken meanwhile: a reader writing to a full terminal parks.
    for (int i = 0; i < 500 && __atomic_load_n(&g_read, __ATOMIC_ACQUIRE) < sent; i++) {
        take_echo();
        sys_sleep_ms(10);
    }
    __atomic_store_n(&g_stop, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&g_stopped, __ATOMIC_ACQUIRE)) { take_echo(); sys_sleep_ms(1); }
    pthread_join(t, NULL);
    take_echo();

    utest_checkf(sent == TOTAL, "%u bytes were typed across %u changes of mode", sent, g_flips);
    utest_checkf(g_read == sent, "every byte arrived: %u of %u", g_read, sent);
    if (g_wrong)
        utest_checkf(0, "they came in order: %u were not what was typed there, the first at %u, "
                     "'%c' for '%c'", g_wrong, g_first_wrong, g_got, g_want);
    else
        utest_check(1, "they came in order");
    utest_checkf(g_echoed == sent && !g_echo_wrong,
                 "the echo is whole: %u of %u, %u out of place", g_echoed, sent, g_echo_wrong);
    utest_checkf(g_marks_seen == g_marks, "and so is what was written beside it: %u of %u",
                 g_marks_seen, g_marks);
    return utest_end();
}
