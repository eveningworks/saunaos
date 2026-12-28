// tosh on the host: the library's syscalls over Linux's, and a main()
// that runs a script or a `-c`, as userland/utils/tosh.c does away from a
// prompt. For tosh_hostcheck.py.
#include "base/tosh.h"
#include "rt/sys.h"
#include "signal_abi.h"
#include "ksignal.h"
#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>

static int code_of(int st) {
    if (WIFSTOPPED(st)) return SIGNAL_STOP_BASE + WSTOPSIG(st);
    return WIFSIGNALED(st) ? SIGNAL_EXIT_BASE + WTERMSIG(st) : WEXITSTATUS(st);
}

int sys_waitpid(int pid, int *code) {
    int st, r;
    do r = waitpid(pid, &st, 0); while (r < 0 && errno == EINTR);
    if (r > 0 && code) *code = code_of(st);
    return r;
}
int sys_waitpid_untraced(int pid, int *code) { return sys_waitpid(pid, code); }
int sys_waitpid_check(int pid, int *code) {
    int st, r = waitpid(pid, &st, WNOHANG);
    if (r > 0 && code) *code = code_of(st);
    return r;
}
int64_t sys_call(uint64_t nr, uint64_t pid, uint64_t code, uint64_t flags) {
    int st, r = waitpid((int)pid, &st, 0);
    (void)nr; (void)flags;
    if (r < 0) return -errno;
    *(int *)(uintptr_t)code = code_of(st);
    return r;
}
int sys_proc_info(int slot, struct proc_info *out) { (void)slot; (void)out; return -1; }
int sys_tcsetpgrp(int fd, int pgid) { (void)fd; (void)pgid; return 0; }

void sys_spawn_opts_init(struct sys_spawn_opts *o) {
    memset(o, 0, sizeof *o);
    o->stdin_fd = o->stderr_fd = -1;
}

// Only 0, 1 and 2 cross a spawn there, so only they do here: a script
// that needs more has to have gone another way.
int sys_spawn_opts(const char *path, const struct sys_spawn_opts *o) {
    char self[4096];
    if (strcmp(path, "/bin/tosh") == 0) {
        ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
        self[n > 0 ? n : 0] = 0;
        path = self;
    }
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    if (o->stdin_fd >= 0) posix_spawn_file_actions_adddup2(&fa, o->stdin_fd, 0);
    if (o->stderr_fd >= 0) posix_spawn_file_actions_adddup2(&fa, o->stderr_fd, 2);
    posix_spawn_file_actions_addclosefrom_np(&fa, 3);
    int pid, err = posix_spawn(&pid, path, &fa, 0, o->argv, o->env);
    posix_spawn_file_actions_destroy(&fa);
    if (err) { errno = err; return -1; }
    return pid;
}

const char *signal_name(int sig) { const char *s = sigabbrev_np(sig); return s ? s : "?"; }
int signal_from_name(const char *name) {
    char *end;
    long v = strtol(name, &end, 10);
    if (end != name && !*end) return v > 0 && v < 32 ? (int)v : 0;
    if (strncasecmp(name, "SIG", 3) == 0) name += 3;
    for (int i = 1; i < 32; i++) if (strcasecmp(signal_name(i), name) == 0) return i;
    return 0;
}

char *upath_join(const char *dir, const char *name) {
    char *r;
    return asprintf(&r, "%s%s%s", dir, dir[strlen(dir) - 1] == '/' ? "" : "/", name) < 0 ? 0 : r;
}
int upath_find_program(const char *name, char **out) {
    static const char *const DIRS[] = { "/bin", "/usr/bin", 0 };
    *out = 0;
    if (!*name) return 0;
    if (strchr(name, '/')) return (*out = strdup(name)) ? 1 : -1;
    for (int i = 0; DIRS[i]; i++) {
        char *p = upath_join(DIRS[i], name);
        if (access(p, X_OK) == 0) { *out = p; return 1; }
        free(p);
    }
    return 0;
}

size_t k_itoa(int64_t v, char *out, size_t cap) { return (size_t)snprintf(out, cap, "%lld", (long long)v); }

int main(int argc, char **argv) {
    static struct tosh sh;   // static: what it holds at exit is no leak
    tosh_init(&sh, tosh_fd_sink, (void *)1L);
    sh.err_ctx = (void *)2L;
    sh.script = 1;
    int code, i = 1, command = 0;
    for (; i < argc && argv[i][0] == '-'; i++)
        for (const char *c = argv[i] + 1; *c; c++) { if (*c == 'c') command = 1; else tosh_set_option(&sh, *c, 1); }
    if (i >= argc) {
        code = tosh_run_fd(&sh, 0);
    } else if (command) {
        if (i + 1 < argc) { sh.name = argv[i + 1]; tosh_set_params(&sh, argv + i + 2, argc - i - 2); }
        code = tosh_run_line(&sh, argv[i]);
    } else {
        sh.name = argv[i];
        tosh_set_params(&sh, argv + i + 1, argc - i - 1);
        code = tosh_run_file(&sh, argv[i]);
    }
    return tosh_finish(&sh, code) & 0xff;
}
