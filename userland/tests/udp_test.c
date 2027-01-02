// UDP sockets, from ring 3.
//
// TWO MODES, because the two halves need different things. With NO
// ARGUMENTS it checks what needs no network at all -- binding, the
// ephemeral range, a port refused twice, what each protocol will and
// will not accept -- which is what lets it run in the ordinary gate
// where nothing is listening anywhere. With `<ip> <port> <text>` it
// sends a datagram and waits for one back, which is what
// tools/tests/sweep/net_test.py drives with a real socket on the HOST at the other
// end: the only oracle that shares no code with this OS. `flood <ip> <port>
// <senders> <count>` has several processes send at once, each datagram
// filled with its sender's letter, for that tool to read off the wire.
// `write <ip> <port>` connects and writes one byte, once.
#include <stdint.h>
#include "rt/sys.h"
#include "errno.h"
#include "net_abi.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>

// A SPAWNED test reports through a file, not stdout: a spawned
// process's console output arrives while the harness is between
// commands, where it is dropped (tools/tests/gate/usertest_run.py). It is spawned
// rather than `run` because two of its checks are about BLOCKING, and
// the legacy loader has no scheduler slot to block on.
#define REPLY_WAIT_MS 3000
#define POLL_MS       10

#include "base/utest.h"

static int parse_ip(const char *s, uint32_t *out) {
    uint32_t v = 0;
    for (int part = 0; part < 4; part++) {
        if (*s < '0' || *s > '9') return 0;
        unsigned octet = 0, digits = 0;
        while (*s >= '0' && *s <= '9') {
            octet = octet * 10 + (unsigned)(*s++ - '0');
            if (++digits > 3 || octet > 255) return 0;
        }
        v = (v << 8) | octet;
        if (part < 3) { if (*s != '.') return 0; s++; }
    }
    return *s ? 0 : (*out = v, 1);
}

// connect() on a UDP socket, all of it against this machine's own loopback.
static void connected_checks(void) {
    const uint32_t LO = 0x7F000001u;
    char b[8] = "";
    uint32_t src = 0;
    uint16_t sport = 0;
    int a = sys_socket(NET_ABI_AF_INET, NET_ABI_SOCK_DGRAM, NET_ABI_IPPROTO_UDP);
    int s = sys_socket(NET_ABI_AF_INET, NET_ABI_SOCK_DGRAM, NET_ABI_IPPROTO_UDP);
    int sp = sys_bind(s, LO, 0, 0);
    utest_check(write(a, "x", 1) < 0, "write() on a UDP socket with no peer is refused");
    utest_check(sys_connect(a, LO, (uint16_t)sp, 0) == 0, "a UDP socket connects");
    utest_check(write(a, "hello", 5) == 5 && sys_recvfrom(s, b, sizeof b, &src, &sport, 2000) == 5 &&
                !memcmp(b, "hello", 5), "write() sends one datagram to the peer");
    utest_check(sys_sendto(s, "back", 4, src, sport) == 4 && read(a, b, sizeof b) == 4 &&
                !memcmp(b, "back", 4), "and read() takes its answer");

    // The peer's port closes. The report names the refusal, and who made it.
    sys_close(s);
    utest_check(write(a, "x", 1) == 1, "a datagram to a port since closed is sent");
    src = 0, sport = 0;
    int64_t n = sys_recvfrom(a, b, sizeof b, &src, &sport, 2000);
    utest_checkf(n == -1 && sys_errno() == ECONNREFUSED && src == LO && sport == 0x0303,
                 "and the receive ends in ECONNREFUSED (errno %d, %08x said %04x)",
                 sys_errno(), src, sport);
    utest_check(sys_recvfrom(a, b, sizeof b, 0, 0, 50) == -1 && sys_errno() == EAGAIN,
                "once: the next one only times out");
    utest_check(sys_connect(a, 0, 0, 0) == 0 && sys_sendto(a, "x", 1, LO, (uint16_t)sp) == 1 &&
                sys_recvfrom(a, b, sizeof b, 0, 0, 200) == -1 && sys_errno() == EAGAIN,
                "disconnected, it is not told");
    sys_close(a);
}

