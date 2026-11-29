// glob() -- see include/glob.h.
//
// The pattern is walked one `/`-separated component at a time. A
// component with no `*`, `?` or `[` is appended as written and never
// listed, so `/bin/*` reads one directory, not two; one with them lists
// the directory so far and recurses into each name fnmatch() accepts.
// Only the last step's names reach the result, and a fully literal
// pattern is kept only if it exists, as glibc does.
#include <glob.h>
#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct walk {
    int flags;
    int (*errfunc)(const char *, int);
    glob_t *g;
    size_t cap;      // gl_pathv's allocated slots
    int err;         // GLOB_NOSPACE / GLOB_ABORTED once the walk must stop
};

static int has_magic(const char *s, size_t n, int flags) {
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\\' && !(flags & GLOB_NOESCAPE) && i + 1 < n) { i++; continue; }
        if (s[i] == '*' || s[i] == '?' || s[i] == '[') return 1;
    }
    return 0;
}

// Appends `n` bytes of `s`, without its escapes, to the path in `buf`.
static int append(char **buf, size_t *len, size_t *cap, const char *s, size_t n,
                  int unescape) {
    if (*len + n + 2 > *cap) {
        size_t nc = (*len + n + 2) * 2;
        char *b = realloc(*buf, nc);
        if (!b) return 0;
        *buf = b;
        *cap = nc;
    }
    for (size_t i = 0; i < n; i++) {
        if (unescape && s[i] == '\\' && i + 1 < n) i++;
        (*buf)[(*len)++] = s[i];
    }
    (*buf)[*len] = '\0';
    return 1;
}

static int is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

// `slash`: the pattern ended in one, which a match keeps, as glibc's do.
static void add(struct walk *w, const char *path, size_t len, int slash) {
    glob_t *g = w->g;
    int mark = len && path[len - 1] != '/' &&
               (slash || ((w->flags & GLOB_MARK) && is_dir(path)));
    size_t need = g->gl_offs + g->gl_pathc + 2;
    if (need > w->cap) {
        size_t nc = need * 2;
        char **v = realloc(g->gl_pathv, nc * sizeof *v);
        if (!v) { w->err = GLOB_NOSPACE; return; }
        g->gl_pathv = v;
        w->cap = nc;
    }
    char *copy = malloc(len + 1 + (size_t)mark);
    if (!copy) { w->err = GLOB_NOSPACE; return; }
    memcpy(copy, path, len);
    if (mark) copy[len++] = '/';
    copy[len] = '\0';
    g->gl_pathv[g->gl_offs + g->gl_pathc++] = copy;
    g->gl_pathv[g->gl_offs + g->gl_pathc] = 0;
}

// `path` (len bytes) is what matched so far; `rest` is the pattern
// still to walk, from the separator after it. `listed`: path's last
// component came from readdir(), so it exists. The separators are kept
// as written, as glibc keeps them: `sub//x.c` answers `sub//x.c`.
static void walk(struct walk *w, const char *path, size_t len, const char *rest,
                 int listed) {
    if (w->err) return;
    const char *sep = rest;
    while (*rest == '/') rest++;
    size_t nsep = (size_t)(rest - sep);
    const char *end = rest;
    while (*end && *end != '/') end++;
    size_t n = (size_t)(end - rest);

    size_t blen = 0, bcap = len + nsep + n + 2;
    char *buf = malloc(bcap);
    if (!buf) { w->err = GLOB_NOSPACE; return; }
    memcpy(buf, path, len);
    blen = len;
    buf[blen] = '\0';
    if (!append(&buf, &blen, &bcap, sep, nsep, 0)) { w->err = GLOB_NOSPACE; free(buf); return; }

    if (!n) {
        // The end. A trailing `/` asks for a directory.
        struct stat st;
        if (nsep ? is_dir(buf) : (listed || lstat(buf, &st) == 0))
            add(w, buf, blen, nsep != 0);
        free(buf);
        return;
    }
    size_t base = blen;

    if (!has_magic(rest, n, w->flags)) {
        if (!append(&buf, &blen, &bcap, rest, n, !(w->flags & GLOB_NOESCAPE)))
            w->err = GLOB_NOSPACE;
        else
            walk(w, buf, blen, end, 0);
        free(buf);
        return;
    }

    char *pat = malloc(n + 1);
    if (!pat) { w->err = GLOB_NOSPACE; free(buf); return; }
    memcpy(pat, rest, n);
    pat[n] = '\0';

    const char *dir = base ? buf : ".";
    DIR *d = opendir(dir);
    if (!d) {
        int e = errno;
        if ((w->errfunc && w->errfunc(dir, e)) || (w->flags & GLOB_ERR))
            w->err = GLOB_ABORTED;
        free(pat);
        free(buf);
        return;
    }
    int fl = FNM_PERIOD | ((w->flags & GLOB_NOESCAPE) ? FNM_NOESCAPE : 0);
    struct dirent *de;
    while (!w->err && (de = readdir(d))) {
        // `.` and `..` only when written: `.*` must not hand `rm -r` the
        // parent folder (bash 5.2's globskipdots; zsh does the same).
        if (de->d_name[0] == '.' && (!de->d_name[1] || (de->d_name[1] == '.' && !de->d_name[2])))
            continue;
        if (fnmatch(pat, de->d_name, fl) != 0) continue;
        // Not the last component: only a directory can hold the rest.
        if (*end && de->d_type != DT_DIR && de->d_type != DT_UNKNOWN &&
            de->d_type != DT_LNK)
            continue;
        blen = base;
        buf[blen] = '\0';
        if (!append(&buf, &blen, &bcap, de->d_name, strlen(de->d_name), 0)) {
            w->err = GLOB_NOSPACE;
            break;
        }
        walk(w, buf, blen, end, 1);
    }
    closedir(d);
    free(pat);
    free(buf);
}

static int cmp(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

int glob(const char *pattern, int flags, int (*errfunc)(const char *, int),
         glob_t *g) {
    if (!(flags & GLOB_APPEND)) {
        g->gl_pathc = 0;
        g->gl_pathv = 0;
        if (!(flags & GLOB_DOOFFS)) g->gl_offs = 0;
    }
    struct walk w = { flags, errfunc, g, 0, 0 };
    int fresh = !g->gl_pathv;   // ours to free again if nothing comes of it
    if (g->gl_pathv) w.cap = g->gl_offs + g->gl_pathc + 1;
    else {
        w.cap = g->gl_offs + 1;
        g->gl_pathv = calloc(w.cap, sizeof *g->gl_pathv);
        if (!g->gl_pathv) return GLOB_NOSPACE;
    }
    size_t before = g->gl_pathc;

    walk(&w, "", 0, pattern, 0);
    if (!w.err && g->gl_pathc == before && (flags & GLOB_NOCHECK))
        add(&w, pattern, strlen(pattern), 0);
    if (!w.err && g->gl_pathc == before) w.err = GLOB_NOMATCH;
    if (w.err) {
        // An error or no match leaves nothing allocated that this call
        // made, so a caller that only frees after success leaks nothing.
        if (fresh) globfree(g);
        return w.err;
    }
    if (!(flags & GLOB_NOSORT))
        qsort(g->gl_pathv + g->gl_offs + before, g->gl_pathc - before,
              sizeof *g->gl_pathv, cmp);
    return 0;
}

void globfree(glob_t *g) {
    if (!g->gl_pathv) return;
    for (size_t i = 0; i < g->gl_pathc; i++) free(g->gl_pathv[g->gl_offs + i]);
    free(g->gl_pathv);
    g->gl_pathv = 0;
    g->gl_pathc = 0;
}
