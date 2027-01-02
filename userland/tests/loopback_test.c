// The loopback (kernel/net/loopback.c), from both ends: TCP, UDP and ping to
// 127.0.0.1 and to a card's own address, a port nobody listens on, and
// what closing early does to a reader that is slow. Needs no network, and
// nothing it sends leaves the machine.
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "rt/sys.h"
#include "net_abi.h"
#include "query_abi.h"
#include "net/uresolv.h"
#include "base/utest.h"

#define LO       0x7F000001u
#define WAIT_MS  20000        // a ceiling for a broken stack, never a pace

static int tcp_socket(void) {
    return (int)sys_socket(NET_ABI_AF_INET, NET_ABI_SOCK_STREAM, NET_ABI_IPPROTO_TCP);
}
static int udp_socket(void) {
    return (int)sys_socket(NET_ABI_AF_INET, NET_ABI_SOCK_DGRAM, NET_ABI_IPPROTO_UDP);
}

static uint8_t pattern(uint32_t i) { return (uint8_t)(i * 31 + (i >> 9)); }

static int write_all(int fd, uint32_t total) {
    static uint8_t buf[4096];
    for (uint32_t at = 0; at < total; ) {
        uint32_t n = total - at < sizeof buf ? total - at : (uint32_t)sizeof buf;
        for (uint32_t i = 0; i < n; i++) buf[i] = pattern(at + i);
        for (uint32_t done = 0; done < n; ) {
            int64_t w = sys_write(fd, buf + done, n - done);
            if (w <= 0) return 0;
            done += (uint32_t)w;
        }
        at += n;
    }
    return 1;
}

// Everything up to the end of the stream. `*err` is the errno that ended
// it, 0 for an orderly end.
static uint32_t read_all(int fd, int *bad, int *err) {
    static uint8_t buf[4096];
    uint32_t at = 0;
    *bad = *err = 0;
    for (;;) {
        int64_t n = sys_read(fd, buf, sizeof buf);
        if (n < 0) { *err = sys_errno(); return at; }
        if (n == 0) return at;
        for (int64_t i = 0; i < n; i++)
            if (buf[i] != pattern(at + (uint32_t)i)) *bad = 1;
        at += (uint32_t)n;
    }
}

static int listener(uint32_t addr, uint16_t port) {
    int fd = tcp_socket();
    if (fd < 0 || sys_bind(fd, addr, port, 0) != port || sys_listen(fd, 4) != 0) return -1;
    return fd;
}

// A child that connects, sends `total` bytes and closes at once.
static pid_t sender(uint32_t ip, uint16_t port, uint32_t total) {
    pid_t pid = fork();
    if (pid) return pid;
    int fd = tcp_socket();
    _exit(fd >= 0 && sys_connect(fd, ip, port, WAIT_MS) == 0 && write_all(fd, total) ? 0 : 1);
}