static int local_checks(void) {
    int fd = sys_socket(NET_ABI_AF_INET, NET_ABI_SOCK_DGRAM, NET_ABI_IPPROTO_UDP);
    utest_check(fd >= 0, "a UDP socket opens");
    if (fd < 0) return 1;

    // An explicit port comes back as itself; that return value is what
    // makes the ephemeral case below readable at all.
    int port = sys_bind(fd, 0, 5353, 0);
    utest_check(port == 5353, "bind to a named port returns that port");

    int other = sys_socket(NET_ABI_AF_INET, NET_ABI_SOCK_DGRAM, NET_ABI_IPPROTO_UDP);
    utest_check(sys_bind(other, 0, 5353, 0) < 0, "the same port is refused a second time");

    // Zero means "pick one", and it must land in the ephemeral range --
    // a kernel that returned 0 or reused 5353 would pass a check that
    // only asked whether bind succeeded.
    int eph = sys_bind(other, 0, 0, 0);
    utest_check(eph >= NET_PORT_EPHEMERAL_LO && eph <= 65535,
          "bind to port 0 allocates from the ephemeral range");
    utest_check(eph != 5353, "and not one already taken");
    sys_close(other);

    // Binding a device that does not exist must fail rather than bind
    // to nothing: a DHCP client that silently lost its interface would
    // broadcast out of whichever card happened to be first.
    int third = sys_socket(NET_ABI_AF_INET, NET_ABI_SOCK_DGRAM, NET_ABI_IPPROTO_UDP);
    utest_check(sys_bind(third, 0, 0, "net99") < 0, "binding an unknown device is refused");
    utest_check(sys_bind(third, 0xC6336401u, 0, 0) < 0 && sys_errno() == EADDRNOTAVAIL,
                "binding an address no card holds is EADDRNOTAVAIL");
    sys_close(third);

    // An ICMP socket has no port to bind, and says so rather than
    // accepting and ignoring.
    int icmp = sys_socket(NET_ABI_AF_INET, NET_ABI_SOCK_DGRAM, NET_ABI_IPPROTO_ICMP);
    utest_check(sys_bind(icmp, 0, 1234, 0) < 0, "an ICMP socket refuses bind");
    sys_close(icmp);

    utest_check(sys_sendto(fd, "x", 1, 0x0A000202u, 0) < 0, "a send with no destination port fails");

    // A BOUNDED wait on a socket nothing will ever send to: it must
    // come back EAGAIN after the timeout -- never 0, which is an empty
    // datagram -- and rather than never.
    uint32_t src = 0;
    uint16_t sport = 0;
    uint64_t before = sys_monotonic_ns();
    utest_check(sys_recvfrom(fd, 0, 0, &src, &sport, 60) == -1 && sys_errno() == EAGAIN,
          "a timed receive with nothing to receive is EAGAIN");
    uint64_t waited_ms = (sys_monotonic_ns() - before) / 1000000ull;
    // It must actually WAIT. A kernel that returned 0 immediately would
    // pass the check above and turn every client's timeout into a spin.
    utest_check(waited_ms >= 40, "and it really waited for the timeout");

    // THE DHCP CLIENT'S SHAPE: round after round of receives on ONE
    // socket, each bounded by what is left before the next retransmit
    // (base/udhcp.c's exchange). Nothing sends to an ephemeral port, so
    // every receive must end at its own, shorter deadline -- one kept
    // from the round before, or one that never fired, parks the client.
    // Its own socket, and no sends: nothing reaches the network.
    int loop = sys_socket(NET_ABI_AF_INET, NET_ABI_SOCK_DGRAM, NET_ABI_IPPROTO_UDP);
    int rounds_ok = loop >= 0 && sys_bind(loop, 0, 0, 0) > 0;
    before = sys_monotonic_ns();
    for (int round = 0; round < 4 && rounds_ok; round++) {
        uint64_t t = sys_monotonic_ns();
        int64_t r = sys_recvfrom(loop, 0, 0, &src, &sport, 150 - 30 * (unsigned)round);
        uint64_t ms = (sys_monotonic_ns() - t) / 1000000ull;
        if (r != -1 || sys_errno() != EAGAIN || ms > 1000) rounds_ok = 0;
    }
    waited_ms = (sys_monotonic_ns() - before) / 1000000ull;
    utest_checkf(rounds_ok && waited_ms >= 300 && waited_ms < 3000,
                 "a retransmit loop's timed receives each end at their deadline (%u ms in all)",
                 (unsigned)waited_ms);
    if (loop >= 0) sys_close(loop);

    utest_check(sys_set_nonblock(fd, 1) == 0, "a socket can be made non-blocking");
    utest_check(sys_recvfrom(fd, 0, 0, &src, &sport, 0) == -1 && sys_errno() == EAGAIN,
          "a non-blocking receive is EAGAIN without waiting");

    sys_close(fd);
    utest_check(sys_recvfrom(fd, 0, 0, &src, &sport, 10) < 0, "a closed socket is a bad fd");

    // A DESCRIPTION MUST NOT INHERIT THE LAST ONE'S FLAGS. The fd table
    // is a pool, and `nonblock` used to survive a close: a program that
    // had set it handed the flag to the NEXT program's socket, whose
    // blocking receive then returned 0 at once and lost every reply.
    // It reproduced only after something unrelated had run, which is
    // why the check is here rather than left to be noticed.
    int fresh = sys_socket(NET_ABI_AF_INET, NET_ABI_SOCK_DGRAM, NET_ABI_IPPROTO_UDP);
    uint64_t t0 = sys_monotonic_ns();
    sys_recvfrom(fresh, 0, 0, &src, &sport, 60);
    utest_check((sys_monotonic_ns() - t0) / 1000000ull >= 40,
          "a reused descriptor does not inherit a non-blocking flag");
    sys_close(fresh);

    connected_checks();
    return utest_failed() ? 1 : 0;
}

