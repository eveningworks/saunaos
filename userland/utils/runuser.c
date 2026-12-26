// runuser -- run one command as another account, util-linux's runuser:
// for ROOT only (the spawn is SPAWN_CREDS), asks nothing, and the child
// keeps this program's folder and terminal. What the GUI tests make a
// fixture with, so it belongs to the account the app runs as
// (the debug console's `as`, kernel/core/debug_console.c).
//
// `--desktop` is the other shape, systemd-run --user's and Task
// Scheduler's "only when the user is logged on": the signed-in desktop
// STARTS the command (its `gui spawn`), so it is the desktop's child
// with its account, login session, seat, environment and folder --
// exactly a Start-menu launch, which nothing built here could match.
#include "base/uaccount.h"
#include "base/uargs.h"
#include "base/udiag.h"
#include "rt/sys.h"
#include "diag_abi.h"    // DIAG_CMD_LEN
#include "query_abi.h"   // QUERY_TTY: the registered compositor
#include <errno.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static const char *g_user;
static int g_desktop;

static const struct uargs_opt OPTS[] = {
    { "user", 'u', "USER", "the account to run COMMAND as", 0, &g_user, 0 },
    { "desktop", 'd', 0, "have the signed-in desktop start COMMAND, as its own launch;\n"
                         "with -u, only when the desktop is USER's", &g_desktop, 0, 0 },
    { 0 },
};

static const struct uargs_prog PROG = {
    "runuser", "-u USER COMMAND [ARG]...\n--desktop [-u USER] COMMAND [ARG]...",
    "Run COMMAND as USER: its uid, its groups from /etc/group, and HOME,\n"
    "USER, LOGNAME and SHELL from its line in /etc/passwd. With --desktop,\n"
    "the signed-in desktop starts it and runuser prints its pid.",
    OPTS, 0,
    "Root only, and asks for nothing -- an account runs a command as\n"
    "administrator with sudo instead.",
    0, 1, 0, 0,
};

static int runnable(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && !S_ISDIR(st.st_mode);
}

// COMMAND as a path: as given when it has a '/', else the first PATH
// entry holding it.
static int resolve(const char *cmd, char *out, size_t cap) {
    if (strchr(cmd, '/')) {
        snprintf(out, cap, "%s", cmd);
        return runnable(out) ? 0 : -1;
    }
    const char *path = getenv("PATH");
    if (!path || !*path) path = "/bin";
    for (const char *s = path; *s; ) {
        const char *e = strchr(s, ':');
        size_t n = e ? (size_t)(e - s) : strlen(s);
        if (n) {
            snprintf(out, cap, "%.*s/%s", (int)n, s, cmd);
            if (runnable(out)) return 0;
        }
        if (!e) break;
        s = e + 1;
    }
    return -1;
}

// Appends `w` to `line` as one word of the kernel's spawn string
// (elf_argv_from_string(), tosh's quoting): bare when nothing in it needs
// quoting, else '...', else "..." escaping only `"` and `\`. 0 when it
// does not fit `cap`.
static int add_word(char *line, size_t cap, const char *w) {
    size_t n = strlen(line);
    int plain = *w != '\0' && !strpbrk(w, " '\"\\");
    char q = strchr(w, '\'') ? '"' : '\'';
    if (n + 4 > cap) return 0;                            // a blank, two quotes, the NUL
    line[n++] = ' ';
    if (!plain) line[n++] = q;
    for (const char *p = w; *p; p++) {
        if (n + 4 > cap) return 0;                        // an escape, the byte, the last quote, the NUL
        if (q == '"' && !plain && (*p == '"' || *p == '\\')) line[n++] = '\\';
        line[n++] = *p;
    }
    if (!plain) line[n++] = q;
    line[n] = '\0';
    return 1;
}

// The registered compositor's process, from the table; 0 when no desktop
// is up.
static int desktop_proc(struct proc_info *out) {
    struct query_tty t;
    if (sys_query_record(QUERY_TTY, 0, &t, sizeof t) < (int)sizeof t ||
        !(t.flags & QUERY_TTY_COMPOSITOR) || !t.compositor_pid)
        return 0;
    for (int i = 0; sys_proc_info(i, out) == 0; i++)
        if (out->pid && (uint64_t)out->pid == t.compositor_pid) return 1;
    return 0;
}

