#ifndef TOSH_JOBS_H
#define TOSH_JOBS_H

#ifdef __cplusplus
extern "C" {
#endif

// The shell's JOB TABLE: what `jobs`, `fg` and `bg` are lists of.
//
// **A JOB IS A PROCESS GROUP, AND THE TABLE IS THE ONLY PLACE IT HAS A
// NAME.** The kernel knows about processes and groups; it has no idea
// that `cat big | grep x` is one thing a person started, which of its
// stages to report a status from, or what to print when they ask what
// is suspended. That is a shell's bookkeeping in every Unix -- bash,
// dash and zsh all keep exactly this table -- and it is a shell's here
// for the same reason: nothing in the kernel would be improved by
// learning what a command line looked like.
//
// ITS OWN FILE, not another section of tosh.c, because it is state that
// outlives a command line while everything in tosh.c serves one. The
// split is by lifetime, which is the honest seam.
//
// WHAT IT DELIBERATELY IS NOT: a process table. It never enumerates,
// never asks the kernel what exists, and holds no opinion about any
// process it did not start. A job that dies while nobody is looking is
// found by asking after ITS pid, not by scanning -- `ps` is the program
// that scans, and duplicating it here would be a second, worse one.

struct tosh_job {
    int  id;      // 1-based, what `[1]` prints. 0 means a free slot
    int  pgid;    // the group -- what a signal is aimed at
    // **EVERY STAGE, NOT JUST THE LAST.** A job is a pipeline, and a
    // shell must reap all of it: `fg` on a resumed `a | b` that waited
    // only for `b` left `a` a zombie forever, holding a slot nothing
    // would ever free. The LAST one's status is the job's, as in sh --
    // so the order here is the pipeline's order and matters.
    int  *pid;    // npid of them, allocated
    int  npid;
    int  stopped; // suspended, rather than running in the background
    int  done;    // finished, with `status`, and kept until it is asked for
    int  status;
    unsigned seq; // the order they were started in
    char *cmd;    // the command line as typed, for `jobs`; allocated
};

// Adds a job -- copying `pids` and `cmd` -- and returns its id, or 0 when out of memory (which is
// reported to the user rather than silently dropping the job: a job
// nobody can name is one nobody can resume). The table grows.
//
// The new job becomes CURRENT, and whatever was current becomes
// previous -- the `+` and `-` markers `jobs` prints, and what a bare
// `fg` means. bash's rule, because a person typing `fg` means the one
// they just suspended.
int tosh_jobs_add(int pgid, const int *pids, int npid, const char *cmd,
                  int stopped);

// The job with `id`, or the CURRENT job when `id` is 0. NULL if there
// is no such job -- including "no jobs at all", which is the answer a
// bare `fg` gets in an empty shell.
struct tosh_job *tosh_jobs_get(int id);

// Asks after every stage of `job`, without waiting: sets `stopped`, or
// `done` and its status, when that is what became of it.
void tosh_job_check(struct tosh_job *job);

// ...of every job. A script calls it, which has no prompt to reap at.
void tosh_jobs_poll(void);

// Before a job of `pid` is added: drops a finished one of the same pid,
// which has come round, and the oldest finished one past a few hundred --
// a script that never waits would keep them all.
void tosh_jobs_forget(int pid);

// The job whose last process is `pid`, or NULL.
struct tosh_job *tosh_jobs_by_pid(int pid);

// Forgets a job. Called when it exits, never when it merely stops.
void tosh_jobs_remove(int id);

// Forgets every job -- a forked subshell's first act, since the jobs
// are its parent's to wait for, not its own.
void tosh_jobs_clear(void);

// 1 if any job is in the table.
int tosh_jobs_any(void);

// Walks the table oldest id first, calling `fn` with each job and the
// marker character for it -- '+' for the current job, '-' for the
// previous, ' ' otherwise. That marker is the one piece of formatting
// this module owns, because it is the one piece derived from state only
// this module has.
void tosh_jobs_each(void (*fn)(void *ctx, const struct tosh_job *job, char marker),
                    void *ctx);

// Ids run 1..tosh_jobs_cap() at most: the lowest free id is reused.
int tosh_jobs_cap(void);

// The id of the current job, or 0.
int tosh_jobs_current(void);

#ifdef __cplusplus
}
#endif

#endif
