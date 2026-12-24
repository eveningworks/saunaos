// What an identity may DO, from ring 3 (docs/design/users-design.md, stage B):
// the admin rows and a device claim need euid 0, the seat may mount and unmount only under
// /media/ and /net/, a signal needs the target's owner, and an elevated
// spawn needs privd's grant for exactly that command line, once. netd
// switches a card up or down for root or the seat alone (its own gate).
//
// What a broken version would still pass, and what stops it: a gate that
// let everyone through passes every check made as root, so each refusal
// is asked of a 1000 child; a gate that refused everyone passes the
// refusals, so the seat child's /media unmount must get PAST it (EINVAL,
// nothing mounted there); a seat rule matched as a prefix passes
// "/media/x", so "/media/../boot" must be refused; a grant that checked
// only the path passes the right argv, so a different argv must fail;
// a grant that was not spent passes once, so the second spawn must fail.
// A RIGHT (CRED_RIGHT_*, a service's Rights=) opens its own rows and no
// other: a child holding only `time` must reach settime's argument check
// (EINVAL, an out-of-range second -- the clock never moves) and be refused
// the network's and the mount's rows; one holding `net` and `mount` the
// reverse, its mounts still only under /media/ and /net/, and neither may
// use a seat row (eject) or a root one.
//
// SPAWNED by tools/tests/gate/usertest_run.py as root.
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "rt/sys.h"
#include "syscall_abi.h"
#include "cred_abi.h"
#include "signal_abi.h"
#include "proc_info.h"
#include "base/utest.h"
#include "base/uchan.h"
#include "net/unetctl.h"

#define SELF "/tests/priv_test"

static const uint32_t GROUPS[] = { 1000, 10 };

// What the grant says the elevated child's environment is -- the asker
// passes none, so seeing it proves the kernel used the grant's.
static char *g_env[] = { "PRIVTEST=granted", 0 };

static int wait_code(int pid) {
    int code = -1;
    if (sys_waitpid(pid, &code) != pid) return -1000;
    return code;
}

#define BAD_SEC 253402300800ull   // one past ktime_set()'s range: the clock never moves

static int g_netd_up;   // root reached netd: a child that cannot is a failure

static int spawn_as(const char *mode, unsigned cred_flags, int extra) {
    char *argv[] = { SELF, (char *)mode, g_netd_up ? "netd" : 0, 0 };
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.argv = argv;
    o.flags = SPAWN_ARGV | SPAWN_CREDS | extra;
    o.uid = o.gid = 1000;
    o.groups = GROUPS;
    o.ngroups = 2;
    o.cred_flags = cred_flags;
    return sys_spawn_opts(SELF, &o);
}

static int refused(int rc) { return rc < 0 && sys_errno() == EPERM; }

// netd's answer to `down` for a card that does not exist: NO_SUCH once
// past its seat-or-root gate, DENIED before it. -1: netd is not running.
static int netd_down_none(void) {
    struct uchan_client c;
    if (uchan_client_open(&c, NETCTL_SERVICE) < 0) return -1;
    struct netctl_msg m, r;
    memset(&m, 0, sizeof m);
    m.verb = NETCTL_DOWN;
    strlcpy(m.dev, "privtest0", sizeof m.dev);
    int ok = uchan_call(&c, &m, sizeof m, &r, sizeof r, 5000) == 0;
    uchan_client_close(&c);
    return ok ? (int)r.result : -2;
}

// Every refusal 1000 meets with or without the seat. A distinct code per
// check, so a failure names it.
static int common_refusals(void) {
    if (!refused(sys_modunload("priv_test_none"))) return 10;    // a root row
    if (!refused(sys_kill(1, 0))) return 11;                     // init is root's
    if (!refused(sys_kill(getppid(), 0))) return 12;             // so is the test
    int pid = fork();                                            // its own child is its own
    if (pid == 0) { for (;;) sys_sleep_ms(1000); }
    if (pid < 0 || sys_kill(pid, SIGKILL) != 0) return 13;
    wait_code(pid);
    char *argv[] = { SELF, "--whoami", 0 };
    if (!refused(sys_cred_grant(getpid(), SELF, argv, environ))) return 14; // root's call
    struct sys_spawn_opts o;                                     // no grant, no root
    sys_spawn_opts_init(&o);
    o.argv = argv;
    o.flags = SPAWN_ARGV | SPAWN_ELEVATED;
    if (!refused(sys_spawn_opts(SELF, &o))) return 15;
    // The gate comes before the index is read, so no device is touched:
    // without it this answers EINVAL.
    if (!refused(sys_dev_claim(-1))) return 16;
    if (!refused(sys_usb_claim(-1))) return 17;
    if (!refused(sys_settime(BAD_SEC, 0))) return 18;            // no right, no seat
    if (!refused(sys_net_rename("privtest0", "privtest1"))) return 19;
    return 0;
}

// Past the gate is EINVAL/ENODEV, never EPERM: the arguments are refused.
static int passes(int rc) { return rc < 0 && sys_errno() != EPERM; }

// What every rights child is refused: root's rows and the seat's.
static int rights_refusals(void) {
    if (!refused(sys_modunload("priv_test_none"))) return 50;
    if (!refused(sys_eject("/priv_test_none"))) return 51;   // a seat row
    return 0;
}

static int time_main(void) {
    if (!passes(sys_settime(BAD_SEC, 0))) return 60;
    if (!refused(sys_net_rename("privtest0", "privtest1"))) return 61;
    if (!refused(sys_umount("/media/priv_test_none"))) return 62;
    return rights_refusals();
}