static int run_in_desktop(int argc, char **argv, const char *path) {
    struct proc_info d;
    if (!desktop_proc(&d)) {
        fprintf(stderr, "runuser: no desktop is running\n");
        return 1;
    }
    // The login screen is a desktop with no session: what it started
    // would be the greeter's.
    if (!d.session) {
        fprintf(stderr, "runuser: no one is signed in to the desktop\n");
        return 1;
    }
    if (g_user) {
        // getpwnam() and getpwuid() share one static entry: the uid is
        // read out of the first before the second is looked up.
        struct passwd *want = getpwnam(g_user);
        if (!want) {
            fprintf(stderr, "runuser: user %s does not exist\n", g_user);
            return 1;
        }
        if (want->pw_uid != d.euid) {
            struct passwd *pw = getpwuid(d.euid);
            fprintf(stderr, "runuser: the desktop is %s's, not %s's\n",
                    pw ? pw->pw_name : "another account", g_user);
            return 1;
        }
    }

    // The desktop's `spawn` takes the path as one blank-separated word
    // with no quoting, and resolves a relative one from ITS folder.
    if (strpbrk(path, " \t'\"\\")) {
        fprintf(stderr, "runuser: --desktop cannot start a path with a blank, a quote or a "
                        "backslash in it: %s\n", path);
        return 1;
    }
    char *abs = 0;
    if (path[0] != '/') {
        char *cwd = getcwd(0, 0);   // malloc'd, sized to fit
        if (!cwd || asprintf(&abs, "%s/%s", cwd, path) < 0) {
            free(cwd);
            fprintf(stderr, "runuser: %s: cannot make the path absolute\n", path);
            return 1;
        }
        free(cwd);
        path = abs;
    }

    // `spawn PATH ARGS`, the arguments split the kernel's way.
    static char line[DIAG_CMD_LEN + 1];   // past what a frame should hold
    snprintf(line, sizeof line, "spawn");
    int fits = add_word(line, sizeof line, path);
    for (int i = 1; fits && i < argc; i++) fits = add_word(line, sizeof line, argv[i]);
    free(abs);
    if (!fits || strlen(line) > DIAG_CMD_LEN - 1) {
        fprintf(stderr, "runuser: the command line is longer than the desktop takes (%d bytes)\n",
                DIAG_CMD_LEN - 1);
        return 1;
    }

    char *reply = 0;
    int rc = udiag_ask("gui", line, &reply);
    if (rc != UDIAG_OK) {
        fprintf(stderr, "runuser: %s\n",
                rc == UDIAG_BUSY    ? "the desktop is busy with another diagnostic -- try again" :
                rc == UDIAG_NONE    ? "the desktop is not taking commands yet -- try again" :
                rc == UDIAG_TIMEOUT ? "the desktop did not answer" :
                rc == UDIAG_GONE    ? "the desktop stopped answering" :
                rc == UDIAG_UNKNOWN ? "this desktop has no `spawn`" :
                                      "out of memory");
        return 1;
    }
    // "gui: spawned "PATH" as pid N" (wm_debug_drive.c's cmd_spawn()).
    const char *at = strstr(reply, " as pid ");
    int pid = at ? atoi(at + 8) : 0;
    if (pid <= 0) {
        fprintf(stderr, "runuser: %s", *reply ? reply : "the desktop started nothing\n");
        free(reply);
        return 1;
    }
    free(reply);
    printf("%d\n", pid);
    return 0;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (!g_user && !g_desktop) return uargs_error(&PROG, "missing -u USER");
    if (a.argc < 1) return uargs_error(&PROG, "missing COMMAND");
    if (geteuid() != 0) {
        fprintf(stderr, "runuser: may only be used by root\n");
        return 1;
    }
    char path[1024];
    if (resolve(a.argv[0], path, sizeof path) < 0) {
        fprintf(stderr, "runuser: %s: command not found\n", a.argv[0]);
        return 127;
    }
    if (g_desktop) return run_in_desktop(a.argc, a.argv, path);
    char **cargv = calloc((size_t)a.argc + 1, sizeof *cargv);
    if (!cargv) return 1;
    for (int i = 0; i < a.argc; i++) cargv[i] = a.argv[i];

    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    struct uaccount_spawn acct;
    if (uaccount_spawn_init(&acct, &o, g_user, environ) < 0) {
        fprintf(stderr, errno == ENOENT ? "runuser: user %s does not exist\n"
                                        : "runuser: out of memory\n", g_user);
        return 1;
    }
    o.argv = cargv;
    o.flags |= SPAWN_ARGV;
    // A pipe or socket is handed on; a terminal is inherited as it is.
    if (!isatty(0)) o.stdin_fd = 0;
    if (!isatty(1)) o.stdout_fd = 1;
    int pid = sys_spawn_opts(path, &o);
    int e = sys_errno();
    uaccount_spawn_release(&acct);
    if (pid < 0) {
        fprintf(stderr, "runuser: %s: %s\n", a.argv[0], sys_strerror(e));
        return 1;
    }
    int code = 1;
    if (sys_waitpid(pid, &code) < 0) return 1;
    return code;
}