static int reaped_ok(pid_t pid) {
    int st = 0;
    return waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

// The sender's address is the one it wrote to -- but 127.0.0.1 for all of
// 127.x, as on Linux.
static void transfer(uint32_t ip, uint16_t port, uint32_t total, unsigned pause_ms,
                     const char *what) {
    int lis = listener(0, port);
    pid_t pid = sender(ip, port, total);
    uint32_t peer = 0, want = ip >> 24 == 127 ? LO : ip;
    int fd = lis < 0 ? -1 : sys_accept(lis, &peer, 0, WAIT_MS);
    if (pause_ms) {
        reaped_ok(pid);               // gone, its socket closed, before the pause
        sys_sleep_ms(pause_ms);
    }
    int bad = 1, err = 0;
    uint32_t got = fd < 0 ? 0 : read_all(fd, &bad, &err);
    utest_checkf(fd >= 0 && got == total && !bad && !err && peer == want,
                 "%s (%u of %u bytes, %s, errno %d, from %08x)", what, got, total,
                 bad ? "DAMAGED" : "intact", err, peer);
    if (!pause_ms) utest_check(reaped_ok(pid), "  and its sender finished");
    if (fd >= 0) sys_close(fd);
    if (lis >= 0) sys_close(lis);
}

static void refused(uint32_t ip, const char *what) {
    int fd = tcp_socket();
    int rc = sys_connect(fd, ip, 9, WAIT_MS);
    // A connect nobody answers ends in ECONNRESET when its time is up, so
    // this errno can only be the reset.
    utest_checkf(rc < 0 && sys_errno() == ECONNREFUSED, "%s (errno %d)", what, sys_errno());
    sys_close(fd);
}

static void datagram(uint32_t ip, uint16_t port, uint32_t len, const char *what) {
    uint8_t *out = malloc(len + 1), *in = malloc(len + 1);
    int a = udp_socket(), b = udp_socket();
    int ok = out && in && sys_bind(a, 0, port, 0) == port;
    uint32_t src = 0;
    uint16_t sport = 0;
    int64_t n = -1, back = -1;
    if (ok) {
        for (uint32_t i = 0; i < len; i++) out[i] = pattern(i);
        ok = sys_sendto(b, out, len, ip, port) == (int64_t)len;
        n = sys_recvfrom(a, in, len + 1, &src, &sport, WAIT_MS);
        ok = ok && n == (int64_t)len && !memcmp(in, out, len) && src == ip;
        // ...and the answer finds its way back to the port it came from.
        uint32_t from = 0;
        sys_sendto(a, "pong", 4, src, sport);
        back = sys_recvfrom(b, in, len + 1, &from, 0, WAIT_MS);
        ok = ok && back == 4 && !memcmp(in, "pong", 4) && from == ip;
    }
    utest_checkf(ok, "%s (%lld bytes from %08x, answer %lld)", what, (long long)n, src,
                 (long long)back);
    sys_close(a);
    sys_close(b);
    free(out);
    free(in);
}

static void ping(uint32_t ip, const char *what) {
    int fd = (int)sys_socket(NET_ABI_AF_INET, NET_ABI_SOCK_DGRAM, NET_ABI_IPPROTO_ICMP);
    char in[16] = "";
    uint32_t src = 0;
    int64_t s = sys_sendto(fd, "echo", 4, ip, 0);
    int64_t n = sys_recvfrom(fd, in, sizeof in, &src, 0, WAIT_MS);
    utest_checkf(s == 4 && n == 4 && !memcmp(in, "echo", 4) && src == ip,
                 "%s (from %08x)", what, src);
    sys_close(fd);
}

static uint32_t own_address(void) {
    struct query_netdev d;
    for (unsigned i = 0; sys_query_record(QUERY_NETDEV, i, &d, sizeof d) >= (int)sizeof d; i++)
        if (d.ip) return (uint32_t)d.ip;
    return 0;
}

int main(void) {
    utest_begin("loopback_test", "this machine talking to itself", UTEST_VERDICT_FILE);

    transfer(LO, 7101, 600000, 0, "600,000 bytes cross a connection to 127.0.0.1");
    transfer(0x7F010203u, 7102, 5000, 0, "127.1.2.3 is this machine too");
    refused(LO, "a port nobody listens on is refused");
    datagram(LO, 7103, 11, "a datagram to 127.0.0.1, and its answer");
    datagram(LO, 7104, 60000, "a 60,000-byte datagram, in fragments");
    ping(LO, "127.0.0.1 answers a ping");

    // The reader looks only after the sender is long gone. 5,000 bytes: all
    // of it has arrived, and the end of the stream must still be one.
    // 300,000: more than the receiver's buffer, so the rest waits with a
    // sender nobody owns any more.
    transfer(LO, 7105, 5000, 3000, "a reader 3 s late finds it all, then the end");
    transfer(LO, 7106, 300000, 4000, "and 4 s late, with more sent than its buffer holds");

    // Exactly the receiver's buffer: the end of the stream finds no room.
    transfer(LO, 7110, 256 * 1024, 4000, "and 4 s late, with its buffer exactly full");

    // Bound to 127.0.0.1, a program is reachable from this machine alone.
    int lis = listener(LO, 7107);
    utest_check(lis >= 0, "a server binds 127.0.0.1");
    int out = tcp_socket();
    utest_check(sys_bind(out, LO, 0, 0) > 0 && sys_connect(out, 0xC6336401u, 9, 2000) < 0 &&
                sys_errno() == ENODEV, "a client bound to 127.0.0.1 cannot leave the machine");
    sys_close(out);

    uint32_t own = own_address();
    if (own) {
        transfer(own, 7108, 100000, 0, "a connection to the card's own address");
        refused(own, "a closed port there is refused too");
        refused(own, "...every time");
        datagram(own, 7109, 3000, "a datagram to the card's own address");
        ping(own, "the card's own address answers a ping");
        int fd = tcp_socket();
        utest_check(sys_connect(fd, own, 7107, WAIT_MS) < 0 && sys_errno() == ECONNREFUSED,
                    "a server on 127.0.0.1 alone is not at the card's address");
        sys_close(fd);
    } else {
        utest_line("no card has an address -- its own-address checks left out");
    }
    if (lis >= 0) sys_close(lis);

    uint32_t ip = 0;
    utest_check(uresolv_lookup("localhost", 0, &ip) == 0 && ip == LO, "localhost is 127.0.0.1");
    ip = 0;
    utest_check(uresolv_lookup("App.LocalHost.", 0, &ip) == 0 && ip == LO,
                "and so is a name under it, in any case");
    // Asked of a server on this machine that is not there, so nothing leaves.
    utest_check(uresolv_lookup("notlocalhost", LO, &ip) < 0, "notlocalhost is a name like any other");
    return utest_end();
}
