// WIN_REQ_LAUNCH, the compositor's half: a program started for a client that may not start one
// (abi/win_proto.h has the contract). THE POLICY IS AN ALLOW-LIST OF TWO, BOTH WAYS -- what the
// asker IS comes from the kernel, never from what it says: a w16 may start /bin/w16 with "--" and an
// existing file (a Win16 program starting another, userland/utils/w16/shell16.c); and a ROOT client
// may start one program, no arguments, as the person at the desktop -- the Updates page reopening an
// app it restarted, which as root it could not start as them. Any other client, a sandboxed parser
// of hostile input included, is refused before the path is even looked at. A client asks with pieces of each argument; the last
// message starts it and is answered with the pid -- ON A LATER FRAME: the file's check and the spawn
// wait on the volume, so they run on the spawn thread (wm_spawn.h), and the answer goes when it
// is done. The asker is parked in its call meanwhile, so nothing else is answered on its ring.
#include "wm_internal.h"
#include "wm_spawn.h"
#include "base/ugrow.h"
#include "base/upeer.h"
#include "kapi.h"
#include "rt/sys.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#define W16_BIN "/bin/w16"

struct launch_asm {
    int pid;
    int nargs, bad;
    char arg[WIN_LAUNCH_ARGS][WIN_LAUNCH_ARG_MAX];
};
static struct launch_asm *g_asm;
static int g_nasm, g_asm_cap;

static struct launch_asm *asm_of(int pid) {
    for (int i = 0; i < g_nasm; i++) if (g_asm[i].pid == pid) return &g_asm[i];
    if (!UGROW(g_asm, g_asm_cap, g_nasm + 1)) return 0;
    struct launch_asm *a = &g_asm[g_nasm++];
    memset(a, 0, sizeof *a);
    a->pid = pid;
    return a;
}

static void asm_done(int pid) {
    for (int i = 0; i < g_nasm; i++)
        if (g_asm[i].pid == pid) { g_asm[i] = g_asm[--g_nasm]; return; }
}

static void refused(int conn, int err) {
    char line[96];
    snprintf(line, sizeof line, "wm: launch for pid %d refused (%d)\n", conn, err);
    sys_eprint(line);
}

// The answers owed, by ticket: a client that goes away meanwhile takes its
// entry with it, so its pid, reused by the time the spawn is done, is not
// answered something it never asked.
struct owed { int conn; unsigned ticket; };
static struct owed *g_owed;
static int g_nowed, g_owed_cap;
static unsigned g_ticket;

static void started(int pid, void *ctx) {
    unsigned ticket = (unsigned)(uintptr_t)ctx;
    int conn = -1;
    for (int i = 0; i < g_nowed; i++)
        if (g_owed[i].ticket == ticket) { conn = g_owed[i].conn; g_owed[i] = g_owed[--g_nowed]; break; }
    if (pid > 0) wm_track_launched(pid);
    else refused(conn, pid < 0 ? pid : -EPERM);
    if (conn >= 0) wm_client_launch_answer(conn, pid > 0 ? pid : pid < 0 ? pid : -EPERM);
}

// The policy, on the frame (a process query, no file); 0 when the spawn
// thread has it and will answer, else the refusal.
static int start(int conn, const struct launch_asm *a) {
    // w16's rule first: a w16 running as root is still a w16 starting a program.
    struct upeer peer;
    int w16 = wm_pid_is_program(a->pid, W16_BIN);
    int root = !w16 && upeer_of(a->pid, &peer) && peer.euid == 0;
    if (root) {
        if (a->bad || a->nargs != 1 || a->arg[0][0] != '/') return -EPERM;
    } else {
        if (!w16) return -EPERM;
        if (a->bad || a->nargs < 3 || strcmp(a->arg[0], W16_BIN) || strcmp(a->arg[1], "--") ||
            a->arg[2][0] != '/')
            return -EPERM;
    }
    char *argv[WIN_LAUNCH_ARGS + 1];
    for (int i = 0; i < a->nargs; i++) argv[i] = (char *)a->arg[i];
    argv[a->nargs] = 0;
    if (!UGROW(g_owed, g_owed_cap, g_nowed + 1)) return -ENOMEM;
    unsigned ticket = ++g_ticket;
    g_owed[g_nowed++] = (struct owed){ conn, ticket };
    if (root) wm_spawn_argv(argv, 0, started, (void *)(uintptr_t)ticket);
    else wm_spawn_argv_file(argv, 0, 2, started, (void *)(uintptr_t)ticket);
    return 0;
}

// One message of a launch from `pid`; 1 with *reply set when it was the last and was refused.
int wm_launch_piece(int pid, int a, const char *text, int *reply) {
    struct launch_asm *as = asm_of(pid);
    if (!as) {
        if (a != WIN_LAUNCH_END) return 0;
        *reply = -ENOMEM;
        return 1;
    }
    if (a == WIN_LAUNCH_END) {
        *reply = start(pid, as);
        if (*reply < 0) refused(pid, *reply);
        asm_done(pid);
        return *reply < 0;
    }
    if (a < 0 || a >= WIN_LAUNCH_ARGS || a > as->nargs) { as->bad = 1; return 0; }
    if (a == as->nargs) as->nargs++;
    size_t l = strlen(as->arg[a]), n = strlen(text);
    if (l + n >= WIN_LAUNCH_ARG_MAX) as->bad = 1;
    else memcpy(as->arg[a] + l, text, n + 1);
    return 0;
}

// The client went away mid-launch: what it sent is dropped, and nothing
// is answered to it once its spawn is done.
void wm_launch_forget(int pid) {
    asm_done(pid);
    for (int i = 0; i < g_nowed; i++)
        if (g_owed[i].conn == pid) g_owed[i--] = g_owed[--g_nowed];
}
