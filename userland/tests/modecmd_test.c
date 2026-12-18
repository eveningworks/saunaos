// /bin/chmod and mkdir -m run as children on real files, each resulting
// mode against what GNU coreutils 9 gave for the same mode, start and
// umask (022) -- symbolic and octal MODEs (base/umode.h), a folder's
// kept set-ID bits, -R, -v/-c, --reference and a MODE starting with '-'.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "rt/sys.h"
#include "base/utest.h"

static char g_dir[96];
static char g_out[4096];

static int run(char *const *argv) {
    char path[32];
    snprintf(path, sizeof path, "/bin/%s", argv[0]);
    int out[2];
    if (pipe(out) != 0) return -1000;
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.argv = argv;
    o.stdout_fd = out[1];
    int pid = sys_spawn_opts(path, &o);
    close(out[1]);
    size_t n = 0;
    for (;;) {
        ssize_t r = read(out[0], g_out + n, sizeof g_out - 1 - n);
        if (r <= 0) break;
        n += (size_t)r;
    }
    g_out[n] = '\0';
    close(out[0]);
    if (pid <= 0) return -1000;
    int code = -1;
    sys_waitpid(pid, &code);
    return code;
}

#define A(...) ((char *const[]){ __VA_ARGS__, 0 })

static unsigned mode_of(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 ? (unsigned)(st.st_mode & 07777) : 0xFFFFu;
}

// chmod SPEC on a file (or folder) first set to INIT; WANT -1 = refused.
static void case_(const char *path, int is_dir, unsigned init, const char *spec, int want) {
    chmod(path, init);
    int code = run(A("chmod", (char *)spec, (char *)path));
    unsigned got = mode_of(path);
    int ok = want < 0 ? (code == 1 && got == init) : (code == 0 && got == (unsigned)want);
    char what[96], detail[96];
    snprintf(what, sizeof what, "chmod %s on %s %04o -> %s", spec, is_dir ? "folder" : "file",
             init, want < 0 ? "refused" : "");
    if (want >= 0) snprintf(what + strlen(what), sizeof what - strlen(what), "%04o", (unsigned)want);
    snprintf(detail, sizeof detail, "exit %d, mode %04o", code, got);
    utest_check_detail(ok, what, detail);
}

static void modes(const char *f, const char *d) {
    static const struct { const char *spec; int want; } FILE_CASES[] = {
        { "u+x", 0744 }, { "go-w", 0644 }, { "a=rX", 0444 }, { "=rX", 0444 }, { "+x", 0755 },
        { "-w", 0444 }, { "+w", 0644 }, { "=r", 0444 }, { "u=g", 0444 }, { "g=u", 0664 },
        { "o=u", 0646 }, { "u+s", 04644 }, { "g+s", 02644 }, { "+t", 01644 }, { "o+t", 01644 },
        { "u-x,g+w", 0664 }, { "ug=rw,o=", 0660 }, { "u+r-w+x", 0544 }, { "u=rw,+X", 0644 },
        { "a+X", 0644 }, { "+s", 06644 }, { "=", 0 }, { "7", 07 }, { "0755", 0755 },
        { "00755", 0755 }, { "4755", 04755 }, { "u+", 0644 },
        { "u", -1 }, { "x+u", -1 }, { "u+q", -1 }, { "u+rw,", -1 }, { ",u+r", -1 }, { "u=gx", -1 },
        { "8", -1 }, { "17777", -1 },
    };
    for (unsigned i = 0; i < sizeof FILE_CASES / sizeof FILE_CASES[0]; i++)
        case_(f, 0, 0644, FILE_CASES[i].spec, FILE_CASES[i].want);
    static const struct { const char *spec; int want; } DIR_CASES[] = {
        { "755", 02755 }, { "0755", 02755 }, { "00755", 0755 }, { "u=rwx", 02775 }, { "g=rx", 02755 },
        { "a+X", 02775 }, { "=rX", 02555 }, { "g-s", 0775 }, { "2755", 02755 }, { "u+s", 06775 },
    };
    for (unsigned i = 0; i < sizeof DIR_CASES / sizeof DIR_CASES[0]; i++)
        case_(d, 1, 02775, DIR_CASES[i].spec, DIR_CASES[i].want);
    chmod(d, 0755);
}

