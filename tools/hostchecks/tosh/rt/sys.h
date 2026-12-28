// rt/sys.h for a tosh built on the host (tosh_hostcheck.py): the handful
// of calls it makes that POSIX has no name for, over Linux's own.
#ifndef TOSH_HOST_SYS_H
#define TOSH_HOST_SYS_H
#include <stdint.h>

#define SYS_WAITPID 1
#define SYS_RETRY   0
#define SPAWN_FOREGROUND 1

struct sys_spawn_opts {
    char *const *argv;
    char **env;
    int stdin_fd, stderr_fd, pgid;
    unsigned flags, sigdefault;
};
void sys_spawn_opts_init(struct sys_spawn_opts *o);
int sys_spawn_opts(const char *path, const struct sys_spawn_opts *o);
int sys_waitpid(int pid, int *code);
int sys_waitpid_untraced(int pid, int *code);
int sys_waitpid_check(int pid, int *code);
int64_t sys_call(uint64_t nr, uint64_t pid, uint64_t code, uint64_t flags);
#define PROC_NAME_MAX 32
struct proc_info { int pid; char name[PROC_NAME_MAX]; };
int sys_proc_info(int slot, struct proc_info *out);   // -1: no table here
int sys_tcsetpgrp(int fd, int pgid);
#endif
