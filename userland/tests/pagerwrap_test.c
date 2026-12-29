// The pager wraps again when its terminal changes width: /bin/doc on a pty
// 44 columns wide, which is then made 100.
//
// ASSERTED ON THE TEXT, never on how wide something is drawn: the status
// line spans the window whether or not the text was wrapped again. A phrase
// longer than the narrow terminal cannot stand on one of its lines, and must
// on one of the wide one's.
#include <string.h>
#include <unistd.h>
#include "rt/sys.h"
#include "tty_abi.h"
#include "signal_abi.h"   // SIGKILL, PGID_NEW
#include "base/utest.h"

// From docs/commands/ls.md's first option, on the first screen. Longer than
// NARROW, and plain words: styling would put escapes inside it.
#define PHRASE "mode, owner, group, size and modification time"
#define NARROW 44
_Static_assert(sizeof PHRASE - 1 > NARROW, "the phrase must not fit one narrow line");

static char out[65536];   // everything the pager wrote, never cleared
static int len;

static int waited(int master, const char *needle, int from, int ms) {
    for (int t = 0; t <= ms; t += 20) {
        int n;
        while (len < (int)sizeof out - 1 && (n = (int)sys_read(master, out + len, sizeof out - 1 - (size_t)len)) > 0) len += n;
        int nl = (int)strlen(needle);
        for (int i = from; i + nl <= len; i++)
            if (!memcmp(out + i, needle, (size_t)nl)) return i;
        sys_sleep_ms(20);
    }
    return -1;
}

int main(void) {
    utest_begin("pagerwrap_test", "the pager wraps again at a new width, on a pty", UTEST_VERDICT_FILE);
    int master, slave;
    if (sys_openpty(&master, &slave) < 0 || sys_set_nonblock(master, 1) < 0) {
        utest_check(0, "a pty opens");
        return utest_end();
    }
    struct tty_winsize ws = { 24, NARROW };
    sys_tcsetwinsz(slave, &ws);
    int saved[3];   // a terminal reaches the child by inheritance
    for (int fd = 0; fd < 3; fd++) { saved[fd] = sys_dup(fd); sys_dup2(slave, fd); }
    int pid = sys_spawn_group("/bin/doc", "ls", -1, 0, PGID_NEW);
    for (int fd = 0; fd < 3; fd++) { sys_dup2(saved[fd], fd); sys_close(saved[fd]); }
    utest_check(pid > 0, "/bin/doc starts on the pty");
    if (pid > 0) {
        sys_tcsetpgrp(slave, pid);
        utest_check(waited(master, "long form:", 0, 8000) >= 0, "the page is drawn at 44 columns");
        utest_check(waited(master, PHRASE, 0, 500) < 0, "...with the long phrase over two lines");
        int from = len;
        ws.cols = 100;
        sys_tcsetwinsz(slave, &ws);
        utest_check(waited(master, PHRASE, from, 8000) >= 0, "made 100 wide, the phrase is on one line");
        sys_write(master, "q", 1);
        sys_sleep_ms(200);
        sys_kill(pid, SIGKILL);
        int code;
        sys_waitpid(pid, &code);
    }
    sys_close(master);
    sys_close(slave);
    return utest_end();
}
