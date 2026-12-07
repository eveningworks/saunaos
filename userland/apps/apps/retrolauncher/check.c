// check.c -- asking w16 (`--check`, `--fonts`, `--sounds`), and the answers it gave before.
#include "apps/apps/retrolauncher/retrolauncher.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "rt/sys.h"
#include "base/ucapture.h"
#include "base/udatadir.h"

static char *ask(char **argv) { return ucapture(W16_BIN, argv); }

char *retro_check(const char *path) {
    char *argv[] = { "w16", "--check", (char *)path, 0 };
    return ask(argv);
}

char *retro_fonts(void) {
    char *argv[] = { "w16", "--fonts", 0 };
    return ask(argv);
}

char *retro_sounds(void) {
    char *argv[] = { "w16", "--sounds", 0 };
    return ask(argv);
}

// --- the kept answers ------------------------------------------------------------------------
//
// THE FILE: "retro-checks 2 W16SIZE W16SEC W16NSEC DRIVE_C\n", then a record per program,
// "SIZE SEC NSEC LEN PATH\n" and LEN bytes of w16's answer. An answer is CURRENT while the program's
// size and modification time are what they were AND it was given by this /bin/w16 for this default
// drive C: -- a System Update that changes how w16 reads a program changes /bin/w16, and drive C:
// holds the DLLs a program needs. One that is not current is still the best guess until w16 answers
// again (retro_cache_peek()). A program's own drive C: is not in the key: changing it asks w16 again
// (recheck()), and an answer naming DLLs it `needs` is never kept.

struct kept { char *path, *answer; long long size, sec, nsec; int old; };   // old: another w16 or drive C:

static struct kept *g_kept;
static int g_nkept, g_capkept, g_loaded, g_dirty;
static long long g_w16[3];                   // /bin/w16's size, mtime seconds and nanoseconds
static char *g_drive_c;

static char *cache_file(void) { return udatadir_cache("retrolauncher/checks", "/var/cache/retrolauncher/checks"); }

static int stat_of(const char *path, long long *size, long long *sec, long long *nsec) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    *size = (long long)st.st_size;
    *sec = (long long)st.st_mtim.tv_sec;
    *nsec = (long long)st.st_mtim.tv_nsec;
    return 1;
}

static struct kept *find(const char *path) {
    for (int i = 0; i < g_nkept; i++)
        if (!strcmp(g_kept[i].path, path)) return &g_kept[i];
    return 0;
}

static struct kept *add(const char *path) {
    if (g_nkept == g_capkept) {
        int c = g_capkept ? g_capkept * 2 : 64;
        struct kept *k = realloc(g_kept, sizeof *k * (size_t)c);
        if (!k) return 0;
        g_kept = k;
        g_capkept = c;
    }
    struct kept *k = &g_kept[g_nkept];
    memset(k, 0, sizeof *k);
    if (!(k->path = strdup(path))) return 0;
    g_nkept++;
    return k;
}

void retro_cache_load(const char *drive_c) {
    g_loaded = 1;
    free(g_drive_c);
    g_drive_c = strdup(drive_c ? drive_c : "");
    if (!g_drive_c || !stat_of(W16_BIN, &g_w16[0], &g_w16[1], &g_w16[2])) { g_loaded = 0; return; }
    char *file = cache_file();
    FILE *f = file ? fopen(file, "r") : 0;
    free(file);
    if (!f) return;
    long long w[3];
    int at = 0, old = 1;
    char *line = 0;
    size_t cap = 0;
    if (getline(&line, &cap, f) > 0 && sscanf(line, "retro-checks 2 %lld %lld %lld%n", &w[0], &w[1], &w[2], &at) == 3 &&
        at && line[at] == ' ') {
        line[strcspn(line, "\n")] = 0;
        old = w[0] != g_w16[0] || w[1] != g_w16[1] || w[2] != g_w16[2] || strcmp(line + at + 1, g_drive_c);
        while (getline(&line, &cap, f) > 0) {
            long long size, sec, nsec, len;
            at = 0;
            if (sscanf(line, "%lld %lld %lld %lld%n", &size, &sec, &nsec, &len, &at) != 4 || !at || line[at] != ' ' ||
                len < 0 || len > (1 << 20))
                break;
            char *path = line + at + 1;
            path[strcspn(path, "\n")] = 0;
            char *answer = malloc((size_t)len + 1);
            if (!answer || fread(answer, 1, (size_t)len, f) != (size_t)len || fgetc(f) != '\n') { free(answer); break; }
            answer[len] = 0;
            struct kept *k = find(path);
            if (!k) k = add(path);
            if (!k) { free(answer); break; }
            free(k->answer);
            *k = (struct kept){ k->path, answer, size, sec, nsec, old };
        }
    }
    free(line);
    fclose(f);
}

char *retro_cache_peek(const char *path, int *current) {
    struct kept *k = g_loaded ? find(path) : 0;
    long long size, sec, nsec;
    *current = 0;
    if (!k || !k->answer || !stat_of(path, &size, &sec, &nsec)) return 0;
    *current = !k->old && size == k->size && sec == k->sec && nsec == k->nsec;
    return strdup(k->answer);
}