static void expect_out(char *const *argv, int code, const char *want, const char *what) {
    int got = run(argv);
    char detail[300];
    snprintf(detail, sizeof detail, "exit %d (want %d), output \"%.200s\"", got, code, g_out);
    utest_check_detail(got == code && !strcmp(g_out, want), what, detail);
}

static void flags(const char *f, const char *d) {
    char *fv = (char *)f;
    chmod(f, 0644);
    static char want[256];
    snprintf(want, sizeof want, "mode of '%s' changed from 0644 (rw-r--r--) to 0755 (rwxr-xr-x)\n", f);
    expect_out(A("chmod", "-v", "755", fv), 0, want, "-v: changed, with both modes");
    snprintf(want, sizeof want, "mode of '%s' retained as 0755 (rwxr-xr-x)\n", f);
    expect_out(A("chmod", "-v", "755", fv), 0, want, "-v: retained");
    expect_out(A("chmod", "-c", "755", fv), 0, "", "-c: nothing for an unchanged file");
    snprintf(want, sizeof want, "mode of '%s' changed from 0755 (rwxr-xr-x) to 4644 (rwSr--r--)\n", f);
    expect_out(A("chmod", "-c", "u+s,a-x", fv), 0, want, "-c: a change, S for set-ID without x");

    chmod(f, 0644);
    expect_out(A("chmod", "-w", fv), 0, "", "a MODE starting with - is a MODE, not an option");
    utest_checkf(mode_of(f) == 0444, "chmod -w left %04o", mode_of(f));
    chmod(f, 0644);
    expect_out(A("chmod", "-R", "-x,g+w", fv), 0, "", "-R beside a dashed MODE");
    utest_checkf(mode_of(f) == 0664, "chmod -R -x,g+w left %04o", mode_of(f));

    chmod(f, 0600);
    chmod(d, 0755);
    expect_out(A("chmod", "--reference", fv, (char *)d), 0, "", "--reference");
    utest_checkf(mode_of(d) == 0600, "--reference copied 0600 (got %04o)", mode_of(d));
    chmod(d, 0755);

    expect_out(A("chmod", "755", "/no/such/file"), 1, "", "a missing file is exit 1");
    expect_out(A("chmod", "-f", "755", "/no/such/file"), 1, "", "-f: quiet, still exit 1");
    expect_out(A("chmod", "755"), 1, "", "a MODE and no FILE is exit 1");
    int got = run(A("chmod", "--help"));
    utest_checkf(got == 0 && strstr(g_out, "--reference"), "--help lists the options");
}

static void tree(void) {
    static char r[160], a[160], x[160], y[160];
    snprintf(r, sizeof r, "%s/R", g_dir);
    snprintf(a, sizeof a, "%s/R/a", g_dir);
    snprintf(x, sizeof x, "%s/R/a/x", g_dir);
    snprintf(y, sizeof y, "%s/R/y", g_dir);
    mkdir(r, 0755);
    mkdir(a, 0755);
    close(open(x, O_WRONLY | O_CREAT, 0644));
    close(open(y, O_WRONLY | O_CREAT, 0644));
    chmod(r, 0755); chmod(a, 0755); chmod(x, 0644); chmod(y, 0644);
    int code = run(A("chmod", "-R", "go-rwx", r));
    utest_checkf(code == 0 && mode_of(r) == 0700 && mode_of(a) == 0700 && mode_of(x) == 0600 &&
                 mode_of(y) == 0600, "-R go-rwx: %04o %04o %04o %04o", mode_of(r), mode_of(a),
                 mode_of(x), mode_of(y));
    code = run(A("chmod", "-R", "a+rX", r));
    utest_checkf(code == 0 && mode_of(r) == 0755 && mode_of(a) == 0755 && mode_of(x) == 0644 &&
                 mode_of(y) == 0644, "-R a+rX: x on folders only: %04o %04o %04o %04o",
                 mode_of(r), mode_of(a), mode_of(x), mode_of(y));
    unlink(x); unlink(y); rmdir(a); rmdir(r);
}

