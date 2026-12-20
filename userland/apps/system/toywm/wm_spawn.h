#ifndef TOYWM_WM_SPAWN_H
#define TOYWM_WM_SPAWN_H
// STARTING A PROGRAM WITHOUT THE FRAME WAITING FOR IT: a spawn reads the
// program's file and its libraries' headers under the volume's lock, so it
// runs on a spawn thread of its own (wm_spawn.c says why not the worker) and the pid comes back on a
// later frame -- GIO's g_spawn_async shape. The arguments are copied; the
// caller's may go at once.
//
// `done` runs on the frame thread with the pid (<= 0: it did not start).
// With `done` NULL the pid is tracked for reaping (wm_track_launched()) and
// a failure is logged naming the program.

typedef void (*wm_spawn_done)(int pid, void *ctx);

// argv[0] is the program. `env` NULL is the WM's own environment.
void wm_spawn_argv(char *const *argv, char *const *env, wm_spawn_done done, void *ctx);
// The same, starting it only if argv[file_arg] (> 0) is an existing
// regular file -- checked on the spawn thread, as its stat waits on the
// volume too. `done` gets -ENOENT (none) or -EPERM (not a file) otherwise,
// and -EINVAL at once when argv has no such argument.
void wm_spawn_argv_file(char *const *argv, char *const *env, int file_arg, wm_spawn_done done,
                        void *ctx);
// sys_spawn(path, arg)'s shape: one argument string, or NULL, split by the
// kernel as sys_spawn()'s is (quotes and escapes included).
void wm_spawn(const char *path, const char *arg, wm_spawn_done done, void *ctx);

// The program that opens `path` (base/uopen.h's uopen_spawn(), whose
// decision reads the file). NOT /bin/open: it exits at once, what it
// started is an orphan, and an orphan's window is kept from the focus
// (wm_attention.c).
void wm_spawn_open(const char *path, wm_spawn_done done, void *ctx);

// Each frame: hands finished spawns to their `done`.
void wm_spawn_poll(void);
// Spawns asked for and not yet handed back -- what `gui sync` waits on too.
int wm_spawn_pending(void);

#endif
