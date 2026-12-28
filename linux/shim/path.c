// WHERE A SAUNAOS PATH IS ON LINUX.
//
// The names SaunaOS's own tree has at the top (/usr, /etc, /bin, ...) are
// under the SaunaOS ROOT: the nearest folder above the running program that
// holds `.saunaos-root`. Every other path -- a home folder, another disk --
// is the host's own, unchanged, so a person's files have one name on both
// sides. /tmp and /run/media are the host's: where a download lands, and
// where udisks mounts a stick -- or, on some systems, /media, which is the
// host's for a name the root has not got. The host's OTHER folders of
// SaunaOS's names are under /host: its /usr/share/games is
// /host/usr/share/games, which is what getcwd() answers there.
//
// THE ROOT IS ALSO THE SESSION, and the environment carries neither: a
// SaunaOS program may start another with an empty one, and the child must
// still find the same desktop. `.saunaos-root` is empty, or says otherwise:
//     runtime=/a/folder    where the session's shared memory is
//     sealed=1             every path is the root's, the host's out of reach
//                          (a test's, which writes at / as on SaunaOS)
#include "shim.h"
#include <linux/fcntl.h>
#include <linux/stat.h>

#define MARKER "/.saunaos-root"

static char g_root[LX_PATH_MAX], g_runtime[LX_PATH_MAX];
static int g_sealed;
static volatile int g_root_lock, g_root_known;

static const char *const OWN[] = { "bin", "boot", "dev", "etc", "lib", "proc", "sbin",
                                   "sys", "tests", "usr", "var", "media", 0 };

static int has_marker(const char *dir) {
    char p[LX_PATH_MAX];
    return lx_cat(p, sizeof p, dir, MARKER, 0) == 0 && lx2(__NR_access, p, 0) == 0;
}

// `key`'s value out of NUL- or newline-separated `KEY=VALUE` text, into `out`.
static int value_of(const char *text, long n, const char *key, char *out) {
    size_t kn = lx_len(key);
    for (long at = 0; at < n; at++) {
        if ((size_t)(n - at) > kn && lx_starts(text + at, key)) {
            size_t k = 0;
            for (at += (long)kn; at < n && text[at] && text[at] != '\n' && k + 1 < LX_PATH_MAX; at++) out[k++] = text[at];
            out[k] = '\0';
            return 1;
        }
        while (at < n && text[at] && text[at] != '\n') at++;
    }
    return 0;
}

static long slurp(const char *path, char *buf, size_t cap) {
    long fd = lx3(__NR_open, path, LX_O_RDONLY | LX_O_CLOEXEC, 0);
    if (fd < 0) return fd;
    long n = 0, got;
    while ((size_t)n < cap - 1 && (got = lx3(__NR_read, fd, buf + n, cap - 1 - (size_t)n)) > 0) n += got;
    lx1(__NR_close, fd);
    buf[n] = '\0';
    return n;
}

// From /proc because libc's `environ` may be mid-change. Only for a person
// debugging (SAUNAOS_TRACE): the first 8 KB of it, on the stack.
int lx_env(const char *key, char *out) {
    char text[8192];
    long n = slurp("/proc/self/environ", text, sizeof text);
    return n > 0 && value_of(text, n, key, out);
}

static void read_marker(void) {
    char path[LX_PATH_MAX], text[LX_PATH_MAX + 64], v[LX_PATH_MAX];
    if (lx_cat(path, sizeof path, g_root, MARKER, 0) < 0) return;
    long n = slurp(path, text, sizeof text);
    if (n <= 0) return;
    if (!value_of(text, n, "runtime=", g_runtime) || g_runtime[0] != '/') g_runtime[0] = '\0';
    g_sealed = value_of(text, n, "sealed=", v) && v[0] == '1';
}

static void find_root(void) {
    long n = lx3(__NR_readlink, "/proc/self/exe", g_root, sizeof g_root - 1);
    if (n > 0) {
        g_root[n] = '\0';
        while (n > 0) {
            while (n > 0 && g_root[n - 1] != '/') n--;
            if (n > 0) g_root[--n] = '\0';
            if (n > 0 && has_marker(g_root)) { read_marker(); return; }
        }
    }
    // Nothing found: a root that does not exist, so a SaunaOS path is
    // "no such file" and never the host's own /etc.
    lx_cat(g_root, sizeof g_root, "/nonexistent/saunaos-root", 0, 0);
    lx_say("no .saunaos-root above this program; system files are missing", 0);
}

const char *lx_root(void) {
    if (!__atomic_load_n(&g_root_known, __ATOMIC_ACQUIRE)) {
        lx_lock(&g_root_lock);
        if (!g_root_known) {
            find_root();
            __atomic_store_n(&g_root_known, 1, __ATOMIC_RELEASE);
        }
        lx_unlock(&g_root_lock);
    }
    return g_root;
}

// `//`, `.` and `..` taken out of an absolute path, as SaunaOS's own
// lookup does: `/home/x/../../etc` must be judged as `/etc`.
static int normalise(const char *in, char *out) {
    size_t n = 0;
    while (*in) {
        while (*in == '/') in++;
        const char *end = in;
        while (*end && *end != '/') end++;
        size_t len = (size_t)(end - in);
        if (len == 2 && in[0] == '.' && in[1] == '.') {
            while (n > 0 && out[--n] != '/') { }
        } else if (len && !(len == 1 && in[0] == '.')) {
            if (n + len + 2 > LX_PATH_MAX) return -ENAMETOOLONG;
            out[n++] = '/';
            lx_copy(out + n, in, len);
            n += len;
        }
        in = end;
    }
    if (!n) out[n++] = '/';
    out[n] = '\0';
    return 0;
}

