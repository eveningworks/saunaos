#ifndef LINUX_SHIM_HANDLERS_H
#define LINUX_SHIM_HANDLERS_H

// Every handler answers.h may name; shim.h says what a handler is.
#include "shim.h"

// file.c
LX_CALL(stat);
LX_CALL(fstat);
LX_CALL(statx);
LX_CALL(open);
LX_CALL(close);
LX_CALL(read);
LX_CALL(write);
LX_CALL(lseek);
LX_CALL(dup);
LX_CALL(dup2);
LX_CALL(dupfd);
LX_CALL(pipe);
LX_CALL(sync);
LX_CALL(fsync);
LX_CALL(fd_cloexec);
LX_CALL(set_nonblock);
LX_CALL(fcntl_lock);
LX_CALL(unlink);
LX_CALL(mkdir);
LX_CALL(rename2);
LX_CALL(rename);
LX_CALL(link);
LX_CALL(truncate);
LX_CALL(ftruncate);
LX_CALL(chmod);
LX_CALL(fchmod);
LX_CALL(chown);
LX_CALL(fchown);
LX_CALL(umask);
LX_CALL(utimens);
LX_CALL(futimens);
LX_CALL(getcwd);
LX_CALL(chdir);
LX_CALL(getdents);
LX_CALL(fs_generation_of);
// mem.c
LX_CALL(sbrk);
LX_CALL(mmap);
LX_CALL(munmap);
LX_CALL(mprotect);
LX_CALL(mlockall);
LX_CALL(clock_page);
LX_CALL(shm_open);
LX_CALL(shm_unlink);
LX_CALL(shm_grant);
// proc.c
LX_CALL(futex_wait);
LX_CALL(futex_wake);
LX_CALL(wakeword);
LX_CALL(thread_create);
LX_CALL(gettid);
LX_CALL(set_tid_address);
LX_CALL(thread_exit);
LX_CALL(thread_join);
LX_CALL(thread_detach);
LX_CALL(set_tls);
LX_CALL(exit);
LX_CALL(getpid);
LX_CALL(yield);
LX_CALL(fork);
LX_CALL(setpgid);
LX_CALL(getpgid);
LX_CALL(setsid);
LX_CALL(getsid);
LX_CALL(spawn);
LX_CALL(exec);
LX_CALL(waitpid);
LX_CALL(kill);
LX_CALL(sigaction);
LX_CALL(sigprocmask);
LX_CALL(sigsuspend);
// misc.c
LX_CALL(monotonic_ns);
LX_CALL(ticks);
LX_CALL(gettime);
LX_CALL(sleep);
LX_CALL(getrandom);
LX_CALL(getcred);
LX_CALL(proc_info);
LX_CALL(pledge);
LX_CALL(unveil);
LX_CALL(set_abort_msg);
LX_CALL(prctl);
LX_CALL(setting);
LX_CALL(query);
LX_CALL(snd_open);
LX_CALL(snd_ctl);
LX_CALL(open_ctty);
LX_CALL(notify_ready);
LX_CALL(win_request);

#endif
