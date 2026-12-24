// The environment: getenv/setenv/unsetenv/putenv, and the thing that
// actually matters -- that a CHILD INHERITS one.
//
// **THE INHERITANCE CHECK IS THE POINT, and it cannot be done in one
// process.** Everything else here is string handling in a table; only a
// real spawn proves the blob was flattened, crossed the syscall
// boundary, was placed on a different process's initial stack, and was
// found there by that process's crt0. So this test spawns
// /tests/env_child and reads back what the child saw, through a pipe.
//
// The child is told to look for a variable this parent invented at
// RUNTIME, not one init seeded -- a child finding PATH proves only that
// init ran, while a child finding a value this process chose a
// millisecond ago proves the whole path.
//
// IT IS SPAWNED, NOT `run`. The parent has to block reading the pipe
// the child writes to, and the legacy `run` loader has no scheduler
// slot to block on -- under it the read returns immediately and the
// child's output is simply missed, which reads exactly like the
// environment not crossing. The verdict also goes to a FILE, since a
// spawned program's console output arrives while the harness is between
// commands.
//
// Prints one line per check and exits with the number of failures.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include "rt/sys.h"
#include "syscall_abi.h"   // SPAWN_ARGS_MAX
#include "base/utest.h"
#include "strvec_digest.h"


static char putenv_buf[] = "PUTENV_VAR=static-storage";

// Spawns /tests/env_child with `env` and collects its one line. The
// spawn's return (a pid, or -1 with errno) goes to `*pid_out`.
static int spawn_child(const char *args, char *const *argv, char **env,
                       char *out, size_t cap, int *pid_out) {
    int p[2];
    *pid_out = -1;
    out[0] = '\0';
    if (sys_pipe(p) != 0) return -1;
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.args = args;
    o.argv = argv;
    o.env = env;
    o.stdout_fd = p[1];
    int pid = sys_spawn_opts("/tests/env_child", &o);
    sys_close(p[1]);
    *pid_out = pid;
    if (pid < 0) { sys_close(p[0]); return -1; }
    size_t n = 0;
    for (;;) {
        long r = sys_read(p[0], out + n, cap - 1 - n);
        if (r <= 0) break;
        n += (size_t)r;
        if (n >= cap - 1) break;
    }
    out[n] = '\0';
    sys_close(p[0]);
    sys_waitpid(pid, 0);
    return (int)n;
}

// What env_child --digest prints for `env`.
static void env_digest(char *const *env, char *out, size_t cap) {
    size_t n = 0, bytes;
    while (env[n]) n++;
    unsigned long h = strvec_fnv(env, &bytes);
    snprintf(out, cap, "n=%zu bytes=%zu fnv=%lx\n", n, bytes, h);
}

// A test environment: `count` entries "E<i>=<pattern>", lengths varying
// with i, then one "BIG=" entry filling the blob to `total` bytes in all
// (its double-NUL terminator included). Static: one at a time.
enum { ENV_N_MAX = 3000 };
static char env_strings[ENV_N_MAX][80];
static char env_big[SPAWN_ARGS_MAX];
static char *env_vec[ENV_N_MAX + 2];

static char **make_env(int count, size_t total) {
    size_t used = 1;   // the empty string that ends the blob
    for (int i = 0; i < count; i++) {
        int len = snprintf(env_strings[i], 16, "E%d=", i);
        int vlen = 1 + (i * 13) % 60;
        for (int k = 0; k < vlen; k++) env_strings[i][len + k] = (char)('a' + (i * 7 + k) % 26);
        env_strings[i][len + vlen] = '\0';
        env_vec[i] = env_strings[i];
        used += (size_t)(len + vlen) + 1;
    }
    size_t biglen = total - used - 1;   // its own NUL
    memcpy(env_big, "BIG=", 4);
    for (size_t k = 4; k < biglen; k++) env_big[k] = (char)('A' + k % 23);
    env_big[biglen] = '\0';
    env_vec[count] = env_big;
    env_vec[count + 1] = 0;
    return env_vec;
}

