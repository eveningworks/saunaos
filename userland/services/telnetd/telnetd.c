// telnetd -- a shell on a pty, for whoever connects.
//
// Run per connection by inetd, so the socket arrives on fd 0 and fd 1
// and this program never accepts anything itself:
//
//     inetd -p 23 /bin/telnetd
//
// WHY THIS EXISTS. Half the open bugs in this project are bare-metal
// only -- a mouse that will not bind, a power button that needs two
// presses, a garbled product string -- and the only way in was a serial
// cable and somebody sitting at the machine. This is the network
// version of that seat.
//
// IT IS TELNET, WHICH MEANS NO ENCRYPTION AND NO AUTHENTICATION, and
// this OS has no users to authenticate anyway: a connection is a shell
// with the run of the machine. That is the standing arrangement for lab
// gear -- console servers and switches still do exactly this -- and it
// is why the service ships DISABLED (see /usr/share/services/telnetd).
// Do not enable it on a network you do not own.
//
// THE PTY IS THE POINT, not a detail. Handing the socket straight to
// /bin/tosh would have been twenty lines, and the shell would have had
// no controlling terminal: no Ctrl-C, no job control, no window size.
// This allocates one and puts the shell on it, exactly as the GUI
// Terminal does (userland/apps/apps/terminal/terminal.c) -- so the shell cannot
// tell the difference, which is the property worth having.
#include <stdint.h>
#include <pwd.h>   // the first person's account
#include <pthread.h>
#include "rt/sys.h"
#include "sandbox_abi.h"
#define CMD_FAILS_TO_STDOUT   // `log -u`, not dmesg
#include "base/cmd.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>    // IPPROTO_TCP
#include <netinet/tcp.h>

#define USAGE "telnetd  (run by inetd: inetd -p 23 /bin/telnetd)"

// RFC 854. Only the commands a client actually sends are named; an
// option this does not implement is REFUSED rather than ignored, which
// is the spec's requirement and the difference between a client that
// gives up negotiating and one that waits forever.
#define IAC   255
#define DONT  254
#define DO    253
#define WONT  252
#define WILL  251
#define SB    250
#define SE    240

#define OPT_ECHO  1
#define OPT_SGA   3   // suppress go-ahead: character-at-a-time
#define OPT_NAWS 31   // window size, RFC 1073

#define BUF 1024

static int g_sock_in = 0, g_sock_out = 1;
static int g_master = -1;
static int g_child = -1;

static void sock_write(const void *p, uint32_t n) {
    const uint8_t *b = p;
    while (n) {
        int64_t w = write(g_sock_out, b, n);
        if (w <= 0) return;
        b += w; n -= (uint32_t)w;
    }
}

static void send_cmd(uint8_t cmd, uint8_t opt) {
    uint8_t c[3] = { IAC, cmd, opt };
    sock_write(c, 3);
}

// --- the shell's output, on its own thread ----------------------------

// A literal 255 must be doubled or the client reads it as a command.
// The NVT's CR LF line end is the pty's ONLCR (ldisc.c), as on Linux,
// where telnetd and sshd leave it to the pty too: a program that turns
// OPOST off sends bare line feeds, and means to.
static void *shell_to_client(void *arg) {
    (void)arg;
    // STATIC, not on the stack: a ring-3 stack is 16 KiB behind one
    // guard page with a 2 KiB frame budget, and these are 3 KiB
    // between them. One thread runs this and one runs the loop in
    // main(), so each direction's buffers are private to a single
    // thread without being automatic.
    static uint8_t in[BUF], out[BUF * 2];
    for (;;) {
        int64_t n = read(g_master, in, sizeof in);
        if (n <= 0) break;
        uint32_t o = 0;
        for (int64_t i = 0; i < n; i++) {
            uint8_t b = in[i];
            if (b == IAC) out[o++] = IAC;
            out[o++] = b;
        }
        sock_write(out, o);
    }
    // THE SHELL IS GONE (`exit`, Ctrl-D), so the session is: the client
    // sees the connection close only when EVERY descriptor on the socket
    // is -- and it is fd 0 as well as fd 1, held by main()'s read of the
    // client, so closing this end alone sent nothing and the session
    // hung. Ending the PROCESS closes both (SYS_EXIT is exit_group,
    // abi/syscall_abi.h), after the same hangup main() gives a job left
    // running in the session's group.
    sys_kill(-g_child, SIGHUP);
    exit(0);
}

// --- the client's input -----------------------------------------------

enum { S_DATA, S_IAC, S_OPT, S_SB, S_SB_IAC };

struct in_state {
    int  st;
    uint8_t cmd;
    uint8_t sb_opt;
    uint8_t sb[16];
    uint32_t sb_len;
    int  saw_cr;      // the last data byte was CR
};

