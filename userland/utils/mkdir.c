// mkdir -- create a directory. The kernel shell has had this as a
// builtin since before there were processes; this is the ring-3 half,
// over SYS_MKDIR (abi/syscall_abi.h).
//
// Relative paths work because the CWD IS THE KERNEL'S: `mkdir docs` run
// from /tmp creates /tmp/docs because the kernel joined it, not because
// a shell rewrote the argument on the way past. See sys.h's chdir().
//
// -m MODE (base/umode.h) starts from a=rwx, as POSIX says, and is set
// with chmod() after the mkdir: the umask the kernel applies there
// would otherwise cut it. With -p only the last folder gets it.
#include "base/cmd.h"
#include "base/uargs.h"
#include "base/umode.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int o_parents;
static const char *o_mode;

static const struct uargs_opt OPTS[] = {
    { "parents", 'p', 0, "make parent folders as needed; a folder already there is no error", &o_parents, 0, 0 },
    { "mode", 'm', "MODE", "give each new DIRECTORY this mode, octal or symbolic, as chmod's", 0, &o_mode, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    "mkdir", "[OPTION]... DIRECTORY...",
    "Create each DIRECTORY. Its parent must exist, unless -p makes it.",
    OPTS, 0, 0, 0, 0, 0, 0,
};

static int is_dir(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

// -p: every prefix in turn, a folder already there accepted (POSIX's
// rule); anything else in the way fails as mkdir would. *made says
// whether the last one was made here, not found.
static int make_parents(const char *path, int *made) {
    size_t n = strlen(path);
    if (!n) { errno = ENOENT; return -1; }   // as plain mkdir("") answers
    char *p = malloc(n + 1);
    if (!p) { errno = ENOMEM; return -1; }
    memcpy(p, path, n + 1);
    // "a/b/" would try a/b twice, the second answering EEXIST.
    while (n > 1 && p[n - 1] == '/') p[--n] = '\0';
    int rc = 0;
    for (size_t i = 1; i <= n && !rc; i++) {
        if (p[i] != '/' && p[i] != '\0') continue;
        char c = p[i];
        p[i] = '\0';
        *made = mkdir(p, 0755) == 0;
        if (!*made) {
            int e = errno;   // stat() would leave its own
            if (!is_dir(p)) { errno = e; rc = -1; }
        }
        p[i] = c;
    }
    free(p);
    return rc;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc < 1) return uargs_error(&PROG, "missing operand");
    mode_t um = umask(0), mode;
    umask(um);
    if (o_mode && umode_apply(o_mode, 0777, 1, um, &mode) != 0)
        return uargs_error(&PROG, "invalid mode '%s'", o_mode);
    int failed = 0;
    // Every argument is attempted even after one fails -- the coreutils
    // behaviour, and the one that makes `mkdir a b c` useful when `b`
    // already exists.
    for (int i = 0; i < a.argc; i++) {
        int made = 0;
        int rc = o_parents ? make_parents(a.argv[i], &made)
                           : (made = mkdir(a.argv[i], 0755) == 0) ? 0 : -1;
        // Against the new folder's own set-ID bits -- inherited from a
        // set-group-ID parent (vfs.c) -- which `-m 755` keeps, as chmod.
        struct stat st;
        if (rc == 0 && made && o_mode) {
            rc = stat(a.argv[i], &st);
            if (rc == 0) {
                umode_apply(o_mode, 0777 | (st.st_mode & 06000), 1, um, &mode);
                rc = chmod(a.argv[i], mode);
            }
        }
        if (rc < 0) {
            cmd_fail("mkdir", a.argv[i]);
            failed = 1;
        }
    }
    return failed;
}