// One flooding process: `count` datagrams of its own length, each holding
// its letter, a sequence number and the letter to the end. Exits 0 when
// the kernel took every one.
static int flood_sender(uint32_t dst, uint16_t port, int who, int count) {
    char buf[1400];
    size_t len = sizeof buf - (size_t)who * 150;
    memset(buf, 'A' + who, sizeof buf);
    int fd = sys_socket(NET_ABI_AF_INET, NET_ABI_SOCK_DGRAM, NET_ABI_IPPROTO_UDP);
    if (fd < 0) return 1;
    for (uint32_t seq = 0; seq < (uint32_t)count; seq++) {
        memcpy(buf + 1, &seq, sizeof seq);
        int tries = 0;
        while (sys_sendto(fd, buf, len, dst, port) < 0) {
            if (++tries > 500) return 1;
            sys_sleep_ms(1);   // ARP still resolving, or the ring full
        }
    }
    sys_close(fd);
    return 0;
}

static int flood(int argc, char **argv) {
    uint32_t dst = 0;
    int senders = argc == 6 ? atoi(argv[4]) : 0, count = argc == 6 ? atoi(argv[5]) : 0;
    if (senders < 1 || senders > 8 || count < 1 || !parse_ip(argv[2], &dst)) {
        printf("usage: udp_test flood <ip> <port> <senders 1-8> <count>\n");
        return 1;
    }
    int bad = 0, started = 0;
    for (int i = 0; i < senders; i++) {
        pid_t pid = fork();
        if (pid == 0) _exit(flood_sender(dst, (uint16_t)atoi(argv[3]), i, count));
        if (pid > 0) started++;
    }
    for (int i = 0; i < started; i++) {
        int st = 0;
        if (wait(&st) < 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) bad++;
    }
    printf("udp_test: flood done, %d of %d senders sent all %d\n", started - bad, senders, count);
    return bad || started != senders;
}

// connect() and ONE write(), to an address ARP has yet to find.
static int one_write(const char *ip, const char *port) {
    uint32_t dst;
    int fd = sys_socket(NET_ABI_AF_INET, NET_ABI_SOCK_DGRAM, NET_ABI_IPPROTO_UDP);
    if (!parse_ip(ip, &dst) || sys_connect(fd, dst, (uint16_t)atoi(port), 0) < 0) return 1;
    if (write(fd, "x", 1) != 1) { printf("udp_test: write: %s\n", strerror(sys_errno())); return 1; }
    printf("udp_test: 1 byte written\n");
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 4 && !strcmp(argv[1], "write")) return one_write(argv[2], argv[3]);
    if (argc > 1 && strcmp(argv[1], "flood") == 0) return flood(argc, argv);
    if (argc < 4) {
        // Only the no-argument mode reports through the harness; with
        // an address and a port this program is a one-shot SENDER that
        // tools/tests/sweep/net_test.py drives, and its output is the packet it got
        // back rather than a table of checks.
        utest_begin("udp_test", "UDP sockets: bind, connect and the refusals",
                    UTEST_VERDICT_FILE);
        local_checks();
        return utest_end();
    }

    uint32_t dst = 0;
    if (!parse_ip(argv[1], &dst)) {
        printf("udp_test: not an address: %s\n", argv[1]);
        return 1;
    }
    int port = atoi(argv[2]);
    const char *text = argv[3];

    int fd = sys_socket(NET_ABI_AF_INET, NET_ABI_SOCK_DGRAM, NET_ABI_IPPROTO_UDP);
    if (fd < 0) { printf("udp_test: no socket\n"); return 1; }

    int64_t rc = -1;
    for (int waited = 0; waited < REPLY_WAIT_MS; waited += POLL_MS) {
        rc = sys_sendto(fd, text, strlen(text), dst, (uint16_t)port);
        if (rc >= 0 || sys_errno() != EAGAIN) break;   // ARP still resolving
        sys_sleep_ms(POLL_MS);
    }
    if (rc < 0) {
        printf("udp_test: send failed (%s)\n", strerror(sys_errno()));
        return 1;
    }
    printf("udp_test: sent %lld bytes to %s:%d\n", (long long)rc, argv[1], port);

    char buf[512];
    uint32_t src = 0;
    uint16_t sport = 0;
    int64_t n = sys_recvfrom(fd, buf, sizeof buf - 1, &src, &sport, REPLY_WAIT_MS);
    if (n > 0) {
        buf[n] = 0;
        printf("udp_test: got %lld bytes from %u.%u.%u.%u:%u: %s\n",
               (long long)n, (src >> 24) & 0xFF, (src >> 16) & 0xFF,
               (src >> 8) & 0xFF, src & 0xFF, sport, buf);
        sys_close(fd);
        return 0;
    }
    printf("udp_test: no reply\n");
    sys_close(fd);
    return 1;
}