int main(void) {
    utest_begin("env_test", "getenv/setenv, and a child inheriting", UTEST_VERDICT_FILE);

    // --- what init seeded, IF this process descends from init --------
    //
    // It may not. The ring-0 shell's `run` starts a program through the
    // legacy loader, which has no parent with an environment to pass --
    // so a program run that way correctly has none at all. That is a
    // property of the ring-0 shell rather than a gap in the mechanism,
    // and asserting PATH unconditionally would fail for a reason that
    // has nothing to do with the environment working.
    //
    // (An earlier version did assert it, then dereferenced the NULL it
    // got back two checks later and took a page fault -- which is why
    // `path &&` guards are not decoration here.)
    const char *path = getenv("PATH");
    int from_init = (path != 0);
    if (from_init) {
        utest_check(strcmp(path, "/bin:/usr/bin") == 0, "PATH was inherited from init");
        const char *home = getenv("HOME");
        utest_check(home && strcmp(home, "/") == 0, "and HOME");
        // A root service has no XDG folders: only init's User= sets them,
        // under the account's home (users stage D1).
        utest_check(!getenv("XDG_CONFIG_HOME") && !getenv("XDG_DATA_HOME"),
                    "and no XDG_CONFIG_HOME or XDG_DATA_HOME for root");
    } else {
        utest_notef("note: no inherited environment -- this process's parent "
                    "had none to pass. The child below must MIRROR that, which "
                    "is the property being tested either way.");
    }
    utest_check(getenv("DEFINITELY_NOT_SET") == 0, "an unset variable answers NULL");
    utest_check(getenv("") == 0, "and so does an empty name");

    // --- setenv -------------------------------------------------------
    utest_check(setenv("SAUNAOS_A", "one", 1) == 0, "setenv adds");
    utest_check(strcmp(getenv("SAUNAOS_A"), "one") == 0, "and the value reads back");
    utest_check(setenv("SAUNAOS_A", "two", 0) == 0, "setenv with overwrite=0 succeeds");
    utest_check(strcmp(getenv("SAUNAOS_A"), "one") == 0, "...and leaves the old value");
    utest_check(setenv("SAUNAOS_A", "two", 1) == 0, "setenv with overwrite=1");
    utest_check(strcmp(getenv("SAUNAOS_A"), "two") == 0, "...replaces it");
    utest_check(setenv("SAUNAOS_EQ=BAD", "x", 1) == -1, "a name containing '=' is refused");

    // The FIRST setenv moved the whole environment off the initial
    // stack onto the heap, and the casualties of a wrong copy would be
    // exactly the INHERITED entries. This process may have none (see
    // above), so the real check for that lives in the child, which
    // always has one.
    if (from_init)
        utest_check(getenv("PATH") && strcmp(getenv("PATH"), "/bin:/usr/bin") == 0,
              "PATH survived the move to the heap");

    // --- many entries, to force the array to grow ---------------------
    char name[32];
    for (int i = 0; i < 40; i++) {
        snprintf(name, sizeof name, "SAUNAOS_N%d", i);
        if (setenv(name, "v", 1) != 0) { utest_check(0, "setenv failed while growing"); break; }
    }
    int found = 1;
    for (int i = 0; i < 40; i++) {
        snprintf(name, sizeof name, "SAUNAOS_N%d", i);
        const char *v = getenv(name);
        if (!v || strcmp(v, "v") != 0) { found = 0; break; }
    }
    utest_check(found, "40 additions all survive the array growing");
    if (from_init)
        utest_check(getenv("PATH") && strcmp(getenv("PATH"), "/bin:/usr/bin") == 0,
              "and PATH still does too");

    // --- unsetenv -----------------------------------------------------
    utest_check(unsetenv("SAUNAOS_A") == 0, "unsetenv removes");
    utest_check(getenv("SAUNAOS_A") == 0, "and it is gone");
    utest_check(unsetenv("NEVER_EXISTED") == 0, "removing something absent is not an error");
    // unsetenv moves the LAST entry into the gap, so the entry that was
    // last is the one that would vanish if that swap were wrong.
    utest_check(getenv("SAUNAOS_N39") != 0, "the entry moved into the gap is still there");

    // --- putenv -------------------------------------------------------
    utest_check(putenv(putenv_buf) == 0, "putenv accepts an entry");
    utest_check(strcmp(getenv("PUTENV_VAR"), "static-storage") == 0, "which reads back");
    utest_check(putenv((char *)"NO_EQUALS_SIGN") == -1, "and refuses one with no '='");
    // A putenv() string is the CALLER's: replacing it must not free it.
    // Freed, its block is what the next malloc of that size hands back.
    {
        char *mine = malloc(48);
        strlcpy(mine, "SAUNAOS_LENT=caller-owned", 48);
        utest_check(putenv(mine) == 0 && setenv("SAUNAOS_LENT", "copied", 1) == 0,
                    "a putenv() entry replaced by setenv()");
        char *next = malloc(48);
        utest_check(next != mine && strcmp(mine, "SAUNAOS_LENT=caller-owned") == 0,
                    "is left to its caller, not freed");
        free(next);
        free(mine);
    }

    // --- THE REAL CHECK: a child inherits -----------------------------
    utest_check(setenv("SAUNAOS_SECRET", "passed-down", 1) == 0, "set a variable for the child");

    int p[2];
    if (sys_pipe(p) != 0) {
        utest_check(0, "could not make a pipe");
    } else {
        int pid = sys_spawn("/tests/env_child", "SAUNAOS_SECRET", p[1]);
        utest_check(pid > 0, "spawned /tests/env_child");
        sys_close(p[1]);   // the parent's copy, so the child's is the last writer

        static char buf[256];
        int n = 0;
        for (;;) {
            int64_t r = sys_read(p[0], buf + n, (uint64_t)(sizeof buf - 1 - n));
            if (r <= 0) break;
            n += (int)r;
            if (n >= (int)sizeof buf - 1) break;
        }
        buf[n] = '\0';
        sys_close(p[0]);
        int code = 0;
        sys_waitpid(pid, &code);

        // The child reports THREE things in one line, and each is a
        // link in the chain that only a real spawn can test:
        //   <value>   -- what this process set crossed the syscall
        //                boundary and was found on the child's stack
        //   kept      -- and survived the child's own first setenv,
        //                which moves an inherited environment off that
        //                stack and onto the heap
        //   /bin      -- init's PATH reached a grandchild, so the whole
        //                inheritance chain is intact
        // The child must MIRROR this process: the variable set a
        // moment ago, and whatever PATH this process itself has --
        // which may be init's /bin or may be nothing, depending on who
        // started us. Asserting a literal "/bin" would test the
        // ancestry rather than the mechanism, and would fail whenever
        // the chain is short.
        const char *mypath = getenv("PATH");
        static char want1[128];
        snprintf(want1, sizeof want1, "passed-down|kept|%s\n",
                 mypath ? mypath : "(unset)");
        utest_check(strcmp(buf, want1) == 0,
              "the CHILD inherited it, kept it across a heap move, and mirrors PATH");
        if (strcmp(buf, want1) != 0) {
            utest_notef("child said \"%s\", wanted \"%s\"", buf, want1);
        }
    }

    // --- an environment sized to the call ----------------------------
    //
    // It shares SPAWN_ARGS_MAX with the arguments, as POSIX's ARG_MAX
    // counts both. It was a fixed 2 KiB of its own.
    static char out[256], want[256];
    char *const digest_argv[] = { "env_child", "--digest", 0 };
    const size_t argv_bytes = sizeof "env_child" + sizeof "--digest";
    int pid;

    // 1. Most of the budget, over many stack pages and thousands of
    //    entries, arrives whole and in order.
    char **env = make_env(ENV_N_MAX, 200 * 1024);
    env_digest(env, want, sizeof want);
    spawn_child(0, digest_argv, env, out, sizeof out, &pid);
    utest_checkf(pid > 0 && !strcmp(out, want),
                 "a 200 KiB environment of %d entries arrives whole (want %s got %s)",
                 ENV_N_MAX + 1, want, pid > 0 ? out : "a refused spawn");

    // 2. The whole budget, less the arguments, still spawns...
    env = make_env(10, SPAWN_ARGS_MAX - argv_bytes);
    env_digest(env, want, sizeof want);
    spawn_child(0, digest_argv, env, out, sizeof out, &pid);
    utest_checkf(pid > 0 && !strcmp(out, want),
                 "an environment filling the budget the arguments leave spawns (got %s)",
                 pid > 0 ? out : "a refused spawn");

    // 3. ...and one byte more is E2BIG, refused in libsys.
    env = make_env(10, SPAWN_ARGS_MAX - argv_bytes + 1);
    spawn_child(0, digest_argv, env, out, sizeof out, &pid);
    utest_check(pid < 0 && sys_errno() == E2BIG,
                "one byte past the shared budget is refused with E2BIG");

    // 4. The KERNEL charges the same budget. The string form's arguments
    //    are split in the kernel, so libsys cannot count them: an
    //    environment that fits alone, plus 200 bytes of string-form
    //    arguments, must be refused there.
    static char longarg[208];
    memcpy(longarg, "--digest ", 9);
    memset(longarg + 9, 'y', 190);
    longarg[199] = '\0';
    env = make_env(10, SPAWN_ARGS_MAX - 64);
    spawn_child(longarg, 0, env, out, sizeof out, &pid);
    utest_check(pid < 0 && sys_errno() == E2BIG,
                "the kernel counts string-form arguments against the same budget (E2BIG)");

    // 5. With NO arguments the loader still places the path as argv[0],
    //    and the kernel charges it: an environment of the whole budget
    //    is refused even though libsys counted nothing for the arguments.
    env = make_env(10, SPAWN_ARGS_MAX);
    spawn_child(0, 0, env, out, sizeof out, &pid);
    utest_check(pid < 0 && sys_errno() == E2BIG,
                "an argless spawn is charged its path as argv[0] (E2BIG)");

    return utest_end();
}