static int netmount_main(void) {
    if (!refused(sys_settime(BAD_SEC, 0))) return 70;
    if (!passes(sys_net_rename("privtest0", "privtest1"))) return 71;
    if (!passes(sys_umount("/media/priv_test_none"))) return 72;
    if (!passes(sys_umount("/net/priv_test_none"))) return 73;
    if (!refused(sys_umount("/boot"))) return 74;              // the seat's points only
    if (!refused(sys_umount("/media/../boot"))) return 75;
    return rights_refusals();
}

static int noseat_main(void) {
    int rc = common_refusals();
    if (rc) return rc;
    if (!refused(sys_umount("/media/priv_test_none"))) return 20;  // the seat's, not ours
    int nd = netd_down_none();
    if ((g_netd_up || nd != -1) && nd != NETCTL_DENIED) return 21; // a card is the seat's
    return 0;
}

static int seat_main(void) {
    if (sys_umount("/media/priv_test_none") == 0 || sys_errno() == EPERM) return 30;
    if (!refused(sys_umount("/boot"))) return 31;
    if (!refused(sys_umount("/media/../boot"))) return 32;
    if (!refused(sys_umount("/media/"))) return 33;
    int nd = netd_down_none();
    if ((g_netd_up || nd != -1) && nd != NETCTL_NO_SUCH) return 34; // past netd's gate
    return common_refusals();
}

static int spawn_elevated(char *const *argv) {
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.argv = argv;
    o.flags = SPAWN_ARGV | SPAWN_ELEVATED;
    return sys_spawn_opts(SELF, &o);
}

// Started stopped; the test grants it `--whoami` before continuing it.
static int elevate_main(void) {
    char *wrong[] = { SELF, "--whoami", "extra", 0 };
    if (!refused(spawn_elevated(wrong))) return 40;            // not the granted argv
    char *argv[] = { SELF, "--whoami", 0 };
    int pid = spawn_elevated(argv);
    if (pid <= 0) return 41;
    if (wait_code(pid) != 7) return 42;                         // it ran as root
    if (!refused(spawn_elevated(argv))) return 43;              // the grant is spent
    if (geteuid() != 1000) return 44;                           // and we are still 1000
    return 0;
}

static int row_of(int pid, struct proc_info *out) {
    for (int i = 0; sys_proc_info(i, out) == 0; i++)
        if (out->pid == pid) return 1;
    return 0;
}

int main(int argc, char **argv) {
    g_netd_up = argc > 2 && !strcmp(argv[2], "netd");
    if (argc > 1 && !strcmp(argv[1], "--noseat")) return noseat_main();
    if (argc > 1 && !strcmp(argv[1], "--seat")) return seat_main();
    if (argc > 1 && !strcmp(argv[1], "--elevate")) return elevate_main();
    if (argc > 1 && !strcmp(argv[1], "--time")) return time_main();
    if (argc > 1 && !strcmp(argv[1], "--netmount")) return netmount_main();
    if (argc > 1 && !strcmp(argv[1], "--whoami")) {
        const char *e = getenv("PRIVTEST");
        return geteuid() != 0 ? 8 : (e && !strcmp(e, "granted")) ? 7 : 9;
    }

    utest_begin("priv_test", "the admin gate, the seat's mounts, the kill rule, elevated spawns",
                UTEST_VERDICT_FILE);

    int nd = netd_down_none();
    if (nd == -1) utest_notef("netd is not running: its seat-or-root checks are not made");
    else utest_checkf(nd == NETCTL_NO_SUCH, "root passes netd's gate: no such card (%d)", nd);
    g_netd_up = nd != -1;

    int pid = spawn_as("--noseat", 0, 0);
    int code = pid > 0 ? wait_code(pid) : -3000;
    utest_checkf(code == 0, "1000 without the seat: root's calls, a device claim, root's processes, the seat's "
                            "unmounts, an ungranted elevated spawn and netd's card switch are refused (%d)", code);

    pid = spawn_as("--seat", CRED_SEAT, 0);
    code = pid > 0 ? wait_code(pid) : -3000;
    utest_checkf(code == 0, "1000 with the seat: unmounts under /media/ pass the gate, "
                            "/boot and /media/../boot do not, netd takes its card switch, root's calls still refused (%d)", code);

    pid = spawn_as("--time", CRED_RIGHT_TIME, 0);
    code = pid > 0 ? wait_code(pid) : -3000;
    utest_checkf(code == 0, "1000 with the time right: settime passes the gate, the network's, the "
                            "mount's, the seat's and root's rows do not (%d)", code);

    pid = spawn_as("--netmount", CRED_RIGHT_NET | CRED_RIGHT_MOUNT, 0);
    code = pid > 0 ? wait_code(pid) : -3000;
    utest_checkf(code == 0, "1000 with the net and mount rights: a rename and an unmount under /media/ and "
                            "/net/ pass the gate, settime, /boot, the seat's and root's rows do not (%d)", code);

    pid = spawn_as("--elevate", CRED_SEAT, SPAWN_STOPPED);
    struct proc_info pi;
    utest_check(pid > 0 && row_of(pid, &pi) && (pi.cred_flags & CRED_SEAT),
                "proc_info says a seat process holds the seat");
    char *wargv[] = { SELF, "--whoami", 0 };
    int g = pid > 0 ? sys_cred_grant(pid, SELF, wargv, g_env) : -1;
    utest_checkf(g == 0, "root grants it one elevated spawn (%d)", g);
    if (pid > 0) sys_kill(pid, SIGCONT);
    code = pid > 0 ? wait_code(pid) : -3000;
    utest_checkf(code == 0, "the granted command line runs as root, with the grant's environment, "
                            "once, and no other does (%d)", code);

    return utest_end();
}