// Answer a negotiation. The rule is RFC 854's: agree only to what is
// implemented, refuse everything else, and never answer a request that
// asks for the state already held -- an unconditional reply to every
// WILL is how two implementations loop forever.
static void negotiate(uint8_t cmd, uint8_t opt) {
    switch (cmd) {
    case DO:
        if (opt == OPT_ECHO || opt == OPT_SGA) send_cmd(WILL, opt);
        else send_cmd(WONT, opt);
        break;
    case DONT:
        send_cmd(WONT, opt);
        break;
    case WILL:
        if (opt == OPT_NAWS) send_cmd(DO, opt);
        else send_cmd(DONT, opt);
        break;
    case WONT:
        send_cmd(DONT, opt);
        break;
    default: break;
    }
}

static void subnegotiation(struct in_state *s) {
    // NAWS is the only one taken: four bytes, width then height, big
    // endian (RFC 1073). It is what makes `less` and `edit` size
    // themselves to the window somebody actually has.
    if (s->sb_opt == OPT_NAWS && s->sb_len >= 4 && g_master >= 0) {
        struct tty_winsize ws;
        ws.cols = (uint16_t)((s->sb[0] << 8) | s->sb[1]);
        ws.rows = (uint16_t)((s->sb[2] << 8) | s->sb[3]);
        if (ws.cols && ws.rows) sys_tcsetwinsz(g_master, &ws);
    }
}

// Strips the protocol out of `in`, leaving what the shell should read.
// Exported shape rather than a loop inside main() because the CR rule
// below is the part that is easy to get wrong and worth a test.
static uint32_t client_to_shell(struct in_state *s, const uint8_t *in,
                                uint32_t n, uint8_t *out) {
    uint32_t o = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t b = in[i];
        switch (s->st) {
        case S_DATA:
            if (b == IAC) { s->st = S_IAC; break; }
            // AN NVT SENDS CR LF FOR ENTER AND CR NUL FOR A BARE CR, so
            // the byte AFTER a CR decides what the CR meant and must not
            // reach the shell either way. klineedit takes CR and LF
            // alike as "submit", so this emits one CR and swallows the
            // partner -- without which every Enter arrives twice.
            if (s->saw_cr) {
                s->saw_cr = 0;
                if (b == '\n' || b == 0) break;      // the partner byte
            }
            if (b == '\r') { s->saw_cr = 1; out[o++] = '\r'; break; }
            out[o++] = b;
            break;
        case S_IAC:
            if (b == IAC) { out[o++] = IAC; s->st = S_DATA; break; }
            if (b == SB) { s->st = S_SB; s->sb_len = 0; s->sb_opt = 0; break; }
            if (b == DO || b == DONT || b == WILL || b == WONT) {
                s->cmd = b; s->st = S_OPT; break;
            }
            s->st = S_DATA;                 // a two-byte command: ignored
            break;
        case S_OPT:
            negotiate(s->cmd, b);
            s->st = S_DATA;
            break;
        case S_SB:
            if (b == IAC) { s->st = S_SB_IAC; break; }
            if (!s->sb_opt && !s->sb_len) { s->sb_opt = b; break; }
            if (s->sb_len < sizeof s->sb) s->sb[s->sb_len++] = b;
            break;
        case S_SB_IAC:
            if (b == SE) { subnegotiation(s); s->st = S_DATA; break; }
            if (b == IAC && s->sb_len < sizeof s->sb) s->sb[s->sb_len++] = IAC;
            s->st = S_SB;
            break;
        }
    }
    return o;
}

// --- the session -------------------------------------------------------

// The account a connection signs into without asking (login -f): the
// first person's in /etc/passwd -- one until users D3. NULL when there is
// none: plain `login`, which asks.
static char *first_person(void) {
    char *name = 0;
    struct passwd *pw;
    setpwent();
    while ((pw = getpwent()) && pw->pw_uid < 1000) { }
    if (pw) name = strdup(pw->pw_name);
    endpwent();
    return name;
}