#define HOST "/host"

static int first_is(const char *abs, const char *name) {
    size_t n = lx_len(name);
    return lx_starts(abs + 1, name) && (!abs[n + 1] || abs[n + 1] == '/');
}

static int is_own(const char *abs) {
    for (int i = 0; OWN[i]; i++) if (first_is(abs, OWN[i])) return 1;
    return 0;
}

// /media/X, which the root has not got and the host has.
static int host_media(const char *abs) {
    char top[LX_PATH_MAX], at[LX_PATH_MAX];
    if (!first_is(abs, "media") || lx_len(abs) < 8) return 0;
    size_t n = 7;
    while (abs[n] && abs[n] != '/') n++;
    lx_copy(top, abs, n);
    top[n] = '\0';
    return lx_cat(at, sizeof at, lx_root(), top, 0) == 0 && lx2(__NR_access, at, 0) != 0 &&
           lx2(__NR_access, top, 0) == 0;
}

// Against the process's directory AS SAUNAOS NAMES IT: from "/", "etc/x" is
// the root's, and no run of ".." climbs out of it. The directory's name and
// the path's, joined.
static int absolute(const char *path, char *abs) {
    char cwd[LX_PATH_MAX], joined[LX_PATH_MAX];
    if (path[0] == '/') return normalise(path, abs);
    long n = lx2(__NR_getcwd, joined, sizeof joined);
    if (n < 0) return (int)n;
    int rc = lx_unpath(joined, cwd, sizeof cwd);
    if (rc >= 0) rc = lx_cat(joined, sizeof joined, cwd, "/", path);
    return rc < 0 ? rc : normalise(joined, abs);
}

int lx_path(const char *path, char *out) {
    if (!path) return -EFAULT;
    if (!*path) return -ENOENT;
    char abs[LX_PATH_MAX];
    int rc = absolute(path, abs);
    if (rc < 0) return rc;
    if (!g_root_known) lx_root();             // `g_sealed` is read with it
    if (!g_sealed && first_is(abs, HOST + 1))
        return lx_cat(out, LX_PATH_MAX, abs[sizeof HOST - 1] ? abs + sizeof HOST - 1 : "/", 0, 0);
    if (!g_sealed && host_media(abs)) return lx_cat(out, LX_PATH_MAX, abs, 0, 0);
    // Already a host path into the root (a person named a file there): as it is.
    const char *root = lx_root();
    size_t n = lx_len(root);
    int inside = lx_starts(abs, root) && (abs[n] == '/' || !abs[n]);
    return lx_cat(out, LX_PATH_MAX, !inside && (g_sealed || is_own(abs)) ? root : "", abs, 0);
}

int lx_unpath(const char *host, char *out, size_t cap) {
    const char *root = lx_root();
    size_t n = lx_len(root);
    const char *before = "";
    if (lx_starts(host, root) && (host[n] == '/' || !host[n])) host += n;
    else if (is_own(host)) before = HOST;     // the host's /usr is not SaunaOS's
    if (!*host) host = "/";
    if (lx_cat(out, cap, before, host, 0) < 0) return -ERANGE;
    return (int)lx_len(out);
}

// May files be made in the folder `path` is in?
static long parent_writable(const char *path) {
    char dir[64];
    size_t n = lx_len(path);
    while (n && path[n] != '/') n--;
    lx_copy(dir, path, n);
    dir[n] = '\0';
    return lx2(__NR_access, dir, 2 /* W_OK */);
}

// The session's folder for its shared memory: the marker's, or one named by
// the ROOT, so two SaunaOS roots on one machine are two desktops. On the
// login's own tmpfs (/run/user/<uid>, gone at logout), else in /tmp -- where
// another user could have made it first, so it must be ours and closed.
int lx_runtime_dir(char *out) {
    const char *root = lx_root();
    char uid[24], ino[24], base[96];
    struct statx st;
    long me = lx0(__NR_getuid), r;
    int rc;
    if (g_runtime[0]) rc = lx_cat(out, LX_PATH_MAX, g_runtime, 0, 0);
    else {
        r = lx5(__NR_statx, LX_AT_FDCWD, root, 0, STATX_INO, &st);
        if (r < 0) return (int)r;
        lx_cat(base, sizeof base, "/run/user/", lx_num(me, uid), "/saunaos-");
        if (parent_writable(base) < 0) lx_cat(base, sizeof base, "/tmp/saunaos-", lx_num(me, uid), "-");
        // The disk too: an inode number is one filesystem's alone.
        size_t k = lx_len(base);
        lx_cat(base + k, sizeof base - k, lx_num((int64_t)st.stx_dev_major << 20 | st.stx_dev_minor, ino), "-", 0);
        rc = lx_cat(out, LX_PATH_MAX, base, lx_num((int64_t)st.stx_ino, ino), 0);
    }
    if (rc < 0) return rc;
    r = lx2(__NR_mkdir, out, 0700);
    if (r < 0 && r != -EEXIST) return (int)r;
    r = lx5(__NR_statx, LX_AT_FDCWD, out, AT_SYMLINK_NOFOLLOW, STATX_BASIC_STATS, &st);
    if (r < 0) return (int)r;
    if ((st.stx_mode & S_IFMT) != S_IFDIR || (long)st.stx_uid != me || (st.stx_mode & 077)) return -EPERM;
    return 0;
}