static void mkdir_m(void) {
    static const struct { const char *spec; unsigned want; } CASES[] = {
        { "700", 0700 }, { "u=rwx,go=", 0700 }, { "+t", 01777 }, { "a=rwx", 0777 },
        { "2755", 02755 }, { "g+s", 02777 }, { "0", 0 },
    };
    static char m[160];
    snprintf(m, sizeof m, "%s/m1", g_dir);
    for (unsigned i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        int code = run(A("mkdir", "-m", (char *)CASES[i].spec, m));
        utest_checkf(code == 0 && mode_of(m) == CASES[i].want, "mkdir -m %s -> %04o (exit %d, got %04o)",
                     CASES[i].spec, CASES[i].want, code, mode_of(m));
        chmod(m, 0755);
        rmdir(m);
    }
    static char p[160], q[160], r[160];
    snprintf(p, sizeof p, "%s/p", g_dir);
    snprintf(q, sizeof q, "%s/p/q", g_dir);
    snprintf(r, sizeof r, "%s/p/q/r", g_dir);
    int code = run(A("mkdir", "-p", "-m", "700", r));
    utest_checkf(code == 0 && mode_of(p) == 0755 && mode_of(q) == 0755 && mode_of(r) == 0700,
                 "mkdir -p -m 700: only the last folder gets it (%04o %04o %04o)",
                 mode_of(p), mode_of(q), mode_of(r));
    chmod(r, 0700);
    code = run(A("mkdir", "-p", "-m", "777", r));
    utest_checkf(code == 0 && mode_of(r) == 0700, "mkdir -p -m on a folder already there leaves it (%04o)",
                 mode_of(r));
    rmdir(r);
    snprintf(m, sizeof m, "%s/p/q/r/", g_dir);
    code = run(A("mkdir", "-p", "-m", "700", m));
    utest_checkf(code == 0 && mode_of(r) == 0700, "mkdir -p -m 700 with a trailing slash (%04o)", mode_of(r));
    rmdir(r);
    // A set-group-ID parent's folder inherits g+s (vfs.c); -m 755 keeps it.
    chmod(q, 02775);
    code = run(A("mkdir", "-m", "755", r));
    utest_checkf(code == 0 && mode_of(r) == 02755, "mkdir -m 755 in a set-group-ID folder keeps g+s (%04o)",
                 mode_of(r));
    rmdir(r); rmdir(q); rmdir(p);
    snprintf(m, sizeof m, "%s/m1", g_dir);
    code = run(A("mkdir", "-m", "u+q", m));
    utest_checkf(code != 0 && mode_of(m) == 0xFFFFu, "mkdir -m with a bad mode makes nothing (exit %d)", code);
}

int main(void) {
    utest_begin("modecmd_test", "chmod's MODEs and flags, mkdir -m", UTEST_VERDICT_FILE);
    umask(022);
    if (!tmppath(g_dir, sizeof g_dir, TMP_VOLATILE, "modecmd")) {
        utest_check(0, "a scratch path");
        return utest_end();
    }
    mkdir(g_dir, 0755);
    static char f[160], d[160];
    snprintf(f, sizeof f, "%s/f", g_dir);
    snprintf(d, sizeof d, "%s/d", g_dir);
    close(open(f, O_WRONLY | O_CREAT, 0644));
    mkdir(d, 0755);
    modes(f, d);
    flags(f, d);
    tree();
    mkdir_m();
    unlink(f);
    rmdir(d);
    rmdir(g_dir);
    return utest_end();
}