static int start_shell(void) {
    int slave = -1;
    if (sys_openpty(&g_master, &slave) < 0) return -1;

    // The child's 0/1/2 are the pty, so the shell is on a terminal and
    // its stderr reaches the client rather than dmesg. dup2 around the
    // spawn, as terminal.c and tosh's own redirection do: SYS_SPAWN
    // inherits the table, so placing them here places them in the child.
    int in0 = dup(0), out1 = dup(1), err2 = dup(2);
    dup2(slave, 0);
    dup2(slave, 1);
    dup2(slave, 2);
    // **A NEW SESSION, because this pty is a terminal of its own.** The
    // shell claims it for that session, and only what the shell starts
    // -- which inherits the session -- may take job control of it. A
    // second shell run inside this one (`dash`) is exactly that case,
    // and it fails with "Cannot set tty process group" if every process
    // is in init's one session. See abi/syscall_abi.h's SPAWN_SETSID.
    // /bin/login, not a shell (users D2c): it signs the first person in at
    // once when that account has no password, and asks when it has one.
    // init's environment (/etc/environment), passed on: a NULL one is
    // EMPTY, not inherited, and a session with no PATH cannot run `cc`.
    char *who = first_person();
    char *args = 0;
    if (who && asprintf(&args, "-f %s", who) < 0) args = 0;
    int pid = sys_spawn_flags("/bin/login", args, -1, environ, PGID_NEW, SPAWN_SETSID);
    free(args);
    free(who);
    if (in0  >= 0) { dup2(in0, 0);  close(in0); }
    if (out1 >= 0) { dup2(out1, 1); close(out1); }
    if (err2 >= 0) { dup2(err2, 2); close(err2); }
    close(slave);          // or the master never sees end-of-file

    if (pid < 0) { close(g_master); g_master = -1; return -1; }

    // The shell's group is the terminal's FOREGROUND group, which is
    // what points a Ctrl-C typed at the far end at the shell's job
    // instead of at nothing.
    sys_tcsetpgrp(g_master, pid);
    return pid;
}

// A CLIENT THAT VANISHES says nothing: a pulled cable or a sleeping laptop
// sends no FIN, and the read below would wait for ever holding one of
// inetd's few sessions. Asked after a minute of silence, given up a minute
// later -- Linux's telnetd keeps alive too, at the system's two hours.
#define KEEP_IDLE_S  60
#define KEEP_INTVL_S 10
#define KEEP_CNT     6

static void keep_alive(void) {
    static const struct { int level, name, value; } opts[] = {
        { IPPROTO_TCP, TCP_KEEPIDLE,  KEEP_IDLE_S },
        { IPPROTO_TCP, TCP_KEEPINTVL, KEEP_INTVL_S },
        { IPPROTO_TCP, TCP_KEEPCNT,   KEEP_CNT },
        { SOL_SOCKET,  SO_KEEPALIVE,  1 },
    };
    for (size_t i = 0; i < sizeof opts / sizeof opts[0]; i++)
        if (setsockopt(g_sock_in, opts[i].level, opts[i].name, &opts[i].value,
                       sizeof opts[i].value) < 0) {
            cmd_fail("telnetd", "keepalive");   // still a session, as before
            return;
        }
}

int main(int argc, char **argv) {
    if (argc > 1) { cmd_usage(USAGE); return 1; }
    (void)argv;
    keep_alive();

    // OFFERED, NOT ASSUMED. WILL ECHO and WILL SGA together are what put
    // a client in character-at-a-time mode, which is the mode the shell
    // wants: it does its own line editing (kernel/lib/klineedit.c), so a
    // client editing a line locally would hide every completion and
    // every history recall until Enter.
    send_cmd(WILL, OPT_ECHO);
    send_cmd(WILL, OPT_SGA);
    send_cmd(DO, OPT_NAWS);

    g_child = start_shell();
    if (g_child < 0) {
        static const char msg[] = "telnetd: cannot start a shell\r\n";
        sock_write(msg, sizeof msg - 1);
        return 1;
    }

    // PLEDGED BEFORE THE FIRST BYTE FROM THE NETWORK: telnetd runs as root
    // (login(1) must), and the option parser below reads a stranger's
    // bytes. What is left is relaying them (stdio), the window size on the
    // pty (tty) and the hangup to the session's group (proc) -- no path,
    // no settings, no socket of its own.
    if (sys_pledge(PROMISE_STDIO | PROMISE_PROC | PROMISE_TTY) < 0) {
        sys_kill(-g_child, SIGKILL);
        return 1;
    }

    pthread_t th;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &at, shell_to_client, 0) != 0) {
        sys_kill(-g_child, SIGKILL);
        return 1;
    }

    struct in_state st;
    memset(&st, 0, sizeof st);
    static uint8_t in[BUF], out[BUF];   // see shell_to_client()
    for (;;) {
        int64_t n = read(g_sock_in, in, sizeof in);
        if (n <= 0) break;                 // the client hung up
        uint32_t o = client_to_shell(&st, in, (uint32_t)n, out);
        if (o) write(g_master, out, o);
    }

    // THE WHOLE GROUP, not the shell's pid: a session that hung up with
    // a job running would otherwise leave that job on the machine with
    // nothing attached to it. This is the hangup a real telnetd sends.
    sys_kill(-g_child, SIGHUP);
    sys_kill(-g_child, SIGKILL);
    // NO close(g_master): shell_to_client() may be about to read it, and
    // a read on a descriptor another thread just closed is the kernel's
    // `read() rejected -- bad fd`, an ERROR line in the log -- once per
    // session on the ASUS. Returning ends the process, its thread and
    // every descriptor at once.
    return 0;
}