// `a`'s answer kept, and handed back. Kept: an answer for the file as it was all the while w16 read it
// (one copied in meanwhile is asked again next time), naming no DLLs it needs (they may be copied in
// beside it at any time), for a path the file's lines can hold. Otherwise what was kept goes too: it is
// no longer the answer.
char *retro_keep(struct retro_answer *a) {
    char *out = a->answer;
    a->answer = 0;
    struct kept *k = g_loaded ? find(a->path) : 0;
    if (!g_loaded || !a->steady || !out || strstr(out, "\nneeds ") || !strncmp(out, "needs ", 6) ||
        strchr(a->path, '\n')) {
        if (k && k->answer) { free(k->answer); k->answer = 0; g_dirty = 1; }
        return out;
    }
    if (!k) k = add(a->path);
    char *copy = k ? strdup(out) : 0;
    if (!copy) return out;
    free(k->answer);
    *k = (struct kept){ k->path, copy, a->size, a->sec, a->nsec, 0 };
    g_dirty = 1;
    return out;
}

char *retro_check_kept(const char *path) {
    struct retro_answer a = { path, 0, 0, 0, 0, 0 };
    a.steady = stat_of(path, &a.size, &a.sec, &a.nsec);
    a.answer = retro_check(path);
    long long size, sec, nsec;
    a.steady = a.steady && stat_of(path, &size, &sec, &nsec) && size == a.size && sec == a.sec && nsec == a.nsec;
    return retro_keep(&a);
}

void retro_check_many(const char *const *paths, int n, struct retro_answer *ans) {
    char **argv = malloc(sizeof *argv * (size_t)(n + 3));
    for (int i = 0; i < n; i++) {
        ans[i] = (struct retro_answer){ paths[i], 0, 0, 0, 0, 0 };
        ans[i].steady = stat_of(paths[i], &ans[i].size, &ans[i].sec, &ans[i].nsec);
    }
    char *out = 0;
    if (argv) {
        argv[0] = "w16";
        argv[1] = "--check";
        for (int i = 0; i < n; i++) argv[i + 2] = (char *)paths[i];
        argv[n + 2] = 0;
        out = ask(argv);
        free(argv);
    }
    // One FILE is w16's plain answer. Several: `checked STATUS LENGTH FILE`, then LENGTH bytes, a record
    // a file in order; a record that does not name the file asked leaves it and the rest unanswered.
    if (n == 1) {
        ans[0].answer = out;
        out = 0;
    }
    char *at = out;
    for (int i = 0; at && i < n; i++) {
        int status, k = 0;
        size_t len, plen = strlen(paths[i]);
        if (sscanf(at, "checked %d %zu %n", &status, &len, &k) != 2 || !k) break;
        char *file = at + k, *nl = strchr(file, '\n');
        if (!nl || (size_t)(nl - file) != plen || strncmp(file, paths[i], plen) || strnlen(nl + 1, len) < len) break;
        if (status >= 0) ans[i].answer = strndup(nl + 1, len);   // -1: its check never finished -- no answer
        at = nl + 1 + len;
    }
    free(out);
    for (int i = 0; i < n; i++) {
        long long size, sec, nsec;
        ans[i].steady = ans[i].steady && stat_of(paths[i], &size, &sec, &nsec) && size == ans[i].size &&
                        sec == ans[i].sec && nsec == ans[i].nsec;
    }
}

void retro_cache_save(void) {
    if (!g_loaded) return;
    // What is kept for a file that is gone goes; a folder or disc not listed this time keeps its answers.
    long long size, sec, nsec;
    int n = 0;
    for (int i = 0; i < g_nkept; i++) {
        struct kept *k = &g_kept[i];
        if (k->answer && stat_of(k->path, &size, &sec, &nsec)) { g_kept[n++] = *k; continue; }
        free(k->path);
        free(k->answer);
        g_dirty = 1;
    }
    g_nkept = n;
    if (!g_dirty) return;
    char *file = udatadir_cache_prepare("retrolauncher/checks", "/var/cache/retrolauncher/checks");
    if (!file) return;
    size_t len = strlen(file) + 5;
    char *tmp = malloc(len);
    FILE *f = tmp ? (snprintf(tmp, len, "%s.new", file), fopen(tmp, "w")) : 0;
    int ok = f != 0;
    if (f) {
        fprintf(f, "retro-checks 2 %lld %lld %lld %s\n", g_w16[0], g_w16[1], g_w16[2], g_drive_c);
        for (int i = 0; i < g_nkept; i++) {
            const struct kept *k = &g_kept[i];
            if (k->old) continue;                    // another w16's answer, not asked again this time
            fprintf(f, "%lld %lld %lld %zu %s\n", k->size, k->sec, k->nsec, strlen(k->answer), k->path);
            fputs(k->answer, f);
            fputc('\n', f);
        }
        ok = fclose(f) == 0;
    }
    // A rename does not replace a file here: the old one goes first, and a crash between the two
    // loses only answers w16 can give again.
    if (ok) {
        unlink(file);
        ok = sys_rename(tmp, file) == 0;
    } else if (tmp) {
        unlink(tmp);
    }
    if (ok) g_dirty = 0;
    free(tmp);
    free(file);
}
